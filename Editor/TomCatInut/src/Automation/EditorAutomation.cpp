#include "../EditorLayer.h"
#include "AutomationAssets.h"
#include "AutomationContext.h"
#include "AutomationJson.h"
#include "AutomationRegistry.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Audio/AudioEngine.h"
#include "TomCat/Core/Version.h"
#include "TomCat/Debug/FrameProfiler.h"
#include "TomCat/Editor/ProjectManager.h"
#include "TomCat/Gameplay/Navigation.h"
#include "TomCat/Gameplay/VfxGraph.h"
#include "TomCat/Module/ModuleSystem.h"
#include "TomCat/RHI/RenderDevice.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Save/SaveDataStore.h"
#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/SceneCommandBuffer.h"
#include "TomCat/Scene/SceneInstanceManager.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"
#include "TomCat/Scene/Serialization/PrefabLink.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"
#include "TomCat/Scene/SplinePath.h"
#include "TomCat/Scene/SpriteAnimation.h"
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include "TomCat/Scripting/ActionBridge.h"
#include "TomCat/Scripting/ScriptEngine.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <set>
#include <unordered_map>

namespace TomCat {
namespace {
    using namespace AutomationDetail;
    using namespace AutomationJson;

    std::string SubAssetsJson(AssetHandle handle) {
        std::vector<std::string> children;
        if (const auto* meta = AssetManager::Get().GetRegistry().GetMetadata(handle)) {
            for (const auto& sub : meta->SubAssets)
                children.push_back(Object({{"handle", Quote(std::to_string(uint64_t(sub.Handle)))},
                    {"type", Quote(AssetTypeToString(sub.Type))}, {"name", Quote(sub.Name)}}));
        }
        return Array(children);
    }

    std::string LowerStr(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }

    std::string DescribeComponentSchema(const ComponentDescriptor& descriptor) {
        const bool supported = static_cast<uint64_t>(descriptor.ProviderId) == 0;
        std::vector<std::string> properties;
        for (const auto& property : descriptor.Properties) {
            std::vector<std::string> assetTypes;
            if (property.AssetReference)
                for (auto type : property.AssetReference->AcceptedTypes) assetTypes.push_back(Quote(AssetTypeToString(type)));
            properties.push_back(Object({
                {"asset_types", Array(assetTypes)},
                {"allow_subassets", property.AssetReference && property.AssetReference->AllowSubAssets ? "true" : "false"},
                {"entity_reference", property.EntityReference ? "true" : "false"},
                {"id", Quote(std::to_string(static_cast<uint64_t>(property.PropertyId)))},
                {"name", Quote(property.StableName)},
                {"display_name", Quote(property.DisplayName)},
                {"kind", Quote(Kind(property.Kind))},
                {"writable", supported && property.Set ? "true" : "false"}
            }));
        }
        return Object({
            {"schema_version", Number(descriptor.SchemaVersion)},
            {"id", Quote(std::to_string(static_cast<uint64_t>(descriptor.TypeId)))},
            {"name", Quote(descriptor.StableName)},
            {"display_name", Quote(descriptor.DisplayName)},
            {"addable", supported && descriptor.AddableInInspector ? "true" : "false"},
            {"removable", supported && descriptor.Removable ? "true" : "false"},
            {"properties", Array(properties)}
        });
    }

    std::string JobSnapshotToJson(const AutomationJobSnapshot& snap) {
        return Object({
            {"job_id", Quote(snap.Id)},
            {"type", Quote(snap.Type)},
            {"label", Quote(snap.Label)},
            {"status", Quote(AutomationJobStatusToString(snap.Status))},
            {"progress", Number(snap.Progress)},
            {"stage", Quote(snap.Stage)},
            {"elapsed_seconds", Number(snap.ElapsedSeconds)},
            {"log_count", Number(snap.LogCount)},
            {"error_code", snap.ErrorCode.empty() ? "null" : Quote(snap.ErrorCode)},
            {"error_message", snap.ErrorMessage.empty() ? "null" : Quote(snap.ErrorMessage)}
        });
    }

    std::string Edit(const Ref<Scene>& scene, const Ref<Project>& project, const std::string& tool,
        const YAML::Node& args, const ScriptMetadataCache& metadata)
    {
        bool domainHandled = false;
        std::string domainResult = AutomationBridge::ExecuteDomainSceneEdit(scene, project, tool, args, domainHandled);
        if (domainHandled) return domainResult;

        std::string error;
        if (tool == "component_configure") {
            auto entity = Find(scene, args);
            const auto& desc = Descriptor(args);
            Require(uint64_t(desc.ProviderId) == 0 && desc.Has, "UNSUPPORTED_COMPONENT", "Expected an engine component.");
            const auto values = args["values"];
            Require(values.IsMap() && values.size() > 0 && values.size() <= 64,
                "INVALID_ARGUMENT", "Expected 1..64 stable property names.");
            const std::string compIdText = std::to_string(static_cast<uint64_t>(desc.TypeId));
            if (!desc.Has(entity) && args["add_if_missing"] && args["add_if_missing"].as<bool>(false)) {
                YAML::Node add;
                add["entity_id"] = Text(args, "entity_id");
                add["component_id"] = compIdText;
                Edit(scene, project, "component_add", add, metadata);
            }
            for (const auto& item : values) {
                const auto name = item.first.as<std::string>();
                const auto prop = std::find_if(desc.Properties.begin(), desc.Properties.end(),
                    [&](const auto& p) { return p.StableName == name || p.DisplayName == name; });
                Require(prop != desc.Properties.end(), "UNKNOWN_PROPERTY", "No such property: " + name);
                YAML::Node field;
                field["entity_id"] = Text(args, "entity_id");
                field["component_id"] = compIdText;
                field["property_id"] = std::to_string(uint64_t(prop->PropertyId));
                field["value"] = item.second;
                Edit(scene, project, "component_set", field, metadata);
            }
            return EntityInfo(scene, entity, true);
        }
        if (tool == "spline_set_points") {
            auto entity = Find(scene, args);
            Require(entity.HasComponent<SplinePathComponent>(), "MISSING_COMPONENT", "Add TomCat.SplinePath first.");
            auto& comp = entity.GetComponent<SplinePathComponent>();
            const auto points = args["points"];
            Require(points.IsSequence() && points.size() >= 2 && points.size() <= 1024,
                "INVALID_ARGUMENT", "Expected 2..1024 control points in local space.");
            SplinePath curve;
            curve.Closed = comp.Closed;
            curve.Interpolation = comp.Interpolation == 0 ? SplineInterpolation::Linear : SplineInterpolation::CubicBezier;
            for (const auto& p : points) {
                const auto position = Vector3Argument(p);
                const auto index = curve.Points.size();
                curve.AddPoint(position, {}, {}, 0, index < comp.Points.size() ? comp.Points[index].PointId : 0);
            }
            if (comp.Interpolation != 0) curve.ComputeAutoTangents();
            curve.RebuildArcLengthTable();
            Require(!curve.IsDegenerate(), "INVALID_ARGUMENT", "A path must have nonzero length.");
            comp.Points.clear();
            for (const auto& p : curve.Points)
                comp.Points.push_back({p.PointId, p.LocalPosition, p.InTangent, p.OutTangent, p.Roll});
            return Object({{"point_count", Number(comp.Points.size())}});
        }
        if (tool == "tilemap_set_cells") {
            auto entity = Find(scene, args);
            Require(entity.HasComponent<Tilemap2D>(), "MISSING_COMPONENT", "Add Tilemap2D first.");
            Require(args["cells"].IsSequence() && args["cells"].size() <= 10000, "INVALID_ARGUMENT", "Expected at most 10000 cells.");
            auto& tilemap = entity.GetComponent<Tilemap2D>();
            for (const auto& item : args["cells"]) {
                const glm::ivec2 coordinate(item["x"].as<int32_t>(), item["y"].as<int32_t>());
                if (item["erase"] && item["erase"].as<bool>()) { Tilemap2DRuntime::EraseCell(tilemap, coordinate); continue; }
                TilemapCell cell;
                cell.Coordinate = coordinate;
                cell.SpriteHandle = AssetHandle(Id(item, "sprite"));
                if (item["tint"]) cell.Tint = std::get<glm::vec4>(ParseValue(item["tint"], PropertyKind::Vector4));
                cell.FlipX = item["flip_x"] && item["flip_x"].as<bool>();
                cell.FlipY = item["flip_y"] && item["flip_y"].as<bool>();
                cell.RotationQuarterTurns = item["rotation"] ? item["rotation"].as<int32_t>() : 0;
                (void)Tilemap2DRuntime::SetCell(tilemap, cell);
            }
            return Object({{"cell_count", std::to_string(tilemap.Cells.size())}});
        }
        if (tool == "script_attach") {
            auto entity = Find(scene, args);
            const auto handle = AssetHandle(Id(args, "handle"));
            const auto script = metadata.Find(handle);
            Require(script.has_value(), "COMPILE_REQUIRED", "Compile the current source before attaching this script.");
            auto& scripts = entity.HasComponent<CSharpScripts>() ? entity.GetComponent<CSharpScripts>() : entity.AddComponent<CSharpScripts>();
            Require(!script->DisallowMultiple || std::none_of(scripts.Scripts.begin(), scripts.Scripts.end(),
                [handle](const auto& existing) { return existing.ScriptAsset == handle; }), "EDIT_REJECTED", "Script disallows multiple attachments.");
            CSharpScriptEntry entry;
            entry.ScriptAsset = handle;
            entry.LastKnownClassName = script->TypeName;
            ReconcileScriptEntryFields(entry, *script);
            const auto id = entry.AttachmentID;
            scripts.Scripts.push_back(std::move(entry));
            return Object({{"attachment_id", Quote(std::to_string(uint64_t(id)))}});
        }
        if (tool == "scene_set_archive") {
            const auto text = Text(args, "document");
            Require(SceneArchiveCodec::Decode(std::vector<uint8_t>(text.begin(), text.end()), scene, "automation.tomcat", true),
                "EDIT_REJECTED", "Scene archive validation failed; see console diagnostics.");
            return "{}";
        }
        if (tool == "prefab_instantiate") {
            const auto handle = AssetHandle(Id(args, "handle"));
            PrefabArchive archive;
            Require(PrefabArchiveCodec::Load(handle, archive, error), "EDIT_REJECTED", error);
            PrefabInstantiateOptions options;
            if (args["parent_id"] && !args["parent_id"].IsNull()) options.Parent = UUID(Id(args, "parent_id"));
            PrefabInstantiationResult result;
            Require(PrefabArchiveCodec::Instantiate(archive, *scene, options, result, error), "EDIT_REJECTED", error);
            Require(PrefabLinkedInstance::Attach(scene, handle, archive, result, error), "EDIT_REJECTED", error);
            return EntityInfo(scene, result.Root, true);
        }
        if (tool == "prefab_update") {
            auto entity = Find(scene, args);
            Require(entity.HasComponent<PrefabLink>(), "EDIT_REJECTED", "Entity has no prefab link.");
            PrefabArchive archive;
            Require(PrefabArchiveCodec::Load(entity.GetComponent<PrefabLink>().Source, archive, error), "EDIT_REJECTED", error);
            Require(PrefabLinkedInstance::Update(scene, entity.GetUUID(), archive,
                args["revert"] && args["revert"].as<bool>(), error), "EDIT_REJECTED", error);
            return "{}";
        }
        if (tool == "entity_create") {
            auto name = Text(args, "name");
            Require(!name.empty() && name.size() <= 256 && name.find('\0') == std::string::npos,
                "INVALID_ARGUMENT", "Name must contain 1..256 UTF-8 bytes and no NUL.");
            return EntityInfo(scene, scene->CreateEntity(name), true);
        }
        auto entity = Find(scene, args);
        if (tool == "entity_delete" || tool == "entity_reparent") {
            SceneCommandBuffer commands(*scene);
            if (tool == "entity_delete") commands.DestroyEntity(entity.GetUUID());
            else {
                std::optional<UUID> parent;
                if (args["parent_id"] && !args["parent_id"].IsNull()) parent = UUID(Id(args, "parent_id"));
                commands.ReparentEntity(entity.GetUUID(), parent);
            }
            Require(commands.Flush(error), "EDIT_REJECTED", error);
            return "{}";
        }
        const auto& descriptor = Descriptor(args);
        Require(static_cast<uint64_t>(descriptor.ProviderId) == 0,
            "UNSUPPORTED_COMPONENT", "Automation edits engine-owned components through staged validation.");
        if (tool == "component_add") {
            Require(descriptor.AddableInInspector, "EDIT_REJECTED", "Component is not addable.");
            Require(ComponentRegistry::Get().Add(entity, descriptor.TypeId, error), "EDIT_REJECTED", error);
        } else if (tool == "component_remove") {
            Require(descriptor.Removable, "EDIT_REJECTED", "Component is not removable.");
            Require(ComponentRegistry::Get().Remove(entity, descriptor.TypeId, error), "EDIT_REJECTED", error);
        } else {
            Require(descriptor.Has && descriptor.Has(entity), "MISSING_COMPONENT", "Add the component before setting its properties.");
            std::vector<PropertyDescriptor>::const_iterator property = descriptor.Properties.end();
            uint64_t propertyId = 0;
            if (args["property_id"] && !args["property_id"].IsNull()) {
                propertyId = Id(args, "property_id");
                property = std::find_if(descriptor.Properties.begin(), descriptor.Properties.end(),
                    [propertyId](const auto& p) { return static_cast<uint64_t>(p.PropertyId) == propertyId; });
            } else if (args["property"] && !args["property"].IsNull()) {
                const std::string pName = Text(args, "property");
                property = std::find_if(descriptor.Properties.begin(), descriptor.Properties.end(),
                    [&](const auto& p) { return p.StableName == pName || p.DisplayName == pName; });
                if (property != descriptor.Properties.end()) propertyId = static_cast<uint64_t>(property->PropertyId);
            }
            Require(property != descriptor.Properties.end() && bool(property->Set), "UNKNOWN_PROPERTY", "Query component_get_schema for writable properties.");
            const auto value = ParseValue(args["value"], property->Kind);
            Require(property->Set(entity, value, error), "EDIT_REJECTED", error);
            if (static_cast<uint64_t>(descriptor.TypeId) == ComponentIds::Transform) {
                const auto& transform = entity.GetComponent<Transform>();
                const bool local = propertyId >= ComponentIds::TransformProperties::LocalTranslation;
                Require(local ? scene->SetLocalTransform(entity, transform.GetLocalTransform())
                    : scene->SetWorldTransform(entity, transform.GetTransform()),
                    "EDIT_REJECTED", "Transform cannot be represented in the current hierarchy.");
            }
        }
        return EntityInfo(scene, entity, true);
    }

    std::set<uint64_t> CollectEntityIdSet(const Ref<Scene>& scene) {
        std::set<uint64_t> out;
        if (!scene) return out;
        auto ids = scene->GetRootEntityUUIDs();
        for (size_t i = 0; i < ids.size(); ++i) {
            auto e = scene->FindEntityByUUID(ids[i]);
            if (!e) continue;
            out.insert(static_cast<uint64_t>(ids[i]));
            auto ch = scene->GetChildrenUUIDs(e);
            ids.insert(ids.end(), ch.begin(), ch.end());
        }
        return out;
    }

    void ValidateToolArgsAgainstRegistry(const AutomationToolDescriptor& spec, const YAML::Node& args) {
        Require(args.IsMap(), "INVALID_ARGUMENT", "arguments must be an object.");
        for (const auto& field : args) {
            const std::string key = field.first.as<std::string>();
            Require(spec.AllowedArgs.contains(key), "INVALID_ARGUMENT", "Unknown argument: " + key);
        }
        for (const auto& req : spec.Required) {
            Require(args[req] && !args[req].IsNull(), "INVALID_ARGUMENT", "Missing required argument: " + req);
        }
    }

} // namespace

bool EditorLayer::PublishStagedScene(const Ref<Scene>& staged, const std::string& historyLabel, std::string& outError)
{
    const auto selected = m_SceneHierarchyPanel.GetSelectedEntity();
    const auto selectedId = selected ? selected.GetUUID() : UUID(0);
    std::string archive;
    SceneSerializer::EntityDocumentCache stagedCache;
    if (!SceneSerializer(staged).SerializeDocumentCached(archive, outError, stagedCache, nullptr))
        return false;
    if (m_SceneHistory.GetCurrentSnapshot() == nullptr || !m_SceneHistory.BeginTransaction(historyLabel)) {
        outError = "Scene history is not ready.";
        return false;
    }
    const bool changed = m_SceneHistory.CommitTransaction(std::move(archive),
        staged->FindEntityByUUID(selectedId) ? static_cast<uint64_t>(selectedId) : 0);
    m_EditorScene = staged;
    m_ActiveScene = staged;
    ResizeSceneForGameView(staged);
    m_SceneHierarchyPanel.SetContext(staged);
    m_SceneHierarchyPanel.SetSelectedEntity(staged->FindEntityByUUID(selectedId));
    ResetSceneInteractionState();
    if (changed) ScheduleCurrentSceneAutosave();
    m_AutomationObservedScene = staged.get();
    ++m_AutomationSceneEpoch;
    return true;
}

std::string EditorLayer::DispatchAutomationTool(const std::string& tool, const YAML::Node& args, bool& outMutatedScene)
{
    outMutatedScene = false;
    const auto& registry = AutomationRegistry::Get();
    const auto* spec = registry.Find(tool);
    Require(spec != nullptr, "UNKNOWN_TOOL", "Unknown automation tool: " + tool);
    ValidateToolArgsAgainstRegistry(*spec, args);

    auto revision = [&]() { return std::to_string(m_AutomationSceneEpoch) + ":" + std::to_string(m_SceneHistory.GetCurrentStateId()); };
    const auto project = m_CurrentProject ? PathToUTF8(m_CurrentProject->GetProjectPath()) : "";

    // ==================== P0: ENGINE INFO, DISCOVERY & REFLECTION ====================
    if (tool == "engine_get_info") {
        const auto& caps = RHI::RenderDevice::Get().Capabilities();
        const auto api = RendererAPI::GetAPI();
        auto& audio = AudioEngine::Get();
        size_t entityCount = 0;
        if (m_ActiveScene) entityCount = CollectEntityIdSet(m_ActiveScene).size();
        return Object({
            {"product_version", Quote(std::string(Version::ProductVersion))},
            {"engine_build", Quote(std::string(Version::EngineBuildID))},
            {"protocol_version", "1"},
            {"workflow_version", "2"},
            {"managed_api", Number(Version::ManagedApiCurrent)},
            {"tcpak", Number(Version::TcpakFormatCurrent)},
            {"graphics_backend", Quote(api == RendererAPI::API::Vulkan ? "Vulkan" : api == RendererAPI::API::OpenGL ? "OpenGL" : "Unknown")},
            {"graphics_device", Quote(caps.Name)},
            {"audio_backend", Quote(audio.GetBackendName())},
            {"project", Quote(project)},
            {"scene_path", Quote(PathToUTF8(m_EditorScenePath))},
            {"state", Quote(m_SceneState == Edit ? "edit" : m_SceneState == Play ? "play" : "pause")},
            {"active_transaction", m_AutomationTransaction.Active ? Quote(m_AutomationTransaction.TransactionId) : "null"},
            {"registered_components", Number(ComponentRegistry::Get().GetDescriptors().size())},
            {"registered_assets", Number(m_CurrentProject ? AssetManager::Get().GetRegistry().GetAssets().size() : 0)},
            {"registered_tools", Number(registry.All().size())},
            {"module_count", Number(registry.ListModules().size())},
            {"entity_count", Number(entityCount)}
        });
    }

    if (tool == "capability_list") {
        std::vector<std::string> mods;
        for (const auto& m : registry.ListModules()) {
            mods.push_back(Object({{"module", Quote(m)}, {"tool_count", Number(registry.ModuleToolCount(m))}}));
        }
        std::vector<std::string> compNames;
        if (!args["include_components"] || args["include_components"].as<bool>()) {
            for (const auto& d : ComponentRegistry::Get().GetDescriptors()) {
                if (static_cast<uint64_t>(d.ProviderId) == 0)
                    compNames.push_back(Quote(d.StableName));
            }
        }
        std::vector<std::string> features = {
            Quote("project_open.async"), Quote("build.first_enabled"), Quote("player.native_resolution"),
            Quote("automation.discovery"), Quote("automation.transactions"), Quote("automation.batch"),
            Quote("automation.jobs"), Quote("automation.viewport"), Quote("automation.diagnostics"),
            Quote("component.by_name")
        };
        return Object({
            {"protocol_version", "1"},
            {"workflow_version", "2"},
            {"total_tools", Number(registry.All().size())},
            {"modules", Array(mods)},
            {"features", Array(features)},
            {"components", Array(compNames)},
            {"asset_formats", (!args["include_assets"] || args["include_assets"].as<bool>()) ? AutomationAssets::Schema("", 0) : "null"}
        });
    }

    if (tool == "tool_search") {
        const std::string mod = OptionalText(args, "module");
        const std::string q = OptionalText(args, "query");
        const int roFilter = (args["read_only"] && !args["read_only"].IsNull()) ? (args["read_only"].as<bool>() ? 1 : 0) : -1;
        const size_t limit = args["limit"] ? args["limit"].as<size_t>() : 50u;
        const auto matches = registry.Search(mod, q, roFilter, limit);
        std::vector<std::string> items;
        items.reserve(matches.size());
        for (const auto* t : matches) items.push_back(AutomationRegistry::ToDiscoveryJson(*t));
        return Object({
            {"count", Number(items.size())},
            {"total_registered", Number(registry.All().size())},
            {"tools", Array(items)}
        });
    }

    if (tool == "tool_get_schema") {
        std::vector<std::string> schemas;
        if (args["tool"] && !args["tool"].IsNull()) {
            const auto* t = registry.Find(Text(args, "tool"));
            Require(t != nullptr, "UNKNOWN_TOOL", "Unknown tool.");
            return AutomationRegistry::ToDiscoveryJson(*t);
        }
        if (args["tools"] && args["tools"].IsSequence()) {
            for (const auto& item : args["tools"]) {
                const auto* t = registry.Find(item.as<std::string>());
                Require(t != nullptr, "UNKNOWN_TOOL", "Unknown tool: " + item.as<std::string>());
                schemas.push_back(AutomationRegistry::ToDiscoveryJson(*t));
            }
            return Object({{"tools", Array(schemas)}});
        }
        throw Failure("INVALID_ARGUMENT", "Provide tool or tools.");
    }

    if (tool == "operation_execute") {
        const std::string targetTool = Text(args, "tool");
        Require(targetTool != "operation_execute", "INVALID_ARGUMENT", "Recursive operation_execute is forbidden.");
        const auto targetArgs = args["arguments"];
        Require(targetArgs.IsMap(), "INVALID_ARGUMENT", "arguments must be an object.");
        return DispatchAutomationTool(targetTool, targetArgs, outMutatedScene);
    }

    if (tool == "operation_validate" || tool == "operation_preview") {
        const std::string targetTool = Text(args, "tool");
        const auto targetArgs = args["arguments"];
        const auto* targetSpec = registry.Find(targetTool);
        Require(targetSpec != nullptr, "UNKNOWN_TOOL", "Unknown tool: " + targetTool);
        ValidateToolArgsAgainstRegistry(*targetSpec, targetArgs);

        if (targetSpec->IsSceneEdit) {
            Require(m_SceneState == SceneState::Edit && m_EditorScene, "EDIT_MODE_REQUIRED", "Scene edit preview/validation requires Edit mode.");
            const auto beforeIds = CollectEntityIdSet(m_EditorScene);
            Ref<Scene> staged;
            std::string previewResult;
            {
                ComponentMutationPhaseScope phase(ComponentMutationPhase::Validation);
                staged = Scene::Copy(m_EditorScene);
                Require(bool(staged), "EDIT_REJECTED", "Could not stage scene.");
                previewResult = ::TomCat::Edit(staged, m_CurrentProject, targetTool, targetArgs, m_ScriptMetadata);
            }
            const auto afterIds = CollectEntityIdSet(staged);
            std::vector<std::string> added, removed;
            for (auto id : afterIds) if (!beforeIds.contains(id)) added.push_back(Quote(std::to_string(id)));
            for (auto id : beforeIds) if (!afterIds.contains(id)) removed.push_back(Quote(std::to_string(id)));
            return Object({
                {"valid", "true"},
                {"tool", Quote(targetTool)},
                {"preview_applied", "false"},
                {"added_entities", Array(added)},
                {"removed_entities", Array(removed)},
                {"result", previewResult}
            });
        }
        return Object({{"valid", "true"}, {"tool", Quote(targetTool)}, {"read_only", targetSpec->ReadOnly ? "true" : "false"}});
    }

    if (tool == "component_list") {
        const std::string q = LowerStr(OptionalText(args, "query"));
        const bool addableOnly = args["addable_only"] && args["addable_only"].as<bool>();
        std::vector<std::string> comps;
        for (const auto& d : ComponentRegistry::Get().GetDescriptors()) {
            const bool supported = static_cast<uint64_t>(d.ProviderId) == 0;
            if (!supported) continue;
            if (addableOnly && !d.AddableInInspector) continue;
            if (!q.empty() && LowerStr(d.StableName + " " + d.DisplayName).find(q) == std::string::npos) continue;
            comps.push_back(Object({
                {"id", Quote(std::to_string(static_cast<uint64_t>(d.TypeId)))},
                {"name", Quote(d.StableName)},
                {"display_name", Quote(d.DisplayName)},
                {"addable", d.AddableInInspector ? "true" : "false"},
                {"removable", d.Removable ? "true" : "false"},
                {"property_count", Number(d.Properties.size())}
            }));
        }
        return Object({{"count", Number(comps.size())}, {"components", Array(comps)}});
    }

    if (tool == "component_describe") {
        const auto& desc = Descriptor(args);
        return DescribeComponentSchema(desc);
    }

    // ==================== P0: EXPLICIT TRANSACTIONS & BATCH EXECUTE ====================
    if (tool == "transaction_begin") {
        Require(m_SceneState == SceneState::Edit && m_EditorScene, "EDIT_MODE_REQUIRED", "Transactions require Edit mode.");
        Require(!m_AutomationTransaction.Active, "TRANSACTION_ACTIVE", "A transaction is already active: " + m_AutomationTransaction.TransactionId);
        const std::string txId = "tx-" + std::to_string(static_cast<uint64_t>(UUID()));
        const std::string label = OptionalText(args, "label", "Automation Transaction");
        m_AutomationTransaction.Begin(txId, label, m_EditorScene, revision());
        return Object({
            {"transaction_id", Quote(txId)},
            {"label", Quote(label)},
            {"base_scene_version", Quote(m_AutomationTransaction.BaseSceneVersion)}
        });
    }

    if (tool == "transaction_rollback") {
        Require(m_AutomationTransaction.Active, "NO_TRANSACTION", "No active transaction to roll back.");
        if (args["transaction_id"] && !args["transaction_id"].IsNull()) {
            Require(Text(args, "transaction_id") == m_AutomationTransaction.TransactionId,
                "TRANSACTION_MISMATCH", "transaction_id does not match the active transaction.");
        }
        const std::string txId = m_AutomationTransaction.TransactionId;
        const uint32_t ops = m_AutomationTransaction.OperationCount;
        m_AutomationTransaction.Reset();
        return Object({{"transaction_id", Quote(txId)}, {"rolled_back", "true"}, {"discarded_operations", Number(ops)}});
    }

    if (tool == "transaction_commit") {
        Require(m_AutomationTransaction.Active, "NO_TRANSACTION", "No active transaction to commit.");
        Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play before committing transaction.");
        if (args["transaction_id"] && !args["transaction_id"].IsNull()) {
            Require(Text(args, "transaction_id") == m_AutomationTransaction.TransactionId,
                "TRANSACTION_MISMATCH", "transaction_id does not match the active transaction.");
        }
        const std::string txId = m_AutomationTransaction.TransactionId;
        const uint32_t ops = m_AutomationTransaction.OperationCount;
        std::string error;
        const bool ok = PublishStagedScene(m_AutomationTransaction.StagedScene, m_AutomationTransaction.Label, error);
        m_AutomationTransaction.Reset();
        Require(ok, "EDIT_REJECTED", error);
        outMutatedScene = true;
        return Object({
            {"transaction_id", Quote(txId)},
            {"committed", "true"},
            {"operation_count", Number(ops)},
            {"scene_version", Quote(revision())}
        });
    }

    if (tool == "batch_execute") {
        const auto ops = args["operations"];
        Require(ops.IsSequence() && ops.size() >= 1 && ops.size() <= 1000,
            "INVALID_ARGUMENT", "operations must contain 1..1000 entries.");
        const bool atomic = args["atomic"] ? args["atomic"].as<bool>() : true;
        const std::string label = OptionalText(args, "label", "Automation Batch");

        bool hasSceneEdit = false;
        for (const auto& op : ops) {
            Require(op.IsMap() && op["tool"] && op["tool"].IsScalar(), "INVALID_ARGUMENT", "Each operation requires a tool string.");
            const std::string opTool = op["tool"].as<std::string>();
            Require(opTool != "batch_execute" && opTool != "transaction_begin" && opTool != "transaction_commit" && opTool != "transaction_rollback",
                "INVALID_ARGUMENT", "Nested batch/transaction calls are not allowed inside batch_execute.");
            const auto* opSpec = registry.Find(opTool);
            Require(opSpec != nullptr, "UNKNOWN_TOOL", "Unknown tool in batch: " + opTool);
            if (opSpec->IsSceneEdit) hasSceneEdit = true;
        }

        Ref<Scene> staged;
        if (hasSceneEdit) {
            Require(m_SceneState == SceneState::Edit && m_EditorScene, "EDIT_MODE_REQUIRED", "Scene batch edits require Edit mode.");
            staged = m_AutomationTransaction.Active ? m_AutomationTransaction.StagedScene : Scene::Copy(m_EditorScene);
            Require(bool(staged), "EDIT_REJECTED", "Could not stage scene for batch_execute.");
        }

        std::map<std::string, std::map<std::string, std::string>> stepOutputs;
        std::map<std::string, std::string> prevOutput;
        std::vector<std::string> results;
        results.reserve(ops.size());
        uint32_t succeededCount = 0;

        for (size_t i = 0; i < ops.size(); ++i) {
            const auto& op = ops[i];
            const std::string opTool = op["tool"].as<std::string>();
            const std::string stepId = (op["id"] && op["id"].IsScalar()) ? op["id"].as<std::string>() : std::to_string(i);
            const YAML::Node rawArgs = (op["arguments"] && op["arguments"].IsMap()) ? op["arguments"] : YAML::Node(YAML::NodeType::Map);
            const YAML::Node resolvedArgs = ResolveBatchArgumentRefs(rawArgs, stepOutputs, prevOutput);
            const auto* opSpec = registry.Find(opTool);

            try {
                ValidateToolArgsAgainstRegistry(*opSpec, resolvedArgs);
                std::string stepData;
                if (opSpec->IsSceneEdit) {
                    ComponentMutationPhaseScope phase(ComponentMutationPhase::Validation);
                    stepData = ::TomCat::Edit(staged, m_CurrentProject, opTool, resolvedArgs, m_ScriptMetadata);
                } else {
                    bool unusedMut = false;
                    stepData = DispatchAutomationTool(opTool, resolvedArgs, unusedMut);
                }
                prevOutput = ExtractScalarFieldsForBatchRef(stepData);
                stepOutputs[stepId] = prevOutput;
                ++succeededCount;
                results.push_back(Object({{"index", Number(i)}, {"id", Quote(stepId)}, {"tool", Quote(opTool)}, {"ok", "true"}, {"data", stepData}}));
            } catch (const Failure& f) {
                if (atomic) {
                    throw Failure(f.Code, "Batch rolled back at operation " + std::to_string(i) + " (" + opTool + "): " + f.what());
                }
                results.push_back(Object({{"index", Number(i)}, {"id", Quote(stepId)}, {"tool", Quote(opTool)}, {"ok", "false"},
                    {"error", Object({{"code", Quote(f.Code)}, {"message", Quote(f.what())}})}}));
            }
        }

        if (hasSceneEdit && !m_AutomationTransaction.Active && succeededCount > 0) {
            std::string error;
            Require(PublishStagedScene(staged, label, error), "EDIT_REJECTED", error);
            outMutatedScene = true;
        } else if (hasSceneEdit && m_AutomationTransaction.Active) {
            m_AutomationTransaction.OperationCount += succeededCount;
        }

        return Object({
            {"atomic", atomic ? "true" : "false"},
            {"total", Number(ops.size())},
            {"succeeded", Number(succeededCount)},
            {"scene_version", Quote(revision())},
            {"results", Array(results)}
        });
    }

    // ==================== P0: ASYNC JOBS ====================
    if (tool == "job_list") {
        const std::string filter = OptionalText(args, "status", "all");
        std::vector<std::string> items;
        for (const auto& j : m_AutomationJobs.List(filter)) items.push_back(JobSnapshotToJson(j));
        return Object({{"count", Number(items.size())}, {"jobs", Array(items)}});
    }

    if (tool == "job_get_status" || tool == "job_get_progress" || tool == "job_get_result") {
        AutomationJobSnapshot snap;
        Require(m_AutomationJobs.GetSnapshot(Text(args, "job_id"), snap), "TARGET_NOT_FOUND", "Unknown job_id.");
        if (tool == "job_get_progress") {
            return Object({
                {"job_id", Quote(snap.Id)},
                {"status", Quote(AutomationJobStatusToString(snap.Status))},
                {"progress", Number(snap.Progress)},
                {"stage", Quote(snap.Stage)}
            });
        }
        if (tool == "job_get_result") {
            Require(snap.Status == AutomationJobStatus::Completed || snap.Status == AutomationJobStatus::Failed,
                "JOB_NOT_FINISHED", "Job is currently " + std::string(AutomationJobStatusToString(snap.Status)));
            return Object({
                {"job_id", Quote(snap.Id)},
                {"status", Quote(AutomationJobStatusToString(snap.Status))},
                {"result", snap.ResultJson},
                {"error_code", snap.ErrorCode.empty() ? "null" : Quote(snap.ErrorCode)},
                {"error_message", snap.ErrorMessage.empty() ? "null" : Quote(snap.ErrorMessage)}
            });
        }
        return JobSnapshotToJson(snap);
    }

    if (tool == "job_cancel") {
        std::string error;
        Require(m_AutomationJobs.Cancel(Text(args, "job_id"), error), "JOB_CANCEL_FAILED", error);
        return Object({{"job_id", Quote(Text(args, "job_id"))}, {"cancel_requested", "true"}});
    }

    if (tool == "job_get_logs") {
        const uint64_t after = args["after"] ? args["after"].as<uint64_t>() : 0u;
        const size_t limit = args["limit"] ? args["limit"].as<size_t>() : 100u;
        std::vector<AutomationJobLogEntry> entries;
        Require(m_AutomationJobs.GetLogs(Text(args, "job_id"), after, limit, entries), "TARGET_NOT_FOUND", "Unknown job_id.");
        std::vector<std::string> out;
        for (const auto& e : entries) {
            out.push_back(Object({
                {"sequence", Quote(std::to_string(e.Sequence))},
                {"level", Quote(e.Level)},
                {"message", Quote(e.Message)},
                {"elapsed_seconds", Number(e.ElapsedSeconds)}
            }));
        }
        return Object({{"job_id", Quote(Text(args, "job_id"))}, {"logs", Array(out)}});
    }

    // ==================== MODULAR HANDLERS (VIEWPORT / DIAGNOSTICS / 15 SUBSYSTEMS) ====================
    {
        bool handled = false;
        std::string res = AutomationBridge::ExecuteViewportAndEditorTool(*this, tool, args, handled);
        if (handled) return res;
        res = AutomationBridge::ExecuteDiagnosticsTool(*this, tool, args, handled);
        if (handled) return res;
        res = AutomationBridge::ExecuteDomainModuleToolA(*this, tool, args, handled);
        if (handled) return res;
        res = AutomationBridge::ExecuteDomainModuleToolB(*this, tool, args, handled);
        if (handled) return res;
    }

    // ==================== LEGACY V1 TOOLS (100% BACKWARD COMPATIBLE) ====================
    if (tool == "editor_get_status") {
        const auto& metrics = IsProjectOpenInProgress() ? m_ProjectOpen.Metrics : m_LastProjectOpenMetrics;
        return Object({
            {"session_id", Quote(m_AutomationSession)}, {"project", Quote(project)},
            {"scene_path", Quote(PathToUTF8(m_EditorScenePath))}, {"scene_version", Quote(revision())},
            {"state", Quote(m_SceneState == Edit ? "edit" : m_SceneState == Play ? "play" : "pause")},
            {"dirty", IsSceneDirty() ? "true" : "false"}, {"protocol_version", "1"},
            {"project_open_pending", IsProjectOpenInProgress() ? "true" : "false"},
            {"project_open_error", Quote(m_ProjectOpen.ErrorMessage)},
            {"active_transaction", m_AutomationTransaction.Active ? Quote(m_AutomationTransaction.TransactionId) : "null"},
            {"open_total_ms", std::to_string(metrics.TotalToEditableMs)},
            {"open_first_response_ms", std::to_string(metrics.FirstResponseMs)},
            {"open_main_max_ms", std::to_string(metrics.LongestMainThreadPauseMs)},
            {"open_script_slice_ms", std::to_string(metrics.ScriptSliceMs)},
            {"open_runtime_ms", std::to_string(metrics.ScriptRuntimeInitMs)},
            {"open_scene_ms", std::to_string(metrics.StartupSceneMs)}
        });
    }

    if (tool == "automation_get_capabilities") {
        std::vector<std::string> names;
        names.reserve(registry.All().size());
        for (const auto& t : registry.All()) names.push_back(Quote(t.Name));
        std::vector<std::string> mods;
        for (const auto& m : registry.ListModules()) mods.push_back(Quote(m));
        return Object({
            {"tools", Array(names)}, {"modules", Array(mods)}, {"workflow_version", "2"},
            {"product_version", Quote(std::string(Version::ProductVersion))},
            {"engine_build", Quote(std::string(Version::EngineBuildID))},
            {"managed_api", Number(Version::ManagedApiCurrent)}, {"tcpak", Number(Version::TcpakFormatCurrent)},
            {"features", Array({
                Quote("project_open.async"), Quote("build.first_enabled"), Quote("player.native_resolution"),
                Quote("automation.discovery"), Quote("automation.transactions"), Quote("automation.batch"),
                Quote("automation.jobs"), Quote("automation.viewport"), Quote("automation.diagnostics"),
                Quote("component.by_name")
            })},
            {"input_coordinates", Quote("game framebuffer pixels")}
        });
    }

    if (tool == "runtime_start") {
        Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play before starting a deterministic runtime.");
        const int width = args["width"] ? args["width"].as<int>() : 640;
        const int height = args["height"] ? args["height"].as<int>() : 360;
        Require(width >= 16 && height >= 16 && width <= 4096 && height <= 4096, "INVALID_ARGUMENT", "Viewport dimensions must be 16..4096.");
        struct StartingScope { bool& Flag; StartingScope(bool& flag) : Flag(flag) { Flag = true; } ~StartingScope() { Flag = false; } } starting(m_AutomationStarting);
        m_AutomationWidth = width;
        m_AutomationHeight = height;
        m_AutomationRuntimeFrame = 0;
        m_AutomationInputQueue.ClearState();
        m_AutomationInput = {};
        Input::SetAutomationFrame(m_AutomationInput);
        struct FailedStartScope {
            bool Started = false;
            ~FailedStartScope() { if (!Started) Input::ClearAutomationFrame(); }
        } inputScope;
        OnScenePlay(true);
        Require(IsSceneRunning(), "PLAY_FAILED", "Compile and enable the saved scene in Build Settings; inspect console diagnostics.");
        inputScope.Started = true;
        OnScenePause();
        Scripting::ScriptEngine::Get().SetInputEnabled(true);
        Scripting::ScriptEngine::Get().CaptureInputState();
        return Object({{"frame", "0"}});
    }

    if (tool == "runtime_step") {
        Require(m_SceneState == SceneState::Pause && Input::HasAutomationFrame(), "INVALID_STATE", "Call runtime_start first.");
        const int frames = args["frames"] ? args["frames"].as<int>() : 1;
        Require(frames >= 1 && frames <= 600, "INVALID_ARGUMENT", "frames must be 1..600.");
        const auto events = args["events"];
        Require(!events || (events.IsSequence() && events.size() <= 1024), "INVALID_ARGUMENT", "events must be an array of at most 1024 events.");
        auto queue = m_AutomationInputQueue;
        auto input = m_AutomationInput;
        input.Text.clear(); input.ScrollX = input.ScrollY = 0;
        if (events) for (const auto& event : events) {
            const auto type = Text(event, "type");
            const double timestamp = double(m_AutomationRuntimeFrame) * Scene::FixedRuntimeTimestep;
            if (type == "key" || type == "button") {
                const auto code = event["code"].as<uint32_t>();
                const auto action = Text(event, "action");
                Require(code < (type == "key" ? 512u : 8u) && (action == "press" || action == "release" || action == "repeat"),
                    "INVALID_ARGUMENT", "Invalid key/button code or action.");
                Require(queue.Push(type == "key" ? InputEventQueue::Device::Keyboard : InputEventQueue::Device::Mouse,
                    code, action == "press" ? InputEventQueue::Action::Pressed : action == "release" ? InputEventQueue::Action::Released : InputEventQueue::Action::Repeated,
                    timestamp), "INVALID_ARGUMENT", "Invalid input transition.");
            } else if (type == "pointer" || type == "scroll") {
                const float x = event["x"].as<float>(), y = event["y"].as<float>();
                Require(std::isfinite(x) && std::isfinite(y) && std::abs(x) <= 100000 && std::abs(y) <= 100000, "INVALID_ARGUMENT", "Input coordinates must be finite and bounded.");
                if (type == "pointer") { input.MouseX = x; input.MouseY = y; }
                else { input.ScrollX += x; input.ScrollY += y; }
            } else if (type == "text") {
                input.Text += Text(event, "text");
                Require(input.Text.size() <= 65536 && input.Text.find('\0') == std::string::npos, "INVALID_ARGUMENT", "Text must contain at most 64 KiB and no NUL.");
            } else if (type == "focus") {
                input.Focused = event["focused"].as<bool>();
                if (!input.Focused) queue.ReleaseAll(timestamp);
            } else throw Failure("INVALID_ARGUMENT", "Unknown input event type.");
        }
        m_AutomationInputQueue = std::move(queue);
        m_AutomationInput = std::move(input);
        for (int i = 0; i < frames; ++i) {
            if (i) { m_AutomationInput.Text.clear(); m_AutomationInput.ScrollX = m_AutomationInput.ScrollY = 0; }
            m_AutomationInputQueue.Freeze();
            m_AutomationInput.Snapshot = m_AutomationInputQueue.GetSnapshot();
            Input::SetAutomationFrame(m_AutomationInput);
            Scripting::ScriptEngine::Get().SetInputEnabled(true);
            Scripting::ScriptEngine::Get().CaptureInputState();
            m_RuntimeSceneManager.SetViewportSize(m_AutomationWidth, m_AutomationHeight);
            m_RuntimeSceneManager.SetRuntimeUIViewportMetrics({0, 0}, 1.0f, {1, 1});
            m_ActiveScene->OnRuntimeStep(false);
            Require(m_ActiveScene->IsRuntimeRunning(), "RUNTIME_FAILED", "Runtime stopped during the step; inspect console diagnostics.");
            CommitRuntimeSceneTransition();
            ++m_AutomationRuntimeFrame;
        }
        return Object({{"frame", std::to_string(m_AutomationRuntimeFrame)}, {"advanced_seconds", Number(frames * Scene::FixedRuntimeTimestep)}});
    }

    if (tool == "runtime_get_input") {
        Require(Input::HasAutomationFrame(), "INVALID_STATE", "Call runtime_start first.");
        std::vector<std::string> held, pressed, released;
        const auto& snapshot = Input::GetFrameSnapshot();
        for (unsigned i = 0; i < 512; ++i) {
            if (snapshot.KeysHeld[i]) held.push_back(std::to_string(i));
            if (snapshot.KeysPressed[i]) pressed.push_back(std::to_string(i));
            if (snapshot.KeysReleased[i]) released.push_back(std::to_string(i));
        }
        return Object({{"frame", std::to_string(m_AutomationRuntimeFrame)}, {"keys_held", Array(held)},
            {"keys_pressed", Array(pressed)}, {"keys_released", Array(released)}, {"text", Quote(Input::GetTextInput())}});
    }

    if (tool == "runtime_assert") {
        Require(bool(m_ActiveScene), "NO_SCENE", "Open a scene first.");
        auto entity = Find(m_ActiveScene, args);
        const auto& descriptor = Descriptor(args);
        const auto id = Id(args, "property_id");
        Require(descriptor.Has && descriptor.Has(entity), "ASSERTION_FAILED", "Component is missing.");
        auto property = std::find_if(descriptor.Properties.begin(), descriptor.Properties.end(), [id](const auto& p) { return uint64_t(p.PropertyId) == id; });
        Require(property != descriptor.Properties.end() && property->Get, "UNKNOWN_PROPERTY", "Property is not readable.");
        const auto actual = property->Get(entity), expected = ParseValue(args["value"], property->Kind);
        const double tolerance = args["tolerance"] ? args["tolerance"].as<double>() : 0.0;
        Require(std::isfinite(tolerance) && tolerance >= 0, "INVALID_ARGUMENT", "tolerance must be finite and nonnegative.");
        const bool equal = std::visit([&](const auto& a) {
            using T = std::decay_t<decltype(a)>;
            const auto* b = std::get_if<T>(&expected);
            if (!b) return false;
            if constexpr (std::is_floating_point_v<T>) return std::abs(a - *b) <= tolerance;
            else if constexpr (std::is_same_v<T, glm::vec2> || std::is_same_v<T, glm::vec3> || std::is_same_v<T, glm::vec4>) {
                for (int i = 0; i < a.length(); ++i) if (std::abs(a[i] - (*b)[i]) > tolerance) return false;
                return true;
            } else return a == *b;
        }, actual);
        Require(equal, "ASSERTION_FAILED", "Property mismatch. Actual=" + Value(actual) + " expected=" + Value(expected));
        return Object({{"passed", "true"}, {"actual", Value(actual)}});
    }

    if (tool == "asset_validate") {
        const auto handle = AssetHandle(Id(args, "handle"));
        const auto result = AssetManager::Get().LoadImportedArtifact(handle);
        Require(result.Succeeded(), "IMPORT_FAILED", result.Error);
        return Object({{"valid", "true"}, {"sub_assets", SubAssetsJson(handle)}});
    }

    if (tool == "runtime_get_ui") {
        Require(Input::HasAutomationFrame(), "INVALID_STATE", "Call runtime_start first.");
        const auto layout = RuntimeUISystem::BuildLayout(*m_ActiveScene, m_AutomationWidth, m_AutomationHeight);
        std::vector<std::string> elements;
        for (const auto& [id, rect] : layout.Rectangles) {
            const auto entity = m_ActiveScene->FindEntityByUUID(id);
            auto matrix = layout.Transforms.find(id);
            const glm::mat4 transform = matrix != layout.Transforms.end() ? matrix->second : glm::mat4(1.0f);
            const auto center = transform * glm::vec4(rect.X + rect.Width * .5f, rect.Y + rect.Height * .5f, 0, 1);
            elements.push_back(Object({{"entity_id", Quote(std::to_string(uint64_t(id)))},
                {"name", Quote(entity.GetName())}, {"rect", Value(glm::vec4(rect.X, float(m_AutomationHeight) - rect.Y - rect.Height, rect.Width, rect.Height))},
                {"center", Value(glm::vec2(center.x, float(m_AutomationHeight) - center.y))}, {"text", Quote(RuntimeUISystem::ResolveText(*m_ActiveScene, entity))},
                {"clicked", RuntimeUISystem::WasButtonClicked(entity) ? "true" : "false"}}));
        }
        return Object({{"elements", Array(elements)}});
    }

    if (tool == "runtime_scene_status" || tool == "runtime_scene_load" || tool == "runtime_scene_unload"
        || tool == "runtime_scene_activation" || tool == "runtime_scene_cancel")
    {
        Require(IsSceneRunning(), "INVALID_STATE", "Start Play first.");
        if (tool == "runtime_scene_load") {
            const auto mode = args["additive"] && args["additive"].as<bool>() ? SceneLoadMode::Additive : SceneLoadMode::Single;
            Require(m_RuntimeSceneManager.RequestLoadSceneAsync(AssetHandle(Id(args, "handle")), mode), "LOAD_FAILED", m_RuntimeSceneManager.GetLastError());
        } else if (tool == "runtime_scene_unload")
            Require(m_RuntimeSceneManager.RequestUnloadScene(AssetHandle(Id(args, "handle"))), "LOAD_FAILED", m_RuntimeSceneManager.GetLastError());
        else if (tool == "runtime_scene_cancel")
            Require(m_RuntimeSceneManager.CancelPendingLoad(), "INVALID_STATE", "No cancellable load is pending.");
        else if (tool == "runtime_scene_activation") {
            if (args["maximum_units"] || args["milliseconds"])
                Require(m_RuntimeSceneManager.SetActivationBudget({args["maximum_units"].as<uint32_t>(), args["milliseconds"].as<double>()}), "INVALID_ARGUMENT", "Invalid activation budget.");
            m_RuntimeSceneManager.SetAllowSceneActivation(args["allow"].as<bool>());
        }
        const auto statistics = m_RuntimeSceneManager.GetActivationStatistics();
        std::vector<std::string> loaded;
        for (auto handle : m_RuntimeSceneManager.GetLoadedSceneHandles()) loaded.push_back(Quote(std::to_string(uint64_t(handle))));
        static const char* states[] = {"idle", "reading", "ready", "completed", "failed", "cancelled", "decoding", "activating"};
        return Object({{"state", Quote(states[static_cast<unsigned>(m_RuntimeSceneManager.GetLoadState())])},
            {"progress", Number(m_RuntimeSceneManager.GetLoadProgress())}, {"loaded", Array(loaded)},
            {"active", Quote(std::to_string(uint64_t(m_RuntimeSceneManager.GetActiveSceneHandle())))},
            {"activation_frames", Quote(std::to_string(statistics.Frames))}, {"peak_ms", Number(statistics.PeakMilliseconds)},
            {"error", Quote(m_RuntimeSceneManager.GetLastError())}});
    }

    if (tool == "runtime_animator") {
        Require(IsSceneRunning(), "INVALID_STATE", "Start Play first.");
        auto entity = Find(m_ActiveScene, args);
        Require(entity.HasComponent<SpriteAnimator>() && entity.HasComponent<SpriteRenderer>(), "MISSING_COMPONENT", "Animator and renderer are required.");
        auto& animator = entity.GetComponent<SpriteAnimator>();
        const auto action = Text(args, "action");
        bool succeeded = true;
        if (action == "play") succeeded = SpriteAnimatorRuntime::Play(animator, entity.GetComponent<SpriteRenderer>(), Text(args, "name"));
        else if (action == "stop") SpriteAnimatorRuntime::Stop(animator);
        else if (action == "bool") succeeded = SpriteAnimatorRuntime::SetBool(animator, Text(args, "name"), args["value"].as<bool>());
        else if (action == "int") succeeded = SpriteAnimatorRuntime::SetInt(animator, Text(args, "name"), args["value"].as<int32_t>());
        else if (action == "float") {
            const float value = args["value"].as<float>();
            Require(std::isfinite(value), "INVALID_ARGUMENT", "Expected finite float.");
            succeeded = SpriteAnimatorRuntime::SetFloat(animator, Text(args, "name"), value);
        } else if (action == "trigger") succeeded = SpriteAnimatorRuntime::SetTrigger(animator, Text(args, "name"));
        else if (action != "status") throw Failure("INVALID_ARGUMENT", "Unknown animator action.");
        Require(succeeded, "INVALID_ARGUMENT", "Unknown clip/parameter or mismatched type.");
        return Object({{"state", Quote(std::string(SpriteAnimatorRuntime::CurrentState(animator)))},
            {"frame", Number(animator.RuntimeFrameIndex)}, {"playing", animator.RuntimePlaying ? "true" : "false"}});
    }

    if (tool == "module_list" || tool == "module_invoke") {
        auto& modules = ModuleSystem::Get();
        const auto commands = modules.GetEditorCommands();
        if (tool == "module_invoke") {
            Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play first.");
            const auto module = Text(args, "module"), label = Text(args, "command");
            std::vector<ModuleEditorCommand> found;
            for (const auto& command : commands) if (command.ModuleName == module && command.Label == label) found.push_back(command);
            Require(found.size() == 1 && found.front().Callback, "INVALID_ARGUMENT", "Module command must resolve uniquely.");
            found.front().Callback();
            CommitImmediateSceneTransaction("Automation module command");
        }
        std::vector<std::string> loaded, actions;
        for (const auto& module : modules.GetLoadedModules()) loaded.push_back(Object({{"name", Quote(module.Name)}, {"version", Quote(module.Version)}}));
        for (const auto& command : commands) actions.push_back(Object({{"module", Quote(command.ModuleName)}, {"command", Quote(command.Label)}}));
        return Object({{"loaded", Array(loaded)}, {"commands", Array(actions)}});
    }

    if (tool == "save_list" || tool == "save_read" || tool == "save_write" || tool == "save_delete") {
        Require(Input::HasAutomationFrame(), "INVALID_STATE", "Save automation requires an isolated runtime_start session.");
        std::string error;
        auto store = Save::SaveDataStore::ResolveForRunningGame(error);
        Require(store.has_value(), "SAVE_FAILED", error);
        if (tool == "save_list") {
            std::vector<std::string> slots;
            for (const auto& slot : store->List(error)) slots.push_back(Object({{"slot", Quote(slot.Slot)},
                {"data_version", Number(slot.DataVersion)}, {"bytes", Quote(std::to_string(slot.PayloadBytes))}, {"corrupted", slot.Corrupted ? "true" : "false"}}));
            Require(error.empty(), "SAVE_FAILED", error);
            return Object({{"slots", Array(slots)}});
        }
        if (tool == "save_write") {
            const auto text = Text(args, "text");
            Require(store->Write(Text(args, "slot"), args["data_version"].as<uint32_t>(),
                std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()), error), "SAVE_FAILED", error);
            return "{}";
        }
        if (tool == "save_delete") {
            bool removed = false;
            Require(store->Delete(Text(args, "slot"), removed, error), "SAVE_FAILED", error);
            return Object({{"removed", removed ? "true" : "false"}});
        }
        Save::SaveEnvelope envelope;
        std::vector<uint8_t> bytes;
        const auto status = store->Read(Text(args, "slot"), envelope, bytes, error);
        Require(status == Save::SlotReadStatus::Ok || status == Save::SlotReadStatus::RecoveredFromBackup, "SAVE_FAILED", error);
        std::string hex;
        Require(bytes.size() <= 512 * 1024, "RESPONSE_TOO_LARGE", "Save payload exceeds automation read limit.");
        constexpr char digits[] = "0123456789abcdef";
        for (auto b : bytes) { hex += digits[b >> 4]; hex += digits[b & 15]; }
        return Object({{"payload_hex", Quote(hex)}, {"data_version", Number(envelope.DataVersion)},
            {"recovered", status == Save::SlotReadStatus::RecoveredFromBackup ? "true" : "false"}});
    }

    if (tool == "asset_create_directory") {
        Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play first.");
        const auto path = BoundedPath(m_CurrentProject->GetAssetPath(), Text(args, "path"));
        FileSystem::PinnedDirectoryChain guard;
        bool created = false;
        std::string error;
        Require(FileSystem::CreateDirectoryAndPin(path, guard, created, error), "WRITE_FAILED", error);
        return Object({{"created", created ? "true" : "false"}});
    }

    if (tool == "project_get_settings" || tool == "project_set_settings") {
        auto settings = m_CurrentProject->GetSettings();
        if (tool == "project_set_settings") {
            Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play before changing settings.");
            if (args["tags"]) settings.TagsAndLayers.Tags = args["tags"].as<std::vector<std::string>>();
            if (args["layer_names"]) {
                Require(args["layer_names"].IsSequence() && args["layer_names"].size() == 16, "INVALID_ARGUMENT", "Expected 16 layer names.");
                for (int i = 0; i < 16; ++i) settings.TagsAndLayers.LayerNames[i] = args["layer_names"][i].as<std::string>();
            }
            if (args["collision_masks"]) {
                Require(args["collision_masks"].IsSequence() && args["collision_masks"].size() == 16, "INVALID_ARGUMENT", "Expected 16 symmetric collision masks.");
                for (int i = 0; i < 16; ++i) settings.Physics2D.CollisionMasks[i] = args["collision_masks"][i].as<uint16_t>();
            }
            Require(m_CurrentProject->SetSettings(settings), "SAVE_FAILED", "Invalid project settings or write failed.");
        }
        std::vector<std::string> tags, layers, masks;
        for (const auto& tag : settings.TagsAndLayers.Tags) tags.push_back(Quote(tag));
        for (const auto& layer : settings.TagsAndLayers.LayerNames) layers.push_back(Quote(layer));
        for (auto mask : settings.Physics2D.CollisionMasks) masks.push_back(Number(mask));
        return Object({{"tags", Array(tags)}, {"layer_names", Array(layers)}, {"collision_masks", Array(masks)}});
    }

    if (tool == "player_get_settings" || tool == "player_set_settings") {
        auto settings = m_CurrentProject->GetPlayerSettings();
        if (tool == "player_set_settings") {
            Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play before changing settings.");
            if (args["product"]) settings.ProductName = Text(args, "product");
            if (args["company"]) settings.CompanyName = Text(args, "company");
            if (args["version"]) settings.Version = Text(args, "version");
            if (args["icon"]) settings.Icon = AssetHandle(Id(args, "icon"));
            if (args["width"]) settings.Width = args["width"].as<uint32_t>();
            if (args["height"]) settings.Height = args["height"].as<uint32_t>();
            if (args["native_resolution"]) settings.DefaultIsNativeResolution = args["native_resolution"].as<bool>();
            if (args["window_mode"]) Require(PlayerWindowModeFromString(Text(args, "window_mode"), settings.WindowMode), "INVALID_ARGUMENT", "Unknown window mode.");
            if (args["resizable"]) settings.Resizable = args["resizable"].as<bool>();
            if (args["vsync"]) settings.VSync = args["vsync"].as<bool>();
            if (args["save_directory"]) settings.SaveDirectory = UTF8ToPath(Text(args, "save_directory"));
            if (args["log_directory"]) settings.LogDirectory = UTF8ToPath(Text(args, "log_directory"));
            if (args["crash_directory"]) settings.CrashDirectory = UTF8ToPath(Text(args, "crash_directory"));
            Require(m_CurrentProject->SetPlayerSettings(settings), "SAVE_FAILED", "Invalid Player settings or write failed.");
        }
        return Object({{"product", Quote(settings.ProductName)}, {"company", Quote(settings.CompanyName)},
            {"version", Quote(settings.Version)}, {"icon", Quote(std::to_string(uint64_t(settings.Icon)))},
            {"width", Number(settings.Width)}, {"height", Number(settings.Height)},
            {"native_resolution", settings.DefaultIsNativeResolution ? "true" : "false"},
            {"window_mode", Quote(PlayerWindowModeToString(settings.WindowMode))},
            {"resizable", settings.Resizable ? "true" : "false"}, {"vsync", settings.VSync ? "true" : "false"},
            {"save_directory", Quote(PathToUTF8(settings.SaveDirectory))},
            {"log_directory", Quote(PathToUTF8(settings.LogDirectory))},
            {"crash_directory", Quote(PathToUTF8(settings.CrashDirectory))}});
    }

    if (tool == "runtime_capture" || tool == "profiler_export") {
        std::filesystem::path directory;
        EnsureAutomationDirectory(m_CurrentProject, m_AutomationSession, directory);
        const auto path = directory / (tool == "runtime_capture" ? "frame-" + std::to_string(m_AutomationRuntimeFrame) + ".ppm" : "profile.json");
        if (tool == "profiler_export")
            Require(FrameProfiler::Get().ExportTrace(path), "WRITE_FAILED", "Could not export profiler trace.");
        else {
            Require(Input::HasAutomationFrame(), "INVALID_STATE", "Call runtime_start first.");
            Require(m_GameFramebuffer->Resize(m_AutomationWidth, m_AutomationHeight), "RENDER_FAILED", "Framebuffer resize failed.");
            m_ActiveScene->OnViewportResize(m_AutomationWidth, m_AutomationHeight);
            m_ActiveScene->SetRuntimeUIViewportMetrics({0, 0}, 1.0f, {1, 1});
            std::vector<uint8_t> pixels;
            m_GameFramebuffer->Bind();
            try {
                m_ActiveScene->OnRenderRuntime();
                Require(m_GameFramebuffer->ReadColorAttachment(0, pixels), "RENDER_FAILED", "Framebuffer capture failed.");
            } catch (...) { m_GameFramebuffer->Unbind(); throw; }
            m_GameFramebuffer->Unbind();
            WriteRgbaImage(path, m_AutomationWidth, m_AutomationHeight, pixels, "ppm");
        }
        return Object({{"path", Quote(PathToUTF8(path))}});
    }

    if (tool == "project_create" || tool == "project_open") {
        Require(m_SceneState == SceneState::Edit && !IsSceneDirty(), "UNSAVED_CHANGES", "Save the scene and stop Play before switching projects.");
        Require(!m_ScriptCompiler.IsCompileInProgress(), "EDITOR_BUSY", "Wait for compilation before switching projects.");
        const char* workspaceValue = std::getenv("TOMCAT_AUTOMATION_WORKSPACE");
        const std::string workspace = workspaceValue ? workspaceValue : "";
        Require(!workspace.empty(), "WORKSPACE_REQUIRED", "Set TOMCAT_AUTOMATION_WORKSPACE when launching the Editor to enable project creation/open.");
        const auto path = BoundedPath(UTF8ToPath(workspace), Text(args, "path"));
        Require(path.extension() == ".tcproj", "INVALID_ARGUMENT", "Expected a .tcproj path relative to the automation workspace.");
        if (tool == "project_create") {
            ProjectConfig config;
            config.Name = Text(args, "name");
            config.Template = args["template"] ? Text(args, "template") : "3D";
            Require(config.Template == "2D" || config.Template == "3D", "INVALID_ARGUMENT", "template must be 2D or 3D.");
            const Ref<Project> created = Project::CreateNew(path, config);
            Require(bool(created), "CREATE_FAILED", "Project creation failed; destination must be new or empty.");
            Require(ProjectManager::InstallSampleScene(created, config.Template), "CREATE_FAILED",
                "Project was created, but its sample scene could not be installed.");
        }
        Require(bool(Project::Inspect(path)), "OPEN_FAILED", "Project metadata is invalid.");
        const bool asynchronous = tool == "project_open" && args["async"] && args["async"].as<bool>();
        Require(OpenProject(path, !asynchronous), "OPEN_FAILED", "Editor rejected the project open request.");
        std::error_code ec;
        Require(asynchronous || (m_CurrentProject && std::filesystem::equivalent(path, m_CurrentProject->GetProjectPath(), ec) && !ec),
            "OPEN_FAILED", "Editor could not open the project; inspect console diagnostics.");
        ++m_AutomationSceneEpoch;
        m_AutomationTransaction.Reset();
        m_HasAutomationNavMesh = false;
        return Object({{"project", Quote(PathToUTF8(path))}, {"pending", IsProjectOpenInProgress() ? "true" : "false"}});
    }

    if (tool == "script_get_status" || tool == "script_compile") {
        Require(bool(m_CurrentProject), "PROJECT_REQUIRED", "Open a project first.");
        UpdateScriptCompilation(Timestep(0.0f));
        std::string jobId;
        if (tool == "script_compile") {
            Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play before compiling.");
            if (!m_ScriptCompiler.IsCompileInProgress())
                Require(m_ScriptCompiler.StartCompile(true), "COMPILE_FAILED", "Could not start compilation; inspect console diagnostics.");
            jobId = m_AutomationJobs.RegisterPolledJob("script_compile", "Compile C# Scripts",
                [this](AutomationJobContext& ctx, std::string& outRes, std::string& outErr) -> bool {
                    UpdateScriptCompilation(Timestep(0.0f));
                    if (m_ScriptCompiler.IsCompileInProgress()) {
                        ctx.SetProgress(0.5f, "compiling");
                        return false;
                    }
                    if (static_cast<unsigned>(m_ScriptCompiler.GetState()) == 4u) {
                        outErr = "C# compilation failed; inspect script_get_diagnostics.";
                        return true;
                    }
                    outRes = Object({{"build_id", Quote(m_ScriptCompiler.GetLastGoodBuildID())}, {"current", m_ScriptCompiler.IsCurrentSourceBuilt() ? "true" : "false"}});
                    return true;
                });
        }
        static const char* states[] = {"unconfigured", "dirty", "building", "succeeded", "failed"};
        return Object({
            {"state", Quote(states[static_cast<unsigned>(m_ScriptCompiler.GetState())])},
            {"current", m_ScriptCompiler.IsCurrentSourceBuilt() ? "true" : "false"},
            {"building", m_ScriptCompiler.IsCompileInProgress() ? "true" : "false"},
            {"build_id", Quote(m_ScriptCompiler.GetLastGoodBuildID())},
            {"job_id", jobId.empty() ? "null" : Quote(jobId)}
        });
    }

    if (tool == "scene_new" || tool == "scene_open" || tool == "scene_save_as") {
        Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play first.");
        if (tool == "scene_new" || tool == "scene_open")
            Require(!IsSceneDirty(), "UNSAVED_CHANGES", "Save the current scene first.");
        if (tool == "scene_new") { NewScene(); m_AutomationTransaction.Reset(); m_HasAutomationNavMesh = false; }
        else {
            const auto path = AssetPath(m_CurrentProject, Text(args, "path"));
            Require(path.extension() == ".tomcat", "INVALID_ARGUMENT", "Expected .tomcat scene path relative to Assets.");
            if (tool == "scene_open") {
                const auto before = m_EditorScene;
                OpenScene(path);
                Require(before != m_EditorScene, "OPEN_FAILED", "Scene could not be opened; inspect diagnostics.");
                m_AutomationTransaction.Reset();
                m_HasAutomationNavMesh = false;
            } else {
                Require(!std::filesystem::exists(path) || path == m_EditorScenePath, "ALREADY_EXISTS", "Save As will not overwrite another asset.");
                Require(SerializeScene(m_EditorScene, path), "SAVE_FAILED", "Could not save scene.");
                m_EditorScenePath = path;
                m_ContentBrowserPanel.SetActiveScenePath(path);
                MarkCurrentSceneSaved();
            }
        }
        return Object({{"path", Quote(PathToUTF8(m_EditorScenePath))}});
    }

    if (tool == "scene_get_archive") {
        Require(bool(m_ActiveScene), "NO_SCENE", "Open a scene first.");
        std::string archive, error;
        Require(SceneArchiveCodec::Encode(m_ActiveScene, archive, error), "READ_FAILED", error);
        return Object({{"document", Quote(archive)}});
    }

    if (tool == "asset_get_schema" || tool == "asset_check_text") {
        const auto extension = args["extension"] ? Text(args, "extension") : "";
        Require((extension.empty() && tool == "asset_get_schema") || AutomationAssets::Supports(extension),
            "INVALID_ARGUMENT", "Use an extension listed by asset_get_schema.");
        if (tool == "asset_get_schema") {
            const uint64_t clip = args["audio_handle"] ? Id(args, "audio_handle") : 0;
            if (args["audio_handle"]) {
                const auto* meta = AssetManager::Get().GetRegistry().GetMetadata(AssetHandle(clip));
                Require(extension == ".tcsound" && meta && !meta->IsMissing && meta->Type == AssetType::Audio,
                    "INVALID_ARGUMENT", "Expected a registered audio clip for the .tcsound template.");
            }
            return AutomationAssets::Schema(extension, clip);
        }
        std::string error;
        Require(AutomationAssets::Check(extension, Text(args, "text"), error), "INVALID_ASSET", error);
        return Object({{"valid", "true"}, {"extension", Quote(extension)}});
    }

    if (tool == "graphics_get_capabilities") {
        const auto& caps = RHI::RenderDevice::Get().Capabilities();
        auto api = RendererAPI::GetAPI();
        return Object({
            {"backend", Quote(api == RendererAPI::API::Vulkan ? "Vulkan" : api == RendererAPI::API::OpenGL ? "OpenGL" : "Unknown")},
            {"device", Quote(caps.Name)}, {"max_samples", Number(caps.MaxSampleCount)},
            {"max_texture_slots", Number(caps.MaxTextureSlots)}, {"compute", caps.ComputeShaders ? "true" : "false"},
            {"gpu_timestamps", caps.GpuTimestamps ? "true" : "false"},
            {"async_readback", caps.AsyncPixelReadback ? "true" : "false"}
        });
    }

    if (tool == "navigation_find_path") {
        Require(bool(m_ActiveScene), "NO_SCENE", "Open a scene first.");
        const auto start = Vector3Argument(args["start"]), end = Vector3Argument(args["end"]);
        NavigationPath path;
        if (m_HasAutomationNavMesh) {
            path = m_AutomationNavMesh.Find(start, end);
        } else {
            NavigationMesh mesh;
            Require(mesh.Bake(NavigationGeometry::FromScene(*m_ActiveScene)), "NAVIGATION_BAKE_FAILED",
                "Expected walkable static box colliders within navigation grid limits.");
            path = mesh.Find(start, end);
        }
        std::vector<std::string> corners;
        for (const auto& p : path.Corners) corners.push_back(Value(p));
        static const char* states[] = {"complete", "partial", "unreachable", "stale"};
        return Object({{"status", Quote(states[static_cast<unsigned>(path.Status)])}, {"corners", Array(corners)}});
    }

    if (tool == "spline_sample" || tool == "terrain_sample") {
        Require(bool(m_ActiveScene), "NO_SCENE", "Open a scene first.");
        const auto entity = Find(m_ActiveScene, args);
        if (tool == "spline_sample") {
            Require(entity.HasComponent<SplinePathComponent>(), "MISSING_COMPONENT", "Expected TomCat.SplinePath.");
            const auto& comp = entity.ReadComponent<SplinePathComponent>();
            Require(comp.Points.size() <= 4096 && comp.SubdivisionsPerSegment <= 256,
                "INVALID_ARGUMENT", "Spline exceeds automation sampling budget.");
            auto curve = SplinePath::FromComponent(comp, entity.ReadComponent<Transform>());
            Require(!curve.IsDegenerate(), "INVALID_STATE", "Spline is degenerate.");
            const float distance = std::get<float>(ParseValue(args["distance"], PropertyKind::Float));
            Require(distance >= 0 && distance <= curve.GetLength(), "INVALID_ARGUMENT", "Distance outside spline.");
            auto frame = curve.SampleDistance(distance);
            return Object({{"length", Number(curve.GetLength())}, {"position", Value(frame.Position)},
                {"tangent", Value(frame.Tangent)}, {"point_count", Number(comp.Points.size())}});
        }
        TerrainSurfaceV2 surface;
        std::filesystem::path objPath;
        LoadTerrainSurfaceForEntity(entity, surface, objPath);
        const auto x = std::get<float>(ParseValue(args["x"], PropertyKind::Float));
        const auto z = std::get<float>(ParseValue(args["z"], PropertyKind::Float));
        Require(surface.ContainsLocalXZ(x, z), "INVALID_ARGUMENT", "Outside terrain tiles.");
        return Object({{"height", Number(surface.SampleHeightBilinear(x, z))},
            {"tiles", Number(surface.Chunks.size())}, {"spacing", Number(surface.Spacing)}});
    }

    if (tool == "runtime_get_actions" || tool == "runtime_spawn_vfx" || tool == "runtime_raycast_3d"
        || tool == "runtime_set_spline_following" || tool == "runtime_get_world")
    {
        Require(IsSceneRunning() && m_ActiveScene, "INVALID_STATE", "Start Play first.");
        if (tool == "runtime_get_actions") {
            std::vector<std::string> players;
            for (const auto& player : Scripting::InspectPlayerActions()) {
                std::vector<std::string> actions;
                for (const auto& row : player.Rows)
                    actions.push_back(Object({{"name", Quote(row.Name)}, {"binding", Quote(std::to_string(row.Binding))},
                        {"sequence", Quote(std::to_string(row.Sequence))}, {"x", Number(row.X)}, {"y", Number(row.Y)},
                        {"progress", Number(row.Progress)}, {"flags", Number(row.Flags)}}));
                players.push_back(Object({{"owner", Quote(std::to_string(player.Owner))}, {"slot", Number(player.Slot)},
                    {"gamepad", Number(player.Gamepad)}, {"map", Quote(std::to_string(player.Map))}, {"actions", Array(actions)}}));
            }
            return Object({{"players", Array(players)}});
        }
        if (tool == "runtime_get_world") {
            const auto offset = m_ActiveScene->GetWorldOriginOffset();
            return Object({{"instances", Number(m_ActiveScene->GetSceneInstances().GetActiveInstanceCount())},
                {"origin", Array({Number(offset.x), Number(offset.y), Number(offset.z)})},
                {"time", Number(m_ActiveScene->GetOpenWorldTime())}, {"time_scale", Number(Scene::GetRuntimeTimeScale())}});
        }
        if (tool == "runtime_spawn_vfx") {
            const auto handle = Id(args, "handle");
            const auto position = Vector3Argument(args["position"]);
            const auto seed = args["seed"] ? Id(args, "seed") : 1;
            const auto* meta = AssetManager::Get().GetRegistry().GetMetadata(AssetHandle(handle));
            Require(meta && !meta->IsMissing && meta->Type == AssetType::VisualEffect,
                "INVALID_ASSET", "Expected a registered .tcvfx asset.");
            if (!Renderer3D::GpuParticlesAvailable()) Renderer3D::Init();
            Require(Renderer3D::GpuParticlesAvailable(), "NOT_READY", "GPU particles are unavailable.");
            Require(Vfx::Spawn(*m_ActiveScene, handle, position, seed), "SPAWN_FAILED",
                "Check the graph, imported artifact and particle budget.");
            return "{}";
        }
        if (tool == "runtime_set_spline_following") {
            Require(m_ActiveScene->SetSplineFollowing(Find(m_ActiveScene, args).GetUUID(), args["enabled"].as<bool>()),
                "EDIT_REJECTED", "Expected an active spline follower.");
            return "{}";
        }
        auto* world = m_ActiveScene->GetPhysics3DWorld();
        Require(world != nullptr, "NOT_READY", "No active 3D physics world.");
        const auto direction = Vector3Argument(args["direction"]);
        const auto distance = std::get<float>(ParseValue(args["distance"], PropertyKind::Float));
        Require(glm::length(direction) > 1e-6f && distance > 0 && distance <= 1e6f,
            "INVALID_ARGUMENT", "Expected nonzero direction and distance in (0, 1000000].");
        auto hit = world->Raycast(Vector3Argument(args["origin"]), glm::normalize(direction), distance);
        return hit ? Object({{"hit", "true"}, {"entity_id", Quote(std::to_string(uint64_t(hit->Entity)))},
            {"point", Value(hit->Point)}, {"normal", Value(hit->Normal)}, {"distance", Number(hit->Distance)}})
            : Object({{"hit", "false"}});
    }

    if (tool == "asset_list") {
        const int offset = args["offset"] ? args["offset"].as<int>() : 0;
        const int limit = args["limit"] ? args["limit"].as<int>() : 100;
        Require(offset >= 0 && limit > 0 && limit <= 500, "INVALID_ARGUMENT", "Invalid pagination.");
        std::vector<std::pair<std::string, std::string>> sorted;
        for (const auto& [handle, meta] : AssetManager::Get().GetRegistry().GetAssets())
            sorted.emplace_back(PathToUTF8(meta.FilePath), Object({{"handle", Quote(std::to_string(uint64_t(handle)))},
                {"path", Quote(PathToUTF8(meta.FilePath))}, {"type", Number(static_cast<unsigned>(meta.Type))},
                {"missing", meta.IsMissing ? "true" : "false"}}));
        std::sort(sorted.begin(), sorted.end());
        std::vector<std::string> assets;
        for (size_t i = offset; i < sorted.size() && assets.size() < size_t(limit); ++i) assets.push_back(sorted[i].second);
        return Object({{"assets", Array(assets)}, {"total", std::to_string(sorted.size())}});
    }

    if (tool == "asset_read_text" || tool == "asset_write_text" || tool == "asset_import") {
        const auto path = AssetPath(m_CurrentProject, Text(args, "path"));
        if (tool == "asset_read_text")
            return Object({{"text", Quote(ReadAutomationText(path))}});
        Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play before changing assets.");
        if (tool == "asset_write_text") {
            const auto extension = PathToUTF8(path.extension());
            static const std::set<std::string> extensions{ ".cs", ".glsl", ".json", ".txt", ".csv", ".tcanim", ".tccontroller", ".tctilepalette", ".tcmat", ".obj", ".vert", ".frag", ".tcworld" };
            const auto text = Text(args, "text");
            if (AutomationAssets::Supports(extension)) {
                std::string diagnostic;
                Require(AutomationAssets::Check(extension, text, diagnostic), "INVALID_ASSET", diagnostic);
            } else Require(extensions.contains(extension), "INVALID_ARGUMENT", "Unsupported text asset extension.");
            if (std::filesystem::exists(path))
                Require(args["expected_text"] && ReadAutomationText(path) == Text(args, "expected_text"),
                    "ASSET_CHANGED", "Provide expected_text matching the existing source before replacing it.");
            else Require(!args["expected_text"], "ASSET_CHANGED", "Asset no longer exists.");
            std::string error;
            Require(FileSystem::WriteFileAtomically(path, text, error), "WRITE_FAILED", error);
        }
        const auto handle = AssetManager::Get().ImportAsset(path);
        Require(uint64_t(handle) != 0, "IMPORT_FAILED", "Could not register asset.");
        if (tool == "asset_import")
            return Object({{"handle", Quote(std::to_string(uint64_t(handle)))}, {"sub_assets", SubAssetsJson(handle)}});
        return Object({{"handle", Quote(std::to_string(uint64_t(handle)))}});
    }

    if (tool == "asset_set_import_settings" || tool == "asset_move" || tool == "asset_delete") {
        Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play before changing assets.");
        const auto handle = AssetHandle(Id(args, "handle"));
        if (tool == "asset_move") {
            const bool currentScene = handle == GetSavedEditorSceneHandle();
            const auto destination = AssetPath(m_CurrentProject, Text(args, "path"));
            Require(AssetManager::Get().MoveAsset(handle, destination), "MOVE_FAILED", "Asset move rejected.");
            if (currentScene) {
                m_EditorScenePath = destination;
                m_ContentBrowserPanel.SetActiveScenePath(destination);
            }
        } else if (tool == "asset_delete") {
            Require(handle != GetSavedEditorSceneHandle(), "DELETE_FAILED", "Open a different scene before deleting the current scene asset.");
            Require(AssetManager::Get().DeleteAsset(handle, false), "DELETE_FAILED", "Asset missing, referenced, or deletion rejected.");
        } else {
            Require(args["settings"].IsMap(), "INVALID_ARGUMENT", "settings must be a string map.");
            AssetImportSettings settings;
            for (const auto& item : args["settings"]) settings[item.first.as<std::string>()] = item.second.as<std::string>();
            Require(AssetManager::Get().SetImportSettings(handle, settings), "IMPORT_FAILED", "Import settings rejected.");
        }
        return "{}";
    }

    if (tool == "build_get_settings" || tool == "build_set_scenes" || tool == "build_player") {
        Require(bool(m_CurrentProject), "PROJECT_REQUIRED", "Open a project first.");
        if (tool == "build_set_scenes") {
            Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play first.");
            Require(args["scenes"].IsSequence() && args["scenes"].size() <= 256, "INVALID_ARGUMENT", "scenes must be an array of at most 256 objects.");
            BuildSettings settings;
            for (const auto& item : args["scenes"]) {
                const auto handle = AssetHandle(Id(item, "handle"));
                const auto* meta = AssetManager::Get().GetRegistry().GetMetadata(handle);
                Require(meta && !meta->IsMissing && meta->Type == AssetType::Scene, "INVALID_ARGUMENT", "Build scene must be a live scene asset.");
                settings.Scenes.push_back({handle, item["enabled"] ? item["enabled"].as<bool>() : true, meta->FilePath});
            }
            Require(m_CurrentProject->SetBuildSettings(settings), "SAVE_FAILED", "Build settings rejected.");
        }
        if (tool == "build_player") {
            Require(!m_EditorScenePath.empty(), "SCENE_PATH_REQUIRED", "Use scene_save_as before building.");
            m_BuildState.DevelopmentBuild = args["development"] && args["development"].as<bool>();
            Require(m_Build.BuildPlayer(false), "BUILD_FAILED", m_BuildState.PlayerBuildStatus);
            const std::string res = Object({{"status", Quote(m_BuildState.PlayerBuildStatus)}, {"output_directory", Quote(m_BuildState.PlayerOutputDirectory)}});
            const std::string jobId = m_AutomationJobs.RecordCompleted("build_player", "Build Player", res, m_BuildState.PlayerBuildStatus);
            return Object({{"status", Quote(m_BuildState.PlayerBuildStatus)}, {"output_directory", Quote(m_BuildState.PlayerOutputDirectory)}, {"job_id", Quote(jobId)}});
        }
        const auto& settings = m_CurrentProject->GetBuildSettings();
        std::vector<std::string> scenes;
        for (const auto& scene : settings.Scenes) scenes.push_back(Object({
            {"handle", Quote(std::to_string(uint64_t(scene.Handle)))}, {"enabled", scene.Enabled ? "true" : "false"}, {"path", Quote(PathToUTF8(scene.PathHint))}}));
        return Object({{"entry_scene", Quote(std::to_string(uint64_t(settings.EntrySceneHandle)))}, {"scenes", Array(scenes)}});
    }

    if (tool == "prefab_get_overrides") {
        std::vector<std::string> paths, values;
        std::string error;
        Require(PrefabLinkedInstance::GetOverridePaths(m_ActiveScene, Find(m_ActiveScene, args).GetUUID(), paths, error), "EDIT_REJECTED", error);
        for (const auto& path : paths) values.push_back(Quote(path));
        return Object({{"paths", Array(values)}});
    }

    if (tool == "prefab_action") {
        Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play first.");
        const auto action = Text(args, "action");
        const int code = action == "apply" ? 2 : action == "unpack" ? 3 : action == "apply_property" ? 5 : action == "revert_property" ? 6 : -1;
        Require(code >= 0, "INVALID_ARGUMENT", "Unknown prefab action.");
        const UUID target(code >= 5 ? Id(args, "target_id") : 0);
        const UUID component(code >= 5 ? Id(args, "component_id") : 0);
        const UUID property(code >= 5 ? Id(args, "property_id") : 0);
        std::string error;
        Require(ApplyPrefabAction(Find(m_EditorScene, args), code, target, component, property, error), "EDIT_REJECTED", error);
        return "{}";
    }

    if (tool == "prefab_save") {
        Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play first.");
        const auto path = AssetPath(m_CurrentProject, Text(args, "path"));
        Require(path.extension() == ".tcprefab" && !std::filesystem::exists(path), "INVALID_ARGUMENT", "Expected a new .tcprefab asset path.");
        AssetHandle handle{0};
        Require(PrefabArchiveCodec::SaveSubtree(m_EditorScene, Find(m_EditorScene, args), path, &handle), "SAVE_FAILED", "Could not save prefab.");
        return Object({{"handle", Quote(std::to_string(uint64_t(handle)))}});
    }

    if (tool == "profiler_set_recording") {
        m_AutomationCapturing = args["enabled"].as<bool>();
        FrameProfiler::Get().SetRecording(m_AutomationCapturing);
        return "{}";
    }

    if (tool == "profiler_get_frames") {
        std::vector<std::string> frames;
        for (const auto& frame : FrameProfiler::Get().Summaries()) frames.push_back(Object({
            {"id", Quote(std::to_string(frame.ID))}, {"cpu_ms", Number(frame.CpuMilliseconds)},
            {"gpu_ms", Number(frame.GpuMilliseconds)}, {"draw_calls", Number(frame.DrawCalls)},
            {"texture_bytes", Quote(std::to_string(frame.Resources.TextureBytes))}}));
        return Object({{"frames", Array(frames)}});
    }

    if (tool == "component_get_schema") {
        std::vector<std::string> components;
        for (const auto& descriptor : ComponentRegistry::Get().GetDescriptors())
            components.push_back(DescribeComponentSchema(descriptor));
        return Object({{"components", Array(components)}});
    }

    if (tool == "console_get_entries") {
        const auto after = args["after"] ? Id(args, "after") : 0;
        const int limit = args["limit"] ? args["limit"].as<int>() : 100;
        Require(limit > 0 && limit <= 500, "INVALID_ARGUMENT", "limit must be 1..500.");
        std::vector<std::string> entries;
        for (const auto& item : m_ConsolePanel.Snapshot())
            if (item.Sequence > after && entries.size() < static_cast<size_t>(limit))
                entries.push_back(Object({{"sequence", Quote(std::to_string(item.Sequence))},
                    {"severity", std::to_string(static_cast<int>(item.Severity))}, {"source", Quote(item.Source)},
                    {"code", Quote(item.Code)}, {"message", Quote(item.Text)}, {"file", Quote(PathToUTF8(item.File))},
                    {"line", std::to_string(item.Line)}, {"stack", Quote(item.StackTrace)}}));
        return Object({{"entries", Array(entries)}});
    }

    // ==================== ACTIVE SCENE TOOLS & STAGED EDITS ====================
    Require(bool(m_ActiveScene), "NO_SCENE", "Open a scene first.");
    const Ref<Scene> targetReadScene = (m_AutomationTransaction.Active && m_SceneState == SceneState::Edit)
        ? m_AutomationTransaction.StagedScene : m_ActiveScene;

    if (tool == "entity_get") return EntityInfo(targetReadScene, Find(targetReadScene, args), true);
    if (tool == "scene_get_tree") {
        const int offset = args["offset"] ? args["offset"].as<int>() : 0;
        const int limit = args["limit"] ? args["limit"].as<int>() : 100;
        Require(offset >= 0 && limit > 0 && limit <= 500, "INVALID_ARGUMENT", "Invalid pagination.");
        auto ids = targetReadScene->GetRootEntityUUIDs();
        std::vector<std::string> entities;
        for (size_t i = 0; i < ids.size(); ++i) {
            auto entity = targetReadScene->FindEntityByUUID(ids[i]);
            auto children = targetReadScene->GetChildrenUUIDs(entity);
            ids.insert(ids.end(), children.begin(), children.end());
            if (i >= static_cast<size_t>(offset) && entities.size() < static_cast<size_t>(limit))
                entities.push_back(EntityInfo(targetReadScene, entity, false));
        }
        return Object({{"entities", Array(entities)}, {"total", std::to_string(ids.size())}, {"scene_version", Quote(revision())}});
    }

    if (spec->IsSceneEdit) {
        Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play before editing the authoring scene.");
        if (m_AutomationTransaction.Active) {
            ComponentMutationPhaseScope phase(ComponentMutationPhase::Validation);
            std::string res = ::TomCat::Edit(m_AutomationTransaction.StagedScene, m_CurrentProject, tool, args, m_ScriptMetadata);
            ++m_AutomationTransaction.OperationCount;
            m_AutomationTransaction.ExecutedTools.push_back(tool);
            return res;
        }
        Ref<Scene> staged;
        std::string data;
        {
            ComponentMutationPhaseScope phase(ComponentMutationPhase::Validation);
            staged = Scene::Copy(m_EditorScene);
            Require(bool(staged), "EDIT_REJECTED", "Could not stage scene.");
            data = ::TomCat::Edit(staged, m_CurrentProject, tool, args, m_ScriptMetadata);
        }
        std::string error;
        Require(PublishStagedScene(staged, tool, error), "EDIT_REJECTED", error);
        outMutatedScene = true;
        return data;
    }

    if (tool == "editor_play") {
        Require(m_SceneState == SceneState::Edit, "INVALID_STATE", "Play requires Edit mode.");
        Require(!m_AutomationTransaction.Active, "TRANSACTION_ACTIVE", "Commit or roll back the active transaction before Play.");
        OnScenePlay(true);
        Require(IsSceneRunning(), "PLAY_FAILED", "Play was rejected; read console_get_entries for diagnostics.");
        return "{}";
    }
    if (tool == "editor_pause") {
        Require(IsSceneRunning(), "INVALID_STATE", "Pause requires Play mode.");
        if (m_SceneState == SceneState::Play) OnScenePause();
        return "{}";
    }
    if (tool == "editor_step") {
        Require(m_SceneState == SceneState::Pause, "INVALID_STATE", "Pause before stepping.");
        Require(!m_StepRequested, "EDITOR_BUSY", "A manual Step is already pending.");
        m_GameFramebuffer->Bind();
        try { m_ActiveScene->OnRuntimeStep(); }
        catch (...) { m_GameFramebuffer->Unbind(); throw; }
        m_GameFramebuffer->Unbind();
        CommitRuntimeSceneTransition();
        return Object({{"advanced_seconds", Number(Scene::FixedRuntimeTimestep)}});
    }
    if (tool == "editor_stop") { OnSceneStop(); return "{}"; }

    Require(m_SceneState == SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play first.");
    if (tool == "scene_save") {
        Require(!m_EditorScenePath.empty(), "SCENE_PATH_REQUIRED", "Use Editor Save As once before automation saves this scene.");
        Require(SerializeScene(m_EditorScene, m_EditorScenePath), "SAVE_FAILED", "Scene could not be saved.");
        MarkCurrentSceneSaved();
        return "{}";
    }
    if (tool == "history_undo") { Require(UndoScene(), "UNDO_UNAVAILABLE", "No undo entry available."); return "{}"; }
    if (tool == "history_redo") { Require(RedoScene(), "REDO_UNAVAILABLE", "No redo entry available."); return "{}"; }

    throw Failure("UNKNOWN_TOOL", "Unhandled automation tool: " + tool);
}

std::string EditorLayer::ExecuteAutomation(const std::string& request)
{
    std::string requestId;
    bool remember = false;
    std::string response;
    try
    {
        const auto root = YAML::Load(request);
        Require(root.IsMap(), "INVALID_ARGUMENT", "Expected request object.");
        const auto tool = Text(root, "tool");
        const auto args = root["arguments"];
        Require(args.IsMap(), "INVALID_ARGUMENT", "arguments must be an object.");

        const auto* spec = AutomationRegistry::Get().Find(tool);
        Require(spec != nullptr, "UNKNOWN_TOOL", "Unknown automation tool: " + tool);
        ValidateToolArgsAgainstRegistry(*spec, args);

        Require(!IsProjectOpenInProgress() || tool == "editor_get_status"
            || tool == "automation_get_capabilities" || tool == "engine_get_info"
            || tool == "capability_list" || tool == "tool_search" || tool == "tool_get_schema"
            || tool == "job_list" || tool == "job_get_status" || tool == "project_open",
            "EDITOR_BUSY", "Wait for project_open_pending to become false before accessing project data.");

        const bool readOnly = spec->ReadOnly;
        if (m_AutomationObservedScene != m_ActiveScene.get()) {
            m_AutomationObservedScene = m_ActiveScene.get();
            ++m_AutomationSceneEpoch;
        }
        auto revision = [&]() { return std::to_string(m_AutomationSceneEpoch) + ":" + std::to_string(m_SceneHistory.GetCurrentStateId()); };
        const auto project = m_CurrentProject ? PathToUTF8(m_CurrentProject->GetProjectPath()) : "";

        static const std::set<std::string> ProjectOptionalTools{
            "editor_get_status", "automation_get_capabilities", "engine_get_info",
            "capability_list", "tool_search", "tool_get_schema", "component_get_schema",
            "component_list", "component_describe", "graphics_get_capabilities",
            "audio_get_status", "job_list", "job_get_status", "job_get_progress",
            "job_get_result", "job_get_logs", "project_create", "project_open"
        };
        if (!ProjectOptionalTools.contains(tool)) {
            Require(root["project"] && !project.empty(), "PROJECT_REQUIRED", "Bind the client to the open .tcproj file.");
            std::error_code error;
            Require(std::filesystem::equivalent(UTF8ToPath(Text(root, "project")), m_CurrentProject->GetProjectPath(), error)
                && !error, "PROJECT_MISMATCH", "The Editor has a different project open.");
        }

        if (!readOnly) {
            Require(Text(root, "session_id") == m_AutomationSession, "SESSION_MISMATCH", "Editor restarted; reconnect before writing.");
            requestId = Text(root, "request_id");
            Require(!requestId.empty() && requestId.size() <= 128, "INVALID_ARGUMENT", "request_id must contain 1..128 bytes.");
            if (auto found = m_AutomationResponses.find(requestId); found != m_AutomationResponses.end()) {
                Require(found->second.first == request, "REQUEST_ID_REUSED", "Reuse an ID only with the identical request body.");
                return found->second.second;
            }
            Require(!m_AutomationSeenRequests.contains(requestId), "REQUEST_EXPIRED",
                "The cached response expired; inspect current state instead of replaying this write.");
            Require(m_AutomationSeenRequests.size() < 65536, "SESSION_LIMIT",
                "This automation session reached its write limit. Save and restart the Editor.");
            remember = true;
            Require(Text(root, "scene_version") == revision(), "SCENE_CHANGED", "Read scene state again before editing.");
            Require(!m_SceneHistory.HasActiveTransaction() && !m_PendingUnsavedAction && !m_OpenRecoveryModal,
                "EDITOR_BUSY", "Complete the active editor interaction or dialog first.");
        }

        bool mutated = false;
        const std::string data = DispatchAutomationTool(tool, args, mutated);
        response = Object({{"ok", "true"}, {"data", data}});
    }
    catch (const Failure& failure) { response = Error(failure.Code, failure.what()); }
    catch (const YAML::Exception& failure) { response = Error("INVALID_ARGUMENT", failure.what()); }
    catch (const std::exception& failure) { response = Error("INTERNAL_ERROR", failure.what()); }

    if (remember) {
        m_AutomationSeenRequests.insert(requestId);
        m_AutomationResponses.emplace(requestId, std::make_pair(request, response));
        m_AutomationResponseOrder.push_back(requestId);
        if (m_AutomationResponseOrder.size() > 256) {
            m_AutomationResponses.erase(m_AutomationResponseOrder.front());
            m_AutomationResponseOrder.pop_front();
        }
    }
    return response;
}

} // namespace TomCat
