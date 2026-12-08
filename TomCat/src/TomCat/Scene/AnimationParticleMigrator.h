#pragma once

#include "TomCat/Core/Base.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace TomCat::Migration {

	enum class ConflictSeverity : uint8_t
	{
		Info = 0,
		Warning = 1,
		BlockingError = 2
	};

	struct MigrationEntry
	{
		ConflictSeverity Severity = ConflictSeverity::Info;
		std::string Code;
		std::filesystem::path RelativePath;
		uint64_t EntityUUID = 0;
		std::string EntityName;
		std::string Message;
	};

	struct MigratedFileRecord
	{
		std::filesystem::path RelativePath;
		uint64_t SourceHash = 0;
		uint64_t OutputHash = 0;
		std::string Kind; // "Scene", "Prefab", "AnimatorController"
		bool Changed = false;
	};

	struct MigrationOptions
	{
		std::filesystem::path ProjectRoot;
		std::filesystem::path StagingOutputDir;
		std::filesystem::path BackupDir;
		bool AnalyzeOnly = true;
		bool ApplyInPlace = false;
		bool UpgradeSimulationBehavior = false;
	};

	struct MigrationReport
	{
		bool Succeeded = false;
		bool HasBlockingConflicts = false;
		std::string EngineBaseline;
		uint32_t SceneSchemaVersion = 0;
		std::vector<MigratedFileRecord> Files;
		std::vector<MigrationEntry> Diagnostics;
		std::vector<std::string> ScriptAdvisories;
		std::filesystem::path JournalPath;
		std::filesystem::path MappingTablePath;
		std::string Error;
	};

	class AnimationParticleMigrator final
	{
	public:
		// Compute deterministic 64-bit FNV-1a hash of file contents for concurrent-edit detection.
		static bool HashFile(const std::filesystem::path& path, uint64_t& outHash, std::string& outError);

		// Run explicit analysis, optional isolated staging conversion + validation, and optional
		// backup-journaled apply. Never modifies source files unless ApplyInPlace == true and
		// AnalyzeOnly == false and all validations + source hash checks pass.
		static MigrationReport Run(const MigrationOptions& options);

		// Recover an interrupted Apply transaction from its migration journal.
		static bool RecoverFromJournal(const std::filesystem::path& journalPath, std::string& outError);
	};

}
