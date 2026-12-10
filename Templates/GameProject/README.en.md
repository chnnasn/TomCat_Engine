# TomCat Game Project Template

English | [简体中文](README.md) · Reviewed 2026-12-07 · [Documentation index](../../docs/README.en.md)

Copy this entire template folder (including hidden `.gitignore` and `.gitattributes`) into a new game directory, then add and open its `Project.tcproj` in TomCat Hub. By default the template targets TomCat 0.8.0 in 2D mode with entry scene `Assets/Scene/Main.tomcat`.

## Starting a New Game

1. Edit `Project.tcproj` with your game name and description, and set Product Name / Company Name under **Project Settings → Player** (Product Name determines the export directory and executable name).
2. For a **3D** game, change `Template: 2D` to `Template: 3D` in `Project.tcproj` before opening, then switch the primary camera projection to **Perspective** and save the scene. Both 2D and 3D projects share the layout below.
3. Manage enabled scenes and entry order in **Build Settings**. Always move `.tcmeta` sidecars together with their assets so `AssetHandle` identities stay stable.

## Directory Layout & Version Control

| Path | Purpose | Git Policy |
| --- | --- | --- |
| `Project.tcproj`, `ProjectSettings/` | Engine version, project mode, entry scene, Player settings, and script build config | Commit |
| `Assets/Scene/`, `Assets/Scripts/` | Scenes and runtime C# scripts | Commit assets + `.tcmeta` |
| `Assets/Art/`, `Assets/Audio/`, `Assets/Fonts/` | Sprites, atlases, audio, and fonts | Commit as needed |
| `Assets/Models/`, `Assets/Textures/`, `Assets/Materials/`, `Assets/Shaders/` | 3D models, textures, `.tcmat` materials, and `.glsl` shaders | Commit as needed |
| `BuildTools/`, `Config/`, `docs/` | Automation scripts, design data, docs, and licenses | Commit as needed |
| `Build/`, `Library/`, `Cache/`, `UserSettings/` | Export outputs, import caches, script build intermediates, and local editor settings | Ignored |

## Building and Verifying

Use **Build Settings → Build Player** in a matching Editor, or build headlessly with `TomCatCLI`:

```powershell
$engine = 'E:/Github/TomCat_Engine'
$cli = Join-Path $engine 'Tools/bin/Release-windows-x86_64/TomCatCLI/TomCatCLI.exe'
$template = Join-Path $engine 'Editor/bin/Release-windows-x86_64/TomCatInut/Packages/PlayerTemplates/win-x64'
& $cli build --project "$PWD/Project.tcproj" --template $template
if ($LASTEXITCODE) { throw 'TomCat build failed' }
```

Export from a clean checkout, launch the standalone Player to verify the entry scene and asset references, and check `git status --short` to confirm caches and build outputs stay ignored.
