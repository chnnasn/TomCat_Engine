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

	bool EditorLayer::CaptureSceneArchive(std::string& archive, UUID dirtyEntity) const
	{
		archive.clear();
		if (!m_EditorScene)
			return false;
		std::string error;
		SceneSerializer serializer(m_EditorScene);
		const bool incremental = static_cast<uint64_t>(dirtyEntity) != 0;
		// Descendants serialize world-space TRS, so a parent edit changes them too.
		std::unordered_set<UUID> dirty;
		if (incremental)
		{
			std::vector<UUID> pending{ dirtyEntity };
			while (!pending.empty())
			{
				const UUID current = pending.back();
				pending.pop_back();
				if (!dirty.insert(current).second)
					continue;
				for (UUID child : m_EditorScene->GetChildrenUUIDsByUUIDRef(current))
					pending.push_back(child);
			}
		}
		if (!serializer.SerializeDocumentCached(archive, error, m_HistoryEncodeCache,
			incremental ? &dirty : nullptr))
		{
			TC_Core_Error("Could not capture Scene history: {0}", error);
			return false;
		}
		if (!incremental || ++m_IncrementalArchivesSinceCheck < 16)
			return true;
		// Periodic guard: an Inspector edit that also changed another entity
		// would otherwise leave a stale cached block in every later snapshot.
		m_IncrementalArchivesSinceCheck = 0;
		SceneSerializer::EntityDocumentCache fresh;
		std::string full;
		if (!serializer.SerializeDocumentCached(full, error, fresh, nullptr))
		{
			TC_Core_Error("Could not verify Scene history: {0}", error);
			return false;
		}
		if (full != archive)
		{
			TC_Core_Warn("Scene history cache was stale after an Inspector edit; re-encoded the full Scene");
			archive = std::move(full);
			m_HistoryEncodeCache = std::move(fresh);
		}
		return true;
	}

	void EditorLayer::InitializeSceneHistory(bool isSaved)
	{
		m_GameplayTools.PlacementChanged=false;
		m_PrefabFileEdits.clear();
		CancelSceneTransaction();
		std::string archive;
		if (!CaptureSceneArchive(archive))
			return;
		const Entity selected = m_SceneHierarchyPanel.GetSelectedEntity();
		const uint64_t selectedID =
			selected ? static_cast<uint64_t>(selected.GetUUID()) : 0;
		m_SceneHistory.Reset(std::move(archive), selectedID, isSaved);
		CheckForRecovery();
	}

	void EditorLayer::BeginSceneTransaction(const char* label)
	{
		if (m_SceneState != SceneState::Edit
			|| !m_EditorScene || m_SceneHistory.HasActiveTransaction())
			return;
		const Entity selected = m_SceneHierarchyPanel.GetSelectedEntity();
		m_SceneHistory.SetCurrentSelection(
			selected ? static_cast<uint64_t>(selected.GetUUID()) : 0);
		m_SceneTransactionChanged = false;
		// Inspector edits target the selected entity; everything else (hierarchy
		// commands, gizmos, Prefab operations) may touch several entities.
		m_SceneTransactionEntity = label && std::string_view(label) == "Inspector Edit" && selected
			? selected.GetUUID() : UUID(0);
		m_SceneHistory.BeginTransaction(label ? label : "Scene Edit");
	}

	void EditorLayer::UpdateSceneTransaction()
	{
		if (m_SceneState != SceneState::Edit || !m_EditorScene)
			return;
		if (!m_SceneHistory.HasActiveTransaction())
			BeginSceneTransaction("Scene Edit");
		m_SceneTransactionChanged = m_SceneHistory.HasActiveTransaction();
	}

	void EditorLayer::CommitSceneTransaction()
	{
		if (!m_SceneHistory.HasActiveTransaction())
			return;
		if (m_SceneState != SceneState::Edit || !m_SceneTransactionChanged)
		{
			CancelSceneTransaction();
			return;
		}
		std::string archive;
		const Entity selected = m_SceneHierarchyPanel.GetSelectedEntity();
		// The entity must still be the selection; otherwise encode in full.
		const UUID dirtyEntity = selected && selected.GetUUID() == m_SceneTransactionEntity
			? m_SceneTransactionEntity : UUID(0);
		if (!CaptureSceneArchive(archive, dirtyEntity))
		{
			CancelSceneTransaction();
			return;
		}
		const uint64_t selectedID =
			selected ? static_cast<uint64_t>(selected.GetUUID()) : 0;
		const bool committed =
			m_SceneHistory.CommitTransaction(std::move(archive), selectedID);
		m_SceneTransactionChanged = false;
		if (committed)
			ScheduleCurrentSceneAutosave();
	}

	void EditorLayer::CommitImmediateSceneTransaction(const char* label)
	{
		if (m_SceneState != SceneState::Edit || !m_EditorScene)
			return;
		if (m_SceneHistory.HasActiveTransaction())
			CommitSceneTransaction();
		BeginSceneTransaction(label);
		UpdateSceneTransaction();
		CommitSceneTransaction();
	}

	void EditorLayer::CancelSceneTransaction()
	{
		m_SceneHistory.CancelTransaction();
		m_SceneTransactionChanged = false;
		m_GizmoTransactionActive = false;
		m_ViewportState.ColliderTransactionActive = false;
	}

	void EditorLayer::OnSceneModified(
		SceneHierarchyPanel::SceneModificationPhase phase)
	{
		if (m_SceneState != SceneState::Edit)
		{
			if (m_ActiveScene && m_ActiveScene->IsRuntimeRunning())
				m_ActiveScene->NotifyRuntimeComponentEdited();
			return;
		}
		switch (phase)
		{
			case SceneHierarchyPanel::SceneModificationPhase::Begin:
				BeginSceneTransaction("Inspector Edit");
				break;
			case SceneHierarchyPanel::SceneModificationPhase::Update:
				UpdateSceneTransaction();
				break;
			case SceneHierarchyPanel::SceneModificationPhase::Commit:
				CommitSceneTransaction();
				break;
			case SceneHierarchyPanel::SceneModificationPhase::Instant:
				CommitImmediateSceneTransaction("Scene Command");
				break;
			case SceneHierarchyPanel::SceneModificationPhase::Cancel:
				CancelSceneTransaction();
				break;
		}
	}

	bool EditorLayer::ApplyHistorySnapshot(
		const SceneHistory::Snapshot& snapshot)
	{
		if (m_SceneState != SceneState::Edit || !snapshot.Archive)
			return false;
		const std::vector<uint8_t> bytes(snapshot.Archive->begin(),
			snapshot.Archive->end());
		Ref<Scene> restored = CreateRef<Scene>();
		const std::filesystem::path diagnosticPath = m_EditorScenePath.empty()
			? std::filesystem::path("<Editor History>")
			: m_EditorScenePath;
		if (!SceneArchiveCodec::Decode(bytes, restored, diagnosticPath, true))
		{
			TC_Core_Error("Scene history snapshot could not be decoded");
			return false;
		}

		// Apply edits span the Scene and a template file. Restore both only if the
		// asset still matches our transaction; concurrent disk edits remain intact.
		const auto currentState = m_SceneHistory.GetCurrentStateId();
		for (const auto& edit : m_PrefabFileEdits)
		{
			const bool undo = currentState == edit.AfterState && snapshot.Id == edit.BeforeState;
			const bool redo = currentState == edit.BeforeState && snapshot.Id == edit.AfterState;
			if (!undo && !redo) continue;
			const auto path = AssetManager::Get().GetRegistry().GetFileSystemPath(edit.Asset);
			std::ifstream input(path, std::ios::binary);
			const std::string actual((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
			input.close();
			const auto& expected = undo ? edit.After : edit.Before;
			const auto& replacement = undo ? edit.Before : edit.After;
			if (actual != expected)
			{
				ReportPrefabOperation(false, "Cannot restore Apply history: the template was changed outside this transaction.");
				return false;
			}
			std::string error;
			if (!FileSystem::WriteFileAtomically(path, replacement, error))
			{
				ReportPrefabOperation(false, error);
				return false;
			}
			if (AssetManager::Get().ImportAsset(path) != edit.Asset)
			{
				std::string message = "Could not refresh the template while restoring Apply history.";
				std::string rollbackError;
				if (!FileSystem::WriteFileAtomically(path, expected, rollbackError))
					message += " Template rollback failed: " + rollbackError
						+ ". The template file may no longer match the unchanged Scene.";
				else if (AssetManager::Get().ImportAsset(path) != edit.Asset)
					message += " Original template bytes were restored, but their asset registration could not be refreshed.";
				else
					message += " The original template and asset registration were restored; Scene history was not changed.";
				ReportPrefabOperation(false, message);
				return false;
			}
			break;
		}
		m_EditorScene = restored;
		m_ActiveScene = restored;
		ResizeSceneForGameView(restored);
		m_SceneHierarchyPanel.ResetForSceneReplacement(restored, UUID(snapshot.SelectedEntity));
		ResetSceneInteractionState();
		return true;
	}

	bool EditorLayer::UndoScene()
	{
		if (m_SceneState != SceneState::Edit)
			return false;
		if (m_SceneHistory.HasActiveTransaction())
			CommitSceneTransaction();
		std::string recoveryError;
		const bool restored =
			m_RecoveryService.RestoreHistoryAndScheduleAutosave(
				m_SceneHistory,
				EditorRecoveryService::HistoryDirection::Undo,
			[this](const SceneHistory::Snapshot& snapshot)
			{
				return ApplyHistorySnapshot(snapshot);
			}, m_EditorScenePath, recoveryError);
		if (!recoveryError.empty())
			TC_Core_Warn(
				"Undo completed but recovery autosave was not scheduled: {0}",
				recoveryError);
		return restored;
	}

	bool EditorLayer::RedoScene()
	{
		if (m_SceneState != SceneState::Edit)
			return false;
		if (m_SceneHistory.HasActiveTransaction())
			CommitSceneTransaction();
		std::string recoveryError;
		const bool restored =
			m_RecoveryService.RestoreHistoryAndScheduleAutosave(
				m_SceneHistory,
				EditorRecoveryService::HistoryDirection::Redo,
			[this](const SceneHistory::Snapshot& snapshot)
			{
				return ApplyHistorySnapshot(snapshot);
			}, m_EditorScenePath, recoveryError);
		if (!recoveryError.empty())
			TC_Core_Warn(
				"Redo completed but recovery autosave was not scheduled: {0}",
				recoveryError);
		return restored;
	}

	void EditorLayer::MarkCurrentSceneSaved()
	{
		std::string archive;
		if (!CaptureSceneArchive(archive))
		{
			m_SceneHistory.InvalidateSavedState();
			return;
		}
		const Entity selected = m_SceneHierarchyPanel.GetSelectedEntity();
		const uint64_t selectedID =
			selected ? static_cast<uint64_t>(selected.GetUUID()) : 0;
		if (!m_SceneHistory.RefreshCurrentSnapshot(
			std::move(archive), selectedID))
		{
			m_SceneHistory.InvalidateSavedState();
			return;
		}
		m_SceneHistory.MarkSaved();
		// Keep tracking this scene through undo/redo. The HLOD input hash skips unchanged clusters.
		if (m_CurrentProject && m_GameplayTools.PlacementChanged) {
			m_WorldPartitionPanel.SetProjectRoot(m_CurrentProject->GetAssetPath().parent_path());
			auto handle=GetSavedEditorSceneHandle();
			if (!uint64_t(handle)) handle=AssetManager::Get().ImportAsset(m_EditorScenePath);
			std::string message;
			bool ok=m_WorldPartitionPanel.RebuildPlacement(*m_EditorScene,handle,message);
			if (!ok) {
				m_ConsolePanel.Push(ConsoleMessageSeverity::Error,message,"PCG HLOD");
				FocusEditorPanel("Console",m_ShowConsolePanel);
			}
		}
		std::string recoveryError;
		if (!m_RecoveryService.RemoveRecovery(
			m_EditorScenePath, recoveryError))
			TC_Core_Warn("Could not clear saved Scene recovery: {0}",
				recoveryError);
	}

	void EditorLayer::ScheduleCurrentSceneAutosave()
	{
		const SceneHistory::Snapshot* snapshot =
			m_SceneHistory.GetCurrentSnapshot();
		if (!snapshot || !snapshot->Archive
			|| m_RecoveryService.GetAutosaveDirectory().empty())
			return;
		std::string error;
		if (!m_RecoveryService.ScheduleAutosave(m_EditorScenePath,
			snapshot->Id, snapshot->SelectedEntity, snapshot->Archive, error))
			TC_Core_Warn("Scene autosave was not scheduled: {0}", error);
	}

	void EditorLayer::CheckForRecovery()
	{
		m_PendingRecovery.reset();
		m_OpenRecoveryModal = false;
		if (m_RecoveryService.GetAutosaveDirectory().empty())
			return;
		std::string error;
		auto recovery =
			m_RecoveryService.FindRecovery(m_EditorScenePath, error);
		if (!error.empty())
		{
			TC_Core_Warn("Could not inspect Scene recovery: {0}", error);
			return;
		}
		if (recovery)
		{
			m_PendingRecovery = std::move(*recovery);
			m_OpenRecoveryModal = true;
		}
	}

	bool EditorLayer::RestorePendingRecovery()
	{
		if (!m_PendingRecovery || !m_PendingRecovery->Archive)
			return false;
		if (m_SceneHistory.HasActiveTransaction())
			CommitSceneTransaction();
		const SceneHistory::Snapshot* current =
			m_SceneHistory.GetCurrentSnapshot();
		if (!current || !current->Archive)
			return false;
		const Entity previousSelection =
			m_SceneHierarchyPanel.GetSelectedEntity();
		m_SceneHistory.SetCurrentSelection(previousSelection
			? static_cast<uint64_t>(previousSelection.GetUUID()) : 0);
		const bool wasDifferent =
			*current->Archive != *m_PendingRecovery->Archive;
		SceneHistory::Snapshot recovered;
		recovered.Archive = m_PendingRecovery->Archive;
		recovered.SelectedEntity = m_PendingRecovery->SelectedEntity;
		recovered.Label = "Recovered Autosave";
		if (!ApplyHistorySnapshot(recovered))
			return false;
		if (wasDifferent)
		{
			if (!m_SceneHistory.BeginTransaction("Recover Autosave"))
				return false;
			const bool committed = m_SceneHistory.CommitTransaction(
				*recovered.Archive, recovered.SelectedEntity);
			m_SceneTransactionChanged = false;
			if (committed)
				ScheduleCurrentSceneAutosave();
		}
		else
		{
			CancelSceneTransaction();
			m_SceneHistory.InvalidateSavedState();
		}
		return true;
	}

	void EditorLayer::NewScene()
	{
		if (m_SceneHistory.HasActiveTransaction())
			CommitSceneTransaction();
		if (IsSceneDirty() && !m_BypassUnsavedCheck)
		{
			RequestDestructiveAction([this]() {
				NewScene();
				return true;
			});
			return;
		}
		if (IsSceneRunning())
			OnSceneStop();
		m_EditorScene = CreateRef<Scene>();
		m_EditorScene->SetSceneName("Untitled");
		m_Is2DMode = m_CurrentProject && m_CurrentProject->GetConfig().Template == "2D";
		m_EditorCamera.Set2DMode(m_Is2DMode);
		m_EditorCamera.Reset3DView();
		m_ActiveScene = m_EditorScene;
		AddDefaultMainCamera();
		ResizeSceneForGameView(m_ActiveScene);
		m_SceneHierarchyPanel.SetContext(m_ActiveScene);
		m_SceneHierarchyPanel.SetSelectedEntity({});

		m_EditorScenePath = std::filesystem::path();
		m_ContentBrowserPanel.SetActiveScenePath({});
		ResetSceneInteractionState();
		InitializeSceneHistory(false);
	}

	void EditorLayer::AddDefaultMainCamera()
	{
		if (!m_ActiveScene)
			return;

		Entity mainCamera = m_ActiveScene->CreateEntity("MainCamera");
		auto& camera = mainCamera.AddComponent<C_Camera>();
		const bool is2DProject = m_CurrentProject && m_CurrentProject->GetConfig().Template == "2D";
		if (is2DProject)
		{
			camera._Camera.SetOrthographic(10.0f, 0.0f, 1000.0f);
		}
		else
		{
			camera._Camera.SetPerspective(glm::radians(45.0f), 0.01f, 1000.0f);
			Entity sun = m_ActiveScene->CreateEntity("Directional Light");
			sun.AddComponent<Light3D>().Type = 0;
			auto& sunTransform = sun.GetComponent<Transform>();
			sunTransform._LocalRotation = glm::radians(glm::vec3(55.0f, -30.0f, 0.0f));
			sunTransform._Rotation = sunTransform._LocalRotation;

			Entity environment = m_ActiveScene->CreateEntity("Environment");
			environment.AddComponent<Environment3D>().ShowSky = true;
		}
	}

	bool EditorLayer::OpenProjectStartScene()
	{
		if (!m_CurrentProject)
			return false;
		const AssetHandle entrySceneHandle =
			m_CurrentProject->GetBuildSettings().EntrySceneHandle;
		if (static_cast<uint64_t>(entrySceneHandle) == 0)
		{
			TC_Core_Error("Project has no Entry Scene in BuildSettings.json");
			NewScene();
			return false;
		}

		std::filesystem::path entryScene;
		const AssetMetadata* metadata = AssetManager::Get().GetRegistry().GetMetadata(entrySceneHandle);
		if (metadata && metadata->Type == AssetType::Scene && !metadata->IsMissing)
			entryScene = AssetManager::Get().ResolvePath(entrySceneHandle);
		else
			TC_Core_Error("Project Entry Scene handle is missing or is not a Scene: {0}",
				static_cast<uint64_t>(entrySceneHandle));
		std::error_code error;
		if (!entryScene.empty() && std::filesystem::is_regular_file(entryScene, error))
		{
			if (OpenScene(entryScene))
				return true;
			TC_Core_Error("Failed to load project Entry Scene: {0}", PathToUTF8(entryScene));
		}
		else
		{
			TC_Warn("Project Entry Scene is missing: {0}", entryScene.empty()
				? std::to_string(static_cast<uint64_t>(entrySceneHandle))
				: PathToUTF8(entryScene));
		}

		// A project switch must never leave the previous project's scene or path
		// active when the new Entry Scene is missing or malformed.
		NewScene();
		return false;
	}

	bool EditorLayer::OpenScene()
	{
		const std::filesystem::path filepath = FileDialogs::OpenFile("TomCat Scene (*.tomcat)\0*.tomcat\0");
		return !filepath.empty() && OpenScene(filepath);
	}

	bool EditorLayer::OpenScene(const std::filesystem::path& path)
	{
		if (m_SceneHistory.HasActiveTransaction())
			CommitSceneTransaction();
		std::string extension = PathToUTF8(path.extension());
		std::transform(extension.begin(), extension.end(), extension.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (extension != ".tomcat")
		{
			TC_Warn("Could not load {0} - not a scene file", PathToUTF8(path.filename()));
			return false;
		}
		if (IsSceneDirty() && !m_BypassUnsavedCheck)
		{
			RequestDestructiveAction([this, path]() { return OpenScene(path); });
			return false;
		}
		if (m_CurrentProject)
		{
			const AssetHandle handle = AssetManager::Get().ImportAsset(path);
			const AssetMetadata* metadata = AssetManager::Get().GetRegistry().GetMetadata(handle);
			if (static_cast<uint64_t>(handle) == 0 || !metadata || metadata->IsMissing ||
				metadata->Type != AssetType::Scene)
			{
				TC_Warn("Project scenes must be registered .tomcat assets inside Assets: {0}",
					PathToUTF8(path));
				return false;
			}
		}

		const auto sceneParseStart = std::chrono::steady_clock::now();
		Ref<Scene> newScene = CreateRef<Scene>();
		SceneSerializer serializer(newScene);
		if (!serializer.Deserialize(path))
			return false;
		m_LastSceneParseMs = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - sceneParseStart).count();

		if (IsSceneRunning())
			OnSceneStop();
		newScene->SetSceneName(PathToUTF8(path.stem()));
		m_EditorScene = newScene;
		m_EditorCamera.Reset3DView();
		ResizeSceneForGameView(m_EditorScene);
		m_SceneHierarchyPanel.SetContext(m_EditorScene);

		m_ActiveScene = m_EditorScene;
		m_EditorScenePath = AbsoluteLexicalPath(path);
		m_ContentBrowserPanel.SetActiveScenePath(m_EditorScenePath);
		ResetSceneInteractionState();
		InitializeSceneHistory(true);
		const auto prefabStart = std::chrono::steady_clock::now();
		RefreshLinkedPrefabs();
		m_LastPrefabRefreshMs = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - prefabStart).count();
		return true;
	}

	void EditorLayer::SaveScene()
	{
		if (!m_EditorScene)
			return;
        if(!m_Surface.Save()) {
            m_ConsolePanel.Push(ConsoleMessageSeverity::Error,m_Surface.Error(),"Terrain");
            FocusEditorPanel("Console",m_ShowConsolePanel);
            return;
        }
        if(m_TerrainPanel.Voxel.Dirty() && !m_TerrainPanel.Voxel.Save()) {
            m_TerrainPanel.Visible=true;
            m_TerrainPanel.mode=0;
            return;
        }
		if (m_SceneHistory.HasActiveTransaction())
			CommitSceneTransaction();
		if (!m_EditorScenePath.empty())
		{
			if (SerializeScene(m_EditorScene, m_EditorScenePath))
				MarkCurrentSceneSaved();
		}
		else
			SaveSceneAs();
	}

	void EditorLayer::SaveSceneAs()
	{
		if (!m_EditorScene)
			return;
        if(!m_Surface.Save()) {
            m_ConsolePanel.Push(ConsoleMessageSeverity::Error,m_Surface.Error(),"Terrain");
            FocusEditorPanel("Console",m_ShowConsolePanel);
            return;
        }
        if(m_TerrainPanel.Voxel.Dirty() && !m_TerrainPanel.Voxel.Save()) {
            m_TerrainPanel.Visible=true;
            m_TerrainPanel.mode=0;
            return;
        }
		if (m_SceneHistory.HasActiveTransaction())
			CommitSceneTransaction();
		const std::filesystem::path previousRecoverySource =
			m_EditorScenePath;
		std::filesystem::path filepath = FileDialogs::SaveFile("TomCat Scene (*.tomcat)\0*.tomcat\0");
		if (!filepath.empty())
		{
			std::filesystem::path path = std::move(filepath);
			std::string extension = PathToUTF8(path.extension());
			std::transform(extension.begin(), extension.end(), extension.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (extension != ".tomcat")
				path.replace_extension(".tomcat");
			if (SerializeScene(m_EditorScene, path))
			{
				m_EditorScenePath = AbsoluteLexicalPath(path);
				m_ContentBrowserPanel.SetActiveScenePath(m_EditorScenePath);
				if (previousRecoverySource != m_EditorScenePath)
				{
					std::string recoveryError;
					if (!m_RecoveryService.RemoveRecovery(
						previousRecoverySource, recoveryError))
						TC_Core_Warn(
							"Could not clear previous Scene recovery: {0}",
							recoveryError);
				}
				MarkCurrentSceneSaved();
			}
		}
	}

	bool EditorLayer::SerializeScene(const Ref<Scene>& scene, const std::filesystem::path& path)
	{
		if (!scene || path.empty())
			return false;
		const std::string previousName = scene->GetSceneName();
		scene->SetSceneName(PathToUTF8(path.stem()));
		SceneSerializer serializer(scene);
		if (!serializer.Serialize(path))
		{
			scene->SetSceneName(previousName);
			return false;
		}
		return true;
	}

	AssetHandle EditorLayer::GetSavedEditorSceneHandle() const
	{
		if (!m_CurrentProject || m_EditorScenePath.empty())
			return AssetHandle(0);
		const AssetRegistry& registry = AssetManager::Get().GetRegistry();
		const AssetMetadata* metadata = registry.GetMetadata(m_EditorScenePath);
		if (!metadata || metadata->IsMissing || metadata->Type != AssetType::Scene)
			return AssetHandle(0);
		const AssetMetadata* current = registry.GetMetadata(metadata->Handle);
		return current && !current->IsMissing && current->Type == AssetType::Scene
			&& current->FilePath == metadata->FilePath
			? metadata->Handle : AssetHandle(0);
	}

	void EditorLayer::RefreshLinkedPrefabs()
	{
		if (!m_EditorScene || m_SceneState != SceneState::Edit) return;
		if (m_SceneHistory.HasActiveTransaction()) CommitSceneTransaction();
		const Entity selection = m_SceneHierarchyPanel.GetSelectedEntity();
		const UUID selectedID = selection ? selection.GetUUID() : UUID(0);
		// Save the pre-refresh selection in the old snapshot, before a template
		// removal can delete it. Undo then restores both the entity and selection.
		BeginSceneTransaction("Update linked Prefabs");
		bool changed = false;
		std::string error;
		if (!PrefabLinkedInstance::RefreshAll(m_EditorScene, changed, error))
		{
			CancelSceneTransaction();
			ReportPrefabOperation(false, "Prefab refresh retained the original Scene: " + error);
			return;
		}
		if (!changed)
		{
			CancelSceneTransaction();
			return;
		}
		m_SceneHierarchyPanel.ResetForSceneReplacement(m_EditorScene, selectedID);
		UpdateSceneTransaction();
		ResetSceneInteractionState();
		CommitSceneTransaction();
	}

	void EditorLayer::ReportPrefabOperation(bool succeeded, std::string message)
	{
		if (!succeeded)
		{
			m_ShowConsolePanel = true;
			m_PendingPanelFocus = "Console";
		}
		m_ConsolePanel.Push(succeeded ? ConsoleMessageSeverity::Info
			: ConsoleMessageSeverity::Error, message, "Prefab");
		if (succeeded)
			TC_Core_Info("{0}", message);
		else
			TC_Core_Error("{0}", message);
	}

	bool EditorLayer::CreatePrefabFromEntity(Entity entity,
		const std::filesystem::path& destinationDirectory)
	{
		if (m_SceneState != SceneState::Edit)
		{
			ReportPrefabOperation(false,
				"Creating a Prefab asset is only available in Edit mode.");
			return false;
		}
		if (!m_CurrentProject || !m_EditorScene || !entity)
		{
			ReportPrefabOperation(false,
				"Create Prefab requires a selected Entity in an open project.");
			return false;
		}

		Entity source = m_EditorScene->FindEntityByUUID(entity.GetUUID());
		AssetRegistry& registry = AssetManager::Get().GetRegistry();
		std::error_code directoryError;
		const std::filesystem::path directory =
			AbsoluteLexicalPath(destinationDirectory);
		if (!source || directory.empty()
			|| !std::filesystem::is_directory(directory, directoryError)
			|| directoryError)
		{
			ReportPrefabOperation(false,
				"Browse a writable folder inside Assets before creating a Prefab.");
			return false;
		}

		const std::filesystem::path prefabPath =
			MakeUniquePrefabPath(directory, source.GetName());
		if (prefabPath.empty() || !registry.IsManagedPath(prefabPath, true))
		{
			ReportPrefabOperation(false,
				"Could not reserve a unique .tcprefab name in the selected Assets folder.");
			return false;
		}

		AssetHandle savedHandle(0);
		if (!PrefabArchiveCodec::SaveSubtree(m_EditorScene, source,
			prefabPath, &savedHandle)
			|| static_cast<uint64_t>(savedHandle) == 0)
		{
			ReportPrefabOperation(false,
				"Could not create Prefab '" + PathToUTF8(prefabPath.filename())
				+ "'. See the preceding validation diagnostic.");
			return false;
		}

		m_ContentBrowserPanel.RevealAsset(prefabPath);
		ReportPrefabOperation(true, "Created Prefab '"
			+ PathToUTF8(prefabPath.lexically_relative(
				m_CurrentProject->GetAssetPath())) + "' from Entity '"
			+ source.GetName() + "'.");
		return true;
	}

	Entity EditorLayer::InstantiatePrefab(AssetHandle handle,
		std::optional<UUID> parent, std::optional<glm::vec3> rootWorldPosition)
	{
		if (!m_ActiveScene)
		{
			ReportPrefabOperation(false,
				"Cannot instantiate a Prefab without an active Scene.");
			return {};
		}
		const AssetMetadata* metadata =
			AssetManager::Get().GetRegistry().GetMetadata(handle);
		if (!metadata || metadata->IsMissing || metadata->Type != AssetType::Prefab)
		{
			ReportPrefabOperation(false,
				"The dropped asset is missing or is not a Prefab.");
			return {};
		}
		if (IsSceneRunning() && !m_ActiveScene->IsRuntimeRunning())
		{
			ReportPrefabOperation(false,
				"Runtime Prefab creation requires a running Scene safe point.");
			return {};
		}

		PrefabArchive archive;
		std::string error;
		if (!PrefabArchiveCodec::Load(handle, archive, error))
		{
			ReportPrefabOperation(false, "Could not load Prefab '"
				+ PathToUTF8(metadata->FilePath) + "': " + error);
			return {};
		}

		PrefabInstantiateOptions options;
		options.Parent = parent;
		options.RootWorldPosition = rootWorldPosition;
		options.ResolveAssets = true;
		PrefabInstantiationResult result;
		if (!PrefabArchiveCodec::Instantiate(archive, *m_ActiveScene,
			options, result, error) || !result.Root)
		{
			ReportPrefabOperation(false, "Could not instantiate Prefab '"
				+ PathToUTF8(metadata->FilePath) + "': " + error);
			return {};
		}

		if (m_SceneState == SceneState::Edit
			&& !PrefabLinkedInstance::Attach(m_ActiveScene, handle, archive, result, error))
		{
			m_ActiveScene->DestroyEntity(result.Root);
			ReportPrefabOperation(false, "Could not link Prefab instance: " + error);
			return {};
		}
		m_SceneHierarchyPanel.SetSelectedEntity(result.Root);
		if (m_SceneState == SceneState::Edit)
			CommitImmediateSceneTransaction("Instantiate Prefab");
		ReportPrefabOperation(true, "Instantiated Prefab '"
			+ PathToUTF8(metadata->FilePath) + "' ("
			+ std::to_string(result.Entities.size())
			+ (result.Entities.size() == 1 ? " Entity" : " Entities") + ").");
		return result.Root;
	}

	void EditorLayer::RequestDestructiveAction(std::function<bool()> action)
	{
		if (m_SceneHistory.HasActiveTransaction())
			CommitSceneTransaction();
		if (!IsSceneDirty() || m_BypassUnsavedCheck)
		{
			action();
			return;
		}
		m_PendingUnsavedAction = std::move(action);
		m_OpenUnsavedChangesModal = true;
	}

	void EditorLayer::UI_UnsavedChangesModal()
	{
		if (m_OpenUnsavedChangesModal)
		{
			ImGui::OpenPopup("Unsaved Scene Changes");
			m_OpenUnsavedChangesModal = false;
		}

		std::function<bool()> actionToRun;
		PrepareEditorPopup("Unsaved Scene Changes",560,true);
        if (ImGui::BeginPopupModal("Unsaved Scene Changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::TextUnformatted(m_TerrainPanel.Voxel.Dirty() || m_Surface.Dirty()
                ? "Unsaved changes include a shared terrain asset."
                : "The current scene has unsaved changes.");
			ImGui::TextUnformatted("Save before continuing?");
			ImGui::Separator();
			if (ImGui::Button("Save"))
			{
				SaveScene();
				if (!IsSceneDirty())
				{
					actionToRun = std::move(m_PendingUnsavedAction);
					ImGui::CloseCurrentPopup();
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Discard"))
			{
                if(m_TerrainPanel.Voxel.Dirty()) m_TerrainPanel.Voxel={};
                if(m_Surface.Dirty()) m_Surface={};
				actionToRun = std::move(m_PendingUnsavedAction);
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel"))
			{
				m_PendingUnsavedAction = {};
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
		if (actionToRun)
		{
			m_BypassUnsavedCheck = true;
			actionToRun();
			m_BypassUnsavedCheck = false;
		}
	}

	void EditorLayer::UI_RecoveryModal()
	{
		if (m_OpenRecoveryModal && m_PendingRecovery)
		{
			ImGui::OpenPopup("Recover Scene");
			m_OpenRecoveryModal = false;
		}
		PrepareEditorPopup("Recover Scene",640,true);
        if (!ImGui::BeginPopupModal("Recover Scene", nullptr,
			ImGuiWindowFlags_AlwaysAutoResize))
			return;

		ImGui::TextUnformatted(
			"A newer autosave differs from the scene on disk.");
		ImGui::TextUnformatted(
			"Restore loads it into memory as unsaved changes.");
		ImGui::TextUnformatted("The original scene file will not be overwritten.");
		ImGui::Separator();
		if (ImGui::Button("Restore"))
		{
			if (RestorePendingRecovery())
			{
				m_PendingRecovery.reset();
				ImGui::CloseCurrentPopup();
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Discard Recovery"))
		{
			std::string error;
			if (m_PendingRecovery
				&& !m_RecoveryService.RemoveRecovery(
					m_PendingRecovery->SourceScenePath, error))
				TC_Core_Warn("Could not discard Scene recovery: {0}", error);
			m_PendingRecovery.reset();
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if (ImGui::Button("Not Now"))
		{
			m_PendingRecovery.reset();
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}

	void EditorLayer::RequestExit()
	{
		RequestDestructiveAction([]() {
			Application::Get().Close();
			return true;
		});
	}

	bool EditorLayer::OpenProject()
	{
		const std::filesystem::path filepath = FileDialogs::OpenFile("TomCat Project (*.tcproj)\0*.tcproj\0");
		if (filepath.empty())
			return false;

		const std::filesystem::path projectPath = filepath;
		if (IsSceneDirty() && !m_BypassUnsavedCheck)
		{
			RequestDestructiveAction([this, projectPath]() { return OpenProject(projectPath); });
			return false;
		}
		return OpenProject(projectPath);
	}

	bool EditorLayer::IsProjectOpenInProgress() const noexcept
	{
		return m_ProjectOpen.Stage == ProjectOpenStage::PreparingProject
			|| m_ProjectOpen.Stage == ProjectOpenStage::PreparingAssetIndex
			|| m_ProjectOpen.Stage == ProjectOpenStage::CommittingProject
			|| m_ProjectOpen.Stage == ProjectOpenStage::ConfiguringScripts
			|| m_ProjectOpen.Stage == ProjectOpenStage::StartingRuntime
			|| m_ProjectOpen.Stage == ProjectOpenStage::LoadingStartupScene;
	}

	void EditorLayer::CancelProjectOpen()
	{
		if (m_ProjectOpen.Committing)
			return;
		if (m_ProjectOpen.Cancelled)
			m_ProjectOpen.Cancelled->store(true, std::memory_order_release);
		++m_ProjectOpen.Generation;
		if (!m_ProjectOpen.AlreadyOwnsLock)
			m_ProjectOpen.CandidateLock.Release();
		m_ProjectOpen.Stage = ProjectOpenStage::Idle;
		m_ProjectOpen.ErrorMessage.clear();
		m_ProjectOpen.QueuedProjectPath.reset();
	}

	bool EditorLayer::OpenProject(const std::filesystem::path& path, bool synchronous)
	{
		// Forbid re-entry while main-thread commit is mutating shared singletons.
		if (m_ProjectOpen.Committing)
		{
			m_ProjectOpen.QueuedProjectPath = path;
			m_ProjectOpen.QueuedSynchronous = synchronous;
			return true;
		}

		// Project switching reloads the dock tree. A menu or unsaved-changes
		// popup still has live ImGui window pointers until EndFrame, so perform
		// the switch on the next update before NewFrame instead.
		if (!synchronous && ImGui::GetCurrentContext() && GImGui->WithinFrameScope)
		{
			const bool bypass = m_BypassUnsavedCheck;
			m_PendingProjectOpen = [this, path, bypass, synchronous]() {
				const bool previous = std::exchange(m_BypassUnsavedCheck, bypass);
				OpenProject(path, synchronous);
				m_BypassUnsavedCheck = previous;
			};
			return true;
		}

		if (m_SceneHistory.HasActiveTransaction())
			CommitSceneTransaction();
		if (IsSceneDirty() && !m_BypassUnsavedCheck)
		{
			RequestDestructiveAction([this, path, synchronous]() { return OpenProject(path, synchronous); });
			return false;
		}

		const std::filesystem::path normalizedPath = AbsoluteLexicalPath(path);
		const bool alreadyOwns = m_ProjectLock.OwnsProject(normalizedPath);
		EditorProjectLock candidateLock;
		if (!alreadyOwns)
		{
			std::string lockError;
			const ProjectLockAcquireResult lockResult =
				candidateLock.Acquire(normalizedPath, lockError);
			if (lockResult != ProjectLockAcquireResult::Acquired)
			{
				const std::string message =
					lockResult == ProjectLockAcquireResult::LiveOwner
					? "Project open rejected: another Editor instance owns "
						"the write lock. " + lockError
					: "Project open rejected: a safe write lock could not be "
						"created. " + lockError;
				m_ShowConsolePanel = true;
				m_PendingPanelFocus = "Console";
				m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
					message, "Project Lock");
				TC_Core_Error("{0}", message);
				return false;
			}
		}

		// Cancel any superseded in-flight open task before starting a new generation.
		if (m_ProjectOpen.Cancelled)
			m_ProjectOpen.Cancelled->store(true, std::memory_order_release);
		if (!m_ProjectOpen.AlreadyOwnsLock)
			m_ProjectOpen.CandidateLock.Release();

		const uint64_t generation = ++m_ProjectOpen.Generation;
		m_ProjectOpen.RuntimeBootstrap = {};
		auto cancelled = std::make_shared<std::atomic<bool>>(false);
		auto processed = std::make_shared<std::atomic<uint64_t>>(0);
		auto total = std::make_shared<std::atomic<uint64_t>>(0);
		auto workerStage = std::make_shared<std::atomic<int>>(
			static_cast<int>(ProjectOpenStage::PreparingProject));

		m_ProjectOpen.Stage = ProjectOpenStage::PreparingProject;
		m_ProjectOpen.TargetPath = normalizedPath;
		m_ProjectOpen.ProjectLabel = PathToUTF8(normalizedPath.parent_path().filename());
		if (m_ProjectOpen.ProjectLabel.empty())
			m_ProjectOpen.ProjectLabel = PathToUTF8(normalizedPath.filename());
		m_ProjectOpen.Cancelled = cancelled;
		m_ProjectOpen.ProcessedItems = processed;
		m_ProjectOpen.TotalItems = total;
		m_ProjectOpen.WorkerStage = workerStage;
		m_ProjectOpen.CandidateLock = std::move(candidateLock);
		m_ProjectOpen.AlreadyOwnsLock = alreadyOwns;
		m_ProjectOpen.BackgroundVerifyTimed = false;
		m_ProjectOpen.ErrorMessage.clear();
		m_ProjectOpen.StartedAt = std::chrono::steady_clock::now();
		m_ProjectOpen.LongestMainThreadPauseMs = 0.0;
		m_ProjectOpen.Metrics = {};

		auto backgroundWork = [normalizedPath, generation, cancelled, processed, total, workerStage]() -> std::unique_ptr<PreparedOpenWorkerResult>
		{
			auto resultPtr = std::make_unique<PreparedOpenWorkerResult>();
			PreparedOpenWorkerResult& result = *resultPtr;
			result.Generation = generation;
			auto isCancelled = [&]() { return cancelled->load(std::memory_order_acquire); };
			if (isCancelled()) { result.Cancelled = true; return resultPtr; }

			// Launch process-cached .NET SDK check in parallel with project & asset prep.
			auto sdkFuture = std::async(std::launch::async, []()
			{
				struct SdkRes { bool ok = false; double ms = 0.0; std::string err; };
				SdkRes r;
				std::filesystem::path exe;
				r.ok = ScriptProjectCompiler::PrecheckDotNet10Sdk(exe, r.ms, r.err);
				return r;
			});

			const auto cfgStart = std::chrono::steady_clock::now();
			Ref<Project> loadedProject = Project::Load(normalizedPath);
			result.ConfigLoadMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - cfgStart).count();
			if (isCancelled()) { result.Cancelled = true; return resultPtr; }
			if (!loadedProject)
			{
				result.ErrorMessage = "Failed to load project configuration: " + PathToUTF8(normalizedPath);
				return resultPtr;
			}

			workerStage->store(static_cast<int>(ProjectOpenStage::PreparingAssetIndex),
				std::memory_order_release);

			const std::filesystem::path assetRoot = loadedProject->GetAssetPath();
			const std::filesystem::path libraryRoot = loadedProject->GetLibraryPath();

			AssetScanManifest& manifest = result.PreparedAssets.SharedManifest;
			if (!AssetScanSnapshotCodec::BuildSharedManifest(
				assetRoot, libraryRoot, manifest, isCancelled,
				[processed](uint64_t count) { processed->store(count, std::memory_order_relaxed); }))
			{
				if (isCancelled()) { result.Cancelled = true; return resultPtr; }
				result.ErrorMessage = "Failed to scan project Assets directory: " + PathToUTF8(assetRoot);
				return resultPtr;
			}
			total->store(manifest.TotalFiles, std::memory_order_release);
			processed->store(manifest.TotalFiles, std::memory_order_release);

			if (isCancelled()) { result.Cancelled = true; return resultPtr; }
			if (!result.PreparedAssets.StagedRegistry.Initialize(assetRoot, libraryRoot, &manifest))
			{
				result.ErrorMessage = "Failed to initialize staged asset registry for: " + PathToUTF8(assetRoot);
				return resultPtr;
			}

			if (isCancelled()) { result.Cancelled = true; return resultPtr; }
			{
				AssetDatabase stagedDb;
				if (!stagedDb.Initialize(result.PreparedAssets.StagedRegistry, libraryRoot, &manifest))
				{
					result.ErrorMessage = "Failed to initialize staged asset dependency database.";
					return resultPtr;
				}
				// Verify startup scene dependencies on-demand before marking Editable.
				const AssetHandle entryHandle = loadedProject->GetBuildSettings().EntrySceneHandle;
				if (static_cast<uint64_t>(entryHandle) != 0 && !isCancelled())
					(void)stagedDb.VerifyDependenciesOnDemand({ entryHandle });
				result.PreparedAssets.BackgroundDatabaseMetrics = stagedDb.GetLastMetrics();
				stagedDb.Shutdown();
			}

			const auto sdkRes = sdkFuture.get();
			result.SdkValid = sdkRes.ok;
			result.SdkCheckMs = sdkRes.ms;
			result.SdkError = sdkRes.err;

			if (isCancelled()) { result.Cancelled = true; return resultPtr; }
			result.PreparedAssets.Project = std::move(loadedProject);
			result.PreparedAssets.Prepared = true;
			result.Succeeded = true;
			return resultPtr;
		};

		m_ProjectOpen.WorkerFuture = std::async(std::launch::async, std::move(backgroundWork));
		m_ProjectOpen.Metrics.FirstResponseMs = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - m_ProjectOpen.StartedAt).count();

		if (synchronous)
		{
			while (IsProjectOpenInProgress())
			{
				TickProjectOpen();
				if (IsProjectOpenInProgress())
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return m_ProjectOpen.Stage == ProjectOpenStage::Editable;
		}
		return true;
	}

	void EditorLayer::TickProjectOpen()
	{
		// Track background verification completion after Editable.
		if (m_ProjectOpen.Stage == ProjectOpenStage::Editable
			&& !m_ProjectOpen.BackgroundVerifyTimed
			&& m_CurrentProject)
		{
			const auto bgProg = AssetManager::Get().GetBackgroundVerificationProgress();
			if (bgProg.AllVerified && bgProg.TotalFiles > 0)
			{
				m_ProjectOpen.BackgroundVerifyTimed = true;
				m_LastProjectOpenMetrics.TotalToBackgroundVerifiedMs =
					std::chrono::duration<double, std::milli>(
						std::chrono::steady_clock::now() - m_ProjectOpen.StartedAt).count();
				TC_Core_Info("[OpenProject] Background content verification complete: {0}/{1} files in {2:.1f} ms (maxMainThreadPause={3:.1f} ms)",
					bgProg.VerifiedFiles, bgProg.TotalFiles,
					m_LastProjectOpenMetrics.TotalToBackgroundVerifiedMs,
					m_LastProjectOpenMetrics.LongestMainThreadPauseMs);
			}
		}

		if (m_ProjectOpen.Stage == ProjectOpenStage::PreparingProject
			|| m_ProjectOpen.Stage == ProjectOpenStage::PreparingAssetIndex)
		{
			if (m_ProjectOpen.WorkerStage)
			{
				const auto reported = static_cast<ProjectOpenStage>(
					m_ProjectOpen.WorkerStage->load(std::memory_order_acquire));
				if (reported == ProjectOpenStage::PreparingAssetIndex)
					m_ProjectOpen.Stage = ProjectOpenStage::PreparingAssetIndex;
			}

			if (!m_ProjectOpen.WorkerFuture.valid())
				return;
			if (m_ProjectOpen.WorkerFuture.wait_for(std::chrono::milliseconds(0))
				!= std::future_status::ready)
				return;

			std::unique_ptr<PreparedOpenWorkerResult> resultPtr = m_ProjectOpen.WorkerFuture.get();
			if (!resultPtr)
				return;
			PreparedOpenWorkerResult& result = *resultPtr;
			// Discard stale results from superseded or cancelled project opens.
			if (result.Generation != m_ProjectOpen.Generation
				|| result.Cancelled
				|| (m_ProjectOpen.Cancelled && m_ProjectOpen.Cancelled->load(std::memory_order_acquire)))
			{
				if (!m_ProjectOpen.AlreadyOwnsLock)
					m_ProjectOpen.CandidateLock.Release();
				return;
			}

			if (!result.Succeeded)
			{
				if (!m_ProjectOpen.AlreadyOwnsLock)
					m_ProjectOpen.CandidateLock.Release();
				m_ProjectOpen.Stage = ProjectOpenStage::Failed;
				m_ProjectOpen.ErrorMessage = result.ErrorMessage.empty()
					? "Project open failed before commit; previous project was preserved."
					: result.ErrorMessage;
				m_ShowConsolePanel = true;
				m_PendingPanelFocus = "Console";
				m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
					m_ProjectOpen.ErrorMessage, "Project Open");
				TC_Core_Error("{0}", m_ProjectOpen.ErrorMessage);
				return;
			}

			// Non-reentrant main-thread commit slice.
			const auto commitSliceStart = std::chrono::steady_clock::now();
			m_ProjectOpen.Stage = ProjectOpenStage::CommittingProject;
			m_ProjectOpen.Committing = true;

			ProjectOpenMetrics& metrics = m_ProjectOpen.Metrics;
			const auto closeOldStart = std::chrono::steady_clock::now();
			RestorePanelLayoutBeforePersistence();
			SaveImGuiSettingsPreservingCustomSections(GetEditorLayoutPath(m_CurrentProject));
			SaveEditorPanelLayout();
			m_ContentBrowserPanel.SaveLayoutSetting();
			SaveSceneToolbarLayout();
			if (m_CurrentProject)
				m_ContentBrowserPanel.Serialize();
			if (IsSceneRunning())
				OnSceneStop();
			const double closeLayoutMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - closeOldStart).count();

			// Commit spans frames (scripts/runtime/startup scene). Once the registry
			// changes, the previous scene must no longer query or render its handles.
			m_EditorScene = CreateRef<Scene>();
			m_ActiveScene = m_EditorScene;
			m_SceneHierarchyPanel.SetContext(m_ActiveScene);
			m_EditorScenePath.clear();
			m_ContentBrowserPanel.SetActiveScenePath({});
			ResetSceneInteractionState();
			InitializeSceneHistory(true); // internal placeholder, not an unsaved user scene

			auto project = ProjectManager::Get().ActivateLoadedProject(result.PreparedAssets.Project);
			if (!m_ProjectOpen.AlreadyOwnsLock)
				m_ProjectLock = std::move(m_ProjectOpen.CandidateLock);
			m_CurrentProject = project;
            m_Surface={};

			const auto modStart = std::chrono::steady_clock::now();
			{
				std::string moduleError;
				if (!ModuleSystem::Get().LoadProjectModules(
					project->GetProjectDirectory(), moduleError))
				{
					m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
						"Module discovery failed: " + moduleError, "Modules");
					m_ShowConsolePanel = true;
				}
				metrics.ModuleCount = ModuleSystem::Get().GetLoadedModules().size();
			}
			metrics.ProjectConfigAndModulesMs = result.ConfigLoadMs
				+ std::chrono::duration<double, std::milli>(
					std::chrono::steady_clock::now() - modStart).count();

			if (!AssetManager::Get().CommitPreparedProject(result.PreparedAssets))
				TC_Core_Warn("Asset manager commit completed with warnings for '{0}'",
					PathToUTF8(project->GetProjectPath()));

			metrics.WaitBackgroundTasksMs = AssetManager::Get().GetLastShutdownWaitMs();
			metrics.CloseOldProjectMs = closeLayoutMs + metrics.WaitBackgroundTasksMs;
			metrics.Registry = AssetManager::Get().GetLastRegistryMetrics();
			metrics.Database = result.PreparedAssets.BackgroundDatabaseMetrics;
			metrics.Watcher = AssetManager::Get().GetLastWatcherMetrics();

			m_BuildState.BuildSettingsStatus.clear();
			m_BuildState.BuildSettingsSucceeded = false;
			m_BuildState.PlayerBuildStatus.clear();
			m_BuildState.PlayerBuildSucceeded = false;
			m_SceneHierarchyPanel.SetProject(m_CurrentProject);
			if (m_ShowProjectSettingsPanel)
				m_ProjectSettings.LoadProjectSettingsDraft();
			// The project template only seeds the Scene view mode the first time
			// a project is opened. Every later session follows the persisted
			// field, so the "2" shortcut survives closing the editor.
			bool twoDMode = false;
			if (!LoadSceneViewMode(twoDMode))
			{
				twoDMode = project->GetConfig().Template == "2D";
				SaveSceneViewMode(twoDMode);
			}
			m_Is2DMode = twoDMode;
			m_EditorCamera.Set2DMode(m_Is2DMode);

			LoadImGuiSettings(GetDefaultEditorLayoutPath());
			if (!LoadImGuiSettings(GetEditorLayoutPath(m_CurrentProject))) m_LayoutRequest = 1;
			LoadSceneToolbarLayout();
			LoadEditorPanelLayout();

			m_ContentBrowserPanel.SetProject(m_CurrentProject, true);
			m_AssetAuthoringPanel.SetProject(m_CurrentProject);
			std::string recoveryError;
			if (!m_RecoveryService.Configure(
				m_CurrentProject->GetProjectPath(), recoveryError))
				TC_Core_Warn("Editor recovery is unavailable: {0}", recoveryError);

			m_ProjectOpen.Committing = false;
			metrics.CommitSliceMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - commitSliceStart).count();
			m_ProjectOpen.LongestMainThreadPauseMs =
				(std::max)(m_ProjectOpen.LongestMainThreadPauseMs, metrics.CommitSliceMs);
			m_ProjectOpen.SdkCheckMs = result.SdkCheckMs;
			m_ProjectOpen.Stage = ProjectOpenStage::ConfiguringScripts;
			return;
		}

		if (m_ProjectOpen.Stage == ProjectOpenStage::ConfiguringScripts)
		{
			ProjectOpenMetrics& metrics = m_ProjectOpen.Metrics;
			m_ProjectOpen.Committing = true;
			const auto scriptStart = std::chrono::steady_clock::now();
			bool startingRuntime = false;
			m_ScriptMetadata.Clear();
			Scripting::ScriptEngine::Get().SetRuntime({});
			if (m_ScriptCompiler.Configure(m_CurrentProject))
			{
				metrics.ScriptSdkCheckMs = m_ProjectOpen.SdkCheckMs;
				metrics.ScriptSourceCheckMs = m_ScriptCompiler.GetLastSourceCheckMs();
				ResetScriptCompileTracking();
				if (m_ScriptCompiler.IsCurrentSourceBuilt())
				{
					const auto directory = m_ScriptCompiler.GetManagedRuntimeDirectory();
					DotNetHost::Configuration configuration;
					configuration.RuntimeConfigPath = directory / "TomCat.ScriptHost.runtimeconfig.json";
					configuration.ScriptHostAssemblyPath = directory / "TomCat.ScriptHost.dll";
					try {
						m_ProjectOpen.RuntimeBootstrap = DotNetHost::BootstrapAsync(std::move(configuration));
						m_ProjectOpen.RuntimeGeneration = m_ProjectOpen.Generation;
						startingRuntime = true;
					} catch (const std::exception& error) {
						m_ConsolePanel.Push(ConsoleMessageSeverity::Error, error.what(), "Script Runtime");
					}
				}
			}
			metrics.ScriptConfigMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - scriptStart).count();
			metrics.ScriptSliceMs = metrics.ScriptConfigMs;

			m_ProjectOpen.Committing = false;
			m_ProjectOpen.LongestMainThreadPauseMs =
				(std::max)(m_ProjectOpen.LongestMainThreadPauseMs, metrics.ScriptSliceMs);
			m_ProjectOpen.Stage = startingRuntime ? ProjectOpenStage::StartingRuntime : ProjectOpenStage::LoadingStartupScene;
			return;
		}

		if (m_ProjectOpen.Stage == ProjectOpenStage::StartingRuntime)
		{
			if (!m_ProjectOpen.RuntimeBootstrap.valid()
				|| m_ProjectOpen.RuntimeBootstrap.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
				return;
			const auto result = m_ProjectOpen.RuntimeBootstrap.get();
			if (m_ProjectOpen.RuntimeGeneration != m_ProjectOpen.Generation) return;
			const auto publishStart = std::chrono::steady_clock::now();
			if (result.Succeeded) PrepareManagedRuntime();
			else m_ConsolePanel.Push(ConsoleMessageSeverity::Error, result.Error, "Script Runtime");
			const double publishMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - publishStart).count();
			auto& metrics = m_ProjectOpen.Metrics;
			metrics.ScriptRuntimeInitMs = result.Milliseconds + publishMs;
			metrics.ScriptConfigMs += metrics.ScriptRuntimeInitMs;
			metrics.ScriptSliceMs = (std::max)(metrics.ScriptSliceMs, publishMs);
			m_ProjectOpen.LongestMainThreadPauseMs = (std::max)(m_ProjectOpen.LongestMainThreadPauseMs, publishMs);
			TC_Core_Info("[OpenProject] CoreCLR bootstrap worker={0:.1f}ms runtime publish main={1:.1f}ms", result.Milliseconds, publishMs);
			m_ProjectOpen.Stage = ProjectOpenStage::LoadingStartupScene;
			return;
		}

		if (m_ProjectOpen.Stage == ProjectOpenStage::LoadingStartupScene)
		{
			const auto sceneSliceStart = std::chrono::steady_clock::now();
			m_LastSceneParseMs = 0.0;
			m_LastPrefabRefreshMs = 0.0;
			OpenProjectStartScene();
			const double sceneSliceMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - sceneSliceStart).count();

			ProjectOpenMetrics& metrics = m_ProjectOpen.Metrics;
			metrics.StartupSceneParseMs = m_LastSceneParseMs;
			metrics.StartupPrefabRefreshMs = m_LastPrefabRefreshMs;
			metrics.StartupSceneMs = sceneSliceMs;
			m_ProjectOpen.LongestMainThreadPauseMs =
				(std::max)(m_ProjectOpen.LongestMainThreadPauseMs, sceneSliceMs);
			metrics.LongestMainThreadPauseMs = m_ProjectOpen.LongestMainThreadPauseMs;
			metrics.TotalToEditableMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - m_ProjectOpen.StartedAt).count();
			m_LastProjectOpenMetrics = metrics;
			m_ProjectOpen.Stage = ProjectOpenStage::Editable;

			TC_Core_Info(
				"[OpenProject] totalToEditable={0:.1f}ms (maxMainThreadPause={1:.1f}ms) | closeOld={2:.1f}ms(waitBg={3:.1f}ms) | "
				"cfg+mod={4:.1f}ms(mods={5}) | registry={6:.1f}ms(files={7},metaParsed={8},metaHits={9}) | "
				"deps={10:.1f}ms(read={11}B,parsed={12},hits={13}) | watcher={14:.1f}ms(hashed={15},bytes={16}B,reused={17}) | "
				"script={18:.1f}ms(sdk={19:.1f}ms,src={20:.1f}ms,rt={21:.1f}ms) | scene={22:.1f}ms(parse={23:.1f}ms,prefab={24:.1f}ms) | "
				"firstResponse={25:.1f}ms commitSlice={26:.1f}ms scriptSlice={27:.1f}ms",
				metrics.TotalToEditableMs, metrics.LongestMainThreadPauseMs,
				metrics.CloseOldProjectMs, metrics.WaitBackgroundTasksMs,
				metrics.ProjectConfigAndModulesMs, metrics.ModuleCount,
				metrics.Registry.ScanMs, metrics.Registry.TotalFiles, metrics.Registry.MetaFilesParsed, metrics.Registry.MetaCacheHits,
				metrics.Database.LoadCacheMs + metrics.Database.DependencySyncMs, metrics.Database.BytesRead, metrics.Database.AssetsParsed, metrics.Database.CacheHits,
				metrics.Watcher.InitMs, metrics.Watcher.FilesHashed, metrics.Watcher.BytesHashed, metrics.Watcher.SnapshotReusedFiles,
				metrics.ScriptConfigMs, metrics.ScriptSdkCheckMs, metrics.ScriptSourceCheckMs, metrics.ScriptRuntimeInitMs,
				metrics.StartupSceneMs, metrics.StartupSceneParseMs, metrics.StartupPrefabRefreshMs,
				metrics.FirstResponseMs, metrics.CommitSliceMs, metrics.ScriptSliceMs);

			if (m_ProjectOpen.QueuedProjectPath)
			{
				const auto nextPath = *m_ProjectOpen.QueuedProjectPath;
				const bool nextSync = m_ProjectOpen.QueuedSynchronous;
				m_ProjectOpen.QueuedProjectPath.reset();
				OpenProject(nextPath, nextSync);
			}
		}
	}

	void EditorLayer::SaveProject()
	{
		RestorePanelLayoutBeforePersistence();
		if (m_CurrentProject)
			m_ContentBrowserPanel.Serialize();
		SaveImGuiSettingsPreservingCustomSections(GetEditorLayoutPath(m_CurrentProject));
		SaveEditorPanelLayout();
		m_ContentBrowserPanel.SaveLayoutSetting();
		SaveSceneToolbarLayout();
	}


    bool EditorLayer::ApplyPrefabAction(Entity root, int action, UUID target, UUID component, UUID property, std::string& error)
    {
			if (m_SceneState != SceneState::Edit || !root || !root.HasComponent<PrefabLink>()) { error = "A linked root in Edit mode is required."; return false; }
			if (m_SceneHistory.HasActiveTransaction()) CommitSceneTransaction();
			const UUID rootID = root.GetUUID();
			const AssetHandle source = root.GetComponent<PrefabLink>().Source;
			PrefabFileEdit fileEdit;
			fileEdit.BeforeState = m_SceneHistory.GetCurrentStateId();
			fileEdit.Asset = source;
			const auto sourcePath = AssetManager::Get().GetRegistry().GetFileSystemPath(source);
			if (action == 2 || action == 5)
			{
				std::ifstream input(sourcePath, std::ios::binary);
				fileEdit.Before.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
			}
			bool succeeded = false;
			if (action == 4)
			{
				std::vector<std::string> paths;
				if (!PrefabLinkedInstance::GetOverridePaths(m_EditorScene, rootID, paths, error))
					ReportPrefabOperation(false, error);
				else
				{
					ReportPrefabOperation(true, std::to_string(paths.size()) + " Prefab override(s).");
					for (const auto& path : paths) m_ConsolePanel.Push(ConsoleMessageSeverity::Info, path, "Prefab");
					m_ShowConsolePanel = true;
				}
				return error.empty();
			}
			if (action == 3)
			{
				root.RemoveComponent<PrefabLink>();
				succeeded = true;
			}
			else
			{
				PrefabArchive latest;
				if (PrefabArchiveCodec::Load(source, latest, error))
				{
					if (action == 2 || action == 5)
					{
						succeeded = action == 5 ? PrefabLinkedInstance::ApplyProperty(m_EditorScene, rootID, target, component, property, error) : PrefabLinkedInstance::Apply(m_EditorScene, rootID, error);
					}
					else if (action == 6) succeeded = PrefabLinkedInstance::RevertProperty(m_EditorScene, rootID, target, component, property, error);
					else succeeded = PrefabLinkedInstance::Update(m_EditorScene, rootID, latest, action == 1, error);
				}
			}
			if (succeeded)
			{
				// UUID was captured before the operation. Never ask an old Entity
				// wrapper for its identity after Update/Apply replaces the registry.
				m_SceneHierarchyPanel.ResetForSceneReplacement(m_EditorScene, rootID);
				ResetSceneInteractionState();
				CommitImmediateSceneTransaction("Prefab Instance");
				if (action == 2 || action == 5)
				{
					fileEdit.AfterState = m_SceneHistory.GetCurrentStateId();
					std::ifstream input(sourcePath, std::ios::binary);
					fileEdit.After.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
					if (fileEdit.BeforeState != fileEdit.AfterState)
						m_PrefabFileEdits.push_back(std::move(fileEdit));
					if (m_PrefabFileEdits.size() > 128) m_PrefabFileEdits.erase(m_PrefabFileEdits.begin());
				}
			}
			ReportPrefabOperation(succeeded, succeeded ? "Prefab operation completed." : error);
            return succeeded;
    }

}
