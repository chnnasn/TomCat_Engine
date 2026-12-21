#include "tcpch.h"
#include "SceneRenderCache.h"
#include "EditorMeshPreview.h"
#include "Entity.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Lighting/LightmapBaker.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Scene/CharacterAnimationAdvanced.h"
#include "TerrainRenderState.h"
#include <algorithm>
#include <atomic>
#include <cstring>

namespace TomCat {
    namespace {
        std::atomic<uint64_t> s_NextRenderCacheToken{1};

        RenderBounds Join(const RenderBounds& a, const RenderBounds& b)
        {
            const auto lo = glm::min(a.Center - a.Extent, b.Center - b.Extent);
            const auto hi = glm::max(a.Center + a.Extent, b.Center + b.Extent);
            return {(lo + hi) * .5f, (hi - lo) * .5f, true};
        }
        RenderBounds Fat(RenderBounds bounds)
        {
            bounds.Extent = bounds.Extent * 1.125f + glm::vec3(.0001f);
            return bounds;
        }
        bool Contains(const RenderBounds& outer, const RenderBounds& inner)
        {
            return glm::all(glm::lessThanEqual(glm::abs(outer.Center - inner.Center) + inner.Extent, outer.Extent));
        }
        int PackEntityReceiveAndMaterial(bool receiveShadows, uint32_t matIndex, const PBRMaterial3D* material)
        {
            const uint32_t shadingBits = material ? ((static_cast<uint32_t>(material->Shading) & 3u) << 1) : 0u;
            const uint32_t toonBits = material ? ((static_cast<uint32_t>(glm::clamp(material->ToonSteps, 2, 8)) & 15u) << 3) : (3u << 3);
            return static_cast<int>((matIndex << 8) | (receiveShadows ? 1u : 0u) | shadingBits | toonBits);
        }
        bool MaterialDataEqual(const GpuMaterialData& a, const GpuMaterialData& b)
        {
            return a.UV == b.UV && a.Params == b.Params && a.Stylized == b.Stylized && a.Maps == b.Maps;
        }
        bool RequiresCpuFallback(const Ref<PBRMaterial3D>& material)
        {
            return material && (material->Mode == RenderMode3D::Transparent || material->Additive || material->CustomShader != nullptr);
        }
    }

    SceneRenderCache::SceneRenderCache()
        : m_CacheToken(s_NextRenderCacheToken.fetch_add(1, std::memory_order_relaxed))
    {
    }

    bool CachedRenderPose::Update(Scene& scene, UUID id, const Transform& transform)
    {
        if (scene.HasIndependentRenderTransform(id)) {
            if (Independent && Translation == transform._Translation && Rotation == transform._Rotation
                && Scale == transform._Scale) return false;
            Independent = true;
            Translation = transform._Translation;
            Rotation = transform._Rotation;
            Scale = transform._Scale;
            World = transform.GetTransform();
            return true;
        }
        Independent = false;
        auto world = scene.GetRuntimeRenderTransform(id);
        if (World == world) return false;
        World = world;
        return true;
    }

    int SceneRenderCache::Tree::Build(std::vector<Proxy>& proxies, size_t first, size_t last, int parent, bool fat)
    {
        const int node = static_cast<int>(Nodes.size());
        Nodes.emplace_back();
        Nodes[node].Parent = parent;
        if (last == first + 1) {
            const auto item = Items[first];
            auto& proxy = proxies[item];
            proxy.Leaf = node;
            Nodes[node].Item = item;
            Nodes[node].Bounds = fat ? Fat(proxy.World) : proxy.World;
            return node;
        }
        glm::vec3 lo = proxies[Items[first]].World.Center, hi = lo;
        for (size_t i = first + 1; i < last; ++i) {
            lo = glm::min(lo, proxies[Items[i]].World.Center);
            hi = glm::max(hi, proxies[Items[i]].World.Center);
        }
        const glm::vec3 span = hi - lo;
        const int axis = span.x >= span.y && span.x >= span.z ? 0 : (span.y >= span.z ? 1 : 2);
        const size_t mid = first + (last - first) / 2;
        std::nth_element(Items.begin()+first, Items.begin()+mid, Items.begin()+last, [&](size_t a, size_t b) {
            return proxies[a].World.Center[axis] < proxies[b].World.Center[axis];
        });
        const int left = Build(proxies, first, mid, node, fat);
        const int right = Build(proxies, mid, last, node, fat);
        Nodes[node].Left = left;
        Nodes[node].Right = right;
        Nodes[node].Bounds = Join(Nodes[left].Bounds, Nodes[right].Bounds);
        return node;
    }

    void SceneRenderCache::Tree::Refit(int leaf, const RenderBounds& bounds)
    {
        if (leaf < 0 || static_cast<size_t>(leaf) >= Nodes.size()) return;
        if (Nodes[leaf].Bounds.Valid && Contains(Nodes[leaf].Bounds, bounds)) return;
        Nodes[leaf].Bounds = Fat(bounds);
        for (int i = Nodes[leaf].Parent; i >= 0; i = Nodes[i].Parent) {
            auto& n = Nodes[i];
            const auto& l = Nodes[n.Left].Bounds;
            const auto& r = Nodes[n.Right].Bounds;
            if (l.Valid && r.Valid) n.Bounds = Join(l, r);
            else n.Bounds = l.Valid ? l : r;
        }
    }

    void SceneRenderCache::Tree::InvalidateLeaf(int leaf)
    {
        if (leaf < 0 || static_cast<size_t>(leaf) >= Nodes.size()) return;
        if (Nodes[leaf].Bounds.Valid) {
            Nodes[leaf].Bounds.Valid = false;
            ++DeadLeaves;
        }
    }

    void SceneRenderCache::UnlinkProxyAssets(size_t slot)
    {
        auto& p = m_Proxies[slot];
        auto removeHandle = [&](uint64_t h) {
            if (!h) return;
            if (auto it = m_AssetToSlots.find(h); it != m_AssetToSlots.end()) {
                it->second.erase(slot);
                if (it->second.empty()) m_AssetToSlots.erase(it);
            }
        };
        removeHandle(p.TrackedMeshHandle);
        removeHandle(p.TrackedAlbedoHandle);
        for (uint64_t h : p.TrackedMaterialHandles) removeHandle(h);
        p.TrackedMeshHandle = 0;
        p.TrackedAlbedoHandle = 0;
        p.TrackedMaterialHandles.clear();
        p.RenderOwners.clear();
    }

    void SceneRenderCache::LinkProxyAssets(size_t slot, const MeshComponent& mesh)
    {
        auto& p = m_Proxies[slot];
        const uint64_t meshH = static_cast<uint64_t>(mesh.MeshHandle);
        const uint64_t albedoH = mesh.UseTexture ? static_cast<uint64_t>(mesh.AlbedoHandle) : 0ULL;
        bool sameMats = (mesh.MaterialSlots.size() == p.TrackedMaterialHandles.size());
        if (sameMats) {
            for (size_t i = 0; i < mesh.MaterialSlots.size(); ++i) {
                if (static_cast<uint64_t>(mesh.MaterialSlots[i]) != p.TrackedMaterialHandles[i]) {
                    sameMats = false;
                    break;
                }
            }
        }
        if (meshH == p.TrackedMeshHandle && albedoH == p.TrackedAlbedoHandle && sameMats)
            return;
        UnlinkProxyAssets(slot);
        p.TrackedMeshHandle = meshH;
        p.TrackedAlbedoHandle = albedoH;
        auto retain=[&](uint64_t key) {
            if(!key) return;
            m_AssetToSlots[key].insert(slot);
            p.RenderOwners.push_back(AssetManager::Get().RetainRenderAsset(AssetHandle(key)));
        };
        retain(meshH);
        retain(albedoH);
        p.TrackedMaterialHandles.reserve(mesh.MaterialSlots.size());
        for (AssetHandle mh : mesh.MaterialSlots) {
            const uint64_t rawH = static_cast<uint64_t>(mh);
            p.TrackedMaterialHandles.push_back(rawH);
            retain(rawH);
        }
    }

    void SceneRenderCache::SetActiveDynamicSlot(size_t slot, bool active)
    {
        auto& p = m_Proxies[slot];
        if (p.TrackedActiveDynamic == active) return;
        p.TrackedActiveDynamic = active;
        if (active) {
            m_ActiveDynamicSlots.push_back(slot);
        } else {
            auto it = std::find(m_ActiveDynamicSlots.begin(), m_ActiveDynamicSlots.end(), slot);
            if (it != m_ActiveDynamicSlots.end()) {
                *it = m_ActiveDynamicSlots.back();
                m_ActiveDynamicSlots.pop_back();
            }
        }
    }

    void SceneRenderCache::RebuildTree(Tree& tree, bool dynamicTree)
    {
        tree.Items.clear();
        tree.Nodes.clear();
        tree.DeadLeaves = 0;
        for (size_t i = 0; i < m_Proxies.size(); ++i) {
            auto& p = m_Proxies[i];
            if (!p.Occupied || !p.Active || !p.World.Valid) continue;
            if (p.Dynamic != dynamicTree) continue;
            p.Leaf = -1;
            tree.Items.push_back(i);
        }
        if (!tree.Items.empty())
            tree.Build(m_Proxies, 0, tree.Items.size(), -1, dynamicTree);
        if (dynamicTree) ++m_Stats.DynamicTreeRebuilds;
        else ++m_Stats.StaticTreeRebuilds;
    }

    void SceneRenderCache::Refresh(Scene& scene, bool editor)
    {
        auto& registry = scene.m_Registry;
        bool fullResync = false;
        bool materialsDirty = false;
        std::vector<ekit::Entity> dirtyEntities;
        std::vector<ekit::Entity> destroyedEntities;
        std::unordered_set<ekit::Entity> surfaceChanges;
        scene.ConsumeRender3DDirty(fullResync, materialsDirty, dirtyEntities, destroyedEntities, &surfaceChanges);

        if (!m_Initialized) {
            fullResync = true;
            m_LastEditor = editor;
        } else if (m_LastEditor != editor) {
            // Scene view (editor visibility), Game view and Raycast (hierarchy
            // activity) alternate on one Scene every frame. Only the Active flag
            // depends on the mode, so re-evaluate every proxy incrementally
            // instead of discarding the trees, GPU batches and shadow tiles.
            m_LastEditor = editor;
            if (!fullResync) {
                dirtyEntities.reserve(dirtyEntities.size() + m_Proxies.size());
                for (const auto& proxy : m_Proxies)
                    if (proxy.Occupied) dirtyEntities.push_back(proxy.Entity);
            }
        }

        // Check per-asset revisions via AssetManager change logs.
        auto& assets = AssetManager::Get();
        const uint64_t impRev = assets.GetImportRevision();
        const uint64_t texRev = assets.GetTextureCacheRevision();
        const uint64_t matRev = assets.GetMaterialOverrideRevision();
        if (!fullResync) {
            std::vector<AssetHandle> changedAssets;
            auto enqueueChanged = [&](const std::vector<AssetHandle>& handles) {
                for (AssetHandle h : handles) {
                    if (auto it = m_AssetToSlots.find(static_cast<uint64_t>(h)); it != m_AssetToSlots.end()) {
                        for (size_t slot : it->second)
                            if (slot < m_Proxies.size() && m_Proxies[slot].Occupied) {
                                dirtyEntities.push_back(m_Proxies[slot].Entity);
                                surfaceChanges.insert(m_Proxies[slot].Entity);
                            }
                    }
                }
            };
            if (m_LastImportRev != impRev) {
                if (!assets.CollectChangedImportHandlesSince(m_LastImportRev, changedAssets))
                    fullResync = true;
                else
                    enqueueChanged(changedAssets);
            }
            if (!fullResync && m_LastTextureRev != texRev) {
                if (!assets.CollectChangedTextureHandlesSince(m_LastTextureRev, changedAssets))
                    fullResync = true;
                else {
                    enqueueChanged(changedAssets);
                    // Material assets and imported models reference textures
                    // (normal, metallic-roughness, occlusion, emissive maps) that
                    // m_AssetToSlots does not track. Re-resolve every proxy that
                    // can sample such a texture when a change is not a direct link.
                    const bool indirect = std::any_of(changedAssets.begin(), changedAssets.end(),
                        [&](AssetHandle h) { return !m_AssetToSlots.contains(static_cast<uint64_t>(h)); });
                    if (indirect) {
                        for (const auto& proxy : m_Proxies) {
                            if (!proxy.Occupied || (proxy.TrackedMaterialHandles.empty() && !proxy.Imported))
                                continue;
                            dirtyEntities.push_back(proxy.Entity);
                            surfaceChanges.insert(proxy.Entity);
                        }
                        m_PersistentGpuFullRebuild = true;
                    }
                }
            }
            if (!fullResync && m_LastMaterialRev != matRev) {
                if (!assets.CollectChangedMaterialHandlesSince(m_LastMaterialRev, changedAssets))
                    fullResync = true;
                else
                    enqueueChanged(changedAssets);
            }
        }
        m_LastImportRev = impRev;
        m_LastTextureRev = texRev;
        m_LastMaterialRev = matRev;

        auto markGpuSlotDirty = [&](size_t slot) {
            if (!m_PersistentGpuActive || m_PersistentGpuFullRebuild) return;
            if (slot >= m_DirtyGpuProxyMarks.size()) m_DirtyGpuProxyMarks.resize(slot + 1, 0);
            if (!m_DirtyGpuProxyMarks[slot]) {
                m_DirtyGpuProxyMarks[slot] = 1;
                m_DirtyGpuProxySlots.push_back(slot);
            }
        };

        auto allocateSlot = [&](ekit::Entity raw) -> size_t {
            const uint32_t idx = static_cast<uint32_t>(raw.GetIndex());
            if (idx >= m_EntityToSlot.size()) m_EntityToSlot.resize(static_cast<size_t>(idx) + 1, ~size_t(0));
            size_t slot = m_EntityToSlot[idx];
            if (slot < m_Proxies.size() && m_Proxies[slot].Occupied && m_Proxies[slot].Entity == raw)
                return slot;
            if (!m_FreeSlots.empty()) {
                slot = m_FreeSlots.back();
                m_FreeSlots.pop_back();
                m_Proxies[slot] = {};
            } else {
                slot = m_Proxies.size();
                m_Proxies.emplace_back();
            }
            m_Proxies[slot].Occupied = true;
            m_Proxies[slot].Entity = raw;
            m_EntityToSlot[idx] = slot;
            return slot;
        };

        auto freeSlot = [&](size_t slot) {
            auto& p = m_Proxies[slot];
            if (!p.Occupied) return;
            if (p.World.Valid) m_ShadowDirtyBounds.push_back(p.World);
            else if (p.Active) m_ShadowGlobalDirty = true;
            if (p.Active && !p.Skinned && m_ActiveMeshCount > 0) --m_ActiveMeshCount;
            if (p.Leaf >= 0) (p.Dynamic ? m_Dynamic : m_Static).InvalidateLeaf(p.Leaf);
            SetActiveDynamicSlot(slot, false);
            UnlinkProxyAssets(slot);
            const uint32_t idx = static_cast<uint32_t>(p.Entity.GetIndex());
            if (idx < m_EntityToSlot.size() && m_EntityToSlot[idx] == slot)
                m_EntityToSlot[idx] = ~size_t(0);
            p = {};
            m_FreeSlots.push_back(slot);
            m_PersistentGpuFullRebuild = true;
        };

        if (fullResync) {
            ++m_Stats.FullRefreshes;
            m_Proxies.clear();
            m_FreeSlots.clear();
            m_EntityToSlot.clear();
            m_ActiveDynamicSlots.clear();
            m_AssetToSlots.clear();
            m_Unbounded.clear();
            m_ActiveMeshCount = 0;

            auto seed = [&](ekit::Entity raw, MeshComponent& mesh, bool skinned, float padding) {
                const size_t slot = allocateSlot(raw);
                auto& p = m_Proxies[slot];
                p.Skinned = skinned;
                ++m_Stats.RefreshedProxies;
                const Entity entity(raw, &scene);
                const bool active = mesh.Enabled && (editor ? scene.IsVisibleInEditorScene(entity) : scene.IsActiveInHierarchy(entity));
                p.Active = active;
                LinkProxyAssets(slot, mesh);
                if (!active) return;
                if (!skinned) ++m_ActiveMeshCount;
                m_Geometry.Resolve(mesh, !p.Skinned);
                p.Handle = mesh.MeshHandle;
                p.Primitive = mesh.PrimitiveType;
                p.Padding = padding;
                p.Revision = mesh.ImportRevision;
                p.Geometry = mesh.MeshAsset.get();
                p.Imported = mesh.Model.get();
                glm::vec3 lo, hi;
                p.Local = {};
                if (p.Imported ? p.Imported->GetBounds(lo, hi) : (p.Geometry && p.Geometry->GetBounds(lo, hi)))
                    p.Local = {(lo + hi) * .5f, (hi - lo) * .5f + glm::vec3(padding), true};
                const UUID uuid = registry.get<ID>(raw).id;
                p.Pose.Update(scene, uuid, registry.get<Transform>(raw));
                p.World = p.Local.Valid ? RenderBounds::Transform(p.Local.Center - p.Local.Extent,
                    p.Local.Center + p.Local.Extent, p.Pose.World) : RenderBounds{};
                ++m_Stats.BoundsRecomputed;
                if (p.World.Valid) {
                    for (int axis = 0; axis < 3; ++axis)
                        if (!std::isfinite(p.World.Center[axis]) || !std::isfinite(p.World.Extent[axis])) p.World.Valid = false;
                }
                const bool needsPerFramePose = skinned || !scene.HasIndependentRenderTransform(uuid);
                p.Dynamic = needsPerFramePose;
                SetActiveDynamicSlot(slot, needsPerFramePose);
                if (!p.World.Valid) m_Unbounded.push_back(slot);
            };

            auto meshView = registry.view<ID, Transform, MeshComponent>();
            for (auto raw : meshView) seed(raw, meshView.get<MeshComponent>(raw), false, 0.f);
            auto skinView = registry.view<ID, Transform, SkinnedMeshComponent>();
            for (auto raw : skinView) {
                auto& mesh = skinView.get<SkinnedMeshComponent>(raw);
                seed(raw, mesh, true, std::max(0.f, mesh.BoundsPadding));
            }
            RebuildTree(m_Static, false);
            RebuildTree(m_Dynamic, true);
            m_Initialized = true;
            m_PersistentGpuFullRebuild = true;
            m_ShadowGlobalDirty = true;
            return;
        }

        // Fast clean exit: zero dirty entities, zero destroyed entities, zero dynamic/interpolated proxies.
        if (destroyedEntities.empty() && dirtyEntities.empty() && m_ActiveDynamicSlots.empty() && !materialsDirty)
            return;

        ++m_Stats.IncrementalRefreshes;
        bool dynamicTreeDirty = false;
        bool unboundedDirty = false;

        for (ekit::Entity raw : destroyedEntities) {
            const uint32_t idx = static_cast<uint32_t>(raw.GetIndex());
            if (idx < m_EntityToSlot.size()) {
                const size_t slot = m_EntityToSlot[idx];
                if (slot < m_Proxies.size() && m_Proxies[slot].Occupied && m_Proxies[slot].Entity == raw)
                    freeSlot(slot);
            }
        }

        std::unordered_set<ekit::Entity> seen;
        std::vector<ekit::Entity> toProcess;
        toProcess.reserve(dirtyEntities.size() + m_ActiveDynamicSlots.size());
        seen.reserve(toProcess.capacity());
        auto enqueue = [&](ekit::Entity raw) {
            if (seen.insert(raw).second) toProcess.push_back(raw);
        };
        for (auto raw : dirtyEntities) enqueue(raw);
        for (size_t slot : m_ActiveDynamicSlots)
            if (slot < m_Proxies.size() && m_Proxies[slot].Occupied) enqueue(m_Proxies[slot].Entity);

        for (auto raw : toProcess) {
            const uint32_t idx = static_cast<uint32_t>(raw.GetIndex());
            size_t existingSlot = (idx < m_EntityToSlot.size()) ? m_EntityToSlot[idx] : ~size_t(0);
            if (existingSlot < m_Proxies.size() && (!m_Proxies[existingSlot].Occupied || m_Proxies[existingSlot].Entity != raw))
                existingSlot = ~size_t(0);

            const bool valid = registry.valid(raw) && registry.all_of<ID, Transform>(raw);
            MeshComponent* meshPtr = valid ? registry.try_get<MeshComponent>(raw) : nullptr;
            SkinnedMeshComponent* skinPtr = (valid && !meshPtr) ? registry.try_get<SkinnedMeshComponent>(raw) : nullptr;
            if (!meshPtr && !skinPtr) {
                if (existingSlot != ~size_t(0)) {
                    freeSlot(existingSlot);
                    unboundedDirty = true;
                }
                continue;
            }

            const bool skinned = (skinPtr != nullptr);
            MeshComponent& mesh = skinned ? static_cast<MeshComponent&>(*skinPtr) : *meshPtr;
            const float padding = skinned ? std::max(0.f, skinPtr->BoundsPadding) : 0.f;
            if (existingSlot != ~size_t(0) && m_Proxies[existingSlot].Skinned != skinned) {
                // Run the normal release bookkeeping (active count, tree leaf,
                // shadow bounds, asset links) before the slot is seeded again.
                freeSlot(existingSlot);
                existingSlot = ~size_t(0);
                unboundedDirty = true;
            }
            const bool fresh = (existingSlot == ~size_t(0));
            const size_t slot = fresh ? allocateSlot(raw) : existingSlot;
            auto& p = m_Proxies[slot];
            if (fresh) {
                p.Skinned = skinned;
                p.Active = false;
                p.Dynamic = true;
                p.Leaf = -1;
            }
            ++m_Stats.RefreshedProxies;

            const Entity entity(raw, &scene);
            const bool wasActive = p.Active;
            const bool active = mesh.Enabled && (editor ? scene.IsVisibleInEditorScene(entity) : scene.IsActiveInHierarchy(entity));
            p.Active = active;
            if (!skinned && wasActive != active) {
                if (active) ++m_ActiveMeshCount;
                else if (m_ActiveMeshCount > 0) --m_ActiveMeshCount;
            }
            LinkProxyAssets(slot, mesh);
            if (!active) {
                if (wasActive) {
                    if (p.World.Valid) m_ShadowDirtyBounds.push_back(p.World);
                    else m_ShadowGlobalDirty = true;
                    if (p.Leaf >= 0) {
                        (p.Dynamic ? m_Dynamic : m_Static).InvalidateLeaf(p.Leaf);
                        p.Leaf = -1;
                    }
                    SetActiveDynamicSlot(slot, false);
                    m_PersistentGpuFullRebuild = true;
                }
                continue;
            }

            const UUID uuid = registry.get<ID>(raw).id;
            const bool needsPerFramePose = skinned || !scene.HasIndependentRenderTransform(uuid);
            SetActiveDynamicSlot(slot, needsPerFramePose);

            m_Geometry.Resolve(mesh, !p.Skinned);
            const bool geometryChanged = fresh || padding != p.Padding || p.Handle != mesh.MeshHandle
                || p.Primitive != mesh.PrimitiveType || p.Revision != mesh.ImportRevision
                || p.Geometry != mesh.MeshAsset.get() || p.Imported != mesh.Model.get();
            if (geometryChanged) {
                p.Handle = mesh.MeshHandle;
                p.Primitive = mesh.PrimitiveType;
                p.Padding = padding;
                p.Revision = mesh.ImportRevision;
                p.Geometry = mesh.MeshAsset.get();
                p.Imported = mesh.Model.get();
                glm::vec3 lo, hi;
                p.Local = {};
                if (p.Imported ? p.Imported->GetBounds(lo, hi) : (p.Geometry && p.Geometry->GetBounds(lo, hi)))
                    p.Local = {(lo + hi) * .5f, (hi - lo) * .5f + glm::vec3(padding), true};
            }

            const bool moved = p.Pose.Update(scene, uuid, registry.get<Transform>(raw));
            if (moved || geometryChanged || fresh || !wasActive) {
                const RenderBounds oldWorld = p.World;
                const bool wasBounded = oldWorld.Valid;
                p.World = p.Local.Valid ? RenderBounds::Transform(p.Local.Center - p.Local.Extent,
                    p.Local.Center + p.Local.Extent, p.Pose.World) : RenderBounds{};
                ++m_Stats.BoundsRecomputed;
                if (p.World.Valid) {
                    for (int axis = 0; axis < 3; ++axis)
                        if (!std::isfinite(p.World.Center[axis]) || !std::isfinite(p.World.Extent[axis])) p.World.Valid = false;
                }
                if (oldWorld.Valid) m_ShadowDirtyBounds.push_back(oldWorld);
                if (p.World.Valid) m_ShadowDirtyBounds.push_back(p.World);
                // Bounds-limited tile invalidation cannot describe an unbounded
                // caster, so its old or new shadow may cover any tile.
                if ((wasActive && !oldWorld.Valid) || !p.World.Valid) m_ShadowGlobalDirty = true;

                if (wasBounded != p.World.Valid) unboundedDirty = true;
                if (!p.World.Valid) {
                    if (p.Leaf >= 0) {
                        (p.Dynamic ? m_Dynamic : m_Static).InvalidateLeaf(p.Leaf);
                        p.Leaf = -1;
                    }
                } else if (!p.Dynamic) {
                    // Promote from static to dynamic WITHOUT rebuilding the large static tree!
                    if (p.Leaf >= 0) {
                        m_Static.InvalidateLeaf(p.Leaf);
                        p.Leaf = -1;
                    }
                    p.Dynamic = true;
                    dynamicTreeDirty = true;
                } else if (p.Leaf >= 0) {
                    m_Dynamic.Refit(p.Leaf, p.World);
                } else {
                    dynamicTreeDirty = true;
                }

                if (fresh || wasActive != active || geometryChanged)
                    m_PersistentGpuFullRebuild = true;
                else if (!skinned)
                    markGpuSlotDirty(slot);
            } else if (surfaceChanges.contains(raw)) {
                // Material/shadow-caster flags or color may have changed without moving.
                if (p.World.Valid) m_ShadowDirtyBounds.push_back(p.World);
                else m_ShadowGlobalDirty = true;
                if (!skinned) markGpuSlotDirty(slot);
            }
        }

        if (materialsDirty) {
            m_PersistentGpuFullRebuild = true;
            m_ShadowGlobalDirty = true;
        }
        if (m_Static.DeadLeaves > 256 && m_Static.DeadLeaves * 4 > m_Static.Items.size())
            RebuildTree(m_Static, false);
        if (dynamicTreeDirty || (m_Dynamic.DeadLeaves > 64 && m_Dynamic.DeadLeaves * 4 > m_Dynamic.Items.size()))
            RebuildTree(m_Dynamic, true);
        if (unboundedDirty) {
            m_Unbounded.clear();
            for (size_t i = 0; i < m_Proxies.size(); ++i)
                if (m_Proxies[i].Occupied && m_Proxies[i].Active && !m_Proxies[i].World.Valid)
                    m_Unbounded.push_back(i);
        }
    }

    std::optional<MeshRayHit> SceneRenderCache::Raycast(Scene& scene, glm::vec3 origin, glm::vec3 direction, float maxDistance) {
        const double length=glm::length(glm::dvec3(direction));
        if (!std::isfinite(length) || length==0 || std::isnan(maxDistance) || maxDistance<0
            || !std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) return {};
        const glm::dvec3 ray=glm::dvec3(direction)/length;
        Refresh(scene,false);
        std::optional<MeshRayHit> result;
        double nearest=maxDistance;
        auto testProxy = [&](const Proxy& proxy) {
            const glm::dmat4 world=proxy.Pose.World;
            const double det=glm::determinant(glm::dmat3(world));
            if (!std::isfinite(det) || det==0) return;
            const auto inverse=glm::inverse(world);
            std::span<const SkinWeights> skin;
            std::span<const glm::mat4> palette;
            if(proxy.Skinned && proxy.Imported) {
                const auto& m=scene.m_Registry.get<SkinnedMeshComponent>(proxy.Entity);
                skin=proxy.Imported->GetSkeleton().Skin;
                if(m.Palette) palette=*m.Palette;
            }
            auto testMesh=[&](const Mesh* mesh) {
                glm::dvec3 normal;
                if (!mesh || !mesh->IntersectRay(inverse*glm::dvec4(origin,1),inverse*glm::dvec4(ray,0),nearest,normal,skin,palette)) return;
                normal=glm::normalize(glm::transpose(glm::dmat3(inverse))*normal)*(det<0?-1.:1.);
                result=MeshRayHit{scene.m_Registry.get<ID>(proxy.Entity).id,glm::vec3(glm::dvec3(origin)+nearest*ray),
                    glm::vec3(normal),static_cast<float>(nearest)};
            };
            if (proxy.Imported) {
                for(const auto& part : proxy.Imported->GetSubmeshes()) testMesh(part.Mesh.get());
            } else testMesh(proxy.Geometry);
        };
        auto intersects=[&](const RenderBounds& bounds) {
            if (!bounds.Valid) return false;
            double first=0,last=nearest;
            for(int axis=0;axis<3;++axis) {
                const double lo=double(bounds.Center[axis])-bounds.Extent[axis], hi=double(bounds.Center[axis])+bounds.Extent[axis];
                if(ray[axis]==0) {if(origin[axis]<lo || origin[axis]>hi) return false; continue;}
                const auto a=(lo-origin[axis])/ray[axis], b=(hi-origin[axis])/ray[axis];
                first=std::max(first,std::min(a,b));last=std::min(last,std::max(a,b));
                if(first>last) return false;
            }
            return true;
        };
        for(const auto* tree : {&m_Static,&m_Dynamic}) {
            if(tree->Nodes.empty()) continue;
            const bool expectDynamic = (tree == &m_Dynamic);
            m_Stack.push_back(0);
            while(!m_Stack.empty()) {
                const int nodeIdx = m_Stack.back();
                const auto& n=tree->Nodes[nodeIdx];
                m_Stack.pop_back();
                if(!intersects(n.Bounds)) continue;
                if(n.Left<0) {
                    const auto& p = m_Proxies[n.Item];
                    if (p.Occupied && p.Active && p.Dynamic == expectDynamic && p.Leaf == nodeIdx)
                        testProxy(p);
                }
                else {m_Stack.push_back(n.Left);m_Stack.push_back(n.Right);}
            }
        }
        return result;
    }

    static Renderer3D::Surface MeshSurface(const Scene& scene, const MeshComponent& mesh, const glm::mat4& world) {
        Renderer3D::Surface surface;
        surface.Metallic = mesh.Metallic; surface.Roughness = mesh.Roughness;
        surface.AmbientOcclusion = mesh.AmbientOcclusion;
        surface.Emission = glm::vec3(mesh.Emission) * mesh.EmissionIntensity;
        surface.CastShadows = mesh.CastShadows; surface.ReceiveShadows = mesh.ReceiveShadows;
        if (mesh.ReceiveLightmap && mesh.LightmapTexture && mesh.LightmapIndex >= 0) {
            surface.Lightmap = mesh.LightmapTexture;
            surface.LightmapScaleOffset = mesh.LightmapScaleOffset;
        } else {
            SH9 sh; float shWeight = 0.0f;
            if (LightmapBaker::EvaluateLightProbesAt(scene, glm::vec3(world[3]), sh, shWeight)) {
                surface.ProbeSH = sh.Coeffs;
                surface.ProbeWeight = shWeight;
            }
        }
        return surface;
    }

    static void SubmitGeometry(const Scene& scene, const MeshComponent& mesh, const Ref<Mesh>& geometry,
                               const glm::mat4& world, int entity) {
        auto surface=MeshSurface(scene, mesh, world);
        surface.Material = mesh.SlotMaterial(0);
        Renderer3D::SetSurface(surface);
        const bool useTexture = mesh.UseTexture && (mesh.InstanceMaterials.empty() || !mesh.InstanceMaterials[0]);
        Renderer3D::DrawMesh(geometry, world, mesh.AlbedoTexture, mesh.Color, useTexture, entity);
    }

        static uint64_t HashMorphWeights(const std::vector<float>& weights) {
            uint64_t h = 14695981039346656037ULL;
            for (float w : weights) {
                uint32_t bits = 0;
                std::memcpy(&bits, &w, sizeof(uint32_t));
                h ^= bits;
                h *= 1099511628211ULL;
            }
            return h;
        }

        static bool HasActiveMorphWeights(const MeshComponent& mesh) {
            if (!mesh.Model || mesh.Model->GetMorphTargets().empty() || mesh.MorphWeights.empty())
                return false;
            for (float w : mesh.MorphWeights)
                if (std::abs(w) > 1e-5f) return true;
            return false;
        }

        static void UpdateMorphedSubmeshes(MeshComponent& mesh) {
            if (!mesh.Model || mesh.Model->GetMorphTargets().empty() || mesh.MorphWeights.empty()) {
                mesh.MorphedSubmeshes.clear();
                mesh.AppliedMorphHash = 0;
                mesh.AppliedMorphModel = nullptr;
                mesh.ActiveMorphTargets = 0;
                return;
            }
            const uint64_t wh = HashMorphWeights(mesh.MorphWeights);
            if (mesh.AppliedMorphModel == mesh.Model.get() && mesh.AppliedMorphHash == wh
                && mesh.MorphedSubmeshes.size() == mesh.Model->GetSubmeshes().size())
                return;

            mesh.AppliedMorphModel = mesh.Model.get();
            mesh.AppliedMorphHash = wh;
            const auto& parts = mesh.Model->GetSubmeshes();
            const auto& modelMorphs = mesh.Model->GetMorphTargets();
            if (!HasActiveMorphWeights(mesh)) {
                mesh.MorphedSubmeshes.clear();
                mesh.ActiveMorphTargets = 0;
                return;
            }

            mesh.MorphedSubmeshes.resize(parts.size());
            size_t vertexOffset = 0;
            uint32_t maxActive = 0;
            for (size_t j = 0; j < parts.size(); ++j) {
                const auto& part = parts[j];
                mesh.MorphedSubmeshes[j].reset();
                if (!part.Mesh || !part.Mesh->GetVertices() || part.Mesh->GetVertices()->empty())
                    continue;
                const auto& baseVerts = *part.Mesh->GetVertices();
                const size_t vc = baseVerts.size();

                MorphTargetChunk chunk;
                chunk.BaseVertexCount = static_cast<uint32_t>(vc);
                chunk.Targets.reserve(modelMorphs.size());
                for (const auto& mt : modelMorphs) {
                    MorphTargetDef def;
                    def.Name = mt.Name;
                    def.DefaultWeight = 0.0f;
                    const auto copyVec3Slice = [](const std::vector<std::array<float, 3>>& src,
                                                  size_t offset, size_t count,
                                                  std::vector<glm::vec3>& dst) {
                        size_t start = 0;
                        if (src.size() >= offset + count)
                            start = offset;
                        else if (src.size() != count)
                            return;
                        dst.resize(count);
                        for (size_t k = 0; k < count; ++k) {
                            const auto& a = src[start + k];
                            dst[k] = glm::vec3(a[0], a[1], a[2]);
                        }
                    };
                    copyVec3Slice(mt.PositionDeltas, vertexOffset, vc, def.PositionDeltas);
                    copyVec3Slice(mt.NormalDeltas, vertexOffset, vc, def.NormalDeltas);
                    chunk.Targets.push_back(std::move(def));
                }

                std::vector<Vertex> deformed;
                const MorphEvalReport rep = MorphTargetEvaluator::Evaluate(baseVerts, chunk, mesh.MorphWeights, deformed);
                maxActive = std::max(maxActive, rep.ActiveTargetCount);
                if (!rep.BypassedZeroWeight && !deformed.empty()) {
                    auto deformedMesh = Mesh::Create(deformed, part.Mesh->GetTriangleIndices());
                    if (part.Mesh->HasSkin())
                        deformedMesh->SetSkin(part.Mesh->GetSkin());
                    mesh.MorphedSubmeshes[j] = std::move(deformedMesh);
                }
                vertexOffset += vc;
            }
            mesh.ActiveMorphTargets = maxActive;
        }

        void SceneRenderCache::SubmitProxySlot(Scene& scene, size_t slot)
        {
            const auto& p = m_Proxies[slot];
            if (!p.Occupied || !p.Active || p.Skinned) return;
            auto& registry = scene.m_Registry;
            auto& mesh = registry.get<MeshComponent>(p.Entity);
            if (mesh.Model) {
                UpdateMorphedSubmeshes(mesh);
                auto surface=MeshSurface(scene, mesh, p.Pose.World);
                const auto& parts = mesh.Model->GetSubmeshes();
                for (size_t j = 0; j < parts.size(); ++j) {
                    const auto& part = parts[j];
                    const auto override = mesh.SlotMaterial(j);
                    surface.Material = override ? override : part.Material;
                    Renderer3D::SetSurface(surface);
                    const bool instanced = j < mesh.InstanceMaterials.size() && mesh.InstanceMaterials[j];
                    auto texture = instanced ? nullptr : (mesh.AlbedoTexture ? mesh.AlbedoTexture : (override ? nullptr : part.DiffuseTexture));
                    const Ref<Mesh>& drawMesh = (j < mesh.MorphedSubmeshes.size() && mesh.MorphedSubmeshes[j]) ? mesh.MorphedSubmeshes[j] : part.Mesh;
                    Renderer3D::DrawMesh(drawMesh, p.Pose.World, texture, override ? mesh.Color : mesh.Color * part.DiffuseColor,
                        bool(texture), registry.GetPickingID(p.Entity));
                }
            } else {
                SubmitGeometry(scene, mesh, mesh.MeshAsset, p.Pose.World, registry.GetPickingID(p.Entity));
            }
        }

    bool SceneRenderCache::SyncPersistentGpuScene(Scene& scene)
    {
        uint32_t enterThreshold = 16384, exitThreshold = 12288;
        Renderer3D::GetGpuSceneThreshold(enterThreshold, exitThreshold);

        if (m_GpuScene.Unavailable) {
            m_PersistentGpuActive = false;
            return false;
        }
        if (!m_PersistentGpuActive) {
            if (m_ActiveMeshCount < enterThreshold) return false;
            m_PersistentGpuActive = true;
            m_PersistentGpuFullRebuild = true;
        } else if (m_ActiveMeshCount < exitThreshold) {
            m_PersistentGpuActive = false;
            m_GpuScene.PersistentReady = false;
            m_GpuScene.PersistentBatches.clear();
            m_GpuScene.Objects.clear();
            m_GpuScene.Geometry.clear();
            m_GpuScene.SolidCubes.clear();
            m_GpuScene.FrameUploadCount = 0;
            m_GpuScene.Stream.reset();
            m_ProxyToGpuSlot.clear();
            m_GpuSlotToSolidCube.clear();
            m_FallbackProxySlots.clear();
            return false;
        }

        if (!m_GpuScene.Stream) {
            m_GpuScene.Stream = GpuDrawStream::Create();
            if (!m_GpuScene.Stream) {
                m_GpuScene.Unavailable = true;
                m_PersistentGpuActive = false;
                return false;
            }
            m_PersistentGpuFullRebuild = true;
        }

        auto& registry = scene.m_Registry;
        const uint32_t maxSlots = std::max(1u, Renderer3D::GetAlbedoSlotLimit());

        auto buildGpuObjectForSingleMesh = [&](size_t proxySlot, const Mesh* meshPtr, const Ref<PBRMaterial3D>& material,
            Texture2D* albedoTex, const glm::vec4& color, const MeshComponent& comp,
            int albedoSlot, uint32_t matIndex, GpuObject& outObj) -> bool
        {
            auto geomIt = m_PersistentGeometryLookup.find(meshPtr);
            if (geomIt == m_PersistentGeometryLookup.end()) return false;
            const auto& g = m_GpuScene.Geometry[geomIt->second];
            const auto& p = m_Proxies[proxySlot];
            outObj = {};
            auto& inst = outObj.Instance;
            inst.Model = p.Pose.World;
            inst.Color = material ? color * material->BaseColor : color;
            inst.Params = {comp.Metallic, comp.Roughness, comp.AmbientOcclusion, float(albedoSlot)};
            if (material) { inst.Params.x = material->Metallic; inst.Params.y = material->Roughness; inst.Params.z = material->AO; }
            const bool doubleSided = material && material->DoubleSided;
            inst.Emission = glm::vec4(material ? material->Emission : glm::vec3(comp.Emission) * comp.EmissionIntensity,
                doubleSided ? 1.f : 0.f);
            inst.Entity = {registry.GetPickingID(p.Entity), PackEntityReceiveAndMaterial(comp.ReceiveShadows, matIndex, material.get()), 0, 0};
            RenderBounds bounds = p.World;
            if (!comp.Model && p.Geometry == meshPtr) {
                bounds = p.World;
            } else {
                glm::vec3 lo, hi;
                if (meshPtr->GetBounds(lo, hi))
                    bounds = RenderBounds::Transform(lo, hi, p.Pose.World);
            }
            outObj.Center = glm::vec4(bounds.Center, 0);
            outObj.Extent = glm::vec4(bounds.Extent, 0);
            outObj.First = g.First;
            outObj.Count = g.Count;
            outObj.Draw = {g.BaseVertex, meshPtr->GetLodCount(), comp.CastShadows ? 1u : 0u, bounds.Valid ? 1u : 0u};
            return true;
        };

        m_GpuScene.FrameUploadCount = 0;
        // Try incremental single-slot GPU updates first if topology didn't change.
        if (!m_PersistentGpuFullRebuild && m_GpuScene.PersistentReady && !m_DirtyGpuProxySlots.empty()) {
            auto& stream = *m_GpuScene.Stream;
            for (size_t proxySlot : m_DirtyGpuProxySlots) {
                if (proxySlot < m_DirtyGpuProxyMarks.size()) m_DirtyGpuProxyMarks[proxySlot] = 0;
                if (proxySlot >= m_ProxyToGpuSlot.size() || m_ProxyToGpuSlot[proxySlot] == ~uint32_t(0)) {
                    m_PersistentGpuFullRebuild = true;
                    break;
                }
                const uint32_t gpuSlot = m_ProxyToGpuSlot[proxySlot];
                const auto& p = m_Proxies[proxySlot];
                if (!p.Occupied || !p.Active || p.Skinned || !registry.valid(p.Entity) || !registry.all_of<MeshComponent>(p.Entity)) {
                    m_PersistentGpuFullRebuild = true;
                    break;
                }
                const auto& comp = registry.get<MeshComponent>(p.Entity);
                if (comp.Model || !comp.MeshAsset || !comp.MeshAsset->GetVertexArray()) {
                    m_PersistentGpuFullRebuild = true;
                    break;
                }
                const auto material = comp.SlotMaterial(0);
                if (RequiresCpuFallback(material)) {
                    m_PersistentGpuFullRebuild = true;
                    break;
                }
                const bool cull = material ? !material->DoubleSided : comp.MeshAsset->IsClosedPrimitive();
                const bool mirrored = cull && glm::determinant(glm::mat3(p.Pose.World)) < 0.f;
                // Locate owning batch to verify cull/mirrored/texture/material compatibility.
                GpuPersistentBatch* ownerBatch = nullptr;
                for (auto& b : m_GpuScene.PersistentBatches) {
                    if (gpuSlot >= b.First && gpuSlot < b.First + b.Count) { ownerBatch = &b; break; }
                }
                if (!ownerBatch || ownerBatch->Cull != cull || ownerBatch->Mirrored != mirrored) {
                    m_PersistentGpuFullRebuild = true;
                    break;
                }
                const bool useTex = comp.UseTexture && (comp.InstanceMaterials.empty() || !comp.InstanceMaterials[0]);
                Texture2D* albedoTex = material && material->Albedo ? material->Albedo.get() : (useTex && comp.AlbedoTexture ? comp.AlbedoTexture.get() : nullptr);
                int albedoSlot = -1;
                if (albedoTex) {
                    auto it = std::find(ownerBatch->Textures.begin(), ownerBatch->Textures.begin() + ownerBatch->Slots, albedoTex);
                    if (it == ownerBatch->Textures.begin() + ownerBatch->Slots) { m_PersistentGpuFullRebuild = true; break; }
                    albedoSlot = static_cast<int>(it - ownerBatch->Textures.begin());
                }
                GpuMaterialData matData{};
                if (material) {
                    matData.UV = material->UVScaleOffset;
                    matData.Params = {material->NormalScale, material->AlphaCutoff, float(material->Mode), 0.f};
                    matData.Stylized = {material->RimColor.r, material->RimColor.g, material->RimColor.b, material->RimPower};
                    Texture2D* maps[4] = {material->Normal.get(), material->MetallicRoughness.get(), material->Occlusion.get(), material->Emissive.get()};
                    bool missingTex = false;
                    for (int m = 0; m < 4; ++m) {
                        if (!maps[m]) continue;
                        auto it = std::find(ownerBatch->Textures.begin(), ownerBatch->Textures.begin() + ownerBatch->Slots, maps[m]);
                        if (it == ownerBatch->Textures.begin() + ownerBatch->Slots) { missingTex = true; break; }
                        matData.Maps[m] = static_cast<int>(it - ownerBatch->Textures.begin());
                    }
                    if (missingTex) { m_PersistentGpuFullRebuild = true; break; }
                }
                uint32_t matIdx = ownerBatch->MaterialCount;
                for (uint32_t mi = 0; mi < ownerBatch->MaterialCount; ++mi) {
                    if (MaterialDataEqual(ownerBatch->Materials[mi], matData)) { matIdx = mi; break; }
                }
                if (matIdx == ownerBatch->MaterialCount) {
                    if (ownerBatch->MaterialCount >= MaxGpuBatchMaterials) { m_PersistentGpuFullRebuild = true; break; }
                    ownerBatch->Materials[ownerBatch->MaterialCount++] = matData;
                }
                if (material && material->Mode == RenderMode3D::AlphaCutout)
                    ownerBatch->HasCutout = true;
                GpuObject updated;
                if (!buildGpuObjectForSingleMesh(proxySlot, comp.MeshAsset.get(), material, albedoTex, comp.Color, comp, albedoSlot, matIdx, updated)) {
                    m_PersistentGpuFullRebuild = true;
                    break;
                }
                const bool solidCube = comp.MeshAsset->IsSolidCube() && updated.Draw.w
                    && (!material || material->Mode == RenderMode3D::Opaque);
                if (solidCube != (m_GpuSlotToSolidCube[gpuSlot] != ~uint32_t(0))) {
                    m_PersistentGpuFullRebuild = true;
                    break;
                }
                if (std::memcmp(&m_GpuScene.Objects[gpuSlot], &updated, sizeof(updated)) != 0) {
                    m_GpuScene.Objects[gpuSlot] = updated;
                    if (gpuSlot < m_GpuSlotToSolidCube.size() && m_GpuSlotToSolidCube[gpuSlot] != ~uint32_t(0)) {
                        auto& sc = m_GpuScene.SolidCubes[m_GpuSlotToSolidCube[gpuSlot]];
                        sc.Center = glm::vec3(updated.Center);
                        const glm::vec3 ext(updated.Extent);
                        sc.ExtentSq = updated.Draw.w ? glm::dot(ext, ext) : 0.f;
                        sc.CastShadow = updated.Draw.z;
                    }
                    stream.Update(gpuSlot, std::span<const GpuObject>(&m_GpuScene.Objects[gpuSlot], 1));
                    ++m_Stats.PersistentGpuUploads;
                    ++m_GpuScene.FrameUploadCount;
                }
            }
            for (size_t slot : m_DirtyGpuProxySlots)
                if (slot < m_DirtyGpuProxyMarks.size()) m_DirtyGpuProxyMarks[slot] = 0;
            m_DirtyGpuProxySlots.clear();
        }

        if (!m_PersistentGpuFullRebuild && m_GpuScene.PersistentReady)
            return true;

        // Full persistent GPU scene build (sorted by state & material/texture to maximize indirect batching).
        struct Entry {
            size_t ProxySlot;
            Ref<Mesh> Geometry;
            Ref<PBRMaterial3D> Material;
            Texture2D* AlbedoTex;
            glm::vec4 Color;
            bool Cull, Mirrored, SingleSubmesh;
        };
        std::vector<Entry> entries;
        entries.reserve(m_ActiveMeshCount);
        m_FallbackProxySlots.clear();
        m_ProxyToGpuSlot.assign(m_Proxies.size(), ~uint32_t(0));
        m_ModelGpuSlots.clear();

        for (size_t slot = 0; slot < m_Proxies.size(); ++slot) {
            const auto& p = m_Proxies[slot];
            if (!p.Occupied || !p.Active || p.Skinned) continue;
            const auto& comp = registry.get<MeshComponent>(p.Entity);
            if (comp.Model) {
                if (HasActiveMorphWeights(comp)) { m_FallbackProxySlots.push_back(slot); continue; }
                const auto& parts = comp.Model->GetSubmeshes();
                bool hasTransparent = false;
                for (size_t j = 0; j < parts.size(); ++j) {
                    const auto override = comp.SlotMaterial(j);
                    const auto mat = override ? override : parts[j].Material;
                    if (RequiresCpuFallback(mat)) { hasTransparent = true; break; }
                }
                if (hasTransparent) { m_FallbackProxySlots.push_back(slot); continue; }
                for (size_t j = 0; j < parts.size(); ++j) {
                    const auto& part = parts[j];
                    if (!part.Mesh || !part.Mesh->GetVertexArray()) continue;
                    const auto override = comp.SlotMaterial(j);
                    const auto mat = override ? override : part.Material;
                    const bool instanced = j < comp.InstanceMaterials.size() && comp.InstanceMaterials[j];
                    auto tex = instanced ? nullptr : (comp.AlbedoTexture ? comp.AlbedoTexture : (override ? nullptr : part.DiffuseTexture));
                    Texture2D* albedoTex = mat && mat->Albedo ? mat->Albedo.get() : tex.get();
                    const bool cull = mat ? !mat->DoubleSided : part.Mesh->IsClosedPrimitive();
                    const bool mirrored = cull && glm::determinant(glm::mat3(p.Pose.World)) < 0.f;
                    entries.push_back({slot, part.Mesh, mat, albedoTex, override ? comp.Color : comp.Color * part.DiffuseColor, cull, mirrored, false});
                }
            } else {
                if (!comp.MeshAsset || !comp.MeshAsset->GetVertexArray()) continue;
                const auto mat = comp.SlotMaterial(0);
                if (RequiresCpuFallback(mat)) { m_FallbackProxySlots.push_back(slot); continue; }
                const bool useTex = comp.UseTexture && (comp.InstanceMaterials.empty() || !comp.InstanceMaterials[0]);
                Texture2D* albedoTex = mat && mat->Albedo ? mat->Albedo.get() : (useTex && comp.AlbedoTexture ? comp.AlbedoTexture.get() : nullptr);
                const bool cull = mat ? !mat->DoubleSided : comp.MeshAsset->IsClosedPrimitive();
                const bool mirrored = cull && glm::determinant(glm::mat3(p.Pose.World)) < 0.f;
                entries.push_back({slot, comp.MeshAsset, mat, albedoTex, comp.Color, cull, mirrored, true});
            }
        }

        if (entries.empty()) {
            m_GpuScene.PersistentReady = false;
            m_PersistentGpuActive = false;
            return false;
        }

        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
            return std::tuple{a.Cull, a.Mirrored, reinterpret_cast<uintptr_t>(a.Material.get()), reinterpret_cast<uintptr_t>(a.AlbedoTex)}
                 < std::tuple{b.Cull, b.Mirrored, reinterpret_cast<uintptr_t>(b.Material.get()), reinterpret_cast<uintptr_t>(b.AlbedoTex)};
        });

        std::vector<GpuGeometry> geometry;
        m_PersistentGeometryLookup.clear();
        size_t vertices = 0, indices = 0;
        for (const auto& e : entries) {
            if (!m_PersistentGeometryLookup.emplace(e.Geometry.get(), geometry.size()).second) continue;
            GpuGeometry range{e.Geometry, static_cast<uint32_t>(vertices)};
            range.Revision = e.Geometry->GetGeometryRevision();
            vertices += e.Geometry->GetVertexCount();
            for (unsigned l = 0; l < e.Geometry->GetLodCount(); ++l) {
                range.First[l] = static_cast<uint32_t>(indices);
                range.Count[l] = e.Geometry->GetIndexCount(l);
                indices += range.Count[l];
            }
            geometry.push_back(range);
        }

        auto& stream = *m_GpuScene.Stream;
        if (!stream.Supports(entries.size(), vertices, indices)) {
            m_GpuScene.PersistentReady = false;
            m_PersistentGpuActive = false;
            return false;
        }

        if (geometry.size() != m_GpuScene.Geometry.size() ||
            !std::equal(geometry.begin(), geometry.end(), m_GpuScene.Geometry.begin(), [](const auto& a, const auto& b) {
                const bool sameMesh = !a.Geometry.owner_before(b.Geometry) && !b.Geometry.owner_before(a.Geometry);
                return sameMesh && a.Revision == b.Revision && a.First == b.First && a.Count == b.Count;
            })) {
            stream.Pack(geometry, vertices, indices);
            m_GpuScene.Geometry = std::move(geometry);
        }

        const size_t n = entries.size();
        if (m_GpuScene.Objects.size() != n) {
            stream.Resize(n);
            m_GpuScene.Objects.resize(n);
        }
        m_GpuScene.PersistentBatches.clear();
        m_GpuScene.SolidCubes.clear();
        m_GpuSlotToSolidCube.assign(n, ~uint32_t(0));

        for (uint32_t i = 0; i < n; ++i) {
            const auto& e = entries[i];
            const auto& comp = registry.get<MeshComponent>(m_Proxies[e.ProxySlot].Entity);
            Texture2D* needed[5]{};
            uint32_t neededCount = 0;
            auto pushNeeded = [&](Texture2D* tex) {
                if (!tex) return;
                for (uint32_t k = 0; k < neededCount; ++k) if (needed[k] == tex) return;
                needed[neededCount++] = tex;
            };
            pushNeeded(e.AlbedoTex);
            if (e.Material) {
                pushNeeded(e.Material->Normal.get());
                pushNeeded(e.Material->MetallicRoughness.get());
                pushNeeded(e.Material->Occlusion.get());
                pushNeeded(e.Material->Emissive.get());
            }

            GpuPersistentBatch* batch = m_GpuScene.PersistentBatches.empty() ? nullptr : &m_GpuScene.PersistentBatches.back();
            auto fitsBatch = [&](const GpuPersistentBatch& b) -> bool {
                if (b.Cull != e.Cull || b.Mirrored != e.Mirrored) return false;
                uint32_t extra = 0;
                for (uint32_t k = 0; k < neededCount; ++k) {
                    if (std::find(b.Textures.begin(), b.Textures.begin() + b.Slots, needed[k]) == b.Textures.begin() + b.Slots)
                        ++extra;
                }
                if (b.Slots + extra > maxSlots) return false;
                return b.MaterialCount < MaxGpuBatchMaterials;
            };
            if (!batch || !fitsBatch(*batch)) {
                batch = &m_GpuScene.PersistentBatches.emplace_back();
                batch->First = i;
                batch->Cull = e.Cull;
                batch->MainCull = e.Cull;
                batch->Mirrored = e.Mirrored;
                batch->MaterialCount = 0;
            }
            auto findOrAddTex = [&](Texture2D* tex) -> int {
                if (!tex) return -1;
                auto it = std::find(batch->Textures.begin(), batch->Textures.begin() + batch->Slots, tex);
                if (it != batch->Textures.begin() + batch->Slots) return static_cast<int>(it - batch->Textures.begin());
                const int slot = static_cast<int>(batch->Slots);
                batch->Textures[batch->Slots++] = tex;
                return slot;
            };
            const int albedoSlot = findOrAddTex(e.AlbedoTex);
            GpuMaterialData matData{};
            if (e.Material) {
                matData.UV = e.Material->UVScaleOffset;
                matData.Params = {e.Material->NormalScale, e.Material->AlphaCutoff, float(e.Material->Mode), 0.f};
                matData.Stylized = {e.Material->RimColor.r, e.Material->RimColor.g, e.Material->RimColor.b, e.Material->RimPower};
                matData.Maps = {
                    findOrAddTex(e.Material->Normal.get()),
                    findOrAddTex(e.Material->MetallicRoughness.get()),
                    findOrAddTex(e.Material->Occlusion.get()),
                    findOrAddTex(e.Material->Emissive.get())
                };
            }
            uint32_t matIdx = batch->MaterialCount;
            for (uint32_t mi = 0; mi < batch->MaterialCount; ++mi) {
                if (MaterialDataEqual(batch->Materials[mi], matData)) { matIdx = mi; break; }
            }
            if (matIdx == batch->MaterialCount)
                batch->Materials[batch->MaterialCount++] = matData;
            if (e.Material && e.Material->Mode == RenderMode3D::AlphaCutout)
                batch->HasCutout = true;
            ++batch->Count;

            GpuObject obj;
            buildGpuObjectForSingleMesh(e.ProxySlot, e.Geometry.get(), e.Material, e.AlbedoTex, e.Color, comp, albedoSlot, matIdx, obj);
            m_GpuScene.Objects[i] = obj;
            if (e.SingleSubmesh) m_ProxyToGpuSlot[e.ProxySlot] = i;
            else m_ModelGpuSlots[e.ProxySlot].push_back(i);
            if (e.Geometry->IsSolidCube() && obj.Draw.w && (!e.Material || e.Material->Mode == RenderMode3D::Opaque)) {
                glm::vec3 lo, hi;
                const float half = e.Geometry->GetBounds(lo, hi) ? (hi.x - lo.x) * 0.5f : 0.5f;
                const glm::vec3 ext(obj.Extent);
                m_GpuSlotToSolidCube[i] = static_cast<uint32_t>(m_GpuScene.SolidCubes.size());
                m_GpuScene.SolidCubes.push_back({glm::vec3(obj.Center), glm::dot(ext, ext), i, half, obj.Draw.z});
            }
        }

        stream.Update(0, std::span<const GpuObject>(m_GpuScene.Objects));
        m_Stats.PersistentGpuUploads += n;
        m_GpuScene.FrameUploadCount = static_cast<uint32_t>(n);
        for (size_t slot : m_DirtyGpuProxySlots)
            if (slot < m_DirtyGpuProxyMarks.size()) m_DirtyGpuProxyMarks[slot] = 0;
        m_DirtyGpuProxySlots.clear();
        m_PersistentGpuFullRebuild = false;
        m_GpuScene.PersistentReady = true;
        return true;
    }

    void SceneRenderCache::CollectInteriorGpuObjects(glm::vec3 camera)
    {
        auto& interior = m_GpuScene.InteriorObjects;
        interior.clear();
        auto inspect = [&](uint32_t gpuSlot) {
            const auto& obj = m_GpuScene.Objects[gpuSlot];
            if (!obj.Draw.w || glm::all(glm::lessThanEqual(glm::abs(camera - glm::vec3(obj.Center)), glm::vec3(obj.Extent))))
                interior.push_back(gpuSlot);
        };
        auto visit = [&](size_t slot) {
            if (slot >= m_ProxyToGpuSlot.size()) return;
            if (m_ProxyToGpuSlot[slot] != ~uint32_t(0)) inspect(m_ProxyToGpuSlot[slot]);
            else if (auto it = m_ModelGpuSlots.find(slot); it != m_ModelGpuSlots.end())
                for (uint32_t gpuSlot : it->second) inspect(gpuSlot);
        };
        for (size_t slot : m_Unbounded) {
            const auto& p = m_Proxies[slot];
            if (p.Occupied && p.Active && !p.World.Valid) visit(slot);
        }
        for (const auto* tree : {&m_Static, &m_Dynamic}) {
            if (tree->Nodes.empty()) continue;
            const bool expectDynamic = tree == &m_Dynamic;
            m_Stack.push_back(0);
            while (!m_Stack.empty()) {
                const int nodeIdx = m_Stack.back();
                const auto& node = tree->Nodes[nodeIdx];
                m_Stack.pop_back();
                if (!node.Bounds.Valid || glm::any(glm::greaterThan(glm::abs(camera - node.Bounds.Center), node.Bounds.Extent))) continue;
                if (node.Left < 0) {
                    const auto& p = m_Proxies[node.Item];
                    if (p.Occupied && p.Active && p.Dynamic == expectDynamic && p.Leaf == nodeIdx)
                        visit(node.Item);
                } else {
                    m_Stack.push_back(node.Left);
                    m_Stack.push_back(node.Right);
                }
            }
        }
        std::sort(interior.begin(), interior.end());
        interior.erase(std::unique(interior.begin(), interior.end()), interior.end());
    }

    void SceneRenderCache::SubmitMeshes(Scene& scene, bool editor, const std::unordered_set<ekit::Entity>* suppressed) {
        Refresh(scene, editor);
        auto preview=editor ? EditorMeshPreview::current : nullptr;
        if(preview && (preview->owner!=&scene || !scene.m_Registry.valid(scene.m_Registry.FindPickingEntity(preview->entity))))
            preview=nullptr;
        const bool terrainPreview=preview && scene.m_Registry.all_of<Terrain>(scene.m_Registry.FindPickingEntity(preview->entity));
        const bool editing=preview && !preview->fallbackOnly;
        Renderer3D::SetGpuSceneCache(&m_GpuScene);
        Renderer3D::SetShadowCacheScope(m_CacheToken, editor, m_ShadowGlobalDirty || editing, m_ShadowDirtyBounds);
        m_ShadowDirtyBounds.clear();
        m_ShadowGlobalDirty = editing;
        auto& assets=AssetManager::Get();
        for(auto raw:scene.m_Registry.view<Terrain,ID,Transform>()) {
            Entity entity(raw,&scene);
            auto& t=scene.m_Registry.get<Terrain>(raw);
            if(!t.Enabled || !uint64_t(t.Data) ||
               !(editor?scene.IsVisibleInEditorScene(entity):scene.IsActiveInHierarchy(entity))) {
                t.MeshLease.reset(); t.TextureLease.reset();
                t.RenderState.reset();
                continue;
            }
            if(t.LeasedData!=t.Data || !t.MeshLease) {
                t.MeshLease=assets.RetainRenderAsset(t.Data);
                t.LeasedData=t.Data;
            }
            if(t.LeasedTexture!=t.Albedo || (!t.TextureLease && uint64_t(t.Albedo))) {
                t.TextureLease=assets.RetainRenderAsset(t.Albedo);
                t.LeasedTexture=t.Albedo;
            }
            Ref<Mesh> geometry;
            Ref<Model> unused;
            const bool selected=preview && preview->entity==uint32_t(scene.m_Registry.GetPickingID(raw));
            if(!selected || preview->fallbackOnly)
                assets.ResolveSharedMeshResource(t.Data,geometry,unused,true);
            if(selected && !geometry) geometry=preview->mesh;
            auto color=uint64_t(t.Albedo)?assets.RenderTexture(t.Albedo):nullptr;
            if(selected && preview->albedo && (!preview->fallbackOnly || !color)) color=preview->albedo;
            if(!geometry) continue;
            Renderer3D::Surface surface;
            surface.CastShadows=t.CastShadows;
            surface.ReceiveShadows=t.ReceiveShadows;
            surface.Roughness=.95f;
            if (t.ReceiveLightmap && t.LightmapTexture && t.LightmapIndex >= 0) {
                surface.Lightmap = t.LightmapTexture;
                surface.LightmapScaleOffset = t.LightmapScaleOffset;
            }
            const auto world = scene.GetRuntimeRenderTransform(entity.GetUUID());
            if (!selected && (t.DynamicLOD || uint64_t(t.LayerColors))) {
                if (!t.RenderState || t.RenderState->Source != geometry || t.RenderState->SourceHandle != t.Data || t.RenderState.use_count() > 1) {
                    t.RenderState = std::make_shared<TerrainRenderState>();
                    t.RenderState->Source = geometry;
                    t.RenderState->SourceHandle = t.Data;
                }
                surface.Material = t.RenderState->ResolveLayers(t);
                Renderer3D::SetSurface(surface);
                if (t.DynamicLOD && t.RenderState->Submit(world,editor,scene.GetViewportHeight(),color,scene.m_Registry.GetPickingID(raw),t.PixelError)) continue;
            } else if (!selected) t.RenderState.reset();
            Renderer3D::SetSurface(surface);
            Renderer3D::DrawMesh(geometry,world,
                color,glm::vec4(1),bool(color),scene.m_Registry.GetPickingID(raw));
        }
        const MeshComponent* target=nullptr;
        if(preview && !terrainPreview && preview->mesh)
            target=scene.m_Registry.try_get<MeshComponent>(scene.m_Registry.FindPickingEntity(preview->entity));
        if(!target) preview=nullptr;

        if (preview) {
            SubmitGeometry(scene, *target, preview->mesh, preview->world, int(preview->entity));
        } else if ((!suppressed || suppressed->empty()) && SyncPersistentGpuScene(scene)) {
            CollectInteriorGpuObjects(Renderer3D::GetCameraPosition());
            if (Renderer3D::SubmitPersistentGpuScene(m_GpuScene)) {
                for (size_t slot : m_FallbackProxySlots)
                    SubmitProxySlot(scene, slot);
                return;
            }
        }

        const Frustum main(Renderer3D::GetViewProjection());
        std::vector<Frustum> shadows;
        for (const auto& vp : Renderer3D::GetActiveShadowViewProjections()) shadows.emplace_back(vp);
        m_Candidates.assign(m_Unbounded.begin(), m_Unbounded.end());
        for (const auto* tree : {&m_Static, &m_Dynamic}) {
            if (tree->Nodes.empty()) continue;
            const bool expectDynamic = (tree == &m_Dynamic);
            m_Stack.push_back(0);
            while (!m_Stack.empty()) {
                const int nodeIdx = m_Stack.back();
                const auto& n = tree->Nodes[nodeIdx];
                m_Stack.pop_back();
                if (!n.Bounds.Valid) continue;
                if (!main.Intersects(n.Bounds) && std::none_of(shadows.begin(), shadows.end(), [&](const Frustum& f){return f.Intersects(n.Bounds);})) continue;
                if (n.Left < 0) {
                    const auto& p = m_Proxies[n.Item];
                    if (p.Occupied && p.Active && p.Dynamic == expectDynamic && p.Leaf == nodeIdx)
                        m_Candidates.push_back(n.Item);
                }
                else { m_Stack.push_back(n.Left); m_Stack.push_back(n.Right); }
            }
        }
        std::sort(m_Candidates.begin(), m_Candidates.end());
        m_Stats.SubmittedCandidates += m_Candidates.size();
        for (size_t i : m_Candidates)
            if ((!preview || uint32_t(scene.m_Registry.GetPickingID(m_Proxies[i].Entity))!=preview->entity)
                && (!suppressed || suppressed->find(m_Proxies[i].Entity) == suppressed->end()))
                SubmitProxySlot(scene, i);
    }
}
