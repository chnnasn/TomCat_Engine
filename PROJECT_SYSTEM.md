# TomCat Engine 项目系统

中文文档 · 状态与格式说明核对：2026-12-10，产品版本更新至 0.8.0：2026-12-10 · [文档索引](docs/README.md) · [项目状态](docs/PROJECT_STATUS.zh-CN.md)

## 文件与职责

新游戏可从仓库内的 [TomCat 游戏项目模板](Templates/GameProject/README.md) 起步。模板包含可直接打开和导出的起始场景、共享项目设置、Git 规则，以及 2D 和 3D 项目共用的目录约定。

每个项目使用根目录下的 `Project.tcproj`。该文件是可纳入版本控制的 YAML 项目配置；Hub 的最近打开时间、已知项目列表和本机目录等用户状态不写入项目文件或 `imgui.ini`，而是保存在真实外部目录 `%LOCALAPPDATA%\TomCat\Hub\hub.json`。

Hub 默认在自身 exe 同级创建 `Projects` 和 `Editors`，不依赖启动工作目录。用户可在设置中切换目录，同一位置的 Hub 重启后保留选择。旧配置没有目录归属信息、或 Hub 被复制到新位置时，目录恢复为新 exe 同级的默认值；已有项目文件不会移动或删除。`Editors` 只作为安装扫描目录，创建空目录不会自动安装 Editor。

产品发布版本、Engine Build ID、Project/Scene/Prefab/TCPAK 格式版本、Player Template 和脚本 ABI 版本统一定义在 `TomCat/src/TomCat/Core/Version.h`；C++ 兼容层直接引用这些常量，PowerShell 发布流程通过 `Scripts/VersionTools.ps1` 读取同一文件并拒绝不一致的 Release 版本。

- `Project`：创建、加载、校验、保存及重新加载项目配置。
- `ProjectManager`：扫描项目、维护 Hub 本地状态，并启动对应版本的 Editor。属于编辑器侧的 `TomCatEditor` 库（`TomCatEditor/src/TomCat/Editor/`），Player 不链接它。
- Builder (`Manager.exe`)：项目列表、创建/添加/移除项目和 Editor 版本选择。
- Editor (`TomCat.exe`)：加载项目、按项目模板配置编辑器，并打开启动场景。

## Project.tcproj schema v4

```yaml
SchemaVersion: 4
Project:
  Name: MyGame
  Version: 1.0.0
  Description: 示例游戏项目
  EditorVersion: 0.8.0
  Template: 2D
  AssetDirectory: Assets
```

字段约束：

- `Name` 必须非空。
- `Template` 只能是 `2D` 或 `3D`，且是项目模式的唯一真源；Builder 不再向 Editor 传递额外模式参数。
- `AssetDirectory` 必须是项目内的非空相对路径。
- Content Browser 的当前目录和展开节点属于 Editor 本机状态，保存在项目的 `UserSettings/editor.json`；加载时会限制在项目资源目录内，越界或不存在的路径会被忽略。
- Windows 可从资源管理器将文件或目录拖入 Project 面板，复制到当前资源目录或落点文件夹；项目内拖动默认移动，按住 Ctrl 拖动复制。同名复制自动添加编号，不覆盖已有文件；副本不复制 `.tcmeta` UUID，引用仍指向原资源。符号链接及重解析目录不参与导入。
- `Project` map 只允许上面列出的六个字段；入口场景和场景构建顺序不再保存在 `Project.tcproj`。

## 仅支持当前格式

工程只读写 schema v4；ProjectSettings.json 只接受 v2/v3（写 v3）；BuildSettings.json 和 PlayerSettings.json 必须存在且为 v1；场景只接受 v11，Prefab 只接受 v1，TCPAK 只接受 v9，存档只接受 v1。已注册组件的 SchemaVersion 必须与当前描述符相同。旧版和未来版本均拒绝，不自动升级、不补齐缺失项目设置、不改写输入文件。

项目和场景迁移器、迁移弹窗与 CLI `--migrate` 已删除；如需升级旧工程，请先使用之前的引擎版本离线处理。唯一保留的迁移入口是 `TomCatCLI migrate-vfx`，用于把旧 `SpriteAnimator` / `Animator3D` / `ParticleSystem2D` / `ParticleSystem3D` 组件升级为统一的 `Animator` / `ParticleSystem`，见 [TomCatCLI 指南](Tools/TomCatCLI/README.zh-CN.md)。历史备份不会被此版本删除。资源事务、编辑器自动保存恢复、存档损坏恢复及 SHA-256 校验继续保留。

## ProjectSettings/BuildSettings.json schema v1

```json
{
  "schemaVersion": 1,
  "entrySceneHandle": 14891334345401054091,
  "scenes": [
    {
      "handle": 14891334345401054091,
      "enabled": true,
      "pathHint": "Scenes/Main.tomcat"
    }
  ]
}
```

`BuildSettings.json` 是入口场景与 Scenes In Build 的唯一持久化真源。`scenes` 保留作者顺序；Handle 必须非零且唯一，`pathHint` 只是 `AssetDirectory` 内的作者定位信息。非零 `entrySceneHandle` 必须指向列表中已启用的场景；为 `0` 时没有可运行入口，项目 Cook 会拒绝。schema v4 项目缺少或损坏该文件时加载失败，不从 `Project.tcproj` 回退。

项目文件先写入同目录临时文件；Windows 使用带同目录恢复备份的 `ReplaceFileW` / `MoveFileExW` 原子安装，其他平台使用同文件系统原子重命名，保存结果通过 `bool` 返回给调用方。安装失败时保留已完整写入的临时文件；Windows 若替换中途失败会先尝试恢复原目标，恢复失败则同时保留临时文件和备份，避免清理流程造成二次数据丢失。创建项目会拒绝已有的非空目标目录；若首次保存失败，只逆序删除本次确实创建且仍为空的目录，不递归删除并发出现的内容。

## ProjectSettings/ProjectSettings.json schema v3（兼容读 v2）

可纳入版本控制的项目级 Tag、Layer、2D 碰撞矩阵与 Physics 2D 动力学参数不写入 `Project.tcproj`，而保存在 `ProjectSettings/ProjectSettings.json`：

```json
{
  "schemaVersion": 3,
  "tagsAndLayers": {
    "tags": ["Untagged"],
    "layerNames": ["Default", "", "", "", "", "", "", "", "", "", "", "", "", "", "", ""]
  },
  "physics2D": {
    "collisionMasks": [65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535],
    "gravityX": 0.0,
    "gravityY": -9.8,
    "fixedTimestep": 0.016666668
  }
}
```

Loader 只接受有效 JSON、schema v2/v3 及精确的 lowerCamel 字段集，writer 固定写 schema v3。v2 文件按 v2 字段集解析，`gravityX/gravityY/fixedTimestep` 取默认值（0、-9.8、1/60）；v3 必须包含全部四个 physics2D 字段。`gravityX/gravityY` 必须为有限值，`fixedTimestep` 必须落在 0.001–0.25 秒之间（浮点以 float32 精确十进制写出并回读）。`tags` 必须非空且唯一，第一项固定为 `Untagged`；`layerNames` 始终包含 16 个稳定槽位，第 0 层固定为 `Default`，其余槽位可留空，所有非空名称必须唯一。层数选择 16 是因为 TomCat 2D 适配层的 Category/Mask 均为 16 位。`collisionMasks` 也必须恰好有 16 行，并表示对称矩阵；某一对 Layer 的两个方向不一致时拒绝加载。

新项目会原子写入默认设置，默认所有 Layer 两两允许碰撞。加载必须存在合法的 ProjectSettings.json v2；不再读取旧 .tcsettings 或旧 JSON v1，也不在缺失时回退默认配置。

## ProjectSettings/PlayerSettings.json schema v1

`PlayerSettings.json` 是产品名称、公司/版本、图标、窗口与数据目录的项目真源。新项目创建默认文件，加载必须存在合法的 schema v1 文件；Cook 将其写入 TCPAK v9 BootManifest，Player 在创建窗口前应用。

## 项目结构

```text
MyGame/
├── Project.tcproj
├── ProjectSettings/
│   ├── ProjectSettings.json # Tag、Layer 与 Physics 2D 碰撞矩阵
│   ├── BuildSettings.json   # 有序 Scenes In Build 与入口场景
│   └── PlayerSettings.json  # 产品、窗口与可写目录设置
├── .gitignore          # 忽略 Library、Cache、UserSettings，不忽略 .tcmeta
├── UserSettings/       # Editor 运行时生成，不应提交，也不参与 EVB 打包
│   ├── imgui.ini       # 仅保存布局
│   └── editor.json     # 保存非布局 Editor 状态
├── Library/            # 注册表缓存、导入产物、缩略图；可删除重建，不提交
├── Cache/              # 可选的临时缓存根；可删除重建，不提交
└── Assets/             # 原始项目内容及 .tcmeta；必须提交
    ├── Scenes/
    │   ├── Main.tomcat
    │   └── Main.tomcat.tcmeta
    ├── Scripts/
    └── ...
```

`Assets/` 中每个资源文件都有同名追加后缀的 sidecar，例如
`Textures/Cat.png.tcmeta`。当前 writer 写 schema v2，保存稳定的 64 位 `AssetHandle`、`AssetType`
与版本化导入设置；不保存机器相关的绝对路径。资源文件和 `.tcmeta` 是一个逻辑
整体，移动、重命名和删除必须通过 `AssetManager`，由它同步 sidecar 与
`AssetRegistry`。目录本身不生成 meta，其后代资源仍各自拥有独立 Handle。

`Library/AssetRegistry.yaml` 只是启动缓存，丢失后会从 `Assets/` 与 `.tcmeta`
完整重建；缓存不能凭空恢复没有有效 sidecar 的旧 UUID。资产移动、删除会先在
sidecar 中写入可恢复事务，删除中的源文件暂存于 `Library/DeletedAssets/`，因此进程
中断后下一次 Refresh 可以提交或回滚操作，而不会覆盖同路径下的新文件。
`UserSettings/` 只存个人 Editor 状态，不属于资产系统。

当前资产基础设施包含 ImporterRegistry、SHA-256 ArtifactKey、原子安装的派生数据缓存、依赖图和后台 `AssetImportCoordinator`。Scene/Prefab 的真实 Handle 引用由 `AssetReferenceVisitor` 自动发现，Atlas 子资源会归一化为其父资源；正反向图原子保存到可删除重建的 `Library/AssetDependencies.yaml`，因此重启或删除整个 `Library` 后仍能从作者数据恢复。Coordinator 监控 `Assets/` 中的源文件与 `.tcmeta`，以内容 Hash 而非单纯 mtime 判定真实变化；普通轮询先筛选时间/大小候选，并周期性或按请求执行完整内容校验，因此只触碰 mtime 不会触发重导。连续快速写入会去抖并合并为最终版本；每个批次只导入实际变化的资源及其传递反向依赖，外部修改导入设置也会失效对应 ArtifactKey。

扫描、Hash 与 Importer 工作在后台线程；`PumpMainThread` 才提交 Registry/子资源元数据、清理运行时资源缓存并派发完成事件，GPU 资源发布不会从监控线程发生。停止 Coordinator 会取消并等待在途任务，不再晚到回调。纹理导入已支持 sRGB、Mipmap 及 RGBA8、BC1/BC3/BC5、ASTC4x4、ETC2RGBA8 产物，音频导入支持 OGG/Vorbis 转 PCM WAV；格式与平台边界见 [P1 生产能力](docs/P1_PRODUCTION.md)。压缩产物支持不代表已交付移动 Player 或完成移动设备原生上传验收。

## 启动流程

1. Builder 检查当前项目格式以及 BuildSettings.json、PlayerSettings.json、ProjectSettings.json；缺失、旧版或损坏均拒绝。
2. Builder 使用 Unicode 版 `CreateProcessW` 启动 Editor，仅传递项目文件路径；带空格、非 ASCII 字符和 Windows 长路径的参数会被正确引用。
3. Editor 重新加载项目，从 `Project.Template` 决定 2D/3D 模式。
4. Editor 从 `BuildSettings.json` 读取有序 Scenes In Build，并按 `entrySceneHandle` 从 Registry 解析入口场景。Handle 为 0、未启用、缺失或类型无效时保留空白编辑场景并报告错误，绝不使用 `pathHint` 回退或绑定同路径下的新资源。
5. Editor 启动成功后，Builder 才在本地 Hub 配置中记录最近打开时间。

新建项目的 `sample.tomcat` 由 Builder 直接通过 `SceneSerializer` 生成，不再复制带独立版本字面量的静态场景模板；场景版本与字段集合因此始终来自同一个 writer。

## 布局与用户设置

- Editor 程序根目录的 `imgui.ini` 是只读默认布局，并随 Editor 一起封装进 Enigma Virtual Box。
- Editor 发布物是单个 `TomCat.exe`。只读 Editor 资源封装在 Enigma 的虚拟 `Packages/` 中，Project 面板仍将它与项目 `Assets/` 作为两个同级根节点展示，并在 UI 与所有资产变更入口中强制只读。
- Managed 工具链、`TomCatCLI.exe` 与 `Packages/PlayerTemplates/win-x64/` 位于隐藏的 `.tomcat-runtime` 载荷中。正常 Editor 启动或 `TomCat.exe --cli ...` 会严格校验清单，将整代运行时原子释放到 `%LOCALAPPDATA%\TomCat\Editor\Runtime/<EngineBuildID>/<ManifestSHA256>/`；后续启动通过完成标记和文件身份复用，发现损坏时整代隔离并重新释放。`--product-info-json` 在释放前返回，供 Hub 快速探测版本。
- Editor 启动或切换项目时先加载封装的默认布局，再加载当前可写布局。有活动项目时写入该 `Project.tcproj` 同目录下的 `UserSettings/imgui.ini`；无活动项目时写入真实外部目录 `%LOCALAPPDATA%\TomCat\Editor\editor-layout.ini`。窗口、Docking、Scene 工具栏和 Content Browser 布局均遵循这一选择。
- Editor 的非布局项目状态写入同一项目下的 `UserSettings/editor.json`，不会混入 `imgui.ini` 或 `Project.tcproj`。
- Hub 没有用户可调整布局；它仍封装只读的默认 `imgui.ini`，但最近打开时间、已知项目列表、本机项目目录和 Editor 目录只写入 `%LOCALAPPDATA%\TomCat\Hub\hub.json`。
- `%LOCALAPPDATA%\TomCat\Editor`、`Hub`、`Player` 是 EVB 虚拟树之外的真实文件系统目录；三个产品的 `TomCat.log`、无项目 Editor 布局及上述 Editor 运行时缓存分别写入对应目录，不参与 EVB 打包。
- 构建脚本只把各程序源码目录中的默认 `imgui.ini` 复制到输出目录，不复制运行产生的 JSON 或用户布局。新建项目会生成忽略 `/UserSettings/`、`/Library/`、`/Cache/`、`/ProjectSettings/MigrationBackups/` 和 `/ProjectSettings/.migration-journal.json` 的 `.gitignore`；加载现有项目不改写忽略规则。
- 项目根目录不再读取或生成旧式 `imgui.ini`；它只允许作为 Editor 可执行文件的封装默认布局存在。
- Hub 只读取当前 `hub.json`；文件不存在时使用默认状态，不扫描或迁移旧 INI/YAML 配置。
- Content Browser 的 `editor.json` 使用明确的 `@assets` / `@packages` 根前缀保存导航状态；旧版 Assets 相对路径仍可读取，任何越出这两个根目录的值都会回退到 `Assets/`。

## 场景文件 schema v11

`.tomcat` 当前 writer 输出顶层 `SchemaVersion: 11`、`SceneName` 和 `Entities`；reader 只接受 schema v11。实体、组件以及层级字段必须与对应版本的完整字段集合精确匹配；任何层级出现缺失、重复或未知字段都会被拒绝。实体关系只使用 `Parent`。schema v11 的每个实体额外保存注册表驱动的 `Components` 序列，组件类型和属性都使用显式稳定 UUID；当前缺失的插件组件作为只读 Missing Component 显示，并连同其嵌套 YAML 载荷无损写回。组件注册表、Opaque Missing Component 往返及 SCB/ComponentApiV1 Bridge 已可用，独立模块 SDK 已提供。

每个实体都必须保存 `EntityMetadata`：`GameplayTag` 是项目定义的非空 Tag 字符串，`Layer` 是 0–15 的稳定槽位索引，`HierarchyIcon` 是 `Automatic` 或稳定的显式图标 token。实体名称仍由 `Tag` 组件保存，不与 Gameplay Tag 混用。Inspector 顶部按“图标、启用、名称”排列，并在下一行并排显示 Tag 与 Layer；Inspector 与 Hierarchy 读取同一图标字段，修改后立即同步。新实体默认使用通用 `Entity` 图标；用户主动选择 `Automatic` 后，才按 Camera、Sprite、Rigidbody2D、Collider2D、普通 Entity 的优先级解析。场景中暂时无法在当前项目设置中解析的旧 Tag/Layer 值会保留为 `Undefined`，不会在加载时擅自改写。

Sprite Renderer 必须保存 `Enabled`、`SpriteHandle`、`Color`、`TilingFactor`、`SortingLayer` 和 `OrderInLayer`。`SpriteHandle` 是唯一的 Sprite 来源，可以指向整图 Texture2D，也可以指向 Atlas 子资源；运行时通过资产系统解析并统一走 textured-quad 渲染路径。Handle 为零时不渲染，资源缺失时使用资产系统的缺失资源占位；排序键最终以稳定 Entity UUID 消除同层同 Order 的不确定性。程序化 `DrawCircle` 不作为普通对象的 Sprite 来源，只保留给碰撞体、遮罩和 Gizmo 等工具渲染。Line Renderer 必须保存 `Enabled`、`Color`、局部空间的 `Start`/`End` 以及像素宽度 `Width`。实体 UUID 必须非零且唯一，父子关系会校验缺失引用、多父节点和环。

Sprite 的世界尺寸：Atlas 子资源按 `像素 / PixelsPerUnit` 定尺寸并按 Pivot 偏移，再乘实体 Transform。整图 Texture2D 的新导入默认也是像素尺寸：注册新纹理时 sidecar 会种入 `SpriteSize: PixelsPerUnit` 与 `PixelsPerUnit: 100`，行为与子资源一致、Pivot 居中；`SpriteSize: Unit` 显式回到 1×1 单位四边形（尺寸完全等于 Transform Scale）。没有该键的旧 sidecar 保持 1×1 行为，已有项目不会静默变化；内置 BuiltInSprites 自带 `SpriteSize: Unit`，按世界尺寸使用它们的功能（SpriteBar 等）不受默认值影响。PPU 取同一纹理的 `PixelsPerUnit` 设置（缺省或非法值为 100）。该选项按纹理逐个设置，不改变场景格式，也不会改写已有场景；切换后引用它的 Sprite 和 Tile 会立即按新尺寸显示，因此需要同时把这些实体的 Scale 调回 `(1,1)`。剔除、阴影边和渲染使用同一套几何，较大的子资源不会再因按单位四边形剔除而提前消失。

**浮点约定**：Scene 11 的内联字段和 `Components` 注册表载荷是同一数据的两份镜像，加载时按 float32 解析后逐字比较。手写或程序生成场景时，浮点必须写成 float32 的精确十进制（例如 `4.8` 要写成 `4.80000019`，Python：`f"{struct.unpack('<f', struct.pack('<f', x))[0]:.9g}"`）。不一致时错误信息会给出实体名称、UUID 以及两侧不同的属性值。

Texture Importer 的 Multiple 模式使用 `.tcmeta` schema v2 中的持久化切片 ID 生成稳定子资源 Handle；每个切片保存以源图左上角为原点的 `Rect`、归一化左下角 `Pivot`、`PixelsPerUnit` 和四边 `Border`。Content Browser 的 `Sprite Atlas...` 编辑器支持手工列表编辑、按透明像素连通区域自动切片、规则网格切片、确定性矩形打包与打包 TGA 导出；自动更新会按名称和几何信息复用稳定 ID，因此重命名以外的重复操作不会重编号现有子资源。字段参与确定性 ArtifactKey、Registry 重建和渲染几何解析，单纯改变文件 mtime 不会重建或重编号子资源。Whole-image Texture2D Handle 继续作为兼容 Sprite 路径。Cook 遇到子资源引用时写入包含切片元数据与 Atlas 导入载荷的自包含条目，Player 无需作者态路径或 `.tcmeta` 即可按同一 Handle 渲染。开启了 `SpriteSize: PixelsPerUnit` 的整图纹理以同一种条目格式写入（Rect 为整图、源 Handle 为自身），因此 Player 与 Editor 的尺寸一致，包格式不变。

`SpriteAnimator` 既保留按帧时长播放的内嵌 Clip，也支持由状态、过渡和 Bool/Int/Float/Trigger 参数构成的状态机；过渡支持条件、AnyState 与归一化 Exit Time，Trigger 在成功使用后消费。Inspector 内置可平移的 Animator Graph：状态和 Any State 节点、带方向的贝塞尔过渡、拖动布局、连线创建、选择与安全删除都复用同一组 Authoring 校验函数。节点位置是编辑器会话状态，不会污染运行时 Scene 数据。动画步进对等总时长的不同帧分割保持确定性，作者数据随 Scene/Prefab/Cook 保存，瞬态播放游标不会序列化；C# 可 Play/Stop、设置各类参数/Trigger 并读取当前状态。

`Tilemap2D` 使用按坐标排序的稀疏 Cell，每格保存 Atlas 兼容的 Sprite Handle、Tint、翻转和 90 度旋转；Cell 参与 Scene/Prefab 序列化与 Cook 依赖访问，并与普通 Sprite 共用排序队列。`ParticleSystem2D` 使用固定步长、确定性 Seed、发射率、寿命、速度、重力、尺寸和颜色插值，运行时粒子不会进入作者数据。`Light2D` 支持 Global 与 Point 两种类型；Renderer2D 在批处理提交时对 Sprite、Tile 与粒子顶点计算环境光、半径和 Falloff，未放置灯光的旧场景仍保持原有全亮渲染。

Font Importer 当前严格接受 TTF/OTF/TTC SFNT；运行时使用 stb_truetype 为实际出现的 Unicode 码点构建排序稳定的字形图集。`TextRenderer` 和 `UIText` 分别保存主字体、Fallback Font 与 Emoji Font Handle，每个码点严格按该顺序选择并栅格化真实字形；UTF-8 解码拒绝 Overlong、Surrogate 和超出 U+10FFFF 的值并使用 U+FFFD，整条字体链仍不可用时才使用程序化替代字形，而不是留下空白或越界读取。`TextRenderer` 提供世界空间文字；屏幕空间 UI 由 `Canvas`、`RectTransform`、`UIImage`、`UIText`、`UIButton`、`UIEventSystem` 与 `UILayoutGroup` 组成，支持 Anchor/Pivot、参考分辨率与系统 DPI 缩放、横/纵基础布局、父级裁剪、图片保持宽高比、文字换行/对齐、`RaycastTarget` 遮挡/穿透，以及鼠标、键盘和手柄焦点/提交。Editor Game 视口会先换算局部指针坐标，Player 使用窗口 DPI；静止 Hover 只更新视觉状态，按下/按住/释放、导航或提交被 UI 消费的帧才捕获输入；启用 `ConsumeGameplayInput` 时只取消 Gameplay Context 的 Action，UI Context 仍可求值。组件和三个 Font/Image Handle 通过注册表组件序列化、Prefab 和 Cook 依赖闭包持久化，并提供 C# 运行时组件与按钮控制接口。

Hierarchy 中实体可以拖到目标节点的上部、中部或下部，分别成为目标的前一个同级、目标子级或后一个同级；拖到根区域会解除父级。实体顺序由场景的实体顺序持久化。Content Browser 只通过拖入目录或面包屑改变文件与目录层级，不提供手工排序，条目继续使用默认排序；所有实际移动都由资产系统执行。

资源移动或重命名只改变 Registry 中的项目相对路径，场景 Handle 不变，也不需要重写场景。删除前资产系统扫描场景中的 Handle 引用；用户强制删除后引用仍被保留，加载时由 `AssetManager` 返回共享的洋红棋盘占位，以便定位并恢复缺失资源。

场景保存使用与项目文件相同的原子替换并返回 `bool`。反序列化先构造临时场景，只有全部字段和关系校验成功后才替换当前场景，因此损坏或不受支持的文件不会留下半加载状态。变换、相机、颜色、线宽和碰撞体数值会检查有限值及有效范围，非法数据不会进入渲染器或 Butter。

实体变换只存储平移、旋转和缩放（TRS），不保存剪切矩阵。层级重挂、世界/局部变换更新和层级同步会先验证整棵受影响子树；若矩阵无法无损分解为有限 TRS（例如非均匀缩放叠加错位旋转产生剪切），操作整体失败并保留原状态，避免静默近似造成累计漂移。

## P0 音频运行时

`AudioSource` 支持 Play/Stop/Pause、Loop、Pitch、Volume、Streaming、Mixer Group，以及 `SpatialBlend`、Min/Max Distance；`AudioListener` 提供场景中的主监听者。短 PCM WAV 作为内存 Clip 解码，Streaming WAV 则使用每 Voice 独立游标和固定大小缓冲队列按需读取，不保留随音频时长增长的完整驻留副本。解码体积 ≥16 MiB 的 Clip 即使未勾选 Streaming 也自动走流式路径（`AudioEngine::AutoStreamingDecodedByteThreshold`；决策探针只读 WAV 头并按句柄缓存，Cooked 探针直接解析 TCPAK 区间头部、不加载工件字节；Web 等无流式后端拒绝时回退整段解码并告警）。Authoring 模式优先读取 DDC Payload 文件区间，无法定位区间时退回内存工件；Cooked Player 从已校验的 TCPAK Offset/Size 区间读取。导入器已把所有音频源规范化为可直接流式的 PCM16 WAV 工件（`audio/wav-pcm16-stream-v1`），源格式（wav/ogg/mp3）不影响流式可用性。

`AudioSource.PlayOneShot(clip, volumeScale)` 在现有 AudioSource 上叠加一次性的 fire-and-forget 音效：按该 Source 的 MixerGroup/Bus/空间设置即时播放，音量为 `Volume * clamp(volumeScale, 0, 1)`，不打断 Source 自己的 Voice，也不占用 `RuntimeVoice`。引擎在内部为每次调用创建独立瞬时 Voice 并在播放结束后自动回收，重复快速触发（脚步、受击、UI 点击）无需手搓音效池；能力经可选 TomCat.AudioOneShotApiV1 暴露，不修改冻结的 AudioApiV1。

空间音频在 2D 平面上按 Listener 朝向计算左右声像，以 Spatial Blend 在 2D 与空间结果间混合，并在 Min/Max Distance 间衰减。实体或父级失活、组件禁用、Clip/Streaming 模式变更、实体销毁和 Scene Stop 都会确定性停止并释放旧 Voice；XAudio2 设备失效时引擎降级并重建内存与流式 Voice，保留期望的 Playing/Paused/Stopped 状态。OGG/Vorbis 与 MP3 由捆绑的 stb_vorbis / minimp3 解码器在导入期整段解码为 PCM16 WAV 产物，运行时不存在压缩音频的实时流式解压；流式播放读取的是 PCM 分块，因此源格式不影响流式可用性。

## 2D 物理运行时

运行时将脚本和 Butter 统一推进为项目设置的固定步长（`ProjectSettings.json` 的 `physics2D.fixedTimestep`，默认 `1/60s`），重力向量同样来自项目设置（`gravityX/gravityY`，默认 `(0, -9.8)`，在 Play 建世界时生效，运行中不可改）。显示帧差先钳制到 `0.25s`，再进入 accumulator；单个显示帧最多执行 8 个物理子步，超过预算的完整欠步会被丢弃，只保留不足一个固定步的余量。Editor 状态语义固定为：Edit 不运行脚本或物理；Play 同时运行两者；Pause 只渲染当前运行副本；Step 清空显示帧余量并精确推进一次脚本和物理；Stop 销毁运行副本并恢复编辑场景。不提供独立 Simulate 状态。Play 工具栏的 Stop 按钮 Shift+点击为**快速重进**：只销毁并重建托管脚本会话（`Scene::DetachRuntimeScripts` + 重新加载当前编译产物 + `Scene::StartRuntimeScripts`），静态状态重置、字段取自运行副本的当前值；运行副本本身、物理世界与音频不重建，运行中生成的实体保持原样。快速重进要求当前 C# 源码有已验证的编译产物，失败时降级为普通 Stop。

`BoxCollider2D` 和 `CircleCollider2D` 都保存 `Enabled`、`IsTrigger`、`CollisionLayer`、`CollisionMask`、`Offset` 与共享的 Density/Friction/Restitution 材质字段；Box 另存 `Size`、`RestitutionThreshold`，Circle 另存 `Radius`。这里的 `CollisionLayer` 是每个 Fixture 的 16 位 Category 位集，至少包含一个位；`CollisionMask` 是 Fixture Mask，可以为零。它们与实体 `EntityMetadata.Layer`/项目碰撞矩阵是相互独立的两道门：首先必须满足 `(A.Category & B.Mask) != 0` 且 `(B.Category & A.Mask) != 0`，然后项目矩阵也必须允许 A/B 的实体 Layer 组合，才会建立接触；项目矩阵不会覆盖或改写 Fixture 过滤。Trigger 作为 传感器 参与查询和 Enter/Exit 判定，但不产生碰撞响应。Inspector 的 Edit Collider 句柄直接编辑 Size/Radius/Offset，并使用与 Fixture 创建相同的变换规则。

碰撞体不依赖 `Rigidbody2D` 才能进入物理世界：只挂 Collider 的实体在 Play 中会创建隐式静态 `Physics2D::Body`。Circle 在非均匀缩放下不能退化为椭圆，因此 Offset 按带符号 XY 缩放和 Z 旋转变换，Radius 统一乘世界 XY 绝对缩放的最大值；编辑轮廓、运行时 Fixture 和调试轮廓都遵守这一规则。

运行中的 Rigidbody、Collider、Transform 物理相关字段或任意 2D 关节组件（Distance/Revolute/Weld）被添加、移除或修改后，会在下一次固定步开始前安全重建 Butter 定义；动态刚体的速度会尽量保留。重建、实体删除和 Stop 都会清除旧 runtime 指针与待派发接触，Butter world 锁定期间不修改 world。`Physics2D::Body` user data 只保存实体 UUID；ContactListener 只收集并按“实体对 + Collision/Trigger 类型”去重，`Step()` 返回后才向 Scene 监听器和托管脚本的 `OnCollisionEnter2D/Exit2D`、`OnTriggerEnter2D/Exit2D` 派发，所以回调内删除实体不会留下悬空指针或陈旧 Exit。

Scene 提供带 Layer Mask 和 Trigger 选项的最近命中 `Raycast2D`、按 Entity UUID 去重并稳定排序的 broad-phase `QueryAABB2D`，以及动态刚体的 Force、指定点 Force、Impulse、指定点 Impulse、设置/读取线速度 API。查询的 Layer Mask 按 `EntityMetadata.Layer` 的槽位位图解释，不复用 Collider 的底层 Fixture Category Bits。Joint 类型有三件：`DistanceJoint2D`（Connected Entity UUID、本体/连接端局部 Anchor、Distance、Frequency、Damping、Collide Connected）、`RevoluteJoint2D`（铰链/摆锤：Anchor + 角度限位 EnableLimit/LowerAngle/UpperAngle（弧度，相对角）+ 马达 EnableMotor/MotorSpeed（rad/s）/MaxMotorTorque）与 `WeldJoint2D`（焊接：Anchor + Frequency 0=刚性、Damping、Collide Connected）。三者的连接始终通过 UUID 解析，不持久化 Butter 指针；Revolute 的 referenceAngle 在创建时取连接端与本体旋转差，限位相对初始姿态生效。所有这些组件字段与 `EntityMetadata` 都属于当前 scene schema v11，会随 Scene Copy、实体复制、Cook 和 Player 完整保留，runtime 指针永不序列化。

Scene 视图有独立的“显示碰撞体”开关：Edit 从组件数据画轮廓，Play/Pause 从实际 Butter Fixture 画轮廓。覆盖层使用现有 `DrawRect`、`DrawCircle`、`DrawLine`，默认只进入 Scene framebuffer，不写 Game framebuffer，也不参与实体 ID 拾取。

仓库中的 `Tests/PhysicsRegression` 覆盖固定步进、SceneManager、Prefab LocalID/重映射、动态脚本安全点、Cook 依赖闭包和 Player 包读回；其中 Runtime UI 回归还覆盖 Cooked Font/Fallback/Emoji 的真实字形选择、16:9/4:3/超宽与 100%/150%/200% DPI 共九组离屏 OpenGL RGBA Golden 截图、裁剪、射线遮挡、鼠标/键盘/手柄输入所有权，以及 logical window/framebuffer/DPI 坐标契约和 Scene/Prefab/Cook 往返。`Tests/SpriteAssetRegression` 覆盖 Atlas 子资源、Animator、Scene/Prefab 与 Cook/Player；`Tests/AudioRegression` 覆盖 WAV 解码、有界流式读取、空间计算、生命周期和设备恢复；`Tests/ImporterRegression` 覆盖内容监控、去抖、正反向依赖重导、跨 Handle 去重、增删改名、中断与停止语义；`Tests/ScriptCompilerRegression` 覆盖 C# 编译、last-good 与私有运行时端到端链路。首次运行前先用 `Scripts\Setup.bat` 准备 Premake；`Tests/P0SafetyRegression`、`Tests/EditorRecoveryRegression` 和 `Tests/InputRegression` 还覆盖安全边界、编辑器恢复及输入。统一入口 `Scripts/Run-Regressions.ps1` 会检查生成组件代理，构建 Managed Release、全部原生回归、独立 Player、Editor、Hub 和 CLI，并执行 CLI 帮助检查、模板校验及 Player 冒烟测试；Web 协议回归需单独运行。

## 浏览器项目与编辑事务

实验性 Web 目标复用场景、资产、Renderer2D、Butter 和原生 ImGui 编辑面板。
浏览器宿主负责导航、文件选择、保存和重新加载；MEMFS 内的修改不会自动持久化到用户磁盘。
`project.open` 当前只接受预加载的 `/Samples/PhysicsPlayground/Project.tcproj`，
`project.new` 使用同一挂载资源根；其他场景通过规范化归档导入。

`tomcat.web.v1` RPC 的场景变更携带 `sceneHandle` 和 `baseRevision`，
在临时场景中完成校验后通过 `SceneHistory` 提交；编辑、撤销和重做都会使修订号递增。
64 位 ID 在 JavaScript 边界使用十进制字符串，不能先转为 `Number`。
原生面板连续编辑与 RPC 共用历史；存在未提交的原生手势时，快照和变更返回 `EDIT_IN_PROGRESS`。
宿主每帧读取 `tc_web_editor_take_actions()`，按保存、图片导入或导出请求执行持久化。
图片及其生成的 `.tcmeta` 应成对保存；导入文件不属于场景撤销历史。

Web 不托管桌面 hostfxr/C#，没有可听音频输出，不支持自定义 Cooked SPIR-V 或多重采样 Framebuffer。
完整接口、构建与验收边界见 [Web 中文指南](Web/README.zh-CN.md)。

## 当前格式边界

### 游戏存档容器 `.tcsav`

存档位于运行游戏的 Save 目录，默认 Windows 路径为 `%LOCALAPPDATA%/TomCat/Games/<Company>/<Product>/Saves/`。文件名为 `<slot>.tcsav`，槽名只接受不超过 64 字节的 ASCII 字母、数字、下划线和连字符。容器格式版本由 `Version::SaveFormatCurrent` 控制，当前为 1；游戏载荷版本 `DataVersion` 由游戏负责解释和迁移。

所有整数使用小端编码。文件依次包含：5 字节 ASCII `TCSAV`、1 字节格式版本、2 字节零保留位、uint32 YAML envelope 长度、envelope、uint64 载荷长度、载荷字节，以及覆盖前面全部字节的 32 字节 SHA-256。Envelope 必须恰好包含 `SaveFormatVersion`、`Slot`、`DataVersion`、`SavedAtUtc`（UTC 时间字符串）和 `PayloadLength`，长度上限为 4096 字节；载荷最多 16 MiB。读取校验摘要、完整布局和 envelope/载荷长度一致性，不能将摘要视为加密或防作弊认证。

写入使用同目录临时文件和原子替换，并将之前校验通过的主文件轮换至 `<slot>.tcsav.bak`。主文件缺失或损坏时尝试备份，成功则修复主文件并返回 `RecoveredFromBackup`。原生接口区分 `Ok`、`RecoveredFromBackup`、`Missing`、`Corrupted`；载荷对原生存储层是不透明字节。C# `SaveData` 提供文档和类型化数据接口，不自动迁移游戏业务字段。存档与备份属于玩家数据，不提交至项目仓库。

### 原生模块清单 `module.tomcat`

项目模块放在 `Modules/<directory>/module.tomcat`，清单为 YAML mapping。必需字段为 `ModuleVersion: 1`、`Name`、`DisplayName`、`Version`、`Library`；可选字段为 `EngineBuildID`、`Enabled`（默认 true）、`Runtime`（默认 true）、`Dependencies` 与 `RuntimeFiles`，未知字段被拒绝。`Name` 最多 64 个 ASCII 字母、数字、下划线、连字符或点，首尾不能是点；`DisplayName` 非空且最多 128 字节，`Version` 非空。`Library` 相对于清单目录，规范化后不得越出该目录，也不能是绝对路径。

```yaml
ModuleVersion: 1
Name: Weather
DisplayName: Weather Module
Version: 1.0.0
EngineBuildID: TomCat-0.4.0
Library: lib/Weather.dll
Enabled: true
```

非空 `EngineBuildID` 必须与宿主 `Version::EngineBuildID` 完全相同，否则在加载 DLL 前拒绝。省略或留空表示不固定版本，兼容责任由模块作者承担。模块仍须使用相同引擎头文件、工具链与依赖版本构建；版本字符串相同不代表任意 C++ ABI 都兼容。DLL 导出 `TomCatModuleMain`，模块在入口检查宿主 API/ABI 版本后注册组件、导入器和编辑器命令。禁用模块不加载，加载失败的模块记录诊断并跳过。缺失模块的场景组件保留为 opaque 数据，模块恢复后可显式 rehydrate。

`Runtime: false` 用于只在编辑器与 CLI 中加载的模块；发布包只包含 Enabled 与 Runtime 均为 true 的模块。`Dependencies` 为模块 Name 列表（最多 64 项），按依赖顺序初始化；缺失、禁用、重复、自引用或循环依赖导致严格发布失败。`RuntimeFiles` 为 Library 同目录的附属 DLL 相对路径列表（最多 64 项），用于显式携带模块的非系统动态依赖。

CLI cook/build 在 Cook 前严格加载工程模块，任何启用模块的初始化失败都终止发布。编辑器保留诊断后跳过失败模块的行为。SDK 的 ModuleContextV1 末尾追加 Host（Editor/Tool/Player）；模块访问追加字段前应检查 Size。Player 只提供组件注册，导入器和编辑器命令注册返回 ModuleStatusUnavailable，模块入口应按 Host 跳过这些能力。

TCPAK v9 沿用 v8 头和索引（含 v8 引入的原生模块发布载荷），并在碰撞矩阵后附加 gravityX/gravityY/fixedTimestep 三个 float32（基础头 136 字节）。原生模块载荷使用保留 Handle UINT64_MAX-1、Type None、Flags 2、Tag 0x31444f4d。载荷是 ModulePackageVersion 1 的 YAML，包含当前 EngineBuildID、规范化清单及 DLL 二进制字节，外层条目有 SHA-256；每个 DLL 最多 64 MiB、载荷最多 256 MiB。Cook 将未固定版本的清单固定到当前引擎，并在原子替换包前重新检查模块输入。

桌面 Player 先校验载荷、依赖图和路径，再在独立临时目录解包并加载模块，随后解码场景，使模块组件直接恢复为强类型数据。场景及脚本销毁后卸载模块并清理目录。发布目录无需作者 Modules/、原始工程或 DLL 路径。旧版本资源包被拒绝；Web Player 暂不支持原生 DLL 模块。完整发布验证见 Scripts/Run-ModulePublishSmoke.ps1。

### 格式与身份摘要

原生模块 ABI 为 2：删除组件迁移回调改变了 C++ 描述符布局，已有模块 DLL 必须使用当前 SDK 重新编译，入口校验宿主和上下文版本后才能注册。

- 工程只读写 schema v4；ProjectSettings.json 只接受 v2/v3（写 v3）；BuildSettings.json 和 PlayerSettings.json 必须存在且为 v1；场景只接受 v11，Prefab 只接受 v1，TCPAK 只接受 v9，存档只接受 v1。已注册组件的 SchemaVersion 必须与当前描述符相同。旧版和未来版本均拒绝，不自动升级、不补齐缺失项目设置、不改写输入文件。
- 项目资源加载只接受 `AssetHandle`；`BuildSettings.json` 中的 `pathHint` 仅是作者定位信息，不参与身份解析。
- 不再提供未实现的运行时场景序列化 API。
- 项目打开历史属于本机 Hub 状态，不应提交到项目仓库。
- Hub 的“移除项目”只移出列表，不删除磁盘文件；被移除路径保存在 `IgnoredProjects`，默认目录扫描不会自动把它重新加入，用户显式添加、创建或加载时解除忽略。

## Cook 与 Player

Cook 的打包根是启用的构建场景、Player 图标，以及导入设置含 `AlwaysPackage: true` 的资产（Content Browser 右键 **Always Package**）。从这些根出发取完整依赖闭包；`AlwaysPackage` 资产若是 Sprite 图集，所有切片一并进包。标记的资产缺失、是 C# 源码或作者态路径时 Cook 失败，而不是悄悄漏掉。只被 C# 按句柄加载的资产必须这样标记，否则不会进包。

音频导入接受 WAV、Ogg Vorbis 与 MP3（MPEG Layer III，含 ID3v2 标签）；后两者整段解码为 16 位 PCM，限制为单/双声道、≤384 kHz、源 ≤256 MiB、解码后 ≤512 MiB。

TCPAK 只读写 v9，BootManifest 与逐条目 SHA-256 为必需字段。版本常量见 `Version.h`。

Editor 模式下，Registry 可以由 Handle 解析到 `Assets/` 中的源文件，用于导入和预览。
发布时由 `AssetManager` 以 `ProjectSettings/BuildSettings.json` 为真源，将已启用场景按作者顺序写入 v9 `.tcpak`，并保存入口场景 Handle。Cook 从这些场景出发递归收集 Scene、Prefab 和强类型 AssetRef 依赖；未引用资源不进入包，C# 源文件也不会进入包。v9 包同时包含 Handle/类型索引、项目 Physics 2D 碰撞矩阵、可选托管发布载荷，以及携带版本化 PlayerSettings 的 BootManifest。场景输入通过 v11 reader 严格解析，并由当前 v11 writer 规范化后写入；缺失、类型错误或未知字段会使 Cook 失败。

独立发布入口为 `TomCatPlayer.exe`，不加载项目文件、Editor Layer 或原始 `Assets/`、`.tcmeta`、`Library/`。无参数时运行可执行文件旁的 `Game.tcpak`，也可使用 `--package <path>`；`--validate-package <path>` 验证 v9 包、当前版本及随 Player 发布的私有运行时。Player 挂载包后读取入口与有序 build scenes；在创建窗口前应用 BootManifest 中的 PlayerSettings。Player 按 Handle 启动和切换场景；无效入口、损坏索引、版本或资源类型不匹配都会返回非零退出码，不回退到作者路径或全局 .NET 安装。


## P1 生产扩展（2026-10-01）

Scene/Prefab 的注册组件记录新增：SpriteRenderer.NormalMap、Material、CastShadows；Camera.Exposure、Saturation、Vignette；UIScrollView.Virtualized、VirtualItemCount、VirtualItemHeight、VirtualOverscan；UILocalizedText.Parameters。旧字段的 ID 不变。当前读取要求组件版本与字段集合法，不再对旧版组件执行补字段迁移；运行时预编辑和虚拟列表索引不写入文档。

`.tcmat` SchemaVersion 1 的 Shader 除非零 AssetHandle 外，可写 `BuiltinSprite2D`。canonical 材质产物使用保留标识 `0x5443535052495445`，该内置程序不产生外部 Shader 依赖，Textures 仍照常收集依赖。

TCTX Format 包含 BC1=3、BC5=4、ASTC4x4=5、ETC2RGBA8=6，已有 RGBA8=1、BC3=2 不变。BC1 每个 4x4 block 为 8 字节，BC3/BC5/ASTC4x4/ETC2RGBA8 为 16 字节，边缘不足 4x4 按完整块计数。BC1 不接受透明输入；BC5 仅允许 Linear。ASTC 为 LDR 4x4，ETC2 为 RGBA8，支持 Linear/sRGB；硬件不支持时 CPU 解码回退。当前纹理 importer（`tomcat.sprite-atlas`）版本为 7，材质与音频 importer 版本为 3。默认采样仍输出 TCTX v1，非默认过滤或寻址输出 v2；reader 接受这两种纹理载荷，详见[纹理采样](docs/texture-sampling.md)。此兼容范围与 TCPAK 外层容器只接受 v9 的规则分别定义。

OGG/Vorbis 源通过音频 importer 规范化为现有 PCM16 WAV 产物，不增加 Player 内部音频容器格式。

使用方法、平台范围和未覆盖能力见 [P1 生产能力](docs/P1_PRODUCTION.md)。

Camera 组件记录当前为 schema 5：OrthographicSize 改为 Unity 式半高（schema 4 存全高，加载时自动减半，画面不变）；SpriteRenderer 只接受当前 schema 2。旧版组件不会自动补齐后处理、法线、阴影或材质字段。场景容器仍为 v11。

### 自定义音频总线（2026-10-01）

AudioSource 组件 schema 升为 2，新增 UInt32 属性 `Bus`（PropertyID 911）。当前默认值 4294967295 表示沿用 MixerGroup；schema 1 被拒绝；其他值引用游戏启动时配置的总线 ID。音频总线 YAML/JSON 使用 SchemaVersion 1、Buses 数组；节点字段为 ID、Name、Volume、Muted、Solo、Sends，发送字段为 Target、Gain。运行时验证并原子替换，不修改冻结的 AudioApiV1；通过可选 TomCat.AudioBusApiV1 暴露。配置示例与边界见 [P1 生产能力](docs/P1_PRODUCTION.md#自定义音频总线图)。

资产格式同样只支持当前版本：`.tcmeta` v2、导入产物容器 v2、依赖缓存 v2。旧 sidecar 不自动重写；可重建的旧缓存由正常导入流程重新生成。
