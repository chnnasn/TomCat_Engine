# TomCat 动作输入系统实施方案

**状态　设计提案**　依据 `e51f6327` 的源码整理。下文的组件、接口、界面和指标是开发目标。实际进度见[实施与验证记录](INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md)。

**首个交付目标**　用 Ember Pass 的普通攻击走通整条链路。在编辑器把 J 改成 K，保存并运行，K 和鼠标左键都能攻击。打包后，玩家将 K 改为 L，重新启动仍可使用 L。删除玩家覆盖后恢复 K。另用测试配置把攻击和菜单确认都绑定到 J，打开菜单时按 J 只确认菜单，关闭菜单后角色不会补打一刀。

**技术决策**　沿用 TomCat 的设备采集、动作定义和 C# 脚本入口。参考 Unity 的 [Action Assets 与代码生成](https://docs.unity3d.com/Packages/com.unity.inputsystem@1.14/manual/ActionAssets.html)、[Player Input 与设备配对](https://docs.unity3d.com/Packages/com.unity.inputsystem@1.14/manual/PlayerInput.html) 和 [Interactions](https://docs.unity3d.com/Packages/com.unity.inputsystem@1.14/manual/Interactions.html)。不引入 Unity 运行时依赖。旧工程可以继续使用 `Input.GetKey()` 和手写 `InputActionMap`。

## 1. 先修复哪些问题

| 核对位置 | 已有能力 | 需要解决的问题 |
| --- | --- | --- |
| [Input.h](../TomCat/src/TomCat/Core/Input.h)、[InputEventQueue.h](../TomCat/src/TomCat/Core/InputEventQueue.h) | 帧快照、事件序号和时间戳、手柄快照、触点通知、自动化注入 | 统一标明输入属于哪个玩家、哪个窗口、哪个模拟步，保留同帧按下和释放的顺序。区分事件采集与手柄轮询的精度 |
| [InputActionAsset.h](../TomCat/src/TomCat/Core/InputActionAsset.h)、[实现](../TomCat/src/TomCat/Core/InputActionAsset.cpp) | Schema 2 YAML，Map / Action / Binding 稳定 ID，轴、组合键、交互参数、覆盖、缓冲、迁移和冲突处理 | 接入正式资产类型、依赖收集和 Cook。现有写入回退路径在重命名失败时会先删除目标，应改用项目原子写入工具 |
| [InputActionsPanel.cpp](../Editor/TomCatInut/src/panels/InputActionsPanel.cpp) | 能读写固定的 `Assets/InputActions.tcinput` 和 `ProjectSettings/InputOverrides.yaml`，有监听、重绑、冲突交换 | 面板现在将覆盖应用到 `m_Asset`，Save Asset 又直接保存该对象，个人键位可能混入默认配置。源文件解析失败后回退默认值也有误覆盖风险 |
| [InputActions.cs](../Managed/TomCat.Managed/InputActions.cs) | 阶段回调、显示帧与固定步、优先级、消费、输入缓冲、Schema 1 改键 JSON | C# 与 C++ 的绑定枚举顺序已有差异，触点种类也不同。禁止直接转换序号。打通资产驱动的实例与脚本读取 |
| [RuntimeUI.cpp](../TomCat/src/TomCat/Runtime/RuntimeUI.cpp)、[EmberPass.cs](../Samples/EmberPass/EmberPass.cs) | Runtime UI 能用手柄导航，示例有战斗、连招、闪避、自动巡游 | 部分 UI 路径固定读取 0 号手柄，示例仍直接读具体键位，且有自己的 250 ms 攻击缓冲。迁移时避免重复分发和双重缓存 |

## 2. 交付顺序与退出条件

先让单人项目从编辑器到独立 Player 完整运行，再增加多人、触屏与调试。每一行可独立验收，后续阶段保留上一阶段的回归。

| 阶段 | 优先级 | 开发项 | 完成条件 |
| --- | --- | --- | --- |
| M0 | P0 | 分离默认值和玩家覆盖，修复原子写入，锁定旧格式测试 | 覆盖不污染源，模拟写入失败后原文件逐字节不变，损坏文件打开后无法误保存 |
| M1 | P0 | 注册输入资产、导入校验、依赖收集、Cook、原生求值、C# 批量读取 | 同一份动作配置在编辑器和独立 Player 输出一致，包外无源 YAML 也能运行 |
| M2 | P0 | 多文档 Input Actions、Player Input 组件、交互式改键及 Inspector | 两个资产可独立修改和撤销。场景与 Prefab 重开后引用正确，切换选择不丢失监听目标 |
| M3 | P0 | 生成 C# 包装类、UI 焦点、动作消费、Montage 联动，迁移 Ember Pass | 通过本文首个交付目标，三种显示帧率下连招和 UI 消费结果一致。至此才建议新项目默认启用 |
| M4 | P1 | 自定义设备方案、断线重连、Player Input Manager、触屏与虚拟摇杆 | 双手柄独立加入与退出，两个 UI 焦点互不干扰。双指移动和点击 UI 通过真机验证 |
| M5 | P1 | Input Debugger、交互进度、输入延迟与丢弃统计 | 能从某次按键追到最终消费者，并解释未触发原因。M1 起就保留结构化诊断 |
| M6 | P2 | 输入录制、回放、动作轨迹比对、持续集成 | 记录可离线复测，能定位首个分歧的事件、绑定和模拟步 |

## 3. 数据、执行与兼容

### 3.1 数据的所有权

| 数据 | 写入者与生命周期 | 关键约束 |
| --- | --- | --- |
| `.tcinput` 源资产 | 编辑器 Save Asset | 只保存项目默认值。允许多个文件、任意项目内路径。重命名和排序保留 ID，复制条目分配新 ID |
| 编译后的动作表 | Importer / Cook | 按资产句柄和内容版本缓存，只读共享。使用明确的类型码、偏移和长度，加载时检查范围与版本 |
| Player Input 组件 | 场景或 Prefab | 保存动作资产句柄、默认 Map ID、首选设备方案、玩家槽位及可选 UI 目标。物理设备实例、当前按键和计时器不写入场景 |
| 玩家覆盖 | 游戏设置或面板的玩家预览模式 | 按用户、资产 ID、设备方案、Binding ID 保存差异。写入用户可写目录，排除出 Cook 和版本库 |
| 动作实例 | 每个玩家单独持有 | 独立维护设备配对、激活 Map、交互进度、缓冲和消费记录。两个角色共享资产时不共享状态 |

面板分别维护磁盘基线、项目草稿、玩家覆盖和合成预览。只有项目草稿可走 Save Asset。Save Overrides 只写已有绑定槽位的改键差异。设为项目默认必须单独确认，列出将覆盖的绑定。撤销只作用于当前文档和当前编辑模式。

### 3.2 求值路径

```text
键鼠 / 手柄 / 触点 / 自动化注入
  → InputEventQueue 与设备快照
  → 窗口焦点、玩家配对与允许的控制方案
  → 上下文优先级、组合绑定、Processors、Interactions
  → 每玩家的动作值、阶段事件和消费记录
  → Runtime UI / C# / 游戏逻辑 → Camera、Animator、Montage
```

建议新增原生 `InputActionRuntime`，专门处理资产驱动的动作。C++ Runtime UI 和 C# 读取同一份结果。保留现有托管求值器服务手写 Map，资产包装类不得再注册一份手写 Map。同一玩家同一动作只允许一个来源。迁移开关按场景或玩家选择，自动巡游与真人输入互斥。

1. 在现有 `Input::BeginFrame` 后接收事件。按时间戳和序号排序，离散按键保留边沿，摇杆以采样时刻为准。帧间完全未采集到的手柄短按无法通过求值器补回。
2. 在游戏脚本读取前确定焦点与有效 Map。绑定先过滤设备，组合键要求主键按下时修饰键已生效。同优先级下更具体的组合先匹配，再按稳定顺序执行，已消费的物理事件不再触发低优先级动作。
3. 键盘方向合成为二维向量并限制长度，保留摇杆模拟幅度。默认处理链为死区、反转、缩放和限幅，顺序可编辑。鼠标位移按帧增量解释，摇杆视角按角速度乘时间。切换提示图标只响应有效输入，忽略死区漂移。
4. 每个绑定独立维护 Press、Tap、Hold、DoubleTap 状态。新增 Release、MultiTap 和可配置的交互顺序。短按与蓄力共享按键时，达到长按阈值后释放只结束长按。中途切 Map、失焦或拔设备时仅发一次 Canceled。
5. 多绑定聚合后产生动作。连续值使用最大幅度或最近有效来源。按钮从无有效绑定到至少一个有效绑定只产生一次按下，最后一个绑定松开才释放。两键同帧触发一次攻击。
6. 维持现有显示帧回调和固定步轮询约定。没有固定步时保存待处理边沿，首次固定步取走，补跑步只保留持续值。动作事件标记唯一序号，回调与轮询可观察同一事件，成功消费只能发生一次。

### 3.3 接入位置

| 模块 | 建议改动 |
| --- | --- |
| [资产类型](../TomCat/src/TomCat/Asset/Asset.h)、[导入器](../TomCat/src/TomCat/Asset/ImporterRegistry.cpp)、[Cook](../TomCat/src/TomCat/Asset/AssetManagerCook.cpp) | 注册 `.tcinput` 和内容版本。扫描 Player Input、Prefab、UI 的显式引用，检查只由脚本使用的资产是否进入构建清单。缺失必需资源时构建报告列出引用路径 |
| [组件定义](../TomCat/src/TomCat/Scene/Components.h)、[组件描述](../TomCat/src/TomCat/Scene/BuiltInComponentDescriptors.h) | 为 Player Input 分配稳定组件和属性 ID。纳入复制、场景往返、Prefab Apply / Revert、资产重命名与缺失诊断 |
| [脚本桥](../TomCat/src/TomCat/Scripting/ScriptGlueApplication.cpp)、[托管入口](../Managed/TomCat.Managed/InputActions.cs) | 增量扩展版本化接口，一次批量读取玩家的动作状态和阶段事件。避免每个绑定跨语言调用，域重载后释放旧订阅 |
| [脚本编译](../TomCatBuild/src/Scripting/ScriptProjectCompiler.cpp) | 在编译前根据资产 ID 和公开动作签名生成包装类，输出到项目生成目录。仅换键位不重新编译脚本，改名时提供迁移提示 |
| [编辑器面板](../Editor/TomCatInut/src/panels/InputActionsPanel.cpp)、[文档命令](../Editor/TomCatInut/src/DocumentCommands.h) | 文档身份改为项目与资产句柄，监听按键时取得独占捕获权，释放后恢复原窗口和焦点 |

### 3.4 版本与失败恢复

- 保持 Schema 2 映射可读。新增处理器列表、组合子槽 ID、交互列表或自定义方案时写 Schema 3。旧单项交互转换为单元素列表，旧死区与缩放保留既有结果。打开文件不自动改写。
- 导入 C# Schema 1 JSON 时复用现有迁移入口，使用 Map 名、动作名和槽位寻找候选。逐项检查设备、类型和有效控制码。遇到重名、歧义、越界或未知枚举，显示冲突并保留原文件。迁移后改用稳定 ID，禁止猜测槽位。
- 旧 `ProjectSettings/InputOverrides.yaml` 仅在用户确认目标资产与玩家后导入一次。切项目清空旧覆盖缓存。删除绑定后保留失效覆盖并提示重新分配，不自动绑定到同名新动作。
- 写前复查磁盘内容，使用 [WriteFileAtomically](../TomCat/src/TomCat/Utils/FileSystemUtils.h) 替换源文件或覆盖文件。失败保留旧文件与草稿。运行时改键持久化失败时恢复上次生效值。外部变动提供重载、另存副本、取消。
- 组件引用丢失时禁用对应输入并列出缺失的 ID。热重载先完整验证新表，再在帧边界交换。新表无效时保持旧表并提示。旧工程未添加组件时继续走原有路径。

## 4. 编辑器工作流

遵循[组件设计规范](EDITOR_COMPONENT_DESIGN.zh-CN.md)与[面板交互检查](EDITOR_PANEL_INTERACTIONS.zh-CN.md)。以下是目标界面。

```text
Input Actions    PlayerControls.tcinput *     Project Defaults ▾    Undo  Redo  Save
┌─ Action Maps ──┬─ Actions / Bindings ─────────┬─ Properties ─────────────────┐
│ Gameplay    +  │ ▾ Move                 Axis2D │ Type           Axis2D      ▾ │
│ UI             │   ▾ WASD                      │ Scheme         Keyboard    ▾ │
│ Dialogue       │     Up W    Down S            │ Processors                 + │
│ Cinematic      │     Left A  Right D           │   Normalize if length > 1    │
│                │   Left Stick                  │ Interactions               + │
│                │ ▸ Look                        │ Live value     (0.71, 0.71)  │
│                │ ▸ Attack                      │ Listen     Reset binding     │
└────────────────┴───────────────────────────────┴──────────────────────────────┘
```

1. Project → Create → Input Actions，选择空白或第三人称模板。双击打开。无资产时保留工具栏和三栏空态，显示 Create / Open。切选角色不会切换文档。未保存时切换资产可保存、放弃或取消。
2. 左栏管理 Map，中央管理动作、普通绑定和组合子项，右栏按选中类型显示属性。拖动排序、复制、删除、重命名都可撤销。删除被引用的 Map 前列出受影响组件。窄窗口按标签切栏。数值框单击输入、拖字段名微调。
3. 明确区分 Project Defaults 和 Player Overrides。监听流程为等待启动按钮释放 → 捕获兼容输入 → 冲突预览 → 替换、交换或取消。Esc、切项目、窗口失焦、超时、设备断开都撤销本次捕获。监听时屏蔽 Scene 飞行、编辑器保存和游戏攻击。
4. Player Input Inspector 展示 Actions 资产槽、Default Map、Control Scheme、Player Slot、UI Target。Map 只列所选资产中的条目。Play 时单独展示已配对设备、活动上下文与动作值，不把运行值回写 Prefab。
5. Input Debugger 按玩家和动作过滤，显示事件序号、原始值、处理值、交互计时、抢占者、消费方和取消原因。默认只保留有界内存记录，文本输入内容不进入录制。

## 5. Ember Pass 迁移与验收

### 默认映射建议

| 动作 | 现有键鼠 | 建议手柄 | 业务约束 |
| --- | --- | --- | --- |
| Move / Look | WASD、右键拖动、左右方向键 | 左摇杆、右摇杆 | 锁定目标时保留原有镜头限制 |
| Attack | 鼠标左键、J | X | 保留 250 ms 窗口，成功出招后消费一次 |
| Dodge / Skill / Finish | 左 Shift、Q、F | B、Y、RB + Y | 组合技能优先于普通技能，体力与冷却由角色判断 |
| Interact / Potion | E、H | A、方向键上 | 交互距离、药剂数量由玩法判断 |
| Lock / CycleTarget | Tab、G | 右摇杆按下、RB | 与 RB + Y 共用时切目标放在未组成组合的 RB 释放边沿 |
| Stance / Respawn / Restart | 1、2、R、N | 方向键左右、A、Menu | 死亡、通关和玩法 Map 互斥 |
| UI Submit / Cancel | Enter、Esc | A、B | 关闭菜单的同次输入不得触发交互或闪避 |

### 业务执行顺序

- 交互与缓冲按单调时钟计算，事件时间和消费时间使用同一时间基准。回放时用录制时间推进。缓冲从动作触发时刻开始计算，恰好 250 ms 仍可消费，超过后丢弃。进入菜单立即清空战斗缓冲。
- 首先迁移 Move、Look 和 Attack，先保持 [Ember Pass](../Samples/EmberPass/EmberPass.cs) 的移动及伤害逻辑不变。回放和生存测试使用单独的输入来源，保留旧路径作对照。
- 处理缓冲时先查看待处理动作，再尝试 `TryQueueNext(..., "Chain")` 或开始攻击。只有成功才按事件 ID 确认消费。连招窗口未开启时继续等待，过期、死亡、进入菜单、导演接管或闪避成功时清理。移除旧的 `buffer` 倒计时，避免同一次按键被缓存两次。
- UI 与过场使用可嵌套的上下文令牌。菜单关闭时只释放自己的令牌。菜单覆盖过场时，关闭菜单仍由过场控制。恢复控制后持续轴重新采样，按住的战斗键必须先释放才能再次触发。
- C# 包装类通过现有组件实例读取动作。下面是拟议接口，`TryPeekBuffered`、`Confirm` 和 `PlayerControls` 需要新增。游戏逻辑只选择一种执行入口。

```csharp
var move = controls.Gameplay.Move.ReadValue();
var attack = controls.Gameplay.Attack;
if (attack.TryPeekBuffered(0.25f, out var input) && TryStartOrQueueAttack())
    attack.Confirm(input.Sequence);
```

### 回归矩阵

| 范围 | 通过条件 | 建议测试入口 |
| --- | --- | --- |
| 时序与消费 | 30 / 60 / 144 Hz 显示帧配 60 Hz 固定步，覆盖零步、单步、补跑三步、同帧按放。每个攻击事件最多成功消费一次 | [InputRegression](../Tests/InputRegression/src/InputRegression.cpp)、[托管回归](../Managed/TomCat.Managed.Regression/Program.cs) |
| 动作与交互 | 斜向移动长度不超过 1。按键短按、长按、双击、组合键和多来源切换符合配置。用 249、250、251 ms 验证缓冲边界，约定恰好 250 ms 有效 | 同一组带时间戳的事件分别验证旧路径和新路径，记录预期差异 |
| 资产与构建 | Schema 1 / 2 迁移、损坏输入、只读目录、外部修改、重命名、Prefab 往返、热重载和独立包无源运行 | [ImporterRegression](../Tests/ImporterRegression/src/ImporterRegression.cpp)、[ScriptCompilerRegression](../Tests/ScriptCompilerRegression/src/ScriptCompilerRegression.cpp) |
| 编辑器 | 监听期间按 Ctrl+S、W、Esc 不保存场景、不移动相机、不产生攻击。两个文档独立撤销，切项目无残留 | [Editor3DRegression](../Tests/Editor3DRegression/src/Editor3DRegression.cpp) |
| UI 与战斗 | 菜单确认和取消不穿透，连招只入队一次，导演接管后恢复正确。保持原关卡通关、死亡复活和存档行为 | [Runtime UI 回归](../Tests/PhysicsRegression/src/RuntimeUIRegression.cpp)、[Ember Pass 操作说明](../Samples/EmberPass/README.zh-CN.md) |
| 设备与性能 | 手柄断开清零且只取消一次，重连不抢其他玩家。实机与合成触点分开报告。建议以 1 玩家、100 动作、400 绑定、关闭调试记录、预热后 10,000 帧为基准，动作求值 P99 ≤ 0.3 ms，托管读取稳态 0 B/帧 | 记录 CPU、构建配置、设备、采样率、分位数与分配量。这些是待验证的预算 |

**发布判断**　M0 至 M3 全部通过后，可把第三人称模板切到新输入。旧工程按组件逐个迁移。出现动作重复、改键污染默认值或独立包读取失败时，回退到旧路径并保留源资产与覆盖文件。多人和触屏分别通过实机验证后再声明支持。
