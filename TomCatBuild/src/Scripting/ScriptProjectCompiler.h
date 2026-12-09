#pragma once

#include "TomCat/Core/Base.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace TomCat {

	class Project;

	enum class ScriptBuildProfile : uint8_t { Development, Production };

	enum class ScriptBuildState : uint8_t
	{
		Unconfigured = 0,
		Dirty,
		Building,
		Succeeded,
		Failed
	};

	struct ScriptCompilerDiagnostic
	{
		enum class Severity : uint8_t
		{
			Info = 0,
			Warning,
			Error
		};

		Severity Level = Severity::Info;
		std::string Code;
		std::string Message;
		std::filesystem::path File;
		uint32_t Line = 0;
		uint32_t Column = 0;
	};

	struct ScriptBuildResult
	{
		bool Succeeded = false;
		bool SourceChangedDuringBuild = false;
		int ExitCode = -1;
		std::string SourceHash;
		std::string BuildID;
		std::filesystem::path AssemblyPath;
		std::filesystem::path PdbPath;
		// Script manifest read from the candidate during validation. Callers use
		// it instead of hosting the assembly again just to read the metadata.
		std::string ManifestJson;
		std::vector<ScriptCompilerDiagnostic> Diagnostics;
	};

	class ScriptProjectCompiler
	{
	public:
		using DiagnosticCallback = std::function<void(const ScriptCompilerDiagnostic&)>;

		void SetDiagnosticCallback(DiagnosticCallback callback)
		{
			m_DiagnosticCallback = std::move(callback);
		}

		// Explicit references are primarily for a packaged Editor. When omitted,
		// development builds discover either Managed/*.dll beside the executable or
		// the Managed project files in a repository ancestor.
		bool Configure(const Ref<Project>& project,
			std::filesystem::path managedApiReference = {},
			std::filesystem::path generatorReference = {},
            ScriptBuildProfile profile = ScriptBuildProfile::Development);
		void Reset();

		// UI polling uses the registry maintained by the import watcher. Explicit
		// builds still request a synchronous refresh before collecting sources.
		bool RefreshSourceState(bool refreshRegistry = true);
		// Nonblocking editor polling. Copies registry paths on the owner thread;
		// file enumeration/stat/content checks use an isolated worker snapshot.
		// True means a completed result was published, false means still pending.
		bool PollSourceState();
		ScriptBuildResult CompileNow();
		bool EnsureCurrentBuild();
		// Starts an isolated worker build from a main-thread source snapshot. The
		// completed candidate is only promoted by PollCompile on the configuring
		// thread, after checking that the project generation and source hash still
		// match.
		bool StartCompile(bool force = false);
		bool PollCompile(ScriptBuildResult& result);
		bool IsCompileInProgress() const { return m_AsyncJob != nullptr; }

		ScriptBuildState GetState() const { return m_State; }
		bool IsCurrentSourceBuilt() const;
		const std::string& GetCurrentSourceHash() const { return m_CurrentSourceHash; }
		const std::string& GetLastGoodSourceHash() const { return m_LastGoodSourceHash; }
		const std::filesystem::path& GetLastGoodAssemblyPath() const
		{
			return m_LastGoodAssemblyPath;
		}
		const std::string& GetLastGoodBuildID() const { return m_LastGoodBuildID; }
		std::filesystem::path GetManagedRuntimeDirectory() const;
		const std::filesystem::path& GetDotNetExecutable() const
		{
			return m_DotNetExecutable;
		}
		[[nodiscard]] double GetLastSdkCheckMs() const noexcept { return m_LastSdkCheckMs; }
		[[nodiscard]] double GetLastSourceCheckMs() const noexcept { return m_LastSourceCheckMs; }
		// Diagnostics: source checks served by the stat signature versus content reads.
		[[nodiscard]] uint64_t GetSourceHashCacheHits() const noexcept { return m_SourceHashCacheHits; }
		[[nodiscard]] uint64_t GetSourceHashContentReads() const noexcept { return m_SourceHashContentReads; }
		// Thread-safe, process-cached .NET 10 SDK probe suitable for background prechecks.
		[[nodiscard]] static bool PrecheckDotNet10Sdk(
			std::filesystem::path& outExecutable, double& outMs, std::string& outError);

	private:
		struct ScriptSource
		{
			uint64_t Handle = 0;
			std::filesystem::path AbsolutePath;
			std::filesystem::path ProjectRelativePath;
		};

		struct AsyncCompileJob
		{
			uint64_t ConfigurationGeneration = 0;
			std::atomic<bool> Complete = false;
			std::mutex ResultMutex;
			ScriptBuildResult Result;
			std::vector<ScriptSource> Sources;
		};

		bool EnumerateSources(std::vector<ScriptSource>& sources, bool checkFiles = true) const;
		struct SourceCheckJob {
			std::atomic<bool> Complete = false;
			std::shared_ptr<ScriptProjectCompiler> Worker;
			std::vector<ScriptSource> Sources;
			std::string Error;
		};
		// allowStatCache reuses the previous content hash when the size and write time
		// of every input are unchanged; explicit builds always rehash contents.
		std::string ComputeSourceHash(const std::vector<ScriptSource>& sources,
			bool allowStatCache = false) const;
		std::vector<std::filesystem::path> CollectDependencyInputs() const;
		bool ResolveManagedReferences(bool bootstrapIfMissing = false,
			std::vector<ScriptCompilerDiagnostic>* diagnostics = nullptr);
		ScriptBuildResult CompileCandidate(std::vector<ScriptSource> sources,
			std::string sourceHash, std::string buildID);
		bool FinalizeCandidate(ScriptBuildResult& result,
			const std::vector<ScriptSource>& sources);
		bool WriteGeneratedProject(const std::vector<ScriptSource>& sources,
			const std::string& buildID, const std::filesystem::path& buildDirectory,
			std::string& errorMessage) const;
		bool WriteScriptAssetMap(const std::vector<ScriptSource>& sources,
			std::string& errorMessage) const;
		bool LoadLastGood();
		bool StoreLastGood(const ScriptBuildResult& result, std::string& errorMessage);
		void Emit(const ScriptCompilerDiagnostic& diagnostic) const;

	private:
		ScriptBuildProfile m_Profile = ScriptBuildProfile::Development;
		Ref<Project> m_Project;
		std::filesystem::path m_ScriptProjectDirectory;
		std::filesystem::path m_AssembliesDirectory;
		std::filesystem::path m_ManagedApiReference;
		std::filesystem::path m_GeneratorReference;
		std::filesystem::path m_ManagedSolution;
		std::filesystem::path m_ManagedRuntimeDirectory;
		std::filesystem::path m_DotNetExecutable;
		bool m_ManagedApiIsProject = false;
		bool m_GeneratorIsProject = false;
		ScriptBuildState m_State = ScriptBuildState::Unconfigured;
		std::string m_CurrentSourceHash;
		std::string m_LastGoodSourceHash;
		std::string m_LastGoodBuildID;
		std::filesystem::path m_LastGoodAssemblyPath;
		double m_LastSdkCheckMs = 0.0;
		double m_LastSourceCheckMs = 0.0;
		DiagnosticCallback m_DiagnosticCallback;
		std::shared_ptr<AsyncCompileJob> m_AsyncJob;
		std::shared_ptr<SourceCheckJob> m_SourceCheckJob;
		uint64_t m_ConfigurationGeneration = 0;
		mutable std::string m_SourceStatSignature;
		mutable std::string m_SourceStatHash;
		mutable uint64_t m_SourceHashCacheHits = 0;
		mutable uint64_t m_SourceHashContentReads = 0;
	};

}
