#include "panels/ShaderGraphPanel.h"
#include "../DocumentCommands.h"
#include "TomCat/Editor/EditorControls.h"

#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Scene.h"

#include <imgui.h>

#include <algorithm>
#include <cstring>

namespace TomCat {

	ShaderGraphPanel::ShaderGraphPanel()
	{
		m_Graph = ShaderGraphAsset::CreateDefaultPbr();
		Recompile();
	}

	void ShaderGraphPanel::Recompile()
	{
		m_Edited=true;
		m_LastCompile = ShaderGraphCompiler::Compile(m_Graph);
		if (m_LastCompile.Succeeded)
			m_LastGood = m_LastCompile;
	}

	void ShaderGraphPanel::OnImGuiRender(bool* open, Scene* scene, Entity selectedEntity)
	{
		if (!open || !*open)
			return;
		ImGui::SetNextWindowSize(ImVec2(920.0f, 560.0f), ImGuiCond_FirstUseEver);
		if (!ImGui::Begin("Shader Graph", open))
		{
			ImGui::End();
			return;
		}

		m_History.Begin(m_Graph,true);
		for (bool redo:{false,true})
		{
			ImGui::BeginDisabled(!m_History.CanStep(redo));
			if (DocumentCommands::HistoryButton(redo ? "Redo" : "Undo",redo))
			{
				bool dirty=false;
				m_History.Step(redo,m_Graph,dirty);
				m_SelectedNodeIndex=-1;
				Recompile();
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
		}
		m_Edited=false;
		auto addNode = [&](ShaderNodeKind kind, const char* prefix, glm::vec4 defaultVal = { 1, 1, 1, 1 }) {
			uint32_t nextId = 1;
			for (const auto& n : m_Graph.Nodes) nextId = std::max(nextId, n.Id + 1);
			m_Graph.Nodes.push_back({ nextId, kind, std::string(prefix) + "_" + std::to_string(nextId), { 260.0f, 300.0f }, defaultVal, "", 0 });
			m_SelectedNodeIndex = static_cast<int>(m_Graph.Nodes.size()) - 1;
			Recompile();
		};

		if (ImGui::Button("Compile")) { Recompile(); m_Edited=false; }
		ImGui::SameLine();
        if (ImGui::Button("+ Node")) ImGui::OpenPopup("Add shader node");
        if (ImGui::BeginPopup("Add shader node"))
        {
            for (auto kind : {ShaderNodeKind::ConstantColor, ShaderNodeKind::ConstantFloat, ShaderNodeKind::UV,
                ShaderNodeKind::TextureSample, ShaderNodeKind::Add, ShaderNodeKind::Multiply, ShaderNodeKind::Lerp,
                ShaderNodeKind::Subtract,
                ShaderNodeKind::Minimum,
                ShaderNodeKind::Maximum,
                ShaderNodeKind::OneMinus,
                ShaderNodeKind::Saturate,
                ShaderNodeKind::Absolute,
                ShaderNodeKind::Dot3,
                ShaderNodeKind::Sine,
                ShaderNodeKind::Fraction,
                ShaderNodeKind::Normalize, ShaderNodeKind::NormalUnpack, ShaderNodeKind::Fresnel})
            {
                const auto label=ShaderNodeKindToString(kind);
                if (ImGui::MenuItem(label)) {
                    addNode(kind,label,kind==ShaderNodeKind::Fresnel ? glm::vec4(3,0,0,0) : glm::vec4(1));
                    if (kind==ShaderNodeKind::TextureSample) {
                        auto& added=m_Graph.Nodes.back();
                        for (uint32_t slot=0;slot<ShaderGraphCompiler::MaxSamplerLimit;++slot)
                            if (std::none_of(m_Graph.Nodes.begin(),m_Graph.Nodes.end()-1,[&](const auto& node){
                                return node.Kind==kind && node.TextureBindingSlot==slot;
                            })) { added.TextureBindingSlot=slot; break; }
                        Recompile();
                    }
                }
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
		if (ImGui::Button("Export .tcmat"))
		{
			const std::filesystem::path outDir = !m_ProjectRoot.empty()
				? (m_ProjectRoot / "Assets" / "Materials")
				: (std::filesystem::temp_directory_path() / "TomCatShaderGraphs");
			const auto exp = ShaderGraphCompiler::ExportMaterialAssets(m_Graph, outDir, !m_ProjectRoot.empty());
			if (exp.Succeeded)
			{
				m_Status = "Exported " + exp.MaterialPath.filename().string() + " + " + exp.ShaderPath.filename().string();
				if (scene && selectedEntity && selectedEntity.HasComponent<MeshComponent>() && static_cast<uint64_t>(exp.MaterialHandle) != 0)
				{
					auto& mc = selectedEntity.GetComponent<MeshComponent>();
					if (mc.MaterialSlots.empty()) mc.MaterialSlots.push_back(exp.MaterialHandle);
					else mc.MaterialSlots[0] = exp.MaterialHandle;
					scene->MarkRender3DMaterialDirty();
				}
			}
			else
			{
				m_Status = "Export failed: " + exp.Error;
			}
		}
		ImGui::SameLine();
		const bool canApplyLive = scene && selectedEntity && selectedEntity.HasComponent<MeshComponent>() && m_LastCompile.Succeeded;
		ImGui::BeginDisabled(!canApplyLive);
		if (ImGui::Button("Apply Live To Selected"))
		{
			std::string err;
			auto mat = ShaderGraphCompiler::BuildRuntimeMaterial(m_Graph, &err);
			if (mat)
			{
				auto& mc = selectedEntity.GetComponent<MeshComponent>();
				if (mc.InstanceMaterials.empty()) mc.InstanceMaterials.resize(1);
				mc.InstanceMaterials[0] = std::move(mat);
				scene->MarkRender3DMaterialDirty();
				m_Status = "Applied compiled ShaderGraph material live to selected entity.";
			}
			else
			{
				m_Status = "Live apply failed: " + err;
			}
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (ImGui::Button("Reset 100%")) { m_Zoom = 1.0f; m_Pan = { 0.0f, 0.0f }; }

		if (m_LastCompile.Succeeded)
			ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "Compiled OK (Samplers: %u/%u)%s%s",
				m_LastCompile.SamplerCount, ShaderGraphCompiler::MaxSamplerLimit,
				m_Status.empty() ? "" : "  |  ", m_Status.c_str());
		else
			ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "Compile Error [Node %u]: %s (keeping last good)",
				m_LastCompile.ErrorNodeId, m_LastCompile.Error.c_str());
		ImGui::Separator();

		const float totalW = ImGui::GetContentRegionAvail().x;
		const float inspectorW = std::max(260.0f, totalW * 0.32f);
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
		const float nodeW = 148.0f * m_Zoom;
		const float nodeH = 56.0f * m_Zoom;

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
			auto& n = m_Graph.Nodes[static_cast<size_t>(i)];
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
			if (isSel && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
			{
				m_Edited=true;
				n.EditorPos.x += ImGui::GetIO().MouseDelta.x / m_Zoom;
				n.EditorPos.y += ImGui::GetIO().MouseDelta.y / m_Zoom;
			}
		}
		ImGui::EndChild();

		ImGui::SameLine();

		// Node Inspector & Wiring Controls
		ImGui::BeginChild("##ShaderGraphInspector", ImVec2(0.0f, 0.0f), true);
		char nameBuf[128]{};
		std::strncpy(nameBuf, m_Graph.Name.c_str(), sizeof(nameBuf) - 1);
		if (EditorUI::InputText("Graph Name", nameBuf, sizeof(nameBuf)))
			{ m_Graph.Name = nameBuf; m_Edited=true; }
		ImGui::Separator();
		ImGui::TextUnformatted("Selected Node");
		if (m_SelectedNodeIndex >= 0 && m_SelectedNodeIndex < static_cast<int>(m_Graph.Nodes.size()))
		{
			auto& n = m_Graph.Nodes[static_cast<size_t>(m_SelectedNodeIndex)];
			ImGui::Text("ID: %u (%s)", n.Id, ShaderNodeKindToString(n.Kind));
			bool edited = false;
			if (n.Kind == ShaderNodeKind::ConstantFloat || n.Kind == ShaderNodeKind::Fresnel)
				edited |= EditorUI::DragFloat("Value", &n.ConstValue.x, 0.02f);
			else if (n.Kind == ShaderNodeKind::ConstantColor)
				edited |= ImGui::ColorEdit4("Color", &n.ConstValue.x);
			m_Edited |= EditorUI::DragFloat2("Pos", &n.EditorPos.x, 2.0f);
			if (edited) Recompile();

			ImGui::Separator();
            if (n.Kind!=ShaderNodeKind::PbrMasterOutput && n.Kind!=ShaderNodeKind::UnlitMasterOutput)
            {
                auto& links=m_Graph.Links;
                auto matches=[&](const auto& link) {return link.ToNode==uint32_t(m_LinkToNodeId) && link.ToPort==uint32_t(m_LinkToPort);};
                std::string preview="Choose target...";
                for (const auto& target:m_Graph.Nodes) if (target.Id!=n.Id && target.Id==uint32_t(m_LinkToNodeId))
                    if (auto port=ShaderInputName(target.Kind,m_LinkToPort)) preview=target.Name+" / "+port;
                const bool selected=preview!="Choose target...";
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##Target",preview.c_str())) {
                    for (const auto& target:m_Graph.Nodes) if (target.Id!=n.Id) {
                        for (int i=0;auto port=ShaderInputName(target.Kind,i);++i) {
                            std::string label=target.Name+" / "+port+"  (#"+std::to_string(target.Id)+")";
                            if (ImGui::Selectable(label.c_str())) {
                                m_LinkToNodeId=target.Id;
                                m_LinkToPort=i;
                            }
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::BeginDisabled(!selected);
                const auto link=std::find_if(links.begin(),links.end(),matches);
                const bool connected=link!=links.end() && link->FromNode==n.Id;
                if (ImGui::Button(connected?"Disconnect":link==links.end()?"Connect":"Replace link"))
                {
                    auto draft=m_Graph;
                    std::erase_if(draft.Links,matches);
                    if (!connected) draft.Links.push_back({n.Id,0u,uint32_t(m_LinkToNodeId),uint32_t(m_LinkToPort)});
                    auto check=ShaderGraphCompiler::Compile(draft);
                    if (connected || check.Succeeded) {
                        links=std::move(draft.Links);
                        m_Status.clear();
                        Recompile();
                    } else m_Status=check.Error;
                }
                ImGui::EndDisabled();
            }
			if (n.Kind != ShaderNodeKind::PbrMasterOutput && n.Kind != ShaderNodeKind::UnlitMasterOutput)
			{
				ImGui::SameLine();
				if (ImGui::Button("Delete Node"))
				{
					const uint32_t delId = n.Id;
					m_Graph.Links.erase(std::remove_if(m_Graph.Links.begin(), m_Graph.Links.end(), [&](const ShaderGraphLink& l) {
						return l.FromNode == delId || l.ToNode == delId;
					}), m_Graph.Links.end());
					m_Graph.Nodes.erase(m_Graph.Nodes.begin() + m_SelectedNodeIndex);
					m_SelectedNodeIndex = std::max(0, m_SelectedNodeIndex - 1);
					Recompile();
				}
			}
		}
		ImGui::Separator();
		ImGui::Text("Reflection Bindings: %zu", m_LastGood.Reflection.size());
		for (const auto& r : m_LastGood.Reflection)
			ImGui::BulletText("binding(%u) %s", 2u + r.Binding, r.Name.c_str());
		ImGui::EndChild();
		m_History.End(m_Graph,m_Edited,ImGui::GetActiveID());
		ImGui::End();
	}

} // namespace TomCat
