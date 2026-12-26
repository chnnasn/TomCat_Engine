#include "AutomationContext.h"
#include "TomCat/Debug/FrameProfiler.h"
#include "TomCat/Gameplay/Navigation.h"
#include "TomCat/RHI/RenderDevice.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "TomCat/Scene/Components.h"
#include <cmath>
#include <set>

namespace TomCat {
namespace {
using namespace AutomationDetail;
using namespace AutomationJson;

std::string Issue(const std::string& severity, const std::string& code, const std::string& message,
    const std::string& entityId = "", const std::string& assetHandle = "")
{
    return Object({
        {"severity", Quote(severity)},
        {"code", Quote(code)},
        {"message", Quote(message)},
        {"entity_id", entityId.empty() ? "null" : Quote(entityId)},
        {"asset_handle", assetHandle.empty() ? "null" : Quote(assetHandle)}
    });
}

std::vector<Entity> CollectAllEntities(const Ref<Scene>& scene) {
    std::vector<Entity> result;
    if (!scene) return result;
    auto ids = scene->GetRootEntityUUIDs();
    for (size_t i = 0; i < ids.size(); ++i) {
        auto entity = scene->FindEntityByUUID(ids[i]);
        if (!entity) continue;
        result.push_back(entity);
        auto children = scene->GetChildrenUUIDs(entity);
        ids.insert(ids.end(), children.begin(), children.end());
    }
    return result;
}

} // namespace

std::string AutomationBridge::ExecuteDiagnosticsTool(
    EditorLayer& editor, const std::string& tool, const YAML::Node& args, bool& handled)
{
    handled = true;
    auto& registry = AssetManager::Get().GetRegistry();

    if (tool == "project_validate") {
        Require(bool(editor.m_CurrentProject), "PROJECT_REQUIRED", "Open a project first.");
        std::vector<std::string> issues;
        const auto& build = editor.m_CurrentProject->GetBuildSettings();
        if (build.Scenes.empty()) {
            issues.push_back(Issue("warning", "NO_BUILD_SCENES", "Build settings contain no scenes."));
        } else {
            bool anyEnabled = false;
            for (const auto& s : build.Scenes) {
                if (s.Enabled) anyEnabled = true;
                const auto* meta = registry.GetMetadata(s.Handle);
                if (!meta || meta->IsMissing)
                    issues.push_back(Issue("error", "MISSING_BUILD_SCENE", "Build scene asset is missing: " + PathToUTF8(s.PathHint), "", std::to_string(uint64_t(s.Handle))));
            }
            if (!anyEnabled)
                issues.push_back(Issue("error", "NO_ENABLED_BUILD_SCENE", "No enabled build scene is configured."));
        }
        size_t missingAssets = 0;
        for (const auto& [handle, meta] : registry.GetAssets()) {
            if (meta.IsMissing) {
                ++missingAssets;
                issues.push_back(Issue("error", "MISSING_ASSET", "Asset missing on disk: " + PathToUTF8(meta.FilePath), "", std::to_string(uint64_t(handle))));
            }
        }
        editor.UpdateScriptCompilation(Timestep(0.0f));
        const unsigned compileState = static_cast<unsigned>(editor.m_ScriptCompiler.GetState());
        if (compileState == 4u) {
            issues.push_back(Issue("error", "SCRIPT_COMPILE_FAILED", "C# script compilation failed; call script_get_diagnostics."));
        } else if (compileState == 1u) {
            issues.push_back(Issue("warning", "SCRIPTS_DIRTY", "C# scripts have uncompiled changes."));
        }
        const auto& settings = editor.m_CurrentProject->GetSettings();
        for (int i = 0; i < 16; ++i) {
            for (int j = i + 1; j < 16; ++j) {
                const bool ij = (settings.Physics2D.CollisionMasks[i] & (1u << j)) != 0;
                const bool ji = (settings.Physics2D.CollisionMasks[j] & (1u << i)) != 0;
                if (ij != ji) {
                    issues.push_back(Issue("error", "ASYMMETRIC_COLLISION_MASK",
                        "Collision mask mismatch between layers " + std::to_string(i) + " and " + std::to_string(j)));
                }
            }
        }
        size_t errorCount = 0;
        for (const auto& i : issues) if (i.find("\"error\"") != std::string::npos) ++errorCount;
        return Object({
            {"valid", errorCount == 0 ? "true" : "false"},
            {"error_count", Number(errorCount)},
            {"issue_count", Number(issues.size())},
            {"missing_asset_count", Number(missingAssets)},
            {"issues", Array(issues)}
        });
    }

    if (tool == "scene_validate") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        std::vector<std::string> issues;
        auto entities = CollectAllEntities(editor.m_ActiveScene);
        size_t cameraCount = 0;
        size_t lightCount = 0;
        for (auto entity : entities) {
            const std::string eid = std::to_string(uint64_t(entity.GetUUID()));
            if (entity.HasComponent<Transform>()) {
                const auto& t = entity.ReadComponent<Transform>();
                auto finite3 = [](const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
                if (!finite3(t._Translation) || !finite3(t._Rotation) || !finite3(t._Scale))
                    issues.push_back(Issue("error", "NON_FINITE_TRANSFORM", "Entity has NaN/Inf transform: " + entity.GetName(), eid));
            }
            if (entity.HasComponent<C_Camera>()) ++cameraCount;
            if (entity.HasComponent<Light3D>() || entity.HasComponent<Light2D>()) ++lightCount;
            for (const auto& desc : ComponentRegistry::Get().GetDescriptors()) {
                if (!desc.Has || !desc.Has(entity)) continue;
                for (const auto& prop : desc.Properties) {
                    if (!prop.AssetReference || !prop.Get) continue;
                    const auto val = prop.Get(entity);
                    if (const auto* handleVal = std::get_if<uint64_t>(&val); handleVal && *handleVal != 0) {
                        const auto* meta = registry.GetMetadata(AssetHandle(*handleVal));
                        if (!meta || meta->IsMissing) {
                            issues.push_back(Issue("error", "BROKEN_ASSET_REF",
                                entity.GetName() + "." + desc.StableName + "." + prop.StableName + " references missing asset.",
                                eid, std::to_string(*handleVal)));
                        }
                    }
                }
            }
        }
        if (cameraCount == 0)
            issues.push_back(Issue("warning", "NO_CAMERA", "Active scene has no Camera component."));
        if (lightCount == 0)
            issues.push_back(Issue("info", "NO_LIGHTS", "Active scene has no explicit Light2D or Light3D components."));
        size_t errorCount = 0;
        for (const auto& i : issues) if (i.find("\"error\"") != std::string::npos) ++errorCount;
        return Object({
            {"valid", errorCount == 0 ? "true" : "false"},
            {"entity_count", Number(entities.size())},
            {"camera_count", Number(cameraCount)},
            {"light_count", Number(lightCount)},
            {"error_count", Number(errorCount)},
            {"issues", Array(issues)}
        });
    }

    if (tool == "asset_find_missing") {
        Require(bool(editor.m_CurrentProject), "PROJECT_REQUIRED", "Open a project first.");
        std::vector<std::string> missingRegistry;
        for (const auto& [handle, meta] : registry.GetAssets()) {
            if (meta.IsMissing) {
                missingRegistry.push_back(Object({
                    {"handle", Quote(std::to_string(uint64_t(handle)))},
                    {"path", Quote(PathToUTF8(meta.FilePath))},
                    {"type", Quote(AssetTypeToString(meta.Type))}
                }));
            }
        }
        std::vector<std::string> brokenSceneRefs;
        if (editor.m_ActiveScene) {
            for (auto entity : CollectAllEntities(editor.m_ActiveScene)) {
                for (const auto& desc : ComponentRegistry::Get().GetDescriptors()) {
                    if (!desc.Has || !desc.Has(entity)) continue;
                    for (const auto& prop : desc.Properties) {
                        if (!prop.AssetReference || !prop.Get) continue;
                        const auto val = prop.Get(entity);
                        if (const auto* h = std::get_if<uint64_t>(&val); h && *h != 0) {
                            const auto* meta = registry.GetMetadata(AssetHandle(*h));
                            if (!meta || meta->IsMissing) {
                                brokenSceneRefs.push_back(Object({
                                    {"entity_id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
                                    {"entity_name", Quote(entity.GetName())},
                                    {"component", Quote(desc.StableName)},
                                    {"property", Quote(prop.StableName)},
                                    {"handle", Quote(std::to_string(*h))}
                                }));
                            }
                        }
                    }
                }
            }
        }
        return Object({
            {"missing_assets", Array(missingRegistry)},
            {"broken_scene_references", Array(brokenSceneRefs)}
        });
    }

    if (tool == "asset_find_references") {
        Require(bool(editor.m_CurrentProject), "PROJECT_REQUIRED", "Open a project first.");
        const AssetHandle handle(Id(args, "handle"));
        const auto& result = editor.m_ReferenceIndex.Query(
            handle, AssetManager::Get(), editor.m_ActiveScene.get(),
            editor.m_SceneHistory.GetCurrentStateId());
        auto encodeEdges = [](const std::vector<ReferenceViewerEdge>& edges) {
            std::vector<std::string> out;
            for (const auto& e : edges) {
                out.push_back(Object({
                    {"asset_handle", Quote(std::to_string(uint64_t(e.Asset)))},
                    {"asset_type", Quote(AssetTypeToString(e.Type))},
                    {"file_path", Quote(PathToUTF8(e.FilePath))},
                    {"property_path", Quote(e.PropertyPath)},
                    {"entity_id", uint64_t(e.EntityId) ? Quote(std::to_string(uint64_t(e.EntityId))) : "null"},
                    {"entity_path", Quote(e.EntityPath)},
                    {"missing", e.IsMissing ? "true" : "false"}
                }));
            }
            return Array(out);
        };
        return Object({
            {"handle", Quote(std::to_string(uint64_t(result.TargetAsset)))},
            {"type", Quote(AssetTypeToString(result.TargetType))},
            {"path", Quote(PathToUTF8(result.TargetPath))},
            {"dependencies_verified", result.DependenciesVerified ? "true" : "false"},
            {"used_by", encodeEdges(result.UsedBy)},
            {"depends_on", encodeEdges(result.DependsOn)}
        });
    }

    if (tool == "script_get_diagnostics") {
        Require(bool(editor.m_CurrentProject), "PROJECT_REQUIRED", "Open a project first.");
        editor.UpdateScriptCompilation(Timestep(0.0f));
        const int minSev = args["severity_min"] ? args["severity_min"].as<int>() : 2;
        const size_t limit = args["limit"] ? args["limit"].as<size_t>() : 200u;
        std::vector<std::string> entries;
        for (const auto& item : editor.m_ConsolePanel.Snapshot()) {
            if (static_cast<int>(item.Severity) < minSev) continue;
            if (entries.size() >= limit) break;
            entries.push_back(Object({
                {"sequence", Quote(std::to_string(item.Sequence))},
                {"severity", Number(static_cast<int>(item.Severity))},
                {"source", Quote(item.Source)},
                {"code", Quote(item.Code)},
                {"message", Quote(item.Text)},
                {"file", Quote(PathToUTF8(item.File))},
                {"line", Number(item.Line)}
            }));
        }
        static const char* states[] = {"unconfigured", "dirty", "building", "succeeded", "failed"};
        return Object({
            {"compile_state", Quote(states[static_cast<unsigned>(editor.m_ScriptCompiler.GetState())])},
            {"current", editor.m_ScriptCompiler.IsCurrentSourceBuilt() ? "true" : "false"},
            {"building", editor.m_ScriptCompiler.IsCompileInProgress() ? "true" : "false"},
            {"diagnostics", Array(entries)}
        });
    }

    if (tool == "physics_validate") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        std::vector<std::string> issues;
        size_t bodies3D = 0, colliders3D = 0, bodies2D = 0;
        for (auto entity : CollectAllEntities(editor.m_ActiveScene)) {
            const std::string eid = std::to_string(uint64_t(entity.GetUUID()));
            if (entity.HasComponent<Rigidbody3D>()) {
                ++bodies3D;
                const auto& rb = entity.ReadComponent<Rigidbody3D>();
                if (rb.Type == Rigidbody3D::BodyType::Dynamic && rb.Mass <= 0.0f)
                    issues.push_back(Issue("error", "INVALID_MASS", "Dynamic Rigidbody3D has non-positive mass: " + entity.GetName(), eid));
            }
            if (entity.HasComponent<BoxCollider3D>()) {
                ++colliders3D;
                const auto& c = entity.ReadComponent<BoxCollider3D>();
                if (c.Size.x <= 0.0f || c.Size.y <= 0.0f || c.Size.z <= 0.0f)
                    issues.push_back(Issue("error", "INVALID_COLLIDER_SIZE", "BoxCollider3D has non-positive size: " + entity.GetName(), eid));
            }
            if (entity.HasComponent<SphereCollider3D>()) {
                ++colliders3D;
                if (entity.ReadComponent<SphereCollider3D>().Radius <= 0.0f)
                    issues.push_back(Issue("error", "INVALID_COLLIDER_RADIUS", "SphereCollider3D has non-positive radius: " + entity.GetName(), eid));
            }
            if (entity.HasComponent<CapsuleCollider3D>()) {
                ++colliders3D;
                const auto& c = entity.ReadComponent<CapsuleCollider3D>();
                if (c.Radius <= 0.0f || c.Height <= 0.0f)
                    issues.push_back(Issue("error", "INVALID_CAPSULE", "CapsuleCollider3D has invalid dimensions: " + entity.GetName(), eid));
            }
            if (entity.HasComponent<TerrainCollider>()) {
                if (!entity.HasComponent<Terrain>() || uint64_t(entity.ReadComponent<Terrain>().Data) == 0)
                    issues.push_back(Issue("error", "TERRAIN_COLLIDER_MISSING_SURFACE", "TerrainCollider requires Terrain with assigned Data.", eid));
            }
            if (entity.HasComponent<Rigidbody2D>()) ++bodies2D;
        }
        size_t errors = 0;
        for (const auto& i : issues) if (i.find("\"error\"") != std::string::npos) ++errors;
        return Object({
            {"valid", errors == 0 ? "true" : "false"},
            {"bodies_3d", Number(bodies3D)},
            {"colliders_3d", Number(colliders3D)},
            {"bodies_2d", Number(bodies2D)},
            {"issues", Array(issues)}
        });
    }

    if (tool == "navigation_validate") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        AgentProfile profile;
        if (args["radius"]) profile.Radius = args["radius"].as<float>();
        if (args["height"]) profile.Height = args["height"].as<float>();
        if (args["climb"]) profile.Climb = args["climb"].as<float>();
        if (args["slope"]) profile.Slope = args["slope"].as<float>();
        const auto geo = NavigationGeometry::FromScene(*editor.m_ActiveScene);
        std::vector<std::string> issues;
        bool baked = false;
        if (geo.Vertices.empty() || geo.Indices.empty()) {
            issues.push_back(Issue("warning", "NO_WALKABLE_GEOMETRY", "No static box colliders found for NavigationMesh bake."));
        } else {
            NavigationMesh probe;
            baked = probe.Bake(geo, profile);
            if (!baked) {
                issues.push_back(Issue("error", "NAVMESH_BAKE_FAILED", "NavigationMesh::Bake failed for the active scene geometry and agent profile."));
            }
        }
        return Object({
            {"valid", (baked && issues.empty()) ? "true" : "false"},
            {"baked", baked ? "true" : "false"},
            {"vertex_count", Number(geo.Vertices.size() / 3)},
            {"triangle_count", Number(geo.Indices.size() / 3)},
            {"issues", Array(issues)}
        });
    }

    if (tool == "rendering_validate") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        std::vector<std::string> issues;
        size_t meshes = 0, lights3D = 0, envs = 0, probes = 0, cameras = 0;
        for (auto entity : CollectAllEntities(editor.m_ActiveScene)) {
            const std::string eid = std::to_string(uint64_t(entity.GetUUID()));
            if (entity.HasComponent<C_Camera>()) ++cameras;
            if (entity.HasComponent<Light3D>()) ++lights3D;
            if (entity.HasComponent<Environment3D>()) ++envs;
            if (entity.HasComponent<ReflectionProbeComponent>()) ++probes;
            if (entity.HasComponent<MeshComponent>()) {
                ++meshes;
                const auto& m = entity.ReadComponent<MeshComponent>();
                if (m.PrimitiveType == 0 && uint64_t(m.MeshHandle) == 0) {
                    issues.push_back(Issue("warning", "EMPTY_MESH_COMPONENT", "MeshComponent has neither primitive nor MeshHandle: " + entity.GetName(), eid));
                } else if (uint64_t(m.MeshHandle) != 0) {
                    const auto* meta = registry.GetMetadata(m.MeshHandle);
                    if (!meta || meta->IsMissing)
                        issues.push_back(Issue("error", "MISSING_MESH_ASSET", "MeshHandle missing on " + entity.GetName(), eid, std::to_string(uint64_t(m.MeshHandle))));
                }
            }
        }
        if (cameras == 0) issues.push_back(Issue("warning", "NO_CAMERA", "No camera present in scene."));
        if (meshes > 0 && lights3D == 0 && envs == 0)
            issues.push_back(Issue("warning", "UNLIT_3D_SCENE", "3D meshes exist without Light3D or Environment3D."));
        const auto& caps = RHI::RenderDevice::Get().Capabilities();
        size_t errors = 0;
        for (const auto& i : issues) if (i.find("\"error\"") != std::string::npos) ++errors;
        return Object({
            {"valid", errors == 0 ? "true" : "false"},
            {"cameras", Number(cameras)},
            {"meshes", Number(meshes)},
            {"lights_3d", Number(lights3D)},
            {"environments", Number(envs)},
            {"reflection_probes", Number(probes)},
            {"device", Quote(caps.Name)},
            {"issues", Array(issues)}
        });
    }

    if (tool == "performance_analyze") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        const auto entities = CollectAllEntities(editor.m_ActiveScene);
        size_t shadowLights = 0, foliageInstances = 0, meshes = 0;
        for (auto entity : entities) {
            if (entity.HasComponent<Light3D>() && entity.ReadComponent<Light3D>().CastShadows) ++shadowLights;
            if (entity.HasComponent<MeshComponent>()) ++meshes;
            if (entity.HasComponent<FoliageComponent>()) {
                auto f = entity.ReadComponent<FoliageComponent>();
                f.EnsureInstancesDecoded();
                foliageInstances += f.Instances.size();
            }
        }
        const auto frames = FrameProfiler::Get().Summaries();
        double avgCpu = 0.0, avgGpu = 0.0, peakCpu = 0.0;
        uint64_t peakDraws = 0, maxTexBytes = 0;
        for (const auto& f : frames) {
            avgCpu += f.CpuMilliseconds;
            avgGpu += f.GpuMilliseconds;
            peakCpu = std::max(peakCpu, f.CpuMilliseconds);
            peakDraws = std::max<uint64_t>(peakDraws, f.DrawCalls);
            maxTexBytes = std::max(maxTexBytes, f.Resources.TextureBytes);
        }
        if (!frames.empty()) {
            avgCpu /= static_cast<double>(frames.size());
            avgGpu /= static_cast<double>(frames.size());
        }
        std::vector<std::string> recommendations;
        if (shadowLights > 4) recommendations.push_back(Quote("Reduce shadow-casting 3D lights (" + std::to_string(shadowLights) + " active)."));
        if (meshes > 200) recommendations.push_back(Quote("Consider baking HLOD proxies via hlod_bake for " + std::to_string(meshes) + " static meshes."));
        if (peakCpu > 16.6) recommendations.push_back(Quote("Peak CPU frame time exceeds 16.6ms (60 FPS budget)."));
        if (frames.empty()) recommendations.push_back(Quote("Enable profiler_set_recording to capture live GPU/CPU frame metrics."));

        return Object({
            {"entity_count", Number(entities.size())},
            {"mesh_count", Number(meshes)},
            {"shadow_light_count", Number(shadowLights)},
            {"foliage_instance_count", Number(foliageInstances)},
            {"captured_frames", Number(frames.size())},
            {"avg_cpu_ms", Number(avgCpu)},
            {"peak_cpu_ms", Number(peakCpu)},
            {"avg_gpu_ms", Number(avgGpu)},
            {"peak_draw_calls", Number(peakDraws)},
            {"max_texture_bytes", Quote(std::to_string(maxTexBytes))},
            {"recommendations", Array(recommendations)}
        });
    }

    handled = false;
    return "{}";
}

} // namespace TomCat
