#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace TomCat {

	inline constexpr uint32_t AssetScanSnapshotSchemaVersion = 1;
	inline constexpr uint32_t AssetScanSnapshotCacheVersion = 1;

	struct AssetScanFileEntry
	{
		std::filesystem::path AbsolutePath;
		std::filesystem::path RelativePath;
		uint64_t FileSize = 0;
		int64_t WriteTimeTicks = 0;
		std::filesystem::file_time_type WriteTime{};
		std::string ContentSHA256;
		bool ContentVerified = false;
		bool StatChanged = true;
		bool IsMetaFile = false;
	};

	struct AssetRegistryMetrics
	{
		double ScanMs = 0.0;
		double MetaReadMs = 0.0;
		uint64_t TotalFiles = 0;
		uint64_t MetaFilesParsed = 0;
		uint64_t MetaCacheHits = 0;
		uint64_t MetaFilesWritten = 0;
		bool ReusedSharedManifest = false;
	};

	struct AssetDatabaseMetrics
	{
		double LoadCacheMs = 0.0;
		double DependencySyncMs = 0.0;
		uint64_t BytesRead = 0;
		uint64_t AssetsParsed = 0;
		uint64_t CacheHits = 0;
		uint64_t CacheMisses = 0;
		uint64_t UnverifiedEntries = 0;
	};

	struct AssetWatcherMetrics
	{
		double InitMs = 0.0;
		uint64_t FilesHashed = 0;
		uint64_t BytesHashed = 0;
		uint64_t SnapshotReusedFiles = 0;
		uint64_t BackgroundVerifiedFiles = 0;
		uint64_t BackgroundTotalFiles = 0;
	};

	struct ProjectOpenMetrics
	{
		double CloseOldProjectMs = 0.0;
		double WaitBackgroundTasksMs = 0.0;
		double ProjectConfigAndModulesMs = 0.0;
		uint64_t ModuleCount = 0;
		AssetRegistryMetrics Registry;
		AssetDatabaseMetrics Database;
		AssetWatcherMetrics Watcher;
		double ScriptConfigMs = 0.0;
		double ScriptSdkCheckMs = 0.0;
		double ScriptSourceCheckMs = 0.0;
		double ScriptRuntimeInitMs = 0.0;
		double StartupSceneMs = 0.0;
		double StartupSceneParseMs = 0.0;
		double StartupPrefabRefreshMs = 0.0;
		double TotalToEditableMs = 0.0;
		double TotalToBackgroundVerifiedMs = 0.0;
		double LongestMainThreadPauseMs = 0.0;
		// Time from the open request until it returned to the caller, and the
		// main-thread commit slices (asset/project commit, script configuration).
		double FirstResponseMs = 0.0;
		double CommitSliceMs = 0.0;
		double ScriptSliceMs = 0.0;
	};

	// Shared single-pass directory scan + persisted file stat/hash snapshot reused
	// across AssetRegistry, AssetDatabase, and AssetImportCoordinator during open.
	struct AssetScanManifest
	{
		std::filesystem::path AssetRoot;
		std::filesystem::path LibraryRoot;
		std::unordered_map<std::string, AssetScanFileEntry> Entries;
		uint64_t TotalFiles = 0;
		uint64_t MetaFiles = 0;
		uint64_t StatChangedFiles = 0;
		uint64_t SnapshotMatchedFiles = 0;
		uint64_t HashedFiles = 0;
		uint64_t HashedBytes = 0;
		double ScanMs = 0.0;
		bool Complete = false;
		bool SnapshotLoaded = false;
		bool SnapshotValid = false;
		mutable std::mutex HashMutex;

		[[nodiscard]] static std::string MakeFileKey(const std::filesystem::path& relativePath);
		[[nodiscard]] static bool IsValidSHA256Hex(std::string_view value) noexcept;
		[[nodiscard]] static int64_t FileWriteTimeToTicks(std::filesystem::file_time_type time) noexcept;

		// Finds or memoizes a verified SHA-256 hash for an entry in this manifest so
		// multiple subsystems never hash the same file version twice during one open.
		void RecordVerifiedHash(const std::filesystem::path& relativePath,
			uint64_t fileSize, int64_t writeTimeTicks, const std::string& sha256,
			uint64_t bytesRead = 0);
		[[nodiscard]] bool TryGetEntry(const std::filesystem::path& relativePath,
			AssetScanFileEntry& outEntry) const;
	};

	class AssetScanSnapshotCodec final
	{
	public:
		struct PersistedFileState
		{
			std::string RelativePath;
			uint64_t FileSize = 0;
			int64_t WriteTimeTicks = 0;
			std::string ContentSHA256;
		};

		using PersistedMap = std::unordered_map<std::string, PersistedFileState>;

		[[nodiscard]] static std::filesystem::path GetSnapshotPath(
			const std::filesystem::path& libraryDirectory);

		[[nodiscard]] static bool Load(const std::filesystem::path& libraryDirectory,
			PersistedMap& outEntries);

		[[nodiscard]] static bool Save(const std::filesystem::path& libraryDirectory,
			const std::unordered_map<std::string, AssetScanFileEntry>& entries);

		[[nodiscard]] static bool SavePersisted(const std::filesystem::path& libraryDirectory,
			const PersistedMap& entries);

		// Performs one unified walk of assetRoot and matches against Library/AssetScanSnapshot.yaml.
		// Stat-matched files carry forward their persisted SHA-256 with ContentVerified=false so
		// startup stays fast while background verification confirms real bytes.
		[[nodiscard]] static bool BuildSharedManifest(
			const std::filesystem::path& assetRoot,
			const std::filesystem::path& libraryRoot,
			AssetScanManifest& outManifest,
			const std::function<bool()>& cancellationRequested = {},
			const std::function<void(uint64_t processed)>& progressCallback = {});
	};

}
