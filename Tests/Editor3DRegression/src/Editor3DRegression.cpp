#include "../../../Editor/TomCatInut/src/panels/ContentBrowserPanel.h"
#include "TomCat/Core/Application.h"
#include "TomCat/Core/Log.h"
#include "TomCat/ImGui/ImGuiLayer.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/RHI/RenderDevice.h"
#include <ImGui/imgui_internal.h>
#include <yaml-cpp/yaml.h>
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
        std::filesystem::current_path(fixture.Root);
        WindowProps props("3D Inspector regression",768,1024);props.Visible=false;props.VSync=false;
        Application application(props,true);
        ImGui::GetIO().IniFilename=nullptr;
        ContentBrowserPanel panel;
        auto project=Project::Inspect(fixture.Root/"Project.tcproj");
        Require(project && project->IsValid(),"Could not open inspector fixture");
        panel.SetProject(project);
        const auto material=project->GetAssetPath()/"Materials/Glass.tcmat";
        const auto model=project->GetAssetPath()/"Models/Armature.gltf";
        auto draw=[&](const std::filesystem::path& path,const char* activate=nullptr) {
            application.GetImGuiLayer()->Begin();
            bool hidden=false;panel.OnImGuiRender(&hidden);
            ImGui::SetNextWindowSize({750,1024});ImGui::SetNextWindowPos({0,0});
            ImGui::Begin("Inspector regression");
            if(activate) {
                ImGui::PushID("AssetDetails");
                const auto id=ImGui::GetID(activate);
                ImGui::PopID();
                GImGui->NavActivateId=GImGui->NavActivateDownId=GImGui->NavActivatePressedId=id;
            }
            ImGui::LogToBuffer();
            panel.DrawAssetInspector(path);
            std::string labels=GImGui->LogBuffer.c_str();
            ImGui::LogFinish();ImGui::End();
            application.GetImGuiLayer()->End();
            application.GetWindow().Present();
            return labels;
        };
        auto authored=YAML::LoadFile(material.string());
        Require(authored["Parameters"]["DoubleSided"]["Value"].as<bool>(),"Expected double-sided glass");
        Renderer3D::ResetStats();
        draw(material);
        auto labels=draw(material,"Double sided");
        Require(labels.find("Render mode")!=std::string::npos && labels.find("NormalMap")!=std::string::npos &&
            Renderer3D::GetStats().MainDrawCalls>0,"PBR controls or rendered sphere missing");
        draw(material,"Save material");
        auto saved=YAML::LoadFile(material.string());
        Require(!saved["Parameters"]["DoubleSided"]["Value"].as<bool>() && saved["Textures"]["AlbedoMap"],
            "Inspector edit did not round-trip through the validator and atomic save");
        draw(model);
        draw(model,"Play");
        Renderer3D::ResetStats();
        labels=draw(model);
        Require(labels.find("Pause")!=std::string::npos && labels.find("Submeshes and LODs")!=std::string::npos &&
            Renderer3D::GetStats().MainDrawCalls>0,"Imported animation preview did not play");
        draw(model,"Pause");
        Require(draw(model).find("Play")!=std::string::npos,"Animation preview did not pause");
        panel.SetProject(nullptr);
        RHI::RenderDevice::Get().WaitIdle();
        Require(RHI::RenderDevice::Get().ValidationErrors()==0,"Editor preview produced validation errors");
        std::cout<<"Editor3DRegression passed: material edit/save, sphere preview and clip playback\n";
        return 0;
    } catch(const std::exception& ex) {std::cerr<<ex.what()<<'\n';return 1;}
}
