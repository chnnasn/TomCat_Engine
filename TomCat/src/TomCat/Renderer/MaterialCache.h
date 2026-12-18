#pragma once
#include "TomCat/Asset/Asset.h"
#include "TomCat/Renderer/Shader.h"
#include "TomCat/Renderer/Texture.h"
#include <glm/glm.hpp>
#include <unordered_map>

namespace TomCat {
    enum class RenderMode3D : int { Opaque, AlphaCutout, Transparent };
    enum class ShadingModel3D : int { PBR = 0, Toon = 1, Unlit = 2 };
    struct PBRMaterial3D {
        glm::vec4 BaseColor{1}, UVScaleOffset{1,1,0,0};
        glm::vec3 Emission{0};
        glm::vec3 RimColor{0};
        float Metallic=0, Roughness=.5f, AO=1, AlphaCutoff=.5f, NormalScale=1;
        float RimPower = 3.0f;
        int ToonSteps = 3;
        bool DoubleSided=false;
        bool Additive=false;
        // Terrain packs layer albedo and normal/roughness atlases into the first
        // two auxiliary slots and linear RGBA weights into the remaining slots.
        int TerrainLayers=0;
        RenderMode3D Mode=RenderMode3D::Opaque;
        ShadingModel3D Shading=ShadingModel3D::PBR;
        Ref<Texture2D> Albedo, Normal, MetallicRoughness, Occlusion, Emissive;
        Ref<Texture2DArray> TerrainColorArray, TerrainDetailArray;
        Ref<Shader> CustomShader;
    };
    class MaterialCache {
    public:
        Ref<PBRMaterial3D> Resolve(AssetHandle handle, bool stream = false);
    private:
        uint64_t m_Revision=~uint64_t(0), m_TextureRevision=~uint64_t(0), m_OverrideRevision=~uint64_t(0);
        std::unordered_map<uint64_t,std::weak_ptr<PBRMaterial3D>> m_Materials;
        std::unordered_map<uint64_t,uint64_t> m_MaterialShaderDeps;
        std::unordered_map<uint64_t,std::vector<uint64_t>> m_MaterialTextureDeps;
    };
}
