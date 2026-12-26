# TomCat Engine

TomCat 是一款用 C++20 开发的开源 2D / 3D 游戏引擎。用 Hub 创建工程，在 Editor 里编辑场景、动画与玩法资产，用 C# 编写游戏逻辑，再将游戏导出为带私有 .NET 运行时的独立 Player。

[English](README.md) · **简体中文**　|　[构建](#构建) · [功能展示](#功能展示) · [脚本 API](Managed/README.zh-CN.md) · [命令行打包](Tools/TomCatCLI/README.zh-CN.md) · [文档索引](docs/README.md)

**C++20 · .NET 10 · OpenGL / Vulkan · ImGui · Box2D · Jolt Physics · MIT**

## 从这里开始

| 目标 | 入口 |
| --- | --- |
| 制作第一个游戏 | 复制[起始工程](Templates/GameProject/README.md)，在 Hub 打开 `Project.tcproj`，进入 Play 模式 |
| 从源码运行编辑器 | 按 [Windows 构建步骤](#构建)编译 `TomCatInut`，或阅读 [Linux 指南](docs/LINUX.zh-CN.md) |
| 修改角色输入和战斗 | 从 [Ember Pass](Samples/EmberPass/README.zh-CN.md) 的动作绑定、连招窗口和命中特效开始 |
| 验证独立包 | 运行[玩法回归](#玩法回归)，对照[实施与验收记录](docs/INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md)检查结果 |

## 当前分支的作用

`main` 汇集桌面引擎、编辑器、Hub、Player 和实验性 [Web 目标](Web/README.zh-CN.md)。[版本定义](TomCat/src/TomCat/Core/Version.h)中的产品版本为 **1.0.0**。本页说明当前源码，使用已发布二进制时请核对[对应标签](https://github.com/chnnasn/TomCat_Engine/releases/tag/v1.0.0)及配套 Player 模板。

[项目状态](docs/PROJECT_STATUS.zh-CN.md)记录平台支持和验收范围，[项目演进](docs/PROJECT_HISTORY.zh-CN.md)保留分支合并与发布历史。

## Linux 支持

Linux x86_64 初步支持以 Ubuntu 24.04、X11 / XWayland 为目标，可构建 Editor、Hub、Player 和 CLI，使用 .NET 10、OpenAL Soft 和原生 ELF 导出。详见 [Linux 构建与实机验收边界](docs/LINUX.zh-CN.md)。

## 项目组成

| 模块 | 职责 |
| --- | --- |
| **Engine 引擎库** | 提供渲染、ECS 场景、资源、物理、输入、音频与 UI 系统的 C++ 库 |
| **Editor 编辑器** | 可视化搭建场景、编辑组件、浏览资源与运行预览 |
| **Hub 项目中心** | 管理项目模板、项目列表与 Editor 版本 |
| **Managed 脚本层** | 提供 C# 游戏开发 API、脚本编译与运行时托管 |
| **Player 游戏运行时** | 加载打包资源，使用随包附带的 .NET Runtime 独立运行游戏 |
| **Web 实验目标** | 基于 Emscripten/WebGL2 的 Player 与复用原生 ImGui 面板的编辑器，由浏览器宿主负责持久化 |

## 玩法系统与样例

| 样例 | 在工程中尝试 | 独立包验收 |
| --- | --- | --- |
| [Ember Pass](Samples/EmberPass/README.zh-CN.md) | 修改 [PlayerControls.tcinput](Samples/EmberPass/PlayerControls.tcinput) 和 [Hit.tcvfx](Samples/EmberPass/Hit.tcvfx)，观察守卫感知、音频事件与双分支火花 | 250 ms 输入缓冲、改键重启、菜单隔离、锁定和战斗回放 |
| [PathVillage](Samples/PathVillage/README.zh-CN.md) | 在 [Village.tcnav](Samples/PathVillage/Assets/Data/Village.tcnav) 中配置区域通道，结合 Recast / Detour 控制角色 | 按需加载房间、开门、检查落点、穿越并卸载旧房间 |
| [Beacon Valley](Samples/BeaconValley/README.zh-CN.md) | 用 `--single-terrain --pcg` 生成地形与规则，预览植被并写回场景 | 两轮 49 格巡检对比候选点数量与签名 |
| [Night Station](Samples/NightStation/README.zh-CN.md) | 按 M 切换步态检索，检查 [Gait.tcmotiondb](Samples/NightStation/Assets/Gait.tcmotiondb) 如何驱动混合树 | 检查站立、行走、跑步的片段选择顺序 |

### 资产与运行时

- **输入**　双击 `.tcinput` 编辑默认绑定。Player Input 关联资产和玩家槽，生成的 C# 包装类按动作读取输入。玩家改键单独保存。`PlayerInputManager` 管理手柄独占、热加入和重连。旧版 `Input.GetKey()` 仍然可用。
- **导航与 AI**　`.tcnav` 定义区域图与局部寻路参数。`RegionAgent` 提供移动目标，角色控制器执行移动。守卫用感知记忆、独立黑板和 `.tcbt` 行为树选择任务。
- **事件与特效**　命中事件可触发 `.tcaudiobank` 和 `.tcvfx`。VFX Graph 支持分支、参数编辑、单步预览与撤销。桌面计算着色器筛选存活粒子并写入间接绘制命令。Ember Pass 也提供 CPU 回退。
- **世界与动画**　`.tcpcg` 按种子和地形生成植被，保护手工修改的实例组。写回后保存场景会增量重建 HLOD。`.tcmotiondb` 通过速度和轨迹特征选择动作。
- **诊断**　Input Debugger 查看配对、动作和输入回放。Physics Capture 记录物理步，使用 `.tcphyscap` 检查历史状态。

[输入方案](docs/INPUT_SYSTEM_PLAN.zh-CN.md)和[玩法方案](docs/GAMEPLAY_SYSTEMS_PLAN.zh-CN.md)描述设计目标。可用接口、限制和验证步骤见[实施记录](docs/INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md)。

### 其他示例

| 方向 | 从哪里开始 |
| --- | --- |
| 2D 游戏与物理 | [CoinRunner](Samples/CoinRunner/README.zh-CN.md) · [PhysicsPlayground](Samples/PhysicsPlayground/README.md) |
| 3D 入门与材质 | [基础图元](Samples/Primitives3D/README.md) · [PBR 光照](Samples/PBRLighting/README.md) · [模型导入与渲染](Samples/ModelImportAndRendering/README.zh-CN.md) |
| 动画、相机与音效 | [Production3D](Samples/Production3D/README.zh-CN.md) · [Six Second Sprint](Samples/Cinematics/README.zh-CN.md) |
| 地形编辑与流式加载 | [LargeWorld 的 7×7 分区和体素笔刷](Samples/LargeWorld/README.zh-CN.md) |

## 功能展示

### Hub 项目模板

从项目列表进入新建项目页，指针依次选择 2D 和 3D 模板。

![Hub 项目模板](docs/portfolio/2026-12-07/01-hub-templates.gif)

### 2D 物理模拟

演示 2D 刚体在重力作用下运动、与平台碰撞并静止。

![2D 物理模拟](docs/portfolio/2026-12-07/02-2d-physics-play.gif)

### 2D 游戏玩法与 C# 脚本

C# 脚本控制角色移动、金币拾取与分数更新。

![2D 游戏玩法与 C# 脚本](docs/portfolio/2026-12-07/03-2d-coinrunner.gif)

### PBR 材质与光照

镜头绕两排材质球移动。前排蓝球是非金属，后排金球是金属。每排从左到右粗糙度递增，可以对照高光的宽窄。

![PBR 材质与光照](docs/portfolio/2026-12-07/04-3d-pbr-lighting.gif)

### 3D 骨骼动画

镜头绕《Ghost Survivor》的角色移动，从正面、侧面和斜侧面观察同一段行走循环。

![3D 骨骼动画](docs/portfolio/2026-12-07/05-3d-skeletal-animation.gif)

### FBX 模型导入与渲染

模型加载完成后，项目自带的 StudioShowcase 脚本将镜头从全身推向近景，角色转动时可以看清衣料和头发上的光照变化。

![FBX 模型导入与渲染](docs/portfolio/2026-12-07/06-3d-model-import-render.gif)

### 3D 粒子与运行时参数控制

脚本在 Play 中将同一个发射器从每秒 5 个粒子调到 180 个，再降回 5 个。左上角显示当前发射率。

![3D 粒子与运行时参数控制](docs/portfolio/2026-12-07/07-3d-particles.gif)

### 3D 物理模拟

Jolt 刚体在重力作用下落地、相互碰撞、翻滚并形成堆叠。

![3D 物理模拟](docs/portfolio/2026-12-07/08-3d-physics.gif)

### 3D 资源检查、导入设置与预览

查看 FBX 的子网格、LOD、骨架和三维预览，将模型导入比例从 0.0100 调为 0.0080，再执行重新导入。

![3D 资源检查、导入设置与预览](docs/portfolio/2026-12-07/09-3d-asset-inspector.gif)

### 编辑器操作

以下编辑器操作录于 2026-09-20，源码版本为 8393eeb。

#### 资源检查器与导入设置

查看实体组件、资源摘要和图片导入设置。

![资源检查器与导入设置](docs/portfolio/2026-09-20/02-asset-inspector.gif)

#### 控制台日志搜索

搜索编译日志并查看选中消息的详情。

![控制台日志搜索](docs/portfolio/2026-09-20/03-console-search.gif)

#### 性能分析与时间线

启动和停止采样，选择帧并切换层级视图、时间线和分析模块。

![性能分析与时间线](docs/portfolio/2026-09-20/04-profiler.gif)

#### 播放、暂停与单步控制

观察方块落地，再操作暂停、单步和停止。

![播放、暂停与单步控制](docs/portfolio/2026-09-20/05-play-controls.gif)

[录制说明](docs/portfolio/README.md)

## 特性

- **2D 渲染**：共用 RHI 的 OpenGL/Vulkan 后端批渲染 Sprite（支持 `FlipX`/`FlipY`）、自定义精灵材质 Shader、线条和圆形，支持 `PixelPerfectCamera2D`、Framebuffer Scene/Game 视图、实体拾取、颜色后处理、调色板替换与遮罩/虹膜转场、Sprite Atlas 子资源、动画 Clip、统一 `Animator` / `ParticleSystem` 组件（2D/3D 共用；旧 `SpriteAnimator` / `ParticleSystem2D` 保留兼容门面）、`Tilemap2D` 与 2D 光照
- **3D 渲染与模型导入**：OpenGL/Vulkan 共用 RHI，支持六种内置图元、OBJ/FBX/glTF/GLB 导入（`modelScale`/`flipUVs`/`importAnimations`、切线空间、内嵌贴图、LOD 链与子网格共享顶点缓冲）、GPU 驱动间接裁剪/实例化、PBR `.tcmat` 材质与 `MaterialInstance3D`、烘焙 IBL、HDR 天空、方向光/点光/聚光灯、级联阴影、HDR 后处理（SSAO/Bloom/ToneMap/FXAA）、Toon/Unlit 着色、风格化描边/雾效及自定义 3D `.glsl` 着色器
- **3D 骨骼动画与特效**：动态 `RGBA32F` 骨骼调色板纹理 GPU 蒙皮（最高支持 65,535 骨骼）、`SkinnedMesh`、`Animator3D`（Play、CrossFade、`OnFrame`、`AlwaysUpdate`、`BoundsPadding`；统一 `Animator` 组件的骨骼绑定）、`AnimationStateMachine`、分层叠加动画（`SetLayerClip`）、程序化骨骼覆盖（`SetBoneRotationOverride`、`AimBoneAt`）、`BoneAttachment` 挂点，以及 `ParticleSystem3D`（统一 `ParticleSystem` 组件的 3D 绑定）、`TrailRenderer3D`、`LineRenderer`
- **2D 与 3D 物理**：
  - **2D（Box2D）**：项目可配置重力与固定时间步、显式/隐式静态刚体、Box/Circle/`TilemapCollider2D`、Trigger、碰撞矩阵、Raycast/AABB 查询、`DistanceJoint2D`、`RevoluteJoint2D` 与 `WeldJoint2D`
  - **3D（Jolt Physics）**：`Rigidbody3D`、Box/Sphere/Capsule/Mesh 碰撞体、`CharacterController3D`、Trigger、碰撞/触发回调、`Physics3D` 射线/形状投射与重叠查询、Physics 3D 项目设置与层碰撞矩阵、Scene 碰撞体辅助线
- **场景系统**：ECS 实体、父子层级、稳定 UUID、严格 YAML 场景序列化（schema v11）、有序 Build Settings、异步读取/激活控制、共享运行世界的叠加场景、持久根对象与显式卸载
- **资产身份工作流**：稳定 `AssetHandle` 引用、`.tcmeta` schema-v2 Sidecar、ImporterRegistry、SHA-256 ArtifactKey、派生数据缓存、依赖跟踪，以及支持去抖内容监控、反向依赖重导和主线程发布的后台 ImportCoordinator
- **C# 脚本**：.NET 10 项目编译、Inspector 序列化字段（`[SceneReference]`、`AnimationCurve`、`LayerMask`、`ScriptableObject`、`SerializableEvent`）、可回收 Play Domain、快速重进 Play、`MonoBehaviour` 生命周期、支持 C# 脚本类的 `GetComponent<T>()`、完整 `Quaternion` 与 `Math3D`、`Physics3D`、`Animator3D`、`MaterialInstance3D`、`Tween`/`Sequence`、`StateMachine`、`EntityPool`、`SpriteBar`、作用域任务/协程、portable PDB、last-good 程序集与纯托管 NuGet/项目/本地 DLL 依赖；详见[托管脚本](Managed/README.zh-CN.md)和 [C# 依赖指南](docs/CSHARP_DEPENDENCIES.md)
- **Prefab**：LocalID 实体子树和引用重映射、编辑器关联更新、Override、Apply/Revert、嵌套和变体；运行时 C# `Instantiate` 保持快照语义，详见 [Prefab 工作流](docs/PREFAB_WORKFLOW.zh-CN.md)
- **输入与玩法**　[动作资产、设备配对、分区导航、行为树、特效和程序化生成](#玩法系统与样例)
- **运行时文字与 UI**：TTF/OTF/TTC 字体、确定性按需字形图集、严格 UTF-8 与主字体/CJK/Emoji 回退链、`<color>` 富文本标记、世界空间文字，以及 Canvas/RectTransform/Image/Text/Button/Slider/ScrollView/InputField/EventSystem/LayoutGroup/Theme/Localization 组件（含 DPI 布局与 OS IME 提交）
- **音频**：WAV、OGG/Vorbis 和 MP3 导入、内存 Clip、大音频自动流式播放（带常驻回退）、`AudioSource.PlayOneShot` 声道池、2D/3D 空间音频、Null/XAudio2/OpenAL Soft 后端、设备丢失降级以及 Master/Music/SFX Bus
- **编辑器**：可停靠 Scene/Game/Hierarchy/Inspector/Project/Console/Profiler 面板、布局持久化、命令行直接打开 `.tcproj`、带导入 Apply/Revert 的资源 Inspector、真实图片缩略图、可搜索诊断、Undo/Redo、自动保存/恢复、项目锁与用户设置
- **独立 Player 与 CLI**：按 Handle 寻址且无作者路径的 `.tcpak` **v9**（逐条目 SHA-256）、独立运行程序、启动视频与 `--render-diag`/`--screenshot`/`--test-arg`、版本化 PlayerSettings/BootManifest、win-x64 / linux-x64 Player Template、私有 .NET Runtime，以及 `TomCatCLI` 的 `cook`、`build`、`pak --inspect`、`fix-scene` 与 `--asset-report`
- **Hub 项目管理器**：项目创建与发现、基于产品身份扫描 Editor 安装、版本选择、按准确可执行文件路径启动和用户级最近项目状态
- **性能分析**：可视化 CPU 时间线、异步 GPU 帧计时、绘制统计、进程内存和资源分配估算；详见 [Profiler 与 C# 断点流程](docs/DEBUGGING_AND_PROFILING.md)
- **回归测试**：统一 Release 入口覆盖托管 ABI/生命周期、**17 个原生回归程序**（含 OpenGL RHI、Renderer3D、`Editor3DRegression`、`Physics3DRegression`）、应用构建、Player 模板、C# Player 启动、CoinRunner、模块发布与 205 项 Editor 原生自动化框架；Vulkan 验证层/多窗口和 Web 浏览器测试有独立入口

## 当前范围

- 开发平台：**Windows x64**，以及以 Ubuntu 24.04 为目标的 **Linux x86_64 初步支持**；Linux 桌面交互与真实设备仍需验收。
- Windows 渲染后端：默认优先 **Vulkan 1.2**（支持 `DEVICE_LOCAL` 静态顶点/索引常驻显存缓存与提交保活去重），不支持时自动回退 **OpenGL 4.6**（不可用时尝试 OpenGL 4.5）；配置和限制见 [RHI 与 Vulkan](docs/RHI_VULKAN.zh-CN.md)。
- 实验性浏览器目标需要 **WebGL2 + SharedArrayBuffer/Workers**，详见 [Web 构建与限制](Web/README.zh-CN.md)。托管 C# 通过 .NET browser-wasm 宿主运行；常驻音频通过 WebAudio 输出，流式音频、自定义 Cooked SPIR-V Shader 和多重采样 Framebuffer 尚不支持。
- 引擎功能范围已覆盖 **2D 与 3D**：包含 Box2D 2D 物理、Jolt 3D 物理、最高 65,535 骨骼的 GPU 骨骼动画、PBR 与风格化 Toon/自定义着色器 3D 渲染、3D 特效（`ParticleSystem3D`/`TrailRenderer3D`/`LineRenderer`）以及完整的 2D/3D C# 脚本，使用 OpenGL/Vulkan 共用 RHI，见 [3D 使用说明](docs/OPENGL_3D.zh-CN.md)。
- 从源码构建 TomCat 本身需要 **.NET 10 SDK**；Windows 打包 Editor 自带固定私有 SDK。Linux 源码构建通过 `DOTNET_ROOT_X64`、`DOTNET_ROOT` 或 PATH 查找 SDK。
- 导出的 Player 携带私有 .NET Runtime，无需全局 .NET SDK。Windows 导出包含所需 C++ 运行库；Linux 导出为 ELF 程序，仍依赖兼容的系统图形、音频和运行库。
- Linux 在 X11/XWayland 下支持 **Vulkan 1.2** 和 **OpenGL 4.5+**。Wayland 原生后端和完整 Editor 发行包仍待完成，见 [Linux 范围](docs/LINUX.zh-CN.md#边界)。
- 仍不支持原生托管依赖和 NuGet 内容资产，不能视为兼容所有 NuGet 包；C# 采用外部 IDE 附加调试，停止 Play 后重新编译并更新脚本，不提供 Play Mode 热替换。详见 [P1 能力与边界](docs/P1_PRODUCTION.md)。

历史验收记录（整理前主线 `b04d81d8` 2026-10-17 Windows Release 与 Managed Web CI、2026-10-16 Vulkan 实机集成记录）均原样保留于[项目状态](docs/PROJECT_STATUS.zh-CN.md#验收记录)。**2026-12-07** 完成动态骨骼调色板纹理与 Vulkan `DEVICE_LOCAL` 常驻缓冲优化后，已在 Windows x64 本机复验通过 `Renderer3DRegression --gpu`（Vulkan 与 OpenGL 双后端）及 `RHIRegression`（Vulkan）。

## 构建

以下为 Windows 构建流程。Linux 请先按 [Linux 指南](docs/LINUX.zh-CN.md)安装依赖，再从 `main` 工作区运行 `bash Scripts/Linux_Build.sh`；脚本构建原生与托管程序、生成 Player 模板并运行 CTest。

### 依赖

- Windows x64；需要支持 Vulkan 1.2 的显卡与驱动，或支持 OpenGL 4.5+ 以使用回退后端（优先 4.6）；完整原生回归套件显式使用 OpenGL
- Visual Studio 2022（使用 C++ 的桌面开发）
- CMake 3.22+
- .NET 10 SDK（Editor 编译项目 C# 脚本必需）

> 两种渲染后端使用 `vendor/VulkanSDK` 子模块（VulkanSDK-Windows）提供的 ShaderC 和 SPIRV-Cross。自动选择会安全探测 Vulkan loader 和驱动，无窗口工具也使用该策略；缺少 Vulkan 运行环境时回退 OpenGL。启用 Vulkan 验证还需要 Khronos validation layer。

### 步骤

1. 运行 `git clone --recurse-submodules https://github.com/chnnasn/TomCat_Engine.git`，然后进入 `TomCat_Engine` 目录。
2. 使用 CMake 生成统一工程（Visual Studio 2022 x64）：
   - `cmake --preset windows-x64`（或运行 `Scripts\Win_GenProjects.bat`）
3. 在 Visual Studio 2022 中打开 `build\windows\TomCat.sln` 编译（Release x64），或使用命令行构建：
   - `cmake --build --preset windows-release --target tc_apps`（应用）或 `--target tc_tests`（回归测试）
4. 在 Visual Studio 中按 F5 启动编辑器。如果旧解决方案仍选中 `ALL_BUILD`，请在解决方案资源管理器中右键 `TomCatInut`，选择“设为启动项目”。`ALL_BUILD` 仅用于编译。

Web 使用独立的 [CMake/Emscripten 构建流程](Web/README.zh-CN.md)。

Release x64 源码构建的实际入口：

| 程序 | 相对仓库根目录的路径 |
| --- | --- |
| Editor | `build/windows/bin/Release/TomCatInut/TomCatInut.exe` |
| Hub | `build/windows/bin/Release/Manager/Manager.exe` |
| 无界面 CLI | `build/windows/bin/Release/TomCatCLI/TomCatCLI.exe` |
| Player | `build/windows/bin/Release/TomCatPlayer/TomCatPlayer.exe` |

打包后的 Editor 名为 `TomCat.exe`；重新编译源码不会自动替换已经打包或另行安装的程序。
创建或启动项目前，在 Hub 设置中将 Editor 搜索目录指向需要使用的安装位置。

### 选择渲染后端与测试

桌面 Editor、Hub、CLI 与 Player 默认优先 Vulkan。`TC_RENDERER` 未设置或为 `auto` 时自动选择；设为 `vulkan` 或 `opengl` 时强制使用对应后端，强制 Vulkan 不支持时明确报错。需在启动进程前设置：

```powershell
$env:TC_RENDERER = 'auto' # 可选；支持时使用 Vulkan，否则回退 OpenGL
& ./build/windows/bin/Release/TomCatInut/TomCatInut.exe
```

新的桌面烘焙/构建产物包含两个后端的预编译 Shader，Player 可按运行机器能力选择 Vulkan 或回退 OpenGL。旧单后端包需使用原后端，或重新烘焙；Web 继续使用 WebGL2。Vulkan 当前只支持单采样 Framebuffer，其他能力和限制见 [RHI 与 Vulkan](docs/RHI_VULKAN.zh-CN.md)。
发布前需执行 `Scripts/Build-PlayerTemplate.ps1 -Build` 重建 Player Template；新 Shader bundle 要求模板格式 2。

按顺序执行以下验证：

```powershell
# 完整套件显式使用 OpenGL，兼容 CI 软件驱动：
powershell -ExecutionPolicy Bypass -File Scripts/Run-Regressions.ps1 -Configuration Release -Log
# 验证默认选择、自动回退、显式覆盖与实际初始化：
powershell -ExecutionPolicy Bypass -File Scripts/Run-BackendSelectionRegression.ps1
# 需要 Vulkan 显卡/驱动与 Khronos validation layer：
powershell -ExecutionPolicy Bypass -File Scripts/Run-RHIRegression.ps1 -Backend vulkan -Validation -MultiViewport
# 先构建当前测试/CLI，再刷新冒烟测试使用的 Player Template：
./Scripts/Build-PlayerTemplate.ps1 -Configuration Release -Build -Destination ./build/windows/bin/Release/PlayerTemplateRegression
./Scripts/Run-CSharpPlayerSmoke.ps1 -Configuration Release -RequirePlayer -Graphics
```

完整 Release 套件已包含 OpenGL RHI 与 Editor 自动化。[文档索引](docs/README.md#验证入口)列出 Vulkan Editor/Player、Web 构建/浏览器与可选长时间测试入口。构建与测试应串行运行，避免 Managed 重建替换脚本编译测试正在使用的程序集。
Player 冒烟的 `-Graphics` 模式会打开真实图形窗口，对同一包验证默认选择和 Vulkan 不可用时的 OpenGL 回退，并检查后端日志及脚本完成退出码 73；不加该参数时默认无窗口。

## 玩法回归

在 Windows x64 上从仓库根目录运行。先完成 CMake 配置，安装 .NET 10 SDK、Python 3 和 PyYAML。脚本在新目录内生成工程副本，依次 Cook 和启动四个独立包，结果写入 `result.json`。

```powershell
dotnet build Managed/TomCat.Managed.slnx -c Release
cmake --build --preset windows-release --target TomCatCLI TomCatPlayer TomCatLauncher InputRegression Renderer3DRegression
$run = Get-Date -Format 'yyyyMMdd-HHmmss'
./Scripts/Build-PlayerTemplate.ps1 -Configuration Release -Destination "build/Template-$run"
python -B Scripts/VerifyGameplaySamples.py "build/Gameplay-$run" "build/Template-$run"
```

**图形与设备检查**　联合回归脚本为 Player 子进程设置 `TOMCAT_E2E_PLAYER_HEADLESS=1`，跳过图形窗口创建。单独传入 `--headless` 会保留隐藏窗口和图形上下文，可用于截图。单独运行 `Renderer3DRegression.exe --vfx` 验证读回、粒子存活范围、间接绘制和拾取，使用 `--vfx-bench` 测 GPU 时间。连接两只手柄后运行 `InputRegression.exe --gamepads`，返回码 77 表示可用设备不足。程序位于 `build/windows/bin/Release/<目标名>/`。

**本轮 Windows Release 验收**　8 项原生测试、托管回归和四个打包样例通过。RTX 5060 Laptop GPU 在 1080p 下绘制 10 万个加法混合粒子，三轮独立测试的最高 P95 为 OpenGL **0.099 ms**、Vulkan **2.631 ms**。计时只覆盖粒子计算和绘制。双手柄实机拔插及编辑器保存后清单回填仍待人工验证。[查看测量方法与全部结果](docs/INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md#粒子-gpu-计时)。

## 目录结构

```
TomCat/            引擎核心库（渲染、ECS、物理、ImGui 集成）
Editor/TomCatInut/ Editor 应用
Player/            独立 Windows/Linux x64 游戏运行时
Managed/           .NET 10 运行时 API、源码生成器、Host 与回归
Builder/Manager/   Hub（项目中心）
Tests/             引擎回归测试工程
Scripts/           构建与打包脚本
Tools/TomCatCLI/   无界面 Cook、场景修复、包检查与原生 Player 构建命令
Web/               实验性浏览器目标、字体与 WASM 协议回归
Templates/         可复用游戏项目模板（`GameProject`）
Samples/           可复现 2D / 3D 示例项目
docs/              文档索引与实机演示素材
vendor/            第三方 SDK 子模块（如 VulkanSDK-Windows）
```

## Editor 与 Hub 打包

**请使用同一份源码构建工具和模板。** [v0.8.0 标签](https://github.com/chnnasn/TomCat_Engine/blob/v0.8.0/TomCat/src/TomCat/Core/Version.h) 的 Managed API 为 v6，[当前源码](TomCat/src/TomCat/Core/Version.h) 为 v7。使用新接口时请一并构建 Editor、CLI、托管程序集、Player 和 Launcher，重新生成模板并打包游戏。旧版打包自检的结果见[历史验收记录](docs/PROJECT_STATUS.zh-CN.md#验收记录)。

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
- [x] Scene writer v11、reader v11、注册表组件持久化与 Cooked Package v9 物理往返
- [x] 物理回归测试套件（`Scripts\Run-PhysicsRegression.ps1`）

### 已完成的 C#、Player、Scene 与 Prefab V1

- [x] 托管运行时、源码生成器、Inspector 字段、last-good 编译、确定性生命周期/物理回调、异常隔离与可回收 Play Domain
- [x] 独立 win-x64 Player、私有 .NET Runtime、严格版本/Hash Player Template、Build / Build And Run 与 Player 子进程冒烟测试
- [x] 共享 `ProjectSettings/BuildSettings.json`、`.tcpak` v9 有序场景与 Player 只读取 v9、帧末安全点同步 SceneManager 切换及 C# SceneManager API
- [x] 使用稳定 LocalID 的快照 Prefab V1、Hierarchy/Joint/C# Entity 重映射、新 AttachmentID、延迟 C# 创建、Editor 创建/拖入操作与 Cook 依赖遍历
- [x] 版本化 `PlayerSettings.json` 提供产品/图标/显示/目录配置，嵌入 TCPAK v6 引入、v7/v8/v9 延续的 BootManifest
- [x] 关联/嵌套 Prefab、Override/Variant，异步读取、叠加场景、持久根对象和卸载（范围见各功能文档）
- [x] [烬火山口 Ember Pass](Samples/EmberPass/README.zh-CN.md) 在一个场景中使用单个 7×7 Terrain 制作第三人称动作 RPG 短篇，包含目标锁定和切换、五段连招、破甲、墓室探索、检查点和独立包回放。[制作工具与发布检查](docs/PRODUCTION_TOOLS.zh-CN.md) 介绍铺路、IK 目标、性能分析及模块检查。[交付验证说明](docs/OPEN_WORLD_VALIDATION.zh-CN.md) 记录组件、Prefab、渲染与长测的执行方式。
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
  - 在编辑模式的 Scene 中选中 Grid 或 Tilemap 即可查看空地图网格。子 Tilemap 的尺寸和间距由直接父级 Grid 控制，独立 Tilemap 使用自身参数。网格仅供编辑，不进入 Game 画面。
  - 从 2D Object 的 Tilemap 子菜单选择矩形、等距、等距 Z as Y、平顶或尖顶六边形。当前单元使用二维坐标，两种等距布局在 Z 为零时相同。Sprites 子菜单提供八种内置图形。
  - 在 Window → 2D → Tile Palette 新建或打开调色板，选 Active Tilemap 和笔刷，在 Scene 拖动后松开提交，Esc 退出。调色板资产和场景单独保存。
  - 透视 Scene 按住右键转向，W/S 前后，A/D 左右，Q/E 下降和上升，Shift 加速，滚轮调速。2D 右键平移。
  - [编辑器面板交互对照与验收](docs/EDITOR_PANEL_INTERACTIONS.zh-CN.md)记录 Timeline、Animator、Tile Palette 等窗口怎样选择资产、绑定实例、接收输入和保存修改。

### 引擎系统与工具链

- [x] Input Actions 编辑器、C# 动作生成、按槽改键、手柄配对、输入上下文与回放
- [x] 区域通道与局部寻路、行为树与感知、音频事件和物理录制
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
- [x] Vulkan 多帧在途呈现、`DEVICE_LOCAL` 静态顶点/索引常驻显存缓冲、提交保活去重与可复用映射上传页（覆盖动态绘制快照和纹理 staging）
- [x] Linux x86_64 初步移植：CMake、C# 宿主、OpenAL Soft、原生导出与 Debug/Release CI；已验证范围见 [Linux 指南](docs/LINUX.zh-CN.md)
- [ ] 更多平台、桌面后端与进一步的 Vulkan 同步/传输优化

### 3D 范围

- [x] VFX Graph 多分支编译、存活粒子压紧、间接绘制及 CPU 回退
- [x] PCG 地形植被写回、HLOD 增量导出和样例步态检索
- [x] 模型导入（OBJ/FBX/glTF/GLB，含切线帧、内嵌贴图、LOD 链与子网格共享顶点缓冲）、六种内置图元、灯光、PBR `.tcmat` 与 `MaterialInstance3D`、Toon/Unlit 着色、描边/雾效、自定义 3D `.glsl` 着色器、级联阴影和 HDR 环境/IBL 渲染，使用 OpenGL/Vulkan 共用 RHI
- [x] GPU 骨骼动画（`SkinnedMesh`、`Animator3D`、`AnimationStateMachine`、分层叠加动画、程序化骨骼覆盖、`BoneAttachment` 挂点及最高 65,535 骨骼的动态 `RGBA32F` 骨骼纹理）
- [x] Jolt 3D 物理（`Rigidbody3D`、Box/Sphere/Capsule/Mesh 碰撞体、`CharacterController3D`、Trigger、层碰撞矩阵与 `Physics3D` 查询）
- [x] 3D 特效（`ParticleSystem3D`、`TrailRenderer3D`、`LineRenderer`）以及 Scene/Game 编辑、拾取、组件脚本、Prefab 和 Player 集成
- [x] [Shader Graph](Editor/TomCatInut/src/panels/ShaderGraphPanel.cpp) 编译材质节点图，支持在选中网格上试用和导出材质资产
- [x] [Lightmap Baker](TomCat/src/TomCat/Lighting/LightmapBaker.h) 烘焙光照贴图和光照探针，支持增量更新
- [x] [动画蒙太奇](docs/ANIMATION_MONTAGE.zh-CN.md) 通过 Slot 叠加动作，使用通知和窗口驱动命中与连招
- [ ] 双手柄实机加入、断线与重连验收，编辑器保存场景后的 HLOD 清单回填验收

## 格式策略

[Version.h](TomCat/src/TomCat/Core/Version.h) 定义产品版本和运行时兼容边界。项目、场景和 TCPAK 只接受各自当前版本。玩法资产独立版本化，例如 `.tcvfx` 支持读取 v1、v2 和 v3，分支图使用 v3。

| 类别 | 当前版本 |
| --- | --- |
| 产品 | 1.0.0 |
| Project / Scene / Prefab | v4 / v11 / v1 |
| TCPAK / Player Template / Save | v9 / v2 / v1 |
| Native API / Managed API / Module ABI | v1 / v7 / v2 |

`TomCatCLI migrate-vfx` 用于将旧动画和粒子组件转为统一的 `Animator` / `ParticleSystem`。项目和场景没有通用的 `--migrate` 命令。详见[项目系统](PROJECT_SYSTEM.md)和[托管 ABI](Managed/README.zh-CN.md)。

## AI 自动化

按需启用的[原生自动化框架](docs/Automation.md)（协议 v1 / Workflow v2）通过 `AutomationRegistry` 统一注册 **205 项结构化原生操作**（完整兼容原有 85 项 v1 接口）：

- **动态发现与统一组件反射**：`engine_get_info`、`capability_list`、`tool_search`、`tool_get_schema`、`operation_execute`、`operation_validate`、`operation_preview`、`component_list`、`component_describe`，以及按稳定组件名直接配置（如 `component_configure` 传入 `"component": "TomCat.Rigidbody3D"`）。
- **显式事务、原子批处理与异步任务**：`transaction_begin`/`commit`/`rollback`、`batch_execute`（单次最多 1000 步、支持 `$step_id.id` 引用链、失败整体回滚与单条 Undo）以及 `job_list`/`get_status`/`get_progress`/`get_result`/`cancel`/`get_logs`。
- **视口视觉反馈与自动诊断**：`viewport_capture`（Scene/Game PNG/PPM）、`viewport_capture_depth`、`viewport_capture_normals`、`viewport_focus_entity`、`viewport_set_camera`、`viewport_pick_entity`、`viewport_get_visibility`，以及 `project_validate`、`scene_validate`、`asset_find_missing`、`asset_find_references`、`script_get_diagnostics`、`physics_validate`、`navigation_validate`、`rendering_validate`、`performance_analyze`。
- **15 个引擎子系统原生接口**：覆盖地形、开放世界（分区/植被/异步 HLOD/PCG）、骨骼动画（Avatar/IK/Montage/Animator3D）、Timeline、导航、AI 行为树与黑板、输入动作、3D 物理、粒子/VFX、Shader Graph、音频混音、渲染与灯光、UI 画布与控件、数据资产及编辑器控制。
- **Web Editor 协议适配**：`tomcat.web.v1`（`WebEditorSession`）同步扩展了 `automation.discover`、`scene.validate` 与按稳定名称配置的 `component.configure`。

可通过 `TomCatInut.exe --export-automation-tools docs/AutomationTools.json` 无窗口直接导出权威[工具目录](docs/AutomationTools.json)，并与配套的 [TomCat Engine Skills](https://github.com/chnnasn/TomCat_Engine_Skills) MCP 服务自动同步。运行 `Scripts/Run-AutomationRegression.ps1` 可验证完整流程，支持通过 `TC_RENDERER` 选择任一桌面后端。

## 相关项目

- [Ekit](https://github.com/chnnasn/ekit)：自研、面向调用者友好的 header-only ECS 库
- [VulkanSDK-Windows](https://github.com/chnnasn/VulkanSDK-Windows)：预编译 Vulkan SDK 子集（子模块集成，免环境变量）

## 许可证

[MIT](LICENSE) © 2026 chnnasn
