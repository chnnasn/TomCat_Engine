#include "panels/FoliagePanel.h"

#include <imgui.h>

#include <algorithm>

namespace TomCat {

	void FoliagePanel::OnImGuiRender(bool* open, Scene* /*scene*/, bool isPlayMode)
	{
		if (!open || !*open)
			return;
		ImGui::SetNextWindowSize(ImVec2(360.0f, 480.0f), ImGuiCond_FirstUseEver);
		if (!ImGui::Begin("Foliage", open))
		{
			ImGui::End();
			return;
		}
		if (isPlayMode)
			ImGui::TextDisabled("Read-only during Play mode.");

		ImGui::BeginDisabled(isPlayMode);
		if (ImGui::RadioButton("Paint (LMB)", !m_EraseMode)) m_EraseMode = false;
		ImGui::SameLine();
		if (ImGui::RadioButton("Erase (Shift+LMB)", m_EraseMode)) m_EraseMode = true;
		ImGui::Separator();

		int proto = static_cast<int>(m_Settings.PrototypeId);
		if (ImGui::InputInt("Prototype ID", &proto))
			m_Settings.PrototypeId = static_cast<uint32_t>(std::max(0, proto));
		ImGui::SliderFloat("Density (/100m^2)", &m_Settings.Density, 0.05f, 20.0f, "%.2f");
		ImGui::SliderFloat("Brush Radius (m)", &m_Settings.Radius, 1.0f, 128.0f, "%.1f");
		ImGui::SliderFloat("Min Spacing (m)", &m_Settings.MinSpacing, 0.25f, 32.0f, "%.2f");
		ImGui::SliderFloat("Min Slope (deg)", &m_Settings.MinSlopeDeg, 0.0f, 89.0f, "%.1f");
		ImGui::SliderFloat("Max Slope (deg)", &m_Settings.MaxSlopeDeg, 0.0f, 89.0f, "%.1f");
		ImGui::DragFloat("Min Height (m)", &m_Settings.MinHeight, 0.5f, 0.0f, 600.0f);
		ImGui::DragFloat("Max Height (m)", &m_Settings.MaxHeight, 0.5f, 0.0f, 600.0f);
		ImGui::InputInt("Terrain Layer (-1=Any)", &m_Settings.RequiredLayer);
		int seed = static_cast<int>(m_Settings.Seed);
		if (ImGui::InputInt("Seed", &seed))
			m_Settings.Seed = static_cast<uint32_t>(std::max(0, seed));
		ImGui::DragFloat2("Scale Range", &m_Settings.ScaleRange.x, 0.02f, 0.1f, 5.0f);
		ImGui::Checkbox("Align To Normal", &m_Settings.AlignToNormal);

		ImGui::Separator();
		if (ImGui::Button("Undo")) m_Engine.Undo();
		ImGui::SameLine();
		if (ImGui::Button("Redo")) m_Engine.Redo();
		ImGui::SameLine();
		if (ImGui::Button("Clear Instances")) m_Engine.Clear();
		ImGui::EndDisabled();

		ImGui::Separator();
		ImGui::TextUnformatted("LOD & Diagnostics (Read-Only)");
		ImGui::Text("Total Instances: %zu", m_Engine.GetInstances().size());
		ImGui::Text("Near / Mid / Billboard: %.0fm / %.0fm / %.0fm",
			m_LodSystem.MidEnterDist, m_LodSystem.BillboardEnterDist, m_LodSystem.CullDist);
		if (!m_Status.empty())
			ImGui::TextDisabled("%s", m_Status.c_str());

		ImGui::End();
	}

} // namespace TomCat
