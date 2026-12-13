# 角色动画与高级 3D 渲染实施方案

**实施状态（2026-12-13）**　A1–A4、R1–R4 已有运行时和编辑器实现。Windows Release 在 NVIDIA RTX 5060 Laptop 上完成 OpenGL、Vulkan 单轮验证。32 人动画耗时仍超过目标，默认画质保持兼容。原始设计基线为 `fd9bcd3`，本次核对至 `1ef6f4c`。

[运行 Night Station](../Samples/NightStation/README.zh-CN.md) · [查看六组实测与限制](#7-windows-gpu-实测与未完成项) · [核对原始记录](../Samples/NightStation/VALIDATION.zh-CN.md) · [演出系统验收](CINEMATICS_PLAN.zh-CN.md#8-推荐拆分与验收)

| 模块 | 已实现 | 验证范围与限制 |
| --- | --- | --- |
| A1 根运动 | 固定步提取，接入 Jolt 角色控制器和 C# 接收者，显式 Move 优先 | 车站在 30、60、144 Hz 下均执行 180 个物理步，终点 X=1.26、Z=2.48 |
| A2–A4 骨骼动画 | 骨骼子树遮罩、叠加层、OneShot、Aim IK、Two Bone IK、脚底贴合和姿势图编辑 | Advanced2D、Physics3D、Editor3D 回归通过。复杂约束和编辑器全流程仍需人工验收 |
| R1 Forward+ | OpenGL 和 Vulkan 计算着色器建表、CPU 建表回退、兼容 16 灯路径 | 1024 灯通过像素边界测试。车站压测最多开启 256 盏局部灯 |
| R2–R4 屏幕效果与画质 | 深度缩减、GTAO 与空间滤波、SSR、四档预设、预览与调试视图 | 高画质完成双后端实测。分通道 GPU 预算及兼容路径性能待测 |

下文区分当前实现、原设计目标和实测结果。第 1 节的合入条件与第 6 节的验收矩阵用于跟踪目标，已执行范围见第 7 节。

## 1. 用一个可玩的夜间车站验收两条开发线

角色斜向跑上台阶，在墙边停下，转头看站牌，伸手触碰按钮。列车驶过时，车灯扫过角色和湿地面。Timeline 接管镜头与角色，结束后继续操作。灯光数量切换到 16、17、64、256，打开 Scene 与 Game 双视图并切换画质。复用 [Encore](../Samples/Cinematics/README.zh-CN.md) 的控制器与编排、[PBRLighting](../Samples/PBRLighting/README.md) 的材质球做独立测试副本，保留原样例作对照。

示例位于 [NightStation.tomcat](../Samples/NightStation/Assets/NightStation.tomcat)。以下是原定的两项独立验收目标。角色沿动画前进且被墙挡住。第 17 盏灯照亮指定标记，移动相机时不突然熄灭。两条线通过同一场景验收，彼此不设编译依赖。

| 批次 | 角色动画 | 3D 渲染 | 合入条件 |
| --- | --- | --- | --- |
| 0 基线 | 记录固定步、动画相位、位移、碰撞与接管者 | 固定相机、曝光、灯光种子，保存旧路径图像与耗时 | 旧场景可重复回放，导出 Player 可复现 |
| 1 核心 | A1 根运动与角色控制器 | R1 分块光照与调试计数 | 撞墙和第 17 盏灯测试通过，旧路径可切回 |
| 2 制作 | A2 多层姿势与遮罩 → A3 IK | R2 深度、法线与 GTAO | 上半身动作不干扰步态，脚部稳定，AO 不压暗直接光 |
| 3 扩展 | A4 姿势图与编辑器 | R3 SSR → R4 画质预设与诊断 | 完成车站演出、存档重开、Cook、双后端和降级检查 |

首期不包含通用视觉脚本、全身 IK、动态刚体驱动、光追、TAA 或扩大阴影图集。

## 2. 当前实现与源码入口

| 入口 | 当前行为 | 使用边界 |
| --- | --- | --- |
| [固定步](../TomCat/src/TomCat/Scene/SceneRuntime.cpp) · [动画求值](../TomCat/src/TomCat/Scene/SceneAnimation3D.cpp) | 新模式在物理前调用 `PrepareRootMotion`。物理后再求导演和完整姿势 | LegacyTransform 保留原路径。Timeline、挂接或刚体接管时跳过自动移动 |
| [Jolt 角色移动](../TomCat/src/TomCat/Physics3D/Physics3DWorldSimulation.cpp) · [托管 Move](../Managed/TomCat.Managed/Physics3D.cs) | 控制器消费水平位移和偏航，显式 Move 优先 | 自动提交要求有效控制器及正的统一缩放 |
| [动画核心](../TomCat/src/TomCat/Scene/AnimatorCore.h) · [控制器编解码](../TomCat/src/TomCat/Asset/Advanced2DAuthoringAssets.cpp) | 支持旧状态机、混合树和 v4 姿势图 | 读取 v1–v4，保存时根据姿势节点和混合树选择版本 |
| [灯表布局](../TomCat/src/TomCat/Renderer/LightGridLayout.h) · [前向渲染](../TomCat/src/TomCat/Renderer/Renderer3D.cpp) | GPU 与 CPU 共用灯表布局，兼容路径保留 16 灯 | 分块溢出时遍历已提交的灯。建表耗时统计不可代替独立 GPU 计时 |
| [屏幕光照](../TomCat/src/TomCat/Renderer/ScreenLighting.inl) · [目标预算](../TomCat/src/TomCat/Renderer/ScreenLightingBudget.h) | 复用不透明阶段的 HDR 颜色与深度，在透明绘制前合成 | 要求可用的 HDR 深度和临时目标预算。关闭或切换档位时释放停用的临时目标 |

## 3. 角色动画

### A1 根运动从采样到碰撞

保留 `RootMotion` 开关与 `RootBone` 索引及属性 ID 4012、4013。新增 `RootMotionTarget` 枚举，缺省 LegacyTransform，另有 CharacterController、Script。关闭开关时不提取。LegacyTransform 继续原行为。新模式只面向统一骨骼 Animator。

当前实现按混合树叶节点[单独采样运动骨骼](../TomCat/src/TomCat/Asset/BoneSampling.h)，用每个片段的根增量混合，物理后仍计算完整姿势。以下五步是设计约束，具体回归覆盖见第 7 节。

1. **确定所有权。** 在 FixedUpdate 和动态创建完成后、物理进入前，冻结本步参数与下一时刻的 Timeline 绑定。用无副作用查询复用 Director 的时间、轨道优先级和跳转规则，不提前发音频或事件。Animator 或 Transform 被接管、骨骼挂接、刚体冲突时停止自动提交。切入切出、瞬移、换骨架和 Seek 都重置采样基点，不补发历史位移。
2. **推进一次。** 仅新模式在物理前推进状态机，保存 StepId、前后相位、过渡权重、待派发事件和局部根增量。跨循环按尾段、整圈、首段顺序复合刚体变换。过渡双方分别求增量再混合。原动画阶段按 StepId 复用结果并派发事件。碰撞回调修改的参数从下一步生效。暂停、零步长与编辑器拖动不提交。
3. **选定坐标。** 取角色本步起始世界朝向和统一缩放，把局部位移转为世界位移。控制器默认取水平位移与绕世界上轴的旋转，竖向移动由角色运动逻辑统一合入。只剥离实际选用的根通道，保留起伏。首期拒绝带剪切、镜像或非均匀缩放的控制器层级并给出诊断。Script 提供完整世界增量，脚本负责应用。
4. **提交与回写。** CharacterController 模式在物理前复用 MoveCharacter 一次，朝向同步至控制器和变换快照。动画使用缩放后的时间，Move 用实际固定步长，避免重复缩放。若本步脚本已显式 Move，以脚本为准，屏蔽自动提交并提示改用 Script。保留现有脚本调用语义。阻挡后以求解结果为准，不将差值积累到下一步。角色停止播放时让控制器照常处理重力。
5. **物理后完成姿势。** 用实际世界变换求解 IK，再更新骨骼挂点、蒙皮矩阵和渲染快照。阴影、主画面与拾取共享同一姿势版本。显示帧插值不再推进动画。

[托管接口](../Managed/TomCat.Managed/MonoBehaviour.cs) 已提供 `IRootMotionReceiver`。Script 模式下，脚本实现以下方法即可消费世界位移。示例中的 `controller` 是角色控制器，示例不应用旋转。

```csharp
public void OnRootMotion(in RootMotionDelta motion)
{
    if (!motion.Valid) return;
    controller.Move(motion.DeltaPosition, motion.FixedDeltaTime);
}
```

`RootMotionDelta` 含 StepId、DeltaPosition、DeltaRotation 和 FixedDeltaTime。Valid 由固定步长是否大于零决定。阻断原因记录在原生运行时状态中。没有活动接收者时，状态为 `No active IRootMotionReceiver`。

### A2 多层姿势

当前通过姿势图节点 ID 组织层，LayerMask 和 Additive 使用骨骼路径选择子树。通过 [Locomotion 控制器](../Samples/NightStation/Assets/Locomotion.tccontroller) 可查看脊柱呼吸叠加。下表描述混合规则和验收目标。独立层状态机及逐骨骼连续权重遮罩仍属扩展设计。

| 顺序 | 输入和运算 | 验收例 |
| --- | --- | --- |
| Base | 现有状态机和混合树，唯一根运动来源 | 斜跑跨循环连续 |
| Override | 局部平移和缩放线性插值，旋转最短弧插值。有效权重为层权重乘骨骼权重 | 脊柱以上挥手，足骨与 Base 相同 |
| Additive | 相对绑定姿势或指定参考帧求差。平移加差值，旋转右乘从单位旋转插值得到的局部差，缩放按比值混合，零分母拒绝编译 | 呼吸可叠加，权重零完全旁路 |
| 最终修正 | 兼容旧 Overlay 和骨骼覆盖，显式记录 IK 与手动覆盖冲突，手动覆盖最后生效 | 旧控制器不启用新图时保持原输出 |

片段时钟可独立推进或同步 Base 归一化相位。以下事件策略为设计目标。零权重层默认推进时钟但跳过姿势采样与事件。事件默认由 Base 发出，附加层显式开启后按层、片段、循环与事件 ID 去重。Timeline 接管时默认只用导演姿势，避免关卡运行状态污染倒拖预览。

### A3 Aim IK 与 Two Bone IK

[求解器](../TomCat/src/TomCat/Scene/PoseSolver.h) 和场景求值已接入三类约束。示例中两个相邻的 Foot Placement 节点共享骨盆修正。以下为完整设计目标，移动平台锁脚、接触曲线与退化情况的验收仍待补充。

- **Aim IK** 用目标实体或世界点、局部朝向轴、上轴、偏航与俯仰限位、骨链权重驱动胸颈头。将目标转入父骨骼空间，限制角度后分配旋转。目标重合或缺失时回到输入姿势，反向奇点沿用有效上轴。
- **Two Bone IK** 校验连续父子链，按绑定长度和余弦定理解根、中、末端。用 Pole 确定弯曲平面，目标距限制到可达区间。退化时先用上一有效平面，再用绑定平面。默认不拉伸。Seek 时清除历史，保证同一时刻可重复。
- **脚底贴合** 在物理后从当前脚踝上方沿重力方向查询，过滤自己和触发器。先求双脚所需骨盆下移，再解腿链和足底法线。接触期按平台局部坐标锁脚，离地、平台销毁或瞬移时释放。接触权重取片段曲线或显式参数。缺少数据时关闭锁脚。脚部修正仅改变姿势。
- 推荐顺序为骨盆、双腿、上身朝向、手部接触、手动覆盖。每条约束只重算受影响子树。互相依赖的目标使用步初快照，禁止递归求值。

### A4 姿势图

[姿势图编辑器](../Editor/TomCatInut/src/panels/PoseGraphEditor.inl) 使用 Animator Controller 资产。可用节点为 StateMachine、Clip、BlendTree、Blend、LayerMask、Additive、OneShot、AimIK、TwoBoneIK、FootPlacement 和 Output。组合节点用 A/B 引用输入姿势，参数与目标使用节点字段。运行时按依赖求值，最后一次使用后释放缓存姿势。

包含姿势节点时保存为 v4，只有混合树时保存为 v3，两者都没有时保存为 v2。v1–v4 均可读取。通用类型端口和热重载失败后保留上次有效结果属于后续验收目标。

## 4. 高级 3D 渲染

### R1 Forward+ 分块光照

1. **灯表。** [LightGridLayout](../TomCat/src/TomCat/Renderer/LightGridLayout.h) 限制每张表最多 1024 盏灯。16×16 像素一块，每块 64 个索引。1920×1080 共 8160 块。表头、每灯四条记录和每块十七条记录共用浮点纹理，上传前校验尺寸、偏移和容量。
2. **建表。** CPU 计算光源覆盖的保守屏幕矩形与溢出块数。OpenGL、Vulkan 通过 [LightGridCompute](../TomCat/src/TomCat/Renderer/LightGrid.h) 在 GPU 建表。计算路径不可用时可改由 CPU 填表，设置 `TC_FORWARD_PLUS_CPU=1` 可强制使用 CPU 对照。
3. **读取与回退。** 块内超过 64 项时遍历已提交的灯，避免漏光。选择兼容画质或灯表不可用时走 16 灯路径。调试信息包含实际画质、路径原因和溢出块数。深度范围剔除留作扩展。

### R2 与 R3 共用的帧顺序

```text
视图参数与姿势快照 → 灯表与阴影 → 不透明前向 HDR → 天空
  → 读取不透明颜色与深度 → 重建法线、缩减深度
  → GTAO 与空间滤波（启用时）→ SSR → 复用材质着色器合成
  → 透明绘制 → 后处理 → UI
```

当前实现从不透明阶段读取数据，省去独立的法线预通道。合成阶段使用深度测试并关闭深度写入。工作分辨率在高画质下为半分辨率，在极高画质下为全分辨率。

| 资源 | 实际格式 | 用途 |
| --- | --- | --- |
| 法线与深度信息 | RGBA16F | 从 HDR 目标重建，全分辨率 |
| 深度缩减 | RG16F，三级 | 每级宽高减半并向上取整，供 SSR 步进采样 |
| AO | RG16F | 工作分辨率生成，全分辨率滤波。强度为零时跳过 AO |
| SSR | RGBA16F | 工作分辨率生成，保留反射颜色和置信度 |

以下算法说明列出设计原则与画面验收目标，具体采样和合成以 [ScreenLighting](../TomCat/src/TomCat/Renderer/ScreenLighting.inl) 和 [Renderer3D](../TomCat/src/TomCat/Renderer/Renderer3D.cpp) 为准。

**GTAO。** 从深度重建视图位置，按视距换算世界半径为像素半径。在若干切片中双向搜索地平线并按法线积分。首版用固定空间噪声与深度、法线引导的双边滤波，避免依赖未建立的运动矢量。仅调制间接漫反射，保留直接光、自发光和天空。AOStrength 为零时完全旁路。检查接触处、薄栏杆、远景、轮廓光晕与相机运动闪烁。

**SSR。** 首期只让不透明 PBR 表面接收。用视图反射射线在层级深度中前进，近面裁剪、命中厚度检测和二分细化。跳过起点自交。屏幕边缘、粗糙表面、超距离和背面命中降低置信度。将采样结果乘与环境镜面一致的材质响应，在同一线性 HDR 空间计算

```text
输出 = 原颜色 + 置信度 × (屏幕反射贡献 − 已计入的环境镜面贡献)
```

未命中保持原环境反射。首版不跨帧累积，不承诺屏幕外物体、透明反射或多次反弹。雾、轮廓、Bloom、色调映射和 FXAA 仍只执行一次。关闭效果时不保留对应临时附件。

### R4 画质配置

项目提供命名预设，Player 保存用户覆盖，编辑器临时预览独立。按项目默认、用户覆盖、当前视图预览依次解析，最后由设备能力裁剪。保留请求值，禁止将设备降级写回资产。旧项目默认兼容，预设切换在帧边界提交，创建失败沿用上一套有效资源。

| 预设 | 光照 | 遮蔽 | 反射 | 用途 |
| --- | --- | --- | --- | --- |
| 兼容 | 原 16 灯 | 原 SSAO 配置 | IBL | 旧工程与受限设备 |
| 标准 | Forward+ | SSAO | IBL | 新工程候选，实测后决定 |
| 高 | Forward+ | 半分辨率 GTAO，3 切片 × 每侧 4 步 | 半分辨率 SSR，32 步 | 桌面目标 |
| 极高 | Forward+ | 全分辨率 GTAO，4 切片 × 每侧 6 步 | 全分辨率 SSR，64 步 | 对照与高端设备 |

项目设置的 Rendering 页选择默认画质。Player 通过 `--quality 0` 至 `--quality 3` 保存用户选择。编辑器 Preview 和 Debug 只影响预览，可查看灯光密度与溢出、法线、缩减深度、原始和滤波后的 GTAO、SSR 置信度。独立通道的 GPU 耗时与临时显存峰值仍待测量。

## 5. 制作与调试界面

依据[编辑器组件设计规范](EDITOR_COMPONENT_DESIGN.zh-CN.md)，核对[组件](../TomCat/src/TomCat/Scene/Components.h)、[描述符与序列化](../TomCat/src/TomCat/Scene/BuiltInComponentDescriptors.cpp)、[场景 Inspector](../Editor/TomCatInut/src/panels/SceneInspectorPanel.cpp) 和 [Animator 图视图](../Editor/TomCatInut/src/AnimatorGraphView.h)。当前可在场景 Inspector 设置 Root Motion 和 Apply To，在 Animator 面板切换 State Machine 与 Pose Graph，在 Rendering 页修改画质和预览。下表和示意图保留原交互目标，控件细节、诊断字段和完整人工验收仍需逐项核对。

| 位置 | 字段与控件 | 默认、条件与写回 |
| --- | --- | --- |
| Animator 常用区 | RootMotion 复选框、RootBone 整数与骨骼选择、RootMotionTarget 下拉 | false、0、LegacyTransform。仅骨骼模式且已启用时展开后两项。索引须在骨架内，缺失保留原值 |
| Animator 专用面板 | 左侧层列表、中间姿势图、右侧选中项属性 | 新层 Override、权重 1，范围 0–1，默认全身。六行后滚动。遮罩选骨架子树，节点位置只存编辑器视图 |
| 约束详情 | 目标实体、Pole、骨链选择、权重滑块与数值框 | 新建权重 0。目标未绑定不求解。Pole 仅 Two Bone 显示。Aim 初始偏航 ±60°、俯仰 ±35°，存弧度 |
| 项目画质页 | 预设、光照路径、AO、SSR 下拉，采样预算折叠 | 仅展示已落地项。项目草稿 Apply / Revert，检测外部修改。实际模式和回退原因只读 |
| Runtime / Profiler | 角色位移、IK 残差、视图、灯数、显存、GPU 耗时 | 默认折叠，展开可定位问题。无 GPU 计时支持时显示不可用 |

```text
360 正常                           280 窄面板与缺失依赖
▾ Animator                         ▾ Animator
  根运动        [✓]                  根运动      [✓]
  根骨骼        [0  Pelvis    ▾]      根骨骼      [0 Pelvis ▾]
  应用目标      [角色控制器    ▾]      应用目标    [角色控制器 ▾]
  ▸ 运行状态                         缺少 CharacterController3D
                                    请绑定控制器或选择脚本模式

画质预览  [高 ▾]     请求 Forward+    实际 兼容
当前设备缺少片元存储缓冲，最多使用 16 盏灯
```

复用 EditorUI 属性行、引用选择器、滑块和列表页脚。图沿用鼠标锚点缩放、中键平移、100% 与框选全部。组件拖动合并为一次撤销，多选混合值显示“—”，只改选中字段。资源草稿保留稳定 ID 与外部冲突提示。Esc 取消、Enter 提交。区分空引用、加载、丢失、只读和错误，隐藏预览停止求值。检查 280/360/520、100/125/150/200% DPI、中英、深浅主题及 0/1/35/100 项列表。

## 6. 验收矩阵与停止条件

| 回归入口 | 固定输入 | 目标标准（未全部验收） |
| --- | --- | --- |
| Advanced2DRegression、托管回归 | 每秒前进 1 单位，60 Hz 固定步，30/60/144 Hz 显示各跑 10 秒 | 无阻挡平移误差 ≤ 0.001 单位，事件次数一致。额外覆盖跨圈旋转、0.5 倍速、暂停、单步、切换接管和销毁 |
| Physics3DRegression | 撞墙、台阶、坡面、移动平台、显式 Move 冲突 | 自动提交每步至多一次，阻挡结果与同位移直接 Move 对照在求解器容差内，移开墙后无补偿跳跃 |
| 动画与 Editor3DRegression | 单位长度双骨链、可达及不可达目标、遮罩、倒拖、图循环 | 可达目标误差 ≤ 链长的 0.1%，无 NaN，遮罩外局部姿势不变，错误图保留上次编译结果 |
| Renderer3DRegression | 0/1/16/17/64/256/1024 灯，65 灯同块，透明面前后景，奇数视口、正交与透视 | 与同后端全灯遍历参考比较，非边缘线性 HDR 每通道误差 ≤ 0.001 + 0.001 × 参考绝对值。溢出可观察且不漏灯 |
| RHIRegression、渲染截图 | GL/VK、双视图、窗口缩放、后端能力屏蔽、反复切档 | 无资源越界或同步错误。关闭特效恢复基线，SSR 未命中保留 IBL，纯直接光测试不受 GTAO 影响，拾取 ID 一致 |
| Cook 与 Player | 旧控制器、Encore、新车站、缺失骨架与着色器变体 | 旧工程不自动改写。新依赖进包，错误定位到资源与字段。受限设备可启动且显示回退原因 |

**性能验收目标。** Release 1080p 关闭垂直同步，每组预热 300 帧后测 1200 帧，重复三次。32 名角色每人 100 个动画节点，动画求值 P95 ≤ 2 ms CPU，分块建表 ≤ 1 ms GPU，半分辨率 GTAO 与 SSR 合计 ≤ 4 ms GPU，兼容路径 P95 回退不超过 5%。以下实测仅完成一轮。

**发布决策。** 需要回放、截图差异、性能表和平台清单共同支持切换默认路径。角色重复移动、光源丢失、旧工程语义变化、GPU 校验错误任一出现时，保留原默认值并单独关闭有问题的功能。Windows GL/VK、Linux GL/VK 与 Web 兼容路径分别记录，未执行项标记待验证。

## 7. Windows GPU 实测与未完成项

### 测试条件

2026-12-12 使用引擎 `5ccdc15` 的 Windows Release Player，NVIDIA GeForce RTX 5060 Laptop GPU，驱动 621.47。三个 Cook 包均为 1920×1080、高画质、关闭垂直同步。OpenGL 与 Vulkan 串行运行，逐项核对实际显卡。测试进程隔离了缺失清单的第三方 Vulkan 隐式层，保留 Khronos 校验和同步校验。

每组 1504 帧，合计 **9024 帧**。模拟固定步长 1/60 秒，实际限帧 15 FPS。去除 300 帧预热和末尾 4 帧后，每组有 1200 个 GPU 样本。CPU 帧时间含等待，不能换算成不限帧性能。表中动画耗时按帧相加根运动准备和骨骼姿势更新，只取详细跟踪与测量区间重叠的 236 帧。

### 六组负载对照

GPU 为整帧耗时，单位 ms。动画为 CPU 耗时，单位 ms。本地显存为测量段内 DXGI 采样峰值，单位 MiB。

| 负载 | 后端 | GPU 中位数 | GPU P95 | 动画 P95 | 本地显存峰值 |
| --- | --- | ---: | ---: | ---: | ---: |
| 32 人、256 盏局部灯 | OpenGL | 31.90 | 37.75 | 2.33 | 218.55 |
| 32 人、256 盏局部灯 | Vulkan | 35.92 | 43.59 | 2.21 | 286.23 |
| 32 人、无局部灯 | OpenGL | 6.62 | 7.46 | 2.47 | 218.55 |
| 32 人、无局部灯 | Vulkan | 8.25 | 9.42 | 2.38 | 286.23 |
| 1 人、256 盏局部灯 | OpenGL | 23.54 | 27.84 | 0.46 | 218.55 |
| 1 人、256 盏局部灯 | Vulkan | 28.02 | 31.45 | 0.38 | 285.98 |

人群负载每人更新 100 个动画节点，附加节点不增加顶点蒙皮影响数。两组 32 人负载在两个后端的动画 P95 均超过 2 ms。单骨骼采样优化后，混合负载的动画 P95 在 OpenGL 从 2.64 降至 2.33 ms，在 Vulkan 从 2.72 降至 2.21 ms。同期 GPU P95 分别从 34.86 升至 37.75 ms、从 44.55 降至 43.59 ms。单轮数据无法确定 GPU 耗时变化的原因。

### 回归与稳定性

- **功能。** Advanced2D、Physics3D、Profiler 通过。Renderer3D、RHI、Editor3D 在两个后端均通过。Forward+ 覆盖 1、16、17、64、65、256、1024 灯，仅最后一盏灯发光，以检查截断、分块溢出和像素结果。1024 灯持续负载尚未验证。
- **画面。** 混合负载优化前后同后端末帧对照中，Vulkan 的 RGB 完全一致。OpenGL 共 2,073,600 个像素，其中 12 个不同，最大单通道差 17/255。尚未逐帧验证。
- **内存。** 含预热和收尾时进程私有提交峰值 564.29 MiB。六个测量段首末私有提交增加 4.69–6.68 MiB，本地显存变化为 −0.56 至 +0.06 MiB，预算占用最高 4.01%。采样间隔约一秒，单轮无法排除长期泄漏。
- **稳定性。** 最终六组压测正常退出，未复现黑屏重启，未报告 Vulkan 校验错误或设备丢失。Vulkan RHI 多重采样测试有一条未使用第二路片元输出的警告。此前两次 `0x113` 的根因仍未确定。
- **界面。** 演出控件自动测试覆盖 280、360、520 宽度和 100%、125%、150%、200% 缩放。角色动画和画质界面的完整人工验收仍在待办范围。

### 待完成

1. 补足三轮重复测量和兼容路径性能对照，进一步定位 32 人动画 P95 超标原因。
2. 分别测量 Forward+ 建表、GTAO 和 SSR 的 GPU 时间，检查临时目标与进程内存长期趋势。
3. 补齐编辑器人工验收、Linux OpenGL/Vulkan 和 Web 兼容路径验证。在完成评审前保持兼容画质默认值。

[实测记录与采集时间戳](../Samples/NightStation/VALIDATION.zh-CN.md) · [离线分析与压测保护](../Samples/NightStation/README.zh-CN.md#无-gpu-的检查) · [采集脚本](../Scripts/BenchmarkNightStation.py)
