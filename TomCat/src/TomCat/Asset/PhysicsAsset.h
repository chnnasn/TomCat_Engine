#pragma once

#include "Advanced2DAuthoringAssets.h"
#include "SkeletonArtifact.h"
#include "TomCat/Physics3D/Physics3DAdvanced.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace TomCat {

	struct PhysicsAssetBone
	{
		std::string BonePath;
		std::string ParentPath;
		float MassWeight = 1.0f;
		float CapsuleRadius = 0.12f;
		float CapsuleHalfHeight = 0.20f;
		bool FitLocked = false;
		bool LimitsEnabled = false;
		float SwingConeDeg = 45.0f;
		float TwistMinDeg = -30.0f;
		float TwistMaxDeg = 30.0f;

		bool operator==(const PhysicsAssetBone&) const = default;
	};

	struct PhysicsAssetFitDiff
	{
		std::vector<std::string> AddedBones;
		std::vector<std::string> RemovedBones;
		std::vector<std::string> UpdatedBones;
		std::vector<std::string> PreservedLockedBones;
	};

	struct PhysicsAssetBindingReport
	{
		bool Valid = false;
		bool SignatureMatched = false;
		float RequestedTotalMass = 75.0f;
		float EffectiveTotalMass = 0.0f;
		uint32_t BoundBoneCount = 0;
		std::vector<std::string> MissingBonePaths;
		std::vector<std::string> DuplicateSkeletonPaths;
		std::vector<std::string> Warnings;
	};

	struct PhysicsAsset
	{
		static constexpr uint32_t CurrentVersion = 1;

		uint32_t Version = CurrentVersion;
		AssetHandle SourceMesh = AssetHandle(0);
		uint64_t SkeletonSignature = 0;
		float TotalMass = 75.0f;
		float RecoverBlendDuration = 0.35f;
		bool StartPhysical = false;
		std::vector<PhysicsAssetBone> Bones;

		bool Validate(std::string& error) const;
		bool Encode(std::string& text, std::string& error) const;
		static bool Decode(std::string_view text, PhysicsAsset& out, std::string& error);
		bool VisitAssetReferences(const AuthoringAssetReferenceVisitor& visit) const;

		// Full hierarchical bone path helpers (prevents duplicate leaf-name aliasing).
		static std::vector<std::string> BuildSkeletonBonePaths(const SkeletonArtifact& skeleton);
		static uint64_t ComputeSkeletonSignature(const SkeletonArtifact& skeleton);

		// Fits from a SkeletonArtifact via RagdollController::AutoFitFromSkeleton.
		// If existingPreserveLocked is provided, bones marked FitLocked keep their authored values.
		static PhysicsAsset AutoFitFromSkeleton(
			const SkeletonArtifact& skeleton,
			AssetHandle sourceMesh,
			float totalMass = 75.0f,
			const PhysicsAsset* existingPreserveLocked = nullptr,
			PhysicsAssetFitDiff* outDiff = nullptr);

		// Binds strictly by full BonePath (never fuzzy leaf names).
		bool BindToSkeleton(
			const SkeletonArtifact& skeleton,
			float overrideTotalMass,
			std::vector<RagdollBoneConfig>& outConfigs,
			std::vector<int32_t>& outRigBoneIndices,
			PhysicsAssetBindingReport& report) const;
	};

}
