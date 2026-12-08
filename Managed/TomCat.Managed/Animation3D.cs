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
    /// <summary>Plays an AvatarMask-style overlay clip on a bone subtree (e.g. upper body aiming/reloading).</summary>
    public void SetLayerClip(string clip, float weight = 1.0f, bool loop = true, string? maskRootBone = null, float speed = 1.0f) =>
        NativeBridge.SetAnimationLayer(Entity, 0, clip, maskRootBone ?? string.Empty, weight, speed, loop);
    public void SetLayerClip(AssetRef<SkeletalClipAsset> clip, float weight = 1.0f, bool loop = true, string? maskRootBone = null, float speed = 1.0f) =>
        NativeBridge.SetAnimationLayer(Entity, clip.Handle, string.Empty, maskRootBone ?? string.Empty, weight, speed, loop);
    public void ClearLayer() => NativeBridge.SetAnimationLayer(Entity, 0, string.Empty, string.Empty, 0.0f, 1.0f, true);
    /// <summary>Applies a procedural rotation override to one bone (Unity MultiAimConstraint / LookAt equivalent).</summary>
    public void SetBoneRotationOverride(string boneName, Quaternion rotation, float weight = 1.0f, bool additive = true) =>
        NativeBridge.SetBoneOverride(Entity, boneName, rotation, weight, additive, false);
    public void ClearBoneOverrides() =>
        NativeBridge.SetBoneOverride(Entity, string.Empty, Quaternion.Identity, 0.0f, true, true);
    /// <summary>Aims a character bone (e.g. Spine/Chest/Head) horizontally toward a world-space target.</summary>
    public void AimBoneAt(string boneName, Vector3 worldTarget, float weight = 1.0f)
    {
        Transform t = Entity.GetComponent<Transform>();
        Vector3 toTarget = worldTarget - t.Position;
        toTarget.Y = 0.0f;
        if (toTarget.LengthSquared <= 1e-6f) return;
        Vector3 forward = t.Forward;
        forward.Y = 0.0f;
        if (forward.LengthSquared <= 1e-6f) return;
        float signedYaw = Vector3.SignedAngle(forward.Normalized, toTarget.Normalized, Vector3.up);
        SetBoneRotationOverride(boneName, Quaternion.AngleAxis(signedYaw, Vector3.up), weight, additive: true);
    }
    /// <summary>Normalized playback progress [0..1] of the active clip.</summary>
    public float NormalizedTime
    {
        get
        {
            var clock = NativeBridge.AnimationClock(Entity);
            return clock.Duration > 0.0f ? clock.Time / clock.Duration : 0.0f;
        }
    }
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
            if(!item.Entity.IsValid || (!item.Entity.HasComponent<Animator3D>() && !(item.Entity.TryGetComponent(out Animator uAnim) && uAnim.BindingKind == AnimatorTargetKind.Skeletal))){item.Dispose();continue;}
            var clock=NativeBridge.AnimationClock(item.Entity);
            if(clock.Clip!=item.LastClip || clock.Epoch!=item.Epoch || clock.Time<item.Prior)
                item.Prior=-float.Epsilon;
            float prior=item.Prior;item.Prior=clock.Time;item.LastClip=clock.Clip;item.Epoch=clock.Epoch;
            if(clock.Clip!=item.Clip || clock.Duration<=0 || clock.FrameRate<=0)continue;
            double marker=(double)item.Frame/clock.FrameRate;
            if(marker>=clock.Duration)continue;
            long first=Math.Max(0,(long)Math.Floor((prior-marker)/clock.Duration)+1);
            long last=(long)Math.Floor((clock.Time-marker)/clock.Duration);
            const long maxOccurrencesPerTick = 32;
            long count = last - first + 1;
            if (count > maxOccurrencesPerTick)
            {
                Log.Warn($"[Animator] Frame event on clip {item.Clip} frame {item.Frame} crossed {count} times in one tick; clamping delivery to {maxOccurrencesPerTick}.");
                last = first + maxOccurrencesPerTick - 1;
            }
            for(long occurrence=first;occurrence<=last && s_items.Contains(item);++occurrence)item.Callback();
        }
    }
}

public sealed class AnimationStateMachine
{
    private readonly Animator3D? legacyAnimator;
    private readonly Animator? unifiedAnimator;
    public AnimationStateMachine(Animator3D animator, string initialState)
    {
        legacyAnimator = animator ?? throw new ArgumentNullException(nameof(animator));
        State = initialState;
    }
    public AnimationStateMachine(Animator animator, string initialState)
    {
        unifiedAnimator = animator ?? throw new ArgumentNullException(nameof(animator));
        if (animator.BindingKind != AnimatorTargetKind.Skeletal)
            throw new NotSupportedException("AnimationStateMachine requires a Skeletal Animator.");
        if (animator.ControllerHandle != 0)
            throw new InvalidOperationException("Cannot drive an Animator with AnimationStateMachine while an engine Controller asset is bound (single-owner drive policy).");
        State = initialState;
    }
    private sealed record Transition(string? From,string To,float Fade,float ExitTime,Func<bool> Match,Action? Consume);
    private readonly List<Transition> transitions=[];
    private readonly Dictionary<string,bool> flags=[];
    private readonly Dictionary<string,int> integers=[];
    private readonly Dictionary<string,float> numbers=[];
    private readonly HashSet<string> triggers=[];
    private readonly Dictionary<string,string> clipOverrides=[];
    public string State {get;private set;}
    public void SetBool(string name,bool value)=>flags[name]=value;
    public void SetInt(string name,int value)=>integers[name]=value;
    public void SetFloat(string name,float value)=>numbers[name]=value;
    public void SetTrigger(string name)=>triggers.Add(name);
    /// <summary>Unity AnimatorOverrideController equivalent: remaps state clip names for variant characters.</summary>
    public void SetClipOverride(string stateName,string clipName)=>clipOverrides[stateName]=clipName;
    public void OnBool(string from,string to,string flag,bool value,float fade,float exitTime=-1f)=>
        transitions.Add(new(from,to,fade,exitTime,()=>flags.GetValueOrDefault(flag)==value,null));
    public void OnInt(string from,string to,string parameter,int expected,float fade,float exitTime=-1f)=>
        transitions.Add(new(from,to,fade,exitTime,()=>integers.GetValueOrDefault(parameter)==expected,null));
    public void OnFloat(string from,string to,string parameter,float threshold,bool greater,float fade,float exitTime=-1f)=>
        transitions.Add(new(from,to,fade,exitTime,()=>greater?numbers.GetValueOrDefault(parameter)>threshold:numbers.GetValueOrDefault(parameter)<threshold,null));
    public void OnTrigger(string from,string to,string trigger,float fade,float exitTime=-1f)=>
        transitions.Add(new(from,to,fade,exitTime,()=>triggers.Contains(trigger),()=>triggers.Remove(trigger)));
    public void OnAnyTrigger(string to,string trigger,float fade)=>
        transitions.Add(new(null,to,fade,-1f,()=>triggers.Contains(trigger),()=>triggers.Remove(trigger)));
    public void OnAnyBool(string to,string flag,bool value,float fade)=>
        transitions.Add(new(null,to,fade,-1f,()=>State!=to && flags.GetValueOrDefault(flag)==value,null));
    public void OnExit(string from,string to,float exitTime,float fade)=>
        transitions.Add(new(from,to,fade,exitTime,()=>true,null));
    public void Update()
    {
        float normalized = legacyAnimator is not null ? legacyAnimator.NormalizedTime : unifiedAnimator!.NormalizedProgress;
        foreach(var t in transitions)
        {
            if(t.From is not null && t.From!=State) continue;
            if(t.ExitTime>=0f && normalized<t.ExitTime) continue;
            if(!t.Match()) continue;
            string clip = clipOverrides.TryGetValue(t.To, out string? mapped) ? mapped : t.To;
            if (legacyAnimator is not null) legacyAnimator.CrossFade(clip, t.Fade);
            else unifiedAnimator!.CrossFade(clip, t.Fade);
            t.Consume?.Invoke();
            State=t.To;
            return;
        }
    }
}
