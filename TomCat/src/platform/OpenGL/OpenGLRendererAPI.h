#pragma once

#include "TomCat/Renderer/RendererAPI.h"

namespace TomCat{

	class OpenGLRendererAPI : public RendererAPI {

	public:
		~OpenGLRendererAPI() override;

		virtual void Init() override;

		glm::uvec2 GetViewportSize() const override;
		virtual void SetViewport(uint32_t x, uint32_t y, uint32_t width, uint32_t height) override;

		virtual void SetClearColor(const glm::vec4& color)override;
		virtual void Clear() override;
		virtual void SetDepthTest(bool enabled) override;
		void SetDepthWrite(bool enabled) override;
		void SetDepthLessEqual(bool enabled) override;
		void SetAdditive(bool enabled) override;
        void SetBlending(bool enabled) override;
		void SetCullFaces(bool enabled) override;
		Scope<RenderState> CaptureState() override;

		Scope<ColorTargetCopy> CreateColorTargetCopy(
			TextureFilterMode filter = TextureFilterMode::Linear) override;
		void DrawFullscreenColorPass() override;
		void BeginGpuPass(const char* name) override;
		void EndGpuPass() override;
		void EmitResourceBarrier(uint8_t fromUsage, uint8_t toUsage, bool isDepth) override;

		virtual void DrawIndexed(const Ref<VertexArray>& vertexArray, uint32_t indexCount = 0) override;
		void DrawIndexedInstanced(const Ref<VertexArray>& array, uint32_t indexCount, uint32_t instances, uint32_t first) override;
        void SetFrontClockwise(bool clockwise) override;
		virtual void DrawLines(const Ref<VertexArray>& vertexArray, uint32_t vertexCount) override;
		virtual void SetLineWidth(float width) override;

	private:
        uint32_t m_FullscreenVAO = 0;
        // Renderer instances belong to one initialized context, never a global GL cache.
        int m_MaxDrawBuffers = 1;
#ifdef TC_PLATFORM_WEB
        // Web clearBufferfv needs the color supplied through this renderer API.
        // Native Clear deliberately continues to honor direct glClearColor calls.
        glm::vec4 m_ClearColor{0.0f};
#endif
	};
}
