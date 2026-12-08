#include "tcpch.h"
#include "AnimationParticleMigrator.h"

#include "TomCat/Asset/Advanced2DAuthoringAssets.h"
#include "TomCat/Core/Version.h"
#include "TomCat/Scene/AnimatorCore.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/ParticleCore.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Serialization/AssetReferenceVisitor.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace TomCat::Migration {

	namespace {

		uint64_t HashBytesFnv1a(const std::string& data)
		{
			uint64_t h = 14695981039346656037ULL;
			for (unsigned char c : data)
			{
				h ^= static_cast<uint64_t>(c);
				h *= 1099511628211ULL;
			}
			return h;
		}

		bool ReadFileText(const std::filesystem::path& path, std::string& out, std::string& err)
		{
			std::ifstream in(path, std::ios::binary);
			if (!in) { err = "Could not open file for reading: " + path.string(); return false; }
			std::ostringstream ss;
			ss << in.rdbuf();
			out = ss.str();
			return true;
		}

		bool WriteFileText(const std::filesystem::path& path, const std::string& content, std::string& err)
		{
			std::error_code ec;
			std::filesystem::create_directories(path.parent_path(), ec);
			std::ofstream out(path, std::ios::binary | std::ios::trunc);
			if (!out) { err = "Could not open file for writing: " + path.string(); return false; }
			out.write(content.data(), static_cast<std::streamsize>(content.size()));
			if (!out.good()) { err = "Failed writing file: " + path.string(); return false; }
			return true;
		}

		AnimatorComponent ConvertSpriteAnimator(const SpriteAnimator& src,
			const std::filesystem::path& relPath, uint64_t entityId, const std::string& entityName,
			MigrationReport& report)
		{
			AnimatorComponent dst;
			dst.Enabled = src.Enabled;
			dst.BindingKind = AnimatorTargetKind::Sprite;
			dst.ControllerHandle = src.ControllerHandle;
			dst.PlayOnStart = src.PlayOnStart;
			dst.Speed = src.Speed;
			dst.LoopOverride = AnimatorLoopOverride::Inherit;

			if (static_cast<uint64_t>(src.ControllerHandle) != 0
				&& (!src.States.empty() || !src.Clips.empty()))
			{
				report.Diagnostics.push_back({
					ConflictSeverity::Info,
					"EMBEDDED_AND_CONTROLLER_COEXIST",
					relPath, entityId, entityName,
					"SpriteAnimator has both ControllerHandle and embedded clips/states; ControllerHandle remains active source, embedded data archived on component."
				});
			}

			dst.EmbeddedClips = src.Clips;
			for (size_t i = 0; i < dst.EmbeddedClips.size(); ++i)
			{
				if (dst.EmbeddedClips[i].EntryId == 0)
					dst.EmbeddedClips[i].EntryId = MakeStableAnimatorId("embedded_clip",
						std::to_string(entityId) + ":" + dst.EmbeddedClips[i].Name);
			}
			dst.EmbeddedInitialState = src.InitialState;
			dst.EmbeddedParameters = src.Parameters;
			for (auto& p : dst.EmbeddedParameters)
				if (p.Id == 0) p.Id = MakeStableAnimatorId("param", p.Name);
			dst.EmbeddedStates = src.States;
			for (auto& s : dst.EmbeddedStates)
				if (s.Id == 0) s.Id = MakeStableAnimatorId("state", s.Name);
			dst.EmbeddedTransitions = src.Transitions;
			for (size_t i = 0; i < dst.EmbeddedTransitions.size(); ++i)
			{
				auto& t = dst.EmbeddedTransitions[i];
				if (t.Id == 0) t.Id = MakeStableAnimatorId("transition", std::to_string(i) + ":" + t.FromState + "->" + t.ToState);
				t.Order = static_cast<int32_t>(i);
			}

			if (static_cast<uint64_t>(src.ControllerHandle) == 0 && src.States.empty() && !dst.EmbeddedClips.empty())
			{
				const SpriteAnimationClip* chosen = &dst.EmbeddedClips.front();
				if (!src.InitialClip.empty())
				{
					for (const auto& c : dst.EmbeddedClips)
						if (c.Name == src.InitialClip) { chosen = &c; break; }
				}
				dst.DefaultMotion.Kind = AnimatorMotionKind::EmbeddedSpriteClip;
				dst.DefaultMotion.Name = chosen->Name;
				dst.DefaultMotion.EntryId = chosen->EntryId;
			}
			return dst;
		}

		AnimatorComponent ConvertAnimator3D(const Animator3DComponent& src)
		{
			AnimatorComponent dst;
			dst.Enabled = src.Enabled;
			dst.BindingKind = AnimatorTargetKind::Skeletal;
			dst.ControllerHandle = src.ControllerHandle;
			dst.PlayOnStart = src.Playing;
			dst.Speed = src.Speed;
			dst.LoopOverride = src.Loop ? AnimatorLoopOverride::Loop : AnimatorLoopOverride::Once;
			dst.AlwaysUpdate = src.AlwaysUpdate;
			dst.BlendDuration = src.BlendDuration;
			if (static_cast<uint64_t>(src.Clip) != 0)
			{
				dst.DefaultMotion.Kind = AnimatorMotionKind::SkeletalClipAsset;
				dst.DefaultMotion.Asset = src.Clip;
				dst.DefaultMotion.Name = src.ClipName;
			}
			else if (!src.ClipName.empty())
			{
				dst.DefaultMotion.Kind = AnimatorMotionKind::SkeletalClipName;
				dst.DefaultMotion.Name = src.ClipName;
			}
			return dst;
		}

		ParticleSystemComponent ConvertParticle2D(const ParticleSystem2D& src, bool upgradeSim)
		{
			ParticleSystemComponent dst;
			auto& c = dst.Config;
			c.Enabled = src.Enabled;
			c.PlayOnStart = src.PlayOnStart;
			c.Dimension = ParticleDimension::XY;
			c.SimulationSpace = ParticleSimulationSpace::Local;
			c.SemanticPolicy = upgradeSim ? ParticleSemanticPolicy::Unified : ParticleSemanticPolicy::Legacy2D;
			c.Duration = src.Duration;
			c.Loop = src.Loop;
			c.Capacity = src.MaxParticles;
			c.Lifetime = src.StartLifetime;
			c.StartSpeed = src.StartSpeed;
			c.StartSize = src.StartSize;
			c.EndSize = src.EndSize;
			c.Seed = src.Seed;
			c.EmissionEnabled = true;
			c.EmissionRate = src.EmissionRate;
			c.BurstCount = 0;
			c.DirectionXY = src.Direction;
			c.SpreadDegrees = src.SpreadDegrees;
			c.Gravity = { 0.0f, -9.81f * src.GravityScale, 0.0f };
			c.Drag = 0.0f;
			c.EndSpeedFactor = 1.0f;
			c.AngularVelocity = 0.0f;
			c.StartColor = src.StartColor;
			c.EndColor = src.EndColor;
			c.RenderMode = ParticleRenderMode::Sprite;
			c.SpriteAsset = src.SpriteHandle;
			c.SortingLayer = src.SortingLayer;
			c.OrderInLayer = src.OrderInLayer;
			return dst;
		}

		bool ConvertParticle3D(const ParticleSystem3D& src, bool upgradeSim,
			const std::filesystem::path& relPath, uint64_t entityId, const std::string& entityName,
			ParticleSystemComponent& dst, MigrationReport& report)
		{
			if (src.Shape < 0 || src.Shape > 4)
			{
				report.HasBlockingConflicts = true;
				report.Diagnostics.push_back({
					ConflictSeverity::BlockingError,
					"UNKNOWN_PARTICLE3D_SHAPE",
					relPath, entityId, entityName,
					"ParticleSystem3D has unknown Shape enum value " + std::to_string(src.Shape)
				});
				return false;
			}
			if (src.RenderMode < 0 || src.RenderMode > 2)
			{
				report.HasBlockingConflicts = true;
				report.Diagnostics.push_back({
					ConflictSeverity::BlockingError,
					"UNKNOWN_PARTICLE3D_RENDER_MODE",
					relPath, entityId, entityName,
					"ParticleSystem3D has unknown RenderMode enum value " + std::to_string(src.RenderMode)
				});
				return false;
			}
			if (src.Preview)
			{
				report.Diagnostics.push_back({
					ConflictSeverity::Info,
					"PARTICLE3D_PREVIEW_REMOVED",
					relPath, entityId, entityName,
					"ParticleSystem3D.Preview is an editor-only preference and is omitted from unified serialized component data."
				});
			}

			auto& c = dst.Config;
			c.Enabled = src.Enabled;
			c.PlayOnStart = src.Emitting;
			c.Dimension = ParticleDimension::XYZ;
			c.SimulationSpace = src.WorldSpace ? ParticleSimulationSpace::World : ParticleSimulationSpace::Local;
			c.SemanticPolicy = upgradeSim ? ParticleSemanticPolicy::Unified : ParticleSemanticPolicy::Legacy3D;
			c.Duration = src.Duration;
			c.Loop = src.Loop;
			c.Capacity = src.MaxParticles;
			c.Lifetime = src.Lifetime;
			c.StartSpeed = src.Speed;
			c.StartSize = src.StartSize;
			c.EndSize = src.EndSize;
			c.Seed = 1u;
			c.EmissionEnabled = src.Emitting;
			c.EmissionRate = src.Rate;
			c.BurstCount = src.Burst;
			c.Shape3D = static_cast<ParticleShape3D>(src.Shape);
			c.ShapeRadius = src.Radius;
			c.ConeAngle = src.ConeAngle;
			c.Gravity = src.Gravity;
			c.Drag = src.Drag;
			c.EndSpeedFactor = src.EndSpeed;
			c.AngularVelocity = src.AngularVelocity;
			c.StartColor = src.StartColor;
			c.EndColor = src.EndColor;
			c.SpeedVariance = src.SpeedVariance;
			c.LifetimeVariance = src.LifetimeVariance;
			c.SizeVariance = src.SizeVariance;
			c.RenderMode = src.RenderMode == 2 ? ParticleRenderMode::Mesh
				: (src.RenderMode == 1 ? ParticleRenderMode::StretchedBillboard : ParticleRenderMode::Billboard);
			c.TextureAsset = src.Texture;
			c.MeshAsset = src.MeshAsset;
			c.Stretch = src.Stretch;
			c.Additive = src.Additive;
			c.TextureSheetColumns = src.Columns;
			c.TextureSheetRows = src.Rows;
			return true;
		}

		bool RemapLegacyPropertyOverrideId(uint64_t& compTypeId, uint64_t& propId)
		{
			namespace AP = ComponentIds::AnimatorProperties;
			namespace PP = ComponentIds::ParticleSystemProperties;
			if (compTypeId == ComponentIds::Animator3D)
			{
				compTypeId = ComponentIds::Animator;
				switch (propId)
				{
					case 2200: propId = AP::Enabled; return true;
					case 2201: propId = AP::PlayOnStart; return true;
					case 2203: propId = AP::AlwaysUpdate; return true;
					case 2204: propId = AP::Speed; return true;
					case 2205: propId = AP::BlendDuration; return true;
					case 2206: propId = AP::DefaultMotionAsset; return true;
					case 2207: propId = AP::DefaultMotionName; return true;
					default: return false;
				}
			}
			if (compTypeId == ComponentIds::SpriteAnimator)
			{
				compTypeId = ComponentIds::Animator;
				switch (propId)
				{
					case ComponentIds::SpriteAnimatorProperties::Enabled: propId = AP::Enabled; return true;
					case ComponentIds::SpriteAnimatorProperties::Speed: propId = AP::Speed; return true;
					case ComponentIds::SpriteAnimatorProperties::PlayOnStart: propId = AP::PlayOnStart; return true;
					case ComponentIds::SpriteAnimatorProperties::InitialClip: propId = AP::DefaultMotionName; return true;
					case ComponentIds::SpriteAnimatorProperties::Controller: propId = AP::Controller; return true;
					default: return false;
				}
			}
			if (compTypeId == ComponentIds::ParticleSystem3D)
			{
				compTypeId = ComponentIds::ParticleSystem;
				switch (propId)
				{
					case 2000: propId = PP::Enabled; return true;
					case 2001: propId = PP::EmissionEnabled; return true;
					case 2003: propId = PP::Additive; return true;
					case 2004: propId = PP::Shape3D; return true;
					case 2006: propId = PP::BurstCount; return true;
					case 2007: propId = PP::Capacity; return true;
					case 2008: propId = PP::TextureSheetColumns; return true;
					case 2009: propId = PP::TextureSheetRows; return true;
					case 2010: propId = PP::EmissionRate; return true;
					case 2011: propId = PP::Lifetime; return true;
					case 2012: propId = PP::StartSpeed; return true;
					case 2013: propId = PP::EndSpeedFactor; return true;
					case 2014: propId = PP::Drag; return true;
					case 2015: propId = PP::ShapeRadius; return true;
					case 2016: propId = PP::ConeAngle; return true;
					case 2017: propId = PP::StartSize; return true;
					case 2018: propId = PP::EndSize; return true;
					case 2019: propId = PP::Stretch; return true;
					case 2020: propId = PP::Gravity; return true;
					case 2021: propId = PP::StartColor; return true;
					case 2022: propId = PP::EndColor; return true;
					case 2023: propId = PP::TextureAsset; return true;
					case 2024: propId = PP::MeshAsset; return true;
					case 2026: propId = PP::Loop; return true;
					case 2027: propId = PP::Duration; return true;
					case 2028: propId = PP::SpeedVariance; return true;
					case 2029: propId = PP::LifetimeVariance; return true;
					case 2030: propId = PP::SizeVariance; return true;
					case 2031: propId = PP::AngularVelocity; return true;
					default: return false;
				}
			}
			if (compTypeId == ComponentIds::ParticleSystem2D)
			{
				compTypeId = ComponentIds::ParticleSystem;
				switch (propId)
				{
					case ComponentIds::ParticleSystem2DProperties::Enabled: propId = PP::Enabled; return true;
					case ComponentIds::ParticleSystem2DProperties::PlayOnStart: propId = PP::PlayOnStart; return true;
					case ComponentIds::ParticleSystem2DProperties::Loop: propId = PP::Loop; return true;
					case ComponentIds::ParticleSystem2DProperties::Duration: propId = PP::Duration; return true;
					case ComponentIds::ParticleSystem2DProperties::EmissionRate: propId = PP::EmissionRate; return true;
					case ComponentIds::ParticleSystem2DProperties::MaxParticles: propId = PP::Capacity; return true;
					case ComponentIds::ParticleSystem2DProperties::StartLifetime: propId = PP::Lifetime; return true;
					case ComponentIds::ParticleSystem2DProperties::StartSpeed: propId = PP::StartSpeed; return true;
					case ComponentIds::ParticleSystem2DProperties::StartSize: propId = PP::StartSize; return true;
					case ComponentIds::ParticleSystem2DProperties::EndSize: propId = PP::EndSize; return true;
					case ComponentIds::ParticleSystem2DProperties::Direction: propId = PP::DirectionXY; return true;
					case ComponentIds::ParticleSystem2DProperties::SpreadDegrees: propId = PP::SpreadDegrees; return true;
					case ComponentIds::ParticleSystem2DProperties::StartColor: propId = PP::StartColor; return true;
					case ComponentIds::ParticleSystem2DProperties::EndColor: propId = PP::EndColor; return true;
					case ComponentIds::ParticleSystem2DProperties::Sprite: propId = PP::SpriteAsset; return true;
					case ComponentIds::ParticleSystem2DProperties::SortingLayer: propId = PP::SortingLayer; return true;
					case ComponentIds::ParticleSystem2DProperties::OrderInLayer: propId = PP::OrderInLayer; return true;
					case ComponentIds::ParticleSystem2DProperties::Seed: propId = PP::Seed; return true;
					default: return false;
				}
			}
			return false;
		}

		bool MigrateSceneEntitiesInPlace(const Ref<Scene>& scene, const std::filesystem::path& relPath,
			bool upgradeSim, bool& outChanged, MigrationReport& report)
		{
			outChanged = false;
			bool ok = true;

			for (UUID entityUuid : scene->GetEntityOrder())
			{
				Entity entity = scene->FindEntityByUUID(entityUuid);
				if (!entity) continue;
				const uint64_t uuid = static_cast<uint64_t>(entity.GetUUID());
				const std::string name = entity.GetName();

				const bool hasSpriteAnim = entity.HasComponent<SpriteAnimator>();
				const bool hasAnim3D = entity.HasComponent<Animator3DComponent>();
				const bool hasUnifiedAnim = entity.HasComponent<AnimatorComponent>();

				if ((hasSpriteAnim && hasAnim3D) || ((hasSpriteAnim || hasAnim3D) && hasUnifiedAnim))
				{
					report.HasBlockingConflicts = true;
					report.Diagnostics.push_back({
						ConflictSeverity::BlockingError,
						"DUAL_ANIMATOR_CONFLICT",
						relPath, uuid, name,
						"Entity has multiple Animator components (SpriteAnimator + Animator3D or unified Animator). Resolve explicitly before migration."
					});
					ok = false;
				}
				else if (hasSpriteAnim)
				{
					AnimatorComponent converted = ConvertSpriteAnimator(
						entity.GetComponent<SpriteAnimator>(), relPath, uuid, name, report);
					entity.RemoveComponent<SpriteAnimator>();
					entity.AddOrReplaceComponent<AnimatorComponent>(std::move(converted));
					outChanged = true;
				}
				else if (hasAnim3D)
				{
					AnimatorComponent converted = ConvertAnimator3D(entity.GetComponent<Animator3DComponent>());
					entity.RemoveComponent<Animator3DComponent>();
					entity.AddOrReplaceComponent<AnimatorComponent>(std::move(converted));
					outChanged = true;
				}

				const bool hasP2D = entity.HasComponent<ParticleSystem2D>();
				const bool hasP3D = entity.HasComponent<ParticleSystem3D>();
				const bool hasUnifiedP = entity.HasComponent<ParticleSystemComponent>();
				if ((hasP2D && hasP3D) || ((hasP2D || hasP3D) && hasUnifiedP))
				{
					report.HasBlockingConflicts = true;
					report.Diagnostics.push_back({
						ConflictSeverity::BlockingError,
						"DUAL_PARTICLE_SYSTEM_CONFLICT",
						relPath, uuid, name,
						"Entity has multiple Particle System components (ParticleSystem2D + ParticleSystem3D or unified ParticleSystem). Resolve explicitly before migration."
					});
					ok = false;
				}
				else if (hasP2D)
				{
					ParticleSystemComponent converted = ConvertParticle2D(
						entity.GetComponent<ParticleSystem2D>(), upgradeSim);
					entity.RemoveComponent<ParticleSystem2D>();
					entity.AddOrReplaceComponent<ParticleSystemComponent>(std::move(converted));
					outChanged = true;
				}
				else if (hasP3D)
				{
					ParticleSystemComponent converted;
					if (ConvertParticle3D(entity.GetComponent<ParticleSystem3D>(), upgradeSim,
						relPath, uuid, name, converted, report))
					{
						entity.RemoveComponent<ParticleSystem3D>();
						entity.AddOrReplaceComponent<ParticleSystemComponent>(std::move(converted));
						outChanged = true;
					}
					else
					{
						ok = false;
					}
				}
			}

			return ok;
		}

		bool MigratePrefabOverridesYaml(YAML::Node& root, bool& outChanged)
		{
			// Remap ComponentTypeId / PropertyId inside PrefabInstance Overrides if present.
			if (!root || !root.IsMap()) return true;
			auto visitOverrides = [&](YAML::Node overrides)
			{
				if (!overrides || !overrides.IsSequence()) return;
				for (size_t i = 0; i < overrides.size(); ++i)
				{
					YAML::Node ov = overrides[i];
					if (!ov.IsMap() || !ov["ComponentTypeId"] || !ov["PropertyId"]) continue;
					uint64_t compId = ov["ComponentTypeId"].as<uint64_t>(0);
					uint64_t propId = ov["PropertyId"].as<uint64_t>(0);
					if (RemapLegacyPropertyOverrideId(compId, propId))
					{
						ov["ComponentTypeId"] = compId;
						ov["PropertyId"] = propId;
						outChanged = true;
					}
				}
			};
			if (root["Overrides"]) visitOverrides(root["Overrides"]);
			if (root["PrefabInstances"] && root["PrefabInstances"].IsSequence())
			{
				for (size_t i = 0; i < root["PrefabInstances"].size(); ++i)
				{
					if (root["PrefabInstances"][i]["Overrides"])
						visitOverrides(root["PrefabInstances"][i]["Overrides"]);
				}
			}
			return true;
		}

		void ScanScriptAdvisories(const std::filesystem::path& relPath, const std::string& content,
			MigrationReport& report)
		{
			const char* patterns[] = {
				"SpriteAnimator", "Animator3D", "ParticleSystem2D", "ParticleSystem3D", "AnimationStateMachine"
			};
			for (const char* pat : patterns)
			{
				if (content.find(pat) != std::string::npos)
				{
					report.ScriptAdvisories.push_back(
						relPath.generic_string() + ": references '" + pat
						+ "' (supported via compatibility facade; optionally migrate to unified Animator / ParticleSystem API)");
				}
			}
		}

	}

	bool AnimationParticleMigrator::HashFile(const std::filesystem::path& path,
		uint64_t& outHash, std::string& outError)
	{
		std::string data;
		if (!ReadFileText(path, data, outError))
			return false;
		outHash = HashBytesFnv1a(data);
		return true;
	}

	MigrationReport AnimationParticleMigrator::Run(const MigrationOptions& options)
	{
		MigrationReport report;
		report.EngineBaseline = std::string(Version::EngineBuildID);
		report.SceneSchemaVersion = Version::SceneFormatCurrent;

		if (options.ProjectRoot.empty() || !std::filesystem::exists(options.ProjectRoot))
		{
			report.Error = "Project root does not exist: " + options.ProjectRoot.string();
			return report;
		}

		// Collect deterministic sorted list of candidate files under ProjectRoot.
		std::error_code ec;
		const std::filesystem::path normRoot = std::filesystem::weakly_canonical(options.ProjectRoot, ec);
		const std::filesystem::path normStaging = options.StagingOutputDir.empty()
			? (normRoot / ".tomcat-migration-staging")
			: std::filesystem::weakly_canonical(options.StagingOutputDir, ec);
		const std::filesystem::path normBackup = options.BackupDir.empty()
			? (normStaging / "backup")
			: std::filesystem::weakly_canonical(options.BackupDir, ec);
		auto isUnder = [](const std::filesystem::path& candidate, const std::filesystem::path& dir)
		{
			if (dir.empty()) return false;
			const std::string c = candidate.generic_string();
			const std::string d = dir.generic_string();
			return c == d || (c.size() > d.size() && c.compare(0, d.size(), d) == 0 && c[d.size()] == '/');
		};
		std::vector<std::filesystem::path> allFiles;
		for (auto it = std::filesystem::recursive_directory_iterator(options.ProjectRoot, ec);
			!ec && it != std::filesystem::recursive_directory_iterator(); ++it)
		{
			if (!it->is_regular_file()) continue;
			const std::filesystem::path absCandidate = std::filesystem::weakly_canonical(it->path(), ec);
			if (isUnder(absCandidate, normStaging) || isUnder(absCandidate, normBackup))
				continue;
			const std::filesystem::path rel = std::filesystem::relative(it->path(), options.ProjectRoot, ec);
			const std::string relStr = rel.generic_string();
			if (relStr.rfind("Build/", 0) == 0 || relStr.rfind("Library/", 0) == 0
				|| relStr.rfind(".git/", 0) == 0 || relStr.rfind("obj/", 0) == 0 || relStr.rfind("bin/", 0) == 0
				|| relStr.rfind(".tomcat-migration", 0) == 0)
				continue;
			allFiles.push_back(rel);
		}
		std::sort(allFiles.begin(), allFiles.end());

		struct PendingWrite
		{
			std::filesystem::path RelativePath;
			uint64_t SourceHash = 0;
			uint64_t OutputHash = 0;
			std::string Kind;
			std::string ConvertedContent;
			bool Changed = false;
		};
		std::vector<PendingWrite> pending;

		for (const auto& relPath : allFiles)
		{
			const std::filesystem::path absPath = options.ProjectRoot / relPath;
			const std::string ext = relPath.extension().string();
			std::string content;
			if (!ReadFileText(absPath, content, report.Error))
				return report;
			const uint64_t srcHash = HashBytesFnv1a(content);

			if (ext == ".cs")
			{
				ScanScriptAdvisories(relPath, content, report);
				continue;
			}

			if (ext == ".tomcat")
			{
				auto scene = CreateRef<Scene>();
				const std::vector<uint8_t> bytes(content.begin(), content.end());
				if (!SceneArchiveCodec::Decode(bytes, scene, relPath.generic_string(), false))
				{
					report.HasBlockingConflicts = true;
					report.Diagnostics.push_back({
						ConflictSeverity::BlockingError, "SCENE_DECODE_FAILED",
						relPath, 0, {}, "Scene failed current-schema decode before migration"
					});
					continue;
				}
				bool changed = false;
				MigrateSceneEntitiesInPlace(scene, relPath, options.UpgradeSimulationBehavior, changed, report);
				std::string encoded, encErr;
				if (!SceneArchiveCodec::Encode(scene, encoded, encErr))
				{
					report.HasBlockingConflicts = true;
					report.Diagnostics.push_back({
						ConflictSeverity::BlockingError, "SCENE_ENCODE_FAILED",
						relPath, 0, {}, "Converted scene encode failed: " + encErr
					});
					continue;
				}
				// Also remap PrefabInstance Overrides in YAML if present.
				if (content.find("Overrides:") != std::string::npos)
				{
					YAML::Node doc = YAML::Load(encoded);
					if (MigratePrefabOverridesYaml(doc, changed))
					{
						YAML::Emitter out;
						out << doc;
						encoded = out.c_str();
					}
				}
				// Step 5: Validate converted scene decode + AssetReferenceVisitor!
				if (changed)
				{
					auto verifyScene = CreateRef<Scene>();
					const std::vector<uint8_t> verifyBytes(encoded.begin(), encoded.end());
					std::string visitErr;
					const YAML::Node verifyNode = YAML::Load(encoded);
					if (!SceneArchiveCodec::Decode(verifyBytes, verifyScene, relPath.generic_string(), false)
						|| !AssetReferenceVisitor::VisitScene(verifyNode,
							[](const SerializedAssetReference&) { return true; }, visitErr))
					{
						report.HasBlockingConflicts = true;
						report.Diagnostics.push_back({
							ConflictSeverity::BlockingError, "SCENE_VALIDATION_FAILED",
							relPath, 0, {}, "Converted scene failed validation: " + visitErr
						});
						continue;
					}
				}
				const uint64_t outHash = changed ? HashBytesFnv1a(encoded) : srcHash;
				report.Files.push_back({ relPath, srcHash, outHash, "Scene", changed });
				if (changed)
					pending.push_back({ relPath, srcHash, outHash, "Scene", std::move(encoded), true });
			}
			else if (ext == ".tcac" || content.find("TomCatAnimatorController:") != std::string::npos)
			{
				AnimatorControllerAsset controller;
				std::string err;
				if (!AnimatorControllerAssetCodec::Decode(content, controller, err))
				{
					if (ext == ".tcac")
					{
						report.HasBlockingConflicts = true;
						report.Diagnostics.push_back({
							ConflictSeverity::BlockingError, "CONTROLLER_DECODE_FAILED",
							relPath, 0, {}, "AnimatorController decode failed: " + err
						});
					}
					continue;
				}
				bool changed = (controller.Version != AnimatorControllerAssetSchemaVersionV2);
				AnimatorControllerAssetCodec::UpgradeToV2(controller);
				std::string encoded;
				if (!AnimatorControllerAssetCodec::Encode(controller, encoded, err))
				{
					report.HasBlockingConflicts = true;
					report.Diagnostics.push_back({
						ConflictSeverity::BlockingError, "CONTROLLER_ENCODE_FAILED",
						relPath, 0, {}, "Upgraded AnimatorController failed validation: " + err
					});
					continue;
				}
				AnimatorControllerAsset verify;
				if (!AnimatorControllerAssetCodec::Decode(encoded, verify, err))
				{
					report.HasBlockingConflicts = true;
					report.Diagnostics.push_back({
						ConflictSeverity::BlockingError, "CONTROLLER_VALIDATION_FAILED",
						relPath, 0, {}, "Upgraded AnimatorController decode validation failed: " + err
					});
					continue;
				}
				const uint64_t outHash = HashBytesFnv1a(encoded);
				changed = changed || (outHash != srcHash);
				report.Files.push_back({ relPath, srcHash, outHash, "AnimatorController", changed });
				if (changed)
					pending.push_back({ relPath, srcHash, outHash, "AnimatorController", std::move(encoded), true });
			}
		}

		if (report.HasBlockingConflicts)
		{
			report.Error = "Migration aborted due to blocking conflicts; inspect diagnostics report";
			return report;
		}

		if (options.AnalyzeOnly)
		{
			report.Succeeded = true;
			return report;
		}

		// Write isolated staging output + deterministic mapping table.
		const std::filesystem::path stagingDir = options.StagingOutputDir.empty()
			? (options.ProjectRoot / ".tomcat-migration-staging")
			: options.StagingOutputDir;
		std::filesystem::create_directories(stagingDir, ec);
		for (const auto& item : pending)
		{
			if (!WriteFileText(stagingDir / item.RelativePath, item.ConvertedContent, report.Error))
				return report;
		}

		// Persist deterministic mapping table in staging directory.
		{
			YAML::Emitter mapOut;
			mapOut << YAML::BeginMap
				<< YAML::Key << "EngineBaseline" << YAML::Value << report.EngineBaseline
				<< YAML::Key << "SceneSchemaVersion" << YAML::Value << report.SceneSchemaVersion
				<< YAML::Key << "UpgradeSimulationBehavior" << YAML::Value << options.UpgradeSimulationBehavior
				<< YAML::Key << "Files" << YAML::Value << YAML::BeginSeq;
			for (const auto& f : report.Files)
			{
				mapOut << YAML::BeginMap
					<< YAML::Key << "Path" << YAML::Value << f.RelativePath.generic_string()
					<< YAML::Key << "Kind" << YAML::Value << f.Kind
					<< YAML::Key << "Changed" << YAML::Value << f.Changed
					<< YAML::Key << "SourceHash" << YAML::Value << f.SourceHash
					<< YAML::Key << "OutputHash" << YAML::Value << f.OutputHash
					<< YAML::EndMap;
			}
			mapOut << YAML::EndSeq << YAML::EndMap;
			report.MappingTablePath = stagingDir / "migration-map.yaml";
			if (!WriteFileText(report.MappingTablePath, mapOut.c_str(), report.Error))
				return report;
		}

		if (!options.ApplyInPlace)
		{
			report.Succeeded = true;
			return report;
		}

		// Step 5: Concurrent modification check before applying!
		for (const auto& item : pending)
		{
			uint64_t currentHash = 0;
			if (!HashFile(options.ProjectRoot / item.RelativePath, currentHash, report.Error))
				return report;
			if (currentHash != item.SourceHash)
			{
				report.Error = "Source file changed concurrently since analysis: "
					+ item.RelativePath.generic_string();
				return report;
			}
		}

		// Step 6: Backup + recoverable transaction journal before applying in-place.
		const std::filesystem::path backupDir = options.BackupDir.empty()
			? (stagingDir / "backup")
			: options.BackupDir;
		std::filesystem::create_directories(backupDir, ec);
		report.JournalPath = backupDir / "migration-journal.yaml";

		{
			YAML::Emitter journal;
			journal << YAML::BeginMap
				<< YAML::Key << "State" << YAML::Value << "IN_PROGRESS"
				<< YAML::Key << "ProjectRoot" << YAML::Value << options.ProjectRoot.generic_string()
				<< YAML::Key << "BackupDir" << YAML::Value << backupDir.generic_string()
				<< YAML::Key << "Entries" << YAML::Value << YAML::BeginSeq;
			for (const auto& item : pending)
			{
				std::string origBytes;
				if (!ReadFileText(options.ProjectRoot / item.RelativePath, origBytes, report.Error))
					return report;
				if (!WriteFileText(backupDir / item.RelativePath, origBytes, report.Error))
					return report;
				journal << YAML::BeginMap
					<< YAML::Key << "RelativePath" << YAML::Value << item.RelativePath.generic_string()
					<< YAML::Key << "SourceHash" << YAML::Value << item.SourceHash
					<< YAML::Key << "OutputHash" << YAML::Value << item.OutputHash
					<< YAML::EndMap;
			}
			journal << YAML::EndSeq << YAML::EndMap;
			if (!WriteFileText(report.JournalPath, journal.c_str(), report.Error))
				return report;
		}

		for (const auto& item : pending)
		{
			if (!WriteFileText(options.ProjectRoot / item.RelativePath, item.ConvertedContent, report.Error))
				return report;
		}

		// Mark journal COMMITTED.
		{
			std::string jText;
			if (ReadFileText(report.JournalPath, jText, report.Error))
			{
				YAML::Node jNode = YAML::Load(jText);
				jNode["State"] = "COMMITTED";
				YAML::Emitter out;
				out << jNode;
				(void)WriteFileText(report.JournalPath, out.c_str(), report.Error);
			}
		}

		report.Succeeded = true;
		return report;
	}

	bool AnimationParticleMigrator::RecoverFromJournal(const std::filesystem::path& journalPath,
		std::string& outError)
	{
		outError.clear();
		std::string text;
		if (!ReadFileText(journalPath, text, outError))
			return false;
		try
		{
			const YAML::Node root = YAML::Load(text);
			if (!root || !root.IsMap() || !root["ProjectRoot"] || !root["BackupDir"] || !root["Entries"])
			{
				outError = "Migration journal is malformed";
				return false;
			}
			const std::filesystem::path projectRoot = root["ProjectRoot"].as<std::string>();
			const std::filesystem::path backupDir = root["BackupDir"].as<std::string>();
			const YAML::Node entries = root["Entries"];
			for (size_t i = 0; i < entries.size(); ++i)
			{
				const std::filesystem::path rel = entries[i]["RelativePath"].as<std::string>();
				std::string backupContent;
				if (!ReadFileText(backupDir / rel, backupContent, outError))
					return false;
				if (!WriteFileText(projectRoot / rel, backupContent, outError))
					return false;
			}
			YAML::Node updated = YAML::Load(text);
			updated["State"] = "ROLLED_BACK";
			YAML::Emitter out;
			out << updated;
			return WriteFileText(journalPath, out.c_str(), outError);
		}
		catch (const std::exception& e)
		{
			outError = e.what();
			return false;
		}
	}

}
