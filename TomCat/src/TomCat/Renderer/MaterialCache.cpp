#include "tcpch.h"
#include "MaterialCache.h"
#include "TomCat/Asset/AssetManager.h"

namespace TomCat {
    Ref<PBRMaterial3D> MaterialCache::Resolve(AssetHandle handle, bool stream) {
        if (!uint64_t(handle)) return {};
        auto& assets=AssetManager::Get();
        const uint64_t impRev = assets.GetImportRevision();
        const uint64_t texRev = assets.GetTextureCacheRevision();
        const uint64_t ovrRev = assets.GetMaterialOverrideRevision();
        auto clearAll = [&]() {
            m_Materials.clear();
            m_MaterialShaderDeps.clear();
            m_MaterialTextureDeps.clear();
        };
        if (m_TextureRevision != texRev) {
            std::vector<AssetHandle> changedTex;
            if (!assets.CollectChangedTextureHandlesSince(m_TextureRevision, changedTex)) {
                clearAll();
                m_Revision = impRev; m_TextureRevision = texRev; m_OverrideRevision = ovrRev;
            } else {
                for (AssetHandle th : changedTex) {
                    const uint64_t rawTex = static_cast<uint64_t>(th);
                    for (auto it = m_MaterialTextureDeps.begin(); it != m_MaterialTextureDeps.end();) {
                        const auto& deps = it->second;
                        if (std::find(deps.begin(), deps.end(), rawTex) != deps.end()) {
                            const uint64_t matRaw = it->first;
                            m_Materials.erase(matRaw);
                            m_MaterialShaderDeps.erase(matRaw);
                            it = m_MaterialTextureDeps.erase(it);
                        } else {
                            ++it;
                        }
                    }
                }
                m_TextureRevision = texRev;
            }
        }
        if (m_Revision != impRev) {
            std::vector<AssetHandle> changed;
            if (!assets.CollectChangedImportHandlesSince(m_Revision, changed)) {
                clearAll();
            } else {
                for (AssetHandle h : changed) {
                    const uint64_t raw = static_cast<uint64_t>(h);
                    m_Materials.erase(raw);
                    m_MaterialShaderDeps.erase(raw);
                    m_MaterialTextureDeps.erase(raw);
                    for (auto it = m_MaterialShaderDeps.begin(); it != m_MaterialShaderDeps.end();) {
                        if (it->second == raw) {
                            const uint64_t matRaw = it->first;
                            m_Materials.erase(matRaw);
                            m_MaterialTextureDeps.erase(matRaw);
                            it = m_MaterialShaderDeps.erase(it);
                        } else {
                            ++it;
                        }
                    }
                    for (auto it = m_MaterialTextureDeps.begin(); it != m_MaterialTextureDeps.end();) {
                        const auto& deps = it->second;
                        if (std::find(deps.begin(), deps.end(), raw) != deps.end()) {
                            const uint64_t matRaw = it->first;
                            m_Materials.erase(matRaw);
                            m_MaterialShaderDeps.erase(matRaw);
                            it = m_MaterialTextureDeps.erase(it);
                        } else {
                            ++it;
                        }
                    }
                }
            }
            m_Revision = impRev;
        }
        if (m_OverrideRevision != ovrRev) {
            std::vector<AssetHandle> changed;
            if (!assets.CollectChangedMaterialHandlesSince(m_OverrideRevision, changed)) {
                clearAll();
            } else {
                for (AssetHandle h : changed) {
                    const uint64_t raw = static_cast<uint64_t>(h);
                    m_Materials.erase(raw);
                    m_MaterialShaderDeps.erase(raw);
                    m_MaterialTextureDeps.erase(raw);
                }
            }
            m_OverrideRevision = ovrRev;
        }
        auto& entry=m_Materials[uint64_t(handle)];
        if(auto existing=entry.lock()) return existing;
        const auto loaded=assets.GetRuntimeMaterial(handle, stream);
        if(!loaded) return {};
        const uint64_t shaderId = uint64_t(loaded->Shader);
        if(shaderId == BuiltinSprite2DShader) return {};
        auto result=CreateRef<PBRMaterial3D>();
        if (shaderId == BuiltinToon3DShader) result->Shading = ShadingModel3D::Toon;
        else if (shaderId == BuiltinUnlit3DShader) result->Shading = ShadingModel3D::Unlit;
        else if (shaderId != BuiltinPBR3DShader && shaderId != 0) {
            result->CustomShader = assets.LoadShader(loaded->Shader);
            m_MaterialShaderDeps[uint64_t(handle)] = shaderId;
        } else {
            m_MaterialShaderDeps.erase(uint64_t(handle));
        }
        for (const auto& p:loaded->Parameters) {
            if(p.Type==MaterialParameterType::Float4) {
                const glm::vec4 v{p.AsFloat(0),p.AsFloat(1),p.AsFloat(2),p.AsFloat(3)};
                if(p.Name=="BaseColor") result->BaseColor=v;
                else if(p.Name=="UVScaleOffset") result->UVScaleOffset=v;
                else if(p.Name=="Emission") result->Emission=glm::vec3(v);
                else if(p.Name=="RimColor") result->RimColor=glm::vec3(v);
            } else if(p.Type==MaterialParameterType::Float3) {
                const glm::vec3 v{p.AsFloat(0),p.AsFloat(1),p.AsFloat(2)};
                if(p.Name=="Emission") result->Emission=v;
                else if(p.Name=="RimColor") result->RimColor=v;
            } else if(p.Type==MaterialParameterType::Float) {
                if(p.Name=="Metallic") result->Metallic=p.AsFloat();
                else if(p.Name=="Roughness") result->Roughness=p.AsFloat();
                else if(p.Name=="AO") result->AO=p.AsFloat();
                else if(p.Name=="AlphaCutoff") result->AlphaCutoff=p.AsFloat();
                else if(p.Name=="NormalScale") result->NormalScale=p.AsFloat();
                else if(p.Name=="RimPower") result->RimPower=std::max(0.1f, p.AsFloat());
            } else if(p.Type==MaterialParameterType::Int) {
                if(p.Name=="RenderMode") result->Mode=static_cast<RenderMode3D>(std::clamp(p.AsInt(),0,2));
                else if(p.Name=="ShadingModel") result->Shading=static_cast<ShadingModel3D>(std::clamp(p.AsInt(),0,2));
                else if(p.Name=="ToonSteps") result->ToonSteps=std::clamp(p.AsInt(),2,8);
            } else if(p.Type==MaterialParameterType::Bool) {
                if(p.Name=="DoubleSided") result->DoubleSided=p.AsBool();
                else if(p.Name=="Additive") result->Additive=p.AsBool();
            }
        }
        std::vector<uint64_t> texDeps;
        for(const auto& t:loaded->Textures) {
            if(!uint64_t(t.Texture)) continue;
            texDeps.push_back(static_cast<uint64_t>(t.Texture));
            auto texture=stream ? assets.RenderTexture(t.Texture) : assets.LoadTexture(t.Texture);
            if(t.Name=="AlbedoMap") result->Albedo=texture;
            else if(t.Name=="NormalMap") result->Normal=texture;
            else if(t.Name=="MetallicRoughnessMap") result->MetallicRoughness=texture;
            else if(t.Name=="OcclusionMap") result->Occlusion=texture;
            else if(t.Name=="EmissiveMap") result->Emissive=texture;
        }
        if (!texDeps.empty())
            m_MaterialTextureDeps[uint64_t(handle)] = std::move(texDeps);
        else
            m_MaterialTextureDeps.erase(uint64_t(handle));
        entry=result;return result;
    }
}
