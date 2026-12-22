#pragma once

#include "AssetRegistry.h"
#include "AssetDatabase.h"
#include "AssetScanSnapshot.h"
#include "SpriteAsset.h"
#include "AssetImportCoordinator.h"
#include "MaterialArtifact.h"
#include "MeshArtifact.h"
#include "TomCat/Core/Base.h"
#include "TomCat/Project/ProjectSettings.h"
#include "TomCat/Project/PlayerSettings.h"
#include "TomCat/Physics3D/Physics3DEvents.h"
#include "TomCat/Renderer/Texture.h"

#include <array>
#include <cstdint>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace TomCat {

	class Project;
	class Shader;
	class Mesh;
	class Model;
	struct MeshColliderAsset;
	struct PhysicsAsset;
	struct SoundGraphAsset;

	struct AssetCacheDiagnostics
	{
		uint64_t GlobalInvalidations = 0;
		uint64_t HandleInvalidations = 0;
		uint64_t RegistrySyncCalls = 0;
		uint64_t RegistryChangedSyncs = 0;
		uint64_t TextureDecodes = 0;
		uint64_t TextureCacheHits = 0;
		uint64_t MeshDecodes = 0;
		uint64_t ModelCacheHits = 0;
		uint64_t ModelBuilds = 0;
		uint64_t SkeletonCacheHits = 0;
		uint64_t SkeletonBuilds = 0;
		uint64_t StaticGpuBufferCreates = 0;
		std::string LastGlobalInvalidationReason;
	};

	struct AssetRegistryChangeSet
	{
		bool RefreshComplete = false;
		bool GlobalResetRequired = false;
		std::string ResetReason;
		std::vector<AssetHandle> Added;
		std::vector<AssetHandle> Removed;
		std::vector<AssetHandle> Modified;
		std::vector<AssetHandle> AffectedSubAssets;

		[[nodiscard]] bool HasAnyChange() const noexcept
		{
			return GlobalResetRequired || !Added.empty() || !Removed.empty()
				|| !Modified.empty() || !AffectedSubAssets.empty();
		}
	};

	template<AssetType ExpectedType>
	struct TypedAssetLoadResult
	{
		AssetLoadStatus Status = AssetLoadStatus::NotInitialized;
		ImportedArtifact Artifact;
		std::string Error;

		[[nodiscard]] bool Succeeded() const noexcept
		{
			return Status == AssetLoadStatus::Success
				&& Artifact.Type == ExpectedType;
		}
	};

	using ShaderLoadResult = TypedAssetLoadResult<AssetType::Shader>;
	using MaterialLoadResult = TypedAssetLoadResult<AssetType::Material>;
	using AudioLoadResult = TypedAssetLoadResult<AssetType::Audio>;
	using MeshLoadResult = TypedAssetLoadResult<AssetType::Mesh>;
	using FontLoadResult = TypedAssetLoadResult<AssetType::Font>;

	template<typename ArtifactData, AssetType ExpectedType>
	struct DecodedAssetLoadResult
	{
		AssetLoadStatus Status = AssetLoadStatus::NotInitialized;
		AssetHandle Handle = AssetHandle(0);
		AssetType Type = AssetType::None;
		std::string ArtifactKey;
		std::string Format;
		std::vector<AssetSubAsset> SubAssets;
		std::vector<std::string> DependencyKeys;
		bool FromCache = false;
		ArtifactData Asset;
		std::string Error;

		[[nodiscard]] bool Succeeded() const noexcept
		{
			return Status == AssetLoadStatus::Success && Type == ExpectedType;
		}
	};

	using DecodedMaterialLoadResult = DecodedAssetLoadResult<
		MaterialArtifact, AssetType::Material>;
	using DecodedMeshLoadResult = DecodedAssetLoadResult<
		MeshArtifact, AssetType::Mesh>;

	// Path-free managed payload embedded in tcpak v5. Host/runtime files remain
	// beside the Player on disk; only the collectible project assembly is stored
	// in the package.
	struct ManagedPackagePayload
	{
		uint32_t NativeApiVersion = 0;
		uint32_t ManagedApiVersion = 0;
		uint32_t ScriptManifestVersion = 0;
		std::string TargetFramework;
		std::string RuntimeIdentifier;
		std::string BuildID;
		std::string AssemblySHA256;
		std::string ScriptManifestJson;
		std::vector<uint8_t> Assembly;
		std::vector<uint8_t> Pdb;
	};

	// A validated, immutable byte range in a mounted package. Streaming systems
	// may open PackagePath independently and read only this range; source paths
	// are never exposed by a cooked Player.
	struct CookedAssetRange
	{
		std::filesystem::path PackagePath;
		uint64_t Offset = 0;
		uint64_t Size = 0;
		AssetType Type = AssetType::None;
		std::array<uint8_t, 32> SHA256Digest{};
		bool HasSHA256Digest = false;
	};

	enum class TextureLoadState : uint32_t { NotRequested = 0, Loading = 1, Ready = 2, Failed = 3, Invalid = 4 };

	struct TextureStreamingStats
	{
		size_t BacklogCount = 0;
		size_t PendingCount = 0;
		size_t PreparedCount = 0;
		uint64_t PreparedBytes = 0;
		size_t JobsInFlight = 0;
        double LastPublishMilliseconds = 0, PeakPublishMilliseconds = 0;
        uint64_t PublishOverruns = 0, OversizedUploads = 0;
	};

	struct PreparedProjectAssets
	{
		Ref<TomCat::Project> Project;
		AssetScanManifest SharedManifest;
		AssetRegistry StagedRegistry;
		AssetDatabaseMetrics BackgroundDatabaseMetrics;
		bool Prepared = false;
	};

	// Owns loaded project assets. Authoring builds resolve handles through the
	// registry; a mounted cooked package is deliberately path-free and takes
	// precedence over the registry.
	class AssetManager
	{
	public:
		static AssetManager& Get();

		bool Initialize(const std::filesystem::path& assetRoot,
			const std::filesystem::path& libraryRoot,
			AssetScanManifest* prebuiltManifest = nullptr);
		bool SetProject(const Ref<Project>& project,
			AssetScanManifest* prebuiltManifest = nullptr);
		// Main-thread O(1) commit of background-prepared project registry/manifest/cache.
		bool CommitPreparedProject(PreparedProjectAssets& prepared);
		void Shutdown();
		[[nodiscard]] AssetRegistryMetrics GetLastRegistryMetrics() const { return m_Registry.GetLastMetrics(); }
		[[nodiscard]] AssetDatabaseMetrics GetLastDatabaseMetrics() const { return m_Database.GetLastMetrics(); }
		[[nodiscard]] AssetWatcherMetrics GetLastWatcherMetrics() const { return m_ImportCoordinator.GetLastMetrics(); }
		[[nodiscard]] BackgroundVerificationProgress GetBackgroundVerificationProgress() const
		{
			return m_ImportCoordinator.GetBackgroundVerificationProgress();
		}
		[[nodiscard]] double GetLastShutdownWaitMs() const noexcept { return m_LastShutdownWaitMs; }
        bool ResolveRigChild(AssetHandle handle,AssetType expected,AssetHandle& owner,std::string& name) const;
		bool IsInitialized() const { return m_RegistryInitialized || IsCookedPackageMounted(); }

		// Incremental registry sync: computes a precise change set and invalidates
		// only removed/modified handles, their old+new sub-assets, and dependents.
		// Unchanged assets and unrelated additions stay cached.
		bool SyncRegistry(AssetRegistryChangeSet* outChanges = nullptr);
		// Explicit global invalidation (project switch, device reset, manual clear).
		void InvalidateAllRuntimeResources(const char* reason = "explicit");
		// Discovery polling preserves live resources via SyncRegistry().
		// Explicit Refresh(true) remains available for callers requiring a full reset.
		bool Refresh(bool invalidateRuntimeResources = true);
		AssetHandle ImportAsset(const std::filesystem::path& path);
		bool SetImportSettings(AssetHandle handle, const AssetImportSettings& settings);
		AssetLoadResult LoadImportedArtifact(AssetHandle handle,
			AssetLoadOptions options = {});
		std::future<AssetLoadResult> LoadImportedArtifactAsync(AssetHandle handle,
			AssetLoadOptions options = {});
		template<AssetType ExpectedType>
		TypedAssetLoadResult<ExpectedType> LoadTypedArtifact(AssetHandle handle,
			AssetLoadOptions options = {})
		{
			AssetLoadResult untyped = LoadImportedArtifact(handle, std::move(options));
			TypedAssetLoadResult<ExpectedType> result;
			result.Status = untyped.Status;
			result.Error = std::move(untyped.Error);
			result.Artifact = std::move(untyped.Artifact);
			if (result.Status == AssetLoadStatus::Success
				&& result.Artifact.Type != ExpectedType)
			{
				result.Status = AssetLoadStatus::UnsupportedType;
				result.Error = "asset type does not match the requested typed loader";
			}
			return result;
		}

		template<AssetType ExpectedType>
		std::future<TypedAssetLoadResult<ExpectedType>> LoadTypedArtifactAsync(
			AssetHandle handle, AssetLoadOptions options = {})
		{
			std::future<AssetLoadResult> untyped = LoadImportedArtifactAsync(handle,
				std::move(options));
			return AssetJobSystem::Get().Submit(0,
				[untyped = std::move(untyped)]() mutable
				{
					AssetLoadResult loaded = untyped.get();
					TypedAssetLoadResult<ExpectedType> result;
					result.Status = loaded.Status;
					result.Error = std::move(loaded.Error);
					result.Artifact = std::move(loaded.Artifact);
					if (result.Status == AssetLoadStatus::Success
						&& result.Artifact.Type != ExpectedType)
					{
						result.Status = AssetLoadStatus::UnsupportedType;
						result.Error = "asset type does not match the requested typed loader";
					}
					return result;
				});
		}
		Ref<const MaterialArtifact> GetRuntimeMaterial(AssetHandle handle, bool stream = false);
        struct StreamStats {
            uint64_t Requested=0, Published=0, Coalesced=0, Failed=0, Discarded=0, Evicted=0;
            uint64_t Queued=0, Running=0, Bytes=0, Overruns=0, Frame=0;
            uint64_t CacheBudget=0, Scanned=0, ReclaimedBytes=0, PressureFrames=0;
            double PeakPublishMs=0;
        };
        const StreamStats& GetStreamStats() const { return m_StreamStats; }
        void PumpRenderStreams(double milliseconds=2, uint64_t bytes=8ull<<20, uint64_t cacheBytes=256ull<<20);
        Ref<Texture2D> RenderTexture(AssetHandle handle);
        // Keep one token per consumer. A request with no remaining owner can be retired.
        std::shared_ptr<void> RetainRenderAsset(AssetHandle handle);
		// Runtime material overrides (main thread). They edit the shared cached
		// material, so every renderer using the handle changes together. A
		// missing parameter or texture slot is added; an existing parameter must
		// keep its type. ClearMaterialOverrides drops every overridden material
		// so the next lookup reloads the authored values.
		bool SetMaterialParameterOverride(AssetHandle handle, std::string_view name,
			MaterialParameterType type, const std::array<uint32_t, 4>& rawValue,
			std::string& error);
		bool SetMaterialTextureOverride(AssetHandle handle, std::string_view name,
			AssetHandle texture, std::string& error);
		void ClearMaterialOverrides();
        uint64_t GetMaterialOverrideRevision() const { return m_MaterialOverrideRevision; }
        uint64_t GetAssetImportRevision(AssetHandle handle) const;
        uint64_t GetAssetTextureRevision(AssetHandle handle) const;
        uint64_t GetAssetMaterialRevision(AssetHandle handle) const;
        // Returns false when a full reset occurred or the change log overflowed, requiring a full rescan.
        bool CollectChangedImportHandlesSince(uint64_t lastRevision, std::vector<AssetHandle>& outHandles) const;
        bool CollectChangedTextureHandlesSince(uint64_t lastRevision, std::vector<AssetHandle>& outHandles) const;
        bool CollectChangedMaterialHandlesSince(uint64_t lastRevision, std::vector<AssetHandle>& outHandles) const;
        DecodedMaterialLoadResult LoadMaterial(AssetHandle handle,
			AssetLoadOptions options = {});
		std::future<DecodedMaterialLoadResult> LoadMaterialAsync(AssetHandle handle,
			AssetLoadOptions options = {});
		// Nonblocking admission for collision preparation. Invalid future means retry next frame.
        std::future<DecodedMeshLoadResult> TryQueueMesh(AssetHandle handle);
        DecodedMeshLoadResult LoadMesh(AssetHandle handle,
			AssetLoadOptions options = {});
		std::future<DecodedMeshLoadResult> LoadMeshAsync(AssetHandle handle,
			AssetLoadOptions options = {});
		bool LoadMeshColliderAsset(AssetHandle handle, MeshColliderAsset& out, std::string& error);
		bool LoadPhysicsAsset(AssetHandle handle, PhysicsAsset& out, std::string& error);
		bool LoadSoundGraphAsset(AssetHandle handle, SoundGraphAsset& out, std::string& error);
		size_t PumpImportCoordinator(
			const AssetImportCoordinator::Callback& callback = {});
		uint64_t RequestAssetScan(bool flushDebounce = false)
		{
			return m_ImportCoordinator.RequestScan(flushDebounce);
		}
		uint64_t GetCompletedAssetScanSequence() const
		{
			return m_ImportCoordinator.GetCompletedScanSequence();
		}
		uint64_t GetSucceededAssetScanSequence() const
		{
			return m_ImportCoordinator.GetSucceededScanSequence();
		}
		bool VerifyAssetDependenciesOnDemand(const std::unordered_set<AssetHandle>& handles)
		{
			return m_Database.VerifyDependenciesOnDemand(handles);
		}
		bool EnsureAllDependenciesVerified()
		{
			return m_Database.EnsureAllDependenciesVerified();
		}
		uint64_t GetProjectGeneration() const { return m_ProjectGeneration; }
		uint64_t GetGraphicsDeviceGeneration() const { return m_GraphicsDeviceGeneration; }
		void NotifyGraphicsDeviceChanged(const char* reason = "graphics device changed");
		const AssetCacheDiagnostics& GetCacheDiagnostics() const { return m_CacheDiagnostics; }
		void ResetCacheDiagnostics() { m_CacheDiagnostics = {}; }
		void RecordStaticGpuBufferCreate() { ++m_CacheDiagnostics.StaticGpuBufferCreates; }

		// Project-scoped read-only render/rig caches shared across Edit and Play scenes.
		// Mutable per-entity state (MaterialInstance overrides, animation time, bone matrices)
		// remains strictly per-Scene.
		bool ResolveSharedMeshResource(AssetHandle handle, Ref<Mesh>& outMesh, Ref<Model>& outModel, bool stream = false);
		Ref<const SkeletonArtifact> LoadSharedSkeleton(AssetHandle handle);
		// Optional bounded strong-reference warm cache for unloaded shared models/rigs.
		// Default is 0 (pure weak-reference index: live scenes keep shared resources resident,
		// and unloaded resources expire immediately).
		void SetWarmSharedResourceCapacity(size_t capacity);
		size_t GetWarmSharedResourceCapacity() const noexcept { return m_WarmSharedResourceCapacity; }

		uint64_t GetTextureCacheRevision() const { return m_TextureCacheRevision; }
		uint64_t GetImportRevision() const { return m_ImportRevision; }
		AssetImportCoordinator& GetImportCoordinator() { return m_ImportCoordinator; }
		const AssetImportCoordinator& GetImportCoordinator() const
		{
			return m_ImportCoordinator;
		}
		AssetDatabase& GetDatabase() { return m_Database; }
		const AssetDatabase& GetDatabase() const { return m_Database; }

		Ref<Texture2D> LoadTexture(AssetHandle handle);
		// Graphics/application thread only. Queries never perform I/O or publish
		// resources. Requests stream in cooked players; authoring uses the existing
		// synchronous importer/GPU loader. A placeholder is never Ready.
		TextureLoadState RequestTextureLoad(AssetHandle handle);
		TextureLoadState GetTextureLoadState(AssetHandle handle) const;
		std::string GetTextureLoadError(AssetHandle handle) const;
		// Loads and publishes an offline shader artifact on the calling graphics
		// thread. A current renderer context is required for the first load.
		Ref<Shader> LoadShader(AssetHandle handle);
		// Player startup uses this after mounting a package so every Shader in the
		// cooked dependency closure is validated and linked before scene execution.
		bool PreloadCookedShaders(std::string& error);
		bool ResolveSpriteAsset(AssetHandle handle, ResolvedSpriteAsset& sprite) const;
		Ref<Texture2D> GetMissingTexture();
		// Player startup adds all package textures to a bounded, non-blocking
		// backlog. Workers only read and validate immutable artifact bytes. Call
		// PumpTexturePublishes from the application thread after the graphics
		// context is current to create a small number of GPU resources per frame.
		// The byte limit is the worst-case RGBA size of every mip, including the
		// fallback cost when a platform cannot upload BC3 directly.
		size_t BeginCookedTexturePreload();
		size_t PumpTexturePublishes(uint32_t maximumUploads = 2,
			uint64_t maximumUploadBytes = 32ULL * 1024ULL * 1024ULL,
            double maximumMilliseconds = 2.0);
		TextureStreamingStats GetTextureStreamingStats() const;

		void Release(AssetHandle handle);
		void ReleaseAll();

		bool MoveAsset(const std::filesystem::path& source,
			const std::filesystem::path& destination);
		bool MoveAsset(AssetHandle handle, const std::filesystem::path& destination);
		bool DeleteAsset(const std::filesystem::path& path, bool force = false,
			std::vector<AssetReference>* references = nullptr);
		bool DeleteAsset(AssetHandle handle, bool force = false,
			std::vector<AssetReference>* references = nullptr);
		std::vector<AssetReference> FindReferences(AssetHandle handle) const;
		using LiveReferenceProvider = std::function<std::vector<AssetReference>(AssetHandle)>;
		void SetLiveReferenceProvider(LiveReferenceProvider provider)
		{
			m_LiveReferenceProvider = std::move(provider);
		}

		std::filesystem::path ResolvePath(AssetHandle handle) const;
		AssetRegistry& GetRegistry() { return m_Registry; }
		const AssetRegistry& GetRegistry() const { return m_Registry; }
		AssetRegistry& Registry() { return m_Registry; }
		const AssetRegistry& Registry() const { return m_Registry; }

		// The current cooked package contains a path-free start-scene manifest and
		// project collision matrix, followed by a fixed handle/type/offset/size index
		// and cooked asset bytes. The explicit
		// overload can build an asset-only package (handle 0) only when the manager
		// was initialized without a Project.
		bool CookToPackage(const std::filesystem::path& packagePath);
		bool CookToPackage(const std::filesystem::path& packagePath,
			AssetHandle startSceneHandle, std::vector<std::string>* inclusionReport = nullptr);
		// Tests and non-Editor authoring tools may provide an already validated
		// Release build explicitly. Normal project cooks discover last-good.json.
		bool SetManagedCookPayload(std::vector<uint8_t> assembly,
			std::string scriptManifestJson, std::string buildID,
			std::vector<uint8_t> pdb = {});
		void ClearManagedCookPayload() { m_ManagedCookPayloadOverride.reset(); }
		bool MountCookedPackage(const std::filesystem::path& packagePath);
		void UnmountCookedPackage();
		bool IsCookedPackageMounted() const { return !m_CookedPackagePath.empty(); }
		// Handles of every entry in the mounted package, sorted by package
		// offset. Read-only inspection support for TomCatCLI pak --inspect.
		std::vector<AssetHandle> GetCookedEntryHandles() const;
		const std::filesystem::path& GetCookedPackagePath() const { return m_CookedPackagePath; }
		AssetHandle GetCookedEntrySceneHandle() const
		{
			return IsCookedPackageMounted() ? m_CookedEntrySceneHandle : AssetHandle(0);
		}
		AssetHandle GetCookedStartSceneHandle() const { return GetCookedEntrySceneHandle(); }
		const std::vector<AssetHandle>& GetCookedBuildSceneHandles() const
		{
			return m_CookedBuildSceneHandles;
		}
		uint32_t GetCookedPackageVersion() const
		{
			return IsCookedPackageMounted() ? m_CookedPackageVersion : 0;
		}
		const PlayerSettings& GetCookedPlayerSettings() const
		{
			return m_CookedPlayerSettings;
		}
		std::optional<uint32_t> GetCookedBuildSceneIndex(AssetHandle handle) const;
		AssetHandle GetCookedBuildSceneHandle(uint32_t index) const;
		// Authoring reads the active Project; a cooked runtime reads the immutable
		// matrix embedded in the v5 package header.
		Physics2DSettings GetPhysics2DSettings() const;
		Physics3DSettings GetPhysics3DSettings() const;
		int ResolveRenderQuality(int sceneQuality) const;
		void SetRenderOverride(int quality, int debug = 0) { m_QualityOverride=quality; m_RenderDebug=debug; }
		int GetRenderDebug() const { return m_RenderDebug; }

		const ManagedPackagePayload* GetCookedManagedPayload() const
		{
			return IsCookedPackageMounted() && m_CookedManagedPayload
				? &*m_CookedManagedPayload : nullptr;
		}
		const std::vector<uint8_t>& GetCookedModulePayload() const { return m_CookedModulePayload; }
		bool ReadAssetBytes(AssetHandle handle, std::vector<uint8_t>& bytes,
			AssetType* type = nullptr) const;
		std::vector<uint8_t> ReadAssetBytes(AssetHandle handle) const;
		[[nodiscard]] bool TryGetCookedAssetRange(AssetHandle handle,
			CookedAssetRange& range) const;

	private:
		struct CookedEntry
		{
			AssetType Type = AssetType::None;
			uint64_t Offset = 0;
			uint64_t Size = 0;
			std::array<uint8_t, 32> SHA256Digest{};
			bool HasSHA256Digest = false;
		};

		struct PreparedTexture
		{
			AssetHandle Handle = AssetHandle(0);
			uint64_t Generation = 0;
			uint64_t HandleGeneration = 0;
			std::vector<uint8_t> Bytes;
			std::filesystem::path SourcePath;
			ResolvedSpriteAsset Sprite;
			bool HasSpriteDescriptor = false;
			uint64_t EstimatedUploadBytes = 0;
			std::string Error;
		};

		struct RenderRequest {
            AssetHandle Source{0};
            AssetType Type{};
            uint64_t Revision=0, Device=0, Project=0;
            std::shared_ptr<AssetLoadCancellation> Cancel=std::make_shared<AssetLoadCancellation>();
            bool Owned=false;
            std::future<DecodedMeshLoadResult> MeshTask;
            std::future<DecodedMaterialLoadResult> MaterialTask;
            std::future<AssetLoadResult> TextureTask;
        };
        struct Resident {
            uint64_t Last=0, Bytes=0;
            AssetType Type{};
            Ref<Mesh> Geometry;
            Ref<Model> Imported;
        };
        StreamStats m_StreamStats;
        AssetHandle m_NextResident{0};
        size_t m_ColdScanRemaining=0;
        bool m_StreamingEnabled=false;
        std::unordered_map<AssetHandle, RenderRequest> m_RenderRequests;
        std::deque<AssetHandle> m_RenderQueue;
        std::vector<AssetHandle> m_Running;
        std::unordered_map<AssetHandle, Resident> m_Resident;
        std::unordered_map<AssetHandle, std::weak_ptr<void>> m_RenderOwners;
        bool TryStartRender(RenderRequest& request);
        std::unordered_set<AssetHandle> m_StreamFailures;
        void EnqueueRender(AssetHandle handle, AssetType type, AssetHandle source);
        void ForgetRender(AssetHandle handle);
        bool BuildSharedMesh(AssetHandle handle, DecodedMeshLoadResult& loaded, Ref<Mesh>& outMesh, Ref<Model>& outModel);
        struct SharedMeshCacheEntry
		{
			uint64_t ProjectGeneration = 0;
			uint64_t GraphicsDeviceGeneration = 0;
			uint64_t ImportRevision = 0;
			uint64_t TextureResetRevision = 0;
			std::weak_ptr<Mesh> Geometry;
			std::weak_ptr<Model> ImportedModel;
		};

		struct SharedSkeletonCacheEntry
		{
			uint64_t ProjectGeneration = 0;
			uint64_t ImportRevision = 0;
			std::weak_ptr<const SkeletonArtifact> Skeleton;
		};

		struct WarmSharedResource
		{
			AssetHandle Handle = AssetHandle(0);
			Ref<Mesh> Geometry;
			Ref<Model> ImportedModel;
			Ref<const SkeletonArtifact> Skeleton;
		};

		AssetManager() = default;
		AssetManager(const AssetManager&) = delete;
		AssetManager& operator=(const AssetManager&) = delete;

		Ref<Texture2D> CacheMissingTexture(AssetHandle handle, const char* reason);
		bool ResolveTextureLoadHandle(AssetHandle handle, AssetHandle& resolved) const;
		bool RequestCookedTexture(AssetHandle handle, bool prioritize);
		void ScheduleTextureBacklog();
		void PrepareCookedTexture(AssetHandle handle, uint64_t generation,
			uint64_t handleGeneration,
			std::filesystem::path packagePath, uint64_t offset, uint64_t size,
			const std::array<uint8_t, 32>& expectedDigest, bool verifyDigest,
			bool requireArtifact);
		void CancelTextureStreaming(bool waitForJobs);
		void CancelTextureStreamingForHandles(const std::unordered_set<AssetHandle>& handles);
		void ReleaseHandles(const std::vector<AssetHandle>& handles);
		void EvictSharedRenderCaches(const std::unordered_set<AssetHandle>& handles);
		void ClearSharedRenderCaches();
		void TouchWarmSharedResource(AssetHandle handle, const Ref<Mesh>& geometry,
			const Ref<Model>& model, const Ref<const SkeletonArtifact>& skeleton);
		bool DeleteAssetInternal(const std::filesystem::path& path, bool force,
			std::vector<AssetReference>* references, AssetHandle expectedHandle);
		bool BeginAsyncLoad();
		void FinishAsyncLoad() noexcept;
		void EnableAsyncLoads();
		bool StopAndWaitForAsyncLoads();

	private:
		AssetRegistry m_Registry;
		AssetDatabase m_Database;
		AssetImportCoordinator m_ImportCoordinator;
		uint64_t m_ImportRevision = 0;
		uint64_t m_TextureCacheRevision = 0;
		uint64_t m_GlobalImportResetRevision = 0;
		uint64_t m_GlobalTextureResetRevision = 0;
		uint64_t m_GlobalMaterialResetRevision = 0;
		std::unordered_map<uint64_t, uint64_t> m_AssetImportRevisions;
		std::unordered_map<uint64_t, uint64_t> m_AssetTextureRevisions;
		std::unordered_map<uint64_t, uint64_t> m_AssetMaterialRevisions;
		std::deque<std::pair<uint64_t, AssetHandle>> m_ImportChangeLog;
		std::deque<std::pair<uint64_t, AssetHandle>> m_TextureChangeLog;
		std::deque<std::pair<uint64_t, AssetHandle>> m_MaterialChangeLog;
		static constexpr size_t MaxAssetChangeLogEntries = 4096;
		void RecordImportHandleChangeLocked(AssetHandle handle);
		void RecordTextureHandleChangeLocked(AssetHandle handle);
		void RecordMaterialHandleChangeLocked(AssetHandle handle);
		bool m_RegistryInitialized = false;
		std::mutex m_AsyncLoadMutex;
		std::condition_variable m_AsyncLoadsIdle;
		size_t m_AsyncLoadsInFlight = 0;
		bool m_AcceptingAsyncLoads = false;
		std::unordered_map<AssetHandle, Ref<Texture2D>> m_TextureCache;
		std::unordered_map<AssetHandle, Ref<Shader>> m_ShaderCache;
        std::unordered_map<AssetHandle, Ref<const MaterialArtifact>> m_MaterialCache;
		std::unordered_set<AssetHandle> m_OverriddenMaterials;
		mutable std::unordered_map<AssetHandle, ResolvedSpriteAsset> m_SpriteDescriptorCache;
		std::unordered_map<uint64_t, SharedMeshCacheEntry> m_SharedMeshCache;
		std::unordered_map<uint64_t, SharedSkeletonCacheEntry> m_SharedSkeletonCache;
		std::deque<WarmSharedResource> m_WarmSharedResources;
		size_t m_WarmSharedResourceCapacity = 0;
		uint64_t m_ProjectGeneration = 1;
		uint64_t m_GraphicsDeviceGeneration = 1;
		AssetCacheDiagnostics m_CacheDiagnostics;
		Ref<Texture2D> m_MissingTexture;
		mutable std::mutex m_TextureStreamingMutex;
		std::condition_variable m_TextureStreamingCapacity;
		std::condition_variable m_TextureStreamingIdle;
		std::deque<AssetHandle> m_TexturePreloadBacklog;
		std::unordered_set<AssetHandle> m_TextureBacklogSet;
		std::unordered_set<AssetHandle> m_TexturePending;
		std::deque<PreparedTexture> m_PreparedTextures;
		std::unordered_map<AssetHandle, std::string> m_TextureFailures;
		std::unordered_map<AssetHandle, uint64_t> m_TextureHandleGenerations;
		uint64_t m_PreparedTextureBytes = 0;
		uint64_t m_TextureStreamingGeneration = 1;
		size_t m_TextureJobsInFlight = 0;
        double m_LastPublishMilliseconds = 0, m_PeakPublishMilliseconds = 0;
        uint64_t m_PublishOverruns = 0, m_OversizedUploads = 0;
		LiveReferenceProvider m_LiveReferenceProvider;

		std::filesystem::path m_CookedPackagePath;
		uint64_t m_CookedPackageSize = 0;
		uint32_t m_CookedPackageVersion = 0;
		AssetHandle m_CookedEntrySceneHandle = AssetHandle(0);
		std::vector<AssetHandle> m_CookedBuildSceneHandles;
		Physics2DSettings m_CookedPhysics2DSettings;
		Physics3DSettings m_CookedPhysics3DSettings;
		PlayerSettings m_CookedPlayerSettings;
		int m_QualityOverride = -1, m_RenderDebug = 0;
		std::optional<ManagedPackagePayload> m_CookedManagedPayload;
		std::vector<uint8_t> m_CookedModulePayload;
		std::unordered_map<AssetHandle, CookedEntry> m_CookedEntries;
		mutable std::ifstream m_CookedPackageStream;
		mutable std::mutex m_CookedPackageMutex;

		// Authoring-only input used by the convenience CookToPackage overload.
		// ProjectSettings/BuildSettings.json is the stable source of truth; the
		// cooked package serializes its entry and ordered enabled-scene handles.
		std::weak_ptr<Project> m_AuthoringProject;
		bool m_UsesProjectConfiguration = false;
		double m_LastShutdownWaitMs = 0.0;
		uint64_t m_MaterialOverrideRevision=0;
		std::optional<ManagedPackagePayload> m_ManagedCookPayloadOverride;
	};

}
