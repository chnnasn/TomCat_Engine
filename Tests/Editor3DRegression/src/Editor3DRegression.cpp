#include "../../../Editor/TomCatInut/src/panels/ContentBrowserPanel.h"
#include "TomCat/Core/Application.h"
#include "TomCat/Core/Log.h"
#include <platform/Window/HighPerformanceGpu.h>
#include "TomCat/ImGui/ImGuiLayer.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/RHI/RenderDevice.h"
#include <ImGui/imgui_internal.h>
#include <yaml-cpp/yaml.h>
#include <chrono>
#include <fstream>
#include <iostream>

using namespace TomCat;

static void Require(bool condition, const char* message) {
    if(!condition) throw std::runtime_error(message);
}

int main() {
    Log::Init();
    try {
        struct Fixture {
            std::filesystem::path Original=std::filesystem::current_path();
            std::filesystem::path Root=std::filesystem::temp_directory_path()/("tomcat_inspector_"+std::to_string(uint64_t(UUID())));
            ~Fixture() {std::error_code error;std::filesystem::current_path(Original,error);std::filesystem::remove_all(Root,error);}
        } fixture;
        std::filesystem::copy("Samples/Production3D",fixture.Root,std::filesystem::copy_options::recursive);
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
        WindowProps props("3D Inspector regression",768,1024);props.Visible=false;props.VSync=false;
        Application application(props,true);
        ImGui::GetIO().IniFilename=nullptr;
        // Fit the material controls in the hidden viewport regardless of desktop DPI.
        ImGui::GetIO().FontGlobalScale=.5f;
        ContentBrowserPanel panel;
        auto project=Project::Inspect(fixture.Root/"Project.tcproj");
        Require(project && project->IsValid(),"Could not open inspector fixture");
        panel.SetProject(project);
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
        RHI::RenderDevice::Get().WaitIdle();
        Require(RHI::RenderDevice::Get().ValidationErrors()==0,"Editor preview produced validation errors");
        std::cout<<"Editor3DRegression passed: material edit/save, sphere preview and clip playback\n";
        return 0;
    } catch(const std::exception& ex) {std::cerr<<ex.what()<<'\n';return 1;}
}
