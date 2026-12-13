# Night Station 夜间车站

用 TomCatInut 打开 [Project.tcproj](Project.tcproj)，加载 [NightStation.tomcat](Assets/NightStation.tomcat) 并播放。首次打开需要导入模型并编译 C#。项目默认使用高画质，旧项目保持原有默认值。

## 操作

| 按键 | 效果 |
| --- | --- |
| 空格 | 在导演未接管时切换跑步和站立。列车和灯组继续移动 |
| T | 播放六秒的近景和全身镜头，动画轨暂时接管角色。结束后恢复控制 |
| 1、2、3、4 | 分别启用 16、17、64、256 盏局部灯。场景另有一盏方向光 |

角色从站台前方斜跑上台阶，到按钮前停止并伸手。角色碰撞使用 CharacterController3D。跟随镜头、列车和灯组均由场景驱动。列车和灯组使用独立的 [Arrivals 时间轴](Assets/Arrivals.tctimeline)，八秒循环一次。

### 修改动画

打开 [Locomotion 控制器](Assets/Locomotion.tccontroller) 的 Pose Graph。Speed 驱动 Idle、Walk、Run，Spine 子树叠加呼吸动作。两个连续的 Foot Placement 节点共享骨盆修正。Aim IK 指向站牌，Reach 驱动右臂 Two Bone IK。目标使用示例场景中的实体 ID，复制到其他场景后需要重新绑定。

Animator 的 Root Motion Target 可选 Legacy Transform、Character Controller 或 Script。选择脚本模式时，在角色上实现 `IRootMotionReceiver.OnRootMotion(in RootMotionDelta motion)`。每个物理步由一个接收者消费世界空间增量。角色控制器模式要求正的统一缩放，显式 Move 优先。手动骨骼覆盖在图求值后执行。

### 修改渲染

在项目设置的 Rendering 页修改默认画质。Preview 与 Debug 只用于编辑器预览。可查看分块密度与溢出、法线、缩小后的深度、原始和滤波后的 GTAO，以及 SSR 置信度。Player 的 `--quality 0` 至 `--quality 3` 会保存用户选择，依次为兼容、标准、高、极高。设置环境变量 `TC_FORWARD_PLUS_CPU=1` 可强制使用 CPU 分块路径进行对照。

## 自动化验证

以下命令在仓库根目录执行。使用已构建的 CLI 和带有匹配的 Managed、dotnet 及着色器依赖的 Release Player。

```powershell
./build/windows/bin/Debug/Renderer3DRegression/Renderer3DRegression.exe --station
./build/windows/bin/Debug/Renderer3DRegression/Renderer3DRegression.exe --lighting
./build/windows/bin/Debug/TomCatCLI/TomCatCLI.exe cook --project Samples/NightStation/Project.tcproj --output build/Station.tcpak
python Scripts/BenchmarkNightStation.py --cli build/windows/bin/Debug/TomCatCLI/TomCatCLI.exe --player build/StationPlayer/TomCatPlayer.exe
```

压测脚本在临时项目中设置 1920×1080、高画质、关闭垂直同步。默认分别运行 OpenGL 和 Vulkan，输出到 `build/NightStationMetrics`。每轮运行 1504 帧，统计第 301 至 1500 帧，最后四帧用于等候 GPU 查询和截图。CSV 通过 `TC_PLAYER_FRAME_CSV` 启用。GPU 时间为负代表查询不可用，TrackedBytes 是引擎跟踪的分配量，不能用于推断驱动驻留显存。JSON 只保存最后 240 帧的详细跟踪。

| 负载 | 内容 |
| --- | --- |
| station | 可玩示例，1 名角色、256 盏局部灯 |
| actors | 32 名始终更新的角色、每人 100 个动画节点，禁用局部灯 |
| combined | 同样的 32 名角色，启用 256 盏局部灯 |

额外动画节点共享运动采样器，不增加网格顶点影响数。所有用例都保留方向光、物理、列车、相机及屏幕效果。可用 `--cases combined --backends vulkan --runs 1` 单独复查。修改资源后需要重新 Cook。仅在包与当前源码匹配时使用 `--reuse-packages`。

场景生成器以 Cinematics 的 Sprint 场景为基础。执行 `Advanced2DRegression.exe --write-station <输出文件>` 会覆盖指定文件，建议先写入 build 目录再比较差异。
