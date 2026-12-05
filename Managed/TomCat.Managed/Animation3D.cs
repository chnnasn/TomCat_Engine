namespace TomCat;

public sealed partial class SkinnedMesh
{
    public MaterialInstance3D MaterialInstance(uint slot=0) => new(Entity,slot);
    public void SetMaterialSlot(uint slot, AssetRef<MaterialAsset> material) => NativeBridge.SetMaterialSlot(Entity,slot,material);
}
public sealed partial class MeshRenderer
{
    public MaterialInstance3D MaterialInstance(uint slot=0) => new(Entity,slot);
    public void SetMaterialSlot(uint slot, AssetRef<MaterialAsset> material) => NativeBridge.SetMaterialSlot(Entity,slot,material);
}
public sealed partial class Animator3D
{
    public void Play(string clip) => NativeBridge.PlayAnimation(Entity,0,clip,0);
    public void Play(AssetRef<SkeletalClipAsset> clip) => NativeBridge.PlayAnimation(Entity,clip.Handle,string.Empty,0);
    public void CrossFade(string clip,float seconds) => NativeBridge.PlayAnimation(Entity,0,clip,seconds);
    public void CrossFade(AssetRef<SkeletalClipAsset> clip,float seconds) => NativeBridge.PlayAnimation(Entity,clip.Handle,string.Empty,seconds);
    /// <summary>Invokes a callback when the playing clip crosses the given imported frame, including loop crossings.</summary>
    public IDisposable OnFrame(int clipIndex,int frame,Action callback)
        => AnimationFrameEvents.Add(Entity,clipIndex,frame,callback);
}
internal static class AnimationFrameEvents
{
    private sealed class Subscription(Entity entity,int clip,int frame,Action callback) : IDisposable
    {
        public Entity Entity {get;}=entity;
        public int Clip {get;}=clip;
        public int Frame {get;}=frame;
        public Action Callback {get;}=callback;
        public int LastClip=-1;
        public ulong Epoch;
        public float Prior=-float.Epsilon;
        public void Dispose()=>s_items.Remove(this);
    }
    private static readonly List<Subscription> s_items=[];
    public static IDisposable Add(Entity entity,int clip,int frame,Action callback)
    {
        ArgumentNullException.ThrowIfNull(callback);
        if(clip<0 || frame<0)throw new ArgumentOutOfRangeException();
        var sub=new Subscription(entity,clip,frame,callback);s_items.Add(sub);return sub;
    }
    public static void Clear(ulong session)=>s_items.RemoveAll(x=>x.Entity.SceneSessionId==session);
    public static void Tick(ulong session, CancellationToken token)
    {
        foreach(var item in s_items.ToArray())
        {
            if(item.Entity.SceneSessionId!=session || !s_items.Contains(item))continue;
            using var scope=ScriptExecutionContext.Enter(item.Entity,token);
            if(!item.Entity.IsValid || !item.Entity.HasComponent<Animator3D>()){item.Dispose();continue;}
            var clock=NativeBridge.AnimationClock(item.Entity);
            if(clock.Clip!=item.LastClip || clock.Epoch!=item.Epoch || clock.Time<item.Prior)
                item.Prior=-float.Epsilon;
            float prior=item.Prior;item.Prior=clock.Time;item.LastClip=clock.Clip;item.Epoch=clock.Epoch;
            if(clock.Clip!=item.Clip || clock.Duration<=0 || clock.FrameRate<=0)continue;
            double marker=(double)item.Frame/clock.FrameRate;
            if(marker>=clock.Duration)continue;
            long first=Math.Max(0,(long)Math.Floor((prior-marker)/clock.Duration)+1);
            long last=(long)Math.Floor((clock.Time-marker)/clock.Duration);
            for(long occurrence=first;occurrence<=last && s_items.Contains(item);++occurrence)item.Callback();
        }
    }
}

public sealed class AnimationStateMachine(Animator3D animator,string initialState)
{
    private sealed record Transition(string From,string To,float Fade,Func<bool> Match,Action? Consume);
    private readonly List<Transition> transitions=[];
    private readonly Dictionary<string,bool> flags=[];
    private readonly Dictionary<string,float> numbers=[];
    private readonly HashSet<string> triggers=[];
    public string State {get;private set;}=initialState;
    public void SetBool(string name,bool value)=>flags[name]=value;
    public void SetFloat(string name,float value)=>numbers[name]=value;
    public void SetTrigger(string name)=>triggers.Add(name);
    public void OnBool(string from,string to,string flag,bool value,float fade)=>
        transitions.Add(new(from,to,fade,()=>flags.GetValueOrDefault(flag)==value,null));
    public void OnFloat(string from,string to,string parameter,float threshold,bool greater,float fade)=>
        transitions.Add(new(from,to,fade,()=>greater?numbers.GetValueOrDefault(parameter)>threshold:numbers.GetValueOrDefault(parameter)<threshold,null));
    public void OnTrigger(string from,string to,string trigger,float fade)=>
        transitions.Add(new(from,to,fade,()=>triggers.Contains(trigger),()=>triggers.Remove(trigger)));
    public void Update()
    {
        foreach(var t in transitions)
            if(t.From==State && t.Match()){animator.CrossFade(t.To,t.Fade);t.Consume?.Invoke();State=t.To;return;}
    }
}
