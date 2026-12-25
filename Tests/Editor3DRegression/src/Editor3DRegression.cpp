#include "../../../Editor/TomCatInut/src/panels/ContentBrowserPanel.h"
#include "../../../Editor/TomCatInut/src/panels/AssetAuthoringPanel.h"
#include "../../../Editor/TomCatInut/src/panels/TerrainSurfaceTool.h"
#include "../../../Editor/TomCatInut/src/panels/TerrainRoad.h"
#include "TomCat/Asset/MeshColliderAsset.h"
#include "TomCat/Asset/PhysicsAsset.h"
#include "TomCat/Asset/SoundGraphAsset.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "TomCat/Renderer/Texture.h"
#include "platform/Vulkan/VulkanContext.h"
#include "../../../Editor/TomCatInut/src/EditorViewportHandles.h"
#include "../../../Editor/TomCatInut/src/EditorTileGrid.h"
#include "TomCat/Core/Application.h"
#include "TomCat/Core/Input.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/Asset/SpriteAsset.h"
#include "TomCat/Core/KeyCodes.h"
#include "TomCat/Core/MouseCodes.h"
#include "TomCat/Core/Log.h"
#include <platform/Window/HighPerformanceGpu.h>
#include "TomCat/Editor/EditorCamera.h"
#include "TomCat/Editor/EditorControls.h"
#include "TomCat/Editor/AssetAuthoringSession.h"
#include "TomCat/ImGui/ImGuiLayer.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Renderer/Camera.h"
#include "TomCat/Renderer/Framebuffer.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/RHI/RenderDevice.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "../../../Editor/TomCatInut/src/panels/SceneAuthoringEditorsPanel.h"
#include "TomCat/Scene/TerrainHeightmapIO.h"
#include "TomCat/Utils/PngWriter.h"
#include <glad/glad.h>
#include <glm/gtc/matrix_transform.hpp>
#include <ImGui/imgui_internal.h>
#include <yaml-cpp/yaml.h>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>

using namespace TomCat;

namespace {
    glm::mat4 g_TestVP(1.0f);
    glm::vec2 g_TestVpMin(0.0f);
    glm::vec2 g_TestVpMax(1.0f);
}

namespace TomCat {
    bool EditorViewportHandles::WorldToScreen(const glm::vec3& worldPosition, glm::vec2& screenPosition) const {
        const glm::vec4 clip = g_TestVP * glm::vec4(worldPosition, 1.0f);
        if (clip.w <= 1e-4f) return false;
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        screenPosition.x = g_TestVpMin.x + (ndc.x * 0.5f + 0.5f) * (g_TestVpMax.x - g_TestVpMin.x);
        screenPosition.y = g_TestVpMin.y + (0.5f - ndc.y * 0.5f) * (g_TestVpMax.y - g_TestVpMin.y);
        return ndc.z >= -1.0f && ndc.z <= 1.0f;
    }
    bool EditorViewportHandles::ScreenToWorldRay(const glm::vec2&, glm::vec3&, glm::vec3&) const {
        return false;
    }
}

static void Require(bool condition, const char* message) {
    if(!condition) throw std::runtime_error(message);
}

// Exercise real Dear ImGui focus, mouse ownership and text editing, without
// relying on OS cursor injection or on a particular desktop DPI.
static void CheckInspectorNumbers() {
    ImGui::CreateContext();
    struct Guard { ~Guard() { ImGui::DestroyContext(); } } guard;
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {720,640};
    io.ConfigInputTrickleEventQueue = false;
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    float scalar = 1.23456f, vector[] = {1,2,3}, slider = .5f;
    ImS64 big = 9007199254740993LL;
    float disabled = 7;
    int integer = 5;
    double offset = -0.0000001;
    ImVec2 rows[7]{};
    float labelWidth = 0;
    auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0,0});
        ImGui::SetNextWindowSize({520,480});
        ImGui::Begin("Inspector", nullptr, ImGuiWindowFlags_NoSavedSettings);
        labelWidth = EditorUI::LabelWidth(ImGui::GetContentRegionAvail().x);
        auto row = [&](int index) {
            rows[index] = ImGui::GetCursorScreenPos();
            rows[index].y += ImGui::GetFrameHeight()*.5f;
        };
        row(0); EditorUI::DragFloat("Distance", &scalar,.25f,0,0,"%.2f m");
        row(1); EditorUI::DragFloat3("Position",vector,.5f);
        row(2); EditorUI::SliderFloat("Strength",&slider,0,1,"%.2f");
        row(3); EditorUI::InputScalar("Ticks",ImGuiDataType_S64,&big);
        row(4); ImGui::BeginDisabled(); EditorUI::DragFloat("Locked",&disabled); ImGui::EndDisabled();
        row(5); EditorUI::InputInt("Count",&integer);
        row(6); EditorUI::InputDouble("Offset",&offset);
        ImGui::End();
        ImGui::Render();
    };
    frame(); frame();
    auto mouse = [&](int row,float x,bool down) {
        io.AddMousePosEvent(rows[row].x+x,rows[row].y);
        io.AddMouseButtonEvent(0,down);
        frame();
    };
    auto drag = [&](int row,float x) {
        mouse(row,x,true); mouse(row,x+12,true); mouse(row,x+12,false);
    };
    auto key = [&](ImGuiKey k) {
        io.AddKeyEvent(k,true); frame(); io.AddKeyEvent(k,false); frame();
    };
    auto type = [&](int row,float x,const char* text) {
        mouse(row,x,true); mouse(row,x,false);
        Require(GImGui->ActiveId && GImGui->ActiveId == GImGui->InputTextState.ID,
            "One click must focus the numeric text editor");
        io.AddInputCharactersUTF8(text); frame();
    };
    const float box = labelWidth+36;
    drag(0,box);
    Require(scalar == 1.23456f, "Dragging inside number must only select text");
    key(ImGuiKey_Escape);
    type(0,box,"-3.75");
    Require(scalar == -3.75f, "Single click did not replace a value with units");
    key(ImGuiKey_Escape);
    Require(scalar == 1.23456f, "Escape lost the original unrounded value");
    type(0,box,"5.25"); key(ImGuiKey_Enter);
    drag(0,12);
    Require(scalar == 8.25f, "Dragging label must use original speed");
    mouse(0,12,true); mouse(0,24,true);
    key(ImGuiKey_Escape); mouse(0,24,false);
    Require(scalar==8.25f, "Escape failed to cancel a label drag");
    drag(1,labelWidth+4);
    Require(vector[0]==7 && vector[1]==2 && vector[2]==3, "Axis drag changed wrong component");
    type(1,box,"2.5"); key(ImGuiKey_Enter);
    Require(vector[0]==2.5f && vector[1]==2 && vector[2]==3, "Axis input did not replace X");
    drag(2,8);
    Require(slider>.55f && slider<.57f, "Slider label scrubbing failed");
    type(2,470,"3"); key(ImGuiKey_Enter);
    Require(slider==1, "Slider number must enforce bounds");
    mouse(2,labelWidth+12,true); mouse(2,labelWidth+12,false);
    Require(slider<.2f, "Slider track no longer responds");
    drag(3,12);
    Require(big==9007199254741005LL, "Int64 label lost precision");
    drag(4,12); drag(4,box);
    Require(disabled==7, "Disabled number changed");
    type(5,box,"23"); key(ImGuiKey_Enter); drag(5,12);
    Require(integer==35, "Integer input or caption drag failed");
    auto initialText = [&](int row,const char* expected) {
        mouse(row,box,true); mouse(row,box,false);
        Require(GImGui->InputTextState.ID == GImGui->ActiveId &&
            std::string(GImGui->InputTextState.InitialTextA.Data)==expected,
            "Incorrect numeric text after rounding near zero");
    };
    scalar = -0.0001f;
    initialText(0,"0.00 m");
    key(ImGuiKey_Enter);
    Require(scalar==-0.0001f,"Formatting near zero changed the property");
    scalar = -0.0f;
    initialText(0,"0.00 m");
    io.AddInputCharactersUTF8("-0."); frame();
    io.AddInputCharactersUTF8("25"); frame();
    key(ImGuiKey_Enter);
    Require(scalar==-.25f,"Normalizing zero interrupted typing a negative fraction");
    scalar = -.006f;
    initialText(0,"-0.01 m");
    key(ImGuiKey_Escape);
    initialText(6,"0.000000");
    key(ImGuiKey_Escape);
    Require(offset==-0.0000001,"Formatting near zero lost double precision");
    std::cout << "Inspector numeric interaction regression: PASS\n";
}

static void CheckSceneFlight() {
    EditorCamera camera(45,1,.1f,100);
    Input::AutomationFrame input;
    auto step = [&](bool enable=true) {
        Input::SetAutomationFrame(input);
        camera.OnUpdate(.05f,enable);
    };
    auto origin = camera.GetPosition();
    input.Snapshot.KeysHeld[Key::W]=true;
    step();
    Require(glm::distance(origin,camera.GetPosition())<.0001f,"W without RMB moved Scene");
    input.Snapshot.MouseButtonsHeld[Mouse::ButtonRight]=true;
    step(false);
    Require(glm::distance(origin,camera.GetPosition())<.0001f,"Unowned Scene moved");
    input.Snapshot.KeysHeld.fill(false);
    input.MouseX=42;
    step();
    Require(glm::distance(origin,camera.GetPosition())<.0001f,"Free look moved the eye");
    const auto ahead=camera.GetForwardDirection(), right=camera.GetRightDirection();
    const glm::vec3 up(0,1,0);
    auto check=[&](KeyCode key, glm::vec3 axis) {
        const auto before=camera.GetPosition();
        input.Snapshot.KeysHeld[key]=true;
        step();
        input.Snapshot.KeysHeld[key]=false;
        Require(glm::distance(camera.GetPosition()-before,axis*.25f)<.0001f,"Incorrect Scene fly movement");
    };
    check(Key::W,ahead); check(Key::S,-ahead); check(Key::D,right); check(Key::A,-right);
    check(Key::Q,-up); check(Key::E,up);
    input.Snapshot.MouseButtonsHeld[Mouse::ButtonRight]=false;
    check(Key::W,{0,0,0});
    input.Snapshot.MouseButtonsHeld[Mouse::ButtonRight]=true;
    input.Snapshot.KeysHeld[Key::LeftShift]=true;
    check(Key::W,ahead*4.f);
    camera.ScaleFlySpeed(1);
    Require(camera.GetFlySpeed()>5,"Fly speed wheel");
    camera.Set2DMode(true);
    check(Key::W,{0,0,0});
    Input::ClearAutomationFrame();
    std::cout << "Scene RMB free look / six movement keys: PASS\n";
}

static void CheckTileGrid(Application& app, const std::filesystem::path& screenshot) {
    auto scene = CreateRef<Scene>();
    auto grid = scene->CreateEntity("Grid");
    auto& layout = grid.AddComponent<Grid2D>();
    auto map = scene->CreateEntity("Tilemap");
    map.AddComponent<Tilemap2D>().CellSize = {7,7}; // ignored under a Grid
    map.AddComponent<TilemapRenderer2D>();
    scene->SetParent(map,grid);
    auto standalone = scene->CreateEntity("Legacy Tilemap");
    standalone.AddComponent<Tilemap2D>().CellGap = {1,1};
    auto unrelated = scene->CreateEntity("Unrelated");
    // Keep the +/-5 boundaries of the two-unit standalone cells inside the
    // frame, independent of rounding when inverting a float projection.
    const auto vp = glm::ortho(-5.25f,5.25f,-4.f,4.f,-10.f,10.f);
    auto* ui = app.GetImGuiLayer();
    for (int frame=0;frame<2;++frame) {
        ui->Begin();
        const auto pos = ImGui::GetMainViewport()->Pos;
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize({768,1024});
        ImGui::Begin("Grid overlay regression",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings);
        auto* draw = ImGui::GetWindowDrawList();
        auto panel = [&](int index,const char* caption) {
            glm::vec2 p(pos.x+16,pos.y+44+index*248);
            draw->AddText(ImGui::GetFont(),16.f,{p.x,p.y-28},IM_COL32_WHITE,caption);
            draw->AddRectFilled({p.x,p.y},{p.x+736,p.y+207},IM_COL32(43,49,56,255));
            return p;
        };
        auto overlay = [&](Entity entity,const glm::mat4& matrix,glm::vec2 p) {
            return EditorTileGrid::Draw(entity,matrix,p,p+glm::vec2(736,207));
        };
        const glm::vec2 off(-1200,-800);
        layout = {};
        Require(overlay(unrelated,vp,off)==0,"Grid leaked to unrelated selection");
        const auto parentLines=overlay(grid,vp,off);
        if (parentLines!=18)
            std::cerr << "Grid lines=" << parentLines << ", font size=" << ImGui::GetFontSize() << '\n';
        Require(parentLines==18,"Empty parent Grid must show 10 vertical and 8 horizontal lines");
        Require(overlay(map,vp,off)==18,"Empty Tilemap lost its parent Grid");
        Require(overlay(standalone,vp,off)==10,"Standalone Tilemap did not use its stride");
        const auto savedMouse = ImGui::GetIO().MousePos;
        for (int kind=0; kind<=4; ++kind) {
            layout.Layout=GridCellLayout2D(kind);
            for (glm::ivec2 cell : {glm::ivec2{-3,-1},glm::ivec2{0,0},glm::ivec2{1,3}}) {
                TilemapCell sample;
                sample.Coordinate=cell;
                const auto clip=vp*Tilemap2DRuntime::GetCellTransform(map.ReadComponent<Tilemap2D>(),sample,&layout)[3];
                ImGui::GetIO().MousePos={off.x+(clip.x+1)*368,off.y+(1-clip.y)*103.5f};
                std::optional<glm::ivec2> hit;
                EditorTileGrid::Draw(map,vp,off,off+glm::vec2(736,207),&hit);
                Require(hit && *hit==cell,"Tilemap Scene pick disagrees with runtime transform");
            }
        }
        ImGui::GetIO().MousePos=savedMouse;
        layout={};
        scene->SetEditorHidden(grid,true);
        Require(overlay(map,vp,off)==0,"Hidden Grid still draws over Scene");
        scene->SetEditorHidden(grid,false);
        layout.CellSize={.0001f,.0001f};
        Require(overlay(map,vp,off)<=512,"Zoomed-out grid submitted too many lines");
        layout = {};
        layout.Swizzle=GridCellSwizzle2D::XZY;
        Require(overlay(map,vp,off)==0,"Edge-on grid must not project invalid lines");
        layout = {};
        const auto wide=glm::ortho(-14.2f,14.2f,-4.f,4.f,-10.f,10.f);
        Require(overlay(grid,wide,panel(0,"Grid  /  Rectangle"))>0,"Missing rectangular grid");
        layout.Layout=GridCellLayout2D::Isometric;
        layout.CellSize={2,1};
        Require(overlay(map,wide,panel(1,"Tilemap  /  Isometric"))>0,"Missing isometric grid");
        layout.Layout=GridCellLayout2D::Hexagon;
        layout.CellSize={1,1.1547f};
        Require(overlay(map,wide,panel(2,"Tilemap  /  Hexagon"))>0,"Missing hex grid");
        layout = {};
        const auto camera=glm::perspective(glm::radians(40.f),736.f/207,0.1f,200.f)
            * glm::lookAt(glm::vec3(3,-6,5),glm::vec3(0),glm::vec3(0,0,1));
        Require(overlay(map,camera,panel(3,"Tilemap  /  Perspective"))>0,"Missing perspective grid");
        ImGui::End();
        ui->End();
    }
    if (!screenshot.empty()) {
        std::vector<uint8_t> pixels(768*1024*4);
        glBindFramebuffer(GL_READ_FRAMEBUFFER,0);
        glReadPixels(0,0,768,1024,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        const auto png=EncodePngRGBABottomUp(768,1024,pixels);
        std::ofstream out(screenshot,std::ios::binary);
        out.write(reinterpret_cast<const char*>(png.data()),png.size());
        Require(!png.empty() && out.good(),"Could not save grid screenshot");
    }
    std::cout << "Scene Grid / Tilemap overlay regression: PASS\n";
}

static int CaptureTerrainVisuals(const std::filesystem::path& outDirArg) {
    const auto outDir = std::filesystem::absolute(outDirArg);
    std::filesystem::create_directories(outDir);
    const auto originalCwd = std::filesystem::current_path();
    const auto root = std::filesystem::temp_directory_path() / ("tomcat_terrain_ui_" + std::to_string(uint64_t(UUID())));
    struct Cleanup {
        std::filesystem::path orig, r;
        ~Cleanup() { std::error_code ec; std::filesystem::current_path(orig, ec); std::filesystem::remove_all(r, ec); }
    } cleanup{ originalCwd, root };

    std::filesystem::copy("Samples/Production3D", root, std::filesystem::copy_options::recursive);
    std::filesystem::create_directories(root / "Packages/fonts");
    std::filesystem::copy("Editor/TomCatInut/Packages/fonts/opensans", root / "Packages/fonts/opensans",
        std::filesystem::copy_options::recursive);
    std::filesystem::current_path(root);

    const uint32_t winW = 1280, winH = 820;
    WindowProps props("Terrain UI & Scene Capture", winW, winH);
    props.Visible = false;
    props.VSync = false;
    props.EditorStyling = true;
    Application application(props, true);
    ImGui::GetIO().IniFilename = nullptr;
    // Normalize to exact 100% logical DPI (16px font, 24px controls) so 280/360/520px widths match spec §2.1 & §2.3.
    if (auto* ui = application.GetImGuiLayer()) {
        const float dpi = std::max(0.5f, ui->GetUiScale());
        ui->SetUserScale(1.0f / dpi);
        for (int w = 0; w < 2; ++w) {
            ui->Begin();
            ui->End();
        }
    }

    ContentBrowserPanel panel;
    auto project = Project::Inspect(root / "Project.tcproj");
    Require(project && project->IsValid(), "Could not open project fixture");
    panel.SetProject(project);

    auto scene = CreateRef<Scene>();
    TerrainSurfaceTool tool;
    Entity terrainEntity = tool.Create(*scene, project->GetAssetPath());
    if (!terrainEntity) throw std::runtime_error("TerrainSurfaceTool::Create failed: " + tool.Error());

    auto& env = scene->CreateEntity("Sky").AddComponent<Environment3D>();
    env.FogEnabled = true;
    env.FogStart = 450.0f;
    env.FogEnd = 2600.0f;
    env.AmbientIntensity = 0.72f;

    FramebufferSpecification fbSpec;
    fbSpec.Width = 900;
    fbSpec.Height = 760;
    fbSpec.Attachments = { FramebufferTextureFormat::RGBA8, FramebufferTextureFormat::Depth };
    auto fb = Framebuffer::Create(fbSpec);

    EditorCamera dummyCam;
    SceneHierarchyPanel* dummyHier = nullptr;
    Ref<EditorIconSet> dummyIcons;
    glm::vec2 dummyBounds[2]{};
    int dummyGizmo = 0;
    EditorViewportState vpState;
    EditorViewportContext vpCtx{ scene, dummyCam, *dummyHier, dummyIcons, dummyBounds, dummyGizmo };
    EditorViewportHandles handles(vpState, vpCtx);

    auto renderAndCapture = [&](const std::string& fileName, float inspectorWidth,
        const glm::vec3& camPos, const glm::vec3& camTarget, const char* sceneCaption) {
        const float pad = 10.0f;
        const float vpW = static_cast<float>(winW) - inspectorWidth - pad * 3.0f;
        const float vpH = static_cast<float>(winH) - pad * 2.0f - 28.0f;
        if (fb->GetSpecification().Width != static_cast<uint32_t>(vpW)
            || fb->GetSpecification().Height != static_cast<uint32_t>(vpH))
            fb->Resize(static_cast<uint32_t>(vpW), static_cast<uint32_t>(vpH));

        tool.Sync(terrainEntity, true);
        const EditorMeshPreview* prev = tool.Preview(*scene, terrainEntity);
        Require(prev && prev->mesh, "Terrain preview mesh missing");

        const float aspect = vpW / std::max(1.0f, vpH);
        const glm::mat4 proj = glm::perspective(glm::radians(48.0f), aspect, 1.0f, 6000.0f);
        const glm::mat4 view = glm::lookAt(camPos, camTarget, glm::vec3(0.0f, 1.0f, 0.0f));
        const glm::mat4 camWorld = glm::inverse(view);
        g_TestVP = proj * view;

        fb->Bind();
        RenderCommand::SetClearColor({ 0.16f, 0.21f, 0.28f, 1.0f });
        RenderCommand::Clear();
        Camera cam(proj);
        Renderer3D::BeginScene(cam, camWorld);
        Renderer3D::Light sun;
        sun.Type = 0;
        sun.Direction = glm::normalize(glm::vec3(-0.55f, -0.78f, -0.30f));
        sun.Color = glm::vec3(1.0f, 0.96f, 0.88f);
        sun.Intensity = 2.8f;
        Renderer3D::Environment renv;
        renv.SkyColor = glm::vec3(0.42f, 0.58f, 0.78f);
        renv.GroundColor = glm::vec3(0.18f, 0.16f, 0.14f);
        renv.AmbientIntensity = 0.65f;
        renv.FogEnabled = true;
        renv.FogColor = glm::vec3(0.18f, 0.23f, 0.30f);
        renv.FogStart = 500.0f;
        renv.FogEnd = 2800.0f;
        Renderer3D::SetLighting({ sun }, renv);
        Renderer3D::Surface surf;
        surf.Roughness = 0.88f;
        surf.CastShadows = true;
        surf.ReceiveShadows = true;
        Renderer3D::SetSurface(surf);
        Renderer3D::DrawMesh(prev->mesh, prev->world, prev->albedo, glm::vec4(1.0f), bool(prev->albedo), 0);
        Renderer3D::EndScene();
        fb->Unbind();

        for (int f = 0; f < 2; ++f) {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glViewport(0, 0, winW, winH);
            glClearColor(0.157f, 0.157f, 0.157f, 1.0f); // #282828 workspace background
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            application.GetImGuiLayer()->Begin();
            const ImVec2 base = ImGui::GetMainViewport()->Pos;

            ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
            ImGui::SetNextWindowPos(ImVec2(base.x + pad, base.y + pad));
            ImGui::SetNextWindowSize(ImVec2(vpW + 4.0f, static_cast<float>(winH) - pad * 2.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(2.0f, 2.0f));
            if (ImGui::Begin("Scene (3D Terrain Viewport)", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
                const ImVec2 pMin = ImGui::GetCursorScreenPos();
                const ImVec2 avail = ImGui::GetContentRegionAvail();
                g_TestVpMin = { pMin.x, pMin.y };
                g_TestVpMax = { pMin.x + avail.x, pMin.y + avail.y };
                ImGui::Image(reinterpret_cast<ImTextureID>(static_cast<uintptr_t>(fb->GetColorAttachmentRendererID(0))),
                    avail, ImVec2(0, 1), ImVec2(1, 0));
                tool.Canvas(handles, false);
                if (sceneCaption) {
                    auto* dl = ImGui::GetWindowDrawList();
                    const ImVec2 ts = ImGui::CalcTextSize(sceneCaption);
                    dl->AddRectFilled(ImVec2(pMin.x + 8, pMin.y + 8), ImVec2(pMin.x + ts.x + 22, pMin.y + ts.y + 18),
                        IM_COL32(28, 32, 38, 210), 3.0f);
                    dl->AddText(ImVec2(pMin.x + 15, pMin.y + 13), IM_COL32(228, 232, 238, 255), sceneCaption);
                }
            }
            ImGui::End();
            ImGui::PopStyleVar();

            ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
            ImGui::SetNextWindowPos(ImVec2(base.x + static_cast<float>(winW) - inspectorWidth - pad, base.y + pad));
            ImGui::SetNextWindowSize(ImVec2(inspectorWidth, static_cast<float>(winH) - pad * 2.0f));
            char titleBuf[64];
            std::snprintf(titleBuf, sizeof(titleBuf), "Inspector (%.0f px)", inspectorWidth);
            if (ImGui::Begin(titleBuf, nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
                ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(48, 48, 48, 255));
                if (ImGui::CollapsingHeader("Terrain", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth)) {
                    tool.Inspector(terrainEntity, true);
                }
                ImGui::PopStyleColor();
            }
            ImGui::End();

            application.GetImGuiLayer()->End();
            if (f == 1) {
                std::vector<uint8_t> pixels(static_cast<size_t>(winW) * winH * 4u, 255u);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
                glReadPixels(0, 0, static_cast<GLsizei>(winW), static_cast<GLsizei>(winH), GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                const auto png = EncodePngRGBABottomUp(winW, winH, pixels);
                Require(!png.empty(), "Failed to encode screenshot PNG");
                std::ofstream out(outDir / fileName, std::ios::binary | std::ios::trunc);
                out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
                Require(out.good(), "Failed writing screenshot file");
            }
            application.GetWindow().Present();
        }
        std::cout << "Captured " << (outDir / fileName).string() << "\n";
    };

    // 1. Fresh single tile (0,0) with 4 cardinal '+' expansion slots + Tiles tab at 360px.
    tool.SetActiveTab(TerrainSurfaceTool::ToolTab::Tiles);
    renderAndCapture("ui_01_tiles_360.png", 360.0f,
        { 128.0f, 540.0f, 700.0f }, { 128.0f, 0.0f, 128.0f },
        "Step 1: Single Tile (0,0) · 256x256m · 4 Cardinal '+' Slots");

    // 2. Expand into negative coordinates (-1,0), (0,-1), (-1,-1), sculpt across 4-way corner (0,0).
    auto* surfV2 = const_cast<TerrainSurfaceV2*>(tool.GetActiveTerrainV2());
    Require(surfV2 != nullptr, "Missing active TerrainSurfaceV2");
    surfV2->AddChunk(-1, 0, TerrainTileInitMode::ContinueBoundary);
    surfV2->AddChunk(0, -1, TerrainTileInitMode::ContinueBoundary);
    surfV2->AddChunk(-1, -1, TerrainTileInitMode::ContinueBoundary);
    surfV2->BeginStroke();
    surfV2->StampStroke(TerrainSurfaceData::Brush::RaiseLower, { 0.0f, 0.0f }, 110.0f, 0.85f, 0.0f, 0, false);
    surfV2->StampStroke(TerrainSurfaceData::Brush::RaiseLower, { -90.0f, 80.0f }, 80.0f, 0.65f, 0.0f, 0, false);
    surfV2->EndStroke(false);
    tool.MarkMutatedForTest();
    tool.SetActiveTab(TerrainSurfaceTool::ToolTab::Paint);
    tool.SetPaintTool(TerrainSurfaceTool::PaintTool::RaiseLower);
    renderAndCapture("ui_02_paint_raise_360.png", 360.0f,
        { 320.0f, 340.0f, 440.0f }, { 0.0f, 20.0f, 0.0f },
        "Step 2: 4-Tile (-1,-1)..(0,0) · Cross-Seam 4-Way Corner Sculpt");

    // 3. Import 16-bit PNG mountain ridge heightmap + add 5th PBR layer (auto 8-layer) + grayscale weight mask + hole.
    {
        const uint32_t hw = surfV2->TotalSamplesX(), hh = surfV2->TotalSamplesZ();
        std::vector<uint16_t> hm(static_cast<size_t>(hw) * hh);
        for (uint32_t z = 0; z < hh; ++z) {
            for (uint32_t x = 0; x < hw; ++x) {
                const float u = static_cast<float>(x) / (hw - 1) * 2.0f - 1.0f;
                const float v = static_cast<float>(z) / (hh - 1) * 2.0f - 1.0f;
                const float r = std::hypot(u, v);
                const float ridge = std::exp(-r * r * 2.4f) * 0.72f
                    + std::max(0.0f, std::sin(u * 4.5f) * std::cos(v * 3.8f)) * 0.18f
                    + std::exp(-((u + 0.45f) * (u + 0.45f) + (v - 0.35f) * (v - 0.35f)) * 8.0f) * 0.42f;
                hm[static_cast<size_t>(z) * hw + x] = static_cast<uint16_t>(std::lround(std::clamp(ridge, 0.0f, 1.0f) * 65535.0f));
            }
        }
        const auto png16 = EncodePngGray16(hw, hh, hm);
        TerrainHeightmapImage decoded;
        TerrainHeightmapDecodeOptions decOpt;
        std::string ioErr;
        Require(TerrainHeightmapIO::DecodeHeightmapBytes(png16, ".png", decOpt, decoded, ioErr), ioErr.c_str());
        // Heightmaps decode top-down. The next material must still use bottom-up UVs.
        {
            const uint8_t rows[] = {255,0,0,255, 0,0,255,255};
            const auto png = EncodePngRGBA(1, 2, rows);
            const auto texture = Texture2D::Create(png.data(), png.size(), "orientation.png");
            Require(texture && texture->GetRendererID(), "Orientation test texture missing");
            uint8_t gpu[8]{};
            glGetTextureImage(texture->GetRendererID(), 0, GL_RGBA, GL_UNSIGNED_BYTE, sizeof(gpu), gpu);
            Require(gpu[2] == 255 && gpu[4] == 255, "Albedo vertically inverted after heightmap import");
        }
        TerrainHeightmapImportOptions impOpt;
        impOpt.Scope = TerrainHeightmapScope::WholeTerrain;
        impOpt.MinHeightMeters = 0.0f;
        impOpt.MaxHeightMeters = 120.0f;
        TerrainHeightmapImportReport rep;
        Require(TerrainHeightmapIO::ApplyHeightmapToTerrain(*surfV2, decoded, impOpt, rep, ioErr, true), ioErr.c_str());

        TerrainPbrLayerRef moss;
        moss.Name = "Moss";
        moss.DefaultAlbedo = { 0.20f, 0.46f, 0.19f };
        surfV2->AddLayer(moss, true); // auto-enables 8-layer PBR

        for (int32_t gz = surfV2->MinSampleZ(); gz <= surfV2->MaxSampleZ(); ++gz) {
            for (int32_t gx = surfV2->MinSampleX(); gx <= surfV2->MaxSampleX(); ++gx) {
                const float y = surfV2->GetHeightMeters(gx, gz);
                surfV2->PaintLayerWeight(gx, gz, 0, 1.0f);
                if (y > 28.0f) surfV2->PaintLayerWeight(gx, gz, 4, std::clamp((y - 28.0f) / 24.0f, 0.0f, 0.85f));
                if (y > 52.0f) surfV2->PaintLayerWeight(gx, gz, 2, std::clamp((y - 52.0f) / 22.0f, 0.0f, 0.95f));
                if (y > 78.0f) surfV2->PaintLayerWeight(gx, gz, 3, std::clamp((y - 78.0f) / 18.0f, 0.0f, 1.0f));
            }
        }
        // Carve a crisp hole in tile (0,0)
        for (int32_t z = 14; z < 20; ++z)
            for (int32_t x = 14; x < 20; ++x)
                surfV2->SetHoleCell(x, z, true);
        tool.MarkMutatedForTest();
    }
    tool.SetActiveTab(TerrainSurfaceTool::ToolTab::Paint);
    tool.SetPaintTool(TerrainSurfaceTool::PaintTool::PaintTexture);
    renderAndCapture("ui_03_paint_texture_5layers_360.png", 360.0f,
        { 310.0f, 240.0f, 410.0f }, { -20.0f, 35.0f, -10.0f },
        "Step 3: 16-bit PNG Heightmap + 5/8 PBR Layers (Auto 8-Layer) + Hole");

    // 4. Responsive Inspector width checks (280px narrow & 520px wide) per EDITOR_COMPONENT_DESIGN.zh-CN.md §9.
    renderAndCapture("ui_05_width_280.png", 280.0f,
        { 310.0f, 240.0f, 410.0f }, { -20.0f, 35.0f, -10.0f },
        "Responsive Check: 280 px Narrow Inspector");
    renderAndCapture("ui_06_width_520.png", 520.0f,
        { 310.0f, 240.0f, 410.0f }, { -20.0f, 35.0f, -10.0f },
        "Responsive Check: 520 px Wide Inspector");

    tool.SetPaintTool(TerrainSurfaceTool::PaintTool::Road);
    tool.SetRoadPreviewSettingsForTest(1,16,4);
    Require(GradeTerrainRoad(*surfV2,{-168,surfV2->SampleHeightBilinear(-168,118),118},
        {164,surfV2->SampleHeightBilinear(164,146),146},16,1,.32f,1,4),"Grade road across tiles");
    tool.MarkMutatedForTest();
    for (int width:{280,360,520})
        renderAndCapture("road_"+std::to_string(width)+".png",float(width),
            {310,240,410},{-20,35,-10},"Terrain / Grade Road");
    tool.History(false);

    // 5. Batch expand to 7x7 (49 tiles, 1,792 x 1,792 m, single Terrain entity) + Settings tab at 360px.
    surfV2->BatchExpand(-3, -3, 3, 3, TerrainTileInitMode::ContinueBoundary, 0.0f, true);
    tool.MarkMutatedForTest();
    tool.SetActiveTab(TerrainSurfaceTool::ToolTab::Settings);
    renderAndCapture("ui_04_settings_360.png", 360.0f,
        { 1280.0f, 1080.0f, 1680.0f }, { 128.0f, 30.0f, 128.0f },
        "Step 4: 7x7 Single Terrain (49 Tiles · 1,792 x 1,792 m)");

    panel.SetProject(nullptr);
    RHI::RenderDevice::Get().WaitIdle();
    Require(RHI::RenderDevice::Get().ValidationErrors() == 0, "Terrain visual capture produced validation errors");
    std::cout << "CaptureTerrainVisuals passed (9 screenshots written to " << outDir.string() << ")\n";
    return 0;
}

static int CaptureAssetAuthoringVisuals(const std::filesystem::path& outDirArg) {
    const auto outDir = std::filesystem::absolute(outDirArg);
    std::filesystem::create_directories(outDir);
    const auto originalCwd = std::filesystem::current_path();
    const auto root = std::filesystem::temp_directory_path() / ("tomcat_asset_auth_ui_" + std::to_string(uint64_t(UUID())));
    struct Cleanup {
        std::filesystem::path orig, r;
        ~Cleanup() { std::error_code ec; std::filesystem::current_path(orig, ec); std::filesystem::remove_all(r, ec); }
    } cleanup{ originalCwd, root };

    std::filesystem::copy("Samples/Production3D", root, std::filesystem::copy_options::recursive);
    std::filesystem::create_directories(root / "Packages/fonts");
    std::filesystem::copy("Editor/TomCatInut/Packages/fonts/opensans", root / "Packages/fonts/opensans",
        std::filesystem::copy_options::recursive);
    std::filesystem::copy_file("Samples/PBRLighting/preview.png", root / "Assets/WallAlbedo.png");
    // Write minimal valid WAV fixture for Sound Graph clips
    {
        std::vector<uint8_t> wav(44 + 4096, 0);
        std::memcpy(wav.data(), "RIFF", 4);
        uint32_t riffSize = 36 + 4096; std::memcpy(wav.data() + 4, &riffSize, 4);
        std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
        uint32_t fmtSize = 16; std::memcpy(wav.data() + 16, &fmtSize, 4);
        uint16_t pcm = 1, ch = 1, align = 2, bps = 16;
        uint32_t sr = 44100, br = 88200, dataSz = 4096;
        std::memcpy(wav.data() + 20, &pcm, 2); std::memcpy(wav.data() + 22, &ch, 2);
        std::memcpy(wav.data() + 24, &sr, 4); std::memcpy(wav.data() + 28, &br, 4);
        std::memcpy(wav.data() + 32, &align, 2); std::memcpy(wav.data() + 34, &bps, 2);
        std::memcpy(wav.data() + 36, "data", 4); std::memcpy(wav.data() + 40, &dataSz, 4);
        std::ofstream(root / "Assets/FootstepStone.wav", std::ios::binary).write(reinterpret_cast<const char*>(wav.data()), wav.size());
        std::ofstream(root / "Assets/FootstepWood.wav", std::ios::binary).write(reinterpret_cast<const char*>(wav.data()), wav.size());
    }
    std::filesystem::current_path(root);

    const uint32_t winW = 1600, winH = 960;
    WindowProps props("Asset Authoring Visual Acceptance", winW, winH);
    props.Visible = false;
    props.VSync = false;
    props.EditorStyling = true;
    Application application(props, true);
    ImGui::GetIO().IniFilename = nullptr;
    auto* ui = application.GetImGuiLayer();
    Require(ui != nullptr, "ImGuiLayer missing");
    const bool isVulkan = (RendererAPI::GetAPI() == RendererAPI::API::Vulkan);
    const std::string backendTag = isVulkan ? "vk" : "gl";
    const float nativeDpi = std::max(0.5f, ui->GetUiScale());

    auto project = Project::Inspect(root / "Project.tcproj");
    Require(project && project->IsValid(), "Could not open asset authoring capture project");
    auto& assets = AssetManager::Get();
    Require(assets.SetProject(project), "AssetManager::SetProject failed");

    const auto meshHandle = assets.ImportAsset("Models/Armature.gltf");
    const auto texHandle = assets.ImportAsset("WallAlbedo.png");
    const auto wavStone = assets.ImportAsset("FootstepStone.wav");
    const auto wavWood = assets.ImportAsset("FootstepWood.wav");
    Require(uint64_t(meshHandle) && uint64_t(texHandle) && uint64_t(wavStone) && uint64_t(wavWood),
        "Base capture fixture asset imports failed");

    // Create .tccollider (3-box archway)
    std::string yaml, err;
    {
        MeshColliderAsset col;
        col.SourceMesh = meshHandle;
        col.Shapes = {
            { 1, "LeftPillar", MeshColliderShapeKind::Box, { -1.5f, 1.5f, 0.0f }, { 1, 0, 0, 0 }, { 0.5f, 1.5f, 0.5f } },
            { 2, "RightPillar", MeshColliderShapeKind::Box, { 1.5f, 1.5f, 0.0f }, { 1, 0, 0, 0 }, { 0.5f, 1.5f, 0.5f } },
            { 3, "Lintel", MeshColliderShapeKind::Box, { 0.0f, 3.5f, 0.0f }, { 1, 0, 0, 0 }, { 2.0f, 0.5f, 0.5f } }
        };
        Require(col.Encode(yaml, err), ("Archway collider encode failed: " + err).c_str());
        std::ofstream(root / "Assets/CityWallArch.tccollider", std::ios::binary) << yaml;
    }
    // Create .tcphysics from Armature skeleton
    {
        auto loaded = assets.LoadMesh(meshHandle);
        Require(loaded.Succeeded() && !loaded.Asset.GetSkeleton().Bones.empty(), "Armature mesh/skeleton missing");
        PhysicsAsset phys = PhysicsAsset::AutoFitFromSkeleton(loaded.Asset.GetSkeleton(), meshHandle, 75.0f);
        if (!phys.Bones.empty()) phys.Bones[0].FitLocked = true;
        Require(phys.Encode(yaml, err), ("PhysicsAsset encode failed: " + err).c_str());
        std::ofstream(root / "Assets/GuardRagdoll.tcphysics", std::ios::binary) << yaml;
    }
    // Create .tcsound Material Footstep template
    {
        auto sg = SoundGraphAsset::CreateFootstepTemplate(wavStone, wavStone, wavWood, wavWood);
        Require(sg.Encode(yaml, err), ("SoundGraph encode failed: " + err).c_str());
        std::ofstream(root / "Assets/MaterialFootstep.tcsound", std::ios::binary) << yaml;
    }
    const auto colHandle = assets.ImportAsset("CityWallArch.tccollider");
    const auto physHandle = assets.ImportAsset("GuardRagdoll.tcphysics");
    const auto sgHandle = assets.ImportAsset("MaterialFootstep.tcsound");
    Require(uint64_t(colHandle) && uint64_t(physHandle) && uint64_t(sgHandle),
        "Failed to import .tccollider/.tcphysics/.tcsound capture fixtures");

    AssetAuthoringPanel authPanel;
    authPanel.SetProject(project);
    Require(authPanel.OpenAsset(meshHandle), "Open StaticMesh failed");
    Require(authPanel.OpenAsset(texHandle), "Open Texture failed");
    Require(authPanel.OpenAsset(colHandle), "Open MeshCollider failed");
    Require(authPanel.OpenAsset(physHandle), "Open PhysicsAsset failed");
    Require(authPanel.OpenAsset(sgHandle), "Open SoundGraph failed");

    auto captureShot = [&](const std::string& name, AssetHandle activeHandle, AssetAuthoringToolKind tool,
        float targetScale, bool lightTheme, bool chineseUI, float inspectorWidth, bool collapseTree = false) {
        ui->SetUserScale(targetScale / nativeDpi);
        if (lightTheme) ui->SetLightThemeColors();
        else ui->SetDarkThemeColors();
        authPanel.SetChineseUI(chineseUI);
        authPanel.SetInspectorWidth(inspectorWidth);
        authPanel.SetLeftTreeCollapsed(collapseTree);
        authPanel.OpenAsset(activeHandle, tool);

        const glm::vec4 bg = lightTheme ? glm::vec4(0.843f, 0.843f, 0.843f, 1.0f) : glm::vec4(0.157f, 0.157f, 0.157f, 1.0f);
        for (int f = 0; f < 3; ++f) {
            if (!isVulkan) {
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                glViewport(0, 0, winW, winH);
                glClearColor(bg.r, bg.g, bg.b, bg.a);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            } else {
                RenderCommand::SetClearColor(bg);
                RenderCommand::Clear();
            }

            ui->Begin();
            const ImVec2 base = ImGui::GetMainViewport()->Pos;
            ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
            ImGui::SetNextWindowPos(ImVec2(base.x + 8.0f, base.y + 8.0f));
            ImGui::SetNextWindowSize(ImVec2(float(winW) - 16.0f, float(winH) - 16.0f));
            bool open = true;
            authPanel.OnImGuiRender(&open, nullptr, {});
            ui->End();

            if (f == 2) {
                std::vector<uint8_t> png;
                if (!isVulkan) {
                    std::vector<uint8_t> pixels(size_t(winW) * winH * 4u, 255u);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
                    glReadPixels(0, 0, GLsizei(winW), GLsizei(winH), GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                    png = EncodePngRGBABottomUp(winW, winH, pixels);
                } else {
                    uint32_t cw = 0, ch = 0;
                    std::vector<uint8_t> pixels;
                    Require(VulkanContext::Current().CaptureSwapchainRGBA(cw, ch, pixels),
                        "VulkanContext::CaptureSwapchainRGBA failed");
                    png = EncodePngRGBA(cw, ch, pixels);
                }
                Require(!png.empty(), "Failed to encode asset authoring screenshot PNG");
                const auto outPath = outDir / (backendTag + "_" + name + ".png");
                std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
                out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
                Require(out.good(), "Failed writing asset authoring screenshot PNG");
                std::cout << "Captured " << outPath.string()
                    << " (scale=" << ui->GetEffectiveScale() << ", bakedFont=" << ui->GetBakedFontSize() << "px)\n";
            }
            application.GetWindow().Present();
        }
    };

    // 1. All 5 tools at 100% Dark EN (360px)
    authPanel.SetStaticMeshSubTab(meshHandle, 0, 0);
    captureShot("01_dark_en_100_360_static_mesh", meshHandle, AssetAuthoringToolKind::StaticMesh, 1.0f, false, false, 360.0f);
    authPanel.SetStaticMeshSubTab(meshHandle, 3, 1);
    captureShot("02_dark_en_100_360_static_mesh_uv2", meshHandle, AssetAuthoringToolKind::StaticMesh, 1.0f, false, false, 360.0f);
    captureShot("03_dark_en_100_360_texture", texHandle, AssetAuthoringToolKind::Texture, 1.0f, false, false, 360.0f);
    authPanel.SetColliderClearancePreview(colHandle, true,
        "Clear: 0.4m x 1.8m character passes 2m x 3m archway opening.",
        "通过：0.4m x 1.8m 角色胶囊可通过 2m x 3m 拱门开口。");
    captureShot("04_dark_en_100_360_collider", colHandle, AssetAuthoringToolKind::MeshCollider, 1.0f, false, false, 360.0f);
    authPanel.StartPhysicsPreviewSimulation(physHandle, 15);
    captureShot("05_dark_en_100_360_physics", physHandle, AssetAuthoringToolKind::PhysicsAsset, 1.0f, false, false, 360.0f);
    authPanel.TriggerSoundGraphPreview(sgHandle, 1337, "stone", 3.2f);
    captureShot("06_dark_en_100_360_sound_graph", sgHandle, AssetAuthoringToolKind::SoundGraph, 1.0f, false, false, 360.0f);

    // 2. Widths 280 / 520
    captureShot("07_dark_en_100_280_collider_narrow", colHandle, AssetAuthoringToolKind::MeshCollider, 1.0f, false, false, 280.0f);
    captureShot("08_dark_en_100_520_physics_wide", physHandle, AssetAuthoringToolKind::PhysicsAsset, 1.0f, false, false, 520.0f);

    // 3. Multi-DPI 125% / 150% / 200% + Chinese + Dark & Light Themes + Conflict state
    authPanel.SetStaticMeshSubTab(meshHandle, 0, 0);
    captureShot("09_dark_zh_125_360_collider", colHandle, AssetAuthoringToolKind::MeshCollider, 1.25f, false, true, 360.0f);
    captureShot("10_light_zh_150_360_physics", physHandle, AssetAuthoringToolKind::PhysicsAsset, 1.50f, true, true, 360.0f);
    captureShot("11_dark_zh_200_360_static_mesh", meshHandle, AssetAuthoringToolKind::StaticMesh, 2.00f, false, true, 360.0f, true);
    captureShot("12_light_zh_100_360_sound_graph", sgHandle, AssetAuthoringToolKind::SoundGraph, 1.0f, true, true, 360.0f);
    captureShot("13_light_en_125_360_texture", texHandle, AssetAuthoringToolKind::Texture, 1.25f, true, false, 360.0f);

    // Trigger real external conflict diff banner on collider tab in Light ZH 150%
    if (auto* colSess = authPanel.Sessions().Find(colHandle, AssetAuthoringToolKind::MeshCollider)) {
        const std::string sep = (!colSess->DraftPayload.empty() && colSess->DraftPayload.back() == '\n') ? "" : "\n";
        const std::string draftYaml = colSess->DraftPayload + sep + "# Local draft: adjusted lintel clearance\n";
        const std::string diskYaml = colSess->BaselinePayload + sep + "# External disk: collaborator updated pillar\n";
        MeshColliderAsset checkA, checkB;
        std::string parseErr;
        Require(MeshColliderAsset::Decode(draftYaml, checkA, parseErr), ("Conflict draft YAML invalid: " + parseErr).c_str());
        Require(MeshColliderAsset::Decode(diskYaml, checkB, parseErr), ("Conflict disk YAML invalid: " + parseErr).c_str());
        authPanel.Sessions().CommitEdit(*colSess, "Adjust Lintel", draftYaml);
        colSess->ExternalConflict = true;
        colSess->ExternalDiskPayload = diskYaml;
        authPanel.SetShowConflictDiff(true);
    }
    captureShot("14_light_zh_150_360_collider_conflict", colHandle, AssetAuthoringToolKind::MeshCollider, 1.50f, true, true, 360.0f);

    authPanel.Shutdown();
    assets.Shutdown();
    RHI::RenderDevice::Get().WaitIdle();
    Require(RHI::RenderDevice::Get().ValidationErrors() == 0, "Asset authoring visual capture produced GPU validation errors");
    std::cout << "CaptureAssetAuthoringVisuals passed (" << backendTag << ": 14 screenshots written to " << outDir.string() << ")\n";
    return 0;
}

int main(int argc, char** argv) {
    Log::Init();
    ApplicationPaths::SetRuntimePackageRoot(std::filesystem::absolute(argv[0]).parent_path());
    try { CheckInspectorNumbers(); }
    catch (const std::exception& ex) { std::cerr << ex.what() << '\n'; return 1; }
    if (argc == 2 && std::string(argv[1]) == "--numeric-controls") return 0;
    if (argc == 3 && std::string(argv[1]) == "--capture-terrain-ui") {
        try { return CaptureTerrainVisuals(argv[2]); }
        catch (const std::exception& ex) { std::cerr << ex.what() << '\n'; return 1; }
    }
    if (argc == 3 && std::string(argv[1]) == "--capture-asset-authoring") {
        try { return CaptureAssetAuthoringVisuals(argv[2]); }
        catch (const std::exception& ex) { std::cerr << ex.what() << '\n'; return 1; }
    }
    try {
        const auto gridShot = argc==3 && std::string_view(argv[1])=="--capture-grid-ui"
            ? std::filesystem::absolute(argv[2]) : std::filesystem::path{};
        struct Fixture {
            std::filesystem::path Original=std::filesystem::current_path();
            std::filesystem::path Root=std::filesystem::temp_directory_path()/("tomcat_inspector_"+std::to_string(uint64_t(UUID())));
            ~Fixture() {std::error_code error;std::filesystem::current_path(Original,error);std::filesystem::remove_all(Root,error);}
        } fixture;
        std::filesystem::copy("Samples/Production3D",fixture.Root,std::filesystem::copy_options::recursive);
        std::filesystem::copy_file("Tests/Advanced2DRegression/Montage/Combo.tcmontage",fixture.Root/"Assets/Combo.tcmontage");
        std::filesystem::create_directories(fixture.Root/"Packages/fonts");
        std::filesystem::copy("Editor/TomCatInut/Packages/fonts/opensans",fixture.Root/"Packages/fonts/opensans",
            std::filesystem::copy_options::recursive);
        const auto emissiveMap=fixture.Root/"Assets/Glow.png";
        std::filesystem::copy_file("Samples/PBRLighting/preview.png",emissiveMap);
        const auto tinted=fixture.Root/"Assets/Materials/Tinted.tcmat";
        const std::vector<float> authoredTint{0,.25f,2,1};
        {
            auto source=YAML::LoadFile((fixture.Root/"Assets/Materials/Glass.tcmat").string());
            source["Parameters"]["Emission"]["Type"]="Float4";
            source["Parameters"]["Emission"]["Value"]=authoredTint;
            std::ofstream(tinted)<<YAML::Dump(source);
        }
        std::filesystem::current_path(fixture.Root);
        const bool capture=argc==3 && std::string_view(argv[1])=="--capture-montage-ui";
        WindowProps props("3D Inspector regression",capture ? 1120 : 768,1024);props.Visible=false;props.VSync=false;
        props.EditorStyling=capture;
        Application application(props,true);
        ImGui::GetIO().IniFilename=nullptr;
        // Fit the grid and material controls in the hidden viewport regardless of desktop DPI.
        ImGui::GetIO().FontGlobalScale=.5f;
        CheckSceneFlight();
        CheckTileGrid(application,gridShot);
        if (!gridShot.empty()) return 0;
        ContentBrowserPanel panel;
        auto project=Project::Inspect(fixture.Root/"Project.tcproj");
        Require(project && project->IsValid(),"Could not open inspector fixture");
        panel.SetProject(project);
        if (!capture) {
            HierarchyPanelShared shared;
            shared.Project=project;
            shared.Context=CreateRef<Scene>();
            auto grid=shared.Context->CreateEntity("Grid");
            grid.AddComponent<Grid2D>();
            auto map=shared.Context->CreateEntity("Tilemap");
            map.AddComponent<Tilemap2D>();
            shared.Context->SetParent(map,grid);
            SceneAuthoringEditorsPanel editor(shared);
            bool open=true;
            auto frame=[&](const char* name,const char* activate=nullptr) {
                application.GetImGuiLayer()->Begin();
                auto* window=ImGui::FindWindowByName(name);
                if (window) {
                    ImGui::SetWindowSize(window,{700,700});
                    ImGui::SetWindowPos(window,ImGui::GetMainViewport()->Pos);
                    if (activate) {
                        auto id=window->GetID(activate);
                        GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=id;
                    }
                }
                if (!strcmp(name,"Animator")) editor.OnAnimatorGraphImGuiRender(&open);
                else if (!strcmp(name,"Timeline")) editor.DrawTimeline(open,true);
                else editor.OnTilePaletteImGuiRender(&open);
                application.GetImGuiLayer()->End();
            };
            frame("Tile Palette");
            frame("Animator");
            frame("Timeline");
            shared.SelectionContext=grid;
            frame("Timeline");
            Require(!grid.HasComponent<TimelineDirector>(),"Timeline mutated selection on open");
            frame("Timeline","Create");
            Require(grid.HasComponent<TimelineDirector>() && uint64_t(grid.ReadComponent<TimelineDirector>().Timeline),"Create did not bind Timeline");
            frame("Timeline","Lock");
            shared.SelectionContext=map;
            frame("Timeline","Create");
            Require(!map.HasComponent<TimelineDirector>(),"Lock switched Timeline target");
            // A drag is a single edit. Saving establishes a clean revision without
            // invalidating history, and branching must discard redo.
            DraftHistory<int> history;
            int value=10;
            bool dirty=false;
            history.Begin(value,dirty);
            history.End(11,true,18);
            history.Begin(11,true);
            history.End(12,true,18);
            history.Begin(12,false);
            history.Step(false,value,dirty);
            Require(value==10 && dirty && !history.CanStep(false),"draft drag coalescing");
            history.Step(true,value,dirty);
            Require(value==12 && !dirty,"return to saved draft");
            history.Step(false,value,dirty);
            history.End(13,true,0);
            Require(!history.CanStep(true),"redo branch survived edit");

            frame("Animator","New Controller");
            frame("Animator");
            {
                AnimatorControllerAsset controller;
                controller.Version=2;
                controller.TargetKind=AnimatorTargetKind::Skeletal;
                controller.InitialState="Idle";
                controller.States.push_back({"Idle",AssetHandle(0),1,1,AnimatorMotionKind::SkeletalClipName,"Idle"});
                std::string encoded,diagnostic;
                Require(AnimatorControllerAssetCodec::Encode(controller,encoded,diagnostic),"encode test Controller");
                auto controllerPath=fixture.Root/"Assets/Layers.tccontroller";
                std::ofstream(controllerPath,std::ios::binary)<<encoded;
                auto controllerId=AssetManager::Get().ImportAsset(controllerPath);
                Require(editor.OpenAuthoringAsset(controllerId,AssetType::AnimatorController),"open layer Controller");
                auto checkLayers=[&](size_t expected) {
                    std::ifstream saved(controllerPath,std::ios::binary);
                    std::string after((std::istreambuf_iterator<char>(saved)),std::istreambuf_iterator<char>());
                    Require(AnimatorControllerAssetCodec::Decode(after,controller,diagnostic) &&
                        controller.PoseNodes.size()==expected,"layer count on disk");
                };
                frame("Animator");
                frame("Animator","Layers & Curves");
                frame("Animator","+ Layer");
                frame("Animator","Save");
                checkLayers(4);
                frame("Animator","Undo");
                frame("Animator","Save");
                checkLayers(0);
                auto shortcut=[&](ImGuiKey key) {
                    auto& io=ImGui::GetIO();
                    ImGui::SetNavWindow(ImGui::FindWindowByName("Animator"));
                    io.AddKeyEvent(ImGuiMod_Ctrl,true);
                    io.AddKeyEvent(key,true);
                    frame("Animator");
                    io.AddKeyEvent(key,false);
                    io.AddKeyEvent(ImGuiMod_Ctrl,false);
                    frame("Animator");
                };
                shortcut(ImGuiKey_Y);
                shortcut(ImGuiKey_S);
                checkLayers(4);
                Require(std::filesystem::exists(fixture.Root/"Library"/("Recovery-"+std::to_string(uint64_t(controllerId))+".bak")),
                    "Controller recovery file missing");
                shortcut(ImGuiKey_Z);
                std::ofstream(controllerPath,std::ios::binary)<<encoded<<"\n# external change\n";
                shortcut(ImGuiKey_S);
                std::ifstream external(controllerPath,std::ios::binary);
                std::string externalText((std::istreambuf_iterator<char>(external)),std::istreambuf_iterator<char>());
                Require(externalText==encoded+"\n# external change\n","shortcut overwrote external changes");
                std::cout<<"Animator layers, shortcuts, undo and disk conflict regression: PASS\n";
                frame("Animator","Revert");
            }
            frame("Tile Palette","Select");
            Require(editor.TileBrushTarget()==map,"No Scene brush target");
            shared.SelectionContext=grid;
            frame("Tile Palette");
            Require(editor.TileBrushTarget()==map,"Brush lost target on selection change");
            shared.SelectionContext={};
            frame("Tile Palette");
            Require(editor.TileBrushTarget()==map,"Brush lost target on deselect");
            for (const auto& sprite : GetBuiltInSpriteAssets()) {
                auto texture=Texture2D::Create(GetBuiltInSpriteAssetPath(sprite.Handle));
                Require(texture && texture->IsLoaded(),"Built-in sprite could not be decoded");
            }
            TilePaletteAsset palette;
            palette.Tiles.push_back({{-1,2},AssetHandle(BuiltInSquareSpriteHandleValue)});
            std::string text, error;
            Require(TilePaletteAssetCodec::Encode(palette,text,error),"Encode brush palette");
            const auto path=fixture.Root/"Assets/Test.tctilepalette";
            std::ofstream(path)<<text;
            Require(editor.OpenAuthoringAsset(AssetManager::Get().ImportAsset(path),AssetType::TilePalette),"Open brush palette");
            frame("Tile Palette","Paint");
            Require(editor.TileBrushTarget()==map,"Document disconnected from Scene target");
            int actions=0;
            shared.SceneModified=[&](SceneModificationPhase phase){ if (phase==SceneModificationPhase::Instant) ++actions; };
            auto stroke=[&](bool press, std::optional<glm::ivec2> hit) {
                ImGui::GetIO().AddMouseButtonEvent(0,press);
                application.GetImGuiLayer()->Begin();
                Require(press ? ImGui::IsMouseClicked(0) : ImGui::IsMouseReleased(0),"Brush mouse event not delivered");
                editor.UpdateTileStroke(true,hit);
                application.GetImGuiLayer()->End();
            };
            stroke(true,glm::ivec2(0,0));
            stroke(false,std::nullopt);
            Require(actions==0 && map.ReadComponent<Tilemap2D>().Cells.empty(),"Cancelled stroke modified scene");
            stroke(true,glm::ivec2(-2,1));
            stroke(false,glm::ivec2(2,1));
            Require(actions==1 && map.ReadComponent<Tilemap2D>().Cells.size()==5,"Paint stroke must commit once without gaps");
            frame("Tile Palette","Erase");
            stroke(true,glm::ivec2(0,1));
            stroke(false,glm::ivec2(0,1));
            Require(actions==2 && map.ReadComponent<Tilemap2D>().Cells.size()==4,"Eraser stroke");
            editor.SwitchDocumentProject(fixture.Root,fixture.Root/"OtherProject");
            frame("Tile Palette","Paint");
            Require(!editor.TileBrushTarget(),"Previous project brush leaked into new project");
            editor.SwitchDocumentProject(fixture.Root/"OtherProject",fixture.Root);
            frame("Tile Palette","Select");
            Require(editor.TileBrushTarget()==map,"Sole Tilemap not resolved after switching projects");
            map.RemoveComponent<Tilemap2D>();
            Require(!editor.TileBrushTarget(),"Deleted Tilemap retained input");
            std::cout << "Animator / Timeline / Tile Palette contexts: PASS\n";
        }
        {
            HierarchyPanelShared shared;
            shared.Project=project;
            shared.Context=CreateRef<Scene>();
            Require(SceneSerializer(shared.Context).Deserialize(fixture.Root/"Assets/Scene/sample.tomcat"),"Montage preview scene");
            shared.SelectionContext=shared.Context->FindEntityByUUID(UUID(705));
            SceneAuthoringEditorsPanel editor(shared);
            const auto path=fixture.Root/"Assets/Combo.tcmontage";
            const auto handle=AssetManager::Get().ImportAsset(path);
            Require(editor.OpenAuthoringAsset(handle,AssetType::AnimationMontage),"Open montage");
            bool open=true;
            int percent=100;
            auto frame=[&](float width,const char* activate=nullptr,bool save=false) {
                application.GetImGuiLayer()->Begin();
                auto* window=ImGui::FindWindowByName("Montage");
                if (window)
                {
                    ImGui::SetWindowSize(window,{width,840});
                    ImGui::SetWindowPos(window,ImGui::GetMainViewport()->Pos);
                    if (activate)
                    {
                        auto id=window->GetID(activate);
                        GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=id;
                    }
                }
                editor.DrawMontage(open,true);
                application.GetImGuiLayer()->End();
                if (capture && save && window)
                {
                    Require(glReadPixels!=nullptr,"Montage screenshots require OpenGL");
                    auto dir=fixture.Original/argv[2];
                    std::filesystem::create_directories(dir);
                    int w=int(window->Size.x),h=int(window->Size.y);
                    std::cout<<"Montage viewport "<<w<<" x "<<h<<std::endl;
                    Require(w==int(width) && h>0 && w<=1120 && h<=1024,"Invalid montage capture bounds");
                    std::vector<uint8_t> pixels(size_t(w)*h*4);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER,0);
                    glReadPixels(0,1024-h,w,h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
                    auto png=EncodePngRGBABottomUp(w,h,pixels);
                    std::string suffix=percent==100 ? "" : "-scale"+std::to_string(percent);
                    std::ofstream out(dir/("montage-"+std::to_string(w*100/percent)+suffix+".png"),std::ios::binary);
                    out.write(reinterpret_cast<const char*>(png.data()),std::streamsize(png.size()));
                    Require(!png.empty() && out.good(),"Montage screenshot failed");
                }
                application.GetWindow().Present();
                Require(open,"Panel closed during edit");
            };
            for (int scale:{125,150,200,100})
            {
                if (capture)
                {
                    percent=scale;
                    auto* ui=application.GetImGuiLayer();
                    ui->SetUserScale(scale*.01f/std::max(.5f,ui->GetUiScale()));
                    for (int i=0;i<2;++i) {ui->Begin();ui->End();}
                }
                else if (scale!=100) continue;
                frame(520);
                for (float logical:{280.f,360.f,520.f})
                {
                    float width=logical*scale/100;
                    frame(width);frame(width,nullptr,true);
                }
            }
            frame(520,"Preview");
            auto preview=editor.TimelinePreview();
            Require(preview && preview!=shared.Context && preview->FindEntityByUUID(UUID(705)).ReadComponent<AnimatorComponent>().Runtime.Montage &&
                !shared.SelectionContext.ReadComponent<AnimatorComponent>().Runtime.Montage,"Montage preview isolation");
            frame(520,"Close preview");
            Require(!editor.TimelinePreview(),"Montage preview not released");
            frame(520,"+ Point"); frame(520);
            frame(520,"Undo"); frame(520);
            frame(520,"Redo"); frame(520);
            frame(520,"Apply"); frame(520);
            Require(YAML::LoadFile(path.string())["TomCatAnimationMontage"]["Notifies"].size()==6,"Montage edit/undo/redo/apply");
            frame(520,"+ Point"); frame(520);
            std::ofstream(path,std::ios::app)<<"\n# External change\n";
            frame(520,"Apply");
            Require(YAML::LoadFile(path.string())["TomCatAnimationMontage"]["Notifies"].size()==6,"Montage external conflict");
            frame(520,"Revert");
            if (capture) ImGui::GetIO().FontGlobalScale=.5f;
            std::cout<<"Montage editor regression: PASS"<<std::endl;
            if (capture) return 0;
        }
        const auto material=project->GetAssetPath()/"Materials/Glass.tcmat";
        const auto model=project->GetAssetPath()/"Models/Armature.gltf";
        const uint64_t textureHandle=uint64_t(AssetManager::Get().ImportAsset(emissiveMap));
        Require(textureHandle!=0,"Could not import inspector drop fixture");
        enum class Drag { None, Locate, Hover, Drop };
        Drag drag=Drag::None;
        ImGuiID slotID=0;
        auto draw=[&](const std::filesystem::path& path,const char* activate=nullptr) {
            application.GetImGuiLayer()->Begin();
            bool hidden=false;panel.OnImGuiRender(&hidden);
            ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
            ImGui::SetNextWindowSize({750,1024});ImGui::SetNextWindowPos(ImGui::GetMainViewport()->Pos);
            ImGui::Begin("Inspector regression");
            if(activate) {
                ImGui::PushID("AssetDetails");
                const auto id=ImGui::GetID(activate);
                ImGui::PopID();
                GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=id;
            }
            auto* window=ImGui::GetCurrentWindow();
            if(drag==Drag::Locate) {
                ImGui::PushID("AssetDetails"); ImGui::PushID("EmissiveMap");
                ImGui::SetNavWindow(window);
                slotID=ImGui::GetID("EmissiveMap  None");
                ImGui::SetNavID(slotID, ImGuiNavLayer_Main,
                    ImGui::GetCurrentFocusScope(), ImRect());
                ImGui::PopID(); ImGui::PopID();
            } else if(drag==Drag::Hover || drag==Drag::Drop) {
                const auto center=ImGui::WindowRectRelToAbs(window,window->NavRectRel[ImGuiNavLayer_Main]).GetCenter();
                Require(window->ClipRect.Contains(center),"Emissive slot was outside the visible Inspector");
                ImGui::GetIO().MousePos=center;
                ImGui::GetIO().MouseDown[0]=(drag==Drag::Hover);
                GImGui->MouseViewport=window->Viewport;
                GImGui->HoveredWindowUnderMovingWindow=window;
                if(ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
                    ImGui::SetDragDropPayload(AssetDragDropPayloadID,&textureHandle,sizeof(textureHandle));
                    ImGui::EndDragDropSource();
                }
            }
            ImGui::LogToBuffer();
            panel.DrawAssetInspector(path);
            if(drag==Drag::Hover || drag==Drag::Drop) {
                Require(GImGui->DragDropAcceptIdCurr==slotID,"Emissive slot did not receive the hover or drop");
                if(drag==Drag::Drop) Require(GImGui->DragDropPayload.Delivery,"Emissive slot did not receive delivery");
            }
            std::string labels=GImGui->LogBuffer.c_str();
            ImGui::LogFinish();ImGui::End();
            application.GetImGuiLayer()->End();
            application.GetWindow().Present();
            return labels;
        };
        auto openAsset=[&](const std::filesystem::path& path) {
            // Project directory snapshots arrive asynchronously. Wait until the asset is editable.
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
            do {
                if(draw(path).find("Source file is missing.")==std::string::npos) return;
            } while(std::chrono::steady_clock::now()<deadline);
            throw std::runtime_error("Inspector did not publish the directory containing the fixture");
        };
        auto authored=YAML::LoadFile(material.string());
        Require(authored["Parameters"]["DoubleSided"]["Value"].as<bool>(),"Expected double-sided glass");
        Renderer3D::ResetStats();
        openAsset(material);
        auto labels=draw(material,"Double sided");
        Require(labels.find("Render mode")!=std::string::npos && labels.find("NormalMap")!=std::string::npos &&
            Renderer3D::GetStatsBlocking().MainDrawCalls>0,"PBR controls or rendered sphere missing");
        auto dropAndSave=[&](const std::filesystem::path& path) {
            drag=Drag::Locate; draw(path);
            drag=Drag::Hover; draw(path);
            drag=Drag::Drop; draw(path);
            drag=Drag::None; draw(path,"Save material");
        };
        dropAndSave(material);
        auto saved=YAML::LoadFile(material.string());
        Require(!saved["Parameters"]["DoubleSided"]["Value"].as<bool>() && saved["Textures"]["AlbedoMap"],
            "Inspector edit did not round-trip through the validator and atomic save");
        Require(saved["Textures"]["EmissiveMap"].as<uint64_t>()==textureHandle,"Emissive texture handle was not saved");
        Require(saved["Parameters"]["Emission"]["Value"].as<std::vector<float>>()==std::vector<float>{1,1,1,1},
            "Dropping an emissive map on a black material did not enable emission");
        openAsset(tinted);
        dropAndSave(tinted);
        auto colored=YAML::LoadFile(tinted.string());
        Require(colored["Textures"]["EmissiveMap"].as<uint64_t>()==textureHandle &&
            colored["Parameters"]["Emission"]["Value"].as<std::vector<float>>()==authoredTint,
            "Dropping an emissive map replaced the authored HDR tint");
        openAsset(model);
        draw(model,"Play");
        Renderer3D::ResetStats();
        labels=draw(model);
        Require(labels.find("Pause")!=std::string::npos && labels.find("Submeshes and LODs")!=std::string::npos &&
            Renderer3D::GetStatsBlocking().MainDrawCalls>0,"Imported animation preview did not play");
        draw(model,"Pause");
        Require(draw(model).find("Play")!=std::string::npos,"Animation preview did not pause");
        panel.SetProject(nullptr);
        {
            // M0 AssetAuthoringSessionManager: drafts, undo/redo, drag cancel, external conflicts, read-only Packages, 100 open/close cycles.
            AssetAuthoringSessionManager mgr;
            const auto assetsRoot = fixture.Root / "Assets";
            const auto pkgRoot = fixture.Root / "Packages";
            mgr.SetProjectContext(assetsRoot, pkgRoot);

            const auto colDiskPath = assetsRoot / "TestArch.tccollider";
            const std::string v1 = "TomCatMeshCollider:\n  Version: 1\n  SourceMesh: 0\n  Shapes: []\n";
            { std::ofstream(colDiskPath, std::ios::binary) << v1; }

            auto* s = mgr.OpenOrFocus(AssetHandle(101), AssetAuthoringToolKind::MeshCollider,
                colDiskPath, "TestArch.tccollider", true, false, v1, 1);
            Require(s != nullptr && !s->Dirty, "OpenOrFocus initial session failed");

            // Coalesced drag transaction + Esc cancel
            mgr.BeginEditTransaction(*s, "Drag Box");
            mgr.UpdateEditTransaction(*s, v1 + "# drag1\n");
            mgr.UpdateEditTransaction(*s, v1 + "# drag2\n");
            mgr.CancelEditTransaction(*s);
            Require(!s->Dirty && s->DraftPayload == v1, "Esc cancel must restore pre-drag payload");

            // Coalesced drag commit -> single Undo / Redo entry
            mgr.BeginEditTransaction(*s, "Drag Box");
            mgr.UpdateEditTransaction(*s, v1 + "# dragA\n");
            mgr.UpdateEditTransaction(*s, v1 + "# dragB\n");
            mgr.EndEditTransaction(*s);
            Require(s->Dirty && s->UndoStack.size() == 1, "Coalesced drag must produce 1 undo entry");
            Require(mgr.Undo(*s) && !s->Dirty && s->DraftPayload == v1, "Undo must restore baseline");
            Require(mgr.Redo(*s) && s->Dirty && s->DraftPayload == v1 + "# dragB\n", "Redo must restore edit");

            // Dirty session protects against external disk modification conflict
            const std::string extDisk = v1 + "# external\n";
            { std::ofstream(colDiskPath, std::ios::binary) << extDisk; }
            std::string commitErr;
            Require(!mgr.CommitToDisk(*s, nullptr, commitErr, false) && s->ExternalConflict,
                "Dirty session must detect external disk modification and pause save");
            Require(mgr.ReloadFromDisk(*s) && !s->Dirty && !s->ExternalConflict && s->DraftPayload == extDisk,
                "ReloadFromDisk must resolve conflict and refresh payload");

            // Read-only Package asset cannot save in-place or SaveCopyAs into Packages, but succeeds into Assets/
            const auto roPath = pkgRoot / "ReadOnly.tccollider";
            auto* ro = mgr.OpenOrFocus(AssetHandle(202), AssetAuthoringToolKind::MeshCollider,
                roPath, "Packages/ReadOnly.tccollider", false, true, v1, 1);
            Require(ro != nullptr && !ro->Writable && ro->ReadOnlyPackage, "Read-only package session state mismatch");
            Require(!mgr.CommitToDisk(*ro, nullptr, commitErr, false), "Read-only package must reject in-place CommitToDisk");
            Require(!mgr.SaveCopyAs(*ro, pkgRoot / "IllegalCopy.tccollider", nullptr, commitErr),
                "SaveCopyAs must refuse Packages destination");
            Require(mgr.SaveCopyAs(*ro, assetsRoot / "WritableCopy.tccollider", nullptr, commitErr),
                ("SaveCopyAs must succeed into project Assets directory: " + commitErr).c_str());

            // Stale async generation guard (re-fetch session pointer after opening sibling tab)
            s = mgr.Find(AssetHandle(101), AssetAuthoringToolKind::MeshCollider);
            Require(s != nullptr, "Primary session must remain open after opening second tab");
            const uint64_t oldGen = s->PreviewGeneration;
            mgr.CommitEdit(*s, "Bump", extDisk + "# bump\n");
            Require(!mgr.AcceptAsyncResult(AssetHandle(101), AssetAuthoringToolKind::MeshCollider, oldGen),
                "Stale preview generation callback must be dropped");
            Require(mgr.Telemetry().StaleCallbacksDropped >= 1, "Telemetry must count dropped stale callbacks");

            // 100 open/close stability cycles
            mgr.ClearAll();
            for (int cycle = 0; cycle < 100; ++cycle)
            {
                auto* doc = mgr.OpenOrFocus(AssetHandle(1000 + cycle), AssetAuthoringToolKind::MeshCollider,
                    colDiskPath, "TestArch.tccollider", true, false, v1, static_cast<uint64_t>(cycle));
                Require(doc != nullptr, "Stress open failed");
                mgr.CommitEdit(*doc, "CycleEdit", v1 + "# c\n");
                Require(!mgr.RequestClose(0) && mgr.GetPendingCloseIndex().has_value(),
                    "Closing dirty tab must prompt confirmation");
                Require(mgr.ForceClose(0), "ForceClose failed");
            }
            Require(mgr.GetSessions().empty() && mgr.Telemetry().ActiveVoices == 0,
                "100 open/close cycles must leave zero open sessions and zero active voices");
        }
        RHI::RenderDevice::Get().WaitIdle();
        Require(RHI::RenderDevice::Get().ValidationErrors()==0,"Editor preview produced validation errors");
        std::cout<<"Editor3DRegression passed: material edit/save, sphere preview and clip playback\n";
        return 0;
    } catch(const std::exception& ex) {std::cerr<<ex.what()<<'\n';return 1;}
}
