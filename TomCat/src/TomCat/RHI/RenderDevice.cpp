#include "tcpch.h"
#include "RenderDevice.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "platform/OpenGL/OpenGLBuffer.h"
#include "platform/OpenGL/OpenGLVertexArray.h"
#include "platform/OpenGL/OpenGLUniformBuffer.h"
#include "platform/OpenGL/OpenGLTexture.h"
#include "platform/OpenGL/OpenGLShader.h"
#include "platform/OpenGL/OpenGLFramebuffer.h"
#include "platform/OpenGL/OpenGLRendererAPI.h"
#include "platform/OpenGL/OpenGLContext.h"
#include "platform/OpenGL/OpenGLProfiler.h"
#include "platform/OpenGL/OpenGLApi.h"
#ifndef TC_PLATFORM_WEB
#include "platform/Vulkan/VulkanRendererAPI.h"
#endif
#include <cstring>
#include <stdexcept>

namespace TomCat::RHI {
namespace {
Scope<RenderDevice> s_Device;
class OpenGLDevice final : public RenderDevice {
public:
    void WaitIdle() override { glFinish(); }
    DeviceCapabilities Capabilities() const override {
        // Explicit field assignment rather than positional aggregate init: the
        // previous 3- and 4-value initializers silently depended on field order.
        DeviceCapabilities caps;
#ifdef TC_PLATFORM_WEB
        // WebGL2 guarantees 16 fragment texture units; WebShader shrinks the
        // embedded engine shaders to match.
        caps.Name = "WebGL2";
        caps.MaxTextureSlots = 16;
        caps.GpuTimestamps = false;
        // WebFramebuffer currently allocates RGBA8 for non-integer color
        // targets and rejects float mip chains, and Renderer3D disables baked
        // IBL on Web. Report false honestly until float attachments are wired.
        caps.FloatRenderTargets = false;
        GLint maxSamples = 1;
        glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
        caps.MaxSampleCount = maxSamples > 1 ? static_cast<uint32_t>(maxSamples) : 1u;
        caps.ComputeShaders = false; // WebGL2 has no compute stage.
        caps.AsyncPixelReadback = false;
        caps.NativeCompressedTextureUpload = false;
        caps.IndependentTransferQueue = false;
#else
        caps.Name = "OpenGL";
        caps.MaxTextureSlots = OpenGLContext::GetMaxTextureImageUnits();
        caps.GpuTimestamps = OpenGLProfiler::IsSupported();
        caps.FloatRenderTargets = true;
        GLint maxSamples = 1;
        glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
        caps.MaxSampleCount = maxSamples > 1 ? static_cast<uint32_t>(maxSamples) : 1u;
        caps.ComputeShaders = true;
        caps.AsyncPixelReadback = true;
        caps.NativeCompressedTextureUpload = false; // BC/ETC2/ASTC still CPU-decoded.
        caps.IndependentTransferQueue = false;
#endif
        return caps;
    }
    Scope<RendererAPI> CreateCommands() override { return CreateScope<OpenGLRendererAPI>(); }
    Ref<VertexBuffer> CreateVertexBuffer(uint32_t size, const void* data) override {
        auto buffer = CreateRef<OpenGLVertexBuffer>(size); if (data) buffer->SetData(data, size); return buffer;
    }
    Ref<IndexBuffer> CreateIndexBuffer(uint32_t* data, uint32_t count) override { return CreateRef<OpenGLIndexBuffer>(data, count); }
    Ref<VertexArray> CreateVertexArray() override { return CreateRef<OpenGLVertexArray>(); }
    Ref<UniformBuffer> CreateUniformBuffer(uint32_t size, uint32_t binding) override { return CreateRef<OpenGLUniformBuffer>(size, binding); }
    Ref<Texture2D> CreateTexture(uint32_t w, uint32_t h) override { return CreateRef<OpenGLTexture2D>(w, h); }
    Ref<Texture2D> CreateTexture(const std::filesystem::path& path) override { return CreateRef<OpenGLTexture2D>(path); }
    Ref<Texture2D> CreateTexture(const void* data, size_t size, const std::filesystem::path& path) override { return CreateRef<OpenGLTexture2D>(data, size, path); }
    Ref<Texture2DArray> CreateTextureArray(uint32_t w, uint32_t h, uint32_t layers, bool srgb) override {
        auto arr = CreateRef<OpenGLTexture2DArray>(w, h, layers, srgb);
        return arr->IsLoaded() ? arr : nullptr;
    }
    Ref<Texture2DArray> CreateTextureArrayFromAtlas(const Ref<Texture2D>& atlas, uint32_t cols, uint32_t rows, bool srgb) override {
        auto* glAtlas = dynamic_cast<const OpenGLTexture2D*>(atlas.get());
        if (!glAtlas || !glAtlas->IsLoaded()) return nullptr;
        auto arr = CreateRef<OpenGLTexture2DArray>(*glAtlas, cols, rows, srgb);
        return arr->IsLoaded() ? arr : nullptr;
    }
    Ref<Shader> CreateShader(const std::filesystem::path& path) override { return CreateRef<OpenGLShader>(path); }
    Ref<Shader> CreateShader(const std::string& name, const std::string& vertex, const std::string& fragment) override { return CreateRef<OpenGLShader>(name, vertex, fragment); }
    Ref<Shader> CreateShader(const std::string& name, std::span<const uint8_t> artifact) override { return CreateRef<OpenGLShader>(name, artifact); }
    Ref<Framebuffer> CreateFramebuffer(const FramebufferSpecification& spec) override { return CreateRef<OpenGLFramebuffer>(spec); }
    void BeginProfileFrame(uint64_t frame) override { OpenGLProfiler::BeginFrame(frame); }
    void EndProfileFrame() override { OpenGLProfiler::EndFrame(); }
    void ShutdownProfiling() override { OpenGLProfiler::Shutdown(); }
};
#ifndef TC_PLATFORM_WEB
class VulkanRenderDevice final : public RenderDevice {
public:
    void WaitIdle() override { auto d = VulkanDevice::Current(); d->SubmitAndWait(); VulkanCheck(vkDeviceWaitIdle(d->Device), "Wait for device"); }
    uint32_t ValidationErrors() const override { return VulkanDevice::Current()->ValidationErrors.load(); }
    DeviceCapabilities Capabilities() const override {
        auto d = VulkanDevice::Current();
        const auto& limits = d->Properties.limits;
        // Report what the device can actually bind rather than the 32-slot
        // ceiling the engine previously assumed.
        const uint32_t slots = std::min({limits.maxPerStageDescriptorSamplers,
            limits.maxDescriptorSetSamplers, 32u});
        constexpr VkFormatFeatureFlags required=VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT|VK_FORMAT_FEATURE_BLIT_SRC_BIT|VK_FORMAT_FEATURE_BLIT_DST_BIT;
        bool floating=true;
        for(VkFormat format:{VK_FORMAT_R16G16B16A16_SFLOAT,VK_FORMAT_R16G16_SFLOAT}) {
            VkFormatProperties properties{};
            vkGetPhysicalDeviceFormatProperties(d->PhysicalDevice,format,&properties);
            floating &= (properties.optimalTilingFeatures & required)==required;
        }
        DeviceCapabilities caps;
        caps.Name = d->Properties.deviceName;
        caps.MaxTextureSlots = slots;
        caps.GpuTimestamps = d->SupportsProfiling();
        caps.FloatRenderTargets = floating;
        // Multisampling is bounded by the sample counts the device reports for
        // framebuffer color and depth attachments; a pass mixes both, so the
        // usable count is the one both accept.
        const uint32_t sharedSamples = limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts;
        uint32_t maxSamples = 1;
        for (uint32_t count = 32; count >= 2; count >>= 1)
            if (sharedSamples & count) { maxSamples = count; break; }
        caps.MaxSampleCount = maxSamples;
        caps.ComputeShaders = true;
        caps.AsyncPixelReadback = true;
        caps.NativeCompressedTextureUpload = false; // BC/ETC2/ASTC still CPU-decoded.
        caps.IndependentTransferQueue = false;
        return caps;
    }
    Scope<RendererAPI> CreateCommands() override { return CreateScope<VulkanRendererAPI>(); }
    Ref<VertexBuffer> CreateVertexBuffer(uint32_t size, const void* data) override {
        return data ? CreateRef<VulkanVertexBuffer>(data, size) : CreateRef<VulkanVertexBuffer>(size);
    }
    Ref<IndexBuffer> CreateIndexBuffer(uint32_t* data, uint32_t count) override { return CreateRef<VulkanIndexBuffer>(data, count); }
    Ref<VertexArray> CreateVertexArray() override { return CreateRef<VulkanVertexArray>(); }
    Ref<UniformBuffer> CreateUniformBuffer(uint32_t size, uint32_t binding) override { return CreateRef<VulkanUniformBuffer>(size, binding); }
    Ref<Texture2D> CreateTexture(uint32_t w, uint32_t h) override { return CreateRef<VulkanTexture2D>(w, h); }
    Ref<Texture2D> CreateTexture(const std::filesystem::path& path) override { return CreateRef<VulkanTexture2D>(path); }
    Ref<Texture2D> CreateTexture(const void* data, size_t size, const std::filesystem::path& path) override { return CreateRef<VulkanTexture2D>(data, size, path); }
    Ref<Texture2DArray> CreateTextureArray(uint32_t w, uint32_t h, uint32_t layers, bool srgb) override {
        auto arr = CreateRef<VulkanTexture2DArray>(w, h, layers, srgb);
        return arr->IsLoaded() ? arr : nullptr;
    }
    Ref<Texture2DArray> CreateTextureArrayFromAtlas(const Ref<Texture2D>& atlas, uint32_t cols, uint32_t rows, bool srgb) override {
        auto* vkAtlas = dynamic_cast<const VulkanTexture2D*>(atlas.get());
        if (!vkAtlas || !vkAtlas->IsLoaded()) return nullptr;
        auto arr = CreateRef<VulkanTexture2DArray>(*vkAtlas, cols, rows, srgb);
        return arr->IsLoaded() ? arr : nullptr;
    }
    Ref<Shader> CreateShader(const std::filesystem::path& path) override { return CreateRef<VulkanShader>(path); }
    Ref<Shader> CreateShader(const std::string& name, const std::string& vertex, const std::string& fragment) override { return CreateRef<VulkanShader>(name, vertex, fragment); }
    Ref<Shader> CreateShader(const std::string& name, std::span<const uint8_t> artifact) override { return CreateRef<VulkanShader>(name, artifact); }
    Ref<Framebuffer> CreateFramebuffer(const FramebufferSpecification& spec) override { return CreateRef<VulkanFramebuffer>(spec); }
    void BeginProfileFrame(uint64_t frame) override { VulkanDevice::Current()->BeginProfile(frame); }
    void EndProfileFrame() override { VulkanDevice::Current()->EndProfile(); }
    void ShutdownProfiling() override { VulkanDevice::Current()->SubmitAndWait(); }
};
#endif
}
RenderDevice& RenderDevice::Get() {
    if (!s_Device) {
        switch (RendererAPI::GetAPI()) {
        case RendererAPI::API::OpenGL: s_Device = CreateScope<OpenGLDevice>(); break;
#ifndef TC_PLATFORM_WEB
        case RendererAPI::API::Vulkan: s_Device = CreateScope<VulkanRenderDevice>(); break;
#endif
        default: throw std::runtime_error("Requested graphics backend is not available in this build");
        }
    }
    return *s_Device;
}
void RenderDevice::Shutdown() { s_Device.reset(); }
}
