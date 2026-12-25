#pragma once

#include "TomCat/Asset/Asset.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

namespace TomCat {

	struct ImportPresetRule
	{
		std::string Name;
		AssetType TargetType = AssetType::Texture2D;
		int Priority = 0;
		// Substring or suffix matchers (case-insensitive, forward-slash normalized).
		std::vector<std::string> DirectoryContains;
		std::vector<std::string> FileNameContains;
		AssetImportSettings Settings;
	};

	struct ImportPresetConflict
	{
		std::string SettingKey;
		std::string FirstRule;
		std::string SecondRule;
		int Priority = 0;
	};

	struct ImportPresetEvaluation
	{
		AssetImportSettings EffectiveSettings;
		std::vector<std::string> MatchedRules;
		std::vector<ImportPresetConflict> Conflicts;
		bool Changed = false;
	};

	// Deterministic E7 Import Preset rule engine.
	// Field-by-field merge precedence:
	//   User explicit overrides > Highest-priority matching rule > Type defaults.
	// Re-applying identical settings sets Changed=false to prevent redundant reimports.
	class ImportPresetRuleSet final
	{
	public:
		static ImportPresetRuleSet CreateDefaultTextureRules();

		void AddRule(ImportPresetRule rule);
		void Clear() { m_Rules.clear(); }
		[[nodiscard]] const std::vector<ImportPresetRule>& GetRules() const { return m_Rules; }

		[[nodiscard]] ImportPresetEvaluation Evaluate(
			const std::filesystem::path& relativeAssetPath,
			AssetType assetType,
			const AssetImportSettings& currentSettings,
			const std::unordered_set<std::string>& userExplicitOverrideKeys = {}) const;

	private:
		std::vector<ImportPresetRule> m_Rules;
	};

}
