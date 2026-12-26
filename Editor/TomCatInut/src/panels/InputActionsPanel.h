#pragma once
#include "TomCat/Core/InputActionAsset.h"
#include <map>
#include <optional>

namespace TomCat {
	class InputActionsPanel
	{
	public:
		void SetProjectRoot(const std::filesystem::path& root);
		void Open(const std::filesystem::path& path, uint64_t handle);
		void OnImGuiRender(bool* open, double currentTime);
		bool Capturing() const;
		void Cancel() { m_Session.Cancel(); }

	private:
		struct Draft
		{
			InputActionAsset Asset;
			std::vector<InputActionAsset> Undo, Redo;
			std::optional<std::string> Baseline;
			bool Dirty = false, Blocked = false;
		};
		struct Document
		{
			std::filesystem::path Path, OverridePath;
			Draft Project, Player;
			InputPlayerOverrideSet Overrides;
			bool Preview = false, Editing = false;
			int Map = 0, Action = 0, Binding = 0, Pane = 0;
			std::string Status;
			Draft& Current() { return Preview ? Player : Project; }
		};
		void Load(Document& doc);
		void Save(Document& doc);
		void SyncOverrides(Document& doc);
		std::filesystem::path m_Root;
		std::map<uint64_t, Document> m_Documents;
		uint64_t m_Active = 0;
		InputDeviceTracker m_Tracker;
		InteractiveRebindSession m_Session;
	};
}
