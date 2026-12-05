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
