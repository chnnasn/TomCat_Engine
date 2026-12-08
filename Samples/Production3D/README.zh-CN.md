# Production3D（3D 骨骼动画与特效）

[English](README.md) | 简体中文 · 核对日期：2026-12-07 · [文档索引](../../docs/README.md)

本示例演示 TomCat 的 3D GPU 蒙皮骨骼动画与特效组合：包含带动画片段的 glTF 骨骼模型（`SkinnedMesh` + 统一 `Animator`）、C# `AnimationStateMachine` 状态切换（`ArmatureDemo.cs`）、绑定在手部骨骼上的 3D 粒子发射器（`BoneAttachment` + 统一 `ParticleSystem`）、半透明玻璃 PBR 材质（`Glass.tcmat`）以及空间音频（`Chime.wav`）。

## 打开与运行

1. 在 TomCat Hub 中打开 `Samples/Production3D/Project.tcproj`，或直接命令行启动：
   ```powershell
   & ./Editor/bin/Release-windows-x86_64/TomCatInut/TomCatInut.exe Samples/Production3D/Project.tcproj
   ```
2. 打开 `Assets/Scene/sample.tomcat` 并点击 **Play**。
3. `ArmatureDemo.cs` 按周期通过触发器/布尔/浮点参数驱动 `Animator`（Skeletal 绑定）在 `Walk` → `Attack` → `Idle` 之间平滑过渡并触发帧事件（`OnFrame`），`Hand light` 骨骼挂点同步带动 3D 粒子发射。

## 主要资产

- `Assets/Models/Armature.gltf`：骨骼蒙皮网格与 `Walk` / `Attack` / `Idle` 动画片段
- `Assets/Scripts/ArmatureDemo.cs`：`AnimationStateMachine` 状态机、`Animator.OnFrame` 帧事件回调与 `SkinnedMesh.MaterialInstance()` 运行时粗糙度修改
- `Assets/Materials/Glass.tcmat`：半透明 PBR 玻璃材质
- `Assets/Audio/Chime.wav`：3D 空间音频素材

[独立粒子场景](Assets/Scene/ParticlesOnly.tomcat)

![3D 骨骼动画](../../docs/portfolio/2026-12-07/05-3d-skeletal-animation.gif)

![3D 粒子与运行时参数控制](../../docs/portfolio/2026-12-07/07-3d-particles.gif)
