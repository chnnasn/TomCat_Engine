#include "tcpch.h"
#include "OpenGLFramebuffer.h"

#include <glad/glad.h>
#include <atomic>
#include <stdexcept>

namespace TomCat {

	namespace Utils {
		class ScopedFramebufferState
		{
		public:
			ScopedFramebufferState()
			{
				glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &m_DrawFramebuffer);
				glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &m_ReadFramebuffer);
				glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_Texture2D);
				glGetIntegerv(GL_TEXTURE_BINDING_2D_MULTISAMPLE, &m_Texture2DMultisample);
			}

			~ScopedFramebufferState()
			{
				Restore();
			}

			void MapFramebuffer(uint32_t oldID, uint32_t newID)
			{
				if (!oldID)
					return;
				if (static_cast<uint32_t>(m_DrawFramebuffer) == oldID)
					m_DrawFramebuffer = static_cast<GLint>(newID);
				if (static_cast<uint32_t>(m_ReadFramebuffer) == oldID)
					m_ReadFramebuffer = static_cast<GLint>(newID);
			}

			void MapTexture(uint32_t oldID, uint32_t newID)
			{
				if (!oldID)
					return;
				if (static_cast<uint32_t>(m_Texture2D) == oldID)
					m_Texture2D = static_cast<GLint>(newID);
				if (static_cast<uint32_t>(m_Texture2DMultisample) == oldID)
					m_Texture2DMultisample = static_cast<GLint>(newID);
			}

			void Restore()
			{
				if (m_Restored)
					return;

				glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<uint32_t>(m_DrawFramebuffer));
				glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<uint32_t>(m_ReadFramebuffer));
				glBindTexture(GL_TEXTURE_2D, static_cast<uint32_t>(m_Texture2D));
				glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, static_cast<uint32_t>(m_Texture2DMultisample));
				m_Restored = true;
			}

		private:
			GLint m_DrawFramebuffer = 0;
			GLint m_ReadFramebuffer = 0;
			GLint m_Texture2D = 0;
			GLint m_Texture2DMultisample = 0;
			bool m_Restored = false;
		};

		struct PendingFramebufferResources
		{
			explicit PendingFramebufferResources(size_t colorAttachmentCount)
				: ColorAttachments(colorAttachmentCount)
			{
			}

			~PendingFramebufferResources()
			{
				if (RendererID)
					glDeleteFramebuffers(1, &RendererID);
				if (ResolveRendererID)
					glDeleteFramebuffers(1, &ResolveRendererID);
				if (!ColorAttachments.empty())
					glDeleteTextures(static_cast<GLsizei>(ColorAttachments.size()), ColorAttachments.data());
				if (!ResolveAttachments.empty())
					glDeleteTextures(static_cast<GLsizei>(ResolveAttachments.size()), ResolveAttachments.data());
				if (DepthAttachment)
					glDeleteTextures(1, &DepthAttachment);
			}

			void Release()
			{
				RendererID = 0;
				ColorAttachments.clear();
				ResolveRendererID = 0;
				ResolveAttachments.clear();
				DepthAttachment = 0;
			}

			uint32_t RendererID = 0;
			std::vector<uint32_t> ColorAttachments;
			uint32_t DepthAttachment = 0;
			std::vector<uint32_t> ResolveAttachments;
			uint32_t ResolveRendererID = 0;
		};

		static GLenum TextureTarget(bool multisampled)
		{
			return multisampled ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;
		}

		static void CreateTextures(bool multisampled, uint32_t* outID, uint32_t count)
		{
			glCreateTextures(TextureTarget(multisampled), count, outID);
		}

		static void BindTexture(bool multisampled, uint32_t id)
		{
			glBindTexture(TextureTarget(multisampled), id);
		}

		static void AttachColorTexture(uint32_t id, int samples, GLenum internalFormat, GLenum format, uint32_t width, uint32_t height, int index)
		{
			bool multisampled = samples > 1;
			if (multisampled)
			{
				glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples, internalFormat, width, height, GL_FALSE);
			}
			else
			{
				const GLenum dataType = format == GL_RED_INTEGER ? GL_INT : GL_UNSIGNED_BYTE;
				glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, width, height, 0, format, dataType, nullptr);

				const GLenum filter = format == GL_RED_INTEGER ? GL_NEAREST : GL_LINEAR;
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			}

			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + index, TextureTarget(multisampled), id, 0);
		}

		static void AttachDepthTexture(uint32_t id, int samples, GLenum format, GLenum attachmentType, uint32_t width, uint32_t height)
		{
			bool multisampled = samples > 1;
			if (multisampled)
			{
				glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples, format, width, height, GL_FALSE);
			}
			else
			{
				glTexStorage2D(GL_TEXTURE_2D, 1, format, width, height);

				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			}

			glFramebufferTexture2D(GL_FRAMEBUFFER, attachmentType, TextureTarget(multisampled), id, 0);
		}

		static bool IsDepthFormat(FramebufferTextureFormat format)
		{
			switch (format)
			{
			case FramebufferTextureFormat::DEPTH24STENCIL8:  return true;
			case FramebufferTextureFormat::DEPTH32F: return true;
			}

			return false;
		}

		static bool ColorTextureFormat(FramebufferTextureFormat spec, GLenum& internalFormat, GLenum& format)
		{
			switch (spec)
			{
			case FramebufferTextureFormat::RGBA16F: internalFormat = GL_RGBA16F; format = GL_RGBA; return true;
			case FramebufferTextureFormat::RG16F: internalFormat = GL_RG16F; format = GL_RG; return true;
			case FramebufferTextureFormat::RGBA8: internalFormat = GL_RGBA8; format = GL_RGBA; return true;
			case FramebufferTextureFormat::RED_INTEGER: internalFormat = GL_R32I; format = GL_RED_INTEGER; return true;
			default: return false;
			}
		}

	}

	OpenGLFramebuffer::OpenGLFramebuffer(const FramebufferSpecification& spec)
		: m_Specification(spec)
	{
		for (auto spec : m_Specification.Attachments.Attachments)
		{
			if (spec.TextureFormat == FramebufferTextureFormat::None)
				continue;
			if (!Utils::IsDepthFormat(spec.TextureFormat))
				m_ColorAttachmentSpecifications.emplace_back(spec);
			else
				m_DepthAttachmentSpecification = spec;
		}

		if (!Invalidate())
			throw std::runtime_error("Failed to create OpenGL framebuffer");
	}

	OpenGLFramebuffer::~OpenGLFramebuffer()
	{
		ReleasePixelReadbacks();
		if (m_RendererID)
			ProfileResourceTracker::Get().Framebuffer(-1, -static_cast<int64_t>(m_ProfileBytes));
		if (m_RendererID)
			glDeleteFramebuffers(1, &m_RendererID);
		if (m_ResolveRendererID)
			glDeleteFramebuffers(1, &m_ResolveRendererID);
		if (!m_ColorAttachments.empty())
			glDeleteTextures(static_cast<GLsizei>(m_ColorAttachments.size()), m_ColorAttachments.data());
		if (!m_ResolveAttachments.empty())
			glDeleteTextures(static_cast<GLsizei>(m_ResolveAttachments.size()), m_ResolveAttachments.data());
		if (m_DepthAttachment)
			glDeleteTextures(1, &m_DepthAttachment);
		if (m_ColorMipChain)
			glDeleteTextures(1, &m_ColorMipChain);
	}

	void OpenGLFramebuffer::Resolve() const
	{
		if (m_Specification.Samples <= 1 || !m_ResolveRendererID || !m_ResolveDirty) return;
		// Blitting a multisampled color buffer into a single-sample one performs
		// the resolve; every attachment needs its own blit because the read and
		// draw buffer selections are per attachment.
		Utils::ScopedFramebufferState state;
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_RendererID);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_ResolveRendererID);
		for (size_t i = 0; i < m_ColorAttachments.size(); ++i)
		{
			const GLenum attachment = GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i);
			glReadBuffer(attachment);
			glDrawBuffer(attachment);
			glBlitFramebuffer(0, 0, static_cast<GLsizei>(m_Specification.Width), static_cast<GLsizei>(m_Specification.Height),
				0, 0, static_cast<GLsizei>(m_Specification.Width), static_cast<GLsizei>(m_Specification.Height),
				GL_COLOR_BUFFER_BIT, GL_NEAREST);
		}
		m_ResolveDirty = false;
	}

	bool OpenGLFramebuffer::Invalidate()
	{
		if (m_Specification.Samples == 0 || m_Specification.Width == 0 || m_Specification.Height == 0 ||
			m_Specification.Width > Framebuffer::MaxFramebufferSize ||
			m_Specification.Height > Framebuffer::MaxFramebufferSize)
		{
			TC_Core_Error("Invalid framebuffer size: {0}x{1}", m_Specification.Width, m_Specification.Height);
			return false;
		}

		if (m_ColorAttachmentSpecifications.size() > 4)
		{
			TC_Core_Error("Framebuffer supports at most four color attachments (received {0})", m_ColorAttachmentSpecifications.size());
			return false;
		}

		Utils::ScopedFramebufferState framebufferState;
		Utils::PendingFramebufferResources pending(m_ColorAttachmentSpecifications.size());

		glCreateFramebuffers(1, &pending.RendererID);
		if (!pending.RendererID)
		{
			TC_Core_Error("OpenGL could not create a framebuffer");
			return false;
		}
		glBindFramebuffer(GL_FRAMEBUFFER, pending.RendererID);

		bool multisample = m_Specification.Samples > 1;

		// Attachments
		if (!pending.ColorAttachments.empty())
		{
			Utils::CreateTextures(multisample, pending.ColorAttachments.data(), static_cast<uint32_t>(pending.ColorAttachments.size()));

			for (size_t i = 0; i < pending.ColorAttachments.size(); i++)
			{
				Utils::BindTexture(multisample, pending.ColorAttachments[i]);
				switch (m_ColorAttachmentSpecifications[i].TextureFormat)
				{
				case FramebufferTextureFormat::RGBA16F:
                    Utils::AttachColorTexture(pending.ColorAttachments[i], m_Specification.Samples, GL_RGBA16F, GL_RGBA, m_Specification.Width, m_Specification.Height, static_cast<int>(i));
                    break;
                case FramebufferTextureFormat::RG16F:
                    Utils::AttachColorTexture(pending.ColorAttachments[i], m_Specification.Samples, GL_RG16F, GL_RG, m_Specification.Width, m_Specification.Height, static_cast<int>(i));
                    break;
                case FramebufferTextureFormat::RGBA8:
					Utils::AttachColorTexture(pending.ColorAttachments[i], m_Specification.Samples, GL_RGBA8, GL_RGBA, m_Specification.Width, m_Specification.Height, static_cast<int>(i));
					break;
				case FramebufferTextureFormat::RED_INTEGER:
					Utils::AttachColorTexture(pending.ColorAttachments[i], m_Specification.Samples, GL_R32I, GL_RED_INTEGER, m_Specification.Width, m_Specification.Height, static_cast<int>(i));
					break;
				}
			}
		}

		if (m_DepthAttachmentSpecification.TextureFormat != FramebufferTextureFormat::None)
		{
			Utils::CreateTextures(multisample, &pending.DepthAttachment, 1);
			Utils::BindTexture(multisample, pending.DepthAttachment);
			switch (m_DepthAttachmentSpecification.TextureFormat)
			{
			case FramebufferTextureFormat::DEPTH24STENCIL8:
				Utils::AttachDepthTexture(pending.DepthAttachment, m_Specification.Samples, GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL_ATTACHMENT, m_Specification.Width, m_Specification.Height);
				break;
			case FramebufferTextureFormat::DEPTH32F:
				Utils::AttachDepthTexture(pending.DepthAttachment, m_Specification.Samples, GL_DEPTH_COMPONENT32F, GL_DEPTH_ATTACHMENT, m_Specification.Width, m_Specification.Height);
				if (!multisample) {
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
				}
				break;
			}
		}

		if (pending.ColorAttachments.size() > 1)
		{
			GLenum buffers[4] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3 };
			glDrawBuffers(static_cast<GLsizei>(pending.ColorAttachments.size()), buffers);
		}
		else if (pending.ColorAttachments.empty())
		{
			// Only depth-pass
			glDrawBuffer(GL_NONE);
			glReadBuffer(GL_NONE);
		}

		const GLenum framebufferStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
		if (framebufferStatus != GL_FRAMEBUFFER_COMPLETE)
		{
			TC_Core_Error("Framebuffer is incomplete (OpenGL status 0x{0:X})", framebufferStatus);
			return false;
		}

		if (multisample && !pending.ColorAttachments.empty())
		{
			// A multisampled color texture cannot be sampled or read back, so the
			// framebuffer resolves into single-sample copies that the engine can
			// hand to shaders and readbacks.
			const size_t count = pending.ColorAttachments.size();
			pending.ResolveAttachments.assign(count, 0);
			glCreateTextures(GL_TEXTURE_2D, static_cast<uint32_t>(count), pending.ResolveAttachments.data());
			glCreateFramebuffers(1, &pending.ResolveRendererID);
			glBindFramebuffer(GL_FRAMEBUFFER, pending.ResolveRendererID);
			GLenum resolveBuffers[4] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3 };
			for (size_t i = 0; i < count; ++i)
			{
				GLenum internalFormat = GL_RGBA8, format = GL_RGBA;
				if (!Utils::ColorTextureFormat(m_ColorAttachmentSpecifications[i].TextureFormat, internalFormat, format))
				{
					TC_Core_Error("Unsupported framebuffer format for multisample resolve");
					return false;
				}
				glBindTexture(GL_TEXTURE_2D, pending.ResolveAttachments[i]);
				glTexStorage2D(GL_TEXTURE_2D, 1, internalFormat, m_Specification.Width, m_Specification.Height);
				const bool integer = format == GL_RED_INTEGER;
				const GLenum filter = integer ? GL_NEAREST : GL_LINEAR;
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
				glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i), GL_TEXTURE_2D, pending.ResolveAttachments[i], 0);
			}
			glDrawBuffers(static_cast<GLsizei>(count), resolveBuffers);
			if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
			{
				TC_Core_Error("Multisample resolve framebuffer is incomplete");
				return false;
			}
			glBindFramebuffer(GL_FRAMEBUFFER, pending.RendererID);
		}

		const uint32_t oldRendererID = m_RendererID;
		const uint32_t newRendererID = pending.RendererID;
		std::vector<uint32_t> oldColorAttachments = std::move(m_ColorAttachments);
		const uint32_t oldDepthAttachment = m_DepthAttachment;
		const uint32_t oldResolveRendererID = m_ResolveRendererID;
		std::vector<uint32_t> oldResolveAttachments = std::move(m_ResolveAttachments);
		const uint32_t oldColorMipChain = m_ColorMipChain;

		m_RendererID = newRendererID;
		m_ColorAttachments = std::move(pending.ColorAttachments);
		m_DepthAttachment = pending.DepthAttachment;
		m_ResolveRendererID = pending.ResolveRendererID;
		m_ResolveAttachments = std::move(pending.ResolveAttachments);
		m_ColorMipChain = 0;
		m_ResolveDirty = multisample;
		pending.Release();

		framebufferState.MapFramebuffer(oldRendererID, m_RendererID);
		for (size_t i = 0; i < oldColorAttachments.size(); ++i)
			framebufferState.MapTexture(oldColorAttachments[i], m_ColorAttachments[i]);
		framebufferState.MapTexture(oldDepthAttachment, m_DepthAttachment);
		framebufferState.Restore();

		if (oldRendererID)
			glDeleteFramebuffers(1, &oldRendererID);
		if (oldResolveRendererID)
			glDeleteFramebuffers(1, &oldResolveRendererID);
		if (!oldColorAttachments.empty())
			glDeleteTextures(static_cast<GLsizei>(oldColorAttachments.size()), oldColorAttachments.data());
		if (!oldResolveAttachments.empty())
			glDeleteTextures(static_cast<GLsizei>(oldResolveAttachments.size()), oldResolveAttachments.data());
		if (oldDepthAttachment)
			glDeleteTextures(1, &oldDepthAttachment);
		if (oldColorMipChain)
			glDeleteTextures(1, &oldColorMipChain);
		const uint64_t profileBytes = static_cast<uint64_t>(m_Specification.Width)
			* m_Specification.Height * m_Specification.Samples * 4
			* (m_ColorAttachments.size() + (m_DepthAttachment ? 1 : 0));
		ProfileResourceTracker::Get().Framebuffer(oldRendererID ? 0 : 1,
			static_cast<int64_t>(profileBytes) - static_cast<int64_t>(m_ProfileBytes));
		m_ProfileBytes = profileBytes;
		return true;
	}

	void OpenGLFramebuffer::Bind()
	{
		if (!m_RendererID)
		{
			TC_Core_Error("Cannot bind an invalid framebuffer");
			return;
		}
		glBindFramebuffer(GL_FRAMEBUFFER, m_RendererID);
		glViewport(0, 0, m_Specification.Width, m_Specification.Height);
		if (m_Specification.Samples > 1)
			m_ResolveDirty = true;
	}

    void OpenGLFramebuffer::BindColorAttachment(uint32_t slot) const {
        BindColorAttachmentIndex(slot, 0);
    }
    void OpenGLFramebuffer::BindColorAttachmentIndex(uint32_t slot, uint32_t attachmentIndex) const {
        if (m_Specification.Samples > 1) {
            // A multisampled texture cannot be sampled, so shaders read the
            // resolved copy (or its mip chain when one was built).
            Resolve();
            glBindTextureUnit(slot, (attachmentIndex == 0 && m_ColorMipChain) ? m_ColorMipChain : m_ResolveAttachments.at(attachmentIndex));
            return;
        }
        glBindTextureUnit(slot, m_ColorAttachments.at(attachmentIndex));
    }
    void OpenGLFramebuffer::SetColorMipChain(const std::vector<Ref<Framebuffer>>& lowerLevels) {
        Utils::ScopedFramebufferState state;
        if (m_Specification.Samples > 1) {
            // A multisampled color texture cannot carry mip levels, so the chain
            // lives in its own single-sample texture and every level is copied
            // from a resolved source.
            if (!m_ColorMipChain) {
                glCreateTextures(GL_TEXTURE_2D, 1, &m_ColorMipChain);
                glBindTexture(GL_TEXTURE_2D, m_ColorMipChain);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, m_Specification.Width, m_Specification.Height, 0, GL_RGBA, GL_FLOAT, nullptr);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
            }
            glBindTexture(GL_TEXTURE_2D, m_ColorMipChain);
            Resolve();
            glBindFramebuffer(GL_READ_FRAMEBUFFER, m_ResolveRendererID);
            glReadBuffer(GL_COLOR_ATTACHMENT0);
            glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 0, 0, m_Specification.Width, m_Specification.Height, 0);
            uint32_t level = 1;
            for (const auto& source : lowerLevels) {
                auto& fbo = dynamic_cast<OpenGLFramebuffer&>(*source);
                fbo.Resolve();
                glBindFramebuffer(GL_READ_FRAMEBUFFER,
                    fbo.m_Specification.Samples > 1 ? fbo.m_ResolveRendererID : fbo.m_RendererID);
                glReadBuffer(GL_COLOR_ATTACHMENT0);
                const auto& extent = source->GetSpecification();
                glCopyTexImage2D(GL_TEXTURE_2D, level, GL_RGBA16F, 0, 0, extent.Width, extent.Height, 0);
                ++level;
            }
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, level - 1);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            return;
        }
        const auto texture = m_ColorAttachments.at(0);
        glBindTexture(GL_TEXTURE_2D, texture);
        GLint level = 0;
        for (const auto& source : lowerLevels) {
            ++level;
            const auto& extent = source->GetSpecification();
            auto& fbo = dynamic_cast<OpenGLFramebuffer&>(*source);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo.m_RendererID);
            glReadBuffer(GL_COLOR_ATTACHMENT0);
            glCopyTexImage2D(GL_TEXTURE_2D, level, GL_RGBA16F, 0, 0, extent.Width, extent.Height, 0);
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, level);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    }
	void OpenGLFramebuffer::BindDepthAttachment(uint32_t slot) const
	{
		if (!m_DepthAttachment || m_Specification.Samples != 1)
			throw std::logic_error("Depth sampling requires a single-sample depth attachment");
		glBindTextureUnit(slot, m_DepthAttachment);
	}

	void OpenGLFramebuffer::ClearDepth()
	{
		if (!m_DepthAttachment) return;
		const float depth = 1.0f;
		glClearNamedFramebufferfv(m_RendererID, GL_DEPTH, 0, &depth);
	}

	void OpenGLFramebuffer::ClearDepthRect(uint32_t x, uint32_t y, uint32_t width, uint32_t height)
	{
		if (!m_DepthAttachment || !width || !height || x >= m_Specification.Width || y >= m_Specification.Height) return;
		width = std::min(width, m_Specification.Width - x);
		height = std::min(height, m_Specification.Height - y);
		if (x == 0 && y == 0 && width == m_Specification.Width && height == m_Specification.Height)
		{
			ClearDepth();
			return;
		}
		GLint previousDraw = 0;
		glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDraw);
		GLboolean scissorWasEnabled = glIsEnabled(GL_SCISSOR_TEST);
		GLint previousScissor[4]{};
		glGetIntegerv(GL_SCISSOR_BOX, previousScissor);
		GLboolean previousDepthMask = GL_TRUE;
		glGetBooleanv(GL_DEPTH_WRITEMASK, &previousDepthMask);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_RendererID);
		glEnable(GL_SCISSOR_TEST);
		glScissor(static_cast<GLint>(x), static_cast<GLint>(y), static_cast<GLsizei>(width), static_cast<GLsizei>(height));
		glDepthMask(GL_TRUE);
		const float depth = 1.0f;
		glClearBufferfv(GL_DEPTH, 0, &depth);
		glDepthMask(previousDepthMask);
		glScissor(previousScissor[0], previousScissor[1], previousScissor[2], previousScissor[3]);
		if (!scissorWasEnabled)
			glDisable(GL_SCISSOR_TEST);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previousDraw);
	}

	void OpenGLFramebuffer::PresentToWindow(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
    {
        const bool multisample = m_Specification.Samples > 1 && m_ResolveRendererID != 0;
        if (multisample) Resolve();
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        const GLfloat black[4] = {0, 0, 0, 1};
        glClearBufferfv(GL_COLOR, 0, black);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, multisample ? m_ResolveRendererID : m_RendererID);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glBlitFramebuffer(0, 0, m_Specification.Width, m_Specification.Height,
            x, y, x+w, y+h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    }

    void OpenGLFramebuffer::Unbind()
	{
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
	}

	bool OpenGLFramebuffer::Resize(uint32_t width, uint32_t height)
	{
		if (width == 0 || height == 0 || width > Framebuffer::MaxFramebufferSize ||
			height > Framebuffer::MaxFramebufferSize)
		{
			TC_Core_Warn("Ignoring invalid framebuffer resize: {0}x{1}", width, height);
			return false;
		}
		if (width == m_Specification.Width && height == m_Specification.Height && m_RendererID)
			return true;

		const uint32_t previousWidth = m_Specification.Width;
		const uint32_t previousHeight = m_Specification.Height;
		m_Specification.Width = width;
		m_Specification.Height = height;

		try
		{
			if (!Invalidate())
			{
				m_Specification.Width = previousWidth;
				m_Specification.Height = previousHeight;
				return false;
			}
		}
		catch (...)
		{
			m_Specification.Width = previousWidth;
			m_Specification.Height = previousHeight;
			throw;
		}
		return true;
	}

	int OpenGLFramebuffer::ReadPixel(uint32_t attachmentIndex, int x, int y)
	{
		if (!m_RendererID || attachmentIndex >= m_ColorAttachments.size() ||
			x < 0 || y < 0 || x >= static_cast<int>(m_Specification.Width) || y >= static_cast<int>(m_Specification.Height))
		{
			TC_Core_Warn("Invalid framebuffer pixel read (attachment {0}, position {1},{2})", attachmentIndex, x, y);
			return -1;
		}
		if (m_Specification.Samples > 1)
		{
			TC_Core_Warn("ReadPixel requires a resolved single-sample framebuffer");
			return -1;
		}
		if (m_ColorAttachmentSpecifications[attachmentIndex].TextureFormat != FramebufferTextureFormat::RED_INTEGER)
		{
			TC_Core_Warn("ReadPixel only supports RED_INTEGER attachments");
			return -1;
		}

		glReadBuffer(GL_COLOR_ATTACHMENT0 + attachmentIndex);
		int pixelData = -1;
		glReadPixels(x, y, 1, 1, GL_RED_INTEGER, GL_INT, &pixelData);
		return pixelData;

	}

	namespace {
		std::atomic<uint64_t> s_AsyncPickRequests = 0, s_AsyncPickHits = 0, s_AsyncPickDropped = 0;
	}

	OpenGLFramebuffer::AsyncReadbackStats OpenGLFramebuffer::GetAsyncReadbackStats()
	{
		return { s_AsyncPickRequests.load(), s_AsyncPickHits.load(), s_AsyncPickDropped.load() };
	}

	void OpenGLFramebuffer::ReleasePixelReadbacks()
	{
		for (PixelReadbackSlot& slot : m_PixelReadbacks)
		{
			if (slot.Fence)
				glDeleteSync(static_cast<GLsync>(slot.Fence));
			if (slot.Buffer)
				glDeleteBuffers(1, &slot.Buffer);
			slot = {};
		}
	}

	bool OpenGLFramebuffer::RequestPixelReadback(uint32_t attachmentIndex, int x, int y,
		uint64_t sceneToken, uint64_t requestSeq)
	{
		if (!m_RendererID || attachmentIndex >= m_ColorAttachments.size() || m_Specification.Samples > 1
			|| m_ColorAttachmentSpecifications[attachmentIndex].TextureFormat != FramebufferTextureFormat::RED_INTEGER
			|| x < 0 || y < 0 || x >= static_cast<int>(m_Specification.Width)
			|| y >= static_cast<int>(m_Specification.Height)
			|| !glFenceSync || !glClientWaitSync)
			return false;

		// Prefer a free slot; otherwise drop the oldest pending request. Hover
		// picking only needs the newest answer, so replacing never waits.
		PixelReadbackSlot* chosen = nullptr;
		for (PixelReadbackSlot& slot : m_PixelReadbacks)
			if (!slot.Pending) { chosen = &slot; break; }
		if (!chosen)
		{
			chosen = &m_PixelReadbacks[0];
			for (PixelReadbackSlot& slot : m_PixelReadbacks)
				if (slot.RequestSeq < chosen->RequestSeq)
					chosen = &slot;
			s_AsyncPickDropped.fetch_add(1, std::memory_order_relaxed);
		}
		if (chosen->Fence)
		{
			glDeleteSync(static_cast<GLsync>(chosen->Fence));
			chosen->Fence = nullptr;
		}

		GLint previousReadFramebuffer = 0, previousPackBuffer = 0, previousReadBuffer = 0;
		glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
		glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &previousPackBuffer);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_RendererID);
		glGetIntegerv(GL_READ_BUFFER, &previousReadBuffer);
		if (!chosen->Buffer)
		{
			glGenBuffers(1, &chosen->Buffer);
			glBindBuffer(GL_PIXEL_PACK_BUFFER, chosen->Buffer);
			glBufferData(GL_PIXEL_PACK_BUFFER, sizeof(int), nullptr, GL_STREAM_READ);
		}
		else
			glBindBuffer(GL_PIXEL_PACK_BUFFER, chosen->Buffer);
		glReadBuffer(GL_COLOR_ATTACHMENT0 + attachmentIndex);
		glReadPixels(x, y, 1, 1, GL_RED_INTEGER, GL_INT, nullptr);
		chosen->Fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
		glReadBuffer(static_cast<GLenum>(previousReadBuffer));
		glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(previousPackBuffer));
		glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousReadFramebuffer));
		if (!chosen->Fence)
		{
			chosen->Pending = false;
			return false;
		}
		chosen->Pending = true;
		chosen->RequestSeq = requestSeq;
		chosen->SceneToken = sceneToken;
		chosen->Width = m_Specification.Width;
		chosen->Height = m_Specification.Height;
		chosen->X = x;
		chosen->Y = y;
		s_AsyncPickRequests.fetch_add(1, std::memory_order_relaxed);
		return true;
	}

	bool OpenGLFramebuffer::TryConsumePixelReadback(AsyncPixelPickResult& outResult)
	{
		outResult = {};
		bool found = false;
		for (PixelReadbackSlot& slot : m_PixelReadbacks)
		{
			if (!slot.Pending || !slot.Fence)
				continue;
			// Zero timeout: only poll. The flush bit makes sure the fence reaches
			// the GPU even when no buffer swap has happened since the request.
			const GLenum status = glClientWaitSync(static_cast<GLsync>(slot.Fence),
				GL_SYNC_FLUSH_COMMANDS_BIT, 0);
			if (status == GL_TIMEOUT_EXPIRED)
				continue;
			glDeleteSync(static_cast<GLsync>(slot.Fence));
			slot.Fence = nullptr;
			slot.Pending = false;
			if (status == GL_WAIT_FAILED)
				continue;
			// A resize replaced the attachment; the old answer has no meaning.
			if (slot.Width != m_Specification.Width || slot.Height != m_Specification.Height)
				continue;
			if (found && slot.RequestSeq < outResult.RequestSeq)
				continue;
			int value = -1;
			GLint previousCopyRead = 0;
			glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previousCopyRead);
			glBindBuffer(GL_COPY_READ_BUFFER, slot.Buffer);
			glGetBufferSubData(GL_COPY_READ_BUFFER, 0, sizeof(value), &value);
			glBindBuffer(GL_COPY_READ_BUFFER, static_cast<GLuint>(previousCopyRead));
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
		if (found)
			s_AsyncPickHits.fetch_add(1, std::memory_order_relaxed);
		return found;
	}

	bool OpenGLFramebuffer::ReadColorAttachment(uint32_t attachmentIndex, std::vector<uint8_t>& pixels)
	{
		pixels.clear();
		if (!m_RendererID || attachmentIndex >= m_ColorAttachments.size()
			|| (m_ColorAttachmentSpecifications[attachmentIndex].TextureFormat != FramebufferTextureFormat::RGBA8
                && m_ColorAttachmentSpecifications[attachmentIndex].TextureFormat != FramebufferTextureFormat::RGBA16F))
			return false;
		// A multisampled target is read through its resolved copy.
		const bool multisample = m_Specification.Samples > 1;
		if (multisample) Resolve();
		pixels.resize(size_t(m_Specification.Width) * m_Specification.Height * 4);
		GLint previousFramebuffer = 0, previousBuffer = 0, previousPackBuffer = 0;
		glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousFramebuffer);
		glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &previousPackBuffer);
		const GLenum packNames[] = {GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS};
		GLint packValues[4]{};
		for (size_t i = 0; i < 4; ++i) {
			glGetIntegerv(packNames[i], &packValues[i]);
			glPixelStorei(packNames[i], i == 0 ? 1 : 0);
		}
		glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, multisample ? m_ResolveRendererID : m_RendererID);
		glGetIntegerv(GL_READ_BUFFER, &previousBuffer);
		glReadBuffer(GL_COLOR_ATTACHMENT0 + attachmentIndex);
		glReadPixels(0, 0, m_Specification.Width, m_Specification.Height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
		glReadBuffer(previousBuffer);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, previousFramebuffer);
		glBindBuffer(GL_PIXEL_PACK_BUFFER, previousPackBuffer);
		for (size_t i = 0; i < 4; ++i) glPixelStorei(packNames[i], packValues[i]);
		return true;
	}

	void OpenGLFramebuffer::ClearAttachment(uint32_t attachmentIndex, int value)
	{
		if (attachmentIndex >= m_ColorAttachments.size())
		{
			TC_Core_Warn("Invalid framebuffer attachment clear: {0}", attachmentIndex);
			return;
		}

		auto& spec = m_ColorAttachmentSpecifications[attachmentIndex];
		if (spec.TextureFormat == FramebufferTextureFormat::RGBA8 || spec.TextureFormat == FramebufferTextureFormat::RGBA16F)
		{
			const uint8_t channel = static_cast<uint8_t>(std::clamp(value, 0, 255));
			const uint8_t clearValue[4] = { channel, channel, channel, channel };
			glClearTexImage(m_ColorAttachments[attachmentIndex], 0, GL_RGBA, GL_UNSIGNED_BYTE, clearValue);
		}
		else if (spec.TextureFormat == FramebufferTextureFormat::RED_INTEGER)
		{
			glClearTexImage(m_ColorAttachments[attachmentIndex], 0, GL_RED_INTEGER, GL_INT, &value);
		}
		else
		{
			TC_Core_Warn("Unsupported framebuffer attachment format for clearing");
			return;
		}
		if (m_Specification.Samples > 1)
			m_ResolveDirty = true;
	}

	uint32_t OpenGLFramebuffer::GetColorAttachmentRendererID(uint32_t index) const
	{
		if (index >= m_ColorAttachments.size())
		{
			TC_Core_Warn("Invalid framebuffer color attachment index: {0}", index);
			return 0;
		}

		if (m_Specification.Samples > 1)
		{
			// The multisampled texture cannot be sampled; hand out the copy.
			Resolve();
			return m_ResolveAttachments.at(index);
		}

		return m_ColorAttachments[index];
	}
}
