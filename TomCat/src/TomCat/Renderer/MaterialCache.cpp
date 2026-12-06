#include "tcpch.h"
#include "MaterialCache.h"
#include "TomCat/Asset/AssetManager.h"

namespace TomCat {
    Ref<PBRMaterial3D> MaterialCache::Resolve(AssetHandle handle) {
        if (!uint64_t(handle)) return {};
        auto& assets=AssetManager::Get();
        const uint64_t impRev = assets.GetImportRevision();
        const uint64_t texRev = assets.GetTextureCacheRevision();
        const uint64_t ovrRev = assets.GetMaterialOverrideRevision();
        if (m_TextureRevision != texRev) {
            m_Materials.clear();
            m_Revision = impRev; m_TextureRevision = texRev; m_OverrideRevision = ovrRev;
        } else {
            if (m_Revision != impRev) {
                std::vector<AssetHandle> changed;
                if (!assets.CollectChangedImportHandlesSince(m_Revision, changed)) m_Materials.clear();
                else for (AssetHandle h : changed) m_Materials.erase(static_cast<uint64_t>(h));
                m_Revision = impRev;
            }
            if (m_OverrideRevision != ovrRev) {
                std::vector<AssetHandle> changed;
                if (!assets.CollectChangedMaterialHandlesSince(m_OverrideRevision, changed)) m_Materials.clear();
                else for (AssetHandle h : changed) m_Materials.erase(static_cast<uint64_t>(h));
                m_OverrideRevision = ovrRev;
            }
        }
        auto& entry=m_Materials[uint64_t(handle)];
        if(auto existing=entry.lock()) return existing;
        const auto loaded=assets.GetRuntimeMaterial(handle);
        if(!loaded || uint64_t(loaded->Shader)!=BuiltinPBR3DShader) return {};
        auto result=CreateRef<PBRMaterial3D>();
        for (const auto& p:loaded->Parameters) {
            if(p.Type==MaterialParameterType::Float4) {
                const glm::vec4 v{p.AsFloat(0),p.AsFloat(1),p.AsFloat(2),p.AsFloat(3)};
                if(p.Name=="BaseColor") result->BaseColor=v;
                else if(p.Name=="UVScaleOffset") result->UVScaleOffset=v;
                else if(p.Name=="Emission") result->Emission=glm::vec3(v);
            } else if(p.Type==MaterialParameterType::Float) {
                if(p.Name=="Metallic") result->Metallic=p.AsFloat();
                else if(p.Name=="Roughness") result->Roughness=p.AsFloat();
                else if(p.Name=="AO") result->AO=p.AsFloat();
                else if(p.Name=="AlphaCutoff") result->AlphaCutoff=p.AsFloat();
                else if(p.Name=="NormalScale") result->NormalScale=p.AsFloat();
            } else if(p.Name=="RenderMode" && p.Type==MaterialParameterType::Int)
                result->Mode=static_cast<RenderMode3D>(p.AsInt());
            else if(p.Name=="DoubleSided" && p.Type==MaterialParameterType::Bool) result->DoubleSided=p.AsBool();
        }
        for(const auto& t:loaded->Textures) {
            if(!uint64_t(t.Texture)) continue;
            auto texture=assets.LoadTexture(t.Texture);
            if(t.Name=="AlbedoMap") result->Albedo=texture;
            else if(t.Name=="NormalMap") result->Normal=texture;
            else if(t.Name=="MetallicRoughnessMap") result->MetallicRoughness=texture;
            else if(t.Name=="OcclusionMap") result->Occlusion=texture;
            else if(t.Name=="EmissiveMap") result->Emissive=texture;
        }
        entry=result;return result;
    }
}
