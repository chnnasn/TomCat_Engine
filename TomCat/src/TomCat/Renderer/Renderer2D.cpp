#include "tcpch.h"
#include <array>
#include "TomCat/Renderer/Renderer2D.h"

#include "TomCat/Renderer/VertexArray.h"
#include "TomCat/Renderer/Shader.h"
#include "TomCat/Renderer/UniformBuffer.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/RHI/RenderDevice.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/SpriteAsset.h"
#include <glm/gtc/type_ptr.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include "TomCat/Renderer/PixelPerfect.h"
#include <cmath>
#include <cstdio>
#include <atomic>
#include <mutex>
#include <unordered_set>
#include <string_view>
#include <vector>

namespace TomCat {

	bool Renderer2D::IsQuadVisible(const glm::mat4& worldTransform,
		const glm::mat4& viewProjection)
	{
		const glm::mat4 clipTransform = viewProjection * worldTransform;
		const glm::vec4 corners[] = {
			clipTransform * glm::vec4(-0.5f, -0.5f, 0.0f, 1.0f),
			clipTransform * glm::vec4( 0.5f, -0.5f, 0.0f, 1.0f),
			clipTransform * glm::vec4( 0.5f,  0.5f, 0.0f, 1.0f),
			clipTransform * glm::vec4(-0.5f,  0.5f, 0.0f, 1.0f)
		};
		for (const glm::vec4& corner : corners)
		{
			if (!std::isfinite(corner.x) || !std::isfinite(corner.y)
				|| !std::isfinite(corner.z) || !std::isfinite(corner.w))
				return true;
		}
		auto whollyOutside = [&](auto predicate)
		{
			return std::all_of(std::begin(corners), std::end(corners), predicate);
		};
		return !whollyOutside([](const glm::vec4& point) { return point.x < -point.w; })
			&& !whollyOutside([](const glm::vec4& point) { return point.x > point.w; })
			&& !whollyOutside([](const glm::vec4& point) { return point.y < -point.w; })
			&& !whollyOutside([](const glm::vec4& point) { return point.y > point.w; })
			&& !whollyOutside([](const glm::vec4& point) { return point.z < -point.w; })
			&& !whollyOutside([](const glm::vec4& point) { return point.z > point.w; });
	}

	struct QuadVertex
	{
		glm::vec3 Position;
		glm::vec4 Color;
		glm::vec2 TexCoord;
		float TexIndex;
		float TilingFactor;
        float Lit;
        float NormalIndex;
        glm::vec4 NormalBasis;

		// Editor-only
		int EntityID;

	};

	struct CircleVertex
	{
		glm::vec3 WorldPosition;
		glm::vec3 LocalPosition;
		glm::vec4 Color;
		float Thickness;
		float Fade;

		// Editor-only
		int EntityID;
	};

	struct LineVertex
	{
		glm::vec3 Position;
		glm::vec4 Color;

		// Editor-only
		int EntityID;
	};

	struct Renderer2DData
	{
		static const uint32_t MaxQuads = 20000;
		static const uint32_t MaxVertices = MaxQuads * 4;
		static const uint32_t MaxIndices = MaxQuads * 6;
		// Compile-time ceiling for the staging array and the generated shader.
		// ActiveTextureSlots is the backend's real fragment texture-unit budget,
		// resolved once in Init, so devices below 32 never see an oversized
		// sampler array.
		static constexpr uint32_t MaxTextureSlots = 32;
		uint32_t ActiveTextureSlots = MaxTextureSlots;

		Ref<VertexArray> QuadVertexArray;
		Ref<VertexBuffer> QuadVertexBuffer;
		Ref<Shader> QuadShader;
		Ref<Texture2D> WhiteTexture;

		uint32_t QuadIndexCount = 0;
		QuadVertex* QuadVertexBufferBase = nullptr;
		QuadVertex* QuadVertexBufferPtr = nullptr;

		std::array<Ref<Texture2D>, MaxTextureSlots> TextureSlots;
		uint32_t TextureSlotIndex = 1; // 0 = white texture

		Ref<VertexArray> CircleVertexArray;
		Ref<VertexBuffer> CircleVertexBuffer;
		Ref<Shader> CircleShader;
		uint32_t CircleIndexCount = 0;
		CircleVertex* CircleVertexBufferBase = nullptr;
		CircleVertex* CircleVertexBufferPtr = nullptr;

		Ref<VertexArray> LineVertexArray;
		Ref<VertexBuffer> LineVertexBuffer;
		Ref<Shader> LineShader;
		uint32_t LineVertexCount = 0;
		LineVertex* LineVertexBufferBase = nullptr;
		LineVertex* LineVertexBufferPtr = nullptr;
		float LineWidth = 2.0f;

		glm::vec4 QuadVertexPositions[4];
		glm::vec3 AmbientLight{ 1.0f };
		std::vector<Renderer2D::PointLightData> PointLights;
        struct LightingData {
            glm::vec4 AmbientCount{1.f, 1.f, 1.f, 0.f};
            glm::vec4 PositionRadius[32]{}, ColorIntensity[32]{}, Falloff[32]{};
            glm::vec4 Edges[64]{};
            glm::ivec4 EdgeOwners[64]{};
            glm::ivec4 EdgeCount{};
        } Lighting;
        Ref<UniformBuffer> LightingBuffer;
        Ref<Texture2D> SpriteNormal;
        // True only when the current frame actually authors lighting
        // (non-default ambient, point lights or shadow edges). Lit
        // sprites are short-circuited to unlit otherwise so batches
        // never depend on stale uniform-buffer state.
        bool SceneLightingActive = false;
        // World units per reference pixel while pixel-perfect rendering is on.
        float PixelSnap = 0.0f;

		Renderer2D::Statistics Stats;

		struct CameraData
		{
			glm::mat4 ViewProjection;
		};
		CameraData CameraBuffer;
		Ref<UniformBuffer> CameraUniformBuffer;
		bool SceneActive = false;

		// Custom-material quad batch. While BatchMaterial is set, every queued
		// quad samples MaterialMainTexture at unit 0 and Flush draws with
		// BatchShader instead of QuadShader. A different material (pointer) or
		// main texture starts a new batch; anything else keeps merging.
		Ref<const MaterialArtifact> BatchMaterial;
		Ref<Shader> BatchShader;
		Ref<Texture2D> MaterialMainTexture;
		// Requested by DrawSprite for its own submission only.
		Ref<const MaterialArtifact> PendingMaterial;
		Ref<Shader> PendingShader;
		std::unordered_set<uint64_t> FailedMaterialShaders;
	};

	static Renderer2DData s_Data;

    static float NormalTextureIndex(bool lit) {
        if (!lit || !s_Data.SpriteNormal || !s_Data.SpriteNormal->IsLoaded()) return -1.f;
        for (uint32_t i = 1; i < s_Data.TextureSlotIndex; ++i)
            if (*s_Data.TextureSlots[i] == *s_Data.SpriteNormal) return static_cast<float>(i);
        if (s_Data.TextureSlotIndex >= s_Data.ActiveTextureSlots) return -1.f;
        const uint32_t slot = s_Data.TextureSlotIndex++;
        s_Data.TextureSlots[slot] = s_Data.SpriteNormal; return static_cast<float>(slot);
    }
    static glm::vec4 NormalBasis(const glm::mat4& transform) {
        glm::vec2 x(transform[0]), y(transform[1]);
        x = glm::length(x) > 1e-6f ? glm::normalize(x) : glm::vec2(1,0);
        y = glm::length(y) > 1e-6f ? glm::normalize(y) : glm::vec2(0,1);
        return {x.x, x.y, y.x, y.y};
    }

	// Engine infrastructure shaders are code, not project assets. Embedding them
	// keeps the shipping player independent from an uncooked Packages/Shaders
	// tree before (and after) its game package is mounted.
	static constexpr const char* s_QuadVertexShader = R"(
#version 450 core

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec4 a_Color;
layout(location = 2) in vec2 a_TexCoord;
layout(location = 3) in float a_TexIndex;
layout(location = 4) in float a_TilingFactor;
layout(location = 5) in float a_Lit;
layout(location = 6) in float a_NormalIndex;
layout(location = 7) in vec4 a_NormalBasis;
layout(location = 8) in int a_EntityID;

layout(std140, binding = 0) uniform Camera
{
	mat4 u_ViewProjection;
};

struct VertexOutput
{
	vec4 Color;
	vec2 TexCoord;
	float TilingFactor;
};

layout(location = 0) out VertexOutput Output;
layout(location = 3) out flat float v_TexIndex;
layout(location = 4) out flat int v_EntityID;
layout(location = 5) out vec3 v_WorldPosition;
layout(location = 6) out flat float v_Lit;
layout(location = 7) out flat float v_NormalIndex;
layout(location = 8) out flat vec4 v_NormalBasis;

void main()
{
	Output.Color = a_Color;
	Output.TexCoord = a_TexCoord;
	Output.TilingFactor = a_TilingFactor;
	v_TexIndex = a_TexIndex;
	v_EntityID = a_EntityID;
    v_WorldPosition = a_Position; v_Lit = a_Lit;
    v_NormalIndex = a_NormalIndex; v_NormalBasis = a_NormalBasis;
	gl_Position = u_ViewProjection * vec4(a_Position, 1.0);
}
)";

	static constexpr const char* s_QuadFragmentShader = R"(
#version 450 core

layout(location = 0) out vec4 o_Color;
layout(location = 1) out int o_EntityID;

struct VertexOutput
{
	vec4 Color;
	vec2 TexCoord;
	float TilingFactor;
};

layout(location = 0) in VertexOutput Input;
layout(location = 3) in flat float v_TexIndex;
layout(location = 4) in flat int v_EntityID;
layout(location = 5) in vec3 v_WorldPosition;
layout(location = 6) in flat float v_Lit;
layout(location = 7) in flat float v_NormalIndex;
layout(location = 8) in flat vec4 v_NormalBasis;
layout(std140, binding = 1) uniform Lighting {
    vec4 u_AmbientCount;
    vec4 u_PositionRadius[32]; vec4 u_ColorIntensity[32]; vec4 u_Falloff[32];
    vec4 u_Edges[64]; ivec4 u_EdgeOwners[64]; ivec4 u_EdgeCount;
};
float cross2(vec2 a, vec2 b) { return a.x*b.y-a.y*b.x; }
float visibility(vec2 point, vec2 light) {
    vec2 ray = light-point;
    for (int e=0; e<u_EdgeCount.x; ++e) {
        if (v_EntityID != -1 && u_EdgeOwners[e].x == v_EntityID) continue;
        vec2 a=u_Edges[e].xy, edge=u_Edges[e].zw-a;
        float denominator=cross2(ray,edge);
        if (abs(denominator)<0.000001) continue;
        float t=cross2(a-point,edge)/denominator;
        float u=cross2(a-point,ray)/denominator;
        if (t>0.001 && t<0.999 && u>=0.0 && u<=1.0) return 0.0;
    }
    return 1.0;
}

layout(binding = 0) uniform sampler2D u_Textures[32];

vec3 readNormal(int slot) {
 vec2 uv=Input.TexCoord * Input.TilingFactor;
 vec2 xy=vec2(0);
 switch(slot) {
case 0: xy=texture(u_Textures[0],uv).rg*2.0-1.0; break;
case 1: xy=texture(u_Textures[1],uv).rg*2.0-1.0; break;
case 2: xy=texture(u_Textures[2],uv).rg*2.0-1.0; break;
case 3: xy=texture(u_Textures[3],uv).rg*2.0-1.0; break;
case 4: xy=texture(u_Textures[4],uv).rg*2.0-1.0; break;
case 5: xy=texture(u_Textures[5],uv).rg*2.0-1.0; break;
case 6: xy=texture(u_Textures[6],uv).rg*2.0-1.0; break;
case 7: xy=texture(u_Textures[7],uv).rg*2.0-1.0; break;
case 8: xy=texture(u_Textures[8],uv).rg*2.0-1.0; break;
case 9: xy=texture(u_Textures[9],uv).rg*2.0-1.0; break;
case 10: xy=texture(u_Textures[10],uv).rg*2.0-1.0; break;
case 11: xy=texture(u_Textures[11],uv).rg*2.0-1.0; break;
case 12: xy=texture(u_Textures[12],uv).rg*2.0-1.0; break;
case 13: xy=texture(u_Textures[13],uv).rg*2.0-1.0; break;
case 14: xy=texture(u_Textures[14],uv).rg*2.0-1.0; break;
case 15: xy=texture(u_Textures[15],uv).rg*2.0-1.0; break;
case 16: xy=texture(u_Textures[16],uv).rg*2.0-1.0; break;
case 17: xy=texture(u_Textures[17],uv).rg*2.0-1.0; break;
case 18: xy=texture(u_Textures[18],uv).rg*2.0-1.0; break;
case 19: xy=texture(u_Textures[19],uv).rg*2.0-1.0; break;
case 20: xy=texture(u_Textures[20],uv).rg*2.0-1.0; break;
case 21: xy=texture(u_Textures[21],uv).rg*2.0-1.0; break;
case 22: xy=texture(u_Textures[22],uv).rg*2.0-1.0; break;
case 23: xy=texture(u_Textures[23],uv).rg*2.0-1.0; break;
case 24: xy=texture(u_Textures[24],uv).rg*2.0-1.0; break;
case 25: xy=texture(u_Textures[25],uv).rg*2.0-1.0; break;
case 26: xy=texture(u_Textures[26],uv).rg*2.0-1.0; break;
case 27: xy=texture(u_Textures[27],uv).rg*2.0-1.0; break;
case 28: xy=texture(u_Textures[28],uv).rg*2.0-1.0; break;
case 29: xy=texture(u_Textures[29],uv).rg*2.0-1.0; break;
case 30: xy=texture(u_Textures[30],uv).rg*2.0-1.0; break;
case 31: xy=texture(u_Textures[31],uv).rg*2.0-1.0; break;
default: break;
 } return vec3(xy,sqrt(max(0.0,1.0-dot(xy,xy))));
}

void main()
{
	vec4 texColor = Input.Color;
	switch (int(v_TexIndex))
	{
		case  0: texColor *= texture(u_Textures[ 0], Input.TexCoord * Input.TilingFactor); break;
		case  1: texColor *= texture(u_Textures[ 1], Input.TexCoord * Input.TilingFactor); break;
		case  2: texColor *= texture(u_Textures[ 2], Input.TexCoord * Input.TilingFactor); break;
		case  3: texColor *= texture(u_Textures[ 3], Input.TexCoord * Input.TilingFactor); break;
		case  4: texColor *= texture(u_Textures[ 4], Input.TexCoord * Input.TilingFactor); break;
		case  5: texColor *= texture(u_Textures[ 5], Input.TexCoord * Input.TilingFactor); break;
		case  6: texColor *= texture(u_Textures[ 6], Input.TexCoord * Input.TilingFactor); break;
		case  7: texColor *= texture(u_Textures[ 7], Input.TexCoord * Input.TilingFactor); break;
		case  8: texColor *= texture(u_Textures[ 8], Input.TexCoord * Input.TilingFactor); break;
		case  9: texColor *= texture(u_Textures[ 9], Input.TexCoord * Input.TilingFactor); break;
		case 10: texColor *= texture(u_Textures[10], Input.TexCoord * Input.TilingFactor); break;
		case 11: texColor *= texture(u_Textures[11], Input.TexCoord * Input.TilingFactor); break;
		case 12: texColor *= texture(u_Textures[12], Input.TexCoord * Input.TilingFactor); break;
		case 13: texColor *= texture(u_Textures[13], Input.TexCoord * Input.TilingFactor); break;
		case 14: texColor *= texture(u_Textures[14], Input.TexCoord * Input.TilingFactor); break;
		case 15: texColor *= texture(u_Textures[15], Input.TexCoord * Input.TilingFactor); break;
		case 16: texColor *= texture(u_Textures[16], Input.TexCoord * Input.TilingFactor); break;
		case 17: texColor *= texture(u_Textures[17], Input.TexCoord * Input.TilingFactor); break;
		case 18: texColor *= texture(u_Textures[18], Input.TexCoord * Input.TilingFactor); break;
		case 19: texColor *= texture(u_Textures[19], Input.TexCoord * Input.TilingFactor); break;
		case 20: texColor *= texture(u_Textures[20], Input.TexCoord * Input.TilingFactor); break;
		case 21: texColor *= texture(u_Textures[21], Input.TexCoord * Input.TilingFactor); break;
		case 22: texColor *= texture(u_Textures[22], Input.TexCoord * Input.TilingFactor); break;
		case 23: texColor *= texture(u_Textures[23], Input.TexCoord * Input.TilingFactor); break;
		case 24: texColor *= texture(u_Textures[24], Input.TexCoord * Input.TilingFactor); break;
		case 25: texColor *= texture(u_Textures[25], Input.TexCoord * Input.TilingFactor); break;
		case 26: texColor *= texture(u_Textures[26], Input.TexCoord * Input.TilingFactor); break;
		case 27: texColor *= texture(u_Textures[27], Input.TexCoord * Input.TilingFactor); break;
		case 28: texColor *= texture(u_Textures[28], Input.TexCoord * Input.TilingFactor); break;
		case 29: texColor *= texture(u_Textures[29], Input.TexCoord * Input.TilingFactor); break;
		case 30: texColor *= texture(u_Textures[30], Input.TexCoord * Input.TilingFactor); break;
		case 31: texColor *= texture(u_Textures[31], Input.TexCoord * Input.TilingFactor); break;
	}
	if (texColor.a < 0.1)
		discard;
    if (v_Lit > 0.5) {
        vec3 lighting = max(u_AmbientCount.rgb, vec3(0));
        vec3 normal = readNormal(int(v_NormalIndex));
        normal.xy = mat2(v_NormalBasis.xy, v_NormalBasis.zw) * normal.xy;
        normal = normalize(normal);
        for (int i=0; i<int(u_AmbientCount.w); ++i) {
            vec3 delta=u_PositionRadius[i].xyz-v_WorldPosition;
            float attenuation=pow(max(0.0,1.0-length(delta.xy)/u_PositionRadius[i].w),u_Falloff[i].x);
            float diffuse=v_NormalIndex < 0.0 ? 1.0 : max(0.0,dot(normal,normalize(vec3(delta.xy, max(abs(delta.z), 1.0)))));
            lighting += u_ColorIntensity[i].rgb*u_ColorIntensity[i].w*attenuation*diffuse*visibility(v_WorldPosition.xy,u_PositionRadius[i].xy);
        }
        texColor.rgb *= lighting;
    }

	o_Color = texColor;
	o_EntityID = v_EntityID;
}
)";

	static constexpr const char* s_CircleVertexShader = R"(
#version 450 core

layout(location = 0) in vec3 a_WorldPosition;
layout(location = 1) in vec3 a_LocalPosition;
layout(location = 2) in vec4 a_Color;
layout(location = 3) in float a_Thickness;
layout(location = 4) in float a_Fade;
layout(location = 5) in int a_EntityID;

layout(std140, binding = 0) uniform Camera
{
	mat4 u_ViewProjection;
};

struct VertexOutput
{
	vec3 LocalPosition;
	vec4 Color;
	float Thickness;
	float Fade;
};

layout(location = 0) out VertexOutput Output;
layout(location = 4) out flat int v_EntityID;

void main()
{
	Output.LocalPosition = a_LocalPosition;
	Output.Color = a_Color;
	Output.Thickness = a_Thickness;
	Output.Fade = a_Fade;
	v_EntityID = a_EntityID;
	gl_Position = u_ViewProjection * vec4(a_WorldPosition, 1.0);
}
)";

	static constexpr const char* s_CircleFragmentShader = R"(
#version 450 core

layout(location = 0) out vec4 o_Color;
layout(location = 1) out int o_EntityID;

struct VertexOutput
{
	vec3 LocalPosition;
	vec4 Color;
	float Thickness;
	float Fade;
};

layout(location = 0) in VertexOutput Input;
layout(location = 4) in flat int v_EntityID;

void main()
{
	float distance = 1.0 - length(Input.LocalPosition);
	float circle = smoothstep(0.0, Input.Fade, distance);
	circle *= 1.0 - smoothstep(Input.Thickness, Input.Thickness + Input.Fade, distance);

	if (circle == 0.0)
		discard;

	o_Color = Input.Color;
	o_Color.a *= circle;
	if (o_Color.a < 0.1)
		discard;
	o_EntityID = v_EntityID;
}
)";

	static constexpr const char* s_LineVertexShader = R"(
#version 450 core

layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec4 a_Color;
layout(location = 2) in int a_EntityID;

layout(std140, binding = 0) uniform Camera
{
	mat4 u_ViewProjection;
};

struct VertexOutput
{
	vec4 Color;
};

layout(location = 0) out VertexOutput Output;
layout(location = 1) out flat int v_EntityID;

void main()
{
	Output.Color = a_Color;
	v_EntityID = a_EntityID;
	gl_Position = u_ViewProjection * vec4(a_Position, 1.0);
}
)";

	static constexpr const char* s_LineFragmentShader = R"(
#version 450 core

layout(location = 0) out vec4 o_Color;
layout(location = 1) out int o_EntityID;

struct VertexOutput
{
	vec4 Color;
};

layout(location = 0) in VertexOutput Input;
layout(location = 1) in flat int v_EntityID;

void main()
{
	if (Input.Color.a < 0.1)
		discard;

	o_Color = Input.Color;
	o_EntityID = v_EntityID;
}
)";

	// Uploads the batch material to its shader. Parameters are set by name as
	// plain uniforms (loose GLSL uniforms on OpenGL, the generated named block
	// on Vulkan). Unit 0 is the sprite texture (declare it first, for example
	// u_MainTex); material textures follow at units 1.. in material order.
	static void BindMaterialBatch()
	{
		const MaterialArtifact& material = *s_Data.BatchMaterial;
		Shader& shader = *s_Data.BatchShader;
		shader.Bind();
		const Ref<Texture2D>& mainTexture = s_Data.MaterialMainTexture
			? s_Data.MaterialMainTexture : s_Data.WhiteTexture;
		mainTexture->Bind(0);
		shader.SetInt("u_MainTex", 0);
		uint32_t unit = 1;
		for (const MaterialTextureBinding& binding : material.Textures)
		{
			if (unit >= s_Data.ActiveTextureSlots)
				break;
			Ref<Texture2D> texture = static_cast<uint64_t>(binding.Texture) != 0
				? AssetManager::Get().LoadTexture(binding.Texture) : nullptr;
			if (!texture || !texture->IsLoaded())
				texture = s_Data.WhiteTexture;
			texture->Bind(unit);
			shader.SetInt(binding.Name, static_cast<int>(unit));
			++unit;
		}
		for (const MaterialParameter& parameter : material.Parameters)
		{
			switch (parameter.Type)
			{
				case MaterialParameterType::Bool:
					shader.SetInt(parameter.Name, parameter.AsBool() ? 1 : 0); break;
				case MaterialParameterType::Int:
					shader.SetInt(parameter.Name, parameter.AsInt()); break;
				case MaterialParameterType::Float:
					shader.SetFloat(parameter.Name, parameter.AsFloat(0)); break;
				case MaterialParameterType::Float2:
					shader.SetFloat2(parameter.Name,
						{ parameter.AsFloat(0), parameter.AsFloat(1) }); break;
				case MaterialParameterType::Float3:
					shader.SetFloat3(parameter.Name, { parameter.AsFloat(0),
						parameter.AsFloat(1), parameter.AsFloat(2) }); break;
				case MaterialParameterType::Float4:
					shader.SetFloat4(parameter.Name, { parameter.AsFloat(0),
						parameter.AsFloat(1), parameter.AsFloat(2),
						parameter.AsFloat(3) }); break;
			}
		}
	}

	// Called by every quad emitter before it writes vertices. Returns the
	// texture index the quad must use while a material batch is active
	// (always 0), or -1 for the built-in multi-texture batch.
	static float SyncQuadMaterial(const Ref<Texture2D>& texture)
	{
		const bool materialChanged = s_Data.PendingMaterial != s_Data.BatchMaterial;
		const bool textureChanged = s_Data.PendingMaterial
			&& s_Data.MaterialMainTexture != texture;
		if ((materialChanged || textureChanged) && s_Data.QuadIndexCount > 0)
		{
			Renderer2D::Flush();
			for (uint32_t slot = 1; slot < s_Data.ActiveTextureSlots; ++slot)
				s_Data.TextureSlots[slot].reset();
			s_Data.TextureSlotIndex = 1;
		}
		s_Data.BatchMaterial = s_Data.PendingMaterial;
		s_Data.BatchShader = s_Data.PendingShader;
		if (!s_Data.BatchMaterial)
		{
			s_Data.MaterialMainTexture.reset();
			return -1.0f;
		}
		s_Data.MaterialMainTexture = texture;
		return 0.0f;
	}

	// The embedded shader declares the full compile-time slot ceiling, but a
	// backend may expose fewer fragment texture units (WebGL2 guarantees 16).
	// Shrink the sampler array and drop switch arms above the device budget;
	// every indexed sampler still has to be declared, so this cannot stay at 32.
	static std::string LimitQuadFragmentShader(uint32_t slotCount)
	{
		std::string shader = s_QuadFragmentShader;
		if (slotCount >= Renderer2DData::MaxTextureSlots)
			return shader;

		const std::string ceiling = "u_Textures["
			+ std::to_string(Renderer2DData::MaxTextureSlots) + "]";
		const std::string reduced = "u_Textures[" + std::to_string(slotCount) + "]";
		for (size_t at = shader.find(ceiling); at != std::string::npos;
			at = shader.find(ceiling, at + reduced.size()))
			shader.replace(at, ceiling.size(), reduced);

		std::string filtered;
		filtered.reserve(shader.size());
		size_t lineStart = 0;
		while (lineStart < shader.size())
		{
			const size_t lineEnd = shader.find('\n', lineStart);
			const size_t end = lineEnd == std::string::npos
				? shader.size() : lineEnd;
			const std::string_view line(shader.data() + lineStart, end - lineStart);
			bool drop = false;
			if (const size_t caseAt = line.find("case");
				caseAt != std::string_view::npos)
			{
				// Arms are formatted both as "case  0:" and "case 10:"; skip the
				// padding before reading the constant index.
				size_t cursor = caseAt + 4;
				while (cursor < line.size()
					&& (line[cursor] == ' ' || line[cursor] == '\t'))
					++cursor;
				uint32_t index = 0;
				bool parsed = false;
				while (cursor < line.size()
					&& line[cursor] >= '0' && line[cursor] <= '9')
				{
					index = index * 10 + static_cast<uint32_t>(line[cursor] - '0');
					parsed = true;
					++cursor;
				}
				drop = parsed && cursor < line.size() && line[cursor] == ':'
					&& index >= slotCount;
			}
			if (!drop)
			{
				filtered.append(line);
				if (lineEnd != std::string::npos)
					filtered.push_back('\n');
			}
			lineStart = end + 1;
		}
		return filtered;
	}

	void Renderer2D::Init()
	{
		TC_PROFILE_FUNCTION();

		// The quad shader declares one sampler per batch slot, so the slot count
		// must match the device's fragment texture-unit budget. OpenGL 4.5 only
		// guarantees 16 units even though most desktop drivers expose 32.
		const uint32_t reportedSlots = RHI::RenderDevice::Get()
			.Capabilities().MaxTextureSlots;
		s_Data.ActiveTextureSlots = std::clamp(reportedSlots, 1u,
			Renderer2DData::MaxTextureSlots);
		if (s_Data.ActiveTextureSlots < Renderer2DData::MaxTextureSlots)
			TC_Core_Warn("Renderer2D: backend reports {0} fragment texture units; batching with {1} slots",
				reportedSlots, s_Data.ActiveTextureSlots);

		s_Data.QuadVertexArray = VertexArray::Create();

		s_Data.QuadVertexBuffer = VertexBuffer::Create(s_Data.MaxVertices * sizeof(QuadVertex));
		s_Data.QuadVertexBuffer->SetLayout({
			{ ShaderDataType::Float3, "a_Position"     },
			{ ShaderDataType::Float4, "a_Color"        },
			{ ShaderDataType::Float2, "a_TexCoord"     },
			{ ShaderDataType::Float,  "a_TexIndex"     },
			{ ShaderDataType::Float,  "a_TilingFactor" },
			{ ShaderDataType::Float, "a_Lit" },
            { ShaderDataType::Float, "a_NormalIndex" },
            { ShaderDataType::Float4, "a_NormalBasis" },
            { ShaderDataType::Int, "a_EntityID" }
			});

		s_Data.QuadVertexArray->AddVertexBuffer(s_Data.QuadVertexBuffer);

		s_Data.QuadVertexBufferBase = new QuadVertex[s_Data.MaxVertices];

		std::vector<uint32_t> quadIndices(s_Data.MaxIndices);

		uint32_t offset = 0;
		for (uint32_t i = 0; i < s_Data.MaxIndices; i += 6)
		{
			quadIndices[i + 0] = offset + 0;
			quadIndices[i + 1] = offset + 1;
			quadIndices[i + 2] = offset + 2;

			quadIndices[i + 3] = offset + 2;
			quadIndices[i + 4] = offset + 3;
			quadIndices[i + 5] = offset + 0;

			offset += 4;
		}

		Ref<IndexBuffer> quadIB = IndexBuffer::Create(quadIndices.data(), s_Data.MaxIndices);
		s_Data.QuadVertexArray->SetIndexBuffer(quadIB);

		s_Data.CircleVertexArray = VertexArray::Create();
		s_Data.CircleVertexBuffer = VertexBuffer::Create(s_Data.MaxVertices * sizeof(CircleVertex));
		s_Data.CircleVertexBuffer->SetLayout({
			{ ShaderDataType::Float3, "a_WorldPosition" },
			{ ShaderDataType::Float3, "a_LocalPosition" },
			{ ShaderDataType::Float4, "a_Color"         },
			{ ShaderDataType::Float,  "a_Thickness"     },
			{ ShaderDataType::Float,  "a_Fade"          },
			{ ShaderDataType::Int,    "a_EntityID"      }
			});
		s_Data.CircleVertexArray->AddVertexBuffer(s_Data.CircleVertexBuffer);
		s_Data.CircleVertexArray->SetIndexBuffer(quadIB);
		s_Data.CircleVertexBufferBase = new CircleVertex[s_Data.MaxVertices];

		s_Data.LineVertexArray = VertexArray::Create();
		s_Data.LineVertexBuffer = VertexBuffer::Create(s_Data.MaxVertices * sizeof(LineVertex));
		s_Data.LineVertexBuffer->SetLayout({
			{ ShaderDataType::Float3, "a_Position" },
			{ ShaderDataType::Float4, "a_Color"    },
			{ ShaderDataType::Int,    "a_EntityID" }
			});
		s_Data.LineVertexArray->AddVertexBuffer(s_Data.LineVertexBuffer);
		s_Data.LineVertexBufferBase = new LineVertex[s_Data.MaxVertices];

		s_Data.WhiteTexture = Texture2D::Create(1, 1);
		uint32_t whiteTextureData = 0xffffffff;
		s_Data.WhiteTexture->SetData(&whiteTextureData, sizeof(uint32_t));

		std::array<int32_t, Renderer2DData::MaxTextureSlots> samplers{};
		for (uint32_t i = 0; i < Renderer2DData::MaxTextureSlots; i++)
			samplers[i] = static_cast<int32_t>(i);

		s_Data.QuadShader = Shader::Create("TomCat.Renderer2D.Quad",
			s_QuadVertexShader, LimitQuadFragmentShader(s_Data.ActiveTextureSlots));
		s_Data.QuadShader->Bind();
		s_Data.QuadShader->SetIntArray("u_Textures", samplers.data(),
			s_Data.ActiveTextureSlots);

		s_Data.CircleShader = Shader::Create("TomCat.Renderer2D.Circle",
			s_CircleVertexShader, s_CircleFragmentShader);
		s_Data.LineShader = Shader::Create("TomCat.Renderer2D.Line",
			s_LineVertexShader, s_LineFragmentShader);


		// Set first texture slot to 0
		s_Data.TextureSlots[0] = s_Data.WhiteTexture;

		s_Data.QuadVertexPositions[0] = { -0.5f, -0.5f, 0.0f, 1.0f };
		s_Data.QuadVertexPositions[1] = { 0.5f, -0.5f, 0.0f, 1.0f };
		s_Data.QuadVertexPositions[2] = { 0.5f,  0.5f, 0.0f, 1.0f };
		s_Data.QuadVertexPositions[3] = { -0.5f,  0.5f, 0.0f, 1.0f };

		s_Data.LightingBuffer = UniformBuffer::Create(sizeof(Renderer2DData::LightingData), 1);
        s_Data.CameraUniformBuffer = UniformBuffer::Create(sizeof(Renderer2DData::CameraData), 0);
	}

	void Renderer2D::Shutdown()
	{
		TC_PROFILE_FUNCTION();

		delete[] s_Data.QuadVertexBufferBase;
		s_Data.QuadVertexBufferBase = nullptr;
		s_Data.QuadVertexBufferPtr = nullptr;
		s_Data.QuadIndexCount = 0;
		delete[] s_Data.CircleVertexBufferBase;
		s_Data.CircleVertexBufferBase = nullptr;
		s_Data.CircleVertexBufferPtr = nullptr;
		s_Data.CircleIndexCount = 0;
		delete[] s_Data.LineVertexBufferBase;
		s_Data.LineVertexBufferBase = nullptr;
		s_Data.LineVertexBufferPtr = nullptr;
		s_Data.LineVertexCount = 0;
		s_Data.LineWidth = 2.0f;
		memset(&s_Data.Stats, 0, sizeof(Statistics));
		s_Data.SceneActive = false;
		s_Data.TextureSlotIndex = 1;
		s_Data.TextureSlots.fill(nullptr);
		s_Data.BatchMaterial.reset();
		s_Data.BatchShader.reset();
		s_Data.MaterialMainTexture.reset();
		s_Data.PendingMaterial.reset();
		s_Data.PendingShader.reset();
		s_Data.FailedMaterialShaders.clear();
		s_Data.AmbientLight = glm::vec3(1.0f);
		s_Data.PointLights.clear();
        s_Data.LightingBuffer.reset(); s_Data.SpriteNormal.reset();
		s_Data.CameraUniformBuffer.reset();
		s_Data.LineShader.reset();
		s_Data.CircleShader.reset();
		s_Data.QuadShader.reset();
		s_Data.WhiteTexture.reset();
		s_Data.LineVertexBuffer.reset();
		s_Data.LineVertexArray.reset();
		s_Data.CircleVertexBuffer.reset();
		s_Data.CircleVertexArray.reset();
		s_Data.QuadVertexBuffer.reset();
		s_Data.QuadVertexArray.reset();
	}

	void Renderer2D::Set2DLighting(const glm::vec3& ambient,
		std::span<const PointLightData> pointLights, std::span<const ShadowEdge> edges)
	{
        if (s_Data.SceneActive) { Flush(); StartBatch(); }
		s_Data.AmbientLight = glm::max(ambient, glm::vec3(0.0f));
		s_Data.Lighting = {};
        auto& data = s_Data.Lighting;
        data.AmbientCount = glm::vec4(s_Data.AmbientLight, 0);
        uint32_t count=0;
        for (const auto& light : pointLights) {
            if (count == 32) break;
            if (!(light.Radius > 0) || !(light.Intensity > 0)) continue;
            data.PositionRadius[count] = glm::vec4(light.Position, light.Radius);
            data.ColorIntensity[count] = glm::vec4(glm::max(light.Color, glm::vec3(0)), light.Intensity);
            data.Falloff[count] = glm::vec4(std::max(light.Falloff, .0001f), 0,0,0); ++count;
        }
        data.AmbientCount.w = static_cast<float>(count);
        // Lighting only matters when something actually contributes:
        // a non-default ambient, at least one valid point light, or
        // shadow-casting edges. Otherwise lit sprites multiply by
        // ambient white, so skip the lighting path entirely.
        s_Data.SceneLightingActive = count > 0
            || !edges.empty()
            || s_Data.AmbientLight != glm::vec3(1.0f);
        data.EdgeCount.x = static_cast<int>(std::min<size_t>(64, edges.size()));
        for (int i=0; i<data.EdgeCount.x; ++i) { data.Edges[i] = glm::vec4(edges[i].A, edges[i].B); data.EdgeOwners[i].x=edges[i].EntityID; }
        if (s_Data.LightingBuffer) s_Data.LightingBuffer->SetData(&data, sizeof(data));
	}

	void Renderer2D::BeginScene(const Camera& camera, const glm::mat4& transform)
	{
		TC_PROFILE_FUNCTION();

		s_Data.CameraBuffer.ViewProjection = camera.GetProjection() * glm::inverse(transform);
		s_Data.CameraUniformBuffer->SetData(&s_Data.CameraBuffer, sizeof(Renderer2DData::CameraData));

		StartBatch();
		s_Data.SceneActive = true;
	}

	void Renderer2D::BeginScene(const RenderCameraView& view)
	{
		TC_PROFILE_FUNCTION();

		s_Data.CameraBuffer.ViewProjection = view.ViewProjection;
		s_Data.CameraUniformBuffer->SetData(&s_Data.CameraBuffer, sizeof(Renderer2DData::CameraData));

		StartBatch();
		s_Data.SceneActive = true;
	}

	void Renderer2D::EndScene()
	{
		TC_PROFILE_FUNCTION();

		Flush();
		s_Data.SceneActive = false;
		s_Data.BatchMaterial.reset();
		s_Data.BatchShader.reset();
		s_Data.MaterialMainTexture.reset();
	}

	void Renderer2D::StartBatch()
	{
		s_Data.QuadIndexCount = 0;
		s_Data.QuadVertexBufferPtr = s_Data.QuadVertexBufferBase;
		s_Data.CircleIndexCount = 0;
		s_Data.CircleVertexBufferPtr = s_Data.CircleVertexBufferBase;
		s_Data.LineVertexCount = 0;
		s_Data.LineVertexBufferPtr = s_Data.LineVertexBufferBase;

		for (uint32_t slot = 1; slot < Renderer2DData::MaxTextureSlots; ++slot)
			s_Data.TextureSlots[slot].reset();
		s_Data.TextureSlotIndex = 1;
	}

	void Renderer2D::Flush()
	{
		if (s_Data.QuadIndexCount > 0)
		{
			const uint32_t dataSize = static_cast<uint32_t>(
				reinterpret_cast<uint8_t*>(s_Data.QuadVertexBufferPtr) -
				reinterpret_cast<uint8_t*>(s_Data.QuadVertexBufferBase));
			s_Data.QuadVertexBuffer->SetData(s_Data.QuadVertexBufferBase, dataSize);

			if (s_Data.BatchMaterial && s_Data.BatchShader)
				BindMaterialBatch();
			else
			{
				for (uint32_t i = 0; i < s_Data.TextureSlotIndex; i++)
					s_Data.TextureSlots[i]->Bind(i);
				s_Data.QuadShader->Bind();
			}
			RenderCommand::DrawIndexed(s_Data.QuadVertexArray, s_Data.QuadIndexCount);
			s_Data.Stats.DrawCalls++;
		}

		if (s_Data.CircleIndexCount > 0)
		{
			const uint32_t dataSize = static_cast<uint32_t>(
				reinterpret_cast<uint8_t*>(s_Data.CircleVertexBufferPtr) -
				reinterpret_cast<uint8_t*>(s_Data.CircleVertexBufferBase));
			s_Data.CircleVertexBuffer->SetData(s_Data.CircleVertexBufferBase, dataSize);

			s_Data.CircleShader->Bind();
			RenderCommand::DrawIndexed(s_Data.CircleVertexArray, s_Data.CircleIndexCount);
			s_Data.Stats.DrawCalls++;
		}

		if (s_Data.LineVertexCount > 0)
		{
			const uint32_t dataSize = static_cast<uint32_t>(
				reinterpret_cast<uint8_t*>(s_Data.LineVertexBufferPtr) -
				reinterpret_cast<uint8_t*>(s_Data.LineVertexBufferBase));
			s_Data.LineVertexBuffer->SetData(s_Data.LineVertexBufferBase, dataSize);

			s_Data.LineShader->Bind();
			RenderCommand::SetLineWidth(s_Data.LineWidth);
			RenderCommand::DrawLines(s_Data.LineVertexArray, s_Data.LineVertexCount);
			s_Data.Stats.DrawCalls++;
		}

		// Flush is public, so leave all CPU staging buffers ready for additional
		// submissions instead of allowing EndScene to draw the same data again.
		s_Data.QuadIndexCount = 0;
		s_Data.QuadVertexBufferPtr = s_Data.QuadVertexBufferBase;
		s_Data.CircleIndexCount = 0;
		s_Data.CircleVertexBufferPtr = s_Data.CircleVertexBufferBase;
		s_Data.LineVertexCount = 0;
		s_Data.LineVertexBufferPtr = s_Data.LineVertexBufferBase;
	}

	void Renderer2D::NextBatch()
	{
		Flush();
		StartBatch();
	}

	void Renderer2D::DrawQuad(const glm::vec2& position, const glm::vec2& size, const glm::vec4& color)
	{
		DrawQuad({ position.x, position.y, 0.0f }, size, color);
	}

	void Renderer2D::DrawQuad(const glm::vec3& position, const glm::vec2& size, const glm::vec4& color)
	{
		TC_PROFILE_FUNCTION();

		glm::mat4 transform = glm::translate(glm::mat4(1.0f), position)
			* glm::scale(glm::mat4(1.0f), { size.x, size.y, 1.0f });

		DrawQuad(transform, color);
	}

	void Renderer2D::DrawQuad(const glm::vec2& position, const glm::vec2& size, const Ref<Texture2D>& texture, float tilingFactor, const glm::vec4& tintColor)
	{
		DrawQuad({ position.x, position.y, 0.0f }, size, texture, tilingFactor, tintColor);
	}

	void Renderer2D::DrawQuad(const glm::vec3& position, const glm::vec2& size, const Ref<Texture2D>& texture, float tilingFactor, const glm::vec4& tintColor)
	{
		TC_PROFILE_FUNCTION();

		glm::mat4 transform = glm::translate(glm::mat4(1.0f), position)
			* glm::scale(glm::mat4(1.0f), { size.x, size.y, 1.0f });

		DrawQuad(transform, texture, tilingFactor, tintColor);
	}

	void Renderer2D::DrawQuad(const glm::mat4& transform, const glm::vec4& color,
		int entityID, bool lit)
	{
		TC_PROFILE_FUNCTION();

		constexpr size_t quadVertexCount = 4;
		const float textureIndex = 0.0f; // White Texture
		constexpr glm::vec2 textureCoords[] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
		const float tilingFactor = 1.0f;

		(void)SyncQuadMaterial(s_Data.WhiteTexture);
		if (s_Data.QuadIndexCount >= Renderer2DData::MaxIndices || (s_Data.SpriteNormal && s_Data.TextureSlotIndex + 2 >= s_Data.ActiveTextureSlots))
			NextBatch();

		// Both values are identical for every vertex of this quad. NormalTextureIndex
		// may claim a slot, so it must run after the batch-capacity check above.
		const float normalIndex = NormalTextureIndex(lit);
		const glm::vec4 normalBasis = NormalBasis(transform);

		for (size_t i = 0; i < quadVertexCount; i++)
		{
			const glm::vec3 worldPosition = glm::vec3(
				transform * s_Data.QuadVertexPositions[i]);
			s_Data.QuadVertexBufferPtr->Position = worldPosition;
			s_Data.QuadVertexBufferPtr->Color = color;
            s_Data.QuadVertexBufferPtr->Lit =
                (lit && s_Data.SceneLightingActive) ? 1.f : 0.f;
            s_Data.QuadVertexBufferPtr->NormalIndex = normalIndex;
            s_Data.QuadVertexBufferPtr->NormalBasis = normalBasis;
			s_Data.QuadVertexBufferPtr->TexCoord = textureCoords[i];
			s_Data.QuadVertexBufferPtr->TexIndex = textureIndex;
			s_Data.QuadVertexBufferPtr->TilingFactor = tilingFactor;
			s_Data.QuadVertexBufferPtr->EntityID = entityID;
			s_Data.QuadVertexBufferPtr++;
		}

		s_Data.QuadIndexCount += 6;

		s_Data.Stats.QuadCount++;
	}

	void Renderer2D::DrawLitQuad(const glm::mat4& transform,
		const glm::vec4& color, int entityID)
	{
		DrawQuad(transform, color, entityID, true);
	}

	void Renderer2D::DrawQuad(const glm::mat4& transform,
		const Ref<Texture2D>& texture, float tilingFactor,
		const glm::vec4& tintColor, int entityID, bool lit)
	{
		if (tilingFactor == 1.0f)
		{
			DrawTexturedQuadRegion(transform, texture, { 0.0f, 0.0f },
				{ 1.0f, 1.0f }, tintColor, entityID, lit);
			return;
		}
		TC_PROFILE_FUNCTION();

		constexpr size_t quadVertexCount = 4;
		constexpr glm::vec2 textureCoords[] = { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f } };
		const Ref<Texture2D>& resolvedTexture = texture && texture->IsLoaded() ? texture : s_Data.WhiteTexture;

		const float materialTextureIndex = SyncQuadMaterial(resolvedTexture);
		if (s_Data.QuadIndexCount >= Renderer2DData::MaxIndices || (s_Data.SpriteNormal && s_Data.TextureSlotIndex + 2 >= s_Data.ActiveTextureSlots))
			NextBatch();

		float textureIndex = 0.0f;
		const bool usesWhiteTexture = materialTextureIndex >= 0.0f
			|| *resolvedTexture == *s_Data.WhiteTexture;
		for (uint32_t i = 1; !usesWhiteTexture && i < s_Data.TextureSlotIndex; i++)
		{
			if (*s_Data.TextureSlots[i] == *resolvedTexture)
			{
				textureIndex = (float)i;
				break;
			}
		}

		if (!usesWhiteTexture && textureIndex == 0.0f)
		{
			if (s_Data.TextureSlotIndex >= s_Data.ActiveTextureSlots)
				NextBatch();

			textureIndex = (float)s_Data.TextureSlotIndex;
			s_Data.TextureSlots[s_Data.TextureSlotIndex] = resolvedTexture;
			s_Data.TextureSlotIndex++;
		}

		// Computed once for the quad; NormalTextureIndex may claim a slot, so it
		// must run after the batch-capacity check above.
		const float normalIndex = NormalTextureIndex(lit);
		const glm::vec4 normalBasis = NormalBasis(transform);

		for (size_t i = 0; i < quadVertexCount; i++)
		{
			const glm::vec3 worldPosition = glm::vec3(
				transform * s_Data.QuadVertexPositions[i]);
			s_Data.QuadVertexBufferPtr->Position = worldPosition;
			s_Data.QuadVertexBufferPtr->Color = tintColor;
            s_Data.QuadVertexBufferPtr->Lit =
                (lit && s_Data.SceneLightingActive) ? 1.f : 0.f;
            s_Data.QuadVertexBufferPtr->NormalIndex = normalIndex;
            s_Data.QuadVertexBufferPtr->NormalBasis = normalBasis;
			s_Data.QuadVertexBufferPtr->TexCoord = textureCoords[i];
			s_Data.QuadVertexBufferPtr->TexIndex = textureIndex;
			s_Data.QuadVertexBufferPtr->TilingFactor = tilingFactor;
			s_Data.QuadVertexBufferPtr->EntityID = entityID;
			s_Data.QuadVertexBufferPtr++;
		}

		s_Data.QuadIndexCount += 6;

		s_Data.Stats.QuadCount++;
	}

	void Renderer2D::DrawTexturedQuadRegion(const glm::mat4& transform,
		const Ref<Texture2D>& texture, const glm::vec2& uvMin,
		const glm::vec2& uvMax, const glm::vec4& tintColor, int entityID,
		bool lit)
	{
		TC_PROFILE_FUNCTION();
		std::array<glm::vec3, 4> positions{};
		for (size_t index = 0; index < positions.size(); ++index)
			positions[index] = glm::vec3(
				transform * s_Data.QuadVertexPositions[index]);
		const std::array<glm::vec2, 4> textureCoordinates = {{
			{ uvMin.x, uvMin.y }, { uvMax.x, uvMin.y },
			{ uvMax.x, uvMax.y }, { uvMin.x, uvMax.y }
		}};
		DrawTexturedQuadVertices(positions, texture, textureCoordinates,
			tintColor, entityID, lit);
	}

	void Renderer2D::DrawTexturedQuadVertices(
		const std::array<glm::vec3, 4>& positions,
		const Ref<Texture2D>& texture,
		const std::array<glm::vec2, 4>& textureCoordinates,
		const glm::vec4& tintColor, int entityID, bool lit)
	{
		TC_PROFILE_FUNCTION();
		const Ref<Texture2D>& resolvedTexture = texture && texture->IsLoaded()
			? texture : s_Data.WhiteTexture;
		const float materialTextureIndex = SyncQuadMaterial(resolvedTexture);
		if (s_Data.QuadIndexCount >= Renderer2DData::MaxIndices || (s_Data.SpriteNormal && s_Data.TextureSlotIndex + 2 >= s_Data.ActiveTextureSlots))
			NextBatch();

		float textureIndex = 0.0f;
		const bool usesWhiteTexture = materialTextureIndex >= 0.0f
			|| *resolvedTexture == *s_Data.WhiteTexture;
		for (uint32_t index = 1; !usesWhiteTexture
			&& index < s_Data.TextureSlotIndex; ++index)
		{
			if (*s_Data.TextureSlots[index] == *resolvedTexture)
			{
				textureIndex = static_cast<float>(index);
				break;
			}
		}
		if (!usesWhiteTexture && textureIndex == 0.0f)
		{
			if (s_Data.TextureSlotIndex >= s_Data.ActiveTextureSlots)
				NextBatch();
			textureIndex = static_cast<float>(s_Data.TextureSlotIndex);
			s_Data.TextureSlots[s_Data.TextureSlotIndex++] = resolvedTexture;
		}

		// Computed once for the quad; NormalTextureIndex may claim a slot, so it
		// must run after the batch-capacity check above.
		const float normalIndex = NormalTextureIndex(lit);
		const glm::vec4 normalBasis = NormalBasis(glm::mat4(
			glm::vec4(positions[1] - positions[0], 0),
			glm::vec4(positions[3] - positions[0], 0),
			glm::vec4(0, 0, 1, 0), glm::vec4(0, 0, 0, 1)));

		for (size_t index = 0; index < 4; ++index)
		{
			const glm::vec3 worldPosition = positions[index];
			s_Data.QuadVertexBufferPtr->Position = worldPosition;
			s_Data.QuadVertexBufferPtr->Color = tintColor;
            s_Data.QuadVertexBufferPtr->Lit =
                (lit && s_Data.SceneLightingActive) ? 1.f : 0.f;
            s_Data.QuadVertexBufferPtr->NormalIndex = normalIndex;
            s_Data.QuadVertexBufferPtr->NormalBasis = normalBasis;
			s_Data.QuadVertexBufferPtr->TexCoord = textureCoordinates[index];
			s_Data.QuadVertexBufferPtr->TexIndex = textureIndex;
			s_Data.QuadVertexBufferPtr->TilingFactor = 1.0f;
			s_Data.QuadVertexBufferPtr->EntityID = entityID;
			++s_Data.QuadVertexBufferPtr;
		}
		s_Data.QuadIndexCount += 6;
		++s_Data.Stats.QuadCount;
	}

	void Renderer2D::DrawCircle(const glm::mat4& transform, const glm::vec4& color,
		float thickness, float fade, int entityID)
	{
		TC_PROFILE_FUNCTION();

		if (!std::isfinite(thickness) || thickness < 0.0f || thickness > 1.0f ||
			!std::isfinite(fade) || fade <= 0.0f)
		{
			TC_Core_Warn("DrawCircle requires thickness in [0, 1] and a finite fade greater than zero");
			return;
		}

		if (s_Data.CircleIndexCount + 6 > Renderer2DData::MaxIndices)
			NextBatch();

		for (size_t i = 0; i < 4; i++)
		{
			const glm::vec4 worldPosition = transform * s_Data.QuadVertexPositions[i];
			s_Data.CircleVertexBufferPtr->WorldPosition = glm::vec3(worldPosition);
			s_Data.CircleVertexBufferPtr->LocalPosition =
				glm::vec3(s_Data.QuadVertexPositions[i]) * 2.0f;
			s_Data.CircleVertexBufferPtr->Color = color;
			s_Data.CircleVertexBufferPtr->Thickness = thickness;
			s_Data.CircleVertexBufferPtr->Fade = fade;
			s_Data.CircleVertexBufferPtr->EntityID = entityID;
			s_Data.CircleVertexBufferPtr++;
		}

		s_Data.CircleIndexCount += 6;
		s_Data.Stats.CircleCount++;
	}

	void Renderer2D::DrawLine(const glm::vec3& start, const glm::vec3& end,
		const glm::vec4& color, int entityID)
	{
		TC_PROFILE_FUNCTION();

		if (s_Data.LineVertexCount + 2 > Renderer2DData::MaxVertices)
			NextBatch();

		s_Data.LineVertexBufferPtr->Position = start;
		s_Data.LineVertexBufferPtr->Color = color;
		s_Data.LineVertexBufferPtr->EntityID = entityID;
		s_Data.LineVertexBufferPtr++;

		s_Data.LineVertexBufferPtr->Position = end;
		s_Data.LineVertexBufferPtr->Color = color;
		s_Data.LineVertexBufferPtr->EntityID = entityID;
		s_Data.LineVertexBufferPtr++;

		s_Data.LineVertexCount += 2;
		s_Data.Stats.LineCount++;
	}

	void Renderer2D::DrawRect(const glm::vec2& position, const glm::vec2& size,
		const glm::vec4& color, int entityID)
	{
		DrawRect(glm::vec3(position, 0.0f), size, color, entityID);
	}

	void Renderer2D::DrawRect(const glm::vec3& position, const glm::vec2& size,
		const glm::vec4& color, int entityID)
	{
		const glm::mat4 transform = glm::translate(glm::mat4(1.0f), position) *
			glm::scale(glm::mat4(1.0f), glm::vec3(size, 1.0f));
		DrawRect(transform, color, entityID);
	}

	void Renderer2D::DrawRect(const glm::mat4& transform, const glm::vec4& color,
		int entityID)
	{
		glm::vec3 lineVertices[4];
		for (size_t i = 0; i < 4; i++)
			lineVertices[i] = glm::vec3(transform * s_Data.QuadVertexPositions[i]);

		DrawLine(lineVertices[0], lineVertices[1], color, entityID);
		DrawLine(lineVertices[1], lineVertices[2], color, entityID);
		DrawLine(lineVertices[2], lineVertices[3], color, entityID);
		DrawLine(lineVertices[3], lineVertices[0], color, entityID);
	}

	float Renderer2D::GetLineWidth()
	{
		return s_Data.LineWidth;
	}

	void Renderer2D::SetLineWidth(float width)
	{
		if (!std::isfinite(width) || width <= 0.0f)
		{
			TC_Core_Warn("Renderer2D line width must be finite and greater than zero");
			return;
		}

		if (width == s_Data.LineWidth)
			return;

		// glLineWidth is global draw state. Preserve the width of lines already
		// queued in this batch before switching to the new value.
		if (s_Data.SceneActive && s_Data.LineVertexCount > 0)
			NextBatch();

		s_Data.LineWidth = width;
	}

	void Renderer2D::DrawRotatedQuad(const glm::vec2& position, const glm::vec2& size, float rotation, const glm::vec4& color)
	{
		DrawRotatedQuad({ position.x, position.y, 0.0f }, size, rotation, color);
	}

	void Renderer2D::DrawRotatedQuad(const glm::vec3& position, const glm::vec2& size, float rotation, const glm::vec4& color)
	{
		TC_PROFILE_FUNCTION();

		glm::mat4 transform = glm::translate(glm::mat4(1.0f), position)
			* glm::rotate(glm::mat4(1.0f), glm::radians(rotation), { 0.0f, 0.0f, 1.0f })
			* glm::scale(glm::mat4(1.0f), { size.x, size.y, 1.0f });

		DrawQuad(transform, color);
	}

	void Renderer2D::DrawRotatedQuad(const glm::vec2& position, const glm::vec2& size, float rotation, const Ref<Texture2D>& texture, float tilingFactor, const glm::vec4& tintColor)
	{
		DrawRotatedQuad({ position.x, position.y, 0.0f }, size, rotation, texture, tilingFactor, tintColor);
	}

	void Renderer2D::DrawRotatedQuad(const glm::vec3& position, const glm::vec2& size, float rotation, const Ref<Texture2D>& texture, float tilingFactor, const glm::vec4& tintColor)
	{
		TC_PROFILE_FUNCTION();

		glm::mat4 transform = glm::translate(glm::mat4(1.0f), position)
			* glm::rotate(glm::mat4(1.0f), glm::radians(rotation), { 0.0f, 0.0f, 1.0f })
			* glm::scale(glm::mat4(1.0f), { size.x, size.y, 1.0f });

		DrawQuad(transform, texture, tilingFactor, tintColor);
	}

	void Renderer2D::DrawSprite(const glm::mat4& transform, SpriteRenderer& src, int entityID)
    {
        struct ResetNormal { ~ResetNormal() {
            s_Data.SpriteNormal.reset();
            s_Data.PendingMaterial.reset();
            s_Data.PendingShader.reset();
        } } reset;
        AssetHandle normal = src.NormalMap;
        glm::vec4 tint = src._Color;
        bool lit = true;
        if (const auto material=AssetManager::Get().GetRuntimeMaterial(src.MaterialHandle)) {
            const uint64_t shaderHandle = static_cast<uint64_t>(material->Shader);
            if (shaderHandle != BuiltinSprite2DShader && shaderHandle != 0
                && !s_Data.FailedMaterialShaders.contains(shaderHandle)) {
                // Custom 2D material: the shader consumes the built-in quad
                // vertex layout and Camera block, and does its own lighting.
                if (Ref<Shader> shader = AssetManager::Get().LoadShader(material->Shader)) {
                    s_Data.PendingMaterial = material;
                    s_Data.PendingShader = std::move(shader);
                    lit = false;
                    normal = AssetHandle(0);
                } else {
                    s_Data.FailedMaterialShaders.insert(shaderHandle);
                    TC_Core_Warn("Sprite material shader {0} is unavailable; using the built-in sprite shader", shaderHandle);
                }
            }
            if (shaderHandle==BuiltinSprite2DShader) {
                for (const auto& binding : material->Textures) if (binding.Name=="NormalMap" && static_cast<uint64_t>(normal)==0) normal=binding.Texture;
                for (const auto& parameter : material->Parameters) {
                    if (parameter.Name=="Tint" && parameter.Type==MaterialParameterType::Float4) tint*=glm::vec4(parameter.AsFloat(0),parameter.AsFloat(1),parameter.AsFloat(2),parameter.AsFloat(3));
                    if (parameter.Name=="Lit" && parameter.Type==MaterialParameterType::Bool) lit=parameter.AsBool();
                }
            }
        }
        s_Data.SpriteNormal = static_cast<uint64_t>(normal) ? AssetManager::Get().LoadTexture(normal) : nullptr;
		const AssetHandle spriteHandle = src.RuntimeSpriteOverrideActive
			? src.RuntimeSpriteOverrideHandle : src.SpriteHandle;
		if (static_cast<uint64_t>(spriteHandle) == 0)
		{
			src.Sprite.reset();
			return;
		}

		AssetManager& assets = AssetManager::Get();
		src.Sprite = assets.LoadTexture(spriteHandle);
		if (!src.Sprite)
			return;
        // The built-in panel has a quarter-unit border. Keep the border fixed
        // in world space as the object scales, collapsing the centre at small sizes.
        if (uint64_t(spriteHandle) == BuiltInNineSlicedSpriteHandleValue) {
            auto cuts = [](float size) {
                const float inner = size > .5f ? .5f - .25f/size : 0.f;
                return std::array<float,4>{-.5f,-inner,inner,.5f};
            };
            const auto xs = cuts(glm::length(glm::vec3(transform[0])));
            const auto ys = cuts(glm::length(glm::vec3(transform[1])));
            constexpr float uv[] = {0,.25f,.75f,1};
            for (int y=0;y<3;++y) for (int x=0;x<3;++x) {
                const float w=xs[x+1]-xs[x], h=ys[y+1]-ys[y];
                if (w<=0 || h<=0) continue;
                const auto region = glm::scale(glm::translate(transform,
                    glm::vec3(xs[x]+w*.5f,ys[y]+h*.5f,0)),glm::vec3(w,h,1));
                const int u=src.FlipX ? 3-x : x, v=src.FlipY ? 3-y : y;
                DrawTexturedQuadRegion(region,src.Sprite,{uv[u],uv[v]},
                    {uv[u+(src.FlipX?-1:1)],uv[v+(src.FlipY?-1:1)]},tint,entityID,lit);
            }
            return;
        }
		ResolvedSpriteAsset resolved;
		SpriteRenderGeometry geometry;
		bool usesGeometry = false;
		if (!assets.ResolveSpriteAsset(spriteHandle, resolved))
		{
			if (!src.FlipX && !src.FlipY)
			{
				DrawQuad(transform, src.Sprite, src.TilingFactor, tint, entityID,
					lit);
				return;
			}
			glm::vec2 uvMin(0.0f);
			glm::vec2 uvMax(src.TilingFactor, src.TilingFactor);
			ApplySpriteFlip(src.FlipX, src.FlipY, uvMin, uvMax);
			DrawTexturedQuadRegion(transform, src.Sprite, uvMin, uvMax, tint,
				entityID, lit);
			return;
		}
		if (!ResolveSpriteGeometry(resolved, src.Sprite->GetWidth(),
			src.Sprite->GetHeight(), geometry, usesGeometry))
			return;
		if (!usesGeometry)
		{
			if (s_Data.PixelSnap > 0.0f)
			{
				// Legacy unit-quad sprites snap the same way.
				geometry.Width = geometry.Height = 1.0f;
				geometry.UMin = geometry.VMin = 0.0f;
				geometry.UMax = geometry.VMax = src.TilingFactor;
			}
			else
			{
				if (!src.FlipX && !src.FlipY)
				{
					DrawQuad(transform, src.Sprite, src.TilingFactor, tint,
						entityID, lit);
					return;
				}
				glm::vec2 uvMin(0.0f);
				glm::vec2 uvMax(src.TilingFactor, src.TilingFactor);
				ApplySpriteFlip(src.FlipX, src.FlipY, uvMin, uvMax);
				DrawTexturedQuadRegion(transform, src.Sprite, uvMin, uvMax, tint,
					entityID, lit);
				return;
			}
		}
		glm::vec2 uvMin(geometry.UMin, geometry.VMin);
		glm::vec2 uvMax(geometry.UMax, geometry.VMax);
		glm::mat4 quad = transform * SpriteGeometryTransform(geometry);
		if (s_Data.PixelSnap > 0.0f)
		{
			// Snap the quad's lower-left corner, not its centre: odd-sized
			// sprites then still land on whole pixels.
			const glm::vec3 corner = glm::vec3(quad * glm::vec4(-0.5f, -0.5f, 0.0f, 1.0f));
			const glm::vec3 snapped = SnapToPixelGrid(corner, s_Data.PixelSnap);
			quad[3] += glm::vec4(snapped - corner, 0.0f);
			// A hundredth of a texel: enough to keep rounding from sampling the
			// neighbouring atlas texel, too small to move any visible pixel.
			const glm::vec2 inset(0.01f / src.Sprite->GetWidth(),
				0.01f / src.Sprite->GetHeight());
			uvMin += inset;
			uvMax -= inset;
		}
		// Flip after the inset: the inset is symmetric around the region, so
		// swapping the bounds keeps the same shrunk coverage.
		ApplySpriteFlip(src.FlipX, src.FlipY, uvMin, uvMax);
		DrawTexturedQuadRegion(quad, src.Sprite, uvMin, uvMax, tint, entityID, lit);
	}

	void Renderer2D::ApplySpriteFlip(bool flipX, bool flipY, glm::vec2& uvMin,
		glm::vec2& uvMax)
	{
		if (flipX)
			std::swap(uvMin.x, uvMax.x);
		if (flipY)
			std::swap(uvMin.y, uvMax.y);
	}

	void Renderer2D::SetPixelSnap(float unitsPerPixel)
	{
		s_Data.PixelSnap = std::isfinite(unitsPerPixel) && unitsPerPixel > 0.0f
			? unitsPerPixel : 0.0f;
	}

	float Renderer2D::GetPixelSnap()
	{
		return s_Data.PixelSnap;
	}

	glm::mat4 Renderer2D::SpriteGeometryTransform(const SpriteRenderGeometry& geometry)
	{
		return glm::translate(glm::mat4(1.0f),
				{ geometry.OffsetX, geometry.OffsetY, 0.0f })
			* glm::scale(glm::mat4(1.0f),
				{ geometry.Width, geometry.Height, 1.0f });
	}

	glm::mat4 Renderer2D::GetSpriteLocalTransform(AssetHandle spriteHandle)
	{
		if (static_cast<uint64_t>(spriteHandle) == 0)
			return glm::mat4(1.0f);
		AssetManager& assets = AssetManager::Get();
		ResolvedSpriteAsset resolved;
		if (!assets.ResolveSpriteAsset(spriteHandle, resolved)
			|| (!resolved.IsSubAsset && resolved.WholeTexturePixelsPerUnit <= 0.0f))
			return glm::mat4(1.0f);
		const Ref<Texture2D> texture = assets.LoadTexture(spriteHandle);
		if (!texture)
			return glm::mat4(1.0f);
		SpriteRenderGeometry geometry;
		bool usesGeometry = false;
		if (!ResolveSpriteGeometry(resolved, texture->GetWidth(),
			texture->GetHeight(), geometry, usesGeometry) || !usesGeometry)
			return glm::mat4(1.0f);
		return SpriteGeometryTransform(geometry);
	}

	namespace {
		std::atomic<bool> s_SceneDiagnosticsEnabled{ false };
		std::mutex s_SceneDiagnosticsMutex;
		Renderer2D::SceneRenderDiagnostics s_SceneDiagnostics;
	}

	std::string Renderer2D::SceneRenderDiagnostics::ToJson(uint64_t frame) const
	{
		const auto number = [](float value)
		{
			if (!std::isfinite(value))
				return std::string("null");
			char buffer[32];
			std::snprintf(buffer, sizeof(buffer), "%.6g", static_cast<double>(value));
			return std::string(buffer);
		};
		const Statistics stats = Renderer2D::GetStats();
		std::string json;
		json.reserve(256 + DrawOrder.size() * 96);
		json += "{\n  \"frame\": " + std::to_string(frame);
		json += ",\n  \"view\": { \"minX\": " + number(ViewMin.x)
			+ ", \"minY\": " + number(ViewMin.y)
			+ ", \"maxX\": " + number(ViewMax.x)
			+ ", \"maxY\": " + number(ViewMax.y) + " }";
		json += ",\n  \"sprites\": { \"total\": " + std::to_string(Sprites)
			+ ", \"inactive\": " + std::to_string(SpritesInactive)
			+ ", \"culled\": " + std::to_string(SpritesCulled)
			+ ", \"submitted\": " + std::to_string(SpritesSubmitted) + " }";
		json += ",\n  \"tiles\": { \"cells\": " + std::to_string(TileCells)
			+ ", \"culled\": " + std::to_string(TilesCulled)
			+ ", \"submitted\": " + std::to_string(TilesSubmitted) + " }";
		json += ",\n  \"renderer\": { \"drawCalls\": " + std::to_string(stats.DrawCalls)
			+ ", \"quads\": " + std::to_string(stats.QuadCount)
			+ ", \"circles\": " + std::to_string(stats.CircleCount)
			+ ", \"lines\": " + std::to_string(stats.LineCount) + " }";
		json += ",\n  \"drawOrder\": [";
		for (size_t index = 0; index < DrawOrder.size(); ++index)
		{
			const DrawItem& item = DrawOrder[index];
			json += index == 0 ? "\n    " : ",\n    ";
			json += "{ \"layer\": " + std::to_string(item.SortingLayer)
				+ ", \"order\": " + std::to_string(item.OrderInLayer)
				+ ", \"entity\": \"" + std::to_string(item.EntityID)
				+ "\", \"sprite\": \"" + std::to_string(item.SpriteHandle)
				+ "\", \"coloredQuad\": " + (item.ColoredQuad ? "true" : "false") + " }";
		}
		json += DrawOrder.empty() ? "]\n}\n" : "\n  ]\n}\n";
		return json;
	}

	void Renderer2D::SetSceneDiagnosticsEnabled(bool enabled)
	{
		s_SceneDiagnosticsEnabled.store(enabled, std::memory_order_relaxed);
	}

	bool Renderer2D::IsSceneDiagnosticsEnabled()
	{
		return s_SceneDiagnosticsEnabled.load(std::memory_order_relaxed);
	}

	void Renderer2D::SubmitSceneDiagnostics(SceneRenderDiagnostics diagnostics)
	{
		std::lock_guard lock(s_SceneDiagnosticsMutex);
		s_SceneDiagnostics = std::move(diagnostics);
	}

	Renderer2D::SceneRenderDiagnostics Renderer2D::GetSceneDiagnostics()
	{
		std::lock_guard lock(s_SceneDiagnosticsMutex);
		return s_SceneDiagnostics;
	}

	void Renderer2D::ResetStats()
	{
		memset(&s_Data.Stats, 0, sizeof(Statistics));
	}

	Renderer2D::Statistics Renderer2D::GetStats()
	{
		return s_Data.Stats;
	}

}
