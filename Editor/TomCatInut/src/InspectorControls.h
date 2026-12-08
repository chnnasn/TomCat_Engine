#pragma once

#include <ImGui/imgui.h>
#include <ImGui/imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <string>

// Inspector-only presentation. Values, validation and undo stay with the caller.
namespace TomCat::InspectorUI {
inline float Scale() { return ImGui::GetFontSize() / 14.0f; }
inline float LabelWidth(float available) { return std::clamp(available * 0.40f, 76.0f * Scale(), 168.0f * Scale()); }
inline void Label(const char* text)
{
    const float width = LabelWidth(ImGui::GetContentRegionAvail().x);
    ImGui::AlignTextToFramePadding();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const char* end = ImGui::FindRenderedTextEnd(text);
    const ImVec2 limit(p.x + width - ImGui::GetStyle().ItemInnerSpacing.x, p.y + ImGui::GetTextLineHeight());
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), p, limit, limit.x, limit.x, text, end, nullptr);
    ImGui::Dummy(ImVec2(width, ImGui::GetTextLineHeight()));
    if (ImGui::IsItemHovered() && ImGui::CalcTextSize(text, end).x > limit.x - p.x)
        ImGui::SetTooltip("%.*s", int(end - text), text);
    ImGui::SameLine(0, 0);
    ImGui::SetNextItemWidth(-1);
}
struct Field {
    bool labeled;
    const char* id;
    // An empty label hashes to the overridden ID, preserving existing keyboard
    // navigation and automation identities while moving the caption to the left.
    explicit Field(const char* label) : labeled(label[0] != '#' || label[1] != '#'), id(labeled?"":label)
    { if (labeled) { Label(label); ImGui::PushOverrideID(ImGui::GetID(label)); } }
    ~Field() { if(labeled) ImGui::PopID(); }
};
struct ComboStyle {
    ComboStyle() {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(81,81,81,255));
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(81,81,81,255));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(96,96,96,255));
    }
    ~ComboStyle() { ImGui::PopStyleColor(3); }
};
template<class... Args> inline bool Combo(const char* label, Args... args)
{ Field row(label); ComboStyle style; return ImGui::Combo(row.id, args...); }
inline bool BeginCombo(const char* label, const char* preview, ImGuiComboFlags flags = 0)
{
    // Use the original ID: the popup outlives this call.
    if (label[0] != '#') Label(label);
    ComboStyle style;
    const std::string id = label[0] == '#' ? label : std::string("###") + label;
    return ImGui::BeginCombo(id.c_str(), preview, flags);
}
inline void AlignDragValue(ImGuiDataType type,const void* value,const char* format)
{
    if(ImGui::GetCurrentWindow()->SkipItems || !ImGui::IsItemVisible()) return;
    const auto& item=GImGui->LastItemData;
    if(ImGui::TempInputIsActive(item.ID)) return;
    char text[128]; ImGui::DataTypeFormatString(text,sizeof(text),type,value,format);
    if(item.InFlags&ImGuiItemFlags_MixedValue) {text[0]='-';text[1]=0;}
    const auto& padding=ImGui::GetStyle().FramePadding;
    const auto a=item.Rect.Min,b=item.Rect.Max;
    ImGui::RenderFrame(a,b,ImGui::GetColorU32(ImGui::IsItemActive()?ImGuiCol_FrameBgActive:
        ImGui::IsItemHovered()?ImGuiCol_FrameBgHovered:ImGuiCol_FrameBg),true,ImGui::GetStyle().FrameRounding);
    ImGui::RenderNavHighlight(item.Rect,item.ID);
    ImGui::RenderTextClipped(ImVec2(a.x+padding.x,a.y),ImVec2(b.x-padding.x,b.y),text,nullptr,nullptr,ImVec2(0,0.5f));
}
inline bool DragFloat(const char* label,float* value,float speed=1,float minimum=0,float maximum=0,
    const char* format="%.6g",ImGuiSliderFlags flags=0)
{ Field row(label); const bool changed=ImGui::DragFloat(row.id,value,speed,minimum,maximum,format,flags); AlignDragValue(ImGuiDataType_Float,value,format); return changed; }
inline bool DragInt(const char* label,int* value,float speed=1,int minimum=0,int maximum=0,
    const char* format="%d",ImGuiSliderFlags flags=0)
{ Field row(label); const bool changed=ImGui::DragInt(row.id,value,speed,minimum,maximum,format,flags); AlignDragValue(ImGuiDataType_S32,value,format); return changed; }
template<class... Args> inline bool InputFloat(const char* label, Args... args)
{ Field row(label); return ImGui::InputFloat(row.id, args...); }
template<class... Args> inline bool InputInt(const char* label, Args... args)
{ Field row(label); return ImGui::InputInt(row.id, args...); }
template<class... Args> inline bool InputDouble(const char* label, Args... args)
{ Field row(label); return ImGui::InputDouble(row.id, args...); }
template<class... Args> inline bool InputScalar(const char* label, Args... args)
{ Field row(label); return ImGui::InputScalar(row.id, args...); }
template<class... Args> inline bool InputText(const char* label, Args... args)
{ Field row(label); return ImGui::InputText(row.id, args...); }
inline bool Checkbox(const char* label, bool* value)
{
    Field row(label);
    ImGui::BeginGroup();
    const auto start = ImGui::GetCursorPos();
    const float height = ImGui::GetFrameHeight();
    ImGui::SetCursorPosY(start.y + ImGui::GetStyle().FramePadding.y);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0,0));
    bool changed = ImGui::Checkbox(row.id, value);
    ImGui::PopStyleVar();
    ImGui::SetCursorPos(ImVec2(start.x, start.y + height));
    ImGui::Dummy(ImVec2(0,0));
    ImGui::EndGroup();
    return changed;
}
inline bool Vector(const char* label, float* value, int count, float speed=0.1f,
    float minimum=0, float maximum=0, const char* format="%.6g", ImGuiSliderFlags flags=0)
{
    Field row(label);
    ImGui::PushID(row.id);
    ImGui::BeginGroup();
    const float available = ImGui::CalcItemWidth();
    const float gap = 4 * Scale(), axisWidth = ImGui::CalcTextSize("X").x + 3 * Scale();
    const float width = std::max(12.0f, (available - (count-1)*gap) / count - axisWidth);
    const char* axes[] = {"X", "Y", "Z", "W"};
    bool changed = false;
    for (int i=0;i<count;++i) {
        ImGui::PushID(i);
        if(i) ImGui::SameLine(0,gap);
        ImGui::AlignTextToFramePadding(); ImGui::TextDisabled("%s", axes[i]);
        ImGui::SameLine(0,3*Scale()); ImGui::SetNextItemWidth(width);
        changed |= DragFloat("##Axis",value+i,speed,minimum,maximum,format,flags);
        ImGui::PopID();
    }
    ImGui::EndGroup(); ImGui::PopID();
    return changed;
}
template<class... Args> inline bool DragFloat2(const char* label,float* v,Args... args) { return Vector(label,v,2,args...); }
template<class... Args> inline bool DragFloat3(const char* label,float* v,Args... args) { return Vector(label,v,3,args...); }
template<class... Args> inline bool DragFloat4(const char* label,float* v,Args... args) { return Vector(label,v,4,args...); }
inline bool SliderFloat(const char* label,float* value,float minimum,float maximum,
    const char* format="%.3g",ImGuiSliderFlags flags=0)
{
    Field row(label); ImGui::PushID(row.id); ImGui::BeginGroup();
    const float width=ImGui::CalcItemWidth(), numberWidth=std::min(64*Scale(),width*0.45f);
    const float trackWidth=std::max(10.0f,width-numberWidth-ImGui::GetStyle().ItemInnerSpacing.x);
    const ImVec2 p=ImGui::GetCursorScreenPos(); const float height=ImGui::GetFrameHeight();
    auto* draw=ImGui::GetWindowDrawList();
    draw->AddLine(ImVec2(p.x+4,p.y+height/2),ImVec2(p.x+trackWidth-4,p.y+height/2),ImGui::GetColorU32(ImGuiCol_Border),3*Scale());
    ImGui::PushStyleColor(ImGuiCol_FrameBg,ImVec4(0,0,0,0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,ImVec4(0,0,0,0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive,ImVec4(0,0,0,0));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab,ImVec4(0,0,0,0));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,ImVec4(0,0,0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0);
    ImGui::SetNextItemWidth(trackWidth);
    bool changed=ImGui::SliderFloat("##Track",value,minimum,maximum,"",flags);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(5);
    const float t=maximum>minimum?std::clamp((*value-minimum)/(maximum-minimum),0.0f,1.0f):0;
    const float radius=4*Scale();
    draw->AddCircleFilled(ImVec2(p.x+radius+t*std::max(0.0f,trackWidth-2*radius),p.y+height/2),radius,
        ImGui::GetColorU32(ImGui::IsItemActive()?ImGuiCol_SliderGrabActive:ImGuiCol_TextDisabled));
    ImGui::SameLine(0,ImGui::GetStyle().ItemInnerSpacing.x); ImGui::SetNextItemWidth(numberWidth);
    changed |= DragFloat("##Number",value,(maximum-minimum)/200.0f,minimum,maximum,format,flags|ImGuiSliderFlags_AlwaysClamp);
    ImGui::EndGroup(); ImGui::PopID(); return changed;
}
inline bool Color(const char* label,float* color,ImGuiColorEditFlags extra=0)
{
    Field row(label); ImGui::PushID(row.id);
    const auto p=ImGui::GetCursorScreenPos();
    const float width=std::max(1.0f,ImGui::CalcItemWidth()), height=ImGui::GetFrameHeight();
    if(ImGui::ColorButton("##Swatch",ImVec4(color[0],color[1],color[2],color[3]),
        extra|ImGuiColorEditFlags_AlphaPreviewHalf,ImVec2(width,height))) ImGui::OpenPopup("ColorPicker");
    if(!(extra&ImGuiColorEditFlags_NoAlpha))
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x+1,p.y+height-3*Scale()),
            ImVec2(p.x+1+(width-2)*std::clamp(color[3],0.0f,1.0f),p.y+height-1),IM_COL32(220,220,220,255));
    bool changed=false;
    if(ImGui::BeginPopup("ColorPicker")) {
        ImGui::SetNextItemWidth(240*Scale());
        changed=ImGui::ColorPicker4("##RGBA",color,extra|ImGuiColorEditFlags_AlphaBar|ImGuiColorEditFlags_PickerHueWheel);
        ImGui::EndPopup();
    }
    ImGui::PopID(); return changed;
}
inline bool Color3(const char* label,float* color,ImGuiColorEditFlags flags=0)
{
    float rgba[]={color[0],color[1],color[2],1};
    const bool changed=Color(label,rgba,flags|ImGuiColorEditFlags_NoAlpha);
    if(changed) std::copy_n(rgba,3,color);
    return changed;
}
inline bool SliderInt(const char* label,int* value,int minimum,int maximum,const char* ="%d",ImGuiSliderFlags flags=0)
{
    float number=static_cast<float>(*value);
    const bool changed=SliderFloat(label,&number,static_cast<float>(minimum),static_cast<float>(maximum),"%.0f",flags);
    const int rounded=static_cast<int>(std::round(number));
    if(changed && rounded!=*value) { *value=rounded;return true; }
    return false;
}
inline bool ReferenceButton(const char* label,ImVec2 size)
{
    ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign,ImVec2(0,0.5f));
    const bool pressed=ImGui::Button(label,size);
    ImGui::PopStyleVar(); ImGui::PopStyleColor(); return pressed;
}
inline bool PickerButton(const char* id)
{
    const float h=ImGui::GetFrameHeight();
    const bool pressed=ReferenceButton(id,ImVec2(h,h));
    const auto p=ImGui::GetItemRectMin(); const ImVec2 c(p.x+h/2,p.y+h/2);
    auto* draw=ImGui::GetWindowDrawList();
    draw->AddCircle(c,5*Scale(),ImGui::GetColorU32(ImGuiCol_TextDisabled),16,1.2f*Scale());
    draw->AddCircleFilled(c,2*Scale(),ImGui::GetColorU32(ImGuiCol_TextDisabled));
    return pressed;
}
inline std::string DisplayName(const std::string& name)
{
    std::string result;
    for(size_t i=0;i<name.size();++i) {
        const char c=name[i];
        if(i && c>='A' && c<='Z' && ((name[i-1]>='a' && name[i-1]<='z') ||
            (i+1<name.size() && name[i+1]>='a' && name[i+1]<='z' && name[i-1]>='A' && name[i-1]<='Z')))
            result+=' ';
        result+=c;
    }
    return result;
}
}
