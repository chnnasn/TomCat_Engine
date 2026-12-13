#pragma once
#include"TomCat/Core/Base.h"

namespace TomCat {


	enum class FramebufferTextureFormat
	{
		None = 0,

		// Color
		RGBA8,
		RED_INTEGER,

		// Depth/stencil
		DEPTH24STENCIL8,
		DEPTH32F,
        RGBA16F,
        RG16F,

		// Defaults
		Depth = DEPTH24STENCIL8
	};

	struct FramebufferTextureSpecification
	{
		FramebufferTextureSpecification() = default;
		FramebufferTextureSpecification(FramebufferTextureFormat format)
			: TextureFormat(format) {
		}

		FramebufferTextureFormat TextureFormat = FramebufferTextureFormat::None;
	};

	struct FramebufferAttachmentSpecification
	{
		FramebufferAttachmentSpecification() = default;
		FramebufferAttachmentSpecification(std::initializer_list<FramebufferTextureSpecification> attachments)
			: Attachments(attachments) {
		}

		std::vector<FramebufferTextureSpecification> Attachments;
	};

	struct FramebufferSpecification
	{
		uint32_t Width = 0, Height = 0;

		FramebufferAttachmentSpecification Attachments;

		uint32_t Samples = 1;
	};

	struct AsyncPixelPickResult
	{
		bool Valid = false;
		uint64_t RequestSeq = 0;
		uint64_t SceneToken = 0;
		uint32_t ViewportWidth = 0;
		uint32_t ViewportHeight = 0;
		int X = 0;
		int Y = 0;
		int Value = -1;
	};

	class  Framebuffer
	{
	public:
        static FramebufferTextureFormat SceneColorFormat();
		static constexpr uint32_t MaxFramebufferSize = 8192;

		virtual ~Framebuffer() = default;

		virtual void Bind() = 0;
		virtual void Unbind() = 0;
		// Composite color attachment zero onto the desktop back buffer at a bottom-left rectangle.
		virtual void PresentToWindow(uint32_t x, uint32_t y, uint32_t width, uint32_t height) = 0;
        virtual void BindColorAttachment(uint32_t slot) const = 0;
        virtual void BindColorAttachmentIndex(uint32_t slot, uint32_t attachmentIndex) const {
            if (attachmentIndex == 0) BindColorAttachment(slot);
        }
        // Attach progressively smaller RGBA16F targets to the sampleable mip chain of color zero.
        virtual void SetColorMipChain(const std::vector<Ref<Framebuffer>>& lowerLevels) = 0;
		virtual void BindDepthAttachment(uint32_t slot) const = 0;
		virtual void ClearDepth() = 0;
		virtual void ClearDepthRect(uint32_t x, uint32_t y, uint32_t width, uint32_t height) { (void)x; (void)y; (void)width; (void)height; ClearDepth(); }

		virtual bool Resize(uint32_t width, uint32_t height) = 0;
		virtual int ReadPixel(uint32_t attachmentIndex, int x, int y) = 0;
		// Non-blocking pixel readback for steady hover picking (implemented by Vulkan).
		// Returns false on backends that do not provide async readback.
		virtual bool RequestPixelReadback(uint32_t attachmentIndex, int x, int y,
			uint64_t sceneToken, uint64_t requestSeq)
		{
			(void)attachmentIndex; (void)x; (void)y; (void)sceneToken; (void)requestSeq;
			return false;
		}
		virtual bool TryConsumePixelReadback(AsyncPixelPickResult& outResult)
		{
			(void)outResult;
			return false;
		}
		// Synchronous, tightly packed RGBA8 readback. The first row is framebuffer
		// y=0, matching ReadPixel; bindings are preserved. Unsupported attachments
		// (including integer or multisampled targets) return false and clear pixels.
		virtual bool ReadColorAttachment(uint32_t attachmentIndex, std::vector<uint8_t>& pixels) = 0;

		virtual void ClearAttachment(uint32_t attachmentIndex, int value) = 0;

		virtual uint32_t GetColorAttachmentRendererID(uint32_t index = 0) const = 0;
		virtual uintptr_t GetColorAttachmentUITextureID(uint32_t index = 0) const
		{
			return GetColorAttachmentRendererID(index);
		}

		virtual const FramebufferSpecification& GetSpecification() const = 0;

		static Ref<Framebuffer> Create(const FramebufferSpecification& spec);

	private:

	};

}
