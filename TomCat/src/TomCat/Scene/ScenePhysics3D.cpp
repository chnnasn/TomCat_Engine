#include "tcpch.h"
#include "TomCat/Gameplay/PhysicsRecorder.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/PhysicsAsset.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Scripting/ScriptEngine.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>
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
		{
			m_Physics3DSyncRequired = true;
			m_Physics3DFullResyncRequired = true;
		}
	}

	void Scene::MarkAllPhysics3DDirty()
	{
		InvalidatePhysics3DSync();
	}

	void Scene::MarkAllRender3DDirty()
	{
		m_Render3DFullResyncRequired = true;
	}

	void Scene::MarkRender3DMaterialDirty()
	{
		m_Render3DMaterialsDirty = true;
	}

	void Scene::MarkEntityPhysics3DDirty(entt::entity entity, bool propagateChildren)
	{
		if (m_SuppressPhysics3DSyncInvalidation || entity == entt::null)
			return;
		m_Physics3DSyncRequired = true;
		if (m_Physics3DFullResyncRequired)
			return;
		auto markOne = [&](entt::entity e) {
			const uint32_t idx = static_cast<uint32_t>(entt::to_entity(e));
			if (idx >= m_DirtyPhysics3DMarks.size())
				m_DirtyPhysics3DMarks.resize(static_cast<size_t>(idx) + 1, entt::null);
			if (m_DirtyPhysics3DMarks[idx] != e)
			{
				m_DirtyPhysics3DMarks[idx] = e;
				m_DirtyPhysics3DEntities.push_back(e);
			}
		};
		markOne(entity);
		if (!propagateChildren || m_ChildrenMap.empty() || !m_Registry.valid(entity) || !m_Registry.all_of<ID>(entity))
			return;
		std::vector<UUID> stack;
		const auto& direct = GetChildrenUUIDsByUUIDRef(m_Registry.get<ID>(entity).id);
		stack.insert(stack.end(), direct.begin(), direct.end());
		while (!stack.empty())
		{
			const UUID childUUID = stack.back();
			stack.pop_back();
			auto it = m_EntityMap.find(childUUID);
			if (it == m_EntityMap.end() || !m_Registry.valid(it->second))
				continue;
			markOne(it->second);
			const auto& grand = GetChildrenUUIDsByUUIDRef(childUUID);
			stack.insert(stack.end(), grand.begin(), grand.end());
		}
	}

	void Scene::MarkEntityRender3DDirty(entt::entity entity, bool propagateChildren)
	{
		QueueRender3DChange(entity, propagateChildren, true);
	}

	void Scene::QueueRender3DChange(entt::entity entity, bool propagateChildren, bool surfaceChanged)
	{
		if (entity == entt::null || m_Render3DFullResyncRequired)
			return;
		CollapsePendingRender3DIfOversized();
		if (m_Render3DFullResyncRequired)
			return;
		auto markOne = [&](entt::entity e) {
			const uint32_t idx = static_cast<uint32_t>(entt::to_entity(e));
			if (surfaceChanged) m_Render3DSurfaceChanges.insert(e);
			if (idx >= m_DirtyRender3DMarks.size())
				m_DirtyRender3DMarks.resize(static_cast<size_t>(idx) + 1, entt::null);
			if (m_DirtyRender3DMarks[idx] != e)
			{
				m_DirtyRender3DMarks[idx] = e;
				m_DirtyRender3DEntities.push_back(e);
			}
		};
		markOne(entity);
		if (!propagateChildren || m_ChildrenMap.empty() || !m_Registry.valid(entity) || !m_Registry.all_of<ID>(entity))
			return;
		std::vector<UUID> stack;
		const auto& direct = GetChildrenUUIDsByUUIDRef(m_Registry.get<ID>(entity).id);
		stack.insert(stack.end(), direct.begin(), direct.end());
		while (!stack.empty())
		{
			const UUID childUUID = stack.back();
			stack.pop_back();
			auto it = m_EntityMap.find(childUUID);
			if (it == m_EntityMap.end() || !m_Registry.valid(it->second))
				continue;
			markOne(it->second);
			const auto& grand = GetChildrenUUIDsByUUIDRef(childUUID);
			stack.insert(stack.end(), grand.begin(), grand.end());
		}
	}

	void Scene::MarkEntityTransformDirty(entt::entity entity, bool includePhysics3D, bool includeRender3D)
	{
		if (includeRender3D)
			QueueRender3DChange(entity, true, false);
		if (includePhysics3D)
			MarkEntityPhysics3DDirty(entity, true);
	}

	void Scene::MarkEntityVisibilityDirty(entt::entity entity)
	{
		QueueRender3DChange(entity, true, false);
		MarkEntityPhysics3DDirty(entity, true);
	}

	void Scene::ConsumePhysics3DDirty(bool& outFullResync, std::vector<entt::entity>& outDirty, std::vector<UUID>& outDestroyed)
	{
		outFullResync = m_Physics3DFullResyncRequired;
		outDirty.clear();
		outDestroyed.clear();
		for (entt::entity e : m_DirtyPhysics3DEntities)
		{
			const uint32_t idx = static_cast<uint32_t>(entt::to_entity(e));
			if (idx < m_DirtyPhysics3DMarks.size())
				m_DirtyPhysics3DMarks[idx] = entt::null;
		}
		outDirty.swap(m_DirtyPhysics3DEntities);
		outDestroyed.swap(m_DestroyedPhysics3DUUIDs);
		m_Physics3DFullResyncRequired = false;
	}

	void Scene::ConsumeRender3DDirty(bool& outFullResync, bool& outMaterialsDirty, std::vector<entt::entity>& outDirty, std::vector<entt::entity>& outDestroyed,
		std::unordered_set<entt::entity>* outSurfaceChanges)
	{
		if (outSurfaceChanges) outSurfaceChanges->swap(m_Render3DSurfaceChanges);
		m_Render3DSurfaceChanges.clear();
		outFullResync = m_Render3DFullResyncRequired;
		outMaterialsDirty = m_Render3DMaterialsDirty;
		outDirty.clear();
		outDestroyed.clear();
		for (entt::entity e : m_DirtyRender3DEntities)
		{
			const uint32_t idx = static_cast<uint32_t>(entt::to_entity(e));
			if (idx < m_DirtyRender3DMarks.size())
				m_DirtyRender3DMarks[idx] = entt::null;
		}
		outDirty.swap(m_DirtyRender3DEntities);
		outDestroyed.swap(m_DestroyedRender3DEntities);
		m_Render3DFullResyncRequired = false;
		m_Render3DMaterialsDirty = false;
	}

	void Scene::OnPhysics3DComponentChanged(entt::registry&, entt::entity entity)
	{
		MarkEntityPhysics3DDirty(entity, true);
	}

	void Scene::OnRender3DComponentChanged(entt::registry&, entt::entity entity)
	{
		MarkEntityRender3DDirty(entity, false);
	}

	void Scene::OnRender3DComponentDestroyed(entt::registry&, entt::entity entity)
	{
		RecordRender3DDestroyed(entity);
		MarkEntityRender3DDirty(entity, false);
	}

	// Pending 3D change lists are drained only by their consumers: the render
	// cache (Refresh) and the Jolt world (SyncScene). A Scene that is never
	// rendered, or has no running 3D physics world, must not accumulate them.
	// A pending full resync already covers every entity, so nothing is recorded
	// then; a render queue that still grows past the cap collapses into one.
	namespace
	{
		constexpr size_t kMaxPendingRender3DChanges = 65536;
	}

	void Scene::CollapsePendingRender3DIfOversized()
	{
		if (m_DirtyRender3DEntities.size() + m_DestroyedRender3DEntities.size()
			+ m_Render3DSurfaceChanges.size() <= kMaxPendingRender3DChanges)
			return;
		for (entt::entity e : m_DirtyRender3DEntities)
		{
			const uint32_t idx = static_cast<uint32_t>(entt::to_entity(e));
			if (idx < m_DirtyRender3DMarks.size())
				m_DirtyRender3DMarks[idx] = entt::null;
		}
		m_DirtyRender3DEntities.clear();
		m_DestroyedRender3DEntities.clear();
		m_Render3DSurfaceChanges.clear();
		m_Render3DFullResyncRequired = true;
	}

	void Scene::RecordRender3DDestroyed(entt::entity entity)
	{
		if (m_Render3DFullResyncRequired)
			return;
		m_DestroyedRender3DEntities.push_back(entity);
		CollapsePendingRender3DIfOversized();
	}

	void Scene::RecordPhysics3DDestroyed(UUID entityUUID)
	{
		// StartRuntimePhysics3D performs a full SyncScene, so destructions that
		// happen without a world (Edit mode) or before a pending full resync
		// have nothing to reconcile.
		if (!m_Physics3DWorld || m_Physics3DFullResyncRequired)
			return;
		m_DestroyedPhysics3DUUIDs.push_back(entityUUID);
	}

	void Scene::OnRender3DTransformOrVisibilityChanged(entt::registry&, entt::entity entity)
	{
		QueueRender3DChange(entity, true, false);
	}

	void Scene::ConnectRender3DSignals(bool connect)
	{
		if (connect == m_Render3DSignalsConnected)
			return;
		auto bindMesh = [&]<typename T>() {
			if (connect)
			{
				m_Registry.on_construct<T>().template connect<&Scene::OnRender3DComponentChanged>(this);
				m_Registry.on_destroy<T>().template connect<&Scene::OnRender3DComponentDestroyed>(this);
				m_Registry.on_update<T>().template connect<&Scene::OnRender3DComponentChanged>(this);
			}
			else
			{
				m_Registry.on_construct<T>().template disconnect<&Scene::OnRender3DComponentChanged>(this);
				m_Registry.on_destroy<T>().template disconnect<&Scene::OnRender3DComponentDestroyed>(this);
				m_Registry.on_update<T>().template disconnect<&Scene::OnRender3DComponentChanged>(this);
			}
		};
		auto bindHierarchy = [&]<typename T>() {
			if (connect)
			{
				m_Registry.on_construct<T>().template connect<&Scene::OnRender3DTransformOrVisibilityChanged>(this);
				m_Registry.on_destroy<T>().template connect<&Scene::OnRender3DTransformOrVisibilityChanged>(this);
				m_Registry.on_update<T>().template connect<&Scene::OnRender3DTransformOrVisibilityChanged>(this);
			}
			else
			{
				m_Registry.on_construct<T>().template disconnect<&Scene::OnRender3DTransformOrVisibilityChanged>(this);
				m_Registry.on_destroy<T>().template disconnect<&Scene::OnRender3DTransformOrVisibilityChanged>(this);
				m_Registry.on_update<T>().template disconnect<&Scene::OnRender3DTransformOrVisibilityChanged>(this);
			}
		};
		bindMesh.template operator()<MeshComponent>();
		bindMesh.template operator()<SkinnedMeshComponent>();
		bindHierarchy.template operator()<Transform>();
		bindHierarchy.template operator()<Tag>();
		bindHierarchy.template operator()<EditorVisibility>();
		m_Render3DSignalsConnected = connect;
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
		bindType.template operator()<Tag>();
		bindType.template operator()<EntityMetadata>();
		bindType.template operator()<MeshComponent>();
		bindType.template operator()<Rigidbody3D>();
		bindType.template operator()<BoxCollider3D>();
		bindType.template operator()<SphereCollider3D>();
		bindType.template operator()<CapsuleCollider3D>();
		bindType.template operator()<MeshCollider3D>();
        bindType.template operator()<Terrain>();
        bindType.template operator()<TerrainCollider>();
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
		if (!HasPendingPhysics3DDirty() && importRev == m_LastPhysics3DImportRevision
			&& !m_Physics3DWorld->HasUnsignaledSourceChanges(*this))
			return;
		m_Physics3DWorld->SyncScene(*this);
		m_LastPhysics3DImportRevision = importRev;
		m_Physics3DSyncRequired = false;
	}

	void Scene::StartRuntimePhysics3D()
	{
		StopRuntimePhysics3D();
		m_Physics3DAccumulator = 0.0;
		m_Physics3DWorld = CreateScope<Physics3DWorld>(m_Physics3DSettings);
		m_Physics3DWorld->SetDefaultFixedTimestep(GetFixedTimestep3D());
		ConnectPhysics3DSignals(true);
		m_Physics3DSyncRequired = true;
		m_Physics3DFullResyncRequired = true;
		m_LastPhysics3DImportRevision = ~uint64_t(0);
		m_Physics3DWorld->SyncScene(*this, true);
		m_LastPhysics3DImportRevision = AssetManager::Get().GetImportRevision();
		m_Physics3DSyncRequired = false;
		m_RuntimeVehicles.clear();
		m_RuntimeRagdolls.clear();
		m_RagdollPrevPoses.clear();
		m_RagdollBoneIndices.clear();
		m_RagdollAssetBindingRev.clear();
		m_RuntimeCloths.clear();
		m_RuntimeSoftBodies.clear();
	}

	void Scene::StopRuntimePhysics3D()
	{
		m_RuntimeVehicles.clear();
		m_RuntimeRagdolls.clear();
		m_RagdollPrevPoses.clear();
		m_RagdollBoneIndices.clear();
		m_RagdollAssetBindingRev.clear();
		m_RuntimeCloths.clear();
		m_RuntimeSoftBodies.clear();
		ConnectPhysics3DSignals(false);
		m_Physics3DAccumulator = 0.0;
		m_SuppressPhysics3DSyncInvalidation = false;
		m_Physics3DSyncRequired = true;
		m_Physics3DFullResyncRequired = true;
		m_DirtyPhysics3DEntities.clear();
		std::fill(m_DirtyPhysics3DMarks.begin(), m_DirtyPhysics3DMarks.end(), entt::null);
		m_DestroyedPhysics3DUUIDs.clear();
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
		m_Physics3DWorld->SyncScene(*this, true);
		m_LastPhysics3DImportRevision = AssetManager::Get().GetImportRevision();
		m_Physics3DSyncRequired = false;
	}

	void Scene::StepRuntimePhysics3D(float dt)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld)
			return;
		TC_PROFILE_SCOPE("Physics Jolt 3D Step");
		const float step3D = GetFixedTimestep3D();
		m_Physics3DWorld->SetDefaultFixedTimestep(step3D);
		EnsurePhysics3DSynced();
		m_SuppressPhysics3DSyncInvalidation = true;
		if (std::abs(dt - step3D) <= 1.0e-5f)
		{
			m_Physics3DWorld->Step(*this, step3D);
			StepRuntimeAdvancedPhysics3D(step3D);
			PhysicsRecorder::Get().Capture(*this, *m_Physics3DWorld);
		}
		else
		{
			m_Physics3DAccumulator += static_cast<double>(std::max(0.0f, dt));
			const double stepDouble = static_cast<double>(step3D);
			constexpr double tol = 1.0e-6;
			uint32_t substeps = 0;
			while (m_Physics3DAccumulator + tol >= stepDouble && substeps < MaximumRuntimeSubsteps)
			{
				m_Physics3DAccumulator = std::max(0.0, m_Physics3DAccumulator - stepDouble);
				m_Physics3DWorld->Step(*this, step3D);
				StepRuntimeAdvancedPhysics3D(step3D);
				PhysicsRecorder::Get().Capture(*this, *m_Physics3DWorld);
				++substeps;
			}
			if (substeps == MaximumRuntimeSubsteps && m_Physics3DAccumulator + tol >= stepDouble)
				m_Physics3DAccumulator = std::fmod(m_Physics3DAccumulator, stepDouble);
		}
		m_SuppressPhysics3DSyncInvalidation = false;
		m_Physics3DSyncRequired = false;
	}

	void Scene::StepRuntimeAdvancedPhysics3D(float stepDt)
	{
		if (stepDt <= 0.0f) return;
		const glm::vec3 gravity = m_Physics3DSettings.Gravity;
		glm::vec3 cameraPos(0.0f);
		if (Entity cam = GetPrimaryCameraEntity())
			cameraPos = glm::vec3(GetRuntimeRenderTransform(cam.GetUUID())[3]);

		auto sampleGroundHeight = [&](float x, float z, float refY, UUID ignoreEntity) -> float {
			if (m_Physics3DWorld) {
				const auto hits = m_Physics3DWorld->RaycastAll({ x, refY + 2.0f, z }, { 0.0f, -1.0f, 0.0f }, 50.0f, 0xFFFF, false);
				for (const auto& hit : hits) {
					if (hit.Entity != ignoreEntity)
						return hit.Point.y;
				}
			}
			return 0.0f;
		};

		// 1. Vehicles
		auto vehView = m_Registry.view<ID, Transform, VehicleComponent>();
		for (auto raw : vehView) {
			auto& vc = vehView.get<VehicleComponent>(raw);
			Entity e(raw, this);
			if (!vc.Enabled || !IsActiveInHierarchy(e)) continue;
			const UUID id = vehView.get<ID>(raw).id;
			const uint64_t key = static_cast<uint64_t>(id);
			auto& tf = vehView.get<Transform>(raw);
			auto [it, inserted] = m_RuntimeVehicles.try_emplace(key, VehicleSimulation3D::CreateFourWheelSedan());
			auto& sim = it->second;
			if (inserted) {
				sim.Position = tf._Translation;
				sim.YawRad = tf._Rotation.y;
				sim.Velocity = glm::vec3(0.0f);
			}
			sim.ChassisMass = std::max(50.0f, vc.ChassisMass);
			sim.MaxEngineForce = std::max(0.0f, vc.MaxEngineForce);
			sim.MaxBrakeForce = std::max(0.0f, vc.MaxBrakeForce);
			sim.MaxSteerAngleRad = glm::radians(std::clamp(vc.MaxSteerAngleDeg, 1.0f, 75.0f));
			for (auto& w : sim.Wheels) {
				w.Radius = std::max(0.05f, vc.WheelRadius);
				w.SuspensionRestLength = std::max(0.05f, vc.SuspensionRestLength);
			}
			VehicleInput in;
			in.Throttle = std::clamp(vc.ThrottleInput, -1.0f, 1.0f);
			in.Brake = std::clamp(vc.BrakeInput, 0.0f, 1.0f);
			in.Steer = std::clamp(vc.SteerInput, -1.0f, 1.0f);
			in.Handbrake = vc.Handbrake;
			sim.StepFixed(stepDt, in, [&](float wx, float wz) { return sampleGroundHeight(wx, wz, sim.Position.y, id); });
			tf._Translation = sim.Position;
			tf._Rotation.y = sim.YawRad;
			vc.CurrentSpeed = glm::length(glm::vec2(sim.Velocity.x, sim.Velocity.z));
			int32_t grounded = 0;
			for (const auto& ws : sim.WheelStates) if (ws.Grounded) ++grounded;
			vc.GroundedWheels = grounded;
			MarkEntityRender3DDirty(raw, true);
		}

		// Collect active scene RigidBody3D colliders for dynamic bidirectional interaction with Ragdoll/Cloth/SoftBody
		std::vector<DynamicRigidCollider> sceneColliders;
		std::vector<PhysicsImpulseFeedback> impulseFeedback;
		{
			auto rbView = m_Registry.view<ID, Transform, Rigidbody3D>();
			for (auto raw : rbView) {
				Entity re(raw, this);
				if (!IsActiveInHierarchy(re)) continue;
				const auto& rb = rbView.get<Rigidbody3D>(raw);
				const UUID rid = rbView.get<ID>(raw).id;
				const glm::mat4 world = GetRuntimeRenderTransform(rid);
				const glm::vec3 worldPos = glm::vec3(world[3]);
				const glm::vec3 scale(
					glm::length(glm::vec3(world[0])),
					glm::length(glm::vec3(world[1])),
					glm::length(glm::vec3(world[2])));
				glm::mat3 rotM(1.0f);
				if (scale.x > 1e-5f) rotM[0] = glm::vec3(world[0]) / scale.x;
				if (scale.y > 1e-5f) rotM[1] = glm::vec3(world[1]) / scale.y;
				if (scale.z > 1e-5f) rotM[2] = glm::vec3(world[2]) / scale.z;
				const glm::quat worldRot = glm::normalize(glm::quat_cast(rotM));
				glm::vec3 vel(0.0f);
				if (m_Physics3DWorld) m_Physics3DWorld->GetLinearVelocity(rid, vel);
				const bool isDyn = (rb.Type == Rigidbody3D::BodyType::Dynamic);
				const float mass = rb.Mass > 0.0f ? rb.Mass : 10.0f;

				if (auto* sc = m_Registry.try_get<SphereCollider3D>(raw); sc && sc->Enabled && !sc->IsTrigger) {
					DynamicRigidCollider c;
					c.EntityId = rid; c.Shape = 0;
					c.Center = worldPos + worldRot * (sc->Offset * scale);
					c.Radius = std::max(0.02f, sc->Radius * std::max({ scale.x, scale.y, scale.z }));
					c.Rotation = worldRot; c.Velocity = vel; c.Mass = mass; c.IsDynamic = isDyn;
					sceneColliders.push_back(c);
				} else if (auto* bc = m_Registry.try_get<BoxCollider3D>(raw); bc && bc->Enabled && !bc->IsTrigger) {
					DynamicRigidCollider c;
					c.EntityId = rid; c.Shape = 1;
					c.Center = worldPos + worldRot * (bc->Offset * scale);
					c.HalfExtents = glm::max(bc->Size * scale, glm::vec3(0.02f));
					c.Rotation = worldRot; c.Velocity = vel; c.Mass = mass; c.IsDynamic = isDyn;
					sceneColliders.push_back(c);
				} else if (auto* cc = m_Registry.try_get<CapsuleCollider3D>(raw); cc && cc->Enabled && !cc->IsTrigger) {
					DynamicRigidCollider c;
					c.EntityId = rid; c.Shape = 2;
					c.Center = worldPos + worldRot * (cc->Offset * scale);
					c.Radius = std::max(0.02f, cc->Radius * std::max(scale.x, scale.z));
					c.HalfHeight = std::max(0.02f, cc->Height * 0.5f * scale.y - c.Radius);
					c.Rotation = worldRot; c.Velocity = vel; c.Mass = mass; c.IsDynamic = isDyn;
					sceneColliders.push_back(c);
				}
			}
		}

		// 2. Ragdolls (arbitrary skeleton auto-fit + per-bone skinning drive + smooth animated<->physical blend + dynamic rigidbody collision)
		auto ragView = m_Registry.view<ID, Transform, RagdollComponent>();
		for (auto raw : ragView) {
			auto& rc = ragView.get<RagdollComponent>(raw);
			Entity e(raw, this);
			if (!rc.Enabled || !IsActiveInHierarchy(e)) continue;
			const UUID id = ragView.get<ID>(raw).id;
			const uint64_t key = static_cast<uint64_t>(id);
			auto& tf = ragView.get<Transform>(raw);
			auto* skinned = m_Registry.try_get<SkinnedMeshComponent>(raw);
			if (skinned && static_cast<uint64_t>(skinned->MeshHandle) != 0) m_RenderCache.ResolveGeometry(*skinned);
			const bool hasSkeleton = skinned && skinned->Model && !skinned->Model->GetSkeleton().Bones.empty();

			auto [it, inserted] = m_RuntimeRagdolls.try_emplace(key);
			auto& ctrl = it->second;
			const uint64_t physAssetId = static_cast<uint64_t>(rc.PhysicsAsset);
			const uint64_t physAssetRev = physAssetId != 0
				? AssetManager::Get().GetAssetImportRevision(rc.PhysicsAsset) : 0ULL;
			const auto bindingKey = std::make_pair(physAssetId, physAssetRev);
			const bool assetBindingChanged = inserted || m_RagdollAssetBindingRev[key] != bindingKey;
			const size_t fallbackBoneCount = hasSkeleton ? skinned->Model->GetSkeleton().Bones.size() : 5u;
			const bool needReconfigure = assetBindingChanged
				|| (physAssetId == 0 && ctrl.GetConfig().size() != fallbackBoneCount);

			if (needReconfigure) {
				m_RagdollAssetBindingRev[key] = bindingKey;
				bool configuredFromAsset = false;
				if (hasSkeleton && physAssetId != 0) {
					PhysicsAsset physAsset;
					std::string loadErr;
					if (AssetManager::Get().LoadPhysicsAsset(rc.PhysicsAsset, physAsset, loadErr)) {
						std::vector<RagdollBoneConfig> assetConfigs;
						std::vector<int32_t> rigMap;
						PhysicsAssetBindingReport bindReport;
						if (physAsset.BindToSkeleton(skinned->Model->GetSkeleton(), std::max(1.0f, rc.TotalMass),
							assetConfigs, rigMap, bindReport)) {
							ctrl.Configure(assetConfigs, std::max(1.0f, rc.TotalMass));
							m_RagdollBoneIndices[key] = std::move(rigMap);
							configuredFromAsset = true;
						} else {
							TC_Core_Warn("Ragdoll PhysicsAsset {} had no valid bound bones on entity {}.", physAssetId, key);
						}
					} else {
						TC_Core_Warn("Ragdoll failed to load PhysicsAsset {}: {}", physAssetId, loadErr);
					}
				}
				if (!configuredFromAsset) {
					if (hasSkeleton) {
						const auto& rig = skinned->Model->GetSkeleton();
						const auto report = RagdollController::AutoFitFromSkeleton(rig, std::max(1.0f, rc.TotalMass));
						ctrl.Configure(report.Bones, std::max(1.0f, rc.TotalMass));
						auto& map = m_RagdollBoneIndices[key];
						map.resize(rig.Bones.size());
						for (size_t bi = 0; bi < rig.Bones.size(); ++bi) map[bi] = static_cast<int32_t>(bi);
					} else {
						const auto report = RagdollController::AutoFitWizard({
							{ "Hips", 0.30f }, { "Spine", 0.45f }, { "Head", 0.25f },
							{ "LeftUpperLeg", 0.45f }, { "RightUpperLeg", 0.45f }
						}, std::max(1.0f, rc.TotalMass));
						ctrl.Configure(report.Bones, std::max(1.0f, rc.TotalMass));
						m_RagdollBoneIndices[key].clear();
					}
				}
			}

			// Extract current animated bone world poses (for velocity inheritance and smooth get-up blending)
			const glm::mat4 entityWorld = GetRuntimeRenderTransform(id);
			std::vector<RagdollBonePose> animPoses(ctrl.GetConfig().size());
			const auto& rigIndexMap = m_RagdollBoneIndices[key];
			if (hasSkeleton) {
				const auto& rig = skinned->Model->GetSkeleton();
				if (skinned->Bones.size() != rig.Bones.size()) {
					std::vector<BonePose> restPose;
					rig.Sample(-1, 0.0f, restPose);
					if (!skinned->Palette) skinned->Palette = CreateRef<std::vector<glm::mat4>>();
					rig.Matrices(restPose, skinned->Bones, *skinned->Palette);
				}
				for (size_t i = 0; i < animPoses.size(); ++i) {
					const int32_t rigIdx = (i < rigIndexMap.size()) ? rigIndexMap[i] : static_cast<int32_t>(i);
					if (rigIdx < 0 || static_cast<size_t>(rigIdx) >= skinned->Bones.size())
						continue;
					const glm::mat4 bw = entityWorld * skinned->Bones[static_cast<size_t>(rigIdx)];
					animPoses[i].Position = glm::vec3(bw[3]);
					glm::mat3 rm(bw);
					for (int c = 0; c < 3; ++c) {
						const float l = glm::length(rm[c]);
						if (l > 1e-6f) rm[c] /= l;
					}
					animPoses[i].Rotation = glm::normalize(glm::quat_cast(rm));
				}
			} else {
				for (size_t i = 0; i < animPoses.size(); ++i) {
					animPoses[i].Position = tf._Translation + glm::vec3(0.0f, 0.25f * static_cast<float>(i), 0.0f);
					animPoses[i].Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
				}
			}

			auto& prevPoses = m_RagdollPrevPoses[key];
			if (prevPoses.size() != animPoses.size()) prevPoses = animPoses;

			if (rc.StartPhysical && ctrl.GetState() == RagdollState::Animated) {
				ctrl.ActivatePhysical(prevPoses, animPoses, stepDt);
			} else if (!rc.StartPhysical && ctrl.GetState() == RagdollState::Physical) {
				ctrl.BeginRecover(true, std::max(0.05f, rc.RecoverBlendDuration));
			}

			const float groundY = sampleGroundHeight(tf._Translation.x, tf._Translation.z, tf._Translation.y, id);
			ctrl.Step(stepDt, groundY, &animPoses, &sceneColliders, &impulseFeedback);
			rc.RuntimeState = static_cast<int32_t>(ctrl.GetState());
			rc.BlendWeight = ctrl.GetPhysicsBlendWeight();
			rc.ActiveBoneCount = static_cast<int32_t>(ctrl.GetBodies().size());

			if (ctrl.GetState() != RagdollState::Animated && !ctrl.GetBodies().empty()) {
				const float physWeight = rc.BlendWeight;
				if (ctrl.GetState() == RagdollState::Physical)
					tf._Translation = ctrl.GetBodies()[0].Position;
				if (hasSkeleton) {
					const auto& rig = skinned->Model->GetSkeleton();
					const glm::mat4 nextWorld = GetRuntimeRenderTransform(id);
					const glm::mat4 invWorld = glm::inverse(nextWorld);
					if (!skinned->Palette) skinned->Palette = CreateRef<std::vector<glm::mat4>>();
					skinned->Bones.resize(rig.Bones.size(), glm::mat4(1.0f));
					skinned->Palette->resize(rig.Bones.size(), glm::mat4(1.0f));
					for (size_t i = 0; i < ctrl.GetBodies().size() && i < animPoses.size(); ++i) {
						const int32_t rigIdx = (i < rigIndexMap.size()) ? rigIndexMap[i] : static_cast<int32_t>(i);
						if (rigIdx < 0 || static_cast<size_t>(rigIdx) >= rig.Bones.size())
							continue;
						const auto& body = ctrl.GetBodies()[i];
						const glm::vec3 blendedPos = glm::mix(animPoses[i].Position, body.Position, physWeight);
						const glm::quat blendedRot = glm::normalize(glm::slerp(animPoses[i].Rotation, body.Rotation, physWeight));
						const glm::mat4 boneWorld = glm::translate(glm::mat4(1.0f), blendedPos) * glm::toMat4(blendedRot);
						skinned->Bones[static_cast<size_t>(rigIdx)] = invWorld * boneWorld;
						(*skinned->Palette)[static_cast<size_t>(rigIdx)] = skinned->Bones[static_cast<size_t>(rigIdx)] * rig.Bones[static_cast<size_t>(rigIdx)].InverseBind;
					}
				}
				MarkEntityRender3DDirty(raw, true);
			}
			prevPoses = std::move(animPoses);
		}

		// 3. Cloth (real-time vertex mesh deformation + dynamic rigidbody collision & impulse feedback)
		auto clothView = m_Registry.view<ID, Transform, ClothComponent>();
		for (auto raw : clothView) {
			auto& cc = clothView.get<ClothComponent>(raw);
			Entity e(raw, this);
			if (!cc.Enabled || !IsActiveInHierarchy(e)) continue;
			const uint64_t key = static_cast<uint64_t>(clothView.get<ID>(raw).id);
			const auto& tf = clothView.get<Transform>(raw);
			auto [it, inserted] = m_RuntimeCloths.try_emplace(key,
				ClothSimulator::CreateFlagGrid(
					static_cast<uint32_t>(std::clamp(cc.Columns, 2, 64)),
					static_cast<uint32_t>(std::clamp(cc.Rows, 2, 64)),
					std::max(0.02f, cc.Spacing), true));
			auto& sim = it->second;
			sim.SleepDistance = std::max(1.0f, cc.SleepDistance);
			const float camDist = glm::length(tf._Translation - cameraPos);
			sim.Step(stepDt, gravity, cc.Wind, {},
				static_cast<uint32_t>(std::clamp(cc.Substeps, 1, 8)),
				static_cast<uint32_t>(std::clamp(cc.Iterations, 1, 16)),
				camDist);
			cc.ActiveCollisions = sim.CollideWithRigidBodies(sceneColliders, tf._Translation, stepDt, &impulseFeedback);
			cc.IsSleeping = sim.IsSleeping();
			cc.MaxConstraintError = sim.GetMaxConstraintError();

			if (cc.UpdateMesh && !cc.IsSleeping) {
				std::vector<Vertex> verts;
				std::vector<uint32_t> inds;
				sim.BuildRenderMesh(verts, inds);
				if (!verts.empty() && inds.size() >= 3) {
					auto& mc = e.HasComponent<MeshComponent>() ? e.GetComponent<MeshComponent>() : e.AddComponent<MeshComponent>();
					mc.PrimitiveType = 0;
					mc.MeshHandle = AssetHandle(0);
					mc.Model.reset();
					mc.MeshAsset = Mesh::Create(verts, inds);
					MarkEntityRender3DDirty(raw, true);
				}
			}
		}

		// 4. SoftBody (real-time closed-manifold mesh deformation + dynamic rigidbody collision & impulse feedback)
		auto softView = m_Registry.view<ID, Transform, SoftBodyComponent>();
		for (auto raw : softView) {
			auto& sc = softView.get<SoftBodyComponent>(raw);
			Entity e(raw, this);
			if (!sc.Enabled || !IsActiveInHierarchy(e)) continue;
			const UUID id = softView.get<ID>(raw).id;
			const uint64_t key = static_cast<uint64_t>(id);
			auto& tf = softView.get<Transform>(raw);
			auto [it, inserted] = m_RuntimeSoftBodies.try_emplace(key);
			auto& sim = it->second;
			if (inserted) {
				const glm::vec3 c = tf._Translation;
				const glm::vec3 h = glm::max(tf._Scale * 0.5f, glm::vec3(0.05f));
				std::vector<glm::vec3> pts = {
					c + glm::vec3(-h.x, -h.y, -h.z), c + glm::vec3( h.x, -h.y, -h.z),
					c + glm::vec3( h.x,  h.y, -h.z), c + glm::vec3(-h.x,  h.y, -h.z),
					c + glm::vec3(-h.x, -h.y,  h.z), c + glm::vec3( h.x, -h.y,  h.z),
					c + glm::vec3( h.x,  h.y,  h.z), c + glm::vec3(-h.x,  h.y,  h.z)
				};
				std::vector<uint32_t> tris = {
					0,2,1, 0,3,2, 4,5,6, 4,6,7,
					0,1,5, 0,5,4, 2,3,7, 2,7,6,
					1,2,6, 1,6,5, 3,0,4, 3,4,7
				};
				sim.Initialize(pts, tris, std::clamp(sc.VolumeStiffness, 0.0f, 1.0f));
			}
			const float floorY = sampleGroundHeight(tf._Translation.x, tf._Translation.z, tf._Translation.y, id);
			sim.Step(stepDt, gravity, floorY, static_cast<uint32_t>(std::clamp(sc.Iterations, 1, 16)));
			sc.ActiveCollisions = sim.CollideWithRigidBodies(sceneColliders, stepDt, &impulseFeedback);
			sc.VolumeErrorRatio = sim.GetVolumeErrorRatio();
			sc.IsSleeping = sim.IsSleeping();
			if (!sim.GetPositions().empty()) {
				glm::vec3 centroid(0.0f);
				for (const auto& p : sim.GetPositions()) centroid += p;
				centroid /= static_cast<float>(sim.GetPositions().size());
				tf._Translation = centroid;
				if (sc.UpdateMesh) {
					std::vector<Vertex> verts;
					std::vector<uint32_t> inds;
					sim.BuildRenderMesh(verts, inds, centroid);
					if (!verts.empty() && inds.size() >= 3) {
						auto& mc = e.HasComponent<MeshComponent>() ? e.GetComponent<MeshComponent>() : e.AddComponent<MeshComponent>();
						mc.PrimitiveType = 0;
						mc.MeshHandle = AssetHandle(0);
						mc.Model.reset();
						mc.MeshAsset = Mesh::Create(verts, inds);
					}
				}
				MarkEntityRender3DDirty(raw, true);
			}
		}

		// Apply bidirectional impulses from Ragdoll / Cloth / SoftBody back onto dynamic Jolt RigidBody3D actors
		if (m_Physics3DWorld && !impulseFeedback.empty()) {
			for (const auto& fb : impulseFeedback) {
				if (glm::dot(fb.Impulse, fb.Impulse) > 1e-8f)
					m_Physics3DWorld->AddForceAtPosition(fb.EntityId, fb.Impulse, fb.WorldPoint, ForceMode3D::Impulse);
			}
		}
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
			auto pushCollision = [&](Scripting::NativePhysicsEventKind kind, const Collision3D& c) {
				Scripting::NativePhysicsEventV1 ev{};
				ev.Kind = static_cast<uint32_t>(kind);
				ev.EntityA = { m_ScriptSceneSessionID, static_cast<uint64_t>(c.EntityA), m_RuntimeSessionGeneration };
				ev.EntityB = { m_ScriptSceneSessionID, static_cast<uint64_t>(c.EntityB), m_RuntimeSessionGeneration };
				ev.ContactPoint = { c.ContactPoint.x, c.ContactPoint.y, c.ContactPoint.z };
				ev.ContactNormal = { c.ContactNormal.x, c.ContactNormal.y, c.ContactNormal.z };
				ev.RelativeVelocity = { c.RelativeVelocity.x, c.RelativeVelocity.y, c.RelativeVelocity.z };
				ev.Impulse = c.Impulse;
				managedEvents.push_back(ev);
			};
			auto pushTrigger = [&](Scripting::NativePhysicsEventKind kind, UUID a, UUID b) {
				Scripting::NativePhysicsEventV1 ev{};
				ev.Kind = static_cast<uint32_t>(kind);
				ev.EntityA = { m_ScriptSceneSessionID, static_cast<uint64_t>(a), m_RuntimeSessionGeneration };
				ev.EntityB = { m_ScriptSceneSessionID, static_cast<uint64_t>(b), m_RuntimeSessionGeneration };
				managedEvents.push_back(ev);
			};
			for (const auto& c : pending.CollisionEnter) pushCollision(Scripting::NativePhysicsEventKind::CollisionEnter3D, c);
			for (const auto& c : pending.CollisionStay)  pushCollision(Scripting::NativePhysicsEventKind::CollisionStay3D, c);
			for (const auto& c : pending.CollisionExit)  pushCollision(Scripting::NativePhysicsEventKind::CollisionExit3D, c);
			for (const auto& t : pending.TriggerEnter)   pushTrigger(Scripting::NativePhysicsEventKind::TriggerEnter3D, t.EntityA, t.EntityB);
			for (const auto& t : pending.TriggerStay)    pushTrigger(Scripting::NativePhysicsEventKind::TriggerStay3D, t.EntityA, t.EntityB);
			for (const auto& t : pending.TriggerExit)    pushTrigger(Scripting::NativePhysicsEventKind::TriggerExit3D, t.EntityA, t.EntityB);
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
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->CheckSphere(center, radius, layerMask, includeTriggers);
	}

	bool Scene::CheckBox3D(const glm::vec3& center, const glm::vec3& halfExtents,
		const glm::vec3& eulerRadians, uint16_t layerMask, bool includeTriggers)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->CheckBox(center, halfExtents, eulerRadians, layerMask, includeTriggers);
	}

	bool Scene::CheckCapsule3D(const glm::vec3& center, float radius, float height,
		int32_t directionAxis, const glm::vec3& eulerRadians, uint16_t layerMask, bool includeTriggers)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		return m_Physics3DWorld->CheckCapsule(center, radius, height, directionAxis, eulerRadians, layerMask, includeTriggers);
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
		const bool suppress = !e || GetChildrenUUIDsRef(e).empty();
		const bool prevSuppress = m_SuppressPhysics3DSyncInvalidation;
		if (suppress) m_SuppressPhysics3DSyncInvalidation = true;
		const bool ok = m_Physics3DWorld->MovePosition(*this, entityID, position, GetFixedTimestep3D());
		m_SuppressPhysics3DSyncInvalidation = prevSuppress;
		return ok;
	}

	bool Scene::MoveRotation3D(UUID entityID, const glm::vec3& eulerRadians)
	{
		if (!m_RuntimeRunning || !m_Physics3DWorld) return false;
		EnsurePhysics3DSynced();
		const Entity e = FindEntityByUUID(entityID);
		const bool suppress = !e || GetChildrenUUIDsRef(e).empty();
		const bool prevSuppress = m_SuppressPhysics3DSyncInvalidation;
		if (suppress) m_SuppressPhysics3DSyncInvalidation = true;
		const bool ok = m_Physics3DWorld->MoveRotation(*this, entityID, eulerRadians, GetFixedTimestep3D());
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
		const float stepDt = (std::isfinite(dt) && dt > 1.0e-5f) ? dt : GetFixedTimestep3D();
		const Entity e = FindEntityByUUID(entityID);
		const bool suppress = !e || GetChildrenUUIDsRef(e).empty();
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
		const bool suppress = !e || GetChildrenUUIDsRef(e).empty();
		const bool prevSuppress = m_SuppressPhysics3DSyncInvalidation;
		if (suppress) m_SuppressPhysics3DSyncInvalidation = true;
		const bool ok = m_Physics3DWorld->TeleportCharacter(*this, entityID, position);
		m_SuppressPhysics3DSyncInvalidation = prevSuppress;
		return ok;
	}

}
