#pragma once
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace TomCat {
class Scene;

struct VfxNode {
    uint32_t Id=0;
    std::string Op;
    float Value=1;
    std::vector<uint32_t> Links;
};
// Source DAGs compile to bounded, independent draw programs. Legacy chains are already programs.
struct VfxGraph
{
    uint32_t Count=64;
    float Lifetime=.45f, Speed=4, Lift=2, Gravity=-10, Drag=0, Size=.08f, EndSize=.01f;
    glm::vec4 Color{1,.65f,.1f,1}, EndColor{1,.1f,.02f,0};
    float Interval=0;
    float Duration() const { return Lifetime+Interval*float(Count-1); }
    bool Sphere=false, Stretched=false, Additive=true;
    std::array<uint32_t,4> Ids{1,2,3,4};
    uint32_t Entry=0;
    std::vector<VfxNode> Nodes;
    void Expand();
    bool Compile(std::vector<VfxGraph>& programs,std::string& error) const;
    bool Parse(const std::string& source, std::string& error);
    std::string Serialize() const;
    glm::vec3 Offset(uint32_t index,float age,uint64_t seed) const;
};
struct VfxBurst
{
    VfxGraph Graph;
    glm::vec3 Origin;
    uint64_t Seed;
    float Age=0;
};
namespace Vfx {
    bool Spawn(Scene& scene,uint64_t graph,glm::vec3 position,uint64_t seed);
    void Advance(Scene& scene,float dt);
    void Submit(Scene& scene);
    void Clear(Scene& scene);
}
}
