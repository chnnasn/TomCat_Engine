using TomCat;

namespace TomCat.Managed.Regression;

internal static unsafe partial class Program
{
	private static void VerifyStateMachineLifecycleRegression()
	{
		var initial = new PatrolState();
		var other = new PatrolState();
		var machine = new StateMachine("lifecycle")
			.AddState("initial", initial)
			.AddState("other", other)
			.SetInitialState("initial");

		machine.Start();
		Equal(1, initial.EnterCount, "initial Start enters the state once");
		Equal(0, initial.ExitCount, "initial Start has no state to exit");
		Equal("", machine.PreviousName, "initial Start has no previous state");
		machine.Update(0.25f);
		machine.Stop();
		machine.Stop();
		Equal(1, initial.ExitCount, "repeated Stop exits the state only once");
		Check(!machine.IsRunning && ReferenceEquals(initial, machine.Current),
			"Stop preserves the current state for inspection");
		Equal("initial", machine.CurrentName, "Stop preserves the current state name");
		Equal("", machine.PreviousName, "Stop preserves the previous state name");
		Equal(0.25f, machine.TimeInState, "Stop preserves elapsed state time");
		Equal(1, machine.TicksInState, "Stop preserves the state's tick count");

		machine.Start();
		Equal(2, initial.EnterCount, "Start after Stop re-enters the initial state");
		Equal(1, initial.ExitCount, "Start after Stop does not exit an inactive state");
		Check(machine.IsRunning && ReferenceEquals(initial, machine.Current),
			"Start after Stop resumes with the initial state");
		Equal("initial", machine.PreviousName, "restart retains previous-state bookkeeping");
		Equal(0.0f, machine.TimeInState, "restart resets elapsed state time");
		Equal(0, machine.TicksInState, "restart resets the state's tick count");

		Check(machine.RequestChange("other"), "ordinary transitions still succeed");
		Equal(2, initial.ExitCount, "ordinary transition exits the active state once");
		Equal(1, other.EnterCount, "ordinary transition enters its target once");
		Equal("initial", machine.PreviousName, "ordinary transition records the source state");
		machine.Start();
		Equal(1, other.ExitCount, "Start while running exits the previous state once");
		Equal(3, initial.EnterCount, "Start while running re-enters the initial state once");
		Equal(2, initial.ExitCount, "Start while running does not exit the initial state early");
		Equal("other", machine.PreviousName, "running restart records the previous current state");

		machine.Update(0.5f);
		machine.Reset();
		Equal(3, initial.ExitCount, "Reset while running exits the current state once");
		Equal(4, initial.EnterCount, "Reset while running enters the initial state once");
		Check(machine.IsRunning && ReferenceEquals(initial, machine.Current),
			"Reset leaves the initial state running");
		Equal("initial", machine.PreviousName, "Reset preserves existing previous-state semantics");
		Check(machine.History.Count == 1 && machine.History[0] == "initial",
			"Reset clears history before recording the initial state");
		Equal(0.0f, machine.TimeInState, "Reset clears elapsed state time");
		Equal(0, machine.TicksInState, "Reset clears the state's tick count");

		Check(machine.RequestChange("other"), "transitions still succeed after Reset");
		Equal(4, initial.ExitCount, "transition after Reset exits the initial state once");
		Equal(2, other.EnterCount, "transition after Reset re-enters the other state once");
		machine.Stop();
		Equal(2, other.ExitCount, "Stop after a transition exits the active state once");
		machine.Reset();
		Equal(2, other.ExitCount, "Reset while stopped does not exit the inactive state");
		Equal(5, initial.EnterCount, "Reset while stopped enters the initial state once");
		Equal("other", machine.PreviousName, "stopped Reset retains previous-state bookkeeping");

		for (int restart = 0; restart < 8; ++restart)
		{
			machine.Stop();
			machine.Stop();
			machine.Start();
			Equal(6 + restart, initial.EnterCount, "repeated restart enters once per cycle");
			Equal(5 + restart, initial.ExitCount, "repeated restart exits once per cycle");
			Equal(2, other.ExitCount, "repeated restart never exits an unrelated state");
		}

		machine.Stop();
		Equal(initial.EnterCount, initial.ExitCount, "final Stop balances initial-state lifecycle calls");
		Equal(other.EnterCount, other.ExitCount, "other-state lifecycle calls remain balanced");

		// Bounded Enter-chain transitions resolve iteratively in order.
		var chainLog = new System.Collections.Generic.List<string>();
		StateMachine chain = null!;
		chain = new StateMachine("chain")
			.AddState("a", onEnter: () => { chainLog.Add("a"); chain.RequestChange("b"); })
			.AddState("b", onEnter: () => { chainLog.Add("b"); chain.RequestChange("c"); })
			.AddState("c", onEnter: () => chainLog.Add("c"))
			.SetInitialState("a");
		chain.Start();
		Equal("c", chain.CurrentName, "chained Enter transitions must settle at the final state");
		Equal("a,b,c", string.Join(",", chainLog), "chained Enter transitions must execute in order");

		// Cyclic Enter transitions must throw InvalidOperationException rather than overflowing the stack.
		StateMachine cycle = null!;
		cycle = new StateMachine("cycle")
			.AddState("ping", onEnter: () => cycle.RequestChange("pong"))
			.AddState("pong", onEnter: () => cycle.RequestChange("ping"))
			.SetInitialState("ping");
		Throws<InvalidOperationException>(() => cycle.Start(),
			"cyclic Enter transitions must trip the chained-transition guard");

		// Calling Stop() inside Update() must not increment counters or poll guards afterwards.
		int guardCallsAfterStop = 0;
		StateMachine stopInUpdate = null!;
		stopInUpdate = new StateMachine("stop-in-update")
			.AddState("active", onUpdate: _ => stopInUpdate.Stop())
			.AddState("next")
			.AddTransition("active", "next", () => { ++guardCallsAfterStop; return true; })
			.SetInitialState("active");
		stopInUpdate.Start();
		stopInUpdate.Update(0.5f);
		Check(!stopInUpdate.IsRunning, "Stop inside Update must leave the machine stopped");
		Equal(0, guardCallsAfterStop, "Stop inside Update must not evaluate transition guards");
		Equal(0.0f, stopInUpdate.TimeInState, "Stop inside Update must not advance TimeInState");
		Equal(0, stopInUpdate.TicksInState, "Stop inside Update must not advance TicksInState");

		// Pending changes requested before an exception/Stop must not leak into a later Start().
		StateMachine stalePending = null!;
		stalePending = new StateMachine("stale-pending")
			.AddState("start", onUpdate: _ =>
			{
				stalePending.RequestChange("other");
				throw new InvalidOperationException("update abort");
			})
			.AddState("other")
			.SetInitialState("start");
		stalePending.Start();
		Throws<InvalidOperationException>(() => stalePending.Update(0.1f),
			"Update exception propagates to caller");
		stalePending.Stop();
		stalePending.Start();
		Equal("start", stalePending.CurrentName,
			"Stop/Start must discard any un-flushed pending transition");

		// Lowering MaxHistory trims existing history immediately.
		chain.MaxHistory = 2;
		Equal(2, chain.History.Count, "lowering MaxHistory must trim existing history entries");
		Equal("b,c", string.Join(",", chain.History), "trimming MaxHistory must keep the newest entries");
	}
}
