# TomCat 托管脚本 V1

[English](README.md) | 简体中文 · 核对日期：2026-12-26 · [文档索引](../docs/README.md)

V1 表示脚本功能范围，不代表所有协议版本相同：当前 Native ABI 为 v1、Managed ABI 为 v7，
ScriptManifest 为 v1。桌面托管使用 .NET 10；Windows 打包 Editor 自带固定私有 SDK，生成的工程文件只用于 IDE/依赖交换，脚本源码集合和输出布局仍由引擎控制。
实验性 Web 目标使用 .NET `browser-wasm`，支持浏览器内 C# 编译与执行；独立构建及模块生命周期见[Web 指南](../Web/README.zh-CN.md)。

Linux CoreCLR 宿主与项目编译已进入 `main`。Linux 源码构建通过 `DOTNET_ROOT_X64`、`DOTNET_ROOT` 或 PATH 查找 .NET 10 SDK；导出的 Linux Player 使用私有运行时，无需 SDK。显式指定的私有运行时缺失时会报错，不回退到全局安装。Linux 回归覆盖元数据、失败构建保留 last-good、导出后 C# 生命周期和原生 Entity 调用，见 [Linux 指南及测试证据](../docs/LINUX.zh-CN.md)。完整 Linux Editor 发行包及外部 IDE 集成仍需独立适配。

## 模块与构建

本目录包含可独立构建的 .NET 10 脚本系统：

- `TomCat.Managed`：面向用户的 `using TomCat;` API，以及可直接跨原生边界传递的 ABI 数据定义。
- `TomCat.ScriptHost`：常驻默认 ALC（程序集加载上下文）的宿主，负责可回收项目域、实例生命周期、字段恢复、故障隔离和原生导出。
- `TomCat.ScriptGenerator`：编译期脚本识别、诊断和嵌入清单生成器，引用 .NET SDK 自带 Roslyn，无 NuGet 依赖。
- `TomCat.Managed.Regression`：不依赖测试框架的可执行回归套件。
- `TomCat.WebHost`：浏览器宿主与 Roslyn 编译器，通过 `Scripts/Build-WebManaged.ps1` 单独构建，不包含在桌面 solution 中。

从仓库根目录使用 .NET 10 SDK 构建和测试：

```powershell
dotnet build Managed/TomCat.Managed.slnx -c Release
dotnet run --project Managed/TomCat.Managed.Regression/TomCat.Managed.Regression.csproj -c Release
```

`TomCat.ScriptHost.runtimeconfig.json`、`TomCat.ScriptHost.dll` 与 `TomCat.Managed.dll`
输出到 `Managed/TomCat.ScriptHost/bin/<Configuration>/net10.0/`。

2026-10-16 主线集成已通过 Managed Release 套件、原生集成回归及 OpenGL / Vulkan C# Player 冒烟。
Vulkan Player 的真实脚本以预期测试退出码 73 完成；Web 构建和浏览器生命周期冒烟也已通过。
范围与日志见[集成记录](../docs/RHI_VULKAN.zh-CN.md#主线集成2026-10-16)。
完整回归入口见[根构建指南](../README.zh-CN.md#构建)；与其他构建串行执行，避免替换托管测试或编译器输入。

## 编辑器检查、诊断与运行时 UI

在 Project 中选中 `.cs` 资源，主 Inspector 可查看源文件、程序集/脚本类型及已编译的
可序列化字段元数据；修改实体上的字段值仍通过挂载的 C# 组件进行。
资源检查器尚未提供 Unity 式脚本资产默认引用赋值界面。

Console 支持消息搜索、严重级别过滤、重复折叠和选中详情；编译成功诊断码为 `TCSP1000`。
外部 IDE 断点附加、Release portable PDB 与符号排查见[调试指南](../docs/DEBUGGING_AND_PROFILING.md)。
Profiler 的 **C# Debugger** 视图给出进程信息与流程，编辑器没有内置托管单步调试器。

运行时 UI API 包括 [RuntimeUI.cs](TomCat.Managed/RuntimeUI.cs) 和
[生成的组件代理](TomCat.Managed/ComponentProxy.Generated.cs)中的 `UISlider`、`UIScrollView`、
`UIInputField`、`UITheme`、`UILocalization`、`UILocalizedText`。
控件行为、主题继承、语言回退及 IME 提交边界见[运行时 UI 指南](../docs/RUNTIME_UI_PRODUCT.zh-CN.md)。

统一动画与粒子 API 位于 [UnifiedAnimationAndParticles.cs](TomCat.Managed/UnifiedAnimationAndParticles.cs)
（`Animator` 与 `ParticleSystem`），通过版本化能力 `TomCat.UnifiedAnimationParticleApiV1` 暴露，不破坏既有 V1 ABI 表。
`Animator` 提供统一状态机/参数/播放控制，骨骼专属接口（`CrossFade`、`SetLayerClip`、`SetBoneRotationOverride`、`AimBoneAt`、`OnFrame`）在 `Sprite` 绑定上显式抛出 `NotSupportedException`。
`ParticleSystem` 提供显式播放语义（`Play`、`Resume`、`Pause`、`StopEmitting`、`StopAndClear`、`Restart`、`Emit`）与正交维度/空间/渲染配置。
旧脚本中的 `SpriteAnimator`、`Animator3D`、`ParticleSystem2D`、`ParticleSystem3D` 与 `AnimationStateMachine` 在迁移后的实体上继续通过兼容门面保持源码兼容。

## 动作输入和玩法资产

在 [Ember Pass](../Samples/EmberPass/README.zh-CN.md) 中，`PlayerControls.tcinput` 生成 `TomCat.Generated.PlayerControls`。把 Player Input 挂到脚本所属实体，设置动作资产、默认动作表和玩家槽。启用时创建 `controls = new PlayerControls(Entity)`，禁用时释放。以下片段放在角色的 `Update()` 内，`TryStartAttack()` 由游戏实现。

```csharp
controls.Update();
var move = controls.Gameplay.Move.ReadValue();
var attack = controls.Gameplay.Attack;
if (attack.TryPeekBuffered(0.250, out var sample) && TryStartAttack())
    attack.Confirm(sample.Sequence);
```

只有成功起手或排入连招后才确认序号。只关心当前帧按下沿时用 `WasPressedThisFrame()`。菜单打开时保存 `controls.PushContext(controls.UI.MapId)` 返回的令牌，关闭时释放，恢复上一层动作表。旧版 `Input.GetKey()` 仍然可用。

**本地多人**　把不同槽位的 `PlayerActions` 传给 [PlayerInputManager](TomCat.Managed/PlayerInputManager.cs)。构造时会解除参与槽位的默认手柄绑定。每帧先调用 `Poll()`，再更新已加入的玩家。默认加入键为 7。断线保留座位，`Leave(slot)` 释放座位。`PairedGamepad` 未配对时为 -1。同型号设备有歧义时使用 `PairGamepad(device)` 显式指定。

| 任务 | 接口与生命周期 |
| --- | --- |
| 跨区寻路 | [RegionNetwork 和 RegionAgent](TomCat.Managed/RegionNavigation.cs) 共享通道拓扑。每名角色分别维护路线，只有 `Steer` 返回 `Moving` 时驱动角色。`IRegionStreaming` 可接入 WorldPartition 或重复房间实例 |
| 命中特效 | [ParticleEffect](TomCat.Managed/GameplaySimulation.cs) 加载 `.tcvfx`。`TrySpawnGpu` 返回 false 时可调用 `Burst`，按固定步 `Advance`，由游戏显示 `Alive` 范围内的粒子 |
| 地形与动画 | `PlacementRule.Generate` 接收采样函数，返回空值会排除候选点。`MotionDatabase.Match` 返回选中的动作特征，样例将速度写入 Animator |

桌面脚本通过 `QueryCapability` 获取 `TomCat.PlayerActionsV1`、`TomCat.GameplayAssetsV1` 和 `TomCat.VfxV1` 等接口。详见[实施与验证记录](../docs/INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md)。

## 项目输入与生成清单

项目可通过根目录的标准 `TomCat.Dependencies.csproj` 还原纯托管 NuGet 包并引用 C# 库。
依赖随脚本程序集封装并在各自脚本域中加载，Cook / Player 使用同一份依赖。
用法与限制见[依赖指南](../docs/CSHARP_DEPENDENCIES.md)和[项目模板](Templates/TomCat.Dependencies.csproj)。

生成的 `Assembly-CSharp.csproj` 正常引用 `TomCat.Managed`，把 `TomCat.ScriptGenerator`
作为分析器，并且只提供一份 `ScriptAssets.json` 作为 `AdditionalFiles`：

```json
{
  "version": 1,
  "assets": {
    "Assets/Scripts/PlayerController.cs": 8172638172638
  }
}
```

生成器嵌入公开属性 `TomCat.Generated.ScriptManifest.Json`。Manifest V1 记录资产 Handle、
完整类型名、执行顺序、禁止多实例标记、生命周期位掩码及可序列化字段元数据。
字段 ID 由脚本资产 Handle 与字段身份确定性生成，格式为小写 128 位十六进制字符串。

宿主接收 UTF-8 序列化字段，结构与大小写必须如下：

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

类型 token 必须为 `Bool`、`Int32`、`Int64`、`Float`、`Double`、`String`、`Vector2`、
`Vector3`、`Vector4`、`Color`、`Enum`、`Entity` 或 `AssetRef`。
向量与颜色使用数值数组；Entity 与 AssetRef 为无符号 64 位 JSON 数值，枚举为有符号 64 位 JSON 数值。
未知或类型不匹配的字段保留为原生端孤立数据，不应用到实例。

`AssetRef<T>` 接受内置标记 `Texture2DAsset`、`ShaderAsset`、`AudioAsset`、`FontAsset`、
`MeshAsset`、`MaterialAsset`、`SceneAsset` 与 `PrefabAsset`；其他标记产生编译错误 `TCG010`。
`IsValid` 和 Cook 均检查真实资产类型。标记可用只表示支持该资产身份，不代表每种类型已有运行时加载器。

## 桌面原生启动约定

用 `TomCat.ScriptHost.runtimeconfig.json` 初始化一次 CoreCLR，再调用 hostfxr 的
`load_assembly_and_get_function_pointer`，参数为：

```text
assembly path: TomCat.ScriptHost.dll
type name:     TomCat.ScriptHost.EntryPoint, TomCat.ScriptHost
method name:   GetManagedApi
delegate type: UNMANAGEDCALLERSONLY_METHOD
```

入口签名：

```csharp
[UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
public static int GetManagedApi(NativeApiV1* nativeApi, ManagedApiV1* managedApi)
```

所有函数指针使用 Cdecl，并返回 `int32` 状态码。两张表都以 `uint32 Version; uint32 Size;`
开头。原生输入表必须传入版本 1、不小于 V1 的表大小和全部 V1 回调；
托管输出表需预先填入版本 7 和不小于 `sizeof(ManagedApiV1)` 的大小。
启动时先完整校验，再发布绑定；缺少回调返回 unavailable（-8），不会覆盖先前有效绑定。

### ManagedApiV1 布局（Managed ABI v7）

类型沿用历史名称。v2 在稳定的 v1 前缀后追加 `ResolveDeferredCommandBatch`，
v3 再追加供持久 UI/事件回调使用的 `InvokeMethod`。当前握手要求版本 7，结构体仍沿用
`ManagedApiV1` 名称。`Version` 和 `Size` 后严格依次为：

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

`ResolveDeferredCommandBatch` 在原生命令批次完成暂存校验和实际重放后确认结果。
传 0 丢弃托管侧预计的生命周期状态；传 1 在原生 Scene 提交成功后发布该状态。

`MetadataReceiver` 为 `int(NativeByteView* json, uint64 receiverToken)`。
token 对托管代码不透明，只解析为生命周期短且线程安全的原生接收上下文。
域类型为 Metadata = 0、Play = 1。

| 状态码 | 含义 |
| --- | --- |
| 0 | 成功 |
| -1 | 参数无效 |
| -2 | 状态无效 |
| -3 | 未找到 |
| -4 | 版本不匹配 |
| -5 | 已隔离的托管异常 |
| -6 | 缓冲区太小 |
| -7 | 线程错误 |
| -8 | 功能不可用 |

`RootMotion` 接收八个浮点数，依次为位移 XYZ、旋转四元数 XYZW 和步长时间。宿主通过 `handled` 返回脚本是否处理了该步。编写原生集成时对照[回调表](TomCat.ScriptHost/ManagedApiV1.cs)和[入口实现](TomCat.ScriptHost/EntryPoint.cs)，同时更新原生与托管程序集。

### NativeApiV1 顺序与扩展能力

`Version` 和 `Size` 后的回调顺序必须为：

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

`NativeApiV2` 是根据大小检测的扩展封装，稳定的 `NativeApiV1` 前缀仍用版本 1，
后接 `QueryCapability`。可选 V1 能力表覆盖 Input、InputEvents、ApplicationPaths、Application、SaveData、Gameplay、
Audio、AudioSpatial、RuntimeUI、Component、ComponentString、ComponentSchema、Scene、DeferredCommands
和 DeferredCallbackTransactions。确切名称与校验规则见
[NativeBridge.cs](TomCat.Managed/NativeBridge.cs) 与
[NativeBridge.Scenes.cs](TomCat.Managed/NativeBridge.Scenes.cs)，不能仅从历史结构体名称推断能力。

### 延迟回调事务

当前原生宿主提供 `TomCat.DeferredCommandsApiV1` 与
`TomCat.DeferredCallbackTransactionsApiV1`。后者在 `Version` 和 `Size` 后的 Cdecl 布局为：

```text
int BeginCallback(NativeEntityHandleV1 context, uint64* token)
int CompleteCallback(uint64 token)
```

每个顶层生命周期、更新、物理和显示帧 InputAction 用户回调各开启一个事务。
命令对同一回调后续读取可见，在临时场景中校验后整体提交或整体丢弃。
用户异常被隔离或变更校验失败被捕获后，`AbortBatch` 将当前事务标记为回滚。
`CompleteCallback` 封存本次命令后缀，原生按 FIFO 顺序处理。
每个已完成的回调（包括空回调）都恰好调用一次 `ResolveDeferredCommandBatch`，
保持托管预计状态与原生状态一致。

事务覆盖延迟命令缓冲区中的实体创建/销毁和层级状态、组件与行为的增删/启用状态、
内置及注册组件的属性设置、Prefab 实例化。物理力/速度、音频播放或混音、Animator 播放等
即时运行控制同步生效，不受 `AbortBatch` 回滚。

显示帧 InputAction 多播中的每个顶层订阅者分别拥有事务，按订阅顺序执行。
一个用户异常只中止当前订阅者，后续订阅者仍执行，之后禁用该 Map 并发出一条诊断。
Disable → Canceled 等同步嵌套事件共用外层订阅者事务。

提交引发的嵌套生命周期回调追加到同一非递归 FIFO 队列。
Begin、Complete 或托管确认发生协议错误会终止当前 Play Scene，避免带着未闭合事务或
部分同步状态继续运行。不提供回调事务能力的旧宿主仍使用场景阶段级批处理兼容行为。

### 数据布局与实例顺序

权威字段签名和可直接跨边界传递的布局位于
[InteropTypes.cs](TomCat.Managed/InteropTypes.cs)，Managed 表位于
[ManagedApiV1.cs](TomCat.ScriptHost/ManagedApiV1.cs)。
修改任何互操作结构体后，运行
`dotnet run --project Managed/TomCat.Managed.Regression -- --write-interop-abi`。
它会重新生成两个文件：`TomCat/src/TomCat/Scripting/ManagedAbiLayout.generated.h`，其中的
static_assert 会在 `ScriptTypes.h` 的大小、偏移或字段类型与 C# 不一致时让原生构建失败；
以及 `TomCat.WebHost/NativeCallSignatures.cs`，即浏览器构建所需的 wasm 调用签名。
任一文件过期时，托管回归测试都会失败。

- `NativeByteView` / `NativeUtf8View`：指针后接 `uint64` 字节长度。
- `NativeEntityHandleV1`：`{ sceneSessionId, entityId, runtimeGeneration }`。
- `NativeScriptAttachmentV1`：`{ Entity, attachmentId, scriptAsset, int32 enabled, int32 reserved }`。
- `NativePhysicsEventV1`：`{ uint32 kind, uint32 reserved, Entity A, Entity B }`；kind 0–3 分别为碰撞进入、碰撞退出、触发进入、触发退出。

Attachment ID 必须随机生成、非零，并在场景运行时中唯一；ABI 直接将它作为
`ScriptInstanceHandle.Value`，重复值会被拒绝。原生先按场景实体顺序、再按挂载顺序提供附件。
宿主按 `DefaultExecutionOrder` 稳定排序，相同值保持输入顺序，销毁时逆序执行。

Prefab 创建的脚本附件只在当前托管回调返回后通过 `InstantiateAttachments` 接入。
新批次先恢复序列化字段，再调用 `Awake` 与 `OnEnable`；已有实例不会重复接收这些回调。

## 场景与 Prefab API

`SceneManager.LoadScene` 和 `LoadSceneAsync` 接受已启用构建场景的资产或索引，
模式可选 `SceneLoadMode.Single` 或 `Additive`。`ReloadActiveScene` 按 Single 语义重新加载。
返回 `true` 表示请求已接受，实际提交在帧末安全点进行。异步加载在工作线程读取字节和验证包摘要，
当前世界继续更新；模式校验、资源准备及激活仍在主线程，大场景的这一阶段仍可能产生长帧。

在生命周期回调中读取 `LoadState`、`LoadProgress` 与 `LastError`。请求前设置
`AllowSceneActivation = false`，可把已准备场景停留在 `Ready` / 0.9；恢复为 `true` 后允许激活。
成功提交后状态为 `Completed`、进度为 1。`CancelPendingLoad` 取消尚未激活的加载，
同一时间只允许一个异步加载请求处于待完成状态。

`LoadedScenes` 返回已提交的场景资产列表；`SetActiveScene` 选择新建根实体的默认归属。
`UnloadScene` 排队清理一个已加载资产的内容，不能单独卸载最后一个场景。
叠加场景共享 ECS、物理世界和脚本会话，同一资产不能重复叠加。
相机、输入焦点和音频监听器仍由共享世界中的游戏逻辑选择。

`DontDestroyOnLoad(root)` 让根对象和子树跨 Single 加载及卸载保留原实体、托管实例与运行时状态。
`SetPersistent(root, false)` 将子树重新归属活动场景。
卸载父对象所属场景时，属于其他场景的存活子对象会先脱离父级，并保留世界变换。
场景卸载不会强制清空全局资产缓存。新接口通过可选的 `TomCat.SceneApiV1` 能力表提供，
保持原 Native V1 ABI。完整用法与失败语义见[场景流式加载工作流](../docs/SCENE_STREAMING.zh-CN.md)。

脚本可序列化强类型 `SceneAsset` 与 `PrefabAsset` 字段。
行为通过 `Instantiate(prefab, worldPosition, optionalParent)` 排队实例化 Prefab。
运行时实例获得新的 Scene UUID 与 AttachmentID；在托管生命周期派发可见前，完成层级、
`DistanceJoint2D` 和 C# `Entity` 字段的引用重映射。
编辑器创作还支持关联实例更新、覆盖、Apply/Revert、嵌套与变体，见
[Prefab 工作流](../docs/PREFAB_WORKFLOW.zh-CN.md)。

## 加载与卸载所有权

桌面端的 `TomCat.ScriptHost` 和 `TomCat.Managed` 常驻默认 ALC。
每个项目 DLL/PDB 从字节载入可回收 ALC；自定义加载器始终把 `TomCat.Managed` 解析到默认
ALC 中的副本，以保持 `MonoBehaviour` 的类型身份。

`BeginUnloadDomain` 停止派发、销毁实例、清理反射缓存，调用 `AssemblyLoadContext.Unload`，
仅保留弱引用。原生必须轮询 `PollUnload`；不能卸载的域必须报告，不能静默累积。

浏览器中的项目加载上下文不可回收。Stop 仍销毁场景实例、清理回调并取消已跟踪工作；
安装新一代编译产物需要重建浏览器模块，见[Web 指南](../Web/README.zh-CN.md)。

## Unity 风格脚本（Managed API 7）

```csharp
using TomCat;
public sealed class Player : MonoBehaviour
{
    public float MoveSpeed = 3.5f;
    void Update()
    {
        if (Input.GetKey(KeyCode.D))
            transform.position += Vector3.right * MoveSpeed * Time.deltaTime;
    }
}
```

生命周期使用 `Awake()`、`OnEnable()`、`Start()`、`Update()`、`FixedUpdate()`、
`LateUpdate()`、`OnDisable()`、`OnDestroy()`，不写 `override`，帧回调不带参数。
支持私有方法及基类消息；消息委托在实例绑定时缓存。`Start` 在首次启用更新前执行一次，
禁用后再启用不会重复执行。同一批对象先运行所有待执行的 Start，再运行更新。
`Time.deltaTime` 在固定步及物理事件期间返回固定步长，离开固定步恢复渲染帧步长。

常用入口包括 `gameObject`、`transform`、`enabled`、`isActiveAndEnabled`、
`gameObject.SetActive`、`name`、`tag`、`CompareTag`、`Debug.Log/LogWarning/LogError`、
`Input.GetKey/GetKeyDown/GetKeyUp`、向量小写分量和方向常量。
`transform.eulerAngles/localEulerAngles` 使用角度；底层 `RotationEuler` 保持弧度。
`GameObject` 字段可在 Inspector 中序列化为场景对象引用。

迁移：`TomCatBehaviour` 改为 `MonoBehaviour`，`OnCreate` 改为 `Awake`，
`OnUpdate(float dt)` 改为 `Update()` 并读取 `Time.deltaTime`；固定帧和 LateUpdate 同理。
旧脚本 DLL 必须重编译。错误的生命周期签名会产生 TCG011 编译诊断。

这是常用脚本写法对齐，不是 UnityEngine 二进制兼容层。现有 PascalCase 数据 API 仍可使用。
当前仍在实例创建时对未激活对象执行 Awake；完整 `Quaternion` / `Math3D` 数学 API 以及面向 C# 脚本类的
`GetComponent<T>()` / `TryGetComponent<T>()` / `HasComponent<T>()` 均已支持（缺失组件时 `GetComponent` 仍抛出异常）。时间缩放的范围与限制见下文。
迭代器协程使用 `StartCoroutine` / `StopCoroutine` 和共享的 `Tasks` 作用域，支持不可变的
`Yield.Frames` / `Seconds` / `Until` / `While` / `FixedStep` 等待指令，见[TomCat 协程](COROUTINES.zh-CN.md)。

实例级 `Tasks` 提供 `MainThread`、`NextFrame`、`NextFixedStep` 等待及取消、异常处理。
生命周期消息必须保持同步，通过 `Tasks.Run` 启动受跟踪异步工作；后台工作结束后，
访问引擎对象前显式等待 `Tasks.MainThread`。脚本移除、对象销毁、停止 Play 或脚本故障会取消任务与协程，
普通禁用不会取消。完整语义见[脚本任务说明](SCRIPT_TASKS.zh-CN.md)。


## 自动化、窗口与脚本便利 API

- `Input.SimulateKey(key, pressed)` / `SimulateKeyTap(key, holdFrames)` / `ReleaseSimulatedKeys()`：合成键盘输入，不依赖窗口焦点，失焦也不会被释放，下一帧可见。
- `Input.SimulateMousePosition(point)` / `SimulateMouseButton(button, pressed)` / `SimulateMouseClick(point, button, holdFrames)` / `ReleaseSimulatedMouse()`：合成鼠标输入，规则与键盘相同。坐标与 `Input.MousePosition` 一致；释放前合成光标覆盖物理光标，运行时 UI 按钮在窗口无焦点时也会响应。
- `Camera.ScreenToWorldPoint(screen)` / `WorldToScreenPoint(world)`：在 `Input.MousePosition` 坐标与世界 z = 0 平面之间换算，使用渲染器实际绘制的投影，已包含 `PixelPerfectCamera2D` 的缩放与黑边。不要用 `OrthographicSize` 推算点击位置。`Application.ViewportWidth` / `ViewportHeight` 返回渲染目标的像素尺寸。
- `Camera.WorldToCanvasLocalPoint(world, rect)` / `TryWorldToCanvasLocalPoint`、`RectTransform.ScreenPointToLocalPoint(screen)` / `TryScreenPointToLocalPoint`：把世界点或屏幕点换算到 UI 矩形的本地空间（以其 pivot 为原点的 Canvas 单位，y 向上），已包含 Canvas 缩放与游戏视图偏移。要让子节点贴在该点上，把子节点的 `AnchorMin`、`AnchorMax` 设为父节点的 `Pivot`，再把结果赋给 `AnchoredPosition`。`Camera.WorldSizeToCanvasSize(center, size, rect)` 求覆盖一段世界尺寸（如一个网格单元）所需的 UI 尺寸。首次运行时 UI 布局之前 Try 版本返回 false；不处理目标矩形自身的旋转。
- `Vector2` / `Vector3`：`Normalize()`（原地）、`Normalize(v)`、`normalized`、`magnitude`、`sqrMagnitude`、`MoveTowards`、`ClampMagnitude`、`Angle`、`SqrDistance`、`LerpUnclamped`、`Min`、`Max`、`Reflect`；`Vector3.Cross` / `Project`；`Vector2.Perpendicular`。
- `EntityPool(create, onGet, onRelease, maxInactive)`：复用实体，代替频繁创建与销毁。`Get(position)` 重新激活一个已回收的实体，没有时调用 `create`；`Release(entity)` 将其停用回收；另有 `Prewarm(count)`、`ReleaseAll()`、`Clear()`。对象池应挂在某个行为脚本上，不能比场景活得久。
- `SpriteBar.Create(owner, size, offset, fillColor, backgroundColor)`：挂在 `owner` 下的世界空间进度条，由两个着色的 `BuiltInSprites.Square` 精灵组成。设置 `Value`（0-1）或 `SetValue(current, maximum)`，填充部分向左缩短。Cook 会为所有带脚本的包附带内置 Square。
- `Time.timeScale`（0-100，默认 1）缩放显示帧的 `Time.deltaTime`、`Time.time`、`Yield.Seconds` 和粒子步进；`FixedUpdate`、物理与音频保持真实时间，`Time.unscaledDeltaTime` 不受影响。Play 开始或停止时重置为 1。
- `ParticleSystem2D` 可在脚本中访问：全部编辑属性，以及 `Play(restart)`、`Stop(clear)`、`IsPlaying`、`ParticleCount`。
- `MaterialAssets.SetFloat/SetInt/SetBool/SetVector/SetColor/SetTexture(material, name, value)` 与 `ClearOverrides()`：运行时覆盖材质参数。材质是共享的：使用同一句柄的所有精灵一起变化。需要逐精灵的值时使用不同材质，或用 `SpriteRenderer.Color`（即 shader 的顶点色）。已有参数不能改类型。Play 开始或停止时清除覆盖。
- 自定义精灵材质：材质的 shader 不是 `BuiltinSprite2D` 时，`SpriteRenderer` 改用该 shader 绘制。shader 读取 Renderer2D 的四边形顶点布局（`a_Position` 位置 0、`a_Color` 位置 1、`a_TexCoord` 位置 2）和 binding 0 的 `Camera` 块，以 `u_MainTex` 采样精灵纹理（须声明为第一个 sampler），材质参数以同名 uniform 传入，材质纹理从纹理单元 1 开始，输出 `o_Color` 和位置 1 的 `o_EntityID`。连续且材质与精灵纹理相同的精灵合并为一次 draw call。这类精灵不参与内置 2D 光照。
- `Application.GetTestArgument(key)` / `HasTestArgument(key)`：读取 Player 的 `--test-arg key=value`。
- `Application.DisplayMode` / `TrySetDisplayMode(mode)`：运行时在 `Windowed`、`Borderless`、`ExclusiveFullscreen` 间切换；退出全屏恢复原窗口位置与大小。
- `World.Find(name, tag, within)`、`World.FindAll(...)`、`World.FindWithTag(tag)`、`World.Find<T>(...)`、`World.FindAll<T>(...)`：按名称、Gameplay Tag 与子树查找，泛型版本直接返回组件。都是全场景扫描，请在 `Start` 中缓存。
- `GetComponent<T>()` / `TryGetComponent<T>` / `HasComponent<T>()` 接受其他 C# 脚本类：`GetComponent<Enemy>()` 返回同实体上的脚本实例（子类匹配；禁用/故障的附件也可见，与 Unity 一致）。`World.Find<T>` / `FindAll<T>` / `Query<T>` 同样支持脚本类。`AddComponent<T>` / `RemoveComponent<T>` 拒绝脚本类——挂载走 Inspector，摘除用 `RemoveFromEntity()`。
- `ScriptTasks.StartDetached(routine)` / `MonoBehaviour.StartDetachedCoroutine(routine)`：从其他脚本的回调启动本脚本的协程；首步在本脚本的下一次任务派发时以本脚本身份执行。
- `Vector2`/`Vector3`：`/`、标量左乘、逐分量 `*` `/`、取负、`==`/`!=`、`Length`、`Normalized`、`Dot`、`Distance`、`Lerp`。
- 委托字段不能序列化：报 `TCG012`。需要"策划在编辑器里连线"的回调，用 `public SerializableEvent OnDie = new();`（详情见下节）；纯代码侧订阅用 `event`，不想序列化就加 `[NonSerialized]` 或改为非 public；`TCG008` 的消息列出了全部支持的字段类型。

### 可序列化事件（SerializableEvent）

TCG012 的正解。声明一个 public 字段：

```csharp
public class Enemy : MonoBehaviour
{
    public TomCat.SerializableEvent OnDie = new();

    void Die()
    {
        OnDie.Invoke();   // 未连线时是 no-op，Play 外调用也安全
    }
}
```

- Inspector 里该字段显示监听器列表：目标实体 + 目标脚本附件 + 目标脚本上任意
  `public void` 无参方法 + Enabled 开关，与 `UIButton.OnClick` 同构。
- 监听器随场景/prefab 持久化（prefab 内目标按 LocalID 重映射）；Play 开始时按
  存档绑定，目标丢失或方法缺失的监听器跳过并告警，不抛异常。
- `ListenerCount` 返回编辑器配置的监听器数；运行时代码侧订阅请用普通 C# `event`，
  两边互不相干。带参数的方法 v1 不支持，请把参数存到目标脚本字段里再触发。

### 校验关卡中的脚本接线

在可序列化的 `Entity` 或 `GameObject` 字段上使用 `SceneReference`。例如，下面的出口必须关联一个带有按钮或拉杆脚本的实体。

```csharp
[SceneReference(typeof(ButtonController), typeof(LeverController), Required = true)]
public Entity? ControlTarget;
```

从 Hierarchy 拖入目标实体，或从 Inspector 的 Script 行拖入目标脚本所属的实体。字段保存场景 UUID。类型列表按具体脚本类型匹配，省略列表时可引用任意实体。默认允许留空。填写了 UUID 后，Inspector 和 cook 都会检查目标是否存在并带有所声明的脚本。cook 会在写包前报告场景路径、源实体、脚本字段和失败原因。


### 属性 Tween（Tween）

按显示帧以 `Time.deltaTime` 推进的属性动画，UI 动效、开门、受击闪白、相机震动
不再需要手写 lerp。

```csharp
transform.DOMove(new Vector3(5, 0, 0), 0.5f).SetEase(Ease.OutQuad).OnComplete(Open);
camera.DOShakePosition(0.4f, 0.3f);                      // 相机震动
GetComponent<SpriteRenderer>().DOColor(Color.red, 0.2f); // 受击闪红
Tween.To(() => fill, v => fill = v, 1f, 0.5f);          // 任意 float 属性
Sequence.Create().Append(a).AppendCallback(Foo).Append(b).Play(); // 队列
```

- `Ease` 覆盖 Linear 与 Quad/Cubic/Quart/Quint 的 In/Out/InOut 及 `OutBack`，
  默认 `Ease.OutQuad`；链式 `SetEase/SetDelay/SetLoops/OnComplete`。
- `SetLoops(1)`（默认）播放一次；`<= 0` 循环到 Kill；`> 1` 重复指定次数。
  `Kill()` 中止，`Complete()` 跳到终值并触发回调，`IsAlive` 查询存活。
- Tween 在脚本帧更新的生命周期上下文里推进；宿主实体销毁或 Play 停止时自动
  结束，之后对已销毁对象的写入会被跳过。`Sequence.Play()` 返回驱动它的 tween。


### 状态对象机（StateMachine）

角色 AI 与玩法状态切换不再是 enum + switch。状态是带生命周期钩子的对象，
一个实体可以并行跑多台机器。

```csharp
private readonly StateMachine _fsm = new("ai");

void Awake()
{
    _fsm.AddState("patrol", onEnter: () => { }, onUpdate: dt => { /* 路点 */ });
    _fsm.AddState(new ChaseState());                        // FsmState 子类
    _fsm.AddTransition("patrol", "chase", () => _health < 5f);
    _fsm.SetInitialState("patrol");
}

void Update() => _fsm.Update(Time.deltaTime);               // 守卫在此后轮询
void FixedUpdate() => _fsm.FixedUpdate(Time.fixedDeltaTime);
```

- `FsmState` 子类实现 `Enter/Update/FixedUpdate/Exit` 并用 `Change(name)`
  请求切换；委托状态覆盖轻量场景。
- `AddTransition(from, to, guard)` 在每次 Update 后按注册顺序轮询；
  `RequestChange` 立即切换，生命周期回调内的请求推迟到当前切换完成后
  （不重入）。
- 调试面：`CurrentName/PreviousName/TimeInState/TicksInState`、有界
  `History`、`ToString()` 与 `LogTransitions`；`Reset()` 回初始状态，
  `Stop()` 冻结。

### 3D 玩法、物理、骨骼动画、特效与材质 API

- **3D 数学与变换**：完整 `Quaternion`（`Euler`、`FromEulerRadians`、`ToEulerRadians`、`AngleAxis`、`LookRotation`、`FromToRotation`、`Slerp`、`Inverse`）、`Math3D` 以及 `Transform` 方向与空间变换辅助（`Forward`/`Right`/`Up`、`LookAt`、`Rotate`、`Translate`、`TransformPoint`/`InverseTransformPoint`）。
- **Jolt 3D 物理**：`Physics3D`（`Raycast`、`SphereCast`、`BoxCast`、`CapsuleCast`、`OverlapSphere`、`OverlapBox`、`CheckSphere`、`CheckBox` 与层掩码）、`Rigidbody3D`、Box/Sphere/Capsule/Mesh 碰撞体、`CharacterController3D` 与延迟 3D 碰撞/触发回调。
- **3D 骨骼动画**：`SkinnedMesh`、`Animator3D`（`Play`、`CrossFade`、`OnFrame`、`SetLayerClip`、`ClearLayer`、`SetBoneRotationOverride`、`AimBoneAt`、`ClearBoneOverrides`）、`AnimationStateMachine` 与 `BoneAttachment` 挂点。
- **运行时 3D 材质与特效**：`MeshRenderer.MaterialInstance(slot)` / `SkinnedMesh.MaterialInstance(slot)`（`MaterialInstance3D` 支持 `BaseColor`、`Metallic`、`Roughness`、`AO`、`Emission`、`NormalScale`、`AlphaCutoff`、`RenderMode`、`ShadingModel`、`ToonSteps`、`RimColor`、`RimPower`、`DoubleSided`、`Additive`、`SetTexture`），以及 `ParticleSystem3D`、`TrailRenderer3D` 与 `LineRenderer`。
- **数据与配置类型**：`AnimationCurve`、`LayerMask` 与 `ScriptableObject`。

[控制台操作演示（2026-09-20）](../docs/portfolio/2026-09-20/03-console-search.gif)展示编译日志搜索与消息详情。
