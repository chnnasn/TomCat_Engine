#include "tcpch.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "AssetManager.h"
#include "AssetManagerInternal.h"
#include "AssetJobSystem.h"
#include "SpriteAsset.h"
#include "ShaderArtifact.h"
#include "TextureArtifact.h"
#include "MeshColliderAsset.h"
#include "PhysicsAsset.h"
#include "SoundGraphAsset.h"

#include "TomCat/Audio/AudioEngine.h"
#include "TomCat/Module/ModuleSystem.h"
#include "TomCat/Module/ModulePackage.h"
#include "TomCat/Project/Project.h"
#include "TomCat/Renderer/Font.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Renderer/Model.h"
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

	namespace {

		template<typename ArtifactData, AssetType ExpectedType, typename Decoder>
		DecodedAssetLoadResult<ArtifactData, ExpectedType> DecodeLoadedArtifact(
			AssetLoadResult loaded, Decoder&& decoder)
		{
			DecodedAssetLoadResult<ArtifactData, ExpectedType> result;
			result.Status = loaded.Status;
			result.Handle = loaded.Artifact.Handle;
			result.Type = loaded.Artifact.Type;
			result.ArtifactKey = std::move(loaded.Artifact.ArtifactKey);
			result.Format = std::move(loaded.Artifact.Format);
			result.SubAssets = std::move(loaded.Artifact.SubAssets);
			result.DependencyKeys = std::move(loaded.Artifact.DependencyKeys);
			result.FromCache = loaded.Artifact.FromCache;
			result.Error = std::move(loaded.Error);
			if (result.Status != AssetLoadStatus::Success)
				return result;
			if (result.Type != ExpectedType)
			{
				result.Status = AssetLoadStatus::UnsupportedType;
				result.Error = "asset type does not match the requested decoded loader";
				return result;
			}
			std::string decodeError;
			if (!decoder(std::move(loaded.Artifact.Bytes), result.Asset, decodeError))
			{
				result.Status = AssetLoadStatus::ImportFailed;
				result.Error = decodeError.empty()
					? "imported artifact failed typed decoding" : std::move(decodeError);
			}
			return result;
		}

	}

	AssetLoadResult AssetManager::LoadImportedArtifact(AssetHandle handle,
		AssetLoadOptions options)
	{
		if (IsCookedPackageMounted())
		{
			AssetLoadResult result;
			AssetType type = AssetType::None;
			if (!ReadAssetBytes(handle, result.Artifact.Bytes, &type))
			{
				result.Status = AssetLoadStatus::NotFound;
				result.Error = "asset handle is not present in the cooked package";
				return result;
			}
			// Pixel-sized whole textures cook as a full-image Sprite envelope.
			// Raw-texture consumers see the embedded texture payload instead,
			// so the PixelsPerUnit default never changes how a texture entry
			// loads for non-sprite uses (HDR panoramas, material textures).
			if (type == AssetType::Texture2D)
			{
				ResolvedSpriteAsset envelope;
				std::span<const uint8_t> embedded;
				if (ParseCookedSpriteSubAsset(result.Artifact.Bytes, envelope,
					embedded))
					result.Artifact.Bytes.assign(embedded.begin(), embedded.end());
			}
			result.Status = AssetLoadStatus::Success;
			result.Artifact.Handle = handle;
			result.Artifact.Type = type;
			result.Artifact.Format = "cooked/tcpak";
			return result;
		}
		if (FindBuiltInFontAsset(handle))
		{
			AssetLoadResult result;
			if (options.Cancellation
				&& options.Cancellation->IsCancellationRequested())
			{
				result.Status = AssetLoadStatus::Cancelled;
				result.Error = "asset load was cancelled";
				return result;
			}
			const std::filesystem::path source = GetBuiltInFontAssetPath(handle);
			if (source.empty() || !ReadWholeFile(source, result.Artifact.Bytes))
			{
				result.Status = AssetLoadStatus::SourceReadFailed;
				result.Error = "engine Font source is missing or unreadable";
				return result;
			}
			if (options.Cancellation
				&& options.Cancellation->IsCancellationRequested())
			{
				result.Artifact.Bytes.clear();
				result.Status = AssetLoadStatus::Cancelled;
				result.Error = "asset load was cancelled";
				return result;
			}
			result.Status = AssetLoadStatus::Success;
			result.Artifact.Handle = handle;
			result.Artifact.Type = AssetType::Font;
			result.Artifact.SourceSHA256 = ComputeSHA256(result.Artifact.Bytes);
			result.Artifact.Format = "font/ttf";
			return result;
		}
		if (!m_RegistryInitialized)
		{
			AssetLoadResult result;
			result.Status = AssetLoadStatus::NotInitialized;
			result.Error = "asset registry is not initialized";
			return result;
		}
		return m_Database.LoadArtifact(handle, std::move(options));
	}

	std::future<AssetLoadResult> AssetManager::LoadImportedArtifactAsync(
		AssetHandle handle, AssetLoadOptions options)
	{
		if (!BeginAsyncLoad())
		{
			AssetLoadResult result;
			result.Status = AssetLoadStatus::NotInitialized;
			result.Error = "asset manager is not accepting asynchronous loads";
			std::promise<AssetLoadResult> promise;
			std::future<AssetLoadResult> future = promise.get_future();
			promise.set_value(std::move(result));
			return future;
		}

		if (!IsCookedPackageMounted())
		{
			try
			{
				if (m_RegistryInitialized && !FindBuiltInFontAsset(handle))
				{
					std::future<AssetLoadResult> future =
						m_Database.LoadArtifactAsync(handle, std::move(options));
					// The database owns the task after successful submission and its
					// shutdown gate protects the registry for the rest of the load.
					FinishAsyncLoad();
					return future;
				}
				std::promise<AssetLoadResult> promise;
				std::future<AssetLoadResult> future = promise.get_future();
				promise.set_value(LoadImportedArtifact(handle, std::move(options)));
				FinishAsyncLoad();
				return future;
			}
			catch (...)
			{
				FinishAsyncLoad();
				throw;
			}
		}
		uint64_t reservation = 0;
		const auto entry = m_CookedEntries.find(handle);
		if (entry != m_CookedEntries.end())
			reservation = entry->second.Size;
		try
		{
			return AssetJobSystem::Get().Submit(reservation,
				[this, handle, options = std::move(options)]() mutable
				{
					try
					{
						AssetLoadResult result = LoadImportedArtifact(handle,
							std::move(options));
						FinishAsyncLoad();
						return result;
					}
					catch (...)
					{
						FinishAsyncLoad();
						throw;
					}
				});
		}
		catch (...)
		{
			FinishAsyncLoad();
			throw;
		}
	}

    Ref<const MaterialArtifact> AssetManager::GetRuntimeMaterial(AssetHandle handle, bool stream) {
        if(auto it=m_Resident.find(handle);it!=m_Resident.end()) it->second.Last=m_StreamStats.Frame;
        if (static_cast<uint64_t>(handle)==0) return {};
        if (const auto found=m_MaterialCache.find(handle); found!=m_MaterialCache.end()) return found->second;
        if(stream && m_StreamingEnabled) { EnqueueRender(handle,AssetType::Material,handle); return {}; }
        auto result=LoadMaterial(handle);
        Ref<const MaterialArtifact> material;
        if(result.Succeeded()) material=std::make_shared<MaterialArtifact>(std::move(result.Asset));
        else TC_Core_Warn("Material {0} could not be loaded: {1}",static_cast<uint64_t>(handle),result.Error);
        m_MaterialCache[handle]=material; return material;
    }

	bool AssetManager::SetMaterialParameterOverride(AssetHandle handle,
		std::string_view name, MaterialParameterType type,
		const std::array<uint32_t, 4>& rawValue, std::string& error)
	{
		if (name.empty() || name.size() > 256)
		{
			error = "material parameter name must be 1-256 bytes";
			return false;
		}
		if (type < MaterialParameterType::Bool || type > MaterialParameterType::Float4)
		{
			error = "material parameter type is invalid";
			return false;
		}
		const Ref<const MaterialArtifact> current = GetRuntimeMaterial(handle);
		if (!current)
		{
			error = "material could not be loaded";
			return false;
		}
		// Copy-on-write: a frame that already captured the previous Ref keeps
		// drawing with consistent values, and the new pointer starts a new batch.
		auto updated = std::make_shared<MaterialArtifact>(*current);
		auto found = std::find_if(updated->Parameters.begin(), updated->Parameters.end(),
			[&](const MaterialParameter& parameter) { return parameter.Name == name; });
		if (found == updated->Parameters.end())
		{
			MaterialParameter parameter;
			parameter.Name = std::string(name);
			parameter.Type = type;
			updated->Parameters.push_back(std::move(parameter));
			found = std::prev(updated->Parameters.end());
		}
		else if (found->Type != type)
		{
			error = "material parameter '" + std::string(name)
				+ "' has a different type";
			return false;
		}
		found->RawValue = rawValue;
		m_MaterialCache[handle] = std::move(updated);
		m_OverriddenMaterials.insert(handle);
        ++m_MaterialOverrideRevision;
		RecordMaterialHandleChangeLocked(handle);
		return true;
	}

	bool AssetManager::SetMaterialTextureOverride(AssetHandle handle,
		std::string_view name, AssetHandle texture, std::string& error)
	{
		if (name.empty() || name.size() > 256)
		{
			error = "material texture name must be 1-256 bytes";
			return false;
		}
		const Ref<const MaterialArtifact> current = GetRuntimeMaterial(handle);
		if (!current)
		{
			error = "material could not be loaded";
			return false;
		}
		auto updated = std::make_shared<MaterialArtifact>(*current);
		auto found = std::find_if(updated->Textures.begin(), updated->Textures.end(),
			[&](const MaterialTextureBinding& binding) { return binding.Name == name; });
		if (found == updated->Textures.end())
			updated->Textures.push_back({ std::string(name), texture });
		else
			found->Texture = texture;
		m_MaterialCache[handle] = std::move(updated);
		m_OverriddenMaterials.insert(handle);
        ++m_MaterialOverrideRevision;
		RecordMaterialHandleChangeLocked(handle);
		return true;
	}

	void AssetManager::ClearMaterialOverrides()
	{
        if (!m_OverriddenMaterials.empty())
		{
			++m_MaterialOverrideRevision;
			for (const AssetHandle handle : m_OverriddenMaterials)
			{
				RecordMaterialHandleChangeLocked(handle);
				m_MaterialCache.erase(handle);
			}
		}
		m_OverriddenMaterials.clear();
	}

	DecodedMaterialLoadResult AssetManager::LoadMaterial(AssetHandle handle,
		AssetLoadOptions options)
	{
		TC_PROFILE_SCOPE("Material artifact load and decode");
		return DecodeLoadedArtifact<MaterialArtifact, AssetType::Material>(
			LoadImportedArtifact(handle, std::move(options)),
			[](std::vector<uint8_t>&& bytes, MaterialArtifact& artifact,
				std::string& error)
			{
				return DecodeMaterialArtifact(bytes, artifact, error);
			});
	}

	std::future<DecodedMaterialLoadResult> AssetManager::LoadMaterialAsync(
		AssetHandle handle, AssetLoadOptions options)
	{
		std::future<AssetLoadResult> untyped = LoadImportedArtifactAsync(handle,
			std::move(options));
		return AssetJobSystem::Get().Submit(0,
			[untyped = std::move(untyped)]() mutable
			{
				return DecodeLoadedArtifact<MaterialArtifact, AssetType::Material>(
					untyped.get(),
					[](std::vector<uint8_t>&& bytes, MaterialArtifact& artifact,
						std::string& error)
					{
						return DecodeMaterialArtifact(bytes, artifact, error);
					});
			});
	}

	DecodedMeshLoadResult AssetManager::LoadMesh(AssetHandle handle,
		AssetLoadOptions options)
	{
		TC_PROFILE_SCOPE("Mesh artifact load and decode");
		DecodedMeshLoadResult result = DecodeLoadedArtifact<MeshArtifact, AssetType::Mesh>(
			LoadImportedArtifact(handle, std::move(options)),
			[](std::vector<uint8_t>&& bytes, MeshArtifact& artifact,
				std::string& error)
			{
				return DecodeMeshArtifact(std::move(bytes), artifact, error);
			});
		if (result.Succeeded())
			++m_CacheDiagnostics.MeshDecodes;
		return result;
	}

	bool AssetManager::ResolveSharedMeshResource(AssetHandle handle, Ref<Mesh>& outMesh, Ref<Model>& outModel, bool stream)
	{
		outMesh.reset();
		outModel.reset();
		const uint64_t raw = static_cast<uint64_t>(handle);
		if (raw == 0)
			return false;
		const uint64_t assetRev = GetAssetImportRevision(handle);
		const uint64_t texResetRev = [&]()
		{
			std::lock_guard lock(m_TextureStreamingMutex);
			return m_GlobalTextureResetRevision;
		}();

		if (auto it = m_SharedMeshCache.find(raw); it != m_SharedMeshCache.end())
		{
			const SharedMeshCacheEntry& entry = it->second;
			if (entry.ProjectGeneration == m_ProjectGeneration
				&& entry.GraphicsDeviceGeneration == m_GraphicsDeviceGeneration
				&& entry.ImportRevision == assetRev
				&& entry.TextureResetRevision == texResetRev)
			{
				outMesh = entry.Geometry.lock();
				outModel = entry.ImportedModel.lock();
				if (outMesh || outModel)
				{
					++m_CacheDiagnostics.ModelCacheHits;
                    if(auto it=m_Resident.find(handle);it!=m_Resident.end()) it->second.Last=m_StreamStats.Frame;
					TouchWarmSharedResource(handle, outMesh, outModel, {});
					return true;
				}
			}
		}

		if(stream && m_StreamingEnabled) { EnqueueRender(handle,AssetType::Mesh,handle); return false; }
        auto loaded = LoadMesh(handle);
        return BuildSharedMesh(handle,loaded,outMesh,outModel);
    }

    bool AssetManager::BuildSharedMesh(AssetHandle handle, DecodedMeshLoadResult& loaded, Ref<Mesh>& outMesh, Ref<Model>& outModel)
    {
        const auto raw=uint64_t(handle);
        if (!loaded.Succeeded())
        {
			TC_Core_Warn("Mesh load failed: {0}", loaded.Error);
			return false;
		}
		if (!loaded.Asset.GetParts().empty())
		{
			outModel = Model::FromArtifact(loaded.Asset);
			if (!outModel)
				return false;
		}
		else
		{
			std::vector<Vertex> vertices(loaded.Asset.GetVertexCount());
			std::vector<uint32_t> indices(loaded.Asset.GetIndexCount());
			for (uint32_t i = 0; i < vertices.size(); ++i)
			{
				MeshArtifactVertex v;
				if (!loaded.Asset.DecodeVertex(i, v))
					return false;
				vertices[i] = { { v.Position[0], v.Position[1], v.Position[2] },
					{ v.Normal[0], v.Normal[1], v.Normal[2] }, { v.TexCoord[0], v.TexCoord[1] },
					{ v.Tangent[0], v.Tangent[1], v.Tangent[2], v.Tangent[3] } };
			}
			for (uint32_t i = 0; i < indices.size(); ++i)
				if (!loaded.Asset.DecodeIndex(i, indices[i]))
					return false;
			outMesh = Mesh::Create(vertices, indices);
			outMesh->SetLods(loaded.Asset.GetLods());
		}

		++m_CacheDiagnostics.ModelBuilds;
		SharedMeshCacheEntry entry;
		entry.ProjectGeneration = m_ProjectGeneration;
		entry.GraphicsDeviceGeneration = m_GraphicsDeviceGeneration;
		entry.ImportRevision = GetAssetImportRevision(handle);
		{
			std::lock_guard lock(m_TextureStreamingMutex);
			entry.TextureResetRevision = m_GlobalTextureResetRevision;
		}
		entry.Geometry = outMesh;
		entry.ImportedModel = outModel;
		m_SharedMeshCache[raw] = std::move(entry);
		TouchWarmSharedResource(handle, outMesh, outModel, {});
		return true;
	}

	Ref<const SkeletonArtifact> AssetManager::LoadSharedSkeleton(AssetHandle handle)
	{
		const uint64_t raw = static_cast<uint64_t>(handle);
		if (raw == 0)
			return {};
		const uint64_t assetRev = GetAssetImportRevision(handle);

		if (auto it = m_SharedSkeletonCache.find(raw); it != m_SharedSkeletonCache.end())
		{
			const SharedSkeletonCacheEntry& entry = it->second;
			if (entry.ProjectGeneration == m_ProjectGeneration && entry.ImportRevision == assetRev)
			{
				if (auto existing = entry.Skeleton.lock())
				{
					++m_CacheDiagnostics.SkeletonCacheHits;
					TouchWarmSharedResource(handle, {}, {}, existing);
					return existing;
				}
			}
		}

		// If the full renderable model is already resident in the shared cache, reuse its rig
		// definition without re-decoding the mesh artifact from disk.
		if (auto it = m_SharedMeshCache.find(raw); it != m_SharedMeshCache.end())
		{
			const SharedMeshCacheEntry& entry = it->second;
			if (entry.ProjectGeneration == m_ProjectGeneration && entry.ImportRevision == assetRev)
			{
				if (auto model = entry.ImportedModel.lock())
				{
					if (!model->GetSkeleton().Bones.empty() || !model->GetSkeleton().Clips.empty())
					{
						auto skel = std::make_shared<const SkeletonArtifact>(model->GetSkeleton());
						++m_CacheDiagnostics.SkeletonCacheHits;
						SharedSkeletonCacheEntry sEntry;
						sEntry.ProjectGeneration = m_ProjectGeneration;
						sEntry.ImportRevision = assetRev;
						sEntry.Skeleton = skel;
						m_SharedSkeletonCache[raw] = std::move(sEntry);
						TouchWarmSharedResource(handle, {}, {}, skel);
						return skel;
					}
				}
			}
		}

		auto loaded = LoadMesh(handle);
		if (!loaded.Succeeded())
			return {};
		auto skel = std::make_shared<const SkeletonArtifact>(loaded.Asset.GetSkeleton());
		++m_CacheDiagnostics.SkeletonBuilds;
		SharedSkeletonCacheEntry sEntry;
		sEntry.ProjectGeneration = m_ProjectGeneration;
		sEntry.ImportRevision = GetAssetImportRevision(handle);
		sEntry.Skeleton = skel;
		m_SharedSkeletonCache[raw] = std::move(sEntry);
		TouchWarmSharedResource(handle, {}, {}, skel);
		return skel;
	}

	std::future<DecodedMeshLoadResult> AssetManager::LoadMeshAsync(
		AssetHandle handle, AssetLoadOptions options)
	{
		std::future<AssetLoadResult> untyped = LoadImportedArtifactAsync(handle,
			std::move(options));
		return AssetJobSystem::Get().Submit(0,
			[untyped = std::move(untyped)]() mutable
			{
				return DecodeLoadedArtifact<MeshArtifact, AssetType::Mesh>(
					untyped.get(),
					[](std::vector<uint8_t>&& bytes, MeshArtifact& artifact,
						std::string& error)
					{
						return DecodeMeshArtifact(std::move(bytes), artifact, error);
					});
			});
	}

	std::future<DecodedMeshLoadResult> AssetManager::TryQueueMesh(AssetHandle handle)
    {
        RenderRequest request;
        request.Type=AssetType::Mesh;
        request.Source=handle;
        if(!TryStartRender(request)) return {};
        return std::move(request.MeshTask);
    }

    bool AssetManager::TryStartRender(RenderRequest& req)
    {
        // A single job reads, verifies and decodes. Submit() may wait for queue capacity,
        // so never submit a producer/continuation pair from the frame pump.
        auto launch=[&](auto& future, auto decode) {
            using Result=decltype(decode(AssetLoadResult{}));
            auto task=std::make_shared<std::packaged_task<Result()>>(
                [this,h=req.Source,cancel=req.Cancel,decode]() {
                    AssetLoadOptions options;
                    options.Cancellation=cancel;
                    options.DeferMetadataCommit=true;
                    auto result=LoadImportedArtifact(h,options);
                    if(cancel->IsCancellationRequested()) result.Status=AssetLoadStatus::Cancelled;
                    return decode(std::move(result));
                });
            uint64_t estimate=16ull<<20;
            if(auto it=m_CookedEntries.find(req.Source);it!=m_CookedEntries.end()) estimate=it->second.Size;
            if(!BeginAsyncLoad()) return false;
            try {
                if(!AssetJobSystem::Get().TrySchedule(estimate,[this,task] {
                    (*task)();
                    FinishAsyncLoad();
                })) {
                    FinishAsyncLoad();
                    return false;
                }
            } catch(...) { FinishAsyncLoad(); throw; }
            future=task->get_future();
            return true;
        };
        if(req.Type==AssetType::Mesh) return launch(req.MeshTask,[](AssetLoadResult source){
            return DecodeLoadedArtifact<MeshArtifact,AssetType::Mesh>(std::move(source),
                [](std::vector<uint8_t>&& bytes,MeshArtifact& value,std::string& error){
                    return DecodeMeshArtifact(std::move(bytes),value,error);
                });
        });
        if(req.Type==AssetType::Material) return launch(req.MaterialTask,[](AssetLoadResult source){
            return DecodeLoadedArtifact<MaterialArtifact,AssetType::Material>(std::move(source),
                [](std::vector<uint8_t>&& bytes,MaterialArtifact& value,std::string& error){
                    return DecodeMaterialArtifact(bytes,value,error);
                });
        });
        return launch(req.TextureTask,[](AssetLoadResult source){return source;});
    }

    bool AssetManager::RequestCookedTexture(AssetHandle handle, bool prioritize)
	{
		if (!IsCookedPackageMounted() || static_cast<uint64_t>(handle) == 0)
			return false;
		const auto cooked = m_CookedEntries.find(handle);
		if (cooked == m_CookedEntries.end()
			|| cooked->second.Type != AssetType::Texture2D)
			return false;
		const AssetJobSystem::Limits limits = AssetJobSystem::Get().GetLimits();
		if (cooked->second.Size == 0
			|| cooked->second.Size > limits.MemoryBudgetBytes
			|| cooked->second.Size > static_cast<uint64_t>(
				(std::numeric_limits<int>::max)()))
		{
			std::lock_guard lock(m_TextureStreamingMutex);
			m_TextureFailures.emplace(handle,
				"texture artifact exceeds the streaming memory budget");
			return false;
		}

		{
			std::lock_guard lock(m_TextureStreamingMutex);
			if (m_TexturePending.contains(handle)
				|| m_TextureFailures.contains(handle))
				return true;
			if (m_TextureBacklogSet.contains(handle))
			{
				if (prioritize && (m_TexturePreloadBacklog.empty()
					|| m_TexturePreloadBacklog.front() != handle))
				{
					const auto existing = std::find(m_TexturePreloadBacklog.begin(),
						m_TexturePreloadBacklog.end(), handle);
					if (existing != m_TexturePreloadBacklog.end())
					{
						m_TexturePreloadBacklog.erase(existing);
						m_TexturePreloadBacklog.push_front(handle);
						TC_Core_Assert(m_TexturePreloadBacklog.front() == handle,
							"visible texture was not promoted in the preload backlog");
					}
				}
				return true;
			}
			if (prioritize)
				m_TexturePreloadBacklog.push_front(handle);
			else
				m_TexturePreloadBacklog.push_back(handle);
			m_TextureBacklogSet.emplace(handle);
		}
		ScheduleTextureBacklog();
		return true;
	}

	void AssetManager::ScheduleTextureBacklog()
	{
		const AssetJobSystem::Limits limits = AssetJobSystem::Get().GetLimits();
		// Web executes jobs inline (zero workers). A second prepared texture
		// would wait for capacity on the same thread that must publish the first.
		const size_t maximumPending = (std::max<size_t>)(1,
			static_cast<size_t>(limits.WorkerCount) * 2);
		for (;;)
		{
			AssetHandle handle(0);
			uint64_t generation = 0;
			uint64_t handleGeneration = 0;
			CookedEntry entry;
			std::filesystem::path packagePath;
			uint32_t packageVersion = 0;
			{
				std::lock_guard lock(m_TextureStreamingMutex);
				if (m_TexturePending.size() >= maximumPending
					|| m_TexturePreloadBacklog.empty())
					return;
				handle = m_TexturePreloadBacklog.front();
				m_TexturePreloadBacklog.pop_front();
				m_TextureBacklogSet.erase(handle);
				const auto found = m_CookedEntries.find(handle);
				if (found == m_CookedEntries.end()
					|| found->second.Type != AssetType::Texture2D)
					continue;
				entry = found->second;
				packagePath = m_CookedPackagePath;
				packageVersion = m_CookedPackageVersion;
				generation = m_TextureStreamingGeneration;
				handleGeneration = m_TextureHandleGenerations[handle];
				m_TexturePending.emplace(handle);
				++m_TextureJobsInFlight;
			}

			bool scheduled = false;
			try
			{
				scheduled = AssetJobSystem::Get().TrySchedule(entry.Size,
					[this, handle, generation, handleGeneration, packagePath = std::move(packagePath),
						offset = entry.Offset, size = entry.Size,
						expectedDigest = entry.SHA256Digest,
						verifyDigest = entry.HasSHA256Digest,
						requireArtifact = true]() mutable
					{
						try
						{
							PrepareCookedTexture(handle, generation, handleGeneration,
								std::move(packagePath), offset, size, expectedDigest,
								verifyDigest, requireArtifact);
						}
						catch (const std::exception& exception)
						{
							std::lock_guard lock(m_TextureStreamingMutex);
							if (generation == m_TextureStreamingGeneration
								&& handleGeneration == m_TextureHandleGenerations[handle])
							{
								m_TexturePending.erase(handle);
								try { m_TextureFailures[handle] = exception.what(); }
								catch (...) {}
							}
							--m_TextureJobsInFlight;
							m_TextureStreamingIdle.notify_all();
						}
						catch (...)
						{
							std::lock_guard lock(m_TextureStreamingMutex);
							if (generation == m_TextureStreamingGeneration
								&& handleGeneration == m_TextureHandleGenerations[handle])
								m_TexturePending.erase(handle);
							--m_TextureJobsInFlight;
							m_TextureStreamingIdle.notify_all();
						}
					});
			}
			catch (const std::exception& exception)
			{
				TC_Core_Error("Could not queue texture preload {0}: {1}",
					static_cast<uint64_t>(handle), exception.what());
			}
			if (scheduled)
				continue;

			// The global executor is at its queue or memory limit. Put this request
			// back without waiting; a later application-frame pump will retry it.
			{
				std::lock_guard lock(m_TextureStreamingMutex);
				m_TexturePending.erase(handle);
				if (generation == m_TextureStreamingGeneration
					&& !m_TextureBacklogSet.contains(handle))
				{
					m_TexturePreloadBacklog.push_front(handle);
					m_TextureBacklogSet.emplace(handle);
				}
				--m_TextureJobsInFlight;
			}
			m_TextureStreamingIdle.notify_all();
			return;
		}
	}

	void AssetManager::PrepareCookedTexture(AssetHandle handle,
		uint64_t generation, uint64_t handleGeneration, std::filesystem::path packagePath, uint64_t offset,
		uint64_t size, const std::array<uint8_t, 32>& expectedDigest,
		bool verifyDigest, bool requireArtifact)
	{
		PreparedTexture prepared;
		prepared.Handle = handle;
		prepared.Generation = generation;
		prepared.HandleGeneration = handleGeneration;
		prepared.SourcePath = std::move(packagePath);
		{
			std::lock_guard lock(m_TextureStreamingMutex);
			if (generation != m_TextureStreamingGeneration
				|| handleGeneration != m_TextureHandleGenerations[handle])
			{
				--m_TextureJobsInFlight;
				m_TextureStreamingIdle.notify_all();
				return;
			}
		}

		std::ifstream input(prepared.SourcePath, std::ios::binary);
		if (!input || !ReadStreamRange(input, offset, size, prepared.Bytes))
			prepared.Error = "texture artifact bytes could not be read";
		else if (verifyDigest
			&& ComputeSHA256Digest(prepared.Bytes) != expectedDigest)
		{
			prepared.Error =
				"texture artifact SHA-256 no longer matches its tcpak index";
			prepared.Bytes.clear();
		}
		else
		{
			ResolvedSpriteAsset sprite;
			std::span<const uint8_t> atlasBytes;
			if (ParseCookedSpriteSubAsset(prepared.Bytes, sprite, atlasBytes))
			{
				std::vector<uint8_t> payload(atlasBytes.begin(), atlasBytes.end());
				prepared.Bytes = std::move(payload);
				prepared.Sprite = sprite;
				prepared.HasSpriteDescriptor = true;
			}
			else
			{
				prepared.Sprite.TextureHandle = handle;
				prepared.HasSpriteDescriptor = true;
			}

			if (IsTextureArtifact(prepared.Bytes))
			{
				TextureArtifactView artifact;
				if (!ParseTextureArtifact(prepared.Bytes, artifact, prepared.Error))
					prepared.Bytes.clear();
				else
				{
					// Budget against the worst-case RGBA upload. BC3 may be uploaded
					// natively, but OpenGL's compatibility fallback decompresses it.
					for (const TextureArtifactMip& mip : artifact.Mips)
					{
						const uint64_t pixels = static_cast<uint64_t>(mip.Width)
							* static_cast<uint64_t>(mip.Height);
						if (pixels > ((std::numeric_limits<uint64_t>::max)()
							- prepared.EstimatedUploadBytes) / 4ULL)
						{
							prepared.Error = "texture mip upload size overflows uint64";
							prepared.Bytes.clear();
							prepared.EstimatedUploadBytes = 0;
							break;
						}
						prepared.EstimatedUploadBytes += pixels * 4ULL;
					}
				}
			}
			else if (requireArtifact)
			{
				prepared.Error = "current package contains a source image instead of a texture artifact";
				prepared.Bytes.clear();
			}
			else
				prepared.EstimatedUploadBytes = static_cast<uint64_t>(
					prepared.Bytes.size());
		}

		const AssetJobSystem::Limits limits = AssetJobSystem::Get().GetLimits();
		const uint64_t preparedBudget = (std::max<uint64_t>)(1024ULL * 1024ULL,
			limits.MemoryBudgetBytes / 2);
		const size_t preparedCountLimit = (std::max<size_t>)(1,
			static_cast<size_t>(limits.WorkerCount) * 2);
		const uint64_t byteCount = static_cast<uint64_t>(prepared.Bytes.size());
		std::unique_lock lock(m_TextureStreamingMutex);
		m_TextureStreamingCapacity.wait(lock, [&]()
		{
			if (generation != m_TextureStreamingGeneration
				|| handleGeneration != m_TextureHandleGenerations[handle])
				return true;
			if (m_PreparedTextures.empty() && byteCount <= limits.MemoryBudgetBytes)
				return true;
			return m_PreparedTextures.size() < preparedCountLimit
				&& byteCount <= preparedBudget
				&& m_PreparedTextureBytes <= preparedBudget - byteCount;
		});
		if (generation == m_TextureStreamingGeneration
			&& handleGeneration == m_TextureHandleGenerations[handle])
		{
			m_PreparedTextures.emplace_back(std::move(prepared));
			m_PreparedTextureBytes += byteCount;
		}
		--m_TextureJobsInFlight;
		lock.unlock();
		m_TextureStreamingIdle.notify_all();
	}

	size_t AssetManager::BeginCookedTexturePreload()
	{
		if (!IsCookedPackageMounted())
			return 0;
		std::vector<AssetHandle> handles;
		handles.reserve(m_CookedEntries.size());
		for (const auto& [handle, entry] : m_CookedEntries)
			if (entry.Type == AssetType::Texture2D)
				handles.push_back(handle);
		std::sort(handles.begin(), handles.end(), [](AssetHandle left,
			AssetHandle right)
		{
			return static_cast<uint64_t>(left) < static_cast<uint64_t>(right);
		});
		size_t requested = 0;
		for (const AssetHandle handle : handles)
		{
			if (m_TextureCache.contains(handle))
				continue;
			std::lock_guard lock(m_TextureStreamingMutex);
			if (m_TexturePending.contains(handle)
				|| m_TextureBacklogSet.contains(handle)
				|| m_TextureFailures.contains(handle))
				continue;
			m_TexturePreloadBacklog.push_back(handle);
			m_TextureBacklogSet.emplace(handle);
			++requested;
		}
		ScheduleTextureBacklog();
		return requested;
	}

	size_t AssetManager::PumpTexturePublishes(uint32_t maximumUploads,
        uint64_t maximumUploadBytes, double maximumMilliseconds)
    {
        TC_PROFILE_SCOPE("Texture upload queue");
        if (!maximumUploads || !maximumUploadBytes || !std::isfinite(maximumMilliseconds) || maximumMilliseconds <= 0) return 0;
        const auto start = std::chrono::steady_clock::now();
        uint64_t selectedUploadBytes = 0;
        size_t published = 0;
        uint32_t attempted = 0;
        while (attempted < maximumUploads)
        {
            if (attempted && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() >= maximumMilliseconds) break;
            PreparedTexture prepared;
            {
                std::lock_guard lock(m_TextureStreamingMutex);
                if (m_PreparedTextures.empty()) break;
                const uint64_t next = m_PreparedTextures.front().EstimatedUploadBytes;
                if (attempted && (next > maximumUploadBytes || selectedUploadBytes > maximumUploadBytes - next)) break;
                // One oversized atomic texture is admitted to prevent starvation.
                if (next > maximumUploadBytes) ++m_OversizedUploads;
                selectedUploadBytes += next;
                m_PreparedTextureBytes -= m_PreparedTextures.front().Bytes.size();
                prepared = std::move(m_PreparedTextures.front());
                m_PreparedTextures.pop_front();
            }
            ++attempted;
            m_TextureStreamingCapacity.notify_all();

			{
				std::lock_guard lock(m_TextureStreamingMutex);
				if (prepared.Generation != m_TextureStreamingGeneration
					|| prepared.HandleGeneration != m_TextureHandleGenerations[prepared.Handle]
					|| !m_TexturePending.contains(prepared.Handle))
					continue;
			}

			Ref<Texture2D> texture;
			if (prepared.Error.empty() && !prepared.Bytes.empty())
			{
				try
				{
					texture = Texture2D::Create(prepared.Bytes.data(),
						prepared.Bytes.size(), prepared.SourcePath);
				}
				catch (const std::exception& exception)
				{
					prepared.Error = exception.what();
				}
				catch (...)
				{
					prepared.Error = "unknown error while publishing texture to the GPU";
				}
			}
			std::lock_guard lock(m_TextureStreamingMutex);
			if (prepared.Generation != m_TextureStreamingGeneration
				|| prepared.HandleGeneration != m_TextureHandleGenerations[prepared.Handle]
				|| !m_TexturePending.contains(prepared.Handle))
				continue;
			m_TexturePending.erase(prepared.Handle);
			if (texture && texture->IsLoaded())
			{
				m_TextureCache[prepared.Handle] = std::move(texture);
				++m_TextureCacheRevision;
				RecordTextureHandleChangeLocked(prepared.Handle);
				if (prepared.HasSpriteDescriptor)
					m_SpriteDescriptorCache[prepared.Handle] = prepared.Sprite;
				m_TextureFailures.erase(prepared.Handle);
				++published;
			}
			else
			{
				std::string error = prepared.Error.empty()
					? "texture artifact could not be published to the GPU"
					: std::move(prepared.Error);
				m_TextureFailures[prepared.Handle] = error;
				TC_Core_Warn("Using the missing texture for asset {0}: {1}",
					static_cast<uint64_t>(prepared.Handle), error);
			}
		}

        {
            std::lock_guard lock(m_TextureStreamingMutex);
            m_LastPublishMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            m_PeakPublishMilliseconds = std::max(m_PeakPublishMilliseconds, m_LastPublishMilliseconds);
            if (m_LastPublishMilliseconds > maximumMilliseconds) ++m_PublishOverruns;
        }
        ScheduleTextureBacklog();
        return published;
    }

	TextureStreamingStats AssetManager::GetTextureStreamingStats() const
	{
		std::lock_guard lock(m_TextureStreamingMutex);
		return { m_TexturePreloadBacklog.size(), m_TexturePending.size(),
			m_PreparedTextures.size(), m_PreparedTextureBytes,
			m_TextureJobsInFlight, m_LastPublishMilliseconds, m_PeakPublishMilliseconds,
            m_PublishOverruns, m_OversizedUploads };
	}

	void AssetManager::CancelTextureStreaming(bool waitForJobs)
	{
		std::unique_lock lock(m_TextureStreamingMutex);
		++m_TextureStreamingGeneration;
		++m_TextureCacheRevision;
		m_GlobalTextureResetRevision = m_TextureCacheRevision;
		m_TextureChangeLog.clear();
		m_TexturePreloadBacklog.clear();
		m_TextureBacklogSet.clear();
		m_TexturePending.clear();
		m_PreparedTextures.clear();
		m_PreparedTextureBytes = 0;
		m_TextureFailures.clear();
		m_TextureHandleGenerations.clear();
		lock.unlock();
		m_TextureStreamingCapacity.notify_all();
		if (!waitForJobs)
			return;
		lock.lock();
		m_TextureStreamingIdle.wait(lock,
			[this]() { return m_TextureJobsInFlight == 0; });
	}

	void AssetManager::CancelTextureStreamingForHandles(const std::unordered_set<AssetHandle>& handles)
	{
		if (handles.empty())
			return;
		bool freedPrepared = false;
		{
			std::lock_guard lock(m_TextureStreamingMutex);
			++m_TextureCacheRevision;
			for (AssetHandle handle : handles)
			{
				if (static_cast<uint64_t>(handle) == 0)
					continue;
				++m_TextureHandleGenerations[handle];
				RecordTextureHandleChangeLocked(handle);
				m_TextureBacklogSet.erase(handle);
				m_TexturePending.erase(handle);
				m_TextureFailures.erase(handle);
			}
			std::erase_if(m_TexturePreloadBacklog, [&](AssetHandle h) { return handles.contains(h); });
			for (auto it = m_PreparedTextures.begin(); it != m_PreparedTextures.end();)
			{
				if (handles.contains(it->Handle))
				{
					m_PreparedTextureBytes -= it->Bytes.size();
					it = m_PreparedTextures.erase(it);
					freedPrepared = true;
				}
				else
				{
					++it;
				}
			}
		}
		if (freedPrepared)
			m_TextureStreamingCapacity.notify_all();
	}

	Ref<Texture2D> AssetManager::GetMissingTexture()
	{
		if (m_MissingTexture && m_MissingTexture->IsLoaded())
			return m_MissingTexture;

		m_MissingTexture = Texture2D::Create(2, 2);
		if (!m_MissingTexture || !m_MissingTexture->IsLoaded())
		{
			TC_Core_Error("Failed to create the missing-asset texture");
			m_MissingTexture.reset();
			return nullptr;
		}

		constexpr std::array<uint8_t, 16> pixels = {
			255, 0, 255, 255,   0, 0, 0, 255,
			0, 0, 0, 255,       255, 0, 255, 255
		};
		m_MissingTexture->SetData(pixels.data(), static_cast<uint32_t>(pixels.size()));
		return m_MissingTexture;
	}

	Ref<Texture2D> AssetManager::CacheMissingTexture(AssetHandle handle, const char* reason)
	{
		if (static_cast<uint64_t>(handle) != 0)
		{
			TC_Core_Warn("Using the missing texture for asset {0}: {1}",
				static_cast<uint64_t>(handle), reason ? reason : "asset is unavailable");
			std::lock_guard lock(m_TextureStreamingMutex);
			m_TextureFailures[handle] = reason ? reason : "asset is unavailable";
		}
		Ref<Texture2D> missing = GetMissingTexture();
		if (static_cast<uint64_t>(handle) != 0 && missing)
			m_TextureCache[handle] = missing;
		return missing;
	}

	bool AssetManager::ResolveTextureLoadHandle(AssetHandle handle, AssetHandle& resolved) const
	{
		resolved = handle;
		if (static_cast<uint64_t>(handle) == 0) return false;
		if (IsCookedPackageMounted())
		{
			const auto entry = m_CookedEntries.find(handle);
			return entry != m_CookedEntries.end() && entry->second.Type == AssetType::Texture2D;
		}
		if (FindBuiltInSpriteAsset(handle)) return true;
		if (!m_RegistryInitialized) return false;
		const AssetSubAsset* child = nullptr;
		const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
		if (!metadata) metadata = m_Registry.GetSubAssetOwner(handle, &child);
		if (!metadata || metadata->IsMissing || !m_Registry.IsCurrentAsset(metadata->Handle)
			|| (child ? child->Type : metadata->Type) != AssetType::Texture2D) return false;
		// LoadTexture and Release cache authoring sprite children by their requested
		// handle. The owner is used only to validate identity and read the artifact.
		return true;
	}

    bool AssetManager::ResolveRigChild(AssetHandle handle,AssetType expected,AssetHandle& owner,std::string& name) const {
        owner=AssetHandle(0);name.clear();
        if(!uint64_t(handle))return false;
        if(IsCookedPackageMounted()){
            std::vector<uint8_t> bytes;AssetType type;
            if(!ReadAssetBytes(handle,bytes,&type) || type!=expected || bytes.size()<13 || bytes.size()>4108
                || std::memcmp(bytes.data(),"TCR1",4)!=0)return false;
            uint64_t id=0;for(int j=0;j<8;++j)id|=uint64_t(bytes[4+j])<<(j*8);
            owner=AssetHandle(id);name.assign(reinterpret_cast<const char*>(bytes.data()+12),bytes.size()-12);
            return id!=0;
        }
        const AssetSubAsset* child=nullptr;
        auto metadata=m_Registry.GetSubAssetOwner(handle,&child);
        if(!metadata || !child || metadata->Type!=AssetType::Mesh || child->Type!=expected)return false;
        owner=metadata->Handle;name=child->Name;return true;
    }

	TextureLoadState AssetManager::GetTextureLoadState(AssetHandle handle) const
	{
		AssetHandle resolved;
		if (!ResolveTextureLoadHandle(handle, resolved)) return TextureLoadState::Invalid;
		const auto cached = m_TextureCache.find(resolved);
		if (cached != m_TextureCache.end())
			return cached->second && cached->second != m_MissingTexture && cached->second->IsLoaded()
				? TextureLoadState::Ready : TextureLoadState::Failed;
		std::lock_guard lock(m_TextureStreamingMutex);
		if (m_TextureFailures.contains(resolved)) return TextureLoadState::Failed;
		if (m_TextureBacklogSet.contains(resolved) || m_TexturePending.contains(resolved))
			return TextureLoadState::Loading;
		return TextureLoadState::NotRequested;
	}

	TextureLoadState AssetManager::RequestTextureLoad(AssetHandle handle)
	{
		const auto state = GetTextureLoadState(handle);
		if (state != TextureLoadState::NotRequested) return state;
		AssetHandle resolved;
		if (!ResolveTextureLoadHandle(handle, resolved)) return TextureLoadState::Invalid;
		if (IsCookedPackageMounted()) (void)RequestCookedTexture(resolved, false);
		else
		{
			try { (void)LoadTexture(resolved); }
			catch (const std::exception& exception)
			{
				std::lock_guard lock(m_TextureStreamingMutex);
				m_TextureFailures[resolved] = exception.what();
			}
			catch (...)
			{
				std::lock_guard lock(m_TextureStreamingMutex);
				m_TextureFailures[resolved] = "unknown error while loading texture";
			}
		}
		return GetTextureLoadState(handle);
	}

	std::string AssetManager::GetTextureLoadError(AssetHandle handle) const
	{
		const auto state = GetTextureLoadState(handle);
		if (state == TextureLoadState::Invalid) return "texture handle is missing or is not a Texture2D asset";
		if (state != TextureLoadState::Failed) return {};
		AssetHandle resolved;
		(void)ResolveTextureLoadHandle(handle, resolved);
		std::lock_guard lock(m_TextureStreamingMutex);
		const auto error = m_TextureFailures.find(resolved);
		return error != m_TextureFailures.end() ? error->second : "texture could not be published to the GPU";
	}

	Ref<Texture2D> AssetManager::LoadTexture(AssetHandle handle)
	{
		TC_PROFILE_FUNCTION();
		if (static_cast<uint64_t>(handle) == 0)
			return GetMissingTexture();
		if (!IsCookedPackageMounted())
		{
			if (FindBuiltInSpriteAsset(handle))
			{
				const auto cached = m_TextureCache.find(handle);
				if (cached != m_TextureCache.end() && cached->second
					&& cached->second != m_MissingTexture)
					return cached->second;
				const std::filesystem::path source = GetBuiltInSpriteAssetPath(handle);
				Ref<Texture2D> texture = source.empty() ? Ref<Texture2D>{}
					: Texture2D::Create(source);
				if (!texture || !texture->IsLoaded())
					return CacheMissingTexture(handle,
						"engine Sprite source is missing or invalid");
				m_TextureCache.insert_or_assign(handle, texture);
				return texture;
			}
		}

		AssetType registeredType = AssetType::None;
		AssetHandle sourceHandle = handle;
		if (IsCookedPackageMounted())
		{
			const auto cooked = m_CookedEntries.find(handle);
			if (cooked == m_CookedEntries.end())
				return CacheMissingTexture(handle, "handle is not present in the cooked package");
			registeredType = cooked->second.Type;
		}
		else
		{
			if (!m_RegistryInitialized)
				return CacheMissingTexture(handle, "asset registry is not initialized");
			const AssetSubAsset* child = nullptr;
			const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
			if (!metadata)
				metadata = m_Registry.GetSubAssetOwner(handle, &child);
			if (!metadata || metadata->IsMissing)
				return CacheMissingTexture(handle, "handle is not present in the asset registry");
			// Avoid filesystem canonicalization on every draw of a cached texture.
			// The published registry owns identity; LoadImportedArtifact validates
			// managed paths when the source actually needs to be loaded.
			if (!m_Registry.IsCurrentAsset(metadata->Handle))
				return CacheMissingTexture(handle, "handle no longer owns its registered path");
			registeredType = child ? child->Type : metadata->Type;
			sourceHandle = metadata->Handle;
		}
		if (registeredType != AssetType::Texture2D)
			return CacheMissingTexture(handle, "asset type is not Texture2D");

		const auto cached = m_TextureCache.find(handle);
		if (cached != m_TextureCache.end())
		{
			// A formerly missing handle may become valid after a conflict is fixed or
			// the source is restored. Never let the shared placeholder pin that stale
			// state once the current registry/package identity is valid again.
			if (cached->second && cached->second != m_MissingTexture)
			{
				++m_CacheDiagnostics.TextureCacheHits;
				return cached->second;
			}
			m_TextureCache.erase(cached);
		}
		if (IsCookedPackageMounted())
		{
			// Package I/O and artifact validation are never performed from a draw
			// call. Repeated callers observe the same pending request and keep using
			// the shared placeholder until the frame-start publisher swaps the real
			// texture into m_TextureCache.
			bool waitingOrFailed = false;
			{
				std::lock_guard lock(m_TextureStreamingMutex);
				waitingOrFailed = m_TextureFailures.contains(handle)
					|| m_TexturePending.contains(handle)
					|| m_TextureBacklogSet.contains(handle);
			}
			if (waitingOrFailed)
				return GetMissingTexture();
			(void)RequestCookedTexture(handle, true);
			return GetMissingTexture();
		}

		std::error_code error;
		const std::filesystem::path source = m_Registry.GetFileSystemPath(sourceHandle);
		const uintmax_t size = source.empty() ? 0 : std::filesystem::file_size(source, error);
		if (error || source.empty() || size >
			static_cast<uintmax_t>((std::numeric_limits<int>::max)()))
			return CacheMissingTexture(handle, "encoded texture exceeds the decoder size limit");

		AssetLoadResult imported = LoadImportedArtifact(sourceHandle);
		if (!imported.Succeeded())
			return CacheMissingTexture(handle, imported.Error.c_str());
		const AssetType type = imported.Artifact.Type;
		std::vector<uint8_t> bytes = std::move(imported.Artifact.Bytes);
		if (type != registeredType)
			return CacheMissingTexture(handle, "asset type changed while it was being loaded");

		const std::filesystem::path sourcePath = ResolvePath(sourceHandle);
		Ref<Texture2D> texture = Texture2D::Create(bytes.data(), bytes.size(), sourcePath);
		if (!texture || !texture->IsLoaded())
			return CacheMissingTexture(handle, "encoded image could not be decoded");

		++m_CacheDiagnostics.TextureDecodes;
		m_TextureCache.emplace(handle, texture);
		return texture;
	}

	Ref<Shader> AssetManager::LoadShader(AssetHandle handle)
	{
		if (static_cast<uint64_t>(handle) == 0)
			return nullptr;
		if (const auto cached = m_ShaderCache.find(handle);
			cached != m_ShaderCache.end())
			return cached->second;

		AssetLoadOptions shaderOptions;
		shaderOptions.Backend = RendererAPI::GetAPI() == RendererAPI::API::Vulkan ? "vulkan" : "opengl";
		ShaderLoadResult loaded = LoadTypedArtifact<AssetType::Shader>(handle, std::move(shaderOptions));
		if (!loaded.Succeeded())
		{
			TC_Core_Error("Could not load Shader asset {0}: {1}",
				static_cast<uint64_t>(handle), loaded.Error);
			return nullptr;
		}

		const bool cooked = IsCookedPackageMounted();
		const std::filesystem::path sourcePath = cooked
			? std::filesystem::path{} : ResolvePath(handle);
		const std::string name = sourcePath.empty()
			? "Shader-" + std::to_string(static_cast<uint64_t>(handle))
			: PathToUTF8(sourcePath.stem());
		std::string error;
		std::span<const uint8_t> shaderBytes;
		Ref<Shader> shader;
		const ShaderArtifactTarget target = RendererAPI::GetAPI() == RendererAPI::API::Vulkan
			? ShaderArtifactTarget::Vulkan : ShaderArtifactTarget::OpenGL;
		if (SelectShaderArtifact(loaded.Artifact.Bytes, target, shaderBytes, error))
			shader = Shader::CreateFromArtifact(name, shaderBytes, &error);
		if (!shader && !cooked && !IsShaderArtifact(loaded.Artifact.Bytes)
			&& !sourcePath.empty())
		{
			// Old authoring caches could contain passthrough GLSL. Keep the source
			// path operational while the current importer rebuilds that cache; cooked
			// packages never have a source path and therefore cannot take this branch.
			try
			{
				TC_Core_Warn("Shader asset {0} uses the legacy GLSL fallback",
					static_cast<uint64_t>(handle));
				shader = Shader::Create(sourcePath);
			}
			catch (const std::exception& exception)
			{
				error = exception.what();
			}
		}
		if (!shader)
		{
			TC_Core_Error("Could not publish Shader asset {0}: {1}",
				static_cast<uint64_t>(handle), error.empty()
					? "artifact is invalid for the active renderer" : error);
			return nullptr;
		}
		m_ShaderCache.emplace(handle, shader);
		return shader;
	}

	bool AssetManager::PreloadCookedShaders(std::string& error)
	{
		error.clear();
		if (!IsCookedPackageMounted())
		{
			error = "no cooked package is mounted";
			return false;
		}
		std::vector<AssetHandle> handles;
		for (const auto& [handle, entry] : m_CookedEntries)
			if (entry.Type == AssetType::Shader)
				handles.push_back(handle);
		std::sort(handles.begin(), handles.end(), [](AssetHandle left,
			AssetHandle right)
		{
			return static_cast<uint64_t>(left) < static_cast<uint64_t>(right);
		});
		for (const AssetHandle handle : handles)
		{
			if (!LoadShader(handle))
			{
				error = "could not publish packaged Shader "
					+ std::to_string(static_cast<uint64_t>(handle));
				return false;
			}
		}
		return true;
	}

	bool AssetManager::ResolveSpriteAsset(AssetHandle handle,
		ResolvedSpriteAsset& sprite) const
	{
		sprite = {};
		if (static_cast<uint64_t>(handle) == 0)
			return false;
		if (IsCookedPackageMounted())
		{
			const auto cached = m_SpriteDescriptorCache.find(handle);
			if (cached != m_SpriteDescriptorCache.end())
			{
				sprite = cached->second;
				return true;
			}
			const auto cooked = m_CookedEntries.find(handle);
			if (cooked == m_CookedEntries.end()
				|| cooked->second.Type != AssetType::Texture2D)
				return false;
			// The descriptor shares the same package bytes as the texture. Queue one
			// background request instead of defeating async loading with a second
			// synchronous read from Renderer2D.
			(void)const_cast<AssetManager*>(this)->RequestCookedTexture(handle, true);
			return false;
		}
		if (FindBuiltInSpriteAsset(handle))
		{
			sprite.TextureHandle = handle;
			return true;
		}
		if (!m_RegistryInitialized)
			return false;
		if (const AssetMetadata* direct = m_Registry.GetMetadata(handle))
		{
			if (direct->Type != AssetType::Texture2D || direct->IsMissing)
				return false;
			sprite.TextureHandle = handle;
			sprite.WholeTexturePixelsPerUnit =
				GetWholeTexturePixelsPerUnit(direct->ImportSettings);
			return true;
		}
		const AssetSubAsset* child = nullptr;
		const AssetMetadata* owner = m_Registry.GetSubAssetOwner(handle, &child);
		if (!owner || !child || owner->IsMissing
			|| child->Type != AssetType::Texture2D
			|| child->Sprite.Width == 0 || child->Sprite.Height == 0)
			return false;
		sprite.TextureHandle = owner->Handle;
		sprite.Data = child->Sprite;
		sprite.IsSubAsset = true;
		return true;
	}

	bool AssetManager::LoadMeshColliderAsset(AssetHandle handle, MeshColliderAsset& out, std::string& error)
	{
		error.clear();
		if (static_cast<uint64_t>(handle) == 0)
		{
			error = "MeshColliderAsset handle is zero.";
			return false;
		}
		const auto loaded = LoadTypedArtifact<AssetType::MeshCollider>(handle);
		if (!loaded.Succeeded())
		{
			error = loaded.Error.empty() ? "Failed to load MeshCollider asset." : loaded.Error;
			return false;
		}
		return MeshColliderAsset::Decode(
			std::string_view(reinterpret_cast<const char*>(loaded.Artifact.Bytes.data()), loaded.Artifact.Bytes.size()),
			out, error);
	}

	bool AssetManager::LoadPhysicsAsset(AssetHandle handle, PhysicsAsset& out, std::string& error)
	{
		error.clear();
		if (static_cast<uint64_t>(handle) == 0)
		{
			error = "PhysicsAsset handle is zero.";
			return false;
		}
		const auto loaded = LoadTypedArtifact<AssetType::PhysicsAsset>(handle);
		if (!loaded.Succeeded())
		{
			error = loaded.Error.empty() ? "Failed to load PhysicsAsset." : loaded.Error;
			return false;
		}
		return PhysicsAsset::Decode(
			std::string_view(reinterpret_cast<const char*>(loaded.Artifact.Bytes.data()), loaded.Artifact.Bytes.size()),
			out, error);
	}

	bool AssetManager::LoadSoundGraphAsset(AssetHandle handle, SoundGraphAsset& out, std::string& error)
	{
		error.clear();
		if (static_cast<uint64_t>(handle) == 0)
		{
			error = "SoundGraphAsset handle is zero.";
			return false;
		}
		const auto loaded = LoadTypedArtifact<AssetType::SoundGraph>(handle);
		if (!loaded.Succeeded())
		{
			error = loaded.Error.empty() ? "Failed to load SoundGraph asset." : loaded.Error;
			return false;
		}
		return SoundGraphAsset::Decode(
			std::string_view(reinterpret_cast<const char*>(loaded.Artifact.Bytes.data()), loaded.Artifact.Bytes.size()),
			out, error);
	}

}
