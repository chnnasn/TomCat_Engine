#pragma once

#include "TomCat/Editor/EditorAlignmentTools.h"

#include <imgui.h>
#include <functional>
#include <string>
#include <vector>

namespace TomCat {

	// Compact tool panel for E8 Multi-Object Align, Equal-Center/Gap Distribute, and Ground Drop.
	class AlignmentToolsPanel final
	{
	public:
		void OnImGuiRender(
			bool* open,
			Scene* scene,
			bool editable,
			const std::vector<UUID>& selection,
			UUID primarySelection,
			const std::function<void(const char*)>& commitTransaction)
		{
			if (open && !*open)
				return;

			if (!ImGui::Begin("Alignment & Distribution", open))
			{
				ImGui::End();
				return;
			}

			const std::vector<UUID> roots = scene
				? EditorAlignmentTools::FilterTopLevelSelection(*scene, selection)
				: std::vector<UUID>{};

			ImGui::Text("Top-level selected objects: %zu", roots.size());
			if (!editable)
				ImGui::TextDisabled("Available in Edit mode.");

			ImGui::Separator();
			int refMode = static_cast<int>(m_ReferenceMode);
			if (ImGui::Combo("Reference", &refMode, "Selection Bounds\0Primary Selection\0"))
				m_ReferenceMode = static_cast<AlignReferenceMode>(refMode);
			ImGui::Checkbox("Use Bounds", &m_UseBounds);

			const bool canAlign = editable && scene != nullptr && roots.size() >= 2;
			const bool canDistribute = editable && scene != nullptr && roots.size() >= 3;
			const bool canDrop = editable && scene != nullptr && !roots.empty();

			ImGui::Separator();
			ImGui::TextUnformatted("Align");
			if (!canAlign)
				ImGui::BeginDisabled();
			const char* axisNames[3] = { "X", "Y", "Z" };
			for (int a = 0; a < 3; ++a)
			{
				ImGui::PushID(a);
				ImGui::Text("%s:", axisNames[a]);
				ImGui::SameLine();
				if (ImGui::SmallButton("Min"))
				{
					if (EditorAlignmentTools::AlignEntities(*scene, selection, primarySelection,
						static_cast<AlignAxis>(a), AlignEdge::Min, m_ReferenceMode, m_UseBounds) > 0)
						commitTransaction("Align Selection");
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Center"))
				{
					if (EditorAlignmentTools::AlignEntities(*scene, selection, primarySelection,
						static_cast<AlignAxis>(a), AlignEdge::Center, m_ReferenceMode, m_UseBounds) > 0)
						commitTransaction("Align Selection");
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Max"))
				{
					if (EditorAlignmentTools::AlignEntities(*scene, selection, primarySelection,
						static_cast<AlignAxis>(a), AlignEdge::Max, m_ReferenceMode, m_UseBounds) > 0)
						commitTransaction("Align Selection");
				}
				ImGui::PopID();
			}
			if (!canAlign)
				ImGui::EndDisabled();

			ImGui::Separator();
			ImGui::TextUnformatted("Distribute");
			int distMode = static_cast<int>(m_DistributeMode);
			if (ImGui::Combo("Spacing", &distMode, "Equal Centers\0Equal Gaps\0"))
				m_DistributeMode = static_cast<DistributeMode>(distMode);

			if (!canDistribute)
				ImGui::BeginDisabled();
			for (int a = 0; a < 3; ++a)
			{
				if (a > 0) ImGui::SameLine();
				std::string label = std::string("Distribute ") + axisNames[a];
				if (ImGui::Button(label.c_str()))
				{
					if (EditorAlignmentTools::DistributeEntities(*scene, selection,
						static_cast<AlignAxis>(a), m_DistributeMode) > 0)
						commitTransaction("Distribute Selection");
				}
			}
			if (!canDistribute)
				ImGui::EndDisabled();

			ImGui::Separator();
			if (!canDrop)
				ImGui::BeginDisabled();
			if (ImGui::Button("Drop to Ground (End)"))
			{
				const GroundDropResult res = EditorAlignmentTools::DropEntitiesToGround(*scene, selection);
				if (res.MovedCount > 0)
					commitTransaction("Drop Selection to Ground");
				m_LastStatus = "Dropped " + std::to_string(res.MovedCount) + ", no surface under " +
					std::to_string(res.UnchangedNoSurfaceCount) + ".";
			}
			if (!canDrop)
				ImGui::EndDisabled();

			if (!m_LastStatus.empty())
				ImGui::TextDisabled("%s", m_LastStatus.c_str());

			ImGui::End();
		}

	private:
		AlignReferenceMode m_ReferenceMode = AlignReferenceMode::SelectionBounds;
		DistributeMode m_DistributeMode = DistributeMode::EqualCenters;
		bool m_UseBounds = true;
		std::string m_LastStatus;
	};

}
