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

双击 [Locomotion.tccontroller](Assets/Locomotion.tccontroller)，双击 Locomotion 节点，或从状态详情进入 **Edit Blend Tree**。拖动折线图游标查看实时权重。选中 Sprinter 后可在 Game 中预览动作。修改阈值和相位偏移后点击 Save。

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

## 五轨示例 Encore

打开 [Encore 场景](Assets/Encore/Encore.tomcat) 后按 Play，或双击 [Encore 时间轴](Assets/Encore/Encore.tctimeline) 并选择 Six Second Sprint。第 3 秒附近，角色向右移动、转身，Music 轨播放提示音。第 6 秒释放镜头和局部变换。原来的 Sprint 仍是入口场景。

### 动作与相机

- 在 [Stride 控制器](Assets/Encore/Stride.tccontroller) 中打开 Locomotion。选中 Tree 40，点 **Edit child tree**。X 为 Speed，Y 为 Direction。点击二维图改变预览位置，观察权重，再点 **Root tree** 返回父树。
- 新建树时先选 X，Y 选择另一个 Float 或 **+ New Float for 2D**。每个点的 XY 组合须唯一。切回 1D 前要先消除重复 X。通过 Child 切换动作与同一控制器中的子树。嵌套共享父树相位，单树最多 32 项，展开后最多 8 层和 256 项。不能循环引用。Timeline 关键帧驱动根树 X，其他参数取控制器默认值。游戏中用 Animator.SetFloat 分别驱动两个参数。
- 在 Skeletal Animator 勾选 **Root Motion** 并设置 **Root Bone Index**。使用带位移的动作和正确的模型骨骼索引。每个运行时固定步提取根骨骼局部平移和旋转，循环时补上端点差。物理刚体、角色控制器、骨骼挂接或时间轴接管时停用提取。该选项默认关闭。
- 透视机位打开 Follow，绑定实体后开启 Orbit。Radius 是世界单位，Azimuth 和 Elevation 使用度，Orbit Speed 使用度每秒。Offset 移动环绕中心，Look At 可另设瞄准点。Shake Amplitude 控制相机平面位移幅度，Shake Frequency 使用 Hz。镜头轨取时间轴绝对时间，反向定位可复现同一取景。

### 时间轴

- **Audio** 直接选择声音资产，使用独立的 Music 声部，无需绑定 AudioSource。Source in、淡入和淡出以 tick 计。支持重叠交叉淡化、音量、循环、暂停和运行时定位。当前解码为驻留 PCM，定位从对应采样帧创建声部。适合短音效，长音频会增加内存和解码开销。编辑器预览保持静音。
- **Transform** 绑定到场景实体。在片段上移动游标并添加关键帧，编辑局部位置、欧拉角度和正缩放。关键帧之间线性插值，重叠片段间旋转用四元数插值。轨道退出时恢复接管前的局部变换。物理对象和骨骼挂接不可由此轨驱动。
- **Solo** 只让选中独奏的轨道参与求值，可多选，Mute 优先。信号同样遵守。**Edit lock** 保留轨道播放和选择，禁止拖移、裁剪、删除和内容编辑。静音、独奏与锁定状态随资产保存，影响运行时的静音和独奏需要 Apply。
- 信号在下一次托管 FixedUpdate 或 Update 入口按批次分发。预览中改变绑定后，退出再进入预览即可重建快照。

详见[技术方案与验证记录](../../docs/CINEMATICS_PLAN.zh-CN.md)。
