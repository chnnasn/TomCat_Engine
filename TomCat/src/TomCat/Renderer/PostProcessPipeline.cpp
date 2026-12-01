#include "tcpch.h"
#include "TomCat/Renderer/PostProcessPipeline.h"
#include "TomCat/Renderer/RenderCommand.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace TomCat {

	namespace {

		Scope<PostProcessPipeline> s_DefaultPipeline;

		constexpr const char* kFullscreenVertexShader = R"(#version 450 core
layout(location=0) out vec2 v_UV;
void main(){vec2 p=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2);v_UV=p;gl_Position=vec4(p*2.0-1.0,0,1);}
)";

		constexpr const char* kColorGradeFragmentShader = R"(#version 450 core
layout(location=0) in vec2 v_UV;
layout(location=0) out vec4 o_Color;
layout(binding=0) uniform sampler2D u_Source;
layout(std140,binding=2) uniform ColorGrade { vec4 u_Grade; };
void main(){
    vec4 color=texture(u_Source,v_UV);
    vec3 rgb=color.rgb*exp2(u_Grade.x);
    float luma=dot(rgb,vec3(.2126,.7152,.0722));
    rgb=mix(vec3(luma),rgb,u_Grade.y);
    vec2 d=v_UV*2.0-1.0;
    rgb*=1.0-u_Grade.z*smoothstep(.2,1.4,dot(d,d));
    o_Color=vec4(rgb,color.a);
}
)";

		constexpr const char* kPaletteSwapFragmentShader = R"(#version 450 core
layout(location=0) in vec2 v_UV;
layout(location=0) out vec4 o_Color;
layout(binding=0) uniform sampler2D u_Source;
layout(std140,binding=2) uniform PaletteSwap {
    vec4 u_OldDark,u_OldLight,u_OldPrimary,u_OldSecondary;
    vec4 u_NewDark,u_NewLight,u_NewPrimary,u_NewSecondary;
    vec4 u_Parameters;
};
void main(){
    vec4 color=texture(u_Source,v_UV);
    vec4 replaced=color;
    vec4 tolerance=vec4(max(u_Parameters.x,0.0));
    if (all(lessThanEqual(abs(color-u_OldDark),tolerance))) replaced=u_NewDark;
    if (all(lessThanEqual(abs(color-u_OldLight),tolerance))) replaced=u_NewLight;
    if (all(lessThanEqual(abs(color-u_OldPrimary),tolerance))) replaced=u_NewPrimary;
    if (all(lessThanEqual(abs(color-u_OldSecondary),tolerance))) replaced=u_NewSecondary;
    o_Color=replaced;
}
)";

		constexpr const char* kMaskTransitionFragmentShader = R"(#version 450 core
layout(location=0) in vec2 v_UV;
layout(location=0) out vec4 o_Color;
layout(binding=0) uniform sampler2D u_Source;
layout(binding=1) uniform sampler2D u_Mask;
layout(std140,binding=2) uniform MaskTransition {
    vec4 u_Parameters;
    vec4 u_Cover;
};
void main(){
    vec4 source=texture(u_Source,v_UV);
    float masked=texture(u_Mask,v_UV).a;
    float cover=u_Parameters.x<=0.0 ? 0.0 : step(masked,u_Parameters.x);
    float progress = u_Parameters.x;
    if (u_Parameters.y > 0.5) {
        vec2 size = vec2(textureSize(u_Source, 0));
        vec2 p = (v_UV - 0.5) * vec2(size.x / size.y, 1.0);
        float angle = progress * 6.2831853;
        float c = cos(angle), s = sin(angle);
        vec2 uv = mat2(c,-s,s,c) * p / max(0.0001,2.0*(1.0-progress)) + 0.5;
        cover = progress >= 1.0 || any(lessThan(uv,vec2(0))) || any(greaterThan(uv,vec2(1))) ? 1.0 : 1.0-texture(u_Mask,uv).a;
    }
    o_Color=mix(source,u_Cover,cover);
}
)";

		bool IsFiniteVec4(const glm::vec4& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y)
				&& std::isfinite(value.z) && std::isfinite(value.w);
		}

	} // namespace

	void PostProcessPipeline::PassResources::Reset()
	{
		ShaderProgram.reset();
		ParametersBuffer.reset();
		CopyTarget.reset();
	}

	PostProcessPipeline::PostProcessPipeline(RendererAPI& rendererAPI)
		: m_RendererAPI(rendererAPI)
	{
	}

	PostProcessPipeline::~PostProcessPipeline()
	{
		Release();
	}

	void PostProcessPipeline::Release()
	{
		m_ColorGrade.Reset();
		m_PaletteSwap.Reset();
		m_MaskTransition.Reset();
	}

	bool PostProcessPipeline::ExecutePass(PassResources& pass,
		const char* shaderName,
		const char* fragmentSource,
		TextureFilterMode copyFilter,
		const void* uniformData,
		uint32_t uniformSize,
		const Ref<Texture2D>& auxiliaryTexture)
	{
		if (!shaderName || !fragmentSource)
			return false;
		if (uniformSize > 0 && !uniformData)
			return false;

		Scope<RenderState> state = m_RendererAPI.CaptureState();

		if (!pass.ShaderProgram)
			pass.ShaderProgram = Shader::Create(shaderName, kFullscreenVertexShader, fragmentSource);
		if (!pass.ShaderProgram)
			return false;

		if (uniformSize > 0)
		{
			if (!pass.ParametersBuffer)
				pass.ParametersBuffer = UniformBuffer::Create(uniformSize, ParametersUniformBinding);
			if (!pass.ParametersBuffer)
				return false;
		}

		if (!pass.CopyTarget)
			pass.CopyTarget = m_RendererAPI.CreateColorTargetCopy(copyFilter);
		if (!pass.CopyTarget || !pass.CopyTarget->CaptureCurrentTarget())
			return false;

		pass.CopyTarget->Bind(0);
		if (auxiliaryTexture)
			auxiliaryTexture->Bind(1);

		pass.ShaderProgram->Bind();
		if (uniformSize > 0)
			pass.ParametersBuffer->SetData(uniformData, uniformSize);

		m_RendererAPI.DrawFullscreenColorPass();
		return true;
	}

	void PostProcessPipeline::ApplyColorGrade(float exposure, float saturation, float vignette)
	{
		if (!std::isfinite(exposure) || !std::isfinite(saturation) || !std::isfinite(vignette))
			return;
		if (exposure == 0.0f && saturation == 1.0f && vignette == 0.0f)
			return;

		const glm::vec4 grade{
			std::clamp(exposure, -10.0f, 10.0f),
			std::clamp(saturation, 0.0f, 2.0f),
			std::clamp(vignette, 0.0f, 1.0f),
			0.0f
		};
		ExecutePass(m_ColorGrade, "TomCat.ColorGrade", kColorGradeFragmentShader,
			TextureFilterMode::Linear, &grade, static_cast<uint32_t>(sizeof(grade)));
	}

	void PostProcessPipeline::ApplyPaletteSwap(const glm::vec4 (&oldColors)[4],
		const glm::vec4 (&newColors)[4], float threshold)
	{
		for (int index = 0; index < 4; ++index)
		{
			if (!IsFiniteVec4(oldColors[index]) || !IsFiniteVec4(newColors[index]))
				return;
		}
		if (!std::isfinite(threshold))
			return;

		const std::array<glm::vec4, 9> payload = {
			oldColors[0], oldColors[1], oldColors[2], oldColors[3],
			newColors[0], newColors[1], newColors[2], newColors[3],
			glm::vec4(std::clamp(threshold, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f)
		};
		// Exact palette matching requires undeformed source pixels.
		ExecutePass(m_PaletteSwap, "TomCat.PaletteSwap", kPaletteSwapFragmentShader,
			TextureFilterMode::Nearest, payload.data(),
			static_cast<uint32_t>(payload.size() * sizeof(glm::vec4)));
	}

	void PostProcessPipeline::ApplyMaskTransition(const Ref<Texture2D>& mask,
		float progress, const glm::vec4& coverColor, bool rotatingIris)
	{
		if (!mask || !mask->IsLoaded())
			return;
		if (!std::isfinite(progress) || !IsFiniteVec4(coverColor))
			return;

		// Progress 0 leaves the target untouched, matching the neutral grade.
		const float clampedProgress = std::clamp(progress, 0.0f, 1.0f);
		if (clampedProgress <= 0.0f)
			return;

		const std::array<glm::vec4, 2> payload = {
			glm::vec4(clampedProgress, rotatingIris ? 1.0f : 0.0f, 0.0f, 0.0f),
			coverColor
		};
		ExecutePass(m_MaskTransition, "TomCat.MaskTransition", kMaskTransitionFragmentShader,
			TextureFilterMode::Linear, payload.data(),
			static_cast<uint32_t>(payload.size() * sizeof(glm::vec4)), mask);
	}

	void PostProcessPipeline::Init()
	{
		s_DefaultPipeline.reset();
		if (RenderCommand::HasRendererAPI())
			s_DefaultPipeline = CreateScope<PostProcessPipeline>(RenderCommand::GetRendererAPI());
	}

	void PostProcessPipeline::Shutdown()
	{
		s_DefaultPipeline.reset();
	}

	PostProcessPipeline& PostProcessPipeline::Get()
	{
		if (!s_DefaultPipeline)
		{
			TC_Core_Assert(RenderCommand::HasRendererAPI(),
				"PostProcessPipeline requires an initialized RenderCommand/RendererAPI");
			s_DefaultPipeline = CreateScope<PostProcessPipeline>(RenderCommand::GetRendererAPI());
		}
		return *s_DefaultPipeline;
	}

}
