# Six 3D Primitives

English | [简体中文](README.md) · Reviewed 2026-12-07 · [Documentation index](../../docs/README.en.md)

Open `Samples/Primitives3D/Project.tcproj` in TomCat Hub (or pass it directly to `TomCatInut.exe`), then open `Assets/Scene/sample.tomcat`. Left to right in the Game view: **Cube**, **Sphere**, **Capsule**, **Cylinder**, **Plane**, and **Quad**. All meshes use built-in procedural geometry and PBR materials with no external asset dependencies.

Right-click in Hierarchy → **3D Object** to create any of the six primitives, or switch shapes via the `Primitive` dropdown on `MeshRenderer`.

- **Cube**: edge length 1.
- **Sphere**: diameter 1.
- **Capsule**: Y-aligned, total height 2, diameter 1.
- **Cylinder**: Y-aligned, height 2, diameter 1, capped top and bottom.
- **Plane**: horizontal XZ plane facing `+Y`, default 10×10 with 10×10 subdivisions.
- **Quad**: vertical XY plane facing `+Z`, default 1×1, two triangles.

In this showcase, `Plane` is scaled to `1.3×1.3` and `Quad` faces the camera for side-by-side comparison. Legacy scenes using `Primitive=2` preserve their original vertical geometry and now display as `Quad`.

![Six built-in primitives in the Vulkan Player](../../docs/portfolio/2026-12-07/3d-primitives.png)

Offline render preview: [preview.png](preview.png)
