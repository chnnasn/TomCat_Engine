#include "tcpch.h"
#include "SoundGraphAsset.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <queue>
#include <unordered_set>

namespace TomCat {

	namespace {

		uint64_t SplitMix64(uint64_t x) noexcept
		{
			x += 0x9e3779b97f4a7c15ULL;
			x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
			x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
			return x ^ (x >> 31);
		}

		double DeterministicUnitDouble(uint64_t seed, uint64_t salt) noexcept
		{
			const uint64_t v = SplitMix64(seed ^ SplitMix64(salt));
			return static_cast<double>(v >> 11) * (1.0 / 9007199254740992.0);
		}

	}

	const char* SoundGraphNodeKindToString(SoundGraphNodeKind kind) noexcept
	{
		switch (kind)
		{
		case SoundGraphNodeKind::EventEntry: return "EventEntry";
		case SoundGraphNodeKind::Parameter: return "Parameter";
		case SoundGraphNodeKind::Switch: return "Switch";
		case SoundGraphNodeKind::Random: return "Random";
		case SoundGraphNodeKind::Clip: return "Clip";
		case SoundGraphNodeKind::Gain: return "Gain";
		case SoundGraphNodeKind::Output: return "Output";
		}
		return "EventEntry";
	}

	bool SoundGraphNodeKindFromString(std::string_view text, SoundGraphNodeKind& out) noexcept
	{
		if (text == "EventEntry") { out = SoundGraphNodeKind::EventEntry; return true; }
		if (text == "Parameter") { out = SoundGraphNodeKind::Parameter; return true; }
		if (text == "Switch") { out = SoundGraphNodeKind::Switch; return true; }
		if (text == "Random") { out = SoundGraphNodeKind::Random; return true; }
		if (text == "Clip") { out = SoundGraphNodeKind::Clip; return true; }
		if (text == "Gain") { out = SoundGraphNodeKind::Gain; return true; }
		if (text == "Output") { out = SoundGraphNodeKind::Output; return true; }
		return false;
	}

	const char* SoundGraphWireKindToString(SoundGraphWireKind kind) noexcept
	{
		switch (kind)
		{
		case SoundGraphWireKind::Trigger: return "Trigger";
		case SoundGraphWireKind::Number: return "Number";
		case SoundGraphWireKind::ClipRef: return "ClipRef";
		}
		return "Trigger";
	}

	bool SoundGraphWireKindFromString(std::string_view text, SoundGraphWireKind& out) noexcept
	{
		if (text == "Trigger") { out = SoundGraphWireKind::Trigger; return true; }
		if (text == "Number") { out = SoundGraphWireKind::Number; return true; }
		if (text == "ClipRef") { out = SoundGraphWireKind::ClipRef; return true; }
		return false;
	}

	uint64_t SoundGraphAsset::AllocateNextNodeId() const noexcept
	{
		uint64_t next = 1;
		for (const auto& n : Nodes)
			next = std::max(next, n.Id + 1);
		return next;
	}

	uint64_t SoundGraphAsset::AllocateNextEdgeId() const noexcept
	{
		uint64_t next = 1;
		for (const auto& e : Edges)
			next = std::max(next, e.Id + 1);
		return next;
	}

	bool SoundGraphAsset::Validate(std::string& error, const AudioBusGraph* busGraph) const
	{
		SoundGraphProgram program;
		return program.Compile(*this, error, busGraph);
	}

	bool SoundGraphAsset::Encode(std::string& text, std::string& error) const
	{
		if (!Validate(error))
			return false;
		YAML::Node root;
		YAML::Node doc = root["TomCatSoundGraph"];
		doc["Version"] = Version;
		doc["EventName"] = EventName;
		doc["DefaultSeed"] = DefaultSeed;
		doc["MaxPolyphony"] = MaxPolyphony;

		YAML::Node paramsNode(YAML::NodeType::Sequence);
		for (const auto& p : Parameters)
		{
			YAML::Node pn;
			pn["Name"] = p.Name;
			pn["Kind"] = p.Kind == SoundGraphParamKind::Float ? "Float" : "String";
			if (p.Kind == SoundGraphParamKind::Float) pn["DefaultFloat"] = p.DefaultFloat;
			else pn["DefaultString"] = p.DefaultString;
			paramsNode.push_back(pn);
		}
		doc["Parameters"] = paramsNode;

		YAML::Node nodesNode(YAML::NodeType::Sequence);
		for (const auto& n : Nodes)
		{
			YAML::Node nn;
			nn["Id"] = n.Id;
			nn["Kind"] = SoundGraphNodeKindToString(n.Kind);
			nn["Name"] = n.Name;
			nn["Pos"] = std::vector<float>{ n.PosX, n.PosY };
			if (!n.ParameterName.empty()) nn["ParameterName"] = n.ParameterName;
			if (!n.SwitchCases.empty()) nn["SwitchCases"] = n.SwitchCases;
			if (!n.RandomWeights.empty()) nn["RandomWeights"] = n.RandomWeights;
			if (static_cast<uint64_t>(n.ClipHandle) != 0) nn["ClipHandle"] = static_cast<uint64_t>(n.ClipHandle);
			if (n.Kind == SoundGraphNodeKind::Gain)
			{
				nn["Gain"] = n.Gain;
				nn["Pitch"] = n.Pitch;
				nn["MinGain"] = n.MinGain;
				nn["MaxGain"] = n.MaxGain;
				nn["SpeedMin"] = n.SpeedMin;
				nn["SpeedMax"] = n.SpeedMax;
				nn["MapParameterToGain"] = n.MapParameterToGain;
			}
			if (n.Kind == SoundGraphNodeKind::Output)
			{
				nn["BusId"] = n.BusId;
				nn["BusName"] = n.BusName;
				nn["MixerGroup"] = n.MixerGroup;
			}
			nodesNode.push_back(nn);
		}
		doc["Nodes"] = nodesNode;

		YAML::Node edgesNode(YAML::NodeType::Sequence);
		for (const auto& e : Edges)
		{
			YAML::Node en;
			en["Id"] = e.Id;
			en["FromNode"] = e.FromNode;
			en["FromPort"] = e.FromPort;
			en["ToNode"] = e.ToNode;
			en["ToPort"] = e.ToPort;
			en["Kind"] = SoundGraphWireKindToString(e.Kind);
			edgesNode.push_back(en);
		}
		doc["Edges"] = edgesNode;

		YAML::Emitter out;
		out << root;
		text = out.c_str();
		return true;
	}

	bool SoundGraphAsset::Decode(std::string_view text, SoundGraphAsset& out, std::string& error)
	{
		error.clear();
		try
		{
			const YAML::Node root = YAML::Load(std::string(text));
			if (!root || !root.IsMap() || !root["TomCatSoundGraph"] || !root["TomCatSoundGraph"].IsMap())
			{
				error = "Missing TomCatSoundGraph root node.";
				return false;
			}
			const YAML::Node doc = root["TomCatSoundGraph"];
			SoundGraphAsset parsed;
			parsed.Version = doc["Version"] ? doc["Version"].as<uint32_t>() : 0u;
			if (doc["EventName"]) parsed.EventName = doc["EventName"].as<std::string>();
			if (doc["DefaultSeed"]) parsed.DefaultSeed = doc["DefaultSeed"].as<uint64_t>();
			if (doc["MaxPolyphony"]) parsed.MaxPolyphony = doc["MaxPolyphony"].as<uint32_t>();

			if (const auto paramsNode = doc["Parameters"]; paramsNode && paramsNode.IsSequence())
			{
				for (const auto& pn : paramsNode)
				{
					if (!pn.IsMap()) continue;
					SoundGraphParameterDef p;
					if (pn["Name"]) p.Name = pn["Name"].as<std::string>();
					if (pn["Kind"] && pn["Kind"].as<std::string>() == "Float")
						p.Kind = SoundGraphParamKind::Float;
					else
						p.Kind = SoundGraphParamKind::String;
					if (pn["DefaultString"]) p.DefaultString = pn["DefaultString"].as<std::string>();
					if (pn["DefaultFloat"]) p.DefaultFloat = pn["DefaultFloat"].as<float>();
					parsed.Parameters.push_back(std::move(p));
				}
			}

			const auto nodesNode = doc["Nodes"];
			if (!nodesNode || !nodesNode.IsSequence())
			{
				error = "TomCatSoundGraph.Nodes must be a sequence.";
				return false;
			}
			for (const auto& nn : nodesNode)
			{
				if (!nn.IsMap())
				{
					error = "Node entry is not a map.";
					return false;
				}
				SoundGraphNode n;
				n.Id = nn["Id"] ? nn["Id"].as<uint64_t>() : 0ULL;
				if (!nn["Kind"] || !SoundGraphNodeKindFromString(nn["Kind"].as<std::string>(), n.Kind))
				{
					error = "Unknown or missing SoundGraph node Kind.";
					return false;
				}
				if (nn["Name"]) n.Name = nn["Name"].as<std::string>();
				if (nn["Pos"] && nn["Pos"].IsSequence() && nn["Pos"].size() == 2)
				{
					n.PosX = nn["Pos"][0].as<float>();
					n.PosY = nn["Pos"][1].as<float>();
				}
				if (nn["ParameterName"]) n.ParameterName = nn["ParameterName"].as<std::string>();
				if (nn["SwitchCases"] && nn["SwitchCases"].IsSequence())
					n.SwitchCases = nn["SwitchCases"].as<std::vector<std::string>>();
				if (nn["RandomWeights"] && nn["RandomWeights"].IsSequence())
					n.RandomWeights = nn["RandomWeights"].as<std::vector<float>>();
				if (nn["ClipHandle"]) n.ClipHandle = AssetHandle(nn["ClipHandle"].as<uint64_t>());
				if (nn["Gain"]) n.Gain = nn["Gain"].as<float>();
				if (nn["Pitch"]) n.Pitch = nn["Pitch"].as<float>();
				if (nn["MinGain"]) n.MinGain = nn["MinGain"].as<float>();
				if (nn["MaxGain"]) n.MaxGain = nn["MaxGain"].as<float>();
				if (nn["SpeedMin"]) n.SpeedMin = nn["SpeedMin"].as<float>();
				if (nn["SpeedMax"]) n.SpeedMax = nn["SpeedMax"].as<float>();
				if (nn["MapParameterToGain"]) n.MapParameterToGain = nn["MapParameterToGain"].as<bool>();
				if (nn["BusId"]) n.BusId = nn["BusId"].as<uint32_t>();
				if (nn["BusName"]) n.BusName = nn["BusName"].as<std::string>();
				if (nn["MixerGroup"]) n.MixerGroup = nn["MixerGroup"].as<int32_t>();
				parsed.Nodes.push_back(std::move(n));
			}

			if (const auto edgesNode = doc["Edges"]; edgesNode && edgesNode.IsSequence())
			{
				for (const auto& en : edgesNode)
				{
					if (!en.IsMap()) continue;
					SoundGraphEdge e;
					e.Id = en["Id"] ? en["Id"].as<uint64_t>() : 0ULL;
					e.FromNode = en["FromNode"] ? en["FromNode"].as<uint64_t>() : 0ULL;
					if (en["FromPort"]) e.FromPort = en["FromPort"].as<std::string>();
					e.ToNode = en["ToNode"] ? en["ToNode"].as<uint64_t>() : 0ULL;
					if (en["ToPort"]) e.ToPort = en["ToPort"].as<std::string>();
					if (!en["Kind"] || !SoundGraphWireKindFromString(en["Kind"].as<std::string>(), e.Kind))
					{
						error = "Unknown or missing SoundGraph edge Kind.";
						return false;
					}
					parsed.Edges.push_back(std::move(e));
				}
			}

			if (!parsed.Validate(error))
				return false;
			out = std::move(parsed);
			return true;
		}
		catch (const std::exception& ex)
		{
			error = ex.what();
			return false;
		}
	}

	bool SoundGraphAsset::VisitAssetReferences(const AuthoringAssetReferenceVisitor& visit) const
	{
		for (size_t i = 0; i < Nodes.size(); ++i)
		{
			const auto& n = Nodes[i];
			if (n.Kind == SoundGraphNodeKind::Clip && static_cast<uint64_t>(n.ClipHandle) != 0)
			{
				AuthoringAssetReference ref;
				ref.Handle = n.ClipHandle;
				ref.ExpectedType = AssetType::Audio;
				ref.PropertyPath = "TomCatSoundGraph.Nodes[" + std::to_string(i) + "].ClipHandle";
				if (!visit(ref))
					return false;
			}
		}
		return true;
	}

	SoundGraphAsset SoundGraphAsset::CreateFootstepTemplate(
		AssetHandle stoneClipA, AssetHandle stoneClipB,
		AssetHandle woodClipA, AssetHandle woodClipB)
	{
		SoundGraphAsset g;
		g.EventName = "Footstep";
		g.DefaultSeed = 1337;
		g.MaxPolyphony = 8;
		g.Parameters = {
			{ "surface", SoundGraphParamKind::String, "stone", 0.0f },
			{ "speed", SoundGraphParamKind::Float, "", 3.0f }
		};

		SoundGraphNode entry{ 1, SoundGraphNodeKind::EventEntry, "OnFootstep", 40.0f, 160.0f };
		SoundGraphNode sw{ 2, SoundGraphNodeKind::Switch, "SurfaceSwitch", 220.0f, 160.0f };
		sw.ParameterName = "surface";
		sw.SwitchCases = { "stone", "wood" };

		SoundGraphNode randStone{ 3, SoundGraphNodeKind::Random, "RandomStone", 420.0f, 80.0f };
		randStone.RandomWeights = { 1.0f, 1.0f };
		SoundGraphNode randWood{ 4, SoundGraphNodeKind::Random, "RandomWood", 420.0f, 240.0f };
		randWood.RandomWeights = { 1.0f, 1.0f };

		SoundGraphNode clipS1{ 5, SoundGraphNodeKind::Clip, "Stone_01", 620.0f, 40.0f };
		clipS1.ClipHandle = stoneClipA;
		SoundGraphNode clipS2{ 6, SoundGraphNodeKind::Clip, "Stone_02", 620.0f, 120.0f };
		clipS2.ClipHandle = stoneClipB;
		SoundGraphNode clipW1{ 7, SoundGraphNodeKind::Clip, "Wood_01", 620.0f, 200.0f };
		clipW1.ClipHandle = woodClipA;
		SoundGraphNode clipW2{ 8, SoundGraphNodeKind::Clip, "Wood_02", 620.0f, 280.0f };
		clipW2.ClipHandle = woodClipB;

		SoundGraphNode gain{ 9, SoundGraphNodeKind::Gain, "SpeedGain", 830.0f, 160.0f };
		gain.ParameterName = "speed";
		gain.MapParameterToGain = true;
		gain.MinGain = 0.35f;
		gain.MaxGain = 1.0f;
		gain.SpeedMin = 0.5f;
		gain.SpeedMax = 5.0f;
		gain.Gain = 1.0f;
		gain.Pitch = 1.0f;

		SoundGraphNode output{ 10, SoundGraphNodeKind::Output, "SFX Output", 1030.0f, 160.0f };
		output.BusId = 2;
		output.BusName = "SFX";
		output.MixerGroup = static_cast<int32_t>(AudioMixerGroup::SFX);

		g.Nodes = { entry, sw, randStone, randWood, clipS1, clipS2, clipW1, clipW2, gain, output };
		g.Edges = {
			{ 1, 1, "Out", 2, "In", SoundGraphWireKind::Trigger },
			{ 2, 2, "stone", 3, "In", SoundGraphWireKind::Trigger },
			{ 3, 2, "wood", 4, "In", SoundGraphWireKind::Trigger },
			{ 4, 3, "0", 5, "In", SoundGraphWireKind::Trigger },
			{ 5, 3, "1", 6, "In", SoundGraphWireKind::Trigger },
			{ 6, 4, "0", 7, "In", SoundGraphWireKind::Trigger },
			{ 7, 4, "1", 8, "In", SoundGraphWireKind::Trigger },
			{ 8, 5, "Clip", 9, "Clip", SoundGraphWireKind::ClipRef },
			{ 9, 6, "Clip", 9, "Clip", SoundGraphWireKind::ClipRef },
			{ 10, 7, "Clip", 9, "Clip", SoundGraphWireKind::ClipRef },
			{ 11, 8, "Clip", 9, "Clip", SoundGraphWireKind::ClipRef },
			{ 12, 9, "Out", 10, "In", SoundGraphWireKind::ClipRef }
		};
		return g;
	}

	bool SoundGraphProgram::Compile(const SoundGraphAsset& asset, std::string& error, const AudioBusGraph* busGraph)
	{
		error.clear();
		m_Compiled = false;
		m_NodeIndexById.clear();
		m_OutEdges.clear();

		if (asset.Version != SoundGraphAsset::CurrentVersion)
		{
			error = "Unsupported .tcsound version: " + std::to_string(asset.Version);
			return false;
		}
		if (asset.MaxPolyphony == 0)
		{
			error = "MaxPolyphony must be at least 1.";
			return false;
		}
		if (asset.Nodes.empty())
		{
			error = "SoundGraph has no nodes.";
			return false;
		}

		AudioBusGraph defaultBusGraph;
		const AudioBusGraph& buses = busGraph ? *busGraph : defaultBusGraph;

		size_t entryCount = 0;
		size_t entryIdx = 0;
		for (size_t i = 0; i < asset.Nodes.size(); ++i)
		{
			const auto& n = asset.Nodes[i];
			if (n.Id == 0)
			{
				error = "SoundGraph node has invalid Id 0.";
				return false;
			}
			if (!m_NodeIndexById.emplace(n.Id, i).second)
			{
				error = "Duplicate SoundGraph node Id " + std::to_string(n.Id) + ".";
				return false;
			}
			if (n.Kind == SoundGraphNodeKind::EventEntry)
			{
				++entryCount;
				entryIdx = i;
			}
			if (n.Kind == SoundGraphNodeKind::Gain)
			{
				if (!std::isfinite(n.Gain) || n.Gain < 0.0f || !std::isfinite(n.Pitch) || n.Pitch <= 0.0f)
				{
					error = "Gain node '" + n.Name + "' has invalid Gain or Pitch.";
					return false;
				}
			}
			if (n.Kind == SoundGraphNodeKind::Output)
			{
				if (!buses.Contains(n.BusId))
				{
					error = "Output node '" + n.Name + "' references unknown AudioBus ID " + std::to_string(n.BusId) + ".";
					return false;
				}
				if (n.MixerGroup < 0 || n.MixerGroup > 2)
				{
					error = "Output node '" + n.Name + "' has invalid MixerGroup.";
					return false;
				}
			}
		}

		if (entryCount != 1)
		{
			error = "SoundGraph must contain exactly one EventEntry node (found " + std::to_string(entryCount) + ").";
			return false;
		}

		m_OutEdges.resize(asset.Nodes.size());
		std::unordered_set<uint64_t> edgeIds;
		for (size_t ei = 0; ei < asset.Edges.size(); ++ei)
		{
			const auto& e = asset.Edges[ei];
			if (e.Id == 0 || !edgeIds.insert(e.Id).second)
			{
				error = "Duplicate or zero edge Id in SoundGraph.";
				return false;
			}
			auto fromIt = m_NodeIndexById.find(e.FromNode);
			auto toIt = m_NodeIndexById.find(e.ToNode);
			if (fromIt == m_NodeIndexById.end() || toIt == m_NodeIndexById.end())
			{
				error = "Edge " + std::to_string(e.Id) + " connects missing node(s).";
				return false;
			}
			const auto fromKind = asset.Nodes[fromIt->second].Kind;
			const auto toKind = asset.Nodes[toIt->second].Kind;
			// Type-check wires: Parameter emits Number; Clip/Gain emit ClipRef; Entry/Switch/Random emit Trigger.
			if (fromKind == SoundGraphNodeKind::Parameter && e.Kind != SoundGraphWireKind::Number)
			{
				error = "Parameter node outputs must use Number wires.";
				return false;
			}
			if ((fromKind == SoundGraphNodeKind::Clip || fromKind == SoundGraphNodeKind::Gain) && e.Kind != SoundGraphWireKind::ClipRef)
			{
				error = "Clip and Gain node outputs must use ClipRef wires.";
				return false;
			}
			if ((fromKind == SoundGraphNodeKind::EventEntry || fromKind == SoundGraphNodeKind::Switch || fromKind == SoundGraphNodeKind::Random)
				&& e.Kind != SoundGraphWireKind::Trigger)
			{
				error = "EventEntry, Switch, and Random outputs must use Trigger wires.";
				return false;
			}
			if (toKind == SoundGraphNodeKind::Output && e.Kind != SoundGraphWireKind::ClipRef)
			{
				error = "Output node input requires a ClipRef wire.";
				return false;
			}
			m_OutEdges[fromIt->second].push_back(ei);
		}

		// Cycle detection via 3-color DFS across all nodes.
		std::vector<uint8_t> color(asset.Nodes.size(), 0); // 0=unvisited, 1=visiting, 2=done
		auto hasCycle = [&](auto&& self, size_t u) -> bool {
			color[u] = 1;
			for (size_t ei : m_OutEdges[u])
			{
				const size_t v = m_NodeIndexById.at(asset.Edges[ei].ToNode);
				if (color[v] == 1)
					return true;
				if (color[v] == 0 && self(self, v))
					return true;
			}
			color[u] = 2;
			return false;
		};
		for (size_t i = 0; i < asset.Nodes.size(); ++i)
		{
			if (color[i] == 0 && hasCycle(hasCycle, i))
			{
				error = "SoundGraph contains a cycle; graphs must be acyclic (DAG).";
				return false;
			}
		}

		// Reachability from EventEntry: must reach at least one Output, and all reachable Clip nodes must have valid ClipHandle.
		std::vector<bool> reachable(asset.Nodes.size(), false);
		std::queue<size_t> q;
		reachable[entryIdx] = true;
		q.push(entryIdx);
		bool reachedOutput = false;
		while (!q.empty())
		{
			const size_t u = q.front();
			q.pop();
			const auto& node = asset.Nodes[u];
			if (node.Kind == SoundGraphNodeKind::Output)
				reachedOutput = true;
			if (node.Kind == SoundGraphNodeKind::Clip && static_cast<uint64_t>(node.ClipHandle) == 0)
			{
				error = "Reachable Clip node '" + node.Name + "' (Id " + std::to_string(node.Id) + ") is missing its required Audio ClipHandle.";
				return false;
			}
			for (size_t ei : m_OutEdges[u])
			{
				const size_t v = m_NodeIndexById.at(asset.Edges[ei].ToNode);
				if (!reachable[v])
				{
					reachable[v] = true;
					q.push(v);
				}
			}
		}

		if (!reachedOutput)
		{
			error = "SoundGraph must have at least one Output node reachable from EventEntry.";
			return false;
		}

		m_Asset = asset;
		m_EntryIndex = entryIdx;
		m_Compiled = true;
		return true;
	}

	SoundGraphPlayCommand SoundGraphProgram::Evaluate(const SoundGraphEvalContext& ctx, SoundGraphTrace* outTrace) const
	{
		SoundGraphPlayCommand cmd;
		cmd.Spatial = ctx.Spatial;
		cmd.WorldPosition = ctx.WorldPosition;
		if (outTrace)
			*outTrace = SoundGraphTrace{};

		if (!m_Compiled)
		{
			cmd.RejectReason = "SoundGraphProgram is not compiled.";
			if (outTrace) outTrace->RejectReason = cmd.RejectReason;
			return cmd;
		}

		auto lookupString = [&](const std::string& paramName) -> std::string {
			if (auto it = ctx.StringParams.find(paramName); it != ctx.StringParams.end())
				return it->second;
			for (const auto& def : m_Asset.Parameters)
				if (def.Name == paramName)
					return def.DefaultString;
			return {};
		};
		auto lookupFloat = [&](const std::string& paramName) -> float {
			if (auto it = ctx.FloatParams.find(paramName); it != ctx.FloatParams.end())
				return it->second;
			for (const auto& def : m_Asset.Parameters)
				if (def.Name == paramName)
					return def.DefaultFloat;
			return 0.0f;
		};

		const uint64_t effectiveSeed = (ctx.Seed != 0 ? ctx.Seed : m_Asset.DefaultSeed)
			^ (ctx.Sequence * 0x9e3779b97f4a7c15ULL);
		size_t cur = m_EntryIndex;
		float volume = 1.0f;
		float pitch = 1.0f;
		AssetHandle clip(0);

		for (size_t hops = 0; hops <= m_Asset.Nodes.size(); ++hops)
		{
			const auto& node = m_Asset.Nodes[cur];
			if (outTrace)
				outTrace->VisitedNodeIds.push_back(node.Id);

			const auto& edges = m_OutEdges[cur];
			if (node.Kind == SoundGraphNodeKind::EventEntry)
			{
				if (edges.empty())
				{
					cmd.RejectReason = "EventEntry has no outgoing edge.";
					break;
				}
				cur = m_NodeIndexById.at(m_Asset.Edges[edges[0]].ToNode);
				continue;
			}
			if (node.Kind == SoundGraphNodeKind::Switch)
			{
				const std::string val = lookupString(node.ParameterName);
				constexpr size_t kNoEdge = ~size_t(0);
				size_t chosenEdge = kNoEdge;
				for (size_t ei : edges)
				{
					if (m_Asset.Edges[ei].FromPort == val)
					{
						chosenEdge = ei;
						break;
					}
				}
				if (chosenEdge == kNoEdge && !edges.empty())
					chosenEdge = edges[0]; // Fallback to first branch if parameter value not explicitly wired.
				if (chosenEdge == kNoEdge)
				{
					cmd.RejectReason = "Switch node '" + node.Name + "' has no matching branch for '" + val + "'.";
					break;
				}
				if (outTrace)
					outTrace->HitBranch = node.ParameterName + "=" + m_Asset.Edges[chosenEdge].FromPort;
				cur = m_NodeIndexById.at(m_Asset.Edges[chosenEdge].ToNode);
				continue;
			}
			if (node.Kind == SoundGraphNodeKind::Random)
			{
				if (edges.empty())
				{
					cmd.RejectReason = "Random node '" + node.Name + "' has no outgoing branches.";
					break;
				}
				double totalW = 0.0;
				std::vector<double> weights(edges.size(), 1.0);
				for (size_t i = 0; i < edges.size(); ++i)
				{
					const double w = (i < node.RandomWeights.size() && std::isfinite(node.RandomWeights[i]) && node.RandomWeights[i] > 0.0f)
						? static_cast<double>(node.RandomWeights[i]) : 1.0;
					weights[i] = w;
					totalW += w;
				}
				const double r = DeterministicUnitDouble(effectiveSeed, node.Id) * totalW;
				double acc = 0.0;
				size_t pick = edges.size() - 1;
				for (size_t i = 0; i < edges.size(); ++i)
				{
					acc += weights[i];
					if (r <= acc)
					{
						pick = i;
						break;
					}
				}
				cur = m_NodeIndexById.at(m_Asset.Edges[edges[pick]].ToNode);
				continue;
			}
			if (node.Kind == SoundGraphNodeKind::Clip)
			{
				clip = node.ClipHandle;
				if (static_cast<uint64_t>(clip) == 0)
				{
					cmd.RejectReason = "Clip node '" + node.Name + "' has empty ClipHandle.";
					break;
				}
				if (outTrace)
					outTrace->SelectedClip = clip;
				if (edges.empty())
				{
					cmd.RejectReason = "Clip node '" + node.Name + "' is not connected to Gain or Output.";
					break;
				}
				cur = m_NodeIndexById.at(m_Asset.Edges[edges[0]].ToNode);
				continue;
			}
			if (node.Kind == SoundGraphNodeKind::Gain)
			{
				float g = node.Gain;
				if (node.MapParameterToGain && !node.ParameterName.empty())
				{
					const float pVal = lookupFloat(node.ParameterName);
					const float denom = std::max(1e-4f, node.SpeedMax - node.SpeedMin);
					const float t = std::clamp((pVal - node.SpeedMin) / denom, 0.0f, 1.0f);
					g *= node.MinGain + (node.MaxGain - node.MinGain) * t;
				}
				volume *= std::max(0.0f, g);
				pitch *= std::max(0.05f, node.Pitch);
				if (edges.empty())
				{
					cmd.RejectReason = "Gain node '" + node.Name + "' is not connected to Output.";
					break;
				}
				cur = m_NodeIndexById.at(m_Asset.Edges[edges[0]].ToNode);
				continue;
			}
			if (node.Kind == SoundGraphNodeKind::Output)
			{
				if (static_cast<uint64_t>(clip) == 0)
				{
					cmd.RejectReason = "Reached Output without selecting an Audio Clip.";
					break;
				}
				cmd.Accepted = true;
				cmd.ClipHandle = clip;
				cmd.Volume = std::clamp(volume, 0.0f, 4.0f);
				cmd.Pitch = std::clamp(pitch, 0.1f, 4.0f);
				cmd.BusId = node.BusId;
				cmd.MixerGroup = static_cast<AudioMixerGroup>(std::clamp(node.MixerGroup, 0, 2));
				if (outTrace)
				{
					outTrace->SelectedClip = cmd.ClipHandle;
					outTrace->ResolvedBusId = cmd.BusId;
					outTrace->ResolvedBusName = node.BusName;
					outTrace->ResolvedVolume = cmd.Volume;
					outTrace->ResolvedPitch = cmd.Pitch;
				}
				return cmd;
			}
			cmd.RejectReason = "Encountered unsupported node in trigger path.";
			break;
		}

		if (outTrace)
			outTrace->RejectReason = cmd.RejectReason;
		return cmd;
	}

	SoundGraphRuntime& SoundGraphRuntime::Get()
	{
		static SoundGraphRuntime instance;
		return instance;
	}

	void SoundGraphRuntime::PruneFinishedVoices()
	{
		auto& engine = AudioEngine::Get();
		std::erase_if(m_ActiveVoices, [&](const ActiveVoiceEntry& entry) {
			if (!engine.IsInitialized() || !engine.HasVoice(entry.Voice))
				return true;
			return engine.GetState(entry.Voice) == AudioPlaybackState::Stopped;
		});
	}

	AudioVoiceHandle SoundGraphRuntime::Trigger(
		AssetHandle graphHandle,
		const SoundGraphProgram& program,
		const SoundGraphEvalContext& ctx,
		SoundGraphPlayCommand* outCommand,
		SoundGraphTrace* outTrace)
	{
		PruneFinishedVoices();
		SoundGraphEvalContext evalCtx = ctx;
		const uint64_t key = static_cast<uint64_t>(graphHandle);
		if (evalCtx.Sequence == 0)
			evalCtx.Sequence = m_SequenceCounters[key]++;

		SoundGraphTrace localTrace;
		SoundGraphPlayCommand cmd = program.Evaluate(evalCtx, &localTrace);
		if (!cmd.Accepted)
		{
			if (outCommand) *outCommand = cmd;
			if (outTrace) *outTrace = localTrace;
			return 0;
		}

		const uint32_t maxPoly = std::max(1u, program.GetAsset().MaxPolyphony);
		if (GetActiveVoiceCount(graphHandle) >= maxPoly)
		{
			cmd.Accepted = false;
			cmd.RejectReason = "Polyphony limit reached (" + std::to_string(maxPoly) + " active voices).";
			localTrace.RejectReason = cmd.RejectReason;
			if (outCommand) *outCommand = cmd;
			if (outTrace) *outTrace = localTrace;
			return 0;
		}

		auto& engine = AudioEngine::Get();
		if (!engine.IsInitialized())
		{
			cmd.Accepted = false;
			cmd.RejectReason = "AudioEngine is not initialized.";
			localTrace.RejectReason = cmd.RejectReason;
			if (outCommand) *outCommand = cmd;
			if (outTrace) *outTrace = localTrace;
			return 0;
		}

		AudioVoiceSettings settings;
		settings.Volume = cmd.Volume;
		settings.Pitch = cmd.Pitch;
		settings.Loop = false;

		AudioSpatialSettings spatial;
		if (cmd.Spatial)
		{
			const float dist = glm::length(cmd.WorldPosition);
			spatial.Pan = dist > 1e-4f ? std::clamp(cmd.WorldPosition.x / dist, -1.0f, 1.0f) : 0.0f;
			spatial.DistanceGain = std::clamp(1.0f / (1.0f + 0.05f * dist), 0.05f, 1.0f);
		}

		std::string error;
		const AudioVoiceHandle voice = engine.CreateOneShotVoice(
			cmd.ClipHandle, cmd.MixerGroup, settings, spatial, cmd.BusId, error);
		if (voice == 0)
		{
			cmd.Accepted = false;
			cmd.RejectReason = error.empty() ? "AudioEngine failed to create one-shot voice." : error;
			localTrace.RejectReason = cmd.RejectReason;
		}
		else
		{
			m_ActiveVoices.push_back({ graphHandle, voice });
		}

		if (outCommand) *outCommand = cmd;
		if (outTrace) *outTrace = localTrace;
		return voice;
	}

	AudioVoiceHandle SoundGraphRuntime::DispatchMontageNotify(
		AssetHandle graphHandle,
		const SoundGraphProgram& program,
		std::string_view notifyKey,
		std::string_view surface,
		float speed,
		const glm::vec3& worldPosition,
		uint64_t seed,
		SoundGraphPlayCommand* outCommand,
		SoundGraphTrace* outTrace)
	{
		if (notifyKey.empty())
			return 0;
		const auto& eventName = program.GetAsset().EventName;
		// Match exact event name or "Sound:<EventName>" / "Footstep" prefix.
		const bool match = (notifyKey == eventName)
			|| (notifyKey.starts_with("Sound:") && notifyKey.substr(6) == eventName);
		if (!match)
			return 0;

		SoundGraphEvalContext ctx;
		ctx.Seed = seed != 0 ? seed : program.GetAsset().DefaultSeed;
		ctx.StringParams["surface"] = std::string(surface);
		ctx.FloatParams["speed"] = speed;
		ctx.WorldPosition = worldPosition;
		ctx.Spatial = true;
		return Trigger(graphHandle, program, ctx, outCommand, outTrace);
	}

	void SoundGraphRuntime::StopGraphVoices(AssetHandle graphHandle)
	{
		auto& engine = AudioEngine::Get();
		std::erase_if(m_ActiveVoices, [&](const ActiveVoiceEntry& entry) {
			if (entry.GraphHandle != graphHandle)
				return false;
			if (engine.IsInitialized() && engine.HasVoice(entry.Voice))
			{
				engine.Stop(entry.Voice);
				engine.DestroyVoice(entry.Voice);
			}
			return true;
		});
	}

	void SoundGraphRuntime::StopAllVoices()
	{
		auto& engine = AudioEngine::Get();
		for (const auto& entry : m_ActiveVoices)
		{
			if (engine.IsInitialized() && engine.HasVoice(entry.Voice))
			{
				engine.Stop(entry.Voice);
				engine.DestroyVoice(entry.Voice);
			}
		}
		m_ActiveVoices.clear();
		m_SequenceCounters.clear();
	}

	size_t SoundGraphRuntime::GetActiveVoiceCount() const
	{
		auto& engine = AudioEngine::Get();
		if (!engine.IsInitialized())
			return 0;
		size_t count = 0;
		for (const auto& entry : m_ActiveVoices)
		{
			if (engine.HasVoice(entry.Voice) && engine.GetState(entry.Voice) != AudioPlaybackState::Stopped)
				++count;
		}
		return count;
	}

	size_t SoundGraphRuntime::GetActiveVoiceCount(AssetHandle graphHandle) const
	{
		auto& engine = AudioEngine::Get();
		if (!engine.IsInitialized())
			return 0;
		size_t count = 0;
		for (const auto& entry : m_ActiveVoices)
		{
			if (entry.GraphHandle == graphHandle && engine.HasVoice(entry.Voice)
				&& engine.GetState(entry.Voice) != AudioPlaybackState::Stopped)
				++count;
		}
		return count;
	}

}
