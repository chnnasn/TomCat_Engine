#include "AutomationRegistry.h"
#include "AutomationJson.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cctype>
#include <sstream>

namespace TomCat {
namespace {
using namespace AutomationJson;

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::set<std::string> ExtractPropertyKeys(const std::string& propsJson) {
    std::set<std::string> keys;
    if (propsJson.empty() || propsJson == "{}") return keys;
    const auto node = YAML::Load(propsJson);
    if (node.IsMap()) {
        for (const auto& kv : node) keys.insert(kv.first.as<std::string>());
    }
    return keys;
}

std::string InjectWriteEnvelopeProps(const std::string& propsJson) {
    const std::string extra =
        R"("request_id":{"type":"string","description":"Only for retrying an ambiguous call: use its returned request_id in this same MCP session. Omit for a new operation."},)"
        R"("scene_version":{"type":"string","description":"Optional optimistic precondition from editor_get_status or scene_get_tree."})";
    if (propsJson.empty() || propsJson == "{}") return "{" + extra + "}";
    // Strip trailing '}' and append extra fields.
    std::string trimmed = propsJson;
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) trimmed.pop_back();
    if (!trimmed.empty() && trimmed.back() == '}') trimmed.pop_back();
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) trimmed.pop_back();
    if (trimmed.size() <= 1) return "{" + extra + "}";
    return trimmed + "," + extra + "}";
}

} // namespace

const AutomationRegistry& AutomationRegistry::Get() {
    static const AutomationRegistry instance;
    return instance;
}

AutomationRegistry::AutomationRegistry() {
    RegisterAll();
}

void AutomationRegistry::Add(AutomationToolDescriptor d) {
    d.AllowedArgs = ExtractPropertyKeys(d.PropertiesJson);
    if (std::find(m_Modules.begin(), m_Modules.end(), d.Module) == m_Modules.end())
        m_Modules.push_back(d.Module);
    m_Tools.push_back(std::move(d));
}

const AutomationToolDescriptor* AutomationRegistry::Find(const std::string& name) const {
    for (const auto& t : m_Tools)
        if (t.Name == name) return &t;
    return nullptr;
}

std::vector<const AutomationToolDescriptor*> AutomationRegistry::Search(
    const std::string& moduleFilter,
    const std::string& query,
    int readOnlyFilter,
    size_t limit) const
{
    const std::string modLower = Lower(moduleFilter);
    const std::string qLower = Lower(query);
    std::vector<const AutomationToolDescriptor*> out;
    for (const auto& t : m_Tools) {
        if (!modLower.empty() && Lower(t.Module) != modLower) continue;
        if (readOnlyFilter == 1 && !t.ReadOnly) continue;
        if (readOnlyFilter == 0 && t.ReadOnly) continue;
        if (!qLower.empty()) {
            const std::string hay = Lower(t.Name + " " + t.Module + " " + t.Description);
            if (hay.find(qLower) == std::string::npos) continue;
        }
        out.push_back(&t);
        if (limit > 0 && out.size() >= limit) break;
    }
    return out;
}

std::vector<std::string> AutomationRegistry::ListModules() const {
    return m_Modules;
}

size_t AutomationRegistry::ModuleToolCount(const std::string& moduleName) const {
    size_t count = 0;
    for (const auto& t : m_Tools)
        if (t.Module == moduleName) ++count;
    return count;
}

std::string AutomationRegistry::ToMcpToolJson(const AutomationToolDescriptor& tool) {
    const std::string props = tool.ReadOnly ? tool.PropertiesJson : InjectWriteEnvelopeProps(tool.PropertiesJson);
    std::vector<std::string> req;
    req.reserve(tool.Required.size());
    for (const auto& r : tool.Required) req.push_back(Quote(r));
    const std::string schema = Object({
        {"type", Quote("object")},
        {"properties", props},
        {"required", Array(req)},
        {"additionalProperties", "false"}
    });
    const std::string annotations = Object({
        {"readOnlyHint", tool.ReadOnly ? "true" : "false"},
        {"openWorldHint", "false"},
        {"destructiveHint", tool.ReadOnly ? "false" : "true"}
    });
    return Object({
        {"name", Quote(tool.Name)},
        {"description", Quote(tool.Description)},
        {"inputSchema", schema},
        {"annotations", annotations}
    });
}

std::string AutomationRegistry::ToDiscoveryJson(const AutomationToolDescriptor& tool) {
    const std::string props = tool.ReadOnly ? tool.PropertiesJson : InjectWriteEnvelopeProps(tool.PropertiesJson);
    std::vector<std::string> req;
    for (const auto& r : tool.Required) req.push_back(Quote(r));
    const std::string schema = Object({
        {"type", Quote("object")},
        {"properties", props},
        {"required", Array(req)},
        {"additionalProperties", "false"}
    });
    return Object({
        {"name", Quote(tool.Name)},
        {"module", Quote(tool.Module)},
        {"description", Quote(tool.Description)},
        {"read_only", tool.ReadOnly ? "true" : "false"},
        {"is_scene_edit", tool.IsSceneEdit ? "true" : "false"},
        {"legacy_compat", tool.LegacyCompat ? "true" : "false"},
        {"core_discovery", tool.CoreDiscovery ? "true" : "false"},
        {"limits", Quote(tool.Limits)},
        {"example", tool.ExampleJson.empty() ? "null" : tool.ExampleJson},
        {"inputSchema", schema}
    });
}

std::string AutomationRegistry::ExportToolsJson(bool legacyOnly) const {
    std::ostringstream out;
    out << "[\n";
    bool first = true;
    for (const auto& tool : m_Tools) {
        if (legacyOnly && !tool.LegacyCompat) continue;
        if (!first) out << ",\n";
        first = false;
        out << "  " << ToMcpToolJson(tool);
    }
    out << "\n]\n";
    return out.str();
}

bool AutomationRegistry::WriteToolsManifest(const std::string& filePath, std::string& outError, bool legacyOnly) const {
    const std::string content = ExportToolsJson(legacyOnly);
    return FileSystem::WriteFileAtomically(UTF8ToPath(filePath), content, outError);
}

void AutomationRegistry::RegisterAll() {
    // Reusable JSON schema fragments matching V1 AutomationTools.json exactly.
    const std::string ID = R"({"type":"string","pattern":"^[0-9]+$","description":"Decimal uint64 string; never convert IDs to floating point."})";
    const std::string TEXT = R"({"type":"string"})";
    const std::string BOOL = R"({"type":"boolean"})";
    const std::string NUM = R"({"type":"number"})";
    const std::string INT = R"({"type":"integer"})";
    const std::string PATH = R"({"type":"string","description":"Relative path. Asset operations are relative to Assets; project operations to TOMCAT_AUTOMATION_WORKSPACE."})";
    const std::string VEC3 = R"({"type":"array","items":{"type":"number","minimum":-1000000,"maximum":1000000},"minItems":3,"maxItems":3})";
    const std::string VEC4 = R"({"type":"array","items":{"type":"number"},"minItems":4,"maxItems":4})";
    const std::string EXT = R"({"type":"string","pattern":"^\\.[a-z0-9]+$"})";
    const std::string ANY_VAL = R"({"anyOf":[{"type":"boolean"},{"type":"number"},{"type":"string"},{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":4}]})";
    const std::string ENTITY_PROP = R"("entity_id":)" + ID;
    const std::string COMP_PROP = ENTITY_PROP + R"(,"component_id":)" + ID;
    const std::string COMP_FLEX_PROP = ENTITY_PROP + R"(,"component_id":)" + ID + R"(,"component":{"type":"string","description":"Stable component name from component_get_schema (e.g. TomCat.Rigidbody3D). Alternative to component_id."})";

    auto reg = [&](std::string name, std::string mod, std::string desc, bool readOnly, bool sceneEdit,
                   bool legacy, bool core, std::string props, std::vector<std::string> req = {},
                   std::string limits = "", std::string example = "") {
        Add({std::move(name), std::move(mod), std::move(desc), readOnly, sceneEdit, legacy, core,
             std::move(props), std::move(req), {}, std::move(limits), std::move(example)});
    };

    // ==================== LEGACY 85 V1 TOOLS (exact order & compatibility) ====================
    reg("editor_get_status", "editor", "Read connected project, session ID, scene version, edit/play/pause state and dirty flag.", true, false, true, true, "{}");
    reg("scene_get_tree", "scene", "Read active scene entities with parent IDs and component IDs (runtime scene during Play).", true, false, true, false,
        R"({"offset":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":500}})");
    reg("entity_get", "scene", "Read one active-scene entity and its registered component property values.", true, false, true, false,
        "{" + ENTITY_PROP + "}", {"entity_id"});
    reg("component_get_schema", "component", "Discover actual component/property IDs, kinds, names and supported writes. Query before editing; do not guess IDs.", true, false, true, false, "{}");
    reg("console_get_entries", "editor", "Read compiler/runtime diagnostics. Severity 0=trace, 1=info, 2=warning, 3=error. Play may clear older entries.", true, false, true, false,
        R"({"after":)" + ID + R"(,"limit":{"type":"integer","minimum":1,"maximum":500}})");
    reg("entity_create", "scene", "Create an entity in the Edit scene with one undo entry; returns its actual unique name and ID.", false, true, true, false,
        R"({"name":{"type":"string","minLength":1,"maxLength":256}})", {"name"});
    reg("entity_delete", "scene", "Delete an entity subtree in Edit mode, using the engine structural command validator.", false, true, true, false,
        "{" + ENTITY_PROP + "}", {"entity_id"});
    reg("entity_reparent", "scene", "Change parent in Edit mode; parent_id=null makes a root. Cycles are rejected.", false, true, true, false,
        "{" + ENTITY_PROP + R"(,"parent_id":{"anyOf":[)" + ID + R"(,{"type":"null"}]}})", {"entity_id", "parent_id"});
    reg("component_add", "component", "Add an engine-owned component supported by the discovered schema, in Edit mode. Accepts component_id or component name.", false, true, true, false,
        "{" + COMP_FLEX_PROP + "}", {"entity_id"});
    reg("component_remove", "component", "Remove a removable engine-owned component in Edit mode. Accepts component_id or component name.", false, true, true, false,
        "{" + COMP_FLEX_PROP + "}", {"entity_id"});
    reg("component_set", "component", "Set one property through its registered validator. Vectors are arrays; int64/uint64 are decimal strings. Edit mode only.", false, true, true, false,
        "{" + COMP_FLEX_PROP + R"(,"property_id":)" + ID + R"(,"property":)" + TEXT + R"(,"value":)" + ANY_VAL + "}", {"entity_id", "value"});
    reg("editor_play", "editor", "Start the current scene using normal Editor Play checks. Read console diagnostics on failure.", false, false, true, false, "{}");
    reg("editor_pause", "editor", "Pause Play; an already-paused scene stays paused.", false, false, true, false, "{}");
    reg("editor_step", "editor", "Advance a paused runtime scene by exactly one fixed 1/60 second step; returns after the step completes.", false, false, true, false, "{}");
    reg("editor_stop", "editor", "Stop Play and restore the authoring scene; runtime modifications are discarded.", false, false, true, false, "{}");
    reg("scene_save", "scene", "Save the authoring scene to its existing path in Edit mode. Use scene_save_as for an unsaved scene.", false, false, true, false, "{}");
    reg("history_undo", "editor", "Undo one scene edit in Edit mode, including manual edits. Inspect scene before undoing.", false, false, true, false, "{}");
    reg("history_redo", "editor", "Redo one scene edit in Edit mode.", false, false, true, false, "{}");

    reg("automation_get_capabilities", "core", "List tools implemented by the connected native service; check before using new workflow APIs.", true, false, true, true, "{}");
    reg("project_create", "project", "Create and open a project in a new/empty workspace directory. Current scene must be saved.", false, false, true, false,
        R"({"path":)" + PATH + R"(,"name":)" + TEXT + R"(,"template":{"enum":["2D","3D"]}})", {"path", "name"});
    reg("project_open", "project", "Open a project within the configured automation workspace. Use async=true to return early, then poll editor_get_status until project_open_pending clears.", false, false, true, false,
        R"({"path":)" + PATH + R"(,"async":)" + BOOL + "}", {"path"});
    reg("scene_new", "scene", "Create an empty authoring scene. Save the current scene first.", false, false, true, false, "{}");
    reg("scene_open", "scene", "Open an existing scene asset. Save the current scene first.", false, false, true, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("scene_save_as", "scene", "Save an authoring scene to a new .tomcat asset, without a file dialog.", false, false, true, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("scene_get_archive", "scene", "Read the canonical scene document, including complex UI, animation, tilemap and script fields.", true, false, true, false, "{}");
    reg("scene_set_archive", "scene", "Validate and atomically replace the authoring scene from a canonical document, with undo. Read the current archive and preserve identities.", false, true, true, false,
        R"({"document":)" + TEXT + "}", {"document"});
    reg("asset_list", "assets", "List registered assets and handles in stable path order.", true, false, true, false,
        R"({"offset":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":500}})");
    reg("asset_read_text", "assets", "Read a text asset up to 512 KiB.", true, false, true, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("asset_write_text", "assets", "Atomically write/register a script or supported text asset. Replacing a file requires its exact prior contents as expected_text.", false, false, true, false,
        R"({"path":)" + PATH + R"(,"text":)" + TEXT + R"(,"expected_text":)" + TEXT + "}", {"path", "text"});
    reg("asset_import", "assets", "Register an existing project asset and return its stable handle.", false, false, true, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("asset_set_import_settings", "assets", "Set import settings through the native asset manager.", false, false, true, false,
        R"({"handle":)" + ID + R"(,"settings":{"type":"object","additionalProperties":{"type":"string"}}})", {"handle", "settings"});
    reg("asset_move", "assets", "Move an asset and its identity sidecar together.", false, false, true, false,
        R"({"handle":)" + ID + R"(,"path":)" + PATH + "}", {"handle", "path"});
    reg("asset_delete", "assets", "Delete an unreferenced asset. Referenced assets are rejected.", false, false, true, false,
        R"({"handle":)" + ID + "}", {"handle"});
    reg("script_compile", "script", "Start asynchronous C# compilation. Poll script_get_status and inspect console diagnostics.", false, false, true, false, "{}");
    reg("script_attach", "script", "Attach a compiled C# script with metadata defaults and undo.", false, true, true, false,
        "{" + ENTITY_PROP + R"(,"handle":)" + ID + "}", {"entity_id", "handle"});
    reg("script_get_status", "script", "Read compilation state and whether current source has a validated build.", true, false, true, false, "{}");
    reg("build_get_settings", "build", "Read entry scene and ordered build scenes.", true, false, true, false, "{}");
    reg("build_set_scenes", "build", "Save scenes in order. The first enabled scene starts the Player.", false, false, true, false,
        R"({"entry_scene":{"type":"string","pattern":"^[0-9]+$","description":"Legacy argument. Ignored on 1.0, use scene order."},"scenes":{"type":"array","maxItems":256,"items":{"type":"object","properties":{"handle":)" + ID + R"(,"enabled":)" + BOOL + R"(},"required":["handle"],"additionalProperties":false}}})", {"scenes"});
    reg("build_player", "build", "Build the current project through the native Player pipeline. Long builds may return OUTCOME_UNKNOWN; retain request_id and inspect/retry that same request only.", false, false, true, false,
        R"({"development":)" + BOOL + "}");
    reg("prefab_save", "prefab", "Save an entity subtree as a new .tcprefab asset.", false, false, true, false,
        "{" + ENTITY_PROP + R"(,"path":)" + PATH + "}", {"entity_id", "path"});
    reg("prefab_instantiate", "prefab", "Create a linked prefab instance with fresh identities and undo.", false, true, true, false,
        R"({"handle":)" + ID + R"(,"parent_id":)" + ID + "}", {"handle"});
    reg("prefab_update", "prefab", "Refresh a linked prefab instance; revert=true also discards its overrides. Undoable.", false, true, true, false,
        "{" + ENTITY_PROP + R"(,"revert":)" + BOOL + "}", {"entity_id"});
    reg("prefab_get_overrides", "prefab", "Read linked-instance override paths.", true, false, true, false,
        "{" + ENTITY_PROP + "}", {"entity_id"});
    reg("prefab_action", "prefab", "Apply all overrides, unpack, or apply/revert one property using the same native file/scene undo path as the Inspector.", false, false, true, false,
        "{" + ENTITY_PROP + R"(,"action":{"enum":["apply","unpack","apply_property","revert_property"]},"target_id":)" + ID + R"(,"component_id":)" + ID + R"(,"property_id":)" + ID + "}", {"entity_id", "action"});
    reg("profiler_set_recording", "profiler", "Enable or disable bounded native frame profiling.", false, false, true, false,
        R"({"enabled":)" + BOOL + "}", {"enabled"});
    reg("profiler_get_frames", "profiler", "Read up to 240 captured frame summaries, GPU/CPU timing and resource usage.", true, false, true, false, "{}");
    reg("runtime_start", "runtime", "Start Play paused at frame zero, with isolated test input. Compile/save/enable the scene first.", false, false, true, false,
        R"({"width":{"type":"integer","minimum":16,"maximum":4096},"height":{"type":"integer","minimum":16,"maximum":4096}})");
    reg("runtime_step", "runtime", "Advance 1..600 fixed frames. First-frame events support key/button(code,action=press/release/repeat), pointer/scroll(x,y), text(text), focus(focused). Coordinates are game framebuffer pixels.", false, false, true, false,
        R"({"frames":{"type":"integer","minimum":1,"maximum":600},"events":{"type":"array","maxItems":1024,"items":{"type":"object"}}})");
    reg("runtime_get_input", "runtime", "Read the last deterministic input snapshot and frame number.", true, false, true, false, "{}");
    reg("runtime_assert", "runtime", "Assert an active-scene registered property equals value; float/vector tolerance is optional.", true, false, true, false,
        "{" + COMP_PROP + R"(,"property_id":)" + ID + R"(,"value":{},"tolerance":{"type":"number","minimum":0}})", {"entity_id", "component_id", "property_id", "value"});
    reg("asset_validate", "assets", "Import and validate the current source through the native artifact pipeline.", false, false, true, false,
        R"({"handle":)" + ID + "}", {"handle"});
    reg("asset_create_directory", "assets", "Create one Assets subdirectory; its parent must exist.", false, false, true, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("runtime_get_ui", "ui", "Read runtime UI rectangles, transformed centers, resolved text and click state.", true, false, true, false, "{}");
    reg("runtime_capture", "runtime", "Render the deterministic runtime to a PPM artifact without advancing time; returns its local path.", false, false, true, false, "{}");
    reg("runtime_scene_status", "runtime", "Read streaming state, progress, loaded scenes and activation timings.", true, false, true, false, "{}");
    reg("runtime_scene_load", "runtime", "Request asynchronous scene loading. In deterministic sessions, runtime_step advances activation.", false, false, true, false,
        R"({"handle":)" + ID + R"(,"additive":)" + BOOL + "}", {"handle"});
    reg("runtime_scene_unload", "runtime", "Queue unloading one loaded scene.", false, false, true, false,
        R"({"handle":)" + ID + "}", {"handle"});
    reg("runtime_scene_cancel", "runtime", "Cancel a pending scene load when the engine permits it.", false, false, true, false, "{}");
    reg("runtime_scene_activation", "runtime", "Gate activation and optionally set its native work budget. Supply both budget fields together.", false, false, true, false,
        R"({"allow":)" + BOOL + R"(,"maximum_units":{"type":"integer","minimum":1},"milliseconds":{"type":"number","minimum":0}})", {"allow"});
    reg("runtime_animator", "animation", "Drive or inspect a running sprite animator.", false, false, true, false,
        "{" + ENTITY_PROP + R"(,"action":{"enum":["status","play","stop","bool","int","float","trigger"]},"name":)" + TEXT + R"(,"value":{}})", {"entity_id", "action"});
    reg("tilemap_set_cells", "tilemap", "Paint or erase a bounded cell batch with one undo entry. Cells contain x,y,sprite or erase, optional tint/flip_x/flip_y/rotation.", false, true, true, false,
        "{" + ENTITY_PROP + R"(,"cells":{"type":"array","maxItems":10000,"items":{"type":"object"}}})", {"entity_id", "cells"});
    reg("module_list", "module", "List loaded native modules and their published editor commands.", true, false, true, false, "{}");
    reg("module_invoke", "module", "Invoke a uniquely named command published by an already loaded native module.", false, false, true, false,
        R"({"module":)" + TEXT + R"(,"command":)" + TEXT + "}", {"module", "command"});
    reg("save_list", "save", "List slots in the isolated runtime_start save directory.", true, false, true, false, "{}");
    reg("save_read", "save", "Read and verify an isolated save slot; may recover its backup. Payload is returned as hex bytes.", false, false, true, false,
        R"({"slot":)" + TEXT + "}", {"slot"});
    reg("save_write", "save", "Write a text payload using the engine's atomic save container in the isolated test directory.", false, false, true, false,
        R"({"slot":)" + TEXT + R"(,"text":)" + TEXT + R"(,"data_version":{"type":"integer","minimum":0}})", {"slot", "text", "data_version"});
    reg("save_delete", "save", "Delete one isolated test slot and its backup.", false, false, true, false,
        R"({"slot":)" + TEXT + "}", {"slot"});
    reg("profiler_export", "profiler", "Export a Chrome trace artifact from captured native frames.", false, false, true, false, "{}");
    reg("project_get_settings", "project", "Read project tags, layer names and collision masks.", true, false, true, false, "{}");
    reg("project_set_settings", "project", "Validate and persist project tags, layers and collision masks.", false, false, true, false,
        R"({"tags":{"type":"array","items":{"type":"string"}},"layer_names":{"type":"array","items":{"type":"string"},"minItems":16,"maxItems":16},"collision_masks":{"type":"array","items":{"type":"integer","minimum":0,"maximum":65535},"minItems":16,"maxItems":16}})");
    reg("player_get_settings", "project", "Read product, window, icon and data-directory settings.", true, false, true, false, "{}");
    reg("player_set_settings", "project", "Validate and persist Player settings.", false, false, true, false,
        R"({"product":)" + TEXT + R"(,"company":)" + TEXT + R"(,"version":)" + TEXT + R"(,"window_mode":)" + TEXT + R"(,"save_directory":)" + TEXT + R"(,"log_directory":)" + TEXT + R"(,"crash_directory":)" + TEXT + R"(,"icon":)" + ID + R"(,"width":)" + INT + R"(,"height":)" + INT + R"(,"native_resolution":)" + BOOL + R"(,"resizable":)" + BOOL + R"(,"vsync":)" + BOOL + "}");
    reg("asset_get_schema", "assets", "List authoring formats or request a template for one extension including the dot. For .tcsound supply a registered audio_handle. Check validation level.", true, false, true, false,
        R"({"extension":)" + EXT + R"(,"audio_handle":)" + ID + "}");
    reg("asset_check_text", "assets", "Preflight a draft without writing. Managed gameplay documents only get structural checks.", true, false, true, false,
        R"({"extension":)" + EXT + R"(,"text":)" + TEXT + "}", {"extension", "text"});
    reg("graphics_get_capabilities", "rendering", "Inspect active renderer, device, compute, readback, texture and MSAA limits.", true, false, true, false, "{}");
    reg("navigation_find_path", "navigation", "Bake or query navigation mesh over active static box colliders. Query world-space corners and path status.", true, false, true, false,
        R"({"start":)" + VEC3 + R"(,"end":)" + VEC3 + "}", {"start", "end"});
    reg("spline_sample", "spline", "Read world-space frame and length at an arc distance. Use zero for the start.", true, false, true, false,
        "{" + ENTITY_PROP + R"(,"distance":{"type":"number","minimum":0}})", {"entity_id", "distance"});
    reg("terrain_sample", "terrain", "Read saved TCS2 height in metres at local XZ. Unsaved brushes are excluded.", true, false, true, false,
        "{" + ENTITY_PROP + R"(,"x":)" + NUM + R"(,"z":)" + NUM + "}", {"entity_id", "x", "z"});
    reg("runtime_get_actions", "input", "Inspect live player slots, gamepads, action values and progress during Play.", true, false, true, false, "{}");
    reg("runtime_get_world", "open_world", "Read instance count, world origin, world time and runtime time scale during Play.", true, false, true, false, "{}");
    reg("runtime_raycast_3d", "physics3d", "Cast against runtime 3D physics, excluding triggers.", true, false, true, false,
        R"({"origin":)" + VEC3 + R"(,"direction":)" + VEC3 + R"(,"distance":{"type":"number","exclusiveMinimum":0,"maximum":1000000}})", {"origin", "direction", "distance"});
    reg("runtime_spawn_vfx", "vfx", "Spawn a VFX graph by asset handle in Play at a world position.", false, false, true, false,
        R"({"handle":)" + ID + R"(,"position":)" + VEC3 + R"(,"seed":)" + ID + "}", {"handle", "position"});
    reg("runtime_set_spline_following", "spline", "Enable or disable a spline follower in Play.", false, false, true, false,
        "{" + ENTITY_PROP + R"(,"enabled":)" + BOOL + "}", {"entity_id", "enabled"});
    reg("spline_set_points", "spline", "Replace local positions, reset rolls and regenerate cubic tangents. Preserves markers. One undo step.", false, true, true, false,
        "{" + ENTITY_PROP + R"(,"points":{"type":"array","items":)" + VEC3 + R"(,"minItems":2,"maxItems":1024}})", {"entity_id", "points"});
    reg("component_configure", "component", "Apply stable property names from component_get_schema as one undoable edit. Accepts component_id or stable component name; may add a missing component.", false, true, true, false,
        "{" + COMP_FLEX_PROP + R"(,"values":{"type":"object","minProperties":1,"maxProperties":64,"additionalProperties":)" + ANY_VAL + R"(},"add_if_missing":)" + BOOL + "}", {"entity_id", "values"},
        "1..64 properties per call",
        R"({"entity_id":"123456","component":"TomCat.Rigidbody3D","add_if_missing":true,"values":{"Mass":10,"GravityScale":1}})");

    // ==================== P0: CORE DISCOVERY, REFLECTION, TRANSACTIONS & JOBS ====================
    reg("engine_get_info", "core", "Read engine version, build ID, automation protocol, graphics/audio backends, registered component/asset/tool counts and project summary.", true, false, false, true, "{}");
    reg("capability_list", "core", "List all automation modules with tool counts, feature flags, supported asset extensions and registered component names.", true, false, false, true,
        R"({"include_components":)" + BOOL + R"(,"include_assets":)" + BOOL + "}");
    reg("tool_search", "core", "Dynamically discover native automation tools by module, keyword query or read-only filter with parameters, limits and examples.", true, false, false, true,
        R"({"module":)" + TEXT + R"(,"query":)" + TEXT + R"(,"read_only":)" + BOOL + R"(,"limit":{"type":"integer","minimum":1,"maximum":200}})", {},
        "Returns up to 200 matching tools", R"({"module":"terrain"})");
    reg("tool_get_schema", "core", "Retrieve full MCP JSON Schema, module, limits and examples for one tool or a list of tools.", true, false, false, true,
        R"({"tool":)" + TEXT + R"(,"tools":{"type":"array","items":{"type":"string"},"maxItems":64}})");
    reg("operation_execute", "core", "Execute any registered native automation tool dynamically by name and arguments. Used with dynamic discovery core mode.", false, false, false, true,
        R"({"tool":)" + TEXT + R"(,"arguments":{"type":"object"}})", {"tool", "arguments"});
    reg("operation_validate", "core", "Dry-run validate a tool invocation or staged scene edit without modifying the live scene or creating undo history.", true, false, false, false,
        R"({"tool":)" + TEXT + R"(,"arguments":{"type":"object"}})", {"tool", "arguments"});
    reg("operation_preview", "core", "Execute a staged scene edit on a temporary copy and return entity/component diff without publishing to the Editor.", true, false, false, false,
        R"({"tool":)" + TEXT + R"(,"arguments":{"type":"object"}})", {"tool", "arguments"});

    reg("component_list", "component", "List registered components in ComponentRegistry filtered by substring or addable/removable flags.", true, false, false, false,
        R"({"query":)" + TEXT + R"(,"addable_only":)" + BOOL + "}");
    reg("component_describe", "component", "Inspect complete PropertyDescriptor metadata for a component by stable name or uint64 component_id.", true, false, false, false,
        R"({"component":)" + TEXT + R"(,"component_id":)" + ID + "}");

    reg("transaction_begin", "transaction", "Begin an explicit multi-step staged scene transaction. Subsequent edits accumulate until transaction_commit or transaction_rollback.", false, false, false, false,
        R"({"label":)" + TEXT + "}");
    reg("transaction_commit", "transaction", "Validate and atomically publish the active staged transaction as a single undo entry.", false, false, false, false,
        R"({"transaction_id":)" + TEXT + "}");
    reg("transaction_rollback", "transaction", "Discard the active staged transaction without modifying the live scene.", false, false, false, false,
        R"({"transaction_id":)" + TEXT + "}");
    reg("batch_execute", "transaction", "Execute up to 1000 operations atomically in one staged scene copy with one undo entry and automatic rollback on error. Supports $step_id.id and $prev.id argument references.", false, false, false, true,
        R"({"operations":{"type":"array","minItems":1,"maxItems":1000,"items":{"type":"object"}},"atomic":)" + BOOL + R"(,"label":)" + TEXT + "}", {"operations"},
        "Up to 1000 operations per batch",
        R"({"label":"Build Village","operations":[{"id":"house","tool":"entity_create","arguments":{"name":"House_01"}},{"tool":"component_configure","arguments":{"entity_id":"$house.id","component":"TomCat.MeshRenderer","add_if_missing":true,"values":{"Primitive":1}}}]})");

    reg("job_list", "job", "List asynchronous engine automation jobs, optionally filtered by status.", true, false, false, false,
        R"({"status":{"enum":["all","queued","running","completed","failed","cancelled"]}})");
    reg("job_get_status", "job", "Read current status, progress, stage, elapsed seconds and error of an async job.", true, false, false, true,
        R"({"job_id":)" + TEXT + "}", {"job_id"});
    reg("job_get_progress", "job", "Read normalized progress [0..1] and active stage of an async job.", true, false, false, false,
        R"({"job_id":)" + TEXT + "}", {"job_id"});
    reg("job_get_result", "job", "Read the structured JSON result payload of a completed async job.", true, false, false, false,
        R"({"job_id":)" + TEXT + "}", {"job_id"});
    reg("job_cancel", "job", "Request cancellation of a running or queued async job.", false, false, false, false,
        R"({"job_id":)" + TEXT + "}", {"job_id"});
    reg("job_get_logs", "job", "Read incremental log lines emitted by an async job.", true, false, false, false,
        R"({"job_id":)" + TEXT + R"(,"after":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":500}})", {"job_id"});

    // ==================== P1: VIEWPORT, VISUAL FEEDBACK & EDITOR CONTROL ====================
    reg("viewport_capture", "viewport", "Render the Scene or Game viewport and export a PNG or PPM image artifact for visual inspection.", false, false, false, false,
        R"({"mode":{"enum":["scene","game"]},"width":{"type":"integer","minimum":16,"maximum":4096},"height":{"type":"integer","minimum":16,"maximum":4096},"format":{"enum":["png","ppm"]},"output_path":)" + TEXT + "}");
    reg("viewport_focus_entity", "viewport", "Select and frame an entity in the Scene viewport camera, returning updated camera pose.", false, false, false, false,
        "{" + ENTITY_PROP + R"(,"distance":{"type":"number","minimum":0.1,"maximum":100000},"select":)" + BOOL + "}", {"entity_id"});
    reg("viewport_set_camera", "viewport", "Position and orient the Scene EditorCamera directly by position/target or focal_point/pitch/yaw/distance.", false, false, false, false,
        R"({"position":)" + VEC3 + R"(,"target":)" + VEC3 + R"(,"focal_point":)" + VEC3 + R"(,"pitch":)" + NUM + R"(,"yaw":)" + NUM + R"(,"distance":{"type":"number","minimum":0.1,"maximum":100000},"orthographic":)" + BOOL + R"(,"mode_2d":)" + BOOL + R"(,"axis_view":{"enum":["+x","-x","+y","-y","+z","-z"]}})");
    reg("viewport_pick_entity", "viewport", "Pick the entity rendered at pixel (x, y) in the Scene viewport using the entity-ID attachment.", true, false, false, false,
        R"({"x":{"type":"integer","minimum":0},"y":{"type":"integer","minimum":0},"width":{"type":"integer","minimum":16,"maximum":4096},"height":{"type":"integer","minimum":16,"maximum":4096}})", {"x", "y"});
    reg("viewport_get_visibility", "viewport", "Inspect camera frustum visibility, screen projection and editor hide state for one entity or the active scene.", true, false, false, false,
        R"({"entity_id":)" + ID + R"(,"limit":{"type":"integer","minimum":1,"maximum":500}})");
    reg("viewport_capture_depth", "viewport", "Render a linearized scene depth visualization PNG/PPM from the current EditorCamera for spatial analysis.", false, false, false, false,
        R"({"width":{"type":"integer","minimum":16,"maximum":2048},"height":{"type":"integer","minimum":16,"maximum":2048},"near_clip":{"type":"number","exclusiveMinimum":0},"far_clip":{"type":"number","exclusiveMinimum":0},"format":{"enum":["png","ppm"]},"output_path":)" + TEXT + "}");
    reg("viewport_capture_normals", "viewport", "Render a world-space normal visualization PNG/PPM from the current EditorCamera for surface/lighting analysis.", false, false, false, false,
        R"({"width":{"type":"integer","minimum":16,"maximum":2048},"height":{"type":"integer","minimum":16,"maximum":2048},"format":{"enum":["png","ppm"]},"output_path":)" + TEXT + "}");

    reg("editor_select_entities", "editor", "Select an entity (or clear selection with null) in the Editor hierarchy.", false, false, false, false,
        R"({"entity_id":{"anyOf":[)" + ID + R"(,{"type":"null"}]}})");
    reg("editor_get_selection", "editor", "Read the currently selected entity, hovered entity, gizmo mode and EditorCamera pose.", true, false, false, false, "{}");
    reg("editor_set_visibility", "editor", "Hide, show, isolate an entity or unhide all entities in the Scene viewport.", false, false, false, false,
        R"({"action":{"enum":["hide","show","toggle_hide","isolate","unhide_all"]},"entity_id":)" + ID + "}", {"action"});
    reg("editor_set_gizmo", "editor", "Configure Scene gizmo mode (none/translate/rotate/scale), coordinate space (local/world) and pivot.", false, false, false, false,
        R"({"mode":{"enum":["none","translate","rotate","scale"]},"space":{"enum":["local","world"]},"pivot":{"enum":["pivot","center"]}})");
    reg("editor_align_entities", "editor", "Run native editor alignment actions (drop_to_ground, align_camera_to_view).", false, false, false, false,
        R"({"action":{"enum":["drop_to_ground","align_camera_to_view"]},"entity_id":)" + ID + "}", {"action"});
    reg("editor_get_panels", "editor", "Inspect visibility state of Editor panels.", true, false, false, false, "{}");
    reg("editor_set_panel", "editor", "Show or hide a named Editor panel.", false, false, false, false,
        R"({"panel":)" + TEXT + R"(,"visible":)" + BOOL + "}", {"panel", "visible"});

    // ==================== P1: AUTO-DIAGNOSTICS & VALIDATION ====================
    reg("project_validate", "diagnostics", "Validate project metadata, build scene configuration, script compilation state and missing assets.", true, false, false, false, "{}");
    reg("scene_validate", "diagnostics", "Validate active scene hierarchy, transforms, asset references, cameras, lights and scripts.", true, false, false, false, "{}");
    reg("asset_find_missing", "diagnostics", "Find missing assets in AssetRegistry and broken asset handles referenced by the active scene.", true, false, false, false, "{}");
    reg("asset_find_references", "diagnostics", "Query bidirectional asset references (used_by and depends_on) via AssetReferenceIndex.", true, false, false, false,
        R"({"handle":)" + ID + "}", {"handle"});
    reg("script_get_diagnostics", "diagnostics", "Read structured C# script compiler status and error/warning diagnostics.", true, false, false, false,
        R"({"severity_min":{"type":"integer","minimum":0,"maximum":3},"limit":{"type":"integer","minimum":1,"maximum":500}})");
    reg("physics_validate", "diagnostics", "Validate 2D and 3D physics components, rigidbody masses, collider extents and collision matrix.", true, false, false, false, "{}");
    reg("navigation_validate", "diagnostics", "Validate walkable scene geometry and run a dry-run navigation mesh bake diagnostic.", true, false, false, false,
        R"({"radius":)" + NUM + R"(,"height":)" + NUM + R"(,"climb":)" + NUM + R"(,"slope":)" + NUM + "}");
    reg("rendering_validate", "diagnostics", "Validate cameras, 3D lights, environment, missing meshes/materials and GPU capability limits.", true, false, false, false, "{}");
    reg("performance_analyze", "diagnostics", "Analyze profiler frames, draw calls, entity/component counts and texture budgets with recommendations.", true, false, false, false, "{}");

    // ==================== P1/P2: TERRAIN MODULE ====================
    reg("terrain_create", "terrain", "Create a Terrain entity backed by a new TCS2 TerrainSurfaceV2 directory, baked mesh and albedo texture.", false, true, false, false,
        R"({"name":)" + TEXT + R"(,"asset_path":)" + PATH + R"(,"chunks_x":{"type":"integer","minimum":1,"maximum":16},"chunks_z":{"type":"integer","minimum":1,"maximum":16},"chunk_cells":{"enum":[64,128,256,512]},"spacing":{"type":"number","minimum":0.5,"maximum":32},"base_height":)" + NUM + "}", {"name", "asset_path"});
    reg("terrain_get_info", "terrain", "Inspect TCS2 terrain dimensions, chunk coords, spacing, height range, active PBR layers and hole count.", true, false, false, false,
        "{" + ENTITY_PROP + "}", {"entity_id"});
    reg("terrain_sculpt", "terrain", "Apply raise, lower, smooth, set_height or flatten sculpt operations to a TCS2 terrain and persist updated mesh.", false, false, false, false,
        "{" + ENTITY_PROP + R"(,"mode":{"enum":["raise","lower","smooth","set_height","flatten"]},"x":)" + NUM + R"(,"z":)" + NUM + R"(,"radius":{"type":"number","minimum":0.5,"maximum":4096},"strength":{"type":"number","exclusiveMinimum":0,"maximum":1},"target_height":)" + NUM + R"(,"falloff":{"type":"number","minimum":0,"maximum":0.99}})", {"entity_id", "mode"});
    reg("terrain_paint_layer", "terrain", "Paint a PBR terrain splatmap layer at local (x, z) and persist composite albedo.", false, false, false, false,
        "{" + ENTITY_PROP + R"(,"x":)" + NUM + R"(,"z":)" + NUM + R"(,"radius":{"type":"number","minimum":0.5,"maximum":4096},"strength":{"type":"number","exclusiveMinimum":0,"maximum":1},"layer_index":{"type":"integer","minimum":0,"maximum":7},"falloff":{"type":"number","minimum":0,"maximum":0.99}})", {"entity_id", "x", "z", "radius", "layer_index"});
    reg("terrain_set_holes", "terrain", "Dig or fill terrain holes by cell coordinates or circular brush.", false, false, false, false,
        "{" + ENTITY_PROP + R"(,"cells":{"type":"array","items":{"type":"object"}},"x":)" + NUM + R"(,"z":)" + NUM + R"(,"radius":)" + NUM + R"(,"hole":)" + BOOL + "}", {"entity_id"});
    reg("terrain_grade_road", "terrain", "Grade a road polyline across TCS2 terrain using native GradeTerrainRoad with height cut/fill and texture painting.", false, false, false, false,
        "{" + ENTITY_PROP + R"(,"points":{"type":"array","items":)" + VEC3 + R"(,"minItems":2,"maxItems":256},"radius":{"type":"number","minimum":0.5,"maximum":512},"strength":{"type":"number","exclusiveMinimum":0,"maximum":1},"falloff":{"type":"number","minimum":0,"maximum":0.99},"layer_index":{"type":"integer","minimum":0,"maximum":7},"max_cut_fill":{"type":"number","minimum":0}})", {"entity_id", "points", "radius"});
    reg("terrain_manage_chunks", "terrain", "Add, remove or batch-expand sparse chunks on a TCS2 terrain.", false, false, false, false,
        "{" + ENTITY_PROP + R"(,"action":{"enum":["add","remove","batch_expand"]},"chunk_x":)" + INT + R"(,"chunk_z":)" + INT + R"(,"min_x":)" + INT + R"(,"min_z":)" + INT + R"(,"max_x":)" + INT + R"(,"max_z":)" + INT + R"(,"init_mode":{"enum":["continue_boundary","flat"]},"flat_height":)" + NUM + "}", {"entity_id", "action"});
    reg("terrain_configure_layers", "terrain", "List, add or remove PBR surface layers on a TCS2 terrain.", false, false, false, false,
        "{" + ENTITY_PROP + R"(,"action":{"enum":["list","add","remove"]},"name":)" + TEXT + R"(,"albedo":)" + ID + R"(,"normal":)" + ID + R"(,"roughness":)" + ID + R"(,"tiling_scale":)" + NUM + R"(,"default_albedo":)" + VEC3 + R"(,"default_roughness":)" + NUM + R"(,"layer_index":)" + INT + R"(,"fallback_index":)" + INT + "}", {"entity_id", "action"});

    // ==================== P1/P2: OPEN WORLD MODULE ====================
    reg("world_partition_create", "open_world", "Create and validate a versioned WorldManifest grid asset (.tcworld).", false, false, false, false,
        R"({"path":)" + PATH + R"(,"name":)" + TEXT + R"(,"min_x":)" + INT + R"(,"max_x":)" + INT + R"(,"min_z":)" + INT + R"(,"max_z":)" + INT + R"(,"cell_size":{"type":"number","minimum":16,"maximum":4096},"active_radius":{"type":"integer","minimum":0,"maximum":8},"retain_radius":{"type":"integer","minimum":0,"maximum":12}})", {"path", "name"});
    reg("world_partition_get_info", "open_world", "Load and validate a WorldManifest asset, returning cells, bounds and streaming radii.", true, false, false, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("world_partition_set_cell", "open_world", "Assign a scene handle, bounds or HLOD proxy to a cell in a WorldManifest asset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"x":)" + INT + R"(,"z":)" + INT + R"(,"scene_handle":)" + ID + R"(,"scene_path":)" + TEXT + R"(,"hlod_handle":)" + ID + "}", {"path", "x", "z"});
    reg("foliage_paint", "open_world", "Generate deterministic foliage instances along a brush path on a FoliageComponent using FoliageBrushEngine.", false, true, false, false,
        "{" + ENTITY_PROP + R"(,"terrain_entity_id":)" + ID + R"(,"from_xz":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"to_xz":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"radius":{"type":"number","minimum":0.5,"maximum":1000},"density":{"type":"number","exclusiveMinimum":0,"maximum":100},"min_spacing":{"type":"number","minimum":0.1,"maximum":200},"min_slope_deg":)" + NUM + R"(,"max_slope_deg":)" + NUM + R"(,"seed":)" + INT + R"(,"scale_min":)" + NUM + R"(,"scale_max":)" + NUM + "}", {"entity_id", "from_xz", "to_xz"});
    reg("foliage_erase", "open_world", "Erase foliage instances within a radius along a path on a FoliageComponent.", false, true, false, false,
        "{" + ENTITY_PROP + R"(,"from_xz":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"to_xz":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"radius":{"type":"number","minimum":0.5,"maximum":1000}})", {"entity_id", "from_xz", "to_xz", "radius"});
    reg("foliage_get_info", "open_world", "Inspect foliage instance counts, bounds and LOD tier buckets for a FoliageComponent.", true, false, false, false,
        "{" + ENTITY_PROP + R"(,"camera_position":)" + VEC3 + "}", {"entity_id"});
    reg("hlod_bake", "open_world", "Collect static meshes from the active scene and build simplified HLOD proxy meshes via BatchHlodBuilder. Supports async=true job execution.", false, false, false, false,
        R"({"output_dir":)" + PATH + R"(,"cell_size":{"type":"number","minimum":16,"maximum":4096},"target_triangles":{"type":"integer","minimum":16,"maximum":50000},"incremental":)" + BOOL + R"(,"async":)" + BOOL + "}", {"output_dir"});
    reg("pcg_bake", "open_world", "Validate a .tcpcg procedural placement graph and spawn bounded placed entities in Edit mode.", false, true, false, false,
        R"({"path":)" + PATH + R"(,"parent_id":)" + ID + R"(,"origin":)" + VEC3 + R"(,"extent":)" + VEC3 + R"(,"seed":)" + INT + R"(,"max_instances":{"type":"integer","minimum":1,"maximum":500}})", {"path"});

    // ==================== P1/P2: SKELETAL ANIMATION MODULE ====================
    reg("avatar_guess", "animation", "Auto-guess humanoid bone mappings from a registered skeleton/model asset.", true, false, false, false,
        R"({"skeleton_handle":)" + ID + "}", {"skeleton_handle"});
    reg("avatar_validate", "animation", "Validate a humanoid avatar mapping JSON/YAML against a registered skeleton asset.", true, false, false, false,
        R"({"skeleton_handle":)" + ID + R"(,"mapping_text":)" + TEXT + "}", {"skeleton_handle", "mapping_text"});
    reg("avatar_set_ik_goal", "animation", "Configure humanoid IK goal or bone override on an Animator3DComponent entity.", false, true, false, false,
        "{" + ENTITY_PROP + R"(,"bone":)" + TEXT + R"(,"weight":{"type":"number","minimum":0,"maximum":1},"rotation":)" + VEC4 + R"(,"additive":)" + BOOL + "}", {"entity_id", "bone"});
    reg("montage_create", "animation", "Create and validate a .tcmontage AnimationMontage asset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"slot_key":)" + TEXT + R"(,"blend_in_ticks":)" + INT + R"(,"blend_out_ticks":)" + INT + R"(,"segments":{"type":"array","items":{"type":"object"}},"sections":{"type":"array","items":{"type":"object"}},"notifies":{"type":"array","items":{"type":"object"}}})", {"path"});
    reg("montage_edit", "animation", "Update slot, blend timings, segments, sections or notifies of an existing .tcmontage asset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"slot_key":)" + TEXT + R"(,"blend_in_ticks":)" + INT + R"(,"blend_out_ticks":)" + INT + R"(,"add_section":{"type":"object"},"add_notify":{"type":"object"}})", {"path"});
    reg("animator_3d_configure", "animation", "Configure Animator3DComponent clip, controller, speed, blend duration, looping, avatar mapping and overlay layer.", false, true, false, false,
        "{" + ENTITY_PROP + R"(,"clip_handle":)" + ID + R"(,"clip_name":)" + TEXT + R"(,"controller_handle":)" + ID + R"(,"speed":)" + NUM + R"(,"blend_duration":)" + NUM + R"(,"playing":)" + BOOL + R"(,"loop":)" + BOOL + R"(,"enable_retargeting":)" + BOOL + R"(,"avatar_mapping":)" + TEXT + R"(,"overlay_clip":)" + ID + R"(,"overlay_mask_bone":)" + TEXT + R"(,"overlay_weight":)" + NUM + "}", {"entity_id"});
    reg("animator_3d_control", "animation", "Control or inspect a running 3D Animator3DComponent during Play (status/play/pause/set_speed/set_clip).", false, false, false, false,
        "{" + ENTITY_PROP + R"(,"action":{"enum":["status","play","pause","set_speed","set_clip"]},"speed":)" + NUM + R"(,"clip_name":)" + TEXT + "}", {"entity_id", "action"});

    // ==================== P1/P2: TIMELINE MODULE ====================
    reg("timeline_create", "timeline", "Create and register a validated .tctimeline TimelineAsset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"duration_seconds":{"type":"number","exclusiveMinimum":0,"maximum":3600},"display_rate":{"type":"integer","minimum":1,"maximum":240}})", {"path"});
    reg("timeline_add_track", "timeline", "Add a typed track and slot (brain/camera/animator/signal/audio/transform) to a .tctimeline asset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"name":)" + TEXT + R"(,"kind":{"enum":["brain","camera","animator","signal","audio","transform"]},"muted":)" + BOOL + "}", {"path", "name", "kind"});
    reg("timeline_add_clip", "timeline", "Add a clip to an existing track in a .tctimeline asset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"track_id":)" + ID + R"(,"start_seconds":{"type":"number","minimum":0},"duration_seconds":{"type":"number","exclusiveMinimum":0},"source_handle":)" + ID + R"(,"rate":)" + NUM + R"(,"loop":)" + BOOL + R"(,"volume":)" + NUM + "}", {"path", "track_id", "start_seconds", "duration_seconds"});
    reg("timeline_bind_entity", "timeline", "Bind a timeline slot ID to a scene entity on a TimelineDirector component.", false, true, false, false,
        "{" + ENTITY_PROP + R"(,"timeline_handle":)" + ID + R"(,"slot_id":)" + ID + R"(,"target_entity_id":)" + ID + R"(,"play_on_start":)" + BOOL + R"(,"loop":)" + BOOL + "}", {"entity_id"});
    reg("timeline_control", "timeline", "Control or inspect a TimelineDirector component (status/play/stop/skip/seek).", false, false, false, false,
        "{" + ENTITY_PROP + R"(,"action":{"enum":["status","play","stop","skip","seek"]},"time_seconds":{"type":"number","minimum":0}})", {"entity_id", "action"});

    // ==================== P2: NAVIGATION MODULE ====================
    reg("navigation_bake", "navigation", "Bake NavigationMesh from active scene static colliders with custom AgentProfile. Supports async=true job execution.", false, false, false, false,
        R"({"radius":{"type":"number","exclusiveMinimum":0},"height":{"type":"number","exclusiveMinimum":0},"climb":{"type":"number","minimum":0},"slope":{"type":"number","minimum":0,"maximum":89},"cell":{"type":"number","exclusiveMinimum":0},"cell_height":{"type":"number","exclusiveMinimum":0},"window":)" + VEC4 + R"(,"async":)" + BOOL + "}");
    reg("navigation_get_info", "navigation", "Inspect current baked NavigationMesh revision, geometry counts and AgentProfile.", true, false, false, false, "{}");
    reg("navigation_configure_agent", "navigation", "Create or update a .tcnav navigation portal/agent configuration asset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"portals":{"type":"array","items":{"type":"object"}}})", {"path"});

    // ==================== P2: AI MODULE ====================
    reg("ai_bt_create", "ai", "Create and validate a structured .tcbt Behavior Tree asset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"root":{"type":"object"},"blackboard":{"type":"object"}})", {"path", "root"});
    reg("ai_bt_edit_node", "ai", "Add, update or remove a node by path or key in an existing .tcbt Behavior Tree asset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"action":{"enum":["replace_root","append_child","update_blackboard"]},"node":{"type":"object"},"blackboard":{"type":"object"}})", {"path", "action"});
    reg("ai_bt_inspect", "ai", "Inspect a .tcbt Behavior Tree asset structure, node count and blackboard keys.", true, false, false, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("ai_blackboard_configure", "ai", "Read or update blackboard default key-value pairs in a .tcbt or .tcdata asset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"values":{"type":"object"}})", {"path", "values"});
    reg("ai_debug_inspect", "ai", "Inspect AI-related entities, attached scripts, navigation state and transforms in the active scene.", true, false, false, false,
        R"({"tag_filter":)" + TEXT + "}");

    // ==================== P2: INPUT MODULE ====================
    reg("input_asset_get", "input", "Parse a .tcinput InputActionAsset into structured action maps, actions and bindings.", true, false, false, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("input_action_upsert", "input", "Create or update an action map and action in a .tcinput asset using InputActionAsset codec.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"map":)" + TEXT + R"(,"action":)" + TEXT + R"(,"value_type":{"enum":["button","axis1d","axis2d"]},"press_point":)" + NUM + R"(,"context":)" + TEXT + R"(,"priority":)" + INT + "}", {"path", "map", "action"});
    reg("input_binding_upsert", "input", "Add or remap a key/mouse/gamepad/composite2d binding on an action in a .tcinput asset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"map":)" + TEXT + R"(,"action":)" + TEXT + R"(,"kind":{"enum":["key","mouse_button","gamepad_button","gamepad_axis","gamepad_stick2d","composite2d"]},"code":)" + INT + R"(,"up":)" + INT + R"(,"down":)" + INT + R"(,"left":)" + INT + R"(,"right":)" + INT + R"(,"scale":)" + NUM + R"(,"dead_zone":)" + NUM + R"(,"interaction":{"enum":["press","tap","hold","double_tap"]},"replace_existing":)" + BOOL + "}", {"path", "map", "action", "kind"});
    reg("input_player_assign", "input", "Assign an imported input asset to a PlayerInput slot, selecting a map with bindings for the requested scheme.", false, true, false, false,
        R"({"path":)" + PATH + R"(,"player_slot":{"type":"integer","minimum":0,"maximum":7},"scheme":{"enum":["keyboard_mouse","gamepad","touch"]}})", {"path", "player_slot"});

    // ==================== P2: 3D PHYSICS MODULE ====================
    reg("physics3d_configure_body", "physics3d", "Atomically configure Rigidbody3D and Box/Sphere/Capsule collider on an entity in one undo step.", false, true, false, false,
        "{" + ENTITY_PROP + R"(,"body_type":{"enum":["static","kinematic","dynamic"]},"mass":{"type":"number","minimum":0},"gravity_factor":)" + NUM + R"(,"linear_damping":)" + NUM + R"(,"angular_damping":)" + NUM + R"(,"collider":{"enum":["none","box","sphere","capsule"]},"size":)" + VEC3 + R"(,"radius":)" + NUM + R"(,"height":)" + NUM + R"(,"is_trigger":)" + BOOL + "}", {"entity_id"});
    reg("physics3d_configure_joint", "physics3d", "Configure a 3D joint component (Fixed/Hinge/Distance/Slider/Spring) on an entity or inspect/update a .tcphysics asset.", false, true, false, false,
        "{" + ENTITY_PROP + R"(,"joint_component":)" + TEXT + R"(,"connected_entity_id":)" + ID + R"(,"values":{"type":"object"}})", {"entity_id", "joint_component"});
    reg("physics3d_raycast", "physics3d", "Cast a ray against the runtime 3D physics world (single or all hits, optional triggers and layer mask).", true, false, false, false,
        R"({"origin":)" + VEC3 + R"(,"direction":)" + VEC3 + R"(,"distance":{"type":"number","exclusiveMinimum":0,"maximum":1000000},"all":)" + BOOL + R"(,"include_triggers":)" + BOOL + R"(,"layer_mask":{"type":"integer","minimum":0,"maximum":65535}})", {"origin", "direction", "distance"});
    reg("physics3d_overlap", "physics3d", "Perform a runtime 3D physics sphere or box overlap query.", true, false, false, false,
        R"({"shape":{"enum":["sphere","box"]},"center":)" + VEC3 + R"(,"radius":)" + NUM + R"(,"half_extents":)" + VEC3 + R"(,"include_triggers":)" + BOOL + R"(,"layer_mask":{"type":"integer","minimum":0,"maximum":65535}})", {"shape", "center"});
    reg("physics3d_sweep", "physics3d", "Perform a runtime 3D physics sphere or box sweep cast.", true, false, false, false,
        R"({"shape":{"enum":["sphere","box"]},"origin":)" + VEC3 + R"(,"direction":)" + VEC3 + R"(,"distance":{"type":"number","exclusiveMinimum":0,"maximum":1000000},"radius":)" + NUM + R"(,"half_extents":)" + VEC3 + R"(,"include_triggers":)" + BOOL + "}", {"shape", "origin", "direction", "distance"});
    reg("physics3d_get_settings", "physics3d", "Read active scene Physics3DSettings (gravity, fixed timestep, solver steps).", true, false, false, false, "{}");
    reg("physics3d_set_settings", "physics3d", "Update active scene Physics3DSettings (gravity, fixed timestep, collision steps).", false, true, false, false,
        R"({"gravity":)" + VEC3 + R"(,"fixed_timestep":{"type":"number","exclusiveMinimum":0,"maximum":0.1},"collision_steps":{"type":"integer","minimum":1,"maximum":16}})");
    reg("physics3d_debug_info", "physics3d", "Inspect active 3D physics runtime stats, body counts, capacities and sync state.", true, false, false, false, "{}");

    // ==================== P1/P2: PARTICLES & VFX MODULE ====================
    reg("vfx_graph_get", "vfx", "Parse a .tcvfx VfxGraph asset into structured parameters and DAG nodes.", true, false, false, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("vfx_graph_edit", "vfx", "Create or edit a .tcvfx VfxGraph asset (emitter settings, nodes, links), compile-validate and register it.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"count":{"type":"integer","minimum":1,"maximum":100000},"lifetime":)" + NUM + R"(,"speed":)" + NUM + R"(,"lift":)" + NUM + R"(,"gravity":)" + NUM + R"(,"drag":)" + NUM + R"(,"size":)" + NUM + R"(,"end_size":)" + NUM + R"(,"color":)" + VEC4 + R"(,"end_color":)" + VEC4 + R"(,"sphere":)" + BOOL + R"(,"stretched":)" + BOOL + R"(,"additive":)" + BOOL + R"(,"nodes":{"type":"array","items":{"type":"object"}}})", {"path"});
    reg("vfx_graph_compile", "vfx", "Compile a .tcvfx VfxGraph asset and report generated draw program count and diagnostics.", true, false, false, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("particle_system_configure", "vfx", "Configure 2D or 3D ParticleSystem component properties on an entity in one undoable edit.", false, true, false, false,
        "{" + ENTITY_PROP + R"(,"dimension":{"enum":["2D","3D"]},"values":{"type":"object"}})", {"entity_id", "values"});

    // ==================== P1/P2: SHADER GRAPH MODULE ====================
    reg("shader_graph_create", "shader_graph", "Create a new PBR or Unlit .tcshadergraph asset and register it.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"name":)" + TEXT + R"(,"is_pbr":)" + BOOL + "}", {"path"});
    reg("shader_graph_get", "shader_graph", "Parse a .tcshadergraph asset into structured nodes and links.", true, false, false, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("shader_graph_edit", "shader_graph", "Add, update or remove nodes and links in a .tcshadergraph asset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"add_node":{"type":"object"},"remove_node_id":)" + INT + R"(,"add_link":{"type":"object"},"remove_link":{"type":"object"}})", {"path"});
    reg("shader_graph_compile", "shader_graph", "Compile a .tcshadergraph asset with ShaderGraphCompiler and return reflection bindings, sampler count and diagnostics.", true, false, false, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("shader_graph_export_material", "shader_graph", "Compile a .tcshadergraph, export .glsl shader and .tcmat material asset, and register both.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"shader_path":)" + PATH + R"(,"material_path":)" + PATH + "}", {"path", "material_path"});

    // ==================== P2: AUDIO MODULE ====================
    reg("audio_get_status", "audio", "Inspect AudioEngine backend, hardware availability, streaming capability, bus volumes and voice counts.", true, false, false, false, "{}");
    reg("audio_set_mixer", "audio", "Set volume, mute or solo for Master, Music or SFX mixer group on AudioEngine.", false, false, false, false,
        R"({"group":{"enum":["master","music","sfx"]},"volume":{"type":"number","minimum":0,"maximum":2},"muted":)" + BOOL + R"(,"solo":)" + BOOL + "}", {"group"});
    reg("audio_sound_graph_create", "audio", "Create a validated .tcsound SoundGraphAsset referencing an audio clip.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"event_name":)" + TEXT + R"(,"clip_handle":)" + ID + R"(,"bus_name":)" + TEXT + "}", {"path", "clip_handle"});
    reg("audio_sound_graph_edit", "audio", "Edit event metadata, parameters, nodes or edges in an existing .tcsound SoundGraphAsset.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"event_name":)" + TEXT + R"(,"max_polyphony":{"type":"integer","minimum":1,"maximum":64},"add_node":{"type":"object"},"add_edge":{"type":"object"}})", {"path"});
    reg("audio_preview_play", "audio", "Play an audio clip preview voice through AudioEngine and return its voice handle.", false, false, false, false,
        R"({"clip_handle":)" + ID + R"(,"volume":{"type":"number","minimum":0,"maximum":2},"pitch":{"type":"number","minimum":0.1,"maximum":4},"loop":)" + BOOL + "}", {"clip_handle"});
    reg("audio_preview_stop", "audio", "Stop one preview voice or all active automation audio preview voices.", false, false, false, false,
        R"({"voice_id":)" + ID + "}");

    // ==================== P1/P2: RENDERING MODULE ====================
    reg("rendering_get_settings", "rendering", "Read active scene Environment3D settings, light/probe counts and Renderer3D statistics.", true, false, false, false, "{}");
    reg("rendering_configure_environment", "rendering", "Configure or create the scene Environment3D component (sky, ambient, exposure, bloom, AO, fog, AA, GI).", false, true, false, false,
        R"({"entity_id":)" + ID + R"(,"sky_color":)" + VEC4 + R"(,"ground_color":)" + VEC4 + R"(,"intensity":)" + NUM + R"(,"ambient_intensity":)" + NUM + R"(,"exposure":)" + NUM + R"(,"bloom_strength":)" + NUM + R"(,"ao_strength":)" + NUM + R"(,"fog_enabled":)" + BOOL + R"(,"fog_color":)" + VEC4 + R"(,"fog_start":)" + NUM + R"(,"fog_end":)" + NUM + R"(,"aa_mode":{"type":"integer","minimum":0,"maximum":2},"realtime_gi":)" + BOOL + "}");
    reg("rendering_create_light", "rendering", "Create a configured 3D light entity (directional/point/spot) in one undoable edit.", false, true, false, false,
        R"({"name":)" + TEXT + R"(,"type":{"enum":["directional","point","spot"]},"position":)" + VEC3 + R"(,"rotation":)" + VEC3 + R"(,"color":)" + VEC4 + R"(,"intensity":)" + NUM + R"(,"range":)" + NUM + R"(,"inner_angle":)" + NUM + R"(,"outer_angle":)" + NUM + R"(,"cast_shadows":)" + BOOL + "}", {"name", "type"});
    reg("rendering_create_reflection_probe", "rendering", "Create a configured ReflectionProbeComponent entity in one undoable edit.", false, true, false, false,
        R"({"name":)" + TEXT + R"(,"position":)" + VEC3 + R"(,"box_size":)" + VEC3 + R"(,"intensity":)" + NUM + R"(,"resolution":{"enum":[32,64,128,256,512]},"box_projection":)" + BOOL + "}", {"name"});
    reg("rendering_bake_lightmap", "rendering", "Trigger or query asynchronous scene lightmap baking via AsyncLightmapBakeJob / AutomationJobManager.", false, false, false, false,
        R"({"resolution":{"type":"integer","minimum":32,"maximum":2048},"bounces":{"type":"integer","minimum":0,"maximum":4},"samples":{"type":"integer","minimum":1,"maximum":256},"use_gpu":)" + BOOL + "}");

    // ==================== P1/P2: UI MODULE ====================
    reg("ui_create_canvas", "ui", "Create a Canvas entity (and UIEventSystem if absent) in one undoable edit.", false, true, false, false,
        R"({"name":)" + TEXT + R"(,"render_mode":{"type":"integer","minimum":0,"maximum":2},"reference_resolution":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2}})");
    reg("ui_create_widget", "ui", "Create a UI widget entity (panel/image/text/button/slider/input_field/scroll_view) with RectTransform under a parent Canvas/node.", false, true, false, false,
        R"({"name":)" + TEXT + R"(,"widget":{"enum":["panel","image","text","button","slider","input_field","scroll_view"]},"parent_id":)" + ID + R"(,"position":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"size":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"anchor_min":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"anchor_max":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"text":)" + TEXT + R"(,"color":)" + VEC4 + R"(,"font_size":)" + NUM + "}", {"name", "widget"});
    reg("ui_configure_layout", "ui", "Configure UILayoutGroup on a UI container entity.", false, true, false, false,
        "{" + ENTITY_PROP + R"(,"values":{"type":"object"}})", {"entity_id", "values"});
    reg("ui_configure_theme", "ui", "Configure UITheme or UILocalization component on an entity.", false, true, false, false,
        "{" + ENTITY_PROP + R"(,"component":{"enum":["TomCat.UITheme","TomCat.UILocalization","TomCat.UILocalizedText"]},"values":{"type":"object"}})", {"entity_id", "component", "values"});
    reg("ui_inspect_layout", "ui", "Compute and inspect UI layout rectangles and resolved text for the active scene at a target viewport resolution.", true, false, false, false,
        R"({"width":{"type":"integer","minimum":16,"maximum":4096},"height":{"type":"integer","minimum":16,"maximum":4096}})");

    // ==================== P1/P2: DATA ASSETS MODULE ====================
    reg("data_asset_list_types", "data_assets", "List discovered .tcdata ScriptableObject types in the project and compiled C# metadata.", true, false, false, false, "{}");
    reg("data_asset_create", "data_assets", "Create and register a new .tcdata data asset using ScriptableObjectDraft.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"type_name":)" + TEXT + R"(,"name":)" + TEXT + R"(,"fields":{"type":"object"}})", {"path", "type_name"});
    reg("data_asset_get", "data_assets", "Read typed fields and metadata from a .tcdata asset via ScriptableObjectDraft.", true, false, false, false,
        R"({"path":)" + PATH + "}", {"path"});
    reg("data_asset_set_fields", "data_assets", "Update fields on a .tcdata asset with atomic roundtrip validation via ScriptableObjectDraft.", false, false, false, false,
        R"({"path":)" + PATH + R"(,"name":)" + TEXT + R"(,"fields":{"type":"object"}})", {"path", "fields"});
    reg("data_asset_get_references", "data_assets", "Extract asset handles referenced inside a .tcdata asset.", true, false, false, false,
        R"({"path":)" + PATH + "}", {"path"});
}

} // namespace TomCat
