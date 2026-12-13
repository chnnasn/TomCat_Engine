#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Core/InputEventQueue.h"

#include <array>
#include <string>

namespace TomCat {

	class Input
	{
	public:
		static constexpr uint32_t MaximumGamepads = 16;
		static constexpr uint32_t GamepadButtonCount = 15;
		static constexpr uint32_t GamepadAxisCount = 6;

		struct GamepadSnapshot
		{
			bool Connected = false;
			std::array<bool, GamepadButtonCount> Buttons{};
			std::array<float, GamepadAxisCount> Axes{};
			std::string Name;
		};

		static bool IsKeyPressed(KeyCode KeyCode);
		static bool IsMouseButtonPressed(MouseCode Button);
		static std::pair<float, float> GetMousePosition();
		static float GetMouseX();
		static float GetMouseY();
		static bool IsWindowFocused();
		static GamepadSnapshot GetGamepadSnapshot(uint32_t index);

		// Application calls BeginFrame immediately after the display-frame event
		// poll. The returned snapshot is immutable until the next BeginFrame. GLFW
		// exposes gamepad buttons as sampled state (not callbacks), so their event
		// boundary is one BeginFrame sample.
        struct AutomationFrame
        {
            InputEventQueue::FrameSnapshot Snapshot;
            float MouseX = 0, MouseY = 0, ScrollX = 0, ScrollY = 0;
            bool Focused = true;
            std::string Text;
        };
        // Main-thread only. A persistent test snapshot isolates gameplay from
        // physical events; normal window polling continues for the Editor UI.
        static void SetAutomationFrame(AutomationFrame frame);
        static void ClearAutomationFrame();
        static bool HasAutomationFrame();
		static void BeginFrame();
		static const InputEventQueue::FrameSnapshot& GetFrameSnapshot();
		static void ClearState();

		// Synthetic keyboard input for tests and tooling. Unlike NotifyKey it is
		// accepted without window focus, and focus loss does not release keys it
		// holds. Transitions join the pending queue, so they become visible at
		// the next BeginFrame like real input. InjectKeyTap presses now and
		// releases after holdFrames BeginFrame boundaries (minimum 1), so the
		// key reads as held for that many frames. Returns false for an invalid
		// key or hold count. Main-thread only.
		static bool InjectKey(uint32_t key, bool pressed);
		static bool InjectKeyTap(uint32_t key, uint32_t holdFrames = 1);
		static void ReleaseInjectedKeys();
		static bool IsKeyInjected(uint32_t key);

		// Synthetic mouse input with the same contract as InjectKey: accepted
		// without focus, kept across focus loss, visible from the next
		// BeginFrame. InjectMousePosition overrides the physical cursor (window
		// coordinates, the same space GetMousePosition reports) until
		// ReleaseInjectedMouse; real cursor motion is ignored meanwhile.
		static bool InjectMouseButton(uint32_t button, bool pressed);
		static bool InjectMouseButtonTap(uint32_t button, uint32_t holdFrames = 1);
		static bool InjectMousePosition(float x, float y);
		// Releases injected buttons and returns the cursor to the physical one.
		static void ReleaseInjectedMouse();
		// True while the cursor position or any button is synthetic. Runtime UI
		// treats such a pointer as focused so automation can click buttons in
		// an unfocused or headless Player.
		static bool HasInjectedPointer();

		// Platform callbacks append ordered transitions while PollEvents runs.
		static void NotifyKey(uint32_t key, InputEventQueue::Action action,
			double timestamp);
		static void NotifyMouseButton(uint32_t button,
			InputEventQueue::Action action, double timestamp);
		static void NotifyMousePosition(float x, float y);
		static void NotifyScroll(float xOffset, float yOffset);
		// Committed Unicode from the platform text/IME callback, frozen per display
		// frame. Key codes must never be used to synthesize user text.
		static void NotifyCharacter(uint32_t codepoint);
		static const std::string& GetTextInput();
        struct CompositionSnapshot { bool Active = false; std::string Text; uint32_t Caret = 0; };
        static void NotifyComposition(bool active, std::string text = {}, uint32_t caret = 0);
        static const CompositionSnapshot& GetComposition();
        static void CancelComposition();
        static void SetRuntimeIMEEnabled(bool enabled);
        static bool IsRuntimeIMEEnabled();
        // Native client coordinates, in window pixels (not framebuffer pixels).
        static void SetIMECandidatePosition(float x, float y);
		static std::string GetClipboardText();
		static bool SetClipboardText(const std::string& text);
		// GLFW reports joystick hot-plug as ordered callbacks during PollEvents.
		// Keep those edges in the same frame queue as keyboard and mouse input so
		// a connect+disconnect pair between frames is still observable.
		static void NotifyGamepadConnection(uint32_t gamepad, bool connected,
			double timestamp);
		static bool NotifyTouch(uint32_t pointerId, InputEventQueue::TouchPhase phase,
			float x, float y, double timestamp,
			InputEventQueue::TouchCancelReason cancelReason = InputEventQueue::TouchCancelReason::None);
		static void CancelAllTouches(InputEventQueue::TouchCancelReason reason, double timestamp);
		static bool SetTouchCaptureOwner(uint32_t pointerId, InputEventQueue::TouchCaptureOwner owner);
		static InputEventQueue::TouchCaptureOwner GetTouchCaptureOwner(uint32_t pointerId);
		static void SetSynthesizedMouseFilter(bool enabled);
		static bool IsSynthesizedMouseFilterEnabled();
		static const std::vector<InputEventQueue::ActiveTouch>& GetActiveTouches();
		static const std::vector<InputEventQueue::TouchEvent>& GetTouchEvents();
		// Kept for source compatibility. The display-frame scroll snapshot is
		// repeatable and is cleared only by the next BeginFrame.
		static std::pair<float, float> ConsumeScrollDelta();
		static void NotifyWindowFocus(bool focused, double timestamp);
	};


}
