#pragma once
#include "TomCat/Renderer/RendererAPI.h"
#include "VulkanShader.h"
#include <cmath>

namespace TomCat {
class VulkanRenderState final : public RenderState {
public:
    explicit VulkanRenderState(const std::shared_ptr<VulkanDevice>& device)
        : m_Device(device), m_Target(device->Target), m_OutputMask(device->OutputMask), m_Viewport(device->Viewport),
          m_Shader(device->Shader), m_Textures(device->Textures), m_Attachments(device->SampledAttachments),
          m_Uniforms(device->Uniforms), m_Depth(device->DepthTest), m_DepthWrite(device->DepthWrite),
          m_LessEqual(device->DepthLessEqual), m_Blending(device->Blending), m_Additive(device->Additive), m_CullFaces(device->CullFaces), m_Clockwise(device->FrontClockwise) {}
    bool BindHdrSource(uint32_t colorSlot,uint32_t depthSlot) const override {
        auto target=m_Target?m_Target:m_Device->DefaultTarget;
        if(!target || target->Colors().empty() || target->Colors().front()->Format!=VK_FORMAT_R16G16B16A16_SFLOAT
            || !target->Depth() || !target->Depth()->Sampler) return false;
        const auto& spec=target->GetSpecification();
        if(m_Viewport.x || m_Viewport.y || m_Viewport.width!=spec.Width || m_Viewport.height!=spec.Height) return false;
        target->BindColorAttachment(colorSlot); target->BindDepthAttachment(depthSlot);
        return true;
    }
    void SelectOutputs(bool color,bool picking) override {m_Device->OutputMask=m_OutputMask & ((color?1u:0u)|(picking?2u:0u));}
    void SetOutputMask(uint32_t mask) override { m_Device->OutputMask = mask; }
    bool CopyToTarget(const Ref<Framebuffer>& dst) const override {
        auto* srcTarget = m_Target ? m_Target : m_Device->DefaultTarget;
        auto* dstTarget = dynamic_cast<VulkanFramebuffer*>(dst.get());
        if (!srcTarget || !dstTarget || srcTarget->Multisampled() || dstTarget->Multisampled()) return false;
        const auto& srcSpec = srcTarget->GetSpecification();
        const auto& dstSpec = dstTarget->GetSpecification();
        if (m_Viewport.x || m_Viewport.y || uint32_t(m_Viewport.width) != dstSpec.Width
            || uint32_t(std::abs(m_Viewport.height)) != dstSpec.Height
            || srcSpec.Width != dstSpec.Width || srcSpec.Height != dstSpec.Height) return false;
        if (srcTarget->Colors().empty() || dstTarget->Colors().empty() || !srcTarget->Depth() || !dstTarget->Depth()) return false;
        m_Device->ScopedBarrier(
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
        auto copyImage = [&](const std::shared_ptr<VulkanImageAllocation>& a, const std::shared_ptr<VulkanImageAllocation>& b) {
            if (!a || !b || a->Format != b->Format || a->Aspect != b->Aspect) return;
            VkImageCopy region{};
            region.srcSubresource = region.dstSubresource = {a->Aspect, 0, 0, 1};
            region.extent = {dstSpec.Width, dstSpec.Height, 1};
            vkCmdCopyImage(m_Device->Commands(), a->Image, VK_IMAGE_LAYOUT_GENERAL, b->Image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
            m_Device->Keep(a);
            m_Device->Keep(b);
        };
        copyImage(srcTarget->Colors()[0], dstTarget->Colors()[0]);
        if (srcTarget->Colors().size() > 1 && dstTarget->Colors().size() > 1)
            copyImage(srcTarget->Colors()[1], dstTarget->Colors()[1]);
        copyImage(srcTarget->Depth(), dstTarget->Depth());
        m_Device->ScopedBarrier(
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
        return true;
    }
    bool CopyDepthAndPickingFrom(const Ref<Framebuffer>& src) const override {
        auto* dstTarget = m_Target ? m_Target : m_Device->DefaultTarget;
        auto* srcTarget = dynamic_cast<VulkanFramebuffer*>(src.get());
        if (!srcTarget || !dstTarget || srcTarget->Multisampled() || dstTarget->Multisampled()) return false;
        const auto& srcSpec = srcTarget->GetSpecification();
        const auto& dstSpec = dstTarget->GetSpecification();
        if (m_Viewport.x || m_Viewport.y || uint32_t(m_Viewport.width) != srcSpec.Width
            || uint32_t(std::abs(m_Viewport.height)) != srcSpec.Height
            || srcSpec.Width != dstSpec.Width || srcSpec.Height != dstSpec.Height) return false;
        if (!srcTarget->Depth() || !dstTarget->Depth()) return false;
        m_Device->ScopedBarrier(
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
        auto copyImage = [&](const std::shared_ptr<VulkanImageAllocation>& a, const std::shared_ptr<VulkanImageAllocation>& b) {
            if (!a || !b || a->Format != b->Format || a->Aspect != b->Aspect) return;
            VkImageCopy region{};
            region.srcSubresource = region.dstSubresource = {a->Aspect, 0, 0, 1};
            region.extent = {dstSpec.Width, dstSpec.Height, 1};
            vkCmdCopyImage(m_Device->Commands(), a->Image, VK_IMAGE_LAYOUT_GENERAL, b->Image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
            m_Device->Keep(a);
            m_Device->Keep(b);
        };
        if (srcTarget->Colors().size() > 1 && dstTarget->Colors().size() > 1)
            copyImage(srcTarget->Colors()[1], dstTarget->Colors()[1]);
        copyImage(srcTarget->Depth(), dstTarget->Depth());
        m_Device->ScopedBarrier(
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
        return true;
    }
    void RestoreTarget() override {
        m_Device->OutputMask=m_OutputMask;
        m_Device->Target = m_Target;
        m_Device->Viewport = m_Viewport;
    }
    ~VulkanRenderState() override {
        RestoreTarget();
        m_Device->Shader = m_Shader;
        m_Device->Textures = m_Textures;
        m_Device->SampledAttachments = m_Attachments;
        m_Device->Uniforms = std::move(m_Uniforms);
        m_Device->DepthTest = m_Depth;
        m_Device->DepthWrite = m_DepthWrite;
        m_Device->DepthLessEqual = m_LessEqual;
        m_Device->Blending = m_Blending; m_Device->Additive=m_Additive;
        m_Device->CullFaces = m_CullFaces;
        m_Device->FrontClockwise = m_Clockwise;
    }
private:
    std::shared_ptr<VulkanDevice> m_Device;
    VulkanFramebuffer* m_Target;
    unsigned m_OutputMask;
    VkViewport m_Viewport;
    const VulkanShader* m_Shader;
    std::array<const VulkanTexture2D*, 32> m_Textures;
    std::array<std::shared_ptr<VulkanImageAllocation>, 32> m_Attachments;
    std::array<std::vector<uint8_t>, 16> m_Uniforms;
    bool m_Depth, m_DepthWrite, m_LessEqual, m_Blending, m_Additive, m_CullFaces, m_Clockwise;
};
class VulkanColorTargetCopy final : public ColorTargetCopy {
public:
    VulkanColorTargetCopy(const std::shared_ptr<VulkanDevice>& device, TextureFilterMode filter)
        : m_Device(device), m_Nearest(filter == TextureFilterMode::Nearest) {}
    bool CaptureCurrentTarget() override {
        auto* target = m_Device->Target ? m_Device->Target : m_Device->DefaultTarget;
        if (!target || target->Colors().empty()) return false;
        const auto& viewport = m_Device->Viewport;
        if (viewport.width <= 0 || viewport.height <= 0 || viewport.x < 0 || viewport.y < 0)
            return false;
        const auto source = target->Colors().front();
        if (!source) return false;
        const auto width = static_cast<uint32_t>(viewport.width);
        const auto height = static_cast<uint32_t>(viewport.height);
        const auto x = static_cast<uint32_t>(viewport.x);
        const auto y = static_cast<uint32_t>(viewport.y);
        if (!width || !height || x > source->Width || y > source->Height
            || width > source->Width - x || height > source->Height - y)
            return false;
        if (!m_Texture || m_Texture->GetWidth() != width || m_Texture->GetHeight() != height)
            m_Texture = CreateRef<VulkanTexture2D>(width, height, m_Nearest);
        const auto destination = m_Texture->NativeImage();
        if (!destination) return false;
        // Copy into a separate image so full-screen passes never sample the
        // color attachment they write to. Picking and depth stay untouched.
        m_Device->Barrier();
        VkImageCopy copy{};
        copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.srcOffset = {static_cast<int32_t>(x), static_cast<int32_t>(y), 0};
        copy.extent = {width, height, 1};
        if(source->Format==destination->Format) {
            vkCmdCopyImage(m_Device->Commands(),source->Image,VK_IMAGE_LAYOUT_GENERAL,
                destination->Image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
        } else {
            VkImageBlit blit{};
            blit.srcSubresource=copy.srcSubresource; blit.dstSubresource=copy.dstSubresource;
            blit.srcOffsets[0]=copy.srcOffset;
            blit.srcOffsets[1]={int32_t(x+width),int32_t(y+height),1};
            blit.dstOffsets[1]={int32_t(width),int32_t(height),1};
            vkCmdBlitImage(m_Device->Commands(),source->Image,VK_IMAGE_LAYOUT_GENERAL,destination->Image,
                VK_IMAGE_LAYOUT_GENERAL,1,&blit,VK_FILTER_NEAREST);
        }
        m_Device->Keep(source);
        m_Device->Keep(destination);
        m_Device->Barrier();
        return true;
    }
    void Bind(uint32_t slot) const override {
        if (m_Texture) m_Texture->Bind(slot);
    }
private:
    std::shared_ptr<VulkanDevice> m_Device;
    bool m_Nearest = false;
    Ref<VulkanTexture2D> m_Texture;
};

class VulkanRendererAPI final : public RendererAPI {
public:
    void Init() override { m_Device = VulkanDevice::Current(); }
    glm::uvec2 GetViewportSize() const override { return {m_Device->Viewport.width, std::abs(m_Device->Viewport.height)}; }
    void SetViewport(uint32_t x, uint32_t y, uint32_t width, uint32_t height) override {
        if (width && height && m_Device->DefaultTarget && (!m_Device->Target || m_Device->Target==m_Device->DefaultTarget)) m_Device->DefaultTarget->Resize(width, height);
        m_Device->Viewport = {float(x), float(y), float(width), float(height), 0, 1};
    }
    void SetClearColor(const glm::vec4& color) override { m_Device->ClearColor = {color.r, color.g, color.b, color.a}; }
    void Clear() override { if (auto* target = m_Device->Target ? m_Device->Target : m_Device->DefaultTarget) target->Clear(m_Device->ClearColor); }
    void SetDepthTest(bool enabled) override { m_Device->DepthTest = enabled; }
    void SetDepthWrite(bool enabled) override { m_Device->DepthWrite = enabled; }
    void SetDepthLessEqual(bool enabled) override { m_Device->DepthLessEqual = enabled; }
    void SetAdditive(bool value) override {m_Device->Additive=value;}
    void SetBlending(bool enabled) override { m_Device->Blending = enabled; }
    void SetCullFaces(bool enabled) override { m_Device->CullFaces = enabled; }
    Scope<RenderState> CaptureState() override { return CreateScope<VulkanRenderState>(m_Device); }
    Scope<ColorTargetCopy> CreateColorTargetCopy(TextureFilterMode filter = TextureFilterMode::Linear) override {
        return CreateScope<VulkanColorTargetCopy>(m_Device, filter);
    }
    void BeginDrawGroup() override { m_Device->GroupDraws(true); }
    void EndDrawGroup() override { m_Device->GroupDraws(false); }
    void BeginGpuPass(const char* name) override { m_Device->BeginGpuPass(name); }
    void EndGpuPass() override { m_Device->EndGpuPass(); }
    void EmitResourceBarrier(uint8_t fromUsage, uint8_t toUsage, bool isDepth) override {
        if (!m_Device || fromUsage == 0 || toUsage == 0) return;
        auto isReadOnly = [](uint8_t u) { return u == 1 || u == 3 || u == 5 || u == 7 || u == 8; };
        if (isReadOnly(fromUsage) && isReadOnly(toUsage)) return;
        auto mapStageAccess = [&](uint8_t u, VkPipelineStageFlags& stage, VkAccessFlags& access) {
            switch (u) {
                case 1: stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT; access = VK_ACCESS_SHADER_READ_BIT; break;
                case 2: stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT; access = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT; break;
                case 3: stage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT; access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT; break;
                case 4: stage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT; access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT; break;
                case 5: stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT; access = VK_ACCESS_SHADER_READ_BIT; break;
                case 6: stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT; access = VK_ACCESS_SHADER_WRITE_BIT; break;
                case 7: stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT; access = 0; break;
                case 8: stage = VK_PIPELINE_STAGE_TRANSFER_BIT; access = VK_ACCESS_TRANSFER_READ_BIT; break;
                default: stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT; access = 0; break;
            }
            if (isDepth && u == 2) {
                stage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
                access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
            }
        };
        VkPipelineStageFlags srcStage = 0, dstStage = 0;
        VkAccessFlags srcAccess = 0, dstAccess = 0;
        mapStageAccess(fromUsage, srcStage, srcAccess);
        mapStageAccess(toUsage, dstStage, dstAccess);
        if (srcStage == 0) srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        if (dstStage == 0) dstStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        m_Device->ScopedBarrier(srcStage, dstStage, srcAccess, dstAccess);
    }
    void DrawFullscreenColorPass() override {
        if (!m_Device->Shader) throw std::logic_error("DrawFullscreenColorPass requires a bound shader");
        if (!m_FullscreenArray) {
            m_FullscreenArray = CreateRef<VulkanVertexArray>();
            uint32_t indices[] = {0, 1, 2};
            m_FullscreenArray->SetIndexBuffer(CreateRef<VulkanIndexBuffer>(indices, 3));
        }
        m_Device->Shader->Draw(m_FullscreenArray, 3, true, true);
    }
    void DrawIndexed(const Ref<VertexArray>& array, uint32_t count) override {
        if (!array || !array->GetIndexBuffer()) return;
        if (!m_Device->Shader) throw std::logic_error("Draw requires a bound shader");
        m_Device->Shader->Draw(array, count ? count : array->GetIndexBuffer()->GetCount(), true);
    }
    void SetFrontClockwise(bool clockwise) override { m_Device->FrontClockwise = clockwise; }
    void DrawIndexedInstanced(const Ref<VertexArray>& array, uint32_t count, uint32_t instances, uint32_t first) override {
        if (!array || !array->GetIndexBuffer() || !instances) return;
        if (!m_Device->Shader) throw std::logic_error("Draw requires a bound shader");
        m_Device->Shader->Draw(array, count ? count : array->GetIndexBuffer()->GetCount(), true, false, instances, first);
    }
    void DrawLines(const Ref<VertexArray>& array, uint32_t count) override {
        if (!m_Device->Shader) throw std::logic_error("Draw requires a bound shader");
        m_Device->Shader->Draw(array, count, false);
    }
    void SetLineWidth(float width) override { if (std::isfinite(width) && width > 0) m_Device->LineWidth = width; }
private:
    std::shared_ptr<VulkanDevice> m_Device;
    Ref<VulkanVertexArray> m_FullscreenArray;
};
}
