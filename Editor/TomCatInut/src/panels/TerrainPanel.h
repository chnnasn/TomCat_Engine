#pragma once
#include "VoxelTerrainTool.h"
#include "TomCat/Scene/TerrainData.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Editor/EditorControls.h"
#include <ImGui/imgui.h>

namespace TomCat {
    class TerrainPanel {
        std::filesystem::path folder;
        TerrainData data;
        using Samples=std::vector<TerrainData::Sample>;
        std::vector<Samples> undo,redo;
        Samples stroke;
        int tool=0,layer=0,radius=6,lastX=-1,lastZ=-1;
        float strength=.4f,level=4;
        std::string original,message;
        bool valid=true;
        void Load() {
            data={}; undo.clear(); redo.clear(); stroke.clear(); original.clear(); message.clear();
            auto path=folder/"World.tcterrain";
            std::error_code ec;
            valid=!std::filesystem::exists(path,ec) && !ec;
            if (!valid) {
                if(std::filesystem::file_size(path,ec)==data.Encode().size()) {
                    std::ifstream input(path,std::ios::binary);
                    original.assign(std::istreambuf_iterator<char>(input),{});
                    valid=data.Decode(original);
                }
                if(!valid) message="Invalid or unreadable World.tcterrain. Writing disabled.";
            }
        }
        void Save() {
            auto path=folder/"World.tcterrain";
            std::error_code ec;
            bool exists=std::filesystem::exists(path,ec);
            if(ec || exists!=!original.empty() || (exists && std::filesystem::file_size(path,ec)!=original.size())) {
                message="Source changed on disk. Reload before saving."; return;
            }
            if(!exists) {
                for(int x=0;x<2;++x) for(int z=0;z<2;++z) for(auto ext:{".png",".obj"}) {
                    auto tile=folder/("Tile"+std::to_string(x)+std::to_string(z)+ext);
                    if(std::filesystem::exists(tile,ec) || ec) {
                        message="Existing tile files without World.tcterrain. Choose an unused Terrain folder.";
                        return;
                    }
                }
            }
            if(exists) {
                std::ifstream in(path,std::ios::binary);
                if(std::string(std::istreambuf_iterator<char>(in),{})!=original) {
                    message="Source changed on disk. Reload before saving."; return;
                }
            }
            if (data.Save(folder,message)) {
                original=data.Encode();
                message="Saved four OBJ / PNG pairs. Use the OBJ for Mesh Collider 3D.";
                AssetManager::Get().RequestAssetScan(true);
            }
        }
        void EndStroke(bool cancel) {
            if (stroke.empty()) return;
            if (cancel) data.Points.swap(stroke);
            else if (data.Points!=stroke) {
                if (undo.size()>=32) undo.erase(undo.begin());
                undo.push_back(std::move(stroke)); redo.clear();
            }
            stroke.clear(); lastX=lastZ=-1;
        }
    public:
        bool Visible=false;
        VoxelTerrainTool Voxel;
        int mode=0;
        void Draw(const std::filesystem::path& assets,bool edit,Scene& scene,Entity selected,
                  EditorCamera& camera,const std::function<void(Entity)>& created) {
            if (!Visible) { Voxel.Suspend(); EndStroke(true); return; }
            if (folder!=(assets/"Terrain").lexically_normal()) { folder=(assets/"Terrain").lexically_normal(); Load(); }
            if (!edit) EndStroke(true);
            auto* view=ImGui::GetMainViewport();
            ImGui::SetNextWindowPos({view->WorkPos.x+view->WorkSize.x-ImGui::GetFontSize(),
                view->WorkPos.y+ImGui::GetFontSize()*5},ImGuiCond_FirstUseEver,{1,0});
            ImGui::SetNextWindowSize({ImGui::GetFontSize()*22,ImGui::GetFontSize()*30},ImGuiCond_FirstUseEver);
            if (!ImGui::Begin("Terrain",&Visible) || !Visible) {
                Voxel.Suspend(); EndStroke(true); ImGui::End(); return;
            }
            constexpr const char* modes[]={"Voxel (Scene)","Heightmap (tiles)"};
            EditorUI::Combo("Terrain type",&mode,modes,2);
            if(mode==0) {
                EndStroke(true);
                Voxel.Panel(folder,scene,selected,camera,edit,created);
                ImGui::End();
                return;
            }
            Voxel.Suspend();
            ImGui::TextWrapped("Terrain / World.tcterrain  |  2 x 2 tiles, 256 m each");
            if(!edit) ImGui::TextWrapped("Stop Play to edit terrain.");
            ImGui::BeginDisabled(!valid || !edit);
            constexpr const char* tools[]={"Raise","Lower","Smooth","Flatten","Paint"};
            constexpr const char* layers[]={"Grass","Earth","Rock","Snow"};
            EditorUI::Combo("Tool",&tool,tools,5);
            EditorUI::SliderInt("Radius",&radius,1,32,"%d cells");
            EditorUI::SliderFloat("Strength",&strength,.01f,1.f);
            if(tool==3) EditorUI::SliderFloat("Level",&level,0,655.35f,"%.2f m");
            if(tool==4) EditorUI::Combo("Layer",&layer,layers,4);
            float side=std::max(1.f,std::min(ImGui::GetContentRegionAvail().x,ImGui::GetFontSize()*32));
            auto start=ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##TerrainCanvas",{side,side});
            auto mouse=ImGui::GetMousePos();
            float scale=side/(TerrainData::Side-1);
            auto coord=[&](float f){return std::clamp(int(std::round(f/scale)),0,TerrainData::Side-1);};
            int x=coord(mouse.x-start.x),z=coord(mouse.y-start.y);
            if(ImGui::IsItemActivated()) stroke=data.Points;
            if(ImGui::IsKeyPressed(ImGuiKey_Escape)) EndStroke(true);
            if(ImGui::IsItemActive() && !stroke.empty() && ImGui::IsItemHovered() && (x!=lastX || z!=lastZ)) {
                int n=lastX<0?1:std::max(std::abs(x-lastX),std::abs(z-lastZ));
                for(int i=1;i<=n;++i) data.Stamp(TerrainData::Tool(tool),
                    lastX+(x-lastX)*i/n,lastZ+(z-lastZ)*i/n,radius,strength,level,layer);
                lastX=x; lastZ=z;
            }
            if(!ImGui::IsMouseDown(0)) EndStroke(false);
            auto* draw=ImGui::GetWindowDrawList();
            auto pos=[&](int i,int j){return ImVec2(start.x+i*scale,start.y+j*scale);};
            // Keep the 16-bit ImDrawList vertex count below its limit on non-offset backends.
            for(int j=0;j<128;j+=2) for(int i=0;i<128;i+=2) {
                auto c=TerrainData::Color(data.At(i,j));
                int h=std::min(75,int(data.Height(i,j)*5));
                draw->AddRectFilled(pos(i,j),pos(i+2,j+2),IM_COL32(std::min(255,c[0]+h),std::min(255,c[1]+h),std::min(255,c[2]+h),255));
            }
            draw->AddLine(pos(64,0),pos(64,128),0xaaffffff);
            draw->AddLine(pos(0,64),pos(128,64),0xaaffffff);
            if(ImGui::IsItemHovered()) draw->AddCircle(pos(x,z),scale*radius,0xffffffff);
            ImGui::Text("X %d   Z %d   Y %.2f m",x*4,z*4,data.Height(x,z));
            auto move=[&](const char* label,auto& from,auto& to){
                ImGui::BeginDisabled(from.empty());
                if(ImGui::Button(label) && !from.empty()) {
                    to.push_back(std::move(data.Points)); data.Points=std::move(from.back()); from.pop_back();
                }
                ImGui::EndDisabled();
            };
            move("Undo",undo,redo); ImGui::SameLine(); move("Redo",redo,undo);
            if(ImGui::Button("Save tiles")) Save();
            ImGui::EndDisabled();
            ImGui::SameLine();
            if(ImGui::Button("Reload")) ImGui::OpenPopup("Discard terrain draft?");
            if(ImGui::BeginPopupModal("Discard terrain draft?",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
                if(ImGui::Button("Discard")) {Load();ImGui::CloseCurrentPopup();}
                ImGui::SameLine(); if(ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            if(!message.empty()) ImGui::TextWrapped("%s",message.c_str());
            ImGui::End();
        }
    };
}
