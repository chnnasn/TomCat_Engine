#include "tcpch.h"

#include "OpenGLContext.h"

#include <GLFW/glfw3.h>

#include <glad/glad.h>
#include <stdexcept>

namespace TomCat {
	// Matches the renderer's compile-time ceiling until a context reports its own
	// limit. Rendering never starts without a context, so this is only a guard
	// against early capability queries.
	uint32_t OpenGLContext::s_MaxTextureImageUnits = 32;

	uint32_t OpenGLContext::GetMaxTextureImageUnits()
	{
		return s_MaxTextureImageUnits;
	}

	void OpenGLContext::SetVSync(bool enabled) { glfwSwapInterval(enabled ? 1 : 0); }

	OpenGLContext::OpenGLContext(GLFWwindow* WindowHandle) : m_WindowHandle(WindowHandle)
	{

		if (!WindowHandle)
			throw std::invalid_argument("OpenGLContext requires a valid window handle");
	}

	void OpenGLContext::Init()
	{
		TC_PROFILE_FUNCTION();

		glfwMakeContextCurrent(m_WindowHandle);
		int status = gladLoadGLLoader((GLADloadproc)glfwGetProcAddress);
		if (!status)
			throw std::runtime_error("Failed to initialize Glad");
        // GL 4.6 only adds native SPIR-V shader specialization; without it
        // OpenGLShader::CreateProgram transpiles SPIR-V to GLSL 450 instead.
        if (!GLAD_GL_VERSION_4_5)
            throw std::runtime_error("TomCat requires OpenGL 4.5 or newer");

		TC_Core_Info("OpenGL Info");
		TC_Core_Info("Vendor: {0}", reinterpret_cast<const char*>(glGetString(GL_VENDOR)));
		TC_Core_Info("Renderer: {0}", reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
		TC_Core_Info("Version: {0}", reinterpret_cast<const char*>(glGetString(GL_VERSION)));

		// GL_MAX_TEXTURE_IMAGE_UNITS is the fragment-stage limit; the sprite
		// batcher binds every texture slot there. OpenGL 4.5 guarantees only 16,
		// so the renderer must not hard-code 32.
		GLint textureUnits = 0;
		glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &textureUnits);
		s_MaxTextureImageUnits = textureUnits > 0
			? static_cast<uint32_t>(textureUnits) : 32u;
		TC_Core_Info("Fragment texture units: {0}", s_MaxTextureImageUnits);
	}

	void OpenGLContext::SwapBuffers()
	{
		TC_PROFILE_FUNCTION();

		glfwSwapBuffers(m_WindowHandle);

	}

}
