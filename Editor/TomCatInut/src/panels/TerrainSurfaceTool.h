#pragma once
#include "TomCat/Scene/EditorMeshPreview.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include <filesystem>
#include <utility>
#include <vector>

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
        bool Active() const {return preview.owner && tool>=0 && tool<TerrainSurfaceData::Settings;}
        bool Redraw() {return std::exchange(redraw,false);}
        void History(bool forward);
        bool Save();
        const std::string& Error() const {return error;}
        const TerrainSurfaceV2* GetActiveTerrainV2() const { return data.get(); }
        const glm::mat4& GetActiveTerrainWorld() const { return preview.world; }
    private:
        std::unique_ptr<TerrainSurfaceV2> data;
        std::filesystem::path path;      // Base path (e.g. Assets/Terrain/New Terrain.tcsurface)
        std::filesystem::path v2Dir;     // Versioned TCS2 directory (<stem>.tcterrain2)
        AssetHandle meshId{0},textureId{0};
        uint64_t savedHash = 0, savedPaintHash = 0;
        std::string error;
        EditorMeshPreview preview;
        bool changed=false,redraw=false,geometryDirty=false,textureDirty=false;
        bool strokeActive=false,upgradedFromLegacy=false;
        bool previewChunkLod=false;
        int previewForcedLod=0;
        std::vector<uint32_t> chunkLods;
        int tool=-1,layer=0;
        float radius=32,strength=0.65f,height=20,limit=600;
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
