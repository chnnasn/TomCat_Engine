#include "tcpch.h"
#include "TomCat/Core/Input.h"

#include "TomCat/Core/Application.h"

#include <algorithm>
#include <optional>
#include <cmath>
#include <GLFW/glfw3.h>
#ifdef TC_PLATFORM_WINDOWS
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <imm.h>
#pragma comment(lib, "imm32.lib")
#endif
#ifdef TC_PLATFORM_WEB
#include <emscripten/html5.h>
#endif

namespace TomCat {
	namespace {
		InputEventQueue s_EventQueue;
        std::optional<Input::AutomationFrame> s_AutomationFrame;
        std::string s_AutomationClipboard;
        uint64_t s_InputFrameSerial = 0;
        InputEventQueue::FrameSnapshot s_PhysicalSnapshot;
		float s_PendingScrollX = 0.0f;
		float s_PendingScrollY = 0.0f;
		float s_FrameScrollX = 0.0f;
		float s_FrameScrollY = 0.0f;
		std::string s_PendingTextInput;
		std::string s_FrameTextInput;
        Input::CompositionSnapshot s_Composition;
        bool s_RuntimeIMEEnabled = false;
		float s_LiveMouseX = 0.0f;
		float s_LiveMouseY = 0.0f;
		float s_FrameMouseX = 0.0f;
		float s_FrameMouseY = 0.0f;
		bool s_LiveWindowFocused = true;
		bool s_FrameWindowFocused = true;
		std::array<Input::GamepadSnapshot, Input::MaximumGamepads> s_FrameGamepads{};
		std::array<bool, Input::MaximumGamepads> s_ReportedGamepadConnections{};
		// Keys currently held by InjectKey/InjectKeyTap, and for taps the number
		// of BeginFrame boundaries left before the automatic release.
		std::array<bool, InputEventQueue::KeyCount> s_InjectedKeys{};
		std::array<uint32_t, InputEventQueue::KeyCount> s_InjectedTapFrames{};
		std::array<bool, InputEventQueue::MouseButtonCount> s_InjectedMouseButtons{};
		std::array<uint32_t, InputEventQueue::MouseButtonCount> s_InjectedMouseTapFrames{};
		bool s_MousePositionInjected = false;
		float s_InjectedMouseX = 0.0f;
		float s_InjectedMouseY = 0.0f;
		bool s_FilterSynthesizedMouseFromTouch = true;
		double s_LastTouchTimestamp = -1000.0;
		static constexpr double s_SynthesizedMouseSuppressionWindow = 0.150;

		double InjectionTimestamp()
		{
			Application* application = Application::TryGet();
			return application && application->HasWindow() ? glfwGetTime() : 0.0;
		}

		Input::GamepadSnapshot PollGamepad(uint32_t index)
		{
			Input::GamepadSnapshot snapshot;
			Application* application = Application::TryGet();
			if (!application || !application->HasWindow()
				|| index >= Input::MaximumGamepads)
				return snapshot;

#ifdef TC_PLATFORM_WEB
			EmscriptenGamepadEvent state{};
			if (emscripten_get_gamepad_status(index, &state) != EMSCRIPTEN_RESULT_SUCCESS
				|| !state.connected || std::string_view(state.mapping) != "standard")
				return snapshot;
			snapshot.Connected = true;
			// Browser standard mapping has triggers at 6/7; GLFW exposes them as axes.
			constexpr int buttons[] = {0, 1, 2, 3, 4, 5, 8, 9, 16, 10, 11, 12, 13, 14, 15};
			for (uint32_t button = 0; button < Input::GamepadButtonCount; ++button)
				snapshot.Buttons[button] = buttons[button] < state.numButtons && state.digitalButton[buttons[button]];
			for (int axis = 0; axis < 4 && axis < state.numAxes; ++axis)
				snapshot.Axes[axis] = std::clamp(float(state.axis[axis]), -1.0f, 1.0f);
			snapshot.Axes[4] = state.numButtons > 6 ? float(state.analogButton[6] * 2 - 1) : -1.0f;
			snapshot.Axes[5] = state.numButtons > 7 ? float(state.analogButton[7] * 2 - 1) : -1.0f;
			snapshot.Name = state.id;
#else
			const int joystick = GLFW_JOYSTICK_1 + static_cast<int>(index);
			if (glfwJoystickIsGamepad(joystick) != GLFW_TRUE)
				return snapshot;
			GLFWgamepadstate state{};
			if (glfwGetGamepadState(joystick, &state) != GLFW_TRUE)
				return snapshot;
			snapshot.Connected = true;
			for (uint32_t button = 0; button < Input::GamepadButtonCount; ++button)
				snapshot.Buttons[button] = state.buttons[button] == GLFW_PRESS;
			for (uint32_t axis = 0; axis < Input::GamepadAxisCount; ++axis)
				snapshot.Axes[axis] = std::clamp(state.axes[axis], -1.0f, 1.0f);
			if (const char* name = glfwGetGamepadName(joystick))
				snapshot.Name = name;
#endif
			return snapshot;
		}
	}

    void Input::NotifyComposition(bool active, std::string text, uint32_t caret) {
        s_Composition = {active, active ? std::move(text) : std::string{}, caret};
        s_Composition.Caret = std::min<uint32_t>(s_Composition.Caret, static_cast<uint32_t>(s_Composition.Text.size()));
    }
    const Input::CompositionSnapshot& Input::GetComposition() { static const CompositionSnapshot empty; return s_AutomationFrame ? empty : s_Composition; }
    bool Input::IsRuntimeIMEEnabled() { return s_RuntimeIMEEnabled; }
    void Input::SetRuntimeIMEEnabled(bool enabled) { if (s_RuntimeIMEEnabled && !enabled) CancelComposition(); s_RuntimeIMEEnabled = enabled; }
    void Input::CancelComposition() {
        s_Composition = {};
#ifdef TC_PLATFORM_WINDOWS
        auto* app = Application::TryGet();
        if (!app || !app->HasWindow()) return;
        HWND window = glfwGetWin32Window(static_cast<GLFWwindow*>(app->GetWindow().GetNativeWindow()));
        if (HIMC context = ImmGetContext(window)) { ImmNotifyIME(context, NI_COMPOSITIONSTR, CPS_CANCEL, 0); ImmReleaseContext(window, context); }
#endif
    }
    void Input::SetIMECandidatePosition(float x, float y) {
#ifdef TC_PLATFORM_WINDOWS
        if (!std::isfinite(x) || !std::isfinite(y)) return;
        auto* app = Application::TryGet();
        if (!app || !app->HasWindow()) return;
        HWND window = glfwGetWin32Window(static_cast<GLFWwindow*>(app->GetWindow().GetNativeWindow()));
        if (HIMC context = ImmGetContext(window)) {
            CANDIDATEFORM candidate{}; candidate.dwStyle = CFS_CANDIDATEPOS;
            candidate.ptCurrentPos = {static_cast<LONG>(std::clamp(x, -100000.f, 100000.f)), static_cast<LONG>(std::clamp(y, -100000.f, 100000.f))};
            ImmSetCandidateWindow(context, &candidate);
            COMPOSITIONFORM composition{}; composition.dwStyle = CFS_POINT; composition.ptCurrentPos = candidate.ptCurrentPos;
            ImmSetCompositionWindow(context, &composition);
            ImmReleaseContext(window, context);
        }
#endif
    }

	bool Input::IsKeyPressed(KeyCode keyCode)
	{
		return GetFrameSnapshot().IsHeld(InputEventQueue::Device::Keyboard,
			static_cast<uint32_t>(keyCode));
	}

	bool Input::IsMouseButtonPressed(MouseCode button)
	{
		return GetFrameSnapshot().IsHeld(InputEventQueue::Device::Mouse,
			static_cast<uint32_t>(button));
	}

	std::pair<float, float> Input::GetMousePosition()
	{
		if (s_AutomationFrame) return {s_AutomationFrame->MouseX, s_AutomationFrame->MouseY};
		return { s_FrameMouseX, s_FrameMouseY };
	}

	float Input::GetMouseX()
	{
		return GetMousePosition().first;
	}

	float Input::GetMouseY()
	{
		return GetMousePosition().second;
	}

	bool Input::IsWindowFocused()
	{
		return s_AutomationFrame ? s_AutomationFrame->Focused : s_FrameWindowFocused;
	}

	std::string GamepadModel(uint32_t index)
	{
		if (index >= Input::MaximumGamepads || !s_FrameGamepads[index].Connected || s_AutomationFrame) return {};
#ifndef TC_PLATFORM_WEB
		if (auto guid = glfwGetJoystickGUID(GLFW_JOYSTICK_1 + int(index))) return guid;
#endif
		const auto& name = s_FrameGamepads[index].Name;
		return name.empty() ? "Standard Gamepad" : name;
	}

	Input::GamepadSnapshot Input::GetGamepadSnapshot(uint32_t index)
	{
		if (s_AutomationFrame) return {};
		return index < MaximumGamepads ? s_FrameGamepads[index] : GamepadSnapshot{};
	}

	bool Input::InjectKey(uint32_t key, bool pressed)
	{
		if (key >= InputEventQueue::KeyCount)
			return false;
		s_InjectedTapFrames[key] = 0;
		if (s_InjectedKeys[key] == pressed)
			return true;
		s_InjectedKeys[key] = pressed;
		return s_EventQueue.Push(InputEventQueue::Device::Keyboard, key,
			pressed ? InputEventQueue::Action::Pressed
				: InputEventQueue::Action::Released, InjectionTimestamp());
	}

	bool Input::InjectKeyTap(uint32_t key, uint32_t holdFrames)
	{
		if (key >= InputEventQueue::KeyCount || holdFrames == 0 || holdFrames > 3600)
			return false;
		if (!InjectKey(key, true))
			return false;
		s_InjectedTapFrames[key] = holdFrames;
		return true;
	}

	void Input::ReleaseInjectedKeys()
	{
		for (uint32_t key = 0; key < InputEventQueue::KeyCount; ++key)
		{
			if (s_InjectedKeys[key])
				(void)InjectKey(key, false);
		}
	}

	bool Input::IsKeyInjected(uint32_t key)
	{
		return key < InputEventQueue::KeyCount && s_InjectedKeys[key];
	}

	bool Input::InjectMouseButton(uint32_t button, bool pressed)
	{
		if (button >= InputEventQueue::MouseButtonCount)
			return false;
		s_InjectedMouseTapFrames[button] = 0;
		if (s_InjectedMouseButtons[button] == pressed)
			return true;
		s_InjectedMouseButtons[button] = pressed;
		return s_EventQueue.Push(InputEventQueue::Device::Mouse, button,
			pressed ? InputEventQueue::Action::Pressed
				: InputEventQueue::Action::Released, InjectionTimestamp());
	}

	bool Input::InjectMouseButtonTap(uint32_t button, uint32_t holdFrames)
	{
		if (button >= InputEventQueue::MouseButtonCount || holdFrames == 0
			|| holdFrames > 3600)
			return false;
		if (!InjectMouseButton(button, true))
			return false;
		s_InjectedMouseTapFrames[button] = holdFrames;
		return true;
	}

	bool Input::InjectMousePosition(float x, float y)
	{
		if (!std::isfinite(x) || !std::isfinite(y))
			return false;
		s_MousePositionInjected = true;
		s_InjectedMouseX = x;
		s_InjectedMouseY = y;
		return true;
	}

	void Input::ReleaseInjectedMouse()
	{
		for (uint32_t button = 0; button < InputEventQueue::MouseButtonCount; ++button)
		{
			if (s_InjectedMouseButtons[button])
				(void)InjectMouseButton(button, false);
		}
		s_MousePositionInjected = false;
	}

	bool Input::HasInjectedPointer()
	{
		if (s_MousePositionInjected)
			return true;
		for (bool held : s_InjectedMouseButtons)
			if (held)
				return true;
		return false;
	}

	void Input::BeginFrame()
	{
#ifdef TC_PLATFORM_WEB
		emscripten_sample_gamepad_data();
#endif
		std::array<GamepadSnapshot, MaximumGamepads> nextGamepads{};
		Application* application = Application::TryGet();
		const double timestamp = application && application->HasWindow()
			? glfwGetTime() : 0.0;
		for (uint32_t index = 0; index < MaximumGamepads; ++index)
		{
			nextGamepads[index] = PollGamepad(index);
			if (!s_LiveWindowFocused)
			{
				nextGamepads[index].Buttons.fill(false);
				nextGamepads[index].Axes.fill(0.0f);
			}
			const GamepadSnapshot& before = s_FrameGamepads[index];
			const GamepadSnapshot& after = nextGamepads[index];
			if (before.Connected != after.Connected
				&& s_ReportedGamepadConnections[index] != after.Connected)
			{
				(void)s_EventQueue.Push(InputEventQueue::Device::GamepadConnection,
					0, after.Connected ? InputEventQueue::Action::Pressed
						: InputEventQueue::Action::Released, timestamp, index);
				s_ReportedGamepadConnections[index] = after.Connected;
			}
			for (uint32_t button = 0; button < GamepadButtonCount; ++button)
			{
				if (before.Buttons[button] == after.Buttons[button])
					continue;
				(void)s_EventQueue.Push(InputEventQueue::Device::GamepadButton,
					button, after.Buttons[button] ? InputEventQueue::Action::Pressed
						: InputEventQueue::Action::Released, timestamp, index);
			}
		}
		s_EventQueue.Freeze();
        s_PhysicalSnapshot = s_EventQueue.GetSnapshot();
        s_PhysicalSnapshot.FrameNumber = ++s_InputFrameSerial;
		// Count tap frames after the freeze: the release then lands in the next
		// frame's queue, so the frame that observes the press also reads held.
		for (uint32_t key = 0; key < InputEventQueue::KeyCount; ++key)
		{
			if (s_InjectedTapFrames[key] == 0)
				continue;
			if (s_InjectedTapFrames[key] == 1)
				(void)InjectKey(key, false);
			else
				--s_InjectedTapFrames[key];
		}
		for (uint32_t button = 0; button < InputEventQueue::MouseButtonCount; ++button)
		{
			if (s_InjectedMouseTapFrames[button] == 0)
				continue;
			if (s_InjectedMouseTapFrames[button] == 1)
				(void)InjectMouseButton(button, false);
			else
				--s_InjectedMouseTapFrames[button];
		}
		s_FrameGamepads = std::move(nextGamepads);
		s_FrameScrollX = s_PendingScrollX;
		s_FrameScrollY = s_PendingScrollY;
		s_PendingScrollX = 0.0f;
		s_PendingScrollY = 0.0f;
		s_FrameMouseX = s_MousePositionInjected ? s_InjectedMouseX : s_LiveMouseX;
		s_FrameMouseY = s_MousePositionInjected ? s_InjectedMouseY : s_LiveMouseY;
		s_FrameWindowFocused = s_LiveWindowFocused;
		s_FrameTextInput = s_LiveWindowFocused ? std::move(s_PendingTextInput) : std::string{};
		s_PendingTextInput.clear();
	}

	const InputEventQueue::FrameSnapshot& Input::GetFrameSnapshot()
	{
		return s_AutomationFrame ? s_AutomationFrame->Snapshot : s_PhysicalSnapshot;
	}

	void Input::SetAutomationFrame(AutomationFrame frame)
    {
        frame.Snapshot.FrameNumber = ++s_InputFrameSerial;
        s_AutomationFrame = std::move(frame);
    }
    void Input::ClearAutomationFrame() { s_AutomationFrame.reset(); s_AutomationClipboard.clear(); }
    bool Input::HasAutomationFrame() { return s_AutomationFrame.has_value(); }

    void Input::ClearState()
	{
        CancelComposition();
		s_PendingTextInput.clear();
		s_FrameTextInput.clear();
		s_EventQueue.ClearState();
        ClearAutomationFrame();
        s_PhysicalSnapshot = s_EventQueue.GetSnapshot();
        s_PhysicalSnapshot.FrameNumber = ++s_InputFrameSerial;
		s_PendingScrollX = 0.0f;
		s_PendingScrollY = 0.0f;
		s_FrameScrollX = 0.0f;
		s_FrameScrollY = 0.0f;
		s_LiveMouseX = 0.0f;
		s_LiveMouseY = 0.0f;
		s_FrameMouseX = 0.0f;
		s_FrameMouseY = 0.0f;
		s_LiveWindowFocused = true;
		s_FrameWindowFocused = true;
		s_FrameGamepads = {};
		s_ReportedGamepadConnections.fill(false);
		s_InjectedKeys.fill(false);
		s_InjectedTapFrames.fill(0);
		s_InjectedMouseButtons.fill(false);
		s_InjectedMouseTapFrames.fill(0);
		s_MousePositionInjected = false;
		s_LastTouchTimestamp = -1000.0;
	}

	void Input::NotifyKey(uint32_t key, InputEventQueue::Action action,
		double timestamp)
	{
		if (!s_LiveWindowFocused && action != InputEventQueue::Action::Released)
			return;
		(void)s_EventQueue.Push(InputEventQueue::Device::Keyboard, key, action,
			timestamp);
	}

	void Input::NotifyMouseButton(uint32_t button, InputEventQueue::Action action,
		double timestamp)
	{
		if (!s_LiveWindowFocused && action != InputEventQueue::Action::Released)
			return;
		if (s_FilterSynthesizedMouseFromTouch
			&& (!s_EventQueue.GetSnapshot().ActiveTouches.empty()
				|| (timestamp - s_LastTouchTimestamp) <= s_SynthesizedMouseSuppressionWindow))
		{
			if (action != InputEventQueue::Action::Released)
				return;
		}
		(void)s_EventQueue.Push(InputEventQueue::Device::Mouse, button, action,
			timestamp);
	}

	void Input::NotifyMousePosition(float x, float y)
	{
		s_LiveMouseX = x;
		s_LiveMouseY = y;
	}

	void Input::NotifyScroll(float xOffset, float yOffset)
	{
		if (!s_LiveWindowFocused)
			return;
		s_PendingScrollX += xOffset;
		s_PendingScrollY += yOffset;
	}

	void Input::NotifyCharacter(uint32_t codepoint)
	{
		if (!s_LiveWindowFocused || codepoint < 32 || codepoint == 127
			|| codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff)
			|| s_PendingTextInput.size() > 65532)
			return;
		if (codepoint < 0x80) s_PendingTextInput += static_cast<char>(codepoint);
		else if (codepoint < 0x800)
		{
			s_PendingTextInput += static_cast<char>(0xc0 | (codepoint >> 6));
			s_PendingTextInput += static_cast<char>(0x80 | (codepoint & 0x3f));
		}
		else if (codepoint < 0x10000)
		{
			s_PendingTextInput += static_cast<char>(0xe0 | (codepoint >> 12));
			s_PendingTextInput += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
			s_PendingTextInput += static_cast<char>(0x80 | (codepoint & 0x3f));
		}
		else
		{
			s_PendingTextInput += static_cast<char>(0xf0 | (codepoint >> 18));
			s_PendingTextInput += static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f));
			s_PendingTextInput += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
			s_PendingTextInput += static_cast<char>(0x80 | (codepoint & 0x3f));
		}
	}

	const std::string& Input::GetTextInput() { return s_AutomationFrame ? s_AutomationFrame->Text : s_FrameTextInput; }

	std::string Input::GetClipboardText()
	{
        if (s_AutomationFrame) return s_AutomationClipboard;
		Application* application = Application::TryGet();
		if (!application || !application->HasWindow()) return {};
		const char* text = glfwGetClipboardString(static_cast<GLFWwindow*>(application->GetWindow().GetNativeWindow()));
		if (!text) return {};
		size_t size = 0;
		while (size < 65536 && text[size] != '\0') ++size;
		// Avoid truncating in the middle of a UTF-8 sequence at the size limit.
		if (size == 65536)
			while (size > 0 && (static_cast<unsigned char>(text[size]) & 0xc0) == 0x80) --size;
		return std::string(text, size);
	}

	bool Input::SetClipboardText(const std::string& text)
	{
        if (s_AutomationFrame) { s_AutomationClipboard = text; return true; }
		Application* application = Application::TryGet();
		if (!application || !application->HasWindow()) return false;
		glfwSetClipboardString(static_cast<GLFWwindow*>(application->GetWindow().GetNativeWindow()), text.c_str());
		return true;
	}

	void Input::NotifyGamepadConnection(uint32_t gamepad, bool connected,
		double timestamp)
	{
		if (gamepad >= MaximumGamepads
			|| s_ReportedGamepadConnections[gamepad] == connected)
			return;
		(void)s_EventQueue.Push(InputEventQueue::Device::GamepadConnection, 0,
			connected ? InputEventQueue::Action::Pressed
				: InputEventQueue::Action::Released, timestamp, gamepad);
		s_ReportedGamepadConnections[gamepad] = connected;
	}

	std::pair<float, float> Input::ConsumeScrollDelta()
	{
		if (s_AutomationFrame) return {s_AutomationFrame->ScrollX, s_AutomationFrame->ScrollY};
		return { s_FrameScrollX, s_FrameScrollY };
	}

	bool Input::NotifyTouch(uint32_t pointerId, InputEventQueue::TouchPhase phase,
		float x, float y, double timestamp, InputEventQueue::TouchCancelReason cancelReason)
	{
		if (!s_LiveWindowFocused
			&& phase != InputEventQueue::TouchPhase::Ended
			&& phase != InputEventQueue::TouchPhase::Canceled)
			return false;
		const bool accepted = s_EventQueue.PushTouch(pointerId, phase, x, y, timestamp, cancelReason);
		if (accepted)
			s_LastTouchTimestamp = timestamp;
		return accepted;
	}

	void Input::CancelAllTouches(InputEventQueue::TouchCancelReason reason, double timestamp)
	{
		s_EventQueue.CancelAllTouches(reason, timestamp);
	}

	bool Input::SetTouchCaptureOwner(uint32_t pointerId, InputEventQueue::TouchCaptureOwner owner)
	{
		return s_EventQueue.SetTouchCaptureOwner(pointerId, owner);
	}

	InputEventQueue::TouchCaptureOwner Input::GetTouchCaptureOwner(uint32_t pointerId)
	{
		return s_EventQueue.GetTouchCaptureOwner(pointerId);
	}

	void Input::SetSynthesizedMouseFilter(bool enabled)
	{
		s_FilterSynthesizedMouseFromTouch = enabled;
	}

	bool Input::IsSynthesizedMouseFilterEnabled()
	{
		return s_FilterSynthesizedMouseFromTouch;
	}

	const std::vector<InputEventQueue::ActiveTouch>& Input::GetActiveTouches()
	{
		return GetFrameSnapshot().ActiveTouches;
	}

	const std::vector<InputEventQueue::TouchEvent>& Input::GetTouchEvents()
	{
		return GetFrameSnapshot().TouchEvents;
	}

	void Input::NotifyWindowFocus(bool focused, double timestamp)
	{
        if (!focused) CancelComposition();
		if (s_LiveWindowFocused == focused)
			return;
		if (!focused)
		{
			s_PendingTextInput.clear();
			s_FrameTextInput.clear();
			s_EventQueue.ReleaseAll(timestamp, &s_InjectedKeys,
				&s_InjectedMouseButtons);
			s_EventQueue.CancelAllTouches(InputEventQueue::TouchCancelReason::FocusLost, timestamp);
			s_PendingScrollX = 0.0f;
			s_PendingScrollY = 0.0f;
		}
		s_LiveWindowFocused = focused;
	}

}
