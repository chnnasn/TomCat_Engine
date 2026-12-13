#pragma once
#include <cstdint>
#include <cstddef>

namespace TomCat::LightGridLayout {
constexpr int Width = 1024, MaxRows = 4096, MaxLights = 1024, TileSide = 16;
constexpr int MaxTiles = 8192 / TileSide, Entries = 64, Stride = 1 + Entries/4;

// All offsets are in vec4 records until the final size conversion. Validate
// before narrowing to the signed 32-bit offsets used by both shader stages.
constexpr bool Fits(int x, int y, int count, int base, size_t rectangles,
                    size_t prefix, uint32_t width, uint32_t height) {
    if (x < 1 || x > MaxTiles || y < 1 || y > MaxTiles ||
        count < 0 || count > MaxLights || width != Width || !height || height > MaxRows)
        return false;
    if (base != 1 + 4*count || rectangles != size_t(count+1) || prefix != size_t(base))
        return false;
    return uint64_t(base) + uint64_t(x)*y*Stride <= uint64_t(width)*height;
}
}
