# TomCat managed scripting V1

English | [简体中文](README.zh-CN.md) · Reviewed 2026-12-26 · [All documentation](../docs/README.en.md)

V1 names the scripting feature scope, not every wire-format version: Native ABI
is v1, Managed ABI is v7, and ScriptManifest is v1. Desktop hosting uses .NET 10.
Packaged Windows Editors own a pinned private SDK for script compilation; generated
project files are an IDE/dependency interchange surface rather than authority
over the engine's source set and output layout. The experimental Web target uses
.NET `browser-wasm` and supports browser C# compilation and execution; see the
[Web guide](../Web/README.md) for its separate build and module lifetime rules.

Linux CoreCLR hosting and project compilation are integrated into `main`. Linux source builds locate the .NET 10 SDK through `DOTNET_ROOT_X64`, `DOTNET_ROOT` or PATH. Exported Linux Players load their private runtime without an SDK; an explicitly selected private runtime must exist and does not fall back to a global installation. The Linux regression covers metadata, failed-build last-good recovery, exported C# lifecycle and native Entity calls. See the [Linux guide and test evidence](../docs/LINUX.zh-CN.md); a complete packaged Linux Editor and external IDE integration still need separate work.

This directory contains the independently buildable .NET 10 portion of the TomCat C# scripting
system:

- `TomCat.Managed`: the user-facing `using TomCat;` API and blittable native ABI definitions.
- `TomCat.ScriptHost`: the permanent default-ALC host, collectible project domains, instance
  lifecycle dispatch, field restoration, fault isolation, and unmanaged exports.
- `TomCat.ScriptGenerator`: the compile-time script recognizer, diagnostics, and embedded manifest
  generator. It references the Roslyn binaries shipped with the .NET SDK and has no NuGet dependency.
- `TomCat.Managed.Regression`: a no-test-framework executable regression suite.
- `TomCat.WebHost`: the browser host and Roslyn compiler, built separately through
  `Scripts/Build-WebManaged.ps1` rather than the desktop solution.

Build and test with the .NET 10 SDK:

```powershell
dotnet build Managed/TomCat.Managed.slnx -c Release
dotnet run --project Managed/TomCat.Managed.Regression/TomCat.Managed.Regression.csproj -c Release
```

`TomCat.ScriptHost.runtimeconfig.json`, `TomCat.ScriptHost.dll`, and `TomCat.Managed.dll` are emitted
under `Managed/TomCat.ScriptHost/bin/<Configuration>/net10.0/`.

The 2026-10-16 mainline integration passed the managed Release suite, native
integration regressions and C# Player smoke on OpenGL and Vulkan. The Vulkan
Player completed its script with the expected smoke-test exit code 73; the Web
build and browser lifecycle smoke also passed. See the
[integration record](../docs/RHI_VULKAN.zh-CN.md#主线集成2026-10-16) for scope and logs.
Run the full regression entry point from the [root build guide](../README.md#building)
sequentially with other builds so they do not replace managed test/compiler inputs.

## Editor inspection, diagnostics and runtime UI

Select a `.cs` resource in Project to inspect its source, assembly/script type and
compiled serializable-field metadata in the main Inspector. Edit per-entity field
values on the attached C# component. The resource Inspector does not implement
Unity-style default-reference assignment on script assets.

Console supports text search, severity filters, duplicate collapsing and selected
message details; `TCSP1000` identifies a successful compilation. See the
[debugging guide](../docs/DEBUGGING_AND_PROFILING.md) for external IDE attachment,
Release portable PDBs and symbol troubleshooting. Profiler's **C# Debugger** view
provides process information and instructions, not a built-in managed debugger.

Runtime UI uses [RuntimeUI.cs](TomCat.Managed/RuntimeUI.cs) and the
[generated component proxies](TomCat.Managed/ComponentProxy.Generated.cs), including
`UISlider`, `UIScrollView`, `UIInputField`, `UITheme`, `UILocalization` and
`UILocalizedText`. See the [runtime UI guide](../docs/RUNTIME_UI_PRODUCT.zh-CN.md)
for controls, inherited themes, language fallback and IME commit limitations.

Unified animation and particles use [UnifiedAnimationAndParticles.cs](TomCat.Managed/UnifiedAnimationAndParticles.cs)
(`Animator` and `ParticleSystem`), backed by the versioned capability `TomCat.UnifiedAnimationParticleApiV1`.
`Animator` exposes shared state/parameter/playback controls plus skeletal-only operations (`CrossFade`,
`SetLayerClip`, `SetBoneRotationOverride`, `AimBoneAt`, `OnFrame`, which throw `NotSupportedException` on `Sprite` bindings).
`ParticleSystem` exposes explicit playback controls (`Play`, `Resume`, `Pause`, `StopEmitting`, `StopAndClear`, `Restart`, `Emit`)
and orthogonal dimension/space/render properties. Existing scripts using `SpriteAnimator`, `Animator3D`, `ParticleSystem2D`,
`ParticleSystem3D`, and `AnimationStateMachine` remain source-compatible on migrated entities through compatibility facades.

## Action input and gameplay assets

In [Ember Pass](../Samples/EmberPass/README.zh-CN.md), `PlayerControls.tcinput` generates `TomCat.Generated.PlayerControls`. Add Player Input to the script owner and assign its asset, default map and player slot. Construct `controls = new PlayerControls(Entity)` on enable and dispose it on disable. This snippet belongs in the character's `Update()`. The game supplies `TryStartAttack()`.

```csharp
controls.Update();
var move = controls.Gameplay.Move.ReadValue();
var attack = controls.Gameplay.Attack;
if (attack.TryPeekBuffered(0.250, out var sample) && TryStartAttack())
    attack.Confirm(sample.Sequence);
```

Confirm the sequence only after starting or queuing the attack. For a single-frame edge use `WasPressedThisFrame()`. Keep the token from `controls.PushContext(controls.UI.MapId)` while a menu is open and dispose it to restore the previous map. `Input.GetKey()` remains available.

**Local multiplayer** — Pass `PlayerActions` with distinct slots to [PlayerInputManager](TomCat.Managed/PlayerInputManager.cs). Construction releases the default gamepad bindings on participating slots. Call `Poll()` before updating joined players. Button 7 joins by default. Disconnection reserves a seat until `Leave(slot)`. An unpaired `PairedGamepad` returns -1. Use `PairGamepad(device)` when several devices share a model identifier.

| Task | API and ownership |
| --- | --- |
| Navigate between regions | [RegionNetwork and RegionAgent](TomCat.Managed/RegionNavigation.cs) share portal topology. Each agent keeps its own route. Move the character only when `Steer` returns `Moving`. Supply a WorldPartition or a room provider through `IRegionStreaming` |
| Spawn a hit effect | Load `.tcvfx` with [ParticleEffect](TomCat.Managed/GameplaySimulation.cs). If `TrySpawnGpu` fails, call `Burst`, then `Advance` on fixed steps and render the `Alive` particles in game code |
| Sample terrain or select motion | Return null from the `PlacementRule.Generate` sampling callback to reject a candidate. `MotionDatabase.Match` returns the selected motion feature. Night Station feeds its speed to the Animator |

Desktop scripts use `QueryCapability` for extensions including `TomCat.PlayerActionsV1`, `TomCat.GameplayAssetsV1` and `TomCat.VfxV1`. See the [implementation and test record](../docs/INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md).

## Project input and generated manifest

Projects can maintain a standard `TomCat.Dependencies.csproj` beside their `.tcproj`
to restore managed NuGet packages and reference C# libraries. Runtime dependencies
are embedded in `Assembly-CSharp.dll` and loaded within each collectible domain,
including cooked Players. See the [dependency guide](../docs/CSHARP_DEPENDENCIES.md)
and [project template](Templates/TomCat.Dependencies.csproj) for setup and limitations.

The generated `Assembly-CSharp.csproj` references `TomCat.Managed` normally and
`TomCat.ScriptGenerator` as an analyzer, then supplies exactly one `ScriptAssets.json` as an
`AdditionalFiles` item:

```json
{
  "version": 1,
  "assets": {
    "Assets/Scripts/PlayerController.cs": 8172638172638
  }
}
```

The generator embeds a public `TomCat.Generated.ScriptManifest.Json` property. Manifest V1 records
the asset handle, full type name, execution order, disallow-multiple flag, lifecycle bit mask, and
serializable field metadata. Field IDs are deterministic, lower-case 128-bit hex strings derived
from the script asset handle and field identity.

The host accepts serialized fields as UTF-8 with this exact casing and shape:

```json
{
  "attachments": [
    {
      "attachmentId": 123,
      "fields": [
        {
          "fieldId": "14a71699a9c84a6c9e21872758c1a401",
          "name": "_moveForce",
          "type": "Float",
          "value": 12.0
        }
      ]
    }
  ]
}
```

The exact type tokens are `Bool`, `Int32`, `Int64`, `Float`, `Double`, `String`, `Vector2`,
`Vector3`, `Vector4`, `Color`, `Enum`, `Entity`, and `AssetRef`. Vectors and colors are numeric
arrays; Entity and AssetRef values are unsigned 64-bit JSON numbers; enums are signed 64-bit JSON
numbers. An unknown or type-mismatched field remains native-side orphan data and is not applied.

`AssetRef<T>` accepts the built-in markers `Texture2DAsset`, `ShaderAsset`, `AudioAsset`,
`FontAsset`, `MeshAsset`, `MaterialAsset`, `SceneAsset`, and `PrefabAsset`. Unsupported markers
produce compiler error `TCG010`. Both `IsValid` and Cook check the asset's actual type; marker
support describes asset identity and does not imply that a runtime loader exists for every type.

## Desktop native bootstrap contract

Initialize CoreCLR once with `TomCat.ScriptHost.runtimeconfig.json`, then use hostfxr's
`load_assembly_and_get_function_pointer` with:

```text
assembly path: TomCat.ScriptHost.dll
type name:     TomCat.ScriptHost.EntryPoint, TomCat.ScriptHost
method name:   GetManagedApi
delegate type: UNMANAGEDCALLERSONLY_METHOD
```

The entry point is exactly:

```csharp
[UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
public static int GetManagedApi(NativeApiV1* nativeApi, ManagedApiV1* managedApi)
```

All function pointers use Cdecl and return an `int32` status. Both tables begin with `uint32
Version; uint32 Size;`. Initialize the native input table with Version 1, at least its V1
table size, and every V1 callback; initialize the managed output table with Version 7 and
at least `sizeof(ManagedApiV1)`. Bootstrap validates the complete table before publishing it; a missing callback returns
unavailable (-8) without replacing an earlier valid binding.

### ManagedApiV1 layout (Managed ABI version 7)

The historical struct name is retained. Version 2 appended `ResolveDeferredCommandBatch`
to the stable version-1 prefix; version 3 appended `InvokeMethod` for persistent UI/event
callbacks. The current handshake requires version 7 even though the historical struct
name remains `ManagedApiV1`. After `Version` and `Size`, the function pointers are laid out
in this exact order:

```text
int CreateDomain(int32 domainKind, uint64* domainId)
int LoadProjectAssembly(uint64 domainId, NativeByteView* assembly, NativeByteView* pdb)
int ReadScriptMetadata(uint64 domainId, MetadataReceiver receiver, uint64 receiverToken)
int CreateSceneRuntime(uint64 domainId, uint64 sceneSessionId,
                       uint64 runtimeGeneration, uint64* sceneRuntimeId)
int InstantiateAll(uint64 sceneRuntimeId, NativeScriptAttachmentV1* items, uint32 count)
int ApplySerializedFields(uint64 sceneRuntimeId, NativeByteView* fieldsJson)
int InvokeCreateAll(uint64 sceneRuntimeId)
int SetEnabled(uint64 sceneRuntimeId, uint64 attachmentId, int32 enabled)
int UpdateAll(uint64 sceneRuntimeId, float deltaTime)
int FixedUpdateAll(uint64 sceneRuntimeId, float fixedDeltaTime)
int DispatchPhysicsEvents(uint64 sceneRuntimeId, NativePhysicsEventV1* events, uint32 count)
int DestroyAll(uint64 sceneRuntimeId)
int BeginUnloadDomain(uint64 domainId)
int PollUnload(uint64 domainId, int32* unloaded)
int DestroyAttachments(uint64 sceneRuntimeId, uint64* attachmentIds, uint32 count)
int InstantiateAttachments(uint64 sceneRuntimeId, NativeScriptAttachmentV1* items,
                           uint32 count, NativeByteView* fieldsJson)
int ResolveDeferredCommandBatch(uint64 sceneRuntimeId, int32 committed)
int InvokeMethod(uint64 sceneRuntimeId, uint64 attachmentId, NativeByteView* methodName)
int RootMotion(uint64 sceneRuntimeId, uint64 entityId, uint64 step, float* data, int* handled)
```

`ResolveDeferredCommandBatch` acknowledges the atomic native command batch after staged
validation and live replay. A zero value discards managed projected lifecycle state; one publishes
it after the native Scene commit succeeds.

`MetadataReceiver` is `int(NativeByteView* json, uint64 receiverToken)`. The token is opaque to
managed code and resolves only to a short-lived, thread-safe native receive context. Domain kinds are Metadata = 0 and
Play = 1. Status values are success = 0, invalid argument = -1, invalid state = -2, not found = -3,
version mismatch = -4, contained managed exception = -5, buffer too small = -6, wrong thread = -7,
and unavailable = -8.

`RootMotion` receives eight floats in order, translation XYZ, rotation quaternion XYZW and the step duration. The host writes whether a script handled the step to `handled`. Match the [callback table](TomCat.ScriptHost/ManagedApiV1.cs) and [entry point](TomCat.ScriptHost/EntryPoint.cs) when rebuilding native and managed integrations together.

### NativeApiV1 order

After `Version` and `Size`, the callback pointers are laid out in this exact order:

```text
Log, EmitDiagnostic, IsMainThread,
EntityIsAlive, EntityGetName, EntitySetName, EntityGetTag, EntitySetTag,
EntityGetLayer, EntitySetLayer, DestroyEntityDeferred,
HasComponent, AddComponentDeferred, RemoveComponentDeferred,
TransformGetPosition, TransformSetPosition,
TransformGetRotationEuler, TransformSetRotationEuler,
TransformGetScale, TransformSetScale, TransformGetWorldMatrix,
InputIsKeyHeld, InputWasKeyPressed, InputWasKeyReleased,
InputGetMousePosition, InputGetMouseDelta, InputGetModifiers,
RigidbodyGetLinearVelocity, RigidbodySetLinearVelocity,
RigidbodyApplyForce, RigidbodyApplyLinearImpulse,
PhysicsRaycast, PhysicsQueryAabb,
AssetIsValid, AssetGetType,
BehaviourGetEnabled, BehaviourSetEnabledDeferred, BehaviourRemoveDeferred,
SceneGetActiveHandle, SceneGetActiveBuildIndex,
SceneRequestLoadHandle, SceneRequestLoadIndex, SceneRequestReload,
PrefabInstantiateDeferred
```

### Deferred callback transactions

`NativeApiV2` is a size-detected envelope: its stable `NativeApiV1` prefix still
uses version 1, followed by `QueryCapability`. It discovers optional Input,
InputEvents, ApplicationPaths, Application, SaveData, Gameplay, Audio, AudioSpatial, RuntimeUI, Component,
ComponentString, ComponentSchema, Scene, DeferredCommands and DeferredCallbackTransactions
V1 tables. The exact capability names and validation are in
[`NativeBridge.cs`](TomCat.Managed/NativeBridge.cs) and
[`NativeBridge.Scenes.cs`](TomCat.Managed/NativeBridge.Scenes.cs); do not infer support merely
from the envelope's historical type name.

The current native host queries and supplies both
`TomCat.DeferredCommandsApiV1` and
`TomCat.DeferredCallbackTransactionsApiV1`. The latter has the exact Cdecl
layout below after `Version` and `Size`:

```text
int BeginCallback(NativeEntityHandleV1 context, uint64* token)
int CompleteCallback(uint64 token)
```

Every top-level lifecycle, update, physics, and display InputAction user callback
opens one transaction. Commands are visible to later reads in that callback,
validated against a staged Scene, and then committed together or discarded
together. `AbortBatch` marks the current transaction for rollback after a
contained user exception or a caught mutation validation failure. `CompleteCallback`
seals the command suffix, and native resolves sealed callbacks in FIFO order.
Native calls `ResolveDeferredCommandBatch` exactly once for every completed
callback, including an empty callback, so managed lifecycle projections stay
aligned with native state. The transaction covers operations routed through the
deferred command buffer: Entity creation/destruction and hierarchy state,
component and behaviour add/remove or enabled state, built-in and registered
component property setters, and Prefab instantiation. Immediate runtime controls
such as physics force/velocity, audio transport or mixer operations, and Animator
playback take effect synchronously and are outside `AbortBatch` rollback.

For a display InputAction multicast, each top-level subscriber owns a separate
transaction. Subscribers run in subscription order; a user exception aborts only
that subscriber, later subscribers still run, and the map is then disabled with one
diagnostic. Synchronous nested events such as Disable -> Canceled share the outer
subscriber transaction.

Nested lifecycle callbacks created by commit effects are appended to the same
non-recursive FIFO drain. A protocol error from Begin, Complete, or the managed
resolver is fatal to that Play Scene; native stops it instead of continuing with
an open transaction or a partially synchronized projection. Scene-wide phase
batching remains compatibility behavior for older hosts that do not publish the
callback transaction capability.

The authoritative field signatures and blittable layouts are in
`TomCat.Managed/InteropTypes.cs`; `ManagedApiV1` is in
`TomCat.ScriptHost/ManagedApiV1.cs`. After changing any interop struct, run
`dotnet run --project Managed/TomCat.Managed.Regression -- --write-interop-abi`.
It regenerates `TomCat/src/TomCat/Scripting/ManagedAbiLayout.generated.h`, whose
static_asserts fail the native build when `ScriptTypes.h` differs in size, offset or
field type, and `TomCat.WebHost/NativeCallSignatures.cs`, the wasm call shapes the
browser build needs. The managed regression fails while either file is stale.
`NativeByteView`/`NativeUtf8View` are a pointer followed by a
`uint64` byte length. `NativeEntityHandleV1` is `{ sceneSessionId, entityId, runtimeGeneration }`.
`NativeScriptAttachmentV1` is `{ Entity, attachmentId, scriptAsset, int32 enabled, int32 reserved }`.
`NativePhysicsEventV1` is `{ uint32 kind, uint32 reserved, Entity A, Entity B }`, where kinds 0..3
are collision enter, collision exit, trigger enter, and trigger exit.

Attachment IDs must be globally random, nonzero, and unique in a scene runtime. The managed ABI uses the
Attachment ID itself as `ScriptInstanceHandle.Value`; duplicate IDs are rejected. Native supplies
attachments in scene-entity order and then mount order. The host performs a stable sort by
`DefaultExecutionOrder`, using that input sequence as the tie-breaker, and destroys in reverse.
Prefab-created script attachments enter through `InstantiateAttachments` only after the current
managed callback returns. Their serialized fields are restored before the new batch receives
`Awake` and `OnEnable`; existing instances never receive those callbacks again.

## Scene and Prefab APIs

`SceneManager.LoadScene` and `LoadSceneAsync` accept an enabled build-scene asset or index
and `SceneLoadMode.Single` or `Additive`. `ReloadActiveScene` reloads with Single semantics.
An accepted request commits at the frame-end safe point; the return value reports acceptance,
not completion. Async loading reads bytes and verifies package digests on a worker while the
current world continues to update. Schema validation, resource preparation and activation remain
on the main thread and may still cause a long frame for large scenes.

Poll `LoadState`, `LoadProgress`, and `LastError` from a lifecycle callback. Set
`AllowSceneActivation = false` before a request to hold a prepared scene at `Ready` / 0.9;
restore it to `true` to permit activation. Successful activation reports `Completed` / 1.
`CancelPendingLoad` cancels a load before activation. Only one asynchronous load can be pending.

`LoadedScenes` returns the committed asset list. `SetActiveScene` selects the default owner
for newly created root entities. `UnloadScene` queues removal of one loaded asset's content;
the final loaded scene cannot be unloaded by itself. Additive scenes share one ECS, physics
world and script session; loading the same asset twice is rejected. Camera, input-focus and
audio-listener selection remains shared game logic.

`DontDestroyOnLoad(root)` preserves a root and its descendants, including their existing
managed instances and runtime state, across Single loads and unloads. `SetPersistent(root, false)`
returns that subtree to the active scene's ownership. Unloading a scene detaches surviving
cross-scene children before destroying their old parents, preserving their world transforms.
Global asset caches are not forcibly purged by scene unload. The new APIs use the optional
`TomCat.SceneApiV1` table, retaining the original Native V1 ABI. See the
[scene streaming workflow](../docs/SCENE_STREAMING.zh-CN.md) for lifecycle and failure details.

Scripts can serialize strongly typed `SceneAsset` and `PrefabAsset` fields. A behavior queues a
Prefab with `Instantiate(prefab, worldPosition, optionalParent)`. Runtime instances receive
fresh Scene UUIDs and AttachmentIDs; hierarchy, `DistanceJoint2D`, and C# `Entity` fields are
remapped before the batch becomes visible to managed lifecycle dispatch.
Editor authoring additionally supports linked instance updates, overrides, Apply/Revert,
nested Prefabs and variants; see the [Prefab workflow](../docs/PREFAB_WORKFLOW.zh-CN.md).

## Load and unload ownership

On desktop, `TomCat.ScriptHost` and `TomCat.Managed` stay in the default ALC. Each game project DLL/PDB is loaded
from bytes into a collectible ALC. The custom loader always resolves `TomCat.Managed` to the default
ALC copy, preserving `MonoBehaviour` type identity. `BeginUnloadDomain` stops dispatch, destroys
instances, clears reflection caches, calls `AssemblyLoadContext.Unload`, and retains only a weak
reference. Native must poll `PollUnload`; a domain that cannot unload must be reported and must not
be silently accumulated.

Browser project contexts are not collectible. Stop still destroys scene instances,
clears callbacks and cancels tracked work; installing a new compiled generation
requires recreating the browser module. See the [Web guide](../Web/README.md).

## Unity-style scripting (Managed API 7)

Derive from `MonoBehaviour` and declare `void Awake()`, `void Start()`,
`void Update()`, `void FixedUpdate()` and `void LateUpdate()` without `override`.
Read `Time.deltaTime` (the fixed timestep inside physics callbacks), `Time.time`,
`Time.fixedTime`, and `Time.frameCount`. Start runs once before the first enabled update.
Private/inherited messages are bound once per instance. Invalid message signatures report TCG011.
Common entry points include `gameObject`, `transform.position`, `enabled`,
`Input.GetKey/GetKeyDown/GetKeyUp`, `Debug.Log`, and lowercase vector components.
Euler angle aliases use degrees; existing RotationEuler properties use radians.
Serialized GameObject fields use scene entity references.

Recompile old script DLLs; replace TomCatBehaviour with MonoBehaviour, OnCreate
with Awake, and parameterized OnUpdate/OnFixedUpdate/OnLateUpdate with parameterless
Update/FixedUpdate/LateUpdate. See the Chinese guide for an example and scope.
This is not UnityEngine binary compatibility: inactive objects still receive Awake
on instantiation. Full `Quaternion` and `Math3D` math helpers are available (see the
3D gameplay APIs section below), and `GetComponent<T>()` / `TryGetComponent<T>()` /
`HasComponent<T>()` support both registered engine components and attached C# script
classes (`GetComponent<T>()` still throws when missing). See the time-scale
limitations below.
Iterator coroutines are available through StartCoroutine/StopCoroutine and the shared
Tasks scope, with immutable Yield.Frames/Seconds/Until/While/FixedStep instructions.
See the [coroutine guide](COROUTINES.zh-CN.md) for timing, cancellation and ownership rules.

Instance-owned `Tasks` provide `MainThread`, `NextFrame` and `NextFixedStep` waits,
cancellation and fault handling. Lifecycle messages must remain synchronous; launch
tracked asynchronous work with `Tasks.Run`, and explicitly await `Tasks.MainThread`
before accessing engine objects after background work. Removing a script, destroying
its object, stopping Play or a script fault cancels its tasks and coroutines; ordinary
disable does not. See [script task semantics](SCRIPT_TASKS.zh-CN.md).


## Automation, window and script convenience APIs

- `Input.SimulateKey(key, pressed)` / `SimulateKeyTap(key, holdFrames)` / `ReleaseSimulatedKeys()`: synthetic keyboard input that works without window focus, survives focus loss and is visible from the next frame.
- `Input.SimulateMousePosition(point)` / `SimulateMouseButton(button, pressed)` / `SimulateMouseClick(point, button, holdFrames)` / `ReleaseSimulatedMouse()`: synthetic mouse input with the same rules as the keyboard. The point uses `Input.MousePosition` coordinates; the synthetic cursor overrides the physical one until released, and runtime UI buttons respond even without window focus.
- `Camera.ScreenToWorldPoint(screen)` / `WorldToScreenPoint(world)`: map between `Input.MousePosition` coordinates and the world z = 0 plane using the projection the renderer draws with, so `PixelPerfectCamera2D` zoom and letterboxing are included. Do not derive click positions from `OrthographicSize`. `Application.ViewportWidth` / `ViewportHeight` report the render target size in pixels.
- `Camera.WorldToCanvasLocalPoint(world, rect)` / `TryWorldToCanvasLocalPoint`, `RectTransform.ScreenPointToLocalPoint(screen)` / `TryScreenPointToLocalPoint`: map a world or screen point into a UI rect's local space (canvas units from its pivot, y up), including canvas scaling and the game-view offset. To pin a child on the point, set the child's `AnchorMin` and `AnchorMax` to the parent's `Pivot` and assign the result to `AnchoredPosition`. `Camera.WorldSizeToCanvasSize(center, size, rect)` sizes a frame to cover a world extent such as a grid cell. The Try forms return false before the first runtime UI layout; rotation on the target rect is not applied.
- `Vector2` / `Vector3`: `Normalize()` (in place), `Normalize(v)`, `normalized`, `magnitude`, `sqrMagnitude`, `MoveTowards`, `ClampMagnitude`, `Angle`, `SqrDistance`, `LerpUnclamped`, `Min`, `Max`, `Reflect`; `Vector3.Cross` / `Project`; `Vector2.Perpendicular`.
- `EntityPool(create, onGet, onRelease, maxInactive)`: reuses entities instead of creating and destroying them. `Get(position)` reactivates a released entity or calls `create`; `Release(entity)` deactivates it; `Prewarm(count)`, `ReleaseAll()` and `Clear()` manage the set. Keep the pool on a behaviour; it must not outlive the scene.
- `SpriteBar.Create(owner, size, offset, fillColor, backgroundColor)`: a world-space bar of two tinted `BuiltInSprites.Square` sprites parented to `owner`. Set `Value` (0-1) or `SetValue(current, maximum)`; the fill shrinks toward the left edge. Cook ships the built-in Square with every scripted package.
- `Time.timeScale` (0-100, default 1) scales display-frame `Time.deltaTime`, `Time.time`, `Yield.Seconds` and particle stepping. `FixedUpdate`, physics and audio stay in real time; `Time.unscaledDeltaTime` ignores the scale. It resets to 1 when Play starts or stops.
- `ParticleSystem2D` is script-accessible: every authored property plus `Play(restart)`, `Stop(clear)`, `IsPlaying` and `ParticleCount`.
- `MaterialAssets.SetFloat/SetInt/SetBool/SetVector/SetColor/SetTexture(material, name, value)` and `ClearOverrides()`: runtime overrides of material parameters. A material is shared: every sprite that uses the handle changes together. Use separate materials, or `SpriteRenderer.Color` (the shader's vertex color), for per-sprite values. A parameter that already exists must keep its type. Overrides reset when Play starts or stops.
- Custom sprite materials: a `SpriteRenderer` whose material names a shader other than `BuiltinSprite2D` draws with that shader. The shader reads Renderer2D's quad vertex layout (`a_Position` at location 0, `a_Color` at 1, `a_TexCoord` at 2) and the `Camera` block at binding 0, samples the sprite as `u_MainTex` (declare it as the first sampler), receives material parameters as same-named uniforms and material textures at units 1 and up, and writes `o_Color` plus `o_EntityID` at location 1. Consecutive sprites with the same material and sprite texture share one draw call. Such sprites skip built-in 2D lighting.
- `Application.GetTestArgument(key)` / `HasTestArgument(key)`: read the Player's `--test-arg key=value` options.
- `Application.DisplayMode` / `TrySetDisplayMode(mode)`: switch between `Windowed`, `Borderless` and `ExclusiveFullscreen` at runtime; leaving fullscreen restores the windowed placement.
- `World.Find(name, tag, within)`, `World.FindAll(...)`, `World.FindWithTag(tag)`, `World.Find<T>(...)`, `World.FindAll<T>(...)`: find by name, gameplay tag and subtree; the generic forms return the component. They scan the scene, so cache results in `Start`.
- `GetComponent<T>()` / `TryGetComponent<T>` / `HasComponent<T>()` accept other C# script classes: `GetComponent<Enemy>()` returns the script instance on the same entity (subclasses match; disabled and faulted attachments stay visible, matching Unity). `World.Find<T>` / `FindAll<T>` / `Query<T>` accept script classes too. `AddComponent<T>` / `RemoveComponent<T>` reject script classes — attach in the Inspector, remove with `RemoveFromEntity()`.
- `ScriptTasks.StartDetached(routine)` / `MonoBehaviour.StartDetachedCoroutine(routine)`: start a coroutine owned by this script from another script's callback. The first step runs at this script's next task dispatch, as this script.
- `Vector2`/`Vector3`: `/`, scalar-left `*`, component-wise `*` and `/`, unary `-`, `==`/`!=`, `Length`, `Normalized`, `Dot`, `Distance`, `Lerp`.
- A serialized field of delegate type reports `TCG012`. For callbacks a designer wires in the editor, declare `public SerializableEvent OnDie = new();` (see the next section); for code-side subscriptions use `event`, and add `[NonSerialized]` or make the field non-public when you do not want it saved; `TCG008` now lists every supported field type.

### Serializable events (SerializableEvent)

The intended fix for TCG012. Declare a public field:

```csharp
public class Enemy : MonoBehaviour
{
    public TomCat.SerializableEvent OnDie = new();

    void Die()
    {
        OnDie.Invoke();   // no-op when unwired; safe outside Play
    }
}
```

- The Inspector shows the field as a listener list: target entity + target script
  attachment + any parameterless `public void` method of the target script + an
  Enabled toggle, mirroring `UIButton.OnClick`.
- Listeners persist with the scene/prefab (prefab targets remap by LocalID); they
  bind from the saved payload at Play start, and a listener whose target or method
  is missing is skipped with a warning instead of throwing.
- `ListenerCount` reports the authored listener count. Use a plain C# `event` for
  runtime code-side subscriptions; the two do not interact. Parameterized methods
  are not supported in v1 — store the data on the target script and trigger it.


### Property tweens (Tween)

Attribute animation advanced per displayed frame with `Time.deltaTime`; no manual
lerp code for UI motion, doors, hit flashes or camera shake.

```csharp
transform.DOMove(new Vector3(5, 0, 0), 0.5f).SetEase(Ease.OutQuad).OnComplete(Open);
camera.DOShakePosition(0.4f, 0.3f);                      // camera shake
GetComponent<SpriteRenderer>().DOColor(Color.red, 0.2f); // hit flash
Tween.To(() => fill, v => fill = v, 1f, 0.5f);          // any float property
Sequence.Create().Append(a).AppendCallback(Foo).Append(b).Play(); // queue
```

- `Ease` covers Linear plus Quad/Cubic/Quart/Quint in In/Out/InOut and `OutBack`;
  the default is `Ease.OutQuad`. Chain `SetEase/SetDelay/SetLoops/OnComplete`.
- `SetLoops(1)` (the default) plays once; `<= 0` loops until killed; `> 1` repeats
  that many times. `Kill()` aborts, `Complete()` jumps to the end value and fires the
  callback, `IsAlive` reports liveness.
- Tweens tick inside the script frame update in lifecycle context; they end
  automatically when their owner entity dies or Play stops, and later writes to dead
  objects are skipped. `Sequence.Play()` returns its driver tween.


### State-object machines (StateMachine)

Character AI and gameplay state switching without enum-plus-switch. States are
objects with lifecycle hooks; one entity can run several machines side by side.

```csharp
private readonly StateMachine _fsm = new("ai");

void Awake()
{
    _fsm.AddState("patrol", onEnter: () => { }, onUpdate: dt => { /* waypoints */ });
    _fsm.AddState(new ChaseState());                        // FsmState subclass
    _fsm.AddTransition("patrol", "chase", () => _health < 5f);
    _fsm.SetInitialState("patrol");
}

void Update() => _fsm.Update(Time.deltaTime);               // guards poll after this
void FixedUpdate() => _fsm.FixedUpdate(Time.fixedDeltaTime);
```

- `FsmState` subclasses implement `Enter/Update/FixedUpdate/Exit` and request
  transitions with `Change(name)`; delegate states cover the quick cases.
- `AddTransition(from, to, guard)` polls after each Update in registration
  order; `RequestChange` switches immediately, and requests made from inside a
  lifecycle callback apply after that switch completes (no re-entry).
- Debug surface: `CurrentName`, `PreviousName`, `TimeInState`, `TicksInState`,
  bounded `History`, `ToString()` and `LogTransitions`; `Reset()` restarts from
  the initial state and `Stop()` freezes the machine.

### 3D gameplay, physics, animation, VFX and material APIs

- **3D math & transforms**: `Quaternion` (`Euler`, `FromEulerRadians`, `ToEulerRadians`, `AngleAxis`, `LookRotation`, `FromToRotation`, `Slerp`, `Inverse`), `Math3D`, and `Transform` helpers (`Forward`/`Right`/`Up`, `LookAt`, `Rotate`, `Translate`, `TransformPoint`, `InverseTransformPoint`, `TransformDirection`, `InverseTransformDirection`).
- **Jolt Physics 3D**: `Physics3D` (`Raycast`, `SphereCast`, `BoxCast`, `CapsuleCast`, `OverlapSphere`, `OverlapBox`, `CheckSphere`, `CheckBox`, layer masks), `Rigidbody3D`, Box/Sphere/Capsule/Mesh colliders, `CharacterController3D`, and deferred 3D collision/trigger callbacks.
- **3D skeletal animation**: `SkinnedMesh`, `Animator3D` (`Play`, `CrossFade`, `OnFrame`, `SetLayerClip`, `ClearLayer`, `SetBoneRotationOverride`, `AimBoneAt`, `ClearBoneOverrides`), `AnimationStateMachine`, and `BoneAttachment` sockets.
- **Runtime 3D materials & VFX**: `MeshRenderer.MaterialInstance(slot)` / `SkinnedMesh.MaterialInstance(slot)` (`MaterialInstance3D`: `BaseColor`, `Metallic`, `Roughness`, `AO`, `Emission`, `NormalScale`, `AlphaCutoff`, `RenderMode`, `ShadingModel`, `ToonSteps`, `RimColor`, `RimPower`, `DoubleSided`, `Additive`, `SetTexture`), plus `ParticleSystem3D`, `TrailRenderer3D`, and `LineRenderer`.
- **Authoring & validation helpers**: `[SceneReference]` for compile/cook-checked entity/script references, `AnimationCurve`, `LayerMask`, and `ScriptableObject`.

[Console recording (2026-09-20)](../docs/portfolio/2026-09-20/03-console-search.gif) shows compilation-log search and message details.
