#pragma once
#include "TomCat/Scene/EditorMeshPreview.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/VoxelTerrainData.h"
#include <filesystem>
#include <functional>
#include <utility>

namespace TomCat {
    class EditorViewportHandles;
    class EditorCamera;

    class VoxelTerrainTool {
    public:
        void Panel(const std::filesystem::path& folder, Scene& scene, Entity selected,
            EditorCamera& camera, bool edit, const std::function<void(Entity)>& created);
        void Canvas(const EditorViewportHandles& viewport, bool hover);
        void Suspend();
        bool Active() const { return enabled && preview.owner; }
        bool Dirty() const { return dirty; }
        bool Save();
        void History(bool redo);
        const EditorMeshPreview* Preview(Scene& scene,Entity selected);
        bool TakeRedraw() { return std::exchange(redraw,false); }
    private:
        using Grid=VoxelTerrainData;
        std::unique_ptr<Grid> grid;
        std::filesystem::path source;
        std::string saved,message;
        AssetHandle handle{0};
        EditorMeshPreview preview;
        bool enabled=false,dirty=false,redraw=false,rebuild=true;
        int tool=0,layer=0;
        float radius=3,strength=.85f,level=0;
        std::vector<std::string> undo,redo;
        std::string stroke;
        glm::vec3 last{};
        bool connected=false;

        void End(bool cancel);
        void Hover(const EditorViewportHandles& viewport,bool hover);
        void Bind(const std::filesystem::path& path,AssetHandle asset,std::unique_ptr<Grid> data);
        Entity Create(const std::filesystem::path& folder,Scene& scene);
        bool Matches(Scene& scene,Entity selected) const;
    };
}
