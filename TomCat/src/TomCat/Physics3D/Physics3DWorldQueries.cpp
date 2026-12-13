#include "tcpch.h"
#include "TomCat/Physics3D/Physics3DWorldInternal.h"

namespace TomCat {

	std::optional<RaycastHit3D> Physics3DWorld::Impl::RunShapeCast(const JPH::PhysicsSystem& system,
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
			sub.QueryLayer
		};
	}

	std::vector<PhysicsQueryHit3D> Physics3DWorld::Impl::RunOverlap(const JPH::PhysicsSystem& system,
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
			out.push_back({ UUID(hitMeta->EntityUUID), sub.IsTrigger, sub.QueryLayer });
		}
		std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return uint64_t(a.Entity) < uint64_t(b.Entity); });
		return out;
	}

	bool Physics3DWorld::Impl::RunCheckOverlap(const JPH::PhysicsSystem& system,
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
		out.CollisionLayer = sub.QueryLayer;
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
				sub.QueryLayer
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
