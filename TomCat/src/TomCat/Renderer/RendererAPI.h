#pragma once

#include "glm/glm.hpp"
#include "VertexArray.h"
#include "Texture.h"
#include "TextureSampling.h"

namespace TomCat {

	class Framebuffer;

	class RenderState
	{
	public:
		virtual ~RenderState() = default;
		virtual void RestoreTarget() = 0;
        virtual bool BindHdrSource(uint32_t colorSlot, uint32_t depthSlot) const = 0;
        virtual void SelectOutputs(bool color, bool picking) = 0;
        virtual bool CopyToTarget(const Ref<Framebuffer>& dst) const { (void)dst; return false; }
        virtual bool CopyDepthAndPickingFrom(const Ref<Framebuffer>& src) const { (void)src; return false; }
        virtual void SetOutputMask(uint32_t mask) { (void)mask; }
	};

	// Reusable backend-owned RGBA8 snapshot of the active draw target's
	// primary color attachment inside the current viewport. Lets higher-level
	// fullscreen passes sample the scene without aliasing the target they write
	// to or disturbing auxiliary attachments (entity picking, depth).
	class ColorTargetCopy
	{
	public:
		virtual ~ColorTargetCopy() = default;
		// Copies color attachment 0 (or the default back buffer) within the
		// active viewport into this snapshot, lazily allocating or resizing its
		// backing storage. Returns false if the active target/viewport is empty,
		// out of bounds, or storage allocation failed. Preserves caller state.
		virtual bool CaptureCurrentTarget() = 0;
		// Binds the captured snapshot as a 2D texture at the given sampler slot.
		virtual void Bind(uint32_t slot = 0) const = 0;
	};

	class RendererAPI
	{
	public:
		virtual ~RendererAPI() = default;

		enum class	API
		{
			None = 0,
			OpenGL = 1,
			Vulkan = 2
		};
	public:
		virtual void Init() = 0;

		virtual glm::uvec2 GetViewportSize() const = 0;
		virtual void SetViewport(uint32_t x, uint32_t y, uint32_t width, uint32_t height) = 0;
		virtual void SetClearColor(const glm::vec4& color) = 0;
		virtual void Clear() = 0;
		virtual void SetDepthTest(bool enabled) = 0;
		virtual void SetDepthWrite(bool enabled) = 0;
		virtual void SetDepthLessEqual(bool enabled) = 0;
		virtual void SetAdditive(bool enabled) = 0;
        virtual void SetBlending(bool enabled) = 0;
		virtual void SetCullFaces(bool enabled) = 0;
		// Restores the target, pipeline and resource bindings when destroyed.
		virtual Scope<RenderState> CaptureState() = 0;

		// Creates a reusable offscreen snapshot target for copying the active
		// color attachment. Use TextureFilterMode::Nearest when exact texel
		// sampling is required, or TextureFilterMode::Linear otherwise.
		virtual Scope<ColorTargetCopy> CreateColorTargetCopy(
			TextureFilterMode filter = TextureFilterMode::Linear) = 0;
		// Draws a 3-vertex fullscreen triangle (positions generated from
		// gl_VertexIndex; no vertex buffer required) using the currently bound
		// shader, writing exclusively to color attachment 0 (or the default
		// back buffer) with depth/blend/stencil/scissor/culling disabled so
		// auxiliary attachments (entity picking, depth) remain untouched.
		virtual void DrawFullscreenColorPass() = 0;
        // A run of draws to one target. Immediate-mode backends need no pass object.
        virtual void BeginDrawGroup() {}
        virtual void EndDrawGroup() {}
        virtual void BeginGpuPass(const char* name) { (void)name; }
        virtual void EndGpuPass() {}
        // Backend-neutral scoped resource transition barrier emitted by RenderGraph.
        // Usage values match TomCat::RGUsage (0=None,1=SampledRead,2=ColorWrite,3=DepthRead,4=DepthWrite,5=StorageRead,6=StorageWrite,7=Present).
        virtual void EmitResourceBarrier(uint8_t fromUsage, uint8_t toUsage, bool isDepth) { (void)fromUsage; (void)toUsage; (void)isDepth; }

		virtual void DrawIndexed(const Ref<VertexArray>& vertexArray, uint32_t indexCount = 0) = 0;
		virtual void DrawIndexedInstanced(const Ref<VertexArray>& array, uint32_t indexCount,
            uint32_t instanceCount, uint32_t firstInstance = 0) = 0;
        virtual void SetFrontClockwise(bool clockwise) = 0;
		virtual void DrawLines(const Ref<VertexArray>& vertexArray, uint32_t vertexCount) = 0;
		virtual void SetLineWidth(float width) = 0;

		static API GetAPI();
		static Scope<RendererAPI> Create();
	private:
		friend class WindowsWindow;
		// Only the first native window may fall back, before renderer resources exist.
		static bool TryUseOpenGLFallback(const char* reason);
	};

}
