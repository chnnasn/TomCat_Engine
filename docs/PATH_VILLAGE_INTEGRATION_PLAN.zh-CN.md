# TomCat Engine 下一阶段实施方案 · 从一扇门到可发布的 PathVillage

**v1.3 · 源码基线 `8688454b` · 实施计划与现状核查**

**下一步先保护样例，再让一扇门真正动起来。** 当前最有用的交付物是一份能在编辑器里制作、能独立测试、能在打包后的游戏中操作的关卡。开发者在同一份 Door Prefab 上完成制作和调试，玩家在 A、B 两个房间中看到各自独立的门，沿弯道行走时能从小地图看到实时进度。

本文是当前排期与概念的统一入口。[v1.1 长期规划](RUNTIME_AND_GAMEPLAY_PLAN.zh-CN.md)保留方案推演，[v1.2 首版提案](PATH_VILLAGE_DELIVERY_PLAN.zh-CN.md)保留早期范围决策。历史文档里的独立 Actor 资产、全功能 RuntimeData、M6 联合验收等不再作为本轮要求。以下“已有”表示在源码中找到入口，“通过”只指具体执行过的测试，“目标”仍须开发或验证。

## 01　统一对象模型与开发边界

```text
一个运行会话，首版同一时刻只有一个活动模拟世界
  └─ 宿主 Scene
       ├─ Player、主摄像机、HUD、路径
       ├─ SceneInstance  village/a  ← VillageRoom.tomcat
       │    └─ Door 实例            ← Door.tcprefab
       └─ SceneInstance  village/b  ← VillageRoom.tomcat
            └─ Door 实例            ← Door.tcprefab

组件与脚本负责行为 → 物理确认实际结果 → 发布标记和路径批次 → UI 绘制
                  ← 输入或交互命令，消费时再次验证目标
```

| 概念 | 本轮采用的做法 | 明确不引入 |
| --- | --- | --- |
| World | 现有场景运行服务管理模拟。新接口明确宿主和会话身份，保留 [C# World](../Managed/TomCat.Managed/World.cs) 现有静态入口 | 独立 SubWorld 类型、并行物理世界或全面重写全局 API |
| Scene / SceneInstance | 完整关卡仍走 SceneManager；同一场景模板多份放置走 SceneInstanceManager | 删除 Additive 去重，或按模板句柄卸载所有房间 |
| Entity / Component | 实体持有组件，MonoBehaviour 承担游戏逻辑；脚本事件复用已有机制 | Actor、ActorBehaviour、.tcactor、第二套实体生命周期 |
| Prefab | 单根、嵌套、变体、覆盖、多选归组导出和 F6 独测。关卡通过组件字段暴露参数 | 单独的 Actor 编辑器、资产导入器和打包链 |
| 程序化生成 | 先用 Spline 生成路灯等内容。确有其他生成器需要时，再把共性抽成可挂载的组件或编辑器脚本 | 为生成楼梯或围栏引入新的对象类型或全局构建回调 |
| RuntimeData | 本轮落实为 RuntimeBatchService 两种固定布局只读批次与受控反向命令。个体状态保留在 ECS、脚本或设置服务 | 第二份可写 Transform、向业务脚本暴露长期裸指针，或承诺零成本 |
| SO | 可视化制作可选配置。默认关卡在不读取 SO 时可运行，配置只初始化实例 | 把 SO 当门状态、地图标记或跨系统通信内存 |
| 保存与撤销 | 场景历史、单文件安全保存、恢复副本、版本检查按现有能力接入 | 为本轮建设全项目多文件原子事务与崩溃恢复引擎 |

## 02　当前证据与仍未接通的环节

本次在独立工程副本和独立临时目录中运行工作区现有 Release 版 PathVillageRegression，退出码 0，共 11 组 PASS。未重新编译，不能据此证明二进制与提交完全一致。六组工具检查为 E9、E1、E8、E7、E4、E5，另五组为 V1、V2、V3、V4、V0/Cook。E2、E3、E6 没有独立通过项。未启动真实编辑器或独立 Player，未测双后端帧时间。

| 环节 | 已核对 | 下一项证据 |
| --- | --- | --- |
| [样例回归](../Tests/PathVillageRegression/src/PathVillageRegression.cpp) | V0 以进程当前目录定位样例，重新保存场景、Prefab、导入设置和 BuildSettings；最后在测试进程内挂载包 | 测试不改制作内容，而且能直接加载作者保存的关卡 |
| [主场景](../Samples/PathVillage/Assets/Scenes/PathVillageMain.tomcat)与[房间](../Samples/PathVillage/Assets/Scenes/VillageRoom.tomcat) | 主场景有相机、灯光、碰撞地面、Player、Canvas 和遮罩。房间的 FrontDoor 使用 HealthComponent 占位 | 主场景启动后确实存在两份可见、可交互的房间，地图有真实内容 |
| [门脚本](../Samples/PathVillage/Assets/Scripts/DoorController.cs) | RequestOpen 直接把进度置 1，现有脚本未驱动门板位姿。测试的门事件不能证明场景中的玩家已能开门 | 按键触发、实际位姿、碰撞响应、计数和图标同时符合预期 |
| [F5/F6 路由](../Editor/TomCatInut/src/EditorLayer.cpp)与[Play 准备](../Editor/TomCatInut/src/EditorLayerPlayMode.cpp) | F5 调用当前 Play 路径；F6 有 Hierarchy 选择时构造隔离场景，无选择时回到普通 Play | 区分项目入口、当前场景与选中对象。不能把已有路由当作任意 Prefab 文档可独测 |
| [场景实例](../TomCat/src/TomCat/Scene/SceneInstanceManager.cpp) | 已有实例映射、代际句柄、外部绑定、卸载和手动状态键值表 | 真实场景启动、脚本与物理激活、状态显式保存与恢复；跨进程存档另验 |
| [SplinePath](../TomCat/src/TomCat/Scene/SplinePath.h)与[UIMapSystem](../TomCat/src/TomCat/Runtime/UIMapSystem.h) | 已有采样、进度、跨点事件、标记投影、线段裁剪和命中算法，尚未找到完整样例运行调用链 | 在实际控制器、UI 绘制及场景序列化路径上观察结果 |
| [RuntimeBatch](../Managed/TomCat.Managed/RuntimeBatch.cs)与[批次服务](../TomCat/src/TomCat/Core/RuntimeBatchBuffer.cpp) | 已有托管借读、finally 释放、命令入队和原生会话接口。未发现完整启动、发布、消费和停止调用链 | 一次 Play、Stop、再 Play 后没有旧命令、旧标记或跨会话借读 |
| [RuntimeUI](../TomCat/src/TomCat/Runtime/RuntimeUI.cpp) | 普通图元已有 CPU 多边形裁剪，圆为 48 段、圆角每角 8 段。Radial360 分支仍可见矩形裁剪调用 | 旋转、缩放、圆外点击、文字、图标、径向填充和路线在两种后端实际显示正确 |

## 03　交付顺序与停止条件

**每一步保留可运行的样例。** 遇到失败先修本步，后续阶段不能靠新增编辑面板或模拟数据代替。建议按下列顺序拆成独立变更，编号为工作包，不代表工期。

| 顺序 | 实际交付 | 通过后能做什么 |
| --- | --- | --- |
| I0 保护源工程 | 回归隔离、只读样例验证、修正测试命令 | 连跑两次不覆盖手工制作的门与关卡 |
| I1 一扇门 | 可见门 Prefab、玩家和交互、隔离测试 | 在编辑器选门按 F6，也能在普通 Play 中开关门 |
| I2 两间房 | 共用运行会话、重复实例、状态与销毁 | A 开 B 关，卸载和重建 A 后 B 仍工作 |
| I3 一条路 | Spline 场景配置、角色跟随、路灯与事件 | 同一条路支持手动和自动移动，碰撞阻挡不会提前触发 |
| I4 一张图 | 可裁剪的 UI 地图、位置与状态图标、点击反查 | 地图随角色和门变化，无新增场景相机 |
| I5 交付与复现 | 真实 Player 包、编辑器制作复现、回归与性能报告 | 换输出目录后仍能运行，另一位开发者能按文档重做关键步骤 |

### I0　第一份变更只保护样例

1. 修改 [PathVillageRegression.cpp](../Tests/PathVillageRegression/src/PathVillageRegression.cpp) 的 main 和 TestV0PathVillageAuthoringAndCookedPackage。使用每次独立的临时工作目录。固定名称的共享临时目录会让两个并行任务互删文件，应改为唯一目录且只清理本次创建的内容。
2. 将从零生成资产与验证真实样例拆成两组。生成测试写在临时夹具里；真实样例测试复制 Project.tcproj、ProjectSettings 和 Assets，直接打开副本，不先重建门、房间和构建清单。不要复制缓存或外部链接。测试失败时保留日志和出错副本位置。
3. 比较执行前后源目录的相对路径及内容摘要，覆盖 .tomcat、.tcprefab、.tcmeta、.tcdata、脚本和工程设置。主动让一份副本缺失门资源，确认测试报错而非重新补齐。并发运行两份、在任意工作目录启动时也应能显式定位输入工程。
4. 修正[样例说明](../Samples/PathVillage/README.zh-CN.md)中的 Release 输出目录与验证范围，区分算法、编辑器、实包。不要使用当前 README 的 Tests 子目录路径。

**修复前的安全复测方法。** 在仓库根目录的 Windows PowerShell 中运行。以下命令适用于当前按工作目录定位样例的版本，假定 Release 回归程序已构建，输出保留在 build 下。请勿从仓库根直接运行当前测试程序。

```powershell
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path -LiteralPath 'build/windows/bin/Release/PathVillageRegression/PathVillageRegression.exe').Path
$run = Join-Path (Resolve-Path -LiteralPath 'build').Path ('PathVillageCheck-' + [guid]::NewGuid().ToString('N'))
$samples = New-Item -ItemType Directory -Path (Join-Path $run 'Samples') -Force
$tmp = New-Item -ItemType Directory -Path (Join-Path $run 'temp')
Copy-Item -LiteralPath 'Samples/PathVillage' -Destination $samples.FullName -Recurse
$oldTemp = $env:TEMP
$oldTmp = $env:TMP
Push-Location -LiteralPath $run
try {
    $env:TEMP = $tmp.FullName
    $env:TMP = $tmp.FullName
    & $exe *> 'regression.log'
    $code = $LASTEXITCODE
    Get-Content -LiteralPath 'regression.log'
    if ($code -ne 0) { throw "Regression failed ($code) in $run" }
} finally {
    $env:TEMP = $oldTemp
    $env:TMP = $oldTmp
    Pop-Location
}
```

### I1　先做一扇门，先不依赖 Spline、地图和 SO

**制作内容。** 给 [Door.tcprefab](../Samples/PathVillage/Assets/Prefabs/Door.tcprefab) 配置可见门框、可移动门板、独立的交互触发区和门板碰撞。建议先用平移滑门，避免首次验证就引入关节。门框碰撞不得横跨开口。主场景放一个有可见地面、相机能看到的测试门，以及确实接收移动输入的玩家。这个临时测试门在 I2 换成房间内实例。

**操作设计。** 建议使用 WASD 移动、E 交互、测试环境单独提供锁定、解锁和重置。由动作映射接收按下边沿，输入框、失焦与暂停不产生重复请求。范围内出现提示；多个门重叠时选最近合法目标，距离相同按稳定键排序。DoorController 管理 Locked、Closed、Opening、Open、Closing 状态，进度基于 dt 与 OpenSpeed 更新。以关闭时局部位姿计算位移，避免逐帧累积漂移。门板使用引擎支持的运动学或受控碰撞更新方式，关闭时遇到玩家先停止或重新打开。

**事件契约。** 统一手动交互和路径触发的开门入口；同一次开门只在完成时发一次 Opened。重复按键、触发区重复进入、不同显示帧率都不能重复计数。实例恢复已打开状态时直接设定姿态和碰撞，不重发奖励或开门事件。

**独测路径。** 复用 [PrefabAuthoringTools](../TomCatEditor/src/TomCat/Editor/PrefabAuthoringTools.cpp) 与 StartIsolatedTestScene。先验证在 Hierarchy 选门根按 F6 的现有路径，确认替身能发出交互或提供明确测试动作。检查 TriggerPlayer 是否在脚本首次使用前绑定。完成后再扩展 Project 选中 Prefab 和无选择当前场景的分支。F5 若仍启动当前场景，先如实标注；完成从另一场景启动项目入口的测试后再称“运行项目”。

**首个演示验收。** 从锁门开始，E 不开；解锁后开门、门板移动、玩家确实通过；再次请求不重复计数；重置后能重现。Stop 后原场景层级、选择、未保存草稿、Prefab 与 BuildSettings 不变。用录像或分步截图加事件日志留下证据。

## 04　I2　两个房间与同一套运行会话

### 接入点与最小接口

- [SceneManager](../TomCat/src/TomCat/Scene/SceneManager.cpp) 管理运行会话边界。[SceneRuntime](../TomCat/src/TomCat/Scene/SceneRuntime.cpp) 已有 OnRuntimeStart、OnRuntimeStop、RunFixedRuntimeStep、OnUpdateRuntime 和运行中创建实体的安全点。把房间服务绑定到实际宿主，编辑器和 Player 走同一条路径。禁止把样例名、坐标或按键硬编码到引擎启动代码。
- 先为房间提供最小场景配置，保存模板 AssetHandle、PlacementKey、根变换和外部引用槽。建议由场景中的两个放置实体声明 village/a、village/b。模板由现有 [VillageRoom.tomcat](../Samples/PathVillage/Assets/Scenes/VillageRoom.tomcat) 承载，移除临时代替门状态的 HealthComponent，放入关联 Door Prefab、可见地板及必要碰撞。
- 优先将原生 InstantiateFromSceneAsset、IsAlive、ResolveEntityByLocalId、UnloadInstance 接到场景生命周期。脚本只需要实例查找、查询是否有效、交互请求及卸载/重建请求，沿用 [ScriptTypes](../TomCat/src/TomCat/Scripting/ScriptTypes.h) 版本化能力与托管布局校验。脚本不保留原生对象地址。首版不增加另一套通用 World API。
- 首次创建在脚本与物理开始使用实体前完成。运行中重建则走安全点，确保新对象的脚本初始化、物理注册、引用重映射和内存归属各执行一次。核对场景实例复制是否完整经过运行时实体创建流程；仅在 Registry 中看见实体不算激活成功。

### 关键先后关系

```text
开始有效会话 → 初始化批次 → 解析放置键和外部槽 → 注册实体、脚本与物理
固定步       → 校验并消费命令 → 控制器移动 → 读取真实位置 → 此步跨点事件
显示帧       → 同步门状态和标记 → 发布批次 → 地图借读并提交 UI 绘制
卸载实例     → 保存指定字段 → 旧身份失效 → 移除标记和订阅 → 释放实体
结束会话     → 禁止新借用和命令 → 完成在途读者与任务 → 释放数据并清理状态
```

**按放置键恢复。** 现有实例管理器提供进程内键值表，不能代替门逻辑主动保存。卸载前记录开关和锁定语义，按稳定放置键与门局部身份区分。重建时在首次可交互前恢复。首版只承诺一次会话内恢复，退出游戏后保留另接 SaveData。缺必填槽或重复放置键时拒绝本次生成并清理暂存，不影响另一间房。

### 三个必须先复现的边界

| 风险 | 可复现输入 | 正确结果与处理方向 |
| --- | --- | --- |
| 借用跨会话 | 读取旧地图批次时触发 Stop，然后迅速新开 Play | [ResetSession](../TomCat/src/TomCat/Core/RuntimeBatchBuffer.h) 有旧借用时会延迟清空。新会话不能读到旧数组。等旧借用释放后重置，或将两代数据物理隔离。不能在读回调内同步等待自身结束 |
| 命令身份复用 | A 收到序号 50，卸载后复用相同槽位，新 A 的第一条序号为 1，随后旧请求到达 | [去重表](../TomCat/src/TomCat/Core/RuntimeBatchBuffer.cpp) 按 TargetInstanceId 记账。统一要求传完整打包句柄或显式把代际与会话纳入键；先拒绝旧代际再去重。应用层多来源必须共享目标序号或区分来源 |
| 单通道覆盖 | 两条路线或两张地图一帧内分别发布数据 | 当前服务每类一个通道。首版每种数据只允许一个会话级发布者；合并同类数据并在消费端明确范围，或明确约束一条主路径。不能依靠最后一次发布碰巧正确 |

普通 Stop、F6 失败退出、整场景切换、单个房间卸载和 C# 域重载分别验证。卸载房间不能退役整个世界的数据；脚本重载不得遗留旧回调。地图只读路径可直接使用 C++，只有脚本有实际读需求时才通过 [RuntimeBatch.cs](../Managed/TomCat.Managed/RuntimeBatch.cs) 进入托管端。

## 05　I3–I4　同一条路径驱动玩家、生成内容与地图

### I3　先保证运动，再提供手柄

1. 给 SplinePath 增加最小作者数据入口。持久化局部控制点、切线、稳定点 ID、事件 ID、距离和目标放置键。采样表、当前距离、上一次触发和运行句柄只在运行时存在。接入描述符、序列化、引用修复和场景撤销，验证保存、重开、复制与 Cook。
2. 做一条直线接弯道的开放路线。曲线或根变换影响世界长度时重建弧长表；未变时直接复用。玩家可在自由移动与沿路移动之间切换。进入路径时在附近投影，离开路径后归还输入控制，避免自由控制器与跟随器同时施加位移。
3. 固定步以 ComputeFollowStep 计算期望位移，交给现有控制器。用 ProjectActualProgress 从物理确认位置取得进度，再用 CollectCrossedEvents 查询跨越区间。项目中明确方向、回退和重生策略，前进区间按左开右闭。将 A 门事件放在碰撞前的有效交互区，阻挡测试墙放在事件点之前，避免门和事件形成互锁。
4. 用 ComputeFixedSpacingPlacements 放一排路灯，生成记录只拥有自己创建的对象。[RebuildGeneratedEntities](../TomCat/src/TomCat/Scene/SplinePath.cpp) 当前先销毁旧实体再创建带位姿的空实体。接下来先暂存并校验新结果，再替换本生成器记录的旧结果。补齐 Prefab 资产解析、实例化、位姿及失败清理，再声明支持沿线放置。预览不写入正式场景；确认后整笔撤销。先用明确标记摆放房间，房间保持刚性。
5. 在 Scene 提供点选、插点、拖切线、删除和 Esc 取消。跨显示帧率检查阻挡、解锁、事件去重与重复生成。重建不得删除手工物体或误换房间键。

**暂不扩展。** 有第二种真实生成器之后，再提取通用程序化构建组件。连续道路网格、地形雕刻、封闭区域散布和分支选路分别立项，当前不依赖它们。

### I4　地图必须可见、可点、可解释

| 数据 | 制作方式 | 运行更新 |
| --- | --- | --- |
| 地图标定 | 场景双点或三点锚定，底图可选，首版 XZ | 只在锚点、楼层或实例变换改变时更新；无底图仍可显示雷达 |
| 玩家和房间 | 挂标记或由样例登记，使用绑定实体与实例身份 | 在移动和门状态提交后汇总，关闭、打开、失效用同一状态源 |
| 路线 | 读取 I3 的同一条曲线 | 路径版本变化时刷新采样，两个端点均在屏外时仍裁剪穿过视口的线段 |
| 地图视图 | 在已有 MinimapMask 下接入真实 UI 内容，声明跟随、朝向、半径和点击模式 | 借读标记批次，按楼层和可见范围筛选，再投影、裁剪、合批和反查 |

复用 UIMapSystem 的 WorldToWidgetLocal、WidgetLocalToWorld、ProjectMarkers、ClipWorldPolylineToView、HitTestMap。屏幕点先经过 Canvas、控件和父裁剪的逆变换。底图、图标与路线共用局部坐标；旋转时不能单独转图标位置。点击边缘箭头返回真实目标，点击空白只返回平面位置。地图导航点经命令交给玩法层校验。

**验收数据。** 玩家位于 (500,500)，画布局部向上为正，直径 200 像素，半径 100 米。世界目标 (530,540) 映射至 (130,140)，视图转 90° 后为 (140,70)。地图四角不可见、不可点。A 门状态变化只改 A 的图标；卸载 A 之后不能点到旧槽位。若解析命中和多边形边缘存在差异，先测量偏差，再统一轮廓或明确容差。不要仅检查图标中心。

**性能取证。** 保持同一主场景、玩家输入和分辨率，比较关地图、只画底图、整图三组。新增世界摄像机、场景重绘通道和专属场景深度目标均应为零。记录 UI 顶点、绘制批次、CPU 裁剪、内存分配和 GPU 上传；先测现有 48 段 CPU 裁剪，再决定是否值得改 Shader。

## 06　编辑器九项工具与内容制作验收

所有新增界面按[组件设计规范](EDITOR_COMPONENT_DESIGN.zh-CN.md)和[面板交互对照](EDITOR_PANEL_INTERACTIONS.zh-CN.md)实施。首轮只补完成关卡所需的最小 Inspector 和 Scene 手柄。常用字段在前、引用有定位和校验；预览不污染文档，输入只归焦点窗口，隐藏面板停更。运行数据进入只读诊断区。拖动提交一笔，Esc 恢复。当前表格列的是要完成的验证，未打勾前不计完整交付。

| 需求 | 已有抓手 | 下一步实际操作与验收 |
| --- | --- | --- |
| E1 全局搜索与命令 | 通过命令层检查 | Ctrl+K 找出两扇同名门，按路径选 B 并定位。切项目、失焦和输入法组合时不能误执行 |
| E2 修改保留 | 原生和脚本均有复制粘贴入口 | Play 调门速、复制、Stop 后粘贴到选定实例并撤销。辨认实际运行值与序列化草稿，不携带旧实体和事件目标。自动差异窗口延期 |
| E3 资源引用查看 | 已有 Reference Viewer 面板 | 从图标或材质追到配置、Prefab 和场景，定位具体字段。未索引与未使用分开，静态无引用不等于可删 |
| E4 SO 可视化 | 草稿回归、按句柄加载、Play 保存保护 | 单独复制样例，在 Project 建 DoorConfig、编辑并重开。两个门用相同配置各自初始化，改 A 后 B 和源文件不变。独立 Player 按句柄读配置，禁止源路径兜底 |
| E5 快速资源替换 | 当前场景预览与函数级回滚测试 | 只改选中门的同类型材质，确认 B 不变，撤销恢复。只读来源不可写。项目全局替换延期 |
| E6 属性矩阵 | 现有多选 Inspector | 多选改路灯一个公共字段，不覆盖其他差异。仅记为多选验证。完整矩阵在出现批量比较和逐行改值需求后再做 |
| E7 组件与导入预设 | 导入规则检查已通过 | 实际导入 UI、像素图与法线贴图，核对用户覆盖、重导和幂等性。组件预设独立延期 |
| E8 排列与分布 | 对齐、等距、落地算法检查 | 真实层级含父子和缩放，验证对齐、等距、贴地与一次撤销。沿线阵列复用 I3 |
| E9 快捷操作 | 快捷键路由通过，部分已有窗口回调 | 在 Scene 中实测 F5/F6、Alt 拖轴、End、H、隔离、最大化。V 吸附单列，未连接则标缺口。测试文本框、模态窗口、失焦和取消 |

**新增内容的写回位置。** 房间放置参数和路径点写场景，门的公共配置写 Prefab 草稿，关卡独有值写实例覆盖，地图样式写画布组件，锚点写对应场景。运行进度、批次地址和借用令牌不序列化。SO 编辑按独立资产草稿确认，默认项目仍不依赖 SO。一次只提交一个文档；涉及多个文档时分别提示影响范围和未保存状态。

**E4 的具体缺口。** [Project 创建入口](../Editor/TomCatInut/src/panels/ContentBrowserPanel.cpp) 的 DataAsset 分支写死了 `TomCat.DoorConfig`，而[样例类型](../Samples/PathVillage/Assets/Scripts/DoorConfig.cs)和[现有配置](../Samples/PathVillage/Assets/Data/DoorConfigA.tcdata) 使用 `PathVillage.DoorConfig`。先用菜单新建资产检验类型，再从当前工程编译产生的元数据筛选可创建类型，按选中类型生成默认值。用第二个不同命名空间、不同字段的配置交叉验证。不能仅把硬编码字符串改成样例名称。单独对现有手写 JSON 的通过结果不足以覆盖该流程。

## 07　I5　发布检查与交付证据

### 重新构建与运行顺序

1. Windows Release 重新构建引擎编辑器、CLI、回归程序与托管程序集，确认执行的是本次构建产物。回归目标可使用 `cmake --build build/windows --config Release --target PathVillageRegression`。I0 完成前按第 03 章隔离运行；修复后验证源工程内容前后一致。
2. 从 [Project.tcproj](../Samples/PathVillage/Project.tcproj) 打开关卡。先跑选中门的 F6，再跑常规 Play，分别验证开门、两房间隔离、曲线移动和地图。停下后重新打开项目，确认保存的作者数据还在、瞬时句柄和运行状态已清空。
3. 用 [Player 模板脚本](../Scripts/Build-PlayerTemplate.ps1) 重建匹配的 Release 模板。在项目副本上按 [CLI 构建说明](../Tools/TomCatCLI/README.zh-CN.md) 执行 cook 和 build，指定本次模板和独立输出目录。确认房间模板、门、路灯、图标和脚本确实进入包。动态依赖用明确的项目打包规则，不靠测试进程临时写入 AlwaysPackage。
4. 将构建目录复制到无工程源文件的位置，从不同工作目录启动可执行文件。检查日志中的包挂载和资源来源。执行同一操作序列，记录玩家能否过门与地图响应。分别用 TC_RENDERER=opengl 和 TC_RENDERER=vulkan 新进程验证，报告实际后端与未测项。若只完成 cook、MountCookedPackage 或脚本编译，独立运行仍标未测。
5. 用一份空白 3D 工程复做最小版本。只使用公开编辑器操作、C# 和可导入资产创建门、放两间房、画一段弯道、建一个地图视图并发布。记录每一处必须手改场景文件、借用回归生成器或修改引擎源码才能继续的阻塞点，它们就是下一轮编辑器任务。

### 统一验收表

| 记录 | 执行方式 | 通过标准 |
| --- | --- | --- |
| 原始资产保护 | 连跑、并跑、故意损坏测试副本 | 制作工程内容无变化，失败路径可诊断 |
| 启动与释放 | F6、正常 Play、独立 Player，重复启动停止及脚本重载 | 无旧脚本、命令、活动借用与标记，正式清单不被独测改变 |
| 玩法 | A、B 各测试一次锁定和打开，卸载 A 后重建，投递旧请求 | 两门隔离，B 保持有效，旧请求被拒绝，新请求正常 |
| 路径 | 固定物理步配合 30、60、144 Hz 显示帧，设置障碍后移除 | 通过次数及事件序号一致，受阻不穿越，不重复生成 |
| UI 与性能 | 100、1000、10000 注册标记，分别记录可见数和绘制数 | 无额外场景渲染，点击与形状一致，报告 CPU P50/P95、分配、复制字节和 GPU 时间 |
| 发布 | 默认无 SO 配置依赖的关卡与显式加载 SO 的配置副本分开执行 | 两者结果分列，运行不写项目配置。未执行的分支不得填通过 |
| 生产效率 | 空工程复做与 E1–E9 逐项表 | 每项单独标明通过、部分、失败、未测或延期，并链接日志与截图 |

建议将证据保存在独立构建输出目录，每轮记录提交号、是否重新构建、配置、机器、后端、输入序列、命令与退出码。日志按会话、放置键、运行句柄代际、物理步、事件编号和门状态关联。对同一画面保留 Editor 和 Player 截图。测试运行的 11 条 PASS 只能填对应的底层检查。

## 08　合并与后续决策

**建议的第一组提交。** 先提交 I0 的夹具隔离、源文件保护和测试文档，再提交 I1 的门 Prefab、DoorController、玩家交互和 F6 证据。第三次变更再接入实例会话与两间房。每次提交只解决一组可单独复验的问题；生成的测试缓存、临时包和本机路径不得进入样例资产。

| 后续方向 | 重新评估条件 |
| --- | --- |
| 多世界模拟 | 同坐标独立碰撞、独立时间或并行独测成为真实玩法要求。先检查 World 上下文边界，再讨论多实例，不新增 SubWorld 类型 |
| 通用数据绑定 | 多处重复实现相同的受控字段绑定或出现实测性能瓶颈。继续区分读视图、命令、可撤销编辑 |
| Prefab 程序化构建 | 第二种生成器需要相同的预览、所有权、重建和烘焙逻辑。直接扩展实体组件或脚本 |
| 全项目替换与事务 | 当前场景编辑和逐文档提交确实无法满足迁移需求，且已有外部版本冲突、中断恢复和备份还原测试 |
| 完整矩阵、组件预设、自动保留运行修改 | 空工程复做中出现可重复的操作成本，有真实数据量和失败场景后分别排期 |

**本轮结束的标准。** 从编辑器制作一扇门，放进两个同模板房间，走过一条可编辑的弯道，看到地图和门同步变化，再从独立 Player 重现。九项工具按各自能力记账。出现新需求时先确定属于模板、实例、模拟、路径、UI 还是资产编辑，再决定是否需要新增抽象。
