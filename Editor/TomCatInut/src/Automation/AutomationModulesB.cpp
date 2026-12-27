#include "AutomationContext.h"
#include "TomCat/Asset/SoundGraphAsset.h"
#include "TomCat/Audio/AudioEngine.h"
#include "TomCat/Core/InputActionAsset.h"
#include "TomCat/Editor/ScriptableObjectDraft.h"
#include "TomCat/Gameplay/VfxGraph.h"
#include "TomCat/Lighting/LightmapBaker.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/ShaderGraph.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Scene/Components.h"
#include <algorithm>
#include <set>
#include <sstream>

namespace TomCat {
namespace {
using namespace AutomationDetail;
using namespace AutomationJson;

std::string YamlToJson(const YAML::Node& node) {
    if (!node || node.IsNull()) return "null";
    if (node.IsScalar()) {
        const std::string& s = node.Scalar();
        if (node.Tag() == "!") return Quote(s);
        if (s == "true" || s == "false") return s;
        char* end = nullptr;
        const double d = std::strtod(s.c_str(), &end);
        if (end && *end == '\0' && !s.empty() && std::isfinite(d)) {
            // Preserve integer/float JSON numbers while quoting strings with leading zeros.
            if (!(s.size() > 1 && s[0] == '0' && s[1] != '.')) return s;
        }
        return Quote(s);
    }
    if (node.IsSequence()) {
        std::vector<std::string> items;
        for (const auto& item : node) items.push_back(YamlToJson(item));
        return Array(items);
    }
    if (node.IsMap()) {
        std::string out = "{";
        for (const auto& kv : node) {
            if (out.size() > 1) out += ',';
            out += Quote(kv.first.as<std::string>()) + ':' + YamlToJson(kv.second);
        }
        return out + '}';
    }
    return "null";
}

size_t CountBtNodes(const YAML::Node& node) {
    if (!node || !node.IsMap()) return 0;
    size_t count = 1;
    if (node["Children"] && node["Children"].IsSequence()) {
        for (const auto& c : node["Children"]) count += CountBtNodes(c);
    }
    if (node["Child"] && node["Child"].IsMap()) count += CountBtNodes(node["Child"]);
    return count;
}

ShaderNodeKind ParseShaderNodeKind(const std::string& s) {
    if (s == "ConstantFloat") return ShaderNodeKind::ConstantFloat;
    if (s == "ConstantColor") return ShaderNodeKind::ConstantColor;
    if (s == "UV") return ShaderNodeKind::UV;
    if (s == "TextureSample") return ShaderNodeKind::TextureSample;
    if (s == "Add") return ShaderNodeKind::Add;
    if (s == "Subtract") return ShaderNodeKind::Subtract;
    if (s == "Multiply") return ShaderNodeKind::Multiply;
    if (s == "Lerp") return ShaderNodeKind::Lerp;
    if (s == "Minimum") return ShaderNodeKind::Minimum;
    if (s == "Maximum") return ShaderNodeKind::Maximum;
    if (s == "OneMinus") return ShaderNodeKind::OneMinus;
    if (s == "Saturate") return ShaderNodeKind::Saturate;
    if (s == "Absolute") return ShaderNodeKind::Absolute;
    if (s == "Dot3") return ShaderNodeKind::Dot3;
    if (s == "Sine") return ShaderNodeKind::Sine;
    if (s == "Fraction") return ShaderNodeKind::Fraction;
    if (s == "Normalize") return ShaderNodeKind::Normalize;
    if (s == "NormalUnpack") return ShaderNodeKind::NormalUnpack;
    if (s == "Fresnel") return ShaderNodeKind::Fresnel;
    if (s == "PbrMasterOutput") return ShaderNodeKind::PbrMasterOutput;
    if (s == "UnlitMasterOutput") return ShaderNodeKind::UnlitMasterOutput;
    throw Failure("INVALID_ARGUMENT", "Unknown ShaderNodeKind: " + s);
}

DataAssetField ParseDataAssetField(const std::string& key, const YAML::Node& val) {
    DataAssetField f;
    f.Name = key;
    if (val.IsScalar()) {
        const std::string s = val.Scalar();
        if (val.Tag() != "!" && (s == "true" || s == "false")) {
            f.Kind = DataAssetFieldKind::Bool;
            f.Value = (s == "true");
            return f;
        }
        if (val.Tag() != "!" && !s.empty()) {
            char* intEnd = nullptr;
            const long long iv = std::strtoll(s.c_str(), &intEnd, 10);
            if (intEnd && *intEnd == '\0') {
                f.Kind = DataAssetFieldKind::Int64;
                f.Value = static_cast<int64_t>(iv);
                return f;
            }
            char* dblEnd = nullptr;
            const double dv = std::strtod(s.c_str(), &dblEnd);
            if (dblEnd && *dblEnd == '\0' && std::isfinite(dv)) {
                f.Kind = DataAssetFieldKind::Double;
                f.Value = dv;
                return f;
            }
        }
        f.Kind = DataAssetFieldKind::String;
        f.Value = s;
        return f;
    }
    f.Kind = DataAssetFieldKind::RawJson;
    f.Value = YamlToJson(val);
    return f;
}

std::string EncodeDataAssetFieldValue(const DataAssetField& f) {
    switch (f.Kind) {
    case DataAssetFieldKind::Bool: return std::get<bool>(f.Value) ? "true" : "false";
    case DataAssetFieldKind::Int64: return std::to_string(std::get<int64_t>(f.Value));
    case DataAssetFieldKind::Double: return Number(std::get<double>(f.Value));
    case DataAssetFieldKind::AssetHandle: return Quote(std::to_string(std::get<uint64_t>(f.Value)));
    case DataAssetFieldKind::RawJson: return std::get<std::string>(f.Value);
    case DataAssetFieldKind::String:
    default: return Quote(std::get<std::string>(f.Value));
    }
}

} // namespace

std::string AutomationBridge::ExecuteDomainModuleToolB(
    EditorLayer& editor, const std::string& tool, const YAML::Node& args, bool& handled)
{
    handled = true;
    std::string error;

    if (tool == "navigation_configure_agent") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        Require(path.extension() == ".tcnav" && (!args["portals"] || args["portals"].IsSequence()),
            "INVALID_ARGUMENT", "Expected a .tcnav path and a portals array.");
        const auto json = Object({{"Version", "1"}, {"Portals", args["portals"] ? YamlToJson(args["portals"]) : "[]"}});
        Require(FileSystem::WriteFileAtomically(path, json, error), "WRITE_FAILED", error);
        const auto handle = AssetManager::Get().ImportAsset(path);
        Require(uint64_t(handle) != 0, "IMPORT_FAILED", "Could not import the navigation asset.");
        return Object({{"path", Quote(PathToUTF8(path))}, {"handle", Quote(std::to_string(uint64_t(handle)))}});
    }

    // ==================== AI ====================
    if (tool == "ai_bt_create" || tool == "ai_bt_edit_node" || tool == "ai_bt_inspect" || tool == "ai_blackboard_configure") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        if (tool == "ai_bt_create") {
            const auto rootNode = args["root"];
            Require(rootNode.IsMap() && rootNode["Kind"] && rootNode["Key"],
                "INVALID_ASSET", "Behavior Tree root requires Kind and Key.");
            YAML::Node doc(YAML::NodeType::Map);
            doc["Version"] = 1;
            doc["Root"] = rootNode;
            if (args["blackboard"] && args["blackboard"].IsMap()) doc["Blackboard"] = args["blackboard"];
            const std::string json = YamlToJson(doc);
            Require(FileSystem::WriteFileAtomically(path, json, error), "WRITE_FAILED", error);
            const auto handle = AssetManager::Get().ImportAsset(path);
            return Object({
                {"path", Quote(PathToUTF8(path))},
                {"handle", Quote(std::to_string(uint64_t(handle)))},
                {"node_count", Number(CountBtNodes(rootNode))}
            });
        }
        YAML::Node doc = YAML::Load(ReadAutomationText(path));
        Require(doc.IsMap(), "INVALID_ASSET", "Expected JSON object document.");
        if (tool == "ai_bt_inspect") {
            std::vector<std::string> bbKeys;
            if (doc["Blackboard"] && doc["Blackboard"].IsMap()) {
                for (const auto& kv : doc["Blackboard"]) bbKeys.push_back(Quote(kv.first.as<std::string>()));
            }
            return Object({
                {"version", Number(doc["Version"].as<int>(1))},
                {"node_count", Number(CountBtNodes(doc["Root"]))},
                {"blackboard_keys", Array(bbKeys)},
                {"document", YamlToJson(doc)}
            });
        }
        if (tool == "ai_blackboard_configure") {
            Require(args["values"].IsMap(), "INVALID_ARGUMENT", "values must be a map.");
            if (!doc["Blackboard"] || !doc["Blackboard"].IsMap()) doc["Blackboard"] = YAML::Node(YAML::NodeType::Map);
            for (const auto& kv : args["values"])
                doc["Blackboard"][kv.first.as<std::string>()] = kv.second;
            Require(FileSystem::WriteFileAtomically(path, YamlToJson(doc), error), "WRITE_FAILED", error);
            (void)AssetManager::Get().ImportAsset(path);
            return Object({{"path", Quote(PathToUTF8(path))}, {"blackboard", YamlToJson(doc["Blackboard"])}});
        }
        const std::string action = Text(args, "action");
        if (action == "replace_root") {
            Require(args["node"].IsMap() && args["node"]["Kind"] && args["node"]["Key"], "INVALID_ASSET", "Node requires Kind and Key.");
            doc["Root"] = args["node"];
        } else if (action == "append_child") {
            Require(args["node"].IsMap() && args["node"]["Kind"] && args["node"]["Key"], "INVALID_ASSET", "Node requires Kind and Key.");
            if (!doc["Root"]["Children"] || !doc["Root"]["Children"].IsSequence())
                doc["Root"]["Children"] = YAML::Node(YAML::NodeType::Sequence);
            doc["Root"]["Children"].push_back(args["node"]);
        } else if (action == "update_blackboard") {
            Require(args["blackboard"].IsMap(), "INVALID_ARGUMENT", "blackboard must be an object.");
            doc["Blackboard"] = args["blackboard"];
        } else throw Failure("INVALID_ARGUMENT", "Unknown ai_bt_edit_node action: " + action);
        Require(FileSystem::WriteFileAtomically(path, YamlToJson(doc), error), "WRITE_FAILED", error);
        (void)AssetManager::Get().ImportAsset(path);
        return Object({{"path", Quote(PathToUTF8(path))}, {"node_count", Number(CountBtNodes(doc["Root"]))}});
    }

    if (tool == "ai_debug_inspect") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        const std::string filter = OptionalText(args, "tag_filter");
        std::vector<std::string> agents;
        auto ids = editor.m_ActiveScene->GetRootEntityUUIDs();
        for (size_t i = 0; i < ids.size(); ++i) {
            auto entity = editor.m_ActiveScene->FindEntityByUUID(ids[i]);
            auto ch = editor.m_ActiveScene->GetChildrenUUIDs(entity);
            ids.insert(ids.end(), ch.begin(), ch.end());
            const std::string name = entity.GetName();
            const bool hasScripts = entity.HasComponent<CSharpScripts>() && !entity.ReadComponent<CSharpScripts>().Scripts.empty();
            if (!filter.empty() && name.find(filter) == std::string::npos) continue;
            if (filter.empty() && !hasScripts) continue;
            std::vector<std::string> scripts;
            if (hasScripts) {
                for (const auto& s : entity.ReadComponent<CSharpScripts>().Scripts)
                    scripts.push_back(Quote(s.LastKnownClassName));
            }
            const glm::vec3 pos = entity.HasComponent<Transform>() ? entity.ReadComponent<Transform>()._Translation : glm::vec3(0.0f);
            agents.push_back(Object({
                {"entity_id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
                {"name", Quote(name)},
                {"position", Value(pos)},
                {"scripts", Array(scripts)}
            }));
        }
        return Object({
            {"has_navmesh", editor.m_HasAutomationNavMesh ? "true" : "false"},
            {"agents", Array(agents)}
        });
    }

    // ==================== INPUT ====================
    if (tool == "input_asset_get" || tool == "input_action_upsert" || tool == "input_binding_upsert") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        InputActionAsset asset;
        if (std::filesystem::exists(path)) {
            Require(asset.LoadFromFile(path, &error), "READ_FAILED", error);
        } else {
            Require(tool != "input_asset_get", "READ_FAILED", "Input asset does not exist.");
            asset = InputActionAsset::CreateDefault();
        }

        if (tool == "input_action_upsert") {
            const std::string mapName = Text(args, "map");
            const std::string actName = Text(args, "action");
            auto* map = asset.FindMapByName(mapName);
            if (!map) {
                InputActionMapDef m;
                m.Name = mapName;
                m.Context = OptionalText(args, "context", "Gameplay");
                m.Priority = args["priority"] ? args["priority"].as<int>() : 0;
                asset.Maps.push_back(std::move(m));
                map = &asset.Maps.back();
            }
            auto it = std::find_if(map->Actions.begin(), map->Actions.end(), [&](const auto& a) { return a.Name == actName; });
            InputActionDef* act = (it != map->Actions.end()) ? &(*it) : nullptr;
            if (!act) {
                InputActionDef created;
                created.Name = actName;
                map->Actions.push_back(std::move(created));
                act = &map->Actions.back();
            }
            const std::string vt = OptionalText(args, "value_type", "button");
            if (vt == "button") act->Type = InputActionValueType::Button;
            else if (vt == "axis1d") act->Type = InputActionValueType::Axis1D;
            else if (vt == "axis2d") act->Type = InputActionValueType::Axis2D;
            if (args["press_point"]) act->PressPoint = args["press_point"].as<float>();
            Require(asset.SaveToFile(path, &error), "SAVE_FAILED", error);
            (void)AssetManager::Get().ImportAsset(path);
        } else if (tool == "input_binding_upsert") {
            auto* map = asset.FindMapByName(Text(args, "map"));
            Require(map != nullptr, "TARGET_NOT_FOUND", "Action map not found.");
            const std::string actName = Text(args, "action");
            auto it = std::find_if(map->Actions.begin(), map->Actions.end(), [&](const auto& a) { return a.Name == actName; });
            Require(it != map->Actions.end(), "TARGET_NOT_FOUND", "Action not found.");
            InputBindingDef b;
            const std::string kind = Text(args, "kind");
            if (kind == "key") { b.Kind = InputBindingKind::Key; b.DeviceScheme = InputDeviceScheme::KeyboardMouse; }
            else if (kind == "mouse_button") { b.Kind = InputBindingKind::MouseButton; b.DeviceScheme = InputDeviceScheme::KeyboardMouse; }
            else if (kind == "gamepad_button") { b.Kind = InputBindingKind::GamepadButton; b.DeviceScheme = InputDeviceScheme::Gamepad; }
            else if (kind == "gamepad_axis") { b.Kind = InputBindingKind::GamepadAxis; b.DeviceScheme = InputDeviceScheme::Gamepad; }
            else if (kind == "gamepad_stick2d") { b.Kind = InputBindingKind::GamepadStick2D; b.DeviceScheme = InputDeviceScheme::Gamepad; }
            else if (kind == "composite2d") { b.Kind = InputBindingKind::Composite2D; b.DeviceScheme = InputDeviceScheme::KeyboardMouse; }
            else throw Failure("INVALID_ARGUMENT", "Unknown binding kind: " + kind);
            if (args["code"]) b.Code = args["code"].as<uint32_t>();
            if (args["up"]) b.CompositeUp = args["up"].as<uint32_t>();
            if (args["down"]) b.CompositeDown = args["down"].as<uint32_t>();
            if (args["left"]) b.CompositeLeft = args["left"].as<uint32_t>();
            if (args["right"]) b.CompositeRight = args["right"].as<uint32_t>();
            if (args["scale"]) b.Scale = args["scale"].as<float>();
            if (args["dead_zone"]) b.DeadZone = args["dead_zone"].as<float>();
            const std::string inter = OptionalText(args, "interaction", "press");
            if (inter == "tap") b.Interaction = InputInteractionKind::Tap;
            else if (inter == "hold") b.Interaction = InputInteractionKind::Hold;
            else if (inter == "double_tap") b.Interaction = InputInteractionKind::DoubleTap;
            if (args["replace_existing"] && args["replace_existing"].as<bool>()) it->Bindings.clear();
            it->Bindings.push_back(b);
            Require(asset.SaveToFile(path, &error), "SAVE_FAILED", error);
            (void)AssetManager::Get().ImportAsset(path);
        }

        std::vector<std::string> mapsJson;
        for (const auto& m : asset.Maps) {
            std::vector<std::string> actsJson;
            for (const auto& a : m.Actions) {
                actsJson.push_back(Object({
                    {"id", Quote(std::to_string(uint64_t(a.Id)))},
                    {"name", Quote(a.Name)},
                    {"type", Number(static_cast<int>(a.Type))},
                    {"binding_count", Number(a.Bindings.size())}
                }));
            }
            mapsJson.push_back(Object({
                {"id", Quote(std::to_string(uint64_t(m.Id)))},
                {"name", Quote(m.Name)},
                {"context", Quote(m.Context)},
                {"actions", Array(actsJson)}
            }));
        }
        return Object({{"name", Quote(asset.Name)}, {"maps", Array(mapsJson)}});
    }

    // ==================== 3D PHYSICS ====================
    if (tool == "physics3d_get_settings") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        const auto& s = editor.m_ActiveScene->GetPhysics3DSettings();
        return Object({
            {"gravity", Value(s.Gravity)},
            {"fixed_timestep", Number(s.FixedTimestep)},
            {"collision_steps", Number(s.CollisionSteps)}
        });
    }

    if (tool == "physics3d_debug_info") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        auto* world = editor.m_ActiveScene->GetPhysics3DWorld();
        if (!world) {
            return Object({{"active", "false"}, {"pending_dirty", editor.m_ActiveScene->HasPendingPhysics3DDirty() ? "true" : "false"}});
        }
        const auto& stats = world->GetStats();
        const auto& cap = world->GetCapacity();
        return Object({
            {"active", "true"},
            {"bodies_created", Quote(std::to_string(stats.BodiesCreated))},
            {"bodies_destroyed", Quote(std::to_string(stats.BodiesDestroyed))},
            {"max_bodies", Number(cap.MaxBodies)},
            {"last_step_ms", Number(stats.LastStepMs)},
            {"pending_dirty", editor.m_ActiveScene->HasPendingPhysics3DDirty() ? "true" : "false"}
        });
    }

    if (tool == "physics3d_raycast" || tool == "physics3d_overlap" || tool == "physics3d_sweep") {
        Require(editor.IsSceneRunning() && editor.m_ActiveScene, "INVALID_STATE", "Start Play first.");
        auto* world = editor.m_ActiveScene->GetPhysics3DWorld();
        Require(world != nullptr, "NOT_READY", "No active 3D physics world.");
        const uint16_t mask = args["layer_mask"] ? static_cast<uint16_t>(args["layer_mask"].as<uint32_t>()) : 0xFFFFu;
        const bool triggers = args["include_triggers"] ? args["include_triggers"].as<bool>() : false;

        if (tool == "physics3d_raycast") {
            const glm::vec3 origin = Vector3Argument(args["origin"]);
            const glm::vec3 dir = Vector3Argument(args["direction"]);
            const float dist = args["distance"].as<float>();
            Require(glm::length(dir) > 1e-6f && dist > 0.0f && dist <= 1e6f, "INVALID_ARGUMENT", "Invalid raycast direction/distance.");
            if (args["all"] && args["all"].as<bool>()) {
                const auto hits = world->RaycastAll(origin, glm::normalize(dir), dist, mask, triggers);
                std::vector<std::string> out;
                for (const auto& h : hits) {
                    out.push_back(Object({
                        {"entity_id", Quote(std::to_string(uint64_t(h.Entity)))},
                        {"point", Value(h.Point)}, {"normal", Value(h.Normal)}, {"distance", Number(h.Distance)}
                    }));
                }
                return Object({{"hits", Array(out)}, {"count", Number(out.size())}});
            }
            const auto hit = world->Raycast(origin, glm::normalize(dir), dist, mask, triggers);
            return hit ? Object({
                {"hit", "true"}, {"entity_id", Quote(std::to_string(uint64_t(hit->Entity)))},
                {"point", Value(hit->Point)}, {"normal", Value(hit->Normal)}, {"distance", Number(hit->Distance)}
            }) : Object({{"hit", "false"}});
        }
        if (tool == "physics3d_overlap") {
            const std::string shape = Text(args, "shape");
            const glm::vec3 center = Vector3Argument(args["center"]);
            std::vector<PhysicsQueryHit3D> hits;
            if (shape == "sphere") hits = world->OverlapSphere(center, args["radius"] ? args["radius"].as<float>() : 1.0f, mask, triggers);
            else if (shape == "box") hits = world->OverlapBox(center, args["half_extents"] ? Vector3Argument(args["half_extents"]) : glm::vec3(0.5f), glm::vec3(0.0f), mask, triggers);
            else throw Failure("INVALID_ARGUMENT", "shape must be sphere or box.");
            std::vector<std::string> out;
            for (const auto& h : hits) out.push_back(Quote(std::to_string(uint64_t(h.Entity))));
            return Object({{"entities", Array(out)}, {"count", Number(out.size())}});
        }
        const std::string shape = Text(args, "shape");
        const glm::vec3 origin = Vector3Argument(args["origin"]);
        const glm::vec3 dir = glm::normalize(Vector3Argument(args["direction"]));
        const float dist = args["distance"].as<float>();
        std::optional<RaycastHit3D> hit;
        if (shape == "sphere") hit = world->SphereCast(origin, args["radius"] ? args["radius"].as<float>() : 0.5f, dir, dist, mask, triggers);
        else if (shape == "box") hit = world->BoxCast(origin, args["half_extents"] ? Vector3Argument(args["half_extents"]) : glm::vec3(0.5f), glm::vec3(0.0f), dir, dist, mask, triggers);
        else throw Failure("INVALID_ARGUMENT", "shape must be sphere or box.");
        return hit ? Object({
            {"hit", "true"}, {"entity_id", Quote(std::to_string(uint64_t(hit->Entity)))},
            {"point", Value(hit->Point)}, {"normal", Value(hit->Normal)}, {"distance", Number(hit->Distance)}
        }) : Object({{"hit", "false"}});
    }

    // ==================== VFX ====================
    if (tool == "vfx_graph_get" || tool == "vfx_graph_edit" || tool == "vfx_graph_compile") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        VfxGraph graph;
        if (std::filesystem::exists(path)) {
            Require(graph.Parse(ReadAutomationText(path), error), "INVALID_ASSET", error);
        } else {
            Require(tool == "vfx_graph_edit", "READ_FAILED", "VFX graph asset does not exist.");
            graph.Expand();
        }
        if (tool == "vfx_graph_edit") {
            if (args["count"]) graph.Count = args["count"].as<uint32_t>();
            if (args["lifetime"]) graph.Lifetime = args["lifetime"].as<float>();
            if (args["speed"]) graph.Speed = args["speed"].as<float>();
            if (args["lift"]) graph.Lift = args["lift"].as<float>();
            if (args["gravity"]) graph.Gravity = args["gravity"].as<float>();
            if (args["drag"]) graph.Drag = args["drag"].as<float>();
            if (args["size"]) graph.Size = args["size"].as<float>();
            if (args["end_size"]) graph.EndSize = args["end_size"].as<float>();
            if (args["color"]) graph.Color = Vector4Argument(args["color"]);
            if (args["end_color"]) graph.EndColor = Vector4Argument(args["end_color"]);
            if (args["sphere"]) graph.Sphere = args["sphere"].as<bool>();
            if (args["stretched"]) graph.Stretched = args["stretched"].as<bool>();
            if (args["additive"]) graph.Additive = args["additive"].as<bool>();
            if (args["nodes"] && args["nodes"].IsSequence()) {
                graph.Nodes.clear();
                for (const auto& n : args["nodes"]) {
                    VfxNode node;
                    node.Id = n["id"].as<uint32_t>();
                    node.Op = Text(n, "op");
                    node.Value = n["value"] ? n["value"].as<float>() : 1.0f;
                    if (n["links"] && n["links"].IsSequence()) {
                        for (const auto& l : n["links"]) node.Links.push_back(l.as<uint32_t>());
                    }
                    graph.Nodes.push_back(std::move(node));
                }
            } else if (graph.Nodes.empty()) {
                graph.Expand();
            }
            std::vector<VfxGraph> programs;
            Require(graph.Compile(programs, error), "COMPILE_FAILED", error);
            Require(FileSystem::WriteFileAtomically(path, graph.Serialize(), error), "WRITE_FAILED", error);
            const auto handle = AssetManager::Get().ImportAsset(path);
            return Object({
                {"path", Quote(PathToUTF8(path))},
                {"handle", Quote(std::to_string(uint64_t(handle)))},
                {"program_count", Number(programs.size())},
                {"node_count", Number(graph.Nodes.size())}
            });
        }
        if (tool == "vfx_graph_compile") {
            std::vector<VfxGraph> programs;
            const bool ok = graph.Compile(programs, error);
            return Object({
                {"succeeded", ok ? "true" : "false"},
                {"program_count", Number(programs.size())},
                {"duration", Number(graph.Duration())},
                {"error", Quote(error)}
            });
        }
        std::vector<std::string> nodes;
        for (const auto& n : graph.Nodes) {
            std::vector<std::string> links;
            for (auto l : n.Links) links.push_back(Number(l));
            nodes.push_back(Object({{"id", Number(n.Id)}, {"op", Quote(n.Op)}, {"value", Number(n.Value)}, {"links", Array(links)}}));
        }
        return Object({
            {"count", Number(graph.Count)}, {"lifetime", Number(graph.Lifetime)},
            {"speed", Number(graph.Speed)}, {"gravity", Number(graph.Gravity)},
            {"size", Number(graph.Size)}, {"end_size", Number(graph.EndSize)},
            {"color", Value(graph.Color)}, {"end_color", Value(graph.EndColor)},
            {"nodes", Array(nodes)}
        });
    }

    // ==================== SHADER GRAPH ====================
    if (tool == "shader_graph_create" || tool == "shader_graph_get" || tool == "shader_graph_edit"
        || tool == "shader_graph_compile" || tool == "shader_graph_export_material")
    {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        ShaderGraphAsset graph;
        if (tool == "shader_graph_create") {
            graph = ShaderGraphAsset::CreateDefaultPbr();
            if (args["name"]) graph.Name = Text(args, "name");
            if (args["is_pbr"]) graph.IsPbr = args["is_pbr"].as<bool>();
            Require(FileSystem::WriteFileAtomically(path, graph.SerializeToYaml(), error), "WRITE_FAILED", error);
            const auto handle = AssetManager::Get().ImportAsset(path);
            return Object({
                {"path", Quote(PathToUTF8(path))},
                {"handle", Quote(std::to_string(uint64_t(handle)))},
                {"node_count", Number(graph.Nodes.size())},
                {"link_count", Number(graph.Links.size())}
            });
        }
        Require(graph.DeserializeFromYaml(ReadAutomationText(path), &error), "INVALID_ASSET", error);
        if (tool == "shader_graph_edit") {
            if (args["remove_node_id"]) {
                const uint32_t rid = args["remove_node_id"].as<uint32_t>();
                std::erase_if(graph.Nodes, [&](const auto& n) { return n.Id == rid; });
                std::erase_if(graph.Links, [&](const auto& l) { return l.FromNode == rid || l.ToNode == rid; });
            }
            if (args["add_node"] && args["add_node"].IsMap()) {
                const auto n = args["add_node"];
                uint32_t nextId = 1;
                for (const auto& ex : graph.Nodes) nextId = std::max(nextId, ex.Id + 1);
                ShaderGraphNode node;
                node.Id = n["id"] ? n["id"].as<uint32_t>() : nextId;
                node.Kind = ParseShaderNodeKind(Text(n, "kind"));
                node.Name = OptionalText(n, "name", ShaderNodeKindToString(node.Kind));
                if (n["value"]) node.ConstValue = Vector4Argument(n["value"]);
                if (n["parameter_name"]) node.ParameterName = Text(n, "parameter_name");
                if (n["texture_slot"]) node.TextureBindingSlot = n["texture_slot"].as<uint32_t>();
                graph.Nodes.push_back(std::move(node));
            }
            if (args["remove_link"] && args["remove_link"].IsMap()) {
                const auto l = args["remove_link"];
                const uint32_t tn = l["to_node"].as<uint32_t>(), tp = l["to_port"].as<uint32_t>();
                std::erase_if(graph.Links, [&](const auto& e) { return e.ToNode == tn && e.ToPort == tp; });
            }
            if (args["add_link"] && args["add_link"].IsMap()) {
                const auto l = args["add_link"];
                ShaderGraphLink link{
                    l["from_node"].as<uint32_t>(), l["from_port"] ? l["from_port"].as<uint32_t>() : 0u,
                    l["to_node"].as<uint32_t>(), l["to_port"] ? l["to_port"].as<uint32_t>() : 0u
                };
                std::erase_if(graph.Links, [&](const auto& e) { return e.ToNode == link.ToNode && e.ToPort == link.ToPort; });
                graph.Links.push_back(link);
            }
            Require(FileSystem::WriteFileAtomically(path, graph.SerializeToYaml(), error), "WRITE_FAILED", error);
            (void)AssetManager::Get().ImportAsset(path);
        }
        if (tool == "shader_graph_compile") {
            const auto res = ShaderGraphCompiler::Compile(graph);
            std::vector<std::string> refl;
            for (const auto& r : res.Reflection) {
                refl.push_back(Object({{"name", Quote(r.Name)}, {"binding", Number(r.Binding)}, {"type", Number(static_cast<int>(r.Type))}}));
            }
            return Object({
                {"succeeded", res.Succeeded ? "true" : "false"},
                {"error_node_id", Number(res.ErrorNodeId)},
                {"error", Quote(res.Error)},
                {"sampler_count", Number(res.SamplerCount)},
                {"reflection", Array(refl)}
            });
        }
        if (tool == "shader_graph_export_material") {
            const auto matPath = AssetPath(editor.m_CurrentProject, Text(args, "material_path"));
            const auto exp = ShaderGraphCompiler::ExportMaterialAssets(graph, matPath.parent_path(), true);
            Require(exp.Succeeded, "COMPILE_FAILED", exp.Error);
            return Object({
                {"shader_path", Quote(PathToUTF8(exp.ShaderPath))},
                {"material_path", Quote(PathToUTF8(exp.MaterialPath))},
                {"shader_handle", Quote(std::to_string(uint64_t(exp.ShaderHandle)))},
                {"material_handle", Quote(std::to_string(uint64_t(exp.MaterialHandle)))}
            });
        }
        std::vector<std::string> nodes, links;
        for (const auto& n : graph.Nodes) {
            nodes.push_back(Object({
                {"id", Number(n.Id)}, {"kind", Quote(ShaderNodeKindToString(n.Kind))},
                {"name", Quote(n.Name)}, {"value", Value(n.ConstValue)}
            }));
        }
        for (const auto& l : graph.Links) {
            links.push_back(Object({
                {"from_node", Number(l.FromNode)}, {"from_port", Number(l.FromPort)},
                {"to_node", Number(l.ToNode)}, {"to_port", Number(l.ToPort)}
            }));
        }
        return Object({{"name", Quote(graph.Name)}, {"is_pbr", graph.IsPbr ? "true" : "false"}, {"nodes", Array(nodes)}, {"links", Array(links)}});
    }

    // ==================== AUDIO ====================
    if (tool == "audio_get_status") {
        auto& audio = AudioEngine::Get();
        const auto snap = audio.GetMixerSnapshot();
        return Object({
            {"initialized", audio.IsInitialized() ? "true" : "false"},
            {"hardware_available", audio.IsHardwareAvailable() ? "true" : "false"},
            {"backend", Quote(audio.GetBackendName())},
            {"supports_streaming", audio.SupportsStreaming() ? "true" : "false"},
            {"one_shot_voices", Number(audio.GetOneShotVoiceCount())},
            {"preview_voices", Number(editor.m_AutomationAudioVoices.size())},
            {"mixer", Object({
                {"master", Object({{"volume", Number(snap.Volumes[0])}, {"muted", snap.Muted[0] ? "true" : "false"}, {"solo", snap.Solo[0] ? "true" : "false"}})},
                {"music", Object({{"volume", Number(snap.Volumes[1])}, {"muted", snap.Muted[1] ? "true" : "false"}, {"solo", snap.Solo[1] ? "true" : "false"}})},
                {"sfx", Object({{"volume", Number(snap.Volumes[2])}, {"muted", snap.Muted[2] ? "true" : "false"}, {"solo", snap.Solo[2] ? "true" : "false"}})}
            })}
        });
    }

    if (tool == "audio_set_mixer") {
        auto& audio = AudioEngine::Get();
        const std::string grp = Text(args, "group");
        AudioMixerGroup g = AudioMixerGroup::Master;
        if (grp == "music") g = AudioMixerGroup::Music;
        else if (grp == "sfx") g = AudioMixerGroup::SFX;
        else if (grp != "master") throw Failure("INVALID_ARGUMENT", "group must be master, music or sfx.");
        if (args["volume"]) Require(audio.SetMixerVolume(g, args["volume"].as<float>()), "INVALID_ARGUMENT", "Invalid volume.");
        if (args["muted"]) Require(audio.SetMixerMuted(g, args["muted"].as<bool>()), "INVALID_ARGUMENT", "Failed to set mute.");
        if (args["solo"]) Require(audio.SetMixerSolo(g, args["solo"].as<bool>()), "INVALID_ARGUMENT", "Failed to set solo.");
        return Object({{"group", Quote(grp)}, {"volume", Number(audio.GetMixerVolume(g))}});
    }

    if (tool == "audio_sound_graph_create" || tool == "audio_sound_graph_edit") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        SoundGraphAsset graph;
        if (tool == "audio_sound_graph_create") {
            const AssetHandle clip(Id(args, "clip_handle"));
            graph = SoundGraphAsset::CreateFootstepTemplate(clip, clip, clip, clip);
            if (args["event_name"]) graph.EventName = Text(args, "event_name");
            if (args["bus_name"]) {
                for (auto& n : graph.Nodes) if (n.Kind == SoundGraphNodeKind::Output) n.BusName = Text(args, "bus_name");
            }
        } else {
            Require(SoundGraphAsset::Decode(ReadAutomationText(path), graph, error), "INVALID_ASSET", error);
            if (args["event_name"]) graph.EventName = Text(args, "event_name");
            if (args["add_node"]) {
                const auto n = args["add_node"];
                SoundGraphNode node;
                node.Id = n["id"] ? Id(n, "id") : graph.AllocateNextNodeId();
                Require(SoundGraphNodeKindFromString(Text(n, "kind"), node.Kind),
                    "INVALID_ARGUMENT", "Unknown sound graph node kind.");
                node.Name = OptionalText(n, "name", SoundGraphNodeKindToString(node.Kind));
                if (n["clip_handle"]) node.ClipHandle = AssetHandle(Id(n, "clip_handle"));
                if (n["gain"]) node.Gain = n["gain"].as<float>();
                if (n["pitch"]) node.Pitch = n["pitch"].as<float>();
                if (n["parameter_name"]) node.ParameterName = Text(n, "parameter_name");
                graph.Nodes.push_back(std::move(node));
            }
            if (args["add_edge"]) {
                const auto e = args["add_edge"];
                SoundGraphEdge edge;
                edge.Id = graph.AllocateNextEdgeId();
                edge.FromNode = Id(e, "from_node");
                edge.FromPort = Text(e, "from_port");
                edge.ToNode = Id(e, "to_node");
                edge.ToPort = Text(e, "to_port");
                Require(SoundGraphWireKindFromString(Text(e, "kind"), edge.Kind),
                    "INVALID_ARGUMENT", "Unknown sound graph wire kind.");
                graph.Edges.push_back(std::move(edge));
            }
            if (args["max_polyphony"]) graph.MaxPolyphony = args["max_polyphony"].as<uint32_t>();
        }
        std::string encoded;
        Require(graph.Validate(error) && graph.Encode(encoded, error), "INVALID_ASSET", error);
        Require(FileSystem::WriteFileAtomically(path, encoded, error), "WRITE_FAILED", error);
        const auto handle = AssetManager::Get().ImportAsset(path);
        return Object({
            {"path", Quote(PathToUTF8(path))},
            {"handle", Quote(std::to_string(uint64_t(handle)))},
            {"event_name", Quote(graph.EventName)},
            {"node_count", Number(graph.Nodes.size())},
            {"edge_count", Number(graph.Edges.size())}
        });
    }

    if (tool == "audio_preview_play") {
        auto& audio = AudioEngine::Get();
        Require(audio.IsInitialized() || audio.Initialize(), "NOT_READY", "Could not initialize audio preview.");
        AudioVoiceSettings settings;
        settings.Volume = args["volume"] ? args["volume"].as<float>() : 1.0f;
        settings.Pitch = args["pitch"] ? args["pitch"].as<float>() : 1.0f;
        settings.Loop = args["loop"] ? args["loop"].as<bool>() : false;
        const auto voice = audio.CreateVoice(AssetHandle(Id(args, "clip_handle")), AudioMixerGroup::SFX, settings, error);
        Require(voice != 0, "AUDIO_FAILED", error);
        if (!audio.Play(voice)) {
            audio.DestroyVoice(voice);
            throw Failure("AUDIO_FAILED", "Could not start preview voice.");
        }
        editor.m_AutomationAudioVoices.push_back(voice);
        return Object({{"voice_id", Quote(std::to_string(uint64_t(voice)))}});
    }

    if (tool == "audio_preview_stop") {
        auto& audio = AudioEngine::Get();
        if (args["voice_id"] && !args["voice_id"].IsNull()) {
            const AudioVoiceHandle v = static_cast<AudioVoiceHandle>(Id(args, "voice_id"));
            Require(std::find(editor.m_AutomationAudioVoices.begin(), editor.m_AutomationAudioVoices.end(), v)
                != editor.m_AutomationAudioVoices.end(), "TARGET_NOT_FOUND", "Unknown automation preview voice.");
            audio.Stop(v);
            audio.DestroyVoice(v);
            std::erase(editor.m_AutomationAudioVoices, v);
            return Object({{"stopped", "1"}});
        }
        const size_t count = editor.m_AutomationAudioVoices.size();
        for (auto v : editor.m_AutomationAudioVoices) { audio.Stop(v); audio.DestroyVoice(v); }
        editor.m_AutomationAudioVoices.clear();
        return Object({{"stopped", Number(count)}});
    }

    // ==================== RENDERING ====================
    if (tool == "rendering_get_settings") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        size_t lights = 0, probes = 0, envs = 0;
        std::string envJson = "null";
        auto ids = editor.m_ActiveScene->GetRootEntityUUIDs();
        for (size_t i = 0; i < ids.size(); ++i) {
            auto e = editor.m_ActiveScene->FindEntityByUUID(ids[i]);
            auto ch = editor.m_ActiveScene->GetChildrenUUIDs(e);
            ids.insert(ids.end(), ch.begin(), ch.end());
            if (e.HasComponent<Light3D>()) ++lights;
            if (e.HasComponent<ReflectionProbeComponent>()) ++probes;
            if (e.HasComponent<Environment3D>()) {
                ++envs;
                const auto& env = e.ReadComponent<Environment3D>();
                envJson = Object({
                    {"entity_id", Quote(std::to_string(uint64_t(e.GetUUID())))},
                    {"sky_color", Value(env.SkyColor)}, {"exposure", Number(env.Exposure)},
                    {"bloom_strength", Number(env.BloomStrength)}, {"ao_strength", Number(env.AOStrength)},
                    {"fog_enabled", env.FogEnabled ? "true" : "false"}, {"aa_mode", Number(env.AntiAliasingMode)},
                    {"realtime_gi", env.RealtimeGIEnabled ? "true" : "false"}
                });
            }
        }
        return Object({
            {"lights_3d", Number(lights)}, {"reflection_probes", Number(probes)},
            {"environments", Number(envs)}, {"environment", envJson},
            {"lightmap_job_running", editor.m_AsyncLightmapJob.IsRunning() ? "true" : "false"}
        });
    }

    if (tool == "rendering_bake_lightmap") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        Require(editor.m_SceneState == EditorLayer::SceneState::Edit && !editor.m_AutomationTransaction.Active,
            "EDIT_MODE_REQUIRED", "Finish the current transaction and stop Play before baking.");
        auto settings = editor.m_LightmapBakeSettings;
        if (args["resolution"]) settings.AtlasResolution = args["resolution"].as<uint32_t>();
        if (args["bounces"]) settings.Bounces = args["bounces"].as<uint32_t>();
        if (args["samples"]) settings.SamplesPerTexel = args["samples"].as<uint32_t>();
        Require(settings.AtlasResolution >= 32 && settings.AtlasResolution <= 2048 && settings.Bounces <= 4
            && settings.SamplesPerTexel >= 1 && settings.SamplesPerTexel <= 256,
            "INVALID_ARGUMENT", "Invalid lightmap resolution, bounce count or sample count.");
        const bool gpu = args["use_gpu"] ? args["use_gpu"].as<bool>() : editor.m_LightmapUseGpu;
        for (const auto& job : editor.m_AutomationJobs.List("running"))
            Require(job.Type != "lightmap_bake", "EDITOR_BUSY", "Wait for the active lightmap bake.");
        const auto epoch = editor.m_AutomationSceneEpoch;
        const auto state = editor.m_SceneHistory.GetCurrentStateId();
        const auto* source = editor.m_ActiveScene.get();
        auto bake = std::make_shared<AsyncLightmapBakeJob>();
        Require(bake->Start(*editor.m_ActiveScene, epoch, settings, gpu, false),
            "BAKE_FAILED", "Could not start a lightmap bake.");
        const auto jobId = editor.m_AutomationJobs.RegisterPolledJob("lightmap_bake", "Bake Lightmaps",
            [&editor, bake, source, state](AutomationJobContext& ctx, std::string& result, std::string& err) {
                LightmapBakeResult baked;
                bool matched = false;
                GpuBakeDiagnostics diag;
                if (!bake->PollCompleted(editor.m_AutomationSceneEpoch, baked, matched, &diag)) {
                    ctx.SetProgress(bake->GetProgress(), bake->GetStage());
                    return false;
                }
                if (!matched || editor.m_ActiveScene.get() != source || editor.m_SceneHistory.GetCurrentStateId() != state
                    || editor.m_SceneState != EditorLayer::SceneState::Edit || editor.m_AutomationTransaction.Active) {
                    err = "Scene changed during lightmap bake. Result discarded.";
                } else if (!baked.Succeeded || baked.Canceled) {
                    err = baked.Error.empty() ? "Lightmap bake did not complete." : baked.Error;
                } else {
                    const auto applied = LightmapBaker::ApplyBakeResultToScene(*editor.m_ActiveScene, baked);
                    result = Object({{"atlas_resolution", Number(baked.Settings.AtlasResolution)},
                        {"pages", Number(baked.Pages.size())}, {"applied", Number(applied)},
                        {"samples", Number(baked.Settings.SamplesPerTexel)}, {"bounces", Number(baked.Settings.Bounces)}});
                    if (applied > 0) editor.CommitImmediateSceneTransaction("Bake Lightmaps");
                    editor.m_LastGpuBakeDiag = std::move(diag);
                    editor.m_LastLightmapBake = std::move(baked);
                    ctx.Log("Applied lightmap bake to the active scene.");
                }
                return true;
            }, [bake] { bake->RequestCancel(); });
        return Object({{"job_id", Quote(jobId)}, {"atlas_resolution", Number(settings.AtlasResolution)}});
    }

    // ==================== UI ====================
    if (tool == "ui_inspect_layout") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        const uint32_t width = args["width"] ? args["width"].as<uint32_t>() : 1280u;
        const uint32_t height = args["height"] ? args["height"].as<uint32_t>() : 720u;
        const auto layout = RuntimeUISystem::BuildLayout(*editor.m_ActiveScene, width, height);
        std::vector<std::string> elements;
        for (const auto& [id, rect] : layout.Rectangles) {
            const auto entity = editor.m_ActiveScene->FindEntityByUUID(id);
            elements.push_back(Object({
                {"entity_id", Quote(std::to_string(uint64_t(id)))},
                {"name", Quote(entity ? entity.GetName() : "")},
                {"rect", Value(glm::vec4(rect.X, rect.Y, rect.Width, rect.Height))},
                {"text", Quote(entity ? RuntimeUISystem::ResolveText(*editor.m_ActiveScene, entity) : "")}
            }));
        }
        return Object({{"width", Number(width)}, {"height", Number(height)}, {"elements", Array(elements)}});
    }

    // ==================== DATA ASSETS ====================
    if (tool == "data_asset_list_types") {
        Require(bool(editor.m_CurrentProject), "PROJECT_REQUIRED", "Open a project first.");
        std::set<std::string> types;
        std::vector<std::string> assets;
        for (const auto& [handle, meta] : AssetManager::Get().GetRegistry().GetAssets()) {
            if (meta.IsMissing || meta.FilePath.extension() != ".tcdata") continue;
            ScriptableObjectDraft draft;
            std::string err;
            if (draft.LoadFromFile(meta.FilePath, err)) {
                if (!draft.TypeName.empty()) types.insert(draft.TypeName);
                assets.push_back(Object({
                    {"handle", Quote(std::to_string(uint64_t(handle)))},
                    {"path", Quote(PathToUTF8(meta.FilePath))},
                    {"type_name", Quote(draft.TypeName)},
                    {"name", Quote(draft.Name)}
                }));
            }
        }
        std::vector<std::string> typeList;
        for (const auto& t : types) typeList.push_back(Quote(t));
        return Object({{"types", Array(typeList)}, {"assets", Array(assets)}});
    }

    if (tool == "data_asset_create") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        const std::string typeName = Text(args, "type_name");
        const std::string displayName = OptionalText(args, "name", PathToUTF8(path.stem()));
        std::vector<DataAssetField> fields;
        if (args["fields"] && args["fields"].IsMap()) {
            for (const auto& kv : args["fields"])
                fields.push_back(ParseDataAssetField(kv.first.as<std::string>(), kv.second));
        }
        Require(ScriptableObjectDraft::CreateNewFile(path, typeName, displayName, fields, error), "WRITE_FAILED", error);
        const auto handle = AssetManager::Get().ImportAsset(path);
        return Object({
            {"path", Quote(PathToUTF8(path))},
            {"handle", Quote(std::to_string(uint64_t(handle)))},
            {"type_name", Quote(typeName)},
            {"field_count", Number(fields.size())}
        });
    }

    if (tool == "data_asset_get" || tool == "data_asset_set_fields" || tool == "data_asset_get_references") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        ScriptableObjectDraft draft;
        Require(draft.LoadFromFile(path, error), "READ_FAILED", error);
        if (tool == "data_asset_get_references") {
            std::vector<std::string> refs;
            for (auto h : draft.ExtractAssetReferences()) refs.push_back(Quote(std::to_string(uint64_t(h))));
            return Object({{"path", Quote(PathToUTF8(path))}, {"references", Array(refs)}});
        }
        if (tool == "data_asset_set_fields") {
            if (args["name"]) draft.Name = Text(args, "name");
            Require(args["fields"].IsMap(), "INVALID_ARGUMENT", "fields must be a JSON object.");
            for (const auto& kv : args["fields"]) {
                const std::string key = kv.first.as<std::string>();
                const auto parsed = ParseDataAssetField(key, kv.second);
                auto it = std::find_if(draft.Fields.begin(), draft.Fields.end(), [&](const auto& f) { return f.Name == key; });
                if (it != draft.Fields.end()) *it = parsed;
                else draft.Fields.push_back(parsed);
            }
            draft.Dirty = true;
            Require(draft.ApplyToFile(error, true), "WRITE_FAILED", error);
            (void)AssetManager::Get().ImportAsset(path);
        }
        std::string fieldsJson = "{";
        for (const auto& f : draft.Fields) {
            if (fieldsJson.size() > 1) fieldsJson += ',';
            fieldsJson += Quote(f.Name) + ':' + EncodeDataAssetFieldValue(f);
        }
        fieldsJson += '}';
        return Object({
            {"path", Quote(PathToUTF8(path))},
            {"type_name", Quote(draft.TypeName)},
            {"name", Quote(draft.Name)},
            {"fields", fieldsJson}
        });
    }

    handled = false;
    return "{}";
}

} // namespace TomCat
