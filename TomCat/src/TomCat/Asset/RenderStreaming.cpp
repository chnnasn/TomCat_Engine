#include "tcpch.h"
#include "AssetManager.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/Mesh.h"

namespace TomCat {
    std::shared_ptr<void> AssetManager::RetainRenderAsset(AssetHandle h)
    {
        if(!uint64_t(h)) return {};
        auto& weak=m_RenderOwners[h];
        if(auto token=weak.lock()) return token;
        auto token=std::make_shared<uint8_t>(0);
        weak=token;
        return token;
    }

    void AssetManager::EnqueueRender(AssetHandle h, AssetType type, AssetHandle source)
    {
        if (!uint64_t(h) || m_StreamFailures.contains(h)) return;
        auto [it, inserted] = m_RenderRequests.try_emplace(h);
        if (!inserted) { ++m_StreamStats.Coalesced; return; }
        auto& req = it->second;
        req.Owned = m_RenderOwners.contains(h) && !m_RenderOwners.at(h).expired();
        req.Type = type;
        req.Source = source;
        req.Revision = GetAssetImportRevision(source);
        req.Device = m_GraphicsDeviceGeneration;
        req.Project = m_ProjectGeneration;
        m_RenderQueue.push_back(h);
        ++m_StreamStats.Requested;
        m_StreamStats.Queued=m_RenderQueue.size();
    }

    void AssetManager::ForgetRender(AssetHandle h)
    {
        if (auto it=m_RenderRequests.find(h);it!=m_RenderRequests.end()) {
            it->second.Cancel->Cancel();
            m_RenderRequests.erase(it);
            std::erase(m_RenderQueue,h);
            std::erase(m_Running,h);
            ++m_StreamStats.Discarded;
        }
        m_StreamFailures.erase(h);
        if (auto it=m_Resident.find(h); it!=m_Resident.end()) {
            m_StreamStats.Bytes -= it->second.Bytes;
            m_Resident.erase(it);
        }
    }

    Ref<Texture2D> AssetManager::RenderTexture(AssetHandle h)
    {
        if (!m_StreamingEnabled || !uint64_t(h)) return LoadTexture(h);
        if (IsCookedPackageMounted()) {
            auto texture=LoadTexture(h);
            if (texture && texture!=m_MissingTexture) {
                auto [it,inserted]=m_Resident.try_emplace(h);
                if (inserted) {
                    it->second.Type=AssetType::Texture2D;
                    it->second.Bytes=uint64_t(texture->GetWidth())*texture->GetHeight()*4;
                    m_StreamStats.Bytes+=it->second.Bytes;
                }
                it->second.Last=m_StreamStats.Frame;
            }
            return texture;
        }
        if (auto it=m_TextureCache.find(h); it!=m_TextureCache.end()) {
            if (auto r=m_Resident.find(h); r!=m_Resident.end()) r->second.Last=m_StreamStats.Frame;
            return it->second;
        }
        const auto* meta=m_Registry.GetMetadata(h);
        if (!meta) meta=m_Registry.GetSubAssetOwner(h);
        if (!meta || meta->IsMissing || meta->Type!=AssetType::Texture2D) return LoadTexture(h);
        EnqueueRender(h,AssetType::Texture2D,meta->Handle);
        return GetMissingTexture();
    }

    // Graphics thread only. Futures are backed by AssetJobSystem, never std::async.
    void AssetManager::PumpRenderStreams(double milliseconds, uint64_t bytes, uint64_t cacheBytes)
    {
        TC_PROFILE_SCOPE("Render asset publish");
        using Clock=std::chrono::steady_clock;
        const auto start=Clock::now();
        auto elapsed=[](auto since){return std::chrono::duration<double,std::milli>(Clock::now()-since).count();};
        m_StreamingEnabled=true;
        auto& s=m_StreamStats;
        ++s.Frame;
        s.CacheBudget=cacheBytes;
        s.Scanned=s.ReclaimedBytes=0;
        const bool pressure=s.Bytes>cacheBytes;
        if (pressure) ++s.PressureFrames;
        if (s.Frame%60==0) m_ColdScanRemaining=m_Resident.size();
        // Use a handle across frames: publishing may rehash the resident table.
        // Under pressure reserve part of this pump for reclamation before new uploads.
        if ((pressure || m_ColdScanRemaining) && !m_Resident.empty()) {
            constexpr size_t Batch=128;
            std::array<std::pair<uint64_t,uint64_t>,Batch> cold;
            size_t count=0;
            const auto limit=std::min(Batch,pressure ? m_Resident.size() : std::min(m_ColdScanRemaining,m_Resident.size()));
            const auto deadline=milliseconds*0.35;
            auto it=m_Resident.find(m_NextResident);
            for (;s.Scanned<limit && elapsed(start)<deadline;++s.Scanned) {
                if (it==m_Resident.end()) it=m_Resident.begin();
                const auto& [h,item]=*it++;
                if (s.Frame-item.Last<(pressure ? 3u : 300u)
                    || (m_RenderOwners.contains(h) && !m_RenderOwners.at(h).expired())
                    || item.Geometry.use_count()>1 || item.Imported.use_count()>1
                    || m_OverriddenMaterials.contains(h)) continue;
                if (auto tex=m_TextureCache.find(h); tex!=m_TextureCache.end() && tex->second.use_count()>1) continue;
                if (auto mat=m_MaterialCache.find(h); mat!=m_MaterialCache.end() && mat->second.use_count()>1) continue;
                cold[count++]={item.Last,uint64_t(h)};
            }
            m_NextResident=it==m_Resident.end() ? AssetHandle(0) : it->first;
            m_ColdScanRemaining-=std::min(m_ColdScanRemaining,size_t(s.Scanned));
            std::sort(cold.begin(),cold.begin()+count);
            for (size_t i=0;i<count && elapsed(start)<milliseconds*0.5;++i) {
                const auto [last,id]=cold[i];
                if (s.Bytes<=cacheBytes && s.Frame-last<300) break;
                AssetHandle h(id);
                m_TextureCache.erase(h);
                m_MaterialCache.erase(h);
                m_SharedMeshCache.erase(id);
                const auto before=s.Bytes;
                ForgetRender(h);
                s.ReclaimedBytes+=before-s.Bytes;
                ++s.Evicted;
            }
        }
        uint64_t used=0;
        auto abandoned=[&](AssetHandle h,const RenderRequest& job){
            return job.Owned && (!m_RenderOwners.contains(h) || m_RenderOwners.at(h).expired());
        };
        auto ready=[](auto& f){return f.valid() && f.wait_for(std::chrono::seconds(0))==std::future_status::ready;};
        for (size_t i=0; i<m_Running.size() && used<bytes && elapsed(start)<milliseconds;) {
            const auto h=m_Running[i];
            auto& job=m_RenderRequests.at(h);
            if (abandoned(h,job)) { ForgetRender(h); continue; }
            if (!ready(job.MeshTask) && !ready(job.MaterialTask) && !ready(job.TextureTask)) { ++i; continue; }
            const auto before=Clock::now();
            Resident item;
            item.Type=job.Type;
            item.Last=s.Frame;
            bool ok=false;
            std::string reason;
            if (job.Device!=m_GraphicsDeviceGeneration || job.Project!=m_ProjectGeneration
                || job.Revision!=GetAssetImportRevision(job.Source)) {
                ++s.Discarded;
            } else {
                try {
                    if (job.MeshTask.valid()) {
                        auto result=job.MeshTask.get();
                        reason=result.Error;
                        if (result.Succeeded()) {
                            ++m_CacheDiagnostics.MeshDecodes;
                            item.Bytes=uint64_t(result.Asset.GetVertexCount())*sizeof(Vertex)
                                +uint64_t(result.Asset.GetIndexCount())*4;
                            ok=BuildSharedMesh(h,result,item.Geometry,item.Imported);
                        }
                    } else if (job.MaterialTask.valid()) {
                        auto result=job.MaterialTask.get();
                        reason=result.Error;
                        if (result.Succeeded()) {
                            item.Bytes=sizeof(MaterialArtifact)+result.Asset.Parameters.size()*sizeof(MaterialParameter)
                                +result.Asset.Textures.size()*sizeof(result.Asset.Textures[0]);
                            m_MaterialCache.try_emplace(h,std::make_shared<MaterialArtifact>(std::move(result.Asset)));
                            ok=true;
                        }
                    } else {
                        auto result=job.TextureTask.get();
                        reason=result.Error;
                        if (result.Succeeded() && result.Artifact.Type==AssetType::Texture2D) {
                            auto& data=result.Artifact.Bytes;
                            auto tex=Texture2D::Create(data.data(),data.size(),ResolvePath(job.Source));
                            if (tex && tex->IsLoaded()) {
                                ++m_CacheDiagnostics.TextureDecodes;
                                item.Bytes=uint64_t(tex->GetWidth())*tex->GetHeight()*4;
                                m_TextureCache.try_emplace(h,tex);
                                ++m_TextureCacheRevision;
                                RecordTextureHandleChangeLocked(h);
                                ok=true;
                            }
                        }
                    }
                } catch (const std::exception& ex) { reason=ex.what(); }
                if (ok) {
                    if (job.Type!=AssetType::Texture2D) {
                        // Wake only linked render proxies; publishing must not reimport assets.
                        ++m_MaterialOverrideRevision;
                        RecordMaterialHandleChangeLocked(h);
                    }
                    ++s.Published;
                    used+=item.Bytes;
                    if(auto it=m_Resident.find(h);it!=m_Resident.end()) s.Bytes-=it->second.Bytes;
                    s.Bytes+=item.Bytes;
                    m_Resident.insert_or_assign(h,std::move(item));
                } else {
                    ++s.Failed;
                    m_StreamFailures.insert(h);
                    TC_Core_Warn("Render stream {} failed: {}",uint64_t(h),reason);
                }
            }
            m_Running.erase(m_Running.begin()+i);
            m_RenderRequests.erase(h);
            const auto duration=elapsed(before);
            s.PeakPublishMs=std::max(s.PeakPublishMs,duration);
            if (duration>milliseconds || used>bytes) ++s.Overruns;
        }
        while (!m_RenderQueue.empty() && m_Running.size()<4 && elapsed(start)<milliseconds) {
            auto h=m_RenderQueue.front();
            m_RenderQueue.pop_front();
            auto& job=m_RenderRequests.at(h);
            try {
                if (abandoned(h,job)) {
                    m_RenderRequests.erase(h);
                    ++s.Discarded;
                    continue;
                }
                if (!TryStartRender(job)) { m_RenderQueue.push_front(h); break; }
                m_Running.push_back(h);
            } catch (const std::exception& ex) {
                ++s.Failed;
                m_RenderRequests.erase(h);
                m_StreamFailures.insert(h);
                TC_Core_Warn("Render request {} failed: {}",uint64_t(h),ex.what());
            }
        }
        if(s.Frame%300==0) std::erase_if(m_RenderOwners,[](const auto& pair){return pair.second.expired();});
        s.Queued=m_RenderQueue.size();
        s.Running=m_Running.size();
    }
}
