#include "panels/FoliagePanel.h"
#include "../DocumentCommands.h"
#include "TomCat/Editor/EditorControls.h"
#include "../EditorViewportHandles.h"

#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace TomCat {

	UUID FoliagePanel::EnsureTargetFoliageEntity(Scene* scene)
	{
		if (!scene) return UUID(0);
		if (static_cast<uint64_t>(m_TargetFoliageEntity) != 0)
		{
			Entity existing = scene->FindEntityByUUID(m_TargetFoliageEntity);
			if (existing && existing.HasComponent<FoliageComponent>())
				return m_TargetFoliageEntity;
		}
		auto view = scene->GetRegistry().view<ID, FoliageComponent>();
		for (auto raw : view)
		{
			m_TargetFoliageEntity = view.get<ID>(raw).id;
			SyncSceneFoliageToEngine(scene);
			return m_TargetFoliageEntity;
		}
		Entity created = scene->CreateEntity("Foliage Field");
		auto& fc = created.AddComponent<FoliageComponent>();
		fc.PrimitiveType = 5; // Cone/Tree-like primitive fallback until user assigns mesh
		fc.Color = { 0.24f, 0.58f, 0.22f, 1.0f };
		fc.CullDistance = m_LodSystem.CullDist;
		m_Engine.Clear();
		m_TargetFoliageEntity = created.GetUUID();
		m_Status = "Created target Foliage Field entity.";
		return m_TargetFoliageEntity;
	}

	void FoliagePanel::SyncSceneFoliageToEngine(Scene* scene)
	{
		if (!scene || static_cast<uint64_t>(m_TargetFoliageEntity) == 0) return;
		Entity e = scene->FindEntityByUUID(m_TargetFoliageEntity);
		if (!e || !e.HasComponent<FoliageComponent>()) return;
		auto& fc = e.GetComponent<FoliageComponent>();
		fc.EnsureInstancesDecoded();
		m_Engine.Clear();
		auto& dst = m_Engine.GetInstancesMutable();
		dst.reserve(fc.Instances.size());
		uint64_t nextId = 1;
		for (const auto& inst : fc.Instances)
		{
			ManagedFoliageInstance m;
			m.InstanceId = nextId++;
			m.PrototypeId = m_Settings.PrototypeId;
			m.LocalPosition = inst.Position;
			m.RotationEuler = { 0.0f, inst.Yaw, 0.0f };
			m.UniformScale = inst.Scale;
			dst.push_back(m);
		}
	}

	void FoliagePanel::SyncEngineToSceneFoliage(Scene* scene)
	{
		if (!scene) return;
		UUID targetId = EnsureTargetFoliageEntity(scene);
		Entity e = scene->FindEntityByUUID(targetId);
		if (!e || !e.HasComponent<FoliageComponent>()) return;
		auto& fc = e.GetComponent<FoliageComponent>();
		fc.Instances.clear();
		fc.Instances.reserve(m_Engine.GetInstances().size());
		for (const auto& inst : m_Engine.GetInstances())
		{
			FoliageInstance fi;
			fi.Position = inst.LocalPosition;
			fi.Yaw = inst.RotationEuler.y;
			fi.Scale = std::max(0.05f, inst.UniformScale);
			fi.Phase = static_cast<float>(inst.InstanceId % 628u) * 0.01f;
			fc.Instances.push_back(fi);
		}
		fc.SyncEncodedFromInstances();
		scene->MarkEntityRender3DDirty(static_cast<entt::entity>(e), true);
	}

	void FoliagePanel::History(Scene* scene, bool forward)
	{
		const bool changed = forward ? m_Engine.Redo() : m_Engine.Undo();
		if (changed && scene)
		{
			SyncEngineToSceneFoliage(scene);
			m_Status = forward ? "Redid foliage stroke." : "Undid foliage stroke.";
		}
	}

	void FoliagePanel::OnImGuiRender(bool* open, Scene* scene, bool isPlayMode)
	{
		if (!open || !*open)
		{
			Deactivate();
			return;
		}
		ImGui::SetNextWindowSize(ImVec2(360.0f, 520.0f), ImGuiCond_FirstUseEver);
		if (!ImGui::Begin("Foliage", open))
		{
			ImGui::End();
			return;
		}
		if (isPlayMode)
		{
			Deactivate();
			ImGui::TextDisabled("Read-only during Play mode.");
		}

		ImGui::BeginDisabled(isPlayMode || !scene);
		const bool activeBeforeClick=m_BrushActive;
		if (activeBeforeClick)
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.28f, 1.0f));
		if (ImGui::Button(m_BrushActive ? "Viewport Brush: ACTIVE (Esc to Exit)" : "Activate Viewport Brush", ImVec2(-1.0f, 0.0f)))
		{
			m_BrushActive = !m_BrushActive;
			if (m_BrushActive && scene)
				EnsureTargetFoliageEntity(scene);
		}
		if (activeBeforeClick)
			ImGui::PopStyleColor();

		if (ImGui::RadioButton("Paint (LMB)", !m_EraseMode)) m_EraseMode = false;
		ImGui::SameLine();
		if (ImGui::RadioButton("Erase (Shift+LMB)", m_EraseMode)) m_EraseMode = true;

		if (scene)
		{
			Entity target = static_cast<uint64_t>(m_TargetFoliageEntity) != 0
				? scene->FindEntityByUUID(m_TargetFoliageEntity) : Entity{};
			const char* targetName = (target && target.HasComponent<Tag>())
				? target.ReadComponent<Tag>()._Tag.c_str() : "(Auto-create Foliage Field)";
			if (EditorUI::BeginCombo("Target",targetName))
			{
				for (auto id : scene->GetEntityOrder())
				{
					auto candidate=scene->FindEntityByUUID(id);
					if (!candidate || !candidate.HasComponent<FoliageComponent>()) continue;
					const auto title=candidate.GetName()+"###"+std::to_string(uint64_t(id));
					if (ImGui::Selectable(title.c_str(),id==m_TargetFoliageEntity) && id!=m_TargetFoliageEntity)
					{
						m_TargetFoliageEntity=id;
						m_Connected=m_StrokeActive=false;
						SyncSceneFoliageToEngine(scene);
					}
				}
				ImGui::EndCombo();
			}
			if (!target && ImGui::Button("Find or Create Field"))
			{
				EnsureTargetFoliageEntity(scene);
				SyncSceneFoliageToEngine(scene);
			}
		}
		ImGui::Separator();

		int proto = static_cast<int>(m_Settings.PrototypeId);
		if (EditorUI::InputInt("Prototype ID", &proto))
			m_Settings.PrototypeId = static_cast<uint32_t>(std::max(0, proto));
		EditorUI::SliderFloat("Density (/100m^2)", &m_Settings.Density, 0.05f, 20.0f, "%.2f");
		EditorUI::SliderFloat("Brush Radius (m)", &m_Settings.Radius, 1.0f, 128.0f, "%.1f");
		EditorUI::SliderFloat("Min Spacing (m)", &m_Settings.MinSpacing, 0.25f, 32.0f, "%.2f");
		EditorUI::SliderFloat("Min Slope (deg)", &m_Settings.MinSlopeDeg, 0.0f, 89.0f, "%.1f");
		EditorUI::SliderFloat("Max Slope (deg)", &m_Settings.MaxSlopeDeg, 0.0f, 89.0f, "%.1f");
		EditorUI::DragFloat("Min Height (m)", &m_Settings.MinHeight, 0.5f, -500.0f, 600.0f);
		EditorUI::DragFloat("Max Height (m)", &m_Settings.MaxHeight, 0.5f, -500.0f, 600.0f);
		EditorUI::InputInt("Terrain Layer (-1=Any)", &m_Settings.RequiredLayer);
		int seed = static_cast<int>(m_Settings.Seed);
		if (EditorUI::InputInt("Seed", &seed))
			m_Settings.Seed = static_cast<uint32_t>(std::max(0, seed));
		EditorUI::DragFloat2("Scale Range", &m_Settings.ScaleRange.x, 0.02f, 0.1f, 5.0f);
		EditorUI::Checkbox("Align To Normal", &m_Settings.AlignToNormal);
		m_Settings.MaxHeight=std::max(m_Settings.MinHeight,m_Settings.MaxHeight);
		m_Settings.MaxSlopeDeg=std::max(m_Settings.MinSlopeDeg,m_Settings.MaxSlopeDeg);
		m_Settings.ScaleRange.y=std::max(m_Settings.ScaleRange.x,m_Settings.ScaleRange.y);
		m_Settings.RequiredLayer=std::clamp(m_Settings.RequiredLayer,-1,7);
		ImGui::TextDisabled("%zu instances | [ ] radius",m_Engine.GetInstances().size());

		ImGui::Separator();
		if (DocumentCommands::Button("Undo",DocumentCommands::Action::Undo)) History(scene, false);
		ImGui::SameLine();
		if (DocumentCommands::Button("Redo",DocumentCommands::Action::Redo)) History(scene, true);
		ImGui::SameLine();
		if (ImGui::Button("Clear Instances"))
		{
			m_Engine.Clear();
			SyncEngineToSceneFoliage(scene);
			m_Status = "Cleared all foliage instances.";
		}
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

	void FoliagePanel::Canvas(const EditorViewportHandles& view, Scene* scene,
		const TerrainSurfaceV2* activeTerrain, const glm::mat4* terrainWorld, bool hover)
	{
		if (!m_BrushActive || !scene) return;
		if (ImGui::IsKeyPressed(ImGuiKey_Escape))
		{
			if (m_StrokeActive)
			{
				m_Engine.EndStroke(true);
				SyncEngineToSceneFoliage(scene);
			}
			Deactivate();
			return;
		}

		auto& io = ImGui::GetIO();
		if (!hover || io.KeyAlt || io.MouseDown[1] || io.MouseDown[2])
		{
			if (m_StrokeActive && !ImGui::IsMouseDown(0))
			{
				m_Engine.EndStroke(false);
				m_StrokeActive = false;
			}
			m_Connected = false;
			return;
		}

		glm::vec2 mouse{ io.MousePos.x, io.MousePos.y };
		glm::vec3 rayO(0.0f), rayD(0.0f);
		if (!view.ScreenToWorldRay(mouse, rayO, rayD)) return;

		glm::vec3 hitWorld(0.0f);
		bool hitOk = false;
		const bool useTerrain = activeTerrain && terrainWorld && std::abs(glm::determinant(*terrainWorld)) > 1e-8f;
		glm::mat4 invTerrain(1.0f);
		if (useTerrain)
		{
			invTerrain = glm::inverse(*terrainWorld);
			const glm::vec3 lo = glm::vec3(invTerrain * glm::vec4(rayO, 1.0f));
			const glm::vec3 ld = glm::vec3(invTerrain * glm::vec4(rayD, 0.0f));
			const TerrainRaycastHit th = activeTerrain->Raycast(lo, ld, 1e6f, false);
			if (th.Hit)
			{
				hitWorld = glm::vec3((*terrainWorld) * glm::vec4(th.Point, 1.0f));
				hitOk = true;
			}
		}
		if (!hitOk && std::abs(rayD.y) > 1e-6f)
		{
			const float t = -rayO.y / rayD.y;
			if (t > 0.0f && t < 5000.0f)
			{
				hitWorld = rayO + rayD * t;
				hitOk = true;
			}
		}
		if (!hitOk)
		{
			m_Connected = false;
			return;
		}

		auto sampleSurface = [&](float wx, float wz) -> FoliageSurfaceSample {
			FoliageSurfaceSample s;
			if (useTerrain)
			{
				const glm::vec3 localP = glm::vec3(invTerrain * glm::vec4(wx, hitWorld.y, wz, 1.0f)) - activeTerrain->LocalOrigin;
				if (!activeTerrain->ContainsLocalXZ(localP.x, localP.z))
					return s;
				const int32_t cx = std::clamp<int32_t>(static_cast<int32_t>(std::floor(localP.x / activeTerrain->Spacing)), activeTerrain->MinSampleX(), activeTerrain->MaxSampleX() - 1);
				const int32_t cz = std::clamp<int32_t>(static_cast<int32_t>(std::floor(localP.z / activeTerrain->Spacing)), activeTerrain->MinSampleZ(), activeTerrain->MaxSampleZ() - 1);
				s.IsHole = activeTerrain->IsHoleCell(cx, cz);
				const float ly = activeTerrain->SampleHeightBilinear(localP.x, localP.z);
				const glm::vec3 wp = glm::vec3((*terrainWorld) * glm::vec4(activeTerrain->LocalOrigin + glm::vec3(localP.x, ly, localP.z), 1.0f));
				s.Height = wp.y;
				s.Normal = glm::normalize(glm::mat3(*terrainWorld) * activeTerrain->ComputeSeamlessNormal(cx, cz));
				const auto weights = activeTerrain->GetLayerWeights(cx, cz);
				uint32_t dom = 0;
				uint8_t best = 0;
				for (uint32_t li = 0; li < 8; ++li)
					if (weights[li] > best) { best = weights[li]; dom = li; }
				s.DominantLayer = dom;
				s.Valid = true;
				return s;
			}
			s.Valid = true;
			s.IsHole = false;
			s.Height = 0.0f;
			s.Normal = { 0.0f, 1.0f, 0.0f };
			s.DominantLayer = 0;
			return s;
		};

		// Draw 3D viewport brush circle conformed to terrain height
        if (!io.WantTextInput && !io.KeyCtrl && !io.KeySuper && !io.MouseDown[0] &&
            !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        {
            const int step=int(ImGui::IsKeyPressed(ImGuiKey_RightBracket))-int(ImGui::IsKeyPressed(ImGuiKey_LeftBracket));
            if (step) m_Settings.Radius=std::clamp(m_Settings.Radius*(step>0 ? 1.15f : 1.f/1.15f),1.f,128.f);
        }
		const bool erasing = m_EraseMode || io.KeyShift;
		const ImU32 ringCol = erasing ? IM_COL32(240, 88, 72, 255) : IM_COL32(82, 224, 118, 255);
		auto* draw = ImGui::GetWindowDrawList();
		glm::vec2 prev{}, pt{};
		bool valid = false;
		for (int i = 0; i <= 64; ++i)
		{
			const float a = 6.2831853f * static_cast<float>(i) / 64.0f;
			const float px = hitWorld.x + m_Settings.Radius * std::cos(a);
			const float pz = hitWorld.z + m_Settings.Radius * std::sin(a);
			const auto samp = sampleSurface(px, pz);
			const float py = samp.Valid ? samp.Height + 0.12f : hitWorld.y + 0.12f;
			const bool ok = view.WorldToScreen({ px, py, pz }, pt);
			if (ok && valid)
			{
				draw->AddLine({ prev.x, prev.y }, { pt.x, pt.y }, IM_COL32(0, 0, 0, 150), 4.0f);
				draw->AddLine({ prev.x, prev.y }, { pt.x, pt.y }, ringCol, 2.0f);
			}
			prev = pt;
			valid = ok;
		}

		const glm::vec2 curXZ{ hitWorld.x, hitWorld.z };
		if (ImGui::IsMouseClicked(0))
		{
			EnsureTargetFoliageEntity(scene);
			m_Engine.BeginStroke(m_NextStrokeId++);
			m_StrokeActive = true;
			m_Connected = false;
		}
		if (m_StrokeActive && ImGui::IsMouseDown(0))
		{
			if (!m_Connected || glm::length(mouse - m_LastMouse) >= 2.0f)
			{
				const glm::vec2 fromXZ = m_Connected ? m_LastXZ : curXZ;
				uint32_t deltaCount = 0;
				if (erasing)
					deltaCount = m_Engine.EraseStrokePath(fromXZ, curXZ, m_Settings.Radius, -1);
				else
					deltaCount = m_Engine.PaintStrokePath(fromXZ, curXZ, m_Settings, sampleSurface);
				if (deltaCount > 0)
				{
					SyncEngineToSceneFoliage(scene);
					m_Status = erasing
						? ("Erased " + std::to_string(deltaCount) + " foliage instance(s).")
						: ("Painted " + std::to_string(deltaCount) + " foliage instance(s).");
				}
				m_LastXZ = curXZ;
				m_LastMouse = mouse;
				m_Connected = true;
			}
		}
		else if (m_StrokeActive && !ImGui::IsMouseDown(0))
		{
			m_Engine.EndStroke(false);
			m_StrokeActive = false;
			m_Connected = false;
		}
	}

} // namespace TomCat
