#pragma once

#include "TomCat/Core/InputActionAsset.h"

#include <filesystem>
#include <string>

namespace TomCat {

	class InputActionsPanel
	{
	public:
		InputActionsPanel();

		void SetProjectRoot(const std::filesystem::path& projectRoot);
		void OnImGuiRender(bool* open, double currentTime);

		InputActionAsset& GetAsset() { return m_Asset; }
		const InputActionAsset& GetAsset() const { return m_Asset; }

	private:
		void EnsureLoaded();
		bool SaveAsset();
		bool SaveOverrides();

		std::filesystem::path m_ProjectRoot;
		std::filesystem::path m_AssetPath;
		std::filesystem::path m_OverridePath;
		bool m_Loaded = false;

		InputActionAsset m_DefaultAsset;
		InputActionAsset m_Asset;
		InputPlayerOverrideSet m_Overrides;
		InputDeviceTracker m_DeviceTracker;
		InteractiveRebindSession m_RebindSession;

		int m_SelectedMapIndex = 0;
		int m_SelectedActionIndex = 0;
		std::string m_StatusMessage;
		bool m_StatusIsError = false;
	};

} // namespace TomCat
