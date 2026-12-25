#include "EditorCommandPalette.h"

#include "TomCat/Asset/AssetRegistry.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace TomCat {

	namespace {

		std::string ToLowerAscii(std::string_view text)
		{
			std::string out;
			out.reserve(text.size());
			for (unsigned char c : text)
				out.push_back(static_cast<char>(std::tolower(c)));
			return out;
		}

		std::string_view TrimAscii(std::string_view text)
		{
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
				text.remove_prefix(1);
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
				text.remove_suffix(1);
			return text;
		}

		std::string PathToUtf8String(const std::filesystem::path& path)
		{
			const auto u8 = path.generic_u8string();
			return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
		}

	} // namespace

	void EditorCommandPalette::ClearCommands()
	{
		m_Commands.clear();
		m_Windows.clear();
	}

	void EditorCommandPalette::RegisterCommand(EditorCommandDescriptor command)
	{
		if (command.Id.empty())
			return;
		auto it = std::find_if(m_Commands.begin(), m_Commands.end(),
			[&](const EditorCommandDescriptor& existing) { return existing.Id == command.Id; });
		if (it != m_Commands.end())
			*it = std::move(command);
		else
			m_Commands.push_back(std::move(command));
	}

	void EditorCommandPalette::RegisterWindow(std::string id, std::string title,
		std::function<void()> openCallback)
	{
		EditorCommandDescriptor desc;
		desc.Id = std::move(id);
		desc.Title = std::move(title);
		desc.Category = "Window";
		desc.Execute = std::move(openCallback);
		auto it = std::find_if(m_Windows.begin(), m_Windows.end(),
			[&](const EditorCommandDescriptor& existing) { return existing.Id == desc.Id; });
		if (it != m_Windows.end())
			*it = std::move(desc);
		else
			m_Windows.push_back(std::move(desc));
	}

	void EditorCommandPalette::RecordRecent(const std::string& itemId)
	{
		if (itemId.empty())
			return;
		m_RecentIds.erase(std::remove(m_RecentIds.begin(), m_RecentIds.end(), itemId), m_RecentIds.end());
		m_RecentIds.insert(m_RecentIds.begin(), itemId);
		if (m_RecentIds.size() > 24)
			m_RecentIds.resize(24);
	}

	int EditorCommandPalette::RecentBoost(const std::string& itemId) const
	{
		for (size_t i = 0; i < m_RecentIds.size(); ++i)
		{
			if (m_RecentIds[i] == itemId)
				return static_cast<int>(24 - i) * 4;
		}
		return 0;
	}

	int EditorCommandPalette::ScoreMatch(std::string_view haystack, std::string_view needle) const
	{
		if (needle.empty())
			return 10;
		const std::string h = ToLowerAscii(haystack);
		const std::string n = ToLowerAscii(needle);
		if (h == n)
			return 1000;
		const size_t pos = h.find(n);
		if (pos != std::string::npos)
		{
			int score = 600 - static_cast<int>(std::min<size_t>(pos, 200));
			if (pos == 0 || h[pos - 1] == '/' || h[pos - 1] == '_' || h[pos - 1] == ' ')
				score += 150;
			return score;
		}
		// Ordered subsequence fuzzy match
		size_t hi = 0;
		int consecutive = 0;
		int score = 100;
		for (char nc : n)
		{
			const size_t found = h.find(nc, hi);
			if (found == std::string::npos)
				return 0;
			if (found == hi)
				++consecutive;
			else
				consecutive = 0;
			score += 12 + consecutive * 8;
			hi = found + 1;
		}
		return score;
	}

	std::string EditorCommandPalette::BuildEntityHierarchyPath(const Scene& scene, UUID entityId)
	{
		std::vector<std::string> segments;
		std::unordered_set<uint64_t> visited;
		UUID current = entityId;
		Scene& mutableScene = const_cast<Scene&>(scene);
		while (static_cast<uint64_t>(current) != 0 && visited.insert(static_cast<uint64_t>(current)).second)
		{
			Entity entity = mutableScene.FindEntityByUUID(current);
			if (!entity)
				break;
			std::string name = entity.HasComponent<Tag>() ? entity.GetComponent<Tag>()._Tag : "Entity";
			if (name.empty())
				name = "Entity";
			segments.push_back(std::move(name));
			Entity parent = mutableScene.GetParent(entity);
			current = parent ? parent.GetUUID() : UUID(0);
		}
		std::reverse(segments.begin(), segments.end());
		std::string result;
		for (size_t i = 0; i < segments.size(); ++i)
		{
			if (i > 0)
				result += '/';
			result += segments[i];
		}
		return result;
	}

	std::vector<CommandPaletteResult> EditorCommandPalette::Query(
		std::string_view rawQuery,
		const CommandPaletteQueryContext& context,
		size_t maxResults) const
	{
		const std::string_view trimmed = TrimAscii(rawQuery);
		bool commandsOnly = false;
		bool missingOnly = false;
		std::string typeFilter;
		std::string tagFilter;
		std::string_view needle = trimmed;

		if (!trimmed.empty() && trimmed.front() == '>')
		{
			commandsOnly = true;
			needle = TrimAscii(trimmed.substr(1));
		}
		else if (trimmed.size() >= 8 && ToLowerAscii(trimmed.substr(0, 8)) == "missing:")
		{
			missingOnly = true;
			needle = TrimAscii(trimmed.substr(8));
		}
		else if (trimmed.size() >= 2 && ToLowerAscii(trimmed.substr(0, 2)) == "t:")
		{
			const size_t space = trimmed.find(' ');
			if (space == std::string_view::npos)
			{
				typeFilter = ToLowerAscii(trimmed.substr(2));
				needle = {};
			}
			else
			{
				typeFilter = ToLowerAscii(trimmed.substr(2, space - 2));
				needle = TrimAscii(trimmed.substr(space + 1));
			}
		}
		else if (trimmed.size() >= 4 && ToLowerAscii(trimmed.substr(0, 4)) == "tag:")
		{
			const size_t space = trimmed.find(' ');
			if (space == std::string_view::npos)
			{
				tagFilter = ToLowerAscii(trimmed.substr(4));
				needle = {};
			}
			else
			{
				tagFilter = ToLowerAscii(trimmed.substr(4, space - 4));
				needle = TrimAscii(trimmed.substr(space + 1));
			}
		}

		std::vector<CommandPaletteResult> results;

		auto emitCommandList = [&](const std::vector<EditorCommandDescriptor>& list, CommandPaletteItemKind kind)
		{
			for (const auto& cmd : list)
			{
				int score = std::max(ScoreMatch(cmd.Title, needle), ScoreMatch(cmd.Id, needle));
				if (score <= 0 && !needle.empty())
					continue;
				CommandPaletteResult item;
				item.Kind = kind;
				item.Id = cmd.Id;
				item.Title = cmd.Title;
				item.Subtitle = cmd.Category;
				item.ShortcutHint = cmd.ShortcutHint;
				if (cmd.CanExecute)
				{
					std::string reason;
					item.Executable = cmd.CanExecute(reason);
					item.DisabledReason = std::move(reason);
				}
				item.Score = score + RecentBoost(cmd.Id) + (commandsOnly ? 100 : 0);
				results.push_back(std::move(item));
			}
		};

		if (commandsOnly)
		{
			emitCommandList(m_Commands, CommandPaletteItemKind::Command);
			emitCommandList(m_Windows, CommandPaletteItemKind::Window);
		}
		else
		{
			if (!missingOnly && typeFilter.empty() && tagFilter.empty())
			{
				emitCommandList(m_Commands, CommandPaletteItemKind::Command);
				emitCommandList(m_Windows, CommandPaletteItemKind::Window);
			}

			// Search scene entities
			if (context.ActiveScene)
			{
				Scene& mutableScene = const_cast<Scene&>(*context.ActiveScene);
				const auto& descriptors = ComponentRegistry::Get().GetDescriptors();
				for (UUID uuid : context.ActiveScene->GetEntityOrder())
				{
					Entity entity = mutableScene.FindEntityByUUID(uuid);
					if (!entity)
						continue;

					const std::string hierarchyPath = BuildEntityHierarchyPath(*context.ActiveScene, uuid);
					const std::string name = entity.HasComponent<Tag>() ? entity.GetComponent<Tag>()._Tag : "Entity";

					if (missingOnly)
					{
						if (!context.Assets)
							continue;
						for (const auto& desc : descriptors)
						{
							if (!desc.Has || !desc.Has(entity))
								continue;
							for (const auto& prop : desc.Properties)
							{
								if (!prop.AssetReference || !prop.Get)
									continue;
								const PropertyValue val = prop.Get(entity);
								if (const auto* h = std::get_if<uint64_t>(&val))
								{
									if (*h == 0)
										continue;
									const AssetHandle handle(*h);
									const AssetMetadata* meta = context.Assets->GetMetadata(handle);
									if (!meta || meta->IsMissing)
									{
										const std::string itemId = "missing:entity:" + std::to_string(static_cast<uint64_t>(uuid)) + ":" + desc.StableName + "." + prop.StableName;
										const std::string subtitle = hierarchyPath + " -> " + desc.DisplayName + "." + prop.DisplayName;
										int score = ScoreMatch(subtitle, needle);
										if (score > 0 || needle.empty())
										{
											CommandPaletteResult item;
											item.Kind = CommandPaletteItemKind::MissingReference;
											item.Id = itemId;
											item.Title = name + " (Missing " + prop.DisplayName + ")";
											item.Subtitle = subtitle;
											item.EntityId = uuid;
											item.Asset = handle;
											item.Score = score + 200;
											results.push_back(std::move(item));
										}
									}
								}
							}
						}
						continue;
					}

					if (!tagFilter.empty())
					{
						if (!entity.HasComponent<EntityMetadata>())
							continue;
						const std::string entityTag = ToLowerAscii(entity.GetComponent<EntityMetadata>().GameplayTag);
						if (entityTag.find(tagFilter) == std::string::npos)
							continue;
					}

					if (!typeFilter.empty())
					{
						bool hasMatchingComponent = false;
						for (const auto& desc : descriptors)
						{
							if (!desc.Has || !desc.Has(entity))
								continue;
							if (ToLowerAscii(desc.StableName).find(typeFilter) != std::string::npos ||
								ToLowerAscii(desc.DisplayName).find(typeFilter) != std::string::npos)
							{
								hasMatchingComponent = true;
								break;
							}
						}
						if (!hasMatchingComponent)
							continue;
					}

					const int score = std::max(ScoreMatch(name, needle), ScoreMatch(hierarchyPath, needle));
					if (score <= 0 && !needle.empty())
						continue;

					CommandPaletteResult item;
					item.Kind = CommandPaletteItemKind::Entity;
					item.Id = "entity:" + std::to_string(static_cast<uint64_t>(uuid));
					item.Title = name;
					item.Subtitle = hierarchyPath;
					item.EntityId = uuid;
					item.Score = score + RecentBoost(item.Id) + 50;
					results.push_back(std::move(item));
				}
			}

			// Search project assets
			if (context.Assets && tagFilter.empty())
			{
				for (const auto& [handle, meta] : context.Assets->GetAssets())
				{
					if (static_cast<uint64_t>(handle) == 0)
						continue;
					if (missingOnly)
					{
						if (!meta.IsMissing)
							continue;
					}
					else if (meta.IsMissing)
					{
						continue;
					}

					const std::string typeStr = AssetTypeToString(meta.Type);
					if (!typeFilter.empty() && ToLowerAscii(typeStr).find(typeFilter) == std::string::npos)
						continue;

					const std::string relPath = PathToUtf8String(meta.FilePath);
					const std::string filename = PathToUtf8String(meta.FilePath.filename());
					const int score = std::max(ScoreMatch(filename, needle), ScoreMatch(relPath, needle));
					if (score <= 0 && !needle.empty())
						continue;

					CommandPaletteResult item;
					item.Kind = missingOnly ? CommandPaletteItemKind::MissingReference : CommandPaletteItemKind::Asset;
					item.Id = "asset:" + std::to_string(static_cast<uint64_t>(handle));
					item.Title = filename;
					item.Subtitle = relPath + " [" + typeStr + "]";
					item.Asset = handle;
					item.AssetKind = meta.Type;
					item.Score = score + RecentBoost(item.Id);
					results.push_back(std::move(item));
				}
			}
		}

		std::stable_sort(results.begin(), results.end(),
			[](const CommandPaletteResult& a, const CommandPaletteResult& b)
			{
				if (a.Score != b.Score)
					return a.Score > b.Score;
				return a.Subtitle < b.Subtitle;
			});

		if (results.size() > maxResults)
			results.resize(maxResults);
		return results;
	}

	bool EditorCommandPalette::ExecuteCommand(const std::string& commandId, std::string& outError)
	{
		outError.clear();
		auto tryExecute = [&](const std::vector<EditorCommandDescriptor>& list) -> int
		{
			for (const auto& cmd : list)
			{
				if (cmd.Id != commandId)
					continue;
				if (cmd.CanExecute)
				{
					std::string reason;
					if (!cmd.CanExecute(reason))
					{
						outError = reason.empty() ? "Command is unavailable in the current context." : reason;
						return -1;
					}
				}
				if (cmd.Execute)
				{
					RecordRecent(cmd.Id);
					cmd.Execute();
				}
				return 1;
			}
			return 0;
		};

		int status = tryExecute(m_Commands);
		if (status == 0)
			status = tryExecute(m_Windows);
		if (status == 0)
			outError = "Command not found: " + commandId;
		return status == 1;
	}

}
