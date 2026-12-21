#pragma once

// Private implementation header shared by the Physics3DWorld*.cpp translation units.
// Do not include from outside TomCat/Physics3D.

#include "TomCat/Physics3D/Physics3DWorld.h"

#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/MeshColliderAsset.h"
#include "TomCat/Math/Math.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/EmptyShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/euler_angles.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace TomCat {

	// Formerly an unnamed namespace; named so that the shared Impl definition refers to the same
	// types in every translation unit. The using-directive keeps unqualified lookup unchanged.
	namespace Physics3DInternal {

		namespace ObjectLayers {
			static constexpr JPH::ObjectLayer NON_MOVING = 0;
			static constexpr JPH::ObjectLayer MOVING = 1;
			static constexpr JPH::ObjectLayer NUM_LAYERS = 2;
		}

		namespace BroadPhaseLayers {
			static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
			static constexpr JPH::BroadPhaseLayer MOVING(1);
			static constexpr JPH::uint NUM_LAYERS = 2;
		}

		class ObjectLayerPairFilterImpl final : public JPH::ObjectLayerPairFilter
		{
		public:
			bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override
			{
				switch (a)
				{
				case ObjectLayers::NON_MOVING: return b == ObjectLayers::MOVING;
				case ObjectLayers::MOVING: return true;
				default: return false;
				}
			}
		};

		class BPLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface
		{
		public:
			JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }
			JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
			{
				return layer == ObjectLayers::NON_MOVING ? BroadPhaseLayers::NON_MOVING : BroadPhaseLayers::MOVING;
			}
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
			const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override
			{
				return layer == BroadPhaseLayers::NON_MOVING ? "NON_MOVING" : "MOVING";
			}
#endif
		};

		class ObjectVsBroadPhaseLayerFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter
		{
		public:
			bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override
			{
				switch (a)
				{
				case ObjectLayers::NON_MOVING: return b == BroadPhaseLayers::MOVING;
				case ObjectLayers::MOVING: return true;
				default: return false;
				}
			}
		};

		inline JPH::Vec3 ToJolt(const glm::vec3& v) { return JPH::Vec3(v.x, v.y, v.z); }
		inline JPH::RVec3 ToJoltR(const glm::vec3& v) { return JPH::RVec3(v.x, v.y, v.z); }
		inline glm::vec3 ToGlm(JPH::Vec3Arg v) { return { v.GetX(), v.GetY(), v.GetZ() }; }
		inline JPH::Quat ToJoltQuat(const glm::quat& q)
		{
			const glm::quat n = glm::normalize(q);
			return JPH::Quat(n.x, n.y, n.z, n.w);
		}
		inline JPH::Quat ToJoltQuat(const glm::vec3& eulerRadians)
		{
			return ToJoltQuat(glm::quat(eulerRadians));
		}
		inline glm::quat ToGlmQuat(JPH::QuatArg q)
		{
			return glm::normalize(glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ()));
		}

		inline bool IsFinite(const glm::vec3& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
		}

		inline uint64_t HashCombine(uint64_t seed, uint64_t value)
		{
			return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
		}

		inline uint64_t HashFloat(uint64_t seed, float value)
		{
			uint32_t bits = 0;
			const float normalized = (value == 0.0f) ? 0.0f : value;
			std::memcpy(&bits, &normalized, sizeof(bits));
			return HashCombine(seed, bits);
		}

		inline uint64_t HashVec3(uint64_t seed, const glm::vec3& v)
		{
			seed = HashFloat(seed, v.x);
			seed = HashFloat(seed, v.y);
			seed = HashFloat(seed, v.z);
			return seed;
		}

		inline uint64_t HashQuantized(uint64_t seed, float value, float scale = 1000.0f)
		{
			const int64_t q = static_cast<int64_t>(std::llround(static_cast<double>(value) * static_cast<double>(scale)));
			return HashCombine(seed, static_cast<uint64_t>(q));
		}

		inline uint64_t HashQuantizedVec3(uint64_t seed, const glm::vec3& v, float scale = 1000.0f)
		{
			seed = HashQuantized(seed, v.x, scale);
			seed = HashQuantized(seed, v.y, scale);
			seed = HashQuantized(seed, v.z, scale);
			return seed;
		}

		inline uint64_t MakeBodyPairKey(uint32_t a, uint32_t b)
		{
			if (a > b) std::swap(a, b);
			return (uint64_t(a) << 32) | uint64_t(b);
		}

		struct EntityPairKey
		{
			uint64_t A = 0;
			uint64_t B = 0;
			bool IsTrigger = false;

			static EntityPairKey Canonical(uint64_t a, uint64_t b, bool trigger)
			{
				if (a > b) std::swap(a, b);
				return { a, b, trigger };
			}
			bool operator==(const EntityPairKey& o) const = default;
		};

		struct EntityPairKeyHash
		{
			size_t operator()(const EntityPairKey& k) const noexcept
			{
				uint64_t h = HashCombine(k.A, k.B);
				return static_cast<size_t>(HashCombine(h, k.IsTrigger ? 1ULL : 0ULL));
			}
		};

		struct SubShapeMeta
		{
			uint16_t Layer = 0x0001;
			uint16_t Mask = 0xFFFF;
			bool IsTrigger = false;
			float Friction = 0.5f;
			float Restitution = 0.0f;
			uint8_t EntityLayer = 0;
			uint16_t QueryLayer = 0x0001;
		};

		struct CompoundMeta
		{
			JPH::RefConst<JPH::CompoundShape> Compound;
			std::vector<SubShapeMeta> SubShapes;
		};

		struct BodyMeta
		{
			uint32_t RawID = 0xFFFFFFFFu;
			uint64_t EntityUUID = 0;
			uint16_t Layer = 0x0001;
			uint16_t Mask = 0xFFFF;
			bool IsTrigger = false;
			bool HasAnySolid = true;
			bool IsCharacterInner = false;
			float Friction = 0.5f;
			float Restitution = 0.0f;
			std::shared_ptr<const CompoundMeta> CompoundData;
			uint64_t ControllerOwner = 0;
			uint8_t EntityLayer = 0;
			uint16_t EntityLayerMask = 0x0001;
			uint16_t QueryLayer = 0x0001;

			uint64_t CollisionOwner() const { return ControllerOwner ? ControllerOwner : EntityUUID; }
		};

		class BodyMetaTable
		{
		public:
			const BodyMeta* Find(uint32_t rawID) const noexcept
			{
				if (rawID == 0xFFFFFFFFu)
					return nullptr;
				const uint32_t idx = rawID & JPH::BodyID::cMaxBodyIndex;
				if (idx < m_Slots.size() && m_Slots[idx].RawID == rawID)
					return &m_Slots[idx];
				return nullptr;
			}

			void Insert(uint32_t rawID, BodyMeta meta)
			{
				const uint32_t idx = rawID & JPH::BodyID::cMaxBodyIndex;
				if (idx >= m_Slots.size())
					m_Slots.resize(static_cast<size_t>(idx) + 1);
				meta.RawID = rawID;
				m_Slots[idx] = std::move(meta);
				MarkDirtyIndex(idx);
			}

			void Erase(uint32_t rawID)
			{
				const uint32_t idx = rawID & JPH::BodyID::cMaxBodyIndex;
				if (idx < m_Slots.size() && m_Slots[idx].RawID == rawID)
				{
					m_Slots[idx] = BodyMeta{};
					MarkDirtyIndex(idx);
				}
			}

			void Clear()
			{
				m_Slots.clear();
				m_DirtyIndices.clear();
				m_DirtyMarks.clear();
				m_FullCopyRequired = true;
				m_Dirty = true;
			}

			bool IsDirty() const noexcept { return m_Dirty; }

			// Patch only changed slots into snapshot; returns true if anything was copied.
			bool SyncSnapshotTo(BodyMetaTable& dst)
			{
				if (!m_Dirty)
					return false;
				if (m_FullCopyRequired || dst.m_Slots.size() > m_Slots.size())
				{
					dst.m_Slots = m_Slots;
					m_FullCopyRequired = false;
				}
				else
				{
					if (dst.m_Slots.size() < m_Slots.size())
						dst.m_Slots.resize(m_Slots.size());
					for (uint32_t idx : m_DirtyIndices)
					{
						if (idx < m_Slots.size())
							dst.m_Slots[idx] = m_Slots[idx];
					}
				}
				for (uint32_t idx : m_DirtyIndices)
				{
					if (idx < m_DirtyMarks.size())
						m_DirtyMarks[idx] = 0;
				}
				m_DirtyIndices.clear();
				m_Dirty = false;
				return true;
			}

		private:
			void MarkDirtyIndex(uint32_t idx)
			{
				m_Dirty = true;
				if (m_FullCopyRequired)
					return;
				if (idx >= m_DirtyMarks.size())
					m_DirtyMarks.resize(static_cast<size_t>(idx) + 1, 0);
				if (!m_DirtyMarks[idx])
				{
					m_DirtyMarks[idx] = 1;
					m_DirtyIndices.push_back(idx);
				}
			}

			std::vector<BodyMeta> m_Slots;
			std::vector<uint32_t> m_DirtyIndices;
			std::vector<uint8_t> m_DirtyMarks;
			bool m_Dirty = false;
			bool m_FullCopyRequired = true;
		};

		inline SubShapeMeta ResolveSubShapeMeta(const BodyMeta& meta, const JPH::SubShapeID& subShapeID)
		{
			if (meta.CompoundData && meta.CompoundData->Compound && !meta.CompoundData->SubShapes.empty()
				&& meta.CompoundData->Compound->IsSubShapeIDValid(subShapeID))
			{
				JPH::SubShapeID remainder;
				const uint32_t idx = meta.CompoundData->Compound->GetSubShapeIndexFromID(subShapeID, remainder);
				if (idx < meta.CompoundData->SubShapes.size())
					return meta.CompoundData->SubShapes[idx];
			}
			return { meta.Layer, meta.Mask, meta.IsTrigger, meta.Friction, meta.Restitution, meta.EntityLayer, meta.QueryLayer };
		}

		struct MeshColliderSource
		{
			uint64_t Handle;
			int32_t Primitive;
			bool Enabled;
			bool Convex;
			bool operator==(const MeshColliderSource&) const = default;
		};

		inline MeshColliderSource ReadMeshColliderSource(const MeshCollider3D& collider, const MeshComponent* mesh)
		{
			const bool useRenderer = !uint64_t(collider.MeshHandle) && mesh;
			return { useRenderer ? uint64_t(mesh->MeshHandle) : uint64_t(collider.MeshHandle),
				useRenderer && !uint64_t(mesh->MeshHandle) ? mesh->PrimitiveType : 0, collider.Enabled, collider.Convex };
		}

		struct BaseMeshShapeKey
		{
			uint64_t Handle = 0;
			int32_t Primitive = 0;
			uint64_t Revision = 0;
			bool Convex = false;
			int32_t DensityMilli = 1000;
			bool operator==(const BaseMeshShapeKey& o) const = default;
		};

		struct BaseMeshShapeKeyHash
		{
			size_t operator()(const BaseMeshShapeKey& k) const noexcept
			{
				uint64_t h = HashCombine(k.Handle, static_cast<uint64_t>(k.Primitive));
				h = HashCombine(h, k.Revision);
				h = HashCombine(h, k.Convex ? 1ULL : 0ULL);
				h = HashCombine(h, static_cast<uint64_t>(static_cast<uint32_t>(k.DensityMilli)));
				return static_cast<size_t>(h);
			}
		};

		struct MeshShapeCacheKey
		{
			uint64_t Handle = 0;
			int32_t Primitive = 0;
			uint64_t Revision = 0;
			bool Convex = false;
			int32_t DensityMilli = 1000;
			int32_t ScaleX = 1000;
			int32_t ScaleY = 1000;
			int32_t ScaleZ = 1000;
			bool operator==(const MeshShapeCacheKey& o) const = default;
		};

		struct MeshShapeCacheKeyHash
		{
			size_t operator()(const MeshShapeCacheKey& k) const noexcept
			{
				uint64_t h = HashCombine(k.Handle, static_cast<uint64_t>(k.Primitive));
				h = HashCombine(h, k.Revision);
				h = HashCombine(h, k.Convex ? 1ULL : 0ULL);
				h = HashCombine(h, static_cast<uint64_t>(static_cast<uint32_t>(k.DensityMilli)));
				h = HashCombine(h, static_cast<uint64_t>(static_cast<uint32_t>(k.ScaleX)));
				h = HashCombine(h, static_cast<uint64_t>(static_cast<uint32_t>(k.ScaleY)));
				h = HashCombine(h, static_cast<uint64_t>(static_cast<uint32_t>(k.ScaleZ)));
				return static_cast<size_t>(h);
			}
		};

		inline JPH::Quat CapsuleAxisRotation(int32_t direction)
		{
			if (direction == 0)
				return JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), -glm::half_pi<float>());
			if (direction == 2)
				return JPH::Quat::sRotation(JPH::Vec3::sAxisX(), glm::half_pi<float>());
			return JPH::Quat::sIdentity();
		}

		inline JPH::RefConst<JPH::Shape> MakeCapsuleShape(float radius, float height, int32_t direction)
		{
			const float r = std::max(0.01f, radius);
			const float halfCyl = std::max(0.0f, height * 0.5f - r);
			JPH::RefConst<JPH::Shape> base;
			if (halfCyl <= 1.0e-4f)
				base = new JPH::SphereShape(r);
			else
				base = new JPH::CapsuleShape(halfCyl, r);
			if (direction == 1)
				return base;
			JPH::RotatedTranslatedShapeSettings rot(JPH::Vec3::sZero(), CapsuleAxisRotation(direction), base);
			auto res = rot.Create();
			return res.IsValid() ? res.Get() : base;
		}

		inline JPH::EAllowedDOFs BuildAllowedDOFs(const Rigidbody3D& rb)
		{
			uint8_t dofs = 0;
			if (!rb.FreezePositionX) dofs |= static_cast<uint8_t>(JPH::EAllowedDOFs::TranslationX);
			if (!rb.FreezePositionY) dofs |= static_cast<uint8_t>(JPH::EAllowedDOFs::TranslationY);
			if (!rb.FreezePositionZ) dofs |= static_cast<uint8_t>(JPH::EAllowedDOFs::TranslationZ);
			if (!rb.FreezeRotationX) dofs |= static_cast<uint8_t>(JPH::EAllowedDOFs::RotationX);
			if (!rb.FreezeRotationY) dofs |= static_cast<uint8_t>(JPH::EAllowedDOFs::RotationY);
			if (!rb.FreezeRotationZ) dofs |= static_cast<uint8_t>(JPH::EAllowedDOFs::RotationZ);
			return dofs == 0 ? JPH::EAllowedDOFs::None : static_cast<JPH::EAllowedDOFs>(dofs);
		}

		inline uint64_t ComputeRigidbodyConfigHash(const Rigidbody3D& rb)
		{
			uint64_t h = 0x517cc1b727220a95ULL;
			h = HashCombine(h, rb.Enabled ? 1ULL : 0ULL);
			h = HashCombine(h, static_cast<uint64_t>(rb.Type));
			h = HashFloat(h, rb.Mass);
			h = HashFloat(h, rb.LinearDamping);
			h = HashFloat(h, rb.AngularDamping);
			h = HashFloat(h, rb.GravityScale);
			h = HashCombine(h, rb.AllowSleep ? 1ULL : 0ULL);
			h = HashCombine(h, static_cast<uint64_t>(rb.CollisionDetection));
			h = HashCombine(h, static_cast<uint64_t>(BuildAllowedDOFs(rb)));
			return h;
		}

		inline bool LayersMatch(uint16_t layerA, uint16_t maskA, uint16_t layerB, uint16_t maskB)
		{
			return ((layerA & maskB) != 0) && ((layerB & maskA) != 0);
		}

		inline uint8_t ResolveEntityLayer(Entity entity)
		{
			if (!entity || !entity.HasComponent<EntityMetadata>())
				return 0;
			const uint8_t layer = entity.ReadComponent<EntityMetadata>().Layer;
			return layer < 16 ? layer : uint8_t(0);
		}

		inline uint16_t ResolveQueryLayerBit(uint8_t entityLayer, uint16_t componentLayer)
		{
			if (entityLayer > 0 && entityLayer < 16)
				return static_cast<uint16_t>(uint16_t(1u) << entityLayer);
			return componentLayer ? componentLayer : uint16_t(0x0001);
		}

		inline bool CanEntityLayersCollide(const std::array<uint16_t, 16>& masks, uint8_t layerA, uint8_t layerB)
		{
			if (layerA >= 16 || layerB >= 16)
				return false;
			return ((masks[layerA] & (uint16_t(1u) << layerB)) != 0)
				&& ((masks[layerB] & (uint16_t(1u) << layerA)) != 0);
		}

		inline bool CanEntityLayerCollideWithMask(const std::array<uint16_t, 16>& masks, uint8_t layerA, uint16_t entityLayerMaskB)
		{
			if (layerA >= 16)
				return false;
			for (uint8_t layerB = 0; layerB < 16; ++layerB)
			{
				if ((entityLayerMaskB & (uint16_t(1u) << layerB)) != 0
					&& CanEntityLayersCollide(masks, layerA, layerB))
					return true;
			}
			return false;
		}

	} // namespace Physics3DInternal

	using namespace Physics3DInternal;

	struct Physics3DWorld::Impl
	{
		struct KinematicMotion
		{
			std::optional<glm::vec3> PositionTarget;
			std::optional<glm::quat> RotationTarget;
			glm::vec3 LinearAfterTarget{0};
			glm::vec3 AngularAfterTarget{0};
		};

		struct BodyRecord
		{
			JPH::BodyID BodyID;
			JPH::BodyID SensorBodyID;
			uint64_t DefinitionHash = 0;
			uint64_t PoseHash = 0;
			Rigidbody3D::BodyType MotionType = Rigidbody3D::BodyType::Static;
			bool ExplicitRigidbody = false;
			bool IsTrigger = false;
			bool AllDOFsFrozen = false;
			uint16_t Layer = 0x0001;
			uint16_t Mask = 0xFFFF;
			glm::vec3 PrevPos{ 0.0f };
			glm::quat PrevRot{ 1.0f, 0.0f, 0.0f, 0.0f };
			glm::vec3 CurrPos{ 0.0f };
			glm::quat CurrRot{ 1.0f, 0.0f, 0.0f, 0.0f };
			KinematicMotion Kinematic;
			bool WasActiveBeforeStep = true;
			size_t NonStaticIndex = ~size_t(0);
			ekit::Entity RawEntity = ekit::Entity::Null;
			uint64_t RigidbodyHash = 0;

			bool HasKinematicTarget() const
			{
				return MotionType == Rigidbody3D::BodyType::Kinematic && (Kinematic.PositionTarget || Kinematic.RotationTarget);
			}
		};

		struct CharacterRecord
		{
			JPH::Ref<JPH::CharacterVirtual> Character;
			JPH::BodyID InnerBodyID;
			uint64_t DefinitionHash = 0;
			uint64_t PoseHash = 0;
			uint16_t Layer = 0x0001;
			uint16_t Mask = 0xFFFF;
			uint8_t EntityLayer = 0;
			glm::vec3 Offset{ 0.0f };
			float SlopeLimit = 45.0f;
			float StepOffset = 0.35f;
			float StickToFloorDistance = 0.2f;
			float PushForce = 100.0f;
			glm::vec3 PendingDisplacement{ 0.0f };
			bool HasPendingDisplacement = false;
			bool MovedThisStep = false;
			glm::vec3 PrevPos{ 0.0f };
			glm::quat PrevRot{ 1.0f, 0.0f, 0.0f, 0.0f };
			glm::vec3 CurrPos{ 0.0f };
			glm::quat CurrRot{ 1.0f, 0.0f, 0.0f, 0.0f };
		};

		struct JointRecord
		{
			JPH::Ref<JPH::Constraint> Constraint;
			uint64_t DefinitionHash = 0;
			uint64_t DisabledPairKey = 0;
			bool DisablesCollision = false;
			uint64_t ConnectedUUID = 0;
		};

		struct RawContactEvent
		{
			enum class Kind : uint8_t { Added, Persisted, Removed };
			Kind EventKind = Kind::Added;
			bool IsTrigger = false;
			uint32_t BodyA = 0;
			uint32_t BodyB = 0;
			uint64_t SubShapePairKey = 0;
			glm::vec3 Point{ 0.0f };
			glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
			glm::vec3 RelativeVelocity{ 0.0f };
			float Impulse = 0.0f;
		};

		class ContactListenerImpl final : public JPH::ContactListener
		{
		public:
			explicit ContactListenerImpl(Impl& owner) : m_Owner(owner) {}

			JPH::ValidateResult OnContactValidate(const JPH::Body& body1, const JPH::Body& body2,
				JPH::RVec3Arg, const JPH::CollideShapeResult& collisionResult) override
			{
				const uint32_t id1 = body1.GetID().GetIndexAndSequenceNumber();
				const uint32_t id2 = body2.GetID().GetIndexAndSequenceNumber();
				if (m_Owner.StepDisabledPairs.contains(MakeBodyPairKey(id1, id2)))
					return JPH::ValidateResult::RejectAllContactsForThisBodyPair;

				const BodyMeta* m1 = m_Owner.StepBodyMeta.Find(id1);
				const BodyMeta* m2 = m_Owner.StepBodyMeta.Find(id2);
				if (m1 && m2)
				{
					if (m1->CollisionOwner() == m2->CollisionOwner())
						return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
					const bool hasCompound = (m1->CompoundData != nullptr) || (m2->CompoundData != nullptr);
					const SubShapeMeta sub1 = ResolveSubShapeMeta(*m1, collisionResult.mSubShapeID1);
					const SubShapeMeta sub2 = ResolveSubShapeMeta(*m2, collisionResult.mSubShapeID2);
					if (!LayersMatch(sub1.Layer, sub1.Mask, sub2.Layer, sub2.Mask)
						|| !CanEntityLayersCollide(m_Owner.Settings.LayerCollisionMasks, sub1.EntityLayer, sub2.EntityLayer))
					{
						return hasCompound
							? JPH::ValidateResult::RejectContact
							: JPH::ValidateResult::RejectAllContactsForThisBodyPair;
					}
					if (hasCompound)
						return JPH::ValidateResult::AcceptContact;
				}
				return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
			}

			void OnContactAdded(const JPH::Body& body1, const JPH::Body& body2,
				const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override
			{
				Push(RawContactEvent::Kind::Added, body1, body2, manifold, settings);
			}

			void OnContactPersisted(const JPH::Body& body1, const JPH::Body& body2,
				const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override
			{
				Push(RawContactEvent::Kind::Persisted, body1, body2, manifold, settings);
			}

			void OnContactRemoved(const JPH::SubShapeIDPair& pair) override
			{
				RawContactEvent ev;
				ev.EventKind = RawContactEvent::Kind::Removed;
				ev.BodyA = pair.GetBody1ID().GetIndexAndSequenceNumber();
				ev.BodyB = pair.GetBody2ID().GetIndexAndSequenceNumber();
				ev.SubShapePairKey = HashCombine(
					MakeBodyPairKey(ev.BodyA, ev.BodyB),
					HashCombine(pair.GetSubShapeID1().GetValue(), pair.GetSubShapeID2().GetValue()));
				std::lock_guard<std::mutex> lock(m_Owner.RawEventMutex);
				m_Owner.RawEvents.push_back(ev);
			}

		private:
			void Push(RawContactEvent::Kind kind, const JPH::Body& body1, const JPH::Body& body2,
				const JPH::ContactManifold& manifold, JPH::ContactSettings& settings)
			{
				RawContactEvent ev;
				ev.EventKind = kind;
				ev.BodyA = body1.GetID().GetIndexAndSequenceNumber();
				ev.BodyB = body2.GetID().GetIndexAndSequenceNumber();
				bool isTrigger = body1.IsSensor() || body2.IsSensor();
				const BodyMeta* m1 = m_Owner.StepBodyMeta.Find(ev.BodyA);
				const BodyMeta* m2 = m_Owner.StepBodyMeta.Find(ev.BodyB);
				if (m1 && m2)
				{
					const SubShapeMeta sub1 = ResolveSubShapeMeta(*m1, manifold.mSubShapeID1);
					const SubShapeMeta sub2 = ResolveSubShapeMeta(*m2, manifold.mSubShapeID2);
					isTrigger = isTrigger || sub1.IsTrigger || sub2.IsTrigger;
					// Match Jolt's default combination rules, using the actual contacting leaves.
					const float f1 = m1->IsCharacterInner ? body1.GetFriction() : sub1.Friction;
					const float f2 = m2->IsCharacterInner ? body2.GetFriction() : sub2.Friction;
					const float r1 = m1->IsCharacterInner ? body1.GetRestitution() : sub1.Restitution;
					const float r2 = m2->IsCharacterInner ? body2.GetRestitution() : sub2.Restitution;
					settings.mCombinedFriction = std::sqrt(f1 * f2);
					settings.mCombinedRestitution = std::max(r1, r2);
				}
				if (isTrigger)
					settings.mIsSensor = true;
				ev.IsTrigger = isTrigger;
				ev.SubShapePairKey = HashCombine(
					MakeBodyPairKey(ev.BodyA, ev.BodyB),
					HashCombine(manifold.mSubShapeID1.GetValue(), manifold.mSubShapeID2.GetValue()));
				ev.Normal = ToGlm(manifold.mWorldSpaceNormal);
				if (!manifold.mRelativeContactPointsOn1.empty())
					ev.Point = ToGlm(manifold.GetWorldSpaceContactPointOn1(0));
				else
					ev.Point = ToGlm(manifold.mBaseOffset);
				ev.RelativeVelocity = ToGlm(body1.GetLinearVelocity() - body2.GetLinearVelocity());
				ev.Impulse = std::max(0.0f, glm::dot(ev.RelativeVelocity, ev.Normal));
				std::lock_guard<std::mutex> lock(m_Owner.RawEventMutex);
				m_Owner.RawEvents.push_back(ev);
			}

			Impl& m_Owner;
		};

		class QueryBodyFilter final : public JPH::BodyFilter
		{
		public:
			QueryBodyFilter(const BodyMetaTable& meta,
				uint16_t layerMask, bool includeTriggers, uint32_t ignoreBodyRaw = 0xFFFFFFFFu)
				: m_Meta(meta), m_LayerMask(layerMask), m_IncludeTriggers(includeTriggers), m_IgnoreBodyRaw(ignoreBodyRaw) {}

			bool ShouldCollide(const JPH::BodyID& bodyID) const override
			{
				const uint32_t raw = bodyID.GetIndexAndSequenceNumber();
				if (raw == m_IgnoreBodyRaw)
					return false;
				const BodyMeta* meta = m_Meta.Find(raw);
				if (!meta)
					return false;
				if (!m_IncludeTriggers && !meta->HasAnySolid)
					return false;
				return (meta->QueryLayer & m_LayerMask) != 0;
			}

			bool ShouldCollideLocked(const JPH::Body& body) const override
			{
				return ShouldCollide(body.GetID());
			}

		private:
			const BodyMetaTable& m_Meta;
			uint16_t m_LayerMask;
			bool m_IncludeTriggers;
			uint32_t m_IgnoreBodyRaw;
		};

		class QueryShapeFilter final : public JPH::ShapeFilter
		{
		public:
			QueryShapeFilter(const BodyMetaTable& meta,
				uint16_t layerMask, bool includeTriggers)
				: m_Meta(meta), m_LayerMask(layerMask), m_IncludeTriggers(includeTriggers) {}

			bool ShouldCollide(const JPH::Shape* inShape2, const JPH::SubShapeID& inSubShapeIDOfShape2) const override
			{
				if (inShape2 && inShape2->GetType() == JPH::EShapeType::Compound)
					return true;
				const BodyMeta* meta = m_Meta.Find(mBodyID2.GetIndexAndSequenceNumber());
				if (!meta)
					return false;
				if (!meta->CompoundData)
					return true; // Non-compound bodies were already fully validated by QueryBodyFilter.
				const SubShapeMeta sub = ResolveSubShapeMeta(*meta, inSubShapeIDOfShape2);
				if (!m_IncludeTriggers && sub.IsTrigger)
					return false;
				return (sub.QueryLayer & m_LayerMask) != 0;
			}

			bool ShouldCollide(const JPH::Shape*, const JPH::SubShapeID&,
				const JPH::Shape* inShape2, const JPH::SubShapeID& inSubShapeIDOfShape2) const override
			{
				return ShouldCollide(inShape2, inSubShapeIDOfShape2);
			}

		private:
			const BodyMetaTable& m_Meta;
			uint16_t m_LayerMask;
			bool m_IncludeTriggers;
		};

		class CharacterBodyFilter final : public JPH::BodyFilter
		{
		public:
			CharacterBodyFilter(const BodyMetaTable& meta,
				const std::array<uint16_t, 16>& layerMasks,
				uint64_t selfEntityUUID, uint16_t selfLayer, uint16_t selfMask,
				uint8_t selfEntityLayer, uint32_t innerBodyRaw)
				: m_Meta(meta), m_LayerMasks(layerMasks), m_SelfUUID(selfEntityUUID),
				m_Layer(selfLayer), m_Mask(selfMask), m_EntityLayer(selfEntityLayer), m_InnerRaw(innerBodyRaw) {}

			bool ShouldCollide(const JPH::BodyID& bodyID) const override
			{
				const uint32_t raw = bodyID.GetIndexAndSequenceNumber();
				if (raw == m_InnerRaw)
					return false;
				const BodyMeta* meta = m_Meta.Find(raw);
				if (!meta)
					return true;
				if (meta->CollisionOwner() == m_SelfUUID)
					return false;
				if (!meta->HasAnySolid)
					return false; // Triggers do not physically block character movement
				return LayersMatch(m_Layer, m_Mask, meta->Layer, meta->Mask)
					&& CanEntityLayerCollideWithMask(m_LayerMasks, m_EntityLayer, meta->EntityLayerMask);
			}

			bool ShouldCollideLocked(const JPH::Body& body) const override
			{
				return ShouldCollide(body.GetID());
			}

		private:
			const BodyMetaTable& m_Meta;
			const std::array<uint16_t, 16>& m_LayerMasks;
			uint64_t m_SelfUUID;
			uint16_t m_Layer;
			uint16_t m_Mask;
			uint8_t m_EntityLayer;
			uint32_t m_InnerRaw;
		};

		class CharacterShapeFilter final : public JPH::ShapeFilter
		{
		public:
			CharacterShapeFilter(const BodyMetaTable& meta,
				const std::array<uint16_t, 16>& layerMasks,
				uint16_t selfLayer, uint16_t selfMask, uint8_t selfEntityLayer)
				: m_Meta(meta), m_LayerMasks(layerMasks), m_Layer(selfLayer), m_Mask(selfMask), m_EntityLayer(selfEntityLayer) {}

			bool ShouldCollide(const JPH::Shape* inShape2, const JPH::SubShapeID& inSubShapeIDOfShape2) const override
			{
				if (inShape2 && inShape2->GetType() == JPH::EShapeType::Compound)
					return true;
				const BodyMeta* meta = m_Meta.Find(mBodyID2.GetIndexAndSequenceNumber());
				if (!meta)
					return true;
				if (!meta->CompoundData)
					return true; // Already validated by CharacterBodyFilter.
				const SubShapeMeta sub = ResolveSubShapeMeta(*meta, inSubShapeIDOfShape2);
				if (sub.IsTrigger)
					return false;
				return LayersMatch(m_Layer, m_Mask, sub.Layer, sub.Mask)
					&& CanEntityLayersCollide(m_LayerMasks, m_EntityLayer, sub.EntityLayer);
			}

			bool ShouldCollide(const JPH::Shape*, const JPH::SubShapeID&,
				const JPH::Shape* inShape2, const JPH::SubShapeID& inSubShapeIDOfShape2) const override
			{
				return ShouldCollide(inShape2, inSubShapeIDOfShape2);
			}

		private:
			const BodyMetaTable& m_Meta;
			const std::array<uint16_t, 16>& m_LayerMasks;
			uint16_t m_Layer;
			uint16_t m_Mask;
			uint8_t m_EntityLayer;
		};

		Physics3DSettings Settings;
		BPLayerInterfaceImpl BroadPhaseLayerInterface;
		ObjectVsBroadPhaseLayerFilterImpl ObjectVsBroadPhaseFilter;
		ObjectLayerPairFilterImpl ObjectLayerPairFilter;
		std::unique_ptr<JPH::TempAllocator> TempAllocator;
		std::unique_ptr<JPH::JobSystem> JobSystem;
		std::unique_ptr<JPH::PhysicsSystem> PhysicsSystem;
		std::unique_ptr<ContactListenerImpl> ContactListener;

		std::unordered_map<uint64_t, BodyRecord> Bodies;
		std::vector<std::pair<ekit::Entity, MeshColliderSource>> MeshSources;
		std::vector<std::pair<ekit::Entity, bool>> ControllerEnabledStates;
		std::vector<UUID> FollowingStaticBodies;
		std::unordered_map<uint64_t, CharacterRecord> Characters;
		struct PoseWrite
		{
			Entity Target;
			glm::vec3 Position;
			glm::quat Rotation;
			uint64_t* PoseHash;
			size_t Depth;
		};
		std::vector<PoseWrite> PoseWrites;

		static bool ApplyPose(Scene& scene, Entity entity, const glm::vec3& position,
			const glm::quat& rotation, uint64_t& poseHash);

		void DriveKinematicTarget(BodyRecord& body, float dt);

		void SyncSensorVelocity(const BodyRecord& body);

		void RefreshKinematicDrive(BodyRecord& body);

		void RestoreIndependentDescendants(Scene& scene, Entity parent);

		void ApplyImmediatePose(Scene& scene, UUID id, const glm::vec3& position, const glm::quat& rotation, uint64_t& poseHash);

		void QueuePose(Scene& scene, uint64_t uuid, const glm::vec3& position,
			const glm::quat& rotation, uint64_t& poseHash);

		std::unordered_map<uint64_t, JointRecord> FixedJoints;
		std::unordered_map<uint64_t, JointRecord> HingeJoints;
		std::unordered_map<uint64_t, JointRecord> DistanceJoints;
		std::unordered_map<uint64_t, JointRecord> BallSocketJoints;

		BodyMetaTable BodyMetaMap;
		BodyMetaTable StepBodyMeta;
		std::unordered_set<uint64_t> DisabledPairs;
		std::unordered_set<uint64_t> StepDisabledPairs;
		bool DisabledPairsDirty = true;

		std::vector<uint64_t> NonStaticBodyUUIDs;
		std::unordered_set<uint64_t> FollowingStaticSet;
		std::unordered_map<uint64_t, uint64_t> ChildToOwnerBody;
		std::unordered_map<uint64_t, std::vector<uint64_t>> OwnerToChildren;
		std::unordered_map<uint64_t, std::unordered_set<ekit::Entity>> MeshAssetToEntities;
		std::unordered_map<ekit::Entity, uint64_t> EntityToMeshAsset;
		std::unordered_map<uint64_t, std::unordered_set<ekit::Entity>> BodyUUIDToJointEntities;
		std::unordered_map<ekit::Entity, std::vector<uint64_t>> JointEntityToBodyUUIDs;
		std::unordered_map<ekit::Entity, size_t> MeshSourceIndex;
		std::unordered_map<ekit::Entity, size_t> ControllerSourceIndex;
		bool MeshSourcesOrdered = false;

		std::mutex RawEventMutex;
		std::vector<RawContactEvent> RawEvents;
		struct ActiveContactInfo
		{
			EntityPairKey Pair;
			Collision3D Data;
		};
		std::unordered_map<uint64_t, ActiveContactInfo> ActiveSubShapeContacts;
		std::unordered_map<EntityPairKey, Collision3D, EntityPairKeyHash> ActiveEntityPairs;
		PendingEvents Pending;

		std::unordered_map<BaseMeshShapeKey, JPH::RefConst<JPH::Shape>, BaseMeshShapeKeyHash> BaseMeshShapeCache;
		std::unordered_map<MeshShapeCacheKey, JPH::RefConst<JPH::Shape>, MeshShapeCacheKeyHash> ScaledMeshShapeCache;
		struct PreparationJob {
            BaseMeshShapeKey Key{};
            std::future<DecodedMeshLoadResult> Decoding;
            std::shared_ptr<MeshArtifact> Mesh;
            std::future<JPH::RefConst<JPH::Shape>> Cooking;
        };
        std::optional<PreparationJob> Preparing;
        uint64_t LastImportRevision = ~uint64_t(0);
		float DefaultFixedTimestep = 1.0f / 60.0f;
		bool HasCompletedInitialSync = false;
		mutable Physics3DStats Stats;
		// Capacities the running world actually uses, resolved from the
		// requested settings against the platform defaults and backend limits.
		Physics3DCapacity Capacity;

		// Reports a body that could not be created because the world capacity
		// is exhausted. The first failure and every hundredth one are logged so
		// the limit stays visible without flooding the production log.
		void ReportBodyCreateFailure(const char* path);

		void RegisterNonStaticBody(uint64_t uuid, BodyRecord& rec);

		void UnregisterNonStaticBody(uint64_t uuid, BodyRecord& rec);

		void SetFollowingStatic(uint64_t uuid, bool following);

		void SetOwnerChildren(uint64_t ownerUUID, const std::vector<uint64_t>& children);

		void SetEntityMeshAsset(ekit::Entity raw, uint64_t handle);

		void SetJointEndpoints(ekit::Entity jointEntity, std::vector<uint64_t> endpoints);

		void UpsertMeshSource(ekit::Entity raw, const MeshColliderSource& src);

		void RemoveMeshSource(ekit::Entity raw);

		void UpsertControllerSource(ekit::Entity raw, bool enabled);

		void RemoveControllerSource(ekit::Entity raw);

		explicit Impl(const Physics3DSettings& settings);

		~Impl();

		void ClearAllJoints();

		void RefreshDisabledPairs();

		MeshShapeCacheKey ResolveMeshKey(Entity entity, const MeshCollider3D& collider,
			const glm::vec3& worldScale, bool forceConvex) const;

		void EvictMeshShapesForHandle(uint64_t handle);

		JPH::RefConst<JPH::Shape> BuildMeshShapeFromKey(const MeshShapeCacheKey& key,
			const glm::vec3& worldScale, float density);

		struct ColliderDesc
		{
			enum class Kind : uint8_t { Box, Sphere, Capsule, Mesh, ColliderAssetMesh };
			Kind ShapeKind = Kind::Box;
			glm::vec3 LocalPos{ 0.0f };
			glm::quat LocalRot{ 1.0f, 0.0f, 0.0f, 0.0f };
			glm::vec3 VecParam{ 0.5f }; // Box half extents or Mesh worldScale
			float FloatA = 0.5f;        // Sphere/Capsule radius
			float FloatB = 2.0f;        // Capsule height
			int32_t IntParam = 1;       // Capsule direction
			MeshShapeCacheKey MeshKey{};
			AssetHandle ColliderAssetHandle{ 0 };
			AssetHandle ColliderSourceMesh{ 0 };
			MeshColliderShapeDesc AssetShape{};
			bool IsTrigger = false;
			uint16_t Layer = 0x0001;
			uint16_t Mask = 0xFFFF;
			uint8_t EntityLayer = 0;
			float Friction = 0.5f;
			float Restitution = 0.0f;
			float Density = 1.0f;
		};

		struct CollectedShape
		{
			JPH::RefConst<JPH::Shape> Shape;
			glm::vec3 LocalPos{ 0.0f };
			glm::quat LocalRot{ 1.0f, 0.0f, 0.0f, 0.0f };
			bool IsTrigger = false;
			uint16_t Layer = 0x0001;
			uint16_t Mask = 0xFFFF;
			uint8_t EntityLayer = 0;
			float Friction = 0.5f;
			float Restitution = 0.0f;
			float Density = 1.0f;
		};

		JPH::RefConst<JPH::Shape> InstantiateColliderDesc(const ColliderDesc& desc);

		void CollectEntityColliderDescs(Scene& scene, Entity owner, Entity current,
			const glm::vec3& ownerPos, const glm::quat& ownerInvRot, bool forceConvex,
			std::vector<ColliderDesc>& out, uint64_t& hash, std::vector<uint64_t>* outChildren = nullptr);

		struct BuiltShapeGroup
		{
			JPH::RefConst<JPH::Shape> Shape;
			std::shared_ptr<const CompoundMeta> CompoundData;
			uint16_t MergedLayer = 0x0001;
			uint16_t MergedMask = 0xFFFF;
			uint8_t PrimaryEntityLayer = 0;
			uint16_t MergedEntityLayerMask = 0x0001;
			uint16_t MergedQueryLayer = 0x0001;
			bool AllTriggers = false;
			bool HasAnySolid = true;
			float Friction = 0.5f;
			float Restitution = 0.0f;
		};

		BuiltShapeGroup BuildShapeGroup(const std::vector<CollectedShape>& shapes);

		Entity NearestPhysicsAncestor(Scene& scene, Entity entity, bool includeStatic = true) const;

		void SyncStaticPose(BodyRecord& body, const Transform& t, uint64_t poseHash);

		void DestroyBody(uint64_t uuid, BodyRecord& rec, Scene& scene);

		void RemoveEntityContactsOnDestroy(uint64_t entityUUID);

		struct PendingBodyBatch
		{
			std::vector<JPH::BodyID> ActivateIDs;
			std::vector<JPH::BodyID> DontActivateIDs;
			struct PendingVelocity { JPH::BodyID ID; JPH::Vec3 Lin; JPH::Vec3 Ang; };
			std::vector<PendingVelocity> Velocities;
			std::vector<uint64_t> KinematicDriveUUIDs;
			bool BatchMode = false;
			size_t AddedCount = 0;

			void Clear()
			{
				ActivateIDs.clear();
				DontActivateIDs.clear();
				Velocities.clear();
				KinematicDriveUUIDs.clear();
				AddedCount = 0;
			}
		};

		void FlushPendingBodyBatch(PendingBodyBatch& batch);

		JPH::BodyID CreateBodyDeferredOrImmediate(const JPH::BodyCreationSettings& settings,
			JPH::EActivation activation, PendingBodyBatch& batch);

		void SyncEntitySourceSnapshots(Scene& scene, ekit::Entity raw);

		bool ReconcileBodyEntity(Scene& scene, ekit::Entity raw, PendingBodyBatch& batch,
			std::vector<ColliderDesc>& descs, std::vector<CollectedShape>& solidShapes,
			std::vector<CollectedShape>& triggerShapes, std::vector<uint64_t>& childScratch,
			std::unordered_set<uint64_t>* outDesired = nullptr);

		void SyncBodies(Scene& scene, PendingBodyBatch& batch);

		static void ClearCharacterState(CharacterController3D& cc);

		void ReconcileCharacterEntity(Scene& scene, ekit::Entity raw, std::unordered_set<uint64_t>* outDesired = nullptr);

		void SyncCharacters(Scene& scene);

		JPH::Body* LockBodyForConstraint(uint64_t uuid, bool allowWorldFallback, uint32_t& outRawID);

		bool ReconcileJointsForEntity(Scene& scene, ekit::Entity raw);

		void SyncJoints(Scene& scene);

		void UpdateCharacterState(Scene& scene, uint64_t uuid, CharacterRecord& rec, float dt);

		void ProcessRawContactEvents();

		static std::optional<RaycastHit3D> RunShapeCast(const JPH::PhysicsSystem& system,
			const BodyMetaTable& meta,
			const JPH::Shape* shape, const glm::vec3& origin, const glm::quat& rot,
			const glm::vec3& direction, float maxDistance, uint16_t layerMask, bool includeTriggers);

		static std::vector<PhysicsQueryHit3D> RunOverlap(const JPH::PhysicsSystem& system,
			const BodyMetaTable& meta,
			const JPH::Shape* shape, const glm::vec3& center, const glm::quat& rot,
			uint16_t layerMask, bool includeTriggers);

		static bool RunCheckOverlap(const JPH::PhysicsSystem& system,
			const BodyMetaTable& meta,
			const JPH::Shape* shape, const glm::vec3& center, const glm::quat& rot,
			uint16_t layerMask, bool includeTriggers);
	};

}
