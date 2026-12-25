#include "tcpch.h"
#include "Advanced2DAuthoringAssets.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <exception>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace TomCat {

	namespace {

		constexpr size_t kMaximumDocumentBytes = 16 * 1024 * 1024;
		constexpr size_t kMaximumFramesOrTiles = 1'000'000;
		constexpr size_t kMaximumControllerItems = 65'536;
		constexpr float kMaximumSampleRate = 10'000.0f;
		constexpr float kMaximumFrameDuration = 3600.0f;
		constexpr float kMaximumGridValue = 1'000'000.0f;
		constexpr int32_t kMaximumCoordinate = 100'000'000;

		bool IsValidName(std::string_view name)
		{
			if (name.empty() || name.size() > 127)
				return false;
			const auto first = static_cast<unsigned char>(name.front());
			const auto last = static_cast<unsigned char>(name.back());
			if (std::isspace(first) || std::isspace(last))
				return false;
			return std::none_of(name.begin(), name.end(), [](unsigned char value)
			{
				return value < 0x20 || value == 0x7f;
			});
		}

		bool HasExactKeys(const YAML::Node& node,
			std::initializer_list<std::string_view> required,
			std::string_view context, std::string& error)
		{
			if (!node || !node.IsMap())
			{
				error = std::string(context) + " must be a map";
				return false;
			}
			std::unordered_set<std::string> seen;
			for (const auto& pair : node)
			{
				if (!pair.first.IsScalar())
				{
					error = std::string(context) + " contains a non-scalar key";
					return false;
				}
				const std::string key = pair.first.Scalar();
				if (!seen.emplace(key).second)
				{
					error = std::string(context) + " contains duplicate key '" + key + "'";
					return false;
				}
				if (std::find(required.begin(), required.end(), key) == required.end())
				{
					error = std::string(context) + " contains unknown key '" + key + "'";
					return false;
				}
			}
			for (const std::string_view key : required)
			{
				if (seen.find(std::string(key)) == seen.end())
				{
					error = std::string(context) + " is missing key '" + std::string(key) + "'";
					return false;
				}
			}
			return true;
		}

		bool ParseDocument(std::string_view document, std::string_view rootName,
			YAML::Node& payload, std::string& error)
		{
			if (document.empty() || document.size() > kMaximumDocumentBytes
				|| document.find('\0') != std::string_view::npos)
			{
				error = "authoring asset is empty, oversized, or contains NUL bytes";
				return false;
			}
			const YAML::Node root = YAML::Load(std::string(document));
			if (!HasExactKeys(root, { rootName }, "$", error))
				return false;
			payload = root[std::string(rootName)];
			if (!payload || !payload.IsMap())
			{
				error = std::string("$.") + std::string(rootName) + " must be a map";
				return false;
			}
			return true;
		}

		bool RequireSequence(const YAML::Node& node, size_t maximum,
			std::string_view context, std::string& error)
		{
			if (!node || !node.IsSequence() || node.size() > maximum)
			{
				error = std::string(context) + " must be an array with at most "
					+ std::to_string(maximum) + " entries";
				return false;
			}
			return true;
		}

		bool ParseVec2(const YAML::Node& node, glm::vec2& value,
			std::string_view context, std::string& error)
		{
			if (!node || !node.IsSequence() || node.size() != 2)
			{
				error = std::string(context) + " must be a two-number array";
				return false;
			}
			value = { node[0].as<float>(), node[1].as<float>() };
			if (!std::isfinite(value.x) || !std::isfinite(value.y))
			{
				error = std::string(context) + " must contain finite numbers";
				return false;
			}
			return true;
		}

		bool ParseIVec2(const YAML::Node& node, glm::ivec2& value,
			std::string_view context, std::string& error)
		{
			if (!node || !node.IsSequence() || node.size() != 2)
			{
				error = std::string(context) + " must be a two-integer array";
				return false;
			}
			value = { node[0].as<int32_t>(), node[1].as<int32_t>() };
			return true;
		}

		void EmitVec2(YAML::Emitter& output, const glm::vec2& value)
		{
			output << YAML::Flow << YAML::BeginSeq << value.x << value.y << YAML::EndSeq;
		}

		void EmitIVec2(YAML::Emitter& output, const glm::ivec2& value)
		{
			output << YAML::Flow << YAML::BeginSeq << value.x << value.y << YAML::EndSeq;
		}

		bool VisitReference(AssetHandle handle, AssetType type,
			AuthoringAssetReferenceKind kind, std::string path,
			const AuthoringAssetReferenceVisitor& visitor, std::string& error)
		{
			AuthoringAssetReference reference;
			reference.Handle = handle;
			reference.ExpectedType = type;
			reference.Kind = kind;
			reference.PropertyPath = std::move(path);
			if (!visitor(reference))
			{
				if (error.empty())
					error = "Asset reference was rejected at " + reference.PropertyPath;
				return false;
			}
			return true;
		}

		bool ValidateVisitor(const AuthoringAssetReferenceVisitor& visitor,
			std::string& error)
		{
			error.clear();
			if (visitor)
				return true;
			error = "Asset reference visitor callback is empty";
			return false;
		}

		const AnimatorParameter* FindParameter(
			const AnimatorControllerAsset& asset, std::string_view name)
		{
			const auto found = std::find_if(asset.Parameters.begin(),
				asset.Parameters.end(), [&](const AnimatorParameter& parameter)
				{
					return parameter.Name == name;
				});
			return found == asset.Parameters.end() ? nullptr : &*found;
		}

		bool IsConditionModeValid(AnimatorParameterType type,
			AnimatorConditionMode mode)
		{
			if (type == AnimatorParameterType::Bool
				|| type == AnimatorParameterType::Trigger)
				return mode == AnimatorConditionMode::If
					|| mode == AnimatorConditionMode::IfNot;
			if (type == AnimatorParameterType::Float)
				return mode == AnimatorConditionMode::Greater
					|| mode == AnimatorConditionMode::Less;
			return mode == AnimatorConditionMode::Greater
				|| mode == AnimatorConditionMode::Less
				|| mode == AnimatorConditionMode::Equals
				|| mode == AnimatorConditionMode::NotEqual;
		}

		bool HasAllowedKeys(const YAML::Node& node,
			std::initializer_list<std::string_view> required,
			std::initializer_list<std::string_view> optional,
			std::string_view context, std::string& error)
		{
			if (!node || !node.IsMap())
			{
				error = std::string(context) + " must be a map";
				return false;
			}
			std::unordered_set<std::string> seen;
			for (const auto& pair : node)
			{
				if (!pair.first.IsScalar())
				{
					error = std::string(context) + " contains a non-scalar key";
					return false;
				}
				const std::string key = pair.first.Scalar();
				if (!seen.emplace(key).second)
				{
					error = std::string(context) + " contains duplicate key '" + key + "'";
					return false;
				}
				const bool inReq = std::find(required.begin(), required.end(), key) != required.end();
				const bool inOpt = std::find(optional.begin(), optional.end(), key) != optional.end();
				if (!inReq && !inOpt)
				{
					error = std::string(context) + " contains unknown key '" + key + "'";
					return false;
				}
			}
			for (const std::string_view key : required)
			{
				if (seen.find(std::string(key)) == seen.end())
				{
					error = std::string(context) + " is missing key '" + std::string(key) + "'";
					return false;
				}
			}
			return true;
		}

	}

	bool AnimationClipAssetCodec::Validate(const AnimationClipAsset& asset,
		std::string& error)
	{
		error.clear();
		if (asset.Version != Advanced2DAuthoringAssetSchemaVersion)
		{
			error = "Animation Clip Version must be 1";
			return false;
		}
		if (!IsValidName(asset.Clip.Name))
		{
			error = "Animation Clip Name is empty, too long, or contains invalid whitespace";
			return false;
		}
		if (!std::isfinite(asset.SampleRate) || asset.SampleRate <= 0.0f
			|| asset.SampleRate > kMaximumSampleRate)
		{
			error = "Animation Clip SampleRate must be in the range (0, 10000]";
			return false;
		}
		if (asset.Clip.Frames.size() > kMaximumFramesOrTiles)
		{
			error = "Animation Clip has too many frames";
			return false;
		}
		for (size_t index = 0; index < asset.Clip.Frames.size(); ++index)
		{
			const SpriteAnimationFrame& frame = asset.Clip.Frames[index];
			if (static_cast<uint64_t>(frame.SpriteHandle) == 0)
			{
				error = "Animation Clip Frames[" + std::to_string(index)
					+ "].SpriteHandle must be non-zero";
				return false;
			}
			if (!std::isfinite(frame.DurationSeconds)
				|| frame.DurationSeconds <= 0.0f
				|| frame.DurationSeconds > kMaximumFrameDuration)
			{
				error = "Animation Clip Frames[" + std::to_string(index)
					+ "].DurationSeconds must be in the range (0, 3600]";
				return false;
			}
		}
		return true;
	}

	bool AnimationClipAssetCodec::Encode(const AnimationClipAsset& asset,
		std::string& document, std::string& error)
	{
		document.clear();
		if (!Validate(asset, error))
			return false;
		YAML::Emitter output;
		output << YAML::BeginMap << YAML::Key << "TomCatAnimationClip"
			<< YAML::Value << YAML::BeginMap
			<< YAML::Key << "Version" << YAML::Value << asset.Version
			<< YAML::Key << "Name" << YAML::Value << asset.Clip.Name
			<< YAML::Key << "Loop" << YAML::Value << asset.Clip.Loop
			<< YAML::Key << "SampleRate" << YAML::Value << asset.SampleRate
			<< YAML::Key << "Frames" << YAML::Value << YAML::BeginSeq;
		for (const SpriteAnimationFrame& frame : asset.Clip.Frames)
		{
			output << YAML::BeginMap
				<< YAML::Key << "SpriteHandle" << YAML::Value
				<< static_cast<uint64_t>(frame.SpriteHandle)
				<< YAML::Key << "DurationSeconds" << YAML::Value
				<< frame.DurationSeconds << YAML::EndMap;
		}
		output << YAML::EndSeq << YAML::EndMap << YAML::EndMap;
		if (!output.good())
		{
			error = std::string("Could not encode Animation Clip: ")
				+ output.GetLastError();
			return false;
		}
		document = output.c_str();
		return true;
	}

	bool AnimationClipAssetCodec::Decode(std::string_view document,
		AnimationClipAsset& asset, std::string& error)
	{
		error.clear();
		try
		{
			YAML::Node node;
			if (!ParseDocument(document, "TomCatAnimationClip", node, error)
				|| !HasExactKeys(node,
					{ "Version", "Name", "Loop", "SampleRate", "Frames" },
					"$.TomCatAnimationClip", error))
				return false;
			AnimationClipAsset decoded;
			decoded.Version = node["Version"].as<uint32_t>();
			decoded.Clip.Name = node["Name"].as<std::string>();
			decoded.Clip.Loop = node["Loop"].as<bool>();
			decoded.SampleRate = node["SampleRate"].as<float>();
			const YAML::Node frames = node["Frames"];
			if (!RequireSequence(frames, kMaximumFramesOrTiles,
				"$.TomCatAnimationClip.Frames", error))
				return false;
			decoded.Clip.Frames.reserve(frames.size());
			for (size_t index = 0; index < frames.size(); ++index)
			{
				const std::string path = "$.TomCatAnimationClip.Frames["
					+ std::to_string(index) + "]";
				if (!HasExactKeys(frames[index],
					{ "SpriteHandle", "DurationSeconds" }, path, error))
					return false;
				SpriteAnimationFrame frame;
				frame.SpriteHandle = AssetHandle(
					frames[index]["SpriteHandle"].as<uint64_t>());
				frame.DurationSeconds = frames[index]["DurationSeconds"].as<float>();
				decoded.Clip.Frames.push_back(frame);
			}
			if (!Validate(decoded, error))
				return false;
			asset = std::move(decoded);
			return true;
		}
		catch (const std::exception& exception)
		{
			error = std::string("Could not decode Animation Clip: ") + exception.what();
			return false;
		}
	}

	bool AnimationClipAssetCodec::Decode(std::span<const uint8_t> bytes,
		AnimationClipAsset& asset, std::string& error)
	{
		const std::string_view document = bytes.empty() ? std::string_view{}
			: std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		return Decode(document, asset, error);
	}

	bool AnimationClipAssetCodec::VisitAssetReferences(
		const AnimationClipAsset& asset,
		const AuthoringAssetReferenceVisitor& visitor, std::string& error)
	{
		if (!ValidateVisitor(visitor, error) || !Validate(asset, error))
			return false;
		for (size_t index = 0; index < asset.Clip.Frames.size(); ++index)
		{
			if (!VisitReference(asset.Clip.Frames[index].SpriteHandle,
				AssetType::Texture2D, AuthoringAssetReferenceKind::AnimationFrame,
				"$.TomCatAnimationClip.Frames[" + std::to_string(index)
					+ "].SpriteHandle", visitor, error))
				return false;
		}
		return true;
	}

	AnimatorGraphBuildInput AnimatorControllerAsset::BuildGraph(uint64_t revision) const
	{
		AnimatorGraphBuildInput build;
		build.TargetKind = TargetKind;
		build.SchemaVersion = Version;
		build.ContentRevision = revision;
		build.InitialStateName = InitialState;
		build.InitialStateId = InitialStateId;
		build.Parameters = Parameters;
		build.Transitions = Transitions;
		build.BlendTrees = BlendTrees;
		build.PoseNodes = PoseNodes;
		for (const auto& src : States)
		{
			AnimatorState state;
			state.Id = src.Id;
			state.Name = src.Name;
			state.Speed = src.Speed;
			state.Motion = {src.MotionKind,src.ClipHandle,src.ClipName,src.TreeId};
			if (TargetKind == AnimatorTargetKind::Skeletal && !src.TreeId)
			{
				state.Motion.Kind = uint64_t(src.ClipHandle) ? AnimatorMotionKind::SkeletalClipAsset : AnimatorMotionKind::SkeletalClipName;
				if (!uint64_t(src.ClipHandle) && src.ClipName.empty()) state.Motion.Name = src.Name;
			}
			state.Clip = state.Motion.Name;
			build.States.push_back(std::move(state));
		}
		return build;
	}

	bool AnimatorControllerAssetCodec::Validate(
		const AnimatorControllerAsset& asset, std::string& error)
	{
		error.clear();
		if (asset.Version != Advanced2DAuthoringAssetSchemaVersion
			&& asset.Version != AnimatorControllerAssetSchemaVersionV2 && asset.Version != 3 && asset.Version != 4 && asset.Version != 5)
		{
			error = "Animator Controller Version must be 1, 2, 3, 4 or 5";
			return false;
		}
		if (asset.TargetKind != AnimatorTargetKind::Sprite
			&& asset.TargetKind != AnimatorTargetKind::Skeletal)
		{
			error = "Animator Controller TargetKind is unsupported";
			return false;
		}
		if (asset.Version == Advanced2DAuthoringAssetSchemaVersion
			&& asset.TargetKind != AnimatorTargetKind::Sprite)
		{
			error = "Animator Controller Version 1 supports Sprite TargetKind only";
			return false;
		}
		if (asset.Parameters.size() > kMaximumControllerItems
			|| asset.States.size() > kMaximumControllerItems
			|| asset.Transitions.size() > kMaximumControllerItems)
		{
			error = "Animator Controller exceeds its item limit";
			return false;
		}

		std::unordered_set<std::string> parameterNames;
		for (size_t index = 0; index < asset.Parameters.size(); ++index)
		{
			const AnimatorParameter& parameter = asset.Parameters[index];
			if (!IsValidName(parameter.Name)
				|| !parameterNames.emplace(parameter.Name).second)
			{
				error = "Animator Controller has an invalid or duplicate parameter at index "
					+ std::to_string(index);
				return false;
			}
			if (parameter.Type < AnimatorParameterType::Bool
				|| parameter.Type > AnimatorParameterType::Trigger
				|| !std::isfinite(parameter.FloatValue))
			{
				error = "Animator Controller parameter at index "
					+ std::to_string(index) + " has an invalid type or value";
				return false;
			}
		}

		if ((asset.Version == 5) != std::any_of(asset.PoseNodes.begin(),asset.PoseNodes.end(),[](const auto& n){return n.Op==PoseOp::Slot;})
			|| (asset.Version >= 4) != !asset.PoseNodes.empty() || (asset.Version < 4 && (asset.Version == 3) != !asset.BlendTrees.empty()) || asset.BlendTrees.size() > kMaximumControllerItems)
		{
			error = "Blend Trees require Controller v3 and at least one tree";
			return false;
		}
		std::unordered_set<uint64_t> stateIds, paramIds;
		if (asset.Version >= 3)
		{
			for (const auto& p : asset.Parameters)
				if (!p.Id || !paramIds.insert(p.Id).second)
				{
					error = "Missing or duplicate parameter ID";
					return false;
				}
			CompiledAnimatorGraph graph;
			if (!CompiledAnimatorGraph::Compile(asset.BuildGraph(0), graph, error)) return false;
		}
		std::unordered_set<std::string> stateNames;
		for (size_t index = 0; index < asset.States.size(); ++index)
		{
			const AnimatorControllerAsset::State& state = asset.States[index];
			const bool hasClip = static_cast<uint64_t>(state.ClipHandle) != 0
				|| (asset.TargetKind == AnimatorTargetKind::Skeletal && !state.ClipName.empty());
			const bool tree = state.MotionKind == AnimatorMotionKind::BlendTree;
			if (!IsValidName(state.Name)
				|| (asset.Version >= 3 && (!state.Id || !stateIds.insert(state.Id).second))
				|| (tree != (state.TreeId != 0)) || (tree && asset.Version < 3)
				|| (asset.Version>=3 && !tree && state.MotionKind != (uint64_t(state.ClipHandle)
					? AnimatorMotionKind::SkeletalClipAsset : AnimatorMotionKind::SkeletalClipName))
				|| (asset.Version>=3 && state.Name==asset.InitialState && asset.InitialStateId && state.Id!=asset.InitialStateId)
				|| tree == hasClip
				|| !stateNames.emplace(state.Name).second
				|| !std::isfinite(state.Speed) || state.Speed <= 0.0f)
			{
				error = "Animator Controller has an invalid or duplicate state at index "
					+ std::to_string(index);
				return false;
			}
		}
		if ((!asset.States.empty() && stateNames.find(asset.InitialState)
			== stateNames.end()) || (asset.States.empty() && !asset.InitialState.empty()))
		{
			error = "Animator Controller InitialState must name an existing state";
			return false;
		}

		for (size_t index = 0; index < asset.Transitions.size(); ++index)
		{
			const AnimatorTransition& transition = asset.Transitions[index];
			const std::string prefix = "Animator Controller transition at index "
				+ std::to_string(index);
			if ((!transition.AnyState
					&& stateNames.find(transition.FromState) == stateNames.end())
				|| stateNames.find(transition.ToState) == stateNames.end())
			{
				error = prefix + " references an unknown state";
				return false;
			}
			if (!std::isfinite(transition.ExitTime) || transition.ExitTime < -1.0f
				|| transition.ExitTime > 1.0f)
			{
				error = prefix + " has ExitTime outside [-1, 1]";
				return false;
			}
			if (!std::isfinite(transition.DurationSeconds) || transition.DurationSeconds < 0.0f
				|| transition.DurationSeconds > 3600.0f)
			{
				error = prefix + " has invalid DurationSeconds";
				return false;
			}
			if (asset.TargetKind == AnimatorTargetKind::Sprite && transition.DurationSeconds > 0.0f)
			{
				error = prefix + " cannot use non-zero DurationSeconds on a Sprite controller";
				return false;
			}
			if (transition.ExitTime < 0.0f && transition.Conditions.empty())
			{
				error = prefix + " needs an exit time or at least one condition";
				return false;
			}
			if (transition.Conditions.size() > kMaximumControllerItems)
			{
				error = prefix + " has too many conditions";
				return false;
			}
			for (size_t conditionIndex = 0;
				conditionIndex < transition.Conditions.size(); ++conditionIndex)
			{
				const AnimatorCondition& condition =
					transition.Conditions[conditionIndex];
				const AnimatorParameter* parameter = FindParameter(asset,
					condition.Parameter);
				if (!parameter || condition.Mode < AnimatorConditionMode::If
					|| condition.Mode > AnimatorConditionMode::NotEqual
					|| !std::isfinite(condition.Threshold)
					|| !IsConditionModeValid(parameter->Type, condition.Mode))
				{
					error = prefix + " has an invalid condition at index "
						+ std::to_string(conditionIndex);
					return false;
				}
			}
		}
		return true;
	}

	void AnimatorControllerAssetCodec::UpgradeToV2(AnimatorControllerAsset& asset)
	{
		asset.Version = std::any_of(asset.PoseNodes.begin(),asset.PoseNodes.end(),[](const auto& n){return n.Op==PoseOp::Slot;})
			? 5 : !asset.PoseNodes.empty() ? 4 : asset.BlendTrees.empty() ? AnimatorControllerAssetSchemaVersionV2 : 3;
		for (auto& p : asset.Parameters)
		{
			if (p.Id == 0)
				p.Id = MakeStableAnimatorId("param", p.Name);
		}
		for (auto& s : asset.States)
		{
			if (s.Id == 0)
				s.Id = MakeStableAnimatorId("state", s.Name);
			if (s.TreeId) s.MotionKind = AnimatorMotionKind::BlendTree;
			else if (asset.TargetKind == AnimatorTargetKind::Sprite)
				s.MotionKind = AnimatorMotionKind::SpriteClipAsset;
			else if (static_cast<uint64_t>(s.ClipHandle) != 0)
				s.MotionKind = AnimatorMotionKind::SkeletalClipAsset;
			else
				s.MotionKind = AnimatorMotionKind::SkeletalClipName;
		}
		if (asset.InitialStateId == 0 && !asset.InitialState.empty())
		{
			for (const auto& s : asset.States)
				if (s.Name == asset.InitialState) { asset.InitialStateId = s.Id; break; }
		}
		for (size_t i = 0; i < asset.Transitions.size(); ++i)
		{
			auto& t = asset.Transitions[i];
			if (t.Id == 0)
				t.Id = MakeStableAnimatorId("transition", std::to_string(i) + ":" + t.FromState + "->" + t.ToState);
			t.Order = static_cast<int32_t>(i);
			if (!t.AnyState && t.SourceStateId == 0)
			{
				for (const auto& s : asset.States)
					if (s.Name == t.FromState) { t.SourceStateId = s.Id; break; }
			}
			if (t.DestinationStateId == 0)
			{
				for (const auto& s : asset.States)
					if (s.Name == t.ToState) { t.DestinationStateId = s.Id; break; }
			}
			for (auto& c : t.Conditions)
			{
				if (c.ParameterId == 0)
				{
					for (const auto& p : asset.Parameters)
						if (p.Name == c.Parameter) { c.ParameterId = p.Id; break; }
				}
			}
		}
	}

	bool AnimatorControllerAssetCodec::Encode(
		const AnimatorControllerAsset& asset, std::string& document,
		std::string& error)
	{
		document.clear();
		if (!Validate(asset, error))
			return false;
		const bool isV2 = asset.Version >= AnimatorControllerAssetSchemaVersionV2;
		YAML::Emitter output;
		output << YAML::BeginMap << YAML::Key << "TomCatAnimatorController"
			<< YAML::Value << YAML::BeginMap
			<< YAML::Key << "Version" << YAML::Value << asset.Version;
		if (isV2)
		{
			output << YAML::Key << "TargetKind" << YAML::Value
				<< (asset.TargetKind == AnimatorTargetKind::Skeletal ? "Skeletal" : "Sprite")
				<< YAML::Key << "InitialStateId" << YAML::Value << asset.InitialStateId;
		}
		if (asset.Version >= 4)
		{
			output << YAML::Key << "PoseNodes" << YAML::Value << YAML::BeginSeq;
			for (const auto& n : asset.PoseNodes)
			{
				output << YAML::BeginMap
					<< YAML::Key << "Op" << YAML::Value << int(n.Op)
					<< YAML::Key << "Asset" << YAML::Value << uint64_t(n.Asset);
				output << YAML::Key << "Id" << YAML::Value << n.Id;
				output << YAML::Key << "A" << YAML::Value << n.A;
				output << YAML::Key << "B" << YAML::Value << n.B;
				output << YAML::Key << "Tree" << YAML::Value << n.Tree;
				output << YAML::Key << "Target" << YAML::Value << n.Target;
				if (n.EntryState) output << YAML::Key << "EntryState" << YAML::Value << n.EntryState;
				output << YAML::Key << "Parameter" << YAML::Value << n.Parameter;
				output << YAML::Key << "Name" << YAML::Value << n.Name;
				output << YAML::Key << "Clip" << YAML::Value << n.Clip;
				if (n.Op == PoseOp::Slot) output << YAML::Key << "SlotKey" << YAML::Value << n.SlotKey;
				output << YAML::Key << "Bone" << YAML::Value << n.Bone;
				if (!n.AvatarMask.empty())
				{
					output << YAML::Key << "AvatarMask" << YAML::Value << YAML::BeginSeq;
					for (const auto& b : n.AvatarMask)
						output << YAML::Flow << YAML::BeginSeq << b.Bone << b.Weight << YAML::EndSeq;
					output << YAML::EndSeq;
				}
				if (!n.WeightCurve.empty())
				{
					output << YAML::Key << "WeightCurve" << YAML::Value << YAML::BeginSeq;
					for (const auto& k : n.WeightCurve)
						output << YAML::Flow << YAML::BeginSeq << k.Phase << k.Weight << int(k.Interpolation) << YAML::EndSeq;
					output << YAML::EndSeq;
				}
				output << YAML::Key << "Middle" << YAML::Value << n.Middle;
				output << YAML::Key << "Tip" << YAML::Value << n.Tip;
				output << YAML::Key << "Weight" << YAML::Value << n.Weight;
				output << YAML::Key << "Speed" << YAML::Value << n.Speed;
				output << YAML::Key << "ReferenceTime" << YAML::Value << n.ReferenceTime;
				output << YAML::Key << "Yaw" << YAML::Value << n.Yaw;
				output << YAML::Key << "Pitch" << YAML::Value << n.Pitch;
				output << YAML::Key << "Sole" << YAML::Value << n.Sole;
				output << YAML::Key << "Sync" << YAML::Value << n.Sync;
				output << YAML::Key << "Point" << YAML::Value << YAML::Flow << YAML::BeginSeq << n.Point.x << n.Point.y << n.Point.z << YAML::EndSeq;
				output << YAML::Key << "Pole" << YAML::Value << YAML::Flow << YAML::BeginSeq << n.Pole.x << n.Pole.y << n.Pole.z << YAML::EndSeq;
				output << YAML::Key << "Axis" << YAML::Value << YAML::Flow << YAML::BeginSeq << n.Axis.x << n.Axis.y << n.Axis.z << YAML::EndSeq;
				output << YAML::EndMap;
			}
			output << YAML::EndSeq;
		}
		if (asset.Version >= 3)
		{
			output << YAML::Key << "BlendTrees" << YAML::Value << YAML::BeginSeq;
			for (const auto& tree : asset.BlendTrees)
			{
				output << YAML::BeginMap << YAML::Key << "Id" << YAML::Value << tree.Id
					<< YAML::Key << "Mode" << YAML::Value << (tree.ParameterYId ? "Cartesian2D" : "OneD");
				if (tree.ParameterYId) output << YAML::Key << "ParameterYId" << YAML::Value << tree.ParameterYId;
				output
					<< YAML::Key << "ParameterXId" << YAML::Value << tree.ParameterXId
					<< YAML::Key << "CycleSeconds" << YAML::Value << tree.CycleSeconds
					<< YAML::Key << "Children" << YAML::Value << YAML::BeginSeq;
				for (const auto& c : tree.Children)
				{
					output << YAML::BeginMap << YAML::Key << "Id" << YAML::Value << c.Id
						<< YAML::Key << "Threshold" << YAML::Value << c.Threshold
						<< YAML::Key << "PhaseOffset" << YAML::Value << c.PhaseOffset
						<< YAML::Key << "ClipHandle" << YAML::Value << uint64_t(c.ClipHandle)
						<< YAML::Key << "ClipName" << YAML::Value << c.ClipName;
					if (tree.ParameterYId) output << YAML::Key << "Y" << YAML::Value << c.Y;
					if (c.TreeId) output << YAML::Key << "TreeId" << YAML::Value << c.TreeId;
					output << YAML::EndMap;
				}
				output << YAML::EndSeq << YAML::EndMap;
			}
			output << YAML::EndSeq;
		}
		output << YAML::Key << "InitialState" << YAML::Value << asset.InitialState
			<< YAML::Key << "Parameters" << YAML::Value << YAML::BeginSeq;
		for (const AnimatorParameter& parameter : asset.Parameters)
		{
			output << YAML::BeginMap;
			if (isV2)
				output << YAML::Key << "Id" << YAML::Value
					<< (parameter.Id != 0 ? parameter.Id : MakeStableAnimatorId("param", parameter.Name));
			output << YAML::Key << "Name" << YAML::Value << parameter.Name
				<< YAML::Key << "Type" << YAML::Value
				<< static_cast<uint32_t>(parameter.Type)
				<< YAML::Key << "BoolValue" << YAML::Value << parameter.BoolValue
				<< YAML::Key << "IntValue" << YAML::Value << parameter.IntValue
				<< YAML::Key << "FloatValue" << YAML::Value << parameter.FloatValue
				<< YAML::EndMap;
		}
		output << YAML::EndSeq << YAML::Key << "States" << YAML::Value
			<< YAML::BeginSeq;
		for (const AnimatorControllerAsset::State& state : asset.States)
		{
			output << YAML::BeginMap;
			if (isV2)
			{
				output << YAML::Key << "Id" << YAML::Value
					<< (state.Id != 0 ? state.Id : MakeStableAnimatorId("state", state.Name))
					<< YAML::Key << "MotionKind" << YAML::Value << static_cast<int32_t>(state.MotionKind)
					<< YAML::Key << "ClipName" << YAML::Value << state.ClipName;
				if (state.TreeId) output << YAML::Key << "TreeId" << YAML::Value << state.TreeId;
			}
			output << YAML::Key << "Name" << YAML::Value << state.Name
				<< YAML::Key << "ClipHandle" << YAML::Value
				<< static_cast<uint64_t>(state.ClipHandle)
				<< YAML::Key << "Speed" << YAML::Value << state.Speed
				<< YAML::EndMap;
		}
		output << YAML::EndSeq << YAML::Key << "Transitions" << YAML::Value
			<< YAML::BeginSeq;
		for (size_t i = 0; i < asset.Transitions.size(); ++i)
		{
			const AnimatorTransition& transition = asset.Transitions[i];
			output << YAML::BeginMap;
			if (isV2)
			{
				output << YAML::Key << "Id" << YAML::Value
					<< (transition.Id != 0 ? transition.Id
						: MakeStableAnimatorId("transition", std::to_string(i) + ":" + transition.FromState + "->" + transition.ToState))
					<< YAML::Key << "SourceStateId" << YAML::Value << transition.SourceStateId
					<< YAML::Key << "DestinationStateId" << YAML::Value << transition.DestinationStateId
					<< YAML::Key << "DurationSeconds" << YAML::Value << transition.DurationSeconds
					<< YAML::Key << "Order" << YAML::Value << transition.Order;
			}
			output << YAML::Key << "FromState" << YAML::Value << transition.FromState
				<< YAML::Key << "ToState" << YAML::Value << transition.ToState
				<< YAML::Key << "AnyState" << YAML::Value << transition.AnyState
				<< YAML::Key << "ExitTime" << YAML::Value << transition.ExitTime
				<< YAML::Key << "Conditions" << YAML::Value << YAML::BeginSeq;
			for (const AnimatorCondition& condition : transition.Conditions)
			{
				output << YAML::BeginMap;
				if (isV2)
					output << YAML::Key << "ParameterId" << YAML::Value << condition.ParameterId;
				output << YAML::Key << "Parameter" << YAML::Value << condition.Parameter
					<< YAML::Key << "Mode" << YAML::Value
					<< static_cast<uint32_t>(condition.Mode)
					<< YAML::Key << "Threshold" << YAML::Value << condition.Threshold
					<< YAML::EndMap;
			}
			output << YAML::EndSeq << YAML::EndMap;
		}
		output << YAML::EndSeq << YAML::EndMap << YAML::EndMap;
		if (!output.good())
		{
			error = std::string("Could not encode Animator Controller: ")
				+ output.GetLastError();
			return false;
		}
		document = output.c_str();
		return true;
	}

	bool AnimatorControllerAssetCodec::Decode(std::string_view document,
		AnimatorControllerAsset& asset, std::string& error)
	{
		error.clear();
		try
		{
			YAML::Node node;
			if (!ParseDocument(document, "TomCatAnimatorController", node, error))
				return false;
			if (!node["Version"] || !node["Version"].IsScalar())
			{
				error = "$.TomCatAnimatorController is missing Version";
				return false;
			}
			const uint32_t version = node["Version"].as<uint32_t>();
			const bool isV2 = (version == AnimatorControllerAssetSchemaVersionV2 || version == 3 || version == 4 || version == 5);
			if (version == Advanced2DAuthoringAssetSchemaVersion)
			{
				if (!HasExactKeys(node, { "Version", "InitialState", "Parameters",
					"States", "Transitions" }, "$.TomCatAnimatorController", error))
					return false;
			}
			else if (version == 4 || version == 5)
			{
				if (!HasAllowedKeys(node, {"Version","TargetKind","InitialState","Parameters","States","Transitions","BlendTrees","PoseNodes"},
					{"InitialStateId"}, "Controller v4", error)) return false;
			}
			else if (version == 3)
			{
				if (!HasAllowedKeys(node, {"Version","TargetKind","InitialState","Parameters","States","Transitions","BlendTrees"},
					{"InitialStateId"}, "Controller v3", error)) return false;
			}
			else if (isV2)
			{
				if (!HasAllowedKeys(node,
					{ "Version", "TargetKind", "InitialState", "Parameters", "States", "Transitions" },
					{ "InitialStateId" },
					"$.TomCatAnimatorController", error))
					return false;
			}
			else
			{
				error = "Animator Controller Version must be 1, 2, 3, 4 or 5";
				return false;
			}

			AnimatorControllerAsset decoded;
			decoded.Version = version;
			if (isV2)
			{
				const std::string tk = node["TargetKind"].as<std::string>();
				if (tk == "Sprite") decoded.TargetKind = AnimatorTargetKind::Sprite;
				else if (tk == "Skeletal") decoded.TargetKind = AnimatorTargetKind::Skeletal;
				else
				{
					error = "$.TomCatAnimatorController.TargetKind must be 'Sprite' or 'Skeletal'";
					return false;
				}
				if (node["InitialStateId"])
					decoded.InitialStateId = node["InitialStateId"].as<uint64_t>();
			}
			decoded.InitialState = node["InitialState"].as<std::string>();

			const YAML::Node parameters = node["Parameters"];
			const YAML::Node states = node["States"];
			const YAML::Node transitions = node["Transitions"];
			if (!RequireSequence(parameters, kMaximumControllerItems,
				"$.TomCatAnimatorController.Parameters", error)
				|| !RequireSequence(states, kMaximumControllerItems,
					"$.TomCatAnimatorController.States", error)
				|| !RequireSequence(transitions, kMaximumControllerItems,
					"$.TomCatAnimatorController.Transitions", error))
				return false;

			decoded.Parameters.reserve(parameters.size());
			for (size_t index = 0; index < parameters.size(); ++index)
			{
				const std::string path = "$.TomCatAnimatorController.Parameters["
					+ std::to_string(index) + "]";
				const bool ok = isV2
					? HasAllowedKeys(parameters[index],
						{ "Name", "Type", "BoolValue", "IntValue", "FloatValue" }, { "Id" }, path, error)
					: HasExactKeys(parameters[index],
						{ "Name", "Type", "BoolValue", "IntValue", "FloatValue" }, path, error);
				if (!ok)
					return false;
				AnimatorParameter parameter;
				parameter.Name = parameters[index]["Name"].as<std::string>();
				const uint32_t type = parameters[index]["Type"].as<uint32_t>();
				if (type > static_cast<uint32_t>(AnimatorParameterType::Trigger))
				{
					error = path + ".Type is unsupported";
					return false;
				}
				parameter.Type = static_cast<AnimatorParameterType>(type);
				parameter.BoolValue = parameters[index]["BoolValue"].as<bool>();
				parameter.IntValue = parameters[index]["IntValue"].as<int32_t>();
				parameter.FloatValue = parameters[index]["FloatValue"].as<float>();
				if (isV2 && parameters[index]["Id"])
					parameter.Id = parameters[index]["Id"].as<uint64_t>();
				decoded.Parameters.push_back(std::move(parameter));
			}

			if (version == 4 || version == 5)
			{
				if (!RequireSequence(node["PoseNodes"], 256, "PoseNodes", error)) return false;
				for (const auto& item : node["PoseNodes"])
				{
					PoseNode n;
					n.Op = static_cast<PoseOp>(item["Op"].as<int>());
					if (n.Op == PoseOp::Slot) n.SlotKey = item["SlotKey"].as<std::string>();
					n.Asset = AssetHandle(item["Asset"].as<uint64_t>(0));
					if (item["Id"]) n.Id = item["Id"].as<uint64_t>();
					if (item["A"]) n.A = item["A"].as<uint64_t>();
					if (item["B"]) n.B = item["B"].as<uint64_t>();
					if (item["Tree"]) n.Tree = item["Tree"].as<uint64_t>();
					if (item["Target"]) n.Target = item["Target"].as<uint64_t>();
					if (item["EntryState"]) n.EntryState = item["EntryState"].as<uint64_t>();
					if (item["Parameter"]) n.Parameter = item["Parameter"].as<uint64_t>();
					if (item["Name"]) n.Name = item["Name"].as<std::string>();
					if (item["Clip"]) n.Clip = item["Clip"].as<std::string>();
					if (item["Bone"]) n.Bone = item["Bone"].as<std::string>();
					if (auto mask = item["AvatarMask"])
					{
						if (!RequireSequence(mask, 512, "AvatarMask", error)) return false;
						for (const auto& b : mask)
						{
							if (!b.IsSequence() || b.size()!=2) { error="Invalid mask row"; return false; }
							n.AvatarMask.push_back({b[0].as<std::string>(), b[1].as<float>()});
						}
					}
					if (auto curve = item["WeightCurve"])
					{
						if (!RequireSequence(curve, 1024, "WeightCurve", error)) return false;
						for (const auto& k : curve)
						{
							if (!k.IsSequence() || k.size()!=3) { error="Invalid curve key"; return false; }
							n.WeightCurve.push_back({k[0].as<float>(),k[1].as<float>(),LayerWeightKey::Mode(k[2].as<int>())});
						}
					}
					if (item["Middle"]) n.Middle = item["Middle"].as<std::string>();
					if (item["Tip"]) n.Tip = item["Tip"].as<std::string>();
					if (item["Weight"]) n.Weight = item["Weight"].as<float>();
					if (item["Speed"]) n.Speed = item["Speed"].as<float>();
					if (item["ReferenceTime"]) n.ReferenceTime = item["ReferenceTime"].as<float>();
					if (item["Yaw"]) n.Yaw = item["Yaw"].as<float>();
					if (item["Pitch"]) n.Pitch = item["Pitch"].as<float>();
					if (item["Sole"]) n.Sole = item["Sole"].as<float>();
					if (item["Sync"]) n.Sync = item["Sync"].as<bool>();
					if (item["Point"]) for (int j=0; j<3; ++j) n.Point[j] = item["Point"][j].as<float>();
					if (item["Pole"]) for (int j=0; j<3; ++j) n.Pole[j] = item["Pole"][j].as<float>();
					if (item["Axis"]) for (int j=0; j<3; ++j) n.Axis[j] = item["Axis"][j].as<float>();
					decoded.PoseNodes.push_back(std::move(n));
				}
			}
			if (version >= 3)
			{
				if (!RequireSequence(node["BlendTrees"], kMaximumControllerItems, "BlendTrees", error)) return false;
				for (const auto& t : node["BlendTrees"])
				{
					if (!HasAllowedKeys(t, {"Id","Mode","ParameterXId","CycleSeconds","Children"},{"ParameterYId"}, "BlendTree",error)
						|| !RequireSequence(t["Children"],32,"Children",error)) return false;
					const bool xy=t["Mode"].as<std::string>()=="Cartesian2D";
					if ((!xy && t["Mode"].as<std::string>() != "OneD") || xy!=bool(t["ParameterYId"]) ||
						(xy && !t["ParameterYId"].as<uint64_t>())) { error = "Unsupported Blend Tree mode"; return false; }
					BlendTree1D tree;
					tree.Id = t["Id"].as<uint64_t>();
					if (xy) tree.ParameterYId=t["ParameterYId"].as<uint64_t>();
					tree.ParameterXId = t["ParameterXId"].as<uint64_t>();
					tree.CycleSeconds = t["CycleSeconds"].as<float>();
					for (const auto& c : t["Children"])
					{
						if (!HasAllowedKeys(c,{"Id","Threshold"},{"ClipHandle","ClipName","PhaseOffset","Y","TreeId"},"Child",error)) return false;
						if (xy!=bool(c["Y"])) {error="Y coordinate must match tree mode";return false;}
						tree.Children.push_back({c["Id"].as<uint64_t>(), c["Threshold"].as<float>(),
							c["PhaseOffset"].as<float>(0), AssetHandle(c["ClipHandle"].as<uint64_t>(0)), c["ClipName"].as<std::string>(""),
							xy ? c["Y"].as<float>() : 0.f,c["TreeId"] ? c["TreeId"].as<uint64_t>() : 0});
					}
					decoded.BlendTrees.push_back(std::move(tree));
				}
			}
			decoded.States.reserve(states.size());
			for (size_t index = 0; index < states.size(); ++index)
			{
				const std::string path = "$.TomCatAnimatorController.States["
					+ std::to_string(index) + "]";
				const bool ok = version >= 3 ? HasAllowedKeys(states[index], {"Id","Name","Speed","MotionKind"},
					{"TreeId","ClipHandle","ClipName"},path,error) : isV2
					? HasAllowedKeys(states[index],
						{ "Name", "ClipHandle", "Speed" }, { "Id", "MotionKind", "ClipName" }, path, error)
					: HasExactKeys(states[index],
						{ "Name", "ClipHandle", "Speed" }, path, error);
				if (!ok)
					return false;
				AnimatorControllerAsset::State state;
				state.Name = states[index]["Name"].as<std::string>();
				state.ClipHandle = AssetHandle(
					version >= 3 && !states[index]["ClipHandle"] ? 0 : states[index]["ClipHandle"].as<uint64_t>());
				if (version >= 3 && states[index]["TreeId"]) state.TreeId = states[index]["TreeId"].as<uint64_t>();
				state.Speed = states[index]["Speed"].as<float>();
				if (isV2)
				{
					if (states[index]["Id"]) state.Id = states[index]["Id"].as<uint64_t>();
					if (states[index]["MotionKind"])
						state.MotionKind = static_cast<AnimatorMotionKind>(states[index]["MotionKind"].as<int32_t>());
					else
						state.MotionKind = (decoded.TargetKind == AnimatorTargetKind::Skeletal)
							? (static_cast<uint64_t>(state.ClipHandle) != 0
								? AnimatorMotionKind::SkeletalClipAsset : AnimatorMotionKind::SkeletalClipName)
							: AnimatorMotionKind::SpriteClipAsset;
					if (states[index]["ClipName"])
						state.ClipName = states[index]["ClipName"].as<std::string>();
				}
				decoded.States.push_back(std::move(state));
			}

			decoded.Transitions.reserve(transitions.size());
			for (size_t index = 0; index < transitions.size(); ++index)
			{
				const std::string path = "$.TomCatAnimatorController.Transitions["
					+ std::to_string(index) + "]";
				const bool ok = isV2
					? HasAllowedKeys(transitions[index],
						{ "FromState", "ToState", "AnyState", "ExitTime", "Conditions" },
						{ "Id", "SourceStateId", "DestinationStateId", "DurationSeconds", "Order" },
						path, error)
					: HasExactKeys(transitions[index],
						{ "FromState", "ToState", "AnyState", "ExitTime", "Conditions" }, path, error);
				if (!ok)
					return false;
				AnimatorTransition transition;
				transition.FromState = transitions[index]["FromState"].as<std::string>();
				transition.ToState = transitions[index]["ToState"].as<std::string>();
				transition.AnyState = transitions[index]["AnyState"].as<bool>();
				transition.ExitTime = transitions[index]["ExitTime"].as<float>();
				if (isV2)
				{
					if (transitions[index]["Id"]) transition.Id = transitions[index]["Id"].as<uint64_t>();
					if (transitions[index]["SourceStateId"]) transition.SourceStateId = transitions[index]["SourceStateId"].as<uint64_t>();
					if (transitions[index]["DestinationStateId"]) transition.DestinationStateId = transitions[index]["DestinationStateId"].as<uint64_t>();
					if (transitions[index]["DurationSeconds"]) transition.DurationSeconds = transitions[index]["DurationSeconds"].as<float>();
					if (transitions[index]["Order"]) transition.Order = transitions[index]["Order"].as<int32_t>();
				}
				const YAML::Node conditions = transitions[index]["Conditions"];
				if (!RequireSequence(conditions, kMaximumControllerItems,
					path + ".Conditions", error))
					return false;
				transition.Conditions.reserve(conditions.size());
				for (size_t conditionIndex = 0;
					conditionIndex < conditions.size(); ++conditionIndex)
				{
					const std::string conditionPath = path + ".Conditions["
						+ std::to_string(conditionIndex) + "]";
					const bool condOk = isV2
						? HasAllowedKeys(conditions[conditionIndex],
							{ "Parameter", "Mode", "Threshold" }, { "ParameterId" }, conditionPath, error)
						: HasExactKeys(conditions[conditionIndex],
							{ "Parameter", "Mode", "Threshold" }, conditionPath, error);
					if (!condOk)
						return false;
					AnimatorCondition condition;
					condition.Parameter = conditions[conditionIndex]["Parameter"]
						.as<std::string>();
					const uint32_t mode = conditions[conditionIndex]["Mode"]
						.as<uint32_t>();
					if (mode > static_cast<uint32_t>(AnimatorConditionMode::NotEqual))
					{
						error = conditionPath + ".Mode is unsupported";
						return false;
					}
					condition.Mode = static_cast<AnimatorConditionMode>(mode);
					condition.Threshold = conditions[conditionIndex]["Threshold"]
						.as<float>();
					if (isV2 && conditions[conditionIndex]["ParameterId"])
						condition.ParameterId = conditions[conditionIndex]["ParameterId"].as<uint64_t>();
					transition.Conditions.push_back(std::move(condition));
				}
				decoded.Transitions.push_back(std::move(transition));
			}

			if (!Validate(decoded, error))
				return false;
			asset = std::move(decoded);
			return true;
		}
		catch (const std::exception& exception)
		{
			error = std::string("Could not decode Animator Controller: ")
				+ exception.what();
			return false;
		}
	}

	bool AnimatorControllerAssetCodec::Decode(std::span<const uint8_t> bytes,
		AnimatorControllerAsset& asset, std::string& error)
	{
		const std::string_view document = bytes.empty() ? std::string_view{}
			: std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		return Decode(document, asset, error);
	}

	bool AnimatorControllerAssetCodec::VisitAssetReferences(
		const AnimatorControllerAsset& asset,
		const AuthoringAssetReferenceVisitor& visitor, std::string& error)
	{
		if (!ValidateVisitor(visitor, error) || !Validate(asset, error))
			return false;
		for (const auto& n : asset.PoseNodes)
			if (uint64_t(n.Asset) && !VisitReference(n.Asset, AssetType::SkeletalClip,
				AuthoringAssetReferenceKind::AnimatorStateMotion, "PoseNode[" + std::to_string(n.Id) + "]", visitor,error)) return false;
		for (const auto& tree : asset.BlendTrees)
			for (const auto& c : tree.Children)
				if (uint64_t(c.ClipHandle) && !VisitReference(c.ClipHandle, AssetType::SkeletalClip,
					AuthoringAssetReferenceKind::AnimatorStateMotion, "BlendTree[" + std::to_string(tree.Id)
					+ "].Child[" + std::to_string(c.Id) + "]", visitor,error)) return false;
		const AssetType expectedType = (asset.TargetKind == AnimatorTargetKind::Skeletal)
			? AssetType::SkeletalClip : AssetType::AnimationClip;
		for (size_t index = 0; index < asset.States.size(); ++index)
		{
			if (asset.TargetKind == AnimatorTargetKind::Skeletal
				&& static_cast<uint64_t>(asset.States[index].ClipHandle) == 0)
				continue;
			if (!VisitReference(asset.States[index].ClipHandle,
				expectedType,
				AuthoringAssetReferenceKind::AnimatorStateMotion,
				"$.TomCatAnimatorController.States[" + std::to_string(index)
					+ "].ClipHandle", visitor, error))
				return false;
		}
		return true;
	}

	bool TilePaletteAssetCodec::Validate(const TilePaletteAsset& asset,
		std::string& error)
	{
		error.clear();
		if (asset.Version != Advanced2DAuthoringAssetSchemaVersion)
		{
			error = "Tile Palette Version must be 1";
			return false;
		}
		if (!std::isfinite(asset.CellSize.x) || !std::isfinite(asset.CellSize.y)
			|| asset.CellSize.x <= 0.0f || asset.CellSize.y <= 0.0f
			|| asset.CellSize.x > kMaximumGridValue
			|| asset.CellSize.y > kMaximumGridValue)
		{
			error = "Tile Palette CellSize must contain values in the range (0, 1000000]";
			return false;
		}
		if (!std::isfinite(asset.CellGap.x) || !std::isfinite(asset.CellGap.y)
			|| std::abs(asset.CellGap.x) > kMaximumGridValue
			|| std::abs(asset.CellGap.y) > kMaximumGridValue)
		{
			error = "Tile Palette CellGap must contain finite bounded values";
			return false;
		}
		if (asset.Tiles.size() > kMaximumFramesOrTiles)
		{
			error = "Tile Palette has too many tiles";
			return false;
		}
		std::unordered_set<uint64_t> coordinates;
		for (size_t index = 0; index < asset.Tiles.size(); ++index)
		{
			const TilePaletteEntry& tile = asset.Tiles[index];
			if (std::abs(static_cast<int64_t>(tile.Coordinate.x)) > kMaximumCoordinate
				|| std::abs(static_cast<int64_t>(tile.Coordinate.y)) > kMaximumCoordinate)
			{
				error = "Tile Palette tile coordinate at index "
					+ std::to_string(index) + " is out of range";
				return false;
			}
			const uint64_t key = (static_cast<uint64_t>(
				static_cast<uint32_t>(tile.Coordinate.x)) << 32)
				| static_cast<uint32_t>(tile.Coordinate.y);
			if (!coordinates.emplace(key).second)
			{
				error = "Tile Palette has a duplicate coordinate at index "
					+ std::to_string(index);
				return false;
			}
			if (static_cast<uint64_t>(tile.SpriteHandle) == 0)
			{
				error = "Tile Palette Tiles[" + std::to_string(index)
					+ "].SpriteHandle must be non-zero";
				return false;
			}
		}
		return true;
	}

	bool TilePaletteAssetCodec::Encode(const TilePaletteAsset& asset,
		std::string& document, std::string& error)
	{
		document.clear();
		if (!Validate(asset, error))
			return false;
		YAML::Emitter output;
		output << YAML::BeginMap << YAML::Key << "TomCatTilePalette"
			<< YAML::Value << YAML::BeginMap
			<< YAML::Key << "Version" << YAML::Value << asset.Version
			<< YAML::Key << "CellSize" << YAML::Value;
		EmitVec2(output, asset.CellSize);
		output << YAML::Key << "CellGap" << YAML::Value;
		EmitVec2(output, asset.CellGap);
		output << YAML::Key << "Tiles" << YAML::Value << YAML::BeginSeq;
		for (const TilePaletteEntry& tile : asset.Tiles)
		{
			output << YAML::BeginMap << YAML::Key << "Coordinate" << YAML::Value;
			EmitIVec2(output, tile.Coordinate);
			output << YAML::Key << "SpriteHandle" << YAML::Value
				<< static_cast<uint64_t>(tile.SpriteHandle) << YAML::EndMap;
		}
		output << YAML::EndSeq << YAML::EndMap << YAML::EndMap;
		if (!output.good())
		{
			error = std::string("Could not encode Tile Palette: ")
				+ output.GetLastError();
			return false;
		}
		document = output.c_str();
		return true;
	}

	bool TilePaletteAssetCodec::Decode(std::string_view document,
		TilePaletteAsset& asset, std::string& error)
	{
		error.clear();
		try
		{
			YAML::Node node;
			if (!ParseDocument(document, "TomCatTilePalette", node, error)
				|| !HasExactKeys(node,
					{ "Version", "CellSize", "CellGap", "Tiles" },
					"$.TomCatTilePalette", error))
				return false;
			TilePaletteAsset decoded;
			decoded.Version = node["Version"].as<uint32_t>();
			if (!ParseVec2(node["CellSize"], decoded.CellSize,
				"$.TomCatTilePalette.CellSize", error)
				|| !ParseVec2(node["CellGap"], decoded.CellGap,
					"$.TomCatTilePalette.CellGap", error))
				return false;
			const YAML::Node tiles = node["Tiles"];
			if (!RequireSequence(tiles, kMaximumFramesOrTiles,
				"$.TomCatTilePalette.Tiles", error))
				return false;
			decoded.Tiles.reserve(tiles.size());
			for (size_t index = 0; index < tiles.size(); ++index)
			{
				const std::string path = "$.TomCatTilePalette.Tiles["
					+ std::to_string(index) + "]";
				if (!HasExactKeys(tiles[index],
					{ "Coordinate", "SpriteHandle" }, path, error))
					return false;
				TilePaletteEntry tile;
				if (!ParseIVec2(tiles[index]["Coordinate"], tile.Coordinate,
					path + ".Coordinate", error))
					return false;
				tile.SpriteHandle = AssetHandle(
					tiles[index]["SpriteHandle"].as<uint64_t>());
				decoded.Tiles.push_back(tile);
			}
			if (!Validate(decoded, error))
				return false;
			asset = std::move(decoded);
			return true;
		}
		catch (const std::exception& exception)
		{
			error = std::string("Could not decode Tile Palette: ") + exception.what();
			return false;
		}
	}

	bool TilePaletteAssetCodec::Decode(std::span<const uint8_t> bytes,
		TilePaletteAsset& asset, std::string& error)
	{
		const std::string_view document = bytes.empty() ? std::string_view{}
			: std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		return Decode(document, asset, error);
	}

	bool TilePaletteAssetCodec::VisitAssetReferences(const TilePaletteAsset& asset,
		const AuthoringAssetReferenceVisitor& visitor, std::string& error)
	{
		if (!ValidateVisitor(visitor, error) || !Validate(asset, error))
			return false;
		for (size_t index = 0; index < asset.Tiles.size(); ++index)
		{
			if (!VisitReference(asset.Tiles[index].SpriteHandle,
				AssetType::Texture2D, AuthoringAssetReferenceKind::TilePaletteEntry,
				"$.TomCatTilePalette.Tiles[" + std::to_string(index)
					+ "].SpriteHandle", visitor, error))
				return false;
		}
		return true;
	}

}
