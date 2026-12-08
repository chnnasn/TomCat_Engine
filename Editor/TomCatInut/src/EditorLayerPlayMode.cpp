#include "EditorLayer.h"
#include "EditorStartupWindow.h"
#include "EditorPlayToolbar.h"
#include "SceneToolbarDrawing.h"
#include <ImGui/imgui.h>
#include <ImGui/imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <string_view>
#include <system_error>
#include <thread>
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

	void EditorLayer::ResetScriptCompileTracking()
	{
		m_ScriptSourcePollCountdown = 0.0f;
		m_ScriptCompileDebounceRemaining = 0.65f;
		m_ObservedScriptSourceHash = m_ScriptCompiler.GetCurrentSourceHash();
		m_PlayScriptDirtyNoticeShown = false;
	}

	void EditorLayer::UpdateScriptCompilation(Timestep ts)
	{
		ScriptBuildResult completed;
		if (m_ScriptCompiler.PollCompile(completed))
		{
			m_ObservedScriptSourceHash = m_ScriptCompiler.GetCurrentSourceHash();
			m_ScriptCompileDebounceRemaining = 0.65f;
			if (completed.Succeeded && m_SceneState == SceneState::Edit && PrepareManagedRuntime())
				m_ConsolePanel.Push(ConsoleMessageSeverity::Info,
					"C# assembly reloaded. Inspector metadata is current; the next Play uses build "
					+ completed.BuildID + ".", "Script Runtime");
		}
		if (!m_CurrentProject)
			return;

		const float deltaSeconds = std::clamp(ts.GetSeconds(), 0.0f, 0.25f);
		m_ScriptSourcePollCountdown -= deltaSeconds;
		if (!m_ScriptCompiler.IsCompileInProgress() &&
			m_ScriptSourcePollCountdown <= 0.0f)
		{
			m_ScriptSourcePollCountdown = 0.35f;
			TC_PROFILE_SCOPE("Script source polling");
			if (m_ScriptCompiler.RefreshSourceState(false))
			{
				const std::string& sourceHash =
					m_ScriptCompiler.GetCurrentSourceHash();
				if (sourceHash != m_ObservedScriptSourceHash)
				{
					m_ObservedScriptSourceHash = sourceHash;
					m_ScriptCompileDebounceRemaining = 0.65f;
				}
				if (IsSceneRunning() &&
					!m_ScriptCompiler.IsCurrentSourceBuilt() &&
					!m_PlayScriptDirtyNoticeShown)
				{
					m_PlayScriptDirtyNoticeShown = true;
					m_ShowConsolePanel = true;
					m_ConsolePanel.Push(ConsoleMessageSeverity::Warning,
						"C# source changes were detected. Stop Play to apply them; "
						"the running scene will keep its current assembly.",
						"Editor");
				}
			}
		}

		if (m_SceneState == SceneState::Edit &&
			!m_ScriptCompiler.IsCompileInProgress() &&
			m_ScriptCompiler.GetState() == ScriptBuildState::Dirty)
		{
			m_ScriptCompileDebounceRemaining -= deltaSeconds;
			if (m_ScriptCompileDebounceRemaining <= 0.0f)
			{
				m_ScriptCompileDebounceRemaining = 0.65f;
				m_ScriptCompiler.StartCompile();
			}
		}
	}

	bool EditorLayer::IsSceneRunning() const
	{
		return m_SceneState != SceneState::Edit;
	}

	bool EditorLayer::PrepareManagedRuntime(bool allowWhileRunning)
	{
		if (IsSceneRunning() && !allowWhileRunning)
			return false;
		m_ScriptMetadata.Clear();
		Scripting::ScriptEngine::Get().SetRuntime({});
		auto fail = [this](std::string message)
		{
			m_ShowConsolePanel = true;
			m_PendingPanelFocus = "Console";
			m_ConsolePanel.Push(ConsoleMessageSeverity::Error, std::move(message),
				"Script Runtime");
			return false;
		};

		const std::filesystem::path managedDirectory =
			m_ScriptCompiler.GetManagedRuntimeDirectory();
		if (managedDirectory.empty())
			return fail("TomCat.ScriptHost outputs could not be located.");
		const std::filesystem::path assembly =
			m_ScriptCompiler.GetLastGoodAssemblyPath();
		std::filesystem::path pdb = assembly;
		pdb.replace_extension(".pdb");
		std::error_code pdbError;
		if (!std::filesystem::is_regular_file(pdb, pdbError) || pdbError)
			pdb.clear();

		std::string runtimeError;
		auto runtime = Scripting::CreateManagedScriptRuntime(managedDirectory,
			assembly, pdb, {}, &runtimeError);
		if (!runtime)
		{
			if (runtimeError.empty())
				runtimeError = "managed host initialization failed";
			return fail("The managed runtime could not be initialized: " + runtimeError);
		}

		std::string manifestJson;
		if (!runtime->ReadProjectMetadata(manifestJson))
			return fail("The generated C# script manifest could not be read.");
		std::string metadataError;
		if (!m_ScriptMetadata.ParseAndReplace(manifestJson, metadataError))
			return fail("The generated C# script manifest is invalid: " + metadataError);
		if (ReconcileManagedScriptFields(m_EditorScene))
			CommitImmediateSceneTransaction("Reconcile C# Fields");

		Scripting::ScriptEngine::Get().SetRuntime(std::move(runtime));
		return true;
	}

	bool EditorLayer::ReconcileManagedScriptFields(const Ref<Scene>& scene)
	{
		if (!scene)
			return false;
		bool changed = false;
		for (UUID entityID : scene->GetEntityOrder())
		{
			Entity entity = scene->FindEntityByUUID(entityID);
			if (!entity || !entity.HasComponent<CSharpScripts>())
				continue;
			for (CSharpScriptEntry& entry :
				entity.GetComponent<CSharpScripts>().Scripts)
			{
				const std::optional<EditorScriptMetadata> metadata =
					m_ScriptMetadata.Find(entry.ScriptAsset);
				if (!metadata)
					continue;
				if (!metadata->TypeName.empty()
					&& entry.LastKnownClassName != metadata->TypeName)
				{
					entry.LastKnownClassName = metadata->TypeName;
					changed = true;
				}
				changed = ReconcileScriptEntryFields(entry, *metadata) || changed;
			}
		}
		return changed;
	}

	namespace {
		std::unordered_set<AssetHandle> CollectStartupSceneDependencies(const Ref<Scene>& scene, AssetHandle sceneHandle)
		{
			std::unordered_set<AssetHandle> deps;
			auto& assets = AssetManager::Get();
			auto addWithTransitive = [&](AssetHandle root)
			{
				std::vector<AssetHandle> stack;
				stack.push_back(root);
				while (!stack.empty())
				{
					const AssetHandle h = stack.back();
					stack.pop_back();
					if (static_cast<uint64_t>(h) == 0 || !deps.insert(h).second)
						continue;
					if (const AssetMetadata* owner = assets.GetRegistry().GetSubAssetOwner(h))
						stack.push_back(owner->Handle);
					for (AssetHandle d : assets.GetDatabase().GetDependencies(h))
					{
						if (static_cast<uint64_t>(d) != 0)
							stack.push_back(d);
					}
				}
			};

			if (static_cast<uint64_t>(sceneHandle) != 0)
				addWithTransitive(sceneHandle);

			if (!scene)
				return deps;
			const auto& registry = scene->GetConstRegistry();
			for (auto raw : registry.view<const MeshComponent>())
			{
				const auto& mesh = registry.get<const MeshComponent>(raw);
				addWithTransitive(mesh.MeshHandle);
				addWithTransitive(mesh.AlbedoHandle);
				for (AssetHandle m : mesh.MaterialSlots)
				{
					addWithTransitive(m);
					if (auto mat = assets.GetRuntimeMaterial(m))
					{
						addWithTransitive(mat->Shader);
						for (const auto& tex : mat->Textures)
							addWithTransitive(tex.Texture);
					}
				}
			}
			for (auto raw : registry.view<const SkinnedMeshComponent>())
			{
				const auto& skin = registry.get<const SkinnedMeshComponent>(raw);
				addWithTransitive(skin.MeshHandle);
				addWithTransitive(skin.AlbedoHandle);
				addWithTransitive(skin.Skeleton);
				for (AssetHandle m : skin.MaterialSlots)
				{
					addWithTransitive(m);
					if (auto mat = assets.GetRuntimeMaterial(m))
					{
						addWithTransitive(mat->Shader);
						for (const auto& tex : mat->Textures)
							addWithTransitive(tex.Texture);
					}
				}
			}
			for (auto raw : registry.view<const Animator3DComponent>())
			{
				const auto& anim = registry.get<const Animator3DComponent>(raw);
				addWithTransitive(anim.Clip);
				addWithTransitive(anim.Runtime.Overlay.Clip);
			}
			for (auto raw : registry.view<const Environment3D>())
				addWithTransitive(registry.get<const Environment3D>(raw).Panorama);
			for (auto raw : registry.view<const SpriteRenderer>())
			{
				const auto& sr = registry.get<const SpriteRenderer>(raw);
				addWithTransitive(sr.SpriteHandle);
				addWithTransitive(sr.NormalMap);
				addWithTransitive(sr.MaterialHandle);
			}
			return deps;
		}
	}

	void EditorLayer::CancelPlayPreparation()
	{
		if (!m_PlayPrep.Active)
			return;
		m_PlayPrep = {};
		m_ConsolePanel.Push(ConsoleMessageSeverity::Info,
			"Play preparation cancelled (existing asset caches preserved).",
			"Scene Manager");
	}

	void EditorLayer::OnScenePlay(bool synchronous)
	{
		if (m_SceneState != SceneState::Edit || !m_EditorScene)
			return;
		if (m_PlayPrep.Active && !synchronous)
		{
			CancelPlayPreparation();
			return;
		}
		m_ConsolePanel.OnPlayStarted();
        m_ProfilerPanel.OnPlayStarted();
		if (m_SceneHistory.HasActiveTransaction())
			CommitSceneTransaction();
		auto blockPlay = [this](std::string message)
		{
			m_PlayPrep = {};
			m_ShowConsolePanel = true;
			m_PendingPanelFocus = "Console";
			m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
				std::move(message), "Scene Manager");
		};
		if (!m_CurrentProject)
		{
			blockPlay("Play requires an open project with BuildSettings.json.");
			return;
		}
		auto& assets = AssetManager::Get();
		const auto prepStart = std::chrono::steady_clock::now();
		const AssetCacheDiagnostics startDiag = assets.GetCacheDiagnostics();
		AssetRegistryChangeSet registryChanges;
		if (!assets.SyncRegistry(&registryChanges))
		{
			blockPlay("Play was blocked because the Asset Registry could not be synchronized.");
			return;
		}
		const AssetHandle currentSceneHandle = GetSavedEditorSceneHandle();
		if (static_cast<uint64_t>(currentSceneHandle) == 0)
		{
			blockPlay("Play requires the current Scene to be saved as a live Scene asset inside Assets.");
			return;
		}
		const BuildSettings& buildSettings = m_CurrentProject->GetBuildSettings();
		const bool currentSceneEnabled = std::any_of(buildSettings.Scenes.begin(),
			buildSettings.Scenes.end(), [currentSceneHandle](const BuildSceneSettings& scene)
			{
				return scene.Enabled && scene.Handle == currentSceneHandle;
			});
		if (!currentSceneEnabled)
		{
			blockPlay("Play was blocked because the current saved Scene is not enabled in Build Settings.");
			return;
		}
		const auto entry = std::find_if(buildSettings.Scenes.begin(),
			buildSettings.Scenes.end(), [&](const BuildSceneSettings& scene)
			{
				return scene.Enabled && scene.Handle == buildSettings.EntrySceneHandle;
			});
		const AssetMetadata* entryMetadata = entry != buildSettings.Scenes.end()
			? assets.GetRegistry().GetMetadata(buildSettings.EntrySceneHandle)
			: nullptr;
		if (!entryMetadata || entryMetadata->IsMissing
			|| entryMetadata->Type != AssetType::Scene)
		{
			blockPlay("Play requires an enabled, live Entry Scene in Build Settings.");
			return;
		}

		{
			ScriptBuildResult completed;
			(void)m_ScriptCompiler.PollCompile(completed);
			if (m_ScriptCompiler.IsCompileInProgress())
			{
				m_ShowConsolePanel = true;
				m_PendingPanelFocus = "Console";
				m_ConsolePanel.Push(ConsoleMessageSeverity::Warning,
					"Play is waiting for the background C# compilation to finish.",
					"Editor");
				return;
			}
			if (!m_ScriptCompiler.RefreshSourceState() ||
				!m_ScriptCompiler.IsCurrentSourceBuilt())
			{
				m_ShowConsolePanel = true;
				m_PendingPanelFocus = "Console";
				m_ScriptCompiler.StartCompile(true);
				m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
					"Play was blocked because the current C# sources have no validated "
					"build. Compilation is running in the background.",
					"Editor");
				return;
			}
		}

		m_PlayPrep = {};
		m_PlayPrep.Active = true;
		m_PlayPrep.StartupSceneHandle = currentSceneHandle;
		m_PlayPrep.RequiredAssets = CollectStartupSceneDependencies(m_EditorScene, currentSceneHandle);
		m_PlayPrep.StartedAt = prepStart;
		m_PlayPrep.StartDiagnostics = startDiag;
		if (assets.GetImportCoordinator().IsRunning())
		{
			m_PlayPrep.TargetScanSequence = assets.RequestAssetScan(true);
			m_PlayPrep.ScanCompleted = (m_PlayPrep.TargetScanSequence == 0)
				|| (assets.GetCompletedAssetScanSequence() >= m_PlayPrep.TargetScanSequence);
		}
		else
		{
			m_PlayPrep.ScanCompleted = true;
		}

		if (synchronous || m_AutomationStarting)
		{
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
			while (m_PlayPrep.Active && std::chrono::steady_clock::now() < deadline)
			{
				TickPlayPreparation();
				if (!m_PlayPrep.Active)
					return;
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			if (m_PlayPrep.Active)
				blockPlay("Play preparation timed out while waiting for startup asset imports.");
		}
		else
		{
			TickPlayPreparation();
		}
	}

	void EditorLayer::TickPlayPreparation()
	{
		if (!m_PlayPrep.Active)
			return;
		if (m_SceneState != SceneState::Edit || !m_EditorScene || !m_CurrentProject)
		{
			m_PlayPrep = {};
			return;
		}
		if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
		{
			CancelPlayPreparation();
			return;
		}

		auto& assets = AssetManager::Get();
		auto& coordinator = assets.GetImportCoordinator();
		(void)assets.PumpImportCoordinator();

		if (!m_PlayPrep.ScanCompleted)
		{
			if (!coordinator.IsRunning()
				|| assets.GetCompletedAssetScanSequence() >= m_PlayPrep.TargetScanSequence)
			{
				if (coordinator.IsRunning()
					&& assets.GetSucceededAssetScanSequence() < m_PlayPrep.TargetScanSequence)
				{
					// Scan completed with I/O failure; force direct on-demand verification
					// of required startup assets before entering Play.
					(void)assets.VerifyAssetDependenciesOnDemand(m_PlayPrep.RequiredAssets);
				}
				m_PlayPrep.ScanCompleted = true;
				m_PlayPrep.ScanMs = std::chrono::duration<double, std::milli>(
					std::chrono::steady_clock::now() - m_PlayPrep.StartedAt).count();
				(void)assets.PumpImportCoordinator();
			}
			else
			{
				return;
			}
		}

		if (coordinator.HasPendingImportsFor(m_PlayPrep.RequiredAssets))
			return;
		(void)assets.VerifyAssetDependenciesOnDemand(m_PlayPrep.RequiredAssets);

		for (AssetHandle handle : m_PlayPrep.RequiredAssets)
		{
			if (auto importErr = coordinator.GetLastImportError(handle))
			{
				const std::filesystem::path p = assets.ResolvePath(handle);
				const std::string label = p.empty()
					? ("Asset " + std::to_string(static_cast<uint64_t>(handle)))
					: PathToUTF8(p);
				m_PlayPrep = {};
				m_ShowConsolePanel = true;
				m_PendingPanelFocus = "Console";
				m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
					"Play was blocked because startup asset '" + label
					+ "' failed to import: " + *importErr, "Scene Manager");
				return;
			}
		}

		(void)FinalizeScenePlay();
	}

	bool EditorLayer::FinalizeScenePlay()
	{
		if (!m_PlayPrep.Active || m_SceneState != SceneState::Edit || !m_EditorScene || !m_CurrentProject)
		{
			m_PlayPrep = {};
			return false;
		}
		const PlayPreparationState prep = std::move(m_PlayPrep);
		m_PlayPrep = {};
		const AssetHandle currentSceneHandle = prep.StartupSceneHandle;
		const BuildSettings& buildSettings = m_CurrentProject->GetBuildSettings();
		auto blockPlay = [this](std::string message)
		{
			m_ShowConsolePanel = true;
			m_PendingPanelFocus = "Console";
			m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
				std::move(message), "Scene Manager");
		};

		if (!PrepareManagedRuntime())
			return false;
		// Publish the project's per-game data directories so gameplay save
		// APIs resolve identically in Play mode and in the packaged Player.
		{
			PlayerSettings playerSettings = m_CurrentProject->GetPlayerSettings();
			std::string settingsError;
			if (!NormalizeAndValidatePlayerSettings(playerSettings, settingsError))
			{
				blockPlay("Play was blocked because PlayerSettings are invalid: "
					+ settingsError);
				return false;
			}
			const auto gameDataPaths = m_AutomationStarting
                ? ApplicationPaths::ResolveGameDataPaths(m_CurrentProject->GetLibraryPath() / "Automation" / m_AutomationSession,
                    playerSettings.CompanyName, playerSettings.ProductName, playerSettings.SaveDirectory, playerSettings.LogDirectory, playerSettings.CrashDirectory)
                : ApplicationPaths::GetGameDataPaths(
				playerSettings.CompanyName, playerSettings.ProductName,
				playerSettings.SaveDirectory, playerSettings.LogDirectory,
				playerSettings.CrashDirectory);
			std::string dataError;
			if (!gameDataPaths)
				dataError = "LocalAppData or the game data paths are invalid";
			else
			{
				const std::array<std::filesystem::path, 4> directories = {
					gameDataPaths->Root, gameDataPaths->Saves,
					gameDataPaths->Logs, gameDataPaths->Crashes };
				for (const std::filesystem::path& directory : directories)
				{
					std::error_code directoryError;
					std::filesystem::create_directories(directory,
						directoryError);
					if (directoryError || !std::filesystem::is_directory(
						directory, directoryError) || directoryError)
					{
						dataError = "could not create game data directory: "
							+ directoryError.message();
						break;
					}
				}
			}
			if (!dataError.empty())
			{
				blockPlay("Play was blocked because game data initialization "
					"failed: " + dataError);
				return false;
			}
			ApplicationPaths::SetRuntimeGameDataPaths(*gameDataPaths);
		}
		if (!m_RuntimeSceneManager.ConfigureBuildSettings(buildSettings))
		{
			blockPlay("Play could not configure Build Settings: "
				+ m_RuntimeSceneManager.GetLastError());
			return false;
		}
		if (!m_RuntimeSceneManager.ActivateRuntime())
		{
			blockPlay("Play could not activate SceneManager: "
				+ m_RuntimeSceneManager.GetLastError());
			return false;
		}
		Window& applicationWindow = Application::Get().GetWindow();
		const glm::vec2 screenToFramebufferScale{
			applicationWindow.GetScreenToFramebufferScaleX(),
			applicationWindow.GetScreenToFramebufferScaleY() };
		const FramebufferSpecification& gameFramebufferSpec =
			m_GameFramebuffer->GetSpecification();
		m_RuntimeSceneManager.SetViewportSize(gameFramebufferSpec.Width,
			gameFramebufferSpec.Height);
		m_RuntimeSceneManager.SetRuntimeUIViewportMetrics(
			m_ShowGamePanel ? m_GameViewportBounds[0] : glm::vec2(-1000000.0f),
			applicationWindow.GetDPIScale(), screenToFramebufferScale);
        if (m_AutomationStarting)
        {
            m_RuntimeSceneManager.SetViewportSize(m_AutomationWidth, m_AutomationHeight);
            m_RuntimeSceneManager.SetRuntimeUIViewportMetrics({0, 0}, 1.0f, {1, 1});
            Scripting::ScriptEngine::Get().SetInputEnabled(true);
            Scripting::ScriptEngine::Get().CaptureInputState();
        }
		const auto copyStart = std::chrono::steady_clock::now();
		Ref<Scene> preparedScene = Scene::Copy(m_EditorScene);
		const double copyMs = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - copyStart).count();
		if (!preparedScene || !m_RuntimeSceneManager.StartPreparedScene(
			preparedScene, currentSceneHandle))
		{
			const std::string detail = preparedScene
				? m_RuntimeSceneManager.GetLastError() : "the Editor Scene could not be copied";
			m_RuntimeSceneManager.Stop();
			blockPlay("Play could not start the current build Scene: " + detail);
			return false;
		}
		m_ActiveScene = m_RuntimeSceneManager.GetActiveScene();
		m_ContentBrowserPanel.SetActiveScenePath(m_EditorScenePath);
		m_SceneState = SceneState::Play;
		m_PlayScriptDirtyNoticeShown = false;
		m_StepRequested = false;
		m_SceneHierarchyPanel.SetColliderEditingAllowed(false);
		m_SceneHierarchyPanel.SetContext(m_ActiveScene, false, true);
		ResetSceneInteractionState();

		const double totalMs = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - prep.StartedAt).count();
		const AssetCacheDiagnostics endDiag = AssetManager::Get().GetCacheDiagnostics();
		TC_Core_Info("[PlayStart] total={:.2f}ms scan={:.2f}ms copy={:.2f}ms | deps={} | texHits={} texDecodes={} modelHits={} modelBuilds={} globalInvalidations={}",
			totalMs, prep.ScanMs, copyMs, prep.RequiredAssets.size(),
			endDiag.TextureCacheHits - prep.StartDiagnostics.TextureCacheHits,
			endDiag.TextureDecodes - prep.StartDiagnostics.TextureDecodes,
			endDiag.ModelCacheHits - prep.StartDiagnostics.ModelCacheHits,
			endDiag.ModelBuilds - prep.StartDiagnostics.ModelBuilds,
			endDiag.GlobalInvalidations - prep.StartDiagnostics.GlobalInvalidations);

		// 切换到Game窗口焦点
		ImGui::SetWindowFocus("Game");
		return true;
	}

	void EditorLayer::OnScenePause()
	{
		if (m_SceneState == SceneState::Play)
			m_SceneState = SceneState::Pause;
		else if (m_SceneState == SceneState::Pause)
			m_SceneState = SceneState::Play;
		m_StepRequested = false;
	}

	void EditorLayer::OnSceneStep()
	{
		if (m_SceneState == SceneState::Pause)
			m_StepRequested = true;
	}

	void EditorLayer::OnSceneStop()
	{
        struct InputCleanup { ~InputCleanup() { Input::ClearAutomationFrame(); } } inputCleanup;
		if (m_PlayPrep.Active)
		{
			CancelPlayPreparation();
			return;
		}
		if (!IsSceneRunning())
			return;

		m_RuntimeSceneManager.Stop();
		m_ActiveScene = m_EditorScene;
		m_ContentBrowserPanel.SetActiveScenePath(m_EditorScenePath);
		m_SceneState = SceneState::Edit;
		m_PlayScriptDirtyNoticeShown = false;
		m_ScriptSourcePollCountdown = 0.0f;
		m_ScriptCompileDebounceRemaining = 0.35f;
		m_StepRequested = false;
		ResizeSceneForGameView(m_ActiveScene);
		m_SceneHierarchyPanel.SetContext(m_ActiveScene, false, true);
		m_SceneHierarchyPanel.SetColliderEditingAllowed(true);
		ResetSceneInteractionState();

		// 切换到Scene窗口焦点
		ImGui::SetWindowFocus("Scene");
	}

	void EditorLayer::OnSceneRestartFast()
	{
		if (!IsSceneRunning() || !m_ActiveScene)
			return;
		auto blockRestart = [this](std::string message)
		{
			m_ShowConsolePanel = true;
			m_PendingPanelFocus = "Console";
			m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
				std::move(message), "Editor");
		};
		{
			ScriptBuildResult completed;
			(void)m_ScriptCompiler.PollCompile(completed);
			if (m_ScriptCompiler.IsCompileInProgress())
			{
				m_ConsolePanel.Push(ConsoleMessageSeverity::Warning,
					"Fast restart is waiting for the background C# compilation to finish.",
					"Editor");
				return;
			}
			if (!m_ScriptCompiler.RefreshSourceState()
				|| !m_ScriptCompiler.IsCurrentSourceBuilt())
			{
				m_ShowConsolePanel = true;
				m_PendingPanelFocus = "Console";
				m_ScriptCompiler.StartCompile(true);
				m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
					"Fast restart was blocked because the current C# sources have no "
					"validated build. Compilation is running in the background.",
					"Editor");
				return;
			}
		}
		// Keep the runtime Scene (entities, physics, audio): destroy only the
		// managed session, then rebuild it from the live entity state with a
		// freshly loaded script assembly. Statics restart; runtime-created
		// entities and live field values are preserved.
		m_ActiveScene->DetachRuntimeScripts();
		if (!PrepareManagedRuntime(true) || !m_ActiveScene->StartRuntimeScripts())
		{
			// Never leave the editor half-running; a failed restart degrades
			// to the ordinary Stop.
			blockRestart("Fast restart failed; Play was stopped.");
			OnSceneStop();
			return;
		}
		m_SceneState = SceneState::Play;
		m_PlayScriptDirtyNoticeShown = false;
		m_StepRequested = false;
	}

	void EditorLayer::ResizeSceneForGameView(const Ref<Scene>& scene)
	{
		Window& applicationWindow = Application::Get().GetWindow();
		const GameViewResolutionPreset& resolution =
			kGameViewResolutions[static_cast<size_t>(std::clamp(
				m_GameViewResolutionIndex, 0,
				static_cast<int>(kGameViewResolutions.size()) - 1))];
		const uint32_t width = resolution.Width > 0
			? resolution.Width
			: ToFramebufferExtent(m_GameViewportSize.x,
				applicationWindow.GetScreenToFramebufferScaleX());
		const uint32_t height = resolution.Height > 0
			? resolution.Height
			: ToFramebufferExtent(m_GameViewportSize.y,
				applicationWindow.GetScreenToFramebufferScaleY());
		if (scene && width > 0 && height > 0)
			scene->OnViewportResize(width, height);
	}

	void EditorLayer::CommitRuntimeSceneTransition()
	{
		if (!IsSceneRunning())
			return;
		const AssetHandle previousSceneHandle = m_RuntimeSceneManager.GetActiveSceneHandle();
		const size_t previousSceneCount = m_RuntimeSceneManager.GetLoadedSceneHandles().size();
		const bool hadPendingOperation = m_RuntimeSceneManager.HasPendingTransition();
		const bool committed = m_RuntimeSceneManager.CommitPendingTransition();
		Ref<Scene> runtimeScene = m_RuntimeSceneManager.GetActiveScene();
		if (!runtimeScene)
		{
			m_ShowConsolePanel = true;
			m_PendingPanelFocus = "Console";
			m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
				"Runtime scene transition failed: " + m_RuntimeSceneManager.GetLastError(),
				"Scene Manager");
			OnSceneStop();
			return;
		}
		if (runtimeScene != m_ActiveScene
			|| previousSceneHandle != m_RuntimeSceneManager.GetActiveSceneHandle()
			|| previousSceneCount != m_RuntimeSceneManager.GetLoadedSceneHandles().size()
			|| (committed && hadPendingOperation && !m_RuntimeSceneManager.HasPendingTransition()))
		{
			m_ActiveScene = std::move(runtimeScene);
			ResizeSceneForGameView(m_ActiveScene);
			m_SceneHierarchyPanel.SetContext(m_ActiveScene, false, true);
			const std::filesystem::path activeScenePath =
				AssetManager::Get().ResolvePath(
					m_RuntimeSceneManager.GetActiveSceneHandle());
			m_ContentBrowserPanel.SetActiveScenePath(activeScenePath);
			ResetSceneInteractionState();
		}
		if (!committed)
		{
			m_ShowConsolePanel = true;
			m_PendingPanelFocus = "Console";
			m_ConsolePanel.Push(ConsoleMessageSeverity::Error,
				"Runtime scene transition failed: " + m_RuntimeSceneManager.GetLastError(),
				"Scene Manager");
		}
	}

	void EditorLayer::InvalidateScenePicking(bool clearHovered)
	{
		++m_PickSceneToken;
		m_LastHoverPick = {};
		if (clearHovered)
			m_HoveredEntity = {};
	}

	void EditorLayer::ResetSceneInteractionState()
	{
		if (m_GizmoTransactionActive)
		{
			m_GizmoTransactionActive = false;
			CommitSceneTransaction();
		}
		InvalidateScenePicking(true);
		m_ViewportCameraDragOwned = false;
		m_GizmoDragActive = false;
		m_GizmoHandleHovered = false;
		m_Viewport.ResetRectTransformEditState();
		m_Viewport.ResetColliderEditState();
	}

}
