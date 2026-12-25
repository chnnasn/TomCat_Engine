#pragma once

#include "TomCat/Editor/AssetReferenceIndex.h"

#include <imgui.h>
#include <functional>
#include <string>

namespace TomCat {

	struct ReferenceViewerCallbacks
	{
		std::function<void(AssetHandle)> RevealAsset;
		std::function<void(UUID)> SelectEntity;
		std::function<void(const char*)> CommitSceneChange;
	};

	// Dual-column Asset Reference Viewer (E3) + current-scene bounded quick replace (E5).
	class ReferenceViewerPanel final
	{
	public:
		void InspectAsset(AssetHandle handle)
		{
			m_TargetAsset = handle;
			m_ReplacePopupOpen = false;
			m_ReplaceFeedback.clear();
		}

		[[nodiscard]] AssetHandle GetTargetAsset() const { return m_TargetAsset; }

		void OnImGuiRender(
			bool* open,
			AssetReferenceIndex& index,
			AssetManager& assetManager,
			Scene* activeScene,
			bool sceneWritable,
			uint64_t activeSceneRevision,
			const ReferenceViewerCallbacks& callbacks)
		{
			if (open && !*open)
				return;

			if (!ImGui::Begin("Reference Viewer", open))
			{
				ImGui::End();
				return;
			}

			if (static_cast<uint64_t>(m_TargetAsset) == 0)
			{
				ImGui::TextDisabled("Right-click an asset in Project -> Find References, or drop an asset here.");
				AcceptAssetDrop();
				ImGui::End();
				return;
			}

			const AssetReferenceQueryResult& result = index.Query(
				m_TargetAsset, assetManager, activeScene, activeSceneRevision);

			// Header toolbar
			ImGui::Text("Target: %s (%s)",
				result.TargetPath.empty() ? "<Unknown>" : result.TargetPath.generic_string().c_str(),
				AssetTypeToString(result.TargetType));
			ImGui::SameLine();
			if (ImGui::SmallButton("Refresh"))
				index.Invalidate(m_TargetAsset);
			ImGui::SameLine();
			if (ImGui::SmallButton("Copy Path") && !result.TargetPath.empty())
				ImGui::SetClipboardText(result.TargetPath.generic_string().c_str());

			const bool canReplaceInScene = activeScene != nullptr && sceneWritable &&
				(result.TargetType == AssetType::Material || result.TargetType == AssetType::Texture2D);
			ImGui::SameLine();
			if (!canReplaceInScene)
				ImGui::BeginDisabled();
			if (ImGui::SmallButton("Replace in Current Scene..."))
			{
				m_ReplaceTargetAsset = AssetHandle(0);
				m_ReplacePreview = PreviewSceneAssetReplacement(
					*activeScene, m_TargetAsset, AssetHandle(0), result.TargetType);
				m_ReplaceFeedback.clear();
				m_ReplacePopupOpen = true;
			}
			if (!canReplaceInScene)
			{
				ImGui::EndDisabled();
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("Current-scene quick replace supports writable Material / Texture2D in v1.2.");
			}

			AcceptAssetDrop();

			if (!result.DependenciesVerified)
				ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.35f, 1.0f),
					"Note: Background dependency verification is still pending; results may be partial.");

			ImGui::Separator();

			// Dual-column layout: Left = Used By, Right = Depends On
			if (ImGui::BeginTable("##RefViewerCols", 2,
				ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchSame))
			{
				ImGui::TableSetupColumn("Used By (Referenced By)");
				ImGui::TableSetupColumn("Depends On (References)");
				ImGui::TableHeadersRow();
				ImGui::TableNextRow();

				ImGui::TableSetColumnIndex(0);
				if (ImGui::BeginChild("##UsedByList", ImVec2(0.0f, -24.0f), false))
				{
					if (result.UsedBy.empty())
					{
						ImGui::TextDisabled("No static references found.");
						ImGui::TextWrapped("Static scan does not detect dynamic string-path loads; do not assume safe to delete.");
					}
					for (size_t i = 0; i < result.UsedBy.size(); ++i)
					{
						const auto& edge = result.UsedBy[i];
						ImGui::PushID(static_cast<int>(i));
						const std::string title = edge.IsActiveSceneDraft
							? ("[Draft] " + edge.EntityPath)
							: edge.FilePath.generic_string();
						if (ImGui::Selectable(title.c_str(), false))
						{
							if (edge.IsActiveSceneDraft && static_cast<uint64_t>(edge.EntityId) != 0 && callbacks.SelectEntity)
								callbacks.SelectEntity(edge.EntityId);
							else if (static_cast<uint64_t>(edge.Asset) != 0 && callbacks.RevealAsset)
								callbacks.RevealAsset(edge.Asset);
						}
						if (!edge.PropertyPath.empty())
							ImGui::TextDisabled("    %s", edge.PropertyPath.c_str());
						ImGui::PopID();
					}
				}
				ImGui::EndChild();

				ImGui::TableSetColumnIndex(1);
				if (ImGui::BeginChild("##DependsOnList", ImVec2(0.0f, -24.0f), false))
				{
					if (result.DependsOn.empty())
						ImGui::TextDisabled("No recorded asset dependencies.");
					for (size_t i = 0; i < result.DependsOn.size(); ++i)
					{
						const auto& edge = result.DependsOn[i];
						ImGui::PushID(static_cast<int>(i));
						if (edge.IsMissing)
							ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.42f, 0.38f, 1.0f));
						const std::string title = edge.FilePath.generic_string() + " [" + AssetTypeToString(edge.Type) + "]";
						if (ImGui::Selectable(title.c_str(), false) && !edge.IsMissing &&
							static_cast<uint64_t>(edge.Asset) != 0 && callbacks.RevealAsset)
						{
							callbacks.RevealAsset(edge.Asset);
						}
						if (edge.IsMissing)
							ImGui::PopStyleColor();
						if (!edge.PropertyPath.empty())
							ImGui::TextDisabled("    %s", edge.PropertyPath.c_str());
						ImGui::PopID();
					}
				}
				ImGui::EndChild();

				ImGui::EndTable();
			}

			DrawCurrentSceneReplaceModal(assetManager, activeScene, index, callbacks);
			ImGui::End();
		}

	private:
		void AcceptAssetDrop()
		{
			if (ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(AssetDragDropPayloadID))
				{
					if (payload->DataSize == sizeof(uint64_t))
					{
						uint64_t raw = 0;
						std::memcpy(&raw, payload->Data, sizeof(raw));
						if (raw != 0)
							InspectAsset(AssetHandle(raw));
					}
				}
				ImGui::EndDragDropTarget();
			}
		}

		void DrawCurrentSceneReplaceModal(
			AssetManager& assetManager,
			Scene* activeScene,
			AssetReferenceIndex& index,
			const ReferenceViewerCallbacks& callbacks)
		{
			if (m_ReplacePopupOpen)
			{
				ImGui::OpenPopup("Replace Asset in Current Scene###ReplaceSceneAssetModal");
				m_ReplacePopupOpen = false;
			}

			if (!ImGui::BeginPopupModal("Replace Asset in Current Scene###ReplaceSceneAssetModal",
				nullptr, ImGuiWindowFlags_AlwaysAutoResize))
				return;

			ImGui::Text("Replacement (%s):", AssetTypeToString(m_ReplacePreview.AssetKind));
			const AssetMetadata* targetMeta = assetManager.GetRegistry().GetMetadata(m_ReplaceTargetAsset);
			const std::string previewLabel = targetMeta
				? targetMeta->FilePath.generic_string()
				: "<Select replacement asset>";
			if (ImGui::BeginCombo("##ReplacementAssetPicker", previewLabel.c_str()))
			{
				for (const auto& [handle, meta] : assetManager.GetRegistry().GetAssets())
				{
					if (meta.IsMissing || meta.Type != m_ReplacePreview.AssetKind || handle == m_TargetAsset)
						continue;
					const bool selected = (handle == m_ReplaceTargetAsset);
					if (ImGui::Selectable(meta.FilePath.generic_string().c_str(), selected))
					{
						m_ReplaceTargetAsset = handle;
						m_ReplacePreview.TargetHandle = handle;
					}
				}
				ImGui::EndCombo();
			}

			ImGui::Separator();
			ImGui::Text("Affected properties in active scene (%zu):", m_ReplacePreview.Candidates.size());
			if (ImGui::BeginChild("##ReplaceCandidates", ImVec2(480.0f, 180.0f), true))
			{
				if (m_ReplacePreview.Candidates.empty())
					ImGui::TextDisabled("No matching editable properties in current scene.");
				for (size_t i = 0; i < m_ReplacePreview.Candidates.size(); ++i)
				{
					auto& c = m_ReplacePreview.Candidates[i];
					ImGui::PushID(static_cast<int>(i));
					std::string label = c.EntityPath + "  (" + c.ComponentName + "." + c.PropertyName + ")";
					ImGui::Checkbox(label.c_str(), &c.Selected);
					ImGui::PopID();
				}
			}
			ImGui::EndChild();

			if (!m_ReplaceFeedback.empty())
				ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "%s", m_ReplaceFeedback.c_str());

			const bool canApply = activeScene != nullptr &&
				static_cast<uint64_t>(m_ReplaceTargetAsset) != 0 &&
				!m_ReplacePreview.Candidates.empty();
			if (!canApply)
				ImGui::BeginDisabled();
			if (ImGui::Button("Apply"))
			{
				m_ReplacePreview.TargetHandle = m_ReplaceTargetAsset;
				size_t replaced = 0;
				std::string err;
				if (ApplySceneAssetReplacement(*activeScene, m_ReplacePreview, replaced, err))
				{
					if (replaced > 0 && callbacks.CommitSceneChange)
						callbacks.CommitSceneChange("Replace Asset in Scene");
					index.Invalidate(m_TargetAsset);
					index.Invalidate(m_ReplaceTargetAsset);
					ImGui::CloseCurrentPopup();
				}
				else
				{
					m_ReplaceFeedback = err;
				}
			}
			if (!canApply)
				ImGui::EndDisabled();
			ImGui::SameLine();
			if (ImGui::Button("Cancel"))
				ImGui::CloseCurrentPopup();

			ImGui::EndPopup();
		}

		AssetHandle m_TargetAsset{ 0 };
		AssetHandle m_ReplaceTargetAsset{ 0 };
		SceneAssetReplacementPreview m_ReplacePreview;
		bool m_ReplacePopupOpen = false;
		std::string m_ReplaceFeedback;
	};

}
