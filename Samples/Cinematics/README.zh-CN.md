# Six Second Sprint

这个示例包含一名带骨骼的机器人、两台虚拟相机、一棵 1D 混合树和一段六秒演出。模型和三段循环动作都保存在 [Sprinter.gltf](Assets/Sprinter.gltf) 中。

## 播放示例

用当前源码构建的编辑器打开 [Project.tcproj](Project.tcproj)，打开 [Sprint.tomcat](Assets/Sprint.tomcat)，按 Play。Game 视图会从全身镜头切到近景，再回到全身镜头。Console 中的 `[Sprint]` 来自 [SprintSignals.cs](Assets/SprintSignals.cs)。

| 时间 | 画面与输出 |
| --- | --- |
| 0 秒 | Wide，60°，Idle |
| 1 秒 | Walk |
| 2 秒 | Wide 与 Close 各占一半，48°。Speed 为 4，Walk 与 Run 各占一半 |
| 3 秒 | Close，36°，Run。发送一次 Peak |
| 6 秒 | Director 结束，Wide 和基础 Animator 恢复控制，发送 Finished |

脚本的中点读数使用上一帧发布的镜头。固定 60 Hz 下预期为 48°。可变显示帧率下，首个超过 2 秒的 Update 可能读到略早的镜头。

## 调整镜头

选择 Wide 或 Close，修改 Virtual Camera 的 Follow、Offset 和 Fov Degrees。点 **View in Game** 临时预览选中的机位，再次点击退出。Close 关闭 Allow Gameplay，因此只有镜头轨会主动选中它。主相机上的 Camera Brain 控制游戏切镜时间和曲线。未挂 Brain 的场景沿用原来的 Camera。

正交跟随保留机位 Z，Dead Zone 表示视口宽高的比例。Pixel Perfect 开启时接管正交尺寸。Follow 与 Look At 的目标必须存在且在层级中启用。

## 调整混合树

双击 [Locomotion.tccontroller](Assets/Locomotion.tccontroller)，双击 Locomotion 节点，或从状态详情进入 **Edit 1D Blend Tree**。拖动折线图游标查看实时权重。选中 Sprinter 后可在 Game 中预览动作。修改阈值和相位偏移后点击 Save。

新建时将 Controller 的 Target Kind 设为 Skeletal，新增状态并点 **Create 1D Blend Tree**。每个叶子使用模型内动作名或 Skeletal Clip 子资产。阈值必须互异，相位偏移属于 [0, 1)。Cycle 是树的周期秒数。仅使用树时保存为 v3。游戏逻辑仍通过 `GetComponent<Animator>().SetFloat("Speed", speed)` 驱动。

## 编辑 Timeline

双击 [Sprint.tctimeline](Assets/Sprint.tctimeline)，或通过 Window → Animation → Timeline 打开面板并选择资源。选择绑定的 Director，点击 Preview 或 Play 后在 Game 视图查看。拖动时间尺、点前后帧按钮、滚轮缩放或中键平移。拖动片段主体可移动片段，拖两端可裁剪。预览使用场景副本，目标运动冻结，不派发信号。

- 选中镜头轨上的片段，切换 Camera 槽位。相邻片段的重叠区自动混合。空档由游戏接管。
- 选中动画片段，检查来源、Tree ID、淡入淡出和参数键。键的 Local tick 相对片段起点。时间单位为每秒 60000 tick。
- 选中信号轨，在游标处添加标记。标记由 Director 实体上的脚本订阅。Seek 不补发信号，Skip 的结束参数为 true，Stop 不发完成通知。
- 新建资源用 Project → Create → Timeline。先创建轨道和槽位、配置片段并 Apply，再在场景对象的 Timeline Director 上指定资产，绑定 Brain、Virtual Camera 和 Skeletal Animator。保存场景以持久化绑定。共享资产的改动会影响所有引用它的 Director。

## 构建与验证

Windows x64 使用已有 CMake 构建目录。从仓库根目录执行以下命令。CLI 需要当前版本的 Release 托管程序集。

```powershell
dotnet build Managed/TomCat.Managed.slnx --configuration Release
cmake --build build/windows --config Debug --target TomCatInut TomCatCLI TomCatPlayer Advanced2DRegression SpriteAssetRegression
./build/windows/bin/Debug/Advanced2DRegression/Advanced2DRegression.exe
./build/windows/bin/Debug/SpriteAssetRegression/SpriteAssetRegression.exe
./build/windows/bin/Debug/TomCatCLI/TomCatCLI.exe cook --project Samples/Cinematics/Project.tcproj --output build/Sprint.tcpak
```

独立运行需包含托管宿主、.NET 运行时和引擎资源的 Player 目录。用 `TomCatPlayer.exe --package <包路径> --headless --fixed-delta 0.016666667 --frames 365 --screenshot Sprint.png` 可复查结束画面。示例原始资产和打包结果分别管理。

## 当前范围

实现了首期 1D 骨骼混合、三轨 Timeline 和单个主相机的 Brain。信号在下一次托管 FixedUpdate 或 Update 入口按批次分发。拖动 Timeline 不会重放物理、脚本或音频。预览中改变绑定后，退出再进入预览即可重建快照。

当前未提供 2D 混合树、嵌套树、Root Motion、轨道相机、震屏、音频轨和 Transform 曲线。轨道独奏和编辑锁、全量本地化、性能矩阵及跨平台验证仍待补充。
