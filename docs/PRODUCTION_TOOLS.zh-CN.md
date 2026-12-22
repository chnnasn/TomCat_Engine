# 制作工具与发布检查

以下按优先级列出本轮可以使用的功能和验证范围。示例命令从仓库根目录执行，假设已配置 Windows x64 Release 构建。生成示例和验证包时使用新的输出目录。

## P0　内容可靠性与性能诊断

1. **Prefab 覆盖项**。在实例 Inspector 中刷新差异，用属性路径筛选并选择一行查看详情。每个面板单独保留筛选和选择状态。切换场景、撤销或重做会使旧结果失效。源文件缺失时先恢复引用。应用覆盖项后，如果外部程序改写了源文件，撤销会拒绝覆盖该版本。先保留外部修改，再决定是否恢复原文件并撤销。
2. **带骨骼的 FBX**。Mesh 导入器版本升至 9，带 UV2 的 v7 网格也会发布骨骼子资产。旧项目需重新导入受影响的源模型并重新打包。模型样例验证会复制工程、打包并在独立 Player 上切换法线贴图，保留日志和截图。它能发现缺失的资源和绑定，画面质量仍需人工检查。
3. **Profiler**。GPU 页按 Pass 查看后端返回的延迟计时，支持筛选。用 `Capture latest 3D graphs` 查看最近一次 3D 渲染的图、裁剪原因、临时资源和屏障统计。该快照独立于历史帧选择。Memory 页可对比基线，并查看当前缓存压力。详见[性能调试说明](DEBUGGING_AND_PROFILING.md)。当前没有逐 Draw 单步回放或托管堆对象快照。
4. **流式加载**。发布新资源前，在本帧时间预算内轮转检查缓存，每批最多检查 128 项。优先保留仍被使用或近期访问的资源。预算超标时观察扫描量、回收字节和累计超预算帧数。这个预算只覆盖受管缓存，驱动分配和外部 GPU 资源需另外测量。

~~~powershell
$bin = "build/windows/bin/Release"
$cli = "$bin/TomCatCLI/TomCatCLI.exe"
./Scripts/Run-AutomationRegression.ps1 -SkipBuild -SkipTemplate
python -B Samples/ModelImportAndRendering/Verify.py $cli "$bin/TomCatInut/Packages/PlayerTemplates/win-x64" build/StudioCheck
~~~

## P1　关卡、角色与渲染制作

5. **跨块铺路**。选中 Terrain，在 Paint 中选 `Grade Road` 和地表层，调半径、强度和衰减。在 Scene 中左键拖出一段直路，松开提交，Esc 取消。两端取地面高度，中间按投影距离插值。每笔最大挖填量默认 4 米，设为 0 可解除单笔限制。高度仍受地形高度范围约束。可以先用 `Set Height` 抬高地面，留出下挖空间。一笔可跨越同一 Terrain 的多块区域，已有洞口保留，高度和图层一起撤销。曲线道路可分段制作。
6. **IK 目标**。在 Humanoid Avatar 面板选择、拖入或清除目标实体。绑定实体后，Scene 手柄修改相对目标的本地偏移，未绑定时编辑角色本地目标。检查丢失或未激活的目标后再预览动作。此处未改动 Timeline 或重定向算法。
7. **Shader Graph**。从节点菜单插入现有类型，选择目的节点及具名输入端口，可替换或断开连线。替换前试编译，编译器会拒绝端口越界和重复输入。配合 Profiler 的渲染图快照定位 Pass。此处未开放任意渲染管线注入。
8. **[烬火山口](../Samples/EmberPass/README.zh-CN.md)**。单场景内用一个 Terrain 管理 7×7 地块。Tab 锁定或解除，G 切换可见敌人。锁定时镜头跟随目标，角色可横移。敌人死亡、离开范围或被遮挡会解除锁定。详见样例的生成、打包和回放命令。

~~~powershell
$env:TC_RENDERER = "opengl"
& "$bin/Editor3DRegression/Editor3DRegression.exe" --capture-terrain-ui build/TerrainPreview
~~~

## P2　模块与跨平台纹理

9. **模块预检**。`modules` 读取工程模块清单，检查启用模块的文件、引擎构建标识、依赖及编辑器和 Player 的加载顺序。预检不会载入动态库。确认版本后用 `--write-lock` 写入或更新 `ProjectSettings/Modules.lock`，将锁文件纳入版本控制。在 CI 使用 `--check-lock` 检查清单、库或附属文件的 SHA-256 变化。预检不负责安装依赖，也无法验证插件执行行为。
10. **纹理产物**。`texture` 生成并解析单个目标平台的纹理文件，已有输出会被拒绝。非颜色数据可加 `--linear`。8×8 RGBA 夹具验证了以下格式，其他素材的选择取决于导入配置。完整 Player 打包和真机运行需要各自的平台工具链。

| 目标 | 夹具产物 |
| --- | --- |
| windows-x64 | BC3 |
| linux-x64、macos-x64 | RGBA8 |
| macos-arm64、ios-arm64 | ASTC 4×4 |
| android-arm64 | ETC2 RGBA8 |

~~~powershell
$project = "Samples/Production3D/Project.tcproj"
& $cli modules --project $project
# 仅在确认模块版本后更新工程锁文件
& $cli modules --project $project --write-lock
& $cli modules --project $project --check-lock
& $cli texture --input Samples/PBRLighting/preview.png --platform android-arm64 --output build/preview-android.tctex
python -B Tests/Automation/test_production_tools.py $cli
~~~

## 本轮验证范围

- Windows Release 运行了编辑器自动化、导入、Profiler、物理、模块 SDK、渲染和编辑器 3D 回归。Prefab 自动化覆盖外部修改冲突、恢复后撤销及重做。
- OpenGL 和 Vulkan 均完成模型样例打包回放以及烬火山口自动战斗。后者还通过无渲染回放，记录 8 个检查点、8 次击杀、31 次命中，检查存档恢复、目标切换及 49 块地形射线命中。Vulkan 战斗回放启用同步验证。
- 铺路测试覆盖负坐标、跨块、洞口、挖填限幅、撤销与重做。OpenGL 截图覆盖 280、360、520 像素宽的 Inspector。自动回放和截图未覆盖全部鼠标、键盘手感。
- 未重新执行 2 小时与 8 小时巡游，未测量本轮 1080p 帧时间或显存峰值收益。历史结果和长测流程见[开放世界验证](OPEN_WORLD_VALIDATION.zh-CN.md)。
