#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Asset/Asset.h"
#include "TomCat/Renderer/MaterialCache.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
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
		UnlitMasterOutput,
		Subtract, Minimum, Maximum, OneMinus, Saturate, Absolute, Dot3, Sine, Fraction
	};

    inline const char* ShaderInputName(ShaderNodeKind kind, uint32_t port)
    {
        using K=ShaderNodeKind;
        static constexpr const char* pbr[]={"Albedo","Roughness","Metallic","Emission"};
        static constexpr const char* math[]={"A","B","Factor"};
        switch(kind) {
            case K::PbrMasterOutput: return port<4 ? pbr[port] : nullptr;
            case K::UnlitMasterOutput: return port==0 ? "Color" : nullptr;
            case K::TextureSample: return port==0 ? "UV" : nullptr;
            case K::OneMinus: case K::Saturate: case K::Absolute: case K::Sine: case K::Fraction:
                return port==0 ? "In" : nullptr;
            case K::Subtract: case K::Minimum: case K::Maximum: case K::Dot3:
            case K::Add: case K::Multiply: return port<2 ? math[port] : nullptr;
            case K::Lerp: return port<3 ? math[port] : nullptr;
            case K::Normalize: case K::NormalUnpack: return port==0 ? "Vector" : nullptr;
            default: return nullptr;
        }
    }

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
		std::string CombinedGlslSource; // #type vertex / #type fragment for .glsl Shader asset
		glm::vec4 DefaultBaseColor{ 1.0f };
		float DefaultRoughness = 0.5f;
		float DefaultMetallic = 0.0f;
		glm::vec3 DefaultEmission{ 0.0f };
		std::vector<ShaderGraphReflectionBinding> Reflection;
	};

	struct ShaderGraphExportResult
	{
		bool Succeeded = false;
		std::filesystem::path GraphPath;
		std::filesystem::path ShaderPath;
		std::filesystem::path MaterialPath;
		AssetHandle ShaderHandle{ 0 };
		AssetHandle MaterialHandle{ 0 };
		std::string Error;
	};

	class ShaderGraphCompiler
	{
	public:
		static constexpr uint32_t MaxSamplerLimit = 16;

		// Compiles typed ShaderGraph into shared IR -> dual-backend OpenGL/Vulkan GLSL + reflection.
		// Emits Renderer3D-compatible instanced vertex/fragment shaders (location 0 color + location 1 entity ID).
		static ShaderGraphCompileResult Compile(const ShaderGraphAsset& graph);

		// Compiles the graph and constructs a real GPU-ready PBRMaterial3D with CustomShader attached.
		static Ref<PBRMaterial3D> BuildRuntimeMaterial(const ShaderGraphAsset& graph, std::string* outError = nullptr);

		// Exports .tcshadergraph + .glsl + .tcmat assets into outputDir and imports them into AssetManager if active.
		static ShaderGraphExportResult ExportMaterialAssets(
			const ShaderGraphAsset& graph,
			const std::filesystem::path& outputDir,
			bool importIntoAssetManager = true);
	};

	const char* ShaderNodeKindToString(ShaderNodeKind kind);

} // namespace TomCat
