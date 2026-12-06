using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using TomCat;
using TomCat.Interop;

namespace TomCat.Managed.Regression;

internal static unsafe partial class Program
{
    private static NativeVector3 s_p3dLinVel;
    private static NativeVector3 s_p3dAngVel;
    private static NativeVector3 s_p3dLastForce;
    private static int s_p3dLastForceMode;
    private static NativeVector3 s_p3dLastMovePos;
    private static NativeVector3 s_p3dLastMoveRot;
    private static int s_p3dSleeping;
    private static NativeVector3 s_p3dCharDisp;
    private static float s_p3dCharDt;
    private static NativeVector3 s_p3dCharTeleport;
    private static int s_p3dQueryCalls;
    private static uint s_overlapCount = 1;
    private static uint PhysicsTableSize => Environment.GetEnvironmentVariable("TC_TEST_LEGACY_PHYSICS3D") == "1"
        ? (uint)(8 + 23 * IntPtr.Size) : (uint)sizeof(NativePhysics3DApiV1);

    private static NativePhysics3DApiV1 CreatePhysics3DTestApi() => new()
    {
        Version = 1,
        Size = (uint)sizeof(NativePhysics3DApiV1),
        GetLinearVelocity = &StubP3DGetLinVel,
        SetLinearVelocity = &StubP3DSetLinVel,
        GetAngularVelocity = &StubP3DGetAngVel,
        SetAngularVelocity = &StubP3DSetAngVel,
        AddForce = &StubP3DAddForce,
        AddForceAtPosition = &StubP3DAddForceAtPos,
        AddTorque = &StubP3DAddTorque,
        MovePosition = &StubP3DMovePos,
        MoveRotation = &StubP3DMoveRot,
        WakeUp = &StubP3DWakeUp,
        Sleep = &StubP3DSleep,
        IsSleeping = &StubP3DIsSleeping,
        MoveCharacter = &StubP3DMoveChar,
        TeleportCharacter = &StubP3DTeleportChar,
        GetCharacterState = &StubP3DGetCharState,
        Raycast = &StubP3DRaycast,
        RaycastAll = &StubP3DRaycastAll,
        SphereCast = &StubP3DSphereCast,
        BoxCast = &StubP3DBoxCast,
        CapsuleCast = &StubP3DCapsuleCast,
        OverlapSphere = &StubP3DOverlapSphere,
        OverlapBox = &StubP3DOverlapBox,
        OverlapCapsule = &StubP3DOverlapCapsule,
        CheckSphere = &StubP3DCheckSphere,
        CheckBox = &StubP3DCheckBox,
        CheckCapsule = &StubP3DCheckCapsule
    };

    private static void VerifyPhysics3DCapability()
    {
        Equal(8 + 26 * IntPtr.Size, sizeof(NativePhysics3DApiV1), "Physics3DApiV1 layout");
        byte[] name = Encoding.UTF8.GetBytes("TomCat.Physics3DApiV1");
        delegate* unmanaged[Cdecl]<NativeUtf8View, uint, void*, uint, uint*, int> query = &QueryTestCapability;
        fixed (byte* pointer = name)
        {
            uint required = 0;
            NativeUtf8View view = new(pointer, (ulong)name.Length);
            Equal(-4, query(view, 2, null, 0, &required), "physics3d version negotiation");
            Equal(PhysicsTableSize, required, "physics3d required size");
            Equal(-6, query(view, 1, null, 0, &required), "physics3d buffer negotiation");
        }

        var self = new Entity(SceneSession, 601, RuntimeGeneration);
        var other = new Entity(SceneSession, 602, RuntimeGeneration);
        var probe = new Physics3DProbe();
        probe.__Bind(self, new ScriptInstanceHandle(9601));
        probe.__Create();

        probe.__CollisionEnter3D(new Collision3D(self, other));
        probe.__CollisionStay3D(new Collision3D(self, other));
        probe.__CollisionExit3D(new Collision3D(self, other));
        probe.__TriggerEnter3D(new Trigger3D(self, other));
        probe.__TriggerStay3D(new Trigger3D(self, other));
        probe.__TriggerExit3D(new Trigger3D(self, other));
        Equal("ColEnter:602 ColStay:602 ColExit:602 TrigEnter:602 TrigStay:602 TrigExit:602 ",
            probe.EventTrace, "MonoBehaviour 3D physics callback dispatch");
    }

    private sealed class Physics3DProbe : MonoBehaviour
    {
        public string EventTrace = string.Empty;

        private void Awake()
        {
            s_p3dQueryCalls = 0;
            var rb = new Rigidbody3D(Entity);
            rb.LinearVelocity = new Vector3(1f, 2f, 3f);
            Equal(new Vector3(1f, 2f, 3f), rb.LinearVelocity, "Rigidbody3D.LinearVelocity roundtrip");
            rb.AngularVelocity = new Vector3(0.5f, -0.25f, 1.5f);
            Equal(new Vector3(0.5f, -0.25f, 1.5f), rb.AngularVelocity, "Rigidbody3D.AngularVelocity roundtrip");
            rb.AddForce(new Vector3(0f, 10f, 0f), ForceMode3D.Impulse);
            Equal((int)ForceMode3D.Impulse, s_p3dLastForceMode, "Rigidbody3D.AddForce mode");
            rb.AddForceAtPosition(new Vector3(4f, 0f, 0f), new Vector3(0f, 1f, 0f), ForceMode3D.Force);
            rb.AddTorque(new Vector3(0f, 3f, 0f), ForceMode3D.VelocityChange);
            Equal((int)ForceMode3D.VelocityChange, s_p3dLastForceMode, "Rigidbody3D.AddTorque mode");
            rb.MovePosition(new Vector3(7f, 8f, 9f));
            Equal(7f, s_p3dLastMovePos.X, "Rigidbody3D.MovePosition");
            rb.MoveRotation(new Vector3(0f, 1.5f, 0f));
            Equal(1.5f, s_p3dLastMoveRot.Y, "Rigidbody3D.MoveRotation");
            rb.Sleep();
            Check(rb.IsSleeping, "Rigidbody3D.Sleep sets sleeping");
            rb.WakeUp();
            Check(!rb.IsSleeping, "Rigidbody3D.WakeUp clears sleeping");

            var cc = new CharacterController3D(Entity);
            cc.Move(new Vector3(1f, 0f, 2f), 0.016f);
            Equal(2f, s_p3dCharDisp.Z, "CharacterController3D.Move displacement");
            cc.Teleport(new Vector3(3f, 4f, 5f));
            Equal(4f, s_p3dCharTeleport.Y, "CharacterController3D.Teleport");
            Check(cc.IsGrounded, "CharacterController3D.IsGrounded");
            Equal(new Vector3(0f, 1f, 0f), cc.GroundNormal, "CharacterController3D.GroundNormal");
            Equal(777UL, cc.GroundEntity!.Id, "CharacterController3D.GroundEntity");
            Equal(CharacterCollisionFlags3D.Below | CharacterCollisionFlags3D.Sides, cc.CollisionFlags, "CharacterController3D.CollisionFlags");

            Vector3 fwd = new(0f, 0f, 1f);
            RaycastHit3D? ray = Physics3D.Raycast(Vector3.Zero, fwd, 50f);
            Check(ray.HasValue && ray.Value.Entity.Id == 801UL && ray.Value.Distance == 4.5f, "Physics3D.Raycast");
            int q0 = s_p3dQueryCalls;
            RaycastHit3D[] all = Physics3D.RaycastAll(Vector3.Zero, fwd, 50f);
            Equal(2, all.Length, "Physics3D.RaycastAll count");
            Equal(q0 + 1, s_p3dQueryCalls, "Physics3D.RaycastAll single-call stack fast path");
            Check(Physics3D.SphereCast(Vector3.Zero, 0.5f, fwd, 20f).HasValue, "Physics3D.SphereCast");
            Check(Physics3D.BoxCast(Vector3.Zero, new Vector3(0.5f, 0.5f, 0.5f), Vector3.Zero, fwd, 20f).HasValue, "Physics3D.BoxCast");
            Check(Physics3D.CapsuleCast(Vector3.Zero, 0.4f, 1.8f, 1, Vector3.Zero, fwd, 20f).HasValue, "Physics3D.CapsuleCast");
            int q1 = s_p3dQueryCalls;
            Equal(1, Physics3D.OverlapSphere(Vector3.Zero, 2f).Length, "Physics3D.OverlapSphere");
            Equal(1, Physics3D.OverlapBox(Vector3.Zero, Vector3.One, Vector3.Zero).Length, "Physics3D.OverlapBox");
            Equal(1, Physics3D.OverlapCapsule(Vector3.Zero, 0.5f, 2f, 1, Vector3.Zero).Length, "Physics3D.OverlapCapsule");
            Equal(q1 + 3, s_p3dQueryCalls, "Physics3D.Overlap* single-call stack fast path");
            int q2 = s_p3dQueryCalls;
            Check(Physics3D.CheckSphere(Vector3.Zero, 2f), "Physics3D.CheckSphere");
            Check(Physics3D.CheckBox(Vector3.Zero, Vector3.One, Vector3.Zero), "Physics3D.CheckBox");
            Check(Physics3D.CheckCapsule(Vector3.Zero, 0.5f, 2f, 1, Vector3.Zero), "Physics3D.CheckCapsule");
            Equal(q2 + 3, s_p3dQueryCalls, "Physics3D.Check* direct single-call native path");

            s_overlapCount = 65;
            Equal(65, Physics3D.OverlapSphere(Vector3.Zero, 2f).Length, "OverlapSphere overflow buffer");
            if (PhysicsTableSize < sizeof(NativePhysics3DApiV1))
            {
                Check(Physics3D.CheckSphere(Vector3.Zero, 2f), "Legacy overlap count probe");
                s_overlapCount = 0;
                Check(!Physics3D.CheckBox(Vector3.Zero, Vector3.One, Vector3.Zero), "Empty legacy overlap count");
            }
            s_overlapCount = 1;
            int callsBefore = s_p3dQueryCalls;
            Task.Run(() => Throws<TomCatException>(() => Physics3D.Raycast(Vector3.Zero, fwd),
                "Physics3D rejects background threads")).GetAwaiter().GetResult();
            Equal(callsBefore, s_p3dQueryCalls, "wrong-thread Physics3D call must not cross native boundary");
        }

        private void OnCollisionEnter(Collision3D c) => EventTrace += $"ColEnter:{c.Other.Id} ";
        private void OnCollisionStay(Collision3D c) => EventTrace += $"ColStay:{c.Other.Id} ";
        private void OnCollisionExit(Collision3D c) => EventTrace += $"ColExit:{c.Other.Id} ";
        private void OnTriggerEnter(Trigger3D t) => EventTrace += $"TrigEnter:{t.Other.Id} ";
        private void OnTriggerStay(Trigger3D t) => EventTrace += $"TrigStay:{t.Other.Id} ";
        private void OnTriggerExit(Trigger3D t) => EventTrace += $"TrigExit:{t.Other.Id} ";
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DGetLinVel(NativeEntityHandleV1 e, NativeVector3* v) { *v = s_p3dLinVel; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DSetLinVel(NativeEntityHandleV1 e, NativeVector3 v) { s_p3dLinVel = v; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DGetAngVel(NativeEntityHandleV1 e, NativeVector3* v) { *v = s_p3dAngVel; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DSetAngVel(NativeEntityHandleV1 e, NativeVector3 v) { s_p3dAngVel = v; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DAddForce(NativeEntityHandleV1 e, NativeVector3 f, int m) { s_p3dLastForce = f; s_p3dLastForceMode = m; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DAddForceAtPos(NativeEntityHandleV1 e, NativeVector3 f, NativeVector3 p, int m) { s_p3dLastForce = f; s_p3dLastForceMode = m; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DAddTorque(NativeEntityHandleV1 e, NativeVector3 t, int m) { s_p3dLastForce = t; s_p3dLastForceMode = m; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DMovePos(NativeEntityHandleV1 e, NativeVector3 p) { s_p3dLastMovePos = p; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DMoveRot(NativeEntityHandleV1 e, NativeVector3 r) { s_p3dLastMoveRot = r; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DWakeUp(NativeEntityHandleV1 e) { s_p3dSleeping = 0; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DSleep(NativeEntityHandleV1 e) { s_p3dSleeping = 1; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DIsSleeping(NativeEntityHandleV1 e, int* s) { *s = s_p3dSleeping; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DMoveChar(NativeEntityHandleV1 e, NativeVector3 d, float dt) { s_p3dCharDisp = d; s_p3dCharDt = dt; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DTeleportChar(NativeEntityHandleV1 e, NativeVector3 p) { s_p3dCharTeleport = p; return 0; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DGetCharState(NativeEntityHandleV1 e, NativeCharacterState3D* st)
    {
        *st = new NativeCharacterState3D
        {
            IsGrounded = 1,
            CollisionFlags = (uint)(CharacterCollisionFlags3D.Below | CharacterCollisionFlags3D.Sides),
            GroundEntity = new NativeEntityHandleV1(SceneSession, 777, RuntimeGeneration),
            GroundNormal = new NativeVector3 { X = 0f, Y = 1f, Z = 0f },
            Velocity = new NativeVector3 { X = 1f, Y = 0f, Z = 2f }
        };
        return 0;
    }

    private static NativeRaycastHit3D MakeHit(ulong id, float dist) => new()
    {
        Entity = new NativeEntityHandleV1(SceneSession, id, RuntimeGeneration),
        Point = new NativeVector3 { X = 0f, Y = 0f, Z = dist },
        Normal = new NativeVector3 { X = 0f, Y = 0f, Z = -1f },
        Distance = dist,
        IsTrigger = 0,
        CollisionLayer = 1
    };

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DRaycast(NativeEntityHandleV1 c, NativeVector3 o, NativeVector3 d, float md, uint mask, int trig, NativeRaycastHit3D* h)
    { ++s_p3dQueryCalls; *h = MakeHit(801, 4.5f); return 0; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DRaycastAll(NativeEntityHandleV1 c, NativeVector3 o, NativeVector3 d, float md, uint mask, int trig, NativeRaycastHit3D* buf, uint cap, uint* req)
    {
        ++s_p3dQueryCalls;
        *req = 2;
        if (buf is null || cap < 2) return -6;
        buf[0] = MakeHit(801, 2.0f);
        buf[1] = MakeHit(802, 5.0f);
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DSphereCast(NativeEntityHandleV1 c, NativeVector3 o, float r, NativeVector3 d, float md, uint mask, int trig, NativeRaycastHit3D* h)
    { ++s_p3dQueryCalls; *h = MakeHit(803, 3.0f); return 0; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DBoxCast(NativeEntityHandleV1 c, NativeVector3 o, NativeVector3 he, NativeVector3 eu, NativeVector3 d, float md, uint mask, int trig, NativeRaycastHit3D* h)
    { ++s_p3dQueryCalls; *h = MakeHit(804, 3.5f); return 0; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DCapsuleCast(NativeEntityHandleV1 c, NativeVector3 o, float r, float ht, int ax, NativeVector3 eu, NativeVector3 d, float md, uint mask, int trig, NativeRaycastHit3D* h)
    { ++s_p3dQueryCalls; *h = MakeHit(805, 4.0f); return 0; }

    private static int FillOverlap(NativePhysicsQueryHit3D* buf, uint cap, uint* req)
    {
        ++s_p3dQueryCalls;
        *req = s_overlapCount;
        if (*req == 0) return 0;
        if (buf is null || cap < *req) return -6;
        for (uint i = 0; i < *req; ++i)
            buf[i] = new NativePhysicsQueryHit3D
        {
            Entity = new NativeEntityHandleV1(SceneSession, 806, RuntimeGeneration),
            IsTrigger = 0,
            CollisionLayer = 1
        };
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DOverlapSphere(NativeEntityHandleV1 c, NativeVector3 ctr, float r, uint mask, int trig, NativePhysicsQueryHit3D* buf, uint cap, uint* req)
        => FillOverlap(buf, cap, req);

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DOverlapBox(NativeEntityHandleV1 c, NativeVector3 ctr, NativeVector3 he, NativeVector3 eu, uint mask, int trig, NativePhysicsQueryHit3D* buf, uint cap, uint* req)
        => FillOverlap(buf, cap, req);

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DOverlapCapsule(NativeEntityHandleV1 c, NativeVector3 ctr, float r, float ht, int ax, NativeVector3 eu, uint mask, int trig, NativePhysicsQueryHit3D* buf, uint cap, uint* req)
        => FillOverlap(buf, cap, req);

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DCheckSphere(NativeEntityHandleV1 c, NativeVector3 ctr, float r, uint mask, int trig, int* hit)
    { ++s_p3dQueryCalls; *hit = 1; return 0; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DCheckBox(NativeEntityHandleV1 c, NativeVector3 ctr, NativeVector3 he, NativeVector3 eu, uint mask, int trig, int* hit)
    { ++s_p3dQueryCalls; *hit = 1; return 0; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int StubP3DCheckCapsule(NativeEntityHandleV1 c, NativeVector3 ctr, float r, float ht, int ax, NativeVector3 eu, uint mask, int trig, int* hit)
    { ++s_p3dQueryCalls; *hit = 1; return 0; }
}
