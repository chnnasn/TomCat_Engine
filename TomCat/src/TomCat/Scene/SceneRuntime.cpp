#include "tcpch.h"
#include "TomCat/Gameplay/VfxGraph.h"
#include "TomCat/Gameplay/PhysicsRecorder.h"
#include "TomCat/Scripting/ActionBridge.h"
#include "Scene.h"
#include "SceneInternal.h"

#include "TomCat/Audio/AudioSceneRuntime.h"
#include "TomCat/Asset/Advanced2DAuthoringAssets.h"
#include "TomCat/Asset/AssetManager.h"

#include "Components.h"
#include "TomCat/Renderer/PixelPerfect.h"
#include "Advanced2D.h"
#include "SpriteAnimation.h"
#include "TomCat/Scripting/ScriptEngine.h"
#include "TomCat/Renderer/Renderer2D.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/PostProcessPipeline.h"
#include "TomCat/Renderer/OutputGraph.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Math/Math.h"
#include "Entity.h"
#include "EntityNameIndex.h"
#include "SceneInstanceManager.h"
#include "SplinePath.h"
#include "TomCat/Core/RuntimeBatchBuffer.h"
#include "Serialization/ComponentCodecs.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iterator>
#include <limits>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

// Box2D
#include "box2d/b2_world.h"
#include "box2d/b2_body.h"
#include "box2d/b2_circle_shape.h"
#include "box2d/b2_contact.h"
#include "box2d/b2_fixture.h"
#include "box2d/b2_distance_joint.h"
#include "box2d/b2_joint.h"
#include "box2d/b2_polygon_shape.h"
#include "box2d/b2_revolute_joint.h"
#include "box2d/b2_weld_joint.h"
#include "box2d/b2_world_callbacks.h"

namespace TomCat {
	struct RuntimePathState
	{
		struct Path
		{
			SplinePathComponent Source;
			SplinePath Curve;
			bool Published = false;
			uint64_t Seen = 0;

			bool Matches(const SplinePathComponent& sp, const Transform& tr) const
			{
				return Seen && Curve.RootTranslation == tr._Translation && Curve.RootRotation == tr._Rotation
					&& Curve.RootScale == tr._Scale && Source.Interpolation == sp.Interpolation
					&& Source.Closed == sp.Closed && Source.SubdivisionsPerSegment == sp.SubdivisionsPerSegment
					&& Source.Points == sp.Points && Source.Events == sp.Events;
			}
		};
		std::unordered_map<uint64_t, Path> Paths;
		uint64_t Tick = 0;
		std::deque<RuntimeBatchCommand> Inbox;
		std::vector<std::pair<UUID, float>> Targets;
		uint64_t MarkerPublication = 0;
	};

	using namespace SceneDetail;

	namespace {

		class ScriptFixedStepScope final
		{
		public:
			ScriptFixedStepScope(Scripting::ScriptEngine& engine, uint64_t sceneSessionId)
				: m_Engine(engine), m_SceneSessionId(sceneSessionId),
				m_Active(sceneSessionId == 0 || engine.BeginFixedStep(sceneSessionId))
			{
			}

			~ScriptFixedStepScope()
			{
				if (m_SceneSessionId != 0 && m_Active)
					m_Engine.EndFixedStep(m_SceneSessionId);
			}

			ScriptFixedStepScope(const ScriptFixedStepScope&) = delete;
			ScriptFixedStepScope& operator=(const ScriptFixedStepScope&) = delete;

			explicit operator bool() const { return m_Active; }

		private:
			Scripting::ScriptEngine& m_Engine;
			uint64_t m_SceneSessionId = 0;
			bool m_Active = false;
		};

	}

	namespace {

		bool TryNormalizeDirection(const glm::vec3& value, glm::vec3& direction)
		{
			if (!IsFinite(value))
				return false;
			const float lengthSquared = glm::dot(value, value);
			constexpr float minimumLengthSquared = 1.0e-12f;
			if (!std::isfinite(lengthSquared)
				|| lengthSquared <= minimumLengthSquared)
				return false;
			direction = value / std::sqrt(lengthSquared);
			return IsFinite(direction);
		}

		glm::vec3 RemoveScaleReflection(const glm::vec3& axis, float scale)
		{
			// Camera scale never changes its pose. The sign is still useful metadata:
			// remove the reflection before orthogonalizing the render-matrix axes.
			return axis * (std::isfinite(scale) && std::signbit(scale)
				? -1.0f : 1.0f);
		}

		glm::mat4 MakeScaleFreeCameraTransform(const glm::mat4& renderTransform,
			const Transform& authoredTransform)
		{
			const glm::mat4 referenceRotation = Math::ComposeTransform(glm::vec3(0.0f),
				authoredTransform._Rotation, glm::vec3(1.0f));
			const glm::vec3 referenceRight(referenceRotation[0]);
			const glm::vec3 referenceUp(referenceRotation[1]);
			const glm::vec3 referenceForward(referenceRotation[2]);

			const glm::vec3 sourceRight = RemoveScaleReflection(
				glm::vec3(renderTransform[0]), authoredTransform._Scale.x);
			const glm::vec3 sourceUp = RemoveScaleReflection(
				glm::vec3(renderTransform[1]), authoredTransform._Scale.y);
			const glm::vec3 sourceForward = RemoveScaleReflection(
				glm::vec3(renderTransform[2]), authoredTransform._Scale.z);

			// A camera looks along local +Z. Preserve that direction first, then make
			// +Y orthogonal to it and derive +X = +Y x +Z. This keeps the camera basis
			// right-handed even when the hierarchy introduces non-uniform scale/shear.
			glm::vec3 forward;
			if (!TryNormalizeDirection(sourceForward, forward)
				&& !TryNormalizeDirection(glm::cross(sourceRight, sourceUp), forward)
				&& !TryNormalizeDirection(referenceForward, forward))
				forward = glm::vec3(0.0f, 0.0f, 1.0f);

			glm::vec3 up;
			const glm::vec3 projectedUp = sourceUp
				- forward * glm::dot(sourceUp, forward);
			if (!TryNormalizeDirection(projectedUp, up)
				&& !TryNormalizeDirection(glm::cross(forward, sourceRight), up))
			{
				const glm::vec3 projectedReferenceUp = referenceUp
					- forward * glm::dot(referenceUp, forward);
				if (!TryNormalizeDirection(projectedReferenceUp, up))
				{
					const glm::vec3 fallbackUp = std::abs(forward.y) < 0.999f
						? glm::vec3(0.0f, 1.0f, 0.0f)
						: glm::vec3(1.0f, 0.0f, 0.0f);
					TryNormalizeDirection(fallbackUp
						- forward * glm::dot(fallbackUp, forward), up);
				}
			}

			glm::vec3 right;
			if (!TryNormalizeDirection(glm::cross(up, forward), right))
			{
				// The branches above guarantee a finite, non-parallel up direction. Keep
				// a deterministic final fallback for malformed authoring data.
				right = referenceRight;
				if (!TryNormalizeDirection(right, right))
					right = glm::vec3(1.0f, 0.0f, 0.0f);
			}
			TryNormalizeDirection(glm::cross(forward, right), up);

			glm::mat4 cameraTransform(1.0f);
			cameraTransform[0] = glm::vec4(right, 0.0f);
			cameraTransform[1] = glm::vec4(up, 0.0f);
			cameraTransform[2] = glm::vec4(forward, 0.0f);
			cameraTransform[3] = glm::vec4(glm::vec3(renderTransform[3]), 1.0f);
			return cameraTransform;
		}

	}

	namespace SceneDetail {

		void HydrateSpriteAnimatorController(SpriteAnimator& animator)
		{
			if (static_cast<uint64_t>(animator.ControllerHandle) != 0)
			{
				std::string controllerError;
				auto& assets = AssetManager::Get();
				std::vector<uint8_t> controllerBytes;
				AssetType controllerType = AssetType::None;
				AnimatorControllerAsset controller;
				if (!assets.ReadAssetBytes(animator.ControllerHandle,
					controllerBytes, &controllerType)
					|| controllerType != AssetType::AnimatorController)
					controllerError = "controller asset is missing or has the wrong type";
				else if (!AnimatorControllerAssetCodec::Decode(controllerBytes,
					controller, controllerError))
				{
				}
				else
				{
					std::vector<SpriteAnimationClip> clips;
					std::vector<AnimatorState> states;
					std::unordered_map<uint64_t, std::string> clipNamesByHandle;
					std::unordered_map<std::string, uint64_t> handlesByClipName;
					states.reserve(controller.States.size());
					for (const AnimatorControllerAsset::State& sourceState
						: controller.States)
					{
						const uint64_t rawClip = static_cast<uint64_t>(
							sourceState.ClipHandle);
						std::string clipName;
						if (const auto cached = clipNamesByHandle.find(rawClip);
							cached != clipNamesByHandle.end())
							clipName = cached->second;
						else
						{
							std::vector<uint8_t> clipBytes;
							AssetType clipType = AssetType::None;
							AnimationClipAsset clipAsset;
							if (!assets.ReadAssetBytes(sourceState.ClipHandle,
								clipBytes, &clipType)
								|| clipType != AssetType::AnimationClip)
							{
								controllerError = "state '" + sourceState.Name
									+ "' references a missing Animation Clip";
								break;
							}
							if (!AnimationClipAssetCodec::Decode(clipBytes,
								clipAsset, controllerError))
								break;
							clipName = clipAsset.Clip.Name;
							if (const auto duplicate = handlesByClipName.find(clipName);
								duplicate != handlesByClipName.end()
								&& duplicate->second != rawClip)
							{
								controllerError = "controller references different clips named '"
									+ clipName + "'";
								break;
							}
							clipNamesByHandle.emplace(rawClip, clipName);
							handlesByClipName.emplace(clipName, rawClip);
							clips.push_back(std::move(clipAsset.Clip));
						}
						states.push_back({ sourceState.Name, clipName,
							sourceState.Speed });
					}
					if (controllerError.empty())
					{
						animator.Clips = std::move(clips);
						animator.Parameters = controller.Parameters;
						animator.States = std::move(states);
						animator.Transitions = controller.Transitions;
						animator.InitialState = controller.InitialState;
						animator.InitialClip = animator.Clips.empty()
							? std::string{} : animator.Clips.front().Name;
					}
				}
				if (!controllerError.empty())
					TC_Core_Warn("Could not load Animator Controller {0}: {1}",
						static_cast<uint64_t>(animator.ControllerHandle),
						controllerError);
			}
		}

	}

	namespace {

		void InitializeSpriteAnimations(Scene& scene, entt::registry& registry)
		{
			auto view = registry.view<SpriteAnimator, SpriteRenderer>();
			for (const entt::entity entity : view)
			{
				auto [animator, renderer] =
					view.get<SpriteAnimator, SpriteRenderer>(entity);
				HydrateSpriteAnimatorController(animator);
				if (!scene.IsActiveInHierarchy(Entity(entity, &scene)))
					continue;
				SpriteAnimatorRuntime::Initialize(animator, renderer);
			}
		}

		void UpdateSpriteAnimations(Scene& scene, entt::registry& registry,
			double deltaSeconds)
		{
			auto view = registry.view<SpriteAnimator, SpriteRenderer>();
			for (const entt::entity entity : view)
			{
				if (!scene.IsActiveInHierarchy(Entity(entity, &scene)))
					continue;
				auto [animator, renderer] =
					view.get<SpriteAnimator, SpriteRenderer>(entity);
				SpriteAnimatorRuntime::Update(animator, renderer, deltaSeconds);
			}
		}

		void ResetSpriteAnimations(entt::registry& registry)
		{
			for (const entt::entity entity : registry.view<SpriteAnimator>())
				SpriteAnimatorRuntime::Reset(registry.get<SpriteAnimator>(entity));
		}

		void InitializeParticleSystems(Scene& scene, entt::registry& registry)
		{
			for (const entt::entity entity : registry.view<ParticleSystem2D>())
			{
				auto& system = registry.get<ParticleSystem2D>(entity);
				ParticleSystem2DRuntime::Reset(system);
				if (system.PlayOnStart
					&& scene.IsActiveInHierarchy(Entity(entity, &scene)))
					ParticleSystem2DRuntime::Play(system);
			}
		}

		void UpdateParticleSystems(Scene& scene, entt::registry& registry,
			float deltaSeconds)
		{
			for (const entt::entity entity : registry.view<ParticleSystem2D>())
			{
				if (!scene.IsActiveInHierarchy(Entity(entity, &scene)))
					continue;
				ParticleSystem2DRuntime::Update(
					registry.get<ParticleSystem2D>(entity), deltaSeconds);
			}
		}

		void ResetParticleSystems(entt::registry& registry)
		{
			for (const entt::entity entity : registry.view<ParticleSystem2D>())
				ParticleSystem2DRuntime::Reset(
					registry.get<ParticleSystem2D>(entity));
			for (const entt::entity entity : registry.view<ParticleSystemComponent>())
			{
				auto& ps = registry.get<ParticleSystemComponent>(entity);
				ps.Runtime.EditorPreviewActive = false;
				ParticleCore::Reset(ps.Runtime.Simulation, ps.Config);
			}
		}

		void HydrateUnifiedAnimatorController(AnimatorComponent& animator)
		{
			auto& rt = animator.Runtime;
			auto& assets = AssetManager::Get();
			if (static_cast<uint64_t>(animator.ControllerHandle) != 0)
			{
				const uint64_t ctrlRev = assets.GetAssetImportRevision(animator.ControllerHandle);
				if (rt.BoundController == animator.ControllerHandle
					&& rt.BoundControllerRevision == ctrlRev
					&& rt.Graph.Graph != nullptr)
					return;

				std::vector<uint8_t> controllerBytes;
				AssetType controllerType = AssetType::None;
				AnimatorControllerAsset controller;
				std::string controllerError;
				if (!assets.ReadAssetBytes(animator.ControllerHandle, controllerBytes, &controllerType)
					|| controllerType != AssetType::AnimatorController)
				{
					rt.Graph.LastDiagnostic = "Animator Controller asset is missing or wrong type";
					return;
				}
				if (!AnimatorControllerAssetCodec::Decode(controllerBytes, controller, controllerError))
				{
					rt.Graph.LastDiagnostic = controllerError;
					return;
				}
				if (controller.TargetKind != animator.BindingKind)
				{
					rt.Graph.LastDiagnostic = "Animator Controller TargetKind does not match component BindingKind";
					return;
				}

				uint64_t depRev = 0;
				rt.HydratedSpriteClips.clear();
				rt.HydratedClipHandleToIndex.clear();

				auto build = controller.BuildGraph(ctrlRev);
				for (size_t i = 0; i < build.States.size(); ++i)
				{
					auto& st = build.States[i];
					const auto& srcState = controller.States[i];
					if (controller.TargetKind == AnimatorTargetKind::Sprite)
					{
						const uint64_t rawClip = static_cast<uint64_t>(srcState.ClipHandle);
						depRev ^= assets.GetAssetImportRevision(srcState.ClipHandle) + 0x9e3779b9ULL + (depRev << 6) + (depRev >> 2);
						if (!rt.HydratedClipHandleToIndex.contains(rawClip))
						{
							std::vector<uint8_t> clipBytes;
							AssetType clipType = AssetType::None;
							AnimationClipAsset clipAsset;
							if (!assets.ReadAssetBytes(srcState.ClipHandle, clipBytes, &clipType)
								|| clipType != AssetType::AnimationClip
								|| !AnimationClipAssetCodec::Decode(clipBytes, clipAsset, controllerError))
							{
								rt.Graph.LastDiagnostic = "Missing or invalid Animation Clip in state '" + srcState.Name + "'";
								return;
							}
							const uint32_t idx = static_cast<uint32_t>(rt.HydratedSpriteClips.size());
							rt.HydratedClipHandleToIndex.emplace(rawClip, idx);
							rt.HydratedSpriteClips.push_back(std::move(clipAsset.Clip));
						}
						st.Motion.Kind = AnimatorMotionKind::SpriteClipAsset;
						st.Motion.Asset = srcState.ClipHandle;
						st.Motion.Name = rt.HydratedSpriteClips[rt.HydratedClipHandleToIndex[rawClip]].Name;
						st.Clip = st.Motion.Name;
					}
				}
				build.DependencyRevision = depRev;

				const AnimatorGraphCache::Key cacheKey{
					static_cast<uint64_t>(animator.ControllerHandle),
					build.SchemaVersion, ctrlRev, depRev
				};
				Ref<const CompiledAnimatorGraph> compiled = AnimatorGraphCache::Find(cacheKey);
				if (!compiled)
				{
					auto fresh = CreateRef<CompiledAnimatorGraph>();
					if (!CompiledAnimatorGraph::Compile(build, *fresh, controllerError))
					{
						rt.Graph.LastDiagnostic = controllerError;
						return;
					}
					AnimatorGraphCache::Store(cacheKey, fresh);
					compiled = std::move(fresh);
				}
				AnimatorCore::BindGraph(rt.Graph, compiled);
				rt.Graph.ClipOverrides = animator.ClipOverrides;
				rt.BoundController = animator.ControllerHandle;
				rt.BoundControllerRevision = ctrlRev;
				rt.BoundDependencyRevision = depRev;
				return;
			}

			// No external controller: compile embedded Sprite graph if present.
			if (animator.BindingKind == AnimatorTargetKind::Sprite && !animator.EmbeddedStates.empty()
				&& !rt.Graph.Graph)
			{
				AnimatorGraphBuildInput build;
				build.TargetKind = AnimatorTargetKind::Sprite;
				build.InitialStateName = animator.EmbeddedInitialState;
				build.Parameters = animator.EmbeddedParameters;
				build.States = animator.EmbeddedStates;
				build.Transitions = animator.EmbeddedTransitions;
				auto compiled = CreateRef<CompiledAnimatorGraph>();
				std::string err;
				if (CompiledAnimatorGraph::Compile(build, *compiled, err))
				{
					AnimatorCore::BindGraph(rt.Graph, compiled);
					rt.Graph.ClipOverrides = animator.ClipOverrides;
				}
				else
				{
					rt.Graph.LastDiagnostic = err;
				}
			}
		}

		const SpriteAnimationClip* ResolveUnifiedSpriteClip(const AnimatorComponent& animator,
			const AnimatorMotionRef& motion, uint32_t* outIndex = nullptr)
		{
			if (motion.IsEmpty()) return nullptr;
			if (motion.Kind == AnimatorMotionKind::SpriteClipAsset && static_cast<uint64_t>(motion.Asset) != 0)
			{
				const auto it = animator.Runtime.HydratedClipHandleToIndex.find(static_cast<uint64_t>(motion.Asset));
				if (it != animator.Runtime.HydratedClipHandleToIndex.end()
					&& it->second < animator.Runtime.HydratedSpriteClips.size())
				{
					if (outIndex) *outIndex = it->second;
					return &animator.Runtime.HydratedSpriteClips[it->second];
				}
			}
			for (size_t i = 0; i < animator.EmbeddedClips.size(); ++i)
			{
				if ((motion.EntryId != 0 && animator.EmbeddedClips[i].EntryId == motion.EntryId)
					|| (!motion.Name.empty() && animator.EmbeddedClips[i].Name == motion.Name))
				{
					if (outIndex) *outIndex = static_cast<uint32_t>(i);
					return &animator.EmbeddedClips[i];
				}
			}
			return nullptr;
		}

		AnimatorCore::MotionQueryFn MakeUnifiedSpriteMotionQuery(AnimatorComponent& animator)
		{
			return [&animator](const AnimatorMotionRef& motion) -> AnimatorMotionMetrics
			{
				AnimatorMotionMetrics metrics;
				uint32_t idx = CompiledAnimatorGraph::InvalidIndex;
				const SpriteAnimationClip* clip = ResolveUnifiedSpriteClip(animator, motion, &idx);
				if (!clip && motion.Kind == AnimatorMotionKind::SpriteClipAsset && static_cast<uint64_t>(motion.Asset) != 0)
				{
					// Lazy-load standalone Sprite AnimationClip asset (direct motion or clip override).
					std::vector<uint8_t> bytes;
					AssetType type = AssetType::None;
					AnimationClipAsset asset;
					std::string err;
					if (AssetManager::Get().ReadAssetBytes(motion.Asset, bytes, &type)
						&& type == AssetType::AnimationClip
						&& AnimationClipAssetCodec::Decode(bytes, asset, err))
					{
						idx = static_cast<uint32_t>(animator.Runtime.HydratedSpriteClips.size());
						animator.Runtime.HydratedClipHandleToIndex.emplace(static_cast<uint64_t>(motion.Asset), idx);
						animator.Runtime.HydratedSpriteClips.push_back(std::move(asset.Clip));
						clip = &animator.Runtime.HydratedSpriteClips.back();
					}
				}
				if (!clip || !SpriteAnimatorRuntime::IsPlayable(*clip))
					return metrics;
				metrics.Playable = true;
				metrics.DurationSeconds = SpriteAnimatorRuntime::ClipDuration(*clip);
				metrics.DefaultLoop = clip->Loop;
				metrics.ResolvedIndex = idx;
				return metrics;
			};
		}

		void ApplyUnifiedSpriteFrame(AnimatorComponent& animator, SpriteRenderer& renderer)
		{
			const SpriteAnimationClip* clip = ResolveUnifiedSpriteClip(animator, animator.Runtime.Graph.ActiveMotion);
			if (!clip) return;
			uint32_t frameIdx = 0;
			double frameElapsed = 0.0;
			SpriteAnimatorRuntime::SampleSpriteFrame(*clip,
				animator.Runtime.Graph.Clock.LoopTime,
				animator.Runtime.Graph.ActiveLoop,
				frameIdx, frameElapsed);
			animator.Runtime.CurrentFrameIndex = frameIdx;
			animator.Runtime.CurrentFrameElapsed = frameElapsed;
			SpriteAnimatorRuntime::ApplySpriteOutput(*clip, frameIdx, renderer);
		}

		void InitializeUnifiedAnimators(Scene& scene, entt::registry& registry)
		{
			for (const entt::entity entity : registry.view<AnimatorComponent>())
			{
				auto& anim = registry.get<AnimatorComponent>(entity);
				anim.Runtime = {};
				if (anim.BindingKind == AnimatorTargetKind::Sprite) HydrateUnifiedAnimatorController(anim);
				if (!scene.IsActiveInHierarchy(Entity(entity, &scene)))
					continue;
				if (anim.BindingKind == AnimatorTargetKind::Sprite)
				{
					auto* sr = registry.try_get<SpriteRenderer>(entity);
					if (!sr)
					{
						anim.Runtime.Graph.LastDiagnostic = "Sprite Animator requires a SpriteRenderer on the same Entity";
						continue;
					}
					AnimatorMotionRef def = anim.DefaultMotion;
					if (def.IsEmpty() && !anim.EmbeddedClips.empty())
					{
						def.Kind = AnimatorMotionKind::EmbeddedSpriteClip;
						def.Name = anim.EmbeddedClips.front().Name;
						def.EntryId = anim.EmbeddedClips.front().EntryId;
					}
					AnimatorCore::Initialize(anim.Runtime.Graph, anim.Enabled, anim.PlayOnStart,
						def, anim.LoopOverride, MakeUnifiedSpriteMotionQuery(anim));
					ApplyUnifiedSpriteFrame(anim, *sr);
				}
			}
		}

		void UpdateUnifiedSpriteAnimators(Scene& scene, entt::registry& registry, double deltaSeconds)
		{
			for (const entt::entity entity : registry.view<AnimatorComponent, SpriteRenderer>())
			{
				auto& anim = registry.get<AnimatorComponent>(entity);
				if (anim.BindingKind != AnimatorTargetKind::Sprite || !anim.Enabled)
					continue;
				if (!scene.IsActiveInHierarchy(Entity(entity, &scene)))
					continue;
				auto& sr = registry.get<SpriteRenderer>(entity);
				if (!anim.Runtime.Graph.Initialized)
				{
					HydrateUnifiedAnimatorController(anim);
					AnimatorMotionRef def = anim.DefaultMotion;
					if (def.IsEmpty() && !anim.EmbeddedClips.empty())
					{
						def.Kind = AnimatorMotionKind::EmbeddedSpriteClip;
						def.Name = anim.EmbeddedClips.front().Name;
						def.EntryId = anim.EmbeddedClips.front().EntryId;
					}
					AnimatorCore::Initialize(anim.Runtime.Graph, anim.Enabled, anim.PlayOnStart,
						def, anim.LoopOverride, MakeUnifiedSpriteMotionQuery(anim));
					ApplyUnifiedSpriteFrame(anim, sr);
				}
				if (AnimatorCore::Tick(anim.Runtime.Graph, deltaSeconds, anim.Speed,
					anim.LoopOverride, MakeUnifiedSpriteMotionQuery(anim)))
				{
					ApplyUnifiedSpriteFrame(anim, sr);
				}
			}
		}

		void ResetUnifiedAnimators(entt::registry& registry)
		{
			for (const entt::entity entity : registry.view<AnimatorComponent>())
				registry.get<AnimatorComponent>(entity).Runtime = {};
		}

		void InitializeUnifiedParticleSystems(Scene& scene, entt::registry& registry)
		{
			for (const entt::entity entity : registry.view<ParticleSystemComponent>())
			{
				auto& ps = registry.get<ParticleSystemComponent>(entity);
				ps.Runtime.EditorPreviewActive = false;
				ParticleCore::Reset(ps.Runtime.Simulation, ps.Config);
				if (ps.Config.PlayOnStart && scene.IsActiveInHierarchy(Entity(entity, &scene)))
					ParticleCore::Initialize(ps.Runtime.Simulation, ps.Config);
			}
		}

		void UpdateUnifiedParticleSystems(Scene& scene, entt::registry& registry, float deltaSeconds)
		{
			for (const entt::entity entity : registry.view<ParticleSystemComponent>())
			{
				Entity e(entity, &scene);
				if (!scene.IsActiveInHierarchy(e))
					continue;
				auto& ps = registry.get<ParticleSystemComponent>(entity);
				const bool worldSpace = ps.Config.SimulationSpace == ParticleSimulationSpace::World;
				const glm::mat4 world = worldSpace && e.HasComponent<Transform>()
					? scene.GetRuntimeRenderTransform(e.GetUUID()) : glm::mat4(1.0f);
				ParticleCore::Tick(ps.Runtime.Simulation, ps.Config, deltaSeconds,
					worldSpace ? &world : nullptr, false);
			}
		}

		void UpdateParticlePreviews(Scene& scene, entt::registry& registry,
			float deltaSeconds)
		{
			const float previewDelta = std::clamp(deltaSeconds, 0.0f, 0.1f);
			for (const entt::entity entity : registry.view<ParticleSystem2D>())
			{
				auto& system = registry.get<ParticleSystem2D>(entity);
				if (!system.RuntimeInitialized
					|| !scene.IsVisibleInEditorScene(Entity(entity, &scene)))
					continue;
				ParticleSystem2DRuntime::Update(system, previewDelta);
			}
			for (const entt::entity entity : registry.view<ParticleSystemComponent>())
			{
				Entity e(entity, &scene);
				auto& ps = registry.get<ParticleSystemComponent>(entity);
				if (!ps.Runtime.EditorPreviewActive || !scene.IsVisibleInEditorScene(e))
					continue;
				const bool worldSpace = ps.Config.SimulationSpace == ParticleSimulationSpace::World;
				const glm::mat4 world = worldSpace && e.HasComponent<Transform>()
					? scene.GetRuntimeRenderTransform(e.GetUUID()) : glm::mat4(1.0f);
				ParticleCore::Tick(ps.Runtime.Simulation, ps.Config, previewDelta,
					worldSpace ? &world : nullptr, true);
			}
		}

	}

	void Scene::SetRuntimeEntityBatchCreatedCallback(
		RuntimeEntityBatchCreatedCallback callback)
	{
		m_RuntimeEntityBatchCreatedCallback = std::move(callback);
	}

	void Scene::ArmRuntimeScriptBatchCallback()
	{
		const uint64_t runtimeGeneration = m_RuntimeSessionGeneration;
		SetRuntimeEntityBatchCreatedCallback(
			[this, runtimeGeneration](std::span<const UUID> entityIDs)
			{
				if (!m_RuntimeRunning || m_ScriptSceneSessionID != 0
					|| runtimeGeneration != m_RuntimeSessionGeneration)
					return;

				const bool hasManagedAttachments = std::any_of(entityIDs.begin(),
					entityIDs.end(), [this](UUID entityID)
					{
						Entity entity = FindEntityByUUID(entityID);
						return entity && entity.HasComponent<CSharpScripts>()
							&& !entity.GetComponent<CSharpScripts>().Scripts.empty();
					});
				if (!hasManagedAttachments)
					return;

				m_ScriptSceneSessionID =
					Scripting::ScriptEngine::Get().StartSceneForRuntimeBatch(
						*this, runtimeGeneration, entityIDs);
				if (m_ScriptSceneSessionID != 0)
					return;

				TC_Core_Error("A scripted runtime entity batch was rolled back because the managed runtime or current project assembly is unavailable");
				// StartSceneCore replaces the lazy callback while attempting its
				// transaction and clears it on failure. Re-arm so a later valid batch
				// can retry without restarting the native Scene.
				if (m_RuntimeRunning && runtimeGeneration == m_RuntimeSessionGeneration)
					ArmRuntimeScriptBatchCallback();
			});
	}

	void Scene::QueueRuntimeEntityBatchCreated(std::vector<UUID> entityIDs)
	{
		if (!m_RuntimeRunning || entityIDs.empty())
			return;
		for (UUID entityID : entityIDs)
		{
			if (static_cast<uint64_t>(entityID) != 0 && FindEntityByUUID(entityID))
				m_PendingRuntimeEntityCreates.push_back(entityID);
		}
		if (!m_PendingRuntimeEntityCreates.empty())
			m_HasRuntimePhysicsDefinition = false;
	}

	void Scene::InvalidateRuntimePhysicsDefinitionScan()
	{
		if (m_RuntimeRunning)
		{
			m_RuntimePhysicsDefinitionScanRequired = true;
		}
	}

	void Scene::NotifyRuntimeComponentEdited()
	{
		InvalidateRuntimePhysicsDefinitionScan();
	}

	void Scene::FlushPendingRuntimeEntityCreates()
	{
		// This public entry point can be reached directly from ScriptEngine after
		// managed OnCreate. Treat the preceding code as an unobservable component
		// write phase before entering the shared Scene safe point.
		InvalidateRuntimePhysicsDefinitionScan();
		FlushPendingRuntimeEntityCreatesAtSafePoint();
	}

	void Scene::FlushPendingRuntimeEntityCreatesAtSafePoint()
	{
		if (!m_RuntimeRunning)
		{
			m_PendingRuntimeEntityCreates.clear();
			return;
		}
		if (m_FlushingRuntimeEntityCreates) return;
		if (m_SceneInstances) m_SceneInstances->FlushPendingUnloads(*this);
		if (m_PendingRuntimeEntityCreates.empty())
			return;
		// This function is the authoritative safe-point commit. Never expose a
		// just-created entity to managed OnCreate until its physics proxies exist.
		// Keep the pending batch intact when physics cannot be synchronized so the
		// next safe point can retry instead of silently losing lifecycle delivery.
		if (!SynchronizeRuntimePhysicsDefinitions())
		{
			TC_Core_Error("Could not synchronize runtime physics before delivering a created-entity batch");
			return;
		}

		std::vector<UUID> batch;
		batch.swap(m_PendingRuntimeEntityCreates);
		batch.erase(std::remove_if(batch.begin(), batch.end(), [this](UUID entityID)
		{
			return !FindEntityByUUID(entityID);
		}), batch.end());
		if (batch.empty())
			return;

		// Copy the callback before invoking it. Lazy managed-runtime startup
		// replaces this callback from inside the call, and the active target must
		// remain alive until it returns.
		RuntimeEntityBatchCreatedCallback callback =
			m_RuntimeEntityBatchCreatedCallback;
		if (!callback)
		{
			const bool hasManagedAttachments = std::any_of(batch.begin(), batch.end(),
				[this](UUID entityID)
				{
					Entity entity = FindEntityByUUID(entityID);
					return entity && entity.HasComponent<CSharpScripts>()
						&& !entity.GetComponent<CSharpScripts>().Scripts.empty();
				});
			if (!hasManagedAttachments)
				return;

			// This is a defensive invariant path (normal runtime startup always
			// installs either a lazy or active callback). Never leave scripted
			// entities alive without their managed lifecycle.
			TC_Core_Error("Discarding a scripted runtime entity batch because no managed batch callback is installed");
			++m_RuntimeEntityBatchFailureSerial;
			for (UUID entityID : batch)
			{
				Entity entity = FindEntityByUUID(entityID);
				if (entity && entity.HasComponent<CSharpScripts>())
					entity.RemoveComponent<CSharpScripts>();
			}
			GetSceneInstances().RollbackCreatedRoots(*this, batch);
			for (auto iterator = batch.rbegin(); iterator != batch.rend(); ++iterator)
			{
				Entity entity = FindEntityByUUID(*iterator);
				if (entity)
					DestroyEntity(entity);
			}
			if (!SynchronizeRuntimePhysicsDefinitions())
				TC_Core_Error("Could not synchronize runtime physics after rolling back an undeliverable entity batch");
			return;
		}

		m_FlushingRuntimeEntityCreates = true;
		try
		{
			callback(batch);
		}
		catch (const std::exception& exception)
		{
			TC_Core_Error("Runtime entity-created callback failed: {0}", exception.what());
			++m_RuntimeEntityBatchFailureSerial;
		}
		catch (...)
		{
			TC_Core_Error("Runtime entity-created callback failed with an unknown exception");
			++m_RuntimeEntityBatchFailureSerial;
		}
		m_FlushingRuntimeEntityCreates = false;
		// OnCreate/OnEnable may mutate authoring physics or queue another Prefab.
		// Reconcile those changes before returning from the same safe boundary;
		// any newly queued lifecycle batch remains pending for a later flush.
		InvalidateRuntimePhysicsDefinitionScan();
		if (!SynchronizeRuntimePhysicsDefinitions())
			TC_Core_Error("Could not synchronize runtime physics after delivering a created-entity batch");
	}

    static std::string DescribeRuntimeStartException(const std::exception_ptr& error)
    {
        try { std::rethrow_exception(error); }
        catch (const std::exception& exception) { return exception.what(); }
        catch (...) { return "non-standard exception"; }
    }

    bool Scene::OnRuntimeStart() {
        auto task = StartRuntimeIncrementally();
        while (!task.Done()) task.Advance(UINT32_MAX, 1e30);
        if (const std::exception_ptr error = task.Error())
            TC_Core_Error("Scene runtime rollback threw: {0}", DescribeRuntimeStartException(error));
        return task.Succeeded();
    }
	FrameTask Scene::StartRuntimeIncrementally()
	{
		// Explicit failures inside the stages already call OnRuntimeStop. An
		// exception would otherwise be parked in the promise with physics,
		// audio or scripts half-started and m_RuntimeRunning left true.
		auto stages = StartRuntimeStages();
		while (!stages.Done()) { stages.Advance(1, 1e30); if (!stages.Done()) co_yield 1; }
		if (const std::exception_ptr error = stages.Error())
		{
			TC_Core_Error("Scene runtime startup threw: {0}", DescribeRuntimeStartException(error));
			OnRuntimeStop();
			co_return false;
		}
		co_return stages.Succeeded();
	}
	FrameTask Scene::StartRuntimeStages()
	{
        m_RuntimeActivating = true;
        struct ActivatingGuard { bool& Value; ~ActivatingGuard() { Value = false; } } activatingGuard{m_RuntimeActivating};
		if (m_RuntimeRunning)
			co_return true;

		m_RuntimeAccumulator = 0.0;
		m_RuntimeInterpolationAlpha = 1.0f;
		m_RuntimeBodies.clear();
		m_RuntimeBoxFixtures.clear();
		m_RuntimeCircleFixtures.clear();
		m_RuntimeTilemapFixtures.clear();
		m_RuntimeDistanceJoints.clear();
		m_RuntimeRevoluteJoints.clear();
		m_RuntimeWeldJoints.clear();
		m_RuntimePhysicsPoses.clear();
		m_RuntimePhysicsDefinitions = {};
		m_SuspendedRuntimeBodyStates.clear();
		m_HasRuntimePhysicsDefinition = false;
		m_RuntimePhysicsDefinitionScanRequired = true;
		m_RuntimePhysicsSyncStatistics = {};
		ResetRuntimePhysicsPointers();
		m_PendingRuntimeEntityCreates.clear();
		m_FlushingRuntimeEntityCreates = false;
		m_ContactFilter = new SceneContactFilter2D(this);
		m_ContactListener = new SceneContactListener();
		++m_RuntimeSessionGeneration;
		// Auto-instantiate SceneInstanceAnchor entities BEFORE physics & scripts start so
		// instantiated room colliders and MonoBehaviours initialize automatically.
		{
			std::vector<UUID> anchorIds;
			for (auto raw : m_Registry.view<ID, Transform, SceneInstanceAnchor>())
				anchorIds.push_back(m_Registry.get<ID>(raw).id);
			std::sort(anchorIds.begin(), anchorIds.end(), [](UUID a, UUID b) { return static_cast<uint64_t>(a) < static_cast<uint64_t>(b); });
			for (UUID anchorId : anchorIds)
			{
				Entity anchorEnt = FindEntityByUUID(anchorId);
				if (!anchorEnt || !IsActiveInHierarchy(anchorEnt) || !anchorEnt.HasComponent<SceneInstanceAnchor>())
					continue;
				auto& anchor = anchorEnt.GetComponent<SceneInstanceAnchor>();
				if (!anchor.Enabled || !anchor.AutoInstantiateOnStart || static_cast<uint64_t>(anchor.TemplateScene) == 0)
					continue;
				const auto& tc = anchorEnt.ReadComponent<Transform>();
				SceneInstanceSpawnOptions opts{};
				opts.PlacementKey = anchor.PlacementKey.empty()
					? ("anchor_" + std::to_string(static_cast<uint64_t>(anchorId)))
					: anchor.PlacementKey;
				opts.Position = tc._Translation;
				opts.Rotation = tc._Rotation;
				opts.Scale = tc._Scale;
				opts.RestoreSavedState = anchor.RestoreSavedState;
				std::string err;
				const SceneInstanceHandle h = GetSceneInstances().InstantiateFromSceneAsset(
					*this, anchor.TemplateScene, opts, err);
				if (h.IsValid())
					anchor.RuntimeInstanceHandle = h.Pack();
				else
					TC_Core_Warn("SceneInstanceAnchor '{0}' failed to instantiate: {1}", opts.PlacementKey, err);
			}
		}

		// Only subsequent spawns enter the dynamic attachment queue. The initial
		// scan includes all anchors, and OnCreate may still spawn more rooms.
		m_RuntimeRunning = true;
		m_RuntimePaths = CreateRef<RuntimePathState>();
		RuntimeBatchService::Get().BeginSession(static_cast<uint64_t>(UUID()));
		if (!RebuildRuntimePhysicsWorld(false))
		{
			TC_Core_Error("Failed to initialize the runtime 2D physics world");
			OnRuntimeStop();
			co_return false;
		}
		StartRuntimePhysics3D();
		co_yield 1;
        AudioSceneRuntime::Start(*this);
        co_yield 1;
		InitializeSpriteAnimations(*this, m_Registry);
		InitializeUnifiedAnimators(*this, m_Registry);
		InitializeParticleSystems(*this, m_Registry);
		InitializeUnifiedParticleSystems(*this, m_Registry);
		RuntimeUISystem::Reset(m_Registry);
        co_yield 1;

		ResetCinematics();
		EvaluateDirectors(0);
		AdvanceAnimations3D(0,false);
		UpdateCameraBrains(0,true);
		if (!StartRuntimeScripts())
		{
			OnRuntimeStop();
			co_return false;
		}
		// Audio preparation happened before scripts, but PlayOnStart must observe
		// the hierarchy and source values after managed OnCreate/OnEnable.
		EvaluateDirectors(0);
		UpdateCameraBrains(0,true);
		AudioSceneRuntime::Update(*this, 0.0);
		co_return true;
	}

	void Scene::OnRuntimeStop()
	{
		TC_PROFILE_SCOPE("Scene Runtime Stop");
		const bool wasRunning = m_RuntimeRunning;
		PhysicsRecorder::Get().Detach(*this);
		Vfx::Clear(*this);
		// Disable collection before any script/body teardown. Stop never emits
		// synthetic Exit events for a world that is being discarded.
		m_RuntimeRunning = false;
		m_RuntimeAccumulator = 0.0;
		m_RuntimeInterpolationAlpha = 1.0f;
		m_PendingRuntimeEntityCreates.clear();
		m_FlushingRuntimeEntityCreates = false;
		DetachRuntimeScripts();
		m_RuntimePaths.reset();
		if (m_SceneInstances)
			m_SceneInstances->ClearAll(this);
		if (wasRunning)
			RuntimeBatchService::Get().RetireSession();
		// OnDestroy may legally touch AudioSource while its Entity is alive. A final
		// scene-wide sweep guarantees that no callback can leave a voice playing.
		AudioSceneRuntime::Stop(*this);
		ResetCinematics();
		ResetSpriteAnimations(m_Registry);
		ResetUnifiedAnimators(m_Registry);
		ResetParticleSystems(m_Registry);
        for(auto raw:m_Registry.view<ParticleSystem3D>()) m_Registry.get<ParticleSystem3D>(raw).Runtime={};
        for(auto raw:m_Registry.view<TrailRenderer3D>()) m_Registry.get<TrailRenderer3D>(raw).Runtime={};
        for(auto raw:m_Registry.view<Animator3DComponent>()) m_Registry.get<Animator3DComponent>(raw).Runtime={};
        for(auto raw:m_Registry.view<LineRenderer>()) m_Registry.get<LineRenderer>(raw).Points.clear();
		RuntimeUISystem::Reset(m_Registry);
		SetRuntimeEntityBatchCreatedCallback({});
		++m_RuntimeSessionGeneration;
		if (m_PhysicsWorld)
			m_PhysicsWorld->SetContactFilter(nullptr);
		if (m_PhysicsWorld)
			m_PhysicsWorld->SetContactListener(nullptr);
		if (m_ContactListener)
			m_ContactListener->Clear();

		ResetRuntimePhysicsPointers();
		ClearDebugLines();
		m_RuntimeBodies.clear();
		m_RuntimeBoxFixtures.clear();
		m_RuntimeCircleFixtures.clear();
		m_RuntimeTilemapFixtures.clear();
		m_RuntimeDistanceJoints.clear();
		m_RuntimeRevoluteJoints.clear();
		m_RuntimeWeldJoints.clear();
		m_RuntimePhysicsPoses.clear();
		m_RuntimePhysicsDefinitions = {};
		m_SuspendedRuntimeBodyStates.clear();
		m_HasRuntimePhysicsDefinition = false;
		m_RuntimePhysicsDefinitionScanRequired = true;
		m_RuntimePhysicsDefinitionHash = 0;

		StopRuntimePhysics3D();
		delete m_PhysicsWorld;
		m_PhysicsWorld = nullptr;
		delete m_ContactListener;
		m_ContactListener = nullptr;
		delete m_ContactFilter;
		m_ContactFilter = nullptr;
	}

	
	void Scene::DetachRuntimeScripts()
	{
		if (m_ScriptSceneSessionID == 0)
			return;
		const uint64_t session = m_ScriptSceneSessionID;
		m_ScriptSceneSessionID = 0;
		Scripting::ScriptEngine::Get().StopScene(session);
		Scripting::ReleasePlayerActions(session);
	}
	bool Scene::StartRuntimeScripts()
	{
		bool hasManagedScripts = false;
		for (const entt::entity entity : m_Registry.view<CSharpScripts>())
		{
			if (!m_Registry.get<CSharpScripts>(entity).Scripts.empty())
			{
				hasManagedScripts = true;
				break;
			}
		}
		if (!hasManagedScripts)
		{
			// Do not create CoreCLR state for an empty Scene. The callback consumes
			// script-free batches and lazily starts a managed Scene only when a
			// batch with actual attachments reaches this safe point.
			ArmRuntimeScriptBatchCallback();
			return true;
		}
		auto scripts = Scripting::ScriptEngine::Get().StartSceneIncrementally(
			*this, m_RuntimeSessionGeneration, m_ScriptSceneSessionID);
		while (!scripts.Done()) scripts.Advance(UINT32_MAX, 1e30);
		if (const std::exception_ptr error = scripts.Error())
			TC_Core_Error("Managed Scene startup threw: {0}",
				DescribeRuntimeStartException(error));
		if (!scripts.Succeeded())
			m_ScriptSceneSessionID = 0;
		if (m_ScriptSceneSessionID == 0)
		{
			TC_Core_Error("C# scripts are attached, but the managed runtime or current project assembly is unavailable");
			return false;
		}
		return true;
	}
void Scene::SynchronizeRuntimeTransforms()
	{
		auto view = m_Registry.view<Transform, Rigidbody2D>();
		for (auto e : view)
		{
			Entity entity = { e, this };
			auto& transform = view.get<Transform>(e);
			auto& rb2d = view.get<Rigidbody2D>(e);
			if (!rb2d.Enabled || !rb2d.RuntimeBody)
				continue;

			b2Body* body = static_cast<b2Body*>(rb2d.RuntimeBody);
			const b2Vec2& position = body->GetPosition();
			glm::vec3 translation = transform._Translation;
			glm::vec3 rotation = transform._Rotation;
			const glm::vec3 scale = transform._Scale;
			translation.x = position.x;
			translation.y = position.y;
			rotation.z = body->GetAngle();
			if (!SetWorldTransform(entity, translation, rotation, scale))
				TC_Core_Warn("Could not apply the physics transform to entity '{0}'", entity.GetName());
		}
	}

	bool Scene::RunFixedRuntimeStep()
	{
		TC_PROFILE_SCOPE("Scene Fixed Step");
		if (!m_RuntimeRunning || !m_PhysicsWorld)
			return false;
		if (!SynchronizeRuntimePhysicsDefinitions())
			return false;

		auto& scriptEngine = Scripting::ScriptEngine::Get();
		ScriptFixedStepScope fixedStepScope(scriptEngine, m_ScriptSceneSessionID);
		if (!fixedStepScope)
			return false;
		// BeginFixedStep activates the accumulated fixed input batch. Freeze the
		// matching UI ownership decision before managed InputActions evaluate.
		// RuntimeUISystem keeps this idempotent across catch-up substeps until the
		// display UI update commits focus/click state once.
		RuntimeUISystem::PrepareFixedInputCapture(*this, m_ViewportWidth,
			m_ViewportHeight, 96.0f * m_RuntimeUIDPIScale,
			m_RuntimeUIViewportOrigin, m_RuntimeUIScreenToFramebufferScale);
		if (m_ScriptSceneSessionID != 0)
		{
			TC_PROFILE_SCOPE("Managed FixedUpdate");
			scriptEngine.FixedUpdateAll(m_ScriptSceneSessionID, GetFixedTimestep());
			// Component structs are writable through managed proxies. Closing the
			// callback phase always requires one fallback snapshot scan.
			InvalidateRuntimePhysicsDefinitionScan();
		}
		if (!m_RuntimeRunning || !m_PhysicsWorld)
			return false;
		// Managed callbacks may add, remove, replace, or directly edit physics
		// components. Reconcile again before entering Box2D's locked Step region.
		if (!SynchronizeRuntimePhysicsDefinitions())
			return false;
		// Materialize bodies/joints before dynamic managed OnCreate. Scripts may
		// then inspect the new physics proxies immediately; reconcile once more in
		// case OnCreate changes authoring components.
		FlushPendingRuntimeEntityCreatesAtSafePoint();
		if (!SynchronizeRuntimePhysicsDefinitions())
			return false;

		PrepareRootMotion(GetFixedTimestep());
		if (!m_RuntimeRunning || !m_PhysicsWorld || !SynchronizeRuntimePhysicsDefinitions())
			return false;

		constexpr int32_t velocityIterations = 6;
		constexpr int32_t positionIterations = 2;
		for (const auto& [uuid, body] : m_RuntimeBodies)
		{
			if (!body)
				continue;
			auto poseIt = m_RuntimePhysicsPoses.find(uuid);
			if (poseIt == m_RuntimePhysicsPoses.end())
			{
				const b2Vec2 position = body->GetPosition();
				poseIt = m_RuntimePhysicsPoses.emplace(uuid, RuntimePhysicsPose{
					{ position.x, position.y }, { position.x, position.y },
					body->GetAngle(), body->GetAngle() }).first;
			}
			poseIt->second.PreviousPosition = poseIt->second.CurrentPosition;
			poseIt->second.PreviousAngle = poseIt->second.CurrentAngle;
		}
		m_ContactListener->BeginStep();
		{
			TC_PROFILE_SCOPE("Physics Box2D Step");
			m_PhysicsWorld->Step(GetFixedTimestep(), velocityIterations, positionIterations);
		}
		m_ContactListener->EndStep();
		StepRuntimePhysics3D(GetFixedTimestep());
		for (const auto& [uuid, body] : m_RuntimeBodies)
		{
			if (!body)
				continue;
			const b2Vec2 position = body->GetPosition();
			auto& pose = m_RuntimePhysicsPoses[uuid];
			pose.CurrentPosition = { position.x, position.y };
			pose.CurrentAngle = body->GetAngle();
		}
		SynchronizeRuntimeTransforms();
		// SetWorldTransform writes the simulated pose into public ECS fields. The
		// per-body hashes below accept those known writes without another full ECS
		// snapshot; hierarchy side effects keep the scan invalidated.
		m_RuntimePhysicsDefinitionScanRequired = true;
		// Accept the pose written by physics before invoking user callbacks. A
		// callback-side teleport then differs from this snapshot on the next step.
		// If hierarchy propagation moved an implicit/static physics entity whose
		// Box2D body was not written back, leave the old hash in place so the next
		// boundary rebuilds that body at its new ECS pose.
		bool runtimePosesMatchScene = true;
		for (const auto& [uuid, body] : m_RuntimeBodies)
		{
			Entity entity = FindEntityByUUID(uuid);
			if (!body || !entity || !entity.HasComponent<Transform>())
			{
				runtimePosesMatchScene = false;
				break;
			}
			const auto& transform = entity.ReadComponent<Transform>();
			const b2Vec2 position = body->GetPosition();
			const float angleDelta = std::remainder(transform._Rotation.z - body->GetAngle(),
				2.0f * b2_pi);
			if (std::abs(transform._Translation.x - position.x) > 1.0e-5f
				|| std::abs(transform._Translation.y - position.y) > 1.0e-5f
				|| std::abs(angleDelta) > 1.0e-5f)
			{
				runtimePosesMatchScene = false;
				break;
			}
		}
		if (runtimePosesMatchScene)
		{
			for (const auto& [uuid, body] : m_RuntimeBodies)
			{
				if (body)
					m_RuntimePhysicsDefinitions.Bodies.insert_or_assign(uuid,
						ComputeRuntimeBodyDefinitionHash(uuid));
			}
			m_HasRuntimePhysicsDefinition = true;
			m_RuntimePhysicsDefinitionScanRequired = false;
		}
		if (DispatchPendingCollisionEvents())
			InvalidateRuntimePhysicsDefinitionScan();
		if (DispatchPendingCollisionEvents3D() && (HasAny2DPhysicsComponents() || !m_RuntimeBodies.empty()))
			InvalidateRuntimePhysicsDefinitionScan();
		if (!SynchronizeRuntimePhysicsDefinitions())
			return false;
		FlushPendingRuntimeEntityCreatesAtSafePoint();
		if (!SynchronizeRuntimePhysicsDefinitions())
			return false;
		// The managed fixed/update entry points drain the preceding batch before advancing.
		for (auto raw : m_Registry.view<TimelineDirector>())
		{
			auto& rt=m_Registry.get<TimelineDirector>(raw).Runtime;
			if (rt.Events.empty()) continue;
			// Skip can be requested from FixedUpdate after dispatch. Keep that
			// notification for the next safe point, discarding unobserved markers.
			bool skipped=rt.Delivered<rt.Events.size() && rt.Events.back().Skipped;
			rt.Events.clear();
			rt.Delivered=0;
			if (skipped) rt.Events.push_back({0,{},true,true});
		}
		EvaluateDirectors(double(GetFixedTimestep())*GetRuntimeTimeScale());
		UpdateSpriteAnimations(*this, m_Registry,
			static_cast<double>(GetFixedTimestep()));
		UpdateUnifiedSpriteAnimators(*this, m_Registry,
			static_cast<double>(GetFixedTimestep() * GetRuntimeTimeScale()));
		AdvanceAnimations3D(GetFixedTimestep()*GetRuntimeTimeScale(),false);
        UpdateParticles3D(GetFixedTimestep()*GetRuntimeTimeScale(),false);
		UpdateParticleSystems(*this, m_Registry,
			GetFixedTimestep() * GetRuntimeTimeScale());
		UpdateUnifiedParticleSystems(*this, m_Registry,
			GetFixedTimestep() * GetRuntimeTimeScale());
		TickRuntimeInstancesAndBatches(GetFixedTimestep());
		return m_RuntimeRunning && m_PhysicsWorld;
	}

	bool Scene::ResolveMapMarker(uint64_t publication, uint32_t slot, UUID& entity, float& worldY) const
	{
		if (!m_RuntimePaths || publication != m_RuntimePaths->MarkerPublication ||
			slot >= m_RuntimePaths->Targets.size()) return false;
		const auto& target = m_RuntimePaths->Targets[slot];
		entity = target.first;
		worldY = target.second;
		return true;
	}

	bool Scene::SetSplineFollowing(UUID id, bool enabled)
	{
		Entity entity = FindEntityByUUID(id);
		if (!m_RuntimeRunning || !entity || !entity.HasComponent<SplineFollowerComponent>()) return false;
		auto& follower = entity.GetComponent<SplineFollowerComponent>();
		if (enabled)
		{
			Entity route = FindEntityByUUID(follower.SplineEntity);
			if (!follower.Enabled || !route || !IsActiveInHierarchy(route) || !route.HasComponent<SplinePathComponent>())
				return false;
			const auto& sp = route.ReadComponent<SplinePathComponent>();
			if (!sp.Enabled || sp.Points.size() < 2) return false;
			auto path = SplinePath::FromComponent(sp, route.ReadComponent<Transform>());
			if (path.IsDegenerate()) return false;
			follower.CurrentDistance = path.ClosestDistance(entity.ReadComponent<Transform>()._Translation);
		}
		follower.AutoMove = enabled;
		return true;
	}

	bool Scene::TakeRuntimeCommand(RuntimeBatchCommand& command)
	{
		// A target can disappear between the fixed step and the next managed Update.
		while (m_RuntimePaths && !m_RuntimePaths->Inbox.empty())
		{
			auto& inbox = m_RuntimePaths->Inbox;
			const auto cmd = inbox.front();
			inbox.pop_front();
			if (cmd.TargetGeneration && !GetSceneInstances().IsAlive(
				{ static_cast<uint32_t>(cmd.TargetInstanceId), cmd.TargetGeneration })) continue;
			if (cmd.CommandType == 101 && !FindEntityByUUID(UUID(cmd.TargetInstanceId))) continue;
			command = cmd;
			return true;
		}
		return false;
	}

	void Scene::TickRuntimeInstancesAndBatches(float fixedDt)
	{
		if (!m_RuntimeRunning || !m_RuntimePaths) return;
		auto& state = *m_RuntimePaths;
		auto& queue = RuntimeBatchService::Get().Commands();
		auto& instances = GetSceneInstances();
		// Do not drain valid orders into a full inbox. Back pressure reaches Enqueue.
		if (state.Inbox.empty())
		{
			auto ready = queue.DrainValidated([&instances](uint64_t target, uint32_t generation) {
				return !generation || instances.IsAlive({ static_cast<uint32_t>(target), generation });
			});
			state.Inbox.insert(state.Inbox.end(), ready.begin(), ready.end());
		}

		++state.Tick;
		auto& activeSplines = state.Paths;
		std::map<uint64_t, std::vector<SplineSamplePoint>> changes;
		for (auto raw : m_Registry.view<ID, Transform, SplinePathComponent>())
		{
			Entity ent(raw, this);
			const auto& sp = m_Registry.get<SplinePathComponent>(raw);
			if (!sp.Enabled || !IsActiveInHierarchy(ent) || sp.Points.size() < 2) continue;
			const auto& tr = m_Registry.get<Transform>(raw);
			const uint64_t id = static_cast<uint64_t>(m_Registry.get<ID>(raw).id);
			auto& entry = activeSplines[id];
			const bool dirty = !entry.Matches(sp, tr);
			if (dirty)
			{
				entry.Source = sp;
				entry.Curve = SplinePath::FromComponent(sp, tr);
			}
			entry.Seen = state.Tick;
			const bool publish = sp.PublishToRuntimeBatch && !entry.Curve.IsDegenerate();
			if (publish && (dirty || !entry.Published)) changes[id] = entry.Curve.GetSamples();
			if (!publish && entry.Published) changes[id] = {};
			entry.Published = publish;
		}
		std::erase_if(activeSplines, [&](const auto& pair) {
			if (pair.second.Seen == state.Tick) return false;
			if (pair.second.Published) changes[pair.first] = {};
			return true;
		});
		RuntimeBatchService::Get().SplineSamples().UpdateProducers(std::move(changes));

		// 3. Step active SplineFollowerComponent entities using CharacterController3D when present,
		//    projecting post-collision position back to arc-length before crossing event intervals.
		for (auto raw : m_Registry.view<ID, Transform, SplineFollowerComponent>())
		{
			Entity ent(raw, this);
			auto& follower = m_Registry.get<SplineFollowerComponent>(raw);
			if (!follower.Enabled || !follower.AutoMove || !IsActiveInHierarchy(ent))
				continue;
			auto it = activeSplines.find(static_cast<uint64_t>(follower.SplineEntity));
			if (it == activeSplines.end() || it->second.Curve.IsDegenerate())
				continue;
			const SplinePath& path = it->second.Curve;
			const UUID eid = m_Registry.get<ID>(raw).id;
			const glm::vec3 curPos = m_Registry.get<Transform>(raw)._Translation;
			const float length = path.GetLength();
			const float prevDist = std::clamp(follower.CurrentDistance, 0.0f, length);
			const float travel = follower.Speed * fixedDt;
			const bool loop = follower.Loop || path.Closed;
			if (!std::isfinite(travel) || !std::isfinite(prevDist)) continue;
			float desired = prevDist + travel;
			if (loop)
			{
				desired = std::fmod(desired, length);
				if (desired < 0) desired += length;
			}
			const auto step = path.ComputeFollowStep(curPos, desired, 0, fixedDt,
				follower.LateralOffset, follower.HeightOffset);

			glm::vec3 actualPos = step.TargetPosition;
			if (ent.HasComponent<CharacterController3D>() && m_Physics3DWorld)
			{
				(void)MoveCharacter3D(eid, step.DesiredDisplacement, fixedDt);
				actualPos = ent.ReadComponent<Transform>()._Translation;
			}
			else
			{
				const auto& tc = ent.ReadComponent<Transform>();
				glm::vec3 rot = tc._Rotation;
				if (follower.AlignRotation)
				{
					const SplineEvaluatedFrame f = path.SampleDistance(step.TargetDistance);
					rot.y = std::atan2(f.Tangent.x, f.Tangent.z);
				}
				SetWorldTransform(ent, step.TargetPosition, rot, tc._Scale);
				actualPos = step.TargetPosition;
			}

			// Project a blocked move locally. At a seam use the intended side only
			// if the controller actually reached it; a blocked move cannot award a lap.
			float newDist = step.TargetDistance;
			float progress = loop ? travel : newDist - prevDist;
			if (glm::distance(actualPos, step.TargetPosition) > 1e-4f)
			{
				const float window = std::max(1.5f, std::abs(travel) * 4.0f);
				float projected = path.ProjectActualProgress(actualPos, prevDist, window);
				float delta = projected - prevDist;
				if (loop && (prevDist + travel >= length || prevDist + travel < 0))
				{
					float across = path.ProjectActualProgress(actualPos, desired, window);
					if (glm::distance(actualPos, path.SampleDistance(across).Position) <
						glm::distance(actualPos, path.SampleDistance(projected).Position))
						delta = across - prevDist + (travel > 0 ? length : -length);
				}
				progress = std::clamp(delta, std::min(0.0f, travel), std::max(0.0f, travel));
				newDist = prevDist + progress;
				if (loop && (newDist >= length || newDist < 0)) newDist = std::fmod(newDist + length, length);
			}
			follower.CurrentDistance = newDist;
			if (path.Events.empty()) continue;
			std::unordered_set<std::string> triggeredSet(follower.TriggeredKeys.begin(), follower.TriggeredKeys.end());
			const std::string key = follower.PlacementKey.empty() ? std::to_string(static_cast<uint64_t>(eid)) : follower.PlacementKey;
			const auto events = loop ? path.CollectLoopEvents(prevDist, progress, key, triggeredSet)
				: path.CollectCrossedEvents(prevDist, newDist, key, triggeredSet);
			if (!events.empty())
			{
				follower.TriggeredKeys.assign(triggeredSet.begin(), triggeredSet.end());
				follower.LastTriggeredEvent = events.back().Name;
				follower.TriggeredEventCount += static_cast<uint32_t>(events.size());
			}
		}

		// 4. Publish live MapMarkerComponent entities into RuntimeBatchService::MapMarkers().
		//    Pack RGBA + entity flags deterministically for zero-copy UIMapView & C# consumers.
		std::vector<MapMarkerSample> markerSamples;
		auto markerView = m_Registry.view<ID, Transform, MapMarkerComponent>();
		state.Targets.clear();
		markerSamples.reserve(markerView.size_hint());
		for (auto raw : markerView)
		{
			Entity ent(raw, this);
			const auto& mm = markerView.get<MapMarkerComponent>(raw);
			if (!mm.Enabled || !IsActiveInHierarchy(ent))
				continue;
			const auto& tc = markerView.get<Transform>(raw);
			MapMarkerSample sample{};
			sample.LocalX = tc._Translation.x;
			sample.LocalY = tc._Translation.z;
			sample.Rotation = mm.FollowEntityHeading ? tc._Rotation.y : 0.0f;
			sample.Size = mm.IconSize;
			sample.IconId = mm.IconId;
			const auto clampByte = [](float c) -> uint32_t
			{
				return static_cast<uint32_t>(std::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f);
			};
			sample.ColorRGBA = (clampByte(mm.Color.r) << 24)
				| (clampByte(mm.Color.g) << 16)
				| (clampByte(mm.Color.b) << 8)
				| clampByte(mm.Color.a);
			sample.LookupSlot = static_cast<uint32_t>(state.Targets.size());
			state.Targets.emplace_back(markerView.get<ID>(raw).id, tc._Translation.y);
			sample.Flags = mm.ClampToEdge ? 1u : 0u;
			markerSamples.push_back(sample);
		}
		state.MarkerPublication = RuntimeBatchService::Get().MapMarkers().Publish(std::move(markerSamples));
	}

	void Scene::OnUpdateRuntime(Timestep ts, bool render)
	{
        if (m_RuntimeActivating) return;
		TC_PROFILE_SCOPE("Scene Runtime Update");
		if (!m_RuntimeRunning || !m_PhysicsWorld)
		{
			TC_Core_Warn("Ignoring runtime update for a scene that has not been started");
			return;
		}
		// Capture native/editor writes through public component references once at
		// the display-frame boundary. Calls inside the frame reuse this snapshot
		// until a managed/native user-code phase is crossed.
		InvalidateRuntimePhysicsDefinitionScan();

		const float rawFrameDelta = ts.GetSeconds();
		const float frameDelta = std::isfinite(rawFrameDelta) && rawFrameDelta > 0.0f
			? std::min(rawFrameDelta, MaximumRuntimeFrameDelta)
			: 0.0f;
		AdvanceDebugLines(frameDelta);
		AdvanceOpenWorldTime(frameDelta);
		m_RuntimeAccumulator += static_cast<double>(frameDelta);

		uint32_t substeps = 0;
		const double fixedTimestep = static_cast<double>(GetFixedTimestep());
		// Display deltas enter through a float Timestep. Allow one float epsilon
		// when recognizing a fixed-step boundary (for example 144 * float(1/144))
		// and discard only that sub-microsecond negative remainder after stepping.
		const double stepBoundaryTolerance =
			static_cast<double>(std::numeric_limits<float>::epsilon());
		while (m_RuntimeAccumulator + stepBoundaryTolerance >= fixedTimestep
			&& substeps < MaximumRuntimeSubsteps)
		{
			m_RuntimeAccumulator = std::max(0.0, m_RuntimeAccumulator - fixedTimestep);
			++substeps;
			if (!RunFixedRuntimeStep())
				break;
		}

		// Drop whole overdue steps once the per-frame budget is exhausted. Keep
		// only the fractional remainder so a hitch cannot cause a spiral of death.
		if (substeps == MaximumRuntimeSubsteps
			&& m_RuntimeAccumulator + stepBoundaryTolerance >= fixedTimestep)
		{
			m_RuntimeAccumulator = std::fmod(m_RuntimeAccumulator, fixedTimestep);
			if (m_RuntimeAccumulator + stepBoundaryTolerance >= fixedTimestep)
				m_RuntimeAccumulator = 0.0;
		}
		m_RuntimeInterpolationAlpha = static_cast<float>(std::clamp(
			m_RuntimeAccumulator / fixedTimestep, 0.0, 1.0));

		if (m_RuntimeRunning)
		{
			{
				TC_PROFILE_SCOPE("Runtime UI Update");
				RuntimeUISystem::Update(*this, m_Registry, m_ViewportWidth,
					m_ViewportHeight, 96.0f * m_RuntimeUIDPIScale,
					m_RuntimeUIViewportOrigin,
					m_RuntimeUIScreenToFramebufferScale);
			}
			if (m_ScriptSceneSessionID != 0)
			{
				TC_PROFILE_SCOPE("Managed Update");
				Scripting::ScriptEngine::Get().UpdateAll(m_ScriptSceneSessionID, frameDelta);
				InvalidateRuntimePhysicsDefinitionScan();
			}
			if (!SynchronizeRuntimePhysicsDefinitions())
				return;
			FlushPendingRuntimeEntityCreatesAtSafePoint();
			if (!SynchronizeRuntimePhysicsDefinitions())
				return;
			{
				UpdateCameraBrains(frameDelta * GetRuntimeTimeScale());
				TC_PROFILE_SCOPE("Audio Update");
				AudioSceneRuntime::Update(*this, frameDelta);
			}
		}

		if (render)
			RenderRuntimeScene();
	}

	void Scene::OnRuntimeStep(bool render)
	{
		if (!m_RuntimeRunning || !m_PhysicsWorld)
		{
			TC_Core_Warn("Ignoring runtime step for a scene that has not been started");
			return;
		}
		InvalidateRuntimePhysicsDefinitionScan();

		// Single-step has no relationship to the most recent display-frame dt.
		m_RuntimeAccumulator = 0.0;
		if (!RunFixedRuntimeStep())
		{
			m_RuntimeAccumulator = 0.0;
			return;
		}
		m_RuntimeAccumulator = 0.0;
		m_RuntimeInterpolationAlpha = 1.0f;
		RuntimeUISystem::Update(*this, m_Registry, m_ViewportWidth,
			m_ViewportHeight, 96.0f * m_RuntimeUIDPIScale,
			m_RuntimeUIViewportOrigin,
			m_RuntimeUIScreenToFramebufferScale);
		UpdateCameraBrains(GetFixedTimestep() * GetRuntimeTimeScale());
		AudioSceneRuntime::Update(*this, GetFixedTimestep());
		if (render) RenderRuntimeScene();
	}

	glm::mat4 Scene::GetRuntimeCameraTransform(UUID entityID) const
	{
		auto entityIt = m_EntityMap.find(entityID);
		if (entityIt == m_EntityMap.end() || !m_Registry.valid(entityIt->second)
			|| !m_Registry.all_of<Transform>(entityIt->second))
			return glm::mat4(1.0f);

		const glm::mat4 renderTransform = GetRuntimeRenderTransform(entityID);
		return MakeScaleFreeCameraTransform(renderTransform,
			m_Registry.get<Transform>(entityIt->second));
	}

	namespace {
		float s_RuntimeTimeScale = 1.0f;
	}

	void Scene::SetRuntimeTimeScale(float scale)
	{
		s_RuntimeTimeScale = std::isfinite(scale) ? std::clamp(scale, 0.0f, 100.0f) : 1.0f;
	}

	float Scene::GetRuntimeTimeScale()
	{
		return s_RuntimeTimeScale;
	}

	PixelPerfectFrame Scene::ResolveRuntimeCameraFrame(Entity cameraEntity,
		glm::mat4& projection, glm::mat4& cameraTransform)
	{
		auto& camera = cameraEntity.GetComponent<C_Camera>();
		cameraTransform = GetRuntimeCameraTransform(cameraEntity.GetUUID());
		projection = camera._Camera.GetProjection();
		if (cameraEntity.HasComponent<CameraBrain>())
		{
			const auto& brain=cameraEntity.ReadComponent<CameraBrain>();
			if (brain.Enabled && brain.Runtime.Valid)
			{
				const auto& pose=brain.Runtime.Output;
				cameraTransform=pose.Transform();
				auto lens=camera._Camera;
				if (brain.Runtime.Ortho) lens.SetOrthographicSize(pose.Lens);
				else lens.SetPerspectiveVerticalFOV(pose.Lens);
				projection=lens.GetProjection();
			}
		}
		PixelPerfectFrame pixelFrame;
		if (cameraEntity.HasComponent<PixelPerfectCamera2D>()
			&& camera._Camera.GetProjectionType()
				== SceneCamera::ProjectionType::Orthographic)
		{
			const PixelPerfectCamera2D& pixel =
				cameraEntity.GetComponent<PixelPerfectCamera2D>();
			if (pixel.Enabled)
				pixelFrame = ComputePixelPerfectFrame(m_ViewportWidth,
					m_ViewportHeight, pixel.ReferenceWidth, pixel.ReferenceHeight,
					pixel.PixelsPerUnit, cameraTransform,
					camera._Camera.GetOrthographicNearClip(),
					camera._Camera.GetOrthographicFarClip(), pixel.SnapToScreenPixels);
			if (pixelFrame.Valid)
			{
				projection = pixelFrame.Projection;
				cameraTransform = pixelFrame.CameraTransform;
			}
		}
		return pixelFrame;
	}

	glm::mat4 Scene::GetOutputCameraTransform(Entity camera)
	{
		glm::mat4 projection(1),world(1);
		(void)ResolveRuntimeCameraFrame(camera,projection,world);
		return world;
	}

	bool Scene::GetRuntimeCameraViewProjection(Entity cameraEntity,
		glm::mat4& viewProjection)
	{
		if (!cameraEntity || !cameraEntity.HasComponent<C_Camera>()
			|| m_ViewportWidth == 0 || m_ViewportHeight == 0)
			return false;
		glm::mat4 projection(1.0f), cameraTransform(1.0f);
		(void)ResolveRuntimeCameraFrame(cameraEntity, projection, cameraTransform);
		viewProjection = projection * glm::inverse(cameraTransform);
		return true;
	}

	glm::vec2 Scene::MapScreenToFramebuffer(const glm::vec2& screen) const
	{
		return (screen - m_RuntimeUIViewportOrigin)
			* m_RuntimeUIScreenToFramebufferScale;
	}

	glm::vec2 Scene::ScreenToRuntimeUILayout(const glm::vec2& screen) const
	{
		const glm::vec2 pixel = MapScreenToFramebuffer(screen);
		return { pixel.x, static_cast<float>(m_ViewportHeight) - pixel.y };
	}

	void Scene::RenderRuntimeScene()
	{
		TC_PROFILE_SCOPE("Scene Runtime Render");
		auto drawUI = [&] {
			RuntimeUISystem::RenderScreen(*this, m_Registry, m_ViewportWidth,
				m_ViewportHeight, 96.0f * m_RuntimeUIDPIScale,
				RuntimeUIVisibilityMode::Gameplay);
		};
		RenderTransformCacheScope transformCache(*this);
		Entity mainCameraEntity = GetPrimaryCameraEntity();
		if (mainCameraEntity)
		{
			auto& camera = mainCameraEntity.GetComponent<C_Camera>();
			glm::mat4 cameraTransform(1.0f);
			glm::mat4 projection(1.0f);
			const PixelPerfectFrame pixelFrame = ResolveRuntimeCameraFrame(
				mainCameraEntity, projection, cameraTransform);
			const glm::mat4 viewProjection = projection * glm::inverse(cameraTransform);
			const RenderCameraView view{ viewProjection, glm::vec3(cameraTransform[3]) };
			RenderCommand::SetClearColor(pixelFrame.Valid
				? mainCameraEntity.GetComponent<PixelPerfectCamera2D>().LetterboxColor
				: camera.BackgroundColor);
			RenderCommand::Clear();
			if (pixelFrame.Valid)
				DrawPixelPerfectBackground(pixelFrame, camera.BackgroundColor);
			const bool is3DCamera = camera._Camera.GetProjectionType() == SceneCamera::ProjectionType::Perspective;
			const bool useView = pixelFrame.Valid || (mainCameraEntity.HasComponent<CameraBrain>()
				&& mainCameraEntity.ReadComponent<CameraBrain>().Runtime.Valid);
			if (useView)
				Renderer3D::BeginScene(view);
			else
				Renderer3D::BeginScene(camera._Camera, cameraTransform);
			Render3DComponents(false, is3DCamera, is3DCamera);
			ExecuteOutputGraph(m_ViewportWidth, m_ViewportHeight, {}, {
				{"Camera3D", [&] {
					Renderer3D::EndScene();
				}},
				{"SpritesAndWorldUI", [&] {
					if (useView)
						Renderer2D::BeginScene(view);
					else
						Renderer2D::BeginScene(camera._Camera, cameraTransform);
					Renderer2D::SetPixelSnap(pixelFrame.Valid ? pixelFrame.WorldUnitsPerPixel : 0.0f);
					// Allow later sorted sprites and text to paint over coplanar fragments.
					RenderCommand::SetDepthLessEqual(true);
					Render2DComponents(viewProjection,
						RuntimeUIVisibilityMode::Gameplay);
					Renderer2D::EndScene();
					RenderCommand::SetDepthLessEqual(false);
					Renderer2D::SetPixelSnap(0.0f);
				}},
				{"CameraColorGrade", [&] {
					PostProcessPipeline::Get().ApplyColorGrade(
						camera.Exposure, camera.Saturation, camera.Vignette);
				}},
				{"PaletteAndMask", [&] {
					// PostProcess2D extends the camera's built-in grade with engine
					// built-in full-screen passes. The fixed order is grade, palette
					// swap, mask transition, mirroring repaint-then-cover semantics;
					// gameplay UI renders afterwards and stays unfiltered.
					if (mainCameraEntity.HasComponent<PostProcess2D>())
					{
						const PostProcess2D& postProcess =
							mainCameraEntity.GetComponent<PostProcess2D>();
						if (postProcess.Enabled)
						{
							if (postProcess.PaletteSwapEnabled)
							{
								const glm::vec4 oldColors[4] = {
									postProcess.PaletteOldDark,
									postProcess.PaletteOldLight,
									postProcess.PaletteOldPrimary,
									postProcess.PaletteOldSecondary };
								const glm::vec4 newColors[4] = {
									postProcess.PaletteNewDark,
									postProcess.PaletteNewLight,
									postProcess.PaletteNewPrimary,
									postProcess.PaletteNewSecondary };
								PostProcessPipeline::Get().ApplyPaletteSwap(oldColors, newColors,
									postProcess.PaletteMatchThreshold);
							}
							if (postProcess.MaskEnabled)
							{
								const Ref<Texture2D> mask = static_cast<uint64_t>(
									postProcess.MaskSprite) != 0
									? AssetManager::Get().LoadTexture(
										postProcess.MaskSprite)
									: Ref<Texture2D>();
								// A missing mask asset skips the pass; a resolved one
								// with zero progress early-outs inside the pipeline.
								PostProcessPipeline::Get().ApplyMaskTransition(mask,
									postProcess.MaskProgress, postProcess.MaskColor, postProcess.RotatingIris);
							}
						}
					}
				}},
				{"Letterbox", [&] {
					// Composite viewport bars over scene depth and after all world color effects.
					if (pixelFrame.Valid && (pixelFrame.ContentWidth < m_ViewportWidth
						|| pixelFrame.ContentHeight < m_ViewportHeight))
					{
						RenderCommand::SetDepthTest(false);
						RenderCommand::SetDepthWrite(false);
						DrawPixelPerfectLetterbox(pixelFrame,
							mainCameraEntity.GetComponent<PixelPerfectCamera2D>().LetterboxColor);
						RenderCommand::SetDepthWrite(true);
						RenderCommand::SetDepthTest(true);
					}
				}},
				{"ScreenUI", drawUI},
			});
			return;

		}
		ExecuteOutputGraph(m_ViewportWidth, m_ViewportHeight, {}, {{"ScreenUI", drawUI}});
	}

	void Scene::DrawPixelPerfectBackground(const PixelPerfectFrame& frame,
		const glm::vec4& color)
	{
		// The clear used the letterbox color; paint the camera background inside
		// the content rectangle only.
		DrawScreenRectangles(frame, color, true);
	}

	void Scene::DrawPixelPerfectLetterbox(const PixelPerfectFrame& frame,
		const glm::vec4& color)
	{
		// Covers anything (large sprites, particles) drawn outside the content
		// rectangle, keeping the visible area exactly the reference resolution.
		DrawScreenRectangles(frame, color, false);
	}

	void Scene::DrawScreenRectangles(const PixelPerfectFrame& frame,
		const glm::vec4& color, bool content)
	{
		const float width = static_cast<float>(m_ViewportWidth);
		const float height = static_cast<float>(m_ViewportHeight);
		if (width <= 0.0f || height <= 0.0f)
			return;
		RenderCameraView screen;
		screen.ViewProjection = glm::orthoLH_NO(0.0f, width, 0.0f, height, -1.0f, 1.0f);
		Renderer2D::BeginScene(screen);
		const auto rectangle = [](float x, float y, float w, float h, const glm::vec4& tint)
		{
			if (w > 0.0f && h > 0.0f)
				Renderer2D::DrawQuad(glm::vec3(x + w * 0.5f, y + h * 0.5f, 0.0f),
					glm::vec2(w, h), tint);
		};
		const float x0 = static_cast<float>(frame.ContentX);
		const float y0 = static_cast<float>(frame.ContentY);
		const float x1 = x0 + frame.ContentWidth;
		const float y1 = y0 + frame.ContentHeight;
		if (content)
			rectangle(x0, y0, x1 - x0, y1 - y0, color);
		else
		{
			rectangle(0.0f, 0.0f, width, y0, color);
			rectangle(0.0f, y1, width, height - y1, color);
			rectangle(0.0f, y0, x0, y1 - y0, color);
			rectangle(x1, y0, width - x1, y1 - y0, color);
		}
		Renderer2D::EndScene();
	}

	bool Scene::HasEditorAnimatedContent()
	{
		// The editor Scene view is only redrawn when it is marked dirty, and every
		// time-dependent system advances inside that redraw. Content that is not
		// reported here therefore freezes until the user interacts with the
		// viewport (mouse press, camera move, ...).
		auto& registry = m_Registry;
		for (const auto raw : registry.view<Animator3DComponent>())
		{
			const auto& animator = registry.get<Animator3DComponent>(raw);
			if (!animator.Enabled || !animator.Playing)
				continue;
			if (!IsVisibleInEditorScene(Entity(raw, this)))
				continue;
			return true;
		}
		for (const auto raw : registry.view<AnimatorComponent>())
		{
			const auto& animator = registry.get<AnimatorComponent>(raw);
			if (!animator.Enabled)
				continue;
			if (animator.BindingKind == AnimatorTargetKind::Skeletal
				&& !IsVisibleInEditorScene(Entity(raw, this)))
				continue;
			return true;
		}
		for (const auto raw : registry.view<ParticleSystem3D>())
		{
			const auto& system = registry.get<ParticleSystem3D>(raw);
			if (!system.Enabled || !system.Emitting)
				continue;
			const Entity entity(raw, this);
			if (!system.Preview && entity.GetUUID() != m_EditorPreviewEntity)
				continue;
			if (!IsVisibleInEditorScene(entity))
				continue;
			return true;
		}
		for (const auto raw : registry.view<ParticleSystem2D>())
		{
			const auto& system = registry.get<ParticleSystem2D>(raw);
			if (!system.RuntimeInitialized)
				continue;
			if (!IsVisibleInEditorScene(Entity(raw, this)))
				continue;
			return true;
		}
		for (const auto raw : registry.view<ParticleSystemComponent>())
		{
			const auto& system = registry.get<ParticleSystemComponent>(raw);
			if (!system.Runtime.EditorPreviewActive)
				continue;
			if (!IsVisibleInEditorScene(Entity(raw, this)))
				continue;
			return true;
		}
		if (!registry.view<TilemapRenderer2D>().empty())
			return true;
		for (const auto raw : registry.view<SpriteRenderer>())
		{
			const auto& sprite = registry.get<SpriteRenderer>(raw);
			if (sprite.RuntimeSpriteOverrideActive
				|| static_cast<uint64_t>(sprite.MaterialHandle) != 0)
				return true;
		}
		return false;
	}

	void Scene::OnUpdateEditor(Timestep ts, const RenderCameraView& view, bool allowSky, bool defaultSky)
	{
		TC_PROFILE_SCOPE("Scene Editor Render");
		RenderTransformCacheScope transformCache(*this);
		if (!m_RuntimeRunning)
			{ AdvanceOpenWorldTime(ts.GetSeconds()); UpdateParticlePreviews(*this, m_Registry, ts.GetSeconds()); UpdateParticles3D(ts.GetSeconds(),true); AdvanceAnimations3D(ts.GetSeconds(),true); }
		Renderer3D::BeginScene(view);
		Render3DComponents(true, allowSky, defaultSky);
		ExecuteOutputGraph(m_ViewportWidth, m_ViewportHeight, {}, {
			{"EditorCamera3D", [&] {
				Renderer3D::EndScene();
			}},
			{"EditorSprites", [&] {
				Renderer2D::BeginScene(view);

				// Allow later sorted sprites and text to paint over coplanar fragments.
				RenderCommand::SetDepthLessEqual(true);
				Render2DComponents(view.ViewProjection,
					RuntimeUIVisibilityMode::Editor);

				Renderer2D::EndScene();
				RenderCommand::SetDepthLessEqual(false);
			}},
			{"EditorCanvas", [&] {
				RuntimeUISystem::RenderEditorCanvas(*this, m_Registry,
					view.ViewProjection,
					RuntimeUIVisibilityMode::Editor);
			}},
		});

	}

	void Scene::AddDebugLine(const glm::vec3& start, const glm::vec3& end,
		const glm::vec4& color, float duration)
	{
		if (!std::isfinite(start.x) || !std::isfinite(start.y) || !std::isfinite(start.z)
			|| !std::isfinite(end.x) || !std::isfinite(end.y) || !std::isfinite(end.z)
			|| !std::isfinite(color.r) || !std::isfinite(color.g) || !std::isfinite(color.b) || !std::isfinite(color.a))
			return;
		constexpr size_t MaxDebugLines = 16384;
		if (m_DebugLines.size() >= MaxDebugLines)
			return;
		const float clampedDuration = std::isfinite(duration) && duration > 0.0f ? duration : 0.0f;
		m_DebugLines.push_back({ start, end, color, clampedDuration });
	}

	void Scene::AdvanceDebugLines(float dt)
	{
		if (m_DebugLines.empty())
			return;
		std::erase_if(m_DebugLines, [dt](DebugLine3D& line)
		{
			if (line.RemainingSeconds <= 0.0f)
				return true;
			line.RemainingSeconds -= dt;
			return line.RemainingSeconds <= 0.0f;
		});
	}

	void Scene::ClearDebugLines()
	{
		m_DebugLines.clear();
	}

	void Scene::OnRenderRuntime()
	{
		RenderRuntimeScene();
	}

	void Scene::OnViewportResize(uint32_t width, uint32_t height)
	{
		m_ViewportWidth = width;
		m_ViewportHeight = height;

		// Resize our non-FixedAspectRatio cameras
		auto view = m_Registry.view<C_Camera>();
		for (auto entity : view)
		{
			auto& camera = view.get<C_Camera>(entity);
			if (!camera.FixedAspectRatio)
				camera._Camera.SetViewportSize(width, height);
		}

	}

	void Scene::SetRuntimeUIViewportMetrics(const glm::vec2& screenOrigin,
		float dpiScale, const glm::vec2& screenToFramebufferScale)
	{
		m_RuntimeUIViewportOrigin = std::isfinite(screenOrigin.x)
			&& std::isfinite(screenOrigin.y)
			? screenOrigin : glm::vec2(0.0f);
		m_RuntimeUIDPIScale = std::isfinite(dpiScale) && dpiScale > 0.0f
			? std::clamp(dpiScale, 0.25f, 8.0f) : 1.0f;
		m_RuntimeUIScreenToFramebufferScale =
			std::isfinite(screenToFramebufferScale.x)
			&& std::isfinite(screenToFramebufferScale.y)
			&& screenToFramebufferScale.x > 0.0f
			&& screenToFramebufferScale.y > 0.0f
			? glm::clamp(screenToFramebufferScale, glm::vec2(0.1f),
				glm::vec2(32.0f)) : glm::vec2(1.0f);
	}

}
