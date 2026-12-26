# Night Station 夜间车站

用 TomCatInut 打开 [Project.tcproj](Project.tcproj)，加载 [NightStation.tomcat](Assets/NightStation.tomcat) 并播放。首次打开需要导入模型并编译 C#。本示例默认使用兼容画质。已有 Player 用户画质覆盖仍然优先。兼容画质下只提交前 16 盏灯。

## 操作

| 按键 | 效果 |
| --- | --- |
| 空格 | 在导演未接管时切换跑步和站立。列车和灯组继续移动 |
| M | 开关步态检索。用 `Gait.tcmotiondb` 的速度和短程轨迹样本选择站立、行走或跑步，写入原混合树的 Speed 参数。导演接管期间暂停检索 |
| T | 播放六秒的近景和全身镜头，动画轨暂时接管角色。结束后恢复控制 |
| 1、2、3、4 | 分别启用 16、17、64、256 盏局部灯。场景另有一盏方向光 |

角色从站台前方斜跑上台阶，到按钮前停止并伸手。角色碰撞使用 CharacterController3D。跟随镜头、列车和灯组均由场景驱动。列车和灯组使用独立的 [Arrivals 时间轴](Assets/Arrivals.tctimeline)，八秒循环一次。

### 修改动画

打开 [Locomotion 控制器](Assets/Locomotion.tccontroller) 的 Pose Graph。Speed 驱动 Idle、Walk、Run，Spine 子树叠加呼吸动作。两个连续的 Foot Placement 节点共享骨盆修正。Aim IK 指向站牌，Reach 驱动右臂 Two Bone IK。目标使用示例场景中的实体 ID，复制到其他场景后需要重新绑定。

Animator 的 Root Motion Target 可选 Legacy Transform、Character Controller 或 Script。选择脚本模式时，在角色上实现 `IRootMotionReceiver.OnRootMotion(in RootMotionDelta motion)`。每个物理步由一个接收者消费世界空间增量。角色控制器模式要求正的统一缩放，显式 Move 优先。手动骨骼覆盖在图求值后执行。

### 修改渲染

在项目设置的 Rendering 页修改默认画质。Preview 与 Debug 只用于编辑器预览。可查看分块密度与溢出、法线、缩小后的深度、原始和滤波后的 GTAO，以及 SSR 置信度。Player 的 `--quality 0` 至 `--quality 3` 会保存用户选择，依次为兼容、标准、高、极高。设置环境变量 `TC_FORWARD_PLUS_CPU=1` 可强制使用 CPU 分块路径进行对照。

## 自动化验证

[RTX 5060 Laptop 实测记录](VALIDATION.zh-CN.md) 包含六组负载的耗时、显存、进程内存和回归范围。

### 验证步态检索

在打包后的 Player 目录运行以下命令。

```powershell
.\TomCatPlayer.exe --headless --frames 3000 --fixed-delta 0.016666667 --test-arg motion-qa
```

[SprintSignals.cs](Assets/SprintSignals.cs) 每 30 帧切换一次目标速度，依次传入 0、2、6。检查日志中的 `[Station] selected clip=`，应依次选中 [Gait.tcmotiondb](Assets/Gait.tcmotiondb) 中的站立、行走和跑步片段。[联合回归脚本](../../Scripts/VerifyGameplaySamples.py)会核对三个片段的句柄和顺序。样例把匹配速度写入现有 Animator 混合树的 `Speed` 参数，尚未烘焙骨骼姿态特征。

### 无 GPU 的检查

在仓库根目录可用以下命令。第一条模拟异常退出、超时、启动保护和损坏的帧记录。第二条在 Visual Studio 开发者终端中编译独立的边界测试，第三条只运行这个 CPU 测试。

```powershell
python -B Tests/RenderSafetyRegression/test_benchmark.py
cl.exe /nologo /utf-8 /EHsc /std:c++20 /Fo:build/RenderSafety.obj /Fe:build/RenderSafety.exe Tests/RenderSafetyRegression/RenderSafety.cpp
./build/RenderSafety.exe
```

已有结果可以离线复核，无需启动 CLI、Player 或图形设备。下例读取最近一份 Vulkan 混合负载的 CSV。请在运行结束后执行，短测需要同时指定原来的 `--frames` 和 `--warmup`。

```powershell
$capture = Get-ChildItem build/NightStationMetrics/combined-vulkan-*.csv | Sort-Object LastWriteTime -Descending | Select-Object -First 1
python -B Scripts/BenchmarkNightStation.py --analyze $capture.FullName
```

同名 JSON 存在时，`RootAndPoseMs` 先按帧累加根运动准备和骨骼姿势更新，再计算中位数与 P95。只统计测量区间内两个阶段都存在且没有丢弃采样的帧。默认完整压测的 JSON 最多覆盖其中 236 帧。内存 `delta` 为测量区间末次与首次采样之差，负值表示减少。单次差值不能证明或排除泄漏。

### GPU 压测保护

曾出现系统级图形故障的设备应暂停 GPU 验证。CLI Cook、隐藏窗口和 Renderer3DRegression 的 `--station`、`--lighting` 均可能初始化图形设备。帧率和内存保护不能阻止驱动或系统崩溃。

脚本 [BenchmarkNightStation.py](../../Scripts/BenchmarkNightStation.py) 默认拒绝启动。只有显式传入 `--allow-gpu` 才能 Cook 或运行 Player。需要通过 `--cli` 和 `--player` 指定新版 CLI 和已部署依赖的 Release Player。脚本在临时项目中设置 1920×1080、高画质、关闭垂直同步。默认仅运行一轮 OpenGL station，实际帧率上限 15 FPS，`--fps` 可选 1 至 30。固定模拟步长仍为 1/60 秒。每轮运行 1504 帧，统计第 301 至 1500 帧，最后四帧用于等候 GPU 查询和截图。CPU 帧耗时包含限帧等待，不能直接与此前无限帧成绩比较。

脚本将带时间戳的结果写到 `build/NightStationMetrics`。连续 60 秒没有 CSV 进度、超过总时限、子进程异常、记录不完整都会中止整组。Cook 的总时限为 180 秒。启动时独占创建 `build/NightStation.guard`，仅所有步骤正常结束才自动移除。系统重启后仍会拒绝新的脚本任务。先确认没有遗留任务、核对中断原因并保存诊断信息，再决定是否手动清理标记。保护范围仅限本脚本与使用 `--benchmark-fps` 的 Player。

### 监控口径

通过 `--expect-device` 指定显卡名称片段，大小写需与驱动报告的名称一致。Vulkan 通过 `TC_VULKAN_DEVICE` 筛选设备。OpenGL 通过 `TC_OPENGL_DEVICE` 在上下文初始化时核验设备，无法匹配则停止，系统显卡偏好仍然有效。脚本同时复核每轮日志。发现 Vulkan 校验错误或设备丢失时，脚本会中止后续轮次。每轮的 `.log`、`.csv`、`.json` 和截图使用相同的基本文件名。

短测可通过 `--frames` 和 `--warmup` 指定总帧数和预热帧数。总帧数最多 1800，预热后至少保留 5 帧。脚本始终从统计中排除末尾四帧。短测用于检查能否启动、记录和正常退出，性能对照仍使用默认的 1504 帧。

Player 使用 `TC_PLAYER_FRAME_CSV` 指定输出路径。压测模式要求文件可写，按限帧数每隔约一秒采样并刷新一次。每批行共用一次内存快照。GPU 时间或内存值为负代表查询不可用。JSON 只保存最后 240 帧的详细跟踪。

| 字段 | 含义和压测停止条件 |
| --- | --- |
| TrackedBytes | 引擎跟踪的资源分配量，不能用于推断驱动驻留显存 |
| WorkingSetBytes、PrivateBytes | 进程工作集、Windows 私有提交量，任意一项达到 4 GiB 即停 |
| AvailableBytes | 系统可用物理内存，低于 1 GiB 即停 |
| LocalGpuBytes、LocalGpuBudgetBytes | Windows DXGI 各适配器中本进程预算占比最高的本地内存用量和对应预算，达到 85% 即停 |

Windows 压测在关键计数器不可用或适配器列表发生变化时也会停止。Linux 只检查工作集和系统可用内存。每秒采样无法捕获所有瞬时峰值。

| 负载 | 内容 |
| --- | --- |
| station | 可玩示例，1 名角色、256 盏局部灯 |
| actors | 32 名始终更新的角色、每人 100 个动画节点，禁用局部灯 |
| combined | 同样的 32 名角色，启用 256 盏局部灯 |

额外动画节点共享运动采样器，不增加网格顶点影响数。所有用例都保留方向光、物理、列车、相机及屏幕效果。修改资源后需要重新 Cook。仅在包与当前源码匹配时使用 `--reuse-packages`。

场景生成器以 Cinematics 的 Sprint 场景为基础。执行 `Advanced2DRegression.exe --write-station <输出文件>` 会覆盖指定文件，建议先写入 build 目录再比较差异。
