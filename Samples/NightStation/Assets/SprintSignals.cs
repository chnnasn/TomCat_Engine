using TomCat;
using System;

public sealed class SprintSignals : MonoBehaviour
{
    private TimelineDirector? director;
    private Animator? animator;
    private Transform? runner;
    private readonly Light3D?[] lamps = new Light3D?[256];
    private bool reaching;
    private bool run = true;
    private int count = 256;
    private MotionDatabase? gait;
    private MotionFeature? current;
    private double changed;
    private bool matchGait, test;
    private int testFrame;

    // These sample clips are the three thresholds in Locomotion.tccontroller.
    private void MatchGait(float speed)
    {
        if (animator == null || gait == null) return;
        double now = Time.unscaledTimeAsDouble;
        var query = new MotionFeature(0,0,speed,0,0,.5f*speed,0);
        var pose = gait.Match(query,current,now-changed);
        if (pose == current) return;
        current = pose;
        changed = now;
        animator.SetFloat("Speed",pose.Speed);
        if (test) Log.Info($"[Station] selected clip={pose.Clip} speed={pose.Speed}");
    }

    private void Start()
    {
        director = GetComponent<TimelineDirector>();
        var actor = World.Find("Sprinter");
        animator = actor?.GetComponent<Animator>();
        runner = actor?.GetComponent<Transform>();
        test = Application.HasTestArgument("motion-qa");
        try { gait = MotionDatabase.Load(820000000000000011UL); }
        catch (Exception ex) { Log.Info($"[Station] Using default locomotion. {ex.Message}"); }
        for (int i = 0; i < lamps.Length; ++i)
            lamps[i] = World.Find($"Lamp {i}")?.GetComponent<Light3D>();
    }

    private void Update()
    {
        if (test)
        {
            if (director?.IsPlaying == true) return;
            MatchGait(testFrame < 30 ? 0 : testFrame < 60 ? 2 : 6);
            if (++testFrame == 90) Application.Quit(current?.Speed == 6 ? 0 : 1);
            return;
        }
        if (Input.GetKeyDown(KeyCode.M) && director?.IsPlaying != true && gait != null)
        {
            matchGait = !matchGait;
            current = null;
            if (!matchGait) animator?.SetFloat("Speed",run ? 6 : 0);
        }
        if (Input.GetKeyDown(KeyCode.Space) && director?.IsPlaying != true)
        {
            run = !run;
            if (!matchGait) animator?.SetFloat("Speed", run ? 6 : 0);
        }
        if (Input.GetKeyDown(KeyCode.T)) director?.Play();
        int requested = Input.GetKeyDown(KeyCode.Alpha1) ? 16 :
            Input.GetKeyDown(KeyCode.Alpha2) ? 17 :
            Input.GetKeyDown(KeyCode.Alpha3) ? 64 :
            Input.GetKeyDown(KeyCode.Alpha4) ? 256 : count;
        if (requested != count)
        {
            count = requested;
            for (int i = 0; i < lamps.Length; ++i)
                if (lamps[i] is Light3D lamp) lamp.Enabled = i < count;
        }
        if (director?.IsPlaying == true || runner == null || animator == null)
        {
            current = null;
            return;
        }
        bool near = runner.Position.Z > 3.7f;
        if (reaching != near)
        {
            reaching = near;
            if (near)
            {
                run = false;
                current = null;
                animator.SetFloat("Speed", 0);
            }
            animator.SetFloat("Reach", near ? 1 : 0);
        }
        if (matchGait) MatchGait(!run || near ? 0 : runner.Position.Z > 2.4f ? 2 : 6);
    }
}
