using System.Runtime.CompilerServices;
using TomCat;
using TomCat.ScriptHost;

namespace TomCat.Managed.Regression;

internal static unsafe partial class Program
{
	private static void VerifyTweenSafetyRegression()
	{
		VerifyTweenFailureIsolation();
		Entity owner = new(SceneSession, 901, RuntimeGeneration);
		using ScriptExecutionContext.Scope scope = ScriptExecutionContext.Enter(
			owner, CancellationToken.None);
		try
		{
			VerifySequenceIntervals();
			VerifySequenceBoundaryCallbacks();
			VerifySequenceFractionalBoundaries();
			VerifyTweenTimingAndLoops();
			VerifySequenceOwnershipAndLifecycle(owner);
			VerifyKilledTweenCaptureCollection(owner);
		}
		finally
		{
			TweenRunner.Clear(SceneSession);
		}
	}

	private static void VerifyTweenFailureIsolation()
	{
		const ulong scriptAsset = 9901;
		Entity owner = new(SceneSession, 901, RuntimeGeneration);
		var probe = new TweenUpdateProbe();
		var descriptor = new ScriptDescriptor
		{
			Manifest = new ScriptTypeManifest
			{
				AssetHandle = scriptAsset,
				TypeName = typeof(TweenUpdateProbe).FullName!,
				Lifecycle = ScriptLifecycle.Update | ScriptLifecycle.LateUpdate,
			},
			Type = typeof(TweenUpdateProbe),
			ConstructorFactory = () => probe,
			EventMethods = [],
			FieldsById = [],
			FieldsByName = [],
		};
		var scene = new ScriptSceneRuntime(9901, SceneSession, RuntimeGeneration,
			new Dictionary<ulong, ScriptDescriptor> { [scriptAsset] = descriptor },
			CancellationToken.None, static () => { });
		try
		{
			scene.InstantiateAll([new ScriptAttachment(owner, 9901, scriptAsset, true)]);
			scene.InvokeCreateAll();
			int setterCalls = 0;
			int hookCalls = 0;
			int failedCompletions = 0;
			float healthyValue = 0.0f;
			Tween failedSetter;
			Tween failedHook;
			using (ScriptExecutionContext.Enter(owner, CancellationToken.None))
			{
				failedSetter = Tween.To(static () => 0.0f, _ =>
				{
					++setterCalls;
					throw new InvalidOperationException("Tween setter failure probe");
				}, 1.0f, 10.0f).OnComplete(() => ++failedCompletions);
				failedHook = Tween.Hook(10.0f, _ =>
				{
					++hookCalls;
					throw new InvalidOperationException("Tween hook failure probe");
				}, owner).OnComplete(() => ++failedCompletions);
				Tween.To(() => healthyValue, value => healthyValue = value,
					1.0f, 1.0f).SetEase(Ease.Linear);
			}

			int diagnosticsBefore = s_diagnostics;
			for (int frame = 0; frame < 3; ++frame)
			{
				scene.UpdateAll(0.25f);
				Equal(frame + 1, probe.UpdateCalls,
					"a failed tween must not interrupt scene Update dispatch");
				Equal(frame + 1, probe.LateUpdateCalls,
					"a failed tween must not interrupt scene LateUpdate dispatch");
				Equal((frame + 1) * 0.25f, healthyValue,
					"a failed tween must not interrupt later tweens in the same session");
				Equal(diagnosticsBefore + 2, s_diagnostics,
					"each failed tween must report exactly once across subsequent frames");
			}
			Equal(1, setterCalls, "a failing setter must not run again next frame");
			Equal(1, hookCalls, "a failing tick hook must not run again next frame");
			Check(!failedSetter.IsAlive && !failedHook.IsAlive,
				"tweens with failed setters or tick hooks must be killed");
			Equal(0, failedCompletions, "failed tweens must not invoke completion callbacks");
		}
		finally
		{
			scene.DestroyAll();
		}
	}

	private static void VerifySequenceIntervals()
	{
		int callbacks = 0;
		Tween interval = Sequence.Create().AppendInterval(1.0f)
			.AppendCallback(() => ++callbacks).Play();
		TweenRunner.Tick(SceneSession, 0.25f);
		TweenRunner.Tick(SceneSession, 0.5f);
		Equal(0, callbacks, "an interval must wait across frames before its callback");
		Check(interval.IsAlive, "an interval sequence must remain alive before its deadline");
		TweenRunner.Tick(SceneSession, 0.25f);
		Equal(1, callbacks, "the interval callback must run at its exact deadline");
		Check(!interval.IsAlive, "the interval sequence must finish at its deadline");

		List<string> order = [];
		float value = 0.0f;
		Tween child = Tween.To(() => value, current => value = current, 1.0f, 0.25f);
		Tween crossed = Sequence.Create()
			.AppendInterval(0.5f)
			.AppendCallback(() => order.Add("first"))
			.AppendInterval(0.5f)
			.AppendCallback(() => order.Add("second"))
			.Append(child)
			.AppendCallback(() => order.Add("done"))
			.Play();
		TweenRunner.Tick(SceneSession, 0.75f);
		Equal("first", string.Join(",", order),
			"crossing an interval must consume only its duration and preserve remaining time");
		Equal(0.0f, value, "a tween after unfinished intervals must remain queued");
		TweenRunner.Tick(SceneSession, 0.125f);
		Equal("first", string.Join(",", order),
			"the remaining interval duration must survive subsequent frames");
		TweenRunner.Tick(SceneSession, 0.375f);
		Equal("first,second,done", string.Join(",", order),
			"remaining frame time must cross the interval and complete the following tween");
		Equal(1.0f, value, "a tween after intervals must reach its end value");
		Check(!crossed.IsAlive, "a sequence must finish after all timed steps consume their time");
	}

	private static void VerifySequenceBoundaryCallbacks()
	{
		List<string> order = [];
		float value = 0.0f;
		Tween child = Tween.To(() => value, current => value = current, 1.0f, 0.5f);
		Tween instantaneous = Tween.To(static () => 0.0f,
			_ => order.Add("instant"), 1.0f, 0.0f);
		Tween driver = Sequence.Create()
			.Append(child)
			.AppendCallback(() => order.Add("first"))
			.AppendCallback(() => order.Add("second"))
			.Append(instantaneous)
			.AppendCallback(() => order.Add("last"))
			.Play().OnComplete(() => order.Add("complete"));
		TweenRunner.Tick(SceneSession, 0.25f);
		Equal(0, order.Count, "terminal callbacks must not execute before the timed step ends");
		TweenRunner.Tick(SceneSession, 0.25f);
		Equal(1.0f, value, "the timed sequence step must finish at the exact boundary");
		Equal("first,second,instant,last,complete", string.Join(",", order),
			"all zero-duration terminal steps must execute before driver completion");
		Check(!driver.IsAlive && !instantaneous.IsAlive,
			"the driver and zero-duration member must finish on the boundary frame");
		TweenRunner.Tick(SceneSession, 0.5f);
		Equal("first,second,instant,last,complete", string.Join(",", order),
			"terminal callbacks must execute exactly once");
	}

	private static void VerifySequenceFractionalBoundaries()
	{
		foreach (int intervalCount in new[] { 1, 2 })
		{
			int callbacks = 0;
			Sequence sequence = Sequence.Create();
			for (int index = 0; index < intervalCount; ++index)
				sequence.AppendInterval(0.3f).AppendCallback(() => ++callbacks);
			Tween driver = sequence.Play();
			for (int frame = 0; frame < intervalCount * 3; ++frame)
			{
				TweenRunner.Tick(SceneSession, 0.1f);
				Equal((frame + 1) / 3, callbacks,
					"fractional frame accumulation must execute callbacks at each interval boundary");
			}
			Check(!driver.IsAlive,
				"fractional interval callbacks must run before the driver completes");
		}
	}

	private static void VerifyKilledTweenCaptureCollection(Entity owner)
	{
		WeakReference[] captures = new WeakReference[8];
		for (int index = 0; index < captures.Length; ++index)
		{
			captures[index] = CreateKilledTweenCapture();
			TweenRunner.Tick(SceneSession, 0.25f);
		}
		AssertTweenCapturesCollected(captures,
			"killed tweens must release captured objects without another tween completing");

		WeakReference killedDuringTick = CreateTweenKilledByLaterHook(owner);
		TweenRunner.Tick(SceneSession, 0.25f);
		AssertTweenCapturesCollected([killedDuringTick],
			"a later hook killing an already-ticked tween must release its capture in the same frame");
	}

	private static void VerifyTweenTimingAndLoops()
	{
		// Delay remainder must be subtracted before advancing elapsed time.
		float delayedValue = 0.0f;
		Tween delayed = Tween.To(() => delayedValue, current => delayedValue = current,
			10.0f, 1.0f).SetEase(Ease.Linear).SetDelay(0.2f);
		TweenRunner.Tick(SceneSession, 0.1f);
		Equal(0.0f, delayedValue, "delayed tween must not move before its delay expires");
		TweenRunner.Tick(SceneSession, 0.35f);
		Equal(2.5f, delayedValue, "delayed tween must advance only by post-delay remainder");
		TweenRunner.Tick(SceneSession, 0.75f);
		Equal(10.0f, delayedValue, "delayed tween must finish at the exact end value");
		Check(!delayed.IsAlive, "delayed tween must stop after completing");

		// Zero-duration delayed tween fires on the exact delay boundary.
		float instantDelayed = 0.0f;
		int instantCompletions = 0;
		Tween zeroDelayed = Tween.To(() => instantDelayed, current => instantDelayed = current,
			5.0f, 0.0f).SetDelay(0.25f).OnComplete(() => ++instantCompletions);
		TweenRunner.Tick(SceneSession, 0.25f);
		Equal(5.0f, instantDelayed, "zero-duration delayed tween must apply at the delay boundary");
		Equal(1, instantCompletions, "zero-duration delayed tween must complete at the delay boundary");
		Check(!zeroDelayed.IsAlive, "zero-duration delayed tween must die after firing");

		// SetLoops(0) and negative loops both repeat indefinitely until Kill().
		foreach (int infiniteLoops in new[] { 0, -1 })
		{
			float looped = 0.0f;
			int completions = 0;
			Tween infinite = Tween.To(() => looped, current => looped = current,
				4.0f, 0.5f).SetEase(Ease.Linear).SetLoops(infiniteLoops)
				.OnComplete(() => ++completions);
			TweenRunner.Tick(SceneSession, 0.5f);
			Equal(4.0f, looped, "infinite loop reaches end on first cycle");
			Check(infinite.IsAlive, $"SetLoops({infiniteLoops}) must remain alive after cycle 1");
			TweenRunner.Tick(SceneSession, 0.25f);
			Equal(2.0f, looped, $"SetLoops({infiniteLoops}) must restart on cycle 2");
			TweenRunner.Tick(SceneSession, 0.25f);
			Equal(4.0f, looped, $"SetLoops({infiniteLoops}) reaches end on cycle 2");
			Check(infinite.IsAlive && completions == 0,
				$"SetLoops({infiniteLoops}) must keep looping without completing");
			infinite.Kill();
			Check(!infinite.IsAlive, "killing an infinite loop tween must stop it");
		}

		// A large deltaTime spike finishes finite loops cleanly in one tick.
		float spikeValue = 0.0f;
		int spikeCompletions = 0;
		Tween spiked = Tween.To(() => spikeValue, current => spikeValue = current,
			8.0f, 0.5f).SetEase(Ease.Linear).SetLoops(2)
			.OnComplete(() => ++spikeCompletions);
		TweenRunner.Tick(SceneSession, 1.5f);
		Equal(8.0f, spikeValue, "finite loop tween must reach its end value on a spike frame");
		Equal(1, spikeCompletions, "finite loop tween must complete once on a spike frame");
		Check(!spiked.IsAlive, "finite loop tween must finish when a spike consumes all loops");

		// Non-finite durations collapse safely to immediate completion.
		float nanValue = 0.0f;
		Tween nanTween = Tween.To(() => nanValue, current => nanValue = current,
			3.0f, float.NaN);
		TweenRunner.Tick(SceneSession, 0.1f);
		Equal(3.0f, nanValue, "NaN duration must not corrupt the animated value");
		Check(!nanTween.IsAlive, "NaN duration tween must finish cleanly");
	}

	private static void VerifySequenceOwnershipAndLifecycle(Entity owner)
	{
		// Sequence member advances on its very first active frame without a 1-frame lag.
		float firstFrameValue = 0.0f;
		Tween smoothMember = Tween.To(() => firstFrameValue, current => firstFrameValue = current,
			10.0f, 1.0f).SetEase(Ease.Linear);
		Tween smoothDriver = Sequence.Create().Append(smoothMember).Play();
		TweenRunner.Tick(SceneSession, 0.25f);
		Equal(2.5f, firstFrameValue, "sequence member must interpolate on its first frame");
		TweenRunner.Tick(SceneSession, 0.75f);
		Equal(10.0f, firstFrameValue, "sequence member must finish at the timeline end");
		Check(!smoothDriver.IsAlive && !smoothMember.IsAlive,
			"sequence driver and member must finish together");

		// Sequence driver supports SetDelay before ticking members or callbacks.
		float delayedStep = 0.0f;
		List<string> delayedEvents = [];
		Tween delayedMember = Tween.To(() => delayedStep, current => delayedStep = current,
			4.0f, 0.5f).SetEase(Ease.Linear);
		Tween delayedDriver = Sequence.Create()
			.AppendCallback(() => delayedEvents.Add("start"))
			.Append(delayedMember)
			.Play()
			.SetDelay(0.5f);
		TweenRunner.Tick(SceneSession, 0.25f);
		Equal(0, delayedEvents.Count, "delayed sequence must not run callbacks before delay");
		Equal(0.0f, delayedStep, "delayed sequence must not advance members before delay");
		TweenRunner.Tick(SceneSession, 0.5f);
		Equal("start", string.Join(",", delayedEvents),
			"delayed sequence callback must run once the delay expires");
		Equal(2.0f, delayedStep,
			"delayed sequence member must advance only by the post-delay remainder");
		delayedDriver.Complete();
		Equal(4.0f, delayedStep, "completing a sequence driver must complete active members");
		Check(!delayedDriver.IsAlive && !delayedMember.IsAlive,
			"completing a sequence driver must finish both driver and member");

		// driver.Complete() flushes all remaining callbacks and members before OnComplete.
		List<string> completedOrder = [];
		float pendingValue = 0.0f;
		Tween pendingMember = Tween.To(() => pendingValue, current => pendingValue = current,
			9.0f, 1.0f).OnComplete(() => completedOrder.Add("member"));
		Tween pendingDriver = Sequence.Create()
			.AppendInterval(0.5f)
			.AppendCallback(() => completedOrder.Add("cb1"))
			.Append(pendingMember)
			.AppendCallback(() => completedOrder.Add("cb2"))
			.Play()
			.OnComplete(() => completedOrder.Add("driver"));
		pendingDriver.Complete();
		Equal(9.0f, pendingValue, "driver.Complete must jump queued members to their end value");
		Equal("cb1,member,cb2,driver", string.Join(",", completedOrder),
			"driver.Complete must execute remaining steps before driver completion");
		Check(!pendingDriver.IsAlive && !pendingMember.IsAlive,
			"driver.Complete must mark driver and queued members dead");

		// Killing a sequence driver kills and releases all queued member tweens.
		WeakReference killedMemberCapture = CreateKilledSequenceMemberCapture();
		TweenRunner.Tick(SceneSession, 0.1f);
		AssertTweenCapturesCollected([killedMemberCapture],
			"killing a sequence driver must kill and release queued member tweens");

		// Dropping an unplayed sequence must not pin appended tweens in TweenRunner.
		WeakReference unplayedMemberCapture = CreateUnplayedSequenceMemberCapture();
		TweenRunner.Tick(SceneSession, 0.1f);
		AssertTweenCapturesCollected([unplayedMemberCapture],
			"unplayed sequences must not leak appended tweens in TweenRunner");

		// A throwing callback in a sequence must kill and release remaining queued members.
		WeakReference failedSequenceCapture = CreateThrowingSequenceMemberCapture();
		int diagnosticsBefore = s_diagnostics;
		TweenRunner.Tick(SceneSession, 0.1f);
		Equal(diagnosticsBefore + 1, s_diagnostics,
			"a throwing sequence callback must report a managed diagnostic");
		AssertTweenCapturesCollected([failedSequenceCapture],
			"a throwing sequence must kill and release queued member tweens");

		// Nested sequence runs cleanly and cascades Kill to inner members.
		float innerValue = 0.0f;
		Tween innerMember = Tween.To(() => innerValue, current => innerValue = current,
			5.0f, 0.5f).SetEase(Ease.Linear);
		Tween innerDriver = Sequence.Create().Append(innerMember).Play();
		Tween outerDriver = Sequence.Create().AppendInterval(0.25f).Append(innerDriver).Play();
		outerDriver.Kill();
		Check(!outerDriver.IsAlive && !innerDriver.IsAlive && !innerMember.IsAlive,
			"killing an outer sequence must cascade Kill to nested sequences and members");
		TweenRunner.Tick(SceneSession, 1.0f);
		Equal(0.0f, innerValue, "killed nested sequence must not mutate values");

		// Guard rails: double-append and mutating a playing sequence throw.
		Tween owned = Tween.To(static () => 0.0f, static _ => { }, 1.0f, 0.5f);
		Sequence seq = Sequence.Create().Append(owned);
		Throws<InvalidOperationException>(() => Sequence.Create().Append(owned),
			"appending an already-queued tween must throw");
		Tween guardDriver = seq.Play();
		Throws<InvalidOperationException>(() => seq.AppendInterval(0.1f),
			"modifying a sequence after Play must throw");
		guardDriver.Kill();
		Check(owner.IsValid, "test owner remains valid");
	}

	[MethodImpl(MethodImplOptions.NoInlining)]
	private static WeakReference CreateKilledSequenceMemberCapture()
	{
		(Tween member, WeakReference capture) = CreateCapturedTween();
		Tween driver = Sequence.Create().AppendInterval(0.5f).Append(member).Play();
		driver.Kill();
		Check(!member.IsAlive, "killing a sequence driver must mark queued members dead");
		return capture;
	}

	[MethodImpl(MethodImplOptions.NoInlining)]
	private static WeakReference CreateUnplayedSequenceMemberCapture()
	{
		(Tween member, WeakReference capture) = CreateCapturedTween();
		Sequence.Create().Append(member);
		return capture;
	}

	[MethodImpl(MethodImplOptions.NoInlining)]
	private static WeakReference CreateThrowingSequenceMemberCapture()
	{
		(Tween member, WeakReference capture) = CreateCapturedTween();
		Sequence.Create()
			.AppendCallback(static () => throw new InvalidOperationException("sequence boom"))
			.Append(member)
			.Play();
		return capture;
	}

	[MethodImpl(MethodImplOptions.NoInlining)]
	private static WeakReference CreateKilledTweenCapture()
	{
		(Tween tween, WeakReference capture) = CreateCapturedTween();
		tween.Kill();
		return capture;
	}

	[MethodImpl(MethodImplOptions.NoInlining)]
	private static WeakReference CreateTweenKilledByLaterHook(Entity owner)
	{
		(Tween created, WeakReference capture) = CreateCapturedTween();
		Tween? victim = created;
		Tween.Hook(10.0f, _ =>
		{
			victim?.Kill();
			victim = null;
		}, owner);
		return capture;
	}

	[MethodImpl(MethodImplOptions.NoInlining)]
	private static (Tween Tween, WeakReference Capture) CreateCapturedTween()
	{
		var capture = new TweenCaptureProbe();
		Tween tween = Tween.To(static () => 0.0f, value => capture.Value = value,
			1.0f, 10.0f).OnComplete(() => capture.Value = -1.0f);
		return (tween, new WeakReference(capture));
	}

	private static void AssertTweenCapturesCollected(WeakReference[] captures, string message)
	{
		for (int attempt = 0; attempt < 3; ++attempt)
		{
			GC.Collect();
			GC.WaitForPendingFinalizers();
			GC.Collect();
			if (captures.All(static capture => !capture.IsAlive))
				return;
		}
		Check(false, message);
	}

	private sealed class TweenCaptureProbe
	{
		internal float Value;
	}

	private sealed class TweenUpdateProbe : MonoBehaviour
	{
		internal int UpdateCalls;
		internal int LateUpdateCalls;

		private void Update() => ++UpdateCalls;
		private void LateUpdate() => ++LateUpdateCalls;
	}
}
