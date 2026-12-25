# 编辑器面板交互对照与验收

本表是[编辑器组件设计规范 §6](EDITOR_COMPONENT_DESIGN.zh-CN.md#6-专用面板与工作区)的交互附表。按用户可打开的工作区组织，覆盖 Window、File、Edit、Modules、独立资产工具、Inspector 内工具和 Hub。组件字段仍按主规范 §3 至 §5 验收。菜单、弹窗和挂载在各面板里的预览分别归到宿主，运行时动态注册的插件按扩展契约检查。

## 证据边界

- **实机**指本次在 Windows 的 Unity 2022.3.9f1、Recycle 工程、已修改的 Untitled 场景里进行的点击操作。未进入 Play，未保存或创建 Unity 资产，结束时回到 Scene、Grid 选中、Inspector 解锁。另一个参考工程 mhyWrittenExam 配置是 2022.3.48f1、Timeline 1.7.6，不能把这两个版本的证据混用。
- **手册**以链接标明版本，包文档与不同版本用于核对交互语义，不推断当前安装的包版本。**类比**表示没有采用同名功能一一对应的假设。
- **源码**来自 [EditorLayerUI.cpp](../Editor/TomCatInut/src/EditorLayerUI.cpp)、[面板目录](../Editor/TomCatInut/src/panels/)、[EditorBuildController.cpp](../Editor/TomCatInut/src/EditorBuildController.cpp) 和 [Hub](../Builder/Manager/src/ExampleLayer.cpp)。下表最后一列是差距或待复测动作，不表示已经实现或通过。早期验收另见[控件一致性检查](EDITOR_UI_CONSISTENCY_AUDIT.zh-CN.md)。

### 本次 Unity 实机观察

| 操作顺序 | 直接观察 | 对 TomCat 的约束 |
| --- | --- | --- |
| 在 Hierarchy 选 Grid，点 Timeline，再选 Tilemap | 创建提示里的目标名从 Grid 变成 Tilemap，播放控件保持禁用，Inspector 同步切换 | 选取只更新上下文。创建是单独的用户动作 |
| Inspector 锁住 Tilemap，重新选 Grid，随后解锁 | Timeline 显示 Grid，Inspector 仍是 Tilemap。解锁后 Inspector 立即显示 Grid | 每个窗口有自己的跟随策略，不能以全局锁冻结所有窗口 |
| 点 Animator，切 Layers → Parameters → Layers | 右侧网格一直存在，左栏空列表保留，Parameters 出现名称筛选区 | 无 Controller 可以检查界面，不产生默认状态或虚假层 |
| 点 Game 再回 Scene | Game 工具栏显示 Display、Full HD、比例和 Play Focused，画面按比例留边。Scene 恢复 2D 网格 | Game 分辨率、窗口尺寸和 Scene 相机分别保存 |
| 选 Grid，从 Scene 的 Open Tile Palette 打开浮窗，再选 Main Camera | Active Tilemap 仍指向 Tilemap，同时显示 No Valid Palette、Default Brush 和连续填充选项。Inspector 切成 Camera | 画笔目标、调色板资产和全局选择是三份独立状态 |

这些观察没有覆盖实际落盘、拖放、右键持续按住并组合键、烘焙或构建。相机组合键依据[导航手册](https://docs.unity3d.com/cn/2022.3/Manual/SceneViewNavigation.html)和 TomCat 自动化输入验证。调色板为空时未在用户工程造数据进行绘制。

## 逐面板检查

### 窗口、对象与输入

| 面板 | Unity 依据与操作 | TomCat 源码现状 | 差距与复测 |
| --- | --- | --- | --- |
| 工作区、全局菜单、状态栏 | [停靠与布局](https://docs.unity3d.com/cn/2022.1/Manual/CustomizingYourWorkspace.html) · 拖标签停靠、分离、切换工作区 | EditorLayerUI 有布局预设、面板循环、浮窗关闭和播放工具栏 | 循环与批量关闭仍按部分窗口枚举。逐窗检查浮动、跨 DPI、最大化、恢复和脏文档保留 |
| Hierarchy | 实机及[层级](https://docs.unity3d.com/es/2019.4/Manual/Hierarchy.html) · 选择驱动 Inspector，拖放改变层级 | SceneHierarchyTreePanel 管理多选、重命名、可见性、父子关系、创建菜单 | 单击选择、双击定位、Ctrl 切换、Shift 范围、F2/Esc、无效循环父级、撤销后选择恢复。隐藏不得修改运行时启用状态 |
| Scene、变换和方向控件 | 实机及[导航](https://docs.unity3d.com/cn/2022.3/Manual/SceneViewNavigation.html) · 视口控制与物体工具分开 | EditorCamera、EditorLayer 和 EditorViewportHandles 处理视点、手柄和拾取，EditorTileGrid 复用运行时坐标 | 重点检查首次右键、输入框失焦、飞行松键、屏幕边缘、切出程序。确认 3D 正交下右键环绕，2D 下右键平移，透视下右键飞行 |
| Game | 实机及[Game 视图](https://docs.unity3d.com/cn/2022.2/Manual/GameView.html) · 分辨率、缩放与播放焦点分离 | 视口独立分辨率、缩放、渲染目标和脚本输入门控 | 检查留边区点击不传给游戏，Pause / Step 不重复输入，切回 Scene 即可导航。多显示器与自动聚焦策略单独验收 |
| Inspector、Prefab 实例 | 实机及[锁定](https://docs.unity3d.com/cn/2018.3/Manual/InspectorOptions.html)、[实例覆盖](https://docs.unity3d.com/es/current/Manual/EditingPrefabViaInstance.html) | SceneInspectorPanel 分别锁定对象和资产，按组件和引用渲染，支持覆盖操作 | 锁定后改选、删除目标、撤销、解锁。多选混合值只改操作轴，Apply / Revert 要说明影响资产还是实例 |
| Project | [Project](https://docs.unity3d.com/cn/2022.1/Manual/ProjectView.html) · 浏览、搜索、创建、双击打开和拖出 | ContentBrowserPanel 有单双栏、筛选、重命名和专用资产打开回调 | 单击只选取。双击同一资产聚焦已有文档。移动后按句柄解析。搜索时不得误触 Scene 工具。重名资产显示可区分的路径 |
| Asset Inspector | [导入器的 Apply/Revert](https://docs.unity3d.com/ja/current/ScriptReference/AssetImporters.AssetImporterEditor-needsApplyRevert.html) | ContentBrowserAssetInspector、ContentBrowser3DInspector 提供元数据、子资产、预览、导入设置和脚本检查 | 修改导入设置后切选，检查草稿归属。失败保留输入，重导入成功刷新依赖，脚本编译状态与磁盘版本一致 |
| Sprite Editor / Sprite Atlas Tools | [Sprite Editor](https://docs.unity3d.com/ru/current/Manual/SpriteEditor.html) · 纹理切片、枢轴和边框 | Project 纹理入口、图集工具弹窗、子资产选择器 | 未选纹理时显示禁用原因。取消切片不改已有引用，切片后拖入 Palette 和 Animation 检查子资产 UV 与句柄 |
| 模块面板 | 类比 [EditorWindow](https://docs.unity3d.com/es/current/ScriptReference/EditorWindow.Focus.html) | Modules 按模块注册信息和稳定 ID 绘制 | 不得以标题作唯一键。重载、卸载或异常需释放焦点、回调和工具占用。第三方模块内部 UI 单独验收 |
| Hub | 类比[打开工程](https://docs.unity3d.com/es/current/Manual/GettingStartedOpeningProjects.html) | Builder/Manager 的项目列表、添加、新建和设置 | 无效目录、同名异路径、已经打开、版本不匹配分别提示。取消不改项目。最近列表与磁盘项目分开处理 |

### 资源工作区

Asset Editor 共用 [AssetAuthoringPanel](../Editor/TomCatInut/src/panels/AssetAuthoringPanel.cpp) 和 [AssetDocumentSession](../TomCatEditor/src/TomCat/Editor/AssetAuthoringSession.h)。文档键包含项目根、资产句柄和工具。切换文档检查 Undo / Redo、Save、另存副本、磁盘差异及源文件冲突。以下工作区共用窗口，分别验收。

| 工作区 | Unity 依据与操作 | TomCat 源码现状 | 差距与复测 |
| --- | --- | --- | --- |
| Static Mesh | [模型导入](https://docs.unity3d.com/es/2020.2/Manual/FBXImporter-Model.html) · 修改导入选项再应用 | 部件预览、UV、导入动画、重导入、创建碰撞和骨骼挂点 | 切部件时保留相机。区分实例材质覆盖与源模型重导入，失效子资产不能默默改指向 |
| Texture | [导入器](https://docs.unity3d.com/ja/current/ScriptReference/AssetImporters.AssetImporterEditor-needsApplyRevert.html) · 区分查看与提交 | 棋盘格、线性预览、对比、缩放、sRGB、Mip 和 Apply/Revert | 棋盘格和缩放不触发导入。对比前后保持观察区域，应用失败可重试 |
| Material | [材质关键字](https://docs.unity3d.com/cn/2021.3/Manual/shader-keywords-material-inspector.html) | 材质字段、球体预览、Shader Graph 入口、资产保存 | 切换 Shader 后按属性类型核对旧值。预览不污染场景。保存后重开检查纹理、参数和引用者 |
| Mesh Collider | [Mesh Collider](https://docs.unity3d.com/cn/2022.3/Manual/class-MeshCollider.html) | 碰撞网格、凸包、复合盒、射线和胶囊检查 | 切换模式显示重建影响，检查不支持的刚体组合，预览几何与运行时重建结果一致 |
| Physics Asset | 类比[布娃娃](https://docs.unity3d.com/cn/2022.3/Manual/ragdoll-physics-section.html) | 绑定姿态、动画和模拟模式，关节限制、锁定拟合、重置 | Step、恢复和自动拟合不能改被锁定骨骼。退出模拟清理速度，草稿只保存配置 |
| Sound Graph | 类比[Audio Mixer](https://docs.unity3d.com/ru/2019.4/Manual/AudioMixer.html)的路由和试听 | Clip、Gain、参数映射、缩放及试听 | 预览开始、停止、切文档和关闭后检查音源释放。Mixer 总线和快照不计作 Sound Graph 已有能力 |

### 动画、瓦片和场景制作

| 面板 | Unity 依据与操作 | TomCat 源码现状 | 差距与复测 |
| --- | --- | --- | --- |
| Animation | [Animation 窗口](https://docs.unity3d.com/ja/2022.1/Manual/animeditor-UsingAnimationEditor.html) · 选择剪辑、定位时间、预览与录制分离 | SceneAuthoringEditorsPanel 有 Animation Clip 文档、内嵌 Sprite 逐帧动画、拖入帧和预览恢复 | 检查切实体、关窗、进入 Play 时解除临时 Sprite 覆盖，通用属性录制与曲线不可按已有逐帧编辑计验收 |
| Animator、Blend Tree、Pose Graph | 实机及[Animator](https://docs.unity3d.com/cn/2022.1/Manual/AnimatorWindow.html) · Controller 与场景 Animator 分开，图节点和参数按文档显示 | 骨骼 Controller 的 Layers & Curves 与 Pose Graph 共享节点，支持多层覆盖或叠加、逐骨骼遮罩、相位权重曲线及运行状态高亮。Sprite 保留原路径 | 检查增删层、混合树切换、动作与参数引用、刷新和保存点撤销。可选独立入口与时钟，共用状态图。分层独立图及通用属性录制仍需扩展 |
| Timeline | 实机及[资产与实例](https://docs.unity3d.com/cn/2019.2/Manual/TimelineWorkflowCreatingAssetInstance.html)、[窗口锁](https://docs.unity3d.com/kr/Packages/com.unity.timeline%401.6/api/UnityEditor.Timeline.TimelineEditorWindow.locked.html) | CinematicEditors 提供选择器、锁、Create、Director 选择、轨道、吸附、预览副本、文档历史与 Apply/Revert | Create 自动在 Assets 生成唯一文件名，未提供 Unity 式保存位置对话框。检查同一序列两个 Director 切换、绑定缺失、预览退出、修改冲突 |
| Montage | 类比[剪辑事件](https://docs.unity3d.com/es/2021.1/Manual/AnimationEventsOnImportedClips.html)和 Timeline，非同名窗口 | MontageEditor 提供区段、片段、通知、角色预览和时间吸附 | 切换角色不应重写剪辑。通知跨循环只触发一次。切回 Timeline 检查预览互斥、场景无残留 |
| Humanoid Avatar / IK / 表情 | [Avatar Mapping](https://docs.unity3d.com/cn/2022.2/Manual/class-Avatar.html) · 必需骨骼、姿势与应用 | HumanoidAvatarPanel 提供自动映射、骨骼、重定向、目标和极向量手柄、表情预设与关键帧 | 检查无骨架、缺必需骨、重复映射、切角色时未保存的映射。IK 拖动一次只提交一次，切工具需释放手柄 |
| Tile Palette、Grid、Tilemap | 实机及[调色板工具](https://docs.unity3d.com/cn/2023.2/Manual/tile-palette-ui-ref.html)、[绘制](https://docs.unity3d.com/es/2021.1/Manual/Tilemap-Painting.html) | TilePaletteEditor 用独立目标和文档，支持坐标缩略图、选取、移动、画笔、框填、吸取、擦除、连续或同类填充、碰撞编辑 | 当前选择和移动以单格为单位，尚无多格图案笔刷、可编程 Brush、Z 层或场景淡化。仅矩形网格生成合并碰撞。检查同名目标、负坐标、重复 Sprite、删除目标与取消笔画 |
| Terrain 表面工具 | [地形工具](https://docs.unity3d.com/ru/current/Manual/terrain-UsingTerrains.html) · 选工具与 Scene 笔刷分开 | TerrainSurfaceTool 处理高度场、图层、笔刷、道路、导入和草稿。高度场是无厚度表面，由独立碰撞组件消费 | 检查 Set Height 抬高基面后降低挖坑、下限、邻块边界、笔刷取消、保存重载。不要把高度差、洞和体素混为同一数据 |
| Voxel & Tile Terrain | 类比地形绘制手势，体素与块数据由 TomCat 定义 | TerrainPanel、VoxelTerrainTool 有块编辑、历史、保存与重载确认 | 核对目标切换、块坐标、体素重建和脏稿提示。不得因选择普通高度场自动转换为体素 |
| Foliage | 类比[地形树木与细节](https://docs.unity3d.com/cn/2018.3/Manual/terrain-UsingTerrains.html) | FoliagePanel 选择或创建目标、法线对齐、左键绘制、Shift 擦除和历史 | 无有效地表时禁画，检查预览半径与实际面积、清空提示、导航时不落笔 |
| World Partition | 类比[多场景](https://docs.unity3d.com/cn/2022.1/Manual/setupmultiplescenes.html)和[LOD](https://docs.unity3d.com/es/current/Manual/class-LODGroup.html) | 支持鼠标锚点缩放、缺少 HLOD 过滤、全场景和单格构建、清单检查与保存 | 实体计数来自场景，范围与驻留量为估算。检查切项目后缓存隔离、单格构建不覆盖其他格和 Play 只读边界 |
| Lighting & GI | [Lighting](https://docs.unity3d.com/cn/2022.3/Manual/lighting-window.html) · 烘焙设置、执行、产物检查 | EditorLayerUI 有异步烘焙、GPU 路径、诊断、代理构建和取消入口 | 检查异步取消、切场景时过期结果丢弃。GPU 路径直接调用 Bake，不承诺所有路径都支持中途取消 |
| Shader Graph | [Shader Graph](https://docs.unity3d.com/cn/Packages/com.unity.shadergraph%4010.5/manual/Shader-Graph-Window.html) · 图、属性和预览分区 | 支持节点增删、连线、编译、数学节点、撤销重做、导出材质及应用到选中对象 | 检查无效连接回滚、撤销后重新编译。渲染扩展的启停、重试和同阶段排序在 Profiler 的 Rendering 页 |
| Input Actions | [Input System 1.7](https://docs.unity3d.com/Packages/com.unity.inputsystem%401.7/manual/ActionAssets.html) · Map、Action、Binding、显式保存 | InputActionsPanel 区分 Save Asset 和 Save Overrides，有重绑、交换和冲突替换 | 捕获输入期间屏蔽导航和全局快捷键。Esc 取消不写覆盖。检查设备拔出和重启后默认值与用户覆盖分离 |

### 调试、构建与设置

| 面板 | Unity 依据与操作 | TomCat 源码现状 | 差距与复测 |
| --- | --- | --- | --- |
| Console | [Console](https://docs.unity3d.com/cn/2022.3/Manual/Console.html) · 过滤、折叠、选中看详情 | Clear、Clear on Play、自动滚动、Error Pause、分类、复制与源文件跳转 | 滚离底部后新日志不抢选中，双击无效路径给反馈。过滤、折叠和清空分别检查 |
| Profiler | [Profiler](https://docs.unity3d.com/cn/2022.2/Manual/ProfilerWindow.html) · 采样、选择历史帧、下钻 | 模块选择、Live、跟随、帧导出、内存基线和 3D 图捕获 | 选历史帧时锁住详情。区分显示最新帧与开始录制。检查数据回绕、无采样和导出失败 |
| Runtime Scenes | 类比[多场景脚本](https://docs.unity3d.com/cn/2022.3/Manual/scriptmultiplescenes.html) | 编辑态提示，Play 查看异步进度、激活、取消、持久对象和资源流统计 | 重复请求、取消后旧进度、激活时序、停止 Play 后清理，不能把调试操作写回编辑场景 |
| Build Settings | [Build Settings](https://docs.unity3d.com/cn/2022.3/Manual/BuildSettings.html) · 场景顺序、启用、Build / Build And Run | EditorBuildController 添加已开场景、调整列表与构建，首个启用场景是入口 | 拖序后检查索引，禁用首项、缺失场景、无启用项、路径错误、取消选择输出目录均有反馈 |
| Project Settings | [Project Settings](https://docs.unity3d.com/cn/2022.3/Manual/comp-ManagerGroup.html) · 工程级配置与搜索 | ProjectSettingsView 按项目维护草稿，Tags and Layers、Physics 2D / 3D、Player、Rendering | 切项目、运行态只读、空搜索、超范围与矩阵对称，区分项目配置和个人偏好 |
| Editor Preferences | [Preferences](https://docs.unity3d.com/cn/2022.3/Manual/Preferences.html) · 编辑器本地设置 | EditorLayerUI 提供会话 UI 比例、重置布局、导航帮助 | 当前 UI 比例是会话级。缩放时检查命中、字体、浮窗，不把偏好写进工程资产 |

### 输入分派细节

以下是 TomCat 当前路由与复测要求。按手势开始时的区域判断所有者。参见 [EditorShortcutRouter](../TomCatEditor/src/TomCat/Editor/EditorShortcutRouter.h)、[EditorLayer](../Editor/TomCatInut/src/EditorLayer.cpp)、[EditorCamera](../TomCatEditor/src/TomCat/Editor/EditorCamera.cpp) 与 [TilePaletteEditor](../Editor/TomCatInut/src/panels/TilePaletteEditor.inl)。

| 开始位置或状态 | 手势 | 处理与复测结果要求 |
| --- | --- | --- |
| 透视 Scene 画布 | 按右键，保持不动再按 W，接着按 D，松开右键继续按 W | 第一步即能前进，无需先拖鼠标。组合方向归一化。松开右键停止位移，不能因 W 自动重复切换工具 |
| 透视 Scene 画布 | 仅右拖，随后 Alt 加左拖 | 前者保持视点更换观察方向，后者绕焦点。检查点与焦点分开，避免画面跳动。右键起于其他窗口时不接管 |
| 非飞行、对象上下文 | Q、W、E、R、F 和 2 | TomCat 的 Q 取消变换工具，W/E/R 依次切换平移、旋转、缩放，F 定位有效选择。2 仅在 Scene 获得焦点时切 2D。已有手柄拖动时禁止切换 |
| Hierarchy、Inspector、Scene | Ctrl 加 X/C/V/D，F2，Delete | 对象剪切、复制、粘贴、复制副本、改名、删除按可用选择和剪贴板判定。Project 重命名框和其他文本框内不得误删对象 |
| 文本编辑、弹窗 | Ctrl+Z/Y，Ctrl+S，Esc | 文本历史优先。已接入 DocumentCommands 的面板按根窗口焦点分发，子面板与浮窗同样生效。保存与撤销分别注册。弹窗阻止文档按键，须检查颜色选择器和确认框不穿透。未注册的动作沿用场景路由 |
| 数值框与属性标签 | 单击、拖选、键入、Enter、Esc，标签水平拖动 | 单击数字进入文本编辑，拖选不改变数值。标签拖动按步长更新，同一拖动合为一次历史。向量只改对应轴，精度范围内显示零而非负零 |
| Project → 引用框或调色板 | 拖入、移出、松开 | 引用框接受匹配资产类型。调色板需要可写文档且打开 Edit Palette，拖入 Sprite 后使用 New Coordinate，冲突时保留候选供另选坐标。切片子资源按独立句柄解析 |
| Tile Palette → Scene | 选择缩略图，点击或拖动，再切到 Inspector | 使用当前笔刷目标，命中轮廓随鼠标更新。快速移动在格子间插值，松开提交。移动和框选使用起止格，吸管读 Sprite、Tint 与碰撞后切回画笔。显示的目标、受影响对象和历史须一致 |
| Animator、Shader Graph | 滚轮、中键、左拖、双击 | 画布坐标与节点命中保持一致。滚轮不应滚动背后窗口。Animator 双击含混合树的状态进入子图，平移与缩放不产生脏标记。Shader Graph 的连线与编译单独验收 |
| Timeline、Montage | 时间尺定位、中键平移、片段拖动、Esc | 区别时间游标、片段主体和修剪边缘。中键只改可见时间范围。拖动中显示吸附，取消后回到原始片段，预览中断要释放场景副本 |
| 场景或项目切换 | 同名对象、同句柄资产、更换工程再返回 | 场景目标按 UUID 重新解析。Animation、Animator、Timeline、Montage 和 Tile Palette 在本进程按项目路径暂存脏稿，不恢复上个工程的笔画、播放和实例绑定。仍须显式保存才能跨进程保留 |

### 对话框与边界

- Unsaved Scene Changes、Recover Scene、Unsaved Asset Changes、Save Asset Copy As 必须展示实际对象和影响范围。取消回原文档，失败保留可重试草稿。恢复副本需要独立检查保存位置。
- Rename Asset、Delete Asset、Rename Animator Item、Select Sprite、引用选择器等使用打开时的目标。Enter 确认前验证，Esc 不应传给场景，关闭后归还焦点。重名、丢失、只读、类型错误均要可辨。
- 高度图导入、移除地形层、放弃地形编辑、重载体素块、构建输出路径等操作要显示受影响对象、范围和是否可撤销。文档保存、场景保存、导入和烘焙分别反馈结果。
- 后台工程打开、验证和构建进度属于任务状态。仅阻断冲突操作，取消和失败后恢复工具状态。音频、相机、角色、Timeline 和 Montage 的预览退出时必须清理临时资源。

## 制作与调试操作

### 骨骼动画层

1. 用 Animator 打开骨骼 Controller，先设置一个可播放的初始状态。在 Layers & Curves 中用 + Layer 新增一层。进入 Pose Graph 可以检查同一组节点。
2. 选择 Clip、Blend Tree 或 Start at。Start at 从指定状态独立播放，沿用 Controller 的过渡和共享参数。各层独立推进时钟。若只想影响该层，入口状态与它后续的状态应组成单独的分支。Any State 过渡也会参与判断。
3. 在 Avatar Mask 填写 Mask root 限定子树。剪辑能够解析到骨架时可用 Add from rig 添加骨骼。比如把 Spine 设为 0.6，Hand 设为 0，检查手部是否仍保持基础动作。叠加层使用休息姿势作默认参考，直接使用剪辑或混合树时可指定参考秒数。
4. Weight Curve 横轴为基础动作的归一化相位。双击加键，拖动或输入具体数值。设三个键为 (0, 0)、(0.5, 1)、(1, 0)，检查权重随动作淡入和淡出。在没有分叉的链上用 Blend Earlier 和 Blend Later 调整顺序。
5. Play 时选中绑定该控制器的角色。当前状态有绿色进度条。用 Pause on state 指定状态，基础层或独立层在帧末匹配就会暂停一次。可用编辑器的单帧步进继续检查。该断点按实体、控制器和状态 ID 匹配，跨场景会清除。单帧内进入又退出的状态可能无法命中。
6. 对旧版 Animator 3D，在 Humanoid Avatar 的表情页先 Set key 再打开 Edit Curve。横轴是秒，插值为线性。Apply to Animator 3D 才写入组件。

### 其他工作区

| 入口 | 操作与边界 |
| --- | --- |
| 资产 Inspector → Asset Information | 保存已有动画、调色板或 Apply Prefab 后，Recover previous as copy 从项目 Library 中的上一版生成新资产。核对内容后再决定是否改引用。 |
| Shader Graph | + Node 可创建 Subtract、Minimum、Maximum、OneMinus、Saturate、Absolute、Dot3、Sine、Fraction。图内撤销只修改草稿，导出的文件与场景材质不会跟随撤销。 |
| Profiler → Rendering → Module render passes | 对已注册的模块通道启停或在同一注入点调整顺序。失败时显示原因，重新勾选触发重试。改动在本次模块加载期间有效。 |
| Profiler → … → Frame breakpoint | 选择 CPU 或 GPU 毫秒阈值，Arm and record 后从新帧开始检查。命中冻结采集，Play 时请求暂停。图表的 P50、P95、P99 和最大值取自当前采样窗口的有限正数。图表约每 0.1 秒刷新，暂停时游戏可能已经前进数帧。 |
| Terrain / Foliage | 鼠标停在 Scene 有效表面时用方括号调整半径。植被先选择 Target。切换目标会清空本工具的旧笔画历史。 |
| World Partition | 选格后 Build Selected Cell，检查产生的代理，再保存清单。Reload 会先询问是否丢弃草稿。清单保存按文件修改时间检查外部变动。 |
| UI Layout Group → Layout Preview | 选择横排、竖排或网格，调整内边距、间距和子元素尺寸。橙色标出超出容器的布局矩形。悬停查看子对象名和尺寸。预览不包含最终旋转与裁剪。 |

## 数据路径与回归入口

| 操作 | 执行链与写入位置 | 失败/撤销边界 |
| --- | --- | --- |
| Tile Palette | 打开或创建 `.tctilepalette` → 解码坐标与 Sprite → 指定目标 UUID → Scene 反投影 → 笔画结束后改 Tilemap2D.Cells → 场景历史 | 调色板 Save 独立写文件。移动、擦除、框填只影响场景。连续填充遍历已有同类邻居，空格只填起点，单次上限 65,536 格 |
| Timeline | 选对象 → 读取 TimelineDirector.Timeline → 按句柄打开 `.tctimeline` → 实例提供 Bindings → 副本预览 → Apply 写序列 | Create 的场景变更可随场景历史撤销，创建出的项目资产独立保留。预览时间和视口平移不写场景 |
| Animator | 双击或通过组件选择 `.tccontroller` → 解码参数、状态和过渡 → 编辑草稿 → Save → 运行时按组件引用加载 | New Controller 建独立资产。Assign 只对类型匹配的未绑定统一 Animator 提供。内嵌 SpriteAnimator 仍有自己的场景编辑路径 |
| 透视导航 | Scene 右键取得手势 → EditorCamera 按帧读六键、方向和时间 → 只更新编辑器相机 → 松开释放 | 默认 5 单位/秒，Shift 四倍，滚轮每格乘 1.2，速度范围 0.05 至 500，单帧时间最多按 0.1 秒计算。没有场景 Undo 项 |

[Editor3DRegression](../Tests/Editor3DRegression/src/Editor3DRegression.cpp) 使用隐藏窗口和临时工程。检查 Inspector 数值、相机、网格、面板上下文及笔画。它直接驱动面板和输入，不覆盖所有操作系统窗口事件。另用 [SpriteAssetRegression](../Tests/SpriteAssetRegression/src/SpriteAssetRegression.cpp) 检查内置资源、场景、Prefab 与 Cook，用 [Advanced2DRegression](../Tests/Advanced2DRegression/src/Advanced2DRegression.cpp) 检查 2D 数据和运行时。

实际验收按“打开空面板 → 指定文档 → 绑定目标 → 切选/锁定 → 跨面板操作 → 取消一次 → 提交一次 → 撤销/重做 → 保存重开 → 删除或替换目标 → 切场景/项目”逐项记录。无对应功能的步骤标记不适用。每次记录版本、平台、渲染后端、复现步骤、期望与实际，不以编译成功代替交互验收。
