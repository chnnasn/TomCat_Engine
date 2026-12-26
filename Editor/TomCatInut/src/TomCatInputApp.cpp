#include <TomCat.h>
#include <TomCat/Editor/EditorRuntimeBundle.h>
#include "EditorStartupWindow.h"
#include <TomCat/Utils/PathUtils.h>
#include "Automation/AutomationRegistry.h"
#include <yaml-cpp/yaml.h>
#include <fstream>
#include <iostream>

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef TC_PLATFORM_WINDOWS
	#include <Windows.h>
#endif

#ifdef TC_PLATFORM_WINDOWS
namespace TomCat {
	namespace {

		bool IsCliProxyRequested(int argc, wchar_t** argv)
		{
			return argc > 1 && argv && argv[1]
				&& std::wstring_view(argv[1]) == L"--cli";
		}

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
			return {};
#endif
		}

		std::wstring QuoteWindowsArgument(std::wstring_view value)
		{
			std::wstring result = L"\"";
			size_t backslashes = 0;
			for (const wchar_t character : value)
			{
				if (character == L'\\')
				{
					++backslashes;
					continue;
				}
				if (character == L'\"')
				{
					result.append(backslashes * 2 + 1, L'\\');
					result.push_back(character);
					backslashes = 0;
					continue;
				}
				result.append(backslashes, L'\\');
				backslashes = 0;
				result.push_back(character);
			}
			result.append(backslashes * 2, L'\\');
			result.push_back(L'\"');
			return result;
		}

		int RunPackagedCli(const EditorRuntimeBundleResult& runtime,
			const std::filesystem::path& workingDirectory, int argc, wchar_t** argv)
		{
#ifdef TC_PLATFORM_WINDOWS
			if (runtime.CliExecutable.empty())
				throw std::runtime_error("The packaged Editor runtime has no TomCatCLI executable");

			std::wstring command = QuoteWindowsArgument(runtime.CliExecutable.wstring());
			for (int index = 2; index < argc; ++index)
			{
				command.push_back(L' ');
				command += QuoteWindowsArgument(argv[index] ? argv[index] : L"");
			}
			std::vector<wchar_t> mutableCommand(command.begin(), command.end());
			mutableCommand.push_back(L'\0');

			STARTUPINFOW startup{};
			startup.cb = sizeof(startup);
			const HANDLE standardInput = GetStdHandle(STD_INPUT_HANDLE);
			const HANDLE standardOutput = GetStdHandle(STD_OUTPUT_HANDLE);
			const HANDLE standardError = GetStdHandle(STD_ERROR_HANDLE);
			const bool inheritStandardHandles =
				standardInput && standardInput != INVALID_HANDLE_VALUE
				&& standardOutput && standardOutput != INVALID_HANDLE_VALUE
				&& standardError && standardError != INVALID_HANDLE_VALUE;
			if (inheritStandardHandles)
			{
				startup.dwFlags = STARTF_USESTDHANDLES;
				startup.hStdInput = standardInput;
				startup.hStdOutput = standardOutput;
				startup.hStdError = standardError;
			}

			PROCESS_INFORMATION process{};
			if (!CreateProcessW(runtime.CliExecutable.c_str(), mutableCommand.data(),
				nullptr, nullptr, inheritStandardHandles ? TRUE : FALSE, 0, nullptr,
				workingDirectory.empty() ? nullptr : workingDirectory.c_str(),
				&startup, &process))
			{
				throw std::runtime_error("Could not start the packaged TomCatCLI (Win32 error "
					+ std::to_string(GetLastError()) + ")");
			}

			CloseHandle(process.hThread);
			const DWORD waitResult = WaitForSingleObject(process.hProcess, INFINITE);
			DWORD exitCode = 1;
			const bool readExitCode = GetExitCodeProcess(process.hProcess, &exitCode) != FALSE;
			CloseHandle(process.hProcess);
			if (waitResult != WAIT_OBJECT_0 || !readExitCode)
				throw std::runtime_error("Waiting for the packaged TomCatCLI failed (Win32 error "
					+ std::to_string(GetLastError()) + ")");
			return static_cast<int>(exitCode);
#else
			(void)runtime;
			(void)workingDirectory;
			(void)argc;
			(void)argv;
			throw std::runtime_error("The packaged TomCatCLI proxy is available only on Windows");
#endif
		}

	}

	std::optional<int> BootstrapTomCatEditor(int argc, wchar_t** argv,
		const std::filesystem::path& launchWorkingDirectory)
	{
		for (int index = 1; index < argc; ++index)
		{
			if (argv && argv[index] && std::wstring_view(argv[index]) == L"--export-automation-tools")
			{
				const bool legacyOnly = (index + 2 < argc && argv[index + 2]
					&& std::wstring_view(argv[index + 2]) == L"--legacy-only");
				std::filesystem::path outPath = (index + 1 < argc && argv[index + 1])
					? std::filesystem::path(argv[index + 1])
					: (launchWorkingDirectory / "AutomationTools.json");
				if (outPath.is_relative() && !launchWorkingDirectory.empty())
					outPath = launchWorkingDirectory / outPath;
				std::string error;
				if (!AutomationRegistry::Get().WriteToolsManifest(PathToUTF8(outPath), error, legacyOnly))
				{
					std::cerr << "Failed to export AutomationTools.json: " << error << "\n";
					return 1;
				}
				std::cout << "Exported " << AutomationRegistry::Get().All().size()
					<< " automation tools to " << PathToUTF8(outPath) << "\n";
				return 0;
			}
		}
		const bool showStartup = !IsCliProxyRequested(argc, argv);
		if (showStartup) {
			std::filesystem::path project;
			for (int index = 1; index < argc; ++index)
				if (argv[index] && argv[index][0] != L'-') { project = argv[index]; break; }
			if (project.is_relative() && !project.empty()) project = launchWorkingDirectory / project;
			EditorStartupWindow::Get().Start(project);
			// The window is already responsive while reading the small project label.
			std::error_code labelError;
			if (!project.empty() && std::filesystem::file_size(project, labelError) < 1024 * 1024 && !labelError) {
				try {
					std::ifstream input(project);
					const auto document = YAML::Load(input);
					if (document["Project"]["Name"])
						EditorStartupWindow::Get().SetProject(UTF8ToPath(document["Project"]["Name"].as<std::string>()).wstring());
				} catch (const YAML::Exception&) { /* Project opening reports invalid metadata. */ }
			}
		}
		const std::filesystem::path executableDirectory = ExecutableDirectory();
		if (executableDirectory.empty())
			throw std::runtime_error("Could not resolve the Editor executable directory");

		const bool cliRequested = IsCliProxyRequested(argc, argv);
		const std::filesystem::path payloadRoot =
			executableDirectory / ".tomcat-runtime";
		std::error_code pathError;
		pathError.clear();
		const bool payloadExists = std::filesystem::exists(payloadRoot, pathError);
		if (pathError)
			throw std::runtime_error("Could not inspect the packaged Editor runtime: "
				+ pathError.message());
		if (!payloadExists)
		{
			if (cliRequested)
				throw std::runtime_error(
					"--cli requires a packaged Editor runtime; no .tomcat-runtime payload was found");
			return std::nullopt;
		}
		pathError.clear();
		if (!std::filesystem::is_directory(payloadRoot, pathError) || pathError)
			throw std::runtime_error("The packaged Editor runtime payload is not a directory");

		EditorRuntimeBundleResult runtime;
		std::string configureError;
		if (!ConfigurePackagedEditorRuntime(payloadRoot, runtime, configureError,
			[showStartup](EditorRuntimeStage stage, uint64_t done, uint64_t total) {
				if (!showStartup) return;
				EditorStartupWindow::Get().Update(stage == EditorRuntimeStage::Extracting
					? L"正在解包文件" : stage == EditorRuntimeStage::Verifying
					? L"正在校验文件" : L"正在准备运行环境", done, total);
			}))
		{
			throw std::runtime_error(configureError.empty()
				? "The packaged Editor runtime could not be configured"
				: configureError);
		}
		if (!cliRequested)
			return std::nullopt;
		return RunPackagedCli(runtime,
			launchWorkingDirectory.empty() ? runtime.Root : launchWorkingDirectory,
			argc, argv);
	}

}

#endif
#define TC_APPLICATION_PRODUCT TomCat::ApplicationProduct::Editor
#ifdef TC_PLATFORM_WINDOWS
#define TC_APPLICATION_BOOTSTRAP(argc, argv, launchWorkingDirectory) \
	TomCat::BootstrapTomCatEditor(argc, argv, launchWorkingDirectory)
#define TC_APPLICATION_STARTUP_ERROR(message) TomCat::EditorStartupWindow::Get().Fail(message)
#endif
#include <platform/Window/HighPerformanceGpu.h>
#include <TomCat/Core/EntryPoint.h>
#include <TomCat/Utils/PathUtils.h>

#include "EditorLayer.h"

#include <utility>

namespace TomCat {

	

	class TomCatInput : public Application
	{
	public:
		void OnFirstFramePresented() override { EditorStartupWindow::Get().Close(); }
		TomCatInput(ApplicationCommandLineArgs args)
			: Application([] {
                    EditorStartupWindow::Get().Update(L"正在初始化编辑器");
                    WindowProps props("TomCatEditor",1440,900,"Packages/Resources/Icons/Logo.ico");
                    props.FitToWorkArea=true;
                    props.EditorStyling=true;
                    return props;
                }(),true)
		{
			// The entry point has already removed engine switches and made the
			// project path absolute. Take the first positional argument so other
			// leading flags are never opened as a project file.
			std::filesystem::path startupProjectPath;
			for (int index = 1; index < args.Count; ++index)
			{
				const char* argument = args[index];
				if (!argument || argument[0] == '\0')
					continue;
				if (argument[0] == '-')
				{
					TC_Core_Warn("Ignoring unrecognized Editor command-line option '{0}'", argument);
					continue;
				}
				startupProjectPath = UTF8ToPath(argument);
				break;
			}
			
			// EditorLayer acquires the project lock and validates current formats
			// before activating the project.
			PushLayer(new EditorLayer(std::move(startupProjectPath)));
		}

	};

	Application* CreateApplication(ApplicationCommandLineArgs args)
	{
		return new TomCatInput(args);
	}

}
