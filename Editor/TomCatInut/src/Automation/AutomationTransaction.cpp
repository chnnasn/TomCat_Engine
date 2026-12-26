#include "AutomationTransaction.h"
#include <stdexcept>

namespace TomCat {

void AutomationTransactionState::Reset()
{
    Active = false;
    TransactionId.clear();
    Label.clear();
    StagedScene.reset();
    BaseSceneVersion.clear();
    OperationCount = 0;
    ExecutedTools.clear();
}

void AutomationTransactionState::Begin(
    const std::string& id,
    const std::string& label,
    const Ref<Scene>& sourceScene,
    const std::string& baseVersion)
{
    Reset();
    StagedScene = Scene::Copy(sourceScene);
    if (!StagedScene)
        throw std::runtime_error("Could not stage scene for transaction.");
    Active = true;
    TransactionId = id;
    Label = label.empty() ? "Automation Transaction" : label;
    BaseSceneVersion = baseVersion;
}

YAML::Node ResolveBatchArgumentRefs(
    const YAML::Node& node,
    const std::map<std::string, std::map<std::string, std::string>>& stepOutputs,
    const std::map<std::string, std::string>& prevOutput)
{
    if (!node || node.IsNull())
        return node;
    if (node.IsScalar())
    {
        const std::string value = node.Scalar();
        if (value.size() > 2 && value[0] == '$')
        {
            const auto dot = value.find('.');
            if (dot != std::string::npos && dot > 1 && dot + 1 < value.size())
            {
                const std::string target = value.substr(1, dot - 1);
                const std::string field = value.substr(dot + 1);
                if (target == "prev")
                {
                    if (auto it = prevOutput.find(field); it != prevOutput.end())
                        return YAML::Node(it->second);
                }
                else if (auto stepIt = stepOutputs.find(target); stepIt != stepOutputs.end())
                {
                    if (auto fieldIt = stepIt->second.find(field); fieldIt != stepIt->second.end())
                        return YAML::Node(fieldIt->second);
                }
            }
        }
        return YAML::Clone(node);
    }
    if (node.IsSequence())
    {
        YAML::Node out(YAML::NodeType::Sequence);
        for (const auto& item : node)
            out.push_back(ResolveBatchArgumentRefs(item, stepOutputs, prevOutput));
        return out;
    }
    if (node.IsMap())
    {
        YAML::Node out(YAML::NodeType::Map);
        for (const auto& kv : node)
            out[kv.first.as<std::string>()] = ResolveBatchArgumentRefs(kv.second, stepOutputs, prevOutput);
        return out;
    }
    return YAML::Clone(node);
}

std::map<std::string, std::string> ExtractScalarFieldsForBatchRef(const std::string& jsonObject)
{
    std::map<std::string, std::string> result;
    try
    {
        const auto parsed = YAML::Load(jsonObject);
        if (!parsed.IsMap())
            return result;
        for (const auto& kv : parsed)
        {
            if (kv.first.IsScalar() && kv.second.IsScalar())
                result[kv.first.as<std::string>()] = kv.second.as<std::string>();
        }
    }
    catch (...)
    {
    }
    return result;
}

} // namespace TomCat
