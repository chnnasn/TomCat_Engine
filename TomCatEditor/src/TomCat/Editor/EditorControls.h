#pragma once
#include "TomCat/ImGui/EditorStyle.h"

#ifdef __EMSCRIPTEN__
#include <imgui.h>
#include <imgui_internal.h>
#else
#include <ImGui/imgui.h>
#include <ImGui/imgui_internal.h>
#endif
#include <algorithm>
#include <cmath>
#include <string>
#include <limits>
#include <type_traits>
#include <cstring>

// Shared Editor and Hub presentation. Values, validation and undo stay with the caller.
namespace TomCat::EditorUI {
inline float Scale() { return ImGui::GetFontSize() / EditorStyle::FontSize; }
enum class ListAction { None, Add, Remove };
// Collection mutations stay with the caller (including undo and minimum counts).
// Vector marks remain centred and sharp at fractional DPI scales.
inline ListAction ListFooter(const char* id, bool canAdd, bool canRemove,
    const char* addHint = "Add item", const char* removeHint = "Remove last item")
{
    ImGui::PushID(id);
    const float height = ImGui::GetFrameHeight();
    const float width = std::min(28.0f * Scale(), std::max(1.0f, ImGui::GetContentRegionAvail().x / 2));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - 2 * width));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    ImGui::BeginGroup();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ListAction action = ListAction::None;
    for (int index = 0; index < 2; ++index)
    {
        if (index) ImGui::SameLine(0, 0);
        ImGui::BeginDisabled(index == 0 ? !canAdd : !canRemove);
        if (ImGui::Button(index == 0 ? "##Add" : "##Remove", ImVec2(width, height)))
            action = index == 0 ? ListAction::Add : ListAction::Remove;
        const ImVec2 p = ImGui::GetItemRectMin();
        const ImVec2 c(p.x + width / 2, p.y + height / 2);
        const float radius = std::min(4.0f * Scale(), width / 4);
        auto* draw = ImGui::GetWindowDrawList();
        const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
        draw->AddLine(ImVec2(c.x - radius, c.y), ImVec2(c.x + radius, c.y), color, 1.8f * Scale());
        if (!index) draw->AddLine(ImVec2(c.x, c.y - radius), ImVec2(c.x, c.y + radius), color, 1.8f * Scale());
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", index == 0 ? addHint : removeHint);
    }
    auto* draw = ImGui::GetWindowDrawList();
    const ImU32 border = ImGui::GetColorU32(ImGuiCol_Border);
    draw->AddRect(origin, ImVec2(origin.x + 2 * width, origin.y + height), border);
    draw->AddLine(ImVec2(origin.x + width, origin.y), ImVec2(origin.x + width, origin.y + height), border);
    ImGui::EndGroup();
    ImGui::PopStyleVar(2);
    ImGui::PopID();
    return action;
}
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
        const bool light = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg).x > 0.5f;
        ImGui::PushStyleColor(ImGuiCol_FrameBg, light ? IM_COL32(211,211,211,255) : IM_COL32(81,81,81,255));
        ImGui::PushStyleColor(ImGuiCol_Button, light ? IM_COL32(211,211,211,255) : IM_COL32(81,81,81,255));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, light ? IM_COL32(198,198,198,255) : IM_COL32(96,96,96,255));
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
template<class... Args> inline bool InputInt2(const char* label, Args... args)
{ Field row(label); return ImGui::InputInt2(row.id, args...); }
template<class... Args> inline bool InputInt3(const char* label, Args... args)
{ Field row(label); return ImGui::InputInt3(row.id, args...); }
template<class... Args> inline bool InputInt4(const char* label, Args... args)
{ Field row(label); return ImGui::InputInt4(row.id, args...); }
template<class... Args> inline bool InputFloat2(const char* label, Args... args)
{ Field row(label); return ImGui::InputFloat2(row.id, args...); }
template<class... Args> inline bool InputFloat3(const char* label, Args... args)
{ Field row(label); return ImGui::InputFloat3(row.id, args...); }
template<class... Args> inline bool InputFloat4(const char* label, Args... args)
{ Field row(label); return ImGui::InputFloat4(row.id, args...); }
inline bool Toggle(const char* label, bool* value)
{
    ImGui::BeginGroup();
    const auto start = ImGui::GetCursorPos();
    const float height = ImGui::GetFrameHeight();
    ImGui::SetCursorPosY(start.y + ImGui::GetStyle().FramePadding.y);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0,0));
    bool changed = ImGui::Checkbox(label, value);
    ImGui::PopStyleVar();
    ImGui::SetCursorPos(ImVec2(start.x, start.y + height));
    ImGui::Dummy(ImVec2(0,0));
    ImGui::EndGroup();
    return changed;
}
inline bool Checkbox(const char* label, bool* value)
{ Field row(label); return Toggle(row.id,value); }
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
// Only the position is converted to a ratio; editing retains the original scalar type.
template<class T> inline float SliderRatio(const void* value, const void* minimum, const void* maximum)
{
    const T low=*static_cast<const T*>(minimum), high=*static_cast<const T*>(maximum);
    if (!(high > low)) return 0;
    const T v=std::clamp(*static_cast<const T*>(value),low,high);
    if constexpr (std::is_integral_v<T>) {
        using U=std::make_unsigned_t<T>;
        return static_cast<float>(static_cast<double>(static_cast<U>(v)-static_cast<U>(low)) /
            static_cast<double>(static_cast<U>(high)-static_cast<U>(low)));
    } else {
        return static_cast<float>((static_cast<double>(v)-low)/(static_cast<double>(high)-low));
    }
}
inline bool SliderScalar(const char* label, ImGuiDataType type, void* value, const void* minimum,
    const void* maximum, const char* format=nullptr, ImGuiSliderFlags flags=0)
{
    Field row(label); ImGui::PushID(row.id); ImGui::BeginGroup();
    if (!format) format=ImGui::DataTypeGetInfo(type)->PrintFmt;
    const float width=std::max(1.0f,ImGui::CalcItemWidth());
    const float gap=std::min(ImGui::GetStyle().ItemInnerSpacing.x,width*0.05f);
    const float numberWidth=std::min(72*Scale(),width*0.45f);
    const float trackWidth=std::max(1.0f,width-numberWidth-gap);
    const ImVec2 p=ImGui::GetCursorScreenPos(); const float height=ImGui::GetFrameHeight();
    auto* draw=ImGui::GetWindowDrawList();
    const float radius=std::min(4*Scale(),trackWidth/2);
    draw->AddLine(ImVec2(p.x+radius,p.y+height/2),ImVec2(p.x+trackWidth-radius,p.y+height/2),
        ImGui::GetColorU32(ImGuiCol_Border),2*Scale());
    for (ImGuiCol color : {ImGuiCol_FrameBg,ImGuiCol_FrameBgHovered,ImGuiCol_FrameBgActive,
        ImGuiCol_SliderGrab,ImGuiCol_SliderGrabActive,ImGuiCol_Text})
        ImGui::PushStyleColor(color,ImVec4(0,0,0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0);
    ImGui::SetNextItemWidth(trackWidth);
    bool changed=ImGui::SliderScalar("##Track",type,value,minimum,maximum,format,flags|ImGuiSliderFlags_NoInput);
    ImGui::PopStyleVar(); ImGui::PopStyleColor(6);
    float t=0;
    switch(type) {
        case ImGuiDataType_S32: t=SliderRatio<ImS32>(value,minimum,maximum); break;
        case ImGuiDataType_U32: t=SliderRatio<ImU32>(value,minimum,maximum); break;
        case ImGuiDataType_S64: t=SliderRatio<ImS64>(value,minimum,maximum); break;
        case ImGuiDataType_U64: t=SliderRatio<ImU64>(value,minimum,maximum); break;
        case ImGuiDataType_Float: t=SliderRatio<float>(value,minimum,maximum); break;
        case ImGuiDataType_Double: t=SliderRatio<double>(value,minimum,maximum); break;
        default: IM_ASSERT(false && "Unsupported editor slider type"); break;
    }
    if (!std::isfinite(t)) t=0;
    if (!(GImGui->CurrentItemFlags & ImGuiItemFlags_MixedValue) || ImGui::IsItemActive())
        draw->AddCircleFilled(ImVec2(p.x+radius+t*std::max(0.0f,trackWidth-2*radius),p.y+height/2),radius,
            ImGui::GetColorU32(ImGui::IsItemActive()?ImGuiCol_SliderGrabActive:
                ImGui::IsItemHovered()?ImGuiCol_Text:ImGuiCol_TextDisabled));
    ImGui::SameLine(0,gap); ImGui::SetNextItemWidth(numberWidth);
    // DragScalar keeps exact typed entry, mixed-value presentation and the same
    // drag/activation lifecycle as the existing inspector transaction controls.
    float speed=1.0f;
    if (type==ImGuiDataType_Float)
        speed=std::max(std::numeric_limits<float>::min(),(*static_cast<const float*>(maximum)-*static_cast<const float*>(minimum))/200.0f);
    else if (type==ImGuiDataType_Double)
        speed=static_cast<float>(std::clamp((*static_cast<const double*>(maximum)-*static_cast<const double*>(minimum))/200.0,
            static_cast<double>(std::numeric_limits<float>::min()),static_cast<double>(std::numeric_limits<float>::max())));
    changed |= ImGui::DragScalar("##Number",type,value,speed,minimum,maximum,format,flags);
    AlignDragValue(type,value,format);
    if (changed && (flags & ImGuiSliderFlags_AlwaysClamp)) {
        const auto size=ImGui::DataTypeGetInfo(type)->Size;
        if (ImGui::DataTypeCompare(type,value,minimum)<0) memcpy(value,minimum,size);
        if (ImGui::DataTypeCompare(type,value,maximum)>0) memcpy(value,maximum,size);
    }
    ImGui::EndGroup(); ImGui::PopID(); return changed;
}
inline bool SliderFloat(const char* label,float* value,float minimum,float maximum,
    const char* format="%.3g",ImGuiSliderFlags flags=0)
{ return SliderScalar(label,ImGuiDataType_Float,value,&minimum,&maximum,format,flags|ImGuiSliderFlags_AlwaysClamp); }
inline bool SliderInt(const char* label,int* value,int minimum,int maximum,
    const char* format="%d",ImGuiSliderFlags flags=0)
{ return SliderScalar(label,ImGuiDataType_S32,value,&minimum,&maximum,format,flags|ImGuiSliderFlags_AlwaysClamp); }
inline bool SliderVector(const char* label,float* value,int count,float minimum,float maximum,
    const char* format="%.3g",ImGuiSliderFlags flags=0)
{
    const bool labeled=label[0]!='#';
    const float available=labeled ? ImGui::GetContentRegionAvail().x-LabelWidth(ImGui::GetContentRegionAvail().x)
        : ImGui::CalcItemWidth();
    // Narrow vectors keep readable axis/number fields with the same range,
    // rather than squeezing both a track and a number into a few pixels.
    if (available < count*92*Scale())
        return Vector(label,value,count,(maximum-minimum)/200.0f,minimum,maximum,format,flags|ImGuiSliderFlags_AlwaysClamp);
    Field row(label); ImGui::PushID(row.id); ImGui::BeginGroup();
    const float width=ImGui::CalcItemWidth(), gap=4*Scale();
    const float axisWidth=ImGui::CalcTextSize("X").x+3*Scale();
    const float partWidth=std::max(1.0f,(width-(count-1)*gap)/count-axisWidth);
    const char* axes[]={"X","Y","Z","W"}; bool changed=false;
    for(int i=0;i<count;++i) {
        ImGui::PushID(i); if(i) ImGui::SameLine(0,gap);
        ImGui::AlignTextToFramePadding(); ImGui::TextDisabled("%s",axes[i]);
        ImGui::SameLine(0,3*Scale()); ImGui::SetNextItemWidth(partWidth);
        changed |= SliderFloat("##Axis",value+i,minimum,maximum,format,flags);
        ImGui::PopID();
    }
    ImGui::EndGroup(); ImGui::PopID(); return changed;
}
template<class... Args> inline bool SliderFloat2(const char* label,float* v,Args... args) {return SliderVector(label,v,2,args...);}
template<class... Args> inline bool SliderFloat3(const char* label,float* v,Args... args) {return SliderVector(label,v,3,args...);}
template<class... Args> inline bool SliderFloat4(const char* label,float* v,Args... args) {return SliderVector(label,v,4,args...);}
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
