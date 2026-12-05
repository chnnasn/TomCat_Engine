#include "tcpch.h"
#include "SceneRenderCache.h"
#include "Entity.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/Model.h"
#include <algorithm>

namespace TomCat {
    namespace {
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
        if (Contains(Nodes[leaf].Bounds, bounds)) return;
        Nodes[leaf].Bounds = Fat(bounds);
        for (int i = Nodes[leaf].Parent; i >= 0; i = Nodes[i].Parent) {
            auto& n = Nodes[i];
            n.Bounds = Join(Nodes[n.Left].Bounds, Nodes[n.Right].Bounds);
        }
    }

    void SceneRenderCache::SubmitMeshes(Scene& scene, bool editor)
    {
        Renderer3D::SetGpuSceneCache(&m_GpuScene);
        auto& registry = scene.GetRegistry();
        auto view = registry.view<ID, Transform, MeshComponent>();
        size_t index = 0;
        bool rebuild = false;
        // Native callers may write component fields directly. Compare authored data before
        // querying either view so an offscreen object can move into view on this same frame.
        for (auto raw : view) {
            if (index == m_Proxies.size()) m_Proxies.emplace_back();
            auto& p = m_Proxies[index++];
            const bool fresh = p.Entity != raw;
            if (fresh) {
                p = {};
                p.Entity = raw;
                rebuild = true;
            }
            auto& mesh = view.get<MeshComponent>(raw);
            const Entity entity(raw, &scene);
            const bool active = mesh.Enabled && (editor ? scene.IsVisibleInEditorScene(entity) : scene.IsActiveInHierarchy(entity));
            if (p.Active != active) rebuild = true;
            p.Active = active;
            if (!active) continue;
            m_Geometry.Resolve(mesh);
            const bool geometryChanged = fresh || p.Handle != mesh.MeshHandle || p.Primitive != mesh.PrimitiveType
                || p.Revision != mesh.ImportRevision || p.Geometry != mesh.MeshAsset.get() || p.Imported != mesh.Model.get();
            if (geometryChanged) {
                p.Handle = mesh.MeshHandle;
                p.Primitive = mesh.PrimitiveType;
                p.Revision = mesh.ImportRevision;
                p.Geometry = mesh.MeshAsset.get();
                p.Imported = mesh.Model.get();
                glm::vec3 lo, hi;
                p.Local = {};
                if (p.Imported ? p.Imported->GetBounds(lo, hi) : (p.Geometry && p.Geometry->GetBounds(lo, hi)))
                    p.Local = {(lo+hi)*.5f, (hi-lo)*.5f, true};
            }
            const bool moved = p.Pose.Update(scene, view.get<ID>(raw).id, view.get<Transform>(raw));
            if (!moved && !geometryChanged) continue;
            const bool wasBounded = p.World.Valid;
            p.World = p.Local.Valid ? RenderBounds::Transform(p.Local.Center-p.Local.Extent,
                p.Local.Center+p.Local.Extent, p.Pose.World) : RenderBounds{};
            if (p.World.Valid) {
                for (int axis = 0; axis < 3; ++axis)
                    if (!std::isfinite(p.World.Center[axis]) || !std::isfinite(p.World.Extent[axis])) p.World.Valid = false;
            }
            if (wasBounded != p.World.Valid || p.Leaf < 0) rebuild = true;
            if (!fresh && moved && !p.Dynamic) { p.Dynamic = true; rebuild = true; }
            if (!rebuild && p.World.Valid) {
                if (p.Dynamic) m_Dynamic.Refit(p.Leaf, p.World);
                else rebuild = true;
            }
        }
        if (index < 100000 && m_GpuScene.Stream) m_GpuScene = {};
        if (m_Proxies.size() != index) { m_Proxies.resize(index); rebuild = true; }
        if (rebuild) {
            m_Static.Items.clear(); m_Dynamic.Items.clear(); m_Unbounded.clear();
            for (size_t i = 0; i < index; ++i) {
                auto& p = m_Proxies[i];
                p.Leaf = -1;
                if (!p.Active) continue;
                if (!p.World.Valid) m_Unbounded.push_back(i);
                else (p.Dynamic ? m_Dynamic : m_Static).Items.push_back(i);
            }
            for (auto* tree : {&m_Static, &m_Dynamic}) {
                tree->Nodes.clear();
                if (!tree->Items.empty()) tree->Build(m_Proxies, 0, tree->Items.size(), -1, tree == &m_Dynamic);
            }
        }
        const Frustum main(Renderer3D::GetViewProjection());
        std::optional<Frustum> shadow;
        if (auto vp = Renderer3D::GetShadowViewProjection()) shadow.emplace(*vp);
        m_Candidates.assign(m_Unbounded.begin(), m_Unbounded.end());
        for (const auto* tree : {&m_Static, &m_Dynamic}) {
            if (tree->Nodes.empty()) continue;
            m_Stack.push_back(0);
            while (!m_Stack.empty()) {
                const auto& n = tree->Nodes[m_Stack.back()];
                m_Stack.pop_back();
                if (!main.Intersects(n.Bounds) && (!shadow || !shadow->Intersects(n.Bounds))) continue;
                if (n.Left < 0) m_Candidates.push_back(n.Item);
                else { m_Stack.push_back(n.Left); m_Stack.push_back(n.Right); }
            }
        }
        std::sort(m_Candidates.begin(), m_Candidates.end());
        for (size_t i : m_Candidates) {
            const auto& p = m_Proxies[i];
            const auto& mesh = registry.get<MeshComponent>(p.Entity);
            Renderer3D::Surface surface;
            surface.Metallic = mesh.Metallic; surface.Roughness = mesh.Roughness;
            surface.AmbientOcclusion = mesh.AmbientOcclusion;
            surface.Emission = glm::vec3(mesh.Emission) * mesh.EmissionIntensity;
            surface.CastShadows = mesh.CastShadows; surface.ReceiveShadows = mesh.ReceiveShadows;
            Renderer3D::SetSurface(surface);
            if (mesh.Model) Renderer3D::DrawModel(mesh.Model, p.Pose.World, static_cast<int>(p.Entity), mesh.Color, mesh.AlbedoTexture);
            else Renderer3D::DrawMesh(mesh.MeshAsset, p.Pose.World, mesh.AlbedoTexture, mesh.Color, mesh.UseTexture, static_cast<int>(p.Entity));
        }
    }
}
