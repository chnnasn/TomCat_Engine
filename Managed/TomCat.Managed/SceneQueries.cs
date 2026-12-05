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
}
