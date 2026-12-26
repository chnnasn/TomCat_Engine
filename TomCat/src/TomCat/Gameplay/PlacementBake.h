#pragma once
#include <glm/glm.hpp>
#include <string>
#include <vector>
#include <cstdint>

namespace TomCat {
class Scene;
class TerrainSurfaceV2;
struct PlacementRule
{
    uint32_t Side=8, Prototypes=1;
    float CellSize=32, MinNormalY=.8f;
    uint64_t Seed=1;
    bool Parse(const std::string& source,std::string& error);
};
struct PlacementBake
{
    struct Batch
    {
        uint64_t Entity;
        uint32_t Prototype;
        std::string Label, Encoded, Previous;
        bool Exists;
    };
    uint32_t Count=0, Added=0, Updated=0, Unchanged=0, Protected=0;
    std::vector<Batch> Changes;
    static PlacementBake Preview(Scene& scene,uint64_t terrainID,uint64_t ruleID,
        const TerrainSurfaceV2& terrain,const glm::mat4& world,const PlacementRule& rule,glm::ivec2 tile);
    bool Apply(Scene& scene) const;
};
}
