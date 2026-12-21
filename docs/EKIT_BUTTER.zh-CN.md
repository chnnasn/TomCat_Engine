# TomCat 主线集成 ekit 和 Butter 2D

## 交付范围

交付分支为 `codex/ekit-butter`，基线为拉取时的 `origin/main`（`d6be5433`）。保留主线的 CMake、编辑器、Player、Jolt 3D 和场景格式。ECS 和 2D 物理各有一个实际运行的后端，不需要配置开关。

`dev_ekit`（`c6784dd4`）和 `dev_butter`（`f39996cc`）共享旧版 Premake 基线，与当前主线没有共同 Git 祖先。两者的合并提交 `03725aff` 保存在本地 `codex/ekit-butter-premake`。主线按功能移植，避免带回旧编辑器、旧格式和构建系统。旧版物理回归的 57 项结果单独计数。

| 依赖 | 主线集成版本 | 交付方式 |
| --- | --- | --- |
| [ekit 1.0.0](https://github.com/chnnasn/ekit/tree/3c1a98aead23dfae96c0f62ec838922180ffdcdd) | `3c1a98a` | 头文件和 MIT 许可随仓库提交 |
| [Butter](https://github.com/chnnasn/Butter/tree/616e9130e151b016c3638fc905b1485d57ebf9ec) | `616e913` | Git 子模块，使用 physics2d |
| Jolt Physics | 5.5.0 | 沿用主线，负责全部 3D 物理 |

## 实现与兼容性

1. [SceneWorld](../TomCat/src/TomCat/Scene/SceneWorld.h) 使用 ekit 的分页稀疏组件池。按需注册组件，交集遍历从最小池开始，逆序读取。遍历期间延迟执行增删操作。池扩容保留既有引用，交换删除后须重新获取受影响的组件。运行时 UI 布局缓存随 World 持有。
2. 实体用完整的 ekit 索引和代数校验。场景、Prefab、物理回调和持久化引用继续用 UUID。GPU 拾取使用独立整数，读取时再次验证实体是否存活。单个场景生命周期内不复用拾取编号，长时间频繁生成和销毁实体时需关注映射表内存。
3. 组件构建、更新和销毁信号驱动 3D 增量同步。反序列化接管临时 World 前断开原监听，完成后重新绑定。插件和宿主通过宿主分配的类型编号共享存储。此处依赖 ekit 内部的类型编号接口，更新依赖时必须复验 DLL 加载、卸载和重载。
4. **原生模块 ABI 从 2 升至 3**。Entity 布局和注册表类型已变化，旧 DLL 需用本分支 SDK 和同一工具链重新编译。使用过 EnTT 专有接口的模块需迁移源代码。C# 接口和场景序列化版本未因本次替换升级。
5. [Physics2D](../TomCat/src/TomCat/Physics/Physics2D.h) 将主线刚体、圆、盒、瓦片碰撞体和距离、旋转、焊接关节映射到 Butter。每步对清醒动态刚体补上质量乘以重力加速度乘以重力缩放差值。保留场景碰撞矩阵、事件去重、步后回调和运行时局部重建。CCD 用薄墙高速撞击测试验证，不承诺与旧求解器逐帧一致。
6. 桌面、Web、Linux CI 和发布清单移除旧库引用。Web 托管发布不再链接独立 2D 物理归档。性能分析脚本读取 `Physics Butter Step`。

## 构建与复验

在 Windows x64、VS 2022 C++ 工具链、.NET 10 SDK 和 CMake 环境下，在仓库根目录执行。第一次切换基线建议使用干净的构建目录。

```powershell
git submodule update --init --recursive
cmake --preset windows-x64
cmake --build build/windows --config Release --target tc_apps tc_tests
ctest --test-dir build/windows -C Release --output-on-failure
./Scripts/Test-ReleaseScripts.ps1
./Scripts/Run-Regressions.ps1 -Configuration Release
```

重点复验 `PhysicsRegression` 的高速薄墙、实体槽位复用、重力切换和三类关节，`Physics3DRegression` 的增量同步，`Renderer3DRegression` 的拾取，以及 `ModuleSdkRegression` 的跨 DLL 组件访问。完整脚本还运行托管回归、实际 Player、CoinRunner、模块打包和编辑器自动化。

## 本地验收记录

Windows x64、VS 2022、Release、OpenGL。以下结果来自本分支的主线移植版本。

| 范围 | 结果 |
| --- | --- |
| 依赖 | 逐个核对 ekit 的 23 个头文件和 LICENSE，Git 对象与上游一致。Butter 子模块提交与锁定版本一致 |
| 完整 Release 流程 | `Run-Regressions.ps1` 通过。Editor、Player、Hub、CLI 编译成功，托管当前和旧版 Physics3D 表均通过 |
| 物理 | `PhysicsRegression` 输出 86 项通过，含新增的薄墙、槽位复用和重力缩放用例。`Physics3DRegression` 输出 46 项通过 |
| 渲染和编辑 | OpenGL GPU 回归、3D 编辑器、场景迁移、编辑器恢复及自动化工作流通过 |
| 运行和发布 | 真实 Player 脚本执行、CoinRunner 存档与损坏恢复、模块打包和 `Test-ReleaseScripts.ps1` 通过 |
| 模块回滚 | 完整脚本中通过。另用 CTest 单跑时，损坏 DLL 夹具触发系统等待。仅在测试进程中禁止加载错误弹窗，保留回滚检查，重建后单跑通过 |
| 最终独立复验 | `ctest --test-dir build/windows -C Release --output-on-failure` 全部 17 组通过，耗时 116.18 秒 |

未在本轮验证 Linux、WebAssembly 浏览器运行、Vulkan 专项或 Debug 构建。

## 发布前与回退

- Linux 和 Web 分别按 [Linux 指南](LINUX.zh-CN.md) 和 [Web 指南](../Web/README.zh-CN.md) 构建。浏览器重点验证脚本碰撞回调、场景加载和拾取。Windows 的结果不能代替这些平台的验收。
- 性能对照使用同一台机器、相同关卡和固定步长，分别记录基线与集成版的实体创建、随机组件访问、密集堆叠、关节链和多方向射线的 P50/P95、峰值内存及碰撞事件数。当前适配器的射线和 AABB 查询遍历碰撞体，尚未证明大型关卡的性能收益。
- 如果出现实体串用、回调丢失或关卡行为不可接受，保留故障场景和日志，切回基线 `d6be5433`，重新初始化子模块，在独立构建目录重新编译宿主和 ABI 2 插件。不要混用两个版本的模块或 Player 模板。主线分支本身未改动。
