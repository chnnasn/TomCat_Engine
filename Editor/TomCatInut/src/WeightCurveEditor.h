#pragma once
#include "InspectorControls.h"
#include "TomCat/Scene/AnimatorCore.h"
#include <algorithm>
#include <cmath>

namespace TomCat
{
inline bool DrawWeightCurve(std::vector<LayerWeightKey>& keys,int& index,float duration=1.f,
	bool modes=true,float cursor=-1.f)
{
	if (!(duration>0)) return false;
	bool changed=false;
	if (index >= int(keys.size())) index = -1;
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const ImVec2 size(std::max(1.f,ImGui::GetContentRegionAvail().x),148);
	auto point = [&](float t,float y) { return ImVec2(origin.x+t*size.x/duration, origin.y+(1-y)*size.y); };
	auto* draw = ImGui::GetWindowDrawList();
	ImGui::InvisibleButton("##WeightEnvelope",size);
	draw->AddRectFilled(origin,point(duration,0),ImGui::GetColorU32(ImGuiCol_FrameBg));
	for (int i=0; i<=4; ++i)
	{
		float v=i*.25f;
		draw->AddLine(point(v*duration,0),point(v*duration,1),ImGui::GetColorU32(ImGuiCol_Border));
		draw->AddLine(point(0,v),point(duration,v),ImGui::GetColorU32(ImGuiCol_Border));
	}
	if (cursor>=0)
		draw->AddLine(point(cursor,0),point(cursor,1),IM_COL32(255,190,77,215));
	const auto mouse = ImGui::GetMousePos();
	const float phase = duration*std::clamp((mouse.x-origin.x)/size.x,0.f,1.f);
	const float value = std::clamp(1-(mouse.y-origin.y)/size.y,0.f,1.f);
	if (ImGui::IsItemClicked())
	{
		index=-1;
		for (int i=0; i<int(keys.size()); ++i)
		{
			auto pos=point(keys[i].Phase,keys[i].Weight);
			if (std::hypot(pos.x-mouse.x,pos.y-mouse.y)<8) index=i;
		}
		if (index<0 && ImGui::IsMouseDoubleClicked(0) && keys.size()<1024)
		{
			auto pos=std::lower_bound(keys.begin(),keys.end(),phase,[](const auto& k,float t){return k.Phase<t;});
			index=int(pos-keys.begin());
			if (pos==keys.end() || pos->Phase!=phase) keys.insert(pos,LayerWeightKey{phase,value});
			else pos->Weight=value;
			changed=true;
		}
	}
	if (index>=0)
	{
		auto& key=keys[index];
		float lo=index ? std::nextafter(keys[index-1].Phase,duration) : 0.f;
		float hi=index+1<int(keys.size()) ? std::nextafter(keys[index+1].Phase,0.f) : duration;
		if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0))
		{
			key.Phase=std::clamp(phase,lo,hi);
			key.Weight=value;
			changed=true;
		}
		if (lo<hi) changed |= InspectorUI::DragFloat(modes ? "Phase" : "Time (s)",&key.Phase,.001f,lo,hi,"%.5f",ImGuiSliderFlags_AlwaysClamp|ImGuiSliderFlags_NoRoundToFormat);
		changed |= InspectorUI::DragFloat("Value",&key.Weight,.005f,0,1,"%.3f",ImGuiSliderFlags_AlwaysClamp);
		const char* options[]={"Linear","Smooth","Hold"};
		int interp=int(key.Interpolation);
		if (modes && InspectorUI::Combo("Outgoing",&interp,options,3))
		{
			key.Interpolation=LayerWeightKey::Mode(interp);
			changed=true;
		}
		if (ImGui::Button("Remove Key")) { keys.erase(keys.begin()+index); index=-1; changed=true; }
	}
	// Draw the envelope independent of the constant gain, including when muted.
	auto prev=point(0,keys.empty()?1.f:keys.front().Weight);
	for (int i=0; i<int(keys.size()); ++i)
	{
		const auto& key=keys[i];
		auto pos=point(key.Phase,key.Weight);
		if (i && keys[i-1].Interpolation==LayerWeightKey::Mode::Hold)
		{
			draw->AddLine(prev,{pos.x,prev.y},IM_COL32(82,194,255,255),2);
			prev={pos.x,prev.y};
		}
		else if (i && keys[i-1].Interpolation==LayerWeightKey::Mode::Smooth)
		{
			auto start=prev;
			for (int j=1;j<20;++j)
			{
				float t=j*.05f;
				ImVec2 step(start.x+(pos.x-start.x)*t,start.y+(pos.y-start.y)*t*t*(3-2*t));
				draw->AddLine(prev,step,IM_COL32(82,194,255,255),2);
				prev=step;
			}
		}
		draw->AddLine(prev,pos,IM_COL32(82,194,255,255),2);
		prev=pos;
	}
	draw->AddLine(prev,{origin.x+size.x,prev.y},IM_COL32(82,194,255,255),2);
	for (int i=0; i<int(keys.size()); ++i)
		draw->AddCircleFilled(point(keys[i].Phase,keys[i].Weight),5,i==index?IM_COL32(255,180,64,255):IM_COL32_WHITE);
	return changed;
}
}
