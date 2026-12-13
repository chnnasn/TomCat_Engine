#include "tcpch.h"
#include "TomCat/Physics3D/Physics3DWorldInternal.h"

namespace TomCat {

	void Physics3DWorld::Impl::SetEntityMeshAsset(entt::entity raw, uint64_t handle)
	{
		auto oldIt = EntityToMeshAsset.find(raw);
		if (oldIt != EntityToMeshAsset.end())
		{
			if (oldIt->second == handle)
				return;
			if (auto mapIt = MeshAssetToEntities.find(oldIt->second); mapIt != MeshAssetToEntities.end())
			{
				mapIt->second.erase(raw);
				if (mapIt->second.empty())
					MeshAssetToEntities.erase(mapIt);
			}
			EntityToMeshAsset.erase(oldIt);
		}
		if (handle != 0)
		{
			EntityToMeshAsset[raw] = handle;
			MeshAssetToEntities[handle].insert(raw);
		}
	}

	void Physics3DWorld::Impl::SetJointEndpoints(entt::entity jointEntity, std::vector<uint64_t> endpoints)
	{
		if (auto oldIt = JointEntityToBodyUUIDs.find(jointEntity); oldIt != JointEntityToBodyUUIDs.end())
		{
			for (uint64_t b : oldIt->second)
			{
				if (auto rev = BodyUUIDToJointEntities.find(b); rev != BodyUUIDToJointEntities.end())
				{
					rev->second.erase(jointEntity);
					if (rev->second.empty())
						BodyUUIDToJointEntities.erase(rev);
				}
			}
			JointEntityToBodyUUIDs.erase(oldIt);
		}
		if (endpoints.empty())
			return;
		for (uint64_t endpoint : endpoints)
			BodyUUIDToJointEntities[endpoint].insert(jointEntity);
		JointEntityToBodyUUIDs[jointEntity] = std::move(endpoints);
	}

	void Physics3DWorld::Impl::UpsertMeshSource(entt::entity raw, const MeshColliderSource& src)
	{
		if (auto it = MeshSourceIndex.find(raw); it != MeshSourceIndex.end())
		{
			MeshSources[it->second].second = src;
			return;
		}
		MeshSourceIndex[raw] = MeshSources.size();
		MeshSources.emplace_back(raw, src);
		MeshSourcesOrdered = false;
	}

	void Physics3DWorld::Impl::RemoveMeshSource(entt::entity raw)
	{
		auto it = MeshSourceIndex.find(raw);
		if (it == MeshSourceIndex.end())
			return;
		const size_t idx = it->second;
		const auto back = MeshSources.back();
		MeshSources[idx] = back;
		MeshSources.pop_back();
		if (idx < MeshSources.size())
			MeshSourceIndex[back.first] = idx;
		MeshSourceIndex.erase(it);
		MeshSourcesOrdered = false;
	}

	void Physics3DWorld::Impl::UpsertControllerSource(entt::entity raw, bool enabled)
	{
		if (auto it = ControllerSourceIndex.find(raw); it != ControllerSourceIndex.end())
		{
			ControllerEnabledStates[it->second].second = enabled;
			return;
		}
		ControllerSourceIndex[raw] = ControllerEnabledStates.size();
		ControllerEnabledStates.emplace_back(raw, enabled);
	}

	void Physics3DWorld::Impl::RemoveControllerSource(entt::entity raw)
	{
		auto it = ControllerSourceIndex.find(raw);
		if (it == ControllerSourceIndex.end())
			return;
		const size_t idx = it->second;
		const auto back = ControllerEnabledStates.back();
		ControllerEnabledStates[idx] = back;
		ControllerEnabledStates.pop_back();
		if (idx < ControllerEnabledStates.size())
			ControllerSourceIndex[back.first] = idx;
		ControllerSourceIndex.erase(it);
	}

	void Physics3DWorld::Impl::ClearAllJoints()
	{
		auto removeMap = [&](std::unordered_map<uint64_t, JointRecord>& map) {
			if (PhysicsSystem)
			{
				for (auto& [id, rec] : map)
					if (rec.Constraint)
						PhysicsSystem->RemoveConstraint(rec.Constraint.GetPtr());
			}
			map.clear();
		};
		removeMap(FixedJoints);
		removeMap(HingeJoints);
		removeMap(DistanceJoints);
		removeMap(BallSocketJoints);
		BodyUUIDToJointEntities.clear();
		JointEntityToBodyUUIDs.clear();
		DisabledPairs.clear();
		DisabledPairsDirty = true;
	}

	void Physics3DWorld::Impl::RefreshDisabledPairs()
	{
		DisabledPairs.clear();
		auto collect = [&](const std::unordered_map<uint64_t, JointRecord>& map) {
			for (const auto& [id, rec] : map)
				if (rec.DisablesCollision && rec.DisabledPairKey != 0)
					DisabledPairs.insert(rec.DisabledPairKey);
		};
		collect(FixedJoints);
		collect(HingeJoints);
		collect(DistanceJoints);
		collect(BallSocketJoints);
		DisabledPairsDirty = true;
	}

	void Physics3DWorld::Impl::SyncEntitySourceSnapshots(Scene& scene, entt::entity raw)
	{
		auto& registry = scene.m_Registry;
		if (!registry.valid(raw))
		{
			RemoveMeshSource(raw);
			RemoveControllerSource(raw);
			SetEntityMeshAsset(raw, 0);
			return;
		}
		if (const auto* mc = registry.try_get<MeshCollider3D>(raw))
		{
			const auto src = ReadMeshColliderSource(*mc, registry.try_get<MeshComponent>(raw));
			UpsertMeshSource(raw, src);
			SetEntityMeshAsset(raw, src.Handle);
		}
		else
		{
			RemoveMeshSource(raw);
			SetEntityMeshAsset(raw, 0);
		}
		if (const auto* cc = registry.try_get<CharacterController3D>(raw))
			UpsertControllerSource(raw, cc->Enabled);
		else
			RemoveControllerSource(raw);
	}

	void Physics3DWorld::Impl::ClearCharacterState(CharacterController3D& cc)
	{
		cc.IsGrounded = false;
		cc.GroundNormal = { 0.0f, 1.0f, 0.0f };
		cc.GroundEntity = UUID(0);
		cc.Velocity = { 0.0f, 0.0f, 0.0f };
		cc.CollisionFlags = 0;
	}

	void Physics3DWorld::Impl::ReconcileCharacterEntity(Scene& scene, entt::entity raw, std::unordered_set<uint64_t>* outDesired)
	{
		auto& registry = scene.m_Registry;
		if (!registry.valid(raw) || !registry.all_of<ID, Transform>(raw))
			return;

		const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
		Entity entity(raw, &scene);
		auto* cc = registry.try_get<CharacterController3D>(raw);
		if (!cc || !cc->Enabled || !scene.IsActiveInHierarchy(entity))
		{
			if (auto existing = Characters.find(uuid); existing != Characters.end())
			{
				if (!existing->second.InnerBodyID.IsInvalid())
					BodyMetaMap.Erase(existing->second.InnerBodyID.GetIndexAndSequenceNumber());
				Characters.erase(existing);
				if (cc)
					ClearCharacterState(*cc);
				RemoveEntityContactsOnDestroy(uuid);
			}
			return;
		}

		const auto& t = registry.get<Transform>(raw);
		const glm::vec3 worldPos = t._Translation;
		const glm::quat worldRot = glm::normalize(glm::quat(t._Rotation));
		if (!IsFinite(worldPos))
			return;

		if (outDesired) outDesired->insert(uuid);
		const float radius = std::max(0.05f, cc->Radius);
		const float height = std::max(2.0f * radius, cc->Height);
		const float skin = std::clamp(cc->SkinWidth, 0.001f, 0.2f);
		const float slope = std::clamp(cc->SlopeLimit, 0.0f, 89.0f);

		const uint8_t entityLayer = ResolveEntityLayer(entity);
		const uint16_t charLayer = cc->CollisionLayer ? cc->CollisionLayer : uint16_t(0x0001);
		const uint16_t effectiveMask = cc->CollisionMask;
		const uint16_t charQueryLayer = ResolveQueryLayerBit(entityLayer, charLayer);
		const uint16_t matrixMask = Settings.LayerCollisionMasks[entityLayer];

		uint64_t defHash = 0x55aa55aaULL;
		defHash = HashFloat(defHash, radius);
		defHash = HashFloat(defHash, height);
		defHash = HashVec3(defHash, cc->Offset);
		defHash = HashFloat(defHash, slope);
		defHash = HashFloat(defHash, skin);
		defHash = HashFloat(defHash, cc->PushForce);
		defHash = HashCombine(defHash, (uint64_t(charLayer) << 16) | uint64_t(effectiveMask));
		defHash = HashCombine(defHash, (uint64_t(entityLayer) << 16) | uint64_t(matrixMask));

		const uint64_t poseHash = HashVec3(HashVec3(0, worldPos), t._Rotation);
		auto existing = Characters.find(uuid);
		if (existing != Characters.end() && existing->second.DefinitionHash == defHash && existing->second.Character)
		{
			existing->second.StepOffset = std::max(0.0f, cc->StepOffset);
			existing->second.StickToFloorDistance = std::max(0.0f, cc->StickToFloorDistance);
			existing->second.SlopeLimit = slope;
			existing->second.PushForce = std::max(0.0f, cc->PushForce);
			if (existing->second.PoseHash != poseHash)
			{
				existing->second.Character->SetPosition(ToJoltR(worldPos + cc->Offset));
				existing->second.Character->SetRotation(ToJoltQuat(worldRot));
				existing->second.PoseHash = poseHash;
				existing->second.PrevPos = existing->second.CurrPos = worldPos;
				existing->second.PrevRot = existing->second.CurrRot = worldRot;
			}
			return;
		}

		if (existing != Characters.end())
		{
			if (!existing->second.InnerBodyID.IsInvalid())
				BodyMetaMap.Erase(existing->second.InnerBodyID.GetIndexAndSequenceNumber());
			Characters.erase(existing);
		}

		auto capsule = MakeCapsuleShape(radius, height, 1);
		JPH::CharacterVirtualSettings settings;
		settings.mShape = capsule;
		settings.mInnerBodyShape = capsule;
		settings.mInnerBodyLayer = ObjectLayers::MOVING;
		settings.mMaxSlopeAngle = glm::radians(slope);
		settings.mCharacterPadding = skin;
		settings.mMaxStrength = std::max(0.0f, cc->PushForce);
		settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -radius);

		JPH::Ref<JPH::CharacterVirtual> character = new JPH::CharacterVirtual(
			&settings, ToJoltR(worldPos + cc->Offset), ToJoltQuat(worldRot), uuid, PhysicsSystem.get());
		const JPH::BodyID innerID = character->GetInnerBodyID();
		if (!innerID.IsInvalid())
		{
			const uint32_t innerRaw = innerID.GetIndexAndSequenceNumber();
			BodyMetaMap.Insert(innerRaw, BodyMeta{
				innerRaw, uuid, charLayer, effectiveMask, false, true, true,
				0.5f, 0.0f, nullptr, 0,
				entityLayer, static_cast<uint16_t>(uint16_t(1u) << entityLayer), charQueryLayer
			});
		}

		Characters[uuid] = {
			character, innerID, defHash, poseHash,
			charLayer, effectiveMask, entityLayer,
			cc->Offset, slope, std::max(0.0f, cc->StepOffset),
			std::max(0.0f, cc->StickToFloorDistance), std::max(0.0f, cc->PushForce),
			glm::vec3(0.0f), false, false,
			worldPos, worldRot, worldPos, worldRot
		};
	}

	void Physics3DWorld::Impl::SyncCharacters(Scene& scene)
	{
		auto& registry = scene.m_Registry;
		std::unordered_set<uint64_t> desired;
		for (entt::entity raw : registry.view<ID, Transform, CharacterController3D>())
		{
			++Stats.ScannedEntities;
			ReconcileCharacterEntity(scene, raw, &desired);
		}
		for (auto it = Characters.begin(); it != Characters.end();)
		{
			if (!desired.contains(it->first))
			{
				const uint64_t removedUUID = it->first;
				if (!it->second.InnerBodyID.IsInvalid())
					BodyMetaMap.Erase(it->second.InnerBodyID.GetIndexAndSequenceNumber());
				it = Characters.erase(it);
				if (Entity entity = scene.FindEntityByUUID(UUID(removedUUID)); entity && entity.HasComponent<CharacterController3D>())
					ClearCharacterState(registry.get<CharacterController3D>(entt::entity(entity)));
				RemoveEntityContactsOnDestroy(removedUUID);
			}
			else
			{
				++it;
			}
		}
	}

	JPH::Body* Physics3DWorld::Impl::LockBodyForConstraint(uint64_t uuid, bool allowWorldFallback, uint32_t& outRawID)
	{
		outRawID = 0xFFFFFFFFu;
		if (uuid == 0)
			return allowWorldFallback ? &JPH::Body::sFixedToWorld : nullptr;
		auto it = Bodies.find(uuid);
		if (it == Bodies.end() || it->second.BodyID.IsInvalid())
			return nullptr;
		outRawID = it->second.BodyID.GetIndexAndSequenceNumber();
		JPH::BodyLockWrite lock(PhysicsSystem->GetBodyLockInterfaceNoLock(), it->second.BodyID);
		return lock.Succeeded() ? &lock.GetBody() : nullptr;
	}

	bool Physics3DWorld::Impl::ReconcileJointsForEntity(Scene& scene, entt::entity raw)
	{
		auto& registry = scene.m_Registry;
		if (!registry.valid(raw) || !registry.all_of<ID, Transform>(raw))
			return false;

		bool anyChanged = false;
		Entity e(raw, &scene);
		const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
		const bool active = scene.IsActiveInHierarchy(e);


		auto removeFromMap = [&](std::unordered_map<uint64_t, JointRecord>& map) {
			if (auto it = map.find(uuid); it != map.end())
			{
				if (it->second.Constraint) PhysicsSystem->RemoveConstraint(it->second.Constraint.GetPtr());
				map.erase(it);
				anyChanged = true;
			}
		};

		// FixedJoint3D
		if (auto* j = registry.try_get<FixedJoint3D>(raw))
		{
			if (!j->Enabled || !active) { j->RuntimeJoint = 0; removeFromMap(FixedJoints); }
			else
			{
				uint32_t rawA = 0, rawB = 0;
				JPH::Body* bA = LockBodyForConstraint(uuid, false, rawA);
				JPH::Body* bB = LockBodyForConstraint(uint64_t(j->ConnectedEntity), true, rawB);
				if (!bA || !bB || bA == bB) { j->RuntimeJoint = 0; removeFromMap(FixedJoints); }
				else
				{

					uint64_t hash = HashCombine(rawA, rawB);
					hash = HashVec3(hash, j->Anchor);
					hash = HashVec3(hash, j->ConnectedAnchor);
					hash = HashCombine(hash, j->CollideConnected ? 1ULL : 0ULL);
					auto it = FixedJoints.find(uuid);
					if (it != FixedJoints.end() && it->second.DefinitionHash == hash && it->second.Constraint)
					{
						j->RuntimeJoint = reinterpret_cast<uint64_t>(it->second.Constraint.GetPtr());
					}
					else
					{
						removeFromMap(FixedJoints);
						JPH::FixedConstraintSettings cs;
						cs.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
						cs.mAutoDetectPoint = false;
						cs.mPoint1 = ToJoltR(j->Anchor);
						cs.mPoint2 = ToJoltR(j->ConnectedAnchor);
						if (bB == &JPH::Body::sFixedToWorld)
						{
							cs.mSpace = JPH::EConstraintSpace::WorldSpace;
							const auto& t = registry.get<Transform>(raw);
							const glm::vec3 worldAnchor = t._Translation + glm::quat(t._Rotation) * j->Anchor;
							cs.mPoint1 = ToJoltR(worldAnchor);
							cs.mPoint2 = ToJoltR(worldAnchor);
						}
						JPH::Ref<JPH::Constraint> c = cs.Create(*bA, *bB);
						PhysicsSystem->AddConstraint(c.GetPtr());
						j->RuntimeJoint = reinterpret_cast<uint64_t>(c.GetPtr());
						FixedJoints[uuid] = { c, hash, (rawB != 0xFFFFFFFFu) ? MakeBodyPairKey(rawA, rawB) : 0ULL,
							!j->CollideConnected && rawB != 0xFFFFFFFFu, uint64_t(j->ConnectedEntity) };
						anyChanged = true;
					}
				}
			}
		}
		else removeFromMap(FixedJoints);

		// HingeJoint3D
		if (auto* j = registry.try_get<HingeJoint3D>(raw))
		{
			if (!j->Enabled || !active) { j->RuntimeJoint = 0; removeFromMap(HingeJoints); }
			else
			{
				uint32_t rawA = 0, rawB = 0;
				JPH::Body* bA = LockBodyForConstraint(uuid, false, rawA);
				JPH::Body* bB = LockBodyForConstraint(uint64_t(j->ConnectedEntity), true, rawB);
				if (!bA || !bB || bA == bB) { j->RuntimeJoint = 0; removeFromMap(HingeJoints); }
				else
				{

					const glm::vec3 axis = glm::length(j->Axis) > 1.0e-5f ? glm::normalize(j->Axis) : glm::vec3(0.0f, 1.0f, 0.0f);
					uint64_t hash = HashCombine(rawA, rawB);
					hash = HashVec3(hash, j->Anchor);
					hash = HashVec3(hash, j->ConnectedAnchor);
					hash = HashVec3(hash, axis);
					hash = HashCombine(hash, j->EnableLimit ? 1ULL : 0ULL);
					hash = HashFloat(hash, j->LowerAngle);
					hash = HashFloat(hash, j->UpperAngle);
					hash = HashCombine(hash, j->EnableMotor ? 1ULL : 0ULL);
					hash = HashFloat(hash, j->MotorSpeed);
					hash = HashFloat(hash, j->MaxMotorTorque);
					hash = HashCombine(hash, j->CollideConnected ? 1ULL : 0ULL);
					auto it = HingeJoints.find(uuid);
					if (it != HingeJoints.end() && it->second.DefinitionHash == hash && it->second.Constraint)
					{
						j->RuntimeJoint = reinterpret_cast<uint64_t>(it->second.Constraint.GetPtr());
					}
					else
					{
						removeFromMap(HingeJoints);
						const auto& tA = registry.get<Transform>(raw);
						const glm::quat rotA = glm::normalize(glm::quat(tA._Rotation));
						const glm::vec3 worldAnchorA = tA._Translation + rotA * j->Anchor;
						const glm::vec3 worldAxis = glm::normalize(rotA * axis);
						const glm::vec3 refUp = std::abs(worldAxis.y) < 0.99f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
						const glm::vec3 worldNormal = glm::normalize(glm::cross(refUp, worldAxis));

						glm::vec3 worldAnchorB = worldAnchorA;
						if (bB != &JPH::Body::sFixedToWorld)
						{
							if (Entity eB = scene.FindEntityByUUID(j->ConnectedEntity); eB && eB.HasComponent<Transform>())
							{
								const auto& tB = eB.ReadComponent<Transform>();
								worldAnchorB = tB._Translation + glm::normalize(glm::quat(tB._Rotation)) * j->ConnectedAnchor;
							}
						}

						JPH::HingeConstraintSettings cs;
						cs.mSpace = JPH::EConstraintSpace::WorldSpace;
						cs.mPoint1 = ToJoltR(worldAnchorB);
						cs.mPoint2 = ToJoltR(worldAnchorA);
						cs.mHingeAxis1 = cs.mHingeAxis2 = ToJolt(worldAxis);
						cs.mNormalAxis1 = cs.mNormalAxis2 = ToJolt(worldNormal);
						if (j->EnableLimit)
						{
							const float lo = std::clamp(std::min(j->LowerAngle, j->UpperAngle), -JPH::JPH_PI, 0.0f);
							const float hi = std::clamp(std::max(j->LowerAngle, j->UpperAngle), 0.0f, JPH::JPH_PI);
							cs.mLimitsMin = lo;
							cs.mLimitsMax = hi;
						}
						if (j->EnableMotor && j->MaxMotorTorque > 0.0f)
							cs.mMaxFrictionTorque = 0.0f;

						JPH::Ref<JPH::HingeConstraint> c = static_cast<JPH::HingeConstraint*>(cs.Create(*bB, *bA));
						if (j->EnableMotor)
						{
							const float maxT = std::max(0.0f, j->MaxMotorTorque);
							c->GetMotorSettings().SetTorqueLimit(maxT);
							c->SetMotorState(JPH::EMotorState::Velocity);
							c->SetTargetAngularVelocity(j->MotorSpeed);
							if (bA->IsDynamic())
								PhysicsSystem->GetBodyInterface().ActivateBody(bA->GetID());
						}
						PhysicsSystem->AddConstraint(c.GetPtr());
						j->RuntimeJoint = reinterpret_cast<uint64_t>(c.GetPtr());
						HingeJoints[uuid] = { JPH::Ref<JPH::Constraint>(c.GetPtr()), hash, (rawB != 0xFFFFFFFFu) ? MakeBodyPairKey(rawA, rawB) : 0ULL,
							!j->CollideConnected && rawB != 0xFFFFFFFFu, uint64_t(j->ConnectedEntity) };
						anyChanged = true;
					}
				}
			}
		}
		else removeFromMap(HingeJoints);

		// DistanceJoint3D
		if (auto* j = registry.try_get<DistanceJoint3D>(raw))
		{
			if (!j->Enabled || !active) { j->RuntimeJoint = 0; removeFromMap(DistanceJoints); }
			else
			{
				uint32_t rawA = 0, rawB = 0;
				JPH::Body* bA = LockBodyForConstraint(uuid, false, rawA);
				JPH::Body* bB = LockBodyForConstraint(uint64_t(j->ConnectedEntity), true, rawB);
				if (!bA || !bB || bA == bB) { j->RuntimeJoint = 0; removeFromMap(DistanceJoints); }
				else
				{

					uint64_t hash = HashCombine(rawA, rawB);
					hash = HashVec3(hash, j->Anchor);
					hash = HashVec3(hash, j->ConnectedAnchor);
					hash = HashFloat(hash, j->MinDistance);
					hash = HashFloat(hash, j->MaxDistance);
					hash = HashFloat(hash, j->Frequency);
					hash = HashFloat(hash, j->Damping);
					hash = HashCombine(hash, j->CollideConnected ? 1ULL : 0ULL);
					auto it = DistanceJoints.find(uuid);
					if (it != DistanceJoints.end() && it->second.DefinitionHash == hash && it->second.Constraint)
					{
						j->RuntimeJoint = reinterpret_cast<uint64_t>(it->second.Constraint.GetPtr());
					}
					else
					{
						removeFromMap(DistanceJoints);
						const auto& tA = registry.get<Transform>(raw);
						const glm::vec3 worldAnchorA = tA._Translation + glm::normalize(glm::quat(tA._Rotation)) * j->Anchor;
						glm::vec3 worldAnchorB = worldAnchorA;
						if (bB != &JPH::Body::sFixedToWorld)
						{
							if (Entity eB = scene.FindEntityByUUID(j->ConnectedEntity); eB && eB.HasComponent<Transform>())
							{
								const auto& tB = eB.ReadComponent<Transform>();
								worldAnchorB = tB._Translation + glm::normalize(glm::quat(tB._Rotation)) * j->ConnectedAnchor;
							}
						}
						JPH::DistanceConstraintSettings cs;
						cs.mSpace = JPH::EConstraintSpace::WorldSpace;
						cs.mPoint1 = ToJoltR(worldAnchorA);
						cs.mPoint2 = ToJoltR(worldAnchorB);
						const float minD = std::max(0.0f, std::min(j->MinDistance, j->MaxDistance));
						const float maxD = std::max(minD, std::max(j->MinDistance, j->MaxDistance));
						cs.mMinDistance = minD;
						cs.mMaxDistance = maxD;
						if (j->Frequency > 0.0f)
						{
							cs.mLimitsSpringSettings.mMode = JPH::ESpringMode::FrequencyAndDamping;
							cs.mLimitsSpringSettings.mFrequency = j->Frequency;
							cs.mLimitsSpringSettings.mDamping = std::clamp(j->Damping, 0.0f, 1.0f);
						}
						JPH::Ref<JPH::Constraint> c = cs.Create(*bA, *bB);
						PhysicsSystem->AddConstraint(c.GetPtr());
						j->RuntimeJoint = reinterpret_cast<uint64_t>(c.GetPtr());
						DistanceJoints[uuid] = { c, hash, (rawB != 0xFFFFFFFFu) ? MakeBodyPairKey(rawA, rawB) : 0ULL,
							!j->CollideConnected && rawB != 0xFFFFFFFFu, uint64_t(j->ConnectedEntity) };
						anyChanged = true;
					}
				}
			}
		}
		else removeFromMap(DistanceJoints);

		// BallSocketJoint3D
		if (auto* j = registry.try_get<BallSocketJoint3D>(raw))
		{
			if (!j->Enabled || !active) { j->RuntimeJoint = 0; removeFromMap(BallSocketJoints); }
			else
			{
				uint32_t rawA = 0, rawB = 0;
				JPH::Body* bA = LockBodyForConstraint(uuid, false, rawA);
				JPH::Body* bB = LockBodyForConstraint(uint64_t(j->ConnectedEntity), true, rawB);
				if (!bA || !bB || bA == bB) { j->RuntimeJoint = 0; removeFromMap(BallSocketJoints); }
				else
				{

					uint64_t hash = HashCombine(rawA, rawB);
					hash = HashVec3(hash, j->Anchor);
					hash = HashVec3(hash, j->ConnectedAnchor);
					hash = HashCombine(hash, j->CollideConnected ? 1ULL : 0ULL);
					auto it = BallSocketJoints.find(uuid);
					if (it != BallSocketJoints.end() && it->second.DefinitionHash == hash && it->second.Constraint)
					{
						j->RuntimeJoint = reinterpret_cast<uint64_t>(it->second.Constraint.GetPtr());
					}
					else
					{
						removeFromMap(BallSocketJoints);
						const auto& tA = registry.get<Transform>(raw);
						const glm::vec3 worldAnchorA = tA._Translation + glm::normalize(glm::quat(tA._Rotation)) * j->Anchor;
						glm::vec3 worldAnchorB = worldAnchorA;
						if (bB != &JPH::Body::sFixedToWorld)
						{
							if (Entity eB = scene.FindEntityByUUID(j->ConnectedEntity); eB && eB.HasComponent<Transform>())
							{
								const auto& tB = eB.ReadComponent<Transform>();
								worldAnchorB = tB._Translation + glm::normalize(glm::quat(tB._Rotation)) * j->ConnectedAnchor;
							}
						}
						JPH::PointConstraintSettings cs;
						cs.mSpace = JPH::EConstraintSpace::WorldSpace;
						cs.mPoint1 = ToJoltR(worldAnchorA);
						cs.mPoint2 = ToJoltR(worldAnchorB);
						JPH::Ref<JPH::Constraint> c = cs.Create(*bA, *bB);
						PhysicsSystem->AddConstraint(c.GetPtr());
						j->RuntimeJoint = reinterpret_cast<uint64_t>(c.GetPtr());
						BallSocketJoints[uuid] = { c, hash, (rawB != 0xFFFFFFFFu) ? MakeBodyPairKey(rawA, rawB) : 0ULL,
							!j->CollideConnected && rawB != 0xFFFFFFFFu, uint64_t(j->ConnectedEntity) };
						anyChanged = true;
					}
				}
			}
		}
		else removeFromMap(BallSocketJoints);

		std::vector<uint64_t> endpoints;
		auto track = [&](const auto* joint) {
			if (!joint) return;
			if (endpoints.empty()) endpoints.push_back(uuid);
			const uint64_t connected = uint64_t(joint->ConnectedEntity);
			if (connected && std::find(endpoints.begin(), endpoints.end(), connected) == endpoints.end())
				endpoints.push_back(connected);
		};
		track(registry.try_get<FixedJoint3D>(raw));
		track(registry.try_get<HingeJoint3D>(raw));
		track(registry.try_get<DistanceJoint3D>(raw));
		track(registry.try_get<BallSocketJoint3D>(raw));
		SetJointEndpoints(raw, std::move(endpoints));
		return anyChanged;
	}

	void Physics3DWorld::Impl::SyncJoints(Scene& scene)
	{
		auto& registry = scene.m_Registry;
		JointEntityToBodyUUIDs.clear();
		BodyUUIDToJointEntities.clear();
		std::unordered_set<entt::entity> jointEntities;
		for (entt::entity raw : registry.view<ID, Transform, FixedJoint3D>()) jointEntities.insert(raw);
		for (entt::entity raw : registry.view<ID, Transform, HingeJoint3D>()) jointEntities.insert(raw);
		for (entt::entity raw : registry.view<ID, Transform, DistanceJoint3D>()) jointEntities.insert(raw);
		for (entt::entity raw : registry.view<ID, Transform, BallSocketJoint3D>()) jointEntities.insert(raw);

		std::unordered_set<uint64_t> desiredUUIDs;
		bool anyChanged = false;
		for (entt::entity raw : jointEntities)
		{
			++Stats.ScannedEntities;
			desiredUUIDs.insert(uint64_t(registry.get<ID>(raw).id));
			anyChanged |= ReconcileJointsForEntity(scene, raw);
		}

		auto pruneMap = [&](std::unordered_map<uint64_t, JointRecord>& map) {
			for (auto it = map.begin(); it != map.end();)
			{
				if (!desiredUUIDs.contains(it->first))
				{
					if (it->second.Constraint) PhysicsSystem->RemoveConstraint(it->second.Constraint.GetPtr());
					it = map.erase(it);
					anyChanged = true;
				}
				else ++it;
			}
		};
		pruneMap(FixedJoints);
		pruneMap(HingeJoints);
		pruneMap(DistanceJoints);
		pruneMap(BallSocketJoints);

		if (anyChanged || DisabledPairsDirty)
			RefreshDisabledPairs();
	}

	bool Physics3DWorld::HasUnsignaledSourceChanges(const Scene& scene) const
	{
		const auto& registry = scene.m_Registry;
		if (!m_Impl->MeshSources.empty())
		{
			const auto colliders = registry.view<const MeshCollider3D>();
			if (colliders.size() != m_Impl->MeshSources.size())
				return true;
			const auto* meshStorage = registry.storage<MeshComponent>();
			if (m_Impl->MeshSourcesOrdered)
			{
				size_t index = 0;
				const auto* entries = m_Impl->MeshSources.data();
				for (auto [raw, collider] : colliders.each())
				{
					const auto& entry = entries[index++];
					if (raw != entry.first)
						return true;
					const MeshComponent* mesh = (!uint64_t(collider.MeshHandle) && meshStorage && meshStorage->contains(raw))
						? &meshStorage->get(raw) : nullptr;
					if (ReadMeshColliderSource(collider, mesh) != entry.second)
						return true;
				}
			}
			else
			{
				for (const auto& [cachedEntity, previous] : m_Impl->MeshSources)
				{
					if (!registry.valid(cachedEntity) || !colliders.contains(cachedEntity))
						return true;
					const auto& collider = colliders.get<const MeshCollider3D>(cachedEntity);
					const MeshComponent* mesh = (!uint64_t(collider.MeshHandle) && meshStorage && meshStorage->contains(cachedEntity))
						? &meshStorage->get(cachedEntity) : nullptr;
					if (ReadMeshColliderSource(collider, mesh) != previous)
						return true;
				}
			}
		}
		for (const auto& [raw, enabled] : m_Impl->ControllerEnabledStates)
		{
			if (!registry.valid(raw))
				return true;
			const auto* controller = registry.try_get<CharacterController3D>(raw);
			if (!controller || controller->Enabled != enabled)
				return true;
		}
		if (!m_Impl->NonStaticBodyUUIDs.empty())
		{
			const auto* rbStorage = registry.storage<Rigidbody3D>();
			for (uint64_t uuid : m_Impl->NonStaticBodyUUIDs)
			{
				auto it = m_Impl->Bodies.find(uuid);
				if (it == m_Impl->Bodies.end() || it->second.RawEntity == entt::null)
					continue;
				const entt::entity raw = it->second.RawEntity;
				if (!registry.valid(raw) || !rbStorage || !rbStorage->contains(raw))
					return true;
				if (ComputeRigidbodyConfigHash(rbStorage->get(raw)) != it->second.RigidbodyHash)
					return true;
			}
		}
		return false;
	}

	void Physics3DWorld::SyncScene(Scene& scene, bool forceFull)
	{
		const auto syncStart = std::chrono::steady_clock::now();
		auto& registry = scene.m_Registry;

		bool sceneFullResync = false;
		std::vector<entt::entity> dirtyEntities;
		std::vector<UUID> destroyedUUIDs;
		scene.ConsumePhysics3DDirty(sceneFullResync, dirtyEntities, destroyedUUIDs);

		bool needFull = forceFull || sceneFullResync || !m_Impl->HasCompletedInitialSync;
		const uint64_t importRev = AssetManager::Get().GetImportRevision();
		if (m_Impl->LastImportRevision != importRev)
		{
			std::vector<AssetHandle> changedAssets;
			if (!m_Impl->HasCompletedInitialSync
				|| !AssetManager::Get().CollectChangedImportHandlesSince(m_Impl->LastImportRevision, changedAssets))
			{
				m_Impl->BaseMeshShapeCache.clear();
				m_Impl->ScaledMeshShapeCache.clear();
				needFull = true;
			}
			else
			{
				for (AssetHandle handle : changedAssets)
				{
					const uint64_t rawHandle = static_cast<uint64_t>(handle);
                    for(auto raw:registry.view<Terrain,TerrainCollider>())
                        if(registry.get<Terrain>(raw).Data==handle) dirtyEntities.push_back(raw);
					m_Impl->EvictMeshShapesForHandle(rawHandle);
					if (auto it = m_Impl->MeshAssetToEntities.find(rawHandle); it != m_Impl->MeshAssetToEntities.end())
						dirtyEntities.insert(dirtyEntities.end(), it->second.begin(), it->second.end());
				}
			}
			m_Impl->LastImportRevision = importRev;
		}

		// Capture any escaped native writable references to MeshCollider3D / CharacterController3D.
		if (!needFull)
		{
			if (!m_Impl->MeshSources.empty())
			{
				const auto colliders = registry.view<const MeshCollider3D>();
				const auto meshes = registry.view<const MeshComponent>();
				if (colliders.size() != m_Impl->MeshSources.size())
				{
					needFull = true;
				}
				else
				{
					for (const auto& [cachedEntity, previous] : m_Impl->MeshSources)
					{
						if (!registry.valid(cachedEntity) || !colliders.contains(cachedEntity))
						{
							needFull = true;
							break;
						}
						const auto& collider = colliders.get<const MeshCollider3D>(cachedEntity);
						const auto* mesh = !uint64_t(collider.MeshHandle) && meshes.contains(cachedEntity)
							? &meshes.get<const MeshComponent>(cachedEntity) : nullptr;
						if (ReadMeshColliderSource(collider, mesh) != previous)
							dirtyEntities.push_back(cachedEntity);
					}
				}
			}
			for (const auto& [raw, enabled] : m_Impl->ControllerEnabledStates)
			{
				if (!registry.valid(raw))
				{
					needFull = true;
					break;
				}
				const auto* controller = registry.try_get<CharacterController3D>(raw);
				if (!controller || controller->Enabled != enabled)
					dirtyEntities.push_back(raw);
			}
			if (!needFull && !m_Impl->NonStaticBodyUUIDs.empty())
			{
				for (uint64_t uuid : m_Impl->NonStaticBodyUUIDs)
				{
					auto it = m_Impl->Bodies.find(uuid);
					if (it == m_Impl->Bodies.end() || it->second.RawEntity == entt::null)
						continue;
					const entt::entity raw = it->second.RawEntity;
					if (!registry.valid(raw))
					{
						destroyedUUIDs.push_back(UUID(uuid));
						continue;
					}
					const auto* rb = registry.try_get<Rigidbody3D>(raw);
					if (!rb || ComputeRigidbodyConfigHash(*rb) != it->second.RigidbodyHash)
					{
						dirtyEntities.push_back(raw);
					}
				}
			}
		}

		if (needFull)
		{
			++m_Impl->Stats.FullSyncs;
			m_Impl->MeshSources.clear();
			m_Impl->MeshSourceIndex.clear();
			m_Impl->MeshAssetToEntities.clear();
			m_Impl->EntityToMeshAsset.clear();
			for (auto [raw, collider] : registry.view<const MeshCollider3D>().each())
			{
				const auto src = ReadMeshColliderSource(collider, registry.try_get<MeshComponent>(raw));
				m_Impl->UpsertMeshSource(raw, src);
				m_Impl->SetEntityMeshAsset(raw, src.Handle);
			}
			m_Impl->MeshSourcesOrdered = true;
			m_Impl->ControllerEnabledStates.clear();
			m_Impl->ControllerSourceIndex.clear();
			for (const auto raw : registry.view<const CharacterController3D>())
				m_Impl->UpsertControllerSource(raw, registry.get<CharacterController3D>(raw).Enabled);

			const bool wasEmpty = m_Impl->Bodies.empty();
			Impl::PendingBodyBatch batch;
			batch.BatchMode = true;
			m_Impl->SyncBodies(scene, batch);
			m_Impl->FlushPendingBodyBatch(batch);
			m_Impl->SyncCharacters(scene);
			m_Impl->SyncJoints(scene);
			m_Impl->HasCompletedInitialSync = true;

			if ((wasEmpty && batch.AddedCount > 0) || batch.AddedCount >= 64)
			{
				const auto bpStart = std::chrono::steady_clock::now();
				m_Impl->PhysicsSystem->OptimizeBroadPhase();
				++m_Impl->Stats.BroadPhaseOptimizes;
				m_Impl->Stats.BroadPhaseOptimizeMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bpStart).count();
			}
		}
		else if (!dirtyEntities.empty() || !destroyedUUIDs.empty())
		{
			++m_Impl->Stats.IncrementalSyncs;
			std::unordered_set<uint64_t> changedBodyUUIDs;
			std::unordered_set<entt::entity> affectedEntities;
			std::unordered_set<entt::entity> affectedJointEntities;

			auto enqueueSubtreeColliders = [&](Entity root) {
				std::vector<UUID> stack;
				const auto& direct = scene.GetChildrenUUIDsRef(root);
				stack.insert(stack.end(), direct.begin(), direct.end());
				while (!stack.empty())
				{
					const UUID childUUID = stack.back();
					stack.pop_back();
					if (Entity child = scene.FindEntityByUUID(childUUID))
					{
						affectedEntities.insert(entt::entity(child));
						const auto& grand = scene.GetChildrenUUIDsByUUIDRef(childUUID);
						stack.insert(stack.end(), grand.begin(), grand.end());
					}
				}
			};

			// 1. Handle destroyed entities first
			for (UUID destroyedUUID : destroyedUUIDs)
			{
				const uint64_t uuid = static_cast<uint64_t>(destroyedUUID);
				if (auto bIt = m_Impl->Bodies.find(uuid); bIt != m_Impl->Bodies.end())
				{
					m_Impl->DestroyBody(uuid, bIt->second, scene);
					m_Impl->Bodies.erase(bIt);
					m_Impl->RemoveEntityContactsOnDestroy(uuid);
					changedBodyUUIDs.insert(uuid);
				}
				if (auto cIt = m_Impl->Characters.find(uuid); cIt != m_Impl->Characters.end())
				{
					if (!cIt->second.InnerBodyID.IsInvalid())
						m_Impl->BodyMetaMap.Erase(cIt->second.InnerBodyID.GetIndexAndSequenceNumber());
					m_Impl->Characters.erase(cIt);
					m_Impl->RemoveEntityContactsOnDestroy(uuid);
					changedBodyUUIDs.insert(uuid);
				}
				if (auto ownerIt = m_Impl->ChildToOwnerBody.find(uuid); ownerIt != m_Impl->ChildToOwnerBody.end())
				{
					if (Entity ownerEnt = scene.FindEntityByUUID(UUID(ownerIt->second)))
						affectedEntities.insert(entt::entity(ownerEnt));
					m_Impl->ChildToOwnerBody.erase(ownerIt);
				}
				auto removeJointByUUID = [&](std::unordered_map<uint64_t, Impl::JointRecord>& map) {
					if (auto jIt = map.find(uuid); jIt != map.end())
					{
						if (jIt->second.Constraint) m_Impl->PhysicsSystem->RemoveConstraint(jIt->second.Constraint.GetPtr());
						map.erase(jIt);
						m_Impl->DisabledPairsDirty = true;
					}
				};
				removeJointByUUID(m_Impl->FixedJoints);
				removeJointByUUID(m_Impl->HingeJoints);
				removeJointByUUID(m_Impl->DistanceJoints);
				removeJointByUUID(m_Impl->BallSocketJoints);
				if (auto revIt = m_Impl->BodyUUIDToJointEntities.find(uuid); revIt != m_Impl->BodyUUIDToJointEntities.end())
				{
					// Removing an owner also removes its links from every remote endpoint.
					const auto owners = revIt->second;
					for (entt::entity je : owners)
					{
						if (registry.valid(je))
							affectedJointEntities.insert(je);
						else
							m_Impl->SetJointEndpoints(je, {});
					}
				}
			}

			// Prune any invalid handles from source snapshots if entities were destroyed
			if (!destroyedUUIDs.empty())
			{
				for (size_t i = 0; i < m_Impl->MeshSources.size();)
				{
					const entt::entity e = m_Impl->MeshSources[i].first;
					if (!registry.valid(e) || !registry.all_of<MeshCollider3D>(e))
					{
						m_Impl->RemoveMeshSource(e);
						m_Impl->SetEntityMeshAsset(e, 0);
					}
					else ++i;
				}
				for (size_t i = 0; i < m_Impl->ControllerEnabledStates.size();)
				{
					const entt::entity e = m_Impl->ControllerEnabledStates[i].first;
					if (!registry.valid(e) || !registry.all_of<CharacterController3D>(e))
						m_Impl->RemoveControllerSource(e);
					else ++i;
				}
			}

			// 2. Expand dirty entities to owning rigidbody/controller and compound descendants
			for (entt::entity raw : dirtyEntities)
			{
				if (!registry.valid(raw))
					continue;
				affectedEntities.insert(raw);
				if (!registry.all_of<ID>(raw))
					continue;
				Entity entity(raw, &scene);
				const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
				if (auto ownerIt = m_Impl->ChildToOwnerBody.find(uuid); ownerIt != m_Impl->ChildToOwnerBody.end())
				{
					if (Entity oldOwner = scene.FindEntityByUUID(UUID(ownerIt->second)))
						affectedEntities.insert(entt::entity(oldOwner));
				}
				if (Entity newOwner = m_Impl->NearestPhysicsAncestor(scene, entity))
					affectedEntities.insert(entt::entity(newOwner));
				if (registry.any_of<Rigidbody3D, CharacterController3D>(raw)
					|| m_Impl->OwnerToChildren.contains(uuid)
					|| m_Impl->Characters.contains(uuid))
				{
					enqueueSubtreeColliders(entity);
				}
			}

			m_Impl->Stats.SyncedDirtyEntities += affectedEntities.size();

			// 3. Reconcile affected characters first (enabled controller takes precedence over Rigidbody3D)
			for (entt::entity raw : affectedEntities)
			{
				if (!registry.valid(raw)) continue;
				if (registry.all_of<CharacterController3D>(raw)
					|| (registry.all_of<ID>(raw) && m_Impl->Characters.contains(uint64_t(registry.get<ID>(raw).id))))
				{
					m_Impl->ReconcileCharacterEntity(scene, raw);
				}
			}

			// 4. Reconcile affected rigidbodies & implicit static colliders
			Impl::PendingBodyBatch batch;
			batch.BatchMode = (affectedEntities.size() >= 16);
			std::vector<Impl::ColliderDesc> descs;
			std::vector<Impl::CollectedShape> solidShapes;
			std::vector<Impl::CollectedShape> triggerShapes;
			std::vector<uint64_t> childScratch;
			for (entt::entity raw : affectedEntities)
			{
				if (!registry.valid(raw)) continue;
				if (m_Impl->ReconcileBodyEntity(scene, raw, batch, descs, solidShapes, triggerShapes, childScratch))
				{
					if (registry.all_of<ID>(raw))
						changedBodyUUIDs.insert(uint64_t(registry.get<ID>(raw).id));
				}
				m_Impl->SyncEntitySourceSnapshots(scene, raw);
				if (registry.any_of<FixedJoint3D, HingeJoint3D, DistanceJoint3D, BallSocketJoint3D>(raw)
					|| m_Impl->JointEntityToBodyUUIDs.contains(raw))
					affectedJointEntities.insert(raw);
			}
			m_Impl->FlushPendingBodyBatch(batch);

			// 5. Reconcile only joints owned by affected entities or referencing changed bodies
			for (uint64_t bodyUUID : changedBodyUUIDs)
			{
				if (auto revIt = m_Impl->BodyUUIDToJointEntities.find(bodyUUID); revIt != m_Impl->BodyUUIDToJointEntities.end())
				{
					for (entt::entity je : revIt->second)
						if (registry.valid(je))
							affectedJointEntities.insert(je);
				}
			}
			bool anyJointChanged = false;
			for (entt::entity je : affectedJointEntities)
				anyJointChanged |= m_Impl->ReconcileJointsForEntity(scene, je);
			if (anyJointChanged || m_Impl->DisabledPairsDirty)
				m_Impl->RefreshDisabledPairs();

			// Sporadic runtime additions rely on Jolt's incremental broadphase maintenance;
			// only run an explicit OptimizeBroadPhase if a large bulk chunk was added at once.
			if (batch.AddedCount >= 64)
			{
				const auto bpStart = std::chrono::steady_clock::now();
				m_Impl->PhysicsSystem->OptimizeBroadPhase();
				++m_Impl->Stats.BroadPhaseOptimizes;
				m_Impl->Stats.BroadPhaseOptimizeMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bpStart).count();
			}
		}

		m_Impl->Stats.LastSyncMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - syncStart).count();
	}

}
