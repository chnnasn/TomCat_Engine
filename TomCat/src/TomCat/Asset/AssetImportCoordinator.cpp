#include "tcpch.h"
#include "AssetImportCoordinator.h"

#include "AssetRegistry.h"
#include "ContentHash.h"
#include "TomCat/Core/Log.h"
#include "TomCat/Utils/PathUtils.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <unordered_set>

namespace TomCat {

	namespace {

		constexpr uint32_t kMaximumStalePublicationRetries = 4;

		std::string FileKey(const std::filesystem::path& relativePath)
		{
			std::string key = PathToUTF8(relativePath.lexically_normal());
			std::replace(key.begin(), key.end(), '\\', '/');
#if defined(TC_PLATFORM_WINDOWS)
			std::transform(key.begin(), key.end(), key.begin(), [](unsigned char value)
			{
				return static_cast<char>(std::tolower(value));
			});
#endif
			return key;
		}

		bool IsMetadataTemporaryFile(const std::filesystem::path& path)
		{
			std::string name = PathToUTF8(path.filename());
			std::transform(name.begin(), name.end(), name.begin(), [](unsigned char value)
			{
				return static_cast<char>(std::tolower(value));
			});
			return name.find(".tcmeta.tmp-") != std::string::npos;
		}

		std::filesystem::path SourcePathForChange(
			const std::filesystem::path& relativePath)
		{
			if (!AssetRegistry::IsMetaFile(relativePath))
				return relativePath.lexically_normal();
			std::filesystem::path source = relativePath;
			source.replace_extension();
			return source.lexically_normal();
		}

		bool SameImportIdentity(const std::optional<AssetMetadata>& left,
			const std::optional<AssetMetadata>& right)
		{
			if (left.has_value() != right.has_value())
				return false;
			if (!left)
				return true;
			return left->Handle == right->Handle && left->Type == right->Type &&
				left->FilePath.lexically_normal() == right->FilePath.lexically_normal() &&
				left->ImportSettings == right->ImportSettings &&
				left->IsMissing == right->IsMissing;
		}

		AssetLoadResult CoordinatorFailure(AssetLoadStatus status,
			std::string message)
		{
			AssetLoadResult result;
			result.Status = status;
			result.Error = std::move(message);
			return result;
		}

	}

	AssetImportCoordinator::~AssetImportCoordinator()
	{
		Shutdown();
	}

	bool AssetImportCoordinator::Initialize(AssetRegistry& registry,
		AssetDatabase& database, const std::filesystem::path& assetRoot,
		AssetImportCoordinatorOptions options,
		AssetScanManifest* sharedManifest,
		const std::filesystem::path& libraryDirectory)
	{
		Shutdown();
		if (!registry.IsInitialized() || !database.IsInitialized() || assetRoot.empty())
			return false;
		const auto initStart = std::chrono::steady_clock::now();
		m_Registry = &registry;
		m_Database = &database;
		m_AssetRoot = assetRoot.lexically_normal();
		m_LibraryDirectory = libraryDirectory.empty()
			? registry.GetLibraryDirectory() : libraryDirectory.lexically_normal();
		m_Options = std::move(options);
		m_Options.PollInterval = (std::max)(m_Options.PollInterval,
			std::chrono::milliseconds(10));
		m_Options.Debounce = (std::max)(m_Options.Debounce,
			std::chrono::milliseconds(0));
		m_Options.ContentVerificationInterval = (std::max)(
			m_Options.ContentVerificationInterval, m_Options.PollInterval);
		m_MainThread = std::this_thread::get_id();
		m_LastMetrics = {};

		FileSnapshot initial;
		uint64_t verifiedCount = 0;
		if (sharedManifest && sharedManifest->Complete)
		{
			initial.reserve(sharedManifest->Entries.size());
			std::scoped_lock manifestLock(sharedManifest->HashMutex);
			for (const auto& [key, entry] : sharedManifest->Entries)
			{
				FileState state;
				state.RelativePath = entry.RelativePath;
				state.FileSize = entry.FileSize;
				state.WriteTime = entry.WriteTime;
				if (entry.ContentVerified && AssetScanManifest::IsValidSHA256Hex(entry.ContentSHA256))
				{
					state.ContentHash = entry.ContentSHA256;
					state.ContentVerified = true;
					++verifiedCount;
					++m_LastMetrics.SnapshotReusedFiles;
				}
				else if (!entry.StatChanged && AssetScanManifest::IsValidSHA256Hex(entry.ContentSHA256))
				{
					state.ContentHash = entry.ContentSHA256;
					state.ContentVerified = false;
					++m_LastMetrics.SnapshotReusedFiles;
				}
				else
				{
					state.ContentVerified = false;
				}
				initial.insert_or_assign(key, std::move(state));
			}
		}
		else
		{
			if (!BuildSnapshot(initial, nullptr, true))
			{
				m_Registry = nullptr;
				m_Database = nullptr;
				m_AssetRoot.clear();
				m_LibraryDirectory.clear();
				return false;
			}
			verifiedCount = initial.size();
			for (const auto& [key, state] : initial)
			{
				(void)key;
				++m_LastMetrics.FilesHashed;
				m_LastMetrics.BytesHashed += state.FileSize;
			}
		}

		m_LastMetrics.InitMs = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - initStart).count();
		m_LastMetrics.BackgroundTotalFiles = initial.size();
		m_LastMetrics.BackgroundVerifiedFiles = verifiedCount;
		m_TotalFilesCount.store(initial.size(), std::memory_order_release);
		m_VerifiedFilesCount.store(verifiedCount, std::memory_order_release);
		m_LastScanSucceeded.store(true, std::memory_order_release);
		{
			std::scoped_lock lock(m_WatcherMutex);
			m_Snapshot = std::move(initial);
			m_SnapshotDirty = (verifiedCount > 0 && sharedManifest == nullptr);
		}
		m_Initialized.store(true, std::memory_order_release);
		return true;
	}

	BackgroundVerificationProgress AssetImportCoordinator::GetBackgroundVerificationProgress() const
	{
		BackgroundVerificationProgress progress;
		progress.TotalFiles = m_TotalFilesCount.load(std::memory_order_acquire);
		progress.VerifiedFiles = m_VerifiedFilesCount.load(std::memory_order_acquire);
		progress.AllVerified = progress.VerifiedFiles >= progress.TotalFiles;
		progress.LastScanSucceeded = m_LastScanSucceeded.load(std::memory_order_acquire);
		progress.CompletedScanSequence = m_CompletedScanSequence.load(std::memory_order_acquire);
		progress.SucceededScanSequence = m_SucceededScanSequence.load(std::memory_order_acquire);
		return progress;
	}

	AssetWatcherMetrics AssetImportCoordinator::GetLastMetrics() const
	{
		std::scoped_lock lock(m_WatcherMutex);
		AssetWatcherMetrics copy = m_LastMetrics;
		copy.BackgroundTotalFiles = m_TotalFilesCount.load(std::memory_order_acquire);
		copy.BackgroundVerifiedFiles = m_VerifiedFilesCount.load(std::memory_order_acquire);
		return copy;
	}

	void AssetImportCoordinator::PersistScanSnapshotLocked() const
	{
		if (m_LibraryDirectory.empty() || m_Snapshot.empty())
			return;
		AssetScanSnapshotCodec::PersistedMap map;
		map.reserve(m_Snapshot.size());
		for (const auto& [key, state] : m_Snapshot)
		{
			if (!AssetScanManifest::IsValidSHA256Hex(state.ContentHash))
				continue;
			AssetScanSnapshotCodec::PersistedFileState entry;
			entry.RelativePath = PathToUTF8(state.RelativePath.lexically_normal());
			std::replace(entry.RelativePath.begin(), entry.RelativePath.end(), '\\', '/');
			entry.FileSize = static_cast<uint64_t>(state.FileSize);
			entry.WriteTimeTicks = AssetScanManifest::FileWriteTimeToTicks(state.WriteTime);
			entry.ContentSHA256 = state.ContentHash;
			map.insert_or_assign(key, std::move(entry));
		}
		if (!map.empty())
			(void)AssetScanSnapshotCodec::SavePersisted(m_LibraryDirectory, map);
	}

	bool AssetImportCoordinator::Start()
	{
		if (!IsInitialized())
			return false;
		if (IsRunning())
			return true;
		{
			std::scoped_lock lock(m_WatcherMutex);
			m_StopRequested = false;
		}
#ifdef __EMSCRIPTEN__
		// Browser authoring uses explicit imports and has no background filesystem.
		m_Running.store(true, std::memory_order_release);
		return true;
#else
		try
		{
			m_Watcher = std::thread(&AssetImportCoordinator::WatcherMain, this);
			m_Running.store(true, std::memory_order_release);
			return true;
		}
		catch (const std::exception& exception)
		{
			TC_Core_Error("Could not start asset file monitor: {0}", exception.what());
			return false;
		}
#endif
	}

	void AssetImportCoordinator::Stop()
	{
		{
			std::scoped_lock lock(m_WatcherMutex);
			m_StopRequested = true;
		}
		m_WatcherWake.notify_all();
		if (m_Watcher.joinable())
			m_Watcher.join();
		m_Running.store(false, std::memory_order_release);
		CancelAndWaitJobs();
		m_DependencyRefresh = {};
		m_ProcessingChanges.clear();
		m_BeforeRefresh.clear();
		m_DependencyRefreshHandles.clear();
		m_DependencyWorkPending.store(false, std::memory_order_release);
		{
			std::scoped_lock lock(m_WatcherMutex);
			m_DebouncedChanges.clear();
			m_ReadyChanges.clear();
		}
	}

	void AssetImportCoordinator::Shutdown()
	{
		Stop();
		m_Initialized.store(false, std::memory_order_release);
		{
			std::scoped_lock lock(m_WatcherMutex);
			if (m_SnapshotDirty)
				PersistScanSnapshotLocked();
			m_Snapshot.clear();
			m_SnapshotDirty = false;
			m_ScanRequest = 0;
			m_FlushRequested = false;
			m_CompletedScanSequence.store(0, std::memory_order_release);
			m_SucceededScanSequence.store(0, std::memory_order_release);
			m_LastScanSucceeded.store(true, std::memory_order_release);
			m_VerifiedFilesCount.store(0, std::memory_order_release);
			m_TotalFilesCount.store(0, std::memory_order_release);
			m_StopRequested = false;
		}
		m_LastPublishedArtifactKeys.clear();
		m_LastImportErrors.clear();
		m_Revision = 0;
		m_MainThread = {};
		m_AssetRoot.clear();
		m_LibraryDirectory.clear();
		m_Database = nullptr;
		m_Registry = nullptr;
	}

	uint64_t AssetImportCoordinator::RequestScan(bool flushDebounce)
	{
		uint64_t seq = 0;
		{
			std::scoped_lock lock(m_WatcherMutex);
			// Recheck while synchronized with Shutdown's queue reset. An observer
			// that raced a shutdown must not leave a scan request for a later
			// reinitialization of this coordinator instance.
			if (!m_Initialized.load(std::memory_order_acquire))
				return 0;
			seq = ++m_ScanRequest;
			if (flushDebounce)
				m_FlushRequested = true;
		}
		m_WatcherWake.notify_all();
		return seq;
	}

	bool AssetImportCoordinator::RequestReimport(AssetHandle handle)
	{
		if (!IsInitialized() || std::this_thread::get_id() != m_MainThread ||
			static_cast<uint64_t>(handle) == 0)
			return false;
		const std::optional<AssetMetadata> metadata =
			m_Database->GetMetadataSnapshot(handle);
		if (!metadata || metadata->IsMissing)
			return false;
		std::scoped_lock lock(m_WatcherMutex);
		m_ReadyChanges.push_back({ AssetFileChangeKind::Modified,
			metadata->FilePath });
		return true;
	}

	bool AssetImportCoordinator::BuildSnapshot(FileSnapshot& snapshot,
		const FileSnapshot* baseline, bool verifyAllContent,
		size_t* verifyBatchFilesBudget,
		uint64_t* verifyBatchBytesBudget,
		std::string* verificationCursor) const
	{
		snapshot.clear();
		std::error_code error;
		if (!std::filesystem::is_directory(m_AssetRoot, error) || error)
			return false;

		std::filesystem::recursive_directory_iterator iterator(m_AssetRoot,
			std::filesystem::directory_options::none, error);
		const std::filesystem::recursive_directory_iterator end;
		if (error)
			return false;

		std::vector<std::pair<std::string, std::filesystem::path>> candidatesToVerify;
		while (iterator != end)
		{
			if (m_StopRequested.load(std::memory_order_acquire))
				return false;
			const std::filesystem::path path = iterator->path();
			const std::filesystem::file_status status = iterator->symlink_status(error);
			if (error)
				return false;
			if (std::filesystem::is_regular_file(status) &&
				!std::filesystem::is_symlink(status) &&
				!IsMetadataTemporaryFile(path))
			{
				std::filesystem::path relative = path.lexically_relative(m_AssetRoot);
				if (relative.empty() || relative == "." ||
					(relative.begin() != relative.end() && *relative.begin() == ".."))
					return false;
				FileState state;
				state.RelativePath = relative.lexically_normal();
				state.FileSize = std::filesystem::file_size(path, error);
				if (error)
					return false;
				state.WriteTime = std::filesystem::last_write_time(path, error);
				if (error)
					return false;
				const std::string key = FileKey(state.RelativePath);
				const auto previous = baseline ? baseline->find(key) :
					FileSnapshot::const_iterator{};
				const bool statMatched = baseline && previous != baseline->end()
					&& previous->second.FileSize == state.FileSize
					&& previous->second.WriteTime == state.WriteTime;

				if (!verifyAllContent && statMatched && !previous->second.ContentHash.empty())
				{
					state.ContentHash = previous->second.ContentHash;
					state.ContentVerified = previous->second.ContentVerified;
					if (verifyBatchFilesBudget && verifyBatchBytesBudget)
						candidatesToVerify.emplace_back(key, path);
				}
				else if (!verifyAllContent && statMatched && previous->second.ContentHash.empty()
					&& verifyBatchFilesBudget && verifyBatchBytesBudget)
				{
					// Cold-open deferred baseline hash: queue for budgeted background hashing.
					state.ContentHash.clear();
					state.ContentVerified = false;
					candidatesToVerify.emplace_back(key, path);
				}
				else
				{
					std::string readError;
					if (!ComputeFileContentSHA256(path, state.ContentHash,
						readError, [this]()
						{
							return m_StopRequested.load(std::memory_order_acquire);
						}))
						return false;
					state.ContentVerified = true;
				}
				snapshot.insert_or_assign(key, std::move(state));
			}
			iterator.increment(error);
			if (error)
				return false;
		}

		// Budgeted background verification: prioritize unverified files first (cold/warm startup),
		// then continuously cycle across verified files using verificationCursor so same-size/same-mtime
		// content edits are caught without a periodic full-disk I/O spike.
		if (!verifyAllContent && verifyBatchFilesBudget && verifyBatchBytesBudget
			&& !candidatesToVerify.empty() && *verifyBatchFilesBudget > 0)
		{
			std::sort(candidatesToVerify.begin(), candidatesToVerify.end(),
				[](const auto& a, const auto& b) { return a.first < b.first; });

			std::vector<size_t> order;
			order.reserve(candidatesToVerify.size());
			// First pass: files not yet verified in this session (empty hash or stat-matched).
			for (size_t i = 0; i < candidatesToVerify.size(); ++i)
			{
				const auto it = snapshot.find(candidatesToVerify[i].first);
				if (it != snapshot.end() && !it->second.ContentVerified)
					order.push_back(i);
			}
			// Second pass: continuous round-robin starting after verificationCursor.
			if (order.empty() && verificationCursor)
			{
				size_t startIdx = 0;
				if (!verificationCursor->empty())
				{
					for (size_t i = 0; i < candidatesToVerify.size(); ++i)
					{
						if (candidatesToVerify[i].first > *verificationCursor)
						{
							startIdx = i;
							break;
						}
					}
				}
				for (size_t offset = 0; offset < candidatesToVerify.size(); ++offset)
					order.push_back((startIdx + offset) % candidatesToVerify.size());
			}

			size_t filesRemaining = *verifyBatchFilesBudget;
			uint64_t bytesRemaining = *verifyBatchBytesBudget;
			size_t verifiedThisBatch = 0;
			for (size_t idx : order)
			{
				if (m_StopRequested.load(std::memory_order_acquire))
					return false;
				if (filesRemaining == 0 || (verifiedThisBatch > 0 && bytesRemaining == 0))
					break;
				const auto& [key, path] = candidatesToVerify[idx];
				auto it = snapshot.find(key);
				if (it == snapshot.end())
					continue;
				std::string readError;
				std::string hash;
				if (!ComputeFileContentSHA256(path, hash, readError, [this]()
				{
					return m_StopRequested.load(std::memory_order_acquire);
				}))
					return false;
				it->second.ContentHash = std::move(hash);
				it->second.ContentVerified = true;
				++verifiedThisBatch;
				if (filesRemaining > 0) --filesRemaining;
				bytesRemaining = (it->second.FileSize >= bytesRemaining)
					? 0 : (bytesRemaining - it->second.FileSize);
				if (verificationCursor)
					*verificationCursor = key;
			}
			*verifyBatchFilesBudget = filesRemaining;
			*verifyBatchBytesBudget = bytesRemaining;
		}

		return true;
	}

	void AssetImportCoordinator::WatcherMain()
	{
		uint64_t observedRequest = 0;
		std::string verificationCursor;
		bool snapshotSavedAfterFullVerify = false;
		for (;;)
		{
			bool explicitScan = false;
			bool flushDebounce = false;
			FileSnapshot baseline;
			bool hasUnverified = false;
			{
				std::unique_lock lock(m_WatcherMutex);
				for (const auto& [k, s] : m_Snapshot)
				{
					(void)k;
					if (!s.ContentVerified) { hasUnverified = true; break; }
				}
				const auto waitDuration = hasUnverified
					? (std::min)(m_Options.PollInterval, std::chrono::milliseconds(25))
					: m_Options.PollInterval;
				m_WatcherWake.wait_for(lock, waitDuration, [&]()
				{
					return m_StopRequested || m_ScanRequest != observedRequest;
				});
				if (m_StopRequested)
					break;
				explicitScan = m_ScanRequest != observedRequest;
				observedRequest = m_ScanRequest;
				if (m_FlushRequested)
				{
					flushDebounce = true;
					m_FlushRequested = false;
				}
				baseline = m_Snapshot;
			}

			FileSnapshot snapshot;
			const Clock::time_point now = Clock::now();
			const bool verifyAllContent = explicitScan;
			size_t batchFiles = m_Options.ContentVerificationBatchFiles;
			uint64_t batchBytes = m_Options.ContentVerificationBatchBytes;
			const bool scanSucceeded = BuildSnapshot(snapshot, &baseline, verifyAllContent,
				verifyAllContent ? nullptr : &batchFiles,
				verifyAllContent ? nullptr : &batchBytes,
				verifyAllContent ? nullptr : &verificationCursor);
			m_LastScanSucceeded.store(scanSucceeded, std::memory_order_release);
			if (scanSucceeded)
			{
				uint64_t verifiedCount = 0;
				for (const auto& [k, s] : snapshot)
				{
					(void)k;
					if (s.ContentVerified) ++verifiedCount;
				}
				const uint64_t totalCount = snapshot.size();
				ObserveSnapshot(std::move(snapshot), now, flushDebounce);
				m_TotalFilesCount.store(totalCount, std::memory_order_release);
				m_VerifiedFilesCount.store(verifiedCount, std::memory_order_release);
				if (verifiedCount == totalCount && totalCount > 0 && !snapshotSavedAfterFullVerify)
				{
					std::scoped_lock lock(m_WatcherMutex);
					PersistScanSnapshotLocked();
					m_SnapshotDirty = false;
					snapshotSavedAfterFullVerify = true;
				}
			}
			else
			{
				std::scoped_lock lock(m_WatcherMutex);
				PublishDebounced(now, flushDebounce);
			}
			if (explicitScan)
			{
				if (scanSucceeded)
					m_SucceededScanSequence.store(observedRequest, std::memory_order_release);
				m_CompletedScanSequence.store(observedRequest, std::memory_order_release);
			}
		}
	}

	void AssetImportCoordinator::ObserveSnapshot(FileSnapshot snapshot,
		Clock::time_point now, bool flushImmediately)
	{
		std::scoped_lock lock(m_WatcherMutex);
		bool anyChange = false;
		for (const auto& [key, state] : snapshot)
		{
			const auto previous = m_Snapshot.find(key);
			if (previous == m_Snapshot.end())
			{
				QueueChange(key, state, AssetFileChangeKind::Added, now);
				anyChange = true;
			}
			else if (previous->second.ContentHash.empty())
			{
				// Deferred initial hash completion: only report Modified if file stat changed.
				if (previous->second.FileSize != state.FileSize
					|| previous->second.WriteTime != state.WriteTime)
				{
					QueueChange(key, state, AssetFileChangeKind::Modified, now);
					anyChange = true;
				}
			}
			else if (!state.ContentHash.empty()
				&& previous->second.ContentHash != state.ContentHash)
			{
				QueueChange(key, state, AssetFileChangeKind::Modified, now);
				anyChange = true;
			}
		}
		for (const auto& [key, state] : m_Snapshot)
		{
			if (snapshot.find(key) == snapshot.end())
			{
				QueueChange(key, state, AssetFileChangeKind::Removed, now);
				anyChange = true;
			}
		}
		if (anyChange)
			m_SnapshotDirty = true;
		m_Snapshot = std::move(snapshot);
		PublishDebounced(now, flushImmediately);
	}

	void AssetImportCoordinator::QueueChange(const std::string& key,
		const FileState& state, AssetFileChangeKind kind, Clock::time_point now)
	{
		const auto found = m_DebouncedChanges.find(key);
		if (found == m_DebouncedChanges.end())
		{
			m_DebouncedChanges.emplace(key,
				PendingChange{ kind, state.RelativePath, now });
			return;
		}

		PendingChange& pending = found->second;
		if (pending.Kind == AssetFileChangeKind::Added &&
			kind == AssetFileChangeKind::Removed)
		{
			m_DebouncedChanges.erase(found);
			return;
		}
		if (pending.Kind == AssetFileChangeKind::Removed &&
			kind == AssetFileChangeKind::Added)
			pending.Kind = AssetFileChangeKind::Modified;
		else if (pending.Kind != AssetFileChangeKind::Added)
			pending.Kind = kind;
		pending.RelativePath = state.RelativePath;
		pending.LastObserved = now;
	}

	void AssetImportCoordinator::PublishDebounced(Clock::time_point now, bool flushAll)
	{
		std::vector<std::string> publish;
		for (const auto& [key, pending] : m_DebouncedChanges)
		{
			if (flushAll || now - pending.LastObserved >= m_Options.Debounce)
				publish.push_back(key);
		}
		std::sort(publish.begin(), publish.end());
		for (const std::string& key : publish)
		{
			auto found = m_DebouncedChanges.find(key);
			if (found == m_DebouncedChanges.end())
				continue;
			m_ReadyChanges.push_back({ found->second.Kind,
				found->second.RelativePath });
			m_DebouncedChanges.erase(found);
		}
	}

	std::vector<AssetImportCoordinator::ReadyChange>
		AssetImportCoordinator::DrainReadyChanges()
	{
		std::vector<ReadyChange> changes;
		std::scoped_lock lock(m_WatcherMutex);
		const size_t limit = m_Options.MaximumChangesPerPump == 0
			? m_ReadyChanges.size()
			: std::min(m_ReadyChanges.size(), m_Options.MaximumChangesPerPump);
		changes.assign(m_ReadyChanges.begin(), m_ReadyChanges.begin() + static_cast<std::ptrdiff_t>(limit));
		m_ReadyChanges.erase(m_ReadyChanges.begin(), m_ReadyChanges.begin() + static_cast<std::ptrdiff_t>(limit));
		return changes;
	}

	size_t AssetImportCoordinator::GetReadyChangeCount() const
	{
		std::scoped_lock lock(m_WatcherMutex);
		return m_ReadyChanges.size();
	}

	size_t AssetImportCoordinator::PumpMainThread(const Callback& callback)
	{
		if (!IsInitialized() || std::this_thread::get_id() != m_MainThread)
			return 0;
		if (m_DependencyRefresh.valid()) {
			if (m_DependencyRefresh.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return 0;
			bool complete = false;
			bool committed = false;
			try { committed = m_Database->CommitDependencyRefresh(m_DependencyRefresh.get(), complete); }
			catch (const std::exception& e) { TC_Core_Warn("Dependency preparation failed: {0}", e.what()); }
			if (!committed) {
				m_DependencyRefresh = m_Database->PrepareDependencyRefreshAsync(m_DependencyRefreshHandles);
				return 0;
			}
			if (!complete) TC_Core_Warn("Some background dependencies remain unverified");
			const size_t published = ProcessChanges(std::move(m_ProcessingChanges), callback, true);
			m_BeforeRefresh.clear();
			m_DependencyRefreshHandles.clear();
			m_DependencyWorkPending.store(false, std::memory_order_release);
			return published + PublishCompletedJobs(callback);
		}
		std::vector<ReadyChange> changes = DrainReadyChanges();
		size_t published = 0;
		if (!changes.empty())
			published = ProcessChanges(std::move(changes), callback);
		if (m_DependencyRefresh.valid()) return published;
		return published + PublishCompletedJobs(callback);
	}

	size_t AssetImportCoordinator::ProcessChanges(std::vector<ReadyChange> changes,
		const Callback& callback, bool dependenciesPrepared)
	{
		const uint64_t revision = ++m_Revision;

		struct LogicalChange
		{
			std::filesystem::path SourcePath;
			bool SourceChanged = false;
			AssetFileChangeKind SourceKind = AssetFileChangeKind::Modified;
			bool MetadataChanged = false;
			AssetFileChangeKind MetadataKind = AssetFileChangeKind::Modified;
			std::optional<AssetMetadata> Before;
			std::optional<AssetMetadata> After;
		};
		std::unordered_map<std::string, LogicalChange> logicalChanges;
		for (const ReadyChange& change : changes)
		{
			const std::filesystem::path source = SourcePathForChange(change.RelativePath);
			LogicalChange& logical = logicalChanges[FileKey(source)];
			logical.SourcePath = source;
			if (AssetRegistry::IsMetaFile(change.RelativePath))
			{
				logical.MetadataChanged = true;
				logical.MetadataKind = change.Kind;
			}
			else
			{
				logical.SourceChanged = true;
				logical.SourceKind = change.Kind;
			}
		}

		std::vector<std::filesystem::path> changedPaths;
		changedPaths.reserve(changes.size());
		for (const ReadyChange& change : changes)
			changedPaths.push_back(change.RelativePath);

		for (auto& [key, logical] : logicalChanges)
		{
			(void)key;
			logical.Before = dependenciesPrepared ? m_BeforeRefresh.at(key)
				: m_Database->GetMetadataSnapshot(logical.SourcePath);
		}
		if (!dependenciesPrepared) {
			const bool forceFullFallback = !m_LastScanSucceeded.load(std::memory_order_acquire);
			const bool registryComplete = m_Database->RefreshChangedPaths(changedPaths, forceFullFallback, &m_DependencyRefreshHandles);
			if (!registryComplete)
				TC_Core_Warn("Asset monitor applied a partial registry refresh; damaged sidecars remain quarantined");
			if (!m_DependencyRefreshHandles.empty()) {
				m_BeforeRefresh.clear();
				for (const auto& [key, logical] : logicalChanges) m_BeforeRefresh.emplace(key, logical.Before);
				m_ProcessingChanges = std::move(changes);
				m_DependencyWorkPending.store(true, std::memory_order_release);
				m_DependencyRefresh = m_Database->PrepareDependencyRefreshAsync(m_DependencyRefreshHandles);
				return 0;
			}
		}
		for (auto& [key, logical] : logicalChanges)
		{
			(void)key;
			logical.After = m_Database->GetMetadataSnapshot(logical.SourcePath);
		}

		struct Candidate
		{
			AssetHandle Handle = AssetHandle(0);
			std::filesystem::path RelativePath;
			AssetFileChangeKind Change = AssetFileChangeKind::Modified;
			bool IsDependency = false;
		};
		std::unordered_map<AssetHandle, Candidate> candidates;
		std::vector<AssetImportEvent> immediate;
		std::unordered_set<AssetHandle> dependencyRoots;

		for (const auto& [key, logical] : logicalChanges)
		{
			(void)key;
			if (!logical.SourceChanged && logical.MetadataChanged &&
				SameImportIdentity(logical.Before, logical.After))
				continue;

			if (logical.Before && !logical.Before->IsMissing)
				dependencyRoots.emplace(logical.Before->Handle);
			if (logical.After && !logical.After->IsMissing)
				dependencyRoots.emplace(logical.After->Handle);

			if (logical.Before && (!logical.After || logical.After->IsMissing ||
				logical.After->Handle != logical.Before->Handle))
			{
				const std::optional<AssetMetadata> relocated =
					m_Database->GetMetadataSnapshot(logical.Before->Handle);
				if (!relocated || relocated->IsMissing)
				{
					AssetImportEvent event;
					event.Revision = revision;
					event.Change = AssetFileChangeKind::Removed;
					event.FilePath = logical.SourcePath;
					event.Handle = logical.Before->Handle;
					event.Result = CoordinatorFailure(AssetLoadStatus::NotFound,
						"asset source was removed");
					immediate.push_back(std::move(event));
				}
			}

			if (logical.After && !logical.After->IsMissing)
			{
				AssetFileChangeKind kind = AssetFileChangeKind::Modified;
				if (!logical.Before || logical.Before->IsMissing ||
					logical.Before->Handle != logical.After->Handle)
					kind = AssetFileChangeKind::Added;
				else if (logical.SourceChanged)
					kind = logical.SourceKind == AssetFileChangeKind::Removed
						? AssetFileChangeKind::Modified : logical.SourceKind;
				candidates.insert_or_assign(logical.After->Handle,
					Candidate{ logical.After->Handle, logical.After->FilePath, kind, false });
			}
			else if (!logical.Before)
			{
				AssetImportEvent event;
				event.Revision = revision;
				event.Change = logical.SourceChanged ? logical.SourceKind :
					logical.MetadataKind;
				event.FilePath = logical.SourcePath;
				event.Result = CoordinatorFailure(AssetLoadStatus::NotFound,
					"changed file has no valid asset metadata");
				immediate.push_back(std::move(event));
			}
		}

		std::unordered_set<std::string> changedSources;
		bool anySourceChange = false;
		for (const auto& change : changes)
			if (!AssetRegistry::IsMetaFile(change.RelativePath)) {
				anySourceChange = true;
				changedSources.insert(FileKey(m_AssetRoot / change.RelativePath));
			}
		if (anySourceChange) {
			for (const auto& metadata : m_Database->GetAllMetadataSnapshots()) {
				if (metadata.Type != AssetType::Mesh || metadata.IsMissing || candidates.contains(metadata.Handle)) continue;
				// Model sidecars can live in nested texture folders, so a Mesh with
				// no recorded inputs refreshes on any source change. Its content-key
				// cache avoids rebuilding unchanged inputs.
				bool affected = true;
				if (const auto inputs = m_MeshInputs.find(metadata.Handle); inputs != m_MeshInputs.end())
					affected = std::any_of(inputs->second.begin(), inputs->second.end(),
						[&](const std::string& input) { return changedSources.contains(input); });
				if (affected)
					candidates.emplace(metadata.Handle, Candidate{metadata.Handle, metadata.FilePath, AssetFileChangeKind::Modified, true});
				else
					++m_MeshReimportsSkipped;
			}
		}

		for (AssetHandle root : dependencyRoots)
		{
			for (AssetHandle dependent : m_Database->GetDependents(root, true))
			{
				if (candidates.find(dependent) != candidates.end())
					continue;
				const std::optional<AssetMetadata> metadata =
					m_Database->GetMetadataSnapshot(dependent);
				if (!metadata || metadata->IsMissing)
					continue;
				candidates.emplace(dependent, Candidate{ dependent,
					metadata->FilePath, AssetFileChangeKind::Modified, true });
			}
		}

		std::vector<Candidate> ordered;
		ordered.reserve(candidates.size());
		for (auto& [handle, candidate] : candidates)
		{
			(void)handle;
			ordered.push_back(std::move(candidate));
		}
		std::sort(ordered.begin(), ordered.end(), [](const Candidate& left,
			const Candidate& right)
		{
			if (left.IsDependency != right.IsDependency)
				return !left.IsDependency;
			return static_cast<uint64_t>(left.Handle) <
				static_cast<uint64_t>(right.Handle);
		});

		std::unordered_set<AssetHandle> affectedHandles;
		affectedHandles.reserve(ordered.size() + immediate.size());
		for (const Candidate& candidate : ordered)
			affectedHandles.emplace(candidate.Handle);
		for (const AssetImportEvent& event : immediate)
		{
			if (static_cast<uint64_t>(event.Handle) != 0)
				affectedHandles.emplace(event.Handle);
		}
		// A newer revision supersedes only work for the same logical asset. Jobs
		// for unrelated files must be allowed to finish, otherwise two overlapping
		// file-change batches can silently lose the first import.
		SupersedeAffectedJobs(affectedHandles);

		for (const Candidate& candidate : ordered)
		{
			const auto running = std::find_if(m_Jobs.begin(), m_Jobs.end(),
				[&candidate](const ImportJob& job)
				{
					return job.Handle == candidate.Handle;
				});
			if (running != m_Jobs.end())
			{
				// Keep at most one worker plus one newest request per asset. Repeated
				// saves replace this slot instead of spawning an unbounded set of
				// independent imports while a slow importer is still unwinding.
				running->Replacement = PendingImport{ revision, candidate.Change,
					candidate.RelativePath, candidate.Handle,
					candidate.IsDependency };
				continue;
			}
			AssetLoadOptions options;
			options.Platform = m_Options.Platform;
			options.Backend = m_Options.Backend;
			options.Cancellation = std::make_shared<AssetLoadCancellation>();
			options.DeferMetadataCommit = true;
			ImportJob job;
			job.Revision = revision;
			job.Change = candidate.Change;
			job.RelativePath = candidate.RelativePath;
			job.Handle = candidate.Handle;
			job.IsDependency = candidate.IsDependency;
			job.Cancellation = options.Cancellation;
			try
			{
				job.Future = m_Database->LoadArtifactAsync(candidate.Handle,
					std::move(options));
			}
			catch (const std::exception& exception)
			{
				AssetImportEvent event;
				event.Revision = revision;
				event.Change = candidate.Change;
				event.FilePath = candidate.RelativePath;
				event.Handle = candidate.Handle;
				event.IsDependency = candidate.IsDependency;
				event.Result = CoordinatorFailure(AssetLoadStatus::ImportFailed,
					std::string("could not schedule background import: ")
					+ exception.what());
				immediate.push_back(std::move(event));
				continue;
			}
			catch (...)
			{
				AssetImportEvent event;
				event.Revision = revision;
				event.Change = candidate.Change;
				event.FilePath = candidate.RelativePath;
				event.Handle = candidate.Handle;
				event.IsDependency = candidate.IsDependency;
				event.Result = CoordinatorFailure(AssetLoadStatus::ImportFailed,
					"could not schedule background import");
				immediate.push_back(std::move(event));
				continue;
			}
			m_Jobs.push_back(std::move(job));
			m_JobCount.fetch_add(1, std::memory_order_release);
		}

		std::sort(immediate.begin(), immediate.end(), [](const AssetImportEvent& left,
			const AssetImportEvent& right)
		{
			return FileKey(left.FilePath) < FileKey(right.FilePath);
		});
		size_t published = 0;
		for (const AssetImportEvent& event : immediate)
		{
			if (static_cast<uint64_t>(event.Handle) != 0)
			{
				m_LastPublishedArtifactKeys.erase(event.Handle);
				if (event.Change == AssetFileChangeKind::Removed)
					m_LastImportErrors.erase(event.Handle);
				else if (!event.Result.Succeeded() && event.Result.Status != AssetLoadStatus::Cancelled)
					m_LastImportErrors[event.Handle] = event.Result.Error;
			}
			if (callback)
				callback(event);
			++published;
		}
		return published;
	}

	size_t AssetImportCoordinator::PublishCompletedJobs(const Callback& callback)
	{
		const auto pumpStart = Clock::now();
		size_t published = 0;
		for (auto iterator = m_Jobs.begin(); iterator != m_Jobs.end();)
		{
			// Enforce per-frame main-thread publish budget after processing at least one
			// completed job so burst background imports never cause long UI stalls.
			if (published > 0 && m_Options.MainThreadPublishBudget.count() > 0
				&& (Clock::now() - pumpStart) >= m_Options.MainThreadPublishBudget)
				break;
			if (iterator->Future.wait_for(std::chrono::milliseconds(0)) !=
				std::future_status::ready)
			{
				++iterator;
				continue;
			}
			AssetLoadResult result;
			try
			{
				result = iterator->Future.get();
			}
			catch (const std::exception& exception)
			{
				result = CoordinatorFailure(AssetLoadStatus::ImportFailed,
					std::string("background import threw: ") + exception.what());
			}
			catch (...)
			{
				result = CoordinatorFailure(AssetLoadStatus::ImportFailed,
					"background import threw an unknown exception");
			}
			if (iterator->Replacement)
			{
				PendingImport replacement = std::move(*iterator->Replacement);
				iterator->Revision = replacement.Revision;
				iterator->Change = replacement.Change;
				iterator->RelativePath = std::move(replacement.RelativePath);
				iterator->Handle = replacement.Handle;
				iterator->IsDependency = replacement.IsDependency;
				iterator->Superseded = false;
				iterator->StalePublicationRetries = 0;
				iterator->Replacement.reset();
				AssetLoadOptions options;
				options.Platform = m_Options.Platform;
				options.Backend = m_Options.Backend;
				options.Cancellation = std::make_shared<AssetLoadCancellation>();
				options.DeferMetadataCommit = true;
				iterator->Cancellation = options.Cancellation;
				try
				{
					iterator->Future = m_Database->LoadArtifactAsync(iterator->Handle,
						std::move(options));
					++iterator;
					continue;
				}
				catch (const std::exception& exception)
				{
					result = CoordinatorFailure(AssetLoadStatus::ImportFailed,
						std::string("could not schedule replacement import: ")
						+ exception.what());
				}
				catch (...)
				{
					result = CoordinatorFailure(AssetLoadStatus::ImportFailed,
						"could not schedule replacement import");
				}
			}
			if (iterator->Superseded)
			{
				iterator = m_Jobs.erase(iterator);
				m_JobCount.fetch_sub(1, std::memory_order_release);
				continue;
			}
			// ProcessChanges already rebuilt the dependency graph for this revision.
			// Avoid reparsing every Scene/Prefab once per completion in the same batch.
			if (result.Succeeded() && !m_Database->FinalizeImportedArtifact(result, false))
				result = CoordinatorFailure(AssetLoadStatus::ImportFailed,
					"import succeeded but metadata publication failed");


			if (result.Status == AssetLoadStatus::StaleSnapshot
				&& iterator->StalePublicationRetries
					< kMaximumStalePublicationRetries)
			{
				++iterator->StalePublicationRetries;
				AssetLoadOptions options;
				options.Platform = m_Options.Platform;
				options.Backend = m_Options.Backend;
				options.Cancellation = std::make_shared<AssetLoadCancellation>();
				options.DeferMetadataCommit = true;
				iterator->Cancellation = options.Cancellation;
				try
				{
					// Deferred workers never mutate registry or dependency state. Refresh
					// the targeted handle closure from the owner thread before retrying.
					(void)m_Database->VerifyDependenciesOnDemand({ iterator->Handle });
					iterator->Future = m_Database->LoadArtifactAsync(iterator->Handle,
						std::move(options));
					// Never consume an immediately completed retry in this pump. This
					// bounds work and lets new file changes install a Replacement first.
					++iterator;
					continue;
				}
				catch (const std::exception& exception)
				{
					result = CoordinatorFailure(AssetLoadStatus::ImportFailed,
						std::string("could not schedule stale publication retry: ")
						+ exception.what());
				}
				catch (...)
				{
					result = CoordinatorFailure(AssetLoadStatus::ImportFailed,
						"could not schedule stale publication retry");
				}
			}

			AssetImportEvent event;
			event.Revision = iterator->Revision;
			event.Change = iterator->Change;
			event.FilePath = iterator->RelativePath;
			event.Handle = iterator->Handle;
			event.IsDependency = iterator->IsDependency;
			event.Result = std::move(result);
			if (static_cast<uint64_t>(event.Handle) != 0)
			{
				if (event.Result.Succeeded())
				{
					m_LastImportErrors.erase(event.Handle);
					if (event.Result.Artifact.Type == AssetType::Mesh
						&& !event.Result.Artifact.LoadSnapshots.empty())
					{
						std::vector<std::string> inputs;
						for (const auto& [path, hash] : event.Result.Artifact.LoadSnapshots.front().ModelSources)
						{
							(void)hash;
							inputs.push_back(FileKey(path));
						}
						m_MeshInputs[event.Handle] = std::move(inputs);
					}
					const std::string& key = event.Result.Artifact.ArtifactKey;
					if (!key.empty())
					{
						auto prevIt = m_LastPublishedArtifactKeys.find(event.Handle);
						if (event.IsDependency && prevIt != m_LastPublishedArtifactKeys.end() && prevIt->second == key)
							event.ContentUnchanged = true;
						m_LastPublishedArtifactKeys[event.Handle] = key;
					}
				}
				else if (event.Result.Status != AssetLoadStatus::Cancelled)
				{
					m_LastPublishedArtifactKeys.erase(event.Handle);
					m_LastImportErrors[event.Handle] = event.Result.Error.empty()
						? "asset import failed" : event.Result.Error;
				}
			}
			if (!event.Result.Succeeded() &&
				event.Result.Status != AssetLoadStatus::Cancelled)
			{
				TC_Core_Warn("Background import failed for '{0}': {1}",
					PathToUTF8(event.FilePath), event.Result.Error);
			}
			++published;
			iterator = m_Jobs.erase(iterator);
			m_JobCount.fetch_sub(1, std::memory_order_release);
			// Erase the consumed future before invoking user code. If the callback
			// throws, the coordinator remains in a valid state and will not call
			// Future::get twice on the next pump.
			if (callback)
				callback(event);
		}
		return published;
	}

	void AssetImportCoordinator::SupersedeAffectedJobs(
		const std::unordered_set<AssetHandle>& handles)
	{
		if (handles.empty())
			return;
		for (ImportJob& job : m_Jobs)
		{
			if (!handles.contains(job.Handle))
				continue;
			job.Superseded = true;
			if (job.Cancellation)
				job.Cancellation->Cancel();
		}
	}

	void AssetImportCoordinator::CancelAndWaitJobs()
	{
		for (ImportJob& job : m_Jobs)
		{
			if (job.Cancellation)
				job.Cancellation->Cancel();
		}
		for (ImportJob& job : m_Jobs)
		{
			if (!job.Future.valid())
				continue;
			try
			{
				(void)job.Future.get();
			}
			catch (...)
			{
			}
		}
		m_Jobs.clear();
		m_JobCount.store(0, std::memory_order_release);
	}

	void AssetImportCoordinator::CancelImportsFor(
		const std::unordered_set<AssetHandle>& handles)
	{
		if (std::this_thread::get_id() == m_MainThread)
			SupersedeAffectedJobs(handles);
	}

	void AssetImportCoordinator::CancelPendingImports()
	{
		if (std::this_thread::get_id() == m_MainThread)
			CancelAndWaitJobs();
	}

	size_t AssetImportCoordinator::GetPendingImportCount() const
	{
		std::scoped_lock lock(m_WatcherMutex);
		return m_DebouncedChanges.size() + m_ReadyChanges.size()
			+ (m_DependencyWorkPending.load(std::memory_order_acquire) ? 1 : 0)
			+ m_JobCount.load(std::memory_order_acquire);
	}

	bool AssetImportCoordinator::HasPendingImportsFor(
		const std::unordered_set<AssetHandle>& handles) const
	{
		if (handles.empty())
			return false;
		if (m_DependencyWorkPending.load(std::memory_order_acquire)) return true;
		if (std::this_thread::get_id() == m_MainThread)
		{
			for (const ImportJob& job : m_Jobs)
			{
				if (handles.contains(job.Handle))
					return true;
				if (job.Replacement && handles.contains(job.Replacement->Handle))
					return true;
			}
		}
		std::scoped_lock lock(m_WatcherMutex);
		if (m_ReadyChanges.empty() && m_DebouncedChanges.empty())
			return false;
		if (!m_Database)
			return true;
		auto matchesHandle = [&](const std::filesystem::path& relativePath) -> bool
		{
			const std::filesystem::path source = SourcePathForChange(relativePath);
			const auto meta = m_Database->GetMetadataSnapshot(source);
			if (!meta)
				return true; // Newly added or unresolved path could affect target set
			if (handles.contains(meta->Handle))
				return true;
			for (const AssetSubAsset& sub : meta->SubAssets)
				if (handles.contains(sub.Handle))
					return true;
			for (AssetHandle dep : m_Database->GetDependents(meta->Handle, true))
				if (handles.contains(dep))
					return true;
			return false;
		};
		for (const ReadyChange& rc : m_ReadyChanges)
			if (matchesHandle(rc.RelativePath))
				return true;
		for (const auto& [key, pending] : m_DebouncedChanges)
		{
			(void)key;
			if (matchesHandle(pending.RelativePath))
				return true;
		}
		return false;
	}

	std::optional<std::string> AssetImportCoordinator::GetLastImportError(
		AssetHandle handle) const
	{
		if (static_cast<uint64_t>(handle) == 0 || std::this_thread::get_id() != m_MainThread)
			return std::nullopt;
		auto it = m_LastImportErrors.find(handle);
		if (it == m_LastImportErrors.end())
			return std::nullopt;
		return it->second;
	}

	void AssetImportCoordinator::ClearImportError(AssetHandle handle)
	{
		if (std::this_thread::get_id() == m_MainThread)
			m_LastImportErrors.erase(handle);
	}

}
