#include "EditorLayer.h"
#include "EditorStartupWindow.h"
#include "EditorPlayToolbar.h"
#include "SceneToolbarDrawing.h"
#include <ImGui/imgui.h>
#include <ImGui/imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef TC_PLATFORM_WINDOWS
	#include <Windows.h>
#endif

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include "TomCat/Module/ModuleSystem.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Renderer/Font.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"
#include "TomCat/Scene/Serialization/PrefabLink.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/SpriteAsset.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/Editor/EditorShortcutRouter.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PlatformUtils.h"
#include "TomCat/Utils/PathUtils.h"
#include "TomCat/Editor/ProjectManager.h"
#include "TomCat/Scripting/ManagedRuntimeFactory.h"
#include "TomCat/Scripting/ScriptDiagnosticSink.h"
#include "TomCat/Scripting/ScriptEngine.h"
#include "TomCat/Runtime/RuntimeUI.h"

#include "Player/PlayerBuilder.h"
#include "ImGuizmo.h"

#include "EditorLayerDetail.h"

namespace TomCat {

	using namespace EditorLayerDetail;

	void EditorLayer::LoadSceneToolbarLayout()
	{
		// Restore the in-code fallback before applying the packaged baseline and
		// the selected global/project override. This prevents one layout's values
		// from leaking into another layout that has no settings file yet.
		m_GizmoModeToolbarDocked = true;
		m_GizmoTransformToolbarDocked = false;
		m_GizmoModeToolbarFirst = true;
		m_GizmoModeToolbarOffset = { 16.0f, 10.0f };
		m_GizmoToolbarOffset = { 16.0f, 48.0f };

		auto loadFrom = [&](const std::filesystem::path& iniPath) -> bool
		{
			std::ifstream fin(iniPath);
			if (!fin)
				return false;

			bool inSection = false;
			bool foundSection = false;
			bool hasModeDocked = false;
			bool hasTransformDocked = false;
			bool hasModeFirst = false;
			bool hasModeX = false, hasModeY = false;
			bool hasTransformX = false, hasTransformY = false;
			std::string line;
			while (std::getline(fin, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (line == "[SceneToolbars]")
				{
					inSection = true;
					foundSection = true;
					continue;
				}
				if (!inSection)
					continue;
				if (!line.empty() && line.front() == '[')
					break;
				const std::string::size_type equals = line.find('=');
				if (equals == std::string::npos)
					continue;
				const std::string key = line.substr(0, equals);
				const std::string value = line.substr(equals + 1);
				auto readBool = [&value](bool& destination, bool& present)
				{
					if (value == "1" || value == "true" || value == "True")
					{
						destination = true;
						present = true;
					}
					else if (value == "0" || value == "false" || value == "False")
					{
						destination = false;
						present = true;
					}
				};
				auto readFloat = [&value](float& destination, bool& present)
				{
					try
					{
						destination = std::stof(value);
						present = true;
					}
					catch (const std::exception&)
					{
						// Ignore malformed values and retain the in-code default.
					}
				};

				if (key == "ModeToolbarDocked")
					readBool(m_GizmoModeToolbarDocked, hasModeDocked);
				else if (key == "TransformToolbarDocked")
					readBool(m_GizmoTransformToolbarDocked, hasTransformDocked);
				else if (key == "ModeToolbarFirst")
					readBool(m_GizmoModeToolbarFirst, hasModeFirst);
				else if (key == "ModeToolbarOffsetX")
					readFloat(m_GizmoModeToolbarOffset.x, hasModeX);
				else if (key == "ModeToolbarOffsetY")
					readFloat(m_GizmoModeToolbarOffset.y, hasModeY);
				else if (key == "TransformToolbarOffsetX")
					readFloat(m_GizmoToolbarOffset.x, hasTransformX);
				else if (key == "TransformToolbarOffsetY")
					readFloat(m_GizmoToolbarOffset.y, hasTransformY);
			}
			return foundSection;
		};

		// Custom sections are not consumed by ImGui itself. Apply the packaged
		// defaults first, then let the selected global/project section override them.
		loadFrom(GetDefaultEditorLayoutPath());
		loadFrom(GetEditorLayoutPath(m_CurrentProject));
	}

	bool EditorLayer::LoadSceneViewMode(bool& twoDMode) const
	{
		const std::filesystem::path iniPath = GetEditorLayoutPath(m_CurrentProject);
		std::ifstream fin(iniPath);
		if (!fin)
			return false;

		bool inSection = false;
		bool found = false;
		std::string line;
		while (std::getline(fin, line))
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (line == "[SceneView]")
			{
				inSection = true;
				continue;
			}
			if (!inSection)
				continue;
			if (!line.empty() && line.front() == '[')
				break;
			const std::string::size_type equals = line.find('=');
			if (equals == std::string::npos)
				continue;
			const std::string key = line.substr(0, equals);
			const std::string value = line.substr(equals + 1);
			if (key != "TwoDMode")
				continue;
			if (value == "1" || value == "true" || value == "True")
			{
				twoDMode = true;
				found = true;
			}
			else if (value == "0" || value == "false" || value == "False")
			{
				twoDMode = false;
				found = true;
			}
		}
		return found;
	}

	void EditorLayer::SaveSceneViewMode(bool twoDMode)
	{
		const std::filesystem::path iniPath = GetEditorLayoutPath(m_CurrentProject);
		if (!EnsureSettingsDirectory(iniPath))
			return;

		std::string ini;
		{
			std::error_code existsError;
			const bool exists = std::filesystem::exists(iniPath, existsError);
			if (existsError)
			{
				TC_Core_Error("Could not inspect Scene view settings '{0}': {1}",
					PathToUTF8(iniPath), existsError.message());
				return;
			}
			std::ifstream fin(iniPath, std::ios::binary);
			if (exists && !fin)
			{
				TC_Core_Error("Could not read Scene view settings '{0}'", PathToUTF8(iniPath));
				return;
			}
			if (fin)
			{
				std::stringstream contents;
				contents << fin.rdbuf();
				if (fin.bad())
				{
					TC_Core_Error("Failed while reading Scene view settings '{0}'",
						PathToUTF8(iniPath));
					return;
				}
				ini = contents.str();
			}
		}

		const std::string sectionName = "[SceneView]";
		const std::string::size_type sectionPos = FindIniSectionHeader(ini, sectionName);
		if (sectionPos != std::string::npos)
		{
			const std::string::size_type nextSection = ini.find("\n[", sectionPos + sectionName.size());
			ini.erase(sectionPos, nextSection == std::string::npos ? std::string::npos
				: nextSection - sectionPos);
		}
		if (!ini.empty() && ini.back() != '\n')
			ini.push_back('\n');
		ini += "\n" + sectionName + "\n";
		ini += std::string("TwoDMode=") + (twoDMode ? "1" : "0") + "\n";

		std::string writeError;
		if (!FileSystem::WriteFileAtomically(iniPath, ini, writeError))
			TC_Core_Error("Failed to save Scene view settings '{0}': {1}",
				PathToUTF8(iniPath), writeError);
	}

	void EditorLayer::SaveSceneToolbarLayout()
	{
		const std::filesystem::path iniPath = GetEditorLayoutPath(m_CurrentProject);
		if (!EnsureSettingsDirectory(iniPath))
			return;

		std::string ini;
		{
			std::error_code existsError;
			const bool exists = std::filesystem::exists(iniPath, existsError);
			if (existsError)
			{
				TC_Core_Error("Could not inspect Scene toolbar settings '{0}': {1}",
					PathToUTF8(iniPath), existsError.message());
				return;
			}

			std::ifstream fin(iniPath, std::ios::binary);
			if (exists && !fin)
			{
				TC_Core_Error("Could not read Scene toolbar settings '{0}'", PathToUTF8(iniPath));
				return;
			}
			if (fin)
			{
				std::stringstream contents;
				contents << fin.rdbuf();
				if (fin.bad())
				{
					TC_Core_Error("Failed while reading Scene toolbar settings '{0}'", PathToUTF8(iniPath));
					return;
				}
				ini = contents.str();
			}
		}

		std::ostringstream section;
		section << "\n[SceneToolbars]\n"
			<< "ModeToolbarDocked=" << (m_GizmoModeToolbarDocked ? 1 : 0) << "\n"
			<< "TransformToolbarDocked=" << (m_GizmoTransformToolbarDocked ? 1 : 0) << "\n"
			<< "ModeToolbarFirst=" << (m_GizmoModeToolbarFirst ? 1 : 0) << "\n"
			<< std::fixed << std::setprecision(3)
			<< "ModeToolbarOffsetX=" << m_GizmoModeToolbarOffset.x << "\n"
			<< "ModeToolbarOffsetY=" << m_GizmoModeToolbarOffset.y << "\n"
			<< "TransformToolbarOffsetX=" << m_GizmoToolbarOffset.x << "\n"
			<< "TransformToolbarOffsetY=" << m_GizmoToolbarOffset.y << "\n";

		const std::string sectionName = "[SceneToolbars]";
		const std::string::size_type sectionPos = FindIniSectionHeader(ini, sectionName);
		if (sectionPos != std::string::npos)
		{
			const std::string::size_type nextSection = ini.find("\n[", sectionPos + sectionName.size());
			ini.erase(sectionPos, nextSection == std::string::npos ? std::string::npos : nextSection - sectionPos);
		}
		if (!ini.empty() && ini.back() != '\n')
			ini.push_back('\n');
		ini += section.str();

		std::string writeError;
		if (!FileSystem::WriteFileAtomically(iniPath, ini, writeError))
			TC_Core_Error("Failed to save Scene toolbar layout '{0}': {1}", PathToUTF8(iniPath), writeError);
	}

	uint32_t EditorLayer::GetEditorPanelVisibilityMask() const
	{
		uint32_t mask = 0;
		auto add = [&mask](bool visible, uint32_t bit)
		{
			if (visible)
				mask |= 1u << bit;
		};
		add(m_ShowScenePanel, 0);
		add(m_ShowGamePanel, 1);
		add(m_ShowHierarchyPanel, 2);
		add(m_ShowInspectorPanel, 3);
		add(m_ShowProjectPanel, 4);
		add(m_ShowConsolePanel, 5);
		add(m_ShowBuildSettingsPanel, 6);
		add(m_ShowProjectSettingsPanel, 7);
		add(m_ShowAnimatorPanel, 8);
		add(m_ShowAnimationPanel, 9);
		add(m_ShowTilePalettePanel, 10);
		add(m_ShowProfilerPanel, 11);
		return mask;
	}

	void EditorLayer::LoadEditorPanelLayout()
	{
		m_ShowScenePanel = true;
		m_ShowGamePanel = true;
		m_ShowAnimatorPanel = false;
		m_ShowAnimationPanel = false;
		m_ShowTilePalettePanel = false;
		m_ShowHierarchyPanel = true;
		m_ShowInspectorPanel = true;
		m_ShowProjectPanel = true;
		m_ShowConsolePanel = false;
		m_ShowProfilerPanel = false;
		m_ShowBuildSettingsPanel = false;
		m_ShowProjectSettingsPanel = false;

		auto loadFrom = [&](const std::filesystem::path& iniPath)
		{
			std::ifstream input(iniPath);
			if (!input)
				return;

			bool inSection = false;
			std::string line;
			while (std::getline(input, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (line == "[EditorPanels]")
				{
					inSection = true;
					continue;
				}
				if (!inSection)
					continue;
				if (!line.empty() && line.front() == '[')
					break;

				const std::string::size_type equals = line.find('=');
				if (equals == std::string::npos)
					continue;
				const std::string key = line.substr(0, equals);
				const std::string value = line.substr(equals + 1);
				bool parsed = false;
				bool visible = false;
				if (value == "1" || value == "true" || value == "True")
				{
					parsed = true;
					visible = true;
				}
				else if (value == "0" || value == "false" || value == "False")
					parsed = true;
				if (!parsed)
					continue;

				if (key == "Scene") m_ShowScenePanel = visible;
				else if (key == "Game") m_ShowGamePanel = visible;
				else if (key == "Hierarchy") m_ShowHierarchyPanel = visible;
				else if (key == "Inspector") m_ShowInspectorPanel = visible;
				else if (key == "Project") m_ShowProjectPanel = visible;
				else if (key == "Console") m_ShowConsolePanel = visible;
				else if (key == "Profiler") m_ShowProfilerPanel = visible;
				else if (key == "BuildSettings") m_ShowBuildSettingsPanel = visible;
				else if (key == "ProjectSettings") m_ShowProjectSettingsPanel = visible;
				else if (key == "Animator") m_ShowAnimatorPanel = visible;
				else if (key == "Animation") m_ShowAnimationPanel = visible;
				else if (key == "TilePalette") m_ShowTilePalettePanel = visible;
			}
		};

		loadFrom(GetDefaultEditorLayoutPath());
		loadFrom(GetEditorLayoutPath(m_CurrentProject));
		m_LastSavedPanelVisibilityMask = GetEditorPanelVisibilityMask();
		m_PanelVisibilitySnapshotInitialized = true;
	}

	bool EditorLayer::SaveEditorPanelLayout()
	{
		const std::filesystem::path iniPath = GetEditorLayoutPath(m_CurrentProject);
		if (!EnsureSettingsDirectory(iniPath))
			return false;

		std::string ini;
		{
			std::error_code existsError;
			const bool exists = std::filesystem::exists(iniPath, existsError);
			if (existsError)
			{
				TC_Core_Error("Could not inspect Editor panel settings '{0}': {1}",
					PathToUTF8(iniPath), existsError.message());
				return false;
			}
			std::ifstream input(iniPath, std::ios::binary);
			if (exists && !input)
			{
				TC_Core_Error("Could not read Editor panel settings '{0}'", PathToUTF8(iniPath));
				return false;
			}
			if (input)
			{
				std::ostringstream contents;
				contents << input.rdbuf();
				if (input.bad())
				{
					TC_Core_Error("Failed while reading Editor panel settings '{0}'", PathToUTF8(iniPath));
					return false;
				}
				ini = contents.str();
			}
		}

		std::ostringstream section;
		section << "\n[EditorPanels]\n"
			<< "Scene=" << (m_ShowScenePanel ? 1 : 0) << "\n"
			<< "Game=" << (m_ShowGamePanel ? 1 : 0) << "\n"
			<< "Hierarchy=" << (m_ShowHierarchyPanel ? 1 : 0) << "\n"
			<< "Inspector=" << (m_ShowInspectorPanel ? 1 : 0) << "\n"
			<< "Project=" << (m_ShowProjectPanel ? 1 : 0) << "\n"
			<< "Console=" << (m_ShowConsolePanel ? 1 : 0) << "\n"
			<< "Profiler=" << (m_ShowProfilerPanel ? 1 : 0) << "\n"
			<< "BuildSettings=" << (m_ShowBuildSettingsPanel ? 1 : 0) << "\n"
			<< "ProjectSettings=" << (m_ShowProjectSettingsPanel ? 1 : 0) << "\n"
			<< "Animator=" << (m_ShowAnimatorPanel ? 1 : 0) << "\n"
			<< "Animation=" << (m_ShowAnimationPanel ? 1 : 0) << "\n"
			<< "TilePalette=" << (m_ShowTilePalettePanel ? 1 : 0) << "\n";

		const std::string sectionName = "[EditorPanels]";
		const std::string::size_type sectionPos = FindIniSectionHeader(ini, sectionName);
		if (sectionPos != std::string::npos)
		{
			const std::string::size_type nextSection = ini.find("\n[", sectionPos + sectionName.size());
			ini.erase(sectionPos,
				nextSection == std::string::npos ? std::string::npos : nextSection - sectionPos);
		}
		if (!ini.empty() && ini.back() != '\n')
			ini.push_back('\n');
		ini += section.str();

		std::string writeError;
		if (FileSystem::WriteFileAtomically(iniPath, ini, writeError))
			return true;
		TC_Core_Error("Failed to save Editor panel layout '{0}': {1}",
			PathToUTF8(iniPath), writeError);
		return false;
	}

	void EditorLayer::SaveEditorLayoutIfNeeded()
	{
		ImGuiIO& io = ImGui::GetIO();
		// Maximizing a dock tab is a temporary view transaction. Never let its
		// one-node dock tree replace the user's persisted workspace.
		if (m_PanelMaximized
			|| m_PendingPanelMaximizeAction != PanelMaximizeAction::None
			|| m_PendingRestoredTabOrder >= 0)
		{
			io.WantSaveIniSettings = false;
			return;
		}
		const uint32_t visibilityMask = GetEditorPanelVisibilityMask();
		const bool panelVisibilityChanged = !m_PanelVisibilitySnapshotInitialized
			|| visibilityMask != m_LastSavedPanelVisibilityMask;
		if (!io.WantSaveIniSettings && !panelVisibilityChanged)
			return;

		const bool imguiSaved = SaveImGuiSettingsPreservingCustomSections(
			GetEditorLayoutPath(m_CurrentProject));
		const bool panelsSaved = SaveEditorPanelLayout();
		if (!imguiSaved || !panelsSaved)
			return;

		io.WantSaveIniSettings = false;
		m_LastSavedPanelVisibilityMask = visibilityMask;
		m_PanelVisibilitySnapshotInitialized = true;
	}

	bool EditorLayer::ShouldRenderDockPanel(std::string_view windowName) const
	{
		return !m_PanelMaximized || m_MaximizedPanelWindow == windowName;
	}

	void EditorLayer::RestorePanelLayoutBeforePersistence()
	{
		// A requested maximize has not changed the dock tree yet, so cancelling it
		// is enough. An active maximize must restore the in-memory snapshot before
		// any explicit save, project switch, or shutdown path runs.
		m_PendingPanelMaximizeAction = PanelMaximizeAction::None;
		m_PendingMaximizedPanelWindow.clear();
		m_PendingPanelFocusAfterRestore.clear();
		if (!m_PanelMaximized)
			return;

		if (!m_DockLayoutBeforeMaximize.empty())
		{
			ImGui::LoadIniSettingsFromMemory(m_DockLayoutBeforeMaximize.data(),
				m_DockLayoutBeforeMaximize.size());
			// ImGui's serialized DockOrder can lag one frame behind the live tab
			// vector. Reapply the order captured from the actual visible tab bars so
			// a maximize round-trip cannot swap neighboring tabs.
			for (size_t index = 0; index < kMaximizableDockPanels.size(); ++index)
			{
				const int order = m_DockTabOrdersBeforeMaximize[index];
				if (order < 0)
					continue;
				ImGuiWindow* window = ImGui::FindWindowByName(
					kMaximizableDockPanels[index]);
				if (!window)
					continue;
				window->DockOrder = static_cast<short>(order);
				if (ImGuiWindowSettings* windowSettings =
					ImGui::FindWindowSettings(window->ID))
				{
					windowSettings->DockOrder = static_cast<short>(order);
				}
			}
		}
		m_DockTabOrdersBeforeMaximize.fill(-1);
		m_DockLayoutBeforeMaximize.clear();
		m_MaximizedPanelWindow.clear();
		m_PanelMaximized = false;
		ImGui::GetIO().WantSaveIniSettings = false;
	}

	void EditorLayer::ApplyPendingPanelMaximizeTransition(uint32_t dockspaceId,
		const ImVec2& dockspaceSize)
	{
		if (m_PendingPanelMaximizeAction == PanelMaximizeAction::None)
			return;

		if (m_PendingPanelMaximizeAction == PanelMaximizeAction::Restore)
		{
			// Loading the saved dock layout restores the tab group, but ImGui does
			// not preserve which tab was selected while that group was replaced by
			// the maximized node. Focus the panel that is leaving maximized mode so
			// its restored dock tab remains active (for example, Game stays on Game).
			const std::string restoredPanel = m_MaximizedPanelWindow;
			const std::string requestedPanel =
				std::exchange(m_PendingPanelFocusAfterRestore, {});
			int restoredTabOrder = -1;
			for (size_t index = 0; index < kMaximizableDockPanels.size(); ++index)
			{
				if (restoredPanel == kMaximizableDockPanels[index])
				{
					restoredTabOrder = m_DockTabOrdersBeforeMaximize[index];
					break;
				}
			}
			RestorePanelLayoutBeforePersistence();
			if (!restoredPanel.empty())
			{
				m_PendingPanelFocus = requestedPanel.empty()
					? restoredPanel : requestedPanel;
				m_PendingRestoredTabWindow = restoredPanel;
				m_PendingRestoredTabOrder = restoredTabOrder;
			}
			return;
		}

		const std::string target = m_PendingMaximizedPanelWindow;
		m_PendingPanelMaximizeAction = PanelMaximizeAction::None;
		m_PendingMaximizedPanelWindow.clear();
		if (target.empty() || m_PanelMaximized)
			return;

		m_DockTabOrdersBeforeMaximize.fill(-1);
		for (size_t index = 0; index < kMaximizableDockPanels.size(); ++index)
		{
			ImGuiWindow* window = ImGui::FindWindowByName(
				kMaximizableDockPanels[index]);
			if (!window || !window->DockNode || !window->DockNode->TabBar)
				continue;
			if (ImGuiTabItem* tab = ImGui::TabBarFindTabByID(
				window->DockNode->TabBar, window->TabId))
			{
				m_DockTabOrdersBeforeMaximize[index] =
					ImGui::TabBarGetTabOrder(window->DockNode->TabBar, tab);
			}
		}

		// Commit the ordinary layout first. If the process exits unexpectedly while
		// maximized, the next launch still opens the exact pre-maximize workspace.
		const bool imguiSaved = SaveImGuiSettingsPreservingCustomSections(
			GetEditorLayoutPath(m_CurrentProject));
		const bool panelsSaved = SaveEditorPanelLayout();
		if (imguiSaved && panelsSaved)
		{
			m_LastSavedPanelVisibilityMask = GetEditorPanelVisibilityMask();
			m_PanelVisibilitySnapshotInitialized = true;
		}

		size_t settingsSize = 0;
		const char* settings = ImGui::SaveIniSettingsToMemory(&settingsSize);
		if (!settings || settingsSize == 0)
			return;

		m_DockLayoutBeforeMaximize.assign(settings, settingsSize);
		m_MaximizedPanelWindow = target;
		m_PanelMaximized = true;

		const ImGuiDockNodeFlags maximizeFlags = ImGuiDockNodeFlags_DockSpace
			| ImGuiDockNodeFlags_NoSplit | ImGuiDockNodeFlags_NoResize;
		ImGui::DockBuilderRemoveNode(static_cast<ImGuiID>(dockspaceId));
		ImGui::DockBuilderAddNode(static_cast<ImGuiID>(dockspaceId), maximizeFlags);
		ImGui::DockBuilderSetNodeSize(static_cast<ImGuiID>(dockspaceId), dockspaceSize);
		ImGui::DockBuilderDockWindow(m_MaximizedPanelWindow.c_str(),
			static_cast<ImGuiID>(dockspaceId));
		ImGui::DockBuilderFinish(static_cast<ImGuiID>(dockspaceId));
		ImGui::GetIO().WantSaveIniSettings = false;
	}

	void EditorLayer::DetectPanelTabDoubleClick()
	{
		if (m_PendingPanelMaximizeAction != PanelMaximizeAction::None
			|| !ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			return;

		for (const char* panelName : kMaximizableDockPanels)
		{
			ImGuiWindow* window = ImGui::FindWindowByName(panelName);
			if (!window || !window->Active || !window->DockNode
				|| !window->DockNode->TabBar)
				continue;

			ImGuiDockNode* root = ImGui::DockNodeGetRootNode(window->DockNode);
			if (!root || root->ID != static_cast<ImGuiID>(m_EditorDockspaceId))
				continue;

			ImGuiTabItem* tab = ImGui::TabBarFindTabByID(
				window->DockNode->TabBar, window->TabId);
			if (!tab || !window->DockTabItemRect.Contains(ImGui::GetIO().MousePos))
				continue;

			if (m_PanelMaximized)
			{
				if (m_MaximizedPanelWindow == panelName)
					m_PendingPanelMaximizeAction = PanelMaximizeAction::Restore;
			}
			else
			{
				m_PendingMaximizedPanelWindow = panelName;
				m_PendingPanelMaximizeAction = PanelMaximizeAction::Maximize;
			}
			return;
		}
	}

    bool* EditorLayer::PanelVisibility(const std::string& name)
    {
        if (name == "Scene###Scene") return &m_ShowScenePanel;
        if (name == "Game") return &m_ShowGamePanel;
        if (name == "Hierarchy") return &m_ShowHierarchyPanel;
        if (name == "Inspector") return &m_ShowInspectorPanel;
        if (name == "Project") return &m_ShowProjectPanel;
        if (name == "Console") return &m_ShowConsolePanel;
        if (name == "Profiler") return &m_ShowProfilerPanel;
        if (name == "Animation") return &m_ShowAnimationPanel;
        if (name == "Animator") return &m_ShowAnimatorPanel;
        if (name == "Tile Palette") return &m_ShowTilePalettePanel;
        return nullptr;
    }

    void EditorLayer::ApplyPendingTabActions()
    {
        if (!m_PendingTabClose.empty())
        {
            if (bool* visible = PanelVisibility(m_PendingTabClose)) *visible = false;
            if (m_PendingTabClose == "Profiler") FrameProfiler::Get().SetRecording(false);
            m_PendingPanelFocus.clear();
            m_PendingRestoredTabWindow.clear();
            m_PendingRestoredTabOrder=-1;
            m_PendingTabClose.clear();
        }
        if (!m_PendingTabAdd.empty())
        {
            // Add to the clicked group, including when restoring from maximized view.
            ImGuiID dockID = m_TabContextDockID;
            auto* targetNode=ImGui::DockBuilderGetNode(dockID);
            if (!targetNode || !targetNode->IsLeafNode())
                if (auto* settings = ImGui::FindWindowSettings(ImHashStr(m_TabContextPanel.c_str())))
                    if (settings->DockId) dockID = settings->DockId;
            if (auto* node = ImGui::DockBuilderGetNode(dockID))
            {
                if (node->IsLeafNode())
                {
                    ImGui::DockBuilderDockWindow(m_PendingTabAdd.c_str(), dockID);
                    ImGui::DockBuilderFinish(m_EditorDockspaceId);
                }
            }
            if (bool* visible = PanelVisibility(m_PendingTabAdd)) *visible = true;
            m_PendingPanelFocus = std::exchange(m_PendingTabAdd, {});
        }
    }

    void EditorLayer::UI_PanelTabContextMenu()
    {
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)
            && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
        {
            ImGuiWindow* hovered = ImGui::GetCurrentContext()->HoveredWindow;
            for (const char* name : kMaximizableDockPanels)
            {
                ImGuiWindow* window = ImGui::FindWindowByName(name);
                if (!window || !window->Active || !window->DockNode || !window->DockNode->TabBar) continue;
                ImGuiDockNode* node = window->DockNode;
                if (hovered != node->HostWindow && hovered != window) continue;
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                const bool tab = window->DockTabItemRect.Contains(mouse);
                const bool emptyBar = node->SelectedTabId == window->TabId && node->TabBar->BarRect.Contains(mouse);
                if (!tab && !emptyBar) continue;
                // Resolve a tab first when the pointer is over a neighboring inactive tab.
                const char* target = name;
                for (const char* candidate : kMaximizableDockPanels)
                    if (auto* other = ImGui::FindWindowByName(candidate))
                        if (other->Active && other->DockNode == node && other->DockTabItemRect.Contains(mouse)) target = candidate;
                m_TabContextPanel = target;
                m_TabContextDockID = node->ID;
                ImGui::OpenPopup("Panel Tab Menu");
                break;
            }
        }
        PrepareEditorPopup("Panel Tab Menu", 260);
        if (ImGui::BeginPopup("Panel Tab Menu"))
        {
            if (m_TabContextPanel == "Scene###Scene" || m_TabContextPanel == "Game")
            {
                if (ImGui::BeginMenu("Overlay Menu"))
                {
                    if (m_TabContextPanel == "Game") {
                        if (ImGui::MenuItem("Rendering Statistics", nullptr, &m_GameViewStatsVisible)) m_GameViewDirty = true;
                    }
                    else ImGui::TextDisabled("Use the Scene toolbar to select tools.");
                    ImGui::EndMenu();
                }
            }
            if (ImGui::MenuItem(m_PanelMaximized ? "Restore" : "Maximize"))
            {
                m_PendingMaximizedPanelWindow = m_TabContextPanel;
                m_PendingPanelMaximizeAction = m_PanelMaximized ? PanelMaximizeAction::Restore : PanelMaximizeAction::Maximize;
            }
            if (ImGui::MenuItem("Close Tab"))
            {
                m_PendingTabClose = m_TabContextPanel;
                if (m_PanelMaximized) m_PendingPanelMaximizeAction = PanelMaximizeAction::Restore;
            }
            ImGui::Separator();
            if (ImGui::BeginMenu("Add Tab"))
            {
                for (const char* name : kMaximizableDockPanels)
                {
                    const char* label = std::string_view(name) == "Scene###Scene" ? "Scene" : name;
                    const EditorIcon icon=std::string_view(name)=="Scene###Scene" ? EditorIcon::SceneView
                        : std::string_view(name)=="Game" ? EditorIcon::GameView
                        : std::string_view(name)=="Hierarchy" ? EditorIcon::Hierarchy
                        : std::string_view(name)=="Inspector" ? EditorIcon::Inspector
                        : std::string_view(name)=="Project" ? EditorIcon::ProjectBrowser : EditorIcon::Count;
                    if (EditorIconMenuItem(label,icon))
                    {
                        m_PendingTabAdd = name;
                        if (m_PanelMaximized) m_PendingPanelMaximizeAction = PanelMaximizeAction::Restore;
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::EndPopup();
        }
    }

	void EditorLayer::FocusEditorPanel(const char* panelName, bool& panelVisible)
	{
		panelVisible = true;
		const std::string_view name = panelName ? panelName : "";
		const bool targetsMaximizedPanel = name == m_MaximizedPanelWindow
			|| (name == "Scene" && m_MaximizedPanelWindow == "Scene###Scene");
		if (m_PanelMaximized && !targetsMaximizedPanel)
		{
			m_PendingPanelFocusAfterRestore = std::string(name);
			m_PendingPanelMaximizeAction = PanelMaximizeAction::Restore;
		}
		else
		{
			m_PendingPanelFocus = std::string(name);
		}
		if (name == "Build Settings") m_EditorPanelCycleIndex = 0;
		else if (name == "Game") m_EditorPanelCycleIndex = 1;
		else if (name == "Hierarchy") m_EditorPanelCycleIndex = 2;
		else if (name == "Inspector") m_EditorPanelCycleIndex = 3;
		else if (name == "Project") m_EditorPanelCycleIndex = 4;
		else if (name == "Scene") m_EditorPanelCycleIndex = 5;
		else if (name == "Console") m_EditorPanelCycleIndex = 6;
		else if (name == "Animator") m_EditorPanelCycleIndex = 7;
		else if (name == "Animation") m_EditorPanelCycleIndex = 8;
		else if (name == "Tile Palette") m_EditorPanelCycleIndex = 9;
	}

	void EditorLayer::CycleEditorPanel(int direction)
	{
		constexpr int panelCount = 10;
		if (direction == 0)
			return;

		auto isPanelOpen = [this](int index)
		{
			switch (index)
			{
				case 0: return m_ShowBuildSettingsPanel;
				case 1: return m_ShowGamePanel;
				case 2: return m_ShowHierarchyPanel;
				case 3: return m_ShowInspectorPanel;
				case 4: return m_ShowProjectPanel;
				case 5: return m_ShowScenePanel;
				case 6: return m_ShowConsolePanel;
				case 7: return m_ShowAnimatorPanel;
				case 8: return m_ShowAnimationPanel;
				case 9: return m_ShowTilePalettePanel;
				default: return false;
			}
		};

		for (int step = 1; step <= panelCount; ++step)
		{
			const int delta = direction > 0 ? step : -step;
			const int candidate = (m_EditorPanelCycleIndex + delta +
				panelCount * 2) % panelCount;
			if (!isPanelOpen(candidate))
				continue;

			m_EditorPanelCycleIndex = candidate;
			switch (candidate)
			{
				case 0:
					FocusEditorPanel("Build Settings", m_ShowBuildSettingsPanel);
					m_FocusBuildSettingsPanel = true;
					break;
				case 1: FocusEditorPanel("Game", m_ShowGamePanel); break;
				case 2: FocusEditorPanel("Hierarchy", m_ShowHierarchyPanel); break;
				case 3: FocusEditorPanel("Inspector", m_ShowInspectorPanel); break;
				case 4: FocusEditorPanel("Project", m_ShowProjectPanel); break;
				case 5: FocusEditorPanel("Scene", m_ShowScenePanel); break;
				case 6: FocusEditorPanel("Console", m_ShowConsolePanel); break;
				case 7: FocusEditorPanel("Animator", m_ShowAnimatorPanel); break;
				case 8: FocusEditorPanel("Animation", m_ShowAnimationPanel); break;
				case 9: FocusEditorPanel("Tile Palette", m_ShowTilePalettePanel); break;
			}
			return;
		}
	}

}
