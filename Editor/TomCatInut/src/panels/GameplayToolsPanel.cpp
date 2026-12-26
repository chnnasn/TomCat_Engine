#include "panels/GameplayToolsPanel.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Editor/EditorControls.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include <imgui.h>
#include <fstream>
#include <algorithm>
#include <cmath>

namespace TomCat {
namespace {
std::string ReadSource(const std::filesystem::path& path)
{
    std::ifstream file(path,std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file),{});
}
}
void GameplayToolsPanel::Sync(const std::filesystem::path& root)
{
    if (root==m_Root) return;
    *this=GameplayToolsPanel{};
    m_Root=root;
}
void GameplayToolsPanel::Reload(Draft& doc)
{
    auto path=doc.Path;
    doc=Draft{};
    doc.Path=path;
    doc.Baseline=ReadSource(path);
    doc.Valid=doc.Graph.Parse(doc.Baseline,doc.Status);
}
void GameplayToolsPanel::Open(uint64_t handle,bool effect)
{
    auto path=AssetManager::Get().ResolvePath(AssetHandle(handle));
    if (effect)
    {
        auto [it,added]=m_Drafts.try_emplace(handle);
        auto& doc=it->second;
        doc.Path=path;
        if (added || !doc.Dirty) Reload(doc);
        m_Graph=handle;
        ShowGraph=true;
    }
    else
    {
        m_Rule=handle;
        m_RulePath=path;
        m_Plan.reset();
        m_Message.clear();
        ShowPlacement=true;
    }
}
void GameplayToolsPanel::GraphUI(Draft& doc,bool editing)
{
    auto& g=doc.Graph;
    ImGui::BeginDisabled(!editing || !doc.Valid);
    if (ImGui::Button("Save") && doc.Dirty)
    {
        VfxGraph check;
        std::string data=g.Serialize();
        if (AssetManager::Get().ResolvePath(AssetHandle(m_Graph))!=doc.Path || ReadSource(doc.Path)!=doc.Baseline)
            doc.Status="File changed outside this draft. Reload before saving.";
        else if (check.Parse(data,doc.Status) && FileSystem::WriteFileAtomically(doc.Path,data,doc.Status))
        {
            doc.Baseline=data;
            doc.Dirty=false;
            doc.Status=uint64_t(AssetManager::Get().ImportAsset(doc.Path)) ? "Saved" : "Saved, import failed";
        }
    }
    auto history=[&](const char* label,auto& from,auto& to) {
        ImGui::SameLine();
        ImGui::BeginDisabled(from.empty());
        if (ImGui::Button(label) && !from.empty())
        {
            to.push_back(g); g=from.back(); from.pop_back();
            doc.Dirty=true;
        }
        ImGui::EndDisabled();
    };
    history("Undo",doc.Undo,doc.Redo);
    history("Redo",doc.Redo,doc.Undo);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Reload"))
    {
        if (doc.Dirty) ImGui::OpenPopup("Discard draft?");
        else Reload(doc);
    }
    if (ImGui::BeginPopup("Discard draft?"))
    {
        if (ImGui::Button("Discard changes and reload")) { Reload(doc); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    if (!doc.Status.empty()) ImGui::TextWrapped("%s",doc.Status.c_str());
    if (!doc.Valid) return;

    const char* stage[]={"Spawn","Initialize","Update","Output"};
    const char* op[]={"Burst",g.Sphere?"Sphere":"Cone","Gravity + Drag",g.Stretched?"Stretched":"Billboard"};
    float width=ImGui::GetContentRegionAvail().x,em=ImGui::GetFontSize();
    VfxGraph before=g;
    bool changed=false;
    ImGui::BeginDisabled(!editing);
    if (g.Nodes.empty() && ImGui::Button("Edit node connections")) { g.Expand(); changed=true; }
    if (!g.Nodes.empty()) {
        const char* operations[]={"Burst","Event","Rate","Cone","Sphere","Point","GravityDrag","Gravity","Drag",
            "Speed","Lift","Scale","Kill","Tint","Billboard","Stretched"};
        auto label=[](const VfxNode& n){ return std::to_string(n.Id)+"  "+n.Op; };
        ImGui::SetNextItemWidth(std::max(80.f,width-em*6));
        ImGui::Combo("##operation",&doc.NewOperation,operations,IM_ARRAYSIZE(operations));
        ImGui::SameLine();
        if (ImGui::Button("Add node") && g.Nodes.size()<64) {
            uint32_t id=1;
            while (std::ranges::any_of(g.Nodes,[&](auto& n){ return n.Id==id; })) ++id;
            doc.SelectedNode=int(g.Nodes.size());
            g.Nodes.push_back({id,operations[doc.NewOperation]});
            changed=true;
        }
        doc.SelectedNode=std::clamp(doc.SelectedNode,0,int(g.Nodes.size())-1);
        if (ImGui::BeginChild("Nodes",{0,em*9},true,ImGuiWindowFlags_HorizontalScrollbar)) {
            // Lay out the graph from the entry. Orphans and invalid cycles remain selectable.
            const auto start=ImGui::GetCursorScreenPos();
            auto* draw=ImGui::GetWindowDrawList();
            std::map<uint32_t,size_t> indices;
            std::map<uint32_t,int> levels;
            for (size_t i=0;i<g.Nodes.size();++i) indices[g.Nodes[i].Id]=i;
            std::vector<uint32_t> pending{g.Entry};
            levels[g.Entry]=0;
            for (size_t i=0;i<pending.size();++i) {
                auto id=pending[i];
                if (!indices.contains(id)) continue;
                for (auto next:g.Nodes[indices[id]].Links)
                    if (levels.emplace(next,levels[id]+1).second) pending.push_back(next);
            }
            float w=std::max(7.5f*em,ImGui::CalcTextSize("GravityDrag").x+2*em),h=2.65f*em;
            std::vector<ImVec2> pos;
            std::map<int,int> rows;
            for (const auto& n:g.Nodes) {
                int level=levels.contains(n.Id)?levels[n.Id]:0;
                pos.push_back({start.x+(w+2*em)*level,start.y+(h+em)*rows[level]++});
            }
            for (size_t i=0;i<g.Nodes.size();++i) {
                for (auto link:g.Nodes[i].Links) {
                    if (!indices.contains(link)) continue;
                    auto dest=pos[indices[link]];
                    ImVec2 a(pos[i].x+w,pos[i].y+h*.5f), b(dest.x,dest.y+h*.5f);
                    auto color=ImGui::GetColorU32(int(i)==doc.SelectedNode ? ImGuiCol_CheckMark : ImGuiCol_TextDisabled);
                    draw->AddBezierCubic(a,{a.x+em,a.y},{b.x-em,b.y},b,color,2);
                    draw->AddTriangleFilled(b,{b.x-.45f*em,b.y-.25f*em},{b.x-.45f*em,b.y+.25f*em},color);
                }
            }
            for(int i=0;i<int(g.Nodes.size());++i) {
                const auto& node=g.Nodes[i];
                ImGui::SetCursorScreenPos(pos[i]);
                ImGui::PushID(i);
                auto text=std::string(node.Id==g.Entry?"Entry ":"#")+std::to_string(node.Id)+"\n"+node.Op;
                const bool selected=doc.SelectedNode==i;
                if (selected) ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if (ImGui::Button(text.c_str(),{w,h})) doc.SelectedNode=i;
                if (selected) ImGui::PopStyleColor();
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        auto& node=g.Nodes[doc.SelectedNode];
        if (node.Op=="Burst" || node.Op=="Rate" || node.Op=="Event") {
            if (ImGui::Button("Set entry")) { g.Entry=node.Id; changed=true; }
        }
        if (node.Op=="Rate" || node.Op=="Speed" || node.Op=="Scale" || node.Op=="Kill" ||
            node.Op=="Tint" || node.Op=="Gravity" || node.Op=="Drag" || node.Op=="Lift")
            changed|=EditorUI::DragFloat(node.Op=="Rate"?"Particles / s":node.Op=="Lift"?"Added lift":
                node.Op=="Kill"?"Max life (s)":"Multiplier",&node.Value,.01f,-10000,100000);
        if (node.Op!="Billboard" && node.Op!="Stretched" && ImGui::BeginCombo("Links","Connect / disconnect")) {
            for(auto& candidate:g.Nodes) {
                if(candidate.Id==node.Id) continue;
                auto it=std::find(node.Links.begin(),node.Links.end(),candidate.Id);
                if (ImGui::Selectable(label(candidate).c_str(),it!=node.Links.end())) {
                    if (it!=node.Links.end()) node.Links.erase(it);
                    else if(node.Links.size()<16) node.Links.push_back(candidate.Id);
                    changed=true;
                }
            }
            ImGui::EndCombo();
        }
        if (g.Nodes.size()>1 && node.Id!=g.Entry && ImGui::Button("Remove node")) {
            for(auto& other:g.Nodes) std::erase(other.Links,node.Id);
            g.Nodes.erase(g.Nodes.begin()+doc.SelectedNode);
            changed=true;
        }
        ImGui::Combo("Parameters",&doc.Stage,stage,4);
    }
    else if (width<em*37) ImGui::Combo("Stage",&doc.Stage,stage,4);
    else
    {
        float arrow=em*1.6f;
        float w=(width-arrow*3)/4;
        auto pos=ImGui::GetCursorScreenPos();
        for (int i=0;i<4;++i)
        {
            ImGui::SetCursorScreenPos({pos.x+i*(w+arrow),pos.y});
            ImGui::PushID(i);
            std::string text=std::string(stage[i])+"\n"+op[i];
            if (i==doc.Stage) ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            bool selected=ImGui::Button(text.c_str(),{w,em*3});
            if (i==doc.Stage) ImGui::PopStyleColor();
            if (selected) doc.Stage=i;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Node %u",g.Ids[i]);
            if (i<3) {
                auto p=ImGui::GetItemRectMax();
                float y=p.y-1.5f*em;
                auto color=ImGui::GetColorU32(ImGuiCol_TextDisabled);
                ImGui::GetWindowDrawList()->AddLine({p.x,y},{p.x+arrow,y},color,2);
                ImGui::GetWindowDrawList()->AddTriangleFilled({p.x+arrow,y},{p.x+arrow-6,y-4},{p.x+arrow-6,y+4},color);
            }
            ImGui::PopID();
        }
    }
    ImGui::Separator();
    int count=int(g.Count);
    auto field=[&](const char* label,float& value,float lo,float hi) {
        if (EditorUI::DragFloat(label,&value,.01f,lo,hi)) { value=std::clamp(value,lo,hi); changed=true; }
    };
    switch(doc.Stage)
    {
    case 0:
        if (EditorUI::InputInt("Burst count",&count)) { g.Count=std::clamp(count,1,100000); changed=true; }
        break;
    case 1:
        if (g.Nodes.empty()) changed|=EditorUI::Checkbox("Sphere instead of cone",&g.Sphere);
        field("Lifetime (s)",g.Lifetime,.01f,120);
        field("Speed (m/s)",g.Speed,0,10000);
        field("Lift (m/s)",g.Lift,-10000,10000);
        break;
    case 2:
        field("Gravity (m/s2)",g.Gravity,-10000,10000);
        field("Drag",g.Drag,0,100);
        field("Initial size",g.Size,.001f,100);
        field("Final size",g.EndSize,0,100);
        changed|=ImGui::ColorEdit4("Start color",&g.Color.x,ImGuiColorEditFlags_Float|ImGuiColorEditFlags_HDR);
        changed|=ImGui::ColorEdit4("End color",&g.EndColor.x,ImGuiColorEditFlags_Float|ImGuiColorEditFlags_HDR);
        break;
    case 3:
        if (g.Nodes.empty()) changed|=EditorUI::Checkbox("Stretched billboard",&g.Stretched);
        changed|=EditorUI::Checkbox("Additive blend",&g.Additive);
        break;
    }
    ImGui::EndDisabled();
    if (changed)
    {
        if (!doc.Editing) {
            if (doc.Undo.size()==128) doc.Undo.erase(doc.Undo.begin());
            doc.Undo.push_back(before);
        }
        doc.Redo.clear(); doc.Dirty=true; doc.Status.clear();
    }
    doc.Editing=changed ? ImGui::IsAnyItemActive() : doc.Editing && ImGui::IsAnyItemActive();
    ImGui::Separator();
    std::vector<VfxGraph> programs;
    std::string diagnostic;
    if (!g.Compile(programs,diagnostic)) { ImGui::TextWrapped("%s",diagnostic.c_str()); return; }
    ImGui::TextDisabled("XY preview   %u streams   %u particles",uint32_t(programs.size()),uint32_t(programs.size())*g.Count);
    if (ImGui::Button(doc.Playing?"Pause":"Play")) doc.Playing=!doc.Playing;
    ImGui::SameLine();
    if (ImGui::Button("Step")) { doc.Playing=false; doc.Age+=1.f/60; }
    ImGui::SameLine();
    if (ImGui::Button("Restart")) doc.Age=0;
    EditorUI::InputInt("Preview seed",&doc.Seed);
    if (doc.Playing) doc.Age+=ImGui::GetIO().DeltaTime;
    float duration=0;
    for (auto& program:programs) duration=std::max(duration,program.Duration());
    doc.Age=std::fmod(doc.Age,duration);
    auto start=ImGui::GetCursorScreenPos();
    float height=std::max(120.f,ImGui::GetContentRegionAvail().y);
    auto draw=ImGui::GetWindowDrawList();
    ImVec2 end(start.x+width,start.y+height);
    draw->AddRectFilled(start,end,IM_COL32(18,21,28,255));
    draw->PushClipRect(start,end,true);
    const auto samples=std::min(g.Count,1024u/uint32_t(programs.size()));
    float extent=.25f;
    for(auto& pg:programs) extent=std::max(extent,(std::abs(pg.Speed)+std::abs(pg.Lift)+2)*pg.Lifetime+
        .5f*std::abs(pg.Gravity)*pg.Lifetime*pg.Lifetime);
    float scale=.42f*std::min(width,height)/extent;
    for (auto& pg:programs) for (uint32_t i=0;i<samples;++i) {
        uint32_t index=uint32_t(uint64_t(i)*pg.Count/samples);
        float fraction=(doc.Age-pg.Interval*index)/pg.Lifetime;
        if (fraction<0 || fraction>=1) continue;
        auto p=pg.Offset(index,doc.Age,doc.Seed);
        auto c=glm::mix(pg.Color,pg.EndColor,fraction);
        draw->AddCircleFilled({start.x+width*.5f+p.x*scale,start.y+height*.5f-p.y*scale},
            std::clamp(scale*glm::mix(pg.Size,pg.EndSize,fraction)*.5f,1.f,48.f),ImGui::GetColorU32({c.r,c.g,c.b,c.a}));
    }
    draw->PopClipRect();
    ImGui::Dummy({width,height});
}
bool GameplayToolsPanel::Render(Entity selected,const TerrainSurfaceV2* terrain,const glm::mat4& world,bool editing)
{
    if (ShowGraph)
    {
        ImGui::SetNextWindowSize({720,560},ImGuiCond_FirstUseEver);
        if (ImGui::Begin("VFX Graph",&ShowGraph))
        {
            if (m_Drafts.empty()) ImGui::TextWrapped("Open a .tcvfx asset in Project.");
            else
            {
                if (ImGui::BeginCombo("Asset",m_Drafts.at(m_Graph).Path.filename().string().c_str())) {
                    for (auto& [id,d]:m_Drafts)
                        if (ImGui::Selectable((d.Path.lexically_relative(m_Root).string()+(d.Dirty?" *":"")).c_str(),m_Graph==id)) m_Graph=id;
                    ImGui::EndCombo();
                }
                if (!editing) ImGui::TextDisabled("Read only during Play");
                GraphUI(m_Drafts.at(m_Graph),editing);
            }
        }
        ImGui::End();
    }
    bool modified=false;
    if (!ShowPlacement) return false;
    if (ImGui::Begin("PCG Placement",&ShowPlacement))
    {
        if (!m_Rule) ImGui::TextWrapped("Open a .tcpcg asset in Project.");
        else if (!editing || !selected || !selected.HasComponent<Terrain>() || !terrain)
            ImGui::TextWrapped("Select a Terrain V2 in Edit mode to preview this rule.");
        else
        {
            auto& scene=*selected.GetScene();
            ImGui::TextWrapped("Rule   %s",m_RulePath.filename().string().c_str());
            ImGui::TextWrapped("Terrain   %s",selected.GetName().c_str());
            if (m_Terrain!=uint64_t(selected.GetUUID())) m_Plan.reset();
            if (EditorUI::InputInt("Tile X",&m_X)) m_Plan.reset();
            if (EditorUI::InputInt("Tile Z",&m_Z)) m_Plan.reset();
            if (ImGui::Button("Preview tile"))
            {
                m_Plan.reset();
                m_Terrain=selected.GetUUID();
                m_RuleText=ReadSource(m_RulePath);
                PlacementRule rule;
                if (rule.Parse(m_RuleText,m_Message))
                {
                    try {
                        m_SurfaceHash=terrain->ComputeStateHash(); m_World=world;
                        m_Plan=PlacementBake::Preview(scene,m_Terrain,m_Rule,*terrain,world,rule,{m_X,m_Z});
                    } catch(const std::exception& e) { m_Message=e.what(); }
                }
            }
            if (m_Plan)
            {
                auto& plan=*m_Plan;
                ImGui::TextWrapped("%u candidates   Fields   +%u   updated %u   unchanged %u   protected %u",
                    plan.Count,plan.Added,plan.Updated,plan.Unchanged,plan.Protected);
                if (!plan.Changes.empty() && ImGui::Button("Apply to scene"))
                {
                    if (m_RuleText==ReadSource(m_RulePath) && m_World==world && m_SurfaceHash==terrain->ComputeStateHash()
                        && AssetManager::Get().ResolvePath(AssetHandle(m_Rule))==m_RulePath) modified=plan.Apply(scene);
                    PlacementChanged|=modified;
                    m_Message=modified?"Applied. Saving the scene also rebuilds foliage HLOD.":"Inputs changed. Preview again.";
                    m_Plan.reset();
                }
            }
            ImGui::TextWrapped("%s",m_Message.c_str());
        }
    }
    ImGui::End();
    return modified;
}
}
