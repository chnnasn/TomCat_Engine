#include <TomCat.h>

#include "Build/BuildPipeline.h"
#include "PakInspect.h"

#include "TomCat/Asset/AssetJobSystem.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Editor/EditorRecoveryService.h"
#include "TomCat/Lighting/LightmapBaker.h"
#include "TomCat/Scene/OpenWorldToolchain.h"
#include "TomCat/Project/Project.h"
#include "TomCat/Module/ModuleOrder.h"
#include "TomCat/Asset/TextureArtifact.h"
#include "TomCat/Asset/ContentHash.h"
#include "TomCat/Core/Version.h"
#include "TomCat/Scene/AnimationParticleMigrator.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#ifdef TC_PLATFORM_WINDOWS
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#include <Windows.h>
#endif

namespace {

	std::filesystem::path ExecutableDirectory()
	{
#ifdef TC_PLATFORM_WINDOWS
		std::vector<wchar_t> buffer(MAX_PATH);
		for (;;)
		{
			const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
				static_cast<DWORD>(buffer.size()));
			if (length == 0)
				return {};
			if (length < buffer.size() - 1)
				return std::filesystem::path(
					std::wstring(buffer.data(), length)).parent_path();
			if (buffer.size() >= 32768)
				return {};
			buffer.resize(buffer.size() * 2);
		}
#else
		return TomCat::ApplicationPaths::GetExecutablePath().value_or(std::filesystem::path{}).parent_path();
#endif
	}

	enum class Command { Help, Modules, Texture, Cook, Build, Pak, FixScene, MigrateVfx, BakeLightmaps, BuildHlod };

	struct Options
	{
		Command Operation = Command::Help;
        std::filesystem::path TextureInput;
        std::string Platform;
        bool Linear=false, WriteModuleLock=false, CheckModuleLock=false;
		std::filesystem::path ProjectPath;
		std::filesystem::path OutputPath;
		std::filesystem::path TemplatePath;
		std::filesystem::path ScenePath;
		std::filesystem::path BackupPath;
		std::filesystem::path RecoverJournalPath;
		TomCat::CLI::PakInspectOptions Pak;
        bool ShowAssetReport = false;
        bool AnalyzeOnly = false;
        bool ApplyInPlace = false;
        bool UpgradeSimulation = false;
        bool IncrementalBake = false;
        TomCat::LightmapBakeSettings BakeSettings;
        TomCat::ScriptBuildProfile Profile = TomCat::ScriptBuildProfile::Production;
		std::string Error;
	};

	void PrintHelp()
	{
		std::cout
			<< "TomCatCLI - deterministic headless project build/cook\n\n"
			<< "Usage:\n"
            << "  TomCatCLI modules     --project <Project.tcproj> [--write-lock|--check-lock]\n"
            << "  TomCatCLI texture     --input <image> --platform <android-arm64|ios-arm64|macos-arm64|macos-x64|linux-x64|windows-x64> --output <file.tctex> [--linear]\n"
			<< "  TomCatCLI cook        --project <Project.tcproj> [--output <Game.tcpak>] [--development]\n"
			<< "  TomCatCLI build       --project <Project.tcproj> [--template <directory>] [--development]\n"
			<< "  TomCatCLI pak         --inspect <Game.tcpak> [--dump-textures <dir>] [--dump-scenes <dir>]\n"
			<< "  TomCatCLI fix-scene   --scene <level.tomcat> [--output <repaired.tomcat>]\n"
			<< "  TomCatCLI bake-lightmaps --scene <level.tomcat> [--output <level.tclm>] [--resolution <256>]\n"
			<< "                           [--samples <32>] [--bounces <2>] [--seed <1337>] [--incremental]\n"
			<< "  TomCatCLI build-hlod  --scene <world.tcworld> [--incremental]\n"
			<< "  TomCatCLI migrate-vfx --project <ProjectRootOrTcproj> [--analyze-only] [--output <stagingDir>]\n"
			<< "                        [--apply] [--backup <backupDir>] [--upgrade-simulation]\n"
			<< "                        [--recover <migration-journal.yaml>]\n\n"
			<< "fix-scene rewrites a scene so both representations agree: when a\n"
			<< "hand-edited legacy field disagrees with its registry payload, the\n"
			<< "payload wins and both sides are written back in agreement.\n\n"
			<< "migrate-vfx explicitly upgrades legacy SpriteAnimator / Animator3D / ParticleSystem2D /\n"
			<< "ParticleSystem3D components and v1 AnimatorController assets to the unified format.\n"
			<< "By default it stages validated output into --output without overwriting source files.\n\n"
			<< "pak --inspect validates and lists a cooked package: manifest, build scenes,\n"
			<< "every entry, scene entities with components and sprite references, and\n"
			<< "texture/sprite descriptors. --dump-textures writes each texture as PNG\n"
			<< "(Sprite slices cropped); --dump-scenes writes the cooked scene YAML.\n\n"
			<< "Use --asset-report with cook or build to print package membership and inclusion paths.\n"
			<< "Both commands compile and validate the current C# sources first. Projects\n"
			<< "and assets must use the current format; older formats are rejected.\n";
	}

	bool MakeAbsolute(std::filesystem::path& path, std::string_view option,
		std::string& error)
	{
		if (path.empty())
			return true;
		std::error_code pathError;
		const std::filesystem::path absolute =
			std::filesystem::absolute(path, pathError);
		if (pathError)
		{
			error = "could not resolve " + std::string(option) + " path: " +
				pathError.message();
			return false;
		}
		path = absolute.lexically_normal();
		return true;
	}

    int RunModules(const Options& options)
    {
        using namespace TomCat;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(options.ProjectPath,ec)) { std::cerr<<"Project not found\n"; return 2; }
        std::vector<std::pair<std::filesystem::path,ModuleManifest>> modules;
        std::string error;
        if (!ModuleSystem::DiscoverModules(options.ProjectPath.parent_path(),modules,error))
        { std::cerr<<error<<'\n'; return 1; }
        const auto root=options.ProjectPath.parent_path();
        const auto lockPath=root/"ProjectSettings"/"Modules.lock";
        std::string lock="TomCat Modules v1 "+std::string(Version::EngineBuildID)+"\n";
        for (const auto& [path,m]:modules) {
            std::cout<<m.Name<<" "<<m.Version<<(m.Enabled ? (m.Runtime ? " runtime" : " editor") : " disabled")<<'\n';
            if (!m.Enabled) continue;
            if (!m.EngineBuildID.empty() && m.EngineBuildID!=Version::EngineBuildID)
            { std::cerr<<"Engine build mismatch: "<<m.Name<<'\n'; return 1; }
            auto files=m.RuntimeFiles;
            files.push_back(m.Library);
            files.push_back(path.filename());
            for (const auto& file:files)
            {
                const auto absolute=path.parent_path()/file;
                if (!std::filesystem::is_regular_file(absolute,ec))
                { std::cerr<<"Missing file in "<<m.Name<<": "<<PathToUTF8(file)<<'\n'; return 1; }
                if (!options.WriteModuleLock && !options.CheckModuleLock) continue;
                std::string digest;
                if (!ComputeFileContentSHA256(absolute,digest,error)) { std::cerr<<error<<'\n'; return 1; }
                const auto relative=absolute.lexically_normal().lexically_relative(root).generic_u8string();
                lock+=digest+"  "+m.Name+"  ";
                lock.append(reinterpret_cast<const char*>(relative.data()),relative.size());
                lock+='\n';
            }
        }
        for (auto host:{TomCatModule::HostKind::Editor,TomCatModule::HostKind::Player}) {
            std::vector<size_t> order;
            if (!ResolveModuleOrder(modules,host,order,error)) { std::cerr<<error<<'\n'; return 1; }
            std::cout<<(host==TomCatModule::HostKind::Editor ? "Editor order" : "Player order");
            for (auto i:order) std::cout<<" "<<modules[i].second.Name;
            std::cout<<'\n';
        }
        if (options.WriteModuleLock)
        {
            if (!FileSystem::WriteFileAtomically(lockPath,lock,error)) { std::cerr<<error<<'\n'; return 1; }
            std::cout<<"Wrote ProjectSettings/Modules.lock\n";
        }
        if (options.CheckModuleLock)
        {
            std::ifstream input(lockPath,std::ios::binary);
            if (!input || std::filesystem::file_size(lockPath,ec)!=lock.size() || ec)
            { std::cerr<<"Missing or outdated Modules.lock\n"; return 1; }
            std::string expected(lock.size(),'\0');
            if (!input.read(expected.data(),expected.size()) || expected!=lock)
            { std::cerr<<"Module files changed since lock was written\n"; return 1; }
            std::cout<<"Module lock verified\n";
        }
        return 0;
    }

    int RunTexture(const Options& options)
    {
        using namespace TomCat;
        const auto& target=options.Platform;
        if (target!="android-arm64" && target!="ios-arm64" && target!="macos-arm64"
            && target!="macos-x64" && target!="linux-x64" && target!="windows-x64")
        { std::cerr<<"Unknown texture target\n"; return 2; }
        std::error_code ec;
        if (std::filesystem::exists(options.OutputPath,ec) || ec)
        { std::cerr<<"Choose a new output file\n"; return 2; }
        std::ifstream input(options.TextureInput,std::ios::binary|std::ios::ate);
        const auto length=input.tellg();
        if (!input || length<=0 || length>256*1024*1024) { std::cerr<<"Invalid image or larger than 256 MiB\n"; return 1; }
        std::vector<uint8_t> source(static_cast<size_t>(length)),bytes;
        if (!input.seekg(0).read(reinterpret_cast<char*>(source.data()),source.size())) return 1;
        AssetImportSettings settings;
        settings["colorSpace"]=options.Linear?"Linear":"sRGB";
        if (target=="macos-arm64") settings["compression"]="ASTC4x4";
        std::string error;
        TextureArtifactView view;
        if (!BuildTextureArtifact(source,settings,target,bytes,error) || !ParseTextureArtifact(bytes,view,error)
            || !FileSystem::WriteFileAtomically(options.OutputPath,{reinterpret_cast<const char*>(bytes.data()),bytes.size()},error))
        { std::cerr<<error<<'\n'; return 1; }
        std::cout<<target<<" "<<TextureArtifactFormatName(view.Format)<<" "<<view.Width<<"x"<<view.Height
            <<" mips="<<view.Mips.size()<<" bytes="<<bytes.size()<<'\n';
        return 0;
    }

    Options ParseOptions(const std::vector<std::string>& argv)
	{
		const int argc = static_cast<int>(argv.size());
		Options result;
		if (argc < 2)
			return result;
		const std::string command(argv[1]);
		if (command == "modules") result.Operation=Command::Modules;
        else if (command == "texture") result.Operation=Command::Texture;
        else if (command == "cook") result.Operation = Command::Cook;
		else if (command == "build") result.Operation = Command::Build;
		else if (command == "pak") result.Operation = Command::Pak;
		else if (command == "fix-scene") result.Operation = Command::FixScene;
		else if (command == "migrate-vfx") result.Operation = Command::MigrateVfx;
		else if (command == "bake-lightmaps") result.Operation = Command::BakeLightmaps;
		else if (command == "build-hlod") result.Operation = Command::BuildHlod;
		else if (command == "help" || command == "--help" || command == "-h")
			return result;
		else
		{
			result.Error = "unknown command";
			return result;
		}
		for (int index = 2; index < argc; ++index)
		{
			const std::string option(argv[index]);
			auto value = [&]() -> std::optional<std::filesystem::path>
			{
				if (++index >= argc) return std::nullopt;
				return TomCat::UTF8ToPath(argv[index]);
			};
			if (result.Operation == Command::Pak)
			{
				std::filesystem::path* target = option == "--inspect" ? &result.Pak.PackagePath
					: option == "--dump-textures" ? &result.Pak.DumpTexturesDirectory
					: option == "--dump-scenes" ? &result.Pak.DumpScenesDirectory : nullptr;
				if (!target)
				{
					result.Error = "unknown pak option: " + option;
					return result;
				}
				const auto parsed = value();
				if (!parsed || parsed->empty()) { result.Error = option + " requires a path"; return result; }
				*target = *parsed;
				continue;
			}
			if (result.Operation==Command::Modules && option!="--project")
            {
                if (option=="--write-lock") result.WriteModuleLock=true;
                else if (option=="--check-lock") result.CheckModuleLock=true;
                else { result.Error="invalid modules option"; return result; }
                if (result.WriteModuleLock && result.CheckModuleLock)
                { result.Error="choose either --write-lock or --check-lock"; return result; }
                continue;
            }
            if (result.Operation==Command::Texture && option!="--output")
            {
                if (option=="--linear") result.Linear=true;
                else if (option=="--platform" && index+1<argc) result.Platform=argv[++index];
                else if (option=="--input" && index+1<argc) result.TextureInput=TomCat::UTF8ToPath(argv[++index]);
                else { result.Error="unknown or incomplete texture option: "+option; return result; }
                continue;
            }
            if (option == "--development") result.Profile = TomCat::ScriptBuildProfile::Development;
            else if (option == "--asset-report") result.ShowAssetReport = true;
            else if (option == "--analyze-only") result.AnalyzeOnly = true;
            else if (option == "--apply") result.ApplyInPlace = true;
            else if (option == "--upgrade-simulation") result.UpgradeSimulation = true;
            else if (option == "--backup")
            {
                const auto parsed = value();
                if (!parsed) { result.Error = "--backup requires a path"; return result; }
                result.BackupPath = *parsed;
            }
            else if (option == "--recover")
            {
                const auto parsed = value();
                if (!parsed) { result.Error = "--recover requires a path"; return result; }
                result.RecoverJournalPath = *parsed;
            }
            else if (option == "--project")
			{
				const auto parsed = value();
				if (!parsed) { result.Error = "--project requires a path"; return result; }
				result.ProjectPath = *parsed;
			}
			else if (option == "--output")
			{
				const auto parsed = value();
				if (!parsed) { result.Error = "--output requires a path"; return result; }
				result.OutputPath = *parsed;
			}
			else if (option == "--scene")
			{
				const auto parsed = value();
				if (!parsed) { result.Error = "--scene requires a path"; return result; }
				result.ScenePath = *parsed;
			}
			else if (option == "--template")
			{
				const auto parsed = value();
				if (!parsed) { result.Error = "--template requires a path"; return result; }
				result.TemplatePath = *parsed;
			}
			else if (option == "--incremental")
			{
				result.IncrementalBake = true;
			}
			else if (option == "--resolution" || option == "--samples" || option == "--bounces" || option == "--seed")
			{
				if (++index >= argc) { result.Error = option + " requires a positive integer"; return result; }
				try {
					const unsigned long parsed = std::stoul(argv[index]);
					if (option == "--resolution") result.BakeSettings.AtlasResolution = static_cast<uint32_t>(parsed);
					else if (option == "--samples") result.BakeSettings.SamplesPerTexel = static_cast<uint32_t>(parsed);
					else if (option == "--bounces") result.BakeSettings.Bounces = static_cast<uint32_t>(parsed);
					else result.BakeSettings.Seed = static_cast<uint32_t>(parsed);
				} catch (...) {
					result.Error = option + " must be an integer";
					return result;
				}
			}
			else
			{
				result.Error = "unknown option: " + TomCat::PathToUTF8(option);
				return result;
			}
		}
        if (result.Operation==Command::Texture)
        {
            if (result.TextureInput.empty() || result.Platform.empty() || result.OutputPath.extension()!=".tctex")
                result.Error="texture requires --input, --platform and --output <file.tctex>";
            else if (MakeAbsolute(result.TextureInput,"--input",result.Error))
                MakeAbsolute(result.OutputPath,"--output",result.Error);
            return result;
        }
        if (result.Operation==Command::Modules)
        {
            if (result.ProjectPath.extension()!=".tcproj") result.Error="modules requires --project <Project.tcproj>";
            else MakeAbsolute(result.ProjectPath,"--project",result.Error);
            return result;
        }
        if (result.Operation == Command::Pak)
        {
			if (result.Pak.PackagePath.empty())
				result.Error = "pak requires --inspect <Game.tcpak>";
			else if (!MakeAbsolute(result.Pak.PackagePath, "--inspect", result.Error)
				|| !MakeAbsolute(result.Pak.DumpTexturesDirectory, "--dump-textures", result.Error)
				|| !MakeAbsolute(result.Pak.DumpScenesDirectory, "--dump-scenes", result.Error))
				return result;
			return result;
		}
		if (result.Operation == Command::FixScene)
		{
			if (result.ScenePath.empty())
				result.Error = "fix-scene requires --scene <path>";
			else if (!result.TemplatePath.empty())
				result.Error = "--template is valid only for build";
			else if (!result.ProjectPath.empty())
				result.Error = "--project is valid only for cook and build";
			else if (!MakeAbsolute(result.ScenePath, "--scene", result.Error)
				|| !MakeAbsolute(result.OutputPath, "--output", result.Error))
				return result;
			return result;
		}
		if (result.Operation == Command::BakeLightmaps)
		{
			if (result.ScenePath.empty())
				result.Error = "bake-lightmaps requires --scene <path>";
			else if (!MakeAbsolute(result.ScenePath, "--scene", result.Error)
				|| !MakeAbsolute(result.OutputPath, "--output", result.Error))
				return result;
			if (result.OutputPath.empty()) {
				result.OutputPath = result.ScenePath;
				result.OutputPath.replace_extension(".tclm");
			}
			return result;
		}
		if (result.Operation == Command::BuildHlod)
		{
			if (result.ScenePath.empty())
				result.Error = "build-hlod requires --scene <WorldManifest.tcworld>";
			else if (!MakeAbsolute(result.ScenePath, "--scene", result.Error)
				|| !MakeAbsolute(result.ProjectPath, "--project", result.Error)
				|| !MakeAbsolute(result.OutputPath, "--output", result.Error))
				return result;
			return result;
		}
		if (result.Operation == Command::MigrateVfx)
		{
			if (!result.RecoverJournalPath.empty())
			{
				(void)MakeAbsolute(result.RecoverJournalPath, "--recover", result.Error);
				return result;
			}
			if (result.ProjectPath.empty())
				result.Error = "migrate-vfx requires --project <ProjectRootOrTcproj>";
			else if (!MakeAbsolute(result.ProjectPath, "--project", result.Error)
				|| !MakeAbsolute(result.OutputPath, "--output", result.Error)
				|| !MakeAbsolute(result.BackupPath, "--backup", result.Error))
				return result;
			return result;
		}
		if (result.ProjectPath.empty())
			result.Error = "--project is required";
		if (result.Operation == Command::Cook && !result.TemplatePath.empty())
			result.Error = "--template is valid only for build";
		if (result.Operation == Command::Build && !result.OutputPath.empty())
			result.Error = "--output is valid only for cook; build publishes to the project Build directory";
		if (result.Error.empty() &&
			(!MakeAbsolute(result.ProjectPath, "--project", result.Error) ||
				!MakeAbsolute(result.OutputPath, "--output", result.Error) ||
				!MakeAbsolute(result.TemplatePath, "--template", result.Error)))
			return result;
		return result;
	}

	// Exit codes are documented in Tools/TomCatCLI/README.md.
	int ExitCodeFor(TomCat::Build::BuildFailure failure)
	{
		using TomCat::Build::BuildFailure;
		switch (failure)
		{
			case BuildFailure::EntryScene: return 7;
			case BuildFailure::ManagedCompile: return 8;
			case BuildFailure::Cook: return 9;
			case BuildFailure::ArtifactRead: return 11;
			case BuildFailure::PlayerBuild: return 12;
			case BuildFailure::None: break;
		}
		return 1;
	}

	// fix-scene rewrites a scene through the registry: decoding repairs any
	// legacy field that disagrees with its registry payload (the payload wins),
	// and the re-encode writes both representations back in agreement. The
	// command needs no project because scene assets are referenced by handle.
	int RunFixScene(const Options& options)
	{
		std::ifstream input(options.ScenePath, std::ios::binary);
		if (!input)
		{
			std::cerr << "fix-scene: could not read " << options.ScenePath.string()
				<< '\n';
			return 14;
		}
		const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)),
			std::istreambuf_iterator<char>());
		// Windows refuses to replace a file that is still open, so release the
		// read handle before the atomic write below.
		input.close();
		auto scene = TomCat::CreateRef<TomCat::Scene>();
		TomCat::SceneSerializer serializer(scene);
		// resolveAssets=false keeps the command headless: sprites stay as
		// handles, so no texture or graphics device is touched while the
		// registry payload repairs the legacy fields.
		if (!serializer.DeserializeDocument(bytes, options.ScenePath, false))
		{
			std::cerr << "fix-scene: scene could not be decoded: "
				<< options.ScenePath.string() << '\n';
			return 14;
		}
		std::string document;
		std::string error;
		if (!serializer.SerializeDocument(document, error))
		{
			std::cerr << "fix-scene: re-encode failed: " << error << '\n';
			return 14;
		}
		const std::filesystem::path output = options.OutputPath.empty()
			? options.ScenePath : options.OutputPath;
		std::string writeError;
		if (!TomCat::FileSystem::WriteFileAtomically(output, document, writeError))
		{
			std::cerr << "fix-scene: could not write " << output.string()
				<< ": " << writeError << '\n';
			return 14;
		}
		std::cout << "Scene reconciled: " << output.string() << '\n';
		return 0;
	}

	int RunMigrateVfx(const Options& options)
	{
		if (!options.RecoverJournalPath.empty())
		{
			std::string err;
			if (!TomCat::Migration::AnimationParticleMigrator::RecoverFromJournal(
				options.RecoverJournalPath, err))
			{
				std::cerr << "migrate-vfx --recover failed: " << err << '\n';
				return 16;
			}
			std::cout << "Recovered project from migration journal: "
				<< options.RecoverJournalPath.string() << '\n';
			return 0;
		}

		TomCat::Migration::MigrationOptions opts;
		opts.ProjectRoot = std::filesystem::is_regular_file(options.ProjectPath)
			? options.ProjectPath.parent_path() : options.ProjectPath;
		opts.StagingOutputDir = options.OutputPath;
		opts.BackupDir = options.BackupPath;
		opts.AnalyzeOnly = options.AnalyzeOnly;
		opts.ApplyInPlace = options.ApplyInPlace;
		opts.UpgradeSimulationBehavior = options.UpgradeSimulation;

		const auto report = TomCat::Migration::AnimationParticleMigrator::Run(opts);
		std::cout << "migrate-vfx baseline=" << report.EngineBaseline
			<< " schema=" << report.SceneSchemaVersion
			<< " files=" << report.Files.size()
			<< " diagnostics=" << report.Diagnostics.size()
			<< " scriptAdvisories=" << report.ScriptAdvisories.size() << '\n';
		for (const auto& d : report.Diagnostics)
		{
			const char* sev = d.Severity == TomCat::Migration::ConflictSeverity::BlockingError ? "ERROR"
				: (d.Severity == TomCat::Migration::ConflictSeverity::Warning ? "WARN" : "INFO");
			std::cout << "  [" << sev << "] " << d.Code << " (" << d.RelativePath.generic_string()
				<< " entity=" << d.EntityName << "): " << d.Message << '\n';
		}
		for (const auto& adv : report.ScriptAdvisories)
			std::cout << "  [SCRIPT] " << adv << '\n';
		if (!report.Succeeded)
		{
			std::cerr << "migrate-vfx failed: " << report.Error << '\n';
			return report.HasBlockingConflicts ? 15 : 16;
		}
		if (!report.MappingTablePath.empty())
			std::cout << "Mapping table: " << report.MappingTablePath.string() << '\n';
		if (!report.JournalPath.empty())
			std::cout << "Recovery journal: " << report.JournalPath.string() << '\n';
		return 0;
	}

	int RunBakeLightmaps(const Options& options)
	{
		auto scene = TomCat::CreateRef<TomCat::Scene>();
		TomCat::SceneSerializer serializer(scene);
		if (!serializer.Deserialize(options.ScenePath))
		{
			std::cerr << "bake-lightmaps: failed to load scene " << TomCat::PathToUTF8(options.ScenePath) << '\n';
			return 6;
		}
		const auto snapshot = TomCat::LightmapBaker::CaptureSnapshot(*scene);
		TomCat::LightmapBakeResult previous;
		bool hasPrevious = false;
		if (options.IncrementalBake && std::filesystem::is_regular_file(options.OutputPath))
		{
			std::string loadErr;
			hasPrevious = TomCat::LightmapBaker::LoadLightmapBundle(options.OutputPath, previous, loadErr);
		}
		const auto result = hasPrevious
			? TomCat::LightmapBaker::BakeIncremental(snapshot, previous, options.BakeSettings)
			: TomCat::LightmapBaker::Bake(snapshot, options.BakeSettings);
		if (!result.Succeeded)
		{
			std::cerr << "bake-lightmaps: bake failed: " << result.Error << '\n';
			return 7;
		}
		std::string saveErr;
		if (!TomCat::LightmapBaker::SaveLightmapBundle(options.OutputPath, result, saveErr))
		{
			std::cerr << "bake-lightmaps: save failed: " << saveErr << '\n';
			return 8;
		}
		std::cout << "Baked lightmaps -> " << TomCat::PathToUTF8(options.OutputPath)
			<< " (" << result.Pages.size() << " page(s), "
			<< result.RebakedInstances << " rebaked / " << result.ReusedInstances << " reused instance(s), "
			<< result.RebakedProbes << " rebaked / " << result.ReusedProbes << " reused probe(s), "
			<< result.ElapsedMs << " ms)\n";
		return 0;
	}

	int RunBuildHlod(const Options& options)
	{
		TomCat::WorldManifest manifest;
		std::string err;
		if (!manifest.LoadFromFile(options.ScenePath, &err))
		{
			std::cerr << "build-hlod: failed to load manifest: " << err << '\n';
			return 6;
		}
		const auto validation = manifest.Validate();
		if (!validation.Valid)
		{
			for (const auto& e : validation.Errors)
				std::cerr << "build-hlod: manifest error: " << e << '\n';
			return 7;
		}

		struct AssetCleanup {
			bool Mounted = false;
			~AssetCleanup() {
				if (Mounted) {
					TomCat::AssetManager::Get().Shutdown();
					TomCat::AssetJobSystem::Get().Shutdown();
				}
			}
		} assetCleanup;

		std::filesystem::path assetsRoot = options.ScenePath.parent_path();
		if (!options.ProjectPath.empty())
		{
			auto project = TomCat::Project::Load(options.ProjectPath);
			if (!project)
			{
				std::cerr << "build-hlod: failed to load project: " << TomCat::PathToUTF8(options.ProjectPath) << '\n';
				return 5;
			}
			assetsRoot = project->GetAssetPath();
			TomCat::AssetManager& assets = TomCat::AssetManager::Get();
			if (assets.SetProject(project) && assets.Refresh())
				assetCleanup.Mounted = true;
			else
			{
				std::cerr << "build-hlod: cannot mount project assets\n";
				return 5;
			}
		}

		std::vector<std::filesystem::path> sceneFiles;
		std::unordered_set<std::string> seenPaths;
		auto tryAddScene = [&](const std::filesystem::path& p) {
			std::error_code ec;
			if (p.empty() || !std::filesystem::is_regular_file(p, ec) || ec) return false;
			const std::string norm = p.lexically_normal().string();
			if (seenPaths.insert(norm).second)
				sceneFiles.push_back(p);
			return true;
		};

		for (const auto& cell : manifest.Cells)
		{
			if (!cell.ScenePathHint.empty())
			{
				std::filesystem::path p(cell.ScenePathHint);
				if (p.is_relative())
					p = assetsRoot / p;
				if (!tryAddScene(p))
				{
					std::cerr << "build-hlod: missing cell scene " << p << '\n';
					return 8;
				}
			}
			else if (assetCleanup.Mounted && static_cast<uint64_t>(cell.SceneHandle) != 0)
			{
				if (!tryAddScene(TomCat::AssetManager::Get().GetRegistry().GetFileSystemPath(cell.SceneHandle)))
				{
					std::cerr << "build-hlod: unresolved cell scene " << uint64_t(cell.SceneHandle) << '\n';
					return 8;
				}
			}
		}
		if (sceneFiles.empty())
		{
			std::error_code ec;
			for (const auto& entry : std::filesystem::recursive_directory_iterator(assetsRoot, ec))
			{
				if (entry.is_regular_file())
				{
					const auto ext = entry.path().extension();
					if (ext == ".tomcat" || ext == ".tcscene")
						tryAddScene(entry.path());
				}
			}
		}

		std::vector<TomCat::HlodSourceMeshEntry> meshEntries;
		for (const auto& scenePath : sceneFiles)
		{
			auto scene = TomCat::CreateRef<TomCat::Scene>();
			TomCat::SceneSerializer serializer(scene);
			if (!serializer.Deserialize(scenePath.string()))
			{
				std::cerr << "build-hlod: cannot read " << scenePath << '\n';
				return 8;
			}
			TomCat::BatchHlodBuilder::CollectEntriesFromScene(*scene, meshEntries, &err);
			if (!err.empty())
			{
				std::cerr << "build-hlod: " << scenePath << " " << err << '\n';
				return 8;
			}
		}

		std::unordered_map<uint64_t, TomCat::HlodClusterResult> prevCache;
		for (const auto& cell : manifest.Cells)
		{
			if (cell.BakeDependencyHash != 0)
			{
				TomCat::HlodClusterResult prev;
				prev.CellX = cell.X;
				prev.CellZ = cell.Z;
				prev.InputHash = cell.BakeDependencyHash;
				prevCache[TomCat::BatchHlodBuilder::MakeClusterKey(cell.X, cell.Z, 0)] = prev;
			}
		}

		TomCat::BatchHlodBuildOptions opts;
		opts.CellSize = manifest.CellSize;
		opts.Incremental = options.IncrementalBake;
		const std::filesystem::path hlodOutDir = !options.OutputPath.empty()
			? options.OutputPath : (assetsRoot / "HLOD" / manifest.WorldName);
		const auto report = TomCat::BatchHlodBuilder::BuildAndExportProxies(
			meshEntries, opts, hlodOutDir, prevCache.empty() ? nullptr : &prevCache);
		if (!report.Succeeded)
		{
			std::cerr << "build-hlod: build failed: " << report.Error << '\n';
			return 8;
		}

		for (const auto& cluster : report.Clusters)
		{
			TomCat::AssetHandle importedProxy(0);
			if (assetCleanup.Mounted && !cluster.ExportedObjPath.empty())
			{
				importedProxy = TomCat::AssetManager::Get().ImportAsset(cluster.ExportedObjPath);
				if (!static_cast<uint64_t>(importedProxy))
				{
					std::cerr << "build-hlod: cannot import " << cluster.ExportedObjPath << '\n';
					return 8;
				}
			}
			for (auto& cell : manifest.Cells)
			{
				if (cell.X == cluster.CellX && cell.Z == cluster.CellZ)
				{
					cell.BakeDependencyHash = cluster.InputHash;
					if (static_cast<uint64_t>(importedProxy) != 0)
						cell.HlodProxyHandle = importedProxy;
					break;
				}
			}
		}
		if (!manifest.SaveToFile(options.ScenePath, &err))
		{
			std::cerr << "build-hlod: manifest write failed: " << err << '\n';
			return 8;
		}

		std::cout << "Built HLOD for world '" << manifest.WorldName << "' ("
			<< sceneFiles.size() << " scenes, "
			<< meshEntries.size() << " source meshes, "
			<< manifest.Cells.size() << " cells, "
			<< report.ClustersRebuilt << " rebuilt, "
			<< report.ClustersReused << " reused, "
			<< report.ExcludedEntities << " excluded)\n";
		return 0;
	}

	int Run(const Options& options)
	{
		std::string error;
		TomCat::EditorProjectLock projectLock;
		const TomCat::ProjectLockAcquireResult lockResult =
			projectLock.Acquire(options.ProjectPath, error);
		if (lockResult != TomCat::ProjectLockAcquireResult::Acquired)
		{
			std::cerr << (lockResult == TomCat::ProjectLockAcquireResult::LiveOwner
				? "Project is already in use by another Editor or TomCatCLI process: "
				: "Project write lock is unavailable: ")
				<< error << '\n';
			return 13;
		}
		struct AssetSystemCleanup
		{
			~AssetSystemCleanup()
			{
				TomCat::AssetManager::Get().Shutdown();
				TomCat::AssetJobSystem::Get().Shutdown();
				std::string moduleError;
				(void)TomCat::ModuleSystem::Get().UnloadAllModules(moduleError);
			}
		} assetSystemCleanup;
		auto project = TomCat::Project::Load(options.ProjectPath);
		if (!project)
		{
			std::cerr << "Project load failed\n";
			return 5;
		}

		if (!TomCat::ModuleSystem::Get().LoadProjectModules(project->GetProjectDirectory(),
				error, true, TomCatModule::HostKind::Tool))
		{ std::cerr << "Project module initialization failed: " << error << '\n'; return 6; }

		TomCat::AssetManager& assets = TomCat::AssetManager::Get();
		if (!assets.SetProject(project) || !assets.Refresh())
		{
			std::cerr << "Asset registry initialization failed\n";
			return 6;
		}

		// The Editor runs the same pipeline (TomCatBuild/src/Build/BuildPipeline.h).
		auto fail = [](const TomCat::Build::BuildError& failure)
		{
			std::cerr << failure.Message << '\n';
			return ExitCodeFor(failure.Kind);
		};
		TomCat::Build::BuildError buildError;
		TomCat::AssetHandle entryScene;
		if (!TomCat::Build::ResolveEntryScene(project->GetBuildSettings(), entryScene, buildError))
			return fail(buildError);

		TomCat::ScriptProjectCompiler compiler;
		compiler.SetDiagnosticCallback([](const TomCat::ScriptCompilerDiagnostic& value)
		{
			std::ostream& stream = value.Level ==
				TomCat::ScriptCompilerDiagnostic::Severity::Error ? std::cerr : std::cout;
			if (!value.File.empty())
			{
				stream << value.File.string();
				if (value.Line > 0)
					stream << '(' << value.Line << ", " << value.Column << ')';
				stream << ": ";
			}
			stream << (value.Code.empty() ? "C#" : value.Code) << ": "
				<< value.Message << '\n';
		});
		TomCat::Build::ManagedCandidate candidate;
		if (!TomCat::Build::PrepareManagedCandidate(project, compiler, options.Profile,
			candidate, buildError))
			return fail(buildError);

		// Cook uses the exact candidate compiled above, including its profile.
		// Rediscovering last-good.json would silently select Development.
		TomCat::Build::CookOrBuildRequest request;
		request.Output = options.Operation == Command::Cook
			? TomCat::Build::BuildOutput::Package : TomCat::Build::BuildOutput::Player;
		request.ProjectInstance = project;
		request.EntryScene = entryScene;
		request.PackagePath = options.OutputPath;
		request.TemplateDirectory = options.TemplatePath;
        request.IncludeAssetReport = options.ShowAssetReport;
		const TomCat::Build::CookOrBuildResult result =
			TomCat::Build::CookOrBuild(request, compiler, std::move(candidate));
		if (!result.Succeeded)
			return fail(result.Error);
		if (options.ShowAssetReport)
            for (const auto& row : result.AssetReport) std::cout << row << '\n';
		std::cout << result.Message << '\n';
		return 0;
	}

}

#ifdef TC_PLATFORM_WINDOWS
int wmain(int argc, wchar_t** nativeArgs)
#else
int main(int argc, char** nativeArgs)
#endif
{
    std::vector<std::string> argv;
    for (int index = 0; index < argc; ++index)
        argv.push_back(TomCat::PathToUTF8(std::filesystem::path(nativeArgs[index])));
	// Keep the caller's working directory intact so relative project/output/
	// template arguments retain their command-line meaning. Engine-owned package
	// assets are resolved independently from the CLI executable/runtime root.
	TomCat::ApplicationPaths::SetRuntimePackageRoot(ExecutableDirectory());
	TomCat::Log::Init(TomCat::ApplicationProduct::Unknown);
	const Options options = ParseOptions(argv);
	int exitCode = 0;
	if (!options.Error.empty())
	{
		std::cerr << "TomCatCLI: " << options.Error << "\n\n";
		PrintHelp();
		exitCode = 2;
	}
	else if (options.Operation == Command::Help)
		PrintHelp();
	else if (options.Operation == Command::Modules) exitCode=RunModules(options);
    else if (options.Operation == Command::Texture) exitCode=RunTexture(options);
    else if (options.Operation == Command::Pak)
		exitCode = TomCat::CLI::InspectPackage(options.Pak);
	else if (options.Operation == Command::FixScene)
		exitCode = RunFixScene(options);
	else if (options.Operation == Command::BakeLightmaps)
		exitCode = RunBakeLightmaps(options);
	else if (options.Operation == Command::BuildHlod)
		exitCode = RunBuildHlod(options);
	else if (options.Operation == Command::MigrateVfx)
		exitCode = RunMigrateVfx(options);
	else
		exitCode = Run(options);
	TomCat::Log::Shutdown();
	TomCat::ApplicationPaths::ClearRuntimePackageRoot();
	return exitCode;
}
