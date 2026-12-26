#include "EditorLayer.h"
#include "EditorStartupWindow.h"
#include "EditorPlayToolbar.h"
#include "SceneToolbarDrawing.h"
#include <ImGui/imgui.h>
#include <ImGui/imgui_internal.h>
#include "DocumentCommands.h"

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


namespace TomCat {

	using namespace EditorLayerDetail;

	namespace {
		// Renderer3D stats window keys for the two editor viewports.
		constexpr uint32_t kSceneViewStatsKey = 1;
		constexpr uint32_t kGameViewStatsKey = 2;
	}

	EditorViewportHandles::EditorViewportHandles(EditorViewportState& state, EditorLayer& layer)
        : EditorViewportHandles(state, EditorViewportContext{
            layer.m_ActiveScene, layer.m_EditorCamera, layer.m_SceneHierarchyPanel,
            layer.m_EditorIcons, layer.m_ViewportBounds, layer.m_GizmoType,
            [&layer] { return layer.m_SceneState == EditorLayer::SceneState::Edit; },
            [&layer] { return layer.m_GizmoPivotMode == EditorLayer::GizmoPivotMode::Pivot; },
            [&layer] { return layer.m_GizmoSpaceMode == EditorLayer::GizmoSpaceMode::Local; },
            [&layer] { return layer.m_ViewportCanvasHovered; },
            [&layer] { return layer.IsSceneOrientationGizmoPointerInside(); },
            [&layer] { return layer.m_SceneHistory.HasActiveTransaction(); },
            [&layer](const char* label) { layer.BeginSceneTransaction(label); },
            [&layer] { layer.UpdateSceneTransaction(); },
            [&layer] { layer.CommitSceneTransaction(); },
            [&layer] { layer.FocusEditorPanel("Scene", layer.m_ShowScenePanel); } }) {}

	EditorLayer::EditorLayer(std::filesystem::path startupProjectPath)
		: Layer("EditorLayer"),
		  m_StartupProjectPath(std::move(startupProjectPath)),
		  m_Viewport(m_ViewportState, *this), m_Build(m_BuildState, *this),
		  m_ProjectSettings(*this)
	{
		m_CurrentProject = ProjectManager::Get().GetActiveProject();
		if (m_CurrentProject)
			m_Is2DMode = m_CurrentProject->GetConfig().Template == "2D";
	}

	void EditorLayer::OnAttach()
	{
        std::string automationError;
        if (!m_AutomationServer.StartFromEnvironment(automationError))
            TC_Core_Error("{0}", automationError);
		TC_PROFILE_FUNCTION();
		// ImGui's manual persistence signal is consumed by SaveEditorLayoutIfNeeded.
		// A short debounce keeps layout changes safe without writing every frame.
		ImGui::GetIO().IniSavingRate = 1.0f;

		m_EditorIcons = CreateRef<EditorIconSet>();
        g_EditorVisualIcons=m_EditorIcons;
		if (!m_EditorIcons->Load())
			TC_Core_Warn("One or more editor icons could not be loaded");
		m_SceneHierarchyPanel.SetIcons(m_EditorIcons);
        m_SceneHierarchyPanel.SetTerrainTools([this]() -> Entity {
            if(!m_CurrentProject || !m_ActiveScene || m_SceneState!=SceneState::Edit) return {};
            auto entity=m_Surface.Create(*m_ActiveScene,m_CurrentProject->GetAssetPath());
            if(!entity) {
                m_ConsolePanel.Push(ConsoleMessageSeverity::Error,m_Surface.Error(),"Terrain");
                FocusEditorPanel("Console",m_ShowConsolePanel);
                return {};
            }
            m_Is2DMode=false;
            m_EditorCamera.Set2DMode(false);
            m_EditorCamera.Reset3DView();
            m_ShowInspectorPanel=true;
            FocusEditorPanel("Scene",m_ShowScenePanel);
            return entity;
        },[this](Entity entity) {
            return m_Surface.Inspector(entity,m_SceneState==SceneState::Edit && !m_Is2DMode
                && entity==m_SceneHierarchyPanel.GetSelectedEntity());
        });
		m_SceneHierarchyPanel.SetProject(m_CurrentProject);
		m_SceneHierarchyPanel.SetScriptMetadataRevisionProvider([this] { return m_ScriptMetadata.GetRevision(); });
        m_SceneHierarchyPanel.SetScriptMetadataProvider([this](AssetHandle handle)
		{
			return m_ScriptMetadata.Find(handle);
		});
		m_ContentBrowserPanel.SetIcons(m_EditorIcons);
        m_ContentBrowserPanel.SetScriptMetadataProvider([this](AssetHandle handle) { return m_ScriptMetadata.Find(handle); });
        m_ContentBrowserPanel.SetDataAssetTypesProvider([this]() { return m_ScriptMetadata.GetDataAssets(); });
        m_ContentBrowserPanel.SetAssetSelectionCallback([this](const std::filesystem::path& path) {
            m_SceneHierarchyPanel.SetAssetSelection(path);
            if (!path.empty()) m_ShowInspectorPanel = true;
        });
        m_ContentBrowserPanel.SetInspectReferencesCallback([this](AssetHandle handle) {
            m_ReferenceViewerPanel.InspectAsset(handle);
            FocusEditorPanel("Reference Viewer", m_ShowReferenceViewerPanel);
        });
        RegisterCommandPaletteCommands();
        m_SceneHierarchyPanel.SetAssetInspectorRenderer([this](const std::filesystem::path& path) {
            m_ContentBrowserPanel.DrawAssetInspector(path);
        });
		m_ContentBrowserPanel.SetActiveScenePath(m_EditorScenePath);
		Scripting::SetScriptDiagnosticSink([this](const Scripting::ScriptDiagnostic& diagnostic)
		{
			ConsoleMessage message;
			message.Source = "C# Runtime";
			message.File = diagnostic.File;
			message.Line = diagnostic.Line;
			message.Column = diagnostic.Column;
			switch (diagnostic.Severity)
			{
				case Scripting::ScriptDiagnosticSeverity::Info:
					message.Severity = ConsoleMessageSeverity::Info;
					break;
				case Scripting::ScriptDiagnosticSeverity::Warning:
					message.Severity = ConsoleMessageSeverity::Warning;
					break;
				case Scripting::ScriptDiagnosticSeverity::Error:
					message.Severity = ConsoleMessageSeverity::Error;
					break;
			}
			const size_t stackStart = diagnostic.Message.find('\n');
			if (stackStart == std::string::npos)
				message.Text = diagnostic.Message;
			else
			{
				message.Text = diagnostic.Message.substr(0, stackStart);
				if (!message.Text.empty() && message.Text.back() == '\r')
					message.Text.pop_back();
				message.StackTrace = diagnostic.Message.substr(stackStart + 1);
			}
			m_ConsolePanel.Push(std::move(message));
		});

		m_ScriptCompiler.SetDiagnosticCallback([this](const ScriptCompilerDiagnostic& diagnostic)
		{
			ConsoleMessage message;
			message.Source = "C# Compiler";
			message.Code = diagnostic.Code;
			message.Text = diagnostic.Message;
			message.File = diagnostic.File;
			message.Line = diagnostic.Line;
			message.Column = diagnostic.Column;
			switch (diagnostic.Level)
			{
				case ScriptCompilerDiagnostic::Severity::Info:
					message.Severity = ConsoleMessageSeverity::Info;
					break;
				case ScriptCompilerDiagnostic::Severity::Warning:
					message.Severity = ConsoleMessageSeverity::Warning;
					break;
				case ScriptCompilerDiagnostic::Severity::Error:
					message.Severity = ConsoleMessageSeverity::Error;
					break;
			}
			m_ConsolePanel.Push(std::move(message));
		});
		if (m_CurrentProject && m_ScriptCompiler.Configure(m_CurrentProject))
		{
			ResetScriptCompileTracking();
			if (m_ScriptCompiler.IsCurrentSourceBuilt())
				PrepareManagedRuntime();
		}

		FramebufferSpecification fbSpec;
		fbSpec.Attachments = { Framebuffer::SceneColorFormat(), FramebufferTextureFormat::RED_INTEGER, FramebufferTextureFormat::Depth };
		fbSpec.Width = 1280;
		fbSpec.Height = 720;
		m_Framebuffer = Framebuffer::Create(fbSpec);
		m_GameFramebuffer = Framebuffer::Create(fbSpec);

		// The packaged root file is a read-only baseline. The selected writable
		// layout is global in no-project mode and project-local otherwise.
		LoadImGuiSettings(GetDefaultEditorLayoutPath());
        if(!LoadImGuiSettings(GetEditorLayoutPath(m_CurrentProject))) m_LayoutRequest=1;

		LoadSceneToolbarLayout();
		LoadEditorPanelLayout();

		m_EditorCamera = EditorCamera(30.0f, 1.778f, 0.1f, 1000.0f);
		m_EditorCamera.Set2DMode(m_Is2DMode);

		m_SceneHierarchyPanel.SetSceneLoadCallback([this](AssetHandle handle) {
			const std::filesystem::path path = AssetManager::Get().ResolvePath(handle);
			if (!path.empty())
				OpenScene(path);
		});
		m_ContentBrowserPanel.SetSceneOpenCallback([this](AssetHandle handle) {
			const std::filesystem::path path = AssetManager::Get().ResolvePath(handle);
			if (!path.empty())
				OpenScene(path);
		});
		m_ContentBrowserPanel.SetAuthoringAssetOpenCallback(
			[this](AssetHandle handle, AssetType type)
			{
				if ((type==AssetType::VisualEffect || type==AssetType::ProceduralGraph) && m_CurrentProject)
				{
					m_GameplayTools.Sync(m_CurrentProject->GetAssetPath().parent_path());
					bool effect=type==AssetType::VisualEffect;
					m_GameplayTools.Open(handle,effect);
					FocusEditorPanel(effect?"VFX Graph":"PCG Placement",effect?m_GameplayTools.ShowGraph:m_GameplayTools.ShowPlacement);
					return;
				}
				if (type == AssetType::InputActions && m_CurrentProject)
				{
					m_InputActionsPanel.SetProjectRoot(m_CurrentProject->GetAssetPath().parent_path());
					m_InputActionsPanel.Open(AssetManager::Get().ResolvePath(handle), handle);
					FocusEditorPanel("Input Actions", m_ShowInputActionsPanel);
					return;
				}
				if (DefaultAuthoringToolForAssetType(type).has_value())
				{
					if (m_AssetAuthoringPanel.OpenAsset(handle))
						FocusEditorPanel("Asset Editor", m_ShowAssetEditorPanel);
					return;
				}
				if (!m_SceneHierarchyPanel.OpenAuthoringAsset(handle, type))
					return;
				switch (type)
				{
					case AssetType::AnimationClip:
						FocusEditorPanel("Animation", m_ShowAnimationPanel);
						break;
					case AssetType::AnimationMontage:
						FocusEditorPanel("Montage",m_ShowMontagePanel);
						break;
					case AssetType::Timeline:
						FocusEditorPanel("Timeline",m_ShowTimelinePanel);
						break;
					case AssetType::AnimatorController:
						FocusEditorPanel("Animator", m_ShowAnimatorPanel);
						break;
					case AssetType::TilePalette:
						FocusEditorPanel("Tile Palette", m_ShowTilePalettePanel);
						break;
					default:
						break;
				}
			});
		{
			AssetAuthoringPanel::Callbacks cb;
			cb.LocateInContentBrowser = [this](const std::filesystem::path& path) {
				m_ContentBrowserPanel.RevealAsset(path);
				FocusEditorPanel("Project", m_ShowProjectPanel);
			};
			cb.OpenShaderGraph = [this]() { FocusEditorPanel("Shader Graph", m_ShowShaderGraphPanel); };
			cb.OpenHumanoidAvatar = [this]() { FocusEditorPanel("Humanoid Avatar", m_ShowHumanoidAvatarPanel); };
			cb.OpenAnimator = [this]() { FocusEditorPanel("Animator", m_ShowAnimatorPanel); };
			cb.OpenTimeline = [this]() { FocusEditorPanel("Timeline", m_ShowTimelinePanel); };
			cb.OpenMontageEditor = [this]() { FocusEditorPanel("Montage", m_ShowMontagePanel); };
			cb.ClearSelectedInstanceMaterialOverride = [this](int slotIndex) {
				Entity sel = m_SceneHierarchyPanel.GetSelectedEntity();
				if (!sel || !sel.HasComponent<MeshComponent>()) return false;
				auto& mc = sel.GetComponent<MeshComponent>();
				if (slotIndex >= 0 && static_cast<size_t>(slotIndex) < mc.MaterialSlots.size())
				{
					mc.MaterialSlots[static_cast<size_t>(slotIndex)] = AssetHandle(0);
					CommitImmediateSceneTransaction("Clear Material Slot Override");
					return true;
				}
				return false;
			};
			cb.CreateBoneAttachmentOnSelected = [this](const std::string& bonePath, const glm::vec3& localOffset) {
				Entity sel = m_SceneHierarchyPanel.GetSelectedEntity();
				if (!sel) return false;
				auto& ba = sel.HasComponent<BoneAttachmentComponent>()
					? sel.GetComponent<BoneAttachmentComponent>()
					: sel.AddComponent<BoneAttachmentComponent>();
				const auto slash = bonePath.rfind('/');
				ba.Bone = (slash == std::string::npos) ? bonePath : bonePath.substr(slash + 1);
				ba.Offset = localOffset;
				CommitImmediateSceneTransaction("Create Bone Attachment");
				return true;
			};
			m_AssetAuthoringPanel.SetCallbacks(std::move(cb));
		}
		m_SceneHierarchyPanel.SetPrefabCreateCallback([this](Entity entity) {
			return CreatePrefabFromEntity(entity,
				m_ContentBrowserPanel.GetWritableCreationDirectory());
		});
		m_SceneHierarchyPanel.SetPrefabInstantiateCallback(
			[this](AssetHandle handle, Entity parent) {
				std::optional<UUID> parentID;
				if (parent)
					parentID = parent.GetUUID();
				return InstantiatePrefab(handle, parentID, std::nullopt);
			});
		m_SceneHierarchyPanel.SetPrefabActionCallback([this](Entity root, int action, UUID target, UUID component, UUID property) {
            std::string error;
            (void)ApplyPrefabAction(root, action, target, component, property, error);
		});
		m_ContentBrowserPanel.SetEntityPrefabCreateCallback(
			[this](UUID entityID, const std::filesystem::path& directory) {
				Entity entity = m_ActiveScene
					? m_ActiveScene->FindEntityByUUID(entityID) : Entity{};
				return CreatePrefabFromEntity(entity, directory);
			});
		m_ContentBrowserPanel.SetAssetRenamedCallback([this](const std::filesystem::path& oldPath,
			const std::filesystem::path& newPath) {
			const std::filesystem::path previousEditorScenePath = m_EditorScenePath;
			std::filesystem::path relative;
			if (!m_EditorScenePath.empty() && TryGetRelativeWithin(oldPath, m_EditorScenePath, relative))
				m_EditorScenePath = newPath / relative;

			if (m_CurrentProject)
			{
				BuildSettings repaired = m_CurrentProject->GetBuildSettings();
				bool changed = false;
				for (BuildSceneSettings& scene : repaired.Scenes)
				{
					const AssetMetadata* metadata =
						AssetManager::Get().GetRegistry().GetMetadata(scene.Handle);
					if (metadata && !metadata->IsMissing && metadata->Type == AssetType::Scene
						&& metadata->FilePath != scene.PathHint)
					{
						scene.PathHint = metadata->FilePath;
						changed = true;
					}
				}
				if (changed && !m_CurrentProject->SetBuildSettings(repaired))
				{
					m_EditorScenePath = previousEditorScenePath;
					m_ContentBrowserPanel.SetActiveScenePath(m_EditorScenePath);
					m_BuildState.BuildSettingsSucceeded = false;
					m_BuildState.BuildSettingsStatus =
						"Scene move was rejected because BuildSettings.json could not update its PathHints.";
					TC_Core_Error("{0}", m_BuildState.BuildSettingsStatus);
					return false;
				}
				if (changed)
				{
					m_BuildState.BuildSettingsSucceeded = true;
					m_BuildState.BuildSettingsStatus =
						"Updated build-scene PathHints in ProjectSettings/BuildSettings.json.";
				}
			}
			m_ContentBrowserPanel.SetActiveScenePath(m_EditorScenePath);
			return true;
		});
		m_ContentBrowserPanel.SetAssetDeletedCallback([this](const std::filesystem::path& deletedPath) {
			std::filesystem::path relative;
			if (!m_EditorScenePath.empty() && TryGetRelativeWithin(deletedPath, m_EditorScenePath, relative))
			{
				m_EditorScenePath.clear();
				m_ContentBrowserPanel.SetActiveScenePath({});
				m_SceneHistory.InvalidateSavedState();
			}
			if (m_CurrentProject)
			{
				for (const BuildSceneSettings& scene : m_CurrentProject->GetBuildSettings().Scenes)
				{
					const std::filesystem::path hintedPath =
						m_CurrentProject->GetAssetPath() / scene.PathHint;
					if (!scene.PathHint.empty()
						&& TryGetRelativeWithin(deletedPath, hintedPath, relative))
					{
						m_BuildState.BuildSettingsSucceeded = false;
						m_BuildState.BuildSettingsStatus = "Build Scene is now missing: "
							+ PathToUTF8(scene.PathHint)
							+ ". Its stable Handle and last PathHint were preserved.";
						TC_Warn("{0}", m_BuildState.BuildSettingsStatus);
					}
				}
			}
			// Sprite handles deliberately survive deletion. AssetManager resolves
			// them to the shared missing-resource texture until the asset is restored.
		});

		m_SceneHierarchyPanel.SetSpriteCreateCallback([this](AssetHandle handle) {
			if (!m_ActiveScene)
				return;
			const BuiltInSpriteAsset* builtIn = FindBuiltInSpriteAsset(handle);
			const AssetMetadata* metadata = builtIn ? nullptr
				: AssetManager::Get().GetRegistry().GetMetadata(handle);
			if (!builtIn && (!metadata || metadata->Type != AssetType::Texture2D))
				return;
			const std::string fileName = builtIn ? std::string(builtIn->Name)
				: PathToUTF8(metadata->FilePath.stem());
			auto sprite = m_ActiveScene->CreateEntity(fileName);
			auto& SpriteR = sprite.AddComponent<SpriteRenderer>(glm::vec4{ 1.0f, 1.0f, 1.0f, 1.0f });
			SpriteR.SpriteHandle = handle;
			SpriteR.Sprite = AssetManager::Get().LoadTexture(handle);
			if (m_SceneState == SceneState::Edit)
				CommitImmediateSceneTransaction("Create Sprite");
		});
		m_SceneHierarchyPanel.SetScriptOpenCallback([this](AssetHandle handle) {
			m_ContentBrowserPanel.OpenDiagnosticSource(AssetManager::Get().GetRegistry().GetFileSystemPath(handle));
		});
		m_SceneHierarchyPanel.SetAssetRevealCallback([this](AssetHandle handle) {
			if (FindBuiltInSpriteAsset(handle))
			{
				m_ContentBrowserPanel.RevealAsset(GetBuiltInSpriteAssetPath(handle));
				FocusEditorPanel("Project", m_ShowProjectPanel);
				return;
			}
			AssetRegistry& registry = AssetManager::Get().GetRegistry();
			const AssetMetadata* metadata = registry.GetMetadata(handle);
			if (!metadata)
			{
				const AssetSubAsset* subAsset = nullptr;
				metadata = registry.GetSubAssetOwner(handle, &subAsset);
			}
			if (!metadata || metadata->IsMissing)
				return;
			m_ContentBrowserPanel.RevealAsset(
				(registry.GetAssetDirectory() / metadata->FilePath).lexically_normal());
			FocusEditorPanel("Project", m_ShowProjectPanel);
		});
		m_SceneHierarchyPanel.SetSceneModifiedCallback(
			[this](SceneHierarchyPanel::SceneModificationPhase phase) {
			OnSceneModified(phase);
		});
		AssetManager::Get().SetLiveReferenceProvider([this](AssetHandle handle) {
			std::vector<AssetReference> references;
			if (m_EditorScene)
				references = m_EditorScene->FindAssetReferences(handle);
			AssetHandle sceneHandle(0);
			if (!m_EditorScenePath.empty())
			{
				if (const AssetMetadata* metadata =
					AssetManager::Get().GetRegistry().GetMetadata(m_EditorScenePath))
					sceneHandle = metadata->Handle;
			}
			for (AssetReference& reference : references)
			{
				reference.ReferencingAsset = sceneHandle;
				reference.FilePath = m_EditorScenePath.empty()
					? std::filesystem::path("<Unsaved Scene>") : m_EditorScenePath;
			}
			return references;
		});

		if (!m_StartupProjectPath.empty())
		{
			EditorStartupWindow::Get().Update(L"正在打开项目");
			const std::filesystem::path startup =
				std::move(m_StartupProjectPath);
			m_StartupProjectPath.clear();
			if (!OpenProject(startup, true))
			{
				std::string reason = "Could not open project: " + PathToUTF8(startup);
                const auto messages = m_ConsolePanel.Snapshot();
                for (auto it = messages.rbegin(); it != messages.rend(); ++it)
                    if (it->Severity == ConsoleMessageSeverity::Error) { reason += "\n" + it->Text; break; }
                throw std::runtime_error(reason);
			}
		}
		else if (m_CurrentProject)
		{
			std::string lockError;
			EditorProjectLock startupLock;
			if (startupLock.Acquire(m_CurrentProject->GetProjectPath(),
				lockError) == ProjectLockAcquireResult::Acquired)
			{
				m_ProjectLock = std::move(startupLock);
				std::string recoveryError;
				if (!m_RecoveryService.Configure(
					m_CurrentProject->GetProjectPath(), recoveryError))
					TC_Core_Warn("Editor recovery is unavailable: {0}",
						recoveryError);
				OpenProjectStartScene();
			}
			else
				TC_Core_Error("Project opened without a write lock: {0}",
					lockError);
		}
		else
		{
			std::string recoveryError;
			if (!m_RecoveryService.Configure({}, recoveryError))
				TC_Core_Warn("Editor recovery is unavailable: {0}",
					recoveryError);
			NewScene();
			m_SceneHistory.MarkSaved();
		}
	}

	void EditorLayer::OnDetach()
	{
        m_AssetAuthoringPanel.Shutdown();
        m_TerrainPanel.Voxel={};
        m_Surface={};
        m_AutomationServer.Stop();
        m_AutomationJobs.Shutdown();
        m_AutomationTransaction.Reset();
        for (auto voice : m_AutomationAudioVoices) AudioEngine::Get().DestroyVoice(voice);
        m_AutomationAudioVoices.clear();
		Scripting::ScriptEngine::Get().SetInputEnabled(true);
		TC_PROFILE_FUNCTION();
		RestorePanelLayoutBeforePersistence();
		CancelProjectOpen();
		if (m_ProjectOpen.WorkerFuture.valid())
		{
			try { (void)m_ProjectOpen.WorkerFuture.get(); }
			catch (...) {}
		}
		if (IsSceneRunning())
			OnSceneStop();
		CancelPlayPreparation();
		CommitSceneTransaction();
		std::string recoveryError;
		if (!m_RecoveryService.Flush(recoveryError))
			TC_Core_Warn("Editor recovery flush failed: {0}", recoveryError);

		if (m_CurrentProject)
			m_ContentBrowserPanel.Serialize();

		// ImGui-managed state and custom panel sections share either the global
		// no-project layout or the active project's UserSettings/imgui.ini.
		SaveImGuiSettingsPreservingCustomSections(GetEditorLayoutPath(m_CurrentProject));
		SaveEditorPanelLayout();
		m_ContentBrowserPanel.SaveLayoutSetting();
		SaveSceneToolbarLayout();
		m_SceneHierarchyPanel.SetScriptMetadataProvider({});
		m_ScriptMetadata.Clear();
		Scripting::SetScriptDiagnosticSink({});
		Scripting::ScriptEngine::Get().SetRuntime({});
		m_ScriptCompiler.Reset();
		AssetManager::Get().SetLiveReferenceProvider({});
		AssetManager::Get().Shutdown();
		m_ProjectLock.Release();
	}

	void EditorLayer::OnUpdate(Timestep ts)
	{
		TC_PROFILE_FUNCTION();
		if (m_PendingProjectOpen)
		{
			CancelPlayPreparation();
			auto open = std::exchange(m_PendingProjectOpen, {});
			open();
		}
		TickProjectOpen();
		m_SceneHierarchyPanel.SetScriptMetadataPending(
			IsProjectOpenInProgress() || m_ScriptCompiler.IsCompileInProgress());
		if (m_PlayPrep.Active)
			TickPlayPreparation();
		if (m_SceneState == SceneState::Edit && !m_SceneHistory.HasActiveTransaction()
			&& m_PrefabImportRevision != AssetManager::Get().GetImportRevision())
		{
			m_PrefabImportRevision = AssetManager::Get().GetImportRevision();
			RefreshLinkedPrefabs();
		}
		Window& applicationWindow = Application::Get().GetWindow();
		const float runtimeUIDPIScale = applicationWindow.GetDPIScale();
		const glm::vec2 screenToFramebufferScale{
			applicationWindow.GetScreenToFramebufferScaleX(),
			applicationWindow.GetScreenToFramebufferScaleY() };
		const float safeGameViewScale = std::max(m_GameViewEffectiveScale, 0.01f);
		const glm::vec2 gameScreenToFramebufferScale{ 1.0f / safeGameViewScale };
		const glm::vec2 runtimeUIOrigin = m_ShowGamePanel
			? m_GameViewportBounds[0] : glm::vec2(-1000000.0f);
		if (IsSceneRunning())
			m_RuntimeSceneManager.SetRuntimeUIViewportMetrics(runtimeUIOrigin,
				runtimeUIDPIScale, gameScreenToFramebufferScale);
		else if (m_ActiveScene)
			m_ActiveScene->SetRuntimeUIViewportMetrics(runtimeUIOrigin,
				runtimeUIDPIScale, gameScreenToFramebufferScale);
		UpdateScriptCompilation(ts);

		// Advance the Animation preview outside the ImGui pass. Playback must
		// keep running while the editor is in the foreground, even when the
		// Animation window is not the focused or active dock tab.
		m_SceneHierarchyPanel.UpdateAnimationPreviews(ts.GetSeconds(),
			m_ShowAnimationPanel);

		// Resize Scene Framebuffer
		const uint32_t sceneWidth = ToFramebufferExtent(m_ViewportSize.x,
			screenToFramebufferScale.x);
		const uint32_t sceneHeight = ToFramebufferExtent(m_ViewportSize.y,
			screenToFramebufferScale.y);
		if (FramebufferSpecification spec = m_Framebuffer->GetSpecification();
			sceneWidth > 0 && sceneHeight > 0 &&
			(spec.Width != sceneWidth || spec.Height != sceneHeight))
		{
			if (m_Framebuffer->Resize(sceneWidth, sceneHeight))
				m_EditorCamera.SetViewportSize(static_cast<float>(sceneWidth), static_cast<float>(sceneHeight));
		}

		// Named Game resolutions stay pixel exact. Scale changes only how the
		// framebuffer is presented inside the editor.
		const GameViewResolutionPreset& gameResolution =
			kGameViewResolutions[static_cast<size_t>(std::clamp(
				m_GameViewResolutionIndex, 0,
				static_cast<int>(kGameViewResolutions.size()) - 1))];
		const uint32_t gameWidth = gameResolution.Width > 0
			? gameResolution.Width
			: ToFramebufferExtent(m_GameViewportSize.x,
				screenToFramebufferScale.x);
		const uint32_t gameHeight = gameResolution.Height > 0
			? gameResolution.Height
			: ToFramebufferExtent(m_GameViewportSize.y,
				screenToFramebufferScale.y);
		if (FramebufferSpecification gameSpec = m_GameFramebuffer->GetSpecification();
			gameWidth > 0 && gameHeight > 0 &&
			(gameSpec.Width != gameWidth || gameSpec.Height != gameHeight))
		{
			if (m_GameFramebuffer->Resize(gameWidth, gameHeight))
			{
				if (IsSceneRunning())
					m_RuntimeSceneManager.SetViewportSize(gameWidth, gameHeight);
				else if (m_ActiveScene)
					m_ActiveScene->OnViewportResize(gameWidth, gameHeight);
			}
		}
		const FramebufferSpecification actualGameSpec =
			m_GameFramebuffer->GetSpecification();
		if (m_ActiveScene && gameWidth > 0 && gameHeight > 0
			&& actualGameSpec.Width > 0 && actualGameSpec.Height > 0
			&& (m_ActiveScene->GetViewportWidth() != actualGameSpec.Width
				|| m_ActiveScene->GetViewportHeight() != actualGameSpec.Height))
		{
			// A restored, replaced, or newly started Scene can inherit an already
			// correctly-sized framebuffer. Keep Camera aspect and Canvas layout in
			// sync even when no framebuffer resize event occurs this frame. Read the
			// actual size after Resize so an allocation failure cannot publish a
			// viewport that the Game framebuffer did not reach.
			if (IsSceneRunning())
				m_RuntimeSceneManager.SetViewportSize(actualGameSpec.Width,
					actualGameSpec.Height);
			else
				m_ActiveScene->OnViewportResize(actualGameSpec.Width,
					actualGameSpec.Height);
		}

		// Render Scene View (Editor Camera).  Unity's Scene canvas is one step
		// lighter than the surrounding #383838 panels (#474747); the grid and
		// selection overlays then provide the additional contrast seen in the
		// reference.
		if (!Input::IsWindowFocused() || !m_ShowScenePanel ||
			(m_ViewportCameraDragOwned && !Input::IsMouseButtonPressed(MouseCode(m_CameraDragButton))))
			m_ViewportCameraDragOwned = false;
		m_EditorCamera.OnUpdate(ts, m_ViewportCameraDragOwned && !ImGui::GetIO().WantTextInput &&
			GImGui->OpenPopupStack.empty());
        const auto history = m_SceneHistory.GetCurrentStateId();
        const auto importRevision = AssetManager::Get().GetImportRevision();
        const Entity selected = m_SceneHierarchyPanel.GetSelectedEntity();
        const uint64_t selection = selected ? static_cast<uint64_t>(selected.GetUUID()) : 0;
        const auto viewProjection = m_EditorCamera.GetViewProjection();
        const glm::vec2 sceneRenderSize{sceneWidth, sceneHeight}, gameRenderSize{gameWidth, gameHeight};
        const auto& io = ImGui::GetIO();
        const bool interacting = ImGui::IsAnyItemActive() || io.MouseDown[0] || io.MouseDown[1] || io.MouseDown[2] || io.MouseWheel != 0;
        const bool changed = m_LastRenderedScene != m_ActiveScene.get() || history != m_LastRenderHistory
            || m_LastRenderPublished != AssetManager::Get().GetStreamStats().Published
            || m_LastRenderTexture != AssetManager::Get().GetTextureCacheRevision()
            || importRevision != m_LastRenderImport || selection != m_LastRenderSelection
            || viewProjection != m_LastEditorViewProjection || sceneRenderSize != m_LastSceneRenderSize
            || gameRenderSize != m_LastGameRenderSize || interacting || m_SceneHistory.HasActiveTransaction();
        // Animation, particle previews and custom materials may depend on time
        // even in Edit. The Scene advances those systems inside the redraw, so
        // the viewport has to redraw every frame while they are active.
        const bool animated = m_ShowAnimationPanel || m_SceneHierarchyPanel.IsAnimationPreviewActive()
            || m_ActiveScene->HasEditorAnimatedContent();
        m_LastRenderedScene = m_ActiveScene.get(); m_LastRenderHistory = history;
        m_LastRenderPublished = AssetManager::Get().GetStreamStats().Published;
        m_LastRenderTexture = AssetManager::Get().GetTextureCacheRevision();
        m_LastRenderImport = importRevision; m_LastRenderSelection = selection;
        m_LastEditorViewProjection = viewProjection; m_LastSceneRenderSize = sceneRenderSize; m_LastGameRenderSize = gameRenderSize;
        m_ActiveScene->SetEditorPreviewEntity(UUID(selection));
        m_SceneViewDirty |= changed || animated || IsSceneRunning();
        m_SceneViewDirty |= m_TerrainPanel.Voxel.TakeRedraw();
        m_SceneViewDirty |= m_Surface.Redraw();
        auto preview = m_SceneState==SceneState::Edit ? m_SceneHierarchyPanel.TimelinePreview() : nullptr;
		m_GameViewDirty |= changed || animated || IsSceneRunning() || preview || m_HadTimelinePreview;
		m_HadTimelinePreview = bool(preview);
        const bool sceneVisible = m_ShowScenePanel && m_SceneViewVisible;
        const bool renderGame = m_ShowGamePanel && m_GameViewVisible && m_GameViewDirty;
        if (sceneVisible) {
		Renderer2D::ResetStats();
		// Separate Scene-view 3D stats from the Game window so delayed GPU culling
		// counts are never attributed to the wrong view.
		Renderer3D::ResetStats(kSceneViewStatsKey);
		m_Framebuffer->Bind();
        if (m_SceneViewDirty) {
        TC_PROFILE_SCOPE("Viewport Scene redraw");
		RenderCommand::SetClearColor({ 71.0f / 255.0f, 71.0f / 255.0f, 71.0f / 255.0f, 1 });
		RenderCommand::Clear();
		m_Framebuffer->ClearAttachment(1, -1);

		// Update
		// Scene窗口始终使用EditorCamera渲染；仅 3D 模式渲染天空盒与方向坐标轴
        {
            const EditorMeshPreview* draft=nullptr;
            if(m_SceneState==SceneState::Edit && !m_Is2DMode) {
                draft=m_Surface.Preview(*m_ActiveScene,selected);
                if(!draft) draft=m_TerrainPanel.Voxel.Preview(*m_ActiveScene,selected);
            }
            EditorMeshPreview::Scope terrain(draft);
            m_ActiveScene->OnUpdateEditor(ts, m_EditorCamera.GetRenderView(), !m_Is2DMode, !m_Is2DMode);
        }

		// Editor overlays participate in the same ID attachment as ordinary scene
		// geometry. Submit them before sampling so thin Camera/Canvas outlines and
		// the Camera icon can select their owning Entity.
		m_Viewport.RenderSceneCameraOverlay();
		m_Viewport.RenderSceneCanvasOverlay();
        }

		// Mouse picking for Scene viewport
		m_LastScreenToFramebufferScale = screenToFramebufferScale;
		const bool pickContextChanged = m_LastPickScene != m_ActiveScene.get()
			|| m_LastPickViewportSize.x != sceneWidth
			|| m_LastPickViewportSize.y != sceneHeight;
		const bool pickHistoryChanged = history != m_LastPickHistory;
		if (pickContextChanged || pickHistoryChanged)
		{
			m_LastPickScene = m_ActiveScene.get();
			m_LastPickViewportSize = { sceneWidth, sceneHeight };
			m_LastPickHistory = history;
			InvalidateScenePicking(pickContextChanged);
		}
		auto resolvePickedEntity = [this](int pixelData) -> Entity {
			if (pixelData < 0 || !m_ActiveScene)
				return {};
			const auto entity = static_cast<entt::entity>(pixelData);
			if (!m_ActiveScene->GetRegistry().valid(entity))
				return {};
			return Entity(entity, m_ActiveScene.get());
		};
		AsyncPixelPickResult completedPick{};
		if (m_Framebuffer->TryConsumePixelReadback(completedPick))
		{
			if (completedPick.Valid
				&& completedPick.SceneToken == m_PickSceneToken
				&& completedPick.ViewportWidth == sceneWidth
				&& completedPick.ViewportHeight == sceneHeight
				&& completedPick.RequestSeq >= m_LastHoverPick.RequestSeq)
			{
				m_LastHoverPick = completedPick;
				m_HoveredEntity = resolvePickedEntity(completedPick.Value);
			}
		}

		auto [mx, my] = ImGui::GetMousePos();
		mx -= m_ViewportBounds[0].x;
		my -= m_ViewportBounds[0].y;
		glm::vec2 viewportSize = m_ViewportBounds[1] - m_ViewportBounds[0];
		my = viewportSize.y - my;
		const int mouseX = static_cast<int>(std::floor(
			mx * screenToFramebufferScale.x));
		const int mouseY = static_cast<int>(std::floor(
			my * screenToFramebufferScale.y));

		if (mx >= 0.0f && my >= 0.0f && mx < viewportSize.x
			&& my < viewportSize.y && mouseX >= 0 && mouseY >= 0
			&& mouseX < static_cast<int>(sceneWidth)
			&& mouseY < static_cast<int>(sceneHeight))
		{
			const HoverPickRequestKey key{ mouseX, mouseY, m_PickSceneToken, sceneWidth, sceneHeight };
			const bool requestNeeded = m_SceneViewDirty
				|| key.X != m_LastHoverPickRequest.X || key.Y != m_LastHoverPickRequest.Y
				|| key.SceneToken != m_LastHoverPickRequest.SceneToken
				|| key.Width != m_LastHoverPickRequest.Width || key.Height != m_LastHoverPickRequest.Height;
			if (requestNeeded)
			{
				m_LastHoverPickRequest = key;
				if (!m_Framebuffer->RequestPixelReadback(1, mouseX, mouseY, m_PickSceneToken, ++m_HoverPickSeq))
				{
					int pixelData = m_Framebuffer->ReadPixel(1, mouseX, mouseY);
					m_LastHoverPick = { true, m_HoverPickSeq, m_PickSceneToken, sceneWidth, sceneHeight, mouseX, mouseY, pixelData };
					m_HoveredEntity = resolvePickedEntity(pixelData);
				}
			}
		}
		else
		{
			m_HoveredEntity = {};
			m_LastHoverPick = {};
			m_LastHoverPickRequest = {};
		}
		// Collider editing remains a visual overlay. It intentionally renders after
		// picking so its non-pickable handles cannot erase an Entity ID underneath.
		if (m_SceneViewDirty) m_Viewport.RenderSceneColliderOverlays();
        m_SceneViewDirty = false;
		m_Framebuffer->Unbind();
        } else { m_HoveredEntity = {}; m_SceneViewDirty = true; }

		// Render Game View (Runtime Camera) - Always render runtime camera. Reset
		// here so Game Stats contains no Scene-view draw calls.
		Renderer2D::ResetStats();
		if (renderGame) {
        TC_PROFILE_SCOPE("Viewport Game redraw setup");
        Renderer3D::ResetStats(kGameViewStatsKey);
        m_GameFramebuffer->Bind();

		RenderCommand::SetClearColor({ 0.1f, 0.1f, 0.1f, 1 });
		RenderCommand::Clear();
		m_GameFramebuffer->ClearAttachment(1, -1);
        }

		// Game窗口使用Runtime渲染，背景色由摄像机的BackgroundColor设置
		bool runtimeAdvanced = false;
		if (m_SceneState == SceneState::Play)
		{
			m_ActiveScene->OnUpdateRuntime(ts, renderGame);
			if (!m_AutomationCapturing && m_SceneState==SceneState::Play &&
				m_SceneHierarchyPanel.CheckAnimatorBreakpoint(*m_ActiveScene))
				OnScenePause();
			runtimeAdvanced = true;
		}
		else if (m_SceneState == SceneState::Pause && m_StepRequested)
		{
			m_ActiveScene->OnRuntimeStep(renderGame);
			m_StepRequested = false;
			runtimeAdvanced = true;
		}
		else if (renderGame)
		{
			if (preview)
			{
				preview->OnViewportResize(m_ActiveScene->GetViewportWidth(),m_ActiveScene->GetViewportHeight());
				preview->OnRenderRuntime();
			}
			else m_ActiveScene->OnRenderRuntime();
		}
        if (renderGame) {
            if (m_GameViewStatsVisible) m_LastGame3DStats = Renderer3D::GetStats();
            m_GameFramebuffer->Unbind(); m_GameViewDirty = false;
        }
        if (!m_GameViewVisible) m_GameViewDirty = true;
		if (runtimeAdvanced)
			CommitRuntimeSceneTransition();
	}

	void EditorLayer::UpdateWindowTitle()
	{
		if (m_CurrentProject) EditorStartupWindow::Get().SetProject(UTF8ToPath(m_CurrentProject->GetName()).wstring());
		const std::string projectName = m_CurrentProject && !m_CurrentProject->GetName().empty()
			? m_CurrentProject->GetName() : "TomCat Editor";
		std::string sceneName = "Untitled";
		if (!m_EditorScenePath.empty())
			sceneName = PathToUTF8(m_EditorScenePath.stem());
		else if (m_EditorScene)
		{
			sceneName = m_EditorScene->GetSceneName();
		}
		if (sceneName.empty())
			sceneName = "Untitled";

		const char* rendererName = Renderer::GetAPI() == RendererAPI::API::OpenGL
			? "OpenGL" : (Renderer::GetAPI() == RendererAPI::API::Vulkan ? "Vulkan" : "No Renderer");
		std::string title = projectName + " - " + sceneName;
		if (IsSceneDirty())
			title += '*';
		title += " - Windows (64-bit) - TomCat Editor";
		if (m_CurrentProject && !m_CurrentProject->GetEditorVersion().empty())
		{
			title += ' ';
			title += m_CurrentProject->GetEditorVersion();
		}
		title += " <";
		title += rendererName;
		title += '>';

		if (title == m_LastWindowTitle)
			return;
		Application::Get().GetWindow().SetTitle(title);
		m_LastWindowTitle = std::move(title);
	}

	void EditorLayer::OnBeforeInputCapture()
	{
        m_AutomationJobs.Tick();
        m_AutomationServer.Pump([this](const std::string& request) {
            return ExecuteAutomation(request);
        });
		if (Input::HasAutomationFrame())
        {
            Scripting::ScriptEngine::Get().SetInputEnabled(IsSceneRunning());
            return;
        }
        ImGuiWindow* game = ImGui::FindWindowByName("Game");
		ImGuiWindow* focused = GImGui->NavWindow;
		bool enabled = IsSceneRunning() && m_ShowGamePanel && game && game->WasActive
			&& focused && focused->RootWindow == game->RootWindow
			&& !ImGui::GetIO().WantTextInput && GImGui->OpenPopupStack.empty();
		// Native clicks arrive before ImGui changes NavWindow. Revoke gameplay
		// immediately for a click outside the Game image, including toolbar clicks.
		const auto& frame = Input::GetFrameSnapshot();
		if (std::any_of(frame.MouseButtonsPressed.begin(), frame.MouseButtonsPressed.end(),
			[](bool pressed) { return pressed; }))
		{
			const auto [x, y] = Input::GetMousePosition();
			enabled = enabled && x >= m_GameViewportBounds[0].x && y >= m_GameViewportBounds[0].y
				&& x < m_GameViewportBounds[1].x && y < m_GameViewportBounds[1].y;
		}
		Scripting::ScriptEngine::Get().SetInputEnabled(enabled && !m_InputActionsPanel.Capturing());
	}

	void EditorLayer::OnEvent(Event& e)
	{
		// Scene wheel zoom is consumed once in OnImGuiRender, including input
		// from detached windows that never reaches the native editor event path.
		EventDispatcher dispatcher(e);
		dispatcher.Dispatch<FileDropEvent>([this](FileDropEvent& drop) {
			return m_ContentBrowserPanel.OnFileDrop(drop.Paths, drop.X, drop.Y);
		});
		dispatcher.Dispatch<WindowCloseEvent>(TC_Bind_Event_Fn(EditorLayer::OnWindowClose));
		dispatcher.Dispatch<KeyPressedEvent>(TC_Bind_Event_Fn(EditorLayer::OnKeyPressed));
		dispatcher.Dispatch<MouseButtonPressedEvent>(TC_Bind_Event_Fn(EditorLayer::OnMouseButtonPressed));
		dispatcher.Dispatch<MouseButtonReleasedEvent>(TC_Bind_Event_Fn(EditorLayer::OnMouseButtonReleased));
		// ImGui lets keyboard events reach this layer so editor shortcuts can be
		// resolved first. Preserve its capture contract for any lower layer after
		// that routing decision, including key releases and typed characters.
		if (!e.m_Handled && e.IsInCategory(EventCategoryKeyboard)
			&& ImGui::GetIO().WantCaptureKeyboard)
			e.m_Handled = true;
	}

	bool EditorLayer::OnKeyPressed(KeyPressedEvent& e)
	{
		if (m_ShowInputActionsPanel && m_InputActionsPanel.Capturing()) return true;
		if (m_ViewportCameraDragOwned && !m_EditorCamera.IsOrthographic() &&
			m_CameraDragButton == Mouse::ButtonRight)
		{
			switch (e.GetKeyCode())
			{
				case Key::W: case Key::A: case Key::S: case Key::D:
				case Key::Q: case Key::E: return true;
			}
		}
		const bool popupOpen = ImGui::IsPopupOpen(nullptr,
			ImGuiPopupFlags_AnyPopupId);
		if (e.GetKeyCode() == Key::Escape && e.GetRepeatCount() == 0
			&& !ImGui::GetIO().WantTextInput && !popupOpen
			&& !e.IsControlDown() && !e.IsShiftDown()
			&& !e.IsAltDown() && !e.IsSuperDown()
			&& m_SceneHierarchyPanel.IsEditingCollider())
		{
			m_SceneHierarchyPanel.ClearColliderEditMode();
			m_Viewport.ResetColliderEditState();
			return true;
		}

		const Entity selectedEntity =
			m_SceneHierarchyPanel.GetSelectedEntity();
		EditorShortcutContext context;
		context.KeyCode = e.GetKeyCode();
		context.RepeatCount = e.GetRepeatCount();
		context.Modifiers = e.GetModifiers();
		context.WantsTextInput = ImGui::GetIO().WantTextInput;
		context.PopupOpen = popupOpen;
		context.SceneFocused = m_ViewportFocused && m_ShowScenePanel
			&& ShouldRenderDockPanel("Scene###Scene");
		context.EntityContextFocused = m_ViewportFocused
			|| m_SceneHierarchyPanel.IsHierarchyFocused()
			|| m_SceneHierarchyPanel.IsInspectorFocused();
		context.HasSelection = static_cast<bool>(selectedEntity);
		context.EditingScene = m_SceneState == SceneState::Edit;
		context.TransformDragActive = m_GizmoDragActive
			|| m_ViewportState.UIRectDragActive
			|| m_ViewportState.ActiveColliderHandle != ColliderEditHandle::None;
		context.ViewportCameraNavigation = m_ViewportCameraDragOwned;

		const EditorShortcutAction action = ResolveEditorShortcut(context);
		if ((action==EditorShortcutAction::SaveScene && DocumentCommands::OwnsFocus(true)) ||
			((action==EditorShortcutAction::Undo || action==EditorShortcutAction::Redo) &&
			 DocumentCommands::OwnsFocus(false))) return true;
		switch (action)
		{
			case EditorShortcutAction::OpenCommandPalette:
				m_CommandPalettePanel.Open();
				return true;
			case EditorShortcutAction::PlayProject:
				if (IsSceneRunning())
					OnSceneStop();
				else
					OnScenePlay();
				return true;
			case EditorShortcutAction::PlayIsolatedDocument:
				if (IsSceneRunning())
					OnSceneStop();
				else
					OnScenePlayIsolated();
				return true;
			case EditorShortcutAction::ToggleHideSelection:
				ToggleHideSelection();
				return true;
			case EditorShortcutAction::UnhideAll:
				UnhideAllEditorEntities();
				return true;
			case EditorShortcutAction::ToggleIsolateSelection:
				ToggleIsolateSelection();
				return true;
			case EditorShortcutAction::DropSelectionToGround:
				DropSelectionToGround();
				return true;
			case EditorShortcutAction::MaximizeFocusedPanel:
				ToggleMaximizeFocusedPanel();
				return true;
			case EditorShortcutAction::AlignCameraToView:
				AlignSelectedCameraToView();
				return true;
			case EditorShortcutAction::ToggleScene2D:
				m_Is2DMode = !m_Is2DMode;
				m_EditorCamera.Set2DMode(m_Is2DMode);
				m_SceneViewDirty = true;
				// Persist the switch so the next session opens in the same
				// projection mode instead of falling back to the template.
				SaveSceneViewMode(m_Is2DMode);
				return true;
			case EditorShortcutAction::NewScene:
				NewScene();
				return true;
			case EditorShortcutAction::OpenScene:
				OpenScene();
				return true;
			case EditorShortcutAction::SaveScene:
				SaveScene();
				return true;
			case EditorShortcutAction::SaveSceneAs:
				SaveSceneAs();
				return true;
			case EditorShortcutAction::Undo:
                if((m_ViewportFocused || m_SceneHierarchyPanel.IsInspectorFocused()) && m_Surface.Active()) {m_Surface.History(false);return true;}
                if(m_ViewportFocused && m_TerrainPanel.Voxel.Active()) { m_TerrainPanel.Voxel.History(false); return true; }
                if(m_ViewportFocused && m_ShowFoliagePanel && m_FoliagePanel.Active()) { m_FoliagePanel.History(m_ActiveScene.get(), false); return true; }
				return UndoScene();
			case EditorShortcutAction::Redo:
                if((m_ViewportFocused || m_SceneHierarchyPanel.IsInspectorFocused()) && m_Surface.Active()) {m_Surface.History(true);return true;}
                if(m_ViewportFocused && m_TerrainPanel.Voxel.Active()) { m_TerrainPanel.Voxel.History(true); return true; }
                if(m_ViewportFocused && m_ShowFoliagePanel && m_FoliagePanel.Active()) { m_FoliagePanel.History(m_ActiveScene.get(), true); return true; }
				return RedoScene();
			case EditorShortcutAction::NextWindow:
				CycleEditorPanel(1);
				return true;
			case EditorShortcutAction::PreviousWindow:
				CycleEditorPanel(-1);
				return true;
			case EditorShortcutAction::CutSelection:
			case EditorShortcutAction::CopySelection:
			case EditorShortcutAction::PasteSelection:
			case EditorShortcutAction::DuplicateSelection:
			case EditorShortcutAction::RenameSelection:
			case EditorShortcutAction::DeleteSelection:
			{
				int keyCode = 0;
				bool control = false;
				switch (action)
				{
					case EditorShortcutAction::CutSelection:
						keyCode = Key::X; control = true; break;
					case EditorShortcutAction::CopySelection:
						keyCode = Key::C; control = true; break;
					case EditorShortcutAction::PasteSelection:
						keyCode = Key::V; control = true; break;
					case EditorShortcutAction::DuplicateSelection:
						keyCode = Key::D; control = true; break;
					case EditorShortcutAction::RenameSelection:
						keyCode = Key::F2; break;
					case EditorShortcutAction::DeleteSelection:
						keyCode = Key::Delete; break;
					default:
						break;
				}
				const bool handled =
					m_SceneHierarchyPanel.HandleShortcut(keyCode, control);
				if (handled && m_SceneHierarchyPanel.HasPendingRenameFocus())
					FocusEditorPanel("Hierarchy", m_ShowHierarchyPanel);
				return handled;
			}
			case EditorShortcutAction::ToolNone:
				m_GizmoType = -1;
				return true;
			case EditorShortcutAction::ToolTranslate:
				m_GizmoType = ImGuizmo::OPERATION::TRANSLATE;
				return true;
			case EditorShortcutAction::ToolRotate:
				m_GizmoType = ImGuizmo::OPERATION::ROTATE;
				return true;
			case EditorShortcutAction::ToolScale:
				m_GizmoType = ImGuizmo::OPERATION::SCALE;
				return true;
			case EditorShortcutAction::FrameSelection:
				m_Viewport.FrameSceneEntity(selectedEntity);
				return true;
			case EditorShortcutAction::None:
			default:
				return false;
		}
	}

	bool EditorLayer::OnMouseButtonPressed(MouseButtonPressedEvent& e)
	{
		const int button = e.GetMouseButton();
		const bool altDown = e.IsAltDown();
		const bool altGizmoDuplicate = (button == Mouse::ButtonLeft) && altDown
			&& m_SceneState == SceneState::Edit
			&& m_GizmoType == ImGuizmo::OPERATION::TRANSLATE
			&& m_GizmoHandleHovered;
		const bool cameraButton = button == Mouse::ButtonMiddle || button == Mouse::ButtonRight ||
			(button == Mouse::ButtonLeft && altDown && !altGizmoDuplicate);
		// Native mouse events arrive before this frame's ImGui pass. The cached
		// screen bounds stop all Scene navigation/selection from clicking through
		// the orientation control while its ImGui button handles the same input.
		if (IsSceneOrientationGizmoPointerInside())
			return true;
		// A camera drag starts from the Scene canvas itself.  Requiring the Scene
		// window to already own keyboard focus makes the first middle/right drag a
		// no-op after selecting an entity from Hierarchy or Inspector.
		if (cameraButton && m_ViewportCanvasHovered)
		{
			m_ViewportCameraDragOwned = true;
			m_CameraDragButton = button;
			return true;
		}

		if (e.GetMouseButton() == Mouse::ButtonLeft)
		{
            if (m_ViewportCanvasHovered && m_SceneState == SceneState::Edit &&
				m_ShowTilePalettePanel && m_SceneHierarchyPanel.TileBrushTarget()) return true;
            if(m_ViewportCanvasHovered && m_SceneState==SceneState::Edit && (m_TerrainPanel.Voxel.Active() || m_Surface.Active() || (m_ShowFoliagePanel && m_FoliagePanel.Active()))) return true;
			if (m_ViewportState.UIRectHandleHovered || m_ViewportState.UIRectDragActive)
				return true;
			if (m_ViewportState.ColliderHandleHovered || m_ViewportState.ActiveColliderHandle != ColliderEditHandle::None)
				return true;
			if (m_ViewportCanvasHovered && !m_GizmoHandleHovered
				&& !m_GizmoDragActive && !altDown)
			{
				Entity clickedEntity = m_HoveredEntity;
				if (m_Framebuffer && m_ActiveScene)
				{
					auto [mx, my] = ImGui::GetMousePos();
					mx -= m_ViewportBounds[0].x;
					my -= m_ViewportBounds[0].y;
					const glm::vec2 viewportSize = m_ViewportBounds[1] - m_ViewportBounds[0];
					my = viewportSize.y - my;
					const int clickX = static_cast<int>(std::floor(mx * m_LastScreenToFramebufferScale.x));
					const int clickY = static_cast<int>(std::floor(my * m_LastScreenToFramebufferScale.y));
					const auto& spec = m_Framebuffer->GetSpecification();
					if (mx >= 0.0f && my >= 0.0f && mx < viewportSize.x && my < viewportSize.y
						&& clickX >= 0 && clickY >= 0
						&& clickX < static_cast<int>(spec.Width)
						&& clickY < static_cast<int>(spec.Height))
					{
						const bool exactHover = m_LastHoverPick.Valid
							&& m_LastHoverPick.SceneToken == m_PickSceneToken
							&& m_LastHoverPick.ViewportWidth == spec.Width
							&& m_LastHoverPick.ViewportHeight == spec.Height
							&& m_LastHoverPick.X == clickX
							&& m_LastHoverPick.Y == clickY;
						int pixelData = exactHover ? m_LastHoverPick.Value : -1;
						if (!exactHover)
						{
							m_Framebuffer->Bind();
							pixelData = m_Framebuffer->ReadPixel(1, clickX, clickY);
							m_Framebuffer->Unbind();
							m_LastHoverPick = { true, ++m_HoverPickSeq, m_PickSceneToken, spec.Width, spec.Height, clickX, clickY, pixelData };
						}
						if (pixelData >= 0 && m_ActiveScene->GetRegistry().valid(static_cast<entt::entity>(pixelData)))
							clickedEntity = Entity(static_cast<entt::entity>(pixelData), m_ActiveScene.get());
						else
							clickedEntity = {};
						m_HoveredEntity = clickedEntity;
					}
				}
				m_SceneHierarchyPanel.SetSelectedEntity(clickedEntity);
				return true;
			}
		}
		return false;
	}

	bool EditorLayer::OnMouseButtonReleased(MouseButtonReleasedEvent& e)
	{
		const int button = e.GetMouseButton();
		if (button == Mouse::ButtonLeft && m_ViewportState.ActiveColliderHandle != ColliderEditHandle::None)
		{
			if (m_ViewportState.ColliderTransactionActive)
			{
				m_ViewportState.ColliderTransactionActive = false;
				CommitSceneTransaction();
			}
			m_ViewportState.ActiveColliderHandle = ColliderEditHandle::None;
			return true;
		}
		if (m_ViewportCameraDragOwned && button == m_CameraDragButton)
		{
			m_ViewportCameraDragOwned = false;
			return true;
		}
		return false;
	}

	bool EditorLayer::OnWindowClose(WindowCloseEvent&)
	{
		RequestExit();
		return true;
	}

	void EditorLayer::RegisterCommandPaletteCommands()
	{
		m_CommandPalette.ClearCommands();

		m_CommandPalette.RegisterCommand({
			"file.new_scene", "New Scene", "File", "Ctrl+N",
			[this](std::string& reason) {
				if (IsSceneRunning()) { reason = "Stop Play mode first."; return false; }
				return true;
			},
			[this]() { NewScene(); }
		});
		m_CommandPalette.RegisterCommand({
			"file.save_scene", "Save Scene", "File", "Ctrl+S",
			[this](std::string& reason) {
				if (IsSceneRunning() || !m_EditorScene) { reason = "Requires editable scene."; return false; }
				return true;
			},
			[this]() { SaveScene(); }
		});
		m_CommandPalette.RegisterCommand({
			"play.project", "Play / Stop Project", "Play", "F5",
			[this](std::string& reason) {
				if (!m_EditorScene) { reason = "No active scene."; return false; }
				return true;
			},
			[this]() { if (IsSceneRunning()) OnSceneStop(); else OnScenePlay(); }
		});
		m_CommandPalette.RegisterCommand({
			"play.isolated", "Play / Stop Isolated Document", "Play", "F6",
			[this](std::string& reason) {
				if (!m_EditorScene) { reason = "No active scene."; return false; }
				return true;
			},
			[this]() { if (IsSceneRunning()) OnSceneStop(); else OnScenePlayIsolated(); }
		});
		m_CommandPalette.RegisterCommand({
			"build.player", "Build Player", "Build", "",
			[this](std::string& reason) {
				if (!m_CurrentProject || IsSceneRunning()) { reason = "Open project in Edit mode."; return false; }
				return true;
			},
			[this]() { m_Build.BuildPlayer(false); }
		});
		m_CommandPalette.RegisterCommand({
			"scene.frame_selection", "Frame Selection", "Scene", "F",
			[this](std::string& reason) {
				if (!m_SceneHierarchyPanel.GetSelectedEntity()) { reason = "No entity selected."; return false; }
				return true;
			},
			[this]() {
				if (Entity sel = m_SceneHierarchyPanel.GetSelectedEntity())
					m_Viewport.FrameSceneEntity(sel);
			}
		});
		m_CommandPalette.RegisterCommand({
			"scene.drop_to_ground", "Drop Selection to Ground", "Scene", "End",
			[this](std::string& reason) {
				if (m_SceneState != SceneState::Edit || m_SceneHierarchyPanel.GetEffectiveSelectionUUIDs().empty())
				{
					reason = "Select entities in Edit mode.";
					return false;
				}
				return true;
			},
			[this]() { DropSelectionToGround(); }
		});
		m_CommandPalette.RegisterCommand({
			"scene.toggle_hide", "Toggle Hide Selection", "Scene", "H",
			[this](std::string& reason) {
				if (m_SceneState != SceneState::Edit || m_SceneHierarchyPanel.GetEffectiveSelectionUUIDs().empty())
				{
					reason = "Select entities in Edit mode.";
					return false;
				}
				return true;
			},
			[this]() { ToggleHideSelection(); }
		});
		m_CommandPalette.RegisterCommand({
			"scene.unhide_all", "Unhide All Entities", "Scene", "Shift+H",
			[this](std::string& reason) {
				if (m_SceneState != SceneState::Edit || !m_ActiveScene) { reason = "Requires Edit mode."; return false; }
				return true;
			},
			[this]() { UnhideAllEditorEntities(); }
		});
		m_CommandPalette.RegisterCommand({
			"scene.toggle_isolate", "Toggle Isolate Selection", "Scene", "/",
			[this](std::string& reason) {
				if (m_SceneState != SceneState::Edit || !m_ActiveScene) { reason = "Requires Edit mode."; return false; }
				return true;
			},
			[this]() { ToggleIsolateSelection(); }
		});
		m_CommandPalette.RegisterCommand({
			"scene.align_camera", "Align Selected Camera to View", "Scene", "Ctrl+Shift+F",
			[this](std::string& reason) {
				if (m_SceneState != SceneState::Edit || !m_SceneHierarchyPanel.GetSelectedEntity())
				{
					reason = "Select a Camera or Entity in Edit mode.";
					return false;
				}
				return true;
			},
			[this]() { AlignSelectedCameraToView(); }
		});

		m_CommandPalette.RegisterWindow("window.scene", "Scene", [this]() { FocusEditorPanel("Scene", m_ShowScenePanel); });
		m_CommandPalette.RegisterWindow("window.game", "Game", [this]() { FocusEditorPanel("Game", m_ShowGamePanel); });
		m_CommandPalette.RegisterWindow("window.hierarchy", "Hierarchy", [this]() { FocusEditorPanel("Hierarchy", m_ShowHierarchyPanel); });
		m_CommandPalette.RegisterWindow("window.inspector", "Inspector", [this]() { FocusEditorPanel("Inspector", m_ShowInspectorPanel); });
		m_CommandPalette.RegisterWindow("window.project", "Project", [this]() { FocusEditorPanel("Project", m_ShowProjectPanel); });
		m_CommandPalette.RegisterWindow("window.console", "Console", [this]() { FocusEditorPanel("Console", m_ShowConsolePanel); });
		m_CommandPalette.RegisterWindow("window.profiler", "Profiler", [this]() { FocusEditorPanel("Profiler", m_ShowProfilerPanel); });
		m_CommandPalette.RegisterWindow("window.reference_viewer", "Reference Viewer", [this]() { FocusEditorPanel("Reference Viewer", m_ShowReferenceViewerPanel); });
		m_CommandPalette.RegisterWindow("window.alignment_tools", "Alignment & Distribution", [this]() { FocusEditorPanel("Alignment & Distribution", m_ShowAlignmentToolsPanel); });
		m_CommandPalette.RegisterWindow("window.build_settings", "Build Settings", [this]() { m_ShowBuildSettingsPanel = true; m_FocusBuildSettingsPanel = true; });
		m_CommandPalette.RegisterWindow("window.project_settings", "Project Settings", [this]() { OpenProjectSettingsPanel(); });
	}

	void EditorLayer::ToggleHideSelection()
	{
		if (m_SceneState != SceneState::Edit || !m_ActiveScene)
			return;
		const std::vector<UUID> selection = m_SceneHierarchyPanel.GetEffectiveSelectionUUIDs();
		if (selection.empty())
			return;
		bool anyVisible = false;
		for (UUID id : selection)
		{
			if (Entity e = m_ActiveScene->FindEntityByUUID(id))
			{
				if (!m_ActiveScene->IsEditorHidden(e))
				{
					anyVisible = true;
					break;
				}
			}
		}
		bool changed = false;
		for (UUID id : selection)
		{
			if (Entity e = m_ActiveScene->FindEntityByUUID(id))
				changed |= m_ActiveScene->SetEditorHidden(e, anyVisible);
		}
		if (changed)
		{
			m_SceneViewDirty = true;
			CommitImmediateSceneTransaction(anyVisible ? "Hide Selection" : "Unhide Selection");
		}
	}

	void EditorLayer::UnhideAllEditorEntities()
	{
		if (m_SceneState != SceneState::Edit || !m_ActiveScene)
			return;
		m_IsolationActive = false;
		m_PreIsolationHidden.clear();
		bool changed = false;
		for (UUID id : m_ActiveScene->GetEntityOrder())
		{
			if (Entity e = m_ActiveScene->FindEntityByUUID(id))
			{
				if (m_ActiveScene->IsEditorHidden(e))
					changed |= m_ActiveScene->SetEditorHidden(e, false);
			}
		}
		if (changed)
		{
			m_SceneViewDirty = true;
			CommitImmediateSceneTransaction("Unhide All");
		}
	}

	void EditorLayer::ToggleIsolateSelection()
	{
		if (m_SceneState != SceneState::Edit || !m_ActiveScene)
			return;
		if (m_IsolationActive)
		{
			bool changed = false;
			for (UUID id : m_ActiveScene->GetEntityOrder())
			{
				if (Entity e = m_ActiveScene->FindEntityByUUID(id))
				{
					const bool shouldHide = m_PreIsolationHidden.find(id) != m_PreIsolationHidden.end();
					if (m_ActiveScene->IsEditorHidden(e) != shouldHide)
						changed |= m_ActiveScene->SetEditorHidden(e, shouldHide);
				}
			}
			m_IsolationActive = false;
			m_PreIsolationHidden.clear();
			if (changed)
			{
				m_SceneViewDirty = true;
				CommitImmediateSceneTransaction("Exit Isolate Selection");
			}
			return;
		}

		const std::vector<UUID> selection = m_SceneHierarchyPanel.GetEffectiveSelectionUUIDs();
		if (selection.empty())
			return;

		std::unordered_set<UUID> keepVisible;
		std::function<void(UUID)> addSubtree = [&](UUID id)
		{
			if (!keepVisible.insert(id).second)
				return;
			for (UUID child : m_ActiveScene->GetChildrenUUIDsByUUIDRef(id))
				addSubtree(child);
		};
		for (UUID id : selection)
		{
			addSubtree(id);
			Entity cur = m_ActiveScene->FindEntityByUUID(id);
			while (cur)
			{
				keepVisible.insert(cur.GetUUID());
				cur = m_ActiveScene->GetParent(cur);
			}
		}

		m_PreIsolationHidden.clear();
		bool changed = false;
		for (UUID id : m_ActiveScene->GetEntityOrder())
		{
			Entity e = m_ActiveScene->FindEntityByUUID(id);
			if (!e)
				continue;
			if (m_ActiveScene->IsEditorHidden(e))
				m_PreIsolationHidden.insert(id);
			const bool hide = keepVisible.find(id) == keepVisible.end();
			if (m_ActiveScene->IsEditorHidden(e) != hide)
				changed |= m_ActiveScene->SetEditorHidden(e, hide);
		}
		m_IsolationActive = true;
		if (changed)
		{
			m_SceneViewDirty = true;
			CommitImmediateSceneTransaction("Isolate Selection");
		}
	}

	void EditorLayer::DropSelectionToGround()
	{
		if (m_SceneState != SceneState::Edit || !m_ActiveScene)
			return;
		const std::vector<UUID> selection = m_SceneHierarchyPanel.GetEffectiveSelectionUUIDs();
		if (selection.empty())
			return;
		const GroundDropResult res = EditorAlignmentTools::DropEntitiesToGround(*m_ActiveScene, selection);
		if (res.MovedCount > 0)
		{
			m_SceneViewDirty = true;
			CommitImmediateSceneTransaction("Drop Selection to Ground");
		}
	}

	void EditorLayer::AlignSelectedCameraToView()
	{
		if (m_SceneState != SceneState::Edit || !m_ActiveScene)
			return;
		Entity selected = m_SceneHierarchyPanel.GetSelectedEntity();
		if (!selected || !selected.HasComponent<Transform>())
			return;
		const auto& tc = selected.GetComponent<Transform>();
		const glm::vec3 camPos = m_EditorCamera.GetPosition();
		const glm::vec3 camRot(m_EditorCamera.GetPitch(), m_EditorCamera.GetYaw(), 0.0f);
		if (m_ActiveScene->SetWorldTransform(selected, camPos, camRot, tc._Scale))
		{
			m_SceneViewDirty = true;
			CommitImmediateSceneTransaction("Align Camera to View");
		}
	}

	void EditorLayer::ToggleMaximizeFocusedPanel()
	{
		if (m_PendingPanelMaximizeAction != PanelMaximizeAction::None)
			return;
		if (m_PanelMaximized)
		{
			m_PendingPanelMaximizeAction = PanelMaximizeAction::Restore;
			return;
		}
		if (m_ViewportFocused)
			m_PendingMaximizedPanelWindow = "Scene###Scene";
		else if (m_SceneHierarchyPanel.IsHierarchyFocused())
			m_PendingMaximizedPanelWindow = "Hierarchy";
		else if (m_SceneHierarchyPanel.IsInspectorFocused())
			m_PendingMaximizedPanelWindow = "Inspector";
		else if (m_ContentBrowserPanel.IsFocused())
			m_PendingMaximizedPanelWindow = "Project";
		else
			m_PendingMaximizedPanelWindow = "Scene###Scene";
		m_PendingPanelMaximizeAction = PanelMaximizeAction::Maximize;
	}

	void EditorLayer::OnScenePlayIsolated()
	{
		if (m_SceneState != SceneState::Edit || !m_EditorScene)
			return;
		const std::vector<UUID> selection = m_SceneHierarchyPanel.GetEffectiveSelectionUUIDs();
		IsolatedPrefabTestOptions opts;
		IsolatedPrefabTestSession session;
		if (!selection.empty())
		{
			const Entity primary = m_SceneHierarchyPanel.GetSelectedEntity();
			session = PrefabAuthoringTools::BuildIsolatedTestSceneFromSelection(
				*m_EditorScene, selection, primary ? primary.GetUUID() : UUID(0), opts);
		}
		else
		{
			const std::filesystem::path selectedAsset = m_ContentBrowserPanel.GetSelectedAssetPath();
			if (!selectedAsset.empty() && AssetTypeFromPath(selectedAsset) == AssetType::Prefab)
			{
				PrefabArchive arc;
				std::string loadErr;
				if (!PrefabArchiveCodec::Load(selectedAsset, arc, loadErr))
				{
					m_ShowConsolePanel = true;
					m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
						"F6 Isolated Test failed to load Prefab: " + loadErr, "IsolatedTest");
					return;
				}
				session = PrefabAuthoringTools::BuildIsolatedTestSceneFromArchive(arc, {}, opts);
			}
			else
			{
				OnScenePlay(false);
				return;
			}
		}
		if (!session.Succeeded || !session.TestScene)
		{
			m_ShowConsolePanel = true;
			m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
				"F6 Isolated Test blocked: " + session.Error, "IsolatedTest");
			return;
		}
		if (!PrepareManagedRuntime())
			return;
		if (!m_RuntimeSceneManager.ActivateRuntime())
		{
			m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
				"Isolated Test could not activate SceneManager: " + m_RuntimeSceneManager.GetLastError(), "IsolatedTest");
			return;
		}
		const FramebufferSpecification& gameSpec = m_GameFramebuffer->GetSpecification();
		m_RuntimeSceneManager.SetViewportSize(gameSpec.Width, gameSpec.Height);
		if (!m_RuntimeSceneManager.StartIsolatedTestScene(session.TestScene))
		{
			const std::string err = m_RuntimeSceneManager.GetLastError();
			m_RuntimeSceneManager.Stop();
			m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
				"Isolated Test failed to start: " + err, "IsolatedTest");
			return;
		}
		m_ActiveScene = m_RuntimeSceneManager.GetActiveScene();
		m_SceneState = SceneState::Play;
		m_SceneHierarchyPanel.SetColliderEditingAllowed(false);
		m_SceneHierarchyPanel.SetContext(m_ActiveScene, false, false);
		ResetSceneInteractionState();
		ImGui::SetWindowFocus("Game");
	}

	void EditorLayer::ExportSelectionAsPrefabCopy()
	{
		if (m_SceneState != SceneState::Edit || !m_ActiveScene || !m_CurrentProject)
			return;
		const std::vector<UUID> selection = m_SceneHierarchyPanel.GetEffectiveSelectionUUIDs();
		if (selection.empty())
			return;
		const Entity primary = m_SceneHierarchyPanel.GetSelectedEntity();
		const std::string baseName = (primary && primary.HasComponent<Tag>() && !primary.GetComponent<Tag>()._Tag.empty())
			? primary.GetComponent<Tag>()._Tag : "ExportedSelection";
		std::filesystem::path dir = m_ContentBrowserPanel.GetWritableCreationDirectory();
		if (dir.empty())
			dir = m_CurrentProject->GetAssetPath();
		std::filesystem::path target = dir / (baseName + ".tcprefab");
		for (int suffix = 1; std::filesystem::exists(target) && suffix < 1000; ++suffix)
			target = dir / (baseName + "_" + std::to_string(suffix) + ".tcprefab");

		PrefabMultiExportOptions opts;
		opts.RootName = baseName;
		const PrefabMultiExportResult res = PrefabAuthoringTools::ExportSelectionToPrefabCopy(
			*m_ActiveScene, selection, primary ? primary.GetUUID() : UUID(0), target, opts);
		if (res.Succeeded)
		{
			std::string msg = "Exported Prefab copy: " + target.filename().string();
			if (!res.DiscoveredSlots.empty())
				msg += " (" + std::to_string(res.DiscoveredSlots.size()) + " external dependency slot(s) exposed)";
			ReportPrefabOperation(true, std::move(msg));
		}
		else
		{
			ReportPrefabOperation(false, res.Error);
		}
	}

}
