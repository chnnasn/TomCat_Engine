#include "tcpch.h"
#include "TomCat/Physics3D/Physics3DWorld.h"

#include "TomCat/Asset/AssetManager.h"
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

	namespace {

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
			return { meta.Layer, meta.Mask, meta.IsTrigger, meta.Friction, meta.Restitution };
		}

		struct MeshColliderSource
		{
			uint64_t Handle;
			int32_t Primitive;
			bool Enabled;
			bool Convex;
			bool operator==(const MeshColliderSource&) const = default;
		};

		MeshColliderSource ReadMeshColliderSource(const MeshCollider3D& collider, const MeshComponent* mesh)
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

		JPH::Quat CapsuleAxisRotation(int32_t direction)
		{
			if (direction == 0)
				return JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), -glm::half_pi<float>());
			if (direction == 2)
				return JPH::Quat::sRotation(JPH::Vec3::sAxisX(), glm::half_pi<float>());
			return JPH::Quat::sIdentity();
		}

		JPH::RefConst<JPH::Shape> MakeCapsuleShape(float radius, float height, int32_t direction)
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

		JPH::EAllowedDOFs BuildAllowedDOFs(const Rigidbody3D& rb)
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

		bool LayersMatch(uint16_t layerA, uint16_t maskA, uint16_t layerB, uint16_t maskB)
		{
			return ((layerA & maskB) != 0) && ((layerB & maskA) != 0);
		}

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
			entt::entity RawEntity = entt::null;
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
					if (!LayersMatch(sub1.Layer, sub1.Mask, sub2.Layer, sub2.Mask))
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
				ev.Impulse = std::max(0.0f, -glm::dot(ev.RelativeVelocity, ev.Normal));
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
				return (meta->Layer & m_LayerMask) != 0;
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
				return (sub.Layer & m_LayerMask) != 0;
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
				uint64_t selfEntityUUID, uint16_t selfLayer, uint16_t selfMask, uint32_t innerBodyRaw)
				: m_Meta(meta), m_SelfUUID(selfEntityUUID), m_Layer(selfLayer), m_Mask(selfMask), m_InnerRaw(innerBodyRaw) {}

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
				return LayersMatch(m_Layer, m_Mask, meta->Layer, meta->Mask);
			}

			bool ShouldCollideLocked(const JPH::Body& body) const override
			{
				return ShouldCollide(body.GetID());
			}

		private:
			const BodyMetaTable& m_Meta;
			uint64_t m_SelfUUID;
			uint16_t m_Layer;
			uint16_t m_Mask;
			uint32_t m_InnerRaw;
		};

		class CharacterShapeFilter final : public JPH::ShapeFilter
		{
		public:
			CharacterShapeFilter(const BodyMetaTable& meta,
				uint16_t selfLayer, uint16_t selfMask)
				: m_Meta(meta), m_Layer(selfLayer), m_Mask(selfMask) {}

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
				return LayersMatch(m_Layer, m_Mask, sub.Layer, sub.Mask);
			}

			bool ShouldCollide(const JPH::Shape*, const JPH::SubShapeID&,
				const JPH::Shape* inShape2, const JPH::SubShapeID& inSubShapeIDOfShape2) const override
			{
				return ShouldCollide(inShape2, inSubShapeIDOfShape2);
			}

		private:
			const BodyMetaTable& m_Meta;
			uint16_t m_Layer;
			uint16_t m_Mask;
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
		std::vector<std::pair<entt::entity, MeshColliderSource>> MeshSources;
		std::vector<std::pair<entt::entity, bool>> ControllerEnabledStates;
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

		void DriveKinematicTarget(BodyRecord& body, float dt)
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

		void SyncSensorVelocity(const BodyRecord& body)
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

		void RefreshKinematicDrive(BodyRecord& body)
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

		void RestoreIndependentDescendants(Scene& scene, Entity parent)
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

		void ApplyImmediatePose(Scene& scene, UUID id, const glm::vec3& position, const glm::quat& rotation, uint64_t& poseHash)
		{
			Entity entity = scene.FindEntityByUUID(id);
			if (entity && entity.HasComponent<Transform>())
			{
				ApplyPose(scene, entity, position, rotation, poseHash);
				RestoreIndependentDescendants(scene, entity);
			}
		}

		void QueuePose(Scene& scene, uint64_t uuid, const glm::vec3& position,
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
		std::unordered_map<uint64_t, std::unordered_set<entt::entity>> MeshAssetToEntities;
		std::unordered_map<entt::entity, uint64_t> EntityToMeshAsset;
		std::unordered_map<uint64_t, std::unordered_set<entt::entity>> BodyUUIDToJointEntities;
		std::unordered_map<entt::entity, std::vector<uint64_t>> JointEntityToBodyUUIDs;
		std::unordered_map<entt::entity, size_t> MeshSourceIndex;
		std::unordered_map<entt::entity, size_t> ControllerSourceIndex;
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
		uint64_t LastImportRevision = ~uint64_t(0);
		float DefaultFixedTimestep = 1.0f / 60.0f;
		bool HasCompletedInitialSync = false;
		mutable Physics3DStats Stats;

		void RegisterNonStaticBody(uint64_t uuid, BodyRecord& rec)
		{
			if (rec.MotionType == Rigidbody3D::BodyType::Static)
			{
				rec.NonStaticIndex = ~size_t(0);
				return;
			}
			if (rec.NonStaticIndex < NonStaticBodyUUIDs.size() && NonStaticBodyUUIDs[rec.NonStaticIndex] == uuid)
				return;
			rec.NonStaticIndex = NonStaticBodyUUIDs.size();
			NonStaticBodyUUIDs.push_back(uuid);
		}

		void UnregisterNonStaticBody(uint64_t uuid, BodyRecord& rec)
		{
			if (rec.NonStaticIndex >= NonStaticBodyUUIDs.size() || NonStaticBodyUUIDs[rec.NonStaticIndex] != uuid)
			{
				rec.NonStaticIndex = ~size_t(0);
				return;
			}
			const size_t idx = rec.NonStaticIndex;
			const uint64_t backUUID = NonStaticBodyUUIDs.back();
			NonStaticBodyUUIDs[idx] = backUUID;
			NonStaticBodyUUIDs.pop_back();
			if (idx < NonStaticBodyUUIDs.size())
			{
				if (auto it = Bodies.find(backUUID); it != Bodies.end())
					it->second.NonStaticIndex = idx;
			}
			rec.NonStaticIndex = ~size_t(0);
		}

		void SetFollowingStatic(uint64_t uuid, bool following)
		{
			if (following)
			{
				if (FollowingStaticSet.insert(uuid).second)
					FollowingStaticBodies.emplace_back(uuid);
			}
			else if (FollowingStaticSet.erase(uuid) > 0)
			{
				FollowingStaticBodies.erase(
					std::remove(FollowingStaticBodies.begin(), FollowingStaticBodies.end(), UUID(uuid)),
					FollowingStaticBodies.end());
			}
		}

		void SetOwnerChildren(uint64_t ownerUUID, const std::vector<uint64_t>& children)
		{
			if (auto oldIt = OwnerToChildren.find(ownerUUID); oldIt != OwnerToChildren.end())
			{
				for (uint64_t childUUID : oldIt->second)
				{
					if (auto cIt = ChildToOwnerBody.find(childUUID); cIt != ChildToOwnerBody.end() && cIt->second == ownerUUID)
						ChildToOwnerBody.erase(cIt);
				}
				OwnerToChildren.erase(oldIt);
			}
			if (!children.empty())
			{
				OwnerToChildren[ownerUUID] = children;
				for (uint64_t childUUID : children)
					ChildToOwnerBody[childUUID] = ownerUUID;
			}
		}

		void SetEntityMeshAsset(entt::entity raw, uint64_t handle)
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

		void SetJointEndpoints(entt::entity jointEntity, std::vector<uint64_t> endpoints)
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

		void UpsertMeshSource(entt::entity raw, const MeshColliderSource& src)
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

		void RemoveMeshSource(entt::entity raw)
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

		void UpsertControllerSource(entt::entity raw, bool enabled)
		{
			if (auto it = ControllerSourceIndex.find(raw); it != ControllerSourceIndex.end())
			{
				ControllerEnabledStates[it->second].second = enabled;
				return;
			}
			ControllerSourceIndex[raw] = ControllerEnabledStates.size();
			ControllerEnabledStates.emplace_back(raw, enabled);
		}

		void RemoveControllerSource(entt::entity raw)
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

		explicit Impl(const Physics3DSettings& settings) : Settings(settings)
		{
			Physics3DWorld::EnsureGlobalInitialized();
#ifdef TC_PLATFORM_WEB
			TempAllocator = std::make_unique<JPH::TempAllocatorImplWithMallocFallback>(8 * 1024 * 1024);
			JobSystem = std::make_unique<JPH::JobSystemSingleThreaded>(JPH::cMaxPhysicsJobs);
			const JPH::uint cMaxBodies = settings.MaxBodies > 0 ? settings.MaxBodies : 8192u;
			constexpr JPH::uint cNumBodyMutexes = 0;
			const JPH::uint cMaxBodyPairs = settings.MaxBodyPairs > 0 ? settings.MaxBodyPairs : 8192u;
			const JPH::uint cMaxContactConstraints = settings.MaxContactConstraints > 0 ? settings.MaxContactConstraints : 2048u;
#else
			TempAllocator = std::make_unique<JPH::TempAllocatorImplWithMallocFallback>(32 * 1024 * 1024);
			const int hw = static_cast<int>(std::thread::hardware_concurrency());
			const int threads = settings.WorkerThreads > 0
				? std::clamp(settings.WorkerThreads, 1, 16)
				: std::clamp(hw > 1 ? hw - 1 : 1, 1, 8);
			JobSystem = std::make_unique<JPH::JobSystemThreadPool>(
				JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, threads);
			const JPH::uint cMaxBodies = settings.MaxBodies > 0 ? settings.MaxBodies : 65536u;
			constexpr JPH::uint cNumBodyMutexes = 0;
			const JPH::uint cMaxBodyPairs = settings.MaxBodyPairs > 0 ? settings.MaxBodyPairs : 65536u;
			const JPH::uint cMaxContactConstraints = settings.MaxContactConstraints > 0 ? settings.MaxContactConstraints : 10240u;
#endif
			PhysicsSystem = std::make_unique<JPH::PhysicsSystem>();
			PhysicsSystem->Init(cMaxBodies, cNumBodyMutexes, cMaxBodyPairs, cMaxContactConstraints,
				BroadPhaseLayerInterface, ObjectVsBroadPhaseFilter, ObjectLayerPairFilter);
			PhysicsSystem->SetGravity(ToJolt(Settings.Gravity));

			ContactListener = std::make_unique<ContactListenerImpl>(*this);
			PhysicsSystem->SetContactListener(ContactListener.get());
		}

		~Impl()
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

		void ClearAllJoints()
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

		void RefreshDisabledPairs()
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

		MeshShapeCacheKey ResolveMeshKey(Entity entity, const MeshCollider3D& collider,
			const glm::vec3& worldScale, bool forceConvex) const
		{
			const auto source = ReadMeshColliderSource(collider,
				entity.HasComponent<MeshComponent>() ? &entity.ReadComponent<MeshComponent>() : nullptr);
			const glm::vec3 absScale = glm::max(glm::abs(worldScale), glm::vec3(1.0e-4f));
			const bool useConvex = collider.Convex || forceConvex;
			const uint64_t assetRev = source.Handle != 0
				? AssetManager::Get().GetAssetImportRevision(AssetHandle(source.Handle)) : 0ULL;
			const int32_t densityMilli = useConvex
				? static_cast<int32_t>(std::round(std::max(0.001f, collider.Density) * 1000.0f)) : 0;
			return MeshShapeCacheKey{
				source.Handle, source.Primitive, assetRev, useConvex, densityMilli,
				static_cast<int32_t>(std::round(absScale.x * 1000.0f)),
				static_cast<int32_t>(std::round(absScale.y * 1000.0f)),
				static_cast<int32_t>(std::round(absScale.z * 1000.0f))
			};
		}

		void EvictMeshShapesForHandle(uint64_t handle)
		{
			std::erase_if(BaseMeshShapeCache, [handle](const auto& kv) { return kv.first.Handle == handle; });
			std::erase_if(ScaledMeshShapeCache, [handle](const auto& kv) { return kv.first.Handle == handle; });
		}

		JPH::RefConst<JPH::Shape> BuildMeshShapeFromKey(const MeshShapeCacheKey& key,
			const glm::vec3& worldScale, float density)
		{
			if (auto it = ScaledMeshShapeCache.find(key); it != ScaledMeshShapeCache.end())
			{
				++Stats.MeshShapeCacheHits;
				return it->second;
			}

			const BaseMeshShapeKey baseKey{ key.Handle, key.Primitive, key.Revision, key.Convex, key.DensityMilli };
			JPH::RefConst<JPH::Shape> baseShape;
			if (auto it = BaseMeshShapeCache.find(baseKey); it != BaseMeshShapeCache.end())
			{
				++Stats.MeshShapeCacheHits;
				baseShape = it->second;
			}
			else
			{
				++Stats.MeshShapeCacheMisses;
				auto& assets = AssetManager::Get();
				std::vector<Vertex> vertices;
				std::vector<uint32_t> indices;
				if (key.Handle != 0)
				{
					auto loaded = assets.LoadMesh(AssetHandle(key.Handle));
					if (loaded.Succeeded())
					{
						vertices.resize(loaded.Asset.GetVertexCount());
						indices.resize(loaded.Asset.GetIndexCount());
						for (uint32_t i = 0; i < vertices.size(); ++i)
						{
							MeshArtifactVertex v;
							if (!loaded.Asset.DecodeVertex(i, v)) { vertices.clear(); break; }
							vertices[i].Position = { v.Position[0], v.Position[1], v.Position[2] };
						}
						for (uint32_t i = 0; i < indices.size(); ++i)
							if (!loaded.Asset.DecodeIndex(i, indices[i])) { indices.clear(); break; }
					}
				}
				else if (key.Primitive > 0)
				{
					Mesh::GeneratePrimitive(static_cast<MeshPrimitive>(key.Primitive), vertices, indices);
				}

				if (vertices.empty() || indices.size() < 3)
					return {};

				if (key.Convex)
				{
					JPH::Array<JPH::Vec3> points;
					points.reserve(vertices.size());
					for (const auto& v : vertices)
						points.push_back(JPH::Vec3(v.Position.x, v.Position.y, v.Position.z));
					JPH::ConvexHullShapeSettings hullSettings(points);
					hullSettings.mDensity = std::max(0.001f, density);
					auto res = hullSettings.Create();
					if (res.IsValid())
					{
						baseShape = res.Get();
					}
					else
					{
						glm::vec3 lo(1e30f), hi(-1e30f);
						for (const auto& v : vertices)
						{
							lo = glm::min(lo, v.Position);
							hi = glm::max(hi, v.Position);
						}
						const glm::vec3 half = glm::max((hi - lo) * 0.5f, glm::vec3(0.01f));
						baseShape = new JPH::BoxShape(ToJolt(half));
					}
				}
				else
				{
					JPH::VertexList jVerts;
					jVerts.reserve(vertices.size());
					for (const auto& v : vertices)
						jVerts.push_back(JPH::Float3(v.Position.x, v.Position.y, v.Position.z));
					JPH::IndexedTriangleList jTris;
					jTris.reserve(indices.size() / 3);
					for (size_t i = 0; i + 2 < indices.size(); i += 3)
					{
						if (indices[i] < vertices.size() && indices[i + 1] < vertices.size() && indices[i + 2] < vertices.size())
							jTris.push_back(JPH::IndexedTriangle(indices[i], indices[i + 1], indices[i + 2]));
					}
					if (jTris.empty())
						return {};
					JPH::MeshShapeSettings meshSettings(jVerts, jTris);
					auto res = meshSettings.Create();
					if (res.IsValid())
						baseShape = res.Get();
				}

				if (baseShape)
					BaseMeshShapeCache.emplace(baseKey, baseShape);
			}

			if (!baseShape)
				return {};

			const glm::vec3 absScale = glm::max(glm::abs(worldScale), glm::vec3(1.0e-4f));
			JPH::RefConst<JPH::Shape> shape = baseShape;
			if (glm::any(glm::greaterThan(glm::abs(absScale - glm::vec3(1.0f)), glm::vec3(1.0e-4f))))
			{
				JPH::ScaledShapeSettings scaledSettings(baseShape.GetPtr(), ToJolt(absScale));
				auto res = scaledSettings.Create();
				if (res.IsValid())
					shape = res.Get();
			}

			if (shape)
				ScaledMeshShapeCache.emplace(key, shape);
			return shape;
		}

		struct ColliderDesc
		{
			enum class Kind : uint8_t { Box, Sphere, Capsule, Mesh };
			Kind ShapeKind = Kind::Box;
			glm::vec3 LocalPos{ 0.0f };
			glm::quat LocalRot{ 1.0f, 0.0f, 0.0f, 0.0f };
			glm::vec3 VecParam{ 0.5f }; // Box half extents or Mesh worldScale
			float FloatA = 0.5f;        // Sphere/Capsule radius
			float FloatB = 2.0f;        // Capsule height
			int32_t IntParam = 1;       // Capsule direction
			MeshShapeCacheKey MeshKey{};
			bool IsTrigger = false;
			uint16_t Layer = 0x0001;
			uint16_t Mask = 0xFFFF;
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
			float Friction = 0.5f;
			float Restitution = 0.0f;
			float Density = 1.0f;
		};

		JPH::RefConst<JPH::Shape> InstantiateColliderDesc(const ColliderDesc& desc)
		{
			switch (desc.ShapeKind)
			{
			case ColliderDesc::Kind::Box:
			{
				const glm::vec3 half = desc.VecParam;
				JPH::BoxShapeSettings s(ToJolt(half), std::min(0.05f, std::min({ half.x, half.y, half.z }) * 0.25f));
				s.mDensity = std::max(0.001f, desc.Density);
				auto res = s.Create();
				return res.IsValid() ? res.Get() : JPH::RefConst<JPH::Shape>{};
			}
			case ColliderDesc::Kind::Sphere:
			{
				JPH::SphereShapeSettings s(desc.FloatA);
				s.mDensity = std::max(0.001f, desc.Density);
				auto res = s.Create();
				return res.IsValid() ? res.Get() : JPH::RefConst<JPH::Shape>{};
			}
			case ColliderDesc::Kind::Capsule:
				return MakeCapsuleShape(desc.FloatA, desc.FloatB, desc.IntParam);
			case ColliderDesc::Kind::Mesh:
				return BuildMeshShapeFromKey(desc.MeshKey, desc.VecParam, desc.Density);
			}
			return {};
		}

		void CollectEntityColliderDescs(Scene& scene, Entity owner, Entity current,
			const glm::vec3& ownerPos, const glm::quat& ownerInvRot, bool forceConvex,
			std::vector<ColliderDesc>& out, uint64_t& hash, std::vector<uint64_t>* outChildren = nullptr)
		{
			if (!current || !scene.IsActiveInHierarchy(current))
				return;
			if (current != owner && ((current.HasComponent<Rigidbody3D>() && current.ReadComponent<Rigidbody3D>().Enabled)
				|| (current.HasComponent<CharacterController3D>() && current.ReadComponent<CharacterController3D>().Enabled)))
				return;
			if (current != owner && outChildren)
				outChildren->push_back(uint64_t(current.GetUUID()));

			const auto& t = current.ReadComponent<Transform>();
			const glm::vec3 worldPos = t._Translation;
			const glm::quat worldRot = glm::normalize(glm::quat(t._Rotation));
			const glm::vec3 worldScale = glm::max(glm::abs(t._Scale), glm::vec3(1.0e-4f));

			glm::vec3 relPos(0.0f);
			glm::quat relRot(1.0f, 0.0f, 0.0f, 0.0f);
			if (current != owner)
			{
				relPos = ownerInvRot * (worldPos - ownerPos);
				relRot = glm::normalize(ownerInvRot * worldRot);
				if (relRot.w < 0.0f)
					relRot = -relRot;
			}

			auto hashCommon = [&](const ColliderDesc& desc) {
				hash = HashQuantizedVec3(hash, desc.LocalPos);
				hash = HashQuantized(hash, desc.LocalRot.x); hash = HashQuantized(hash, desc.LocalRot.y);
				hash = HashQuantized(hash, desc.LocalRot.z); hash = HashQuantized(hash, desc.LocalRot.w);
				hash = HashCombine(hash, desc.IsTrigger ? 1ULL : 0ULL);
				hash = HashCombine(hash, (uint64_t(desc.Layer) << 16) | uint64_t(desc.Mask));
				hash = HashFloat(hash, desc.Density);
				hash = HashFloat(hash, desc.Friction);
				hash = HashFloat(hash, desc.Restitution);
			};

			if (current.HasComponent<BoxCollider3D>())
			{
				const auto& c = current.ReadComponent<BoxCollider3D>();
				if (c.Enabled)
				{
					ColliderDesc d;
					d.ShapeKind = ColliderDesc::Kind::Box;
					d.VecParam = glm::max(glm::abs(c.Size) * worldScale, glm::vec3(0.01f));
					d.LocalPos = relPos + relRot * (c.Offset * worldScale);
					d.LocalRot = relRot;
					d.IsTrigger = c.IsTrigger;
					d.Layer = c.CollisionLayer ? c.CollisionLayer : uint16_t(0x0001);
					d.Mask = c.CollisionMask;
					d.Density = c.Density;
					d.Friction = c.Friction;
					d.Restitution = c.Restitution;
					hash = HashCombine(hash, 101ULL);
					hash = HashQuantizedVec3(hash, d.VecParam);
					hashCommon(d);
					out.push_back(d);
				}
			}

			if (current.HasComponent<SphereCollider3D>())
			{
				const auto& c = current.ReadComponent<SphereCollider3D>();
				if (c.Enabled)
				{
					const float maxAxis = std::max({ worldScale.x, worldScale.y, worldScale.z });
					ColliderDesc d;
					d.ShapeKind = ColliderDesc::Kind::Sphere;
					d.FloatA = std::max(0.01f, std::abs(c.Radius) * maxAxis);
					d.LocalPos = relPos + relRot * (c.Offset * worldScale);
					d.LocalRot = relRot;
					d.IsTrigger = c.IsTrigger;
					d.Layer = c.CollisionLayer ? c.CollisionLayer : uint16_t(0x0001);
					d.Mask = c.CollisionMask;
					d.Density = c.Density;
					d.Friction = c.Friction;
					d.Restitution = c.Restitution;
					hash = HashCombine(hash, 102ULL);
					hash = HashQuantized(hash, d.FloatA);
					hashCommon(d);
					out.push_back(d);
				}
			}

			if (current.HasComponent<CapsuleCollider3D>())
			{
				const auto& c = current.ReadComponent<CapsuleCollider3D>();
				if (c.Enabled)
				{
					const int32_t dir = std::clamp(c.Direction, 0, 2);
					const float heightScale = dir == 0 ? worldScale.x : (dir == 2 ? worldScale.z : worldScale.y);
					const float radScale = dir == 0 ? std::max(worldScale.y, worldScale.z)
						: (dir == 2 ? std::max(worldScale.x, worldScale.y) : std::max(worldScale.x, worldScale.z));
					ColliderDesc d;
					d.ShapeKind = ColliderDesc::Kind::Capsule;
					d.FloatA = std::max(0.01f, std::abs(c.Radius) * radScale);
					d.FloatB = std::max(2.0f * d.FloatA, std::abs(c.Height) * heightScale);
					d.IntParam = dir;
					d.LocalPos = relPos + relRot * (c.Offset * worldScale);
					d.LocalRot = relRot;
					d.IsTrigger = c.IsTrigger;
					d.Layer = c.CollisionLayer ? c.CollisionLayer : uint16_t(0x0001);
					d.Mask = c.CollisionMask;
					d.Density = c.Density;
					d.Friction = c.Friction;
					d.Restitution = c.Restitution;
					hash = HashCombine(hash, 103ULL);
					hash = HashQuantized(hash, d.FloatA);
					hash = HashQuantized(hash, d.FloatB);
					hash = HashCombine(hash, static_cast<uint64_t>(dir));
					hashCommon(d);
					out.push_back(d);
				}
			}

			if (current.HasComponent<MeshCollider3D>())
			{
				const auto& c = current.ReadComponent<MeshCollider3D>();
				if (c.Enabled)
				{
					const MeshShapeCacheKey key = ResolveMeshKey(current, c, worldScale, forceConvex);
					if (key.Handle != 0 || key.Primitive > 0)
					{
						ColliderDesc d;
						d.ShapeKind = ColliderDesc::Kind::Mesh;
						d.VecParam = worldScale;
						d.MeshKey = key;
						d.LocalPos = relPos;
						d.LocalRot = relRot;
						d.IsTrigger = c.IsTrigger;
						d.Layer = c.CollisionLayer ? c.CollisionLayer : uint16_t(0x0001);
						d.Mask = c.CollisionMask;
						d.Density = c.Density;
						d.Friction = c.Friction;
						d.Restitution = c.Restitution;
						hash = HashCombine(hash, 104ULL);
						hash = HashCombine(hash, key.Handle);
						hash = HashCombine(hash, static_cast<uint64_t>(key.Primitive));
						hash = HashCombine(hash, key.Revision);
						hash = HashCombine(hash, key.Convex ? 1ULL : 0ULL);
						hash = HashCombine(hash, static_cast<uint64_t>(static_cast<uint32_t>(key.DensityMilli)));
						hash = HashCombine(hash, static_cast<uint64_t>(static_cast<uint32_t>(key.ScaleX)));
						hash = HashCombine(hash, static_cast<uint64_t>(static_cast<uint32_t>(key.ScaleY)));
						hash = HashCombine(hash, static_cast<uint64_t>(static_cast<uint32_t>(key.ScaleZ)));
						hashCommon(d);
						out.push_back(d);
					}
				}
			}

			// Unity compound rule: child entities without their own Rigidbody3D/CharacterController3D
			// contribute their colliders to the parent Rigidbody3D.
			if (owner.HasComponent<Rigidbody3D>() && owner.ReadComponent<Rigidbody3D>().Enabled)
			{
				for (UUID childUUID : scene.GetChildrenUUIDsRef(current))
				{
					Entity child = scene.FindEntityByUUID(childUUID);
					if (child)
						CollectEntityColliderDescs(scene, owner, child, ownerPos, ownerInvRot, forceConvex, out, hash, outChildren);
				}
			}
		}

		struct BuiltShapeGroup
		{
			JPH::RefConst<JPH::Shape> Shape;
			std::shared_ptr<const CompoundMeta> CompoundData;
			uint16_t MergedLayer = 0x0001;
			uint16_t MergedMask = 0xFFFF;
			bool AllTriggers = false;
			bool HasAnySolid = true;
			float Friction = 0.5f;
			float Restitution = 0.0f;
		};

		BuiltShapeGroup BuildShapeGroup(const std::vector<CollectedShape>& shapes)
		{
			BuiltShapeGroup group;
			if (shapes.empty())
				return group;

			JPH::RefConst<JPH::CompoundShape> compoundShape;
			if (shapes.size() == 1)
			{
				if (glm::length(shapes[0].LocalPos) < 1.0e-5f && std::abs(shapes[0].LocalRot.w) > 0.99999f)
				{
					group.Shape = shapes[0].Shape;
				}
				else
				{
					JPH::RotatedTranslatedShapeSettings rt(ToJolt(shapes[0].LocalPos), ToJoltQuat(shapes[0].LocalRot), shapes[0].Shape);
					auto res = rt.Create();
					group.Shape = res.IsValid() ? res.Get() : shapes[0].Shape;
				}
			}
			else
			{
				JPH::StaticCompoundShapeSettings compound;
				for (const auto& s : shapes)
					compound.AddShape(ToJolt(s.LocalPos), ToJoltQuat(s.LocalRot), s.Shape);
				auto res = compound.Create(*TempAllocator);
				if (res.IsValid())
				{
					group.Shape = res.Get();
					if (group.Shape && group.Shape->GetType() == JPH::EShapeType::Compound)
						compoundShape = static_cast<const JPH::CompoundShape*>(group.Shape.GetPtr());
				}
				else
				{
					group.Shape = shapes[0].Shape;
				}
			}

			group.AllTriggers = true;
			group.HasAnySolid = false;
			group.MergedLayer = 0;
			group.MergedMask = 0;
			group.Friction = std::max(0.0f, shapes[0].Friction);
			group.Restitution = std::clamp(shapes[0].Restitution, 0.0f, 1.0f);
			std::shared_ptr<CompoundMeta> compoundMeta;
			if (compoundShape)
			{
				compoundMeta = std::make_shared<CompoundMeta>();
				compoundMeta->Compound = compoundShape;
				compoundMeta->SubShapes.reserve(shapes.size());
			}
			for (const auto& s : shapes)
			{
				const uint16_t layer = s.Layer ? s.Layer : uint16_t(0x0001);
				if (compoundMeta)
				{
					compoundMeta->SubShapes.push_back({ layer, s.Mask, s.IsTrigger, std::max(0.0f, s.Friction),
						std::clamp(s.Restitution, 0.0f, 1.0f) });
				}
				group.AllTriggers &= s.IsTrigger;
				group.HasAnySolid |= !s.IsTrigger;
				group.MergedLayer |= layer;
				group.MergedMask |= s.Mask;
			}
			if (group.MergedLayer == 0)
				group.MergedLayer = 0x0001;
			group.CompoundData = std::move(compoundMeta);
			return group;
		}

		Entity NearestPhysicsAncestor(Scene& scene, Entity entity, bool includeStatic = true) const
		{
			for (Entity p = scene.GetParent(entity); p; p = scene.GetParent(p))
			{
				if (p.HasComponent<CharacterController3D>() && p.ReadComponent<CharacterController3D>().Enabled)
					return p;
				if (p.HasComponent<Rigidbody3D>())
				{
					const auto& rb = p.ReadComponent<Rigidbody3D>();
					if (rb.Enabled && (includeStatic || rb.Type != Rigidbody3D::BodyType::Static))
						return p;
				}
			}
			return {};
		}

		void SyncStaticPose(BodyRecord& body, const Transform& t, uint64_t poseHash)
		{
			if (body.PoseHash == poseHash)
				return;
			const glm::quat rotation = glm::normalize(glm::quat(t._Rotation));
			auto& bi = PhysicsSystem->GetBodyInterface();
			bi.SetPositionAndRotation(body.BodyID, ToJoltR(t._Translation), ToJoltQuat(rotation), JPH::EActivation::DontActivate);
			if (!body.SensorBodyID.IsInvalid())
				bi.SetPositionAndRotation(body.SensorBodyID, ToJoltR(t._Translation), ToJoltQuat(rotation), JPH::EActivation::DontActivate);
			body.PoseHash = poseHash;
			body.PrevPos = body.CurrPos = t._Translation;
			body.PrevRot = body.CurrRot = rotation;
		}

		void DestroyBody(uint64_t uuid, BodyRecord& rec, Scene& scene)
		{
			auto& bi = PhysicsSystem->GetBodyInterface();
			UnregisterNonStaticBody(uuid, rec);
			SetFollowingStatic(uuid, false);
			SetOwnerChildren(uuid, {});
			if (!rec.BodyID.IsInvalid())
			{
				const uint32_t raw = rec.BodyID.GetIndexAndSequenceNumber();
				bi.RemoveBody(rec.BodyID);
				bi.DestroyBody(rec.BodyID);
				BodyMetaMap.Erase(raw);
				rec.BodyID = JPH::BodyID();
				++Stats.BodiesDestroyed;
			}
			if (!rec.SensorBodyID.IsInvalid())
			{
				const uint32_t raw = rec.SensorBodyID.GetIndexAndSequenceNumber();
				bi.RemoveBody(rec.SensorBodyID);
				bi.DestroyBody(rec.SensorBodyID);
				BodyMetaMap.Erase(raw);
				rec.SensorBodyID = JPH::BodyID();
			}
			if (Entity e = scene.FindEntityByUUID(UUID(uuid)); e && e.HasComponent<Rigidbody3D>())
				scene.m_Registry.get<Rigidbody3D>(entt::entity(e)).RuntimeBodyID = 0xFFFFFFFFu;
		}

		void RemoveEntityContactsOnDestroy(uint64_t entityUUID)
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

		void FlushPendingBodyBatch(PendingBodyBatch& batch)
		{
			auto& bi = PhysicsSystem->GetBodyInterface();
			auto flushList = [&](std::vector<JPH::BodyID>& ids, JPH::EActivation activation) {
				if (ids.empty())
					return;
				if (ids.size() == 1)
				{
					bi.AddBody(ids[0], activation);
				}
				else
				{
					auto state = bi.AddBodiesPrepare(ids.data(), static_cast<int>(ids.size()));
					bi.AddBodiesFinalize(ids.data(), static_cast<int>(ids.size()), state, activation);
				}
				ids.clear();
			};
			flushList(batch.DontActivateIDs, JPH::EActivation::DontActivate);
			flushList(batch.ActivateIDs, JPH::EActivation::Activate);
			for (const auto& v : batch.Velocities)
			{
				bi.SetLinearVelocity(v.ID, v.Lin);
				bi.SetAngularVelocity(v.ID, v.Ang);
			}
			batch.Velocities.clear();
			for (uint64_t uuid : batch.KinematicDriveUUIDs)
			{
				if (auto it = Bodies.find(uuid); it != Bodies.end() && it->second.HasKinematicTarget())
					DriveKinematicTarget(it->second, DefaultFixedTimestep);
			}
			batch.KinematicDriveUUIDs.clear();
		}

		JPH::BodyID CreateBodyDeferredOrImmediate(const JPH::BodyCreationSettings& settings,
			JPH::EActivation activation, PendingBodyBatch& batch)
		{
			auto& bi = PhysicsSystem->GetBodyInterface();
			if (batch.BatchMode)
			{
				JPH::Body* b = bi.CreateBody(settings);
				if (!b)
				{
					++Stats.BodyCreateFailures;
					return JPH::BodyID();
				}
				const JPH::BodyID id = b->GetID();
				if (activation == JPH::EActivation::Activate)
					batch.ActivateIDs.push_back(id);
				else
					batch.DontActivateIDs.push_back(id);
				++batch.AddedCount;
				return id;
			}
			JPH::BodyID id = bi.CreateAndAddBody(settings, activation);
			if (id.IsInvalid())
			{
				++Stats.BodyCreateFailures;
				return id;
			}
			++batch.AddedCount;
			return id;
		}

		void SyncEntitySourceSnapshots(Scene& scene, entt::entity raw)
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

		// Reconcile a single entity's explicit Rigidbody3D or implicit static body.
		// Returns true if the entity's Jolt BodyID was created, rebuilt, or destroyed.
		bool ReconcileBodyEntity(Scene& scene, entt::entity raw, PendingBodyBatch& batch,
			std::vector<ColliderDesc>& descs, std::vector<CollectedShape>& solidShapes,
			std::vector<CollectedShape>& triggerShapes, std::vector<uint64_t>& childScratch,
			std::unordered_set<uint64_t>* outDesired = nullptr)
		{
			auto& registry = scene.m_Registry;
			if (!registry.valid(raw) || !registry.all_of<ID, Transform>(raw))
				return false;

			auto& bi = PhysicsSystem->GetBodyInterface();
			Entity entity(raw, &scene);
			const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
			const bool activeInHierarchy = scene.IsActiveInHierarchy(entity);
			auto* rb = registry.try_get<Rigidbody3D>(raw);
			const auto* cc = registry.try_get<CharacterController3D>(raw);
			const bool ccEnabled = cc && cc->Enabled;
			const bool explicitActive = rb && rb->Enabled && activeInHierarchy && !ccEnabled;

			auto instantiateDescs = [&](const std::vector<ColliderDesc>& list) {
				solidShapes.clear();
				triggerShapes.clear();
				for (const auto& d : list)
				{
					auto shape = InstantiateColliderDesc(d);
					if (!shape)
						continue;
					CollectedShape cs{ shape, d.LocalPos, d.LocalRot, d.IsTrigger, d.Layer, d.Mask, d.Friction, d.Restitution, d.Density };
					if (d.IsTrigger) triggerShapes.push_back(std::move(cs));
					else solidShapes.push_back(std::move(cs));
				}
			};

			auto removeExistingIfAny = [&]() -> bool {
				auto existing = Bodies.find(uuid);
				if (existing == Bodies.end())
					return false;
				DestroyBody(uuid, existing->second, scene);
				Bodies.erase(existing);
				RemoveEntityContactsOnDestroy(uuid);
				return true;
			};

			if (explicitActive)
			{
				const auto& t = registry.get<Transform>(raw);
				const glm::vec3 worldPos = t._Translation;
				const glm::quat worldRot = glm::normalize(glm::quat(t._Rotation));
				if (!IsFinite(worldPos))
				{
					rb->RuntimeBodyID = 0xFFFFFFFFu;
					return removeExistingIfAny();
				}

				const bool isFollowingStatic = (rb->Type == Rigidbody3D::BodyType::Static && NearestPhysicsAncestor(scene, entity, false));
				SetFollowingStatic(uuid, isFollowingStatic);

				const bool forceConvex = (rb->Type == Rigidbody3D::BodyType::Dynamic);
				const JPH::EAllowedDOFs allowedDOFs = BuildAllowedDOFs(*rb);
				descs.clear();
				childScratch.clear();
				uint64_t defHash = 0x123456789abcdef0ULL;
				defHash = HashCombine(defHash, static_cast<uint64_t>(rb->Type));
				defHash = HashFloat(defHash, rb->Mass);
				defHash = HashFloat(defHash, rb->LinearDamping);
				defHash = HashFloat(defHash, rb->AngularDamping);
				defHash = HashFloat(defHash, rb->GravityScale);
				defHash = HashCombine(defHash, static_cast<uint64_t>(rb->CollisionDetection));
				defHash = HashCombine(defHash, static_cast<uint64_t>(allowedDOFs));
				defHash = HashCombine(defHash, rb->AllowSleep ? 1ULL : 0ULL);

				CollectEntityColliderDescs(scene, entity, entity, worldPos, glm::inverse(worldRot), forceConvex, descs, defHash, &childScratch);
				SetOwnerChildren(uuid, childScratch);
				if (descs.empty())
					defHash = HashCombine(defHash, 999ULL);

				if (outDesired) outDesired->insert(uuid);
				const uint64_t poseHash = HashVec3(HashVec3(0, worldPos), t._Rotation);

				auto existing = Bodies.find(uuid);
				if (existing != Bodies.end() && existing->second.DefinitionHash == defHash && !existing->second.BodyID.IsInvalid())
				{
					rb->RuntimeBodyID = existing->second.BodyID.GetIndexAndSequenceNumber();
					if (existing->second.PoseHash != poseHash)
					{
						const JPH::EActivation act = (rb->Type == Rigidbody3D::BodyType::Static || existing->second.AllDOFsFrozen)
							? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
						bi.SetPositionAndRotation(existing->second.BodyID, ToJoltR(worldPos), ToJoltQuat(worldRot), act);
						if (!existing->second.SensorBodyID.IsInvalid())
							bi.SetPositionAndRotation(existing->second.SensorBodyID, ToJoltR(worldPos), ToJoltQuat(worldRot),
								rb->Type == Rigidbody3D::BodyType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
						existing->second.PoseHash = poseHash;
						existing->second.PrevPos = existing->second.CurrPos = worldPos;
						existing->second.PrevRot = existing->second.CurrRot = worldRot;
					}
					return false;
				}

				const bool wasRebuild = (existing != Bodies.end() && !existing->second.BodyID.IsInvalid());
				KinematicMotion previousMotion;
				JPH::Vec3 prevLinVel = JPH::Vec3::sZero();
				JPH::Vec3 prevAngVel = JPH::Vec3::sZero();
				if (wasRebuild)
				{
					if (existing->second.MotionType == Rigidbody3D::BodyType::Kinematic)
					{
						previousMotion = existing->second.Kinematic;
						prevLinVel = ToJolt(previousMotion.LinearAfterTarget);
						prevAngVel = ToJolt(previousMotion.AngularAfterTarget);
					}
					else if (!existing->second.AllDOFsFrozen)
					{
						prevLinVel = bi.GetLinearVelocity(existing->second.BodyID);
						prevAngVel = bi.GetAngularVelocity(existing->second.BodyID);
					}
					DestroyBody(uuid, existing->second, scene);
					Bodies.erase(existing);
					SetOwnerChildren(uuid, childScratch);
					SetFollowingStatic(uuid, isFollowingStatic);
				}

				instantiateDescs(descs);
				bool isEmptyPlaceholder = false;
				if (solidShapes.empty() && triggerShapes.empty())
				{
					solidShapes.push_back({ new JPH::EmptyShape(), glm::vec3(0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
						false, 0x0001, 0xFFFF, 0.5f, 0.0f, 1.0f });
					isEmptyPlaceholder = true;
				}

				const bool hasMixed = !solidShapes.empty() && !triggerShapes.empty();
				const BuiltShapeGroup primaryGroup = !solidShapes.empty()
					? BuildShapeGroup(solidShapes) : BuildShapeGroup(triggerShapes);
				if (!primaryGroup.Shape)
					return wasRebuild;

				const bool allFrozen = (rb->Type == Rigidbody3D::BodyType::Dynamic && allowedDOFs == JPH::EAllowedDOFs::None);
				const JPH::EMotionType motion = allFrozen
					? JPH::EMotionType::Kinematic
					: (rb->Type == Rigidbody3D::BodyType::Dynamic ? JPH::EMotionType::Dynamic
						: (rb->Type == Rigidbody3D::BodyType::Kinematic ? JPH::EMotionType::Kinematic : JPH::EMotionType::Static));
				const JPH::ObjectLayer objLayer = (motion == JPH::EMotionType::Static)
					? ObjectLayers::NON_MOVING : ObjectLayers::MOVING;

				JPH::BodyCreationSettings settings(primaryGroup.Shape, ToJoltR(worldPos), ToJoltQuat(worldRot), motion, objLayer);
				settings.mIsSensor = primaryGroup.AllTriggers;
				settings.mFriction = std::max(0.0f, primaryGroup.Friction);
				settings.mRestitution = std::clamp(primaryGroup.Restitution, 0.0f, 1.0f);
				settings.mLinearDamping = std::max(0.0f, rb->LinearDamping);
				settings.mAngularDamping = std::max(0.0f, rb->AngularDamping);
				settings.mGravityFactor = rb->GravityScale;
				settings.mAllowSleeping = rb->AllowSleep;
				settings.mAllowedDOFs = allFrozen ? JPH::EAllowedDOFs::All : allowedDOFs;
				settings.mMotionQuality = rb->CollisionDetection == Rigidbody3D::CollisionDetectionMode::Continuous
					? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
				if (motion == JPH::EMotionType::Kinematic || primaryGroup.AllTriggers)
					settings.mCollideKinematicVsNonDynamic = true;
				if (motion == JPH::EMotionType::Dynamic)
				{
					const float mass = rb->Mass > 0.0f ? rb->Mass : 1.0f;
					if (isEmptyPlaceholder)
					{
						settings.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
						settings.mMassPropertiesOverride.mMass = mass;
						settings.mMassPropertiesOverride.mInertia = JPH::Mat44::sScale(mass);
					}
					else if (rb->Mass > 0.0f)
					{
						settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
						settings.mMassPropertiesOverride.mMass = rb->Mass;
					}
				}
				settings.mUserData = uuid;

				const JPH::EActivation act = (motion == JPH::EMotionType::Static || allFrozen)
					? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
				JPH::BodyID bodyID = CreateBodyDeferredOrImmediate(settings, act, batch);
				if (bodyID.IsInvalid())
					return wasRebuild;

				++Stats.BodiesCreated;
				if (wasRebuild) ++Stats.BodiesRebuilt;

				if (motion != JPH::EMotionType::Static && !allFrozen
					&& (prevLinVel.LengthSq() > 0.0f || prevAngVel.LengthSq() > 0.0f))
				{
					if (batch.BatchMode)
						batch.Velocities.push_back({ bodyID, prevLinVel, prevAngVel });
					else
					{
						bi.SetLinearVelocity(bodyID, prevLinVel);
						bi.SetAngularVelocity(bodyID, prevAngVel);
					}
				}

				const uint32_t rawID = bodyID.GetIndexAndSequenceNumber();
				rb->RuntimeBodyID = rawID;
				BodyMetaMap.Insert(rawID, BodyMeta{
					rawID, uuid, primaryGroup.MergedLayer, primaryGroup.MergedMask,
					primaryGroup.AllTriggers, primaryGroup.HasAnySolid, false,
					primaryGroup.Friction, primaryGroup.Restitution,
					primaryGroup.CompoundData, 0
				});

				JPH::BodyID sensorBodyID;
				if (hasMixed)
				{
					const BuiltShapeGroup sensorGroup = BuildShapeGroup(triggerShapes);
					if (sensorGroup.Shape)
					{
						const JPH::EMotionType sensorMotion = (rb->Type == Rigidbody3D::BodyType::Static)
							? JPH::EMotionType::Static : JPH::EMotionType::Kinematic;
						const JPH::ObjectLayer sensorObjLayer = (sensorMotion == JPH::EMotionType::Static)
							? ObjectLayers::NON_MOVING : ObjectLayers::MOVING;
						JPH::BodyCreationSettings sSettings(sensorGroup.Shape, ToJoltR(worldPos), ToJoltQuat(worldRot),
							sensorMotion, sensorObjLayer);
						sSettings.mIsSensor = true;
						sSettings.mCollideKinematicVsNonDynamic = true;
						sSettings.mAllowSleeping = rb->AllowSleep;
						sSettings.mUserData = uuid;
						sensorBodyID = CreateBodyDeferredOrImmediate(sSettings,
							sensorMotion == JPH::EMotionType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate, batch);
						if (!sensorBodyID.IsInvalid())
						{
							const uint32_t sensorRaw = sensorBodyID.GetIndexAndSequenceNumber();
							BodyMetaMap.Insert(sensorRaw, BodyMeta{
								sensorRaw, uuid, sensorGroup.MergedLayer, sensorGroup.MergedMask,
								true, false, false,
								sensorGroup.Friction, sensorGroup.Restitution,
								sensorGroup.CompoundData, 0
							});
						}
					}
				}

				auto& body = Bodies[uuid];
				body = {
					bodyID, sensorBodyID, defHash, poseHash, rb->Type, true, primaryGroup.AllTriggers, allFrozen,
					primaryGroup.MergedLayer, primaryGroup.MergedMask,
					worldPos, worldRot, worldPos, worldRot
				};
				body.RawEntity = raw;
				body.RigidbodyHash = ComputeRigidbodyConfigHash(*rb);
				RegisterNonStaticBody(uuid, body);
				if (rb->Type == Rigidbody3D::BodyType::Kinematic)
				{
					previousMotion.LinearAfterTarget = ToGlm(prevLinVel);
					previousMotion.AngularAfterTarget = ToGlm(prevAngVel);
					body.Kinematic = previousMotion;
					if (body.HasKinematicTarget())
					{
						if (batch.BatchMode) batch.KinematicDriveUUIDs.push_back(uuid);
						else DriveKinematicTarget(body, DefaultFixedTimestep);
					}
				}
				return true;
			}

			// Not an active explicit Rigidbody3D.
			if (rb)
				rb->RuntimeBodyID = 0xFFFFFFFFu;

			const bool hasAnyCollider = registry.any_of<BoxCollider3D, SphereCollider3D, CapsuleCollider3D, MeshCollider3D>(raw);
			if (!activeInHierarchy || ccEnabled || !hasAnyCollider)
				return removeExistingIfAny();

			// Implicit static body (colliders without an owning rigidbody or local controller)
			Entity ancestor = NearestPhysicsAncestor(scene, entity);
			if (ancestor && !(ancestor.HasComponent<CharacterController3D>() && ancestor.ReadComponent<CharacterController3D>().Enabled))
				return removeExistingIfAny();

			const auto& t = registry.get<Transform>(raw);
			const glm::vec3 worldPos = t._Translation;
			const glm::quat worldRot = glm::normalize(glm::quat(t._Rotation));
			if (!IsFinite(worldPos))
				return removeExistingIfAny();

			descs.clear();
			uint64_t defHash = 0xfedcba9876543210ULL;
			CollectEntityColliderDescs(scene, entity, entity, worldPos, glm::inverse(worldRot), false, descs, defHash);
			if (descs.empty())
				return removeExistingIfAny();

			const uint64_t controllerOwner = ancestor ? uint64_t(ancestor.GetUUID()) : 0;
			defHash = HashCombine(defHash, controllerOwner);
			SetFollowingStatic(uuid, static_cast<bool>(ancestor));
			if (outDesired) outDesired->insert(uuid);
			const uint64_t poseHash = HashVec3(HashVec3(0, worldPos), t._Rotation);
			auto existing = Bodies.find(uuid);
			if (existing != Bodies.end() && existing->second.DefinitionHash == defHash && !existing->second.BodyID.IsInvalid())
			{
				SyncStaticPose(existing->second, t, poseHash);
				return false;
			}
			const bool wasRebuild = (existing != Bodies.end());
			if (wasRebuild)
			{
				DestroyBody(uuid, existing->second, scene);
				Bodies.erase(existing);
				SetFollowingStatic(uuid, static_cast<bool>(ancestor));
			}

			instantiateDescs(descs);
			if (solidShapes.empty() && triggerShapes.empty())
				return wasRebuild;

			const bool hasMixed = !solidShapes.empty() && !triggerShapes.empty();
			const BuiltShapeGroup primaryGroup = !solidShapes.empty()
				? BuildShapeGroup(solidShapes) : BuildShapeGroup(triggerShapes);
			if (!primaryGroup.Shape)
				return wasRebuild;

			JPH::BodyCreationSettings settings(primaryGroup.Shape, ToJoltR(worldPos), ToJoltQuat(worldRot),
				JPH::EMotionType::Static, ObjectLayers::NON_MOVING);
			settings.mIsSensor = primaryGroup.AllTriggers;
			settings.mFriction = std::max(0.0f, primaryGroup.Friction);
			settings.mRestitution = std::clamp(primaryGroup.Restitution, 0.0f, 1.0f);
			settings.mUserData = uuid;

			JPH::BodyID bodyID = CreateBodyDeferredOrImmediate(settings, JPH::EActivation::DontActivate, batch);
			if (bodyID.IsInvalid())
				return wasRebuild;

			++Stats.BodiesCreated;
			if (wasRebuild) ++Stats.BodiesRebuilt;

			const uint32_t rawID = bodyID.GetIndexAndSequenceNumber();
			BodyMetaMap.Insert(rawID, BodyMeta{
				rawID, uuid, primaryGroup.MergedLayer, primaryGroup.MergedMask,
				primaryGroup.AllTriggers, primaryGroup.HasAnySolid, false,
				primaryGroup.Friction, primaryGroup.Restitution,
				primaryGroup.CompoundData, controllerOwner
			});

			JPH::BodyID sensorBodyID;
			if (hasMixed)
			{
				const BuiltShapeGroup sensorGroup = BuildShapeGroup(triggerShapes);
				if (sensorGroup.Shape)
				{
					JPH::BodyCreationSettings sSettings(sensorGroup.Shape, ToJoltR(worldPos), ToJoltQuat(worldRot),
						JPH::EMotionType::Static, ObjectLayers::NON_MOVING);
					sSettings.mIsSensor = true;
					sSettings.mUserData = uuid;
					sensorBodyID = CreateBodyDeferredOrImmediate(sSettings, JPH::EActivation::DontActivate, batch);
					if (!sensorBodyID.IsInvalid())
					{
						const uint32_t sensorRaw = sensorBodyID.GetIndexAndSequenceNumber();
						BodyMetaMap.Insert(sensorRaw, BodyMeta{
							sensorRaw, uuid, sensorGroup.MergedLayer, sensorGroup.MergedMask,
							true, false, false,
							sensorGroup.Friction, sensorGroup.Restitution,
							sensorGroup.CompoundData, controllerOwner
						});
					}
				}
			}

			Bodies[uuid] = {
				bodyID, sensorBodyID, defHash, poseHash, Rigidbody3D::BodyType::Static, false, primaryGroup.AllTriggers, false,
				primaryGroup.MergedLayer, primaryGroup.MergedMask,
				worldPos, worldRot, worldPos, worldRot
			};
			return true;
		}

		void SyncBodies(Scene& scene, PendingBodyBatch& batch)
		{
			auto& registry = scene.m_Registry;
			std::unordered_set<uint64_t> desired;
			std::vector<ColliderDesc> descs;
			std::vector<CollectedShape> solidShapes;
			std::vector<CollectedShape> triggerShapes;
			std::vector<uint64_t> childScratch;

			FollowingStaticBodies.clear();
			FollowingStaticSet.clear();
			ChildToOwnerBody.clear();
			OwnerToChildren.clear();

			for (entt::entity raw : registry.view<ID, Transform, Rigidbody3D>())
			{
				++Stats.ScannedEntities;
				ReconcileBodyEntity(scene, raw, batch, descs, solidShapes, triggerShapes, childScratch, &desired);
			}

			auto scanImplicit = [&](auto tagView) {
				for (entt::entity raw : tagView)
				{
					const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
					if (desired.contains(uuid))
						continue;
					++Stats.ScannedEntities;
					ReconcileBodyEntity(scene, raw, batch, descs, solidShapes, triggerShapes, childScratch, &desired);
				}
			};
			scanImplicit(registry.view<ID, Transform, BoxCollider3D>());
			scanImplicit(registry.view<ID, Transform, SphereCollider3D>());
			scanImplicit(registry.view<ID, Transform, CapsuleCollider3D>());
			scanImplicit(registry.view<ID, Transform, MeshCollider3D>());

			for (auto it = Bodies.begin(); it != Bodies.end();)
			{
				if (!desired.contains(it->first))
				{
					const uint64_t removedUUID = it->first;
					DestroyBody(removedUUID, it->second, scene);
					it = Bodies.erase(it);
					RemoveEntityContactsOnDestroy(removedUUID);
				}
				else
				{
					++it;
				}
			}
		}

		static void ClearCharacterState(CharacterController3D& cc)
		{
			cc.IsGrounded = false;
			cc.GroundNormal = { 0.0f, 1.0f, 0.0f };
			cc.GroundEntity = UUID(0);
			cc.Velocity = { 0.0f, 0.0f, 0.0f };
			cc.CollisionFlags = 0;
		}

		void ReconcileCharacterEntity(Scene& scene, entt::entity raw, std::unordered_set<uint64_t>* outDesired = nullptr)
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

			uint64_t defHash = 0x55aa55aaULL;
			defHash = HashFloat(defHash, radius);
			defHash = HashFloat(defHash, height);
			defHash = HashVec3(defHash, cc->Offset);
			defHash = HashFloat(defHash, slope);
			defHash = HashFloat(defHash, skin);
			defHash = HashFloat(defHash, cc->PushForce);
			defHash = HashCombine(defHash, (uint64_t(cc->CollisionLayer) << 16) | uint64_t(cc->CollisionMask));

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
			const uint16_t charLayer = cc->CollisionLayer ? cc->CollisionLayer : uint16_t(0x0001);
			if (!innerID.IsInvalid())
			{
				const uint32_t innerRaw = innerID.GetIndexAndSequenceNumber();
				BodyMetaMap.Insert(innerRaw, BodyMeta{
					innerRaw, uuid, charLayer, cc->CollisionMask, false, true, true,
					0.5f, 0.0f, nullptr, 0
				});
			}

			Characters[uuid] = {
				character, innerID, defHash, poseHash,
				charLayer, cc->CollisionMask,
				cc->Offset, slope, std::max(0.0f, cc->StepOffset),
				std::max(0.0f, cc->StickToFloorDistance), std::max(0.0f, cc->PushForce),
				glm::vec3(0.0f), false, false,
				worldPos, worldRot, worldPos, worldRot
			};
		}

		void SyncCharacters(Scene& scene)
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

		JPH::Body* LockBodyForConstraint(uint64_t uuid, bool allowWorldFallback, uint32_t& outRawID)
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

		bool ReconcileJointsForEntity(Scene& scene, entt::entity raw)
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

		void SyncJoints(Scene& scene)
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

		void UpdateCharacterState(Scene& scene, uint64_t uuid, CharacterRecord& rec, float dt)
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
			CharacterBodyFilter bodyFilter(BodyMetaMap, uuid, rec.Layer, rec.Mask, innerRaw);
			JPH::DefaultBroadPhaseLayerFilter bpFilter(ObjectVsBroadPhaseFilter, ObjectLayers::MOVING);
			JPH::DefaultObjectLayerFilter objFilter(ObjectLayerPairFilter, ObjectLayers::MOVING);
			CharacterShapeFilter shapeFilter(BodyMetaMap, rec.Layer, rec.Mask);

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

		void ProcessRawContactEvents()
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
				data.RelativeVelocity = ev.RelativeVelocity;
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

		static std::optional<RaycastHit3D> RunShapeCast(const JPH::PhysicsSystem& system,
			const BodyMetaTable& meta,
			const JPH::Shape* shape, const glm::vec3& origin, const glm::quat& rot,
			const glm::vec3& direction, float maxDistance, uint16_t layerMask, bool includeTriggers)
		{
			if (!shape || !IsFinite(origin) || !IsFinite(direction) || !std::isfinite(maxDistance) || maxDistance <= 0.0f)
				return std::nullopt;
			const float len = glm::length(direction);
			if (len <= 1.0e-6f) return std::nullopt;
			const glm::vec3 dir = direction / len;

			const JPH::RMat44 start = JPH::RMat44::sRotationTranslation(ToJoltQuat(rot), ToJoltR(origin));
			JPH::RShapeCast cast = JPH::RShapeCast::sFromWorldTransform(shape, JPH::Vec3::sReplicate(1.0f), start, ToJolt(dir * maxDistance));
			JPH::ShapeCastSettings settings;
			settings.mReturnDeepestPoint = true;
			JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
			QueryBodyFilter bodyFilter(meta, layerMask, includeTriggers);
			QueryShapeFilter shapeFilter(meta, layerMask, includeTriggers);
			system.GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(), collector, {}, {}, bodyFilter, shapeFilter);
			if (!collector.HadHit())
				return std::nullopt;

			const auto& hit = collector.mHit;
			const BodyMeta* hitMeta = meta.Find(hit.mBodyID2.GetIndexAndSequenceNumber());
			if (!hitMeta)
				return std::nullopt;
			const SubShapeMeta sub = ResolveSubShapeMeta(*hitMeta, hit.mSubShapeID2);

			glm::vec3 normal = ToGlm(-hit.mPenetrationAxis);
			if (glm::length(normal) > 1.0e-6f) normal = glm::normalize(normal);
			else normal = glm::vec3(0.0f, 1.0f, 0.0f);

			return RaycastHit3D{
				UUID(hitMeta->EntityUUID),
				ToGlm(hit.mContactPointOn2),
				normal,
				hit.mFraction * maxDistance,
				sub.IsTrigger,
				sub.Layer
			};
		}

		static std::vector<PhysicsQueryHit3D> RunOverlap(const JPH::PhysicsSystem& system,
			const BodyMetaTable& meta,
			const JPH::Shape* shape, const glm::vec3& center, const glm::quat& rot,
			uint16_t layerMask, bool includeTriggers)
		{
			std::vector<PhysicsQueryHit3D> out;
			if (!shape || !IsFinite(center)) return out;
			const JPH::RMat44 transform = JPH::RMat44::sRotationTranslation(ToJoltQuat(rot), ToJoltR(center));
			JPH::CollideShapeSettings settings;
			JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
			QueryBodyFilter bodyFilter(meta, layerMask, includeTriggers);
			QueryShapeFilter shapeFilter(meta, layerMask, includeTriggers);
			system.GetNarrowPhaseQuery().CollideShape(shape, JPH::Vec3::sReplicate(1.0f), transform, settings,
				JPH::RVec3::sZero(), collector, {}, {}, bodyFilter, shapeFilter);

			std::unordered_set<uint64_t> seen;
			for (const auto& hit : collector.mHits)
			{
				const BodyMeta* hitMeta = meta.Find(hit.mBodyID2.GetIndexAndSequenceNumber());
				if (!hitMeta)
					continue;
				const SubShapeMeta sub = ResolveSubShapeMeta(*hitMeta, hit.mSubShapeID2);
				const uint64_t dedupKey = HashCombine(hitMeta->EntityUUID, sub.IsTrigger ? 1ULL : 0ULL);
				if (!seen.insert(dedupKey).second)
					continue;
				out.push_back({ UUID(hitMeta->EntityUUID), sub.IsTrigger, sub.Layer });
			}
			std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return uint64_t(a.Entity) < uint64_t(b.Entity); });
			return out;
		}

		static bool RunCheckOverlap(const JPH::PhysicsSystem& system,
			const BodyMetaTable& meta,
			const JPH::Shape* shape, const glm::vec3& center, const glm::quat& rot,
			uint16_t layerMask, bool includeTriggers)
		{
			if (!shape || !IsFinite(center)) return false;
			const JPH::RMat44 transform = JPH::RMat44::sRotationTranslation(ToJoltQuat(rot), ToJoltR(center));
			JPH::CollideShapeSettings settings;
			JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> collector;
			QueryBodyFilter bodyFilter(meta, layerMask, includeTriggers);
			QueryShapeFilter shapeFilter(meta, layerMask, includeTriggers);
			system.GetNarrowPhaseQuery().CollideShape(shape, JPH::Vec3::sReplicate(1.0f), transform, settings,
				JPH::RVec3::sZero(), collector, {}, {}, bodyFilter, shapeFilter);
			return collector.HadHit();
		}
	};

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

	void Physics3DWorld::ResetStats()
	{
		m_Impl->Stats = {};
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
			TC_Core_Warn("Physics3DWorld::Step reported Jolt update error mask 0x{0:x}", static_cast<uint32_t>(updateErr));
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

	bool Physics3DWorld::MoveCharacter(Scene& scene, UUID entityID, const glm::vec3& displacement, float dt)
	{
		if (!IsFinite(displacement)) return false;
		auto it = m_Impl->Characters.find(uint64_t(entityID));
		if (it == m_Impl->Characters.end() || !it->second.Character) return false;
		const float stepDt = (std::isfinite(dt) && dt > 1.0e-5f) ? dt : std::max(1.0e-4f, m_Impl->DefaultFixedTimestep);
		it->second.PrevPos = it->second.CurrPos;
		it->second.PrevRot = it->second.CurrRot;
		it->second.PendingDisplacement = displacement;
		it->second.HasPendingDisplacement = true;
		it->second.MovedThisStep = true;
		m_Impl->UpdateCharacterState(scene, uint64_t(entityID), it->second, stepDt);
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

	std::optional<RaycastHit3D> Physics3DWorld::Raycast(const glm::vec3& origin, const glm::vec3& direction,
		float maxDistance, uint16_t layerMask, bool includeTriggers) const
	{
		if (!IsFinite(origin) || !IsFinite(direction) || !std::isfinite(maxDistance) || maxDistance <= 0.0f)
			return std::nullopt;
		const float len = glm::length(direction);
		if (len <= 1.0e-6f) return std::nullopt;
		const glm::vec3 dir = direction / len;

		JPH::RRayCast ray(ToJoltR(origin), ToJolt(dir * maxDistance));
		JPH::RayCastSettings raySettings;
		raySettings.mTreatConvexAsSolid = true;
		JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> collector;
		Impl::QueryBodyFilter bodyFilter(m_Impl->BodyMetaMap, layerMask, includeTriggers);
		Impl::QueryShapeFilter shapeFilter(m_Impl->BodyMetaMap, layerMask, includeTriggers);
		m_Impl->PhysicsSystem->GetNarrowPhaseQuery().CastRay(ray, raySettings, collector, {}, {}, bodyFilter, shapeFilter);
		if (!collector.HadHit())
			return std::nullopt;

		const auto& hit = collector.mHit;
		const uint32_t raw = hit.mBodyID.GetIndexAndSequenceNumber();
		const BodyMeta* hitMeta = m_Impl->BodyMetaMap.Find(raw);
		if (!hitMeta)
			return std::nullopt;
		const SubShapeMeta sub = ResolveSubShapeMeta(*hitMeta, hit.mSubShapeID2);

		glm::vec3 normal(0.0f, 1.0f, 0.0f);
		const JPH::RVec3 worldPoint = ray.GetPointOnRay(hit.mFraction);
		{
			JPH::BodyLockRead lock(m_Impl->PhysicsSystem->GetBodyLockInterface(), hit.mBodyID);
			if (lock.Succeeded())
				normal = ToGlm(lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, worldPoint));
		}

		RaycastHit3D out;
		out.Entity = UUID(hitMeta->EntityUUID);
		out.Point = ToGlm(worldPoint);
		out.Normal = normal;
		out.Distance = hit.mFraction * maxDistance;
		out.IsTrigger = sub.IsTrigger;
		out.CollisionLayer = sub.Layer;
		return out;
	}

	std::vector<RaycastHit3D> Physics3DWorld::RaycastAll(const glm::vec3& origin, const glm::vec3& direction,
		float maxDistance, uint16_t layerMask, bool includeTriggers) const
	{
		std::vector<RaycastHit3D> results;
		if (!IsFinite(origin) || !IsFinite(direction) || !std::isfinite(maxDistance) || maxDistance <= 0.0f)
			return results;
		const float len = glm::length(direction);
		if (len <= 1.0e-6f) return results;
		const glm::vec3 dir = direction / len;

		JPH::RRayCast ray(ToJoltR(origin), ToJolt(dir * maxDistance));
		JPH::RayCastSettings raySettings;
		raySettings.mTreatConvexAsSolid = true;
		JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
		Impl::QueryBodyFilter bodyFilter(m_Impl->BodyMetaMap, layerMask, includeTriggers);
		Impl::QueryShapeFilter shapeFilter(m_Impl->BodyMetaMap, layerMask, includeTriggers);
		m_Impl->PhysicsSystem->GetNarrowPhaseQuery().CastRay(ray, raySettings, collector, {}, {}, bodyFilter, shapeFilter);
		collector.Sort();

		std::unordered_set<uint64_t> seen;
		for (const auto& hit : collector.mHits)
		{
			const uint32_t raw = hit.mBodyID.GetIndexAndSequenceNumber();
			const BodyMeta* hitMeta = m_Impl->BodyMetaMap.Find(raw);
			if (!hitMeta)
				continue;
			const SubShapeMeta sub = ResolveSubShapeMeta(*hitMeta, hit.mSubShapeID2);
			const uint64_t dedupKey = HashCombine(hitMeta->EntityUUID, sub.IsTrigger ? 1ULL : 0ULL);
			if (!seen.insert(dedupKey).second)
				continue;

			glm::vec3 normal(0.0f, 1.0f, 0.0f);
			const JPH::RVec3 worldPoint = ray.GetPointOnRay(hit.mFraction);
			{
				JPH::BodyLockRead lock(m_Impl->PhysicsSystem->GetBodyLockInterface(), hit.mBodyID);
				if (lock.Succeeded())
					normal = ToGlm(lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, worldPoint));
			}
			results.push_back({
				UUID(hitMeta->EntityUUID),
				ToGlm(worldPoint),
				normal,
				hit.mFraction * maxDistance,
				sub.IsTrigger,
				sub.Layer
			});
		}
		return results;
	}

	std::optional<RaycastHit3D> Physics3DWorld::SphereCast(const glm::vec3& origin, float radius,
		const glm::vec3& direction, float maxDistance, uint16_t layerMask, bool includeTriggers) const
	{
		JPH::RefConst<JPH::Shape> shape = new JPH::SphereShape(std::max(0.01f, radius));
		return Impl::RunShapeCast(*m_Impl->PhysicsSystem, m_Impl->BodyMetaMap, shape.GetPtr(),
			origin, glm::quat(1, 0, 0, 0), direction, maxDistance, layerMask, includeTriggers);
	}

	std::optional<RaycastHit3D> Physics3DWorld::BoxCast(const glm::vec3& origin, const glm::vec3& halfExtents,
		const glm::vec3& eulerRadians, const glm::vec3& direction, float maxDistance,
		uint16_t layerMask, bool includeTriggers) const
	{
		const glm::vec3 h = glm::max(glm::abs(halfExtents), glm::vec3(0.01f));
		JPH::RefConst<JPH::Shape> shape = new JPH::BoxShape(ToJolt(h));
		return Impl::RunShapeCast(*m_Impl->PhysicsSystem, m_Impl->BodyMetaMap, shape.GetPtr(),
			origin, glm::quat(eulerRadians), direction, maxDistance, layerMask, includeTriggers);
	}

	std::optional<RaycastHit3D> Physics3DWorld::CapsuleCast(const glm::vec3& origin, float radius, float height,
		int32_t directionAxis, const glm::vec3& eulerRadians, const glm::vec3& direction,
		float maxDistance, uint16_t layerMask, bool includeTriggers) const
	{
		JPH::RefConst<JPH::Shape> shape = MakeCapsuleShape(radius, height, std::clamp(directionAxis, 0, 2));
		return Impl::RunShapeCast(*m_Impl->PhysicsSystem, m_Impl->BodyMetaMap, shape.GetPtr(),
			origin, glm::quat(eulerRadians), direction, maxDistance, layerMask, includeTriggers);
	}

	std::vector<PhysicsQueryHit3D> Physics3DWorld::OverlapSphere(const glm::vec3& center, float radius,
		uint16_t layerMask, bool includeTriggers) const
	{
		JPH::RefConst<JPH::Shape> shape = new JPH::SphereShape(std::max(0.01f, radius));
		return Impl::RunOverlap(*m_Impl->PhysicsSystem, m_Impl->BodyMetaMap, shape.GetPtr(),
			center, glm::quat(1, 0, 0, 0), layerMask, includeTriggers);
	}

	std::vector<PhysicsQueryHit3D> Physics3DWorld::OverlapBox(const glm::vec3& center, const glm::vec3& halfExtents,
		const glm::vec3& eulerRadians, uint16_t layerMask, bool includeTriggers) const
	{
		const glm::vec3 h = glm::max(glm::abs(halfExtents), glm::vec3(0.01f));
		JPH::RefConst<JPH::Shape> shape = new JPH::BoxShape(ToJolt(h));
		return Impl::RunOverlap(*m_Impl->PhysicsSystem, m_Impl->BodyMetaMap, shape.GetPtr(),
			center, glm::quat(eulerRadians), layerMask, includeTriggers);
	}

	std::vector<PhysicsQueryHit3D> Physics3DWorld::OverlapCapsule(const glm::vec3& center, float radius, float height,
		int32_t directionAxis, const glm::vec3& eulerRadians, uint16_t layerMask, bool includeTriggers) const
	{
		JPH::RefConst<JPH::Shape> shape = MakeCapsuleShape(radius, height, std::clamp(directionAxis, 0, 2));
		return Impl::RunOverlap(*m_Impl->PhysicsSystem, m_Impl->BodyMetaMap, shape.GetPtr(),
			center, glm::quat(eulerRadians), layerMask, includeTriggers);
	}

	bool Physics3DWorld::CheckSphere(const glm::vec3& center, float radius,
		uint16_t layerMask, bool includeTriggers) const
	{
		++m_Impl->Stats.BoolQueries;
		JPH::SphereShape shape(std::max(0.01f, radius));
		shape.SetEmbedded();
		return Impl::RunCheckOverlap(*m_Impl->PhysicsSystem, m_Impl->BodyMetaMap, &shape,
			center, glm::quat(1, 0, 0, 0), layerMask, includeTriggers);
	}

	bool Physics3DWorld::CheckBox(const glm::vec3& center, const glm::vec3& halfExtents,
		const glm::vec3& eulerRadians, uint16_t layerMask, bool includeTriggers) const
	{
		++m_Impl->Stats.BoolQueries;
		const glm::vec3 h = glm::max(glm::abs(halfExtents), glm::vec3(0.01f));
		JPH::BoxShape shape(ToJolt(h));
		shape.SetEmbedded();
		return Impl::RunCheckOverlap(*m_Impl->PhysicsSystem, m_Impl->BodyMetaMap, &shape,
			center, glm::quat(eulerRadians), layerMask, includeTriggers);
	}

	bool Physics3DWorld::CheckCapsule(const glm::vec3& center, float radius, float height,
		int32_t directionAxis, const glm::vec3& eulerRadians, uint16_t layerMask, bool includeTriggers) const
	{
		++m_Impl->Stats.BoolQueries;
		const float r = std::max(0.01f, radius);
		const float halfCylinder = std::max(0.f, height * .5f - r);
		if (halfCylinder <= 1.e-4f)
		{
			JPH::SphereShape sphere(r);
			sphere.SetEmbedded();
			return Impl::RunCheckOverlap(*m_Impl->PhysicsSystem, m_Impl->BodyMetaMap, &sphere,
				center, glm::quat(eulerRadians), layerMask, includeTriggers);
		}
		JPH::CapsuleShape shape(halfCylinder, r);
		shape.SetEmbedded();
		const auto rotation = glm::quat(eulerRadians) * ToGlmQuat(CapsuleAxisRotation(std::clamp(directionAxis, 0, 2)));
		return Impl::RunCheckOverlap(*m_Impl->PhysicsSystem, m_Impl->BodyMetaMap, &shape,
			center, rotation, layerMask, includeTriggers);
	}

}
