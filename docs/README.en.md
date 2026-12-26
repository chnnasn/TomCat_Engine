# TomCat Documentation Index

English | [简体中文](README.md) · Reviewed: 2026-12-26

This index covers repository-owned documentation and integration guides. Third-party docs and licenses under `vendor/` and `TomCat/vendor/` follow their upstream projects.

| Topic | English | 简体中文 |
| --- | --- | --- |
| Project overview, showcase, build & scope | [Overview](../README.md) | [项目总览](../README.zh-CN.md) |
| Delivery status, branch boundaries & acceptance ledger | — | [项目状态](PROJECT_STATUS.zh-CN.md) |
| Feature evolution & Git history | — | [Git 主线记录](PROJECT_HISTORY.zh-CN.md) |
| Starter game project template & Git rules | [GameProject Template](../Templates/GameProject/README.en.md) | [TomCat 游戏项目模板](../Templates/GameProject/README.md) |
| Project layout, assets, scenes & formats | — | [项目系统](../PROJECT_SYSTEM.md) |
| End-to-end usage & migration guide | — | [引擎使用指南](ENGINE_USAGE_GUIDE.zh-CN.md) |
| C# scripting, native ABI & 2D/3D gameplay APIs | [Managed scripting](../Managed/README.md) | [托管脚本](../Managed/README.zh-CN.md) |
| NuGet restore, project refs & managed dependencies | [C# Dependencies](CSHARP_DEPENDENCIES.md) | — |
| Headless cook, `fix-scene`, `pak --inspect` & Player build | [TomCatCLI](../Tools/TomCatCLI/README.md) | [TomCatCLI](../Tools/TomCatCLI/README.zh-CN.md) |
| Linux CMake build, C#, OpenAL Soft & CI | — | [Linux 使用说明](LINUX.zh-CN.md) |
| Experimental WebGL2 Player & Web Editor | [Web guide](../Web/README.md) | [Web 指南](../Web/README.zh-CN.md) |
| Web & Linux CJK UI font provenance | [Font notes](../Web/fonts/README.md) | [字体说明](../Web/fonts/README.zh-CN.md) |
| 3D rendering, PBR, lighting, shadows & dual-backend RHI | — | [3D 指南](OPENGL_3D.zh-CN.md) |
| 2D Box2D physics sample | [PhysicsPlayground](../Samples/PhysicsPlayground/README.en.md) | [PhysicsPlayground](../Samples/PhysicsPlayground/README.md) |
| 2D C# gameplay, triggers & save sample | [CoinRunner](../Samples/CoinRunner/README.md) | [CoinRunner 中文说明](../Samples/CoinRunner/README.zh-CN.md) |
| 3D PBR metallic/roughness lighting sample | [PBRLighting](../Samples/PBRLighting/README.en.md) | [PBRLighting](../Samples/PBRLighting/README.md) |
| 3D built-in primitives sample | [Primitives3D](../Samples/Primitives3D/README.en.md) | [Primitives3D](../Samples/Primitives3D/README.md) |
| 3D skeletal animation, bone socket VFX & glass sample | [Production3D](../Samples/Production3D/README.md) | [Production3D 中文说明](../Samples/Production3D/README.zh-CN.md) |
| 3D FBX model import (>128 bones) & hybrid shader sample | [ModelImportAndRendering](../Samples/ModelImportAndRendering/README.md) | [模型导入与渲染](../Samples/ModelImportAndRendering/README.zh-CN.md) |
| Editor native automation framework & 205-tool catalog (Workflow v2) | [Automation](Automation.md) | [Tool Catalog](AutomationTools.json) |
| Component design principles, controls, layouts & review template | — | [编辑器组件设计规范](EDITOR_COMPONENT_DESIGN.zh-CN.md) |
| Animator & particle unification, migration and delivery plan (proposal) | — | [Animator 与粒子统一方案](ANIMATION_PARTICLE_UNIFICATION_PLAN.zh-CN.md) |
| Real-application showcase recordings & archives | [Recording Archive](portfolio/README.en.md) | [录制说明](portfolio/README.md) |
| RHI & Vulkan integration, validation & limits | — | [RHI 与 Vulkan](RHI_VULKAN.zh-CN.md) |
| Profiling & C# external IDE debugging | [Debugging & Profiling](DEBUGGING_AND_PROFILING.md) | — |
| Texture sampling, TCTX v1/v2 & Cook | [Texture sampling](texture-sampling.md) | — |

## Gameplay systems and verification

Follow the [gameplay checks](../README.md#gameplay-checks) to build a standalone Player. The [verification script](../Scripts/VerifyGameplaySamples.py) cooks four sample projects in a separate directory and writes `result.json`.

- [Ember Pass](../Samples/EmberPass/README.zh-CN.md) covers action input, combos, enemy perception and GPU hit effects.
- [PathVillage](../Samples/PathVillage/README.zh-CN.md) checks portal traversal, room loading and safe landing.
- [Beacon Valley](../Samples/BeaconValley/README.zh-CN.md) explains read-only terrain sampling and editing foliage in a scene.
- [Night Station](../Samples/NightStation/README.zh-CN.md) connects gait selection to the Animator.

The [input plan](INPUT_SYSTEM_PLAN.zh-CN.md) and [gameplay plan](GAMEPLAY_SYSTEMS_PLAN.zh-CN.md) describe proposals. The [implementation record](INPUT_GAMEPLAY_IMPLEMENTATION.zh-CN.md) lists measured results and outstanding checks. These references and sample guides are in Chinese.

On Windows, `Run-Regressions.ps1` invokes 17 native test programs. CTest registers 18 tests in the current Windows build, including `PathVillageRegression`. The gameplay verification run selected eight of those tests.

## Format Versions

Defined in [Version.h](../TomCat/src/TomCat/Core/Version.h): Product `1.0.0`, Project `v4`, Scene `v11`, Prefab `v1`, TCPAK **`v9`**, Player Template `v2`, Save `v1`, Native API `v1`, Managed API `v7`, Module ABI `v2`.

## Latest Desktop Showcase (2026-12-07)

The [recording archive](portfolio/README.en.md) includes nine new GIFs and four earlier Editor workflow GIFs from the Windows x64 Release Hub and Editor, with [capture metadata](portfolio/2026-12-07/capture.json).

## Verification Entry Points

See [the Chinese index](README.md#验证入口) and [root README](../README.md#building) for the complete Windows (`Scripts/Run-Regressions.ps1` covering 17 native regression suites + Managed + CLI + Player + Automation), Vulkan RHI (`Scripts/Run-RHIRegression.ps1`), Web (`Scripts/Run-WebBrowserSmoke.ps1`), and Linux (`Scripts/Linux_Build.sh`) verification commands.
