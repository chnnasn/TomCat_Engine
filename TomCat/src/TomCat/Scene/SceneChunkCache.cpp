#include "tcpch.h"
#include "SceneChunkCache.h"
#include "SceneRenderCache.h"
#include "Advanced2D.h"
#include "Entity.h"
#include "TomCat/Asset/AssetManager.h"
#include <map>

namespace TomCat {
    namespace {
        struct Footprint {
            glm::mat4 Quad{1};
            RenderBounds Box;
            bool Active = false;
            void Set(const glm::mat4& quad) {
                Quad = quad;
                Box = RenderBounds::Transform({-.5f,-.5f,0}, {.5f,.5f,0}, quad);
                for (int i = 0; i < 3; ++i)
                    if (!std::isfinite(Box.Center[i]) || !std::isfinite(Box.Extent[i])) Box.Valid = false;
            }
        };
        struct Bucket {
            std::vector<size_t> Items;
            RenderBounds Box;
        };
        class ChunkGrid {
        public:
            template<class Items>
            void Rebuild(const Items& items) {
                m_Buckets.clear();
                m_Unbounded.clear();
                for (size_t i = 0; i < items.size(); ++i) {
                    const auto& item = items[i];
                    if (!item.Active) continue;
                    const auto& box = item.Box;
                    if (!box.Valid) { m_Unbounded.push_back(i); continue; }
                    // The union captures oversized, rotated and off-centre sprites spanning multiple cells.
                    auto& bucket = m_Buckets[{std::floor(box.Center.x/16), std::floor(box.Center.y/16)}];
                    if (bucket.Items.empty()) bucket.Box = box;
                    else {
                        const auto lo = glm::min(box.Center-box.Extent, bucket.Box.Center-bucket.Box.Extent);
                        const auto hi = glm::max(box.Center+box.Extent, bucket.Box.Center+bucket.Box.Extent);
                        bucket.Box = {(lo+hi)*.5f, (hi-lo)*.5f, true};
                    }
                    bucket.Items.push_back(i);
                }
            }
            template<class Items, class Accept>
            void Query(const glm::mat4& vp, const Items& items, Accept accept) const {
                const Frustum frustum(vp);
                for (const auto& [key, bucket] : m_Buckets) {
                    if (!frustum.Intersects(bucket.Box)) continue;
                    for (size_t i : bucket.Items)
                        if (Renderer2D::IsQuadVisible(items[i].Quad, vp)) accept(i);
                }
                for (size_t i : m_Unbounded) accept(i);
            }
        private:
            std::map<std::pair<float,float>, Bucket> m_Buckets;
            std::vector<size_t> m_Unbounded;
        };
        struct SpriteEntry : Footprint {
            ekit::Entity Entity = ekit::Entity::Null;
            UUID Handle{0};
            CachedRenderPose Pose;
        };
        struct TileEntry : Footprint {
            glm::ivec2 Coordinate{};
            UUID Handle{0};
            int Rotation = 0;
            bool FlipX = false, FlipY = false;
            glm::mat4 Local{1};
        };
        struct TileIndex {
            ChunkGrid Grid;
            std::vector<TileEntry> Entries;
            glm::vec2 CellSize{}, Gap{};
            int Layout = -1, Swizzle = -1;
            uint64_t GeometryRevision = 0, TextureRevision = 0;
        };
    }

    struct SceneChunkCache::Data {
        std::vector<SpriteEntry> Sprites;
        ChunkGrid SpriteGrid;
        uint64_t GeometryRevision = 0, TextureRevision = 0;
        std::unordered_map<ekit::Entity, TileIndex> Maps;
        std::vector<Sprite> VisibleSprites;
        std::vector<Cell> VisibleCells;
    };
    SceneChunkCache::SceneChunkCache() : m_Data(CreateScope<Data>()) {}
    SceneChunkCache::~SceneChunkCache() = default;

    const std::vector<SceneChunkCache::Sprite>& SceneChunkCache::SelectSprites(Scene& scene, const glm::mat4& vp,
        bool editor, Renderer2D::SceneRenderDiagnostics& stats)
    {
        auto& data = *m_Data;
        const auto& assets = AssetManager::Get();
        const bool reload = data.GeometryRevision != assets.GetImportRevision() || data.TextureRevision != assets.GetTextureCacheRevision();
        data.GeometryRevision = assets.GetImportRevision();
        data.TextureRevision = assets.GetTextureCacheRevision();
        auto& registry = scene.m_Registry;
        auto view = registry.view<Transform, SpriteRenderer>();
        size_t index = 0;
        bool rebuild = reload;
        for (auto raw : view) {
            if (index == data.Sprites.size()) data.Sprites.emplace_back();
            auto& entry = data.Sprites[index++];
            const auto& sprite = view.get<SpriteRenderer>(raw);
            Entity entity(raw, &scene);
            const bool active = sprite.Enabled && (editor ? scene.IsVisibleInEditorScene(entity) : scene.IsActiveInHierarchy(entity));
            bool changed = reload || entry.Entity != raw || entry.Active != active;
            entry.Entity = raw;
            entry.Active = active;
            ++stats.Sprites;
            if (active) {
                const bool moved = entry.Pose.Update(scene, entity.GetUUID(), view.get<Transform>(raw));
                const auto handle = sprite.RuntimeSpriteOverrideActive ? sprite.RuntimeSpriteOverrideHandle : sprite.SpriteHandle;
                changed = changed || moved || handle != entry.Handle;
                entry.Handle = handle;
                if (changed) entry.Set(entry.Pose.World * Renderer2D::GetSpriteLocalTransform(handle));
            } else ++stats.SpritesInactive;
            rebuild |= changed;
        }
        rebuild |= index != data.Sprites.size();
        data.Sprites.resize(index);
        if (rebuild) data.SpriteGrid.Rebuild(data.Sprites);
        data.VisibleSprites.clear();
        data.SpriteGrid.Query(vp, data.Sprites, [&](size_t i) {
            const auto& entry = data.Sprites[i];
            data.VisibleSprites.push_back({entry.Entity, entry.Pose.World});
        });
        stats.SpritesSubmitted = data.VisibleSprites.size();
        stats.SpritesCulled = stats.Sprites - stats.SpritesInactive - stats.SpritesSubmitted;
        return data.VisibleSprites;
    }

    const std::vector<SceneChunkCache::Cell>& SceneChunkCache::SelectTiles(ekit::Entity entity,
        const Tilemap2D& map, const Grid2D* grid, const glm::mat4& localVP, Renderer2D::SceneRenderDiagnostics& stats)
    {
        auto& data = *m_Data;
        auto& cache = data.Maps[entity];
        const auto size = grid ? grid->CellSize : map.CellSize;
        const auto gap = grid ? grid->CellGap : map.CellGap;
        const int layout = grid ? static_cast<int>(grid->Layout) : 0;
        const int swizzle = grid ? static_cast<int>(grid->Swizzle) : 0;
        const auto& assets = AssetManager::Get();
        const bool reload = cache.CellSize != size || cache.Gap != gap || cache.Layout != layout || cache.Swizzle != swizzle
            || cache.GeometryRevision != assets.GetImportRevision() || cache.TextureRevision != assets.GetTextureCacheRevision();
        cache.CellSize = size; cache.Gap = gap; cache.Layout = layout; cache.Swizzle = swizzle;
        cache.GeometryRevision = assets.GetImportRevision();
        cache.TextureRevision = assets.GetTextureCacheRevision();
        bool rebuild = reload || cache.Entries.size() != map.Cells.size();
        cache.Entries.resize(map.Cells.size());
        size_t active = 0;
        for (size_t i = 0; i < map.Cells.size(); ++i) {
            auto& entry = cache.Entries[i];
            const auto& cell = map.Cells[i];
            active += uint64_t(cell.SpriteHandle) != 0;
            if (!reload && entry.Coordinate == cell.Coordinate && entry.Handle == cell.SpriteHandle
                && entry.Rotation == cell.RotationQuarterTurns && entry.FlipX == cell.FlipX && entry.FlipY == cell.FlipY) continue;
            rebuild = true;
            entry.Coordinate = cell.Coordinate;
            entry.Handle = cell.SpriteHandle;
            entry.Rotation = cell.RotationQuarterTurns;
            entry.FlipX = cell.FlipX;
            entry.FlipY = cell.FlipY;
            entry.Active = uint64_t(cell.SpriteHandle) != 0;
            if (entry.Active) {
                entry.Local = Tilemap2DRuntime::GetCellTransform(map, cell, grid);
                entry.Set(entry.Local * Renderer2D::GetSpriteLocalTransform(entry.Handle));
            }
        }
        if (rebuild) cache.Grid.Rebuild(cache.Entries);
        data.VisibleCells.clear();
        cache.Grid.Query(localVP, cache.Entries, [&](size_t i) {
            data.VisibleCells.push_back({i,cache.Entries[i].Local});
        });
        // Stable order is observable for duplicate coordinates and equal renderer sort keys.
        std::sort(data.VisibleCells.begin(), data.VisibleCells.end(), [](const Cell& a, const Cell& b) { return a.Index < b.Index; });
        stats.TileCells += active;
        stats.TilesSubmitted += data.VisibleCells.size();
        stats.TilesCulled += active - data.VisibleCells.size();
        return data.VisibleCells;
    }

    void SceneChunkCache::PruneTilemaps(const TomCat::SceneWorld& registry)
    {
        std::erase_if(m_Data->Maps, [&](const auto& entry) {
            return !registry.valid(entry.first) || !registry.all_of<Tilemap2D>(entry.first);
        });
    }
}
