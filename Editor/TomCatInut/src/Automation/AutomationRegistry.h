#pragma once

#include <set>
#include <string>
#include <vector>

namespace TomCat {

struct AutomationToolDescriptor {
    std::string Name;
    std::string Module;
    std::string Description;
    bool ReadOnly = true;
    bool IsSceneEdit = false;
    bool LegacyCompat = false;
    bool CoreDiscovery = false;
    // Raw JSON object for inputSchema.properties (without request_id/scene_version;
    // those are added automatically for non-ReadOnly tools).
    std::string PropertiesJson = "{}";
    std::vector<std::string> Required;
    std::set<std::string> AllowedArgs;
    std::string Limits;
    std::string ExampleJson;
};

class AutomationRegistry {
public:
    static const AutomationRegistry& Get();

    const std::vector<AutomationToolDescriptor>& All() const { return m_Tools; }
    const AutomationToolDescriptor* Find(const std::string& name) const;
    std::vector<const AutomationToolDescriptor*> Search(
        const std::string& moduleFilter,
        const std::string& query,
        int readOnlyFilter, // -1=any, 0=write only, 1=read only
        size_t limit = 50) const;

    std::vector<std::string> ListModules() const;
    size_t ModuleToolCount(const std::string& moduleName) const;

    // Serialize a single tool as an MCP Tool JSON object (matching AutomationTools.json).
    static std::string ToMcpToolJson(const AutomationToolDescriptor& tool);
    // Serialize a detailed discovery descriptor (includes module, limits, example, inputSchema).
    static std::string ToDiscoveryJson(const AutomationToolDescriptor& tool);
    // Export the complete AutomationTools.json array (all tools or legacy 85 only).
    std::string ExportToolsJson(bool legacyOnly = false) const;
    bool WriteToolsManifest(const std::string& filePath, std::string& outError, bool legacyOnly = false) const;

private:
    AutomationRegistry();
    void RegisterAll();
    void Add(AutomationToolDescriptor descriptor);

    std::vector<AutomationToolDescriptor> m_Tools;
    std::vector<std::string> m_Modules;
};

} // namespace TomCat
