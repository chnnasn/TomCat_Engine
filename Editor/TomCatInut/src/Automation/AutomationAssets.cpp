#include "AutomationAssets.h"
#include "AutomationJson.h"
#include "../panels/AuthoringTemplates.h"
#include "TomCat/Asset/AnimationMontage.h"
#include "TomCat/Asset/MeshColliderAsset.h"
#include "TomCat/Asset/PhysicsAsset.h"
#include "TomCat/Asset/SoundGraphAsset.h"
#include "TomCat/Asset/TimelineAsset.h"
#include "TomCat/Core/InputActionAsset.h"
#include "TomCat/Editor/ScriptableObjectDraft.h"
#include "TomCat/Gameplay/PlacementBake.h"
#include "TomCat/Gameplay/VfxGraph.h"
#include "TomCat/Renderer/ShaderGraph.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>

namespace TomCat::AutomationAssets {
namespace {
    using namespace AutomationJson;
    struct Format {
        const char* Extension;
        const char* Encoding;
        const char* Validation;
        std::string (*Example)();
    };
    // Managed documents receive a structural preflight. Their C# consumers
    // own semantic validation, including asset references and graph semantics.
    const Format Formats[] = {
        {".tcinput", "yaml", "codec", [] { return InputActionAsset::CreateDefault().SerializeToYaml(); }},
        {".tctimeline", "yaml", "codec", [] { return std::string(AuthoringTemplates::Timeline.Text); }},
        {".tcmontage", "yaml", "codec", nullptr},
        {".tccollider", "yaml", "codec", [] { return std::string(AuthoringTemplates::MeshCollider.Text); }},
        {".tcphysics", "yaml", "codec", [] { return std::string(AuthoringTemplates::PhysicsAsset.Text); }},
        {".tcsound", "yaml", "codec", nullptr},
        {".tcdata", "json", "codec", [] { return std::string(R"({"$type":"Game.Data","Name":"New Data"})"); }},
        {".tcpcg", "json", "codec", [] { return std::string(AuthoringTemplates::ProceduralGraph.Text); }},
        {".tcvfx", "json", "compile", [] { VfxGraph graph; graph.Expand(); return graph.Serialize(); }},
        {".tcshadergraph", "yaml", "compile", [] { return ShaderGraphAsset::CreateDefaultPbr().SerializeToYaml(); }},
        {".tcnav", "json", "structure", [] { return std::string(R"({"Version":1,"Portals":[]})"); }},
        {".tcbt", "json", "structure", [] { return std::string(R"({"Version":1,"Root":{"Kind":"Task","Key":"Idle"}})"); }},
        {".tcaudiobank", "json", "structure", [] { return std::string(R"({"Version":1,"Events":[]})"); }},
        {".tcmotiondb", "json", "structure", nullptr},
    };

    template<class T>
    bool Decode(const std::string& source, std::string& error)
    {
        T asset;
        return T::Decode(source, asset, error) && asset.Validate(error);
    }
}

bool Supports(const std::string& extension)
{
    for (const auto& format : Formats)
        if (extension == format.Extension) return true;
    return false;
}

std::string Schema(const std::string& extension, uint64_t clip)
{
    std::vector<std::string> entries;
    for (const auto& f : Formats)
    {
        if (!extension.empty() && extension != f.Extension) continue;
        const auto type = AssetTypeFromPath(std::string("asset") + f.Extension);
        std::string example;
        if (!extension.empty() && f.Example) example = f.Example();
        if (extension == ".tcsound" && clip)
        {
            const AssetHandle audio(clip);
            auto graph = SoundGraphAsset::CreateFootstepTemplate(audio, audio, audio, audio);
            std::string error;
            if (!graph.Encode(example, error)) throw std::runtime_error(error);
        }
        entries.push_back(Object({{"extension", Quote(f.Extension)}, {"type", Quote(AssetTypeToString(type))},
            {"type_id", Number(static_cast<unsigned>(type))}, {"encoding", Quote(f.Encoding)},
            {"validation", Quote(f.Validation)}, {"has_template", f.Example || !example.empty() ? "true" : "false"},
            {"requires_audio", type == AssetType::SoundGraph ? "true" : "false"},
            {"template", !example.empty() ? Quote(example) : "null"}}));
    }
    return Object({{"formats", Array(entries)}, {"max_bytes", "524288"}});
}

bool Check(const std::string& ext, const std::string& text, std::string& error)
{
    if (text.empty() || text.size() > 512 * 1024 || text.find('\0') != std::string::npos)
    {
        error = "Expected a nonempty text asset of at most 512 KiB without NUL.";
        return false;
    }
    try
    {
        if (ext == ".tcinput") return InputActionAsset{}.DeserializeFromYaml(text, &error);
        if (ext == ".tctimeline") return Decode<TimelineAsset>(text, error);
        if (ext == ".tcmontage") return Decode<AnimationMontage>(text, error);
        if (ext == ".tccollider") return Decode<MeshColliderAsset>(text, error);
        if (ext == ".tcphysics") return Decode<PhysicsAsset>(text, error);
        if (ext == ".tcsound") return Decode<SoundGraphAsset>(text, error);
        if (ext == ".tcdata") return ScriptableObjectDraft{}.ParseJson(text, error);
        if (ext == ".tcpcg") return PlacementRule{}.Parse(text, error);
        if (ext == ".tcvfx")
        {
            VfxGraph graph;
            std::vector<VfxGraph> programs;
            return graph.Parse(text, error) && graph.Compile(programs, error);
        }
        if (ext == ".tcshadergraph")
        {
            ShaderGraphAsset graph;
            if (!graph.DeserializeFromYaml(text, &error)) return false;
            auto result = ShaderGraphCompiler::Compile(graph);
            error = result.Error;
            return result.Succeeded;
        }
        const auto root = YAML::Load(text);
        error = "Expected a version 1 managed gameplay document with the required fields.";
        if (!root.IsMap() || root["Version"].as<int>(0) != 1) return false;
        if (ext == ".tcnav") return !root["Portals"] || root["Portals"].IsSequence();
        if (ext == ".tcbt") return root["Root"].IsMap() && root["Root"]["Kind"] && root["Root"]["Key"];
        if (ext == ".tcaudiobank") return root["Events"].IsSequence();
        if (ext == ".tcmotiondb") return root["Poses"].IsSequence() && root["Poses"].size() > 0;
        return false;
    }
    catch (const std::exception& ex) { error = ex.what(); return false; }
}
}
