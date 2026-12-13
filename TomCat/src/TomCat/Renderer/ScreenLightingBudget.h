#pragma once
#include <cstdint>

namespace TomCat {
constexpr bool FitsScreenLightingBudget(uint32_t width, uint32_t height, bool ultra, bool ao) {
    if (!width || !height || width > 8192 || height > 8192) return false;
    const uint64_t full = uint64_t(width)*height;
    const uint64_t work = ultra ? full : uint64_t((width+1)/2)*((height+1)/2);
    // Normals + SSR in RGBA16F, optional raw and filtered AO in RG16F.
    uint64_t bytes = (full+work)*(ao ? 12 : 8);
    for (int i=0; i<3; ++i) {
        width=(width+1)/2;
        height=(height+1)/2;
        bytes+=4ULL*width*height;
    }
    return bytes <= 256ULL*1024*1024;
}
}
