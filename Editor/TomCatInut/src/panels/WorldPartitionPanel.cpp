#include "panels/WorldPartitionPanel.h"
#include "TomCat/Editor/EditorControls.h"

#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>

namespace TomCat {

	WorldPartitionPanel::WorldPartitionPanel()
	{
		m_Manifest = WorldManifest::CreateGrid("DefaultWorld", -3, 3, -3, 3, 256.0);
		SyncSnapshotFromManifest();
	}

	void WorldPartitionPanel::SetProjectRoot(const std::filesystem::path& projectRoot)
	{
		if (m_ProjectRoot == projectRoot)
			return;
		m_ProjectRoot = projectRoot;
		const auto path = projectRoot / "Assets" / "WorldManifest.tcworld";
		std::string err;
		if (std::filesystem::exists(path) && m_Manifest.LoadFromFile(path, &err))
		{
			SyncSnapshotFromManifest();
			m_StatusMessage = "Loaded WorldManifest.tcworld";
		}
	}

	void WorldPartitionPanel::SyncSnapshotFromManifest(Scene* scene, const glm::vec3* cameraWorldPos)
	{
		if (scene && cameraWorldPos && m_AutoFollowCamera)
		{
			m_Snapshot.FocusCell = WorldManifest::WorldCellFromPosition(
				glm::dvec3(*cameraWorldPos), scene->GetWorldOriginOffset(), m_Manifest.CellSize);
		}

		// Aggregate real live entity counts & proxy residency per cell from the active Scene
		std::unordered_map<uint64_t, uint32_t> entityCountsByCell;
		auto packCoord = [](int32_t x, int32_t z) -> uint64_t {
			return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(z);
		};
		if (scene)
		{
			const glm::dvec3 origin = scene->GetWorldOriginOffset();
			auto view = scene->GetRegistry().view<ID, Transform>();
			for (auto raw : view)
			{
				const glm::mat4 world = scene->GetRuntimeRenderTransform(view.get<ID>(raw).id);
				const glm::ivec2 cell = WorldManifest::WorldCellFromPosition(
					glm::dvec3(world[3].x, world[3].y, world[3].z), origin, m_Manifest.CellSize);
				entityCountsByCell[packCoord(cell.x, cell.y)]++;
			}
		}

		m_Snapshot.ActiveRadius = m_Manifest.ActiveRadius;
		m_Snapshot.RetainRadius = m_Manifest.RetainRadius;
		m_Snapshot.Cells.clear();
		m_Snapshot.Cells.reserve(m_Manifest.Cells.size());
		for (const auto& c : m_Manifest.Cells)
		{
			WorldCellRuntimeInfo info;
			info.X = c.X;
			info.Z = c.Z;
			const auto cntIt = entityCountsByCell.find(packCoord(c.X, c.Z));
			info.EntityCount = (cntIt != entityCountsByCell.end()) ? cntIt->second : 0u;
			const int d = std::max(std::abs(c.X - m_Snapshot.FocusCell.x), std::abs(c.Z - m_Snapshot.FocusCell.y));
			if (d <= m_Snapshot.ActiveRadius)
				info.State = WorldCellStreamState::Traversable;
			else if (d <= m_Snapshot.RetainRadius)
				info.State = WorldCellStreamState::Activated;
			else
				info.State = WorldCellStreamState::Unloaded;
			info.HlodProxyUpToDate = (c.BakeDependencyHash != 0) || (info.EntityCount == 0);
			info.EstimatedResidencyBytes = (info.State == WorldCellStreamState::Unloaded)
				? 0ULL
				: (static_cast<uint64_t>(std::max<uint32_t>(1u, info.EntityCount)) * 64ULL * 1024ULL);
			m_Snapshot.Cells.push_back(std::move(info));
		}
	}

	void WorldPartitionPanel::OnImGuiRender(bool* open, Scene* scene, const glm::vec3& cameraWorldPos, bool isPlayMode)
	{
		if (!open || !*open)
			return;
		SyncSnapshotFromManifest(scene, &cameraWorldPos);

		ImGui::SetNextWindowSize(ImVec2(880.0f, 560.0f), ImGuiCond_FirstUseEver);
		if (!ImGui::Begin("World Partition", open))
		{
			ImGui::End();
			return;
		}

		// Top Toolbar
		if (ImGui::Button("Center Focus"))
		{
			m_PanOffset = { 0.0f, 0.0f };
			m_Zoom = 44.0f;
		}
		ImGui::SameLine();
		ImGui::Checkbox("Follow Camera", &m_AutoFollowCamera);
		ImGui::SameLine();
		ImGui::Checkbox("Failed Only", &m_FilterFailedOnly);
		ImGui::SameLine();
		if (!isPlayMode && !m_ProjectRoot.empty() && ImGui::Button("Save Manifest"))
		{
			std::string err;
			if (m_Manifest.SaveToFile(m_ProjectRoot / "Assets" / "WorldManifest.tcworld", &err))
				m_StatusMessage = "Saved WorldManifest.tcworld";
			else
				m_StatusMessage = "Save failed: " + err;
		}
		ImGui::SameLine();
		ImGui::TextDisabled("Mode: %s | World: %s (%.0fm) | Focus (%d,%d)",
			isPlayMode ? "Play" : "Edit",
			m_Manifest.WorldName.c_str(), m_Manifest.CellSize,
			m_Snapshot.FocusCell.x, m_Snapshot.FocusCell.y);
		ImGui::Separator();

		const float totalW = ImGui::GetContentRegionAvail().x;
		const float mapH = std::max(220.0f, ImGui::GetContentRegionAvail().y - 116.0f);
		const float detailsW = std::max(250.0f, totalW * 0.30f);
		const float mapW = std::max(280.0f, totalW - detailsW - 8.0f);

		// Center Top-Down 2D Grid Map
		ImGui::BeginChild("##WorldPartitionMap", ImVec2(mapW, mapH), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		const ImVec2 canvasPos = ImGui::GetCursorScreenPos();
		const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
		ImDrawList* dl = ImGui::GetWindowDrawList();
		dl->AddRectFilled(canvasPos, ImVec2(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y), IM_COL32(34, 34, 34, 255));

		ImGui::InvisibleButton("##MapCanvasInteract", canvasSize);
		if (ImGui::IsItemHovered())
		{
			const float wheel = ImGui::GetIO().MouseWheel;
			if (wheel != 0.0f)
				m_Zoom = std::clamp(m_Zoom * (1.0f + wheel * 0.12f), 16.0f, 128.0f);
			if (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
			{
				const ImVec2 delta = ImGui::GetIO().MouseDelta;
				m_PanOffset.x += delta.x;
				m_PanOffset.y += delta.y;
			}
		}

		const ImVec2 origin(canvasPos.x + canvasSize.x * 0.5f + m_PanOffset.x,
			canvasPos.y + canvasSize.y * 0.5f + m_PanOffset.y);

		for (int i = 0; i < static_cast<int>(m_Snapshot.Cells.size()); ++i)
		{
			const auto& cell = m_Snapshot.Cells[static_cast<size_t>(i)];
			if (m_FilterFailedOnly && cell.State != WorldCellStreamState::Failed)
				continue;
			const ImVec2 p0(origin.x + cell.X * m_Zoom, origin.y + cell.Z * m_Zoom);
			const ImVec2 p1(p0.x + m_Zoom - 2.0f, p0.y + m_Zoom - 2.0f);

			ImU32 fillCol = IM_COL32(55, 55, 58, 255);
			switch (cell.State)
			{
				case WorldCellStreamState::Traversable:   fillCol = IM_COL32(48, 122, 74, 255); break;
				case WorldCellStreamState::Activated:     fillCol = IM_COL32(52, 92, 132, 255); break;
				case WorldCellStreamState::Requested:
				case WorldCellStreamState::WaitingAssets: fillCol = IM_COL32(150, 118, 42, 255); break;
				case WorldCellStreamState::WaitingUnload: fillCol = IM_COL32(110, 74, 122, 255); break;
				case WorldCellStreamState::Failed:        fillCol = IM_COL32(165, 48, 48, 255); break;
				default: break;
			}
			dl->AddRectFilled(p0, p1, fillCol, 2.0f);
			const bool selected = (i == m_SelectedCellIndex);
			dl->AddRect(p0, p1, selected ? IM_COL32(117, 183, 233, 255) : IM_COL32(30, 30, 30, 255), 2.0f, 0, selected ? 2.0f : 1.0f);

			if (m_Zoom >= 32.0f)
			{
				char buf[48];
				if (cell.EntityCount > 0)
					std::snprintf(buf, sizeof(buf), "%d,%d (%u)", cell.X, cell.Z, cell.EntityCount);
				else
					std::snprintf(buf, sizeof(buf), "%d,%d", cell.X, cell.Z);
				dl->AddText(ImVec2(p0.x + 3.0f, p0.y + 3.0f), IM_COL32(235, 235, 235, 255), buf);
			}

			if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
			{
				const ImVec2 mp = ImGui::GetIO().MousePos;
				if (mp.x >= p0.x && mp.x <= p1.x && mp.y >= p0.y && mp.y <= p1.y)
					m_SelectedCellIndex = i;
			}
		}

		auto drawRing = [&](int radius, ImU32 col) {
			const ImVec2 r0(origin.x + (m_Snapshot.FocusCell.x - radius) * m_Zoom,
				origin.y + (m_Snapshot.FocusCell.y - radius) * m_Zoom);
			const ImVec2 r1(origin.x + (m_Snapshot.FocusCell.x + radius + 1) * m_Zoom,
				origin.y + (m_Snapshot.FocusCell.y + radius + 1) * m_Zoom);
			dl->AddRect(r0, r1, col, 0.0f, 0, 2.0f);
		};
		drawRing(m_Snapshot.ActiveRadius, IM_COL32(92, 230, 128, 220));
		drawRing(m_Snapshot.RetainRadius, IM_COL32(230, 190, 88, 190));

		ImGui::EndChild();
		ImGui::SameLine();

		// Right Details Pane
		ImGui::BeginChild("##WorldPartitionDetails", ImVec2(0.0f, mapH), true);
		ImGui::TextUnformatted("Live Cell Details");
		ImGui::Separator();
		if (scene)
		{
			const glm::dvec3 orig = scene->GetWorldOriginOffset();
			ImGui::TextDisabled("Origin Offset: (%.0f, %.0f, %.0f)", orig.x, orig.y, orig.z);
			ImGui::TextDisabled("Camera: (%.1f, %.1f, %.1f)", cameraWorldPos.x, cameraWorldPos.y, cameraWorldPos.z);
		}
		if (!isPlayMode)
		{
			EditorUI::SliderInt("Active Radius", &m_Manifest.ActiveRadius, 0, 5);
			m_Manifest.RetainRadius = std::max(m_Manifest.RetainRadius, m_Manifest.ActiveRadius);
			EditorUI::SliderInt("Retain Radius", &m_Manifest.RetainRadius, m_Manifest.ActiveRadius, 8);
		}
		ImGui::Separator();
		if (m_SelectedCellIndex >= 0 && m_SelectedCellIndex < static_cast<int>(m_Manifest.Cells.size()))
		{
			const auto& mc = m_Manifest.Cells[static_cast<size_t>(m_SelectedCellIndex)];
			const auto& rc = m_Snapshot.Cells[static_cast<size_t>(m_SelectedCellIndex)];
			ImGui::Text("Cell: (%d, %d)", mc.X, mc.Z);
			ImGui::Text("State: %s", WorldCellStreamStateToString(rc.State));
			ImGui::Text("Live Entities: %u", rc.EntityCount);
			ImGui::TextWrapped("Scene: %s", mc.ScenePathHint.c_str());
			ImGui::Text("Residency: %.2f MB", static_cast<double>(rc.EstimatedResidencyBytes) / (1024.0 * 1024.0));
			ImGui::Text("HLOD Proxy: %s", rc.HlodProxyUpToDate ? "Up to date" : "Needs Rebuild");
			if (!rc.WaitReason.empty()) ImGui::TextWrapped("Wait: %s", rc.WaitReason.c_str());
			if (!rc.FailureLog.empty()) ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "Error: %s", rc.FailureLog.c_str());
			if (!isPlayMode && ImGui::Button("Set Focus Here"))
			{
				m_AutoFollowCamera = false;
				m_Snapshot.FocusCell = { mc.X, mc.Z };
			}
		}
		ImGui::EndChild();

		// Bottom HLOD Build Queue
		ImGui::BeginChild("##WorldPartitionQueue", ImVec2(0.0f, 0.0f), true);
		ImGui::Text("HLOD Build Queue | Cells: %zu | Rebuilt: %u | Reused: %u | Excluded: %u",
			m_Manifest.Cells.size(), m_LastHlodReport.ClustersRebuilt, m_LastHlodReport.ClustersReused, m_LastHlodReport.ExcludedEntities);
		ImGui::BeginDisabled(isPlayMode || !scene);
		if (ImGui::Button("Validate Manifest"))
		{
			const auto v = m_Manifest.Validate();
			m_StatusMessage = v.Valid ? "WorldManifest valid." : ("Validation failed: " + v.Errors.front());
		}
		ImGui::SameLine();
		if (ImGui::Button("Build HLOD From Scene"))
		{
			std::vector<HlodSourceMeshEntry> entries;
			BatchHlodBuilder::CollectEntriesFromScene(*scene, entries);
			BatchHlodBuildOptions opts;
			opts.CellSize = m_Manifest.CellSize;
			opts.Incremental = true;
			const std::filesystem::path outDir = (!m_ProjectRoot.empty()
				? (m_ProjectRoot / "Assets" / "HLOD" / m_Manifest.WorldName)
				: (std::filesystem::temp_directory_path() / "TomCatHLOD" / m_Manifest.WorldName));
			m_LastHlodReport = BatchHlodBuilder::BuildAndExportProxies(
				entries, opts, outDir, m_HlodCache.empty() ? nullptr : &m_HlodCache);
			if (m_LastHlodReport.Succeeded)
			{
				for (const auto& cl : m_LastHlodReport.Clusters)
				{
					m_HlodCache[BatchHlodBuilder::MakeClusterKey(cl.CellX, cl.CellZ, cl.ClusterIndex)] = cl;
					AssetHandle proxyHandle(0);
					if (!m_ProjectRoot.empty() && !cl.ExportedObjPath.empty())
						proxyHandle = AssetManager::Get().ImportAsset(cl.ExportedObjPath);
					for (auto& cell : m_Manifest.Cells)
					{
						if (cell.X == cl.CellX && cell.Z == cl.CellZ)
						{
							cell.BakeDependencyHash = cl.InputHash;
							if (static_cast<uint64_t>(proxyHandle) != 0)
								cell.HlodProxyHandle = proxyHandle;
							break;
						}
					}
				}
				m_StatusMessage = "Built " + std::to_string(m_LastHlodReport.Clusters.size())
					+ " HLOD cluster(s) from " + std::to_string(entries.size()) + " scene mesh(es).";
			}
			else
			{
				m_StatusMessage = "HLOD build failed: " + m_LastHlodReport.Error;
			}
		}
		ImGui::EndDisabled();
		if (!m_StatusMessage.empty())
		{
			ImGui::SameLine();
			ImGui::TextDisabled("| %s", m_StatusMessage.c_str());
		}
		ImGui::EndChild();

		ImGui::End();
	}

} // namespace TomCat
