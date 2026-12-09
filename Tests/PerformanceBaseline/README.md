# 固定负载性能对比

通过根目录 Premake 配置生成 `Tests` 工作区，构建 Release `PerformanceBaseline`。从仓库根目录执行：

```powershell
$env:TC_RENDERER='opengl' # 另跑 vulkan；测量时关闭 TC_VULKAN_VALIDATION
Tests/bin/Release-windows-x86_64/PerformanceBaseline/PerformanceBaseline.exe results/opengl-1.csv
python Tests/PerformanceBaseline/analyze.py results --output results/summary.json
```

先创建输出目录。每个版本、每种后端独立运行三次，不能同时编译或运行其他回归。每种负载预热 30 帧、记录 200 帧，1280×720，隐藏窗口，VSync 关闭，ImGui 多窗口关闭。`resize` 在八种尺寸间交替。

- `draw2d`：32 次 flush，每次 64 个 Quad。
- `hover`：相同绘制，加一项异步拾取请求；不支持时走同步读回。
- `resize`：每帧调整目标尺寸，再绘制相同批次。
- `ui_static`：1000 个 UIImage，输入与绘制阶段布局一致。
- `ui_mutating`：输入后直接修改一个 RectTransform，再绘制，检查安全失效路径成本。

CSV `frame >= 0` 是包含 Tick/隐藏窗口呈现的单帧墙钟耗时。`-1` 为末尾 GPU drain，`-2` 为 200 帧加 drain 的总耗时；分析脚本同时输出 P50/P95/P99/max 和含 drain 的平均值。P95/P99 采用 nearest-rank，P50 采用中位数。

此程序源码保持兼容 `092b018`，同一份测试源码分别链接不同版本的引擎。第三方依赖必须相同。它不能替代 Editor 页面验收、OpenProject、文本/IME、大场景 GPU 时间戳或音频延迟测量，也不能把隐藏窗口耗时等同于用户的可见窗口帧率。

2026-12-09 原始记录与边界见 [性能验收记录](../../docs/performance/2026-12-09/README.md)。
