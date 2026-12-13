#pragma once
#include "TomCat/Asset/Asset.h"
#include "TomCat/Renderer/Mesh.h"
#include "MaterialCache.h"
#include <unordered_map>

namespace TomCat {
    class Model;
    struct MeshComponent;

    class MeshCache {
    public:
        void Resolve(MeshComponent& component, bool stream = false);
    private:
        MaterialCache m_Materials;
        struct Entry {
            std::weak_ptr<Mesh> Geometry;
            std::weak_ptr<Model> ImportedModel;
        };
        uint64_t m_Revision = ~uint64_t(0);
        std::unordered_map<uint64_t, Entry> m_Imported;
    };
}
