#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Physics3D/Physics3DEvents.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace TomCat {

	class Scene;

	// Backend-encapsulated 3D physics world backed by Jolt Physics.
	// No Jolt headers leak into Scene or consumer translation units.
	class Physics3DWorld
	{
	public:
		struct PendingEvents
		{
			std::vector<Collision3D> CollisionEnter;
			std::vector<Collision3D> CollisionStay;
			std::vector<Collision3D> CollisionExit;
			std::vector<Trigger3D> TriggerEnter;
			std::vector<Trigger3D> TriggerStay;
			std::vector<Trigger3D> TriggerExit;

			bool Empty() const
			{
				return CollisionEnter.empty() && CollisionStay.empty() && CollisionExit.empty()
					&& TriggerEnter.empty() && TriggerStay.empty() && TriggerExit.empty();
			}
		};

		explicit Physics3DWorld(const Physics3DSettings& settings = {});
		~Physics3DWorld();

		Physics3DWorld(const Physics3DWorld&) = delete;
		Physics3DWorld& operator=(const Physics3DWorld&) = delete;

		void SetSettings(const Physics3DSettings& settings);
		const Physics3DSettings& GetSettings() const;
		void SetDefaultFixedTimestep(float dt);
		const Physics3DStats& GetStats() const;
		void ResetStats();
		// Capacities the world actually uses after the requested settings were
		// resolved against the platform defaults and the backend limits.
		const Physics3DCapacity& GetCapacity() const;

		// Reconcile ECS components (Rigidbody3D, colliders, CharacterController3D, joints)
		// into the Jolt simulation world. Safe to call repeatedly before queries or steps.
		void SyncScene(Scene& scene, bool forceFull = false);
		// Checks retained native references to mesh sources and controller enable flags.
		// Query cost is linear in the number of mesh colliders and character controllers.
		bool HasUnsignaledSourceChanges(const Scene& scene) const;

		// Advance Jolt by one fixed timestep, update simulated transforms and character controllers.
		void Step(Scene& scene, float dt);

		// Drain collision & trigger events accumulated during the last step.
		PendingEvents DrainEvents();

		// Release all runtime bodies, characters and joints without emitting synthetic exits.
		void Shutdown(Scene& scene);

		// Render interpolation between previous and current fixed physics poses.
		bool GetInterpolatedPose(UUID entityID, float alpha, glm::vec3& outPosition, glm::quat& outRotation) const;
		bool HasSimulatedPose(UUID entityID) const;

		// Rigidbody3D runtime manipulation (Unity-compatible semantics).
		bool GetLinearVelocity(UUID entityID, glm::vec3& outVelocity) const;
		bool SetLinearVelocity(UUID entityID, const glm::vec3& velocity);
		bool GetAngularVelocity(UUID entityID, glm::vec3& outVelocity) const;
		bool SetAngularVelocity(UUID entityID, const glm::vec3& velocity);
		bool AddForce(UUID entityID, const glm::vec3& force, ForceMode3D mode = ForceMode3D::Force);
		bool AddForceAtPosition(UUID entityID, const glm::vec3& force, const glm::vec3& worldPosition,
			ForceMode3D mode = ForceMode3D::Force);
		bool AddTorque(UUID entityID, const glm::vec3& torque, ForceMode3D mode = ForceMode3D::Force);
		bool MovePosition(Scene& scene, UUID entityID, const glm::vec3& position, float dt = 0.0f);
		bool MoveRotation(Scene& scene, UUID entityID, const glm::vec3& eulerRadians, float dt = 0.0f);
		bool WakeUp(UUID entityID);
		bool Sleep(UUID entityID);
		bool IsSleeping(UUID entityID) const;

		// CharacterController3D runtime manipulation (JPH::CharacterVirtual).
		bool MoveCharacter(Scene& scene, UUID entityID, const glm::vec3& displacement, float dt,
			const glm::quat* rootRotation = nullptr);
		bool TeleportCharacter(Scene& scene, UUID entityID, const glm::vec3& position);

		// Spatial queries (Unity Physics.* + TomCat 2D parity).
		std::optional<RaycastHit3D> Raycast(const glm::vec3& origin, const glm::vec3& direction,
			float maxDistance, uint16_t layerMask = 0xFFFF, bool includeTriggers = false) const;
		std::vector<RaycastHit3D> RaycastAll(const glm::vec3& origin, const glm::vec3& direction,
			float maxDistance, uint16_t layerMask = 0xFFFF, bool includeTriggers = false) const;
		std::optional<RaycastHit3D> SphereCast(const glm::vec3& origin, float radius,
			const glm::vec3& direction, float maxDistance,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false) const;
		std::optional<RaycastHit3D> BoxCast(const glm::vec3& origin, const glm::vec3& halfExtents,
			const glm::vec3& eulerRadians, const glm::vec3& direction, float maxDistance,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false) const;
		std::optional<RaycastHit3D> CapsuleCast(const glm::vec3& origin, float radius, float height,
			int32_t directionAxis, const glm::vec3& eulerRadians, const glm::vec3& direction,
			float maxDistance, uint16_t layerMask = 0xFFFF, bool includeTriggers = false) const;
		std::vector<PhysicsQueryHit3D> OverlapSphere(const glm::vec3& center, float radius,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false) const;
		std::vector<PhysicsQueryHit3D> OverlapBox(const glm::vec3& center, const glm::vec3& halfExtents,
			const glm::vec3& eulerRadians, uint16_t layerMask = 0xFFFF, bool includeTriggers = false) const;
		std::vector<PhysicsQueryHit3D> OverlapCapsule(const glm::vec3& center, float radius, float height,
			int32_t directionAxis, const glm::vec3& eulerRadians,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false) const;
		bool CheckSphere(const glm::vec3& center, float radius,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false) const;
		bool CheckBox(const glm::vec3& center, const glm::vec3& halfExtents,
			const glm::vec3& eulerRadians, uint16_t layerMask = 0xFFFF, bool includeTriggers = false) const;
		bool CheckCapsule(const glm::vec3& center, float radius, float height,
			int32_t directionAxis, const glm::vec3& eulerRadians,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false) const;

		// Process-wide Jolt initialization (idempotent, thread-safe).
		static void EnsureGlobalInitialized();
        // Poll on the owner thread before exposing an additive scene to gameplay.
        enum class Preparation { Waiting, Ready, Failed };
        Preparation PrepareStaticMeshes(Scene& staged);
        void CancelPreparation();

	private:
		struct Impl;
		Scope<Impl> m_Impl;
	};

}
