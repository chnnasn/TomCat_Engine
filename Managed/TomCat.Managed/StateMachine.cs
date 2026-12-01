// Lightweight state-object machine for gameplay AI and animation-style state
// switching. States are objects with Enter/Update/FixedUpdate/Exit lifecycle
// hooks - never an enum plus a switch - so state-local data lives on the state
// and transitions stay named and greppable.

using System;
using System.Collections.Generic;
using System.Text;

namespace TomCat
{
	/// <summary>
	/// Base class for class-based states. Register instances through
	/// <see cref="StateMachine.AddState(string, FsmState)"/>; the machine owns
	/// ticking, and <see cref="Change"/> requests transitions by name.
	/// </summary>
	public abstract class FsmState
	{
		internal StateMachine Machine = null!;
		internal string RegisteredName = "";

		/// <summary>The name this state was registered under.</summary>
		public string Name => RegisteredName;

		/// <summary>The owning machine (set once, before Enter).</summary>
		public StateMachine MachineRef => Machine;

		/// <summary>Seconds spent in this state; valid while it is current.</summary>
		public float TimeInState => Machine.Current == this ? Machine.TimeInState : 0f;

		/// <summary>Called once when this state becomes current.</summary>
		public virtual void Enter() { }

		/// <summary>Called once per displayed frame while current.</summary>
		public virtual void Update(float deltaTime) { }

		/// <summary>Called once per fixed step while current.</summary>
		public virtual void FixedUpdate(float fixedDeltaTime) { }

		/// <summary>Called once when this state stops being current.</summary>
		public virtual void Exit() { }

		/// <summary>Requests a transition by name; returns true when it will run.</summary>
		protected bool Change(string stateName) => Machine.RequestChange(stateName);
	}

	/// <summary>
	/// A state-object machine: named states, lifecycle hooks, guarded
	/// transitions and debug introspection. Tick it from a script's
	/// Update/FixedUpdate - one entity can run several independent machines
	/// (locomotion, combat, ...) side by side.
	/// </summary>
	public sealed class StateMachine
	{
		private sealed class DelegateState : FsmState
		{
			private readonly Action? _onEnter;
			private readonly Action<float>? _onUpdate;
			private readonly Action<float>? _onFixedUpdate;
			private readonly Action? _onExit;

			public DelegateState(Action? onEnter, Action<float>? onUpdate,
				Action<float>? onFixedUpdate, Action? onExit)
			{
				_onEnter = onEnter;
				_onUpdate = onUpdate;
				_onFixedUpdate = onFixedUpdate;
				_onExit = onExit;
			}

			public override void Enter() => _onEnter?.Invoke();
			public override void Update(float deltaTime) => _onUpdate?.Invoke(deltaTime);
			public override void FixedUpdate(float fixedDeltaTime) =>
				_onFixedUpdate?.Invoke(fixedDeltaTime);
			public override void Exit() => _onExit?.Invoke();
		}

		private sealed class Transition
		{
			public readonly string To;
			public readonly Func<bool> Guard;
			public Transition(string to, Func<bool> guard)
			{
				To = to;
				Guard = guard;
			}
		}

		private const int MaxChainedTransitions = 32;

		private readonly string _name;
		private readonly Dictionary<string, FsmState> _states = new();
		private readonly Dictionary<string, List<Transition>> _transitions = new();
		private readonly Queue<string> _history = new();
		private FsmState? _current;
		private FsmState? _initial;
		private string? _pendingChange;
		private bool _switching;
		private float _timeInState;
		private int _maxHistory = 16;

		/// <summary>Optional machine label used by ToString and transition logs.</summary>
		public StateMachine(string name = "") => _name = name;

		/// <summary>True once Start ran and before Stop; a stopped machine can be restarted.</summary>
		public bool IsRunning { get; private set; }

		/// <summary>The current state object, or null before Start.</summary>
		public FsmState? Current => _current;

		/// <summary>The current state's registered name, or "" before Start.</summary>
		public string CurrentName => _current?.RegisteredName ?? "";

		/// <summary>The state before the most recent transition, or "" when none.</summary>
		public string PreviousName { get; private set; } = "";

		/// <summary>Seconds since the current state was entered (guard-checked callers only tick while running).</summary>
		public float TimeInState => _timeInState;

		/// <summary>Completed Update ticks since the current state was entered.</summary>
		public int TicksInState { get; private set; }

		/// <summary>Snapshot of the most recent state names, oldest first.</summary>
		public IReadOnlyList<string> History
		{
			get
			{
				var snapshot = new List<string>(_history);
				return snapshot;
			}
		}

		/// <summary>Maximum remembered transitions (default 16, clamp 0-64).</summary>
		public int MaxHistory
		{
			get => _maxHistory;
			set
			{
				_maxHistory = Math.Clamp(value, 0, 64);
				while (_history.Count > _maxHistory)
					_history.Dequeue();
			}
		}

		/// <summary>When true, every transition logs through Debug.Log.</summary>
		public bool LogTransitions { get; set; }

		/// <summary>
		/// Registers a quick delegate state. Any hook may be null. Returns this
		/// machine so registrations can be chained.
		/// </summary>
		public StateMachine AddState(string name, Action? onEnter = null,
			Action<float>? onUpdate = null, Action? onExit = null)
			=> AddState(name, new DelegateState(onEnter, onUpdate, null, onExit));

		/// <summary>
		/// Registers a delegate state with a fixed-step hook. Returns this machine.
		/// </summary>
		public StateMachine AddState(string name, Action? onEnter,
			Action<float>? onUpdate, Action<float>? onFixedUpdate, Action? onExit)
			=> AddState(name, new DelegateState(onEnter, onUpdate, onFixedUpdate, onExit));

		/// <summary>
		/// Registers a class-based state; its Name is bound to the registration
		/// name. Returns this machine.
		/// </summary>
		public StateMachine AddState(string name, FsmState state)
		{
			if (string.IsNullOrEmpty(name))
				throw new ArgumentException("State names must not be empty.", nameof(name));
			if (state is null)
				throw new ArgumentNullException(nameof(state));
			if (_states.ContainsKey(name))
				throw new InvalidOperationException($"State '{name}' is already registered.");
			if (!ReferenceEquals(state.Machine, null!))
				throw new InvalidOperationException(
					"The state instance is already owned by a machine.");
			state.Machine = this;
			state.RegisteredName = name;
			_states[name] = state;
			return this;
		}

		/// <summary>Sets which registered state Enter runs on Start/Reset.</summary>
		public StateMachine SetInitialState(string name)
		{
			if (!_states.ContainsKey(name))
				throw new InvalidOperationException($"Unknown initial state '{name}'.");
			_initial = _states[name];
			return this;
		}

		/// <summary>
		/// Adds a guarded transition polled after the current state's Update.
		/// Guards run in registration order; the first that returns true wins.
		/// </summary>
		public StateMachine AddTransition(string from, string to, Func<bool> guard)
		{
			if (string.IsNullOrEmpty(from) || string.IsNullOrEmpty(to))
				throw new ArgumentException("Transition endpoints must be named.");
			if (guard is null)
				throw new ArgumentNullException(nameof(guard));
			if (!_transitions.TryGetValue(from, out var list))
			{
				list = new List<Transition>();
				_transitions[from] = list;
			}
			list.Add(new Transition(to, guard));
			return this;
		}

		/// <summary>
		/// Requests an immediate transition. Returns true when the target state
		/// exists (and is not the current state); requests made from inside a
		/// lifecycle callback apply right after that transition completes.
		/// </summary>
		public bool RequestChange(string name)
		{
			if (string.IsNullOrEmpty(name) || !_states.TryGetValue(name, out var next))
				return false;
			if (!IsRunning)
				return false;
			if (ReferenceEquals(_current, next))
				return false;
			if (_switching)
			{
				// Defer so Enter/Exit callbacks cannot re-enter the switch loop.
				_pendingChange = name;
				return true;
			}
			ApplyTransition(next);
			FlushPendingChange();
			return true;
		}

		/// <summary>
		/// Enters the initial state. Calling Start while running restarts from
		/// the initial state (exiting the current one first).
		/// </summary>
		public void Start()
		{
			if (_initial is null)
				throw new InvalidOperationException("SetInitialState was never called.");
			if (IsRunning)
				Stop();
			_pendingChange = null;
			IsRunning = true;
			_timeInState = 0f;
			TicksInState = 0;
			ApplyTransition(_initial, exitCurrent: false);
			FlushPendingChange();
		}

		/// <summary>Exits the current state and freezes until Start or Reset.</summary>
		public void Stop()
		{
			if (!IsRunning)
				return;
			IsRunning = false;
			_pendingChange = null;
			ExitCurrent();
		}

		/// <summary>Stops, clears history and re-enters the initial state.</summary>
		public void Reset()
		{
			Stop();
			_history.Clear();
			_timeInState = 0f;
			TicksInState = 0;
			Start();
		}

		/// <summary>
		/// Ticks the machine while running: runs the current state's Update,
		/// applies any deferred state change, and then polls guarded transitions.
		/// </summary>
		public void Update(float deltaTime)
		{
			if (deltaTime < 0f || !float.IsFinite(deltaTime))
				throw new ArgumentOutOfRangeException(nameof(deltaTime),
					"deltaTime must be finite and non-negative.");
			if (!IsRunning || _current is null)
				return;
			try
			{
				_switching = true;
				_current.Update(deltaTime);
			}
			finally
			{
				_switching = false;
			}
			if (!IsRunning)
				return;
			_timeInState += deltaTime;
			++TicksInState;
			FlushPendingChange();
			PollTransitions();
		}

		/// <summary>Ticks the current state's fixed-step hook.</summary>
		public void FixedUpdate(float fixedDeltaTime)
		{
			if (fixedDeltaTime < 0f || !float.IsFinite(fixedDeltaTime))
				throw new ArgumentOutOfRangeException(nameof(fixedDeltaTime),
					"fixedDeltaTime must be finite and non-negative.");
			if (!IsRunning || _current is null)
				return;
			try
			{
				_switching = true;
				_current.FixedUpdate(fixedDeltaTime);
			}
			finally
			{
				_switching = false;
			}
			FlushPendingChange();
		}

		private void PollTransitions()
		{
			if (!IsRunning || _current is null
				|| !_transitions.TryGetValue(_current.RegisteredName, out var list))
				return;
			foreach (Transition transition in list)
			{
				if (transition.Guard())
				{
					RequestChange(transition.To);
					return;
				}
			}
		}

		private void ApplyTransition(FsmState next, bool exitCurrent = true)
		{
			if (exitCurrent)
				ExitCurrent();
			PreviousName = _current?.RegisteredName ?? "";
			_current = next;
			_timeInState = 0f;
			TicksInState = 0;
			RecordHistory(next.RegisteredName);
			if (LogTransitions)
				Debug.Log(ToString() + " transition -> '" + next.RegisteredName + "'");
			try
			{
				_switching = true;
				next.Enter();
			}
			finally
			{
				_switching = false;
			}
		}

		private void ExitCurrent()
		{
			if (_current is null)
				return;
			try
			{
				_switching = true;
				_current.Exit();
			}
			finally
			{
				_switching = false;
			}
		}

		private void FlushPendingChange()
		{
			int transitions = 0;
			while (_pendingChange is not null && IsRunning)
			{
				string target = _pendingChange;
				_pendingChange = null;
				if (!_states.TryGetValue(target, out var next) || ReferenceEquals(_current, next))
					continue;
				if (++transitions > MaxChainedTransitions)
				{
					throw new InvalidOperationException(
						$"StateMachine '{_name}' exceeded {MaxChainedTransitions} chained transitions " +
						$"while switching to '{target}'.");
				}
				ApplyTransition(next);
			}
			_pendingChange = null;
		}

		private void RecordHistory(string name)
		{
			if (_maxHistory == 0)
				return;
			while (_history.Count >= _maxHistory)
				_history.Dequeue();
			_history.Enqueue(name);
		}

		/// <summary>Machine name, current/previous states and time in state.</summary>
		public override string ToString()
		{
			var text = new StringBuilder("StateMachine");
			if (!string.IsNullOrEmpty(_name))
				text.Append('(').Append(_name).Append(')');
			text.Append(" current='").Append(CurrentName)
				.Append("' previous='").Append(PreviousName)
				.Append("' time=").Append(TimeInState.ToString("0.00"));
			return text.ToString();
		}
	}
}
