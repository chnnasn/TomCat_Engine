#include "tcpch.h"

#include "OpenGLRendererAPI.h"

#include "OpenGLApi.h"
#include "OpenGLFramebuffer.h"
#include "OpenGLProfiler.h"
#include "OpenGLVertexArray.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace TomCat {

    namespace {
        class OpenGLRenderState final : public RenderState {
        public:
            explicit OpenGLRenderState(int maxDrawBuffers) {
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &m_Draw);
                glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &m_Read);
                glGetIntegerv(GL_READ_BUFFER, &m_ReadBuffer);
                m_DrawReadBuffer = m_ReadBuffer;
                if (m_Draw != m_Read) {
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_Draw);
                    glGetIntegerv(GL_READ_BUFFER, &m_DrawReadBuffer);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_Read);
                }
                glGetIntegerv(GL_VIEWPORT, m_Viewport);
                glGetIntegerv(GL_DEPTH_FUNC, &m_DepthFunction);
                glGetIntegerv(GL_CURRENT_PROGRAM, &m_Program);
                glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &m_VertexArray);
                glGetIntegerv(GL_ACTIVE_TEXTURE, &m_ActiveTexture);
                glGetIntegerv(GL_FRONT_FACE, &m_FrontFace);
                glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &m_ArrayBuffer);
                glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &m_UniformBuffer);
                glGetFloatv(GL_COLOR_CLEAR_VALUE, m_ClearColor);
                glGetBooleanv(GL_DEPTH_WRITEMASK, &m_DepthWrite);
                m_Depth = glIsEnabled(GL_DEPTH_TEST);
                m_Blend = glIsEnabled(GL_BLEND);
                glGetIntegerv(GL_BLEND_SRC_RGB,&m_BlendFactors[0]); glGetIntegerv(GL_BLEND_DST_RGB,&m_BlendFactors[1]);
                glGetIntegerv(GL_BLEND_SRC_ALPHA,&m_BlendFactors[2]); glGetIntegerv(GL_BLEND_DST_ALPHA,&m_BlendFactors[3]);
                m_Cull = glIsEnabled(GL_CULL_FACE);
                m_Scissor = glIsEnabled(GL_SCISSOR_TEST);
                m_Stencil = glIsEnabled(GL_STENCIL_TEST);
                m_DrawBuffers.assign(static_cast<size_t>(m_Draw ? maxDrawBuffers : 1), GL_NONE);
                for (size_t i = 0; i < m_DrawBuffers.size(); ++i) {
                    GLint value = 0;
                    glGetIntegerv(GL_DRAW_BUFFER0 + static_cast<GLenum>(i), &value);
                    m_DrawBuffers[i] = static_cast<GLenum>(value);
                }
                for (uint32_t slot = 0; slot < std::size(m_Textures); ++slot) {
                    glActiveTexture(GL_TEXTURE0 + slot);
                    glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_Textures[slot]);
                    if (slot < std::size(m_Uniforms)) glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, slot, &m_Uniforms[slot]);
                }
                glActiveTexture(m_ActiveTexture);
            }
            bool BindHdrSource(uint32_t colorSlot,uint32_t depthSlot) const override {
#ifdef TC_PLATFORM_WEB
                (void)colorSlot; (void)depthSlot;
                return false;
#else
                if(!m_Draw) return false;
                GLint color=0,depth=0,type=0,format=0,width=0,height=0;
                glGetNamedFramebufferAttachmentParameteriv(m_Draw,GL_COLOR_ATTACHMENT0,GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE,&type);
                if(type!=GL_TEXTURE) return false;
                glGetNamedFramebufferAttachmentParameteriv(m_Draw,GL_COLOR_ATTACHMENT0,GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME,&color);
                glGetTextureLevelParameteriv(color,0,GL_TEXTURE_INTERNAL_FORMAT,&format);
                if(format!=GL_RGBA16F) return false;
                glGetTextureLevelParameteriv(color,0,GL_TEXTURE_WIDTH,&width);
                glGetTextureLevelParameteriv(color,0,GL_TEXTURE_HEIGHT,&height);
                if(m_Viewport[0] || m_Viewport[1] || width!=m_Viewport[2] || height!=m_Viewport[3]) return false;
                glGetNamedFramebufferAttachmentParameteriv(m_Draw,GL_DEPTH_ATTACHMENT,GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE,&type);
                if(type!=GL_TEXTURE) return false;
                glGetNamedFramebufferAttachmentParameteriv(m_Draw,GL_DEPTH_ATTACHMENT,GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME,&depth);
                glBindTextureUnit(colorSlot,color); glBindTextureUnit(depthSlot,depth);
                return true;
#endif
            }
            void SelectOutputs(bool color, bool picking) override {
                auto buffers=m_DrawBuffers;
                for(size_t i=0;i<buffers.size();++i)
                    if ((i==0 && !color) || (i==1 && !picking) || i>1) buffers[i]=GL_NONE;
                glDrawBuffers(static_cast<GLsizei>(buffers.size()),buffers.data());
            }
            void SetOutputMask(uint32_t mask) override {
#ifndef TC_PLATFORM_WEB
                GLint draw = 0;
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
                if (!draw) return;
                GLenum buffers[4] = {
                    (mask & 1u) ? static_cast<GLenum>(GL_COLOR_ATTACHMENT0) : static_cast<GLenum>(GL_NONE),
                    (mask & 2u) ? static_cast<GLenum>(GL_COLOR_ATTACHMENT1) : static_cast<GLenum>(GL_NONE),
                    (mask & 4u) ? static_cast<GLenum>(GL_COLOR_ATTACHMENT2) : static_cast<GLenum>(GL_NONE),
                    (mask & 8u) ? static_cast<GLenum>(GL_COLOR_ATTACHMENT3) : static_cast<GLenum>(GL_NONE)
                };
                glDrawBuffers(4, buffers);
#else
                (void)mask;
#endif
            }
            bool CopyToTarget(const Ref<Framebuffer>& dst) const override {
#ifdef TC_PLATFORM_WEB
                (void)dst;
                return false;
#else
                if (!m_Draw || !dst) return false;
                auto* glDst = dynamic_cast<OpenGLFramebuffer*>(dst.get());
                if (!glDst || !glDst->GetFramebufferRendererID()) return false;
                const auto& spec = glDst->GetSpecification();
                if (m_Viewport[0] || m_Viewport[1] || static_cast<uint32_t>(m_Viewport[2]) != spec.Width
                    || static_cast<uint32_t>(m_Viewport[3]) != spec.Height) return false;
                GLint prevDraw = 0, prevRead = 0, prevReadBuf = 0;
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw);
                glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
                glGetIntegerv(GL_READ_BUFFER, &prevReadBuf);
                const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
                glDisable(GL_SCISSOR_TEST);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, m_Draw);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, glDst->GetFramebufferRendererID());
                const GLsizei w = static_cast<GLsizei>(spec.Width), h = static_cast<GLsizei>(spec.Height);
                glReadBuffer(GL_COLOR_ATTACHMENT0);
                glDrawBuffer(GL_COLOR_ATTACHMENT0);
                glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                GLint type1 = GL_NONE;
                glGetNamedFramebufferAttachmentParameteriv(m_Draw, GL_COLOR_ATTACHMENT1, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type1);
                if (type1 != GL_NONE && glDst->GetColorAttachmentCount() > 1) {
                    glReadBuffer(GL_COLOR_ATTACHMENT1);
                    glDrawBuffer(GL_COLOR_ATTACHMENT1);
                    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                }
                glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
                GLenum dstBuffers[4] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3 };
                glDrawBuffers(static_cast<GLsizei>(std::min<size_t>(4, glDst->GetColorAttachmentCount())), dstBuffers);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, prevRead);
                glReadBuffer(prevReadBuf);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prevDraw);
                if (scissor) glEnable(GL_SCISSOR_TEST);
                return true;
#endif
            }
            bool CopyDepthAndPickingFrom(const Ref<Framebuffer>& src) const override {
#ifdef TC_PLATFORM_WEB
                (void)src;
                return false;
#else
                if (!m_Draw || !src) return false;
                auto* glSrc = dynamic_cast<OpenGLFramebuffer*>(src.get());
                if (!glSrc || !glSrc->GetFramebufferRendererID()) return false;
                const auto& spec = glSrc->GetSpecification();
                if (m_Viewport[0] || m_Viewport[1] || static_cast<uint32_t>(m_Viewport[2]) != spec.Width
                    || static_cast<uint32_t>(m_Viewport[3]) != spec.Height) return false;
                GLint prevDraw = 0, prevRead = 0, prevReadBuf = 0;
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw);
                glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
                glGetIntegerv(GL_READ_BUFFER, &prevReadBuf);
                const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
                glDisable(GL_SCISSOR_TEST);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, glSrc->GetFramebufferRendererID());
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_Draw);
                const GLsizei w = static_cast<GLsizei>(spec.Width), h = static_cast<GLsizei>(spec.Height);
                GLint type1 = GL_NONE;
                glGetNamedFramebufferAttachmentParameteriv(m_Draw, GL_COLOR_ATTACHMENT1, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type1);
                if (type1 != GL_NONE && glSrc->GetColorAttachmentCount() > 1) {
                    glReadBuffer(GL_COLOR_ATTACHMENT1);
                    glDrawBuffer(GL_COLOR_ATTACHMENT1);
                    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                }
                glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
                glDrawBuffers(static_cast<GLsizei>(m_DrawBuffers.size()), m_DrawBuffers.data());
                glBindFramebuffer(GL_READ_FRAMEBUFFER, prevRead);
                glReadBuffer(prevReadBuf);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prevDraw);
                if (scissor) glEnable(GL_SCISSOR_TEST);
                return true;
#endif
            }
            void RestoreTarget() override {
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_Draw);
                glDrawBuffers(static_cast<GLsizei>(m_DrawBuffers.size()), m_DrawBuffers.data());
                if (m_Draw != m_Read) {
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_Draw);
                    glReadBuffer(m_DrawReadBuffer);
                }
                glBindFramebuffer(GL_READ_FRAMEBUFFER, m_Read);
                glReadBuffer(m_ReadBuffer);
                glViewport(m_Viewport[0], m_Viewport[1], m_Viewport[2], m_Viewport[3]);
            }
            ~OpenGLRenderState() override {
                RestoreTarget();
                glDepthFunc(m_DepthFunction);
                glDepthMask(m_DepthWrite);
                SetEnabled(GL_DEPTH_TEST, m_Depth);
                glBlendFuncSeparate(m_BlendFactors[0],m_BlendFactors[1],m_BlendFactors[2],m_BlendFactors[3]);
                SetEnabled(GL_BLEND, m_Blend);
                SetEnabled(GL_CULL_FACE, m_Cull);
                SetEnabled(GL_SCISSOR_TEST, m_Scissor);
                SetEnabled(GL_STENCIL_TEST, m_Stencil);
                glClearColor(m_ClearColor[0], m_ClearColor[1], m_ClearColor[2], m_ClearColor[3]);
                glFrontFace(m_FrontFace);
                glBindBuffer(GL_ARRAY_BUFFER, m_ArrayBuffer);
                glUseProgram(m_Program);
                glBindVertexArray(m_VertexArray);
                for (uint32_t slot = 0; slot < std::size(m_Textures); ++slot) {
                    glActiveTexture(GL_TEXTURE0 + slot);
                    glBindTexture(GL_TEXTURE_2D, m_Textures[slot]);
                    if (slot < std::size(m_Uniforms)) glBindBufferBase(GL_UNIFORM_BUFFER, slot, m_Uniforms[slot]);
                }
                glBindBuffer(GL_UNIFORM_BUFFER, m_UniformBuffer);
                glActiveTexture(m_ActiveTexture);
            }
        private:
            static void SetEnabled(GLenum capability, bool enabled) {
                if (enabled) glEnable(capability);
                else glDisable(capability);
            }
            GLint m_BlendFactors[4]{};
            GLint m_Draw{}, m_Read{}, m_ReadBuffer{}, m_DrawReadBuffer{};
            GLint m_Viewport[4]{}, m_DepthFunction{}, m_Program{}, m_VertexArray{};
            GLint m_ActiveTexture{}, m_UniformBuffer{}, m_FrontFace{}, m_ArrayBuffer{}, m_Textures[22]{}, m_Uniforms[5]{};
            GLfloat m_ClearColor[4]{};
            GLboolean m_Depth{}, m_Blend{}, m_Cull{}, m_DepthWrite{};
            bool m_Scissor = false, m_Stencil = false;
            std::vector<GLenum> m_DrawBuffers;
        };

        class OpenGLColorTargetCopy final : public ColorTargetCopy {
        public:
            explicit OpenGLColorTargetCopy(TextureFilterMode filter)
                : m_Nearest(filter == TextureFilterMode::Nearest) {}
            ~OpenGLColorTargetCopy() override {
                if (m_Texture) glDeleteTextures(1, &m_Texture);
                if (m_Framebuffer) glDeleteFramebuffers(1, &m_Framebuffer);
            }
            bool CaptureCurrentTarget() override {
                GLint viewport[4]{};
                glGetIntegerv(GL_VIEWPORT, viewport);
                if (viewport[2] <= 0 || viewport[3] <= 0)
                    return false;

                GLint draw = 0, read = 0, readBuffer = 0, drawReadBuffer = 0;
                GLint activeTexture = 0, boundTexture = 0;
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
                glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
                glGetIntegerv(GL_READ_BUFFER, &readBuffer);
                drawReadBuffer = readBuffer;
                if (draw != read) {
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, draw);
                    glGetIntegerv(GL_READ_BUFFER, &drawReadBuffer);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
                }
                glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
                glActiveTexture(GL_TEXTURE0);
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTexture);
                const bool scissor = glIsEnabled(GL_SCISSOR_TEST);

                struct ScopeRestore {
                    GLint Draw, Read, ReadBuffer, DrawReadBuffer, ActiveTexture, BoundTexture;
                    bool Scissor;
                    ~ScopeRestore() {
                        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, Draw);
                        if (Draw != Read) {
                            glBindFramebuffer(GL_READ_FRAMEBUFFER, Draw);
                            glReadBuffer(DrawReadBuffer);
                        }
                        glBindFramebuffer(GL_READ_FRAMEBUFFER, Read);
                        glReadBuffer(ReadBuffer);
                        glActiveTexture(GL_TEXTURE0);
                        glBindTexture(GL_TEXTURE_2D, BoundTexture);
                        glActiveTexture(ActiveTexture);
                        if (Scissor) glEnable(GL_SCISSOR_TEST);
                        else glDisable(GL_SCISSOR_TEST);
                    }
                } restore{draw, read, readBuffer, drawReadBuffer, activeTexture, boundTexture, scissor};

                if (!m_Texture || m_Width != viewport[2] || m_Height != viewport[3]) {
                    m_FramebufferComplete = false;
                    // A fresh image also makes allocation failure incomplete, instead of
                    // accidentally accepting a complete texture with the previous size.
                    if (m_Texture) glDeleteTextures(1, &m_Texture);
                    m_Texture = 0;
                    glGenTextures(1, &m_Texture);
                    if (!m_Texture) return false;
                    glBindTexture(GL_TEXTURE_2D, m_Texture);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, viewport[2], viewport[3],
                        0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                    const GLint filter = m_Nearest ? GL_NEAREST : GL_LINEAR;
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                    m_Width = viewport[2];
                    m_Height = viewport[3];
                } else {
                    glBindTexture(GL_TEXTURE_2D, m_Texture);
                }

                if (!m_Framebuffer) {
                    m_FramebufferComplete = false;
                    glGenFramebuffers(1, &m_Framebuffer);
                }
                if (!m_Framebuffer) return false;

                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_Framebuffer);
                // This framebuffer and its draw buffers are private to this copy target.
                // Only resource/storage changes invalidate completeness; ordinary frames do not.
                if (!m_FramebufferComplete) {
                    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                        GL_TEXTURE_2D, m_Texture, 0);
                    const GLenum destination = GL_COLOR_ATTACHMENT0;
                    glDrawBuffers(1, &destination);
                    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                        m_Width = m_Height = 0; // retry storage allocation next time
                        return false;
                    }
                    m_FramebufferComplete = true;
                }

                glBindFramebuffer(GL_READ_FRAMEBUFFER, draw);
                glReadBuffer(draw ? GL_COLOR_ATTACHMENT0 : GL_BACK);
                glDisable(GL_SCISSOR_TEST);
                glBlitFramebuffer(viewport[0], viewport[1],
                    viewport[0] + viewport[2], viewport[1] + viewport[3],
                    0, 0, viewport[2], viewport[3], GL_COLOR_BUFFER_BIT, GL_NEAREST);
                return true;
            }
            void Bind(uint32_t slot) const override {
                if (!m_Texture) return;
                glActiveTexture(GL_TEXTURE0 + slot);
                glBindTexture(GL_TEXTURE_2D, m_Texture);
            }
        private:
            bool m_Nearest = false;
            uint32_t m_Texture = 0;
            uint32_t m_Framebuffer = 0;
            int m_Width = 0;
            int m_Height = 0;
            bool m_FramebufferComplete = false;
        };
    }

    OpenGLRendererAPI::~OpenGLRendererAPI() {
        if (m_FullscreenVAO)
            glDeleteVertexArrays(1, &m_FullscreenVAO);
    }

    Scope<RenderState> OpenGLRendererAPI::CaptureState() {
        return CreateScope<OpenGLRenderState>(m_MaxDrawBuffers);
    }
    Scope<ColorTargetCopy> OpenGLRendererAPI::CreateColorTargetCopy(TextureFilterMode filter) {
        return CreateScope<OpenGLColorTargetCopy>(filter);
    }
    void OpenGLRendererAPI::DrawFullscreenColorPass() {
        if (!m_FullscreenVAO)
            glGenVertexArrays(1, &m_FullscreenVAO);
        if (!m_FullscreenVAO)
            return;
        GLint draw = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
        const GLenum output = draw ? GL_COLOR_ATTACHMENT0 : GL_BACK;
        glDrawBuffers(1, &output);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_CULL_FACE);
        glBindVertexArray(m_FullscreenVAO);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        FrameProfiler::Get().RecordDraw(3);
    }
    void OpenGLRendererAPI::BeginGpuPass(const char* name) { OpenGLProfiler::BeginPass(name); }
    void OpenGLRendererAPI::EndGpuPass() { OpenGLProfiler::EndPass(); }
    void OpenGLRendererAPI::EmitResourceBarrier(uint8_t fromUsage, uint8_t toUsage, bool) {
#ifndef TC_PLATFORM_WEB
        // Ordinary FBO attachment writes -> texture reads are coherent in OpenGL 4.6;
        // emit targeted memory barriers only when coherent shader-image/storage/framebuffer hazards exist.
        if (fromUsage == 6) {
            GLbitfield bits = 0;
            if (toUsage == 1 || toUsage == 3) bits |= GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT;
            if (toUsage == 2 || toUsage == 4 || toUsage == 8) bits |= GL_FRAMEBUFFER_BARRIER_BIT;
            if (toUsage == 5 || toUsage == 6) bits |= GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT;
            if (bits) glMemoryBarrier(bits);
        } else if ((fromUsage == 2 || fromUsage == 4) && (toUsage == 5 || toUsage == 6)) {
            glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
        }
#else
        (void)fromUsage; (void)toUsage;
#endif
    }
    void OpenGLRendererAPI::SetDepthWrite(bool enabled) { glDepthMask(enabled ? GL_TRUE : GL_FALSE); }
    void OpenGLRendererAPI::SetDepthLessEqual(bool enabled) { glDepthFunc(enabled ? GL_LEQUAL : GL_LESS); }
    void OpenGLRendererAPI::SetAdditive(bool enabled) {
        glBlendFuncSeparate(GL_SRC_ALPHA,enabled?GL_ONE:GL_ONE_MINUS_SRC_ALPHA,GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    }
    void OpenGLRendererAPI::SetBlending(bool enabled) {
        if (enabled) glEnable(GL_BLEND);
        else glDisable(GL_BLEND);
    }
    void OpenGLRendererAPI::SetCullFaces(bool enabled) {
        if (enabled) glEnable(GL_CULL_FACE);
        else glDisable(GL_CULL_FACE);
    }

	void OpenGLRendererAPI::Init()
	{
		TC_PROFILE_FUNCTION();

        glGetIntegerv(GL_MAX_DRAW_BUFFERS,&m_MaxDrawBuffers);
        m_MaxDrawBuffers=std::max(m_MaxDrawBuffers,1);
#ifdef TC_PLATFORM_WEB
        // Application creates/makes current its WebWindow before Renderer::Init.
        // Seed from this context once, including after a renderer restart.
        glGetFloatv(GL_COLOR_CLEAR_VALUE,&m_ClearColor.x);
#endif

		glEnable(GL_BLEND);
		// Straight-color textures need source-over coverage, not alpha squared.
		glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

		glEnable(GL_DEPTH_TEST);
	}

	glm::uvec2 OpenGLRendererAPI::GetViewportSize() const {
		GLint viewport[4]; glGetIntegerv(GL_VIEWPORT, viewport);
		return {viewport[2], viewport[3]};
	}
	void OpenGLRendererAPI::SetViewport(uint32_t x, uint32_t y, uint32_t width, uint32_t height)
	{
		glViewport(x, y, width, height);
	}

	void OpenGLRendererAPI::SetClearColor(const glm::vec4& color)
	{
		glClearColor(color.r, color.g, color.b, color.a);
#ifdef TC_PLATFORM_WEB
        if (std::isfinite(color.r) && std::isfinite(color.g)
            && std::isfinite(color.b) && std::isfinite(color.a)) {
            // glClearColor clamps its stored state; clearBufferfv does not.
            m_ClearColor={std::clamp(color.r,0.0f,1.0f),std::clamp(color.g,0.0f,1.0f),
                std::clamp(color.b,0.0f,1.0f),std::clamp(color.a,0.0f,1.0f)};
        } else {
            // Keep the existing GL/API behavior for NaN/Infinity, rather than
            // introducing a different validation or guessed NaN conversion.
            glGetFloatv(GL_COLOR_CLEAR_VALUE,&m_ClearColor.x);
        }
#endif
	}

	void OpenGLRendererAPI::Clear()
	{
#ifdef TC_PLATFORM_WEB
        // The editor's framebuffer mixes RGBA and integer picking attachments.
        // WebGL rejects a floating-point glClear across both attachment types.
        // Picking is cleared explicitly by the framebuffer owner.
        glClearBufferfv(GL_COLOR, 0, &m_ClearColor.x);
        glClear(GL_DEPTH_BUFFER_BIT);
#else
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
#endif
	}

	void OpenGLRendererAPI::SetDepthTest(bool enabled)
	{
		if (enabled)
			glEnable(GL_DEPTH_TEST);
		else
			glDisable(GL_DEPTH_TEST);
	}

	void OpenGLRendererAPI::DrawIndexed(const Ref<VertexArray>& vertexArray, uint32_t indexCount)
	{
		if (!vertexArray || !vertexArray->GetIndexBuffer())
		{
			TC_Core_Error("DrawIndexed requires a vertex array with an index buffer");
			return;
		}

		const uint32_t count = indexCount ? indexCount : vertexArray->GetIndexBuffer()->GetCount();
		if (count == 0)
			return;

		vertexArray->Bind();
		glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT, nullptr);
		FrameProfiler::Get().RecordDraw(count);
	}

    void OpenGLRendererAPI::SetFrontClockwise(bool clockwise)
    {
        glFrontFace(clockwise ? GL_CW : GL_CCW);
    }

    void OpenGLRendererAPI::DrawIndexedInstanced(const Ref<VertexArray>& array, uint32_t count,
        uint32_t instances, uint32_t first)
    {
        if (!array || !array->GetIndexBuffer() || !instances) return;
        if (!count) count = array->GetIndexBuffer()->GetCount();
        array->Bind();
#ifndef TC_PLATFORM_WEB
        if (first && glDrawElementsInstancedBaseInstance) {
            glDrawElementsInstancedBaseInstance(GL_TRIANGLES, count, GL_UNSIGNED_INT, nullptr, instances, first);
        } else
#endif
        {
            const auto& vao = static_cast<const OpenGLVertexArray&>(*array);
            if (first) vao.SetFirstInstance(first);
            glDrawElementsInstanced(GL_TRIANGLES, count, GL_UNSIGNED_INT, nullptr, instances);
            if (first) vao.SetFirstInstance(0);
        }
        FrameProfiler::Get().RecordDraw(count * instances);
    }

	void OpenGLRendererAPI::DrawLines(const Ref<VertexArray>& vertexArray, uint32_t vertexCount)
	{
		if (!vertexArray)
		{
			TC_Core_Error("DrawLines requires a vertex array");
			return;
		}

		if (vertexCount == 0)
			return;

		vertexArray->Bind();
		glDrawArrays(GL_LINES, 0, vertexCount);
		FrameProfiler::Get().RecordDraw(vertexCount);
	}

	void OpenGLRendererAPI::SetLineWidth(float width)
	{
		if (!std::isfinite(width) || width <= 0.0f)
		{
			TC_Core_Error("SetLineWidth requires a finite width greater than zero");
			return;
		}

		glLineWidth(width);
	}

}
