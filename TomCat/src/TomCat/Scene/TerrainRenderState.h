#pragma once

#include "TerrainSurfaceV2.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Renderer/MaterialCache.h"
#include "TomCat/Renderer/Renderer3D.h"

namespace TomCat {

// Per-entity cache of immutable mesh variants. Physics and ray picking retain the
// imported full-resolution mesh. Only a change of LOD or stitch mask needs a new IB.
struct TerrainRenderState
{
    Ref<Mesh> Source;
    Ref<PBRMaterial3D> Layers;
    std::array<AssetHandle,4> Handles{AssetHandle(0),AssetHandle(0),AssetHandle(0),AssetHandle(0)};
    std::array<std::shared_ptr<void>,4> Leases;
    std::unique_ptr<TerrainSurfaceV2> Grid;
    std::vector<TerrainSurfaceV2::ChunkMetrics> Metrics;
    std::vector<uint32_t> Levels[2];
    struct Chunk
    {
        Ref<Mesh> Full;
        Ref<std::vector<glm::vec3>> Positions;
        std::unordered_map<uint32_t,Ref<Mesh>> Variants;
    };
    std::array<Chunk,4> Chunks;
    bool TriedGrid = false;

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
        if (!Layers || Layers->Normal != maps[0] || Layers->MetallicRoughness != maps[1]
            || Layers->Occlusion != maps[2] || Layers->Emissive != maps[3])
        {
            Layers = CreateRef<PBRMaterial3D>();
            Layers->TerrainLayers = count;
            Layers->DoubleSided = true;
            Layers->Roughness = 1;
            Layers->Normal = maps[0];
            Layers->MetallicRoughness = maps[1];
            Layers->Occlusion = maps[2];
            Layers->Emissive = maps[3];
            if (std::getenv("TC_WORLD_CSV")) TC_Core_Info("Terrain GPU layers ready: {0}", count);
        }
        return Layers;
    }

    // Recover the default 129x129 grid from cooked positions, independent of OBJ
    // vertex reordering and UV splits. Reject arbitrary meshes instead of replacing them.
    bool Decode()
    {
        auto vertices = Source->GetVertices();
        if (!vertices || vertices->empty()) return false;
        auto grid = std::make_unique<TerrainSurfaceV2>();
        std::vector<glm::ivec2> coords;
        std::vector<uint8_t> faces(128*128);
        for (const auto& vertex : *vertices)
        {
            const auto p = vertex.Position;
            if (!std::isfinite(p.x+p.y+p.z) || p.x < 0 || p.z < 0 || p.x > 512 || p.z > 512
                || p.y < 0 || p.y > 600) return false;
            const int x = int(std::round(p.x/4)), z = int(std::round(p.z/4));
            if (std::abs(p.x-x*4) > .001f || std::abs(p.z-z*4) > .001f) return false;
            grid->SetHeightCm(x,z,uint16_t(std::round(p.y*100)));
            coords.emplace_back(x,z);
        }
        const auto& indices = Source->GetTriangleIndices();
        if (indices.empty() || indices.size()%3) return false;
        for (size_t i=0; i<indices.size(); i+=3)
        {
            auto a=coords.at(indices[i]), b=coords.at(indices[i+1]), c=coords.at(indices[i+2]);
            const auto lo=glm::min(a,glm::min(b,c)), hi=glm::max(a,glm::max(b,c));
            if (hi-lo != glm::ivec2(1) || a==b || b==c || a==c) return false;
            const int mask = (a==lo || b==lo || c==lo ? 1 : 0) | (a==hi || b==hi || c==hi ? 2 : 0);
            auto& face=faces[lo.y*128+lo.x];
            if (mask==3 || (face&mask)) return false;
            face |= uint8_t(mask);
        }
        for (int i=0; i<128*128; ++i)
        {
            if (!faces[i]) grid->SetHoleCell(i%128,i/128,true);
            else if (faces[i]!=3) return false;
        }
        Metrics=grid->BuildChunkMetrics();
        Grid=std::move(grid);
        return true;
    }

    Ref<Mesh> Variant(unsigned index, unsigned lod, uint8_t stitch)
    {
        if (Grid->Chunks[index].IsAllHoles()) return {};
        auto& chunk=Chunks[index];
        const unsigned key=lod*16+stitch;
        if (auto it=chunk.Variants.find(key); it!=chunk.Variants.end()) return it->second;
        std::vector<Vertex> verts;
        std::vector<uint32_t> indices;
        Grid->BuildChunkMeshLOD(index%2,index/2,lod,stitch,verts,indices);
        if (indices.empty()) return {};
        if (!chunk.Full)
        {
            chunk.Full=Mesh::Create(verts,indices);
            chunk.Positions=CreateRef<std::vector<glm::vec3>>();
            chunk.Positions->reserve(verts.size());
            for (const auto& v:verts) chunk.Positions->push_back(v.Position);
            return chunk.Variants[key]=chunk.Full;
        }
        return chunk.Variants[key]=Mesh::Create(chunk.Full->GetVertexArray()->GetVertexBuffers().front(),
                                                chunk.Positions,indices);
    }

    bool Submit(const glm::mat4& world, bool editor, uint32_t height, const Ref<Texture2D>& color, int entity)
    {
        if (!TriedGrid)
        {
            TriedGrid=true;
            if (!Decode()) TC_Core_Warn("Terrain {0}: unsupported grid, retaining full mesh",entity);
        }
        if (!Grid || !height) return false;
        const auto& vp=Renderer3D::GetViewProjection();
        const float scale=glm::length(glm::vec3(world[1]))*height*.5f*
            glm::length(glm::vec3(vp[0][1],vp[1][1],vp[2][1]));
        const auto clip=vp*world;
        auto& previous=Levels[editor?1:0];
        std::vector<uint32_t> levels(4);
        for (unsigned i=0;i<4;++i)
        {
            float depth=std::numeric_limits<float>::max();
            for (int k=0;k<8;++k)
            {
                const auto& m=Metrics[i];
                auto p=clip*glm::vec4(k&1?m.Max.x:m.Min.x,k&2?m.Max.y:m.Min.y,k&4?m.Max.z:m.Min.z,1);
                depth=std::min(depth,p.z <= -p.w ? 0.f : p.w);
            }
            levels[i]=depth>0 ? TerrainSurfaceV2::SelectChunkLOD(Metrics[i],scale/depth,previous.empty()?0:previous[i]) : 0;
        }
        Grid->EnforceNeighborLodDelta(levels);
        if (previous!=levels && std::getenv("TC_WORLD_CSV"))
            TC_Core_Info("Terrain LOD {0}/{1}/{2}/{3}",levels[0],levels[1],levels[2],levels[3]);
        previous=levels;
        for (unsigned i=0;i<4;++i)
        {
            uint8_t mask=0;
            if (levels[i^1]>levels[i]) mask |= i%2?TerrainStitchWest:TerrainStitchEast;
            if (levels[i^2]>levels[i]) mask |= i/2?TerrainStitchNorth:TerrainStitchSouth;
            if (auto mesh=Variant(i,levels[i],mask))
                Renderer3D::DrawMesh(mesh,world,color,glm::vec4(1),bool(color),entity);
        }
        return true;
    }
};

}
