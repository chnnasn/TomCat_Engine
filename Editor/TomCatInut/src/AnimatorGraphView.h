#pragma once
#include "InspectorControls.h"
#include <unordered_map>
#include <vector>

namespace TomCat {
// Editor-only view state: zooming and arranging nodes never changes animation data.
struct AnimatorGraphView {
    float Zoom=1;
    ImVec2 Pan{20,20};
    std::unordered_map<std::string,ImVec2> Positions;
    std::string SelectedState;
    bool OpenSelected=false;
    size_t SelectedTransition=static_cast<size_t>(-1);
};
struct AnimatorGraphEdge { std::string From,To; bool AnyState=false; };
inline void DrawAnimatorGraphView(AnimatorGraphView& view,const std::vector<std::string>& states,
    const std::vector<AnimatorGraphEdge>& edges,const std::string& initial,bool fillHeight=false,bool hasDocument=true,
    const std::string& playing={},float phase=0.f,const std::string& previous={})
{
    if(ImGui::SmallButton("Reset View")) { view.Zoom=1;view.Pan={20,20}; }
    ImGui::SameLine(); const bool fit=ImGui::SmallButton("Frame All");
    ImGui::SameLine(); ImGui::TextDisabled("%.0f%%",view.Zoom*100);
    ImGui::SameLine(); ImGui::TextDisabled("Wheel: zoom | Middle drag: pan");
    const float height=fillHeight?std::max(220.0f,ImGui::GetContentRegionAvail().y):std::clamp(ImGui::GetContentRegionAvail().y*0.55f,220.0f,420.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg,IM_COL32(40,40,40,255));
    if(ImGui::BeginChild("ControllerGraph",ImVec2(0,height),true,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse)) {
        const auto origin=ImGui::GetCursorScreenPos(); const auto size=ImGui::GetContentRegionAvail();
        auto* draw=ImGui::GetWindowDrawList();
        // The background must not claim left-button ownership before a node.
        ImGui::InvisibleButton("##Canvas",size,ImGuiButtonFlags_MouseButtonMiddle);
        ImGui::SetItemAllowOverlap();
        if(ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel!=0) {
            const auto mouse=ImGui::GetIO().MousePos;
            const float old=view.Zoom;
            view.Zoom=std::clamp(old*std::pow(1.15f,ImGui::GetIO().MouseWheel),0.35f,2.0f);
            view.Pan.x=mouse.x-origin.x-(mouse.x-origin.x-view.Pan.x)*view.Zoom/old;
            view.Pan.y=mouse.y-origin.y-(mouse.y-origin.y-view.Pan.y)*view.Zoom/old;
        }
        if(ImGui::IsWindowHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle,0)) {
            view.Pan.x+=ImGui::GetIO().MouseDelta.x;view.Pan.y+=ImGui::GetIO().MouseDelta.y;
        }
        const bool firstLayout=hasDocument && view.Positions.empty() && !states.empty();
        for(size_t i=0;i<states.size();++i) view.Positions.try_emplace(states[i],i==0?ImVec2(200,100):ImVec2(420+float((i-1)/3)*210,20+float((i-1)%3)*110));
        if(fit || firstLayout) {
            ImVec2 low{0,0},high{150,182};
            for(const auto& name:states) {
                const auto p=view.Positions.at(name);
                low.x=std::min(low.x,p.x);low.y=std::min(low.y,p.y);
                high.x=std::max(high.x,p.x+150);high.y=std::max(high.y,p.y+42);
            }
            view.Zoom=std::clamp(std::min((size.x-40)/(high.x-low.x),(size.y-40)/(high.y-low.y)),0.35f,firstLayout?1.0f:2.0f);
            view.Pan={(size.x-(high.x-low.x)*view.Zoom)/2-low.x*view.Zoom,(size.y-(high.y-low.y)*view.Zoom)/2-low.y*view.Zoom};
        }
        const float z=view.Zoom,w=150*z,h=42*z;
        const auto screen=[&](ImVec2 p){return ImVec2(origin.x+view.Pan.x+p.x*z,origin.y+view.Pan.y+p.y*z);};
        draw->PushClipRect(origin,ImVec2(origin.x+size.x,origin.y+size.y),true);
        const float grid=20*z;
        for(float x=std::fmod(view.Pan.x,grid);x<size.x;x+=grid) draw->AddLine(ImVec2(origin.x+x,origin.y),ImVec2(origin.x+x,origin.y+size.y),IM_COL32(48,48,48,255));
        for(float y=std::fmod(view.Pan.y,grid);y<size.y;y+=grid) draw->AddLine(ImVec2(origin.x,origin.y+y),ImVec2(origin.x+size.x,origin.y+y),IM_COL32(48,48,48,255));
        auto line=[&](ImVec2 a,ImVec2 b,ImU32 color){
            const float dx=b.x-a.x,dy=b.y-a.y,length=std::sqrt(dx*dx+dy*dy);
            draw->AddLine(a,b,color,2);
            if(length>1) { const float ux=dx/length,uy=dy/length;
                const ImVec2 c(a.x+dx*0.65f,a.y+dy*0.65f);
                draw->AddTriangleFilled(c,ImVec2(c.x-ux*10*z-uy*5*z,c.y-uy*10*z+ux*5*z),ImVec2(c.x-ux*10*z+uy*5*z,c.y-uy*10*z-ux*5*z),color); }
        };
        if(view.Positions.contains(initial)) {
            auto a=screen({0,140}),b=screen(view.Positions.at(initial));
            line(ImVec2(a.x+w,a.y+h/2),ImVec2(b.x,b.y+h/2),IM_COL32(197,135,35,255));
        }
        for(size_t i=0;i<edges.size();++i) {
            const auto& e=edges[i];
            if(!view.Positions.contains(e.To)||(!e.AnyState&&!view.Positions.contains(e.From))) continue;
            const auto a=screen(e.AnyState?ImVec2(0,35):view.Positions.at(e.From));
            const auto b=screen(view.Positions.at(e.To));
            const bool forward=a.x<=b.x;
            const float lane=forward?-4*z:4*z;
            const ImVec2 start(a.x+(forward?w:0),a.y+h/2+lane),end(b.x+(forward?0:w),b.y+h/2+lane);
            const bool blending=!previous.empty() && (e.AnyState || e.From==previous) && e.To==playing;
            const ImU32 color=blending?IM_COL32(91,225,161,255):i==view.SelectedTransition?IM_COL32(117,183,233,255):IM_COL32(173,173,173,255);
            if(!e.AnyState&&e.From==e.To) {
                draw->AddBezierCubic(start,ImVec2(start.x+40*z,start.y-80*z),ImVec2(end.x-40*z,end.y-80*z),end,color,2);
            } else line(start,end,color);
            const ImVec2 center((start.x+end.x)/2,(start.y+end.y)/2-(e.From==e.To&&!e.AnyState?50*z:0));
            ImGui::SetCursorScreenPos(ImVec2(center.x-8,center.y-8)); ImGui::PushID(int(i));
            if(ImGui::InvisibleButton("##Edge",ImVec2(16,16))) {view.SelectedTransition=i;view.SelectedState.clear();}
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s -> %s",e.AnyState?"Any State":e.From.c_str(),e.To.c_str());
            ImGui::PopID();
        }
        auto node=[&](const std::string& name,ImVec2& position,ImU32 color,bool editable){
            auto p=screen(position); ImGui::SetCursorScreenPos(p); ImGui::PushID(name.c_str());
            ImGui::InvisibleButton("##Node",ImVec2(w,h));
            if(editable&&ImGui::IsItemClicked()) {view.OpenSelected=ImGui::IsMouseDoubleClicked(0);view.SelectedState=name;view.SelectedTransition=static_cast<size_t>(-1);}
            if(editable&&ImGui::IsItemActive()&&ImGui::IsMouseDragging(ImGuiMouseButton_Left,2)) {
                position.x+=ImGui::GetIO().MouseDelta.x/z;position.y+=ImGui::GetIO().MouseDelta.y/z;p=screen(position);
            }
            draw->AddRectFilled(p,ImVec2(p.x+w,p.y+h),color,3*z);
            if (editable && !playing.empty() && name==playing)
            {
                draw->AddRectFilled({p.x,p.y+h-5*z},{p.x+w*std::clamp(phase,0.f,1.f),p.y+h},IM_COL32(91,225,161,255));
                draw->AddRect({p.x-2,p.y-2},{p.x+w+2,p.y+h+2},IM_COL32(91,225,161,255),3*z,0,2);
            }
            draw->AddRect(p,ImVec2(p.x+w,p.y+h),view.SelectedState==name?IM_COL32(117,183,233,255):IM_COL32(30,30,30,255),3*z,0,view.SelectedState==name?2.0f:1.0f);
            const float font=ImGui::GetFontSize()*z;
            const auto textSize=ImGui::GetFont()->CalcTextSizeA(font,w-12*z,0,name.c_str());
            const ImVec4 clip(p.x+6*z,p.y,p.x+w-6*z,p.y+h);
            draw->AddText(ImGui::GetFont(),font,ImVec2(p.x+std::max(6*z,(w-textSize.x)/2),p.y+(h-font)/2),IM_COL32(230,230,230,255),name.c_str(),nullptr,0,&clip);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s",name.c_str());
            ImGui::PopID();
        };
        if (hasDocument) {
            ImVec2 any{0,35},entry{0,140};
            node("Any State",any,IM_COL32(54,115,107,255),false);
            node("Entry",entry,IM_COL32(34,110,55,255),false);
        }
        for(const auto& name:states) node(name,view.Positions.at(name),name==initial?IM_COL32(161,96,27,255):IM_COL32(76,79,82,255),true);
        draw->PopClipRect();
    }
    ImGui::EndChild(); ImGui::PopStyleColor();
}
}
