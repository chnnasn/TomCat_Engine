#pragma once

#include "AssetDatabase.h"
#include "AssetScanSnapshot.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace TomCat {

	class AssetRegistry;

	enum class AssetFileChangeKind : uint8_t
	{
		Added = 0,
		Modified,
		Removed
	};

	struct AssetImportCoordinatorOptions
	{
		std::chrono::milliseconds PollInterval{ 250 };
		std::chrono::milliseconds Debounce{ 120 };
		// Normal polls hash only timestamp/size candidates. Budgeted background
		// verification continuously confirms content hashes without periodic spikes.
		std::chrono::milliseconds ContentVerificationInterval{ 30000 };
		size_t ContentVerificationBatchFiles = 32;
		uint64_t ContentVerificationBatchBytes = 8ULL * 1024ULL * 1024ULL;
		std::chrono::milliseconds MainThreadPublishBudget{ 4 };
		// File changes applied per PumpMainThread. A burst (branch switch, large
		// copy) is spread across frames instead of one long registry refresh.
		size_t MaximumChangesPerPump = 256;
		std::string Platform = "editor";
		std::string Backend = "opengl";
	};

	struct BackgroundVerificationProgress
	{
		uint64_t TotalFiles = 0;
		uint64_t VerifiedFiles = 0;
		bool AllVerified = true;
		bool LastScanSucceeded = true;
		uint64_t CompletedScanSequence = 0;
		uint64_t SucceededScanSequence = 0;
	};

	// Delivered only by PumpMainThread. Heavy file hashing and importing remain off
	// the main thread, while registry/GPU-facing publication stays deterministic.
	struct AssetImportEvent
	{
		uint64_t Revision = 0;
		AssetFileChangeKind Change = AssetFileChangeKind::Modified;
		std::filesystem::path FilePath;
		AssetHandle Handle = AssetHandle(0);
		bool IsDependency = false;
		bool ContentUnchanged = false;
		AssetLoadResult Result;
	};

	class AssetImportCoordinator final
	{
	public:
		using Callback = std::function<void(const AssetImportEvent&)>;

		AssetImportCoordinator() = default;
		~AssetImportCoordinator();
		AssetImportCoordinator(const AssetImportCoordinator&) = delete;
		AssetImportCoordinator& operator=(const AssetImportCoordinator&) = delete;

		[[nodiscard]] bool Initialize(AssetRegistry& registry,
			AssetDatabase& database, const std::filesystem::path& assetRoot,
			AssetImportCoordinatorOptions options = {},
			AssetScanManifest* sharedManifest = nullptr,
			const std::filesystem::path& libraryDirectory = {});
		[[nodiscard]] bool Start();
		// Stop/Shutdown and PumpMainThread belong to the Initialize owner thread.
		// RequestScan and GetPendingImportCount are safe for observer threads.
		void Stop();
		void Shutdown();

		// Forces an immediate content-hash pass and returns the scan sequence number.
		// Callers can wait until GetCompletedScanSequence() >= returned sequence.
		// Pass flushDebounce=true (e.g. Play start) to flush debounced changes immediately.
		uint64_t RequestScan(bool flushDebounce = false);
		[[nodiscard]] uint64_t GetCompletedScanSequence() const noexcept
		{
			return m_CompletedScanSequence.load(std::memory_order_acquire);
		}
		[[nodiscard]] uint64_t GetSucceededScanSequence() const noexcept
		{
			return m_SucceededScanSequence.load(std::memory_order_acquire);
		}
		[[nodiscard]] bool GetLastScanSucceeded() const noexcept
		{
			return m_LastScanSucceeded.load(std::memory_order_acquire);
		}
		[[nodiscard]] BackgroundVerificationProgress GetBackgroundVerificationProgress() const;
		[[nodiscard]] AssetWatcherMetrics GetLastMetrics() const;
		[[nodiscard]] bool RequestReimport(AssetHandle handle);
		[[nodiscard]] size_t PumpMainThread(const Callback& callback = {});
		void CancelPendingImports();
		// Main thread only. Cancels and drops the jobs of these handles without
		// waiting; unrelated imports keep running.
		void CancelImportsFor(const std::unordered_set<AssetHandle>& handles);
		[[nodiscard]] bool HasPendingImportsFor(
			const std::unordered_set<AssetHandle>& handles) const;
		[[nodiscard]] std::optional<std::string> GetLastImportError(
			AssetHandle handle) const;
		void ClearImportError(AssetHandle handle);

		[[nodiscard]] bool IsInitialized() const noexcept
		{
			return m_Initialized.load(std::memory_order_acquire);
		}
		[[nodiscard]] bool IsRunning() const noexcept
		{
			return m_Running.load(std::memory_order_acquire);
		}
		[[nodiscard]] size_t GetPendingImportCount() const;

	private:
		using Clock = std::chrono::steady_clock;

		struct FileState
		{
			std::filesystem::path RelativePath;
			std::string ContentHash;
			uintmax_t FileSize = 0;
			std::filesystem::file_time_type WriteTime{};
			bool ContentVerified = false;
		};

		struct PendingChange
		{
			AssetFileChangeKind Kind = AssetFileChangeKind::Modified;
			std::filesystem::path RelativePath;
			Clock::time_point LastObserved{};
		};

		struct ReadyChange
		{
			AssetFileChangeKind Kind = AssetFileChangeKind::Modified;
			std::filesystem::path RelativePath;
		};

		struct PendingImport
		{
			uint64_t Revision = 0;
			AssetFileChangeKind Change = AssetFileChangeKind::Modified;
			std::filesystem::path RelativePath;
			AssetHandle Handle = AssetHandle(0);
			bool IsDependency = false;
		};

		struct ImportJob
		{
			uint64_t Revision = 0;
			AssetFileChangeKind Change = AssetFileChangeKind::Modified;
			std::filesystem::path RelativePath;
			AssetHandle Handle = AssetHandle(0);
			bool IsDependency = false;
			bool Superseded = false;
			uint32_t StalePublicationRetries = 0;
			std::optional<PendingImport> Replacement;
			std::shared_ptr<AssetLoadCancellation> Cancellation;
			std::future<AssetLoadResult> Future;
		};

		using FileSnapshot = std::unordered_map<std::string, FileState>;

		[[nodiscard]] bool BuildSnapshot(FileSnapshot& snapshot,
			const FileSnapshot* baseline = nullptr,
			bool verifyAllContent = true,
			size_t* verifyBatchFilesBudget = nullptr,
			uint64_t* verifyBatchBytesBudget = nullptr,
			std::string* verificationCursor = nullptr) const;
		void PersistScanSnapshotLocked() const;
		void WatcherMain();
		void ObserveSnapshot(FileSnapshot snapshot, Clock::time_point now,
			bool flushImmediately = false);
		void QueueChange(const std::string& key, const FileState& state,
			AssetFileChangeKind kind, Clock::time_point now);
		void PublishDebounced(Clock::time_point now, bool flushAll = false);
		std::vector<ReadyChange> DrainReadyChanges();
		size_t ProcessChanges(std::vector<ReadyChange> changes,
			const Callback& callback, bool dependenciesPrepared = false);
		size_t PublishCompletedJobs(const Callback& callback);
		void SupersedeAffectedJobs(const std::unordered_set<AssetHandle>& handles);
		void CancelAndWaitJobs();

	private:
		AssetRegistry* m_Registry = nullptr;
		AssetDatabase* m_Database = nullptr;
		std::filesystem::path m_AssetRoot;
		std::filesystem::path m_LibraryDirectory;
		AssetImportCoordinatorOptions m_Options;
		std::thread::id m_MainThread;

		mutable std::mutex m_WatcherMutex;
		std::condition_variable m_WatcherWake;
		FileSnapshot m_Snapshot;
		std::unordered_map<std::string, PendingChange> m_DebouncedChanges;
		std::deque<ReadyChange> m_ReadyChanges;
		uint64_t m_ScanRequest = 0;
		bool m_FlushRequested = false;
		std::atomic_uint64_t m_CompletedScanSequence = 0;
		std::atomic_uint64_t m_SucceededScanSequence = 0;
		std::atomic_bool m_LastScanSucceeded = true;
		std::atomic_uint64_t m_VerifiedFilesCount = 0;
		std::atomic_uint64_t m_TotalFilesCount = 0;
		AssetWatcherMetrics m_LastMetrics;
		bool m_SnapshotDirty = false;
		std::atomic_bool m_StopRequested = false;
		std::atomic_bool m_Initialized = false;
		std::thread m_Watcher;
		std::atomic_bool m_Running = false;

		std::vector<ImportJob> m_Jobs;
		std::future<std::shared_ptr<AssetDatabase::PreparedDependencyRefresh>> m_DependencyRefresh;
		std::vector<ReadyChange> m_ProcessingChanges;
		std::unordered_map<std::string, std::optional<AssetMetadata>> m_BeforeRefresh;
		std::unordered_set<AssetHandle> m_DependencyRefreshHandles;
		std::atomic_bool m_DependencyWorkPending = false;
		std::unordered_map<AssetHandle, std::string> m_LastPublishedArtifactKeys;
		std::unordered_map<AssetHandle, std::string> m_LastImportErrors;
		// External files (textures, .mtl) each imported Mesh read, as FileKey
		// absolute paths, recorded from its last successful import. A
		// source change reimports only the Meshes that read it; Meshes without a
		// record yet keep the conservative reimport-on-any-change behaviour.
		std::unordered_map<AssetHandle, std::vector<std::string>> m_MeshInputs;
		uint64_t m_MeshReimportsSkipped = 0;
	public:
		[[nodiscard]] uint64_t GetMeshReimportsSkipped() const noexcept { return m_MeshReimportsSkipped; }
		// Debounced changes waiting for a main-thread pump.
		[[nodiscard]] size_t GetReadyChangeCount() const;
	private:
		std::atomic_size_t m_JobCount = 0;
		uint64_t m_Revision = 0;
	};

}
