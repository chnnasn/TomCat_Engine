#pragma once
#include "TomCat/Scene/EditorMeshPreview.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/TerrainSurfaceData.h"
#include <filesystem>
#include <utility>

namespace TomCat {
    class EditorViewportHandles;
    class TerrainSurfaceTool {
    public:
        Entity Create(Scene& scene,const std::filesystem::path& assets);
        bool Inspector(Entity entity,bool editable);
        void Sync(Entity selected,bool editable);
        void Canvas(const EditorViewportHandles& view,bool hover);
        const EditorMeshPreview* Preview(Scene& scene,Entity selected);
        bool Dirty() const {return changed;}
        bool Active() const {return preview.owner && tool>=0 && tool<Data::Settings;}
        bool Redraw() {return std::exchange(redraw,false);}
        void History(bool forward);
        bool Save();
        const std::string& Error() const {return error;}
    private:
        using Data=TerrainSurfaceData;
        std::unique_ptr<Data> data;
        std::filesystem::path path;
        AssetHandle meshId{0},textureId{0};
        std::string saved,error,stroke;
        std::vector<std::string> undo,redo;
        EditorMeshPreview preview;
        bool changed=false,redraw=false,geometryDirty=false,textureDirty=false;
        int tool=-1,layer=1;
        float radius=32,strength=1,height=20,limit=600;
        glm::vec2 last{},lastMouse{};
        double lastTime=0;
        bool connected=false;
        void End(bool cancel=false);
        bool Load(Entity e);
        void ResetPreview();
        bool Write(bool first);
        void Brush(const EditorViewportHandles& view,bool hover);
    };
}
