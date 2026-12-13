#include "panels/ShaderGraphPanel.h"

#include <imgui.h>

#include <algorithm>

namespace TomCat {

	ShaderGraphPanel::ShaderGraphPanel()
	{
		m_Graph = ShaderGraphAsset::CreateDefaultPbr();
		Recompile();
	}

	void ShaderGraphPanel::Recompile()
	{
		m_LastCompile = ShaderGraphCompiler::Compile(m_Graph);
		if (m_LastCompile.Succeeded)
			m_LastGood = m_LastCompile;
	}

	void ShaderGraphPanel::OnImGuiRender(bool* open)
	{
		if (!open || !*open)
			return;
		ImGui::SetNextWindowSize(ImVec2(880.0f, 540.0f), ImGuiCond_FirstUseEver);
		if (!ImGui::Begin("Shader Graph", open))
		{
			ImGui::End();
			return;
		}

		if (ImGui::Button("Compile Graph")) Recompile();
		ImGui::SameLine();
		if (ImGui::Button("+ Add Multiply"))
		{
			uint32_t nextId = 1;
			for (const auto& n : m_Graph.Nodes) nextId = std::max(nextId, n.Id + 1);
			m_Graph.Nodes.push_back({ nextId, ShaderNodeKind::Multiply, "Mul_" + std::to_string(nextId), { 320.0f, 320.0f } });
		}
		ImGui::SameLine();
		if (ImGui::Button("Reset 100%")) { m_Zoom = 1.0f; m_Pan = { 0.0f, 0.0f }; }
		ImGui::SameLine();
		if (m_LastCompile.Succeeded)
			ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "Compiled OK (Samplers: %u/%u)",
				m_LastCompile.SamplerCount, ShaderGraphCompiler::MaxSamplerLimit);
		else
			ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "Compile Error [Node %u]: %s (keeping last good)",
				m_LastCompile.ErrorNodeId, m_LastCompile.Error.c_str());
		ImGui::Separator();

		const float totalW = ImGui::GetContentRegionAvail().x;
		const float inspectorW = std::max(240.0f, totalW * 0.30f);
		const float canvasW = std::max(280.0f, totalW - inspectorW - 8.0f);

		// Node Canvas
		ImGui::BeginChild("##ShaderGraphCanvas", ImVec2(canvasW, 0.0f), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const ImVec2 size = ImGui::GetContentRegionAvail();
		ImDrawList* dl = ImGui::GetWindowDrawList();
		dl->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(34, 34, 38, 255));

		ImGui::InvisibleButton("##SGCanvasBtn", size);
		if (ImGui::IsItemHovered())
		{
			if (ImGui::GetIO().MouseWheel != 0.0f)
				m_Zoom = std::clamp(m_Zoom * (1.0f + ImGui::GetIO().MouseWheel * 0.1f), 0.4f, 2.5f);
			if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
			{
				m_Pan.x += ImGui::GetIO().MouseDelta.x;
				m_Pan.y += ImGui::GetIO().MouseDelta.y;
			}
		}

		auto nodeScreenPos = [&](const ShaderGraphNode& n) {
			return ImVec2(origin.x + m_Pan.x + n.EditorPos.x * m_Zoom,
				origin.y + m_Pan.y + n.EditorPos.y * m_Zoom);
		};
		const float nodeW = 140.0f * m_Zoom;
		const float nodeH = 54.0f * m_Zoom;

		// Draw Links
		for (const auto& l : m_Graph.Links)
		{
			const ShaderGraphNode* src = nullptr;
			const ShaderGraphNode* dst = nullptr;
			for (const auto& n : m_Graph.Nodes)
			{
				if (n.Id == l.FromNode) src = &n;
				if (n.Id == l.ToNode) dst = &n;
			}
			if (src && dst)
			{
				const ImVec2 a = nodeScreenPos(*src);
				const ImVec2 b = nodeScreenPos(*dst);
				dl->AddLine(ImVec2(a.x + nodeW, a.y + nodeH * 0.5f),
					ImVec2(b.x, b.y + nodeH * 0.5f), IM_COL32(140, 200, 250, 220), 2.0f);
			}
		}

		// Draw Nodes
		for (int i = 0; i < static_cast<int>(m_Graph.Nodes.size()); ++i)
		{
			const auto& n = m_Graph.Nodes[static_cast<size_t>(i)];
			const ImVec2 p0 = nodeScreenPos(n);
			const ImVec2 p1(p0.x + nodeW, p0.y + nodeH);
			const bool isErr = (!m_LastCompile.Succeeded && m_LastCompile.ErrorNodeId == n.Id);
			const bool isSel = (i == m_SelectedNodeIndex);
			dl->AddRectFilled(p0, p1, isErr ? IM_COL32(110, 38, 38, 255) : IM_COL32(52, 54, 60, 255), 3.0f);
			dl->AddRect(p0, p1, isSel ? IM_COL32(117, 183, 233, 255) : IM_COL32(28, 28, 30, 255), 3.0f, 0, isSel ? 2.0f : 1.0f);
			dl->AddText(ImVec2(p0.x + 6.0f, p0.y + 6.0f), IM_COL32(235, 235, 235, 255), n.Name.c_str());
			dl->AddText(ImVec2(p0.x + 6.0f, p0.y + 24.0f), IM_COL32(170, 170, 175, 255), ShaderNodeKindToString(n.Kind));
			if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
			{
				const ImVec2 mp = ImGui::GetIO().MousePos;
				if (mp.x >= p0.x && mp.x <= p1.x && mp.y >= p0.y && mp.y <= p1.y)
					m_SelectedNodeIndex = i;
			}
		}
		ImGui::EndChild();

		ImGui::SameLine();

		// Node Inspector & Generated GLSL Preview
		ImGui::BeginChild("##ShaderGraphInspector", ImVec2(0.0f, 0.0f), true);
		ImGui::TextUnformatted("Node Properties");
		ImGui::Separator();
		if (m_SelectedNodeIndex >= 0 && m_SelectedNodeIndex < static_cast<int>(m_Graph.Nodes.size()))
		{
			auto& n = m_Graph.Nodes[static_cast<size_t>(m_SelectedNodeIndex)];
			ImGui::Text("ID: %u (%s)", n.Id, ShaderNodeKindToString(n.Kind));
			if (n.Kind == ShaderNodeKind::ConstantFloat)
				ImGui::DragFloat("Value", &n.ConstValue.x, 0.02f);
			else if (n.Kind == ShaderNodeKind::ConstantColor)
				ImGui::ColorEdit4("Color", &n.ConstValue.x);
			ImGui::DragFloat2("Pos", &n.EditorPos.x, 2.0f);
		}
		ImGui::Separator();
		ImGui::Text("Reflection Bindings: %zu", m_LastGood.Reflection.size());
		for (const auto& r : m_LastGood.Reflection)
			ImGui::BulletText("binding(%u) %s", r.Binding, r.Name.c_str());
		ImGui::EndChild();

		ImGui::End();
	}

} // namespace TomCat
