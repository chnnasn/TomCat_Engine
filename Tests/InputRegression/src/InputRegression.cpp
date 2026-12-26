#include "TomCat/Core/Input.h"
#include "TomCat/Core/Log.h"
#include "TomCat/Core/InputActionAsset.h"
#include "TomCat/Core/InputActionRuntime.h"
#include "TomCat/Gameplay/Navigation.h"
#include "TomCat/Core/GamepadPairing.h"
#include "TomCat/Gameplay/VfxGraph.h"
#include "TomCat/Gameplay/PlacementBake.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Scene/OpenWorldToolchain.h"
#include <GLFW/glfw3.h>
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include "TomCat/Scene/Entity.h"
#include <fstream>
#include "TomCat/Core/InputEventQueue.h"
#include "TomCat/Core/KeyCodes.h"
#include "TomCat/Core/MouseCodes.h"
#include "TomCat/Editor/EditorShortcutRouter.h"
#include "TomCat/Events/KeyEvent.h"
#include "TomCat/Events/MouseEvent.h"
#include "TomCat/ImGui/ImGuiLayer.h"
#include "TomCat/Scripting/IScriptRuntime.h"
#include "TomCat/Scripting/ScriptEngine.h"
#include "TomCat/Scripting/ScriptGlue.h"

#include <ImGui/imgui.h>

#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

	void Require(bool condition, const char* message)
	{
		if (!condition)
			throw std::runtime_error(message);
	}

	class RuntimeProbe final : public TomCat::Scripting::IScriptRuntime
	{
	public:
		bool IsReady() const override { return true; }
		TomCat::Scripting::ScriptStatus CreateSceneRuntime(uint64_t, uint64_t) override
		{
			return TomCat::Scripting::ScriptStatus::Success;
		}
		TomCat::Scripting::ScriptStatus InstantiateAll(
			std::span<const TomCat::Scripting::NativeScriptAttachmentV1>) override
		{
			return TomCat::Scripting::ScriptStatus::Success;
		}
		TomCat::Scripting::ScriptStatus ApplySerializedFields(std::string_view) override
		{
			return TomCat::Scripting::ScriptStatus::Success;
		}
		TomCat::Scripting::ScriptStatus InvokeCreateAll() override
		{
			return TomCat::Scripting::ScriptStatus::Success;
		}
		TomCat::Scripting::ScriptStatus SetEnabled(uint64_t, bool) override
		{
			return TomCat::Scripting::ScriptStatus::Success;
		}
		TomCat::Scripting::ScriptStatus UpdateAll(float) override
		{
			if (OnUpdate)
				OnUpdate();
			return TomCat::Scripting::ScriptStatus::Success;
		}
		TomCat::Scripting::ScriptStatus FixedUpdateAll(float) override
		{
			if (OnFixedUpdate)
				OnFixedUpdate();
			return TomCat::Scripting::ScriptStatus::Success;
		}
		TomCat::Scripting::ScriptStatus DispatchPhysicsEvents(
			std::span<const TomCat::Scripting::NativePhysicsEventV1>) override
		{
			if (OnPhysicsEvents)
				OnPhysicsEvents();
			return TomCat::Scripting::ScriptStatus::Success;
		}
		TomCat::Scripting::ScriptStatus DestroyAll() override
		{
			return TomCat::Scripting::ScriptStatus::Success;
		}

		std::function<void()> OnUpdate;
		std::function<void()> OnFixedUpdate;
		std::function<void()> OnPhysicsEvents;
	};

	struct InputObservation
	{
		bool KeyHeld = false;
		bool KeyPressed = false;
		bool KeyReleased = false;
		bool MousePressed = false;
		bool MouseReleased = false;
		TomCat::Scripting::NativeVector2 MouseDelta{};
		TomCat::Scripting::NativeVector2 ScrollDelta{};
	};

	InputObservation ObserveInput()
	{
		auto& engine = TomCat::Scripting::ScriptEngine::Get();
		return {
			engine.IsKeyHeld(65),
			engine.WasKeyPressed(65),
			engine.WasKeyReleased(65),
			engine.WasMouseButtonPressed(0),
			engine.WasMouseButtonReleased(0),
			engine.GetMouseDelta(),
			engine.GetScrollDelta()
		};
	}

	void RequireTransitions(const InputObservation& value, bool visible,
		const char* message)
	{
		Require(value.KeyPressed == visible && value.KeyReleased == visible
			&& value.MousePressed == visible && value.MouseReleased == visible,
			message);
		Require((value.MouseDelta.X != 0.0f) == visible
			&& (value.MouseDelta.Y != 0.0f) == visible
			&& (value.ScrollDelta.X != 0.0f) == visible
			&& (value.ScrollDelta.Y != 0.0f) == visible,
			message);
	}

	void TestOrderedQueuePreservesFastTap()
	{
		using Queue = TomCat::InputEventQueue;
		Queue queue;
		Require(queue.Push(Queue::Device::Keyboard, 65, Queue::Action::Pressed, 1.25),
			"valid key press was rejected");
		Require(queue.Push(Queue::Device::Keyboard, 65, Queue::Action::Repeated, 1.30),
			"valid key repeat was rejected");
		Require(queue.Push(Queue::Device::Keyboard, 65, Queue::Action::Released, 1.50),
			"valid key release was rejected");
		Require(queue.Push(Queue::Device::Mouse, 0, Queue::Action::Pressed, 1.75)
			&& queue.Push(Queue::Device::Mouse, 0, Queue::Action::Released, 2.0),
			"valid mouse tap was rejected");
		Require(!queue.Push(Queue::Device::Keyboard, Queue::KeyCount,
			Queue::Action::Pressed, 2.1), "out-of-range key was queued");
		Require(!queue.Push(Queue::Device::Mouse, Queue::MouseButtonCount,
			Queue::Action::Pressed, 2.2), "out-of-range mouse button was queued");
		Require(queue.Push(Queue::Device::GamepadConnection, 0,
			Queue::Action::Pressed, 2.25, 2)
			&& queue.Push(Queue::Device::GamepadButton, 4,
				Queue::Action::Pressed, 2.30, 2),
			"valid gamepad transitions were rejected");
		Require(!queue.Push(Queue::Device::GamepadButton,
			Queue::GamepadButtonCount, Queue::Action::Pressed, 2.31, 2)
			&& !queue.Push(Queue::Device::GamepadConnection, 0,
				Queue::Action::Pressed, 2.32, Queue::GamepadCount),
			"out-of-range gamepad transition was queued");
		Require(!queue.Push(Queue::Device::Keyboard, 66, Queue::Action::Pressed,
			std::numeric_limits<double>::quiet_NaN()), "non-finite timestamp was queued");

		const Queue::FrameSnapshot& frame = queue.Freeze();
		Require(frame.FrameNumber == 1 && frame.Events.size() == 7,
			"frame did not freeze exactly the accepted event batch");
		Require(frame.FirstSequence == 1 && frame.LastSequence == 7,
			"frame sequence range is incorrect");
		for (size_t index = 0; index < frame.Events.size(); ++index)
			Require(frame.Events[index].Sequence == index + 1,
				"event sequence is not contiguous and ordered");
		Require(frame.Events.front().Timestamp == 1.25
			&& frame.Events[4].Timestamp == 2.0
			&& frame.Events[5].Source == Queue::Device::GamepadConnection
			&& frame.Events[6].Source == Queue::Device::GamepadButton
			&& frame.Events[6].DeviceIndex == 2,
			"event timestamps were not preserved");
		Require(frame.WasPressed(Queue::Device::Keyboard, 65)
			&& frame.WasReleased(Queue::Device::Keyboard, 65)
			&& !frame.IsHeld(Queue::Device::Keyboard, 65),
			"press+release between polls lost a keyboard edge");
		Require(frame.WasPressed(Queue::Device::Mouse, 0)
			&& frame.WasReleased(Queue::Device::Mouse, 0)
			&& !frame.IsHeld(Queue::Device::Mouse, 0),
			"press+release between polls lost a mouse edge");

		const Queue::FrameSnapshot& emptyFrame = queue.Freeze();
		Require(emptyFrame.FrameNumber == 2 && emptyFrame.Events.empty()
			&& emptyFrame.FirstSequence == 0 && emptyFrame.LastSequence == 0
			&& !emptyFrame.WasPressed(Queue::Device::Keyboard, 65)
			&& !emptyFrame.WasReleased(Queue::Device::Keyboard, 65),
			"display-frame transitions leaked into the next frozen snapshot");
	}

	void TestFocusLossSynthesizesOrderedReleases()
	{
		using Queue = TomCat::InputEventQueue;
		Queue queue;
		queue.Push(Queue::Device::Keyboard, 87, Queue::Action::Pressed, 3.0);
		queue.Push(Queue::Device::Mouse, 1, Queue::Action::Pressed, 3.1);
		queue.Freeze();
		queue.ReleaseAll(4.0);
		const Queue::FrameSnapshot& frame = queue.Freeze();
		Require(frame.Events.size() == 2 && frame.Events[0].Sequence == 3
			&& frame.Events[1].Sequence == 4
			&& frame.Events[0].Timestamp == 4.0 && frame.Events[1].Timestamp == 4.0,
			"focus-loss releases did not retain queue order and timestamp");
		Require(frame.WasReleased(Queue::Device::Keyboard, 87)
			&& frame.WasReleased(Queue::Device::Mouse, 1)
			&& !frame.IsHeld(Queue::Device::Keyboard, 87)
			&& !frame.IsHeld(Queue::Device::Mouse, 1),
			"focus loss left a digital input latched");
	}

	void TestBoundedQueuePreservesDroppedEdgeSummary()
	{
		using Queue = TomCat::InputEventQueue;
		Queue queue;
		for (size_t index = 0; index < Queue::MaximumEventsPerFrame; ++index)
		{
			Require(queue.Push(Queue::Device::Keyboard, 0,
				Queue::Action::Repeated, static_cast<double>(index)),
				"valid capacity-filling event was rejected");
		}

		// Both transitions exceed the retained-event budget. The ordered payload is
		// bounded, but the frozen digital summary must still expose both edges and
		// the final held state so high-level input queries remain correct.
		Require(queue.Push(Queue::Device::Keyboard, 65,
			Queue::Action::Pressed, 20000.0)
			&& queue.Push(Queue::Device::Keyboard, 65,
				Queue::Action::Released, 20001.0)
			&& queue.Push(Queue::Device::GamepadConnection, 0,
				Queue::Action::Pressed, 20002.0, 2)
			&& queue.Push(Queue::Device::GamepadConnection, 0,
				Queue::Action::Released, 20003.0, 2)
			&& queue.Push(Queue::Device::GamepadButton, 4,
				Queue::Action::Pressed, 20004.0, 2)
			&& queue.Push(Queue::Device::GamepadButton, 4,
				Queue::Action::Released, 20005.0, 2),
			"valid overflow transitions were rejected");

		const Queue::FrameSnapshot& frame = queue.Freeze();
		Require(frame.Events.size() == Queue::MaximumEventsPerFrame,
			"frozen event payload exceeded or undershot its hard limit");
		Require(frame.DroppedEventCount == 6,
			"frozen snapshot did not report every discarded event");
		Require(frame.FirstSequence == 1
			&& frame.LastSequence == Queue::MaximumEventsPerFrame,
			"retained sequence range is incorrect after overflow");
		for (size_t index = 0; index < frame.Events.size(); ++index)
		{
			Require(frame.Events[index].Sequence == index + 1,
				"retained event sequence is not strictly monotonic");
		}
		Require(frame.WasPressed(Queue::Device::Keyboard, 65)
			&& frame.WasReleased(Queue::Device::Keyboard, 65)
			&& !frame.IsHeld(Queue::Device::Keyboard, 65),
			"discarded tail transitions were lost from the digital summary");
		Require(frame.WasGamepadConnected(2)
			&& frame.WasGamepadDisconnected(2)
			&& frame.WasGamepadButtonPressed(2, 4)
			&& frame.WasGamepadButtonReleased(2, 4),
			"discarded gamepad transitions were lost from the edge summary");

		Require(queue.Push(Queue::Device::Mouse, 0,
			Queue::Action::Pressed, 20006.0),
			"post-overflow event was rejected");
		const Queue::FrameSnapshot& nextFrame = queue.Freeze();
		const uint64_t expectedSequence = Queue::MaximumEventsPerFrame + 7;
		Require(nextFrame.Events.size() == 1
			&& nextFrame.Events[0].Sequence == expectedSequence
			&& nextFrame.FirstSequence == expectedSequence
			&& nextFrame.LastSequence == expectedSequence
			&& nextFrame.DroppedEventCount == 0,
			"sequence or overflow state did not advance cleanly across frames");
	}

	void TestGamepadHotPlugEntryPointPreservesOrderedEdges()
	{
		using Queue = TomCat::InputEventQueue;
		TomCat::Input::ClearState();
		TomCat::Input::NotifyGamepadConnection(2, true, 30.0);
		TomCat::Input::NotifyGamepadConnection(2, true, 30.5);
		TomCat::Input::NotifyGamepadConnection(2, false, 31.0);
		TomCat::Input::BeginFrame();

		const Queue::FrameSnapshot& frame = TomCat::Input::GetFrameSnapshot();
		Require(frame.Events.size() == 2,
			"gamepad hot-plug callback did not suppress a duplicate state");
		Require(frame.Events[0].Source == Queue::Device::GamepadConnection
			&& frame.Events[1].Source == Queue::Device::GamepadConnection
			&& frame.Events[0].DeviceIndex == 2
			&& frame.Events[1].DeviceIndex == 2
			&& frame.Events[0].Transition == Queue::Action::Pressed
			&& frame.Events[1].Transition == Queue::Action::Released
			&& frame.Events[0].Sequence < frame.Events[1].Sequence,
			"gamepad hot-plug callback did not preserve ordered connection edges");
		Require(frame.Events[0].Timestamp == 30.0
			&& frame.Events[1].Timestamp == 31.0,
			"gamepad hot-plug callback did not preserve event timestamps");
		Require(frame.WasGamepadConnected(2)
			&& frame.WasGamepadDisconnected(2),
			"gamepad hot-plug callback did not publish its frame edge summary");
		auto& engine = TomCat::Scripting::ScriptEngine::Get();
		engine.CaptureInputState();
		Require(engine.WasGamepadConnected(2)
			&& engine.WasGamepadDisconnected(2),
			"ScriptEngine lost same-frame gamepad connection edges");
		Require(engine.BeginFixedStep(404),
			"could not begin gamepad fixed-step input scope");
		Require(engine.WasGamepadConnected(2)
			&& engine.WasGamepadDisconnected(2),
			"fixed input batch lost same-frame gamepad connection edges");
		engine.EndFixedStep(404);
		Require(engine.BeginFixedStep(404),
			"could not begin gamepad catch-up input scope");
		Require(!engine.WasGamepadConnected(2)
			&& !engine.WasGamepadDisconnected(2),
			"catch-up fixed step replayed gamepad connection edges");
		engine.EndFixedStep(404);
		TomCat::Input::ClearState();
	}

	void TestEditorGameplayInputOwnership()
	{
		using namespace TomCat;
		using Action = InputEventQueue::Action;
		auto& engine = Scripting::ScriptEngine::Get();
		Input::ClearState();
		engine.SetInputEnabled(false);
		Input::NotifyKey(87, Action::Pressed, 50.0);
		Input::NotifyMouseButton(0, Action::Pressed, 50.1);
		Input::NotifyScroll(0, 1);
		Input::BeginFrame();
		engine.CaptureInputState();
		Require(Input::IsKeyPressed(Key::W), "editor authoring input was modified");
		Require(!engine.IsWindowFocused() && !engine.IsKeyHeld(87)
			&& !engine.WasKeyPressed(87) && !engine.IsMouseButtonHeld(0)
			&& engine.GetScrollDelta().Y == 0 && engine.GetInputEvents().empty(),
			"editor input leaked into gameplay");
		engine.SetInputEnabled(true);
		Input::BeginFrame(); engine.CaptureInputState();
		Require(!engine.IsKeyHeld(87) && !engine.IsMouseButtonHeld(0),
			"held editor shortcut became gameplay input on focus gain");
		Input::NotifyKey(87, Action::Released, 51.0);
		Input::NotifyMouseButton(0, Action::Released, 51.1);
		Input::BeginFrame(); engine.CaptureInputState();
		Require(!engine.WasKeyReleased(87) && engine.GetInputEvents().empty(),
			"blocked shortcut release leaked into gameplay");
		Input::NotifyKey(87, Action::Pressed, 52.0);
		Input::BeginFrame(); engine.CaptureInputState();
		Require(engine.IsKeyHeld(87) && engine.WasKeyPressed(87),
			"fresh Game input was not restored");
		engine.SetInputEnabled(false);
		Input::BeginFrame(); engine.CaptureInputState();
		Require(!engine.IsKeyHeld(87) && engine.WasKeyReleased(87),
			"focus loss did not release gameplay key");
		Input::NotifyKey(87, Action::Released, 53.0);
		Input::BeginFrame(); engine.CaptureInputState();
		engine.SetInputEnabled(true);
		Input::ClearState();
	}

	void TestManagedUpdateAndFixedConsumption()
	{
		using Action = TomCat::InputEventQueue::Action;
		TomCat::Input::ClearState();
		TomCat::Input::NotifyMousePosition(12.0f, 18.0f);
		TomCat::Input::NotifyScroll(2.0f, -3.0f);
		TomCat::Input::NotifyKey(65, Action::Pressed, 10.0);
		TomCat::Input::NotifyKey(65, Action::Released, 10.1);
		TomCat::Input::NotifyMouseButton(0, Action::Pressed, 10.2);
		TomCat::Input::NotifyMouseButton(0, Action::Released, 10.3);
		TomCat::Input::BeginFrame();

		auto& engine = TomCat::Scripting::ScriptEngine::Get();
		engine.CaptureInputState();
		RequireTransitions(ObserveInput(), true,
			"display-frame reader did not receive the frozen transitions");
		Require(!engine.IsKeyHeld(65),
			"fast key tap incorrectly remained held in the frozen snapshot");

		auto runtime = std::make_shared<RuntimeProbe>();
		std::vector<InputObservation> fixedObservations;
		std::vector<InputObservation> updateObservations;
		std::vector<std::vector<TomCat::Scripting::NativeInputEventV1>> fixedEvents;
		runtime->OnFixedUpdate = [&]()
		{
			fixedObservations.push_back(ObserveInput());
			fixedEvents.push_back(engine.GetInputEvents());
		};
		runtime->OnUpdate = [&]() { updateObservations.push_back(ObserveInput()); };
		engine.SetRuntime(runtime);

		engine.FixedUpdateAll(101, 1.0f / 60.0f);
		engine.FixedUpdateAll(101, 1.0f / 60.0f);
		engine.CaptureInputState(); // Duplicate capture of the same frozen frame.
		engine.FixedUpdateAll(101, 1.0f / 60.0f);
		engine.FixedUpdateAll(202, 1.0f / 60.0f);
		engine.UpdateAll(101, 1.0f / 60.0f);

		Require(fixedObservations.size() == 4 && updateObservations.size() == 1,
			"script runtime did not receive the expected input observation callbacks");
		RequireTransitions(fixedObservations[0], true,
			"first FixedUpdate did not receive this frame's transitions");
		Require(fixedEvents[0].size() == 4
			&& fixedEvents[0][0].Action
				== TomCat::Scripting::NativeInputActionV1::Pressed
			&& fixedEvents[0][1].Action
				== TomCat::Scripting::NativeInputActionV1::Released
			&& fixedEvents[0][0].Sequence < fixedEvents[0][1].Sequence,
			"first FixedUpdate lost ordered event details");
		RequireTransitions(fixedObservations[1], false,
			"second FixedUpdate replayed this frame's transitions");
		RequireTransitions(fixedObservations[2], false,
			"duplicate CaptureInputState re-armed fixed-step transitions");
		RequireTransitions(fixedObservations[3], true,
			"independent scene did not receive its first fixed-step transitions");
		RequireTransitions(updateObservations[0], true,
			"FixedUpdate consumption removed transitions from Update");

		TomCat::Input::BeginFrame();
		engine.CaptureInputState();
		fixedObservations.clear();
		engine.FixedUpdateAll(101, 1.0f / 60.0f);
		Require(fixedObservations.size() == 1,
			"next-frame FixedUpdate observation was not captured");
		RequireTransitions(fixedObservations[0], false,
			"input transitions leaked into the following display frame");

		TomCat::Input::NotifyKey(65, Action::Pressed, 11.0);
		TomCat::Input::BeginFrame();
		engine.CaptureInputState();
		Require(engine.IsKeyHeld(65) && engine.WasKeyPressed(65)
			&& !engine.WasKeyReleased(65),
			"held state and new-frame pressed edge disagree");
		TomCat::Input::NotifyWindowFocus(false, 11.5);
		TomCat::Input::BeginFrame();
		engine.CaptureInputState();
		Require(!engine.IsWindowFocused() && !engine.IsKeyHeld(65)
			&& engine.WasKeyReleased(65),
			"focus loss did not expose a release and clear held state");

		// No fixed step ran in the previous display frame. Its press must be
		// carried into this scene's next fixed tick together with the later release.
		fixedObservations.clear();
		fixedEvents.clear();
		engine.FixedUpdateAll(101, 1.0f / 60.0f);
		engine.FixedUpdateAll(101, 1.0f / 60.0f);
		Require(fixedObservations.size() == 2
			&& fixedObservations[0].KeyPressed
			&& fixedObservations[0].KeyReleased
			&& !fixedObservations[1].KeyPressed
			&& !fixedObservations[1].KeyReleased,
			"FixedUpdate did not consume cross-display-frame transitions exactly once");
		Require(fixedEvents[0].size() == 2
			&& fixedEvents[0][0].FrameNumber < fixedEvents[0][1].FrameNumber
			&& fixedEvents[0][0].Action
				== TomCat::Scripting::NativeInputActionV1::Pressed
			&& fixedEvents[0][1].Action
				== TomCat::Scripting::NativeInputActionV1::Released
			&& fixedEvents[1].empty(),
			"FixedUpdate ordered batch did not span or consume display frames correctly");

		engine.SetRuntime({});
		TomCat::Input::ClearState();
	}

	void TestFixedStepScopeIncludesPhysicsCallbacks()
	{
		using Action = TomCat::InputEventQueue::Action;
		using NativeEvent = TomCat::Scripting::NativeInputEventV1;
		TomCat::Input::ClearState();
		TomCat::Input::NotifyKey(65, Action::Pressed, 40.0);
		TomCat::Input::NotifyKey(65, Action::Released, 40.1);
		TomCat::Input::BeginFrame();

		auto& engine = TomCat::Scripting::ScriptEngine::Get();
		engine.CaptureInputState();
		auto runtime = std::make_shared<RuntimeProbe>();
		std::vector<InputObservation> fixedObservations;
		std::vector<InputObservation> physicsObservations;
		std::vector<std::vector<NativeEvent>> fixedEvents;
		std::vector<std::vector<NativeEvent>> physicsEvents;
		runtime->OnFixedUpdate = [&]()
		{
			fixedObservations.push_back(ObserveInput());
			fixedEvents.push_back(engine.GetInputEvents());
		};
		runtime->OnPhysicsEvents = [&]()
		{
			physicsObservations.push_back(ObserveInput());
			physicsEvents.push_back(engine.GetInputEvents());
		};
		engine.SetRuntime(runtime);

		const TomCat::Scripting::NativePhysicsEventV1 collision{};
		auto runSubstep = [&]()
		{
			Require(engine.BeginFixedStep(303),
				"could not begin the fixed-step input scope");
			engine.FixedUpdateAll(303, 1.0f / 60.0f);
			engine.DispatchPhysicsEvents(303,
				std::span<const TomCat::Scripting::NativePhysicsEventV1>(
					&collision, 1));
			engine.EndFixedStep(303);
		};
		runSubstep();
		runSubstep();

		Require(fixedObservations.size() == 2
			&& physicsObservations.size() == 2,
			"fixed-step callbacks were not observed twice");
		Require(fixedObservations[0].KeyPressed
			&& fixedObservations[0].KeyReleased
			&& physicsObservations[0].KeyPressed
			&& physicsObservations[0].KeyReleased,
			"physics callbacks did not share the first substep's input edges");
		Require(fixedEvents[0].size() == 2
			&& physicsEvents[0].size() == 2
			&& fixedEvents[0][0].Sequence == physicsEvents[0][0].Sequence
			&& fixedEvents[0][1].Sequence == physicsEvents[0][1].Sequence,
			"FixedUpdate and physics callbacks did not share one ordered batch");
		Require(!fixedObservations[1].KeyPressed
			&& !fixedObservations[1].KeyReleased
			&& !physicsObservations[1].KeyPressed
			&& !physicsObservations[1].KeyReleased
			&& fixedEvents[1].empty() && physicsEvents[1].empty(),
			"catch-up physics callbacks replayed a consumed one-shot batch");
		Require(engine.WasKeyPressed(65) && engine.WasKeyReleased(65),
			"ending the fixed step did not restore the display-frame input reader");

		engine.SetRuntime({});
		TomCat::Input::ClearState();
	}

	void TestFixedStepRetainsHeldStateWithoutReplayingEdges()
	{
		using Action = TomCat::InputEventQueue::Action;
		TomCat::Input::ClearState();
		TomCat::Input::NotifyKey(65, Action::Pressed, 50.0);
		TomCat::Input::BeginFrame();

		auto& engine = TomCat::Scripting::ScriptEngine::Get();
		engine.CaptureInputState();
		auto runtime = std::make_shared<RuntimeProbe>();
		std::vector<InputObservation> observations;
		runtime->OnFixedUpdate = [&]() { observations.push_back(ObserveInput()); };
		engine.SetRuntime(runtime);

		engine.FixedUpdateAll(505, 1.0f / 60.0f);
		engine.FixedUpdateAll(505, 1.0f / 60.0f);
		Require(observations.size() == 2
			&& observations[0].KeyHeld && observations[1].KeyHeld,
			"catch-up fixed step did not retain the frozen held state");
		Require(observations[0].KeyPressed && !observations[0].KeyReleased
			&& !observations[1].KeyPressed && !observations[1].KeyReleased,
			"catch-up fixed step replayed the key press");

		observations.clear();
		TomCat::Input::NotifyKey(65, Action::Released, 51.0);
		TomCat::Input::BeginFrame();
		engine.CaptureInputState();
		engine.FixedUpdateAll(505, 1.0f / 60.0f);
		engine.FixedUpdateAll(505, 1.0f / 60.0f);
		Require(observations.size() == 2
			&& !observations[0].KeyHeld && !observations[1].KeyHeld,
			"catch-up fixed step did not retain the frozen released state");
		Require(!observations[0].KeyPressed && observations[0].KeyReleased
			&& !observations[1].KeyPressed && !observations[1].KeyReleased,
			"catch-up fixed step replayed the key release");

		engine.SetRuntime({});
		TomCat::Input::ClearState();
	}

	void TestInputEventsCapability()
	{
		using namespace TomCat::Scripting;
		NativeApiV2 envelope = BuildNativeApiV2();
		const std::string name(InputEventsCapabilityName);
		NativeUtf8View nameView{ reinterpret_cast<const uint8_t*>(name.data()),
			name.size() };
		NativeInputEventsApiV1 api;
		uint32_t required = 0;
		Require(envelope.QueryCapability(nameView, 1, &api, sizeof(api), &required)
			== 0 && required == sizeof(api) && api.Version == 1
			&& api.GetBatchInfo && api.CopyEvents,
			"ordered input event capability negotiation failed");
		Require(envelope.QueryCapability(nameView, 2, nullptr, 0, &required)
			== static_cast<int32_t>(ScriptStatus::VersionMismatch),
			"ordered input event capability accepted an unsupported version");

		TomCat::Input::ClearState();
		TomCat::Input::NotifyKey(65, TomCat::InputEventQueue::Action::Pressed, 20.0);
		TomCat::Input::NotifyKey(65, TomCat::InputEventQueue::Action::Released, 20.1);
		TomCat::Input::BeginFrame();
		auto& engine = ScriptEngine::Get();
		engine.CaptureInputState();
		NativeInputEventBatchInfoV1 info;
		Require(api.GetBatchInfo(&info) == 0 && info.EventCount == 2
			&& info.FirstSequence != 0 && info.LastSequence > info.FirstSequence,
			"ordered input event batch metadata is incorrect");
		std::vector<NativeInputEventV1> events(info.EventCount);
		uint32_t count = 0;
		Require(api.CopyEvents(events.data(), static_cast<uint32_t>(events.size()),
			&count) == 0 && count == events.size()
			&& events[0].Action == NativeInputActionV1::Pressed
			&& events[1].Action == NativeInputActionV1::Released
			&& events[0].TimestampSeconds == 20.0
			&& events[1].TimestampSeconds == 20.1,
			"ordered input event ABI did not preserve sequence and timestamps");
		TomCat::Input::ClearState();
	}

	void TestEditorShortcutRouting()
	{
		using Action = TomCat::EditorShortcutAction;
		TomCat::EditorShortcutContext context;
		context.EntityContextFocused = true;
		context.HasSelection = true;
		context.EditingScene = true;

		auto resolve = [&](int keyCode, TomCat::InputModifiers modifiers = {})
		{
			context.KeyCode = keyCode;
			context.Modifiers = modifiers;
			return TomCat::ResolveEditorShortcut(context);
		};
		const TomCat::InputModifiers control{ true, false, false, false };
		const TomCat::InputModifiers controlShift{ true, true, false, false };

		Require(resolve(TomCat::Key::N, control) == Action::NewScene
			&& resolve(TomCat::Key::O, control) == Action::OpenScene
			&& resolve(TomCat::Key::S, control) == Action::SaveScene
			&& resolve(TomCat::Key::S, controlShift) == Action::SaveSceneAs,
			"global scene file shortcuts were not routed");
		Require(resolve(TomCat::Key::Q) == Action::ToolNone
			&& resolve(TomCat::Key::W) == Action::ToolTranslate
			&& resolve(TomCat::Key::E) == Action::ToolRotate
			&& resolve(TomCat::Key::R) == Action::ToolScale
			&& resolve(TomCat::Key::F) == Action::FrameSelection,
			"selected-entity scene tool shortcuts were not routed");
		Require(resolve(TomCat::Key::F2) == Action::RenameSelection
			&& resolve(TomCat::Key::Delete) == Action::DeleteSelection,
			"selected-entity rename/delete shortcuts were not routed");
		Require(resolve(TomCat::Key::X, control) == Action::CutSelection
			&& resolve(TomCat::Key::C, control) == Action::CopySelection
			&& resolve(TomCat::Key::V, control) == Action::PasteSelection
			&& resolve(TomCat::Key::D, control) == Action::DuplicateSelection,
			"selected-entity clipboard shortcuts were not routed");
		Require(resolve(TomCat::Key::Tab, control) == Action::NextWindow
			&& resolve(TomCat::Key::Tab, controlShift) == Action::PreviousWindow,
			"editor panel cycling shortcuts were not routed");
		Require(resolve(TomCat::Key::Z, control) == Action::Undo
			&& resolve(TomCat::Key::Y, control) == Action::Redo,
			"editor history shortcuts were not routed");
		context.EditingScene = false;
		Require(resolve(TomCat::Key::Z, control) == Action::None
			&& resolve(TomCat::Key::Y, control) == Action::None,
			"editor history shortcuts ran outside edit mode");
		context.EditingScene = true;

		context.WantsTextInput = true;
		Require(resolve(TomCat::Key::C, control) == Action::None
			&& resolve(TomCat::Key::Delete) == Action::None
			&& resolve(TomCat::Key::W) == Action::None,
			"text input did not retain entity shortcut ownership");
		Require(resolve(TomCat::Key::S, control) == Action::SaveScene,
			"global save shortcut was lost while editing text");
		context.WantsTextInput = false;

		context.PopupOpen = true;
		Require(resolve(TomCat::Key::S, control) == Action::None
			&& resolve(TomCat::Key::Delete) == Action::None,
			"open popup did not suspend editor shortcuts");
		Require(resolve(TomCat::Key::Z, control) == Action::Undo
			&& resolve(TomCat::Key::Y, control) == Action::Redo,
			"open popup blocked the history shortcuts");
		context.PopupOpen = false;

		context.RepeatCount = 1;
		Require(resolve(TomCat::Key::Delete) == Action::None,
			"repeated key press retriggered an entity command");
		context.RepeatCount = 0;

		const TomCat::InputModifiers controlAlt{ true, false, true, false };
		Require(resolve(TomCat::Key::D, controlAlt) == Action::None,
			"extra modifiers triggered an entity command");

		context.HasSelection = false;
		Require(resolve(TomCat::Key::F) == Action::None
			&& resolve(TomCat::Key::F2) == Action::None
			&& resolve(TomCat::Key::Delete) == Action::None
			&& resolve(TomCat::Key::D, control) == Action::None,
			"selection-only shortcuts ran without a selected entity");
		context.HasSelection = true;

		context.TransformDragActive = true;
		Require(resolve(TomCat::Key::W) == Action::None
			&& resolve(TomCat::Key::F) == Action::None,
			"transform drag allowed a conflicting tool shortcut");
		context.TransformDragActive = false;

		context.EntityContextFocused = false;
		Require(resolve(TomCat::Key::Delete) == Action::None
			&& resolve(TomCat::Key::W) == Action::None,
			"entity shortcuts leaked into an unrelated editor panel");
	}

	void TestScene2DShortcut()
	{
		using Action = TomCat::EditorShortcutAction;
		TomCat::EditorShortcutContext context;
		context.KeyCode = TomCat::Key::Key2;
		context.SceneFocused = true;
		Require(TomCat::ResolveEditorShortcut(context) == Action::ToggleScene2D,
			"Scene 2D shortcut must work without a selection, including during Play");
		context.SceneFocused = false;
		context.EntityContextFocused = true;
		Require(TomCat::ResolveEditorShortcut(context) == Action::None,
			"Scene 2D shortcut leaked into Hierarchy or Inspector");
		context.SceneFocused = true;
		for (bool* blocked : { &context.WantsTextInput, &context.PopupOpen,
			&context.TransformDragActive, &context.Modifiers.Control,
			&context.Modifiers.Shift, &context.Modifiers.Alt, &context.Modifiers.Super })
		{
			*blocked = true;
			Require(TomCat::ResolveEditorShortcut(context) == Action::None,
				"Scene 2D shortcut ignored input ownership or modifiers");
			*blocked = false;
		}
		context.RepeatCount = 1;
		Require(TomCat::ResolveEditorShortcut(context) == Action::None,
			"holding 2 repeatedly toggled the Scene camera");
	}

	void TestImGuiEventCaptureChannels()
	{
		ImGuiContext* previousContext = ImGui::GetCurrentContext();
		ImGuiContext* testContext = ImGui::CreateContext();
		ImGuiIO& io = ImGui::GetIO();
		io.WantCaptureKeyboard = true;
		io.WantCaptureMouse = true;

		TomCat::ImGuiLayer layer;
		layer.BlockMouseEvents(true);
		layer.BlockKeyboardEvents(false);
		TomCat::KeyPressedEvent key(TomCat::Key::W, 0, {});
		TomCat::MouseButtonPressedEvent mouse(TomCat::Mouse::ButtonLeft, {});
		layer.OnEvent(key);
		layer.OnEvent(mouse);
		Require(!key.m_Handled && mouse.m_Handled,
			"keyboard shortcut channel was captured with the mouse channel");

		layer.BlockKeyboardEvents(true);
		TomCat::KeyPressedEvent capturedKey(TomCat::Key::W, 0, {});
		layer.OnEvent(capturedKey);
		Require(capturedKey.m_Handled,
			"enabled keyboard capture did not consume keyboard input");

		layer.BlockMouseEvents(false);
		TomCat::MouseButtonPressedEvent releasedMouse(
			TomCat::Mouse::ButtonLeft, {});
		layer.OnEvent(releasedMouse);
		Require(!releasedMouse.m_Handled,
			"disabled mouse capture still consumed mouse input");

		ImGui::DestroyContext(testContext);
		ImGui::SetCurrentContext(previousContext);
	}

}

static void TestAutomationInputIsolation()
{
    using namespace TomCat;
    Input::ClearState();
    Input::NotifyKey(65, InputEventQueue::Action::Pressed, 0);
    Input::BeginFrame();
    Require(Input::IsKeyPressed(KeyCode(65)), "physical setup failed");
    Input::AutomationFrame frame;
    InputEventQueue queue;
    (void)queue.Push(InputEventQueue::Device::Keyboard, 68, InputEventQueue::Action::Pressed, 0);
    queue.Freeze(); frame.Snapshot = queue.GetSnapshot();
    frame.Text = "test"; frame.MouseX = 12; frame.ScrollY = -2;
    Input::SetAutomationFrame(frame);
    const auto serial = Input::GetFrameSnapshot().FrameNumber;
    Input::BeginFrame();
    Require(Input::GetFrameSnapshot().FrameNumber == serial, "physical frame advanced automation input");
    Require(!Input::IsKeyPressed(KeyCode(65)) && Input::IsKeyPressed(KeyCode(68)), "physical key leaked into test input");
    Require(Input::GetTextInput() == "test" && Input::GetMouseX() == 12 && Input::ConsumeScrollDelta().second == -2,
        "automation snapshot lost text/pointer/scroll");
    Require(Input::SetClipboardText("private") && Input::GetClipboardText() == "private", "test clipboard failed");
    queue.Freeze(); frame.Snapshot = queue.GetSnapshot(); frame.Text.clear();
    Input::SetAutomationFrame(frame);
    Require(Input::GetFrameSnapshot().FrameNumber > serial && !Input::GetFrameSnapshot().KeysPressed[68]
        && Input::IsKeyPressed(KeyCode(68)), "held state or single-frame edge semantics failed");
    Input::ClearAutomationFrame(); Input::BeginFrame();
    Require(Input::IsKeyPressed(KeyCode(65)) && !Input::IsKeyPressed(KeyCode(68)), "physical input did not resume");
    Input::ClearState();
    Require(!Input::IsKeyPressed(KeyCode(65)), "clear left stale physical snapshot");
}

	void TestSyntheticKeysSurviveFocusLoss()
	{
		using Queue = TomCat::InputEventQueue;
		TomCat::Input::ClearState();
		constexpr uint32_t key = 68; // D
		constexpr uint32_t physical = 65; // A

		// A held synthetic key is visible from the next frame, without focus.
		TomCat::Input::NotifyWindowFocus(false, 1.0);
		Require(TomCat::Input::InjectKey(key, true),
			"InjectKey rejected a valid key while unfocused");
		TomCat::Input::NotifyKey(physical, Queue::Action::Pressed, 1.1);
		TomCat::Input::BeginFrame();
		const auto& unfocused = TomCat::Input::GetFrameSnapshot();
		Require(unfocused.WasPressed(Queue::Device::Keyboard, key)
			&& unfocused.IsHeld(Queue::Device::Keyboard, key),
			"Synthetic press must arrive while the window is unfocused");
		Require(!unfocused.IsHeld(Queue::Device::Keyboard, physical),
			"Physical presses must still be ignored without focus");

		// Focus round trips release physical keys but keep synthetic ones.
		TomCat::Input::NotifyWindowFocus(true, 2.0);
		TomCat::Input::NotifyKey(physical, Queue::Action::Pressed, 2.1);
		TomCat::Input::BeginFrame();
		TomCat::Input::NotifyWindowFocus(false, 3.0);
		TomCat::Input::BeginFrame();
		const auto& refocused = TomCat::Input::GetFrameSnapshot();
		Require(refocused.WasReleased(Queue::Device::Keyboard, physical)
			&& !refocused.IsHeld(Queue::Device::Keyboard, physical),
			"Focus loss must still release physical keys");
		Require(refocused.IsHeld(Queue::Device::Keyboard, key)
			&& !refocused.WasReleased(Queue::Device::Keyboard, key)
			&& TomCat::Input::IsKeyInjected(key),
			"Focus loss must not release a synthetic key");

		TomCat::Input::ReleaseInjectedKeys();
		TomCat::Input::BeginFrame();
		Require(TomCat::Input::GetFrameSnapshot().WasReleased(Queue::Device::Keyboard, key)
			&& !TomCat::Input::IsKeyInjected(key),
			"ReleaseInjectedKeys must release held synthetic keys");

		// A tap held for two frames: pressed+held, held, then released.
		Require(TomCat::Input::InjectKeyTap(key, 2), "InjectKeyTap rejected 2 frames");
		TomCat::Input::BeginFrame();
		const auto& first = TomCat::Input::GetFrameSnapshot();
		Require(first.WasPressed(Queue::Device::Keyboard, key)
			&& first.IsHeld(Queue::Device::Keyboard, key),
			"Tap frame 1 must be a press that reads held");
		TomCat::Input::BeginFrame();
		const auto& second = TomCat::Input::GetFrameSnapshot();
		Require(!second.WasPressed(Queue::Device::Keyboard, key)
			&& second.IsHeld(Queue::Device::Keyboard, key),
			"Tap frame 2 must still read held");
		TomCat::Input::BeginFrame();
		const auto& third = TomCat::Input::GetFrameSnapshot();
		Require(third.WasReleased(Queue::Device::Keyboard, key)
			&& !third.IsHeld(Queue::Device::Keyboard, key),
			"Tap must release after its hold frames");

		Require(!TomCat::Input::InjectKey(Queue::KeyCount, true)
			&& !TomCat::Input::InjectKeyTap(key, 0)
			&& !TomCat::Input::InjectKeyTap(key, 3601),
			"Invalid synthetic key arguments must be rejected");
		TomCat::Input::ClearState();
	}

	void TestSyntheticMouseSurvivesFocusLoss()
	{
		using Queue = TomCat::InputEventQueue;
		TomCat::Input::ClearState();
		constexpr uint32_t left = 0;

		// Position override: visible from the next frame and immune to real motion.
		TomCat::Input::NotifyMousePosition(5.0f, 6.0f);
		TomCat::Input::BeginFrame();
		Require(TomCat::Input::GetMouseX() == 5.0f, "physical cursor not sampled");
		Require(TomCat::Input::InjectMousePosition(120.0f, 48.0f),
			"InjectMousePosition rejected a finite point");
		Require(TomCat::Input::HasInjectedPointer(), "injected pointer not reported");
		TomCat::Input::NotifyMousePosition(7.0f, 8.0f);
		TomCat::Input::BeginFrame();
		Require(TomCat::Input::GetMouseX() == 120.0f && TomCat::Input::GetMouseY() == 48.0f,
			"synthetic cursor must override physical motion");

		// Click while unfocused: press is visible and focus loss keeps it held.
		TomCat::Input::NotifyWindowFocus(false, 1.0);
		Require(TomCat::Input::InjectMouseButtonTap(left, 2), "InjectMouseButtonTap rejected 2 frames");
		TomCat::Input::BeginFrame();
		const auto& first = TomCat::Input::GetFrameSnapshot();
		Require(first.WasPressed(Queue::Device::Mouse, left)
			&& first.IsHeld(Queue::Device::Mouse, left),
			"synthetic click must arrive while unfocused");
		TomCat::Input::NotifyWindowFocus(true, 2.0);
		TomCat::Input::NotifyWindowFocus(false, 2.5);
		TomCat::Input::BeginFrame();
		const auto& second = TomCat::Input::GetFrameSnapshot();
		Require(second.IsHeld(Queue::Device::Mouse, left)
			&& !second.WasReleased(Queue::Device::Mouse, left),
			"focus loss must not release a synthetic button");
		TomCat::Input::BeginFrame();
		const auto& third = TomCat::Input::GetFrameSnapshot();
		Require(third.WasReleased(Queue::Device::Mouse, left)
			&& !third.IsHeld(Queue::Device::Mouse, left),
			"synthetic click must release after its hold frames");

		// Release returns control of the cursor to the platform.
		TomCat::Input::ReleaseInjectedMouse();
		Require(!TomCat::Input::HasInjectedPointer(), "ReleaseInjectedMouse left state behind");
		TomCat::Input::BeginFrame();
		Require(TomCat::Input::GetMouseX() == 7.0f, "physical cursor did not resume");

		Require(!TomCat::Input::InjectMouseButton(Queue::MouseButtonCount, true)
			&& !TomCat::Input::InjectMouseButtonTap(left, 0)
			&& !TomCat::Input::InjectMouseButtonTap(left, 3601)
			&& !TomCat::Input::InjectMousePosition(std::numeric_limits<float>::quiet_NaN(), 0.0f),
			"invalid synthetic mouse arguments must be rejected");
		TomCat::Input::ClearState();
	}

	void TestTouchQueueAndSynthesizedMouseFilter()
	{
		using Queue = TomCat::InputEventQueue;
		TomCat::Input::ClearState();
		TomCat::Input::SetSynthesizedMouseFilter(true);

		Require(TomCat::Input::NotifyTouch(10, Queue::TouchPhase::Began, 120.0f, 240.0f, 1.0),
			"touch began rejected");
		Require(TomCat::Input::SetTouchCaptureOwner(10, Queue::TouchCaptureOwner::UI),
			"failed to assign touch capture owner");
		Require(TomCat::Input::NotifyTouch(11, Queue::TouchPhase::Began, 400.0f, 300.0f, 1.02),
			"second touch finger rejected");
		Require(TomCat::Input::SetTouchCaptureOwner(11, Queue::TouchCaptureOwner::VirtualJoystick),
			"failed to assign joystick owner");
		TomCat::Input::NotifyMouseButton(0, Queue::Action::Pressed, 1.03);
		TomCat::Input::BeginFrame();

		const auto& snap = TomCat::Input::GetFrameSnapshot();
		Require(snap.ActiveTouches.size() == 2, "two active touches expected");
		Require(snap.TouchEvents.size() == 2, "two touch events expected");
		Require(!snap.WasPressed(Queue::Device::Mouse, 0),
			"synthesized mouse press during touch was not filtered");
		Require(TomCat::Input::GetTouchCaptureOwner(10) == Queue::TouchCaptureOwner::UI
			&& TomCat::Input::GetTouchCaptureOwner(11) == Queue::TouchCaptureOwner::VirtualJoystick,
			"touch capture ownership was not preserved");

		TomCat::Input::NotifyWindowFocus(false, 2.0);
		TomCat::Input::BeginFrame();
		const auto& lost = TomCat::Input::GetFrameSnapshot();
		Require(lost.ActiveTouches.empty(), "focus loss left active touches behind");
		Require(lost.TouchEvents.size() == 2
			&& lost.TouchEvents[0].Phase == Queue::TouchPhase::Canceled
			&& lost.TouchEvents[0].CancelReason == Queue::TouchCancelReason::FocusLost,
			"focus loss did not emit TouchCancelReason::FocusLost");
		TomCat::Input::ClearState();
	}

	void TestInputActionAssetMigrationBufferAndRebind()
	{
		TomCat::InputActionAsset asset = TomCat::InputActionAsset::CreateDefault();
		const std::string yaml = asset.SerializeToYaml();
		TomCat::InputActionAsset reloaded;
		std::string err;
		Require(reloaded.DeserializeFromYaml(yaml, &err), "InputActionAsset YAML round-trip failed");
		Require(reloaded.Maps.size() == asset.Maps.size(), "Map count mismatch after round-trip");

		auto* gameplay = reloaded.FindMapByName("Gameplay");
		Require(gameplay != nullptr && gameplay->Actions.size() >= 2, "Default Gameplay map missing");
		TomCat::UUID jumpBindingId = gameplay->Actions[1].Bindings[0].Id;
		gameplay->Actions[1].Name = "Leap";

		TomCat::InputPlayerOverrideSet overrides;
		TomCat::InputBindingDef customBind = gameplay->Actions[1].Bindings[0];
		customBind.Code = static_cast<uint32_t>(TomCat::Key::K);
		overrides.Overrides.push_back({ TomCat::InputDeviceScheme::KeyboardMouse, jumpBindingId, customBind });
		TomCat::InputActionAsset applied = reloaded.ApplyOverrides(overrides);
		const auto* resolved = applied.FindBindingById(jumpBindingId);
		Require(resolved && resolved->Code == static_cast<uint32_t>(TomCat::Key::K),
			"Player override by stable binding ID failed after action rename");

		const std::string legacyValid = R"({
			"schema": 1,
			"map": "Gameplay",
			"actions": [
				{ "name": "Jump", "bindings": [ { "kind": "Key", "code": 74, "scale": 1.0, "deadZone": 0.0 } ] }
			]
		})";
		auto migOk = asset.MigrateSchema1Rebinds(legacyValid);
		Require(migOk.Succeeded && migOk.MigratedBindings == 1 && migOk.Conflicts.empty(),
			"Schema 1 valid migration failed");

		const std::string legacyConflict = R"({
			"schema": 1,
			"map": "Gameplay",
			"actions": [
				{ "name": "RenamedMissingAction", "bindings": [ { "kind": "Key", "code": 74, "scale": 1.0, "deadZone": 0.0 } ] }
			]
		})";
		auto migConflict = asset.MigrateSchema1Rebinds(legacyConflict);
		Require(!migConflict.Succeeded && !migConflict.Conflicts.empty(),
			"Schema 1 ambiguous/missing action must report conflicts without silent rebind");

		TomCat::InputActionBuffer buffer(2);
		buffer.Enqueue("Jump", 1.00, 0.25, 1.0f);
		buffer.Enqueue("Jump", 1.05, 0.25, 1.0f);
		buffer.Enqueue("Jump", 1.10, 0.25, 1.0f);
		Require(buffer.GetDroppedCount() == 1 && buffer.GetQueuedCount("Jump") == 2,
			"InputActionBuffer overflow did not drop oldest and count");
		TomCat::InputBufferEntry consumed;
		Require(buffer.TryConsumeBuffered("Jump", 1.15, 0.12, &consumed) && consumed.SourceTime == 1.05,
			"TryConsumeBuffered failed within 120ms window");
		Require(buffer.TryConsumeBuffered("Jump", 1.16, 0.12, &consumed) && consumed.SourceTime == 1.10,
			"Second buffered jump was not consumed");
		Require(!buffer.TryConsumeBuffered("Jump", 1.17, 0.12, &consumed),
			"Empty buffer unexpectedly consumed an entry");

		TomCat::InputDeviceTracker tracker(0.25f, 0.10);
		TomCat::InputEventQueue::FrameSnapshot emptySnap;
		TomCat::Input::GamepadSnapshot driftPad;
		driftPad.Connected = true;
		driftPad.Axes[0] = 0.10f;
		tracker.Update(emptySnap, driftPad, 1.0);
		Require(tracker.GetActiveScheme() == TomCat::InputDeviceScheme::KeyboardMouse,
			"Minor stick drift stole KeyboardMouse prompt");
		driftPad.Axes[0] = 0.80f;
		tracker.Update(emptySnap, driftPad, 1.2);
		Require(tracker.GetActiveScheme() == TomCat::InputDeviceScheme::Gamepad,
			"Intentional stick push did not switch prompt to Gamepad");

		TomCat::InputActionAsset swapAsset = TomCat::InputActionAsset::CreateDefault();
		auto* gmap = swapAsset.FindMapByName("Gameplay");
		TomCat::UUID jumpId = gmap->Actions[1].Bindings[0].Id;
		TomCat::UUID interactId = gmap->Actions[2].Bindings[0].Id;
		gmap->Actions[2].Bindings[0].Interaction = TomCat::InputInteractionKind::Hold;
		TomCat::InteractiveRebindSession session;
		session.Begin(jumpId, "Gameplay", gmap->Actions[1].Bindings[0], 10.0, 5.0);
		TomCat::InputEventQueue q;
		auto s0 = q.Freeze();
		Require(session.Tick(s0, {}, swapAsset, 10.1) == TomCat::RebindSessionState::Listening,
			"Rebind session did not transition to Listening once released");
		q.Push(TomCat::InputEventQueue::Device::Keyboard,
			static_cast<uint32_t>(TomCat::Key::E), TomCat::InputEventQueue::Action::Pressed, 10.2);
		auto s1 = q.Freeze();
		Require(session.Tick(s1, {}, swapAsset, 10.2) == TomCat::RebindSessionState::ConflictPending,
			"Rebind to conflicting key E did not enter ConflictPending");
		Require(session.ResolveSwap(swapAsset), "Rebind swap failed");
		Require(swapAsset.FindBindingById(interactId)->Interaction == TomCat::InputInteractionKind::Hold,
			"Swap replaced the other action's interaction");
		Require(swapAsset.FindBindingById(jumpId)->Code == static_cast<uint32_t>(TomCat::Key::E)
			&& swapAsset.FindBindingById(interactId)->Code == static_cast<uint32_t>(TomCat::Key::Space),
			"Rebind swap did not exchange Space and E");
	}

void TestAssetPlayer()
{
	using namespace TomCat;
	auto asset = InputActionAsset::CreateDefault();
	auto gameplay = uint64_t(asset.Maps[0].Id);
	auto ui = uint64_t(asset.Maps[1].Id);
	auto& jump = asset.Maps.front().Actions[1];
	auto key = jump.Bindings[0];
	auto id = uint64_t(jump.Id);
	InputBindingDef mouse;
	mouse.Kind = InputBindingKind::MouseButton;
	jump.Bindings.push_back(mouse);
	auto text = asset.SerializeToYaml();
	std::string error;
	Require(!asset.DeserializeFromYaml("schema: 99\nmaps: []", &error) && asset.SerializeToYaml() == text,
		"Invalid schema changed active input");
	auto invalid = text;
	invalid.replace(invalid.find("kind: Key"), 9, "kind: Unknown");
	Require(!asset.DeserializeFromYaml(invalid) && asset.SerializeToYaml() == text, "Unknown binding accepted");

	ActionFrame f;
	f.Time = 1;
	f.Snapshot.KeysPressed[key.Code] = true;
	f.Snapshot.KeysHeld[87] = f.Snapshot.KeysHeld[68] = true;
	f.Snapshot.MouseButtonsPressed[0] = true;
	for (int hz : {30, 60, 144})
	{
		InputActionRuntime player(asset);
		auto samples = player.Evaluate(f, gameplay);
		Require(std::hypot(samples[0].X, samples[0].Y) <= 1.000001, "WASD exceeds unit circle");
		auto seq = samples[1].Sequence;
		Require(seq && (samples[1].Flags & 6) == 6, "Same frame tap lost");
		ActionFrame empty;
		for (int i=1; i*4<hz; ++i) { empty.Time=1+double(i)/hz; player.Evaluate(empty,gameplay); }
		for (double at : {1.249, 1.250})
		{
			empty.Time = at;
			Require(player.Evaluate(empty, gameplay)[1].Sequence == seq, "Early expiry");
		}
		Require(player.Confirm(id,seq) && !player.Confirm(id,seq), "Repeated confirmation");
		Require(!player.Evaluate(empty,gameplay)[1].Sequence, "Duplicate physical binding fired twice");
		empty.Time = 1.251;
		InputActionRuntime expiry(asset);
		expiry.Evaluate(f,gameplay);
		Require(!expiry.Evaluate(empty,gameplay)[1].Sequence, "Late expiry");
	}
	InputActionRuntime player(asset);
	ActionRecording trace;
	trace.Record(player,f,gameplay);
	ActionFrame held;
	held.Time = 1.05;
	held.Snapshot.KeysHeld[key.Code] = true;
	trace.Record(player,held,ui);
	trace.Record(player,held,gameplay);
	Require(!player.Samples()[1].Sequence, "Input leaked on menu close");
	Require(trace.Compare(InputActionRuntime(asset)) == trace.Steps.size(), "Replay mismatch");
	player.Evaluate(held,ui);
	f.Time = 1.1;
	player.Evaluate(f,gameplay);
	Require(player.Samples()[1].Sequence != 0, "Fresh input dropped on context switch");
	f.Focused = false;
	player.Evaluate(f,gameplay);
	f.Focused = true;
	f.Snapshot.KeysHeld[key.Code] = true;
	Require(!player.Evaluate(f,gameplay)[1].Sequence, "Input leaked on focus restore");
	InputActionRuntime second(asset,1);
	ActionFrame pad;
	pad.Pad.Connected = true;
	pad.Snapshot.KeysPressed[key.Code] = true;
	Require(!second.Evaluate(pad,gameplay)[1].Sequence, "Keyboard reached player two");
	pad.Pad.Buttons[0] = pad.Snapshot.GamepadButtonsPressed[1][0] = true;
	Require(second.Evaluate(pad,gameplay)[1].Sequence != 0, "Player two button lost");
	InputActionRuntime joined(asset,1);
	joined.DeviceChanged();
	Require(!joined.Evaluate(pad,gameplay)[1].Sequence,"Join press fired gameplay");
	Require(!joined.Evaluate(pad,gameplay)[1].Sequence,"Held join fired gameplay");
	ActionFrame detached;
	auto canceled = second.Evaluate(detached,gameplay);
	Require(canceled.size()==1 && (canceled.front().Flags & ActionSample::Canceled), "Disconnect lost cancellation");
	second.Evaluate(detached,gameplay);
	Require(!second.Evaluate(pad,gameplay)[1].Sequence, "Reconnect synthesized a press");
	ActionFrame up;
	up.Pad.Connected=true;
	second.Evaluate(up,gameplay);
	joined.Evaluate(up,gameplay);
	Require(joined.Evaluate(pad,gameplay)[1].Sequence!=0,"Joined player input stayed blocked");
	Require(second.Evaluate(pad,gameplay)[1].Sequence != 0, "Reconnected pad stayed blocked");
	trace.Steps[1].Expected[0].Flags ^= 1;
	Require(trace.Compare(InputActionRuntime(asset)) == 1, "Divergence not located");
	auto path = std::filesystem::temp_directory_path() / ("actions-" + std::to_string(uint64_t(UUID())) + ".yaml");
	Require(!player.SetKey(key.Id,87,path,error) && !std::filesystem::exists(path), "Remap stole WASD");
	Require(player.SetKey(key.Id,76,path,error), "Could not save override");
	Require(!player.SetKey(key.Id,75,path/"bad.yaml",error), "Invalid destination accepted");
	ActionFrame persisted;
	persisted.Snapshot.KeysPressed[76]=true;
	Require(player.Evaluate(persisted,gameplay)[1].Sequence!=0, "Failed save replaced live binding");
	InputActionRuntime restored(asset);
	Require(restored.LoadOverrides(path,error), "Could not load override");
	ActionFrame remap;
	remap.Snapshot.KeysPressed[76]=true;
	Require(restored.Evaluate(remap,gameplay)[1].Sequence && !InputActionRuntime(asset).Evaluate(remap,gameplay)[1].Sequence,
		"Personal binding failed to persist or changed project source");
	std::filesystem::remove(path);
}

void TestGameplayTools()
{
    using namespace TomCat;
    GamepadPairing devices;
    GamepadPairing::Devices pads{};
    std::array<bool,GamepadPairing::None> active{true,true};
    pads[2]="alpha"; pads[5]="beta";
    Require(devices.Assign(0,5,pads) && !devices.Assign(1,5,pads) && devices.Assign(1,2,pads),"Exclusive pairing");
    pads[5].clear(); devices.Refresh(pads,active);
    Require(devices.Device(0)==GamepadPairing::None && devices.Device(1)==2,"Pad removal affected other player");
    pads[3]="beta"; devices.Refresh(pads,active);
    Require(devices.Device(0)==3,"Port migration failed");
    devices.Release(0); devices.Refresh(pads,active);
    Require(devices.Device(0)==GamepadPairing::None && devices.Assign(1,3,pads),"Leave did not free pad");
    pads[3].clear(); pads[4]=pads[6]="beta"; devices.Refresh(pads,active);
    Require(devices.Device(1)==GamepadPairing::None,"Ambiguous pad auto-claimed");

    VfxGraph graph, roundtrip;
    graph.Sphere=true; graph.Stretched=true; graph.Count=100000; graph.Drag=2;
    auto json=graph.Serialize();
    std::string error;
    Require(roundtrip.Parse(json,error) && roundtrip.Serialize()==json,"VFX graph round trip");
    Require(roundtrip.Offset(5,.2f,8)==graph.Offset(5,.2f,8),"Particle seed mismatch");
    json.replace(json.find("\"Next\": 2"),9,"\"Next\": 1");
    Require(!roundtrip.Parse(json,error) && roundtrip.Count==100000,"Cyclic graph accepted");
    VfxGraph dag;
    dag.Expand();
    dag.Nodes[0].Op="Rate";
    dag.Nodes[0].Value=30;
    dag.Nodes[1].Links.push_back(5);
    dag.Nodes.push_back({5,"Speed",.5f,{6}});
    dag.Nodes.push_back({6,"Stretched",1,{}});
    std::vector<VfxGraph> streams;
    Require(roundtrip.Parse(dag.Serialize(),error) && roundtrip.Compile(streams,error) &&
        streams.size()==2 && streams[1].Stretched && streams[1].Speed==2 && streams[1].Gravity==0 &&
        streams[0].Gravity==-10 && streams[0].Interval>0,"VFX branch compiler");
    dag.Nodes[4].Links={5};
    Require(!dag.Compile(streams,error) && streams.empty(),"Cyclic branch accepted");
    dag.Nodes[4].Links={6};
    dag.Count=60000;
    Require(!dag.Compile(streams,error),"Aggregate budget bypassed");
    PlacementRule rule;
    Require(rule.Parse(R"({"Version":1,"Side":8,"Seed":19,"CellSize":32,"Prototypes":3})",error),"PCG parse failed");
    TerrainSurfaceV2 surface;
    surface.InitializeSingleTile(-1,0);
    surface.FlattenAll(8);
    auto scene=CreateRef<Scene>();
    auto preview=[&] { return PlacementBake::Preview(*scene,42,77,surface,glm::mat4(1),rule,{-1,0}); };
    auto plan=preview();
    Require(plan.Count==64 && plan.Added==3 && plan.Apply(*scene),"PCG write failed");
    Require(preview().Unchanged==3 && !plan.Apply(*scene),"PCG duplicate write");
    std::string document;
    Require(SceneSerializer(scene).SerializeDocument(document,error),"PCG scene serialization");
    scene=CreateRef<Scene>();
    Require(SceneSerializer(scene).DeserializeDocument({document.begin(),document.end()},"pcg.tomcat",false),"PCG scene reload");
    Require(preview().Unchanged==3,"PCG lost ownership after reload");
    std::vector<HlodSourceMeshEntry> entries;
    Require(BatchHlodBuilder::CollectEntriesFromScene(*scene,entries)==64,"Foliage omitted from HLOD");
    auto folder=std::filesystem::temp_directory_path()/("TC-PCG-"+std::to_string(uint64_t(UUID())));
    auto report=BatchHlodBuilder::BuildAndExportProxies(entries,{},folder);
    Require(report.Succeeded && report.ClustersRebuilt==1 && report.Clusters[0].CellX==-1 &&
        std::filesystem::file_size(report.Clusters[0].ExportedObjPath)>0,"Foliage HLOD export failed");
    std::unordered_map<uint64_t,HlodClusterResult> cache;
    cache[BatchHlodBuilder::MakeClusterKey(-1,0,0)]=report.Clusters[0];
    Require(BatchHlodBuilder::BuildAndExportProxies(entries,{},folder,&cache).ClustersReused==1,"PCG HLOD reuse failed");
    auto field=scene->FindEntityByUUID(UUID(plan.Changes.front().Entity));
    auto& fc=field.GetComponent<FoliageComponent>();
    fc.EnsureInstancesDecoded();
    fc.Instances[0].Position.x+=1;
    rule.Seed++;
    auto regen=preview();
    Require(regen.Protected==1 && regen.Updated==2 && regen.Apply(*scene),"PCG clobbered a hand edit");
    entries.clear();
    BatchHlodBuilder::CollectEntriesFromScene(*scene,entries);
    Require(BatchHlodBuilder::BuildAndExportProxies(entries,{},folder,&cache).ClustersRebuilt==1,"Stale PCG HLOD");
    std::filesystem::remove(report.Clusters[0].ExportedObjPath);
    std::filesystem::remove(folder);
}

void TestNavigation()
{
	using namespace TomCat;
	NavigationGeometry geo;
	geo.AddBox(glm::mat4(1),{0,-.25f,0},{8,.25f,8});
	geo.AddBox(glm::mat4(1),{0,1,0},{.3f,1,3});
	NavigationMesh mesh;
	Require(mesh.Bake(geo), "Recast bake failed");
	auto path=mesh.Find({-5,0,0},{5,0,0});
	Require(path.Status==PathStatus::Complete && path.Corners.size()>=4, "Path failed to route around wall");
	Require(!mesh.Bake({}) && mesh.Revision()==path.Revision, "Failed bake discarded mesh");
	auto streamed=geo;
	streamed.AddBox(glm::mat4(1),{8192,-.25f,0},{128,.25f,128});
	NavigationMesh local;
	Require(local.Bake(streamed,{},glm::vec4(-32,-32,32,32)) &&
		local.Find({-5,0,0},{5,0,0}).Status==PathStatus::Complete,
		"A distant loaded region broke the local path");
	geo.AddBox(glm::mat4(1),{0,1,0},{.3f,1,8});
	Require(mesh.Bake(geo), "Rebuild failed");
	Require(mesh.Find({-5,0,0},{5,0,0},path.Revision).Status==PathStatus::Stale, "Stale route accepted");
	Require(mesh.Find({-5,0,0},{5,0,0}).Status!=PathStatus::Complete, "Crossed sealed wall");
}

int main(int argc,char** argv)
{
    if (argc==2 && std::string_view(argv[1])=="--gamepads")
    {
        if (!glfwInit()) return 1;
        TomCat::GamepadPairing pairing;
        TomCat::GamepadPairing::Devices models{};
        std::vector<uint32_t> ports;
        glfwPollEvents();
        for (int i=GLFW_JOYSTICK_1;i<=GLFW_JOYSTICK_LAST;++i) {
            GLFWgamepadstate state{};
            if (!glfwGetGamepadState(i,&state)) continue;
            ports.push_back(i);
            models[i]=glfwGetJoystickGUID(i);
            std::cout<<"Gamepad "<<i<<" "<<glfwGetGamepadName(i)<<std::endl;
        }
        glfwTerminate();
        std::cout<<"Detected "<<ports.size()<<" mapped gamepads"<<std::endl;
        if (ports.size()<2) return 77;
        return pairing.Assign(0,ports[1],models) && !pairing.Assign(1,ports[1],models) &&
            pairing.Assign(1,ports[0],models) ? 0 : 1;
    }
	try
	{
        TomCat::Log::Init();
        TestGameplayTools();
        TestNavigation();
        TestAssetPlayer();
        TestAutomationInputIsolation();
		TestOrderedQueuePreservesFastTap();
		TestFocusLossSynthesizesOrderedReleases();
		TestSyntheticKeysSurviveFocusLoss();
		TestSyntheticMouseSurvivesFocusLoss();
		TestBoundedQueuePreservesDroppedEdgeSummary();
		TestGamepadHotPlugEntryPointPreservesOrderedEdges();
		TestManagedUpdateAndFixedConsumption();
		TestFixedStepScopeIncludesPhysicsCallbacks();
		TestFixedStepRetainsHeldStateWithoutReplayingEdges();
		TestInputEventsCapability();
		TestEditorShortcutRouting();
		TestScene2DShortcut();
		TestImGuiEventCaptureChannels();
		TestEditorGameplayInputOwnership();
		TestTouchQueueAndSynthesizedMouseFilter();
		TestInputActionAssetMigrationBufferAndRebind();
		std::cout << "Input regression suite passed." << std::endl;
		return 0;
	}
	catch (const std::exception& exception)
	{
		std::cerr << "Input regression failure: " << exception.what() << std::endl;
		return 1;
	}
}
