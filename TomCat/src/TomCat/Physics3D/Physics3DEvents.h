#pragma once

#include "TomCat/Core/UUID.h"
#include <glm/glm.hpp>
#include <cstdint>

namespace TomCat {

	struct Physics3DSettings
	{
		glm::vec3 Gravity{ 0.0f, -9.81f, 0.0f };
		float FixedTimestep = 1.0f / 60.0f;
		int32_t CollisionSteps = 1;
		int32_t WorkerThreads = 0; // 0 = auto (hardware concurrency - 1, capped)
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
