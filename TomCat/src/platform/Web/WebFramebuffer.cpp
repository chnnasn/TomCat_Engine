#include "tcpch.h"
#ifdef __EMSCRIPTEN__
#include "platform/OpenGL/OpenGLFramebuffer.h"
#include <GLES3/gl3.h>
#include <stdexcept>

namespace TomCat {
OpenGLFramebuffer::OpenGLFramebuffer(const FramebufferSpecification& spec) : m_Specification(spec) {
  if (!m_Specification.Samples) m_Specification.Samples = 1;
  if (m_Specification.Samples > 1) {
    GLint maxSamples = 1;
    glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
    if (static_cast<int>(m_Specification.Samples) > maxSamples)
      throw std::invalid_argument("Requested WebGL2 sample count exceeds GL_MAX_SAMPLES");
  }
  for (auto attachment : spec.Attachments.Attachments) {
    if (attachment.TextureFormat == FramebufferTextureFormat::DEPTH24STENCIL8 || attachment.TextureFormat == FramebufferTextureFormat::DEPTH32F) m_DepthAttachmentSpecification = attachment;
    else {
      if (m_Specification.Samples > 1 && attachment.TextureFormat == FramebufferTextureFormat::RED_INTEGER)
        throw std::invalid_argument("WebGL2 multisampled framebuffers do not support integer attachments");
      m_ColorAttachmentSpecifications.push_back(attachment);
    }
  }
  if (!spec.Width || !spec.Height || spec.Width > 8192 || spec.Height > 8192)
    throw std::invalid_argument("Invalid Web framebuffer dimensions");
  if (!Invalidate()) {
    const bool multisample = m_Specification.Samples > 1;
    if (m_RendererID) glDeleteFramebuffers(1, &m_RendererID);
    if (m_ResolveRendererID) glDeleteFramebuffers(1, &m_ResolveRendererID);
    if (!m_ColorAttachments.empty()) {
      if (multisample) glDeleteRenderbuffers(static_cast<GLsizei>(m_ColorAttachments.size()), m_ColorAttachments.data());
      else glDeleteTextures(static_cast<GLsizei>(m_ColorAttachments.size()), m_ColorAttachments.data());
    }
    if (!m_ResolveAttachments.empty())
      glDeleteTextures(static_cast<GLsizei>(m_ResolveAttachments.size()), m_ResolveAttachments.data());
    if (m_DepthAttachment) {
      if (multisample) glDeleteRenderbuffers(1, &m_DepthAttachment);
      else glDeleteTextures(1, &m_DepthAttachment);
    }
    throw std::runtime_error("Web framebuffer initialization failed");
  }
}
OpenGLFramebuffer::~OpenGLFramebuffer() {
  const bool multisample = m_Specification.Samples > 1;
  if (m_RendererID) glDeleteFramebuffers(1, &m_RendererID);
  if (m_ResolveRendererID) glDeleteFramebuffers(1, &m_ResolveRendererID);
  if (!m_ColorAttachments.empty()) {
    if (multisample) glDeleteRenderbuffers(static_cast<GLsizei>(m_ColorAttachments.size()), m_ColorAttachments.data());
    else glDeleteTextures(static_cast<GLsizei>(m_ColorAttachments.size()), m_ColorAttachments.data());
  }
  if (!m_ResolveAttachments.empty())
    glDeleteTextures(static_cast<GLsizei>(m_ResolveAttachments.size()), m_ResolveAttachments.data());
  if (m_DepthAttachment) {
    if (multisample) glDeleteRenderbuffers(1, &m_DepthAttachment);
    else glDeleteTextures(1, &m_DepthAttachment);
  }
}
bool OpenGLFramebuffer::Invalidate() {
  GLint oldDraw, oldRead, oldTexture, oldRenderbuffer;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oldDraw);
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &oldRead);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &oldTexture);
  glGetIntegerv(GL_RENDERBUFFER_BINDING, &oldRenderbuffer);
  const GLuint previous = m_RendererID;
  const bool multisample = m_Specification.Samples > 1;
  if (m_RendererID) { glDeleteFramebuffers(1, &m_RendererID); m_RendererID = 0; }
  if (m_ResolveRendererID) { glDeleteFramebuffers(1, &m_ResolveRendererID); m_ResolveRendererID = 0; }
  if (!m_ColorAttachments.empty()) {
    if (multisample) glDeleteRenderbuffers(static_cast<GLsizei>(m_ColorAttachments.size()), m_ColorAttachments.data());
    else glDeleteTextures(static_cast<GLsizei>(m_ColorAttachments.size()), m_ColorAttachments.data());
    m_ColorAttachments.clear();
  }
  if (!m_ResolveAttachments.empty()) {
    glDeleteTextures(static_cast<GLsizei>(m_ResolveAttachments.size()), m_ResolveAttachments.data());
    m_ResolveAttachments.clear();
  }
  if (m_DepthAttachment) {
    if (multisample) glDeleteRenderbuffers(1, &m_DepthAttachment);
    else glDeleteTextures(1, &m_DepthAttachment);
    m_DepthAttachment = 0;
  }
  glGenFramebuffers(1, &m_RendererID); glBindFramebuffer(GL_FRAMEBUFFER, m_RendererID);
  m_ColorAttachments.resize(m_ColorAttachmentSpecifications.size());
  std::vector<GLenum> buffers;
  if (multisample) {
    if (!m_ColorAttachments.empty())
      glGenRenderbuffers(static_cast<GLsizei>(m_ColorAttachments.size()), m_ColorAttachments.data());
    for (size_t i = 0; i < m_ColorAttachments.size(); ++i) {
      glBindRenderbuffer(GL_RENDERBUFFER, m_ColorAttachments[i]);
      glRenderbufferStorageMultisample(GL_RENDERBUFFER, static_cast<GLsizei>(m_Specification.Samples),
        GL_RGBA8, static_cast<GLsizei>(m_Specification.Width), static_cast<GLsizei>(m_Specification.Height));
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i),
        GL_RENDERBUFFER, m_ColorAttachments[i]);
      buffers.push_back(GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i));
    }
    if (m_DepthAttachmentSpecification.TextureFormat != FramebufferTextureFormat::None) {
      glGenRenderbuffers(1, &m_DepthAttachment);
      glBindRenderbuffer(GL_RENDERBUFFER, m_DepthAttachment);
      const bool depthOnly = m_DepthAttachmentSpecification.TextureFormat == FramebufferTextureFormat::DEPTH32F;
      glRenderbufferStorageMultisample(GL_RENDERBUFFER, static_cast<GLsizei>(m_Specification.Samples),
        depthOnly ? GL_DEPTH_COMPONENT32F : GL_DEPTH24_STENCIL8,
        static_cast<GLsizei>(m_Specification.Width), static_cast<GLsizei>(m_Specification.Height));
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, depthOnly ? GL_DEPTH_ATTACHMENT : GL_DEPTH_STENCIL_ATTACHMENT,
        GL_RENDERBUFFER, m_DepthAttachment);
    }
  } else {
    if (!m_ColorAttachments.empty())
      glGenTextures(static_cast<GLsizei>(m_ColorAttachments.size()), m_ColorAttachments.data());
    for (size_t i = 0; i < m_ColorAttachments.size(); ++i) {
      glBindTexture(GL_TEXTURE_2D, m_ColorAttachments[i]);
      const bool integer = m_ColorAttachmentSpecifications[i].TextureFormat == FramebufferTextureFormat::RED_INTEGER;
      glTexStorage2D(GL_TEXTURE_2D, 1, integer ? GL_R32I : GL_RGBA8, m_Specification.Width, m_Specification.Height);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i), GL_TEXTURE_2D, m_ColorAttachments[i], 0);
      buffers.push_back(GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i));
    }
    if (m_DepthAttachmentSpecification.TextureFormat != FramebufferTextureFormat::None) {
      glGenTextures(1, &m_DepthAttachment); glBindTexture(GL_TEXTURE_2D, m_DepthAttachment);
      const bool depthOnly = m_DepthAttachmentSpecification.TextureFormat == FramebufferTextureFormat::DEPTH32F;
      glTexStorage2D(GL_TEXTURE_2D, 1, depthOnly ? GL_DEPTH_COMPONENT32F : GL_DEPTH24_STENCIL8, m_Specification.Width, m_Specification.Height);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glFramebufferTexture2D(GL_FRAMEBUFFER, depthOnly ? GL_DEPTH_ATTACHMENT : GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, m_DepthAttachment, 0);
    }
  }
  if (!buffers.empty()) glDrawBuffers(static_cast<GLsizei>(buffers.size()), buffers.data());
  else { const GLenum none = GL_NONE; glDrawBuffers(1, &none); glReadBuffer(GL_NONE); }
  bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  if (ok && multisample && !m_ColorAttachments.empty()) {
    glGenFramebuffers(1, &m_ResolveRendererID);
    glBindFramebuffer(GL_FRAMEBUFFER, m_ResolveRendererID);
    m_ResolveAttachments.resize(m_ColorAttachments.size());
    glGenTextures(static_cast<GLsizei>(m_ResolveAttachments.size()), m_ResolveAttachments.data());
    for (size_t i = 0; i < m_ResolveAttachments.size(); ++i) {
      glBindTexture(GL_TEXTURE_2D, m_ResolveAttachments[i]);
      glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, m_Specification.Width, m_Specification.Height);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i),
        GL_TEXTURE_2D, m_ResolveAttachments[i], 0);
    }
    glDrawBuffers(static_cast<GLsizei>(buffers.size()), buffers.data());
    ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  }
  m_ResolveDirty = multisample;
  glBindRenderbuffer(GL_RENDERBUFFER, oldRenderbuffer);
  glBindTexture(GL_TEXTURE_2D, oldTexture);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previous && oldDraw == previous ? m_RendererID : oldDraw);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, previous && oldRead == previous ? m_RendererID : oldRead);
  return ok;
}
void OpenGLFramebuffer::Bind() {
  glBindFramebuffer(GL_FRAMEBUFFER, m_RendererID);
  glViewport(0, 0, m_Specification.Width, m_Specification.Height);
  if (m_Specification.Samples > 1) m_ResolveDirty = true;
}
void OpenGLFramebuffer::Resolve() const {
  if (m_Specification.Samples <= 1 || !m_ResolveRendererID || !m_ResolveDirty) return;
  GLint oldDraw = 0, oldRead = 0, oldReadBuffer = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oldDraw);
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &oldRead);
  glGetIntegerv(GL_READ_BUFFER, &oldReadBuffer);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, m_RendererID);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_ResolveRendererID);
  for (size_t i = 0; i < m_ColorAttachments.size(); ++i) {
    const GLenum attachment = GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i);
    glReadBuffer(attachment);
    glDrawBuffers(1, &attachment);
    glBlitFramebuffer(0, 0, static_cast<GLsizei>(m_Specification.Width), static_cast<GLsizei>(m_Specification.Height),
      0, 0, static_cast<GLsizei>(m_Specification.Width), static_cast<GLsizei>(m_Specification.Height),
      GL_COLOR_BUFFER_BIT, GL_NEAREST);
  }
  std::vector<GLenum> restoreBuffers;
  restoreBuffers.reserve(m_ColorAttachments.size());
  for (size_t i = 0; i < m_ColorAttachments.size(); ++i)
    restoreBuffers.push_back(GL_COLOR_ATTACHMENT0 + static_cast<GLenum>(i));
  if (!restoreBuffers.empty()) glDrawBuffers(static_cast<GLsizei>(restoreBuffers.size()), restoreBuffers.data());
  glBindFramebuffer(GL_READ_FRAMEBUFFER, oldRead);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, oldDraw);
  if (oldRead != 0 || oldReadBuffer == GL_BACK || oldReadBuffer == GL_NONE)
    glReadBuffer(static_cast<GLenum>(oldReadBuffer));
  m_ResolveDirty = false;
}
void OpenGLFramebuffer::Unbind() { glBindFramebuffer(GL_FRAMEBUFFER, 0); }
void OpenGLFramebuffer::PresentToWindow(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
  const bool multisample = m_Specification.Samples > 1 && m_ResolveRendererID != 0;
  if (multisample) Resolve();
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  const GLfloat black[4] = {0, 0, 0, 1};
  glClearBufferfv(GL_COLOR, 0, black);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, multisample ? m_ResolveRendererID : m_RendererID);
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  glBlitFramebuffer(0, 0, m_Specification.Width, m_Specification.Height,
      x, y, x + width, y + height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
}
void OpenGLFramebuffer::BindColorAttachment(uint32_t slot) const {
    BindColorAttachmentIndex(slot, 0);
}
void OpenGLFramebuffer::BindColorAttachmentIndex(uint32_t slot, uint32_t attachmentIndex) const {
    glActiveTexture(GL_TEXTURE0 + slot);
    if (m_Specification.Samples > 1) {
      Resolve();
      glBindTexture(GL_TEXTURE_2D, m_ResolveAttachments.at(attachmentIndex));
      return;
    }
    glBindTexture(GL_TEXTURE_2D, m_ColorAttachments.at(attachmentIndex));
}
void OpenGLFramebuffer::SetColorMipChain(const std::vector<Ref<Framebuffer>>&) {
    throw std::logic_error("Floating-point framebuffer mip chains require a desktop backend");
}
void OpenGLFramebuffer::BindDepthAttachment(uint32_t slot) const {
  if (!m_DepthAttachment || m_Specification.Samples > 1)
    throw std::logic_error("Depth sampling requires a single-sample depth attachment");
  glActiveTexture(GL_TEXTURE0 + slot);
  glBindTexture(GL_TEXTURE_2D, m_DepthAttachment);
}
void OpenGLFramebuffer::ClearDepth() {
  if (!m_DepthAttachment) return;
  GLint previous;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previous);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_RendererID);
  const float depth = 1.0f;
  glClearBufferfv(GL_DEPTH, 0, &depth);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previous);
}
void OpenGLFramebuffer::ClearDepthRect(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
  if (!m_DepthAttachment || !width || !height || x >= m_Specification.Width || y >= m_Specification.Height) return;
  width = std::min(width, m_Specification.Width - x);
  height = std::min(height, m_Specification.Height - y);
  if (x == 0 && y == 0 && width == m_Specification.Width && height == m_Specification.Height) { ClearDepth(); return; }
  GLint previous = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previous);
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
  if (!scissorWasEnabled) glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previous);
}
bool OpenGLFramebuffer::Resize(uint32_t width, uint32_t height) {
  if (!width || !height || width > 8192 || height > 8192) return false;
  if (width == m_Specification.Width && height == m_Specification.Height) return true;
  auto spec = m_Specification; spec.Width = width; spec.Height = height;
  try {
    OpenGLFramebuffer replacement(spec);
    GLint draw, read;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    const GLuint previous = m_RendererID;
    std::swap(m_RendererID, replacement.m_RendererID);
    std::swap(m_ResolveRendererID, replacement.m_ResolveRendererID);
    std::swap(m_ColorAttachments, replacement.m_ColorAttachments);
    std::swap(m_ResolveAttachments, replacement.m_ResolveAttachments);
    std::swap(m_DepthAttachment, replacement.m_DepthAttachment);
    std::swap(m_Specification, replacement.m_Specification);
    std::swap(m_ResolveDirty, replacement.m_ResolveDirty);
    if (draw == previous) { glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_RendererID); glViewport(0, 0, width, height); }
    if (read == previous) glBindFramebuffer(GL_READ_FRAMEBUFFER, m_RendererID);
    return true;
  } catch (const std::exception&) { return false; }
}
uint32_t OpenGLFramebuffer::GetColorAttachmentRendererID(uint32_t index) const {
  if (m_Specification.Samples > 1) {
    Resolve();
    return m_ResolveAttachments.at(index);
  }
  return m_ColorAttachments.at(index);
}
int OpenGLFramebuffer::ReadPixel(uint32_t index, int x, int y) {
  if (m_Specification.Samples > 1 || index >= m_ColorAttachments.size() || m_ColorAttachmentSpecifications[index].TextureFormat != FramebufferTextureFormat::RED_INTEGER || x < 0 || y < 0 || x >= m_Specification.Width || y >= m_Specification.Height) return -1;
  GLint old; glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &old); glBindFramebuffer(GL_READ_FRAMEBUFFER, m_RendererID);
  glReadBuffer(GL_COLOR_ATTACHMENT0 + index); int value = -1; glReadPixels(x, y, 1, 1, GL_RED_INTEGER, GL_INT, &value);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, old); return value;
}
bool OpenGLFramebuffer::ReadColorAttachment(uint32_t index, std::vector<uint8_t>& pixels) {
  pixels.clear();
  if (!m_RendererID || index >= m_ColorAttachments.size()
      || m_ColorAttachmentSpecifications[index].TextureFormat != FramebufferTextureFormat::RGBA8) return false;
  const bool multisample = m_Specification.Samples > 1 && m_ResolveRendererID != 0;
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
  glReadBuffer(GL_COLOR_ATTACHMENT0 + index);
  glReadPixels(0, 0, m_Specification.Width, m_Specification.Height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
  glReadBuffer(previousBuffer);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, previousFramebuffer);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, previousPackBuffer);
  for (size_t i = 0; i < 4; ++i) glPixelStorei(packNames[i], packValues[i]);
  return true;
}
void OpenGLFramebuffer::ClearAttachment(uint32_t index, int value) {
  if (index >= m_ColorAttachments.size()) throw std::out_of_range("Framebuffer attachment");
  GLint old; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &old); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_RendererID);
  if (m_ColorAttachmentSpecifications[index].TextureFormat == FramebufferTextureFormat::RED_INTEGER) {
    GLint values[4] = {value, value, value, value}; glClearBufferiv(GL_COLOR, index, values);
  } else { GLfloat values[4] = {float(value), float(value), float(value), float(value)}; glClearBufferfv(GL_COLOR, index, values); }
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, old);
  if (m_Specification.Samples > 1) m_ResolveDirty = true;
}
}
#endif // __EMSCRIPTEN__
