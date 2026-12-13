#include "TerrainSurfaceTool.h"
#include "../EditorViewportHandles.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Editor/EditorControls.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"
#include <ImGui/imgui.h>
#include <fstream>

namespace TomCat {
    namespace {
        using Grid=TerrainSurfaceData;
        std::filesystem::path Sidecar(std::filesystem::path file,const char* extension) {
            return file.replace_extension(extension);
        }
        std::string ReadSurface(const std::filesystem::path& file) {
            std::error_code ec;
            if(std::filesystem::file_size(file,ec)!=Grid::Bytes || ec) return {};
            std::ifstream input(file,std::ios::binary);
            return {std::istreambuf_iterator<char>(input),{}};
        }

        // Each XZ cell is two triangles split along the same diagonal as Geometry().
        // Only test cells crossed by the cursor ray, even on a very steep slope.
        bool Hit(const Grid& data,glm::vec3 o,glm::vec3 d,glm::vec3& point) {
            float enter=0,exit=1e8f;
            for(int axis:{0,2}) {
                if(std::abs(d[axis])<1e-8f) {
                    if(o[axis]<0 || o[axis]>Grid::Width) return false;
                    continue;
                }
                float a=-o[axis]/d[axis],b=(Grid::Width-o[axis])/d[axis];
                enter=std::max(enter,std::min(a,b));
                exit=std::min(exit,std::max(a,b));
            }
            if(enter>exit) return false;
            auto start=o+d*enter;
            auto cell=[](float x){return std::clamp(int(std::floor(x/Grid::Spacing)),0,Grid::Cells-1);};
            int x=cell(start.x),z=cell(start.z);
            for(int steps=0;steps<2*Grid::Side && x>=0 && z>=0 && x<Grid::Cells && z<Grid::Cells;++steps) {
                auto crossing=[&](int axis,int i) {
                    return std::abs(d[axis])<1e-8f?1e9f:((i+(d[axis]>0))*Grid::Spacing-o[axis])/d[axis];
                };
                float tx=crossing(0,x),tz=crossing(2,z);
                auto a=data.Position(x,z),b=data.Position(x,z+1),c=data.Position(x+1,z),e=data.Position(x+1,z+1);
                auto triangle=[&](glm::vec3 v,glm::vec3 p,glm::vec3 q) {
                    glm::vec3 n=glm::cross(p-v,q-v);
                    float denom=glm::dot(d,n);
                    if(std::abs(denom)<1e-7f) return 1e9f;
                    float t=glm::dot(v-o,n)/denom;
                    if(t<0 || t>exit+.001f) return 1e9f;
                    auto r=o+t*d-v;
                    float u=r.x/(q.x-v.x),w=r.z/(p.z-v.z);
                    return u>=-.0001f && w>=-.0001f && u+w<=1.0001f?t:1e9f;
                };
                float t=std::min(triangle(a,b,c),triangle(e,c,b));
                if(t<1e8f) {
                    point=o+d*t;
                    point.x=std::clamp(point.x,0.f,Grid::Width);
                    point.z=std::clamp(point.z,0.f,Grid::Width);
                    return true;
                }
                if(std::min(tx,tz)>exit) break;
                if(tx<=tz) x+=d.x>0?1:-1;
                if(tz<=tx) z+=d.z>0?1:-1;
            }
            return false;
        }

        constexpr const char* names[]={"Raise / Lower","Set Height","Smooth","Paint","Holes","Settings"};
        bool ToolButton(int id,bool active,float width) {
            ImGui::PushID(id);
            if(active) ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
            bool pressed=ImGui::Button("##brush",{width,ImGui::GetFrameHeight()*1.25f});
            if(active) ImGui::PopStyleColor();
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s",names[id]);
            auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();
            auto* draw=ImGui::GetWindowDrawList();
            float s=std::min(b.x-a.x,b.y-a.y)/24;
            auto p=[&](float x,float y){return ImVec2((a.x+b.x)/2+x*s,(a.y+b.y)/2+y*s);};
            auto ink=ImGui::GetColorU32(active?ImGuiCol_Text:ImGuiCol_TextDisabled);
            auto line=[&](int x,int y,int u,int v){draw->AddLine(p(float(x),float(y)),p(float(u),float(v)),ink,1.6f*s);};
            if(id==0) {
                line(-9,6,-3,-5);line(-3,-5,4,6);line(-9,6,6,6);
                line(5,-8,5,0);line(1,-4,9,-4);
            } else if(id==1) {
                line(-8,6,8,6);line(-8,-1,8,-1);line(0,-9,0,-2);line(-3,-5,0,-2);line(0,-2,3,-5);
            } else if(id==2) {
                for(int y:{-4,2}){line(-9,y+2,-4,y-1);line(-4,y-1,4,y+2);line(4,y+2,9,y-1);}
            } else if(id==3) {
                line(-3,2,6,-8);line(0,4,9,-6);line(6,-8,9,-6);
                draw->AddCircleFilled(p(-4,5),3.4f*s,ink);
            } else if(id==4) {
                draw->AddCircle(p(0,0),6.5f*s,ink,16,1.8f*s);
                line(-4,-4,4,4);
            } else {
                for(int i=0;i<3;++i) {
                    int y=i*6-6;
                    line(-8,y,8,y);
                    draw->AddCircleFilled(p(i==1?-4.f:4.f,float(y)),2.3f*s,ink);
                }
            }
            ImGui::PopID();
            return pressed;
        }
    }

    bool TerrainSurfaceTool::Write(bool first) {
        auto& assets=AssetManager::Get();
        auto obj=Sidecar(path,".obj"),png=Sidecar(path,".png");
        if(!first && (assets.GetRegistry().GetFileSystemPath(meshId)!=obj ||
            assets.GetRegistry().GetFileSystemPath(textureId)!=png || ReadSurface(path)!=saved)) {
            error="Terrain data moved or changed externally. Reload before saving.";
            return false;
        }
        auto next=data->Encode();
        const bool painted=first || !data->ColorsMatch(saved);
        if(!FileSystem::WriteFileAtomically(obj,data->Obj(),error)) return false;
        if(painted) {
            auto color=data->Texture();
            if(!FileSystem::WriteFileAtomically(png,{reinterpret_cast<const char*>(color.data()),color.size()},error)) return false;
        }
        if(!FileSystem::WriteFileAtomically(path,next,error)) return false;
        saved=std::move(next);
        auto mesh=assets.ImportAsset(obj),texture=painted?assets.ImportAsset(png):textureId;
        if(!uint64_t(mesh) || !uint64_t(texture) || (!first && (mesh!=meshId || texture!=textureId))) {
            error="Terrain import failed. Check the asset files and Console.";
            return false;
        }
        meshId=mesh; textureId=texture;
        changed=false;
        geometryDirty=true;
        error.clear();
        redraw=true;
        return true;
    }

    Entity TerrainSurfaceTool::Create(Scene& scene,const std::filesystem::path& assets) {
        if(changed || !stroke.empty()) {error="Save or discard the current terrain draft first.";return {};}
        *this=TerrainSurfaceTool{};
        auto folder=(assets/"Terrain").lexically_normal();
        std::error_code ec;
        std::filesystem::create_directories(folder,ec);
        if(ec) {error=ec.message();return {};}
        for(int i=0;i<10000;++i) {
            path=folder/(i?"New Terrain "+std::to_string(i)+".tcsurface":"New Terrain.tcsurface");
            bool free=true;
            for(auto file:{path,Sidecar(path,".obj"),Sidecar(path,".png")}) {
                if(std::filesystem::exists(file,ec) || ec ||
                   std::filesystem::exists(AssetRegistry::GetMetadataPath(file),ec) || ec) free=false;
            }
            if(free) break;
            if(i==9999) {error="No free terrain file name.";return {};}
        }
        data=std::make_unique<Data>();
        if(!Write(true)) return {};
        auto entity=scene.CreateEntity("Terrain");
        auto& t=entity.AddComponent<Terrain>();
        t.Data=meshId; t.Albedo=textureId;
        entity.AddComponent<TerrainCollider>();
        return entity;
    }

    bool TerrainSurfaceTool::Load(Entity e) {
        const auto& t=e.ReadComponent<Terrain>();
        if(t.Data==meshId && t.Albedo==textureId && data) return true;
        if(changed || !stroke.empty()) return false;
        auto file=Sidecar(AssetManager::Get().GetRegistry().GetFileSystemPath(t.Data),".tcsurface");
        if(file==path && !data) return false;
        *this=TerrainSurfaceTool{};
        path=file;
        auto next=std::make_unique<Data>();
        saved=ReadSurface(file);
        if(!next->Decode(saved)) {error="Missing or invalid .tcsurface asset.";return false;}
        data=std::move(next);
        meshId=t.Data; textureId=t.Albedo;
        limit=data->MaxHeight();
        height=std::min(height,limit);
        return true;
    }

    bool TerrainSurfaceTool::Save() {
        if(!stroke.empty()) End();
        return !changed || Write(false);
    }
    void TerrainSurfaceTool::ResetPreview() {
        redraw=geometryDirty=textureDirty=true;
    }
    void TerrainSurfaceTool::End(bool cancel) {
        if(stroke.empty()) return;
        if(cancel) {data->Decode(stroke);ResetPreview();}
        else if(data->Encode()!=stroke) {
            if(undo.size()>=32) undo.erase(undo.begin());
            undo.push_back(std::move(stroke)); redo.clear();
        }
        stroke.clear();
        changed=data->Encode()!=saved;
        connected=false;
        redraw=true;
    }
    void TerrainSurfaceTool::History(bool forward) {
        auto& from=forward?redo:undo;
        if(!stroke.empty() || from.empty()) return;
        (forward?undo:redo).push_back(data->Encode());
        data->Decode(from.back()); from.pop_back();
        changed=data->Encode()!=saved;
        limit=data->MaxHeight();
        height=std::min(height,limit);
        ResetPreview();
    }

    void TerrainSurfaceTool::Sync(Entity selected,bool editable) {
        if(!editable || !selected || !selected.HasComponent<Terrain>() ||
            !selected.ReadComponent<Terrain>().Enabled || !selected.GetScene()->IsVisibleInEditorScene(selected)) {
            End(true);
            if(preview.owner) redraw=true;
            preview.owner=nullptr; tool=-1;
            return;
        }
        if(preview.owner!=selected.GetScene() || preview.entity!=uint32_t(selected)) {
            End(true); tool=-1; preview={}; redraw=true;
        }
        if(!Load(selected)) { preview.owner=nullptr; return; }
        preview.owner=selected.GetScene();
        preview.entity=uint32_t(selected);
        preview.world=preview.owner->GetRuntimeRenderTransform(selected.GetUUID());
    }

    const EditorMeshPreview* TerrainSurfaceTool::Preview(Scene& scene,Entity entity) {
        if(!data || preview.owner!=&scene || !entity || preview.entity!=uint32_t(entity) ||
           !entity.HasComponent<Terrain>() || entity.ReadComponent<Terrain>().Data!=meshId) return nullptr;
        preview.fallbackOnly=!changed && stroke.empty();
        if(!preview.mesh || geometryDirty) {
            std::vector<Vertex> vertices;
            std::vector<uint32_t> indices;
            data->Geometry(vertices,indices);
            preview.mesh=Mesh::Create(vertices,indices);
            geometryDirty=false;
        }
        if(textureDirty) {
            if(!data->ColorsMatch(saved)) {
                auto bytes=data->Texture(true);
                preview.albedo=Texture2D::Create(bytes.data(),bytes.size(),"TerrainPaint.png");
            } else preview.albedo.reset();
            textureDirty=false;
        }
        return &preview;
    }

    bool TerrainSurfaceTool::Inspector(Entity e,bool editable) {
        if(!editable) {ImGui::TextWrapped("Select this terrain in a 3D Scene outside Play to edit.");return false;}
        Sync(e,editable);
        if(!preview.owner) {
            if(changed) {
                ImGui::TextWrapped("Another terrain has an unsaved draft.");
                if(ImGui::Button("Save draft")) Save();
            } else if(!error.empty() && ImGui::Button("Retry")) path.clear();
            if(!error.empty()) ImGui::TextWrapped("%s",error.c_str());
            return false;
        }
        float available=ImGui::GetContentRegionAvail().x;
        float width=std::min(ImGui::GetFrameHeight()*1.55f,std::max(1.f,(available-5)/6));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX()+std::max(0.f,(available-6*width-5)/2));
        for(int i=0;i<6;++i) {
            if(i) ImGui::SameLine(0,1);
            if(ToolButton(i,i==tool,width)) { End(); tool=tool==i?-1:i; }
        }
        ImGui::TextUnformatted(tool<0?"No tool selected":names[tool]);
        bool modified=false;
        if(tool<0) ImGui::TextDisabled("Please select a tool");
        else if(tool==Data::Settings) {
            ImGui::TextWrapped("512 x 512 m   /   129 x 129 heights");
            EditorUI::InputFloat("Max Height",&limit,0.f,0.f,"%.2f");
            if(ImGui::Button("Apply limit")) {
                stroke=data->Encode();
                if(!data->SetLimit(limit)) error="Use 1 to 655.35 m, above the highest point.";
                else {height=std::min(height,data->MaxHeight());error.clear();}
                limit=data->MaxHeight();End();
            }
            auto& t=e.GetComponent<Terrain>();
            modified|=EditorUI::Checkbox("Cast Shadows",&t.CastShadows);
            modified|=EditorUI::Checkbox("Receive Shadows",&t.ReceiveShadows);
        } else {
            if(tool==Data::SetHeight) {
                EditorUI::InputFloat("Height (m)",&height,0.f,0.f,"%.2f");
                height=std::isfinite(height)?std::clamp(height,0.f,data->MaxHeight()):0;
                if(ImGui::Button("Flatten All")) {
                    stroke=data->Encode(); data->Flatten(height);geometryDirty=true;End();
                }
                ImGui::SameLine();
                ImGui::TextDisabled("0 - %.2f m",data->MaxHeight());
            }
            if(tool==Data::RaiseLower) ImGui::TextWrapped("Drag to raise. Shift + drag to lower toward 0 m.");
            if(tool==Data::Holes) ImGui::TextWrapped("Drag to dig holes. Shift + drag to fill holes.");
            if(tool==Data::Paint) {
                constexpr const char* layers[]={"Checker","Grass","Earth","Rock","Snow"};
                EditorUI::Combo("Layer",&layer,layers,5);
            }
            EditorUI::SliderFloat("Brush Size",&radius,Data::Spacing,160.f,"%.1f m");
            if(tool!=Data::Paint) EditorUI::SliderFloat("Strength",&strength,.01f,1.f,"%.2f");
        }
        if(tool>=0 || changed || !undo.empty() || !redo.empty()) {
            ImGui::BeginDisabled(undo.empty()); if(ImGui::Button("Undo")) History(false); ImGui::EndDisabled();
            ImGui::SameLine(); ImGui::BeginDisabled(redo.empty()); if(ImGui::Button("Redo")) History(true); ImGui::EndDisabled();
            ImGui::SameLine(); ImGui::BeginDisabled(!changed);
            if(ImGui::Button("Save")) Save();
            ImGui::EndDisabled();
        }
        if(!error.empty()) ImGui::TextWrapped("%s",error.c_str());
        if(changed || !error.empty()) {
            if(ImGui::Button("Reload")) ImGui::OpenPopup("Discard terrain edits?");
            if(ImGui::BeginPopupModal("Discard terrain edits?",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
                if(ImGui::Button("Discard draft")) { *this=TerrainSurfaceTool{};redraw=true;ImGui::CloseCurrentPopup(); }
                ImGui::SameLine(); if(ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
        }
        return modified;
    }

    void TerrainSurfaceTool::Canvas(const EditorViewportHandles& view,bool hover) {
        if(!preview.owner || !data) return;
        auto* draw=ImGui::GetWindowDrawList();
        auto edge=[&](int x,int z,int dx,int dz) {
            glm::vec2 prev{},p{};
            bool valid=false;
            for(int i=0;i<Data::Side;++i,x+=dx,z+=dz) {
                bool ok=view.WorldToScreen(glm::vec3(preview.world*glm::vec4(data->Position(x,z),1)),p);
                if(ok && valid) draw->AddLine({prev.x,prev.y},{p.x,p.y},IM_COL32(255,116,28,255),2.f);
                prev=p;valid=ok;
            }
        };
        edge(0,0,1,0);edge(0,0,0,1);edge(0,Data::Cells,1,0);edge(Data::Cells,0,0,1);
        if(!Active() || ImGui::IsKeyPressed(ImGuiKey_Escape)) {End(true);return;}
        Brush(view,hover);
        if(!ImGui::IsMouseDown(0)) End();
    }

    void TerrainSurfaceTool::Brush(const EditorViewportHandles& view,bool hover) {
        auto& io=ImGui::GetIO();
        if(!hover || io.KeyAlt || io.MouseDown[1] || io.MouseDown[2] ||
            std::abs(glm::determinant(preview.world))<1e-8f) {connected=false;return;}
        glm::vec2 mouse{io.MousePos.x,io.MousePos.y};
        glm::vec3 o,d,hit;
        if(!view.ScreenToWorldRay(mouse,o,d)) return;
        auto inv=glm::inverse(preview.world);
        if(!Hit(*data,glm::vec3(inv*glm::vec4(o,1)),glm::vec3(inv*glm::vec4(d,0)),hit)) {connected=false;return;}
        glm::vec2 center{hit.x,hit.z};
        auto* draw=ImGui::GetWindowDrawList();
        glm::vec2 prev{},p{};
        bool valid=false;
        for(int i=0;i<=80;++i) {
            float a=6.2831853f*i/80;
            auto v=center+radius*glm::vec2(std::cos(a),std::sin(a));
            auto index=glm::clamp(v/Data::Spacing,glm::vec2(0),glm::vec2(Data::Cells));
            int x=int(index.x),z=int(index.y);
            float fx=index.x-x,fz=index.y-z;
            float y=fx+fz<=1?data->Height(x,z)*(1-fx-fz)+data->Height(x+1,z)*fx+data->Height(x,z+1)*fz:
                data->Height(x+1,z+1)*(fx+fz-1)+data->Height(x,z+1)*(1-fx)+data->Height(x+1,z)*(1-fz);
            bool ok=view.WorldToScreen(glm::vec3(preview.world*glm::vec4(v.x,y+.1f,v.y,1)),p);
            if(valid && ok) {
                draw->AddLine({prev.x,prev.y},{p.x,p.y},IM_COL32(0,0,0,155),4);
                draw->AddLine({prev.x,prev.y},{p.x,p.y},IM_COL32(88,207,255,255),2);
            }
            prev=p;valid=ok;
        }
        if(ImGui::IsMouseClicked(0)) {stroke=data->Encode();connected=false;}
        if(stroke.empty()) return;
        auto now=ImGui::GetTime();
        if(connected && glm::length(mouse-lastMouse)<1.f &&
            (!ImGui::IsMouseDown(0) || now-lastTime<.1 || tool==Data::SetHeight || tool==Data::Paint)) return;
        int steps=connected?std::max(1,int(std::ceil(glm::length(center-last)/(radius*.35f)))):1;
        for(int i=1;i<=steps;++i) {
            auto c=glm::mix(last,center,float(i)/steps);
            if(data->Stamp(Data::Brush(tool),c,radius,strength,height,layer,io.KeyShift)) {
                if(tool==Data::Paint) textureDirty=true; else geometryDirty=true;
                redraw=true;
            }
        }
        last=center; lastMouse=mouse; connected=true; lastTime=now;
    }
}
