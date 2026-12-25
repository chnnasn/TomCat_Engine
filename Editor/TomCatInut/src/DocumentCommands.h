#pragma once
#include <ImGui/imgui_internal.h>

namespace TomCat::DocumentCommands
{
	// Register the owning root only while its draft is visible. Detached
	// windows get key events via ImGui, even without a native editor event.
	inline constexpr ImGuiID Owner = 0xAB4E2081u;
	inline bool OwnsFocus(bool save)
	{
		auto* nav = GImGui->NavWindow;
		if (!nav) return false;
		auto* root = nav->RootWindow;
		return root->StateStorage.GetInt(Owner + int(save),-2) == root->LastFrameActive;
	}

	enum class Action { Save, Undo, Redo };
	inline bool Button(const char* label, Action action=Action::Save)
	{
		auto* root = ImGui::GetCurrentWindow()->RootWindow;
		const bool save=action==Action::Save;
		root->StateStorage.SetInt(Owner + int(save),root->LastFrameActive);
		if (ImGui::Button(label)) return true;
		const auto& io = ImGui::GetIO();
		if (!io.KeyCtrl || io.KeyAlt || io.KeySuper ||
			(GImGui->LastItemData.InFlags & ImGuiItemFlags_Disabled) ||
			!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) ||
			ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return false;
		if (save) return !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_S,false);
		if (io.WantTextInput || ImGui::IsAnyItemActive()) return false;
		if (action==Action::Undo) return !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z,false);
		if (action==Action::Redo) return io.KeyShift ? ImGui::IsKeyPressed(ImGuiKey_Z,false) : ImGui::IsKeyPressed(ImGuiKey_Y,false);
		return false;
	}
	inline bool HistoryButton(const char* label, bool redo)
	{
		return Button(label,redo ? Action::Redo : Action::Undo);
	}
}
