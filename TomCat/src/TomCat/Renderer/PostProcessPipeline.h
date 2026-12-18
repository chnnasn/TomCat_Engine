#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "TomCat/Renderer/Shader.h"
#include "TomCat/Renderer/Texture.h"
#include "TomCat/Renderer/TextureSampling.h"
#include "TomCat/Renderer/UniformBuffer.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <array>
#include <unordered_map>
#include "TomCat/Renderer/Framebuffer.h"

namespace TomCat {

	// High-level fullscreen post-processing pipeline built strictly on top of
	// backend-neutral RHI resources (Shader, UniformBuffer, Texture2D,
	// RenderState, ColorTargetCopy) and RendererAPI::DrawFullscreenColorPass.
	//
	// Each pass captures a viewport snapshot of color attachment 0, filters it
	// through a shared GLSL 450 shader, and writes back exclusively to color
	// attachment 0 so entity picking, depth, and caller state stay intact.
	// UI rendered after post-processing is never affected.
	class PostProcessPipeline
	{
	public:
		// Uniform buffer binding shared by fullscreen post-process passes
		// (layout(std140, binding = 2)).
		static constexpr uint32_t ParametersUniformBinding = 2;

		// Cached RHI resources for one fullscreen post-process pass.
		struct PassResources
		{
			Ref<Shader> ShaderProgram;
			Ref<UniformBuffer> ParametersBuffer;
			Scope<ColorTargetCopy> CopyTarget;

			void Reset();
		};

		// Constructs a pipeline targeting a specific RendererAPI instance
		// (useful both for the global Renderer and isolated backend tests).
		explicit PostProcessPipeline(RendererAPI& rendererAPI);
		~PostProcessPipeline();

		PostProcessPipeline(const PostProcessPipeline&) = delete;
		PostProcessPipeline& operator=(const PostProcessPipeline&) = delete;

		struct Stylized3DSettings
		{
			glm::vec3 CameraPosition{ 0.0f };
			bool FogEnabled = false;
			glm::vec3 FogColor{ 0.55f, 0.62f, 0.72f };
			float FogStart = 20.0f;
			float FogEnd = 100.0f;
			bool OutlineEnabled = false;
			glm::vec3 OutlineColor{ 0.05f, 0.05f, 0.08f };
			float OutlineThickness = 1.0f;
			float OutlineDepthSensitivity = 0.8f;
			float OutlineNormalSensitivity = 0.45f;
			// Temporal Volumetric Fog accumulation
			bool VolumetricFogEnabled = false;
			glm::vec3 VolFogAlbedo{ 0.65f, 0.72f, 0.82f };
			float VolFogDensity = 0.02f;
			float VolFogAnisotropy = 0.35f;
			float VolFogMaxDistance = 120.0f;
			float VolFogTemporalBlend = 0.85f;
			glm::vec3 PrimaryLightDir{ 0.0f, -1.0f, 0.0f };
			glm::vec3 PrimaryLightColor{ 1.0f, 1.0f, 1.0f };
			// Temporal Anti-Aliasing / Super Resolution (0=FXAA, 1=TAA, 2=TSR)
			int32_t AntiAliasingMode = 0;
			float TemporalBlend = 0.90f;
			float Sharpness = 0.35f;
			uint32_t FrameIndex = 0;
			uint64_t CameraHistoryKey = 0;
		};

		void ResetTemporalHistory();
		void ResetTemporalHistory(uint64_t cameraKey);
		size_t GetTemporalHistorySlotCount() const { return m_HistorySlots.size(); }

		// Built-in fullscreen post-process effects. Neutral or non-finite
		// parameters early-out without touching GPU resources.
        void Apply3D(RenderState& target, const glm::mat4& vp, const glm::mat4& inverseVP,
            float exposure, float saturation, float bloomStrength, float aoStrength,
            const Stylized3DSettings& stylized);
        void Apply3D(RenderState& target, const glm::mat4& vp, const glm::mat4& inverseVP,
            float exposure, float saturation, float bloomStrength, float aoStrength)
        {
            Apply3D(target, vp, inverseVP, exposure, saturation, bloomStrength, aoStrength, Stylized3DSettings{});
        }
		void ApplyColorGrade(float exposure, float saturation, float vignette);

		// Exact four-pair palette swap; samples the captured target with
		// TextureFilterMode::Nearest so neighboring pixels are not blended.
		void ApplyPaletteSwap(const glm::vec4 (&oldColors)[4],
			const glm::vec4 (&newColors)[4], float threshold);

		// Mask / rotating-iris transition: pixels whose mask alpha is below
		// progress are covered with coverColor.
		void ApplyMaskTransition(const Ref<Texture2D>& mask, float progress,
			const glm::vec4& coverColor, bool rotatingIris = false);

		// Generic fullscreen pass executor shared by built-in and future
		// post-process effects. Fragment shaders read `u_Source` (binding 0),
		// optional `auxiliaryTexture` (binding 1), and a `std140` uniform block
		// at `ParametersUniformBinding` (binding 2).
		bool ExecutePass(PassResources& pass,
			const char* shaderName,
			const char* fragmentSource,
			TextureFilterMode copyFilter,
			const void* uniformData,
			uint32_t uniformSize,
			const Ref<Texture2D>& auxiliaryTexture = nullptr);

		// Releases all cached shaders, uniform buffers, and target snapshots.
		void Release();

		// Engine-wide pipeline bound to RenderCommand's active RendererAPI.
		static void Init();
		static void Shutdown();
		static PostProcessPipeline& Get();

	private:
		RendererAPI& m_RendererAPI;
        std::array<Ref<Shader>,10> m_HDRShaders;
        Ref<UniformBuffer> m_HDRParameters;
        Ref<Framebuffer> m_AO,m_FilteredAO,m_Tone,m_Stylized;
        struct TemporalHistorySlot
        {
            std::array<Ref<Framebuffer>, 2> VolFogHistory;
            std::array<Ref<Framebuffer>, 2> TemporalHistory;
            glm::mat4 PrevVP{ 1.0f };
            glm::uvec2 Extent{ 0, 0 };
            int32_t AntiAliasingMode = 0;
            uint32_t PingPong = 0;
            bool HasTemporal = false;
            bool HasVolFog = false;
            uint64_t LastUsedTick = 0;
        };
        static constexpr size_t kMaxHistorySlots = 8;
        std::unordered_map<uint64_t, TemporalHistorySlot> m_HistorySlots;
        uint64_t m_HistoryTick = 0;
        Ref<Framebuffer> m_VolFogComposite;
        std::array<Ref<Framebuffer>,5> m_BloomDown;
        std::array<Ref<Framebuffer>,4> m_BloomUp;
        Ref<Texture2D> m_WhiteAO, m_BlackBloom;
		PassResources m_ColorGrade;
		PassResources m_PaletteSwap;
		PassResources m_MaskTransition;
	};

}
