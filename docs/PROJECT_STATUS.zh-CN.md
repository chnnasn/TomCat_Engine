# 项目状态与验收

记录核对于 2026-11-13；0.7.0 发布记录补于 2026-11-28，0.8.0 发布记录补于 2026-12-10。本文汇总当前交付、分支边界和验收状态。操作细节由专题指南维护，历史方案和原始验收保留在各自文档中。

## 当前基线

- 产品版本 **0.8.0**，版本常量以 [Version.h](../TomCat/src/TomCat/Core/Version.h) 为准。
- `main` 是功能集成主线。历史整理前代码基线为 `b04d81d8`，恢复发布关联后对应 `17b11340`（首次整理为 `65f38cfb`）；这些节点的 Git tree 完全相同。记录与发布关联整理完成于 `dc684bc8`，随后 [9a9a303a](https://github.com/chnnasn/TomCat_Engine/commit/9a9a303a56893d50eb02a6280603324a6741f9cc) 合入 Linux 初步支持，已包含源码增量。
- `v0.1.0` 至 `v0.6.0` 已重新关联到主线可达的等价发布快照，源码树与原版本一致，Release 附件保留。`v0.8.0` 是当前产品标签，指向包含[发布说明](PROJECT_HISTORY.zh-CN.md#v080-发布说明)的 `main` 提交。不能用 `v0.6.0` 推断当前主线内容。提交映射、标签目标与同步方式见[项目演进](PROJECT_HISTORY.zh-CN.md#发布标签)。
- Windows x64 使用 Vulkan 1.2 优先、OpenGL 4.6 回退（4.6 不可用时尝试 OpenGL 4.5）。Linux x86_64 支持 Ubuntu 24.04、X11/XWayland 下的 Vulkan 1.2 和 OpenGL 4.5+。WebGL2/.NET browser-wasm 是实验目标。主线使用 Box2D 和 EnTT，专项分支能力单独记录。

## 已交付能力

这里的“已交付”指代码已进入主线；具体测试、交互和设备覆盖见后面的验收记录。

| 领域 | 主线能力 | 使用与边界 |
| --- | --- | --- |
| 项目与发布 | Hub 项目管理、私有 C# 工具链、CLI Cook/Build、独立 Player、原生模块发布 | [项目系统](../PROJECT_SYSTEM.md)、[模块发布](MODULE_PUBLISHING.md) |
| 资源与纹理 | Handle/.tcmeta、后台导入、派生缓存、压缩与 mip 链、采样参数持久化、可选 GPU 就绪 API | [采样参数](texture-sampling.md)、[纹理就绪](TEXTURE_READINESS.zh-CN.md) |
| 场景与 Prefab | 关联/嵌套/变体、整实例及逐属性覆盖、异步读取、分帧恢复、叠加与持久根对象 | [Prefab](PREFAB_WORKFLOW.zh-CN.md)、[场景流式加载](SCENE_STREAMING.zh-CN.md) |
| C# 与运行时 | 生命周期、物理回调、协程与作用域任务、托管依赖、存档、脚本投影和批量变更优化 | [脚本指南](../Managed/README.zh-CN.md)、[CoinRunner](../Samples/CoinRunner/README.md) |
| UI 与媒体 | Windows 字素/塑形/IME 预编辑、固定行高虚拟列表、本地化参数、2D 光照与后处理、OGG 导入和音频总线 | [Runtime UI](RUNTIME_UI_PRODUCT.zh-CN.md)、[P1 边界](P1_PRODUCTION.md) |
| 静态 3D | 六种图元、OBJ/FBX/glTF/GLB、PBR、灯光、HDR 天空、方向光阴影、Scene/Game、Prefab、C# 组件与 Player | [3D 指南](OPENGL_3D.zh-CN.md) |
| 桌面渲染 | RHI、Vulkan/OpenGL、自动后端选择、双后端着色器包、多帧提交、上传页复用、source-over alpha 修复 | [RHI 与 Vulkan](RHI_VULKAN.zh-CN.md) |
| Linux 原生平台 | Editor/Hub/Player/CLI 的 CMake 构建、CoreCLR 与脚本编译、OpenAL Soft、携带私有 .NET 的 ELF 游戏导出；GL 4.5 使用 GLSL 编译路径 | [Linux 使用说明](LINUX.zh-CN.md) |
| Web | 原生编辑面板、Project 编辑与场景持久化、托管脚本生命周期、常驻 WebAudio 音频 | [Web 指南](../Web/README.zh-CN.md) |
| 工具与质量 | Console、CPU/GPU Profiler、结构化 Editor 自动化、Windows Release、Linux Debug/Release 与 Managed Web CI | [调试](DEBUGGING_AND_PROFILING.md)、[自动化](Automation.md)、[验证命令](README.md#验证入口) |

## 验收记录

| 对象与基线 | 结果 | 证据与适用范围 |
| --- | --- | --- |
| `c529239`，2026-11-28 Windows CI | Regressions 通过 | [Regressions #258](https://github.com/chnnasn/TomCat_Engine/actions/runs/46102956183)。这是 v0.7.0 发布说明的父提交，不包含说明文本本身 |
| 同一代码，Protected Release #39 | Enigma 打包完成，打包版 Editor 自检失败 | [Protected Release #39](https://github.com/chnnasn/TomCat_Engine/actions/runs/46105062694)。`dist\TomCat.exe` 294.1 MB 已生成，SDK 收尾通过；相对路径构建 PhysicsPlayground 失败，TCSP0015，候选程序集缺少 `TomCat.Generated.ScriptManifest`。该次运行在上传前退出，未留下 Editor/Hub 二进制 |
| `d3e52e6`，2026-11-28 Protected Release #42 | 发布流程成功，附件已上传 | [Protected Release #42](https://github.com/chnnasn/TomCat_Engine/actions/runs/46153262142) 成功；[v0.7.0 Release](https://github.com/chnnasn/TomCat_Engine/releases/tag/v0.7.0) 包含 `TomCat.exe` 和 `TomCatHub.exe`。后续发布流程不再因 Player 构建自检失败阻止上传；上传成功不能证明 #39 的问题已修复，仍需单独验证。 |
| 静态 3D 集成 `fc1b1e6e`，2026-11-13 Windows CI | 完整 Release 回归通过 | [Regressions #43499423353](https://github.com/chnnasn/TomCat_Engine/actions/runs/43499423353)。包含原生与托管回归、软件 OpenGL 3D、应用构建、Player、模块发布和编辑器自动化 |
| 同一集成基线，Ubuntu 24.04 | Debug / Release 各 17/17 项 CTest 通过 | [Linux native #43499425293](https://github.com/chnnasn/TomCat_Engine/actions/runs/43499425293)。包含 Mesa OpenGL 3D、Vulkan 验证层、中文模型路径、外部 buffer 变更、模型包离线加载和携带私有 .NET 的导出游戏 |
| 同一集成基线，Managed Web | 编译与浏览器回归通过 | [Managed Web #43499422981](https://github.com/chnnasn/TomCat_Engine/actions/runs/43499422981)。覆盖 Web 编译发布、浏览器脚本生命周期与音频输出 |
| 同一集成基线，Windows 本机 NVIDIA GeForce RTX 5060 Laptop GPU | OpenGL 3D、Vulkan 3D、多视口 RHI 通过，Vulkan 验证层 0 错误 | `Run-RHIRegression.ps1 -Backend vulkan -Validation -MultiViewport` 及 OpenGL `Renderer3DRegression --gpu --expect-backend opengl`。覆盖 HDR 天空、三类灯光、方向光阴影、PBR、拾取与 2D/3D 状态切换。本地日志为 `build/opengl3d-rhi-vulkan-final.log` 和 `build/opengl3d-gpu-opengl-final.log` |
| Linux 移植 `2b6d2308`，2026-10-22 Ubuntu 24.04 | Debug / Release 各 11/11 项 CTest 通过 | [Debug job](https://github.com/chnnasn/TomCat_Engine/actions/runs/39789173074/job/119860283533)、[Release job](https://github.com/chnnasn/TomCat_Engine/actions/runs/39791001982/job/119866694708)。包括 OpenAL 回环 PCM、C# 编译/失败恢复、CLI 导出、无 SDK 环境下的私有 CoreCLR 和 Xvfb/Mesa GL 4.5 Player；两项分别来自不同运行，整轮 workflow 最终均取消，不记为整轮 CI 通过 |
| 主线合并 `9a9a303a`，2026-10-22 | 已触发合并后检查，结果独立查询 | [Linux native](https://github.com/chnnasn/TomCat_Engine/actions/runs/39818207868)、[Windows Regressions](https://github.com/chnnasn/TomCat_Engine/actions/runs/39818207905)、[Managed Web](https://github.com/chnnasn/TomCat_Engine/actions/runs/39818207765)。Linux 补丁与已测分支完全相同，发布历史文档与 tag 保留；此处不将分支测试结论记为合并 SHA 的 CI 通过 |
| 原主线 `b04d81d8`，2026-10-17 Windows CI | 通过 | [Regressions #39036211837](https://github.com/chnnasn/TomCat_Engine/actions/runs/39036211837)。Release 入口使用软件 OpenGL，覆盖托管、原生、应用/发布与自动化；不能据此声称 Vulkan 实机验收通过 |
| 同一原主线，2026-10-17 Web CI | 通过 | [Managed Web #39036211835](https://github.com/chnnasn/TomCat_Engine/actions/runs/39036211835)。托管 Web 发布、Chromium 生命周期和浏览器音频输出回归；不等于物理扬声器、多浏览器或真实手柄验收 |
| 2026-10-16 Vulkan 主线集成与多帧优化 | 历史记录通过 | [集成验收](RHI_VULKAN.zh-CN.md#主线集成2026-10-16)、[多帧验收](RHI_VULKAN.zh-CN.md#多帧与上传优化验收2026-10-16)。保留 GPU、命令、计数和本地日志位置；不自动覆盖后续纹理与 alpha 修复 |
| 2026-10-01/02 HUD、字体、构建配置与桌面交互 | 按检查项分别记录 | [生产验收](PRODUCTION_ACCEPTANCE.md)。桌面截图、Headless、Edge 冒烟与人工交互的范围分开，不合并为“全部通过” |
| 2026-10-01，5000 实体、600 秒 soak | **帧耗时门槛未通过** | [原始测量](PRODUCTION_ACCEPTANCE.md#大场景与内存验收)。前三阶段 P99 超过 50 ms；该次内存与资源回收检查通过，后续暂无独占目标机复测记录 |
| 2026-09-20 编辑器操作演示 | 历史素材 | [资源检查器、控制台、性能分析与播放控制](portfolio/README.md)，附源码版本、程序 Hash 和剪辑清单 |

文档核对与实际运行分开记录。新提交的 CI 状态应从 [Actions](https://github.com/chnnasn/TomCat_Engine/actions) 按 SHA 查询，不继承旧提交的检查状态。`build/`、临时目录中的历史日志通常未纳入 Git；记录路径不能代替可下载的证据。

## 待实现与待验证

| 状态 | 事项 |
| --- | --- |
| 待性能复测 | 独占目标机器重跑 soak；补真实 C#、资源上传、重物理与 OS Present 工作负载 |
| 待人工/设备验收 | 外部 IDE 断点/Watch/调用栈，真实中文/日文 IME、多屏 DPI、手柄、物理音频输出与跨浏览器覆盖 |
| Linux 待桌面验收 | Editor 完整操作、真实 GPU/显示器、Zenity、扬声器/耳机、设备断开重连及 PulseAudio/PipeWire/ALSA 路由；CI 的 Xvfb/Mesa 与 OpenAL 回环不能代替这些检查 |
| Linux 待适配 | Wayland 原生后端、ARM64、IME 预编辑/字体回退、崩溃转储、外部 C# 编辑器启动及完整 Editor 发行包 |
| 已实现但有边界 | 场景与纹理预算为协作式软预算；叠加/持久实体合并仍有原子事务。虚拟列表限纵向固定行高；非 Windows 不具备完整 ICU/IME 行为 |
| 待实现 | Web 流式音频；GPU draw-call 明细和托管堆对象归属分析；独立主题资产；完整移动 Player；主线生产级 3D 工作流 |
| 后端范围外 | 独立传输队列等见 [RHI 限制](RHI_VULKAN.zh-CN.md#当前能力与限制)，不以“RHI 已集成”推断全部图形能力完成 |

## 移植反馈中的后续工作

| 方向 | 验收方式 |
| --- | --- |
| 场景写入接口 | 转换器提交局部变换与组件数据后，引擎生成镜像字段。用含父子变换的场景做读写往返并执行 cook。 |
| 平台游戏 2D 查询 | 在同一套测试场景中查询地面、侧墙和移动承载体，返回命中实体及接触信息。用移动平台与推箱场景验证，跳跃缓冲和重力曲线由游戏定义。 |

## 专项分支

以下开发分支快照核对于 2026-11-13。分支引用保留，集成状态按功能增量核对。

| 分支 | 核对时提交 | 专项增量及与主线的关系 |
| --- | --- | --- |
| `dev_linux` | `2b6d2308` | 8 个 Linux 提交已在新主线重放并由 `9a9a303a` 合入，内容已集成；分支仍保留旧祖先，不能用原提交是否为 `main` 祖先判断功能是否缺失 |
| `dev_butter` | `f39996cc` | Butter 物理适配及 CCD，尚未替代主线 Box2D；见[迁移记录](https://github.com/chnnasn/TomCat_Engine/blob/dev_butter/docs/Butter-Migration.md) |
| `dev_ekit` | `c6784dd4` | ekit ECS 迁移，尚未替代主线 EnTT；见[迁移指南](https://github.com/chnnasn/TomCat_Engine/blob/dev_ekit/docs/EKIT_MIGRATION.md) |
| `dev_opengl3D` | `cc2a2001` | 静态模型、PBR、光照与阴影已按独立增量集成主线，并适配 RHI、Linux 和 Vulkan，见 [3D 指南](OPENGL_3D.zh-CN.md) |

专项分支的旧验收结果只适用于其原基线。历史整理后继续集成这些分支时，应从新 `main` 准备功能增量，避免把旧主线的整段祖先再次合入。
