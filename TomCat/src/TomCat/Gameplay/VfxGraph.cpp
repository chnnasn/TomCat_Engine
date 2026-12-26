#include "tcpch.h"
#include "VfxGraph.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Renderer/Renderer3D.h"
#include <yaml-cpp/yaml.h>
#include <iomanip>
#include <sstream>
#include <functional>
#include <unordered_set>

namespace TomCat {
void VfxGraph::Expand()
{
    if (!Nodes.empty()) return;
    Entry=Ids[0];
    Nodes={{Ids[0],Interval>0?"Rate":"Burst",Interval>0?1/Interval:1,{Ids[1]}},
           {Ids[1],Sphere?"Sphere":"Cone",1,{Ids[2]}},
           {Ids[2],"GravityDrag",1,{Ids[3]}},
           {Ids[3],Stretched?"Stretched":"Billboard",1,{}}};
    Interval=0;
}

bool VfxGraph::Compile(std::vector<VfxGraph>& programs,std::string& error) const
{
    programs.clear();
    error.clear();
    if (Nodes.empty()) { programs.push_back(*this); return true; }
    try {
        std::unordered_map<uint32_t,const VfxNode*> byId;
        std::unordered_set<uint32_t> visited,stack;
        for (auto& n:Nodes)
            if (!n.Id || !byId.emplace(n.Id,&n).second || !std::isfinite(n.Value))
                throw std::invalid_argument("Invalid or duplicate node ID/value");
        uint32_t total=0,steps=0;
        // Each fork copies the current parameter state. Shared downstream nodes execute per path.
        std::function<void(uint32_t,VfxGraph,int)> walk=[&](uint32_t id,VfxGraph g,int pin) {
            auto fail=[&](const char* why){ throw std::invalid_argument(std::string(why)+" at node "+std::to_string(id)); };
            if (++steps>1024 || !byId.contains(id)) fail("Missing node or graph too large");
            if (!stack.insert(id).second) fail("Cycle");
            visited.insert(id);
            auto& n=*byId.at(id);
            const auto& op=n.Op;
            if (pin==0) {
                if (op!="Burst" && op!="Rate" && op!="Event") fail("Expected spawn");
                if (op=="Rate" && !(n.Value>0 && n.Value<=100000)) fail("Invalid rate");
                g.Interval=op=="Rate"?1/n.Value:0;
                pin=1;
            } else if (pin==1) {
                if (op!="Cone" && op!="Sphere" && op!="Point") fail("Expected initializer");
                g.Sphere=op!="Cone";
                if (op=="Point") g.Speed=0;
                pin=2;
            } else if (op=="Billboard" || op=="Stretched") {
                if (!n.Links.empty()) fail("Output cannot have links");
                g.Stretched=op=="Stretched";
                if (programs.size()>=32 || (total+=g.Count)>100000 || !(g.Duration()<=600)) fail("Particle budget exceeded");
                programs.push_back(std::move(g));
                stack.erase(id);
                return;
            } else if (op=="GravityDrag") { g.Gravity=Gravity; g.Drag=Drag; }
            else if (op=="Gravity") g.Gravity=Gravity*n.Value;
            else if (op=="Drag") g.Drag=Drag*n.Value;
            else if (op=="Scale") { g.Size*=n.Value; g.EndSize*=n.Value; }
            else if (op=="Speed") g.Speed*=n.Value;
            else if (op=="Lift") g.Lift+=n.Value;
            else if (op=="Kill") g.Lifetime=std::min(g.Lifetime,n.Value);
            else if (op=="Tint") { g.Color*=glm::vec4(n.Value,n.Value,n.Value,1); g.EndColor*=glm::vec4(n.Value,n.Value,n.Value,1); }
            else fail("Invalid particle operation");
            if (!(g.Size>0 && g.Size<=100 && g.EndSize<=100 && g.Lifetime>0 &&
                std::abs(g.Speed)<=10000 && std::abs(g.Lift)<=10000 && std::abs(g.Gravity)<=10000 &&
                g.Drag>=0 && g.Drag<=100) || (op=="Tint" && !(n.Value>=0 && n.Value<=32))) fail("Invalid parameter");
            for(int k=0;k<3;++k) if (!(g.Color[k]<=32 && g.EndColor[k]<=32)) fail("Color out of range");
            if (n.Links.empty()) fail("Unconnected output");
            std::unordered_set<uint32_t> unique;
            for (auto next:n.Links) {
                if (!unique.insert(next).second) fail("Duplicate link");
                walk(next,g,pin);
            }
            stack.erase(id);
        };
        auto base=*this;
        base.Nodes.clear();
        base.Drag=base.Gravity=0;
        base.Ids={1,2,3,4};
        walk(Entry,base,0);
        if (visited.size()!=Nodes.size()) throw std::invalid_argument("Unreachable node");
        return true;
    } catch (const std::exception& ex) { programs.clear(); error=ex.what(); return false; }
}

bool VfxGraph::Parse(const std::string& source,std::string& error)
{
    error.clear();
    try
    {
        auto root=YAML::Load(source);
        int version=root["Version"].as<int>();
        if (version<1 || version>3) throw std::invalid_argument("Unknown VFX version");
        VfxGraph g;
        g.Count=root["Count"].as<uint32_t>();
        g.Lifetime=root["Lifetime"].as<float>();
        g.Speed=root["Speed"].as<float>();
        g.Lift=root["Lift"].as<float>();
        g.Gravity=root["Gravity"].as<float>();
        if (version==3) {
            auto nodes=root["Nodes"];
            if (!nodes.IsSequence() || nodes.size()>64 || !nodes.size()) throw std::invalid_argument("Expected 1-64 graph nodes");
            g.Entry=root["Entry"].as<uint32_t>();
            for (auto n:nodes) {
                VfxNode node{n["Id"].as<uint32_t>(),n["Op"].as<std::string>(),n["Value"].as<float>(1)};
                if (!n["Links"].IsSequence() || n["Links"].size()>16) throw std::invalid_argument("Invalid output pins");
                for (auto next:n["Links"]) node.Links.push_back(next.as<uint32_t>());
                g.Nodes.push_back(std::move(node));
            }
        }
        if (version==2)
        {
            auto nodes=root["Nodes"];
            if (!nodes.IsSequence() || nodes.size()!=4) throw std::invalid_argument("Expected four VFX stages");
            std::unordered_map<uint32_t,YAML::Node> graph;
            for (auto n:nodes)
            {
                auto id=n["Id"].as<uint32_t>();
                if (!id || !graph.emplace(id,n).second) throw std::invalid_argument("Invalid or duplicate VFX node");
            }
            uint32_t next=root["Entry"].as<uint32_t>();
            for (int stage=0;stage<4;++stage)
            {
                auto it=graph.find(next);
                if (it==graph.end()) throw std::invalid_argument("Missing link or cycle at node "+std::to_string(next));
                auto node=it->second;
                auto op=node["Op"].as<std::string>();
                g.Ids[stage]=next;
                if ((stage==0 && op!="Burst") || (stage==1 && op!="Cone" && op!="Sphere") ||
                    (stage==2 && op!="GravityDrag") || (stage==3 && op!="Billboard" && op!="Stretched"))
                    throw std::invalid_argument("Invalid operation or pin type at node "+std::to_string(next));
                if (stage==1) g.Sphere=op=="Sphere";
                if (stage==3) g.Stretched=op=="Stretched";
                next=node["Next"].as<uint32_t>();
                graph.erase(it);
            }
            if (next) throw std::invalid_argument("Output cannot link to another node");
        }
        if (version>=2) {
            if (root["Interval"]) g.Interval=root["Interval"].as<float>();
            g.Drag=root["Drag"].as<float>();
            g.Size=root["Size"].as<float>();
            g.EndSize=root["EndSize"].as<float>();
            g.Additive=root["Additive"].as<bool>();
            auto color=[](YAML::Node n) {
                if (!n.IsSequence() || n.size()!=4) throw std::invalid_argument("Expected RGBA");
                glm::vec4 value;
                for (int i=0;i<4;++i) {
                    value[i]=n[i].as<float>();
                    if (!(value[i]>=0 && value[i]<=(i==3?1:32))) throw std::invalid_argument("Invalid RGBA");
                }
                return value;
            };
            g.Color=color(root["Color"]);
            g.EndColor=color(root["EndColor"]);
        }
        if (!g.Count || g.Count>100000 || !(g.Lifetime>0 && g.Lifetime<=120) ||
            !(std::abs(g.Speed)<=10000 && std::abs(g.Lift)<=10000 && std::abs(g.Gravity)<=10000 &&
              g.Drag>=0 && g.Drag<=100 && g.Size>0 && g.Size<=100 && g.EndSize>=0 && g.EndSize<=100))
            throw std::invalid_argument("Invalid particle capacity, lifetime, velocity or size");
        if (!(g.Interval>=0 && g.Duration()<=600)) throw std::invalid_argument("Invalid emission interval");
        std::vector<VfxGraph> programs;
        if (version==3 && !g.Compile(programs,error)) return false;
        *this=g;
        return true;
    }
    catch (const std::exception& ex) { error=ex.what(); return false; }
}

std::string VfxGraph::Serialize() const
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out<<std::setprecision(9)<<std::boolalpha;
    const char* ops[]={"Burst",Sphere?"Sphere":"Cone","GravityDrag",Stretched?"Stretched":"Billboard"};
    if (!Nodes.empty()) {
        out<<"{\n  \"Version\": 3, \"Entry\": "<<Entry<<", \"Nodes\": [\n";
        for(size_t i=0;i<Nodes.size();++i) {
            const auto& n=Nodes[i];
            out<<"    {\"Id\": "<<n.Id<<", \"Op\": \""<<n.Op<<"\", \"Value\": "<<n.Value<<", \"Links\": [";
            for(size_t k=0;k<n.Links.size();++k) out<<(k?",":"")<<n.Links[k];
            out<<"]}"<<(i+1==Nodes.size()?"\n":",\n");
        }
    } else {
    out<<"{\n  \"Version\": 2, \"Entry\": "<<Ids[0]<<", \"Nodes\": [\n";
    for (size_t i=0;i<4;++i)
        out<<"    {\"Id\": "<<Ids[i]<<", \"Op\": \""<<ops[i]<<"\", \"Next\": "<<(i<3?Ids[i+1]:0)<<"}"<<(i==3?"\n":",\n");
    }
    out<<"  ],\n  \"Count\": "<<Count<<", \"Lifetime\": "<<Lifetime<<", \"Speed\": "<<Speed<<", \"Lift\": "<<Lift
       <<", \"Gravity\": "<<Gravity<<", \"Drag\": "<<Drag<<",\n  \"Size\": "<<Size<<", \"EndSize\": "<<EndSize<<", \"Interval\": "<<Interval
       <<", \"Additive\": "<<Additive;
    auto color=[&](const char* name,glm::vec4 v) { out<<",\n  \""<<name<<"\": ["<<v.r<<","<<v.g<<","<<v.b<<","<<v.a<<"]"; };
    color("Color",Color); color("EndColor",EndColor);
    return out.str()+"\n}\n";
}

glm::vec3 VfxGraph::Offset(uint32_t i,float age,uint64_t seed) const
{
    age=std::max(0.f,age-Interval*i);
    float theta=6.283185307f*(float(seed&65535)/65536.f+float(i)/Count);
    float y=Sphere ? (float((i*40503u)&65535u)/32768.f-1.f) : 0.f;
    float radius=std::sqrt(std::max(0.f,1-y*y))*Speed;
    glm::vec3 velocity{std::sin(theta)*radius,Lift+(Sphere?y*Speed:float(i%3)),std::cos(theta)*radius};
    float travel=Drag>.001f ? (1-std::exp(-Drag*age))/Drag : age;
    return velocity*travel+glm::vec3(0,.5f*Gravity*age*age,0);
}

namespace Vfx {
struct Instances {
    std::unordered_map<uint64_t,std::vector<VfxGraph>> Graphs;
    std::vector<VfxBurst> Bursts;
};
static std::unordered_map<Scene*,Instances> worlds;
bool Spawn(Scene& scene,uint64_t graph,glm::vec3 position,uint64_t seed)
{
    if (!Renderer3D::GpuParticlesAvailable() || !std::isfinite(position.x+position.y+position.z)) return false;
    auto& world=worlds[&scene];
    if (!world.Graphs.contains(graph))
    {
        auto asset=AssetManager::Get().LoadTypedArtifact<AssetType::VisualEffect>(AssetHandle(graph));
        VfxGraph compiled;
        std::string error;
        if (!asset.Succeeded() || !compiled.Parse(std::string(asset.Artifact.Bytes.begin(),asset.Artifact.Bytes.end()),error))
            return false;
        std::vector<VfxGraph> programs;
        if (!compiled.Compile(programs,error)) return false;
        world.Graphs.emplace(graph,std::move(programs));
    }
    auto& program=world.Graphs.at(graph);
    uint32_t count=0;
    for (auto& p:program) count+=p.Count;
    for (auto& b:world.Bursts) count+=b.Graph.Count;
    if (count>100000 || world.Bursts.size()+program.size()>256) return false;
    for(auto& p:program) world.Bursts.push_back({p,position,seed});
    return true;
}
void Advance(Scene& scene,float dt)
{
    auto it=worlds.find(&scene);
    if (it==worlds.end()) return;
    std::erase_if(it->second.Bursts,[dt](auto& b){ b.Age+=dt; return b.Age>=b.Graph.Duration(); });
}
void Submit(Scene& scene)
{
    auto it=worlds.find(&scene);
    if (it!=worlds.end()) for (auto& b:it->second.Bursts) Renderer3D::SubmitBurst(b);
}
void Clear(Scene& scene) { worlds.erase(&scene); }
}
}
