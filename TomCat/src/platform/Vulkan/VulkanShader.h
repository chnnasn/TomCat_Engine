#pragma once
#include "TomCat/Core/Base.h"
#include "TomCat/Renderer/Shader.h"
#include "VulkanResources.h"
#include <array>
#include <map>
#include <unordered_map>

namespace TomCat {
struct VulkanIndirectBatch {
    VkBuffer Vertices, Objects, Indices, Commands;
    uint32_t First, Count;
};
class VulkanShader final : public Shader {
public:
    explicit VulkanShader(const std::filesystem::path& path);
    VulkanShader(const std::string& name, const std::string& vertex, const std::string& fragment);
    VulkanShader(const std::string& name, std::span<const uint8_t> artifact);
    ~VulkanShader() override;
    void Bind() const override { m_Device->Shader = this; }
    void Unbind() const override { if (m_Device->Shader == this) m_Device->Shader = nullptr; }
    void SetInt(const std::string& name, int value) override;
    void SetIntArray(const std::string& name, int* values, uint32_t count) override;
    void SetFloat(const std::string& name, float value) override;
    void SetFloat2(const std::string& name, const glm::vec2& value) override;
    void SetFloat3(const std::string& name, const glm::vec3& value) override;
    void SetFloat4(const std::string& name, const glm::vec4& value) override;
    void SetMat4(const std::string& name, const glm::mat4& value) override;
    const std::string& GetName() const override { return m_Name; }
    void Draw(const Ref<VertexArray>& array, uint32_t count, bool indexed, bool colorOnly = false, uint32_t instances = 1, uint32_t first = 0, const VulkanIndirectBatch* indirect = nullptr) const;
private:
    struct Binding {
        uint32_t Set = 0, Slot = 0, Count = 1, Size = 0;
        VkDescriptorType Type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        VkShaderStageFlags Stages = 0;
        std::vector<uint8_t> NamedData;
        struct Member { uint32_t Offset, Size, ArrayStride; };
        std::map<std::string, Member> Members;
    };
    void Compile(const std::string& source);
    void Load(std::span<const uint8_t> artifact);
    void Destroy();
    void SetUniform(const std::string& name, const void* value, size_t size);
    VkPipeline Pipeline(const VertexArray& array, VulkanFramebuffer& target, bool indexed, bool colorOnly) const;
    // Every VulkanFramebuffer render pass comes from one template (single
    // subpass, one sample, GENERAL layouts), so two passes are compatible exactly
    // when their color formats and depth format match. The key therefore omits
    // the VkRenderPass handle: resizing or recreating a target reuses pipelines.
    struct PipelineKey {
        uint32_t OutputMask = 0;
        uint32_t StateBits = 0;
        VkFormat DepthFormat = VK_FORMAT_UNDEFINED;
        uint8_t ColorCount = 0;
        uint8_t VertexBufferCount = 0;
        std::array<VkFormat, 4> ColorFormats{};
        std::array<uint64_t, 4> VertexLayoutHashes{};
        std::array<BufferLayout, 4> VertexLayouts{};
        bool operator==(const PipelineKey& o) const {
            if (OutputMask != o.OutputMask || StateBits != o.StateBits
                || DepthFormat != o.DepthFormat
                || ColorCount != o.ColorCount || VertexBufferCount != o.VertexBufferCount)
                return false;
            for (uint8_t i = 0; i < ColorCount; ++i)
                if (ColorFormats[i] != o.ColorFormats[i]) return false;
            for (uint8_t i = 0; i < VertexBufferCount; ++i) {
                if (VertexLayoutHashes[i] != o.VertexLayoutHashes[i]) return false;
                if (!(VertexLayouts[i] == o.VertexLayouts[i])) return false;
            }
            return true;
        }
    };
    struct PipelineKeyHash {
        size_t operator()(const PipelineKey& k) const noexcept {
            uint64_t h = 14695981039346656037ULL;
            auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
            mix(k.OutputMask);
            mix(k.StateBits);
            mix(static_cast<uint64_t>(k.DepthFormat));
            mix((uint64_t(k.ColorCount) << 8) | k.VertexBufferCount);
            for (uint8_t i = 0; i < k.ColorCount; ++i) mix(static_cast<uint64_t>(k.ColorFormats[i]));
            for (uint8_t i = 0; i < k.VertexBufferCount; ++i) mix(k.VertexLayoutHashes[i]);
            return static_cast<size_t>(h);
        }
    };
    std::shared_ptr<VulkanDevice> m_Device;
    std::string m_Name;
    std::vector<VkShaderModule> m_Modules;
    std::vector<VkPipelineShaderStageCreateInfo> m_Stages;
    std::vector<VkDescriptorSetLayout> m_Layouts;
    std::vector<Binding> m_Bindings;
    std::vector<uint32_t> m_VertexLocations;
    VkPipelineLayout m_Layout = VK_NULL_HANDLE;
    mutable std::unordered_map<PipelineKey, VkPipeline, PipelineKeyHash> m_Pipelines;
};
}
