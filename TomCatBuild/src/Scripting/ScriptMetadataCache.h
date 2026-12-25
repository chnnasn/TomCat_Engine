#pragma once

#include "ScriptEditorMetadata.h"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace TomCat {

	// Immutable-at-publication Editor projection of ScriptManifest.Json. Parsing
	// happens synchronously after a successful build; the Inspector only receives
	// value copies, so a failed refresh can never expose a partially parsed map.
	class ScriptMetadataCache
	{
	public:
		bool ParseAndReplace(std::string_view manifestJson, std::string& errorMessage);
		void Clear() { m_Scripts.clear(); m_DataAssets.clear(); ++m_Revision; }
        uint64_t GetRevision() const { return m_Revision; }
		std::optional<EditorScriptMetadata> Find(AssetHandle handle) const;
		const std::vector<EditorDataAssetMetadata>& GetDataAssets() const { return m_DataAssets; }

	private:
		uint64_t m_Revision = 0;
        std::unordered_map<uint64_t, EditorScriptMetadata> m_Scripts;
		std::vector<EditorDataAssetMetadata> m_DataAssets;
	};

}
