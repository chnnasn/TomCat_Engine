# 模型导入与渲染（ModelImportAndRendering）

[English](README.md) | 简体中文 · 核对日期：2026-12-07 · [文档索引](../../docs/README.md)

本示例完整展示 TomCat Engine 的 3D 生产级 FBX 模型导入与自定义着色器渲染流程：保留原始高骨数角色模型不删减骨骼（引擎通过动态 `RGBA32F` 骨骼调色板纹理支持最高 65,535 骨骼），结合模型子网格共享顶点缓冲、Vulkan `DEVICE_LOCAL` 常驻显存缓冲、35 个 `.tcmat` 材质槽、自定义 NPR/PBR 混合着色器 `ClukayToon.glsl`、三点棚拍布光以及 C# `MaterialInstance3D` 运行时法线贴图实时切换。

## 打开与运行

1. 通过 TomCat Hub 打开 `Samples/ModelImportAndRendering/Project.tcproj`，或直接命令行启动：
   ```powershell
   & ./Editor/bin/Release-windows-x86_64/TomCatInut/TomCatInut.exe Samples/ModelImportAndRendering/Project.tcproj
   ```
2. 打开 `Assets/Scene/sample.tomcat`，在 **Game** 视口查看构图（或切到 **Scene** 自由旋转观察）。
3. 点击 **Play**：`StudioShowcase.cs` 会驱动三点棚拍灯光（`Key Light`、`Hybrid Cool Fill`、`Hybrid Warm Rim`）360° 绕角色旋转，平滑推拉展示全身与服装细节特写，并周期性切换服装/皮肤的法线贴图强度（`MaterialInstance3D.NormalScale`），同时在 Console 输出当前状态。
   - **N 键**：手动切换法线贴图开 / 关
   - **Space 键**：暂停 / 恢复光源绕行

## 示例技术要点

| 模块 | 资产与实现 |
| --- | --- |
| **高骨数 FBX 导入** | `Assets/Models/ClukayMaid.fbx`（73,182 顶点、111,365 三角形、35 子网格、>128 骨骼），原样导入不修改模型，通过 `.tcmeta` 配置 `modelScale: "0.01"` 与 `flipUVs: "false"` |
| **NPR/PBR 混合着色器** | `Assets/Shaders/ClukayToon.glsl`（兼容 OpenGL 4.5+ / Vulkan 1.2）：半兰伯特柔和卡通渐变与分材质阴影偏色、RMO 贴图 GGX 镜面反射、双瓣 Kajiya-Kay 各向异性头发高光、皮肤包裹次表面散射、偏导副切线法线、IBL 与级联阴影 |
| **多材质槽配置** | `Assets/Materials/00_Face.tcmat` 至 `34_Emotion1_Hidden.tcmat` 共 35 份 `.tcmat` 材质与 39 张反照率/RMO/法线/头发高光遮罩贴图 |
| **三点棚拍布光** | 带阴影方向光 `Key Light` + `Hybrid Cool Fill` 冷补光 + `Hybrid Warm Rim` 暖轮廓光 + 深灰影棚 `Studio Environment` 与 `Display Plinth` 展台 |
| **运行时脚本演示** | `Assets/Scripts/StudioShowcase.cs`，调用 `World.Find`、`Transform` 与 `MeshRenderer.MaterialInstance(slot).NormalScale` |

## 无界面烘焙校验

```powershell
Tools/bin/Release-windows-x86_64/TomCatCLI/TomCatCLI.exe cook --project Samples/ModelImportAndRendering/Project.tcproj
```

![FBX 模型导入与渲染](../../docs/portfolio/2026-12-07/06-3d-model-import-render.gif)

![3D 资源检查、导入设置与预览](../../docs/portfolio/2026-12-07/09-3d-asset-inspector.gif)
