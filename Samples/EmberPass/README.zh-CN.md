# 烬火山口 · Ember Pass

一个可在 TomCat 编辑器打开、独立打包的第三人称动作 RPG 短篇。地图使用单个 7×7 Terrain，任务集中在中央山口和地下墓室。角色、武器和敌人由 [Ranger.py](../BeaconValley/Ranger.py) 生成，战斗脚本见 [EmberPass.cs](EmberPass.cs)。

## 编辑地形

打开 `Assets/Root.tomcat`，在 Hierarchy 选中 `Pass`，使用 Terrain Inspector 和 Scene 笔刷编辑地形。整个 1,792 × 1,792 米的高度场由同一个 Terrain 和 Terrain Collider 管理。`Assets/Terrain/Pass.tcterrain2` 保存 49 块数据，坐标范围是 −3 到 3。保留这些数据文件，编辑和打包都需要它们。

场景、建筑、植被和角色都在 Root 中。工程只构建一个场景，没有 Cell 场景、Meadow 占位地面、分区清单和 HLOD 代理。旧版存档的任务键 `v410` 保持兼容。需要演示独立分区加载与 HLOD 时，使用 [Beacon Valley 的 --world 模式](../BeaconValley/README.zh-CN.md)。

## 游玩

从营地接任务，过河滩、击败守卫并开启封印，进入地下墓室夺回火种。撤离时突破伏击，消灭哨塔附近的精英，点亮信标后回营。金色指引球标记当前目标，清敌后靠近目标按 E。地下墓室原路沿坡道返回。

| 操作 | 按键 |
| --- | --- |
| 移动、转动视角 | WASD、按住右键拖动或左右方向键 |
| 锁定、切换目标 | Tab 锁定或解除，G 切换。锁定时可横移，保持角色朝向敌人。目标被遮挡、死亡或远于 14 米时解除 |
| 普攻、五段连招 | 左键或 J，连按进入下一段 |
| 闪避、冲刺斩 | 左 Shift 消耗 30 体力，翻身后紧接普攻 |
| 破甲技能、终结技 | Q 冷却 3 秒，F 要求 100 专注 |
| 切换架势 | 1 潮汐，移动快且专注回复多。2 熔炉，增加 25% 基础伤害 |
| 药剂、交互 | H 回复至多 70 HP，E 推进任务 |
| 复活、再次游玩 | 倒下按 R 回上一检查点，通关后按 N 开始新一轮 |

敌人前摇时血条变红，命中前可闪避。破甲会中断敌人并打开双倍伤害窗口。击败两名敌人提升一次生命上限，开启封印和突破伏击后会强化刀刃。每个任务节点保存进度、击杀数、武器等级、药剂和架势，重进关卡会从最近节点满血恢复。

## 生成与打包

在仓库根目录执行。依赖 Windows x64 Release 工具链、.NET 10、Python 3.10+ 和 PyYAML。生成器要求全新输出目录，重跑请选新名称。独立运行时保留完整 Player 文件夹。

```powershell
dotnet build Managed/TomCat.Managed.slnx -c Release
cmake --build build/windows --config Release --target TomCatPlayer TomCatLauncher TomCatCLI Physics3DRegression TomCatInut
python -B Samples/EmberPass/Build.py build/EmberPass-Source
./Scripts/Build-PlayerTemplate.ps1 -Configuration Release -Destination build/EmberPass-Release
& build/windows/bin/Release/TomCatCLI/TomCatCLI.exe cook --project build/EmberPass-Source/Project.tcproj --output build/EmberPass-Release/Game.tcpak
& build/EmberPass-Release/TomCatPlayer.exe
```

在生成命令后加 `--reference "E:/UnityProjects/mhyWrittenExam"` 可读取参考工程下的八份 Anbi 招式资产与 EnemySO，取伤害、距离、命中次数、视野距离和追击速度。缺失或重复配置会报错。默认内置同组数值，零次命中的技能按一次范围伤害处理。动作时序、角色、场景和实现代码独立制作。没有复制 Unity 的 FBX、贴图或脚本。

## 编辑和验证

打开生成目录的 `Project.tcproj` 和 `Assets/Root.tomcat`。玩家 Ranger 使用统一 Animator，Warden 使用 Animator3D。选择 Animation 布局，在 Project 打开 `Blade.tcmontage` 查看 Hit 通知和 Chain 接招窗口，选择 Ranger 预览。关卡中的 Guard 逻辑采用状态机，包含观察、追击、前摇、恢复、破甲、回巢和死亡。脚本执行器只消费当前动作实例的 Hit 通知。限于小型关卡，敌人用射线、近邻分离和阻挡超时回巢，复杂迷宫寻路、完整行为树、原项目角色动作导入和长篇剧情不在本样例内。

```powershell
python -B Samples/EmberPass/Verify.py build/EmberPass-Release build/EmberQA --backend vulkan --validate --survival --project build/EmberPass-Source
```

验证脚本使用独立的 `EmberPassQA` 槽。正式游玩使用 `EmberPassStory`。不同后端测试需串行执行。脚本检查遭遇截图、目标锁定与切换、复活、八个节点、击杀数、命中和跨进程恢复。读档时在 49 块地形的中心分别向下发射射线，要求都命中 Pass。提供 --project 时还检查单场景构建、地形数据完整性和工程引用。Vulkan 模式在测试子进程内隔离第三方隐式浮层并启用同步验证。删除 `--validate` 后可选 `--backend opengl` 或 `none`。人工操作手感、镜头舒适度和难度仍需试玩。
