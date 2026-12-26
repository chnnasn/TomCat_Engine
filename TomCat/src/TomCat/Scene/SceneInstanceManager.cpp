#include "tcpch.h"
#include "SceneInstanceManager.h"

#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/SceneSerializer.h"

#include <algorithm>
#include <atomic>
#include <unordered_set>

namespace TomCat {

	namespace {

		std::string BuildSimpleEntityPath(const Scene& scene, UUID id)
		{
			Scene& ms = const_cast<Scene&>(scene);
			std::vector<std::string> parts;
			std::unordered_set<uint64_t> guard;
			UUID cur = id;
			while (static_cast<uint64_t>(cur) != 0 && guard.insert(static_cast<uint64_t>(cur)).second)
			{
				Entity e = ms.FindEntityByUUID(cur);
				if (!e) break;
				parts.push_back(e.HasComponent<Tag>() ? e.GetComponent<Tag>()._Tag : "Entity");
				Entity p = ms.GetParent(e);
				cur = p ? p.GetUUID() : UUID(0);
			}
			std::reverse(parts.begin(), parts.end());
			std::string out;
			for (size_t i = 0; i < parts.size(); ++i)
			{
				if (i > 0) out += '/';
				out += parts[i];
			}
			return out;
		}

		bool CloneSubtreeIntoHost(
			const Scene& templateScene,
			Scene& hostScene,
			UUID templateEntityId,
			Entity hostParent,
			std::unordered_map<UUID, UUID>& templateToLive,
			std::unordered_map<uint64_t, UUID>& localIdToLive,
			std::unordered_map<std::string, UUID>& localNameToLive,
			std::vector<UUID>& ownedEntities,
			std::string& outError)
		{
			Scene& mutableTemplate = const_cast<Scene&>(templateScene);
			Entity src = mutableTemplate.FindEntityByUUID(templateEntityId);
			if (!src)
				return true;

			const std::string name = src.HasComponent<Tag>() ? src.GetComponent<Tag>()._Tag : "Entity";
			Entity dst = hostScene.CreateEntity(name);
			const UUID freshUUID = dst.GetUUID();
			templateToLive[templateEntityId] = freshUUID;
			localIdToLive[static_cast<uint64_t>(templateEntityId)] = freshUUID;
			if (!name.empty() && localNameToLive.find(name) == localNameToLive.end())
				localNameToLive[name] = freshUUID;
			ownedEntities.push_back(freshUUID);

			if (!ComponentRegistry::Get().CopyRegisteredComponents(src, dst, outError))
				return false;
			dst.GetComponent<ID>().id = freshUUID;

			// Give each instantiated script attachment a fresh AttachmentID so two instances
			// of the same template never collide in ScriptEngine.
			if (dst.HasComponent<CSharpScripts>())
			{
				for (auto& script : dst.GetComponent<CSharpScripts>().Scripts)
					script.AttachmentID = UUID();
			}

			if (hostParent)
				hostScene.SetParent(dst, hostParent);

			if (src.HasComponent<Transform>())
			{
				const auto& tc = src.GetComponent<Transform>();
				hostScene.SetLocalTransform(dst, tc._LocalTranslation, tc._LocalRotation, tc._LocalScale);
			}

			for (UUID childId : templateScene.GetChildrenUUIDsByUUIDRef(templateEntityId))
			{
				if (!CloneSubtreeIntoHost(templateScene, hostScene, childId, dst,
					templateToLive, localIdToLive, localNameToLive, ownedEntities, outError))
					return false;
			}
			return true;
		}

	} // namespace

	bool SceneInstanceManager::ValidateTemplateScene(const Scene& templateScene, std::string& outError)
	{
		outError.clear();
		Scene& ms = const_cast<Scene&>(templateScene);
		const auto& order = templateScene.GetEntityOrder();
		if (order.empty())
		{
			outError = "Template scene contains no entities.";
			return false;
		}

		for (UUID id : order)
		{
			Entity e = ms.FindEntityByUUID(id);
			if (!e)
				continue;
			if (e.HasComponent<C_Camera>() && e.GetComponent<C_Camera>().Primary)
			{
				outError = "Repeatable room scene must not contain a Primary Camera: " + BuildSimpleEntityPath(templateScene, id);
				return false;
			}
			if (e.HasComponent<AudioListener>())
			{
				outError = "Repeatable room scene must not contain an AudioListener: " + BuildSimpleEntityPath(templateScene, id);
				return false;
			}
			if (e.HasComponent<Environment3D>())
			{
				outError = "Repeatable room scene must not contain a global Environment3D: " + BuildSimpleEntityPath(templateScene, id);
				return false;
			}
		}
		return true;
	}

	SceneInstanceHandle SceneInstanceManager::InstantiateFromSceneTemplate(
		Scene& hostScene,
		const Scene& templateScene,
		AssetHandle templateAssetHandle,
		const SceneInstanceSpawnOptions& options,
		std::string& outError)
	{
		outError.clear();
		if (!ValidateTemplateScene(templateScene, outError))
			return {};

		if (!options.PlacementKey.empty() && FindByPlacementKey(options.PlacementKey).IsValid())
		{
			outError = "An active SceneInstance already exists with PlacementKey '" + options.PlacementKey + "'.";
			return {};
		}

		// Collect top-level roots of templateScene
		Scene& mutableTemplate = const_cast<Scene&>(templateScene);
		const std::vector<UUID> templateRoots = mutableTemplate.GetRootEntityUUIDs();
		if (templateRoots.empty())
		{
			outError = "Template scene has no root entities.";
			return {};
		}

		std::unordered_map<UUID, UUID> templateToLive;
		std::unordered_map<uint64_t, UUID> localIdToLive;
		std::unordered_map<std::string, UUID> localNameToLive;
		std::vector<UUID> ownedEntities;

		auto rollbackOwned = [&]()
		{
			for (auto it = ownedEntities.rbegin(); it != ownedEntities.rend(); ++it)
			{
				if (Entity e = hostScene.FindEntityByUUID(*it))
					hostScene.DestroyEntity(e);
			}
		};

		// Always create or use a clean single InstanceRoot so multi-root room scenes
		// automatically receive unified pose transform without forcing authors to pre-wrap.
		const std::string rootName = options.PlacementKey.empty()
			? "SceneInstanceRoot" : ("Instance_" + options.PlacementKey);
		Entity instanceRoot = hostScene.CreateEntity(rootName);
		ownedEntities.push_back(instanceRoot.GetUUID());
		hostScene.SetWorldTransform(instanceRoot, options.Position, options.Rotation, options.Scale);

		for (UUID rootId : templateRoots)
		{
			if (!CloneSubtreeIntoHost(templateScene, hostScene, rootId, instanceRoot,
				templateToLive, localIdToLive, localNameToLive, ownedEntities, outError))
			{
				rollbackOwned();
				return {};
			}
		}

		// Remap internal entity references within this instance only; clear dangling external refs
		// (or bind explicitly via options.ExternalBindings).
		for (UUID liveId : ownedEntities)
		{
			if (liveId == instanceRoot.GetUUID())
				continue;
			Entity live = hostScene.FindEntityByUUID(liveId);
			if (!live)
				continue;
			std::string remapErr;
			if (!ComponentRegistry::Get().RemapEntityReferences(
				live, templateToLive, MissingEntityReferencePolicy::Clear, remapErr))
			{
				outError = "Failed remapping internal instance references: " + remapErr;
				rollbackOwned();
				return {};
			}
			if (live.HasComponent<CSharpScripts>())
			{
				for (auto& script : live.GetComponent<CSharpScripts>().Scripts)
				{
					for (auto& field : script.Fields)
					{
						if (field.Type != ScriptFieldType::Entity)
							continue;
						if (auto* refRaw = std::get_if<uint64_t>(&field.Value))
						{
							auto it = templateToLive.find(UUID(*refRaw));
							if (it != templateToLive.end())
							{
								*refRaw = static_cast<uint64_t>(it->second);
							}
							else
							{
								auto bindIt = options.ExternalBindings.find(field.Name);
								*refRaw = (bindIt != options.ExternalBindings.end()) ? static_cast<uint64_t>(bindIt->second) : 0ULL;
							}
						}
					}
				}
			}
		}

		hostScene.SyncTransformHierarchy();

		// Allocate generation-checked slot
		uint32_t slotIndex = 0;
		for (uint32_t i = 0; i < static_cast<uint32_t>(m_Slots.size()); ++i)
		{
			if (!m_Slots[i].Occupied)
			{
				slotIndex = i + 1;
				break;
			}
		}
		if (slotIndex == 0)
		{
			m_Slots.emplace_back();
			slotIndex = static_cast<uint32_t>(m_Slots.size());
		}

		SlotEntry& slot = m_Slots[slotIndex - 1];
		// Handles can cross managed scene transitions. Do not restart generations
		// at one in each new manager, even when a caller supplies a null context.
		static std::atomic<uint32_t> nextGeneration{ 1 };
		do { slot.Generation = nextGeneration.fetch_add(1, std::memory_order_relaxed); }
		while (slot.Generation == 0);
		slot.Occupied = true;
		slot.Record.Handle = { slotIndex, slot.Generation };
		slot.Record.TemplateAsset = templateAssetHandle;
		slot.Record.PlacementKey = options.PlacementKey;
		slot.Record.RootEntityUUID = instanceRoot.GetUUID();
		slot.Record.OwnedEntities = std::move(ownedEntities);
		slot.Record.LocalIdToLiveUUID = std::move(localIdToLive);
		slot.Record.LocalNameToLiveUUID = std::move(localNameToLive);
		slot.Record.Active = true;

		if (!options.RestoreSavedState && !options.PlacementKey.empty())
			m_SavedStates.erase(options.PlacementKey);
		if (hostScene.IsRuntimeRunning() && !slot.Record.OwnedEntities.empty())
		{
			hostScene.QueueRuntimeEntityBatchCreated(slot.Record.OwnedEntities);
			hostScene.NotifyRuntimeComponentEdited();
		}

		return slot.Record.Handle;
	}

	SceneInstanceHandle SceneInstanceManager::InstantiateFromSceneAsset(
		Scene& hostScene,
		AssetHandle sceneAssetHandle,
		const SceneInstanceSpawnOptions& options,
		std::string& outError)
	{
		outError.clear();
		if (static_cast<uint64_t>(sceneAssetHandle) == 0)
		{
			outError = "Scene template AssetHandle is zero.";
			return {};
		}

		std::vector<uint8_t> bytes;
		AssetType type = AssetType::None;
		if (!AssetManager::Get().ReadAssetBytes(sceneAssetHandle, bytes, &type) || type != AssetType::Scene)
		{
			outError = "Could not read Scene template asset handle " +
				std::to_string(static_cast<uint64_t>(sceneAssetHandle));
			return {};
		}

		Ref<Scene> decoded = CreateRef<Scene>();
		SceneSerializer serializer(decoded);
		if (!serializer.DeserializeDocument(bytes, "SceneInstanceTemplate", true))
		{
			outError = "Failed to decode Scene template asset handle " +
				std::to_string(static_cast<uint64_t>(sceneAssetHandle));
			return {};
		}

		return InstantiateFromSceneTemplate(hostScene, *decoded, sceneAssetHandle, options, outError);
	}

	bool SceneInstanceManager::RegisterDynamicEntity(SceneInstanceHandle handle, UUID entityUUID)
	{
		if (!IsAlive(handle) || static_cast<uint64_t>(entityUUID) == 0)
			return false;
		auto& owned = m_Slots[handle.Slot - 1].Record.OwnedEntities;
		if (std::find(owned.begin(), owned.end(), entityUUID) == owned.end())
			owned.push_back(entityUUID);
		return true;
	}

	Entity SceneInstanceManager::ResolveEntityByLocalId(Scene& hostScene, SceneInstanceHandle handle, uint64_t localId) const
	{
		const SceneInstanceRecord* rec = FindRecord(handle);
		if (!rec)
			return {};
		auto it = rec->LocalIdToLiveUUID.find(localId);
		if (it == rec->LocalIdToLiveUUID.end())
			return {};
		return hostScene.FindEntityByUUID(it->second);
	}

	Entity SceneInstanceManager::ResolveEntityByName(Scene& hostScene, SceneInstanceHandle handle, const std::string& name) const
	{
		const SceneInstanceRecord* rec = FindRecord(handle);
		if (!rec)
			return {};
		if (auto it = rec->LocalNameToLiveUUID.find(name); it != rec->LocalNameToLiveUUID.end())
		{
			if (Entity mapped = hostScene.FindEntityByUUID(it->second))
				return mapped;
		}
		for (UUID id : rec->OwnedEntities)
		{
			Entity e = hostScene.FindEntityByUUID(id);
			if (e && e.HasComponent<Tag>() && e.GetComponent<Tag>()._Tag == name)
				return e;
		}
		return {};
	}

	bool SceneInstanceManager::IsAlive(SceneInstanceHandle handle) const
	{
		if (!handle.IsValid() || handle.Slot > m_Slots.size())
			return false;
		const SlotEntry& slot = m_Slots[handle.Slot - 1];
		return slot.Occupied && slot.Generation == handle.Generation && slot.Record.Active;
	}

	const SceneInstanceRecord* SceneInstanceManager::FindRecord(SceneInstanceHandle handle) const
	{
		if (!IsAlive(handle))
			return nullptr;
		return &m_Slots[handle.Slot - 1].Record;
	}

	SceneInstanceHandle SceneInstanceManager::FindByPlacementKey(const std::string& placementKey) const
	{
		if (placementKey.empty())
			return {};
		for (const auto& slot : m_Slots)
		{
			if (slot.Occupied && slot.Record.Active && slot.Record.PlacementKey == placementKey)
				return slot.Record.Handle;
		}
		return {};
	}

	void SceneInstanceManager::SetInstanceStateValue(const std::string& placementKey, const std::string& key, const std::string& value)
	{
		if (placementKey.empty() || key.empty())
			return;
		m_SavedStates[placementKey].KeyValues[key] = value;
	}

	bool SceneInstanceManager::TryGetInstanceStateValue(const std::string& placementKey, const std::string& key, std::string& outValue) const
	{
		auto it = m_SavedStates.find(placementKey);
		if (it == m_SavedStates.end())
			return false;
		auto kv = it->second.KeyValues.find(key);
		if (kv == it->second.KeyValues.end())
			return false;
		outValue = kv->second;
		return true;
	}

	const SceneInstanceRecord* SceneInstanceManager::FindOwner(UUID entity) const
	{
		for (const auto& slot : m_Slots)
		{
			const auto& record = slot.Record;
			if (slot.Occupied && record.Active &&
				std::find(record.OwnedEntities.begin(), record.OwnedEntities.end(), entity) != record.OwnedEntities.end())
				return &record;
		}
		return nullptr;
	}

	void SceneInstanceManager::RollbackCreatedRoots(Scene& scene, std::span<const UUID> entities)
	{
		// Resolve before teardown: callbacks can grow/reallocate the slot array.
		std::vector<SceneInstanceHandle> failed;
		for (const auto& slot : m_Slots)
			if (slot.Occupied && slot.Record.Active &&
				std::find(entities.begin(), entities.end(), slot.Record.RootEntityUUID) != entities.end())
				failed.push_back(slot.Record.Handle);
		for (auto handle : failed)
			UnloadInstance(scene, handle, true);
	}

	bool SceneInstanceManager::RetireInstance(SceneInstanceHandle handle, bool saveState, std::vector<UUID>& owned)
	{
		if (!IsAlive(handle))
			return false;

		SlotEntry& slot = m_Slots[handle.Slot - 1];
		const std::string placementKey = slot.Record.PlacementKey;
		owned = std::move(slot.Record.OwnedEntities);

		// Mark inactive and bump generation FIRST so any re-entrant callbacks/commands
		// see this handle as expired immediately.
		slot.Record.Active = false;
		slot.Occupied = false;
		slot.Generation += 1;
		slot.Record.OwnedEntities.clear();
		slot.Record.LocalIdToLiveUUID.clear();
		slot.Record.LocalNameToLiveUUID.clear();
		slot.Record.RootEntityUUID = UUID(0);

		if (!saveState && !placementKey.empty())
			m_SavedStates.erase(placementKey);

		if (m_OnUnload)
			m_OnUnload(handle, placementKey);

		return true;
	}

	static void DestroyOwnedEntities(Scene& hostScene, const std::vector<UUID>& entitiesToDestroy)
	{
		for (auto it = entitiesToDestroy.rbegin(); it != entitiesToDestroy.rend(); ++it)
		{
			if (Entity e = hostScene.FindEntityByUUID(*it))
				hostScene.DestroyEntity(e);
		}
	}

	bool SceneInstanceManager::UnloadInstance(Scene& hostScene, SceneInstanceHandle handle, bool saveState)
	{
		std::vector<UUID> entities;
		if (!RetireInstance(handle, saveState, entities)) return false;
		DestroyOwnedEntities(hostScene, entities);
		return true;
	}

	bool SceneInstanceManager::RequestUnload(SceneInstanceHandle handle, bool saveState)
	{
		std::vector<UUID> entities;
		if (!RetireInstance(handle, saveState, entities)) return false;
		m_PendingDestruction.insert(m_PendingDestruction.end(), entities.begin(), entities.end());
		return true;
	}

	void SceneInstanceManager::FlushPendingUnloads(Scene& hostScene)
	{
		if (m_PendingDestruction.empty()) return;
		std::vector<UUID> entities;
		entities.swap(m_PendingDestruction);
		DestroyOwnedEntities(hostScene, entities);
	}

	void SceneInstanceManager::ClearAll(Scene* hostScene)
	{
		if (hostScene) FlushPendingUnloads(*hostScene);
		else m_PendingDestruction.clear();
		for (uint32_t i = 0; i < static_cast<uint32_t>(m_Slots.size()); ++i)
		{
			if (m_Slots[i].Occupied && m_Slots[i].Record.Active)
			{
				const SceneInstanceHandle h = m_Slots[i].Record.Handle;
				if (hostScene)
					UnloadInstance(*hostScene, h, false);
				else
				{
					m_Slots[i].Record.Active = false;
					m_Slots[i].Occupied = false;
					m_Slots[i].Generation += 1;
				}
			}
		}
		m_SavedStates.clear();
	}

	size_t SceneInstanceManager::GetActiveInstanceCount() const
	{
		size_t count = 0;
		for (const auto& slot : m_Slots)
		{
			if (slot.Occupied && slot.Record.Active)
				++count;
		}
		return count;
	}

}
