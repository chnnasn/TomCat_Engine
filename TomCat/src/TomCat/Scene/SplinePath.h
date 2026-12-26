#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Core/RuntimeBatchBuffer.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Scene/Scene.h"

#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace TomCat {

	enum class SplineInterpolation : uint8_t
	{
		Linear = 0,
		CubicBezier = 1
	};

	enum class SplineEventDirection : uint8_t
	{
		Forward = 0,
		Backward = 1,
		Both = 2
	};

	struct SplineControlPoint
	{
		uint64_t PointId = 0;
		glm::vec3 LocalPosition{ 0.0f };
		glm::vec3 InTangent{ 0.0f };
		glm::vec3 OutTangent{ 0.0f };
		float Roll = 0.0f;
	};

	struct SplineEventMarker
	{
		uint64_t EventId = 0;
		std::string Name;
		float Distance = 0.0f;
		SplineEventDirection Direction = SplineEventDirection::Forward;
		bool TriggerOnce = true;
	};

	struct SplineEvaluatedFrame
	{
		float Distance = 0.0f;
		glm::vec3 Position{ 0.0f };
		glm::vec3 Tangent{ 0.0f, 0.0f, 1.0f };
		glm::vec3 Right{ 1.0f, 0.0f, 0.0f };
		glm::vec3 Up{ 0.0f, 1.0f, 0.0f };
		float Roll = 0.0f;
	};

	struct SplineFollowStepResult
	{
		glm::vec3 DesiredDisplacement{ 0.0f };
		glm::vec3 TargetPosition{ 0.0f };
		float TargetDistance = 0.0f;
	};

	struct SplinePlacementSlot
	{
		std::string PlacementKey;
		float Distance = 0.0f;
		glm::vec3 Position{ 0.0f };
		glm::vec3 RotationEuler{ 0.0f };
	};

	// Spline Phase 1 (v1.2 Ch.04 / V3):
	//  - Linear & Cubic Bezier open curves with stable point IDs
	//  - Adaptive arc-length lookup table, binary search sampling, shape-preserving split
	//  - Collision-aware character follow & half-open interval event crossing
	//  - Deterministic basic placement (fixed spacing / explicit markers)
	//  - Publishes contiguous SplineSamplePoint batches to RuntimeBatchService
	class SplinePath final
	{
	public:
		SplineInterpolation Interpolation = SplineInterpolation::CubicBezier;
		bool Closed = false;
		glm::vec3 RootTranslation{ 0.0f };
		glm::vec3 RootRotation{ 0.0f };
		glm::vec3 RootScale{ 1.0f };
		std::vector<SplineControlPoint> Points;
		std::vector<SplineEventMarker> Events;

		void AddPoint(const glm::vec3& localPos, const glm::vec3& inTan = glm::vec3(0.0f),
			const glm::vec3& outTan = glm::vec3(0.0f), float roll = 0.0f, uint64_t pointId = 0);

		// Auto-computes smooth symmetric tangents for CubicBezier control points.
		void ComputeAutoTangents(float tension = 0.35f);

		// Splits segment `segmentIndex` at parameter t in (0,1) using De Casteljau's algorithm
		// so the curve geometry is preserved identically.
		bool InsertPointPreservingShape(size_t segmentIndex, float t);

		// Reverses control points, swaps in/out tangents, flips event distances & directions.
		void Reverse();

		// Rebuilds cumulative world-space arc-length samples. Skips degenerate zero-length segments.
		void RebuildArcLengthTable(uint32_t subdivisionsPerSegment = 32);

		[[nodiscard]] float GetLength() const noexcept { return m_TotalLength; }
		[[nodiscard]] bool IsDegenerate() const noexcept { return m_TotalLength <= 1e-5f || m_Samples.size() < 2; }
		[[nodiscard]] const std::vector<SplineSamplePoint>& GetSamples() const noexcept { return m_Samples; }

		// Samples world-space position, tangent, parallel-transported frame at world distance `distance`.
		[[nodiscard]] SplineEvaluatedFrame SampleDistance(float distance) const;

		// Finds closest distance on the spline, optionally constrained around `hintDistance` +/- `searchWindow`
		// so intersections/tight curves never jump tracks.
		[[nodiscard]] float ClosestDistance(const glm::vec3& worldPos,
			float hintDistance = -1.0f, float searchWindow = -1.0f) const;

		// Collects event markers crossed between `previousDistance` and `currentDistance`:
		//  - Forward: (prev, curr] in ascending distance order
		//  - Backward: [curr, prev) in descending distance order
		// Deduplicates TriggerOnce events via `triggeredKeys` keyed by `placementKey:eventId`.
		[[nodiscard]] std::vector<SplineEventMarker> CollectCrossedEvents(
			float previousDistance,
			float currentDistance,
			const std::string& placementKey,
			std::unordered_set<std::string>& triggeredKeys) const;

		// signedTravel is the actual, unwrapped progress (including any complete laps).
		[[nodiscard]] std::vector<SplineEventMarker> CollectLoopEvents(
			float start, float signedTravel, const std::string& placementKey,
			std::unordered_set<std::string>& triggeredKeys) const;

		// Computes desired character displacement for CharacterController3D.Move.
		[[nodiscard]] SplineFollowStepResult ComputeFollowStep(
			const glm::vec3& currentWorldPos,
			float currentDistance,
			float speed,
			float fixedDt,
			float lateralOffset = 0.0f,
			float heightOffset = 0.0f) const;

		// Projects actual post-collision position back onto the curve near `previousDistance`
		// so a wall-blocked character cannot advance progress or trigger forward events.
		[[nodiscard]] float ProjectActualProgress(
			const glm::vec3& actualWorldPosAfterMove,
			float previousDistance,
			float maxStepWindow = 4.0f) const;

		// Computes deterministic placement poses at fixed spacing along the curve.
		[[nodiscard]] std::vector<SplinePlacementSlot> ComputeFixedSpacingPlacements(
			const std::string& generatorId,
			float spacing,
			float lateralOffset = 0.0f,
			bool alignToTangent = true) const;

		// Computes deterministic placement poses at explicit distance markers.
		[[nodiscard]] std::vector<SplinePlacementSlot> ComputeMarkerPlacements(
			const std::string& generatorId,
			const std::vector<float>& distances,
			float lateralOffset = 0.0f,
			bool alignToTangent = true) const;

		// Spawns/rebuilds generator-owned entities in `scene` while leaving hand-placed entities untouched.
		std::vector<UUID> RebuildGeneratedEntities(
			Scene& scene,
			const std::string& generatorId,
			const std::vector<SplinePlacementSlot>& slots,
			std::vector<UUID>& trackedOwnedEntities) const;

		// Instantiates a real `.tcprefab` asset along `slots` with pre-validation and rollback:
		// if Prefab loading or any instantiation fails, existing `trackedOwnedEntities` stay intact.
		bool RebuildGeneratedPrefabs(
			Scene& scene,
			AssetHandle prefabHandle,
			const std::string& generatorId,
			const std::vector<SplinePlacementSlot>& slots,
			std::vector<UUID>& trackedOwnedEntities,
			std::string& outError) const;

		// Converts between ECS SplinePathComponent and evaluated SplinePath.
		[[nodiscard]] static SplinePath FromComponent(const SplinePathComponent& comp, const Transform& worldTransform);
		static void ToComponent(const SplinePath& path, SplinePathComponent& comp);

		// Publishes the current arc-length sample table into RuntimeBatchService for zero-copy consumers.
		void PublishToRuntimeBatch(uint64_t producerId = 0) const;

	private:
		glm::mat4 BuildRootMatrix() const;
		glm::vec3 EvaluateSegmentLocal(size_t segIndex, float t) const;
		glm::vec3 EvaluateSegmentTangentLocal(size_t segIndex, float t) const;

		uint64_t m_NextPointId = 1;
		float m_TotalLength = 0.0f;
		std::vector<SplineSamplePoint> m_Samples;
	};

}
