using TomCat;

public sealed class SprintSignals : MonoBehaviour
{
    private TimelineDirector? director;
    private CameraBrain? brain;
    private bool loggedMidpoint;

    private void OnEnable()
    {
        director = GetComponent<TimelineDirector>();
        brain = World.Find("Main Camera")?.GetComponent<CameraBrain>();
        loggedMidpoint = false;
        director.Signal += OnSignal;
        director.Finished += OnFinished;
    }

    private void Update()
    {
        // During Update the Brain still exposes the last published frame.
        if (director == null || brain == null || loggedMidpoint || director.Time <= 2.0) return;
        loggedMidpoint = true;
        Log.Info($"[Sprint] Midpoint FOV {brain.Lens * 180 / System.Math.PI:F2} degrees");
    }

    private void OnSignal(string key) => Log.Info($"[Sprint] {key}");
    private void OnFinished(bool skipped) => Log.Info(skipped ? "[Sprint] Skipped" : "[Sprint] Finished");

    private void OnDisable()
    {
        if (director is null) return;
        director.Signal -= OnSignal;
        director.Finished -= OnFinished;
    }
}
