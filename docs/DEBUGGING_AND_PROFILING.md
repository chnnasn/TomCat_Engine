# 调试与性能分析

界面入口核对：2026-09-20 · [文档索引](README.md)

[Profiler 操作演示（2026-09-20）](portfolio/2026-09-20/04-profiler.gif)展示采样、选帧与时间线。

## 编辑器 Profiler

通过 **Window → Panels → Profiler** 打开，或切换 **Window → Layouts → Debugging**。
点击顶部圆形录制按钮开始采样，重现问题后再次点击停止。点击图表选择一帧，使用 `<` / `>`
逐帧查看，**Live** 恢复跟随最新帧。关闭面板会停止采样，已采集数据保留；Clear 清空。
Profiler 默认关闭，不会在后台无限累积数据。

**Profiler Modules** 控制 CPU Usage、GPU Usage、Rendering、Memory 图表的显示，
未接入的 Audio、Video、Physics、UI 等专用模块为禁用项。下方视图可选 **Hierarchy**、
**Timeline** 或 **C# Debugger**；CPU scope 搜索用于表格和时间线过滤。选择 Memory 模块查看内存与资源明细。
标签栏右键菜单可最大化、关闭或添加面板，窗口标题不提供折叠三角。
顶部更多菜单提供 **Clear on Play**、跟随最新帧和 **Export frame trace...**。

- 最多保留 240 帧，每帧最多 512 条 CPU scope，scope 名称最多 160 字节。超出预算的事件数显示在所选帧中。
- CPU 时间线按线程和嵌套深度绘制，悬停显示完整名称、起始时间和耗时；表格按 inclusive 耗时降序排列。嵌套 scope 相互重叠，不能将 inclusive 列直接相加作为整帧时间。
- 自动测量 Scene Runtime Update、Fixed Step、Managed Update / FixedUpdate、Box2D Step、Runtime UI Update、Audio Update、Scene Runtime / Editor Render，以及现有 `TC_PROFILE_SCOPE` / `TC_PROFILE_FUNCTION` 埋点。
- CPU frame 是主循环从输入轮询到 Present 返回的实际耗时，包含 VSync 等待和 Profiler 自身的开销；Delta 是传入该帧的时间步。定位逻辑瓶颈时先检查 `Present / VSync wait`，避免把限帧误判成游戏逻辑卡顿。
- GPU 使用桌面 OpenGL `GL_TIME_ELAPSED` 查询，覆盖主图形上下文的资源发布、场景和编辑器绘制，止于 Present 之前。它不是逐 draw 的 GPU 分析器，可能包含 GPU 队列空闲时间；不能简单地用 CPU 减 GPU 得到“驱动耗时”。独立 ImGui 平台窗口的其他上下文不作为完整 GPU 捕获承诺。
- 查询环有 4 个槽位。仅在 `GL_QUERY_RESULT_AVAILABLE` 为真后读取结果；忙时跳过该帧，绝不等待 GPU。缺失值在曲线上画为零，但明细明确标记 pending / skipped；不支持查询的平台显示 unavailable。
- Draws 统计引擎提交的索引/线段绘制，包含一帧内全部场景视口，排除 ImGui 自己的绘制。Submitted elements 是提交的索引数或顶点数，不是去重顶点数。

**Export frame trace** 将当前有界历史写为 Chrome Trace JSON，可导入兼容的离线 trace 查看器。事件名称进行 JSON 转义；GPU 耗时、帧号、draw 数和丢弃事件数位于帧事件参数中。已有启动参数 `--profile` 的文件采集保持可用；它和面板采集是独立的。Dist 保留按需录制的具名阶段，完整函数级采集使用 Debug / Release。

CPU scope 在开始时绑定帧编号，线程安全地提交到这一帧。跨帧才结束的后台 scope 会丢弃，避免归到下一帧；这个面板适合逐帧分析，不替代长任务、所有线程的完整系统级采样器。

在 GPU Usage 中选中历史帧，可检查 OpenGL 或 Vulkan 后端返回的分段耗时。同名分段合并，最多保留 64 项。查询结果可延后返回，暂无结果时面板显示缺测。搜索框同时过滤分段名称。

Rendering 的 Capture latest 3D graphs 按钮记录点击时最近一次渲染的场景图和帧图。展开后可查看每个 Pass 的 CPU 时间、裁剪原因、屏障和临时资源统计。快照与图表所选历史帧相互独立。当前没有逐 DrawCall 回放。

## 内存与资源占用

选择 **Memory** 模块后，下方详情提供当前进程 working set、private committed、peak working set（Windows，每 0.5 秒刷新），以及引擎资源数量、估算字节和流式加载暂存字节。资源历史曲线保存的是每帧资源快照。Set memory baseline 记录当前值，后续显示差额。Clear baseline 清除对比。历史帧显示纹理、缓冲和附件的估算值。Live render cache 显示实时缓存预算、排队数、执行数、失败数、上次扫描数量和回收字节。预算只统计托管在流式缓存中的资源。

资源统计直接在创建、销毁和成功调整大小时维护，捕获开始前已经加载的资源也会计入：

| 类别 | 计算范围 |
| --- | --- |
| Textures | Texture2D 所有 mip；BC3 使用压缩 mip 字节数，回退解压时使用 RGBA 字节数；包括经过 Texture2D 创建的字体 atlas |
| Vertex / index buffers | OpenGL 顶点/索引 buffer 分配的 payload 大小 |
| Framebuffer attachments | RGBA8 / R32I / Depth24Stencil8 附件，按宽 × 高 × 4 × samples 计，成功 resize 才更新 |
| Texture / font staging | 后台准备好、等待主线程发布的资源字节与任务计数 |

这些是分配 payload 估算，不是显卡驱动报告的驻留 VRAM。统计不覆盖驱动开销、shader program、音频内存、全部 buffer 类型或逐对象托管堆归属。进程内存包含编辑器和 .NET，不能直接解释为场景内存。

建议先让加载任务完成，再设 baseline；执行相同的加载 → 游玩 → 卸载循环，返回同一场景/相同编辑器窗口布局后比较。字体 atlas、资源缓存和 CLR 的复用会保留内存，一次差额不能证明泄漏。观察多次循环中的持续增长，并结合资源活跃数量、pending worker 数判断该查生命周期还是缓存策略。

## C# 断点流程

引擎在 `TomCatInut.exe` 内通过 hostfxr 托管 .NET 10，没有独立的项目脚本进程。当前项目脚本编译器使用 **Release** 配置，但显式关闭 C# 优化并生成 portable PDB，并将 DLL / PDB 一起传给可回收 `AssemblyLoadContext.LoadFromStream`。该设置由脚本编译器控制，与原生 Editor 的 Debug / Release 配置无关。Player 正式构建启用脚本优化；Development Build 保持关闭。两种配置均生成 portable PDB，缓存独立，详见 [生产验收与构建配置](PRODUCTION_ACCEPTANCE.md)。

1. 在编辑器中打开含 C# 脚本的项目，等待 Console 出现编译成功和程序集重载成功消息；旧错误记录不会自动清空。元数据验证阶段已初始化 .NET，无需先运行一次 Play。
2. 使用支持 .NET 10 的 Visual Studio，打开项目脚本源文件。在 **Debug → Attach to Process** 选择 `TomCatInut.exe`；Profiler 的 C# debugger 区显示当前 PID。将代码类型选为托管 .NET / .NET Core（具体文字随 IDE 版本），需要调试 C++ 时可同时选择 native。微软的[附加进程文档](https://learn.microsoft.com/en-us/visualstudio/debugger/attach-to-running-processes-with-the-visual-studio-debugger?view=visualstudio)说明此流程也支持非 Visual Studio 启动的进程。
3. 在 `Update` 或 `Awake` 的可执行语句上设断点，再进入 Play。附加后才进入新的 Play 可以捕捉初始化回调。断点命中后使用 Locals、Watch、Call Stack；继续执行前不要认为游戏的实时帧率仍有意义。
4. 如果断点为空心，在 **Debug → Windows → Modules** 查找当前 `Assembly-CSharp`，检查 symbol 状态。实际产物在项目 `Library/ScriptAssemblies/Build/<build-id>/`；`last-good.json` 标识最后成功构建。DLL 与 PDB 必须来自同一次构建，不要将旧 PDB 与新 DLL 混用。参见[微软符号与源码匹配说明](https://learn.microsoft.com/en-us/visualstudio/debugger/specify-symbol-dot-pdb-and-source-files-in-the-visual-studio-debugger?view=visualstudio)。
5. 编译器将项目根目录映射为 `.` 写入 PDB。如果 IDE 提示缺少 `./Assets/...cs`，定位到当前项目根目录下对应源码。源码应与构建版本完全一致；保存脚本后先停止 Play，等待新编译成功再开始下一次 Play。
6. 项目脚本默认关闭编译优化，便于逐行调试和查看局部变量。引擎托管库仍可使用 Release 优化；调试这些库时可调整 IDE 的 Just My Code 和 JIT 优化选项。

本流程基于当前 DLL/PDB 编译与载入路径，编辑器不会代替 IDE 建立调试会话，也没有内置 C# 单步调试器。托管热重载若报告 load context 无法卸载，应先取消断点/Watch 中对旧对象的长期引用，结束调试并重启 Editor，再继续排查；不要将调试器导致的对象保留直接判为运行时泄漏。


## 源码定位、停止后重载与 VS Code

- 在 Project 中右键 C# 脚本，使用 **Open With...** 选择 IDE 的 `.exe`。Console 双击诊断或点击 **Open source** 会传递文件位置：VS Code 支持行列，Visual Studio 和 Rider 支持行。未配置 IDE 时使用系统文件关联，只保证打开文件。
- 编译错误携带编译器行列；运行时回调异常从 portable PDB 提取第一个可定位堆栈帧。没有符号的异常仍保留完整日志。PDB 中的 `./Assets/...` 会相对当前项目根目录解析。
- 停止状态保存脚本后，编辑器轮询文件变化并延迟合并连续修改，在后台编译。编译成功后刷新 Inspector 元数据并替换下一次 Play 使用的程序集。Play 或暂停期间不替换运行中的程序集；停止后再应用变化。
- 编译失败保留最后成功产物，源码未修正时不反复重试。修正脚本后会再次自动编译；也可使用 **Assets → Compile C# Scripts** 手动重试。存在未编译修改时不启动旧脚本 Play。
- 每次生成脚本工程时同时生成 `Library/ScriptProject/TomCat.code-workspace`，不修改用户的 `.vscode` 文件。安装 Microsoft C# 扩展后用 VS Code 打开该工作区，在 Run and Debug 选择 **Attach to TomCat Editor**，按 Profiler 的 PID 选择 `TomCatInut.exe`，附加后进入 Play。
- 工作区提供项目源码映射；DLL 和 PDB 仍由编辑器编译及载入。配置参考 [VS Code C# 调试文档](https://code.visualstudio.com/docs/csharp/debugging)和[调试器配置文档](https://code.visualstudio.com/docs/csharp/debugger-settings)。

自动回归覆盖编译错误位置、失败后保留旧程序集、修正后后台构建与新字段默认值载入，以及运行时异常源码行号。IDE 跳转和交互式断点命中仍需桌面验收，不能用编译通过替代。

## 回归验证

`ProfilerRegression` 是无需窗口的原生测试，包含有界历史、并发 scope、过期帧隔离、清空后编号隔离、GPU 结果回填、JSON 转义、资源增减和平衡 resize 检查；用假的 OpenGL 入口驱动真实查询环，验证未 ready 时不读结果、4 槽忙时跳过、暂停后排空、销毁查询。它由 `Scripts/Run-Regressions.ps1` 调用。

桌面交互验收：打开面板并 Record，进入/退出 Play，选帧检查嵌套 scope；切换 VSync 观察 Present；暂停后 GPU 最后几帧应继续回填；关面板应停止新增帧；导出 JSON 后检查可解析；调整 Game/Scene 视口，framebuffer 字节应随尺寸变化，返回原尺寸应回到相同数量/估算大小。


## 编辑器面板预算与缓存（2026-10-02）

Profiler 增加 `Panel Project`、`Panel Hierarchy`、`Panel Inspector`、`Panel Console`、`Panel Profiler`，以及目录扫描、快照发布、资源元数据、缩略图解码/发布、搜索索引、层级行布局、脚本字段、日志筛选和性能统计标记。采样仍逐帧记录；Profiler 图表快照以 10 Hz 刷新，选定帧及其 scope 聚合结果复用。

Project 绘制使用后台目录快照和内存资源索引。导入协调器的变更版本触发失效，创建文件夹等本地操作请求刷新；后台每秒补查已访问目录，覆盖空目录、外部重命名及 Packages 变化。目录状态、路径校验在扫描或实际文件操作时读取，常规列表绘制不遍历磁盘。实际移动、删除和拖入仍重新校验路径，不能把显示缓存当作文件操作授权。

Windows 快照通过 `FindFirstFileW/FindNextFileW` 枚举，兼顾单文件打包后的虚拟 Packages。原生目录枚举验收与打包版资源树验收需要分别执行，开发目录中的结果不能替代发行包验证。

Windows 缩略图只运行一个后台读取/解码任务，沿用 64 MiB 源文件、256 MiB 解码预估上限。主线程每帧至多上传一张不超过 512×512 的 RGBA 预览，即至多 1 MiB 像素；这是上传数量/字节预算，不是驱动耗时的硬实时保证。缓存最多 64 张、排队最多 128 项，长期未显示的预览被回收，源文件时间戳和项目代次阻止过期任务覆盖新预览。Inspector 显示源图尺寸，场景纹理和导入配置不受预览分辨率影响。当前单线程 Web 构建按帧延后处理任务，不具备 Windows 后台线程解码能力。

Project 文件行、搜索结果、缩略图网格以及 Hierarchy 展开行使用可见区域裁剪。Hierarchy 保留完整展开顺序供 Shift 多选使用，重命名和选中行可被强制纳入布局。Console 在日志版本或筛选条件变化时才重新复制/折叠/筛选，并继续裁剪可见日志行。Inspector 脚本字段元数据按成功编译版本缓存，项目/场景替换后失效。

Scene/Game 的实际可见状态决定是否绘制 framebuffer。静态编辑场景复用上一帧；相机、分辨率、选中对象、场景历史、活动编辑手势和导入版本变化会请求重绘。粒子、动画预览与自定义材质保守地持续刷新。运行模式的脚本和物理仍逐帧更新，隐藏 Game 只跳过渲染，不暂停模拟。鼠标拾取使用仍有效的 Scene ID attachment。

验证时应分别录制静止场景、相机移动、Inspector 修改、撤销/重做、图片拖入和大量资源滚动。开启 VSync 后总帧耗时可能主要是 Present 等待，应同时比较 `Panel ...` 和视口 scope，而不能把 16.7 ms 全部解释为 CPU 工作。

Scene 画布的左键、中键和右键开始操作时同步面板焦点，标题栏高亮与快捷键路由使用同一焦点；仅悬停不切换焦点。

项目切换在下一次 Update（ImGui NewFrame 之前）执行，避免在菜单/确认框绘制期间重建停靠树。加载布局会清理窗口指向缺失或分割节点的 DockId，保留有效叶节点与自定义面板设置。项目锁还检查进程退出时间，避免诊断工具持有已退出进程句柄时误报项目占用。`EditorRecoveryRegression` 覆盖无效停靠引用和保留进程句柄的退出场景。

2026-10-02 Windows Release 单文件包验收：使用 11 项目的测试副本（2550×1440 图片），在操作停止后导出 240 帧。相对上一轮已修复纹理重复加载的 `final.json`，整帧中位数由 27.282 ms 降为 16.795 ms，P95 由 31.235 ms 降为 26.335 ms；`EditorLayer::OnImGuiRender` 中位数由 25.738 ms 降为 0.328 ms，P95 由 28.838 ms 降为 0.452 ms。新采样中 Project / Hierarchy / Profiler 中位数分别为 0.143 / 0.017 / 0.085 ms；Inspector 未选对象，Console 未显示，不能据此推断其重负载性能。Scene 重绘 1 次，纹理构造 0 次。该结果是同机同项目的交互后静止样本，视角经过用户调整，包含 VSync/系统调度影响，不是固定帧率承诺或大场景基准。

本地证据位于 `build/startup-dark-preview/boxed-image-lag/ui-optimized.json` 与 `ui-comparison.json`（忽略目录）。最终包 SHA256：`63D7FC9B1C8E3B2386F83257CD70B454B478119BEC78C45C752ACFEF137334AF`。打包版已验证项目打开、虚拟 Packages 展开及中键 Scene 焦点同步；原生版另已验证列表压力场景、图片拖入与撤销/重做。EditorRecovery、Profiler、ScriptCompiler 回归和 Web 1×/2× DPI 浏览器冒烟通过。

## 阻塞与分配计数器（2026-12-08）

以下计数器用于对比优化前后的同步等待、重复读取和分配，均为进程内累计值，取差值使用。它们只说明某条路径是否发生，不代表耗时；耗时仍以 Profiler 帧数据为准。

| 计数器 | 读取方式 | 含义 |
| --- | --- | --- |
| 脚本源码哈希 | `ScriptProjectCompiler::GetSourceHashCacheHits` / `GetSourceHashContentReads` | 编辑器轮询命中大小+时间戳签名的次数，及实际读取全部脚本内容的次数 |
| 资源加载校验 | `AssetDatabase::GetLoadSourceContentHashCount` / `GetLoadSourceStatHitCount` | 加载事务中完整哈希源文件的次数，及复用本事务已验证结果的次数 |
| 全量刷新回退 | `AssetDatabase::GetFullRefreshFallbackCount` / `GetLastFullRefreshReason` | 增量刷新回退为整库刷新的次数和最近原因；回退时同时写 Info 日志 |
| 导入批次 | `AssetImportCoordinator::GetReadyChangeCount`、`GetMeshReimportsSkipped` | 待主线程处理的文件变化数（每次 Pump 至多 `MaximumChangesPerPump`，默认 256），及因记录的模型输入未变而跳过的 Mesh 重导入 |
| Vulkan 提交 | `VulkanDevice::SubmissionStats()` | `ExplicitWaitCount`（队列排空）、`PipelineCreates`、`BufferAllocations`、`RenderPassesBegun`、`DeferredReleases` / `DeferredReleasesCompleted` |
| OpenGL 拾取 | `OpenGLFramebuffer::GetAsyncReadbackStats()` | 异步拾取请求、命中和因槽位全忙被替换的请求 |
| 3D 统计 | `Renderer3D::Statistics` 的 `GpuCountsPending` / `GpuCountsWindow` | `GetStats` 不等待 GPU；未完成时给出同一视图最近一次完成窗口的计数。精确值用 `GetStatsBlocking`（仅测试） |
| Runtime UI | `RuntimeUISystem::GetLayoutBuildCount`、`TextLayoutEngine::GetCacheStats` | 布局构建次数；文本排版缓存命中/未命中/条目数（上限 1024） |
| 音频流 | `GetAudioStreamPrefetchUnderrunCount()` | 文件流读取时预读环为空、需要等待工作线程的次数 |

项目打开日志 `[OpenProject]` 额外输出 `firstResponse`、`commitSlice`、`scriptSlice`。CoreCLR 引导在后台执行，运行时状态仍在主线程发布，日志单列两段耗时。`totalToEditable` 目前只覆盖打开状态机，**不含随后首次绘制触发的全部资产加载**，不能用它代表完整的可交互时间。

2026-12-09 的[实施与实机记录](performance/2026-12-09/README.md)包含双后端交错基线、P95/P99/max、原始 CSV、功能回归，以及模型项目首帧 7–12 秒 CPU 阻塞的 trace 与剩余方案。整体无长卡顿验收尚未通过。

`VulkanDevice::SubmissionStats()` 还提供 `DeviceWaitCount`、`QueueWaitMs`、`SlotWaitMs`、`DeviceWaitMs`、`BroadBarriers` 和 `ScopedBarriers`。自动化 `project_open` 可传 `async:true`；`editor_get_status` 返回打开阶段耗时和 pending/error，仍应结合整帧记录检查首帧阻塞。

Vulkan 管线缓存保存在产品数据目录的 `ShaderCache/vulkan-pipelines.bin`，头部的厂商、设备和缓存 UUID 不匹配时丢弃；设置 `TC_VULKAN_PIPELINE_CACHE=0` 关闭持久化。

固定场景基线需要在同一 GPU、驱动、Release 配置、分辨率和项目数据下采集，冷启动和热缓存分别报告。OpenGL 动态上传、Vulkan 几何内存位置、Project 每秒重建索引和 64 项缩略图缓存的成本尚未单独测量。

## 独立 Player 的慢帧与音频诊断

在导出的游戏中运行 Player，传入 `--frame-trace trace.json`。正常退出时会保存最近 240 个已完成帧。用相同构建设置、输入和帧数分别采集基线与复测。下面的 `menu-test` 是 wake_up_Tc 项目提供的选关回放。

```powershell
.\TomCatPlayer.exe --headless --fixed-delta 0.016666667 --test-arg menu-test --frames 240 --frame-trace trace.json --audio-diag audio.json
python Scripts/Analyze-PlayerFrames.py trace.json --baseline baseline.json --top 5
```

从引擎仓库运行分析脚本，或指定其绝对路径。它按整帧 CPU 时间排序，并按相同帧号比较两次记录。主线程上的嵌套计时归入最内层的已识别阶段，未覆盖时间单列。GPU 时间仅在后端返回采样时显示。每帧最多记录 512 个作用域，报告会标出丢弃数。

Build Player 成功后，在 **Package contents** 中输入资源名可查看句柄、最终包条目状态和一条实际入包路径。命令行可用 `TomCatCLI build --asset-report` 或 `cook --asset-report` 配合原有项目参数，在输出中检索同样的信息。`AlwaysPackage` 表示显式入包。C# 源文件由程序集承载，不会出现独立源文件条目。

`--audio-diag audio.json` 每 60 帧及正常退出时记录活动场景中的声源。用配置或运行时音频句柄对照构建报告，再查看播放状态、总线 ID、声源音量和混音后的音量。实体及资源 UUID 采用十进制字符串，便于在 JSON 工具中无损查询。
