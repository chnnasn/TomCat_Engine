# 2026-12-09 性能优化实施与实机验收

**本轮剩余项已补充实现并通过对应功能回归；整体“打开项目无长卡顿”验收仍未通过。** 实机发现打开阶段计时之后的首帧还有 7–12 秒 CPU 阻塞，不能用 `totalToEditable≈0.15–0.31s` 宣称项目已经流畅可用。

## 本轮实现与边界

| 原编号 | 实现 | 仍有的边界 |
| --- | --- | --- |
| 1 | 常驻脚本轮询只在主线程复制注册表索引，文件枚举、stat、哈希在后台；发布时核对源码列表；显式 Build/Play 保留强检查 | 列表快照仍为 O(N)，轮询不是文件系统通知；临界同时间戳修改仍由显式强检查兜底 |
| 5 | CoreCLR 引导及入口解析移到后台，主线程发布运行时；增加 generation 核对和失败诊断 | 程序启动窗口仍同步等待打开流程；程序集/元数据发布仍在主线程，本机冷进程发布可达约 67ms；场景实例化和首帧资产加载仍同步 |
| 6 | 文件监控触发的 Scene/Prefab/Material 依赖解析在独立快照上运行，发布前验证注册表、图版本、源文件 stat；持久化在后台并纳入 Shutdown 等待 | 注册表增量应用、图复制/比较、发布前 stat 在主线程；手动强验证、部分导入元数据发布仍保留同步路径，没有证明百万资产下预算达标 |
| 10 | 管线兼容键由真实 RenderPass 描述导出，不再只靠固定模板假设；不支持的多子 Pass、resolve、MSAA 等明确拒绝 | 当前仍只实现单子 Pass、单采样模板；新增能力须扩展描述和回归 |
| 11 | 绘制、拷贝、呈现、GPU 剔除屏障限定为实际生产/消费阶段；增加队列/槽位/设备等待耗时与屏障计数 | 使用的仍是全局内存屏障，未实现每资源/每子资源状态跟踪；图像布局仍大多为 GENERAL；初始化图像转换仍有保守目的阶段 |
| 15 | 输入、IME、绘制共享不可变布局快照；精确比较布局相关标量，直接写组件、层级、虚拟列表、DPI/视口变化会失效 | 不是 O(1) dirty-bit 系统，仍扫描 O(N) 状态；中途变更必须重建，不能承诺任何情况下“一帧只建一次”；每 Scene 只保留一个视口快照 |
| 16 | 温缓存音频通过有完整性校验的文件范围加载，不分配整份产物；运行时声源和单次播放后台准备，保留暂停/停止/参数；不支持流式时后台降级 PCM | 冷导入仍使用原 importer 的完整解码；显式同步加载接口保留；设备启动、首次预读环缺数据仍可能等候，尚未证明最坏延迟为零 |

另修复实机暴露的跨帧项目切换问题：资产库切换前，用干净的内部空场景解除旧场景引用，防止后续配置/引导帧拿旧句柄查询新资产库。新场景真正加载后再替换占位场景。

## 固定负载基线

- 历史基线：`092b01881e18d57a92c59325339c285d3d0712dd`，即上一轮性能提交之前。
- 中间版本：`d18387143220050773567ca20778c58e797e5ad7`，即本轮开始版本。
- 本轮版本：本次提交中的实现；二进制与测试源码 SHA-256 见 [manifest.json](manifest.json)。基准二进制在最后增加资产分析埋点/Editor 占位场景修正前构建；对应基准的 UI/渲染热路径相同。
- Windows x64 Release，NVIDIA GeForce RTX 5060 Laptop GPU，1280×720，VSync 关闭、隐藏窗口、关闭多窗口和验证层；每场景预热 30 帧、测量 200 帧，每后端三次。
- 下表使用追加的**交错旧/新版本**测试，避免将相隔较久的运行直接视为严格 A/B。数值是三个独立运行统计量的中位数，单位 ms；末列包含结尾 GPU drain。

| 后端 | 场景 | P50 旧 → 新 | P95 旧 → 新 | 含 drain 均值 旧 → 新 |
| --- | --- | ---: | ---: | ---: |
| opengl | draw2d | 0.706 → 0.722 | 1.777 → 1.744 | 1.355 → 1.329 |
| opengl | hover | 2.210 → 1.000 | 5.240 → 1.323 | 2.515 → 1.348 |
| opengl | resize | 0.865 → 0.815 | 6.090 → 6.041 | 1.687 → 1.576 |
| opengl | ui_static | 5.121 → 3.049 | 5.670 → 3.485 | 5.211 → 3.185 |
| opengl | ui_mutating | 5.070 → 4.679 | 5.574 → 5.287 | 5.159 → 4.754 |
| vulkan | draw2d | 0.560 → 0.363 | 0.778 → 0.734 | 0.632 → 0.484 |
| vulkan | hover | 0.567 → 0.371 | 0.716 → 0.736 | 0.638 → 0.460 |
| vulkan | resize | 2.182 → 1.772 | 2.695 → 2.196 | 2.252 → 1.823 |
| vulkan | ui_static | 5.321 → 3.125 | 5.808 → 3.544 | 5.351 → 3.178 |
| vulkan | ui_mutating | 5.270 → 4.998 | 5.800 → 5.830 | 5.332 → 5.185 |

静态 1000 控件场景 P50 约下降 40–41%；OpenGL hover P50 约下降 55%；Vulkan draw2d P50 约下降 35%。这是**特定隐藏窗口工作负载**，不能外推到整个 Editor 或用户项目的 FPS。Vulkan 动态布局的 P95 没有明显改善。

最初顺序复测的动态 UI P50 曾升至 OpenGL 10.07ms / Vulkan 8.88ms，并出现更长尾延迟；追加交错复测恢复至约 4.68/5.00ms。没有确认环境波动的具体来源，因此保留全部顺序与交错原始样本，不把异常数据删除，也不承诺稳定尾延迟已经解决。`current-*` 只作为中间观测，不当作与交错组同条件的严格增量收益。

[原始 CSV](raw/) · [逐轮 P50/P95/P99/max/drain](summary.json) · [可复跑程序和分析脚本](../../../Tests/PerformanceBaseline/README.md)

## 实际 Editor 打开与切换

用真实 `TomCatInut.exe`，分别在 OpenGL/Vulkan 新进程中打开 ModelImportAndRendering，再与 PhysicsPlayground 往返三轮。项目磁盘缓存已经预热；没有清空用户 Library，因此这里的“新进程”不是“冷磁盘缓存”。两后端都完成入口场景加载，场景路径非空、dirty=false，修正后的日志没有旧资产句柄缺失查询。

| 后端/目标 | 三轮打开阶段中位 ms | 最长主线程阶段 ms | 单次状态请求最长等待 ms |
| --- | ---: | ---: | ---: |
| OpenGL / 模型项目 | 147.7 | 54.1 | 6920.0 |
| Vulkan / 模型项目 | 308.7 | 115.8 | 11968.1 |
| OpenGL / PhysicsPlayground | 97.8 | 61.1 | 65.3 |
| Vulkan / PhysicsPlayground | 243.9 | 199.9 | 192.2 |

这些是本轮绝对值，**没有旧 Editor 同条件打开基线，不能声称 OpenProject 提升了某个百分比**。状态请求包含主线程调度和本机 HTTP 往返，不能直接等同于单一函数耗时；它揭示打开阶段指标之外仍有长时间不响应。

[OpenGL 状态原始数据](editor-opengl.json) · [Vulkan 状态原始数据](editor-vulkan.json)

## 新发现的首帧瓶颈：最高优先级，未修复

对 Vulkan 重新打开模型项目后的首帧开启 Profiler：第一次捕获 CPU 7527.7ms、GPU 158.1ms；加入细分作用域后另一次捕获 CPU 11742.2ms、GPU 161.5ms，未丢失作用域。

| 细分作用域 | 次数 | CPU 总耗时 ms |
| --- | ---: | ---: |
| Scene 3D Meshes | 1 | 11560.7 |
| Asset artifact load | 73 | 11382.0 |
| Material artifact load and decode | 35 | 6395.7 |
| Mesh artifact load and decode | 1 | 2810.4 |
| AssetManager::LoadTexture | 69 | 2333.4 |
| Model GPU resource creation | 1 | 16.3 |

作用域有包含关系，**不能相加**。证据表明首帧主要耗时落在同步产物加载链，而非模型 GPU 对象创建。`ResolveSharedMeshResource → LoadMesh`、`GetRuntimeMaterial → LoadMaterial` 和 authoring `LoadTexture` 仍可从绘制路径同步进入源文件/依赖校验与 DDC 读取。还没有将其中的哈希、依赖递归、DDC 读取分别量化，不能进一步断言某一种占全部时间。

[初次长帧 trace](editor-first-frame-trace.json) · [细分长帧 trace](editor-first-frame-detail-trace.json)（Chrome trace JSON，可用 Perfetto 查看）

修订后的后续方案：

1. **P0：分开“阶段提交结束”和“首帧可交互”指标。** 新增从请求到首个真实视口帧、主线程 frame max/P95 的记录；保留现有阶段拆分，但禁止以其代替实际可用时刻。
2. **P0：从绘制路径移除同步 authoring 产物加载。** 以项目 generation、资源修订和依赖快照为请求身份，后台完成 Mesh/Material/Texture 的 I/O、强校验和 CPU 解码；缺数据时返回显式 pending/占位状态。复用现有 `LoadMeshAsync` / `LoadMaterialAsync` 的能力，但不能直接把它们的 future.get 放回绘制线程，也不能把 GPU 创建放到任意工作线程。
3. **P0：主线程按预算发布 GPU 数据。** 首先缓存并复用已准备的依赖产物，避免各材质反复走完整加载事务；按字节/时间预算分批创建/上传。目标单次发布 ≤4ms，超大模型拆成可续传块；这是验收目标，不是当前结果。
4. **P1：缩小项目提交停顿。** 对布局/状态持久化先捕获纯数据，后台写盘；程序集解析和元数据准备继续分阶段。保留主线程状态交换以及旧任务 generation 拒绝机制。
5. **验收：** 同机三轮冷/温缓存、两后端、模型项目与 PhysicsPlayground，采集全程帧时间、请求到首帧时间、峰值内存、过期任务丢弃、加载失败、快速切换和关闭场景。要求没有绘制线程的整文件读/哈希；比较 P50/P95/P99/max，不用等待次数为零替代耗时结果。

## 功能验证与交付边界

- [ImporterRegression](performance-assets-regression.log)：全部通过；覆盖图/元数据/源文件过期快照、增删改名、项目切换、DDC 和并发加载。
- [ScriptCompilerRegression](performance-script-regression.log)：全部通过；新增 CoreCLR 后台引导与主线程接管（该次引导约 41.35ms）、错误传播、后台轮询与显式检查覆盖。
- [AudioRegression](performance-audio-regression.log)：通过；范围校验与损坏恢复、等待期间暂停/音量、取消、单次播放回收、不支持流式的后台降级。
- [Runtime UI](performance-ui-regression.log)：通过，包括像素/IME/直接组件写入/层级/虚拟列表/多 DPI。
- [Vulkan RHI](performance-rhi-vulkan.log) 与 [OpenGL RHI](performance-rhi-opengl.log)：通过。Vulkan 开启同步验证；24 次异步提交，显式等待 0，稳态上传分配 0。设备/槽位等待单独计数，不能把前述 0 理解为 GPU 永远不等待。
- [Vulkan 3D](performance-3d-vulkan.log) 与 [OpenGL 3D](performance-3d-opengl.log)：完整回归通过，包括 10k/100k、GPU 剔除、拾取和阴影缓存；功能测试中的计时不是严格跨版本基线。
- Release Editor 构建通过；仍有第三方库缺 PDB 链接警告及已有 getenv 警告。
- 未跑 Linux/Web 实机，未完成逐页 UI 的新一轮视觉验收，本轮也未修改 Hub 设计。

本记录区分“已实现”“功能通过”“性能仍未达标”。首帧同步资产加载、UI O(N) 检查以及主线程提交预算都不能标成已全部解决。
