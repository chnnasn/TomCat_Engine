#pragma once

#include "TerrainSurfaceV2.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Renderer/MaterialCache.h"
#include "TomCat/Renderer/Renderer3D.h"

#include <filesystem>
#include <limits>
#include <unordered_map>
#include <vector>

namespace TomCat {

// Per-entity cache of immutable sparse chunk mesh variants. Physics and ray picking retain the
// full-resolution mesh. Only a change of LOD or stitch mask needs a new index buffer.
struct TerrainRenderState
{
    Ref<Mesh> Source;
    AssetHandle SourceHandle{0};
    Ref<PBRMaterial3D> Layers;
    std::array<AssetHandle,4> Handles{AssetHandle(0),AssetHandle(0),AssetHandle(0),AssetHandle(0)};
    std::array<std::shared_ptr<void>,4> Leases;
    std::array<uint64_t,2> AtlasRevisions{0,0};
    std::unique_ptr<TerrainSurfaceV2> Grid;
    std::vector<TerrainSurfaceV2::ChunkMetrics> Metrics;
    std::vector<uint32_t> Levels[2];
    struct Chunk
    {
        Ref<Mesh> Full;
        Ref<std::vector<glm::vec3>> Positions;
        struct VariantEntry { Ref<Mesh> Geometry; uint64_t LastUse; size_t Bytes; };
        std::unordered_map<uint32_t,VariantEntry> Variants;
    };
    std::vector<Chunk> Chunks;
    bool TriedGrid = false;
    uint64_t Submission = 0;
    size_t VariantBytes = 0;
    // Index buffers only. Shared vertices, the base mesh and current draws stay pinned.
    static constexpr size_t SpareIndexBudget = 16 * 1024 * 1024;
    void TrimVariants()
    {
        if (VariantBytes <= SpareIndexBudget) return;
        struct Candidate { size_t Index; uint32_t Key; uint64_t Age; };
        std::vector<Candidate> candidates;
        for (size_t i = 0; i < Chunks.size(); ++i)
            for (auto& [key, entry] : Chunks[i].Variants)
                if (entry.LastUse != Submission && entry.Geometry != Chunks[i].Full)
                    candidates.push_back({i, key, entry.LastUse});
        std::sort(candidates.begin(), candidates.end(), [](auto a, auto b){ return a.Age < b.Age; });
        for (auto c : candidates)
        {
            auto& cache = Chunks[c.Index].Variants;
            VariantBytes -= cache.at(c.Key).Bytes;
            cache.erase(c.Key);
            if (VariantBytes <= SpareIndexBudget) break;
        }
    }

    Ref<PBRMaterial3D> ResolveLayers(const Terrain& terrain)
    {
        auto& assets = AssetManager::Get();
        const std::array<AssetHandle,4> ids{terrain.LayerColors, terrain.LayerNormalsRoughness,
                                            terrain.Weights0, terrain.Weights1};
        std::array<Ref<Texture2D>,4> maps;
        for (size_t i = 0; i < ids.size(); ++i)
        {
            if (Handles[i] != ids[i])
            {
                Handles[i] = ids[i];
                Leases[i].reset();
                Layers.reset();
            }
            if (!uint64_t(ids[i])) continue;
            if (!Leases[i]) Leases[i] = assets.RetainRenderAsset(ids[i]);
            maps[i] = assets.RenderTexture(ids[i]);
        }
        const int count = uint64_t(ids[3]) ? 8 : 4;
        if (!maps[0] || !maps[1] || !maps[2] || (count == 8 && !maps[3])) return {};
        const uint64_t rev0 = maps[0]->GetContentRevision();
        const uint64_t rev1 = maps[1]->GetContentRevision();
        if (!Layers || Layers->Normal != maps[0] || Layers->MetallicRoughness != maps[1]
            || Layers->Occlusion != maps[2] || Layers->Emissive != maps[3]
            || AtlasRevisions[0] != rev0 || AtlasRevisions[1] != rev1)
        {
            Layers = CreateRef<PBRMaterial3D>();
            Layers->TerrainLayers = count;
            Layers->DoubleSided = true;
            Layers->Roughness = 1;
            Layers->Normal = maps[0];
            Layers->MetallicRoughness = maps[1];
            Layers->Occlusion = maps[2];
            Layers->Emissive = maps[3];
            const uint32_t rows = count == 8 ? 2u : 1u;
            Layers->TerrainColorArray = Texture2DArray::CreateFromAtlas(maps[0], 4u, rows, true);
            Layers->TerrainDetailArray = Texture2DArray::CreateFromAtlas(maps[1], 4u, rows, false);
            AtlasRevisions = {rev0, rev1};
            if (std::getenv("TC_WORLD_CSV")) TC_Core_Info("Terrain GPU layers ready: {0}{1}", count,
                (Layers->TerrainColorArray && Layers->TerrainDetailArray) ? " (Texture2DArray)" : " (atlas)");
        }
        return Layers;
    }

    // Prefer loading the authoritative sparse .tcterrain2 directory beside the mesh asset.
    bool LoadFromV2Directory()
    {
        if (!uint64_t(SourceHandle)) return false;
        const auto meshPath = AssetManager::Get().GetRegistry().GetFileSystemPath(SourceHandle);
        if (meshPath.empty()) return false;
        auto v2Dir = meshPath;
        v2Dir.replace_extension(".tcterrain2");
        std::error_code ec;
        if (!std::filesystem::exists(v2Dir / "manifest.tcs2", ec) || ec)
            return false;
        auto grid = std::make_unique<TerrainSurfaceV2>();
        std::string err;
        if (!grid->LoadFromDirectory(v2Dir, &err) || grid->Chunks.empty())
            return false;
        Metrics = grid->BuildChunkMetrics();
        Chunks.clear();
        Chunks.resize(grid->Chunks.size());
        Grid = std::move(grid);
        return true;
    }

    // Fallback: recover any sparse signed 4m-spacing 64x64-cell grid from cooked positions,
    // independent of OBJ vertex reordering and UV splits. Reject arbitrary meshes instead of replacing them.
    bool Decode()
    {
        if (LoadFromV2Directory()) return true;
        auto vertices = Source ? Source->GetVertices() : nullptr;
        if (!vertices || vertices->empty()) return false;
        const auto& indices = Source->GetTriangleIndices();
        if (indices.empty() || indices.size() % 3) return false;
        constexpr int kChunkCells = 64;
        constexpr float kSpacing = 4.0f;
        auto floorDiv = [](int v, int d) -> int {
            int q = v / d, r = v % d;
            return (r != 0 && r < 0) ? (q - 1) : q;
        };
        auto packChunk = [](int cx, int cz) -> int64_t {
            return (int64_t(cx) << 32) | uint32_t(cz);
        };
        std::vector<glm::ivec2> coords;
        std::vector<uint16_t> heights;
        coords.reserve(vertices->size());
        heights.reserve(vertices->size());
        for (const auto& vertex : *vertices)
        {
            const auto p = vertex.Position;
            if (!std::isfinite(p.x + p.y + p.z) || p.y < 0.0f || p.y > 600.0f) return false;
            const int x = int(std::round(p.x / kSpacing)), z = int(std::round(p.z / kSpacing));
            if (std::abs(x) > 65536 || std::abs(z) > 65536) return false;
            if (std::abs(p.x - x * kSpacing) > .001f || std::abs(p.z - z * kSpacing) > .001f) return false;
            coords.emplace_back(x, z);
            heights.push_back(uint16_t(std::round(p.y * 100.0f)));
        }
        std::unordered_map<int64_t, std::vector<uint8_t>> chunkFaces;
        for (size_t i = 0; i < indices.size(); i += 3)
        {
            if (indices[i] >= coords.size() || indices[i + 1] >= coords.size() || indices[i + 2] >= coords.size())
                return false;
            const auto a = coords[indices[i]], b = coords[indices[i + 1]], c = coords[indices[i + 2]];
            const auto lo = glm::min(a, glm::min(b, c)), hi = glm::max(a, glm::max(b, c));
            if (hi - lo != glm::ivec2(1) || a == b || b == c || a == c) return false;
            const int mask = (a == lo || b == lo || c == lo ? 1 : 0) | (a == hi || b == hi || c == hi ? 2 : 0);
            const int cx = floorDiv(lo.x, kChunkCells), cz = floorDiv(lo.y, kChunkCells);
            const int lx = lo.x - cx * kChunkCells, lz = lo.y - cz * kChunkCells;
            auto& faces = chunkFaces[packChunk(cx, cz)];
            if (faces.empty()) faces.assign(size_t(kChunkCells * kChunkCells), uint8_t(0));
            auto& face = faces[size_t(lz * kChunkCells + lx)];
            if (mask == 3 || (face & mask)) return false;
            face |= uint8_t(mask);
        }
        if (chunkFaces.empty()) return false;
        std::vector<std::pair<int, int>> keys;
        keys.reserve(chunkFaces.size());
        for (const auto& [k, _] : chunkFaces)
            keys.emplace_back(int(k >> 32), int(int32_t(k & 0xffffffff)));
        std::sort(keys.begin(), keys.end(), [](const auto& u, const auto& v) {
            return u.second != v.second ? u.second < v.second : u.first < v.first;
        });
        auto grid = std::make_unique<TerrainSurfaceV2>();
        grid->Spacing = kSpacing;
        grid->ChunkCells = uint32_t(kChunkCells);
        grid->Chunks.clear();
        grid->Chunks.resize(keys.size());
        for (size_t i = 0; i < keys.size(); ++i)
        {
            const auto [cx, cz] = keys[i];
            auto& chunk = grid->Chunks[i];
            chunk.Initialize(cx, cz, uint32_t(kChunkCells));
            const auto& faces = chunkFaces[packChunk(cx, cz)];
            for (int lz = 0; lz < kChunkCells; ++lz)
            for (int lx = 0; lx < kChunkCells; ++lx)
            {
                const uint8_t f = faces[size_t(lz * kChunkCells + lx)];
                if (f == 0) chunk.SetHole(uint32_t(lx), uint32_t(lz), true);
                else if (f != 3) return false;
            }
        }
        grid->RebuildChunkLookup();
        for (size_t i = 0; i < coords.size(); ++i)
            grid->SetHeightCm(coords[i].x, coords[i].y, heights[i]);
        Metrics = grid->BuildChunkMetrics();
        Chunks.clear();
        Chunks.resize(grid->Chunks.size());
        Grid = std::move(grid);
        return true;
    }

    Ref<Mesh> Variant(size_t index, unsigned lod, uint8_t stitch)
    {
        if (index >= Grid->Chunks.size() || Grid->Chunks[index].IsAllHoles()) return {};
        auto& chunk=Chunks[index];
        const unsigned key=lod*16+stitch;
        if (auto it=chunk.Variants.find(key); it!=chunk.Variants.end())
        {
            it->second.LastUse = Submission;
            return it->second.Geometry;
        }
        std::vector<Vertex> verts;
        std::vector<uint32_t> indices;
        Grid->BuildChunkMeshLODByIndex(index,lod,stitch,verts,indices);
        if (indices.empty()) return {};
        if (!chunk.Full)
        {
            chunk.Full=Mesh::Create(verts,indices);
            chunk.Positions=CreateRef<std::vector<glm::vec3>>();
            chunk.Positions->reserve(verts.size());
            for (const auto& v:verts) chunk.Positions->push_back(v.Position);
            chunk.Variants[key] = {chunk.Full, Submission, 0};
            return chunk.Full;
        }
        auto mesh = Mesh::Create(chunk.Full->GetVertexArray()->GetVertexBuffers().front(), chunk.Positions, indices);
        const auto bytes = indices.size() * sizeof(uint32_t);
        VariantBytes += bytes;
        chunk.Variants[key] = {mesh, Submission, bytes};
        return mesh;
    }

    bool Submit(const glm::mat4& world, bool editor, uint32_t height, const Ref<Texture2D>& color, int entity,
                float pixelError = 2.0f)
    {
        if (!TriedGrid)
        {
            TriedGrid=true;
            if (!Decode()) TC_Core_Warn("Terrain {0}: unsupported grid, retaining full mesh",entity);
        }
        if (!Grid || !height || Grid->Chunks.empty()) return false;
        const size_t count = Grid->Chunks.size();
        if (Chunks.size() != count) Chunks.resize(count);
        const auto& vp=Renderer3D::GetViewProjection();
        const float scale=glm::length(glm::vec3(world[1]))*height*.5f*
            glm::length(glm::vec3(vp[0][1],vp[1][1],vp[2][1]));
        const auto clip=vp*world;
        auto& previous=Levels[editor?1:0];
        if (previous.size() != count) previous.assign(count, 0u);
        std::vector<uint32_t> levels(count, 0u);
        for (size_t i=0;i<count;++i)
        {
            float depth=std::numeric_limits<float>::max();
            for (int k=0;k<8;++k)
            {
                const auto& m=Metrics[i];
                auto p=clip*glm::vec4(k&1?m.Max.x:m.Min.x,k&2?m.Max.y:m.Min.y,k&4?m.Max.z:m.Min.z,1);
                depth=std::min(depth,p.z <= -p.w ? 0.f : p.w);
            }
            levels[i]=depth>0 ? TerrainSurfaceV2::SelectChunkLOD(Metrics[i],scale/depth,previous[i],pixelError) : 0;
        }
        Grid->EnforceNeighborLodDelta(levels);
        if (previous!=levels && std::getenv("TC_WORLD_CSV"))
        {
            if (count == 4)
                TC_Core_Info("Terrain LOD {0}/{1}/{2}/{3}",levels[0],levels[1],levels[2],levels[3]);
            else
                TC_Core_Info("Terrain LOD ({0} chunks) min={1} max={2}", count,
                    *std::min_element(levels.begin(), levels.end()),
                    *std::max_element(levels.begin(), levels.end()));
        }
        previous=levels;
        ++Submission;
        for (size_t i=0;i<count;++i)
        {
            const uint8_t mask = Grid->ComputeChunkStitchMask(i, levels);
            if (auto mesh=Variant(i,levels[i],mask))
                Renderer3D::DrawMesh(mesh,world,color,glm::vec4(1),bool(color),entity);
        }
        TrimVariants();
        return true;
    }
};

}
