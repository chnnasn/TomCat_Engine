#pragma once
#include "TomCat/Core/Base.h"
#include "TomCat/Renderer/Buffer.h"
#include "TomCat/Renderer/VertexArray.h"
#include "TomCat/Renderer/UniformBuffer.h"
#include "TomCat/Renderer/Texture.h"
#include "TomCat/Renderer/Framebuffer.h"
#include "VulkanDevice.h"

namespace TomCat {

// Derived from the actual render pass creation descriptor. Unsupported pass
// topologies fail closed until this contract and the pipeline builder agree.
struct VulkanPassCompatibility {
    std::array<VkFormat, 4> Colors{};
    // A multisampled pass resolves every color attachment into a single-sample
    // copy; those copies are the images the engine samples and reads back.
    std::array<VkFormat, 4> Resolves{};
    VkFormat Depth = VK_FORMAT_UNDEFINED;
    VkFormat DepthResolve = VK_FORMAT_UNDEFINED;
    uint32_t ColorCount = 0;
    uint32_t ResolveCount = 0;
    VkSampleCountFlagBits Samples = VK_SAMPLE_COUNT_1_BIT;
    bool operator==(const VulkanPassCompatibility&) const = default;
    static VulkanPassCompatibility From(const VkRenderPassCreateInfo& info);
    static VulkanPassCompatibility From(const VkRenderPassCreateInfo2& info);
};

class VulkanVertexBuffer final : public VertexBuffer {
public:
    explicit VulkanVertexBuffer(uint32_t size);
    VulkanVertexBuffer(const void* data, uint32_t size);
    void Bind() const override {}
    void Unbind() const override {}
    void SetData(const void* data, uint32_t size) override;
    void SetLayout(const BufferLayout& layout) override { m_Layout = layout; }
    const BufferLayout& GetLayout() const override { return m_Layout; }
    std::span<const uint8_t> Data() const { return std::span(m_Data).first(m_Used); }
    std::shared_ptr<VulkanBufferAllocation> ResidentBuffer(VulkanDevice& device) const;
private:
    BufferLayout m_Layout;
    std::vector<uint8_t> m_Data;
    uint32_t m_Used = 0;
    bool m_Dynamic = false;
    mutable std::shared_ptr<VulkanDevice> m_Device;
    mutable std::shared_ptr<VulkanBufferAllocation> m_GpuBuffer;
};
class VulkanIndexBuffer final : public IndexBuffer {
public:
    VulkanIndexBuffer(uint32_t* data, uint32_t count);
    void Bind() const override {}
    void Unbind() const override {}
    uint32_t GetCount() const override { return static_cast<uint32_t>(m_Data.size()); }
    std::span<const uint32_t> Data() const { return m_Data; }
    std::shared_ptr<VulkanBufferAllocation> ResidentBuffer(VulkanDevice& device) const;
private:
    std::vector<uint32_t> m_Data;
    mutable std::shared_ptr<VulkanDevice> m_Device;
    mutable std::shared_ptr<VulkanBufferAllocation> m_GpuBuffer;
};
class VulkanVertexArray final : public VertexArray {
public:
    void Bind() const override {}
    void Unbind() const override {}
    void AddVertexBuffer(const Ref<VertexBuffer>& buffer) override;
    void SetIndexBuffer(const Ref<IndexBuffer>& buffer) override { m_Index = buffer; }
    const std::vector<Ref<VertexBuffer>>& GetVertexBuffers() const override { return m_Vertices; }
    const Ref<IndexBuffer>& GetIndexBuffer() const override { return m_Index; }
private:
    std::vector<Ref<VertexBuffer>> m_Vertices;
    Ref<IndexBuffer> m_Index;
};
class VulkanUniformBuffer final : public UniformBuffer {
public:
    VulkanUniformBuffer(uint32_t size, uint32_t binding);
    void SetData(const void* data, uint32_t size, uint32_t offset) override;
private:
    std::shared_ptr<VulkanDevice> m_Device;
    uint32_t m_Binding;
    std::vector<uint8_t> m_Data;
};

class VulkanTexture2D final : public Texture2D {
public:
    // `nearest` selects the sampler created with the image allocation; the
    // palette-swap post-process needs NEAREST so exact color matching sees the
    // undeformed source pixel instead of an interpolated one.
    VulkanTexture2D(uint32_t width, uint32_t height, bool nearest = false);
    explicit VulkanTexture2D(const std::filesystem::path& path);
    VulkanTexture2D(const void* encoded, size_t size, const std::filesystem::path& path);
    ~VulkanTexture2D() override;
    uint32_t GetWidth() const override { return m_Image ? m_Image->Width : 0; }
    uint32_t GetHeight() const override { return m_Image ? m_Image->Height : 0; }
    uint32_t GetRendererID() const override;
    uintptr_t GetUITextureID() const override;
    void SetData(const void* data, uint32_t size) override;
    void Bind(uint32_t slot) const override;
    bool IsLoaded() const override { return m_Image != nullptr; }
    bool operator==(const Texture& other) const override { return this == &other; }
    const std::filesystem::path& GetPath() const override { return m_Path; }
    const std::shared_ptr<VulkanImageAllocation>& NativeImage() const { return m_Image; }
private:
    void Load(const void* encoded, size_t size);
    void Upload(uint32_t level, const void* data, size_t size);
    std::shared_ptr<VulkanDevice> m_Device;
    std::shared_ptr<VulkanImageAllocation> m_Image;
    std::filesystem::path m_Path;
    mutable VkDescriptorSet m_UI = VK_NULL_HANDLE;
    uint64_t m_ProfileBytes = 0;
};

class VulkanTexture2DArray final : public Texture2DArray {
public:
    VulkanTexture2DArray(uint32_t width, uint32_t height, uint32_t layers, bool srgb = false);
    VulkanTexture2DArray(const VulkanTexture2D& atlas, uint32_t cols, uint32_t rows, bool srgb = false);
    ~VulkanTexture2DArray() override;
    uint32_t GetWidth() const override { return m_Image ? m_Image->Width : 0; }
    uint32_t GetHeight() const override { return m_Image ? m_Image->Height : 0; }
    uint32_t GetLayers() const override { return m_Image ? m_Image->Layers : 0; }
    uint32_t GetMipLevels() const override { return m_Image ? m_Image->Mips : 0; }
    uint32_t GetRendererID() const override;
    void SetLayerData(uint32_t layer, const void* rgbaData, uint32_t size) override;
    void GenerateMips() override;
    void Bind(uint32_t slot) const override;
    bool IsLoaded() const override { return m_Image != nullptr; }
    const std::shared_ptr<VulkanImageAllocation>& NativeImage() const { return m_Image; }
private:
    bool Allocate(uint32_t width, uint32_t height, uint32_t layers, VkFormat format);
    std::shared_ptr<VulkanDevice> m_Device;
    std::shared_ptr<VulkanImageAllocation> m_Image;
    uint64_t m_ProfileBytes = 0;
};

class VulkanFramebuffer final : public Framebuffer {
public:
    const VulkanPassCompatibility& Compatibility() const { return m_Compatibility; }
    explicit VulkanFramebuffer(const FramebufferSpecification& spec);
    void PresentToWindow(uint32_t x, uint32_t y, uint32_t width, uint32_t height) override;
    ~VulkanFramebuffer() override;
    void Bind() override;
    void Unbind() override;
    void BindDepthAttachment(uint32_t slot) const override;
        void BindColorAttachment(uint32_t slot) const override;
        void BindColorAttachmentIndex(uint32_t slot, uint32_t attachmentIndex) const override;
        void SetColorMipChain(const std::vector<Ref<Framebuffer>>& lowerLevels) override;
    void ClearDepth() override;
    void ClearDepthRect(uint32_t x, uint32_t y, uint32_t width, uint32_t height) override;
    bool Resize(uint32_t width, uint32_t height) override;
    int ReadPixel(uint32_t attachment, int x, int y) override;
    bool RequestPixelReadback(uint32_t attachment, int x, int y,
        uint64_t sceneToken, uint64_t requestSeq) override;
    bool TryConsumePixelReadback(AsyncPixelPickResult& outResult) override;
    bool ReadColorAttachment(uint32_t attachment, std::vector<uint8_t>& pixels) override;
    void ClearAttachment(uint32_t attachment, int value) override;
    uint32_t GetColorAttachmentRendererID(uint32_t index) const override;
    uintptr_t GetColorAttachmentUITextureID(uint32_t index) const override;
    const FramebufferSpecification& GetSpecification() const override { return m_Spec; }
    VkRenderPass RenderPass() const { return m_RenderPass; }
    VkFramebuffer NativeFramebuffer() const { return m_Framebuffer; }
    const std::vector<std::shared_ptr<VulkanImageAllocation>>& Colors() const { return m_Colors; }
    const std::shared_ptr<VulkanImageAllocation>& Depth() const { return m_Depth; }
    // Multisampled color targets; `Colors()` holds their resolved copies.
    const std::vector<std::shared_ptr<VulkanImageAllocation>>& MultisampleColors() const { return m_MultisampleColors; }
    bool Multisampled() const { return m_Spec.Samples > 1; }
    void BeginPass();
    void Clear(const std::array<float, 4>& color);
private:
    void Create();
    // Detaches every native object and hands it to the device's deferred release
    // queue, so neither resize nor destruction waits for the GPU.
    void Destroy();
    std::shared_ptr<VulkanDevice> m_Device;
    FramebufferSpecification m_Spec;
    std::vector<std::shared_ptr<VulkanImageAllocation>> m_Colors;
    struct ReadbackSlot {
        std::shared_ptr<VulkanBufferAllocation> Buffer;
        uint64_t Serial = 0;
        uint64_t RequestSeq = 0;
        uint64_t SceneToken = 0;
        uint32_t Width = 0, Height = 0;
        int X = 0, Y = 0;
        bool Pending = false;
    };
    static constexpr size_t ReadbackRingSize = 4;
    std::array<ReadbackSlot, ReadbackRingSize> m_ReadbackRing{};
    size_t m_ReadbackCursor = 0;
    std::shared_ptr<VulkanBufferAllocation> m_SyncReadbackBuffer;
    std::shared_ptr<VulkanImageAllocation> m_Depth, m_ColorMipChain;
    // Multisampled color and depth targets. `m_Colors` and `m_Depth` hold their
    // single-sample resolve copies, which are the images the engine samples and reads.
    std::vector<std::shared_ptr<VulkanImageAllocation>> m_MultisampleColors;
    std::shared_ptr<VulkanImageAllocation> m_MultisampleDepth;
    mutable std::vector<VkDescriptorSet> m_UI;
    VkRenderPass m_RenderPass = VK_NULL_HANDLE;
    VulkanPassCompatibility m_Compatibility;
    VkFramebuffer m_Framebuffer = VK_NULL_HANDLE;
    uint64_t m_ProfileBytes = 0;
};
}
