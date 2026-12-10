# TomCat 游戏项目模板

[English](README.en.md) | 简体中文 · 核对日期：2026-12-07 · [文档索引](../../docs/README.md)

将整个模板目录复制到新的游戏目录，连同隐藏的 `.gitignore` 和 `.gitattributes` 一起复制。在 TomCat Hub 中添加并打开副本的 `Project.tcproj`。默认项目使用 TomCat 0.8.0 和 2D 模式，入口场景是 `Assets/Scene/Main.tomcat`。按 Play 可看到主相机的蓝色背景。

## 创建游戏

1. 在 `Project.tcproj` 填写游戏名和描述，在 Project Settings → Player 设置产品名和公司名。产品名决定导出目录和启动程序名。
2. 制作 3D 游戏时，在打开项目前将 `Project.tcproj` 的 `Template` 改为 `3D`，再在编辑器将主相机投影设为 Perspective 并保存场景。两种模式共用下表中的目录。
3. 在 Build Settings 中维护入口和场景顺序。移动资源时一起保留同名 `.tcmeta`，并同步构建设置的路径提示、脚本中的路径以及按路径分配句柄的生成器。

## 目录与版本控制

| 路径 | 用途 | 版本控制 |
| --- | --- | --- |
| `Project.tcproj`、`ProjectSettings/` | 引擎版本、项目模式、入口场景、Player 设置及项目使用的脚本编译配置 | 提交，旧迁移备份除外 |
| `Assets/Scene/`、`Assets/Scripts/` | 场景和游戏运行时脚本 | 提交资源及其 `.tcmeta` |
| `Assets/Art/`、`Assets/Audio/`、`Assets/Fonts/` | 图片、图集、声音和字体 | 按需创建并提交 |
| `Assets/Models/`、`Assets/Textures/`、`Assets/Materials/`、`Assets/Shaders/` | 模型、贴图、材质和着色器 | 按需创建并提交，含作为模型导入的 `.obj` |
| `BuildTools/` | 在开发机运行的导入、生成、打包、回归脚本及输入清单 | 提交团队需要的工具和输入 |
| `Config/` | 设计人员直接修改的数值、关卡或文案 | 使用数据生成流程时提交，并说明生成命令 |
| `SourceArt/` | 可编辑美术源稿 | 由项目按授权和重建需要决定，例外写在项目 README 和忽略规则里 |
| `docs/`、`LICENSE`、`CREDITS.md`、`ASSET-LICENSE.md` | 开发说明、代码和素材的许可与归属 | 按项目实际情况提供 |
| `Build/` | 导出目录、测试 Player、发行包及 `verify/` 中的日志和截图 | 忽略 |
| `Library/`、`Cache/`、`UserSettings/` | 导入缓存、编译中间文件和个人编辑器设置 | 忽略 |

## 构建与验证

使用和项目匹配的 Editor，在 Build Settings 执行 **Build Player**。默认 Windows 产物为 `Build/MyGame/MyGame.exe` 和同级 `MyGame_Data/`。从源码构建引擎时，也可在游戏根目录执行以下 PowerShell 命令，将 `$engine` 指向本机引擎仓库。

```powershell
$engine = 'E:/Github/TomCat_Engine'
$cli = Join-Path $engine 'Tools/bin/Release-windows-x86_64/TomCatCLI/TomCatCLI.exe'
$template = Join-Path $engine 'Editor/bin/Release-windows-x86_64/TomCatInut/Packages/PlayerTemplates/win-x64'
& $cli build --project "$PWD/Project.tcproj" --template $template
if ($LASTEXITCODE) { throw 'TomCat build failed' }
```

从干净检出导出并启动游戏，核对入口场景和资源引用，再运行 `git status --short` 检查缓存与产物是否被忽略。回归脚本优先使用本次导出的 Player 和游戏包。将本 README 替换为游戏说明时，保留引擎版本、打开方式、构建和验证步骤。
