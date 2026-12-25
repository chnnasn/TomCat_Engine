# PathVillage 可玩样例（v1.2 首版交付验证）

本样例对应 [PATH_VILLAGE_DELIVERY_PLAN.zh-CN.md](../../docs/PATH_VILLAGE_DELIVERY_PLAN.zh-CN.md)（v1.2），贯穿验证以下链路：

1. **Prefab 组合导出与 F6 隔离独测（V1）**：多选门框/门板/触发区导出 `.tcprefab` 副本，自动剥离外部玩家引用为依赖槽；按 `F6` 启动隔离测试环境（含相机/灯光/地面/替身玩家），验证锁门/解锁/开门/重置且不改源关卡与 BuildSettings。
2. **同模板重复房间实例（V2）**：使用 `SceneInstanceManager` 将同一房间模板 `.tomcat` 实例化为 `village/a` 与 `village/b` 两份独立实例，开启 A 门不影响 B 门；卸载 A 后旧句柄与命令失效、B 门保持可用；重建 A 按 `PlacementKey` 恢复状态。
3. **Spline 一期路径与事件（V3）**：开放直线+三次 Bézier 路径、弧长查找表、角色沿线移动（撞墙受阻不提前触发前方事件）、半开区间 `(old, new]` 跨点事件去重，以及保留手工物体的基础实例生成。
4. **无额外摄像机小地图与单层非矩形 UI 裁剪（V4）**：双/三点世界↔UV 标定、无新增场景相机/渲染通道的 32 字节原生批量标记通道（`RuntimeBatchService`）、Liang-Barsky 路线裁剪、圆形边缘箭头反查真实目标 ID，以及 `RuntimeUI` 单层圆/圆角裁剪与超限保守隐藏。
5. **可选 ScriptableObject 配置（E4）**：默认不依赖 SO 即可独立运行；`Assets/Data/DoorConfigA.tcdata` / `DoorConfigB.tcdata` 展示可视化编辑、Play 只读隔离及按 `AssetHandle` 的 `tcpak` 包内读取。

## 自动化验证入口

```powershell
cmake --build build/windows --config Release --target PathVillageRegression -- /m
.\build\windows\bin\Release\Tests\PathVillageRegression.exe
```
