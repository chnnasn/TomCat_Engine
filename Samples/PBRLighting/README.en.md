# PBR Lighting

English | [简体中文](README.md) · Reviewed 2026-12-07 · [Documentation index (Chinese)](../../docs/README.md)

Open `Samples/PBRLighting/Project.tcproj` in TomCat Hub (or pass it directly to `TomCatInut.exe`), then open `Assets/Scene/sample.tomcat`. Disable 2D mode in the Scene view to orbit freely; the Game view renders through the configured perspective camera.

The front row of blue cubes is dielectric (`Metallic = 0`), and the back row of gold cubes is metallic (`Metallic = 1`), with roughness stepping from `0.08` to `0.96` left to right. Select `Sun` to adjust light direction and directional shadows, select `Sky and environment` to tune the procedural sky and HDR environment, or select any cube to tweak PBR parameters. The scene uses built-in primitives and procedural sky only (no external asset dependencies).

[Offline render](preview.png) · [3D guide](../../docs/OPENGL_3D.zh-CN.md)

Regenerate this scene and preview capture (overwrites the target scene):

```powershell
Tests/bin/Release-windows-x86_64/Renderer3DRegression/Renderer3DRegression.exe --demo Samples/PBRLighting/Assets/Scene/sample.tomcat
```

[Ten-sphere material comparison](Assets/Scene/MaterialSpheres.tomcat)

![PBR materials and lighting](../../docs/portfolio/2026-12-07/04-3d-pbr-lighting.gif)
