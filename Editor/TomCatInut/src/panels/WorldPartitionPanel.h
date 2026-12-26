#pragma once

#include "TomCat/Scene/OpenWorldToolchain.h"

#include <glm/glm.hpp>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace TomCat {

	class Scene;

	class WorldPartitionPanel
	{
	public:
		WorldPartitionPanel();

		bool RebuildPlacement(Scene& scene,AssetHandle sceneID,std::string& message);
		void SetProjectRoot(const std::filesystem::path& projectRoot);
		void OnImGuiRender(bool* open, Scene* scene, const glm::vec3& cameraWorldPos, bool isPlayMode);

		WorldManifest& GetManifest() { return m_Manifest; }
		WorldPartitionSnapshot& GetSnapshot() { return m_Snapshot; }

	private:
		void SyncSnapshotFromManifest(Scene* scene = nullptr, const glm::vec3* cameraWorldPos = nullptr);

		std::filesystem::path m_ProjectRoot;
		WorldManifest m_Manifest;
		std::filesystem::file_time_type m_Baseline{};
		bool m_HasBaseline=false, m_ManifestReadable=true;
		WorldPartitionSnapshot m_Snapshot;
		BatchHlodBuildReport m_LastHlodReport;
		std::unordered_map<uint64_t, HlodClusterResult> m_HlodCache;

		bool m_AutoFollowCamera = true;
		bool m_FilterFailedOnly = false, m_MissingOnly = false;
		glm::vec2 m_PanOffset{ 0.0f, 0.0f };
		float m_Zoom = 44.0f; // pixels per cell
		int m_SelectedCellIndex = 0;
		std::string m_StatusMessage;
	};

} // namespace TomCat
