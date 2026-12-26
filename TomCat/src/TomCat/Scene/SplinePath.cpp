#include "tcpch.h"
#include "SplinePath.h"

#include "TomCat/Math/Math.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace TomCat {

	namespace {

		glm::vec3 SafeNormalize(const glm::vec3& v, const glm::vec3& fallback)
		{
			const float lenSq = glm::dot(v, v);
			if (lenSq <= 1e-10f || !std::isfinite(lenSq))
				return fallback;
			return v / std::sqrt(lenSq);
		}

		glm::vec3 RotationFromForwardUp(const glm::vec3& forward, const glm::vec3& up)
		{
			const glm::vec3 f = SafeNormalize(forward, { 0.0f, 0.0f, 1.0f });
			const float yaw = std::atan2(f.x, f.z);
			const float horiz = std::sqrt(f.x * f.x + f.z * f.z);
			const float pitch = -std::atan2(f.y, std::max(horiz, 1e-6f));
			(void)up;
			return { pitch, yaw, 0.0f };
		}

	} // namespace

	void SplinePath::AddPoint(const glm::vec3& localPos, const glm::vec3& inTan,
		const glm::vec3& outTan, float roll, uint64_t pointId)
	{
		SplineControlPoint pt;
		pt.PointId = pointId != 0 ? pointId : m_NextPointId++;
		if (pt.PointId >= m_NextPointId)
			m_NextPointId = pt.PointId + 1;
		pt.LocalPosition = localPos;
		pt.InTangent = inTan;
		pt.OutTangent = outTan;
		pt.Roll = roll;
		Points.push_back(pt);
	}

	void SplinePath::ComputeAutoTangents(float tension)
	{
		const size_t n = Points.size();
		if (n < 2)
			return;
		for (size_t i = 0; i < n; ++i)
		{
			const glm::vec3 prev = (i > 0) ? Points[i - 1].LocalPosition
				: (Closed ? Points[n - 1].LocalPosition : Points[i].LocalPosition);
			const glm::vec3 next = (i + 1 < n) ? Points[i + 1].LocalPosition
				: (Closed ? Points[0].LocalPosition : Points[i].LocalPosition);
			const glm::vec3 dir = (next - prev) * tension;
			Points[i].InTangent = -dir * 0.5f;
			Points[i].OutTangent = dir * 0.5f;
		}
	}

	bool SplinePath::InsertPointPreservingShape(size_t segmentIndex, float t)
	{
		const size_t segCount = Closed ? Points.size() : (Points.size() >= 2 ? Points.size() - 1 : 0);
		if (segmentIndex >= segCount || t <= 1e-4f || t >= 1.0f - 1e-4f)
			return false;

		const size_t nextIdx = (segmentIndex + 1) % Points.size();
		SplineControlPoint& a = Points[segmentIndex];
		SplineControlPoint& b = Points[nextIdx];

		SplineControlPoint inserted;
		inserted.PointId = m_NextPointId++;
		inserted.Roll = glm::mix(a.Roll, b.Roll, t);

		if (Interpolation == SplineInterpolation::Linear)
		{
			inserted.LocalPosition = glm::mix(a.LocalPosition, b.LocalPosition, t);
			inserted.InTangent = glm::vec3(0.0f);
			inserted.OutTangent = glm::vec3(0.0f);
		}
		else
		{
			// Exact De Casteljau split of cubic Bezier (P0, P1, P2, P3)
			const glm::vec3 p0 = a.LocalPosition;
			const glm::vec3 p1 = a.LocalPosition + a.OutTangent;
			const glm::vec3 p2 = b.LocalPosition + b.InTangent;
			const glm::vec3 p3 = b.LocalPosition;

			const glm::vec3 q0 = glm::mix(p0, p1, t);
			const glm::vec3 q1 = glm::mix(p1, p2, t);
			const glm::vec3 q2 = glm::mix(p2, p3, t);
			const glm::vec3 r0 = glm::mix(q0, q1, t);
			const glm::vec3 r1 = glm::mix(q1, q2, t);
			const glm::vec3 s = glm::mix(r0, r1, t);

			a.OutTangent = q0 - p0;
			inserted.LocalPosition = s;
			inserted.InTangent = r0 - s;
			inserted.OutTangent = r1 - s;
			b.InTangent = q2 - p3;
		}

		Points.insert(Points.begin() + static_cast<std::ptrdiff_t>(segmentIndex + 1), inserted);
		RebuildArcLengthTable();
		return true;
	}

	void SplinePath::Reverse()
	{
		std::reverse(Points.begin(), Points.end());
		for (auto& pt : Points)
		{
			std::swap(pt.InTangent, pt.OutTangent);
			pt.Roll = -pt.Roll;
		}
		const float len = m_TotalLength;
		for (auto& ev : Events)
		{
			ev.Distance = std::clamp(len - ev.Distance, 0.0f, len);
			if (ev.Direction == SplineEventDirection::Forward)
				ev.Direction = SplineEventDirection::Backward;
			else if (ev.Direction == SplineEventDirection::Backward)
				ev.Direction = SplineEventDirection::Forward;
		}
		RebuildArcLengthTable();
	}

	glm::mat4 SplinePath::BuildRootMatrix() const
	{
		return Math::ComposeTransform(RootTranslation, RootRotation, RootScale);
	}

	glm::vec3 SplinePath::EvaluateSegmentLocal(size_t segIndex, float t) const
	{
		const size_t nextIdx = (segIndex + 1) % Points.size();
		const auto& a = Points[segIndex];
		const auto& b = Points[nextIdx];
		if (Interpolation == SplineInterpolation::Linear)
			return glm::mix(a.LocalPosition, b.LocalPosition, t);

		const glm::vec3 p0 = a.LocalPosition;
		const glm::vec3 p1 = a.LocalPosition + a.OutTangent;
		const glm::vec3 p2 = b.LocalPosition + b.InTangent;
		const glm::vec3 p3 = b.LocalPosition;
		const float u = 1.0f - t;
		return (u * u * u) * p0 + (3.0f * u * u * t) * p1 + (3.0f * u * t * t) * p2 + (t * t * t) * p3;
	}

	glm::vec3 SplinePath::EvaluateSegmentTangentLocal(size_t segIndex, float t) const
	{
		const size_t nextIdx = (segIndex + 1) % Points.size();
		const auto& a = Points[segIndex];
		const auto& b = Points[nextIdx];
		if (Interpolation == SplineInterpolation::Linear)
			return b.LocalPosition - a.LocalPosition;

		const glm::vec3 p0 = a.LocalPosition;
		const glm::vec3 p1 = a.LocalPosition + a.OutTangent;
		const glm::vec3 p2 = b.LocalPosition + b.InTangent;
		const glm::vec3 p3 = b.LocalPosition;
		const float u = 1.0f - t;
		return 3.0f * u * u * (p1 - p0) + 6.0f * u * t * (p2 - p1) + 3.0f * t * t * (p3 - p2);
	}

	void SplinePath::RebuildArcLengthTable(uint32_t subdivisionsPerSegment)
	{
		m_Samples.clear();
		m_TotalLength = 0.0f;

		const size_t segCount = Closed ? Points.size() : (Points.size() >= 2 ? Points.size() - 1 : 0);
		if (segCount == 0)
			return;

		const uint32_t steps = std::max<uint32_t>(4, subdivisionsPerSegment);
		const glm::mat4 rootMat = BuildRootMatrix();
		const glm::mat3 normalMat = glm::mat3(rootMat);

		bool hasPrev = false;
		glm::vec3 prevWorld(0.0f);
		glm::vec3 lastValidTangent(0.0f, 0.0f, 1.0f);

		for (size_t seg = 0; seg < segCount; ++seg)
		{
			const size_t nextIdx = (seg + 1) % Points.size();
			const uint32_t startStep = (seg == 0) ? 0 : 1;
			for (uint32_t s = startStep; s <= steps; ++s)
			{
				const float t = static_cast<float>(s) / static_cast<float>(steps);
				const glm::vec3 localPos = EvaluateSegmentLocal(seg, t);
				const glm::vec3 worldPos = glm::vec3(rootMat * glm::vec4(localPos, 1.0f));
				const glm::vec3 localTan = EvaluateSegmentTangentLocal(seg, t);
				glm::vec3 worldTan = normalMat * localTan;

				float stepDist = 0.0f;
				if (hasPrev)
				{
					stepDist = glm::length(worldPos - prevWorld);
					// Skip zero-length duplicate points to prevent degenerate lookup entries
					if (stepDist <= 1e-6f && !(seg == 0 && s == 0))
						continue;
				}
				m_TotalLength += stepDist;
				worldTan = SafeNormalize(worldTan, hasPrev ? SafeNormalize(worldPos - prevWorld, lastValidTangent) : lastValidTangent);
				lastValidTangent = worldTan;

				SplineSamplePoint sample;
				sample.Distance = m_TotalLength;
				sample.PosX = worldPos.x;
				sample.PosY = worldPos.y;
				sample.PosZ = worldPos.z;
				sample.TanX = worldTan.x;
				sample.TanY = worldTan.y;
				sample.TanZ = worldTan.z;
				sample.Roll = glm::mix(Points[seg].Roll, Points[nextIdx].Roll, t);
				m_Samples.push_back(sample);

				prevWorld = worldPos;
				hasPrev = true;
			}
		}
	}

	SplineEvaluatedFrame SplinePath::SampleDistance(float distance) const
	{
		SplineEvaluatedFrame frame;
		if (m_Samples.empty())
			return frame;
		if (m_Samples.size() == 1 || m_TotalLength <= 1e-5f)
		{
			const auto& s = m_Samples.front();
			frame.Distance = 0.0f;
			frame.Position = { s.PosX, s.PosY, s.PosZ };
			frame.Tangent = SafeNormalize({ s.TanX, s.TanY, s.TanZ }, { 0.0f, 0.0f, 1.0f });
			frame.Roll = s.Roll;
			const glm::vec3 refUp = std::abs(frame.Tangent.y) > 0.98f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
			frame.Right = SafeNormalize(glm::cross(refUp, frame.Tangent), { 1.0f, 0.0f, 0.0f });
			frame.Up = SafeNormalize(glm::cross(frame.Tangent, frame.Right), { 0.0f, 1.0f, 0.0f });
			return frame;
		}

		float d = distance;
		if (Closed && m_TotalLength > 1e-5f)
		{
			d = std::fmod(d, m_TotalLength);
			if (d < 0.0f) d += m_TotalLength;
		}
		else
		{
			d = std::clamp(d, 0.0f, m_TotalLength);
		}

		// Binary search cumulative arc-length table
		auto it = std::lower_bound(m_Samples.begin(), m_Samples.end(), d,
			[](const SplineSamplePoint& s, float target) { return s.Distance < target; });
		size_t hi = (it == m_Samples.end()) ? (m_Samples.size() - 1) : static_cast<size_t>(it - m_Samples.begin());
		size_t lo = hi > 0 ? hi - 1 : 0;

		const auto& a = m_Samples[lo];
		const auto& b = m_Samples[hi];
		const float segLen = b.Distance - a.Distance;
		const float alpha = segLen > 1e-6f ? std::clamp((d - a.Distance) / segLen, 0.0f, 1.0f) : 0.0f;

		frame.Distance = d;
		frame.Position = glm::mix(glm::vec3(a.PosX, a.PosY, a.PosZ), glm::vec3(b.PosX, b.PosY, b.PosZ), alpha);
		frame.Tangent = SafeNormalize(
			glm::mix(glm::vec3(a.TanX, a.TanY, a.TanZ), glm::vec3(b.TanX, b.TanY, b.TanZ), alpha),
			{ 0.0f, 0.0f, 1.0f });
		frame.Roll = glm::mix(a.Roll, b.Roll, alpha);

		const glm::vec3 refUp = std::abs(frame.Tangent.y) > 0.98f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
		glm::vec3 right = SafeNormalize(glm::cross(refUp, frame.Tangent), { 1.0f, 0.0f, 0.0f });
		glm::vec3 up = SafeNormalize(glm::cross(frame.Tangent, right), { 0.0f, 1.0f, 0.0f });
		if (std::abs(frame.Roll) > 1e-5f)
		{
			const float c = std::cos(frame.Roll);
			const float s = std::sin(frame.Roll);
			const glm::vec3 rolledRight = right * c + up * s;
			const glm::vec3 rolledUp = -right * s + up * c;
			right = rolledRight;
			up = rolledUp;
		}
		frame.Right = right;
		frame.Up = up;
		return frame;
	}

	float SplinePath::ClosestDistance(const glm::vec3& worldPos, float hintDistance, float searchWindow) const
	{
		if (m_Samples.size() < 2)
			return 0.0f;

		const bool constrained = hintDistance >= 0.0f && searchWindow > 0.0f;
		const float minD = constrained ? std::max(0.0f, hintDistance - searchWindow) : 0.0f;
		const float maxD = constrained ? std::min(m_TotalLength, hintDistance + searchWindow) : m_TotalLength;

		float bestDistSq = std::numeric_limits<float>::max();
		float bestS = constrained ? std::clamp(hintDistance, 0.0f, m_TotalLength) : 0.0f;

		for (size_t i = 0; i + 1 < m_Samples.size(); ++i)
		{
			const auto& a = m_Samples[i];
			const auto& b = m_Samples[i + 1];
			if (constrained && (b.Distance < minD || a.Distance > maxD))
				continue;

			const glm::vec3 pa(a.PosX, a.PosY, a.PosZ);
			const glm::vec3 pb(b.PosX, b.PosY, b.PosZ);
			const glm::vec3 ab = pb - pa;
			const float abLenSq = glm::dot(ab, ab);
			float t = 0.0f;
			if (abLenSq > 1e-10f)
				t = std::clamp(glm::dot(worldPos - pa, ab) / abLenSq, 0.0f, 1.0f);
			const glm::vec3 closest = pa + ab * t;
			const glm::vec3 diff = worldPos - closest;
			const float d2 = glm::dot(diff, diff);
			if (d2 < bestDistSq)
			{
				bestDistSq = d2;
				bestS = glm::mix(a.Distance, b.Distance, t);
			}
		}

		return bestS;
	}

	std::vector<SplineEventMarker> SplinePath::CollectCrossedEvents(
		float previousDistance,
		float currentDistance,
		const std::string& placementKey,
		std::unordered_set<std::string>& triggeredKeys) const
	{
		std::vector<SplineEventMarker> fired;
		if (std::abs(currentDistance - previousDistance) <= 1e-6f || Events.empty())
			return fired;

		const bool forward = currentDistance > previousDistance;
		for (const auto& ev : Events)
		{
			if (ev.Distance < 0 || ev.Distance > m_TotalLength) continue;
			if (forward)
			{
				if (ev.Direction == SplineEventDirection::Backward)
					continue;
				if (!(ev.Distance > previousDistance && ev.Distance <= currentDistance))
					continue;
			}
			else
			{
				if (ev.Direction == SplineEventDirection::Forward)
					continue;
				if (!(ev.Distance < previousDistance && ev.Distance >= currentDistance))
					continue;
			}

			if (ev.TriggerOnce)
			{
				const std::string key = placementKey + ":" + std::to_string(ev.EventId);
				if (!triggeredKeys.insert(key).second)
					continue;
			}
			fired.push_back(ev);
		}

		std::sort(fired.begin(), fired.end(), [forward](const SplineEventMarker& a, const SplineEventMarker& b)
		{
			return forward ? (a.Distance < b.Distance) : (a.Distance > b.Distance);
		});
		return fired;
	}

	std::vector<SplineEventMarker> SplinePath::CollectLoopEvents(float start, float travel,
		const std::string& placementKey, std::unordered_set<std::string>& triggeredKeys) const
	{
		std::vector<SplineEventMarker> result;
		if (IsDegenerate() || Events.empty() || !std::isfinite(travel) || !std::isfinite(start) || travel == 0)
			return result;
		const bool forward = travel > 0;
		double remaining = std::abs(static_cast<double>(travel));
		float cursor = std::clamp(start, 0.0f, m_TotalLength);
		// Include a marker exactly at the seam once when entering the next segment.
		auto append = [&](float a, float b) {
			auto part = CollectCrossedEvents(a, b, placementKey, triggeredKeys);
			result.insert(result.end(), part.begin(), part.end());
		};
		// Bound work even for corrupt assets with extreme speed or a nearly zero length.
		constexpr unsigned maxLapsPerStep = 1024;
		for (unsigned laps = 0; remaining > 0 && laps <= maxLapsPerStep; ++laps)
		{
			const float boundary = forward ? m_TotalLength : 0.0f;
			const double available = std::abs(boundary - cursor);
			if (remaining < available)
			{
				append(cursor, cursor + static_cast<float>(forward ? remaining : -remaining));
				break;
			}
			append(cursor, boundary);
			remaining -= available;
			cursor = forward ? 0.0f : m_TotalLength;
			append(forward ? -1.0f : m_TotalLength + 1.0f, cursor);
		}
		return result;
	}

	SplineFollowStepResult SplinePath::ComputeFollowStep(
		const glm::vec3& currentWorldPos,
		float currentDistance,
		float speed,
		float fixedDt,
		float lateralOffset,
		float heightOffset) const
	{
		SplineFollowStepResult res;
		if (IsDegenerate() || fixedDt <= 0.0f)
		{
			res.TargetPosition = currentWorldPos;
			res.TargetDistance = currentDistance;
			return res;
		}
		float targetDist = currentDistance + speed * fixedDt;
		if (!Closed)
			targetDist = std::clamp(targetDist, 0.0f, m_TotalLength);

		const SplineEvaluatedFrame frame = SampleDistance(targetDist);
		res.TargetDistance = frame.Distance;
		res.TargetPosition = frame.Position + frame.Right * lateralOffset + frame.Up * heightOffset;
		res.DesiredDisplacement = res.TargetPosition - currentWorldPos;
		return res;
	}

	float SplinePath::ProjectActualProgress(
		const glm::vec3& actualWorldPosAfterMove,
		float previousDistance,
		float maxStepWindow) const
	{
		if (IsDegenerate())
			return previousDistance;
		return ClosestDistance(actualWorldPosAfterMove, previousDistance, std::max(0.5f, maxStepWindow));
	}

	std::vector<SplinePlacementSlot> SplinePath::ComputeFixedSpacingPlacements(
		const std::string& generatorId,
		float spacing,
		float lateralOffset,
		bool alignToTangent) const
	{
		std::vector<SplinePlacementSlot> slots;
		if (IsDegenerate() || spacing <= 1e-3f)
			return slots;

		const int count = static_cast<int>(std::floor(m_TotalLength / spacing)) + 1;
		slots.reserve(static_cast<size_t>(count));
		for (int i = 0; i < count; ++i)
		{
			const float d = std::min(static_cast<float>(i) * spacing, m_TotalLength);
			const SplineEvaluatedFrame f = SampleDistance(d);
			SplinePlacementSlot slot;
			slot.PlacementKey = generatorId + "/spacing_" + std::to_string(i);
			slot.Distance = d;
			slot.Position = f.Position + f.Right * lateralOffset;
			slot.RotationEuler = alignToTangent ? RotationFromForwardUp(f.Tangent, f.Up) : glm::vec3(0.0f);
			slots.push_back(std::move(slot));
		}
		return slots;
	}

	std::vector<SplinePlacementSlot> SplinePath::ComputeMarkerPlacements(
		const std::string& generatorId,
		const std::vector<float>& distances,
		float lateralOffset,
		bool alignToTangent) const
	{
		std::vector<SplinePlacementSlot> slots;
		if (IsDegenerate())
			return slots;
		slots.reserve(distances.size());
		for (size_t i = 0; i < distances.size(); ++i)
		{
			const float d = std::clamp(distances[i], 0.0f, m_TotalLength);
			const SplineEvaluatedFrame f = SampleDistance(d);
			SplinePlacementSlot slot;
			slot.PlacementKey = generatorId + "/marker_" + std::to_string(i);
			slot.Distance = d;
			slot.Position = f.Position + f.Right * lateralOffset;
			slot.RotationEuler = alignToTangent ? RotationFromForwardUp(f.Tangent, f.Up) : glm::vec3(0.0f);
			slots.push_back(std::move(slot));
		}
		return slots;
	}

	std::vector<UUID> SplinePath::RebuildGeneratedEntities(
		Scene& scene,
		const std::string& generatorId,
		const std::vector<SplinePlacementSlot>& slots,
		std::vector<UUID>& trackedOwnedEntities) const
	{
		// Destroy ONLY previously generator-owned entities; hand-placed entities remain untouched!
		for (UUID oldId : trackedOwnedEntities)
		{
			if (Entity e = scene.FindEntityByUUID(oldId))
				scene.DestroyEntity(e);
		}
		trackedOwnedEntities.clear();

		for (const auto& slot : slots)
		{
			Entity spawned = scene.CreateEntity(slot.PlacementKey.empty() ? (generatorId + "_Item") : slot.PlacementKey);
			scene.SetWorldTransform(spawned, slot.Position, slot.RotationEuler, glm::vec3(1.0f));
			trackedOwnedEntities.push_back(spawned.GetUUID());
		}
		return trackedOwnedEntities;
	}

	bool SplinePath::RebuildGeneratedPrefabs(
		Scene& scene,
		AssetHandle prefabHandle,
		const std::string& generatorId,
		const std::vector<SplinePlacementSlot>& slots,
		std::vector<UUID>& trackedOwnedEntities,
		std::string& outError) const
	{
		outError.clear();
		if (static_cast<uint64_t>(prefabHandle) == 0)
		{
			RebuildGeneratedEntities(scene, generatorId, slots, trackedOwnedEntities);
			return true;
		}

		// Step 1: Load and validate Prefab archive BEFORE touching any existing entities.
		PrefabArchive archive;
		if (!PrefabArchiveCodec::Load(prefabHandle, archive, outError))
		{
			if (outError.empty())
				outError = "Failed to load InstancerPrefab asset " + std::to_string(static_cast<uint64_t>(prefabHandle));
			return false;
		}

		// Step 2: Instantiate all new instances first; on any failure, rollback ONLY newly created entities
		// so previously generated instances remain untouched.
		std::vector<UUID> newlyOwned;
		newlyOwned.reserve(slots.size());
		auto rollbackNew = [&]()
		{
			for (auto it = newlyOwned.rbegin(); it != newlyOwned.rend(); ++it)
			{
				if (Entity e = scene.FindEntityByUUID(*it))
					scene.DestroyEntity(e);
			}
		};

		for (const auto& slot : slots)
		{
			PrefabInstantiateOptions opts{};
			opts.RootWorldPosition = slot.Position;
			opts.RootWorldRotation = slot.RotationEuler;
			opts.ResolveAssets = true;
			PrefabInstantiationResult res{};
			std::string instErr;
			if (!PrefabArchiveCodec::Instantiate(archive, scene, opts, res, instErr) || !res.Root)
			{
				outError = instErr.empty() ? "PrefabArchiveCodec::Instantiate failed for slot " + slot.PlacementKey : instErr;
				rollbackNew();
				return false;
			}
			if (!slot.PlacementKey.empty())
				scene.RenameEntity(res.Root, slot.PlacementKey);
			newlyOwned.push_back(res.Root.GetUUID());
		}

		// Step 3: Commit by destroying old generator-owned entities and swapping tracked list.
		for (UUID oldId : trackedOwnedEntities)
		{
			if (Entity e = scene.FindEntityByUUID(oldId))
				scene.DestroyEntity(e);
		}
		trackedOwnedEntities = std::move(newlyOwned);
		return true;
	}

	SplinePath SplinePath::FromComponent(const SplinePathComponent& comp, const Transform& worldTransform)
	{
		SplinePath path;
		path.Interpolation = comp.Interpolation == 0 ? SplineInterpolation::Linear : SplineInterpolation::CubicBezier;
		path.Closed = comp.Closed;
		path.RootTranslation = worldTransform._Translation;
		path.RootRotation = worldTransform._Rotation;
		path.RootScale = worldTransform._Scale;
		path.Points.reserve(comp.Points.size());
		for (const auto& cp : comp.Points)
		{
			path.AddPoint(cp.LocalPosition, cp.InTangent, cp.OutTangent, cp.Roll, cp.PointId);
		}
		path.Events.reserve(comp.Events.size());
		for (const auto& ev : comp.Events)
		{
			SplineEventMarker m;
			m.EventId = ev.EventId;
			m.Name = ev.Name;
			m.Distance = ev.Distance;
			m.Direction = ev.Direction == 1 ? SplineEventDirection::Backward
				: (ev.Direction == 2 ? SplineEventDirection::Both : SplineEventDirection::Forward);
			m.TriggerOnce = ev.TriggerOnce;
			path.Events.push_back(std::move(m));
		}
		path.RebuildArcLengthTable(std::max<uint32_t>(4u, comp.SubdivisionsPerSegment));
		return path;
	}

	void SplinePath::ToComponent(const SplinePath& path, SplinePathComponent& comp)
	{
		comp.Interpolation = path.Interpolation == SplineInterpolation::Linear ? 0 : 1;
		comp.Closed = path.Closed;
		comp.Points.clear();
		comp.Points.reserve(path.Points.size());
		for (const auto& cp : path.Points)
		{
			comp.Points.push_back({ cp.PointId, cp.LocalPosition, cp.InTangent, cp.OutTangent, cp.Roll });
		}
		comp.Events.clear();
		comp.Events.reserve(path.Events.size());
		for (const auto& ev : path.Events)
		{
			int32_t dir = ev.Direction == SplineEventDirection::Backward ? 1
				: (ev.Direction == SplineEventDirection::Both ? 2 : 0);
			comp.Events.push_back({ ev.EventId, ev.Name, ev.Distance, dir, ev.TriggerOnce });
		}
	}

	void SplinePath::PublishToRuntimeBatch(uint64_t producerId) const
	{
		if (producerId != 0)
			RuntimeBatchService::Get().SplineSamples().SetProducerBatch(producerId, m_Samples);
		else
			RuntimeBatchService::Get().SplineSamples().Publish(m_Samples);
	}

}
