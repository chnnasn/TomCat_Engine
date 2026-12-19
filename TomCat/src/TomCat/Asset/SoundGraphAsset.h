#pragma once

#include "Advanced2DAuthoringAssets.h"
#include "TomCat/Audio/AudioBusGraph.h"
#include "TomCat/Audio/AudioEngine.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace TomCat {

	enum class SoundGraphNodeKind : uint8_t
	{
		EventEntry = 0,
		Parameter = 1,
		Switch = 2,
		Random = 3,
		Clip = 4,
		Gain = 5,
		Output = 6
	};

	enum class SoundGraphWireKind : uint8_t
	{
		Trigger = 0,
		Number = 1,
		ClipRef = 2
	};

	enum class SoundGraphParamKind : uint8_t
	{
		String = 0,
		Float = 1
	};

	[[nodiscard]] const char* SoundGraphNodeKindToString(SoundGraphNodeKind kind) noexcept;
	[[nodiscard]] bool SoundGraphNodeKindFromString(std::string_view text, SoundGraphNodeKind& out) noexcept;
	[[nodiscard]] const char* SoundGraphWireKindToString(SoundGraphWireKind kind) noexcept;
	[[nodiscard]] bool SoundGraphWireKindFromString(std::string_view text, SoundGraphWireKind& out) noexcept;

	struct SoundGraphParameterDef
	{
		std::string Name;
		SoundGraphParamKind Kind = SoundGraphParamKind::String;
		std::string DefaultString;
		float DefaultFloat = 0.0f;

		bool operator==(const SoundGraphParameterDef&) const = default;
	};

	struct SoundGraphNode
	{
		uint64_t Id = 1;
		SoundGraphNodeKind Kind = SoundGraphNodeKind::EventEntry;
		std::string Name;
		float PosX = 0.0f;
		float PosY = 0.0f;

		// Parameter / Switch
		std::string ParameterName;
		std::vector<std::string> SwitchCases;

		// Random weights (matched by output port index 0..N-1)
		std::vector<float> RandomWeights;

		// Clip
		AssetHandle ClipHandle = AssetHandle(0);

		// Gain / Pitch modulation
		float Gain = 1.0f;
		float Pitch = 1.0f;
		float MinGain = 0.25f;
		float MaxGain = 1.0f;
		float SpeedMin = 0.0f;
		float SpeedMax = 6.0f;
		bool MapParameterToGain = false;

		// Output
		uint32_t BusId = 2; // Default SFX bus
		std::string BusName = "SFX";
		int32_t MixerGroup = static_cast<int32_t>(AudioMixerGroup::SFX);

		bool operator==(const SoundGraphNode&) const = default;
	};

	struct SoundGraphEdge
	{
		uint64_t Id = 1;
		uint64_t FromNode = 0;
		std::string FromPort;
		uint64_t ToNode = 0;
		std::string ToPort;
		SoundGraphWireKind Kind = SoundGraphWireKind::Trigger;

		bool operator==(const SoundGraphEdge&) const = default;
	};

	struct SoundGraphAsset
	{
		static constexpr uint32_t CurrentVersion = 1;

		uint32_t Version = CurrentVersion;
		std::string EventName = "Footstep";
		uint64_t DefaultSeed = 1337;
		uint32_t MaxPolyphony = 8;
		std::vector<SoundGraphParameterDef> Parameters;
		std::vector<SoundGraphNode> Nodes;
		std::vector<SoundGraphEdge> Edges;

		bool Validate(std::string& error, const AudioBusGraph* busGraph = nullptr) const;
		bool Encode(std::string& text, std::string& error) const;
		static bool Decode(std::string_view text, SoundGraphAsset& out, std::string& error);
		bool VisitAssetReferences(const AuthoringAssetReferenceVisitor& visit) const;

		[[nodiscard]] uint64_t AllocateNextNodeId() const noexcept;
		[[nodiscard]] uint64_t AllocateNextEdgeId() const noexcept;

		// Canonical "Material Footstep" sound graph template (EventEntry -> Switch(surface) -> Random -> Clip -> Gain(speed) -> Output).
		static SoundGraphAsset CreateFootstepTemplate(
			AssetHandle stoneClipA, AssetHandle stoneClipB,
			AssetHandle woodClipA, AssetHandle woodClipB);
	};

	struct SoundGraphEvalContext
	{
		uint64_t Seed = 1337;
		uint64_t Sequence = 0;
		std::unordered_map<std::string, std::string> StringParams;
		std::unordered_map<std::string, float> FloatParams;
		glm::vec3 WorldPosition{ 0.0f };
		bool Spatial = true;
	};

	struct SoundGraphPlayCommand
	{
		bool Accepted = false;
		AssetHandle ClipHandle = AssetHandle(0);
		float Volume = 1.0f;
		float Pitch = 1.0f;
		uint32_t BusId = 2;
		AudioMixerGroup MixerGroup = AudioMixerGroup::SFX;
		bool Spatial = true;
		glm::vec3 WorldPosition{ 0.0f };
		std::string RejectReason;

		bool operator==(const SoundGraphPlayCommand&) const = default;
	};

	struct SoundGraphTrace
	{
		std::vector<uint64_t> VisitedNodeIds;
		std::string HitBranch;
		AssetHandle SelectedClip = AssetHandle(0);
		uint32_t ResolvedBusId = 2;
		std::string ResolvedBusName;
		float ResolvedVolume = 1.0f;
		float ResolvedPitch = 1.0f;
		std::string RejectReason;
	};

	// Immutable compiled sound graph shared by Editor preview and Player runtime.
	// Evaluates deterministically into a SoundGraphPlayCommand without executing graph logic on audio callbacks.
	class SoundGraphProgram
	{
	public:
		bool Compile(const SoundGraphAsset& asset, std::string& error, const AudioBusGraph* busGraph = nullptr);
		[[nodiscard]] bool IsCompiled() const noexcept { return m_Compiled; }
		[[nodiscard]] const SoundGraphAsset& GetAsset() const noexcept { return m_Asset; }

		SoundGraphPlayCommand Evaluate(const SoundGraphEvalContext& ctx, SoundGraphTrace* outTrace = nullptr) const;

	private:
		SoundGraphAsset m_Asset;
		std::unordered_map<uint64_t, size_t> m_NodeIndexById;
		std::vector<std::vector<size_t>> m_OutEdges;
		size_t m_EntryIndex = 0;
		bool m_Compiled = false;
	};

	// Thread-safe (main/editor-thread) polyphony-limited playback manager for compiled sound graphs.
	class SoundGraphRuntime
	{
	public:
		static SoundGraphRuntime& Get();

		// Evaluates and submits a one-shot voice to AudioEngine respecting MaxPolyphony.
		AudioVoiceHandle Trigger(
			AssetHandle graphHandle,
			const SoundGraphProgram& program,
			const SoundGraphEvalContext& ctx,
			SoundGraphPlayCommand* outCommand = nullptr,
			SoundGraphTrace* outTrace = nullptr);

		// Convenience hook for Animation Montage notifies (e.g., notify key "Footstep" / "Sound:<event>").
		AudioVoiceHandle DispatchMontageNotify(
			AssetHandle graphHandle,
			const SoundGraphProgram& program,
			std::string_view notifyKey,
			std::string_view surface,
			float speed,
			const glm::vec3& worldPosition,
			uint64_t seed = 0,
			SoundGraphPlayCommand* outCommand = nullptr,
			SoundGraphTrace* outTrace = nullptr);

		void PruneFinishedVoices();
		void StopGraphVoices(AssetHandle graphHandle);
		void StopAllVoices();
		[[nodiscard]] size_t GetActiveVoiceCount() const;
		[[nodiscard]] size_t GetActiveVoiceCount(AssetHandle graphHandle) const;

	private:
		struct ActiveVoiceEntry
		{
			AssetHandle GraphHandle = AssetHandle(0);
			AudioVoiceHandle Voice = 0;
		};
		std::vector<ActiveVoiceEntry> m_ActiveVoices;
		std::unordered_map<uint64_t, uint64_t> m_SequenceCounters;
	};

}
