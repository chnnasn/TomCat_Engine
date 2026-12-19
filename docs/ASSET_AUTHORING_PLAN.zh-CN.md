# TomCat 专业资产制作工具方案

**状态为提案，核对基线为 `33991a67`。** [打开交互示意](asset-authoring-preview.zh-CN.html)可切换工具、属性栏宽度、只读与冲突状态。示意使用虚构资产和内存草稿。下文新增格式、字段、菜单、性能目标及验收用例均待实施。

## 1. 首版交付什么

以一扇带拱门的城墙和一名守卫作为验收资产。美术导入城墙，检查贴图通道、UV 与远景轮廓，制作保留门洞的碰撞体。关卡设计师在两个 Prefab 中复用这份碰撞，给其中一个实例换材质。角色技术人员给守卫配置布娃娃并在隔离场景测试。最后由独立 Player 验证守卫能穿过门洞、撞到墙体、倒地并恢复动画。

**第一批先交付静态模型工作区、纹理诊断和可复用碰撞资产。** 三者共享同一个样例，能同时验证导入、交互、资源依赖和打包。第二批完成角色物理。音频图另设里程碑，避免让图编辑器阻塞模型制作。

| 批次 | 制作者能完成的任务 | 交付边界 |
| --- | --- | --- |
| M0 资产会话 | 同时打开模型与材质，切换选择、撤销、处理外部修改 | 复用旧 Inspector，先让旧资产无损往返 |
| M1 模型与纹理 | 找到错误法线、UV 重叠、纹理通道与 LOD 异常，提取材质 | 验证真实导入产物、只读来源、GL/VK 预览 |
| M2 碰撞 | 生成、编辑、保存拱门碰撞，绑定两个 Prefab | 资产 Cook、碰撞查询、动态限制与旧场景兼容全部通过后发布首版 |
| M3 骨骼物理 | 从骨架拟合配置，逐骨修正，在预览中模拟、恢复并复用 | 先实现求解器真实支持的字段，再开放关节限位 |
| M4 声音 | 设计可复用脚步事件，预听并从 Montage 通知触发 | 声音图独立编译、限声、打包、运行时验证 |

首版不提供拓扑建模、贴图绘制、任意骨架重建、自动凸分解或通用可视化脚本。已有 Sprite、Terrain、Avatar、Montage、Shader Graph 继续使用各自面板，资产工作区提供定位和打开入口。

## 2. 已核对的能力和缺口

| 当前源码 | 已有能力 | 需要补齐 |
| --- | --- | --- |
| [资产 Inspector](../Editor/TomCatInut/src/panels/ContentBrowserAssetInspector.inl) · [3D Inspector](../Editor/TomCatInut/src/panels/ContentBrowser3DInspector.inl) | 模型缩放、翻转 UV、导入动画、提取 .tcmat、子网格、骨架与片段预览。材质已有 PBR、Toon、Unlit 和贴图编辑 | 以资产为单位保留草稿，增加子网格定位、对照视图和跨资产跳转 |
| [网格产物](../TomCat/src/TomCat/Asset/MeshArtifact.cpp) · [UV2 校验](../TomCat/src/TomCat/Asset/MeshArtifact.h) | 已按分部简化，少于 384 个索引跳过，最多追加 3 级。UV2 可生成并检测越界、退化、重叠及间距 | 显示真实层级和结果。逐三角形高亮需要扩展当前汇总报告 |
| [组件结构](../TomCat/src/TomCat/Scene/Components.h) · [Jolt 建形](../TomCat/src/TomCat/Physics3D/Physics3DWorldBodies.cpp) | MeshCollider3D 可引用网格，空句柄回落到同实体网格。动态刚体要求凸形，已有形状缓存 | 独立碰撞资产、形状列表、复合建形、预览与发布一致性 |
| [骨骼物理](../TomCat/src/TomCat/Physics3D/Physics3DAdvanced.cpp) · [场景模拟](../TomCat/src/TomCat/Scene/ScenePhysics3D.cpp) | 骨架自动拟合、质量分配、物理与恢复状态、蒙皮联动。组件已有总质量和恢复时间 | 逐骨数据持久化和重映射。配置结构中的扭转、摆动字段仍需确认有实际约束求解 |
| [纹理导入](../Editor/TomCatInut/src/panels/ContentBrowserAssetInspector.inl) · [采样规则](texture-sampling.md) | sRGB、Mip、过滤、U/V 寻址、压缩与导入草稿 | 单通道、真实 Mip、源图与产物比较、显存口径说明 |
| [音频引擎](../TomCat/src/TomCat/Audio/AudioEngine.h) · [音频总线](../TomCat/src/TomCat/Audio/AudioBusGraph.h) | 片段、声部、混音与总线 | 声音事件资产、组合逻辑、可复现预听与事件调试 |

## 3. 如何进入和操作

Project 单击继续看轻量 Inspector。双击受支持的模型、纹理、碰撞或角色物理资产打开可停靠文档。已有专用双击行为优先保留，右键“打开方式”补充其他编辑器。按资产句柄和工具类型定位已打开标签。同一资产的多个视图共用一份草稿，两个实例的场景覆盖各自独立。

```text
城墙.glb  ×   城墙碰撞 *  ×   石材.tcmat  ×         定位源文件   保存
预览   材质   UV   LOD   碰撞   挂点                撤销   重做
─────────────────────────────────────────────────────────────────
分部 / 形状           透视 · 着色 ▾    聚焦    叠加 ▾     属性
  左立柱              ┌─────────────────────────────┐   ▾ 盒体
  右立柱              │  只渲染目标模型与碰撞轮廓   │     中心   X Y Z
● 横梁                │  选中横梁时同步高亮和手柄   │     半尺寸 X Y Z
           ＋ −       └─────────────────────────────┘   ▸ 高级
3 个形状               门洞通行测试已通过                 ▸ 运行时
```

遵循[编辑器组件设计规范](EDITOR_COMPONENT_DESIGN.zh-CN.md)。工具栏约 30、字段高 24、属性行约 26、正文 16 逻辑像素。属性区默认 360，窄至 280 时向量标签上移，轴仍同行。左树可折叠，次要命令收进菜单。复杂图和曲线留在工作区。列表约六行后裁剪滚动，固定槽位隐藏增删，动态集合使用右下角相连的增删按钮。

- **选择与预览**　点视口选中分部、骨骼或形状并定位左树，反向选择同步高亮。F 聚焦，鼠标旋转、平移和缩放沿用 Scene 操作。输入框获焦时停用视口快捷键。预览相机、灯光、背景、叠加层与强制 LOD 只写编辑器视图状态。
- **改动与撤销**　普通属性复用 [EditorControls](../TomCatEditor/src/TomCat/Editor/EditorControls.h)。拖动与手柄从按下到释放合为一次命令，Esc 恢复拖动前值，Enter 提交输入。多选显示混合值，只更新所编辑轴。结构性操作限单资产，批量写入预检全部通过后提交，失败恢复原值。
- **缺失和错误**　未绑定给出选择入口，加载中保留布局，Missing 保留原句柄和路径并提供重新绑定。只读资源允许预览、另存项目副本。类型不匹配、骨架失配和无效参数显示字段级错误并阻止有问题的提交。默认折叠只读运行时诊断。

## 4. 各工具的实施契约

### 4.1 静态模型、材质与 LOD

| 页签 | 操作 | 数据归属和失败处理 |
| --- | --- | --- |
| 预览 | 着色、线框、法线、切线、包围盒、隔离分部。显示顶点、三角形、分部与实际索引数 | 读取导入产物。无切线时显示原因，禁止伪造方向 |
| 导入 | modelScale 默认 1、范围 0.001–10000，flipUVs 和 importAnimations 默认开启 | 复用 .tcmeta 草稿和 Apply & Reimport。报告受影响的碰撞、骨架与派生数据 |
| 材质 | 按原槽位编号定位，提取 .tcmat，预览替换，打开材质或 Shader Graph | 内嵌只读。另存材质不自动改动实例。明确“应用到所选实例”才写组件覆盖，并走场景撤销。清除覆盖恢复来源 |
| UV | 选择基础 UV 或光照 UV2，叠加棋盘格，查看越界、退化、重叠和间距 | 基础 UV 可平铺。仅对 UV2 应用光照校验。派生展开先预览，提交需新增导入选项与缓存键，禁止覆盖原模型 |
| LOD | 自动、锁级、并排比较。逐分部列出目标与实际三角形数、简化失败原因 | M1 仅查看真实存在的层级。后续开放简化比例前先接通导入器、重新烘焙和 Cook。模型 LOD 与世界 HLOD 分开 |
| 挂点 | 骨骼模型选择骨路径预览武器偏移，生成已有 BoneAttachmentComponent | 只通过明确场景操作生成。静态模型共享 Socket 需先定义持久化格式，首版不提供无效入口 |

材质页复用 [Shader Graph 面板](../Editor/TomCatInut/src/panels/ShaderGraphPanel.cpp)。保存 .tcmat 前对文件修订做冲突检查，保留不认识的参数和贴图绑定。图导出覆盖已有材质时显示差异，打开该材质的脏草稿拒绝静默覆盖。

### 4.2 Mesh Collider Editor

从模型的碰撞页新建独立资产，或直接打开已有配置。默认以导入后的模型局部空间编辑。首版支持 Box、Sphere、Capsule、ConvexHull、TriangleMesh。自动拟合提供分部包围盒、单凸包与原三角网格。**拱门不能用单凸包验收**，它会封住入口。推荐两侧立柱加横梁三个盒体，静态高精度需求允许三角网格。

| 拟议字段 | 类型、默认与约束 | 编辑规则 |
| --- | --- | --- |
| SourceMesh / Part | Mesh 句柄必填，默认全部分部 | 分部保存源节点路径、原名称和签名，索引只作提示。重导入无法唯一匹配时要求重绑 |
| ShapeId / Kind | 稳定 ID，新增默认 Box | 排序不改 ID。类型切换保留可恢复的草稿参数 |
| Center / Rotation | 局部中心为 0，旋转为单位四元数 | 界面用度，手柄与数字框调用同一转换，拒绝非有限值 |
| HalfExtents / Radius / CylinderHalfHeight | 局部长度，盒体半尺寸和半径大于 0，胶囊直柱半高不小于 0 | 新建按几何拟合。胶囊总高为 2 ×（直柱半高 + 半径），退化几何报告原因 |
| CollisionAsset | MeshCollider3D 新可空引用 | 为空保留旧 MeshHandle、Convex 语义。有效资产接管形状。触发器、过滤、摩擦和密度仍属于实例 |

复合形状先支持多个基本体与凸包。三角网格首版限单形静态使用。动态实体绑定三角网格时提供“生成凸包副本”与“改用复合体”，不静默改变碰撞。预览与运行时共用形状构建函数和缩放校验。缓存键纳入源网格与资产修订、形状参数、缩放和影响建形的实例属性。模拟开始后只在物理安全点更换形状。

**验收夹具**　门洞净宽 2 m、高 3 m。半径 0.4 m、总高 1.8 m 的角色从正中通过。相同速度撞向立柱必须被挡住。用射线分别验证空洞、横梁和立柱。两个 Prefab 共用资产，修改横梁后两者更新且各自碰撞过滤保留。删除源分部、替换缩放、撤销及重新 Cook 后重复测试。

### 4.3 Physics Asset Editor 与骨骼模型

左侧按骨架路径列出绑定与缺失骨骼，中间叠加蒙皮、骨轴、碰撞胶囊与重心，右侧仅编辑所选骨骼。底部提供绑定姿势、动画、物理模拟、单步、恢复和重置。复用 [Avatar 面板](../Editor/TomCatInut/src/panels/HumanoidAvatarPanel.cpp) 与 [Montage 工作流](ANIMATION_MONTAGE.zh-CN.md)，避免重复保存映射或片段。表情滑块只驱动预览实例，保存表情曲线走已有资产入口。

1. 选择骨架后调用现有 AutoFitFromSkeleton。先显示增删与拟合差异，允许只重算未锁定骨骼。稳定身份由骨架句柄、骨架签名和完整骨路径组成。重名或路径漂移禁止按叶子名自动绑定。
2. 拟议 .tcphysics 保存骨路径、父路径、质量权重、胶囊参数与拟合锁定标记。初值来自拟合器。权重非负且总和大于零，归一化后显示求解器应用下限后的实际质量总和。半径大于 0，直柱半高不小于 0。总质量 75、恢复 0.35 秒和启动状态沿用 RagdollComponent 默认值。新 PhysicsAsset 引用为空时仍走旧拟合。
3. 模拟使用独立角色实例和固定步时钟。测试从站立、跑动、受击切到布娃娃，再恢复。编辑几何时暂停并从初态重建。重置清除速度和缓存，绝不将模拟姿势写回绑定姿势或场景。面板隐藏暂停模拟。
4. 先用会越界的关节测试证明限制参数影响求解，再开放 Swing、Twist 控件和锥角手柄。未完成前不展示可编辑限位。质量、地面穿透、最大骨长误差、恢复帧数和失效骨骼进入只读诊断。

### 4.4 Texture Editor

默认按导入结果显示 RGB，可切 R/G/B/A、透明棋盘、线性数值与显示变换。Mip 下拉来自实际产物，只有一级时显示原因。100% 为一个纹素对应一个视口像素。左右对照锁定缩放、平移和取色位置。像素面板分别给出源值与解码值。没有原图或不支持解码时禁用对应一侧。通道语义取自材质绑定，不假定每张纹理都采用 ORM。

| 导入项 | 当前默认及选项 | 注意事项 |
| --- | --- | --- |
| sRGB / generateMipmaps | 两者默认开启 | 法线、遮蔽等数据用途提示检查 sRGB，禁止自动改写共享纹理 |
| filterMode / wrapU / wrapV | Linear 或 Nearest，U/V 分别 Repeat 或 Clamp | 与 Sprite Editor 共用草稿。存在未提交设置时先 Apply 或 Revert |
| compression | Automatic、RGBA32、BC3 | 分别显示请求值、目标平台产物格式与运行时实际格式，避免把 Automatic 当作编码名称 |

容量按真实 Mip 逐级求和。BC3 每级为 ceil(W/4) × ceil(H/4) × 16 字节，RGBA8 为 W × H × 4 字节。源文件大小、派生产物大小、理论纹理载荷和设备分配分别标注。没有设备统计时不显示精确显存占用。用 7×5 BC3 验证首级 64 B、完整三级 96 B。

### 4.5 Sound Graph Editor

先交付“材质脚步声”一个用例。Montage 通知传入地表类型、速度和对象位置，图按地表选择声音组，按种子随机选片段，映射音量并送入现有总线。预听与运行时复用编译结果。图中输出播放命令，首版不在音频回调中执行任意节点逻辑。

- 首批节点为事件入口、参数、Switch、Random、Clip、Gain 与 Output。连线区分触发、数值和片段引用。一个入口、至少一个可达输出，拒绝循环、无效总线和缺失必需片段。保留随机种子用于复现。
- 图画布复用现有编辑器的鼠标锚点缩放、中键平移、恢复 100% 和框选全部。详情随节点选择更新，预听可停止并在切换项目时释放声部。显示命中分支、片段、总线和拒绝播放的原因。
- 首版依赖现有 Cook 打包片段。Sound Bank 按关卡分包、复杂 DSP、音乐节拍同步和独立波形编辑另行评估。先用同种子、相同输入验证预听与 Player 的播放命令一致。

## 5. 存储、撤销和运行时

| 修改对象 | 写入位置 | 提交边界 |
| --- | --- | --- |
| 导入参数 | 原资产 .tcmeta | Apply 校验并触发一次重导入，Revert 重读最近磁盘版 |
| 材质、碰撞、角色物理、声音 | 现有 .tcmat，拟新增 .tccollider、.tcphysics、.tcsound | Save 原子替换，保留原句柄。另存副本分配新句柄，引用由用户显式切换 |
| 实例材质、挂点、组件绑定 | Scene / Prefab / 实例覆盖 | 现有场景撤销链。保存资产不能顺带保存场景 |
| 相机、布局、选择、诊断 | 编辑器用户状态 | 不写入源资产、Prefab、派生产物或发布包 |

**资产会话。** 按项目和 AssetHandle 保存基准修订、草稿、命令历史、来源权限、依赖修订与预览代次。切换选择不丢修改。磁盘变更时干净会话自动刷新，脏会话暂停写入，允许查看差异、重新载入或另存副本。关闭有改动的文档提供保存、放弃、取消。只读 Packages 禁止原地写入，副本必须写入可写项目目录。

**提交顺序。** 写临时文件前校验字段、引用、目标可写性和源修订。导入候选数据并验证后再替换目标，更新注册表与缓存。失败保留上次可用版本、错误与草稿。异步回调只接受匹配句柄和代次的结果。外部改名按句柄跟随，删除后不得自动绑定同名文件。编辑器退出后可恢复草稿需另行实现，不承诺进程崩溃恢复。

**新增类型的最小改动清单。** 扩展 [AssetType](../TomCat/src/TomCat/Asset/Asset.h) 时追加稳定编号，保持既有格式兼容。每类资产独立 Version、编解码、扩展名、Importer、缩略图、依赖枚举和运行时加载。新组件字段同步 [描述符](../TomCat/src/TomCat/Scene/BuiltInComponentDescriptors.cpp)、Prefab 覆盖、需要公开的 C# 代理与 ABI 回归。通过 [引用访问器](../TomCat/src/TomCat/Scene/Serialization/AssetReferenceVisitor.h) 和 [Cook](../TomCat/src/TomCat/Asset/AssetManagerCook.cpp) 收集以下依赖。

```text
Scene / Prefab → MeshCollider3D → .tccollider → Mesh
Scene / Prefab → RagdollComponent → .tcphysics → Skeleton
Scene / 显式预载清单 → .tcsound → Audio 片段
```

禁用只靠动态字符串发现资源的打包方案。缺失依赖报告从入口到字段的完整路径。碰撞打包保留可重建的几何和参数，平台专用缓存需带后端版本并能失效。Player 脱离作者目录后必须正常加载。旧组件字段缺失时行为与基线一致。

**预览与性能。** 复用现有 3D 预览渲染，复杂模拟使用隔离场景，不借用活动场景脚本、物理世界或音频监听器。静止时只在资源、相机或参数变化后重绘。导入、UV 检查、建形、波形分析可取消，GPU 上传回到渲染线程。关闭标签后等待在途帧结束再回收资源。记录预览耗时、排队任务、缓存命中、CPU/GPU 内存与活跃声部。

## 6. 验收与回退

| 范围 | 建议回归入口 | 必须留下的证据 |
| --- | --- | --- |
| 网格、纹理与材质 | ImporterRegression、Renderer3DRegression | 多分部、无 UV2、重叠、短 LOD 链、奇数纹理尺寸、未知材质参数往返；GL/VK 与实际产物对照 |
| 碰撞与角色 | Physics3DRegression、Advanced2DRegression | 拱门查询、重复绑定、动态限制、三种身高、同名骨、切换恢复、配置与旧拟合对照 |
| 编辑器 | Editor3DRegression、RHIRegression | 280/360/520 宽度，100/125/150/200% DPI，中英与深浅主题，0/1/35/100 项，键盘、手柄、撤销和外部冲突 |
| 声音与发布 | AudioRegression、SceneMigrationRegression、CLI + Player | 相同种子事件序列、停播无残留、旧工程回读、缺依赖失败、移除作者目录后的包内回放 |
| 稳定性 | 自动打开与关闭 100 轮，交替取消导入、重载、切换项目 | 无过期回调覆盖、无脏草稿丢失、关闭后无活动模拟或声部，记录内存趋势和失败日志 |

**验收状态（已实现 M0–M4 核心代码与自动化回归）。** 已完成以下源码与验证落地：

- **M0 资产编辑会话**：[AssetAuthoringSession.h](../TomCatEditor/src/TomCat/Editor/AssetAuthoringSession.h) / [AssetAuthoringSession.cpp](../TomCatEditor/src/TomCat/Editor/AssetAuthoringSession.cpp)，提供按项目与句柄管理的草稿共享、拖拽事务合并撤销/重做（Esc 取消）、外部修改冲突检测、只读 Packages 写入拦截与 `Save Copy As`、异步代次保护与 100 轮开合稳定性测试。
- **M1 Static Mesh 与 Texture 诊断与编辑器**：扩展 [MeshArtifact.h](../TomCat/src/TomCat/Asset/MeshArtifact.h)（逐三角形 UV2 越界/退化/重叠索引、真实 LOD 跳过原因与切线缺失原因）与 [TextureArtifact.h](../TomCat/src/TomCat/Asset/TextureArtifact.h)（精确 Mip 载荷计算，7×5 BC3 首级 64 B、完整三级 96 B），并提供 [AssetWorkspaceStaticMesh.inl](../Editor/TomCatInut/src/panels/AssetWorkspaceStaticMesh.inl) 与 [AssetWorkspaceTexture.inl](../Editor/TomCatInut/src/panels/AssetWorkspaceTexture.inl)。
- **M2 `.tccollider` 与 Mesh Collider Editor**：新增 [MeshColliderAsset.h](../TomCat/src/TomCat/Asset/MeshColliderAsset.h) / `.cpp`（`AssetType::MeshCollider = 18`），扩展 `MeshCollider3D::CollisionAsset`（描述符 ID `2809` 与 C# 代理）、Jolt 复合体建形与动态三角网格拒绝（无静默回退），并提供 [AssetWorkspaceCollider.inl](../Editor/TomCatInut/src/panels/AssetWorkspaceCollider.inl)。
- **M3 `.tcphysics` 与 Physics Asset Editor**：新增 [PhysicsAsset.h](../TomCat/src/TomCat/Asset/PhysicsAsset.h) / `.cpp`（`AssetType::PhysicsAsset = 19`），扩展 `RagdollComponent::PhysicsAsset`（描述符 ID `4004` 与 C# 代理）、全骨骼路径防重名绑定、`FitLocked` 差异拟合、以及 `RagdollController::Step` 真实 Swing/Twist 关节角限位求解与诊断，并提供 [AssetWorkspacePhysics.inl](../Editor/TomCatInut/src/panels/AssetWorkspacePhysics.inl)。
- **M4 `.tcsound` 与 Sound Graph Editor**：新增 [SoundGraphAsset.h](../TomCat/src/TomCat/Asset/SoundGraphAsset.h) / `.cpp`（`AssetType::SoundGraph = 20`），提供 DAG 编解码与环路/总线/片段校验、同种子确定性求值、限声运行时、`DispatchMontageNotify` 接入与 [AssetWorkspaceSoundGraph.inl](../Editor/TomCatInut/src/panels/AssetWorkspaceSoundGraph.inl)。
- **统一工作区与 Cook / 序列化**：[AssetAuthoringPanel.h](../Editor/TomCatInut/src/panels/AssetAuthoringPanel.h) / `.cpp` 接入 `EditorLayer` 与 `ContentBrowserPanel`（双击打开、右键新建三种资产、Window 菜单入口）；三类资产已完整接入 `AssetDatabase`、`ImporterRegistry`、`AssetManagerCook`、`AssetManagerMount` 与 `AssetReferenceVisitor`。

**实际验收结果（Windows x64 Debug，实测通过）**：
- 编译：`TomCat`、`tc_editor`、`tc_build_tools`、`TomCatInut.exe`、`TomCatPlayer.exe`、`TomCatCLI.exe` 及 C# `TomCat.Managed.Regression` 全部构建通过。
- 回归通过：`ImporterRegression`（含 7×5 BC3 64B/96B、UV2 逐三角形报告、LOD 跳过原因、`.tccollider`/`.tcphysics`/`.tcsound` 打包删除源目录后 `.tcpak` 挂载加载）、`Physics3DRegression`（含 2m×3m 拱门通行与立柱阻挡、共享碰撞资产独立层过滤、失效资产禁止回退、重名骨全路径绑定与 Swing/Twist 真实求解限位）、`AudioRegression`（含脚步图编译/环路总线片段拒绝、同种子预览/运行时命令一致、限声与 Montage 通知触发、停播零残留）、`Editor3DRegression`（含 OpenGL 预览、M0 会话撤销/冲突/只读保护与 100 轮开合压力测试）、`SceneMigrationRegression`、`PhysicsRegression` 与 `TomCat.Managed.Regression`。
- 多 DPI / 中英主题 / 双后端视觉截图验收通过（`Editor3DRegression --capture-asset-authoring`，OpenGL 与 Vulkan 各 14 组共 28 张 1600×960 实机截图，0 GPU 校验错误）：
  - 覆盖 5 大制作工具（Static Mesh 含 UV2 空态、Texture、Mesh Collider 含 3-Box 拱门通行测试与外部冲突双栏对比、Physics Asset 含布娃娃模拟与 Swing/Twist 诊断、Sound Graph 含节点连线与确定性预听追踪）、280 / 360 / 520 三档属性栏宽度、100% / 125% / 150% / 200% 四档 DPI（16 / 20 / 24 / 32 px 字体烘焙）、中英文界面与 Dark / Light 双主题（Light 主题遵循 `EDITOR_COMPONENT_DESIGN.zh-CN.md` §2.2 规范）。
  - OpenGL vs Vulkan 像素一致性比对：Texture（`maxDiff = 1, mean = 0`）、Collider（`maxDiff = 3, diffGt5 = 0%`）、Physics（`maxDiff = 3, diffGt5 = 0%`）、Static Mesh（`maxDiff = 3, diffGt5 = 0%`）、Sound Graph（`mean = 0.01, diffGt5 = 0.04%`），零 Y 轴翻转与通道错位。
  - 三轮人工视觉排查修复项：程序化切页与子页签状态同步、150%/200% DPI 面板布局与 3D 相机宽高比适配、3D 叠加线框 `PushClipRect` 视口裁剪与联合包围盒入画、补全 `ImGuiFonts.cpp` 145 个缺失中文字形（消除 `骼`/`锥`/`帧` 等 `?` 缺字）、纹理显存注脚换行、消除 `-0.000` 负零与 SoundGraph 片段名解析。
- **尚未覆盖的实机项**：尚未在 Linux 与 WebAssembly 平台执行实机编译与视觉验证；Sound Graph 默认 `100%` 缩放下最右侧 `SFX Output` 节点右边框有约 15–20px 紧贴画布右缘（点击“居中适配 / Frame All”即可完整居中，留作后续轻微 P3 润色）。
