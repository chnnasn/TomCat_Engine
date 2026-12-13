#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Core/Input.h"
#include "TomCat/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace TomCat {

	enum class InputActionValueType : uint8_t
	{
		Button = 0,
		Axis1D,
		Axis2D
	};

	enum class InputBindingKind : uint8_t
	{
		Key = 0,
		MouseButton,
		MouseWheelX,
		MouseWheelY,
		MouseDeltaX,
		MouseDeltaY,
		MouseDelta2D,
		GamepadButton,
		GamepadAxis,
		GamepadStick2D,
		Composite2D,
		TouchTap,
		TouchVirtualStick
	};

	enum class InputInteractionKind : uint8_t
	{
		Press = 0,
		Tap,
		Hold,
		DoubleTap
	};

	enum class InputDeviceScheme : uint8_t
	{
		KeyboardMouse = 0,
		Gamepad,
		Touch
	};

	enum class InputDeviceArbitration : uint8_t
	{
		MaxMagnitude = 0,
		MostRecentActive
	};

	struct InputControlRef
	{
		InputBindingKind Kind = InputBindingKind::Key;
		uint32_t Code = 0;
		uint32_t Gamepad = 0;

		bool operator==(const InputControlRef&) const = default;
	};

	struct InputBindingDef
	{
		UUID Id;
		InputDeviceScheme DeviceScheme = InputDeviceScheme::KeyboardMouse;
		InputBindingKind Kind = InputBindingKind::Key;
		uint32_t Code = 0;
		uint32_t Gamepad = 0;
		float Scale = 1.0f;
		float DeadZone = 0.15f;

		// Composite 2D directional controls (WASD / D-pad).
		uint32_t CompositeUp = 0;
		uint32_t CompositeDown = 0;
		uint32_t CompositeLeft = 0;
		uint32_t CompositeRight = 0;

		// Modifier chord controls that must be held when the primary control actuates.
		std::vector<InputControlRef> Modifiers;

		// Interaction timing window configuration.
		InputInteractionKind Interaction = InputInteractionKind::Press;
		float TapMaxDuration = 0.25f;
		float HoldMinDuration = 0.40f;
		float DoubleTapMaxGap = 0.30f;

		bool IsValid() const;
		bool ControlsEqual(const InputBindingDef& other) const;
	};

	struct InputActionDef
	{
		UUID Id;
		std::string Name;
		InputActionValueType Type = InputActionValueType::Button;
		float PressPoint = 0.5f;
		InputDeviceArbitration Arbitration = InputDeviceArbitration::MaxMagnitude;
		std::vector<InputBindingDef> Bindings;
	};

	struct InputActionMapDef
	{
		UUID Id;
		std::string Name;
		std::string Context = "Gameplay";
		int Priority = 0;
		bool ConsumesInput = true;
		std::vector<InputActionDef> Actions;
	};

	struct InputPlayerOverrideEntry
	{
		InputDeviceScheme DeviceScheme = InputDeviceScheme::KeyboardMouse;
		UUID BindingId = UUID(0);
		InputBindingDef Replacement;
	};

	struct InputPlayerOverrideSet
	{
		uint32_t SchemaVersion = 2;
		std::vector<InputPlayerOverrideEntry> Overrides;

		bool SaveToFile(const std::filesystem::path& path, std::string* error = nullptr) const;
		bool LoadFromFile(const std::filesystem::path& path, std::string* error = nullptr);
		std::string SerializeToYaml() const;
		bool DeserializeFromYaml(const std::string& yaml, std::string* error = nullptr);
	};

	struct InputMigrationConflict
	{
		std::string MapName;
		std::string ActionName;
		int BindingIndex = -1;
		std::string Reason;
	};

	struct InputSchema1MigrationResult
	{
		bool Succeeded = false;
		uint32_t MigratedBindings = 0;
		InputPlayerOverrideSet Overrides;
		std::vector<InputMigrationConflict> Conflicts;
		std::string Error;
	};

	struct InputBindingConflict
	{
		UUID MapId = UUID(0);
		std::string MapName;
		UUID ActionId = UUID(0);
		std::string ActionName;
		UUID BindingId = UUID(0);
	};

	class InputActionAsset
	{
	public:
		static constexpr uint32_t CurrentSchemaVersion = 2;

		uint32_t SchemaVersion = CurrentSchemaVersion;
		std::string Name = "DefaultInputActions";
		std::vector<InputActionMapDef> Maps;

		static InputActionAsset CreateDefault();

		InputActionMapDef* FindMapById(UUID id);
		const InputActionMapDef* FindMapById(UUID id) const;
		InputActionMapDef* FindMapByName(const std::string& name);
		const InputActionMapDef* FindMapByName(const std::string& name) const;
		InputActionDef* FindActionById(UUID id, InputActionMapDef** outMap = nullptr);
		InputBindingDef* FindBindingById(UUID id, InputActionMapDef** outMap = nullptr, InputActionDef** outAction = nullptr);
		const InputBindingDef* FindBindingById(UUID id) const;

		// Applies player overrides by stable binding ID onto a copy of this asset.
		InputActionAsset ApplyOverrides(const InputPlayerOverrideSet& overrides) const;

		// Resets one binding back to the default asset's binding by stable ID.
		bool ResetBindingFromDefault(const InputActionAsset& defaults, UUID bindingId);

		// Finds bindings in the same Context that share the exact same control + modifiers.
		std::vector<InputBindingConflict> FindSameContextConflicts(
			const std::string& context,
			const InputBindingDef& candidate,
			UUID excludeBindingId = UUID(0)) const;

		// Migrates legacy Schema 1 rebind YAML/JSON (matched by map name, action name, binding index).
		// On ambiguity or missing targets, preserves old data and populates Conflicts without silent rebind.
		InputSchema1MigrationResult MigrateSchema1Rebinds(const std::string& schema1JsonOrYaml) const;

		std::string SerializeToYaml() const;
		bool DeserializeFromYaml(const std::string& yaml, std::string* error = nullptr);
		bool SaveToFile(const std::filesystem::path& path, std::string* error = nullptr) const;
		bool LoadFromFile(const std::filesystem::path& path, std::string* error = nullptr);
	};

	// Bounded per-action input buffer supporting fixed-step safe consumption (e.g. jump buffering).
	struct InputBufferEntry
	{
		uint64_t Sequence = 0;
		double SourceTime = 0.0;
		double ExpireTime = 0.0;
		float Value = 0.0f;
		glm::vec2 Value2D{ 0.0f, 0.0f };
	};

	class InputActionBuffer
	{
	public:
		explicit InputActionBuffer(size_t maxCapacity = 16);

		void Enqueue(const std::string& actionName, double sourceTime, double maxLifetime,
			float value = 1.0f, glm::vec2 value2D = { 0.0f, 0.0f });
		bool TryConsumeBuffered(const std::string& actionName, double currentTime,
			double windowSeconds, InputBufferEntry* outEntry = nullptr);
		void PruneExpired(double currentTime);
		void ClearAction(const std::string& actionName);
		void ClearAll();

		size_t GetQueuedCount(const std::string& actionName) const;
		uint64_t GetDroppedCount() const { return m_DroppedCount; }
		void SetMaxCapacity(size_t capacity);

	private:
		size_t m_MaxCapacity = 16;
		uint64_t m_NextSequence = 1;
		uint64_t m_DroppedCount = 0;
		std::unordered_map<std::string, std::vector<InputBufferEntry>> m_Queues;
	};

	// Tracks active device scheme with hysteresis to avoid stick drift stealing KBM prompts.
	class InputDeviceTracker
	{
	public:
		explicit InputDeviceTracker(float gamepadAxisHysteresis = 0.25f, double switchCooldownSeconds = 0.15);

		void Update(const InputEventQueue::FrameSnapshot& snapshot,
			const Input::GamepadSnapshot& gamepad0,
			double currentTime);

		InputDeviceScheme GetActiveScheme() const { return m_ActiveScheme; }
		void Reset(InputDeviceScheme scheme = InputDeviceScheme::KeyboardMouse);

	private:
		InputDeviceScheme m_ActiveScheme = InputDeviceScheme::KeyboardMouse;
		float m_GamepadAxisHysteresis = 0.25f;
		double m_SwitchCooldownSeconds = 0.15;
		double m_LastSwitchTime = -1000.0;
	};

	// Interactive rebinding state machine used by Editor Input Actions panel and runtime menus.
	enum class RebindSessionState : uint8_t
	{
		Idle = 0,
		WaitingForRelease,
		Listening,
		ConflictPending,
		Applied,
		Canceled,
		TimedOut
	};

	class InteractiveRebindSession
	{
	public:
		void Begin(UUID bindingId, const std::string& context, const InputBindingDef& original,
			double currentTime, double timeoutSeconds = 8.0);
		void Cancel();

		// Polls the frozen frame snapshot; transitions through WaitingForRelease -> Listening -> ConflictPending/Applied.
		RebindSessionState Tick(const InputEventQueue::FrameSnapshot& snapshot,
			const Input::GamepadSnapshot& gamepad0,
			const InputActionAsset& asset,
			double currentTime);

		// Resolves ConflictPending by swapping the conflicting binding with the original, or replacing.
		bool ResolveSwap(InputActionAsset& asset);
		bool ResolveReplace(InputActionAsset& asset);

		RebindSessionState GetState() const { return m_State; }
		UUID GetTargetBindingId() const { return m_TargetBindingId; }
		const InputBindingDef& GetOriginalBinding() const { return m_OriginalBinding; }
		const InputBindingDef& GetCapturedBinding() const { return m_CapturedBinding; }
		const std::vector<InputBindingConflict>& GetConflicts() const { return m_Conflicts; }

	private:
		RebindSessionState m_State = RebindSessionState::Idle;
		UUID m_TargetBindingId = UUID(0);
		std::string m_Context;
		InputBindingDef m_OriginalBinding;
		InputBindingDef m_CapturedBinding;
		std::vector<InputBindingConflict> m_Conflicts;
		double m_StartTime = 0.0;
		double m_TimeoutSeconds = 8.0;
	};

	const char* InputActionValueTypeToString(InputActionValueType type);
	const char* InputBindingKindToString(InputBindingKind kind);
	const char* InputInteractionKindToString(InputInteractionKind kind);
	const char* InputDeviceSchemeToString(InputDeviceScheme scheme);
	const char* InputDeviceArbitrationToString(InputDeviceArbitration policy);
	std::string FormatInputBindingLabel(const InputBindingDef& binding);

} // namespace TomCat
