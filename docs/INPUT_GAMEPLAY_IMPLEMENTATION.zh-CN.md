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
| M4 | 键鼠归槽 0，手柄按槽读取，断开取消、重连释放保护，读取触摸点击和虚拟摇杆。共享 UI 使用最低启用槽 | 设备身份配对、热加入、独立分屏焦点、真机触屏和手柄验收 |
| M5 | 玩家、动作、绑定、值、交互进度、丢弃数、最近一次消费延迟 | 从硬件到呈现的延迟分布、时间线与性能基准 |
| M6 | 单实例最多 4096 帧内存录制，回放确认、清除和重置指令并定位首个不一致帧 | 持久化录像、跨版本和跨平台回放、固定步与显示帧独立重建 |

## 玩法系统进度

| 模块 | 已接入的能力 | 尚未完成 |
| --- | --- | --- |
| M0 公共基础 | 带实体代次、序号和种子的事件，有限历史与去重。PathVillage 统一选择手动、样条或导航移动 | 引擎统一调度、跨线程事件和所有运动来源的仲裁 |
| M1 导航 | Recast / Detour 1.6.0，单块运行时烘焙，读取非动态盒碰撞体。基础路径、过期检测、重试和停滞处理。`.tcnav` 保存跟随设置 | 离线多块烘焙、地形和复杂网格、跨区路径、门链接和动态避障 |
| M2 行为树 | `.tcbt` 的选择、顺序、条件与任务，独立布尔黑板和中断回调。第一个普通守卫运行新树 | 可视化节点编辑、长期任务、调试器和完整巡逻 |
| M2 感知 | 视线测试、命中噪声、伤害、代次隔离、记忆时效和威胁排序 | 视锥、遮挡预算、脚步声源和多目标压力测试 |
| M3 音频 | `.tcaudiobank` 解析及 Sound Graph 预编译，命中事件驱动一次性空间声部 | 分组异步预载、驻留预算、独立事件面板 |
| M3 物理录制 | Jolt 步后采样，最多 600 帧、30 万条身体记录。位置、速度、角色碰撞标志与 `.tcphyscap` 读写 | 接触点、冲量、异常自动触发与场景叠加回放 |
| M4 特效 | `.tcvfx` 定义受种子控制的 CPU 爆发、重力和寿命，在 Ember Pass 驱动火花 | GPU 模拟、间接绘制、节点图、OpenGL / Vulkan 对照和十万粒子负载 |
| M5 PCG | `.tcpcg` 的世界格采样、地形回调、排除区和稳定 ID。Beacon Valley 通过两轮 49 块地形采样 | 规则图、持久化实例、植被和 HLOD 写回、增量重建与导航联动 |
| M5 动作匹配 | `.tcmotiondb` 对速度、转向、轨迹和脚部状态线性检索，带切换迟滞。Night Station 可用 M 切换 | 实际骨骼姿态特征烘焙、相位衔接、Root Motion 与加速索引 |

导航源码及[授权说明](../TomCat/vendor/recastnavigation/License.txt)随仓库提供。玩法资产采用版本化 JSON 和现有导入、依赖及 Cook 通道，部分内容错误会在运行时加载时发现。尚未覆盖完整离线编译与图编辑工作流。

## 复现验证

在已配置的 Windows Release 构建目录运行。需要 .NET 10、Python、PyYAML 和仓库现有的原生构建依赖。模板与验收目录均使用新路径。自动化脚本会生成工程副本，使用独立 QA 存档与改键槽，并在 Player 副本中依次更换四份包。最后保留 Ember Pass 供试玩。

```powershell
dotnet build Managed/TomCat.Managed.slnx -c Release
dotnet Managed/TomCat.Managed.Regression/bin/Release/net10.0/TomCat.Managed.Regression.dll
cmake --build build/windows --config Release --target TomCatInut TomCatCLI TomCatPlayer TomCatLauncher InputRegression ImporterRegression PathVillageRegression ScriptCompilerRegression Physics3DRegression PhysicsRegression AudioRegression Renderer3DRegression
ctest --test-dir build/windows -C Release -R '^(InputRegression|ImporterRegression|PathVillageRegression|ScriptCompilerRegression|Physics3DRegression|PhysicsRegression|AudioRegression|Renderer3DRegression)$' --output-on-failure
./Scripts/Build-PlayerTemplate.ps1 -Configuration Release -Destination build/SystemsTemplate
python -B Scripts/VerifyGameplaySamples.py build/SystemsQA build/SystemsTemplate
```

### 实测范围

- 原生回归覆盖 30、60、144 Hz 下的 249、250 和 251 ms 边界、同时按键、重复确认、失焦、设备断开、磁盘失败、路径绕障和失效。托管回归覆盖 ABI、行为隔离、事件去重、粒子步进、分区顺序、动作切换和录制文件截断。
- Ember Pass 以 J 为默认攻击键，另用修改资产文件的 K 版本复测。两种情况下均在独立运行进程中改为 L、重启读取，再还原。菜单与过场嵌套通过脚本推入上下文测试。完整战斗回放另由脚本驱动，覆盖八个检查点、八次击杀、31 次命中、锁定、复活和读档。XAudio2 返回非零命中声部。
- PathVillage 到达 XZ 坐标 (3.95, 4.94)，目标为 (4, 5)。合成绕墙测试与实际到点测试分开执行，尚未验证完整跨房间开门路线。
- 两次 Beacon Valley 单地形巡检均接受 3062 个候选点，签名为 `B3F140ED242F3D82`。Night Station 按顺序选中 Idle、Walk、Run，对应速度 0、2、6。
- 四项目联合回归使用无窗口 Player。另在 Ember Pass 遭遇场景分别使用 OpenGL 与 Vulkan 运行 175 帧，两个进程均正常退出并生成 1920 × 1080 非单色截图，日志中未发现设备丢失或同步验证错误。短程渲染检查未覆盖整场战斗或人工画面验收。
- 四项目自动检查通过，守卫日志记录了 Watch、Chase 和 Attack。清理未使用的内部封装后，重新构建并通过八项原生回归和托管回归。真实输入设备表现、提案中的 P95 预算、Web、Linux、编辑器全流程以及新项目默认启用仍待验证。
