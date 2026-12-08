# Production3D

English | [简体中文](README.zh-CN.md) · Reviewed 2026-12-07 · [Documentation index (Chinese)](../../docs/README.md)

A 3D skeletal animation and VFX sample combining an animated glTF rig (`SkinnedMesh` + unified `Animator`), C# `AnimationStateMachine` transitions (`ArmatureDemo.cs`), a bone-attached 3D particle emitter (`BoneAttachment` + unified `ParticleSystem`), transparent glass PBR material (`Glass.tcmat`), and spatial audio (`Chime.wav`).

## Opening and Running

1. Open `Samples/Production3D/Project.tcproj` in TomCat Hub or launch directly:
   ```powershell
   & ./Editor/bin/Release-windows-x86_64/TomCatInut/TomCatInut.exe Samples/Production3D/Project.tcproj
   ```
2. Open `Assets/Scene/sample.tomcat` and click **Play**.
3. `ArmatureDemo.cs` drives `Animator` (Skeletal binding) across `Walk` → `Attack` → `Idle` states with cross-fades and frame events (`OnFrame`), while the `Hand light` bone socket carries an active `ParticleSystem` (XYZ space) emitter beside the transparent glass panel.

## Key Assets

- `Assets/Models/Armature.gltf`: skinned mesh rig and animation clips (`Walk`, `Attack`, `Idle`)
- `Assets/Scripts/ArmatureDemo.cs`: `AnimationStateMachine`, `Animator.OnFrame`, and `SkinnedMesh.MaterialInstance()` runtime roughness override
- `Assets/Materials/Glass.tcmat`: transparent PBR glass material
- `Assets/Audio/Chime.wav`: 3D spatial audio clip

[Standalone particle scene](Assets/Scene/ParticlesOnly.tomcat)

![3D skeletal animation](../../docs/portfolio/2026-12-07/05-3d-skeletal-animation.gif)

![3D particles and runtime controls](../../docs/portfolio/2026-12-07/07-3d-particles.gif)
