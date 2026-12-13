#pragma once
#include <cstdint>

namespace TomCat {
constexpr int ScreenLightingDepthLevels(uint32_t width, uint32_t height) {
    uint32_t dim = width > height ? width : height;
    int levels = 3;
    while (levels < 5 && (dim >> levels) >= 64u) ++levels;
    return levels;
}

constexpr bool FitsScreenLightingBudget(uint32_t width, uint32_t height, bool ultra, bool ao) {
    if (!width || !height || width > 8192 || height > 8192) return false;
    const uint64_t full = uint64_t(width)*height;
    const uint64_t work = ultra ? full : uint64_t((width+1)/2)*((height+1)/2);
    // OpaqueMRT (RGBA16F color + R32I entity + RGBA16F indirectDiff + RGBA8 specRough + D24S8 depth = 28 B/px)
    // + Normals (RGBA16F) + SSR (RGBA16F) + optional raw/filtered AO (RG16F) + depth pyramid (RG16F).
    uint64_t bytes = full * 28ULL + (full+work)*(ao ? 12ULL : 8ULL);
    const int levels = ScreenLightingDepthLevels(width, height);
    for (int i=0; i<levels; ++i) {
        width=(width+1)/2;
        height=(height+1)/2;
        bytes+=4ULL*width*height;
    }
    return bytes <= 512ULL*1024*1024;
}
}
