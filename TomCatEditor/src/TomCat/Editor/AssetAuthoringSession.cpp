#include "AssetAuthoringSession.h"

#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace TomCat {

	namespace {

		std::string NormalizeRootKey(const std::filesystem::path& root)
		{
			if (root.empty())
				return {};
			std::error_code ec;
			auto canonical = std::filesystem::weakly_canonical(root, ec);
			if (ec)
				canonical = root.lexically_normal();
			std::string key = PathToUTF8(canonical);
			std::replace(key.begin(), key.end(), '\\', '/');
			while (key.size() > 1 && key.back() == '/')
				key.pop_back();
			return key;
		}

	}

	const char* AssetAuthoringToolName(AssetAuthoringToolKind kind)
	{
		switch (kind)
		{
		case AssetAuthoringToolKind::StaticMesh: return "Static Mesh Editor";
		case AssetAuthoringToolKind::Texture: return "Texture Editor";
		case AssetAuthoringToolKind::MeshCollider: return "Mesh Collider Editor";
		case AssetAuthoringToolKind::PhysicsAsset: return "Physics Asset Editor";
		case AssetAuthoringToolKind::SoundGraph: return "Sound Graph Editor";
		case AssetAuthoringToolKind::Material: return "Material Editor";
		}
		return "Asset Editor";
	}

	std::optional<AssetAuthoringToolKind> DefaultAuthoringToolForAssetType(AssetType type)
	{
		switch (type)
		{
		case AssetType::Mesh: return AssetAuthoringToolKind::StaticMesh;
		case AssetType::Texture2D: return AssetAuthoringToolKind::Texture;
		case AssetType::MeshCollider: return AssetAuthoringToolKind::MeshCollider;
		case AssetType::PhysicsAsset: return AssetAuthoringToolKind::PhysicsAsset;
		case AssetType::SoundGraph: return AssetAuthoringToolKind::SoundGraph;
		case AssetType::Material: return AssetAuthoringToolKind::Material;
		default: return std::nullopt;
		}
	}

	bool AssetAuthoringSessionManager::ReadFileText(const std::filesystem::path& path, std::string& outText)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in)
			return false;
		std::ostringstream ss;
		ss << in.rdbuf();
		if (!in && !in.eof())
			return false;
		outText = ss.str();
		return true;
	}

	bool AssetAuthoringSessionManager::IsPathWithinDirectory(const std::filesystem::path& root,
		const std::filesystem::path& candidate)
	{
		if (root.empty() || candidate.empty())
			return false;
		std::error_code ec;
		auto normRoot = std::filesystem::weakly_canonical(root, ec);
		if (ec)
			normRoot = root.lexically_normal();
		ec.clear();
		auto normCand = std::filesystem::weakly_canonical(candidate, ec);
		if (ec)
			normCand = candidate.lexically_normal();
		auto rel = normCand.lexically_relative(normRoot);
		if (rel.empty())
			return false;
		for (const auto& part : rel)
		{
			if (part == "..")
				return false;
			break;
		}
		return true;
	}

	void AssetAuthoringSessionManager::SetProjectContext(
		const std::filesystem::path& projectAssetsRoot,
		const std::filesystem::path& packagesRoot)
	{
		const std::string newKey = NormalizeRootKey(projectAssetsRoot);
		if (newKey != m_ProjectRootKey)
		{
			ClearAll();
			m_ProjectRootKey = newKey;
		}
		m_ProjectAssetsRoot = projectAssetsRoot;
		m_PackagesRoot = packagesRoot;
	}

	void AssetAuthoringSessionManager::ClearAll()
	{
		m_Telemetry.TotalCloses += m_Sessions.size();
		m_Sessions.clear();
		m_ActiveIndex = 0;
		m_PendingCloseIndex.reset();
		m_Telemetry.ActiveVoices = 0;
		m_Telemetry.ActiveSimulations = 0;
	}

	AssetDocumentSession* AssetAuthoringSessionManager::OpenOrFocus(
		AssetHandle handle,
		AssetAuthoringToolKind tool,
		const std::filesystem::path& absolutePath,
		const std::filesystem::path& relativePath,
		bool writable,
		bool readOnlyPackage,
		std::string initialPayload,
		uint64_t importRevision)
	{
		for (size_t i = 0; i < m_Sessions.size(); ++i)
		{
			if (m_Sessions[i].Key.ProjectRoot == m_ProjectRootKey
				&& m_Sessions[i].Key.Handle == handle
				&& m_Sessions[i].Key.Tool == tool)
			{
				m_ActiveIndex = i;
				m_Sessions[i].AbsolutePath = absolutePath;
				m_Sessions[i].RelativePath = relativePath;
				m_Sessions[i].DisplayName = PathToUTF8(absolutePath.filename());
				m_Sessions[i].Writable = writable && !readOnlyPackage;
				m_Sessions[i].ReadOnlyPackage = readOnlyPackage;
				return &m_Sessions[i];
			}
		}

		// Share draft payload with any already-open sibling view of the same asset handle.
		std::string sharedDraft = initialPayload;
		bool sharedDirty = false;
		for (const auto& existing : m_Sessions)
		{
			if (existing.Key.ProjectRoot == m_ProjectRootKey
				&& existing.Key.Handle == handle
				&& static_cast<uint64_t>(handle) != 0)
			{
				sharedDraft = existing.DraftPayload;
				sharedDirty = existing.Dirty;
				break;
			}
		}

		AssetDocumentSession session;
		session.Key = AssetSessionKey{ m_ProjectRootKey, handle, tool };
		session.AbsolutePath = absolutePath;
		session.RelativePath = relativePath;
		session.DisplayName = absolutePath.empty() ? std::string("Untitled") : PathToUTF8(absolutePath.filename());
		session.Writable = writable && !readOnlyPackage;
		session.ReadOnlyPackage = readOnlyPackage;
		session.BaseImportRevision = importRevision;
		session.BaselinePayload = std::move(initialPayload);
		session.DraftPayload = std::move(sharedDraft);
		session.Dirty = sharedDirty;

		std::error_code ec;
		if (!absolutePath.empty())
		{
			const bool exists = std::filesystem::exists(absolutePath, ec) && !ec;
			session.IsMissing = !exists;
			if (exists)
			{
				session.BaseWriteTime = std::filesystem::last_write_time(absolutePath, ec);
				session.HasBaseWriteTime = !ec;
			}
		}

		m_Sessions.push_back(std::move(session));
		m_ActiveIndex = m_Sessions.size() - 1;
		++m_Telemetry.TotalOpens;
		return &m_Sessions.back();
	}

	AssetDocumentSession* AssetAuthoringSessionManager::Find(AssetHandle handle, AssetAuthoringToolKind tool)
	{
		for (auto& s : m_Sessions)
		{
			if (s.Key.ProjectRoot == m_ProjectRootKey && s.Key.Handle == handle && s.Key.Tool == tool)
				return &s;
		}
		return nullptr;
	}

	const AssetDocumentSession* AssetAuthoringSessionManager::Find(AssetHandle handle, AssetAuthoringToolKind tool) const
	{
		for (const auto& s : m_Sessions)
		{
			if (s.Key.ProjectRoot == m_ProjectRootKey && s.Key.Handle == handle && s.Key.Tool == tool)
				return &s;
		}
		return nullptr;
	}

	AssetDocumentSession* AssetAuthoringSessionManager::GetActive()
	{
		if (m_Sessions.empty())
			return nullptr;
		if (m_ActiveIndex >= m_Sessions.size())
			m_ActiveIndex = m_Sessions.size() - 1;
		return &m_Sessions[m_ActiveIndex];
	}

	const AssetDocumentSession* AssetAuthoringSessionManager::GetActive() const
	{
		if (m_Sessions.empty())
			return nullptr;
		const size_t idx = std::min(m_ActiveIndex, m_Sessions.size() - 1);
		return &m_Sessions[idx];
	}

	bool AssetAuthoringSessionManager::SetActiveIndex(size_t index)
	{
		if (index >= m_Sessions.size())
			return false;
		m_ActiveIndex = index;
		return true;
	}

	bool AssetAuthoringSessionManager::RequestClose(size_t index)
	{
		if (index >= m_Sessions.size())
			return true;
		if (m_Sessions[index].Dirty)
		{
			m_PendingCloseIndex = index;
			return false;
		}
		return ForceClose(index);
	}

	bool AssetAuthoringSessionManager::ForceClose(size_t index)
	{
		if (index >= m_Sessions.size())
			return false;
		m_Sessions.erase(m_Sessions.begin() + static_cast<std::ptrdiff_t>(index));
		++m_Telemetry.TotalCloses;
		if (m_PendingCloseIndex)
		{
			if (*m_PendingCloseIndex == index)
				m_PendingCloseIndex.reset();
			else if (*m_PendingCloseIndex > index)
				*m_PendingCloseIndex -= 1;
		}
		if (m_Sessions.empty())
			m_ActiveIndex = 0;
		else if (m_ActiveIndex >= m_Sessions.size())
			m_ActiveIndex = m_Sessions.size() - 1;
		return true;
	}

	void AssetAuthoringSessionManager::PushUndoEntry(
		AssetDocumentSession& session, std::string label, std::string previousPayload)
	{
		session.UndoStack.push_back(AssetDocumentHistoryEntry{ std::move(label), std::move(previousPayload) });
		if (session.UndoStack.size() > MaxUndoDepth)
			session.UndoStack.erase(session.UndoStack.begin());
		session.RedoStack.clear();
	}

	void AssetAuthoringSessionManager::SyncSiblingDrafts(const AssetDocumentSession& source)
	{
		if (static_cast<uint64_t>(source.Key.Handle) == 0)
			return;
		for (auto& other : m_Sessions)
		{
			if (&other == &source)
				continue;
			if (other.Key.ProjectRoot == source.Key.ProjectRoot && other.Key.Handle == source.Key.Handle)
			{
				other.DraftPayload = source.DraftPayload;
				other.Dirty = source.Dirty;
				other.PreviewGeneration += 1;
				other.PreviewDirty = true;
			}
		}
	}

	void AssetAuthoringSessionManager::CommitEdit(
		AssetDocumentSession& session, std::string label, std::string newPayload)
	{
		if (newPayload == session.DraftPayload)
			return;
		PushUndoEntry(session, std::move(label), session.DraftPayload);
		session.DraftPayload = std::move(newPayload);
		session.Dirty = (session.DraftPayload != session.BaselinePayload);
		session.ValidationError.clear();
		session.PreviewGeneration += 1;
		session.PreviewDirty = true;
		SyncSiblingDrafts(session);
	}

	void AssetAuthoringSessionManager::BeginEditTransaction(
		AssetDocumentSession& session, std::string label)
	{
		if (session.InTransaction)
			return;
		session.InTransaction = true;
		session.TransactionLabel = std::move(label);
		session.TransactionBeforePayload = session.DraftPayload;
	}

	void AssetAuthoringSessionManager::UpdateEditTransaction(
		AssetDocumentSession& session, std::string currentPayload)
	{
		if (!session.InTransaction)
		{
			CommitEdit(session, "Edit", std::move(currentPayload));
			return;
		}
		if (currentPayload == session.DraftPayload)
			return;
		session.DraftPayload = std::move(currentPayload);
		session.Dirty = (session.DraftPayload != session.BaselinePayload);
		session.PreviewGeneration += 1;
		session.PreviewDirty = true;
		SyncSiblingDrafts(session);
	}

	void AssetAuthoringSessionManager::EndEditTransaction(AssetDocumentSession& session)
	{
		if (!session.InTransaction)
			return;
		if (session.DraftPayload != session.TransactionBeforePayload)
			PushUndoEntry(session, session.TransactionLabel, session.TransactionBeforePayload);
		session.InTransaction = false;
		session.TransactionLabel.clear();
		session.TransactionBeforePayload.clear();
		session.Dirty = (session.DraftPayload != session.BaselinePayload);
		SyncSiblingDrafts(session);
	}

	void AssetAuthoringSessionManager::CancelEditTransaction(AssetDocumentSession& session)
	{
		if (!session.InTransaction)
			return;
		session.DraftPayload = session.TransactionBeforePayload;
		session.InTransaction = false;
		session.TransactionLabel.clear();
		session.TransactionBeforePayload.clear();
		session.Dirty = (session.DraftPayload != session.BaselinePayload);
		session.PreviewGeneration += 1;
		session.PreviewDirty = true;
		SyncSiblingDrafts(session);
	}

	bool AssetAuthoringSessionManager::Undo(AssetDocumentSession& session)
	{
		if (session.InTransaction)
			CancelEditTransaction(session);
		if (session.UndoStack.empty())
			return false;
		auto entry = std::move(session.UndoStack.back());
		session.UndoStack.pop_back();
		session.RedoStack.push_back(AssetDocumentHistoryEntry{ entry.Label, session.DraftPayload });
		session.DraftPayload = std::move(entry.Payload);
		session.Dirty = (session.DraftPayload != session.BaselinePayload);
		session.PreviewGeneration += 1;
		session.PreviewDirty = true;
		SyncSiblingDrafts(session);
		return true;
	}

	bool AssetAuthoringSessionManager::Redo(AssetDocumentSession& session)
	{
		if (session.InTransaction)
			EndEditTransaction(session);
		if (session.RedoStack.empty())
			return false;
		auto entry = std::move(session.RedoStack.back());
		session.RedoStack.pop_back();
		session.UndoStack.push_back(AssetDocumentHistoryEntry{ entry.Label, session.DraftPayload });
		session.DraftPayload = std::move(entry.Payload);
		session.Dirty = (session.DraftPayload != session.BaselinePayload);
		session.PreviewGeneration += 1;
		session.PreviewDirty = true;
		SyncSiblingDrafts(session);
		return true;
	}

	bool AssetAuthoringSessionManager::PollExternalChanges(
		const std::function<bool(const std::filesystem::path&, std::string&)>& readFileFn)
	{
		bool anyChanged = false;
		const auto reader = [&](const std::filesystem::path& p, std::string& out) {
			return readFileFn ? readFileFn(p, out) : ReadFileText(p, out);
		};

		for (auto& session : m_Sessions)
		{
			if (session.AbsolutePath.empty())
				continue;
			std::error_code ec;
			const bool exists = std::filesystem::exists(session.AbsolutePath, ec) && !ec;
			if (!exists)
			{
				if (!session.IsMissing)
				{
					session.IsMissing = true;
					session.StatusMessage = "Source asset is missing on disk. Original handle and path preserved.";
					anyChanged = true;
				}
				continue;
			}
			session.IsMissing = false;
			const auto writeTime = std::filesystem::last_write_time(session.AbsolutePath, ec);
			if (ec)
				continue;
			if (session.HasBaseWriteTime && writeTime == session.BaseWriteTime)
				continue;

			// Text-based authoring docs compare content; binary/media assets track writeTime.
			std::string diskContent;
			const bool isTextDoc = session.Key.Tool == AssetAuthoringToolKind::MeshCollider
				|| session.Key.Tool == AssetAuthoringToolKind::PhysicsAsset
				|| session.Key.Tool == AssetAuthoringToolKind::SoundGraph
				|| session.Key.Tool == AssetAuthoringToolKind::Material;

			if (isTextDoc && reader(session.AbsolutePath, diskContent))
			{
				if (diskContent == session.BaselinePayload)
				{
					session.BaseWriteTime = writeTime;
					session.HasBaseWriteTime = true;
					continue;
				}
				if (!session.Dirty)
				{
					session.BaselinePayload = diskContent;
					session.DraftPayload = std::move(diskContent);
					session.BaseWriteTime = writeTime;
					session.HasBaseWriteTime = true;
					session.ExternalConflict = false;
					session.ExternalDiskPayload.clear();
					session.PreviewGeneration += 1;
					session.PreviewDirty = true;
					session.StatusMessage = "Reloaded external changes from disk.";
					anyChanged = true;
				}
				else
				{
					session.ExternalConflict = true;
					session.ExternalDiskPayload = std::move(diskContent);
					session.StatusMessage = "External modification conflict detected. Saving is paused until resolved.";
					anyChanged = true;
				}
			}
			else if (!isTextDoc)
			{
				session.BaseWriteTime = writeTime;
				session.HasBaseWriteTime = true;
				session.PreviewGeneration += 1;
				session.PreviewDirty = true;
				anyChanged = true;
			}
		}
		return anyChanged;
	}

	bool AssetAuthoringSessionManager::ReloadFromDisk(
		AssetDocumentSession& session,
		const std::function<bool(const std::filesystem::path&, std::string&)>& readFileFn)
	{
		if (session.AbsolutePath.empty())
			return false;
		std::string diskContent;
		const bool ok = readFileFn ? readFileFn(session.AbsolutePath, diskContent)
			: ReadFileText(session.AbsolutePath, diskContent);
		if (!ok)
		{
			session.IsMissing = true;
			session.ValidationError = "Failed to read asset from disk.";
			return false;
		}
		std::error_code ec;
		const auto wt = std::filesystem::last_write_time(session.AbsolutePath, ec);
		session.IsMissing = false;
		session.BaselinePayload = diskContent;
		session.DraftPayload = std::move(diskContent);
		session.Dirty = false;
		session.ExternalConflict = false;
		session.ExternalDiskPayload.clear();
		session.UndoStack.clear();
		session.RedoStack.clear();
		session.InTransaction = false;
		session.ValidationError.clear();
		session.StatusMessage = "Reloaded from disk.";
		if (!ec)
		{
			session.BaseWriteTime = wt;
			session.HasBaseWriteTime = true;
		}
		session.PreviewGeneration += 1;
		session.PreviewDirty = true;
		SyncSiblingDrafts(session);
		return true;
	}

	bool AssetAuthoringSessionManager::CommitToDisk(
		AssetDocumentSession& session,
		const std::function<bool(const std::string&, std::string&)>& validateFn,
		std::string& outError,
		bool forceOverwriteConflict)
	{
		outError.clear();
		if (session.ReadOnlyPackage || !session.Writable)
		{
			outError = "Asset is read-only (e.g. Packages). Use Save Copy As into the project Assets folder.";
			session.ValidationError = outError;
			return false;
		}
		if (session.AbsolutePath.empty())
		{
			outError = "Asset has no destination path.";
			session.ValidationError = outError;
			return false;
		}
		if (!m_ProjectAssetsRoot.empty() && !IsPathWithinDirectory(m_ProjectAssetsRoot, session.AbsolutePath))
		{
			outError = "Target path is outside the writable project Assets directory.";
			session.ValidationError = outError;
			return false;
		}

		if (validateFn)
		{
			std::string valErr;
			if (!validateFn(session.DraftPayload, valErr))
			{
				outError = valErr.empty() ? "Validation failed." : valErr;
				session.ValidationError = outError;
				return false;
			}
		}

		// Re-check disk baseline right before atomic replacement to catch races.
		if (!forceOverwriteConflict)
		{
			std::string diskNow;
			if (ReadFileText(session.AbsolutePath, diskNow) && !session.BaselinePayload.empty()
				&& diskNow != session.BaselinePayload)
			{
				session.ExternalConflict = true;
				session.ExternalDiskPayload = std::move(diskNow);
				outError = "File changed on disk since this session opened. Reload, Save Copy As, or overwrite explicitly.";
				session.ValidationError = outError;
				return false;
			}
		}

		std::string writeError;
		if (!FileSystem::WriteFileAtomically(session.AbsolutePath, session.DraftPayload, writeError))
		{
			outError = writeError.empty() ? "Atomic write failed." : writeError;
			session.ValidationError = outError;
			return false;
		}

		std::error_code ec;
		const auto wt = std::filesystem::last_write_time(session.AbsolutePath, ec);
		if (!ec)
		{
			session.BaseWriteTime = wt;
			session.HasBaseWriteTime = true;
		}
		session.IsMissing = false;
		session.BaselinePayload = session.DraftPayload;
		session.Dirty = false;
		session.ExternalConflict = false;
		session.ExternalDiskPayload.clear();
		session.ValidationError.clear();
		session.StatusMessage = "Saved successfully.";
		SyncSiblingDrafts(session);
		return true;
	}

	bool AssetAuthoringSessionManager::SaveCopyAs(
		const AssetDocumentSession& session,
		const std::filesystem::path& destAbsolutePath,
		const std::function<bool(const std::string&, std::string&)>& validateFn,
		std::string& outError) const
	{
		outError.clear();
		if (destAbsolutePath.empty())
		{
			outError = "Destination path is empty.";
			return false;
		}
		if (!m_PackagesRoot.empty() && IsPathWithinDirectory(m_PackagesRoot, destAbsolutePath))
		{
			outError = "Cannot save copy into read-only Packages directory.";
			return false;
		}
		if (!m_ProjectAssetsRoot.empty() && !IsPathWithinDirectory(m_ProjectAssetsRoot, destAbsolutePath))
		{
			outError = "Copy must be saved inside the writable project Assets directory.";
			return false;
		}
		if (validateFn)
		{
			std::string valErr;
			if (!validateFn(session.DraftPayload, valErr))
			{
				outError = valErr.empty() ? "Validation failed." : valErr;
				return false;
			}
		}
		std::string writeError;
		if (!FileSystem::WriteFileAtomically(destAbsolutePath, session.DraftPayload, writeError))
		{
			outError = writeError.empty() ? "Atomic write failed." : writeError;
			return false;
		}
		return true;
	}

	bool AssetAuthoringSessionManager::AcceptAsyncResult(
		AssetHandle handle, AssetAuthoringToolKind tool, uint64_t generation)
	{
		auto* s = Find(handle, tool);
		if (!s || !s->IsPreviewGenerationCurrent(generation))
		{
			++m_Telemetry.StaleCallbacksDropped;
			return false;
		}
		return true;
	}

}
