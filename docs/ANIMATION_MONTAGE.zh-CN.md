# 骨骼动画蒙太奇

首版面向 Windows 桌面 Editor 与 Player。一个 Skeletal Animator 同时播放一个逻辑动作，可有一个正在淡出的旧姿势。角色移动由原 Controller 驱动，临时动作通过 Slot 叠加。角色是否有体力、命中谁、是否接受玩家输入由游戏脚本判断。

## 快速体验

在仓库根目录执行以下命令。目标目录下的两个项目名须未被占用，脚本会复制原样例并只改副本。

```powershell
python -B Tests/Advanced2DRegression/Montage/make_samples.py build/MyMontageSamples
```

- 打开 `build/MyMontageSamples/Production3D/Project.tcproj`。在 Project 中双击 `Assets/Combo.tcmontage`，选择 Animated armature，点 Preview 在 Game 视图中查看隔离副本。拖动标尺检查动作，Play 沿默认分支播放。预览不运行脚本，默认会从 A1 直接进入 Recover。
- 进入场景 Play 模式。示例脚本先在 Combo 窗口接 A2，再演示在 Hit 窗口内停止，最后播放一次不接招的动作。三次结束均无残留窗口，控制台输出 `MONTAGE_PLAYER_PASS`。见[示例脚本](../Tests/Advanced2DRegression/Montage/Demo.cs)与[资产](../Tests/Advanced2DRegression/Montage/Combo.tcmontage)。
- 打开 NightStation 副本查看 `Locomotion.tccontroller`。`UpperBody` 以 `Spine` 为遮罩根，插在呼吸与足部求解之间。样例复用模型已有的 Idle 片段，用来检查有图路径和事件。Production3D 使用 Attack 片段演示无图的 FullBody。

## 从现有骨骼片段制作

1. 在 Project 的 Create 菜单选择 Animation Montage 和模型中的 SkeletalClip，生成含一个完整片段与首段的 `.tcmontage`。选同一模型上的 Skeletal Animator 作为 Preview actor。
2. 用 + Clip 复制末片段，选择 Source，填写 Source in、Source out 与 Rate，按 Earlier 或 Later 调整顺序。素材须属于角色的同一模型。片段按顺序紧密拼接，裁剪区间是源动画时间。
3. 点击标尺移动光标，用 + Section 分段，设置段名、Entry 和 Next。第一段从零开始。Next 可指向自己形成循环，End 结束动作。删除前先移除入口、跳转及通知引用。
4. 用 + Point 增加瞬时事件，用 + Window 添加区间。Offset 相对所属段起点，Duration 为零表示点。窗口不得跨段。拖动段或通知调整时间，勾选 Snap 30 fps 可吸附。滚轮缩放，中键拖动平移，Step 单步 1/30 秒。
5. 无姿势图时保留 FullBody。有姿势图时，在 Pose Graph 添加 Slot，接入 A，输出接到期望的后续节点，Slot key 与资产完全一致。Mask root 留空覆盖全身，填骨名则覆盖该骨及子树。骨名有歧义时需先解决引用。显式 Slot 会在直接片段覆盖期间拒绝播放。
6. Apply 校验并写盘，Revert 从磁盘重载。每份资产在面板中保留独立草稿和撤销历史，Esc 可取消正在进行的编辑。外部文件变化会阻止覆盖，先保留需要的修改再 Revert。Play 模式和只读包禁用写入。运行时可从 Animator Inspector 查看动作状态。

## 脚本接入

将资产拖入脚本的 Combo 字段。在玩家按下连击键时调用 Chain。事件订阅放在播放之前，销毁时释放。完整 API 见 [Montage.cs](../Managed/TomCat.Managed/Montage.cs)。

```csharp
using TomCat;

public sealed class Attack : MonoBehaviour
{
    public AssetRef<AnimationMontageAsset> Combo;
    private MontageHandle action;
    private System.IDisposable? listener;

    private void Start()
    {
        var animator = GetComponent<Animator>();
        listener = animator.SubscribeMontage(e =>
        {
            if (e.Instance == action.Id && e.Kind == MontageEventKind.Point)
                Log.Info(e.Key);
        });
        if (!animator.TryPlayMontage(Combo, out action, "A1", priority: 10))
            Log.Warn("Cannot play Combo");
    }

    public bool Chain() => action.TryQueueNext("A1", "A2", "Combo");
    private void OnDestroy() => listener?.Dispose();
}
```

| 操作 | 运行时约定 |
| --- | --- |
| TryPlayMontage | 空起始段使用 Entry。优先级相同或更高可抢占。拒绝请求保留原动作。先接收临时句柄，确认成功后再替换仍需使用的旧句柄 |
| TryQueueNext | 同时核对实例、当前段和已开启窗口。示例在 A1 的 [320, 500) ms 可接招。以调用当时的动作时钟为准 |
| SetNextSection | 为指定段设置一次性后继，空目标表示结束。离开该段即消费，不改共享资产 |
| JumpToSection | 立即关闭当前窗口，进入目标段，从零开始扫描。跳过的时间不发事件 |
| Stop | 默认按资产淡出，传 0 立即清除当前动作姿势。逻辑结束时 IsPlaying 立即为假。旧句柄无法操作新实例 |
| CurrentSection、Position | 返回当前段名及资产时间轴上的绝对秒数，事件 LocalTick 才是段内 tick。Iteration 从 1 开始，按进入段的次数递增 |

同一段同 tick 先 End，再 Point，再 Begin，同类按通知 ID 排序。跳段、中止和失效会结束活跃窗口。Ended 表示逻辑结束，Reason 说明完成、抢占、手动停止或失效。播放被抢占时应按 Instance 分别清理旧动作与新动作的玩法状态。

控制命令在安全脚本调用点同步生效。动画在物理后按固定步推进，姿势 LOD 不控制通知时钟。事件先收集，下一次托管 FixedUpdate 或 Update 入口批量派发。回调内重播产生的事件进入下一批。跨整个短窗口时仍会收到 Begin 和 End，此时窗口可能已经关闭。需要同一步物理前判定的玩法不能依赖这套通知倒推碰撞。

## 资产与兼容性

- [资产与编译器](../TomCat/src/TomCat/Asset/AnimationMontage.cpp)使用 TomCatAnimationMontage v1，每秒 60,000 tick，总长最多 24 小时。各有 1 至 1,024 个片段与段，最多 4,096 个通知。片段速率 0.001 至 100，实例速率大于 0 且不超过 100。单次推进跨段超过 64 次会结束并报告诊断。
- [运行时](../TomCat/src/TomCat/Scene/MontagePlayer.cpp)按资产、模型与 Controller 的修订检查绑定。Timeline 接管、实体停用或依赖失效时会中断或失效。开启基础根运动时保护其根骨。首版不提取动作位移，不支持多组并发、跨模型重定向或网络同步。
- 新资产类型编号 17，含 Slot 的控制器使用 v5，Slot 为 11，Output 保持 10。旧控制器可继续使用。脚本字段引用会随 Cook 收集片段依赖。发布时同步更新 Player、脚本宿主和托管程序集，旧 Player 无法识别新类型。
- 与[原设计](ANIMATION_MONTAGE_PLAN.zh-CN.md)的差异还包括属性在专用面板内编辑、窄面板换行并纵向滚动、运行时控制同步执行。预览使用场景副本，只采样姿势。

## 验证记录

2026-12-19，Windows x64 Release，RTX 5060 Laptop GPU。以下记录区分运行时断言、编辑器自动化与手工查看截图。

| 项目 | 结果 |
| --- | --- |
| 构建和互操作 | tc_managed、TomCatCLI、TomCatPlayer、TomCatInut、Advanced2DRegression、Editor3DRegression 构建成功。Managed.Regression 在 TC_TEST_LEGACY_PHYSICS3D 为 0 和 1 时均通过，包含 ABI 布局和 Web 调用签名检查 |
| 原生 | [Advanced2DRegression](../Tests/Advanced2DRegression/src/Advanced2DRegression.cpp) 通过。0 至 599 ms 逐毫秒分别试接招、停止，共 1,200 例。另测跳段、循环上限、抢占、旧句柄、同 tick 排序、遮罩、淡出、编解码、四档 LOD 与 AlwaysUpdate |
| 编辑器 | [Editor3DRegression](../Tests/Editor3DRegression/src/Editor3DRegression.cpp) 的 OpenGL、Vulkan 均通过。自动激活预览、关闭、新增点、撤销、重做、保存、外部修改冲突和重载。OpenGL 额外输出 280、360、520 逻辑宽度 × 100%、125%、150%、200% 编辑器缩放共 12 张截图并核对实际宽度，抽查标记、窗口和换行 |
| 独立 Player | [smoke.py](../Tests/Advanced2DRegression/Montage/smoke.py) 对两份项目分别 Cook，OpenGL 30/60 和 Vulkan 60/144 共 8 组固定帧间隔，每组模拟 4 秒并输出截图。首轮连击的 9 条事件逐项核对段、迭代、时间、类型、事件键，另测回调内停止、重播和默认结束。8 组均通过，两个越界裁剪包均被拒绝 |
| 响应时序 | 8 组均在 60 Hz 第 11 步跨过 Hit 的 180 ms。相邻 FixedUpdate 读到 166.67 和 183.33 ms，第 12 次回调已可处理。测量以本脚本从首个 FixedUpdate 起计，相邻采样差为一固定步。没有回写第 11 步物理结果 |

### 固定步耗时

以 64 骨合成模型、AlwaysUpdate、无绘制、无脚本监听器运行 `OnRuntimeStep(false)`。每组预热 60 步、采集 300 步。单位为微秒，以下为构建结束后的一次复测。

| 角色数 | 关闭中位数 | 播放中位数 | 关闭 P95 | 播放 P95 |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 8.3 | 10.0 | 9.9 | 12.0 |
| 32 | 42.5 | 54.6 | 122.6 | 104.9 |
| 128 | 145.8 | 184.5 | 222.0 | 258.3 |

这是场景固定步总墙钟时间，受线程调度影响。32 角色 P95 下降不代表播放能提速。未分离工作线程和分配量，未验证实际战斗的碰撞结果、足底滑移和根位移误差。缩放通过编辑器设置模拟，未覆盖跨显示器、完整中英文长列表、全部热重载与删除组合、Web 或其他平台运行。

### 复现命令

从已配置的 Windows CMake 工作区运行。Player 目录须含同版本的 Managed、私有 dotnet、Packages 和运行库，可用仓库的 [Player 模板脚本](../scripts/Build-PlayerTemplate.ps1) 准备。smoke.py 创建新目录，重复运行请更换输出路径。

```powershell
cmake --build build/windows --config Release --target tc_managed TomCatCLI TomCatPlayer TomCatInut Advanced2DRegression Editor3DRegression --parallel 5
$bin = "build/windows/bin/Release"
& "$bin/Advanced2DRegression/Advanced2DRegression.exe"
& "$bin/Advanced2DRegression/Advanced2DRegression.exe" --benchmark-montage
foreach ($legacy in "0","1") {
    $env:TC_TEST_LEGACY_PHYSICS3D = $legacy
    dotnet run --project Managed/TomCat.Managed.Regression --configuration Release
}
foreach ($backend in "vulkan","opengl") {
    $env:TC_RENDERER = $backend
    & "$bin/Editor3DRegression/Editor3DRegression.exe"
}
& "$bin/Editor3DRegression/Editor3DRegression.exe" --capture-montage-ui build/MontageScreens
python -B Tests/Advanced2DRegression/Montage/smoke.py build/MyMontageCheck build/MontageSamples/Player/TomCatPlayer.exe
```
