#pragma once

#include "TomCat/Renderer/Frustum.h"
#include "TomCat/Renderer/MeshCache.h"
#include "TomCat/Scene/SceneWorld.h"
#include <optional>
#include <unordered_set>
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
        struct Stats {
            uint64_t FullRefreshes = 0;
            uint64_t IncrementalRefreshes = 0;
            uint64_t RefreshedProxies = 0;
            uint64_t BoundsRecomputed = 0;
            uint64_t StaticTreeRebuilds = 0;
            uint64_t DynamicTreeRebuilds = 0;
            uint64_t SubmittedCandidates = 0;
            uint64_t PersistentGpuUploads = 0;
        };
        SceneRenderCache();
        void ResolveGeometry(MeshComponent& mesh) {m_Geometry.Resolve(mesh);}
        void SubmitMeshes(Scene& scene, bool editor, const std::unordered_set<ekit::Entity>* suppressed = nullptr);
        std::optional<MeshRayHit> Raycast(Scene& scene, glm::vec3 origin, glm::vec3 direction, float maxDistance);
        const Stats& GetStats() const { return m_Stats; }
        void ResetStats() { m_Stats = {}; }
        void InvalidateShadowCache() { m_ShadowGlobalDirty = true; }
    private:
        void Refresh(Scene& scene, bool editor);
        void CollectInteriorGpuObjects(glm::vec3 camera);
        bool SyncPersistentGpuScene(Scene& scene);
        void SubmitProxySlot(Scene& scene, size_t slot);
        struct Proxy {
            ekit::Entity Entity = ekit::Entity::Null;
            CachedRenderPose Pose;
            RenderBounds Local, World;
            AssetHandle Handle{0};
            uint64_t Revision = 0;
            int Primitive = -1, Leaf = -1;
            const Mesh* Geometry = nullptr;
            const Model* Imported = nullptr;
            bool Occupied = false, Active = false, Dynamic = false, Skinned = false;
            bool TrackedActiveDynamic = false;
            float Padding=0;
            std::vector<std::shared_ptr<void>> RenderOwners;
            uint64_t TrackedMeshHandle = 0;
            uint64_t TrackedAlbedoHandle = 0;
            std::vector<uint64_t> TrackedMaterialHandles;
        };
        struct Node {
            RenderBounds Bounds;
            int Parent = -1, Left = -1, Right = -1;
            size_t Item = 0;
        };
        struct Tree {
            std::vector<Node> Nodes;
            std::vector<size_t> Items;
            size_t DeadLeaves = 0;
            int Build(std::vector<Proxy>& proxies, size_t first, size_t last, int parent, bool fat);
            void Refit(int leaf, const RenderBounds& bounds);
            void InvalidateLeaf(int leaf);
        };
        void UnlinkProxyAssets(size_t slot);
        void LinkProxyAssets(size_t slot, const MeshComponent& mesh);
        void SetActiveDynamicSlot(size_t slot, bool active);
        void RebuildTree(Tree& tree, bool dynamicTree);

        GpuSceneCache m_GpuScene;
        MeshCache m_Geometry;
        std::vector<Proxy> m_Proxies;
        std::vector<size_t> m_FreeSlots;
        std::vector<size_t> m_EntityToSlot;
        std::vector<size_t> m_ActiveDynamicSlots;
        std::unordered_map<uint64_t, std::unordered_set<size_t>> m_AssetToSlots;
        Tree m_Static, m_Dynamic;
        std::vector<size_t> m_Unbounded, m_Candidates;
        std::vector<int> m_Stack;
        std::vector<RenderBounds> m_ShadowDirtyBounds;
        std::vector<size_t> m_DirtyGpuProxySlots;
        std::vector<uint8_t> m_DirtyGpuProxyMarks;
        std::vector<uint32_t> m_ProxyToGpuSlot;
        std::unordered_map<size_t, std::vector<uint32_t>> m_ModelGpuSlots;
        std::vector<uint32_t> m_GpuSlotToSolidCube;
        std::vector<size_t> m_FallbackProxySlots;
        std::unordered_map<const Mesh*, size_t> m_PersistentGeometryLookup;
        bool m_Initialized = false;
        bool m_LastEditor = false;
        bool m_PersistentGpuActive = false;
        bool m_PersistentGpuFullRebuild = true;
        bool m_ShadowGlobalDirty = true;
        uint64_t m_LastImportRev = ~uint64_t(0);
        uint64_t m_LastTextureRev = ~uint64_t(0);
        uint64_t m_LastMaterialRev = ~uint64_t(0);
        uint64_t m_CacheToken = 0;
        size_t m_ActiveMeshCount = 0;
        Stats m_Stats;
    };
}
