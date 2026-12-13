#include "tcpch.h"
#include "TomCat/Physics3D/Physics3DWorldInternal.h"

namespace TomCat {

	namespace {

		// Turns the Jolt update error bit field into readable causes so a
		// production log names the exhausted cache instead of a raw mask.
		std::string DescribeUpdateErrors(uint32_t mask)
		{
			std::string report;
			const auto append = [&report](const char* cause)
			{
				if (!report.empty())
					report += ", ";
				report += cause;
			};
			if (mask & static_cast<uint32_t>(JPH::EPhysicsUpdateError::ManifoldCacheFull))
				append("contact manifold cache full");
			if (mask & static_cast<uint32_t>(JPH::EPhysicsUpdateError::BodyPairCacheFull))
				append("body pair cache full");
			if (mask & static_cast<uint32_t>(JPH::EPhysicsUpdateError::ContactConstraintsFull))
				append("contact constraint buffer full");
			if (report.empty())
				report = "unknown Jolt update error";
			return report;
		}

	}

	bool Physics3DWorld::Impl::ApplyPose(Scene& scene, Entity entity, const glm::vec3& position,
		const glm::quat& rotation, uint64_t& poseHash)
	{
		const auto& t = entity.ReadComponent<Transform>();
		const auto euler = glm::eulerAngles(rotation);
		const bool moved = t._Translation != position || t._Rotation != euler;
		if (moved && !scene.SetWorldTransform(entity, position, euler, t._Scale))
			return false;
		poseHash = HashVec3(HashVec3(0, t._Translation), t._Rotation);
		return moved;
	}

	void Physics3DWorld::Impl::DriveKinematicTarget(BodyRecord& body, float dt)
	{
		auto& bi = PhysicsSystem->GetBodyInterface();
		const auto id = body.BodyID;
		auto rotation = bi.GetRotation(id);
		if (body.Kinematic.RotationTarget)
			rotation = ToJoltQuat(*body.Kinematic.RotationTarget);
		else
		{
			const auto angularStep = ToJolt(body.Kinematic.AngularAfterTarget) * dt;
			const float angle = angularStep.Length();
			if (angle > 1.e-6f)
				rotation = (JPH::Quat::sRotation(angularStep / angle, angle) * rotation).Normalized();
		}
		const auto position = body.Kinematic.PositionTarget ? ToJoltR(*body.Kinematic.PositionTarget)
			: bi.GetPosition(id) + ToJolt(body.Kinematic.LinearAfterTarget) * dt;
		// MoveKinematic accounts for a collider's center-of-mass offset when rotating about the entity origin.
		bi.MoveKinematic(id, position, rotation, dt);
		if (!body.SensorBodyID.IsInvalid())
			bi.MoveKinematic(body.SensorBodyID, position, rotation, dt);
	}

	void Physics3DWorld::Impl::SyncSensorVelocity(const BodyRecord& body)
	{
		if (body.SensorBodyID.IsInvalid())
			return;
		auto& bi = PhysicsSystem->GetBodyInterface();
		JPH::Vec3 linear, angular;
		bi.GetLinearAndAngularVelocity(body.BodyID, linear, angular);
		if (angular != JPH::Vec3::sZero())
		{
			const auto offset = bi.GetCenterOfMassPosition(body.SensorBodyID) - bi.GetCenterOfMassPosition(body.BodyID);
			linear += angular.Cross(JPH::Vec3(offset));
		}
		// Also write zero when a previously driven proxy must stop.
		bi.SetLinearAndAngularVelocity(body.SensorBodyID, linear, angular);
	}

	void Physics3DWorld::Impl::RefreshKinematicDrive(BodyRecord& body)
	{
		if (body.HasKinematicTarget())
			DriveKinematicTarget(body, DefaultFixedTimestep);
		else
		{
			// Both velocities can contain sweep motion, even for a rotation-only target with an offset COM.
			PhysicsSystem->GetBodyInterface().SetLinearAndAngularVelocity(body.BodyID,
				ToJolt(body.Kinematic.LinearAfterTarget), ToJolt(body.Kinematic.AngularAfterTarget));
			SyncSensorVelocity(body);
		}
	}

	void Physics3DWorld::Impl::RestoreIndependentDescendants(Scene& scene, Entity parent)
	{
		for (UUID id : scene.GetChildrenUUIDsRef(parent))
		{
			Entity child = scene.FindEntityByUUID(id);
			if (!child)
				continue;
			if (auto it = Bodies.find(uint64_t(id)); it != Bodies.end() && it->second.MotionType != Rigidbody3D::BodyType::Static)
				ApplyPose(scene, child, it->second.CurrPos, it->second.CurrRot, it->second.PoseHash);
			else if (auto it = Characters.find(uint64_t(id)); it != Characters.end())
				ApplyPose(scene, child, it->second.CurrPos, it->second.CurrRot, it->second.PoseHash);
			RestoreIndependentDescendants(scene, child);
		}
	}

	void Physics3DWorld::Impl::ApplyImmediatePose(Scene& scene, UUID id, const glm::vec3& position, const glm::quat& rotation, uint64_t& poseHash)
	{
		Entity entity = scene.FindEntityByUUID(id);
		if (entity && entity.HasComponent<Transform>())
		{
			ApplyPose(scene, entity, position, rotation, poseHash);
			RestoreIndependentDescendants(scene, entity);
		}
	}

	void Physics3DWorld::Impl::QueuePose(Scene& scene, uint64_t uuid, const glm::vec3& position,
		const glm::quat& rotation, uint64_t& poseHash)
	{
		Entity entity = scene.FindEntityByUUID(UUID(uuid));
		if (!entity || !entity.HasComponent<Transform>())
			return;
		size_t depth = 0;
		for (Entity parent = scene.GetParent(entity); parent; parent = scene.GetParent(parent))
			++depth;
		PoseWrites.push_back({entity, position, rotation, &poseHash, depth});
	}

	void Physics3DWorld::Impl::RemoveEntityContactsOnDestroy(uint64_t entityUUID)
	{
		std::erase_if(ActiveSubShapeContacts, [entityUUID](const auto& kv) {
			return kv.second.Pair.A == entityUUID || kv.second.Pair.B == entityUUID;
		});
		for (auto it = ActiveEntityPairs.begin(); it != ActiveEntityPairs.end();)
		{
			if (it->first.A == entityUUID || it->first.B == entityUUID)
			{
				if (it->first.IsTrigger)
					Pending.TriggerExit.push_back({ UUID(it->first.A), UUID(it->first.B) });
				else
				{
					Collision3D exitEvent = it->second;
					exitEvent.EntityA = UUID(it->first.A);
					exitEvent.EntityB = UUID(it->first.B);
					Pending.CollisionExit.push_back(exitEvent);
				}
				it = ActiveEntityPairs.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	void Physics3DWorld::Impl::UpdateCharacterState(Scene& scene, uint64_t uuid, CharacterRecord& rec, float dt)
	{
		Entity entity = scene.FindEntityByUUID(UUID(uuid));
		if (!entity || !entity.HasComponent<CharacterController3D>() || !rec.Character)
			return;

		auto& cc = scene.m_Registry.get<CharacterController3D>(entt::entity(entity));
		auto& ch = *rec.Character;
		const glm::vec3 startPos = ToGlm(ch.GetPosition());

		const JPH::Vec3 gravity = ToJolt(Settings.Gravity);
		JPH::Vec3 vel = ch.GetLinearVelocity();
		const bool wasExplicitMove = rec.HasPendingDisplacement && dt > 1.0e-6f;
		if (wasExplicitMove)
		{
			vel = ToJolt(rec.PendingDisplacement / dt);
			rec.PendingDisplacement = glm::vec3(0.0f);
			rec.HasPendingDisplacement = false;
		}
		else
		{
			if (ch.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround && vel.GetY() <= 0.0f)
				vel = JPH::Vec3(vel.GetX(), 0.0f, vel.GetZ());
			vel += gravity * dt;
		}
		ch.SetLinearVelocity(vel);

		JPH::CharacterVirtual::ExtendedUpdateSettings ext;
		ext.mStickToFloorStepDown = JPH::Vec3(0.0f, -rec.StickToFloorDistance, 0.0f);
		ext.mWalkStairsStepUp = JPH::Vec3(0.0f, rec.StepOffset, 0.0f);
		ext.mWalkStairsMinStepForward = 0.02f;
		ext.mWalkStairsStepForwardTest = 0.15f;

		const uint32_t innerRaw = rec.InnerBodyID.IsInvalid() ? 0xFFFFFFFFu : rec.InnerBodyID.GetIndexAndSequenceNumber();
		CharacterBodyFilter bodyFilter(BodyMetaMap, Settings.LayerCollisionMasks, uuid, rec.Layer, rec.Mask, rec.EntityLayer, innerRaw);
		JPH::DefaultBroadPhaseLayerFilter bpFilter(ObjectVsBroadPhaseFilter, ObjectLayers::MOVING);
		JPH::DefaultObjectLayerFilter objFilter(ObjectLayerPairFilter, ObjectLayers::MOVING);
		CharacterShapeFilter shapeFilter(BodyMetaMap, Settings.LayerCollisionMasks, rec.Layer, rec.Mask, rec.EntityLayer);

		ch.ExtendedUpdate(dt, gravity, ext, bpFilter, objFilter, bodyFilter, shapeFilter, *TempAllocator);

		const glm::vec3 endPos = ToGlm(ch.GetPosition()) - rec.Offset;
		const glm::quat endRot = ToGlmQuat(ch.GetRotation());
		rec.CurrPos = endPos;
		rec.CurrRot = endRot;

		const auto gs = ch.GetGroundState();
		cc.IsGrounded = (gs == JPH::CharacterBase::EGroundState::OnGround);
		cc.GroundNormal = cc.IsGrounded ? ToGlm(ch.GetGroundNormal()) : glm::vec3(0.0f, 1.0f, 0.0f);
		cc.GroundEntity = UUID(0);
		if (cc.IsGrounded)
		{
			const JPH::BodyID gBody = ch.GetGroundBodyID();
			if (!gBody.IsInvalid())
			{
				if (const BodyMeta* gMeta = BodyMetaMap.Find(gBody.GetIndexAndSequenceNumber()))
					cc.GroundEntity = UUID(gMeta->EntityUUID);
			}
		}
		cc.Velocity = dt > 1.0e-6f ? (ToGlm(ch.GetPosition()) - startPos) / dt : ToGlm(ch.GetLinearVelocity());
		if (wasExplicitMove)
		{
			// One-shot MoveCharacter displacement has already been consumed; clear transient velocity
			// so subsequent fixed steps do not re-integrate horizontal motion.
			ch.SetLinearVelocity(JPH::Vec3::sZero());
		}

		uint8_t flags = CharacterCollisionNone;
		if (cc.IsGrounded) flags |= CharacterCollisionBelow;
		for (const auto& contact : ch.GetActiveContacts())
		{
			if (contact.mContactNormal.GetY() < -0.5f) flags |= CharacterCollisionAbove;
			else if (std::abs(contact.mContactNormal.GetY()) <= 0.5f) flags |= CharacterCollisionSides;
			else flags |= CharacterCollisionBelow;
		}
		cc.CollisionFlags = flags;

	}

	void Physics3DWorld::Impl::ProcessRawContactEvents()
	{
		std::vector<RawContactEvent> events;
		{
			std::lock_guard<std::mutex> lock(RawEventMutex);
			events.swap(RawEvents);
		}

		std::unordered_map<EntityPairKey, Collision3D, EntityPairKeyHash> persistedThisStep;
		std::unordered_set<EntityPairKey, EntityPairKeyHash> addedTriggers;

		for (const auto& ev : events)
		{
			if (ev.EventKind == RawContactEvent::Kind::Removed)
			{
				ActiveSubShapeContacts.erase(ev.SubShapePairKey);
				continue;
			}
			const BodyMeta* mA = StepBodyMeta.Find(ev.BodyA);
			const BodyMeta* mB = StepBodyMeta.Find(ev.BodyB);
			if (!mA || !mB)
				continue;
			if (mA->EntityUUID == mB->EntityUUID)
				continue;

			const bool isTrigger = ev.IsTrigger;
			const EntityPairKey pair = EntityPairKey::Canonical(mA->EntityUUID, mB->EntityUUID, isTrigger);
			Collision3D data;
			data.EntityA = UUID(pair.A);
			data.EntityB = UUID(pair.B);
			data.ContactPoint = ev.Point;
			data.ContactNormal = (mA->EntityUUID <= mB->EntityUUID) ? ev.Normal : -ev.Normal;
			data.RelativeVelocity = (mA->EntityUUID <= mB->EntityUUID) ? ev.RelativeVelocity : -ev.RelativeVelocity;
			data.Impulse = ev.Impulse;

			ActiveSubShapeContacts[ev.SubShapePairKey] = { pair, data };
			if (isTrigger && ev.EventKind == RawContactEvent::Kind::Added)
				addedTriggers.insert(pair);
			persistedThisStep[pair] = data;
		}

		// Rebuild currently active entity pairs from live sub-shape contacts
		std::unordered_map<EntityPairKey, Collision3D, EntityPairKeyHash> nextActive;
		for (const auto& [subKey, info] : ActiveSubShapeContacts)
			nextActive.insert_or_assign(info.Pair, info.Data);

		// Emit Enter for new entity pairs, Stay for previously active pairs still touching
		for (const auto& [pair, data] : nextActive)
		{
			const bool wasActive = ActiveEntityPairs.contains(pair);
			if (!wasActive)
			{
				if (pair.IsTrigger) Pending.TriggerEnter.push_back({ UUID(pair.A), UUID(pair.B) });
				else Pending.CollisionEnter.push_back(data);
			}
			else if (persistedThisStep.contains(pair) || pair.IsTrigger)
			{
				if (pair.IsTrigger) Pending.TriggerStay.push_back({ UUID(pair.A), UUID(pair.B) });
				else Pending.CollisionStay.push_back(data);
			}
		}

		// A trigger can enter and leave during different collision substeps of one fixed tick.
		for (const auto& pair : addedTriggers)
		{
			if (!ActiveEntityPairs.contains(pair) && !nextActive.contains(pair))
			{
				const Trigger3D trigger{ UUID(pair.A), UUID(pair.B) };
				Pending.TriggerEnter.push_back(trigger);
				Pending.TriggerExit.push_back(trigger);
			}
		}

		// Emit Exit for pairs no longer touching
		for (const auto& [pair, data] : ActiveEntityPairs)
		{
			if (!nextActive.contains(pair))
			{
				if (pair.IsTrigger) Pending.TriggerExit.push_back({ UUID(pair.A), UUID(pair.B) });
				else Pending.CollisionExit.push_back(data);
			}
		}

		ActiveEntityPairs = std::move(nextActive);
	}

	void Physics3DWorld::Step(Scene& scene, float dt)
	{
		if (!std::isfinite(dt) || dt <= 0.0f)
			return;
		const auto stepStart = std::chrono::steady_clock::now();
		m_Impl->DefaultFixedTimestep = dt;

		auto& bi = m_Impl->PhysicsSystem->GetBodyInterface();
		// Iterate only non-static bodies (static bodies never move during Jolt Update).
		for (uint64_t uuid : m_Impl->NonStaticBodyUUIDs)
		{
			auto it = m_Impl->Bodies.find(uuid);
			if (it == m_Impl->Bodies.end())
				continue;
			auto& rec = it->second;
			rec.PrevPos = rec.CurrPos;
			rec.PrevRot = rec.CurrRot;
			rec.WasActiveBeforeStep = !rec.BodyID.IsInvalid() && bi.IsActive(rec.BodyID);
			if (rec.HasKinematicTarget())
			{
				m_Impl->DriveKinematicTarget(rec, dt);
				rec.WasActiveBeforeStep = true;
			}
			else if (rec.WasActiveBeforeStep && !rec.AllDOFsFrozen)
			{
				m_Impl->SyncSensorVelocity(rec);
			}
		}
		for (auto& [uuid, rec] : m_Impl->Characters)
		{
			rec.PrevPos = rec.CurrPos;
			rec.PrevRot = rec.CurrRot;
		}

		// Incrementally patch read-only lookup snapshots for Jolt worker threads only when dirty.
		if (m_Impl->BodyMetaMap.SyncSnapshotTo(m_Impl->StepBodyMeta))
			++m_Impl->Stats.MetaSnapshotCopies;
		if (m_Impl->DisabledPairsDirty)
		{
			m_Impl->StepDisabledPairs = m_Impl->DisabledPairs;
			m_Impl->DisabledPairsDirty = false;
			++m_Impl->Stats.MetaSnapshotCopies;
		}

		const int collisionSteps = std::clamp(m_Impl->Settings.CollisionSteps, 1, 8);
		const JPH::EPhysicsUpdateError updateErr =
			m_Impl->PhysicsSystem->Update(dt, collisionSteps, m_Impl->TempAllocator.get(), m_Impl->JobSystem.get());
		m_Impl->Stats.LastUpdateErrorMask = static_cast<uint32_t>(updateErr);
		if (updateErr != JPH::EPhysicsUpdateError::None)
		{
			++m_Impl->Stats.UpdateErrorCount;
			TC_Core_Warn("Physics3DWorld::Step dropped contacts: {0} (mask 0x{1:x});"
				" raise the Physics3D MaxBodyPairs or MaxContactConstraints"
				" project setting to fit the scene",
				DescribeUpdateErrors(static_cast<uint32_t>(updateErr)),
				static_cast<uint32_t>(updateErr));
		}

		// Collect simulated world poses before hierarchy propagation modifies any descendants.
		m_Impl->PoseWrites.clear();
		for (uint64_t uuid : m_Impl->NonStaticBodyUUIDs)
		{
			auto it = m_Impl->Bodies.find(uuid);
			if (it == m_Impl->Bodies.end())
				continue;
			auto& rec = it->second;
			if (rec.BodyID.IsInvalid())
				continue;
			const bool hadKinematicTarget = rec.HasKinematicTarget();
			const bool activeNow = bi.IsActive(rec.BodyID);
			if (!activeNow && !rec.WasActiveBeforeStep && !hadKinematicTarget)
			{
				++m_Impl->Stats.SleepingBodiesSkipped;
				continue;
			}
			JPH::RVec3 jPos;
			JPH::Quat jRot;
			bi.GetPositionAndRotation(rec.BodyID, jPos, jRot);
			if (hadKinematicTarget)
			{
				bi.SetLinearAndAngularVelocity(rec.BodyID, ToJolt(rec.Kinematic.LinearAfterTarget), ToJolt(rec.Kinematic.AngularAfterTarget));
				rec.Kinematic.PositionTarget.reset();
				rec.Kinematic.RotationTarget.reset();
			}
			if (!rec.SensorBodyID.IsInvalid())
			{
				bi.SetPositionAndRotation(rec.SensorBodyID, jPos, jRot, JPH::EActivation::DontActivate);
				bi.SetLinearAndAngularVelocity(rec.SensorBodyID, JPH::Vec3::sZero(), JPH::Vec3::sZero());
			}
			const glm::vec3 pos = ToGlm(jPos);
			const glm::quat rot = ToGlmQuat(jRot);
			rec.CurrPos = pos;
			rec.CurrRot = rot;

			m_Impl->QueuePose(scene, uuid, pos, rot, rec.PoseHash);
		}

		// Step virtual character controllers (skip characters already moved explicitly during this fixed tick)
		for (auto& [uuid, rec] : m_Impl->Characters)
		{
			if (!rec.MovedThisStep)
				m_Impl->UpdateCharacterState(scene, uuid, rec, dt);
			rec.MovedThisStep = false;
			m_Impl->QueuePose(scene, uuid, rec.CurrPos, rec.CurrRot, rec.PoseHash);
		}

		auto& writes = m_Impl->PoseWrites;
		if (std::any_of(writes.begin(), writes.end(), [](const auto& pose) { return pose.Depth != 0; }))
			std::sort(writes.begin(), writes.end(), [](const auto& a, const auto& b) { return a.Depth < b.Depth; });
		for (const auto& pose : writes)
			if (Impl::ApplyPose(scene, pose.Target, pose.Position, pose.Rotation, *pose.PoseHash))
				m_Impl->RestoreIndependentDescendants(scene, pose.Target);

		for (UUID id : m_Impl->FollowingStaticBodies)
		{
			auto it = m_Impl->Bodies.find(uint64_t(id));
			Entity child = scene.FindEntityByUUID(id);
			if (child && it != m_Impl->Bodies.end() && !it->second.BodyID.IsInvalid())
			{
				const auto& t = child.ReadComponent<Transform>();
				m_Impl->SyncStaticPose(it->second, t, HashVec3(HashVec3(0, t._Translation), t._Rotation));
			}
		}

		m_Impl->ProcessRawContactEvents();
		m_Impl->Stats.LastStepMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stepStart).count();
	}

	Physics3DWorld::PendingEvents Physics3DWorld::DrainEvents()
	{
		PendingEvents out = std::move(m_Impl->Pending);
		m_Impl->Pending = {};
		return out;
	}

	bool Physics3DWorld::GetInterpolatedPose(UUID entityID, float alpha, glm::vec3& outPosition, glm::quat& outRotation) const
	{
		const float t = std::clamp(alpha, 0.0f, 1.0f);
		if (auto it = m_Impl->Bodies.find(uint64_t(entityID)); it != m_Impl->Bodies.end())
		{
			if (it->second.MotionType == Rigidbody3D::BodyType::Static)
				return false;
			outPosition = glm::mix(it->second.PrevPos, it->second.CurrPos, t);
			outRotation = glm::normalize(glm::slerp(it->second.PrevRot, it->second.CurrRot, t));
			return true;
		}
		if (auto it = m_Impl->Characters.find(uint64_t(entityID)); it != m_Impl->Characters.end())
		{
			outPosition = glm::mix(it->second.PrevPos, it->second.CurrPos, t);
			outRotation = glm::normalize(glm::slerp(it->second.PrevRot, it->second.CurrRot, t));
			return true;
		}
		return false;
	}

	bool Physics3DWorld::HasSimulatedPose(UUID entityID) const
	{
		if (auto it = m_Impl->Bodies.find(uint64_t(entityID)); it != m_Impl->Bodies.end())
			return it->second.MotionType != Rigidbody3D::BodyType::Static;
		return m_Impl->Characters.contains(uint64_t(entityID));
	}

	bool Physics3DWorld::GetLinearVelocity(UUID entityID, glm::vec3& outVelocity) const
	{
		if (auto it = m_Impl->Bodies.find(uint64_t(entityID)); it != m_Impl->Bodies.end() && !it->second.BodyID.IsInvalid())
		{
			outVelocity = ToGlm(m_Impl->PhysicsSystem->GetBodyInterface().GetLinearVelocity(it->second.BodyID));
			return true;
		}
		if (auto it = m_Impl->Characters.find(uint64_t(entityID)); it != m_Impl->Characters.end() && it->second.Character)
		{
			outVelocity = ToGlm(it->second.Character->GetLinearVelocity());
			return true;
		}
		return false;
	}

	bool Physics3DWorld::SetLinearVelocity(UUID entityID, const glm::vec3& velocity)
	{
		if (!IsFinite(velocity)) return false;
		if (auto it = m_Impl->Bodies.find(uint64_t(entityID)); it != m_Impl->Bodies.end() && !it->second.BodyID.IsInvalid())
		{
			if (it->second.AllDOFsFrozen) return true;
			auto& bi = m_Impl->PhysicsSystem->GetBodyInterface();
			auto& body = it->second;
			const bool wasTargetDriven = body.HasKinematicTarget();
			body.Kinematic.PositionTarget.reset();
			body.Kinematic.LinearAfterTarget = velocity;
			if (wasTargetDriven)
				m_Impl->RefreshKinematicDrive(body);
			else
				bi.SetLinearVelocity(body.BodyID, ToJolt(velocity));
			bi.ActivateBody(it->second.BodyID);
			return true;
		}
		if (auto it = m_Impl->Characters.find(uint64_t(entityID)); it != m_Impl->Characters.end() && it->second.Character)
		{
			it->second.Character->SetLinearVelocity(ToJolt(velocity));
			it->second.MovedThisStep = false;
			return true;
		}
		return false;
	}

	bool Physics3DWorld::GetAngularVelocity(UUID entityID, glm::vec3& outVelocity) const
	{
		auto it = m_Impl->Bodies.find(uint64_t(entityID));
		if (it == m_Impl->Bodies.end() || it->second.BodyID.IsInvalid()) return false;
		outVelocity = ToGlm(m_Impl->PhysicsSystem->GetBodyInterface().GetAngularVelocity(it->second.BodyID));
		return true;
	}

	bool Physics3DWorld::SetAngularVelocity(UUID entityID, const glm::vec3& velocity)
	{
		if (!IsFinite(velocity)) return false;
		auto it = m_Impl->Bodies.find(uint64_t(entityID));
		if (it == m_Impl->Bodies.end() || it->second.BodyID.IsInvalid()) return false;
		if (it->second.AllDOFsFrozen) return true;
		auto& bi = m_Impl->PhysicsSystem->GetBodyInterface();
		auto& body = it->second;
		const bool wasTargetDriven = body.HasKinematicTarget();
		body.Kinematic.RotationTarget.reset();
		body.Kinematic.AngularAfterTarget = velocity;
		if (wasTargetDriven)
			m_Impl->RefreshKinematicDrive(body);
		else
			bi.SetAngularVelocity(body.BodyID, ToJolt(velocity));
		bi.ActivateBody(it->second.BodyID);
		return true;
	}

	bool Physics3DWorld::AddForce(UUID entityID, const glm::vec3& force, ForceMode3D mode)
	{
		if (!IsFinite(force)) return false;
		auto it = m_Impl->Bodies.find(uint64_t(entityID));
		if (it == m_Impl->Bodies.end() || it->second.BodyID.IsInvalid()) return false;
		if (it->second.AllDOFsFrozen) return true;
		auto& bi = m_Impl->PhysicsSystem->GetBodyInterface();
		const JPH::BodyID id = it->second.BodyID;
		switch (mode)
		{
		case ForceMode3D::Force:
			bi.AddForce(id, ToJolt(force));
			return true;
		case ForceMode3D::Impulse:
			bi.AddImpulse(id, ToJolt(force));
			return true;
		case ForceMode3D::Acceleration:
		{
			JPH::BodyLockWrite lock(m_Impl->PhysicsSystem->GetBodyLockInterface(), id);
			if (!lock.Succeeded() || !lock.GetBody().IsDynamic()) return false;
			const float invMass = lock.GetBody().GetMotionProperties()->GetInverseMass();
			if (invMass <= 0.0f) return false;
			lock.GetBody().AddForce(ToJolt(force) / invMass);
			break;
		}
		case ForceMode3D::VelocityChange:
		{
			const JPH::Vec3 cur = bi.GetLinearVelocity(id);
			bi.SetLinearVelocity(id, cur + ToJolt(force));
			break;
		}
		}
		bi.ActivateBody(id);
		return true;
	}

	bool Physics3DWorld::AddForceAtPosition(UUID entityID, const glm::vec3& force, const glm::vec3& worldPosition, ForceMode3D mode)
	{
		if (!IsFinite(force) || !IsFinite(worldPosition)) return false;
		auto it = m_Impl->Bodies.find(uint64_t(entityID));
		if (it == m_Impl->Bodies.end() || it->second.BodyID.IsInvalid()) return false;
		if (it->second.AllDOFsFrozen) return true;
		auto& bi = m_Impl->PhysicsSystem->GetBodyInterface();
		const JPH::BodyID id = it->second.BodyID;
		switch (mode)
		{
		case ForceMode3D::Force:
			bi.AddForce(id, ToJolt(force), ToJoltR(worldPosition));
			break;
		case ForceMode3D::Impulse:
			bi.AddImpulse(id, ToJolt(force), ToJoltR(worldPosition));
			break;
		case ForceMode3D::Acceleration:
		{
			JPH::BodyLockWrite lock(m_Impl->PhysicsSystem->GetBodyLockInterface(), id);
			if (!lock.Succeeded() || !lock.GetBody().IsDynamic()) return false;
			const float invMass = lock.GetBody().GetMotionProperties()->GetInverseMass();
			if (invMass <= 0.0f) return false;
			lock.GetBody().AddForce(ToJolt(force) / invMass, ToJoltR(worldPosition));
			break;
		}
		case ForceMode3D::VelocityChange:
		{
			JPH::BodyLockWrite lock(m_Impl->PhysicsSystem->GetBodyLockInterface(), id);
			if (!lock.Succeeded() || !lock.GetBody().IsDynamic()) return false;
			const float invMass = lock.GetBody().GetMotionProperties()->GetInverseMass();
			if (invMass <= 0.0f) return false;
			lock.GetBody().AddImpulse(ToJolt(force) / invMass, ToJoltR(worldPosition));
			break;
		}
		}
		bi.ActivateBody(id);
		return true;
	}

	bool Physics3DWorld::AddTorque(UUID entityID, const glm::vec3& torque, ForceMode3D mode)
	{
		if (!IsFinite(torque)) return false;
		auto it = m_Impl->Bodies.find(uint64_t(entityID));
		if (it == m_Impl->Bodies.end() || it->second.BodyID.IsInvalid()) return false;
		if (it->second.AllDOFsFrozen) return true;
		auto& bi = m_Impl->PhysicsSystem->GetBodyInterface();
		const JPH::BodyID id = it->second.BodyID;
		switch (mode)
		{
		case ForceMode3D::Force:
			bi.AddTorque(id, ToJolt(torque));
			break;
		case ForceMode3D::Impulse:
			bi.AddAngularImpulse(id, ToJolt(torque));
			break;
		case ForceMode3D::Acceleration:
		{
			JPH::BodyLockWrite lock(m_Impl->PhysicsSystem->GetBodyLockInterface(), id);
			if (!lock.Succeeded() || !lock.GetBody().IsDynamic()) return false;
			const auto* mp = lock.GetBody().GetMotionProperties();
			const JPH::Vec3 invDiag = mp->GetInverseInertiaDiagonal();
			const JPH::Quat inertiaRot = lock.GetBody().GetRotation() * mp->GetInertiaRotation();
			const JPH::Vec3 localAccel = inertiaRot.Conjugated() * ToJolt(torque);
			const JPH::Vec3 localTorque(
				invDiag.GetX() > 0.0f ? localAccel.GetX() / invDiag.GetX() : 0.0f,
				invDiag.GetY() > 0.0f ? localAccel.GetY() / invDiag.GetY() : 0.0f,
				invDiag.GetZ() > 0.0f ? localAccel.GetZ() / invDiag.GetZ() : 0.0f);
			lock.GetBody().AddTorque(inertiaRot * localTorque);
			break;
		}
		case ForceMode3D::VelocityChange:
			bi.SetAngularVelocity(id, bi.GetAngularVelocity(id) + ToJolt(torque));
			break;
		}
		bi.ActivateBody(id);
		return true;
	}

	bool Physics3DWorld::MovePosition(Scene& scene, UUID entityID, const glm::vec3& position, float dt)
	{
		if (!IsFinite(position)) return false;
		auto it = m_Impl->Bodies.find(uint64_t(entityID));
		if (it == m_Impl->Bodies.end() || it->second.BodyID.IsInvalid()) return false;
		auto& bi = m_Impl->PhysicsSystem->GetBodyInterface();
		const float stepDt = (std::isfinite(dt) && dt > 1.0e-5f) ? dt : std::max(1.0e-4f, m_Impl->DefaultFixedTimestep);
		if (it->second.MotionType == Rigidbody3D::BodyType::Kinematic)
		{
			it->second.Kinematic.PositionTarget = position;
			it->second.Kinematic.LinearAfterTarget = glm::vec3(0);
			m_Impl->DriveKinematicTarget(it->second, stepDt);
			return true;
		}
		bi.SetPosition(it->second.BodyID, ToJoltR(position),
			it->second.AllDOFsFrozen ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
		if (!it->second.SensorBodyID.IsInvalid())
			bi.SetPosition(it->second.SensorBodyID, ToJoltR(position), JPH::EActivation::Activate);
		it->second.CurrPos = position;
		m_Impl->ApplyImmediatePose(scene, entityID, it->second.CurrPos, it->second.CurrRot, it->second.PoseHash);
		return true;
	}

	bool Physics3DWorld::MoveRotation(Scene& scene, UUID entityID, const glm::vec3& eulerRadians, float dt)
	{
		if (!IsFinite(eulerRadians)) return false;
		auto it = m_Impl->Bodies.find(uint64_t(entityID));
		if (it == m_Impl->Bodies.end() || it->second.BodyID.IsInvalid()) return false;
		auto& bi = m_Impl->PhysicsSystem->GetBodyInterface();
		const float stepDt = (std::isfinite(dt) && dt > 1.0e-5f) ? dt : std::max(1.0e-4f, m_Impl->DefaultFixedTimestep);
		const glm::quat targetQuat = glm::normalize(glm::quat(eulerRadians));
		const JPH::Quat rot = ToJoltQuat(targetQuat);
		if (it->second.MotionType == Rigidbody3D::BodyType::Kinematic)
		{
			it->second.Kinematic.RotationTarget = targetQuat;
			it->second.Kinematic.AngularAfterTarget = glm::vec3(0);
			m_Impl->DriveKinematicTarget(it->second, stepDt);
			return true;
		}
		bi.SetRotation(it->second.BodyID, rot,
			it->second.AllDOFsFrozen ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
		if (!it->second.SensorBodyID.IsInvalid())
			bi.SetRotation(it->second.SensorBodyID, rot, JPH::EActivation::Activate);
		it->second.CurrRot = targetQuat;
		m_Impl->ApplyImmediatePose(scene, entityID, it->second.CurrPos, it->second.CurrRot, it->second.PoseHash);
		return true;
	}

	bool Physics3DWorld::WakeUp(UUID entityID)
	{
		auto it = m_Impl->Bodies.find(uint64_t(entityID));
		if (it == m_Impl->Bodies.end() || it->second.BodyID.IsInvalid()) return false;
		m_Impl->PhysicsSystem->GetBodyInterface().ActivateBody(it->second.BodyID);
		return true;
	}

	bool Physics3DWorld::Sleep(UUID entityID)
	{
		auto it = m_Impl->Bodies.find(uint64_t(entityID));
		if (it == m_Impl->Bodies.end() || it->second.BodyID.IsInvalid()) return false;
		m_Impl->PhysicsSystem->GetBodyInterface().DeactivateBody(it->second.BodyID);
		return true;
	}

	bool Physics3DWorld::IsSleeping(UUID entityID) const
	{
		auto it = m_Impl->Bodies.find(uint64_t(entityID));
		if (it == m_Impl->Bodies.end() || it->second.BodyID.IsInvalid()) return false;
		return !m_Impl->PhysicsSystem->GetBodyInterface().IsActive(it->second.BodyID);
	}

	bool Physics3DWorld::MoveCharacter(Scene& scene, UUID entityID, const glm::vec3& displacement, float dt, const glm::quat* rootRotation)
	{
		if (!IsFinite(displacement)) return false;
		auto it = m_Impl->Characters.find(uint64_t(entityID));
		if (it == m_Impl->Characters.end() || !it->second.Character) return false;
		const float stepDt = (std::isfinite(dt) && dt > 1.0e-5f) ? dt : std::max(1.0e-4f, m_Impl->DefaultFixedTimestep);
		auto& rec = it->second;
		if (rootRotation && rec.MovedThisStep) return false;
		rec.PrevPos = rec.CurrPos;
		rec.PrevRot = rec.CurrRot;
		rec.PendingDisplacement = displacement;
		if (rootRotation)
		{
			auto& ch = *rec.Character;
			ch.SetRotation(ToJoltQuat(*rootRotation));
			const float vy = ch.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround
				? 0.f : ch.GetLinearVelocity().GetY();
			rec.PendingDisplacement.y = (vy + m_Impl->Settings.Gravity.y * stepDt) * stepDt;
		}
		it->second.HasPendingDisplacement = true;
		it->second.MovedThisStep = true;
		m_Impl->UpdateCharacterState(scene, uint64_t(entityID), it->second, stepDt);
		if (rootRotation)
		{
			// Do not coast horizontally when a clip stops or Timeline takes over.
			auto& ch = *rec.Character;
			ch.SetLinearVelocity(JPH::Vec3(0, ch.GetLinearVelocity().GetY(), 0));
		}
		m_Impl->ApplyImmediatePose(scene, entityID, it->second.CurrPos, it->second.CurrRot, it->second.PoseHash);
		return true;
	}

	bool Physics3DWorld::TeleportCharacter(Scene& scene, UUID entityID, const glm::vec3& position)
	{
		if (!IsFinite(position)) return false;
		auto it = m_Impl->Characters.find(uint64_t(entityID));
		if (it == m_Impl->Characters.end() || !it->second.Character) return false;
		it->second.Character->SetPosition(ToJoltR(position + it->second.Offset));
		it->second.Character->SetLinearVelocity(JPH::Vec3::sZero());
		it->second.MovedThisStep = false;
		it->second.PrevPos = it->second.CurrPos = position;
		m_Impl->ApplyImmediatePose(scene, entityID, it->second.CurrPos, it->second.CurrRot, it->second.PoseHash);
		return true;
	}

}
