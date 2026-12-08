#include "tcpch.h"
#include "AssetScanSnapshot.h"

#include "AssetRegistry.h"
#include "ContentHash.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <vector>

#include <yaml-cpp/yaml.h>

#ifdef TC_PLATFORM_WINDOWS
#include <Windows.h>
#endif

namespace TomCat {

	namespace {

		bool IsMetadataTemporaryFile(const std::filesystem::path& path)
		{
			std::string lower = PathToUTF8(path.filename());
			std::transform(lower.begin(), lower.end(), lower.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return lower.ends_with(".tcmeta.tmp")
				|| lower.ends_with(".tcmeta.staging")
				|| lower.ends_with(".tcmeta.bak")
				|| lower.find(".tcmeta.tmp.") != std::string::npos;
		}

		bool IsReparsePointFast(const std::filesystem::path& path)
		{
#ifdef TC_PLATFORM_WINDOWS
			const DWORD attrs = GetFileAttributesW(path.c_str());
			if (attrs != INVALID_FILE_ATTRIBUTES)
				return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#endif
			std::error_code ec;
			const auto st = std::filesystem::symlink_status(path, ec);
			return !ec && std::filesystem::is_symlink(st);
		}

		bool IsVersionControlDir(const std::filesystem::path& name)
		{
			std::string lower = PathToUTF8(name);
			std::transform(lower.begin(), lower.end(), lower.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return lower == ".git" || lower == ".svn" || lower == ".hg";
		}

	}

	std::string AssetScanManifest::MakeFileKey(const std::filesystem::path& relativePath)
	{
		std::string key = PathToUTF8(relativePath.lexically_normal());
		std::replace(key.begin(), key.end(), '\\', '/');
#ifdef TC_PLATFORM_WINDOWS
		std::transform(key.begin(), key.end(), key.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
		return key;
	}

	bool AssetScanManifest::IsValidSHA256Hex(std::string_view value) noexcept
	{
		if (value.size() != 64)
			return false;
		for (unsigned char c : value)
		{
			const bool isHex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
			if (!isHex)
				return false;
		}
		return true;
	}

	int64_t AssetScanManifest::FileWriteTimeToTicks(std::filesystem::file_time_type time) noexcept
	{
		return static_cast<int64_t>(time.time_since_epoch().count());
	}

	void AssetScanManifest::RecordVerifiedHash(const std::filesystem::path& relativePath,
		uint64_t fileSize, int64_t writeTimeTicks, const std::string& sha256,
		uint64_t bytesRead)
	{
		if (!IsValidSHA256Hex(sha256))
			return;
		const std::string key = MakeFileKey(relativePath);
		std::scoped_lock lock(HashMutex);
		auto it = Entries.find(key);
		if (it != Entries.end())
		{
			it->second.FileSize = fileSize;
			it->second.WriteTimeTicks = writeTimeTicks;
			it->second.ContentSHA256 = sha256;
			it->second.ContentVerified = true;
			if (bytesRead > 0)
			{
				++HashedFiles;
				HashedBytes += bytesRead;
			}
		}
	}

	bool AssetScanManifest::TryGetEntry(const std::filesystem::path& relativePath,
		AssetScanFileEntry& outEntry) const
	{
		const std::string key = MakeFileKey(relativePath);
		std::scoped_lock lock(HashMutex);
		auto it = Entries.find(key);
		if (it == Entries.end())
			return false;
		outEntry = it->second;
		return true;
	}

	std::filesystem::path AssetScanSnapshotCodec::GetSnapshotPath(
		const std::filesystem::path& libraryDirectory)
	{
		return libraryDirectory / "AssetScanSnapshot.yaml";
	}

	bool AssetScanSnapshotCodec::Load(const std::filesystem::path& libraryDirectory,
		PersistedMap& outEntries)
	{
		outEntries.clear();
		if (libraryDirectory.empty())
			return false;
		const std::filesystem::path snapshotPath = GetSnapshotPath(libraryDirectory);
		std::error_code ec;
		if (!std::filesystem::is_regular_file(snapshotPath, ec) || ec)
			return false;

		std::vector<uint8_t> bytes;
		std::string readError;
		if (!ReadFileForImport(snapshotPath, bytes, readError))
			return false;

		try
		{
			const YAML::Node root = YAML::Load(std::string(bytes.begin(), bytes.end()));
			if (!root.IsMap() || !root["SchemaVersion"] || !root["CacheVersion"])
				return false;
			if (root["SchemaVersion"].as<uint32_t>() != AssetScanSnapshotSchemaVersion)
				return false;
			if (root["CacheVersion"].as<uint32_t>() != AssetScanSnapshotCacheVersion)
				return false;
			const YAML::Node files = root["Files"];
			if (!files || !files.IsSequence())
				return false;

			outEntries.reserve(files.size());
			for (const YAML::Node& item : files)
			{
				if (!item.IsMap() || !item["Path"] || !item["Size"] || !item["WriteTime"])
					return false;
				PersistedFileState entry;
				entry.RelativePath = item["Path"].as<std::string>();
				entry.FileSize = item["Size"].as<uint64_t>();
				entry.WriteTimeTicks = item["WriteTime"].as<int64_t>();
				if (item["SHA256"])
				{
					const std::string hash = item["SHA256"].as<std::string>();
					if (!hash.empty() && !AssetScanManifest::IsValidSHA256Hex(hash))
						return false;
					entry.ContentSHA256 = hash;
				}
				if (entry.RelativePath.empty())
					return false;
				const std::string key = AssetScanManifest::MakeFileKey(UTF8ToPath(entry.RelativePath));
				outEntries.insert_or_assign(key, std::move(entry));
			}
			return true;
		}
		catch (...)
		{
			outEntries.clear();
			return false;
		}
	}

	bool AssetScanSnapshotCodec::Save(const std::filesystem::path& libraryDirectory,
		const std::unordered_map<std::string, AssetScanFileEntry>& entries)
	{
		PersistedMap map;
		map.reserve(entries.size());
		for (const auto& [key, entry] : entries)
		{
			PersistedFileState state;
			state.RelativePath = PathToUTF8(entry.RelativePath.lexically_normal());
			std::replace(state.RelativePath.begin(), state.RelativePath.end(), '\\', '/');
			state.FileSize = entry.FileSize;
			state.WriteTimeTicks = entry.WriteTimeTicks;
			if (AssetScanManifest::IsValidSHA256Hex(entry.ContentSHA256))
				state.ContentSHA256 = entry.ContentSHA256;
			map.insert_or_assign(key, std::move(state));
		}
		return SavePersisted(libraryDirectory, map);
	}

	bool AssetScanSnapshotCodec::SavePersisted(const std::filesystem::path& libraryDirectory,
		const PersistedMap& entries)
	{
		if (libraryDirectory.empty())
			return false;
		std::error_code ec;
		std::filesystem::create_directories(libraryDirectory, ec);
		if (ec)
			return false;

		std::vector<const PersistedFileState*> sorted;
		sorted.reserve(entries.size());
		for (const auto& [key, state] : entries)
		{
			(void)key;
			sorted.push_back(&state);
		}
		std::sort(sorted.begin(), sorted.end(), [](const PersistedFileState* a, const PersistedFileState* b)
		{
			return a->RelativePath < b->RelativePath;
		});

		YAML::Emitter out;
		out << YAML::BeginMap
			<< YAML::Key << "SchemaVersion" << YAML::Value << AssetScanSnapshotSchemaVersion
			<< YAML::Key << "CacheVersion" << YAML::Value << AssetScanSnapshotCacheVersion
			<< YAML::Key << "Files" << YAML::Value << YAML::BeginSeq;
		for (const PersistedFileState* state : sorted)
		{
			out << YAML::Flow << YAML::BeginMap
				<< YAML::Key << "Path" << YAML::Value << state->RelativePath
				<< YAML::Key << "Size" << YAML::Value << state->FileSize
				<< YAML::Key << "WriteTime" << YAML::Value << state->WriteTimeTicks;
			if (!state->ContentSHA256.empty())
				out << YAML::Key << "SHA256" << YAML::Value << state->ContentSHA256;
			out << YAML::EndMap;
		}
		out << YAML::EndSeq << YAML::EndMap;
		if (!out.good())
			return false;

		std::string writeError;
		return FileSystem::WriteFileAtomically(GetSnapshotPath(libraryDirectory),
			out.c_str(), writeError);
	}

	bool AssetScanSnapshotCodec::BuildSharedManifest(
		const std::filesystem::path& assetRoot,
		const std::filesystem::path& libraryRoot,
		AssetScanManifest& outManifest,
		const std::function<bool()>& cancellationRequested,
		const std::function<void(uint64_t processed)>& progressCallback)
	{
		const auto startTime = std::chrono::steady_clock::now();
		outManifest.AssetRoot = assetRoot.lexically_normal();
		outManifest.LibraryRoot = libraryRoot.lexically_normal();
		outManifest.Entries.clear();
		outManifest.TotalFiles = 0;
		outManifest.MetaFiles = 0;
		outManifest.StatChangedFiles = 0;
		outManifest.SnapshotMatchedFiles = 0;
		outManifest.HashedFiles = 0;
		outManifest.HashedBytes = 0;
		outManifest.Complete = true;
		outManifest.SnapshotLoaded = false;
		outManifest.SnapshotValid = false;

		std::error_code ec;
		if (outManifest.AssetRoot.empty() || !std::filesystem::is_directory(outManifest.AssetRoot, ec) || ec)
		{
			outManifest.Complete = false;
			return false;
		}

		PersistedMap persisted;
		const std::filesystem::path snapshotPath = GetSnapshotPath(libraryRoot);
		std::error_code existsEc;
		if (!libraryRoot.empty() && std::filesystem::exists(snapshotPath, existsEc) && !existsEc)
		{
			outManifest.SnapshotLoaded = true;
			outManifest.SnapshotValid = Load(libraryRoot, persisted);
		}

		std::filesystem::recursive_directory_iterator it(outManifest.AssetRoot,
			std::filesystem::directory_options::none, ec);
		const std::filesystem::recursive_directory_iterator end;
		if (ec)
		{
			outManifest.Complete = false;
			return false;
		}

		while (it != end)
		{
			if (cancellationRequested && cancellationRequested())
			{
				outManifest.Complete = false;
				return false;
			}

			const std::filesystem::path entryPath = it->path();
			if (IsReparsePointFast(entryPath))
			{
				outManifest.Complete = false;
				std::error_code dirEc;
				if (it->is_directory(dirEc) && it.recursion_pending())
					it.disable_recursion_pending();
				it.increment(ec);
				if (ec) { outManifest.Complete = false; break; }
				continue;
			}

			std::error_code statusEc;
			const std::filesystem::file_status st = it->symlink_status(statusEc);
			if (statusEc)
			{
				outManifest.Complete = false;
			}
			else if (std::filesystem::is_directory(st))
			{
				if (IsVersionControlDir(entryPath.filename()) && it.recursion_pending())
					it.disable_recursion_pending();
			}
			else if (std::filesystem::is_regular_file(st) && !std::filesystem::is_symlink(st)
				&& !IsMetadataTemporaryFile(entryPath))
			{
				const std::filesystem::path relative = entryPath.lexically_relative(outManifest.AssetRoot).lexically_normal();
				if (relative.empty() || relative == "." || (*relative.begin() == ".."))
				{
					outManifest.Complete = false;
				}
				else
				{
					std::error_code statEc;
					const uint64_t fileSize = static_cast<uint64_t>(std::filesystem::file_size(entryPath, statEc));
					const auto writeTime = !statEc ? std::filesystem::last_write_time(entryPath, statEc)
						: std::filesystem::file_time_type{};
					if (statEc)
					{
						outManifest.Complete = false;
					}
					else
					{
						AssetScanFileEntry entry;
						entry.AbsolutePath = entryPath;
						entry.RelativePath = relative;
						entry.FileSize = fileSize;
						entry.WriteTime = writeTime;
						entry.WriteTimeTicks = AssetScanManifest::FileWriteTimeToTicks(writeTime);
						entry.IsMetaFile = AssetRegistry::IsMetaFile(entryPath);

						const std::string key = AssetScanManifest::MakeFileKey(relative);
						if (outManifest.SnapshotValid)
						{
							const auto found = persisted.find(key);
							if (found != persisted.end()
								&& found->second.FileSize == entry.FileSize
								&& found->second.WriteTimeTicks == entry.WriteTimeTicks
								&& AssetScanManifest::IsValidSHA256Hex(found->second.ContentSHA256))
							{
								entry.ContentSHA256 = found->second.ContentSHA256;
								entry.StatChanged = false;
								entry.ContentVerified = false;
								++outManifest.SnapshotMatchedFiles;
							}
							else
							{
								entry.StatChanged = true;
								entry.ContentVerified = false;
								++outManifest.StatChangedFiles;
							}
						}
						else
						{
							entry.StatChanged = true;
							entry.ContentVerified = false;
							++outManifest.StatChangedFiles;
						}

						++outManifest.TotalFiles;
						if (entry.IsMetaFile)
							++outManifest.MetaFiles;
						outManifest.Entries.insert_or_assign(key, std::move(entry));

						if (progressCallback && (outManifest.TotalFiles % 32 == 0))
							progressCallback(outManifest.TotalFiles);
					}
				}
			}

			it.increment(ec);
			if (ec)
			{
				outManifest.Complete = false;
				break;
			}
		}

		if (progressCallback)
			progressCallback(outManifest.TotalFiles);
		outManifest.ScanMs = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - startTime).count();
		return true;
	}

}
