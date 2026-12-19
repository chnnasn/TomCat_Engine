using TomCat;

// The fixture generator substitutes the sample's existing class and actor.
public sealed class MontageDemo : MonoBehaviour
{
    public AssetRef<AnimationMontageAsset> Combo;
    private Animator? animator;
    private MontageHandle active;
    private System.IDisposable? subscription;
    private int pass, swings, windows;
    private bool queued, cancelled, pendingHit;
    private int fixedUpdates;
    private double previousPosition;

    private void FixedUpdate()
    {
        if (pass != 0 || active.CurrentSection != "A1") return;
        ++fixedUpdates;
        double current = active.Position;
        if (pendingHit)
        {
            pendingHit = false;
            int crossing = (int)System.Math.Ceiling(0.18 / Time.FixedDeltaTime);
            Log.Info($"MONTAGE_HIT crossing={crossing} callback={fixedUpdates} previous={previousPosition:F5} current={current:F5}");
            if (previousPosition >= 0.18 || current < 0.18 ||
                System.Math.Abs(current - previousPosition - Time.FixedDeltaTime) > 1.0 / 60000)
                throw new System.Exception("Missed first FixedUpdate after Hit");
        }
        previousPosition = current;
    }

    private void Start()
    {
        animator = GetComponent<Animator>();
        subscription = animator.SubscribeMontage(OnMontage);
        Begin();
    }

    private void Begin()
    {
        if (!Combo.IsValid || animator == null || !animator.TryPlayMontage(Combo, out active, "A1", 10))
            throw new System.Exception("Montage fixture binding failed: " + Combo.Handle);
        if (animator.TryPlayMontage(Combo, out _, priority: 1))
            throw new System.Exception("Lower priority replaced montage");
    }

    private void OnMontage(MontageEvent item)
    {
        if (item.Instance != active.Id) throw new System.Exception("Unexpected instance");
        if (pass == 0)
        {
            Log.Info($"MONTAGE_MARK {item.SectionId} {item.Iteration} {item.LocalTick} {item.Kind} {item.Key}");
            if (item.Kind == MontageEventKind.Begin && item.Key == "Hit" && item.SectionId == 1)
                pendingHit = true;
        }
        if (item.Kind == MontageEventKind.Point) ++swings;
        if (item.Kind == MontageEventKind.Begin) ++windows;
        if (item.Kind == MontageEventKind.End) --windows;
        if (item.Key == "Combo" && item.Kind == MontageEventKind.Begin && pass == 0)
            queued = active.TryQueueNext("A1", "A2", "Combo");
        if (pass == 1 && item.Key == "Hit" && item.Kind == MontageEventKind.Begin)
            cancelled = active.Stop(0.05f);
        if (item.Kind != MontageEventKind.Ended) return;
        Log.Info($"Montage pass={pass} exit={item.Reason} swings={swings} windows={windows}");
        if (windows != 0 || active.IsPlaying || active.Stop() ||
            (pass == 0 && (!queued || swings != 2 || item.Reason != MontageExit.Completed)) ||
            (pass == 1 && (!cancelled || swings != 3 || item.Reason != MontageExit.Stopped)) ||
            (pass == 2 && (swings != 4 || item.Reason != MontageExit.Completed)))
            throw new System.Exception("Unexpected montage event sequence");
        if (++pass < 3) Begin();
        else Log.Info("MONTAGE_PLAYER_PASS");
    }

    private void OnDestroy() => subscription?.Dispose();
}
