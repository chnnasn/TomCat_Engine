#include "tcpch.h"
#include "TomCat/Renderer/ShaderGraph.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/MaterialArtifact.h"
#include "TomCat/Renderer/Shader.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <fstream>
#include <locale>
#include <queue>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace TomCat {

	const char* ShaderNodeKindToString(ShaderNodeKind kind)
	{
		switch (kind)
		{
			case ShaderNodeKind::ConstantFloat: return "ConstantFloat";
			case ShaderNodeKind::ConstantColor: return "ConstantColor";
			case ShaderNodeKind::UV: return "UV";
			case ShaderNodeKind::TextureSample: return "TextureSample";
			case ShaderNodeKind::Add: return "Add";
			case ShaderNodeKind::Multiply: return "Multiply";
			case ShaderNodeKind::Subtract: return "Subtract";
			case ShaderNodeKind::Minimum: return "Minimum";
			case ShaderNodeKind::Maximum: return "Maximum";
			case ShaderNodeKind::OneMinus: return "OneMinus";
			case ShaderNodeKind::Saturate: return "Saturate";
			case ShaderNodeKind::Absolute: return "Absolute";
			case ShaderNodeKind::Dot3: return "Dot3";
			case ShaderNodeKind::Sine: return "Sine";
			case ShaderNodeKind::Fraction: return "Fraction";
			case ShaderNodeKind::Lerp: return "Lerp";
			case ShaderNodeKind::Normalize: return "Normalize";
			case ShaderNodeKind::NormalUnpack: return "NormalUnpack";
			case ShaderNodeKind::Fresnel: return "Fresnel";
			case ShaderNodeKind::PbrMasterOutput: return "PbrMasterOutput";
			case ShaderNodeKind::UnlitMasterOutput: return "UnlitMasterOutput";
		}
		return "ConstantFloat";
	}

	namespace {
		ShaderNodeKind KindFromString(const std::string& s)
		{
			if (s == "ConstantColor") return ShaderNodeKind::ConstantColor;
			if (s == "UV") return ShaderNodeKind::UV;
			if (s == "TextureSample") return ShaderNodeKind::TextureSample;
			if (s == "Add") return ShaderNodeKind::Add;
			if (s == "Multiply") return ShaderNodeKind::Multiply;
			if (s == "Subtract") return ShaderNodeKind::Subtract;
			if (s == "Minimum") return ShaderNodeKind::Minimum;
			if (s == "Maximum") return ShaderNodeKind::Maximum;
			if (s == "OneMinus") return ShaderNodeKind::OneMinus;
			if (s == "Saturate") return ShaderNodeKind::Saturate;
			if (s == "Absolute") return ShaderNodeKind::Absolute;
			if (s == "Dot3") return ShaderNodeKind::Dot3;
			if (s == "Sine") return ShaderNodeKind::Sine;
			if (s == "Fraction") return ShaderNodeKind::Fraction;
			if (s == "Lerp") return ShaderNodeKind::Lerp;
			if (s == "Normalize") return ShaderNodeKind::Normalize;
			if (s == "NormalUnpack") return ShaderNodeKind::NormalUnpack;
			if (s == "Fresnel") return ShaderNodeKind::Fresnel;
			if (s == "PbrMasterOutput") return ShaderNodeKind::PbrMasterOutput;
			if (s == "UnlitMasterOutput") return ShaderNodeKind::UnlitMasterOutput;
			return ShaderNodeKind::ConstantFloat;
		}
	}

	ShaderGraphAsset ShaderGraphAsset::CreateDefaultPbr()
	{
		ShaderGraphAsset g;
		g.Name = "DefaultPBRGraph";
		g.IsPbr = true;
		g.Nodes = {
			{ 1, ShaderNodeKind::UV, "UV0", { 40, 80 }, { 0, 0, 0, 0 }, "", 0 },
			{ 2, ShaderNodeKind::TextureSample, "AlbedoTex", { 220, 80 }, { 1, 1, 1, 1 }, "u_AlbedoTex", 0 },
			{ 3, ShaderNodeKind::ConstantColor, "BaseTint", { 220, 220 }, { 0.9f, 0.9f, 0.95f, 1.0f }, "u_Tint", 0 },
			{ 4, ShaderNodeKind::Multiply, "MulTint", { 420, 120 }, { 1, 1, 1, 1 }, "", 0 },
			{ 5, ShaderNodeKind::ConstantFloat, "Roughness", { 420, 240 }, { 0.45f, 0, 0, 0 }, "u_Roughness", 0 },
			{ 6, ShaderNodeKind::PbrMasterOutput, "PBR Output", { 640, 140 }, { 0, 0, 0, 0 }, "", 0 }
		};
		g.Links = {
			{ 1, 0, 2, 0 }, // UV -> AlbedoTex.UV
			{ 2, 0, 4, 0 }, // AlbedoTex -> Mul.A
			{ 3, 0, 4, 1 }, // BaseTint -> Mul.B
			{ 4, 0, 6, 0 }, // Mul -> PBR.Albedo (port 0)
			{ 5, 0, 6, 1 }  // Roughness -> PBR.Roughness (port 1)
		};
		return g;
	}

	std::string ShaderGraphAsset::SerializeToYaml() const
	{
		YAML::Emitter out;
		out << YAML::BeginMap;
		out << YAML::Key << "schema" << YAML::Value << SchemaVersion;
		out << YAML::Key << "name" << YAML::Value << Name;
		out << YAML::Key << "isPbr" << YAML::Value << IsPbr;
		out << YAML::Key << "nodes" << YAML::Value << YAML::BeginSeq;
		for (const auto& n : Nodes)
		{
			out << YAML::BeginMap;
			out << YAML::Key << "id" << YAML::Value << n.Id;
			out << YAML::Key << "kind" << YAML::Value << ShaderNodeKindToString(n.Kind);
			out << YAML::Key << "name" << YAML::Value << n.Name;
			out << YAML::Key << "pos" << YAML::Value << YAML::Flow << YAML::BeginSeq << n.EditorPos.x << n.EditorPos.y << YAML::EndSeq;
			out << YAML::Key << "const" << YAML::Value << YAML::Flow << YAML::BeginSeq << n.ConstValue.x << n.ConstValue.y << n.ConstValue.z << n.ConstValue.w << YAML::EndSeq;
			if (!n.ParameterName.empty()) out << YAML::Key << "param" << YAML::Value << n.ParameterName;
			out << YAML::Key << "slot" << YAML::Value << n.TextureBindingSlot;
			out << YAML::EndMap;
		}
		out << YAML::EndSeq;
		out << YAML::Key << "links" << YAML::Value << YAML::BeginSeq;
		for (const auto& l : Links)
		{
			out << YAML::BeginMap;
			out << YAML::Key << "from" << YAML::Value << l.FromNode;
			out << YAML::Key << "fromPort" << YAML::Value << l.FromPort;
			out << YAML::Key << "to" << YAML::Value << l.ToNode;
			out << YAML::Key << "toPort" << YAML::Value << l.ToPort;
			out << YAML::EndMap;
		}
		out << YAML::EndSeq;
		out << YAML::EndMap;
		return out.c_str();
	}

	bool ShaderGraphAsset::DeserializeFromYaml(const std::string& yaml, std::string* outError)
	{
		try
		{
			YAML::Node root = YAML::Load(yaml);
			if (!root.IsMap() || !root["nodes"])
			{
				if (outError) *outError = "Invalid ShaderGraph YAML.";
				return false;
			}
			ShaderGraphAsset g;
			if (root["schema"]) g.SchemaVersion = root["schema"].as<uint32_t>();
			if (root["name"]) g.Name = root["name"].as<std::string>();
			if (root["isPbr"]) g.IsPbr = root["isPbr"].as<bool>();
			for (const auto& nn : root["nodes"])
			{
				ShaderGraphNode n;
				n.Id = nn["id"].as<uint32_t>();
				n.Kind = KindFromString(nn["kind"].as<std::string>());
				if (nn["name"]) n.Name = nn["name"].as<std::string>();
				if (nn["pos"] && nn["pos"].size() == 2)
					n.EditorPos = { nn["pos"][0].as<float>(), nn["pos"][1].as<float>() };
				if (nn["const"] && nn["const"].size() == 4)
					n.ConstValue = { nn["const"][0].as<float>(), nn["const"][1].as<float>(), nn["const"][2].as<float>(), nn["const"][3].as<float>() };
				if (nn["param"]) n.ParameterName = nn["param"].as<std::string>();
				if (nn["slot"]) n.TextureBindingSlot = nn["slot"].as<uint32_t>();
				g.Nodes.push_back(std::move(n));
			}
			if (root["links"] && root["links"].IsSequence())
			{
				for (const auto& ln : root["links"])
				{
					g.Links.push_back({
						ln["from"].as<uint32_t>(),
						ln["fromPort"] ? ln["fromPort"].as<uint32_t>() : 0u,
						ln["to"].as<uint32_t>(),
						ln["toPort"] ? ln["toPort"].as<uint32_t>() : 0u
					});
				}
			}
			*this = std::move(g);
			return true;
		}
		catch (const std::exception& ex)
		{
			if (outError) *outError = ex.what();
			return false;
		}
	}

	ShaderGraphCompileResult ShaderGraphCompiler::Compile(const ShaderGraphAsset& graph)
	{
		ShaderGraphCompileResult res;
		std::unordered_map<uint32_t, const ShaderGraphNode*> nodeById;
		const ShaderGraphNode* masterNode = nullptr;
		uint32_t samplerCount = 0;

		for (const auto& n : graph.Nodes)
		{
			if (n.Id == 0 || !nodeById.emplace(n.Id, &n).second)
			{
				res.ErrorNodeId = n.Id;
				res.Error = "Duplicate or zero node ID in ShaderGraph.";
				return res;
			}
			if (n.Kind == ShaderNodeKind::PbrMasterOutput || n.Kind == ShaderNodeKind::UnlitMasterOutput)
				masterNode = &n;
			if (n.Kind == ShaderNodeKind::TextureSample)
			{
				samplerCount++;
				if (samplerCount > MaxSamplerLimit)
				{
					res.ErrorNodeId = n.Id;
					res.Error = "Exceeded maximum texture sampler budget (" + std::to_string(MaxSamplerLimit) + ").";
					return res;
				}
				res.Reflection.push_back({
					n.ParameterName.empty() ? ("u_Tex" + std::to_string(n.Id)) : n.ParameterName,
					ShaderValueType::Texture2D,
					n.TextureBindingSlot
				});
			}
		}

		if (!masterNode)
		{
			res.Error = "ShaderGraph is missing a PBR or Unlit master output node.";
			return res;
		}

		// Build adjacency & check cycles via topological sort.
		std::unordered_map<uint32_t, std::vector<uint32_t>> adj;
		std::unordered_map<uint32_t, uint32_t> indeg;
		std::unordered_map<uint64_t, uint32_t> inputPortSource; // (toNode<<16 | toPort) -> fromNode
		for (const auto& n : graph.Nodes) indeg[n.Id] = 0;

		for (const auto& l : graph.Links)
		{
			if (!nodeById.count(l.FromNode) || !nodeById.count(l.ToNode))
			{
				res.ErrorNodeId = l.ToNode;
				res.Error = "ShaderGraph link references missing node.";
				return res;
			}
			if (l.FromNode == l.ToNode)
			{
				res.ErrorNodeId = l.ToNode;
				res.Error = "ShaderGraph contains self-cycle on node " + std::to_string(l.ToNode) + ".";
				return res;
			}
            const auto from=nodeById.at(l.FromNode)->Kind;
            if (l.FromPort!=0 || from==ShaderNodeKind::PbrMasterOutput || from==ShaderNodeKind::UnlitMasterOutput
                || !ShaderInputName(nodeById.at(l.ToNode)->Kind,l.ToPort))
            {
                res.ErrorNodeId=l.ToNode;
                res.Error="Invalid source or target port.";
                return res;
            }
            if (inputPortSource.contains((static_cast<uint64_t>(l.ToNode)<<16)|l.ToPort))
            {
                res.ErrorNodeId=l.ToNode;
                res.Error="Multiple links to one input.";
                return res;
            }
            adj[l.FromNode].push_back(l.ToNode);
			indeg[l.ToNode]++;
			inputPortSource[(static_cast<uint64_t>(l.ToNode) << 16) | l.ToPort] = l.FromNode;
		}

		std::queue<uint32_t> ready;
		for (const auto& [id, deg] : indeg)
			if (deg == 0) ready.push(id);

		std::vector<uint32_t> order;
		while (!ready.empty())
		{
			const uint32_t u = ready.front();
			ready.pop();
			order.push_back(u);
			for (uint32_t v : adj[u])
				if (--indeg[v] == 0) ready.push(v);
		}
		if (order.size() != graph.Nodes.size())
		{
			for (const auto& [id, deg] : indeg)
				if (deg > 0) { res.ErrorNodeId = id; break; }
			res.Error = "ShaderGraph contains a dependency cycle.";
			return res;
		}

		// Generate shared IR expressions -> dual-backend GLSL 450 (OpenGL & Vulkan).
		auto varOf = [](uint32_t id) { return "n_" + std::to_string(id); };
		auto inputOr = [&](uint32_t nodeId, uint32_t port, const std::string& fallback) -> std::string {
			auto it = inputPortSource.find((static_cast<uint64_t>(nodeId) << 16) | port);
			return it != inputPortSource.end() ? varOf(it->second) : fallback;
		};

		std::ostringstream samplerDecls;
		for (const auto& b : res.Reflection)
			if (b.Type == ShaderValueType::Texture2D)
				samplerDecls << "layout(binding = " << (2u + b.Binding) << ") uniform sampler2D " << b.Name << ";\n";

		// Extract constant default PBR parameters for material asset serialization
		auto resolveConstNode = [&](uint32_t nodeId, uint32_t port, glm::vec4 fallback) -> glm::vec4 {
			auto it = inputPortSource.find((static_cast<uint64_t>(nodeId) << 16) | port);
			if (it == inputPortSource.end()) return fallback;
			auto nit = nodeById.find(it->second);
			if (nit == nodeById.end()) return fallback;
			const auto* src = nit->second;
			if (src->Kind == ShaderNodeKind::ConstantColor || src->Kind == ShaderNodeKind::ConstantFloat)
				return src->ConstValue;
			if (src->Kind == ShaderNodeKind::Multiply || src->Kind == ShaderNodeKind::Add) {
				auto itA = inputPortSource.find((static_cast<uint64_t>(src->Id) << 16) | 0u);
				auto itB = inputPortSource.find((static_cast<uint64_t>(src->Id) << 16) | 1u);
				if (itB != inputPortSource.end() && nodeById.count(itB->second) && nodeById[itB->second]->Kind == ShaderNodeKind::ConstantColor)
					return nodeById[itB->second]->ConstValue;
				if (itA != inputPortSource.end() && nodeById.count(itA->second) && nodeById[itA->second]->Kind == ShaderNodeKind::ConstantColor)
					return nodeById[itA->second]->ConstValue;
			}
			return fallback;
		};
		if (masterNode->Kind == ShaderNodeKind::PbrMasterOutput)
		{
			res.DefaultBaseColor = resolveConstNode(masterNode->Id, 0, glm::vec4(1.0f));
			res.DefaultRoughness = std::clamp(resolveConstNode(masterNode->Id, 1, glm::vec4(0.5f)).x, 0.04f, 1.0f);
			res.DefaultMetallic = std::clamp(resolveConstNode(masterNode->Id, 2, glm::vec4(0.0f)).x, 0.0f, 1.0f);
			res.DefaultEmission = glm::vec3(resolveConstNode(masterNode->Id, 3, glm::vec4(0.0f)));
		}
		else
		{
			res.DefaultBaseColor = resolveConstNode(masterNode->Id, 0, glm::vec4(1.0f));
		}

		std::ostringstream body;
		body.imbue(std::locale::classic());
		for (uint32_t nid : order)
		{
			const auto* n = nodeById[nid];
			const std::string v = varOf(nid);
			switch (n->Kind)
			{
				case ShaderNodeKind::ConstantFloat:
					body << "    vec4 " << v << " = vec4(" << n->ConstValue.x << ");\n";
					break;
				case ShaderNodeKind::ConstantColor:
					body << "    vec4 " << v << " = vec4(" << n->ConstValue.x << ", " << n->ConstValue.y
						 << ", " << n->ConstValue.z << ", " << n->ConstValue.w << ");\n";
					break;
				case ShaderNodeKind::UV:
					body << "    vec4 " << v << " = vec4(v_UV, 0.0, 1.0);\n";
					break;
				case ShaderNodeKind::TextureSample:
				{
					const std::string texName = n->ParameterName.empty() ? ("u_Tex" + std::to_string(n->Id)) : n->ParameterName;
					const std::string uvExpr = inputOr(nid, 0, "vec4(v_UV, 0.0, 1.0)") + ".xy";
					body << "    vec4 " << v << " = texture(" << texName << ", " << uvExpr << ");\n";
					break;
				}
				case ShaderNodeKind::Add:
					body << "    vec4 " << v << " = " << inputOr(nid, 0, "vec4(0.0)") << " + " << inputOr(nid, 1, "vec4(0.0)") << ";\n";
					break;
				case ShaderNodeKind::Multiply:
					body << "    vec4 " << v << " = " << inputOr(nid, 0, "vec4(1.0)") << " * " << inputOr(nid, 1, "vec4(1.0)") << ";\n";
					break;
				case ShaderNodeKind::Subtract:
					body << "    vec4 " << v << " = " << inputOr(nid, 0, "vec4(0.0)") << " - " << inputOr(nid, 1, "vec4(0.0)") << ";\n";
					break;
				case ShaderNodeKind::Minimum:
					body << "    vec4 " << v << " = min(" << inputOr(nid, 0, "vec4(0.0)") << ", " << inputOr(nid, 1, "vec4(0.0)") << ");\n";
					break;
				case ShaderNodeKind::Maximum:
					body << "    vec4 " << v << " = max(" << inputOr(nid, 0, "vec4(0.0)") << ", " << inputOr(nid, 1, "vec4(0.0)") << ");\n";
					break;
				case ShaderNodeKind::OneMinus:
					body << "    vec4 " << v << " = vec4(1.0) - " << inputOr(nid, 0, "vec4(0.0)") << ";\n";
					break;
				case ShaderNodeKind::Saturate:
					body << "    vec4 " << v << " = clamp(" << inputOr(nid, 0, "vec4(0.0)") << ", 0.0, 1.0);\n";
					break;
				case ShaderNodeKind::Absolute:
					body << "    vec4 " << v << " = abs(" << inputOr(nid, 0, "vec4(0.0)") << ");\n";
					break;
				case ShaderNodeKind::Dot3:
					body << "    vec4 " << v << " = vec4(dot(" << inputOr(nid, 0, "vec4(0.0)") << ".xyz, " << inputOr(nid, 1, "vec4(0.0)") << ".xyz));\n";
					break;
				case ShaderNodeKind::Sine:
					body << "    vec4 " << v << " = sin(" << inputOr(nid, 0, "vec4(0.0)") << ");\n";
					break;
				case ShaderNodeKind::Fraction:
					body << "    vec4 " << v << " = fract(" << inputOr(nid, 0, "vec4(0.0)") << ");\n";
					break;
				case ShaderNodeKind::Lerp:
					body << "    vec4 " << v << " = mix(" << inputOr(nid, 0, "vec4(0.0)") << ", "
						 << inputOr(nid, 1, "vec4(1.0)") << ", clamp(" << inputOr(nid, 2, "vec4(0.5)") << ".x, 0.0, 1.0));\n";
					break;
				case ShaderNodeKind::Normalize:
					body << "    vec4 " << v << " = vec4(normalize(" << inputOr(nid, 0, "vec4(v_Normal, 0.0)") << ".xyz), 1.0);\n";
					break;
				case ShaderNodeKind::NormalUnpack:
					body << "    vec4 " << v << " = vec4(normalize(" << inputOr(nid, 0, "vec4(0.5, 0.5, 1.0, 1.0)") << ".xyz * 2.0 - 1.0), 1.0);\n";
					break;
				case ShaderNodeKind::Fresnel:
					body << "    vec4 " << v << " = vec4(pow(1.0 - clamp(dot(normalize(v_Normal), normalize(v_ViewDir)), 0.0, 1.0), "
						 << std::max(0.5f, n->ConstValue.x) << "));\n";
					break;
				case ShaderNodeKind::PbrMasterOutput:
				{
					const std::string albedo = inputOr(nid, 0, "vec4(1.0)");
					const std::string rough = inputOr(nid, 1, "vec4(0.5)");
					const std::string metal = inputOr(nid, 2, "vec4(0.0)");
					const std::string emissive = inputOr(nid, 3, "vec4(0.0)");
					body << "    vec3 sg_Albedo = " << albedo << ".rgb * v_Color.rgb;\n"
						 << "    float sg_Roughness = clamp(" << rough << ".x, 0.04, 1.0);\n"
						 << "    float sg_Metallic = clamp(" << metal << ".x, 0.0, 1.0);\n"
						 << "    vec3 sg_Emissive = " << emissive << ".rgb;\n"
						 << "    vec3 sg_N = normalize(v_Normal);\n"
						 << "    vec3 sg_V = normalize(v_ViewDir);\n"
						 << "    vec3 sg_L = u_Counts.x > 0 ? normalize(-u_Lights[0].directionRange.xyz) : normalize(vec3(0.4, 0.8, 0.3));\n"
						 << "    vec3 sg_LCol = u_Counts.x > 0 ? (u_Lights[0].colorIntensity.rgb * u_Lights[0].colorIntensity.a) : vec3(1.5);\n"
						 << "    float sg_NdL = max(dot(sg_N, sg_L), 0.0);\n"
						 << "    vec3 sg_H = normalize(sg_V + sg_L);\n"
						 << "    float sg_Spec = pow(max(dot(sg_N, sg_H), 0.0), mix(128.0, 4.0, sg_Roughness)) * (0.2 + 0.8 * sg_Metallic);\n"
						 << "    vec3 sg_Amb = mix(u_Ground.rgb, u_Sky.rgb, sg_N.y * 0.5 + 0.5) * u_Ground.a;\n"
						 << "    vec3 sg_Lit = sg_Albedo * (sg_Amb + sg_LCol * sg_NdL * (1.0 - sg_Metallic * 0.6)) + sg_LCol * sg_Spec + sg_Emissive;\n"
						 << "    o_Color = vec4(sg_Lit, " << albedo << ".a * v_Color.a);\n"
						 << "    o_Entity = v_Entity;\n";
					break;
				}
				case ShaderNodeKind::UnlitMasterOutput:
					body << "    vec4 sg_Unlit = " << inputOr(nid, 0, "vec4(1.0)") << ";\n"
						 << "    o_Color = vec4(sg_Unlit.rgb * v_Color.rgb, sg_Unlit.a * v_Color.a);\n"
						 << "    o_Entity = v_Entity;\n";
					break;
			}
		}

		// Matches Renderer3D instanced vertex layout (a_Model @ loc 4..7, a_Color @ loc 8, a_Entity @ loc 11)
		const std::string vertCommon = R"(#version 450 core
layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec3 a_Normal;
layout(location = 2) in vec2 a_UV;
layout(location = 4) in mat4 a_Model;
layout(location = 8) in vec4 a_Color;
layout(location = 11) in ivec4 a_Entity;
layout(std140, binding = 0) uniform Camera { mat4 u_VP; mat4 u_InvVP; vec4 u_Eye; };
layout(location = 0) out vec2 v_UV;
layout(location = 1) out vec3 v_Normal;
layout(location = 2) out vec3 v_ViewDir;
layout(location = 3) out vec4 v_Color;
layout(location = 4) flat out int v_Entity;
void main() {
    vec4 worldPos = a_Model * vec4(a_Position, 1.0);
    v_UV = a_UV;
    v_Normal = normalize(mat3(a_Model) * a_Normal);
    v_ViewDir = normalize(u_Eye.xyz - worldPos.xyz);
    v_Color = a_Color;
    v_Entity = a_Entity.x;
    gl_Position = u_VP * worldPos;
}
)";
		const std::string fragCommon =
			"#version 450 core\n"
			"struct Light { vec4 positionType; vec4 directionRange; vec4 colorIntensity; vec4 cone; };\n"
			"layout(std140, binding = 2) uniform Lighting {\n"
			"    mat4 u_ShadowVP; vec4 u_Sky; vec4 u_Ground; vec4 u_Environment; vec4 u_Shadow;\n"
			"    ivec4 u_Counts; Light u_Lights[16]; mat4 u_Cascades[4], u_Spots[2]; vec4 u_Splits, u_ViewDepth; ivec4 u_SpotIndices;\n"
			"};\n"
			"layout(location = 0) in vec2 v_UV;\n"
			"layout(location = 1) in vec3 v_Normal;\n"
			"layout(location = 2) in vec3 v_ViewDir;\n"
			"layout(location = 3) in vec4 v_Color;\n"
			"layout(location = 4) flat in int v_Entity;\n"
			"layout(location = 0) out vec4 o_Color;\n"
			"layout(location = 1) out int o_Entity;\n"
			+ samplerDecls.str()
			+ "void main() {\n" + body.str() + "}\n";

		res.VertexGlslOpenGL = vertCommon;
		res.FragmentGlslOpenGL = fragCommon;
		res.VertexGlslVulkan = vertCommon;
		res.FragmentGlslVulkan = fragCommon;
		res.CombinedGlslSource = "#type vertex\n" + vertCommon + "\n#type fragment\n" + fragCommon;
		res.SamplerCount = samplerCount;
		res.Succeeded = true;
		return res;
	}

	Ref<PBRMaterial3D> ShaderGraphCompiler::BuildRuntimeMaterial(const ShaderGraphAsset& graph, std::string* outError)
	{
		const auto compiled = Compile(graph);
		if (!compiled.Succeeded)
		{
			if (outError) *outError = compiled.Error;
			return nullptr;
		}
		try
		{
			auto shader = Shader::Create("TomCat.ShaderGraph." + graph.Name,
				compiled.VertexGlslOpenGL, compiled.FragmentGlslOpenGL);
			if (!shader)
			{
				if (outError) *outError = "GPU Shader::Create returned null for ShaderGraph.";
				return nullptr;
			}
			auto mat = CreateRef<PBRMaterial3D>();
			mat->BaseColor = glm::vec4(1.0f); // Graph evaluates BaseTint directly; avoid double-multiplying
			mat->Roughness = compiled.DefaultRoughness;
			mat->Metallic = compiled.DefaultMetallic;
			mat->Emission = compiled.DefaultEmission;
			mat->CustomShader = shader;
			return mat;
		}
		catch (const std::exception& ex)
		{
			if (outError) *outError = ex.what();
			return nullptr;
		}
	}

	ShaderGraphExportResult ShaderGraphCompiler::ExportMaterialAssets(
		const ShaderGraphAsset& graph,
		const std::filesystem::path& outputDir,
		bool importIntoAssetManager)
	{
		ShaderGraphExportResult out;
		const auto compiled = Compile(graph);
		if (!compiled.Succeeded)
		{
			out.Error = compiled.Error;
			return out;
		}

		std::error_code ec;
		std::filesystem::create_directories(outputDir, ec);
		if (ec)
		{
			out.Error = "Failed to create output directory: " + ec.message();
			return out;
		}

		std::string safeName = graph.Name.empty() ? "ShaderGraphMaterial" : graph.Name;
		for (char& ch : safeName)
			if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-')) ch = '_';

		out.GraphPath = outputDir / (safeName + ".tcshadergraph");
		out.ShaderPath = outputDir / (safeName + ".glsl");
		out.MaterialPath = outputDir / (safeName + ".tcmat");

		auto writeText = [&](const std::filesystem::path& p, const std::string& content) -> bool {
			std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
			ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
			if (!ofs.good())
			{
				out.Error = "Failed to write file: " + p.string();
				return false;
			}
			return true;
		};

		if (!writeText(out.GraphPath, graph.SerializeToYaml())) return out;
		if (!writeText(out.ShaderPath, compiled.CombinedGlslSource)) return out;

		AssetHandle shaderHandle(BuiltinPBR3DShader);
		if (importIntoAssetManager)
		{
			const AssetHandle imported = AssetManager::Get().ImportAsset(out.ShaderPath);
			if (static_cast<uint64_t>(imported) != 0)
			{
				shaderHandle = imported;
				out.ShaderHandle = imported;
			}
		}

		YAML::Emitter matYaml;
		matYaml << YAML::BeginMap;
		matYaml << YAML::Key << "SchemaVersion" << YAML::Value << 1;
		if (static_cast<uint64_t>(out.ShaderHandle) != 0)
			matYaml << YAML::Key << "Shader" << YAML::Value << static_cast<uint64_t>(out.ShaderHandle);
		else
			matYaml << YAML::Key << "Shader" << YAML::Value << "BuiltinPBR3D";
		matYaml << YAML::Key << "Parameters" << YAML::Value << YAML::BeginMap;
		matYaml << YAML::Key << "BaseColor" << YAML::Value << YAML::BeginMap
			<< YAML::Key << "Type" << YAML::Value << "Float4"
			<< YAML::Key << "Value" << YAML::Value << YAML::Flow << YAML::BeginSeq
			<< compiled.DefaultBaseColor.r << compiled.DefaultBaseColor.g
			<< compiled.DefaultBaseColor.b << compiled.DefaultBaseColor.a << YAML::EndSeq
			<< YAML::EndMap;
		matYaml << YAML::Key << "Roughness" << YAML::Value << YAML::BeginMap
			<< YAML::Key << "Type" << YAML::Value << "Float"
			<< YAML::Key << "Value" << YAML::Value << compiled.DefaultRoughness
			<< YAML::EndMap;
		matYaml << YAML::Key << "Metallic" << YAML::Value << YAML::BeginMap
			<< YAML::Key << "Type" << YAML::Value << "Float"
			<< YAML::Key << "Value" << YAML::Value << compiled.DefaultMetallic
			<< YAML::EndMap;
		matYaml << YAML::EndMap;
		matYaml << YAML::EndMap;

		if (!writeText(out.MaterialPath, matYaml.c_str())) return out;
		if (importIntoAssetManager)
			out.MaterialHandle = AssetManager::Get().ImportAsset(out.MaterialPath);

		out.Succeeded = true;
		return out;
	}

} // namespace TomCat
