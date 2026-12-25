#include "panels/InputActionsPanel.h"
#include "../DocumentCommands.h"
#include "TomCat/Editor/EditorControls.h"

#include "TomCat/Core/Input.h"
#include "TomCat/Core/KeyCodes.h"

#include <imgui.h>

#include <algorithm>
#include <cstring>

namespace TomCat {

	InputActionsPanel::InputActionsPanel()
	{
		m_DefaultAsset = InputActionAsset::CreateDefault();
		m_Asset = m_DefaultAsset;
	}

	void InputActionsPanel::SetProjectRoot(const std::filesystem::path& projectRoot)
	{
		if (m_ProjectRoot == projectRoot)
			return;
		m_ProjectRoot = projectRoot;
		m_AssetPath = projectRoot.empty() ? std::filesystem::path{} : (projectRoot / "Assets" / "InputActions.tcinput");
		m_OverridePath = projectRoot.empty() ? std::filesystem::path{} : (projectRoot / "ProjectSettings" / "InputOverrides.yaml");
		m_Loaded = false;
	}

	void InputActionsPanel::EnsureLoaded()
	{
		if (m_Loaded)
			return;
		m_Loaded = true;
		m_DefaultAsset = InputActionAsset::CreateDefault();
		if (!m_AssetPath.empty() && std::filesystem::exists(m_AssetPath))
		{
			std::string err;
			if (m_Asset.LoadFromFile(m_AssetPath, &err))
			{
				m_DefaultAsset = m_Asset;
				m_StatusMessage = "Loaded " + m_AssetPath.filename().string();
				m_StatusIsError = false;
			}
			else
			{
				m_Asset = m_DefaultAsset;
				m_StatusMessage = "Load failed: " + err;
				m_StatusIsError = true;
			}
		}
		else
		{
			m_Asset = m_DefaultAsset;
		}
		if (!m_OverridePath.empty() && std::filesystem::exists(m_OverridePath))
		{
			std::string err;
			if (m_Overrides.LoadFromFile(m_OverridePath, &err))
				m_Asset = m_DefaultAsset.ApplyOverrides(m_Overrides);
		}
	}

	bool InputActionsPanel::SaveAsset()
	{
		if (m_AssetPath.empty())
		{
			m_StatusMessage = "Open a project before saving InputActions.tcinput.";
			m_StatusIsError = true;
			return false;
		}
		std::string err;
		if (m_Asset.SaveToFile(m_AssetPath, &err))
		{
			m_DefaultAsset = m_Asset;
			m_StatusMessage = "Saved " + m_AssetPath.filename().string();
			m_StatusIsError = false;
			return true;
		}
		m_StatusMessage = "Save failed: " + err;
		m_StatusIsError = true;
		return false;
	}

	bool InputActionsPanel::SaveOverrides()
	{
		if (m_OverridePath.empty())
			return false;
		m_Overrides.Overrides.clear();
		for (const auto& m : m_Asset.Maps)
		{
			for (const auto& a : m.Actions)
			{
				for (const auto& b : a.Bindings)
				{
					const InputBindingDef* def = m_DefaultAsset.FindBindingById(b.Id);
					if (!def || !def->ControlsEqual(b))
						m_Overrides.Overrides.push_back({ b.DeviceScheme, b.Id, b });
				}
			}
		}
		std::string err;
		if (!m_Overrides.SaveToFile(m_OverridePath, &err))
		{
			m_StatusMessage = "Override save failed: " + err;
			m_StatusIsError = true;
			return false;
		}
		m_StatusMessage = "Saved " + std::to_string(m_Overrides.Overrides.size()) + " player override(s).";
		m_StatusIsError = false;
		return true;
	}

	void InputActionsPanel::OnImGuiRender(bool* open, double currentTime)
	{
		if (!open || !*open)
			return;

		EnsureLoaded();

		const auto& snapshot = Input::GetFrameSnapshot();
		const auto pad0 = Input::GetGamepadSnapshot(0);
		m_DeviceTracker.Update(snapshot, pad0, currentTime);

		if (m_RebindSession.GetState() == RebindSessionState::WaitingForRelease
			|| m_RebindSession.GetState() == RebindSessionState::Listening)
		{
			const RebindSessionState state = m_RebindSession.Tick(snapshot, pad0, m_Asset, currentTime);
			if (state == RebindSessionState::Applied)
			{
				m_RebindSession.ResolveReplace(m_Asset);
				SaveOverrides();
			}
			else if (state == RebindSessionState::TimedOut)
			{
				m_StatusMessage = "Rebind timed out; original binding preserved.";
				m_StatusIsError = true;
			}
			else if (state == RebindSessionState::Canceled)
			{
				m_StatusMessage = "Rebind canceled.";
				m_StatusIsError = false;
			}
		}

		ImGui::SetNextWindowSize(ImVec2(860.0f, 520.0f), ImGuiCond_FirstUseEver);
		if (!ImGui::Begin("Input Actions", open))
		{
			ImGui::End();
			return;
		}

		// Toolbar
		if (DocumentCommands::Button("Save Asset"))
			SaveAsset();
		ImGui::SameLine();
		if (ImGui::Button("Save Overrides"))
			SaveOverrides();
		ImGui::SameLine();
		if (ImGui::Button("Reset All Defaults"))
		{
			m_Asset = m_DefaultAsset;
			m_Overrides.Overrides.clear();
			m_StatusMessage = "Restored all bindings to asset defaults.";
			m_StatusIsError = false;
		}
		ImGui::SameLine();
		ImGui::TextDisabled("Active Device: %s", InputDeviceSchemeToString(m_DeviceTracker.GetActiveScheme()));
		if (!m_StatusMessage.empty())
		{
			ImGui::SameLine();
			if (m_StatusIsError)
				ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "| %s", m_StatusMessage.c_str());
			else
				ImGui::TextDisabled("| %s", m_StatusMessage.c_str());
		}
		ImGui::Separator();

		const float totalWidth = ImGui::GetContentRegionAvail().x;
		const float leftW = std::max(160.0f, totalWidth * 0.22f);
		const float rightW = std::max(210.0f, totalWidth * 0.28f);
		const float midW = std::max(240.0f, totalWidth - leftW - rightW - 16.0f);

		// Left Pane: Action Maps
		ImGui::BeginChild("##InputMapsPane", ImVec2(leftW, 0.0f), true);
		ImGui::TextUnformatted("Action Maps");
		ImGui::SameLine();
		if (ImGui::SmallButton("+ Map"))
		{
			InputActionMapDef m;
			m.Name = "Map" + std::to_string(m_Asset.Maps.size() + 1);
			m.Context = "Gameplay";
			m_Asset.Maps.push_back(std::move(m));
			m_SelectedMapIndex = static_cast<int>(m_Asset.Maps.size()) - 1;
			m_SelectedActionIndex = 0;
		}
		ImGui::Separator();
		for (int i = 0; i < static_cast<int>(m_Asset.Maps.size()); ++i)
		{
			const auto& m = m_Asset.Maps[static_cast<size_t>(i)];
			std::string label = m.Name + " [" + m.Context + "]##map" + std::to_string(i);
			if (ImGui::Selectable(label.c_str(), m_SelectedMapIndex == i))
			{
				m_SelectedMapIndex = i;
				m_SelectedActionIndex = 0;
			}
		}
		ImGui::EndChild();

		ImGui::SameLine();

		// Middle Pane: Actions & Bindings
		ImGui::BeginChild("##InputActionsPane", ImVec2(midW, 0.0f), true);
		if (m_SelectedMapIndex >= 0 && m_SelectedMapIndex < static_cast<int>(m_Asset.Maps.size()))
		{
			auto& map = m_Asset.Maps[static_cast<size_t>(m_SelectedMapIndex)];
			char mapNameBuf[128]{};
			std::strncpy(mapNameBuf, map.Name.c_str(), sizeof(mapNameBuf) - 1);
			if (EditorUI::InputText("Map Name", mapNameBuf, sizeof(mapNameBuf)))
				map.Name = mapNameBuf;

			char ctxBuf[64]{};
			std::strncpy(ctxBuf, map.Context.c_str(), sizeof(ctxBuf) - 1);
			if (EditorUI::InputText("Context", ctxBuf, sizeof(ctxBuf)))
				map.Context = ctxBuf;

			EditorUI::InputInt("Priority", &map.Priority);
			EditorUI::Checkbox("Consumes Input", &map.ConsumesInput);

			ImGui::Separator();
			ImGui::TextUnformatted("Actions");
			ImGui::SameLine();
			if (ImGui::SmallButton("+ Action"))
			{
				InputActionDef a;
				a.Name = "Action" + std::to_string(map.Actions.size() + 1);
				InputBindingDef b;
				b.Kind = InputBindingKind::Key;
				b.Code = static_cast<uint32_t>(Key::Space);
				a.Bindings.push_back(b);
				map.Actions.push_back(std::move(a));
				m_SelectedActionIndex = static_cast<int>(map.Actions.size()) - 1;
			}

			for (int ai = 0; ai < static_cast<int>(map.Actions.size()); ++ai)
			{
				auto& action = map.Actions[static_cast<size_t>(ai)];
				ImGui::PushID(ai);
				const bool openNode = ImGui::TreeNodeEx(action.Name.c_str(),
					ImGuiTreeNodeFlags_DefaultOpen | (m_SelectedActionIndex == ai ? ImGuiTreeNodeFlags_Selected : 0));
				if (ImGui::IsItemClicked())
					m_SelectedActionIndex = ai;

				if (openNode)
				{
					char actBuf[128]{};
					std::strncpy(actBuf, action.Name.c_str(), sizeof(actBuf) - 1);
					if (ImGui::InputText("Name", actBuf, sizeof(actBuf)))
						action.Name = actBuf;

					const char* typeNames[] = { "Button", "Axis1D", "Axis2D" };
					int typeIdx = static_cast<int>(action.Type);
					if (ImGui::Combo("Type", &typeIdx, typeNames, 3))
						action.Type = static_cast<InputActionValueType>(typeIdx);

					const char* arbNames[] = { "MaxMagnitude", "MostRecentActive" };
					int arbIdx = static_cast<int>(action.Arbitration);
					if (ImGui::Combo("Arbitration", &arbIdx, arbNames, 2))
						action.Arbitration = static_cast<InputDeviceArbitration>(arbIdx);

					for (int bi = 0; bi < static_cast<int>(action.Bindings.size()); ++bi)
					{
						auto& b = action.Bindings[static_cast<size_t>(bi)];
						ImGui::PushID(bi);
						const std::string label = FormatInputBindingLabel(b);
						ImGui::BulletText("%s (%s)", label.c_str(), InputInteractionKindToString(b.Interaction));
						ImGui::SameLine();
						if (ImGui::SmallButton("Rebind"))
							m_RebindSession.Begin(b.Id, map.Context, b, currentTime, 8.0);
						ImGui::SameLine();
						if (ImGui::SmallButton("Reset"))
						{
							if (m_Asset.ResetBindingFromDefault(m_DefaultAsset, b.Id))
								m_StatusMessage = "Reset binding to default.";
						}
						const char* interactionNames[] = { "Press", "Tap", "Hold", "DoubleTap" };
						int interIdx = static_cast<int>(b.Interaction);
						if (ImGui::Combo("Interaction", &interIdx, interactionNames, 4))
							b.Interaction = static_cast<InputInteractionKind>(interIdx);
						ImGui::PopID();
					}
					if (ImGui::SmallButton("+ Add Binding"))
					{
						InputBindingDef nb;
						nb.Kind = InputBindingKind::Key;
						nb.Code = static_cast<uint32_t>(Key::F);
						action.Bindings.push_back(nb);
					}
					ImGui::TreePop();
				}
				ImGui::PopID();
			}
		}
		ImGui::EndChild();

		ImGui::SameLine();

		// Right Pane: Device Monitor & Interactive Rebind State
		ImGui::BeginChild("##InputMonitorPane", ImVec2(0.0f, 0.0f), true);
		ImGui::TextUnformatted("Device Monitor & Rebind");
		ImGui::Separator();
		ImGui::Text("Active Scheme: %s", InputDeviceSchemeToString(m_DeviceTracker.GetActiveScheme()));
		ImGui::Text("Gamepad 0: %s", pad0.Connected ? (pad0.Name.empty() ? "Connected" : pad0.Name.c_str()) : "Disconnected");
		ImGui::Text("Active Touches: %zu", snapshot.ActiveTouches.size());

		ImGui::Separator();
		const RebindSessionState rs = m_RebindSession.GetState();
		if (rs == RebindSessionState::WaitingForRelease)
		{
			ImGui::TextColored(ImVec4(0.95f, 0.8f, 0.25f, 1.0f), "Release current key/button...");
			if (ImGui::Button("Cancel Rebind"))
				m_RebindSession.Cancel();
		}
		else if (rs == RebindSessionState::Listening)
		{
			ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.95f, 1.0f), "Press new key, mouse, or gamepad button (Esc cancels)...");
			if (ImGui::Button("Cancel Rebind"))
				m_RebindSession.Cancel();
		}
		else if (rs == RebindSessionState::ConflictPending)
		{
			ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.25f, 1.0f), "Same-context binding conflict!");
			for (const auto& c : m_RebindSession.GetConflicts())
				ImGui::BulletText("%s / %s", c.MapName.c_str(), c.ActionName.c_str());
			if (ImGui::Button("Swap Bindings"))
			{
				m_RebindSession.ResolveSwap(m_Asset);
				SaveOverrides();
			}
			ImGui::SameLine();
			if (ImGui::Button("Replace Anyway"))
			{
				m_RebindSession.ResolveReplace(m_Asset);
				SaveOverrides();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel"))
				m_RebindSession.Cancel();
		}
		else
		{
			ImGui::TextDisabled("Click 'Rebind' on any binding slot to capture input.");
		}
		ImGui::EndChild();

		ImGui::End();
	}

} // namespace TomCat
