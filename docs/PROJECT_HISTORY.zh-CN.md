# 项目演进与 Git 主线

`main` 按功能进入集成基线的顺序记录更新。阅读提交时，标题说明交付内容，正文保留必要说明、PR 编号与原提交来源；当前支持范围和验收结果由[项目状态](PROJECT_STATUS.zh-CN.md)维护。

## 功能演进

| 阶段 | 主要更新 | 对后续开发的作用 |
| --- | --- | --- |
| 引擎基础 | 应用生命周期、窗口、事件、输入、日志、图层、OpenGL 渲染抽象 | 建立平台与引擎模块边界 |
| 2D 渲染 | Shader/纹理、相机、变换、Quad 批处理、多纹理批次与性能追踪 | 提供场景绘制和基础性能观测 |
| 可视化编辑 | Docking、Framebuffer 视口、ECS、Hierarchy/Inspector、场景序列化、拾取和操作轴 | 将运行时对象接入可编辑、可保存的场景工作流 |
| 项目与发行 | 独立 Editor/Hub、项目管理、模板、资源打包、用户设置与发布 CI | 从单一运行程序扩展到项目创建和分发 |
| 资源与物理 | 稳定 Handle、`.tcmeta`、导入缓存、只读 Packages、Box2D、碰撞配置与编辑工具（#9–10） | 保持资源身份和场景物理行为可追踪 |
| 脚本与独立 Player | C# 生命周期、字段、运行时隔离、Prefab、Cook、Player 模板与完整性校验（#11–12） | 支持项目逻辑编写、打包和独立运行 |
| Web 与制作工具 | WebGL2 Player/编辑器、共享面板与预览（#13–15）；图集/动画/Tilemap、关联 Prefab、场景流式、UI、Profiler 和私有脚本工具链 | 扩展制作能力与浏览器运行路径 |
| 生产流程 | 存档、原生模块 SDK、CoinRunner（#20）、分帧激活、复杂文字、虚拟列表、媒体压缩、HUD/输入修复与当前格式策略 | 补齐发布验证、错误恢复和生产边界 |
| 自动化与 Web 交互 | 结构化项目操作（#27–28）、显示比例与布局（#21–26）、Project 持久化和脚本生命周期（#29）、协程与作用域任务 | 使编辑、脚本、运行和回归能够重复执行 |
| Vulkan 集成 | RHI、桌面后端迁移、多帧提交、上传页复用、双后端着色器包和自动回退 | 将既有工作流接入 Vulkan，同时保留 OpenGL |
| 运行时与资源维护 | WebAudio/动态 API/字体（#30）、脚本投影与批量变更（#31/#33/#36）、C# Cook 辅助源文件（#32）、有符号变换（#34–35）、纹理采样/就绪（#37–38）、alpha 合成（#39） | 修复真实流程问题并降低重复工作；性能收益仍需对应基准量化 |
| Linux 主线集成 | CMake、X11/OpenGL 4.5、C# CoreCLR/编译、OpenAL Soft、原生 Player 导出与 Ubuntu Debug/Release CI | 扩展到 Linux x86_64；桌面交互与真实硬件验收仍独立记录 |

括号中的编号对应仓库 PR。阶段用于概览，不替代逐条提交或验收记录。

## 阅读提交

```powershell
# 按主线开发顺序查看每次更新
git log main --first-parent --reverse --format='%h %s'

# 查看发布标签与主线的集成关系
git log main --graph --oneline --decorate

# 聚焦渲染更新，或查看某次更新的文件差异
git log main --oneline --grep='renderer'
git show --stat <commit>
git show <commit>
```

提交标题采用 `feat/fix/perf/refactor/build/ci/docs/test/chore/style/revert` 分类，并在需要时附上模块名。例如：

- `feat(assets): expose GPU texture readiness to C# scripts (#38)`
- `perf(scripting): materialize component projections only when needed (#36)`
- `fix(renderer): preserve source-over alpha coverage (#39)`

后续提交应说明新增行为、修复对象或维护目的；一个提交围绕一个可解释的变更。功能进入主线后同步专题指南和状态入口，验证结果必须关联实际运行及源码基线。

## 历史整理与追溯

2026-10-22 对完整 `main` 历史整理：原可达历史为 393 个提交，第一父链有 208 个集成快照；重建为 206 个单父提交。两次只连接重复祖先、文件内容未变化的合并节点被跳过，其余集成快照逐一保持原 Git tree。之后单独提交文档整理，因此主线总提交数会继续增加。

- 原主线顶点：`b04d81d80a92fdf28ce7c27d37e24005e8a8f984`。
- 恢复发布标签关系后的代码基线：`17b11340678c4387b94a36d0a30d3dabf75cc4dd`；首次整理对应 `65f38cfb`，两者文件内容相同。
- 原始完整历史保存在标签 `archive/main-before-cleanup-2026-10-22`，包含原功能分支的细粒度提交和合并关系。
- [新旧提交映射](history/main-rewrite-map.tsv)记录全部 208 个原集成节点。`rewrite` 表示保留同一文件快照；`skip-identical-tree` 指向内容相同的前一个新节点，不代表删除了功能。
- 新提交正文的 `Original-Commit` 指向原集成提交；PR 和旧 CI 仍属于原 SHA，不能冒充新 SHA 的检查结果。
- 首次整理保留了原发布标签，导致它们不在新主线的祖先中；后续已按下节恢复六个版本的关联。三个专项开发分支仍保持原引用。

```powershell
# 核对重写前后的代码快照；应没有差异
git diff --exit-code archive/main-before-cleanup-2026-10-22 17b11340 --

# 需要原始开发细节或旧 CI 对应源码时
git log archive/main-before-cleanup-2026-10-22 --graph --oneline
git show <original-commit>
```

这次整理改变提交身份与呈现顺序，不改写历史验收结果，也不把专项分支能力算作已经合入主线。

## 发布标签

`v0.1.0` 至 `v0.6.0` 已重新关联到 `main` 可达的发布节点。每个目标的 Git tree 与原标签完全一致；这些 Release 的名称、说明和二进制附件保持原样，不把更新的源码重新标记为旧版本。`v1.1.0` 是当前产品版本，指向包含本节发布说明的 `main` 提交。

| 标签 | 主线可达提交 | 发布内容概要 |
| --- | --- | --- |
| `v0.1.0` | `e969d893` | 双语项目指南与 MIT 许可 |
| `v0.2.0` | `c2f7eb1e` | C#、独立 Player 与发布流程，修复 Player 模板长路径 |
| `v0.3.0` | `b6759bf2` | 2D 制作能力、编辑器交互、Hub 状态隔离与 Windows 扩展路径 |
| `v0.4.0` | `8071d64d` | 托管工具链、Web 脚本与编辑器服务拆分 |
| `v0.5.0` | `0cf7db30` | 资源拖放与场景性能修复 |
| `v0.6.0` | `454f13b5` | 0.6.0 发布基线；编辑器图片场景卡顿与面板开销 |
| `v0.7.0` | `ba336028` | 0.6.0 之后的播放、像素风、Linux、Vulkan 与静态 3D |
| `v0.8.0` | `11dc684e` | CMake 桌面构建统一、RHI 能力集与三端 MSAA / Vulkan 深度 resolve、C# 图形能力查询、3D 物理容量旋钮、Web 存档持久化与系统级性能优化 |
| `v1.0.0` | `d68ea54c` | 多玩家输入、场景实例与样条、导航、粒子图和 Managed Web 链接修复 |
| `v1.1.0` | 本记录所在提交 | 编辑器自动化 Workflow v2、205 个工具与 Web RPC 扩展 |

## v1.1.0 发布说明

- 桌面编辑器新增工具发现、组件名称解析、事务与批处理、异步任务、视口采集和诊断接口。
- 自动化覆盖地形、开放世界、导航、时间轴、音频、特效和 Shader Graph 等工作流。浏览器端独立扩展了发现、校验和组件配置接口。
- 保留 v1 通信协议和现有项目、场景、存档格式。配套使用 Skills v1.1.0 和同版 Player 模板，原生模块按 `TomCat-1.1.0` 重编译。

## v1.0.0 发布说明

- 输入动作支持按玩家分配设备、加入和重连。PathVillage 示例展示场景实例、样条和跨区域导航。
- 编辑器支持粒子图编辑和植被烘焙。Web 编辑器与托管宿主共用源文件清单，补齐导入预设和数据资产草稿的实现。
- Managed API 从 v6 升至 v7。请使用同一版本的编辑器、托管程序集和 Player 模板重新打包，并针对 `TomCat-1.0.0` 重新编译原生模块。

## v0.8.0 发布说明

TomCat v0.8.0

本版整合了 0.7.0 之后的跨平台能力收敛、CMake 构建统一、Vulkan/OpenGL/WebGL2 多采样渲染、3D 物理容量可配置化、Web 存档持久化及多项编辑器与运行时性能优化。版本常量以 `TomCat/src/TomCat/Core/Version.h` 为准。

### 主要新增与改进

- **构建体系统一**：Windows 与 Linux 桌面构建统一到 CMake，移除旧 Premake 配置；Linux 端补齐 5 项共享回归测试（共 23 项 CTest）。
- **RHI 能力集与三端 MSAA**：扩展 `DeviceCapabilities` 显式上报多采样、浮点目标、计算着色器、异步拾取等能力；Vulkan 1.2 实现多采样 Framebuffer 与 `vkCreateRenderPass2` + `VkSubpassDescriptionDepthStencilResolve` 深度 resolve；OpenGL 与 WebGL2 均实现多采样 resolve 与按脏标记避免重复 blit。
- **C# 图形能力查询与严格 UTF-8**：新增可选 `TomCat.GraphicsApiV1`（`GraphicsSystem.BackendName` / `DeviceName` / `Capabilities`）；统一托管侧 UTF-8 严格解码；修复 `Input.MaximumGamepads` 遵循宿主上限及 `ScriptDomain` 清单版本常量化。
- **3D 物理容量与音频能力**：新增 Physics3D 容量旋钮（`WorkerThreads`、`MaxBodies`、`MaxBodyPairs`、`MaxContactConstraints`），支持 `ProjectSettings.json`、TCPAK `TP32` 载荷与编辑器 `Project Settings > 3D Dynamics > Capacity & Threading` 界面配置，并在超限/耗尽时输出可读日志；音频新增 `IAudioDevice::SupportsStreaming()` 显式能力查询与降级告警。
- **Web Player 存档持久化**：浏览器 Player 将 `/UserData` 挂载到 IndexedDB（兼容 Emscripten IDBFS 布局），支持启动恢复、按帧落盘、关闭排队 flush、排除原子写入临时文件与跨会话恢复，并由 Chromium 回归 `Web/tests/web-persistence.cjs` 验证。
- **性能与跨平台稳定性**：涵盖 Vulkan RenderPass 合并与资源延迟回收、OpenGL 异步 PBO 悬停拾取、UI 文本布局缓存与 IME 跳过、资产增量重导与异步快照、POSIX 原子写入 `fsync` / `getpid` 与按时间戳命名的 Linux 崩溃报告。

### 验证与边界

- 合入主线前，Windows、Linux（23 项 CTest）与 Managed Web 三套云端 CI 已全部通过。
- 原生模块需针对 `TomCat-0.8.0` 重新编译；持久化格式策略仍为仅读写当前版本，升级前请备份项目。
- Web 目标仍为实验性；Linux 覆盖 X11/XWayland（Wayland 原生后端与完整 Editor 发行包仍在后续范围）。

## v0.7.0 发布说明

TomCat v0.7.0

本版把 0.6.0 之后进入主线的桌面播放、像素风、Linux、Vulkan 和静态 3D 收成同一产品版本。版本常量以 `TomCat/src/TomCat/Core/Version.h` 为准。

### 改进与修复

- Windows Player 支持四种窗口模式和原生或固定分辨率，并把所选纹理嵌为游戏图标。
- 像素风相机按输出分辨率整数对齐；像素运动可在输出分辨率上吸附；信箱合成盖过场景深度和后处理。
- Windows 游戏导出播放可替换的启动影片，画面居中，再淡入已准备好的场景。
- 2D 场景支持逐刚体重力和旋转光圈转场。
- 内置 Noto Sans SC 作为 CJK 回退字体；音频增加 MP3 导入。
- 脚本增加类型化 World.Find、可分离协程、向量运算符，以及显示模式、测试参数和模拟按键。
- 没有被场景引用的资源可用 AlwaysPackage 打进包；Player 构建报告包成员和纳入路径。
- Inspector 和 Cook 校验带类型的场景引用。
- 没有 OpenGL 4.6 的 Windows 驱动回退到 OpenGL 4.5。
- 发行打包选择钉住的 .NET 10 SDK，而不是机器上更新的 SDK。

### 验证与边界

[Regressions #258](https://github.com/chnnasn/TomCat_Engine/actions/runs/46102956183) 在 `c529239` 通过。该提交是本发布说明的父提交，覆盖的是说明写入之前的代码。

[Protected Release #39](https://github.com/chnnasn/TomCat_Engine/actions/runs/46105062694) 在同一代码上完成 Enigma 打包，`dist\TomCat.exe` 为 294.1 MB，SDK 收尾通过。随后打包版 Editor 用相对路径构建 PhysicsPlayground 的自检失败，诊断为 TCSP0015：现场编译的候选程序集没有 `TomCat.Generated.ScriptManifest`。工作流日志只有这句诊断，没有编译器当时的警告。

因此这次 Release 不附带新的 `TomCat.exe` 与 `TomCatHub.exe`。需要可下载的编辑器时继续使用 v0.6.0 的附件。原生模块需针对 TomCat-0.7.0 重新编译。仅支持当前格式，升级前备份项目。

### 下载与升级

本标签发布源码。二进制、校验和第三方声明会在打包自检通过后随新的发布补上。

## 历史发布节点

`v0.3.0` 的原发布快照未出现在首次整理的第一父链中，因此补回独立发布节点，并将其作为原 2D 制作能力集成节点的第二父提交。主线已有节点的文件快照均未改变；这一处集成关系保留版本来源，第一父链仍按功能集成顺序阅读。

[标签映射](history/release-tags.tsv)记录原标签对象、原提交、新提交、树对象及备份标签。原标签对象保存在 `archive/releases/v0.x.0-before-cleanup`；补回发布关系前的主线保存在 `archive/main-before-release-tags-2026-10-22`。原始发布附件和旧 CI 中嵌入的提交号仍对应原源码，不能当作新 SHA 的回归结果。

```powershell
# 已发布版本均应列出；按版本号排序
git tag --merged main --list 'v*' --sort=version:refname
git describe --tags --match 'v[0-9]*' main
```

版本常量仍以 `Version.h` 为准；`git describe` 在未发布提交上会带提交距离，并不表示已发布新版本。

## Linux 合入主线（2026-10-22）

[9a9a303a](https://github.com/chnnasn/TomCat_Engine/commit/9a9a303a56893d50eb02a6280603324a6741f9cc) 在发布历史修复后的 `dc684bc8` 上集成 Linux 支持。`dev_linux` 基于首次整理的旧主线 `26b6b11a`，因此只重放其后的 8 个功能提交，再创建合并提交；第一父提交保持为 `dc684bc8`。

| `dev_linux` 原提交 | 主线重放提交 |
| --- | --- |
| `3df618f6` | `b888c1de` |
| `65e06bf4` | `db741016` |
| `5d738fa8` | `9a67ef36` |
| `808226cb` | `48589ab1` |
| `6b1c8ec9` | `d1e541dd` |
| `db4f32c2` | `9077a040` |
| `5944026b` | `f86e9648` |
| `2b6d2308` | `a13f30a5` |

`git range-diff 26b6b11a..2b6d2308 dc684bc8..a13f30a5` 的 8 项均为相同补丁。
合并时主线原有的项目历史、项目状态、提交映射及发布标签映射文件保持原样；14 个远端 tag 对象指向不变，6 个发布 tag 仍是主线祖先。本文随后补记此次集成，原发布映射保持不变。

`dev_linux` 分支仍保留原引用 `2b6d2308`，其功能已进入主线，但原提交 SHA 不会成为新主线祖先。后续 Linux 开发应基于当前 `main` 创建新分支；具体能力和验收证据见 [Linux 指南](LINUX.zh-CN.md)与[项目状态](PROJECT_STATUS.zh-CN.md#验收记录)。此次合并没有创建新发布版本，`v0.6.0` 仍对应原发布快照。

## 已有克隆如何同步

旧 `main` 与新 `main` 的 SHA 不兼容。先保留本地工作，不要直接把旧主线 `git pull` 合并回新主线。没有未提交改动时，可以保留旧分支再重建本地跟踪分支：

```powershell
git status
git fetch origin
# 仅更新本次重新关联的六个发布标签，保留其他本地标签
git fetch origin '+refs/tags/v0.1.0:refs/tags/v0.1.0' '+refs/tags/v0.2.0:refs/tags/v0.2.0' '+refs/tags/v0.3.0:refs/tags/v0.3.0' '+refs/tags/v0.4.0:refs/tags/v0.4.0' '+refs/tags/v0.5.0:refs/tags/v0.5.0' '+refs/tags/v0.6.0:refs/tags/v0.6.0'
git switch main
git branch -m archive/local-main-before-cleanup
git switch -c main --track origin/main
```

若本地有未提交修改，先提交或另行保存；若有未推送提交，从保留的旧分支选取自己的增量，逐项移植到新主线并验证。不要对包含旧主线历史的专项分支直接整段合并。


## 2026-11-13 静态 3D 集成

来源为 `dev_opengl3D` 的 `cc2a2001`，独立功能增量基线为该分支此前合入的 `aa5911e9`。历史整理后的主线与来源分支没有共同祖先，因此在 `203f74c3` 上应用 `aa5911e9..cc2a2001` 的功能增量，再合并兼容分支。主线后续的 RHI、Vulkan、Linux、脚本、格式和编辑器拆分功能参与逐项整合。

3D 绘制使用共用 RHI，包含深度附件采样、渲染状态恢复和 HDR 上传。模型导入通过 Assimp，Windows 包含运行库，Linux 静态链接。Mesh Renderer 使用 schema 2，两个示例场景的 Camera 更新到主线 schema 4。HDR Artifact 采用格式编号 7，沿用既有压缩纹理编号。构建与回归入口见 [3D 指南](OPENGL_3D.zh-CN.md)。

集成提交为 `c17ed085`，兼容修复为 `fc1b1e6e`。后者通过 Windows Release、Linux Debug/Release 和 Managed Web 三端 CI，再以合并提交接入 `main`。源分支 `dev_opengl3D` 保留 `cc2a2001`，本次按功能增量迁移，原分支提交 SHA 与整理后的主线祖先关系独立。验收范围与运行链接见 [项目状态](PROJECT_STATUS.zh-CN.md#验收记录)。
