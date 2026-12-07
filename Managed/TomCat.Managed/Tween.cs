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
	InSine,
	OutSine,
	InOutSine,
	InQuart,
	InQuint,
	InOutQuint,
	InExpo,
	OutExpo,
	InOutExpo,
	InCirc,
	OutCirc,
	InOutCirc,
	InBack,
	InOutBack,
	InElastic,
	OutElastic,
	InOutElastic,
	InBounce,
	OutBounce,
	InOutBounce,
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
	private bool _unscaledTime;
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

	/// <summary>When true, advances with <see cref="Time.unscaledDeltaTime"/> so UI animations run while paused.</summary>
	public Tween SetUpdate(bool unscaled)
	{
		_unscaledTime = unscaled;
		return this;
	}

	internal bool UsesUnscaledTime => _unscaledTime;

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
			Ease.InQuart => t * t * t * t,
			Ease.OutQuart => 1.0f - MathF.Pow(1.0f - t, 4.0f),
			Ease.InOutQuart => t < 0.5f ? 8.0f * t * t * t * t : 1.0f - MathF.Pow(-2.0f * t + 2.0f, 4.0f) * 0.5f,
			Ease.InQuint => t * t * t * t * t,
			Ease.OutQuint => 1.0f - MathF.Pow(1.0f - t, 5.0f),
			Ease.InOutQuint => t < 0.5f ? 16.0f * t * t * t * t * t : 1.0f - MathF.Pow(-2.0f * t + 2.0f, 5.0f) * 0.5f,
			Ease.InSine => 1.0f - MathF.Cos(t * MathF.PI * 0.5f),
			Ease.OutSine => MathF.Sin(t * MathF.PI * 0.5f),
			Ease.InOutSine => -(MathF.Cos(MathF.PI * t) - 1.0f) * 0.5f,
			Ease.InExpo => MathF.Pow(2.0f, 10.0f * t - 10.0f),
			Ease.OutExpo => 1.0f - MathF.Pow(2.0f, -10.0f * t),
			Ease.InOutExpo => t < 0.5f ? MathF.Pow(2.0f, 20.0f * t - 10.0f) * 0.5f : (2.0f - MathF.Pow(2.0f, -20.0f * t + 10.0f)) * 0.5f,
			Ease.InCirc => 1.0f - MathF.Sqrt(1.0f - t * t),
			Ease.OutCirc => MathF.Sqrt(1.0f - (t - 1.0f) * (t - 1.0f)),
			Ease.InOutCirc => t < 0.5f ? (1.0f - MathF.Sqrt(1.0f - 4.0f * t * t)) * 0.5f : (MathF.Sqrt(1.0f - MathF.Pow(-2.0f * t + 2.0f, 2.0f)) + 1.0f) * 0.5f,
			Ease.InBack => 2.70158f * t * t * t - 1.70158f * t * t,
			Ease.OutBack => 1.0f + 2.70158f * MathF.Pow(t - 1.0f, 3.0f) + 1.70158f * MathF.Pow(t - 1.0f, 2.0f),
			Ease.InOutBack => t < 0.5f
				? (MathF.Pow(2.0f * t, 2.0f) * ((2.5949095f + 1.0f) * 2.0f * t - 2.5949095f)) * 0.5f
				: (MathF.Pow(2.0f * t - 2.0f, 2.0f) * ((2.5949095f + 1.0f) * (t * 2.0f - 2.0f) + 2.5949095f) + 2.0f) * 0.5f,
			Ease.InElastic => -MathF.Pow(2.0f, 10.0f * t - 10.0f) * MathF.Sin((t * 10.0f - 10.75f) * (2.0f * MathF.PI / 3.0f)),
			Ease.OutElastic => MathF.Pow(2.0f, -10.0f * t) * MathF.Sin((t * 10.0f - 0.75f) * (2.0f * MathF.PI / 3.0f)) + 1.0f,
			Ease.InOutElastic => t < 0.5f
				? -(MathF.Pow(2.0f, 20.0f * t - 10.0f) * MathF.Sin((20.0f * t - 11.125f) * (2.0f * MathF.PI / 4.5f))) * 0.5f
				: (MathF.Pow(2.0f, -20.0f * t + 10.0f) * MathF.Sin((20.0f * t - 11.125f) * (2.0f * MathF.PI / 4.5f))) * 0.5f + 1.0f,
			Ease.InBounce => 1.0f - EvaluateOutBounce(1.0f - t),
			Ease.OutBounce => EvaluateOutBounce(t),
			Ease.InOutBounce => t < 0.5f ? (1.0f - EvaluateOutBounce(1.0f - 2.0f * t)) * 0.5f : (1.0f + EvaluateOutBounce(2.0f * t - 1.0f)) * 0.5f,
			_ => t,
		};
	}

	private static float EvaluateOutBounce(float t)
	{
		const float n1 = 7.5625f;
		const float d1 = 2.75f;
		if (t < 1.0f / d1) return n1 * t * t;
		if (t < 2.0f / d1) { t -= 1.5f / d1; return n1 * t * t + 0.75f; }
		if (t < 2.5f / d1) { t -= 2.25f / d1; return n1 * t * t + 0.9375f; }
		t -= 2.625f / d1;
		return n1 * t * t + 0.984375f;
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
	private sealed class Track
	{
		public Tween? Tween;
		public Action? Callback;
		public float StartTime;
		public float Duration;
		public bool Done;
		public int Order;
	}

	private readonly List<Track> _tracks = [];
	private float _totalSeconds;
	private float _lastAppendStart;
	private float _elapsed;
	private bool _unscaledTime;
	private bool _playing;

	public static Sequence Create() => new();

	/// <summary>When true, advances with <see cref="Time.unscaledDeltaTime"/> so UI sequences run while paused.</summary>
	public Sequence SetUpdate(bool unscaled)
	{
		_unscaledTime = unscaled;
		return this;
	}

	/// <summary>Appends a tween at the current end of the sequence.</summary>
	public Sequence Append(Tween tween)
	{
		ArgumentNullException.ThrowIfNull(tween);
		if (_playing)
			throw new InvalidOperationException("Cannot modify a sequence after Play.");
		if (tween.Queued)
			throw new InvalidOperationException("Tween is already queued in a sequence.");
		float start = _totalSeconds;
		float seconds = tween.TotalSeconds;
		tween.Queued = true;
		TweenRunner.Unregister(tween);
		_tracks.Add(new Track { Tween = tween, StartTime = start, Duration = seconds, Order = _tracks.Count });
		_lastAppendStart = start;
		_totalSeconds = MathF.Max(_totalSeconds, start + seconds);
		return this;
	}

	/// <summary>Inserts a tween starting at the same time as the previous <see cref="Append"/>.</summary>
	public Sequence Join(Tween tween) => Insert(_lastAppendStart, tween);

	/// <summary>Inserts a tween at an explicit timeline offset (seconds).</summary>
	public Sequence Insert(float atPosition, Tween tween)
	{
		ArgumentNullException.ThrowIfNull(tween);
		if (_playing)
			throw new InvalidOperationException("Cannot modify a sequence after Play.");
		if (tween.Queued)
			throw new InvalidOperationException("Tween is already queued in a sequence.");
		float start = float.IsFinite(atPosition) && atPosition > 0.0f ? atPosition : 0.0f;
		float seconds = tween.TotalSeconds;
		tween.Queued = true;
		TweenRunner.Unregister(tween);
		_tracks.Add(new Track { Tween = tween, StartTime = start, Duration = seconds, Order = _tracks.Count });
		_totalSeconds = MathF.Max(_totalSeconds, start + seconds);
		return this;
	}

	public Sequence AppendInterval(float seconds)
	{
		if (_playing)
			throw new InvalidOperationException("Cannot modify a sequence after Play.");
		if (seconds > 0.0f && float.IsFinite(seconds))
		{
			_lastAppendStart = _totalSeconds;
			_totalSeconds += seconds;
		}
		return this;
	}

	public Sequence AppendCallback(Action callback) => InsertCallback(_totalSeconds, callback);

	public Sequence InsertCallback(float atPosition, Action callback)
	{
		ArgumentNullException.ThrowIfNull(callback);
		if (_playing)
			throw new InvalidOperationException("Cannot modify a sequence after Play.");
		float start = float.IsFinite(atPosition) && atPosition > 0.0f ? atPosition : 0.0f;
		_tracks.Add(new Track { Callback = callback, StartTime = start, Duration = 0.0f, Order = _tracks.Count });
		_totalSeconds = MathF.Max(_totalSeconds, start);
		return this;
	}

	public Tween Play()
	{
		if (_playing)
			throw new InvalidOperationException("This sequence is already playing.");
		_playing = true;
		_tracks.Sort((a, b) =>
		{
			int cmp = a.StartTime.CompareTo(b.StartTime);
			return cmp != 0 ? cmp : a.Order.CompareTo(b.Order);
		});
		Entity context = ScriptExecutionContext.CurrentEntity;
		List<Track> tracks = _tracks;
		Sequence sequence = this;
		Tween? driver = null;
		driver = Tween.Hook(_totalSeconds, deltaTime =>
		{
			float prevTime = sequence._elapsed;
			float nextTime = prevTime + deltaTime;
			sequence._elapsed = nextTime;
			for (int index = 0; index < tracks.Count; ++index)
			{
				if (driver is { IsAlive: false })
					return;
				Track track = tracks[index];
				if (track.Done || track.StartTime > nextTime)
					continue;
				if (track.Callback is { } callback)
				{
					track.Done = true;
					track.Callback = null;
					callback();
					continue;
				}
				if (track.Duration <= 0.0f)
				{
					track.Done = true;
					track.Tween?.Complete();
					continue;
				}
				float end = track.StartTime + track.Duration;
				float stepStart = MathF.Max(prevTime, track.StartTime);
				float stepEnd = MathF.Min(nextTime, end);
				float stepDelta = MathF.Max(0.0f, stepEnd - stepStart);
				if (nextTime >= end)
				{
					track.Done = true;
					track.Tween?.Complete();
				}
				else if (stepDelta > 0.0f)
				{
					track.Tween?.TickOwned(stepDelta);
				}
			}
			if (nextTime >= sequence._totalSeconds && tracks.All(t => t.Done))
			{
				tracks.Clear();
				driver?.FinishFromHook();
			}
		}, context);
		if (_unscaledTime)
			driver.SetUpdate(true);
		driver.KillHook = () =>
		{
			for (int index = 0; index < tracks.Count; ++index)
				tracks[index].Tween?.Kill();
			tracks.Clear();
		};
		driver.CompleteHook = () =>
		{
			for (int index = 0; index < tracks.Count; ++index)
			{
				if (driver is { IsAlive: false })
					return;
				Track track = tracks[index];
				if (track.Done)
					continue;
				track.Done = true;
				if (track.Callback is { } callback)
				{
					track.Callback = null;
					callback();
				}
				else
				{
					track.Tween?.Complete();
				}
			}
			tracks.Clear();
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

	internal static void Tick(ulong session, float deltaTime) =>
		Tick(session, deltaTime, deltaTime);

	internal static void Tick(ulong session, float scaledDeltaTime, float unscaledDeltaTime)
	{
		bool hasScaled = scaledDeltaTime > 0.0f && float.IsFinite(scaledDeltaTime);
		bool hasUnscaled = unscaledDeltaTime > 0.0f && float.IsFinite(unscaledDeltaTime);
		if (!hasScaled && !hasUnscaled)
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
			float dt = tween.UsesUnscaledTime ? unscaledDeltaTime : scaledDeltaTime;
			if (dt <= 0.0f || !float.IsFinite(dt))
				continue;
			try
			{
				tween.Tick(dt);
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

	public static Tween DOLocalScale(this Transform transform, Vector3 target, float duration)
	{
		ArgumentNullException.ThrowIfNull(transform);
		Vector3 start = transform.LocalScale;
		return Tween.FromTo(values =>
				transform.LocalScale = new Vector3(values[0], values[1], values[2]),
			[start.X, start.Y, start.Z], [target.X, target.Y, target.Z],
			duration, transform.Entity);
	}

	public static Tween DORotate(this Transform transform, Vector3 targetEulerDegrees, float duration)
	{
		ArgumentNullException.ThrowIfNull(transform);
		Vector3 start = transform.eulerAngles;
		return Tween.FromTo(values =>
				transform.eulerAngles = new Vector3(values[0], values[1], values[2]),
			[start.X, start.Y, start.Z],
			[targetEulerDegrees.X, targetEulerDegrees.Y, targetEulerDegrees.Z],
			duration, transform.Entity);
	}

	public static Tween DORotateQuaternion(this Transform transform, Quaternion target, float duration)
	{
		ArgumentNullException.ThrowIfNull(transform);
		Quaternion start = Quaternion.FromEulerRadians(transform.RotationEuler);
		return Tween.Pulse(t =>
			transform.RotationEuler = Quaternion.SlerpUnclamped(start, target, t).ToEulerRadians(),
			duration, transform.Entity);
	}

	public static Tween DOPunchScale(this Transform transform, Vector3 punch, float duration)
	{
		ArgumentNullException.ThrowIfNull(transform);
		Vector3 baseScale = transform.LocalScale;
		return Tween.Pulse(t =>
		{
			float wave = MathF.Sin(t * MathF.PI * 4.0f) * (1.0f - t);
			transform.LocalScale = baseScale + punch * wave;
		}, duration, transform.Entity);
	}

	public static Tween DOAnchorPos(this RectTransform rect, Vector2 target, float duration)
	{
		ArgumentNullException.ThrowIfNull(rect);
		Vector2 start = rect.AnchoredPosition;
		return Tween.FromTo(values =>
				rect.AnchoredPosition = new Vector2(values[0], values[1]),
			[start.X, start.Y], [target.X, target.Y], duration, rect.Entity);
	}

	public static Tween DOAnchorPosX(this RectTransform rect, float targetX, float duration)
	{
		ArgumentNullException.ThrowIfNull(rect);
		float startX = rect.AnchoredPosition.X;
		return Tween.FromTo(values =>
				rect.AnchoredPosition = new Vector2(values[0], rect.AnchoredPosition.Y),
			[startX], [targetX], duration, rect.Entity);
	}

	public static Tween DOAnchorPosY(this RectTransform rect, float targetY, float duration)
	{
		ArgumentNullException.ThrowIfNull(rect);
		float startY = rect.AnchoredPosition.Y;
		return Tween.FromTo(values =>
				rect.AnchoredPosition = new Vector2(rect.AnchoredPosition.X, values[0]),
			[startY], [targetY], duration, rect.Entity);
	}

	public static Tween DOSizeDelta(this RectTransform rect, Vector2 target, float duration)
	{
		ArgumentNullException.ThrowIfNull(rect);
		Vector2 start = rect.SizeDelta;
		return Tween.FromTo(values =>
				rect.SizeDelta = new Vector2(values[0], values[1]),
			[start.X, start.Y], [target.X, target.Y], duration, rect.Entity);
	}

	public static Tween DOColor(this UIImage image, Color target, float duration)
	{
		ArgumentNullException.ThrowIfNull(image);
		Color start = image.Color;
		return Tween.FromTo(values =>
				image.Color = new Color(values[0], values[1], values[2], values[3]),
			[start.R, start.G, start.B, start.A],
			[target.R, target.G, target.B, target.A], duration, image.Entity);
	}

	public static Tween DOFade(this UIImage image, float targetAlpha, float duration)
	{
		ArgumentNullException.ThrowIfNull(image);
		float startA = image.Color.A;
		return Tween.FromTo(values =>
			{
				Color c = image.Color;
				image.Color = new Color(c.R, c.G, c.B, values[0]);
			}, [startA], [targetAlpha], duration, image.Entity);
	}

	public static Tween DOColor(this UIText text, Color target, float duration)
	{
		ArgumentNullException.ThrowIfNull(text);
		Color start = text.Color;
		return Tween.FromTo(values =>
				text.Color = new Color(values[0], values[1], values[2], values[3]),
			[start.R, start.G, start.B, start.A],
			[target.R, target.G, target.B, target.A], duration, text.Entity);
	}

	public static Tween DOFade(this UIText text, float targetAlpha, float duration)
	{
		ArgumentNullException.ThrowIfNull(text);
		float startA = text.Color.A;
		return Tween.FromTo(values =>
			{
				Color c = text.Color;
				text.Color = new Color(c.R, c.G, c.B, values[0]);
			}, [startA], [targetAlpha], duration, text.Entity);
	}

	public static Tween DOFade(this CanvasGroup group, float targetAlpha, float duration)
	{
		ArgumentNullException.ThrowIfNull(group);
		float startA = group.Alpha;
		return Tween.FromTo(values => group.Alpha = values[0],
			[startA], [Math.Clamp(targetAlpha, 0.0f, 1.0f)], duration, group.Entity);
	}

	public static Tween DOFillAmount(this UIImage image, float targetFill, float duration)
	{
		ArgumentNullException.ThrowIfNull(image);
		float startFill = image.FillAmount;
		return Tween.FromTo(values => image.FillAmount = values[0],
			[startFill], [Math.Clamp(targetFill, 0.0f, 1.0f)], duration, image.Entity);
	}
}
