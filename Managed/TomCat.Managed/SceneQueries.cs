using TomCat.Interop;

namespace TomCat;

public readonly record struct Ray3D(Vector3 Origin, Vector3 Direction);
public readonly record struct MeshRayHit(Entity Entity, Vector3 Point, Vector3 Normal, float Distance);

public static class Scene
{
    public static MeshRayHit? RaycastMesh(Vector3 origin, Vector3 direction, float maxDistance)
        => NativeBridge.RaycastMesh(ScriptExecutionContext.CurrentEntity, origin, direction, maxDistance);
}

internal static unsafe partial class NativeBridge
{
    private static NativeSceneQueriesApiV1 s_queries;
    private static bool s_queriesBound;

    internal static void PlayAnimation(Entity entity, ulong handle, string name, float fade)
    {
        EnsureMainThread();Require(s_queries.PlayClip != null,"Animator3D.Play");
        byte[] bytes=System.Text.Encoding.UTF8.GetBytes(name);
        fixed(byte* data=bytes) Check(s_queries.PlayClip(ToNative(entity),handle,new NativeUtf8View(data,(ulong)bytes.Length),fade),"Animator3D.Play");
    }
    internal static (int Clip,ulong Epoch,float Time,float Duration,float FrameRate) AnimationClock(Entity entity)
    {
        EnsureMainThread();Require(s_queries.ClipClock != null,"Animator3D.Playback");
        int clip;ulong epoch;NativeVector3 values;
        Check(s_queries.ClipClock(ToNative(entity),&clip,&epoch,&values),"Animator3D.Playback");
        return (clip,epoch,values.X,values.Y,values.Z);
    }
    internal static void SetMaterialSlot(Entity entity,uint slot,AssetRef<MaterialAsset> material)
    {
        EnsureMainThread();Require(s_queries.SetMaterialSlot != null,"SetMaterialSlot");
        Check(s_queries.SetMaterialSlot(ToNative(entity),slot,material.Handle),"SetMaterialSlot");
    }
    internal static void SetInstanceValue(Entity entity,uint slot,int field,Vector4 value,ulong texture=0)
    {
        EnsureMainThread();Require(s_queries.SetInstanceValue!=null,"MaterialInstance");
        Check(s_queries.SetInstanceValue(ToNative(entity),slot,field,new NativeVector4{X=value.X,Y=value.Y,Z=value.Z,W=value.W},texture),"MaterialInstance");
    }
    internal static Ray3D ScreenRay(Entity camera, Vector2 screen)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_queriesBound), "Camera.ScreenPointToRay");
        NativeVector3 origin, direction;
        Check(s_queries.ScreenRay(ToNative(camera), ToNative(screen), &origin, &direction), "Camera.ScreenPointToRay");
        return new(new(origin.X, origin.Y, origin.Z), new(direction.X, direction.Y, direction.Z));
    }

    internal static MeshRayHit? RaycastMesh(Entity context, Vector3 origin, Vector3 direction, float maxDistance)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_queriesBound), "Scene.RaycastMesh");
        NativeMeshRayHit hit = default;
        Check(s_queries.Raycast(ToNative(context), ToNative(origin), ToNative(direction), maxDistance, &hit), "Scene.RaycastMesh");
        if (hit.Entity.EntityId == 0) return null;
        return new(FromNative(hit.Entity), new(hit.Point.X,hit.Point.Y,hit.Point.Z),
            new(hit.Normal.X,hit.Normal.Y,hit.Normal.Z), hit.Distance);
    }

    internal static Entity? InstantiatePrefabEx(Entity context, PrefabAsset prefab,
        Vector3 worldPosition, Quaternion? rotation, Entity? parent)
    {
        EnsureMainThread();
        if (!Volatile.Read(ref s_queriesBound) || s_queries.InstantiatePrefabEx == null)
        {
            InstantiatePrefab(context, prefab, worldPosition, parent);
            return null;
        }
        Vector3 euler = rotation.HasValue ? rotation.Value.ToEulerRadians() : default;
        NativeEntityHandleV1 parentHandle = parent is null ? default : ToNative(parent);
        NativeEntityHandleV1 reserved = default;
        int status = s_queries.InstantiatePrefabEx(ToNative(context), prefab.Handle,
            ToNative(worldPosition), ToNative(euler), rotation.HasValue ? 1 : 0,
            parentHandle, &reserved);
        Check(status, "World.Instantiate");
        return reserved.EntityId == 0 ? null : FromNative(reserved);
    }

    internal static void DebugDrawLine(Entity context, Vector3 start, Vector3 end,
        Color color, float duration)
    {
        EnsureMainThread();
        if (!Volatile.Read(ref s_queriesBound) || s_queries.DebugDrawLine == null)
            return;
        s_queries.DebugDrawLine(ToNative(context), ToNative(start), ToNative(end),
            new NativeVector4 { X = color.R, Y = color.G, Z = color.B, W = color.A }, duration);
    }

    internal static void SetAnimationLayer(Entity entity, ulong clipHandle, string clipName,
        string maskRootBone, float weight, float speed, bool loop)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_queriesBound) && s_queries.SetAnimationLayer != null, "Animator3D.SetLayer");
        byte[] nameBytes = System.Text.Encoding.UTF8.GetBytes(clipName ?? string.Empty);
        byte[] maskBytes = System.Text.Encoding.UTF8.GetBytes(maskRootBone ?? string.Empty);
        fixed (byte* nPtr = nameBytes)
        fixed (byte* mPtr = maskBytes)
            Check(s_queries.SetAnimationLayer(ToNative(entity), clipHandle,
                new NativeUtf8View(nPtr, (ulong)nameBytes.Length),
                new NativeUtf8View(mPtr, (ulong)maskBytes.Length),
                weight, speed, loop ? 1 : 0), "Animator3D.SetLayer");
    }

    internal static void SetBoneOverride(Entity entity, string boneName, Quaternion rotation,
        float weight, bool additive, bool clearAll = false)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_queriesBound) && s_queries.SetBoneOverride != null, "Animator3D.SetBoneOverride");
        byte[] boneBytes = System.Text.Encoding.UTF8.GetBytes(boneName ?? string.Empty);
        fixed (byte* bPtr = boneBytes)
            Check(s_queries.SetBoneOverride(ToNative(entity),
                new NativeUtf8View(bPtr, (ulong)boneBytes.Length),
                new NativeVector4 { X = rotation.X, Y = rotation.Y, Z = rotation.Z, W = rotation.W },
                weight, additive ? 1 : 0, clearAll ? 1 : 0), "Animator3D.SetBoneOverride");
    }

    internal static int ControlParticle3D(Entity entity, int action, int count = 0)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_queriesBound) && s_queries.ControlParticle3D != null, "ParticleSystem3D.Control");
        int live = 0;
        Check(s_queries.ControlParticle3D(ToNative(entity), action, count, &live), "ParticleSystem3D.Control");
        return live;
    }

    internal static void ClearTrail3D(Entity entity)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_queriesBound) && s_queries.ControlTrail3D != null, "TrailRenderer3D.Clear");
        Check(s_queries.ControlTrail3D(ToNative(entity), 1), "TrailRenderer3D.Clear");
    }

    internal static void SetLinePoints(Entity entity, ReadOnlySpan<Vector3> points, bool worldSpace)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_queriesBound) && s_queries.SetLinePoints != null, "LineRenderer.SetPositions");
        if (points.IsEmpty)
        {
            Check(s_queries.SetLinePoints(ToNative(entity), null, 0, worldSpace ? 1 : 0), "LineRenderer.SetPositions");
            return;
        }
        var buf = new NativeVector3[points.Length];
        for (int i = 0; i < points.Length; ++i)
            buf[i] = ToNative(points[i]);
        fixed (NativeVector3* ptr = buf)
            Check(s_queries.SetLinePoints(ToNative(entity), ptr, (uint)buf.Length, worldSpace ? 1 : 0), "LineRenderer.SetPositions");
    }
}
