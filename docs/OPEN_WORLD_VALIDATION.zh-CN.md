# 开放世界交付验证

本页补充[七项实施方案](OPEN_WORLD_DELIVERY_PLAN.zh-CN.md)。场景使用 Windows x64 Release。生成项目、回放输出和巡游报告留在 build 目录，仓库保留生成器和检查脚本。

## 1. 组件、场景、Prefab 和资产

```powershell
$bin = 'build/windows/bin/Release'
& "$bin/SceneMigrationRegression/SceneMigrationRegression.exe" --audit-components
& "$bin/SceneMigrationRegression/SceneMigrationRegression.exe"
foreach ($filter in 'Prefab','prefab','component registry','schema v11') {
    & "$bin/PhysicsRegression/PhysicsRegression.exe" $filter
    if ($LASTEXITCODE) { throw $filter }
}
python -B Tests/Automation/test_delivery_audit.py
```

原生检查为每个组件构造独立场景，添加必要依赖，验证 Scene 和 Prefab 重新编码的组件存在性和文档稳定性。实测通过 80 个描述符。PrefabLink 要求真实源资产，其独立回归另测嵌套、LocalID、材质覆盖、脚本引用重映射和事务失败。默认值往返无法穷举所有属性组合。

[Ember Pass](../Samples/EmberPass/README.zh-CN.md) 的 Verify.py 会在 story.log 导出实际 Player 注册表。下例对八个仓库样例、一个生成的 7×7 工程和 RPG 一起清查。必须使用与工程匹配的运行时，否则会误报新版字段缺失。

```powershell
$projects = @(Get-ChildItem Samples/*/Project.tcproj | ForEach-Object { $_.Directory.FullName })
$projects += 'build/EmberPass-Source','build/Expedition1080'
python -B Scripts/Audit-Projects.py build/EmberQA/story.log build/integrity.json @projects
```

逐项检查注册表字段 ID、托管代理、场景类型版本、实体层级、材质槽、脚本引用、资源句柄、Prefab 根和构建入口。报告列出可迁移旧版本、专用编码组件、字段使用次数和代理覆盖。Ember Pass 从 50 个场景合并为 1 个后，重新清查的 10 个工程共 63 个场景、3,910 个实体，运行时导出 739 个字段，549 个有匹配的代理属性，317 个在样例的普通属性序列中出现。已检查的项目未报告阻断。专用编码中的嵌套依赖仍需对应资产的原生加载和 Cook 验证。缺少样例的属性以及 Inspector 逐控件交互未全部覆盖。

## 2. 1080p 回归与长时间巡游

```powershell
python -B Samples/BeaconValley/Generate.py build/Expedition1080 --world --1080p
./Scripts/Build-PlayerTemplate.ps1 -Configuration Release -Destination build/EndurancePlayer
& build/windows/bin/Release/TomCatCLI/TomCatCLI.exe cook --project build/Expedition1080/Project.tcproj --output build/EndurancePlayer/Game.tcpak
python -B Samples/BeaconValley/Soak.py build/EndurancePlayer build/Short1080 --1080p --seconds 90 --strict
./Samples/BeaconValley/Endurance.ps1 -Player build/EndurancePlayer -Output build/Endurance1080
```

每轮使用新目录。长测依次执行 7200 和 28800 秒，运行中查看 current.json 和各轮 player.log，结束后看各轮 summary.json 与同级状态文件。功能或启动错误会中止后续轮次，性能告警允许继续，但保留非零退出码。避免电脑睡眠或同时执行大型构建。长测负载为 Beacon Valley 的 49 格循环巡游，RPG 战斗另用 Verify.py 验证。

Player 日志必须确认 1920×1080。地形像素误差由 720p 下的 2 调为 1080p 下的 3，保持相同视角误差。脚本跳过 120 帧后统计每帧 CPU 和 GPU 耗时的较大值，单列负 GPU 缺测和超过 50 ms 的帧，未包含显示器实际出帧间隔。P95 超过 16.7 ms 或 P99 超过 33.3 ms 触发告警。每圈结束以相同场景驻留数量比对，丢弃两圈预热，对照首尾各三次的中位数。私有内存或本地显存增长超过 5%、采样超预算会触发告警。长测缺少足够可比样本时返回失败。

本轮首次 60 秒试跑使用 2 px，未触发 LOD 变化，未通过。改为 3 px 后 90 秒复测得到 12,413 帧、108 次到达、2 圈、49 个分区完成代理与细节交接，P95 为 16.43 ms、P99 为 46.35 ms，112 帧超过 50 ms。该轮与编译、图形验证有重叠，性能告警尚需独占复测。长测结论以完整报告为准。

本轮按用户要求提前停止。2 小时档实际日志覆盖 4,388 秒（73 分 8 秒），8 小时档取消，未启动。采集了 750,808 个有效帧、151 个完整圈、7,434 次到达，49 个分区都有交接，峰值 19 个场景。P95 为 13.08 ms，P99 为 20.99 ms，超过 50 ms 的帧有 2,319 个。149 组可比样本中私有内存增长 4.383%，本地显存增长 0%，峰值占预算 3.96%。前段有并行构建和回归。提前停止导致缺少完成标记，世界记录比帧记录多 32 行。上述数据只作阶段观察，不构成 2 小时或 8 小时稳定性验收，也不能排除泄漏。

## 3. 地形、HLOD 和显存

洞口位于块边时两侧锁定 LOD 0，然后向邻块传递最大一级的差值。原生测试覆盖跨边洞口及拼接。每个 Terrain 对可替换索引缓存采用 16 MiB 目标，按最近提交时间释放旧变体，基础网格和当帧需要的索引保留。此预算只覆盖可替换索引，不能代表整个引擎显存上限。

同句柄重导入时保留仍能绘制的旧 HLOD，收到新网格再替换。不同句柄不会继承旧几何。巡游检查就绪变化以及曾经可绘制后又缺失代理和细节的情况。状态日志无法证明任意视角逐像素无缝。

## 4. RenderGraph 与 Vulkan

场景主图外增加输出阶段图，涵盖运行时世界精灵、颜色分级、调色板和蒙版、黑边、屏幕 UI、编辑器画布、Player 启动覆盖、输出和截图读取。保留原有回退路径。Vulkan 通过 SPIR-V 反射区分二维采样器描述符数组和分层纹理，并为 TransferRead 指定传输访问。资源原生布局转换仍由后端负责。各视口的子图尚未合并成单一跨视口资源图。

```powershell
$env:TC_RENDERER='vulkan'
$env:TC_VULKAN_VALIDATION='1'
& build/windows/bin/Release/Renderer3DRegression/Renderer3DRegression.exe --gpu --expect-backend vulkan
```

本机存在失效的 EOSOverlayVkLayer 清单。复测仅在测试进程将 VK_IMPLICIT_LAYER_PATH 指向空目录，保留 Khronos 验证与同步验证，未修改系统设置。OpenGL 和隔离后的 Vulkan 渲染回归均已通过。

## 5–7. 游戏、动画与编辑器

[游戏工程生成器](../Samples/EmberPass/Build.py) 和[游玩、打包、复测步骤](../Samples/EmberPass/README.zh-CN.md)包含完整任务路线和参考工程取值范围。Animation 布局集中排列 Animator、Montage、Timeline 和 Humanoid Avatar。Mesh 和 Physics Asset 的资产编辑器可通过动画工具菜单进入这些面板。Montage 与 Timeline 共用 Game 视口，同一时间只显示一份隔离预览，切换时保留另一份编辑草稿。切换面板不会自动替换角色绑定。

单 Terrain 版只构建 Root.tomcat，包含 771 个实体。Pass 的 7×7 地形保留动态 LOD，49 块中心的射线均命中同一 Terrain Collider。原版测试存档可恢复第 8 个任务节点和 8 次击杀。

独立包在无画面、Vulkan 同步验证和 OpenGL 模式均通关，8 个任务节点、8 名敌人、31 次命中，重启进程恢复通关状态。Vulkan 另验死亡和复活。此前双后端 Editor3DRegression 通过，本次切换地形后未重跑编辑器交互回归。
