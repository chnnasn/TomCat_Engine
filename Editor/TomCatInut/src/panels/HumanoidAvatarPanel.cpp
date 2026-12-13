#include "panels/HumanoidAvatarPanel.h"

#include <imgui.h>

namespace TomCat {

	HumanoidAvatarPanel::HumanoidAvatarPanel()
	{
		m_Avatar = HumanoidAvatarAsset::AutoGuessFromSkeleton(
			"DefaultHumanoid",
			{ "Hips", "Spine", "Chest", "Neck", "Head",
			  "LeftUpperArm", "LeftLowerArm", "LeftHand",
			  "RightUpperArm", "RightLowerArm", "RightHand",
			  "LeftUpperLeg", "LeftLowerLeg", "LeftFoot",
			  "RightUpperLeg", "RightLowerLeg", "RightFoot" },
			0.95f, 0.90f);
		m_Validation = m_Avatar.Validate();
	}

	void HumanoidAvatarPanel::OnImGuiRender(bool* open)
	{
		if (!open || !*open)
			return;
		ImGui::SetNextWindowSize(ImVec2(480.0f, 520.0f), ImGuiCond_FirstUseEver);
		if (!ImGui::Begin("Humanoid Avatar", open))
		{
			ImGui::End();
			return;
		}
		if (ImGui::Button("Validate Mapping"))
			m_Validation = m_Avatar.Validate();
		ImGui::SameLine();
		if (m_Validation.Valid)
			ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "Avatar Valid");
		else
			ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "Invalid (%zu error(s))", m_Validation.Errors.size());

		ImGui::DragFloat("Hip Height (m)", &m_Avatar.HipHeight, 0.01f, 0.2f, 3.0f);
		ImGui::DragFloat("Leg Length (m)", &m_Avatar.LegLength, 0.01f, 0.2f, 3.0f);
		ImGui::Separator();

		if (ImGui::BeginTable("##HumanoidTable", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0, 320.0f)))
		{
			ImGui::TableSetupColumn("Humanoid Bone");
			ImGui::TableSetupColumn("Source Bone");
			ImGui::TableSetupColumn("Index");
			ImGui::TableHeadersRow();
			for (size_t i = 0; i < static_cast<size_t>(HumanoidBone::Count); ++i)
			{
				auto& m = m_Avatar.Mappings[i];
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::Text("%s%s", HumanoidAvatarAsset::BoneToString(static_cast<HumanoidBone>(i)),
					HumanoidAvatarAsset::IsRequiredBone(static_cast<HumanoidBone>(i)) ? " *" : "");
				ImGui::TableSetColumnIndex(1);
				ImGui::TextUnformatted(m.SourceBoneIndex >= 0 ? m.SourceBoneName.c_str() : "(Unmapped)");
				ImGui::TableSetColumnIndex(2);
				ImGui::PushID(static_cast<int>(i));
				ImGui::SetNextItemWidth(-1.0f);
				ImGui::InputInt("##idx", &m.SourceBoneIndex);
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		for (const auto& err : m_Validation.Errors)
			ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "! %s", err.c_str());
		for (const auto& warn : m_Validation.Warnings)
			ImGui::TextDisabled("i %s", warn.c_str());
		ImGui::End();
	}

} // namespace TomCat
