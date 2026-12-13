#pragma once
#include "TomCat/Renderer/Texture.h"
#include <glm/glm.hpp>
#include <span>
#include "LightGridLayout.h"

namespace TomCat {
// Clustered Forward+ 3-stage compact light index pool compute interface:
//   bounds[0] = (tilesX, tilesY, slicesZ, lightCount)
//   bounds[1] = (headerBase, poolBase, poolCapacity, numClusters)
//   bounds[2 + 2*i]   = (loX, loY, hiX, hiY)
//   bounds[2 + 2*i+1] = (loZ, hiZ, 0, 0)
// lights contains the headerBase prefix vec4s (grid metadata + light payloads).
struct LightGridCompute {
    static bool Valid(const Texture2D& texture, std::span<const glm::ivec4> bounds,
                      std::span<const glm::vec4> lights, uint32_t uploadRows = 0) {
        static_assert(sizeof(glm::ivec4) == 16 && sizeof(glm::vec4) == 16);
        if (bounds.size() < 2 || lights.size() < LightGridLayout::HeaderPrefixVec4) return false;
        const auto b0 = bounds[0];
        const auto b1 = bounds[1];
        const uint32_t rows = uploadRows ? uploadRows : texture.GetHeight();
        if (rows == 0 || rows > texture.GetHeight()) return false;
        if (!LightGridLayout::FitsClustered(b0.x, b0.y, b0.z, b0.w, b1.x, b1.y, b1.z,
                                            bounds.size(), lights.size(),
                                            texture.GetWidth(), rows)) return false;
        if (b1.w != b0.x * b0.y * b0.z) return false;
        const auto h = lights.front();
        const int side = int(lights[3].w);
        if (side != LightGridLayout::TileSide && side != LightGridLayout::ClusterTileSide) return false;
        return h.x > (b0.x - 1) * side && h.x <= b0.x * side
            && h.y > (b0.y - 1) * side && h.y <= b0.y * side
            && h.z == float(b1.x);
    }
    virtual ~LightGridCompute() = default;
    virtual bool Dispatch(Texture2D& texture, std::span<const glm::ivec4> bounds,
                          std::span<const glm::vec4> lights, uint32_t uploadRows = 0) = 0;
};
Ref<LightGridCompute> CreateOpenGLLightGrid();
Ref<LightGridCompute> CreateVulkanLightGrid();

// Stage 1: Count overlapping lights per 3D cluster.
inline constexpr const char* LightGridCountKernel = R"GLSL(#version 450
layout(local_size_x = 64) in;
layout(std430, binding = 0) readonly buffer BoundsBuf { ivec4 bounds[]; };
layout(std430, binding = 2) buffer ScratchBuf { uint scratch[]; };
void main() {
    ivec4 b0 = bounds[0];
    ivec4 b1 = bounds[1];
    int numClusters = b1.w;
    int c = int(gl_GlobalInvocationID.x);
    if (c >= numClusters) return;
    int tx = c % b0.x;
    int tmp = c / b0.x;
    int ty = tmp % b0.y;
    int tz = tmp / b0.y;
    int lightCount = b0.w;
    uint hits = 0u;
    for (int i = 0; i < lightCount; ++i) {
        ivec4 xy = bounds[2 + i * 2];
        ivec4 z = bounds[3 + i * 2];
        if (tx >= xy.x && tx <= xy.z && ty >= xy.y && ty <= xy.w && tz >= z.x && tz <= z.y)
            ++hits;
    }
    scratch[c] = hits;
}
)GLSL";

// Stage 2a: Per-block exclusive prefix sum (512 elements per workgroup).
inline constexpr const char* LightGridScanBlockKernel = R"GLSL(#version 450
layout(local_size_x = 256) in;
layout(std430, binding = 0) readonly buffer BoundsBuf { ivec4 bounds[]; };
layout(std430, binding = 2) buffer ScratchBuf { uint scratch[]; };
shared uint temp[512];
void main() {
    int numClusters = bounds[1].w;
    int offBase = numClusters;
    int blkBase = numClusters * 2;
    uint lid = gl_LocalInvocationID.x;
    uint gid = gl_WorkGroupID.x;
    uint i0 = gid * 512u + lid * 2u;
    uint i1 = i0 + 1u;
    temp[lid * 2u] = (int(i0) < numClusters) ? scratch[i0] : 0u;
    temp[lid * 2u + 1u] = (int(i1) < numClusters) ? scratch[i1] : 0u;
    uint offset = 1u;
    for (uint d = 256u; d > 0u; d >>= 1u) {
        barrier();
        if (lid < d) {
            uint ai = offset * (2u * lid + 1u) - 1u;
            uint bi = offset * (2u * lid + 2u) - 1u;
            temp[bi] += temp[ai];
        }
        offset <<= 1u;
    }
    if (lid == 0u) {
        scratch[blkBase + int(gid)] = temp[511];
        temp[511] = 0u;
    }
    for (uint d = 1u; d < 512u; d <<= 1u) {
        offset >>= 1u;
        barrier();
        if (lid < d) {
            uint ai = offset * (2u * lid + 1u) - 1u;
            uint bi = offset * (2u * lid + 2u) - 1u;
            uint t = temp[ai];
            temp[ai] = temp[bi];
            temp[bi] += t;
        }
    }
    barrier();
    if (int(i0) < numClusters) scratch[offBase + int(i0)] = temp[lid * 2u];
    if (int(i1) < numClusters) scratch[offBase + int(i1)] = temp[lid * 2u + 1u];
}
)GLSL";

// Stage 2b: Exclusive prefix sum across block sums (up to 512 blocks = 262,144 clusters).
inline constexpr const char* LightGridScanTopKernel = R"GLSL(#version 450
layout(local_size_x = 256) in;
layout(std430, binding = 0) readonly buffer BoundsBuf { ivec4 bounds[]; };
layout(std430, binding = 2) buffer ScratchBuf { uint scratch[]; };
shared uint temp[512];
void main() {
    int numClusters = bounds[1].w;
    int blkBase = numClusters * 2;
    int numBlocks = (numClusters + 511) / 512;
    uint lid = gl_LocalInvocationID.x;
    uint i0 = lid * 2u;
    uint i1 = i0 + 1u;
    temp[i0] = (int(i0) < numBlocks) ? scratch[blkBase + int(i0)] : 0u;
    temp[i1] = (int(i1) < numBlocks) ? scratch[blkBase + int(i1)] : 0u;
    uint offset = 1u;
    for (uint d = 256u; d > 0u; d >>= 1u) {
        barrier();
        if (lid < d) {
            uint ai = offset * (2u * lid + 1u) - 1u;
            uint bi = offset * (2u * lid + 2u) - 1u;
            temp[bi] += temp[ai];
        }
        offset <<= 1u;
    }
    if (lid == 0u) temp[511] = 0u;
    for (uint d = 1u; d < 512u; d <<= 1u) {
        offset >>= 1u;
        barrier();
        if (lid < d) {
            uint ai = offset * (2u * lid + 1u) - 1u;
            uint bi = offset * (2u * lid + 2u) - 1u;
            uint t = temp[ai];
            temp[ai] = temp[bi];
            temp[bi] += t;
        }
    }
    barrier();
    if (int(i0) < numBlocks) scratch[blkBase + int(i0)] = temp[i0];
    if (int(i1) < numBlocks) scratch[blkBase + int(i1)] = temp[i1];
}
)GLSL";

// Stage 2c + Stage 3: Add block prefix offset and fill compact light index pool.
inline constexpr const char* LightGridFillKernel = R"GLSL(#version 450
layout(local_size_x = 64) in;
layout(std430, binding = 0) readonly buffer BoundsBuf { ivec4 bounds[]; };
layout(std430, binding = 1) buffer OutBuf { int outData[]; };
layout(std430, binding = 2) readonly buffer ScratchBuf { uint scratch[]; };
void main() {
    ivec4 b0 = bounds[0];
    ivec4 b1 = bounds[1];
    int numClusters = b1.w;
    int c = int(gl_GlobalInvocationID.x);
    if (c >= numClusters) return;
    uint cnt = scratch[c];
    uint offset = scratch[numClusters + c] + scratch[numClusters * 2 + (c >> 9)];
    int hdrWord = b1.x * 4 + c * 2;
    uint poolCap = uint(b1.z);
    if (offset + cnt > poolCap) {
        outData[hdrWord + 0] = floatBitsToInt(-1.0);
        outData[hdrWord + 1] = floatBitsToInt(float(b0.w));
        return;
    }
    outData[hdrWord + 0] = floatBitsToInt(float(offset));
    outData[hdrWord + 1] = floatBitsToInt(float(cnt));
    if (cnt == 0u) return;
    int tx = c % b0.x;
    int tmp = c / b0.x;
    int ty = tmp % b0.y;
    int tz = tmp / b0.y;
    int lightCount = b0.w;
    int poolWordBase = b1.y * 4 + int(offset);
    int written = 0;
    for (int i = 0; i < lightCount; ++i) {
        ivec4 xy = bounds[2 + i * 2];
        ivec4 z = bounds[3 + i * 2];
        if (tx >= xy.x && tx <= xy.z && ty >= xy.y && ty <= xy.w && tz >= z.x && tz <= z.y) {
            outData[poolWordBase + written] = floatBitsToInt(float(i));
            ++written;
            if (uint(written) >= cnt) break;
        }
    }
}
)GLSL";
}
