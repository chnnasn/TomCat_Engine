using TomCat;

public sealed class ArmatureDemo : MonoBehaviour
{
    private AnimationStateMachine? states;
    private System.IDisposable? marker;
    private float elapsed;
    private int phase;

    private void Awake()
    {
        var animator=GetComponent<Animator>();
        states=new AnimationStateMachine(animator,"Walk");
        states.OnTrigger("Walk","Attack","attack",.18f);
        states.OnBool("Attack","Idle","rest",true,.22f);
        states.OnFloat("Idle","Walk","speed",.5f,true,.3f);
        animator.PlayMotion("Walk");
        marker=animator.OnFrame(1,1,()=>Log.Info("[Production3D] Walk frame event"));
        var material=GetComponent<SkinnedMesh>().MaterialInstance();
        material.Roughness=.42f;
    }

    private void Update()
    {
        elapsed+=Time.deltaTime;
        if(states is null || elapsed<1.25f) return;
        elapsed=0;
        switch(phase++%3) {
            case 0: states.SetTrigger("attack"); break;
            case 1: states.SetBool("rest",true); break;
            case 2: states.SetFloat("speed",1); break;
        }
        states.Update();
        Log.Info("[Production3D] "+states.State);
    }
    private void OnDestroy()=>marker?.Dispose();
}
