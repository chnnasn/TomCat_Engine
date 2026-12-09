#include "tcpch.h"
#include "TomCat/Physics3D/Physics3DWorldInternal.h"

namespace TomCat {

	namespace {

		void JoltTraceImpl(const char* fmt, ...)
		{
			va_list list;
			va_start(list, fmt);
			char buffer[1024];
			std::vsnprintf(buffer, sizeof(buffer), fmt, list);
			va_end(list);
			TC_Core_Trace("[Jolt] {0}", buffer);
		}

		std::once_flag s_JoltInitOnce;

	} // namespace

	Physics3DWorld::Impl::Impl(const Physics3DSettings& settings) : Settings(settings)
	{
		Physics3DWorld::EnsureGlobalInitialized();
		Capacity = ResolvePhysics3DCapacity(settings);
		if (Capacity.Clamped)
		{
			TC_Core_Error("Physics3D capacity exceeds the backend limits ({0});"
				" the world runs with MaxBodies={1}, MaxBodyPairs={2},"
				" MaxContactConstraints={3}, WorkerThreads={4}",
				DescribePhysics3DCapacityClamp(settings, Capacity),
				Capacity.MaxBodies, Capacity.MaxBodyPairs,
				Capacity.MaxContactConstraints, Capacity.WorkerThreads);
		}
#ifdef TC_PLATFORM_WEB
		TempAllocator = std::make_unique<JPH::TempAllocatorImplWithMallocFallback>(8 * 1024 * 1024);
		JobSystem = std::make_unique<JPH::JobSystemSingleThreaded>(JPH::cMaxPhysicsJobs);
		Capacity.WorkerThreads = 1;
		constexpr JPH::uint cNumBodyMutexes = 0;
#else
		TempAllocator = std::make_unique<JPH::TempAllocatorImplWithMallocFallback>(32 * 1024 * 1024);
		const int hw = static_cast<int>(std::thread::hardware_concurrency());
		const int threads = Capacity.WorkerThreads > 0
			? std::clamp(static_cast<int>(Capacity.WorkerThreads), 1, 16)
			: std::clamp(hw > 1 ? hw - 1 : 1, 1, 8);
		JobSystem = std::make_unique<JPH::JobSystemThreadPool>(
			JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, threads);
		Capacity.WorkerThreads = static_cast<uint32_t>(threads);
		constexpr JPH::uint cNumBodyMutexes = 0;
#endif
		PhysicsSystem = std::make_unique<JPH::PhysicsSystem>();
		PhysicsSystem->Init(Capacity.MaxBodies, cNumBodyMutexes, Capacity.MaxBodyPairs,
			Capacity.MaxContactConstraints,
			BroadPhaseLayerInterface, ObjectVsBroadPhaseFilter, ObjectLayerPairFilter);
		// Jolt clamps a request it cannot honour instead of reporting it, so
		// the effective capacity is verified rather than assumed.
		if (PhysicsSystem->GetMaxBodies() != Capacity.MaxBodies)
		{
			TC_Core_Error("Physics3D world initialised with {0} bodies instead of the"
				" requested {1}", PhysicsSystem->GetMaxBodies(), Capacity.MaxBodies);
			Capacity.MaxBodies = PhysicsSystem->GetMaxBodies();
		}
		PhysicsSystem->SetGravity(ToJolt(Settings.Gravity));

		ContactListener = std::make_unique<ContactListenerImpl>(*this);
		PhysicsSystem->SetContactListener(ContactListener.get());
	}

	Physics3DWorld::Impl::~Impl()
	{
		if (PhysicsSystem)
			PhysicsSystem->SetContactListener(nullptr);
		ClearAllJoints();
		Characters.clear();
		if (PhysicsSystem)
		{
			auto& bi = PhysicsSystem->GetBodyInterface();
			for (const auto& [uuid, rec] : Bodies)
			{
				if (!rec.BodyID.IsInvalid())
				{
					bi.RemoveBody(rec.BodyID);
					bi.DestroyBody(rec.BodyID);
				}
				if (!rec.SensorBodyID.IsInvalid())
				{
					bi.RemoveBody(rec.SensorBodyID);
					bi.DestroyBody(rec.SensorBodyID);
				}
			}
		}
		Bodies.clear();
		NonStaticBodyUUIDs.clear();
		FollowingStaticBodies.clear();
		FollowingStaticSet.clear();
		BodyMetaMap.Clear();
		StepBodyMeta.Clear();
		BaseMeshShapeCache.clear();
		ScaledMeshShapeCache.clear();
	}

	void Physics3DWorld::EnsureGlobalInitialized()
	{
		std::call_once(s_JoltInitOnce, []() {
			JPH::RegisterDefaultAllocator();
			JPH::Trace = JoltTraceImpl;
			if (!JPH::Factory::sInstance)
				JPH::Factory::sInstance = new JPH::Factory();
			JPH::RegisterTypes();
		});
	}

	Physics3DWorld::Physics3DWorld(const Physics3DSettings& settings)
		: m_Impl(CreateScope<Impl>(settings))
	{
	}

	Physics3DWorld::~Physics3DWorld() = default;

	void Physics3DWorld::SetSettings(const Physics3DSettings& settings)
	{
		m_Impl->Settings = settings;
		if (m_Impl->PhysicsSystem)
			m_Impl->PhysicsSystem->SetGravity(ToJolt(settings.Gravity));
	}

	const Physics3DSettings& Physics3DWorld::GetSettings() const
	{
		return m_Impl->Settings;
	}

	void Physics3DWorld::SetDefaultFixedTimestep(float dt)
	{
		if (std::isfinite(dt) && dt > 1.0e-5f)
			m_Impl->DefaultFixedTimestep = dt;
	}

	const Physics3DStats& Physics3DWorld::GetStats() const
	{
		return m_Impl->Stats;
	}

	const Physics3DCapacity& Physics3DWorld::GetCapacity() const
	{
		return m_Impl->Capacity;
	}

	void Physics3DWorld::ResetStats()
	{
		m_Impl->Stats = {};
	}

	void Physics3DWorld::Shutdown(Scene& scene)
	{
		m_Impl->Pending = {};
		m_Impl->ActiveSubShapeContacts.clear();
		m_Impl->ActiveEntityPairs.clear();
		{
			std::lock_guard<std::mutex> lock(m_Impl->RawEventMutex);
			m_Impl->RawEvents.clear();
		}
		m_Impl->ClearAllJoints();
		m_Impl->Characters.clear();
		if (m_Impl->PhysicsSystem)
		{
			auto& bi = m_Impl->PhysicsSystem->GetBodyInterface();
			for (const auto& [uuid, rec] : m_Impl->Bodies)
			{
				if (!rec.BodyID.IsInvalid())
				{
					bi.RemoveBody(rec.BodyID);
					bi.DestroyBody(rec.BodyID);
				}
				if (!rec.SensorBodyID.IsInvalid())
				{
					bi.RemoveBody(rec.SensorBodyID);
					bi.DestroyBody(rec.SensorBodyID);
				}
			}
		}
		m_Impl->Bodies.clear();
		m_Impl->NonStaticBodyUUIDs.clear();
		m_Impl->PoseWrites.clear();
		m_Impl->MeshSources.clear();
		m_Impl->MeshSourceIndex.clear();
		m_Impl->ControllerEnabledStates.clear();
		m_Impl->ControllerSourceIndex.clear();
		m_Impl->FollowingStaticBodies.clear();
		m_Impl->FollowingStaticSet.clear();
		m_Impl->ChildToOwnerBody.clear();
		m_Impl->OwnerToChildren.clear();
		m_Impl->MeshAssetToEntities.clear();
		m_Impl->EntityToMeshAsset.clear();
		m_Impl->BodyUUIDToJointEntities.clear();
		m_Impl->JointEntityToBodyUUIDs.clear();
		m_Impl->BodyMetaMap.Clear();
		m_Impl->StepBodyMeta.Clear();
		m_Impl->StepDisabledPairs.clear();
		m_Impl->DisabledPairsDirty = true;
		m_Impl->HasCompletedInitialSync = false;

		auto& registry = scene.m_Registry;
		for (entt::entity e : registry.view<Rigidbody3D>())
			registry.get<Rigidbody3D>(e).RuntimeBodyID = 0xFFFFFFFFu;
		for (entt::entity e : registry.view<CharacterController3D>())
			Impl::ClearCharacterState(registry.get<CharacterController3D>(e));
		for (entt::entity e : registry.view<FixedJoint3D>()) registry.get<FixedJoint3D>(e).RuntimeJoint = 0;
		for (entt::entity e : registry.view<HingeJoint3D>()) registry.get<HingeJoint3D>(e).RuntimeJoint = 0;
		for (entt::entity e : registry.view<DistanceJoint3D>()) registry.get<DistanceJoint3D>(e).RuntimeJoint = 0;
		for (entt::entity e : registry.view<BallSocketJoint3D>()) registry.get<BallSocketJoint3D>(e).RuntimeJoint = 0;
	}

}
