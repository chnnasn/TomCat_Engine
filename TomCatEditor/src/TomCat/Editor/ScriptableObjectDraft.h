#pragma once

#include "TomCat/Asset/Asset.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace TomCat {

	enum class DataAssetFieldKind : uint8_t
	{
		Bool = 0,
		Int64,
		Double,
		String,
		AssetHandle,
		RawJson // Preserves unknown/complex JSON fields verbatim without silent truncation
	};

	struct DataAssetField
	{
		std::string Name;
		DataAssetFieldKind Kind = DataAssetFieldKind::String;
		std::variant<bool, int64_t, double, std::string, uint64_t> Value;
	};

	// Independent document draft for E4 ScriptableObject (.tcdata) assets.
	// Preserves unknown fields, validates JSON roundtrip before atomic commit,
	// detects external disk modifications, and never mutates runtime caches.
	class ScriptableObjectDraft final
	{
	public:
		bool LoadFromFile(const std::filesystem::path& path, std::string& outError);
		bool ParseJson(const std::string& jsonText, std::string& outError);
		[[nodiscard]] std::string SerializeJson() const;

		// Checks disk write time conflict (unless forceOverwrite is true), writes
		// temp file, verifies roundtrip parse, and atomically replaces target file.
		bool ApplyToFile(std::string& outError, bool forceOverwrite = false);
		bool RevertFromFile(std::string& outError);
		[[nodiscard]] bool HasExternalDiskConflict() const;

		// Creates a new valid .tcdata asset on disk with optional initial fields.
		static bool CreateNewFile(
			const std::filesystem::path& path,
			const std::string& typeName,
			const std::string& displayName,
			const std::vector<DataAssetField>& initialFields,
			std::string& outError);

		// Extracts all referenced AssetHandles for E3 dependency/reference tracking.
		[[nodiscard]] std::vector<AssetHandle> ExtractAssetReferences() const;

		std::filesystem::path FilePath;
		std::string TypeName;
		std::string Name;
		std::vector<DataAssetField> Fields;
		bool Dirty = false;
		bool TypeMissing = false;
		bool ReadOnlyCorrupt = false;
		std::string RawOriginalText;

	private:
		std::filesystem::file_time_type m_LoadedWriteTime{};
		bool m_HasLoadedWriteTime = false;
	};

}
