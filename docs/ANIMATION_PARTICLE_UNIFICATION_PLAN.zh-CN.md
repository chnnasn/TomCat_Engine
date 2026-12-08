# Animator 与粒子系统统一方案

日期：2026-12-07。状态：已完成 P0–P6 实施与核心验收（源码基线：`9cbda32`）。实测记录见文末第 13 节。

目标是把 SpriteAnimator / Animator3D 收敛为一个 Animator，把 ParticleSystem2D / ParticleSystem3D 收敛为一个 Particle System。统一作者配置、组件入口、公共运行逻辑、脚本操作和编辑器体验；按动画目标、模拟维度及渲染方式保留必要的执行差异。

界面遵循[编辑器组件设计规范](EDITOR_COMPONENT_DESIGN.zh-CN.md)：沿用当前深灰主题、3 像素小圆角、亮灰下拉、深色引用框、紧凑属性行和可折叠模块。本文扩展能力属于实施目标，不提前展示成现有功能。

## 1. 决策摘要

| 项目 | 推荐决策 |
| --- | --- |
| Animator 对外入口 | 一个 Animator 组件、一个 Animator 面板、一套 Controller / 参数 / 过渡操作 |
| Animator 内部分层 | 公共状态机与时钟；Sprite 和 Skeletal 两种采样及输出适配器 |
| 动画资源 | 保留现有精灵片段和 SkeletalClip 资产类型；以带类型的 Motion 引用统一访问，不重写模型导入产物 |
| Particle System 对外入口 | 一个组件、一套模块式 Inspector、一套播放控制 |
| 粒子可配置轴 | 模拟维度 XY / XYZ、模拟空间 Local / World、渲染 Sprite / Billboard / Stretched Billboard / Mesh 分开配置 |
| 粒子执行 | 共享生命周期、容量、发射调度与模块编排；保留平面和空间采样、积分、渲染适配 |
| 首期范围 | 保住已有 2D/3D 能力，补齐骨骼 Controller 支持与统一作者工作流 |
| 首期排除 | Root Motion、通用属性动画、Blend Tree、二维骨骼导入、Sprite 双图混合、GPU 粒子、粒子碰撞与子发射器、多层状态机 |
| 格式策略 | 显式离线升级；运行时继续只读当前格式；不偷偷重写用户文件 |
| 交付顺序 | 现状基线 → Animator 公共核心 → 骨骼接入 → 粒子公共核心 → 统一组件与迁移 → 编辑工具 → 全链路验收 |

这些排除项不阻断扩展，但不能让首期合并膨胀为重写整个动画、特效与渲染系统。

## 2. 现状与必须保留的能力

| 现有实现 | 已有能力 | 合并时容易遗漏的问题 |
| --- | --- | --- |
| SpriteAnimator / SpriteAnimatorRuntime | 内嵌片段、外部 Controller、Bool/Int/Float/Trigger、状态与条件、Any State、Exit Time、直接片段播放、确定的过渡优先级 | 片段与状态速度组合、停止冻结时钟、大步长跨过渡边界、Trigger 消费、内嵌数据与外部资源的区别 |
| Animator3DComponent / SceneAnimation3D | 骨骼片段引用或名称、播放、循环、速度、交叉混合、AlwaysUpdate；运行时叠加层与骨骼旋转覆盖 | 骨架兼容、片段重启 Epoch、模型更换、相机与阴影裁剪、挂点更新及资源修订缓存 |
| C# AnimationStateMachine | 参数、条件、Trigger、Any 条件、Exit Time、片段覆盖；由脚本显式 Update | 已有 3D 状态机并非空白；显式 Update 与引擎自动更新不能同时驱动一个实例 |
| C# Animator3D 扩展 | CrossFade、SetLayerClip、ClearLayer、骨骼覆盖、AimBoneAt、NormalizedTime、OnFrame | 合并后不能删除上半身叠加、瞄准与帧事件；订阅与回调不能跨 Play 会话残留 |
| ParticleSystem2D | 有种子的平面定向发射、发射率、寿命、尺寸与颜色变化、重力倍率、排序层、Play / Stop | 本地空间、局部 +X 方向、Spread 的完整角宽、Seed=0 回退、停止发射后已有粒子继续运动 |
| ParticleSystem3D | Point/Sphere/Hemisphere/Cone/Box、Burst、Local/World、随机变化、Drag、EndSpeed、旋转、贴图序列、Billboard/Stretch/Mesh、Additive | 局部方向规则、随机数消耗顺序、Burst 触发、容量下降行为、EndSpeed 为倍率、大小等参数的运行时采样时机 |
| TrailRenderer3D | 轨迹寿命、最小采样距离、首尾宽度与颜色、发光与加法混合 | 本轮保留独立组件；它不是发射粒子的一个同义名称，不强行吞并 |

当前 2D 状态机已经处理一个时间步内的多个过渡边界，并限制过渡次数；新核心必须继承这类行为。当前 3D 托管状态机一次 Update 最多选择一个过渡，两者不能不做解释就互换。

## 3. 总体分层

```mermaid
flowchart TD
    Editor[统一 Inspector / Animator 面板] --> Authoring[组件配置与资源草稿]
    Authoring --> Compile[验证与编译不可变描述]
    Compile --> Animator[Animator 实例状态与公共状态机]
    Animator --> Sprite[Sprite 采样与输出]
    Animator --> Skeleton[骨骼采样 / 混合 / 覆盖]
    Compile --> Particle[Particle 实例状态与公共模块调度]
    Particle --> Plane[平面模拟]
    Particle --> Space[空间模拟]
    Plane --> Render[粒子渲染适配]
    Space --> Render
    Render --> R2D[Renderer2D]
    Render --> R3D[Renderer3D]
```

三层数据严格分开：

- **Authoring**：可序列化配置、稳定 ID、资源引用及用户覆盖。
- **Compiled**：只读状态图、参数索引、片段元数据、形状与模块执行计划、资源依赖。按资源与修订共享。
- **Instance**：当前状态、时间、Trigger、混合进度、随机状态、活粒子与输出缓存。每个场景实例独有；不写回资源。

先在旧组件背后抽出公共核心做行为对照，最后切换序列化和用户入口。过渡期间同一实例只能选择一套执行路径，不能让新旧系统各跑一次。

## 4. Animator 设计

### 4.1 统一组件

拟新增 `AnimatorComponent`，Inspector 显示 `Animator`。以下名称是设计名称，最终稳定 ID 在实现时分配。

| 配置 | 含义 |
| --- | --- |
| Enabled | 是否参与动画更新 |
| Binding.Kind | Sprite / Skeletal，按输出目标区分，不使用 2D / 3D 作为资源类型 |
| Controller | 可选 Controller 引用；为空时使用直接片段模式 |
| DefaultMotion | 直接片段模式的类型化引用；支持现有内嵌精灵片段集合的稳定条目引用 |
| PlayOnStart | 创建运行实例后是否自动开始 |
| Speed | 实例播放速度；负值首期不支持，0 冻结动画推进 |
| LoopOverride | Inherit / Loop / Once，保留旧 3D 组件的循环覆盖语义 |
| ClipOverrides | 状态 ID → 同类型 Motion 替换；运行时修改不自动写回资源 |
| SkeletalSettings | AlwaysUpdate 与已有混合默认值；只在骨骼目标下显示 |

首期目标仍绑定同一 Entity 的 SpriteRenderer 或 SkinnedMesh。不存在目标时显示具体依赖错误，不自动修改场景层级。一个实例只有一种输出目标；Sprite 与骨骼不能在同一个 Controller 状态图内任意互跳。

每个 Entity 默认只有一个统一 Animator。同一旧 Entity 同时挂了 SpriteAnimator 和 Animator3D 时，迁移报结构冲突，不能覆盖其中一个。解决方案可以是显式拆分目标子对象，但必须检查 Transform、脚本实体引用和 Prefab 覆盖；首期不自动拆对象。

### 4.2 Controller 与 Motion

继续使用 AnimatorController 资产概念，升级其 schema；不要新建一个只供 3D 使用的 Controller 类型。目标结构：

```text
AnimatorController
  TargetKind: Sprite | Skeletal
  Parameters: [{ParameterId, Name, Type, DefaultValue}]
  States: [{StateId, Name, MotionRef, Speed}]
  InitialStateId
  Transitions:
    [{TransitionId, SourceStateId | AnyState, DestinationStateId,
      Conditions, ExitTime, DurationSeconds, Order}]
```

`MotionRef` 是带类型的引用：精灵 AnimationClip 资产、SkeletalClip 子资源，或明确的内嵌精灵片段条目。编译阶段验证类型、时长和必要依赖，运行热路径只用编译后的索引。

保留 `AssetType::AnimationClip` 与 `AssetType::SkeletalClip` 的原有产物；统一的是播放协议，不要求将 FBX 动画重新导出成精灵片段格式。旧模型 `ClipName` 优先解析成稳定 SkeletalClip 子资源引用；无法唯一解析时报告冲突，不猜测同名片段。

状态、参数、过渡使用稳定 ID，名字用于显示与脚本查询。重命名不破坏过渡、Override 和图位置。图位置放编辑器布局数据中，按 Controller 资源 ID 与 StateId 保存，不随 Cook 进入运行时；从旧名称映射时检测重复和歧义。

内嵌精灵片段不强制复制成新资产。提供单独的“提取为资源”操作；迁移可保留内嵌表并赋予稳定条目 ID。已有外部 Controller 仍为共享资源，不为每个场景实例复制一份。

### 4.3 状态机与时钟契约

1. 参数更新进入实例参数表，Controller 默认值只用于初始化。参数类型错误返回可诊断错误，不隐式创建参数。
2. 同时满足的过渡按明确的 Order 决定；旧数组顺序原样迁移。Any State 与普通过渡放入同一顺序体系，首期不暗增 Any State 优先级。
3. 只有选中且成功进入目标状态的过渡消费其依赖的 Trigger；目标不可播放、其他候选失败时不清空 Trigger。
4. Exit Time 保留现有累计状态时间边界语义；迁移后的旧 2D 范围不扩大。正值边界由有效片段时长计算，比较前处理实例与状态速度，避免速度乘两次。
5. 对引擎驱动图，按时间边界推进并消费剩余时间；保留每 tick 的有界过渡循环，达到限制时给出诊断，不能死循环。
6. Pause / Speed=0 冻结控制与播放时钟；Stop 冻结并退出活动播放，不能在下一帧被条件自动重启。明确 Resume 与 Restart 的区别。
7. 公共时钟记录累计秒数、循环内进度、循环计数和 Restart Epoch，避免把取模后的进度当累计播放时间。
8. 新实例使用引擎模拟 tick 驱动。旧托管状态机构建器使用显式脚本驱动适配，保留调用时点和单次过渡策略；驱动归属必须唯一。迁移到资产图是显式行为升级，不能同时保留脚本 Update 与引擎自动推进。

固定步长用于确定控制推进；表现插值不再推进状态或触发事件。时间缩放仅在统一入口应用一次。预览使用隔离的时钟与实例，不消费游戏运行实例的 Trigger。

### 4.4 两种输出适配器

| 适配器 | 输入 / 输出 | 首期混合策略 |
| --- | --- | --- |
| Sprite | Motion + 时间 → 帧、颜色 / Sprite 引用 → SpriteRenderer | 直接切帧；Duration 必须为 0，非零在编辑和 Cook 验证中明确拒绝 |
| Skeletal | Motion + 时间 → 骨骼姿态 → 混合与覆盖 → 蒙皮矩阵和挂点 | 保留现有 CrossFade；参数化混合时长；校验骨架匹配 |

骨骼顺序明确为：基础片段 / 状态切换混合 → 当前单层 MaskRootBone 叠加 → 程序化骨骼旋转覆盖 → 最终姿态与挂点 → 渲染提交。沿用已有算法，改变顺序必须作为单独行为变更验证。

新 Controller 首期采用不可中断的图过渡：进入过渡即将 CurrentState 指向目标，源与目标片段分别推进，混合完成前不再自动选择下一条图过渡；参数和 Trigger 保留到下一次可求值时点。混合时长按应用场景时间缩放后的模拟秒数计算，不再乘实例 / 状态播放速度。显式 PlayState / PlayMotion 可以中止过渡并重启指定目标；旧托管 CrossFade 的重复调用仍走经过基线验证的兼容策略。后续若增加过渡打断，必须定义当前混合姿态如何作为新源，不能简单换一个 PreviousClip 造成跳变。

首期保留一个运行时叠加层，不将其包装成已支持的多层 Controller。骨骼适配器提供叠加与覆盖能力接口；Sprite 调用此类操作返回不支持，不静默成功。

### 4.5 渲染解耦与事件

现有 3D 逻辑部分姿态工作位于 `SubmitSkinnedMeshes`。统一后把控制推进、事件和必要姿态求解移到动画更新阶段；渲染提交读取结果，不能每个相机、每个阴影 pass 再推进一次。

图与时钟按实例更新。无可见渲染且没有挂点 / 姿态读取需求时可跳过昂贵采样，但不能因此吞掉状态过渡与脚本帧事件。AlwaysUpdate、骨骼挂接及显式姿态查询构成强制求解需求；在渲染输出之外缓存这些依赖。

帧事件保留片段身份、时间区间、循环跨越、Epoch 与场景会话。每个跨越仅触发一次；回调注销、销毁 Entity 或停止 Play 时安全清理。明确初始帧事件规则；大步长多次跨越需要有界分批投递及可见诊断，不能无限阻塞或静默丢弃。旧 OnFrame 的片段索引通过已解析模型的片段映射适配，不把索引当全局稳定资源 ID。

### 4.6 脚本 API

目标公共接口：PlayState、PlayMotion、Pause、Resume、Stop、Restart、SetBool/Int/Float、SetTrigger/ResetTrigger、CurrentState、PlaybackTime、NormalizedProgress 与 ClipOverride。播放状态和直接片段使用不同方法，避免一个字符串既被解释为状态又被解释为片段。

已有 `SpriteAnimator`、`Animator3D` 类可暂作源码兼容外观，内部转发至统一组件；保留旧方法的返回与报错语义。`AnimationStateMachine` 的 OnBool/OnInt/OnFloat/OnTrigger/OnExit 等构建器可生成相同的运行图描述，但保留显式 Update 的驱动策略。将脚本逻辑转成可编辑资产不自动执行，无法静态分析的代码留给显式改写。

旧 Has/Get/Add/RemoveComponent 的行为也必须定义：按统一 Binding.Kind 匹配兼容类型，错误类型不能返回一个看似有效的代理；重复 Add 不产生第二套 Runtime。旧组件名只用于迁移 / 兼容层，新建菜单只出现 Animator。

## 5. Particle System 设计

### 5.1 维度、空间与渲染分开

拟新增 `ParticleSystemComponent`，Inspector 显示 `Particle System`。

- Dimension：XY / XYZ，决定模拟坐标和可用形状。
- Simulation Space：Local / World，决定已生成粒子是否跟随发射器移动。
- Render Mode：Sprite / Billboard / Stretched Billboard / Mesh，决定绘制路径。

这三个设置独立建模，但可用组合由经过验证的能力表约束：首期 XY 支持 Sprite，XYZ 支持三个现有 3D 渲染模式；两者支持 Local / World，其中 XY World 属于新增能力，完成实现及回归后才启用。XY + Billboard 等交叉组合留作扩展，不因字段独立就声称已经支持。

### 5.2 模块与字段

| 模块 | 公共配置 | 按模式显示的差异 |
| --- | --- | --- |
| Main | Enabled、PlayOnStart、Duration、Loop、Capacity、Lifetime、StartSpeed、StartSize、Seed | XY / XYZ、Local / World；旧行为配置由迁移器维护 |
| Emission | Rate、BurstCount、EmissionEnabled | 旧 2D 默认无 Burst；Burst 默认在一次 Restart 后首次启用发射时执行一次，Loop 不自动重复 Burst |
| Shape | 形状及方向参数 | XY 为定向扇区，保留 +X 与 Spread；XYZ 为原有五种形状，保留各自轴向 |
| Motion | Gravity、Drag、EndSpeedFactor、AngularVelocity | XY 显示 XY 值与绕法线旋转；XYZ 显示 XYZ；旧 GravityScale 保留对应换算 |
| Appearance | Start/End Color、Start/End Size | 完整 Alpha；新配置明确出生时取样与随生命周期计算的规则 |
| Variation | Speed / Lifetime / Size Variance | 默认零；平面扩展完成后才提供非零配置 |
| Renderer | 类型化资源引用、混合模式 | Sprite 的 SortingLayer / Order；3D 的 Stretch、Mesh、Additive 与现有深度 / 材质行为 |
| Texture Sheet | Columns、Rows | 先保留当前 3D 路径；Sprite 切片与图集不是简单的格数替代 |
| Preview / Diagnostics | Play、Pause、Stop、Restart；活粒子数、发射状态、时间 | 不把 Preview 开关、预览时钟和活粒子写入场景资产 |

模块只负责组织数据；没有真实开关的模块仅折叠，不添加无效 Enabled。首期保留现有线性首尾插值，不引入完整曲线与渐变资产编辑器。

### 5.3 播放状态与时间

统一区分运行、暂停、停止发射和清空：

| 操作 | 发射 | 已有粒子 | 时钟 / 随机状态 |
| --- | --- | --- | --- |
| Play / Resume | 按 EmissionEnabled 继续 | 继续模拟 | 保留进度 |
| Pause | 暂停 | 冻结 | 冻结 |
| StopEmitting | 停止 | 继续模拟至死亡 | 发射计时停止，存活模拟继续 |
| StopAndClear | 停止 | 清空 | 不自动开始下一轮 |
| Restart | 从头按配置开始 | 清空旧粒子 | 重置发射计时与确定的 Seed，重新允许 Burst |

Enabled=false 暂停整个系统的更新与绘制，不自动销毁状态。非循环 Duration 结束只停止发射，仍允许存活粒子结束生命。IsPlaying、IsEmitting、IsAlive、IsPaused 是不同状态，API 与诊断不能混用。

新规范使用统一固定模拟步长和独立预览实例。对超长帧设置工作量上限，保留未消费时间并报告落后量；预览可以采用有说明的交互性限幅，不能把其结果冒充游戏确定性回放。

同一 Seed、配置、事件输入和 tick 序列应可复现；不承诺不同浮点平台逐位相同。固定随机数算法及每种 Shape 的取样顺序，不因渲染器变化消费额外随机数。

### 5.4 运行时和渲染路径

- 编译一次模块执行计划，在每个系统更新外层决定平面 / 空间策略；避免每个粒子逐模块虚调用或每帧按字符串查属性。
- 容量预留，复用工作缓冲与提交缓冲；不能每帧重建粒子材质、加载模型或解析贴图。
- 初期可以保留现有紧凑 2D / 3D 存储作为内部 variant，统一调度与 API；测量后再决定是否换成共享 SoA。不能让一个平面粒子携带整套骨骼 / 模型数据。
- 保留 Renderer2D 的批处理、排序层与稳定顺序，以及 Renderer3D 的透明、加法与资源缓存语义；不是把 Sprite 全送进 PBR 路径。
- World 模式在出生时变换位置和速度，Local 模式在提交时应用发射器变换；方向变换、缩放及非均匀缩放按明确规则处理。旧 3D 世界速度当前移除变换缩放，应作为迁移对照项。
- 新配置的 Dimension 或 Simulation Space 变化要求清空 / Restart，不自动重新解释已存在的粒子坐标；预览保留配置修改的 Undo，运行时返回明确的重启要求。
- 运行时改参数按字段定义作用范围：新粒子取样参数只影响后续出生；重力等每 tick 读取；外观是否即时影响全部粒子必须明确。旧 2D 出生时保存尺寸、旧 3D 使用当前尺寸参数等差异需迁移保留或报告。
- 新配置 Capacity 降低时保留已有粒子直至死亡，暂停新发射直到满足容量；旧 3D 立即截断行为通过旧策略保留，不静默改变旧脚本语义。

### 5.5 旧粒子映射

| 旧值 | 新表示 / 迁移规则 |
| --- | --- |
| ParticleSystem2D | XY + Local + Sprite；不改变实体 Transform 和排序 |
| Direction / SpreadDegrees | XY 定向扇区；Spread 为完整角宽，不误作单侧半角 |
| GravityScale | Gravity=(0, -9.81 × scale, 0)，使用旧局部坐标语义；兼容 API 做双向映射 |
| 2D Seed | 原样保留，Seed=0 仍按原规则处理 |
| 2D Stop(clear=false) | StopEmitting；已有粒子仍模拟，不能转成 Pause |
| ParticleSystem3D.WorldSpace | 对应 Simulation Space；保留速度变换语义 |
| 3D Emitting | 初始发射开关；与 PlayOnStart、Pause 分开，原有关闭后重置发射累积的规则纳入兼容策略 |
| 3D Shape / RenderMode | 显式枚举映射；未知值报告而不是默认成 Point 或 Billboard |
| 3D Random | 旧初始随机状态按原默认值生成；不随意自动生成随机 Seed |
| EndSpeed | EndSpeedFactor，不改成绝对终速 |
| Box Radius | 共用 HalfExtent，不能假造独立 XYZ 尺寸 |
| Preview | 迁为编辑器预览偏好；移除配置时记录迁移报告，不影响 Player |

迁移不能只复制同名字段。旧循环计时、首次 Burst、死亡移除、容量变化、随机序列、出生时刻与边界帧必须有固定输入对照样本。

推荐统一 Runtime 内提供有版本标记的旧语义策略 `Legacy2D / Legacy3D`，只由迁移器产生，不在新建组件菜单暴露。它们共享配置和调度，但保留必要的随机与积分差异。提供单独“升级模拟行为”操作，先对比预览再写入新策略。若实现成本不可接受，应明确把该部分列为有报告的破坏性升级，不能声称效果无变化。删除旧语义策略前必须完成全部受支持样例迁移，并停止承诺读取对应旧策略数据。

## 6. Inspector 与编辑工作流

### Animator

顶部顺序：Binding / Controller → Play On Start / Speed → 直接模式的 Motion / Loop → 骨骼专属设置 → 当前状态摘要 → 打开 Animator。Controller 已绑定时不再显示无效的 Initial Clip；初始状态由 Controller 提供。

Animator 面板统一参数列表、状态图、选中状态 / 过渡 Inspector。状态 Motion 引用选择器按 TargetKind 过滤；Sprite 隐藏不支持的过渡混合时长，导入非法非零值仍报错；Skeletal 显示 Duration。运行时状态高亮、Trigger 和进度为观测数据，默认不保存。

骨骼叠加 / 程序化覆盖首期在 Runtime 折叠区观测，通过能力 API 操作；未做作者数据与序列化前，不新增虚假的 Layers 编辑页。空 Controller 的引导、缺失片段、骨架不匹配都应能定位到具体资源或状态。

### Particle System

使用 Main、Emission、Shape、Motion、Appearance、Variation、Renderer、Texture Sheet 的折叠结构。预览工具栏固定在组件上部，进入 Play 或开始独立预览后直接调参数观察；每次拖动形成一次撤销，不因 Inspector 重绘自动重新播放。

新建菜单只给一个 Particle System，创建时可选“平面精灵”“空间粒子”预设。预设只初始化配置，不成为新的组件类型。切换维度和渲染模式前显示不适用字段与重启影响；未激活的配置保留，但 Cook 不收集仅供编辑保留的无效模式资源。

颜色继续深灰主题，不因统一改成白色。所有标签、数值、引用、圆角、窄面板与 DPI 规则遵循统一设计规范。

## 7. 迁移、版本与兼容范围

### 7.1 显式升级工具

在现有 TomCatCLI 或独立迁移工具中实现新的升级子命令；本文不指定一个当前不存在但看似可运行的命令。先提供只读分析，再写入隔离输出目录，最后验证与应用。

处理步骤：

1. 记录引擎基线、项目版本、输入路径及内容 Hash，扫描场景、Prefab/变体、Controller、内嵌动画、样例、模板和脚本引用。
2. 生成稳定 ID 与字段映射表、冲突列表、所需代码修改、资源依赖变化；任何歧义先报告。
3. 在输出副本转换文档，不直接逐文件覆盖原项目。新生成资源的 ID 持久写入映射表，重复执行结果稳定。
4. 更新实体组件类型、属性路径、Prefab Baseline / Override / Attachment 引用，以及脚本序列化的组件引用。保持 Entity UUID 和不相关脚本 AttachmentID。
5. 校验所有引用、类型、状态图、骨架、场景和 Prefab 继承；失败不发布半套结果。应用前检测源文件 Hash 是否变化。
6. 显示精确差异及行为变化；应用使用备份、日志和可恢复事务。跨多个文件不宣称文件系统天然原子提交，要可检测中断并恢复。
7. 用新版工具重新 Cook、重新构建脚本与 Player；验证旧引擎无法误读新数据，错误信息可理解。

首版迁移器只承诺从核对并测试过的明确源版本升级，不承担任意历史版本兼容。运行时 loader 继续只读当前格式，迁移解码器与 Player 分离。

### 7.2 特殊冲突

- 同实体双 Animator 或双粒子组件：报告冲突；不把两组粒子参数取并集，也不静默丢一个发射器。将来可增加显式拆分工具，首期由项目迁移步骤处理。
- Sprite 内嵌图与 Controller 共存：遵循原来实际生效源；保留未使用数据的迁移记录，不把失效草稿当成新主图。
- 3D 脚本状态机：保持程序构图与手动推进兼容入口；自动生成 Controller 资产仅对已识别、可完整表达的配置提供可审阅转换。
- 外部模型同名片段、缺失资源、骨架不匹配：保留原信息并阻止该条目迁移通过，不能随意绑定第一个候选。
- 动画事件、Prefab 属性覆盖和自定义工具可能引用组件 / 属性 ID；这些引用也必须扫描，不只处理场景 YAML。

### 7.3 版本和 API

新组件分配新的稳定 TypeId / PropertyId，旧 ID 不复用为另一含义。旧类型保留在迁移与兼容映射中；新作者数据只写统一类型。

现有 `Version.h` 要求严格版本匹配：涉及 Scene、Prefab、Controller schema、Managed API、Native API 与 Module ABI 时，按真实变化逐项评估并升级；不因为同属一次改造就盲目递增全部格式，也不省略必要版本变更。TCPAK 容器布局未变时不一定改容器版本，但包内新数据与 Player 能力必须校验，旧包重新 Cook。

修改描述符后通过 [Generate-Component-Proxies.ps1](../Scripts/Generate-Component-Proxies.ps1) 生成代理，不能手改生成文件。兼容包装写在单独的手写 partial / facade 中。Native 函数表布局变化必须版本化；不把新回调塞进旧 ABI 假装兼容。脚本与原生扩展重新编译，不承诺旧二进制直接运行。

## 8. 资源缓存与 Play 生命周期

统一系统应接入资源修订机制，不通过“进入 Play 清空所有资源”解决一致性问题。

| 数据 | 生命周期与失效 |
| --- | --- |
| 编译 Controller | 按 Controller 句柄、schema/编译器版本、内容修订与依赖 Motion 修订共享；改图或片段元数据才重新编译 |
| 片段与骨架 | 资源级共享不可变数据；骨架拓扑变化才重建绑定，普通时间推进不重新解析模型 |
| 粒子配置执行计划 | 配置修订、模块版本及活动资源依赖变化才重建；运行实例的活粒子单独存储 |
| GPU 材质 / 贴图 / Mesh | 复用现有缓存与所有权；参数变动不等于整个资产失效；销毁遵循渲染线程与在途帧规则 |
| Play 实例 | 每次创建新的时钟、参数值、Trigger、混合状态、粒子、随机状态与事件订阅；不复用上次 Runtime |
| 编辑器预览 | 独立 Session，不复用 Play 实例；停止预览释放实例引用，不清理全局共享缓存 |

编译或加载任务完成时校验资源修订与场景 Session；过期结果丢弃，不能挂回已销毁对象。失败状态可诊断且可重试，不把失败当成成功缓存。热更新按 tick 边界切换完整快照；状态仍存在时尽量保留当前状态与时间，状态被删时使用明示的回退策略并报告。

具体回退规则：当前 StateId 仍存在且 Motion 类型兼容时保留状态，按新时长夹取或归一化当前进度；当前状态被删时回到新 InitialState 并清除过渡；参数按 ParameterId 和类型保留，否则恢复默认；骨架拓扑或粒子模拟维度变化要求重新绑定 / Restart，不能复用旧实例缓存。

依赖失效按反向引用传播，不能只检查 Controller 自身 revision。资源缺失时保持作者数据原样；运行实例采用清晰的停止 / 保持最后输出策略，不写入零句柄“修复”资产。

## 9. 实施阶段与建议提交顺序

| 阶段 | 工作与主要落点 | 完成门槛 |
| --- | --- | --- |
| P0 基线与行为契约 | Components、SpriteAnimation、Advanced2D、SceneAnimation3D、托管 API；收集现有游戏与示例回放 | 固定输入、时间步、Seed、状态与输出样本；列出已知 bug，修复与重构分开提交 |
| P1 Animator 公共核心 | 抽出独立的参数 / 状态 / 过渡 / 时钟与编译描述；Sprite 先接入 | 原有 Sprite 行为回归通过；输出适配器不拥有第二套状态机 |
| P2 Skeletal 接入 | 解耦更新与提交；接入 Controller；保留叠加、覆盖、挂点和帧事件；兼容托管构图 | 3D 游戏行为、事件次数、骨骼输出一致；单实例唯一驱动 |
| P3 粒子公共核心 | Main / Emission / 生命周期 / 容量 / Seed 与模块调度；接入两种模拟与渲染路径 | 相同旧输入的对照通过，所有行为差异已归入策略或升级报告 |
| P4 统一数据与迁移 | 新组件描述符、Controller schema、离线转换、Prefab / 引用映射、API 与代码生成 | 升级幂等、失败可恢复、Cook 依赖完整；旧二进制拒绝不兼容数据 |
| P5 Editor 工作流 | 一个 Animator、一个 Particle System；专用图与模块 UI；资源选择、预览、Undo / 多选 | 深色设计规范和窄面板验收；不显示尚未实现能力 |
| P6 示例、文档与发布验证 | 显式迁移游戏/模板；重新 Cook，验证 Editor 与 Player、后端及托管接口 | 所有发布门槛通过后才讨论进入 1.0.0；合并代码不等于可立即发布 |

建议按可评审单元提交：行为修复与回归 → 公共运行核心 → 目标适配 → 格式/API/迁移 → Editor → 示例 → 文档。每个阶段能构建与测试；不能将所有改动压成一个提交，也不长期只做双入口 UI 而留下两套独立核心。

## 10. 验收矩阵

| 范围 | 必须覆盖 |
| --- | --- |
| Animator 公共核心 | 参数类型错误、Trigger 只消费一次、过渡顺序、AnyState、自循环保护、退出时间边界、零速、停止、重启、大步长与多小步对照 |
| Sprite | 内嵌与资源片段、帧时长、Loop/Once、直接播放、外部 Controller、覆盖引用、缺帧资源；精灵混合非零时正确拒绝 |
| Skeletal | ClipName/资源、外部骨架兼容、CrossFade、单层遮罩、骨骼覆盖、Aim、挂点；多相机不重复更新，离屏事件不丢失 |
| 事件与生命周期 | 首帧、循环跨越、Restart Epoch、回调注销/销毁对象、重复 Play/Stop、场景卸载与 Session 隔离 |
| 粒子行为 | 固定 Seed、XY/XYZ、Local/World、方向和角宽、重力、Burst、非循环终点、颜色 Alpha、出生参数/即时参数、容量变化、Stop/清空/暂停区别 |
| 粒子输出 | 2D 排序与批处理，3D 三种模式、贴图序列、加法透明、空资源回退、发射器移动/旋转/非均匀缩放 |
| 迁移 | 单组件和双组件冲突、Prefab 嵌套/变体/覆盖、内嵌数据、重名片段、ID 稳定、缺失资源、失败恢复、重复运行与输入并发修改 |
| 缓存 | 连续 Play 不重新导入未修改模型；修改单个片段只影响依赖者；旧异步结果不污染新 Session；停止释放实例而非清空全库 |
| 脚本与构建 | 新旧源码 API、Has/Get/Add/Remove 的类型匹配、生成代理、Native ABI 错配、Cook 依赖、独立 Player 无 Editor 缓存启动 |
| 编辑器 | 深灰主题、模式条件字段、骨架/资源错误、模块折叠、预览参数修改、Undo/Redo、多选、280/360/520 宽度和多档 DPI |

优先扩展已有 Advanced2DRegression、Renderer3DRegression、Editor3DRegression、ImporterRegression 与托管测试；公共核心的确定性测试应可脱离 GPU。OpenGL / Vulkan 的视觉验证分别执行，Web 若该能力不在当前支持范围则明确排除，不能用桌面通过代替。

性能记录比较相同硬件、构建、场景与预热条件：1k / 10k / 100k 粒子，少量与大量 Animator，空闲 / 编辑预览 / Play，CPU P50/P95/P99、分配次数、内存、Draw Calls、首次与重复 Play 延迟。建议门槛为稳定负载 P95 不劣化超过 5%，热路径无新增持续堆分配；这是待基线校准的目标，不是已测结果或跨机器承诺。

## 11. 主要风险与收敛方式

| 风险 | 处理 |
| --- | --- |
| 只合并名称，内部仍维护两套状态机 | P1/P2 以共享编译描述和求值核心验收，旧 API 只作适配 |
| 为统一而删掉 3D 高级能力 | P0 固定叠加、覆盖、帧事件和挂点样本，P2 必须全部通过 |
| 合并后已有粒子效果改变 | 记录 Seed 与步进；旧语义策略 / 明确行为升级；不靠“看着差不多”验收 |
| 同实体双组件造成身份损失 | 迁移报告结构冲突，禁止静默覆盖或自动拆分 |
| 抽象层导致每帧分配与虚调用 | 编译执行计划、索引访问、批量更新与缓冲复用，按基线测量 |
| Controller 共享引发实例串状态 | 共享不可变图，参数、Trigger、时间与事件严格实例化 |
| 资源缓存失效扩大 | 依赖 revision 与 Session 校验，避免全局清空 |
| 迁移影响已有游戏发布 | 使用项目副本、可恢复升级日志、重新 Cook 与 Player 回放；未达标不切发布线 |

完成定义：新项目只需要学习一套 Animator 和 Particle System 工作流；旧项目有明确且可验证的升级路径；已经支持的游戏制作能力不退化。此时才算完成统一，而非把四个组件显示成两个名字。

## 12. 源码依据

- [组件结构](../TomCat/src/TomCat/Scene/Components.h)
- [Sprite 状态机](../TomCat/src/TomCat/Scene/SpriteAnimation.h)
- [Sprite 图编辑辅助](../TomCat/src/TomCat/Scene/SpriteAnimatorAuthoring.h)
- [Controller 与精灵片段资源](../TomCat/src/TomCat/Asset/Advanced2DAuthoringAssets.h)
- [Controller 加载与场景调度](../TomCat/src/TomCat/Scene/SceneRuntime.cpp)
- [骨骼动画运行与提交](../TomCat/src/TomCat/Scene/SceneAnimation3D.cpp)
- [3D 托管动画与状态机](../Managed/TomCat.Managed/Animation3D.cs)
- [2D 粒子运行时](../TomCat/src/TomCat/Scene/Advanced2D.cpp)
- [2D 粒子提交](../TomCat/src/TomCat/Scene/SceneRender2D.cpp)
- [3D 粒子运行与提交](../TomCat/src/TomCat/Scene/SceneParticles3D.cpp)
- [稳定组件标识](../TomCat/src/TomCat/Scene/ComponentRegistry.h)
- [版本与严格格式边界](../TomCat/src/TomCat/Core/Version.h)

## 13. 实施与实际验收记录（2026-12-07）

### 已落地模块

- **P0 行为基线**：在 [Advanced2DRegression.cpp](../Tests/Advanced2DRegression/src/Advanced2DRegression.cpp) 新增 `TestP0AnimatorAndParticleBaselines`，固定 SpriteAnimator 过渡/Trigger/大步长、2D 粒子清空与重力缩放、3D 粒子五种形状确定性 LCG 序列及容量截断基线。
- **P1 AnimatorCore**：新增 [AnimatorCore.h](../TomCat/src/TomCat/Scene/AnimatorCore.h) / [AnimatorCore.cpp](../TomCat/src/TomCat/Scene/AnimatorCore.cpp)，实现共享 `CompiledAnimatorGraph`、实例隔离 `AnimatorGraphInstance`、Trigger 先验可播性消费、Sprite 拒绝非零 `DurationSeconds`、Skeletal 不可打断过渡混合、`MaxTransitionsPerTick = 64` 环路保护、热重载按稳定 ID 保留进度；[SpriteAnimation.h](../TomCat/src/TomCat/Scene/SpriteAnimation.h) 收敛为 Sprite 输出适配器，由 `TestP1AnimatorCoreContracts` 回归锁定。
- **P2 骨骼解耦与接入**：重构 [SceneAnimation3D.cpp](../TomCat/src/TomCat/Scene/SceneAnimation3D.cpp)，分离时间/状态机推进（离屏也推进以不丢事件）与可见姿态求解（按 `PoseRevision` 缓存，多相机/阴影复用 `Palette`），保留单层 `MaskRootBone` 叠加、程序化 `BoneOverrides`、`BoneAttachment` 与帧事件每 tick 32 次上限诊断；在 [Renderer3DRegression.cpp](../Tests/Renderer3DRegression/src/Renderer3DRegression.cpp) 新增多相机姿态复用、骨骼状态图过渡与离屏推进校验。
- **P3 ParticleCore**：新增 [ParticleCore.h](../TomCat/src/TomCat/Scene/ParticleCore.h) / [ParticleCore.cpp](../TomCat/src/TomCat/Scene/ParticleCore.cpp)，将维度（`XY`/`XYZ`）、模拟空间（`Local`/`World`）、渲染模式（`Sprite`/`Billboard`/`StretchedBillboard`/`Mesh`）与语义策略（`Unified`/`Legacy2D`/`Legacy3D`）正交解耦，统一 7 个显式播放接口与组合合法性校验，接入 [Advanced2D.cpp](../TomCat/src/TomCat/Scene/Advanced2D.cpp) 与 [SceneParticles3D.cpp](../TomCat/src/TomCat/Scene/SceneParticles3D.cpp)，由 `TestP3ParticleCoreContracts` 回归锁定。
- **P4 统一组件、Controller v2、托管 API 与离线迁移**：
  - 在 [Components.h](../TomCat/src/TomCat/Scene/Components.h)、[ComponentRegistry.h](../TomCat/src/TomCat/Scene/ComponentRegistry.h)、[BuiltInComponentDescriptors.cpp](../TomCat/src/TomCat/Scene/BuiltInComponentDescriptors.cpp) 注册 `TomCat.Animator`（`0x9f0000000000002d`）与 `TomCat.ParticleSystem`（`0x9f0000000000002e`），在 [AssetReferenceVisitor.cpp](../TomCat/src/TomCat/Scene/Serialization/AssetReferenceVisitor.cpp) 按活跃模式收集 Cook 依赖。
  - 在 [Advanced2DAuthoringAssets.h](../TomCat/src/TomCat/Asset/Advanced2DAuthoringAssets.h) / [.cpp](../TomCat/src/TomCat/Asset/Advanced2DAuthoringAssets.cpp) 支持 Controller v1/v2（`TargetKind`、稳定 `Id`、`MotionKind`、`ClipName`、`DurationSeconds`）。
  - 在 [ScriptTypes.h](../TomCat/src/TomCat/Scripting/ScriptTypes.h)、[ScriptGlue.cpp](../TomCat/src/TomCat/Scripting/ScriptGlue.cpp)、[ScriptGlueComponents.cpp](../TomCat/src/TomCat/Scripting/ScriptGlueComponents.cpp) 新增版本化能力 `TomCat.UnifiedAnimationParticleApiV1`，在 [UnifiedAnimationAndParticles.cs](../Managed/TomCat.Managed/UnifiedAnimationAndParticles.cs)、[Animation3D.cs](../Managed/TomCat.Managed/Animation3D.cs)、[Entity.cs](../Managed/TomCat.Managed/Entity.cs) 提供统一 C# `Animator` / `ParticleSystem` 与旧组件兼容门面，并同步重新生成 `ComponentProxy.Generated.cs`、`ManagedAbiLayout.generated.h`、`NativeCallSignatures.cs`。
  - 新增 [AnimationParticleMigrator.h](../TomCat/src/TomCat/Scene/AnimationParticleMigrator.h) / [.cpp](../TomCat/src/TomCat/Scene/AnimationParticleMigrator.cpp) 与 `TomCatCLI migrate-vfx`（[TomCatCLI.cpp](../Tools/TomCatCLI/src/TomCatCLI.cpp)），并在 [SceneMigrationRegression.cpp](../Tests/SceneMigrationRegression/src/SceneMigrationRegression.cpp) 验证冲突阻断、staging、幂等、`--apply` 备份及 `--recover` 恢复。
- **P5 编辑器工作流**：更新 [SceneHierarchyDetail.h](../Editor/TomCatInut/src/panels/SceneHierarchyDetail.h)、[SceneInspectorPanel.h](../Editor/TomCatInut/src/panels/SceneInspectorPanel.h) / [.cpp](../Editor/TomCatInut/src/panels/SceneInspectorPanel.cpp)、[SceneAuthoringEditorsPanel.cpp](../Editor/TomCatInut/src/panels/SceneAuthoringEditorsPanel.cpp)，实现深色统一 `Animator`（绑定目标、缺失目标提示、Controller/直接 Motion、折叠只读 Runtime 诊断）与 `Particle System`（固定预览条、重启提示、兼容策略升级、无假开关折叠模块、按维度过滤渲染器）Inspector；新增菜单隐藏 4 个旧组件入口并提供 2D/3D 粒子预设；Controller 资产编辑器支持 `Target Kind` 切换、骨骼片段/`Clip Name` 与骨骼 `Blend Duration`。
- **P6 示例与文档**：通过 `TomCatCLI migrate-vfx --apply` 迁移 `Samples/Production3D` 场景，并将 `ArmatureDemo.cs`、`EmissionDemo.cs` 及 `Samples/Production3D`、`Tools/TomCatCLI`、`Managed` 文档更新至统一 API。

### 实际执行的验收结果

- `Scripts/Generate-Component-Proxies.ps1 -Check`：通过。
- `Scripts/Run-Regressions.ps1 -Configuration Release`：全部通过（退出码 0），包含：
  - Managed Release 构建（0 warning / 0 error）与 `TomCat.Managed.Regression`（current & legacy Physics3D 表、ABI 布局与 Web 签名一致性）
  - 5 套原生解决方案构建（`Tests.sln`、`Player.sln`、`Editor.sln`、`Builder.sln`、`Tools.sln`）与 `Build-PlayerTemplate.ps1`
  - 全部 17 项原生回归（`Renderer3DRegression` CPU + OpenGL GPU、`Editor3DRegression`、`PhysicsRegression`、`Physics3DRegression`、`SpriteAssetRegression`、`Advanced2DRegression`、`ScriptCompilerRegression`、`P0SafetyRegression`、`SaveDataRegression`、`SceneMigrationRegression`、`ModuleSdkRegression`、`EditorRecoveryRegression`、`AudioRegression`、`ImporterRegression`、`InputRegression`、`ProfilerRegression`、`RHIRegression`）
  - `Run-CSharpPlayerSmoke.ps1`、`Run-CoinRunnerSmoke.ps1`（完整 2D 游戏验收）、`Run-ModulePublishSmoke.ps1`、`Run-AutomationRegression.ps1`
- 已迁移 `Samples/Production3D` 独立 Cook + Player 双后端实测：
  - `TomCatCLI migrate-vfx --project Samples/Production3D --apply` 与二次 `--analyze-only` 幂等校验（0 诊断）：通过。
  - `TomCatCLI cook` 与 `TomCatCLI pak --inspect`：通过（9 个包条目，实体 `705 Animated armature` 含统一 `Animator`，`706 Hand light` 含统一 `ParticleSystem`，零 `NOT IN PACKAGE` 缺失引用）。
  - 独立 `TomCatPlayer.exe --package Game.tcpak --headless --fixed-delta 0.016666667 --frames 600` 在 **OpenGL** 与 **Vulkan（开启验证层）** 均通过（退出码 0、`Walk frame event` / `Attack` / `Idle` 全部触发、零 Vulkan 验证错误、1280×720 渲染截图 22/23 行对比度）。
  - 说明：`Run-Production3DSmoke.ps1` 中 `TomCatCLI build` 在当前宿主机拷贝系统目录来源的 `template/msvcp140.dll` 时触发 Windows ACL `Access is denied`（属宿主机/导出模板既有环境问题，未改动 `PlayerBuilder.cpp`），因此独立 Player 验证改以同一份已烘焙 `Game.tcpak` + `TomCatPlayer.exe` 直接完成。
