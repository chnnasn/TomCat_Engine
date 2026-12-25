#pragma once

#include "TomCat/Editor/EditorCommandPalette.h"

#include <imgui.h>
#include <array>
#include <functional>
#include <string>
#include <vector>

namespace TomCat {

	struct CommandPaletteCallbacks
	{
		std::function<void(UUID)> SelectAndFrameEntity;
		std::function<void(AssetHandle)> RevealAsset;
		std::function<void(const std::string&)> OnError;
	};

	// Compact modal UI for E1 Global Search & Command Palette (Ctrl+K).
	class CommandPalettePanel final
	{
	public:
		void Open()
		{
			m_OpenRequested = true;
			m_FocusInput = true;
			m_SelectedIndex = 0;
			m_StatusMessage.clear();
		}

		void Close()
		{
			m_IsOpen = false;
			m_OpenRequested = false;
		}

		[[nodiscard]] bool IsOpen() const { return m_IsOpen; }

		void OnImGuiRender(
			EditorCommandPalette& palette,
			const CommandPaletteQueryContext& context,
			const CommandPaletteCallbacks& callbacks)
		{
			if (m_OpenRequested)
			{
				ImGui::OpenPopup("Command Palette###EditorCommandPalette");
				m_OpenRequested = false;
				m_IsOpen = true;
			}

			const ImGuiViewport* vp = ImGui::GetMainViewport();
			if (vp)
			{
				const float width = std::min(680.0f, std::max(420.0f, vp->WorkSize.x * 0.45f));
				ImGui::SetNextWindowPos(
					ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.16f),
					ImGuiCond_Appearing, ImVec2(0.5f, 0.0f));
				ImGui::SetNextWindowSize(ImVec2(width, 0.0f), ImGuiCond_Appearing);
			}

			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 3.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.0f);
			bool open = true;
			const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
				| ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
			if (!ImGui::BeginPopupModal("Command Palette###EditorCommandPalette", &open, flags))
			{
				m_IsOpen = false;
				ImGui::PopStyleVar(2);
				return;
			}
			m_IsOpen = true;

			if (m_FocusInput)
			{
				ImGui::SetKeyboardFocusHere();
				m_FocusInput = false;
			}

			ImGui::SetNextItemWidth(-1.0f);
			const bool changed = ImGui::InputTextWithHint(
				"##CommandPaletteQuery",
				"Search assets, entities, commands (>cmd, t:Camera, tag:Player, missing:)...",
				m_Query.data(), m_Query.size());
			if (changed)
			{
				m_SelectedIndex = 0;
				m_StatusMessage.clear();
			}

			const std::vector<CommandPaletteResult> results = palette.Query(m_Query.data(), context, 50);
			if (m_SelectedIndex >= static_cast<int>(results.size()))
				m_SelectedIndex = results.empty() ? 0 : static_cast<int>(results.size()) - 1;

			if (ImGui::IsKeyPressed(ImGuiKey_Escape))
			{
				ImGui::CloseCurrentPopup();
				m_IsOpen = false;
			}
			else if (!results.empty())
			{
				if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
					m_SelectedIndex = (m_SelectedIndex + 1) % static_cast<int>(results.size());
				if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
					m_SelectedIndex = (m_SelectedIndex - 1 + static_cast<int>(results.size())) % static_cast<int>(results.size());
			}

			auto activate = [&](const CommandPaletteResult& item)
			{
				if (!item.Executable)
				{
					m_StatusMessage = item.DisabledReason.empty()
						? "Item unavailable in current context." : item.DisabledReason;
					return;
				}
				switch (item.Kind)
				{
					case CommandPaletteItemKind::Command:
					case CommandPaletteItemKind::Window:
					{
						std::string err;
						if (palette.ExecuteCommand(item.Id, err))
						{
							ImGui::CloseCurrentPopup();
							m_IsOpen = false;
						}
						else
						{
							m_StatusMessage = err;
							if (callbacks.OnError)
								callbacks.OnError(err);
						}
						break;
					}
					case CommandPaletteItemKind::Entity:
					case CommandPaletteItemKind::MissingReference:
						palette.RecordRecent(item.Id);
						if (static_cast<uint64_t>(item.EntityId) != 0 && callbacks.SelectAndFrameEntity)
							callbacks.SelectAndFrameEntity(item.EntityId);
						else if (static_cast<uint64_t>(item.Asset) != 0 && callbacks.RevealAsset)
							callbacks.RevealAsset(item.Asset);
						ImGui::CloseCurrentPopup();
						m_IsOpen = false;
						break;
					case CommandPaletteItemKind::Asset:
						palette.RecordRecent(item.Id);
						if (callbacks.RevealAsset)
							callbacks.RevealAsset(item.Asset);
						ImGui::CloseCurrentPopup();
						m_IsOpen = false;
						break;
				}
			};

			// Only trigger Enter when IME is not actively composing a candidate
			const bool enterPressed = (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))
				&& !results.empty();
			if (enterPressed)
				activate(results[static_cast<size_t>(m_SelectedIndex)]);

			if (!m_StatusMessage.empty())
				ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "%s", m_StatusMessage.c_str());

			ImGui::Separator();
			const float listHeight = std::min(360.0f, std::max(120.0f, static_cast<float>(results.size()) * 28.0f + 16.0f));
			if (ImGui::BeginChild("##CommandPaletteResults", ImVec2(0.0f, listHeight), false))
			{
				if (results.empty())
				{
					ImGui::TextDisabled("No matching items.");
				}
				for (int i = 0; i < static_cast<int>(results.size()); ++i)
				{
					const auto& item = results[static_cast<size_t>(i)];
					const bool selected = (i == m_SelectedIndex);
					ImGui::PushID(i);
					if (!item.Executable)
						ImGui::BeginDisabled();

					const char* badge = "[Cmd]";
					switch (item.Kind)
					{
						case CommandPaletteItemKind::Asset: badge = "[Asset]"; break;
						case CommandPaletteItemKind::Entity: badge = "[Entity]"; break;
						case CommandPaletteItemKind::Window: badge = "[Window]"; break;
						case CommandPaletteItemKind::MissingReference: badge = "[Missing]"; break;
						default: break;
					}
					std::string label = std::string(badge) + " " + item.Title;
					if (!item.Subtitle.empty())
						label += "   - " + item.Subtitle;
					if (!item.ShortcutHint.empty())
						label += "  [" + item.ShortcutHint + "]";

					if (ImGui::Selectable(label.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns))
					{
						m_SelectedIndex = i;
						activate(item);
					}
					// Allow dragging type-matched asset results into reference fields
					if (item.Kind == CommandPaletteItemKind::Asset && static_cast<uint64_t>(item.Asset) != 0 &&
						ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
					{
						const uint64_t rawHandle = static_cast<uint64_t>(item.Asset);
						ImGui::SetDragDropPayload(AssetDragDropPayloadID, &rawHandle, sizeof(rawHandle));
						ImGui::TextUnformatted(item.Title.c_str());
						ImGui::EndDragDropSource();
					}
					if (!item.Executable)
					{
						ImGui::EndDisabled();
						if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !item.DisabledReason.empty())
							ImGui::SetTooltip("%s", item.DisabledReason.c_str());
					}
					ImGui::PopID();
				}
			}
			ImGui::EndChild();

			ImGui::EndPopup();
			ImGui::PopStyleVar(2);
		}

	private:
		std::array<char, 256> m_Query{};
		int m_SelectedIndex = 0;
		bool m_OpenRequested = false;
		bool m_FocusInput = false;
		bool m_IsOpen = false;
		std::string m_StatusMessage;
	};

}
