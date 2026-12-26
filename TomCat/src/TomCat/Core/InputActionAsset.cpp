#include "tcpch.h"
#include "TomCat/Core/InputActionAsset.h"
#include "TomCat/Core/KeyCodes.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <unordered_set>
#include "TomCat/Utils/FileSystemUtils.h"
#include <sstream>

namespace TomCat {

	namespace {

		bool AtomicWriteTextFile(const std::filesystem::path& path, const std::string& content, std::string* error)
		{
			std::string detail;
			std::error_code ec;
			if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
			bool ok = FileSystem::WriteFileAtomically(path, content, detail);
			if (!ok && error) *error = detail;
			return ok;
		}

		InputActionValueType ValueTypeFromString(const std::string& s)
		{
			if (s == "Axis1D") return InputActionValueType::Axis1D;
			if (s == "Axis2D") return InputActionValueType::Axis2D;
			if (s == "Button") return InputActionValueType::Button;
			throw std::invalid_argument("Invalid InputActionValueType: " + s);
		}

		InputBindingKind BindingKindFromString(const std::string& s)
		{
			if (s == "MouseButton") return InputBindingKind::MouseButton;
			if (s == "MouseWheelX") return InputBindingKind::MouseWheelX;
			if (s == "MouseWheelY") return InputBindingKind::MouseWheelY;
			if (s == "MouseDeltaX") return InputBindingKind::MouseDeltaX;
			if (s == "MouseDeltaY") return InputBindingKind::MouseDeltaY;
			if (s == "MouseDelta2D") return InputBindingKind::MouseDelta2D;
			if (s == "GamepadButton") return InputBindingKind::GamepadButton;
			if (s == "GamepadAxis") return InputBindingKind::GamepadAxis;
			if (s == "GamepadStick2D") return InputBindingKind::GamepadStick2D;
			if (s == "Composite2D") return InputBindingKind::Composite2D;
			if (s == "TouchTap") return InputBindingKind::TouchTap;
			if (s == "TouchVirtualStick") return InputBindingKind::TouchVirtualStick;
			if (s == "Key") return InputBindingKind::Key;
			throw std::invalid_argument("Invalid InputBindingKind: " + s);
		}

		InputInteractionKind InteractionFromString(const std::string& s)
		{
			if (s == "Tap") return InputInteractionKind::Tap;
			if (s == "Hold") return InputInteractionKind::Hold;
			if (s == "DoubleTap") return InputInteractionKind::DoubleTap;
			if (s == "Press") return InputInteractionKind::Press;
			throw std::invalid_argument("Invalid InputInteractionKind: " + s);
		}

		InputDeviceScheme SchemeFromString(const std::string& s)
		{
			if (s == "Gamepad") return InputDeviceScheme::Gamepad;
			if (s == "Touch") return InputDeviceScheme::Touch;
			if (s == "KeyboardMouse") return InputDeviceScheme::KeyboardMouse;
			throw std::invalid_argument("Invalid InputDeviceScheme: " + s);
		}

		InputDeviceArbitration ArbitrationFromString(const std::string& s)
		{
			if (s == "MostRecentActive") return InputDeviceArbitration::MostRecentActive;
			if (s == "MaxMagnitude") return InputDeviceArbitration::MaxMagnitude;
			throw std::invalid_argument("Invalid InputDeviceArbitration: " + s);
		}

		void EmitBinding(YAML::Emitter& out, const InputBindingDef& b)
		{
			out << YAML::BeginMap;
			out << YAML::Key << "id" << YAML::Value << static_cast<uint64_t>(b.Id);
			out << YAML::Key << "deviceScheme" << YAML::Value << InputDeviceSchemeToString(b.DeviceScheme);
			out << YAML::Key << "kind" << YAML::Value << InputBindingKindToString(b.Kind);
			out << YAML::Key << "code" << YAML::Value << b.Code;
			out << YAML::Key << "gamepad" << YAML::Value << b.Gamepad;
			out << YAML::Key << "scale" << YAML::Value << b.Scale;
			out << YAML::Key << "deadZone" << YAML::Value << b.DeadZone;
			if (b.Kind == InputBindingKind::Composite2D)
			{
				out << YAML::Key << "compositeUp" << YAML::Value << b.CompositeUp;
				out << YAML::Key << "compositeDown" << YAML::Value << b.CompositeDown;
				out << YAML::Key << "compositeLeft" << YAML::Value << b.CompositeLeft;
				out << YAML::Key << "compositeRight" << YAML::Value << b.CompositeRight;
			}
			if (!b.Modifiers.empty())
			{
				out << YAML::Key << "modifiers" << YAML::Value << YAML::BeginSeq;
				for (const InputControlRef& m : b.Modifiers)
				{
					out << YAML::BeginMap;
					out << YAML::Key << "kind" << YAML::Value << InputBindingKindToString(m.Kind);
					out << YAML::Key << "code" << YAML::Value << m.Code;
					out << YAML::Key << "gamepad" << YAML::Value << m.Gamepad;
					out << YAML::EndMap;
				}
				out << YAML::EndSeq;
			}
			out << YAML::Key << "interaction" << YAML::Value << InputInteractionKindToString(b.Interaction);
			out << YAML::Key << "tapMaxDuration" << YAML::Value << b.TapMaxDuration;
			out << YAML::Key << "holdMinDuration" << YAML::Value << b.HoldMinDuration;
			out << YAML::Key << "doubleTapMaxGap" << YAML::Value << b.DoubleTapMaxGap;
			out << YAML::EndMap;
		}

		bool ParseBinding(const YAML::Node& node, InputBindingDef& b)
		{
			if (!node.IsMap())
				return false;
			if (node["id"]) b.Id = UUID(node["id"].as<uint64_t>());
			if (node["deviceScheme"]) b.DeviceScheme = SchemeFromString(node["deviceScheme"].as<std::string>());
			if (node["kind"]) b.Kind = BindingKindFromString(node["kind"].as<std::string>());
			if (node["code"]) b.Code = node["code"].as<uint32_t>();
			if (node["gamepad"]) b.Gamepad = node["gamepad"].as<uint32_t>();
			if (node["scale"]) b.Scale = node["scale"].as<float>();
			if (node["deadZone"]) b.DeadZone = node["deadZone"].as<float>();
			if (node["compositeUp"]) b.CompositeUp = node["compositeUp"].as<uint32_t>();
			if (node["compositeDown"]) b.CompositeDown = node["compositeDown"].as<uint32_t>();
			if (node["compositeLeft"]) b.CompositeLeft = node["compositeLeft"].as<uint32_t>();
			if (node["compositeRight"]) b.CompositeRight = node["compositeRight"].as<uint32_t>();
			b.Modifiers.clear();
			if (node["modifiers"] && !node["modifiers"].IsNull() && !node["modifiers"].IsSequence()) return false;
			if (node["modifiers"] && node["modifiers"].IsSequence())
			{
				for (const auto& m : node["modifiers"])
				{
					InputControlRef ref;
					if (m["kind"]) ref.Kind = BindingKindFromString(m["kind"].as<std::string>());
					if (m["code"]) ref.Code = m["code"].as<uint32_t>();
					if (m["gamepad"]) ref.Gamepad = m["gamepad"].as<uint32_t>();
					b.Modifiers.push_back(ref);
				}
			}
			if (node["interaction"]) b.Interaction = InteractionFromString(node["interaction"].as<std::string>());
			if (node["tapMaxDuration"]) b.TapMaxDuration = node["tapMaxDuration"].as<float>();
			if (node["holdMinDuration"]) b.HoldMinDuration = node["holdMinDuration"].as<float>();
			if (node["doubleTapMaxGap"]) b.DoubleTapMaxGap = node["doubleTapMaxGap"].as<float>();
			return b.IsValid();
		}

		bool IsModifierKey(uint32_t key)
		{
			return key == static_cast<uint32_t>(Key::LeftShift)
				|| key == static_cast<uint32_t>(Key::RightShift)
				|| key == static_cast<uint32_t>(Key::LeftControl)
				|| key == static_cast<uint32_t>(Key::RightControl)
				|| key == static_cast<uint32_t>(Key::LeftAlt)
				|| key == static_cast<uint32_t>(Key::RightAlt);
		}

	} // namespace

	const char* InputActionValueTypeToString(InputActionValueType type)
	{
		switch (type)
		{
			case InputActionValueType::Button: return "Button";
			case InputActionValueType::Axis1D: return "Axis1D";
			case InputActionValueType::Axis2D: return "Axis2D";
		}
		return "Button";
	}

	const char* InputBindingKindToString(InputBindingKind kind)
	{
		switch (kind)
		{
			case InputBindingKind::Key: return "Key";
			case InputBindingKind::MouseButton: return "MouseButton";
			case InputBindingKind::MouseWheelX: return "MouseWheelX";
			case InputBindingKind::MouseWheelY: return "MouseWheelY";
			case InputBindingKind::MouseDeltaX: return "MouseDeltaX";
			case InputBindingKind::MouseDeltaY: return "MouseDeltaY";
			case InputBindingKind::MouseDelta2D: return "MouseDelta2D";
			case InputBindingKind::GamepadButton: return "GamepadButton";
			case InputBindingKind::GamepadAxis: return "GamepadAxis";
			case InputBindingKind::GamepadStick2D: return "GamepadStick2D";
			case InputBindingKind::Composite2D: return "Composite2D";
			case InputBindingKind::TouchTap: return "TouchTap";
			case InputBindingKind::TouchVirtualStick: return "TouchVirtualStick";
		}
		return "Key";
	}

	const char* InputInteractionKindToString(InputInteractionKind kind)
	{
		switch (kind)
		{
			case InputInteractionKind::Press: return "Press";
			case InputInteractionKind::Tap: return "Tap";
			case InputInteractionKind::Hold: return "Hold";
			case InputInteractionKind::DoubleTap: return "DoubleTap";
		}
		return "Press";
	}

	const char* InputDeviceSchemeToString(InputDeviceScheme scheme)
	{
		switch (scheme)
		{
			case InputDeviceScheme::KeyboardMouse: return "KeyboardMouse";
			case InputDeviceScheme::Gamepad: return "Gamepad";
			case InputDeviceScheme::Touch: return "Touch";
		}
		return "KeyboardMouse";
	}

	const char* InputDeviceArbitrationToString(InputDeviceArbitration policy)
	{
		switch (policy)
		{
			case InputDeviceArbitration::MaxMagnitude: return "MaxMagnitude";
			case InputDeviceArbitration::MostRecentActive: return "MostRecentActive";
		}
		return "MaxMagnitude";
	}

	std::string FormatInputBindingLabel(const InputBindingDef& binding)
	{
		std::string prefix;
		for (const InputControlRef& mod : binding.Modifiers)
		{
			if (mod.Kind == InputBindingKind::Key)
			{
				if (mod.Code == static_cast<uint32_t>(Key::LeftShift) || mod.Code == static_cast<uint32_t>(Key::RightShift))
					prefix += "Shift+";
				else if (mod.Code == static_cast<uint32_t>(Key::LeftControl) || mod.Code == static_cast<uint32_t>(Key::RightControl))
					prefix += "Ctrl+";
				else if (mod.Code == static_cast<uint32_t>(Key::LeftAlt) || mod.Code == static_cast<uint32_t>(Key::RightAlt))
					prefix += "Alt+";
				else
					prefix += "Key(" + std::to_string(mod.Code) + ")+";
			}
			else
			{
				prefix += std::string(InputBindingKindToString(mod.Kind)) + "(" + std::to_string(mod.Code) + ")+";
			}
		}

		switch (binding.Kind)
		{
			case InputBindingKind::Key:
				if (binding.Code >= 32 && binding.Code <= 126)
					return prefix + std::string(1, static_cast<char>(binding.Code));
				return prefix + "Key " + std::to_string(binding.Code);
			case InputBindingKind::MouseButton:
				return prefix + "Mouse " + std::to_string(binding.Code);
			case InputBindingKind::GamepadButton:
				return prefix + "Pad" + std::to_string(binding.Gamepad) + " Btn " + std::to_string(binding.Code);
			case InputBindingKind::GamepadAxis:
				return prefix + "Pad" + std::to_string(binding.Gamepad) + " Axis " + std::to_string(binding.Code);
			case InputBindingKind::GamepadStick2D:
				return prefix + "Pad" + std::to_string(binding.Gamepad) + (binding.Code == 0 ? " LeftStick" : " RightStick");
			case InputBindingKind::Composite2D:
				return prefix + "2D(" + std::to_string(binding.CompositeUp) + "/"
					+ std::to_string(binding.CompositeDown) + "/"
					+ std::to_string(binding.CompositeLeft) + "/"
					+ std::to_string(binding.CompositeRight) + ")";
			default:
				return prefix + InputBindingKindToString(binding.Kind);
		}
	}

	bool InputBindingDef::IsValid() const
	{
		if (!std::isfinite(Scale) || !std::isfinite(DeadZone) || DeadZone < 0.0f || DeadZone >= 1.0f)
			return false;
		for (auto& m : Modifiers)
			if (m.Gamepad >= Input::MaximumGamepads ||
				!(m.Kind == InputBindingKind::Key && m.Code < InputEventQueue::KeyCount ||
				  m.Kind == InputBindingKind::MouseButton && m.Code < InputEventQueue::MouseButtonCount ||
				  m.Kind == InputBindingKind::GamepadButton && m.Code < InputEventQueue::GamepadButtonCount))
				return false;
		for (float t : { TapMaxDuration, HoldMinDuration, DoubleTapMaxGap })
			if (!std::isfinite(t) || t < 0) return false;
		if (Kind == InputBindingKind::GamepadStick2D && Code > 1) return false;
		if (Gamepad >= Input::MaximumGamepads)
			return false;
		switch (Kind)
		{
			case InputBindingKind::Key:
				return Code < InputEventQueue::KeyCount;
			case InputBindingKind::MouseButton:
				return Code < InputEventQueue::MouseButtonCount;
			case InputBindingKind::GamepadButton:
				return Code < InputEventQueue::GamepadButtonCount;
			case InputBindingKind::GamepadAxis:
				return Code < Input::GamepadAxisCount;
			case InputBindingKind::Composite2D:
				return CompositeUp < InputEventQueue::KeyCount
					&& CompositeDown < InputEventQueue::KeyCount
					&& CompositeLeft < InputEventQueue::KeyCount
					&& CompositeRight < InputEventQueue::KeyCount;
			default:
				return true;
		}
	}

	bool InputBindingDef::ControlsEqual(const InputBindingDef& other) const
	{
		if (Kind != other.Kind || Gamepad != other.Gamepad)
			return false;
		if (Kind == InputBindingKind::Composite2D)
		{
			if (CompositeUp != other.CompositeUp || CompositeDown != other.CompositeDown
				|| CompositeLeft != other.CompositeLeft || CompositeRight != other.CompositeRight)
				return false;
		}
		else if (Code != other.Code)
		{
			return false;
		}
		if (Modifiers.size() != other.Modifiers.size())
			return false;
		for (const InputControlRef& m : Modifiers)
		{
			if (std::find(other.Modifiers.begin(), other.Modifiers.end(), m) == other.Modifiers.end())
				return false;
		}
		return true;
	}

	bool InputPlayerOverrideSet::SaveToFile(const std::filesystem::path& path, std::string* error) const
	{
		return AtomicWriteTextFile(path, SerializeToYaml(), error);
	}

	bool InputPlayerOverrideSet::LoadFromFile(const std::filesystem::path& path, std::string* error)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in.is_open())
		{
			if (error) *error = "Failed to open input override file: " + path.string();
			return false;
		}
		std::ostringstream ss;
		ss << in.rdbuf();
		return DeserializeFromYaml(ss.str(), error);
	}

	std::string InputPlayerOverrideSet::SerializeToYaml() const
	{
		YAML::Emitter out;
		out << YAML::BeginMap;
		out << YAML::Key << "schema" << YAML::Value << SchemaVersion;
		out << YAML::Key << "overrides" << YAML::Value << YAML::BeginSeq;
		for (const auto& entry : Overrides)
		{
			out << YAML::BeginMap;
			out << YAML::Key << "deviceScheme" << YAML::Value << InputDeviceSchemeToString(entry.DeviceScheme);
			out << YAML::Key << "bindingId" << YAML::Value << static_cast<uint64_t>(entry.BindingId);
			out << YAML::Key << "replacement" << YAML::Value;
			EmitBinding(out, entry.Replacement);
			out << YAML::EndMap;
		}
		out << YAML::EndSeq;
		out << YAML::EndMap;
		return out.c_str();
	}

	bool InputPlayerOverrideSet::DeserializeFromYaml(const std::string& yaml, std::string* error)
	{
		try
		{
			YAML::Node root = YAML::Load(yaml);
			if (!root.IsMap() || !root["schema"])
			{
				if (error) *error = "Invalid override file: missing schema.";
				return false;
			}
			if (root["schema"].as<uint32_t>() != 2 || !root["overrides"].IsSequence())
				throw std::invalid_argument("Expected schema 2 overrides.");
			InputPlayerOverrideSet parsed;
			std::unordered_set<uint64_t> ids;
			if (root["overrides"] && root["overrides"].IsSequence())
			{
				for (const auto& item : root["overrides"])
				{
					InputPlayerOverrideEntry entry;
					if (item["deviceScheme"]) entry.DeviceScheme = SchemeFromString(item["deviceScheme"].as<std::string>());
					if (item["bindingId"]) entry.BindingId = UUID(item["bindingId"].as<uint64_t>());
					if (!item["replacement"] || !ParseBinding(item["replacement"], entry.Replacement))
					{
						if (error) *error = "Invalid replacement binding in overrides.";
						return false;
					}
					if (!uint64_t(entry.BindingId) || !ids.insert(entry.BindingId).second)
						throw std::invalid_argument("Missing or duplicate binding ID.");
					parsed.Overrides.push_back(std::move(entry));
				}
			}
			*this = std::move(parsed);
			return true;
		}
		catch (const std::exception& ex)
		{
			if (error) *error = ex.what();
			return false;
		}
	}

	InputActionAsset InputActionAsset::CreateDefault()
	{
		InputActionAsset asset;
		asset.Name = "DefaultInputActions";

		InputActionMapDef gameplay;
		gameplay.Name = "Gameplay";
		gameplay.Context = "Gameplay";
		gameplay.Priority = 0;

		InputActionDef move;
		move.Name = "Move";
		move.Type = InputActionValueType::Axis2D;
		InputBindingDef wasd;
		wasd.Kind = InputBindingKind::Composite2D;
		wasd.DeviceScheme = InputDeviceScheme::KeyboardMouse;
		wasd.CompositeUp = static_cast<uint32_t>(Key::W);
		wasd.CompositeDown = static_cast<uint32_t>(Key::S);
		wasd.CompositeLeft = static_cast<uint32_t>(Key::A);
		wasd.CompositeRight = static_cast<uint32_t>(Key::D);
		move.Bindings.push_back(wasd);

		InputBindingDef stick;
		stick.Kind = InputBindingKind::GamepadStick2D;
		stick.DeviceScheme = InputDeviceScheme::Gamepad;
		stick.Code = 0;
		stick.DeadZone = 0.15f;
		move.Bindings.push_back(stick);
		gameplay.Actions.push_back(std::move(move));

		InputActionDef jump;
		jump.Name = "Jump";
		jump.Type = InputActionValueType::Button;
		InputBindingDef space;
		space.Kind = InputBindingKind::Key;
		space.Code = static_cast<uint32_t>(Key::Space);
		jump.Bindings.push_back(space);
		InputBindingDef padA;
		padA.Kind = InputBindingKind::GamepadButton;
		padA.DeviceScheme = InputDeviceScheme::Gamepad;
		padA.Code = 0;
		jump.Bindings.push_back(padA);
		gameplay.Actions.push_back(std::move(jump));

		InputActionDef interact;
		interact.Name = "Interact";
		interact.Type = InputActionValueType::Button;
		InputBindingDef keyE;
		keyE.Kind = InputBindingKind::Key;
		keyE.Code = static_cast<uint32_t>(Key::E);
		interact.Bindings.push_back(keyE);
		gameplay.Actions.push_back(std::move(interact));

		asset.Maps.push_back(std::move(gameplay));

		InputActionMapDef ui;
		ui.Name = "UI";
		ui.Context = "UI";
		ui.Priority = 100;

		InputActionDef submit;
		submit.Name = "Submit";
		submit.Type = InputActionValueType::Button;
		InputBindingDef enter;
		enter.Kind = InputBindingKind::Key;
		enter.Code = static_cast<uint32_t>(Key::Enter);
		submit.Bindings.push_back(enter);
		ui.Actions.push_back(std::move(submit));

		InputActionDef cancel;
		cancel.Name = "Cancel";
		cancel.Type = InputActionValueType::Button;
		InputBindingDef esc;
		esc.Kind = InputBindingKind::Key;
		esc.Code = static_cast<uint32_t>(Key::Escape);
		cancel.Bindings.push_back(esc);
		ui.Actions.push_back(std::move(cancel));

		asset.Maps.push_back(std::move(ui));
		return asset;
	}

	InputActionMapDef* InputActionAsset::FindMapById(UUID id)
	{
		for (auto& m : Maps)
			if (m.Id == id)
				return &m;
		return nullptr;
	}

	const InputActionMapDef* InputActionAsset::FindMapById(UUID id) const
	{
		for (const auto& m : Maps)
			if (m.Id == id)
				return &m;
		return nullptr;
	}

	InputActionMapDef* InputActionAsset::FindMapByName(const std::string& name)
	{
		for (auto& m : Maps)
			if (m.Name == name)
				return &m;
		return nullptr;
	}

	const InputActionMapDef* InputActionAsset::FindMapByName(const std::string& name) const
	{
		for (const auto& m : Maps)
			if (m.Name == name)
				return &m;
		return nullptr;
	}

	InputActionDef* InputActionAsset::FindActionById(UUID id, InputActionMapDef** outMap)
	{
		for (auto& m : Maps)
		{
			for (auto& a : m.Actions)
			{
				if (a.Id == id)
				{
					if (outMap) *outMap = &m;
					return &a;
				}
			}
		}
		return nullptr;
	}

	InputBindingDef* InputActionAsset::FindBindingById(UUID id, InputActionMapDef** outMap, InputActionDef** outAction)
	{
		for (auto& m : Maps)
		{
			for (auto& a : m.Actions)
			{
				for (auto& b : a.Bindings)
				{
					if (b.Id == id)
					{
						if (outMap) *outMap = &m;
						if (outAction) *outAction = &a;
						return &b;
					}
				}
			}
		}
		return nullptr;
	}

	const InputBindingDef* InputActionAsset::FindBindingById(UUID id) const
	{
		for (const auto& m : Maps)
			for (const auto& a : m.Actions)
				for (const auto& b : a.Bindings)
					if (b.Id == id)
						return &b;
		return nullptr;
	}

	InputActionAsset InputActionAsset::ApplyOverrides(const InputPlayerOverrideSet& overrides) const
	{
		InputActionAsset result = *this;
		for (const auto& entry : overrides.Overrides)
		{
			if (!entry.Replacement.IsValid())
				continue;
			if (InputBindingDef* target = result.FindBindingById(entry.BindingId))
			{
				// Player remaps own controls only. Project timing and processor changes still apply.
				const auto& b = entry.Replacement;
				if (target->DeviceScheme != entry.DeviceScheme || b.DeviceScheme != entry.DeviceScheme) continue;
				target->Kind = b.Kind;
				target->Code = b.Code;
				target->Gamepad = b.Gamepad;
				target->Modifiers = b.Modifiers;
				target->CompositeUp = b.CompositeUp;
				target->CompositeDown = b.CompositeDown;
				target->CompositeLeft = b.CompositeLeft;
				target->CompositeRight = b.CompositeRight;
			}
		}
		return result;
	}

	bool InputActionAsset::ResetBindingFromDefault(const InputActionAsset& defaults, UUID bindingId)
	{
		const InputBindingDef* def = defaults.FindBindingById(bindingId);
		InputBindingDef* target = FindBindingById(bindingId);
		if (!def || !target)
			return false;
		*target = *def;
		return true;
	}

	std::vector<InputBindingConflict> InputActionAsset::FindSameContextConflicts(
		const std::string& context,
		const InputBindingDef& candidate,
		UUID excludeBindingId) const
	{
		std::vector<InputBindingConflict> conflicts;
		for (const auto& m : Maps)
		{
			if (m.Context != context)
				continue;
			for (const auto& a : m.Actions)
			{
				for (const auto& b : a.Bindings)
				{
					if (b.Id == excludeBindingId)
						continue;
					const bool movementKey = b.Kind == InputBindingKind::Composite2D &&
						candidate.Kind == InputBindingKind::Key && candidate.Modifiers.empty() &&
						(b.CompositeUp == candidate.Code || b.CompositeDown == candidate.Code ||
						 b.CompositeLeft == candidate.Code || b.CompositeRight == candidate.Code);
					if (movementKey || b.ControlsEqual(candidate))
					{
						conflicts.push_back({ m.Id, m.Name, a.Id, a.Name, b.Id });
					}
				}
			}
		}
		return conflicts;
	}

	InputSchema1MigrationResult InputActionAsset::MigrateSchema1Rebinds(const std::string& schema1JsonOrYaml) const
	{
		InputSchema1MigrationResult result;
		try
		{
			YAML::Node root = YAML::Load(schema1JsonOrYaml);
			if (!root.IsMap() || !root["schema"] || root["schema"].as<int>() != 1 || !root["map"] || !root["actions"])
			{
				result.Error = "Not a valid Schema 1 input rebind document.";
				return result;
			}
			const std::string mapName = root["map"].as<std::string>();
			std::vector<const InputActionMapDef*> matchingMaps;
			for (const auto& m : Maps)
				if (m.Name == mapName)
					matchingMaps.push_back(&m);

			if (matchingMaps.size() != 1)
			{
				result.Conflicts.push_back({ mapName, "", -1,
					matchingMaps.empty() ? "Map not found in asset." : "Multiple maps share the same name." });
				result.Error = "Ambiguous or missing map during Schema 1 migration.";
				return result;
			}
			const InputActionMapDef* map = matchingMaps[0];

			for (const auto& actNode : root["actions"])
			{
				const std::string actionName = actNode["name"] ? actNode["name"].as<std::string>() : "";
				std::vector<const InputActionDef*> matchingActions;
				for (const auto& a : map->Actions)
					if (a.Name == actionName)
						matchingActions.push_back(&a);

				if (matchingActions.size() != 1)
				{
					result.Conflicts.push_back({ mapName, actionName, -1,
						matchingActions.empty() ? "Action not found in map." : "Multiple actions share the same name." });
					continue;
				}
				const InputActionDef* action = matchingActions[0];
				if (!actNode["bindings"] || !actNode["bindings"].IsSequence())
					continue;

				int idx = 0;
				for (const auto& bNode : actNode["bindings"])
				{
					if (idx >= static_cast<int>(action->Bindings.size()))
					{
						result.Conflicts.push_back({ mapName, actionName, idx,
							"Binding slot index out of bounds in target action." });
						++idx;
						continue;
					}
					InputBindingDef replacement = action->Bindings[static_cast<size_t>(idx)];
					if (!ParseBinding(bNode, replacement) ||
						replacement.DeviceScheme != action->Bindings[size_t(idx)].DeviceScheme ||
						replacement.Kind != action->Bindings[size_t(idx)].Kind)
					{
						result.Conflicts.push_back({ mapName, actionName, idx,
							"Invalid legacy binding payload." });
						++idx;
						continue;
					}
					replacement.Id = action->Bindings[static_cast<size_t>(idx)].Id;
					result.Overrides.Overrides.push_back({ replacement.DeviceScheme, replacement.Id, replacement });
					++result.MigratedBindings;
					++idx;
				}
			}

			result.Succeeded = result.Conflicts.empty();
			if (!result.Succeeded)
				result.Error = "Schema 1 migration had unresolved conflicts; original file should be preserved.";
			return result;
		}
		catch (const std::exception& ex)
		{
			result.Error = ex.what();
			return result;
		}
	}

	std::string InputActionAsset::SerializeToYaml() const
	{
		YAML::Emitter out;
		out << YAML::BeginMap;
		out << YAML::Key << "schema" << YAML::Value << SchemaVersion;
		out << YAML::Key << "name" << YAML::Value << Name;
		out << YAML::Key << "maps" << YAML::Value << YAML::BeginSeq;
		for (const auto& m : Maps)
		{
			out << YAML::BeginMap;
			out << YAML::Key << "id" << YAML::Value << static_cast<uint64_t>(m.Id);
			out << YAML::Key << "name" << YAML::Value << m.Name;
			out << YAML::Key << "context" << YAML::Value << m.Context;
			out << YAML::Key << "priority" << YAML::Value << m.Priority;
			out << YAML::Key << "consumesInput" << YAML::Value << m.ConsumesInput;
			out << YAML::Key << "actions" << YAML::Value << YAML::BeginSeq;
			for (const auto& a : m.Actions)
			{
				out << YAML::BeginMap;
				out << YAML::Key << "id" << YAML::Value << static_cast<uint64_t>(a.Id);
				out << YAML::Key << "name" << YAML::Value << a.Name;
				out << YAML::Key << "type" << YAML::Value << InputActionValueTypeToString(a.Type);
				out << YAML::Key << "pressPoint" << YAML::Value << a.PressPoint;
				out << YAML::Key << "arbitration" << YAML::Value << InputDeviceArbitrationToString(a.Arbitration);
				out << YAML::Key << "bindings" << YAML::Value << YAML::BeginSeq;
				for (const auto& b : a.Bindings)
					EmitBinding(out, b);
				out << YAML::EndSeq;
				out << YAML::EndMap;
			}
			out << YAML::EndSeq;
			out << YAML::EndMap;
		}
		out << YAML::EndSeq;
		out << YAML::EndMap;
		return out.c_str();
	}

	bool InputActionAsset::DeserializeFromYaml(const std::string& yaml, std::string* error)
	{
		try
		{
			YAML::Node root = YAML::Load(yaml);
			if (!root.IsMap() || !root["maps"] || !root["maps"].IsSequence())
			{
				if (error) *error = "Invalid InputActionAsset YAML: missing maps sequence.";
				return false;
			}
			InputActionAsset parsed;
			if (root["schema"].as<uint32_t>() != CurrentSchemaVersion)
				throw std::invalid_argument("Unsupported input schema.");
			std::unordered_set<uint64_t> ids;
			std::unordered_set<std::string> maps;
			auto checkID = [&](const YAML::Node& n) {
				const auto id = n["id"].as<uint64_t>();
				if (!id || !ids.insert(id).second) throw std::invalid_argument("Missing or duplicate input ID.");
			};
			parsed.Name = root["name"] ? root["name"].as<std::string>() : "InputActions";
			for (const auto& mNode : root["maps"])
			{
				InputActionMapDef m;
				if (mNode["id"]) m.Id = UUID(mNode["id"].as<uint64_t>());
				if (mNode["name"]) m.Name = mNode["name"].as<std::string>();
				if (mNode["context"]) m.Context = mNode["context"].as<std::string>();
				if (mNode["priority"]) m.Priority = mNode["priority"].as<int>();
				if (mNode["consumesInput"]) m.ConsumesInput = mNode["consumesInput"].as<bool>();
				checkID(mNode);
				if (!mNode["actions"].IsSequence() || m.Name.empty() || !maps.insert(m.Name).second)
					throw std::invalid_argument("Invalid or duplicate map: " + m.Name);
				std::unordered_set<std::string> actions;
				{
					for (const auto& aNode : mNode["actions"])
					{
						InputActionDef a;
						if (aNode["id"]) a.Id = UUID(aNode["id"].as<uint64_t>());
						if (aNode["name"]) a.Name = aNode["name"].as<std::string>();
						if (aNode["type"]) a.Type = ValueTypeFromString(aNode["type"].as<std::string>());
						if (aNode["pressPoint"]) a.PressPoint = aNode["pressPoint"].as<float>();
						if (aNode["arbitration"]) a.Arbitration = ArbitrationFromString(aNode["arbitration"].as<std::string>());
						checkID(aNode);
						if (!aNode["bindings"].IsSequence() || a.Name.empty() || !actions.insert(a.Name).second ||
							!(a.PressPoint > 0 && a.PressPoint <= 1))
							throw std::invalid_argument("Invalid or duplicate action: " + a.Name);
						{
							for (const auto& bNode : aNode["bindings"])
							{
								InputBindingDef b;
								checkID(bNode);
								if (!bNode["kind"] || !ParseBinding(bNode, b) ||
									((b.Kind == InputBindingKind::Key || b.Kind == InputBindingKind::MouseButton ||
									  b.Kind == InputBindingKind::GamepadButton || b.Kind == InputBindingKind::GamepadAxis) && !bNode["code"]))
								{
									if (error) *error = "Invalid binding in action '" + a.Name + "'.";
									return false;
								}
								a.Bindings.push_back(std::move(b));
							}
						}
						m.Actions.push_back(std::move(a));
					}
				}
				parsed.Maps.push_back(std::move(m));
			}
			*this = std::move(parsed);
			return true;
		}
		catch (const std::exception& ex)
		{
			if (error) *error = ex.what();
			return false;
		}
	}

	bool InputActionAsset::SaveToFile(const std::filesystem::path& path, std::string* error) const
	{
		InputActionAsset validated;
		auto text = SerializeToYaml();
		return validated.DeserializeFromYaml(text, error) && AtomicWriteTextFile(path, text, error);
	}

	bool InputActionAsset::LoadFromFile(const std::filesystem::path& path, std::string* error)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in.is_open())
		{
			if (error) *error = "Failed to open InputActionAsset: " + path.string();
			return false;
		}
		std::ostringstream ss;
		ss << in.rdbuf();
		return DeserializeFromYaml(ss.str(), error);
	}

	// ---- InputActionBuffer ----

	InputActionBuffer::InputActionBuffer(size_t maxCapacity)
		: m_MaxCapacity(std::max<size_t>(1, maxCapacity))
	{
	}

	void InputActionBuffer::SetMaxCapacity(size_t capacity)
	{
		m_MaxCapacity = std::max<size_t>(1, capacity);
	}

	void InputActionBuffer::Enqueue(const std::string& actionName, double sourceTime,
		double maxLifetime, float value, glm::vec2 value2D)
	{
		if (actionName.empty() || !std::isfinite(sourceTime) || !std::isfinite(maxLifetime) || maxLifetime <= 0.0)
			return;
		auto& queue = m_Queues[actionName];
		while (queue.size() >= m_MaxCapacity)
		{
			queue.erase(queue.begin());
			++m_DroppedCount;
		}
		queue.push_back({ m_NextSequence++, sourceTime, sourceTime + maxLifetime, value, value2D });
	}

	bool InputActionBuffer::TryConsumeBuffered(const std::string& actionName, double currentTime,
		double windowSeconds, InputBufferEntry* outEntry)
	{
		if (actionName.empty() || !std::isfinite(currentTime) || !std::isfinite(windowSeconds) || windowSeconds < 0.0)
			return false;
		auto it = m_Queues.find(actionName);
		if (it == m_Queues.end())
			return false;
		auto& queue = it->second;
		const double minAllowedTime = currentTime - windowSeconds;
		for (auto entryIt = queue.begin(); entryIt != queue.end(); )
		{
			if (entryIt->ExpireTime < currentTime)
			{
				entryIt = queue.erase(entryIt);
				continue;
			}
			if (entryIt->SourceTime >= minAllowedTime && entryIt->SourceTime <= currentTime + 1e-6)
			{
				if (outEntry) *outEntry = *entryIt;
				queue.erase(entryIt);
				return true;
			}
			++entryIt;
		}
		return false;
	}

	void InputActionBuffer::PruneExpired(double currentTime)
	{
		if (!std::isfinite(currentTime))
			return;
		for (auto& [name, queue] : m_Queues)
		{
			queue.erase(std::remove_if(queue.begin(), queue.end(),
				[currentTime](const InputBufferEntry& e) { return e.ExpireTime < currentTime; }),
				queue.end());
		}
	}

	void InputActionBuffer::ClearAction(const std::string& actionName)
	{
		m_Queues.erase(actionName);
	}

	void InputActionBuffer::ClearAll()
	{
		m_Queues.clear();
	}

	size_t InputActionBuffer::GetQueuedCount(const std::string& actionName) const
	{
		auto it = m_Queues.find(actionName);
		return it != m_Queues.end() ? it->second.size() : 0;
	}

	// ---- InputDeviceTracker ----

	InputDeviceTracker::InputDeviceTracker(float gamepadAxisHysteresis, double switchCooldownSeconds)
		: m_GamepadAxisHysteresis(std::clamp(gamepadAxisHysteresis, 0.05f, 0.95f))
		, m_SwitchCooldownSeconds(std::max(0.0, switchCooldownSeconds))
	{
	}

	void InputDeviceTracker::Reset(InputDeviceScheme scheme)
	{
		m_ActiveScheme = scheme;
		m_LastSwitchTime = -1000.0;
	}

	void InputDeviceTracker::Update(const InputEventQueue::FrameSnapshot& snapshot,
		const Input::GamepadSnapshot& gamepad0, double currentTime)
	{
		InputDeviceScheme candidate = m_ActiveScheme;
		bool hasCandidate = false;

		if (!snapshot.TouchEvents.empty())
		{
			candidate = InputDeviceScheme::Touch;
			hasCandidate = true;
		}
		else
		{
			for (const auto& ev : snapshot.Events)
			{
				if (ev.Transition != InputEventQueue::Action::Pressed)
					continue;
				if (ev.Source == InputEventQueue::Device::Keyboard || ev.Source == InputEventQueue::Device::Mouse)
				{
					candidate = InputDeviceScheme::KeyboardMouse;
					hasCandidate = true;
					break;
				}
				if (ev.Source == InputEventQueue::Device::GamepadButton)
				{
					candidate = InputDeviceScheme::Gamepad;
					hasCandidate = true;
					break;
				}
			}
			if (!hasCandidate && gamepad0.Connected)
			{
				for (uint32_t axis = 0; axis < 4; ++axis)
				{
					if (std::fabs(gamepad0.Axes[axis]) >= m_GamepadAxisHysteresis)
					{
						candidate = InputDeviceScheme::Gamepad;
						hasCandidate = true;
						break;
					}
				}
			}
		}

		if (hasCandidate && candidate != m_ActiveScheme && (currentTime - m_LastSwitchTime) >= m_SwitchCooldownSeconds)
		{
			m_ActiveScheme = candidate;
			m_LastSwitchTime = currentTime;
		}
	}

	// ---- InteractiveRebindSession ----

	void InteractiveRebindSession::Begin(UUID bindingId, const std::string& context,
		const InputBindingDef& original, double currentTime, double timeoutSeconds)
	{
		m_TargetBindingId = bindingId;
		m_Context = context;
		m_OriginalBinding = original;
		m_CapturedBinding = original;
		m_Conflicts.clear();
		m_StartTime = currentTime;
		m_TimeoutSeconds = std::max(1.0, timeoutSeconds);
		m_State = RebindSessionState::WaitingForRelease;
	}

	void InteractiveRebindSession::Cancel()
	{
		m_State = RebindSessionState::Canceled;
		m_Conflicts.clear();
	}

	RebindSessionState InteractiveRebindSession::Tick(
		const InputEventQueue::FrameSnapshot& snapshot,
		const Input::GamepadSnapshot& gamepad0,
		const InputActionAsset& asset,
		double currentTime)
	{
		if (m_State != RebindSessionState::WaitingForRelease && m_State != RebindSessionState::Listening)
			return m_State;

		if ((currentTime - m_StartTime) > m_TimeoutSeconds)
		{
			m_State = RebindSessionState::TimedOut;
			return m_State;
		}

		if (m_State == RebindSessionState::WaitingForRelease)
		{
			bool originalHeld = false;
			if (m_OriginalBinding.Kind == InputBindingKind::Key)
				originalHeld = snapshot.IsHeld(InputEventQueue::Device::Keyboard, m_OriginalBinding.Code);
			else if (m_OriginalBinding.Kind == InputBindingKind::MouseButton)
				originalHeld = snapshot.IsHeld(InputEventQueue::Device::Mouse, m_OriginalBinding.Code);
			else if (m_OriginalBinding.Kind == InputBindingKind::GamepadButton && gamepad0.Connected
				&& m_OriginalBinding.Code < Input::GamepadButtonCount)
				originalHeld = gamepad0.Buttons[m_OriginalBinding.Code];

			if (!originalHeld)
				m_State = RebindSessionState::Listening;
			return m_State;
		}

		// Listening state: Esc cancels rebind immediately.
		if (snapshot.WasPressed(InputEventQueue::Device::Keyboard, static_cast<uint32_t>(Key::Escape)))
		{
			m_State = RebindSessionState::Canceled;
			return m_State;
		}

		InputBindingDef next = m_OriginalBinding;
		next.Modifiers.clear();
		bool captured = false;

		for (const auto& ev : snapshot.Events)
		{
			if (ev.Transition != InputEventQueue::Action::Pressed)
				continue;
			if (ev.Source == InputEventQueue::Device::Keyboard)
			{
				if (IsModifierKey(ev.Code))
					continue;
				next.Kind = InputBindingKind::Key;
				next.DeviceScheme = InputDeviceScheme::KeyboardMouse;
				next.Code = ev.Code;
				// Record currently held modifiers as chord modifiers.
				for (uint32_t modKey : { static_cast<uint32_t>(Key::LeftShift), static_cast<uint32_t>(Key::LeftControl), static_cast<uint32_t>(Key::LeftAlt),
					static_cast<uint32_t>(Key::RightShift), static_cast<uint32_t>(Key::RightControl), static_cast<uint32_t>(Key::RightAlt) })
				{
					if (snapshot.IsHeld(InputEventQueue::Device::Keyboard, modKey))
						next.Modifiers.push_back({ InputBindingKind::Key, modKey, 0 });
				}
				captured = true;
				break;
			}
			if (ev.Source == InputEventQueue::Device::Mouse)
			{
				next.Kind = InputBindingKind::MouseButton;
				next.DeviceScheme = InputDeviceScheme::KeyboardMouse;
				next.Code = ev.Code;
				captured = true;
				break;
			}
			if (ev.Source == InputEventQueue::Device::GamepadButton)
			{
				next.Kind = InputBindingKind::GamepadButton;
				next.DeviceScheme = InputDeviceScheme::Gamepad;
				next.Code = ev.Code;
				next.Gamepad = ev.DeviceIndex;
				captured = true;
				break;
			}
		}

		if (captured)
		{
			m_CapturedBinding = next;
			m_Conflicts = asset.FindSameContextConflicts(m_Context, m_CapturedBinding, m_TargetBindingId);
			m_State = m_Conflicts.empty() ? RebindSessionState::Applied : RebindSessionState::ConflictPending;
		}
		return m_State;
	}

	bool InteractiveRebindSession::ResolveSwap(InputActionAsset& asset)
	{
		if (m_State != RebindSessionState::ConflictPending && m_State != RebindSessionState::Applied)
			return false;
		InputBindingDef* target = asset.FindBindingById(m_TargetBindingId);
		if (!target)
			return false;
		if (m_Conflicts.size() != 1) return false;
		auto* other = asset.FindBindingById(m_Conflicts.front().BindingId);
		if (!other || other->Kind == InputBindingKind::Composite2D ||
			other->DeviceScheme != m_OriginalBinding.DeviceScheme)
			return false;
		// Exchange only the control, keeping the destination interaction and processors.
		other->Kind = m_OriginalBinding.Kind;
		other->Code = m_OriginalBinding.Code;
		other->Gamepad = m_OriginalBinding.Gamepad;
		other->Modifiers = m_OriginalBinding.Modifiers;
		const UUID targetId = target->Id;
		*target = m_CapturedBinding;
		target->Id = targetId;
		m_State = RebindSessionState::Applied;
		m_Conflicts.clear();
		return true;
	}

	bool InteractiveRebindSession::ResolveReplace(InputActionAsset& asset)
	{
		if (m_State != RebindSessionState::ConflictPending && m_State != RebindSessionState::Applied)
			return false;
		InputBindingDef* target = asset.FindBindingById(m_TargetBindingId);
		if (!target)
			return false;
		const UUID targetId = target->Id;
		*target = m_CapturedBinding;
		target->Id = targetId;
		m_State = RebindSessionState::Applied;
		m_Conflicts.clear();
		return true;
	}

} // namespace TomCat
