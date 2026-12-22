#include "tcpch.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "AssetManager.h"
#include "AssetManagerInternal.h"
#include "AssetJobSystem.h"
#include "SpriteAsset.h"
#include "ShaderArtifact.h"
#include "TextureArtifact.h"

#include "TomCat/Audio/AudioEngine.h"
#include "TomCat/Module/ModuleSystem.h"
#include "TomCat/Module/ModulePackage.h"
#include "TomCat/Project/Project.h"
#include "TomCat/Renderer/Font.h"
#include "TomCat/Renderer/Shader.h"
#include "TomCat/Runtime/RuntimeCompatibility.h"
#include "TomCat/Scene/Serialization/AssetReferenceVisitor.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"
#include "TomCat/Scene/Serialization/PrefabLink.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Scripting/ScriptField.h"
#include "TomCat/Scripting/ScriptTypes.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <new>
#include <span>
#include <sstream>
#include <type_traits>
#include <unordered_set>

#include <yaml-cpp/yaml.h>

namespace TomCat {

	using namespace AssetManagerDetail;

	namespace AssetManagerDetail {

		bool IsCurrentAsset(AssetDatabase& database,
			const AssetMetadata& metadata, AssetType expectedType)
		{
			if (metadata.IsMissing || metadata.Type != expectedType
				|| static_cast<uint64_t>(metadata.Handle) == 0)
				return false;
			const std::optional<AssetMetadata> current =
				database.GetMetadataSnapshot(metadata.FilePath);
			return current && current->Handle == metadata.Handle
				&& !current->IsMissing && current->Type == expectedType;
		}

	}

	AssetManager& AssetManager::Get()
	{
		static AssetManager manager;
		return manager;
	}

	bool AssetManager::Initialize(const std::filesystem::path& assetRoot,
		const std::filesystem::path& libraryRoot,
		AssetScanManifest* prebuiltManifest)
	{
		if (AssetJobSystem::Get().IsWorkerThread())
		{
			TC_Core_Error("AssetManager cannot be initialized from an asset worker thread");
			return false;
		}
		Shutdown();
		if (assetRoot.empty() || libraryRoot.empty())
		{
			TC_Core_Error("AssetManager requires non-empty Assets and Library roots");
			return false;
		}

		AssetScanManifest localManifest;
		AssetScanManifest* sharedManifest = prebuiltManifest;
		if (!sharedManifest)
		{
			if (AssetScanSnapshotCodec::BuildSharedManifest(assetRoot, libraryRoot, localManifest))
				sharedManifest = &localManifest;
		}

		AssetImportCoordinatorOptions importOptions;
		importOptions.Backend = RendererAPI::GetAPI() == RendererAPI::API::Vulkan ? "vulkan" : "opengl";
		m_RegistryInitialized = m_Registry.Initialize(assetRoot, libraryRoot, sharedManifest);
		if (m_RegistryInitialized && sharedManifest && m_Registry.GetLastMetrics().MetaFilesWritten > 0)
		{
			// Newly generated .tcmeta files were written after the initial directory walk;
			// register them in sharedManifest so the watcher does not treat them as external adds.
			for (const auto& [h, meta] : m_Registry.GetAssets())
			{
				(void)h;
				const std::filesystem::path metaAbs = AssetRegistry::GetMetadataPath(m_Registry.GetFileSystemPath(meta.Handle));
				const std::filesystem::path metaRel = AssetRegistry::GetMetadataPath(meta.FilePath).lexically_normal();
				const std::string key = AssetScanManifest::MakeFileKey(metaRel);
				if (!sharedManifest->Entries.contains(key))
				{
					std::error_code ec;
					const uint64_t sz = static_cast<uint64_t>(std::filesystem::file_size(metaAbs, ec));
					const auto wt = !ec ? std::filesystem::last_write_time(metaAbs, ec) : std::filesystem::file_time_type{};
					if (!ec)
					{
						AssetScanFileEntry e;
						e.AbsolutePath = metaAbs;
						e.RelativePath = metaRel;
						e.FileSize = sz;
						e.WriteTime = wt;
						e.WriteTimeTicks = AssetScanManifest::FileWriteTimeToTicks(wt);
						e.IsMetaFile = true;
						e.StatChanged = true;
						sharedManifest->Entries.insert_or_assign(key, std::move(e));
						++sharedManifest->TotalFiles;
						++sharedManifest->MetaFiles;
					}
				}
			}
		}
		if (!m_RegistryInitialized)
		{
			m_Registry.Shutdown();
			TC_Core_Error("Failed to initialize the asset registry for '{0}'", PathToUTF8(assetRoot));
		}
		else if (!m_Database.Initialize(m_Registry, libraryRoot, sharedManifest))
		{
			m_Registry.Shutdown();
			m_RegistryInitialized = false;
			TC_Core_Error("Failed to initialize the asset database for '{0}'",
				PathToUTF8(assetRoot));
		}
		else if (!m_ImportCoordinator.Initialize(m_Registry, m_Database, assetRoot, importOptions, sharedManifest, libraryRoot) ||
			!m_ImportCoordinator.Start())
		{
			// Import remains usable through explicit calls if the authoring-only
			// monitor cannot start.
			m_ImportCoordinator.Shutdown();
			TC_Core_Warn("Asset file monitoring is unavailable for '{0}'",
				PathToUTF8(assetRoot));
		}
		if (m_RegistryInitialized)
		{
			++m_ProjectGeneration;
			EnableAsyncLoads();
		}
		return m_RegistryInitialized;
	}

	bool AssetManager::CommitPreparedProject(PreparedProjectAssets& prepared)
	{
		if (AssetJobSystem::Get().IsWorkerThread())
		{
			TC_Core_Error("AssetManager project commit is not allowed from an asset worker thread");
			return false;
		}
		if (!prepared.Prepared || !prepared.Project || !prepared.StagedRegistry.IsInitialized())
			return false;

		Shutdown();
		m_Registry.Swap(prepared.StagedRegistry);
		m_RegistryInitialized = m_Registry.IsInitialized();
		if (m_RegistryInitialized && m_Registry.GetLastMetrics().MetaFilesWritten > 0)
		{
			for (const auto& [h, meta] : m_Registry.GetAssets())
			{
				(void)h;
				const std::filesystem::path metaAbs = AssetRegistry::GetMetadataPath(m_Registry.GetFileSystemPath(meta.Handle));
				const std::filesystem::path metaRel = AssetRegistry::GetMetadataPath(meta.FilePath).lexically_normal();
				const std::string key = AssetScanManifest::MakeFileKey(metaRel);
				if (!prepared.SharedManifest.Entries.contains(key))
				{
					std::error_code ec;
					const uint64_t sz = static_cast<uint64_t>(std::filesystem::file_size(metaAbs, ec));
					const auto wt = !ec ? std::filesystem::last_write_time(metaAbs, ec) : std::filesystem::file_time_type{};
					if (!ec)
					{
						AssetScanFileEntry e;
						e.AbsolutePath = metaAbs;
						e.RelativePath = metaRel;
						e.FileSize = sz;
						e.WriteTime = wt;
						e.WriteTimeTicks = AssetScanManifest::FileWriteTimeToTicks(wt);
						e.IsMetaFile = true;
						e.StatChanged = true;
						prepared.SharedManifest.Entries.insert_or_assign(key, std::move(e));
						++prepared.SharedManifest.TotalFiles;
						++prepared.SharedManifest.MetaFiles;
					}
				}
			}
		}

		const std::filesystem::path assetRoot = prepared.Project->GetAssetPath();
		const std::filesystem::path libraryRoot = prepared.Project->GetLibraryPath();
		AssetImportCoordinatorOptions importOptions;
		importOptions.Backend = RendererAPI::GetAPI() == RendererAPI::API::Vulkan ? "vulkan" : "opengl";

		if (!m_Database.Initialize(m_Registry, libraryRoot, &prepared.SharedManifest))
		{
			m_Registry.Shutdown();
			m_RegistryInitialized = false;
			TC_Core_Error("Failed to commit asset database for '{0}'", PathToUTF8(assetRoot));
			return false;
		}
		if (!m_ImportCoordinator.Initialize(m_Registry, m_Database, assetRoot, importOptions,
				&prepared.SharedManifest, libraryRoot) ||
			!m_ImportCoordinator.Start())
		{
			m_ImportCoordinator.Shutdown();
			TC_Core_Warn("Asset file monitoring is unavailable for '{0}'", PathToUTF8(assetRoot));
		}

		++m_ProjectGeneration;
		EnableAsyncLoads();
		m_AuthoringProject = prepared.Project;
		m_UsesProjectConfiguration = true;

		BuildSettings repaired = prepared.Project->GetBuildSettings();
		bool changed = false;
		for (BuildSceneSettings& scene : repaired.Scenes)
		{
			const std::optional<AssetMetadata> metadata =
				m_Database.GetMetadataSnapshot(scene.Handle);
			if (metadata && IsCurrentAsset(m_Database, *metadata, AssetType::Scene)
				&& metadata->FilePath != scene.PathHint)
			{
				scene.PathHint = metadata->FilePath;
				changed = true;
			}
		}
		if (changed && !prepared.Project->SetBuildSettings(repaired))
			TC_Core_Warn("Build scene paths were resolved by Handle, but BuildSettings.json could not be repaired");
		return true;
	}

	bool AssetManager::SetProject(const Ref<Project>& project,
		AssetScanManifest* prebuiltManifest)
	{
		if (AssetJobSystem::Get().IsWorkerThread())
		{
			TC_Core_Error("AssetManager project changes are not allowed from an asset worker thread");
			return false;
		}
		if (!project || project->GetProjectPath().empty())
		{
			Shutdown();
			return project == nullptr;
		}
		if (!Initialize(project->GetAssetPath(), project->GetLibraryPath(), prebuiltManifest))
			return false;
		m_AuthoringProject = project;
		m_UsesProjectConfiguration = true;

		BuildSettings repaired = project->GetBuildSettings();
		bool changed = false;
		for (BuildSceneSettings& scene : repaired.Scenes)
		{
			const std::optional<AssetMetadata> metadata =
				m_Database.GetMetadataSnapshot(scene.Handle);
			if (metadata && IsCurrentAsset(m_Database, *metadata, AssetType::Scene)
				&& metadata->FilePath != scene.PathHint)
			{
				scene.PathHint = metadata->FilePath;
				changed = true;
			}
		}
		if (changed && !project->SetBuildSettings(repaired))
			TC_Core_Warn("Build scene paths were resolved by Handle, but BuildSettings.json could not be repaired");
		return true;
	}

	std::optional<uint32_t> AssetManager::GetCookedBuildSceneIndex(AssetHandle handle) const
	{
		if (!IsCookedPackageMounted() || static_cast<uint64_t>(handle) == 0)
			return std::nullopt;
		const auto found = std::find(m_CookedBuildSceneHandles.begin(),
			m_CookedBuildSceneHandles.end(), handle);
		if (found == m_CookedBuildSceneHandles.end())
			return std::nullopt;
		return static_cast<uint32_t>(std::distance(m_CookedBuildSceneHandles.begin(), found));
	}

	AssetHandle AssetManager::GetCookedBuildSceneHandle(uint32_t index) const
	{
		if (!IsCookedPackageMounted() || index >= m_CookedBuildSceneHandles.size())
			return AssetHandle(0);
		return m_CookedBuildSceneHandles[index];
	}

	Physics2DSettings AssetManager::GetPhysics2DSettings() const
	{
		if (IsCookedPackageMounted())
			return m_CookedPhysics2DSettings;
		if (const Ref<Project> project = m_AuthoringProject.lock())
			return project->GetSettings().Physics2D;
		return Physics2DSettings{};
	}

	int AssetManager::ResolveRenderQuality(int sceneQuality) const
	{
		if (m_QualityOverride >= 0 && m_QualityOverride <= 3) return m_QualityOverride;
		if (sceneQuality > 0 && sceneQuality <= 3) return sceneQuality;
		if (IsCookedPackageMounted()) return m_CookedPlayerSettings.RenderQuality;
		if (auto project=m_AuthoringProject.lock()) return project->GetPlayerSettings().RenderQuality;
		return 0;
	}

	Physics3DSettings AssetManager::GetPhysics3DSettings() const
	{
		if (IsCookedPackageMounted())
			return m_CookedPhysics3DSettings;
		if (const Ref<Project> project = m_AuthoringProject.lock())
			// The shared conversion keeps the capacity knobs and the runtime
			// settings on one path, so a new knob cannot be added to the project
			// and then silently dropped here.
			return ToRuntimePhysics3DSettings(project->GetSettings().Physics3D);
		return Physics3DSettings{};
	}

	void AssetManager::Shutdown()
	{
		SetRenderOverride(-1);
		const auto waitStart = std::chrono::steady_clock::now();
		if (!StopAndWaitForAsyncLoads())
		{
			TC_Core_Error("AssetManager shutdown was rejected on an asset worker thread");
			return;
		}
		m_ImportCoordinator.Shutdown();
		m_LastShutdownWaitMs = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - waitStart).count();
		++m_ProjectGeneration;
        m_RenderOwners.clear();
        m_StreamingEnabled=false;
        InvalidateAllRuntimeResources("AssetManager::Shutdown");
		{
			std::lock_guard<std::mutex> lock(m_CookedPackageMutex);
			m_CookedPackageStream.close();
			m_CookedPackageStream.clear();
		}
		m_CookedEntries.clear();
		m_CookedPackagePath.clear();
		m_CookedPackageSize = 0;
		m_CookedPackageVersion = 0;
		m_CookedEntrySceneHandle = AssetHandle(0);
		m_CookedBuildSceneHandles.clear();
		m_CookedPhysics2DSettings = Physics2DSettings{};
		m_CookedPhysics3DSettings = Physics3DSettings{};
		m_CookedPlayerSettings = PlayerSettings{};
		m_CookedManagedPayload.reset();
		m_CookedModulePayload.clear();
		m_ManagedCookPayloadOverride.reset();
		m_AuthoringProject.reset();
		m_UsesProjectConfiguration = false;
		m_Database.Shutdown();
		m_Registry.Shutdown();
		m_RegistryInitialized = false;
	}

	bool AssetManager::BeginAsyncLoad()
	{
		std::lock_guard lock(m_AsyncLoadMutex);
		if (!m_AcceptingAsyncLoads)
			return false;
		++m_AsyncLoadsInFlight;
		return true;
	}

	void AssetManager::FinishAsyncLoad() noexcept
	{
		bool becameIdle = false;
		{
			std::lock_guard lock(m_AsyncLoadMutex);
			if (m_AsyncLoadsInFlight == 0)
				return;
			becameIdle = --m_AsyncLoadsInFlight == 0;
		}
		if (becameIdle)
			m_AsyncLoadsIdle.notify_all();
	}

	void AssetManager::EnableAsyncLoads()
	{
		std::lock_guard lock(m_AsyncLoadMutex);
		m_AcceptingAsyncLoads = true;
	}

	bool AssetManager::StopAndWaitForAsyncLoads()
	{
		if (AssetJobSystem::Get().IsWorkerThread())
			return false;
		std::unique_lock lock(m_AsyncLoadMutex);
		m_AcceptingAsyncLoads = false;
		m_AsyncLoadsIdle.wait(lock,
			[this]() { return m_AsyncLoadsInFlight == 0; });
		return true;
	}

	void AssetManager::NotifyGraphicsDeviceChanged(const char* reason)
	{
		++m_GraphicsDeviceGeneration;
		InvalidateAllRuntimeResources(reason ? reason : "graphics device changed");
	}

	void AssetManager::InvalidateAllRuntimeResources(const char* reason)
	{
		m_CacheDiagnostics.LastGlobalInvalidationReason = reason ? reason : "explicit";
		ReleaseAll();
	}

	bool AssetManager::SyncRegistry(AssetRegistryChangeSet* outChanges)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted())
			return false;
		++m_CacheDiagnostics.RegistrySyncCalls;
		const AssetRegistry::AssetMap before = m_Registry.GetAssets();
		const bool complete = m_Database.RefreshRegistry();
		const AssetRegistry::AssetMap& after = m_Registry.GetAssets();

		AssetRegistryChangeSet changes;
		changes.RefreshComplete = complete;

		auto appendSubAssets = [](const AssetMetadata& meta, std::vector<AssetHandle>& dst)
		{
			for (const AssetSubAsset& sub : meta.SubAssets)
				if (static_cast<uint64_t>(sub.Handle) != 0)
					dst.push_back(sub.Handle);
		};

		for (const auto& [handle, beforeMeta] : before)
		{
			const auto afterIt = after.find(handle);
			if (afterIt == after.end())
			{
				changes.Removed.push_back(handle);
				appendSubAssets(beforeMeta, changes.AffectedSubAssets);
			}
			else if (!(beforeMeta == afterIt->second))
			{
				changes.Modified.push_back(handle);
				appendSubAssets(beforeMeta, changes.AffectedSubAssets);
				appendSubAssets(afterIt->second, changes.AffectedSubAssets);
			}
		}
		for (const auto& [handle, afterMeta] : after)
		{
			if (!before.contains(handle))
			{
				changes.Added.push_back(handle);
				appendSubAssets(afterMeta, changes.AffectedSubAssets);
			}
		}

		if (changes.HasAnyChange())
		{
			++m_CacheDiagnostics.RegistryChangedSyncs;
			std::unordered_set<AssetHandle> invalidSet;
			auto addWithSubAssets = [&](AssetHandle h)
			{
				if (static_cast<uint64_t>(h) == 0)
					return;
				invalidSet.insert(h);
				if (auto it = before.find(h); it != before.end())
					for (const auto& sub : it->second.SubAssets)
						if (static_cast<uint64_t>(sub.Handle) != 0) invalidSet.insert(sub.Handle);
				if (auto it = after.find(h); it != after.end())
					for (const auto& sub : it->second.SubAssets)
						if (static_cast<uint64_t>(sub.Handle) != 0) invalidSet.insert(sub.Handle);
			};

			for (AssetHandle h : changes.Removed)
			{
				addWithSubAssets(h);
				for (AssetHandle dep : m_Database.GetDependents(h, true))
					addWithSubAssets(dep);
			}
			for (AssetHandle h : changes.Modified)
			{
				addWithSubAssets(h);
				for (AssetHandle dep : m_Database.GetDependents(h, true))
					addWithSubAssets(dep);
			}

			if (!invalidSet.empty())
			{
				std::vector<AssetHandle> invalidList(invalidSet.begin(), invalidSet.end());
				ReleaseHandles(invalidList);
			}

			// Newly added handles (and their sub-assets) should clear stale missing/failure
			// placeholders and notify consumers without evicting unrelated live caches.
			if (!changes.Added.empty())
			{
				std::unordered_set<AssetHandle> addedSet;
				for (AssetHandle h : changes.Added)
				{
					if (!invalidSet.contains(h)) addedSet.insert(h);
					if (auto it = after.find(h); it != after.end())
					{
						for (const auto& sub : it->second.SubAssets)
							if (static_cast<uint64_t>(sub.Handle) != 0 && !invalidSet.contains(sub.Handle))
								addedSet.insert(sub.Handle);
					}
				}
				if (!addedSet.empty())
				{
					++m_ImportRevision;
					{
						std::lock_guard lock(m_TextureStreamingMutex);
						for (AssetHandle h : addedSet)
							m_TextureFailures.erase(h);
					}
					for (AssetHandle h : addedSet)
					{
						ForgetRender(h);
                        RecordImportHandleChangeLocked(h);
						if (auto it = m_TextureCache.find(h); it != m_TextureCache.end() && it->second == m_MissingTexture)
							m_TextureCache.erase(it);
						if (auto it = m_MaterialCache.find(h); it != m_MaterialCache.end() && !it->second)
							m_MaterialCache.erase(it);
					}
				}
			}
		}

		if (outChanges)
			*outChanges = std::move(changes);
		return complete;
	}

	bool AssetManager::Refresh(bool invalidateRuntimeResources)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted())
			return false;
		if (!invalidateRuntimeResources)
			return SyncRegistry();
		m_ImportCoordinator.CancelPendingImports();
		const bool complete = m_Database.RefreshRegistry();
		InvalidateAllRuntimeResources("AssetManager::Refresh(true)");
		return complete;
	}

	AssetHandle AssetManager::ImportAsset(const std::filesystem::path& path)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted())
			return AssetHandle(0);
		// The registry write takes the database commit lock, so running imports
		// need not be drained; only the jobs of affected handles are cancelled.
		const AssetRegistry::AssetMap before = m_Registry.GetAssets();
		const AssetHandle handle = m_Database.ImportAsset(path);
		const AssetRegistry::AssetMap& after = m_Registry.GetAssets();
		std::unordered_set<AssetHandle> affected;
		auto addSubs = [&](const AssetMetadata& meta)
		{
			for (const AssetSubAsset& sub : meta.SubAssets)
				if (static_cast<uint64_t>(sub.Handle) != 0) affected.insert(sub.Handle);
		};
		for (const auto& [h, meta] : before)
		{
			auto it = after.find(h);
			if (it == after.end() || !(meta == it->second))
			{
				affected.insert(h);
				addSubs(meta);
				if (it != after.end()) addSubs(it->second);
			}
		}
		for (const auto& [h, meta] : after)
		{
			if (!before.contains(h))
			{
				affected.insert(h);
				addSubs(meta);
			}
		}
		if (static_cast<uint64_t>(handle) != 0)
			affected.insert(handle);
		if (!affected.empty())
		{
			m_ImportCoordinator.CancelImportsFor(affected);
			std::vector<AssetHandle> list(affected.begin(), affected.end());
			ReleaseHandles(list);
		}
		return handle;
	}

	bool AssetManager::SetImportSettings(AssetHandle handle,
		const AssetImportSettings& settings)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted() ||
			static_cast<uint64_t>(handle) == 0)
			return false;
		if (!m_Database.SetImportSettings(handle, settings))
			return false;
		// Only this asset's jobs are superseded; unrelated imports keep running.
		m_ImportCoordinator.CancelImportsFor({ handle });
		Release(handle);
		(void)m_ImportCoordinator.RequestReimport(handle);
		return true;
	}

	size_t AssetManager::PumpImportCoordinator(
		const AssetImportCoordinator::Callback& callback)
	{
		return m_ImportCoordinator.PumpMainThread(
			[this, &callback](const AssetImportEvent& event)
			{
				if (event.ContentUnchanged)
				{
					if (callback)
						callback(event);
					return;
				}
				++m_ImportRevision;
				if (static_cast<uint64_t>(event.Handle) != 0)
				{
					RecordImportHandleChangeLocked(event.Handle);
					Release(event.Handle);
				}
				else
				{
					m_GlobalImportResetRevision = m_ImportRevision;
					m_ImportChangeLog.clear();
				}
				if (callback)
					callback(event);
			});
	}

	void AssetManager::EvictSharedRenderCaches(const std::unordered_set<AssetHandle>& handles)
	{
		if (handles.empty())
			return;
		for (AssetHandle handle : handles)
		{
			const uint64_t raw = static_cast<uint64_t>(handle);
			m_SharedMeshCache.erase(raw);
			m_SharedSkeletonCache.erase(raw);
		}
		std::erase_if(m_WarmSharedResources, [&](const WarmSharedResource& entry)
		{
			return handles.contains(entry.Handle);
		});
	}

	void AssetManager::ClearSharedRenderCaches()
	{
		m_SharedMeshCache.clear();
		m_SharedSkeletonCache.clear();
		m_WarmSharedResources.clear();
	}

	void AssetManager::SetWarmSharedResourceCapacity(size_t capacity)
	{
		m_WarmSharedResourceCapacity = capacity;
		while (m_WarmSharedResources.size() > m_WarmSharedResourceCapacity)
			m_WarmSharedResources.pop_front();
	}

	void AssetManager::TouchWarmSharedResource(AssetHandle handle, const Ref<Mesh>& geometry,
		const Ref<Model>& model, const Ref<const SkeletonArtifact>& skeleton)
	{
		if (m_WarmSharedResourceCapacity == 0 || static_cast<uint64_t>(handle) == 0)
			return;
		auto it = std::find_if(m_WarmSharedResources.begin(), m_WarmSharedResources.end(),
			[handle](const WarmSharedResource& e) { return e.Handle == handle; });
		WarmSharedResource entry;
		if (it != m_WarmSharedResources.end())
		{
			entry = std::move(*it);
			m_WarmSharedResources.erase(it);
		}
		else
		{
			entry.Handle = handle;
		}
		if (geometry) entry.Geometry = geometry;
		if (model) entry.ImportedModel = model;
		if (skeleton) entry.Skeleton = skeleton;
		m_WarmSharedResources.push_back(std::move(entry));
		while (m_WarmSharedResources.size() > m_WarmSharedResourceCapacity)
			m_WarmSharedResources.pop_front();
	}

	void AssetManager::Release(AssetHandle handle)
	{
		if (static_cast<uint64_t>(handle) == 0)
			return;
		std::unordered_set<AssetHandle> affected;
		affected.insert(handle);
		if (m_RegistryInitialized)
		{
			if (const AssetMetadata* metadata = m_Registry.GetMetadata(handle))
			{
				for (const AssetSubAsset& child : metadata->SubAssets)
					if (static_cast<uint64_t>(child.Handle) != 0)
						affected.insert(child.Handle);
			}
		}
		std::vector<AssetHandle> list(affected.begin(), affected.end());
		ReleaseHandles(list);
	}

	void AssetManager::ReleaseAll()
	{
		for (auto& [handle,request]:m_RenderRequests) request.Cancel->Cancel();
        m_RenderRequests.clear(); m_RenderQueue.clear(); m_Running.clear();
        m_Resident.clear(); m_StreamFailures.clear(); m_StreamStats={}; m_NextResident=AssetHandle(0); m_ColdScanRemaining=0;
        ++m_CacheDiagnostics.GlobalInvalidations;
		++m_ImportRevision;
		m_GlobalImportResetRevision = m_ImportRevision;
		m_ImportChangeLog.clear();
		m_AssetImportRevisions.clear();
		++m_MaterialOverrideRevision;
		m_GlobalMaterialResetRevision = m_MaterialOverrideRevision;
		m_MaterialChangeLog.clear();
		m_AssetMaterialRevisions.clear();
		CancelTextureStreaming(true);
		ClearSharedRenderCaches();
		m_TextureCache.clear();
		m_ShaderCache.clear();
        m_MaterialCache.clear();
		m_SpriteDescriptorCache.clear();
		m_MissingTexture.reset();
		FontManager::Get().ReleaseAll();
		AudioEngine::Get().ReleaseAllClips();
	}

	void AssetManager::ReleaseHandles(const std::vector<AssetHandle>& handles)
	{
		if (handles.empty())
			return;
		std::unordered_set<AssetHandle> affected;
		affected.reserve(handles.size() * 2);
		for (const AssetHandle handle : handles)
		{
			if (static_cast<uint64_t>(handle) == 0)
				continue;
			affected.insert(handle);
			if (m_RegistryInitialized)
			{
				if (const AssetMetadata* metadata = m_Registry.GetMetadata(handle))
				{
					for (const AssetSubAsset& child : metadata->SubAssets)
						if (static_cast<uint64_t>(child.Handle) != 0)
							affected.insert(child.Handle);
				}
			}
		}
		if (affected.empty())
			return;
		m_CacheDiagnostics.HandleInvalidations += affected.size();
		++m_ImportRevision;
		++m_MaterialOverrideRevision;
		CancelTextureStreamingForHandles(affected);
		EvictSharedRenderCaches(affected);
		for (const AssetHandle handle : affected)
		{
			ForgetRender(handle);
            RecordImportHandleChangeLocked(handle);
			RecordMaterialHandleChangeLocked(handle);
			m_TextureCache.erase(handle);
			m_ShaderCache.erase(handle);
			m_MaterialCache.erase(handle);
			m_SpriteDescriptorCache.erase(handle);
			FontManager::Get().Release(handle);
			AudioEngine::Get().ReleaseClip(handle);
		}
	}

	void AssetManager::RecordImportHandleChangeLocked(AssetHandle handle)
	{
		if (!static_cast<uint64_t>(handle))
			return;
		m_AssetImportRevisions[static_cast<uint64_t>(handle)] = m_ImportRevision;
		if (m_ImportChangeLog.size() >= MaxAssetChangeLogEntries)
			m_ImportChangeLog.pop_front();
		m_ImportChangeLog.emplace_back(m_ImportRevision, handle);
	}

	void AssetManager::RecordTextureHandleChangeLocked(AssetHandle handle)
	{
		if (!static_cast<uint64_t>(handle))
			return;
		m_AssetTextureRevisions[static_cast<uint64_t>(handle)] = m_TextureCacheRevision;
		if (m_TextureChangeLog.size() >= MaxAssetChangeLogEntries)
			m_TextureChangeLog.pop_front();
		m_TextureChangeLog.emplace_back(m_TextureCacheRevision, handle);
	}

	void AssetManager::RecordMaterialHandleChangeLocked(AssetHandle handle)
	{
		if (!static_cast<uint64_t>(handle))
			return;
		m_AssetMaterialRevisions[static_cast<uint64_t>(handle)] = m_MaterialOverrideRevision;
		if (m_MaterialChangeLog.size() >= MaxAssetChangeLogEntries)
			m_MaterialChangeLog.pop_front();
		m_MaterialChangeLog.emplace_back(m_MaterialOverrideRevision, handle);
	}

	uint64_t AssetManager::GetAssetImportRevision(AssetHandle handle) const
	{
		uint64_t rev = m_GlobalImportResetRevision;
		if (const uint64_t raw = static_cast<uint64_t>(handle))
		{
			if (auto it = m_AssetImportRevisions.find(raw); it != m_AssetImportRevisions.end())
				rev = std::max(rev, it->second);
		}
		return rev;
	}

	uint64_t AssetManager::GetAssetTextureRevision(AssetHandle handle) const
	{
		std::lock_guard lock(m_TextureStreamingMutex);
		uint64_t rev = m_GlobalTextureResetRevision;
		if (const uint64_t raw = static_cast<uint64_t>(handle))
		{
			if (auto it = m_AssetTextureRevisions.find(raw); it != m_AssetTextureRevisions.end())
				rev = std::max(rev, it->second);
		}
		return rev;
	}

	uint64_t AssetManager::GetAssetMaterialRevision(AssetHandle handle) const
	{
		uint64_t rev = m_GlobalMaterialResetRevision;
		if (const uint64_t raw = static_cast<uint64_t>(handle))
		{
			if (auto it = m_AssetMaterialRevisions.find(raw); it != m_AssetMaterialRevisions.end())
				rev = std::max(rev, it->second);
		}
		return rev;
	}

	bool AssetManager::CollectChangedImportHandlesSince(uint64_t lastRevision, std::vector<AssetHandle>& outHandles) const
	{
		outHandles.clear();
		if (lastRevision == m_ImportRevision)
			return true;
		if (lastRevision == ~uint64_t(0) || lastRevision < m_GlobalImportResetRevision)
			return false;
		if (!m_ImportChangeLog.empty() && m_ImportChangeLog.front().first > lastRevision + 1)
			return false;
		for (const auto& [rev, handle] : m_ImportChangeLog)
			if (rev > lastRevision)
				outHandles.push_back(handle);
		return true;
	}

	bool AssetManager::CollectChangedTextureHandlesSince(uint64_t lastRevision, std::vector<AssetHandle>& outHandles) const
	{
		std::lock_guard lock(m_TextureStreamingMutex);
		outHandles.clear();
		if (lastRevision == m_TextureCacheRevision)
			return true;
		if (lastRevision == ~uint64_t(0) || lastRevision < m_GlobalTextureResetRevision)
			return false;
		if (!m_TextureChangeLog.empty() && m_TextureChangeLog.front().first > lastRevision + 1)
			return false;
		for (const auto& [rev, handle] : m_TextureChangeLog)
			if (rev > lastRevision)
				outHandles.push_back(handle);
		return true;
	}

	bool AssetManager::CollectChangedMaterialHandlesSince(uint64_t lastRevision, std::vector<AssetHandle>& outHandles) const
	{
		outHandles.clear();
		if (lastRevision == m_MaterialOverrideRevision)
			return true;
		if (lastRevision == ~uint64_t(0) || lastRevision < m_GlobalMaterialResetRevision)
			return false;
		if (!m_MaterialChangeLog.empty() && m_MaterialChangeLog.front().first > lastRevision + 1)
			return false;
		for (const auto& [rev, handle] : m_MaterialChangeLog)
			if (rev > lastRevision)
				outHandles.push_back(handle);
		return true;
	}

	bool AssetManager::MoveAsset(const std::filesystem::path& source,
		const std::filesystem::path& destination)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted())
			return false;
		if (!SyncRegistry())
		{
			TC_Core_Error("Asset move refused because the registry refresh was incomplete");
			return false;
		}

		std::vector<AssetHandle> handles = m_Registry.GetHandlesUnderPath(source);
		if (handles.empty())
		{
			if (const AssetMetadata* metadata = m_Registry.GetMetadata(source))
				handles.push_back(metadata->Handle);
		}
		std::vector<AssetHandle> affected = handles;
		for (AssetHandle h : handles)
		{
			if (const AssetMetadata* meta = m_Registry.GetMetadata(h))
				for (const AssetSubAsset& sub : meta->SubAssets)
					if (static_cast<uint64_t>(sub.Handle) != 0) affected.push_back(sub.Handle);
		}
		if (!m_Registry.MoveAsset(source, destination))
			return false;
		ReleaseHandles(affected);
		return true;
	}

	bool AssetManager::MoveAsset(AssetHandle handle, const std::filesystem::path& destination)
	{
		if (static_cast<uint64_t>(handle) == 0 || !m_RegistryInitialized ||
			IsCookedPackageMounted())
			return false;
		if (!SyncRegistry())
			return false;
		const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
		if (!metadata || metadata->IsMissing)
			return false;
		const AssetMetadata* current = m_Registry.GetMetadata(metadata->FilePath);
		if (!current || current->Handle != handle)
			return false;
		std::vector<AssetHandle> affected{ handle };
		for (const AssetSubAsset& sub : metadata->SubAssets)
			if (static_cast<uint64_t>(sub.Handle) != 0) affected.push_back(sub.Handle);
		const std::filesystem::path source = m_Registry.GetFileSystemPath(handle);
		if (source.empty() || !m_Registry.MoveAsset(source, destination, handle))
			return false;
		ReleaseHandles(affected);
		return true;
	}

	bool AssetManager::DeleteAsset(const std::filesystem::path& path, bool force,
		std::vector<AssetReference>* references)
	{
		return DeleteAssetInternal(path, force, references, AssetHandle(0));
	}

	bool AssetManager::DeleteAssetInternal(const std::filesystem::path& path, bool force,
		std::vector<AssetReference>* references, AssetHandle expectedHandle)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted())
			return false;
		const bool refreshComplete = SyncRegistry();
		if (!refreshComplete && (!force || static_cast<uint64_t>(expectedHandle) != 0))
		{
			TC_Core_Error("Asset delete refused because the registry refresh was incomplete");
			return false;
		}

		std::vector<AssetHandle> handles;
		if (static_cast<uint64_t>(expectedHandle) != 0)
		{
			const AssetMetadata* expected = m_Registry.GetMetadata(path);
			if (!expected || expected->IsMissing || expected->Handle != expectedHandle)
				return false;
			handles.push_back(expectedHandle);
		}
		else
		{
			handles = m_Registry.GetHandlesUnderPath(path);
			if (handles.empty())
			{
				if (const AssetMetadata* metadata = m_Registry.GetMetadata(path))
					handles.push_back(metadata->Handle);
			}
		}
		std::vector<AssetHandle> affected = handles;
		for (AssetHandle h : handles)
		{
			if (const AssetMetadata* meta = m_Registry.GetMetadata(h))
				for (const AssetSubAsset& sub : meta->SubAssets)
					if (static_cast<uint64_t>(sub.Handle) != 0) affected.push_back(sub.Handle);
		}
		std::vector<AssetReference> liveReferences;
		for (AssetHandle handle : handles)
		{
			if (const Ref<Project> project = m_AuthoringProject.lock(); project)
			{
				const BuildSettings& build = project->GetBuildSettings();
				if (build.EntrySceneHandle == handle)
				{
					AssetReference reference;
					reference.ReferencedAsset = handle;
					reference.FilePath = project->GetBuildSettingsPath();
					reference.PropertyPath = "BuildSettings.EntrySceneHandle";
					liveReferences.emplace_back(std::move(reference));
				}
				for (std::size_t index = 0; index < build.Scenes.size(); ++index)
				{
					if (build.Scenes[index].Handle != handle)
						continue;
					AssetReference reference;
					reference.ReferencedAsset = handle;
					reference.FilePath = project->GetBuildSettingsPath();
					reference.PropertyPath = "BuildSettings.Scenes[" +
						std::to_string(index) + "].Handle";
					liveReferences.emplace_back(std::move(reference));
				}
			}
			if (!m_LiveReferenceProvider)
				continue;
			std::vector<AssetReference> current = m_LiveReferenceProvider(handle);
			liveReferences.insert(liveReferences.end(), current.begin(), current.end());
		}
		if (!force && !liveReferences.empty())
		{
			if (references)
				*references = std::move(liveReferences);
			return false;
		}

		std::vector<AssetReference> foundReferences;
		const bool deleted = m_Registry.DeleteAsset(path, force, foundReferences,
			expectedHandle);
		foundReferences.insert(foundReferences.end(), liveReferences.begin(), liveReferences.end());
		if (references)
			*references = foundReferences;
		if (!deleted)
			return false;

		ReleaseHandles(affected);
		return true;
	}

	bool AssetManager::DeleteAsset(AssetHandle handle, bool force,
		std::vector<AssetReference>* references)
	{
		if (static_cast<uint64_t>(handle) == 0 || !m_RegistryInitialized ||
			IsCookedPackageMounted())
			return false;
		if (!SyncRegistry())
			return false;
		const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
		if (!metadata || metadata->IsMissing)
			return false;
		const AssetMetadata* current = m_Registry.GetMetadata(metadata->FilePath);
		if (!current || current->Handle != handle)
			return false;
		const std::filesystem::path path = m_Registry.GetFileSystemPath(handle);
		return !path.empty() && DeleteAssetInternal(path, force, references, handle);
	}

	std::vector<AssetReference> AssetManager::FindReferences(AssetHandle handle) const
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted() ||
			static_cast<uint64_t>(handle) == 0)
			return {};
		(void)const_cast<AssetDatabase&>(m_Database).EnsureAllDependenciesVerified();
		std::vector<AssetReference> references = m_Registry.FindReferences(handle);
		if (const Ref<Project> project = m_AuthoringProject.lock(); project)
		{
			const BuildSettings& build = project->GetBuildSettings();
			if (build.EntrySceneHandle == handle)
			{
				AssetReference reference;
				reference.ReferencedAsset = handle;
				reference.FilePath = project->GetBuildSettingsPath();
				reference.PropertyPath = "BuildSettings.EntrySceneHandle";
				references.emplace_back(std::move(reference));
			}
			for (std::size_t index = 0; index < build.Scenes.size(); ++index)
			{
				if (build.Scenes[index].Handle != handle)
					continue;
				AssetReference reference;
				reference.ReferencedAsset = handle;
				reference.FilePath = project->GetBuildSettingsPath();
				reference.PropertyPath = "BuildSettings.Scenes[" +
					std::to_string(index) + "].Handle";
				references.emplace_back(std::move(reference));
			}
		}
		if (m_LiveReferenceProvider)
		{
			std::vector<AssetReference> live = m_LiveReferenceProvider(handle);
			references.insert(references.end(), live.begin(), live.end());
		}
		return references;
	}

	std::filesystem::path AssetManager::ResolvePath(AssetHandle handle) const
	{
		// A mounted package intentionally has no source-path fallback.
		if (IsCookedPackageMounted() ||
			static_cast<uint64_t>(handle) == 0)
			return {};
		if (FindBuiltInSpriteAsset(handle))
			return GetBuiltInSpriteAssetPath(handle);
		if (FindBuiltInFontAsset(handle))
			return GetBuiltInFontAssetPath(handle);
		if (!m_RegistryInitialized)
			return {};
		const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
		if (!metadata || metadata->IsMissing)
			return {};
		const AssetMetadata* current = m_Registry.GetMetadata(metadata->FilePath);
		return current && current->Handle == handle
			? m_Registry.GetFileSystemPath(handle) : std::filesystem::path{};
	}

	std::vector<AssetHandle> AssetManager::GetCookedEntryHandles() const
	{
		std::vector<std::pair<uint64_t, AssetHandle>> ordered;
		if (IsCookedPackageMounted())
		{
			ordered.reserve(m_CookedEntries.size());
			for (const auto& [handle, entry] : m_CookedEntries)
				ordered.emplace_back(entry.Offset, handle);
		}
		std::sort(ordered.begin(), ordered.end(), [](const auto& left, const auto& right)
		{
			return left.first != right.first ? left.first < right.first
				: static_cast<uint64_t>(left.second) < static_cast<uint64_t>(right.second);
		});
		std::vector<AssetHandle> handles;
		handles.reserve(ordered.size());
		for (const auto& item : ordered)
			handles.push_back(item.second);
		return handles;
	}

	bool AssetManager::TryGetCookedAssetRange(AssetHandle handle,
		CookedAssetRange& range) const
	{
		range = {};
		if (!IsCookedPackageMounted() || static_cast<uint64_t>(handle) == 0)
			return false;
		const auto found = m_CookedEntries.find(handle);
		if (found == m_CookedEntries.end())
			return false;
		range.PackagePath = m_CookedPackagePath;
		range.Offset = found->second.Offset;
		range.Size = found->second.Size;
		range.Type = found->second.Type;
		range.SHA256Digest = found->second.SHA256Digest;
		range.HasSHA256Digest = found->second.HasSHA256Digest;
		return !range.PackagePath.empty() && range.Type != AssetType::None &&
			range.Offset <= m_CookedPackageSize &&
			range.Size <= m_CookedPackageSize - range.Offset;
	}

	bool AssetManager::ReadAssetBytes(AssetHandle handle, std::vector<uint8_t>& bytes,
		AssetType* type) const
	{
		bytes.clear();
		if (type)
			*type = AssetType::None;
		if (static_cast<uint64_t>(handle) == 0)
			return false;

		if (!IsCookedPackageMounted())
		{
			if (!m_RegistryInitialized)
				return false;
			const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
			if (!metadata || metadata->IsMissing)
				return false;
			const AssetMetadata* current = m_Registry.GetMetadata(metadata->FilePath);
			if (!current || current->Handle != handle)
				return false;
			const std::filesystem::path path = m_Registry.GetFileSystemPath(handle);
			if (path.empty() || !ReadWholeFile(path, bytes))
				return false;
			if (type)
				*type = metadata->Type;
			return true;
		}

		const auto iterator = m_CookedEntries.find(handle);
		if (iterator == m_CookedEntries.end())
			return false;
		const CookedEntry& entry = iterator->second;
		if (entry.Offset > m_CookedPackageSize || entry.Size > m_CookedPackageSize - entry.Offset ||
			entry.Size > static_cast<uint64_t>((std::numeric_limits<size_t>::max)()) ||
			entry.Size > static_cast<uint64_t>(bytes.max_size()) ||
			entry.Offset > static_cast<uint64_t>((std::numeric_limits<std::streamoff>::max)()))
			return false;

		try
		{
			bytes.resize(static_cast<size_t>(entry.Size));
		}
		catch (const std::exception&)
		{
			return false;
		}

		{
			std::lock_guard<std::mutex> lock(m_CookedPackageMutex);
			// A seek may reuse buffered bytes after the package was modified through
			// another file handle (notably with the Windows CRT). Every explicit
			// asset read must validate current bytes, not an earlier buffered copy.
			m_CookedPackageStream.close();
			m_CookedPackageStream.clear();
			m_CookedPackageStream.open(m_CookedPackagePath, std::ios::binary);
			m_CookedPackageStream.seekg(static_cast<std::streamoff>(entry.Offset), std::ios::beg);
			if (!m_CookedPackageStream)
			{
				bytes.clear();
				return false;
			}

			size_t copied = 0;
			while (copied < bytes.size())
			{
				const size_t chunk = (std::min)(kCopyBufferSize, bytes.size() - copied);
				if (!m_CookedPackageStream.read(
					reinterpret_cast<char*>(bytes.data() + copied),
					static_cast<std::streamsize>(chunk)))
				{
					bytes.clear();
					return false;
				}
				copied += chunk;
			}
		}
		if (entry.HasSHA256Digest
			&& ComputeSHA256Digest(bytes) != entry.SHA256Digest)
		{
			TC_Core_Error("Rejected cooked asset {0}: SHA-256 no longer matches "
				"its tcpak index entry", static_cast<uint64_t>(handle));
			bytes.clear();
			return false;
		}
		if (type)
			*type = entry.Type;
		return true;
	}

	std::vector<uint8_t> AssetManager::ReadAssetBytes(AssetHandle handle) const
	{
		std::vector<uint8_t> bytes;
		ReadAssetBytes(handle, bytes, nullptr);
		return bytes;
	}

}
