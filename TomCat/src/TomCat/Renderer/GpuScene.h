#pragma once
#include "TomCat/Renderer/Mesh.h"
#include <span>
#include <functional>
#include <optional>
#include <unordered_map>

namespace TomCat {
struct alignas(16) InstanceData {
    glm::mat4 Model{1};
    glm::vec4 Color{1}, Params{0, .5f, 1, 0}, Emission{0};
    glm::ivec4 Entity{-1, 1, 0, 0};
};
struct alignas(16) GpuObject {
    InstanceData Instance;
    glm::vec4 Center{}, Extent{};
    glm::uvec4 First{}, Count{};
    glm::uvec4 Draw{}; // Base vertex, number of LODs, casts shadow, valid bounds.
};
struct alignas(16) GpuCullView {
    glm::mat4 VP{1};
    glm::uvec4 Info{}; // Viewport, object count, shadow pass.
    glm::vec4 Rects[16]{}, Depths[16]{};
};
struct GpuCullCounts {
    uint32_t Visible{}, Triangles{}, Lod[4]{};
};
using GpuCountReadback = std::function<std::optional<GpuCullCounts>(bool wait)>;
struct GpuGeometry {
    // The render queue owns geometry while packing. A dormant view must not retain unloaded assets.
    std::weak_ptr<Mesh> Geometry;
    uint32_t BaseVertex;
    glm::uvec4 First{}, Count{};
    uint64_t Revision{};
};
static_assert(sizeof(InstanceData) == 128 && sizeof(GpuObject) == 208 && sizeof(GpuCullCounts) == 24);

// One command per object. Compute writes zero instances for invisible commands.
class GpuDrawStream {
  public:
    virtual ~GpuDrawStream() = default;
    static Ref<GpuDrawStream> Create();
    virtual bool Supports(size_t objects, size_t vertices, size_t indices) const = 0;
    virtual void Pack(std::span<const GpuGeometry> meshes, size_t vertices, size_t indices) = 0;
    virtual void Resize(size_t objects) = 0;
    virtual void Update(size_t first, std::span<const GpuObject> objects) = 0;
    virtual GpuCountReadback Dispatch(const GpuCullView &view) = 0;
    virtual uint32_t Draw(uint32_t first, uint32_t count) = 0;
};
struct GpuSceneCache {
    Ref<GpuDrawStream> Stream;
    std::vector<GpuGeometry> Geometry;
    std::vector<GpuObject> Objects;
    bool Unavailable = false;
};
const char *GpuPyramidKernel();
const char *GpuCullKernel();
} // namespace TomCat
