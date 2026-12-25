#include "PrefabAuthoringTools.h"

#include "EditorAlignmentTools.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/SceneSerializer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace TomCat {

	namespace {

		void CollectSubtree(const Scene& scene, UUID id, std::unordered_set<uint64_t>& out, std::vector<UUID>& order)
		{
			if (static_cast<uint64_t>(id) == 0 || !out.insert(static_cast<uint64_t>(id)).second)
				return;
			order.push_back(id);
			for (UUID child : scene.GetChildrenUUIDsByUUIDRef(id))
				CollectSubtree(scene, child, out, order);
		}

		bool HasUnrepresentableScale(const glm::vec3& s)
		{
			return !std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z) ||
				std::abs(s.x) < 1e-6f || std::abs(s.y) < 1e-6f || std::abs(s.z) < 1e-6f;
		}

		bool CopyEntityHierarchyIntoStaging(
			const Scene& source,
			Scene& staging,
			UUID srcId,
			Entity stagingParent,
			std::unordered_map<uint64_t, UUID>& srcToStaging,
			std::string& outError)
		{
			Scene& mutableSource = const_cast<Scene&>(source);
			Entity src = mutableSource.FindEntityByUUID(srcId);
			if (!src)
				return true;

			if (src.HasComponent<Transform>() && HasUnrepresentableScale(src.GetComponent<Transform>()._Scale))
			{
				outError = "Selected entity has zero or non-finite scale that cannot be exported safely.";
				return false;
			}

			const std::string name = src.HasComponent<Tag>() ? src.GetComponent<Tag>()._Tag : "Entity";
			Entity dst = staging.CreateEntity(name);
			const UUID freshUUID = dst.GetUUID();
			srcToStaging[static_cast<uint64_t>(srcId)] = freshUUID;

			if (!ComponentRegistry::Get().CopyRegisteredComponents(src, dst, outError))
				return false;
			dst.GetComponent<ID>().id = freshUUID;

			if (stagingParent)
				staging.SetParent(dst, stagingParent);

			if (src.HasComponent<Transform>())
			{
				const auto& tc = src.GetComponent<Transform>();
				staging.SetWorldTransform(dst, tc._Translation, tc._Rotation, tc._Scale);
			}

			for (UUID childId : source.GetChildrenUUIDsByUUIDRef(srcId))
			{
				if (!CopyEntityHierarchyIntoStaging(source, staging, childId, dst, srcToStaging, outError))
					return false;
			}
			return true;
		}

		Entity FindEntityByTagName(Scene& scene, const std::string& tagName)
		{
			for (UUID id : scene.GetEntityOrder())
			{
				Entity e = scene.FindEntityByUUID(id);
				if (e && e.HasComponent<Tag>() && e.GetComponent<Tag>()._Tag == tagName)
					return e;
			}
			return {};
		}

	} // namespace

	std::vector<PrefabDependencySlot> PrefabAuthoringTools::DetectExternalDependencies(
		const Scene& source,
		const std::vector<UUID>& selection)
	{
		std::vector<PrefabDependencySlot> slots;
		const std::vector<UUID> roots = EditorAlignmentTools::FilterTopLevelSelection(source, selection);
		std::unordered_set<uint64_t> included;
		std::vector<UUID> order;
		for (UUID root : roots)
			CollectSubtree(source, root, included, order);

		Scene& mutableSource = const_cast<Scene&>(source);
		const auto& descriptors = ComponentRegistry::Get().GetDescriptors();

		for (UUID id : order)
		{
			Entity entity = mutableSource.FindEntityByUUID(id);
			if (!entity)
				continue;
			const std::string entityName = entity.HasComponent<Tag>() ? entity.GetComponent<Tag>()._Tag : "Entity";

			for (const auto& desc : descriptors)
			{
				if (!desc.Has || !desc.Has(entity))
					continue;
				for (const auto& prop : desc.Properties)
				{
					if (!prop.EntityReference || !prop.Get)
						continue;
					const PropertyValue val = prop.Get(entity);
					if (const auto* refId = std::get_if<uint64_t>(&val))
					{
						if (*refId != 0 && included.find(*refId) == included.end())
						{
							PrefabDependencySlot slot;
							slot.LocalEntityID = static_cast<uint64_t>(id);
							slot.LocalEntityName = entityName;
							slot.OwnerKind = "Component";
							slot.OwnerName = desc.StableName;
							slot.FieldName = prop.StableName;
							slot.ComponentOrAttachmentId = desc.TypeId;
							slot.PropertyId = static_cast<uint64_t>(prop.PropertyId);
							slot.OriginalExternalUUID = UUID(*refId);
							slot.Required = true;
							slots.push_back(std::move(slot));
						}
					}
				}
			}

			if (entity.HasComponent<CSharpScripts>())
			{
				const auto& scripts = entity.GetComponent<CSharpScripts>();
				for (const auto& entry : scripts.Scripts)
				{
					for (const auto& field : entry.Fields)
					{
						if (field.Type != ScriptFieldType::Entity)
							continue;
						if (const auto* refRaw = std::get_if<uint64_t>(&field.Value))
						{
							const uint64_t raw = *refRaw;
							if (raw != 0 && included.find(raw) == included.end())
							{
								PrefabDependencySlot slot;
								slot.LocalEntityID = static_cast<uint64_t>(id);
								slot.LocalEntityName = entityName;
								slot.OwnerKind = "CSharpScript";
								slot.OwnerName = entry.LastKnownClassName;
								slot.FieldName = field.Name;
								slot.ComponentOrAttachmentId = entry.AttachmentID;
								slot.ScriptFieldId = field.FieldID;
								slot.OriginalExternalUUID = UUID(raw);
								slot.Required = true;
								slots.push_back(std::move(slot));
							}
						}
					}
				}
			}
		}

		return slots;
	}

	PrefabMultiExportResult PrefabAuthoringTools::ExportSelectionToPrefabCopy(
		const Scene& source,
		const std::vector<UUID>& selection,
		UUID primarySelection,
		const std::filesystem::path& destinationFilePath,
		const PrefabMultiExportOptions& options)
	{
		PrefabMultiExportResult result;
		const std::vector<UUID> roots = EditorAlignmentTools::FilterTopLevelSelection(source, selection);
		if (roots.empty())
		{
			result.Error = "No valid entities selected for Prefab export.";
			return result;
		}

		result.DiscoveredSlots = DetectExternalDependencies(source, selection);
		if (!result.DiscoveredSlots.empty() && !options.StripExternalReferencesIntoSlots)
		{
			result.Error = "Selection contains " + std::to_string(result.DiscoveredSlots.size()) +
				" unresolved external entity reference(s).";
			return result;
		}

		Ref<Scene> staging = CreateRef<Scene>();
		Entity rootEntity;
		std::unordered_map<uint64_t, UUID> srcToStaging;

		if (roots.size() == 1)
		{
			if (!CopyEntityHierarchyIntoStaging(source, *staging, roots.front(), Entity{}, srcToStaging, result.Error))
				return result;
			rootEntity = staging->FindEntityByUUID(srcToStaging[static_cast<uint64_t>(roots.front())]);
		}
		else
		{
			// Compute pivot for synthesized common root
			glm::vec3 pivot(0.0f);
			Scene& mutableSource = const_cast<Scene&>(source);
			bool hasPivot = false;
			if (options.PivotMode == PrefabExportPivotMode::PrimarySelection)
			{
				Entity primary = mutableSource.FindEntityByUUID(primarySelection);
				if (primary && primary.HasComponent<Transform>())
				{
					pivot = primary.GetComponent<Transform>()._Translation;
					hasPivot = true;
				}
			}
			if (!hasPivot)
			{
				glm::vec3 minB(std::numeric_limits<float>::max());
				glm::vec3 maxB(std::numeric_limits<float>::lowest());
				for (UUID id : roots)
				{
					Entity e = mutableSource.FindEntityByUUID(id);
					glm::vec3 mn(0.0f), mx(0.0f);
					if (EditorAlignmentTools::ComputeEntityWorldBounds(source, e, mn, mx))
					{
						minB = glm::min(minB, mn);
						maxB = glm::max(maxB, mx);
						hasPivot = true;
					}
				}
				if (hasPivot)
					pivot = (minB + maxB) * 0.5f;
			}

			rootEntity = staging->CreateEntity(options.RootName.empty() ? "PrefabRoot" : options.RootName);
			staging->SetWorldTransform(rootEntity, pivot, glm::vec3(0.0f), glm::vec3(1.0f));

			for (UUID id : roots)
			{
				if (!CopyEntityHierarchyIntoStaging(source, *staging, id, rootEntity, srcToStaging, result.Error))
					return result;
			}
		}

		// Remap internal references and clear external references (converted to dependency slots)
		std::unordered_map<UUID, UUID> uuidMap;
		for (const auto& [srcRaw, dstUuid] : srcToStaging)
			uuidMap[UUID(srcRaw)] = dstUuid;

		for (const auto& [_, dstUuid] : srcToStaging)
		{
			Entity dst = staging->FindEntityByUUID(dstUuid);
			if (!dst)
				continue;
			std::string remapErr;
			if (!ComponentRegistry::Get().RemapEntityReferences(
				dst, uuidMap, MissingEntityReferencePolicy::Clear, remapErr))
			{
				result.Error = "Failed to remap internal references: " + remapErr;
				return result;
			}
			if (dst.HasComponent<CSharpScripts>())
			{
				for (auto& script : dst.GetComponent<CSharpScripts>().Scripts)
				{
					for (auto& field : script.Fields)
					{
						if (field.Type != ScriptFieldType::Entity)
							continue;
						if (auto* refRaw = std::get_if<uint64_t>(&field.Value))
						{
							if (*refRaw == 0)
								continue;
							auto it = uuidMap.find(UUID(*refRaw));
							*refRaw = (it != uuidMap.end()) ? static_cast<uint64_t>(it->second) : 0ULL;
						}
					}
				}
			}
		}

		// Update slot LocalEntityID to point at the staging entity's UUID/LocalID for caller clarity
		for (auto& slot : result.DiscoveredSlots)
		{
			auto it = srcToStaging.find(slot.LocalEntityID);
			if (it != srcToStaging.end())
				slot.LocalEntityID = static_cast<uint64_t>(it->second);
		}

		staging->SyncTransformHierarchy();

		// Validate via PrefabArchiveCodec capture + encode + decode roundtrip before writing
		PrefabArchive archive;
		if (!PrefabArchiveCodec::CaptureSubtree(staging, rootEntity, archive, result.Error))
			return result;

		if (!destinationFilePath.empty())
		{
			AssetHandle savedHandle(0);
			if (!PrefabArchiveCodec::SaveSubtree(staging, rootEntity, destinationFilePath, &savedHandle))
			{
				result.Error = "Failed saving Prefab archive to " + destinationFilePath.generic_string();
				return result;
			}
			result.SavedHandle = savedHandle;
			result.SavedPath = destinationFilePath;
		}

		result.Succeeded = true;
		return result;
	}

	IsolatedPrefabTestSession PrefabAuthoringTools::BuildIsolatedTestSceneFromArchive(
		const PrefabArchive& archive,
		const std::vector<PrefabDependencySlot>& declaredSlots,
		const IsolatedPrefabTestOptions& options)
	{
		IsolatedPrefabTestSession session;
		session.TestScene = CreateRef<Scene>();

		if (options.IncludeDefaultCamera)
		{
			Entity cam = session.TestScene->CreateEntity("TestCamera");
			auto& c = cam.AddComponent<C_Camera>();
			c.Primary = true;
			session.TestScene->SetWorldTransform(cam, { 0.0f, 3.0f, -8.0f }, { -0.25f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f });
		}
		if (options.IncludeDefaultLight)
		{
			Entity light = session.TestScene->CreateEntity("TestSun");
			auto& l = light.AddComponent<Light3D>();
			l.Type = 0; // Directional
			l.Intensity = 2.0f;
			session.TestScene->SetWorldTransform(light, { 0.0f, 6.0f, 0.0f }, { -0.8f, 0.4f, 0.0f }, { 1.0f, 1.0f, 1.0f });
		}
		if (options.IncludeGroundPlane)
		{
			Entity ground = session.TestScene->CreateEntity("TestGround");
			auto& col = ground.AddComponent<BoxCollider3D>();
			col.Size = { 20.0f, 0.5f, 20.0f };
			session.TestScene->SetWorldTransform(ground, { 0.0f, -0.5f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f });
		}
		if (options.IncludeSyntheticPlayer)
		{
			Entity player = session.TestScene->CreateEntity("Player");
			auto& meta = player.AddComponent<EntityMetadata>();
			meta.GameplayTag = "Player";
			auto& col = player.AddComponent<BoxCollider3D>();
			col.Size = { 0.4f, 0.9f, 0.4f };
			session.TestScene->SetWorldTransform(player, options.SyntheticPlayerPosition, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f });
			session.SyntheticPlayerUUID = player.GetUUID();
		}

		PrefabInstantiateOptions instOpts;
		instOpts.RootWorldPosition = options.TargetSpawnPosition;
		instOpts.ResolveAssets = true;
		PrefabInstantiationResult instResult;
		if (!PrefabArchiveCodec::Instantiate(archive, *session.TestScene, instOpts, instResult, session.Error))
			return session;

		session.TargetRootUUID = instResult.Root.GetUUID();

		// Pre-start dependency slot resolution & injection
		for (const auto& slot : declaredSlots)
		{
			// Locate instantiated target entity by LocalID or entity name
			Entity holder;
			auto mapped = instResult.LocalToSceneUUID.find(slot.LocalEntityID);
			if (mapped != instResult.LocalToSceneUUID.end())
				holder = session.TestScene->FindEntityByUUID(mapped->second);
			if (!holder && !slot.LocalEntityName.empty())
				holder = FindEntityByTagName(*session.TestScene, slot.LocalEntityName);

			// Resolve dependency target (explicit binding -> fallback synthetic Player)
			Entity resolvedTarget;
			std::string desiredTargetName = "Player";
			if (auto it = options.SlotBindings.find(slot.LocalEntityName + "." + slot.FieldName); it != options.SlotBindings.end())
				desiredTargetName = it->second;
			else if (auto it2 = options.SlotBindings.find(slot.FieldName); it2 != options.SlotBindings.end())
				desiredTargetName = it2->second;

			if (!desiredTargetName.empty())
				resolvedTarget = FindEntityByTagName(*session.TestScene, desiredTargetName);

			bool injected = false;
			if (holder && resolvedTarget)
			{
				if (slot.OwnerKind == "Component")
				{
					const ComponentDescriptor* desc = ComponentRegistry::Get().Find(slot.ComponentOrAttachmentId);
					if (desc && desc->Has && desc->Has(holder))
					{
						for (const auto& prop : desc->Properties)
						{
							if (prop.EntityReference && prop.StableName == slot.FieldName && prop.Set)
							{
								std::string setErr;
								if (prop.Set(holder, PropertyValue(static_cast<uint64_t>(resolvedTarget.GetUUID())), setErr))
									injected = true;
								break;
							}
						}
					}
				}
				else if (slot.OwnerKind == "CSharpScript" && holder.HasComponent<CSharpScripts>())
				{
					for (auto& script : holder.GetComponent<CSharpScripts>().Scripts)
					{
						for (auto& field : script.Fields)
						{
							if (field.Type == ScriptFieldType::Entity && field.Name == slot.FieldName)
							{
								field.Value = static_cast<uint64_t>(resolvedTarget.GetUUID());
								injected = true;
								break;
							}
						}
						if (injected) break;
					}
				}
			}

			if (injected)
				session.InjectedSlots.push_back(slot);
			else if (slot.Required)
				session.MissingRequiredSlots.push_back(slot);
		}

		if (!session.MissingRequiredSlots.empty())
		{
			session.Error = "Missing required dependency slot(s): ";
			for (size_t i = 0; i < session.MissingRequiredSlots.size(); ++i)
			{
				if (i > 0) session.Error += ", ";
				session.Error += session.MissingRequiredSlots[i].LocalEntityName + "." + session.MissingRequiredSlots[i].FieldName;
			}
			session.TestScene.reset();
			return session;
		}

		session.TestScene->SyncTransformHierarchy();
		session.Succeeded = true;
		return session;
	}

	IsolatedPrefabTestSession PrefabAuthoringTools::BuildIsolatedTestSceneFromSelection(
		const Scene& source,
		const std::vector<UUID>& selection,
		UUID primarySelection,
		const IsolatedPrefabTestOptions& options)
	{
		IsolatedPrefabTestSession session;
		const std::vector<UUID> roots = EditorAlignmentTools::FilterTopLevelSelection(source, selection);
		if (roots.empty())
		{
			session.Error = "No entity selected for isolated testing.";
			return session;
		}

		const std::vector<PrefabDependencySlot> slots = DetectExternalDependencies(source, selection);

		// Stage selection into an in-memory PrefabArchive (without touching source or disk)
		Ref<Scene> staging = CreateRef<Scene>();
		Entity rootEntity;
		std::unordered_map<uint64_t, UUID> srcToStaging;
		if (roots.size() == 1)
		{
			if (!CopyEntityHierarchyIntoStaging(source, *staging, roots.front(), Entity{}, srcToStaging, session.Error))
				return session;
			rootEntity = staging->FindEntityByUUID(srcToStaging[static_cast<uint64_t>(roots.front())]);
		}
		else
		{
			rootEntity = staging->CreateEntity("IsolatedRoot");
			for (UUID id : roots)
			{
				if (!CopyEntityHierarchyIntoStaging(source, *staging, id, rootEntity, srcToStaging, session.Error))
					return session;
			}
		}

		// Remap internal references and clear external references
		std::unordered_map<UUID, UUID> uuidMap;
		for (const auto& [srcRaw, dstUuid] : srcToStaging)
			uuidMap[UUID(srcRaw)] = dstUuid;
		for (const auto& [_, dstUuid] : srcToStaging)
		{
			Entity dst = staging->FindEntityByUUID(dstUuid);
			if (!dst) continue;
			std::string err;
			(void)ComponentRegistry::Get().RemapEntityReferences(dst, uuidMap, MissingEntityReferencePolicy::Clear, err);
			if (dst.HasComponent<CSharpScripts>())
			{
				for (auto& script : dst.GetComponent<CSharpScripts>().Scripts)
				{
					for (auto& field : script.Fields)
					{
						if (field.Type == ScriptFieldType::Entity)
						{
							if (auto* refRaw = std::get_if<uint64_t>(&field.Value))
							{
								auto it = uuidMap.find(UUID(*refRaw));
								*refRaw = (it != uuidMap.end()) ? static_cast<uint64_t>(it->second) : 0ULL;
							}
						}
					}
				}
			}
		}
		staging->SyncTransformHierarchy();

		PrefabArchive archive;
		if (!PrefabArchiveCodec::CaptureSubtree(staging, rootEntity, archive, session.Error))
			return session;

		return BuildIsolatedTestSceneFromArchive(archive, slots, options);
	}

}
