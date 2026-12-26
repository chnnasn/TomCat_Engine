#pragma once
#include "TomCat/Gameplay/VfxGraph.h"
#include "TomCat/Gameplay/PlacementBake.h"
#include <filesystem>
#include <map>
#include <optional>

namespace TomCat {
class Entity;
class GameplayToolsPanel
{
    struct Draft {
        std::filesystem::path Path;
        VfxGraph Graph;
        std::vector<VfxGraph> Undo,Redo;
        std::string Baseline,Status;
        bool Valid=false,Dirty=false,Editing=false;
        int Stage=0,Seed=42,NewOperation=0,SelectedNode=0;
        float Age=0;
        bool Playing=true;
    };
    std::map<uint64_t,Draft> m_Drafts;
    std::filesystem::path m_Root,m_RulePath;
    uint64_t m_Graph=0,m_Rule=0;
    int m_X=0,m_Z=0;
    std::string m_Message,m_RuleText;
    uint64_t m_Terrain=0,m_SurfaceHash=0;
    glm::mat4 m_World{1};
    std::optional<PlacementBake> m_Plan;
    void GraphUI(Draft& doc,bool editing);
    static void Reload(Draft& doc);
public:
    bool ShowGraph=false,ShowPlacement=false;
    bool PlacementChanged=false;
    void Sync(const std::filesystem::path& root);
    void Open(uint64_t handle,bool effect);
    bool Render(Entity selected,const TerrainSurfaceV2* terrain,const glm::mat4& world,bool editing);
};
}
