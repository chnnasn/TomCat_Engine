#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Renderer/Mesh.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace TomCat {

	// ---- 1. Deterministic Pose Evaluation Pipeline Contract ----

	enum class PoseStage : uint8_t
	{
		SourceSample = 0,
		HumanoidRetarget,
		LayerBlend,
		RootMotion,
		IKSolve,
		PhysicsBlend,
		Skinning
	};

	struct BoneWriteMask
	{
		std::vector<bool> PhysicsOwned; // Bones fully owned by Ragdoll skip IK cleanly.
		bool CanWriteInStage(size_t boneIndex, PoseStage stage) const
		{
			if (stage == PoseStage::IKSolve && boneIndex < PhysicsOwned.size() && PhysicsOwned[boneIndex])
				return false;
			return true;
		}
	};

	// ---- 2. IK Target Gizmo Editing & Undo Transaction ----

	struct IkGizmoDragResult
	{
		bool Valid = false;
		glm::vec3 NewLocalOffset{ 0.0f };
		bool ClampedToReach = false;
		bool CollinearWarning = false;
		std::string Diagnostic;
	};

	class IkGizmoController
	{
	public:
		bool BeginDrag(const glm::vec3& initialLocalOffset);
		IkGizmoDragResult UpdateDrag(
			const glm::vec3& targetWorldPos,
			const glm::mat4& parentWorldMatrix,
			const glm::vec3& rootJointWorldPos,
			float upperBoneLen,
			float lowerBoneLen);
		glm::vec3 CommitDrag();
		glm::vec3 CancelDrag();

		bool IsDragging() const { return m_Dragging; }
		glm::vec3 GetUndoStartOffset() const { return m_InitialOffset; }

	private:
		bool m_Dragging = false;
		glm::vec3 m_InitialOffset{ 0.0f };
		glm::vec3 m_CurrentOffset{ 0.0f };
	};

	// ---- 3. Blend Shapes / Morph Targets ----

	struct MorphTargetDef
	{
		UUID Id;
		std::string Name;
		float DefaultWeight = 0.0f;
		std::vector<glm::vec3> PositionDeltas;
		std::vector<glm::vec3> NormalDeltas;
		std::vector<glm::vec3> TangentDeltas;
	};

	struct MorphTargetChunk
	{
		uint32_t BaseVertexCount = 0;
		std::vector<MorphTargetDef> Targets;

		bool IsEmpty() const { return Targets.empty(); }

		// Remaps morph deltas after mesh importer vertex split/reorder/LOD generation.
		MorphTargetChunk RemapForVertices(const std::vector<uint32_t>& newToOriginalVertex) const;
	};

	struct MorphEvalReport
	{
		uint32_t ActiveTargetCount = 0;
		bool BypassedZeroWeight = false;
		bool UsedGpuFastPath = false;
		bool UsedCpuFallback = false;
		std::array<int32_t, 4> GpuSlotIndices{ -1, -1, -1, -1 };
		glm::vec3 DeformedBoundsMin{ 0.0f };
		glm::vec3 DeformedBoundsMax{ 0.0f };
	};

	class MorphTargetEvaluator
	{
	public:
		static constexpr uint32_t MaxGpuActiveTargets = 4;

		static MorphEvalReport Evaluate(
			const std::vector<Vertex>& baseVertices,
			const MorphTargetChunk& chunk,
			const std::vector<float>& weights,
			std::vector<Vertex>& outDeformed);
	};

	// ---- 4. Humanoid Avatar Retargeting & Foot Lock IK ----

	enum class HumanoidBone : uint8_t
	{
		Hips = 0,
		Spine,
		Chest,
		Neck,
		Head,
		LeftUpperArm,
		LeftLowerArm,
		LeftHand,
		RightUpperArm,
		RightLowerArm,
		RightHand,
		LeftUpperLeg,
		LeftLowerLeg,
		LeftFoot,
		RightUpperLeg,
		RightLowerLeg,
		RightFoot,
		// Optional twist bones (graceful degradation if missing)
		LeftForearmTwist,
		RightForearmTwist,
		Count
	};

	struct HumanoidBoneMapping
	{
		std::string SourceBoneName;
		int32_t SourceBoneIndex = -1;
		glm::quat ReferenceLocalRotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		float BoneLength = 0.3f;
		// Full hierarchy path (e.g. "Hips/Spine/Chest") for duplicate-name & reorder resilience.
		std::string SourceBonePath;
	};

	struct HumanoidValidationReport
	{
		bool Valid = false;
		std::vector<std::string> Errors;
		std::vector<std::string> Warnings;
	};

	struct LimbGoal
	{
		float Weight = 0;
		glm::vec3 Target{0}, Pole{0,0,1};
		// Optional persistent scene-entity target UUID (0 = use local Target directly).
		uint64_t TargetEntityId = 0;
		glm::vec3 LocalOffset{ 0.0f };
		float RotationWeight = 0.0f;
		float MaxReach = 0.0f;
	};

	struct ExpressionPreset
	{
		std::string Name;
		std::unordered_map<std::string, float> Weights;
	};

	struct ExpressionCurve
	{
		std::string Target;
		std::vector<glm::vec2> Keys; // seconds, normalized weight
		float Sample(float time) const;
	};

	struct HumanoidAvatarAsset
	{
		uint32_t SchemaVersion = 1;
		std::string Name = "HumanoidAvatar";
		float HipHeight = 0.95f;
		float LegLength = 0.90f;
		std::array<HumanoidBoneMapping, static_cast<size_t>(HumanoidBone::Count)> Mappings;

		std::array<LimbGoal,4> Goals{}; // left hand, right hand, left foot, right foot
		std::vector<ExpressionCurve> Expressions;
		std::vector<ExpressionPreset> Presets;
		float ExpressionDuration = 1.0f;

		static bool IsRequiredBone(HumanoidBone bone);
		static const char* BoneToString(HumanoidBone bone);

		// Auto-guesses humanoid mappings from skeleton bone names & parent chain.
		static HumanoidAvatarAsset AutoGuessFromSkeleton(
			const std::string& name,
			const std::vector<std::string>& boneNames,
			float hipHeight = 0.95f,
			float legLength = 0.90f);

		HumanoidValidationReport Validate(const std::vector<int32_t>& boneParents = {}) const;
		std::string SerializeToYaml() const;
		bool DeserializeFromYaml(const std::string& yaml, std::string* outError = nullptr);
		bool SaveToFile(const std::filesystem::path& path, std::string* outError = nullptr) const;
		bool LoadFromFile(const std::filesystem::path& path, std::string* outError = nullptr);

		static std::string SerializeExpressionClipToYaml(
			const std::vector<ExpressionCurve>& curves,
			float duration,
			const std::vector<ExpressionPreset>& presets = {});
		static bool DeserializeExpressionClipFromYaml(
			const std::string& yaml,
			std::vector<ExpressionCurve>& outCurves,
			float& outDuration,
			std::vector<ExpressionPreset>& outPresets,
			std::string* outError = nullptr);
		static bool SaveExpressionClip(
			const std::filesystem::path& path,
			const std::vector<ExpressionCurve>& curves,
			float duration,
			const std::vector<ExpressionPreset>& presets = {},
			std::string* outError = nullptr);
		static bool LoadExpressionClip(
			const std::filesystem::path& path,
			std::vector<ExpressionCurve>& outCurves,
			float& outDuration,
			std::vector<ExpressionPreset>& outPresets,
			std::string* outError = nullptr);
	};

	// ---- 5. Terrain-Aware Foot Lock IK & Graceful Missing-Collision Fade ----

	struct FootGroundQueryResult
	{
		bool Hit = false;
		float Height = 0.0f;
		glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
	};

	using FootGroundQueryFn = std::function<FootGroundQueryResult(float worldX, float worldZ, float refY)>;

	struct FootLockState
	{
		bool Planted = false;
		glm::vec3 AnchorWorld{ 0.0f };
		float ActiveWeight = 0.0f;
	};

	struct FootLockResult
	{
		glm::vec3 SolvedWorldTarget{ 0.0f };
		glm::vec3 GroundNormal{ 0.0f, 1.0f, 0.0f };
		float EffectiveWeight = 0.0f;
		float HorizontalSlipMeters = 0.0f;
		bool Grounded = false;
	};

	FootLockResult SolveFootTerrainLock(
		const glm::vec3& animatedFootWorld,
		bool wantPlanted,
		float footSoleOffset,
		float maxStepHeight,
		const FootGroundQueryFn& query,
		FootLockState& inOutState,
		float blendRate = 0.25f);

	struct HumanoidPoseFrame
	{
		glm::vec3 RootTranslation{ 0.0f };
		std::array<glm::quat, static_cast<size_t>(HumanoidBone::Count)> LocalRotations;
		glm::vec3 LeftFootWorld{ 0.0f };
		glm::vec3 RightFootWorld{ 0.0f };
		bool LeftFootPlanted = false;
		bool RightFootPlanted = false;

		HumanoidPoseFrame()
		{
			LocalRotations.fill(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
		}
	};

	struct RetargetResult
	{
		bool Succeeded = false;
		HumanoidPoseFrame Pose;
		float FootSlipErrorMeters = 0.0f;
	};

	class HumanoidRetargeter
	{
	public:
		static RetargetResult RetargetFrame(
			const HumanoidAvatarAsset& sourceAvatar,
			const HumanoidAvatarAsset& targetAvatar,
			const HumanoidPoseFrame& sourceFrame,
			const glm::vec3* prevPlantedLeftFoot = nullptr,
			const glm::vec3* prevPlantedRightFoot = nullptr);
	};

} // namespace TomCat
