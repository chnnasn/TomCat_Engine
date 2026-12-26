using System.Runtime.InteropServices;

namespace TomCat.Interop;

public static class ManagedAbi
{
    public const uint NativeApiVersion = 1;
    public const uint ManagedApiVersion = 7;
    public const uint ScriptManifestVersion = 1;
    public const int SaveDataMaximumSlotUtf8Bytes = 64;
    public const int SaveDataMaximumPayloadBytes = 16 * 1024 * 1024;
}

[StructLayout(LayoutKind.Sequential, Pack = 8, Size = 16)]
public readonly unsafe struct NativeByteView(byte* data, ulong length)
{
    public readonly byte* Data = data;
    public readonly ulong Length = length;
}

[StructLayout(LayoutKind.Sequential, Pack = 8, Size = 16)]
public readonly unsafe struct NativeUtf8View(byte* data, ulong length)
{
    public readonly byte* Data = data;
    public readonly ulong Length = length;
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct NativeEntityHandleV1(ulong sceneSessionId, ulong entityId, ulong runtimeGeneration)
{
    public readonly ulong SceneSessionId = sceneSessionId;
    public readonly ulong EntityId = entityId;
    public readonly ulong RuntimeGeneration = runtimeGeneration;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeVector2
{
    public float X;
    public float Y;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeVector3
{
    public float X;
    public float Y;
    public float Z;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeVector4
{
	public float X;
	public float Y;
	public float Z;
	public float W;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeMatrix4
{
    public float M11, M12, M13, M14;
    public float M21, M22, M23, M24;
    public float M31, M32, M33, M34;
    public float M41, M42, M43, M44;
}

public enum NativeComponentTypeV1 : int
{
    Transform = 1,
    Rigidbody2D = 2,
    BoxCollider2D = 3,
    CircleCollider2D = 4,
    DistanceJoint2D = 5,
    SpriteRenderer = 6,
	Camera = 7,
	SpriteAnimator = 8,
	RevoluteJoint2D = 9,
	WeldJoint2D = 10
}

public enum NativePhysicsEventKindV1 : uint
{
    CollisionEnter = 0,
    CollisionExit = 1,
    TriggerEnter = 2,
    TriggerExit = 3,
    CollisionEnter3D = 4,
    CollisionStay3D = 5,
    CollisionExit3D = 6,
    TriggerEnter3D = 7,
    TriggerStay3D = 8,
    TriggerExit3D = 9
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct NativeScriptAttachmentV1
{
    public readonly NativeEntityHandleV1 Entity;
    public readonly ulong AttachmentId;
    public readonly ulong ScriptAsset;
    public readonly int Enabled;
    public readonly int Reserved;
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct NativePhysicsEventV1
{
    public readonly NativePhysicsEventKindV1 Kind;
    public readonly uint Reserved;
    public readonly NativeEntityHandleV1 EntityA;
    public readonly NativeEntityHandleV1 EntityB;
    public readonly NativeVector3 ContactPoint;
    public readonly NativeVector3 ContactNormal;
    public readonly NativeVector3 RelativeVelocity;
    public readonly float Impulse;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeRaycastHit2D
{
    public NativeEntityHandleV1 Entity;
    public NativeVector2 Point;
    public NativeVector2 Normal;
    public float Fraction;
    public int IsTrigger;
    public uint CollisionLayer;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativePhysicsQueryHit2D
{
    public NativeEntityHandleV1 Entity;
    public int IsTrigger;
    public uint CollisionLayer;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeDiagnosticV1
{
    public int Severity;
    public int Reserved;
    public NativeUtf8View Message;
    public NativeUtf8View File;
    public int Line;
    public int Column;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeApiV1
{
    public uint Version;
    public uint Size;
    public delegate* unmanaged[Cdecl]<int, NativeUtf8View*, int> Log;
    public delegate* unmanaged[Cdecl]<NativeDiagnosticV1*, int> EmitDiagnostic;
    public delegate* unmanaged[Cdecl]<int> IsMainThread;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> EntityIsAlive;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, byte*, uint, uint*, int> EntityGetName;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, int> EntitySetName;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, byte*, uint, uint*, int> EntityGetTag;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, int> EntitySetTag;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, uint*, int> EntityGetLayer;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, uint, int> EntitySetLayer;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> DestroyEntityDeferred;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> HasComponent;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> AddComponentDeferred;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> RemoveComponentDeferred;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3*, int> TransformGetPosition;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, int> TransformSetPosition;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3*, int> TransformGetRotationEuler;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, int> TransformSetRotationEuler;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3*, int> TransformGetScale;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, int> TransformSetScale;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeMatrix4*, int> TransformGetWorldMatrix;
    public delegate* unmanaged[Cdecl]<uint, int> InputIsKeyHeld;
    public delegate* unmanaged[Cdecl]<uint, int> InputWasKeyPressed;
    public delegate* unmanaged[Cdecl]<uint, int> InputWasKeyReleased;
    public delegate* unmanaged[Cdecl]<NativeVector2*, int> InputGetMousePosition;
    public delegate* unmanaged[Cdecl]<NativeVector2*, int> InputGetMouseDelta;
    public delegate* unmanaged[Cdecl]<uint*, int> InputGetModifiers;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector2*, int> RigidbodyGetLinearVelocity;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector2, int> RigidbodySetLinearVelocity;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector2, int> RigidbodyApplyForce;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector2, int> RigidbodyApplyLinearImpulse;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector2, NativeVector2, uint, int, NativeRaycastHit2D*, int> PhysicsRaycast;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector2, NativeVector2, uint, int, NativePhysicsQueryHit2D*, uint, uint*, int> PhysicsQueryAabb;
    public delegate* unmanaged[Cdecl]<ulong, int> AssetIsValid;
    public delegate* unmanaged[Cdecl]<ulong, int*, int> AssetGetType;
	public delegate* unmanaged[Cdecl]<ulong, int> BehaviourGetEnabled;
	public delegate* unmanaged[Cdecl]<ulong, int, int> BehaviourSetEnabledDeferred;
	public delegate* unmanaged[Cdecl]<ulong, int> BehaviourRemoveDeferred;
	public delegate* unmanaged[Cdecl]<ulong*, int> SceneGetActiveHandle;
	public delegate* unmanaged[Cdecl]<int*, int> SceneGetActiveBuildIndex;
	public delegate* unmanaged[Cdecl]<ulong, int> SceneRequestLoadHandle;
	public delegate* unmanaged[Cdecl]<int, int> SceneRequestLoadIndex;
	public delegate* unmanaged[Cdecl]<int> SceneRequestReload;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, NativeVector3,
		NativeEntityHandleV1, int> PrefabInstantiateDeferred;
}

// The V1 table above is a frozen binary prefix. New native services are copied
// out through this optional envelope and independently versioned capability tables.
[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeApiV2
{
	public NativeApiV1 V1;
	public delegate* unmanaged[Cdecl]<NativeUtf8View, uint, void*, uint, uint*, int> QueryCapability;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeTextureAssetsApiV1
{
    public uint Version;
    public uint Size;
    public delegate* unmanaged[Cdecl]<ulong, uint*, int> RequestLoad;
    public delegate* unmanaged[Cdecl]<ulong, uint*, int> GetLoadState;
    public delegate* unmanaged[Cdecl]<ulong, byte*, uint, uint*, int> GetLoadError;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeMeshRayHit
{
    public NativeEntityHandleV1 Entity;
    public NativeVector3 Point, Normal;
    public float Distance;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeSceneQueriesApiV1
{
    public uint Version, Size;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector2, NativeVector3*, NativeVector3*, int> ScreenRay;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, NativeVector3, float, NativeMeshRayHit*, int> Raycast;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, NativeUtf8View, float, int> PlayClip;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int*, ulong*, NativeVector3*, int> ClipClock;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, uint, ulong, int> SetMaterialSlot;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,uint,int,NativeVector4,ulong,int> SetInstanceValue;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, NativeVector3, NativeVector3, int, NativeEntityHandleV1, NativeEntityHandleV1*, int> InstantiatePrefabEx;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, NativeVector3, NativeVector4, float, int> DebugDrawLine;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, NativeUtf8View, NativeUtf8View, float, float, int, int> SetAnimationLayer;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, NativeVector4, float, int, int, int> SetBoneOverride;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int, int*, int> ControlParticle3D;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> ControlTrail3D;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3*, uint, int, int> SetLinePoints;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeUnifiedAnimationParticleApiV1
{
    public uint Version, Size;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, int, int> AnimatorPlayState;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, ulong, NativeUtf8View, ulong, int, float, int> AnimatorPlayMotion;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> AnimatorControl;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, int, int> AnimatorSetBool;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, int, int> AnimatorSetInt;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, float, int> AnimatorSetFloat;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, int> AnimatorSetTrigger;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, int> AnimatorResetTrigger;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, byte*, uint, uint*, int> AnimatorGetCurrentState;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int*, ulong*, double*, double*, double*, float*, float*, int> AnimatorGetPlaybackInfo;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, NativeUtf8View, int, ulong, NativeUtf8View, ulong, int, int> AnimatorSetClipOverride;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, NativeUtf8View, NativeUtf8View, float, float, int, int> AnimatorSetLayer;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, NativeVector4, float, int, int, int> AnimatorSetBoneOverride;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int, int*, uint*, float*, int> ParticleControl;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeRaycastHit3D
{
    public NativeEntityHandleV1 Entity;
    public NativeVector3 Point;
    public NativeVector3 Normal;
    public float Distance;
    public int IsTrigger;
    public uint CollisionLayer;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativePhysicsQueryHit3D
{
    public NativeEntityHandleV1 Entity;
    public int IsTrigger;
    public uint CollisionLayer;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeCharacterState3D
{
    public int IsGrounded;
    public uint CollisionFlags;
    public NativeEntityHandleV1 GroundEntity;
    public NativeVector3 GroundNormal;
    public NativeVector3 Velocity;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativePhysics3DApiV1
{
    public uint Version;
    public uint Size;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3*, int> GetLinearVelocity;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, int> SetLinearVelocity;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3*, int> GetAngularVelocity;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, int> SetAngularVelocity;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, int, int> AddForce;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, NativeVector3, int, int> AddForceAtPosition;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, int, int> AddTorque;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, int> MovePosition;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, int> MoveRotation;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> WakeUp;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> Sleep;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int*, int> IsSleeping;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, float, int> MoveCharacter;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, int> TeleportCharacter;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeCharacterState3D*, int> GetCharacterState;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, NativeVector3, float, uint, int, NativeRaycastHit3D*, int> Raycast;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, NativeVector3, float, uint, int, NativeRaycastHit3D*, uint, uint*, int> RaycastAll;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, float, NativeVector3, float, uint, int, NativeRaycastHit3D*, int> SphereCast;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, NativeVector3, NativeVector3, NativeVector3, float, uint, int, NativeRaycastHit3D*, int> BoxCast;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, float, float, int, NativeVector3, NativeVector3, float, uint, int, NativeRaycastHit3D*, int> CapsuleCast;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, float, uint, int, NativePhysicsQueryHit3D*, uint, uint*, int> OverlapSphere;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, NativeVector3, NativeVector3, uint, int, NativePhysicsQueryHit3D*, uint, uint*, int> OverlapBox;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, float, float, int, NativeVector3, uint, int, NativePhysicsQueryHit3D*, uint, uint*, int> OverlapCapsule;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, float, uint, int, int*, int> CheckSphere;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, NativeVector3, NativeVector3, uint, int, int*, int> CheckBox;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, float, float, int, NativeVector3, uint, int, int*, int> CheckCapsule;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeSceneApiV1
{
    public uint Version;
    public uint Size;
    public delegate* unmanaged[Cdecl]<ulong, int, uint, int, int> RequestLoad;
    public delegate* unmanaged[Cdecl]<ulong, int> RequestUnload;
    public delegate* unmanaged[Cdecl]<ulong, int> SetActive;
    public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> SetPersistent;
    public delegate* unmanaged[Cdecl]<uint*, float*, int*, int> GetLoadStatus;
    public delegate* unmanaged[Cdecl]<int, int> SetAllowActivation;
    public delegate* unmanaged[Cdecl]<int> CancelLoad;
    public delegate* unmanaged[Cdecl]<ulong*, uint, uint*, int> GetLoadedScenes;
    public delegate* unmanaged[Cdecl]<byte*, uint, uint*, int> GetLastError;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeInputApiV1
{
	public uint Version;
	public uint Size;
	public uint MaximumGamepads;
	public uint GamepadButtonCount;
	public uint GamepadAxisCount;
	public uint Reserved;
	public delegate* unmanaged[Cdecl]<uint, int> IsMouseButtonHeld;
	public delegate* unmanaged[Cdecl]<uint, int> WasMouseButtonPressed;
	public delegate* unmanaged[Cdecl]<uint, int> WasMouseButtonReleased;
	public delegate* unmanaged[Cdecl]<NativeVector2*, int> GetScrollDelta;
	public delegate* unmanaged[Cdecl]<int> IsWindowFocused;
	public delegate* unmanaged[Cdecl]<uint, int> IsGamepadConnected;
	public delegate* unmanaged[Cdecl]<uint, int> WasGamepadConnected;
	public delegate* unmanaged[Cdecl]<uint, int> WasGamepadDisconnected;
	public delegate* unmanaged[Cdecl]<uint, uint, int> IsGamepadButtonHeld;
	public delegate* unmanaged[Cdecl]<uint, uint, int> WasGamepadButtonPressed;
	public delegate* unmanaged[Cdecl]<uint, uint, int> WasGamepadButtonReleased;
	public delegate* unmanaged[Cdecl]<uint, uint, float*, int> GetGamepadAxis;
	public delegate* unmanaged[Cdecl]<uint, byte*, uint, uint*, int> GetGamepadName;
}

public enum NativeInputDeviceV1 : uint
{
	Keyboard = 1,
	MouseButton = 2,
	GamepadConnection = 3,
	GamepadButton = 4
}

public enum NativeInputActionV1 : uint
{
	Pressed = 1,
	Released = 2,
	Repeated = 3
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeInputEventV1
{
	public ulong Sequence;
	public double TimestampSeconds;
	public ulong FrameNumber;
	public NativeInputDeviceV1 Device;
	public NativeInputActionV1 Action;
	public uint Code;
	public uint DeviceIndex;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeInputEventBatchInfoV1
{
	public ulong FirstFrameNumber;
	public ulong LastFrameNumber;
	public ulong FirstSequence;
	public ulong LastSequence;
	public ulong DroppedEventCount;
	public uint EventCount;
	public uint Reserved;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeInputEventsApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeInputEventBatchInfoV1*, int> GetBatchInfo;
	public delegate* unmanaged[Cdecl]<NativeInputEventV1*, uint, uint*, int> CopyEvents;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeApplicationPathsApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<byte*, uint, uint*, int> GetSaveDirectory;
	public delegate* unmanaged[Cdecl]<byte*, uint, uint*, int> GetLogDirectory;
	public delegate* unmanaged[Cdecl]<byte*, uint, uint*, int> GetCrashDirectory;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeApplicationApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<int, int> RequestExit;
	public delegate* unmanaged[Cdecl]<int*, int> HasWindow;
	// Version 2.
	public delegate* unmanaged[Cdecl]<int*, int> GetDisplayMode;
	public delegate* unmanaged[Cdecl]<int, int> SetDisplayMode;
	public delegate* unmanaged[Cdecl]<NativeUtf8View, byte*, uint, uint*, int> GetTestArgument;
	public delegate* unmanaged[Cdecl]<uint, int, int> InjectKey;
	public delegate* unmanaged[Cdecl]<uint, uint, int> InjectKeyTap;
	public delegate* unmanaged[Cdecl]<int> ReleaseInjectedKeys;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeMouseInjectionApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<uint, int, int> InjectButton;
	public delegate* unmanaged[Cdecl]<uint, uint, int> InjectButtonTap;
	public delegate* unmanaged[Cdecl]<NativeVector2, int> InjectPosition;
	public delegate* unmanaged[Cdecl]<int> ReleaseInjected;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeRuntimeServicesApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, uint*, uint*, int> GetViewportSize;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector2, NativeVector3*, int> ScreenToWorld;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector3, NativeVector2*, int> WorldToScreen;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> ParticlePlay;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> ParticleStop;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int*, uint*, int> ParticleGetState;
	public delegate* unmanaged[Cdecl]<float*, int> GetTimeScale;
	public delegate* unmanaged[Cdecl]<float, int> SetTimeScale;
	public delegate* unmanaged[Cdecl]<ulong, NativeUtf8View, uint, NativeVector4, int> MaterialSetParameter;
	public delegate* unmanaged[Cdecl]<ulong, NativeUtf8View, ulong, int> MaterialSetTexture;
	public delegate* unmanaged[Cdecl]<int> MaterialClearOverrides;
	// Appended after the first RuntimeServices release; null on older hosts.
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector2, NativeVector2*, int> ScreenToRectLocal;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeDataAssetApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<ulong, byte*, uint, uint*, int> ReadAssetBytes;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeRuntimeBatchViewV1
{
	public byte* Data;
	public uint Count;
	public uint Stride;
	public uint LayoutVersion;
	public uint DataVersion;
	public ulong SessionId;
	public ulong PublishGeneration;
	public ulong LeaseToken;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeRuntimeBatchCommandV1
{
	public uint CommandType;
	public uint TargetGeneration;
	public uint SequenceId;
	public uint Flags;
	public ulong TargetInstanceId;
	public float Param0;
	public float Param1;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeRuntimeBatchApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<uint, uint, uint, NativeRuntimeBatchViewV1*, int> AcquireRead;
	public delegate* unmanaged[Cdecl]<uint, ulong, int> ReleaseRead;
	public delegate* unmanaged[Cdecl]<NativeRuntimeBatchCommandV1*, int> EnqueueCommand;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativePathGameplayApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, byte*, uint, uint*, ulong*, int> GetOwner;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> SetFollowing;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeRuntimeBatchCommandV1*, int> TakeCommand;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeSceneInstanceApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, NativeUtf8View,
		NativeVector3, NativeVector3, NativeVector3, ulong*, int> InstantiateFromSceneAsset;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, int> IsAlive;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, NativeUtf8View,
		NativeEntityHandleV1*, int> ResolveEntityByName;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, int, int> UnloadInstance;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, NativeUtf8View,
		NativeUtf8View, int> SetStateValue;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, NativeUtf8View,
		byte*, uint, uint*, int> GetStateValue;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeSaveDataSlotSummaryV1
{
	public const int MaximumSlotUtf8Bytes = 64;

	public uint FormatVersion;
	public uint DataVersion;
	public uint SlotUtf8Bytes;
	public uint Corrupted;
	public long SavedAtUtcUnixSeconds;
	public ulong PayloadBytes;
	public fixed byte Slot[MaximumSlotUtf8Bytes];
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeSaveDataApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeUtf8View, uint, byte*, uint, int> WriteSlot;
	public delegate* unmanaged[Cdecl]<NativeUtf8View, uint*, long*, byte*, uint,
		uint*, int> ReadSlot;
	public delegate* unmanaged[Cdecl]<NativeUtf8View, int*, int> DeleteSlot;
	public delegate* unmanaged[Cdecl]<NativeUtf8View, int*, int> SlotExists;
	public delegate* unmanaged[Cdecl]<NativeSaveDataSlotSummaryV1*, uint,
		uint*, int> ListSlots;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeGameplayApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View,
		NativeVector3, NativeEntityHandleV1, NativeEntityHandleV1*, int> CreateEntityDeferred;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View,
		NativeEntityHandleV1*, int> FindEntityByName;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, ulong,
		NativeEntityHandleV1*, uint, uint*, int> QueryEntities;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,
		NativeEntityHandleV1*, int> GetParent;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,
		NativeEntityHandleV1, int> SetParentDeferred;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,
		NativeEntityHandleV1*, uint, uint*, int> GetChildren;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> GetActiveSelf;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> SetActiveSelf;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> GetActiveInHierarchy;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,
		NativeVector3*, int> TransformGetLocalPosition;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,
		NativeVector3, int> TransformSetLocalPosition;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,
		NativeVector3*, int> TransformGetLocalRotationEuler;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,
		NativeVector3, int> TransformSetLocalRotationEuler;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,
		NativeVector3*, int> TransformGetLocalScale;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,
		NativeVector3, int> TransformSetLocalScale;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, uint,
		NativePropertyValueV1*, int> GetComponentProperty;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, uint,
		NativePropertyValueV1, int> SetComponentProperty;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View,
		int, int> SpriteAnimatorPlay;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> SpriteAnimatorStop;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View,
		int, int> SpriteAnimatorSetBool;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View,
		int, int> SpriteAnimatorSetInt;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View,
		float, int> SpriteAnimatorSetFloat;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View,
		int> SpriteAnimatorSetTrigger;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View,
		int> SpriteAnimatorResetTrigger;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, byte*, uint, uint*,
		int> SpriteAnimatorGetCurrentState;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeAudioApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<int> IsHardwareAvailable;
	public delegate* unmanaged[Cdecl]<byte*, uint, uint*, int> GetBackendName;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> HasSource;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> AddSource;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> RemoveSource;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong*, int> GetClip;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, int> SetClip;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> GetEnabled;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> SetEnabled;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> GetPlayOnStart;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> SetPlayOnStart;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> GetLoop;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> SetLoop;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, float*, int> GetVolume;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, float, int> SetVolume;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, float*, int> GetPitch;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, float, int> SetPitch;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int*, int> GetMixerGroup;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> SetMixerGroup;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> Play;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> Pause;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> Stop;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int*, int> GetPlaybackState;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> HasListener;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> AddListener;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> RemoveListener;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> GetListenerEnabled;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> SetListenerEnabled;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> GetListenerPrimary;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> SetListenerPrimary;
	public delegate* unmanaged[Cdecl]<int, float*, int> GetMixerVolume;
	public delegate* unmanaged[Cdecl]<int, float, int> SetMixerVolume;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeAudioSpatialApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> GetStreaming;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, int> SetStreaming;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, float*, int> GetSpatialBlend;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, float, int> SetSpatialBlend;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, float*, int> GetMinDistance;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, float, int> SetMinDistance;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, float*, int> GetMaxDistance;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, float, int> SetMaxDistance;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeAudioOneShotApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, float, int> PlayOneShot;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeRuntimeUIApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, byte*, uint,
		uint*, int> GetText;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong,
		NativeUtf8View, int> SetText;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> WasButtonClicked;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong*, int>
		GetButtonClickSerial;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int> FocusButton;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeVector4*, int>
		GetRect;
	public delegate* unmanaged[Cdecl]<int> IsGameplayInputCaptured;
}

// Mirrors the native RHI device capabilities. The boolean flags stay int32 so
// the struct stays blittable and matches the native layout byte for byte.
[StructLayout(LayoutKind.Sequential)]
public struct NativeGraphicsCapabilitiesV1
{
	public uint MaxTextureSlots;
	public uint MaxSampleCount;
	public int GpuTimestamps;
	public int FloatRenderTargets;
	public int ComputeShaders;
	public int AsyncPixelReadback;
	public int NativeCompressedTextureUpload;
	public int IndependentTransferQueue;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeGraphicsApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<byte*, uint, uint*, int> GetBackendName;
	public delegate* unmanaged[Cdecl]<byte*, uint, uint*, int> GetDeviceName;
	public delegate* unmanaged[Cdecl]<NativeGraphicsCapabilitiesV1*, int>
		GetCapabilities;
}

public enum NativePropertyKindV1 : uint
{
	Bool = 1,
	Int32,
	Int64,
	UInt32,
	UInt64,
	Float,
	Double,
	Vector2,
	Vector3,
	Vector4,
	String
}

[StructLayout(LayoutKind.Sequential)]
public struct NativePropertyValueV1
{
	public NativePropertyKindV1 Kind;
	public uint Reserved;
	public long Integer;
	public double Number;
	public float X;
	public float Y;
	public float Z;
	public float W;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeComponentApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, int> Has;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, int> Add;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, int> Remove;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, ulong,
		NativePropertyValueV1*, int> GetProperty;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, ulong,
		NativePropertyValueV1, int> SetProperty;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeComponentStringApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, ulong, byte*,
		uint, uint*, int> GetProperty;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong, ulong,
		NativeUtf8View, int> SetProperty;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeDeferredCommandsApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, NativeUtf8View, int>
		AbortBatch;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeDeferredCallbackTransactionsApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, ulong*, int> BeginCallback;
	public delegate* unmanaged[Cdecl]<ulong, int> CompleteCallback;
}

[Flags]
public enum NativeComponentSchemaFlagsV1 : uint
{
	None = 0,
	ScriptAccessible = 1 << 0,
	InspectorVisible = 1 << 1
}

[Flags]
public enum NativeComponentPropertyFlagsV1 : uint
{
	None = 0,
	AssetReference = 1 << 0,
	EntityReference = 1 << 1
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeComponentSchemaInfoV1
{
	public ulong TypeId;
	public ulong ProviderId;
	public uint SchemaVersion;
	public uint PropertyCount;
	public NativeComponentSchemaFlagsV1 Flags;
	public uint Reserved;
	public NativeUtf8View StableName;
	public NativeUtf8View DisplayName;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeComponentPropertySchemaInfoV1
{
	public ulong ComponentTypeId;
	public ulong PropertyId;
	public NativePropertyKindV1 Kind;
	public NativeComponentPropertyFlagsV1 Flags;
	public NativeUtf8View StableName;
	public NativeUtf8View DisplayName;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeComponentSchemaApiV1
{
	public uint Version;
	public uint Size;
	public delegate* unmanaged[Cdecl]<uint*, int> GetComponentCount;
	public delegate* unmanaged[Cdecl]<uint, NativeComponentSchemaInfoV1*, int>
		GetComponent;
	public delegate* unmanaged[Cdecl]<ulong, uint*, int> GetPropertyCount;
	public delegate* unmanaged[Cdecl]<ulong, uint,
		NativeComponentPropertySchemaInfoV1*, int> GetProperty;
}
