#include "tcpch.h"
#include "Framebuffer.h"
#include "TomCat/RHI/RenderDevice.h"
namespace TomCat {
FramebufferTextureFormat Framebuffer::SceneColorFormat() {
    return RHI::RenderDevice::Get().Capabilities().FloatRenderTargets?FramebufferTextureFormat::RGBA16F:FramebufferTextureFormat::RGBA8;
}
Ref<Framebuffer> Framebuffer::Create(const FramebufferSpecification& spec) { return RHI::RenderDevice::Get().CreateFramebuffer(spec); }
}
