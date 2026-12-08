# Editor 与 Hub 控件一致性检查

日期：2026-12-08。依据：`EDITOR_COMPONENT_DESIGN.zh-CN.md` 和用户提供的 Unity 截图。

这份记录区分源码检查、实现修改与实机验收；不把共享代码或编译通过视为所有页面已经验收。

## 已检查与修改

| 范围 | 发现与处理 |
| --- | --- |
| 字体、DPI、控件尺寸 | Editor 正文字号 16；Hub 使用同一 EditorStyling。逻辑字号、圆角、内边距集中到 `EditorStyle.h`。ImGui 层跟随窗口 DPI，不再依赖各个宿主自行转发。 |
| 共享控件 | 从私有 Inspector 头文件提取到 `TomCatEditor/EditorControls.h`；旧入口仅为别名。滑块为细轨道、圆钮、右侧独立数值框；整数 / 双精度不经 float 中转，保留混合值与拖动编辑状态。窄向量使用带范围的同行轴向数值框。 |
| Editor 主界面 | 偏好设置、运行时场景开关、Game 视图缩放及分辨率下拉统一入口；加载条使用实际字体行高，项目名换行，后台任务提示按 DPI 布局。 |
| Scene 工具栏 | 模式、变换工具及停靠预览使用共同的逻辑尺寸，跟随字体；按钮高度取自原生菜单行，避免文字扩大而命中区域仍固定。 |
| Build / Project Settings | 设置页下拉、碰撞步数滑块、属性复选框统一；固定构建目标信息改为真实只读文字；Development Build 回归标签 / 控件两列。 |
| Inspector / 脚本 | 材质数量右对齐、列表页脚共用＋/−；事件同类控件统一。脚本标量、64 位整数、双精度及带范围向量使用共享实现。 |
| 资产 / 切片 / 动画 / 瓦片 | 缩放、帧选择、时间游标、名称、坐标、Pivot、边框、参数及选项接入共享控件；集合页脚保留原数据修改、最少数量和引用清理。 |
| Project / Console / Profiler | 过滤器与详情下拉统一；记录、实时跟随等工具栏开关保持紧凑语义。连续工具栏允许直角接缝。 |
| Hub 项目、安装、新建、设置 | 移除独立字段样式覆盖；语言改为共享下拉，目录改为左标签、引用面板与明确选择按钮；按钮按字体高度；路径省略与项目首字符按 UTF-8 字符处理。 |
| 菜单、搜索、重命名、表格 | 保留其专用交互，复用全局主题。已有标签的表格单元格、搜索输入、就地重命名可直接使用原生输入，不再额外叠加标签。 |

## 源码扫描

Editor/TomCatInut/src 与 Builder/Manager/src 中的 Slider / VSlider / Combo / BeginCombo 已通过共享控件入口；原生调用仅留在共享实现内部。无通过 FontGlobalScale / SetWindowFontScale 拉伸字形的业务代码。主工作区、菜单与工具栏的直角连接是明确的布局用途，不作为普通表单样式例外。

## 验证记录

- 第一轮：Release Editor 构建通过；Vulkan 实机在系统 175% 和自定义 210% 下查看材质集合；新增 100 → 101，自动化撤销恢复 100。
- 扩展范围后：Release Editor 与 Release Hub 构建均通过；日志分别为 `.scratch/ui-consistency-editor-final.log` 和 `.scratch/ui-consistency-hub-final.log`。`git diff --check` 未发现空白错误。
- 无窗口 ImGui 检查通过：100/125/150/175/200/210% 下，进度条高度容纳文字、集合页脚宽度随字体缩放，新增、删除、禁用删除行为正确；64 位整数位置比例及未交互时的整数 / 双精度数值保持正确。检查程序位于 `.scratch/ui-fixes-2026-12-08/controls-check.cpp`。这不是实际显示器上的视觉验收，也不覆盖数值编辑的全部输入路径。
- 后续逐页实机检查已按下节范围完成；它替代此前因窗口关闭而未完成的检查状态。最终修复构建通过，日志为 `.scratch/ui-acceptance-final-build.log`。
- 未执行完整 Windows 多显示器迁移、各 DPI 实机视觉矩阵、OpenGL/Web，以及所有组件的多选、Redo、Prefab override 矩阵。不能据此宣称这些组合通过。

## 行为边界

界面缩放偏好仍按现有实现仅作用于本次会话。图编辑器、时间轴、资产拖拽、目录选择和项目创建继续使用既有数据路径；本次不新增未实现的产品选项。复杂集合保留必要的单项删除入口，页脚删除选中项或明确提示的末项。

## 2026-12-08 逐页实机检查

环境：Windows，系统 DPI 175%，Release Editor，Vulkan / NVIDIA GeForce RTX 5060 Laptop GPU。测试项目位于 `.scratch/ui-fixes-2026-12-08/InspectorReview`。Hub 使用本地 Release 构建。截图是实际窗口截图，不是设计稿。

| 页面 / 范围 | 实际检查与结果 |
| --- | --- |
| Game 工具栏、Stats | 发现共享滑块在菜单栏内被裁切、Stats 未贴右；修复复合字段的内部布局与菜单栏边界计算后，滑块可见，点击从 1.0x 改为 1.7x，预览同步改变；右侧 Stats 能展开统计。 |
| Editor Preferences | 轨道点击从系统 175% 改到有效 238%；数值框双击输入 1.0 并 Enter 恢复 175%。字体、字段随之缩放，说明可滚动，无原图中的大块原生滑条。 |
| Scene、Hierarchy、Project | 查看停靠切换、层级选择、资源列表与选中反馈；调整上下分隔条后面板跟随变化。未把所有 Scene 操作工具的功能测试纳入本次 UI 验收。 |
| Tags and Layers | 查看默认标签、层名称与滚动区；未改正式项目设置。 |
| Physics 2D / Physics 3D 设置 | 检查重力、步长、Collision Steps 和碰撞矩阵；修复固定标签列造成的截断，Physics 2D 长标签实机复验正常。 |
| Player 设置 | 检查身份、显示和目录区域；修复标签与输入框重叠，Default Is Native Resolution、屏幕宽高等完整显示。 |
| Build Settings | 查看场景列表、只读平台 / 架构、Development Build 和构建按钮；发现固定宽度的 Index / Order / Remove 列截字，已按共享字号比例修复，最终构建实机复验列标题及 Remove 按钮完整显示。未执行正式 Player 构建或 Build And Run。 |
| Button / Slider / Canvas Inspector | 查看属性、颜色、滑块、条件项；Button 从空事件列表新增一项，Ctrl+Z 恢复空列表。 |
| Physics 2D / 3D、Lighting、Audio Inspector | 查看属性与分组；展开 Rigidbody 约束，XYZ 同行；Audio Spatial Blend 滑块与独立数值框可见。 |
| Materials Inspector | 实际展开 100 项集合，约六行可见、列表内部滚动、数量与右侧相连页脚正确。增删 / Undo 的数据验证见第一轮记录。 |
| Sprite / Animator Inspector | 修复已有 Flip 属性列中重复套用字段布局造成的 X/Y 挤压；复验两个紧凑开关均可见。 |
| Particle Inspector | 查看 Main、Emission、Renderer 及折叠模块，滚动至下半页；未测试所有粒子模拟参数组合。 |
| Tilemap Inspector / Tile Palette 绘制页 | 修复说明截断、Flip 控件布局、按钮行过宽，以及 Eyedropper 与 Erase 文字重叠；复验说明换行、按钮两行、工具名称分离。 |
| Animation 资产页 | 新建独立测试动画，选择纹理、新增帧并保存；帧滑块、预览与保存反馈正常。 |
| Animator Controller 资产页 | 选择测试动画、新增状态、查看 Entry 连线与状态属性并保存；图与属性区域正常。 |
| Tile Palette 资产页 | 查看 Cell Size / Gap、坐标、空列表、资源选择框与禁用页脚。未执行绘制写入。 |
| Texture Asset Inspector / Sprite Atlas Tools | 查看导入设置和预览；打开切片工具，32×32 网格生成四块切片，查看 Rect / Pivot / Border，再 Cancel 返回，导入仍为 Single。 |
| Console | 查看工具栏、来源下拉与空日志详情区；没有清除用户日志。 |
| Profiler | 开始录制、看到 CPU 曲线和调用明细，再停止录制；保留帧选择与视图下拉。 |
| Runtime Scenes | 查看编辑态提示；进入 Play 后查看进度条、Allow scene activation、已加载场景与持久化开关；停止 Play 返回编辑态。 |
| Hub 项目 / 安装 / 新建 | 查看项目列表、安装空态、新建页 2D/3D 模板与禁用创建提示。当前无可用编辑器版本，未执行项目创建或安装。 |
| Hub 设置 | 实际展开语言选择器，中文切换英文后恢复中文；目录省略与字段对齐正常。未更改目录。 |

### 本轮发现并修复

1. Game Scale 滑块被菜单栏排版裁切；Stats 使用了错误的内容区宽度。
2. Project Settings 固定标签列导致长标签与输入重叠。
3. Sprite Flip X/Y 重复字段布局导致控件挤压。
4. Tilemap 说明、翻转和命令按钮未适应窄 Inspector。
5. Tile Palette 的固定工具宽度无法容纳当前字体下的 Eyedropper。
6. Build Settings 固定物理像素列宽在 175% 下裁掉操作文字。

### 本地实机证据

截图目录：`.scratch/ui-fixes-2026-12-08/evidence`。包括 `game-slider-stats.png`、`build-settings.png`、`player-settings.png`、`sprite-flip.png`、`tilemap-palette.png`、`animation-asset.png`、`animator-asset.png`、`palette-asset.png`、`sprite-atlas.png`、`profiler-recording.png`、`runtime-scenes.png`、`hub-projects.png`、`hub-new-project.png`、`hub-settings-zh.png` 与 `hub-settings-en.png`。

这是上述页面在当前桌面环境下的检查记录，不代表每个组件、每种导入类型、每个 DPI / 后端及 Undo / Redo / Prefab / 多选组合均已验收。Hub 安装和创建流程仅检查空态 / 禁用态，不能标为端到端功能通过。Open Project 加载弹窗在小型热缓存项目中过快，本轮没有捕获其稳定实机截图，仍以之前的修复和无窗口几何检查为证据。

### Build Settings 场景显示与入口规则复验

根据后续反馈，场景列改为仅显示不带 `.tomcat` 扩展名的名称，完整路径保留在悬停提示；移除 Entry 列和入口单选按钮。首个启用场景（构建索引 0）就是启动入口。配置加载、保存、构建入口解析及运行时 SceneManager 均遵循列表顺序，旧配置的独立入口字段仅保留为兼容镜像。

- Release Editor 与 PhysicsRegression 编译通过。
- `project settings persistence and validation` 通过，覆盖重排、禁用首项、全部禁用、空列表、重载和旧独立入口纠正。
- `legacy project BuildSettings migration` 与 `single SceneManager deferred transition, reload, rollback, and generation` 通过；后者验证旧入口值无法覆盖有序场景列表。
- 新版 Editor 实机确认无 Entry 列、场景名无扩展名。取消唯一场景勾选后，自动化读取入口为 0；重新勾选后入口恢复为该场景，列表索引为 0。测试项目已恢复启用状态。

最终界面证据：`.scratch/ui-fixes-2026-12-08/evidence/build-settings-order-entry.png`，取代前一轮 `build-settings.png` 中的旧场景列表。此次未执行 Player 导出与启动。
