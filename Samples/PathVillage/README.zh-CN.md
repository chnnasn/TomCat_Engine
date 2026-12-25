# PathVillage 可玩样例（v1.3 实施与验证）

本样例对应 [PATH_VILLAGE_INTEGRATION_PLAN.zh-CN.md](../../docs/PATH_VILLAGE_INTEGRATION_PLAN.zh-CN.md)（v1.3），贯穿验证以下链路：

1. **只读样例保护（I0）**：回归测试在每次独立的临时目录中拷贝并验证工程副本，绝不修改 `Samples/PathVillage` 源文件。
2. **可交互滑门 Prefab 与 F6 独测（I1）**：`Door.tcprefab` 包含可见门框、平移门板、碰撞体与 `DoorController`，支持玩家 WASD 移动、`E` 键交互、锁定/解锁/重置与 `F6` 隔离测试。
3. **同模板重复房间实例（I2）**：`SceneInstanceManager` 接入 `Scene` 运行生命周期，将同一份 `VillageRoom.tomcat` 实例化为 `village/a` 与 `village/b`，独立脚本/物理、按 `PlacementKey` 恢复状态，卸载 A 后旧句柄与旧命令失效。
4. **Spline 路径、跟随、事件与 Prefab 放置（I3）**：`SplinePathComponent` 支持场景持久化、Scene 手柄编辑、`SplineFollowerComponent` 真实控制器移动、半开区间跨点事件以及真实 `.tcprefab` 实例化。
5. **无额外摄像机 UI 地图（I4）**：`MapAnchorComponent`、`MapMarkerComponent` 与 `UIMapViewComponent` 在 `RuntimeUI` 中直接绘制底图、路线、状态图标与边缘箭头并支持点击反查，零新增场景相机。
6. **可选 ScriptableObject 配置（E4）**：默认无需 SO 即可运行；`Assets/Data/DoorConfigA.tcdata` / `DoorConfigB.tcdata` 演示动态菜单创建、独立草稿编辑、Play 只读隔离与打包后按 `AssetHandle` 读取。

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

> 说明：自动化回归覆盖算法、序列化、只读样例校验、Cook 与包内加载；编辑器实机交互与独立 Player 图形窗口通关需按 v1.3 第 07 章另行运行 `TomCatInut.exe` 与 `TomCatPlayer.exe` 并分别记录结果。
