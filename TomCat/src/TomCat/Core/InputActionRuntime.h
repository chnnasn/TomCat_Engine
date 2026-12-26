#pragma once
#include "TomCat/Core/InputActionAsset.h"
#include <deque>
#include <span>

namespace TomCat {

struct ActionSample
{
	uint64_t Action = 0, Binding = 0, Sequence = 0;
	double SourceTime = 0;
	float X = 0, Y = 0, Progress = 0;
	uint32_t Flags = 0;
	enum : uint32_t { Held = 1, Pressed = 2, Released = 4, Canceled = 8 };
	bool operator==(const ActionSample&) const = default;
};

struct ActionFrame
{
	InputEventQueue::FrameSnapshot Snapshot;
	Input::GamepadSnapshot Pad;
	glm::vec2 Mouse{}, Wheel{};
	double Time = 0;
	bool Focused = true;
};

// A single player's state. No pointers into the source asset survive a reload.
class InputActionRuntime
{
public:
	explicit InputActionRuntime(InputActionAsset asset, uint32_t slot = 0);
	std::span<const ActionSample> Evaluate(const ActionFrame& frame, uint64_t map);
	bool Confirm(uint64_t action, uint64_t sequence);
	void Clear(uint64_t action);
	void Reset();
	void DeviceChanged() { Reset(); m_Connected=false; m_SuppressJoin=true; }
	bool SetKey(uint64_t binding, uint32_t code, const std::filesystem::path& path, std::string& error);
	bool LoadOverrides(const std::filesystem::path& path, std::string& error);
	const InputActionAsset& Asset() const { return m_Asset; }
	const auto& Samples() const { return m_Samples; }
	uint64_t Dropped() const { return m_Dropped; }
private:
	struct Interaction
	{
		double Start = 0, LastTap = -1e10, Changed = -1e10;
		bool Down = false, Blocked = false, Performed = false;
	};
	struct Pending { uint64_t Sequence; double Time; uint64_t Binding; };
	InputActionAsset m_Defaults, m_Asset;
	InputPlayerOverrideSet m_Overrides;
	std::unordered_map<uint64_t, Interaction> m_Interactions;
	std::unordered_map<uint64_t, std::deque<Pending>> m_Pending;
	std::unordered_map<uint64_t, bool> m_Held;
	std::vector<ActionSample> m_Samples;
	uint64_t m_Map = 0, m_Sequence = 0, m_Dropped = 0;
	uint32_t m_Slot;
	bool m_Focused = true, m_Connected = false, m_SuppressJoin = false;
};

struct ActionRecording
{
	struct Command { uint64_t Action, Sequence; }; // zero action resets, zero sequence clears
	struct Step
	{
		ActionFrame Frame;
		uint64_t Map;
		std::vector<ActionSample> Expected;
		std::vector<Command> After;
	};
	std::vector<Step> Steps;
	bool Record(InputActionRuntime& player, const ActionFrame& frame, uint64_t map);
	// Returns the first divergent frame, or Steps.size() on success.
	size_t Compare(InputActionRuntime player) const;
};
}
