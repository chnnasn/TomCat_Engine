#pragma once

#include "TomCat/Scene/OpenWorldToolchain.h"

#include <filesystem>
#include <string>
#include <unordered_set>

namespace TomCat {

	class WorldPartitionPanel
	{
	public:
		WorldPartitionPanel();

		void SetProjectRoot(const std::filesystem::path& projectRoot);
		void OnImGuiRender(bool* open, bool isPlayMode);

		WorldManifest& GetManifest() { return m_Manifest; }
		WorldPartitionSnapshot& GetSnapshot() { return m_Snapshot; }

	private:
		void SyncSnapshotFromManifest();

		std::filesystem::path m_ProjectRoot;
		WorldManifest m_Manifest;
		WorldPartitionSnapshot m_Snapshot;
		BatchHlodBuildReport m_LastHlodReport;

		bool m_FilterFailedOnly = false;
		glm::vec2 m_PanOffset{ 0.0f, 0.0f };
		float m_Zoom = 44.0f; // pixels per cell
		int m_SelectedCellIndex = 0;
		std::string m_StatusMessage;
	};

} // namespace TomCat
