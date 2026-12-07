# 实机录制说明

[English](README.en.md) | 简体中文 · 素材日期：2026-12-07 · 说明核对：2026-12-07 · [文档索引](../README.md)

## 2026-12-07 前台整窗实录

使用重新编译的 Windows Release x64 Hub 与 Editor。录制时鼠标、标题栏和窗口内容来自同一桌面视频流。运行片段从 Play 启动后剪入。 [capture.json](2026-12-07/capture.json)

- [Hub 项目模板](2026-12-07/01-hub-templates.gif)
- [2D 物理模拟](2026-12-07/02-2d-physics-play.gif)
- [2D 游戏玩法与 C# 脚本](2026-12-07/03-2d-coinrunner.gif)
- [PBR 材质与光照](2026-12-07/04-3d-pbr-lighting.gif)
- [3D 骨骼动画](2026-12-07/05-3d-skeletal-animation.gif)
- [FBX 模型导入与渲染](2026-12-07/06-3d-model-import-render.gif)
- [3D 粒子与运行时参数控制](2026-12-07/07-3d-particles.gif)

- [3D 物理模拟](2026-12-07/08-3d-physics.gif)
- [3D 资源检查、导入设置与预览](2026-12-07/09-3d-asset-inspector.gif)

## 编辑器操作（2026-09-20）

以下编辑器操作录于 2026-09-20，源码版本为 8393eeb。

- [资源检查器与导入设置](2026-09-20/02-asset-inspector.gif) — 查看实体组件、资源摘要和图片导入设置。
- [控制台日志搜索](2026-09-20/03-console-search.gif) — 搜索编译日志并查看选中消息的详情。
- [性能分析与时间线](2026-09-20/04-profiler.gif) — 启动和停止采样，选择帧并切换层级视图、时间线和分析模块。
- [播放、暂停与单步控制](2026-09-20/05-play-controls.gif) — 观察方块落地，再操作暂停、单步和停止。

使用 OBS 32.0.2 录制 Windows Release Editor。GIF 为 1280×680、25 fps，保留鼠标，裁去任务栏。Profiler 在编辑模式下采样，OBS 同时运行，录屏展示面板操作。Step 点击发生在方块停稳后。Inspector 展示 Packages 图片资源的只读导入设置。

[原片和程序 Hash、剪辑清单](2026-09-20/capture.json) · [导出脚本](export.py)

需要原片、Python 3.11+ 和 FFmpeg。

    python docs/portfolio/export.py "PATH/2026-09-20 11-39-52.mp4" --ffmpeg "PATH/ffmpeg.exe"
