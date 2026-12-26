#pragma once

#include "TomCat/Scene/Scene.h"
#include <yaml-cpp/yaml.h>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace TomCat {

struct AutomationTransactionState {
    bool Active = false;
    std::string TransactionId;
    std::string Label;
    Ref<Scene> StagedScene;
    std::string BaseSceneVersion;
    uint32_t OperationCount = 0;
    std::vector<std::string> ExecutedTools;

    void Reset();
    void Begin(const std::string& id, const std::string& label, const Ref<Scene>& sourceScene, const std::string& baseVersion);
};

// Resolves "$step_id.field" or "$prev.field" string references inside batch_execute arguments
// using previously returned JSON payloads (currently supports .id / .entity_id / .handle / .attachment_id).
YAML::Node ResolveBatchArgumentRefs(
    const YAML::Node& node,
    const std::map<std::string, std::map<std::string, std::string>>& stepOutputs,
    const std::map<std::string, std::string>& prevOutput);

// Extracts top-level scalar string fields from a simple JSON object response for batch reference chaining.
std::map<std::string, std::string> ExtractScalarFieldsForBatchRef(const std::string& jsonObject);

} // namespace TomCat
