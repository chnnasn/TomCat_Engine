#pragma once

#include "../EditorLayer.h"
#include "AutomationJson.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"
#include "TomCat/Utils/PngWriter.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace TomCat::AutomationDetail {

using namespace AutomationJson;

struct Failure : std::runtime_error {
    std::string Code;
    Failure(std::string code, std::string message)
        : std::runtime_error(message), Code(std::move(code)) {}
};

inline void Require(bool condition, const char* code, const std::string& message) {
    if (!condition) throw Failure(code, message);
}

inline std::string Text(const YAML::Node& args, const char* name) {
    Require(args[name] && args[name].IsScalar(), "INVALID_ARGUMENT", std::string("Required string: ") + name);
    return args[name].as<std::string>();
}

inline std::string OptionalText(const YAML::Node& args, const char* name, const std::string& fallback = "") {
    if (!args[name] || args[name].IsNull()) return fallback;
    Require(args[name].IsScalar(), "INVALID_ARGUMENT", std::string("Expected string: ") + name);
    return args[name].as<std::string>();
}

inline uint64_t ParseUInt64String(const std::string& text, const char* name) {
    uint64_t result = 0;
    auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    Require(!text.empty() && parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size(),
        "INVALID_ARGUMENT", std::string(name) + " must be a decimal uint64 string");
    return result;
}

inline uint64_t Id(const YAML::Node& args, const char* name) {
    return ParseUInt64String(Text(args, name), name);
}

inline uint64_t OptionalId(const YAML::Node& args, const char* name, uint64_t fallback = 0) {
    if (!args[name] || args[name].IsNull()) return fallback;
    return Id(args, name);
}

inline const ComponentDescriptor* FindComponentByNameOrId(const YAML::Node& args) {
    if (args["component_id"] && !args["component_id"].IsNull()) {
        return ComponentRegistry::Get().Find(UUID(Id(args, "component_id")));
    }
    if (args["component"] && !args["component"].IsNull()) {
        const std::string name = Text(args, "component");
        for (const auto& desc : ComponentRegistry::Get().GetDescriptors()) {
            if (desc.StableName == name || desc.DisplayName == name)
                return &desc;
        }
        // Convenience match without "TomCat." prefix.
        const std::string prefixed = "TomCat." + name;
        for (const auto& desc : ComponentRegistry::Get().GetDescriptors()) {
            if (desc.StableName == prefixed)
                return &desc;
        }
    }
    return nullptr;
}

inline const ComponentDescriptor& Descriptor(const YAML::Node& args) {
    const auto* descriptor = FindComponentByNameOrId(args);
    Require(descriptor != nullptr, "UNKNOWN_COMPONENT",
        "Unknown component. Supply component_id or stable component name from component_get_schema.");
    return *descriptor;
}

inline Entity Find(const Ref<Scene>& scene, const YAML::Node& args, const char* fieldName = "entity_id") {
    Entity entity = scene->FindEntityByUUID(UUID(Id(args, fieldName)));
    Require(bool(entity), "TARGET_NOT_FOUND", "Entity is absent from the selected scene.");
    return entity;
}

inline std::string Value(const PropertyValue& value) {
    return std::visit([](const auto& item) -> std::string {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, bool>) return item ? "true" : "false";
        else if constexpr (std::is_same_v<T, std::string>) return Quote(item);
        else if constexpr (std::is_same_v<T, int64_t> || std::is_same_v<T, uint64_t>) return Quote(std::to_string(item));
        else if constexpr (std::is_arithmetic_v<T>) return Number(item);
        else {
            std::vector<std::string> elements;
            for (int i = 0; i < item.length(); ++i) elements.push_back(Number(item[i]));
            return Array(elements);
        }
    }, value);
}

inline std::string Kind(PropertyKind kind) {
    static const char* names[] = {"", "bool", "int32", "int64", "uint32", "uint64", "float", "double", "string", "vector2", "vector3", "vector4"};
    return names[static_cast<unsigned>(kind)];
}

inline PropertyValue ParseValue(const YAML::Node& value, PropertyKind kind) {
    Require(bool(value), "INVALID_ARGUMENT", "Missing property value.");
    if (kind >= PropertyKind::Vector2) {
        const unsigned count = static_cast<unsigned>(kind) - static_cast<unsigned>(PropertyKind::Vector2) + 2;
        Require(value.IsSequence() && value.size() == count, "INVALID_ARGUMENT", "Wrong vector dimension.");
        glm::vec4 vector(0);
        for (unsigned i = 0; i < count; ++i) {
            vector[i] = value[i].as<float>();
            Require(std::isfinite(vector[i]), "INVALID_ARGUMENT", "Vector must be finite.");
        }
        if (count == 2) return glm::vec2(vector);
        if (count == 3) return glm::vec3(vector);
        return vector;
    }
    Require(value.IsScalar(), "INVALID_ARGUMENT", "Expected scalar property value.");
    switch (kind) {
    case PropertyKind::Bool:
        Require(value.Scalar() == "true" || value.Scalar() == "false", "INVALID_ARGUMENT", "Expected boolean.");
        return value.as<bool>();
    case PropertyKind::Int32: return value.as<int32_t>();
    case PropertyKind::Int64: return value.as<int64_t>();
    case PropertyKind::UInt32: return value.as<uint32_t>();
    case PropertyKind::UInt64: return value.as<uint64_t>();
    case PropertyKind::Float: {
        const float result = value.as<float>();
        Require(std::isfinite(result), "INVALID_ARGUMENT", "Expected finite float.");
        return result;
    }
    case PropertyKind::Double: {
        const double result = value.as<double>();
        Require(std::isfinite(result), "INVALID_ARGUMENT", "Expected finite double.");
        return result;
    }
    case PropertyKind::String: return value.as<std::string>();
    default: throw Failure("INVALID_ARGUMENT", "Unsupported property kind.");
    }
}

inline glm::vec2 Vector2Argument(const YAML::Node& node) {
    auto v = std::get<glm::vec2>(ParseValue(node, PropertyKind::Vector2));
    Require(glm::all(glm::lessThanEqual(glm::abs(v), glm::vec2(1e6f))),
        "INVALID_ARGUMENT", "Vector outside automation coordinate range.");
    return v;
}

inline glm::vec3 Vector3Argument(const YAML::Node& node) {
    auto v = std::get<glm::vec3>(ParseValue(node, PropertyKind::Vector3));
    Require(glm::all(glm::lessThanEqual(glm::abs(v), glm::vec3(1e6f))),
        "INVALID_ARGUMENT", "Vector outside automation coordinate range.");
    return v;
}

inline glm::vec4 Vector4Argument(const YAML::Node& node) {
    auto v = std::get<glm::vec4>(ParseValue(node, PropertyKind::Vector4));
    Require(glm::all(glm::lessThanEqual(glm::abs(v), glm::vec4(1e6f))),
        "INVALID_ARGUMENT", "Vector outside automation coordinate range.");
    return v;
}

inline std::string EntityInfo(const Ref<Scene>& scene, Entity entity, bool properties) {
    std::vector<std::string> components;
    for (const auto& descriptor : ComponentRegistry::Get().GetDescriptors()) {
        if (!descriptor.Has || !descriptor.Has(entity)) continue;
        std::vector<std::string> values;
        if (properties) {
            for (const auto& property : descriptor.Properties) {
                if (property.Get) {
                    values.push_back(Object({
                        {"id", Quote(std::to_string(static_cast<uint64_t>(property.PropertyId)))},
                        {"name", Quote(property.StableName)},
                        {"value", Value(property.Get(entity))}
                    }));
                }
            }
        }
        components.push_back(Object({
            {"id", Quote(std::to_string(static_cast<uint64_t>(descriptor.TypeId)))},
            {"name", Quote(descriptor.StableName)},
            {"properties", Array(values)}
        }));
    }
    auto parent = scene->GetParent(entity);
    return Object({
        {"id", Quote(std::to_string(static_cast<uint64_t>(entity.GetUUID())))},
        {"name", Quote(entity.GetName())},
        {"parent_id", parent ? Quote(std::to_string(static_cast<uint64_t>(parent.GetUUID()))) : "null"},
        {"components", Array(components)}
    });
}

inline std::filesystem::path BoundedPath(const std::filesystem::path& root, const std::string& value) {
    const auto relative = UTF8ToPath(value);
    Require(!value.empty() && value.find('\0') == std::string::npos && !relative.is_absolute()
        && !relative.has_root_name(), "INVALID_PATH", "Expected a relative path.");
    for (const auto& part : relative)
        Require(part != ".." && part != "." && PathToUTF8(part).find(':') == std::string::npos,
            "INVALID_PATH", "Traversal and alternate streams are forbidden.");
    const auto absolute = std::filesystem::absolute(root / relative).lexically_normal();
    auto parent = absolute.parent_path();
    while (!std::filesystem::exists(parent)) parent = parent.parent_path();
    FileSystem::PinnedDirectoryChain guard;
    std::string error;
    Require(guard.Acquire(parent, error), "INVALID_PATH", error);
    Require(!std::filesystem::is_symlink(std::filesystem::symlink_status(absolute)), "INVALID_PATH", "Links are forbidden.");
    return absolute;
}

inline std::filesystem::path AssetPath(const Ref<Project>& project, const std::string& value) {
    Require(bool(project), "PROJECT_REQUIRED", "Open a project first.");
    const auto path = BoundedPath(project->GetAssetPath(), value);
    Require(!AssetRegistry::IsMetaFile(path) && AssetManager::Get().GetRegistry().IsManagedPath(path, true),
        "INVALID_PATH", "Expected an asset path with an existing parent directory.");
    return path;
}

inline std::string ReadAutomationText(const std::filesystem::path& path) {
    Require(std::filesystem::is_regular_file(path) && std::filesystem::file_size(path) <= 512 * 1024,
        "READ_FAILED", "Expected a regular text asset up to 512 KiB.");
    std::ifstream input(path, std::ios::binary);
    Require(bool(input), "READ_FAILED", "Could not open text asset.");
    std::string text((std::istreambuf_iterator<char>(input)), {});
    Require(text.find('\0') == std::string::npos, "READ_FAILED", "Asset is binary.");
    return text;
}

inline void EnsureAutomationDirectory(const Ref<Project>& project, const std::string& sessionId, std::filesystem::path& outDir) {
    Require(bool(project), "PROJECT_REQUIRED", "Open a project first.");
    outDir = project->GetLibraryPath();
    std::string error;
    FileSystem::PinnedDirectoryChain guard;
    bool created = false;
    for (const auto& part : {std::string("Automation"), sessionId}) {
        outDir /= part;
        Require(FileSystem::CreateDirectoryAndPin(outDir, guard, created, error), "WRITE_FAILED", error);
    }
}

inline void WriteRgbaImage(
    const std::filesystem::path& path,
    uint32_t width,
    uint32_t height,
    const std::vector<uint8_t>& rgbaBottomUp,
    const std::string& format)
{
    Require(rgbaBottomUp.size() >= size_t(width) * height * 4, "RENDER_FAILED", "Incomplete pixel buffer.");
    std::string error;
    if (format == "png") {
        auto png = EncodePngRGBABottomUp(width, height, rgbaBottomUp);
        Require(!png.empty(), "WRITE_FAILED", "PNG encoding failed.");
        std::string bytes(reinterpret_cast<const char*>(png.data()), png.size());
        Require(FileSystem::WriteFileAtomically(path, bytes, error), "WRITE_FAILED", error);
    } else {
        std::string ppm = "P6\n" + std::to_string(width) + " " + std::to_string(height) + "\n255\n";
        ppm.reserve(ppm.size() + size_t(width) * height * 3);
        for (int row = int(height) - 1; row >= 0; --row)
            for (uint32_t col = 0; col < width; ++col)
                ppm.append(reinterpret_cast<const char*>(rgbaBottomUp.data() + (size_t(row) * width + col) * 4), 3);
        Require(FileSystem::WriteFileAtomically(path, ppm, error), "WRITE_FAILED", error);
    }
}

inline void PersistTerrainSurfaceAssets(
    TerrainSurfaceV2& surface,
    const std::filesystem::path& baseObjPath,
    AssetHandle& outMeshHandle,
    AssetHandle& outAlbedoHandle)
{
    std::string error;
    auto v2Dir = baseObjPath;
    v2Dir.replace_extension(".tcterrain2");
    Require(surface.SaveToDirectory(v2Dir, &error), "SAVE_FAILED", error);

    const std::string obj = surface.ExportObj();
    Require(FileSystem::WriteFileAtomically(baseObjPath, obj, error), "SAVE_FAILED", error);
    outMeshHandle = AssetManager::Get().ImportAsset(baseObjPath);
    Require(uint64_t(outMeshHandle) != 0, "IMPORT_FAILED", "Could not register terrain mesh.");

    auto pngPath = baseObjPath;
    pngPath.replace_extension(".png");
    const auto png = surface.BuildCompositeAlbedoPng(false);
    if (!png.empty()) {
        std::string pngBytes(reinterpret_cast<const char*>(png.data()), png.size());
        Require(FileSystem::WriteFileAtomically(pngPath, pngBytes, error), "SAVE_FAILED", error);
        outAlbedoHandle = AssetManager::Get().ImportAsset(pngPath);
    }
}

inline std::filesystem::path ResolveTerrainObjPath(Entity entity) {
    Require(entity.HasComponent<Terrain>(), "MISSING_COMPONENT", "Expected TomCat.Terrain.");
    const auto& terrain = entity.ReadComponent<Terrain>();
    auto path = AssetManager::Get().GetRegistry().GetFileSystemPath(terrain.Data);
    Require(!path.empty(), "NOT_READY", "No terrain mesh assigned.");
    return path;
}

inline void LoadTerrainSurfaceForEntity(Entity entity, TerrainSurfaceV2& outSurface, std::filesystem::path& outObjPath) {
    outObjPath = ResolveTerrainObjPath(entity);
    auto v2Dir = outObjPath;
    v2Dir.replace_extension(".tcterrain2");
    std::string error;
    Require(outSurface.LoadFromDirectory(v2Dir, &error), "READ_FAILED", error);
}

} // namespace TomCat::AutomationDetail

namespace TomCat {
struct AutomationBridge {
    static std::string ExecuteViewportAndEditorTool(EditorLayer& editor, const std::string& tool, const YAML::Node& args, bool& handled);
    static std::string ExecuteDiagnosticsTool(EditorLayer& editor, const std::string& tool, const YAML::Node& args, bool& handled);
    static std::string ExecuteDomainModuleToolA(EditorLayer& editor, const std::string& tool, const YAML::Node& args, bool& handled);
    static std::string ExecuteDomainModuleToolB(EditorLayer& editor, const std::string& tool, const YAML::Node& args, bool& handled);
    static std::string ExecuteDomainSceneEdit(const Ref<Scene>& scene, const Ref<Project>& project, const std::string& tool, const YAML::Node& args, bool& handled);
};
} // namespace TomCat
