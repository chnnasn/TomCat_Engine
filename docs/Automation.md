# Native editor automation

The Windows Editor exposes an opt-in loopback service for AI clients and regression
runners. It uses native project, scene, component, asset, compiler and build code;
it does not synthesize operating-system clicks or keystrokes. Normal Editor/Player
behavior is unchanged when the service is disabled.

## Start and connect

```powershell
$env:TOMCAT_AUTOMATION_PORT = '8091'
$env:TOMCAT_AUTOMATION_TOKEN = [guid]::NewGuid().ToString('N')
$env:TOMCAT_AUTOMATION_WORKSPACE = 'C:/Projects'
# Start with no arguments for project_create, or pass an existing .tcproj.
& ./build/windows/bin/Release/TomCatInut/TomCatInut.exe
```

Keep the token private. No port means no server. A bad token/port or occupied port
fails closed and logs a diagnostic. Workspace configuration enables project
creation/open; their paths are relative to that directory. Asset paths are relative
to the active project's Assets. Project creation refuses nonempty destinations;
switching projects/scenes refuses unsaved authoring state.

The companion [TomCat Engine Skills](https://github.com/chnnasn/TomCat_Engine_Skills)
provides Python, CLI, MCP and a JSON scenario runner. Configure its `project` as
an explicit empty string when connecting to an Editor with no project. Successful
project creation/open returns the new project path and the client rebinds to it.
The live `automation_get_capabilities` response is authoritative; client tool lists
alone do not establish what an older Editor implements.

## Wire contract

Authenticated `GET /health` returns status. `POST /call` receives JSON:

```json
{
  "tool": "entity_create",
  "arguments": {"name": "Actor"},
  "project": "C:/Projects/Game/Project.tcproj",
  "session_id": "from-health",
  "scene_version": "from-health",
  "request_id": "a-unique-id-for-this-write"
}
```

Use `Authorization: Bearer <token>`. IDs/uint64 values are decimal strings. The
response is `{"ok":true,"data":...}` or `{"ok":false,"error":{"code":...,"message":...}}`.
The protocol envelope is version 1; the workflow extension advertises version 2 since TomCat 1.1.0.
[AutomationTools.json](AutomationTools.json) lists argument schemas and read-only
annotations. `request_id`/`scene_version` in these client schemas are lifted to the
wire envelope by the companion client, not included in `arguments`.

The listener accepts loopback only, rejects browser Origin headers and unsupported
framing, limits headers to 8 KiB and bodies to 1 MiB, and handles one connection at
a time. Work is pumped at the Editor's main-thread safe point, including minimized
windows. There is no arbitrary shell/eval endpoint.

Writes require current session and scene version. Scene authoring stages a copy,
validates it, records history, then publishes. Prefab Apply shares the Inspector's
file-and-scene undo implementation. Project/settings/asset writes, captures and
build outputs are not scene undo operations. Replacing a text asset requires exact
`expected_text`; scene version alone is not a file concurrency precondition.

The last 256 write bodies/results are cached. Retry an ambiguous write with its
original ID and identical body, within the same session. Evicted IDs remain
tombstoned; at 65,536 writes save and restart. Queued-but-unstarted calls can be
cancelled on timeout. A dispatched call may finish after the 60-second transport
deadline, especially a build: a timeout is not a rollback. Inspect/recover the
original response before issuing another write.

## Desktop authoring extensions

The original v1.0.0 tag exposes 72 tools. The 85-tool source build advertises
its tool names, product_version, engine_build, managed_api, tcpak and features
through `automation_get_capabilities`. Use feature and tool discovery on each
connection. Both builds use protocol v1. For `project_open` with `async=true`,
poll health until `project_open_pending` clears, check `project_open_error`
and confirm the bound project before editing. The first enabled scene in
`build_set_scenes` starts the Player. The legacy `entry_scene` input is ignored.

- Discover component schema versions, accepted asset types and sub-asset support
  via `component_get_schema`. In Edit mode `component_configure` accepts one
  entity, one component ID, optional add_if_missing and a map of 1–64 stable
  property names to values. It validates on a copy and commits one undo entry.
- Query `asset_get_schema` without arguments to list supported extensions, or
  specify an extension such as `.tcinput` for its template. A `.tcsound`
  template needs an imported audio_handle. Montage and motion database sources
  require project-specific clips. Use `asset_check_text` before `asset_write_text`.
  The latter checks new formats again before writing. For managed JSON documents
  marked structure, the client checks JSON syntax and the native service checks
  top-level shape. Test game-specific references and behavior in Play.
- Use `spline_set_points` for local control points. It resets roll and tangents.
  Read world frames via `spline_sample`. Query a saved TCS2 surface in local XZ
  with `terrain_sample`. `navigation_find_path` bakes a temporary navigation
  mesh from the active scene's eligible box colliders and returns path status.
- Inspect `graphics_get_capabilities` before interpreting GPU measurements.
  In Play, `runtime_get_actions`, `runtime_get_world` and `runtime_raycast_3d`
  read live state. `runtime_spawn_vfx` and `runtime_set_spline_following` affect
  the running scene only.

## Native Automation Framework (Workflow v2)

`TomCatInut` now registers all automation operations through `AutomationRegistry`
(205 native tools across 30+ modules, keeping full protocol v1 wire compatibility
and all 85 legacy v1 tools intact). Export the authoritative catalog directly from
the compiled binary without opening an Editor window:

```powershell
& ./build/windows/bin/Release/TomCatInut/TomCatInut.exe --export-automation-tools docs/AutomationTools.json
```

Key framework capabilities advertised via `automation_get_capabilities`:

- **Dynamic Discovery (`automation.discovery`)**: `engine_get_info`, `capability_list`,
  `tool_search`, `tool_get_schema`, `operation_execute`, `operation_validate`,
  `operation_preview`.
- **Unified Component Reflection (`component.by_name`)**: `component_list`,
  `component_describe`, and stable component-name resolution (`"component": "TomCat.Rigidbody3D"`)
  on `component_configure`, `component_add`, `component_remove`, and `component_set`.
- **Explicit Transactions & Atomic Batch (`automation.transactions`, `automation.batch`)**:
  `transaction_begin`, `transaction_commit`, `transaction_rollback`, and `batch_execute`
  (up to 1000 operations in one staged `Scene::Copy` with `$step_id.id` / `$prev.id`
  chaining, automatic rollback on error, and one undo entry). Request body limit raised to 4 MiB.
- **Async Job Manager (`automation.jobs`)**: `job_list`, `job_get_status`,
  `job_get_progress`, `job_get_result`, `job_cancel`, `job_get_logs` (integrated
  with `hlod_bake`, `navigation_bake`, `script_compile`, `build_player`, `rendering_bake_lightmap`).
- **Viewport Visual Feedback & Editor Control (`automation.viewport`)**:
  `viewport_capture` (Scene/Game PNG or PPM), `viewport_capture_depth`,
  `viewport_capture_normals`, `viewport_focus_entity`, `viewport_set_camera`,
  `viewport_pick_entity`, `viewport_get_visibility`, plus `editor_select_entities`,
  `editor_get_selection`, `editor_set_visibility`, `editor_set_gizmo`,
  `editor_align_entities`, `editor_get_panels`, `editor_set_panel`.
- **Auto-Diagnostics (`automation.diagnostics`)**: `project_validate`,
  `scene_validate`, `asset_find_missing`, `asset_find_references`,
  `script_get_diagnostics`, `physics_validate`, `navigation_validate`,
  `rendering_validate`, `performance_analyze`.
- **15 Domain Subsystems**: Native authoring and query tools for Terrain, Open World
  (World Partition, Foliage, HLOD, PCG), Skeletal Animation (Avatar, IK, Montage, Animator3D),
  Timeline, Navigation, AI (Behavior Tree & Blackboard), Input Actions, 3D Physics,
  VFX/Particles, Shader Graph, Audio, Rendering/Lighting, UI, Data Assets, and Editor Control.
- **Web Editor RPC Extensions (`tomcat.web.v1`)**: `WebEditorSession` adds
  `automation.discover`, `scene.validate`, and `component.configure` by stable name.

## Complete workflow

1. `project_create` or `project_open`; inspect `component_get_schema`.
2. Author with entity/component operations. Use the canonical scene archive for
   complex serialized arrays. Stage binary sources with file tools, then use
   `asset_import` and `asset_validate`; keep `.tcmeta` identities engine-owned.
3. Write C# with `asset_write_text`, start `script_compile`, poll
   `script_get_status` until `current=true` and `building=false`, then `script_attach`.
4. `scene_save_as`, discover its handle, and configure `build_set_scenes`.
5. `runtime_start`, inject `runtime_step` events, inspect/assert, capture artifacts.
6. `editor_stop`, verify authoring state, save, `build_player` and run the resulting
   executable with `--validate-package <Game.tcpak>`.

Build uses the normal current-version Player Template, script validation and
atomic publication path. `Scripts/Build-PlayerTemplate.ps1 -Build` prepares a
template; its default/explicit destination must match the Editor's Packages path.

## Runtime tests

`runtime_start` enters paused Play before any simulation step. It isolates physical
input and the OS clipboard, and publishes game-data paths beneath
`Library/Automation/<session>` before scripts start. Ordinary `editor_play` uses
normal focus routing and normal game save directories.

`runtime_step` advances 1..600 fixed 1/60-second steps. Validate the entire input
batch before any step; events apply only to the first frame, while held state
persists. Supported events:

| type | fields |
| --- | --- |
| key / button | code, action: press / release / repeat |
| pointer / scroll | x, y |
| text | text: committed Unicode |
| focus | focused: boolean; losing focus releases held controls |

Pointer and `runtime_get_ui.center` use a top-left game-pixel origin. Click with
separate press/release frames. `runtime_assert` compares registered properties,
with optional floating/vector tolerance. `runtime_capture` returns a PPM file,
rendered without simulation advancement. Test input does not emulate platform IME
composition or hardware gamepads. Fixed stepping does not seed game randomness or
make network/async IO completion deterministic.

## Specialist surfaces

| Area | Native operations |
| --- | --- |
| Prefabs | save, instantiate, inspect overrides, update/revert, apply/unpack, property apply/revert with file undo |
| Runtime UI | registered authoring plus canonical scene arrays, layout/text inspection, pointer/keyboard/scroll/text replay |
| Assets | list/read/write/import/validate/settings/move/reference-checked delete, directories |
| Animation | canonical Clip/Controller source and artifact validation, runtime clip/parameter/trigger controls |
| Tilemap | registered Grid/Tilemap configuration and transactional cell batches |
| Streaming | real async load/unload/cancel, activation gates/budgets/progress; runtime_step advances transitions |
| Profiler | recording independent of panel visibility, frame summaries, Chrome trace export |
| Scripts | async compile/status, diagnostics, metadata-based attachment; fields via canonical scene archive |
| Project/build | tags/layers/collision masks, Player settings, scene lists, native Player pipeline |
| Saves | isolated native slot write/list/read/delete, digest/backup behavior; reads return payload hex |
| Modules | loaded-module/command discovery and invocation of published commands; source/DLL compilation uses existing build tools |

Native module ABI, platform support and current-format-only validation remain the
engine's normal rules. A successful text write is not proof of valid code or asset
content: compile/validate and inspect diagnostics. Provider-owned components remain
subject to advertised writable capabilities. Published module commands execute
their own native code, as they do from the Editor menu.

## Workflow v2 examples

- After `asset_import` on a model, call `asset_validate` with the returned handle to
  finish lazy imports. Pick a `SkeletalClip` from `sub_assets` for montage segments.
  A mesh handle only identifies the parent model.
- `input_player_assign` creates or updates a scene PlayerInput for the given slot.
  It selects the first map containing a binding for the requested scheme. Multiple
  owners of the same slot are ambiguous and rejected. Save the scene to persist it.
- `rendering_bake_lightmap` starts a native bake. Use `job_get_progress` and then
  `job_get_result` to inspect the atlas pages and applied instances. Changes to the
  scene revision invalidate pending results. Cancel an active bake with `job_cancel`.
- `audio_sound_graph_edit` accepts `add_node` with a kind and optional decimal
  string ID, and `add_edge` with from_node, from_port, to_node, to_port and kind.
  The graph is validated before writing. Preview voices are scoped to automation.

## Regression

```powershell
./Scripts/Run-AutomationRegression.ps1
# If prerequisites already match this checkout:
./Scripts/Run-AutomationRegression.ps1 -SkipBuild -SkipTemplate
```

The stdlib-only Python regression starts from an empty Editor and tests project
creation, component/archive rejection, source conflict detection, compilation and
attachment, Prefab file undo, Tilemap, animation assets, Unicode input/retained
keys/invalid-batch atomicity, UI clicks/scroll/backspace, capture, isolated saves,
scene streaming, profiler export and packaged Player validation. Artifacts and
logs remain in a unique temporary directory; only the launched Editor is stopped.
`Tests/InputRegression` additionally verifies physical-input isolation and snapshot
lifecycle. The companion repository tests Python request recovery and MCP stdio.
