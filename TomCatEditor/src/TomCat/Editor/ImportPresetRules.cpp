#include "ImportPresetRules.h"

#include <algorithm>
#include <cctype>

namespace TomCat {

	namespace {

		std::string ToLowerAscii(std::string value)
		{
			std::transform(value.begin(), value.end(), value.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return value;
		}

		bool RuleMatches(const ImportPresetRule& rule, const std::string& lowerPath, const std::string& lowerFileName, AssetType type)
		{
			if (rule.TargetType != type)
				return false;

			bool dirMatched = rule.DirectoryContains.empty();
			for (const std::string& pattern : rule.DirectoryContains)
			{
				if (lowerPath.find(ToLowerAscii(pattern)) != std::string::npos)
				{
					dirMatched = true;
					break;
				}
			}

			bool fileMatched = rule.FileNameContains.empty();
			for (const std::string& pattern : rule.FileNameContains)
			{
				if (lowerFileName.find(ToLowerAscii(pattern)) != std::string::npos)
				{
					fileMatched = true;
					break;
				}
			}

			// If both lists are populated, treat either as matching when it's a family rule
			// (e.g. UI/ folder OR _UI / _Icon suffix).
			if (!rule.DirectoryContains.empty() && !rule.FileNameContains.empty())
				return dirMatched || fileMatched;
			return dirMatched && fileMatched;
		}

	} // namespace

	ImportPresetRuleSet ImportPresetRuleSet::CreateDefaultTextureRules()
	{
		ImportPresetRuleSet set;

		// Normal maps: linear / sRGB off
		set.AddRule({
			"Normal Maps (Linear / sRGB Off)",
			AssetType::Texture2D,
			20,
			{ "normals/" },
			{ "_normal.", "_n.", "_nrm." },
			{ { "sRGB", "false" }, { "colorSpace", "Linear" } }
		});

		// Pixel art: Point (Nearest) filter + no mipmaps
		set.AddRule({
			"Pixel Art (Nearest / No Mipmaps)",
			AssetType::Texture2D,
			15,
			{ "pixelart/", "sprites/pixel/" },
			{ "_pixel.", "_px." },
			{ { "filterMode", "Nearest" }, { "generateMipmaps", "false" } }
		});

		// UI textures & icons: no mipmaps + Clamp wrap
		set.AddRule({
			"UI Textures (No Mipmaps / Clamp)",
			AssetType::Texture2D,
			10,
			{ "ui/", "hud/", "icons/" },
			{ "_ui.", "_icon.", "_hud." },
			{ { "generateMipmaps", "false" }, { "wrapU", "Clamp" }, { "wrapV", "Clamp" } }
		});

		return set;
	}

	void ImportPresetRuleSet::AddRule(ImportPresetRule rule)
	{
		m_Rules.push_back(std::move(rule));
	}

	ImportPresetEvaluation ImportPresetRuleSet::Evaluate(
		const std::filesystem::path& relativeAssetPath,
		AssetType assetType,
		const AssetImportSettings& currentSettings,
		const std::unordered_set<std::string>& userExplicitOverrideKeys) const
	{
		ImportPresetEvaluation eval;
		eval.EffectiveSettings = currentSettings;

		const std::string lowerPath = ToLowerAscii(relativeAssetPath.generic_string());
		const std::string lowerFile = ToLowerAscii(relativeAssetPath.filename().string());

		std::vector<const ImportPresetRule*> matched;
		for (const auto& rule : m_Rules)
		{
			if (RuleMatches(rule, lowerPath, lowerFile, assetType))
			{
				matched.push_back(&rule);
				eval.MatchedRules.push_back(rule.Name);
			}
		}

		// Sort ascending by priority so higher priority overrides lower priority,
		// while tracking same-priority conflicts per setting key.
		std::stable_sort(matched.begin(), matched.end(),
			[](const ImportPresetRule* a, const ImportPresetRule* b)
			{
				return a->Priority < b->Priority;
			});

		struct KeyWinner
		{
			int Priority = 0;
			std::string RuleName;
			std::string Value;
		};
		std::map<std::string, KeyWinner> winners;

		for (const ImportPresetRule* rule : matched)
		{
			for (const auto& [key, value] : rule->Settings)
			{
				if (userExplicitOverrideKeys.find(key) != userExplicitOverrideKeys.end())
					continue;

				auto it = winners.find(key);
				if (it == winners.end() || rule->Priority > it->second.Priority)
				{
					winners[key] = { rule->Priority, rule->Name, value };
				}
				else if (rule->Priority == it->second.Priority && it->second.Value != value)
				{
					eval.Conflicts.push_back({ key, it->second.RuleName, rule->Name, rule->Priority });
				}
			}
		}

		for (const auto& [key, winner] : winners)
			eval.EffectiveSettings[key] = winner.Value;

		eval.Changed = (eval.EffectiveSettings != currentSettings);
		return eval;
	}

}
