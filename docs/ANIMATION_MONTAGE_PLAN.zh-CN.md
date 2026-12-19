# TomCat 动画蒙太奇系统评估与实施方案

**原始设计，评估基线为 2026-12-19 的 `e362ae4f`。** 本文保留立项时的估算、接口草案与验收目标。首版已经接入引擎，实际接口、差异和已跑测试见[使用与测试记录](ANIMATION_MONTAGE.zh-CN.md)。

## 1. 立项建议

**建议先投入 3–5 人日验证，再决定是否投入累计 26–40 人日交付首版。** 如果目标只有单次挥手或受击，现有 OneShot 或 SetLayerClip 已值得先用。若有多段攻击、可循环蓄力、移动换弹等需要策划独立调整的动作，蒙太奇能把片段、接续规则和判定窗口放在同一份可复用资源中，减少每个 Controller 的过渡和每个脚本的计时逻辑。

建议在统一 Animator 的 Skeletal 路径增加独立动作播放实例。Controller 继续决定站立、行走、奔跑，蒙太奇决定临时动作何时进入、接续和退出，姿势图决定哪些骨骼受影响。游戏脚本决定能否接招、是否造成伤害以及消耗多少资源。Timeline 继续编排多对象演出。

**首版目标**是让两个角色共用同一份二连击，一个在第一击后收招，另一个接第二击。移动中可以只覆盖上身，受击后立即关闭攻击窗口，底层移动相位保持连续。可在编辑器调时间，在 C# 控制分支，在打包后的 Player 重现。

### 参考 UE 的范围

| 参考机制 | TomCat 首版取舍 |
| --- | --- |
| [Animation Montage](https://dev.epicgames.com/documentation/unreal-engine/animation-montage-in-unreal-engine) 的片段组合与可动态接续的 Section | 单轨串联多个 Clip，支持默认后继、按实例更换下一段、跳段和显式自循环 |
| [Animation Slots](https://dev.epicgames.com/documentation/en-us/unreal-engine/animation-slots-in-unreal-engine) 的图内插入点和同组互斥 | 每份动作指定一个命名插槽。首版所有槽同属 Action 组，最多一个逻辑活动实例。槽定义放在 Controller，避免修改导入骨架 |
| [Animation Notifies](https://dev.epicgames.com/documentation/en-us/unreal-engine/animation-notifies-in-unreal-engine) 的点事件与区间通知 | 点事件、窗口开始与结束、强制关闭。提供原生分支决策，托管回调按批次投递，不承诺同步 Branching Point |

首版限 3D 骨骼、本地单机、正向播放、原地动作。暂缓多组并发、单动作多轨、动作驱动位移、联网预测、Motion Warping、跨骨架重定向、Sprite 和旧 Animator3D。首版仍须兼容角色原有的基础 Root Motion。

## 2. 当前能力与方案选择

| 已核对的源码 | 可复用能力与边界 |
| --- | --- |
| [Components.h](../TomCat/src/TomCat/Scene/Components.h) 的 AnimatorComponent、[描述符](../TomCat/src/TomCat/Scene/BuiltInComponentDescriptors.cpp) 的 MakeAnimatorDescriptor、[场景 Inspector](../Editor/TomCatInut/src/panels/SceneInspectorPanel.cpp) 的 DrawAnimatorInspector | 统一组件已有 Skeletal 绑定、Controller、Clip Overrides、Root Motion、LOD 和临时 Runtime。无需新增场景组件或在实体上保存播放进度 |
| [AnimatorCore.h](../TomCat/src/TomCat/Scene/AnimatorCore.h)、[图编译器](../TomCat/src/TomCat/Scene/AnimatorCore.cpp)、[控制器编解码](../TomCat/src/TomCat/Asset/Advanced2DAuthoringAssets.cpp) | 已有状态过渡、Blend Tree、LayerMask、Additive、OneShot、IK。OneShot 的 B 输入限定 Clip 或 BlendTree，可用 Bool 上升沿复位，缺少命名分段、实例级路由与窗口清理 |
| [SceneAnimation3D.cpp](../TomCat/src/TomCat/Scene/SceneAnimation3D.cpp) 的 SampleMotion、EvaluateUnifiedPoseWorkerStep、AdvanceAnimations3D | 具备骨骼采样、过渡、单个 Overlay、骨骼子树、并行求姿、足部查询续算和按需更新。Overlay 在图前混合，图可能改写其输出。求姿次数受可见性和 LOD 影响 |
| [TimelineAsset.h](../TomCat/src/TomCat/Asset/TimelineAsset.h)、[SceneCinematics.cpp](../TomCat/src/TomCat/Scene/SceneCinematics.cpp) | 有 60,000 tick/s、片段裁剪、信号跨越排序、轨道绑定和 DirectedAnimation。Timeline 里的 Slot 绑定场景对象。Directed.Owner 有效时统一骨骼求值跳过 PoseProgram，直接复用会绕过图内遮罩与 IK |
| [统一 Animator 脚本](../Managed/TomCat.Managed/UnifiedAnimationAndParticles.cs)、[AnimationFrameEvents](../Managed/TomCat.Managed/Animation3D.cs)、[Cinematics.cs](../Managed/TomCat.Managed/Cinematics.cs) | 有 PlayMotion、SetLayerClip、OnFrame 和 Timeline 批量事件分发。OnFrame 基于片段索引和帧穿越，同一 Clip 重用两次无法单靠这些参数表达实例和段落语义 |
| [SceneRuntime.cpp](../TomCat/src/TomCat/Scene/SceneRuntime.cpp) 的固定步、[骨骼更新](../TomCat/src/TomCat/Scene/SceneAnimation3D.cpp) 的 PrepareRootMotion | FixedUpdate 后、物理前可预推进角色或脚本接收的根运动。物理后再 EvaluateDirectors 和 AdvanceAnimations3D。新增时钟若挂在两次同步路径上，存在重复推进风险 |

**备选路径。** 用 C# 串接 PlayMotion 与 OnFrame 成本最低，可做一次性演示，但会争用基础播放权。扩展 Timeline 能节省部分编辑工作，却要改变导演绑定、姿势图接管和信号生命周期。推荐独立 `.tcmontage` 加图内 Slot，复用时间单位、采样、遮罩、预览交互与事件投递模式。新增工作主要在时序语义、资源管线和工具，现有 GPU 蒙皮与渲染后端保持不变。

## 3. 从一个可复现的连击开始

[Production3D 的 Armature.gltf](../Samples/Production3D/Assets/Models/Armature.gltf) 中 Idle、Walk、Attack 均只有 Hand 旋转通道，Attack 的采样时间上限为 1 秒。[元数据](../Samples/Production3D/Assets/Models/Armature.gltf.tcmeta) 给出了 Attack 子资源句柄 `810000000000000006`。[原脚本](../Samples/Production3D/Assets/Scripts/ArmatureDemo.cs) 已用状态机切换并注册帧事件。建议复制测试场景，保留原样例作回归基准。

下表是建议的测试数据，所有段落区间左闭右开。第二击暂时复用 Attack，便于验证相同源片段能否产生独立通知。正式动作需要补连贯的攻击素材。

| 段落 | 资源时间 ms | 源 Attack 时间 ms | 默认后继 | 第一版测试标记，按段内时间 ms |
| --- | ---: | ---: | --- | --- |
| A1 第一击 | 0–600 | 0–600 | Recover | 160 挥击音效，180–300 命中窗口，320–500 接招窗口 |
| A2 第二击 | 600–1200 | 0–600 | Recover | 160 挥击音效，180–300 命中窗口 |
| Recover 收招 | 1200–1500 | 600–900 | 结束 | 无 |

默认从 A1 直接去 Recover，实际播放 900 ms。若第二次输入落在 A1 的 [320, 500) ms，登记下一段为 A2，到 600 ms 才切换，总时长 1500 ms。240 ms 被打断时立刻关闭命中窗口，后续伤害和接招通知全部取消。测试时设置淡入、淡出为 0，另测有混合时的视觉尾部。

另用 [NightStation 的 Locomotion](../Samples/NightStation/Assets/Locomotion.tccontroller) 复制一份控制器，在呼吸层之后、第一处 FootPlacement 前插 UpperBody 槽，遮罩根为 Spine。用[本骨架的片段](../Samples/NightStation/Assets/Sprinter.gltf.tcmeta)验证腿部相位和 IK，若上身差异不足则制作同骨架测试片段。不能把 Armature 的 Attack 直接当作该骨架的验收素材。

## 4. 资产和图契约

### 4.1 资源、编译结果与播放状态

建议增加 `AnimationMontageAsset`，YAML 顶层 `TomCatAnimationMontage`，Version 1。片段、段落、通知各有非零稳定 ID，名称供显示和脚本查找。内部引用使用 ID。时间用有符号 64 位整数，与 Timeline 同为每秒 60,000 tick，帧率只影响显示和吸附。

| 作者字段 | 首版约束 |
| --- | --- |
| SlotKey、EntrySectionId、BlendInTicks、BlendOutTicks | 默认 FullBody，入口必须存在。淡入和淡出默认各 4,800 tick，可为 0。SlotKey 是稳定键，显示名可单改 |
| Segments[] | Id、ClipHandle、SourceIn、SourceOut、Rate。只接受 SkeletalClip 子资源，裁剪在源时长内，倍率有限且大于零，默认为 1。按数组顺序无缝串联，长度取裁剪时长除以倍率后四舍五入，至少 1 tick，溢出拒绝 |
| Sections[] | Id、Name、StartTick、NextId。首段从 0 开始，其余严格递增，终点由下一段起点或总长度推导。NextId 为 0 表示结束。允许正时长循环，图中标明无自然出口的路径 |
| Notifies[] | Id、SectionId、Key、OffsetTick、DurationTicks。持续 0 为点事件，正值为窗口。起点在段内，终点可等于段尾。首版禁止窗口跨段，同名重叠窗口按 ID 区分 |

片段边界和段落边界相互独立。首版段间直接切换，接缝由素材和裁剪保证，预览支持逐帧检查。淡入淡出只混合动作与输入姿势。整份动作播放速率只影响资源时间，片段倍率只作用一次于源时间映射。

- **共享编译结果**按资产句柄、内容版本和依赖版本缓存。预计算片段前缀时间、段落索引、通知边界及默认路由。绑定时再按目标骨架和 Controller 版本解析 Clip、Slot 与骨骼索引。工作线程不读盘、不解析 YAML。
- **实例**放在 `AnimatorComponent::Runtime` 的可选状态中，记录实例代号、段 ID、局部 tick、余数、循环次数、下一段覆盖、已开窗口、权重和结束原因。跨角色只共享不可变数据。复制实体、Prefab 实例化和重新进 Play 清空实例与回调。
- **热重载**首版采用保守策略。相关资源或骨架版本变化时，在安全点取消旧实例并清理窗口，再验证新资源。失败时保留基础动画和具体诊断，不自动改绑同名片段。

### 4.2 插槽与姿势合成

建议追加一元 `PoseOp::Slot`，有输入 A、唯一 SlotKey 和可选遮罩根。没有活动动作时透传输入。活动时对遮罩子树按权重混合局部平移、缩放和四元数旋转，未选骨骼原样透传。输入姿势始终推进。同一控制器同名槽只允许一次且须可达 Output。缺失骨骼、歧义、无槽或骨架不兼容时拒绝播放并报告原因，禁止退化为全身覆盖。

```text
状态机 / Blend Tree → 现有 Overlay → 图内呼吸层 → UpperBody Slot → 足部 / 瞄准 IK → Output → 骨骼覆盖 → 蒙皮
                                                    ↑
                              固定步产生的只读片段、时间、权重和遮罩
```

这是推荐图顺序。无 PoseProgram 的统一 Skeletal Animator 允许隐式 FullBody，在 Overlay 后、手动骨骼覆盖前执行。有图必须显式接槽。直接 PlayMotion 会使 DirectSkeletalOverrideActive 绕开图，切换到该路径时取消已有动作，有图且处于直接覆盖时拒绝新动作。OneShot 按现有图顺序合成，不加入新组的抢占逻辑。

**兼容陷阱。** [现有编译器](../TomCat/src/TomCat/Scene/AnimatorCore.cpp) 和 [PoseGraphEditor.inl](../Editor/TomCatInut/src/panels/PoseGraphEditor.inl) 用枚举范围判断节点端口和菜单。[样例](../Samples/NightStation/Assets/Locomotion.tccontroller) 将 Output 存为 10。保留 0–10，新 Slot 追加为 11，改用显式节点特征表描述输入数、定时源、权重、遮罩、IK 等能力。求值器在 IK 分支前单独处理 Slot。建议仅含 Slot 的 Controller 使用新版本 v5，无槽资产继续按现有版本规则编码。同步修改 [Codec](../TomCat/src/TomCat/Asset/Advanced2DAuthoringAssets.cpp) 的版本门控、字段白名单、图校验和往返测试。

## 5. 运行时规则

### 5.1 首版只在一个地方推进

1. 在固定步的 `EvaluateDirectors` 之后、`AdvanceAnimations3D` 的 LOD 判断前，主线程统一处理动作命令和推进。即使基础动画的 `Motion.Prepared` 为真也要执行。用固定步编号防重入。编辑器预览、零时长刷新、渲染提交及 FootPlacement 续算不推进游戏时钟。
2. 基于已缩放的固定步长乘 Animator.Speed 和实例速率，换算为 tick 并保留小数余量。暂停或速度为零时冻结，Stop 仍可立即清理。每步按实际经过的区间依次消费片段和段落边界，跨段保留剩余时间。每步最多跨 64 个段落，溢出时取消并报告资源和段 ID，避免异常循环阻塞。
3. 依次计算事件、权重和只读采样请求。片段、时间、权重或槽占用改变时增加 PoseRevision，包括最后一次退出。所有推进逻辑与是否生成调色板解耦。工作线程只读预解析片段和遮罩，使用每角色 Scratch，绝不派发脚本事件。
4. 主线程在下一个安全的托管 FixedUpdate 或 Update 入口前排空事件批次，按场景会话、实体代次、实例代号核对。回调内的 Play、Stop、Jump 排队到下一次动作推进，禁止重入。销毁或卸载先释放原生窗口和所有权，失效对象不再收到托管回调。

**物理边界。** 这一路径在本步物理之后。命中窗口表示动作的逻辑区间，不能倒回本步打开碰撞体。游戏若用下一物理步的触发器，须接受相应延迟。短于一步的窗口仍发完整 Begin/End，精确命中需用区间扫掠或将权威窗口前移到物理前。若必须同一步执行物理判定，先在 P0 验证前移方案，重新估算工期。

### 5.2 控制、事件与抢占

| 场景 | 规定行为 |
| --- | --- |
| Play | 校验资源、插槽、骨架和优先级后才替换旧实例。低优先级拒绝，同级新请求胜出。拒绝时保留旧动作，返回可诊断原因 |
| SetNextSection / JumpToSection | 前者只覆盖当前实例指定段的下一次离开，消费后恢复默认。后者在命令处理时直接进入目标段首，关闭原窗口，不补发跳过的点事件 |
| 循环和跨步 | 入段单独处理 0 tick，正常扫描 (旧时间, 新时间]。同刻先关窗口，再发点事件，再开窗口，各类按稳定 ID 排序。段尾清理后才进入后继。循环的每一轮重新触发 |
| Stop、被抢占、禁用、切换绑定、热重载 | 每个活跃窗口恰好一次 End，带退出原因。随后发出唯一终态 Ended(reason)，区分 Completed、Interrupted、Stopped、Invalidated。已经结束的实例不能再控制新动作 |
| 淡出 | 逻辑结束时即停止新通知。可保留最后一次动作采样，以剩余权重回混基础姿势。抢占时最多一份旧视觉样本，按顺序先旧后新，连续抢占丢弃更早尾部。无权重时释放 |
| Timeline | 导演实际取得该角色的 Animator 轨控制权时抢占，持有期间拒绝 Play，退出后不续播旧动作。单独的相机、声音或信号轨不干预。Transform 轨沿用既有根运动冲突规则 |
| Root Motion | 首版动作永不写 Transform 或 MoveCharacter，保留基础运动根。对 FullBody 也排除配置的运动根，禁止用前冲素材伪装位移，测试角色原地动作和基础位移各自只生效一次 |

**输入时点。** 玩法脚本把按键映射到固定步。原生 `TryQueueNext` 在处理命令时按当前段局部 tick 检查 `begin <= t < end`，通过才写后继。不要依赖晚到的 Begin 回调修改已越过的段尾。首版无亚步输入回溯，过短接招窗应给出警告。点事件只发送语义键和上下文，音效、特效、命中与每目标去重交给玩法层。

### 5.3 C# 调用草案

以下为拟议接口，示例方法分别由首次攻击、再次输入和受击触发。句柄包含所属实体和实例代次。旧实例的命令返回失败。

```csharp
public AssetRef<AnimationMontageAsset> combo;
private MontageHandle active;

void Attack()
{
    var animator = GetComponent<Animator>();
    if (animator.TryPlayMontage(combo, out var handle, start: "A1", priority: 10))
        active = handle;
}

bool FollowUp() => active.TryQueueNext("A1", "A2", window: "Combo");
void Stagger() => active.Stop(blendOutSeconds: 0.05f);
```

另提供 SetNextSection、JumpToSection、IsPlaying、CurrentSection、Position 和可释放的事件订阅。事件携带实例、段落、循环序号、标记 ID、键、时间与原因。命令入队成功与实际播放成功须能区分，异步失效通过结果事件返回。Animator.Pause/Resume 同步冻结和恢复，Animator.Stop/Restart 清理临时动作，PlayState 只切换基础状态。

## 6. 资产管线与编辑工具

### 6.1 需要打通的工程入口

- **注册与导入。** 在 [Asset.h](../TomCat/src/TomCat/Asset/Asset.h)、[Asset.cpp](../TomCat/src/TomCat/Asset/Asset.cpp)、[ImporterRegistry.cpp](../TomCat/src/TomCat/Asset/ImporterRegistry.cpp) 追加类型、扩展名、元数据和导入版本。当前 Timeline 为 16，建议新类型为 17，避免重排。加载前检查版本、数值、ID、引用和数量上限。
- **依赖与打包。** 在 [AssetDatabase.cpp](../TomCat/src/TomCat/Asset/AssetDatabase.cpp) 和 [引用遍历](../TomCat/src/TomCat/Scene/Serialization/AssetReferenceVisitor.cpp) 覆盖脚本字段及 Montage → SkeletalClip → 模型的依赖与重映射。在 [Cook](../TomCat/src/TomCat/Asset/AssetManagerCook.cpp) 验证裁剪和子资源，动态选角只能在绑定时校验的错误延后到 Play。[Mount](../TomCat/src/TomCat/Asset/AssetManagerMount.cpp) 目前以 Timeline 为类型上限，必须同步调整。用只被脚本字段引用的资产做冷启动测试，防止编辑器缓存掩盖漏包。
- **脚本。** 同步 [EngineApi.cs](../Managed/TomCat.Managed/EngineApi.cs) 的枚举和 ExpectedType、[脚本生成器](../Managed/TomCat.ScriptGenerator/ScriptGenerator.cs) 支持列表、Inspector 选择器及原生类型校验。推荐独立版本化 Montage API 表，参考 [ScriptTypes.h](../TomCat/src/TomCat/Scripting/ScriptTypes.h)、[ScriptGlue.cpp](../TomCat/src/TomCat/Scripting/ScriptGlue.cpp) 与 [托管 ABI 生成流程](../Managed/README.zh-CN.md)。旧宿主缺能力时返回明确错误。
- **兼容。** [Version.h](../TomCat/src/TomCat/Core/Version.h) 当前为 TCPAK 9、Managed API 7。先核对新增类型与播放器模板的兼容策略，再决定格式升级，禁止让旧 Player 静默漏读。无需新增场景序列化字段。原 Controller、Timeline、Sprite、旧 Animator3D 及未播放动作的场景都要回归。

### 6.2 编辑器交互提案

按[编辑器组件设计规范](EDITOR_COMPONENT_DESIGN.zh-CN.md)执行。参考 [CinematicEditors.inl](../Editor/TomCatInut/src/panels/CinematicEditors.inl) 的时间轴与隔离预览、[SceneAuthoringEditorsPanel.cpp](../Editor/TomCatInut/src/panels/SceneAuthoringEditorsPanel.cpp) 的资产草稿、[EditorControls.h](../TomCatEditor/src/TomCat/Editor/EditorControls.h) 的共享字段。这些是复用入口，尚无可直接打开的 Montage 面板。

```text
Montage   Combo.tcmontage   [预览角色 ▾]   [播放] [单步]   0.400 s   [应用] [还原]
预览视口                                     选中项 · 接招窗口
                                             键名       Combo
                                             所属段     A1
                                             起点       320 ms
                                             终点       500 ms
段落       | A1 → Recover      | A2 → Recover      | Recover → 结束 |
FullBody   | Attack 0–600      | Attack 0–600      | Attack 600–900 |
点事件     |     ◆ 挥击         |     ◆ 挥击         |                |
窗口       |      [命中] [接招] |      [命中]        |                |
```

- 从 Project 新建或双击资产。Inspector 默认显示类型、来源、Slot、入口和混合，长列表折叠。片段裁剪、分段、后继、通知在专用面板编辑，选择项和 Inspector 共享一份草稿。Animator Inspector 仅在 Skeletal 下增加折叠的只读诊断，显示实例、权重、当前段、下一段、开启窗口和最近拒绝原因。
- 拖入类型正确的 Clip，吸附帧或精确输入时间。单次拖动合并一次撤销，Esc 取消，切换选择保留草稿。只读包禁用写入，外部冲突先提示，删除有引用的段必须先修改后继。缩放和平移不改资源。缺失状态示例为「A2 的 Attack 子资源已丢失，请重新指定 SkeletalClip」，保留原句柄，阻止应用无效草稿。
- 窄至 280 时详情移到 Inspector 单列，工具栏次要项进菜单，时间轴保留横向平移。预览支持按资源时间拖动或按分支路径播放，隔离预览实体，不投递游戏事件、不修改场景。隐藏面板停更。未接入的 Root Motion、多组和并发轨道不显示开关。

## 7. 分期、投入与停止条件

估算假设一名熟悉引擎、C++、C# 与 ImGui 的工程师全职负责，复用已有测试框架和样例，目标为 Windows 桌面 Editor 与 Player。包含模块自测和集成修复，不含新动作美术、跨平台验收和联网。若仅做可行性判断，P0 即为独立决策点。

| 阶段 | 人日 | 交付与通过条件 |
| --- | ---: | --- |
| P0 语义验证 | 3–5 | 内存资产和纯时钟测试，接入无图 FullBody，验证二连击、打断、后台基础动画和 LOD。验证动作不会重复推进，测清物理延迟 |
| P1 运行时与资产 | 7–10 | 编解码、依赖、绑定、缓存、抢占和窗口，显式 Slot 编译与遮罩，NightStation 上身动作和 IK，旧图往返 |
| P2 玩法与交付链 | 4–6 | 版本化 C# API、字段引用、事件批处理、Cook/Mount，独立 Player 可由脚本播放。累计 14–21 人日，可用测试资源做玩法验证 |
| P3 制作工具 | 8–12 | Project、图节点、时间轴、预览、撤销、草稿和诊断，策划无需编辑 YAML 即可完成示例 |
| P4 回归与交付 | 4–7 | 双样例、异常和负载测试、OpenGL/Vulkan 冒烟、使用文档和实测记录 |
| **首版合计** | **26–40** | **约 5–8 个单人工作周，包含 P0** |

若 P0 表明玩法必须在同一步物理前执行窗口或需要动作位移，暂停扩展面板，先统一物理前时钟和 Timeline 所有权。若使用方只需固定单片段且无分支和窗口，保留现有 OneShot 路径即可。

**后续独立立项。** 根运动优先于多轨并发时，先将动作逻辑前移至 PrepareRootMotion 可用的阶段，统一预测与实际导演占用。只允许一个全身根运动来源，按实际经过的源区间分段积分，跳段不累加跳过的位移，兼容 Transform、CharacterController3D 和 IRootMotionReceiver。之后再考虑多组独立实例、遮罩重叠次序、同动作多槽及网络同步。以上未计入首版。

## 8. 验收计划

| 范围 | 可判定的通过条件 |
| --- | --- |
| 时间与分支 | 对第 3 节纯时钟用例，319/320/499/500 ms 输入应分别失败、成功、成功、失败。整步跨 700 ms 且未接招时进入 Recover 100 ms，无 A2 事件。0 tick、跨多轮、跳段、变速和暂停都不重发 |
| 窗口与生命周期 | 240 ms 打断只见一次命中 Begin 和一次带原因的 End，随后唯一终态。旧句柄不能停止新实例。重复 Stop、回调内重播、实体销毁、Play 域重载、资源删除后无残留 |
| 姿势与争用 | 两个角色共享资产但后继互不影响。相同底图和输入下比较 Slot 前后未遮罩骨骼的局部姿势，误差在既有浮点容差内。下游 IK 正常、基础根位移不翻倍，导演退出不补发事件 |
| 运行频率 | 同一固定步输入轨迹在 30/60/144 FPS、离屏、四档 LOD、AlwaysUpdate 开关和足部查询续算下，事件序列与逻辑 tick 一致。不得靠全角色 AlwaysUpdate 达成 |
| 资产与交付 | 引用重映射、缺片、错类型、缺槽、重名骨骼、越界裁剪、非法版本均有定位信息。无槽旧控制器保持原编号，脚本单独引用可在干净 Player 运行 |
| 编辑与性能 | 280/360/520 宽、100/125/150/200% DPI、中英文、长列表、只读、撤销和预览退出逐项记录。对 1/32/128 角色比较无动作与播放时的主线程、工作线程、分配和 P95，稳定播放不逐帧解析资源，无动作不分配动作姿势缓冲 |

建议扩充 [Advanced2DRegression](../Tests/Advanced2DRegression/src/Advanced2DRegression.cpp) 的 TestPoseGraph 和 Timeline 交互用例，纯时钟测试独立于图形设备，托管层扩展 [Managed.Regression](../Managed/TomCat.Managed.Regression/Program.InteropAbi.cs)。交付报告应分列自动化结果、编辑器实操、打包运行和性能测量。当前实测范围见[首版回归记录](ANIMATION_MONTAGE.zh-CN.md#验证记录)。
