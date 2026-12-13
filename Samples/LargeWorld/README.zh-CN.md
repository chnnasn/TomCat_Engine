# 7×7 分区与地形示例

## 在 Scene 里用 Set Height 挖坑

1. 在 3D 工程中停止播放，选择 **GameObject → 3D Object → Terrain**。编辑器会创建整张棋盘格地面，自动选中并附加独立的 **Terrain Collider**。已有地形可以在 Hierarchy 中选中后，回到 Scene 按 F 聚焦。
2. 在 Inspector 的 Terrain 工具栏选择第二个图标 **Set Height**。新地形初始高度为 0 米。将 **Height (m)** 设为 **20**，点击 **Flatten All**，把整张地面抬到 20 米。该操作会覆盖已有起伏。只想抬高一部分时，直接在 Scene 局部刷到 20 米。
3. 将高度改成 **5**，**Strength** 设为 **1**。在抬高的区域左键点按或拖动，笔刷中心会降到 5 米，形成 15 米深的坑或沟，边缘平滑过渡。用第一个工具 **Raise / Lower** 时按住 Shift 可逐渐降低，最低为 0 米。高度相对地形自身原点，以上米数按 Transform 单位缩放计算。
4. **Smooth** 用于平滑坡面，**Paint** 用于涂色。第五个工具 **Settings** 可调整 **Max Height**，默认 600 米，不能调到已有山峰以下。再点一次当前工具退出笔刷。拖动中按 Esc 取消本笔，笔刷启用时在 Scene 用 Ctrl+Z / Ctrl+Y 撤销或重做，最多保留 32 笔。
5. **Ctrl+S** 保存地形和场景。进入 Play 前先保存并等待导入完成。编辑时只在 Scene 预览草稿，运行时的绘制和静态三角形碰撞共用已导出的网格。Terrain Collider 可以独立禁用。

默认尺寸为 512 × 512 米，固定 129 × 129 个采样点，每隔 4 米记录一个非负高度，精度为 1 厘米。网格只有一层表面，没有底面和侧壁。每个 XZ 位置只有一个高度，能制作凹坑和山坡，带洞顶的山洞可用下方的独立体素工具制作。

源数据保存在 `Assets/Terrain/New Terrain.tcsurface`，同名 OBJ 和 PNG 分别为生成的网格和颜色贴图。请一起保留这些文件。复制实体会共享数据，独立雕刻请新建 Terrain。

## 生成 7×7 分区工程

适用于 Windows x64 源码版。先编译 TomCatInut、TomCatCLI、TomCatPlayer、Advanced2DRegression 和 Managed/TomCat.Managed.slnx。脚本依赖 Python 3 和 PyYAML。以下从仓库根目录运行，输出目录必须尚不存在，避免覆盖已有笔刷修改。

```powershell
python Samples/LargeWorld/Generate.py build/WorldRoute
python Samples/LargeWorld/CheckTerrain.py build/WorldRoute/Assets/Terrain
build/windows/bin/Debug/TomCatCLI/TomCatCLI.exe cook --project build/WorldRoute/Project.tcproj --output build/WorldRoute.tcpak
```

脚本复用 Cinematics 的相机、脚本和网格序列化模板，调用 Advanced2DRegression 的 `--write-terrain` 生成四块地形，其余 45 格为平地。默认工具路径对应 Debug，可传 `--tool` 指定其他构建。工程包含常驻 Root 和 49 个独立场景，均显式加入 BuildSettings。修改格坐标或句柄时需同步修改 [WorldRoute.cs](WorldRoute.cs) 的映射。

## 用 Scene 笔刷制作体素地形

1. 在 3D 项目打开可编辑场景，保持停止播放。打开 **Window → Voxel & Tile Terrain**，默认模式为 **Voxel (Scene)**。点击 **Create Voxel Terrain**，编辑器会在原点创建地形，选中它并将 Scene 镜头对准地形。每次创建都会生成独立资源。
2. 在 Scene 视图移动鼠标，圆环显示笔刷在命中表面切平面上的大小。左键拖动 **Add** 堆土、**Dig** 挖空，按住 Shift 临时互换。先堆起山体，再用右键旋转到侧面，逐笔向山体内部挖掘即可保留洞顶。中键平移，滚轮缩放。关闭 **Scene brush** 可恢复普通选择和变换工具。
3. **Smooth** 平滑密度场，**Flatten** 在笔刷范围内靠近指定局部 Y，**Paint** 涂草地、泥土、岩石或雪的调色板颜色。半径使用地形局部单位，默认比例下 1 单位为 1 米。笔刷只拾取正在编辑的地形，其他场景物体不会遮挡拾取。
4. 松开左键完成一笔，Esc 取消当前笔。Scene 聚焦且笔刷启用时 Ctrl+Z / Ctrl+Y 撤销或重做，也可以用面板中的 Undo / Redo。保留最近 32 笔。**Save terrain** 只保存地形资源，**Ctrl+S** 同时保存地形和场景。切换到 Play 前请保存，Play 使用已导出的网格。
5. 重开工程后在 Hierarchy 选择 **Voxel Terrain**，在 Terrain 面板点击 **Edit selected terrain**。复制地形实体会共享同一份资源。若要独立雕刻，请再次创建。不要单独移动或改名同名的三个文件。

体素源文件为 `Assets/Terrain/Voxel_*.tcvoxel`，保存三维密度和颜色索引。当前固定为 41 × 29 × 41 个采样点，间距 1 米，外层为空，底部保留一层实体。编辑器用 Surface Nets 生成平滑表面，使用同名 OBJ 作为 Mesh Renderer 和静态 Mesh Collider 3D 的输入，PNG 存放四种颜色。运行时无需执行笔刷或生成地形。草稿只在 Scene 预览，保存前不更新碰撞。当前按整块重建，未实现体素块拼接和分块重建。

## 在编辑器里使用 7×7 示例和旧高度图

1. 打开生成的 Project.tcproj，打开 Assets/Root.tomcat 并播放。相机依次到达 (0,0)、(1,0)、(0,0)、(−3,−3)、(3,3)、(0,0)。每个目标先请求覆盖范围内的格，准备完成才移动相机。Console 的 arrived 表示到达，settled 记录延迟卸载后的数量。
2. Window → Runtime Scenes 显示已加载场景、排队量、失败数、估计缓存量、峰值发布时间和回收次数。首帧未加载的网格在就绪之前不可见。
3. 停止 Play，打开 Window → Voxel & Tile Terrain，选择 **Heightmap (tiles)**。左键在俯视高度图上拖动。Raise / Lower 抬降，Smooth 平滑，Flatten 压到指定米数，Paint 在草地、泥土、岩石、雪四种颜色间涂绘。半径单位为采样格，1 格为 4 米。Esc 取消当前笔，Undo / Redo 在面板内操作，最多保留 32 笔。十字线是四块共享边界。保存前的修改只存在当前工程的面板草稿中，切换项目或关闭编辑器前先保存。
4. 点击 Save tiles，等待导入完成，打开 Cell_0_0.tomcat 等分区或再次播放。源数据在 Assets/Terrain/World.tcterrain，派生网格和颜色贴图为 Tile00 到 Tile11 的 OBJ 与 PNG。不要手改派生文件，重新导出会覆盖它们。Reload 会询问是否丢弃草稿。源文件被外部改写时禁止覆盖。
5. 在其他工程里复用时，每个 TileXZ 以 (256X,0,256Z) 放置，比例为 1。Mesh Renderer 使用对应 OBJ，Albedo 选择对应 PNG 并启用贴图，静态 Mesh Collider 3D 选择同一 OBJ 并关闭 Convex。示例已完成这些绑定。LOD 由现有锁边网格简化器生成，碰撞取原始三角形。导入后重启 Play 检查碰撞。

## 在自己的游戏里接入

[WorldPartition](../../Managed/TomCat.Managed/WorldPartition.cs) 由常驻脚本创建。每帧调用 Tick，传入期望的世界位置与 deltaTime。Ready 表示活动半径内清单列出的场景都已合入，不能用来判断 GPU 上传完成。采用 XZ 向下取整，默认每格 256 米，活动半径 1，保留半径 2，默认宽限 5 秒，示例设为 0.5 秒。只卸载本实例请求并确认加载的场景。场景异步请求串行，其他脚本切场期间暂缓。地图外的目标会报错。

给每个世界使用独立 SaveData 槽。SetState 接收作者分配的稳定对象 ID、所属格和字符串数据，GetState 取回。Activated 回调可按对象 ID 恢复进度或按删除标记隐藏物品。卸载前自动 Flush，失败会保留脏区并重试。宿主停用时也应 Flush。示例记录 ID 42 的路线检查点，重启打印上次记录后从原点重新回放。游戏自行定义状态格式与恢复逻辑。

## 扩展面板

[ModuleSdk.h](../../TomCat/src/TomCat/Module/ModuleSdk.h) 在宿主表末尾提供可选 RegisterPanel。模块入口检查 Editor 宿主、Size 和函数指针后注册。ID 由字母、数字、下划线和短横线组成，宿主加上模块命名空间。重名返回 ModuleStatusRejected。若模块初始化需要整体回滚，入口应在失败时返回非零。宿主在卸载 DLL 前移除窗口记录，Player 和工具拒绝面板注册。

[TestModule](../../Tests/TestModule/src/TestModule.cpp) 演示 World Monitor。按照[模块发布指南](../../docs/MODULE_PUBLISHING.md)加载后从 Modules 菜单打开。宿主提供选择对象 ID、场景数、资源统计与 Text、Button，回调只在窗口可见时执行。不得持有帧指针或跨帧调用 UI。

## 无图形设备的回归

使用带有私有 dotnet、对应 Managed 和 Packages 的 Player 运行目录。测试会写入示例游戏的 LargeWorldRoute 存档。首次运行可去掉报告命令的 --require-restore，第二次开始检查跨进程恢复。

```powershell
$env:TOMCAT_E2E_PLAYER_HEADLESS = '1'
$env:TC_WORLD_CSV = (Join-Path (Resolve-Path build).Path 'route.csv')
$package = (Resolve-Path build/WorldRoute.tcpak).Path
build/WorldSmoke/TomCatPlayer.exe --package $package --headless --frames 1650 --fixed-delta 0.016666667 > build/route.log 2>&1
python Samples/LargeWorld/Report.py build/route.csv build/route.log --require-restore
Remove-Item Env:TOMCAT_E2E_PLAYER_HEADLESS, Env:TC_WORLD_CSV
```

最后 11 个场景包含 Root、中心 3×3 和仍处在保留圈的 (2,2)。UpdateMs 是 Player 层更新至场景提交结束的墙钟耗时，包含 CommitMs。ActivationMs 为最近一次激活统计。PrivateBytes 每 60 帧采一次。无窗口模式不进入绘制与 GPU 发布，无法证明真实帧率、显存或可见首帧。渲染测试需另行记录后端、设备和 Present。

## 2026-12-13 本机验证

在 Windows x64 Debug 编辑器的 OpenGL Scene 中，用独立工程 `build/SurfaceBrush/Project.tcproj` 验证了新建 Terrain、整体抬高、Set Height 刷沟、撤销、重做和保存。该工程通过 Cook。导出网格的 16,641 个顶点高度均与源数据一致，共 32,768 个三角形。Physics3DRegression 另用测试地形验证了高度下限、保存与加载、20 米地面与 5 米坑底的物理射线命中，以及禁用 Terrain Collider 后的行为。

在 Windows x64 Debug 编辑器的 OpenGL Scene 视图里，用本机独立工程 `build/VoxelBrush/Project.tcproj` 验证了创建地形、Add、Ctrl+Z、Ctrl+S、关闭重开、Edit selected terrain 和 Dig 长拖。保存后关闭 Scene brush，沟槽和草地颜色在目视检查中保持一致。示例只包含地形，打开工程后请切到 Scene 标签。该场景通过 Cook，渲染与静态碰撞引用相同的网格句柄。Advanced2DRegression 检查了洞顶、空腔、洞底、法线方向、五种笔刷、数据往返、无效数据和网格导入。未在 Vulkan 上重复交互测试，未在 Play 中验证洞内碰撞。

基于 `0fd82ed8` 加当前工作区改动。Windows x64 原生 Debug、.NET 10 Release。编辑器、CLI 和 Player 编译通过。Managed、Advanced2DRegression、Physics3DRegression、ModuleSdkRegression 和 ImporterRegression 的 `--streaming-only` 专项通过。未运行完整 ImporterRegression。

示例 `build/WorldRoute4` 的 50 个场景和脚本通过 Cook。CheckTerrain 对照源数据检查了四块地形 16,900 个采样点的高度、权重总和、UV 采样位置和颜色，另对比 260 对共享边界的高度、法线和颜色。此检查针对导出的 OBJ 和 PNG，未验证屏幕画面或简化后的 LOD 接缝。

用修正 UV 后的 `build/WorldRoute4.tcpak` 连续启动三次，每轮 1,650 帧，固定步长 1/60 秒，Graphics=0。三轮均从存档读回上次终点，按顺序到达六个检查点，远端稳定后仅保留 Root 和四个格，返回后共 11 个场景，结束时无待处理请求。CSV 和同名日志仅保留在本机 build 目录。

| 文件 | Update P50 (ms) | P95 (ms) | P99 (ms) | 最大 (ms) | 采样峰值 Private MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| route-7.csv | 0.655 | 3.615 | 12.288 | 75.169 | 70.65 |
| route-8.csv | 0.658 | 3.293 | 13.285 | 71.065 | 70.68 |
| route-9.csv | 0.642 | 3.364 | 12.861 | 68.852 | 70.69 |

三轮最慢更新均发生在场景数从 17 降至 16 时，当帧 CommitMs 仅 0.40–0.74 ms。卸载前的 SaveData 写入仍在主线程同步执行，需单独计时才能确认其影响。长帧问题仍在。短路线不能证明内存长期稳定。未复测历史编辑器冷启动、5,000 实体压力场景、图形后端、编辑器交互和长时间驻留，不能据此推算相对历史数据的提速幅度。

## 当前边界

- 默认 4 个并发渲染准备任务，网格、材质和编辑器纹理发布合用 2 ms / 8 MiB 软预算，已打包纹理沿用独立发布队列。单个资源允许超预算并计数。缓存按估算大小与引用淘汰，默认目标 256 MiB。估计未覆盖嵌入模型的所有纹理、LOD 和驱动延迟释放。骨骼、音频、自定义 Shader 和部分纹理解码仍存在同步路径。
- 分区沿用 BuildSettings 和现有叠加场景，未生成独立 Cook WorldManifest。保留圈不主动预取。没有自动迁移任意运行时实体、跨区软引用解析或玩家落点安全判定。异步叠加时预备无刚体的非凸网格碰撞，动态及凸形沿用现有路径。
- 分区示例仍使用固定 2×2 共享高度图，每块 65×65 采样，厘米精度。Scene 三维笔刷用于独立的体素资源。两种模式均未提供可扩展材质层、独立 Terrain 运行时组件和碰撞热替换。笔画保存整幅快照，文件逐个原子替换，多文件中断后需从源数据重新导出。
- 插件提供 P1a 面板接口。第三方 Inspector、Scene 输入捕获、通用撤销事务、可取消后台任务和 DLL 热重载尚未开放。
