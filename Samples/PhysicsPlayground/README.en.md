# PhysicsPlayground

English | [简体中文](README.md) · Reviewed 2026-12-07 · [Documentation index (Chinese)](../../docs/README.md)

A minimal sample for TomCat's 2D Box2D physics system: a rotated rectangle drops under gravity onto a static floor, demonstrating `SpriteRenderer`, `Transform`, dynamic `Rigidbody2D`, `BoxCollider2D`, and Play/Pause/Step/Stop scene state isolation.


See [Engine Showcase](../../README.md#showcase) and the [Recording Archive](../../docs/portfolio/README.en.md).

## Running in the Desktop Editor

1. Build and run TomCat Editor (Windows x64 Release):
   ```powershell
   & ./Editor/bin/Release-windows-x86_64/TomCatInut/TomCatInut.exe Samples/PhysicsPlayground/Project.tcproj
   ```
2. Open `Assets/Scene/sample.tomcat` from the Project panel.
3. Click **Play**: the `Square` drops and settles on `Ground`. Use **Pause / Step** to inspect runtime physics, then click **Stop** to restore the authored transform (`Y = 1.5`, `Z = 25°`).

Desktop binaries automatically select **Vulkan 1.2** when supported and fall back to **OpenGL 4.6/4.5**; set `$env:TC_RENDERER = 'opengl'` or `'vulkan'` before launch to override.

| Entity | Authored Configuration |
| --- | --- |
| `MainCamera` | Orthographic camera, sky-blue background |
| `Square` | Position `(0, 1.5, 0)`, Z rotation `25°`, scale `(1.4, 1, 1)`; `SpriteRenderer`, dynamic `Rigidbody2D`, `BoxCollider2D` |
| `Ground` | Position `(0, -1, 0)`, scale `(3, 0.3, 1)`; `SpriteRenderer`, `BoxCollider2D` (implicit static body) |

Scene format is schema v11, project format is schema v4, and no C# scripts are required. Keep `.tcmeta` files alongside assets so `AssetHandle` identities remain intact.

## Reproducing in WebAssembly

`Web/CMakeLists.txt` preloads this directory at `/Samples/PhysicsPlayground`. See the [Web guide](../../Web/README.md) for building and running `tc_web_player_cook_sample()` and `node Web/tests/editor-rpc.cjs build/web-managed-native`.

![2D physics simulation](../../docs/portfolio/2026-12-07/02-2d-physics-play.gif)

[Play, pause and step recording (2026-09-20)](../../docs/portfolio/2026-09-20/05-play-controls.gif)

## 3D physics simulation

Open [Physics3D.tomcat](Assets/Scene/Physics3D.tomcat) in the Editor and enter Play. The script spawns 12 dynamic rigid bodies to demonstrate gravity, collisions and stacking.

![3D physics simulation](../../docs/portfolio/2026-12-07/08-3d-physics.gif)
