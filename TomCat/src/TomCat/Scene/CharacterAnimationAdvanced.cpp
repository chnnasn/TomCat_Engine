#include "tcpch.h"
#include "TomCat/Scene/CharacterAnimationAdvanced.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <unordered_set>

namespace TomCat {

	// ---- 2. IkGizmoController ----

	bool IkGizmoController::BeginDrag(const glm::vec3& initialLocalOffset)
	{
		m_Dragging = true;
		m_InitialOffset = initialLocalOffset;
		m_CurrentOffset = initialLocalOffset;
		return true;
	}

	IkGizmoDragResult IkGizmoController::UpdateDrag(
		const glm::vec3& targetWorldPos,
		const glm::mat4& parentWorldMatrix,
		const glm::vec3& rootJointWorldPos,
		float upperBoneLen,
		float lowerBoneLen)
	{
		IkGizmoDragResult res;
		const float det = glm::determinant(parentWorldMatrix);
		if (!std::isfinite(det) || std::abs(det) < 1e-8f)
		{
			res.Valid = false;
			res.Diagnostic = "Parent transform is non-invertible (singular/zero scale); IK gizmo editing disabled.";
			return res;
		}

		const float maxReach = std::max(0.01f, upperBoneLen + lowerBoneLen - 1e-3f);
		const float minReach = std::abs(upperBoneLen - lowerBoneLen) + 1e-3f;
		glm::vec3 toTarget = targetWorldPos - rootJointWorldPos;
		float dist = glm::length(toTarget);
		glm::vec3 clampedWorld = targetWorldPos;
		if (dist > maxReach)
		{
			clampedWorld = rootJointWorldPos + (toTarget / std::max(1e-6f, dist)) * maxReach;
			res.ClampedToReach = true;
			res.CollinearWarning = true;
		}
		else if (dist < minReach)
		{
			const glm::vec3 dir = dist > 1e-5f ? (toTarget / dist) : glm::vec3(0.0f, 0.0f, 1.0f);
			clampedWorld = rootJointWorldPos + dir * minReach;
			res.ClampedToReach = true;
			res.CollinearWarning = true;
		}

		const glm::mat4 invParent = glm::inverse(parentWorldMatrix);
		res.NewLocalOffset = glm::vec3(invParent * glm::vec4(clampedWorld, 1.0f));
		res.Valid = true;
		if (m_Dragging)
			m_CurrentOffset = res.NewLocalOffset;
		return res;
	}

	glm::vec3 IkGizmoController::CommitDrag()
	{
		m_Dragging = false;
		return m_CurrentOffset;
	}

	glm::vec3 IkGizmoController::CancelDrag()
	{
		m_Dragging = false;
		m_CurrentOffset = m_InitialOffset;
		return m_InitialOffset;
	}

	// ---- 3. Blend Shapes / Morph Targets ----

	MorphTargetChunk MorphTargetChunk::RemapForVertices(const std::vector<uint32_t>& newToOriginalVertex) const
	{
		MorphTargetChunk remapped;
		remapped.BaseVertexCount = static_cast<uint32_t>(newToOriginalVertex.size());
		remapped.Targets.reserve(Targets.size());
		for (const auto& t : Targets)
		{
			MorphTargetDef nt;
			nt.Id = t.Id;
			nt.Name = t.Name;
			nt.DefaultWeight = t.DefaultWeight;
			if (!t.PositionDeltas.empty())
			{
				nt.PositionDeltas.resize(newToOriginalVertex.size(), glm::vec3(0.0f));
				for (size_t i = 0; i < newToOriginalVertex.size(); ++i)
					if (newToOriginalVertex[i] < t.PositionDeltas.size())
						nt.PositionDeltas[i] = t.PositionDeltas[newToOriginalVertex[i]];
			}
			if (!t.NormalDeltas.empty())
			{
				nt.NormalDeltas.resize(newToOriginalVertex.size(), glm::vec3(0.0f));
				for (size_t i = 0; i < newToOriginalVertex.size(); ++i)
					if (newToOriginalVertex[i] < t.NormalDeltas.size())
						nt.NormalDeltas[i] = t.NormalDeltas[newToOriginalVertex[i]];
			}
			if (!t.TangentDeltas.empty())
			{
				nt.TangentDeltas.resize(newToOriginalVertex.size(), glm::vec3(0.0f));
				for (size_t i = 0; i < newToOriginalVertex.size(); ++i)
					if (newToOriginalVertex[i] < t.TangentDeltas.size())
						nt.TangentDeltas[i] = t.TangentDeltas[newToOriginalVertex[i]];
			}
			remapped.Targets.push_back(std::move(nt));
		}
		return remapped;
	}

	MorphEvalReport MorphTargetEvaluator::Evaluate(
		const std::vector<Vertex>& baseVertices,
		const MorphTargetChunk& chunk,
		const std::vector<float>& weights,
		std::vector<Vertex>& outDeformed)
	{
		MorphEvalReport rep;
		outDeformed = baseVertices;
		if (baseVertices.empty())
			return rep;

		// Identify non-zero active targets sorted by descending absolute weight.
		std::vector<std::pair<int32_t, float>> active;
		for (size_t i = 0; i < chunk.Targets.size(); ++i)
		{
			const float w = (i < weights.size()) ? weights[i] : chunk.Targets[i].DefaultWeight;
			if (std::isfinite(w) && std::abs(w) > 1e-4f)
				active.push_back({ static_cast<int32_t>(i), w });
		}
		rep.ActiveTargetCount = static_cast<uint32_t>(active.size());
		if (active.empty())
		{
			rep.BypassedZeroWeight = true;
			glm::vec3 mn(1e30f), mx(-1e30f);
			for (const auto& v : baseVertices) { mn = glm::min(mn, v.Position); mx = glm::max(mx, v.Position); }
			rep.DeformedBoundsMin = mn;
			rep.DeformedBoundsMax = mx;
			return rep;
		}

		std::sort(active.begin(), active.end(), [](const auto& a, const auto& b) {
			return std::abs(a.second) > std::abs(b.second);
		});
		if (active.size() <= MaxGpuActiveTargets)
		{
			rep.UsedGpuFastPath = true;
			for (size_t i = 0; i < active.size(); ++i)
				rep.GpuSlotIndices[i] = active[i].first;
		}
		else
		{
			// Exceeded 4-target GPU fast path -> pre-blend CPU fallback across all active targets.
			rep.UsedCpuFallback = true;
		}

		for (const auto& [tIdx, w] : active)
		{
			const auto& target = chunk.Targets[static_cast<size_t>(tIdx)];
			const size_t nPos = std::min(outDeformed.size(), target.PositionDeltas.size());
			for (size_t v = 0; v < nPos; ++v)
				outDeformed[v].Position += target.PositionDeltas[v] * w;
			const size_t nNorm = std::min(outDeformed.size(), target.NormalDeltas.size());
			for (size_t v = 0; v < nNorm; ++v)
				outDeformed[v].Normal += target.NormalDeltas[v] * w;
		}

		glm::vec3 mn(1e30f), mx(-1e30f);
		for (auto& v : outDeformed)
		{
			if (glm::length(v.Normal) > 1e-6f)
				v.Normal = glm::normalize(v.Normal);
			mn = glm::min(mn, v.Position);
			mx = glm::max(mx, v.Position);
		}
		rep.DeformedBoundsMin = mn;
		rep.DeformedBoundsMax = mx;
		return rep;
	}

	// ---- 4. HumanoidAvatarAsset & HumanoidRetargeter ----

	bool HumanoidAvatarAsset::IsRequiredBone(HumanoidBone bone)
	{
		return bone != HumanoidBone::LeftForearmTwist
			&& bone != HumanoidBone::RightForearmTwist
			&& bone != HumanoidBone::Neck
			&& bone != HumanoidBone::Chest
			&& bone != HumanoidBone::Count;
	}

	const char* HumanoidAvatarAsset::BoneToString(HumanoidBone bone)
	{
		static constexpr const char* names[] = {
			"Hips", "Spine", "Chest", "Neck", "Head",
			"LeftUpperArm", "LeftLowerArm", "LeftHand",
			"RightUpperArm", "RightLowerArm", "RightHand",
			"LeftUpperLeg", "LeftLowerLeg", "LeftFoot",
			"RightUpperLeg", "RightLowerLeg", "RightFoot",
			"LeftForearmTwist", "RightForearmTwist"
		};
		const size_t idx = static_cast<size_t>(bone);
		return idx < static_cast<size_t>(HumanoidBone::Count) ? names[idx] : "Unknown";
	}

	HumanoidAvatarAsset HumanoidAvatarAsset::AutoGuessFromSkeleton(
		const std::string& name, const std::vector<std::string>& boneNames,
		float hipHeight, float legLength)
	{
		HumanoidAvatarAsset asset;
		asset.Name = name;
		asset.HipHeight = std::max(0.1f, hipHeight);
		asset.LegLength = std::max(0.1f, legLength);

		auto toLower = [](std::string s) {
			for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return s;
		};
		auto findMatch = [&](const std::vector<std::string>& patterns) -> int32_t {
			for (size_t i = 0; i < boneNames.size(); ++i)
			{
				const std::string low = toLower(boneNames[i]);
				for (const auto& p : patterns)
					if (low.find(p) != std::string::npos)
						return static_cast<int32_t>(i);
			}
			return -1;
		};

		auto bind = [&](HumanoidBone hb, const std::vector<std::string>& pats) {
			const int32_t idx = findMatch(pats);
			if (idx >= 0)
			{
				auto& m = asset.Mappings[static_cast<size_t>(hb)];
				m.SourceBoneIndex = idx;
				m.SourceBoneName = boneNames[static_cast<size_t>(idx)];
			}
		};

		bind(HumanoidBone::Hips, { "hips", "pelvis" });
		bind(HumanoidBone::Spine, { "spine" });
		bind(HumanoidBone::Chest, { "chest", "spine2" });
		bind(HumanoidBone::Neck, { "neck" });
		bind(HumanoidBone::Head, { "head" });
		bind(HumanoidBone::LeftUpperArm, { "leftupperarm", "leftarm", "l_upperarm", "arm_l" });
		bind(HumanoidBone::LeftLowerArm, { "leftlowerarm", "leftforearm", "l_forearm", "forearm_l" });
		bind(HumanoidBone::LeftHand, { "lefthand", "l_hand", "hand_l" });
		bind(HumanoidBone::RightUpperArm, { "rightupperarm", "rightarm", "r_upperarm", "arm_r" });
		bind(HumanoidBone::RightLowerArm, { "rightlowerarm", "rightforearm", "r_forearm", "forearm_r" });
		bind(HumanoidBone::RightHand, { "righthand", "r_hand", "hand_r" });
		bind(HumanoidBone::LeftUpperLeg, { "leftupperleg", "leftupleg", "l_thigh", "thigh_l" });
		bind(HumanoidBone::LeftLowerLeg, { "leftlowerleg", "leftleg", "l_calf", "shin_l" });
		bind(HumanoidBone::LeftFoot, { "leftfoot", "l_foot", "foot_l" });
		bind(HumanoidBone::RightUpperLeg, { "rightupperleg", "rightupleg", "r_thigh", "thigh_r" });
		bind(HumanoidBone::RightLowerLeg, { "rightlowerleg", "rightleg", "r_calf", "shin_r" });
		bind(HumanoidBone::RightFoot, { "rightfoot", "r_foot", "foot_r" });
		bind(HumanoidBone::LeftForearmTwist, { "leftforearmtwist", "l_twist" });
		bind(HumanoidBone::RightForearmTwist, { "rightforearmtwist", "r_twist" });
		return asset;
	}

	float ExpressionCurve::Sample(float time) const
	{
		if (Keys.empty() || !std::isfinite(time)) return 0;
		const auto b = std::lower_bound(Keys.begin(), Keys.end(), time,
			[](glm::vec2 key,float t) { return key.x < t; });
		if (b == Keys.begin()) return b->y;
		if (b == Keys.end()) return Keys.back().y;
		const auto& a = *std::prev(b);
		return glm::mix(a.y,b->y,(time-a.x)/(b->x-a.x));
	}

	HumanoidValidationReport HumanoidAvatarAsset::Validate(const std::vector<int32_t>& boneParents) const
	{
		HumanoidValidationReport rep;
		rep.Valid = true;
		if (!(HipHeight > 0 && LegLength > 0 && std::isfinite(HipHeight+LegLength))) {
			rep.Valid = false;
			rep.Errors.push_back("Invalid hip or leg dimensions");
		}
		std::unordered_set<int32_t> usedIndices;

		for (size_t i = 0; i < static_cast<size_t>(HumanoidBone::Count); ++i)
		{
			const auto hb = static_cast<HumanoidBone>(i);
			const auto& m = Mappings[i];
			if (m.SourceBoneIndex < 0)
			{
				if (IsRequiredBone(hb))
				{
					rep.Valid = false;
					rep.Errors.push_back(std::string("Missing required humanoid bone: ") + BoneToString(hb));
				}
				else
				{
					rep.Warnings.push_back(std::string("Optional bone unmapped (degraded): ") + BoneToString(hb));
				}
				continue;
			}
			if (!boneParents.empty() && size_t(m.SourceBoneIndex) >= boneParents.size()) {
				rep.Valid=false;
				rep.Errors.push_back(std::string("Bone index outside skeleton: ")+BoneToString(hb));
			}
			if (!usedIndices.insert(m.SourceBoneIndex).second)
			{
				rep.Valid = false;
				rep.Errors.push_back(std::string("Duplicate bone mapping on: ") + BoneToString(hb));
			}
		}

		// Verify parent chain ordering if boneParents provided (e.g. Spine is descendant of Hips).
		auto isAncestor = [&](int32_t anc, int32_t child) -> bool {
			if (anc < 0 || child < 0 || boneParents.empty()) return true;
			int32_t cur = child;
			int guard = 0;
			while (cur >= 0 && cur < static_cast<int32_t>(boneParents.size()) && guard++ < 256)
			{
				if (cur == anc) return true;
				cur = boneParents[static_cast<size_t>(cur)];
			}
			return false;
		};
		if (!boneParents.empty())
		{
			const int32_t hipsIdx = Mappings[static_cast<size_t>(HumanoidBone::Hips)].SourceBoneIndex;
			const int32_t spineIdx = Mappings[static_cast<size_t>(HumanoidBone::Spine)].SourceBoneIndex;
			if (hipsIdx >= 0 && spineIdx >= 0 && !isAncestor(hipsIdx, spineIdx))
			{
				rep.Valid = false;
				rep.Errors.push_back("Spine is not a descendant of Hips in skeleton hierarchy.");
			}
		}
		return rep;
	}

	std::string HumanoidAvatarAsset::SerializeToYaml() const
	{
		YAML::Emitter out;
		out << YAML::BeginMap;
		out << YAML::Key << "schema" << YAML::Value << SchemaVersion;
		out << YAML::Key << "name" << YAML::Value << Name;
		out << YAML::Key << "hipHeight" << YAML::Value << HipHeight;
		out << YAML::Key << "legLength" << YAML::Value << LegLength;
		out << YAML::Key << "mappings" << YAML::Value << YAML::BeginSeq;
		for (size_t i = 0; i < static_cast<size_t>(HumanoidBone::Count); ++i)
		{
			const auto& m = Mappings[i];
			if (m.SourceBoneIndex < 0) continue;
			out << YAML::BeginMap;
			out << YAML::Key << "humanoidBone" << YAML::Value << BoneToString(static_cast<HumanoidBone>(i));
			out << YAML::Key << "sourceName" << YAML::Value << m.SourceBoneName;
			if (!m.SourceBonePath.empty())
				out << YAML::Key << "sourcePath" << YAML::Value << m.SourceBonePath;
			out << YAML::Key << "sourceIndex" << YAML::Value << m.SourceBoneIndex;
			out << YAML::Key << "boneLength" << YAML::Value << m.BoneLength;
			const auto& q = m.ReferenceLocalRotation;
			out << YAML::Key << "rest" << YAML::Value << YAML::Flow << YAML::BeginSeq
				<< q.w << q.x << q.y << q.z << YAML::EndSeq;
			out << YAML::EndMap;
		}
		out << YAML::EndSeq;
		out << YAML::Key << "goals" << YAML::Value << YAML::BeginSeq;
		for (const auto& g:Goals)
			out << YAML::Flow << YAML::BeginSeq << g.Weight << g.Target.x << g.Target.y << g.Target.z
				<< g.Pole.x << g.Pole.y << g.Pole.z << YAML::EndSeq;
		out << YAML::EndSeq << YAML::Key << "duration" << YAML::Value << ExpressionDuration;
		const bool hasGoalExtras = std::any_of(Goals.begin(), Goals.end(), [](const LimbGoal& g) {
			return g.TargetEntityId != 0 || g.LocalOffset != glm::vec3(0.0f) || g.RotationWeight > 0.0f || g.MaxReach > 0.0f;
		});
		if (hasGoalExtras) {
			out << YAML::Key << "goalExtras" << YAML::Value << YAML::BeginSeq;
			for (const auto& g : Goals) {
				out << YAML::BeginMap
					<< YAML::Key << "targetEntity" << YAML::Value << g.TargetEntityId
					<< YAML::Key << "offset" << YAML::Value << YAML::Flow << YAML::BeginSeq << g.LocalOffset.x << g.LocalOffset.y << g.LocalOffset.z << YAML::EndSeq
					<< YAML::Key << "rotationWeight" << YAML::Value << g.RotationWeight
					<< YAML::Key << "maxReach" << YAML::Value << g.MaxReach
					<< YAML::EndMap;
			}
			out << YAML::EndSeq;
		}
		if (!Presets.empty()) {
			out << YAML::Key << "presets" << YAML::Value << YAML::BeginSeq;
			for (const auto& p : Presets) {
				out << YAML::BeginMap << YAML::Key << "name" << YAML::Value << p.Name
					<< YAML::Key << "weights" << YAML::Value << YAML::BeginMap;
				for (const auto& [k, v] : p.Weights)
					out << YAML::Key << k << YAML::Value << v;
				out << YAML::EndMap << YAML::EndMap;
			}
			out << YAML::EndSeq;
		}
		out << YAML::Key << "expressions" << YAML::Value << YAML::BeginSeq;
		for (const auto& curve:Expressions) {
			out << YAML::BeginMap << YAML::Key << "target" << YAML::Value << curve.Target
				<< YAML::Key << "keys" << YAML::Value << YAML::BeginSeq;
			for (auto key:curve.Keys)
				out << YAML::Flow << YAML::BeginSeq << key.x << key.y << YAML::EndSeq;
			out << YAML::EndSeq << YAML::EndMap;
		}
		out << YAML::EndSeq << YAML::EndMap;
		return out.c_str();
	}

	bool HumanoidAvatarAsset::DeserializeFromYaml(const std::string& yaml, std::string* outError)
	{
		try
		{
			YAML::Node root = YAML::Load(yaml);
			if (!root.IsMap())
			{
				if (outError) *outError = "Invalid HumanoidAvatar YAML.";
				return false;
			}
			HumanoidAvatarAsset loaded;
			if (root["schema"]) loaded.SchemaVersion = root["schema"].as<uint32_t>();
			if (loaded.SchemaVersion != 1) throw std::runtime_error("Unsupported avatar schema");
			if (auto goals=root["goals"]) {
				if (!goals.IsSequence() || goals.size()!=4) throw std::runtime_error("Invalid limb goals");
				for (size_t i=0;i<4;++i) {
					auto a=goals[i].as<std::vector<float>>();
					if (a.size()!=7 || a[0]<0 || a[0]>1 || std::any_of(a.begin(),a.end(),
						[](float f){return !std::isfinite(f) || std::abs(f)>10000;}))
						throw std::runtime_error("Invalid limb goal");
					loaded.Goals[i]={a[0],{a[1],a[2],a[3]},{a[4],a[5],a[6]}};
				}
			}
			if (auto extras = root["goalExtras"]) {
				if (extras.IsSequence() && extras.size() == 4) {
					for (size_t i = 0; i < 4; ++i) {
						const auto& en = extras[i];
						if (en["targetEntity"]) loaded.Goals[i].TargetEntityId = en["targetEntity"].as<uint64_t>();
						if (en["offset"] && en["offset"].size() == 3)
							loaded.Goals[i].LocalOffset = { en["offset"][0].as<float>(), en["offset"][1].as<float>(), en["offset"][2].as<float>() };
						if (en["rotationWeight"]) loaded.Goals[i].RotationWeight = std::clamp(en["rotationWeight"].as<float>(), 0.0f, 1.0f);
						if (en["maxReach"]) loaded.Goals[i].MaxReach = std::max(0.0f, en["maxReach"].as<float>());
					}
				}
			}
			if (auto presets = root["presets"]) {
				if (presets.IsSequence()) {
					for (const auto& pn : presets) {
						ExpressionPreset p;
						if (pn["name"]) p.Name = pn["name"].as<std::string>();
						if (pn["weights"] && pn["weights"].IsMap()) {
							for (auto it = pn["weights"].begin(); it != pn["weights"].end(); ++it)
								p.Weights[it->first.as<std::string>()] = std::clamp(it->second.as<float>(), 0.0f, 1.0f);
						}
						if (!p.Name.empty()) loaded.Presets.push_back(std::move(p));
					}
				}
			}
			if (root["duration"]) loaded.ExpressionDuration=root["duration"].as<float>();
			if (!(loaded.ExpressionDuration>0 && loaded.ExpressionDuration<=3600))
				throw std::runtime_error("Invalid expression duration");
			if (auto expressions=root["expressions"]) {
				std::unordered_set<std::string> names;
				if (!expressions.IsSequence() || expressions.size()>256) throw std::runtime_error("Invalid expressions");
				for (auto item:expressions) {
					auto& curve=loaded.Expressions.emplace_back();
					curve.Target=item["target"].as<std::string>();
					if (curve.Target.empty() || !names.insert(curve.Target).second || !item["keys"].IsSequence())
						throw std::runtime_error("Invalid expression target");
					for (auto key:item["keys"]) {
						float time=key[0].as<float>(), value=key[1].as<float>();
						if (!(time>=0 && time<=loaded.ExpressionDuration && value>=0 && value<=1)
							|| (!curve.Keys.empty() && time<=curve.Keys.back().x))
							throw std::runtime_error("Invalid expression key value or order");
						curve.Keys.emplace_back(time,value);
					}
				}
			}
			if (root["name"]) loaded.Name = root["name"].as<std::string>();
			if (root["hipHeight"]) loaded.HipHeight = root["hipHeight"].as<float>();
			if (root["legLength"]) loaded.LegLength = root["legLength"].as<float>();
			if (root["mappings"] && root["mappings"].IsSequence())
			{
				for (const auto& mn : root["mappings"])
				{
					const std::string hbName = mn["humanoidBone"].as<std::string>();
					for (size_t i = 0; i < static_cast<size_t>(HumanoidBone::Count); ++i)
					{
						if (hbName == BoneToString(static_cast<HumanoidBone>(i)))
						{
							if (loaded.Mappings[i].SourceBoneIndex >= 0) throw std::runtime_error("Duplicate avatar slot");
							if (auto q=mn["rest"]) {
								glm::quat rot(q[0].as<float>(),q[1].as<float>(),q[2].as<float>(),q[3].as<float>());
								if (!(glm::dot(rot,rot)>1e-8f && std::isfinite(glm::dot(rot,rot))))
									throw std::runtime_error("Invalid avatar rotation");
								loaded.Mappings[i].ReferenceLocalRotation=glm::normalize(rot);
							}
							loaded.Mappings[i].SourceBoneName = mn["sourceName"].as<std::string>();
							if (mn["sourcePath"]) loaded.Mappings[i].SourceBonePath = mn["sourcePath"].as<std::string>();
							loaded.Mappings[i].SourceBoneIndex = mn["sourceIndex"].as<int32_t>();
							if (mn["boneLength"]) loaded.Mappings[i].BoneLength = mn["boneLength"].as<float>();
							break;
						}
					}
				}
			}
			*this = std::move(loaded);
			return true;
		}
		catch (const std::exception& ex)
		{
			if (outError) *outError = ex.what();
			return false;
		}
	}

	RetargetResult HumanoidRetargeter::RetargetFrame(
		const HumanoidAvatarAsset& sourceAvatar,
		const HumanoidAvatarAsset& targetAvatar,
		const HumanoidPoseFrame& sourceFrame,
		const glm::vec3* prevPlantedLeftFoot,
		const glm::vec3* prevPlantedRightFoot)
	{
		RetargetResult res;
		if (!sourceAvatar.Validate().Valid || !targetAvatar.Validate().Valid)
		{
			res.Succeeded = false;
			return res;
		}

		// Scale root motion displacement proportionally by target/source leg length ratio.
		const float legScale = std::max(0.1f, targetAvatar.LegLength) / std::max(0.1f, sourceAvatar.LegLength);
		res.Pose.RootTranslation = sourceFrame.RootTranslation * legScale;

		// Transfer reference-pose deltas into target local basis.
		for (size_t i = 0; i < static_cast<size_t>(HumanoidBone::Count); ++i)
		{
			const auto& srcMap = sourceAvatar.Mappings[i];
			const auto& dstMap = targetAvatar.Mappings[i];
			if (srcMap.SourceBoneIndex < 0 || dstMap.SourceBoneIndex < 0)
			{
				res.Pose.LocalRotations[i] = dstMap.ReferenceLocalRotation;
				continue;
			}
			const glm::quat delta = sourceFrame.LocalRotations[i] * glm::inverse(srcMap.ReferenceLocalRotation);
			res.Pose.LocalRotations[i] = glm::normalize(delta * dstMap.ReferenceLocalRotation);
		}

		// Foot-lock IK stabilization: clamp planted support foot to previous world anchor to minimize slip (<= 3cm).
		res.Pose.LeftFootPlanted = sourceFrame.LeftFootPlanted;
		res.Pose.RightFootPlanted = sourceFrame.RightFootPlanted;
		res.Pose.LeftFootWorld = sourceFrame.LeftFootWorld * legScale;
		res.Pose.RightFootWorld = sourceFrame.RightFootWorld * legScale;

		float maxSlip = 0.0f;
		if (res.Pose.LeftFootPlanted && prevPlantedLeftFoot)
		{
			const glm::vec3 locked = glm::mix(res.Pose.LeftFootWorld, *prevPlantedLeftFoot, 0.95f);
			maxSlip = std::max(maxSlip, glm::length(locked - *prevPlantedLeftFoot));
			res.Pose.LeftFootWorld = locked;
		}
		if (res.Pose.RightFootPlanted && prevPlantedRightFoot)
		{
			const glm::vec3 locked = glm::mix(res.Pose.RightFootWorld, *prevPlantedRightFoot, 0.95f);
			maxSlip = std::max(maxSlip, glm::length(locked - *prevPlantedRightFoot));
			res.Pose.RightFootWorld = locked;
		}
		res.FootSlipErrorMeters = maxSlip;
		res.Succeeded = true;
		return res;
	}

	bool HumanoidAvatarAsset::SaveToFile(const std::filesystem::path& path, std::string* outError) const
	{
		try
		{
			std::error_code ec;
			if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
			const std::string yaml = SerializeToYaml();
			std::ofstream out(path, std::ios::binary | std::ios::trunc);
			if (!out.is_open()) { if (outError) *outError = "Cannot open avatar file for write."; return false; }
			out.write(yaml.data(), static_cast<std::streamsize>(yaml.size()));
			return out.good();
		}
		catch (const std::exception& ex) { if (outError) *outError = ex.what(); return false; }
	}

	bool HumanoidAvatarAsset::LoadFromFile(const std::filesystem::path& path, std::string* outError)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in.is_open()) { if (outError) *outError = "Cannot open avatar file."; return false; }
		const std::string yaml((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		return DeserializeFromYaml(yaml, outError);
	}

	std::string HumanoidAvatarAsset::SerializeExpressionClipToYaml(
		const std::vector<ExpressionCurve>& curves, float duration, const std::vector<ExpressionPreset>& presets)
	{
		YAML::Emitter out;
		out << YAML::BeginMap
			<< YAML::Key << "format" << YAML::Value << "TCEXPR"
			<< YAML::Key << "schema" << YAML::Value << 1
			<< YAML::Key << "duration" << YAML::Value << std::clamp(duration, 0.01f, 3600.0f)
			<< YAML::Key << "expressions" << YAML::Value << YAML::BeginSeq;
		for (const auto& c : curves) {
			out << YAML::BeginMap << YAML::Key << "target" << YAML::Value << c.Target
				<< YAML::Key << "keys" << YAML::Value << YAML::BeginSeq;
			for (const auto& k : c.Keys)
				out << YAML::Flow << YAML::BeginSeq << k.x << k.y << YAML::EndSeq;
			out << YAML::EndSeq << YAML::EndMap;
		}
		out << YAML::EndSeq;
		if (!presets.empty()) {
			out << YAML::Key << "presets" << YAML::Value << YAML::BeginSeq;
			for (const auto& p : presets) {
				out << YAML::BeginMap << YAML::Key << "name" << YAML::Value << p.Name
					<< YAML::Key << "weights" << YAML::Value << YAML::BeginMap;
				for (const auto& [k, v] : p.Weights)
					out << YAML::Key << k << YAML::Value << v;
				out << YAML::EndMap << YAML::EndMap;
			}
			out << YAML::EndSeq;
		}
		out << YAML::EndMap;
		return out.c_str();
	}

	bool HumanoidAvatarAsset::DeserializeExpressionClipFromYaml(
		const std::string& yaml, std::vector<ExpressionCurve>& outCurves, float& outDuration,
		std::vector<ExpressionPreset>& outPresets, std::string* outError)
	{
		try
		{
			YAML::Node root = YAML::Load(yaml);
			if (!root.IsMap() || !root["format"] || root["format"].as<std::string>() != "TCEXPR")
				throw std::runtime_error("Invalid TCEXPR header.");
			const float dur = root["duration"] ? root["duration"].as<float>() : 1.0f;
			if (!(dur > 0.0f && dur <= 3600.0f)) throw std::runtime_error("Invalid expression duration.");
			std::vector<ExpressionCurve> curves;
			if (auto ex = root["expressions"]; ex && ex.IsSequence()) {
				for (const auto& item : ex) {
					ExpressionCurve c;
					c.Target = item["target"].as<std::string>();
					for (const auto& k : item["keys"])
						c.Keys.emplace_back(k[0].as<float>(), std::clamp(k[1].as<float>(), 0.0f, 1.0f));
					curves.push_back(std::move(c));
				}
			}
			std::vector<ExpressionPreset> presets;
			if (auto ps = root["presets"]; ps && ps.IsSequence()) {
				for (const auto& pn : ps) {
					ExpressionPreset p;
					p.Name = pn["name"].as<std::string>();
					if (pn["weights"] && pn["weights"].IsMap()) {
						for (auto it = pn["weights"].begin(); it != pn["weights"].end(); ++it)
							p.Weights[it->first.as<std::string>()] = std::clamp(it->second.as<float>(), 0.0f, 1.0f);
					}
					presets.push_back(std::move(p));
				}
			}
			outCurves = std::move(curves);
			outDuration = dur;
			outPresets = std::move(presets);
			return true;
		}
		catch (const std::exception& ex) { if (outError) *outError = ex.what(); return false; }
	}

	bool HumanoidAvatarAsset::SaveExpressionClip(
		const std::filesystem::path& path, const std::vector<ExpressionCurve>& curves,
		float duration, const std::vector<ExpressionPreset>& presets, std::string* outError)
	{
		std::error_code ec;
		if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
		const std::string yaml = SerializeExpressionClipToYaml(curves, duration, presets);
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) { if (outError) *outError = "Cannot open expression file."; return false; }
		out.write(yaml.data(), static_cast<std::streamsize>(yaml.size()));
		return out.good();
	}

	bool HumanoidAvatarAsset::LoadExpressionClip(
		const std::filesystem::path& path, std::vector<ExpressionCurve>& outCurves,
		float& outDuration, std::vector<ExpressionPreset>& outPresets, std::string* outError)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in.is_open()) { if (outError) *outError = "Cannot open expression file."; return false; }
		const std::string yaml((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		return DeserializeExpressionClipFromYaml(yaml, outCurves, outDuration, outPresets, outError);
	}

	FootLockResult SolveFootTerrainLock(
		const glm::vec3& animatedFootWorld, bool wantPlanted, float footSoleOffset,
		float maxStepHeight, const FootGroundQueryFn& query, FootLockState& inOutState, float blendRate)
	{
		FootLockResult out;
		out.SolvedWorldTarget = animatedFootWorld;
		const float rate = std::clamp(blendRate, 0.01f, 1.0f);
		const FootGroundQueryResult ground = query ? query(animatedFootWorld.x, animatedFootWorld.z, animatedFootWorld.y) : FootGroundQueryResult{};
		if (!ground.Hit)
		{
			// Graceful fade-out when terrain collision is missing or unloaded.
			inOutState.Planted = false;
			inOutState.ActiveWeight = std::max(0.0f, inOutState.ActiveWeight - rate);
			out.EffectiveWeight = inOutState.ActiveWeight;
			out.Grounded = false;
			return out;
		}
		out.Grounded = true;
		out.GroundNormal = glm::dot(ground.Normal, ground.Normal) > 1e-6f ? glm::normalize(ground.Normal) : glm::vec3(0, 1, 0);
		const float targetY = std::clamp(ground.Height + footSoleOffset, animatedFootWorld.y - maxStepHeight, animatedFootWorld.y + maxStepHeight);
		glm::vec3 solved(animatedFootWorld.x, targetY, animatedFootWorld.z);

		if (wantPlanted)
		{
			if (!inOutState.Planted)
			{
				inOutState.Planted = true;
				inOutState.AnchorWorld = solved;
			}
			else
			{
				// Lock support foot XZ strictly toward planted anchor so horizontal slip stays <= 3 cm.
				const glm::vec2 prevXZ(inOutState.AnchorWorld.x, inOutState.AnchorWorld.z);
				const glm::vec2 animXZ(solved.x, solved.z);
				const glm::vec2 lockedXZ = glm::mix(prevXZ, animXZ, 0.05f);
				const float slip = glm::length(lockedXZ - prevXZ);
				const float clampedSlip = std::min(slip, 0.025f);
				const glm::vec2 dir = slip > 1e-6f ? (lockedXZ - prevXZ) / slip : glm::vec2(0.0f);
				const glm::vec2 finalXZ = prevXZ + dir * clampedSlip;
				solved.x = finalXZ.x;
				solved.z = finalXZ.y;
				out.HorizontalSlipMeters = clampedSlip;
				inOutState.AnchorWorld.y = targetY;
			}
			inOutState.ActiveWeight = std::min(1.0f, inOutState.ActiveWeight + rate);
		}
		else
		{
			inOutState.Planted = false;
			inOutState.ActiveWeight = std::max(0.0f, inOutState.ActiveWeight - rate);
		}
		out.SolvedWorldTarget = glm::mix(animatedFootWorld, solved, inOutState.ActiveWeight);
		out.EffectiveWeight = inOutState.ActiveWeight;
		return out;
	}

} // namespace TomCat
