#pragma once
#include "TomCat/Renderer/Texture.h"
#include <glm/glm.hpp>
#include <span>
#include "LightGridLayout.h"

namespace TomCat {
// The first record contains tile dimensions, light count and the first tile
// offset. Inclusive tile rectangles follow. The texture starts just after them.
struct LightGridCompute {
    static bool Valid(const Texture2D& texture, std::span<const glm::ivec4> bounds,
                      std::span<const glm::vec4> lights) {
        static_assert(sizeof(glm::ivec4) == 16 && sizeof(glm::vec4) == 16);
        if (bounds.empty() || lights.empty()) return false;
        const auto b = bounds.front();
        if (!LightGridLayout::Fits(b.x,b.y,b.z,b.w,bounds.size(),lights.size(),
                                   texture.GetWidth(),texture.GetHeight())) return false;
        const auto h = lights.front();
        return h.x > (b.x-1)*16 && h.x <= b.x*16 && h.y > (b.y-1)*16 && h.y <= b.y*16 && h.z == b.w;
    }
    virtual ~LightGridCompute() = default;
    virtual bool Dispatch(Texture2D& texture, std::span<const glm::ivec4> bounds,
                          std::span<const glm::vec4> lights) = 0;
};
Ref<LightGridCompute> CreateOpenGLLightGrid();
Ref<LightGridCompute> CreateVulkanLightGrid();

inline constexpr const char* LightGridKernel = R"GLSL(#version 450
layout(local_size_x=64) in;
layout(std430,binding=0) buffer Table { int data[]; };
shared uint votes[2];
void main() {
    uint lane = gl_LocalInvocationID.x;
    ivec2 tile = ivec2(gl_WorkGroupID.xy);
    // Uniform rejection only. Every lane in a valid group must reach all barriers.
    int words = data.length();
    if (words < 4) return;
    int sizeX = data[0], sizeY = data[1], count = data[2];
    if (sizeX < 1 || sizeX > 512 || sizeY < 1 || sizeY > 512 ||
        tile.x >= sizeX || tile.y >= sizeY || count < 0 || count > 1024) return;
    if (data[3] != 1+4*count || 4*(1+count+data[3]+17*sizeX*sizeY) > words) return;
    int head = 4 * (1 + count + data[3] + (tile.y * sizeX + tile.x) * 17);
    uint total = 0u;
    for (int first=0; first<count; first+=64) {
        if (lane < 2u) votes[lane] = 0u;
        barrier();
        int index = first + int(lane);
        int p = (1 + index) * 4;
        bool hit = index < count && tile.x >= data[p] && tile.y >= data[p+1]
                                && tile.x <= data[p+2] && tile.y <= data[p+3];
        uint bit = 1u << (lane & 31u);
        if (hit) atomicOr(votes[lane >> 5],bit);
        barrier();
        // A two-word ballot and exclusive prefix preserve stable scene order
        // regardless of hardware subgroup width or atomic execution order.
        uint left = uint(bitCount(votes[0]));
        uint rank = total + (lane >= 32u ? left : 0u)
                  + uint(bitCount(votes[lane >> 5] & (bit - 1u)));
        if (hit && rank < 64u) data[head+4+int(rank)] = floatBitsToInt(float(index));
        total += left + uint(bitCount(votes[1]));
        barrier();
    }
    if (lane == 0u) data[head] = floatBitsToInt(float(min(total,65u)));
}
)GLSL";
}
