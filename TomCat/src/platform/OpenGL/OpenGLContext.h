#pragma once

#include "TomCat/Renderer/GraphicsContext.h"

#include <cstdint>

struct GLFWwindow;

namespace TomCat {

	class OpenGLContext : public GraphicsContext
	{
	public:

		OpenGLContext(GLFWwindow* windowHandle);

		virtual void Init() override;
		virtual void SwapBuffers() override;
		void SetVSync(bool enabled) override;

		// Fragment-stage texture units reported by the driver. Renderer2D sizes
		// its sampler array from this instead of assuming the 32 slots most
		// desktop drivers happen to expose.
		static uint32_t GetMaxTextureImageUnits();


	private:
		static uint32_t s_MaxTextureImageUnits;
		GLFWwindow* m_WindowHandle;
	};

}
