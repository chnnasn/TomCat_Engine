# 山口信标 · 四格与 7×7 开放世界

这是[开放世界交付方案](../../docs/OPEN_WORLD_DELIVERY_PLAN.zh-CN.md)的可玩原型。Windows x64，固定朝向第三人称镜头。默认窗口 1280 × 720。任务集中在四格交点附近，按回放速度从营地出发约 19 秒走完，不含加载。

## 版本选择

生成时可为 `--single-terrain` 或 `--world` 附加 `--pcg`，写出 `Meadow.tcpcg`。将 `--test-arg tour --test-arg pcg` 传给对应的 Player，在每块地形就绪后用射线检查高度、坡度与排除区。单地形模式再加 `--test-arg single-terrain`。巡检记录候选点数量和签名，保留原场景植被。

默认生成 512 × 512 米四格关卡，使用四层 GPU 地形和由基础图元拼成的角色。加 `--world` 后生成 1,792 × 1,792 米世界，坐标从 −3 到 3。中心四格使用八层 Terrain V2，外围 45 格用带碰撞的平地、树、路标和小屋。所有格子都有静态几何代理。任务仍在中心四格，完成后可继续探索。

## 操作

在独立目录启动 `TomCatPlayer.exe`，或用本次源码构建的编辑器打开生成工程的 `Project.tcproj`，进入 `Assets/Root.tomcat` 后播放。旧编辑器不认识新增属性 ID。屏幕上方显示当前目标、距离和建议方向，金球指示目标位置。

| 输入 | 动作 |
| --- | --- |
| WASD 或手柄左摇杆 | 移动。W 沿世界 +Z 前进，S 原路返回 |
| E 或手柄南键 | 接受巡逻、开闸、拾取电池、点亮信标 |

在营地按 E，穿过泥坑，靠近闸门开门。沿坡道走到地下室，拾取电池，按 S 原路上坡。经过林间路标后向西北走到塔旁，点亮信标，再回营。每个检查点自动保存。重启恢复最近的任务检查点，包括闸门、电池和信标状态。四格和 7×7 普通存档分别为 `BeaconValley` 和 `BeaconWorld`，自动化独占 `BeaconValleyReplay`，各后端应串行运行。

## 重建

需要已配置的 Windows CMake 构建树、.NET 10、Python 3.9 或更高版本，审查脚本另需 PyYAML。从仓库根目录运行。工程、模板和报告目录请使用新路径，生成器拒绝覆盖已有工程。

```powershell
dotnet build Managed/TomCat.Managed.slnx -c Release
cmake --build build/windows --config Release --target Physics3DRegression TomCatCLI TomCatPlayer TomCatLauncher TomCatInut
python Samples/BeaconValley/Generate.py build/PassProject
./Scripts/Build-PlayerTemplate.ps1 -Configuration Release -Destination build/PassPlayer
$cli = 'build/windows/bin/Release/TomCatCLI/TomCatCLI.exe'
& $cli cook --project build/PassProject/Project.tcproj --output build/PassPlayer/Game.tcpak
./build/PassPlayer/TomCatPlayer.exe
```

[原生生成器](Generate.h)通过 Physics3DRegression 的 `--write-beacon` 入口调用引擎场景和 Terrain V2 序列化器。[工程生成脚本](Generate.py)写入稳定句柄、构建清单、分区清单和生成时的资产 SHA-256。复用仓库 Cinematics 的项目配置格式。角色、地形、树、建筑和道具均由样例代码生成，HUD 使用引擎内置字体，无额外第三方美术下载。运行库许可见 Player 目录的 THIRD_PARTY_NOTICES.txt。

### 生成 7×7 世界

完成前面的 Release 编译后运行下列命令。新建的目录名可以自行更换。

```powershell
python Samples/BeaconValley/Generate.py build/Beacon49 --world
./Scripts/Build-PlayerTemplate.ps1 -Configuration Release -Destination build/BeaconDelivery
& $cli cook --project build/Beacon49/Project.tcproj --output build/BeaconDelivery/Game.tcpak
./build/BeaconDelivery/TomCatPlayer.exe
```

[Ranger.py](Ranger.py) 以程序生成 glTF 模型和逆绑定矩阵。角色包含 17 关节、五种配色、Idle 与 Walk 两段动作及 Blink 形变。脚本在移动起止时交叉淡化动作。场景配置了左手局部目标和眨眼曲线。静态环境和远景代理通过 [Generate.h](Generate.h) 生成。

## 使用编辑器

- 打开 Root，选中 Ranger，在 Humanoid Avatar 面板编辑。要求选中实体具有 Skinned Mesh 和 Animator 3D，且模型已加载。统一 Animator 启用时会接管姿势。
- Skeleton 从所选模型读取骨骼。Auto map 重新猜测名称，星号标记必需骨骼。Copy YAML 和 Paste YAML 可在角色间传递草稿。重导入后按骨骼名称重新绑定。外部动作重定向可独立开启。
- Hand & foot IK 编辑模型空间目标、极向量和权重。启用 Scene handle 后用移动工具拖动目标，Move pole 改为拖动极向量。Esc 取消本次拖动。残差按静止姿势计算，双骨解算要求连续的父子链。
- Expressions 按目标名称列出基础权重。设置采样时间和权重后用 Set key 新增或替换，Load 取回关键帧，Remove 删除。曲线按 Animator 3D 时钟线性采样，未绑定的形变沿用基础权重。
- Apply to Animator 3D 将草稿写入场景并提交一次历史操作，随后保存场景。Revert 放弃当前草稿。尚未逐项人工验证手柄操作、撤销、重开、Prefab 覆盖和编辑器拖动。
- 地形工具 Settings 中可切换 Runtime dynamic LOD。修改图层或绘制权重后使用 Save and bake GPU layers，随后保存场景。生成的图集按内容命名，撤销时旧图集仍可用。Use composite albedo 切回合成色。新烘焙会保留历史文件，清理前需检查引用。

## 在编辑器中写回 PCG 植被

用 `--single-terrain --pcg` 生成项目副本。[Generate.py](Generate.py) 写出的 `Meadow.tcpcg` 使用固定种子，每格覆盖 256 × 256 米，包含 8 × 8 个候选点和 3 个原型。

1. 进入 3D 编辑模式，双击 `Meadow.tcpcg`，选择 Terrain V2，在 PCG Placement 中按地形局部坐标设置 Tile X 和 Tile Z。
2. 点击 Preview tile，核对新增、更新、未变化和受保护的实例组。点击 Apply to scene 写回，支持场景撤销。移动实例或重命名组后，再次写回会保护整组。修改规则或地形后请重新预览。
3. 保存场景，检查 Console 的 HLOD 构建结果。代理写入 `Assets/HLOD/PCG-<场景句柄>/`，输入未变化时复用缓存。已有 `Assets/WorldManifest.tcworld` 时只回填当前场景中坐标匹配的分区。没有清单时仍导出代理。

[联合回归](../../Scripts/VerifyGameplaySamples.py)对单地形执行两轮只读巡检。本轮每次覆盖 49 格，接受 3,062 个点，签名均为 `B3F140ED242F3D82`。自动巡检验证采样可重复性，编辑器保存与清单回填还需手动检查。详见[写回与验证记录](../../docs/INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md#pcg-写回)。

## 分区巡游与长期压力测试

```powershell
python Samples/BeaconValley/Replay.py build/BeaconDelivery build/Reports/quest --world --backend vulkan --rounds 1
python Samples/BeaconValley/Audit.py build/Beacon49 build/Reports/quest/vault.log build/Reports/audit
python Samples/BeaconValley/Soak.py build/BeaconDelivery build/Reports/smoke --seconds 120 --backend opengl
python Samples/BeaconValley/Soak.py build/BeaconDelivery build/Reports/30min --seconds 1800 --backend vulkan
python Samples/BeaconValley/Soak.py build/BeaconDelivery build/Reports/2h --seconds 7200 --backend vulkan
python Samples/BeaconValley/Soak.py build/BeaconDelivery build/Reports/8h --seconds 28800 --backend vulkan
```

[Soak.py](Soak.py) 在隐藏的图形窗口中运行，按真实经过时间结束。脚本驱动目标分区预加载并核对地面射线，按蛇形遍历负坐标、中心和边缘，随后跨角回到起点。巡游是分区传送负载，没有模拟步行跨越全部边界。各轮使用独立输出目录，包含 Player 日志、逐帧 CPU/GPU、分区 CSV 和 summary.json。报告附带 Player 和 Game.tcpak 的 SHA-256，便于区分版本。长测前预留磁盘空间。

至少要完成一整圈、覆盖 49 格的双向交接状态、八层材质就绪和两种 LOD 组合。程序异常退出、错误路径或资源失败会让脚本返回非零。脚本排除前 120 帧，统计 CPU 和 GPU 时间较大值的 P95、P99。帧时间超限和同驻留数的圈尾私有内存增长超过 5% 单独告警。内存在每圈终点取末 60 帧中位数，跳过首圈，再比较同一驻留数量的最早和最后一圈。样本不足时增长率为空。该口径无法直接判定 1080p Present 帧时间或逐像素接缝。

## 四格版复测与审查

```powershell
python Samples/BeaconValley/Replay.py build/PassPlayer build/PassReports/none
python Samples/BeaconValley/Replay.py build/PassPlayer build/PassReports/vulkan --backend vulkan
python Samples/BeaconValley/Replay.py build/PassPlayer build/PassReports/opengl --backend opengl
python Samples/BeaconValley/Audit.py build/PassProject build/PassReports/none/vault.log build/PassReports
python -B Samples/BeaconValley/CheckProject.py build/PassProject build/PassReports/none/vault.log
& $cli build-hlod --project build/PassProject/Project.tcproj --scene build/PassProject/Pass.tcworld --incremental
```

- [回放](Replay.py)用固定 1/60 秒步长驱动[同一套移动和交互逻辑](BeaconValley.cs)。先把碰撞就绪报告延迟 2 秒，拾取电池后停止输入，退出。第二进程读档回营，第三进程确认完成状态，之后再从头跑三轮。每轮记录脚本帧号、地面高度、分区、内存、加载队列和 Update 耗时。有图形时附截图与 CPU/GPU 帧 CSV，负 GPU 读数为缺测。任何检查失败返回非零。
- [审查](Audit.py)只读生成工程，通过对应 Player 的 `vault.log` 获取原生注册表，并核对当前源码的 C# 代理清单。检查本样例的八类组件和显式引用，输出 `component-audit.json` 和 `component-audit.md`。缺少新版扩展字段在新样例中视为异常，旧工程应先走迁移检测。
- [反例和增量构建](CheckProject.py)在临时副本做完整构建、增量复用、删除一个代理后恢复，再删 Terrain.Data 字段和颜色图，断言两个错误都定位到 Pass 实体。最后一条 CLI 命令会在指定工程中生成代理并写回清单，正常游玩无需先构建代理。

## 首轮四格基线（接入 GPU 地形之前）

2026-12-17，基线 `99b6a343` 加首轮工作区修改，Release，NVIDIA GeForce RTX 5060 Laptop GPU。三种模式各 6 次启动，分段恢复和三轮完整回放均通过。下表取三轮完整回放的分位数中位数与三轮最大私有内存采样。样本包含启动、加载和到达后的静止帧。

| 模式 | 每轮帧数 | Update P95 | Update P99 | 私有内存峰值 |
| --- | ---: | ---: | ---: | ---: |
| 无图形 | 6000 | 1.20 ms | 2.14 ms | 80.05 MiB |
| Vulkan 隐藏窗口 | 3000 | 2.65 ms | 3.44 ms | 472.01 MiB |
| OpenGL 隐藏窗口 | 3000 | 3.46 ms | 4.92 ms | 406.84 MiB |

Update 包含场景提交，不能用来判定 1080p 完整帧目标。Vulkan 三轮均在首帧和截图帧超过 50 ms，最慢首帧约 2.23 秒。OpenGL 每轮首帧和首次任务检查点附近各有一次超过 50 ms。无图形三轮共一次超过 50 ms。完整帧、长时间内存趋势和卡顿归因待测。

原生物理、场景迁移、托管回归与代理生成一致性检查通过。基线提交的 Primitives3D 源码副本通过 Cook。审查采集 727 个注册属性，重点核对 99 个字段，未发现样例范围内的阻断项。HLOD 四格共 111 个输入网格，完整、未修改、丢失一份代理对应重建数为 4、0、1。另有同句柄改顶点的原生回归。

## 新版实测与限制

2026-12-17，Release，Windows x64，RTX 5060 Laptop GPU。开发机上同时进行编译、回归和巡游，以下结果用于功能验证。分辨率为 1280 × 720，不能据此验收 1080p 性能目标。

| 7×7 版本 | 经过时间 | 帧数 | 到达次数 | 完整圈 | P95 / P99 毫秒 | 私有内存变化 |
| --- | --- | --- | --- | --- | --- | --- |
| 早期基础几何角色 Vulkan | 30 分钟 | 454,401 | 3,642 | 74 | 8.99 / 13.53 | +3.953% |
| 蒙皮角色 Vulkan | 100 秒 | 15,665 | 135 | 2 | 14.69 / 19.54 | 同驻留样本不足 |
| 蒙皮角色 OpenGL | 120 秒 | 28,971 | 266 | 5 | 7.11 / 9.15 | +1.56% |
| 蒙皮角色 Vulkan，与无图形回放并行 | 90 秒 | 10,328 | 88 | 1 | 18.35 / 97.60 | 样本不足 |
| 蒙皮角色 Vulkan，单独复测 | 90 秒 | 17,810 | 159 | 3 | 11.12 / 17.26 | +0.597% |

两次 90 秒测试使用 SHA-256 完全相同的 Player 和 Game.tcpak。并行时 370 帧超过 33.3 毫秒，这批帧的 CPU 和 GPU 时间中位数分别为 69.44 和 0.59 毫秒。单独复测未触发分位数告警。两次负载差异需要进一步调查，不能仅凭此次复测确定根因。

- 30 分钟测试使用接入蒙皮角色、修正贴图色彩空间和补齐四个模块回调之前的开发包。73 个可比圈尾样本，峰值 19 个已加载场景（含 Root），退出码 0。长测期间未记录资源失败或崩溃。此结果只适用于该开发包。
- 两个后端均报告八层材质、两种 LOD 组合及 49 个分区各自的代理与细节状态。切换日志无法证明每一帧都无空窗。Vulkan 的终点截图中远山有细线，尚待区分图集采样和几何接缝。
- Vulkan 独立包完成 8 个任务检查点。最终版无图形模式和开发过程中的 OpenGL 版本通过地下室暂停、跨进程读档、通关重载和一次完整回放。四格与 7×7 各核对 114 个字段，均无阻断。四格 HLOD 全量、无改动、删一个代理的重建数分别为 4、0、1。
- Renderer3D 双后端 GPU 回归通过，包括主帧图、屏幕空间临时池、四个模块回调点顺序、阴影缓存、30k 批处理和 120 帧连续测试。物理、场景迁移、托管回归与代理清单同步检查通过。

### 功能边界

- 动态 LOD 支持默认 2 × 2 块、每块 64 格、4 米间距、原点为零的 Terrain V2 网格。非标准网格保留完整网格。含洞块锁在 LOD 0，碰撞沿用全精度几何。Scene 和 Game 分开记录迟滞，同类视口仍共享状态。
- 一个 DistantProxy 关联一个静态场景。按激活后的实体 ID 抑制细节，代理无法绘制时保留细节。尚未覆盖任意场景中的多簇、复杂材质、代理冷启动或热重载的所有失败场景。中心地形常驻，外围平地不使用独立高度场。地形编辑后需重新烘焙，图集每层 64 × 64。
- 动画面板支持 Animator 3D 的骨骼映射、模型空间手脚目标、关键帧形变与运行时缓存。尚未实现独立 Avatar 资产浏览、跨实体 IK 目标持久化、表情音素库和完整时间轴。不同身高实机脚滑和表情误差仍需验收。
- 3D 主帧图调度阴影、局部探针、不透明和天空、透明拾取、水面与后处理。屏幕空间照明和 HDR 使用子图。后端仍负责原生布局切换和资源同步，UI、最终输出、读回、插件原生图像句柄、全部子资源屏障及跨视口历史隔离尚未全量迁移。保留旧路径开关。
- 当前任务用于集成验证，尚未扩充为 10–15 分钟完整剧情。没有加入推箱、守卫或全地图任务。两小时与八小时是可执行档位，尚无通过记录。
