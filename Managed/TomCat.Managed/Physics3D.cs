using TomCat.Interop;

namespace TomCat;

public enum ForceMode3D
{
    Force = 0,
    Impulse = 1,
    Acceleration = 2,
    VelocityChange = 3
}

[Flags]
public enum CharacterCollisionFlags3D : uint
{
    None = 0,
    Sides = 1 << 0,
    Above = 1 << 1,
    Below = 1 << 2
}

public readonly record struct Collision3D(
    Entity Self,
    Entity Other,
    Vector3 ContactPoint = default,
    Vector3 ContactNormal = default,
    Vector3 RelativeVelocity = default,
    float Impulse = 0.0f);
public readonly record struct Trigger3D(Entity Self, Entity Other);
public readonly record struct RaycastHit3D(Entity Entity, Vector3 Point, Vector3 Normal, float Distance, bool IsTrigger, uint CollisionLayer);
public readonly record struct PhysicsQueryHit3D(Entity Entity, bool IsTrigger, uint CollisionLayer);

public static class Physics3D
{
    public static RaycastHit3D? Raycast(Vector3 origin, Vector3 direction, float maxDistance = float.MaxValue,
        uint layerMask = 0xFFFF, bool includeTriggers = false)
        => NativeBridge.Raycast3D(ScriptExecutionContext.CurrentEntity, origin, direction, maxDistance, layerMask, includeTriggers);

    public static RaycastHit3D[] RaycastAll(Vector3 origin, Vector3 direction, float maxDistance = float.MaxValue,
        uint layerMask = 0xFFFF, bool includeTriggers = false)
        => NativeBridge.RaycastAll3D(ScriptExecutionContext.CurrentEntity, origin, direction, maxDistance, layerMask, includeTriggers);

    public static RaycastHit3D? SphereCast(Vector3 origin, float radius, Vector3 direction, float maxDistance = float.MaxValue,
        uint layerMask = 0xFFFF, bool includeTriggers = false)
        => NativeBridge.SphereCast3D(ScriptExecutionContext.CurrentEntity, origin, radius, direction, maxDistance, layerMask, includeTriggers);

    public static RaycastHit3D? BoxCast(Vector3 origin, Vector3 halfExtents, Vector3 eulerRadians, Vector3 direction,
        float maxDistance = float.MaxValue, uint layerMask = 0xFFFF, bool includeTriggers = false)
        => NativeBridge.BoxCast3D(ScriptExecutionContext.CurrentEntity, origin, halfExtents, eulerRadians, direction, maxDistance, layerMask, includeTriggers);

    public static RaycastHit3D? CapsuleCast(Vector3 origin, float radius, float height, int directionAxis, Vector3 eulerRadians,
        Vector3 direction, float maxDistance = float.MaxValue, uint layerMask = 0xFFFF, bool includeTriggers = false)
        => NativeBridge.CapsuleCast3D(ScriptExecutionContext.CurrentEntity, origin, radius, height, directionAxis, eulerRadians, direction, maxDistance, layerMask, includeTriggers);

    public static PhysicsQueryHit3D[] OverlapSphere(Vector3 center, float radius, uint layerMask = 0xFFFF, bool includeTriggers = false)
        => NativeBridge.OverlapSphere3D(ScriptExecutionContext.CurrentEntity, center, radius, layerMask, includeTriggers);

    public static PhysicsQueryHit3D[] OverlapBox(Vector3 center, Vector3 halfExtents, Vector3 eulerRadians, uint layerMask = 0xFFFF, bool includeTriggers = false)
        => NativeBridge.OverlapBox3D(ScriptExecutionContext.CurrentEntity, center, halfExtents, eulerRadians, layerMask, includeTriggers);

    public static PhysicsQueryHit3D[] OverlapCapsule(Vector3 center, float radius, float height, int directionAxis, Vector3 eulerRadians,
        uint layerMask = 0xFFFF, bool includeTriggers = false)
        => NativeBridge.OverlapCapsule3D(ScriptExecutionContext.CurrentEntity, center, radius, height, directionAxis, eulerRadians, layerMask, includeTriggers);

    public static bool CheckSphere(Vector3 center, float radius, uint layerMask = 0xFFFF, bool includeTriggers = false)
        => NativeBridge.CheckSphere3D(ScriptExecutionContext.CurrentEntity, center, radius, layerMask, includeTriggers);

    public static bool CheckBox(Vector3 center, Vector3 halfExtents, Vector3 eulerRadians, uint layerMask = 0xFFFF, bool includeTriggers = false)
        => NativeBridge.CheckBox3D(ScriptExecutionContext.CurrentEntity, center, halfExtents, eulerRadians, layerMask, includeTriggers);

    public static bool CheckCapsule(Vector3 center, float radius, float height, int directionAxis, Vector3 eulerRadians,
        uint layerMask = 0xFFFF, bool includeTriggers = false)
        => NativeBridge.CheckCapsule3D(ScriptExecutionContext.CurrentEntity, center, radius, height, directionAxis, eulerRadians, layerMask, includeTriggers);
}

public sealed partial class Rigidbody3D
{
    public Vector3 LinearVelocity
    {
        get => NativeBridge.GetLinearVelocity3D(Entity);
        set => NativeBridge.SetLinearVelocity3D(Entity, value);
    }

    public Vector3 AngularVelocity
    {
        get => NativeBridge.GetAngularVelocity3D(Entity);
        set => NativeBridge.SetAngularVelocity3D(Entity, value);
    }

    public bool IsSleeping => NativeBridge.IsSleeping3D(Entity);

    public void AddForce(Vector3 force, ForceMode3D mode = ForceMode3D.Force)
        => NativeBridge.AddForce3D(Entity, force, mode);

    public void AddForceAtPosition(Vector3 force, Vector3 worldPosition, ForceMode3D mode = ForceMode3D.Force)
        => NativeBridge.AddForceAtPosition3D(Entity, force, worldPosition, mode);

    public void AddTorque(Vector3 torque, ForceMode3D mode = ForceMode3D.Force)
        => NativeBridge.AddTorque3D(Entity, torque, mode);

    public void MovePosition(Vector3 position)
        => NativeBridge.MovePosition3D(Entity, position);

    public void MoveRotation(Vector3 eulerRadians)
        => NativeBridge.MoveRotation3D(Entity, eulerRadians);

    public void WakeUp() => NativeBridge.WakeUp3D(Entity);
    public void Sleep() => NativeBridge.Sleep3D(Entity);
}

public sealed partial class CharacterController3D
{
    public void Move(Vector3 displacement, float dt = 0.0f)
        => NativeBridge.MoveCharacter3D(Entity, displacement, dt);

    public void Teleport(Vector3 position)
        => NativeBridge.TeleportCharacter3D(Entity, position);

    public bool IsGrounded => NativeBridge.GetCharacterState3D(Entity).IsGrounded;
    public Vector3 GroundNormal => NativeBridge.GetCharacterState3D(Entity).GroundNormal;
    public Entity? GroundEntity => NativeBridge.GetCharacterState3D(Entity).GroundEntity;
    public Vector3 Velocity => NativeBridge.GetCharacterState3D(Entity).Velocity;
    public CharacterCollisionFlags3D CollisionFlags => NativeBridge.GetCharacterState3D(Entity).CollisionFlags;
}

internal static unsafe partial class NativeBridge
{
    private static NativePhysics3DApiV1 s_physics3D;
    private static bool s_physics3DBound;

    private static void RequirePhysics3D(string op)
    {
        EnsureMainThread();
        Require(Volatile.Read(ref s_physics3DBound), op);
    }

    private static RaycastHit3D? FromHit(NativeRaycastHit3D hit)
    {
        if (hit.Entity.EntityId == 0) return null;
        return new(FromNative(hit.Entity), new(hit.Point.X, hit.Point.Y, hit.Point.Z),
            new(hit.Normal.X, hit.Normal.Y, hit.Normal.Z), hit.Distance, hit.IsTrigger != 0, hit.CollisionLayer);
    }

    internal static Vector3 GetLinearVelocity3D(Entity entity)
    {
        RequirePhysics3D("Rigidbody3D.LinearVelocity");
        NativeVector3 v;
        Check(s_physics3D.GetLinearVelocity(ToNative(entity), &v), "Rigidbody3D.LinearVelocity");
        return new(v.X, v.Y, v.Z);
    }

    internal static void SetLinearVelocity3D(Entity entity, Vector3 v)
    {
        RequirePhysics3D("Rigidbody3D.LinearVelocity");
        Check(s_physics3D.SetLinearVelocity(ToNative(entity), ToNative(v)), "Rigidbody3D.LinearVelocity");
    }

    internal static Vector3 GetAngularVelocity3D(Entity entity)
    {
        RequirePhysics3D("Rigidbody3D.AngularVelocity");
        NativeVector3 v;
        Check(s_physics3D.GetAngularVelocity(ToNative(entity), &v), "Rigidbody3D.AngularVelocity");
        return new(v.X, v.Y, v.Z);
    }

    internal static void SetAngularVelocity3D(Entity entity, Vector3 v)
    {
        RequirePhysics3D("Rigidbody3D.AngularVelocity");
        Check(s_physics3D.SetAngularVelocity(ToNative(entity), ToNative(v)), "Rigidbody3D.AngularVelocity");
    }

    internal static void AddForce3D(Entity entity, Vector3 force, ForceMode3D mode)
    {
        RequirePhysics3D("Rigidbody3D.AddForce");
        Check(s_physics3D.AddForce(ToNative(entity), ToNative(force), (int)mode), "Rigidbody3D.AddForce");
    }

    internal static void AddForceAtPosition3D(Entity entity, Vector3 force, Vector3 pos, ForceMode3D mode)
    {
        RequirePhysics3D("Rigidbody3D.AddForceAtPosition");
        Check(s_physics3D.AddForceAtPosition(ToNative(entity), ToNative(force), ToNative(pos), (int)mode), "Rigidbody3D.AddForceAtPosition");
    }

    internal static void AddTorque3D(Entity entity, Vector3 torque, ForceMode3D mode)
    {
        RequirePhysics3D("Rigidbody3D.AddTorque");
        Check(s_physics3D.AddTorque(ToNative(entity), ToNative(torque), (int)mode), "Rigidbody3D.AddTorque");
    }

    internal static void MovePosition3D(Entity entity, Vector3 pos)
    {
        RequirePhysics3D("Rigidbody3D.MovePosition");
        Check(s_physics3D.MovePosition(ToNative(entity), ToNative(pos)), "Rigidbody3D.MovePosition");
    }

    internal static void MoveRotation3D(Entity entity, Vector3 euler)
    {
        RequirePhysics3D("Rigidbody3D.MoveRotation");
        Check(s_physics3D.MoveRotation(ToNative(entity), ToNative(euler)), "Rigidbody3D.MoveRotation");
    }

    internal static void WakeUp3D(Entity entity)
    {
        RequirePhysics3D("Rigidbody3D.WakeUp");
        Check(s_physics3D.WakeUp(ToNative(entity)), "Rigidbody3D.WakeUp");
    }

    internal static void Sleep3D(Entity entity)
    {
        RequirePhysics3D("Rigidbody3D.Sleep");
        Check(s_physics3D.Sleep(ToNative(entity)), "Rigidbody3D.Sleep");
    }

    internal static bool IsSleeping3D(Entity entity)
    {
        RequirePhysics3D("Rigidbody3D.IsSleeping");
        int sleeping = 0;
        Check(s_physics3D.IsSleeping(ToNative(entity), &sleeping), "Rigidbody3D.IsSleeping");
        return sleeping != 0;
    }

    internal static void MoveCharacter3D(Entity entity, Vector3 displacement, float dt)
    {
        RequirePhysics3D("CharacterController3D.Move");
        Check(s_physics3D.MoveCharacter(ToNative(entity), ToNative(displacement), dt), "CharacterController3D.Move");
    }

    internal static void TeleportCharacter3D(Entity entity, Vector3 position)
    {
        RequirePhysics3D("CharacterController3D.Teleport");
        Check(s_physics3D.TeleportCharacter(ToNative(entity), ToNative(position)), "CharacterController3D.Teleport");
    }

    internal static (bool IsGrounded, Vector3 GroundNormal, Entity? GroundEntity, Vector3 Velocity, CharacterCollisionFlags3D CollisionFlags) GetCharacterState3D(Entity entity)
    {
        RequirePhysics3D("CharacterController3D.State");
        NativeCharacterState3D st = default;
        Check(s_physics3D.GetCharacterState(ToNative(entity), &st), "CharacterController3D.State");
        Entity? ground = st.GroundEntity.EntityId != 0 ? FromNative(st.GroundEntity) : null;
        return (st.IsGrounded != 0, new(st.GroundNormal.X, st.GroundNormal.Y, st.GroundNormal.Z),
            ground, new(st.Velocity.X, st.Velocity.Y, st.Velocity.Z), (CharacterCollisionFlags3D)st.CollisionFlags);
    }

    internal static RaycastHit3D? Raycast3D(Entity ctx, Vector3 origin, Vector3 dir, float maxDist, uint mask, bool triggers)
    {
        RequirePhysics3D("Physics3D.Raycast");
        NativeRaycastHit3D hit = default;
        Check(s_physics3D.Raycast(ToNative(ctx), ToNative(origin), ToNative(dir), maxDist, mask, triggers ? 1 : 0, &hit), "Physics3D.Raycast");
        return FromHit(hit);
    }

    internal static RaycastHit3D[] RaycastAll3D(Entity ctx, Vector3 origin, Vector3 dir, float maxDist, uint mask, bool triggers)
    {
        RequirePhysics3D("Physics3D.RaycastAll");
        const uint StackCapacity = 64;
        NativeRaycastHit3D* stack = stackalloc NativeRaycastHit3D[(int)StackCapacity];
        uint required = 0;
        int status = s_physics3D.RaycastAll(ToNative(ctx), ToNative(origin), ToNative(dir), maxDist, mask, triggers ? 1 : 0, stack, StackCapacity, &required);
        if (required == 0) { Check(status, "Physics3D.RaycastAll"); return []; }
        if (status == 0 && required <= StackCapacity)
        {
            var fast = new RaycastHit3D[required];
            for (int i = 0; i < required; ++i)
                fast[i] = FromHit(stack[i])!.Value;
            return fast;
        }
        var buf = new NativeRaycastHit3D[required];
        fixed (NativeRaycastHit3D* ptr = buf)
            Check(s_physics3D.RaycastAll(ToNative(ctx), ToNative(origin), ToNative(dir), maxDist, mask, triggers ? 1 : 0, ptr, required, &required), "Physics3D.RaycastAll");
        var res = new RaycastHit3D[required];
        for (int i = 0; i < required; ++i)
            res[i] = FromHit(buf[i])!.Value;
        return res;
    }

    internal static RaycastHit3D? SphereCast3D(Entity ctx, Vector3 origin, float radius, Vector3 dir, float maxDist, uint mask, bool triggers)
    {
        RequirePhysics3D("Physics3D.SphereCast");
        NativeRaycastHit3D hit = default;
        Check(s_physics3D.SphereCast(ToNative(ctx), ToNative(origin), radius, ToNative(dir), maxDist, mask, triggers ? 1 : 0, &hit), "Physics3D.SphereCast");
        return FromHit(hit);
    }

    internal static RaycastHit3D? BoxCast3D(Entity ctx, Vector3 origin, Vector3 halfExtents, Vector3 euler, Vector3 dir, float maxDist, uint mask, bool triggers)
    {
        RequirePhysics3D("Physics3D.BoxCast");
        NativeRaycastHit3D hit = default;
        Check(s_physics3D.BoxCast(ToNative(ctx), ToNative(origin), ToNative(halfExtents), ToNative(euler), ToNative(dir), maxDist, mask, triggers ? 1 : 0, &hit), "Physics3D.BoxCast");
        return FromHit(hit);
    }

    internal static RaycastHit3D? CapsuleCast3D(Entity ctx, Vector3 origin, float radius, float height, int axis, Vector3 euler, Vector3 dir, float maxDist, uint mask, bool triggers)
    {
        RequirePhysics3D("Physics3D.CapsuleCast");
        NativeRaycastHit3D hit = default;
        Check(s_physics3D.CapsuleCast(ToNative(ctx), ToNative(origin), radius, height, axis, ToNative(euler), ToNative(dir), maxDist, mask, triggers ? 1 : 0, &hit), "Physics3D.CapsuleCast");
        return FromHit(hit);
    }

    private static PhysicsQueryHit3D[] ConvertOverlaps(NativePhysicsQueryHit3D* buf, uint count)
    {
        var res = new PhysicsQueryHit3D[count];
        for (int i = 0; i < count; ++i)
            res[i] = new(FromNative(buf[i].Entity), buf[i].IsTrigger != 0, buf[i].CollisionLayer);
        return res;
    }

    internal static PhysicsQueryHit3D[] OverlapSphere3D(Entity ctx, Vector3 center, float radius, uint mask, bool triggers)
    {
        RequirePhysics3D("Physics3D.OverlapSphere");
        const uint StackCapacity = 64;
        NativePhysicsQueryHit3D* stack = stackalloc NativePhysicsQueryHit3D[(int)StackCapacity];
        uint required = 0;
        int status = s_physics3D.OverlapSphere(ToNative(ctx), ToNative(center), radius, mask, triggers ? 1 : 0, stack, StackCapacity, &required);
        if (required == 0) { Check(status, "Physics3D.OverlapSphere"); return []; }
        if (status == 0 && required <= StackCapacity)
            return ConvertOverlaps(stack, required);
        var buf = new NativePhysicsQueryHit3D[required];
        fixed (NativePhysicsQueryHit3D* ptr = buf)
        {
            Check(s_physics3D.OverlapSphere(ToNative(ctx), ToNative(center), radius, mask, triggers ? 1 : 0, ptr, required, &required), "Physics3D.OverlapSphere");
            return ConvertOverlaps(ptr, required);
        }
    }

    internal static PhysicsQueryHit3D[] OverlapBox3D(Entity ctx, Vector3 center, Vector3 halfExtents, Vector3 euler, uint mask, bool triggers)
    {
        RequirePhysics3D("Physics3D.OverlapBox");
        const uint StackCapacity = 64;
        NativePhysicsQueryHit3D* stack = stackalloc NativePhysicsQueryHit3D[(int)StackCapacity];
        uint required = 0;
        int status = s_physics3D.OverlapBox(ToNative(ctx), ToNative(center), ToNative(halfExtents), ToNative(euler), mask, triggers ? 1 : 0, stack, StackCapacity, &required);
        if (required == 0) { Check(status, "Physics3D.OverlapBox"); return []; }
        if (status == 0 && required <= StackCapacity)
            return ConvertOverlaps(stack, required);
        var buf = new NativePhysicsQueryHit3D[required];
        fixed (NativePhysicsQueryHit3D* ptr = buf)
        {
            Check(s_physics3D.OverlapBox(ToNative(ctx), ToNative(center), ToNative(halfExtents), ToNative(euler), mask, triggers ? 1 : 0, ptr, required, &required), "Physics3D.OverlapBox");
            return ConvertOverlaps(ptr, required);
        }
    }

    internal static PhysicsQueryHit3D[] OverlapCapsule3D(Entity ctx, Vector3 center, float radius, float height, int axis, Vector3 euler, uint mask, bool triggers)
    {
        RequirePhysics3D("Physics3D.OverlapCapsule");
        const uint StackCapacity = 64;
        NativePhysicsQueryHit3D* stack = stackalloc NativePhysicsQueryHit3D[(int)StackCapacity];
        uint required = 0;
        int status = s_physics3D.OverlapCapsule(ToNative(ctx), ToNative(center), radius, height, axis, ToNative(euler), mask, triggers ? 1 : 0, stack, StackCapacity, &required);
        if (required == 0) { Check(status, "Physics3D.OverlapCapsule"); return []; }
        if (status == 0 && required <= StackCapacity)
            return ConvertOverlaps(stack, required);
        var buf = new NativePhysicsQueryHit3D[required];
        fixed (NativePhysicsQueryHit3D* ptr = buf)
        {
            Check(s_physics3D.OverlapCapsule(ToNative(ctx), ToNative(center), radius, height, axis, ToNative(euler), mask, triggers ? 1 : 0, ptr, required, &required), "Physics3D.OverlapCapsule");
            return ConvertOverlaps(ptr, required);
        }
    }

    private static bool LegacyOverlapHit(int status, uint count, string operation)
    {
        if (status != NativeBufferTooSmall || count == 0)
            Check(status, operation);
        return count != 0;
    }

    internal static bool CheckSphere3D(Entity ctx, Vector3 center, float radius, uint mask, bool triggers)
    {
        RequirePhysics3D("Physics3D.CheckSphere");
        if (s_physics3D.CheckSphere == null)
        {
            uint count = 0;
            int status = s_physics3D.OverlapSphere(ToNative(ctx), ToNative(center), radius, mask, triggers ? 1 : 0, null, 0, &count);
            return LegacyOverlapHit(status, count, "Physics3D.CheckSphere");
        }
        int hit = 0;
        Check(s_physics3D.CheckSphere(ToNative(ctx), ToNative(center), radius, mask, triggers ? 1 : 0, &hit), "Physics3D.CheckSphere");
        return hit != 0;
    }

    internal static bool CheckBox3D(Entity ctx, Vector3 center, Vector3 halfExtents, Vector3 euler, uint mask, bool triggers)
    {
        RequirePhysics3D("Physics3D.CheckBox");
        if (s_physics3D.CheckBox == null)
        {
            uint count = 0;
            int status = s_physics3D.OverlapBox(ToNative(ctx), ToNative(center), ToNative(halfExtents), ToNative(euler), mask, triggers ? 1 : 0, null, 0, &count);
            return LegacyOverlapHit(status, count, "Physics3D.CheckBox");
        }
        int hit = 0;
        Check(s_physics3D.CheckBox(ToNative(ctx), ToNative(center), ToNative(halfExtents), ToNative(euler), mask, triggers ? 1 : 0, &hit), "Physics3D.CheckBox");
        return hit != 0;
    }

    internal static bool CheckCapsule3D(Entity ctx, Vector3 center, float radius, float height, int axis, Vector3 euler, uint mask, bool triggers)
    {
        RequirePhysics3D("Physics3D.CheckCapsule");
        if (s_physics3D.CheckCapsule == null)
        {
            uint count = 0;
            int status = s_physics3D.OverlapCapsule(ToNative(ctx), ToNative(center), radius, height, axis, ToNative(euler), mask, triggers ? 1 : 0, null, 0, &count);
            return LegacyOverlapHit(status, count, "Physics3D.CheckCapsule");
        }
        int hit = 0;
        Check(s_physics3D.CheckCapsule(ToNative(ctx), ToNative(center), radius, height, axis, ToNative(euler), mask, triggers ? 1 : 0, &hit), "Physics3D.CheckCapsule");
        return hit != 0;
    }
}
