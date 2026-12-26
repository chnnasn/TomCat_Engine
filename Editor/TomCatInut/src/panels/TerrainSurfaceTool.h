#pragma once
#include "TomCat/Scene/EditorMeshPreview.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/TerrainHeightmapIO.h"
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include <filesystem>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace TomCat {
    class EditorViewportHandles;

    class TerrainSurfaceTool {
    public:
        enum class ToolTab : int {
            None = -1,
            Tiles = 0,
            Paint = 1,
            Settings = 2
        };

        enum class PaintTool : int {
            RaiseLower = 0,
            SetHeight = 1,
            Smooth = 2,
            Stamp = 3,
            PaintTexture = 4,
            PaintHoles = 5,
            Road = 6
        };

        Entity Create(Scene& scene, const std::filesystem::path& assets);
        bool Inspector(Entity entity, bool editable);
        void Sync(Entity selected, bool editable);
        void Canvas(const EditorViewportHandles& view, bool hover);
        const EditorMeshPreview* Preview(Scene& scene, Entity selected);
        bool Dirty() const { return changed; }
        bool Active() const { return preview.owner && (activeTab == ToolTab::Tiles || activeTab == ToolTab::Paint); }
        bool Redraw() { return std::exchange(redraw, false); }
        void History(bool forward);
        bool Save();
        const std::string& Error() const { return error; }
        const TerrainSurfaceV2* GetActiveTerrainV2() const { return preview.owner ? data.get() : nullptr; }
        const glm::mat4& GetActiveTerrainWorld() const { return preview.world; }

        // Programmatic control for editor UI regression and layout verification.
        void SetActiveTab(ToolTab tab) { End(); activeTab = tab; }
        void SetPaintTool(PaintTool tool) { End(); paintTool = tool; }
        glm::ivec2 GetSelectedTile() const { return selectedTile; }
        void SetRoadPreviewSettingsForTest(int paintLayer,float halfWidth,float limit) {
            layer=paintLayer; radius=halfWidth; strength=1; roadCutFill=limit;
        }
        void SetSelectedTile(glm::ivec2 coord) { selectedTile = coord; }
        void MarkMutatedForTest() { changed = geometryDirty = textureDirty = redraw = true; SyncPendingSettingsFromData(); }

    private:
        std::unique_ptr<TerrainSurfaceV2> data;
        std::filesystem::path path;      // Base path (e.g. Assets/Terrain/New Terrain.tcsurface)
        std::filesystem::path v2Dir;     // Versioned TCS2 directory (<stem>.tcterrain2)
        AssetHandle meshId{ 0 }, textureId{ 0 };
        uint64_t savedHash = 0, savedPaintHash = 0;
        std::string error;
        std::string statusMessage;
        EditorMeshPreview preview;
        bool changed = false, redraw = false, geometryDirty = false, textureDirty = false;
        bool strokeActive = false, upgradedFromLegacy = false;
        bool previewChunkLod = false;
        int previewForcedLod = 0;
        std::vector<uint32_t> chunkLods;

        // 3-tab inspector state
        ToolTab activeTab = ToolTab::Paint;
        PaintTool paintTool = PaintTool::RaiseLower;
        int layer = 0;
        float radius = 12.0f, strength = 0.60f, height = 20.0f, falloff = 0.32f;
        float stampRotationDeg = 0.0f, stampHeightMeters = 24.0f;
        std::filesystem::path stampSourcePath;
        uint32_t stampWidth = 0, stampHeight = 0;
        std::vector<float> stampSamples;

        // Tile editing state
        glm::ivec2 selectedTile{ 0, 0 };
        glm::ivec2 hoveredEmptySlot{ 0, 0 };
        bool hasHoveredEmptySlot = false;
        int tileInitMode = 0; // 0=ContinueBoundary, 1=Flat, 2=Heightmap
        float flatTileHeight = 0.0f;
        int batchMin[2]{ -1, -1 };
        int batchMax[2]{ 1, 1 };

        // Pending size & precision draft (applied explicitly)
        float pendingTileSize = 256.0f;
        float pendingMaxHeight = 600.0f;
        int pendingResIndex = 0; // 0=65, 1=129, 2=257, 3=513
        bool proportionalHeightRemap = false;

        // Heightmap import modal state
        bool openImportModal = false;
        std::filesystem::path importSourcePath;
        TerrainHeightmapDecodeOptions importDecodeOpt{};
        TerrainHeightmapImportOptions importApplyOpt{};
        TerrainHeightmapImage importPreviewImg{};
        std::string importError;

        // Layer removal modal state
        int pendingRemoveLayer = -1;
        int removeLayerFallback = 0;

        glm::vec2 last{}, lastMouse{};
        double lastTime = 0;
        bool connected = false;
        float roadCutFill=4.f;
        bool roadPreview=false;
        glm::vec3 roadStart{};

        void End(bool cancel = false);
        bool Load(Entity e);
        void SyncPendingSettingsFromData();
        void ResetPreview();
        bool Write(bool first);
        void DrawTilesTab();
        void DrawPaintTab();
        void DrawSettingsTab(Entity e, bool& modified);
        void DrawLayerTextureSlot(const char* label, AssetHandle& handle, const char* colorSpace);
        void DrawHeightmapImportModal();
        void DrawRemoveLayerModal();
        void ReloadImportPreview();
        void DrawTileExpansionOverlay(const EditorViewportHandles& view, bool hover);
        void Brush(const EditorViewportHandles& view, bool hover);
        AssetHandle ImportLocalTextureIntoProject(const std::filesystem::path& sourceFile, const char* colorSpace, std::string& outError);
    };
}
