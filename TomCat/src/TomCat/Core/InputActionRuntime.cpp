#include "tcpch.h"
#include "TomCat/Core/InputActionRuntime.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace TomCat {
using Kind = InputBindingKind;
using InteractionKind = InputInteractionKind;
using Device = InputEventQueue::Device;

InputActionRuntime::InputActionRuntime(InputActionAsset asset, uint32_t slot)
	: m_Defaults(std::move(asset)), m_Asset(m_Defaults), m_Slot(slot)
{
	if (slot >= Input::MaximumGamepads) throw std::invalid_argument("Invalid player slot");
}

void InputActionRuntime::Reset()
{
	m_Interactions.clear();
	m_Held.clear();
	m_Pending.clear();
	m_Samples.clear();
}

void InputActionRuntime::Clear(uint64_t action)
{
	m_Pending.erase(action);
}

bool InputActionRuntime::Confirm(uint64_t action, uint64_t sequence)
{
	auto it = m_Pending.find(action);
	if (it == m_Pending.end() || it->second.empty() || it->second.front().Sequence != sequence)
		return false;
	it->second.pop_front();
	return true;
}

bool InputActionRuntime::LoadOverrides(const std::filesystem::path& path, std::string& error)
{
	InputPlayerOverrideSet next;
	if (!next.LoadFromFile(path, &error)) return false;
	m_Asset = m_Defaults.ApplyOverrides(next);
	m_Overrides = std::move(next);
	Reset();
	return true;
}

bool InputActionRuntime::SetKey(uint64_t binding, uint32_t code, const std::filesystem::path& path, std::string& error)
{
	InputActionMapDef* map = nullptr;
	auto* original = m_Defaults.FindBindingById(UUID(binding), &map);
	if (!original || original->Kind != Kind::Key || code >= InputEventQueue::KeyCount)
		return false;
	auto next = m_Overrides;
	std::erase_if(next.Overrides, [&](const auto& o) { return uint64_t(o.BindingId) == binding; });
	auto replacement = *original;
	replacement.Code = code;
	if (!m_Asset.FindSameContextConflicts(map->Context, replacement, original->Id).empty())
	{
		error = "Key already assigned in this context";
		return false;
	}
	if (code != original->Code)
	{
		next.Overrides.push_back({ original->DeviceScheme, original->Id, replacement });
	}
	auto effective = m_Defaults.ApplyOverrides(next);
	if (!next.SaveToFile(path, &error)) return false;
	m_Asset = std::move(effective);
	m_Overrides = std::move(next);
	Reset();
	return true;
}

std::span<const ActionSample> InputActionRuntime::Evaluate(const ActionFrame& frame, uint64_t mapID)
{
	const auto& s = frame.Snapshot;
	const auto& pad = frame.Pad;
	const double now = frame.Time;
	const bool unplugged = m_Connected && !pad.Connected;
	const bool changed = m_Map && m_Map != mapID;
	const bool resumed = !m_Focused && frame.Focused;
	const bool reconnected = (m_Map || m_SuppressJoin) && !m_Connected && pad.Connected;
	if (frame.Focused && pad.Connected) m_SuppressJoin=false;
	m_Samples.clear();
	if (changed || !frame.Focused || unplugged)
	{
		for (auto [id, active] : m_Held)
			if (active) m_Samples.push_back({ id, 0, 0, now, 0, 0, 0, ActionSample::Canceled });
		std::ranges::sort(m_Samples, {}, &ActionSample::Action);
		m_Interactions.clear();
		m_Pending.clear();
		m_Held.clear();
	}
	m_Map = mapID;
	m_Focused = frame.Focused && !unplugged;
	const bool connected = !m_Connected && pad.Connected;
	m_Connected = pad.Connected;
	const auto* map = m_Asset.FindMapById(UUID(mapID));
	if (!map || !frame.Focused || unplugged) return m_Samples;
	auto held = [&](Kind kind, uint32_t code) {
		if (kind == Kind::GamepadButton)
			return pad.Connected && code < pad.Buttons.size() && pad.Buttons[code];
		return !m_Slot && s.IsHeld(kind == Kind::Key ? Device::Keyboard : Device::Mouse, code);
	};
	auto modifiers = [&](const InputBindingDef& b) {
		return std::all_of(b.Modifiers.begin(), b.Modifiers.end(),
			[&](const auto& m) { return held(m.Kind, m.Code); });
	};
	for (const auto& action : map->Actions)
	{
		const uint64_t id = action.Id;
		ActionSample result{ id };
		bool active = false, performed = false;
		double recent = -1e15;
		const bool wasHeld = m_Held[id];
		for (const auto& b : action.Bindings)
		{
			if (m_Slot && b.DeviceScheme != InputDeviceScheme::Gamepad) continue;
			auto& state = m_Interactions[b.Id];
			glm::vec2 v(0);
			bool pulse = false;
			switch (b.Kind)
			{
			case Kind::Key: case Kind::MouseButton: case Kind::GamepadButton:
				v.x = held(b.Kind, b.Code) ? 1.f : 0.f;
				pulse = b.Kind == Kind::GamepadButton ? pad.Connected && s.GamepadButtonsPressed[m_Slot][b.Code]
					: s.WasPressed(b.Kind == Kind::Key ? Device::Keyboard : Device::Mouse, b.Code);
				break;
			case Kind::Composite2D:
				v = { float(s.KeysHeld[b.CompositeRight] - s.KeysHeld[b.CompositeLeft]),
					float(s.KeysHeld[b.CompositeUp] - s.KeysHeld[b.CompositeDown]) };
				if (glm::length(v) > 1) v = glm::normalize(v);
				break;
			case Kind::MouseDelta2D: v = frame.Mouse; break;
			case Kind::MouseDeltaX: v.x = frame.Mouse.x; break;
			case Kind::MouseDeltaY: v.x = frame.Mouse.y; break;
			case Kind::MouseWheelX: v.x = frame.Wheel.x; break;
			case Kind::MouseWheelY: v.x = frame.Wheel.y; break;
			case Kind::GamepadAxis: if (pad.Connected) v.x = pad.Axes[b.Code]; break;
			case Kind::GamepadStick2D:
				if (pad.Connected) v = { pad.Axes[2*b.Code], -pad.Axes[2*b.Code+1] };
				break;
			case Kind::TouchTap:
				for (auto& t : s.TouchEvents)
					pulse |= t.Phase == InputEventQueue::TouchPhase::Began && t.Owner != InputEventQueue::TouchCaptureOwner::UI;
				break;
			case Kind::TouchVirtualStick:
				for (auto& t : s.ActiveTouches)
					if (t.Owner == InputEventQueue::TouchCaptureOwner::VirtualJoystick)
					{
						v = glm::vec2(t.X-t.StartX, t.StartY-t.Y) / float(std::max(1u, b.Code));
						break;
					}
				break;
			}
			if (b.DeviceScheme == InputDeviceScheme::Gamepad || b.Kind == Kind::TouchVirtualStick)
			{
				float length = glm::length(v);
				if (length <= b.DeadZone) v = {};
				else v *= (std::min(1.f, length) - b.DeadZone) / ((1 - b.DeadZone) * length);
			}
			v *= b.Scale;
			const bool button = action.Type == InputActionValueType::Button;
			bool down = glm::length(v) >= action.PressPoint;
			if (!down) state.Blocked = false;
			bool allowed = modifiers(b);
			if (map->ConsumesInput && allowed && b.Modifiers.empty() && (down || pulse))
				for (const auto& other : map->Actions)
					for (const auto& chord : other.Bindings)
						if (!chord.Modifiers.empty() && chord.Code == b.Code && chord.Kind == b.Kind && modifiers(chord))
							allowed = false;
			if (button && (!allowed || (changed && !pulse) || resumed || unplugged ||
				(connected && b.DeviceScheme == InputDeviceScheme::Gamepad && (reconnected || !pulse))))
			{
				state.Blocked = down;
				pulse = false;
			}
			if (!allowed || state.Blocked)
			{
				state.Down = state.Performed = false;
				continue;
			}
			bool fire = false;
			const bool start = !state.Down && (down || pulse);
			if (start)
			{
				state.Changed = state.Start = now;
				state.Performed = false;
				fire = b.Interaction == InteractionKind::Press;
			}
			if (b.Interaction == InteractionKind::Hold && (down || state.Down))
			{
				result.Progress = std::max(result.Progress, float(std::min(1.0, (now-state.Start)/std::max(1e-6f,b.HoldMinDuration))));
				fire = !state.Performed && now - state.Start >= b.HoldMinDuration;
			}
			if (!down && (state.Down || start) && now - state.Start <= b.TapMaxDuration)
			{
				if (b.Interaction == InteractionKind::Tap) fire = true;
				if (b.Interaction == InteractionKind::DoubleTap)
				{
					fire = now - state.LastTap <= b.DoubleTapMaxGap;
					state.LastTap = fire ? -1e10 : now;
				}
			}
			state.Performed |= fire;
			state.Down = down;
			active |= down && state.Performed;
			if (fire && !performed) result.Binding = b.Id;
			performed |= fire;
			if (button && !state.Performed) v = {};
			const bool wins = action.Arbitration == InputDeviceArbitration::MostRecentActive
				? glm::length(v) > 0 && state.Changed > recent : glm::length(v) > std::hypot(result.X, result.Y);
			if (wins)
			{
				result.X = v.x;
				result.Y = v.y;
				recent = state.Changed;
				if (!performed) result.Binding = b.Id;
			}
		}
		auto& q = m_Pending[id];
		while (!q.empty() && now - q.front().Time > 0.25) q.pop_front();
		if (!wasHeld && performed)
		{
			result.Flags |= ActionSample::Pressed;
			if (q.size() == 16) { q.pop_front(); ++m_Dropped; }
			q.push_back({ ++m_Sequence, now, result.Binding });
		}
		if (active) result.Flags |= ActionSample::Held;
		else if (wasHeld || performed) result.Flags |= ActionSample::Released;
		if (!q.empty())
		{
			result.Sequence = q.front().Sequence;
			result.SourceTime = q.front().Time;
			result.Binding = q.front().Binding;
		}
		m_Held[id] = active;
		m_Samples.push_back(result);
	}
	return m_Samples;
}

bool ActionRecording::Record(InputActionRuntime& player, const ActionFrame& frame, uint64_t map)
{
	if (Steps.size() >= 4096) return false;
	auto samples = player.Evaluate(frame, map);
	Steps.push_back({ frame, map, { samples.begin(), samples.end() } });
	return true;
}

size_t ActionRecording::Compare(InputActionRuntime player) const
{
	for (size_t i = 0; i < Steps.size(); ++i)
	{
		auto& step = Steps[i];
		if (!std::ranges::equal(step.Expected, player.Evaluate(step.Frame, step.Map))) return i;
		for (auto [id, seq] : step.After)
		{
			if (!id) player.Reset();
			else if (!seq) player.Clear(id);
			else if (!player.Confirm(id,seq)) return i;
		}
	}
	return Steps.size();
}
}
