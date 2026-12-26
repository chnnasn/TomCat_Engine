#include "AutomationContext.h"
#include "TomCat/Renderer/Frustum.h"
#include "TomCat/Scene/Components.h"
#include <ImGuizmo.h>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <limits>

namespace TomCat {
namespace {
using namespace AutomationDetail;
using namespace AutomationJson;

std::string CameraPoseJson(const EditorCamera& cam) {
    return Object({
        {"position", Value(cam.GetPosition())},
        {"focal_point", Value(cam.GetFocalPoint())},
        {"forward", Value(cam.GetForwardDirection())},
        {"pitch", Number(cam.GetPitch())},
        {"yaw", Number(cam.GetYaw())},
        {"distance", Number(cam.GetDistance())},
        {"orthographic", cam.IsOrthographic() ? "true" : "false"},
        {"mode_2d", cam.Is2DMode() ? "true" : "false"}
    });
}

struct RayBoxHit {
    bool Hit = false;
    float Distance = 0.0f;
    glm::vec3 Normal{0.0f, 1.0f, 0.0f};
};

// Ray-OBB intersection by transforming ray into entity local unit box [-0.5, 0.5]^3 (or sphere for PrimitiveType==3).
RayBoxHit IntersectEntityApprox(const glm::vec3& rayOrigin, const glm::vec3& rayDir,
    const glm::mat4& worldTransform, const glm::mat4& invTransform, bool isSphere)
{
    RayBoxHit out;
    const glm::vec3 localOrigin = glm::vec3(invTransform * glm::vec4(rayOrigin, 1.0f));
    const glm::vec3 localDir = glm::vec3(invTransform * glm::vec4(rayDir, 0.0f));
    const float lenSq = glm::dot(localDir, localDir);
    if (lenSq < 1e-12f) return out;

    if (isSphere) {
        const float a = lenSq;
        const float b = 2.0f * glm::dot(localOrigin, localDir);
        const float c = glm::dot(localOrigin, localOrigin) - 0.25f; // radius 0.5
        const float disc = b * b - 4.0f * a * c;
        if (disc < 0.0f) return out;
        float t = (-b - std::sqrt(disc)) / (2.0f * a);
        if (t < 0.0f) t = (-b + std::sqrt(disc)) / (2.0f * a);
        if (t < 0.0f) return out;
        const glm::vec3 localHit = localOrigin + localDir * t;
        const glm::vec3 worldHit = glm::vec3(worldTransform * glm::vec4(localHit, 1.0f));
        const glm::vec3 worldNorm = glm::normalize(glm::mat3(glm::transpose(invTransform)) * localHit);
        out.Hit = true;
        out.Distance = glm::length(worldHit - rayOrigin);
        out.Normal = worldNorm;
        return out;
    }

    float tMin = -std::numeric_limits<float>::infinity();
    float tMax = std::numeric_limits<float>::infinity();
    int hitAxis = -1;
    float hitSign = 1.0f;
    for (int axis = 0; axis < 3; ++axis) {
        const float o = localOrigin[axis];
        const float d = localDir[axis];
        if (std::abs(d) < 1e-8f) {
            if (o < -0.5f || o > 0.5f) return out;
        } else {
            float t1 = (-0.5f - o) / d;
            float t2 = (0.5f - o) / d;
            float s = -1.0f;
            if (t1 > t2) { std::swap(t1, t2); s = 1.0f; }
            if (t1 > tMin) { tMin = t1; hitAxis = axis; hitSign = s; }
            if (t2 < tMax) tMax = t2;
            if (tMin > tMax) return out;
        }
    }
    const float t = tMin >= 0.0f ? tMin : tMax;
    if (t < 0.0f || hitAxis < 0) return out;
    glm::vec3 localNormal(0.0f);
    localNormal[hitAxis] = hitSign;
    const glm::vec3 localHit = localOrigin + localDir * t;
    const glm::vec3 worldHit = glm::vec3(worldTransform * glm::vec4(localHit, 1.0f));
    glm::vec3 worldNorm = glm::mat3(glm::transpose(invTransform)) * localNormal;
    const float nLen = glm::length(worldNorm);
    out.Hit = true;
    out.Distance = glm::length(worldHit - rayOrigin);
    out.Normal = nLen > 1e-6f ? (worldNorm / nLen) : glm::vec3(0.0f, 1.0f, 0.0f);
    return out;
}

struct RenderableProxy {
    glm::mat4 World;
    glm::mat4 InvWorld;
    bool IsSphere = false;
};

std::vector<RenderableProxy> CollectSceneRayProxies(const Ref<Scene>& scene) {
    std::vector<RenderableProxy> proxies;
    if (!scene) return proxies;
    auto ids = scene->GetRootEntityUUIDs();
    for (size_t i = 0; i < ids.size(); ++i) {
        auto entity = scene->FindEntityByUUID(ids[i]);
        auto children = scene->GetChildrenUUIDs(entity);
        ids.insert(ids.end(), children.begin(), children.end());
        if (!entity.HasComponent<Transform>()) continue;
        if (entity.HasComponent<EditorVisibility>() && entity.ReadComponent<EditorVisibility>().Hidden) continue;
        bool hasGeom = false;
        bool isSphere = false;
        if (entity.HasComponent<MeshComponent>() && entity.ReadComponent<MeshComponent>().Enabled) {
            hasGeom = true;
            isSphere = entity.ReadComponent<MeshComponent>().PrimitiveType == 3;
        } else if (entity.HasComponent<SpriteRenderer>()) {
            hasGeom = true;
        } else if (entity.HasComponent<Terrain>() && entity.ReadComponent<Terrain>().Enabled) {
            hasGeom = true;
        }
        if (!hasGeom) continue;
        const glm::mat4 world = entity.ReadComponent<Transform>().GetTransform();
        const float det = glm::determinant(world);
        if (!std::isfinite(det) || std::abs(det) < 1e-8f) continue;
        proxies.push_back({world, glm::inverse(world), isSphere});
    }
    return proxies;
}

} // namespace

std::string AutomationBridge::ExecuteViewportAndEditorTool(
    EditorLayer& editor, const std::string& tool, const YAML::Node& args, bool& handled)
{
    handled = true;
    if (tool == "viewport_capture") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        const std::string mode = OptionalText(args, "mode", "scene");
        const uint32_t width = args["width"] ? args["width"].as<uint32_t>() : 640u;
        const uint32_t height = args["height"] ? args["height"].as<uint32_t>() : 360u;
        const std::string format = OptionalText(args, "format", "png");
        Require(width >= 16 && height >= 16 && width <= 4096 && height <= 4096,
            "INVALID_ARGUMENT", "Viewport dimensions must be 16..4096.");
        Require(format == "png" || format == "ppm", "INVALID_ARGUMENT", "format must be png or ppm.");

        std::filesystem::path outPath;
        if (args["output_path"] && !args["output_path"].IsNull()) {
            outPath = AssetPath(editor.m_CurrentProject, Text(args, "output_path"));
        } else {
            std::filesystem::path dir;
            EnsureAutomationDirectory(editor.m_CurrentProject, editor.m_AutomationSession, dir);
            static uint64_t captureSeq = 0;
            outPath = dir / ("viewport-" + mode + "-" + std::to_string(++captureSeq) + "." + format);
        }

        std::vector<uint8_t> pixels;
        if (mode == "game") {
            Require(bool(editor.m_GameFramebuffer), "NOT_READY", "Game framebuffer is unavailable.");
            Require(editor.m_GameFramebuffer->Resize(width, height), "RENDER_FAILED", "Game framebuffer resize failed.");
            editor.m_ActiveScene->OnViewportResize(width, height);
            editor.m_GameFramebuffer->Bind();
            try {
                editor.m_ActiveScene->OnRenderRuntime();
                Require(editor.m_GameFramebuffer->ReadColorAttachment(0, pixels), "RENDER_FAILED", "Game capture failed.");
            } catch (...) { editor.m_GameFramebuffer->Unbind(); throw; }
            editor.m_GameFramebuffer->Unbind();
        } else {
            Require(bool(editor.m_Framebuffer), "NOT_READY", "Scene framebuffer is unavailable.");
            Require(editor.m_Framebuffer->Resize(width, height), "RENDER_FAILED", "Scene framebuffer resize failed.");
            editor.m_EditorCamera.SetViewportSize(static_cast<float>(width), static_cast<float>(height));
            editor.m_Framebuffer->Bind();
            try {
                editor.m_Framebuffer->ClearAttachment(1, -1);
                editor.m_ActiveScene->OnUpdateEditor(Timestep(0.0f), editor.m_EditorCamera.GetRenderView(), !editor.m_Is2DMode, !editor.m_Is2DMode);
                Require(editor.m_Framebuffer->ReadColorAttachment(0, pixels), "RENDER_FAILED", "Scene capture failed.");
            } catch (...) { editor.m_Framebuffer->Unbind(); throw; }
            editor.m_Framebuffer->Unbind();
        }

        WriteRgbaImage(outPath, width, height, pixels, format);
        return Object({
            {"path", Quote(PathToUTF8(outPath))},
            {"mode", Quote(mode)},
            {"format", Quote(format)},
            {"width", Number(width)},
            {"height", Number(height)},
            {"camera", CameraPoseJson(editor.m_EditorCamera)}
        });
    }

    if (tool == "viewport_capture_depth" || tool == "viewport_capture_normals") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        const uint32_t width = args["width"] ? args["width"].as<uint32_t>() : 320u;
        const uint32_t height = args["height"] ? args["height"].as<uint32_t>() : 180u;
        const std::string format = OptionalText(args, "format", "png");
        Require(width >= 16 && height >= 16 && width <= 2048 && height <= 2048,
            "INVALID_ARGUMENT", "Capture dimensions must be 16..2048.");
        Require(format == "png" || format == "ppm", "INVALID_ARGUMENT", "format must be png or ppm.");

        const float nearClip = args["near_clip"] ? args["near_clip"].as<float>() : editor.m_EditorCamera.GetNearClip();
        const float farClip = args["far_clip"] ? args["far_clip"].as<float>() : editor.m_EditorCamera.GetFarClip();
        Require(nearClip > 0.0f && farClip > nearClip, "INVALID_ARGUMENT", "far_clip must exceed near_clip > 0.");

        editor.m_EditorCamera.SetViewportSize(static_cast<float>(width), static_cast<float>(height));
        const auto proxies = CollectSceneRayProxies(editor.m_ActiveScene);
        const glm::vec3 camPos = editor.m_EditorCamera.GetPosition();
        const glm::vec3 camFwd = editor.m_EditorCamera.GetForwardDirection();
        const glm::vec3 camRight = editor.m_EditorCamera.GetRightDirection();
        const glm::vec3 camUp = editor.m_EditorCamera.GetUpDirection();
        const float aspect = static_cast<float>(width) / static_cast<float>(height);
        const float halfH = std::tan(glm::radians(editor.m_EditorCamera.GetFOV()) * 0.5f);
        const float halfW = halfH * aspect;

        std::vector<uint8_t> rgbaBottomUp(size_t(width) * height * 4, 0);
        float minDepth = farClip;
        float maxDepth = 0.0f;
        uint64_t hitPixels = 0;
        const bool isDepth = (tool == "viewport_capture_depth");

        for (uint32_t py = 0; py < height; ++py) {
            const float ndcY = (2.0f * (static_cast<float>(py) + 0.5f) / static_cast<float>(height)) - 1.0f;
            for (uint32_t px = 0; px < width; ++px) {
                const float ndcX = (2.0f * (static_cast<float>(px) + 0.5f) / static_cast<float>(width)) - 1.0f;
                const glm::vec3 rayDir = glm::normalize(camFwd + camRight * (ndcX * halfW) + camUp * (ndcY * halfH));
                float bestDist = farClip;
                glm::vec3 bestNormal(0.0f);
                bool anyHit = false;
                for (const auto& proxy : proxies) {
                    const auto hit = IntersectEntityApprox(camPos, rayDir, proxy.World, proxy.InvWorld, proxy.IsSphere);
                    if (hit.Hit && hit.Distance >= nearClip && hit.Distance < bestDist) {
                        bestDist = hit.Distance;
                        bestNormal = hit.Normal;
                        anyHit = true;
                    }
                }
                const size_t idx = (size_t(py) * width + px) * 4;
                if (anyHit) {
                    ++hitPixels;
                    minDepth = std::min(minDepth, bestDist);
                    maxDepth = std::max(maxDepth, bestDist);
                    if (isDepth) {
                        const float norm = std::clamp((bestDist - nearClip) / (farClip - nearClip), 0.0f, 1.0f);
                        const uint8_t shade = static_cast<uint8_t>(std::lround((1.0f - norm) * 255.0f));
                        rgbaBottomUp[idx + 0] = shade;
                        rgbaBottomUp[idx + 1] = shade;
                        rgbaBottomUp[idx + 2] = shade;
                        rgbaBottomUp[idx + 3] = 255;
                    } else {
                        const glm::vec3 enc = glm::clamp(bestNormal * 0.5f + 0.5f, 0.0f, 1.0f);
                        rgbaBottomUp[idx + 0] = static_cast<uint8_t>(std::lround(enc.x * 255.0f));
                        rgbaBottomUp[idx + 1] = static_cast<uint8_t>(std::lround(enc.y * 255.0f));
                        rgbaBottomUp[idx + 2] = static_cast<uint8_t>(std::lround(enc.z * 255.0f));
                        rgbaBottomUp[idx + 3] = 255;
                    }
                } else {
                    rgbaBottomUp[idx + 0] = 0;
                    rgbaBottomUp[idx + 1] = 0;
                    rgbaBottomUp[idx + 2] = 0;
                    rgbaBottomUp[idx + 3] = 255;
                }
            }
        }

        std::filesystem::path outPath;
        if (args["output_path"] && !args["output_path"].IsNull()) {
            outPath = AssetPath(editor.m_CurrentProject, Text(args, "output_path"));
        } else {
            std::filesystem::path dir;
            EnsureAutomationDirectory(editor.m_CurrentProject, editor.m_AutomationSession, dir);
            static uint64_t auxSeq = 0;
            outPath = dir / ((isDepth ? "viewport-depth-" : "viewport-normals-") + std::to_string(++auxSeq) + "." + format);
        }
        WriteRgbaImage(outPath, width, height, rgbaBottomUp, format);

        return Object({
            {"path", Quote(PathToUTF8(outPath))},
            {"kind", Quote(isDepth ? "depth" : "normals")},
            {"format", Quote(format)},
            {"width", Number(width)},
            {"height", Number(height)},
            {"hit_pixels", std::to_string(hitPixels)},
            {"min_depth", Number(hitPixels > 0 ? minDepth : 0.0f)},
            {"max_depth", Number(hitPixels > 0 ? maxDepth : 0.0f)},
            {"camera", CameraPoseJson(editor.m_EditorCamera)}
        });
    }

    if (tool == "viewport_focus_entity") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        auto entity = Find(editor.m_ActiveScene, args);
        const bool select = args["select"] ? args["select"].as<bool>() : true;
        if (select) editor.m_SceneHierarchyPanel.SetSelectedEntity(entity);
        editor.m_Viewport.FrameSceneEntity(entity);
        if (args["distance"] && !args["distance"].IsNull()) {
            editor.m_EditorCamera.SetDistance(args["distance"].as<float>());
        }
        editor.m_SceneViewDirty = true;
        return Object({
            {"entity_id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
            {"camera", CameraPoseJson(editor.m_EditorCamera)}
        });
    }

    if (tool == "viewport_set_camera") {
        if (args["mode_2d"] && !args["mode_2d"].IsNull()) {
            editor.m_Is2DMode = args["mode_2d"].as<bool>();
            editor.m_EditorCamera.Set2DMode(editor.m_Is2DMode);
        }
        if (args["orthographic"] && !args["orthographic"].IsNull()) {
            editor.m_EditorCamera.SetOrthographic(args["orthographic"].as<bool>());
        }
        if (args["axis_view"] && !args["axis_view"].IsNull()) {
            const std::string axis = Text(args, "axis_view");
            using AV = EditorCamera::AxisView;
            if (axis == "+x") editor.m_EditorCamera.SnapToAxis(AV::PositiveX);
            else if (axis == "-x") editor.m_EditorCamera.SnapToAxis(AV::NegativeX);
            else if (axis == "+y") editor.m_EditorCamera.SnapToAxis(AV::PositiveY);
            else if (axis == "-y") editor.m_EditorCamera.SnapToAxis(AV::NegativeY);
            else if (axis == "+z") editor.m_EditorCamera.SnapToAxis(AV::PositiveZ);
            else if (axis == "-z") editor.m_EditorCamera.SnapToAxis(AV::NegativeZ);
            else throw Failure("INVALID_ARGUMENT", "Unknown axis_view: " + axis);
        }
        if (args["position"] && args["target"]) {
            editor.m_EditorCamera.LookAt(Vector3Argument(args["position"]), Vector3Argument(args["target"]));
        } else {
            if (args["focal_point"]) editor.m_EditorCamera.SetFocalPoint(Vector3Argument(args["focal_point"]));
            if (args["pitch"] || args["yaw"]) {
                const float pitch = args["pitch"] ? args["pitch"].as<float>() : editor.m_EditorCamera.GetPitch();
                const float yaw = args["yaw"] ? args["yaw"].as<float>() : editor.m_EditorCamera.GetYaw();
                editor.m_EditorCamera.SetOrientation(pitch, yaw);
            }
            if (args["distance"]) editor.m_EditorCamera.SetDistance(args["distance"].as<float>());
        }
        editor.m_SceneViewDirty = true;
        return CameraPoseJson(editor.m_EditorCamera);
    }

    if (tool == "viewport_pick_entity") {
        Require(bool(editor.m_ActiveScene) && bool(editor.m_Framebuffer), "NOT_READY", "Scene framebuffer unavailable.");
        const uint32_t width = args["width"] ? args["width"].as<uint32_t>() : std::max(16u, editor.m_Framebuffer->GetSpecification().Width);
        const uint32_t height = args["height"] ? args["height"].as<uint32_t>() : std::max(16u, editor.m_Framebuffer->GetSpecification().Height);
        const int x = args["x"].as<int>();
        const int y = args["y"].as<int>();
        Require(x >= 0 && y >= 0 && x < int(width) && y < int(height), "INVALID_ARGUMENT", "Pixel coordinates out of viewport bounds.");

        Require(editor.m_Framebuffer->Resize(width, height), "RENDER_FAILED", "Framebuffer resize failed.");
        editor.m_EditorCamera.SetViewportSize(static_cast<float>(width), static_cast<float>(height));
        int pixelData = -1;
        editor.m_Framebuffer->Bind();
        try {
            editor.m_Framebuffer->ClearAttachment(1, -1);
            editor.m_ActiveScene->OnUpdateEditor(Timestep(0.0f), editor.m_EditorCamera.GetRenderView(), !editor.m_Is2DMode, !editor.m_Is2DMode);
            // Convert top-left y to bottom-left framebuffer row.
            const int fbY = int(height) - 1 - y;
            pixelData = editor.m_Framebuffer->ReadPixel(1, x, fbY);
        } catch (...) { editor.m_Framebuffer->Unbind(); throw; }
        editor.m_Framebuffer->Unbind();

        if (pixelData < 0) {
            return Object({{"hit", "false"}, {"entity_id", "null"}, {"name", "null"}});
        }
        Entity picked{static_cast<entt::entity>(pixelData), editor.m_ActiveScene.get()};
        if (!picked || !picked.HasComponent<ID>()) {
            return Object({{"hit", "false"}, {"entity_id", "null"}, {"name", "null"}});
        }
        return Object({
            {"hit", "true"},
            {"entity_id", Quote(std::to_string(uint64_t(picked.GetUUID())))},
            {"name", Quote(picked.GetName())}
        });
    }

    if (tool == "viewport_get_visibility") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        const glm::mat4 vp = editor.m_EditorCamera.GetViewProjection();
        const glm::vec3 camPos = editor.m_EditorCamera.GetPosition();
        auto describeEntity = [&](Entity entity) {
            const bool hidden = entity.HasComponent<EditorVisibility>() && entity.ReadComponent<EditorVisibility>().Hidden;
            const bool active = !entity.HasComponent<Tag>() || entity.ReadComponent<Tag>().ActiveSelf;
            const glm::vec3 pos = entity.HasComponent<Transform>() ? entity.ReadComponent<Transform>()._Translation : glm::vec3(0.0f);
            const glm::vec4 clip = vp * glm::vec4(pos, 1.0f);
            bool inFrustum = false;
            glm::vec2 ndc(0.0f);
            if (clip.w > 1e-5f) {
                const glm::vec3 p = glm::vec3(clip) / clip.w;
                ndc = {p.x, p.y};
                inFrustum = (p.x >= -1.0f && p.x <= 1.0f && p.y >= -1.0f && p.y <= 1.0f && p.z >= -1.0f && p.z <= 1.0f);
            }
            return Object({
                {"entity_id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
                {"name", Quote(entity.GetName())},
                {"active", active ? "true" : "false"},
                {"editor_hidden", hidden ? "true" : "false"},
                {"in_frustum", inFrustum ? "true" : "false"},
                {"visible", (active && !hidden && inFrustum) ? "true" : "false"},
                {"ndc", Value(ndc)},
                {"distance", Number(glm::length(pos - camPos))}
            });
        };

        if (args["entity_id"] && !args["entity_id"].IsNull()) {
            return describeEntity(Find(editor.m_ActiveScene, args));
        }
        const size_t limit = args["limit"] ? args["limit"].as<size_t>() : 200u;
        auto ids = editor.m_ActiveScene->GetRootEntityUUIDs();
        std::vector<std::string> items;
        for (size_t i = 0; i < ids.size() && items.size() < limit; ++i) {
            auto entity = editor.m_ActiveScene->FindEntityByUUID(ids[i]);
            auto children = editor.m_ActiveScene->GetChildrenUUIDs(entity);
            ids.insert(ids.end(), children.begin(), children.end());
            items.push_back(describeEntity(entity));
        }
        return Object({{"entities", Array(items)}, {"camera", CameraPoseJson(editor.m_EditorCamera)}});
    }

    if (tool == "editor_select_entities") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        if (!args["entity_id"] || args["entity_id"].IsNull()) {
            editor.m_SceneHierarchyPanel.SetSelectedEntity({});
            return Object({{"selected_entity_id", "null"}});
        }
        auto entity = Find(editor.m_ActiveScene, args);
        editor.m_SceneHierarchyPanel.SetSelectedEntity(entity);
        return Object({
            {"selected_entity_id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
            {"name", Quote(entity.GetName())}
        });
    }

    if (tool == "editor_get_selection") {
        const auto selected = editor.m_SceneHierarchyPanel.GetSelectedEntity();
        const char* gizmoMode = "none";
        if (editor.m_GizmoType == ImGuizmo::OPERATION::TRANSLATE) gizmoMode = "translate";
        else if (editor.m_GizmoType == ImGuizmo::OPERATION::ROTATE) gizmoMode = "rotate";
        else if (editor.m_GizmoType == ImGuizmo::OPERATION::SCALE) gizmoMode = "scale";
        return Object({
            {"selected_entity_id", selected ? Quote(std::to_string(uint64_t(selected.GetUUID()))) : "null"},
            {"selected_name", selected ? Quote(selected.GetName()) : "null"},
            {"hovered_entity_id", editor.m_HoveredEntity ? Quote(std::to_string(uint64_t(editor.m_HoveredEntity.GetUUID()))) : "null"},
            {"gizmo_mode", Quote(gizmoMode)},
            {"gizmo_space", Quote(editor.m_GizmoSpaceMode == EditorLayer::GizmoSpaceMode::Local ? "local" : "world")},
            {"gizmo_pivot", Quote(editor.m_GizmoPivotMode == EditorLayer::GizmoPivotMode::Pivot ? "pivot" : "center")},
            {"camera", CameraPoseJson(editor.m_EditorCamera)}
        });
    }

    if (tool == "editor_set_visibility") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        const std::string action = Text(args, "action");
        if (action == "unhide_all") {
            editor.UnhideAllEditorEntities();
        } else {
            auto entity = Find(editor.m_ActiveScene, args);
            editor.m_SceneHierarchyPanel.SetSelectedEntity(entity);
            if (action == "toggle_hide") editor.ToggleHideSelection();
            else if (action == "isolate") editor.ToggleIsolateSelection();
            else if (action == "hide" || action == "show") {
                auto& vis = entity.HasComponent<EditorVisibility>()
                    ? entity.GetComponent<EditorVisibility>()
                    : entity.AddComponent<EditorVisibility>();
                vis.Hidden = (action == "hide");
            } else {
                throw Failure("INVALID_ARGUMENT", "Unknown visibility action: " + action);
            }
        }
        editor.m_SceneViewDirty = true;
        return Object({{"action", Quote(action)}, {"ok", "true"}});
    }

    if (tool == "editor_set_gizmo") {
        if (args["mode"]) {
            const std::string mode = Text(args, "mode");
            if (mode == "none") editor.m_GizmoType = -1;
            else if (mode == "translate") editor.m_GizmoType = ImGuizmo::OPERATION::TRANSLATE;
            else if (mode == "rotate") editor.m_GizmoType = ImGuizmo::OPERATION::ROTATE;
            else if (mode == "scale") editor.m_GizmoType = ImGuizmo::OPERATION::SCALE;
            else throw Failure("INVALID_ARGUMENT", "Unknown gizmo mode: " + mode);
        }
        if (args["space"]) {
            const std::string space = Text(args, "space");
            if (space == "local") editor.m_GizmoSpaceMode = EditorLayer::GizmoSpaceMode::Local;
            else if (space == "world") editor.m_GizmoSpaceMode = EditorLayer::GizmoSpaceMode::World;
            else throw Failure("INVALID_ARGUMENT", "Unknown gizmo space: " + space);
        }
        if (args["pivot"]) {
            const std::string pivot = Text(args, "pivot");
            if (pivot == "pivot") editor.m_GizmoPivotMode = EditorLayer::GizmoPivotMode::Pivot;
            else if (pivot == "center") editor.m_GizmoPivotMode = EditorLayer::GizmoPivotMode::Center;
            else throw Failure("INVALID_ARGUMENT", "Unknown gizmo pivot: " + pivot);
        }
        return Object({{"updated", "true"}});
    }

    if (tool == "editor_align_entities") {
        Require(editor.m_SceneState == EditorLayer::SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play first.");
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        if (args["entity_id"] && !args["entity_id"].IsNull()) {
            editor.m_SceneHierarchyPanel.SetSelectedEntity(Find(editor.m_ActiveScene, args));
        }
        const std::string action = Text(args, "action");
        if (action == "drop_to_ground") editor.DropSelectionToGround();
        else if (action == "align_camera_to_view") editor.AlignSelectedCameraToView();
        else throw Failure("INVALID_ARGUMENT", "Unknown align action: " + action);
        return Object({{"action", Quote(action)}});
    }

    if (tool == "editor_get_panels") {
        return Object({
            {"Scene", editor.m_ShowScenePanel ? "true" : "false"},
            {"Game", editor.m_ShowGamePanel ? "true" : "false"},
            {"Hierarchy", editor.m_ShowHierarchyPanel ? "true" : "false"},
            {"Inspector", editor.m_ShowInspectorPanel ? "true" : "false"},
            {"Project", editor.m_ShowProjectPanel ? "true" : "false"},
            {"Console", editor.m_ShowConsolePanel ? "true" : "false"},
            {"Profiler", editor.m_ShowProfilerPanel ? "true" : "false"},
            {"Lighting", editor.m_ShowLightingPanel ? "true" : "false"},
            {"Foliage", editor.m_ShowFoliagePanel ? "true" : "false"},
            {"WorldPartition", editor.m_ShowWorldPartitionPanel ? "true" : "false"},
            {"ShaderGraph", editor.m_ShowShaderGraphPanel ? "true" : "false"},
            {"Timeline", editor.m_ShowTimelinePanel ? "true" : "false"},
            {"Animation", editor.m_ShowAnimationPanel ? "true" : "false"},
            {"Animator", editor.m_ShowAnimatorPanel ? "true" : "false"}
        });
    }

    if (tool == "editor_set_panel") {
        const std::string panel = Text(args, "panel");
        const bool visible = args["visible"].as<bool>();
        bool* slot = editor.PanelVisibility(panel);
        if (!slot) {
            if (panel == "Lighting") slot = &editor.m_ShowLightingPanel;
            else if (panel == "Foliage") slot = &editor.m_ShowFoliagePanel;
            else if (panel == "WorldPartition") slot = &editor.m_ShowWorldPartitionPanel;
            else if (panel == "ShaderGraph") slot = &editor.m_ShowShaderGraphPanel;
            else if (panel == "InputActions") slot = &editor.m_ShowInputActionsPanel;
            else if (panel == "HumanoidAvatar") slot = &editor.m_ShowHumanoidAvatarPanel;
        }
        Require(slot != nullptr, "INVALID_ARGUMENT", "Unknown editor panel: " + panel);
        *slot = visible;
        return Object({{"panel", Quote(panel)}, {"visible", visible ? "true" : "false"}});
    }

    handled = false;
    return "{}";
}

} // namespace TomCat
