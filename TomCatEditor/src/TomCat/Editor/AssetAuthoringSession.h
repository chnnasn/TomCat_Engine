#pragma once

#include "TomCat/Asset/Asset.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace TomCat {

	enum class AssetAuthoringToolKind : uint8_t
	{
		StaticMesh = 0,
		Texture = 1,
		MeshCollider = 2,
		PhysicsAsset = 3,
		SoundGraph = 4,
		Material = 5
	};

	[[nodiscard]] const char* AssetAuthoringToolName(AssetAuthoringToolKind kind);
	[[nodiscard]] std::optional<AssetAuthoringToolKind> DefaultAuthoringToolForAssetType(AssetType type);

	struct AssetSessionKey
	{
		std::string ProjectRoot;
		AssetHandle Handle = AssetHandle(0);
		AssetAuthoringToolKind Tool = AssetAuthoringToolKind::StaticMesh;

		bool operator==(const AssetSessionKey&) const = default;
	};

	struct AssetDocumentHistoryEntry
	{
		std::string Label;
		std::string Payload;
	};

	struct AssetAuthoringTelemetry
	{
		uint64_t TotalOpens = 0;
		uint64_t TotalCloses = 0;
		uint64_t StaleCallbacksDropped = 0;
		uint64_t PreviewRenders = 0;
		uint64_t CacheHits = 0;
		double LastPreviewMs = 0.0;
		uint32_t ActiveVoices = 0;
		uint32_t ActiveSimulations = 0;
	};

	struct AssetDocumentSession
	{
		AssetSessionKey Key;
		std::string DisplayName;
		std::filesystem::path AbsolutePath;
		std::filesystem::path RelativePath;

		bool Writable = false;
		bool ReadOnlyPackage = false;
		bool IsMissing = false;
		bool Loading = false;

		uint64_t BaseImportRevision = 0;
		std::filesystem::file_time_type BaseWriteTime{};
		bool HasBaseWriteTime = false;
		std::string BaselinePayload;
		std::vector<std::pair<AssetHandle, uint64_t>> DependencyRevisions;

		std::string DraftPayload;
		bool Dirty = false;
		bool ExternalConflict = false;
		std::string ExternalDiskPayload;

		std::vector<AssetDocumentHistoryEntry> UndoStack;
		std::vector<AssetDocumentHistoryEntry> RedoStack;

		bool InTransaction = false;
		std::string TransactionLabel;
		std::string TransactionBeforePayload;

		uint64_t PreviewGeneration = 1;
		bool PreviewDirty = true;

		std::string ValidationError;
		std::string StatusMessage;

		[[nodiscard]] bool CanUndo() const noexcept { return !UndoStack.empty(); }
		[[nodiscard]] bool CanRedo() const noexcept { return !RedoStack.empty(); }
		[[nodiscard]] bool IsPreviewGenerationCurrent(uint64_t gen) const noexcept
		{
			return gen != 0 && gen == PreviewGeneration;
		}
	};

	// Manages open asset authoring documents per project & AssetHandle:
	// preserves dirty drafts across selection switches, shares draft state across
	// views of the same asset, coalesces drag edits into single undo entries,
	// detects external disk modifications, and enforces atomic validated writes.
	class AssetAuthoringSessionManager
	{
	public:
		static constexpr size_t MaxUndoDepth = 128;

		void SetProjectContext(const std::filesystem::path& projectAssetsRoot,
			const std::filesystem::path& packagesRoot);
		void ClearAll();

		[[nodiscard]] const std::filesystem::path& GetProjectAssetsRoot() const noexcept { return m_ProjectAssetsRoot; }
		[[nodiscard]] const std::filesystem::path& GetPackagesRoot() const noexcept { return m_PackagesRoot; }

		AssetDocumentSession* OpenOrFocus(
			AssetHandle handle,
			AssetAuthoringToolKind tool,
			const std::filesystem::path& absolutePath,
			const std::filesystem::path& relativePath,
			bool writable,
			bool readOnlyPackage,
			std::string initialPayload,
			uint64_t importRevision);

		AssetDocumentSession* Find(AssetHandle handle, AssetAuthoringToolKind tool);
		const AssetDocumentSession* Find(AssetHandle handle, AssetAuthoringToolKind tool) const;
		AssetDocumentSession* GetActive();
		const AssetDocumentSession* GetActive() const;
		size_t GetActiveIndex() const noexcept { return m_ActiveIndex; }
		bool SetActiveIndex(size_t index);

		std::vector<AssetDocumentSession>& GetSessions() noexcept { return m_Sessions; }
		const std::vector<AssetDocumentSession>& GetSessions() const noexcept { return m_Sessions; }

		// Returns true if closed immediately, false if waiting for dirty close confirmation.
		bool RequestClose(size_t index);
		bool ForceClose(size_t index);
		void CancelPendingClose() noexcept { m_PendingCloseIndex.reset(); }
		std::optional<size_t> GetPendingCloseIndex() const noexcept { return m_PendingCloseIndex; }

		void CommitEdit(AssetDocumentSession& session, std::string label, std::string newPayload);
		void BeginEditTransaction(AssetDocumentSession& session, std::string label);
		void UpdateEditTransaction(AssetDocumentSession& session, std::string currentPayload);
		void EndEditTransaction(AssetDocumentSession& session);
		void CancelEditTransaction(AssetDocumentSession& session);

		bool Undo(AssetDocumentSession& session);
		bool Redo(AssetDocumentSession& session);

		// Checks disk modification times / presence / content for all open sessions.
		// Clean sessions auto-refresh; dirty sessions flag ExternalConflict without losing drafts.
		bool PollExternalChanges(const std::function<bool(const std::filesystem::path&, std::string&)>& readFileFn = {});
		bool ReloadFromDisk(AssetDocumentSession& session,
			const std::function<bool(const std::filesystem::path&, std::string&)>& readFileFn = {});

		// Atomic validated commit. Refuses read-only sources and unresolved external conflicts.
		// On failure, retains the previous disk file and the user's dirty draft.
		bool CommitToDisk(AssetDocumentSession& session,
			const std::function<bool(const std::string&, std::string&)>& validateFn,
			std::string& outError,
			bool forceOverwriteConflict = false);

		// Writes a validated copy into the writable project Assets directory.
		// Never writes into Packages or outside the project Assets root.
		bool SaveCopyAs(const AssetDocumentSession& session,
			const std::filesystem::path& destAbsolutePath,
			const std::function<bool(const std::string&, std::string&)>& validateFn,
			std::string& outError) const;

		// Guards asynchronous import/preview callbacks against stale generations or closed tabs.
		bool AcceptAsyncResult(AssetHandle handle, AssetAuthoringToolKind tool, uint64_t generation);

		AssetAuthoringTelemetry& Telemetry() noexcept { return m_Telemetry; }
		const AssetAuthoringTelemetry& Telemetry() const noexcept { return m_Telemetry; }

		static bool ReadFileText(const std::filesystem::path& path, std::string& outText);
		static bool IsPathWithinDirectory(const std::filesystem::path& root, const std::filesystem::path& candidate);

	private:
		void SyncSiblingDrafts(const AssetDocumentSession& source);
		void PushUndoEntry(AssetDocumentSession& session, std::string label, std::string previousPayload);

		std::filesystem::path m_ProjectAssetsRoot;
		std::filesystem::path m_PackagesRoot;
		std::string m_ProjectRootKey;
		std::vector<AssetDocumentSession> m_Sessions;
		size_t m_ActiveIndex = 0;
		std::optional<size_t> m_PendingCloseIndex;
		AssetAuthoringTelemetry m_Telemetry;
	};

}
