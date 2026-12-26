#include "EditorLayer.h"
#include "TomCat/Gameplay/PhysicsRecorder.h"
#include "TomCat/Scripting/ActionBridge.h"
#include "EditorTileGrid.h"
#include "TomCat/Lighting/LightmapBaker.h"
#include "TomCat/Scene/SceneOpenWorld.h"
#include "EditorStartupWindow.h"
#include "EditorPlayToolbar.h"
#include "SceneToolbarDrawing.h"
#include "InspectorControls.h"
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

	void EditorLayer::UI_MainMenuBar()
	{
        const auto& colors = ImGui::GetStyle().Colors;
        const ImVec4 menuText = colors[ImGuiCol_Text];
        const ImVec4 menuTextDisabled = colors[ImGuiCol_TextDisabled];
        const ImVec4 menuSurface = colors[ImGuiCol_PopupBg];
        const ImVec4 menuSelected = colors[ImGuiCol_Header];
        const ImVec4 menuHover = colors[ImGuiCol_HeaderHovered];
        const ImVec4 menuActive = colors[ImGuiCol_HeaderActive];
        const ImVec4 menuLine = colors[ImGuiCol_Border];
		ImGui::PushStyleColor(ImGuiCol_Text, menuText);
		ImGui::PushStyleColor(ImGuiCol_TextDisabled, menuTextDisabled);
		ImGui::PushStyleColor(ImGuiCol_PopupBg, menuSurface);
		ImGui::PushStyleColor(ImGuiCol_Header, menuSelected);
		ImGui::PushStyleColor(ImGuiCol_HeaderHovered, menuHover);
		ImGui::PushStyleColor(ImGuiCol_HeaderActive, menuActive);
		ImGui::PushStyleColor(ImGuiCol_Separator, menuLine);
		ImGui::PushStyleColor(ImGuiCol_Border, menuLine);
		ImGui::PushStyleColor(ImGuiCol_CheckMark, menuText);
		ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, ImGui::GetStyle().PopupRounding);
		ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);

		if (ImGui::BeginMenuBar())
		{
			if (ImGui::BeginMenu("File"))
			{
				if (ImGui::MenuItem("Open Project..."))
					OpenProject();
				if (ImGui::MenuItem("Save Project"))
					SaveProject();
				if (ImGui::MenuItem("Build Settings..."))
				{
					m_ShowBuildSettingsPanel = true;
					m_FocusBuildSettingsPanel = true;
					m_EditorPanelCycleIndex = 0;
				}
				ImGui::Separator();
				if (ImGui::MenuItem("New Scene", "Ctrl+N"))
					NewScene();
				if (ImGui::MenuItem("Open Scene...", "Ctrl+O"))
					OpenScene();
				if (ImGui::MenuItem("Save Scene", "Ctrl+S"))
					SaveScene();
				if (ImGui::MenuItem("Save Scene As...", "Ctrl+Shift+S"))
					SaveSceneAs();
				ImGui::Separator();
				if (ImGui::MenuItem("Exit"))
					RequestExit();
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Edit"))
			{
				const bool editMode = m_SceneState == SceneState::Edit;
				if (ImGui::MenuItem("Undo", "Ctrl+Z", false,
					editMode && m_SceneHistory.CanUndo()))
					UndoScene();
				if (ImGui::MenuItem("Redo", "Ctrl+Y", false,
					editMode && m_SceneHistory.CanRedo()))
					RedoScene();
				ImGui::Separator();
				if (ImGui::MenuItem("Command Palette...", "Ctrl+K"))
					m_CommandPalettePanel.Open();
				ImGui::Separator();
				if (ImGui::MenuItem("Project Settings..."))
					OpenProjectSettingsPanel();
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Assets", m_CurrentProject != nullptr))
			{
				m_ContentBrowserPanel.DrawAssetsMenu();
				ImGui::Separator();
				if (ImGui::MenuItem("Compile C# Scripts", nullptr, false,
					!IsSceneRunning() && !m_ScriptCompiler.IsCompileInProgress()))
				{
					m_ShowConsolePanel = true;
					m_PendingPanelFocus = "Console";
					m_ScriptCompileDebounceRemaining = 0.65f;
					m_ScriptCompiler.StartCompile(true);
				}
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("GameObject", m_ActiveScene != nullptr))
			{
				if (m_SceneHierarchyPanel.DrawGameObjectMenu())
					FocusEditorPanel("Hierarchy", m_ShowHierarchyPanel);
				ImGui::Separator();
				const bool editSelection = m_SceneState == SceneState::Edit
					&& !m_SceneHierarchyPanel.GetEffectiveSelectionUUIDs().empty();
				if (ImGui::MenuItem("Align & Distribute..."))
					FocusEditorPanel("Alignment & Distribution", m_ShowAlignmentToolsPanel);
				if (ImGui::MenuItem("Export Selection as Prefab Copy...", nullptr, false, editSelection && m_CurrentProject != nullptr))
					ExportSelectionAsPrefabCopy();
				if (ImGui::MenuItem("Play Selection Isolated", "F6", false, editSelection))
					OnScenePlayIsolated();
				if (ImGui::MenuItem("Drop to Ground", "End", false, editSelection))
					DropSelectionToGround();
				if (ImGui::MenuItem("Toggle Hide", "H", false, editSelection))
					ToggleHideSelection();
				if (ImGui::MenuItem("Toggle Isolate", "/", false, m_SceneState == SceneState::Edit))
					ToggleIsolateSelection();
				if (ImGui::MenuItem("Unhide All", "Shift+H", false, m_SceneState == SceneState::Edit))
					UnhideAllEditorEntities();
				if (ImGui::MenuItem("Align Camera to View", "Ctrl+Shift+F", false, editSelection))
					AlignSelectedCameraToView();
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Component"))
			{
				const bool canAddComponent = m_SceneState == SceneState::Edit
					&& m_SceneHierarchyPanel.CanAddComponentToSelection();
				if (ImGui::MenuItem("Add Component...", nullptr, false,
					canAddComponent))
				{
					m_SceneHierarchyPanel.RequestAddComponentPopup();
					FocusEditorPanel("Inspector", m_ShowInspectorPanel);
				}
				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Window"))
			{
				if (ImGui::BeginMenu("Animation"))
				{
					if (ImGui::MenuItem("Animation"))
						FocusEditorPanel("Animation", m_ShowAnimationPanel);
					if (ImGui::MenuItem("Humanoid Avatar / IK")) FocusEditorPanel("Humanoid Avatar", m_ShowHumanoidAvatarPanel);
					if (ImGui::MenuItem("Montage")) FocusEditorPanel("Montage",m_ShowMontagePanel);
					if (ImGui::MenuItem("Timeline")) FocusEditorPanel("Timeline",m_ShowTimelinePanel);
					if (ImGui::MenuItem("Animator"))
						FocusEditorPanel("Animator", m_ShowAnimatorPanel);
					ImGui::EndMenu();
				}
				if (ImGui::BeginMenu("2D"))
				{
					const bool canOpenAtlas = m_ContentBrowserPanel.CanOpenSpriteAtlasTools();
					if (ImGui::MenuItem("Sprite Atlas Tools", nullptr, false, canOpenAtlas))
					{
						m_ContentBrowserPanel.OpenSpriteAtlasToolsForSelection();
						FocusEditorPanel("Project", m_ShowProjectPanel);
					}
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)
						&& !canOpenAtlas)
						ImGui::SetTooltip("Select a texture in Project first.");
					if (ImGui::MenuItem("Tile Palette"))
						FocusEditorPanel("Tile Palette", m_ShowTilePalettePanel);
					ImGui::EndMenu();
				}
				ImGui::Separator();
				if (ImGui::BeginMenu("Panels"))
				{
					const bool hasFloatingPanel = m_ShowBuildSettingsPanel || m_ShowProjectSettingsPanel ||
						(m_ShowAnimationPanel && !m_SceneHierarchyPanel.IsAnimationDocked()) ||
						(m_ShowAnimatorPanel && !m_SceneHierarchyPanel.IsAnimatorGraphDocked()) ||
						(m_ShowTilePalettePanel && !m_SceneHierarchyPanel.IsTilePaletteDocked()) ||
						(m_ShowScenePanel && !m_ScenePanelDocked) ||
						(m_ShowGamePanel && !m_GamePanelDocked) ||
						(m_ShowHierarchyPanel && !m_SceneHierarchyPanel.IsHierarchyDocked()) ||
						(m_ShowInspectorPanel && !m_SceneHierarchyPanel.IsInspectorDocked()) ||
						(m_ShowProjectPanel && !m_ContentBrowserPanel.IsDocked()) ||
						(m_ShowConsolePanel && !m_ConsolePanel.IsDocked());
					if (ImGui::MenuItem("Close all floating panels...", nullptr, false,
						hasFloatingPanel))
					{
						m_ShowBuildSettingsPanel = false;
						m_ShowProjectSettingsPanel = false;
						if (!m_SceneHierarchyPanel.IsAnimationDocked()) m_ShowAnimationPanel = false;
						if (!m_SceneHierarchyPanel.IsAnimatorGraphDocked()) m_ShowAnimatorPanel = false;
						if (!m_SceneHierarchyPanel.IsTilePaletteDocked()) m_ShowTilePalettePanel = false;
						if (!m_ScenePanelDocked) m_ShowScenePanel = false;
						if (!m_GamePanelDocked) m_ShowGamePanel = false;
						if (!m_SceneHierarchyPanel.IsHierarchyDocked()) m_ShowHierarchyPanel = false;
						if (!m_SceneHierarchyPanel.IsInspectorDocked()) m_ShowInspectorPanel = false;
						if (!m_ContentBrowserPanel.IsDocked()) m_ShowProjectPanel = false;
						if (!m_ConsolePanel.IsDocked()) m_ShowConsolePanel = false;
					}
					ImGui::Separator();
					if (ImGui::MenuItem("1 Animation"))
						FocusEditorPanel("Animation", m_ShowAnimationPanel);
					if (ImGui::MenuItem("2 Animator"))
						FocusEditorPanel("Animator", m_ShowAnimatorPanel);
					if (ImGui::MenuItem("3 Tile Palette"))
						FocusEditorPanel("Tile Palette", m_ShowTilePalettePanel);
					if (ImGui::MenuItem("4 Build Settings"))
					{
						m_ShowBuildSettingsPanel = true;
						m_FocusBuildSettingsPanel = true;
						m_EditorPanelCycleIndex = 0;
					}
					if (ImGui::MenuItem("5 Console"))
						FocusEditorPanel("Console", m_ShowConsolePanel);
					if (ImGui::MenuItem("Profiler"))
						FocusEditorPanel("Profiler", m_ShowProfilerPanel);
					if (ImGui::MenuItem("6 Game"))
						FocusEditorPanel("Game", m_ShowGamePanel);
					if (ImGui::MenuItem("7 Hierarchy"))
						FocusEditorPanel("Hierarchy", m_ShowHierarchyPanel);
					if (ImGui::MenuItem("8 Inspector"))
						FocusEditorPanel("Inspector", m_ShowInspectorPanel);
					if (ImGui::MenuItem("9 Project"))
						FocusEditorPanel("Project", m_ShowProjectPanel);
					if (ImGui::MenuItem("10 Scene"))
						FocusEditorPanel("Scene", m_ShowScenePanel);
					ImGui::EndMenu();
				}
				ImGui::Separator();
				if (ImGui::MenuItem("Next Window", "Ctrl+Tab"))
					CycleEditorPanel(1);
				if (ImGui::MenuItem("Previous Window", "Ctrl+Shift+Tab"))
					CycleEditorPanel(-1);
				ImGui::Separator();
                ImGui::MenuItem("Asset Inspector",nullptr,&m_ShowAssetInspector);
                ImGui::MenuItem("Asset Editor", nullptr, &m_ShowAssetEditorPanel);
                ImGui::MenuItem("Reference Viewer", nullptr, &m_ShowReferenceViewerPanel);
                ImGui::MenuItem("Alignment & Distribution", nullptr, &m_ShowAlignmentToolsPanel);
                ImGui::MenuItem("Runtime Scenes", nullptr, &m_ShowRuntimeScenes);
                ImGui::MenuItem("Lighting & GI", nullptr, &m_ShowLightingPanel);
                ImGui::MenuItem("Input Actions", nullptr, &m_ShowInputActionsPanel);
                ImGui::MenuItem("VFX Graph",nullptr,&m_GameplayTools.ShowGraph);
                ImGui::MenuItem("PCG Placement",nullptr,&m_GameplayTools.ShowPlacement);
                ImGui::MenuItem("Input Debugger", nullptr, &m_ShowInputDebugger);
                ImGui::MenuItem("Physics Capture", nullptr, &m_ShowPhysicsCapture);
                ImGui::MenuItem("Foliage", nullptr, &m_ShowFoliagePanel);
                ImGui::MenuItem("World Partition", nullptr, &m_ShowWorldPartitionPanel);
                ImGui::MenuItem("Shader Graph", nullptr, &m_ShowShaderGraphPanel);
                ImGui::MenuItem("Humanoid Avatar", nullptr, &m_ShowHumanoidAvatarPanel);
                ImGui::MenuItem("Voxel & Tile Terrain",nullptr,&m_TerrainPanel.Visible,m_CurrentProject!=nullptr);
                ImGui::MenuItem("Editor Preferences", nullptr, &m_ShowEditorPreferences);
                if (ImGui::BeginMenu("Layouts"))
				{
					if (ImGui::MenuItem("Default / Reset Layout")) m_LayoutRequest = 1;
                    if (ImGui::MenuItem("Animation")) m_LayoutRequest = 2;
                    if (ImGui::MenuItem("Debugging")) m_LayoutRequest = 3;
					ImGui::EndMenu();
				}
				ImGui::Separator();

				ImGui::EndMenu();
			}

			if (ImGui::BeginMenu("Modules"))
			{
				const auto loadedModules =
					ModuleSystem::Get().GetLoadedModules();
				if (loadedModules.empty())
					ImGui::MenuItem("No modules loaded", nullptr, false, false);
				for (const auto& module : loadedModules)
				{
					std::string label = module.DisplayName + " (" + module.Version + ")";
					if (module.ReloadCount > 0)
						label += " [r" + std::to_string(module.ReloadCount) + "]";
					ImGui::MenuItem(label.c_str(), nullptr, false, false);
				}
				if (!loadedModules.empty())
				{
					ImGui::Separator();
					if (ImGui::MenuItem("Reload Modified Modules"))
					{
						std::vector<std::string> reloaded;
						std::string reloadErr;
						const bool ok = ModuleSystem::Get().ReloadModifiedModules(reloaded, reloadErr);
						if (!reloaded.empty())
						{
							m_ConsolePanel.Push(ConsoleMessageSeverity::Info,
								"Hot-reloaded " + std::to_string(reloaded.size()) + " modified module(s)", "Modules");
						}
						else if (ok)
						{
							m_ConsolePanel.Push(ConsoleMessageSeverity::Info, "No modified modules detected", "Modules");
						}
						if (!ok)
						{
							m_ConsolePanel.Push(ConsoleMessageSeverity::Error, reloadErr, "Modules");
							m_ShowConsolePanel = true;
						}
					}
					if (ImGui::BeginMenu("Reload Module"))
					{
						for (const auto& module : loadedModules)
						{
							if (ImGui::MenuItem(module.Name.c_str()))
							{
								std::string reloadErr;
								if (ModuleSystem::Get().ReloadModule(module.Name, reloadErr))
									m_ConsolePanel.Push(ConsoleMessageSeverity::Info, "Hot-reloaded module: " + module.Name, "Modules");
								else
								{
									m_ConsolePanel.Push(ConsoleMessageSeverity::Error, reloadErr, "Modules");
									m_ShowConsolePanel = true;
								}
							}
						}
						ImGui::EndMenu();
					}
				}
				for (const auto& panel:ModuleSystem::Get().GetPanels()) {
                    bool open=m_OpenModulePanels.contains(panel.Id);
                    if(ImGui::MenuItem((panel.Title+"##"+panel.Id).c_str(),nullptr,&open)) {
                        if(open) m_OpenModulePanels.insert(panel.Id);
                        else m_OpenModulePanels.erase(panel.Id);
                    }
                }
                const auto commands = ModuleSystem::Get().GetEditorCommands();
				if (!commands.empty())
					ImGui::Separator();
				for (const auto& command : commands)
				{
					if (ImGui::MenuItem(command.Label.c_str()))
					{
						try
						{
							command.Callback();
						}
						catch (const std::exception& error)
						{
							m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
								std::string("Module command failed: ") + error.what(),
								command.ModuleName);
							m_ShowConsolePanel = true;
						}
					}
				}
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu("Help"))
			{
				ImGui::MenuItem("TomCat Editor", nullptr, false, false);
				ImGui::EndMenu();
			}

			ImGui::EndMenuBar();
		}

		ImGui::PopStyleVar(2);
		ImGui::PopStyleColor(9);
	}

	void EditorLayer::OnImGuiRender()
	{
        m_SceneViewVisible = m_GameViewVisible = false;
		TC_PROFILE_FUNCTION();
		UpdateWindowTitle();

		static bool dockspaceOpen = true;
		static bool opt_fullscreen_persistant = true;
		bool opt_fullscreen = opt_fullscreen_persistant;
		static ImGuiDockNodeFlags dockspace_flags = ImGuiDockNodeFlags_None;

		ImGuiWindowFlags window_flags = ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoDocking;
		if (opt_fullscreen)
		{
			ImGuiViewport* viewport = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(viewport->Pos);
			ImGui::SetNextWindowSize(viewport->Size);
			ImGui::SetNextWindowViewport(viewport->ID);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
			window_flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
			window_flags |= ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
		}

		if (dockspace_flags & ImGuiDockNodeFlags_PassthruCentralNode)
			window_flags |= ImGuiWindowFlags_NoBackground;

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImGui::GetStyleColorVec4(ImGuiCol_TitleBg));
		BeginEditorWindow("DockSpace Demo", &dockspaceOpen, window_flags);
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();

		if (opt_fullscreen)
			ImGui::PopStyleVar(2);

		UI_MainMenuBar();

		const float toolbarHeight = std::round(ImGui::GetFontSize()*1.75f);
		// Unity keeps the global playbar one step darker than docked panels.
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyle().Colors[ImGuiCol_TitleBg]);
		ImGui::BeginChild("ToolbarRegion", ImVec2(0, toolbarHeight), false,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		UI_Toolbar();
		ImGui::EndChild();
		ImGui::PopStyleColor();

		ImGui::Separator();

		ImGui::BeginChild("DockSpaceRegion", ImVec2(0, 0), false,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

		ImGuiIO& io = ImGui::GetIO();
		ImGuiStyle& style = ImGui::GetStyle();
		const float previousMinimumWidth = style.WindowMinSize.x;
		const ImVec2 dockspaceSize = ImGui::GetContentRegionAvail();
		const float dockspaceWidth = dockspaceSize.x;
		// Docked panels share ImGui's splitter minimum. Keep it compact in a
		// small editor window and let it grow to a comfortable desktop width.
		style.WindowMinSize.x = std::clamp(
			dockspaceWidth * kDockedPanelMinimumWidthRatio,
			kDockedPanelCompactMinimumWidth,
			kDockedPanelExpandedMinimumWidth);

		if (io.ConfigFlags & ImGuiConfigFlags_DockingEnable)
		{
			ImGuiID dockspace_id = ImGui::GetID("MyDockSpace");
            m_EditorDockspaceId = dockspace_id;
            if (m_LayoutRequest || !ImGui::DockBuilderGetNode(dockspace_id))
            {
                const int layout = m_LayoutRequest;
                m_PanelMaximized = false;
                ImGui::DockBuilderRemoveNode(dockspace_id);
                ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
                ImGui::DockBuilderSetNodeSize(dockspace_id, dockspaceSize);
                ImGuiID center = dockspace_id, left, right, bottom;
                const float inspectorWidth=std::clamp(dockspaceSize.x*0.27f,340.0f,480.0f);
                const float hierarchyWidth=std::clamp(dockspaceSize.x*0.18f,240.0f,340.0f);
                ImGui::DockBuilderSplitNode(center,ImGuiDir_Right,std::min(0.36f,inspectorWidth/dockspaceSize.x),&right,&center);
                ImGui::DockBuilderSplitNode(center,ImGuiDir_Down,layout==3?0.46f:layout==2?0.36f:0.28f,&bottom,&center);
                ImGui::DockBuilderSplitNode(center,ImGuiDir_Left,std::min(0.34f,hierarchyWidth/std::max(1.0f,dockspaceSize.x-inspectorWidth)),&left,&center);
                ImGui::DockBuilderDockWindow("Hierarchy", left);
                ImGui::DockBuilderDockWindow("Inspector", right);
                ImGui::DockBuilderDockWindow("Scene###Scene", center);
                ImGui::DockBuilderDockWindow("Game", center);
                ImGui::DockBuilderDockWindow("Animator", center);
                ImGui::DockBuilderDockWindow("Asset Editor###Asset Editor", center);
                ImGui::DockBuilderDockWindow("Asset Inspector", right);
                ImGui::DockBuilderDockWindow("Humanoid Avatar", right);
                ImGui::DockBuilderDockWindow("Montage", bottom);
                ImGui::DockBuilderDockWindow("Timeline", bottom);
                for (const char* name : { "Project", "Console", "Animation", "Tile Palette", "Profiler" })
                    ImGui::DockBuilderDockWindow(name, bottom);
                ImGui::DockBuilderFinish(dockspace_id);
                m_ShowScenePanel = m_ShowGamePanel = m_ShowHierarchyPanel = m_ShowInspectorPanel = m_ShowProjectPanel = true;
                m_ShowAnimationPanel = m_ShowAnimatorPanel = layout == 2;
                if (layout == 2)
                    m_ShowMontagePanel = m_ShowTimelinePanel = m_ShowHumanoidAvatarPanel = true;
                m_ShowConsolePanel = m_ShowProfilerPanel = layout == 3;
                m_LayoutRequest = 0;
                m_PendingPanelFocus = layout==2 ? "Animator" : "Scene###Scene";
            }
			ApplyPendingPanelMaximizeTransition(dockspace_id, dockspaceSize);
            ApplyPendingTabActions();
			ImGuiDockNodeFlags activeDockspaceFlags = dockspace_flags;
			if (m_PanelMaximized)
				activeDockspaceFlags |= ImGuiDockNodeFlags_NoSplit
					| ImGuiDockNodeFlags_NoResize;
			ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f),
				activeDockspaceFlags);
		}

		style.WindowMinSize.x = previousMinimumWidth;

		ImGui::EndChild();

		if(m_CurrentProject && m_ActiveScene)
            m_TerrainPanel.Draw(m_CurrentProject->GetAssetPath(),m_SceneState==SceneState::Edit,
                *m_ActiveScene,m_SceneHierarchyPanel.GetSelectedEntity(),m_EditorCamera,[&](Entity terrain){
                    m_SceneHierarchyPanel.SetSelectedEntity(terrain);
                    CommitImmediateSceneTransaction("Create Voxel Terrain");
                    m_ShowScenePanel=true;
                });
        else m_TerrainPanel.Voxel.Suspend();
        if(!m_ShowScenePanel) m_TerrainPanel.Voxel.Canvas(m_Viewport,false);
        if(!m_OpenModulePanels.empty()) for(const auto& panel:ModuleSystem::Get().GetPanels()) {
            if(!m_OpenModulePanels.contains(panel.Id)) continue;
            bool open=true;
            if(ImGui::Begin((panel.Title+"###Module."+panel.Id).c_str(),&open)) {
                TomCatModule::EditorPanelFrame frame;
                auto selected=m_SceneHierarchyPanel.GetSelectedEntity();
                if(selected) frame.Selection=uint64_t(selected.GetUUID());
                frame.LoadedScenes=m_RuntimeSceneManager.GetLoadedSceneHandles().size();
                const auto& stats=AssetManager::Get().GetStreamStats();
                frame.Queued=stats.Queued; frame.Running=stats.Running;
                frame.Published=stats.Published; frame.Failed=stats.Failed;
                frame.EstimatedBytes=stats.Bytes; frame.Evicted=stats.Evicted; frame.PeakPublishMs=stats.PeakPublishMs;
                frame.Text=[](const char* text){if(text) ImGui::TextWrapped("%s",text);};
                frame.Button=[](const char* label){return label && ImGui::Button(label);};
                try { panel.Draw(&frame); }
                catch (...) { open=false; TC_Core_Error("Module panel {} failed",panel.Id); }
            }
            ImGui::End();
            if(!open) m_OpenModulePanels.erase(panel.Id);
        }

        // Process asset selection and retire preview textures before the Inspector draws.
		if (ShouldRenderDockPanel("Project"))
		{
			m_ContentBrowserPanel.OnImGuiRender(&m_ShowProjectPanel);
			if (m_ContentBrowserPanel.IsFocused())
				m_EditorPanelCycleIndex = 4;
		}

		m_SceneHierarchyPanel.SetColliderEditingAllowed(m_SceneState == SceneState::Edit);
		m_SceneHierarchyPanel.SetPrefabCreationAllowed(m_SceneState == SceneState::Edit);
		m_SceneHierarchyPanel.FlushPendingCommands();
		if (!m_PanelMaximized
			|| ShouldRenderDockPanel("Hierarchy")
			|| ShouldRenderDockPanel("Inspector"))
		{
			bool hierarchyOpen = m_ShowHierarchyPanel
				&& ShouldRenderDockPanel("Hierarchy");
			bool inspectorOpen = m_ShowInspectorPanel
				&& ShouldRenderDockPanel("Inspector");
			m_SceneHierarchyPanel.OnImGuiRender(&hierarchyOpen, &inspectorOpen,
				IsSceneDirty());
			if (const UUID requested = m_SceneHierarchyPanel.ConsumeFrameEntityRequest();
				static_cast<uint64_t>(requested) != 0 && m_ActiveScene)
			{
				m_Viewport.FrameSceneEntity(m_ActiveScene->FindEntityByUUID(requested));
			}
			if (!m_PanelMaximized)
			{
				m_ShowHierarchyPanel = hierarchyOpen;
				m_ShowInspectorPanel = inspectorOpen;
			}
			if (m_SceneHierarchyPanel.IsHierarchyFocused())
				m_EditorPanelCycleIndex = 2;
			else if (m_SceneHierarchyPanel.IsInspectorFocused())
				m_EditorPanelCycleIndex = 3;
		}
        m_Surface.Sync(m_SceneHierarchyPanel.GetSelectedEntity(),
            m_CurrentProject && m_ActiveScene && !m_Is2DMode && m_SceneState==SceneState::Edit);
        const bool sculpting=m_TerrainPanel.Voxel.Active() || m_Surface.Active() || (m_ShowFoliagePanel && m_FoliagePanel.Active());
		if (m_SceneHierarchyPanel.ConsumeAnimatorGraphOpenRequest())
			FocusEditorPanel("Animator", m_ShowAnimatorPanel);
		if (m_SceneHierarchyPanel.ConsumeAnimationOpenRequest())
			FocusEditorPanel("Animation", m_ShowAnimationPanel);
		if (m_SceneHierarchyPanel.ConsumeTilePaletteOpenRequest())
			FocusEditorPanel("Tile Palette", m_ShowTilePalettePanel);
		if (m_ShowAnimationPanel && ShouldRenderDockPanel("Animation"))
		{
			m_SceneHierarchyPanel.OnAnimationImGuiRender(&m_ShowAnimationPanel);
			if (m_SceneHierarchyPanel.IsAnimationFocused())
				m_EditorPanelCycleIndex = 8;
		}
		m_SceneHierarchyPanel.DrawMontage(m_ShowMontagePanel, m_SceneState==SceneState::Edit);
		m_SceneHierarchyPanel.DrawTimeline(m_ShowTimelinePanel, m_SceneState==SceneState::Edit);
		if (m_ShowAnimatorPanel && ShouldRenderDockPanel("Animator"))
		{
			m_SceneHierarchyPanel.OnAnimatorGraphImGuiRender(&m_ShowAnimatorPanel, m_SceneState == SceneState::Edit);
			if (m_SceneHierarchyPanel.IsAnimatorGraphFocused())
				m_EditorPanelCycleIndex = 7;
		}
		if (m_ShowTilePalettePanel && ShouldRenderDockPanel("Tile Palette"))
		{
			m_SceneHierarchyPanel.OnTilePaletteImGuiRender(&m_ShowTilePalettePanel, m_SceneState == SceneState::Edit);
			if (m_SceneHierarchyPanel.IsTilePaletteFocused())
				m_EditorPanelCycleIndex = 9;
		}
		if (ShouldRenderDockPanel("Console"))
		{
			m_ConsolePanel.OnImGuiRender(&m_ShowConsolePanel);
			if (m_ConsolePanel.IsFocused())
				m_EditorPanelCycleIndex = 6;
		}

        m_ContentBrowserPanel.OnAssetInspectorRender(&m_ShowAssetInspector);
        m_ConsolePanel.SetErrorPauseCallback([this] { if (m_SceneState == SceneState::Play) OnScenePause(); });
        m_ConsolePanel.SetOpenSourceCallback([this](const std::filesystem::path& path, uint32_t line, uint32_t column) { m_ContentBrowserPanel.OpenDiagnosticSource(path, line, column); });
        if (ShouldRenderDockPanel("Profiler")) m_ProfilerPanel.OnImGuiRender(&m_ShowProfilerPanel, m_AutomationCapturing);
        if (m_ProfilerPanel.ConsumePause() && m_SceneState==SceneState::Play) OnScenePause();
        if (m_ShowInputDebugger)
        {
            if (ImGui::Begin("Input Debugger",&m_ShowInputDebugger))
            {
                auto players=Scripting::InspectPlayerActions();
                if (players.empty()) ImGui::TextWrapped("Enter Play with an active PlayerActions script.");
                else InspectorUI::InputText("Action filter",m_ActionFilter,sizeof(m_ActionFilter));
                for (const auto& player:players)
                {
                    ImGui::PushID(int(player.Instance));
                    std::string label="Player "+std::to_string(player.Slot)+" / "+player.Context;
                    if (ImGui::CollapsingHeader(label.c_str(),ImGuiTreeNodeFlags_DefaultOpen))
                    {
                        if (player.Gamepad<0) ImGui::TextDisabled("Gamepad disconnected or unpaired");
                        else ImGui::Text("Gamepad %d",player.Gamepad);
                        ImGui::TextWrapped("Owner %llu   Dropped %llu   Last confirmed %llu   Buffered %.2f ms",
                            player.Owner,player.Dropped,player.Consumed,player.LastBufferAgeMs);
                        if (ImGui::Button(player.Recording ? "Stop" : "Record"))
                        {
                            Scripting::RecordPlayerActions(player.Instance,!player.Recording);
                            m_InputReplayStatus.clear();
                        }
                        ImGui::SameLine();
                        ImGui::TextDisabled("%zu / 4096 frames",player.Recorded);
                        if (player.Recorded && !player.Recording && ImGui::Button("Compare Replay"))
                        {
                            auto index=Scripting::ReplayPlayerActions(player.Instance);
                            m_InputReplayStatus=index==player.Recorded ? "All samples match" :
                                "First difference at frame "+std::to_string(index);
                        }
                        if (ImGui::BeginTable("Samples",5,ImGuiTableFlags_RowBg|ImGuiTableFlags_Resizable|ImGuiTableFlags_ScrollX))
                        {
                            for (auto title:{"Action","Value","Binding","Sequence","Phase"})
                                ImGui::TableSetupColumn(title,ImGuiTableColumnFlags_WidthFixed,ImGui::GetFontSize()*9);
                            ImGui::TableHeadersRow();
                            for (auto& row:player.Rows)
                            {
                                if (row.Name.find(m_ActionFilter)==std::string::npos) continue;
                                ImGui::TableNextColumn(); ImGui::TextUnformatted(row.Name.c_str());
                                ImGui::TableNextColumn(); ImGui::Text("%.2f, %.2f",row.X,row.Y);
                                ImGui::TableNextColumn(); ImGui::Text("%llu",row.Binding);
                                ImGui::TableNextColumn(); ImGui::Text("%llu",row.Sequence);
                                ImGui::TableNextColumn(); ImGui::Text("%s %.0f%%",row.Flags&8 ? "Canceled" : row.Flags&2 ?
                                    "Pressed" : row.Flags&4 ? "Released" : row.Flags&1 ? "Held" : "Idle",row.Progress*100);
                            }
                            ImGui::EndTable();
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::TextWrapped("%s",m_InputReplayStatus.c_str());
            }
            ImGui::End();
        }
        if (m_ShowPhysicsCapture)
        {
            if (ImGui::Begin("Physics Capture",&m_ShowPhysicsCapture))
            {
                auto& recorder=PhysicsRecorder::Get();
                auto& frames=recorder.Frames();
                if (recorder.Recording())
                {
                    if (ImGui::Button("Stop")) recorder.Stop();
                    m_CaptureFrame=std::max(0,int(frames.size())-1);
                }
                else if (m_ActiveScene && IsSceneRunning())
                {
                    if (ImGui::Button(frames.empty() ? "Record 3D" : "Replace recording"))
                    {
                        recorder.Start(*m_ActiveScene);
                        m_CaptureStatus.clear();
                    }
                }
                else ImGui::TextWrapped("Enter Play to record 3D bodies and characters.");
                ImGui::TextDisabled("%zu steps   Dropped %llu",frames.size(),recorder.Dropped());
                if (!frames.empty())
                {
                    if (m_CurrentProject && !recorder.Recording() && ImGui::Button("Save Capture"))
                    {
                        auto path=m_CurrentProject->GetLibraryPath()/("Capture-"+std::to_string(uint64_t(UUID()))+".tcphyscap");
                        if (recorder.Save(path,m_CaptureStatus)) m_CaptureStatus=path.string();
                    }
                    ImGui::TextWrapped("%s",m_CaptureStatus.c_str());
                    m_CaptureFrame=std::clamp(m_CaptureFrame,0,int(frames.size())-1);
                    ImGui::SliderInt("Frame",&m_CaptureFrame,0,int(frames.size())-1);
                    auto& frame=frames[m_CaptureFrame];
                    ImGui::Text("Step %llu   %zu bodies",frame.Step,frame.Bodies.size());
                    ImGuiListClipper clip;
                    clip.Begin(int(frame.Bodies.size()));
                    while (clip.Step()) for(int i=clip.DisplayStart;i<clip.DisplayEnd;i++)
                    {
                        auto& b=frame.Bodies[i];
                        ImGui::Text("%llu   (%.2f, %.2f, %.2f)   %.2f m/s   Flags %u",b.Id,
                            b.Position.x,b.Position.y,b.Position.z,glm::length(b.Velocity),b.Flags);
                    }
                }
            }
            ImGui::End();
        }
        m_GameplayTools.Sync(m_CurrentProject ? m_CurrentProject->GetAssetPath().parent_path() : std::filesystem::path{});
        if (m_GameplayTools.Render(m_SceneHierarchyPanel.GetSelectedEntity(),m_Surface.GetActiveTerrainV2(),
                m_Surface.GetActiveTerrainWorld(),m_ActiveScene && m_SceneState==SceneState::Edit && !m_Is2DMode))
            CommitImmediateSceneTransaction("Bake PCG foliage");
        if (!m_ShowInputActionsPanel) m_InputActionsPanel.Cancel();
        if (m_ShowInputActionsPanel)
        {
            m_InputActionsPanel.SetProjectRoot(m_CurrentProject ? m_CurrentProject->GetAssetPath().parent_path() : std::filesystem::path{});
            m_InputActionsPanel.OnImGuiRender(&m_ShowInputActionsPanel, ImGui::GetTime());
        }
        if (m_ShowFoliagePanel)
            m_FoliagePanel.OnImGuiRender(&m_ShowFoliagePanel, m_ActiveScene.get(), m_SceneState != SceneState::Edit);
        if (m_ShowWorldPartitionPanel)
        {
            if (m_CurrentProject)
                m_WorldPartitionPanel.SetProjectRoot(m_CurrentProject->GetAssetPath().parent_path());
            m_WorldPartitionPanel.OnImGuiRender(&m_ShowWorldPartitionPanel, m_ActiveScene.get(), m_EditorCamera.GetPosition(), m_SceneState != SceneState::Edit);
        }
        if (m_ShowShaderGraphPanel)
        {
            if (m_CurrentProject)
                m_ShaderGraphPanel.SetProjectRoot(m_CurrentProject->GetAssetPath().parent_path());
            m_ShaderGraphPanel.OnImGuiRender(&m_ShowShaderGraphPanel, m_ActiveScene.get(), m_SceneHierarchyPanel.GetSelectedEntity());
        }
        if (m_ShowHumanoidAvatarPanel)
            if (m_HumanoidAvatarPanel.OnImGuiRender(&m_ShowHumanoidAvatarPanel,
                m_SceneHierarchyPanel.GetSelectedEntity(),m_SceneState==SceneState::Edit))
                CommitImmediateSceneTransaction("Edit character animation");
        m_AssetAuthoringPanel.OnImGuiRender(&m_ShowAssetEditorPanel,
            m_ActiveScene.get(), m_SceneHierarchyPanel.GetSelectedEntity());
        if (m_ShowLightingPanel)
        {
            PrepareEditorToolWindow(ImVec2(420, 520));
            if (BeginEditorWindow("Lighting & GI", &m_ShowLightingPanel))
            {
                if (ImGui::CollapsingHeader("Lightmap Bake Settings", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    int res = static_cast<int>(m_LightmapBakeSettings.AtlasResolution);
                    if (ImGui::SliderInt("Atlas Resolution", &res, 64, 1024))
                        m_LightmapBakeSettings.AtlasResolution = static_cast<uint32_t>(std::max(64, res));
                    ImGui::DragFloat("Texels Per Unit", &m_LightmapBakeSettings.TexelsPerUnit, 0.25f, 0.5f, 32.0f);
                    int samples = static_cast<int>(m_LightmapBakeSettings.SamplesPerTexel);
                    if (ImGui::SliderInt("Samples / Texel", &samples, 4, 128))
                        m_LightmapBakeSettings.SamplesPerTexel = static_cast<uint32_t>(samples);
                    int probeSamples = static_cast<int>(m_LightmapBakeSettings.ProbeSamples);
                    if (ImGui::SliderInt("Probe Samples", &probeSamples, 16, 256))
                        m_LightmapBakeSettings.ProbeSamples = static_cast<uint32_t>(probeSamples);
                    int bounces = static_cast<int>(m_LightmapBakeSettings.Bounces);
                    if (ImGui::SliderInt("Bounces", &bounces, 1, 4))
                        m_LightmapBakeSettings.Bounces = static_cast<uint32_t>(bounces);
                    int seed = static_cast<int>(m_LightmapBakeSettings.Seed);
                    if (ImGui::InputInt("Seed", &seed))
                        m_LightmapBakeSettings.Seed = static_cast<uint32_t>(std::max(0, seed));
                    ImGui::DragFloat("Indirect Intensity", &m_LightmapBakeSettings.IndirectIntensity, 0.05f, 0.0f, 4.0f);
                    InspectorUI::Toggle("Filter Atlas", &m_LightmapBakeSettings.FilterAtlas);
                    InspectorUI::Toggle("Generate Mipmaps", &m_LightmapBakeSettings.GenerateMipmaps);
                    InspectorUI::Toggle("Use GPU Lightmapper (with CPU Fallback)", &m_LightmapUseGpu);

                    if (m_ActiveScene)
                    {
                        LightmapBakeResult asyncResult;
                        bool versionMatched = false;
                        if (m_AsyncLightmapJob.PollCompleted(m_LightmapSceneVersion, asyncResult, versionMatched, &m_LastGpuBakeDiag))
                        {
                            if (asyncResult.Succeeded && versionMatched)
                            {
                                LightmapBaker::ApplyBakeResultToScene(*m_ActiveScene, asyncResult);
                                m_LastLightmapBake = std::move(asyncResult);
                                m_ConsolePanel.Push(ConsoleMessageSeverity::Info,
                                    "Async lightmap bake completed in " + std::to_string(m_LastLightmapBake.ElapsedMs) + " ms", "Lighting");
                            }
                            else if (asyncResult.Canceled)
                            {
                                m_ConsolePanel.Push(ConsoleMessageSeverity::Warning, "Async lightmap bake canceled; previous bake preserved.", "Lighting");
                            }
                        }

                        if (m_AsyncLightmapJob.IsRunning())
                        {
                            ImGui::ProgressBar(m_AsyncLightmapJob.GetProgress(), ImVec2(-1.0f, 0.0f), m_AsyncLightmapJob.GetStage().c_str());
                            if (ImGui::Button("Cancel Bake"))
                                m_AsyncLightmapJob.RequestCancel();
                        }
                        else
                        {
                            if (ImGui::Button(m_LightmapUseGpu ? "Bake Lightmaps (GPU)" : "Bake Lightmaps (Async)"))
                            {
                                if (m_LightmapUseGpu)
                                {
                                    const auto snap = LightmapBaker::CaptureSnapshot(*m_ActiveScene);
                                    GpuLightmapperConfig gpuCfg;
                                    auto gpuRes = GpuLightmapper::Bake(snap, m_LightmapBakeSettings, gpuCfg, &m_LastGpuBakeDiag);
                                    if (gpuRes.Succeeded)
                                    {
                                        LightmapBaker::ApplyBakeResultToScene(*m_ActiveScene, gpuRes);
                                        m_LastLightmapBake = std::move(gpuRes);
                                        m_ConsolePanel.Push(ConsoleMessageSeverity::Info,
                                            std::string("GPU lightmap bake finished (") + m_LastGpuBakeDiag.BackendReason
                                            + ", " + std::to_string(m_LastGpuBakeDiag.TotalMs) + " ms)", "Lighting");
                                    }
                                }
                                else
                                {
                                    m_AsyncLightmapJob.Start(*m_ActiveScene, m_LightmapSceneVersion,
                                        m_LightmapBakeSettings, false, false);
                                }
                            }
                            ImGui::SameLine();
                            if (m_LastLightmapBake.Succeeded && ImGui::Button("Incremental Rebake"))
                            {
                                m_AsyncLightmapJob.Start(*m_ActiveScene, m_LightmapSceneVersion,
                                    m_LightmapBakeSettings, false, true, &m_LastLightmapBake);
                            }
                        }
                    }
                }
                if (ImGui::CollapsingHeader("Bake Diagnostics (Read-Only)", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    if (m_LastLightmapBake.Succeeded)
                    {
                        ImGui::Text("Atlas Pages: %zu (%ux%u)", m_LastLightmapBake.Pages.size(),
                            m_LastLightmapBake.Settings.AtlasResolution, m_LastLightmapBake.Settings.AtlasResolution);
                        ImGui::Text("Instances: %u total (%u rebaked / %u reused)",
                            m_LastLightmapBake.TotalInstances, m_LastLightmapBake.RebakedInstances, m_LastLightmapBake.ReusedInstances);
                        ImGui::Text("Light Probes: %u total (%u rebaked / %u reused)",
                            m_LastLightmapBake.TotalProbes, m_LastLightmapBake.RebakedProbes, m_LastLightmapBake.ReusedProbes);
                        ImGui::Text("Last Bake Time: %.1f ms", m_LastLightmapBake.ElapsedMs);
                    }
                    else
                    {
                        ImGui::TextDisabled("No baked lightmap in current session.");
                    }
                }
                if (m_ActiveScene)
                {
                    Entity selected = m_SceneHierarchyPanel.GetSelectedEntity();
                    if (selected && (selected.HasComponent<DistantProxy>() || selected.HasComponent<FoliageComponent>()))
                    {
                        if (ImGui::CollapsingHeader("Selected Open-World Tools", ImGuiTreeNodeFlags_DefaultOpen))
                        {
                            if (selected.HasComponent<DistantProxy>())
                            {
                                auto& dp = selected.GetComponent<DistantProxy>();
                                ImGui::Text("Distant Proxy Active: %s", dp.ActiveInLastFrame ? "Yes (Proxied)" : "No (Detailed)");
                                if (ImGui::Button("Build Distant Proxy Mesh"))
                                    OpenWorldSystems::BuildDistantProxyMesh(*m_ActiveScene, selected);
                            }
                            if (selected.HasComponent<FoliageComponent>())
                            {
                                auto& fc = selected.GetComponent<FoliageComponent>();
                                fc.EnsureInstancesDecoded();
                                ImGui::Text("Foliage Instances: %zu (%u visible)", fc.Instances.size(), fc.VisibleInLastFrame);
                                if (ImGui::Button("Scatter 20x20m Plane"))
                                    OpenWorldSystems::ScatterFoliageOnPlane(fc, selected.GetComponent<Transform>()._Translation, glm::vec2(10.0f));
                                ImGui::SameLine();
                                if (ImGui::Button("Clear Foliage"))
                                {
                                    fc.Instances.clear();
                                    fc.SyncEncodedFromInstances();
                                }
                            }
                        }
                    }
                }
            }
            ImGui::End();
        }
        if (m_ShowRuntimeScenes)
        {
            PrepareEditorToolWindow(ImVec2(720,520));
            if(BeginEditorWindow("Runtime Scenes",&m_ShowRuntimeScenes))
            {
                if(!IsSceneRunning()) ImGui::TextWrapped("Enter Play mode to inspect loaded scenes, control asynchronous loading and mark persistent roots.");
                else
                {
                    const char* states[]={"Idle","Reading","Ready","Completed","Failed","Cancelled"};
                    const auto& stream=AssetManager::Get().GetStreamStats();
                    ImGui::TextWrapped("Render stream: %llu queued / %llu running / %llu failed",
                        (unsigned long long)stream.Queued,(unsigned long long)stream.Running,(unsigned long long)stream.Failed);
                    ImGui::TextWrapped("Estimated %.2f MiB | Peak %.2f ms | %llu evictions",
                        double(stream.Bytes)/1048576,stream.PeakPublishMs,(unsigned long long)stream.Evicted);
                    const auto state=m_RuntimeSceneManager.GetLoadState();
                    ImGui::Text("Load state: %s",states[static_cast<unsigned>(state)]);
                    ImGui::ProgressBar(m_RuntimeSceneManager.GetLoadProgress(),ImVec2(-1,0));
                    bool allow=m_RuntimeSceneManager.GetAllowSceneActivation();
                    if(InspectorUI::Toggle("Allow scene activation",&allow)) m_RuntimeSceneManager.SetAllowSceneActivation(allow);
                    if(m_RuntimeSceneManager.HasPendingTransition() && ImGui::Button("Cancel pending load")) m_RuntimeSceneManager.CancelPendingLoad();
                    ImGui::Separator();
                    ImGui::TextUnformatted("Loaded scenes");
                    for(AssetHandle handle:m_RuntimeSceneManager.GetLoadedSceneHandles())
                    {
                        ImGui::PushID(std::to_string(static_cast<uint64_t>(handle)).c_str());
                        const auto* metadata=AssetManager::Get().GetRegistry().GetMetadata(handle);
                        ImGui::TextWrapped("%s%s",metadata?PathToUTF8(metadata->FilePath).c_str():"Unknown scene",handle==m_RuntimeSceneManager.GetActiveSceneHandle()?" (Active)":"");
                        if(ImGui::SmallButton("Set active")) m_RuntimeSceneManager.SetActiveScene(handle);
                        ImGui::SameLine();
                        if(ImGui::SmallButton("Unload")) m_RuntimeSceneManager.RequestUnloadScene(handle);
                        ImGui::PopID();
                    }
                    if(ImGui::TreeNode("Load a build scene"))
                    {
                        for(AssetHandle handle:m_RuntimeSceneManager.GetBuildSceneHandles())
                        {
                            ImGui::PushID(std::to_string(static_cast<uint64_t>(handle)).c_str());
                            const auto* metadata=AssetManager::Get().GetRegistry().GetMetadata(handle);
                            ImGui::TextWrapped("%s",metadata?PathToUTF8(metadata->FilePath).c_str():"Unknown scene");
                            ImGui::BeginDisabled(m_RuntimeSceneManager.HasPendingTransition());
                            if(ImGui::SmallButton("Load single")) m_RuntimeSceneManager.RequestLoadSceneAsync(handle,SceneLoadMode::Single);
                            ImGui::SameLine();
                            if(ImGui::SmallButton("Load additive")) m_RuntimeSceneManager.RequestLoadSceneAsync(handle,SceneLoadMode::Additive);
                            ImGui::EndDisabled(); ImGui::PopID();
                        }
                        ImGui::TreePop();
                    }
                    Entity selected=m_SceneHierarchyPanel.GetSelectedEntity();
                    if(selected)
                    {
                        bool persistent=m_RuntimeSceneManager.IsEntityPersistent(selected);
                        if(InspectorUI::Toggle("Selected root persists across scenes",&persistent)) m_RuntimeSceneManager.SetEntityPersistent(selected,persistent);
                    }
                    if(!m_RuntimeSceneManager.GetLastError().empty()) ImGui::TextWrapped("%s",m_RuntimeSceneManager.GetLastError().c_str());
                }
            }
            ImGui::End();
        }
        if(m_ShowEditorPreferences)
        {
            PrepareEditorToolWindow(ImVec2(620,420));
            if(BeginEditorWindow("Editor Preferences",&m_ShowEditorPreferences))
            {
                ImGui::TextUnformatted("Interface"); ImGui::Separator();
                float scale=m_EditorUIScale;
				if (const ImGuiLayer* layer=Application::Get().GetImGuiLayer())
					ImGui::Text("Desktop scaling: %.0f%%   Current scaling: %.0f%%",
						layer->GetUiScale()*100.0f, layer->GetEffectiveScale()*100.0f);
				if(InspectorUI::SliderFloat("UI scale",&scale,0.8f,1.6f,"%.2fx"))
				{
					// The layer owns font baking and style scaling together. Stretching the font
					// here through FontGlobalScale would resample an atlas that is already baked
					// for the display scale, which blurs every glyph.
					m_EditorUIScale=scale;
					if(ImGuiLayer* layer=Application::Get().GetImGuiLayer()) layer->SetUserScale(scale);
				}
                ImGui::TextWrapped("Interface scale applies to this editor session. Layout presets are available under Window > Layouts.");
                if(ImGui::Button("Reset layout")) m_LayoutRequest=1;
                ImGui::TextUnformatted("Navigation"); ImGui::Separator();
				ImGui::TextWrapped("Perspective Scene: hold RMB to look around. W/S forward/back, A/D strafe, Q/E down/up, Shift boost, wheel adjusts speed. Alt+LMB orbits, Alt+RMB zooms. In 2D, RMB pans.");
                ImGui::TextWrapped("Ctrl+Tab / Ctrl+Shift+Tab: cycle panels. Ctrl-click: toggle selection. Shift-click: select a range. Right-click an axis value: reset that axis. Drag assets onto compatible reference fields.");
            }
            ImGui::End();
        }


		if (m_ShowScenePanel && ShouldRenderDockPanel("Scene###Scene"))
		{
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{ 0, 0 });

		// Use the same native menu-bar slot as Hierarchy.  ImGui's dock tab and
		// menu-bar layout then share one geometry source, eliminating the hand-
		// positioned gap that appeared with the custom Scene strip.
		// Scene is a fixed viewport. Overlay items may extend ImGui's content
		// bounds, but must never scroll or shrink the rendered camera area.
		ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f));
		const bool sceneVisible = BeginEditorWindow("Scene###Scene", &m_ShowScenePanel,
			ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoScrollbar
				| ImGuiWindowFlags_NoScrollWithMouse);
		m_SceneViewVisible = sceneVisible;
        m_ScenePanelDocked = ImGui::IsWindowDocked();
		if (!sceneVisible)
		{
			m_ViewportFocused = false;
			m_HoveredEntity = {};
		}

		auto viewportMinRegion = ImGui::GetWindowContentRegionMin();
		auto viewportMaxRegion = ImGui::GetWindowContentRegionMax();
		auto viewportOffset = ImGui::GetWindowPos();
		m_ViewportBounds[0] = { viewportMinRegion.x + viewportOffset.x, viewportMinRegion.y + viewportOffset.y };
		m_ViewportBounds[1] = { viewportMaxRegion.x + viewportOffset.x, viewportMaxRegion.y + viewportOffset.y };
		// The content origin is the bottom edge of the native MenuBar.  Derive the
		// dock row from that edge so the custom Scene toolbar occupies the actual
		// menu-bar slot (and remains vertically centered at every font/DPI scale).
		m_GizmoModeDockHeight = ImGui::GetFrameHeight();
		m_GizmoModeDockY = m_ViewportBounds[0].y - m_GizmoModeDockHeight;

		m_ViewportFocused = ImGui::IsWindowFocused();
		if (m_ViewportFocused)
			m_EditorPanelCycleIndex = 5;

		ImVec2 viewportPanelSize = ImGui::GetContentRegionAvail();
		m_ViewportSize = { viewportPanelSize.x, viewportPanelSize.y };

		uintptr_t sceneTextureID = m_Framebuffer->GetColorAttachmentUITextureID();
		ImGui::Image(reinterpret_cast<void*>(sceneTextureID), ImVec2{ m_ViewportSize.x, m_ViewportSize.y },
			ImVec2{ 0, 1 }, ImVec2{ 1, 0 });
		m_ViewportCanvasHovered = sceneVisible && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
		// Camera navigation uses middle/right clicks too; ImGui only transfers
		// empty-window focus on left clicks. Keep keyboard routing and the dock
		// focus indicator aligned with the canvas that actually owns the gesture.
		if (m_ViewportCanvasHovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Left)
			|| ImGui::IsMouseClicked(ImGuiMouseButton_Right)
			|| ImGui::IsMouseClicked(ImGuiMouseButton_Middle)))
		{
			ImGui::SetWindowFocus();
			m_ViewportFocused = true;
			m_EditorPanelCycleIndex = 5;
		}


		// The framebuffer image must remain the current ImGui item while registering
		// its drop target. Toolbar items submitted later must never steal the target.
		if (ImGui::BeginDragDropTarget())
		{
			const ImGuiDragDropFlags flags = ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(AssetDragDropPayloadID, flags))
			{
				if (payload->DataSize == sizeof(uint64_t) && m_ActiveScene)
				{
					const AssetHandle handle(*static_cast<const uint64_t*>(payload->Data));
					const BuiltInSpriteAsset* builtIn = FindBuiltInSpriteAsset(handle);
					const AssetMetadata* metadata = builtIn ? nullptr
						: AssetManager::Get().GetRegistry().GetMetadata(handle);
					if (builtIn || (metadata && !metadata->IsMissing
						&& metadata->Type == AssetType::Texture2D))
					{
						const std::string name = builtIn ? std::string(builtIn->Name)
							: PathToUTF8(metadata->FilePath.stem());
						Entity sprite = m_ActiveScene->CreateEntity(name);
						auto& renderer = sprite.AddComponent<SpriteRenderer>(glm::vec4{ 1.0f });
						renderer.SpriteHandle = handle;
						renderer.Sprite = AssetManager::Get().LoadTexture(handle);
						if (m_SceneState == SceneState::Edit)
							CommitImmediateSceneTransaction("Create Sprite");
					}
					else if (metadata && !metadata->IsMissing && metadata->Type == AssetType::Mesh)
					{
						Entity model = m_ActiveScene->CreateEntity(PathToUTF8(metadata->FilePath.stem()));
						model.AddComponent<MeshComponent>().MeshHandle = handle;
						m_SceneHierarchyPanel.SetSelectedEntity(model);
						if (m_SceneState == SceneState::Edit)
							CommitImmediateSceneTransaction("Create Model");
					}
					else if (metadata && !metadata->IsMissing
						&& metadata->Type == AssetType::Prefab)
					{
						const ImVec2 mouse = ImGui::GetMousePos();
						glm::vec2 worldPosition{};
						if (m_Viewport.ScreenToWorldOnPlane({ mouse.x, mouse.y }, 0.0f,
							worldPosition))
						{
							InstantiatePrefab(handle, std::nullopt,
								glm::vec3(worldPosition, 0.0f));
						}
						else
						{
							ReportPrefabOperation(false,
								"Could not project the Prefab drop point into the Scene view.");
						}
					}
				}
			}
			ImGui::EndDragDropTarget();
		}

		// Draw the mode bar in the foreground layer for both docked and floating
		// states.  The docked position is still computed from the Scene row, while
		// the foreground draw list keeps it above that row during drag operations.
		// Foreground primitives are global.  Do not submit ordinary overlays while
		// the Scene tab is hidden; an active drag is the one exception below so the
		// toolbar remains visible while crossing the tab bar.
		// Keep rendering an active drag even when docking temporarily marks the
		// Scene tab hidden (for example while the cursor crosses the Scene/Game
		// tab bar).  Otherwise the drag state has no frame in which to paint and
		// the anchor toolbar appears to disappear.
		if (sceneVisible || m_GizmoModeToolbarDragging || m_GizmoTransformToolbarDragging)
		{
			// BeginMenuBar switches ImGui to the same full-width clip/layout region
			// used by Hierarchy.  Submit the custom controls after the framebuffer
			// image so their foreground draw order remains above the Scene content.
			if (sceneVisible && ImGui::BeginMenuBar())
			{
				// MenuBarBg is intentionally the darker foundation.  Scene's toolbar
				// row is an explicit lighter overlay, painted before the controls so
				// an empty dock still shows the complete top-bar surface.
				ImGui::GetWindowDrawList()->AddRectFilled(
					ImVec2(m_ViewportBounds[0].x, m_GizmoModeDockY),
					ImVec2(m_ViewportBounds[1].x, m_GizmoModeDockY + m_GizmoModeDockHeight),
					ImGui::GetColorU32(ImGuiCol_Tab));
				UI_SceneGizmoModeToolbarOverlay();
				UI_SceneGizmoToolbar();
				UI_SceneToolbarDockPreview();
				ImGui::EndMenuBar();
			}
			else
			{
				// Keep the overlay alive if the native menu-bar slot is temporarily
				// unavailable (for example while the tab is being hidden during a drag).
				UI_SceneGizmoModeToolbarOverlay();
				UI_SceneGizmoToolbar();
				UI_SceneToolbarDockPreview();
			}
		}
		// Gizmos
		Entity selectedEntity = m_SceneHierarchyPanel.GetSelectedEntity();
		const bool tileMode = m_ShowTilePalettePanel && m_SceneState == SceneState::Edit && !sculpting;
		Entity brushTarget = tileMode ? m_SceneHierarchyPanel.TileBrushTarget() : Entity{};
		Entity gridOwner = brushTarget ? brushTarget : selectedEntity;
		std::optional<glm::ivec2> hit;
		const auto& io = ImGui::GetIO();
		const bool acceptBrush = sceneVisible && brushTarget && m_ViewportCanvasHovered && !io.AppFocusLost &&
			!IsSceneOrientationGizmoPointerInside() && !io.KeyAlt && !m_ViewportCameraDragOwned &&
			!ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::GetDragDropPayload();
		if (sceneVisible && m_SceneState == SceneState::Edit && m_ActiveScene &&
			gridOwner && gridOwner.GetScene() == m_ActiveScene.get())
			EditorTileGrid::Draw(gridOwner, m_EditorCamera.GetViewProjection(),
				m_ViewportBounds[0], m_ViewportBounds[1], acceptBrush ? &hit : nullptr);
		if (m_SceneHierarchyPanel.UpdateTileStroke(tileMode, hit))
			m_SceneViewDirty = true;
		bool usesRectTransformHandles = false;
		if (sceneVisible && !sculpting && !brushTarget)
			usesRectTransformHandles = m_Viewport.UI_RectTransformHandles();
		else
			m_Viewport.ResetRectTransformEditState();

		bool submittedWorldGizmo = false;
		if (sceneVisible && !sculpting && !brushTarget && selectedEntity && m_ActiveScene
			&& m_ActiveScene->IsVisibleInEditorScene(selectedEntity)
			&& m_GizmoType != -1 && !m_SceneHierarchyPanel.IsEditingCollider()
			&& !usesRectTransformHandles
			&& (!IsSceneOrientationGizmoPointerInside() || m_GizmoDragActive))
		{
			ImGuizmo::AllowAxisFlip(false);
			ImGuizmo::SetOrthographic(m_EditorCamera.IsOrthographic());
			ImGuizmo::SetDrawlist();

			ImGuizmo::SetRect(m_ViewportBounds[0].x, m_ViewportBounds[0].y,
				m_ViewportBounds[1].x - m_ViewportBounds[0].x,
				m_ViewportBounds[1].y - m_ViewportBounds[0].y);

			glm::mat4 cameraProjection(1.0f);
			glm::mat4 cameraView(1.0f);
			m_EditorCamera.GetRightHandedToolMatrices(cameraView,
				cameraProjection);

			if (m_ShowHumanoidAvatarPanel && m_SceneState==SceneState::Edit
				&& m_HumanoidAvatarPanel.DrawGoal(selectedEntity,cameraView,cameraProjection,m_GizmoDragActive,m_GizmoHandleHovered))
				submittedWorldGizmo=true;
			else if (selectedEntity.HasComponent<Transform>())
			{
				auto& tc = selectedEntity.GetComponent<Transform>();
				const glm::mat4 originalTransform = tc.GetTransform();
				glm::mat4 transform = originalTransform;
				glm::vec3 minimum, maximum;
				const bool standardSingle = m_ActiveScene->GetChildrenUUIDs(selectedEntity).empty()
					&& !selectedEntity.HasComponent<Tilemap2D>()
					&& !selectedEntity.HasComponent<ParticleSystem2D>();
				if ((standardSingle || m_GizmoPivotMode == GizmoPivotMode::Center)
					&& m_Viewport.GetEntityBounds(selectedEntity, minimum, maximum))
					transform[3] = glm::vec4((minimum + maximum) * 0.5f, 1.0f);
				const glm::mat4 initialGizmoTransform = transform;

				bool snap = Input::IsKeyPressed(Key::LeftControl);
				float snapValue = 0.5f;
				if (m_GizmoType == ImGuizmo::OPERATION::ROTATE)
					snapValue = 45.0f;

				float snapValues[3] = { snapValue, snapValue, snapValue };

				const bool wasGizmoDragging = m_GizmoDragActive;
				ImGuizmo::Manipulate(glm::value_ptr(cameraView), glm::value_ptr(cameraProjection),
					(ImGuizmo::OPERATION)m_GizmoType,
					m_GizmoSpaceMode == GizmoSpaceMode::Local ? ImGuizmo::LOCAL : ImGuizmo::WORLD,
					glm::value_ptr(transform),
					nullptr, snap ? snapValues : nullptr);
				submittedWorldGizmo = true;
				m_GizmoDragActive = ImGuizmo::IsUsing();
				m_GizmoHandleHovered = ImGuizmo::IsOver(
					static_cast<ImGuizmo::OPERATION>(m_GizmoType));

				if (m_GizmoDragActive)
				{
					if (m_SceneState == SceneState::Edit
						&& !m_GizmoTransactionActive)
					{
						const bool altDuplicateStart = !wasGizmoDragging
							&& m_GizmoType == ImGuizmo::OPERATION::TRANSLATE
							&& ImGui::GetIO().KeyAlt;
						BeginSceneTransaction(altDuplicateStart ? "Alt+Drag Duplicate" : "Gizmo Drag");
						m_GizmoTransactionActive =
							m_SceneHistory.HasActiveTransaction();
						if (altDuplicateStart)
						{
							m_GizmoAltDuplicateOriginalUUID = selectedEntity.GetUUID();
							Entity dup = m_ActiveScene->DuplicateEntity(selectedEntity);
							if (dup)
							{
								selectedEntity = dup;
								m_SceneHierarchyPanel.SetSelectedEntity(dup);
								m_GizmoAltDuplicateActive = true;
							}
						}
					}
					// Esc cancels an in-progress gizmo drag (and removes Alt+Drag duplicate cleanly)
					if (m_GizmoTransactionActive && ImGui::IsKeyPressed(ImGuiKey_Escape))
					{
						m_GizmoTransactionActive = false;
						m_GizmoAltDuplicateActive = false;
						m_GizmoDragActive = false;
						CancelSceneTransaction();
					}
					else
					{
						// Apply the delta around the displayed center, preserving the authored origin.
						glm::mat4 editedTransform = transform * glm::inverse(initialGizmoTransform) * originalTransform;
						// E9: V + Drag vertex/corner snapping while translating
						if (m_GizmoType == ImGuizmo::OPERATION::TRANSLATE && Input::IsKeyPressed(Key::V))
						{
							const glm::vec3 currentPos(editedTransform[3]);
							glm::vec3 snapPt(0.0f);
							if (EditorAlignmentTools::FindNearestSnapVertex(*m_ActiveScene, selectedEntity, currentPos, 1.5f, snapPt))
							{
								editedTransform[3] = glm::vec4(snapPt, 1.0f);
							}
						}
						if (m_ActiveScene->SetWorldTransform(selectedEntity, editedTransform)
							&& m_GizmoTransactionActive)
							UpdateSceneTransaction();
					}
				}
			}
		}
		if (!submittedWorldGizmo)
		{
			m_GizmoDragActive = false;
			m_GizmoHandleHovered = false;
		}
		if (m_GizmoTransactionActive && !m_GizmoDragActive)
		{
			m_GizmoTransactionActive = false;
			m_GizmoAltDuplicateActive = false;
			CommitSceneTransaction();
		}

		if (sceneVisible && !sculpting && !brushTarget)
			m_Viewport.UI_ColliderEditHandles();
		else
			m_Viewport.ResetColliderEditState();

		// Draw the orientation control last so entity and collider gizmos cannot
		// cover it or receive a click intended for one of its axis cones.
		if (sceneVisible)
			UI_SceneOrientationGizmo();
		else
		{
			m_SceneOrientationGizmoHovered = false;
			m_SceneOrientationGizmoBounds[0] = {};
			m_SceneOrientationGizmoBounds[1] = {};
			m_SceneOrientationPressedTarget = -2;
		}

        if(sceneVisible)
            m_Surface.Canvas(m_Viewport,m_ViewportCanvasHovered && !IsSceneOrientationGizmoPointerInside()
                && !m_ViewportCameraDragOwned && !ImGui::GetDragDropPayload());
        if(m_TerrainPanel.Voxel.Active())
            m_TerrainPanel.Voxel.Canvas(m_Viewport,sceneVisible && m_ViewportCanvasHovered
                && !IsSceneOrientationGizmoPointerInside() && !m_ViewportCameraDragOwned
                && !ImGui::GetDragDropPayload());
        if(m_ShowFoliagePanel && m_FoliagePanel.Active() && m_SceneState == SceneState::Edit)
            m_FoliagePanel.Canvas(m_Viewport, m_ActiveScene.get(),
                m_Surface.GetActiveTerrainV2(), &m_Surface.GetActiveTerrainWorld(),
                sceneVisible && m_ViewportCanvasHovered && !IsSceneOrientationGizmoPointerInside()
                && !m_ViewportCameraDragOwned && !ImGui::GetDragDropPayload());
		// ImGui receives wheel input for both the main window and detached Scene
		// windows. Route it after this frame's hover/overlay state is established.
		const float sceneWheel = ImGui::GetIO().MouseWheel;
		const bool flying = m_ViewportCameraDragOwned && ImGui::IsMouseDown(ImGuiMouseButton_Right)
			&& !m_EditorCamera.IsOrthographic() && !io.KeyAlt;
		if (flying)
		{
			char speed[48]{};
			std::snprintf(speed,sizeof(speed),"Fly speed  %.2f",m_EditorCamera.GetFlySpeed());
			ImGui::GetWindowDrawList()->AddText({m_ViewportBounds[0].x+12,m_ViewportBounds[1].y-ImGui::GetTextLineHeight()-10},
				ImGui::GetColorU32(ImGuiCol_Text),speed);
		}
		if (m_ViewportCanvasHovered && !m_SceneOrientationGizmoHovered
			&& std::isfinite(sceneWheel) && sceneWheel != 0.0f)
		{
			if (flying)
				m_EditorCamera.ScaleFlySpeed(sceneWheel);
			else
			{
				MouseScrolledEvent scroll(0.0f, sceneWheel);
				m_EditorCamera.OnEvent(scroll);
			}
		}

		ImGui::End();
		ImGui::PopStyleVar();
		}
		else
		{
			if (m_GizmoTransactionActive)
			{
				m_GizmoTransactionActive = false;
				CommitSceneTransaction();
			}
			m_GizmoDragActive = false;
			m_GizmoHandleHovered = false;
			m_Viewport.ResetRectTransformEditState();
			m_ViewportFocused = false;
			m_ViewportCanvasHovered = false;
			m_ViewportCameraDragOwned = false;
			m_SceneHierarchyPanel.UpdateTileStroke(false, std::nullopt);
			m_SceneOrientationGizmoHovered = false;
			m_SceneOrientationGizmoBounds[0] = {};
			m_SceneOrientationGizmoBounds[1] = {};
			m_SceneOrientationPressedTarget = -2;
			m_HoveredEntity = {};
		}

		if (m_ShowGamePanel && ShouldRenderDockPanel("Game"))
		{
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{ 0, 0 });

		m_GameViewVisible = BeginEditorWindow("Game", &m_ShowGamePanel,
			ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoScrollWithMouse);
		m_GamePanelDocked = ImGui::IsWindowDocked();
		const bool gameViewportFocused = ImGui::IsWindowFocused(
			ImGuiFocusedFlags_RootAndChildWindows);
		const bool gameViewportHovered = ImGui::IsWindowHovered(
			ImGuiHoveredFlags_RootAndChildWindows
				| ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
		if (gameViewportFocused)
			m_EditorPanelCycleIndex = 1;
		if (gameViewportFocused && gameViewportHovered)
		{
			const float wheel = ImGui::GetIO().MouseWheel;
			if (std::isfinite(wheel) && std::abs(wheel) > 0.0001f)
				m_GameViewScale = std::clamp(m_GameViewScale
					+ wheel * kGameViewScaleWheelStep,
					kGameViewScaleMinimum, kGameViewScaleMaximum);
		}

		ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImVec4(0.075f, 0.075f, 0.075f, 1.0f));
		if (ImGui::BeginMenuBar())
		{
			const ImGuiStyle& gameStyle = ImGui::GetStyle();
			const float toolbarHeight = ImGui::GetFrameHeight();
			// ContentRegionAvail describes the viewport body, not the menu bar.
			// Use the bar's actual clip edge so Stats remains at the far right.
			const float toolbarRight = ImGui::GetWindowDrawList()->GetClipRectMax().x;
			const float toolbarWidth = toolbarRight - ImGui::GetCursorScreenPos().x;
			const ImVec2 statsLabelSize = ImGui::CalcTextSize("Stats");
			const float statsButtonWidth = std::max(69.0f,
				statsLabelSize.x + gameStyle.FramePadding.x * 2.0f);
			const float gameButtonWidth = std::max(116.0f,
				ImGui::CalcTextSize("Game").x + toolbarHeight
				+ gameStyle.FramePadding.x * 2.0f);
			const int resolutionIndex = std::clamp(m_GameViewResolutionIndex, 0,
				static_cast<int>(kGameViewResolutions.size()) - 1);
			const char* resolutionLabel =
				kGameViewResolutions[static_cast<size_t>(resolutionIndex)].Label;
			float resolutionButtonWidth = std::max(260.0f,
				ImGui::CalcTextSize(resolutionLabel).x + toolbarHeight
				+ gameStyle.FramePadding.x * 2.0f);
			constexpr float minimumScaleWidth = 180.0f;
			constexpr float toolbarSpacing = 3.0f;
			if (gameButtonWidth + resolutionButtonWidth + minimumScaleWidth
				+ statsButtonWidth + toolbarSpacing > toolbarWidth)
			{
				resolutionButtonWidth = std::max(150.0f, toolbarWidth
					- gameButtonWidth - minimumScaleWidth - statsButtonWidth
					- toolbarSpacing);
			}
			const float scaleButtonWidth = std::max(minimumScaleWidth, toolbarWidth
				- gameButtonWidth - resolutionButtonWidth - statsButtonWidth
				- toolbarSpacing);
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, 0.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
			ImGui::PushStyleColor(ImGuiCol_FrameBg, gameStyle.Colors[ImGuiCol_Tab]);
			ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, gameStyle.Colors[ImGuiCol_ButtonHovered]);
			ImGui::PushStyleColor(ImGuiCol_FrameBgActive, gameStyle.Colors[ImGuiCol_ButtonActive]);

			ImGui::SetNextItemWidth(gameButtonWidth);
			if (InspectorUI::BeginCombo("##GameViewMode", "Game"))
			{
				ImGui::Selectable("Game", true, ImGuiSelectableFlags_Disabled);
				ImGui::Separator();
				if (ImGui::MenuItem("Reset Scale", "1x"))
					m_GameViewScale = 1.0f;
				ImGui::EndCombo();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Game view display options");

			ImGui::SetNextItemWidth(resolutionButtonWidth);
			if (InspectorUI::BeginCombo("##GameViewResolution",
				resolutionLabel))
			{
				for (int index = 0;
					index < static_cast<int>(kGameViewResolutions.size()); ++index)
				{
					const bool selected = index == m_GameViewResolutionIndex;
					if (ImGui::Selectable(kGameViewResolutions[static_cast<size_t>(index)].Label,
						selected))
					{
						m_GameViewResolutionIndex = index;
					}
					if (selected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			DrawGameViewScaleSlider(m_GameViewScale, scaleButtonWidth);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Game preview scale: 0.8x to 8.8x");

			const ImVec4 statsSurface = m_GameViewStatsVisible
				? gameStyle.Colors[ImGuiCol_ButtonActive]
				: gameStyle.Colors[ImGuiCol_Tab];
			const ImVec4 statsHovered = gameStyle.Colors[ImGuiCol_ButtonHovered];
			const ImVec4 statsActive = gameStyle.Colors[ImGuiCol_ButtonActive];
			ImGui::PushStyleColor(ImGuiCol_Button, statsSurface);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, statsHovered);
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, statsActive);
			ImGui::SetCursorPosX(toolbarRight - ImGui::GetWindowPos().x - statsButtonWidth);
			if (ImGui::Button("Stats##GameStatsButton",
				ImVec2(statsButtonWidth, toolbarHeight))) {
				m_GameViewStatsVisible = !m_GameViewStatsVisible;
                m_GameViewDirty = true;
            }
			ImGui::PopStyleColor(3);
			ImGui::PopStyleColor(3);
			ImGui::PopStyleVar(2);
			ImGui::EndMenuBar();
		}
		ImGui::PopStyleColor();

		ImVec2 gameViewportPanelSize = ImGui::GetContentRegionAvail();
		m_GameViewportSize = { gameViewportPanelSize.x, gameViewportPanelSize.y };

		const FramebufferSpecification& gameSpec = m_GameFramebuffer->GetSpecification();
		const ImVec2 renderSize(static_cast<float>(gameSpec.Width),
			static_cast<float>(gameSpec.Height));
		// A docked Game panel uses its complete fitted image as the 1x baseline.
		// Maximizing the Game panel switches 1x to physical pixel scale so changing
		// resolution visibly changes preview size, with scrollbars for overflow.
		const float screenToFramebufferScale = std::max(0.01f,
			Application::Get().GetWindow().GetScreenToFramebufferScaleX());
		const float requestedScale = std::clamp(m_GameViewScale,
			kGameViewScaleMinimum, kGameViewScaleMaximum);
		const bool gamePanelMaximized = m_PanelMaximized
			&& m_MaximizedPanelWindow == "Game";
		const float fitScale = renderSize.x > 0.0f && renderSize.y > 0.0f
			? std::min(gameViewportPanelSize.x / renderSize.x,
				gameViewportPanelSize.y / renderSize.y)
			: 1.0f;
		const float imageScale = gamePanelMaximized
			? requestedScale / screenToFramebufferScale
			: std::max(fitScale, 0.0001f) * requestedScale;
		m_GameViewEffectiveScale = imageScale;
		const ImVec2 imageSize(renderSize.x * imageScale, renderSize.y * imageScale);
		const ImVec2 contentOrigin = ImGui::GetCursorScreenPos();
		const ImVec2 imageOrigin(contentOrigin.x
			+ std::max(0.0f, (gameViewportPanelSize.x - imageSize.x) * 0.5f),
			contentOrigin.y + std::max(0.0f,
				(gameViewportPanelSize.y - imageSize.y) * 0.5f));
		ImGui::SetCursorScreenPos(imageOrigin);

		// 始终显示GameFramebuffer（Runtime摄像机渲染内容）
		uintptr_t gameTextureID = m_GameFramebuffer->GetColorAttachmentUITextureID();
		ImGui::Image(reinterpret_cast<void*>(gameTextureID), imageSize,
			ImVec2{ 0, 1 }, ImVec2{ 1, 0 });
		const ImVec2 gameImageMinimum = ImGui::GetItemRectMin();
		const ImVec2 gameImageMaximum = ImGui::GetItemRectMax();
		m_GameViewportBounds[0] = { gameImageMinimum.x, gameImageMinimum.y };
		m_GameViewportBounds[1] = { gameImageMaximum.x, gameImageMaximum.y };
		UI_GameNoCameraOverlay();

		if (m_GameViewStatsVisible)
		{
			const Renderer2D::Statistics stats = Renderer2D::GetStats();
            // Anchor to the panel's visible work rectangle, not its letterboxed image.
            // Window scrolling affects contentOrigin, but must not move this overlay.
            const ImGuiWindow* gameWindow = ImGui::GetCurrentWindow();
            const ImVec2 padding = ImGui::GetStyle().WindowPadding;
            const float margin = ImGui::GetFontSize() * 0.4f;
            const ImRect bounds = gameWindow->InnerRect;
            const bool show3D = m_LastGame3DStats.DrawCalls || m_LastGame3DStats.SubmittedSubmeshes;
            const char* widestLine = show3D ? "Shadow: 100000 meshes / 10000 draws" : "FPS: 9999.9 (999.99 ms)";
            const float statsWidth = std::min(ImGui::CalcTextSize(widestLine).x + padding.x * 2,
                std::max(1.0f, bounds.GetWidth() - margin * 2));
            const float statsHeight = std::min(ImGui::GetTextLineHeightWithSpacing() * (show3D ? 13 : 8) + padding.y * 2 + 8,
                std::max(1.0f, bounds.GetHeight() - margin * 2));
            const ImVec2 savedCursor = ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos(ImVec2(bounds.Max.x - statsWidth - margin, bounds.Min.y + margin));
			ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.08f, 0.08f, 0.08f, 0.90f));
			ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 4.0f);
			ImGui::BeginChild("##GameStatsOverlay", ImVec2(statsWidth, statsHeight),
				true, ImGuiWindowFlags_NoScrollWithMouse);
			ImGui::TextUnformatted("Rendering Statistics");
			ImGui::Separator();
			const float frameRate = ImGui::GetIO().Framerate;
			ImGui::Text("FPS: %.1f (%.2f ms)", frameRate,
				frameRate > 0.0f ? 1000.0f / frameRate : 0.0f);
			ImGui::Text("2D Draw Calls: %u", stats.DrawCalls);
			ImGui::Text("Quads: %u", stats.QuadCount);
			ImGui::Text("Circles: %u", stats.CircleCount);
			ImGui::Text("Lines: %u", stats.LineCount);
			ImGui::Text("Vertices: %u", stats.GetTotalVertexCount());
			ImGui::Text("Indices: %u", stats.GetTotalIndexCount());
            if (show3D) {
                const auto& mesh = m_LastGame3DStats;
                ImGui::Text("3D submissions: %u", mesh.SubmittedSubmeshes);
                ImGui::Text("Main: %u meshes / %u draws", mesh.MainVisibleCount, mesh.MainDrawCalls);
                ImGui::Text("Shadow: %u meshes / %u draws", mesh.ShadowVisibleCount, mesh.ShadowDrawCalls);
                ImGui::Text("Instanced batches: %u", mesh.InstancedBatches);
                ImGui::Text("Submit %.2f ms / Flush %.2f ms", mesh.CpuSubmitMs, mesh.CpuFlushMs);
                ImGui::TextWrapped("%s | %u lights | %u overflow tiles",mesh.QualityReason,mesh.SubmittedLights,mesh.OverflowTiles);
            }
			ImGui::EndChild();
            ImGui::SetCursorScreenPos(savedCursor);
			ImGui::PopStyleVar();
			ImGui::PopStyleColor();
		}

		ImGui::End();
		ImGui::PopStyleVar();
		}

		DetectPanelTabDoubleClick();
        UI_PanelTabContextMenu();
		if (!m_PanelMaximized)
		{
			m_Build.UI_BuildSettings();
			m_ProjectSettings.UI_ProjectSettings();
		}
		if (m_ShowReferenceViewerPanel)
		{
			ReferenceViewerCallbacks refCb;
			refCb.RevealAsset = [this](AssetHandle handle) {
				const std::filesystem::path p = AssetManager::Get().ResolvePath(handle);
				if (!p.empty())
				{
					m_ContentBrowserPanel.RevealAsset(p);
					FocusEditorPanel("Project", m_ShowProjectPanel);
				}
			};
			refCb.SelectEntity = [this](UUID id) {
				if (m_ActiveScene)
				{
					if (Entity e = m_ActiveScene->FindEntityByUUID(id))
					{
						m_SceneHierarchyPanel.SetSelectedEntity(e);
						m_Viewport.FrameSceneEntity(e);
						FocusEditorPanel("Hierarchy", m_ShowHierarchyPanel);
					}
				}
			};
			refCb.CommitSceneChange = [this](const char* label) {
				m_SceneViewDirty = true;
				CommitImmediateSceneTransaction(label);
			};
			m_ReferenceViewerPanel.OnImGuiRender(
				&m_ShowReferenceViewerPanel,
				m_ReferenceIndex,
				AssetManager::Get(),
				m_ActiveScene.get(),
				m_SceneState == SceneState::Edit,
				m_SceneHistory.GetCurrentStateId(),
				refCb);
		}
		if (m_ShowAlignmentToolsPanel)
		{
			const Entity primary = m_SceneHierarchyPanel.GetSelectedEntity();
			m_AlignmentToolsPanel.OnImGuiRender(
				&m_ShowAlignmentToolsPanel,
				m_ActiveScene.get(),
				m_SceneState == SceneState::Edit,
				m_SceneHierarchyPanel.GetEffectiveSelectionUUIDs(),
				primary ? primary.GetUUID() : UUID(0),
				[this](const char* label) {
					m_SceneViewDirty = true;
					CommitImmediateSceneTransaction(label);
				});
		}
		{
			CommandPaletteQueryContext paletteCtx;
			paletteCtx.ActiveScene = m_ActiveScene.get();
			paletteCtx.Assets = m_CurrentProject ? &AssetManager::Get().GetRegistry() : nullptr;
			paletteCtx.HasProject = m_CurrentProject != nullptr;
			CommandPaletteCallbacks paletteCb;
			paletteCb.SelectAndFrameEntity = [this](UUID id) {
				if (m_ActiveScene)
				{
					if (Entity e = m_ActiveScene->FindEntityByUUID(id))
					{
						m_SceneHierarchyPanel.SetSelectedEntity(e);
						m_Viewport.FrameSceneEntity(e);
						FocusEditorPanel("Scene", m_ShowScenePanel);
					}
				}
			};
			paletteCb.RevealAsset = [this](AssetHandle handle) {
				const std::filesystem::path p = AssetManager::Get().ResolvePath(handle);
				if (!p.empty())
				{
					m_ContentBrowserPanel.RevealAsset(p);
					FocusEditorPanel("Project", m_ShowProjectPanel);
				}
			};
			paletteCb.OnError = [this](const std::string& err) {
				m_ConsolePanel.Push(ConsoleMessageSeverity::Warning, err, "CommandPalette");
			};
			m_CommandPalettePanel.OnImGuiRender(m_CommandPalette, paletteCtx, paletteCb);
		}
		UI_UnsavedChangesModal();
		UI_RecoveryModal();
		ImGuiLayer* imguiLayer = Application::Get().GetImGuiLayer();
		imguiLayer->BlockMouseEvents(
			!m_ViewportCanvasHovered && !m_ViewportCameraDragOwned);
		// EditorLayer resolves keyboard shortcuts after ImGui has established the
		// focused widget and popup state for this frame.
		imguiLayer->BlockKeyboardEvents(false);
		if (!m_PendingPanelFocus.empty())
		{
			ImGui::SetWindowFocus(m_PendingPanelFocus.c_str());
			m_PendingPanelFocus.clear();
		}
		if (m_PendingRestoredTabOrder >= 0
			&& !m_PendingRestoredTabWindow.empty())
		{
			ImGuiWindow* restoredWindow = ImGui::FindWindowByName(
				m_PendingRestoredTabWindow.c_str());
			if (restoredWindow && restoredWindow->DockNode
				&& restoredWindow->DockNode->TabBar)
			{
				ImGuiTabBar* tabBar = restoredWindow->DockNode->TabBar;
				if (ImGuiTabItem* tab = ImGui::TabBarFindTabByID(
					tabBar, restoredWindow->TabId))
				{
					const int currentOrder = ImGui::TabBarGetTabOrder(tabBar, tab);
					const int orderOffset = m_PendingRestoredTabOrder - currentOrder;
					if (orderOffset != 0 && tabBar->ReorderRequestTabId == 0)
						ImGui::TabBarQueueReorder(tabBar, tab, orderOffset);
					else if (orderOffset == 0)
					{
						m_PendingRestoredTabWindow.clear();
						m_PendingRestoredTabOrder = -1;
					}
				}
			}
		}
		ImGui::End();
		DrawProjectOpenOverlay();
		SaveEditorLayoutIfNeeded();
	}

	void EditorLayer::DrawProjectOpenOverlay()
	{
		const ImGuiViewport* vp = ImGui::GetMainViewport();
		if (!vp)
			return;

		// Non-blocking compact background verification indicator after Editable.
		if (m_ProjectOpen.Stage == ProjectOpenStage::Editable && m_CurrentProject)
		{
			const auto bgProg = AssetManager::Get().GetBackgroundVerificationProgress();
			if (!bgProg.AllVerified && bgProg.TotalFiles > 0)
			{
				const float scale = InspectorUI::Scale();
				const ImVec2 pos(vp->WorkPos.x + vp->WorkSize.x - 12.0f * scale,
					vp->WorkPos.y + vp->WorkSize.y - 12.0f * scale);
				ImGui::SetNextWindowPos(pos, ImGuiCond_Always, ImVec2(1.0f, 1.0f));
				ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 3.0f * scale);
				ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * scale, 6.0f * scale));
				ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.22f, 0.22f, 0.22f, 0.94f)); // #383838
				ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.14f, 0.14f, 0.14f, 1.0f));   // #232323
				if (ImGui::Begin("##ProjectBgVerify", nullptr,
					ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
					| ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing
					| ImGuiWindowFlags_NoSavedSettings))
				{
					ImGui::TextColored(ImVec4(0.67f, 0.67f, 0.67f, 1.0f),
						"Verifying project assets: %llu / %llu",
						static_cast<unsigned long long>(bgProg.VerifiedFiles),
						static_cast<unsigned long long>(bgProg.TotalFiles));
				}
				ImGui::End();
				ImGui::PopStyleColor(2);
				ImGui::PopStyleVar(3);
			}
			return;
		}

		const bool active = IsProjectOpenInProgress()
			|| m_ProjectOpen.Stage == ProjectOpenStage::Failed;
		if (!active)
			return;

		const ImVec2 center(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
			vp->WorkPos.y + vp->WorkSize.y * 0.5f);
		ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
		const float uiScale = InspectorUI::Scale();
		ImGui::SetNextWindowSize(ImVec2(std::min(420.0f * uiScale, vp->WorkSize.x), 0.0f), ImGuiCond_Always);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 3.0f * uiScale);
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.0f * uiScale);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * uiScale, 12.0f * uiScale));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.22f, 0.22f, 0.22f, 0.98f)); // #383838
		ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.14f, 0.14f, 0.14f, 1.0f));   // #232323
		ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.16f, 0.16f, 0.16f, 1.0f));  // #292929
		ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.19f, 0.31f, 0.42f, 1.0f)); // #304F6B

		if (ImGui::Begin("##ProjectOpenOverlay", nullptr,
			ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
			| ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove))
		{
			const char* stageLabel = "Preparing Project";
			switch (m_ProjectOpen.Stage)
			{
				case ProjectOpenStage::PreparingProject: stageLabel = "Preparing Project..."; break;
				case ProjectOpenStage::PreparingAssetIndex: stageLabel = "Preparing Asset Index..."; break;
				case ProjectOpenStage::CommittingProject: stageLabel = "Activating Project..."; break;
				case ProjectOpenStage::ConfiguringScripts: stageLabel = "Preparing Scripts..."; break;
				case ProjectOpenStage::StartingRuntime: stageLabel = "Starting Script Runtime..."; break;
				case ProjectOpenStage::LoadingStartupScene: stageLabel = "Loading Startup Scene..."; break;
				case ProjectOpenStage::Failed: stageLabel = "Project Open Failed"; break;
				default: break;
			}

			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.87f, 0.87f, 0.87f, 1.0f));
			ImGui::TextWrapped("Opening %s", m_ProjectOpen.ProjectLabel.c_str());
			ImGui::PopStyleColor();
			ImGui::TextColored(ImVec4(0.67f, 0.67f, 0.67f, 1.0f), "%s", stageLabel);
			ImGui::Spacing();

			if (m_ProjectOpen.Stage == ProjectOpenStage::Failed)
			{
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.45f, 0.40f, 1.0f));
				ImGui::TextWrapped("%s", m_ProjectOpen.ErrorMessage.c_str());
				ImGui::PopStyleColor();
				ImGui::Spacing();
				if (ImGui::Button("Close"))
					m_ProjectOpen.Stage = ProjectOpenStage::Idle;
			}
			else
			{
				const uint64_t processed = m_ProjectOpen.ProcessedItems
					? m_ProjectOpen.ProcessedItems->load(std::memory_order_relaxed) : 0;
				const uint64_t total = m_ProjectOpen.TotalItems
					? m_ProjectOpen.TotalItems->load(std::memory_order_relaxed) : 0;

				// Never fabricate a percentage when the total item count is unknown.
				if (total > 0)
				{
					const float frac = static_cast<float>(
						(std::min)(processed, total)) / static_cast<float>(total);
					char overlayBuf[64];
					std::snprintf(overlayBuf, sizeof(overlayBuf), "%llu / %llu",
						static_cast<unsigned long long>(processed),
						static_cast<unsigned long long>(total));
					ImGui::ProgressBar(frac, ImVec2(-1.0f, ImGui::GetFrameHeight()), overlayBuf);
				}
				else
				{
					char overlayBuf[64];
					if (processed > 0)
						std::snprintf(overlayBuf, sizeof(overlayBuf), "Processed %llu items...",
							static_cast<unsigned long long>(processed));
					else
						std::snprintf(overlayBuf, sizeof(overlayBuf), "Scanning...");
					ImGui::ProgressBar(-1.0f * static_cast<float>(ImGui::GetTime()),
						ImVec2(-1.0f, ImGui::GetFrameHeight()), overlayBuf);
				}

				const bool canCancel = !m_ProjectOpen.Committing
					&& m_ProjectOpen.Stage != ProjectOpenStage::ConfiguringScripts
					&& m_ProjectOpen.Stage != ProjectOpenStage::StartingRuntime
					&& m_ProjectOpen.Stage != ProjectOpenStage::LoadingStartupScene;
				if (canCancel)
				{
					ImGui::Spacing();
					if (ImGui::Button("Cancel"))
						CancelProjectOpen();
				}
			}
		}
		ImGui::End();
		ImGui::PopStyleColor(4);
		ImGui::PopStyleVar(4);
	}

	void EditorLayer::UI_GameNoCameraOverlay()
	{
		// Screen Space Canvas renders directly into Game view and does not require
		// a Camera. Do not cover that preview with the no-camera message.
		if (!m_ActiveScene || m_ActiveScene->HasGameViewRenderSource())
			return;

		ImVec2 imageMin = ImGui::GetItemRectMin();
		ImVec2 imageMax = ImGui::GetItemRectMax();
		ImVec2 imageCenter((imageMin.x + imageMax.x) * 0.5f, (imageMin.y + imageMax.y) * 0.5f);
		const float panelWidth = std::min(520.0f, std::max(300.0f, imageMax.x - imageMin.x - 40.0f));
		const float panelHeight = 112.0f;
		ImVec2 panelMin(imageCenter.x - panelWidth * 0.5f, imageCenter.y - panelHeight * 0.5f);
		ImVec2 panelMax(imageCenter.x + panelWidth * 0.5f, imageCenter.y + panelHeight * 0.5f);

		ImDrawList* draw = ImGui::GetWindowDrawList();
		// Unity's empty Game view uses a soft rounded notification card; keep its
		// larger radius while moving the fill into the reference gray ramp.
		draw->AddRectFilled(panelMin, panelMax, IM_COL32(98, 98, 98, 235), 18.0f);
		draw->AddRect(panelMin, panelMax, IM_COL32(140, 140, 140, 255), 18.0f, 0, 1.0f);

		const char* messageText = "No cameras rendering";
		ImVec2 messageSize = ImGui::CalcTextSize(messageText);
		ImVec2 messagePos(imageCenter.x - messageSize.x * 0.5f, imageCenter.y - messageSize.y * 0.5f);
		draw->AddText(messagePos, IM_COL32(243, 243, 243, 255), messageText);
	}


	void EditorLayer::OpenProjectSettingsPanel()
	{
		if (!m_ShowProjectSettingsPanel || m_ProjectSettings.m_ProjectSettingsDraftProject != m_CurrentProject)
			m_ProjectSettings.LoadProjectSettingsDraft();
		m_ShowProjectSettingsPanel = true;
		m_FocusProjectSettingsPanel = true;
	}


	void EditorLayer::UI_SceneToolbarDragHandle(const char* id, glm::vec2& offset, bool& docked, bool& dragging,
		const ImVec2& handleMin, const ImVec2& handleMax, float tearX, bool canDock)
	{
#include "panels/UI_SceneToolbarDragHandle.inl"
	}
	void EditorLayer::UI_SceneGizmoToolbar()
	{
#include "panels/UI_SceneGizmoToolbar.inl"
	}
	void EditorLayer::UI_SceneGizmoModeToolbarOverlay()
	{
#include "panels/UI_SceneGizmoModeToolbarOverlay.inl"
	}
	void EditorLayer::UI_SceneToolbarDockPreview()
	{
#include "panels/UI_SceneToolbarDockPreview.inl"
	}

	void EditorLayer::UI_SceneOrientationGizmo()
	{
#include "panels/UI_SceneOrientationGizmo.inl"
	}

	bool EditorLayer::IsSceneOrientationGizmoPointerInside() const
	{
		if (m_Is2DMode)
			return false;
		if (m_SceneOrientationGizmoBounds[1].x
				<= m_SceneOrientationGizmoBounds[0].x
			|| m_SceneOrientationGizmoBounds[1].y
				<= m_SceneOrientationGizmoBounds[0].y)
			return false;
		const glm::vec2 mouse{ Input::GetMouseX(), Input::GetMouseY() };
		return mouse.x >= m_SceneOrientationGizmoBounds[0].x
			&& mouse.y >= m_SceneOrientationGizmoBounds[0].y
			&& mouse.x <= m_SceneOrientationGizmoBounds[1].x
			&& mouse.y <= m_SceneOrientationGizmoBounds[1].y;
	}
	void EditorLayer::UI_Toolbar()
	{
		DrawEditorPlayToolbar(m_EditorIcons, m_EditorScene != nullptr, IsSceneRunning(),
			m_SceneState == SceneState::Pause, [this] { OnScenePlay(); },
			[this] { OnSceneStop(); }, [this] { OnScenePause(); }, [this] { OnSceneStep(); },
			[this] { OnSceneRestartFast(); });
	}

}
