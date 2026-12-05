#pragma once
#include "TomCat/Asset/Asset.h"
#include "TomCat/Renderer/Texture.h"
#include <glm/glm.hpp>
#include <unordered_map>

namespace TomCat {
    enum class RenderMode3D : int { Opaque, AlphaCutout, Transparent };
    struct PBRMaterial3D {
        glm::vec4 BaseColor{1}, UVScaleOffset{1,1,0,0};
        glm::vec3 Emission{0};
        float Metallic=0, Roughness=.5f, AO=1, AlphaCutoff=.5f, NormalScale=1;
        bool DoubleSided=false;
        RenderMode3D Mode=RenderMode3D::Opaque;
        Ref<Texture2D> Albedo, Normal, MetallicRoughness, Occlusion, Emissive;
    };
    class MaterialCache {
    public:
        Ref<PBRMaterial3D> Resolve(AssetHandle handle);
    private:
        uint64_t m_Revision=~uint64_t(0), m_TextureRevision=~uint64_t(0), m_OverrideRevision=~uint64_t(0);
        std::unordered_map<uint64_t,std::weak_ptr<PBRMaterial3D>> m_Materials;
    };
}
