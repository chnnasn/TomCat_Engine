#include "VoxelTerrainTool.h"
#include "../DocumentCommands.h"
#include "../EditorViewportHandles.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Editor/EditorCamera.h"
#include "TomCat/Editor/EditorControls.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include <ImGui/imgui.h>
#include <fstream>

namespace TomCat {
    namespace {
        std::string ReadSource(const std::filesystem::path& path) {
            std::error_code ec;
            if(std::filesystem::file_size(path,ec)!=VoxelTerrainData::Bytes || ec) return {};
            std::ifstream input(path,std::ios::binary);
            return {std::istreambuf_iterator<char>(input),{}};
        }

        std::filesystem::path Derived(std::filesystem::path path,const char* extension) {
            return path.replace_extension(extension);
        }
    }

    void VoxelTerrainTool::Bind(const std::filesystem::path& path,AssetHandle asset,std::unique_ptr<Grid> data) {
        source=path;
        handle=asset;
        grid=std::move(data);
        saved=grid->Encode();
        undo.clear(); redo.clear(); stroke.clear();
        dirty=false;
        enabled=redraw=rebuild=true;
        preview={};
        message.clear();
    }

    Entity VoxelTerrainTool::Create(const std::filesystem::path& folder,Scene& scene) {
        std::error_code ec;
        std::filesystem::create_directories(folder,ec);
        if(ec) { message=ec.message(); return {}; }
        auto path=folder/("Voxel_"+std::to_string(uint64_t(UUID{}))+".tcvoxel");
        auto obj=Derived(path,".obj"),png=Derived(path,".png");
        for(const auto& file:{path,obj,png}) {
            if(std::filesystem::exists(file,ec) || ec) { message="Cannot create a unique terrain asset."; return {}; }
        }
        auto data=std::make_unique<Grid>();
        auto color=Grid::Palette();
        if(!FileSystem::WriteFileAtomically(path,data->Encode(),message) ||
           !FileSystem::WriteFileAtomically(obj,data->Build().Obj(),message) ||
           !FileSystem::WriteFileAtomically(png,{reinterpret_cast<const char*>(color.data()),color.size()},message))
            return {};
        auto& assets=AssetManager::Get();
        auto texture=assets.ImportAsset(png);
        auto mesh=assets.ImportAsset(obj);
        if(!uint64_t(texture) || !uint64_t(mesh)) {
            message="Import failed. Inspect Console and Assets/Terrain.";
            return {};
        }
        Entity e=scene.CreateEntity("Voxel Terrain");
        auto& renderer=e.AddComponent<MeshComponent>();
        renderer.MeshHandle=mesh;
        renderer.UseTexture=true;
        renderer.AlbedoHandle=texture;
        e.AddComponent<MeshCollider3D>().MeshHandle=mesh;
        Bind(path,mesh,std::move(data));
        return e;
    }

    bool VoxelTerrainTool::Save() {
        if(!grid || !stroke.empty()) return false;
        if(!dirty) return true;
        auto& assets=AssetManager::Get();
        auto obj=Derived(source,".obj");
        if(assets.GetRegistry().GetFileSystemPath(handle).lexically_normal()!=obj.lexically_normal() ||
           ReadSource(source)!=saved) {
            message="Terrain moved or changed on disk. Reload before saving.";
            return false;
        }
        auto next=grid->Encode();
        if(!FileSystem::WriteFileAtomically(obj,grid->Build().Obj(),message) ||
           !FileSystem::WriteFileAtomically(source,next,message)) return false;
        saved=std::move(next);
        if(assets.ImportAsset(obj)!=handle) {
            message="Source saved. Mesh import failed. Check Console and retry.";
            return false;
        }
        dirty=false;
        message="Terrain saved. All instances share this asset.";
        return true;
    }

    void VoxelTerrainTool::End(bool cancel) {
        if(stroke.empty()) return;
        if(cancel) {
            grid->Decode(stroke);
            rebuild=redraw=true;
        } else if(grid->Encode()!=stroke) {
            if(undo.size()>=32) undo.erase(undo.begin());
            undo.push_back(std::move(stroke));
            redo.clear();
        }
        stroke.clear();
        connected=false;
        dirty=grid->Encode()!=saved;
    }

    void VoxelTerrainTool::History(bool forward) {
        if(!grid || !stroke.empty()) return;
        auto& from=forward?redo:undo;
        if(from.empty()) return;
        (forward?undo:redo).push_back(grid->Encode());
        grid->Decode(from.back());
        from.pop_back();
        dirty=grid->Encode()!=saved;
        rebuild=redraw=true;
        message.clear();
    }

    void VoxelTerrainTool::Suspend() {
        End(true);
        if(preview.owner) redraw=true;
        preview.owner=nullptr;
    }

    bool VoxelTerrainTool::Matches(Scene& scene,Entity selected) const {
        return grid && selected && selected.GetScene()==&scene && selected.HasComponent<MeshComponent>()
            && selected.GetComponent<MeshComponent>().MeshHandle==handle
            && selected.GetComponent<MeshComponent>().Enabled && scene.IsVisibleInEditorScene(selected);
    }

    const EditorMeshPreview* VoxelTerrainTool::Preview(Scene& scene,Entity selected) {
        if(!Active() || preview.owner!=&scene || !Matches(scene,selected) ||
           uint32_t(selected)!=preview.entity) return nullptr;
        if(rebuild) {
            auto surface=grid->Build();
            preview.mesh=Mesh::Create(surface.vertices,surface.indices);
            rebuild=false;
        }
        preview.world=scene.GetRuntimeRenderTransform(selected.GetUUID());
        return &preview;
    }

    void VoxelTerrainTool::Panel(const std::filesystem::path& folder,Scene& scene,Entity selected,
            EditorCamera& camera,bool edit,const std::function<void(Entity)>& created) {
        if(!edit || camera.Is2DMode()) {
            Suspend();
            ImGui::TextWrapped(edit?"Switch Scene to 3D to sculpt.":"Stop Play to edit terrain.");
            return;
        }
        if(grid && source.parent_path()!=folder) *this=VoxelTerrainTool{};
        bool frame=false;
        ImGui::BeginDisabled(dirty);
        if(ImGui::Button("Create Voxel Terrain")) {
            auto e=Create(folder,scene);
            if(e) { created(e); selected=e; frame=true; }
        }
        ImGui::EndDisabled();
        bool match=Matches(scene,selected);
        if(!match && selected && selected.GetScene()==&scene && selected.HasComponent<MeshComponent>()) {
            auto asset=selected.GetComponent<MeshComponent>().MeshHandle;
            auto obj=AssetManager::Get().GetRegistry().GetFileSystemPath(asset);
            if(obj.parent_path()==folder && obj.extension()==".obj" && obj.stem().string().starts_with("Voxel_")) {
                ImGui::BeginDisabled(dirty);
                if(ImGui::Button("Edit selected terrain")) {
                    auto path=Derived(obj,".tcvoxel");
                    auto data=std::make_unique<Grid>();
                    if(data->Decode(ReadSource(path))) {
                        Bind(path,asset,std::move(data));
                        frame=true;
                        match=Matches(scene,selected);
                    } else message="Invalid or missing .tcvoxel file.";
                }
                ImGui::EndDisabled();
            }
        }
        if(!match) {
            Suspend();
            ImGui::TextWrapped("Select a visible Voxel Terrain or create one at the origin.");
        } else {
            if(ImGui::Button("Frame terrain")) frame=true;
            if(frame) {
                camera.Reset3DView();
                auto world=scene.GetRuntimeRenderTransform(selected.GetUUID());
                auto center=glm::vec3(world[3]);
                auto extent=glm::abs(glm::vec3(world[0]))*20.f+glm::abs(glm::vec3(world[1]))*5.f
                    +glm::abs(glm::vec3(world[2]))*20.f;
                camera.FrameBounds(center-extent,center+extent);
            }
            EditorUI::Checkbox("Scene brush",&enabled);
            if(enabled) {
                if(preview.owner!=&scene || preview.entity!=uint32_t(selected)) {
                    End(true);
                    preview.owner=&scene;
                    preview.entity=uint32_t(selected);
                    redraw=true;
                }
                constexpr const char* tools[]={"Add","Dig","Smooth","Flatten","Paint"};
                constexpr const char* layers[]={"Grass","Earth","Rock","Snow"};
                EditorUI::Combo("Brush",&tool,tools,5);
                EditorUI::SliderFloat("Radius",&radius,1.25f,10.f,"%.2f m");
                if(tool!=4) EditorUI::SliderFloat("Strength",&strength,.05f,1.f);
                if(tool==3) EditorUI::SliderFloat("Local Y",&level,-8.f,16.f,"%.2f m");
                if(tool==0 || tool==3 || tool==4) EditorUI::Combo("Layer",&layer,layers,4);
                ImGui::TextWrapped("Drag in Scene. Shift swaps Add / Dig. Right drag orbits. Esc cancels the stroke.");
            } else Suspend();
        }
        if(grid) {
            ImGui::Separator();
            ImGui::TextWrapped("%s%s",source.filename().string().c_str(),dirty?" *":"");
            if(dirty) ImGui::TextWrapped("Save the draft before switching terrain or closing the project.");
            ImGui::BeginDisabled(!stroke.empty());
            ImGui::BeginDisabled(undo.empty());
            if(DocumentCommands::Button("Undo",DocumentCommands::Action::Undo)) History(false);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(redo.empty());
            if(DocumentCommands::Button("Redo",DocumentCommands::Action::Redo)) History(true);
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!dirty);
            if(DocumentCommands::Button("Save terrain")) Save();
            ImGui::EndDisabled();
            ImGui::SameLine();
            if(ImGui::Button("Reload")) ImGui::OpenPopup("Reload voxel terrain?");
            if(ImGui::BeginPopupModal("Reload voxel terrain?",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextUnformatted("Discard the draft and its undo history?");
                if(ImGui::Button("Reload from disk")) {
                    auto data=std::make_unique<Grid>();
                    if(data->Decode(ReadSource(source))) Bind(source,handle,std::move(data));
                    else message="Invalid or missing .tcvoxel file.";
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if(ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            ImGui::EndDisabled();
        }
        if(!message.empty()) ImGui::TextWrapped("%s",message.c_str());
    }

    void VoxelTerrainTool::Canvas(const EditorViewportHandles& viewport,bool hover) {
        if(!Active() || ImGui::IsKeyPressed(ImGuiKey_Escape)) { End(true); return; }
        // The last mouse move and button release can arrive in one editor frame.
        Hover(viewport,hover);
        if(!ImGui::IsMouseDown(0)) End(false);
    }

    void VoxelTerrainTool::Hover(const EditorViewportHandles& viewport,bool hover) {
        auto& io=ImGui::GetIO();
        if(!hover || io.KeyAlt || io.MouseDown[1] || io.MouseDown[2] || !preview.mesh ||
           std::abs(glm::determinant(preview.world))<1e-8f) { connected=false; return; }
        glm::vec3 origin,direction;
        if(!viewport.ScreenToWorldRay({io.MousePos.x,io.MousePos.y},origin,direction)) return;
        auto inverse=glm::inverse(preview.world);
        glm::vec3 localOrigin=inverse*glm::vec4(origin,1), localDir=inverse*glm::vec4(direction,0);
        double distance=std::numeric_limits<double>::max();
        glm::dvec3 normal;
        if(!preview.mesh->IntersectRay(localOrigin,localDir,distance,normal)) { connected=false; return; }
        auto hit=localOrigin+localDir*float(distance);
        auto mode=Grid::Tool(io.KeyShift && tool<2?1-tool:tool);
        auto* draw=ImGui::GetWindowDrawList();
        auto color=mode==Grid::Tool::Dig?IM_COL32(255,133,71,255):IM_COL32(99,221,255,255);
        glm::vec3 n(normal);
        glm::vec3 tangent=glm::normalize(glm::cross(n,std::abs(n.y)<.9f?glm::vec3(0,1,0):glm::vec3(1,0,0)));
        glm::vec3 bitangent=glm::cross(n,tangent);
        glm::vec2 prev{},p{};
        bool valid=false;
        for(int i=0;i<=56;++i) {
            float a=6.2831853f*i/56;
            auto v=hit+radius*(std::cos(a)*tangent+std::sin(a)*bitangent);
            bool ok=viewport.WorldToScreen(glm::vec3(preview.world*glm::vec4(v,1)),p);
            if(ok && valid) {
                draw->AddLine({prev.x,prev.y},{p.x,p.y},IM_COL32(0,0,0,150),4);
                draw->AddLine({prev.x,prev.y},{p.x,p.y},color,2);
            }
            prev=p; valid=ok;
        }
        draw->AddCircleFilled(io.MousePos,3,color);
        if(ImGui::IsMouseClicked(0)) { stroke=grid->Encode(); connected=false; message.clear(); }
        if(stroke.empty()) return;
        if(connected && io.MouseDelta.x==0 && io.MouseDelta.y==0) return;
        float gap=glm::length(hit-last);
        if(connected && gap<radius*.22f) return;
        // Bridge fast lateral movement but avoid drawing through a gap into a
        // different surface when a ray slips from a ledge onto the floor.
        float depthJump=std::abs(glm::dot(hit-last,glm::normalize(localDir)));
        bool bridge=connected && (gap<radius*3 || depthJump<gap*.8f);
        int steps=bridge?std::max(1,int(std::ceil(gap/(radius*.45f)))):1;
        for(int i=1;i<=steps;++i) {
            auto pos=glm::mix(last,hit,float(i)/steps);
            if(grid->Stamp(mode,pos,radius,strength,layer,level)) rebuild=redraw=true;
        }
        last=hit;
        connected=true;
    }
}
