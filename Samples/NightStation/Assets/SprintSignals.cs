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

    private void Start()
    {
        director = GetComponent<TimelineDirector>();
        var actor = World.Find("Sprinter");
        animator = actor?.GetComponent<Animator>();
        runner = actor?.GetComponent<Transform>();
        for (int i = 0; i < lamps.Length; ++i)
            lamps[i] = World.Find($"Lamp {i}")?.GetComponent<Light3D>();
    }

    private void Update()
    {
        if (Input.GetKeyDown(KeyCode.Space) && director?.IsPlaying != true)
        {
            run = !run;
            animator?.SetFloat("Speed", run ? 6 : 0);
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
        if (director?.IsPlaying == true || runner == null || animator == null) return;
        bool near = runner.Position.Z > 3.7f;
        if (reaching != near)
        {
            reaching = near;
            if (near)
            {
                run = false;
                animator.SetFloat("Speed", 0);
            }
            animator.SetFloat("Reach", near ? 1 : 0);
        }
    }
}
