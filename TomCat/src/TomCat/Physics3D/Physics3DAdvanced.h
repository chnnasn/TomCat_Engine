#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Scene/Components.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace TomCat {

	// ---- 1. Double-Buffered Read-Only Physics Debug Snapshot ----

	enum class PhysicsDebugShapeKind : uint8_t
	{
		Box = 0,
		Sphere,
		Capsule,
		Mesh
	};

	struct PhysicsDebugBody
	{
		UUID EntityId{ 0 };
		PhysicsDebugShapeKind Shape = PhysicsDebugShapeKind::Box;
		glm::vec3 Position{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		glm::vec3 Extents{ 0.5f }; // Box half-extents, or (radius, halfHeight, 0)
		uint16_t CollisionLayer = 1;
		bool IsDynamic = false;
		bool IsSleeping = false;
		bool IsTrigger = false;
	};

	struct PhysicsDebugConstraint
	{
		UUID EntityId{ 0 };
		glm::vec3 AnchorA{ 0.0f };
		glm::vec3 AnchorB{ 0.0f };
		glm::vec3 Axis{ 0.0f, 1.0f, 0.0f };
		float LimitMin = 0.0f;
		float LimitMax = 0.0f;
	};

	struct PhysicsDebugContact
	{
		UUID EntityA{ 0 };
		UUID EntityB{ 0 };
		glm::vec3 Point{ 0.0f };
		glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
		float Penetration = 0.0f;
	};

	struct PhysicsDebugSnapshot
	{
		uint64_t StepIndex = 0;
		std::vector<PhysicsDebugBody> Bodies;
		std::vector<PhysicsDebugConstraint> Constraints;
		std::vector<PhysicsDebugContact> Contacts;
		uint32_t TruncatedContacts = 0;
	};

	struct PhysicsDebugFilter
	{
		bool Enabled = false;
		bool ShowStatic = true;
		bool ShowDynamic = true;
		bool ShowTriggers = true;
		bool ShowConstraints = true;
		bool ShowContacts = true;
		bool DepthTest = true;
		bool FreezeLastFrame = false;
		uint16_t LayerMask = 0xFFFF;
		float MaxDistance = 150.0f;
		std::unordered_set<uint64_t> SelectedOnly;
	};

	class PhysicsDebugBuffer
	{
	public:
		static constexpr size_t MaxContactsPerSnapshot = 2048;

		void SetEnabled(bool enabled) { m_Enabled = enabled; }
		bool IsEnabled() const { return m_Enabled; }
		void SetFreeze(bool frozen) { m_Frozen = frozen; }
		bool IsFrozen() const { return m_Frozen; }

		// Called by Physics3DWorld after fixed step; no-op when disabled!
		void BeginWrite(uint64_t stepIndex);
		void WriteBody(const PhysicsDebugBody& body);
		void WriteConstraint(const PhysicsDebugConstraint& constraint);
		void WriteContact(const PhysicsDebugContact& contact);
		void Publish();

		// Safe read-only snapshot for Scene debug overlay (never touches live Jolt world).
		PhysicsDebugSnapshot GetReadSnapshot(const PhysicsDebugFilter& filter, const glm::vec3& cameraPos) const;

	private:
		bool m_Enabled = false;
		bool m_Frozen = false;
		PhysicsDebugSnapshot m_Back;
		PhysicsDebugSnapshot m_Front;
		mutable std::mutex m_Mutex;
	};

	// ---- 2. Ragdoll System (Animated / Physical / Recovering + Velocity Transfer + Wizard) ----

	enum class RagdollState : uint8_t
	{
		Animated = 0,
		Physical,
		Recovering
	};

	struct RagdollBoneConfig
	{
		std::string BoneName;
		std::string ParentBone;
		float MassFraction = 0.1f;
		float CapsuleRadius = 0.12f;
		float CapsuleHalfHeight = 0.2f;
		bool LimitsEnabled = false;
		float SwingConeDeg = 45.0f;
		float TwistMinDeg = -30.0f;
		float TwistMaxDeg = 30.0f;
	};

	struct RagdollDiagnostics
	{
		float EffectiveTotalMass = 0.0f;
		float MaxGroundPenetration = 0.0f;
		float MaxBoneLengthError = 0.0f;
		uint32_t RecoverFrameCount = 0;
		uint32_t InvalidBoneCount = 0;
		uint32_t JointLimitClamps = 0;
	};

	struct RagdollBonePose
	{
		glm::vec3 Position{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
	};

	struct RagdollBoneBody
	{
		std::string BoneName;
		glm::vec3 Position{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		glm::vec3 LinearVelocity{ 0.0f };
		glm::vec3 AngularVelocity{ 0.0f };
		float Mass = 5.0f;
	};

	struct SkeletonArtifact;

	struct DynamicRigidCollider
	{
		UUID EntityId{ 0 };
		int32_t Shape = 0; // 0 = Sphere, 1 = Box (OBB/AABB), 2 = Capsule
		glm::vec3 Center{ 0.0f };
		glm::vec3 HalfExtents{ 0.5f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		float Radius = 0.5f;
		float HalfHeight = 0.5f;
		glm::vec3 Velocity{ 0.0f };
		float Mass = 10.0f;
		bool IsDynamic = true;
	};

	struct PhysicsImpulseFeedback
	{
		UUID EntityId{ 0 };
		glm::vec3 Impulse{ 0.0f };
		glm::vec3 WorldPoint{ 0.0f };
	};

	struct RagdollWizardReport
	{
		bool Valid = true;
		std::vector<RagdollBoneConfig> Bones;
		std::vector<std::string> Warnings;
	};

	class RagdollController
	{
	public:
		static RagdollWizardReport AutoFitWizard(
			const std::vector<std::pair<std::string, float>>& boneLengths,
			float totalMass = 75.0f);

		// Auto-fits an articulated ragdoll directly from any character SkeletonArtifact.
		static RagdollWizardReport AutoFitFromSkeleton(
			const SkeletonArtifact& skeleton,
			float totalMass = 75.0f);

		void Configure(const std::vector<RagdollBoneConfig>& bones, float totalMass = 75.0f);

		// Switches Animated -> Physical initializing bone velocities from previous 2 animation frames.
		bool ActivatePhysical(
			const std::vector<RagdollBonePose>& prevFramePoses,
			const std::vector<RagdollBonePose>& currFramePoses,
			float dt);

		// Advances physical bodies under gravity, articulated parent-child constraints, ground plane,
		// and dynamic scene rigidbody collisions when Physical, or blends back when Recovering.
		void Step(float dt, float groundY = 0.0f,
			const std::vector<RagdollBonePose>* targetGetUpPose = nullptr,
			const std::vector<DynamicRigidCollider>* dynamicColliders = nullptr,
			std::vector<PhysicsImpulseFeedback>* outImpulses = nullptr);

		// Switches Physical -> Recovering if standing clearance is available.
		bool BeginRecover(bool standingClearanceFree, float blendDuration = 0.35f);

		void ReturnToAnimated();
		void ClearBodies();

		RagdollState GetState() const { return m_State; }
		const std::vector<RagdollBoneConfig>& GetConfig() const { return m_Config; }
		const std::vector<RagdollBoneBody>& GetBodies() const { return m_Bodies; }
		const RagdollDiagnostics& GetDiagnostics() const { return m_Diagnostics; }
		bool ShouldSuspendCharacterController() const { return m_State == RagdollState::Physical; }
		float GetRecoverBlendAlpha() const { return m_RecoverAlpha; }
		float GetPhysicsBlendWeight() const
		{
			if (m_State == RagdollState::Physical) return 1.0f;
			if (m_State == RagdollState::Recovering) return 1.0f - m_RecoverAlpha;
			return 0.0f;
		}

	private:
		RagdollState m_State = RagdollState::Animated;
		std::vector<RagdollBoneConfig> m_Config;
		std::vector<int32_t> m_ParentIndices;
		std::vector<float> m_RestParentDistances;
		std::vector<glm::quat> m_RestRelativeRotations;
		std::vector<glm::vec3> m_RestLocalDirections;
		std::vector<RagdollBoneBody> m_Bodies;
		RagdollDiagnostics m_Diagnostics;
		float m_TotalMass = 75.0f;
		float m_RecoverElapsed = 0.0f;
		float m_RecoverDuration = 0.35f;
		float m_RecoverAlpha = 0.0f;
	};

	// ---- 3. Vehicle & WheelCollider (Fixed-Step Suspension, Tire Grip, Interpolated Visual Wheels) ----

	struct WheelSpec
	{
		glm::vec3 LocalAttachOffset{ 0.0f };
		float Radius = 0.35f;
		float SuspensionRestLength = 0.30f;
		float SuspensionStiffness = 35000.0f;
		float SuspensionDamping = 4500.0f;
		float PeakGrip = 1.15f;
		bool Steerable = false;
		bool Driven = true;
	};

	struct WheelRuntimeState
	{
		bool Grounded = false;
		float Compression = 0.0f;
		float SteerAngleRad = 0.0f;
		float SpinAngleRad = 0.0f;
		float LateralSlip = 0.0f;
		float VerticalLoad = 0.0f;
		glm::vec3 ContactPoint{ 0.0f };
		glm::vec3 VisualLocalPosition{ 0.0f };
	};

	struct VehicleInput
	{
		float Throttle = 0.0f; // [-1, 1]
		float Brake = 0.0f;    // [0, 1]
		float Steer = 0.0f;    // [-1, 1]
		bool Handbrake = false;
	};

	class VehicleSimulation3D
	{
	public:
		float ChassisMass = 1400.0f;
		float MaxEngineForce = 12000.0f;
		float MaxBrakeForce = 18000.0f;
		float MaxSteerAngleRad = 0.52f;
		glm::vec3 Position{ 0.0f, 0.8f, 0.0f };
		glm::vec3 Velocity{ 0.0f };
		float YawRad = 0.0f;
		std::vector<WheelSpec> Wheels;
		std::vector<WheelRuntimeState> WheelStates;

		static VehicleSimulation3D CreateFourWheelSedan();

		// Deterministic fixed-step integration using ground height callback.
		void StepFixed(float fixedDt, const VehicleInput& input,
			const std::function<float(float x, float z)>& groundHeightFn);

		glm::vec3 GetInterpolatedPosition(float alpha) const;

	private:
		glm::vec3 m_PrevPosition{ 0.0f, 0.8f, 0.0f };
	};

	// ---- 4. Cloth & SoftBody Solver (Pinned Weights, Constraints, Closed-Manifold Check, Sleep LOD) ----

	struct ClothVertex
	{
		glm::vec3 Position{ 0.0f };
		glm::vec3 PrevPosition{ 0.0f };
		float InvMass = 1.0f; // 0 = pinned fixed vertex
	};

	struct ClothConstraint
	{
		uint32_t A = 0;
		uint32_t B = 0;
		float RestLength = 1.0f;
		float Stiffness = 0.9f;
	};

	struct ClothCapsuleCollider
	{
		glm::vec3 Start{ 0.0f };
		glm::vec3 End{ 0.0f, 1.0f, 0.0f };
		float Radius = 0.25f;
	};

	class ClothSimulator
	{
	public:
		static ClothSimulator CreateFlagGrid(uint32_t cols, uint32_t rows, float spacing, bool pinLeftEdge = true);

		void Step(float dt, const glm::vec3& gravity, const glm::vec3& wind,
			const std::vector<ClothCapsuleCollider>& capsules = {},
			uint32_t substeps = 2, uint32_t iterations = 4, float cameraDistance = 0.0f);

		// Resets Verlet history on entity teleport so cloth never explodes.
		void TeleportReset(const glm::vec3& worldDelta);

		// Collides cloth particles against dynamic scene rigid bodies and emits impulse feedback.
		uint32_t CollideWithRigidBodies(const std::vector<DynamicRigidCollider>& colliders,
			const glm::vec3& clothWorldOrigin, float dt,
			std::vector<PhysicsImpulseFeedback>* outImpulses = nullptr);

		// Builds a renderable cloth mesh with recomputed smooth normals and UVs.
		void BuildRenderMesh(std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const;

		bool IsSleeping() const { return m_Sleeping; }
		float GetMaxConstraintError() const { return m_MaxConstraintError; }
		uint32_t GetColumns() const { return m_Columns; }
		uint32_t GetRows() const { return m_Rows; }
		const std::vector<ClothVertex>& GetVertices() const { return m_Vertices; }

		float SleepDistance = 60.0f;

	private:
		uint32_t m_Columns = 0;
		uint32_t m_Rows = 0;
		std::vector<ClothVertex> m_Vertices;
		std::vector<ClothConstraint> m_Constraints;
		bool m_Sleeping = false;
		float m_MaxConstraintError = 0.0f;
	};

	struct SoftBodyValidation
	{
		bool IsClosedManifold = false;
		uint32_t OpenBoundaryEdges = 0;
		std::string Diagnostic;
	};

	class SoftBodySimulator
	{
	public:
		// Verifies every directed edge (a,b) has an opposite (b,a) so volume preservation is well-defined.
		static SoftBodyValidation ValidateClosedMesh(const std::vector<uint32_t>& indices);

		bool Initialize(const std::vector<glm::vec3>& restPositions,
			const std::vector<uint32_t>& triangleIndices,
			float volumeStiffness = 0.85f,
			std::string* outError = nullptr);

		void Step(float dt, const glm::vec3& gravity, float floorY = 0.0f, uint32_t iterations = 4);
		uint32_t CollideWithRigidBodies(const std::vector<DynamicRigidCollider>& colliders, float dt,
			std::vector<PhysicsImpulseFeedback>* outImpulses = nullptr);
		void BuildRenderMesh(std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices,
			const glm::vec3& localOrigin) const;
		float ComputeCurrentVolume() const;
		float GetRestVolume() const { return m_RestVolume; }
		float GetVolumeErrorRatio() const;
		float GetMaxSpeed() const { return m_MaxSpeed; }
		bool IsSleeping() const { return m_Sleeping; }
		const std::vector<glm::vec3>& GetPositions() const { return m_Positions; }
		const std::vector<uint32_t>& GetIndices() const { return m_Indices; }

	private:
		std::vector<glm::vec3> m_Positions;
		std::vector<glm::vec3> m_PrevPositions;
		std::vector<uint32_t> m_Indices;
		std::vector<ClothConstraint> m_EdgeConstraints;
		float m_RestVolume = 0.0f;
		float m_VolumeStiffness = 0.85f;
		float m_MaxSpeed = 0.0f;
		bool m_Sleeping = false;
	};

} // namespace TomCat
