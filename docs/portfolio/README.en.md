# Real-Application Recording Archive

English | [简体中文](README.md) · Asset dates: 2026-12-07 · Reviewed: 2026-12-07 · [Documentation index (Chinese)](../README.md)

## 2026-12-07 whole-window recordings

Recorded from rebuilt Windows Release x64 Hub and Editor windows. Each frame includes the native title bar, controls, moving pointer and application content from one desktop capture. Runtime clips start after Play. [capture.json](2026-12-07/capture.json)

- [Hub project templates](2026-12-07/01-hub-templates.gif)
- [2D physics simulation](2026-12-07/02-2d-physics-play.gif)
- [2D gameplay and C# scripting](2026-12-07/03-2d-coinrunner.gif)
- [PBR materials and lighting](2026-12-07/04-3d-pbr-lighting.gif)
- [3D skeletal animation](2026-12-07/05-3d-skeletal-animation.gif)
- [FBX model import and rendering](2026-12-07/06-3d-model-import-render.gif)
- [3D particles and runtime controls](2026-12-07/07-3d-particles.gif)

- [3D physics simulation](2026-12-07/08-3d-physics.gif)
- [3D asset inspection, import settings and preview](2026-12-07/09-3d-asset-inspector.gif)

## Editor workflows (2026-09-20)

The following Editor workflows were recorded on 2026-09-20 at source revision 8393eeb.

- [Asset Inspector and import settings](2026-09-20/02-asset-inspector.gif) — Inspect entity components, asset summaries and image import settings.
- [Console log search](2026-09-20/03-console-search.gif) — Search compilation logs and inspect the selected message.
- [Profiling and Timeline](2026-09-20/04-profiler.gif) — Start and stop sampling, select a frame and switch between Hierarchy, Timeline and profiling modules.
- [Play, pause and step controls](2026-09-20/05-play-controls.gif) — Watch the block land, then operate Pause, Step and Stop.

Recorded with OBS 32.0.2 from the Windows Release Editor. The GIFs are 1280×680 at 25 fps, retaining the pointer and cropping the taskbar. Profiler samples in Edit mode alongside OBS to demonstrate panel operation. Step is clicked after the block settles. The Inspector shows read-only import settings for an image in Packages.

[Source and binary hashes and cut manifest](2026-09-20/capture.json) · [Export script](export.py)

Export requires the source recording, Python 3.11+ and FFmpeg.

    python docs/portfolio/export.py "PATH/2026-09-20 11-39-52.mp4" --ffmpeg "PATH/ffmpeg.exe"
