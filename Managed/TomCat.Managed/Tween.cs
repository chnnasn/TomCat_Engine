namespace TomCat;

/// <summary>Easing curves for <see cref="Tween"/> interpolation.</summary>
public enum Ease
{
	Linear,
	InQuad,
	OutQuad,
	InOutQuad,
	InCubic,
	OutCubic,
	InOutCubic,
	OutQuart,
	InOutQuart,
	OutQuint,
	OutBack,
}

/// <summary>
/// A frame-driven property animation. Tweens are created from script callbacks
/// (for example <see cref="TweenExtensions.DOMove"/>) and advance once per
/// display frame with scaled <see cref="Time.deltaTime"/>; they die with their
/// owner entity, their scene session, or the Play domain. Exceptions thrown by
/// completion callbacks are reported and skipped - a broken callback never
/// stalls the scene.
/// </summary>
public sealed class Tween
{
	private readonly Action<float[]> _apply;
	private readonly float[] _from;
	private readonly float[] _to;
	private readonly float[] _values;
	private readonly Entity _owner;
	private readonly ulong _session;
	private Ease _ease = Ease.OutQuad;
	private float _duration;
	private float _elapsed;
	private float _delay;
	private int _loopsRemaining = 1;
	private bool _alive = true;
	private bool _completed;
	// Sequences take ownership of appended tweens (Queued = true) and drive
	// them through TickOwned/Complete; a driver tween carries the step machine
	// as its hooks.
	internal bool Queued;
	internal Action<float>? TickHook;
	internal Action? KillHook;
	internal Action? CompleteHook;

	private Tween(Action<float[]> apply, float[] from, float[] to, float duration,
		Entity owner)
	{
		_apply = apply;
		_from = from;
		_to = to;
		_values = new float[from.Length];
		_owner = owner;
		_session = owner.SceneSessionId;
		_duration = float.IsFinite(duration) && duration > 0.0f ? duration : 0.0f;
	}

	/// <summary>
	/// The workhorse: animates a float property towards
	/// <paramref name="endValue"/> over <paramref name="duration"/> seconds.
	/// The getter is captured once at creation.
	/// </summary>
	public static Tween To(Func<float> getter, Action<float> setter, float endValue,
		float duration)
	{
		ArgumentNullException.ThrowIfNull(getter);
		ArgumentNullException.ThrowIfNull(setter);
		Entity context = ScriptExecutionContext.CurrentEntity;
		Tween tween = new(values => setter(values[0]), [getter()], [endValue],
			duration, context);
		TweenRunner.Register(tween);
		return tween;
	}

	/// <summary>Creates a queued animation from pre-captured values.</summary>
	internal static Tween FromTo(Action<float[]> apply, float[] from, float[] to,
		float duration, Entity owner)
	{
		Tween tween = new(apply, from, to, duration, owner);
		TweenRunner.Register(tween);
		return tween;
	}

	/// <summary>Runs <paramref name="progress"/> with the eased 0-1 value.</summary>
	internal static Tween Pulse(Action<float> progress, float duration, Entity owner)
	{
		Tween tween = new(values => progress(values[0]), [0.0f], [1.0f], duration,
			owner);
		TweenRunner.Register(tween);
		return tween;
	}

	internal static Tween Hook(float duration, Action<float> tick, Entity owner)
	{
		Tween tween = new(_ => { }, [0.0f], [1.0f], duration, owner)
		{
			TickHook = tick,
		};
		TweenRunner.Register(tween);
		return tween;
	}

	public Tween SetEase(Ease ease)
	{
		_ease = ease;
		return this;
	}

	public Tween SetDelay(float seconds)
	{
		if (seconds is >= 0.0f && float.IsFinite(seconds))
			_delay = seconds;
		return this;
	}

	/// <summary>
	/// Total play count. 1 (the default) plays once; values &lt;= 0 play until
	/// <see cref="Kill"/>; greater values repeat the animation.
	/// </summary>
	public Tween SetLoops(int loops)
	{
		_loopsRemaining = loops;
		return this;
	}

	public Tween OnComplete(Action callback)
	{
		ArgumentNullException.ThrowIfNull(callback);
		_onComplete += callback;
		return this;
	}

	/// <summary>Whether the tween still exists (running, delayed or queued).</summary>
	public bool IsAlive => _alive;

	/// <summary>Stops the tween without reaching the end value.</summary>
	public void Kill()
	{
		if (!_alive)
			return;
		_alive = false;
		_onComplete = null;
		TickHook = null;
		CompleteHook = null;
		Action? onKill = KillHook;
		KillHook = null;
		onKill?.Invoke();
	}

	/// <summary>Jumps to the end value, finishes and runs completion callbacks.</summary>
	public void Complete()
	{
		if (!_alive)
			return;
		if (!_owner.IsValid)
		{
			Kill();
			return;
		}
		Queued = false;
		_delay = 0.0f;
		_elapsed = _duration;
		Action? onCompleteHook = CompleteHook;
		CompleteHook = null;
		if (onCompleteHook is not null)
		{
			onCompleteHook();
			if (!_alive)
				return;
		}
		ApplyAt(1.0f);
		Finish();
	}

	private Action? _onComplete;

	private void ApplyAt(float progress)
	{
		float eased = EvaluateEase(_ease, progress);
		for (int index = 0; index < _from.Length; ++index)
			_values[index] = _from[index] + (_to[index] - _from[index]) * eased;
		_apply(_values);
	}

	internal void Tick(float deltaTime)
	{
		if (!_alive || Queued)
			return;
		TickCore(deltaTime);
	}

	internal void TickOwned(float deltaTime)
	{
		if (!_alive)
			return;
		TickCore(deltaTime);
	}

	internal void FinishFromHook()
	{
		if (!_alive)
			return;
		Finish();
	}

	private void TickCore(float deltaTime)
	{
		if (!_owner.IsValid)
		{
			// The owner entity died; never write through a stale handle.
			Kill();
			return;
		}
		if (_delay > 0.0f)
		{
			if (deltaTime < _delay)
			{
				_delay -= deltaTime;
				return;
			}
			deltaTime -= _delay;
			_delay = 0.0f;
			if (deltaTime <= 0.0f && _duration > 0.0f)
				return;
		}
		TickHook?.Invoke(deltaTime);
		if (!_alive)
			return;
		if (!_owner.IsValid)
		{
			// A tick hook (for example a sequence callback) may have destroyed the owner.
			Kill();
			return;
		}
		if (_duration <= 0.0f)
		{
			Action? onCompleteHook = CompleteHook;
			CompleteHook = null;
			if (onCompleteHook is not null)
			{
				onCompleteHook();
				if (!_alive)
					return;
			}
			ApplyAt(1.0f);
			Finish();
			return;
		}
		_elapsed += deltaTime;
		if (_elapsed < _duration)
		{
			ApplyAt(_elapsed / _duration);
			return;
		}
		ApplyAt(1.0f);
		if (_loopsRemaining <= 0)
		{
			_elapsed %= _duration;
			return;
		}
		int completedLoops = Math.Max(1, (int)(_elapsed / _duration));
		if (completedLoops < _loopsRemaining)
		{
			_loopsRemaining -= completedLoops;
			_elapsed = MathF.Max(0.0f, _elapsed - completedLoops * _duration);
			return;
		}
		Action? finalCompleteHook = CompleteHook;
		CompleteHook = null;
		if (finalCompleteHook is not null)
		{
			finalCompleteHook();
			if (!_alive)
				return;
		}
		Finish();
	}

	private void Finish()
	{
		_alive = false;
		TickHook = null;
		KillHook = null;
		CompleteHook = null;
		if (_completed)
			return;
		_completed = true;
		Action? callback = _onComplete;
		_onComplete = null;
		try
		{
			callback?.Invoke();
		}
		catch (Exception exception)
		{
			NativeBridge.ReportManagedException(
				$"Tween completion callback threw " +
				$"{exception.GetType().FullName}: {exception.Message} and was skipped.",
				exception);
		}
	}

	internal ulong Session => _session;
	/// <summary>Delay plus one play-through: what a Sequence step waits for.</summary>
	internal float TotalSeconds => _delay + MathF.Max(_duration, 0.0f);

	/// <summary>Shared easing math; unit-testable and used by the runner.</summary>
	internal static float EvaluateEase(Ease ease, float t)
	{
		if (t <= 0.0f)
			return 0.0f;
		if (t >= 1.0f)
			return 1.0f;
		return ease switch
		{
			Ease.Linear => t,
			Ease.InQuad => t * t,
			Ease.OutQuad => 1.0f - (1.0f - t) * (1.0f - t),
			Ease.InOutQuad => t < 0.5f ? 2.0f * t * t : 1.0f - MathF.Pow(-2.0f * t + 2.0f, 2.0f) * 0.5f,
			Ease.InCubic => t * t * t,
			Ease.OutCubic => 1.0f - MathF.Pow(1.0f - t, 3.0f),
			Ease.InOutCubic => t < 0.5f ? 4.0f * t * t * t : 1.0f - MathF.Pow(-2.0f * t + 2.0f, 3.0f) * 0.5f,
			Ease.OutQuart => 1.0f - MathF.Pow(1.0f - t, 4.0f),
			Ease.InOutQuart => t < 0.5f ? 8.0f * t * t * t * t : 1.0f - MathF.Pow(-2.0f * t + 2.0f, 4.0f) * 0.5f,
			Ease.OutQuint => 1.0f - MathF.Pow(1.0f - t, 5.0f),
			Ease.OutBack => 1.0f + 2.70158f * MathF.Pow(t - 1.0f, 3.0f) + 1.70158f * MathF.Pow(t - 1.0f, 2.0f),
			_ => t,
		};
	}
}

/// <summary>
/// Queues tweens, intervals and callbacks on one timeline. Appended tweens
/// stay idle until their turn; <see cref="Play"/> returns a driver tween, so
/// a sequence accepts <see cref="Tween.OnComplete"/> chains and can be killed
/// like any other tween.
/// </summary>
public sealed class Sequence
{
	private sealed record Step(Tween? Tween, Action? Callback, float Seconds);

	private readonly List<Step> _steps = [];
	private float _totalSeconds;
	private int _index;
	private float _elapsedInStep;
	private bool _playing;

	public static Sequence Create() => new();

	/// <summary>Appends a tween; it only starts when the sequence reaches it.</summary>
	public Sequence Append(Tween tween)
	{
		ArgumentNullException.ThrowIfNull(tween);
		if (_playing)
			throw new InvalidOperationException("Cannot modify a sequence after Play.");
		if (tween.Queued)
			throw new InvalidOperationException("Tween is already queued in a sequence.");
		float seconds = tween.TotalSeconds;
		tween.Queued = true;
		TweenRunner.Unregister(tween);
		_steps.Add(new Step(tween, null, seconds));
		_totalSeconds += seconds;
		return this;
	}

	public Sequence AppendInterval(float seconds)
	{
		if (_playing)
			throw new InvalidOperationException("Cannot modify a sequence after Play.");
		if (seconds > 0.0f && float.IsFinite(seconds))
		{
			_steps.Add(new Step(null, null, seconds));
			_totalSeconds += seconds;
		}
		return this;
	}

	public Sequence AppendCallback(Action callback)
	{
		ArgumentNullException.ThrowIfNull(callback);
		if (_playing)
			throw new InvalidOperationException("Cannot modify a sequence after Play.");
		_steps.Add(new Step(null, callback, 0.0f));
		return this;
	}

	public Tween Play()
	{
		if (_playing)
			throw new InvalidOperationException("This sequence is already playing.");
		_playing = true;
		Entity context = ScriptExecutionContext.CurrentEntity;
		List<Step> steps = _steps;
		Sequence sequence = this;
		Tween? driver = null;
		driver = Tween.Hook(_totalSeconds, deltaTime =>
		{
			while (sequence._index < steps.Count)
			{
				if (driver is { IsAlive: false })
					return;
				Step step = steps[sequence._index];
				if (step.Callback is { } callback)
				{
					steps[sequence._index] = step with { Callback = null };
					++sequence._index;
					sequence._elapsedInStep = 0.0f;
					callback();
					continue;
				}
				if (step.Seconds <= 0.0f)
				{
					++sequence._index;
					sequence._elapsedInStep = 0.0f;
					step.Tween?.Complete();
					continue;
				}
				if (deltaTime <= 0.0f)
					return;
				float remaining = step.Seconds - sequence._elapsedInStep;
				sequence._elapsedInStep += deltaTime;
				if (sequence._elapsedInStep < step.Seconds)
				{
					step.Tween?.TickOwned(deltaTime);
					return;
				}
				else
				{
					deltaTime = MathF.Max(0.0f, deltaTime - remaining);
					++sequence._index;
					sequence._elapsedInStep = 0.0f;
					step.Tween?.Complete();
				}
			}
			if (sequence._index >= steps.Count)
			{
				steps.Clear();
				driver?.FinishFromHook();
			}
		}, context);
		driver.KillHook = () =>
		{
			for (int index = 0; index < steps.Count; ++index)
				steps[index].Tween?.Kill();
			steps.Clear();
		};
		driver.CompleteHook = () =>
		{
			while (sequence._index < steps.Count)
			{
				if (driver is { IsAlive: false })
					return;
				Step step = steps[sequence._index];
				++sequence._index;
				sequence._elapsedInStep = 0.0f;
				if (step.Callback is { } callback)
					callback();
				else
					step.Tween?.Complete();
			}
			steps.Clear();
		};
		return driver;
	}
}

/// <summary>
/// Scene-session tween registry. The script host ticks it once per display
/// frame before Update dispatch, clears it when a scene runtime is destroyed
/// and clears everything when a Play domain unloads, so no static ever pins a
/// collectible Assembly-CSharp.
/// </summary>
internal static class TweenRunner
{
	private static readonly object Gate = new();
	private static readonly Dictionary<ulong, List<Tween>> Sessions = [];

	internal static void Register(Tween tween)
	{
		lock (Gate)
		{
			if (!Sessions.TryGetValue(tween.Session, out List<Tween>? list))
				Sessions.Add(tween.Session, list = []);
			list.Add(tween);
		}
	}

	internal static void Unregister(Tween tween)
	{
		lock (Gate)
		{
			if (Sessions.TryGetValue(tween.Session, out List<Tween>? list))
			{
				list.Remove(tween);
				if (list.Count == 0)
					Sessions.Remove(tween.Session);
			}
		}
	}

	internal static void Tick(ulong session, float deltaTime)
	{
		if (deltaTime <= 0.0f || !float.IsFinite(deltaTime))
			return;
		Tween[] snapshot;
		lock (Gate)
		{
			if (!Sessions.TryGetValue(session, out List<Tween>? list) || list.Count == 0)
				return;
			snapshot = list.ToArray();
		}
		foreach (Tween tween in snapshot)
		{
			try
			{
				tween.Tick(deltaTime);
			}
			catch (Exception exception)
			{
				tween.Kill();
				NativeBridge.ReportManagedException(
					$"Tween update threw {exception.GetType().FullName}: " +
					$"{exception.Message}; the tween was stopped.", exception);
			}
		}
		lock (Gate)
		{
			if (Sessions.TryGetValue(session, out List<Tween>? list))
			{
				list.RemoveAll(tween => !tween.IsAlive);
				if (list.Count == 0)
					Sessions.Remove(session);
			}
		}
	}

	internal static void Clear(ulong session)
	{
		lock (Gate)
			Sessions.Remove(session);
	}

	internal static void ClearAll()
	{
		lock (Gate)
			Sessions.Clear();
	}
}

/// <summary>Unity-DOTween-flavoured shorthands for the most common targets.</summary>
public static class TweenExtensions
{
	public static Tween DOMove(this Transform transform, Vector3 target, float duration)
	{
		ArgumentNullException.ThrowIfNull(transform);
		Vector3 start = transform.Position;
		return Tween.FromTo(values =>
				transform.Position = new Vector3(values[0], values[1], values[2]),
			[start.X, start.Y, start.Z], [target.X, target.Y, target.Z],
			duration, transform.Entity);
	}

	public static Tween DOLocalMove(this Transform transform, Vector3 target,
		float duration)
	{
		ArgumentNullException.ThrowIfNull(transform);
		Vector3 start = transform.LocalPosition;
		return Tween.FromTo(values =>
				transform.LocalPosition = new Vector3(values[0], values[1], values[2]),
			[start.X, start.Y, start.Z], [target.X, target.Y, target.Z],
			duration, transform.Entity);
	}

	public static Tween DOScale(this Transform transform, Vector3 target, float duration)
	{
		ArgumentNullException.ThrowIfNull(transform);
		Vector3 start = transform.Scale;
		return Tween.FromTo(values =>
				transform.Scale = new Vector3(values[0], values[1], values[2]),
			[start.X, start.Y, start.Z], [target.X, target.Y, target.Z],
			duration, transform.Entity);
	}

	/// <summary>Camera shake: an oscillating offset that decays with progress.</summary>
	public static Tween DOShakePosition(this Camera camera, float duration,
		float strength = 0.3f)
	{
		ArgumentNullException.ThrowIfNull(camera);
		Transform transform = camera.Entity.GetComponent<Transform>();
		Vector3 basePosition = transform.Position;
		return Tween.Pulse(progress =>
		{
			float decay = 1.0f - progress;
			float offset = MathF.Sin(progress * duration * 70.0f) * strength * decay;
			transform.Position = basePosition + new Vector3(offset, offset * 0.6f, 0.0f);
		}, duration, camera.Entity);
	}

	public static Tween DOColor(this SpriteRenderer sprite, Color target, float duration)
	{
		ArgumentNullException.ThrowIfNull(sprite);
		Color start = sprite.Color;
		return Tween.FromTo(values =>
				sprite.Color = new Color(values[0], values[1], values[2], values[3]),
			[start.R, start.G, start.B, start.A],
			[target.R, target.G, target.B, target.A], duration, sprite.Entity);
	}
}
