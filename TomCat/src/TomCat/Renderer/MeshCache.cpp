#include "tcpch.h"
#include "TomCat/Renderer/MeshCache.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Scene/Components.h"

namespace TomCat {
    void MeshCache::Resolve(MeshComponent& mesh, bool stream)
    {
        auto& assets = AssetManager::Get();
        const auto revision = assets.GetImportRevision();
        if (m_Revision != revision) {
            std::vector<AssetHandle> changed;
            if (!assets.CollectChangedImportHandlesSince(m_Revision, changed))
                m_Imported.clear();
            else
                for (AssetHandle h : changed) m_Imported.erase(static_cast<uint64_t>(h));
            m_Revision = revision;
        }
        const auto textureRevision = assets.GetTextureCacheRevision();
        if (mesh.MaterialSlots.empty()) {
            if (!mesh.ResolvedMaterials.empty() || !mesh.ResolvedMaterialSlots.empty()) {
                mesh.ResolvedMaterials.clear();
                mesh.ResolvedMaterialSlots.clear();
            }
        } else {
            uint64_t slotMatRev = 0, slotImpRev = 0;
            for (AssetHandle slot : mesh.MaterialSlots) {
                slotMatRev = std::max(slotMatRev, assets.GetAssetMaterialRevision(slot));
                slotImpRev = std::max(slotImpRev, assets.GetAssetImportRevision(slot));
            }
            if (mesh.MaterialOverrideRevision != slotMatRev || mesh.MaterialSlots != mesh.ResolvedMaterialSlots
                || mesh.MaterialRevision != slotImpRev || mesh.MaterialTextureRevision != textureRevision) {
                mesh.MaterialOverrideRevision = slotMatRev;
                mesh.ResolvedMaterials.clear();
                mesh.ResolvedMaterials.reserve(mesh.MaterialSlots.size());
                for (auto slot : mesh.MaterialSlots) mesh.ResolvedMaterials.push_back(m_Materials.Resolve(slot, stream));
                mesh.ResolvedMaterialSlots = mesh.MaterialSlots;
                mesh.MaterialRevision = slotImpRev;
                mesh.MaterialTextureRevision = textureRevision;
            }
        }
        const auto albedo = mesh.UseTexture ? mesh.AlbedoHandle : AssetHandle(0);
        const uint64_t albedoRev = uint64_t(albedo) ? assets.GetAssetTextureRevision(albedo) : 0ULL;
        if (mesh.ResolvedAlbedoHandle != albedo || mesh.AlbedoImportRevision != albedoRev) {
            mesh.AlbedoTexture = uint64_t(albedo) ? (stream ? assets.RenderTexture(albedo) : assets.LoadTexture(albedo)) : nullptr;
            mesh.ResolvedAlbedoHandle = albedo;
            mesh.AlbedoImportRevision = albedoRev;
        }
        const uint64_t meshAssetRev = uint64_t(mesh.MeshHandle) ? assets.GetAssetImportRevision(mesh.MeshHandle) : 0ULL;
        if (!uint64_t(mesh.MeshHandle) && (mesh.Model || (mesh.MeshAsset && mesh.PrimitiveType == 0 && mesh.ResolvedPrimitive == -1))) {
            mesh.ResolvedHandle = mesh.MeshHandle;
            mesh.ResolvedPrimitive = mesh.PrimitiveType;
            mesh.ImportRevision = meshAssetRev;
            return;
        }
        if (mesh.ResolvedHandle == mesh.MeshHandle && mesh.ResolvedPrimitive == mesh.PrimitiveType
            && mesh.ImportRevision == meshAssetRev && (mesh.MeshAsset || mesh.Model || !uint64_t(mesh.MeshHandle))) return;

        mesh.MeshAsset.reset();
        mesh.Model.reset();
        mesh.ResolvedHandle = mesh.MeshHandle;
        mesh.ResolvedPrimitive = mesh.PrimitiveType;
        mesh.ImportRevision = meshAssetRev;
        if (!uint64_t(mesh.MeshHandle)) {
            mesh.MeshAsset = Mesh::GetSharedPrimitive(static_cast<MeshPrimitive>(mesh.PrimitiveType));
            return;
        }
        auto& entry = m_Imported[uint64_t(mesh.MeshHandle)];
        mesh.MeshAsset = entry.Geometry.lock();
        mesh.Model = entry.ImportedModel.lock();
        if (mesh.MeshAsset || mesh.Model) return;
        if (assets.ResolveSharedMeshResource(mesh.MeshHandle, mesh.MeshAsset, mesh.Model, stream)) {
            entry.Geometry = mesh.MeshAsset;
            entry.ImportedModel = mesh.Model;
        }
    }
}
