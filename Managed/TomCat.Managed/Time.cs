namespace TomCat;

/// <summary>Frame and fixed-step timing for the active Play scene.</summary>
public static class Time
{
    public static float deltaTime => DeltaTime;
    public static float fixedDeltaTime => FixedDeltaTime;
    public static float time => (float)timeAsDouble;
    public static double timeAsDouble => InFixedUpdate ? FixedElapsedTime : ElapsedTime;
    public static float fixedTime => (float)FixedElapsedTime;
    public static double fixedTimeAsDouble => FixedElapsedTime;
    public static int frameCount => unchecked((int)FrameCount);
    public static bool inFixedTimeStep => InFixedUpdate;

    /// <summary>
    /// Gameplay speed multiplier (0-100, default 1). It scales display-frame
    /// <see cref="DeltaTime"/>, <see cref="ElapsedTime"/> (and therefore
    /// <see cref="Yield.Seconds"/>) and ParticleSystem2D stepping from the next
    /// frame. FixedUpdate, physics and audio keep running in real time; use
    /// <see cref="unscaledDeltaTime"/> for UI that must ignore it. Resets to 1
    /// when Play starts or stops.
    /// </summary>
    public static float timeScale
    {
        get => TimeRuntime.TimeScale;
        set => TimeRuntime.SetTimeScale(value);
    }
    public static float unscaledDeltaTime => TimeRuntime.InFixedUpdate
        ? TimeRuntime.FixedDeltaTime : TimeRuntime.UnscaledDeltaTime;
    public static double unscaledTimeAsDouble => TimeRuntime.UnscaledElapsedTime;
	public static float DeltaTime => TimeRuntime.InFixedUpdate ? TimeRuntime.FixedDeltaTime : TimeRuntime.DeltaTime;
	public static float FixedDeltaTime => TimeRuntime.FixedDeltaTime;
	public static double ElapsedTime => TimeRuntime.ElapsedTime;
	public static double FixedElapsedTime => TimeRuntime.FixedElapsedTime;
	public static ulong FrameCount => TimeRuntime.FrameCount;
	public static ulong FixedFrameCount => TimeRuntime.FixedFrameCount;
	public static bool InFixedUpdate => TimeRuntime.InFixedUpdate;
}

// The managed host owns the clock. User code receives a read-only view and
// therefore cannot make timing differ between behaviours in the same frame.
internal static class TimeRuntime
{
	internal static float DeltaTime { get; private set; }
	internal static float UnscaledDeltaTime { get; private set; }
	internal static double UnscaledElapsedTime { get; private set; }
	internal static float TimeScale { get; private set; } = 1.0f;
	internal static float FixedDeltaTime { get; private set; } = 1.0f / 60.0f;
	internal static double ElapsedTime { get; private set; }
	internal static double FixedElapsedTime { get; private set; }
	internal static ulong FrameCount { get; private set; }
	internal static ulong FixedFrameCount { get; private set; }
	internal static bool InFixedUpdate { get; private set; }

	internal static void SetTimeScale(float value)
	{
		if (!float.IsFinite(value) || value < 0.0f || value > 100.0f)
			throw new ArgumentOutOfRangeException(nameof(value), "Time.timeScale must be between 0 and 100.");
		NativeBridge.EnsureMainThread();
		// The native copy drives particle stepping; it validates the same range.
		NativeBridge.TrySetNativeTimeScale(value);
		TimeScale = value;
	}

	internal static void BeginFrame(float deltaTime)
	{
		// Native owns the reset to 1 at Play start/stop; follow it.
		if (NativeBridge.TryGetNativeTimeScale(out float nativeScale))
			TimeScale = nativeScale;
		UnscaledDeltaTime = deltaTime;
		UnscaledElapsedTime += deltaTime;
		DeltaTime = deltaTime * TimeScale;
		ElapsedTime += DeltaTime;
		FrameCount++;
		InFixedUpdate = false;
	}

	internal static void BeginFixedStep(float fixedDeltaTime)
	{
		FixedDeltaTime = fixedDeltaTime;
		FixedElapsedTime += fixedDeltaTime;
		FixedFrameCount++;
		InFixedUpdate = true;
	}

	internal static void EndFixedStep() => InFixedUpdate = false;

	// Collision and trigger callbacks are dispatched later in the same native
	// fixed-step input scope. Re-enter only the managed timeline selector: the
	// fixed clock and InputAction snapshot were already advanced by FixedUpdateAll.
	internal static bool BeginFixedCallbackBatch()
	{
		bool previous = InFixedUpdate;
		InFixedUpdate = true;
		return previous;
	}

	internal static void EndFixedCallbackBatch(bool previous) =>
		InFixedUpdate = previous;
}
