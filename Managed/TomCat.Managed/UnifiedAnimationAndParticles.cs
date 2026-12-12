using System.Text;
using TomCat.Interop;

namespace TomCat;

public enum AnimatorTargetKind
{
    Sprite = 0,
    Skeletal = 1
}

public enum AnimatorLoopOverride
{
    Inherit = 0,
    Loop = 1,
    Once = 2
}

public enum AnimatorMotionKind
{
    None = 0,
    SpriteClipAsset = 1,
    SkeletalClipAsset = 2,
    EmbeddedSpriteClip = 3,
    SkeletalClipName = 4,
    BlendTree = 5
}

public enum ParticleDimension
{
    XY = 0,
    XYZ = 1
}

public enum ParticleSimulationSpace
{
    Local = 0,
    World = 1
}

public enum ParticleRenderMode
{
    Sprite = 0,
    Billboard = 1,
    StretchedBillboard = 2,
    Mesh = 3
}

public enum ParticleShape3D
{
    Point = 0,
    Sphere = 1,
    Hemisphere = 2,
    Cone = 3,
    Box = 4
}

public enum ParticleSemanticPolicy
{
    Unified = 0,
    Legacy2D = 1,
    Legacy3D = 2
}

public sealed partial class Animator
{
    public void PlayState(string stateName, bool restart = true) =>
        NativeBridge.UnifiedAnimatorPlayState(Entity, stateName, restart);

    public void PlayMotion(string motionName, bool restart = true) =>
        NativeBridge.UnifiedAnimatorPlayMotion(Entity,
            BindingKind == AnimatorTargetKind.Skeletal
                ? AnimatorMotionKind.SkeletalClipName
                : AnimatorMotionKind.EmbeddedSpriteClip,
            0, motionName, 0, restart, 0.0f);

    public void PlayMotion(AssetRef<SkeletalClipAsset> clip, bool restart = true)
    {
        EnsureSkeletal("PlayMotion(SkeletalClipAsset)");
        NativeBridge.UnifiedAnimatorPlayMotion(Entity, AnimatorMotionKind.SkeletalClipAsset,
            clip.Handle, string.Empty, 0, restart, 0.0f);
    }

    public void Pause() => NativeBridge.UnifiedAnimatorControl(Entity, 0);
    public void Resume() => NativeBridge.UnifiedAnimatorControl(Entity, 1);
    public void Stop() => NativeBridge.UnifiedAnimatorControl(Entity, 2);
    public void Restart() => NativeBridge.UnifiedAnimatorControl(Entity, 3);

    public void SetBool(string name, bool value) => NativeBridge.UnifiedAnimatorSetBool(Entity, name, value);
    public void SetInt(string name, int value) => NativeBridge.UnifiedAnimatorSetInt(Entity, name, value);
    public void SetFloat(string name, float value) => NativeBridge.UnifiedAnimatorSetFloat(Entity, name, value);
    public void SetTrigger(string name) => NativeBridge.UnifiedAnimatorSetTrigger(Entity, name);
    public void ResetTrigger(string name) => NativeBridge.UnifiedAnimatorResetTrigger(Entity, name);

    public string CurrentState => NativeBridge.UnifiedAnimatorGetCurrentState(Entity);

    public double PlaybackTime => NativeBridge.UnifiedAnimatorGetPlaybackInfo(Entity).CumulativeSeconds;
    public float NormalizedProgress => NativeBridge.UnifiedAnimatorGetPlaybackInfo(Entity).NormalizedProgress;

    public void SetClipOverride(string stateName, string motionName) =>
        NativeBridge.UnifiedAnimatorSetClipOverride(Entity, 0, stateName,
            BindingKind == AnimatorTargetKind.Skeletal
                ? AnimatorMotionKind.SkeletalClipName
                : AnimatorMotionKind.EmbeddedSpriteClip,
            0, motionName, 0, false);

    public void SetClipOverride(string stateName, AssetRef<SkeletalClipAsset> clip)
    {
        EnsureSkeletal("SetClipOverride(SkeletalClipAsset)");
        NativeBridge.UnifiedAnimatorSetClipOverride(Entity, 0, stateName,
            AnimatorMotionKind.SkeletalClipAsset, clip.Handle, string.Empty, 0, false);
    }

    public void ClearClipOverride(string stateName) =>
        NativeBridge.UnifiedAnimatorSetClipOverride(Entity, 0, stateName,
            AnimatorMotionKind.None, 0, string.Empty, 0, true);

    // Skeletal-only capabilities: explicitly reject Sprite target rather than silently succeeding.
    public void CrossFade(string clipName, float seconds)
    {
        EnsureSkeletal("CrossFade");
        NativeBridge.UnifiedAnimatorPlayMotion(Entity, AnimatorMotionKind.SkeletalClipName,
            0, clipName, 0, true, seconds);
    }

    public void CrossFade(AssetRef<SkeletalClipAsset> clip, float seconds)
    {
        EnsureSkeletal("CrossFade");
        NativeBridge.UnifiedAnimatorPlayMotion(Entity, AnimatorMotionKind.SkeletalClipAsset,
            clip.Handle, string.Empty, 0, true, seconds);
    }

    public void SetLayerClip(string clip, float weight = 1.0f, bool loop = true,
        string? maskRootBone = null, float speed = 1.0f)
    {
        EnsureSkeletal("SetLayerClip");
        NativeBridge.UnifiedAnimatorSetLayer(Entity, 0, clip, maskRootBone ?? string.Empty, weight, speed, loop);
    }

    public void SetLayerClip(AssetRef<SkeletalClipAsset> clip, float weight = 1.0f, bool loop = true,
        string? maskRootBone = null, float speed = 1.0f)
    {
        EnsureSkeletal("SetLayerClip");
        NativeBridge.UnifiedAnimatorSetLayer(Entity, clip.Handle, string.Empty, maskRootBone ?? string.Empty, weight, speed, loop);
    }

    public void ClearLayer()
    {
        EnsureSkeletal("ClearLayer");
        NativeBridge.UnifiedAnimatorSetLayer(Entity, 0, string.Empty, string.Empty, 0.0f, 1.0f, true);
    }

    public void SetBoneRotationOverride(string boneName, Quaternion rotation, float weight = 1.0f, bool additive = true)
    {
        EnsureSkeletal("SetBoneRotationOverride");
        NativeBridge.UnifiedAnimatorSetBoneOverride(Entity, boneName, rotation, weight, additive, false);
    }

    public void ClearBoneOverrides()
    {
        EnsureSkeletal("ClearBoneOverrides");
        NativeBridge.UnifiedAnimatorSetBoneOverride(Entity, string.Empty, Quaternion.Identity, 0.0f, true, true);
    }

    public void AimBoneAt(string boneName, Vector3 worldTarget, float weight = 1.0f)
    {
        EnsureSkeletal("AimBoneAt");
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

    public IDisposable OnFrame(int clipIndex, int frame, Action callback)
    {
        EnsureSkeletal("OnFrame");
        return AnimationFrameEvents.Add(Entity, clipIndex, frame, callback);
    }

    private void EnsureSkeletal(string operation)
    {
        if (BindingKind != AnimatorTargetKind.Skeletal)
            throw new NotSupportedException($"Animator.{operation} requires BindingKind.Skeletal (current: {BindingKind}).");
    }
}

public sealed partial class ParticleSystem
{
    public void Play() => NativeBridge.UnifiedParticleControl(Entity, 0);
    public void Resume() => NativeBridge.UnifiedParticleControl(Entity, 1);
    public void Pause() => NativeBridge.UnifiedParticleControl(Entity, 2);
    public void StopEmitting() => NativeBridge.UnifiedParticleControl(Entity, 3);
    public void StopAndClear() => NativeBridge.UnifiedParticleControl(Entity, 4);
    public void Restart() => NativeBridge.UnifiedParticleControl(Entity, 5);
    public void Emit(int count) => NativeBridge.UnifiedParticleControl(Entity, 6, count);

    public int ParticleCount => NativeBridge.UnifiedParticleControl(Entity, 7).LiveCount;
    public float PlaybackTime => NativeBridge.UnifiedParticleControl(Entity, 7).PlaybackTime;
    public bool IsPlaying => (NativeBridge.UnifiedParticleControl(Entity, 7).Flags & 1u) != 0;
    public bool IsEmitting => (NativeBridge.UnifiedParticleControl(Entity, 7).Flags & 2u) != 0;
    public bool IsAlive => (NativeBridge.UnifiedParticleControl(Entity, 7).Flags & 4u) != 0;
    public bool IsPaused => (NativeBridge.UnifiedParticleControl(Entity, 7).Flags & 8u) != 0;
    public bool RestartRequired => (NativeBridge.UnifiedParticleControl(Entity, 7).Flags & 16u) != 0;
}

internal static unsafe partial class NativeBridge
{
    private static NativeUnifiedAnimationParticleApiV1 s_unifiedAnimParticle;
    private static bool s_unifiedAnimParticleBound;
    internal static bool HasUnifiedAnimationParticleCapability => Volatile.Read(ref s_unifiedAnimParticleBound);

    internal static void UnifiedAnimatorPlayState(Entity entity, string stateName, bool restart)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorPlayState != null, "Animator.PlayState");
        byte[] bytes = Encoding.UTF8.GetBytes(stateName ?? string.Empty);
        fixed (byte* ptr = bytes)
            Check(s_unifiedAnimParticle.AnimatorPlayState(ToNative(entity), new NativeUtf8View(ptr, (ulong)bytes.Length), restart ? 1 : 0), "Animator.PlayState");
    }

    internal static void UnifiedAnimatorPlayMotion(Entity entity, AnimatorMotionKind kind, ulong asset,
        string name, ulong entryId, bool restart, float blendSeconds)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorPlayMotion != null, "Animator.PlayMotion");
        byte[] bytes = Encoding.UTF8.GetBytes(name ?? string.Empty);
        fixed (byte* ptr = bytes)
            Check(s_unifiedAnimParticle.AnimatorPlayMotion(ToNative(entity), (int)kind, asset,
                new NativeUtf8View(ptr, (ulong)bytes.Length), entryId, restart ? 1 : 0, blendSeconds), "Animator.PlayMotion");
    }

    internal static void UnifiedAnimatorControl(Entity entity, int action)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorControl != null, "Animator.Control");
        Check(s_unifiedAnimParticle.AnimatorControl(ToNative(entity), action), "Animator.Control");
    }

    internal static void UnifiedAnimatorSetBool(Entity entity, string name, bool value)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorSetBool != null, "Animator.SetBool");
        byte[] bytes = Encoding.UTF8.GetBytes(name ?? string.Empty);
        fixed (byte* ptr = bytes)
            Check(s_unifiedAnimParticle.AnimatorSetBool(ToNative(entity), new NativeUtf8View(ptr, (ulong)bytes.Length), value ? 1 : 0), "Animator.SetBool");
    }

    internal static void UnifiedAnimatorSetInt(Entity entity, string name, int value)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorSetInt != null, "Animator.SetInt");
        byte[] bytes = Encoding.UTF8.GetBytes(name ?? string.Empty);
        fixed (byte* ptr = bytes)
            Check(s_unifiedAnimParticle.AnimatorSetInt(ToNative(entity), new NativeUtf8View(ptr, (ulong)bytes.Length), value), "Animator.SetInt");
    }

    internal static void UnifiedAnimatorSetFloat(Entity entity, string name, float value)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorSetFloat != null, "Animator.SetFloat");
        byte[] bytes = Encoding.UTF8.GetBytes(name ?? string.Empty);
        fixed (byte* ptr = bytes)
            Check(s_unifiedAnimParticle.AnimatorSetFloat(ToNative(entity), new NativeUtf8View(ptr, (ulong)bytes.Length), value), "Animator.SetFloat");
    }

    internal static void UnifiedAnimatorSetTrigger(Entity entity, string name)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorSetTrigger != null, "Animator.SetTrigger");
        byte[] bytes = Encoding.UTF8.GetBytes(name ?? string.Empty);
        fixed (byte* ptr = bytes)
            Check(s_unifiedAnimParticle.AnimatorSetTrigger(ToNative(entity), new NativeUtf8View(ptr, (ulong)bytes.Length)), "Animator.SetTrigger");
    }

    internal static void UnifiedAnimatorResetTrigger(Entity entity, string name)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorResetTrigger != null, "Animator.ResetTrigger");
        byte[] bytes = Encoding.UTF8.GetBytes(name ?? string.Empty);
        fixed (byte* ptr = bytes)
            Check(s_unifiedAnimParticle.AnimatorResetTrigger(ToNative(entity), new NativeUtf8View(ptr, (ulong)bytes.Length)), "Animator.ResetTrigger");
    }

    internal static string UnifiedAnimatorGetCurrentState(Entity entity)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorGetCurrentState != null, "Animator.CurrentState");
        uint required = 0;
        int status = s_unifiedAnimParticle.AnimatorGetCurrentState(ToNative(entity), null, 0, &required);
        if (status == 0 && required == 0)
            return string.Empty;
        if (status != NativeBufferTooSmall && status != 0)
            Check(status, "Animator.CurrentState");
        byte[] buffer = new byte[required];
        fixed (byte* ptr = buffer)
        {
            Check(s_unifiedAnimParticle.AnimatorGetCurrentState(ToNative(entity), ptr, required, &required), "Animator.CurrentState");
            return CopyUtf8(ptr, required, "Animator.CurrentState");
        }
    }

    internal static (int ClipIndex, ulong Epoch, double CumulativeSeconds, double LoopTime, double Duration, float FrameRate, float NormalizedProgress)
        UnifiedAnimatorGetPlaybackInfo(Entity entity)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorGetPlaybackInfo != null, "Animator.PlaybackInfo");
        int clip = -1;
        ulong epoch = 0;
        double cum = 0, loop = 0, dur = 0;
        float fps = 0, norm = 0;
        Check(s_unifiedAnimParticle.AnimatorGetPlaybackInfo(ToNative(entity), &clip, &epoch, &cum, &loop, &dur, &fps, &norm), "Animator.PlaybackInfo");
        return (clip, epoch, cum, loop, dur, fps, norm);
    }

    internal static void UnifiedAnimatorSetClipOverride(Entity entity, ulong stateId, string stateName,
        AnimatorMotionKind kind, ulong asset, string motionName, ulong entryId, bool clear)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorSetClipOverride != null, "Animator.SetClipOverride");
        byte[] sBytes = Encoding.UTF8.GetBytes(stateName ?? string.Empty);
        byte[] mBytes = Encoding.UTF8.GetBytes(motionName ?? string.Empty);
        fixed (byte* sPtr = sBytes)
        fixed (byte* mPtr = mBytes)
            Check(s_unifiedAnimParticle.AnimatorSetClipOverride(ToNative(entity), stateId,
                new NativeUtf8View(sPtr, (ulong)sBytes.Length), (int)kind, asset,
                new NativeUtf8View(mPtr, (ulong)mBytes.Length), entryId, clear ? 1 : 0), "Animator.SetClipOverride");
    }

    internal static void UnifiedAnimatorSetLayer(Entity entity, ulong clipHandle, string clipName,
        string maskRootBone, float weight, float speed, bool loop)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorSetLayer != null, "Animator.SetLayer");
        byte[] nBytes = Encoding.UTF8.GetBytes(clipName ?? string.Empty);
        byte[] mBytes = Encoding.UTF8.GetBytes(maskRootBone ?? string.Empty);
        fixed (byte* nPtr = nBytes)
        fixed (byte* mPtr = mBytes)
            Check(s_unifiedAnimParticle.AnimatorSetLayer(ToNative(entity), clipHandle,
                new NativeUtf8View(nPtr, (ulong)nBytes.Length),
                new NativeUtf8View(mPtr, (ulong)mBytes.Length), weight, speed, loop ? 1 : 0), "Animator.SetLayer");
    }

    internal static void UnifiedAnimatorSetBoneOverride(Entity entity, string boneName, Quaternion rotation,
        float weight, bool additive, bool clearAll)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.AnimatorSetBoneOverride != null, "Animator.SetBoneOverride");
        byte[] bBytes = Encoding.UTF8.GetBytes(boneName ?? string.Empty);
        fixed (byte* bPtr = bBytes)
            Check(s_unifiedAnimParticle.AnimatorSetBoneOverride(ToNative(entity),
                new NativeUtf8View(bPtr, (ulong)bBytes.Length),
                new NativeVector4 { X = rotation.X, Y = rotation.Y, Z = rotation.Z, W = rotation.W },
                weight, additive ? 1 : 0, clearAll ? 1 : 0), "Animator.SetBoneOverride");
    }

    internal static (int LiveCount, uint Flags, float PlaybackTime) UnifiedParticleControl(Entity entity, int action, int count = 0)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_unifiedAnimParticleBound) && s_unifiedAnimParticle.ParticleControl != null, "ParticleSystem.Control");
        int live = 0;
        uint flags = 0;
        float time = 0;
        Check(s_unifiedAnimParticle.ParticleControl(ToNative(entity), action, count, &live, &flags, &time), "ParticleSystem.Control");
        return (live, flags, time);
    }
}
