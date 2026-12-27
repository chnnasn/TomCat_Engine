# TomCat 中文文档索引

[English](README.en.md) | 简体中文 · 核对日期：2026-12-26

本文覆盖仓库自有文档及依赖集成说明；`vendor/`、`TomCat/vendor/` 内的上游原始资料及许可证按原项目维护。

先看[项目状态与验收](PROJECT_STATUS.zh-CN.md)了解当前交付和未完成事项，再用[项目演进与 Git 主线](PROJECT_HISTORY.zh-CN.md)追踪功能更新。专题指南说明当前用法；带日期的方案、演示和验收保留原始范围。

| 文档 | 中文版本 | 英文版本 |
| --- | --- | --- |
| 项目介绍、构建与功能范围 | [项目总览](../README.zh-CN.md) | [Overview](../README.md) |
| 当前交付、分支边界与验收汇总 | [项目状态](PROJECT_STATUS.zh-CN.md) | — |
| 功能演进、提交映射与历史归档 | [Git 主线记录](PROJECT_HISTORY.zh-CN.md) | — |
| 新建游戏、目录结构与 Git 规则 | [TomCat 游戏项目模板](../Templates/GameProject/README.md) | [GameProject Template](../Templates/GameProject/README.en.md) |
| 项目配置、资产、场景、格式与发布 | [项目系统](../PROJECT_SYSTEM.md) | — |
| **PathVillage 下一阶段实施入口** · Prefab 独测、双房间、路径、UI 地图与实包验收 | **[v1.3 集成方案](PATH_VILLAGE_INTEGRATION_PLAN.zh-CN.md)** | — |
| 历史设计 · 首版范围与九项工具分级 | [v1.2 交付提案](PATH_VILLAGE_DELIVERY_PLAN.zh-CN.md) | — |
| 历史设计 · 运行时数据、游戏模块与编辑器工具 | [v1.1 完整规划](RUNTIME_AND_GAMEPLAY_PLAN.zh-CN.md) | — |
| 模型、碰撞、骨骼物理、纹理与声音制作工具 | [专业资产制作工具方案（提案）](ASSET_AUTHORING_PLAN.zh-CN.md) | — |
| P0 导航、行为树、感知 · P1 音频事件、物理录制、GPU 特效 · P2 PCG、运动匹配 | [八项系统实施方案（提案）](GAMEPLAY_SYSTEMS_PLAN.zh-CN.md) | — |
| 动作输入与八项玩法系统的代码现状、样例体验和验收边界 | [实施与验证记录](INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md) | [四个样例的自动验收](../Scripts/VerifyGameplaySamples.py) |
| 引擎使用全流程：资产/场景/C#/Tilemap/后处理/打包/排障/Godot 移植 | [引擎使用指南](ENGINE_USAGE_GUIDE.zh-CN.md) | — |
| C# 脚本、原生 ABI 与生命周期 | [托管脚本](../Managed/README.zh-CN.md) | [Managed scripting](../Managed/README.md) |
| NuGet 还原、项目引用与托管依赖加载 | [C# 项目依赖](CSHARP_DEPENDENCIES.md) | — |
| 无界面 Cook、修复场景与 Player 构建 | [TomCatCLI](../Tools/TomCatCLI/README.zh-CN.md) | [TomCatCLI](../Tools/TomCatCLI/README.md) |
| Linux 构建、C#、音频、导出与 CI | [Linux 使用说明](LINUX.zh-CN.md) | — |
| 浏览器构建、编辑接口与限制 | [Web 指南](../Web/README.zh-CN.md) | [Web guide](../Web/README.md) |
| 浏览器中文字形与字体来源 | [字体说明](../Web/fonts/README.zh-CN.md) | [Font notes](../Web/fonts/README.md) |
| 3D 渲染、PBR、灯光、阴影、骨骼与双后端回归 | [3D 指南](OPENGL_3D.zh-CN.md) | — |
| 2D 物理示例 | [PhysicsPlayground](../Samples/PhysicsPlayground/README.md) | [PhysicsPlayground (EN)](../Samples/PhysicsPlayground/README.en.md) |
| 2D 完整游戏、存档与独立 Player 示例 | [CoinRunner 中文说明](../Samples/CoinRunner/README.zh-CN.md) | [CoinRunner](../Samples/CoinRunner/README.md) |
| 3D PBR 光照与金属度/粗糙度矩阵示例 | [PBRLighting](../Samples/PBRLighting/README.md) | [PBRLighting (EN)](../Samples/PBRLighting/README.en.md) |
| 3D 六种内置图元示例 | [Primitives3D](../Samples/Primitives3D/README.md) | [Primitives3D (EN)](../Samples/Primitives3D/README.en.md) |
| 3D 骨骼动画、粒子挂点与半透明材质示例 | [Production3D 中文说明](../Samples/Production3D/README.zh-CN.md) | [Production3D](../Samples/Production3D/README.md) |
| 3D 模型导入、>128 骨骼蒙皮与 NPR/PBR 混合渲染示例 | [模型导入与渲染](../Samples/ModelImportAndRendering/README.zh-CN.md) | [ModelImportAndRendering](../Samples/ModelImportAndRendering/README.md) |
| Editor 原生自动化框架（205 项工具、动态发现、事务/异步任务、视口截图与自动诊断） | [原生自动化](Automation.md) | [工具协议目录](AutomationTools.json) |
| 桌面实机录制、历史档案与复现 | [录制说明](portfolio/README.md) | [Recording Archive](portfolio/README.en.md) |
| Prefab、场景、调试与 UI 原始目标（历史） | [开发方案归档](PRODUCT_CAPABILITIES_PLAN.zh-CN.md) | — |
| 制作工具和发布检查 | [本轮实现、操作与验证范围](PRODUCTION_TOOLS.zh-CN.md) | — |
| 关联 Prefab、覆盖、嵌套和变体 | [Prefab 工作流](PREFAB_WORKFLOW.zh-CN.md) | — |
| 异步加载、叠加、持久对象与显式卸载 | [场景流式加载](SCENE_STREAMING.zh-CN.md) | — |
| 大世界、资源流式加载、稳定性、Terrain、烘焙 GI 与编辑器插件 | [实施方案与优先级（提案）](LARGE_WORLD_PLAN.zh-CN.md) | — |
| 动作输入、渲染管线、开放世界工具、物理、动画与 UI | [分阶段实施方案与验收标准（提案）](ENGINE_FEATURE_ROADMAP.zh-CN.md) | — |
| 输入资产、Player Input、改键与 Ember Pass 联合验收 | [动作输入系统实施方案（提案）](INPUT_SYSTEM_PLAN.zh-CN.md) | — |
| 地形 PBR、分区与 HLOD、序列化审查、全管线渲染、角色工具、第三人称示例与长测 | [开放世界制作与交付方案（提案）](OPEN_WORLD_DELIVERY_PLAN.zh-CN.md) | — |
| 单 Terrain 扩块、灰度图与纹理导入、角色资产、渲染同步和长测 | [后续交付方案（提案）](TERRAIN_AUTHORING_PLAN.zh-CN.md) | — |
| 山口信标四格与 7×7 示例、独立 Player、角色工具与分区巡游压力测试 | [生成、操作及首轮实测](../Samples/BeaconValley/README.zh-CN.md) | — |
| Terrain 与 Terrain Collider、7×7 分区示例、资源诊断与插件面板 | [Set Height 笔刷、生成工程与回放测试](../Samples/LargeWorld/README.zh-CN.md) | — |
| 纹理预加载、失败诊断与 GPU 就绪屏障 | [纹理就绪状态](TEXTURE_READINESS.zh-CN.md) | — |
| 过滤/寻址参数、TCTX v1/v2 与 Cook | — | [Texture sampling](texture-sampling.md) |
| 性能采集、资源统计与 C# 断点流程 | [调试与性能分析](DEBUGGING_AND_PROFILING.md) | — |
| 滑条、滚动、输入、主题与游戏本地化 | [运行时 UI 控件](RUNTIME_UI_PRODUCT.zh-CN.md) | — |
| 分帧激活、国际化、2D 制作与媒体生产 | [P1 使用与边界](P1_PRODUCTION.md) | — |
| 组件设计原则、控件样式、布局、交互与验收模板 | [编辑器组件设计规范](EDITOR_COMPONENT_DESIGN.zh-CN.md) | — |
| 2D/3D 动画与粒子统一、数据迁移与实施阶段（方案） | [Animator 与粒子统一方案](ANIMATION_PARTICLE_UNIFICATION_PLAN.zh-CN.md) | — |
| 骨骼动作分段、连击、通知窗口与姿势插槽 | [动画蒙太奇使用与测试](ANIMATION_MONTAGE.zh-CN.md) · [原始评估与方案](ANIMATION_MONTAGE_PLAN.zh-CN.md) | — |
| 虚拟相机、Animator Blend Tree、Timeline 联动 | [六秒演出与使用说明](../Samples/Cinematics/README.zh-CN.md) · [技术与编辑器方案](CINEMATICS_PLAN.zh-CN.md) | — |
| 角色控制器、动画层、IK、姿势图与 Forward+、GTAO、SSR | [角色动画与高级 3D 渲染实施方案](CHARACTER_RENDERING_PLAN.zh-CN.md) · [夜间车站示例](../Samples/NightStation/README.zh-CN.md) · [RTX 5060 Laptop 双后端实测](../Samples/NightStation/VALIDATION.zh-CN.md) | — |
| RHI 分层、Vulkan 后端、运行与 GPU 回归 | [RHI 与 Vulkan](RHI_VULKAN.zh-CN.md) | — |
| P0 自动回归与交互缺口（历史） | — | [2026-09-30 验收](P0_ACCEPTANCE_2026-09-30.md) |
| HUD、字体、构建与 soak（历史） | [2026-10-01/02 验收](PRODUCTION_ACCEPTANCE.md) | — |

远端 CI、Vulkan 实机、桌面交互与 soak 的结果分别记录在[验收汇总](PROJECT_STATUS.zh-CN.md#验收记录)，不以任一通过项覆盖全部平台或性能要求。

## 玩法系统与验证

从[玩法回归](../README.zh-CN.md#玩法回归)构建独立包。[联合验证脚本](../Scripts/VerifyGameplaySamples.py)在临时工程中运行四个样例，输出 `result.json`。按功能查阅[实施与验证记录](INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md)，其中列出已实现的接口、实测数据和待验收项。

- [Ember Pass](../Samples/EmberPass/README.zh-CN.md) 演示动作输入、连招、敌人感知和 GPU 命中特效。
- [PathVillage](../Samples/PathVillage/README.zh-CN.md) 检查区域通道、房间加载和角色落点。
- [Beacon Valley](../Samples/BeaconValley/README.zh-CN.md) 区分只读地形巡检与编辑器植被写回。
- [Night Station](../Samples/NightStation/README.zh-CN.md) 演示步态检索与 Animator 联动。

Windows 的 `Run-Regressions.ps1` 调用 17 个原生回归程序。当前 Windows 构建通过 CTest 注册了 18 项测试，包含额外的 `PathVillageRegression`。本轮玩法验证选跑了其中 8 项。

## 当前主线

产品版本为 **1.1.0**。Windows 默认优先 Vulkan 1.2，不支持时自动回退 OpenGL 4.6；没有 OpenGL 4.6 的驱动回退到 OpenGL 4.5。`TC_RENDERER=auto` 与未设置相同；`vulkan` / `opengl` 则强制指定后端。新的桌面烘焙包包含两个后端的预编译 Shader，Player 可独立选择；旧单后端包需匹配原后端或重新烘焙。浏览器仍使用 WebGL2，主线已包含 .NET browser-wasm C# 宿主、Project 编辑与场景持久化。

Linux 初步支持于 `9a9a303a` 合入主线：Ubuntu 24.04 x86_64、X11/XWayland、OpenGL 4.5+、C#/.NET 10、OpenAL Soft 与 ELF 游戏导出。Linux 自动选择优先 Vulkan 1.2，不支持时回退 OpenGL；也可用 `TC_RENDERER=opengl` 强制 OpenGL。Vulkan 表面探测、完整 Editor 发行包和真实桌面/硬件验收仍有边界，见 [Linux 指南](LINUX.zh-CN.md)。发布 tag 的祖先关系和对象指向在本次合并中保持不变。

整理前主线 `b04d81d8` 的 2026-10-17 Windows Release 和 Managed Web CI 均已通过；Vulkan 实机记录为 2026-10-16，600 秒 soak 则保留其 P99 未达标结果。新旧源码基线、运行链接和待验证项见[项目状态](PROJECT_STATUS.zh-CN.md)。

## 最新桌面演示（2026-12-07）

[录制归档](portfolio/README.md)收录了 Windows x64 Release 版 Hub 和 Editor 的 9 段新版 GIF 和 4 段编辑器操作 GIF，并提供[录制元数据](portfolio/2026-12-07/capture.json)。

## 版本依据

产品和格式版本以 [Version.h](../TomCat/src/TomCat/Core/Version.h) 为准。
当前产品版本为 `1.1.0`，项目写入 v4、场景写入 v11、Prefab 写入 v1、TCPAK 写入 **v9**。项目、场景与 TCPAK 只接受当前格式，玩法资产各自定义兼容版本。
Native API 为 v1、Managed API 为 v7、Module ABI 为 v2、脚本清单为 v1。
TCPAK v6 引入 BootManifest，v7 在索引中增加逐条目 SHA-256 摘要，v8 增加原生模块发布载荷，**v9** 增加 2D/3D 物理项目配置（重力、固定步长与碰撞矩阵）及扩展 3D/音频运行参数。

## 验证入口

以下命令从仓库根目录按顺序执行，先按对应构建指南安装工具和依赖。不要在原生/脚本回归运行时并行重建 Managed 或覆盖测试程序的 DLL。

```powershell
# Windows：托管、17 个原生程序（含 OpenGL RHI、3D 渲染、Editor3D 与 Jolt 3D 物理）、应用/发布与自动化回归
powershell -ExecutionPolicy Bypass -File Scripts/Run-Regressions.ps1 -Configuration Release -Log

# 桌面默认选择、不可用设备回退、显式覆盖与窗口初始化
powershell -ExecutionPolicy Bypass -File Scripts/Run-BackendSelectionRegression.ps1

# Vulkan：真实 GPU、同步验证和 ImGui 多窗口；需要 Khronos validation layer
powershell -ExecutionPolicy Bypass -File Scripts/Run-RHIRegression.ps1 -Backend vulkan -Validation -MultiViewport

# Vulkan Editor 与真实 C# Player（使用上面已构建的 Release 产物）
$env:TC_RENDERER = 'vulkan'
$env:TC_VULKAN_VALIDATION = '1'
./Scripts/Run-AutomationRegression.ps1 -Configuration Release -SkipBuild
./Scripts/Run-CSharpPlayerSmoke.ps1 -Configuration Release -RequirePlayer
$env:TC_RENDERER = 'opengl'
Remove-Item Env:TC_VULKAN_VALIDATION

# Web：完整托管发布与真实浏览器生命周期冒烟
./Scripts/Build-WebManaged.ps1
npm ci --prefix Web/tests --ignore-scripts
node Web/tests/node_modules/playwright/cli.js install chromium
./Scripts/Run-WebBrowserSmoke.ps1

# 可选：5000 实体的 10 分钟帧耗时/内存验收（历史 P99 未达标，需目标机复测）
./Scripts/Run-ProductionSoak.ps1 -DurationSeconds 600
```

Linux 从仓库根目录执行，先按 [Linux 指南](LINUX.zh-CN.md#构建)安装 SDK 与系统依赖：

```bash
bash Scripts/Linux_Build.sh
# 单独的 Debug 构建目录，便于保留两种配置的产物
TC_BUILD_TYPE=Debug TC_BUILD_DIR="$PWD/build/linux/debug" bash Scripts/Linux_Build.sh
```

Linux 脚本包含 C# 构建、Player 模板生成和 23 项 CTest（含 3D 双后端、Hub/Editor 中文字形与窗口图标检查）；CI 使用 [.github/workflows/linux.yml](../.github/workflows/linux.yml)，产物下载和验收范围见 [Linux CI](LINUX.zh-CN.md#ci-与验收)。
Windows CI 使用 [.github/workflows/regressions.yml](../.github/workflows/regressions.yml)。
若使用本机 Edge，可设置 `$env:TOMCAT_BROWSER_CHANNEL = 'msedge'`，无需下载测试 Chromium；仍需安装 `Web/tests` 的 Playwright 依赖。
Web 协议回归不验证浏览器绘制、中文输入法或真实手柄，需另做浏览器验收；Player 存档持久化由 `Web/tests/web-persistence.cjs` 在真实浏览器 IndexedDB 上验证。
演示文档中的日期、截图、Hash 与验收结果属于当时的记录，不能作为后续提交的测试结果。

## 文档维护

新增项目文档应提供完整中文正文；已有英文版时使用同目录 `README.zh-CN.md` 并添加双向语言链接。
已有纯中文文档沿用原路径。更改格式版本、CLI 参数或平台范围时，同步更新两种语言及本索引。
API 名称、字段大小写、命令参数和路径保持源码原文。

维护记录时同步以下职责：README 保留产品概览和入口；专题指南维护当前用法与限制；项目状态汇总实现、验证和待办；项目演进解释功能更新和 Git 关系。原始方案不继续充当当前待办，历史验收不改日期冒充复测。本地日志应注明是否纳入 Git，CI 应链接具体运行和 SHA。
