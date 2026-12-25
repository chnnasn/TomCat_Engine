#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Scene/Scene.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace TomCat {

	class AssetRegistry;

	enum class CommandPaletteItemKind : uint8_t
	{
		Command = 0,
		Asset,
		Entity,
		Window,
		MissingReference
	};

	struct EditorCommandDescriptor
	{
		std::string Id;
		std::string Title;
		std::string Category;
		std::string ShortcutHint;
		std::function<bool(std::string& reason)> CanExecute;
		std::function<void()> Execute;
	};

	struct CommandPaletteResult
	{
		CommandPaletteItemKind Kind = CommandPaletteItemKind::Command;
		std::string Id;
		std::string Title;
		std::string Subtitle;
		std::string ShortcutHint;
		int Score = 0;
		bool Executable = true;
		std::string DisabledReason;
		AssetHandle Asset{ 0 };
		AssetType AssetKind = AssetType::None;
		UUID EntityId{ 0 };
	};

	struct CommandPaletteQueryContext
	{
		const Scene* ActiveScene = nullptr;
		const AssetRegistry* Assets = nullptr;
		bool HasProject = false;
	};

	// Unified search and command palette registry (E1). Purely data/query driven
	// so both the desktop ImGui modal and native unit tests share the same logic.
	class EditorCommandPalette final
	{
	public:
		void ClearCommands();
		void RegisterCommand(EditorCommandDescriptor command);
		void RegisterWindow(std::string id, std::string title, std::function<void()> openCallback);

		// Searches registered commands, windows, scene entities (with full hierarchy
		// path), and project assets. Supports prefixes:
		//   ">..."        commands only
		//   "t:Type"      entities having a component matching Type, or assets of Type
		//   "tag:Name"    entities whose GameplayTag matches Name
		//   "missing:"    missing assets or entities referencing missing assets
		[[nodiscard]] std::vector<CommandPaletteResult> Query(
			std::string_view rawQuery,
			const CommandPaletteQueryContext& context,
			size_t maxResults = 64) const;

		// Re-validates context/target immediately before executing a command item.
		bool ExecuteCommand(const std::string& commandId, std::string& outError);

		void RecordRecent(const std::string& itemId);
		void ClearRecent() { m_RecentIds.clear(); }
		[[nodiscard]] const std::vector<std::string>& GetRecentIds() const { return m_RecentIds; }

		[[nodiscard]] static std::string BuildEntityHierarchyPath(const Scene& scene, UUID entityId);

	private:
		int ScoreMatch(std::string_view haystack, std::string_view needle) const;
		int RecentBoost(const std::string& itemId) const;

		std::vector<EditorCommandDescriptor> m_Commands;
		std::vector<EditorCommandDescriptor> m_Windows;
		std::vector<std::string> m_RecentIds;
	};

}
