#pragma once
#include "TomCat/Core/UUID.h"
#include "Scene.h"
#include "Components.h"
#include "TomCat/Scene/SceneWorld.h"

namespace TomCat {

	class Entity
	{

	public:
		Entity() = default;

		Entity(ekit::Entity handle,Scene* scene);
		Entity(const Entity& other) = default;

		template<typename T, typename... Args>
		T& AddComponent(Args&&... args)
		{
			T& component = m_Scene->m_Registry.emplace<T>(m_EntityHandle, std::forward<Args>(args)...);
			m_Scene->OnComponentAdded<T>(*this, component);
			return component;
		}

		template<typename T, typename... Args>
		T& AddOrReplaceComponent(Args&&... args)
		{
			T& component = m_Scene->m_Registry.emplace_or_replace<T>(m_EntityHandle, std::forward<Args>(args)...);
			m_Scene->OnComponentAdded<T>(*this, component);
			return component;
		}


		template<typename T>
		T& GetComponent()
		{
			if constexpr (std::is_same_v<T, Transform>)
				m_Scene->MarkEntityTransformDirty(m_EntityHandle);
			else if constexpr (std::is_same_v<T, Tag>)
				m_Scene->MarkEntityVisibilityDirty(m_EntityHandle);
			else if constexpr (std::is_same_v<T, EditorVisibility>)
				m_Scene->MarkEntityRender3DDirty(m_EntityHandle, true);
			else if constexpr (std::is_same_v<T, MeshComponent> || std::is_same_v<T, SkinnedMeshComponent>
				|| std::is_same_v<T, DistantProxy> || std::is_same_v<T, FoliageComponent>)
			{
				m_Scene->MarkEntityRender3DDirty(m_EntityHandle, false);
				if constexpr (std::is_same_v<T, MeshComponent> || std::is_same_v<T, SkinnedMeshComponent>)
					m_Scene->MarkEntityPhysics3DDirty(m_EntityHandle, false);
			}
			else if constexpr (std::is_same_v<T, EntityMetadata>
				|| std::is_same_v<T, Rigidbody3D>
				|| std::is_same_v<T, BoxCollider3D>
				|| std::is_same_v<T, SphereCollider3D>
				|| std::is_same_v<T, CapsuleCollider3D>
				|| std::is_same_v<T, MeshCollider3D>
                || std::is_same_v<T, Terrain> || std::is_same_v<T, TerrainCollider>
				|| std::is_same_v<T, CharacterController3D>
				|| std::is_same_v<T, FixedJoint3D>
				|| std::is_same_v<T, HingeJoint3D>
				|| std::is_same_v<T, DistanceJoint3D>
				|| std::is_same_v<T, BallSocketJoint3D>)
				m_Scene->MarkEntityPhysics3DDirty(m_EntityHandle, false);
			return m_Scene->m_Registry.get<T>(m_EntityHandle);
		}

		template<typename T>
		const T& GetComponent() const
		{
			return m_Scene->m_Registry.get<T>(m_EntityHandle);
		}

		template<typename T>
		const T& ReadComponent() const
		{
			return m_Scene->m_Registry.get<T>(m_EntityHandle);
		}

		template<typename T>
		bool HasComponent()
		{
			return m_Scene->m_Registry.all_of<T>(m_EntityHandle);
		}

		template<typename T>
		bool HasComponent() const
		{
			return m_Scene->m_Registry.all_of<T>(m_EntityHandle);
		}

		template<typename T>
		void RemoveComponent()
		{
			if (!m_Scene || !m_Scene->m_Registry.valid(m_EntityHandle)
				|| !m_Scene->m_Registry.all_of<T>(m_EntityHandle))
				return;
			m_Scene->m_Registry.remove<T>(m_EntityHandle);
		}

		operator bool() const { return m_Scene && m_Scene->m_Registry.valid(m_EntityHandle); }

		operator ekit::Entity() const { return m_EntityHandle; }

		int GetPickingID() const { return m_Scene ? m_Scene->m_Registry.GetPickingID(m_EntityHandle) : -1; }
		explicit operator int() const { return GetPickingID(); }
		operator uint32_t() const { return static_cast<uint32_t>(GetPickingID()); }

		UUID GetUUID() const { return GetComponent<ID>().id; }

		const std::string& GetName() const { return GetComponent<Tag>()._Tag; }

		const std::string& GetGameplayTag() const
		{
			return GetComponent<EntityMetadata>().GameplayTag;
		}

		bool SetGameplayTag(const std::string& gameplayTag)
		{
			if (gameplayTag.empty())
				return false;
			GetComponent<EntityMetadata>().GameplayTag = gameplayTag;
			return true;
		}

		uint8_t GetLayer() const { return GetComponent<EntityMetadata>().Layer; }

		Scene* GetScene() const { return m_Scene; }

		bool IsActiveInHierarchy() const
		{
			return m_Scene && m_Scene->IsActiveInHierarchy(*this);
		}

		bool SetLayer(uint8_t layer)
		{
			if (layer >= Physics2DLayerCount)
				return false;
			GetComponent<EntityMetadata>().Layer = layer;
			if (m_Scene)
				m_Scene->MarkEntityPhysics3DDirty(m_EntityHandle, false);
			return true;
		}

		bool operator==(const Entity& other) const
		{
			return m_EntityHandle == other.m_EntityHandle && m_Scene == other.m_Scene;
		}

		bool operator!=(const Entity& other) const
		{
			return !(*this == other);
		}
	private:
		ekit::Entity m_EntityHandle{ ekit::Entity::Null };
		Scene* m_Scene = nullptr;

		friend class Scene;

	};

	// The default hook is header-defined so a newly registered component can use
	// Entity::AddComponent without adding a Scene.cpp specialization. Built-in
	// components with subsystem side effects keep their explicit specializations.
	template<typename T>
	void Scene::OnComponentAdded(Entity, T&)
	{
	}

	template<> void Scene::OnComponentAdded<ID>(Entity, ID&);
	template<> void Scene::OnComponentAdded<Transform>(Entity, Transform&);
	template<> void Scene::OnComponentAdded<C_Camera>(Entity, C_Camera&);
	template<> void Scene::OnComponentAdded<SpriteRenderer>(Entity, SpriteRenderer&);
	template<> void Scene::OnComponentAdded<SpriteAnimator>(Entity, SpriteAnimator&);
	template<> void Scene::OnComponentAdded<AnimatorComponent>(Entity, AnimatorComponent&);
	template<> void Scene::OnComponentAdded<ParticleSystemComponent>(Entity, ParticleSystemComponent&);
	template<> void Scene::OnComponentAdded<LineRenderer>(Entity, LineRenderer&);
	template<> void Scene::OnComponentAdded<Tag>(Entity, Tag&);
	template<> void Scene::OnComponentAdded<EntityMetadata>(Entity, EntityMetadata&);
	template<> void Scene::OnComponentAdded<CSharpScripts>(Entity, CSharpScripts&);
	template<> void Scene::OnComponentAdded<Rigidbody2D>(Entity, Rigidbody2D&);
	template<> void Scene::OnComponentAdded<BoxCollider2D>(Entity, BoxCollider2D&);
	template<> void Scene::OnComponentAdded<CircleCollider2D>(Entity, CircleCollider2D&);
	template<> void Scene::OnComponentAdded<DistanceJoint2D>(Entity, DistanceJoint2D&);
	template<> void Scene::OnComponentAdded<RevoluteJoint2D>(Entity, RevoluteJoint2D&);
	template<> void Scene::OnComponentAdded<WeldJoint2D>(Entity, WeldJoint2D&);

}
