#include "tcpch.h"
#include "TomCat/Renderer/ShaderGraph.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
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
				samplerDecls << "layout(binding = " << b.Binding << ") uniform sampler2D " << b.Name << ";\n";

		std::ostringstream body;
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
					body << "    vec3 sg_Albedo = " << albedo << ".rgb;\n"
						 << "    float sg_Roughness = clamp(" << rough << ".x, 0.04, 1.0);\n"
						 << "    float sg_Metallic = clamp(" << metal << ".x, 0.0, 1.0);\n"
						 << "    vec3 sg_Emissive = " << emissive << ".rgb;\n"
						 << "    float ndl = max(dot(normalize(v_Normal), normalize(vec3(0.4, 0.8, 0.3))), 0.15);\n"
						 << "    o_Color = vec4(sg_Albedo * ndl * (1.0 - sg_Metallic * 0.5) + sg_Emissive, " << albedo << ".a);\n";
					break;
				}
				case ShaderNodeKind::UnlitMasterOutput:
					body << "    o_Color = " << inputOr(nid, 0, "vec4(1.0)") << ";\n";
					break;
			}
		}

		const std::string vertCommon = R"(#version 450 core
layout(location = 0) in vec3 a_Position;
layout(location = 1) in vec3 a_Normal;
layout(location = 2) in vec2 a_UV;
layout(std140, binding = 0) uniform Camera { mat4 u_VP; mat4 u_InvVP; vec4 u_Eye; };
layout(location = 0) out vec2 v_UV;
layout(location = 1) out vec3 v_Normal;
layout(location = 2) out vec3 v_ViewDir;
void main() {
    v_UV = a_UV;
    v_Normal = a_Normal;
    v_ViewDir = normalize(u_Eye.xyz - a_Position);
    gl_Position = u_VP * vec4(a_Position, 1.0);
}
)";
		const std::string fragCommon =
			"#version 450 core\n"
			"layout(location = 0) in vec2 v_UV;\n"
			"layout(location = 1) in vec3 v_Normal;\n"
			"layout(location = 2) in vec3 v_ViewDir;\n"
			"layout(location = 0) out vec4 o_Color;\n"
			+ samplerDecls.str()
			+ "void main() {\n" + body.str() + "}\n";

		res.VertexGlslOpenGL = vertCommon;
		res.FragmentGlslOpenGL = fragCommon;
		res.VertexGlslVulkan = vertCommon;
		res.FragmentGlslVulkan = fragCommon;
		res.SamplerCount = samplerCount;
		res.Succeeded = true;
		return res;
	}

} // namespace TomCat
