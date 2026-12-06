#include "tcpch.h"
#include "TomCat/Renderer/Model.h"
#include "ScriptGlue.h"
#include "ScriptGlueInternal.h"

#include "ScriptEngine.h"
#include "ScriptDiagnosticSink.h"
#include "TomCat/Audio/AudioEngine.h"
#include "TomCat/Audio/AudioSceneRuntime.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Core/Application.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/Core/Input.h"
#include "TomCat/Core/Log.h"
#include "TomCat/Math/Math.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/SceneManager.h"
#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Scene/SpriteAnimation.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Save/SaveDataStore.h"
#include "TomCat/Utils/PathUtils.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>

#include <glm/gtc/type_ptr.hpp>

namespace TomCat::Scripting {

	namespace detail {

		int32_t InputIsKeyHeldCallback(uint32_t key) noexcept
		{ return RequireMainThread() ? (ScriptEngine::Get().IsKeyHeld(key) ? 1 : 0) : Code(ScriptStatus::WrongThread); }
		int32_t InputWasKeyPressedCallback(uint32_t key) noexcept
		{ return RequireMainThread() ? (ScriptEngine::Get().WasKeyPressed(key) ? 1 : 0) : Code(ScriptStatus::WrongThread); }
		int32_t InputWasKeyReleasedCallback(uint32_t key) noexcept
		{ return RequireMainThread() ? (ScriptEngine::Get().WasKeyReleased(key) ? 1 : 0) : Code(ScriptStatus::WrongThread); }
		int32_t InputGetMousePositionCallback(NativeVector2* value) noexcept
		{ if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); if (!value) return Code(ScriptStatus::InvalidArgument); *value = ScriptEngine::Get().GetMousePosition(); return 0; }
		int32_t InputGetMouseDeltaCallback(NativeVector2* value) noexcept
		{ if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); if (!value) return Code(ScriptStatus::InvalidArgument); *value = ScriptEngine::Get().GetMouseDelta(); return 0; }
		int32_t InputGetModifiersCallback(uint32_t* value) noexcept
		{ if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); if (!value) return Code(ScriptStatus::InvalidArgument); *value = ScriptEngine::Get().GetModifiers(); return 0; }

		namespace {

		int32_t InputIsMouseButtonHeldCallback(uint32_t button) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (button >= 8) return Code(ScriptStatus::InvalidArgument);
			return ScriptEngine::Get().IsMouseButtonHeld(button) ? 1 : 0;
		}

		int32_t InputWasMouseButtonPressedCallback(uint32_t button) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (button >= 8) return Code(ScriptStatus::InvalidArgument);
			return ScriptEngine::Get().WasMouseButtonPressed(button) ? 1 : 0;
		}

		int32_t InputWasMouseButtonReleasedCallback(uint32_t button) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (button >= 8) return Code(ScriptStatus::InvalidArgument);
			return ScriptEngine::Get().WasMouseButtonReleased(button) ? 1 : 0;
		}

		int32_t InputGetScrollDeltaCallback(NativeVector2* value) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (!value) return Code(ScriptStatus::InvalidArgument);
			*value = ScriptEngine::Get().GetScrollDelta();
			return 0;
		}

		int32_t InputIsWindowFocusedCallback() noexcept
		{
			return RequireMainThread()
				? (ScriptEngine::Get().IsWindowFocused() ? 1 : 0)
				: Code(ScriptStatus::WrongThread);
		}

		int32_t InputIsGamepadConnectedCallback(uint32_t gamepad) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (gamepad >= 16) return Code(ScriptStatus::InvalidArgument);
			return ScriptEngine::Get().IsGamepadConnected(gamepad) ? 1 : 0;
		}

		int32_t InputWasGamepadConnectedCallback(uint32_t gamepad) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (gamepad >= 16) return Code(ScriptStatus::InvalidArgument);
			return ScriptEngine::Get().WasGamepadConnected(gamepad) ? 1 : 0;
		}

		int32_t InputWasGamepadDisconnectedCallback(uint32_t gamepad) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (gamepad >= 16) return Code(ScriptStatus::InvalidArgument);
			return ScriptEngine::Get().WasGamepadDisconnected(gamepad) ? 1 : 0;
		}

		int32_t InputIsGamepadButtonHeldCallback(uint32_t gamepad, uint32_t button) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (gamepad >= 16 || button >= 15) return Code(ScriptStatus::InvalidArgument);
			return ScriptEngine::Get().IsGamepadButtonHeld(gamepad, button) ? 1 : 0;
		}

		int32_t InputWasGamepadButtonPressedCallback(uint32_t gamepad,
			uint32_t button) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (gamepad >= 16 || button >= 15) return Code(ScriptStatus::InvalidArgument);
			return ScriptEngine::Get().WasGamepadButtonPressed(gamepad, button) ? 1 : 0;
		}

		int32_t InputWasGamepadButtonReleasedCallback(uint32_t gamepad,
			uint32_t button) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (gamepad >= 16 || button >= 15) return Code(ScriptStatus::InvalidArgument);
			return ScriptEngine::Get().WasGamepadButtonReleased(gamepad, button) ? 1 : 0;
		}

		int32_t InputGetGamepadAxisCallback(uint32_t gamepad, uint32_t axis,
			float* value) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (!value || gamepad >= 16 || axis >= 6)
				return Code(ScriptStatus::InvalidArgument);
			*value = ScriptEngine::Get().GetGamepadAxis(gamepad, axis);
			return 0;
		}

		int32_t InputGetGamepadNameCallback(uint32_t gamepad, uint8_t* buffer,
			uint32_t capacity, uint32_t* required) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (gamepad >= 16) return Code(ScriptStatus::InvalidArgument);
			return WriteUtf8(ScriptEngine::Get().GetGamepadName(gamepad), buffer,
				capacity, required);
		}

		}

		NativeInputApiV1 BuildInputApiV1()
		{
			NativeInputApiV1 api;
			api.IsMouseButtonHeld = &InputIsMouseButtonHeldCallback;
			api.WasMouseButtonPressed = &InputWasMouseButtonPressedCallback;
			api.WasMouseButtonReleased = &InputWasMouseButtonReleasedCallback;
			api.GetScrollDelta = &InputGetScrollDeltaCallback;
			api.IsWindowFocused = &InputIsWindowFocusedCallback;
			api.IsGamepadConnected = &InputIsGamepadConnectedCallback;
			api.WasGamepadConnected = &InputWasGamepadConnectedCallback;
			api.WasGamepadDisconnected = &InputWasGamepadDisconnectedCallback;
			api.IsGamepadButtonHeld = &InputIsGamepadButtonHeldCallback;
			api.WasGamepadButtonPressed = &InputWasGamepadButtonPressedCallback;
			api.WasGamepadButtonReleased = &InputWasGamepadButtonReleasedCallback;
			api.GetGamepadAxis = &InputGetGamepadAxisCallback;
			api.GetGamepadName = &InputGetGamepadNameCallback;
			return api;
		}

		namespace {

		int32_t InputEventsGetBatchInfoCallback(
			NativeInputEventBatchInfoV1* value) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (!value) return Code(ScriptStatus::InvalidArgument);
			*value = ScriptEngine::Get().GetInputEventBatchInfo();
			return Code(ScriptStatus::Success);
		}

		int32_t InputEventsCopyCallback(NativeInputEventV1* events,
			uint32_t capacity, uint32_t* required) noexcept
		{
			if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
			if (!required) return Code(ScriptStatus::InvalidArgument);
			const auto& source = ScriptEngine::Get().GetInputEvents();
			if (source.size() > std::numeric_limits<uint32_t>::max())
				return Code(ScriptStatus::InvalidState);
			*required = static_cast<uint32_t>(source.size());
			if (capacity < source.size() || (!events && !source.empty()))
				return Code(ScriptStatus::BufferTooSmall);
			if (!source.empty())
				std::memcpy(events, source.data(),
					source.size() * sizeof(NativeInputEventV1));
			return Code(ScriptStatus::Success);
		}

		}

		NativeInputEventsApiV1 BuildInputEventsApiV1()
		{
			NativeInputEventsApiV1 api;
			api.GetBatchInfo = &InputEventsGetBatchInfoCallback;
			api.CopyEvents = &InputEventsCopyCallback;
			return api;
		}

		namespace {

		int32_t WriteRuntimeDirectory(
			const std::optional<std::filesystem::path>& directory,
			uint8_t* buffer, uint32_t capacity, uint32_t* required)
		{
			if (!required)
				return Code(ScriptStatus::InvalidArgument);
			if (!directory)
			{
				*required = 0;
				return Code(ScriptStatus::NotFound);
			}
			return WriteUtf8(PathToUTF8(*directory), buffer, capacity, required);
		}

		int32_t ApplicationPathsGetSaveDirectoryCallback(uint8_t* buffer,
			uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return WriteRuntimeDirectory(ApplicationPaths::GetRuntimeSaveDirectory(),
					buffer, capacity, required);
			});
		}

		int32_t ApplicationPathsGetLogDirectoryCallback(uint8_t* buffer,
			uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return WriteRuntimeDirectory(ApplicationPaths::GetRuntimeLogDirectory(),
					buffer, capacity, required);
			});
		}

		int32_t ApplicationPathsGetCrashDirectoryCallback(uint8_t* buffer,
			uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return WriteRuntimeDirectory(ApplicationPaths::GetRuntimeCrashDirectory(),
					buffer, capacity, required);
			});
		}

		}

		NativeApplicationPathsApiV1 BuildApplicationPathsApiV1()
		{
			NativeApplicationPathsApiV1 api;
			api.GetSaveDirectory = &ApplicationPathsGetSaveDirectoryCallback;
			api.GetLogDirectory = &ApplicationPathsGetLogDirectoryCallback;
			api.GetCrashDirectory = &ApplicationPathsGetCrashDirectoryCallback;
			return api;
		}

		namespace {

		int32_t ApplicationRequestExitCallback(int32_t exitCode) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Application::Get().Close(exitCode);
				return Code(ScriptStatus::Success);
			});
		}

		int32_t ApplicationHasWindowCallback(int32_t* hasWindow) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!hasWindow) return Code(ScriptStatus::InvalidArgument);
				*hasWindow = Application::Get().HasWindow() ? 1 : 0;
				return Code(ScriptStatus::Success);
			});
		}

		int32_t ApplicationGetDisplayModeCallback(int32_t* mode) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!mode) return Code(ScriptStatus::InvalidArgument);
				Application& application = Application::Get();
				if (!application.HasWindow()) return Code(ScriptStatus::Unavailable);
				*mode = static_cast<int32_t>(application.GetWindow().GetDisplayMode());
				return Code(ScriptStatus::Success);
			});
		}

		int32_t ApplicationSetDisplayModeCallback(int32_t mode) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (mode < 0 || mode > static_cast<int32_t>(WindowDisplayMode::MaximizedWindow))
					return Code(ScriptStatus::InvalidArgument);
				Application& application = Application::Get();
				if (!application.HasWindow()) return Code(ScriptStatus::Unavailable);
				return application.GetWindow().SetDisplayMode(
					static_cast<WindowDisplayMode>(mode))
					? Code(ScriptStatus::Success) : Code(ScriptStatus::Unavailable);
			});
		}

		int32_t ApplicationGetTestArgumentCallback(NativeUtf8View key,
			uint8_t* buffer, uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				std::string name;
				if (!required || !ReadUtf8(key, name) || name.empty())
					return Code(ScriptStatus::InvalidArgument);
				const auto& arguments = Application::Get().GetTestArguments();
				const auto found = arguments.find(name);
				if (found == arguments.end())
				{
					*required = 0;
					return Code(ScriptStatus::NotFound);
				}
				return WriteUtf8(found->second, buffer, capacity, required);
			});
		}

		int32_t ApplicationInjectKeyCallback(uint32_t key, int32_t pressed) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return Input::InjectKey(key, pressed != 0)
					? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
			});
		}

		int32_t ApplicationInjectKeyTapCallback(uint32_t key, uint32_t holdFrames) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return Input::InjectKeyTap(key, holdFrames)
					? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
			});
		}

		int32_t ApplicationReleaseInjectedKeysCallback() noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Input::ReleaseInjectedKeys();
				return Code(ScriptStatus::Success);
			});
		}

		}

		NativeApplicationApiV1 BuildApplicationApiV1()
		{
			NativeApplicationApiV1 api;
			api.RequestExit = &ApplicationRequestExitCallback;
			api.HasWindow = &ApplicationHasWindowCallback;
			api.GetDisplayMode = &ApplicationGetDisplayModeCallback;
			api.SetDisplayMode = &ApplicationSetDisplayModeCallback;
			api.GetTestArgument = &ApplicationGetTestArgumentCallback;
			api.InjectKey = &ApplicationInjectKeyCallback;
			api.InjectKeyTap = &ApplicationInjectKeyTapCallback;
			api.ReleaseInjectedKeys = &ApplicationReleaseInjectedKeysCallback;
			return api;
		}

		namespace {

		// The store owns a mutex, so it can be neither moved nor copied: the
		// optional must be constructed in place from the resolved directory.
		std::optional<Save::SaveDataStore> ResolveSaveDataStore(
			int32_t& failureStatus)
		{
			const std::optional<std::filesystem::path> directory =
				ApplicationPaths::GetRuntimeSaveDirectory();
			if (!directory)
			{
				TC_Core_Error("SaveData unavailable: no running game save "
					"directory was published");
				failureStatus = Code(ScriptStatus::Unavailable);
				return std::nullopt;
			}
			return std::optional<Save::SaveDataStore>(std::in_place, *directory);
		}

		int32_t SaveDataValidateSlot(NativeUtf8View slot, std::string& name)
		{
			if (!ReadUtf8(slot, name)
				|| name.size() > Save::MaximumSlotNameBytes
				|| !Save::IsValidSlotName(name))
				return Code(ScriptStatus::InvalidArgument);
			return Code(ScriptStatus::Success);
		}

		int32_t SaveDataWriteSlotCallback(NativeUtf8View slot,
			uint32_t dataVersion, const uint8_t* payload,
			uint32_t payloadBytes) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (payloadBytes > 0 && !payload)
					return Code(ScriptStatus::InvalidArgument);
				std::string slotName;
				const int32_t validation = SaveDataValidateSlot(slot, slotName);
				if (validation != Code(ScriptStatus::Success))
					return validation;
				int32_t failureStatus = Code(ScriptStatus::Success);
				std::optional<Save::SaveDataStore> store =
					ResolveSaveDataStore(failureStatus);
				if (!store)
					return failureStatus;
				std::string error;
				if (!store->Write(slotName, dataVersion,
					{ payload, payloadBytes }, error))
				{
					TC_Core_Error("SaveData write '{0}' failed: {1}", slotName, error);
					return Code(ScriptStatus::InvalidState);
				}
				return Code(ScriptStatus::Success);
			});
		}

		int32_t SaveDataReadSlotCallback(NativeUtf8View slot,
			uint32_t* dataVersion, int64_t* savedAtUtcUnixSeconds,
			uint8_t* payloadBuffer, uint32_t payloadCapacity,
			uint32_t* requiredPayloadBytes) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!dataVersion || !savedAtUtcUnixSeconds || !requiredPayloadBytes)
					return Code(ScriptStatus::InvalidArgument);
				std::string slotName;
				const int32_t validation = SaveDataValidateSlot(slot, slotName);
				if (validation != Code(ScriptStatus::Success))
					return validation;
				int32_t failureStatus = Code(ScriptStatus::Success);
				std::optional<Save::SaveDataStore> store =
					ResolveSaveDataStore(failureStatus);
				if (!store)
					return failureStatus;
				Save::SaveEnvelope envelope;
				std::vector<uint8_t> payload;
				std::string error;
				const Save::SlotReadStatus status = store->Read(slotName,
					envelope, payload, error);
				if (status == Save::SlotReadStatus::Missing)
					return SaveDataReadMissingV1;
				if (status == Save::SlotReadStatus::Corrupted)
					return SaveDataReadCorruptedV1;
				*requiredPayloadBytes = static_cast<uint32_t>(payload.size());
				if (payloadCapacity < payload.size()
					|| (!payloadBuffer && !payload.empty()))
					return Code(ScriptStatus::BufferTooSmall);
				if (!payload.empty())
					std::memcpy(payloadBuffer, payload.data(), payload.size());
				*dataVersion = envelope.DataVersion;
				*savedAtUtcUnixSeconds = envelope.SavedAtUtcUnixSeconds;
				return static_cast<int32_t>(status);
			});
		}

		int32_t SaveDataDeleteSlotCallback(NativeUtf8View slot,
			int32_t* removed) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!removed) return Code(ScriptStatus::InvalidArgument);
				std::string slotName;
				const int32_t validation = SaveDataValidateSlot(slot, slotName);
				if (validation != Code(ScriptStatus::Success))
					return validation;
				int32_t failureStatus = Code(ScriptStatus::Success);
				std::optional<Save::SaveDataStore> store =
					ResolveSaveDataStore(failureStatus);
				if (!store)
					return failureStatus;
				bool deleted = false;
				std::string error;
				if (!store->Delete(slotName, deleted, error))
				{
					TC_Core_Error("SaveData delete '{0}' failed: {1}", slotName, error);
					return Code(ScriptStatus::InvalidState);
				}
				*removed = deleted ? 1 : 0;
				return Code(ScriptStatus::Success);
			});
		}

		int32_t SaveDataSlotExistsCallback(NativeUtf8View slot,
			int32_t* exists) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!exists) return Code(ScriptStatus::InvalidArgument);
				std::string slotName;
				const int32_t validation = SaveDataValidateSlot(slot, slotName);
				if (validation != Code(ScriptStatus::Success))
					return validation;
				int32_t failureStatus = Code(ScriptStatus::Success);
				std::optional<Save::SaveDataStore> store =
					ResolveSaveDataStore(failureStatus);
				if (!store)
					return failureStatus;
				*exists = store->Exists(slotName) ? 1 : 0;
				return Code(ScriptStatus::Success);
			});
		}

		int32_t SaveDataListSlotsCallback(NativeSaveDataSlotSummaryV1* entries,
			uint32_t capacity, uint32_t* requiredCount) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!requiredCount) return Code(ScriptStatus::InvalidArgument);
				int32_t failureStatus = Code(ScriptStatus::Success);
				std::optional<Save::SaveDataStore> store =
					ResolveSaveDataStore(failureStatus);
				if (!store)
					return failureStatus;
				std::string error;
				const std::vector<Save::SlotSummary> slots = store->List(error);
				if (!error.empty())
				{
					TC_Core_Error("SaveData list failed: {0}", error);
					return Code(ScriptStatus::InvalidState);
				}
				for (const Save::SlotSummary& summary : slots)
				{
					if (summary.Slot.size() > SaveDataMaximumSlotUtf8BytesV1)
						return Code(ScriptStatus::InvalidState);
				}
				*requiredCount = static_cast<uint32_t>(slots.size());
				if (capacity < slots.size() || (!entries && !slots.empty()))
					return Code(ScriptStatus::BufferTooSmall);
				for (size_t index = 0; index < slots.size(); ++index)
				{
					const Save::SlotSummary& summary = slots[index];
					NativeSaveDataSlotSummaryV1& output = entries[index];
					output = {};
					output.FormatVersion = summary.FormatVersion;
					output.DataVersion = summary.DataVersion;
					output.SlotUtf8Bytes =
						static_cast<uint32_t>(summary.Slot.size());
					output.Corrupted = summary.Corrupted ? 1 : 0;
					output.SavedAtUtcUnixSeconds =
						summary.SavedAtUtcUnixSeconds;
					output.PayloadBytes = summary.PayloadBytes;
					if (!summary.Slot.empty())
						std::memcpy(output.Slot, summary.Slot.data(),
							summary.Slot.size());
				}
				return Code(ScriptStatus::Success);
			});
		}

		}

		NativeSaveDataApiV1 BuildSaveDataApiV1()
		{
			NativeSaveDataApiV1 api;
			api.WriteSlot = &SaveDataWriteSlotCallback;
			api.ReadSlot = &SaveDataReadSlotCallback;
			api.DeleteSlot = &SaveDataDeleteSlotCallback;
			api.SlotExists = &SaveDataSlotExistsCallback;
			api.ListSlots = &SaveDataListSlotsCallback;
			return api;
		}

	}

}
