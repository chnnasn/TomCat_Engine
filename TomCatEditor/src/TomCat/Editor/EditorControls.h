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
    ImVec2 p = ImGui::GetCursorScreenPos();
    p.y += ImGui::GetStyle().FramePadding.y;
    const char* end = ImGui::FindRenderedTextEnd(text);
    const ImVec2 limit(p.x + width - ImGui::GetStyle().ItemInnerSpacing.x, p.y + ImGui::GetTextLineHeight());
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), p, limit, limit.x, limit.x, text, end, nullptr);
    ImGui::Dummy(ImVec2(width, ImGui::GetFrameHeight()));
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
// A number has two separate hit targets. Keep the typed scalar throughout the
// interaction, even when its display format rounds or appends units.
struct Number {
    ImGuiDataType type;
    void* value;
    float speed;
    const void* minimum;
    const void* maximum;
    const char* format;
    ImGuiSliderFlags flags;

    // Match the actual formatter (including precision, exponents and units).
    // Only normalize the displayed string. Never round the property itself.
    template<typename T> void FormatFloat(char (&text)[64], T v) const
    {
        ImGui::DataTypeFormatString(text,sizeof(text),type,&v,format);
        if (!std::signbit(v) || v <= T(-1)) return;
        char negativeZero[64];
        const T minusZero = -T(0);
        ImGui::DataTypeFormatString(negativeZero,sizeof(negativeZero),type,&minusZero,format);
        if (std::strcmp(text,negativeZero)==0) {
            const T zero = T(0);
            ImGui::DataTypeFormatString(text,sizeof(text),type,&zero,format);
        }
    }

    bool EditResult(ImGuiID id, const ImGuiDataTypeTempStorage& before, bool changed) const
    {
        // InputText's Escape restores formatted text, which can lose precision.
        // There is only one active input per ImGui context.
        struct Snapshot { ImGuiContext* context; ImGuiID id; ImGuiDataTypeTempStorage bytes; };
        static thread_local Snapshot start{};
        if (ImGui::IsItemActivated()) start = {GImGui, id, before};
        const auto size = ImGui::DataTypeGetInfo(type)->Size;
        if (start.context == GImGui && start.id == id && ImGui::IsKeyPressed(ImGuiKey_Escape, false)
            && (GImGui->ActiveId == id || GImGui->ActiveIdPreviousFrame == id)) {
            std::memcpy(value, &start.bytes, size);
            if (GImGui->ActiveId == id) ImGui::ClearActiveID();
            start = {};
            return std::memcmp(value, &before, size) != 0;
        }
        if (!changed) return false;
        if ((type == ImGuiDataType_Float && !std::isfinite(*static_cast<float*>(value))) ||
            (type == ImGuiDataType_Double && !std::isfinite(*static_cast<double*>(value)))) {
            std::memcpy(value, &before, size);
            return false;
        }
        if ((flags & ImGuiSliderFlags_AlwaysClamp) && minimum && maximum &&
            ImGui::DataTypeCompare(type,minimum,maximum) <= 0)
            ImGui::DataTypeClamp(type,value,minimum,maximum);
        return std::memcmp(value, &before, size) != 0;
    }

    bool Caption(const char* text, float width, bool axis = false) const
    {
        const float height = ImGui::GetFrameHeight();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImGuiID id = ImGui::GetID("##Scrub");
        ImGui::InvisibleButton("##Scrub", ImVec2(std::max(1.f,width), height));
        if (!ImGui::IsItemVisible() && GImGui->ActiveId != id) { ImGui::SameLine(0,0); return false; }
        const bool active = ImGui::IsItemActive(), hover = ImGui::IsItemHovered();
        if (active || hover) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        const char* end = ImGui::FindRenderedTextEnd(text);
        const float right = p.x + width - (axis ? 0 : ImGui::GetStyle().ItemInnerSpacing.x);
        const ImVec2 origin(p.x, p.y + ImGui::GetStyle().FramePadding.y);
        if (active || hover || axis)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(active || hover ? ImGuiCol_CheckMark : ImGuiCol_TextDisabled));
        ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), origin, ImVec2(right, p.y+height),
            right, right, text, end, nullptr);
        if (active || hover || axis) ImGui::PopStyleColor();
        if (hover && ImGui::CalcTextSize(text,end).x > right-p.x)
            ImGui::SetTooltip("%.*s", int(end-text), text);
        ImGui::SameLine(0,0);
        if (!active && GImGui->ActiveIdPreviousFrame != id) return false;
        ImGuiDataTypeTempStorage before{};
        std::memcpy(&before,value,ImGui::DataTypeGetInfo(type)->Size);
        const bool dragged = active && ImGui::DragBehavior(id,type,value,speed,minimum,maximum,format,flags);
        if (dragged) ImGui::MarkItemEdited(id);
        return EditResult(id,before,dragged);
    }

    bool Box(const char* name, const void* step=nullptr, const void* fast=nullptr, ImGuiInputTextFlags input=0) const
    {
        const ImGuiID id = ImGui::GetID(name);
        ImGuiDataTypeTempStorage before{};
        std::memcpy(&before,value,ImGui::DataTypeGetInfo(type)->Size);
        if (flags & ImGuiSliderFlags_NoInput) input |= ImGuiInputTextFlags_ReadOnly;
        if (input & ImGuiInputTextFlags_ReadOnly) step = nullptr;
        const bool mixed = (GImGui->CurrentItemFlags & ImGuiItemFlags_MixedValue) != 0;
        bool changed;
        const bool floating = type==ImGuiDataType_Float || type==ImGuiDataType_Double;
        if (mixed || (floating && !step)) {
            char buf[64]{};
            if (!mixed) {
                if (type==ImGuiDataType_Float) FormatFloat(buf,*static_cast<const float*>(value));
                else FormatFloat(buf,*static_cast<const double*>(value));
            }
            input |= ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_NoMarkEdited;
            input |= floating ? ImGuiInputTextFlags_CharsScientific : ImGuiInputTextFlags_CharsDecimal;
            changed = ImGui::InputTextWithHint(name, mixed ? "\xe2\x80\x94" : nullptr, buf, sizeof(buf), input)
                && ImGui::DataTypeApplyFromText(buf,type,value,format);
            if (changed) ImGui::MarkItemEdited(id);
        } else {
            changed = ImGui::InputScalar(name,type,value,step,fast,format,input);
        }
        if (GImGui->ActiveId == id && ImGui::IsItemVisible()) {
            const auto& r = GImGui->LastItemData.Rect;
            ImVec2 end = r.Max;
            if (step && !mixed) end.x -= 2*(ImGui::GetFrameHeight()+ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::GetWindowDrawList()->AddRect(r.Min,end,ImGui::GetColorU32(ImGuiCol_CheckMark),
                ImGui::GetStyle().FrameRounding,0,Scale());
        }
        return EditResult(id,before,changed);
    }

    // Tables and inline toolbars already allocate the full cell width.
    bool CompactRow(const char* caption) const
    {
        const float w = ImGui::CalcItemWidth();
        const float prefix = std::min(w*.4f, ImGui::CalcTextSize(caption).x + 6*Scale());
        ImGui::PushID(caption);
        ImGui::BeginGroup();
        bool changed = Caption(caption,prefix,true);
        ImGui::SetNextItemWidth(std::max(1.f,w-prefix));
        changed |= Box("##Number");
        ImGui::EndGroup();
        ImGui::PopID();
        return changed;
    }

    bool Row(const char* label, const void* step=nullptr, const void* fast=nullptr, ImGuiInputTextFlags input=0) const
    {
        if (label[0]=='#' && label[1]=='#') return Box(label,step,fast,input);
        ImGui::PushOverrideID(ImGui::GetID(label));
        ImGui::BeginGroup();
        bool changed = false;
        if (input & ImGuiInputTextFlags_ReadOnly) Label(label);
        else changed = Caption(label,LabelWidth(ImGui::GetContentRegionAvail().x));
        ImGui::SetNextItemWidth(-1);
        changed |= Box("",step,fast,input);
        ImGui::EndGroup();
        ImGui::PopID();
        return changed;
    }
};

inline bool DragScalar(const char* label,ImGuiDataType type,void* value,float speed,
    const void* minimum=nullptr,const void* maximum=nullptr,const char* format=nullptr,ImGuiSliderFlags flags=0)
{
    if (!format) format = ImGui::DataTypeGetInfo(type)->PrintFmt;
    return Number{type,value,speed,minimum,maximum,format,flags}.Row(label);
}
inline bool CompactFloat(const char* label,float* value,float speed,float minimum=0,float maximum=0,
    const char* format="%.3f",ImGuiSliderFlags flags=0)
{ return Number{ImGuiDataType_Float,value,speed,&minimum,&maximum,format,flags}.CompactRow(label); }
inline bool DragFloat(const char* label,float* value,float speed=1,float minimum=0,float maximum=0,
    const char* format="%.6g",ImGuiSliderFlags flags=0)
{ return DragScalar(label,ImGuiDataType_Float,value,speed,&minimum,&maximum,format,flags); }
inline bool DragInt(const char* label,int* value,float speed=1,int minimum=0,int maximum=0,
    const char* format="%d",ImGuiSliderFlags flags=0)
{ return DragScalar(label,ImGuiDataType_S32,value,speed,&minimum,&maximum,format,flags); }
inline bool InputScalar(const char* label,ImGuiDataType type,void* value,const void* step=nullptr,
    const void* fast=nullptr,const char* format=nullptr,ImGuiInputTextFlags flags=0)
{
    if (!format) format=ImGui::DataTypeGetInfo(type)->PrintFmt;
    const float speed = type==ImGuiDataType_Float || type==ImGuiDataType_Double ? .01f : 1.f;
    return Number{type,value,speed,nullptr,nullptr,format,0}.Row(label,step,fast,flags);
}
inline bool InputFloat(const char* label,float* v,float step=0,float fast=0,const char* format="%.3f",ImGuiInputTextFlags flags=0)
{ return InputScalar(label,ImGuiDataType_Float,v,step>0?&step:nullptr,fast>0?&fast:nullptr,format,flags); }
inline bool InputDouble(const char* label,double* v,double step=0,double fast=0,const char* format="%.6f",ImGuiInputTextFlags flags=0)
{ return InputScalar(label,ImGuiDataType_Double,v,step>0?&step:nullptr,fast>0?&fast:nullptr,format,flags); }
inline bool InputInt(const char* label,int* v,int step=1,int fast=100,ImGuiInputTextFlags flags=0)
{ return InputScalar(label,ImGuiDataType_S32,v,step>0?&step:nullptr,fast>0?&fast:nullptr,
    flags & ImGuiInputTextFlags_CharsHexadecimal ? "%08X" : "%d",flags); }
template<class... Args> inline bool InputText(const char* label, Args... args)
{ Field row(label); return ImGui::InputText(row.id, args...); }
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
// Keep the axis, not the whole vector, as the drag target. The whole
// property name moves above the axes when its column would squeeze the inputs.
template<typename T> inline bool Components(const char* label,T* v,int count,float speed,
    const T* minimum,const T* maximum,const char* format,ImGuiSliderFlags flags,
    ImGuiInputTextFlags input=0,const T* reset=nullptr, int* editedAxis=nullptr, unsigned mixedAxes=0)
{
    constexpr bool integer = std::is_same_v<T,int>;
    const bool labeled=label[0]!='#';
    ImGui::PushID(label);
    ImGui::BeginGroup();
    const float gap=4*Scale(), axisWidth=ImGui::CalcTextSize("W").x+5*Scale();
    if (labeled) {
        const float w=ImGui::GetContentRegionAvail().x;
        if (w-LabelWidth(w) < count*(axisWidth+42*Scale()+gap)) {
            ImGui::TextUnformatted(label,ImGui::FindRenderedTextEnd(label));
            ImGui::SetNextItemWidth(-1);
        } else Label(label);
    }
    const float available=ImGui::CalcItemWidth();
    const int columns = count==4 && available < 4*(axisWidth+36*Scale()+gap) ? 2 : count;
    const float width=std::max(1.f,(available-(columns-1)*gap)/columns-axisWidth);
    const char* axes[]={"X","Y","Z","W"};
    bool changed=false;
    for(int i=0;i<count;++i) {
        ImGui::PushID(i);
        if(i%columns) ImGui::SameLine(0,gap);
        const Number number{integer ? ImGuiDataType_S32 : ImGuiDataType_Float,v+i,speed,minimum,maximum,format,flags};
        if(input & ImGuiInputTextFlags_ReadOnly) ImGui::BeginDisabled();
        if (mixedAxes) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue,(mixedAxes & (1u<<i))!=0);
        bool edited = number.Caption(axes[i],axisWidth,true);
        if(input & ImGuiInputTextFlags_ReadOnly) ImGui::EndDisabled();
        ImGui::SetNextItemWidth(width);
        edited |= number.Box("##Axis",nullptr,nullptr,input);
        if (mixedAxes) ImGui::PopItemFlag();
        if (edited && editedAxis) *editedAxis = i;
        changed |= edited;
        if (reset && ImGui::BeginPopupContextItem("AxisValue")) {
            if (ImGui::MenuItem("Reset axis")) { v[i]=*reset; changed=true; }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return changed;
}
inline bool Vector(const char* label, float* value, int count, float speed=0.1f,
    float minimum=0, float maximum=0, const char* format="%.6g", ImGuiSliderFlags flags=0,
    const float* reset=nullptr)
{ return Components(label,value,count,speed,&minimum,&maximum,format,flags,0,reset); }
inline bool InputInt2(const char* label,int* v,ImGuiInputTextFlags flags=0)
{ return Components<int>(label,v,2,1,nullptr,nullptr,"%d",0,flags); }
inline bool InputInt3(const char* label,int* v,ImGuiInputTextFlags flags=0)
{ return Components<int>(label,v,3,1,nullptr,nullptr,"%d",0,flags); }
inline bool InputInt4(const char* label,int* v,ImGuiInputTextFlags flags=0)
{ return Components<int>(label,v,4,1,nullptr,nullptr,"%d",0,flags); }
inline bool InputFloat2(const char* label,float* v,const char* format="%.3f",ImGuiInputTextFlags flags=0)
{ return Components<float>(label,v,2,.01f,nullptr,nullptr,format,0,flags); }
inline bool InputFloat3(const char* label,float* v,const char* format="%.3f",ImGuiInputTextFlags flags=0)
{ return Components<float>(label,v,3,.01f,nullptr,nullptr,format,0,flags); }
inline bool InputFloat4(const char* label,float* v,const char* format="%.3f",ImGuiInputTextFlags flags=0)
{ return Components<float>(label,v,4,.01f,nullptr,nullptr,format,0,flags); }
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
    ImGui::PushID(label); ImGui::BeginGroup();
    if (!format) format=ImGui::DataTypeGetInfo(type)->PrintFmt;
    float speed=1.0f;
    if (type==ImGuiDataType_Float)
        speed=std::max(std::numeric_limits<float>::min(),(*static_cast<const float*>(maximum)-*static_cast<const float*>(minimum))/200.0f);
    else if (type==ImGuiDataType_Double)
        speed=static_cast<float>(std::clamp((*static_cast<const double*>(maximum)-*static_cast<const double*>(minimum))/200.0,
            static_cast<double>(std::numeric_limits<float>::min()),static_cast<double>(std::numeric_limits<float>::max())));
    const Number number{type,value,speed,minimum,maximum,format,flags};
    bool changed=false;
    if (label[0]!='#') {
        changed=number.Caption(label,LabelWidth(ImGui::GetContentRegionAvail().x));
        ImGui::SetNextItemWidth(-1);
    }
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
    changed |= ImGui::SliderScalar("##Track",type,value,minimum,maximum,format,flags|ImGuiSliderFlags_NoInput);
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
    changed |= number.Box("##Number");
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
        const Number axis{ImGuiDataType_Float,value+i,(maximum-minimum)/200.f,&minimum,&maximum,format,flags};
        changed |= axis.Caption(axes[i],axisWidth,true);
        ImGui::SetNextItemWidth(partWidth);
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
