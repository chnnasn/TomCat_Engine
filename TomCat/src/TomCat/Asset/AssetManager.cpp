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
		const std::filesystem::path& libraryRoot)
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

		AssetImportCoordinatorOptions importOptions;
		importOptions.Backend = RendererAPI::GetAPI() == RendererAPI::API::Vulkan ? "vulkan" : "opengl";
		m_RegistryInitialized = m_Registry.Initialize(assetRoot, libraryRoot);
		if (!m_RegistryInitialized)
		{
			m_Registry.Shutdown();
			TC_Core_Error("Failed to initialize the asset registry for '{0}'", PathToUTF8(assetRoot));
		}
		else if (!m_Database.Initialize(m_Registry, libraryRoot))
		{
			m_Registry.Shutdown();
			m_RegistryInitialized = false;
			TC_Core_Error("Failed to initialize the asset database for '{0}'",
				PathToUTF8(assetRoot));
		}
		else if (!m_ImportCoordinator.Initialize(m_Registry, m_Database, assetRoot, importOptions) ||
			!m_ImportCoordinator.Start())
		{
			// Import remains usable through explicit calls if the authoring-only
			// monitor cannot start.
			m_ImportCoordinator.Shutdown();
			TC_Core_Warn("Asset file monitoring is unavailable for '{0}'",
				PathToUTF8(assetRoot));
		}
		if (m_RegistryInitialized)
			EnableAsyncLoads();
		return m_RegistryInitialized;
	}

	bool AssetManager::SetProject(const Ref<Project>& project)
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
		if (!Initialize(project->GetAssetPath(), project->GetLibraryPath()))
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

	Physics3DSettings AssetManager::GetPhysics3DSettings() const
	{
		if (IsCookedPackageMounted())
			return m_CookedPhysics3DSettings;
		Physics3DSettings result{};
		if (const Ref<Project> project = m_AuthoringProject.lock())
		{
			const Physics3DProjectSettings& src = project->GetSettings().Physics3D;
			result.Gravity = { src.GravityX, src.GravityY, src.GravityZ };
			result.FixedTimestep = src.FixedTimestep;
			result.CollisionSteps = std::clamp(src.CollisionSteps, 1, 8);
			result.LayerCollisionMasks = src.CollisionMasks;
		}
		return result;
	}

	void AssetManager::Shutdown()
	{
		if (!StopAndWaitForAsyncLoads())
		{
			TC_Core_Error("AssetManager shutdown was rejected on an asset worker thread");
			return;
		}
		m_ImportCoordinator.Shutdown();
		ReleaseAll();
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

	bool AssetManager::Refresh(bool invalidateRuntimeResources)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted())
			return false;
		const auto before = invalidateRuntimeResources ? AssetRegistry::AssetMap{} : m_Registry.GetAssets();
		if (invalidateRuntimeResources)
			m_ImportCoordinator.CancelPendingImports();
		const bool complete = m_Database.RefreshRegistry();
		// Refresh may apply a safe partial scan while reporting damaged sidecars.
		// Any such metadata change must invalidate both successful and missing loads.
		// Script discovery runs several times per second. Dropping the font atlas
		// on every unchanged scan leaves blank frames until async publication.
		// Changed identities (including partial scans) must still invalidate caches;
		// source-only edits are published by the import coordinator per handle.
		if (invalidateRuntimeResources || before != m_Registry.GetAssets())
			ReleaseAll();
		return complete;
	}

	AssetHandle AssetManager::ImportAsset(const std::filesystem::path& path)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted())
			return AssetHandle(0);
		m_ImportCoordinator.CancelPendingImports();
		const AssetHandle handle = m_Registry.ImportAsset(path);
		// ImportAsset may perform a full registry refresh (for example when a
		// duplicate UUID appears or is resolved). A handle can therefore acquire a
		// different path even when the requested path has no before/after record.
		// Invalidate all typed instances so cached bytes can never cross identities.
		ReleaseAll();
		return handle;
	}

	bool AssetManager::SetImportSettings(AssetHandle handle,
		const AssetImportSettings& settings)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted() ||
			static_cast<uint64_t>(handle) == 0)
			return false;
		m_ImportCoordinator.CancelPendingImports();
		if (!m_Registry.SetImportSettings(handle, settings))
			return false;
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

	void AssetManager::Release(AssetHandle handle)
	{
		CancelTextureStreaming(false);
		if (m_RegistryInitialized)
		{
			if (const AssetMetadata* metadata = m_Registry.GetMetadata(handle))
			{
				for (const AssetSubAsset& child : metadata->SubAssets)
				{
					m_TextureCache.erase(child.Handle);
					m_SpriteDescriptorCache.erase(child.Handle);
				}
			}
		}
		m_TextureCache.erase(handle);
		m_ShaderCache.erase(handle);
        m_MaterialCache.erase(handle);
		m_SpriteDescriptorCache.erase(handle);
		FontManager::Get().Release(handle);
		AudioEngine::Get().ReleaseClip(handle);
	}

	void AssetManager::ReleaseAll()
	{
		++m_ImportRevision;
		m_GlobalImportResetRevision = m_ImportRevision;
		m_ImportChangeLog.clear();
		m_AssetImportRevisions.clear();
		++m_MaterialOverrideRevision;
		m_GlobalMaterialResetRevision = m_MaterialOverrideRevision;
		m_MaterialChangeLog.clear();
		m_AssetMaterialRevisions.clear();
		CancelTextureStreaming(true);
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
		if (!handles.empty())
		{
			++m_ImportRevision;
			++m_MaterialOverrideRevision;
		}
		CancelTextureStreaming(false);
		for (const AssetHandle handle : handles)
		{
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
		if (!Refresh())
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
		if (!m_Registry.MoveAsset(source, destination))
			return false;
		ReleaseHandles(handles);
		return true;
	}

	bool AssetManager::MoveAsset(AssetHandle handle, const std::filesystem::path& destination)
	{
		if (static_cast<uint64_t>(handle) == 0 || !m_RegistryInitialized ||
			IsCookedPackageMounted())
			return false;
		if (!Refresh())
			return false;
		const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
		if (!metadata || metadata->IsMissing)
			return false;
		const AssetMetadata* current = m_Registry.GetMetadata(metadata->FilePath);
		if (!current || current->Handle != handle)
			return false;
		const std::filesystem::path source = m_Registry.GetFileSystemPath(handle);
		if (source.empty() || !m_Registry.MoveAsset(source, destination, handle))
			return false;
		Release(handle);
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
		const bool refreshComplete = Refresh();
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

		ReleaseHandles(handles);
		return true;
	}

	bool AssetManager::DeleteAsset(AssetHandle handle, bool force,
		std::vector<AssetReference>* references)
	{
		if (static_cast<uint64_t>(handle) == 0 || !m_RegistryInitialized ||
			IsCookedPackageMounted())
			return false;
		if (!Refresh())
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
