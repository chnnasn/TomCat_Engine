#include "tcpch.h"
#include "TomCat/Module/ModuleSystem.h"

#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Core/Version.h"
#include "TomCat/Module/ModuleSdk.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"

#include <algorithm>
#include <yaml-cpp/yaml.h>

#ifdef TC_PLATFORM_WINDOWS
	#include <Windows.h>
#else
    #include <dlfcn.h>
#endif

namespace TomCat {
	namespace {

		constexpr std::string_view ManifestName = "module.tomcat";

		bool IsSafeModuleName(std::string_view name)
		{
			if (name.empty() || name.size() > 64)
				return false;
			for (const char character : name)
			{
				const bool allowed = (character >= 'a' && character <= 'z')
					|| (character >= 'A' && character <= 'Z')
					|| (character >= '0' && character <= '9')
					|| character == '_' || character == '-' || character == '.';
				if (!allowed)
					return false;
			}
			return name.front() != '.' && name.back() != '.';
		}

		bool IsSafeRelativeLibraryPath(const std::filesystem::path& path)
		{
			if (path.empty() || path.is_absolute() || path.has_root_name()
				|| path.has_root_directory())
				return false;
			const std::filesystem::path normalized = path.lexically_normal();
			if (normalized.empty() || normalized == ".")
				return false;
			for (const auto& part : normalized)
			{
				if (part == ".." || part == "." || part.empty())
					return false;
			}
			return true;
		}

		void ModuleLogInfo(const char* message)
		{
			if (message)
				TC_Core_Info("[module] {0}", message);
		}

		void ModuleLogError(const char* message)
		{
			if (message)
				TC_Core_Error("[module] {0}", message);
		}

		int32_t ModuleRegisterComponent(
			TomCat::ComponentDescriptor descriptor)
		{
			std::string error;
			if (!ComponentRegistry::Get().Register(std::move(descriptor), error))
			{
				TC_Core_Error("[module] component registration rejected: {0}",
					error);
				return TomCatModule::ModuleStatusRejected;
			}
			return TomCatModule::ModuleStatusSuccess;
		}

		int32_t ModuleRegisterImporter(TomCat::AssetType type,
			std::shared_ptr<const TomCat::IAssetImporter> importer)
		{
			if (ModuleSystem::Get().GetHostKind() == TomCatModule::HostKind::Player)
				return TomCatModule::ModuleStatusUnavailable;
			if (!importer || type == TomCat::AssetType::None)
				return TomCatModule::ModuleStatusInvalidArgument;
			if (!AssetManager::Get().GetDatabase().GetImporters().Register(
				std::move(importer), true))
			{
				TC_Core_Error("[module] importer registration rejected for type {0}",
					static_cast<int>(type));
				return TomCatModule::ModuleStatusRejected;
			}
			ModuleSystem::Get().RecordModuleImporter(type);
			return TomCatModule::ModuleStatusSuccess;
		}

		int32_t ModuleRegisterEditorCommand(const char* label,
			void (TC_MODULE_CALL* callback)())
		{
			if (ModuleSystem::Get().GetHostKind() == TomCatModule::HostKind::Player)
				return TomCatModule::ModuleStatusUnavailable;
			if (!label || !*label || !callback)
				return TomCatModule::ModuleStatusInvalidArgument;
			ModuleSystem::Get().PublishEditorCommand(label, callback);
			return TomCatModule::ModuleStatusSuccess;
		}

		TomCatModule::ModuleHostApiV1 MakeHostApi()
		{
			TomCatModule::ModuleHostApiV1 host;
			host.RegisterComponent = &ModuleRegisterComponent;
			host.RegisterImporter = &ModuleRegisterImporter;
			host.RegisterEditorCommand = &ModuleRegisterEditorCommand;
			host.LogInfo = &ModuleLogInfo;
			host.LogError = &ModuleLogError;
            host.RegisterPanel=[](const char* id,const char* label,TomCatModule::PanelCallback draw){
                return ModuleSystem::Get().RegisterPanel(id,label,draw);
            };
            host.RegisterRenderPass=[](const char* id,TomCatModule::RenderPassHookPoint hook,TomCatModule::RenderPassCallback exec){
                return ModuleSystem::Get().RegisterRenderPass(id,hook,exec);
            };
			return host;
		}

		using TomCatModuleMainFn = uint32_t (TC_MODULE_CALL*)(
			const TomCatModule::ModuleHostApiV1*,
			const TomCatModule::ModuleContextV1*);
		using TomCatModuleShutdownFn = void (TC_MODULE_CALL*)();

		uint64_t CurrentProcessIdForShadow()
		{
#ifdef TC_PLATFORM_WINDOWS
			return static_cast<uint64_t>(::GetCurrentProcessId());
#else
			return static_cast<uint64_t>(::getpid());
#endif
		}

		uint64_t DeriveProviderID(std::string_view name)
		{
			uint64_t hash = 0xcbf29ce484222325ULL;
			for (const char character : name)
			{
				hash ^= static_cast<uint64_t>(static_cast<uint8_t>(character));
				hash *= 0x100000001b3ULL;
			}
			return hash == 0 ? 1 : hash;
		}

	}

	ModuleSystem& ModuleSystem::Get()
	{
		static ModuleSystem instance;
		return instance;
	}

	bool ModuleSystem::ParseManifest(const std::filesystem::path& manifestPath,
		ModuleManifest& manifest, std::string& error)
	{
		std::ifstream input(manifestPath, std::ios::binary);
		if (!input) { error = "could not open " + PathToUTF8(manifestPath); return false; }
		const std::string text{ std::istreambuf_iterator<char>(input),
			std::istreambuf_iterator<char>() };
        return ParseManifestText(text, manifest, error);
	}

	bool ModuleSystem::ParseManifestText(std::string_view text,
		ModuleManifest& manifest, std::string& error)
	{
		const std::filesystem::path manifestPath("module.tomcat");
		manifest = {};
		try
		{
			std::istringstream input{ std::string(text) };
			YAML::Node document = YAML::Load(input);
			if (!document.IsMap())
			{
				error = "module manifest is not a mapping: "
					+ PathToUTF8(manifestPath);
				return false;
			}
			static const char* RequiredFields[] = { "ModuleVersion", "Name",
				"DisplayName", "Version", "Library" };
			static const char* OptionalFields[] = { "EngineBuildID", "Enabled",
				"Runtime", "Dependencies", "RuntimeFiles" };
			std::unordered_set<std::string> keys;
			for (const char* field : RequiredFields)
			{
				if (!document[field])
				{
					error = std::string("module manifest is missing '") + field
						+ "': " + PathToUTF8(manifestPath);
					return false;
				}
			}
			for (auto entry = document.begin(); entry != document.end(); ++entry)
			{
				const std::string key = entry->first.as<std::string>();
				if (!keys.insert(key).second) { error = "duplicate module field"; return false; }
				const bool known = std::any_of(std::begin(RequiredFields),
					std::end(RequiredFields), [&](const char* field)
					{
						return key == field;
					})
					|| std::any_of(std::begin(OptionalFields),
						std::end(OptionalFields), [&](const char* field)
						{
							return key == field;
						});
				if (!known)
				{
					error = "module manifest has an unknown field '" + key
						+ "': " + PathToUTF8(manifestPath);
					return false;
				}
			}
			if (document["ModuleVersion"].as<uint32_t>() != 1)
			{
				error = "module manifest ModuleVersion must be 1: "
					+ PathToUTF8(manifestPath);
				return false;
			}
			manifest.Name = document["Name"].as<std::string>();
			manifest.DisplayName = document["DisplayName"].as<std::string>();
			manifest.Version = document["Version"].as<std::string>();
			manifest.Library = UTF8ToPath(
				document["Library"].as<std::string>());
			if (document["EngineBuildID"])
				manifest.EngineBuildID =
					document["EngineBuildID"].as<std::string>();
			if (document["Enabled"])
				manifest.Enabled = document["Enabled"].as<bool>();
			if (document["Runtime"]) manifest.Runtime = document["Runtime"].as<bool>();
			if (document["Dependencies"])
			{
				if (!document["Dependencies"].IsSequence()
					|| document["Dependencies"].size() > 64) { error = "invalid module Dependencies"; return false; }
				for (const auto& value : document["Dependencies"])
				{
					const std::string dependency = value.as<std::string>();
					if (!IsSafeModuleName(dependency) || dependency == manifest.Name
						|| std::find(manifest.Dependencies.begin(), manifest.Dependencies.end(), dependency)
							!= manifest.Dependencies.end()) { error = "invalid module dependency"; return false; }
					manifest.Dependencies.push_back(dependency);
				}
			}
			if (document["RuntimeFiles"])
			{
				if (!document["RuntimeFiles"].IsSequence()
					|| document["RuntimeFiles"].size() > 64) { error = "invalid module RuntimeFiles"; return false; }
				for (const auto& value : document["RuntimeFiles"])
					manifest.RuntimeFiles.push_back(UTF8ToPath(value.as<std::string>()));
			}
		}
		catch (const YAML::Exception& exception)
		{
			error = std::string("module manifest is not valid YAML: ")
				+ exception.what() + " (" + PathToUTF8(manifestPath) + ")";
			return false;
		}
		catch (const std::exception& exception)
		{
			error = exception.what();
			return false;
		}

		if (!IsSafeModuleName(manifest.Name)
			|| manifest.DisplayName.empty()
			|| manifest.DisplayName.size() > 128
			|| manifest.Version.empty()
			|| !IsSafeRelativeLibraryPath(manifest.Library))
		{
			error = "module manifest has an invalid identity or library path: "
				+ PathToUTF8(manifestPath);
			return false;
		}
		std::unordered_set<std::string> files;
		files.insert(PathToUTF8(manifest.Library.lexically_normal()));
		for (const auto& file : manifest.RuntimeFiles)
		{
			if (!IsSafeRelativeLibraryPath(file) || file.extension() != ".dll"
				|| file.parent_path().lexically_normal() != manifest.Library.parent_path().lexically_normal()
				|| !files.insert(PathToUTF8(file.lexically_normal())).second)
			{ error = "RuntimeFiles must be unique DLLs beside Library"; return false; }
		}
		return true;
	}

	bool ModuleSystem::DiscoverModules(const std::filesystem::path& projectDirectory,
		std::vector<std::pair<std::filesystem::path, ModuleManifest>>& modules,
		std::string& error)
	{
		modules.clear();
		const std::filesystem::path modulesRoot = projectDirectory / "Modules";
		std::error_code code;
		if (!std::filesystem::is_directory(modulesRoot, code))
			return true;

		std::vector<std::filesystem::path> manifests;
		std::filesystem::directory_iterator iterator(modulesRoot, code);
		const std::filesystem::directory_iterator iteratorEnd;
		for (; !code && iterator != iteratorEnd; iterator.increment(code))
		{
			const std::filesystem::directory_entry& entry = *iterator;
			if (!entry.is_directory(code) || code)
				continue;
			const std::filesystem::path manifest = entry.path()
				/ std::string(ManifestName);
			if (std::filesystem::is_regular_file(manifest, code) && !code)
				manifests.push_back(manifest);
		}
		if (code)
		{
			error = "could not enumerate the project Modules directory: "
				+ code.message();
			return false;
		}

		std::sort(manifests.begin(), manifests.end());
		for (const std::filesystem::path& manifestPath : manifests)
		{
			ModuleManifest manifest;
			if (!ParseManifest(manifestPath, manifest, error))
				return false;
			if (std::any_of(modules.begin(), modules.end(), [&](const auto& entry)
				{ return entry.second.Name == manifest.Name; }))
			{ error = "duplicate module name: " + manifest.Name; return false; }
			modules.emplace_back(manifestPath, std::move(manifest));
		}
		return true;
	}

	bool ModuleSystem::LoadProjectModules(
		const std::filesystem::path& projectDirectory, std::string& error,
		bool strict, TomCatModule::HostKind host)
	{
        error.clear();
		m_HostKind = host;
		std::vector<std::pair<std::filesystem::path, ModuleManifest>> discovered;
		if (!DiscoverModules(projectDirectory, discovered, error))
			return false;

		// TomCatModuleMain reenters the host API (command registration), so
		// the module mutex must not be held across module entry points.
		std::vector<size_t> order;
		std::vector<uint8_t> state(discovered.size());
		std::function<bool(size_t)> visit = [&](size_t index)
		{
			if (state[index] == 2) return true;
			if (state[index] == 1) { error = "cyclic module dependency"; return false; }
			state[index] = 1;
			for (const auto& name : discovered[index].second.Dependencies)
			{
				const auto found = std::find_if(discovered.begin(), discovered.end(),
					[&](const auto& value) { return value.second.Name == name && value.second.Enabled; });
				if (found == discovered.end() || (host == TomCatModule::HostKind::Player && !found->second.Runtime))
				{ error = "missing or unavailable module dependency: " + name; return false; }
				if (!visit(static_cast<size_t>(found - discovered.begin()))) return false;
			}
			state[index] = 2; order.push_back(index); return true;
		};
		for (size_t index = 0; index < discovered.size(); ++index)
			if (discovered[index].second.Enabled
				&& (host != TomCatModule::HostKind::Player || discovered[index].second.Runtime)
				&& !visit(index)) return false;
		for (const size_t index : order)
		{
			const auto& [manifestPath, manifest] = discovered[index];
			if (!manifest.Enabled)
				continue;
			const bool alreadyLoaded = [&manifest, &manifestPath, &error]()
			{
				std::lock_guard lock(ModuleSystem::Get().m_Mutex);
				return std::any_of(ModuleSystem::Get().m_Loaded.begin(),
					ModuleSystem::Get().m_Loaded.end(),
					[&manifest, &manifestPath, &error](const LoadedModule& loaded)
					{
						if (loaded.Manifest.Name != manifest.Name) return false;
                        if (loaded.Path.lexically_normal() != (manifestPath.parent_path() / manifest.Library).lexically_normal()
                            || loaded.Manifest.Version != manifest.Version || loaded.Manifest.EngineBuildID != manifest.EngineBuildID)
                            error = "already-loaded module differs from project manifest: " + manifest.Name;
                        return true;
					});
			}();
			if (alreadyLoaded) { if (!error.empty() && strict) return false; continue; }
			const std::filesystem::path libraryPath = manifestPath.parent_path()
				/ manifest.Library;
			std::string moduleError;
			if (!LoadModule(libraryPath, manifest, projectDirectory, moduleError, manifestPath, 0))
			{
				TC_Core_Error("Module '{0}' failed to load: {1}", manifest.Name,
					moduleError);
				if (strict) { error = moduleError; return false; }
			}
		}
		return true;
	}

	bool ModuleSystem::StageShadowCopy(const std::filesystem::path& sourceLibrary,
		const ModuleManifest& manifest,
		const std::filesystem::path& projectDirectory,
		std::filesystem::path& outShadowDir,
		std::filesystem::path& outShadowLibrary,
		std::string& error)
	{
		outShadowDir.clear();
		outShadowLibrary.clear();
		const uint64_t gen = ++m_ShadowGeneration;
		std::filesystem::path shadowRoot = projectDirectory.empty()
			? (std::filesystem::temp_directory_path() / "TomCatModuleHotReload")
			: (projectDirectory / "Library" / "ModuleHotReload");
		outShadowDir = shadowRoot / (manifest.Name + "_" + std::to_string(CurrentProcessIdForShadow()) + "_" + std::to_string(gen));
		std::error_code ec;
		std::filesystem::create_directories(outShadowDir, ec);
		if (ec)
		{
			error = "failed to create module shadow directory: " + ec.message();
			outShadowDir.clear();
			return false;
		}
		outShadowLibrary = outShadowDir / sourceLibrary.filename();
		std::filesystem::copy_file(sourceLibrary, outShadowLibrary, std::filesystem::copy_options::overwrite_existing, ec);
		if (ec)
		{
			error = "failed to shadow-copy module library: " + ec.message();
			std::error_code rmEc;
			std::filesystem::remove_all(outShadowDir, rmEc);
			outShadowDir.clear();
			outShadowLibrary.clear();
			return false;
		}
		// Copy optional sibling PDB (best-effort) for debugger symbols.
		std::filesystem::path pdb = sourceLibrary;
		pdb.replace_extension(".pdb");
		if (std::filesystem::is_regular_file(pdb, ec) && !ec)
		{
			std::error_code pdbEc;
			std::filesystem::copy_file(pdb, outShadowDir / pdb.filename(), std::filesystem::copy_options::overwrite_existing, pdbEc);
		}
		// Copy declared RuntimeFiles beside the shadow DLL.
		const std::filesystem::path sourceDir = sourceLibrary.parent_path();
		for (const auto& rf : manifest.RuntimeFiles)
		{
			const std::filesystem::path srcFile = sourceDir / rf.filename();
			if (std::filesystem::is_regular_file(srcFile, ec) && !ec)
			{
				std::filesystem::copy_file(srcFile, outShadowDir / rf.filename(), std::filesystem::copy_options::overwrite_existing, ec);
				if (ec)
				{
					error = "failed to shadow-copy module runtime file: " + ec.message();
					std::error_code rmEc;
					std::filesystem::remove_all(outShadowDir, rmEc);
					outShadowDir.clear();
					outShadowLibrary.clear();
					return false;
				}
			}
		}
		return true;
	}

	bool ModuleSystem::LoadModule(const std::filesystem::path& libraryPath,
		const ModuleManifest& manifest,
		const std::filesystem::path& projectDirectory, std::string& error,
		const std::filesystem::path& manifestPath,
		uint32_t reloadCount)
	{
		if (!manifest.EngineBuildID.empty()
			&& manifest.EngineBuildID != Version::EngineBuildID)
		{
			error = "module EngineBuildID mismatch: expected "
				+ std::string(Version::EngineBuildID) + ", got "
				+ manifest.EngineBuildID;
			return false;
		}
		std::error_code fileCode;
		FileSystem::PinnedDirectoryChain directoryGuard;
		if (!directoryGuard.Acquire(libraryPath.parent_path(), error)) return false;
		if (!std::filesystem::is_regular_file(libraryPath, fileCode))
		{
			error = "module library is missing: " + PathToUTF8(libraryPath);
			return false;
		}

		const auto sourceWriteTime = std::filesystem::last_write_time(libraryPath, fileCode);
		const auto sourceFileSize = std::filesystem::file_size(libraryPath, fileCode);
		std::filesystem::file_time_type manifestWriteTime{};
		if (!manifestPath.empty())
		{
			std::error_code mEc;
			manifestWriteTime = std::filesystem::last_write_time(manifestPath, mEc);
		}

		std::filesystem::path actualLoadPath = libraryPath;
		std::filesystem::path shadowDir;
		const bool useShadow = m_HotReloadShadowCopy && m_HostKind == TomCatModule::HostKind::Editor
			&& m_CookedModuleRoot.empty();
		if (useShadow)
		{
			std::filesystem::path shadowLib;
			if (!StageShadowCopy(libraryPath, manifest, projectDirectory, shadowDir, shadowLib, error))
				return false;
			actualLoadPath = shadowLib;
		}

#ifdef TC_PLATFORM_WINDOWS
		HMODULE library = ::LoadLibraryExW(actualLoadPath.c_str(), nullptr,
			LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
		if (!library)
		{
			error = "LoadLibrary failed with error "
				+ std::to_string(::GetLastError());
			if (!shadowDir.empty()) { std::error_code ec; std::filesystem::remove_all(shadowDir, ec); }
			return false;
		}
		const auto mainFn = reinterpret_cast<TomCatModuleMainFn>(
			::GetProcAddress(library, "TomCatModuleMain"));
#else
		void* library = dlopen(PathToUTF8(actualLoadPath).c_str(), RTLD_NOW | RTLD_LOCAL);
		if (!library)
		{
			error = "dlopen failed";
			if (!shadowDir.empty()) { std::error_code ec; std::filesystem::remove_all(shadowDir, ec); }
			return false;
		}
		const auto mainFn = reinterpret_cast<TomCatModuleMainFn>(
			dlsym(library, "TomCatModuleMain"));
#endif
		if (!mainFn)
		{
			error = "the library does not export TomCatModuleMain";
#ifdef TC_PLATFORM_WINDOWS
			::FreeLibrary(library);
#else
			dlclose(library);
#endif
			if (!shadowDir.empty()) { std::error_code ec; std::filesystem::remove_all(shadowDir, ec); }
			return false;
		}

		LoadedModule loaded;
		loaded.Manifest = manifest;
		loaded.Path = libraryPath;
		loaded.ManifestPath = manifestPath;
		loaded.ProjectDirectory = projectDirectory;
		loaded.LoadedLibraryPath = actualLoadPath;
		loaded.ShadowDirectory = shadowDir;
		loaded.SourceWriteTime = sourceWriteTime;
		loaded.SourceFileSize = sourceFileSize;
		loaded.ManifestWriteTime = manifestWriteTime;
		loaded.ReloadCount = reloadCount;
		loaded.LibraryHandle = library;

		// Registration context: modules stamp descriptors with their own
		// provider identity derived from the module name so unload can remove
		// exactly what the module added.
		const std::string moduleDirectory =
			PathToUTF8(libraryPath.parent_path());
		const std::string projectDirectoryText = PathToUTF8(projectDirectory);
		TomCatModule::ModuleContextV1 context;
		context.EngineBuildID = TomCat::Version::EngineBuildID.data();
		context.ProjectDirectory = projectDirectoryText.c_str();
		context.ModuleDirectory = moduleDirectory.c_str();
		context.ProviderId = loaded.ProviderId = DeriveProviderID(
			manifest.Name);
		context.Host = m_HostKind;

		const TomCatModule::ModuleHostApiV1 host = MakeHostApi();
		// Publish the pending module so RegisterEditorCommand can attribute
		// commands during TomCatModuleMain.
		m_PendingModule = &loaded;
		const uint32_t status = mainFn(&host, &context);
		m_PendingModule = nullptr;
		if (status != TomCatModule::ModuleStatusSuccess)
		{
			error = "TomCatModuleMain returned status "
				+ std::to_string(status);
			// Roll back anything the module registered before failing.
			std::string rollbackError;
			(void)UnloadModule(loaded, rollbackError);
			return false;
		}
		{
			std::lock_guard lock(m_Mutex);
			m_Loaded.push_back(std::move(loaded));
		}
		TC_Core_Info("Module '{0}' ({1}) loaded from {2}", manifest.Name,
			manifest.Version, PathToUTF8(libraryPath));
		return true;
	}

	bool ModuleSystem::UnloadModule(LoadedModule& loaded, std::string& error)
	{
		if (loaded.LibraryHandle)
		{
#ifdef TC_PLATFORM_WINDOWS
			const auto shutdownFn = reinterpret_cast<TomCatModuleShutdownFn>(
				::GetProcAddress(static_cast<HMODULE>(loaded.LibraryHandle), "TomCatModuleShutdown"));
#else
			const auto shutdownFn = reinterpret_cast<TomCatModuleShutdownFn>(
				dlsym(loaded.LibraryHandle, "TomCatModuleShutdown"));
#endif
			if (shutdownFn)
				shutdownFn();
		}
		if (loaded.ProviderId != 0)
		{
			// No live entities here: module unloads happen between editor scene
			// teardown and project switch, or at exit.
			static const std::vector<Entity> noEntities;
			if (!ComponentRegistry::Get().UnregisterProvider(
				UUID(loaded.ProviderId), noEntities, error))
				return false;
		}
		// Module-registered importers own code inside the library; they must be
		// released before FreeLibrary or their destructors run into unmapped
		// memory at shutdown.
		ImporterRegistry& importers = AssetManager::Get().GetDatabase()
			.GetImporters();
		for (const AssetType type : loaded.RegisteredImporters)
			(void)importers.Unregister(type);
		loaded.RegisteredImporters.clear();
		std::erase_if(m_Panels,[&](const ModulePanel& panel){return panel.Owner==loaded.Manifest.Name;});
		// Stop and drain plugin render passes before releasing the module library.
		std::erase_if(m_RenderPasses, [&](const ModuleRenderPass& pass) { return pass.Owner == loaded.Manifest.Name; });
        m_Commands.erase(std::remove_if(m_Commands.begin(), m_Commands.end(),
			[&loaded](const ModuleEditorCommand& command)
			{
				return command.ModuleName == loaded.Manifest.Name;
			}), m_Commands.end());
#ifdef TC_PLATFORM_WINDOWS
		if (loaded.LibraryHandle && !::FreeLibrary(
			static_cast<HMODULE>(loaded.LibraryHandle)))
		{
			error = "FreeLibrary failed with error "
				+ std::to_string(::GetLastError());
			return false;
		}
#else
		if (loaded.LibraryHandle)
			dlclose(loaded.LibraryHandle);
#endif
		loaded.LibraryHandle = nullptr;
		if (!loaded.ShadowDirectory.empty())
		{
			std::error_code cleanupEc;
			std::filesystem::remove_all(loaded.ShadowDirectory, cleanupEc);
			loaded.ShadowDirectory.clear();
		}
		return true;
	}

	bool ModuleSystem::ReloadModule(const std::string& name, std::string& error)
	{
		error.clear();
		if (m_HostKind == TomCatModule::HostKind::Player || !m_CookedModuleRoot.empty())
		{
			error = "Module hot-reload is only available in Editor mode";
			return false;
		}

		// Locate the loaded module and copy its metadata before releasing the mutex.
		LoadedModule targetCopy;
		size_t foundIndex = SIZE_MAX;
		{
			std::lock_guard lock(m_Mutex);
			for (size_t i = 0; i < m_Loaded.size(); ++i)
			{
				if (m_Loaded[i].Manifest.Name == name)
				{
					foundIndex = i;
					targetCopy = m_Loaded[i];
					break;
				}
			}
		}
		if (foundIndex == SIZE_MAX)
		{
			error = "Module '" + name + "' is not loaded";
			return false;
		}

		// Re-read manifest if present and validate before unloading the working module.
		ModuleManifest nextManifest = targetCopy.Manifest;
		std::filesystem::path nextLibraryPath = targetCopy.Path;
		if (!targetCopy.ManifestPath.empty())
		{
			std::string parseError;
			if (!ParseManifest(targetCopy.ManifestPath, nextManifest, parseError))
			{
				error = "Hot-reload aborted (invalid manifest): " + parseError;
				return false;
			}
			if (nextManifest.Name != name)
			{
				error = "Hot-reload aborted: manifest Name changed from '" + name + "' to '" + nextManifest.Name + "'";
				return false;
			}
			nextLibraryPath = targetCopy.ManifestPath.parent_path() / nextManifest.Library;
		}
		if (!nextManifest.EngineBuildID.empty() && nextManifest.EngineBuildID != Version::EngineBuildID)
		{
			error = "Hot-reload aborted: EngineBuildID mismatch (" + nextManifest.EngineBuildID + ")";
			return false;
		}
		std::error_code fileEc;
		if (!std::filesystem::is_regular_file(nextLibraryPath, fileEc))
		{
			error = "Hot-reload aborted: updated library missing at " + PathToUTF8(nextLibraryPath);
			return false;
		}

		// Preserve a backup copy of the currently running DLL so we can roll back if the new DLL fails init.
		std::filesystem::path backupDir;
		std::filesystem::path backupLib;
		if (!targetCopy.LoadedLibraryPath.empty() && std::filesystem::is_regular_file(targetCopy.LoadedLibraryPath, fileEc))
		{
			std::string backupErr;
			(void)StageShadowCopy(targetCopy.LoadedLibraryPath, targetCopy.Manifest, targetCopy.ProjectDirectory, backupDir, backupLib, backupErr);
		}

		// Extract and unload the old module (without holding m_Mutex across shutdown callbacks).
		LoadedModule oldModule;
		{
			std::lock_guard lock(m_Mutex);
			auto it = std::find_if(m_Loaded.begin(), m_Loaded.end(),
				[&name](const LoadedModule& m) { return m.Manifest.Name == name; });
			if (it == m_Loaded.end())
			{
				error = "Module '" + name + "' was unloaded concurrently";
				if (!backupDir.empty()) { std::error_code ec; std::filesystem::remove_all(backupDir, ec); }
				return false;
			}
			oldModule = std::move(*it);
			m_Loaded.erase(it);
		}

		std::string unloadError;
		if (!UnloadModule(oldModule, unloadError))
		{
			error = "Hot-reload failed to unload previous module '" + name + "': " + unloadError;
			if (!backupDir.empty()) { std::error_code ec; std::filesystem::remove_all(backupDir, ec); }
			return false;
		}

		// Load the updated module; on failure, roll back to the preserved backup DLL.
		std::string loadError;
		if (!LoadModule(nextLibraryPath, nextManifest, oldModule.ProjectDirectory, loadError,
			oldModule.ManifestPath, oldModule.ReloadCount + 1))
		{
			error = "Hot-reload failed for '" + name + "': " + loadError;
			if (!backupLib.empty())
			{
				std::string rollbackError;
				if (LoadModule(backupLib, oldModule.Manifest, oldModule.ProjectDirectory, rollbackError,
					oldModule.ManifestPath, oldModule.ReloadCount))
				{
					// Restore source path identity on the rolled-back entry so future reloads track the authored DLL.
					std::lock_guard lock(m_Mutex);
					for (auto& m : m_Loaded)
					{
						if (m.Manifest.Name == name)
						{
							m.Path = oldModule.Path;
							m.SourceWriteTime = oldModule.SourceWriteTime;
							m.SourceFileSize = oldModule.SourceFileSize;
							m.ManifestWriteTime = oldModule.ManifestWriteTime;
							break;
						}
					}
					error += " (rolled back to previous module version)";
				}
				std::error_code rmEc;
				std::filesystem::remove_all(backupDir, rmEc);
			}
			return false;
		}

		if (!backupDir.empty())
		{
			std::error_code rmEc;
			std::filesystem::remove_all(backupDir, rmEc);
		}
		TC_Core_Info("Hot-reloaded module '{0}' (reload #{1})", name, oldModule.ReloadCount + 1);
		return true;
	}

	std::vector<std::string> ModuleSystem::GetModifiedModules() const
	{
		std::vector<std::string> modified;
		std::lock_guard lock(m_Mutex);
		if (m_HostKind != TomCatModule::HostKind::Editor || !m_CookedModuleRoot.empty())
			return modified;
		for (const auto& m : m_Loaded)
		{
			std::error_code ec;
			if (std::filesystem::is_regular_file(m.Path, ec) && !ec)
			{
				const auto wt = std::filesystem::last_write_time(m.Path, ec);
				const auto sz = std::filesystem::file_size(m.Path, ec);
				if (!ec && (wt != m.SourceWriteTime || sz != m.SourceFileSize))
				{
					modified.push_back(m.Manifest.Name);
					continue;
				}
			}
			if (!m.ManifestPath.empty() && std::filesystem::is_regular_file(m.ManifestPath, ec) && !ec)
			{
				const auto mwt = std::filesystem::last_write_time(m.ManifestPath, ec);
				if (!ec && mwt != m.ManifestWriteTime)
					modified.push_back(m.Manifest.Name);
			}
		}
		return modified;
	}

	bool ModuleSystem::ReloadModifiedModules(std::vector<std::string>& reloadedNames, std::string& error)
	{
		reloadedNames.clear();
		error.clear();
		const auto modified = GetModifiedModules();
		bool allOk = true;
		for (const auto& name : modified)
		{
			std::string modErr;
			if (ReloadModule(name, modErr))
			{
				reloadedNames.push_back(name);
			}
			else
			{
				allOk = false;
				if (!error.empty()) error += "; ";
				error += modErr;
			}
		}
		return allOk;
	}

	bool ModuleSystem::UnloadAllModules(std::string& error)
	{
		std::lock_guard lock(m_Mutex);
		bool allUnloaded = true;
		for (auto iterator = m_Loaded.rbegin(); iterator != m_Loaded.rend();
			++iterator)
		{
			std::string moduleError;
			if (!UnloadModule(*iterator, moduleError))
			{
				TC_Core_Error("Module '{0}' failed to unload: {1}",
					iterator->Manifest.Name, moduleError);
				allUnloaded = false;
			}
		}
		m_Loaded.clear();
		m_Commands.clear();
		if (allUnloaded && !m_CookedModuleRoot.empty())
		{
			std::error_code cleanup;
			std::filesystem::remove_all(m_CookedModuleRoot, cleanup);
			if (cleanup) { error = cleanup.message(); allUnloaded = false; }
			else m_CookedModuleRoot.clear();
		}
		return allUnloaded;
	}

	void ModuleSystem::RecordModuleImporter(AssetType type)
	{
		std::lock_guard lock(m_Mutex);
		if (m_PendingModule)
			m_PendingModule->RegisteredImporters.push_back(type);
	}

	int32_t ModuleSystem::RegisterPanel(const char* id,const char* title,TomCatModule::PanelCallback draw)
    {
        using namespace TomCatModule;
        std::lock_guard lock(m_Mutex);
        if (m_HostKind!=HostKind::Editor || !m_PendingModule) return ModuleStatusUnavailable;
        if (!id || !*id || !title || !*title || !draw || std::string_view(title).find('#')!=std::string_view::npos)
            return ModuleStatusInvalidArgument;
        for (unsigned char c:std::string_view(id))
            if (!std::isalnum(c) && c!='_' && c!='-') return ModuleStatusInvalidArgument;
        const auto& owner=m_PendingModule->Manifest.Name;
        const auto key=owner+"."+id;
        for (auto& panel:m_Panels) if (panel.Id==key) return ModuleStatusRejected;
        m_Panels.push_back({owner,key,title,draw});
        return ModuleStatusSuccess;
    }

    std::vector<ModulePanel> ModuleSystem::GetPanels() const
    {
        std::lock_guard lock(m_Mutex);
        return m_Panels;
    }

	int32_t ModuleSystem::RegisterRenderPass(const char* id, TomCatModule::RenderPassHookPoint hook,
		TomCatModule::RenderPassCallback execute, const char* explicitOwner)
	{
		using namespace TomCatModule;
		std::lock_guard lock(m_Mutex);
		if (!id || !*id || !execute)
			return ModuleStatusInvalidArgument;
		if (static_cast<uint32_t>(hook) > static_cast<uint32_t>(RenderPassHookPoint::AfterTonemap))
			return ModuleStatusInvalidArgument;
		const std::string owner = explicitOwner ? std::string(explicitOwner)
			: (m_PendingModule ? m_PendingModule->Manifest.Name : std::string("Host"));
		const std::string key = owner + "." + id;
		for (const auto& existing : m_RenderPasses)
			if (existing.Id == key)
				return ModuleStatusRejected;
		m_RenderPasses.push_back({ owner, key, hook, execute, false, {} });
		return ModuleStatusSuccess;
	}

	std::vector<ModuleRenderPass> ModuleSystem::GetRenderPasses() const
	{
		std::lock_guard lock(m_Mutex);
		return m_RenderPasses;
	}

	uint32_t ModuleSystem::ExecuteRenderPasses(TomCatModule::RenderPassHookPoint hook,
		const TomCatModule::RenderPassContextV1& context)
	{
		std::vector<ModuleRenderPass> snapshot;
		{
			std::lock_guard lock(m_Mutex);
			snapshot = m_RenderPasses;
		}
		uint32_t executed = 0;
		for (const auto& pass : snapshot)
		{
			if (pass.Disabled || pass.Hook != hook || !pass.Execute)
				continue;
			int32_t status = TomCatModule::ModuleStatusRejected;
			try
			{
				status = pass.Execute(&context);
			}
			catch (const std::exception& ex)
			{
				std::lock_guard lock(m_Mutex);
				for (auto& target : m_RenderPasses)
				{
					if (target.Id == pass.Id)
					{
						target.Disabled = true;
						target.FailureReason = ex.what();
						break;
					}
				}
				continue;
			}
			if (status != TomCatModule::ModuleStatusSuccess)
			{
				std::lock_guard lock(m_Mutex);
				for (auto& target : m_RenderPasses)
				{
					if (target.Id == pass.Id)
					{
						target.Disabled = true;
						target.FailureReason = "RenderPass returned error status " + std::to_string(status);
						break;
					}
				}
				continue;
			}
			executed++;
		}
		return executed;
	}

	void ModuleSystem::UnregisterRenderPassesForOwner(const std::string& owner)
	{
		std::lock_guard lock(m_Mutex);
		std::erase_if(m_RenderPasses, [&](const ModuleRenderPass& pass) { return pass.Owner == owner; });
	}

    void ModuleSystem::PublishEditorCommand(const std::string& label,
		void (*callback)())
	{
		std::lock_guard lock(m_Mutex);
		ModuleEditorCommand command;
		command.Label = label;
		command.Callback = callback;
		command.ModuleName = m_PendingModule ? m_PendingModule->Manifest.Name
			: std::string();
		m_Commands.push_back(std::move(command));
	}

	std::vector<LoadedModuleInfo> ModuleSystem::GetLoadedModules() const
	{
		std::lock_guard lock(m_Mutex);
		std::vector<LoadedModuleInfo> info;
		for (const LoadedModule& loaded : m_Loaded)
		{
			info.push_back(LoadedModuleInfo{ loaded.Manifest.Name,
				loaded.Manifest.DisplayName, loaded.Manifest.Version,
				loaded.Path, loaded.ReloadCount, !loaded.ShadowDirectory.empty() });
		}
		return info;
	}

	std::vector<ModuleEditorCommand> ModuleSystem::GetEditorCommands() const
	{
		std::lock_guard lock(m_Mutex);
		return m_Commands;
	}

	bool ModuleSystem::HasModule(const std::string& name) const
	{
		std::lock_guard lock(m_Mutex);
		return std::any_of(m_Loaded.begin(), m_Loaded.end(),
			[&name](const LoadedModule& loaded)
			{
				return loaded.Manifest.Name == name;
			});
	}

}
