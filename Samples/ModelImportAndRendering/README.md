# Model Import and Rendering (`模型导入与渲染`)

English | [简体中文](README.zh-CN.md) · Reviewed 2026-12-07 · [Documentation index](../../docs/README.en.md)

A 3D character import and stylized rendering sample demonstrating production FBX asset import, high-bone-count GPU skinning support (up to 65,535 bones via dynamic `RGBA32F` bone palette textures), shared model vertex buffers, Vulkan `DEVICE_LOCAL` resident buffer caching, 35 `.tcmat` material slots, a custom GLSL NPR/PBR hybrid shader, 3-point studio lighting, and runtime C# `MaterialInstance3D` control.

## Opening and Running

1. Open `Samples/ModelImportAndRendering/Project.tcproj` in TomCat Hub or directly from the command line:
   ```powershell
   & ./Editor/bin/Release-windows-x86_64/TomCatInut/TomCatInut.exe Samples/ModelImportAndRendering/Project.tcproj
   ```
2. Open `Assets/Scene/sample.tomcat` and switch to the **Game** tab (or orbit freely in **Scene**).
3. Click **Play**: `StudioShowcase.cs` orbits the 3-point studio lights (`Key Light`, `Hybrid Cool Fill`, `Hybrid Warm Rim`), smoothly dollies the camera between full-body and close-up framing, and toggles cloth/skin normal maps (`MaterialInstance3D.NormalScale`) on and off.
   - **N**: manually toggle normal maps ON / OFF
   - **Space**: pause / resume light orbit

## What This Sample Exercises

| Area | Assets / Implementation |
| --- | --- |
| **FBX Model Import** | `Assets/Models/ClukayMaid.fbx` (73,182 vertices, 111,365 triangles, 35 submeshes, >128 bones) imported unmodified with `modelScale: "0.01"` and `flipUVs: "false"` in `.tcmeta` |
| **Custom Hybrid Shader** | `Assets/Shaders/ClukayToon.glsl` (OpenGL 4.5+ / Vulkan 1.2): soft half-Lambert toon ramp + per-material shadow tint, RMO GGX PBR specular, two-lobe Kajiya-Kay hair highlight, wrapped skin scatter, derivative cotangent normals, IBL & cascaded shadows |
| **Materials** | 35 `.tcmat` assets (`Assets/Materials/00_Face.tcmat` through `34_Emotion1_Hidden.tcmat`) bound to `Clukay`'s `MaterialSlots` with 39 albedo/RMO/normal/hair-mask textures |
| **Studio Lighting** | Directional `Key Light` with shadows + `Hybrid Cool Fill` and `Hybrid Warm Rim` point lights + dark slate `Studio Environment` + `Display Plinth` |
| **Runtime Script** | `Assets/Scripts/StudioShowcase.cs` using `World.Find`, `Transform.RotationEuler`, `Transform.Position`, and `MeshRenderer.MaterialInstance(slot).NormalScale` |

## Headless Cook Check

```powershell
Tools/bin/Release-windows-x86_64/TomCatCLI/TomCatCLI.exe cook --project Samples/ModelImportAndRendering/Project.tcproj
```

![FBX model import and rendering](../../docs/portfolio/2026-12-07/06-3d-model-import-render.gif)

![3D asset inspection, import settings and preview](../../docs/portfolio/2026-12-07/09-3d-asset-inspector.gif)
