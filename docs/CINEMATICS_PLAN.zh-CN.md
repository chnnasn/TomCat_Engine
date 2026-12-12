# TomCat 镜头、动作混合与时间轴设计

本文记录基于 `5e2ab0e` 制定的设计目标。下文保留首期提案，后续实现和实际验证见第 8.2 节。可用编辑器打开[六秒演出工程](../Samples/Cinematics/Project.tcproj)，具体操作和已实现范围见[示例说明](../Samples/Cinematics/README.zh-CN.md)。

## 1. 先做一段能复用的六秒演出

角色原地演示待机、走路和跑步。镜头从全身推到近景，再交还给游戏跟随镜头。关卡作者只需要完成三件事。

1. 在主相机添加 **Camera Brain**。创建全身机位 Wide 和近景机位 Close，设置跟随目标与构图。平时由 Wide 跟随角色，独立于过场工作。
2. 在原 Animator 的 Locomotion 状态里创建 **1D Blend Tree**。用 Float 参数 Speed 驱动 Idle、Walk、Run。游戏代码可以继续调用 `Animator.SetFloat`。
3. 创建 **Timeline** 资产，给场景对象添加 Director，把演员和两个机位拖入绑定槽。动画轨直接采样上述树，镜头轨安排重叠区间，信号轨在第 3 秒发出一次 Peak。复制 Director 后换绑另一名演员和机位，沿用同一资产。

| 时间 | 镜头轨 | 动画轨 | 观察点 |
| --- | --- | --- | --- |
| 0–1.5 s | Wide，垂直视场角 60° | Speed 从 0 上升，1 s 到 2 | 待机过渡到行走 |
| 1.5–2.5 s | Wide → Close，平滑混合 | 2 s 时 Speed 为 4 | 两机位各 50%，视场角 48°，Walk 和 Run 各 50% |
| 2.5–4 s | Close，36° | 3 s 到 6 后减速 | 拖动到 3 s 显示 Run 100%，保持静默 |
| 4–4.5 s | Close → Wide | 继续减速 | 回到游戏机位，无额外默认转场 |
| 4.5–6 s | Wide | 5 s 到 2，6 s 到 0 | 结束释放镜头和姿态，游戏恢复控制 |

Speed 的五个键之间线性插值。镜头片段分别占用 [0,2.5)、[1.5,4.5)、[4,6)。示例采用同一位置、同一朝向、无阻尼，便于单独验证镜头参数。以后再加变速移动、多人对白和音频。角色位移仍归游戏逻辑。

## 2. 实施前的源码边界

| 已有入口 | 已核实行为 | 本次接入点 |
| --- | --- | --- |
| [Scene.cpp](../TomCat/src/TomCat/Scene/Scene.cpp)、[SceneCamera.h](../TomCat/src/TomCat/Scene/SceneCamera.h)、[SceneRuntime.cpp](../TomCat/src/TomCat/Scene/SceneRuntime.cpp) | 主相机取首个启用、层级有效且 Primary 的 C_Camera。正交 Size 是半高，透视 FOV 存弧度，局部前方为 +Z。Pixel Perfect 会替换投影和相机变换 | 主相机仍是唯一输出。先解析镜头，再处理像素对齐 |
| [SceneRender3D.cpp](../TomCat/src/TomCat/Scene/SceneRender3D.cpp)、[Camera.cs](../Managed/TomCat.Managed/Camera.cs)、[AudioSceneRuntime.cpp](../TomCat/src/TomCat/Audio/AudioSceneRuntime.cpp) | 屏幕射线依赖视投影，音频通过 AudioListener 取得位姿 | 共享最终相机结果，显式处理主相机上的监听器 |
| [组件](../TomCat/src/TomCat/Scene/Components.h)、[注册](../TomCat/src/TomCat/Scene/BuiltInComponentDescriptors.cpp)、[引用遍历](../TomCat/src/TomCat/Scene/Serialization/AssetReferenceVisitor.cpp) | 已注册 Camera、PixelPerfectCamera2D、统一 Animator 等，场景资产引用有专门遍历路径 | 新增三个独立组件描述符与引用访问，保留原相机及 Animator 字段语义 |
| [Controller 格式](../TomCat/src/TomCat/Asset/Advanced2DAuthoringAssets.cpp)、[AnimatorCore.h](../TomCat/src/TomCat/Scene/AnimatorCore.h)、[AnimatorCore.cpp](../TomCat/src/TomCat/Scene/AnimatorCore.cpp) | .tccontroller 可读 v1/v2。状态指向单个 Motion，编译图共享，实例持有参数、时钟和过渡。Exit Time 依赖时长 | 扩展 Motion 与采样，沿用状态机及稳定 ID |
| [骨骼运行时](../TomCat/src/TomCat/Scene/SceneAnimation3D.cpp)、[C# 门面](../Managed/TomCat.Managed/UnifiedAnimationAndParticles.cs) | 已有 Sample、SampleFrom、过渡、叠加层、骨骼覆盖、挂点及 PoseRevision。可延迟至渲染求姿态 | 复用采样和调色板。镜头跟随的挂点需提前更新 |
| [Inspector](../Editor/TomCatInut/src/panels/SceneHierarchyDetail.h)、[资源编辑](../Editor/TomCatInut/src/panels/SceneAuthoringEditorsPanel.cpp)、[图视图](../Editor/TomCatInut/src/AnimatorGraphView.h) | 已有注册属性入口、Controller 草稿、状态与过渡选择和图导航 | 扩展现有状态详情，新增独立 Timeline 面板 |

参考范围仅限官方手册中的交互语义。借鉴 [Cinemachine 3.1 Brain](https://docs.unity3d.com/Packages/com.unity.cinemachine@3.1/manual/CinemachineBrain.html) 的机位选择与混合、Unity 6.0 的 [1D](https://docs.unity3d.com/6000.0/Documentation/Manual/BlendTree-1DBlending.html) 和 [2D](https://docs.unity3d.com/6000.0/Documentation/Manual/BlendTree-2DBlending.html) 参数空间，以及 [Timeline 1.8](https://docs.unity3d.com/Packages/com.unity.timeline@1.8/manual/tl-overview.html) 的资产与场景实例分离。TomCat 自行实现，不引入 Unity 包或承诺其文件兼容性。

## 3. 运行顺序与控制权

**Timeline 排时间，Animator 输出姿态，Brain 输出视图。** 三者可单独使用。共享只读编译数据，所有播放状态归场景实例。只允许最终输出点合成一次，禁止轨道逐个写回场景属性。

```text
固定步     物理与碰撞回调 → Director 推进并构建请求 → 游戏 Animator 推进
                           → 姿态合成 → 必需挂点 → 信号安全派发
显示帧     UI / Managed Update → 场景变更同步 → Brain 求解 → 监听器与音频
绘制       最终相机快照 + 已求值姿态 → 3D / 2D / Game 视图
编辑预览   显式时间 + 独立绑定快照 → 同一采样函数 → 预览画面
```

- 当前 `RunFixedRuntimeStep` 推进统一动画，`OnUpdateRuntime` 可执行零到多个固定步，之后才执行 Managed Update。Director 每个成功固定步用 `fixedDt × timeScale` 一次，跟统一 Animator 同步。帧超预算时跟随引擎丢弃积压步。暂停不累计，单步走相同路径。运行时 Play / Seek 请求在下一安全点生效，暂停下显式 Seek 可做零增量求值。
- 游戏镜头在显示帧读取插值后的跟随目标。平滑使用本帧实际推进的模拟时长及插值余量变化，限制为非负；暂停、重复渲染、窗口缩放不重复积分。单步路径 `OnRuntimeStep` 也要发布快照。Timeline 的镜头权重直接来自序列时刻。
- 渲染和 `OnRenderRuntime` 只消费结果。脚本在新快照发布前查询到上一份已发布画面，首帧先建立零增量快照。尺寸变更只重算投影及像素对齐。跟随挂点时标记该骨架为本步必求值，避免视锥外骨骼延迟造成相机循环依赖。
- 控制权键为场景实例、实体 UUID、通道。镜头通道归主 Brain，基础姿态通道归目标 Animator。多个 Director 同时申请时，按优先级降序、Director UUID 升序决胜，失败者只跳过冲突通道并显示占用方。每步重算，释放时直接采用当前有效下层输出。信号独立于视觉通道，以每个播放实例为单位分发。
- 停止、禁用、组件移除、实体销毁、场景卸载和退出 Play 都清理请求、回调及缓存。卸载先失效绑定再处理队列。无需把旧 Transform 或参数快照覆盖回仍在运行的游戏。

## 4. 虚拟相机系统

### 4.1 作者数据与选择

| 所属 | 字段与默认值 | 约束与面板行为 |
| --- | --- | --- |
| CameraBrain | Enabled 开，DefaultBlend 0.35 s，Curve 为 Smooth | 依赖同实体 C_Camera。时长非负，0 为切镜。曲线仅 Linear / Smooth。非主机显示待机原因 |
| VirtualCamera | Enabled 开，Priority 10，AllowGameplay 开 | 优先级为有符号整数。关掉 AllowGameplay 后仍允许 Director 指名。Close 示例关闭此项 |
| 位置 | Body 为 Fixed，Follow 为空，Offset 为 (0,0,0)，Damping 为 0 s | Fixed 取机位世界位姿。Follow 模式要求实体，偏移为世界单位，阻尼非负。2D 保留机位 Z，只跟随 XY |
| 朝向 | Aim 为 Manual，LookAt 为空 | Manual 用机位世界旋转，3D LookAt 要求有效目标。目标重合保留有效朝向，首次回退机位旋转 |
| 镜头 | Lens 为 Inherit，Override 关闭 | 首期沿用输出投影类型。打开覆盖才显示垂直 FOV 或正交半高，初值复制输出值，按 SceneCamera 校验。裁剪面、背景、宽高比仍归输出相机 |
| 2D 构图 | DeadZone 为 (0,0) | 正交 Follow 时可设，宽高为视口比例 [0,1]。超出后仅修正越界量，用有效可视范围计算 |

1. 先走现有主相机选择。无 Brain 完全沿用旧路径，多 Primary 报诊断。虚拟机位无需挂 C_Camera，也不改变任何 Primary 标志。
2. 有效 Timeline 镜头请求优先。否则选择启用、层级有效、依赖完整且允许游戏选择的机位。最高优先级并列时保留当前游戏机位，首次按 UUID 升序。无候选回退主相机原始视图。缺失对象保留原引用，禁止同名补绑。
3. Follow 的平滑系数为 `1 − exp(−dt / damping)`，零阻尼、首次激活、传送重置时直接对齐。先解位置再求朝向，忽略相机缩放。游戏切换从当前实际输出起混，中途打断也从当帧结果起混。目标机位持续更新。
4. 位置、垂直 FOV 或正交半高线性插值，旋转走最短弧 slerp。Smooth 用 `u²(3−2u)`。Timeline 重叠直接给出两端权重，绕过普通切镜混合和历史阻尼。缺失一端时剩余端占满，双方缺失或空档回到游戏。结束时按默认时间交接，若已经回到同一机位则直接接续。突跳 Seek 清空历史。
5. 将结果集成进 `ResolveRuntimeCameraFrame`，最后执行 Pixel Perfect。其有效时禁用正交尺寸覆盖，保留草稿并标明接管来源。注意 `RenderRuntimeScene` 中直接传原始相机的 BeginScene 分支也要消费最终视图。点选、世界和屏幕转换、射线、剔除使用同一快照。AudioListener 仅在挂于该输出相机时读取最终位姿，其他监听器保持原义。

Scene 视图画目标、死区、视锥和当前机位标签。选中机位只显示小预览，明确点击“通过此机位查看”后才临时接管编辑预览。退出恢复编辑视角。后续按需求加入第三人称环绕、碰撞避障、轨道、震屏和多输出通道。

## 5. Animator Blend Tree

### 5.1 让一个状态能引用多段动作

首期只对统一 Animator 的 Skeletal 目标开放 1D。原状态图决定“当前处于移动还是跳跃”，树只决定“移动中走与跑各占多少”。Controller 内嵌树表，同一 Controller 可复用。以下是拟议 v3 的字段节选，省略其他原有字段。

```yaml
Version: 3
States:
  - { Id: 20, Name: Locomotion, MotionKind: 5, TreeId: 30, Speed: 1 }
BlendTrees:
  - Id: 30
    Mode: OneD
    ParameterXId: 10
    CycleSeconds: 1.0
    Children:
      - { Id: 31, Threshold: 0, ClipName: Idle, PhaseOffset: 0 }
      - { Id: 32, Threshold: 2, ClipName: Walk, PhaseOffset: 0 }
      - { Id: 33, Threshold: 6, ClipName: Run,  PhaseOffset: 0 }
```

- 新增 MotionKind 值 5 表示 BlendTree，运行时以 EntryId 携带 TreeId。参数 10 指向既有 Float。参数、状态、树、子项各有非零稳定 ID，重命名和拖动不改 ID。单片段状态沿用原字段，树状态排斥同时设置 Clip。叶子支持 SkeletalClip 资产句柄或当前骨架内片段名，两者互斥。外部动作按现有骨架兼容路径验证。
- 现有编解码器严格检查键和值。单独扩展 Controller 的 Decode / Validate / Encode / VisitAssetReferences，保留 v1 Sprite、v2 读写。仅使用树时升级 v3，打开或预览不改盘。保留原始参数和状态 ID。旧状态级 ClipOverride 若命中树则替换整棵树并提示，首期不做按叶替换。
- `SceneRuntime.cpp` 与 `SceneAnimation3D.cpp` 都有 Controller 转换逻辑。抽出共同的图构建函数，防止把 TreeId 当作同名片段。编译时把参数 ID 和子项解析成索引表，缓存按资产、版本、内容和依赖修订失效。已有绑定快速返回也要识别叶子重导入，按依赖通知置脏。具体骨架的片段索引由实例解析。
- 首期每棵树 2–32 个叶子，禁止嵌套。阈值有限且严格递增，编辑器按阈值排序并保留选中 ID。参数缺失、类型错误、重复阈值、空动作和零时长阻止应用。运行时叶子失效时，仅对仍可用的已选叶子重新归一化，全失效使用绑定姿态并给出定位。打包阶段拒绝已知坏引用。

### 5.2 权重与时间

找到夹住输入 x 的相邻阈值 a、b，右权重为 `clamp((x−a)/(b−a), 0, 1)`，左权重为其补数。越界取端点，精确命中只采一次。参数只改变权重。

- **相位**。CycleSeconds 默认 1，必须有限且大于 0。把它作为树的 MotionMetrics 时长，沿用 AnimatorCore 的速度、循环覆盖和 Exit Time。默认循环。各叶使用相同归一化相位，叠加周期偏移 [0,1) 后乘本片段时长。单次播放末端钳制到最后一帧，禁止回绕。让作者用脚落地的时刻对齐 Walk 和 Run。首期固定周期可能产生滑步，要在预览里标示实际播放倍率。
- **姿态**。在局部骨骼 TRS 上混合平移、缩放和最短弧四元数，归一化后再求全局骨骼。两个状态过渡时先分别求树，再按原过渡权重合成。保持现有过渡中断语义。树之间一次过渡最多四个有效叶子，不把叶列表写入共享图。
- **输出顺序**。游戏基础姿态 → Timeline 基础姿态覆盖或淡入淡出 → 已有 Overlay → BoneOverride → 调色板与挂点。权重或采样时刻变化必须使 PoseRevision 失效，即便时钟停住。不同渲染 pass 共享结果。树只暴露一条状态时钟，禁止每个叶子各发一次帧事件。演出采样不派发游戏片段事件，需精确触发的演出事件用信号轨。
- **下一阶段 2D**。先做笛卡尔平面，输入为两个不同 Float。编译时对不重合、不共线的采样点做固定次序 Delaunay 三角剖分，等价解按稳定 ID 决胜。内部取重心坐标，外部投影到最近凸包边。旋转以最大权重骨骼旋转为基准做同半球加权归一化。方向模式、嵌套、Root Motion 另案。Sprite 保持离散帧输出，暂不提供连续骨骼混合入口。

### 5.3 制作界面

双击状态进入“Controller › Locomotion › Blend Tree”。上方保留参数与返回面包屑，中间显示阈值与权重折线、可拖动的预览游标，下方列出 Motion、Threshold、Phase Offset 和实时权重。右侧显示所选叶详情。移除仍被引用的参数时列出影响并阻止应用。预览值与参数默认值分开，拖动游标不标脏。不为未完成的模式提供菜单项。

## 6. Timeline 与 Director

### 6.1 文件、实例和轨道

新增 `.tctimeline` 版本 1。Project 保存片段、键、标记和**带类型的槽位**。场景 Director 持有资产句柄、槽位到实体的映射和播放配置。资产不保存特定场景 UUID。Prefab 复制和场景叠加时复用已有实体引用重映射，运行时句柄另带场景代次。

| 数据 | 作者字段 | 规则 |
| --- | --- | --- |
| TimelineAsset | Version、DurationTicks、DisplayRate、Slots、Tracks | 时间存为 64 位整数，每秒 60000 tick。显示帧率支持 24/25/30/50/60，默认 30。改帧率不移动内容 |
| TimelineDirector | Enabled、Timeline、Bindings、Priority、PlayOnStart、Wrap | 默认启用、空资产、空绑定、优先级 0、不自动播放、Once。另支持 Loop。时间、播放状态和诊断只读 |
| Slot / Track | Id、Name、Kind、SlotId、Muted | 稳定 ID 标识。镜头片段另引用机位槽，信号发往 Director 所在实体。静音参与运行，独奏和编辑锁仅属面板 |
| Clip | Id、StartTick、DurationTicks、SourceIn、Rate、Payload | 起点非负，长度为正，结束不超资产时长，源偏移默认 0，倍率为正且默认 1。按轨道类型显示适用项 |
| Marker | Id、Tick、SignalKey | 在 [0,DurationTicks) 内。事件键非空，允许同刻多条，按轨道序号、标记 ID 排序 |

**首期只有三类轨道。**

1. **Camera Shot** 绑定 Brain，片段指向 VirtualCamera 槽。相邻重叠区产生 Smooth 混合，首尾相接为硬切，空白段由游戏接管。镜头不显示源偏移与倍率。
2. **Animation** 绑定统一 Skeletal Animator。片段选择骨骼 Clip 或 Controller 句柄 + TreeId。树参数曲线以 ParameterId 寻址，无键使用资产默认值，键间线性插值，两端保持。直接按片段本地时间 `SourceIn + (t − Start) × Rate` 求相位，不回放状态机历史，不写 Animator.SetFloat。循环素材可重复，非循环素材停在末帧。游戏状态机继续推进，剪辑空档权重为零。片段可设首尾淡入淡出，默认 0，在空档边缘与游戏姿态混合，有相邻重叠时优先按重叠区混合。示例两端各淡入淡出 0.2 s。
3. **Signal** 用稳定标记 ID 与字符串键向脚本派发通知。无任意方法反射、无预览副作用。业务状态由游戏负责，跳过剧情后必须达成的任务结果由游戏的结束回调处理。

一个资产中每个输出槽每种通道只能有一条有效轨。不同槽绑到同一个实际输出时，在绑定校验阶段报告冲突。单轨最多两片段重叠，只允许后者起止都晚于前者，禁止包含和三重重叠。混合由重叠起止自动推导，首期不开放独立混合曲线。只读诊断列出未绑定、失效、类型不匹配、占用和停用。单个坏槽只跳过相关输出，其他轨道仍可预览。

### 6.2 播放边界和可重复预览

| 操作 | 时间与输出 | 副作用 |
| --- | --- | --- |
| Play / Pause / Resume | 新播放从 0 开始，Pause 保留当前请求，恢复从原时刻继续 | 首次进入可发 0 点标记一次，恢复不补发 |
| 正向推进 | 用双精度保存不足一 tick 的余量，只对整数区间求交 | 仅发 (上次, 本次] 的标记。跨循环拆段，每圈 0 点单独派发，实例、轮次、标记 ID 去重 |
| Seek / 拖动 | 时间钳制到 [0,时长]。末端预览采最后有效 tick。重建当前片段与权重 | 不补事件，不运行脚本、物理、音频。运行时 Seek 后建立新遍历起点，后续真正越过可再触发 |
| Once 自然结束 / Skip | 清理所有通道，按交接策略回游戏 | 自然结束先发越过的标记。Skip 跳过未经过的事件。二者各发一次结束通知并区分原因 |
| Stop / 销毁 | 停止并释放。Stop 归零，销毁使实例失效 | Stop 不冒充完成，销毁后不派发过期回调 |

运行时信号在固定步安全点按序派发，回调中的播放、停止和删除排队到下一安全点，禁止递归求值。播放轮次和 seek 代次随实例重置。空序列禁止播放。若一次推进超过预设事件预算，应暂停并给出明确诊断，禁止静默漏发或死循环。

编辑器使用独立预览上下文，保存目标初始位姿与资源修订。拖动按绝对时间取样，预览不调用场景 Play。依赖真实物理或脚本的移动目标在预览中保持快照，显示“目标已冻结”。相同绑定快照下正拖、倒拖、直接跳转结果相同。退出面板、换场景、进入 Play 或取消预览时销毁临时输出。已有 Scene 动画预览不能对被接管目标再推进一次。

### 6.3 编辑与资产流转

- 面板顶部依次为资产、绑定实例、局部播放、帧号与吸附。左列轨道标题和绑定，右侧时间尺、片段和标记，底部可展开参数曲线。选中片段后 Inspector 展示起点、长度、来源与适用选项。场景对象切换时可固定当前 Director。无实例仍能编辑资产，预览要求有效绑定。
- 拖动片段主体平移，左右边缘裁剪。左裁时按 Rate 联动 SourceIn，源起点不得为负。帧吸附和片段边界吸附可切换。滚轮以指针位置缩放时间，中键平移。拖动中预显冲突区，松开非法位置恢复原值。拖动一次只产生一条撤销记录。
- 资源草稿独立于场景绑定。修改共享 Timeline 时显示受影响的实例，Apply 前校验外部修订，Revert 只撤草稿。切换资源保留未应用草稿。更换绑定走场景撤销事务。删除槽位后实例保留失效映射，显式清理前不按名称重绑。
- 按[组件规范](EDITOR_COMPONENT_DESIGN.zh-CN.md)使用 EditorUI 行、类型引用框、混合值和集合页脚。多选只改共同字段，结构编辑限单资产。常用项展开，诊断折叠，绑定列表约六行后裁剪。280 宽时标签与长引用分行，360 / 520 宽时稳定分列。Missing 就地提示原 ID 和所需类型。Packages 可读不可写。图形与时间轴只重绘可见区，隐藏预览停止取样。
- 新增 AssetType 与扩展名映射、导入器、引用遍历、依赖失效、Cook 校验和 Player 加载。验证链为场景或 Prefab → Director → Timeline → Controller → 叶子资源。内嵌片段名在已绑定模型上校验。新组件注册独立版本和稳定属性 ID，实体引用参与复制和 Prefab 重映射。旧场景不得自动补 Brain。旧 Player 读取不支持的资产版本时明确报错。

## 7. 脚本接入建议

以下 C# 是调用草案。现有 `Animator.SetFloat` 继续服务游戏，其他新类型和成员需补原生桥接、生命周期校验与托管回归。

```csharp
// 游戏移动控制
animator.SetFloat("Speed", planarSpeed);
wide.Priority = 10;
close.AllowGameplay = false;

// 演出控制，槽位由场景 Director 预先绑定
director.Signal += OnSignal;
director.Finished += OnFinished;
director.Play();
// 调试或跳过时按需分别调用 director.Seek(2.0) 或 director.Skip()
// 对象停用时解除订阅
```

CameraBrain 提供只读当前机位、混合进度和最终镜头。VirtualCamera 支持改优先级、跟随目标及重置阻尼。TimelineDirector 提供 Play、Pause、Resume、Seek、Skip、Stop、只读时间和类型校验的 Bind。通过稳定 SlotId 绑定。跨场景失效、目标类型错误和未加载资产返回有上下文的诊断。新增 ABI 表独立协商版本，不改变既有表布局。

## 8. 推荐拆分与验收

| 阶段 | 交付切片 | 合入前至少验证 |
| --- | --- | --- |
| P0 基线 | 固定步、显示帧、单步及预览的求值入口，测试场景与采样记录 | 同步长下 30/60/144 Hz 的逻辑步一致，重复绘制不推进，旧工程无新增组件也能运行 |
| P1 镜头 | Brain、两种机位模式、构图辅助线、镜头交接与最终相机查询 | 并列选择、切换打断、销毁回退、同实体监听器、正交像素对齐；OpenGL / Vulkan 下画面与射线一致 |
| P2 动作 | Controller v3、1D 求值、状态详情、独立预览与依赖追踪。可与 P1 独立开发 | v1/v2 往返、阈值端点与非法输入、速度突变不重置相位、树间过渡、外部 Clip 重导入、离屏挂点 |
| P3 编排 | Timeline codec、Director、三轨求值、资源面板和 C# | 拖动无事件、循环零点、跨步标记、暂停恢复、两个 Director 冲突、非法重叠、卸载及重新绑定 |
| P4 集成 | 六秒示例、编辑器自动化、独立 Player、性能记录 | 2 s 权重与视场角、3 s 单次 Peak、6 s 控制权释放；无源文件离线加载，复制 Prefab 后引用独立 |
| 后续 | 2D 混合、轨道相机、音频轨与 Transform 曲线 | 音频先确定采样时钟及 Seek 支持，位移先定义与动态刚体和角色控制器的所有权，再开放入口 |

**测试矩阵。** 数值测试中权重非负、和与 1 之差小于 1e−5。六秒示例用固定输入，2 s 时 FOV 误差小于 0.01°。从 0 连播至 2 s 与从 5 s 倒拖到 2 s 对比机位、树内权重和骨骼局部姿态。覆盖缺失机位、丢失演员、错误资源、只读包、跨文件冲突和撤销。编辑器按 280/360/520 逻辑宽度、100/125/150/200% DPI、中英和深浅主题检查。首期以 Windows x64 编辑器和 Player 验收，Linux 做构建与无界面求值回归，Web 单独记录。

**性能记录。** 为镜头选择、树求值、骨骼采样和轨道查询分别打 Profiler 标记。采集 1/50/200 名角色、10/1000 个片段时的活跃叶数、姿态计算次数、分配量和耗时分位数，注明机器、后端与骨骼数。预编译区间索引，连续播放用游标，跳转用二分，按实例复用姿态缓冲。目标是稳定帧不解析资源、不按总片段数全扫。测量后再定平台耗时预算。

### 8.1 首期验证结果

Windows x64 编辑器、CLI 和 Player 构建成功。Advanced2DRegression、SpriteAssetRegression 和托管回归测试通过。六秒示例完成 Cook，独立 Player 在 OpenGL 和 Vulkan 下各以 60 Hz 固定步长运行 366 帧。两个后端在 2 秒处均记录到 48.00° 视场角，Peak 和 Finished 各触发一次。

上表列出完整验收目标。编辑器交互与 DPI 矩阵、大规模性能测试、Linux 和 Web 运行验证仍待完成。

### 8.2 扩展实现与验证（2026-12-12）

[Encore 操作说明](../Samples/Cinematics/README.zh-CN.md#五轨示例-encore)对应本轮实现。上文的阶段表与 2D 三角剖分属于最初设计目标。

- **混合树**。Controller v3 增加 Cartesian2D 和子树 ID。实际采用笛卡尔梯度带算法。每个采样点沿指向其他点的轴计算线性衰减，取最小非负影响后归一化。允许共线点，拒绝坐标重复、非法参数、循环、缺失子树以及过深或过大的展开。根节点控制相位，子树可有独立参数。当前 Timeline 仅对根节点 X 提供参数曲线。
- **Root Motion**。统一骨骼 Animator 可以按骨骼索引提取平移和旋转。空闲和直接播放路径、状态图与混合树使用局部变换。编辑器预览不累积位移。运行时跳过物理、骨骼挂接与 Timeline 接管的角色。用测试副本将 Pelvis 动作改为每周期沿 X 前进 1 个单位，在角色初始旋转 −32° 下以 60 Hz 连播，2 秒后的首次 Update 读数为 (1.7102, 0.0014, 1.0687)，水平位移约 2.017。跨循环位移已实测，旋转叠加与复杂重定向仍需更多用例。
- **相机和编排**。透视相机支持围绕 Follow 目标旋转，震屏在平滑求解后施加，镜头轨用绝对时间求值。沿指定路径移动机位可给虚拟相机绑定 Transform 轨并关闭 Follow。当前曲线采用局部 TRS 线性关键帧。音频轨使用驻留 PCM，按固定步对齐起点和跳转，声部由音频设备播放，尚未验证音画的采样级同步。Solo 适用于所有轨道，锁定只限制编辑。
- **兼容性**。旧场景缺少 Orbit 和 Shake 字段时按默认值读取。原 Sprint 与新增 Encore 均通过打包。高级演出副本在 Windows OpenGL Player 中以固定 60 Hz 播放，2 秒记录 48°，Peak 与 Finished 分别出现一次。
- **界面检查**。在 Windows OpenGL 编辑器中打开五轨资产，检查锁定轨道、Solo、撤销、播放、定位至第 90 帧、Transform 关键帧以及控制器从一维切到二维、平面点选、权重和 Revert。RHIRegression 对 Edit lock、Shake Amplitude、Position、Rotation、Volume 控件组合执行 280、360、520 逻辑宽度和 100%、125%、150%、200% 缩放的越界与高度断言。覆盖范围限于这些操作和控件，未完成逐项人工验收、全主题语言或跨显示器实测。
- **平台**。Windows Debug 构建和原生回归、托管 ABI 回归、Web Release 构建与 Chrome 冒烟测试通过。Web 用仓库内的标准夹具验证托管生命周期、播放器音频、渲染和编辑器状态。Encore 演出的 Web 端到端回放还未验证。当前机器未安装 WSL，也没有可用的本地 Linux 容器运行时，Linux 运行结果待取得。现有 Linux CTest 已包含 Advanced2DRegression。

### 8.3 性能记录

Windows x64 Debug、OpenGL、1280 × 720、固定模拟步长 1/60 秒。每个规模使用一条含 1000 个片段的动画轨，屏幕内 1 个角色，其余在视野外且 AlwaysUpdate 开启。复制的角色使用同一含二维子树的控制器。在脚本 Update 中用 Stopwatch 记录连续调用间的实际间隔，预热 30 帧后取 120 个样本。构建和编辑器仍在后台运行，以下单轮数据仅作为开发基线。

| 总角色数 | P50 毫秒 | P95 毫秒 | P99 毫秒 |
| ---: | ---: | ---: | ---: |
| 1 | 17.239 | 21.733 | 24.069 |
| 50 | 67.761 | 73.628 | 76.097 |
| 200 | 204.643 | 229.992 | 250.529 |

这组数据包含模拟、绘制、等待和调度。200 个角色的结果明显超过 16.67 毫秒预算。另用 Advanced2DRegression 单独测量轨道二分查找与九点二维权重，200 次查找和求值、每轨 1000 片段时 P50 为 355.1 微秒，P95 为 587.5 微秒。该测试不执行骨骼采样和绘制。尚未完成 Release 下的分阶段计时和分配测量。

复查时使用新的输出目录，依次替换角色数 1、50、200。Player 需使用含引擎资源和托管宿主的运行目录。

```powershell
./build/windows/bin/Debug/Advanced2DRegression/Advanced2DRegression.exe --benchmark-cinematics
python Tests/Advanced2DRegression/MakeCinematicsStress.py build/Stress200 --actors 200 --clips 1000
./build/windows/bin/Debug/TomCatCLI/TomCatCLI.exe cook --project build/Stress200/Project.tcproj --output build/Stress200.tcpak
# 在已准备的独立运行目录中指定包的绝对路径
./TomCatPlayer.exe --package <绝对路径>/Stress200.tcpak --headless --fixed-delta 0.016666667 --frames 155
```
