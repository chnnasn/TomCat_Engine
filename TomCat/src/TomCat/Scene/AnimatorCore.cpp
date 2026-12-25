#include "tcpch.h"
#include "AnimatorCore.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_set>

namespace TomCat {
	float PoseNode::EvaluateWeight(float phase) const
	{
		if (WeightCurve.empty()) return Weight;
		auto end = std::upper_bound(WeightCurve.begin(), WeightCurve.end(), phase,
			[](float t, const LayerWeightKey& key) { return t < key.Phase; });
		if (end == WeightCurve.begin()) return Weight * end->Weight;
		const auto& a = *(end - 1);
		if (end == WeightCurve.end() || a.Interpolation == LayerWeightKey::Mode::Hold)
			return Weight * a.Weight;
		float t = (phase - a.Phase) / (end->Phase - a.Phase);
		if (a.Interpolation == LayerWeightKey::Mode::Smooth) t = t*t*(3 - 2*t);
		return Weight * (a.Weight + (end->Weight - a.Weight) * t);
	}

	BlendTree1D::Weights BlendTree1D::Evaluate(float x) const
	{
		auto right = std::lower_bound(Children.begin(), Children.end(), x,
			[](const Child& c, float value) { return c.Threshold < value; });
		size_t i = size_t(right - Children.begin());
		if (i == 0) return {0,0,0};
		if (right == Children.end()) return {i-1,i-1,0};
		if (x == right->Threshold) return {i,i,0};
		const double start = Children[i-1].Threshold;
		return {i-1,i,float((x-start)/(right->Threshold-start))};
	}

	// Cartesian gradient bands. Each neighbour clips the influence of this point
	// along their connecting axis. Normalize the surviving bands, including outside the hull.
	std::array<float,32> BlendTree1D::EvaluateWeights(float x,float y) const
	{
		std::array<float,32> weights{};
		if (Children.empty() || Children.size()>weights.size()) return weights;
		if (!ParameterYId)
		{
			auto w=Evaluate(x);
			weights[w.Left]=1-w.Mix;
			weights[w.Right]+=w.Mix;
			return weights;
		}
		double total=0;
		for (size_t i=0;i<Children.size();++i)
		{
			const auto& p=Children[i];
			double band=1;
			for (auto& q : Children)
			{
				double dx=double(q.Threshold)-p.Threshold, dy=double(q.Y)-p.Y;
				double length2=dx*dx+dy*dy;
				if (!length2) continue;
				band=std::min(band,1-((double(x)-p.Threshold)*dx+(double(y)-p.Y)*dy)/length2);
				if (band<=0) break;
			}
			weights[i]=float(std::max(0.,band));
			total+=weights[i];
		}
		if (total>0) for (auto& w : weights) w=float(w/total);
		return weights;
	}

	static AnimatorMotionMetrics QueryMotion(const AnimatorGraphInstance& instance,
		const AnimatorMotionRef& motion, const AnimatorCore::MotionQueryFn& query)
	{
		if (instance.Graph && motion.Kind == AnimatorMotionKind::BlendTree)
		{
			const auto& trees = instance.Graph->BlendTrees;
			if (auto it = trees.find(motion.EntryId); it != trees.end())
				return {true, it->second.CycleSeconds, true};
			return {};
		}
		return query ? query(motion) : AnimatorMotionMetrics{};
	}


	namespace {

		constexpr double kBoundaryEpsilon = 1.0e-12;

		bool IsConditionModeValidForType(AnimatorParameterType type, AnimatorConditionMode mode)
		{
			switch (type)
			{
				case AnimatorParameterType::Bool:
				case AnimatorParameterType::Trigger:
					return mode == AnimatorConditionMode::If
						|| mode == AnimatorConditionMode::IfNot;
				case AnimatorParameterType::Int:
					return mode == AnimatorConditionMode::Greater
						|| mode == AnimatorConditionMode::Less
						|| mode == AnimatorConditionMode::Equals
						|| mode == AnimatorConditionMode::NotEqual;
				case AnimatorParameterType::Float:
					return mode == AnimatorConditionMode::Greater
						|| mode == AnimatorConditionMode::Less
						|| mode == AnimatorConditionMode::Equals
						|| mode == AnimatorConditionMode::NotEqual;
			}
			return false;
		}

		bool CompareNumber(float value, AnimatorConditionMode mode, float threshold)
		{
			switch (mode)
			{
				case AnimatorConditionMode::Greater: return value > threshold;
				case AnimatorConditionMode::Less: return value < threshold;
				case AnimatorConditionMode::Equals: return value == threshold;
				case AnimatorConditionMode::NotEqual: return value != threshold;
				default: return false;
			}
		}

		bool EvaluateConditions(const CompiledAnimatorGraph& graph,
			const AnimatorGraphInstance& instance,
			const CompiledAnimatorGraph::Transition& transition)
		{
			for (const CompiledAnimatorGraph::Condition& cond : transition.Conditions)
			{
				if (cond.ParameterIndex >= graph.Parameters.size()
					|| cond.ParameterIndex >= instance.Parameters.size())
					return false;
				const auto& def = graph.Parameters[cond.ParameterIndex];
				const auto& val = instance.Parameters[cond.ParameterIndex];
				bool matched = false;
				switch (def.Type)
				{
					case AnimatorParameterType::Bool:
					case AnimatorParameterType::Trigger:
						matched = cond.Mode == AnimatorConditionMode::If
							? val.BoolValue
							: (cond.Mode == AnimatorConditionMode::IfNot && !val.BoolValue);
						break;
					case AnimatorParameterType::Int:
						matched = CompareNumber(static_cast<float>(val.IntValue),
							cond.Mode, cond.Threshold);
						break;
					case AnimatorParameterType::Float:
						matched = CompareNumber(val.FloatValue, cond.Mode, cond.Threshold);
						break;
				}
				if (!matched)
					return false;
			}
			return true;
		}

		bool TransitionSourceMatches(const CompiledAnimatorGraph::Transition& transition,
			uint32_t currentStateIndex)
		{
			return transition.AnyState
				? (transition.DestinationStateIndex != currentStateIndex)
				: (transition.SourceStateIndex == currentStateIndex);
		}

		void ConsumeTransitionTriggers(const CompiledAnimatorGraph& graph,
			AnimatorGraphInstance& instance,
			const CompiledAnimatorGraph::Transition& transition)
		{
			for (const CompiledAnimatorGraph::Condition& cond : transition.Conditions)
			{
				if (cond.ParameterIndex < graph.Parameters.size()
					&& cond.ParameterIndex < instance.Parameters.size()
					&& graph.Parameters[cond.ParameterIndex].Type == AnimatorParameterType::Trigger)
				{
					instance.Parameters[cond.ParameterIndex].BoolValue = false;
				}
			}
		}

		bool EnterStateInternal(AnimatorGraphInstance& instance,
			uint32_t stateIndex, bool restart,
			AnimatorLoopOverride loopOverride,
			const AnimatorCore::MotionQueryFn& query,
			bool beginBlend, double blendDurationSeconds)
		{
			if (!instance.Graph || stateIndex >= instance.Graph->States.size())
			{
				instance.LastDiagnostic = "Target state index is out of range";
				return false;
			}
			const AnimatorMotionRef motion = AnimatorCore::ResolveStateMotion(instance, stateIndex);
			const AnimatorMotionMetrics metrics = QueryMotion(instance, motion, query);
			if (!metrics.Playable)
			{
				instance.LastDiagnostic = "Target state '" + instance.Graph->States[stateIndex].Name
					+ "' motion is not playable";
				return false;
			}

			if (!restart && instance.CurrentStateIndex == stateIndex && instance.ActiveMotion == motion)
			{
				instance.Initialized = true;
				instance.Playing = true;
				instance.Paused = false;
				instance.Stopped = false;
				return true;
			}

			if (beginBlend && blendDurationSeconds > 0.0
				&& instance.Graph->TargetKind == AnimatorTargetKind::Skeletal
				&& !instance.ActiveMotion.IsEmpty())
			{
				instance.TransitionActive = true;
				instance.TransitionSourceStateIndex = instance.CurrentStateIndex;
				instance.TransitionSourceMotion = instance.ActiveMotion;
				instance.TransitionSourceResolvedIndex = instance.ActiveResolvedIndex;
				instance.TransitionSourceClock = instance.Clock;
				instance.TransitionSourceLoop = instance.ActiveLoop;
				instance.TransitionSourceDuration = instance.ActiveDuration;
				instance.TransitionSourceSpeed = (instance.CurrentStateIndex < instance.Graph->States.size())
					? instance.Graph->States[instance.CurrentStateIndex].Speed : 1.0f;
				instance.TransitionBlendElapsed = 0.0;
				instance.TransitionBlendDuration = blendDurationSeconds;
			}
			else
			{
				instance.TransitionActive = false;
				instance.TransitionSourceStateIndex = CompiledAnimatorGraph::InvalidIndex;
				instance.TransitionSourceMotion = {};
				instance.TransitionSourceResolvedIndex = CompiledAnimatorGraph::InvalidIndex;
				instance.TransitionSourceClock = {};
				instance.TransitionBlendElapsed = 0.0;
				instance.TransitionBlendDuration = 0.0;
			}

			instance.CurrentStateIndex = stateIndex;
			instance.StateElapsedSeconds = 0.0;
			instance.ActiveMotion = motion;
			instance.ActiveResolvedIndex = metrics.ResolvedIndex;
			instance.ActiveDuration = std::max(0.0, metrics.DurationSeconds);
			instance.ActiveLoop = AnimatorCore::ResolveLoop(loopOverride, metrics.DefaultLoop);
			instance.Clock.CumulativeSeconds = 0.0;
			instance.Clock.LoopTime = 0.0;
			instance.Clock.LoopCount = 0;
			++instance.Clock.RestartEpoch;
			instance.Initialized = true;
			instance.Playing = true;
			instance.Paused = false;
			instance.Stopped = false;
			return true;
		}

		struct GraphCacheKeyHash
		{
			size_t operator()(const AnimatorGraphCache::Key& k) const noexcept
			{
				size_t h = std::hash<uint64_t>{}(k.ControllerHandle);
				h ^= std::hash<uint32_t>{}(k.SchemaVersion) + 0x9e3779b9u + (h << 6) + (h >> 2);
				h ^= std::hash<uint64_t>{}(k.ContentRevision) + 0x9e3779b9u + (h << 6) + (h >> 2);
				h ^= std::hash<uint64_t>{}(k.DependencyRevision) + 0x9e3779b9u + (h << 6) + (h >> 2);
				return h;
			}
		};

		std::mutex g_GraphCacheMutex;
		std::unordered_map<AnimatorGraphCache::Key, Ref<const CompiledAnimatorGraph>, GraphCacheKeyHash> g_GraphCache;

	}

	uint64_t MakeStableAnimatorId(std::string_view domain, std::string_view key)
	{
		uint64_t hash = 14695981039346656037ULL;
		auto feed = [&](std::string_view s)
		{
			for (unsigned char c : s)
			{
				hash ^= static_cast<uint64_t>(c);
				hash *= 1099511628211ULL;
			}
			hash ^= 0xffULL;
			hash *= 1099511628211ULL;
		};
		feed(domain);
		feed(key);
		return hash == 0 ? 1ULL : hash;
	}

	uint32_t CompiledAnimatorGraph::FindParameterByName(std::string_view name) const
	{
		const auto it = NameToParamIndex.find(std::string(name));
		return it != NameToParamIndex.end() ? it->second : InvalidIndex;
	}

	uint32_t CompiledAnimatorGraph::FindParameterById(uint64_t id) const
	{
		const auto it = IdToParamIndex.find(id);
		return it != IdToParamIndex.end() ? it->second : InvalidIndex;
	}

	uint32_t CompiledAnimatorGraph::FindStateByName(std::string_view name) const
	{
		const auto it = NameToStateIndex.find(std::string(name));
		return it != NameToStateIndex.end() ? it->second : InvalidIndex;
	}

	uint32_t CompiledAnimatorGraph::FindStateById(uint64_t id) const
	{
		const auto it = IdToStateIndex.find(id);
		return it != IdToStateIndex.end() ? it->second : InvalidIndex;
	}

	bool CompiledAnimatorGraph::Compile(const AnimatorGraphBuildInput& input,
		CompiledAnimatorGraph& outGraph, std::string& outError)
	{
		outError.clear();
		CompiledAnimatorGraph compiled;
		compiled.TargetKind = input.TargetKind;
		compiled.SchemaVersion = input.SchemaVersion;
		compiled.ContentRevision = input.ContentRevision;
		compiled.DependencyRevision = input.DependencyRevision;

		// 1. Parameters
		compiled.Parameters.reserve(input.Parameters.size());
		for (size_t i = 0; i < input.Parameters.size(); ++i)
		{
			const AnimatorParameter& src = input.Parameters[i];
			if (src.Name.empty())
			{
				outError = "Animator parameter at index " + std::to_string(i) + " has empty name";
				return false;
			}
			if (src.Type < AnimatorParameterType::Bool || src.Type > AnimatorParameterType::Trigger
				|| !std::isfinite(src.FloatValue))
			{
				outError = "Animator parameter '" + src.Name + "' has invalid type or non-finite value";
				return false;
			}
			if (compiled.NameToParamIndex.contains(src.Name))
			{
				outError = "Duplicate Animator parameter name '" + src.Name + "'";
				return false;
			}
			uint64_t id = src.Id != 0 ? src.Id : MakeStableAnimatorId("param", src.Name);
			while (compiled.IdToParamIndex.contains(id))
				++id;
			const uint32_t idx = static_cast<uint32_t>(compiled.Parameters.size());
			compiled.Parameters.push_back({
				id, src.Name, src.Type, src.BoolValue, src.IntValue, src.FloatValue
			});
			compiled.NameToParamIndex.emplace(src.Name, idx);
			compiled.IdToParamIndex.emplace(id, idx);
		}

		for (const auto& tree : input.BlendTrees)
		{
			const auto index = compiled.FindParameterById(tree.ParameterXId);
			const auto y = compiled.FindParameterById(tree.ParameterYId);
			if (input.TargetKind != AnimatorTargetKind::Skeletal || !tree.Id ||
				index == InvalidIndex || compiled.Parameters[index].Type != AnimatorParameterType::Float ||
				(tree.ParameterYId && (y==InvalidIndex || index==y || compiled.Parameters[y].Type!=AnimatorParameterType::Float)) ||
				!std::isfinite(tree.CycleSeconds) || tree.CycleSeconds <= 0 ||
				tree.Children.size() < 2 || tree.Children.size() > 32 ||
				!compiled.BlendTrees.emplace(tree.Id, tree).second)
			{
				outError = "Invalid Blend Tree or Float parameter " + std::to_string(tree.Id);
				return false;
			}
			float previous = -std::numeric_limits<float>::infinity();
			std::unordered_map<uint64_t,bool> ids;
			for (const auto& c : tree.Children)
			{
				if (!c.Id || !ids.emplace(c.Id,true).second || !std::isfinite(c.Threshold) ||
					(!tree.ParameterYId && c.Threshold <= previous) || !std::isfinite(c.Y) ||
					(tree.ParameterYId && std::any_of(tree.Children.data(),&c,[&](const auto& other){
						return c.Threshold==other.Threshold && c.Y==other.Y;
					})) || !(c.PhaseOffset >= 0 && c.PhaseOffset < 1) ||
					(int(bool(uint64_t(c.ClipHandle))) + int(!c.ClipName.empty()) + int(c.TreeId!=0) != 1))
				{
					outError = "Invalid Blend Tree child " + std::to_string(c.Id) + " (clip, threshold or phase)";
					return false;
				}
				previous = c.Threshold;
			}
		}

		// Bound the *expanded* graph too. A small acyclic DAG can repeat a subtree exponentially.
		for (auto& [id,tree] : compiled.BlendTrees)
		{
			int remaining=256;
			auto check=[&](auto&& self,uint64_t key,int depth)->bool {
				auto it=compiled.BlendTrees.find(key);
				if (it==compiled.BlendTrees.end() || depth>8) return false;
				for (auto& child : it->second.Children)
					if (--remaining<0 || (child.TreeId && !self(self,child.TreeId,depth+1))) return false;
				return true;
			};
			if (!check(check,id,1))
			{
				outError="Missing or cyclic nested tree, or exceeded 8 levels / 256 children in tree "+std::to_string(id);
				return false;
			}
		}

		if (!input.PoseNodes.empty())
		{
			if (input.TargetKind != AnimatorTargetKind::Skeletal || input.PoseNodes.size() > 256)
			{ outError = "Pose graph requires a skeletal target and at most 256 nodes"; return false; }
			std::unordered_map<uint64_t, const PoseNode*> nodes;
			std::unordered_map<std::string, uint64_t> slots;
			uint64_t output = 0;
			for (const auto& n : input.PoseNodes)
			{
				auto fail = [&](const char* what) {
					outError = "Pose node " + std::to_string(n.Id) + ": " + what;
					return false;
				};
				if (!n.Id || !nodes.emplace(n.Id, &n).second) return fail("missing or duplicate ID");
				if (PoseInputs(n.Op) < 0) return fail("unknown operation");
				if ((!n.AvatarMask.empty() || !n.WeightCurve.empty()) &&
					n.Op != PoseOp::LayerMask && n.Op != PoseOp::Additive) return fail("expected a layer");
				if (n.AvatarMask.size() > 512 || n.WeightCurve.size() > 1024) return fail("layer too large");
				std::unordered_set<std::string> bones;
				for (const auto& b : n.AvatarMask)
					if (b.Bone.empty() || !bones.insert(b.Bone).second || !(b.Weight >= 0 && b.Weight <= 1))
						return fail("invalid or duplicate mask bone");
				float last = -1;
				for (const auto& k : n.WeightCurve)
				{
					if (!(k.Phase >= 0 && k.Phase <= 1 && k.Phase > last && k.Weight >= 0 && k.Weight <= 1)
						|| int(k.Interpolation) < 0 || int(k.Interpolation) > 2) return fail("invalid layer key");
					last = k.Phase;
				}
				if (n.Op == PoseOp::Slot && (n.SlotKey.empty() || n.Parameter ||
					!slots.emplace(n.SlotKey, n.Id).second)) return fail("missing, parameterized or duplicate slot");
				if (n.Op == PoseOp::Output)
				{
					if (output) return fail("multiple outputs");
					output = n.Id;
				}
				if ((PoseInputs(n.Op) >= 1) != bool(n.A) ||
					(PoseInputs(n.Op) == 2) != bool(n.B)) return fail("invalid pose ports");
				if (n.Op == PoseOp::BlendTree && !compiled.BlendTrees.contains(n.Tree)) return fail("missing blend tree");
				if (n.Op == PoseOp::Clip && !uint64_t(n.Asset) && n.Clip.empty()) return fail("missing clip");
				if (n.Parameter)
				{
					auto i = compiled.FindParameterById(n.Parameter);
					if (i >= compiled.Parameters.size() || compiled.Parameters[i].Type !=
						(n.Op == PoseOp::OneShot ? AnimatorParameterType::Bool : AnimatorParameterType::Float))
						return fail("parameter port has wrong type");
				}
				if (n.Op >= PoseOp::AimIK && n.Op <= PoseOp::FootPlacement &&
					(n.Bone.empty() || (n.Op != PoseOp::AimIK && (n.Middle.empty() || n.Tip.empty()))))
					return fail("incomplete IK chain");
				auto finite = [](glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
				if (!(n.Weight >= 0 && n.Weight <= 1 && n.Speed >= 0 && n.Speed <= 100 &&
					n.Yaw >= 0 && n.Yaw <= 3.142f && n.Pitch >= 0 && n.Pitch <= 1.571f &&
					std::isfinite(n.Sole) && std::isfinite(n.ReferenceTime) &&
					finite(n.Point) && finite(n.Pole) && finite(n.Axis))) return fail("invalid settings");
				if (n.A) ++compiled.PoseUses[n.A];
				if (n.B) ++compiled.PoseUses[n.B];
			}
			std::unordered_map<uint64_t,int> color;
			auto visit = [&](auto&& self, uint64_t id) -> bool {
				if (!id || color[id] == 2) return true;
				if (!nodes.contains(id) || color[id] == 1)
				{ outError = "Missing or cyclic pose input " + std::to_string(id); return false; }
				color[id] = 1;
				const auto& n = *nodes.at(id);
				if (!self(self, n.A) || !self(self, n.B)) return false;
				if (n.Op == PoseOp::OneShot || (n.Op == PoseOp::Additive && n.ReferenceTime >= 0))
				{
					auto source = nodes.at(n.B)->Op;
					if (source != PoseOp::Clip && source != PoseOp::BlendTree)
					{
						outError = "Pose node " + std::to_string(id) + ": timed input B requires a clip or blend tree";
						return false;
					}
				}
				color[id] = 2;
				compiled.PoseProgram.push_back(n);
				return true;
			};
			if (!visit(visit, output)) return false;
			if (!output || compiled.PoseProgram.size() != nodes.size())
			{ outError = "Every pose node must reach one output"; return false; }
		}

		// Pre-index BlendTrees and PoseProgram into contiguous arrays so runtime
		// evaluation requires zero hash-map lookups or per-node ID searches.
		compiled.BlendTreeList.reserve(compiled.BlendTrees.size());
		compiled.CompiledBlendTrees.reserve(compiled.BlendTrees.size());
		for (const auto& [treeId, tree] : compiled.BlendTrees)
		{
			const uint32_t idx = static_cast<uint32_t>(compiled.BlendTreeList.size());
			compiled.IdToBlendTreeIndex.emplace(treeId, idx);
			compiled.BlendTreeList.push_back(tree);
		}
		for (const auto& tree : compiled.BlendTreeList)
		{
			CompiledBlendTree cbt;
			cbt.Id = tree.Id;
			cbt.ParamXIndex = tree.ParameterXId ? compiled.FindParameterById(tree.ParameterXId) : InvalidIndex;
			cbt.ParamYIndex = tree.ParameterYId ? compiled.FindParameterById(tree.ParameterYId) : InvalidIndex;
			cbt.ChildTreeIndex.fill(-1);
			for (size_t ci = 0; ci < tree.Children.size() && ci < 32; ++ci)
			{
				if (tree.Children[ci].TreeId)
				{
					auto it = compiled.IdToBlendTreeIndex.find(tree.Children[ci].TreeId);
					if (it != compiled.IdToBlendTreeIndex.end())
						cbt.ChildTreeIndex[ci] = static_cast<int32_t>(it->second);
				}
			}
			compiled.CompiledBlendTrees.push_back(cbt);
		}
		if (!compiled.PoseProgram.empty())
		{
			std::unordered_map<uint64_t, int32_t> idToIndex;
			idToIndex.reserve(compiled.PoseProgram.size());
			for (size_t i = 0; i < compiled.PoseProgram.size(); ++i)
				idToIndex.emplace(compiled.PoseProgram[i].Id, static_cast<int32_t>(i));

			compiled.CompiledPoseProgram.resize(compiled.PoseProgram.size());
			for (size_t i = 0; i < compiled.PoseProgram.size(); ++i)
			{
				const auto& n = compiled.PoseProgram[i];
				auto& cn = compiled.CompiledPoseProgram[i];
				if (n.A) cn.InputA = idToIndex.at(n.A);
				if (n.B) cn.InputB = idToIndex.at(n.B);
				if (n.Tree)
				{
					auto it = compiled.IdToBlendTreeIndex.find(n.Tree);
					if (it != compiled.IdToBlendTreeIndex.end())
						cn.TreeIndex = static_cast<int32_t>(it->second);
				}
				if (n.Parameter) cn.ParameterIndex = compiled.FindParameterById(n.Parameter);
				auto useIt = compiled.PoseUses.find(n.Id);
				cn.StaticUses = (useIt != compiled.PoseUses.end()) ? useIt->second : 0u;
				cn.IsTimedSource = (n.Op == PoseOp::Clip || n.Op == PoseOp::BlendTree);
				if (n.Op == PoseOp::FootPlacement) compiled.HasFootPlacement = true;
				if (n.Target != 0) compiled.HasSceneTargets = true;
			}
			for (size_t i = 0; i < compiled.PoseProgram.size(); ++i)
			{
				const auto& n = compiled.PoseProgram[i];
				if (n.Op != PoseOp::FootPlacement) continue;
				for (size_t j = 0; j < compiled.PoseProgram.size(); ++j)
				{
					const auto& other = compiled.PoseProgram[j];
					if (other.Op == PoseOp::FootPlacement && other.A == n.Id)
					{
						compiled.CompiledPoseProgram[i].FootPartnerIndex = static_cast<int32_t>(j);
						break;
					}
				}
			}
		}

		// 2. States
		compiled.States.reserve(input.States.size());
		for (size_t i = 0; i < input.States.size(); ++i)
		{
			const AnimatorState& src = input.States[i];
			if (src.Name.empty())
			{
				outError = "Animator state at index " + std::to_string(i) + " has empty name";
				return false;
			}
			if (!std::isfinite(src.Speed) || src.Speed <= 0.0f)
			{
				outError = "Animator state '" + src.Name + "' must have finite positive speed";
				return false;
			}
			if (compiled.NameToStateIndex.contains(src.Name))
			{
				outError = "Duplicate Animator state name '" + src.Name + "'";
				return false;
			}
			uint64_t id = src.Id != 0 ? src.Id : MakeStableAnimatorId("state", src.Name);
			while (compiled.IdToStateIndex.contains(id))
				++id;

			AnimatorMotionRef motion = src.Motion;
			if (motion.IsEmpty() && !src.Clip.empty())
			{
				motion.Kind = (input.TargetKind == AnimatorTargetKind::Sprite)
					? AnimatorMotionKind::EmbeddedSpriteClip
					: AnimatorMotionKind::SkeletalClipName;
				motion.Name = src.Clip;
			}
			// Verify motion kind matches TargetKind when non-empty
			if (!motion.IsEmpty())
			{
				if (input.TargetKind == AnimatorTargetKind::Sprite
					&& motion.Kind != AnimatorMotionKind::SpriteClipAsset
					&& motion.Kind != AnimatorMotionKind::EmbeddedSpriteClip)
				{
					outError = "Sprite Animator state '" + src.Name + "' cannot reference a Skeletal motion";
					return false;
				}
				if (input.TargetKind == AnimatorTargetKind::Skeletal
					&& motion.Kind != AnimatorMotionKind::SkeletalClipAsset
					&& motion.Kind != AnimatorMotionKind::SkeletalClipName
					&& !(motion.Kind == AnimatorMotionKind::BlendTree && compiled.BlendTrees.contains(motion.EntryId)))
				{
					outError = "Skeletal Animator state '" + src.Name + "' cannot reference a Sprite motion";
					return false;
				}
			}

			const uint32_t idx = static_cast<uint32_t>(compiled.States.size());
			compiled.States.push_back({ id, src.Name, std::move(motion), src.Speed });
			compiled.NameToStateIndex.emplace(src.Name, idx);
			compiled.IdToStateIndex.emplace(id, idx);
		}

		for (const auto& node : compiled.PoseProgram)
			if (node.EntryState && (node.Op!=PoseOp::StateMachine ||
				compiled.FindStateById(node.EntryState)==InvalidIndex))
			{
				outError="Invalid layer entry state on node "+std::to_string(node.Id);
				return false;
			}

		if (!compiled.States.empty())
		{
			if (input.InitialStateId != 0)
			{
				compiled.InitialStateIndex = compiled.FindStateById(input.InitialStateId);
				if (compiled.InitialStateIndex == InvalidIndex)
				{
					outError = "Animator InitialStateId does not match any state";
					return false;
				}
			}
			else if (!input.InitialStateName.empty())
			{
				compiled.InitialStateIndex = compiled.FindStateByName(input.InitialStateName);
				if (compiled.InitialStateIndex == InvalidIndex)
				{
					outError = "Animator InitialState '" + input.InitialStateName + "' does not exist";
					return false;
				}
			}
			else
			{
				compiled.InitialStateIndex = 0;
			}
		}

		// 3. Transitions
		compiled.Transitions.reserve(input.Transitions.size());
		for (size_t i = 0; i < input.Transitions.size(); ++i)
		{
			const AnimatorTransition& src = input.Transitions[i];
			if (!std::isfinite(src.ExitTime))
			{
				outError = "Animator transition at index " + std::to_string(i) + " has non-finite ExitTime";
				return false;
			}
			if (!std::isfinite(src.DurationSeconds) || src.DurationSeconds < 0.0f)
			{
				outError = "Animator transition at index " + std::to_string(i) + " has invalid DurationSeconds";
				return false;
			}
			if (input.TargetKind == AnimatorTargetKind::Sprite && src.DurationSeconds > 0.0f)
			{
				outError = "Sprite Animator transition at index " + std::to_string(i)
					+ " cannot use non-zero DurationSeconds (" + std::to_string(src.DurationSeconds) + ")";
				return false;
			}

			uint32_t sourceIdx = InvalidIndex;
			if (!src.AnyState)
			{
				sourceIdx = src.SourceStateId != 0
					? compiled.FindStateById(src.SourceStateId)
					: compiled.FindStateByName(src.FromState);
				if (sourceIdx == InvalidIndex)
					continue; // Ignore dangling transitions gracefully for embedded authoring snapshots
			}
			const uint32_t destIdx = src.DestinationStateId != 0
				? compiled.FindStateById(src.DestinationStateId)
				: compiled.FindStateByName(src.ToState);
			if (destIdx == InvalidIndex)
				continue;

			Transition tr;
			tr.Id = src.Id != 0
				? src.Id
				: MakeStableAnimatorId("transition", std::to_string(i) + ":" + src.FromState + "->" + src.ToState);
			tr.AnyState = src.AnyState;
			tr.SourceStateIndex = sourceIdx;
			tr.DestinationStateIndex = destIdx;
			tr.ExitTime = src.ExitTime;
			tr.DurationSeconds = src.DurationSeconds;
			tr.Order = src.Order;
			tr.OriginalIndex = static_cast<uint32_t>(i);
			tr.Conditions.reserve(src.Conditions.size());

			bool conditionsValid = true;
			for (const AnimatorCondition& c : src.Conditions)
			{
				const uint32_t paramIdx = c.ParameterId != 0
					? compiled.FindParameterById(c.ParameterId)
					: compiled.FindParameterByName(c.Parameter);
				if (paramIdx == InvalidIndex)
				{
					conditionsValid = false;
					break;
				}
				if (!IsConditionModeValidForType(compiled.Parameters[paramIdx].Type, c.Mode)
					|| !std::isfinite(c.Threshold))
				{
					conditionsValid = false;
					break;
				}
				tr.Conditions.push_back({ paramIdx, c.Mode, c.Threshold });
			}
			if (!conditionsValid)
				continue;

			compiled.Transitions.push_back(std::move(tr));
		}

		// Stable sort by explicit Order, preserving original declaration order on ties.
		std::stable_sort(compiled.Transitions.begin(), compiled.Transitions.end(),
			[](const Transition& a, const Transition& b)
			{
				return a.Order != b.Order ? a.Order < b.Order : a.OriginalIndex < b.OriginalIndex;
			});

		outGraph = std::move(compiled);
		return true;
	}

	bool AnimatorCore::ResolveLoop(AnimatorLoopOverride loopOverride, bool motionDefaultLoop)
	{
		switch (loopOverride)
		{
			case AnimatorLoopOverride::Loop: return true;
			case AnimatorLoopOverride::Once: return false;
			case AnimatorLoopOverride::Inherit:
			default: return motionDefaultLoop;
		}
	}

	AnimatorMotionRef AnimatorCore::ResolveStateMotion(const AnimatorGraphInstance& instance,
		uint32_t stateIndex)
	{
		if (!instance.Graph || stateIndex >= instance.Graph->States.size())
			return {};
		const auto& state = instance.Graph->States[stateIndex];
		for (const auto& ov : instance.ClipOverrides)
		{
			if ((ov.StateId != 0 && ov.StateId == state.Id)
				|| (!ov.StateName.empty() && ov.StateName == state.Name))
			{
				if (!ov.Motion.IsEmpty())
					return ov.Motion;
			}
		}
		return state.Motion;
	}

	void AnimatorCore::Reset(AnimatorGraphInstance& instance)
	{
		instance.Clock = {};
		instance.CurrentStateIndex = CompiledAnimatorGraph::InvalidIndex;
		instance.StateElapsedSeconds = 0.0;
		instance.ActiveMotion = {};
		instance.ActiveResolvedIndex = CompiledAnimatorGraph::InvalidIndex;
		instance.ActiveLoop = true;
		instance.ActiveDuration = 0.0;
		instance.Initialized = false;
		instance.Playing = false;
		instance.Paused = false;
		instance.Stopped = false;
		instance.TransitionActive = false;
		instance.TransitionSourceStateIndex = CompiledAnimatorGraph::InvalidIndex;
		instance.TransitionSourceMotion = {};
		instance.TransitionSourceResolvedIndex = CompiledAnimatorGraph::InvalidIndex;
		instance.TransitionSourceClock = {};
		instance.TransitionSourceLoop = true;
		instance.TransitionSourceDuration = 0.0;
		instance.TransitionSourceSpeed = 1.0f;
		instance.TransitionBlendElapsed = 0.0;
		instance.TransitionBlendDuration = 0.0;
		instance.LastTickTransitionCount = 0;
		instance.TransitionLoopLimitHit = false;
		instance.LastDiagnostic.clear();
		if (instance.Graph)
		{
			instance.Parameters.resize(instance.Graph->Parameters.size());
			for (size_t i = 0; i < instance.Graph->Parameters.size(); ++i)
			{
				const auto& def = instance.Graph->Parameters[i];
				instance.Parameters[i] = {
					def.Type == AnimatorParameterType::Trigger ? false : def.DefaultBool,
					def.DefaultInt,
					def.DefaultFloat
				};
			}
		}
		else
		{
			instance.Parameters.clear();
		}
	}

	void AnimatorCore::BindGraph(AnimatorGraphInstance& instance,
		Ref<const CompiledAnimatorGraph> graph)
	{
		instance.Graph = std::move(graph);
		Reset(instance);
	}

	void AnimatorCore::ReconcileGraph(AnimatorGraphInstance& instance,
		Ref<const CompiledAnimatorGraph> newGraph,
		AnimatorLoopOverride loopOverride,
		const MotionQueryFn& query)
	{
		if (!newGraph)
		{
			instance.Graph.reset();
			Reset(instance);
			return;
		}
		if (!instance.Graph || !instance.Initialized
			|| instance.Graph->TargetKind != newGraph->TargetKind)
		{
			BindGraph(instance, std::move(newGraph));
			return;
		}

		// Preserve parameters by (ParameterId, Type)
		std::vector<AnimatorGraphInstance::ParameterValue> newParams(newGraph->Parameters.size());
		for (size_t i = 0; i < newGraph->Parameters.size(); ++i)
		{
			const auto& def = newGraph->Parameters[i];
			newParams[i] = {
				def.Type == AnimatorParameterType::Trigger ? false : def.DefaultBool,
				def.DefaultInt,
				def.DefaultFloat
			};
			const uint32_t oldIdx = instance.Graph->FindParameterById(def.Id);
			if (oldIdx != CompiledAnimatorGraph::InvalidIndex
				&& oldIdx < instance.Parameters.size()
				&& instance.Graph->Parameters[oldIdx].Type == def.Type)
			{
				newParams[i] = instance.Parameters[oldIdx];
			}
		}

		const uint64_t prevStateId = CurrentStateId(instance);
		const double prevCumulative = instance.Clock.CumulativeSeconds;
		const double prevStateElapsed = instance.StateElapsedSeconds;
		const uint64_t prevEpoch = instance.Clock.RestartEpoch;
		const bool wasPlaying = instance.Playing;
		const bool wasPaused = instance.Paused;
		const bool wasStopped = instance.Stopped;

		instance.Graph = std::move(newGraph);
		instance.Parameters = std::move(newParams);
		instance.TransitionActive = false;
		instance.TransitionBlendElapsed = 0.0;
		instance.TransitionBlendDuration = 0.0;

		const uint32_t mappedState = prevStateId != 0
			? instance.Graph->FindStateById(prevStateId)
			: CompiledAnimatorGraph::InvalidIndex;
		if (mappedState != CompiledAnimatorGraph::InvalidIndex)
		{
			const AnimatorMotionRef motion = ResolveStateMotion(instance, mappedState);
			const AnimatorMotionMetrics metrics = QueryMotion(instance, motion, query);
			if (metrics.Playable)
			{
				instance.CurrentStateIndex = mappedState;
				instance.ActiveMotion = motion;
				instance.ActiveResolvedIndex = metrics.ResolvedIndex;
				instance.ActiveDuration = std::max(0.0, metrics.DurationSeconds);
				instance.ActiveLoop = ResolveLoop(loopOverride, metrics.DefaultLoop);
				instance.StateElapsedSeconds = prevStateElapsed;
				instance.Clock.CumulativeSeconds = prevCumulative;
				instance.Clock.RestartEpoch = prevEpoch;
				if (instance.ActiveDuration > 0.0)
				{
					if (instance.ActiveLoop)
					{
						instance.Clock.LoopCount = static_cast<uint64_t>(
							std::floor(prevCumulative / instance.ActiveDuration));
						instance.Clock.LoopTime = std::fmod(prevCumulative, instance.ActiveDuration);
					}
					else
					{
						instance.Clock.LoopCount = 0;
						instance.Clock.LoopTime = std::clamp(prevCumulative, 0.0, instance.ActiveDuration);
					}
				}
				else
				{
					instance.Clock.LoopTime = 0.0;
					instance.Clock.LoopCount = 0;
				}
				instance.Playing = wasPlaying;
				instance.Paused = wasPaused;
				instance.Stopped = wasStopped;
				return;
			}
		}

		// Fallback: current state deleted or incompatible -> jump to new InitialState and report diagnostic.
		instance.LastDiagnostic = "Hot-reload fallback: previous state removed or incompatible; reset to InitialState";
		if (instance.Graph->InitialStateIndex != CompiledAnimatorGraph::InvalidIndex)
		{
			(void)EnterStateInternal(instance, instance.Graph->InitialStateIndex,
				true, loopOverride, query, false, 0.0);
			instance.Playing = wasPlaying;
			instance.Paused = wasPaused;
			instance.Stopped = wasStopped;
		}
		else
		{
			instance.CurrentStateIndex = CompiledAnimatorGraph::InvalidIndex;
			instance.Playing = false;
		}
	}

	void AnimatorCore::Initialize(AnimatorGraphInstance& instance,
		bool enabled, bool playOnStart,
		const AnimatorMotionRef& defaultMotion,
		AnimatorLoopOverride loopOverride,
		const MotionQueryFn& query)
	{
		Reset(instance);
		if (!enabled)
			return;
		instance.Initialized = true;
		if (!playOnStart)
			return;
		if (instance.Graph && !instance.Graph->States.empty())
		{
			if (instance.Graph->InitialStateIndex != CompiledAnimatorGraph::InvalidIndex)
				(void)EnterStateInternal(instance, instance.Graph->InitialStateIndex,
					true, loopOverride, query, false, 0.0);
			return;
		}
		if (!defaultMotion.IsEmpty())
			(void)PlayMotion(instance, defaultMotion, true, loopOverride, query);
	}

	bool AnimatorCore::PlayState(AnimatorGraphInstance& instance,
		std::string_view stateName, bool restart,
		AnimatorLoopOverride loopOverride,
		const MotionQueryFn& query)
	{
		if (!instance.Graph)
		{
			instance.LastDiagnostic = "Cannot PlayState without a bound Animator graph";
			return false;
		}
		const uint32_t idx = instance.Graph->FindStateByName(stateName);
		if (idx == CompiledAnimatorGraph::InvalidIndex)
		{
			instance.LastDiagnostic = "Animator state '" + std::string(stateName) + "' not found";
			return false;
		}
		return EnterStateInternal(instance, idx, restart, loopOverride, query, false, 0.0);
	}

	bool AnimatorCore::TickLayer(AnimatorGraphInstance& layer, const AnimatorGraphInstance& base,
		uint64_t entry, double delta, float speed, AnimatorLoopOverride loop, const MotionQueryFn& query)
	{
		if (!entry || !base.Graph || !base.Initialized) return false;
		if (layer.Graph!=base.Graph) BindGraph(layer,base.Graph);
		// Take the parameter snapshot before the base consumes trigger values.
		layer.Parameters=base.Parameters;
		layer.ClipOverrides=base.ClipOverrides;
		if (base.Stopped) { layer.Initialized=false; return false; }
		const bool starting=!layer.Initialized;
		if (starting && !PlayStateById(layer,entry,true,loop,query)) return false;
		if (!base.Playing || base.Paused || delta<=0) return starting;
		return Tick(layer,delta,speed,loop,query) || starting;
	}

	bool AnimatorCore::PlayStateById(AnimatorGraphInstance& instance,
		uint64_t stateId, bool restart,
		AnimatorLoopOverride loopOverride,
		const MotionQueryFn& query)
	{
		if (!instance.Graph)
		{
			instance.LastDiagnostic = "Cannot PlayStateById without a bound Animator graph";
			return false;
		}
		const uint32_t idx = instance.Graph->FindStateById(stateId);
		if (idx == CompiledAnimatorGraph::InvalidIndex)
		{
			instance.LastDiagnostic = "Animator state ID not found";
			return false;
		}
		return EnterStateInternal(instance, idx, restart, loopOverride, query, false, 0.0);
	}

	bool AnimatorCore::PlayMotion(AnimatorGraphInstance& instance,
		const AnimatorMotionRef& motion, bool restart,
		AnimatorLoopOverride loopOverride,
		const MotionQueryFn& query)
	{
		const AnimatorMotionMetrics metrics = QueryMotion(instance, motion, query);
		if (!metrics.Playable)
		{
			instance.LastDiagnostic = "Direct motion is not playable";
			return false;
		}
		instance.CurrentStateIndex = CompiledAnimatorGraph::InvalidIndex;
		instance.StateElapsedSeconds = 0.0;
		instance.TransitionActive = false;
		instance.TransitionBlendElapsed = 0.0;
		instance.TransitionBlendDuration = 0.0;

		if (!restart && instance.ActiveMotion == motion && instance.ActiveResolvedIndex == metrics.ResolvedIndex)
		{
			instance.Initialized = true;
			instance.Playing = true;
			instance.Paused = false;
			instance.Stopped = false;
			return true;
		}
		instance.ActiveMotion = motion;
		instance.ActiveResolvedIndex = metrics.ResolvedIndex;
		instance.ActiveDuration = std::max(0.0, metrics.DurationSeconds);
		instance.ActiveLoop = ResolveLoop(loopOverride, metrics.DefaultLoop);
		instance.Clock.CumulativeSeconds = 0.0;
		instance.Clock.LoopTime = 0.0;
		instance.Clock.LoopCount = 0;
		++instance.Clock.RestartEpoch;
		instance.Initialized = true;
		instance.Playing = true;
		instance.Paused = false;
		instance.Stopped = false;
		return true;
	}

	void AnimatorCore::Pause(AnimatorGraphInstance& instance)
	{
		if (instance.Playing)
			instance.Paused = true;
	}

	void AnimatorCore::Resume(AnimatorGraphInstance& instance)
	{
		if (!instance.Stopped)
			instance.Paused = false;
	}

	void AnimatorCore::Stop(AnimatorGraphInstance& instance)
	{
		instance.Playing = false;
		instance.Paused = false;
		instance.Stopped = true;
	}

	bool AnimatorCore::Restart(AnimatorGraphInstance& instance,
		const AnimatorMotionRef& defaultMotion,
		AnimatorLoopOverride loopOverride,
		const MotionQueryFn& query)
	{
		const uint64_t nextEpoch = instance.Clock.RestartEpoch + 1;
		Reset(instance);
		instance.Clock.RestartEpoch = nextEpoch;
		instance.Initialized = true;
		if (instance.Graph && !instance.Graph->States.empty()
			&& instance.Graph->InitialStateIndex != CompiledAnimatorGraph::InvalidIndex)
		{
			return EnterStateInternal(instance, instance.Graph->InitialStateIndex,
				true, loopOverride, query, false, 0.0);
		}
		if (!defaultMotion.IsEmpty())
			return PlayMotion(instance, defaultMotion, true, loopOverride, query);
		return false;
	}

	bool AnimatorCore::SetBool(AnimatorGraphInstance& instance, std::string_view name, bool value)
	{
		if (!instance.Graph) { instance.LastDiagnostic = "No bound graph"; return false; }
		const uint32_t idx = instance.Graph->FindParameterByName(name);
		if (idx == CompiledAnimatorGraph::InvalidIndex)
		{
			instance.LastDiagnostic = "Parameter '" + std::string(name) + "' does not exist";
			return false;
		}
		if (instance.Graph->Parameters[idx].Type != AnimatorParameterType::Bool)
		{
			instance.LastDiagnostic = "Parameter '" + std::string(name) + "' is not a Bool";
			return false;
		}
		if (idx < instance.Parameters.size())
			instance.Parameters[idx].BoolValue = value;
		return true;
	}

	bool AnimatorCore::SetInt(AnimatorGraphInstance& instance, std::string_view name, int32_t value)
	{
		if (!instance.Graph) { instance.LastDiagnostic = "No bound graph"; return false; }
		const uint32_t idx = instance.Graph->FindParameterByName(name);
		if (idx == CompiledAnimatorGraph::InvalidIndex)
		{
			instance.LastDiagnostic = "Parameter '" + std::string(name) + "' does not exist";
			return false;
		}
		if (instance.Graph->Parameters[idx].Type != AnimatorParameterType::Int)
		{
			instance.LastDiagnostic = "Parameter '" + std::string(name) + "' is not an Int";
			return false;
		}
		if (idx < instance.Parameters.size())
			instance.Parameters[idx].IntValue = value;
		return true;
	}

	bool AnimatorCore::SetFloat(AnimatorGraphInstance& instance, std::string_view name, float value)
	{
		if (!instance.Graph) { instance.LastDiagnostic = "No bound graph"; return false; }
		if (!std::isfinite(value))
		{
			instance.LastDiagnostic = "Float parameter value must be finite";
			return false;
		}
		const uint32_t idx = instance.Graph->FindParameterByName(name);
		if (idx == CompiledAnimatorGraph::InvalidIndex)
		{
			instance.LastDiagnostic = "Parameter '" + std::string(name) + "' does not exist";
			return false;
		}
		if (instance.Graph->Parameters[idx].Type != AnimatorParameterType::Float)
		{
			instance.LastDiagnostic = "Parameter '" + std::string(name) + "' is not a Float";
			return false;
		}
		if (idx < instance.Parameters.size())
			instance.Parameters[idx].FloatValue = value;
		return true;
	}

	bool AnimatorCore::SetTrigger(AnimatorGraphInstance& instance, std::string_view name)
	{
		if (!instance.Graph) { instance.LastDiagnostic = "No bound graph"; return false; }
		const uint32_t idx = instance.Graph->FindParameterByName(name);
		if (idx == CompiledAnimatorGraph::InvalidIndex)
		{
			instance.LastDiagnostic = "Trigger '" + std::string(name) + "' does not exist";
			return false;
		}
		if (instance.Graph->Parameters[idx].Type != AnimatorParameterType::Trigger)
		{
			instance.LastDiagnostic = "Parameter '" + std::string(name) + "' is not a Trigger";
			return false;
		}
		if (idx < instance.Parameters.size())
			instance.Parameters[idx].BoolValue = true;
		return true;
	}

	bool AnimatorCore::ResetTrigger(AnimatorGraphInstance& instance, std::string_view name)
	{
		if (!instance.Graph) { instance.LastDiagnostic = "No bound graph"; return false; }
		const uint32_t idx = instance.Graph->FindParameterByName(name);
		if (idx == CompiledAnimatorGraph::InvalidIndex)
		{
			instance.LastDiagnostic = "Trigger '" + std::string(name) + "' does not exist";
			return false;
		}
		if (instance.Graph->Parameters[idx].Type != AnimatorParameterType::Trigger)
		{
			instance.LastDiagnostic = "Parameter '" + std::string(name) + "' is not a Trigger";
			return false;
		}
		if (idx < instance.Parameters.size())
			instance.Parameters[idx].BoolValue = false;
		return true;
	}

	bool AnimatorCore::GetBool(const AnimatorGraphInstance& instance, std::string_view name, bool& outValue)
	{
		if (!instance.Graph) return false;
		const uint32_t idx = instance.Graph->FindParameterByName(name);
		if (idx == CompiledAnimatorGraph::InvalidIndex || idx >= instance.Parameters.size()) return false;
		if (instance.Graph->Parameters[idx].Type != AnimatorParameterType::Bool
			&& instance.Graph->Parameters[idx].Type != AnimatorParameterType::Trigger)
			return false;
		outValue = instance.Parameters[idx].BoolValue;
		return true;
	}

	bool AnimatorCore::GetInt(const AnimatorGraphInstance& instance, std::string_view name, int32_t& outValue)
	{
		if (!instance.Graph) return false;
		const uint32_t idx = instance.Graph->FindParameterByName(name);
		if (idx == CompiledAnimatorGraph::InvalidIndex || idx >= instance.Parameters.size()) return false;
		if (instance.Graph->Parameters[idx].Type != AnimatorParameterType::Int) return false;
		outValue = instance.Parameters[idx].IntValue;
		return true;
	}

	bool AnimatorCore::GetFloat(const AnimatorGraphInstance& instance, std::string_view name, float& outValue)
	{
		if (!instance.Graph) return false;
		const uint32_t idx = instance.Graph->FindParameterByName(name);
		if (idx == CompiledAnimatorGraph::InvalidIndex || idx >= instance.Parameters.size()) return false;
		if (instance.Graph->Parameters[idx].Type != AnimatorParameterType::Float) return false;
		outValue = instance.Parameters[idx].FloatValue;
		return true;
	}

	bool AnimatorCore::SetClipOverride(AnimatorGraphInstance& instance,
		uint64_t stateId, std::string_view stateName, const AnimatorMotionRef& motion)
	{
		if ((stateId == 0 && stateName.empty()) || motion.IsEmpty())
			return false;
		for (auto& ov : instance.ClipOverrides)
		{
			if ((stateId != 0 && ov.StateId == stateId)
				|| (!stateName.empty() && ov.StateName == stateName))
			{
				ov.Motion = motion;
				return true;
			}
		}
		instance.ClipOverrides.push_back({ stateId, std::string(stateName), motion });
		return true;
	}

	bool AnimatorCore::ClearClipOverride(AnimatorGraphInstance& instance,
		uint64_t stateId, std::string_view stateName)
	{
		const size_t before = instance.ClipOverrides.size();
		std::erase_if(instance.ClipOverrides, [&](const AnimatorClipOverride& ov)
		{
			return (stateId != 0 && ov.StateId == stateId)
				|| (!stateName.empty() && ov.StateName == stateName);
		});
		return instance.ClipOverrides.size() != before;
	}

	std::string_view AnimatorCore::CurrentStateName(const AnimatorGraphInstance& instance)
	{
		if (!instance.Graph || instance.CurrentStateIndex >= instance.Graph->States.size())
			return {};
		return instance.Graph->States[instance.CurrentStateIndex].Name;
	}

	uint64_t AnimatorCore::CurrentStateId(const AnimatorGraphInstance& instance)
	{
		if (!instance.Graph || instance.CurrentStateIndex >= instance.Graph->States.size())
			return 0;
		return instance.Graph->States[instance.CurrentStateIndex].Id;
	}

	double AnimatorCore::NormalizedProgress(const AnimatorGraphInstance& instance)
	{
		if (instance.ActiveDuration <= 0.0)
			return 0.0;
		return std::clamp(instance.Clock.LoopTime / instance.ActiveDuration, 0.0, 1.0);
	}

	bool AnimatorCore::AdvanceClock(AnimatorClock& clock, double deltaSeconds,
		double durationSeconds, bool loop)
	{
		if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0)
			return false;
		clock.CumulativeSeconds += deltaSeconds;
		if (!std::isfinite(clock.CumulativeSeconds))
			return false;
		if (durationSeconds <= 0.0)
		{
			clock.LoopTime = 0.0;
			return true;
		}
		if (loop)
		{
			const double next = clock.LoopTime + deltaSeconds;
			if (next >= durationSeconds)
			{
				const uint64_t wraps = static_cast<uint64_t>(std::floor(next / durationSeconds));
				clock.LoopCount += wraps;
				clock.LoopTime = std::fmod(next, durationSeconds);
			}
			else
			{
				clock.LoopTime = next;
			}
			return true;
		}
		else
		{
			if (clock.LoopTime + deltaSeconds >= durationSeconds)
			{
				clock.LoopTime = durationSeconds;
				return false; // Reached end of non-looping clip
			}
			clock.LoopTime += deltaSeconds;
			return true;
		}
	}

	bool AnimatorCore::Tick(AnimatorGraphInstance& instance,
		double deltaSeconds, float instanceSpeed,
		AnimatorLoopOverride loopOverride,
		const MotionQueryFn& query)
	{
		instance.LastTickTransitionCount = 0;
		instance.TransitionLoopLimitHit = false;

		if (!instance.Initialized || !instance.Playing || instance.Paused || instance.Stopped)
			return false;
		if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0
			|| !std::isfinite(instanceSpeed) || instanceSpeed <= 0.0f)
			return false;

		const double speed = static_cast<double>(instanceSpeed);
		double remainingSim = deltaSeconds;
		bool changed = false;

		// 1. Handle non-interruptible transition blend (Skeletal).
		if (instance.TransitionActive)
		{
			const double blendRemaining = std::max(0.0,
				instance.TransitionBlendDuration - instance.TransitionBlendElapsed);
			const double blendStep = std::min(remainingSim, blendRemaining);
			if (blendStep > 0.0)
			{
				const double srcStep = blendStep * speed
					* static_cast<double>(std::max(0.0f, instance.TransitionSourceSpeed));
				(void)AdvanceClock(instance.TransitionSourceClock, srcStep,
					instance.TransitionSourceDuration, instance.TransitionSourceLoop);

				const float dstStateSpeed = (instance.Graph
					&& instance.CurrentStateIndex < instance.Graph->States.size())
					? instance.Graph->States[instance.CurrentStateIndex].Speed : 1.0f;
				const double dstStep = blendStep * speed * static_cast<double>(std::max(0.0f, dstStateSpeed));
				(void)AdvanceClock(instance.Clock, dstStep,
					instance.ActiveDuration, instance.ActiveLoop);
				instance.StateElapsedSeconds += dstStep;

				instance.TransitionBlendElapsed += blendStep;
				remainingSim -= blendStep;
				changed = true;
			}
			if (instance.TransitionBlendElapsed + kBoundaryEpsilon >= instance.TransitionBlendDuration)
			{
				instance.TransitionActive = false;
				instance.TransitionSourceStateIndex = CompiledAnimatorGraph::InvalidIndex;
				instance.TransitionSourceMotion = {};
				instance.TransitionSourceResolvedIndex = CompiledAnimatorGraph::InvalidIndex;
				instance.TransitionBlendElapsed = 0.0;
				instance.TransitionBlendDuration = 0.0;
			}
			else
			{
				// Still blending: non-interruptible, do not evaluate new graph transitions.
				return changed;
			}
		}

		// 2. Direct motion mode (no graph or not in a state).
		if (!instance.Graph || instance.Graph->States.empty()
			|| instance.CurrentStateIndex >= instance.Graph->States.size())
		{
			const double scaled = remainingSim * speed;
			if (!std::isfinite(scaled))
			{
				Stop(instance);
				return changed;
			}
			if (scaled > 0.0)
			{
				const bool stillPlaying = AdvanceClock(instance.Clock, scaled,
					instance.ActiveDuration, instance.ActiveLoop);
				if (!stillPlaying && !instance.ActiveLoop)
					instance.Playing = false;
				changed = true;
			}
			return changed;
		}

		// 3. Graph state-machine evaluation with exact ExitTime boundaries & bounded transitions.
		const CompiledAnimatorGraph& graph = *instance.Graph;
		double remaining = remainingSim * speed;
		if (!std::isfinite(remaining))
		{
			Stop(instance);
			return changed;
		}

		auto transitionBoundary = [&](const CompiledAnimatorGraph::Transition& tr) -> double
		{
			if (tr.ExitTime < 0.0f || instance.ActiveDuration <= 0.0)
				return -1.0;
			return instance.ActiveDuration * static_cast<double>(tr.ExitTime);
		};

		auto tryApplyTransition = [&](const CompiledAnimatorGraph::Transition& tr) -> bool
		{
			// Check playability BEFORE consuming triggers (Plan Section 4.3 rule 3).
			const AnimatorMotionRef targetMotion = ResolveStateMotion(instance, tr.DestinationStateIndex);
			const AnimatorMotionMetrics metrics = QueryMotion(instance, targetMotion, query);
			if (!metrics.Playable)
			{
				instance.LastDiagnostic = "Skipped transition to unplayable state '"
					+ graph.States[tr.DestinationStateIndex].Name + "'";
				return false;
			}
			const bool useBlend = (graph.TargetKind == AnimatorTargetKind::Skeletal && tr.DurationSeconds > 0.0f);
			if (!EnterStateInternal(instance, tr.DestinationStateIndex, true, loopOverride,
				query, useBlend, static_cast<double>(tr.DurationSeconds)))
				return false;
			ConsumeTransitionTriggers(graph, instance, tr);
			++instance.LastTickTransitionCount;
			changed = true;
			return true;
		};

		for (uint32_t transitionCount = 0;
			remaining > 0.0 && transitionCount < CompiledAnimatorGraph::MaxTransitionsPerTick;
			++transitionCount)
		{
			const uint32_t currentState = instance.CurrentStateIndex;
			// Find first immediate ready transition (in compiled Order)
			const CompiledAnimatorGraph::Transition* immediate = nullptr;
			for (const auto& tr : graph.Transitions)
			{
				if (!TransitionSourceMatches(tr, currentState)
					|| !EvaluateConditions(graph, instance, tr))
					continue;
				const double boundary = transitionBoundary(tr);
				if (boundary < 0.0 || instance.StateElapsedSeconds + kBoundaryEpsilon >= boundary)
				{
					// Verify destination is playable before selecting so triggers are not dropped
					// and an unplayable candidate doesn't block a valid fallback.
					const AnimatorMotionRef candidateMotion = ResolveStateMotion(instance, tr.DestinationStateIndex);
					const AnimatorMotionMetrics candidateMetrics = QueryMotion(instance, candidateMotion, query);
					if (candidateMetrics.Playable)
					{
						immediate = &tr;
						break;
					}
					else
					{
						instance.LastDiagnostic = "Transition candidate target '"
							+ graph.States[tr.DestinationStateIndex].Name + "' is not playable";
					}
				}
			}

			if (immediate)
			{
				if (!tryApplyTransition(*immediate))
					return changed;
				if (instance.TransitionActive)
				{
					// Advance the newly started blend with remaining simulation time.
					const double remSim = remaining / speed;
					remaining = 0.0;
					if (remSim > 0.0)
					{
						const double blendStep = std::min(remSim, instance.TransitionBlendDuration);
						const double srcStep = blendStep * speed
							* static_cast<double>(std::max(0.0f, instance.TransitionSourceSpeed));
						(void)AdvanceClock(instance.TransitionSourceClock, srcStep,
							instance.TransitionSourceDuration, instance.TransitionSourceLoop);
						const float dstSpeed = graph.States[instance.CurrentStateIndex].Speed;
						const double dstStep = blendStep * speed * static_cast<double>(std::max(0.0f, dstSpeed));
						(void)AdvanceClock(instance.Clock, dstStep,
							instance.ActiveDuration, instance.ActiveLoop);
						instance.StateElapsedSeconds += dstStep;
						instance.TransitionBlendElapsed += blendStep;
						if (instance.TransitionBlendElapsed + kBoundaryEpsilon >= instance.TransitionBlendDuration)
						{
							instance.TransitionActive = false;
							instance.TransitionBlendElapsed = 0.0;
							instance.TransitionBlendDuration = 0.0;
							remaining = (remSim - blendStep) * speed;
							if (remaining < kBoundaryEpsilon) remaining = 0.0;
						}
					}
				}
				continue;
			}

			const auto& state = graph.States[currentState];
			if (!std::isfinite(state.Speed) || state.Speed <= 0.0f)
				return changed;

			const double scaledRemaining = remaining * static_cast<double>(state.Speed);
			double earliestBoundary = (std::numeric_limits<double>::infinity)();
			const CompiledAnimatorGraph::Transition* scheduled = nullptr;
			for (const auto& tr : graph.Transitions)
			{
				if (!TransitionSourceMatches(tr, currentState)
					|| tr.ExitTime < 0.0f
					|| !EvaluateConditions(graph, instance, tr))
					continue;
				const double candidate = transitionBoundary(tr);
				if (candidate > instance.StateElapsedSeconds + kBoundaryEpsilon
					&& candidate < earliestBoundary)
				{
					earliestBoundary = candidate;
					scheduled = &tr;
				}
			}

			if (scheduled && earliestBoundary <= instance.StateElapsedSeconds + scaledRemaining)
			{
				const double advance = std::max(0.0, earliestBoundary - instance.StateElapsedSeconds);
				if (advance > 0.0)
				{
					(void)AdvanceClock(instance.Clock, advance,
						instance.ActiveDuration, instance.ActiveLoop);
					instance.StateElapsedSeconds += advance;
					changed = true;
				}
				remaining -= advance / static_cast<double>(state.Speed);
				if (remaining < kBoundaryEpsilon)
					remaining = 0.0;
				if (!tryApplyTransition(*scheduled))
					return changed;
				if (instance.TransitionActive)
				{
					const double remSim = remaining / speed;
					remaining = 0.0;
					if (remSim > 0.0)
					{
						const double blendStep = std::min(remSim, instance.TransitionBlendDuration);
						const double srcStep = blendStep * speed
							* static_cast<double>(std::max(0.0f, instance.TransitionSourceSpeed));
						(void)AdvanceClock(instance.TransitionSourceClock, srcStep,
							instance.TransitionSourceDuration, instance.TransitionSourceLoop);
						const float dstSpeed = graph.States[instance.CurrentStateIndex].Speed;
						const double dstStep = blendStep * speed * static_cast<double>(std::max(0.0f, dstSpeed));
						(void)AdvanceClock(instance.Clock, dstStep,
							instance.ActiveDuration, instance.ActiveLoop);
						instance.StateElapsedSeconds += dstStep;
						instance.TransitionBlendElapsed += blendStep;
						if (instance.TransitionBlendElapsed + kBoundaryEpsilon >= instance.TransitionBlendDuration)
						{
							instance.TransitionActive = false;
							instance.TransitionBlendElapsed = 0.0;
							instance.TransitionBlendDuration = 0.0;
							remaining = (remSim - blendStep) * speed;
							if (remaining < kBoundaryEpsilon) remaining = 0.0;
						}
					}
				}
				continue;
			}

			// No transition reached within scaledRemaining: advance current state fully.
			if (scaledRemaining > 0.0)
			{
				const bool stillPlaying = AdvanceClock(instance.Clock, scaledRemaining,
					instance.ActiveDuration, instance.ActiveLoop);
				instance.StateElapsedSeconds += scaledRemaining;
				if (!stillPlaying && !instance.ActiveLoop && !scheduled)
				{
					// Non-looping clip finished. Keep StateElapsedSeconds updated so future
					// ExitTime transitions can still fire if conditions later become true, unless
					// no transitions exist for this state.
					bool hasOutgoing = false;
					for (const auto& tr : graph.Transitions)
					{
						if (TransitionSourceMatches(tr, currentState))
						{
							hasOutgoing = true;
							break;
						}
					}
					if (!hasOutgoing)
						instance.Playing = false;
				}
				changed = true;
			}
			remaining = 0.0;
		}

		if (remaining > 0.0 && instance.LastTickTransitionCount >= CompiledAnimatorGraph::MaxTransitionsPerTick)
		{
			instance.TransitionLoopLimitHit = true;
			instance.LastDiagnostic = "Animator transition loop limit (64) reached in single tick";
		}

		return changed;
	}

	Ref<const CompiledAnimatorGraph> AnimatorGraphCache::Find(const Key& key)
	{
		std::scoped_lock lock(g_GraphCacheMutex);
		const auto it = g_GraphCache.find(key);
		return it != g_GraphCache.end() ? it->second : nullptr;
	}

	void AnimatorGraphCache::Store(const Key& key, Ref<const CompiledAnimatorGraph> graph)
	{
		if (!graph) return;
		std::scoped_lock lock(g_GraphCacheMutex);
		g_GraphCache[key] = std::move(graph);
	}

	void AnimatorGraphCache::InvalidateController(uint64_t controllerHandle)
	{
		std::scoped_lock lock(g_GraphCacheMutex);
		for (auto it = g_GraphCache.begin(); it != g_GraphCache.end();)
		{
			if (it->first.ControllerHandle == controllerHandle)
				it = g_GraphCache.erase(it);
			else
				++it;
		}
	}

	void AnimatorGraphCache::Clear()
	{
		std::scoped_lock lock(g_GraphCacheMutex);
		g_GraphCache.clear();
	}

}
