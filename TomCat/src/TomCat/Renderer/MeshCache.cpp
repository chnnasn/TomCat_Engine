#include "tcpch.h"
#include "TomCat/Renderer/MeshCache.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Scene/Components.h"

namespace TomCat {
    void MeshCache::Resolve(MeshComponent& mesh)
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
                for (auto slot : mesh.MaterialSlots) mesh.ResolvedMaterials.push_back(m_Materials.Resolve(slot));
                mesh.ResolvedMaterialSlots = mesh.MaterialSlots;
                mesh.MaterialRevision = slotImpRev;
                mesh.MaterialTextureRevision = textureRevision;
            }
        }
        const auto albedo = mesh.UseTexture ? mesh.AlbedoHandle : AssetHandle(0);
        const uint64_t albedoRev = uint64_t(albedo) ? assets.GetAssetTextureRevision(albedo) : 0ULL;
        if (mesh.ResolvedAlbedoHandle != albedo || mesh.AlbedoImportRevision != albedoRev) {
            mesh.AlbedoTexture = uint64_t(albedo) ? assets.LoadTexture(albedo) : nullptr;
            mesh.ResolvedAlbedoHandle = albedo;
            mesh.AlbedoImportRevision = albedoRev;
        }
        const uint64_t meshAssetRev = uint64_t(mesh.MeshHandle) ? assets.GetAssetImportRevision(mesh.MeshHandle) : 0ULL;
        if (mesh.ResolvedHandle == mesh.MeshHandle && mesh.ResolvedPrimitive == mesh.PrimitiveType
            && mesh.ImportRevision == meshAssetRev) return;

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
        auto loaded = assets.LoadMesh(mesh.MeshHandle);
        if (!loaded.Succeeded()) {
            TC_Core_Warn("Mesh load failed: {0}", loaded.Error);
            return;
        }
        if (!loaded.Asset.GetParts().empty()) {
            mesh.Model = Model::FromArtifact(loaded.Asset);
            entry.ImportedModel = mesh.Model;
            return;
        }
        std::vector<Vertex> vertices(loaded.Asset.GetVertexCount());
        std::vector<uint32_t> indices(loaded.Asset.GetIndexCount());
        for (uint32_t i = 0; i < vertices.size(); ++i) {
            MeshArtifactVertex v;
            if (!loaded.Asset.DecodeVertex(i, v)) return;
            vertices[i] = {{v.Position[0], v.Position[1], v.Position[2]},
                {v.Normal[0], v.Normal[1], v.Normal[2]}, {v.TexCoord[0], v.TexCoord[1]},
                {v.Tangent[0], v.Tangent[1], v.Tangent[2], v.Tangent[3]}};
        }
        for (uint32_t i = 0; i < indices.size(); ++i)
            if (!loaded.Asset.DecodeIndex(i, indices[i])) return;
        mesh.MeshAsset = Mesh::Create(vertices, indices);
        mesh.MeshAsset->SetLods(loaded.Asset.GetLods());
        entry.Geometry = mesh.MeshAsset;
    }
}
