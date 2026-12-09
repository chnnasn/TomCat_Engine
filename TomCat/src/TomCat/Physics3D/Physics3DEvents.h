#pragma once

#include "TomCat/Core/UUID.h"
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <string>

namespace TomCat {

	struct Physics3DSettings
	{
		glm::vec3 Gravity{ 0.0f, -9.81f, 0.0f };
		float FixedTimestep = 1.0f / 60.0f;
		int32_t CollisionSteps = 1;
		int32_t WorkerThreads = 0; // 0 = auto (hardware concurrency - 1, capped)
		uint32_t MaxBodies = 0; // 0 = platform default (65536 desktop, 8192 web)
		uint32_t MaxBodyPairs = 0; // 0 = platform default (65536 desktop, 8192 web)
		uint32_t MaxContactConstraints = 0; // 0 = platform default (10240 desktop, 2048 web)
		std::array<uint16_t, 16> LayerCollisionMasks = {
			0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
			0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF
		};
	};

	// Hard bounds the 3D physics backend can honour. Project settings are
	// validated against the same numbers and the world clamps a larger
	// request instead of failing silently.
	inline constexpr int32_t Physics3DMaximumWorkerThreads = 16;
	inline constexpr uint32_t Physics3DMaximumBodies = 0x800000u; // Jolt BodyID limit
	inline constexpr uint32_t Physics3DMaximumBodyPairs = 4194304u;
	inline constexpr uint32_t Physics3DMaximumContactConstraints = 1048576u;

	// Capacities a running world actually uses after the request was resolved
	// against the platform defaults and the backend limits.
	struct Physics3DCapacity
	{
		uint32_t WorkerThreads = 0;
		uint32_t MaxBodies = 0;
		uint32_t MaxBodyPairs = 0;
		uint32_t MaxContactConstraints = 0;
		// True when a requested value exceeded a limit and the world runs
		// with a smaller capacity than the project asked for.
		bool Clamped = false;
	};

	// Resolves the requested capacities against the platform defaults and the
	// backend limits. A value of 0 selects the platform default.
	[[nodiscard]] Physics3DCapacity ResolvePhysics3DCapacity(const Physics3DSettings& settings);

	// Lists the fields that were reduced, for example
	// "MaxBodies 9000000 -> 8388608". Empty when nothing was clamped.
	[[nodiscard]] std::string DescribePhysics3DCapacityClamp(const Physics3DSettings& requested,
		const Physics3DCapacity& effective);

	struct Physics3DStats
	{
		uint64_t FullSyncs = 0;
		uint64_t IncrementalSyncs = 0;
		uint64_t ScannedEntities = 0;
		uint64_t SyncedDirtyEntities = 0;
		uint64_t BodiesCreated = 0;
		uint64_t BodiesRebuilt = 0;
		uint64_t BodiesDestroyed = 0;
		uint64_t BodyCreateFailures = 0;
		uint64_t BroadPhaseOptimizes = 0;
		double BroadPhaseOptimizeMs = 0.0;
		uint64_t MeshShapeCacheHits = 0;
		uint64_t MeshShapeCacheMisses = 0;
		uint64_t MetaSnapshotCopies = 0;
		uint64_t SleepingBodiesSkipped = 0;
		uint64_t BoolQueries = 0;
		uint32_t LastUpdateErrorMask = 0;
		uint64_t UpdateErrorCount = 0;
		double LastSyncMs = 0.0;
		double LastStepMs = 0.0;
	};

	enum class ForceMode3D : int32_t
	{
		Force = 0,
		Impulse = 1,
		Acceleration = 2,
		VelocityChange = 3
	};

	enum CharacterCollisionFlags3D : uint8_t
	{
		CharacterCollisionNone = 0,
		CharacterCollisionSides = 1 << 0,
		CharacterCollisionAbove = 1 << 1,
		CharacterCollisionBelow = 1 << 2
	};

	// Canonical entity pair (smaller UUID is EntityA for Enter/Stay/Exit).
	// Carries stable UUIDs only; no Jolt pointers ever escape the simulation.
	struct Collision3D
	{
		UUID EntityA{ 0 };
		UUID EntityB{ 0 };
		glm::vec3 ContactPoint{ 0.0f };
		glm::vec3 ContactNormal{ 0.0f, 1.0f, 0.0f };
		glm::vec3 RelativeVelocity{ 0.0f };
		float Impulse = 0.0f;
	};

	struct Trigger3D
	{
		UUID EntityA{ 0 };
		UUID EntityB{ 0 };
	};

	struct RaycastHit3D
	{
		UUID Entity{ 0 };
		glm::vec3 Point{ 0.0f };
		glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
		float Distance = 0.0f;
		bool IsTrigger = false;
		uint16_t CollisionLayer = 0;
	};

	struct PhysicsQueryHit3D
	{
		UUID Entity{ 0 };
		bool IsTrigger = false;
		uint16_t CollisionLayer = 0;
	};

}
