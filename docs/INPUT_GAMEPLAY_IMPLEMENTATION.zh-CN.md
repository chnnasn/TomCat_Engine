# 动作输入与玩法系统实施记录

本页按 Windows x64 Release 的源码与实际验收记录进度。两份原始文档仍用于查阅[动作输入目标](INPUT_SYSTEM_PLAN.zh-CN.md)与[八项系统目标](GAMEPLAY_SYSTEMS_PLAN.zh-CN.md)。现有项目和新项目模板继续使用原来的输入入口。示例通过资产和脚本显式启用新功能。

## 在 Ember Pass 试用

1. 按[样例说明](../Samples/EmberPass/README.zh-CN.md)生成工程。在 Project 中双击 `Assets/PlayerControls.tcinput`。在 Project Defaults 中选 Gameplay、Attack、键盘绑定 1050，按 Listen 后敲 K。保存资产，重新 Cook 并启动 Player。已有个人覆盖的玩家需要先恢复对应的按键。
2. 在独立游戏按 Esc、F2、L，按 Enter 返回。退出再启动后检查 L 和鼠标左键。玩家文件名为 `Input-<资产句柄>-<槽号>.yaml`，位于游戏的运行时保存目录。损坏的覆盖文件保留在原地，使用默认绑定并禁止继续写入。关闭游戏，备份并移走损坏文件后重启即可重新改键。
3. 编辑器中，Player Preview 将覆盖保存到工程的 `Library/InputPreview`，供作者试改。项目默认值与预览分别保存和撤销。保存前检查磁盘版本。发生冲突时草稿留在内存，Discard 会丢弃该资产的两份草稿。
4. 在编辑器 Play 时打开 Input Debugger，选择活动玩家，录制并比较动作样本。打开 Physics Capture 可录制物理步、浏览历史位置与速度，保存到 Library。两个窗口的源码已编译，尚未完成窗口交互与 DPI 验收。

### C# 使用

将 Player Input 组件挂到脚本所属实体上，指定资产、默认动作表和玩家槽。文件名决定生成类名，示例为 `TomCat.Generated.PlayerControls`。同一工程应使用互不冲突的资产、动作表和动作标识符。脚本在启用时创建实例，每个显示帧先调用 `Update()`，禁用时释放实例。

```csharp
using TomCat.Generated;

// 在 OnEnable 中创建并保存到字段
controls = new PlayerControls(Entity);

// 在 Update 中读取
controls.Update();
var move = controls.Gameplay.Move.ReadValue();
var attack = controls.Gameplay.Attack;
if (attack.TryPeekBuffered(.250, out var sample) && TryStartAttack())
    attack.Confirm(sample.Sequence);

// 打开菜单时保存令牌，关闭时调用 menu.Dispose()
menu = controls.PushContext(controls.UI.MapId);
```

`TryStartAttack` 由游戏实现，只有起手或进入连招队列成功才返回 true。直接读取边沿也可用 `WasPressedThisFrame()`。同一动作同帧多个绑定合并，待消费队列每动作最多 16 项，超过 250 ms 过期。更短的查询窗口只过滤当前队首。关闭菜单后释放令牌恢复上层动作表。旧的 `Input.GetKey()`、`Input.GetKeyDown()` 等接口仍然可用。

## 动作输入进度

| 批次 | 当前可用 | 仍需交付或验证 |
| --- | --- | --- |
| M0 | 项目默认、作者预览和玩家覆盖独立。按稳定绑定 ID 应用控件变化。事务式读取、原子写入、异常保留 | 完整的旧存档迁移向导、跨版本冲突修复流程 |
| M1 | Schema 2 YAML 导入和 Cook，按玩家求值，按键、组合键、双轴、死区、缩放、Press / Tap / Hold / DoubleTap | 独立二进制运行时格式、细粒度原始事件时序和处理器链 |
| M2 | 资产选择、三栏与窄窗切换、监听、冲突提示、交换、双草稿历史、Player Input Inspector | 多窗口编辑和热重载一致性、实际鼠标和键盘操作验收 |
| M3 | C# 包装类、上下文令牌、UI 捕获、所属实体的导演控制检查、Ember Pass 的 Montage 连招 | 全局 Timeline 联动、完整 UI 动作重定向、固定步多次消费矩阵 |
| M4 | 键鼠归槽 0，手柄独占配对、热加入、断开取消、重连释放保护，读取触摸点击和虚拟摇杆。共享 UI 使用最低启用槽的配对手柄 | 同型号手柄个体识别、独立分屏焦点、真机触屏和手柄验收 |
| M5 | 玩家、动作、绑定、值、交互进度、丢弃数、最近一次消费延迟 | 从硬件到呈现的延迟分布、时间线与性能基准 |
| M6 | 单实例最多 4096 帧内存录制，回放确认、清除和重置指令并定位首个不一致帧 | 持久化录像、跨版本和跨平台回放、固定步与显示帧独立重建 |

## 玩法系统进度

| 模块 | 已接入的能力 | 尚未完成 |
| --- | --- | --- |
| M0 公共基础 | 带实体代次、序号和种子的事件，有限历史与去重。PathVillage 统一选择手动、样条或导航移动 | 引擎统一调度、跨线程事件和所有运动来源的仲裁 |
| M1 导航 | `.tcnav` 保存跟随设置和区域通道。区域图规划、按需加载、通道开关与改道。Recast / Detour 1.6.0 对当前路段的非动态盒碰撞体做局部烘焙 | 离线多块烘焙、地形和复杂网格、自动提取门链接和动态避障 |
| M2 行为树 | `.tcbt` 的选择、顺序、条件与任务，独立布尔黑板和中断回调。第一个普通守卫运行新树 | 可视化节点编辑、长期任务、调试器和完整巡逻 |
| M2 感知 | 视线测试、命中噪声、伤害、代次隔离、记忆时效和威胁排序 | 视锥、遮挡预算、脚步声源和多目标压力测试 |
| M3 音频 | `.tcaudiobank` 解析及 Sound Graph 预编译，命中事件驱动一次性空间声部 | 分组异步预载、驻留预算、独立事件面板 |
| M3 物理录制 | Jolt 步后采样，最多 600 帧、30 万条身体记录。位置、速度、角色碰撞标志与 `.tcphyscap` 读写 | 接触点、冲量、异常自动触发与场景叠加回放 |
| M4 特效 | `.tcvfx` 可分支节点图、限量速率发射、计算着色器压紧存活实例、间接绘制、CPU 兼容路径。Ember Pass 使用双分支命中特效 | 拖尾、深度碰撞、子发射器和跨设备性能覆盖 |
| M5 PCG | `.tcpcg` 稳定采样、地形回调、排除区和稳定 ID。编辑器按格预览并写回植被，保护手工修改。保存场景后增量重建 HLOD。Beacon Valley 两轮 49 块地形采样 | 通用规则图、异步批量生成和导航瓦片联动 |
| M5 动作匹配 | `.tcmotiondb` 对速度、转向、轨迹和脚部状态线性检索，带切换迟滞。Night Station 可用 M 切换 | 实际骨骼姿态特征烘焙、相位衔接、Root Motion 与加速索引 |

导航源码及[授权说明](../TomCat/vendor/recastnavigation/License.txt)随仓库提供。玩法资产采用版本化 JSON 和现有导入、依赖及 Cook 通道，部分内容错误会在运行时加载时发现。尚未覆盖完整离线编译与图编辑工作流。

## 四项扩展的使用方式

### GPU 粒子与 VFX Graph

在 Project 新建或双击 `.tcvfx`。新资产使用第 3 版可分支有向无环图。旧版链式资产可以直接读取，选择 Edit node connections 后保存会升级到第 3 版。在画布上选中节点，用 Links 连接或断开目标，Add node 添加节点，Set entry 更换入口。参数区可编辑发射数量、寿命、初速度、重力、阻力、尺寸、颜色与混合模式。窗口支持撤销、重做、保存、重新加载、暂停和单步。预览最多显示 1024 个采样点。

入口可选 Burst、Event 或 Rate。Rate 按给定的每秒粒子数分时发射 Count 个粒子。每条路径经过一个 Point、Cone 或 Sphere 初始化节点，可串接 Gravity、Drag、GravityDrag、Speed、Lift、Scale、Kill 和 Tint，最终连接 Billboard 或 Stretched。分支继承各自上游的参数。每个资产最多 64 个节点、32 条输出路径。编译时拒绝重号、环、悬空或重复连线、不可达节点、跨阶段错误和总预算溢出。参考 [Ember Pass 双分支图](../Samples/EmberPass/Hit.tcvfx)。

运行时先调用 `ParticleEffect.Load(handle)`，收到命中事件后调用 `TrySpawnGpu(owner, hit)`。每个场景最多同时保留 256 条粒子流、10 万粒子。固定步推进年龄。计算着色器按种子、索引和年龄解析求值，压紧存活实例，写入间接绘制命令。同步爆发可以直接发布整个存活范围。相同输入的后续相机复用计算结果，各自按相机深度排列粒子流。设备缺少计算能力时可使用顶点着色器路径。超出预算或 GPU 不可用时返回 false，调用方可以调用 `Burst(hit)` 并显示 CPU 火花。Ember Pass 支持用 `--test-arg cpu-effects` 强制运行这一路径。

### PCG 写回

在 3D 编辑模式双击 `.tcpcg`，选择 Terrain V2，打开 PCG Placement。Tile X、Tile Z 使用地形局部坐标，单格覆盖边长为 `Side × CellSize`。Preview tile 将过滤空洞与法线 Y 低于 MinNormalY 的位置。核对新增、更新、未变化和受保护的组数，再点 Apply to scene，保存场景。操作进入场景撤销历史。

每个原型生成一个 FoliageComponent 组。相同地形、规则、格坐标与原型索引复用组 ID。移动实例或重命名组后，写回跳过整组。预览后若规则内容、地形、变换或待更新组变化，需要重新预览。自动生成组的名字包含内容校验值。

执行写回的场景在保存后自动触发 HLOD 构建。构建器简化一次原型网格，再按实例的世界变换分配分区。缓存按输入哈希复用未变化的代理。生成文件位于 `Assets/HLOD/PCG-<场景句柄>`。已有 `Assets/WorldManifest.tcworld` 时只回填归属当前场景且坐标匹配的分区。没有清单时仍导出并导入代理，保留编辑器示例网格在内存中。清单发生外部变动时停止回填，在 Console 提示错误。保存场景与构建代理分别报告结果。

### 跨区域导航

[Village.tcnav](../Samples/PathVillage/Assets/Data/Village.tcnav) 演示如何定义区域、入口与出口。Cost 为正值，Bidirectional 和 Enabled 默认开启。用 `RegionNetwork.Load(handle)` 创建共享图，门的脚本可调用 `SetEnabled(id, open)`。每个角色各建一个 `RegionAgent`，调用 `SetDestination(from, to, position)` 后按帧调用 `Steer`，仅在 Moving 时移动控制器。局部路径阻塞会尝试其余通道。

常驻区域可省略 WorldPartition 参数。流式区域需要持续调用分区的 Tick，并在状态恢复、碰撞、安全落点与显示就绪后用当前代次调用 ReportReadiness。角色会请求当前和下一分区，目标分区未就绪时在入口等待。通道使用世界坐标，出入口之间要有可走的碰撞表面。

### 多人手柄配对

同一场景为各玩家指定不同的 PlayerSlot。默认按槽号匹配手柄。需要大厅时用参与的 PlayerActions 实例创建 `PlayerInputManager`，构造时会释放这些槽的默认绑定。每帧先调用 `Poll()`，再对已加入的玩家调用 `Update()`。默认加入键为手柄按钮 7。通过 Changed 接收加入、断线、重连与离开事件，通过 `Leave(slot)` 释放座位。

也可以直接使用 `PairedGamepad`、`PairGamepad(device)` 和 `UnpairGamepad()`。未配对返回 -1。手柄不能分给两个槽。桌面端按 GLFW 型号 GUID 尝试恢复连接，同型号候选不唯一时由游戏显式配对。映射作用于当前场景会话，个人改键仍按玩家槽保存。

## 复现验证

在已配置的 Windows Release 构建目录运行。需要 .NET 10、Python、PyYAML 和仓库现有的原生构建依赖。模板与验收目录均使用新路径。自动化脚本会生成工程副本，使用独立 QA 存档与改键槽，并在 Player 副本中依次更换四份包。最后保留 Ember Pass 供试玩。

```powershell
dotnet build Managed/TomCat.Managed.slnx -c Release
dotnet Managed/TomCat.Managed.Regression/bin/Release/net10.0/TomCat.Managed.Regression.dll
cmake --build build/windows --config Release --target TomCatInut TomCatCLI TomCatPlayer TomCatLauncher InputRegression ImporterRegression PathVillageRegression ScriptCompilerRegression Physics3DRegression PhysicsRegression AudioRegression Renderer3DRegression
ctest --test-dir build/windows -C Release -R '^(InputRegression|ImporterRegression|PathVillageRegression|ScriptCompilerRegression|Physics3DRegression|PhysicsRegression|AudioRegression|Renderer3DRegression)$' --output-on-failure
foreach ($api in 'opengl','vulkan') {
    $env:TC_RENDERER = $api
    & ./build/windows/bin/Release/Renderer3DRegression/Renderer3DRegression.exe --vfx
    if ($LASTEXITCODE) { throw "VFX regression failed on $api" }
    & ./build/windows/bin/Release/Renderer3DRegression/Renderer3DRegression.exe --vfx-bench
    if ($LASTEXITCODE) { throw "VFX benchmark failed on $api" }
}
./Scripts/Build-PlayerTemplate.ps1 -Configuration Release -Destination build/SystemsTemplate
python -B Scripts/VerifyGameplaySamples.py build/SystemsQA build/SystemsTemplate
```

### 实测范围

#### 粒子 GPU 计时

Windows x64 Release，NVIDIA GeForce RTX 5060 Laptop GPU，1920 × 1080 离屏目标。每轮固定种子发射 100,000 个加法混合粒子，每帧改变模拟年龄，预热 300 帧后记录 1200 帧。以下为独立运行 `--vfx-bench` 的 GPU Particles 区间，包含计算、压紧和间接绘制。每帧等待 GPU 完成后读取时间戳。此用例只测粒子通道，结果不能直接用于估算整场战斗的帧率。

| 后端 | 第一轮 P95 | 第二轮 P95 | 第三轮 P95 | 三轮最高 P99 |
| --- | ---: | ---: | ---: | ---: |
| OpenGL | 0.099 ms | 0.097 ms | 0.097 ms | 0.100 ms |
| Vulkan | 2.631 ms | 2.493 ms | 1.500 ms | 3.036 ms |

上述三轮 P95 均在 3 ms 以内。另在原生与样例回归期间复测，Vulkan 三轮 P95 为 2.769、2.647、2.667 ms。两个后端计时机制及渲染通道边界开销有差异。

#### 功能回归

- 原生回归覆盖 30、60、144 Hz 下的 249、250 和 251 ms 边界、同时按键、重复确认、失焦、设备断开、磁盘失败、路径绕障和失效。托管回归覆盖 ABI、行为隔离、事件去重、粒子步进、分区顺序、动作切换和录制文件截断。
- Ember Pass 以 J 为默认攻击键，另用修改资产文件的 K 版本复测。两种情况下均在独立运行进程中改为 L、重启读取，再还原。菜单与过场嵌套通过脚本推入上下文测试。完整战斗回放另由脚本驱动，覆盖八个检查点、八次击杀、31 次命中、锁定、复活和读档。XAudio2 返回非零命中声部。
- PathVillage 的 `nav-qa` 穿过一次指定通道，到达 (3.98, 4.98)。独立包的 `room-qa` 按需实例化两个 VillageRoom，使用 DoorController 开门，检查门扇碰撞和落脚面的房间归属。离开第一个房间后卸载旧实例，复用槽号但代次从 3 变成 4。跨房间路段经过两个通道，实际到达 (10.00, 9.42)，目标为 (10, 9.5)。另有分区就绪、单向连接和关门改道的合成测试。
- OpenGL 和 Vulkan 均通过颜色读回、拾取保护、跨相机清理、分时发射、死亡剔除、第二条间接命令和十万实例绘制。PCG 原生测试经过场景序列化、重载、重复写回、手工修改保护、64 个植被实例的代理导出、缓存复用和修改后重建。编辑器保存回调及清单回填仍需界面验收。
- 多人回归使用模拟设备和大厅座位。连接两只兼容手柄后可运行 `build/windows/bin/Release/InputRegression/InputRegression.exe --gamepads`，验证实际枚举设备的交叉配对和独占。返回码 77 表示可用设备不足两只。该检查不涵盖人工按键与拔插。
- 两次 Beacon Valley 单地形巡检均接受 3062 个候选点，签名为 `B3F140ED242F3D82`。Night Station 按顺序选中 Idle、Walk、Run，对应速度 0、2、6。
- 四项目联合回归使用无窗口 Player。另在 Ember Pass 遭遇场景分别使用 OpenGL 与 Vulkan 运行 175 帧，两个进程均正常退出并生成 1920 × 1080 非单色截图，日志中未发现设备丢失或同步验证错误。短程渲染检查未覆盖整场战斗或人工画面验收。
- 四项目自动检查通过，守卫日志记录了 Watch、Chase 和 Attack。八项原生回归和托管回归通过。真实输入设备表现、其他系统的性能预算、Web、Linux、编辑器全流程以及新项目默认启用仍待验证。
