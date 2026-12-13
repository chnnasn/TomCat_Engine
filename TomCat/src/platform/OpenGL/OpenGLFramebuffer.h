#pragma once
#include"TomCat/Renderer/Framebuffer.h"

namespace TomCat {

	class OpenGLFramebuffer  : public Framebuffer {
	public:
		OpenGLFramebuffer(const FramebufferSpecification& spec);
		virtual ~OpenGLFramebuffer();

		void Bind() override;
		void Unbind() override;
        void PresentToWindow(uint32_t x, uint32_t y, uint32_t width, uint32_t height) override;
		void BindDepthAttachment(uint32_t slot) const override;
        void BindColorAttachment(uint32_t slot) const override;
        void BindColorAttachmentIndex(uint32_t slot, uint32_t attachmentIndex) const override;
        uint32_t GetFramebufferRendererID() const { return m_RendererID; }
        size_t GetColorAttachmentCount() const { return m_ColorAttachments.size(); }
        void SetColorMipChain(const std::vector<Ref<Framebuffer>>& lowerLevels) override;
		void ClearDepth() override;
		void ClearDepthRect(uint32_t x, uint32_t y, uint32_t width, uint32_t height) override;
		

		bool Resize(uint32_t width, uint32_t height) override;

		int ReadPixel(uint32_t attachmentIndex, int x, int y) override;
#ifndef __EMSCRIPTEN__
		// Hover picking: glReadPixels into a pixel-pack buffer guarded by a fence.
		// The result is consumed in a later frame once the fence has signalled, so
		// the request never waits for the GPU.
		bool RequestPixelReadback(uint32_t attachmentIndex, int x, int y,
			uint64_t sceneToken, uint64_t requestSeq) override;
		bool TryConsumePixelReadback(AsyncPixelPickResult& outResult) override;
		struct AsyncReadbackStats { uint64_t Requests = 0, Hits = 0, Dropped = 0; };
		static AsyncReadbackStats GetAsyncReadbackStats();
#endif
		bool ReadColorAttachment(uint32_t attachmentIndex, std::vector<uint8_t>& pixels) override;

		void ClearAttachment(uint32_t attachmentIndex, int value) override;

		uint32_t GetColorAttachmentRendererID(uint32_t index = 0) const override;

		const FramebufferSpecification& GetSpecification() const override { return m_Specification; }

	private:
		bool Invalidate();
		// Resolves the multisampled color attachments into their single-sample
		// copies. A multisampled texture cannot be sampled or read back, so the
		// copies are what the engine hands to shaders and readbacks.
		void Resolve() const;

		uint32_t m_RendererID = 0;

		FramebufferSpecification m_Specification;

		std::vector<FramebufferTextureSpecification> m_ColorAttachmentSpecifications;
		FramebufferTextureSpecification m_DepthAttachmentSpecification = FramebufferTextureFormat::None;

		std::vector<uint32_t> m_ColorAttachments;
		uint32_t m_DepthAttachment = 0;
		// Single-sample copies of the multisampled color attachments.
		std::vector<uint32_t> m_ResolveAttachments;
		uint32_t m_ResolveRendererID = 0;
		// A multisampled color texture cannot carry mip levels, so a multisampled
		// framebuffer keeps its chain in a separate single-sample texture.
		uint32_t m_ColorMipChain = 0;
		mutable bool m_ResolveDirty = false;
		uint64_t m_ProfileBytes = 0;
#ifndef __EMSCRIPTEN__
		struct PixelReadbackSlot
		{
			uint32_t Buffer = 0;
			void* Fence = nullptr; // GLsync
			bool Pending = false;
			uint64_t RequestSeq = 0, SceneToken = 0;
			uint32_t Width = 0, Height = 0;
			int X = 0, Y = 0;
		};
		static constexpr size_t kPixelReadbackSlots = 4;
		PixelReadbackSlot m_PixelReadbacks[kPixelReadbackSlots]{};
		void ReleasePixelReadbacks();
#endif
	};

}
