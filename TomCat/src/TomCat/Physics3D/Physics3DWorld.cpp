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
#include <Jolt/Physics/Collision/Shape/MutableCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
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
#include <cmath>
#include <cstdarg>
#include <cstring>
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

		struct BodyMeta
		{
			uint64_t EntityUUID = 0;
			uint16_t Layer = 0x0001;
			uint16_t Mask = 0xFFFF;
			bool IsTrigger = false;
			bool HasAnySolid = true;
			bool IsCharacterInner = false;
			JPH::RefConst<JPH::CompoundShape> Compound;
			std::vector<SubShapeMeta> SubShapes;
			uint64_t ControllerOwner = 0;

			uint64_t CollisionOwner() const { return ControllerOwner ? ControllerOwner : EntityUUID; }
		};

		SubShapeMeta ResolveSubShapeMeta(const BodyMeta& meta, const JPH::SubShapeID& subShapeID)
		{
			if (meta.Compound && !meta.SubShapes.empty() && meta.Compound->IsSubShapeIDValid(subShapeID))
			{
				JPH::SubShapeID remainder;
				const uint32_t idx = meta.Compound->GetSubShapeIndexFromID(subShapeID, remainder);
				if (idx < meta.SubShapes.size())
					return meta.SubShapes[idx];
			}
			if (!meta.SubShapes.empty())
				return meta.SubShapes[0];
			return { meta.Layer, meta.Mask, meta.IsTrigger };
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

		struct MeshShapeCacheKey
		{
			uint64_t Handle = 0;
			int32_t Primitive = 0;
			uint64_t Revision = 0;
			bool Convex = false;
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

				const auto it1 = m_Owner.StepBodyMeta.find(id1);
				const auto it2 = m_Owner.StepBodyMeta.find(id2);
				if (it1 != m_Owner.StepBodyMeta.end() && it2 != m_Owner.StepBodyMeta.end())
				{
					if (it1->second.CollisionOwner() == it2->second.CollisionOwner())
						return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
					const bool hasCompound = (it1->second.Compound != nullptr) || (it2->second.Compound != nullptr);
					const SubShapeMeta sub1 = ResolveSubShapeMeta(it1->second, collisionResult.mSubShapeID1);
					const SubShapeMeta sub2 = ResolveSubShapeMeta(it2->second, collisionResult.mSubShapeID2);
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
				const auto it1 = m_Owner.StepBodyMeta.find(ev.BodyA);
				const auto it2 = m_Owner.StepBodyMeta.find(ev.BodyB);
				if (it1 != m_Owner.StepBodyMeta.end() && it2 != m_Owner.StepBodyMeta.end())
				{
					const SubShapeMeta sub1 = ResolveSubShapeMeta(it1->second, manifold.mSubShapeID1);
					const SubShapeMeta sub2 = ResolveSubShapeMeta(it2->second, manifold.mSubShapeID2);
					isTrigger = isTrigger || sub1.IsTrigger || sub2.IsTrigger;
					// Match Jolt's default combination rules, using the actual contacting leaves.
					const float f1 = it1->second.IsCharacterInner ? body1.GetFriction() : sub1.Friction;
					const float f2 = it2->second.IsCharacterInner ? body2.GetFriction() : sub2.Friction;
					const float r1 = it1->second.IsCharacterInner ? body1.GetRestitution() : sub1.Restitution;
					const float r2 = it2->second.IsCharacterInner ? body2.GetRestitution() : sub2.Restitution;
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
			QueryBodyFilter(const std::unordered_map<uint32_t, BodyMeta>& meta,
				uint16_t layerMask, bool includeTriggers, uint32_t ignoreBodyRaw = 0xFFFFFFFFu)
				: m_Meta(meta), m_LayerMask(layerMask), m_IncludeTriggers(includeTriggers), m_IgnoreBodyRaw(ignoreBodyRaw) {}

			bool ShouldCollide(const JPH::BodyID& bodyID) const override
			{
				const uint32_t raw = bodyID.GetIndexAndSequenceNumber();
				if (raw == m_IgnoreBodyRaw)
					return false;
				const auto it = m_Meta.find(raw);
				if (it == m_Meta.end())
					return true;
				if (!m_IncludeTriggers && !it->second.HasAnySolid)
					return false;
				return (it->second.Layer & m_LayerMask) != 0;
			}

			bool ShouldCollideLocked(const JPH::Body& body) const override
			{
				return ShouldCollide(body.GetID());
			}

		private:
			const std::unordered_map<uint32_t, BodyMeta>& m_Meta;
			uint16_t m_LayerMask;
			bool m_IncludeTriggers;
			uint32_t m_IgnoreBodyRaw;
		};

		class QueryShapeFilter final : public JPH::ShapeFilter
		{
		public:
			QueryShapeFilter(const std::unordered_map<uint32_t, BodyMeta>& meta,
				uint16_t layerMask, bool includeTriggers)
				: m_Meta(meta), m_LayerMask(layerMask), m_IncludeTriggers(includeTriggers) {}

			bool ShouldCollide(const JPH::Shape* inShape2, const JPH::SubShapeID& inSubShapeIDOfShape2) const override
			{
				if (inShape2 && inShape2->GetType() == JPH::EShapeType::Compound)
					return true;
				const auto it = m_Meta.find(mBodyID2.GetIndexAndSequenceNumber());
				if (it == m_Meta.end())
					return true;
				const SubShapeMeta sub = ResolveSubShapeMeta(it->second, inSubShapeIDOfShape2);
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
			const std::unordered_map<uint32_t, BodyMeta>& m_Meta;
			uint16_t m_LayerMask;
			bool m_IncludeTriggers;
		};

		class CharacterBodyFilter final : public JPH::BodyFilter
		{
		public:
			CharacterBodyFilter(const std::unordered_map<uint32_t, BodyMeta>& meta,
				uint64_t selfEntityUUID, uint16_t selfLayer, uint16_t selfMask, uint32_t innerBodyRaw)
				: m_Meta(meta), m_SelfUUID(selfEntityUUID), m_Layer(selfLayer), m_Mask(selfMask), m_InnerRaw(innerBodyRaw) {}

			bool ShouldCollide(const JPH::BodyID& bodyID) const override
			{
				const uint32_t raw = bodyID.GetIndexAndSequenceNumber();
				if (raw == m_InnerRaw)
					return false;
				const auto it = m_Meta.find(raw);
				if (it == m_Meta.end())
					return true;
				if (it->second.CollisionOwner() == m_SelfUUID)
					return false;
				if (!it->second.HasAnySolid)
					return false; // Triggers do not physically block character movement
				return LayersMatch(m_Layer, m_Mask, it->second.Layer, it->second.Mask);
			}

			bool ShouldCollideLocked(const JPH::Body& body) const override
			{
				return ShouldCollide(body.GetID());
			}

		private:
			const std::unordered_map<uint32_t, BodyMeta>& m_Meta;
			uint64_t m_SelfUUID;
			uint16_t m_Layer;
			uint16_t m_Mask;
			uint32_t m_InnerRaw;
		};

		class CharacterShapeFilter final : public JPH::ShapeFilter
		{
		public:
			CharacterShapeFilter(const std::unordered_map<uint32_t, BodyMeta>& meta,
				uint16_t selfLayer, uint16_t selfMask)
				: m_Meta(meta), m_Layer(selfLayer), m_Mask(selfMask) {}

			bool ShouldCollide(const JPH::Shape* inShape2, const JPH::SubShapeID& inSubShapeIDOfShape2) const override
			{
				if (inShape2 && inShape2->GetType() == JPH::EShapeType::Compound)
					return true;
				const auto it = m_Meta.find(mBodyID2.GetIndexAndSequenceNumber());
				if (it == m_Meta.end())
					return true;
				const SubShapeMeta sub = ResolveSubShapeMeta(it->second, inSubShapeIDOfShape2);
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
			const std::unordered_map<uint32_t, BodyMeta>& m_Meta;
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

		static void ApplyPose(Scene& scene, Entity entity, const glm::vec3& position,
			const glm::quat& rotation, uint64_t& poseHash)
		{
			const auto& t = entity.GetComponent<Transform>();
			const auto euler = glm::eulerAngles(rotation);
			if (t._Translation != position || t._Rotation != euler)
			{
				if (!scene.SetWorldTransform(entity, position, euler, t._Scale))
					return;
			}
			poseHash = HashVec3(HashVec3(0, t._Translation), t._Rotation);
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
			for (UUID id : scene.GetChildrenUUIDs(parent))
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

		std::unordered_map<uint32_t, BodyMeta> BodyMetaMap;
		std::unordered_map<uint32_t, BodyMeta> StepBodyMeta;
		std::unordered_set<uint64_t> DisabledPairs;
		std::unordered_set<uint64_t> StepDisabledPairs;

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

		std::unordered_map<MeshShapeCacheKey, JPH::RefConst<JPH::Shape>, MeshShapeCacheKeyHash> MeshShapeCache;
		uint64_t LastImportRevision = ~uint64_t(0);
		float DefaultFixedTimestep = 1.0f / 60.0f;
		bool BroadPhaseDirty = false;

		explicit Impl(const Physics3DSettings& settings) : Settings(settings)
		{
			Physics3DWorld::EnsureGlobalInitialized();
#ifdef TC_PLATFORM_WEB
			TempAllocator = std::make_unique<JPH::TempAllocatorImplWithMallocFallback>(8 * 1024 * 1024);
			JobSystem = std::make_unique<JPH::JobSystemSingleThreaded>(JPH::cMaxPhysicsJobs);
			constexpr JPH::uint cMaxBodies = 8192;
			constexpr JPH::uint cNumBodyMutexes = 0;
			constexpr JPH::uint cMaxBodyPairs = 8192;
			constexpr JPH::uint cMaxContactConstraints = 2048;
#else
			TempAllocator = std::make_unique<JPH::TempAllocatorImplWithMallocFallback>(32 * 1024 * 1024);
			const int hw = static_cast<int>(std::thread::hardware_concurrency());
			const int threads = settings.WorkerThreads > 0
				? std::clamp(settings.WorkerThreads, 1, 16)
				: std::clamp(hw > 1 ? hw - 1 : 1, 1, 8);
			JobSystem = std::make_unique<JPH::JobSystemThreadPool>(
				JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, threads);
			constexpr JPH::uint cMaxBodies = 65536;
			constexpr JPH::uint cNumBodyMutexes = 0;
			constexpr JPH::uint cMaxBodyPairs = 65536;
			constexpr JPH::uint cMaxContactConstraints = 10240;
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
			BodyMetaMap.clear();
			MeshShapeCache.clear();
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
			DisabledPairs.clear();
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
		}

		MeshShapeCacheKey ResolveMeshKey(Entity entity, const MeshCollider3D& collider,
			const glm::vec3& worldScale, bool forceConvex, uint64_t importRev) const
		{
			const auto source = ReadMeshColliderSource(collider,
				entity.HasComponent<MeshComponent>() ? &entity.GetComponent<MeshComponent>() : nullptr);
			const glm::vec3 absScale = glm::max(glm::abs(worldScale), glm::vec3(1.0e-4f));
			const bool useConvex = collider.Convex || forceConvex;
			return MeshShapeCacheKey{
				source.Handle, source.Primitive, importRev, useConvex,
				static_cast<int32_t>(std::round(absScale.x * 1000.0f)),
				static_cast<int32_t>(std::round(absScale.y * 1000.0f)),
				static_cast<int32_t>(std::round(absScale.z * 1000.0f))
			};
		}

		JPH::RefConst<JPH::Shape> BuildMeshShapeFromKey(const MeshShapeCacheKey& key,
			const glm::vec3& worldScale, float density)
		{
			auto& assets = AssetManager::Get();
			if (LastImportRevision != key.Revision)
			{
				MeshShapeCache.clear();
				LastImportRevision = key.Revision;
			}
			if (auto it = MeshShapeCache.find(key); it != MeshShapeCache.end())
				return it->second;

			const glm::vec3 absScale = glm::max(glm::abs(worldScale), glm::vec3(1.0e-4f));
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

			JPH::RefConst<JPH::Shape> shape;
			if (key.Convex)
			{
				JPH::Array<JPH::Vec3> points;
				points.reserve(vertices.size());
				for (const auto& v : vertices)
					points.push_back(JPH::Vec3(v.Position.x * absScale.x, v.Position.y * absScale.y, v.Position.z * absScale.z));
				JPH::ConvexHullShapeSettings hullSettings(points);
				hullSettings.mDensity = std::max(0.001f, density);
				auto res = hullSettings.Create();
				if (res.IsValid())
				{
					shape = res.Get();
				}
				else
				{
					glm::vec3 lo(1e30f), hi(-1e30f);
					for (const auto& v : vertices)
					{
						const glm::vec3 p = v.Position * absScale;
						lo = glm::min(lo, p);
						hi = glm::max(hi, p);
					}
					const glm::vec3 half = glm::max((hi - lo) * 0.5f, glm::vec3(0.01f));
					shape = new JPH::BoxShape(ToJolt(half));
				}
			}
			else
			{
				JPH::VertexList jVerts;
				jVerts.reserve(vertices.size());
				for (const auto& v : vertices)
					jVerts.push_back(JPH::Float3(v.Position.x * absScale.x, v.Position.y * absScale.y, v.Position.z * absScale.z));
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
					shape = res.Get();
			}

			if (shape)
				MeshShapeCache.emplace(key, shape);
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
			uint64_t importRev, std::vector<ColliderDesc>& out, uint64_t& hash)
		{
			if (!current || !scene.IsActiveInHierarchy(current))
				return;
			if (current != owner && ((current.HasComponent<Rigidbody3D>() && current.GetComponent<Rigidbody3D>().Enabled)
				|| (current.HasComponent<CharacterController3D>() && current.GetComponent<CharacterController3D>().Enabled)))
				return;

			const auto& t = current.GetComponent<Transform>();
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
				const auto& c = current.GetComponent<BoxCollider3D>();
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
				const auto& c = current.GetComponent<SphereCollider3D>();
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
				const auto& c = current.GetComponent<CapsuleCollider3D>();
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
				const auto& c = current.GetComponent<MeshCollider3D>();
				if (c.Enabled)
				{
					const MeshShapeCacheKey key = ResolveMeshKey(current, c, worldScale, forceConvex, importRev);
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
			if (owner.HasComponent<Rigidbody3D>() && owner.GetComponent<Rigidbody3D>().Enabled)
			{
				for (UUID childUUID : scene.GetChildrenUUIDs(current))
				{
					Entity child = scene.FindEntityByUUID(childUUID);
					if (child)
						CollectEntityColliderDescs(scene, owner, child, ownerPos, ownerInvRot, forceConvex, importRev, out, hash);
				}
			}
		}

		struct BuiltShapeGroup
		{
			JPH::RefConst<JPH::Shape> Shape;
			JPH::RefConst<JPH::CompoundShape> Compound;
			std::vector<SubShapeMeta> SubShapes;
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

			if (shapes.size() == 1 && glm::length(shapes[0].LocalPos) < 1.0e-5f
				&& std::abs(shapes[0].LocalRot.w) > 0.99999f)
			{
				group.Shape = shapes[0].Shape;
			}
			else
			{
				JPH::MutableCompoundShapeSettings compound;
				for (const auto& s : shapes)
					compound.AddShape(ToJolt(s.LocalPos), ToJoltQuat(s.LocalRot), s.Shape);
				auto res = compound.Create();
				if (res.IsValid())
				{
					group.Shape = res.Get();
					if (group.Shape && group.Shape->GetType() == JPH::EShapeType::Compound)
						group.Compound = static_cast<const JPH::CompoundShape*>(group.Shape.GetPtr());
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
			group.Friction = shapes[0].Friction;
			group.Restitution = shapes[0].Restitution;
			group.SubShapes.reserve(shapes.size());
			for (const auto& s : shapes)
			{
				const uint16_t layer = s.Layer ? s.Layer : uint16_t(0x0001);
				group.SubShapes.push_back({ layer, s.Mask, s.IsTrigger, std::max(0.0f, s.Friction),
					std::clamp(s.Restitution, 0.0f, 1.0f) });
				group.AllTriggers &= s.IsTrigger;
				group.HasAnySolid |= !s.IsTrigger;
				group.MergedLayer |= layer;
				group.MergedMask |= s.Mask;
			}
			if (group.MergedLayer == 0)
				group.MergedLayer = 0x0001;
			return group;
		}

		Entity NearestPhysicsAncestor(Scene& scene, Entity entity, bool includeStatic = true) const
		{
			for (Entity p = scene.GetParent(entity); p; p = scene.GetParent(p))
			{
				if (p.HasComponent<CharacterController3D>() && p.GetComponent<CharacterController3D>().Enabled)
					return p;
				if (p.HasComponent<Rigidbody3D>())
				{
					const auto& rb = p.GetComponent<Rigidbody3D>();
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
			if (!rec.BodyID.IsInvalid())
			{
				const uint32_t raw = rec.BodyID.GetIndexAndSequenceNumber();
				bi.RemoveBody(rec.BodyID);
				bi.DestroyBody(rec.BodyID);
				BodyMetaMap.erase(raw);
				rec.BodyID = JPH::BodyID();
			}
			if (!rec.SensorBodyID.IsInvalid())
			{
				const uint32_t raw = rec.SensorBodyID.GetIndexAndSequenceNumber();
				bi.RemoveBody(rec.SensorBodyID);
				bi.DestroyBody(rec.SensorBodyID);
				BodyMetaMap.erase(raw);
				rec.SensorBodyID = JPH::BodyID();
			}
			if (Entity e = scene.FindEntityByUUID(UUID(uuid)); e && e.HasComponent<Rigidbody3D>())
				e.GetComponent<Rigidbody3D>().RuntimeBodyID = 0xFFFFFFFFu;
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

		void SyncBodies(Scene& scene)
		{
			auto& registry = scene.GetRegistry();
			auto& bi = PhysicsSystem->GetBodyInterface();
			const uint64_t importRev = AssetManager::Get().GetImportRevision();
			if (LastImportRevision != importRev)
			{
				MeshShapeCache.clear();
				LastImportRevision = importRev;
			}
			std::unordered_set<uint64_t> desired;
			std::vector<ColliderDesc> descs;
			std::vector<CollectedShape> solidShapes;
			std::vector<CollectedShape> triggerShapes;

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

			FollowingStaticBodies.clear();
			// Pass 1: Explicit Rigidbody3D entities
			for (entt::entity raw : registry.view<ID, Transform, Rigidbody3D>())
			{
				Entity entity(raw, &scene);
				auto& rb = registry.get<Rigidbody3D>(raw);
				if (!rb.Enabled || !scene.IsActiveInHierarchy(entity) || (entity.HasComponent<CharacterController3D>() && entity.GetComponent<CharacterController3D>().Enabled))
				{
					rb.RuntimeBodyID = 0xFFFFFFFFu;
					continue;
				}
				const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
				const auto& t = registry.get<Transform>(raw);
				const glm::vec3 worldPos = t._Translation;
				const glm::quat worldRot = glm::normalize(glm::quat(t._Rotation));
				if (!IsFinite(worldPos))
					continue;

				if (rb.Type == Rigidbody3D::BodyType::Static && NearestPhysicsAncestor(scene, entity, false))
					FollowingStaticBodies.emplace_back(uuid);

				const bool forceConvex = (rb.Type == Rigidbody3D::BodyType::Dynamic);
				const JPH::EAllowedDOFs allowedDOFs = BuildAllowedDOFs(rb);
				descs.clear();
				uint64_t defHash = 0x123456789abcdef0ULL;
				defHash = HashCombine(defHash, static_cast<uint64_t>(rb.Type));
				defHash = HashFloat(defHash, rb.Mass);
				defHash = HashFloat(defHash, rb.LinearDamping);
				defHash = HashFloat(defHash, rb.AngularDamping);
				defHash = HashFloat(defHash, rb.GravityScale);
				defHash = HashCombine(defHash, static_cast<uint64_t>(rb.CollisionDetection));
				defHash = HashCombine(defHash, static_cast<uint64_t>(allowedDOFs));
				defHash = HashCombine(defHash, rb.AllowSleep ? 1ULL : 0ULL);

				CollectEntityColliderDescs(scene, entity, entity, worldPos, glm::inverse(worldRot), forceConvex, importRev, descs, defHash);
				if (descs.empty())
					defHash = HashCombine(defHash, 999ULL);

				desired.insert(uuid);
				const uint64_t poseHash = HashVec3(HashVec3(0, worldPos), t._Rotation);

				auto existing = Bodies.find(uuid);
				if (existing != Bodies.end() && existing->second.DefinitionHash == defHash && !existing->second.BodyID.IsInvalid())
				{
					rb.RuntimeBodyID = existing->second.BodyID.GetIndexAndSequenceNumber();
					if (existing->second.PoseHash != poseHash)
					{
						const JPH::EActivation act = (rb.Type == Rigidbody3D::BodyType::Static || existing->second.AllDOFsFrozen)
							? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
						bi.SetPositionAndRotation(existing->second.BodyID, ToJoltR(worldPos), ToJoltQuat(worldRot), act);
						if (!existing->second.SensorBodyID.IsInvalid())
							bi.SetPositionAndRotation(existing->second.SensorBodyID, ToJoltR(worldPos), ToJoltQuat(worldRot),
								rb.Type == Rigidbody3D::BodyType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
						existing->second.PoseHash = poseHash;
						existing->second.PrevPos = existing->second.CurrPos = worldPos;
						existing->second.PrevRot = existing->second.CurrRot = worldRot;
					}
					continue;
				}

				// Preserve velocity across shape/property rebuilds (except when transitioning out of all-frozen)
				KinematicMotion previousMotion;
				JPH::Vec3 prevLinVel = JPH::Vec3::sZero();
				JPH::Vec3 prevAngVel = JPH::Vec3::sZero();
				if (existing != Bodies.end() && !existing->second.BodyID.IsInvalid())
				{
					if (existing->second.MotionType == Rigidbody3D::BodyType::Kinematic)
					{
						// The Jolt velocities may currently represent a one-step sweep.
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
				}

				instantiateDescs(descs);
				bool isEmptyPlaceholder = false;
				if (solidShapes.empty() && triggerShapes.empty())
				{
					// Allow rigidbody without colliders (e.g. joint anchor) via EmptyShape.
					solidShapes.push_back({ new JPH::EmptyShape(), glm::vec3(0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
						false, 0x0001, 0xFFFF, 0.5f, 0.0f, 1.0f });
					isEmptyPlaceholder = true;
				}

				const bool hasMixed = !solidShapes.empty() && !triggerShapes.empty();
				const BuiltShapeGroup primaryGroup = !solidShapes.empty()
					? BuildShapeGroup(solidShapes) : BuildShapeGroup(triggerShapes);
				if (!primaryGroup.Shape)
					continue;

				const bool allFrozen = (rb.Type == Rigidbody3D::BodyType::Dynamic && allowedDOFs == JPH::EAllowedDOFs::None);
				const JPH::EMotionType motion = allFrozen
					? JPH::EMotionType::Kinematic
					: (rb.Type == Rigidbody3D::BodyType::Dynamic ? JPH::EMotionType::Dynamic
						: (rb.Type == Rigidbody3D::BodyType::Kinematic ? JPH::EMotionType::Kinematic : JPH::EMotionType::Static));
				const JPH::ObjectLayer objLayer = (motion == JPH::EMotionType::Static)
					? ObjectLayers::NON_MOVING : ObjectLayers::MOVING;

				JPH::BodyCreationSettings settings(primaryGroup.Shape, ToJoltR(worldPos), ToJoltQuat(worldRot), motion, objLayer);
				settings.mIsSensor = primaryGroup.AllTriggers;
				settings.mFriction = std::max(0.0f, primaryGroup.Friction);
				settings.mRestitution = std::clamp(primaryGroup.Restitution, 0.0f, 1.0f);
				settings.mLinearDamping = std::max(0.0f, rb.LinearDamping);
				settings.mAngularDamping = std::max(0.0f, rb.AngularDamping);
				settings.mGravityFactor = rb.GravityScale;
				settings.mAllowSleeping = rb.AllowSleep;
				settings.mAllowedDOFs = allFrozen ? JPH::EAllowedDOFs::All : allowedDOFs;
				settings.mMotionQuality = rb.CollisionDetection == Rigidbody3D::CollisionDetectionMode::Continuous
					? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
				if (motion == JPH::EMotionType::Kinematic || primaryGroup.AllTriggers)
					settings.mCollideKinematicVsNonDynamic = true;
				if (motion == JPH::EMotionType::Dynamic)
				{
					const float mass = rb.Mass > 0.0f ? rb.Mass : 1.0f;
					if (isEmptyPlaceholder)
					{
						settings.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
						settings.mMassPropertiesOverride.mMass = mass;
						settings.mMassPropertiesOverride.mInertia = JPH::Mat44::sScale(mass);
					}
					else if (rb.Mass > 0.0f)
					{
						settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
						settings.mMassPropertiesOverride.mMass = rb.Mass;
					}
				}
				settings.mUserData = uuid;

				JPH::BodyID bodyID = bi.CreateAndAddBody(settings,
					(motion == JPH::EMotionType::Static || allFrozen) ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
				if (bodyID.IsInvalid())
					continue;

				if (motion != JPH::EMotionType::Static && !allFrozen
					&& (prevLinVel.LengthSq() > 0.0f || prevAngVel.LengthSq() > 0.0f))
				{
					bi.SetLinearVelocity(bodyID, prevLinVel);
					bi.SetAngularVelocity(bodyID, prevAngVel);
				}

				const uint32_t rawID = bodyID.GetIndexAndSequenceNumber();
				rb.RuntimeBodyID = rawID;
				BodyMetaMap[rawID] = {
					uuid, primaryGroup.MergedLayer, primaryGroup.MergedMask,
					primaryGroup.AllTriggers, primaryGroup.HasAnySolid, false,
					primaryGroup.Compound, primaryGroup.SubShapes
				};

				JPH::BodyID sensorBodyID;
				if (hasMixed)
				{
					const BuiltShapeGroup sensorGroup = BuildShapeGroup(triggerShapes);
					if (sensorGroup.Shape)
					{
						const JPH::EMotionType sensorMotion = (rb.Type == Rigidbody3D::BodyType::Static)
							? JPH::EMotionType::Static : JPH::EMotionType::Kinematic;
						const JPH::ObjectLayer sensorObjLayer = (sensorMotion == JPH::EMotionType::Static)
							? ObjectLayers::NON_MOVING : ObjectLayers::MOVING;
						JPH::BodyCreationSettings sSettings(sensorGroup.Shape, ToJoltR(worldPos), ToJoltQuat(worldRot),
							sensorMotion, sensorObjLayer);
						sSettings.mIsSensor = true;
						sSettings.mCollideKinematicVsNonDynamic = true;
						sSettings.mAllowSleeping = rb.AllowSleep;
						sSettings.mUserData = uuid;
						sensorBodyID = bi.CreateAndAddBody(sSettings,
							sensorMotion == JPH::EMotionType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
						if (!sensorBodyID.IsInvalid())
						{
							BodyMetaMap[sensorBodyID.GetIndexAndSequenceNumber()] = {
								uuid, sensorGroup.MergedLayer, sensorGroup.MergedMask,
								true, false, false,
								sensorGroup.Compound, sensorGroup.SubShapes
							};
						}
					}
				}

				Bodies[uuid] = {
					bodyID, sensorBodyID, defHash, poseHash, rb.Type, true, primaryGroup.AllTriggers, allFrozen,
					primaryGroup.MergedLayer, primaryGroup.MergedMask,
					worldPos, worldRot, worldPos, worldRot
				};
				if (rb.Type == Rigidbody3D::BodyType::Kinematic)
				{
					auto& body = Bodies[uuid];
					previousMotion.LinearAfterTarget = ToGlm(prevLinVel);
					previousMotion.AngularAfterTarget = ToGlm(prevAngVel);
					body.Kinematic = previousMotion;
					if (body.HasKinematicTarget())
						DriveKinematicTarget(body, DefaultFixedTimestep);
				}
				BroadPhaseDirty = true;
			}

			// Pass 2: Implicit static bodies (colliders without an owning rigidbody or local controller)
			auto scanImplicit = [&](auto tagView) {
				for (entt::entity raw : tagView)
				{
					Entity entity(raw, &scene);
					const uint64_t uuid = uint64_t(entity.GetUUID());
					if (desired.contains(uuid))
						continue;
					if (!scene.IsActiveInHierarchy(entity))
						continue;
					if (entity.HasComponent<Rigidbody3D>() && entity.GetComponent<Rigidbody3D>().Enabled)
						continue;
					if (entity.HasComponent<CharacterController3D>() && entity.GetComponent<CharacterController3D>().Enabled)
						continue;
					// A controller owns its capsule only. Its collider-only children follow it as implicit statics.
					Entity ancestor = NearestPhysicsAncestor(scene, entity);
					if (ancestor && !(ancestor.HasComponent<CharacterController3D>() && ancestor.GetComponent<CharacterController3D>().Enabled))
						continue;

					const auto& t = entity.GetComponent<Transform>();
					const glm::vec3 worldPos = t._Translation;
					const glm::quat worldRot = glm::normalize(glm::quat(t._Rotation));
					if (!IsFinite(worldPos))
						continue;

					descs.clear();
					uint64_t defHash = 0xfedcba9876543210ULL;
					CollectEntityColliderDescs(scene, entity, entity, worldPos, glm::inverse(worldRot), false, importRev, descs, defHash);
					if (descs.empty())
						continue;

					const uint64_t controllerOwner = ancestor ? uint64_t(ancestor.GetUUID()) : 0;
					// Rebuild on reparent so cached Jolt contact pairs also use the new owner.
					defHash = HashCombine(defHash, controllerOwner);
					if (ancestor)
						FollowingStaticBodies.emplace_back(uuid);
					desired.insert(uuid);
					const uint64_t poseHash = HashVec3(HashVec3(0, worldPos), t._Rotation);
					auto existing = Bodies.find(uuid);
					if (existing != Bodies.end() && existing->second.DefinitionHash == defHash && !existing->second.BodyID.IsInvalid())
					{
						SyncStaticPose(existing->second, t, poseHash);
						continue;
					}
					if (existing != Bodies.end())
					{
						DestroyBody(uuid, existing->second, scene);
						Bodies.erase(existing);
					}

					instantiateDescs(descs);
					if (solidShapes.empty() && triggerShapes.empty())
						continue;

					const bool hasMixed = !solidShapes.empty() && !triggerShapes.empty();
					const BuiltShapeGroup primaryGroup = !solidShapes.empty()
						? BuildShapeGroup(solidShapes) : BuildShapeGroup(triggerShapes);
					if (!primaryGroup.Shape)
						continue;

					JPH::BodyCreationSettings settings(primaryGroup.Shape, ToJoltR(worldPos), ToJoltQuat(worldRot),
						JPH::EMotionType::Static, ObjectLayers::NON_MOVING);
					settings.mIsSensor = primaryGroup.AllTriggers;
					settings.mFriction = std::max(0.0f, primaryGroup.Friction);
					settings.mRestitution = std::clamp(primaryGroup.Restitution, 0.0f, 1.0f);
					settings.mUserData = uuid;

					JPH::BodyID bodyID = bi.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
					if (bodyID.IsInvalid())
						continue;

					const uint32_t rawID = bodyID.GetIndexAndSequenceNumber();
					BodyMetaMap[rawID] = {
						uuid, primaryGroup.MergedLayer, primaryGroup.MergedMask,
						primaryGroup.AllTriggers, primaryGroup.HasAnySolid, false,
						primaryGroup.Compound, primaryGroup.SubShapes, controllerOwner
					};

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
							sensorBodyID = bi.CreateAndAddBody(sSettings, JPH::EActivation::DontActivate);
							if (!sensorBodyID.IsInvalid())
							{
								BodyMetaMap[sensorBodyID.GetIndexAndSequenceNumber()] = {
									uuid, sensorGroup.MergedLayer, sensorGroup.MergedMask,
									true, false, false,
									sensorGroup.Compound, sensorGroup.SubShapes, controllerOwner
								};
							}
						}
					}

					Bodies[uuid] = {
						bodyID, sensorBodyID, defHash, poseHash, Rigidbody3D::BodyType::Static, false, primaryGroup.AllTriggers, false,
						primaryGroup.MergedLayer, primaryGroup.MergedMask,
						worldPos, worldRot, worldPos, worldRot
					};
					BroadPhaseDirty = true;
				}
			};
			scanImplicit(registry.view<ID, Transform, BoxCollider3D>());
			scanImplicit(registry.view<ID, Transform, SphereCollider3D>());
			scanImplicit(registry.view<ID, Transform, CapsuleCollider3D>());
			scanImplicit(registry.view<ID, Transform, MeshCollider3D>());

			// Prune removed/disabled bodies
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

		void SyncCharacters(Scene& scene)
		{
			auto& registry = scene.GetRegistry();
			std::unordered_set<uint64_t> desired;

			for (entt::entity raw : registry.view<ID, Transform, CharacterController3D>())
			{
				Entity entity(raw, &scene);
				auto& cc = registry.get<CharacterController3D>(raw);
				if (!cc.Enabled || !scene.IsActiveInHierarchy(entity))
					continue;

				const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
				const auto& t = registry.get<Transform>(raw);
				const glm::vec3 worldPos = t._Translation;
				const glm::quat worldRot = glm::normalize(glm::quat(t._Rotation));
				if (!IsFinite(worldPos))
					continue;

				desired.insert(uuid);
				const float radius = std::max(0.05f, cc.Radius);
				const float height = std::max(2.0f * radius, cc.Height);
				const float skin = std::clamp(cc.SkinWidth, 0.001f, 0.2f);
				const float slope = std::clamp(cc.SlopeLimit, 0.0f, 89.0f);

				uint64_t defHash = 0x55aa55aaULL;
				defHash = HashFloat(defHash, radius);
				defHash = HashFloat(defHash, height);
				defHash = HashVec3(defHash, cc.Offset);
				defHash = HashFloat(defHash, slope);
				defHash = HashFloat(defHash, skin);
				defHash = HashFloat(defHash, cc.PushForce);
				defHash = HashCombine(defHash, (uint64_t(cc.CollisionLayer) << 16) | uint64_t(cc.CollisionMask));

				const uint64_t poseHash = HashVec3(HashVec3(0, worldPos), t._Rotation);
				auto existing = Characters.find(uuid);
				if (existing != Characters.end() && existing->second.DefinitionHash == defHash && existing->second.Character)
				{
					existing->second.StepOffset = std::max(0.0f, cc.StepOffset);
					existing->second.StickToFloorDistance = std::max(0.0f, cc.StickToFloorDistance);
					existing->second.SlopeLimit = slope;
					existing->second.PushForce = std::max(0.0f, cc.PushForce);
					if (existing->second.PoseHash != poseHash)
					{
						existing->second.Character->SetPosition(ToJoltR(worldPos + cc.Offset));
						existing->second.Character->SetRotation(ToJoltQuat(worldRot));
						existing->second.PoseHash = poseHash;
						existing->second.PrevPos = existing->second.CurrPos = worldPos;
						existing->second.PrevRot = existing->second.CurrRot = worldRot;
					}
					continue;
				}

				if (existing != Characters.end())
				{
					if (!existing->second.InnerBodyID.IsInvalid())
						BodyMetaMap.erase(existing->second.InnerBodyID.GetIndexAndSequenceNumber());
					Characters.erase(existing);
				}

				auto capsule = MakeCapsuleShape(radius, height, 1);
				JPH::CharacterVirtualSettings settings;
				settings.mShape = capsule;
				settings.mInnerBodyShape = capsule;
				settings.mInnerBodyLayer = ObjectLayers::MOVING;
				settings.mMaxSlopeAngle = glm::radians(slope);
				settings.mCharacterPadding = skin;
				settings.mMaxStrength = std::max(0.0f, cc.PushForce);
				settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -radius);

				JPH::Ref<JPH::CharacterVirtual> character = new JPH::CharacterVirtual(
					&settings, ToJoltR(worldPos + cc.Offset), ToJoltQuat(worldRot), uuid, PhysicsSystem.get());
				const JPH::BodyID innerID = character->GetInnerBodyID();
				const uint16_t charLayer = cc.CollisionLayer ? cc.CollisionLayer : uint16_t(0x0001);
				if (!innerID.IsInvalid())
				{
					BodyMetaMap[innerID.GetIndexAndSequenceNumber()] = {
						uuid, charLayer, cc.CollisionMask, false, true, true,
						{}, { SubShapeMeta{ charLayer, cc.CollisionMask, false } }
					};
				}

				Characters[uuid] = {
					character, innerID, defHash, poseHash,
					charLayer, cc.CollisionMask,
					cc.Offset, slope, std::max(0.0f, cc.StepOffset),
					std::max(0.0f, cc.StickToFloorDistance), std::max(0.0f, cc.PushForce),
					glm::vec3(0.0f), false, false,
					worldPos, worldRot, worldPos, worldRot
				};
			}

			for (auto it = Characters.begin(); it != Characters.end();)
			{
				if (!desired.contains(it->first))
				{
					const uint64_t removedUUID = it->first;
					if (!it->second.InnerBodyID.IsInvalid())
						BodyMetaMap.erase(it->second.InnerBodyID.GetIndexAndSequenceNumber());
					it = Characters.erase(it);
					if (Entity entity = scene.FindEntityByUUID(UUID(removedUUID)); entity && entity.HasComponent<CharacterController3D>())
						ClearCharacterState(entity.GetComponent<CharacterController3D>());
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

		void SyncJoints(Scene& scene)
		{
			auto& registry = scene.GetRegistry();

			// FixedJoint3D
			{
				std::unordered_set<uint64_t> desired;
				for (entt::entity raw : registry.view<ID, Transform, FixedJoint3D>())
				{
					Entity e(raw, &scene);
					auto& j = registry.get<FixedJoint3D>(raw);
					const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
					if (!j.Enabled || !scene.IsActiveInHierarchy(e)) { j.RuntimeJoint = 0; continue; }

					uint32_t rawA = 0, rawB = 0;
					JPH::Body* bA = LockBodyForConstraint(uuid, false, rawA);
					JPH::Body* bB = LockBodyForConstraint(uint64_t(j.ConnectedEntity), true, rawB);
					if (!bA || !bB || bA == bB) { j.RuntimeJoint = 0; continue; }

					uint64_t hash = HashCombine(rawA, rawB);
					hash = HashVec3(hash, j.Anchor);
					hash = HashVec3(hash, j.ConnectedAnchor);
					hash = HashCombine(hash, j.CollideConnected ? 1ULL : 0ULL);

					desired.insert(uuid);
					auto it = FixedJoints.find(uuid);
					if (it != FixedJoints.end() && it->second.DefinitionHash == hash && it->second.Constraint)
					{
						j.RuntimeJoint = reinterpret_cast<uint64_t>(it->second.Constraint.GetPtr());
						continue;
					}
					if (it != FixedJoints.end())
					{
						if (it->second.Constraint) PhysicsSystem->RemoveConstraint(it->second.Constraint.GetPtr());
						FixedJoints.erase(it);
					}

					JPH::FixedConstraintSettings cs;
					cs.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					cs.mAutoDetectPoint = false;
					cs.mPoint1 = ToJoltR(j.Anchor);
					cs.mPoint2 = ToJoltR(j.ConnectedAnchor);
					if (bB == &JPH::Body::sFixedToWorld)
					{
						cs.mSpace = JPH::EConstraintSpace::WorldSpace;
						const auto& t = registry.get<Transform>(raw);
						const glm::vec3 worldAnchor = t._Translation + glm::quat(t._Rotation) * j.Anchor;
						cs.mPoint1 = ToJoltR(worldAnchor);
						cs.mPoint2 = ToJoltR(worldAnchor);
					}
					JPH::Ref<JPH::Constraint> c = cs.Create(*bA, *bB);
					PhysicsSystem->AddConstraint(c.GetPtr());
					j.RuntimeJoint = reinterpret_cast<uint64_t>(c.GetPtr());
					FixedJoints[uuid] = { c, hash, (rawB != 0xFFFFFFFFu) ? MakeBodyPairKey(rawA, rawB) : 0ULL,
						!j.CollideConnected && rawB != 0xFFFFFFFFu };
				}
				for (auto it = FixedJoints.begin(); it != FixedJoints.end();)
				{
					if (!desired.contains(it->first))
					{
						if (it->second.Constraint) PhysicsSystem->RemoveConstraint(it->second.Constraint.GetPtr());
						it = FixedJoints.erase(it);
					}
					else ++it;
				}
			}

			// HingeJoint3D
			{
				std::unordered_set<uint64_t> desired;
				for (entt::entity raw : registry.view<ID, Transform, HingeJoint3D>())
				{
					Entity e(raw, &scene);
					auto& j = registry.get<HingeJoint3D>(raw);
					const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
					if (!j.Enabled || !scene.IsActiveInHierarchy(e)) { j.RuntimeJoint = 0; continue; }

					uint32_t rawA = 0, rawB = 0;
					JPH::Body* bA = LockBodyForConstraint(uuid, false, rawA);
					JPH::Body* bB = LockBodyForConstraint(uint64_t(j.ConnectedEntity), true, rawB);
					if (!bA || !bB || bA == bB) { j.RuntimeJoint = 0; continue; }

					const glm::vec3 axis = glm::length(j.Axis) > 1.0e-5f ? glm::normalize(j.Axis) : glm::vec3(0.0f, 1.0f, 0.0f);
					uint64_t hash = HashCombine(rawA, rawB);
					hash = HashVec3(hash, j.Anchor);
					hash = HashVec3(hash, j.ConnectedAnchor);
					hash = HashVec3(hash, axis);
					hash = HashCombine(hash, j.EnableLimit ? 1ULL : 0ULL);
					hash = HashFloat(hash, j.LowerAngle);
					hash = HashFloat(hash, j.UpperAngle);
					hash = HashCombine(hash, j.EnableMotor ? 1ULL : 0ULL);
					hash = HashFloat(hash, j.MotorSpeed);
					hash = HashFloat(hash, j.MaxMotorTorque);
					hash = HashCombine(hash, j.CollideConnected ? 1ULL : 0ULL);

					desired.insert(uuid);
					auto it = HingeJoints.find(uuid);
					if (it != HingeJoints.end() && it->second.DefinitionHash == hash && it->second.Constraint)
					{
						j.RuntimeJoint = reinterpret_cast<uint64_t>(it->second.Constraint.GetPtr());
						continue;
					}
					if (it != HingeJoints.end())
					{
						if (it->second.Constraint) PhysicsSystem->RemoveConstraint(it->second.Constraint.GetPtr());
						HingeJoints.erase(it);
					}

					const auto& tA = registry.get<Transform>(raw);
					const glm::quat rotA = glm::normalize(glm::quat(tA._Rotation));
					const glm::vec3 worldAnchorA = tA._Translation + rotA * j.Anchor;
					const glm::vec3 worldAxis = glm::normalize(rotA * axis);
					const glm::vec3 refUp = std::abs(worldAxis.y) < 0.99f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
					const glm::vec3 worldNormal = glm::normalize(glm::cross(refUp, worldAxis));

					glm::vec3 worldAnchorB = worldAnchorA;
					if (bB != &JPH::Body::sFixedToWorld)
					{
						if (Entity eB = scene.FindEntityByUUID(j.ConnectedEntity); eB && eB.HasComponent<Transform>())
						{
							const auto& tB = eB.GetComponent<Transform>();
							worldAnchorB = tB._Translation + glm::normalize(glm::quat(tB._Rotation)) * j.ConnectedAnchor;
						}
					}

					JPH::HingeConstraintSettings cs;
					cs.mSpace = JPH::EConstraintSpace::WorldSpace;
					// Body 1 is the reference/anchor (ConnectedEntity or FixedToWorld) and Body 2 is
					// the entity owning HingeJoint3D so +MotorSpeed and [LowerAngle, UpperAngle] match
					// Unity right-hand rotation of this body relative to ConnectedEntity around Axis.
					cs.mPoint1 = ToJoltR(worldAnchorB);
					cs.mPoint2 = ToJoltR(worldAnchorA);
					cs.mHingeAxis1 = cs.mHingeAxis2 = ToJolt(worldAxis);
					cs.mNormalAxis1 = cs.mNormalAxis2 = ToJolt(worldNormal);
					if (j.EnableLimit)
					{
						const float lo = std::clamp(std::min(j.LowerAngle, j.UpperAngle), -JPH::JPH_PI, 0.0f);
						const float hi = std::clamp(std::max(j.LowerAngle, j.UpperAngle), 0.0f, JPH::JPH_PI);
						cs.mLimitsMin = lo;
						cs.mLimitsMax = hi;
					}
					if (j.EnableMotor && j.MaxMotorTorque > 0.0f)
						cs.mMaxFrictionTorque = 0.0f;

					JPH::Ref<JPH::HingeConstraint> c = static_cast<JPH::HingeConstraint*>(cs.Create(*bB, *bA));
					if (j.EnableMotor)
					{
						const float maxT = std::max(0.0f, j.MaxMotorTorque);
						c->GetMotorSettings().SetTorqueLimit(maxT);
						c->SetMotorState(JPH::EMotorState::Velocity);
						c->SetTargetAngularVelocity(j.MotorSpeed);
						if (bA->IsDynamic())
							PhysicsSystem->GetBodyInterface().ActivateBody(bA->GetID());
					}
					PhysicsSystem->AddConstraint(c.GetPtr());
					j.RuntimeJoint = reinterpret_cast<uint64_t>(c.GetPtr());
					HingeJoints[uuid] = { JPH::Ref<JPH::Constraint>(c.GetPtr()), hash, (rawB != 0xFFFFFFFFu) ? MakeBodyPairKey(rawA, rawB) : 0ULL,
						!j.CollideConnected && rawB != 0xFFFFFFFFu };
				}
				for (auto it = HingeJoints.begin(); it != HingeJoints.end();)
				{
					if (!desired.contains(it->first))
					{
						if (it->second.Constraint) PhysicsSystem->RemoveConstraint(it->second.Constraint.GetPtr());
						it = HingeJoints.erase(it);
					}
					else ++it;
				}
			}

			// DistanceJoint3D
			{
				std::unordered_set<uint64_t> desired;
				for (entt::entity raw : registry.view<ID, Transform, DistanceJoint3D>())
				{
					Entity e(raw, &scene);
					auto& j = registry.get<DistanceJoint3D>(raw);
					const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
					if (!j.Enabled || !scene.IsActiveInHierarchy(e)) { j.RuntimeJoint = 0; continue; }

					uint32_t rawA = 0, rawB = 0;
					JPH::Body* bA = LockBodyForConstraint(uuid, false, rawA);
					JPH::Body* bB = LockBodyForConstraint(uint64_t(j.ConnectedEntity), true, rawB);
					if (!bA || !bB || bA == bB) { j.RuntimeJoint = 0; continue; }

					uint64_t hash = HashCombine(rawA, rawB);
					hash = HashVec3(hash, j.Anchor);
					hash = HashVec3(hash, j.ConnectedAnchor);
					hash = HashFloat(hash, j.MinDistance);
					hash = HashFloat(hash, j.MaxDistance);
					hash = HashFloat(hash, j.Frequency);
					hash = HashFloat(hash, j.Damping);
					hash = HashCombine(hash, j.CollideConnected ? 1ULL : 0ULL);

					desired.insert(uuid);
					auto it = DistanceJoints.find(uuid);
					if (it != DistanceJoints.end() && it->second.DefinitionHash == hash && it->second.Constraint)
					{
						j.RuntimeJoint = reinterpret_cast<uint64_t>(it->second.Constraint.GetPtr());
						continue;
					}
					if (it != DistanceJoints.end())
					{
						if (it->second.Constraint) PhysicsSystem->RemoveConstraint(it->second.Constraint.GetPtr());
						DistanceJoints.erase(it);
					}

					const auto& tA = registry.get<Transform>(raw);
					const glm::vec3 worldAnchorA = tA._Translation + glm::normalize(glm::quat(tA._Rotation)) * j.Anchor;
					glm::vec3 worldAnchorB = worldAnchorA;
					if (bB != &JPH::Body::sFixedToWorld)
					{
						if (Entity eB = scene.FindEntityByUUID(j.ConnectedEntity); eB && eB.HasComponent<Transform>())
						{
							const auto& tB = eB.GetComponent<Transform>();
							worldAnchorB = tB._Translation + glm::normalize(glm::quat(tB._Rotation)) * j.ConnectedAnchor;
						}
					}

					JPH::DistanceConstraintSettings cs;
					cs.mSpace = JPH::EConstraintSpace::WorldSpace;
					cs.mPoint1 = ToJoltR(worldAnchorA);
					cs.mPoint2 = ToJoltR(worldAnchorB);
					const float minD = std::max(0.0f, std::min(j.MinDistance, j.MaxDistance));
					const float maxD = std::max(minD, std::max(j.MinDistance, j.MaxDistance));
					cs.mMinDistance = minD;
					cs.mMaxDistance = maxD;
					if (j.Frequency > 0.0f)
					{
						cs.mLimitsSpringSettings.mMode = JPH::ESpringMode::FrequencyAndDamping;
						cs.mLimitsSpringSettings.mFrequency = j.Frequency;
						cs.mLimitsSpringSettings.mDamping = std::clamp(j.Damping, 0.0f, 1.0f);
					}
					JPH::Ref<JPH::Constraint> c = cs.Create(*bA, *bB);
					PhysicsSystem->AddConstraint(c.GetPtr());
					j.RuntimeJoint = reinterpret_cast<uint64_t>(c.GetPtr());
					DistanceJoints[uuid] = { c, hash, (rawB != 0xFFFFFFFFu) ? MakeBodyPairKey(rawA, rawB) : 0ULL,
						!j.CollideConnected && rawB != 0xFFFFFFFFu };
				}
				for (auto it = DistanceJoints.begin(); it != DistanceJoints.end();)
				{
					if (!desired.contains(it->first))
					{
						if (it->second.Constraint) PhysicsSystem->RemoveConstraint(it->second.Constraint.GetPtr());
						it = DistanceJoints.erase(it);
					}
					else ++it;
				}
			}

			// BallSocketJoint3D
			{
				std::unordered_set<uint64_t> desired;
				for (entt::entity raw : registry.view<ID, Transform, BallSocketJoint3D>())
				{
					Entity e(raw, &scene);
					auto& j = registry.get<BallSocketJoint3D>(raw);
					const uint64_t uuid = uint64_t(registry.get<ID>(raw).id);
					if (!j.Enabled || !scene.IsActiveInHierarchy(e)) { j.RuntimeJoint = 0; continue; }

					uint32_t rawA = 0, rawB = 0;
					JPH::Body* bA = LockBodyForConstraint(uuid, false, rawA);
					JPH::Body* bB = LockBodyForConstraint(uint64_t(j.ConnectedEntity), true, rawB);
					if (!bA || !bB || bA == bB) { j.RuntimeJoint = 0; continue; }

					uint64_t hash = HashCombine(rawA, rawB);
					hash = HashVec3(hash, j.Anchor);
					hash = HashVec3(hash, j.ConnectedAnchor);
					hash = HashCombine(hash, j.CollideConnected ? 1ULL : 0ULL);

					desired.insert(uuid);
					auto it = BallSocketJoints.find(uuid);
					if (it != BallSocketJoints.end() && it->second.DefinitionHash == hash && it->second.Constraint)
					{
						j.RuntimeJoint = reinterpret_cast<uint64_t>(it->second.Constraint.GetPtr());
						continue;
					}
					if (it != BallSocketJoints.end())
					{
						if (it->second.Constraint) PhysicsSystem->RemoveConstraint(it->second.Constraint.GetPtr());
						BallSocketJoints.erase(it);
					}

					const auto& tA = registry.get<Transform>(raw);
					const glm::vec3 worldAnchorA = tA._Translation + glm::normalize(glm::quat(tA._Rotation)) * j.Anchor;
					glm::vec3 worldAnchorB = worldAnchorA;
					if (bB != &JPH::Body::sFixedToWorld)
					{
						if (Entity eB = scene.FindEntityByUUID(j.ConnectedEntity); eB && eB.HasComponent<Transform>())
						{
							const auto& tB = eB.GetComponent<Transform>();
							worldAnchorB = tB._Translation + glm::normalize(glm::quat(tB._Rotation)) * j.ConnectedAnchor;
						}
					}

					JPH::PointConstraintSettings cs;
					cs.mSpace = JPH::EConstraintSpace::WorldSpace;
					cs.mPoint1 = ToJoltR(worldAnchorA);
					cs.mPoint2 = ToJoltR(worldAnchorB);
					JPH::Ref<JPH::Constraint> c = cs.Create(*bA, *bB);
					PhysicsSystem->AddConstraint(c.GetPtr());
					j.RuntimeJoint = reinterpret_cast<uint64_t>(c.GetPtr());
					BallSocketJoints[uuid] = { c, hash, (rawB != 0xFFFFFFFFu) ? MakeBodyPairKey(rawA, rawB) : 0ULL,
						!j.CollideConnected && rawB != 0xFFFFFFFFu };
				}
				for (auto it = BallSocketJoints.begin(); it != BallSocketJoints.end();)
				{
					if (!desired.contains(it->first))
					{
						if (it->second.Constraint) PhysicsSystem->RemoveConstraint(it->second.Constraint.GetPtr());
						it = BallSocketJoints.erase(it);
					}
					else ++it;
				}
			}

			RefreshDisabledPairs();
		}

		void UpdateCharacterState(Scene& scene, uint64_t uuid, CharacterRecord& rec, float dt)
		{
			Entity entity = scene.FindEntityByUUID(UUID(uuid));
			if (!entity || !entity.HasComponent<CharacterController3D>() || !rec.Character)
				return;

			auto& cc = entity.GetComponent<CharacterController3D>();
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
					if (auto it = BodyMetaMap.find(gBody.GetIndexAndSequenceNumber()); it != BodyMetaMap.end())
						cc.GroundEntity = UUID(it->second.EntityUUID);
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
				const auto itA = StepBodyMeta.find(ev.BodyA);
				const auto itB = StepBodyMeta.find(ev.BodyB);
				if (itA == StepBodyMeta.end() || itB == StepBodyMeta.end())
					continue;
				if (itA->second.EntityUUID == itB->second.EntityUUID)
					continue;

				const bool isTrigger = ev.IsTrigger;
				const EntityPairKey pair = EntityPairKey::Canonical(itA->second.EntityUUID, itB->second.EntityUUID, isTrigger);
				Collision3D data;
				data.EntityA = UUID(pair.A);
				data.EntityB = UUID(pair.B);
				data.ContactPoint = ev.Point;
				data.ContactNormal = (itA->second.EntityUUID <= itB->second.EntityUUID) ? ev.Normal : -ev.Normal;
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
			const std::unordered_map<uint32_t, BodyMeta>& meta,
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
			const auto metaIt = meta.find(hit.mBodyID2.GetIndexAndSequenceNumber());
			if (metaIt == meta.end())
				return std::nullopt;
			const SubShapeMeta sub = ResolveSubShapeMeta(metaIt->second, hit.mSubShapeID2);

			glm::vec3 normal = ToGlm(-hit.mPenetrationAxis);
			if (glm::length(normal) > 1.0e-6f) normal = glm::normalize(normal);
			else normal = glm::vec3(0.0f, 1.0f, 0.0f);

			return RaycastHit3D{
				UUID(metaIt->second.EntityUUID),
				ToGlm(hit.mContactPointOn2),
				normal,
				hit.mFraction * maxDistance,
				sub.IsTrigger,
				sub.Layer
			};
		}

		static std::vector<PhysicsQueryHit3D> RunOverlap(const JPH::PhysicsSystem& system,
			const std::unordered_map<uint32_t, BodyMeta>& meta,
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
				const auto metaIt = meta.find(hit.mBodyID2.GetIndexAndSequenceNumber());
				if (metaIt == meta.end())
					continue;
				const SubShapeMeta sub = ResolveSubShapeMeta(metaIt->second, hit.mSubShapeID2);
				const uint64_t dedupKey = HashCombine(metaIt->second.EntityUUID, sub.IsTrigger ? 1ULL : 0ULL);
				if (!seen.insert(dedupKey).second)
					continue;
				out.push_back({ UUID(metaIt->second.EntityUUID), sub.IsTrigger, sub.Layer });
			}
			std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return uint64_t(a.Entity) < uint64_t(b.Entity); });
			return out;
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

	bool Physics3DWorld::HasUnsignaledSourceChanges(const Scene& scene) const
	{
		const auto& registry = scene.GetRegistry();
		if (!m_Impl->MeshSources.empty())
		{
			const auto colliders = registry.view<const MeshCollider3D>();
			const auto meshes = registry.view<const MeshComponent>();
			if (colliders.size() != m_Impl->MeshSources.size())
				return true;
			size_t index = 0;
			for (auto [raw, collider] : colliders.each())
			{
				const auto& [cachedEntity, previous] = m_Impl->MeshSources[index++];
				// Compare the full entity/version with a live handle before reading other storage.
				if (raw != cachedEntity)
					return true;
				const auto* mesh = !uint64_t(collider.MeshHandle) && meshes.contains(raw) ? &meshes.get<MeshComponent>(raw) : nullptr;
				if (ReadMeshColliderSource(collider, mesh) != previous)
					return true;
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
		return false;
	}

	void Physics3DWorld::SyncScene(Scene& scene)
	{
		// Native code can retain writable component references across sync points.
		// Keep small source keys so queries can see a mesh swap without rebuilding all bodies.
		auto& sources = m_Impl->MeshSources;
		sources.clear();
		const auto& registry = scene.GetRegistry();
		for (auto [raw, collider] : registry.view<const MeshCollider3D>().each())
			sources.emplace_back(raw, ReadMeshColliderSource(collider, registry.try_get<MeshComponent>(raw)));

		auto& controllers = m_Impl->ControllerEnabledStates;
		controllers.clear();
		for (const auto raw : registry.view<const CharacterController3D>())
			controllers.emplace_back(raw, registry.get<CharacterController3D>(raw).Enabled);

		m_Impl->SyncBodies(scene);
		m_Impl->SyncCharacters(scene);
		m_Impl->SyncJoints(scene);
		if (m_Impl->BroadPhaseDirty)
		{
			m_Impl->PhysicsSystem->OptimizeBroadPhase();
			m_Impl->BroadPhaseDirty = false;
		}
	}

	void Physics3DWorld::Step(Scene& scene, float dt)
	{
		if (!std::isfinite(dt) || dt <= 0.0f)
			return;
		m_Impl->DefaultFixedTimestep = dt;

		auto& bi = m_Impl->PhysicsSystem->GetBodyInterface();
		// Snapshot previous poses for render interpolation & mirror dynamic velocities onto mixed sensor proxies
		for (auto& [uuid, rec] : m_Impl->Bodies)
		{
			rec.PrevPos = rec.CurrPos;
			rec.PrevRot = rec.CurrRot;
			if (rec.HasKinematicTarget())
				m_Impl->DriveKinematicTarget(rec, dt);
			else if (!rec.BodyID.IsInvalid() && rec.MotionType != Rigidbody3D::BodyType::Static && !rec.AllDOFsFrozen)
				m_Impl->SyncSensorVelocity(rec);
		}
		for (auto& [uuid, rec] : m_Impl->Characters)
		{
			rec.PrevPos = rec.CurrPos;
			rec.PrevRot = rec.CurrRot;
		}

		// Snapshot read-only lookup maps for Jolt worker threads
		m_Impl->StepBodyMeta = m_Impl->BodyMetaMap;
		m_Impl->StepDisabledPairs = m_Impl->DisabledPairs;

		const int collisionSteps = std::clamp(m_Impl->Settings.CollisionSteps, 1, 8);
		m_Impl->PhysicsSystem->Update(dt, collisionSteps, m_Impl->TempAllocator.get(), m_Impl->JobSystem.get());

		// Collect simulated world poses before hierarchy propagation modifies any descendants.
		m_Impl->PoseWrites.clear();
		for (auto& [uuid, rec] : m_Impl->Bodies)
		{
			if (rec.BodyID.IsInvalid() || rec.MotionType == Rigidbody3D::BodyType::Static)
				continue;
			JPH::RVec3 jPos;
			JPH::Quat jRot;
			bi.GetPositionAndRotation(rec.BodyID, jPos, jRot);
			if (rec.HasKinematicTarget())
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
			Impl::ApplyPose(scene, pose.Target, pose.Position, pose.Rotation, *pose.PoseHash);

		for (UUID id : m_Impl->FollowingStaticBodies)
		{
			auto it = m_Impl->Bodies.find(uint64_t(id));
			Entity child = scene.FindEntityByUUID(id);
			if (child && it != m_Impl->Bodies.end() && !it->second.BodyID.IsInvalid())
			{
				const auto& t = child.GetComponent<Transform>();
				m_Impl->SyncStaticPose(it->second, t, HashVec3(HashVec3(0, t._Translation), t._Rotation));
			}
		}

		m_Impl->ProcessRawContactEvents();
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
		m_Impl->PoseWrites.clear();
		m_Impl->MeshSources.clear();
		m_Impl->ControllerEnabledStates.clear();
		m_Impl->FollowingStaticBodies.clear();
		m_Impl->BodyMetaMap.clear();
		m_Impl->StepBodyMeta.clear();

		auto& registry = scene.GetRegistry();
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
		const auto metaIt = m_Impl->BodyMetaMap.find(raw);
		if (metaIt == m_Impl->BodyMetaMap.end())
			return std::nullopt;
		const SubShapeMeta sub = ResolveSubShapeMeta(metaIt->second, hit.mSubShapeID2);

		glm::vec3 normal(0.0f, 1.0f, 0.0f);
		const JPH::RVec3 worldPoint = ray.GetPointOnRay(hit.mFraction);
		{
			JPH::BodyLockRead lock(m_Impl->PhysicsSystem->GetBodyLockInterface(), hit.mBodyID);
			if (lock.Succeeded())
				normal = ToGlm(lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, worldPoint));
		}

		RaycastHit3D out;
		out.Entity = UUID(metaIt->second.EntityUUID);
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
			const auto metaIt = m_Impl->BodyMetaMap.find(raw);
			if (metaIt == m_Impl->BodyMetaMap.end())
				continue;
			const SubShapeMeta sub = ResolveSubShapeMeta(metaIt->second, hit.mSubShapeID2);
			const uint64_t dedupKey = HashCombine(metaIt->second.EntityUUID, sub.IsTrigger ? 1ULL : 0ULL);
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
				UUID(metaIt->second.EntityUUID),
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

}
