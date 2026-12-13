#pragma once
#include <cstdint>
#include <cstddef>

namespace TomCat::LightGridLayout {
constexpr int Width = 1024, MaxRows = 4096, MaxLights = 1024, TileSide = 16, ClusterTileSide = 64;
constexpr int MaxTiles = 8192 / TileSide, Entries = 64, Stride = 1 + Entries/4;
constexpr int MaxSlicesZ = 24, MaxClusters = 262144, HeaderPrefixVec4 = 4;

// Use 64px screen tiles for 3D clustered viewports (>256px) to keep the compact
// index pool L2-resident (~2 MB at 1080p vs ~35 MB at 16px), while preserving
// 16px tiles for small diagnostic/test viewports.
constexpr int ChooseTileSide(uint32_t width, uint32_t height) {
    return (width > 256u || height > 256u) ? ClusterTileSide : TileSide;
}

// Choose depth slice count so total 3D clusters stay within the 2-level GPU prefix-sum cap.
constexpr int ChooseSlicesZ(int tilesX, int tilesY) {
    if (tilesX < 1 || tilesY < 1) return 1;
    const uint64_t xy = uint64_t(tilesX) * uint64_t(tilesY);
    if (xy * MaxSlicesZ <= MaxClusters) return MaxSlicesZ;
    constexpr int candidates[] = { 16, 12, 8, 4, 2, 1 };
    for (int z : candidates)
        if (xy * uint64_t(z) <= MaxClusters) return z;
    return 1;
}

// Legacy 2D fixed-stride validation retained for compatibility tests.
constexpr bool Fits(int x, int y, int count, int base, size_t rectangles,
                    size_t prefix, uint32_t width, uint32_t height) {
    if (x < 1 || x > MaxTiles || y < 1 || y > MaxTiles ||
        count < 0 || count > MaxLights || width != Width || !height || height > MaxRows)
        return false;
    if (base != 1 + 4*count || rectangles != size_t(count+1) || prefix != size_t(base))
        return false;
    return uint64_t(base) + uint64_t(x)*y*Stride <= uint64_t(width)*height;
}

// Clustered Forward+ compact index pool layout validation.
// Bounds buffer has 2 ivec4 header records + 2 ivec4 records per light.
// Texture starts with HeaderPrefixVec4 + 4*count light records, followed by
// (clusters+1)/2 header vec4s (2 clusters per vec4), then the compact index pool.
constexpr bool FitsClustered(int x, int y, int z, int count, int headerBase, int poolBase,
                             int poolCapacity, size_t boundRecords, size_t prefixVec4s,
                             uint32_t width, uint32_t height) {
    if (x < 1 || x > MaxTiles || y < 1 || y > MaxTiles || z < 1 || z > MaxSlicesZ ||
        count < 0 || count > MaxLights || width != Width || !height || height > MaxRows)
        return false;
    const uint64_t clusters = uint64_t(x) * uint64_t(y) * uint64_t(z);
    if (clusters == 0 || clusters > MaxClusters) return false;
    if (headerBase != HeaderPrefixVec4 + 4 * count) return false;
    const uint64_t headerVec4s = (clusters + 1) / 2;
    if (uint64_t(poolBase) != uint64_t(headerBase) + headerVec4s) return false;
    if (boundRecords != size_t(2 + 2 * count) || prefixVec4s != size_t(headerBase)) return false;
    if (poolCapacity < 0 || (poolCapacity & 3) != 0) return false;
    const uint64_t totalVec4s = uint64_t(poolBase) + uint64_t(poolCapacity) / 4;
    return totalVec4s <= uint64_t(width) * uint64_t(height) && uint64_t(poolCapacity) < (1ULL << 24);
}
}
