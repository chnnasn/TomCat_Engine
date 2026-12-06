#include "tcpch.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Scripting/ScriptEngine.h"

#include <algorithm>

namespace TomCat {

	void Scene::SetPhysics3DSettings(const Physics3DSettings& settings)
	{
		m_Physics3DSettings = settings;
		if (m_Physics3DWorld)
			m_Physics3DWorld->SetSettings(settings);
		InvalidatePhysics3DSync();
	}

	Scene::CollisionListenerHandle Scene::AddCollisionEnter3DListener(CollisionEnter3DCallback callback)
	{
		if (!callback) return 0;
		const CollisionListenerHandle handle = m_NextCollisionListenerHandle++;
		m_CollisionEnter3DListeners.emplace(handle, std::move(callback));
		return handle;
	}

	Scene::CollisionListenerHandle Scene::AddCollisionStay3DListener(CollisionStay3DCallback callback)
	{
		if (!callback) return 0;
		const CollisionListenerHandle handle = m_NextCollisionListenerHandle++;
		m_CollisionStay3DListeners.emplace(handle, std::move(callback));
		return handle;
	}

	Scene::CollisionListenerHandle Scene::AddCollisionExit3DListener(CollisionExit3DCallback callback)
	{
		if (!callback) return 0;
		const CollisionListenerHandle handle = m_NextCollisionListenerHandle++;
		m_CollisionExit3DListeners.emplace(handle, std::move(callback));
		return handle;
	}

	Scene::CollisionListenerHandle Scene::AddTriggerEnter3DListener(TriggerEnter3DCallback callback)
	{
		if (!callback) return 0;
		const CollisionListenerHandle handle = m_NextCollisionListenerHandle++;
		m_TriggerEnter3DListeners.emplace(handle, std::move(callback));
		return handle;
	}

	Scene::CollisionListenerHandle Scene::AddTriggerStay3DListener(TriggerStay3DCallback callback)
	{
		if (!callback) return 0;
		const CollisionListenerHandle handle = m_NextCollisionListenerHandle++;
		m_TriggerStay3DListeners.emplace(handle, std::move(callback));
		return handle;
	}

	Scene::CollisionListenerHandle Scene::AddTriggerExit3DListener(TriggerExit3DCallback callback)
	{
		if (!callback) return 0;
		const CollisionListenerHandle handle = m_NextCollisionListenerHandle++;
		m_TriggerExit3DListeners.emplace(handle, std::move(callback));
		return handle;
	}

	bool Scene::RemoveCollision3DListener(CollisionListenerHandle handle)
	{
		return m_CollisionEnter3DListeners.erase(handle) > 0
			|| m_CollisionStay3DListeners.erase(handle) > 0
			|| m_CollisionExit3DListeners.erase(handle) > 0
			|| m_TriggerEnter3DListeners.erase(handle) > 0
			|| m_TriggerStay3DListeners.erase(handle) > 0
			|| m_TriggerExit3DListeners.erase(handle) > 0;
	}

	void Scene::InvalidatePhysics3DSync()
	{
		if (!m_SuppressPhysics3DSyncInvalidation)
			m_Physics3DSyncRequired = true;
	}

	void Scene::OnPhysics3DComponentChanged(entt::registry&, entt::entity)
	{
		InvalidatePhysics3DSync();
	}

	void Scene::ConnectPhysics3DSignals(bool connect)
	{
		if (connect == m_Physics3DSignalsConnected)
			return;
		auto bindType = [&]<typename T>() {
			if (connect)
			{
				m_Registry.on_construct<T>().template connect<&Scene::OnPhysics3DComponentChanged>(this);
				m_Registry.on_destroy<T>().template connect<&Scene::OnPhysics3DComponentChanged>(this);
				m_Registry.on_update<T>().template connect<&Scene::OnPhysics3DComponentChanged>(this);
			}
			else
			{
				m_Registry.on_construct<T>().template disconnect<&Scene::OnPhysics3DComponentChanged>(this);
				m_Registry.on_destroy<T>().template disconnect<&Scene::OnPhysics3DComponentChanged>(this);
				m_Registry.on_update<T>().template disconnect<&Scene::OnPhysics3DComponentChanged>(this);
			}
		};
		bindType.template operator()<Transform>();
		bindType.template operator()<EntityMetadata>();
		bindType.template operator()<MeshComponent>();
		bindType.template operator()<Rigidbody3D>();
		bindType.template operator()<BoxCollider3D>();
		bindType.template operator()<SphereCollider3D>();
		bindType.template operator()<CapsuleCollider3D>();
		bindType.template operator()<MeshCollider3D>();
		bindType.template operator()<CharacterController3D>();
		bindType.template operator()<FixedJoint3D>();
		bindType.template operator()<HingeJoint3D>();
		bindType.template operator()<DistanceJoint3D>();
		bindType.template operator()<BallSocketJoint3D>();
		m_Physics3DSignalsConnected = connect;
	}

	void Scene::EnsurePhysics3DSynced()
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld)
			return;
		const uint64_t importRev = AssetManager::Get().GetImportRevision();
		if (!m_Physics3DSyncRequired && importRev == m_LastPhysics3DImportRevision
			&& !m_Physics3DWorld->HasUnsignaledSourceChanges(*this))
			return;
		m_Physics3DWorld->SyncScene(*this);
		m_LastPhysics3DImportRevision = importRev;
		m_Physics3DSyncRequired = false;
	}

	void Scene::StartRuntimePhysics3D()
	{
		StopRuntimePhysics3D();
		m_Physics3DWorld = CreateScope<Physics3DWorld>(m_Physics3DSettings);
		m_Physics3DWorld->SetDefaultFixedTimestep(GetFixedTimestep());
		ConnectPhysics3DSignals(true);
		m_Physics3DSyncRequired = true;
		m_LastPhysics3DImportRevision = ~uint64_t(0);
		m_Physics3DWorld->SyncScene(*this);
		m_LastPhysics3DImportRevision = AssetManager::Get().GetImportRevision();
		m_Physics3DSyncRequired = false;
	}

	void Scene::StopRuntimePhysics3D()
	{
		ConnectPhysics3DSignals(false);
		m_SuppressPhysics3DSyncInvalidation = false;
		m_Physics3DSyncRequired = true;
		m_LastPhysics3DImportRevision = ~uint64_t(0);
		if (m_Physics3DWorld)
		{
			m_Physics3DWorld->Shutdown(*this);
			m_Physics3DWorld.reset();
		}
	}

	void Scene::SyncRuntimePhysics3D()
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld)
			return;
		m_Physics3DWorld->SyncScene(*this);
		m_LastPhysics3DImportRevision = AssetManager::Get().GetImportRevision();
		m_Physics3DSyncRequired = false;
	}

	void Scene::StepRuntimePhysics3D(float dt)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld)
			return;
		TC_PROFILE_SCOPE("Physics Jolt 3D Step");
		m_Physics3DWorld->SetDefaultFixedTimestep(dt);
		m_Physics3DWorld->SyncScene(*this);
		m_LastPhysics3DImportRevision = AssetManager::Get().GetImportRevision();
		m_SuppressPhysics3DSyncInvalidation = true;
		m_Physics3DWorld->Step(*this, dt);
		m_SuppressPhysics3DSyncInvalidation = false;
		m_Physics3DSyncRequired = false;
	}

	bool Scene::DispatchPendingCollisionEvents3D()
	{
		if (!m_Physics3DWorld)
			return false;

		const uint64_t runtimeGeneration = m_RuntimeSessionGeneration;
		const auto pending = m_Physics3DWorld->DrainEvents();
		if (pending.Empty())
			return false;

		const bool mayHaveInvokedUserCode = m_ScriptSceneSessionID != 0
			|| !m_CollisionEnter3DListeners.empty() || !m_CollisionStay3DListeners.empty()
			|| !m_CollisionExit3DListeners.empty() || !m_TriggerEnter3DListeners.empty()
			|| !m_TriggerStay3DListeners.empty() || !m_TriggerExit3DListeners.empty();

		if (m_ScriptSceneSessionID != 0)
		{
			std::vector<Scripting::NativePhysicsEventV1> managedEvents;
			managedEvents.reserve(pending.CollisionEnter.size() + pending.CollisionStay.size()
				+ pending.CollisionExit.size() + pending.TriggerEnter.size()
				+ pending.TriggerStay.size() + pending.TriggerExit.size());
			auto pushEvent = [&](Scripting::NativePhysicsEventKind kind, UUID a, UUID b) {
				Scripting::NativePhysicsEventV1 ev{};
				ev.Kind = static_cast<uint32_t>(kind);
				ev.EntityA = { m_ScriptSceneSessionID, static_cast<uint64_t>(a), m_RuntimeSessionGeneration };
				ev.EntityB = { m_ScriptSceneSessionID, static_cast<uint64_t>(b), m_RuntimeSessionGeneration };
				managedEvents.push_back(ev);
			};
			for (const auto& c : pending.CollisionEnter) pushEvent(Scripting::NativePhysicsEventKind::CollisionEnter3D, c.EntityA, c.EntityB);
			for (const auto& c : pending.CollisionStay)  pushEvent(Scripting::NativePhysicsEventKind::CollisionStay3D, c.EntityA, c.EntityB);
			for (const auto& c : pending.CollisionExit)  pushEvent(Scripting::NativePhysicsEventKind::CollisionExit3D, c.EntityA, c.EntityB);
			for (const auto& t : pending.TriggerEnter)   pushEvent(Scripting::NativePhysicsEventKind::TriggerEnter3D, t.EntityA, t.EntityB);
			for (const auto& t : pending.TriggerStay)    pushEvent(Scripting::NativePhysicsEventKind::TriggerStay3D, t.EntityA, t.EntityB);
			for (const auto& t : pending.TriggerExit)    pushEvent(Scripting::NativePhysicsEventKind::TriggerExit3D, t.EntityA, t.EntityB);
			if (!managedEvents.empty())
				Scripting::ScriptEngine::Get().DispatchPhysicsEvents(m_ScriptSceneSessionID, managedEvents);
		}

		auto dispatch = [&]<typename EventT, typename MapT>(const std::vector<EventT>& list, const MapT& listeners) {
			if (list.empty() || listeners.empty()) return;
			std::vector<std::pair<CollisionListenerHandle, typename MapT::mapped_type>> snap(listeners.begin(), listeners.end());
			std::sort(snap.begin(), snap.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
			for (const auto& ev : list)
			{
				if (!m_RuntimeRunning || runtimeGeneration != m_RuntimeSessionGeneration)
					break;
				const Entity a = FindEntityByUUID(ev.EntityA);
				const Entity b = FindEntityByUUID(ev.EntityB);
				if (!a || !b) continue;
				for (const auto& [handle, cb] : snap)
				{
					if (!m_RuntimeRunning || runtimeGeneration != m_RuntimeSessionGeneration)
						break;
					if (listeners.contains(handle))
						cb(ev);
				}
			}
		};

		dispatch(pending.CollisionEnter, m_CollisionEnter3DListeners);
		dispatch(pending.CollisionStay, m_CollisionStay3DListeners);
		dispatch(pending.CollisionExit, m_CollisionExit3DListeners);
		dispatch(pending.TriggerEnter, m_TriggerEnter3DListeners);
		dispatch(pending.TriggerStay, m_TriggerStay3DListeners);
		dispatch(pending.TriggerExit, m_TriggerExit3DListeners);
		return mayHaveInvokedUserCode;
	}

	std::optional<RaycastHit3D> Scene::Raycast3D(const glm::vec3& origin, const glm::vec3& direction,
		float maxDistance, uint16_t layerMask, bool includeTriggers)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return std::nullopt;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->Raycast(origin, direction, maxDistance, layerMask, includeTriggers);
	}

	std::vector<RaycastHit3D> Scene::RaycastAll3D(const glm::vec3& origin, const glm::vec3& direction,
		float maxDistance, uint16_t layerMask, bool includeTriggers)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return {};
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->RaycastAll(origin, direction, maxDistance, layerMask, includeTriggers);
	}

	std::optional<RaycastHit3D> Scene::SphereCast3D(const glm::vec3& origin, float radius,
		const glm::vec3& direction, float maxDistance, uint16_t layerMask, bool includeTriggers)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return std::nullopt;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->SphereCast(origin, radius, direction, maxDistance, layerMask, includeTriggers);
	}

	std::optional<RaycastHit3D> Scene::BoxCast3D(const glm::vec3& origin, const glm::vec3& halfExtents,
		const glm::vec3& eulerRadians, const glm::vec3& direction, float maxDistance,
		uint16_t layerMask, bool includeTriggers)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return std::nullopt;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->BoxCast(origin, halfExtents, eulerRadians, direction, maxDistance, layerMask, includeTriggers);
	}

	std::optional<RaycastHit3D> Scene::CapsuleCast3D(const glm::vec3& origin, float radius, float height,
		int32_t directionAxis, const glm::vec3& eulerRadians, const glm::vec3& direction,
		float maxDistance, uint16_t layerMask, bool includeTriggers)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return std::nullopt;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->CapsuleCast(origin, radius, height, directionAxis, eulerRadians, direction, maxDistance, layerMask, includeTriggers);
	}

	std::vector<PhysicsQueryHit3D> Scene::OverlapSphere3D(const glm::vec3& center, float radius,
		uint16_t layerMask, bool includeTriggers)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return {};
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->OverlapSphere(center, radius, layerMask, includeTriggers);
	}

	std::vector<PhysicsQueryHit3D> Scene::OverlapBox3D(const glm::vec3& center, const glm::vec3& halfExtents,
		const glm::vec3& eulerRadians, uint16_t layerMask, bool includeTriggers)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return {};
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->OverlapBox(center, halfExtents, eulerRadians, layerMask, includeTriggers);
	}

	std::vector<PhysicsQueryHit3D> Scene::OverlapCapsule3D(const glm::vec3& center, float radius, float height,
		int32_t directionAxis, const glm::vec3& eulerRadians, uint16_t layerMask, bool includeTriggers)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return {};
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->OverlapCapsule(center, radius, height, directionAxis, eulerRadians, layerMask, includeTriggers);
	}

	bool Scene::CheckSphere3D(const glm::vec3& center, float radius, uint16_t layerMask, bool includeTriggers)
	{
		return !OverlapSphere3D(center, radius, layerMask, includeTriggers).empty();
	}

	bool Scene::CheckBox3D(const glm::vec3& center, const glm::vec3& halfExtents,
		const glm::vec3& eulerRadians, uint16_t layerMask, bool includeTriggers)
	{
		return !OverlapBox3D(center, halfExtents, eulerRadians, layerMask, includeTriggers).empty();
	}

	bool Scene::CheckCapsule3D(const glm::vec3& center, float radius, float height,
		int32_t directionAxis, const glm::vec3& eulerRadians, uint16_t layerMask, bool includeTriggers)
	{
		return !OverlapCapsule3D(center, radius, height, directionAxis, eulerRadians, layerMask, includeTriggers).empty();
	}

	std::optional<glm::vec3> Scene::GetLinearVelocity3D(UUID entityID)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return std::nullopt;
		EnsurePhysics3DSynced();
		glm::vec3 v;
		return m_Physics3DWorld->GetLinearVelocity(entityID, v) ? std::optional<glm::vec3>(v) : std::nullopt;
	}

	bool Scene::SetLinearVelocity3D(UUID entityID, const glm::vec3& velocity)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->SetLinearVelocity(entityID, velocity);
	}

	std::optional<glm::vec3> Scene::GetAngularVelocity3D(UUID entityID)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return std::nullopt;
		EnsurePhysics3DSynced();
		glm::vec3 v;
		return m_Physics3DWorld->GetAngularVelocity(entityID, v) ? std::optional<glm::vec3>(v) : std::nullopt;
	}

	bool Scene::SetAngularVelocity3D(UUID entityID, const glm::vec3& velocity)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->SetAngularVelocity(entityID, velocity);
	}

	bool Scene::AddForce3D(UUID entityID, const glm::vec3& force, ForceMode3D mode)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->AddForce(entityID, force, mode);
	}

	bool Scene::AddForceAtPosition3D(UUID entityID, const glm::vec3& force, const glm::vec3& worldPosition, ForceMode3D mode)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->AddForceAtPosition(entityID, force, worldPosition, mode);
	}

	bool Scene::AddTorque3D(UUID entityID, const glm::vec3& torque, ForceMode3D mode)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->AddTorque(entityID, torque, mode);
	}

	bool Scene::MovePosition3D(UUID entityID, const glm::vec3& position)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		const Entity e = FindEntityByUUID(entityID);
		const bool suppress = !e || GetChildrenUUIDs(e).empty();
		const bool prevSuppress = m_SuppressPhysics3DSyncInvalidation;
		if (suppress) m_SuppressPhysics3DSyncInvalidation = true;
		const bool ok = m_Physics3DWorld->MovePosition(*this, entityID, position, GetFixedTimestep());
		m_SuppressPhysics3DSyncInvalidation = prevSuppress;
		return ok;
	}

	bool Scene::MoveRotation3D(UUID entityID, const glm::vec3& eulerRadians)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		const Entity e = FindEntityByUUID(entityID);
		const bool suppress = !e || GetChildrenUUIDs(e).empty();
		const bool prevSuppress = m_SuppressPhysics3DSyncInvalidation;
		if (suppress) m_SuppressPhysics3DSyncInvalidation = true;
		const bool ok = m_Physics3DWorld->MoveRotation(*this, entityID, eulerRadians, GetFixedTimestep());
		m_SuppressPhysics3DSyncInvalidation = prevSuppress;
		return ok;
	}

	bool Scene::WakeUp3D(UUID entityID)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->WakeUp(entityID);
	}

	bool Scene::Sleep3D(UUID entityID)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->Sleep(entityID);
	}

	bool Scene::IsSleeping3D(UUID entityID)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->IsSleeping(entityID);
	}

	bool Scene::MoveCharacter3D(UUID entityID, const glm::vec3& displacement, float dt)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		const float stepDt = (std::isfinite(dt) && dt > 1.0e-5f) ? dt : GetFixedTimestep();
		const Entity e = FindEntityByUUID(entityID);
		const bool suppress = !e || GetChildrenUUIDs(e).empty();
		const bool prevSuppress = m_SuppressPhysics3DSyncInvalidation;
		if (suppress) m_SuppressPhysics3DSyncInvalidation = true;
		const bool ok = m_Physics3DWorld->MoveCharacter(*this, entityID, displacement, stepDt);
		m_SuppressPhysics3DSyncInvalidation = prevSuppress;
		return ok;
	}

	bool Scene::TeleportCharacter3D(UUID entityID, const glm::vec3& position)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		const Entity e = FindEntityByUUID(entityID);
		const bool suppress = !e || GetChildrenUUIDs(e).empty();
		const bool prevSuppress = m_SuppressPhysics3DSyncInvalidation;
		if (suppress) m_SuppressPhysics3DSyncInvalidation = true;
		const bool ok = m_Physics3DWorld->TeleportCharacter(*this, entityID, position);
		m_SuppressPhysics3DSyncInvalidation = prevSuppress;
		return ok;
	}

}
