#include "tcpch.h"
#include "PlacementBake.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cmath>

namespace TomCat {
namespace {
uint64_t Mix(uint64_t n)
{
    n=(n^(n>>30))*0xbf58476d1ce4e5b9ULL;
    n=(n^(n>>27))*0x94d049bb133111ebULL;
    return n^(n>>31);
}
uint64_t Coordinates(int32_t x,int32_t z) { return (uint64_t(uint32_t(x))<<32)|uint32_t(z); }
std::string Stamp(const std::string& prefix,const std::string& data)
{
    uint64_t h=14695981039346656037ULL;
    for (unsigned char c:data) h=(h^c)*1099511628211ULL;
    return prefix+std::to_string(h);
}
}
bool PlacementRule::Parse(const std::string& source,std::string& error)
{
    try {
        auto doc=YAML::Load(source);
        PlacementRule rule;
        rule.Side=doc["Side"].as<uint32_t>();
        rule.Seed=doc["Seed"].as<uint64_t>();
        rule.CellSize=doc["CellSize"].as<float>();
        rule.Prototypes=doc["Prototypes"].as<uint32_t>();
        if (doc["MinNormalY"]) rule.MinNormalY=doc["MinNormalY"].as<float>();
        if (doc["Version"].as<int>()!=1 || !rule.Side || rule.Side>256 || !rule.Prototypes ||
            rule.Prototypes>16 || !(rule.CellSize>=.001f && rule.CellSize<=10000) ||
            !(rule.MinNormalY>=0 && rule.MinNormalY<=1)) throw std::invalid_argument("Invalid PCG limits");
        *this=rule;
        error.clear();
        return true;
    } catch (const std::exception& e) { error=e.what(); return false; }
}

PlacementBake PlacementBake::Preview(Scene& scene,uint64_t terrainID,uint64_t ruleID,
    const TerrainSurfaceV2& surface,const glm::mat4& world,const PlacementRule& rule,glm::ivec2 tile)
{
    PlacementBake plan;
    if (!terrainID || !ruleID || !rule.Prototypes || rule.Prototypes>16 || rule.Side>256 ||
        !rule.Side || std::abs(double(tile.x))>100000 || std::abs(double(tile.y))>100000 ||
        !(rule.CellSize>0 && surface.Spacing>0)) throw std::invalid_argument("Invalid PCG tile");
    std::vector<FoliageComponent> groups(rule.Prototypes);
    float d=surface.Spacing;
    for (uint32_t z=0;z<rule.Side;++z)
    for (uint32_t x=0;x<rule.Side;++x)
    {
        int gx=tile.x*int(rule.Side)+int(x),gz=tile.y*int(rule.Side)+int(z);
        uint64_t id=Mix(Coordinates(gx,gz)^rule.Seed);
        float px=(gx+float(id&65535)/65536.f)*rule.CellSize;
        float pz=(gz+float((id>>16)&65535)/65536.f)*rule.CellSize;
        if (!surface.ContainsLocalXZ(px,pz) || surface.IsHoleCell(int(std::floor(px/d)),int(std::floor(pz/d)))) continue;
        float h=surface.SampleHeightBilinear(px,pz);
        auto delta=[&](float a,float b) {
            return surface.ContainsLocalXZ(a,b) ? surface.SampleHeightBilinear(a,b)-h : 0.f;
        };
        auto n=glm::normalize(glm::vec3(-delta(px+d,pz),d,-delta(px,pz+d)));
        if (!(n.y>=rule.MinNormalY)) continue;
        const auto point=glm::vec3(world*glm::vec4(px,h,pz,1));
        if (!std::isfinite(point.x+point.y+point.z)) throw std::invalid_argument("Invalid terrain position");
        groups[Mix(id)%rule.Prototypes].Instances.push_back({point,float((id>>32)&65535)*6.283185307f/65536,
            .75f+.5f*float(id>>48)/65536,float(id%628)*.01f});
        ++plan.Count;
    }

    // The UUID is independent of seed and generation order. A changed name or payload opts out.
    for (uint32_t i=0;i<16;++i)
    {
        uint64_t uuid=Mix(Mix(terrainID)^Mix(ruleID+0xf59a726bULL)^Mix(Coordinates(tile.x,tile.y))^Mix(i+1));
        if (!uuid) throw std::invalid_argument("Invalid generated id");
        auto e=scene.FindEntityByUUID(UUID(uuid));
        std::string prefix="PCG "+std::to_string(ruleID)+" "+std::to_string(tile.x)+"/"+std::to_string(tile.y)
            +" #"+std::to_string(i)+" ";
        std::string previous;
        if (e)
        {
            if (!e.HasComponent<FoliageComponent>()) { ++plan.Protected; continue; }
            auto old=e.ReadComponent<FoliageComponent>();
            if (!old.InstancesDirtyFromEncoded) old.SyncEncodedFromInstances();
            previous=old.EncodedInstances;
            if (Stamp(prefix,previous)!=e.GetName()) { ++plan.Protected; continue; }
        }
        if (i>=groups.size()) {
            if (!e) continue;
            groups.resize(i+1);
        }
        auto& group=groups[i];
        if (group.Instances.empty() && !e) continue;
        group.SyncEncodedFromInstances();
        if (previous==group.EncodedInstances) { ++plan.Unchanged; continue; }
        plan.Changes.push_back({uuid,i,Stamp(prefix,group.EncodedInstances),group.EncodedInstances,previous,bool(e)});
        if (e) ++plan.Updated; else ++plan.Added;
    }
    return plan;
}

bool PlacementBake::Apply(Scene& scene) const
{
    for (const auto& b:Changes)
    {
        auto e=scene.FindEntityByUUID(UUID(b.Entity));
        if (bool(e)!=b.Exists) return false;
        if (!e) continue;
        if (!e.HasComponent<FoliageComponent>()) return false;
        auto old=e.ReadComponent<FoliageComponent>();
        if (!old.InstancesDirtyFromEncoded) old.SyncEncodedFromInstances();
        if (old.EncodedInstances!=b.Previous || e.GetName()!=Stamp(b.Label.substr(0,b.Label.rfind(' ')+1),b.Previous)) return false;
    }
    for (const auto& b:Changes)
    {
        auto e=b.Exists ? scene.FindEntityByUUID(UUID(b.Entity)) : scene.CreateEntityWithUUID(UUID(b.Entity),b.Label);
        auto& fc=b.Exists ? e.GetComponent<FoliageComponent>() : e.AddComponent<FoliageComponent>();
        if (!b.Exists) {
            fc.PrimitiveType=5;
            fc.Color={.15f+.04f*(b.Prototype%4),.43f+.08f*(b.Prototype%3),.16f,1};
        }
        e.GetComponent<Tag>()._Tag=b.Label;
        fc.EncodedInstances=b.Encoded;
        fc.InstancesDirtyFromEncoded=true;
        fc.EnsureInstancesDecoded();
    }
    return true;
}
}
