#include "tcpch.h"
#include "PhysicsAsset.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace TomCat {

	namespace {

		uint64_t HashStr64(uint64_t seed, std::string_view s) noexcept
		{
			for (unsigned char c : s)
			{
				seed ^= static_cast<uint64_t>(c);
				seed *= 1099511628211ULL;
			}
			seed ^= 0xFFULL;
			seed *= 1099511628211ULL;
			return seed;
		}

	}

	std::vector<std::string> PhysicsAsset::BuildSkeletonBonePaths(const SkeletonArtifact& skeleton)
	{
		const size_t n = skeleton.Bones.size();
		std::vector<std::string> paths(n);
		for (size_t i = 0; i < n; ++i)
		{
			std::vector<std::string> chain;
			int32_t cur = static_cast<int32_t>(i);
			size_t guard = 0;
			while (cur >= 0 && static_cast<size_t>(cur) < n && guard++ <= n)
			{
				const std::string& nm = skeleton.Bones[static_cast<size_t>(cur)].Name;
				chain.push_back(nm.empty() ? ("Bone_" + std::to_string(cur)) : nm);
				cur = skeleton.Bones[static_cast<size_t>(cur)].Parent;
			}
			std::reverse(chain.begin(), chain.end());
			std::string full;
			for (size_t k = 0; k < chain.size(); ++k)
			{
				if (k) full.push_back('/');
				full += chain[k];
			}
			paths[i] = std::move(full);
		}
		return paths;
	}

	uint64_t PhysicsAsset::ComputeSkeletonSignature(const SkeletonArtifact& skeleton)
	{
		const auto paths = BuildSkeletonBonePaths(skeleton);
		uint64_t sig = 14695981039346656037ULL;
		sig ^= static_cast<uint64_t>(paths.size());
		sig *= 1099511628211ULL;
		for (const auto& p : paths)
			sig = HashStr64(sig, p);
		return sig;
	}

	bool PhysicsAsset::Validate(std::string& error) const
	{
		error.clear();
		if (Version != CurrentVersion)
		{
			error = "Unsupported .tcphysics version: " + std::to_string(Version);
			return false;
		}
		if (!std::isfinite(TotalMass) || TotalMass <= 0.0f)
		{
			error = "TotalMass must be positive and finite.";
			return false;
		}
		if (!std::isfinite(RecoverBlendDuration) || RecoverBlendDuration < 0.05f)
		{
			error = "RecoverBlendDuration must be >= 0.05 seconds and finite.";
			return false;
		}
		if (Bones.empty())
		{
			error = "PhysicsAsset must contain at least one bone.";
			return false;
		}

		std::unordered_set<std::string> seenPaths;
		double totalWeight = 0.0;
		for (size_t i = 0; i < Bones.size(); ++i)
		{
			const auto& b = Bones[i];
			const std::string prefix = "Bone[" + std::to_string(i) + "] ('" + b.BonePath + "'): ";
			if (b.BonePath.empty())
			{
				error = prefix + "BonePath cannot be empty.";
				return false;
			}
			if (!seenPaths.insert(b.BonePath).second)
			{
				error = prefix + "Duplicate BonePath '" + b.BonePath + "'.";
				return false;
			}
			if (!std::isfinite(b.MassWeight) || b.MassWeight < 0.0f)
			{
				error = prefix + "MassWeight must be non-negative and finite.";
				return false;
			}
			totalWeight += static_cast<double>(b.MassWeight);
			if (!std::isfinite(b.CapsuleRadius) || b.CapsuleRadius <= 0.0f)
			{
				error = prefix + "CapsuleRadius must be strictly positive and finite.";
				return false;
			}
			if (!std::isfinite(b.CapsuleHalfHeight) || b.CapsuleHalfHeight < 0.0f)
			{
				error = prefix + "CapsuleHalfHeight must be non-negative and finite.";
				return false;
			}
			if (!std::isfinite(b.SwingConeDeg) || b.SwingConeDeg < 0.0f || b.SwingConeDeg > 175.0f)
			{
				error = prefix + "SwingConeDeg must be within [0, 175].";
				return false;
			}
			if (!std::isfinite(b.TwistMinDeg) || !std::isfinite(b.TwistMaxDeg)
				|| b.TwistMinDeg < -175.0f || b.TwistMaxDeg > 175.0f || b.TwistMinDeg > b.TwistMaxDeg)
			{
				error = prefix + "TwistMinDeg/TwistMaxDeg must be within [-175, 175] with TwistMin <= TwistMax.";
				return false;
			}
		}
		if (totalWeight <= 0.0)
		{
			error = "Sum of bone MassWeight values must be strictly positive.";
			return false;
		}
		return true;
	}

	bool PhysicsAsset::Encode(std::string& text, std::string& error) const
	{
		if (!Validate(error))
			return false;
		YAML::Node root;
		YAML::Node doc = root["TomCatPhysicsAsset"];
		doc["Version"] = Version;
		doc["SourceMesh"] = static_cast<uint64_t>(SourceMesh);
		doc["SkeletonSignature"] = SkeletonSignature;
		doc["TotalMass"] = TotalMass;
		doc["RecoverBlendDuration"] = RecoverBlendDuration;
		doc["StartPhysical"] = StartPhysical;
		YAML::Node bonesNode(YAML::NodeType::Sequence);
		for (const auto& b : Bones)
		{
			YAML::Node n;
			n["BonePath"] = b.BonePath;
			n["ParentPath"] = b.ParentPath;
			n["MassWeight"] = b.MassWeight;
			n["CapsuleRadius"] = b.CapsuleRadius;
			n["CapsuleHalfHeight"] = b.CapsuleHalfHeight;
			n["FitLocked"] = b.FitLocked;
			n["LimitsEnabled"] = b.LimitsEnabled;
			n["SwingConeDeg"] = b.SwingConeDeg;
			n["TwistMinDeg"] = b.TwistMinDeg;
			n["TwistMaxDeg"] = b.TwistMaxDeg;
			bonesNode.push_back(n);
		}
		doc["Bones"] = bonesNode;
		YAML::Emitter out;
		out << root;
		text = out.c_str();
		return true;
	}

	bool PhysicsAsset::Decode(std::string_view text, PhysicsAsset& out, std::string& error)
	{
		error.clear();
		try
		{
			const YAML::Node root = YAML::Load(std::string(text));
			if (!root || !root.IsMap() || !root["TomCatPhysicsAsset"] || !root["TomCatPhysicsAsset"].IsMap())
			{
				error = "Missing TomCatPhysicsAsset root node.";
				return false;
			}
			const YAML::Node doc = root["TomCatPhysicsAsset"];
			PhysicsAsset parsed;
			parsed.Version = doc["Version"] ? doc["Version"].as<uint32_t>() : 0u;
			parsed.SourceMesh = AssetHandle(doc["SourceMesh"] ? doc["SourceMesh"].as<uint64_t>() : 0ULL);
			parsed.SkeletonSignature = doc["SkeletonSignature"] ? doc["SkeletonSignature"].as<uint64_t>() : 0ULL;
			if (doc["TotalMass"]) parsed.TotalMass = doc["TotalMass"].as<float>();
			if (doc["RecoverBlendDuration"]) parsed.RecoverBlendDuration = doc["RecoverBlendDuration"].as<float>();
			if (doc["StartPhysical"]) parsed.StartPhysical = doc["StartPhysical"].as<bool>();

			const YAML::Node bonesNode = doc["Bones"];
			if (!bonesNode || !bonesNode.IsSequence())
			{
				error = "TomCatPhysicsAsset.Bones must be a sequence.";
				return false;
			}
			parsed.Bones.reserve(bonesNode.size());
			for (size_t i = 0; i < bonesNode.size(); ++i)
			{
				const YAML::Node n = bonesNode[i];
				if (!n.IsMap())
				{
					error = "Bone entry is not a map.";
					return false;
				}
				PhysicsAssetBone b;
				if (n["BonePath"]) b.BonePath = n["BonePath"].as<std::string>();
				if (n["ParentPath"]) b.ParentPath = n["ParentPath"].as<std::string>();
				if (n["MassWeight"]) b.MassWeight = n["MassWeight"].as<float>();
				if (n["CapsuleRadius"]) b.CapsuleRadius = n["CapsuleRadius"].as<float>();
				if (n["CapsuleHalfHeight"]) b.CapsuleHalfHeight = n["CapsuleHalfHeight"].as<float>();
				if (n["FitLocked"]) b.FitLocked = n["FitLocked"].as<bool>();
				if (n["LimitsEnabled"]) b.LimitsEnabled = n["LimitsEnabled"].as<bool>();
				if (n["SwingConeDeg"]) b.SwingConeDeg = n["SwingConeDeg"].as<float>();
				if (n["TwistMinDeg"]) b.TwistMinDeg = n["TwistMinDeg"].as<float>();
				if (n["TwistMaxDeg"]) b.TwistMaxDeg = n["TwistMaxDeg"].as<float>();
				parsed.Bones.push_back(std::move(b));
			}
			if (!parsed.Validate(error))
				return false;
			out = std::move(parsed);
			return true;
		}
		catch (const std::exception& ex)
		{
			error = ex.what();
			return false;
		}
	}

	bool PhysicsAsset::VisitAssetReferences(const AuthoringAssetReferenceVisitor& visit) const
	{
		if (static_cast<uint64_t>(SourceMesh) != 0)
		{
			AuthoringAssetReference ref;
			ref.Handle = SourceMesh;
			ref.ExpectedType = AssetType::Mesh;
			ref.PropertyPath = "TomCatPhysicsAsset.SourceMesh";
			if (!visit(ref))
				return false;
		}
		return true;
	}

	PhysicsAsset PhysicsAsset::AutoFitFromSkeleton(
		const SkeletonArtifact& skeleton,
		AssetHandle sourceMesh,
		float totalMass,
		const PhysicsAsset* existingPreserveLocked,
		PhysicsAssetFitDiff* outDiff)
	{
		if (outDiff)
			*outDiff = PhysicsAssetFitDiff{};

		PhysicsAsset result;
		result.SourceMesh = sourceMesh;
		result.SkeletonSignature = ComputeSkeletonSignature(skeleton);
		result.TotalMass = std::max(1.0f, totalMass);
		if (existingPreserveLocked)
		{
			result.RecoverBlendDuration = existingPreserveLocked->RecoverBlendDuration;
			result.StartPhysical = existingPreserveLocked->StartPhysical;
		}

		const auto fullPaths = BuildSkeletonBonePaths(skeleton);
		const auto wizard = RagdollController::AutoFitFromSkeleton(skeleton, result.TotalMass);

		std::unordered_map<std::string, const PhysicsAssetBone*> prevByPath;
		if (existingPreserveLocked)
		{
			for (const auto& b : existingPreserveLocked->Bones)
				prevByPath[b.BonePath] = &b;
		}

		std::unordered_set<std::string> seenNew;
		for (size_t i = 0; i < skeleton.Bones.size() && i < wizard.Bones.size(); ++i)
		{
			const std::string& path = fullPaths[i];
			if (!seenNew.insert(path).second)
				continue; // Reject duplicate full path rather than producing invalid duplicate keys.

			const int32_t parentIdx = skeleton.Bones[i].Parent;
			const std::string parentPath = (parentIdx >= 0 && static_cast<size_t>(parentIdx) < fullPaths.size())
				? fullPaths[static_cast<size_t>(parentIdx)] : std::string{};

			auto prevIt = prevByPath.find(path);
			if (prevIt != prevByPath.end() && prevIt->second->FitLocked)
			{
				PhysicsAssetBone kept = *prevIt->second;
				kept.ParentPath = parentPath;
				result.Bones.push_back(std::move(kept));
				if (outDiff)
					outDiff->PreservedLockedBones.push_back(path);
				continue;
			}

			PhysicsAssetBone b;
			b.BonePath = path;
			b.ParentPath = parentPath;
			b.MassWeight = std::max(0.001f, wizard.Bones[i].MassFraction);
			b.CapsuleRadius = std::max(0.01f, wizard.Bones[i].CapsuleRadius);
			b.CapsuleHalfHeight = std::max(0.0f, wizard.Bones[i].CapsuleHalfHeight);
			b.FitLocked = false;
			b.LimitsEnabled = true;
			b.SwingConeDeg = wizard.Bones[i].SwingConeDeg;
			b.TwistMinDeg = wizard.Bones[i].TwistMinDeg;
			b.TwistMaxDeg = wizard.Bones[i].TwistMaxDeg;

			if (outDiff)
			{
				if (prevIt == prevByPath.end())
					outDiff->AddedBones.push_back(path);
				else
					outDiff->UpdatedBones.push_back(path);
			}
			result.Bones.push_back(std::move(b));
		}

		if (existingPreserveLocked && outDiff)
		{
			for (const auto& oldBone : existingPreserveLocked->Bones)
			{
				if (!seenNew.contains(oldBone.BonePath))
					outDiff->RemovedBones.push_back(oldBone.BonePath);
			}
		}

		return result;
	}

	bool PhysicsAsset::BindToSkeleton(
		const SkeletonArtifact& skeleton,
		float overrideTotalMass,
		std::vector<RagdollBoneConfig>& outConfigs,
		std::vector<int32_t>& outRigBoneIndices,
		PhysicsAssetBindingReport& report) const
	{
		outConfigs.clear();
		outRigBoneIndices.clear();
		report = PhysicsAssetBindingReport{};
		report.RequestedTotalMass = std::max(1.0f, overrideTotalMass > 0.0f ? overrideTotalMass : TotalMass);

		const uint64_t liveSig = ComputeSkeletonSignature(skeleton);
		report.SignatureMatched = (SkeletonSignature != 0 && SkeletonSignature == liveSig);
		if (!report.SignatureMatched && SkeletonSignature != 0)
			report.Warnings.push_back("Skeleton signature differs from authored PhysicsAsset; binding strictly by full BonePath.");

		const auto fullPaths = BuildSkeletonBonePaths(skeleton);
		std::unordered_map<std::string, int32_t> pathToRig;
		std::unordered_set<std::string> ambiguousPaths;
		for (size_t i = 0; i < fullPaths.size(); ++i)
		{
			if (!pathToRig.emplace(fullPaths[i], static_cast<int32_t>(i)).second)
				ambiguousPaths.insert(fullPaths[i]);
		}
		for (const auto& dup : ambiguousPaths)
		{
			report.DuplicateSkeletonPaths.push_back(dup);
			pathToRig.erase(dup);
			report.Warnings.push_back("Skeleton contains ambiguous duplicate full bone path '" + dup + "'; excluded from auto-binding.");
		}

		double weightSum = 0.0;
		for (const auto& b : Bones)
		{
			if (pathToRig.contains(b.BonePath))
				weightSum += static_cast<double>(std::max(0.0f, b.MassWeight));
		}
		if (weightSum <= 0.0)
			weightSum = 1.0;

		for (const auto& b : Bones)
		{
			auto it = pathToRig.find(b.BonePath);
			if (it == pathToRig.end())
			{
				report.MissingBonePaths.push_back(b.BonePath);
				continue;
			}
			RagdollBoneConfig cfg;
			cfg.BoneName = b.BonePath;
			cfg.ParentBone = b.ParentPath;
			cfg.MassFraction = static_cast<float>(std::max(0.0f, b.MassWeight) / weightSum);
			cfg.CapsuleRadius = std::max(0.01f, b.CapsuleRadius);
			cfg.CapsuleHalfHeight = std::max(0.0f, b.CapsuleHalfHeight);
			cfg.LimitsEnabled = b.LimitsEnabled;
			cfg.SwingConeDeg = b.SwingConeDeg;
			cfg.TwistMinDeg = b.TwistMinDeg;
			cfg.TwistMaxDeg = b.TwistMaxDeg;

			const float effectiveMass = std::max(0.25f, report.RequestedTotalMass * std::max(0.01f, cfg.MassFraction));
			report.EffectiveTotalMass += effectiveMass;

			outConfigs.push_back(std::move(cfg));
			outRigBoneIndices.push_back(it->second);
		}

		report.BoundBoneCount = static_cast<uint32_t>(outConfigs.size());
		report.Valid = !outConfigs.empty();
		return report.Valid;
	}

}
