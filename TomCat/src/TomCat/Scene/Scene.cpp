#include "tcpch.h"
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
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Math/Math.h"
#include "Entity.h"
#include "EntityNameIndex.h"
#include "SceneInstanceManager.h"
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
	using namespace SceneDetail;

	Scene::Scene()
		: m_SceneInstances(CreateScope<SceneInstanceManager>())
	{
		ConnectRender3DSignals(true);
	}

	SceneInstanceManager& Scene::GetSceneInstances()
	{
		if (!m_SceneInstances)
			m_SceneInstances = CreateScope<SceneInstanceManager>();
		return *m_SceneInstances;
	}

	const SceneInstanceManager& Scene::GetSceneInstances() const
	{
		TC_Core_Assert(m_SceneInstances != nullptr);
		return *m_SceneInstances;
	}

	void Scene::SetPhysics2DSettings(const Physics2DSettings& settings)
	{
		if (m_Physics2DSettings == settings)
			return;
		m_Physics2DSettings = settings;
		// Existing Box2D contacts must be re-evaluated after a matrix change.
		// Reuse the normal safe definition boundary instead of mutating a locked world.
		if (m_RuntimeRunning)
		{
			m_HasRuntimePhysicsDefinition = false;
			if (m_Physics3DWorld)
				m_Physics3DWorld->SetDefaultFixedTimestep(GetFixedTimestep());
		}
	}

	Scene::~Scene()
	{
		ConnectRender3DSignals(false);
		OnRuntimeStop();
	}

	template<typename Component>
	static void CopyComponent(entt::registry& dst, entt::registry& src, const std::unordered_map<UUID, entt::entity>& enttMap)
	{
		auto view = src.view<Component>();
		for (auto e : view)
		{
			UUID uuid = src.get<ID>(e).id;
			TC_Core_Assert(enttMap.find(uuid) != enttMap.end());
			entt::entity dstEnttID = enttMap.at(uuid);

			auto& component = src.get<Component>(e);
			dst.emplace_or_replace<Component>(dstEnttID, component);
		}
	}

	static Entity DuplicateEntityRecursive(Scene* scene, Entity source, Entity parent,
		std::unordered_map<UUID, UUID>& duplicateUUIDs)
	{
		if (!scene || !source)
			return {};

		Entity duplicate = scene->CreateEntity(source.GetName());
		std::string copyError;
		if (!ComponentCodecs::CopyAuthoringComponents(source, duplicate, false,
			copyError))
		{
			TC_Core_Error("Could not duplicate entity '{0}': {1}",
				source.GetName(), copyError);
			scene->DestroyEntity(duplicate);
			return {};
		}
		// The source stays in this Scene, so a copied Primary camera must not
		// compete with the authored camera it came from.
		if (duplicate.HasComponent<C_Camera>())
			duplicate.GetComponent<C_Camera>().Primary = false;
		duplicateUUIDs[source.GetUUID()] = duplicate.GetUUID();

		if (parent && !scene->SetParent(duplicate, parent))
		{
			scene->DestroyEntity(duplicate);
			return {};
		}

		for (UUID childUUID : scene->GetChildrenUUIDs(source))
		{
			Entity child = scene->FindEntityByUUID(childUUID);
			if (child && !DuplicateEntityRecursive(scene, child, duplicate, duplicateUUIDs))
			{
				scene->DestroyEntity(duplicate);
				return {};
			}
		}

		return duplicate;
	}

	Ref<Scene> Scene::Copy(Ref<Scene> other)
	{
		if (!other)
		{
			TC_Core_Error("Scene::Copy requires a valid source scene");
			return nullptr;
		}
		if (other->m_EntityMap.size() != other->m_EntityOrder.size())
		{
			TC_Core_Error("Could not copy scene '{0}' because its entity index is inconsistent",
				other->m_SceneName);
			return nullptr;
		}
		std::unordered_set<UUID> sourceUUIDs;
		for (UUID uuid : other->m_EntityOrder)
		{
			Entity sourceEntity = other->FindEntityByUUID(uuid);
			if ((uint64_t)uuid == 0 || !sourceEntity || !sourceEntity.HasComponent<Tag>()
				|| !sourceEntity.HasComponent<EntityMetadata>()
				|| !sourceEntity.HasComponent<Transform>() || !sourceUUIDs.emplace(uuid).second)
			{
				TC_Core_Error("Could not copy scene '{0}' because entity UUID {1} is invalid or duplicated",
					other->m_SceneName, (uint64_t)uuid);
				return nullptr;
			}
		}

		Ref<Scene> newScene = CreateRef<Scene>();

		newScene->m_SceneName = other->m_SceneName;
		newScene->m_ViewportWidth = other->m_ViewportWidth;
		newScene->m_ViewportHeight = other->m_ViewportHeight;
		newScene->m_RuntimeUIViewportOrigin = other->m_RuntimeUIViewportOrigin;
		newScene->m_RuntimeUIDPIScale = other->m_RuntimeUIDPIScale;
		newScene->m_RuntimeUIScreenToFramebufferScale =
			other->m_RuntimeUIScreenToFramebufferScale;
		newScene->m_Physics2DSettings = other->m_Physics2DSettings;
		newScene->m_Physics3DSettings = other->m_Physics3DSettings;

		std::unordered_map<UUID, entt::entity> enttMap;
		enttMap.reserve(other->m_EntityOrder.size());
		newScene->m_EntityMap.reserve(other->m_EntityOrder.size());
		newScene->m_EntityOrder.reserve(other->m_EntityOrder.size());
		// Names only need to be unique among siblings (Godot/Unity semantics).
		// Scene-wide renaming broke imported scenes where the same child name
		// under different parents is idiomatic ("Sprite" under every device),
		// so gameplay code locating its own child by name missed after a load.
		std::unordered_map<uint64_t, EntityNameIndex> namesByParent;
		namesByParent.reserve(16);

		// Create entities in their original creation order so the hierarchy keeps
		// newly created items at the bottom after a scene copy.
		for (UUID uuid : other->m_EntityOrder)
		{
			Entity sourceEntity = other->FindEntityByUUID(uuid);
			if (!sourceEntity)
				continue;
			// Resolve names with the same rules as authoring creation, including
			// raw duplicate/empty Tags, without rescanning all earlier identities.
			const Entity parentEntity = other->GetParent(sourceEntity);
			const uint64_t parentKey = parentEntity ? static_cast<uint64_t>(parentEntity.GetUUID()) : 0ULL;
			EntityNameIndex& siblingNames = namesByParent[parentKey];
			const std::string name = siblingNames.MakeUnique(sourceEntity.GetName());
			siblingNames.Add(name);
			Entity newEntity = newScene->CreateEntityIdentity(uuid, name);
			enttMap[uuid] = (entt::entity)newEntity;
		}

		// ComponentCodecs is the single copy policy consumed by Scene, Duplicate and
		// Prefab. Registered components therefore join every copy path without a
		// new Scene.cpp type list.
		for (const auto& [uuid, destinationHandle] : enttMap)
		{
			Entity sourceEntity = other->FindEntityByUUID(uuid);
			Entity destinationEntity(destinationHandle, newScene.get());
			std::string copyError;
			if (!ComponentCodecs::CopyAuthoringComponents(sourceEntity,
				destinationEntity, false, copyError))
			{
				TC_Core_Error("Could not copy entity {0}: {1}",
					static_cast<uint64_t>(uuid), copyError);
				return nullptr;
			}
		}

		for (UUID childUUID : other->m_EntityOrder)
		{
			auto sourceParentIt = other->m_ParentMap.find(childUUID);
			if (sourceParentIt == other->m_ParentMap.end())
				continue;
			const UUID parentUUID = sourceParentIt->second;
			auto childIt = enttMap.find(childUUID);
			auto parentIt = enttMap.find(parentUUID);
			if (childIt == enttMap.end() || parentIt == enttMap.end())
				continue;

			newScene->m_ParentMap[childUUID] = parentUUID;
			newScene->m_ChildrenMap[parentUUID].push_back(childUUID);
		}
		if (!newScene->SyncTransformHierarchy())
		{
			TC_Core_Error("Could not copy scene '{0}' because its transform hierarchy is invalid",
				other->m_SceneName);
			return nullptr;
		}

		return newScene;
	}

	Entity Scene::CreateEntity(const std::string& name)
	{
		UUID uuid;
		while ((uint64_t)uuid == 0 || m_EntityMap.find(uuid) != m_EntityMap.end())
			uuid = UUID();
		return CreateEntityWithUUID(uuid, name);
	}

	Entity Scene::CreateEntityWithUUID(UUID uuid, const std::string& name)
	{
		if ((uint64_t)uuid == 0)
		{
			TC_Core_Error("Cannot create an entity with reserved UUID 0");
			return {};
		}
		if (m_EntityMap.find(uuid) != m_EntityMap.end())
		{
			TC_Core_Error("Cannot create duplicate entity UUID {0}", (uint64_t)uuid);
			return {};
		}

		return CreateEntityIdentity(uuid, MakeUniqueEntityName(name));
	}

	Entity Scene::CreateEntityIdentity(UUID uuid, const std::string& name)
	{
		Entity entity = { m_Registry.create(), this };
		entity.AddComponent<ID>(uuid);
		entity.AddComponent<EntityMetadata>();
		entity.AddComponent<Transform>();
		auto& tag = entity.AddComponent<Tag>();
		tag._Tag = name;
		m_EntityMap.emplace(uuid, (entt::entity)entity);
		m_EntityOrder.push_back(uuid);
		MarkEntityPhysics3DDirty(entity.m_EntityHandle, false);
		return entity;
	}

	bool Scene::RenameEntity(Entity entity, const std::string& requestedName)
	{
		if (!entity || entity.m_Scene != this || !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<Tag>())
			return false;

		auto& tag = entity.GetComponent<Tag>()._Tag;
		const std::string baseName = requestedName.empty() ? "Entity" : requestedName;
		if (tag == baseName)
			return false;
		tag = MakeUniqueEntityName(baseName);
		return true;
	}

	std::string Scene::MakeUniqueEntityName(const std::string& requestedName) const
	{
		const std::string baseName = requestedName.empty() ? "Entity" : requestedName;
		auto nameExists = [this](const std::string& candidate)
		{
			auto view = m_Registry.view<Tag>();
			for (auto entityID : view)
			{
				if (view.get<Tag>(entityID)._Tag == candidate)
					return true;
			}
			return false;
		};

		if (!nameExists(baseName))
			return baseName;

		// Keep the common unique-name path allocation-free. On a collision,
		// collect names once instead of scanning the entire registry per suffix.
		// Rebuilding here observes even direct native Tag writes and deserialization.
		EntityNameIndex names;
		for (auto entityID : m_Registry.view<Tag>())
			names.Add(m_Registry.get<Tag>(entityID)._Tag);
		return names.MakeUnique(baseName);
	}

	void Scene::DestroyEntity(Entity entity)
	{
		if (!entity || entity.m_Scene != this || !m_Registry.valid(entity.m_EntityHandle))
			return;

		auto entityMapIt = entity.HasComponent<ID>()
			? m_EntityMap.find(entity.GetUUID()) : m_EntityMap.end();
		if (entityMapIt == m_EntityMap.end() || entityMapIt->second != entity.m_EntityHandle)
			entityMapIt = std::find_if(m_EntityMap.begin(), m_EntityMap.end(),
				[handle = entity.m_EntityHandle](const auto& entry) { return entry.second == handle; });
		if (entityMapIt == m_EntityMap.end())
		{
			TC_Core_Error("Cannot destroy an entity that is missing from the scene UUID index");
			return;
		}
		const UUID entityUUID = entityMapIt->first;
		if (std::find(m_EntitiesBeingDestroyed.begin(), m_EntitiesBeingDestroyed.end(), entityUUID)
			!= m_EntitiesBeingDestroyed.end())
			return;
		m_EntitiesBeingDestroyed.push_back(entityUUID);
		std::vector<UUID> children;
		if (auto childrenIt = m_ChildrenMap.find(entityUUID); childrenIt != m_ChildrenMap.end())
			children = childrenIt->second;
		for (UUID childUUID : children)
		{
			Entity child;
			if (auto childIt = m_EntityMap.find(childUUID);
				childIt != m_EntityMap.end() && m_Registry.valid(childIt->second))
				child = Entity(childIt->second, this);
			if (child)
				DestroyEntity(child);
			m_ParentMap.erase(childUUID);
		}

		// Keep the Entity and its serialized attachment records alive while managed
		// OnDisable/OnDestroy execute. ScriptEngine is a no-op for edit-time scenes.
		Scripting::ScriptEngine::Get().NotifyEntityDestroyed(
			*this, static_cast<uint64_t>(entityUUID));
		// Managed OnDisable/OnDestroy runs while the component is still usable and
		// may issue audio commands. Tear down the final voice after those callbacks,
		// but before the ECS identity disappears.
		if (entity.HasComponent<AudioSource>())
			AudioSceneRuntime::DestroySource(entity);

		UUID oldParentUUID{ 0 };
		auto parentIt = m_ParentMap.find(entityUUID);
		if (parentIt != m_ParentMap.end())
		{
			oldParentUUID = parentIt->second;
			auto childrenIt = m_ChildrenMap.find(oldParentUUID);
			if (childrenIt != m_ChildrenMap.end())
			{
				auto& siblings = childrenIt->second;
				siblings.erase(std::remove(siblings.begin(), siblings.end(), entityUUID), siblings.end());
				if (siblings.empty())
					m_ChildrenMap.erase(childrenIt);
			}
			m_ParentMap.erase(parentIt);
		}
		m_ChildrenMap.erase(entityUUID);
		m_EntityOrder.erase(std::remove(m_EntityOrder.begin(), m_EntityOrder.end(), entityUUID), m_EntityOrder.end());

		if (entity.HasComponent<BoxCollider2D>())
			entity.GetComponent<BoxCollider2D>().RuntimeFixture = nullptr;
		if (entity.HasComponent<CircleCollider2D>())
			entity.GetComponent<CircleCollider2D>().RuntimeFixture = nullptr;
		if (entity.HasComponent<DistanceJoint2D>())
			entity.GetComponent<DistanceJoint2D>().RuntimeJoint = nullptr;
		if (entity.HasComponent<RevoluteJoint2D>())
			entity.GetComponent<RevoluteJoint2D>().RuntimeJoint = nullptr;
		if (entity.HasComponent<WeldJoint2D>())
			entity.GetComponent<WeldJoint2D>().RuntimeJoint = nullptr;
		if (entity.HasComponent<Rigidbody2D>())
			entity.GetComponent<Rigidbody2D>().RuntimeBody = nullptr;

		bool affectsRuntimePhysics = m_RuntimeBodies.find(entityUUID) != m_RuntimeBodies.end()
			|| entity.HasComponent<Rigidbody2D>() || entity.HasComponent<BoxCollider2D>()
			|| entity.HasComponent<CircleCollider2D>() || entity.HasComponent<DistanceJoint2D>()
			|| entity.HasComponent<RevoluteJoint2D>() || entity.HasComponent<WeldJoint2D>();
		for (entt::entity jointEntity : m_Registry.view<DistanceJoint2D>())
		{
			auto& joint = m_Registry.get<DistanceJoint2D>(jointEntity);
			if (joint.ConnectedEntity == entityUUID)
			{
				// Match Unity's Connected Body=None behavior and keep the authoring
				// scene serializable after deleting a joint endpoint.
				joint.ConnectedEntity = UUID(0);
				joint.RuntimeJoint = nullptr;
				affectsRuntimePhysics = true;
			}
		}
		for (entt::entity jointEntity : m_Registry.view<RevoluteJoint2D>())
		{
			auto& joint = m_Registry.get<RevoluteJoint2D>(jointEntity);
			if (joint.ConnectedEntity == entityUUID)
			{
				joint.ConnectedEntity = UUID(0);
				joint.RuntimeJoint = nullptr;
				affectsRuntimePhysics = true;
			}
		}
		for (entt::entity jointEntity : m_Registry.view<WeldJoint2D>())
		{
			auto& joint = m_Registry.get<WeldJoint2D>(jointEntity);
			if (joint.ConnectedEntity == entityUUID)
			{
				joint.ConnectedEntity = UUID(0);
				joint.RuntimeJoint = nullptr;
				affectsRuntimePhysics = true;
			}
		}
		for (entt::entity jointEntity : m_Registry.view<FixedJoint3D>())
		{
			auto& joint = m_Registry.get<FixedJoint3D>(jointEntity);
			if (joint.ConnectedEntity == entityUUID) { joint.ConnectedEntity = UUID(0); joint.RuntimeJoint = 0; MarkEntityPhysics3DDirty(jointEntity, false); }
		}
		for (entt::entity jointEntity : m_Registry.view<HingeJoint3D>())
		{
			auto& joint = m_Registry.get<HingeJoint3D>(jointEntity);
			if (joint.ConnectedEntity == entityUUID) { joint.ConnectedEntity = UUID(0); joint.RuntimeJoint = 0; MarkEntityPhysics3DDirty(jointEntity, false); }
		}
		for (entt::entity jointEntity : m_Registry.view<DistanceJoint3D>())
		{
			auto& joint = m_Registry.get<DistanceJoint3D>(jointEntity);
			if (joint.ConnectedEntity == entityUUID) { joint.ConnectedEntity = UUID(0); joint.RuntimeJoint = 0; MarkEntityPhysics3DDirty(jointEntity, false); }
		}
		for (entt::entity jointEntity : m_Registry.view<BallSocketJoint3D>())
		{
			auto& joint = m_Registry.get<BallSocketJoint3D>(jointEntity);
			if (joint.ConnectedEntity == entityUUID) { joint.ConnectedEntity = UUID(0); joint.RuntimeJoint = 0; MarkEntityPhysics3DDirty(jointEntity, false); }
		}
		if (static_cast<uint64_t>(oldParentUUID) != 0)
		{
			if (Entity oldParent = FindEntityByUUID(oldParentUUID))
				MarkEntityPhysics3DDirty(oldParent.m_EntityHandle, false);
		}
		RecordPhysics3DDestroyed(entityUUID);
		if (!m_SuppressPhysics3DSyncInvalidation)
			m_Physics3DSyncRequired = true;
		RecordRender3DDestroyed(entity.m_EntityHandle);

		// Defer Box2D destruction to the next safe synchronization point. This
		// avoids invalidating joints implicitly (DestroyBody destroys every attached
		// joint) and also keeps all world mutation outside a locked Step callback.
		// Keep the owned body in m_RuntimeBodies until the next synchronization.
		// The ECS identity may disappear now, but the map is the authoritative
		// handle needed to destroy that Box2D object (and its fixtures) safely.
		m_SuspendedRuntimeBodyStates.erase(entityUUID);
		if (affectsRuntimePhysics)
			m_HasRuntimePhysicsDefinition = false;
		// The entity is being removed, so discard every queued/active pair that
		// references it rather than exposing a stale UUID during dispatch.
		if (m_ContactListener)
			m_ContactListener->DiscardEntity(entityUUID);

		m_RuntimeRenderTransformCache.erase(entityUUID);
		m_EntityMap.erase(entityUUID);
		m_Registry.destroy(entity);
		m_EntitiesBeingDestroyed.erase(std::remove(m_EntitiesBeingDestroyed.begin(),
			m_EntitiesBeingDestroyed.end(), entityUUID), m_EntitiesBeingDestroyed.end());
	}

	Entity Scene::DuplicateEntity(Entity entity)
	{
		if (!entity || entity.m_Scene != this || !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<ID>() || !entity.HasComponent<Tag>()
			|| !entity.HasComponent<EntityMetadata>() || !entity.HasComponent<Transform>())
			return {};

		Entity parent = GetParent(entity);
		std::unordered_set<uint64_t> attachmentIDs;
		for (UUID existingUUID : m_EntityOrder)
		{
			Entity existing = FindEntityByUUID(existingUUID);
			if (!existing || !existing.HasComponent<CSharpScripts>())
				continue;
			for (const CSharpScriptEntry& script :
				existing.GetComponent<CSharpScripts>().Scripts)
			{
				const uint64_t attachment = static_cast<uint64_t>(script.AttachmentID);
				if (attachment != 0)
					attachmentIDs.emplace(attachment);
			}
		}
		std::unordered_map<UUID, UUID> duplicateUUIDs;
		Entity duplicate = DuplicateEntityRecursive(this, entity, parent, duplicateUUIDs);
		if (!duplicate)
			return {};
		std::unordered_map<UUID, UUID> attachmentRemap;
		for (const auto& [sourceUUID, duplicateUUID] : duplicateUUIDs)
		{
			(void)sourceUUID;
			Entity duplicatedEntity = FindEntityByUUID(duplicateUUID);
			if (!duplicatedEntity || !duplicatedEntity.HasComponent<CSharpScripts>())
				continue;
			for (const CSharpScriptEntry& script :
				duplicatedEntity.GetComponent<CSharpScripts>().Scripts)
			{
				UUID generated;
				do { generated = UUID(); }
				while (static_cast<uint64_t>(generated) == 0
					|| !attachmentIDs.emplace(static_cast<uint64_t>(generated)).second);
				attachmentRemap.emplace(script.AttachmentID, generated);
			}
		}

		for (const auto& [sourceUUID, duplicateUUID] : duplicateUUIDs)
		{
			(void)sourceUUID;
			Entity duplicatedEntity = FindEntityByUUID(duplicateUUID);
			std::string remapError;
			if (!ComponentCodecs::RemapInstanceReferences(duplicatedEntity,
				duplicateUUIDs,
				ComponentCodecs::MissingEntityReferencePolicy::Preserve,
				attachmentIDs, true, remapError, &attachmentRemap))
			{
				TC_Core_Error("Could not remap duplicated entity references: {0}",
					remapError);
				DestroyEntity(duplicate);
				return {};
			}
		}
		return duplicate;
	}


	Entity Scene::GetPrimaryCameraEntity()
	{
		auto view = m_Registry.view<C_Camera>();
		for (const entt::entity handle : view)
		{
			const auto& camera = view.get<C_Camera>(handle);
			Entity entity(handle, this);
			if (camera.Enabled && camera.Primary && IsActiveInHierarchy(entity))
				return entity;
		}
		return {};
	}

	Entity Scene::FindEntityByUUID(UUID uuid)
	{
		auto entityIt = m_EntityMap.find(uuid);
		if (entityIt != m_EntityMap.end() && m_Registry.valid(entityIt->second)
			&& m_Registry.all_of<ID>(entityIt->second)
			&& m_Registry.get<ID>(entityIt->second).id == uuid)
			return Entity(entityIt->second, this);
		return {};
	}

	std::vector<AssetReference> Scene::FindAssetReferences(AssetHandle handle)
	{
		std::vector<AssetReference> references;
		if (static_cast<uint64_t>(handle) == 0)
			return references;

		auto view = m_Registry.view<ID, SpriteRenderer>();
		for (const entt::entity entity : view)
		{
			const auto& sprite = view.get<SpriteRenderer>(entity);
			if (sprite.SpriteHandle != handle)
				continue;
			const uint64_t entityID = static_cast<uint64_t>(view.get<ID>(entity).id);
			AssetReference reference;
			reference.ReferencedAsset = handle;
			reference.PropertyPath = "Entity " + std::to_string(entityID) +
				".SpriteRenderer.SpriteHandle";
			references.push_back(std::move(reference));
		}

		for (const auto raw : m_Registry.view<ID, MeshComponent>()) {
			const auto& mesh = m_Registry.get<MeshComponent>(raw);
            for(size_t i=0;i<mesh.MaterialSlots.size();++i) if(mesh.MaterialSlots[i]==handle) {
                AssetReference ref;ref.ReferencedAsset=handle;
                ref.PropertyPath="Entity "+std::to_string(uint64_t(m_Registry.get<ID>(raw).id))+".MeshRenderer.MaterialSlots["+std::to_string(i)+"]";
                references.push_back(std::move(ref));
            }
			for (const auto& [value, name] : { std::pair{mesh.MeshHandle, "Mesh"}, std::pair{mesh.AlbedoHandle, "Albedo"} }) {
				if (value != handle) continue;
				AssetReference reference;
				reference.ReferencedAsset = handle;
				reference.PropertyPath = "Entity " + std::to_string(static_cast<uint64_t>(m_Registry.get<ID>(raw).id)) + ".MeshRenderer." + name;
				references.push_back(std::move(reference));
			}
		}

        auto record=[&](entt::entity raw,AssetHandle asset,const std::string& property) {
            if(asset!=handle) return;
            AssetReference ref;ref.ReferencedAsset=handle;
            ref.PropertyPath="Entity "+std::to_string(uint64_t(m_Registry.get<ID>(raw).id))+"."+property;
            references.push_back(std::move(ref));
        };
        for(auto raw:m_Registry.view<ID,SkinnedMeshComponent>()) {
            const auto& mesh=m_Registry.get<SkinnedMeshComponent>(raw);
            record(raw,mesh.MeshHandle,"SkinnedMesh.Mesh");record(raw,mesh.Skeleton,"SkinnedMesh.Skeleton");
            for(size_t slot=0;slot<mesh.MaterialSlots.size();++slot)
                record(raw,mesh.MaterialSlots[slot],"SkinnedMesh.MaterialSlots["+std::to_string(slot)+"]");
        }
        for(auto raw:m_Registry.view<ID,Animator3DComponent>()) record(raw,m_Registry.get<Animator3DComponent>(raw).Clip,"Animator3D.Clip");
        for(auto raw:m_Registry.view<ID,AnimatorComponent>()) {
            const auto& anim = m_Registry.get<AnimatorComponent>(raw);
            record(raw, anim.ControllerHandle, "Animator.Controller");
            record(raw, anim.DefaultMotion.Asset, "Animator.DefaultMotion");
            for (size_t i = 0; i < anim.ClipOverrides.size(); ++i)
                record(raw, anim.ClipOverrides[i].Motion.Asset, "Animator.ClipOverrides[" + std::to_string(i) + "]");
            for (size_t ci = 0; ci < anim.EmbeddedClips.size(); ++ci)
                for (size_t fi = 0; fi < anim.EmbeddedClips[ci].Frames.size(); ++fi)
                    record(raw, anim.EmbeddedClips[ci].Frames[fi].SpriteHandle,
                        "Animator.EmbeddedClips[" + std::to_string(ci) + "].Frames[" + std::to_string(fi) + "]");
        }
        for(auto raw:m_Registry.view<ID,ParticleSystem3D>()) {
            const auto& emitter=m_Registry.get<ParticleSystem3D>(raw);
            record(raw,emitter.Texture,"ParticleSystem3D.Texture");record(raw,emitter.MeshAsset,"ParticleSystem3D.Mesh");
        }
        for(auto raw:m_Registry.view<ID,ParticleSystemComponent>()) {
            const auto& cfg = m_Registry.get<ParticleSystemComponent>(raw).Config;
            if (cfg.Dimension == ParticleDimension::XY && cfg.RenderMode == ParticleRenderMode::Sprite)
                record(raw, cfg.SpriteAsset, "ParticleSystem.SpriteAsset");
            else if (cfg.Dimension == ParticleDimension::XYZ) {
                record(raw, cfg.TextureAsset, "ParticleSystem.TextureAsset");
                if (cfg.RenderMode == ParticleRenderMode::Mesh)
                    record(raw, cfg.MeshAsset, "ParticleSystem.MeshAsset");
            }
        }
        for(auto raw:m_Registry.view<ID,Terrain>()) {
            const auto& t=m_Registry.get<Terrain>(raw);
            record(raw,t.Data,"Terrain.Data");
            record(raw,t.Albedo,"Terrain.Albedo");
        }
        for(auto raw:m_Registry.view<ID,MeshCollider3D>()) {
            const auto& mc = m_Registry.get<MeshCollider3D>(raw);
            record(raw,mc.MeshHandle,"MeshCollider3D.MeshHandle");
            record(raw,mc.CollisionAsset,"MeshCollider3D.CollisionAsset");
        }
        for(auto raw:m_Registry.view<ID,RagdollComponent>()) {
            record(raw,m_Registry.get<RagdollComponent>(raw).PhysicsAsset,"Ragdoll.PhysicsAsset");
        }
		for (auto raw : m_Registry.view<ID, Environment3D>()) {
            if (m_Registry.get<Environment3D>(raw).Panorama != handle) continue;
            AssetReference reference; reference.ReferencedAsset = handle;
            reference.PropertyPath = "Entity " + std::to_string(static_cast<uint64_t>(m_Registry.get<ID>(raw).id)) + ".Environment3D.Panorama";
            references.push_back(std::move(reference));
        }
        auto scriptsView = m_Registry.view<ID, CSharpScripts>();
		auto animatorView = m_Registry.view<ID, SpriteAnimator>();
		for (const entt::entity entity : animatorView)
		{
			const uint64_t entityID = static_cast<uint64_t>(
				animatorView.get<ID>(entity).id);
			const auto& clips = animatorView.get<SpriteAnimator>(entity).Clips;
			for (size_t clipIndex = 0; clipIndex < clips.size(); ++clipIndex)
			{
				for (size_t frameIndex = 0;
					frameIndex < clips[clipIndex].Frames.size(); ++frameIndex)
				{
					if (clips[clipIndex].Frames[frameIndex].SpriteHandle != handle)
						continue;
					AssetReference reference;
					reference.ReferencedAsset = handle;
					reference.PropertyPath = "Entity " + std::to_string(entityID)
						+ ".SpriteAnimator.Clips[" + std::to_string(clipIndex)
						+ "].Frames[" + std::to_string(frameIndex)
						+ "].SpriteHandle";
					references.push_back(std::move(reference));
				}
			}
		}
		auto audioView = m_Registry.view<ID, AudioSource>();
		for (const entt::entity entity : audioView)
		{
			const auto& source = audioView.get<AudioSource>(entity);
			if (source.Clip != handle)
				continue;
			AssetReference reference;
			reference.ReferencedAsset = handle;
			reference.PropertyPath = "Entity "
				+ std::to_string(static_cast<uint64_t>(audioView.get<ID>(entity).id))
				+ ".AudioSource.Clip";
			references.push_back(std::move(reference));
		}

		for (const entt::entity entity : scriptsView)
		{
			const uint64_t entityID = static_cast<uint64_t>(scriptsView.get<ID>(entity).id);
			const auto& scripts = scriptsView.get<CSharpScripts>(entity).Scripts;
			for (size_t scriptIndex = 0; scriptIndex < scripts.size(); ++scriptIndex)
			{
				const CSharpScriptEntry& script = scripts[scriptIndex];
				if (script.ScriptAsset == handle)
				{
					AssetReference reference;
					reference.ReferencedAsset = handle;
					reference.PropertyPath = "Entity " + std::to_string(entityID)
						+ ".CSharpScripts.Scripts[" + std::to_string(scriptIndex)
						+ "].ScriptHandle";
					references.push_back(std::move(reference));
				}
				for (const ScriptField& field : script.Fields)
				{
					if (field.Type != ScriptFieldType::AssetRef
						|| !std::holds_alternative<uint64_t>(field.Value)
						|| std::get<uint64_t>(field.Value) != static_cast<uint64_t>(handle))
						continue;
					AssetReference reference;
					reference.ReferencedAsset = handle;
					reference.PropertyPath = "Entity " + std::to_string(entityID)
						+ ".CSharpScripts.Scripts[" + std::to_string(scriptIndex)
						+ "].Fields." + field.Name;
					references.push_back(std::move(reference));
				}
			}
		}
		return references;
	}

	template<>
	void Scene::OnComponentAdded<ID>(Entity entity, ID& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<Transform>(Entity entity, Transform& component)
	{
		if (m_RuntimeRunning && entity
			&& (entity.HasComponent<Rigidbody2D>() || entity.HasComponent<BoxCollider2D>()
				|| entity.HasComponent<CircleCollider2D>() || entity.HasComponent<DistanceJoint2D>()))
			m_HasRuntimePhysicsDefinition = false;
	}

	template<>
	void Scene::OnComponentAdded<C_Camera>(Entity entity, C_Camera& component)
	{
		if (m_ViewportWidth > 0 && m_ViewportHeight > 0)
			component._Camera.SetViewportSize(m_ViewportWidth, m_ViewportHeight);
	}

	template<>
	void Scene::OnComponentAdded<SpriteRenderer>(Entity entity, SpriteRenderer& component)
	{
		if (m_RuntimeRunning && entity && entity.HasComponent<SpriteAnimator>())
		{
			SpriteAnimator& animator = entity.GetComponent<SpriteAnimator>();
			HydrateSpriteAnimatorController(animator);
			if (IsActiveInHierarchy(entity))
				SpriteAnimatorRuntime::Initialize(animator, component);
		}
	}

	template<>
	void Scene::OnComponentAdded<SpriteAnimator>(Entity entity, SpriteAnimator& component)
	{
		SpriteAnimatorRuntime::Reset(component);
		if (m_RuntimeRunning && entity && entity.HasComponent<SpriteRenderer>())
		{
			HydrateSpriteAnimatorController(component);
			if (IsActiveInHierarchy(entity))
				SpriteAnimatorRuntime::Initialize(component,
					entity.GetComponent<SpriteRenderer>());
		}
	}

	template<>
	void Scene::OnComponentAdded<AnimatorComponent>(Entity entity, AnimatorComponent& component)
	{
		component.Runtime = {};
		(void)entity;
	}

	template<>
	void Scene::OnComponentAdded<ParticleSystemComponent>(Entity entity, ParticleSystemComponent& component)
	{
		component.Runtime = {};
		ParticleCore::Reset(component.Runtime.Simulation, component.Config);
		if (m_RuntimeRunning && entity && component.Config.PlayOnStart && IsActiveInHierarchy(entity))
			ParticleCore::Initialize(component.Runtime.Simulation, component.Config);
	}

	template<>
	void Scene::OnComponentAdded<LineRenderer>(Entity entity, LineRenderer& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<Tag>(Entity entity, Tag& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<EntityMetadata>(Entity entity, EntityMetadata& component)
	{
		if (component.GameplayTag.empty())
			component.GameplayTag = "Untagged";
		if (component.Layer >= Physics2DLayerCount)
			component.Layer = 0;
		if (m_RuntimeRunning)
			m_HasRuntimePhysicsDefinition = false;
	}

	template<>
	void Scene::OnComponentAdded<CSharpScripts>(Entity entity, CSharpScripts& component)
	{
	}

	template<>
	void Scene::OnComponentAdded<Rigidbody2D>(Entity entity, Rigidbody2D& component)
	{
		component.RuntimeBody = nullptr;
		if (m_RuntimeRunning)
			m_HasRuntimePhysicsDefinition = false;
	}

	template<>
	void Scene::OnComponentAdded<BoxCollider2D>(Entity entity, BoxCollider2D& component)
	{
		component.RuntimeFixture = nullptr;
		if (m_RuntimeRunning)
			m_HasRuntimePhysicsDefinition = false;
	}

	template<>
	void Scene::OnComponentAdded<CircleCollider2D>(Entity entity, CircleCollider2D& component)
	{
		component.RuntimeFixture = nullptr;
		if (m_RuntimeRunning)
			m_HasRuntimePhysicsDefinition = false;
	}

	template<>
	void Scene::OnComponentAdded<DistanceJoint2D>(Entity entity, DistanceJoint2D& component)
	{
		component.RuntimeJoint = nullptr;
		if (m_RuntimeRunning)
			m_HasRuntimePhysicsDefinition = false;
	}

	template<>
	void Scene::OnComponentAdded<RevoluteJoint2D>(Entity entity, RevoluteJoint2D& component)
	{
		component.RuntimeJoint = nullptr;
		if (m_RuntimeRunning)
			m_HasRuntimePhysicsDefinition = false;
	}

	template<>
	void Scene::OnComponentAdded<WeldJoint2D>(Entity entity, WeldJoint2D& component)
	{
		component.RuntimeJoint = nullptr;
		if (m_RuntimeRunning)
			m_HasRuntimePhysicsDefinition = false;
	}

}
