#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Core/Base.h"

#include <array>
#include <glm/vec3.hpp>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace TomCat {

	enum class AnimatorParameterType : uint8_t
	{
		Bool = 0,
		Int,
		Float,
		Trigger
	};

	struct AnimatorParameter
	{
		std::string Name;
		AnimatorParameterType Type = AnimatorParameterType::Bool;
		bool BoolValue = false;
		int32_t IntValue = 0;
		float FloatValue = 0.0f;
		uint64_t Id = 0;
	};

	enum class AnimatorConditionMode : uint8_t
	{
		If = 0,
		IfNot,
		Greater,
		Less,
		Equals,
		NotEqual
	};

	struct AnimatorCondition
	{
		std::string Parameter;
		AnimatorConditionMode Mode = AnimatorConditionMode::If;
		float Threshold = 0.0f;
		uint64_t ParameterId = 0;
	};

	enum class AnimatorTargetKind : int32_t
	{
		Sprite = 0,
		Skeletal = 1
	};

	enum class AnimatorLoopOverride : int32_t
	{
		Inherit = 0,
		Loop = 1,
		Once = 2
	};

	enum class AnimatorMotionKind : int32_t
	{
		None = 0,
		SpriteClipAsset = 1,
		SkeletalClipAsset = 2,
		EmbeddedSpriteClip = 3,
		SkeletalClipName = 4,
		BlendTree = 5
	};

	struct AnimatorMotionRef
	{
		AnimatorMotionKind Kind = AnimatorMotionKind::None;
		AssetHandle Asset = AssetHandle(0);
		std::string Name;
		uint64_t EntryId = 0;

		bool IsEmpty() const
		{
			return Kind == AnimatorMotionKind::None
				|| (static_cast<uint64_t>(Asset) == 0 && Name.empty() && EntryId == 0);
		}

		bool operator==(const AnimatorMotionRef& other) const
		{
			return Kind == other.Kind
				&& Asset == other.Asset
				&& Name == other.Name
				&& EntryId == other.EntryId;
		}
		bool operator!=(const AnimatorMotionRef& other) const { return !(*this == other); }
	};

	struct BlendTree1D
	{
		struct Child
		{
			uint64_t Id = 0;
			float Threshold = 0, PhaseOffset = 0;
			AssetHandle ClipHandle{0};
			std::string ClipName;
			float Y = 0;
			uint64_t TreeId = 0;
		};
		uint64_t Id = 0, ParameterXId = 0;
		float CycleSeconds = 1;
		std::vector<Child> Children;
		uint64_t ParameterYId = 0; // Zero selects the original sorted 1D mode.
		std::array<float,32> EvaluateWeights(float x,float y=0) const;

		struct Weights { size_t Left, Right; float Mix; };
		Weights Evaluate(float x) const;
	};

	struct AnimatorState
	{
		std::string Name;
		std::string Clip;
		float Speed = 1.0f;
		uint64_t Id = 0;
		AnimatorMotionRef Motion;
	};

	struct AnimatorTransition
	{
		// AnyState ignores FromState. Otherwise FromState must name one state.
		std::string FromState;
		std::string ToState;
		bool AnyState = false;
		// Negative disables exit time; otherwise this is normalized [0, 1].
		float ExitTime = -1.0f;
		std::vector<AnimatorCondition> Conditions;
		uint64_t Id = 0;
		uint64_t SourceStateId = 0;
		uint64_t DestinationStateId = 0;
		float DurationSeconds = 0.0f;
		int32_t Order = 0;
	};

	struct AnimatorClipOverride
	{
		uint64_t StateId = 0;
		std::string StateName;
		AnimatorMotionRef Motion;
	};

	// Deterministic stable 64-bit FNV-1a ID helper for migrating/synthesizing IDs
	// when authoring records have not yet assigned an explicit non-zero ID.
	uint64_t MakeStableAnimatorId(std::string_view domain, std::string_view key);

	struct AnimatorMotionMetrics
	{
		bool Playable = false;
		double DurationSeconds = 0.0;
		bool DefaultLoop = true;
		uint32_t ResolvedIndex = 0xffffffffu;
	};

	struct AnimatorClock
	{
		double CumulativeSeconds = 0.0;
		double LoopTime = 0.0;
		uint64_t LoopCount = 0;
		uint64_t RestartEpoch = 0;
	};

	enum class PoseOp { StateMachine, Clip, BlendTree, Blend, LayerMask, Additive, OneShot, AimIK, TwoBoneIK, FootPlacement, Output, Slot };

	constexpr int PoseInputs(PoseOp op)
	{
		switch (op)
		{
			case PoseOp::StateMachine: case PoseOp::Clip: case PoseOp::BlendTree: return 0;
			case PoseOp::Blend: case PoseOp::LayerMask: case PoseOp::Additive: case PoseOp::OneShot: return 2;
			case PoseOp::Slot: case PoseOp::Output: case PoseOp::AimIK:
			case PoseOp::TwoBoneIK: case PoseOp::FootPlacement: return 1;
		}
		return -1;
	}

	struct BoneMaskWeight { std::string Bone; float Weight = 1; };
	struct LayerWeightKey
	{
		float Phase = 0, Weight = 1;
		enum class Mode { Linear, Smooth, Hold };
		Mode Interpolation = Mode::Linear;
	};

	struct PoseNode
	{
		uint64_t Id = 0, A = 0, B = 0, Tree = 0, Parameter = 0, Target = 0;
		PoseOp Op = PoseOp::StateMachine;
		std::string Name, Clip, Bone, Middle, Tip;
		std::string SlotKey;
		AssetHandle Asset{0};
		float Weight = 1, Speed = 1, ReferenceTime = -1;
		bool Sync = false;
		glm::vec3 Point{0}, Pole{0,0,1}, Axis{0,0,1};
		float Yaw = 1.04719755f, Pitch = .61086524f, Sole = .06f;
		uint64_t EntryState = 0; // StateMachine: zero follows base, nonzero owns a playback cursor.
		std::vector<BoneMaskWeight> AvatarMask;
		std::vector<LayerWeightKey> WeightCurve;
		float EvaluateWeight(float phase) const;
	};

	struct AnimatorGraphBuildInput
	{
		AnimatorTargetKind TargetKind = AnimatorTargetKind::Sprite;
		uint32_t SchemaVersion = 1;
		uint64_t ContentRevision = 0;
		uint64_t DependencyRevision = 0;
		std::string InitialStateName;
		uint64_t InitialStateId = 0;
		std::vector<AnimatorParameter> Parameters;
		std::vector<BlendTree1D> BlendTrees;
		std::vector<PoseNode> PoseNodes;
		std::vector<AnimatorState> States;
		std::vector<AnimatorTransition> Transitions;
	};

	// Immutable compiled state-machine description shared across instances.
	struct CompiledAnimatorGraph
	{
		static constexpr uint32_t InvalidIndex = 0xffffffffu;
		static constexpr uint32_t MaxTransitionsPerTick = 64;

		struct Parameter
		{
			uint64_t Id = 0;
			std::string Name;
			AnimatorParameterType Type = AnimatorParameterType::Bool;
			bool DefaultBool = false;
			int32_t DefaultInt = 0;
			float DefaultFloat = 0.0f;
		};

		struct State
		{
			uint64_t Id = 0;
			std::string Name;
			AnimatorMotionRef Motion;
			float Speed = 1.0f;
		};

		struct Condition
		{
			uint32_t ParameterIndex = InvalidIndex;
			AnimatorConditionMode Mode = AnimatorConditionMode::If;
			float Threshold = 0.0f;
		};

		struct Transition
		{
			uint64_t Id = 0;
			bool AnyState = false;
			uint32_t SourceStateIndex = InvalidIndex;
			uint32_t DestinationStateIndex = InvalidIndex;
			float ExitTime = -1.0f;
			float DurationSeconds = 0.0f;
			int32_t Order = 0;
			uint32_t OriginalIndex = 0;
			std::vector<Condition> Conditions;
		};

		struct CompiledPoseNode
		{
			int32_t InputA = -1;
			int32_t InputB = -1;
			int32_t TreeIndex = -1;
			uint32_t ParameterIndex = InvalidIndex;
			uint32_t StaticUses = 0;
			int32_t FootPartnerIndex = -1;
			bool IsTimedSource = false;
		};

		struct CompiledBlendTree
		{
			uint64_t Id = 0;
			uint32_t ParamXIndex = InvalidIndex;
			uint32_t ParamYIndex = InvalidIndex;
			std::array<int32_t, 32> ChildTreeIndex{};
		};

		AnimatorTargetKind TargetKind = AnimatorTargetKind::Sprite;
		uint32_t SchemaVersion = 1;
		uint64_t ContentRevision = 0;
		uint64_t DependencyRevision = 0;
		uint32_t InitialStateIndex = InvalidIndex;
		std::vector<Parameter> Parameters;
		std::unordered_map<uint64_t, BlendTree1D> BlendTrees;
		std::vector<BlendTree1D> BlendTreeList;
		std::unordered_map<uint64_t, uint32_t> IdToBlendTreeIndex;
		std::vector<CompiledBlendTree> CompiledBlendTrees;
		std::vector<PoseNode> PoseProgram;
		std::vector<CompiledPoseNode> CompiledPoseProgram;
		std::unordered_map<uint64_t, uint32_t> PoseUses;
		bool HasFootPlacement = false;
		bool HasSceneTargets = false;
		std::vector<State> States;
		std::vector<Transition> Transitions;
		std::unordered_map<std::string, uint32_t> NameToParamIndex;
		std::unordered_map<uint64_t, uint32_t> IdToParamIndex;
		std::unordered_map<std::string, uint32_t> NameToStateIndex;
		std::unordered_map<uint64_t, uint32_t> IdToStateIndex;

		uint32_t FindParameterByName(std::string_view name) const;
		uint32_t FindParameterById(uint64_t id) const;
		uint32_t FindStateByName(std::string_view name) const;
		uint32_t FindStateById(uint64_t id) const;

		static bool Compile(const AnimatorGraphBuildInput& input,
			CompiledAnimatorGraph& outGraph, std::string& outError);
	};

	// Per-entity runtime state. Never written back to shared Controller assets.
	struct AnimatorGraphInstance
	{
		struct ParameterValue
		{
			bool BoolValue = false;
			int32_t IntValue = 0;
			float FloatValue = 0.0f;
		};

		Ref<const CompiledAnimatorGraph> Graph;
		std::vector<ParameterValue> Parameters;
		std::vector<AnimatorClipOverride> ClipOverrides;

		AnimatorClock Clock;
		uint32_t CurrentStateIndex = CompiledAnimatorGraph::InvalidIndex;
		double StateElapsedSeconds = 0.0;
		AnimatorMotionRef ActiveMotion;
		uint32_t ActiveResolvedIndex = CompiledAnimatorGraph::InvalidIndex;
		bool ActiveLoop = true;
		double ActiveDuration = 0.0;

		bool Initialized = false;
		bool Playing = false;
		bool Paused = false;
		bool Stopped = false;

		// Non-interruptible transition blend state (used by Skeletal target).
		bool TransitionActive = false;
		uint32_t TransitionSourceStateIndex = CompiledAnimatorGraph::InvalidIndex;
		AnimatorMotionRef TransitionSourceMotion;
		uint32_t TransitionSourceResolvedIndex = CompiledAnimatorGraph::InvalidIndex;
		AnimatorClock TransitionSourceClock;
		bool TransitionSourceLoop = true;
		double TransitionSourceDuration = 0.0;
		float TransitionSourceSpeed = 1.0f;
		double TransitionBlendElapsed = 0.0;
		double TransitionBlendDuration = 0.0;

		// Read-only runtime diagnostics.
		uint32_t LastTickTransitionCount = 0;
		bool TransitionLoopLimitHit = false;
		std::string LastDiagnostic;
	};

	class AnimatorCore final
	{
	public:
		using MotionQueryFn = std::function<AnimatorMotionMetrics(const AnimatorMotionRef&)>;

		static bool ResolveLoop(AnimatorLoopOverride loopOverride, bool motionDefaultLoop);
		static AnimatorMotionRef ResolveStateMotion(const AnimatorGraphInstance& instance,
			uint32_t stateIndex);

		static void Reset(AnimatorGraphInstance& instance);
		static void BindGraph(AnimatorGraphInstance& instance,
			Ref<const CompiledAnimatorGraph> graph);

		// Hot-reload reconciliation: preserves state/progress and parameters when IDs & types remain compatible.
		static void ReconcileGraph(AnimatorGraphInstance& instance,
			Ref<const CompiledAnimatorGraph> newGraph,
			AnimatorLoopOverride loopOverride,
			const MotionQueryFn& query);

		static void Initialize(AnimatorGraphInstance& instance,
			bool enabled, bool playOnStart,
			const AnimatorMotionRef& defaultMotion,
			AnimatorLoopOverride loopOverride,
			const MotionQueryFn& query);

		static bool PlayState(AnimatorGraphInstance& instance,
			std::string_view stateName, bool restart,
			AnimatorLoopOverride loopOverride,
			const MotionQueryFn& query);

		static bool TickLayer(AnimatorGraphInstance& layer, const AnimatorGraphInstance& base,
			uint64_t entry, double delta, float speed, AnimatorLoopOverride loop, const MotionQueryFn& query);

		static bool PlayStateById(AnimatorGraphInstance& instance,
			uint64_t stateId, bool restart,
			AnimatorLoopOverride loopOverride,
			const MotionQueryFn& query);

		static bool PlayMotion(AnimatorGraphInstance& instance,
			const AnimatorMotionRef& motion, bool restart,
			AnimatorLoopOverride loopOverride,
			const MotionQueryFn& query);

		static void Pause(AnimatorGraphInstance& instance);
		static void Resume(AnimatorGraphInstance& instance);
		static void Stop(AnimatorGraphInstance& instance);
		static bool Restart(AnimatorGraphInstance& instance,
			const AnimatorMotionRef& defaultMotion,
			AnimatorLoopOverride loopOverride,
			const MotionQueryFn& query);

		static bool SetBool(AnimatorGraphInstance& instance, std::string_view name, bool value);
		static bool SetInt(AnimatorGraphInstance& instance, std::string_view name, int32_t value);
		static bool SetFloat(AnimatorGraphInstance& instance, std::string_view name, float value);
		static bool SetTrigger(AnimatorGraphInstance& instance, std::string_view name);
		static bool ResetTrigger(AnimatorGraphInstance& instance, std::string_view name);

		static bool GetBool(const AnimatorGraphInstance& instance, std::string_view name, bool& outValue);
		static bool GetInt(const AnimatorGraphInstance& instance, std::string_view name, int32_t& outValue);
		static bool GetFloat(const AnimatorGraphInstance& instance, std::string_view name, float& outValue);

		static bool SetClipOverride(AnimatorGraphInstance& instance,
			uint64_t stateId, std::string_view stateName, const AnimatorMotionRef& motion);
		static bool ClearClipOverride(AnimatorGraphInstance& instance,
			uint64_t stateId, std::string_view stateName);

		static std::string_view CurrentStateName(const AnimatorGraphInstance& instance);
		static uint64_t CurrentStateId(const AnimatorGraphInstance& instance);
		static double NormalizedProgress(const AnimatorGraphInstance& instance);

		// Deterministic tick. Returns true if active motion/clock changed.
		static bool Tick(AnimatorGraphInstance& instance,
			double deltaSeconds, float instanceSpeed,
			AnimatorLoopOverride loopOverride,
			const MotionQueryFn& query);

		static bool AdvanceClock(AnimatorClock& clock, double deltaSeconds,
			double durationSeconds, bool loop);
	};

	// Shared compiled graph cache keyed by controller handle & revisions.
	class AnimatorGraphCache final
	{
	public:
		struct Key
		{
			uint64_t ControllerHandle = 0;
			uint32_t SchemaVersion = 0;
			uint64_t ContentRevision = 0;
			uint64_t DependencyRevision = 0;

			bool operator==(const Key& other) const
			{
				return ControllerHandle == other.ControllerHandle
					&& SchemaVersion == other.SchemaVersion
					&& ContentRevision == other.ContentRevision
					&& DependencyRevision == other.DependencyRevision;
			}
		};

		static Ref<const CompiledAnimatorGraph> Find(const Key& key);
		static void Store(const Key& key, Ref<const CompiledAnimatorGraph> graph);
		static void InvalidateController(uint64_t controllerHandle);
		static void Clear();
	};

}
