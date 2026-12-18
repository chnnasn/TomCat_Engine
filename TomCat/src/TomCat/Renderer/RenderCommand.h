#pragma once

#include"RendererAPI.h"

namespace TomCat {

	class RenderCommand
	{
	public:

        inline static void Init()
		{
			s_RendererAPI = RendererAPI::Create();
			s_RendererAPI->Init();
		}
		inline static void Shutdown() { s_RendererAPI.reset(); }
		static RendererAPI& GetRendererAPI() { return *s_RendererAPI; }
		static bool HasRendererAPI() { return s_RendererAPI != nullptr; }

		inline static void SetViewport(uint32_t x, uint32_t y, uint32_t width, uint32_t height)
		{
			s_RendererAPI->SetViewport(x, y, width, height);
		}

		inline static void SetClearColor(const glm::vec4& color)
		{
			s_RendererAPI->SetClearColor(color);
		}
		inline static void Clear()
		{
			s_RendererAPI->Clear();
		}

		inline static void SetDepthTest(bool enabled)
		{
			s_RendererAPI->SetDepthTest(enabled);
		}

		static void SetDepthWrite(bool enabled) { s_RendererAPI->SetDepthWrite(enabled); }
		static void SetDepthLessEqual(bool enabled) { s_RendererAPI->SetDepthLessEqual(enabled); }
		static void SetBlending(bool enabled) { s_RendererAPI->SetBlending(enabled); }
		static void SetCullFaces(bool enabled) { s_RendererAPI->SetCullFaces(enabled); }
		static Scope<RenderState> CaptureState() { return s_RendererAPI->CaptureState(); }
		static Scope<ColorTargetCopy> CreateColorTargetCopy(
			TextureFilterMode filter = TextureFilterMode::Linear)
		{
			return s_RendererAPI->CreateColorTargetCopy(filter);
		}
		static void DrawFullscreenColorPass() { s_RendererAPI->DrawFullscreenColorPass(); }

		inline static void DrawIndexed(const Ref<VertexArray>& vertexArray, uint32_t count = 0)
		{

			s_RendererAPI->DrawIndexed(vertexArray, count);

		}

		static void DrawIndexedInstanced(const Ref<VertexArray>& array, uint32_t indices, uint32_t instances, uint32_t first = 0)
        {
            s_RendererAPI->DrawIndexedInstanced(array, indices, instances, first);
        }
        static void SetFrontClockwise(bool clockwise) { s_RendererAPI->SetFrontClockwise(clockwise); }

		inline static void DrawLines(const Ref<VertexArray>& vertexArray, uint32_t vertexCount)
		{
			s_RendererAPI->DrawLines(vertexArray, vertexCount);
		}

		inline static void SetLineWidth(float width)
		{
			s_RendererAPI->SetLineWidth(width);
		}

		static void EmitResourceBarrier(uint8_t fromUsage, uint8_t toUsage, bool isDepth)
		{
			if (s_RendererAPI) s_RendererAPI->EmitResourceBarrier(fromUsage, toUsage, isDepth);
		}

		struct ScopedGpuPass
		{
			explicit ScopedGpuPass(const char* name) : Active(s_RendererAPI != nullptr && name != nullptr)
			{
				if (Active) s_RendererAPI->BeginGpuPass(name);
			}
			~ScopedGpuPass()
			{
				if (Active && s_RendererAPI) s_RendererAPI->EndGpuPass();
			}
			ScopedGpuPass(const ScopedGpuPass&) = delete;
			ScopedGpuPass& operator=(const ScopedGpuPass&) = delete;
			bool Active = false;
		};

	private:

		static Scope<RendererAPI> s_RendererAPI;

	};

}
