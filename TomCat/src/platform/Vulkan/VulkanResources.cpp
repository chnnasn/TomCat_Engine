#include "tcpch.h"
#include "TomCat/Renderer/GpuExecutionError.h"
#include "VulkanResources.h"
#include "TomCat/Asset/TextureArtifact.h"
#include "backends/imgui_impl_vulkan.h"
#include <stb_image.h>
#include <fstream>
#include <stdexcept>
#include <limits>

namespace TomCat {
VulkanVertexBuffer::VulkanVertexBuffer(uint32_t size) : m_Data(size), m_Used(size), m_Dynamic(true) {
    if (!size) throw std::invalid_argument("Empty vertex buffer");
}
VulkanVertexBuffer::VulkanVertexBuffer(const void* data, uint32_t size) : m_Data(size), m_Used(size), m_Dynamic(false) {
    if (!size) throw std::invalid_argument("Empty vertex buffer");
    if (!data) throw std::out_of_range("Vertex buffer upload exceeds capacity");
    std::memcpy(m_Data.data(), data, size);
}
void VulkanVertexBuffer::SetData(const void* data, uint32_t size) {
    if (!data || size > m_Data.size()) throw std::out_of_range("Vertex buffer upload exceeds capacity");
    std::memcpy(m_Data.data(), data, size);
    m_Used = size;
    m_Dynamic = true;
    m_GpuBuffer.reset();
}
std::shared_ptr<VulkanBufferAllocation> VulkanVertexBuffer::ResidentBuffer(VulkanDevice& device) const {
    if (m_Dynamic || !m_Used) return {};
    if (!m_GpuBuffer || m_Device.get() != &device) {
        m_GpuBuffer.reset();
        m_Device = device.shared_from_this();
        m_GpuBuffer = device.DeviceBuffer(m_Used, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, m_Data.data());
    }
    return m_GpuBuffer;
}
VulkanIndexBuffer::VulkanIndexBuffer(uint32_t* data, uint32_t count) {
    if (!data || !count) throw std::invalid_argument("Empty index buffer");
    m_Data.assign(data, data + count);
}
std::shared_ptr<VulkanBufferAllocation> VulkanIndexBuffer::ResidentBuffer(VulkanDevice& device) const {
    if (m_Data.empty()) return {};
    if (!m_GpuBuffer || m_Device.get() != &device) {
        m_GpuBuffer.reset();
        m_Device = device.shared_from_this();
        m_GpuBuffer = device.DeviceBuffer(VkDeviceSize(m_Data.size()) * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, m_Data.data());
    }
    return m_GpuBuffer;
}
void VulkanVertexArray::AddVertexBuffer(const Ref<VertexBuffer>& buffer) {
    if (!buffer || buffer->GetLayout().GetStride() == 0) throw std::invalid_argument("Vertex buffer needs a layout");
    m_Vertices.push_back(buffer);
}
VulkanUniformBuffer::VulkanUniformBuffer(uint32_t size, uint32_t binding)
    : m_Device(VulkanDevice::Current()), m_Binding(binding) {
    if (binding >= m_Device->Uniforms.size() || !size) throw std::invalid_argument("Invalid uniform buffer binding/size");
    m_Data.resize(size);
    m_Device->Uniforms[binding] = m_Data;
    ++m_Device->UniformRevisions[binding];
}
void VulkanUniformBuffer::SetData(const void* data, uint32_t size, uint32_t offset) {
    auto& bytes = m_Data;
    if (!data || offset > bytes.size() || size > bytes.size() - offset) throw std::out_of_range("Uniform upload exceeds capacity");
    if (std::memcmp(bytes.data() + offset, data, size) == 0 && m_Device->Uniforms[m_Binding].size() == bytes.size())
        return;
    std::memcpy(bytes.data() + offset, data, size);
    m_Device->Uniforms.at(m_Binding) = bytes;
    ++m_Device->UniformRevisions[m_Binding];
}

VulkanTexture2D::VulkanTexture2D(uint32_t width, uint32_t height, bool nearest)
    : m_Device(VulkanDevice::Current()) {
    if (nearest) {
        // Full-screen passes clamp: the source region covers the whole target,
        // and edge clamping keeps 1:1 copies from bleeding neighbouring data.
        TextureSampling sampling;
        sampling.Filter = TextureFilterMode::Nearest;
        sampling.WrapU = sampling.WrapV = TextureWrapMode::Clamp;
        m_Image = m_Device->Image(width, height, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT, 1, sampling);
    } else {
        m_Image = m_Device->Image(width, height, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    }
    m_ProfileBytes = uint64_t(width) * height * 4;
    ProfileResourceTracker::Get().Texture(1, static_cast<int64_t>(m_ProfileBytes));
}
VulkanTexture2D::VulkanTexture2D(const std::filesystem::path& path) : m_Device(VulkanDevice::Current()), m_Path(path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    auto size = input ? static_cast<std::streamoff>(input.tellg()) : -1;
    if (size <= 0 || size > INT_MAX) return;
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    input.seekg(0);
    if (input.read(reinterpret_cast<char*>(bytes.data()), size)) Load(bytes.data(), bytes.size());
}
VulkanTexture2D::VulkanTexture2D(const void* encoded, size_t size, const std::filesystem::path& path)
    : m_Device(VulkanDevice::Current()), m_Path(path) { Load(encoded, size); }
void VulkanTexture2D::Load(const void* encoded, size_t size) {
    if (!encoded || !size) return;
    auto bytes = std::span(static_cast<const uint8_t*>(encoded), size);
    if (IsTextureArtifact(bytes)) {
        TextureArtifactView artifact; std::string error;
        if (!ParseTextureArtifact(bytes, artifact, error)) { TC_Core_Error("Vulkan texture: {0}", error); return; }
        m_Image = m_Device->Image(artifact.Width, artifact.Height,
            artifact.Format == TextureArtifactFormat::RGBA32F ? VK_FORMAT_R32G32B32A32_SFLOAT
                : (artifact.SRGB ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM),
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
            static_cast<uint32_t>(artifact.Mips.size()), artifact.Sampling);
        for (uint32_t i = 0; i < artifact.Mips.size(); ++i) {
            const auto& mip = artifact.Mips[i];
            std::vector<uint8_t> decoded;
            if (artifact.Format != TextureArtifactFormat::RGBA8 && artifact.Format != TextureArtifactFormat::RGBA32F) {
                if (!DecompressTextureMip(mip, artifact.Format, decoded, error)) throw std::runtime_error(error);
                Upload(i, decoded.data(), decoded.size());
            } else Upload(i, mip.Bytes.data(), mip.Bytes.size());
            m_ProfileBytes += uint64_t(mip.Width) * mip.Height * (artifact.Format == TextureArtifactFormat::RGBA32F ? 16 : 4);
        }
    } else {
        if (size > INT_MAX) return;
        int width = 0, height = 0;
        // A prior heightmap decode can leave a thread override that masks the global flag.
        stbi_set_flip_vertically_on_load_thread(1);
        auto pixels = std::unique_ptr<stbi_uc, decltype(&stbi_image_free)>(
            stbi_load_from_memory(bytes.data(), static_cast<int>(size), &width, &height, nullptr, STBI_rgb_alpha), stbi_image_free);
        if (!pixels || width <= 0 || height <= 0) return;
        m_Image = m_Device->Image(width, height, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        m_ProfileBytes = uint64_t(width) * height * 4;
        Upload(0, pixels.get(), static_cast<size_t>(m_ProfileBytes));
    }
    ProfileResourceTracker::Get().Texture(1, static_cast<int64_t>(m_ProfileBytes));
}
VulkanTexture2D::~VulkanTexture2D() {
    // A texture may still occur in an ImGui draw list or in recorded descriptors.
    // UI destruction happens between frames; recorded engine draws retain images.
    // Defer both the ImGui descriptor and the image: ImGui platform windows sample
    // through the descriptor without retaining the image.
    if (m_UI || m_Image) {
        m_Device->DeferRelease([device = m_Device->Device, pool = m_Device->ImGuiPool,
                                   set = m_UI, image = std::move(m_Image)]() mutable {
            if (set) vkFreeDescriptorSets(device, pool, 1, &set);
            image.reset();
        });
        m_UI = VK_NULL_HANDLE;
    }
    for (auto& texture : m_Device->Textures) if (texture == this) texture = nullptr;
    if (m_ProfileBytes) ProfileResourceTracker::Get().Texture(-1, -static_cast<int64_t>(m_ProfileBytes));
}
uint32_t VulkanTexture2D::GetRendererID() const { throw std::logic_error("Vulkan textures have no OpenGL renderer ID; use GetUITextureID"); }
uintptr_t VulkanTexture2D::GetUITextureID() const {
    if (!m_Image) return 0;
    if (!m_UI) m_UI = ImGui_ImplVulkan_AddTexture(m_Image->Sampler, m_Image->View, VK_IMAGE_LAYOUT_GENERAL);
    return reinterpret_cast<uintptr_t>(m_UI);
}
void VulkanTexture2D::Upload(uint32_t level, const void* data, size_t size) {
    m_Device->EndGraphicsPass(); // transfer commands are invalid inside a render pass
    const uint32_t width = std::max(1u, m_Image->Width >> level), height = std::max(1u, m_Image->Height >> level);
    const uint32_t texelSize = m_Image->Format == VK_FORMAT_R32G32B32A32_SFLOAT ? 16 : 4;
    if (!data || size != uint64_t(width) * height * texelSize) throw std::invalid_argument("Invalid RGBA texture payload");
    auto staging = m_Device->Upload(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, data, texelSize);
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = staging.Offset;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1}; copy.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(m_Device->Commands(), staging.Buffer, m_Image->Image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
    m_Device->Keep(m_Image);
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
}
void VulkanTexture2D::SetData(const void* data, uint32_t size) {
        MarkContentChanged();
    if (!m_Image) throw std::logic_error("Texture has no storage");
    Upload(0, data, size);
}
void VulkanTexture2D::Bind(uint32_t slot) const {
    if (slot >= m_Device->Textures.size()) throw std::out_of_range("Texture slot out of range");
    m_Device->Textures[slot] = this;
    m_Device->TextureArrays[slot] = nullptr;
    m_Device->SampledAttachments[slot].reset();
}

namespace {
    uint32_t ComputeVkArrayMips(uint32_t width, uint32_t height) {
        uint32_t levels = 1, dim = std::max(width, height);
        while (dim > 1) { dim >>= 1; ++levels; }
        return levels;
    }
}

bool VulkanTexture2DArray::Allocate(uint32_t width, uint32_t height, uint32_t layers, VkFormat format) {
    if (!m_Device || !width || !height || !layers) return false;
    uint32_t mips = ComputeVkArrayMips(width, height);
    if (mips > 1) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(m_Device->PhysicalDevice, format, &props);
        constexpr VkFormatFeatureFlags blitFlags = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT
            | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((props.optimalTilingFeatures & blitFlags) != blitFlags)
            mips = 1;
    }
    TextureSampling sampling{};
    m_Image = m_Device->Image(width, height, format,
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, mips, sampling, VK_SAMPLE_COUNT_1_BIT, layers, true);
    if (!m_Image) return false;
    uint64_t bytes = 0;
    for (uint32_t lv = 0; lv < mips; ++lv)
        bytes += uint64_t(std::max(1u, width >> lv)) * std::max(1u, height >> lv) * layers * 4ULL;
    m_ProfileBytes = bytes;
    ProfileResourceTracker::Get().Texture(1, static_cast<int64_t>(m_ProfileBytes));
    return true;
}

VulkanTexture2DArray::VulkanTexture2DArray(uint32_t width, uint32_t height, uint32_t layers, bool srgb)
    : m_Device(VulkanDevice::Current()) {
    Allocate(width, height, layers, srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM);
}

VulkanTexture2DArray::VulkanTexture2DArray(const VulkanTexture2D& atlas, uint32_t cols, uint32_t rows, bool srgb)
    : m_Device(VulkanDevice::Current()) {
    if (!atlas.IsLoaded() || !atlas.NativeImage() || !cols || !rows) return;
    const auto& src = atlas.NativeImage();
    if (src->Width % cols != 0 || src->Height % rows != 0) return;
    if (src->Format != VK_FORMAT_R8G8B8A8_UNORM && src->Format != VK_FORMAT_R8G8B8A8_SRGB) return;
    const uint32_t tileW = src->Width / cols;
    const uint32_t tileH = src->Height / rows;
    const uint32_t layers = cols * rows;
    (void)srgb;
    if (!Allocate(tileW, tileH, layers, src->Format)) return;
    m_Device->EndGraphicsPass();
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    std::vector<VkImageCopy> regions(layers);
    for (uint32_t i = 0; i < layers; ++i) {
        auto& r = regions[i];
        r.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        r.srcOffset = { int32_t((i % cols) * tileW), int32_t((i / cols) * tileH), 0 };
        r.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, i, 1 };
        r.dstOffset = { 0, 0, 0 };
        r.extent = { tileW, tileH, 1 };
    }
    vkCmdCopyImage(m_Device->Commands(), src->Image, VK_IMAGE_LAYOUT_GENERAL,
        m_Image->Image, VK_IMAGE_LAYOUT_GENERAL, layers, regions.data());
    m_Device->Keep(src);
    m_Device->Keep(m_Image);
    GenerateMips();
}

VulkanTexture2DArray::~VulkanTexture2DArray() {
    if (m_Image) {
        m_Device->DeferRelease([image = std::move(m_Image)]() mutable { image.reset(); });
    }
    if (m_Device) {
        for (auto& slot : m_Device->TextureArrays)
            if (slot == this) slot = nullptr;
    }
    if (m_ProfileBytes) ProfileResourceTracker::Get().Texture(-1, -static_cast<int64_t>(m_ProfileBytes));
}

uint32_t VulkanTexture2DArray::GetRendererID() const {
    throw std::logic_error("Vulkan texture arrays have no OpenGL renderer ID");
}

void VulkanTexture2DArray::SetLayerData(uint32_t layer, const void* rgbaData, uint32_t size) {
    if (!m_Image || !rgbaData || layer >= m_Image->Layers) return;
    const uint64_t expected = uint64_t(m_Image->Width) * m_Image->Height * 4ULL;
    if (size != expected) return;
    m_Device->EndGraphicsPass();
    auto staging = m_Device->Upload(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, rgbaData, 4);
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = staging.Offset;
    copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1 };
    copy.imageExtent = { m_Image->Width, m_Image->Height, 1 };
    vkCmdCopyBufferToImage(m_Device->Commands(), staging.Buffer, m_Image->Image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
    m_Device->Keep(m_Image);
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
}

void VulkanTexture2DArray::GenerateMips() {
    if (!m_Image) return;
    m_Device->EndGraphicsPass();
    if (m_Image->Mips > 1) {
        VkCommandBuffer cmd = m_Device->Commands();
        int32_t mipW = static_cast<int32_t>(m_Image->Width);
        int32_t mipH = static_cast<int32_t>(m_Image->Height);
        for (uint32_t level = 1; level < m_Image->Mips; ++level) {
            m_Device->ScopedBarrier(
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT);
            const int32_t nextW = std::max(1, mipW >> 1);
            const int32_t nextH = std::max(1, mipH >> 1);
            VkImageBlit blit{};
            blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, m_Image->Layers };
            blit.srcOffsets[0] = { 0, 0, 0 };
            blit.srcOffsets[1] = { mipW, mipH, 1 };
            blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level, 0, m_Image->Layers };
            blit.dstOffsets[0] = { 0, 0, 0 };
            blit.dstOffsets[1] = { nextW, nextH, 1 };
            vkCmdBlitImage(cmd, m_Image->Image, VK_IMAGE_LAYOUT_GENERAL,
                m_Image->Image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR);
            mipW = nextW;
            mipH = nextH;
        }
        m_Device->Keep(m_Image);
    }
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT);
}

void VulkanTexture2DArray::Bind(uint32_t slot) const {
    if (slot >= m_Device->TextureArrays.size()) throw std::out_of_range("Texture array slot out of range");
    m_Device->TextureArrays[slot] = this;
    m_Device->Textures[slot] = nullptr;
    m_Device->SampledAttachments[slot].reset();
}

VulkanPassCompatibility VulkanPassCompatibility::From(const VkRenderPassCreateInfo& info) {
    if (info.pNext || info.flags || info.subpassCount != 1 || !info.pSubpasses || info.dependencyCount)
        throw std::invalid_argument("Unsupported render pass compatibility topology");
    const auto& pass = info.pSubpasses[0];
    if (pass.flags || pass.pipelineBindPoint != VK_PIPELINE_BIND_POINT_GRAPHICS
        || pass.inputAttachmentCount || pass.preserveAttachmentCount
        || pass.colorAttachmentCount > 4 || (pass.colorAttachmentCount && !pass.pColorAttachments))
        throw std::invalid_argument("Unsupported subpass compatibility topology");
    VulkanPassCompatibility key;
    key.ColorCount = pass.colorAttachmentCount;
    // Vulkan 1.0 has no resolve count: a non-null resolve array covers every
    // color attachment, and no resolve array means a single-sample pass.
    key.ResolveCount = pass.pResolveAttachments ? key.ColorCount : 0;
    // Canonical attachment order: color targets, their resolve copies, depth.
    const uint32_t expected = key.ColorCount + key.ResolveCount + (pass.pDepthStencilAttachment ? 1u : 0u);
    if (info.attachmentCount != expected || (expected && !info.pAttachments))
        throw std::invalid_argument("Unsupported render pass attachment topology");
    auto reference = [&](const VkAttachmentReference& ref, uint32_t expectedIndex) -> const VkAttachmentDescription& {
        if (ref.attachment != expectedIndex || ref.layout != VK_IMAGE_LAYOUT_GENERAL)
            throw std::invalid_argument("Unsupported render pass attachment reference");
        const auto& attachment = info.pAttachments[ref.attachment];
        if (attachment.flags) throw std::invalid_argument("Unsupported render pass attachment flags");
        return attachment;
    };
    // The sample count comes from the attachments themselves; every attachment a
    // subpass touches has to agree on it, and resolve targets stay single-sample.
    for (uint32_t i = 0; i < key.ColorCount; ++i) {
        const auto& attachment = reference(pass.pColorAttachments[i], i);
        if (!i) key.Samples = attachment.samples;
        else if (attachment.samples != key.Samples)
            throw std::invalid_argument("Mismatched color attachment sample counts");
        key.Colors[i] = attachment.format;
    }
    if (key.Samples == VK_SAMPLE_COUNT_1_BIT && key.ResolveCount)
        throw std::invalid_argument("Resolve attachments require a multisampled color attachment");
    for (uint32_t i = 0; i < key.ResolveCount; ++i) {
        const auto& attachment = reference(pass.pResolveAttachments[i], key.ColorCount + i);
        if (attachment.samples != VK_SAMPLE_COUNT_1_BIT)
            throw std::invalid_argument("A resolve attachment must be single-sampled");
        if (attachment.format != key.Colors[i])
            throw std::invalid_argument("A resolve attachment must match its color attachment format");
        key.Resolves[i] = attachment.format;
    }
    if (pass.pDepthStencilAttachment) {
        const auto& attachment = reference(*pass.pDepthStencilAttachment, key.ColorCount + key.ResolveCount);
        if (key.ColorCount == 0) key.Samples = attachment.samples;
        else if (attachment.samples != key.Samples)
            throw std::invalid_argument("Mismatched depth attachment sample count");
        key.Depth = attachment.format;
    }
    return key;
}

VulkanPassCompatibility VulkanPassCompatibility::From(const VkRenderPassCreateInfo2& info) {
    if (info.pNext || info.flags || info.subpassCount != 1 || !info.pSubpasses || info.dependencyCount || info.correlatedViewMaskCount)
        throw std::invalid_argument("Unsupported render pass compatibility topology");
    const auto& pass = info.pSubpasses[0];
    if (pass.flags || pass.pipelineBindPoint != VK_PIPELINE_BIND_POINT_GRAPHICS || pass.viewMask
        || pass.inputAttachmentCount || pass.preserveAttachmentCount
        || pass.colorAttachmentCount > 4 || (pass.colorAttachmentCount && !pass.pColorAttachments))
        throw std::invalid_argument("Unsupported subpass compatibility topology");
    const VkSubpassDescriptionDepthStencilResolve* depthResolve = nullptr;
    for (const auto* next = static_cast<const VkBaseInStructure*>(pass.pNext); next; next = next->pNext) {
        if (next->sType == VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE && !depthResolve)
            depthResolve = reinterpret_cast<const VkSubpassDescriptionDepthStencilResolve*>(next);
        else
            throw std::invalid_argument("Unsupported subpass extension in render pass compatibility");
    }
    const bool hasDepthResolve = depthResolve && depthResolve->pDepthStencilResolveAttachment;
    if (hasDepthResolve && !pass.pDepthStencilAttachment)
        throw std::invalid_argument("Depth resolve attachment requires a depth attachment");
    VulkanPassCompatibility key;
    key.ColorCount = pass.colorAttachmentCount;
    key.ResolveCount = pass.pResolveAttachments ? key.ColorCount : 0;
    const uint32_t expected = key.ColorCount + key.ResolveCount
        + (pass.pDepthStencilAttachment ? 1u : 0u) + (hasDepthResolve ? 1u : 0u);
    if (info.attachmentCount != expected || (expected && !info.pAttachments))
        throw std::invalid_argument("Unsupported render pass attachment topology");
    auto reference = [&](const VkAttachmentReference2& ref, uint32_t expectedIndex) -> const VkAttachmentDescription2& {
        if (ref.pNext || ref.attachment != expectedIndex || ref.layout != VK_IMAGE_LAYOUT_GENERAL)
            throw std::invalid_argument("Unsupported render pass attachment reference");
        const auto& attachment = info.pAttachments[ref.attachment];
        if (attachment.pNext || attachment.flags)
            throw std::invalid_argument("Unsupported render pass attachment flags");
        return attachment;
    };
    for (uint32_t i = 0; i < key.ColorCount; ++i) {
        const auto& attachment = reference(pass.pColorAttachments[i], i);
        if (!i) key.Samples = attachment.samples;
        else if (attachment.samples != key.Samples)
            throw std::invalid_argument("Mismatched color attachment sample counts");
        key.Colors[i] = attachment.format;
    }
    if (key.Samples == VK_SAMPLE_COUNT_1_BIT && key.ResolveCount)
        throw std::invalid_argument("Resolve attachments require a multisampled color attachment");
    for (uint32_t i = 0; i < key.ResolveCount; ++i) {
        const auto& attachment = reference(pass.pResolveAttachments[i], key.ColorCount + i);
        if (attachment.samples != VK_SAMPLE_COUNT_1_BIT)
            throw std::invalid_argument("A resolve attachment must be single-sampled");
        if (attachment.format != key.Colors[i])
            throw std::invalid_argument("A resolve attachment must match its color attachment format");
        key.Resolves[i] = attachment.format;
    }
    if (pass.pDepthStencilAttachment) {
        const auto& attachment = reference(*pass.pDepthStencilAttachment, key.ColorCount + key.ResolveCount);
        if (key.ColorCount == 0) key.Samples = attachment.samples;
        else if (attachment.samples != key.Samples)
            throw std::invalid_argument("Mismatched depth attachment sample count");
        key.Depth = attachment.format;
    }
    if (hasDepthResolve) {
        if (key.Samples == VK_SAMPLE_COUNT_1_BIT)
            throw std::invalid_argument("Depth resolve attachment requires a multisampled depth attachment");
        if (depthResolve->depthResolveMode == VK_RESOLVE_MODE_NONE)
            throw std::invalid_argument("Depth resolve attachment requires a depth resolve mode");
        const auto& attachment = reference(*depthResolve->pDepthStencilResolveAttachment,
            key.ColorCount + key.ResolveCount + 1);
        if (attachment.samples != VK_SAMPLE_COUNT_1_BIT)
            throw std::invalid_argument("A depth resolve attachment must be single-sampled");
        if (attachment.format != key.Depth)
            throw std::invalid_argument("A depth resolve attachment must match its depth attachment format");
        key.DepthResolve = attachment.format;
    }
    return key;
}

VulkanFramebuffer::VulkanFramebuffer(const FramebufferSpecification& spec)
    : m_Device(VulkanDevice::Current()), m_Spec(spec) {
    try { Create(); } catch (...) { m_Device->DrainForDestruction(); Destroy(); throw; }
}
VulkanFramebuffer::~VulkanFramebuffer() {
    if (m_Device->Target == this) m_Device->Target = nullptr;
    if (m_Device->DefaultTarget == this) m_Device->DefaultTarget = nullptr;
    Destroy();
}
void VulkanFramebuffer::Create() {
    if (!m_Spec.Width || !m_Spec.Height || m_Spec.Width > MaxFramebufferSize || m_Spec.Height > MaxFramebufferSize)
        throw std::invalid_argument("Invalid framebuffer extent");
    if (!m_Spec.Samples) m_Spec.Samples = 1;
    if ((m_Spec.Samples & (m_Spec.Samples - 1)) != 0 || m_Spec.Samples > VK_SAMPLE_COUNT_64_BIT)
        throw std::invalid_argument("Vulkan framebuffer sample count must be a power of two up to 64");
    const bool multisample = m_Spec.Samples > 1;
    const VkSampleCountFlagBits sampleCount = static_cast<VkSampleCountFlagBits>(m_Spec.Samples);
    bool hasDepth = false;
    for (auto attachment : m_Spec.Attachments.Attachments) {
        if (attachment.TextureFormat == FramebufferTextureFormat::DEPTH32F
            || attachment.TextureFormat == FramebufferTextureFormat::DEPTH24STENCIL8)
            hasDepth = true;
        // Vulkan cannot multisample integer formats, and the engine's picking
        // attachment is integer, so a multisampled target cannot offer one.
        if (multisample && attachment.TextureFormat == FramebufferTextureFormat::RED_INTEGER)
            throw std::invalid_argument("A multisampled Vulkan framebuffer cannot contain an integer attachment");
    }
    if (multisample) {
        const auto& limits = m_Device->Properties.limits;
        if (!(limits.framebufferColorSampleCounts & sampleCount))
            throw std::invalid_argument("The Vulkan device does not support the requested color sample count");
        if (hasDepth && !(limits.framebufferDepthSampleCounts & sampleCount))
            throw std::invalid_argument("The Vulkan device does not support the requested depth sample count");
    }
    // Single-sample depth is always sampleable; when multisampling is enabled,
    // `m_MultisampleDepth` receives rasterized samples and resolves into
    // `m_Depth` via Vulkan 1.2 depth-stencil resolve at subpass end.
    const VkImageUsageFlags resolvedDepthUsage =
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    for (auto attachment : m_Spec.Attachments.Attachments) {
        if (attachment.TextureFormat == FramebufferTextureFormat::DEPTH32F) {
            if (m_Depth) throw std::invalid_argument("Duplicate depth attachment");
            TextureSampling sampling;
            sampling.Filter = TextureFilterMode::Nearest;
            sampling.WrapU = sampling.WrapV = TextureWrapMode::Clamp;
            m_Depth = m_Device->Image(m_Spec.Width, m_Spec.Height, VK_FORMAT_D32_SFLOAT,
                resolvedDepthUsage, VK_IMAGE_ASPECT_DEPTH_BIT, 1, sampling);
            if (multisample)
                m_MultisampleDepth = m_Device->Image(m_Spec.Width, m_Spec.Height, VK_FORMAT_D32_SFLOAT,
                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, 1, {}, sampleCount);
        } else if (attachment.TextureFormat == FramebufferTextureFormat::DEPTH24STENCIL8) {
            if (m_Depth) throw std::invalid_argument("Duplicate depth attachment");
            const VkFormat depthFormat = m_Device->DepthFormat();
            m_Depth = m_Device->Image(m_Spec.Width, m_Spec.Height, depthFormat,
                resolvedDepthUsage, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
            if (multisample)
                m_MultisampleDepth = m_Device->Image(m_Spec.Width, m_Spec.Height, depthFormat,
                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 1, {}, sampleCount);
        } else {
            VkFormat format;
            switch (attachment.TextureFormat) {
                case FramebufferTextureFormat::RGBA8: format = VK_FORMAT_R8G8B8A8_UNORM; break;
                case FramebufferTextureFormat::RED_INTEGER: format = VK_FORMAT_R32_SINT; break;
                case FramebufferTextureFormat::RGBA16F: format = VK_FORMAT_R16G16B16A16_SFLOAT; break;
                case FramebufferTextureFormat::RG16F: format = VK_FORMAT_R16G16_SFLOAT; break;
                default: throw std::invalid_argument("Unsupported framebuffer format");
            }
            // The single-sample copy is the image the engine samples and reads
            // back; the multisampled target only feeds the resolve.
            m_Colors.push_back(m_Device->Image(m_Spec.Width, m_Spec.Height, format,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT));
            if (multisample)
                m_MultisampleColors.push_back(m_Device->Image(m_Spec.Width, m_Spec.Height, format,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT, 1, {}, sampleCount));
        }
    }
    if (m_Colors.size() > m_Device->Properties.limits.maxColorAttachments) throw std::invalid_argument("Too many framebuffer attachments");
    std::vector<VkImageView> views;
    if (multisample && m_Depth) {
        // Use Vulkan 1.2 vkCreateRenderPass2 + depth-stencil resolve so the
        // multisampled depth target resolves into sampleable single-sample `m_Depth`.
        std::vector<VkAttachmentDescription2> attachments;
        std::vector<VkAttachmentReference2> references;
        std::vector<VkAttachmentReference2> resolves;
        for (size_t i = 0; i < m_Colors.size(); ++i) {
            const auto& target = m_MultisampleColors[i];
            VkAttachmentDescription2 desc{VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2};
            desc.format = target->Format; desc.samples = sampleCount;
            desc.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; desc.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            desc.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            desc.initialLayout = desc.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
            VkAttachmentReference2 ref{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
            ref.attachment = static_cast<uint32_t>(attachments.size()); ref.layout = VK_IMAGE_LAYOUT_GENERAL;
            references.push_back(ref); attachments.push_back(desc); views.push_back(target->View);
        }
        for (auto& color : m_Colors) {
            VkAttachmentDescription2 desc{VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2};
            desc.format = color->Format; desc.samples = VK_SAMPLE_COUNT_1_BIT;
            desc.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; desc.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            desc.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            desc.initialLayout = desc.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
            VkAttachmentReference2 ref{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
            ref.attachment = static_cast<uint32_t>(attachments.size()); ref.layout = VK_IMAGE_LAYOUT_GENERAL;
            resolves.push_back(ref); attachments.push_back(desc); views.push_back(color->View);
        }
        VkAttachmentReference2 depthRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
        depthRef.attachment = static_cast<uint32_t>(attachments.size()); depthRef.layout = VK_IMAGE_LAYOUT_GENERAL;
        VkAttachmentDescription2 depthDesc{VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2};
        depthDesc.format = m_MultisampleDepth->Format; depthDesc.samples = sampleCount;
        depthDesc.loadOp = depthDesc.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        depthDesc.storeOp = depthDesc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
        depthDesc.initialLayout = depthDesc.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
        attachments.push_back(depthDesc); views.push_back(m_MultisampleDepth->View);

        const bool hasStencil = (m_Depth->Aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
        const VkResolveModeFlagBits stencilMode = (hasStencil
            && (m_Device->DepthStencilResolveProperties.supportedStencilResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT))
            ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT : VK_RESOLVE_MODE_NONE;
        VkAttachmentReference2 depthResolveRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
        depthResolveRef.attachment = static_cast<uint32_t>(attachments.size()); depthResolveRef.layout = VK_IMAGE_LAYOUT_GENERAL;
        VkAttachmentDescription2 depthResolveDesc{VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2};
        depthResolveDesc.format = m_Depth->Format; depthResolveDesc.samples = VK_SAMPLE_COUNT_1_BIT;
        depthResolveDesc.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; depthResolveDesc.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depthResolveDesc.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depthResolveDesc.stencilStoreOp = stencilMode != VK_RESOLVE_MODE_NONE
            ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depthResolveDesc.initialLayout = depthResolveDesc.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
        attachments.push_back(depthResolveDesc); views.push_back(m_Depth->View);

        VkSubpassDescriptionDepthStencilResolve dsResolve{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE};
        dsResolve.depthResolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
        dsResolve.stencilResolveMode = stencilMode;
        dsResolve.pDepthStencilResolveAttachment = &depthResolveRef;

        VkSubpassDescription2 subpass{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};
        subpass.pNext = &dsResolve;
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = static_cast<uint32_t>(references.size());
        subpass.pColorAttachments = references.empty() ? nullptr : references.data();
        subpass.pResolveAttachments = resolves.empty() ? nullptr : resolves.data();
        subpass.pDepthStencilAttachment = &depthRef;

        VkRenderPassCreateInfo2 create2{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
        create2.attachmentCount = static_cast<uint32_t>(attachments.size());
        create2.pAttachments = attachments.data();
        create2.subpassCount = 1;
        create2.pSubpasses = &subpass;
        m_Compatibility = VulkanPassCompatibility::From(create2);
        VulkanCheck(vkCreateRenderPass2(m_Device->Device, &create2, nullptr, &m_RenderPass), "Create render pass2");
    } else {
        std::vector<VkAttachmentDescription> attachments;
        std::vector<VkAttachmentReference> references;
        std::vector<VkAttachmentReference> resolves;
        // Canonical order: color targets, their resolve copies, then depth.
        for (size_t i = 0; i < m_Colors.size(); ++i) {
            const auto& target = multisample ? m_MultisampleColors[i] : m_Colors[i];
            VkAttachmentDescription desc{}; desc.format = target->Format;
            desc.samples = multisample ? sampleCount : VK_SAMPLE_COUNT_1_BIT;
            desc.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; desc.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            desc.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            desc.initialLayout = desc.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
            references.push_back({static_cast<uint32_t>(attachments.size()), VK_IMAGE_LAYOUT_GENERAL});
            attachments.push_back(desc); views.push_back(target->View);
        }
        if (multisample) {
            for (auto& color : m_Colors) {
                VkAttachmentDescription desc{}; desc.format = color->Format; desc.samples = VK_SAMPLE_COUNT_1_BIT;
                // A resolve target starts empty; the pass writes the resolved value.
                desc.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; desc.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                desc.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                desc.initialLayout = desc.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
                resolves.push_back({static_cast<uint32_t>(attachments.size()), VK_IMAGE_LAYOUT_GENERAL});
                attachments.push_back(desc); views.push_back(color->View);
            }
        }
        VkAttachmentReference depth{};
        if (m_Depth) {
            depth = {static_cast<uint32_t>(attachments.size()), VK_IMAGE_LAYOUT_GENERAL};
            VkAttachmentDescription desc{}; desc.format = m_Depth->Format;
            desc.samples = VK_SAMPLE_COUNT_1_BIT;
            desc.loadOp = desc.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            desc.storeOp = desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
            desc.initialLayout = desc.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
            attachments.push_back(desc); views.push_back(m_Depth->View);
        }
        VkSubpassDescription subpass{}; subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = static_cast<uint32_t>(references.size());
        subpass.pColorAttachments = references.empty() ? nullptr : references.data();
        if (multisample && !resolves.empty()) {
            subpass.pResolveAttachments = resolves.data();
        }
        subpass.pDepthStencilAttachment = m_Depth ? &depth : nullptr;
        VkRenderPassCreateInfo create{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        create.attachmentCount = static_cast<uint32_t>(attachments.size()); create.pAttachments = attachments.data();
        create.subpassCount = 1; create.pSubpasses = &subpass;
        m_Compatibility = VulkanPassCompatibility::From(create);
        VulkanCheck(vkCreateRenderPass(m_Device->Device, &create, nullptr, &m_RenderPass), "Create render pass");
    }
    VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer.renderPass = m_RenderPass; framebuffer.attachmentCount = static_cast<uint32_t>(views.size());
    framebuffer.pAttachments = views.data(); framebuffer.width = m_Spec.Width; framebuffer.height = m_Spec.Height; framebuffer.layers = 1;
    VulkanCheck(vkCreateFramebuffer(m_Device->Device, &framebuffer, nullptr, &m_Framebuffer), "Create framebuffer");
    m_UI.resize(m_Colors.size());
    // Include resolve images, multisample allocations and device alignment.
    m_ProfileBytes = 0;
    for (const auto& image : m_Colors) m_ProfileBytes += image->AllocationBytes;
    for (const auto& image : m_MultisampleColors) m_ProfileBytes += image->AllocationBytes;
    if (m_Depth) m_ProfileBytes += m_Depth->AllocationBytes;
    if (m_MultisampleDepth) m_ProfileBytes += m_MultisampleDepth->AllocationBytes;
    ProfileResourceTracker::Get().Framebuffer(1, static_cast<int64_t>(m_ProfileBytes));
    Clear({0, 0, 0, 0});
}
void VulkanFramebuffer::Destroy() {
    // A pass recorded on this target must end before its framebuffer is retired.
    m_Device->EndGraphicsPass();
    for (auto& attachment : m_Device->SampledAttachments)
        if (attachment == m_Depth || attachment == m_ColorMipChain || std::find(m_Colors.begin(), m_Colors.end(), attachment) != m_Colors.end()) attachment.reset();
    struct Retired {
        std::vector<VkDescriptorSet> UI;
        VkFramebuffer Framebuffer = VK_NULL_HANDLE;
        VkRenderPass RenderPass = VK_NULL_HANDLE;
        std::vector<std::shared_ptr<void>> Objects;
    };
    auto retired = std::make_shared<Retired>();
    retired->UI = std::move(m_UI);
    retired->Framebuffer = m_Framebuffer;
    retired->RenderPass = m_RenderPass;
    for (auto& slot : m_ReadbackRing) if (slot.Buffer) retired->Objects.push_back(std::move(slot.Buffer));
    if (m_SyncReadbackBuffer) retired->Objects.push_back(std::move(m_SyncReadbackBuffer));
    for (auto& color : m_Colors) retired->Objects.push_back(std::move(color));
    for (auto& color : m_MultisampleColors) retired->Objects.push_back(std::move(color));
    if (m_Depth) retired->Objects.push_back(std::move(m_Depth));
    if (m_MultisampleDepth) retired->Objects.push_back(std::move(m_MultisampleDepth));
    if (m_ColorMipChain) retired->Objects.push_back(std::move(m_ColorMipChain));
    if (retired->Framebuffer || retired->RenderPass || !retired->UI.empty() || !retired->Objects.empty())
        m_Device->DeferRelease([device = m_Device->Device, pool = m_Device->ImGuiPool, retired]() {
            for (auto descriptor : retired->UI) if (descriptor) vkFreeDescriptorSets(device, pool, 1, &descriptor);
            if (retired->Framebuffer) vkDestroyFramebuffer(device, retired->Framebuffer, nullptr);
            if (retired->RenderPass) vkDestroyRenderPass(device, retired->RenderPass, nullptr);
            retired->Objects.clear();
        });
    for (auto& slot : m_ReadbackRing) slot = {};
    m_ReadbackCursor = 0;
    m_SyncReadbackBuffer.reset();
    m_UI.clear();
    m_Framebuffer = VK_NULL_HANDLE; m_RenderPass = VK_NULL_HANDLE;
    m_ColorMipChain.reset();
    m_Colors.clear(); m_MultisampleColors.clear(); m_Depth.reset(); m_MultisampleDepth.reset();
    if (m_ProfileBytes) ProfileResourceTracker::Get().Framebuffer(-1, -static_cast<int64_t>(m_ProfileBytes));
    m_ProfileBytes = 0;
}
void VulkanFramebuffer::Bind() {
    m_Device->Target = this;
    m_Device->Viewport = {0, 0, float(m_Spec.Width), float(m_Spec.Height), 0, 1};
}
void VulkanFramebuffer::PresentToWindow(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    m_Device->EndGraphicsPass(); // transfer commands are invalid inside a render pass
    auto* target = m_Device->DefaultTarget;
    target->Bind();
    target->Clear({0.f, 0.f, 0.f, 1.f});
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT
            | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT
            | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageBlit rect{};
    rect.srcSubresource = rect.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    rect.srcOffsets[1] = {int32_t(m_Spec.Width), int32_t(m_Spec.Height), 1};
    rect.dstOffsets[0] = {int32_t(x), int32_t(y), 0};
    rect.dstOffsets[1] = {int32_t(x+w), int32_t(y+h), 1};
    vkCmdBlitImage(m_Device->Commands(), m_Colors.front()->Image, VK_IMAGE_LAYOUT_GENERAL,
        target->Colors().front()->Image, VK_IMAGE_LAYOUT_GENERAL, 1, &rect, VK_FILTER_NEAREST);
    m_Device->ScopedBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
}
void VulkanFramebuffer::Unbind() { m_Device->Target = m_Device->DefaultTarget; }
void VulkanFramebuffer::BindColorAttachment(uint32_t slot) const {
    BindColorAttachmentIndex(slot, 0);
}
void VulkanFramebuffer::BindColorAttachmentIndex(uint32_t slot, uint32_t attachmentIndex) const {
    m_Device->SampledAttachments.at(slot) = (attachmentIndex == 0 && m_ColorMipChain) ? m_ColorMipChain : m_Colors.at(attachmentIndex);
}
void VulkanFramebuffer::SetColorMipChain(const std::vector<Ref<Framebuffer>>& lowerLevels) {
    m_Device->EndGraphicsPass(); // transfer commands are invalid inside a render pass
    const auto levels = static_cast<uint32_t>(lowerLevels.size() + 1);
    if (!m_ColorMipChain || m_ColorMipChain->Mips != levels) {
        TextureSampling sampling;
        sampling.WrapV = TextureWrapMode::Clamp;
        m_ColorMipChain = m_Device->Image(m_Spec.Width, m_Spec.Height, VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, levels, sampling);
    }
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT
            | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT
            | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    for (uint32_t i = 0; i < levels; ++i) {
        const auto& source = i ? dynamic_cast<VulkanFramebuffer&>(*lowerLevels.at(i-1)).m_Colors.at(0) : m_Colors.at(0);
        VkImageCopy region{};
        region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1};
        region.extent = {source->Width, source->Height, 1};
        vkCmdCopyImage(m_Device->Commands(), source->Image, VK_IMAGE_LAYOUT_GENERAL, m_ColorMipChain->Image,
            VK_IMAGE_LAYOUT_GENERAL, 1, &region);
        m_Device->Keep(source);
    }
    m_Device->Keep(m_ColorMipChain);
    m_Device->ScopedBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
}
void VulkanFramebuffer::BindDepthAttachment(uint32_t slot) const {
    if (!m_Depth || !m_Depth->Sampler) throw std::logic_error("Framebuffer has no sampleable depth attachment");
    m_Device->SampledAttachments.at(slot) = m_Depth;
}
void VulkanFramebuffer::ClearDepth() {
    if (!m_Depth) return;
    if (m_Spec.Samples > 1) {
        // A multisampled attachment cannot be cleared with a transfer command, so
        // the clear runs inside the render pass that owns the attachment.
        m_Device->BeginGraphicsPass(*this);
        VkClearAttachment clear{};
        clear.aspectMask = m_Depth->Aspect;
        clear.clearValue.depthStencil = {1.0f, 0};
        VkClearRect rect{{{0, 0}, {m_Spec.Width, m_Spec.Height}}, 0, 1};
        vkCmdClearAttachments(m_Device->Commands(), 1, &clear, 1, &rect);
        m_Device->FinishDraw();
        return;
    }
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageSubresourceRange range{m_Depth->Aspect, 0, 1, 0, 1};
    VkClearDepthStencilValue value{1.0f, 0};
    vkCmdClearDepthStencilImage(m_Device->Commands(), m_Depth->Image, VK_IMAGE_LAYOUT_GENERAL, &value, 1, &range);
}
void VulkanFramebuffer::ClearDepthRect(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    if (!m_Depth || !width || !height || x >= m_Spec.Width || y >= m_Spec.Height) return;
    width = std::min(width, m_Spec.Width - x);
    height = std::min(height, m_Spec.Height - y);
    if (x == 0 && y == 0 && width == m_Spec.Width && height == m_Spec.Height) { ClearDepth(); return; }
    m_Device->BeginGraphicsPass(*this);
    VkClearAttachment attachment{};
    attachment.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    attachment.clearValue.depthStencil = {1.0f, 0};
    VkClearRect rect{{{static_cast<int32_t>(x), static_cast<int32_t>(y)}, {width, height}}, 0, 1};
    vkCmdClearAttachments(m_Device->Commands(), 1, &attachment, 1, &rect);
    m_Device->FinishDraw();
}
bool VulkanFramebuffer::Resize(uint32_t width, uint32_t height) {
    if (!width || !height || width > MaxFramebufferSize || height > MaxFramebufferSize) return false;
    if (width == m_Spec.Width && height == m_Spec.Height) return true;
    try {
        auto spec = m_Spec; spec.Width = width; spec.Height = height;
        // The old attachments retire through the deferred release queue when
        // `replacement` is destroyed, so resizing does not drain the queue.
        m_Device->EndGraphicsPass();
        VulkanFramebuffer replacement(spec);
        std::swap(m_Spec, replacement.m_Spec); std::swap(m_Colors, replacement.m_Colors);
        std::swap(m_MultisampleColors, replacement.m_MultisampleColors);
        std::swap(m_Depth, replacement.m_Depth); std::swap(m_MultisampleDepth, replacement.m_MultisampleDepth);
        std::swap(m_UI, replacement.m_UI);
        std::swap(m_RenderPass, replacement.m_RenderPass); std::swap(m_Framebuffer, replacement.m_Framebuffer);
        std::swap(m_Compatibility, replacement.m_Compatibility);
        std::swap(m_ProfileBytes, replacement.m_ProfileBytes);
        // Retire size-dependent objects with the old attachments. Reusing the
        // old mip chain at an unchanged mip count can copy past its old extent.
        std::swap(m_ColorMipChain, replacement.m_ColorMipChain);
        std::swap(m_ReadbackRing, replacement.m_ReadbackRing);
        std::swap(m_ReadbackCursor, replacement.m_ReadbackCursor);
        std::swap(m_SyncReadbackBuffer, replacement.m_SyncReadbackBuffer);
        return true;
    } catch (const GpuExecutionError&) { throw; }
    catch (const std::exception& e) { TC_Core_Error("Vulkan resize: {0}", e.what()); return false; }
}
void VulkanFramebuffer::BeginPass() {
    // Attachment/image hazards only. Static-buffer uploads and GPU culling
    // publish their vertex/indirect dependencies at their producer boundary.
    // Include shader reads for write-after-sample hazards on reused targets.
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = m_RenderPass; begin.framebuffer = m_Framebuffer;
    begin.renderArea.extent = {m_Spec.Width, m_Spec.Height};
    vkCmdBeginRenderPass(m_Device->Commands(), &begin, VK_SUBPASS_CONTENTS_INLINE);
}
void VulkanFramebuffer::Clear(const std::array<float, 4>& color) {
    if (m_Spec.Samples > 1) {
        // A multisampled attachment cannot be cleared with a transfer command, so
        // the clear runs inside the render pass that owns the attachment. The
        // resolve copies receive the cleared value when that pass ends.
        m_Device->BeginGraphicsPass(*this);
        std::vector<VkClearAttachment> clears;
        clears.reserve(m_MultisampleColors.size() + (m_Depth ? 1u : 0u));
        for (uint32_t i = 0; i < m_MultisampleColors.size(); ++i) {
            VkClearAttachment clear{};
            clear.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            clear.colorAttachment = i;
            std::copy(color.begin(), color.end(), clear.clearValue.color.float32);
            clears.push_back(clear);
        }
        if (m_Depth) {
            VkClearAttachment clear{};
            clear.aspectMask = m_Depth->Aspect;
            clear.clearValue.depthStencil = {1.0f, 0};
            clears.push_back(clear);
        }
        if (clears.empty()) return;
        VkClearRect rect{{{0, 0}, {m_Spec.Width, m_Spec.Height}}, 0, 1};
        vkCmdClearAttachments(m_Device->Commands(), static_cast<uint32_t>(clears.size()), clears.data(), 1, &rect);
        m_Device->FinishDraw();
        return;
    }
    m_Device->EndGraphicsPass(); // transfer commands are invalid inside a render pass
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    for (auto& image : m_Colors) {
        VkClearColorValue value{};
        if (image->Format == VK_FORMAT_R32_SINT) value.int32[0] = -1;
        else std::copy(color.begin(), color.end(), value.float32);
        vkCmdClearColorImage(m_Device->Commands(), image->Image, VK_IMAGE_LAYOUT_GENERAL, &value, 1, &range);
    }
    if (m_Depth) {
        range.aspectMask = m_Depth->Aspect;
        VkClearDepthStencilValue value{1.0f, 0};
        vkCmdClearDepthStencilImage(m_Device->Commands(), m_Depth->Image, VK_IMAGE_LAYOUT_GENERAL, &value, 1, &range);
    }
}
void VulkanFramebuffer::ClearAttachment(uint32_t attachment, int value) {
    auto& image = m_Colors.at(attachment);
    m_Device->BeginGraphicsPass(*this);
    VkClearAttachment clear{};
    clear.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    clear.colorAttachment = attachment;
    if (image->Format == VK_FORMAT_R32_SINT) clear.clearValue.color.int32[0] = value;
    else for (auto& component : clear.clearValue.color.float32) component = float(std::clamp(value, 0, 255)) / 255.0f;
    VkClearRect rect{{{0, 0}, {m_Spec.Width, m_Spec.Height}}, 0, 1};
    vkCmdClearAttachments(m_Device->Commands(), 1, &clear, 1, &rect);
    m_Device->Keep(image);
    m_Device->FinishDraw();
}
bool VulkanFramebuffer::RequestPixelReadback(uint32_t attachment, int x, int y,
    uint64_t sceneToken, uint64_t requestSeq) {
    if (attachment >= m_Colors.size() || x < 0 || y < 0 || uint32_t(x) >= m_Spec.Width || uint32_t(y) >= m_Spec.Height)
        return false;
    auto& image = m_Colors[attachment];
    if (image->Format != VK_FORMAT_R32_SINT) return false;
    ReadbackSlot* chosen = nullptr;
    for (size_t i = 0; i < ReadbackRingSize; ++i) {
        auto& cand = m_ReadbackRing[(m_ReadbackCursor + i) % ReadbackRingSize];
        if (!cand.Pending || m_Device->PollSubmission(cand.Serial)) {
            chosen = &cand;
            m_ReadbackCursor = (m_ReadbackCursor + i + 1) % ReadbackRingSize;
            break;
        }
    }
    if (!chosen) return true; // All ring slots in flight; keep non-blocking.
    if (!chosen->Buffer)
        chosen->Buffer = m_Device->Buffer(4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {x, y, 0}; copy.imageExtent = {1, 1, 1};
    vkCmdCopyImageToBuffer(m_Device->Commands(), image->Image, VK_IMAGE_LAYOUT_GENERAL, chosen->Buffer->Buffer, 1, &copy);
    m_Device->Keep(image);
    m_Device->Keep(chosen->Buffer);
    chosen->Serial = m_Device->CurrentSubmissionSerial();
    chosen->RequestSeq = requestSeq;
    chosen->SceneToken = sceneToken;
    chosen->Width = m_Spec.Width;
    chosen->Height = m_Spec.Height;
    chosen->X = x;
    chosen->Y = y;
    chosen->Pending = true;
    m_Device->RecordAsyncPickRequest();
    return true;
}
bool VulkanFramebuffer::TryConsumePixelReadback(AsyncPixelPickResult& outResult) {
    outResult = {};
    bool found = false;
    for (auto& slot : m_ReadbackRing) {
        if (!slot.Pending || !slot.Buffer) continue;
        if (!m_Device->PollSubmission(slot.Serial)) continue;
        slot.Pending = false;
        if (slot.Width != m_Spec.Width || slot.Height != m_Spec.Height) continue;
        if (!found || slot.RequestSeq >= outResult.RequestSeq) {
            int value = -1;
            std::memcpy(&value, slot.Buffer->Mapped, sizeof(value));
            outResult.Valid = true;
            outResult.RequestSeq = slot.RequestSeq;
            outResult.SceneToken = slot.SceneToken;
            outResult.ViewportWidth = slot.Width;
            outResult.ViewportHeight = slot.Height;
            outResult.X = slot.X;
            outResult.Y = slot.Y;
            outResult.Value = value;
            found = true;
        }
    }
    if (found) m_Device->RecordAsyncPickHit();
    return found;
}
int VulkanFramebuffer::ReadPixel(uint32_t attachment, int x, int y) {
    if (attachment >= m_Colors.size() || x < 0 || y < 0 || uint32_t(x) >= m_Spec.Width || uint32_t(y) >= m_Spec.Height) return -1;
    auto& image = m_Colors[attachment];
    if (image->Format != VK_FORMAT_R32_SINT) return -1;
    if (!m_SyncReadbackBuffer)
        m_SyncReadbackBuffer = m_Device->Buffer(4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {x, y, 0}; copy.imageExtent = {1, 1, 1};
    vkCmdCopyImageToBuffer(m_Device->Commands(), image->Image, VK_IMAGE_LAYOUT_GENERAL, m_SyncReadbackBuffer->Buffer, 1, &copy);
    m_Device->RecordSyncPickWait();
    m_Device->SubmitAndWait();
    int value = -1; std::memcpy(&value, m_SyncReadbackBuffer->Mapped, sizeof(value)); return value;
}
bool VulkanFramebuffer::ReadColorAttachment(uint32_t attachment, std::vector<uint8_t>& pixels) {
    m_Device->EndGraphicsPass(); // transfer commands are invalid inside a render pass
    pixels.clear();
    // A multisampled target is read through its resolve copy, which the render
    // pass refreshed when it ended.
    if (attachment >= m_Colors.size()
        || (m_Colors[attachment]->Format != VK_FORMAT_R8G8B8A8_UNORM && m_Colors[attachment]->Format != VK_FORMAT_R16G16B16A16_SFLOAT)) return false;
    auto image = m_Colors[attachment];
    if(image->Format==VK_FORMAT_R16G16B16A16_SFLOAT) {
        auto converted=m_Device->Image(m_Spec.Width,m_Spec.Height,VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        VkImageBlit blit{};
        blit.srcSubresource=blit.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        blit.srcOffsets[1]=blit.dstOffsets[1]={int32_t(m_Spec.Width),int32_t(m_Spec.Height),1};
        m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT
            | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT
            | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
        vkCmdBlitImage(m_Device->Commands(),image->Image,VK_IMAGE_LAYOUT_GENERAL,converted->Image,VK_IMAGE_LAYOUT_GENERAL,1,&blit,VK_FILTER_NEAREST);
        image=converted;
    }
    const size_t bytes = size_t(m_Spec.Width) * m_Spec.Height * 4;
    auto staging = m_Device->Buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    m_Device->ScopedBarrier(
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT
            | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT
            | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {m_Spec.Width, m_Spec.Height, 1};
    vkCmdCopyImageToBuffer(m_Device->Commands(), image->Image, VK_IMAGE_LAYOUT_GENERAL, staging->Buffer, 1, &copy);
    m_Device->Keep(image); m_Device->Keep(staging);
    m_Device->SubmitAndWait();
    pixels.resize(bytes);
    std::memcpy(pixels.data(), staging->Mapped, bytes);
    return true;
}
uint32_t VulkanFramebuffer::GetColorAttachmentRendererID(uint32_t) const { throw std::logic_error("Use GetColorAttachmentUITextureID for Vulkan"); }
uintptr_t VulkanFramebuffer::GetColorAttachmentUITextureID(uint32_t index) const {
    const auto& image = m_Colors.at(index);
    if (image->Format == VK_FORMAT_R32_SINT) throw std::invalid_argument("Integer attachment cannot be sampled by ImGui");
    if (!m_UI.at(index)) m_UI[index] = ImGui_ImplVulkan_AddTexture(image->Sampler, image->View, VK_IMAGE_LAYOUT_GENERAL);
    return reinterpret_cast<uintptr_t>(m_UI[index]);
}
}
