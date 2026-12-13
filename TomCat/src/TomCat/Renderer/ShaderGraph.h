#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace TomCat {

	enum class ShaderValueType : uint8_t
	{
		Float = 0,
		Vec2,
		Vec3,
		Vec4,
		Texture2D
	};

	enum class ShaderNodeKind : uint8_t
	{
		ConstantFloat = 0,
		ConstantColor,
		UV,
		TextureSample,
		Add,
		Multiply,
		Lerp,
		Normalize,
		NormalUnpack,
		Fresnel,
		PbrMasterOutput,
		UnlitMasterOutput
	};

	struct ShaderGraphNode
	{
		uint32_t Id = 0;
		ShaderNodeKind Kind = ShaderNodeKind::ConstantFloat;
		std::string Name;
		glm::vec2 EditorPos{ 0.0f };
		glm::vec4 ConstValue{ 1.0f, 1.0f, 1.0f, 1.0f };
		std::string ParameterName;
		uint32_t TextureBindingSlot = 0;
	};

	struct ShaderGraphLink
	{
		uint32_t FromNode = 0;
		uint32_t FromPort = 0;
		uint32_t ToNode = 0;
		uint32_t ToPort = 0;
	};

	struct ShaderGraphAsset
	{
		uint32_t SchemaVersion = 1;
		std::string Name = "NewShaderGraph";
		bool IsPbr = true;
		std::vector<ShaderGraphNode> Nodes;
		std::vector<ShaderGraphLink> Links;

		static ShaderGraphAsset CreateDefaultPbr();

		std::string SerializeToYaml() const;
		bool DeserializeFromYaml(const std::string& yaml, std::string* outError = nullptr);
	};

	struct ShaderGraphReflectionBinding
	{
		std::string Name;
		ShaderValueType Type = ShaderValueType::Float;
		uint32_t Binding = 0;
	};

	struct ShaderGraphCompileResult
	{
		bool Succeeded = false;
		uint32_t ErrorNodeId = 0;
		std::string Error;
		uint32_t SamplerCount = 0;
		uint32_t VariantCount = 1;
		std::string VertexGlslOpenGL;
		std::string FragmentGlslOpenGL;
		std::string VertexGlslVulkan;
		std::string FragmentGlslVulkan;
		std::vector<ShaderGraphReflectionBinding> Reflection;
	};

	class ShaderGraphCompiler
	{
	public:
		static constexpr uint32_t MaxSamplerLimit = 16;

		// Compiles typed ShaderGraph into shared IR -> dual-backend OpenGL/Vulkan GLSL + reflection.
		// Rejects cycles, invalid links, missing master node, and sampler limit overflow.
		static ShaderGraphCompileResult Compile(const ShaderGraphAsset& graph);
	};

	const char* ShaderNodeKindToString(ShaderNodeKind kind);

} // namespace TomCat
