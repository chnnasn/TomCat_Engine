# PathVillage 可玩样例（v1.3 实施与验证）

本样例对应 [PATH_VILLAGE_INTEGRATION_PLAN.zh-CN.md](../../docs/PATH_VILLAGE_INTEGRATION_PLAN.zh-CN.md)（v1.3），贯穿验证以下链路：

1. **只读样例保护（I0）**：回归测试在每次独立的临时目录中拷贝并验证工程副本，绝不修改 `Samples/PathVillage` 源文件。
2. **可交互滑门 Prefab 与 F6 独测（I1）**：`Door.tcprefab` 包含可见门框、平移门板、碰撞体与 `DoorController`，支持玩家 WASD 移动、`E` 键交互、锁定/解锁/重置与 `F6` 隔离测试。
3. **同模板重复房间实例（I2）**：`SceneInstanceManager` 接入 `Scene` 运行生命周期，将同一份 `VillageRoom.tomcat` 实例化为 `village/a` 与 `village/b`，独立脚本/物理、按 `PlacementKey` 恢复状态，卸载 A 后旧句柄与旧命令失效。
4. **Spline 路径、跟随、事件与 Prefab 放置（I3）**：`SplinePathComponent` 支持场景持久化、Scene 手柄编辑、`SplineFollowerComponent` 真实控制器移动、半开区间跨点事件以及真实 `.tcprefab` 实例化。
5. **无额外摄像机 UI 地图（I4）**：`MapAnchorComponent`、`MapMarkerComponent` 与 `UIMapViewComponent` 在 `RuntimeUI` 中直接绘制底图、路线、状态图标与边缘箭头并支持点击反查，零新增场景相机。
6. **可选 ScriptableObject 配置（E4）**：默认无需 SO 即可运行；`Assets/Data/DoorConfigA.tcdata` / `DoorConfigB.tcdata` 演示动态菜单创建、独立草稿编辑、Play 只读隔离与打包后按 `AssetHandle` 读取。

## 操作与运行边界

- 用 WASD 或方向键移动。按 F 从当前位置投影到路径，再按一次恢复手动控制。黄色路线和小地图使用同一组采样点。
- 靠近门后按 E 开关，L 锁定或解锁，K 重置。操作只影响范围内最近的一扇门。重载按房间的放置键和门的模板实体 ID 恢复开关状态，退出运行会清除会话数据。
- 点击小地图设置目的地。默认用 Recast 和 Detour 在当前场景的非动态盒碰撞体上规划路线，角色控制器负责移动。手动移动或按 F 可取消目标。关闭 `UseNavigation` 可恢复直线移动。
- [Village.tcnav](Assets/Data/Village.tcnav) 设置到达距离、重算间隔和停滞重试次数。`Portals` 中的 `From` 和 `To` 指定区域，`Entry` 和 `Exit` 指定通道两侧的落点。`Cost` 必须为正，`Bidirectional` 和 `Enabled` 默认开启。路径不可达时停下，提示 `Path blocked`。手动游玩时按 E 开门，`room-qa` 自动操作房门。独立 Player 使用 `--test-arg nav-qa` 检查是否到达 XZ 坐标 (4, 5)。
- 场景内的玩法命令由 `PlayerMover` 统一读取。标记的 `LookupSlot` 只在对应的发布版本内有效，不能作为持久化实体 ID。
- 在 C# 回调中卸载实例后，实例句柄立即失效。实体和脚本在回调结束后的安全点销毁。

## 验证入口

### 1. 原生自动化回归（隔离副本、不改源工程）
```powershell
cmake --build build/windows --config Release --target PathVillageRegression -- /m
.\build\windows\bin\Release\PathVillageRegression\PathVillageRegression.exe
# 也可在任意目录通过 --sample-dir 显式指定工程路径：
.\build\windows\bin\Release\PathVillageRegression\PathVillageRegression.exe --sample-dir E:\Github\TomCat_Engine\Samples\PathVillage
```

### 2. 无头 Cook 与独立 Player 构建
```powershell
.\build\windows\bin\Release\TomCatCLI\TomCatCLI.exe cook --project Samples\PathVillage\Project.tcproj --output build\PathVillage.tcpak --asset-report
.\build\windows\bin\Release\TomCatCLI\TomCatCLI.exe pak --inspect build\PathVillage.tcpak
```

### 3. 独立 Player 玩法回归（Windows Release）

先构建与当前代码匹配的 CLI、Player 和托管程序集，然后生成模板。在仓库根目录运行以下命令。

```powershell
.\Scripts\Build-PlayerTemplate.ps1 -Configuration Release
.\Tests\PathVillageRegression\RunPlayerSmoke.ps1 -Renderer vulkan
.\Tests\PathVillageRegression\RunPlayerSmoke.ps1 -Renderer opengl
```

脚本在 `build/PathVillageSmoke-*` 中生成样例副本和测试包，检查初始双房间、控制器移动、动态加载、开门后卸载重载、旧上下文拒绝和地图命令送达。它会保留第 60 帧截图和日志，并在画面缺少玩家或门的代表色时报错。修改样例配色、相机或构图时需同步检查取样范围。

此测试通过脚本调用玩法接口。编辑器 F6、真实键鼠操作与图形窗口通关仍需按 v1.3 第 07 章单独验收。

### 跨房间寻路回归

在独立包运行 `.\TomCatPlayer.exe --headless --frames 3000 --fixed-delta 0.016666667 --test-arg room-qa`。控制器会根据 Village.tcnav 的入口和出口前往第一个房间，再经室外路段进入第二个房间。RoomRoute 用场景实例代次验证卸载与复用，等待门扇碰撞关闭、目标房间地板可落脚后才放行。成功日志包含 `streamed rooms=True crossings=2`。运行仓库的 [Scripts/VerifyGameplaySamples.py](../../Scripts/VerifyGameplaySamples.py) 同样会检查这条路线。
