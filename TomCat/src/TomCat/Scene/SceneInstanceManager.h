#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Scene/Scene.h"

#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace TomCat {

	// Generation-checked runtime handle for a repeatable SceneInstance (v1.2 Ch.03 / V2).
	struct SceneInstanceHandle
	{
		uint32_t Slot = 0;
		uint32_t Generation = 0;

		[[nodiscard]] bool IsValid() const noexcept { return Slot != 0 && Generation != 0; }
		[[nodiscard]] uint64_t Pack() const noexcept
		{
			return (static_cast<uint64_t>(Generation) << 32) | static_cast<uint64_t>(Slot);
		}
		static SceneInstanceHandle Unpack(uint64_t packed) noexcept
		{
			return { static_cast<uint32_t>(packed & 0xFFFFFFFFULL), static_cast<uint32_t>(packed >> 32) };
		}
		bool operator==(const SceneInstanceHandle&) const = default;
	};

	struct SceneInstanceSpawnOptions
	{
		std::string PlacementKey; // Stable save key, e.g. "village/a", "village/b"
		glm::vec3 Position{ 0.0f };
		glm::vec3 Rotation{ 0.0f };
		glm::vec3 Scale{ 1.0f };
		bool RestoreSavedState = true;
		// Optional explicit dependency bindings by entity tag name (e.g. "Player")
		std::unordered_map<std::string, UUID> ExternalBindings;
	};

	struct SceneInstanceStateBlob
	{
		std::unordered_map<std::string, std::string> KeyValues;
	};

	struct SceneInstanceRecord
	{
		SceneInstanceHandle Handle;
		AssetHandle TemplateAsset{ 0 };
		std::string PlacementKey;
		UUID RootEntityUUID{ 0 };
		std::vector<UUID> OwnedEntities;
		std::unordered_map<uint64_t, UUID> LocalIdToLiveUUID;
		std::unordered_map<std::string, UUID> LocalNameToLiveUUID;
		bool Active = false;
	};

	// Manages multiple independent instances of the SAME scene (or prefab) template
	// inside a shared host Scene without breaking SceneManager's Additive deduplication.
	// Enforces:
	//  - Scene-to-single-root template validation (rejects Primary Camera / AudioListener / Environment3D)
	//  - Auto-synthesized InstanceRoot when a room scene has multiple top-level entities
	//  - Independent LocalID -> live UUID + AttachmentID remapping per instance
	//  - Generation-checked command dispatch & clean unload (stale handles rejected)
	//  - Persistent state keyed by PlacementKey across unload & reload
	class SceneInstanceManager final
	{
	public:
		using UnloadCallback = std::function<void(SceneInstanceHandle, const std::string& placementKey)>;

		// Validates that `templateScene` is suitable as a repeatable room/sub-scene template
		// (rejects global singletons like Primary Camera, AudioListener, Environment3D).
		[[nodiscard]] static bool ValidateTemplateScene(const Scene& templateScene, std::string& outError);

		// Instantiates a validated room template Scene directly into `hostScene`.
		// Calling twice with the same `templateScene` and different PlacementKeys ("village/a",
		// "village/b") produces completely isolated entities, script attachments, and handles.
		SceneInstanceHandle InstantiateFromSceneTemplate(
			Scene& hostScene,
			const Scene& templateScene,
			AssetHandle templateAssetHandle,
			const SceneInstanceSpawnOptions& options,
			std::string& outError);

		// Loads a `.tomcat` Scene asset from disk/package, validates it, and instantiates it.
		SceneInstanceHandle InstantiateFromSceneAsset(
			Scene& hostScene,
			AssetHandle sceneAssetHandle,
			const SceneInstanceSpawnOptions& options,
			std::string& outError);

		// Registers a dynamically spawned entity under an existing instance so unload cleans it up.
		bool RegisterDynamicEntity(SceneInstanceHandle handle, UUID entityUUID);

		// Finds a live entity inside a specific instance by its LocalID or Tag name.
		[[nodiscard]] Entity ResolveEntityByLocalId(Scene& hostScene, SceneInstanceHandle handle, uint64_t localId) const;
		[[nodiscard]] Entity ResolveEntityByName(Scene& hostScene, SceneInstanceHandle handle, const std::string& name) const;

		// Checks whether a runtime handle is still live (false after unload / generation bump).
		[[nodiscard]] bool IsAlive(SceneInstanceHandle handle) const;
		[[nodiscard]] const SceneInstanceRecord* FindRecord(SceneInstanceHandle handle) const;
		[[nodiscard]] SceneInstanceHandle FindByPlacementKey(const std::string& placementKey) const;

		// Persistent state keyed by PlacementKey (survives unload + reload).
		void SetInstanceStateValue(const std::string& placementKey, const std::string& key, const std::string& value);
		[[nodiscard]] bool TryGetInstanceStateValue(const std::string& placementKey, const std::string& key, std::string& outValue) const;

		// Unloads only the specified instance: rejects future commands via generation bump,
		// fires unload listeners (to clear map markers/subscriptions), destroys owned entities,
		// and preserves persistent state when `saveState` is true.
		bool UnloadInstance(Scene& hostScene, SceneInstanceHandle handle, bool saveState = true);
		// Called by managed code inside a callback. Invalidate now, destroy at the next safe point.
		bool RequestUnload(SceneInstanceHandle handle, bool saveState);
		void FlushPendingUnloads(Scene& hostScene);

		[[nodiscard]] const SceneInstanceRecord* FindOwner(UUID entity) const;
		void RollbackCreatedRoots(Scene& scene, std::span<const UUID> entities);
		void SetUnloadCallback(UnloadCallback callback) { m_OnUnload = std::move(callback); }
		void ClearAll(Scene* hostScene = nullptr);
		[[nodiscard]] size_t GetActiveInstanceCount() const;

	private:
		struct SlotEntry
		{
			uint32_t Generation = 0;
			bool Occupied = false;
			SceneInstanceRecord Record;
		};

		std::vector<SlotEntry> m_Slots;
		std::vector<UUID> m_PendingDestruction;
		bool RetireInstance(SceneInstanceHandle handle, bool saveState, std::vector<UUID>& owned);
		std::unordered_map<std::string, SceneInstanceStateBlob> m_SavedStates;
		UnloadCallback m_OnUnload;
	};

}
