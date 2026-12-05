#pragma once

#include "TomCat/Renderer/Frustum.h"
#include "TomCat/Renderer/MeshCache.h"
#include "entt.hpp"
#include <optional>
#include "TomCat/Renderer/GpuScene.h"

namespace TomCat {
    class Scene;
    struct Transform;

    struct MeshRayHit {
        UUID EntityID{0};
        glm::vec3 Point{}, Normal{};
        float Distance=0;
    };

    struct CachedRenderPose {
        glm::vec3 Translation{}, Rotation{}, Scale{};
        glm::mat4 World{1};
        bool Independent = false;
        bool Update(Scene& scene, UUID id, const Transform& transform);
    };

    class SceneRenderCache {
    public:
        void ResolveGeometry(MeshComponent& mesh) {m_Geometry.Resolve(mesh);}
        void SubmitMeshes(Scene& scene, bool editor);
        std::optional<MeshRayHit> Raycast(Scene& scene, glm::vec3 origin, glm::vec3 direction, float maxDistance);
    private:
        void Refresh(Scene& scene, bool editor);
        struct Proxy {
            entt::entity Entity = entt::null;
            CachedRenderPose Pose;
            RenderBounds Local, World;
            AssetHandle Handle{0};
            uint64_t Revision = 0;
            int Primitive = -1, Leaf = -1;
            const Mesh* Geometry = nullptr;
            const Model* Imported = nullptr;
            bool Active = false, Dynamic = false, Skinned = false;
            float Padding=0;
        };
        struct Node {
            RenderBounds Bounds;
            int Parent = -1, Left = -1, Right = -1;
            size_t Item = 0;
        };
        struct Tree {
            std::vector<Node> Nodes;
            std::vector<size_t> Items;
            int Build(std::vector<Proxy>& proxies, size_t first, size_t last, int parent, bool fat);
            void Refit(int leaf, const RenderBounds& bounds);
        };

        GpuSceneCache m_GpuScene;
        MeshCache m_Geometry;
        std::vector<Proxy> m_Proxies;
        Tree m_Static, m_Dynamic;
        std::vector<size_t> m_Unbounded, m_Candidates;
        std::vector<int> m_Stack;
    };
}
