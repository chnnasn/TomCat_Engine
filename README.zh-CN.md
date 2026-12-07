# TomCat Engine

一款面向 **2D 游戏开发的 C++20 开源引擎**，包含可视化编辑器、项目中心与独立游戏运行时。

TomCat 将场景搭建、资源管理、C# 游戏逻辑和 Box2D 物理集成在同一个开发环境中。
引擎库提供渲染、ECS 场景模型与运行时系统，Editor 提供对应的可视化编辑工具，
Player 则负责脱离编辑器运行打包后的游戏。

**C++20 · OpenGL / Vulkan · ImGui · Box2D · .NET 10 · Windows / Linux x64 · MIT**

**语言**：[English](README.md) | 简体中文

制作新游戏可复制 [TomCat 游戏项目模板](Templates/GameProject/README.md)，其中包含起始场景、共享设置和 Git 规则。

## Linux 支持

Linux x86_64 初步支持已于 **2026-10-22** 通过 [9a9a303a](https://github.com/chnnasn/TomCat_Engine/commit/9a9a303a56893d50eb02a6280603324a6741f9cc) 合入 `main`，包含 Editor、Hub、Player、CLI 的 CMake 构建、C#/.NET 10、OpenAL Soft 音频与原生游戏导出。当前目标为 Ubuntu 24.04、X11/XWayland 和 OpenGL 4.5+。构建方法、CI 证据和桌面验收边界见 [Linux 使用说明](docs/LINUX.zh-CN.md)。

## 当前分支的作用

**main — 功能集成主线**

`main` 集成 Windows 桌面开发、Linux 初步支持和实验性 Web 目标。当前发布标签是 `v0.7.0`，`v0.6.0` 仍是 2026-10-03 的固定快照。

分支定位核对于 **2026-11-13**。构建工具链、托管 Web、Vulkan、Linux 支持和静态 3D 已集成到 `main`。下表列出保留的开发分支，专项能力的集成状态见[项目状态](docs/PROJECT_STATUS.zh-CN.md)。

| 分支 | 作用 |
| --- | --- |
| [main](https://github.com/chnnasn/TomCat_Engine/tree/main) | 桌面主线与功能集成基线 |
| [dev_linux](https://github.com/chnnasn/TomCat_Engine/tree/dev_linux) | 初步 Linux 移植已合入 `main`；分支保留原开发历史 |
| [dev_butter](https://github.com/chnnasn/TomCat_Engine/tree/dev_butter) | Butter 2D 物理后端集成 |
| [dev_ekit](https://github.com/chnnasn/TomCat_Engine/tree/dev_ekit) | ekit ECS 迁移与场景遍历优化 |
| [dev_opengl3D](https://github.com/chnnasn/TomCat_Engine/tree/dev_opengl3D) | 静态 3D 来源分支，已适配 RHI 并集成主线 |

**分支维护。** 专项分支定期核对与 `main` 的差异，将可独立验证的功能合入主线。停止维护的分支先建立可恢复的归档引用，再移除开发分支。下次分支核对：**2026-12-21**。

记录于 **2026-10-22** 对照源码、Git 历史和远端 CI 整理，并于 **2026-11-28** 发布 **0.7.0**。当前产品版本为 **0.7.0**。
[项目状态与验收](docs/PROJECT_STATUS.zh-CN.md)汇总当前交付和待验证项；[项目演进](docs/PROJECT_HISTORY.zh-CN.md)说明功能更新、Git 主线与发布标签的关系。全部指南见[文档索引](docs/README.md)。

---

## 项目组成

| 模块 | 职责 |
| --- | --- |
| **Engine 引擎库** | 提供渲染、ECS 场景、资源、物理、输入、音频与 UI 系统的 C++ 库 |
| **Editor 编辑器** | 可视化搭建场景、编辑组件、浏览资源与运行预览 |
| **Hub 项目中心** | 管理项目模板、项目列表与 Editor 版本 |
| **Managed 脚本层** | 提供 C# 游戏开发 API、脚本编译与运行时托管 |
| **Player 游戏运行时** | 加载打包资源，使用随包附带的 .NET Runtime 独立运行游戏 |
| **Web 实验目标** | 基于 Emscripten/WebGL2 的 Player 与复用原生 ImGui 面板的编辑器，由浏览器宿主负责持久化 |

## 功能展示

以下为 **2026-09-20** 在源码提交 `8393eeb` 对应 Windows Release Hub / Editor 中的实机录屏。
[录制说明、Hash 与剪辑清单](docs/portfolio/README.md)保留完整来源，并将本次画面与
2026-09-15 的历史创作演示分开记录。

### Hub 与场景模板

Hub 保留独立的原有布局，使用猫耳立方体应用图标和区分 2D / 3D 的场景模板图标。
本段展示模板选择；录制环境未识别到 Editor 安装，因此没有演示成功创建项目或从 Hub 启动 Editor。

![Hub 选择 2D 与 3D 场景模板](docs/portfolio/2026-09-20/01-hub-templates.gif)

### Project 资源与 Inspector

选择 Project 资源后，主 Inspector 显示对应类型的信息。录屏依次查看实体组件、Scene 资源、
包内图片的导入设置与预览。图片在单列列表中也显示真实缩略图，Packages 资源只读；
Inspector 锁定位于标签栏最右侧，编辑器继续使用 Packages 内原有的整套图标。

![实体、场景资源与图片导入检查器](docs/portfolio/2026-09-20/02-asset-inspector.gif)

### Console 搜索与详情

Console 将严重级别计数、重复折叠和文本搜索放在工具栏中，日志使用双行列表与独立详情区。
录屏搜索 `TCSP1000`，从真实脚本编译日志中筛出编译成功消息并查看详情。

![Console 搜索与选中日志详情](docs/portfolio/2026-09-20/03-console-search.gif)

### 可视化性能分析

Profiler 提供 CPU Usage、GPU Usage、Rendering、Memory 模块，以及选帧和 Hierarchy / Timeline 详情。
录屏展示编辑模式采样、停止采样、选帧、时间线和模块菜单。录制时 OBS 同时运行，画面数值不作为性能基准。

![Profiler 采集、选帧与时间线](docs/portfolio/2026-09-20/04-profiler.gif)

### 实时物理与播放控制

Play 在编辑场景的副本中运行固定步 Box2D 物理。矩形下落并停在地板上，Pause / Step 用于检查运行状态，
Stop 恢复原有位置和旋转。物理片段保持原速。

![Box2D 下落与 Play、Pause、Step、Stop](docs/portfolio/2026-09-20/05-play-controls.gif)

可打开 [PhysicsPlayground](Samples/PhysicsPlayground/README.md) 复现。
静态截图：[Hub](docs/portfolio/2026-09-20/hub-templates.png)、
[资源 Inspector](docs/portfolio/2026-09-20/editor-assets.png)、
[Profiler 时间线](docs/portfolio/2026-09-20/profiler-timeline.png)。

## 特性

- **2D 渲染**：共用 RHI 的 OpenGL/Vulkan 后端批渲染 Sprite、线条和圆形，支持相机、基于 Framebuffer 的 Scene/Game 视图、实体拾取、颜色后处理与 GPU 计时，以及带 Rect/Pivot/PPU/Border 语义的稳定 Sprite Atlas 子资源、确定性 Sprite 排序、动画 Clip 与参数驱动的 Animator 状态机
- **场景系统**：ECS 实体、父子层级、稳定 UUID、严格 YAML 场景序列化、有序 Build Settings、异步读取/激活控制、共享运行世界的叠加场景、持久根对象与显式卸载
- **资产身份工作流**：稳定 `AssetHandle` 引用、`.tcmeta` schema-v2 Sidecar、ImporterRegistry、SHA-256 ArtifactKey、派生数据缓存、依赖跟踪，以及支持去抖内容监控、反向依赖重导和主线程发布的后台 ImportCoordinator
- **2D 物理**：固定 60 Hz Box2D 运行时、显式/隐式静态刚体、Box/Circle 碰撞体、Trigger、过滤、Raycast/AABB 查询、力、冲量和 `DistanceJoint2D`
- **物理编辑体验**：Scene 视图碰撞轮廓、碰撞体句柄、项目 Tag/Layer 与 Physics 2D 碰撞矩阵、合并的 Play/Stop 按钮与 Pause/Step 控制，以及延迟派发的 C# Collision/Trigger 回调
- **C# 脚本**：.NET 10 项目编译、Inspector 序列化字段、可回收 Play Domain、`MonoBehaviour` 生命周期、作用域任务/协程、Entity/Transform/Input/Physics/Scene API、结构化诊断、portable PDB、last-good 程序集、Cooked 托管负载，以及纯托管 NuGet 包、项目引用、传递依赖和本地 DLL 的封装；详见[托管脚本](Managed/README.zh-CN.md)和 [C# 依赖指南](docs/CSHARP_DEPENDENCIES.md)
- **Prefab**：LocalID 实体子树和引用重映射、编辑器关联更新、Override、Apply/Revert、嵌套和变体；运行时 C# `Instantiate` 保持快照语义，详见 [Prefab 工作流](docs/PREFAB_WORKFLOW.zh-CN.md)
- **输入**：Action Map、键盘/鼠标/手柄绑定、输入上下文与运行时重绑定
- **运行时文字与 UI**：TTF/OTF/TTC 字体、确定性按需字形图集、严格 UTF-8、显式主字体/CJK/Emoji 回退链与最终替代字形、世界空间文字，以及具备 DPI 感知布局、裁剪、射线目标、导航和逐次交互 Gameplay 输入消费的 Canvas/RectTransform/Image/Text/Button/EventSystem/LayoutGroup 组件
- **音频**：WAV、OGG/Vorbis 和 MP3 导入、内存 Clip、有界 PCM WAV 流式播放、2D 空间音频、AudioSource/AudioListener、Null、Windows XAudio2 与 Linux OpenAL Soft 后端、设备丢失降级，以及 Master/Music/SFX Bus
- **编辑器**：可停靠的 Scene / Game / Hierarchy / Inspector / Project / Console / Profiler 面板、布局持久化、标签栏右键 Maximize / Close Tab / Add Tab、不可折叠的窗口标题、Hierarchy 场景可见性、带导入 Apply/Revert 的资源 Inspector、真实图片缩略图、原有 Packages 图标、可搜索诊断、Undo/Redo、自动保存/恢复、项目锁与用户设置
- **独立 Player**：按 Handle 寻址且无作者路径的 `.tcpak` v8，包含逐条目 SHA-256（Player 只读取 v8）、与 Editor 分离的运行程序、版本化 PlayerSettings/BootManifest、固定 Hash 白名单 win-x64 / linux-x64 Player Template 与私有 .NET Runtime
- **Hub 项目管理器**：项目创建与发现、基于产品身份扫描 Editor 安装、版本选择、按准确可执行文件路径启动和用户级最近项目状态
- **UI 控件与本地化**：新增滑条、滚动视图、单行 Unicode 输入框、层级主题和游戏语言表回退；支持 OS 输入法提交文字，完整组合态仍有边界，详见 [UI 控件](docs/RUNTIME_UI_PRODUCT.zh-CN.md)
- **性能分析**：可视化 CPU 时间线、异步 GPU 帧计时、绘制统计、进程内存和资源分配估算；提供 [Profiler 与 C# 断点流程](docs/DEBUGGING_AND_PROFILING.md)
- **回归测试**：统一 Release 入口覆盖托管 ABI/生命周期、含 OpenGL RHI 的 15 个原生回归程序、应用构建、Player 模板、C# Player 启动、CoinRunner、模块发布与 Editor 自动化；Vulkan 验证层/多窗口和 Web 浏览器测试有独立入口

## 当前范围

- 开发平台：**Windows x64**，以及以 Ubuntu 24.04 为目标的 **Linux x86_64 初步支持**；Linux 桌面交互与真实设备仍需验收。
- Windows 渲染后端：默认优先 **Vulkan 1.2**，不支持时自动回退 **OpenGL 4.6**（不可用时再尝试 OpenGL 4.5）；配置和限制见 [RHI 与 Vulkan](docs/RHI_VULKAN.zh-CN.md)。
- 实验性浏览器目标需要 **WebGL2 + SharedArrayBuffer/Workers**，详见 [Web 构建与限制](Web/README.zh-CN.md)。托管 C# 通过 .NET browser-wasm 宿主运行；常驻音频通过 WebAudio 输出，流式音频、自定义 Cooked SPIR-V Shader 和多重采样 Framebuffer 尚不支持。浏览器自动播放策略仍可能要求用户先点击或按键；音频信号回归不等于物理扬声器验收。
- 当前引擎主范围：**2D**
- 静态 3D 渲染支持六种图元、OBJ/FBX/glTF/GLB 模型、灯光、方向光阴影、HDR 天空和金属度/粗糙度 PBR，使用 OpenGL/Vulkan 共用 RHI，见 [3D 使用说明](docs/OPENGL_3D.zh-CN.md)。
- 从源码构建 TomCat 本身需要 **.NET 10 SDK**；Windows 打包 Editor 自带固定私有 SDK。Linux 源码构建通过 `DOTNET_ROOT_X64`、`DOTNET_ROOT` 或 PATH 查找 SDK。
- 导出的 Player 携带私有 .NET Runtime，无需全局 .NET SDK。Windows 导出包含所需 C++ 运行库；Linux 导出为 ELF 程序，仍依赖兼容的系统图形、音频和运行库。
- Linux 在 X11/XWayland 下支持 **Vulkan 1.2** 和 **OpenGL 4.5+**。Wayland 原生后端和完整 Editor 发行包仍待完成，见 [Linux 范围](docs/LINUX.zh-CN.md#边界)。
- 仍不支持原生托管依赖和 NuGet 内容资产，不能视为兼容所有 NuGet 包；C# 采用外部 IDE 附加调试，停止 Play 后重新编译并更新脚本，不提供 Play Mode 热替换。场景恢复、激活和上传已有协作式分帧预算；Windows 输入框已有 IME 预编辑和候选窗定位，详见 [P1 能力与边界](docs/P1_PRODUCTION.md)

[录制档案](docs/portfolio/README.md)分别记录各次桌面演示的实际覆盖与限制。
整理前主线 `b04d81d8` 的 **2026-10-17** Windows Release 与 Managed Web CI 均通过，见[验收记录及运行链接](docs/PROJECT_STATUS.zh-CN.md#验收记录)。Vulkan 实机验证保留在 **2026-10-16** 的[集成记录](docs/RHI_VULKAN.zh-CN.md#主线集成2026-10-16)中。上面展示的仍是 2026-09-20 原始录屏；记录整理没有重跑实机验收或重新录制。

## 构建

以下为 Windows 构建流程。Linux 请先按 [Linux 指南](docs/LINUX.zh-CN.md)安装依赖，再从 `main` 工作区运行 `bash Scripts/Linux_Build.sh`；脚本构建原生与托管程序、生成 Player 模板并运行 CTest。

### 依赖

- Windows x64；需要支持 Vulkan 1.2 的显卡与驱动，或支持 OpenGL 4.5+ 以使用回退后端（优先 4.6）；完整原生回归套件显式使用 OpenGL
- Visual Studio 2022+
- .NET 10 SDK（Editor 编译项目 C# 脚本必需）
- Python 3 与 `pip`（供 Setup 辅助脚本使用）
- premake5（Setup 脚本自动下载）

> 两种渲染后端使用 `vendor/VulkanSDK` 子模块（VulkanSDK-Windows）提供的 ShaderC 和 SPIRV-Cross。自动选择会安全探测 Vulkan loader 和驱动，无窗口工具也使用该策略；缺少 Vulkan 运行环境时回退 OpenGL。启用 Vulkan 验证还需要 Khronos validation layer。

### 步骤

1. 克隆仓库（含子模块：git clone --recurse-submodules ...）
2. 首次运行前执行 `Scripts\Setup.bat`，准备 Premake 与 Setup 依赖
3. 运行 Scripts\Win_GenProjects.bat 生成 VS 工程
4. 根据需要打开 `Editor\Editor.sln`、`Builder\Builder.sln`、`Player\Player.sln` 或 `Tests\Tests.sln`，并以 Release x64 编译目标

CLI 工程需要单独生成，见 [TomCatCLI 中文指南](Tools/TomCatCLI/README.zh-CN.md)。
Web 使用独立的 [CMake/Emscripten 构建流程](Web/README.zh-CN.md)。

Release x64 源码构建的实际入口：

| 程序 | 相对仓库根目录的路径 |
| --- | --- |
| Editor | `Editor/bin/Release-windows-x86_64/TomCatInut/TomCatInut.exe` |
| Hub | `Builder/bin/Release-windows-x86_64/Manager/Manager.exe` |
| 无界面 CLI | `Tools/bin/Release-windows-x86_64/TomCatCLI/TomCatCLI.exe` |

打包后的 Editor 名为 `TomCat.exe`；重新编译源码不会自动替换已经打包或另行安装的程序。
创建或启动项目前，在 Hub 设置中将 Editor 搜索目录指向需要使用的安装位置。

### 选择渲染后端与测试

桌面 Editor、Hub、CLI 与 Player 默认优先 Vulkan。`TC_RENDERER` 未设置或为 `auto` 时自动选择；设为 `vulkan` 或 `opengl` 时强制使用对应后端，强制 Vulkan 不支持时明确报错。需在启动进程前设置：

```powershell
$env:TC_RENDERER = 'auto' # 可选；支持时使用 Vulkan，否则回退 OpenGL
& ./Editor/bin/Release-windows-x86_64/TomCatInut/TomCatInut.exe
```

新的桌面烘焙/构建产物包含两个后端的预编译 Shader，Player 可按运行机器能力选择 Vulkan 或回退 OpenGL。旧单后端包需使用原后端，或重新烘焙；Web 继续使用 WebGL2。Vulkan 当前只支持单采样 Framebuffer，其他能力和限制见 [RHI 与 Vulkan](docs/RHI_VULKAN.zh-CN.md)。
发布前需执行 `Scripts/Build-PlayerTemplate.ps1 -Build` 重建 Player Template；新 Shader bundle 要求模板格式 2。

由 `Scripts\Setup.bat` 准备 Premake 后，按顺序执行：

```powershell
# 完整套件显式使用 OpenGL，兼容 CI 软件驱动：
powershell -ExecutionPolicy Bypass -File Scripts/Run-Regressions.ps1 -Configuration Release -Log
# 验证默认选择、自动回退、显式覆盖与实际初始化：
powershell -ExecutionPolicy Bypass -File Scripts/Run-BackendSelectionRegression.ps1
# 需要 Vulkan 显卡/驱动与 Khronos validation layer：
powershell -ExecutionPolicy Bypass -File Scripts/Run-RHIRegression.ps1 -Backend vulkan -Validation -MultiViewport
# 先构建当前测试/CLI，再刷新冒烟测试使用的 Player Template：
./Scripts/Build-PlayerTemplate.ps1 -Configuration Release -Build -Destination ./Tests/bin/Release-windows-x86_64/PlayerTemplateRegression
./Scripts/Run-CSharpPlayerSmoke.ps1 -Configuration Release -RequirePlayer -Graphics
```

完整 Release 套件已包含 OpenGL RHI 与 Editor 自动化。[文档索引](docs/README.md#验证入口)列出 Vulkan Editor/Player、Web 构建/浏览器与可选长时间测试入口。构建与测试应串行运行，避免 Managed 重建替换脚本编译测试正在使用的程序集。
Player 冒烟的 `-Graphics` 模式会打开真实图形窗口，对同一包验证默认选择和 Vulkan 不可用时的 OpenGL 回退，并检查后端日志及脚本完成退出码 73；不加该参数时默认无窗口。

## 目录结构

```
TomCat/            引擎核心库（渲染、ECS、物理、ImGui 集成）
Editor/TomCatInut/ Editor 应用
Player/            独立 Windows/Linux x64 游戏运行时
Managed/           .NET 10 运行时 API、源码生成器、Host 与回归
Builder/Manager/   Hub（项目中心）
Tests/             引擎回归测试工程
Scripts/           构建与打包脚本
Tools/TomCatCLI/    无界面 Cook 与原生 Player 构建命令
Web/               实验性浏览器目标、字体与 WASM 协议回归
Samples/           可复现示例项目
docs/              文档索引与实机演示素材
vendor/            premake 与第三方依赖
```

## Editor 与 Hub 打包

[v0.7.0 Release](https://github.com/chnnasn/TomCat_Engine/releases/tag/v0.7.0) 已提供 Editor 和 Hub 二进制。此前打包版 Editor 构建 PhysicsPlayground 的自检失败（TCSP0015）；后续发布流程不再因该自检阻止上传。上传成功不代表底层问题已修复，详见[状态与验收](docs/PROJECT_STATUS.zh-CN.md#验收记录)。

- 本地打包：Scripts\Package-Editor.ps1 / Scripts\Package-Hub.ps1
- Push 与 Pull Request 会自动运行统一 Release 回归；打包 Workflow 仍可选择发布 Editor / Hub / 两者
- 官方 Editor 下载物是经 EVB 压缩的单个 `TomCat.exe`。Editor 资源保留在虚拟 `Packages` 树中；内嵌清单、Managed 工具链、无界面 CLI 和 win-x64 Player Template 只在 Editor 运行时需要时释放，并在校验后原子缓存到 `%LOCALAPPDATA%\TomCat\Editor\Runtime` 供后续复用
- 打包后的无界面构建通过 `TomCat.exe --cli cook ...` 或 `TomCat.exe --cli build ...` 调用；包装器校验同一份内嵌运行时，并返回缓存中 `TomCatCLI.exe` 的退出码
- UserSettings、布局、日志、项目源码与作者态 JSON 均位于可执行文件及不可变运行时缓存之外
- Editor 的 **Build** / **Build And Run** 会把已启用 Build Settings 场景 Cook 为 `Game.tcpak`，在 staging 中复制严格 Player Template，校验全部 SHA-256 与兼容版本后原子发布

## 当前状态与 Roadmap

### 已完成的 2D 物理里程碑

- [x] 固定步长 Play / Pause / Step / Stop 状态模型与合并的 Play/Stop 工具栏按钮（不设置独立 Simulate 状态）
- [x] 仅 Scene 视图显示 Box/Circle 碰撞轮廓，并支持 Edit Collider 句柄
- [x] CircleCollider2D、隐式静态刚体、Trigger、每 Fixture/项目 Layer 两级碰撞过滤、查询、运动 API 和 DistanceJoint2D
- [x] 延迟派发的引擎监听器/C# Collision 与 Trigger 回调
- [x] 项目级 Tag、16 个稳定 Layer 和对称 Physics 2D 碰撞矩阵设置
- [x] Scene writer v11、reader v11、注册表组件持久化与 Cooked Package v8 物理往返
- [x] 物理回归测试套件（`Scripts\Run-PhysicsRegression.ps1`）

### 已完成的 C#、Player、Scene 与 Prefab V1

- [x] 托管运行时、源码生成器、Inspector 字段、last-good 编译、确定性生命周期/物理回调、异常隔离与可回收 Play Domain
- [x] 独立 win-x64 Player、私有 .NET Runtime、严格版本/Hash Player Template、Build / Build And Run 与 Player 子进程冒烟测试
- [x] 共享 `ProjectSettings/BuildSettings.json`、`.tcpak` v8 有序场景与 Player 只读取 v8、帧末安全点同步 SceneManager 切换及 C# SceneManager API
- [x] 使用稳定 LocalID 的快照 Prefab V1、Hierarchy/Joint/C# Entity 重映射、新 AttachmentID、延迟 C# 创建、Editor 创建/拖入操作与 Cook 依赖遍历
- [x] 版本化 `PlayerSettings.json` 提供产品/图标/显示/目录配置，嵌入 TCPAK v6 引入、v7/v8 延续的 BootManifest
- [x] 关联/嵌套 Prefab、Override/Variant，异步读取、叠加场景、持久根对象和卸载（范围见各功能文档）
- [x] [完整游戏验证样例 CoinRunner](Samples/CoinRunner/README.md)：制作、脚本、物理触发、计分、存档持久化、损坏恢复、打包与无头 Player 冒烟（`Scripts\Run-CoinRunnerSmoke.ps1`）；编辑器视觉、操作与 IDE 断点需独立实机验收
- [x] 通用游戏存档系统：带校验和的版本化槽位文件、原子写入、备份轮换与损坏自动恢复；Play 模式与 Player 中可用的托管 `SaveData`/`SaveDocument` API

### 资产管线与 2D 内容生产

- [x] ImporterRegistry、SHA-256 ArtifactKey、派生数据缓存、`.tcmeta` schema v2 与依赖图
- [x] 后台 ImportCoordinator：内容 Hash 校验、去抖/合并、变更资产与传递反向依赖重导，以及主线程 Registry/资源发布
- [x] 纹理导入 sRGB 设置、Mipmap 生成与 RGBA8 / BC3 产物
- [x] BC1/BC3/BC5、ASTC 4×4 LDR、ETC2 RGBA8 产物、mip 链和 CPU 回退；移动 Player 是独立工作
- [x] 带列表式切片编辑器、Rect/Pivot/Pixels Per Unit/Border 元数据的稳定 Sprite Atlas 子资源，以及自包含的 Cook/Player 载荷
- [x] 确定性 Sprite 排序、动画 Clip，以及支持 Bool/Int/Float/Trigger 参数、AnyState 和 Exit Time 的 Animator 状态/过渡
- [x] TTF/OTF/TTC Font 导入、主字体/Fallback/Emoji 运行时字形链与世界空间 Text，以及支持 Anchor、Pivot、布局、裁剪、射线目标、DPI 缩放、鼠标/键盘/手柄控制和逐次交互 Gameplay 输入消费的 Canvas/RectTransform/Image/Text/Button/EventSystem/LayoutGroup UI
- [x] 自动透明区域/网格 Atlas Slicing、确定性 Atlas Packing、打包 TGA 导出与可视化 Animator Graph 编辑器
- [x] 稀疏 Tilemap2D 编辑、确定性固定步 ParticleSystem2D 模拟，以及作用于 Sprite、Tile 和粒子的全局/点状 2D 光照

### 引擎系统与工具链

- [x] Input Actions、键盘/鼠标/手柄绑定、输入上下文和重绑定
- [x] WAV 播放与有界 PCM 流式播放
- [x] Windows XAudio2、Linux OpenAL Soft 和设备不可用时的 Null 降级
- [x] 使用内置解码器导入 OGG/Vorbis 与 MP3，转为 PCM WAV 产物；支持自定义无环增益音频总线图（不含 DSP 效果）

Authoring 播放读取验证后的 DDC 产物，Cooked Player 读取验证后的 TCPAK 区间。Vorbis 与 MP3 在导入时解码，当前流式播放读取 PCM，而非运行时压缩音频。

- [x] Undo/Redo、自动保存/恢复与项目锁
- [x] Editor Console：严重级别计数/过滤、重复日志折叠、Play 时清空与结构化脚本/运行时诊断
- [x] Editor Profiler：CPU 层级/时间线、异步 GPU 计时、绘制计数、内存/资源基线与 CPU Trace 导出
- [ ] GPU 逐次绘制分解与托管堆对象/引用分析
- [x] 在 Push/PR CI 中运行托管、原生与 Player Release 回归
- [x] 组件注册/反射、Opaque Missing Component 保留与 SCB/ComponentApiV1 Bridge


- [x] RHI 默认优先 Vulkan，不支持时回退 OpenGL，覆盖 DPI 字体重建、颜色后处理、压缩纹理回退、GPU 计时与跨后端自动化截图
- [x] 实验性 WebGL2 Editor/Player，支持托管 C# 生命周期、Project 编辑、场景持久化与工作区布局保存，详见 [Web 范围](Web/README.zh-CN.md)
- [x] Vulkan 多帧在途呈现与可复用映射上传页，覆盖绘制快照和纹理 staging
- [x] Linux x86_64 初步移植：CMake、C# 宿主、OpenAL Soft、原生导出与 Debug/Release CI；已验证范围见 [Linux 指南](docs/LINUX.zh-CN.md)
- [ ] 更多平台、桌面后端与进一步的 Vulkan 同步/传输优化

### 3D 范围

- [x] 静态模型导入、六种内置图元、灯光、PBR、方向光阴影和 HDR 环境渲染，使用 OpenGL/Vulkan 共用 RHI
- [x] Scene/Game 编辑与拾取、组件脚本、Prefab 和 Player 集成
- [ ] 骨骼动画、3D 物理和高级材质编辑

## 格式策略

格式策略：只支持当前格式，拒绝旧版和未来版本；已移除项目、场景、组件迁移及 CLI `--migrate`。原生模块 SDK 与损坏恢复继续保留。[Version.h](TomCat/src/TomCat/Core/Version.h) 定义产品 0.7.0、Project v4、Scene v11、Prefab v1、TCPAK v8、Native API v1、Managed API v6 与 Module ABI v2，详见[项目系统](PROJECT_SYSTEM.md)。

## AI 自动化

按需启用的[原生自动化服务](docs/Automation.md)提供 72 项结构化操作，覆盖项目创建、场景与资产编辑、C# 编译、隔离的运行时输入测试、帧缓冲截图和 Player 构建。[工具目录](docs/AutomationTools.json)描述协议。运行 `Scripts/Run-AutomationRegression.ps1` 可验证完整流程，支持通过 `TC_RENDERER` 选择任一桌面后端。

## 相关项目

- [Ekit](https://github.com/chnnasn/ekit)：自研、面向调用者友好的 header-only ECS 库
- [VulkanSDK-Windows](https://github.com/chnnasn/VulkanSDK-Windows)：预编译 Vulkan SDK 子集（子模块集成，免环境变量）

## 许可证

[MIT](LICENSE) © 2026 chnnasn
