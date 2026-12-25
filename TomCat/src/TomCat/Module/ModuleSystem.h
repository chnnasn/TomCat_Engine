#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Asset/ImporterRegistry.h"
#include "TomCat/Module/ModuleSdk.h"

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <span>
#include <vector>

namespace TomCat {

	struct ModuleManifest
	{
		std::string Name;
		std::string DisplayName;
		std::string Version;
		std::filesystem::path Library;
		std::string EngineBuildID;
		bool Enabled = true;
		bool Runtime = true;
		std::vector<std::string> Dependencies;
		std::vector<std::filesystem::path> RuntimeFiles;

		bool operator==(const ModuleManifest&) const = default;
	};

	struct ModuleEditorCommand
	{
		std::string Label;
		std::string ModuleName;
		void (*Callback)() = nullptr;
	};

	struct ModulePanel {
        std::string Owner, Id, Title;
        TomCatModule::PanelCallback Draw=nullptr;
    };

	struct ModuleRenderPass
	{
		std::string Owner;
		std::string Id;
		TomCatModule::RenderPassHookPoint Hook = TomCatModule::RenderPassHookPoint::AfterOpaque;
		TomCatModule::RenderPassCallback Execute = nullptr;
		bool Disabled = false;
		std::string FailureReason;
	};

    struct LoadedModuleInfo
	{
		std::string Name;
		std::string DisplayName;
		std::string Version;
		std::filesystem::path Path;
		uint32_t ReloadCount = 0;
		bool ShadowCopied = false;
	};

	// Discovers, validates and loads native modules below
	// <projectDirectory>/Modules. Modules are an editor/tooling extension
	// surface. Runtime modules are embedded in TCPAK v8 and loaded before
	// runtime scenes; editor-only modules remain authoring extensions.
	class ModuleSystem
	{
	public:
		static ModuleSystem& Get();

		ModuleSystem(const ModuleSystem&) = delete;
		ModuleSystem& operator=(const ModuleSystem&) = delete;

		// Reads and validates Modules/<name>/module.tomcat without touching the
		// filesystem beyond reading the manifest.
		[[nodiscard]] static bool ParseManifest(
			const std::filesystem::path& manifestPath, ModuleManifest& manifest,
			std::string& error);
		[[nodiscard]] static bool ParseManifestText(std::string_view text,
			ModuleManifest& manifest, std::string& error);

		// Every valid manifest below <projectDirectory>/Modules, sorted by name.
		// Disabled modules are included with Enabled=false.
		[[nodiscard]] static bool DiscoverModules(
			const std::filesystem::path& projectDirectory,
			std::vector<std::pair<std::filesystem::path, ModuleManifest>>& modules,
			std::string& error);

		// Loads every enabled module of the project. A module that fails to
		// load is reported and skipped; already-loaded modules stay loaded.
		[[nodiscard]] bool LoadProjectModules(
			const std::filesystem::path& projectDirectory, std::string& error,
			bool strict = false,
			TomCatModule::HostKind host = TomCatModule::HostKind::Editor);
		// Validated private extraction; retained until all module code is unloaded.
		[[nodiscard]] bool LoadCookedModules(std::span<const uint8_t> payload,
			std::string& error);

		// Unloads every module in reverse load order. Registered components are
		// removed through ComponentRegistry::UnregisterProvider; live entities
		// must have been serialized or torn down by the caller first.
		[[nodiscard]] bool UnloadAllModules(std::string& error);

		// Hot-reloads a single loaded Editor module by name. Stages a fresh shadow copy,
		// invokes optional TomCatModuleShutdown, unregisters old bindings, frees the old
		// handle, and loads the updated DLL (rolling back to the previous copy on failure).
		[[nodiscard]] bool ReloadModule(const std::string& name, std::string& error);

		// Checks loaded Editor modules for updated DLL/manifest timestamps and reloads
		// any modified modules. Returns false only if one or more reloads failed.
		[[nodiscard]] bool ReloadModifiedModules(std::vector<std::string>& reloadedNames, std::string& error);

		// Returns names of loaded Editor modules whose source DLL or manifest changed on disk.
		[[nodiscard]] std::vector<std::string> GetModifiedModules() const;

		// Enable/disable shadow-copy staging in Editor mode (enabled by default so Windows
		// never locks the source DLL during plugin rebuilds).
		void SetHotReloadShadowCopyEnabled(bool enabled) { m_HotReloadShadowCopy = enabled; }
		bool IsHotReloadShadowCopyEnabled() const { return m_HotReloadShadowCopy; }

		[[nodiscard]] std::vector<LoadedModuleInfo> GetLoadedModules() const;
		[[nodiscard]] std::vector<ModuleEditorCommand> GetEditorCommands() const;
		[[nodiscard]] bool HasModule(const std::string& name) const;
		TomCatModule::HostKind GetHostKind() const { return m_HostKind; }

		// Called by the host API while TomCatModuleMain runs on the current
		// module's behalf; attributes the command to that module.
		void PublishEditorCommand(const std::string& label,
			void (*callback)());
		// Attributes an importer registration to the module being loaded so
		// unload can remove it before the library is released.
		int32_t RegisterPanel(const char*,const char*,TomCatModule::PanelCallback);
        std::vector<ModulePanel> GetPanels() const;
		int32_t RegisterRenderPass(const char* id, TomCatModule::RenderPassHookPoint hook,
			TomCatModule::RenderPassCallback execute, const char* explicitOwner = nullptr);
		std::vector<ModuleRenderPass> GetRenderPasses() const;
		bool EnableRenderPass(const std::string& id, bool enabled);
		bool MoveRenderPass(const std::string& id, bool earlier);
		uint32_t ExecuteRenderPasses(TomCatModule::RenderPassHookPoint hook,
			const TomCatModule::RenderPassContextV1& context);
		void UnregisterRenderPassesForOwner(const std::string& owner);
        void RecordModuleImporter(AssetType type);

	private:
		ModuleSystem() = default;

		struct LoadedModule
		{
			ModuleManifest Manifest;
			std::filesystem::path Path;
			std::filesystem::path ManifestPath;
			std::filesystem::path ProjectDirectory;
			std::filesystem::path LoadedLibraryPath;
			std::filesystem::path ShadowDirectory;
			std::filesystem::file_time_type SourceWriteTime{};
			uintmax_t SourceFileSize = 0;
			std::filesystem::file_time_type ManifestWriteTime{};
			uint32_t ReloadCount = 0;
			void* LibraryHandle = nullptr;
			uint64_t ProviderId = 0;
			std::vector<AssetType> RegisteredImporters;
		};

		[[nodiscard]] bool LoadModule(const std::filesystem::path& libraryPath,
			const ModuleManifest& manifest,
			const std::filesystem::path& projectDirectory, std::string& error,
			const std::filesystem::path& manifestPath = {},
			uint32_t reloadCount = 0);
		[[nodiscard]] bool UnloadModule(LoadedModule& loaded, std::string& error);
		[[nodiscard]] bool StageShadowCopy(const std::filesystem::path& sourceLibrary,
			const ModuleManifest& manifest,
			const std::filesystem::path& projectDirectory,
			std::filesystem::path& outShadowDir,
			std::filesystem::path& outShadowLibrary,
			std::string& error);

		std::vector<LoadedModule> m_Loaded;
		std::vector<ModuleEditorCommand> m_Commands;
        std::vector<ModulePanel> m_Panels;
		std::vector<ModuleRenderPass> m_RenderPasses;
		LoadedModule* m_PendingModule = nullptr;
		mutable std::mutex m_Mutex;
		TomCatModule::HostKind m_HostKind = TomCatModule::HostKind::Editor;
		std::filesystem::path m_CookedModuleRoot;
		bool m_HotReloadShadowCopy = true;
		uint64_t m_ShadowGeneration = 0;
	};

}
