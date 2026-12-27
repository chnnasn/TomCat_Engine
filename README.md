# TomCat Engine

TomCat is an open-source C++20 engine for 2D and 3D games. Create a project in the Hub, edit scenes and gameplay assets in the Editor, write game logic in C#, and export a standalone Player with its own .NET runtime.

**English** · [简体中文](README.zh-CN.md) | [Build](#building) · [Showcase](#showcase) · [Scripting API](Managed/README.md) · [CLI packaging](Tools/TomCatCLI/README.md) · [Documentation](docs/README.en.md)

**C++20 · .NET 10 · OpenGL / Vulkan · ImGui · Box2D · Jolt Physics · MIT**

## Start here

| Goal | First step |
| --- | --- |
| Make a game | Copy the [starter project](Templates/GameProject/README.en.md), open `Project.tcproj` through the Hub, and press Play |
| Run the Editor from source | Build `TomCatInut` using the [Windows instructions](#building) or the [Linux guide](docs/LINUX.zh-CN.md) |
| Change character controls and combat | Explore bindings, combo timing and hit effects in [Ember Pass](Samples/EmberPass/README.zh-CN.md) |
| Verify a packaged game | Run the [gameplay checks](#gameplay-checks) and compare with the [implementation and test record](docs/INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md) |

## Current Branch Purpose

`main` integrates the desktop engine, Editor, Hub, Player and experimental [Web target](Web/README.md). The [product version](TomCat/src/TomCat/Core/Version.h) is **1.1.0**. This page describes the source tree. For packaged tools, check the [release tag](https://github.com/chnnasn/TomCat_Engine/releases/tag/v1.1.0) and use its matching Player template.

[Project status](docs/PROJECT_STATUS.zh-CN.md) documents platform coverage and acceptance criteria. [Project history](docs/PROJECT_HISTORY.zh-CN.md) tracks branch integration and releases.

## Linux support

Initial Linux x86_64 support targets Ubuntu 24.04 with X11 or XWayland. It covers CMake builds of Editor, Hub, Player and CLI, .NET 10 hosting, OpenAL Soft and native ELF export. See the [Linux build guide and desktop validation limits](docs/LINUX.zh-CN.md).

## Project Overview

| Component | Role |
| --- | --- |
| **Engine** | C++ library for rendering, ECS scenes, assets, physics, input, audio, and UI |
| **Editor** | Visual scene composition, component editing, resource browsing, and Play Mode |
| **Hub** | Project templates, project discovery, and Editor version selection |
| **Managed** | C# gameplay API, script compilation, and runtime hosting |
| **Player** | Independent game executable with packaged assets and a private .NET runtime |
| **Web (experimental)** | Emscripten/WebGL2 Player and shared native ImGui editor panels, with a browser host responsible for persistence |

## Gameplay systems and samples

| Sample | Try in the project | Packaged check |
| --- | --- | --- |
| [Ember Pass](Samples/EmberPass/README.zh-CN.md) | Edit [PlayerControls.tcinput](Samples/EmberPass/PlayerControls.tcinput) and [Hit.tcvfx](Samples/EmberPass/Hit.tcvfx). Follow a hit through combat, audio and two particle branches | 250 ms input buffer, persistent rebinding, menu isolation, lock-on and combat replay |
| [PathVillage](Samples/PathVillage/README.zh-CN.md) | Edit portals in [Village.tcnav](Samples/PathVillage/Assets/Data/Village.tcnav) and steer a character using Recast and Detour | Load rooms on demand, open doors, check the landing surface and unload the previous room |
| [Beacon Valley](Samples/BeaconValley/README.zh-CN.md) | Generate terrain and rules with `--single-terrain --pcg`, preview foliage and apply it to the scene | Compare placement counts and signatures over two 49-tile tours |
| [Night Station](Samples/NightStation/README.zh-CN.md) | Press M to see how [Gait.tcmotiondb](Samples/NightStation/Assets/Gait.tcmotiondb) drives the locomotion blend tree | Check the idle, walk and run selection sequence |

### Assets and runtime

- **Input** — Open `.tcinput` to edit defaults. Player Input links an asset and player slot to generated C# actions. Player overrides persist separately. `PlayerInputManager` handles exclusive gamepad pairing, joining and reconnection. Existing scripts can still call `Input.GetKey()`.
- **Navigation and AI** — `.tcnav` describes portals and local path settings. `RegionAgent` supplies steering targets to the character controller. Guards use perception memory, per-agent blackboards and `.tcbt` behavior trees.
- **Events and effects** — A hit can trigger a `.tcaudiobank` event and a `.tcvfx` effect. VFX Graph supports branching, parameter editing, single-step preview and undo. Desktop compute shaders compact live instances and generate indirect draws. Ember Pass includes a CPU fallback.
- **World and animation** — `.tcpcg` rules place foliage from a seed and terrain samples. Applying a tile protects hand-edited groups. Saving the scene then rebuilds HLOD proxies incrementally. `.tcmotiondb` matches speed and trajectory features to clips.
- **Diagnostics** — Input Debugger shows paired devices, actions and replay results. Physics Capture records simulation steps for inspection in `.tcphyscap` files.

The [input plan](docs/INPUT_SYSTEM_PLAN.zh-CN.md) and [gameplay plan](docs/GAMEPLAY_SYSTEMS_PLAN.zh-CN.md) describe design goals. See the [implementation record](docs/INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md) for available APIs, limitations and verification steps.

### More samples

| Topic | Starting points |
| --- | --- |
| 2D games and physics | [CoinRunner](Samples/CoinRunner/README.md) · [PhysicsPlayground](Samples/PhysicsPlayground/README.en.md) |
| 3D basics and materials | [Primitives](Samples/Primitives3D/README.en.md) · [PBR lighting](Samples/PBRLighting/README.en.md) · [Model import and rendering](Samples/ModelImportAndRendering/README.md) |
| Animation, cameras and sound | [Production3D](Samples/Production3D/README.md) · [Six Second Sprint](Samples/Cinematics/README.zh-CN.md) |
| Terrain and streaming | [LargeWorld 7×7 partitions and voxel brushes](Samples/LargeWorld/README.zh-CN.md) |

## Showcase

### Hub project templates

From the projects page, open New Project and select the 2D and 3D templates.

![Hub project templates](docs/portfolio/2026-12-07/01-hub-templates.gif)

### 2D physics simulation

A 2D rigid body falls under gravity, collides with the platform and comes to rest.

![2D physics simulation](docs/portfolio/2026-12-07/02-2d-physics-play.gif)

### 2D gameplay and C# scripting

C# scripts handle character movement, coin collection and score updates.

![2D gameplay and C# scripting](docs/portfolio/2026-12-07/03-2d-coinrunner.gif)

### PBR materials and lighting

The camera arcs around two rows of spheres. Roughness increases from left to right, spreading the highlights across the blue dielectric and gold metallic surfaces.

![PBR materials and lighting](docs/portfolio/2026-12-07/04-3d-pbr-lighting.gif)

### 3D skeletal animation

The camera orbits a single skinned character from Ghost Survivor, showing the same walk cycle from the front, side and three-quarter views.

![3D skeletal animation](docs/portfolio/2026-12-07/05-3d-skeletal-animation.gif)

### FBX model import and rendering

The sample’s StudioShowcase script turns the imported character and moves the camera under studio lights.

![FBX model import and rendering](docs/portfolio/2026-12-07/06-3d-model-import-render.gif)

### 3D particles and runtime controls

During Play, a script ramps one emitter from 5 to 180 particles per second and back. The readout shows the current emission rate.

![3D particles and runtime controls](docs/portfolio/2026-12-07/07-3d-particles.gif)

### 3D physics simulation

Jolt rigid bodies fall under gravity, collide, tumble and form a pile.

![3D physics simulation](docs/portfolio/2026-12-07/08-3d-physics.gif)

### 3D asset inspection, import settings and preview

Inspect FBX submeshes, LODs, skeleton and 3D preview, then change the import scale from 0.0100 to 0.0080 and reimport the model.

![3D asset inspection, import settings and preview](docs/portfolio/2026-12-07/09-3d-asset-inspector.gif)

### Editor workflows

The following Editor workflows were recorded on 2026-09-20 at source revision 8393eeb.

#### Asset Inspector and import settings

Inspect entity components, asset summaries and image import settings.

![Asset Inspector and import settings](docs/portfolio/2026-09-20/02-asset-inspector.gif)

#### Console log search

Search compilation logs and inspect the selected message.

![Console log search](docs/portfolio/2026-09-20/03-console-search.gif)

#### Profiling and Timeline

Start and stop sampling, select a frame and switch between Hierarchy, Timeline and profiling modules.

![Profiling and Timeline](docs/portfolio/2026-09-20/04-profiler.gif)

#### Play, pause and step controls

Watch the block land, then operate Pause, Step and Stop.

![Play, pause and step controls](docs/portfolio/2026-09-20/05-play-controls.gif)

[Recording notes](docs/portfolio/README.en.md)

## Features

- **2D rendering**: shared OpenGL/Vulkan RHI for batched sprites (`FlipX`/`FlipY`), custom sprite material shaders, lines, circles, `PixelPerfectCamera2D`, framebuffer Scene/Game views, entity picking, color grading, palette-swap & mask/iris post-process transitions, Sprite Atlas subassets, animation clips, unified `Animator` / `ParticleSystem` components (shared by 2D and 3D; legacy `SpriteAnimator` / `ParticleSystem2D` remain as compatibility facades), `Tilemap2D`, and 2D lighting
- **3D rendering & model import**: shared OpenGL/Vulkan RHI with six built-in primitives, OBJ/FBX/glTF/GLB import (`modelScale`, `flipUVs`, `importAnimations`, tangent frames, embedded textures, LOD chains, shared model vertex buffers), GPU-driven indirect culling/instancing, PBR metallic/roughness `.tcmat` materials & `MaterialInstance3D`, baked IBL, HDR skies, directional/point/spot lights, cascaded shadow maps, HDR post-processing (SSAO, bloom, tone mapping, FXAA), Toon/Unlit shading, stylized outline & fog, and custom 3D `.glsl` shaders
- **3D skeletal animation & VFX**: GPU skinning via dynamic `RGBA32F` bone palette texture (up to 65,535 bones), `SkinnedMesh`, `Animator3D` (Play, CrossFade, `OnFrame`, `AlwaysUpdate`, `BoundsPadding`; the skeletal binding of the unified `Animator` component), `AnimationStateMachine`, AvatarMask-style overlay layers (`SetLayerClip`), procedural bone overrides (`SetBoneRotationOverride`, `AimBoneAt`), `BoneAttachment` sockets, plus `ParticleSystem3D` (the 3D binding of the unified `ParticleSystem` component), `TrailRenderer3D`, and `LineRenderer`
- **2D & 3D physics**:
  - **2D (Box2D)**: project-configurable gravity & fixed timestep, explicit/implicit static bodies, Box/Circle/`TilemapCollider2D`, triggers, collision matrix, ray/AABB queries, `DistanceJoint2D`, `RevoluteJoint2D`, and `WeldJoint2D`
  - **3D (Jolt Physics)**: `Rigidbody3D`, Box/Sphere/Capsule/Mesh colliders, `CharacterController3D`, triggers, collision/trigger callbacks, `Physics3D` raycast/shape-cast/overlap queries, Physics 3D Project Settings & layer matrix, and Scene collider gizmos
- **Scene system**: ECS entities, hierarchy, stable UUIDs, strict YAML serialization (schema v11), ordered Build Settings, asynchronous reads with activation control, additive ownership in a shared runtime world, persistent roots, and explicit unloading
- **Asset identity workflow**: stable `AssetHandle` references, `.tcmeta` schema-v2 sidecars, ImporterRegistry, SHA-256 artifact keys, derived-data cache, dependency tracking, and background ImportCoordinator with debounced content monitoring, reverse-dependent reimport, and main-thread publication
- **C# scripting**: .NET 10 project compilation, serialized Inspector fields (`[SceneReference]`, `AnimationCurve`, `LayerMask`, `ScriptableObject`, `SerializableEvent`), collectible Play domains, fast Play re-entry, `MonoBehaviour` lifecycle, `GetComponent<T>()` for C# script classes, full `Quaternion` & `Math3D`, `Physics3D`, `Animator3D`, `MaterialInstance3D`, `Tween`/`Sequence`, `StateMachine`, `EntityPool`, `SpriteBar`, scoped tasks/coroutines, portable PDBs, last-good assemblies, and bundled pure-managed NuGet/project/local DLL dependencies. See [Managed scripting](Managed/README.md) and the [dependency guide](docs/CSHARP_DEPENDENCIES.md).
- **Prefabs**: LocalID subtrees and reference remapping, linked editor updates, overrides, Apply/Revert, nested Prefabs and variants; runtime C# `Instantiate` retains snapshot semantics. See the [Prefab workflow](docs/PREFAB_WORKFLOW.zh-CN.md).
- **Input and gameplay** — [Action assets, device pairing, navigation, behavior trees, effects and procedural placement](#gameplay-systems-and-samples)
- **Runtime text and UI**: TTF/OTF/TTC fonts, deterministic on-demand glyph atlases, strict UTF-8 with explicit primary/CJK/emoji fallback chains, `<color>` rich-text markup, world text, and Canvas/RectTransform/Image/Text/Button/Slider/ScrollView/InputField/EventSystem/LayoutGroup/Theme/Localization components with DPI-aware layout and OS IME commits
- **Audio**: WAV, OGG/Vorbis and MP3 import, in-memory clips, automatic streaming for large clips with resident fallback, `AudioSource.PlayOneShot` voice pooling, 2D/3D spatial audio, Null/XAudio2/OpenAL Soft backends, device-loss fallback, and Master/Music/SFX buses
- **Editor**: dockable Scene/Game/Hierarchy/Inspector/Project/Console/Profiler panels, saved layouts, positional `.tcproj` launch argument, resource Inspector with import Apply/Revert, real image thumbnails, searchable diagnostics, Undo/Redo, autosave/recovery, project locking, and user settings
- **Standalone Player & CLI**: path-free `.tcpak` **v9** packages with per-entry SHA-256, independent non-Editor executable, startup video & `--render-diag`/`--screenshot`/`--test-arg`, versioned PlayerSettings/BootManifest, hashed win-x64 and linux-x64 Player Templates, bundled private .NET runtime, plus `TomCatCLI` `cook`, `build`, `pak --inspect`, `fix-scene`, and `--asset-report`
- **Hub**: project creation and discovery, identity-based Editor installation scanning and version selection, exact executable-path launching, and per-user recent-project state
- **Performance tools**: visual CPU timeline, asynchronous GPU frame timing, draw statistics, process memory and tracked resource estimates; see [profiling and C# debugger setup](docs/DEBUGGING_AND_PROFILING.md)
- **Regression coverage**: one Release entry point for managed ABI/lifecycle, **17 native regression executables** (including OpenGL RHI, Renderer3D, `Editor3DRegression`, `Physics3DRegression`), application builds, Player templates, C# Player startup, CoinRunner, module publishing and Editor automation workflows; separate Vulkan validation/multi-viewport and Web browser suites

## Current Scope

- Development platforms: **Windows x64** and initial **Linux x86_64** support targeting Ubuntu 24.04; Linux desktop interaction and physical devices still require acceptance testing.
- Windows rendering: **Vulkan 1.2** by default when supported (with `DEVICE_LOCAL` resident static vertex/index buffer caching and deduplicated submission retention), with automatic **OpenGL 4.6** fallback (or OpenGL 4.5 if 4.6 is unavailable); see [RHI and Vulkan setup and limitations](docs/RHI_VULKAN.zh-CN.md). Linux supports **Vulkan 1.2** and **OpenGL 4.5+** on X11/XWayland. Native Wayland remains future work.
- Experimental browser target: **WebGL2 + SharedArrayBuffer/Workers**; see [Web setup and limitations](Web/README.md). Managed C# runs through the .NET browser-wasm host, and resident audio uses WebAudio. Streaming audio, custom cooked SPIR-V shaders and multisample framebuffers remain unsupported.
- Engine scope covers **both 2D and 3D**: Box2D 2D physics, Jolt Physics 3D, GPU skeletal animation (up to 65,535 bones), PBR & stylized Toon/custom-shader 3D rendering, 3D VFX (`ParticleSystem3D`/`TrailRenderer3D`/`LineRenderer`), and full C# scripting across OpenGL and Vulkan. See the [3D guide](docs/OPENGL_3D.zh-CN.md).
- Source development requires the **.NET 10 SDK** to build TomCat itself. Packaged Windows Editors carry a pinned private SDK for game-script compilation. Linux source builds discover the SDK through `DOTNET_ROOT_X64`, `DOTNET_ROOT` or PATH; a complete Linux Editor distribution remains separate work.
- Exported Players carry a private .NET runtime and do not require a global .NET SDK. Windows exports include the required C++ runtime DLLs; Linux exports are ELF executables that require compatible system graphics, audio and runtime libraries.
- Native managed dependencies and NuGet content assets remain unsupported; not every NuGet package is compatible. C# debugging uses an external IDE attached to the Editor; scripts are recompiled and updated after stopping Play. Play Mode hot replacement is unsupported. See [production capabilities and limits](docs/P1_PRODUCTION.md).

Historical acceptance records (`b04d81d8` 2026-10-17 Windows Release & Managed Web CI and 2026-10-16 Vulkan hardware integration report) remain documented verbatim in [PROJECT_STATUS.zh-CN.md](docs/PROJECT_STATUS.zh-CN.md#验收记录). On **2026-12-07**, `Renderer3DRegression --gpu` (Vulkan & OpenGL) and `RHIRegression` (Vulkan) were re-verified locally on Windows x64 after the dynamic bone palette and Vulkan `DEVICE_LOCAL` buffer cache updates.

## Building

The following instructions cover Windows. For Linux, install the dependencies in the [Linux guide](docs/LINUX.zh-CN.md), then run `bash Scripts/Linux_Build.sh` from a `main` checkout. It builds native and managed targets, stages a Player template and runs CTest.

### Dependencies

- Windows x64 with a Vulkan 1.2-capable GPU/driver, or OpenGL 4.5+ for fallback (4.6 preferred); the full native regression suite explicitly uses OpenGL
- Visual Studio 2022 (Desktop development with C++)
- CMake 3.22+
- .NET 10 SDK (required to compile project C# scripts in the Editor)

> Both rendering backends use ShaderC and SPIRV-Cross supplied by the `vendor/VulkanSDK` submodule (VulkanSDK-Windows). Automatic selection safely checks for a compatible Vulkan loader and driver, including in headless tools; a missing Vulkan runtime falls back to OpenGL. Vulkan validation additionally requires the Khronos validation layer.

### Steps

1. Run `git clone --recurse-submodules https://github.com/chnnasn/TomCat_Engine.git` and change into `TomCat_Engine`.
2. Configure the unified CMake workspace (Visual Studio 2022 x64):
   - `cmake --preset windows-x64` (or run `Scripts\Win_GenProjects.bat`)
3. Build from the generated `build\windows\TomCat.sln` in Visual Studio 2022 (Release x64), or from the command line:
   - `cmake --build --preset windows-release --target tc_apps` (apps) or `--target tc_tests` (tests)
4. Press F5 in Visual Studio to launch the editor. If an existing solution still selects `ALL_BUILD`, right-click `TomCatInut` in Solution Explorer and choose **Set as Startup Project**. `ALL_BUILD` is a build-only target.

Web uses its own [CMake/Emscripten build](Web/README.md).

Source-build executable locations (Release x64):

| Application | Path from the repository root |
| --- | --- |
| Editor | `build/windows/bin/Release/TomCatInut/TomCatInut.exe` |
| Hub | `build/windows/bin/Release/Manager/Manager.exe` |
| Headless CLI | `build/windows/bin/Release/TomCatCLI/TomCatCLI.exe` |
| Player | `build/windows/bin/Release/TomCatPlayer/TomCatPlayer.exe` |

The packaged Editor is named `TomCat.exe`; rebuilding the source executable does
not update an already packaged or separately installed copy. Point Hub Settings
at the intended Editor installation before creating or launching a project.

### Renderer selection and tests

Desktop Editor, Hub, CLI and Player automatically prefer Vulkan. An unset `TC_RENDERER` or `auto` enables this policy; `vulkan` and `opengl` force that backend. Forced Vulkan reports unsupported hardware instead of falling back. Select before starting the process:

```powershell
$env:TC_RENDERER = 'auto' # optional; Vulkan when supported, otherwise OpenGL
& ./build/windows/bin/Release/TomCatInut/TomCatInut.exe
```

New desktop cook/build outputs contain precompiled shaders for both backends,
so a Player can select Vulkan or fall back to OpenGL on its own machine. Older
single-backend packages require their original backend or a recook. Web
continues to use WebGL2. Vulkan currently supports single-sample framebuffers;
see the [backend capabilities and limits](docs/RHI_VULKAN.zh-CN.md).
Rebuild Player Templates with `Scripts/Build-PlayerTemplate.ps1 -Build` before
publishing: template format 2 is required to load the new shader bundles.

Run these checks sequentially:

```powershell
# This broad suite explicitly uses OpenGL, including on CI software drivers:
powershell -ExecutionPolicy Bypass -File Scripts/Run-Regressions.ps1 -Configuration Release -Log
# Checks automatic selection, fallback, overrides and initialization:
powershell -ExecutionPolicy Bypass -File Scripts/Run-BackendSelectionRegression.ps1
# Requires a Vulkan GPU/driver and the Khronos validation layer:
powershell -ExecutionPolicy Bypass -File Scripts/Run-RHIRegression.ps1 -Backend vulkan -Validation -MultiViewport
# After building the current tests/CLI, refresh the smoke-test Player template:
./Scripts/Build-PlayerTemplate.ps1 -Configuration Release -Build -Destination ./build/windows/bin/Release/PlayerTemplateRegression
./Scripts/Run-CSharpPlayerSmoke.ps1 -Configuration Release -RequirePlayer -Graphics
```

The complete Release suite includes OpenGL RHI and Editor automation. The
[documentation index](docs/README.md#验证入口) lists Vulkan Editor/Player, Web
build/browser and optional soak checks. Run builds and tests sequentially so a
Managed rebuild does not replace assemblies in use by script compilation tests.
The Player smoke's `-Graphics` mode opens real graphics windows and checks the
same package with automatic selection and forced-unavailable Vulkan fallback,
including the selected-backend logs and script completion code 73. Its default
mode is headless.

## Gameplay checks

Run from the repository root on Windows x64 after configuring CMake. Install the .NET 10 SDK, Python 3 and PyYAML. The script copies or generates projects in a fresh directory, cooks and runs four games sequentially, and writes `result.json`.

```powershell
dotnet build Managed/TomCat.Managed.slnx -c Release
cmake --build --preset windows-release --target TomCatCLI TomCatPlayer TomCatLauncher InputRegression Renderer3DRegression
$run = Get-Date -Format 'yyyyMMdd-HHmmss'
./Scripts/Build-PlayerTemplate.ps1 -Configuration Release -Destination "build/Template-$run"
python -B Scripts/VerifyGameplaySamples.py "build/Gameplay-$run" "build/Template-$run"
```

**Graphics and hardware checks** — The sample suite sets `TOMCAT_E2E_PLAYER_HEADLESS=1` for each Player process to skip window creation. Using `--headless` alone keeps a hidden graphics window for rendering and screenshots. Run `Renderer3DRegression.exe --vfx` separately to verify pixel readback, particle lifetime, indirect draws and picking. Use `--vfx-bench` for GPU timings. Connect two gamepads for `InputRegression.exe --gamepads`. Exit code 77 means too few mapped devices. Each executable is under `build/windows/bin/Release/<target>/`.

**Windows Release results** — Eight native tests, the managed suite and all four packaged samples passed. For 100,000 additive particles at 1080p on an RTX 5060 Laptop GPU, the highest P95 across three isolated runs was **0.099 ms** on OpenGL and **2.631 ms** on Vulkan. The timestamps cover particle compute and drawing only. Physical two-pad hot-plugging and the Editor's manifest update after scene save still need manual verification. [Method and results](docs/INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md#粒子-gpu-计时).

## Directory Layout

```
TomCat/            Engine core (rendering, ECS, physics, ImGui integration)
Editor/TomCatInut/ Editor application
Player/            Independent Windows/Linux x64 game runtime
Managed/           .NET 10 runtime API, source generator, host, and regressions
Builder/Manager/   Hub (project center)
Tests/             Engine regression test projects
Scripts/           Build & packaging scripts
Tools/TomCatCLI/   Headless cook, fix-scene, pak inspect and native Player build commands
Web/               Experimental browser targets, fonts, and WASM protocol regression
Templates/         Reusable starter project template (`GameProject`)
Samples/           Reproducible 2D & 3D sample projects
docs/              Documentation index and recorded demonstrations
vendor/            Third-party SDK submodules (e.g. VulkanSDK-Windows)
```

## Editor and Hub Packaging

**Build tools and templates from the same checkout.** The [v0.8.0 tag](https://github.com/chnnasn/TomCat_Engine/blob/v0.8.0/TomCat/src/TomCat/Core/Version.h) uses Managed API v6. The [current source](TomCat/src/TomCat/Core/Version.h) uses v7. To use the new APIs, rebuild the Editor, CLI, managed assemblies, Player and Launcher together, regenerate the template and cook the game again. See the [historical acceptance records](docs/PROJECT_STATUS.zh-CN.md#验收记录) for earlier package self-checks.

- Local: `Scripts\Package-Editor.ps1` / `Scripts\Package-Hub.ps1`
- CI: push and pull requests run the unified Release regressions; the packaging workflow can publish Editor / Hub / both
- The official Editor download is one EVB-compressed `TomCat.exe`. Editor resources stay in its virtual `Packages` tree; the embedded manifest, Managed toolchain, headless CLI, and win-x64 Player Template are extracted only when the Editor runtime is needed, then verified and atomically cached below `%LOCALAPPDATA%\TomCat\Editor\Runtime` for reuse.
- Run packaged headless builds through `TomCat.exe --cli cook ...` or `TomCat.exe --cli build ...`. The wrapper verifies the same embedded runtime and forwards the command to its cached `TomCatCLI.exe`.
- User settings, layouts, logs, project source, and authoring JSON remain outside the executable and its immutable runtime cache.
- Editor **Build** / **Build And Run** cooks enabled Build Settings scenes into `Game.tcpak`, copies the strict Player Template through staging, verifies every SHA-256 and compatibility version, then atomically publishes the build.

## Status and Roadmap

### Completed 2D Physics Milestone

- [x] Fixed-step Play / Pause / Step / Stop scene state model with a combined Play/Stop toolbar control (no separate Simulate state)
- [x] Scene-only Box/Circle collider visualization and Edit Collider handles
- [x] CircleCollider2D, implicit static bodies, triggers, per-fixture and project-layer collision filtering, queries, motion API, and DistanceJoint2D
- [x] Deferred engine/native-script Collision and Trigger callbacks
- [x] Project Settings for Tags, 16 stable Layers, and the symmetric Physics 2D collision matrix
- [x] Scene schema v11 writing with v11-only reading, registry-backed components, and cooked-package v9 physics round trips
- [x] Physics regression suite (`Scripts\Run-PhysicsRegression.ps1`)

### Completed V1 C#, Player, Scene, and Prefab Milestones

- [x] Managed runtime, source generator, Inspector fields, last-good compilation, deterministic lifecycle/physics callbacks, exception isolation, and collectible Play domains
- [x] Independent win-x64 Player, private .NET runtime, strict versioned/hash-checked template, Build / Build And Run, and Player process smoke coverage
- [x] Shared `ProjectSettings/BuildSettings.json`, `.tcpak` v9 ordered scenes with v9-only Player reading, synchronous safe frame-end SceneManager transitions, and C# SceneManager API
- [x] Snapshot Prefab V1 with stable LocalIDs, hierarchy/Joint/C# Entity remapping, fresh AttachmentIDs, deferred C# creation, Editor creation/drop workflows, and Cook dependency traversal
- [x] Versioned `PlayerSettings.json` for product/icon/display/directory settings, embedded in the BootManifest introduced with TCPAK v6 and retained in v7/v8/v9
- [x] Linked/nested Prefabs, overrides/variants, asynchronous reads, additive scenes, persistent roots and unloading (see the feature guides for scope)
- [x] [Ember Pass](Samples/EmberPass/README.zh-CN.md) is a playable third-person action RPG sample with one editable 7×7 Terrain in a single scene, target locking and cycling, a five-hit chain, armor breaks, a crypt, checkpoint saves and a packaged replay test. [Delivery checks](docs/OPEN_WORLD_VALIDATION.zh-CN.md) cover scene and Prefab round trips, graphics validation and long runs.
- [x] [Complete-game verification sample: CoinRunner](Samples/CoinRunner/README.md) (authoring, scripts, physics triggers, scoring, save persistence, corruption recovery, packaging and headless packaged smoke via `Scripts\Run-CoinRunnerSmoke.ps1`); Editor visuals, controls and IDE breakpoints require separate interactive acceptance.
- [x] General game save system: checksummed versioned slot files with atomic writes, backup rotation, automatic corruption recovery, and the managed `SaveData`/`SaveDocument` API available in Play mode and the Player

### Asset Pipeline and 2D Production

- [x] ImporterRegistry, SHA-256 ArtifactKey generation, derived-data cache, `.tcmeta` schema v2, and dependency graph
- [x] Background ImportCoordinator with content-hash verification, debounce/coalescing, changed-asset plus transitive reverse-dependent reimport, and main-thread registry/resource publication
- [x] Texture import with sRGB settings, mipmap generation, and RGBA8 / BC3 artifacts
- [x] BC1/BC3/BC5, ASTC 4x4 LDR and ETC2 RGBA8 production artifacts, mip chains and CPU fallback; mobile Player targets remain separate work
- [x] Stable Sprite Atlas subassets with a list-based slice editor, Rect/Pivot/Pixels Per Unit/Border metadata, and self-contained Cook/Player payloads
- [x] Deterministic sprite sorting, animation clips, and Animator states/transitions with Bool/Int/Float/Trigger parameters, AnyState, and exit time
- [x] TTF/OTF/TTC Font import, primary/fallback/emoji runtime glyph chains and world Text, plus Canvas/RectTransform/Image/Text/Button/EventSystem/LayoutGroup UI with anchors, pivot, layout, clipping, raycast targeting, DPI scaling, mouse/keyboard/gamepad control, and per-interaction gameplay-input consumption
- [x] Automatic transparent-region/grid atlas slicing, deterministic atlas packing, packed TGA export, and a visual Animator graph editor
- [x] Sparse Tilemap2D authoring, deterministic fixed-step ParticleSystem2D simulation, and global/point 2D lighting for sprites, tiles, and particles
  - Select a Grid or Tilemap in Edit mode to see the grid in Scene, even on an empty map. A Tilemap uses its immediate parent Grid's cell size and gap when present, or its own settings otherwise. The lines stay out of the Game view.
  - The 2D Object menus offer eight built-in sprites and five Tilemap presets. Cells use two coordinates, so the two isometric presets coincide at Z = 0.
  - In Window → 2D → Tile Palette, create or open a palette, choose the active Tilemap and a brush, then drag in Scene. Release to apply or press Esc to exit. Save the palette and scene separately.
  - In a perspective Scene, hold the right mouse button to look around. W/S move forward and back, A/D strafe, Q/E move down and up, Shift boosts speed and the wheel adjusts it. In 2D, right drag pans.
  - See the [editor interaction checklist](docs/EDITOR_PANEL_INTERACTIONS.zh-CN.md) (Chinese) for panel selection, bindings, focus, and save behavior.
  - Open **Animator → Layers & Curves** on a skeletal Controller to blend clips, trees, or independently timed states. Layers share the Controller's transitions and parameters. Bone weights and phase curves control the blend. During Play, select a bound actor and use **Pause on state** to inspect a pose.
  - See the [authoring and debugging guide](docs/EDITOR_PANEL_INTERACTIONS.zh-CN.md#制作与调试操作) for recovery copies, frame breakpoints, render pass controls, terrain brushes, per-cell HLOD builds, and UI layout previews.

### Engine Systems and Tooling

- [x] Input Actions editor, generated C# wrappers, per-slot overrides, gamepad pairing, contexts and replay
- [x] Region portals and local paths, behavior trees, perception, audio events and physics capture
- [x] WAV playback and bounded PCM WAV streaming, 2D spatial audio, device-loss fallback, AudioSource/AudioListener, Null/XAudio2/OpenAL Soft backends, and Master/Music/SFX buses
- [x] OGG/Vorbis and MP3 import through bundled decoders, converted to PCM WAV artifacts; custom acyclic gain bus routing (without DSP effects)

Authoring audio playback uses validated imported DDC artifacts; cooked Players read validated TCPAK ranges. Vorbis and MP3 are decoded during import, so streaming currently reads PCM rather than compressed audio.

- [x] Undo/Redo, autosave/recovery, and project locking
- [x] Editor Console with severity counts/filtering, duplicate collapsing, Clear-on-Play, and structured script/runtime diagnostics
- [x] Editor Profiler: CPU Hierarchy/Timeline, asynchronous GPU timing, rendering counters, memory/resource baselines and CPU trace export
- [ ] GPU draw-call breakdown and managed heap object/reference analysis
- [x] Run managed/native/Player Release regressions on push/PR CI
- [x] Component registry/reflection, opaque missing-component preservation, and the SCB/ComponentApiV1 bridge


- [x] RHI integration with Vulkan preferred and OpenGL fallback, DPI font rebuilding, color grading, compressed texture fallback, GPU timing and backend-independent automation capture
- [x] Experimental WebGL2 Editor/Player with managed C# lifecycle, Project authoring, scene persistence and saved workspace layouts; see [Web scope](Web/README.md)
- [x] Vulkan frames in flight, `DEVICE_LOCAL` resident static vertex/index buffers, deduplicated retention, and reusable mapped upload pages for dynamic draw snapshots and texture staging
- [x] Initial Linux x86_64 port: CMake, C# hosting, OpenAL Soft, native export and Debug/Release CI; see the [Linux guide](docs/LINUX.zh-CN.md) for tested scope
- [ ] Additional platforms, desktop backends and further Vulkan synchronization/transfer optimization

### 3D Scope

- [x] Branching VFX Graph compilation, live particle compaction, indirect draws and CPU fallback
- [x] PCG foliage placement, incremental HLOD export and sample gait matching
- [x] Model import (OBJ/FBX/glTF/GLB with tangent frames, embedded textures, LOD chains, and shared model vertex buffers), six built-in primitives, lights, PBR `.tcmat` & `MaterialInstance3D`, Toon/Unlit shading, outline/fog, custom 3D `.glsl` shaders, cascaded shadows and HDR environment/IBL rendering through OpenGL/Vulkan
- [x] GPU skeletal animation (`SkinnedMesh`, `Animator3D`, `AnimationStateMachine`, overlay layers, procedural bone overrides, `BoneAttachment`, and dynamic `RGBA32F` bone palette texture up to 65,535 bones)
- [x] Jolt Physics 3D (`Rigidbody3D`, Box/Sphere/Capsule/Mesh colliders, `CharacterController3D`, triggers, layer collision matrix, and `Physics3D` queries)
- [x] 3D VFX (`ParticleSystem3D`, `TrailRenderer3D`, `LineRenderer`) and Scene/Game authoring, picking, component scripting, Prefabs and Player integration
- [x] [Shader Graph](Editor/TomCatInut/src/panels/ShaderGraphPanel.cpp) compilation, live application to a selected mesh and material asset export
- [x] [Lightmap and light probe baking](TomCat/src/TomCat/Lighting/LightmapBaker.h) with incremental updates
- [x] [Animation montages](docs/ANIMATION_MONTAGE.zh-CN.md) with slots, hit notifications and combo windows
- [ ] Verify join, disconnect and reconnect with two physical gamepads and inspect HLOD manifest updates after saving a scene in the Editor

## Format policy

[Version.h](TomCat/src/TomCat/Core/Version.h) defines product and runtime compatibility. Project, Scene and TCPAK readers accept only their current versions. Gameplay assets have separate schemas. For example, `.tcvfx` reads v1, v2 and v3, with branching graphs stored as v3.

| Category | Current version |
| --- | --- |
| Product | 1.1.0 |
| Project / Scene / Prefab | v4 / v11 / v1 |
| TCPAK / Player Template / Save | v9 / v2 / v1 |
| Native API / Managed API / Module ABI | v1 / v7 / v2 |

`TomCatCLI migrate-vfx` converts legacy animation and particle components to the unified `Animator` / `ParticleSystem`. There is no general `--migrate` command for projects or scenes. See [project formats](PROJECT_SYSTEM.md) and the [managed ABI](Managed/README.md).

## AI automation

The opt-in [native automation framework](docs/Automation.md) (Protocol v1 / Workflow v2) exposes **205 structured native operations** registered in `AutomationRegistry` (preserving full backward compatibility with all 85 legacy v1 tools). It covers:

- **Dynamic discovery & unified component reflection**: `engine_get_info`, `capability_list`, `tool_search`, `tool_get_schema`, `operation_execute`, `operation_validate`, `operation_preview`, `component_list`, `component_describe`, and stable component-name configuration (`component_configure` with `"component": "TomCat.Rigidbody3D"`).
- **Atomic transactions, batches & async jobs**: `transaction_begin`/`commit`/`rollback`, `batch_execute` (up to 1,000 staged ops with `$step_id.id` references and single-undo rollback), and `job_list`/`get_status`/`get_progress`/`get_result`/`cancel`/`get_logs`.
- **Visual feedback & auto-diagnostics**: `viewport_capture` (Scene/Game PNG/PPM), `viewport_capture_depth`, `viewport_capture_normals`, `viewport_focus_entity`, `viewport_set_camera`, `viewport_pick_entity`, `viewport_get_visibility`, plus `project_validate`, `scene_validate`, `asset_find_missing`, `asset_find_references`, `script_get_diagnostics`, `physics_validate`, `navigation_validate`, `rendering_validate`, and `performance_analyze`.
- **15 native engine subsystem modules**: Terrain, Open World (World Partition, Foliage, async HLOD, PCG), Skeletal Animation (Avatar, IK, Montage, Animator3D), Timeline, Navigation, AI (Behavior Tree & Blackboard), Input Actions, 3D Physics, VFX/Particles, Shader Graph, Audio & Mixer, Rendering & Lighting, UI, Data Assets, and Editor Control.
- **Web Editor RPC extensions**: `tomcat.web.v1` (`WebEditorSession`) adds `automation.discover`, `scene.validate`, and `component.configure` by stable name.

Export the authoritative [tool catalog](docs/AutomationTools.json) directly from the compiled Editor binary via `TomCatInut.exe --export-automation-tools docs/AutomationTools.json` and sync it with the companion [TomCat Engine Skills](https://github.com/chnnasn/TomCat_Engine_Skills) MCP adapter. Run `Scripts/Run-AutomationRegression.ps1` to verify the complete workflow without desktop input automation; it supports either desktop backend selected by `TC_RENDERER`.

## Related Projects

- [Ekit](https://github.com/chnnasn/ekit): a friendly, caller-focused header-only ECS library
- [VulkanSDK-Windows](https://github.com/chnnasn/VulkanSDK-Windows): prebuilt Vulkan SDK subset (submodule, no env vars)

## License

[MIT](LICENSE) (c) 2026 chnnasn
