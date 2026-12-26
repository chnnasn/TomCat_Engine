#include "tcpch.h"
#ifdef TC_PLATFORM_LINUX
#include "platform/Linux/LinuxProcess.h"
#include <unistd.h>
#endif
#include "ProjectManager.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"
#include "TomCat/Utils/PlatformUtils.h"
#include "TomCat/Asset/AssetRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"

#include <glm/glm.hpp>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <unordered_set>
#include <string_view>
#include <array>
#include <cstdint>
#include <cwctype>
#include <iterator>

namespace TomCat {

	namespace {
		constexpr int s_HubSettingsSchemaVersion = 1;

		std::string EscapeJsonString(std::string_view value)
		{
			static constexpr char hex[] = "0123456789ABCDEF";
			std::string escaped;
			escaped.reserve(value.size() + 2);
			escaped.push_back('"');
			for (const unsigned char character : value)
			{
				switch (character)
				{
					case '"': escaped += "\\\""; break;
					case '\\': escaped += "\\\\"; break;
					case '\b': escaped += "\\b"; break;
					case '\f': escaped += "\\f"; break;
					case '\n': escaped += "\\n"; break;
					case '\r': escaped += "\\r"; break;
					case '\t': escaped += "\\t"; break;
					default:
						if (character < 0x20)
						{
							escaped += "\\u00";
							escaped.push_back(hex[(character >> 4) & 0x0F]);
							escaped.push_back(hex[character & 0x0F]);
						}
						else
						{
							escaped.push_back(static_cast<char>(character));
						}
						break;
				}
			}
			escaped.push_back('"');
			return escaped;
		}

		enum class JsonValueType
		{
			Null,
			Boolean,
			Number,
			String,
			Array,
			Object
		};

		struct JsonValue
		{
			JsonValueType Type = JsonValueType::Null;
			std::string Text;
			std::vector<JsonValue> Array;
			std::unordered_map<std::string, JsonValue> Object;

			const JsonValue* Find(std::string_view key) const
			{
				const auto found = Object.find(std::string(key));
				return found == Object.end() ? nullptr : &found->second;
			}
		};

		class JsonParser
		{
		public:
			explicit JsonParser(std::string_view input)
				: m_Input(input)
			{
			}

			JsonValue Parse()
			{
				SkipWhitespace();
				JsonValue value = ParseValue(0);
				SkipWhitespace();
				if (m_Position != m_Input.size())
					Fail("unexpected trailing data");
				return value;
			}

		private:
			[[noreturn]] void Fail(const char* message) const
			{
				throw std::runtime_error(std::string(message) + " at byte " +
					std::to_string(m_Position));
			}

			void SkipWhitespace()
			{
				while (m_Position < m_Input.size())
				{
					const char character = m_Input[m_Position];
					if (character != ' ' && character != '\t' && character != '\r' && character != '\n')
						break;
					++m_Position;
				}
			}

			bool Consume(char expected)
			{
				if (m_Position >= m_Input.size() || m_Input[m_Position] != expected)
					return false;
				++m_Position;
				return true;
			}

			void ConsumeLiteral(std::string_view literal)
			{
				if (m_Input.substr(m_Position, literal.size()) != literal)
					Fail("invalid literal");
				m_Position += literal.size();
			}

			JsonValue ParseValue(size_t depth)
			{
				if (depth > 64)
					Fail("JSON nesting is too deep");
				if (m_Position >= m_Input.size())
					Fail("expected a JSON value");

				switch (m_Input[m_Position])
				{
					case 'n':
						ConsumeLiteral("null");
						return {};
					case 't':
						ConsumeLiteral("true");
						return { JsonValueType::Boolean, "true" };
					case 'f':
						ConsumeLiteral("false");
						return { JsonValueType::Boolean, "false" };
					case '"':
						return { JsonValueType::String, ParseString() };
					case '[':
						return ParseArray(depth);
					case '{':
						return ParseObject(depth);
					default:
						if (m_Input[m_Position] == '-' ||
							(m_Input[m_Position] >= '0' && m_Input[m_Position] <= '9'))
						{
							return { JsonValueType::Number, ParseNumber() };
						}
						Fail("invalid JSON value");
				}
			}

			JsonValue ParseArray(size_t depth)
			{
				JsonValue value;
				value.Type = JsonValueType::Array;
				++m_Position;
				SkipWhitespace();
				if (Consume(']'))
					return value;

				while (true)
				{
					SkipWhitespace();
					value.Array.emplace_back(ParseValue(depth + 1));
					SkipWhitespace();
					if (Consume(']'))
						return value;
					if (!Consume(','))
						Fail("expected ',' or ']' in array");
				}
			}

			JsonValue ParseObject(size_t depth)
			{
				JsonValue value;
				value.Type = JsonValueType::Object;
				++m_Position;
				SkipWhitespace();
				if (Consume('}'))
					return value;

				while (true)
				{
					SkipWhitespace();
					if (m_Position >= m_Input.size() || m_Input[m_Position] != '"')
						Fail("expected a string key in object");
					std::string key = ParseString();
					SkipWhitespace();
					if (!Consume(':'))
						Fail("expected ':' after object key");
					SkipWhitespace();
					JsonValue member = ParseValue(depth + 1);
					if (!value.Object.emplace(std::move(key), std::move(member)).second)
						Fail("duplicate object key");
					SkipWhitespace();
					if (Consume('}'))
						return value;
					if (!Consume(','))
						Fail("expected ',' or '}' in object");
				}
			}

			static int HexDigit(char character)
			{
				if (character >= '0' && character <= '9')
					return character - '0';
				if (character >= 'a' && character <= 'f')
					return character - 'a' + 10;
				if (character >= 'A' && character <= 'F')
					return character - 'A' + 10;
				return -1;
			}

			uint32_t ParseHexCodeUnit()
			{
				if (m_Position + 4 > m_Input.size())
					Fail("incomplete Unicode escape");
				uint32_t value = 0;
				for (int index = 0; index < 4; ++index)
				{
					const int digit = HexDigit(m_Input[m_Position++]);
					if (digit < 0)
						Fail("invalid Unicode escape");
					value = (value << 4) | static_cast<uint32_t>(digit);
				}
				return value;
			}

			static void AppendUTF8(std::string& output, uint32_t codePoint)
			{
				if (codePoint <= 0x7F)
					output.push_back(static_cast<char>(codePoint));
				else if (codePoint <= 0x7FF)
				{
					output.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
					output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
				}
				else if (codePoint <= 0xFFFF)
				{
					output.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
					output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
					output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
				}
				else
				{
					output.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
					output.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
					output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
					output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
				}
			}

			std::string ParseString()
			{
				if (!Consume('"'))
					Fail("expected string");
				std::string value;
				while (m_Position < m_Input.size())
				{
					const unsigned char character =
						static_cast<unsigned char>(m_Input[m_Position++]);
					if (character == '"')
						return value;
					if (character < 0x20)
						Fail("unescaped control character in string");
					if (character != '\\')
					{
						value.push_back(static_cast<char>(character));
						continue;
					}

					if (m_Position >= m_Input.size())
						Fail("incomplete string escape");
					const char escape = m_Input[m_Position++];
					switch (escape)
					{
						case '"': value.push_back('"'); break;
						case '\\': value.push_back('\\'); break;
						case '/': value.push_back('/'); break;
						case 'b': value.push_back('\b'); break;
						case 'f': value.push_back('\f'); break;
						case 'n': value.push_back('\n'); break;
						case 'r': value.push_back('\r'); break;
						case 't': value.push_back('\t'); break;
						case 'u':
						{
							uint32_t codePoint = ParseHexCodeUnit();
							if (codePoint >= 0xD800 && codePoint <= 0xDBFF)
							{
								if (m_Position + 2 > m_Input.size() ||
									m_Input[m_Position] != '\\' || m_Input[m_Position + 1] != 'u')
								{
									Fail("high surrogate is not followed by a low surrogate");
								}
								m_Position += 2;
								const uint32_t lowSurrogate = ParseHexCodeUnit();
								if (lowSurrogate < 0xDC00 || lowSurrogate > 0xDFFF)
									Fail("invalid low surrogate");
								codePoint = 0x10000 +
									((codePoint - 0xD800) << 10) + (lowSurrogate - 0xDC00);
							}
							else if (codePoint >= 0xDC00 && codePoint <= 0xDFFF)
							{
								Fail("unexpected low surrogate");
							}
							AppendUTF8(value, codePoint);
							break;
						}
						default: Fail("invalid string escape");
					}
				}
				Fail("unterminated string");
			}

			std::string ParseNumber()
			{
				const size_t start = m_Position;
				Consume('-');
				if (m_Position >= m_Input.size())
					Fail("incomplete number");
				if (m_Input[m_Position] == '0')
				{
					++m_Position;
					if (m_Position < m_Input.size() &&
						m_Input[m_Position] >= '0' && m_Input[m_Position] <= '9')
					{
						Fail("leading zero in number");
					}
				}
				else
				{
					if (m_Input[m_Position] < '1' || m_Input[m_Position] > '9')
						Fail("invalid number");
					while (m_Position < m_Input.size() &&
						m_Input[m_Position] >= '0' && m_Input[m_Position] <= '9')
					{
						++m_Position;
					}
				}

				if (m_Position < m_Input.size() && m_Input[m_Position] == '.')
				{
					++m_Position;
					const size_t fractionStart = m_Position;
					while (m_Position < m_Input.size() &&
						m_Input[m_Position] >= '0' && m_Input[m_Position] <= '9')
					{
						++m_Position;
					}
					if (fractionStart == m_Position)
						Fail("fraction requires at least one digit");
				}

				if (m_Position < m_Input.size() &&
					(m_Input[m_Position] == 'e' || m_Input[m_Position] == 'E'))
				{
					++m_Position;
					if (m_Position < m_Input.size() &&
						(m_Input[m_Position] == '+' || m_Input[m_Position] == '-'))
					{
						++m_Position;
					}
					const size_t exponentStart = m_Position;
					while (m_Position < m_Input.size() &&
						m_Input[m_Position] >= '0' && m_Input[m_Position] <= '9')
					{
						++m_Position;
					}
					if (exponentStart == m_Position)
						Fail("exponent requires at least one digit");
				}
				return std::string(m_Input.substr(start, m_Position - start));
			}

		private:
			std::string_view m_Input;
			size_t m_Position = 0;
		};

		bool PrepareManagedDirectory(const std::filesystem::path& requestedDirectory,
			std::filesystem::path& preparedDirectory, const char* description)
		{
			if (requestedDirectory.empty())
			{
				TC_Core_Error("{0} directory cannot be empty", description);
				return false;
			}

			std::error_code error;
			preparedDirectory = std::filesystem::absolute(requestedDirectory, error);
			if (error)
			{
				TC_Core_Error("Could not resolve {0} directory '{1}': {2}", description,
					PathToUTF8(requestedDirectory), error.message());
				return false;
			}
			preparedDirectory = preparedDirectory.lexically_normal();

			const bool exists = std::filesystem::exists(preparedDirectory, error);
			if (error)
			{
				TC_Core_Error("Could not inspect {0} directory '{1}': {2}", description,
					PathToUTF8(preparedDirectory), error.message());
				return false;
			}
			if (!exists)
			{
				std::filesystem::create_directories(preparedDirectory, error);
				if (error)
				{
					TC_Core_Error("Could not create {0} directory '{1}': {2}", description,
						PathToUTF8(preparedDirectory), error.message());
					return false;
				}
			}

			error.clear();
			if (!std::filesystem::is_directory(preparedDirectory, error) || error)
			{
				TC_Core_Error("{0} path is not an accessible directory: {1}{2}", description,
					PathToUTF8(preparedDirectory), error ? " (" + error.message() + ")" : std::string{});
				return false;
			}

			// Constructing an iterator is the first operation that exposes directory
			// ACL/share failures. Probe it before publishing the new setting.
			std::filesystem::directory_iterator probe(preparedDirectory, error);
			if (error)
			{
				TC_Core_Error("Could not enumerate {0} directory '{1}': {2}", description,
					PathToUTF8(preparedDirectory), error.message());
				return false;
			}
			(void)probe;
			return true;
		}

		std::string ProjectPathKey(const std::filesystem::path& path)
		{
			std::error_code error;
			std::filesystem::path absolutePath = std::filesystem::absolute(path, error);
			if (error)
				absolutePath = path;
			absolutePath = absolutePath.lexically_normal();
#ifdef TC_PLATFORM_WINDOWS
			std::wstring folded = absolutePath.wstring();
			if (!folded.empty())
			{
				const int required = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
					folded.data(), static_cast<int>(folded.size()), nullptr, 0, nullptr, nullptr, 0);
				if (required > 0)
				{
					std::wstring output(static_cast<size_t>(required), L'\0');
					if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
						folded.data(), static_cast<int>(folded.size()), output.data(), required,
						nullptr, nullptr, 0) > 0)
						folded = std::move(output);
				}
			}
			return PathToUTF8(std::filesystem::path(folded).lexically_normal());
#else
			return PathToUTF8(absolutePath);
#endif
		}

#ifdef _WIN32
		std::wstring ExtendedLengthPath(const std::filesystem::path& path)
		{
			std::error_code error;
			std::filesystem::path absolutePath = std::filesystem::absolute(path, error);
			std::wstring value = (error ? path : absolutePath).lexically_normal().wstring();
			if (value.rfind(L"\\\\?\\", 0) == 0)
				return value;
			if (value.rfind(L"\\\\", 0) == 0)
				return L"\\\\?\\UNC\\" + value.substr(2);
			return L"\\\\?\\" + value;
		}

		std::wstring QuoteWindowsArgument(const std::wstring& value)
		{
			std::wstring result = L"\"";
			size_t backslashes = 0;
			for (wchar_t character : value)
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

		std::optional<std::string> QueryProductInfo(
			const std::filesystem::path& executablePath)
		{
			SECURITY_ATTRIBUTES security{};
			security.nLength = sizeof(security);
			security.bInheritHandle = TRUE;
			HANDLE readPipe = nullptr;
			HANDLE writePipe = nullptr;
			if (!CreatePipe(&readPipe, &writePipe, &security, 0))
				return std::nullopt;
			if (!SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0))
			{
				CloseHandle(readPipe);
				CloseHandle(writePipe);
				return std::nullopt;
			}

			STARTUPINFOW startup{};
			startup.cb = sizeof(startup);
			startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
			startup.wShowWindow = SW_HIDE;
			startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
			startup.hStdOutput = writePipe;
			startup.hStdError = writePipe;
			PROCESS_INFORMATION process{};
			const std::wstring applicationPath = ExtendedLengthPath(executablePath);
			std::wstring command = QuoteWindowsArgument(applicationPath)
				+ L" --product-info-json";
			const std::wstring workingDirectory =
				ExtendedLengthPath(executablePath.parent_path());
			const BOOL launched = CreateProcessW(applicationPath.c_str(), command.data(),
				nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
				workingDirectory.c_str(), &startup, &process);
			CloseHandle(writePipe);
			if (!launched)
			{
				CloseHandle(readPipe);
				return std::nullopt;
			}

			// A large EVB single-file Editor spends a few seconds initializing its
			// virtual filesystem even though --product-info-json skips extraction.
			// Keep the probe bounded, but leave enough margin for cold disks and CI.
			const DWORD waitResult = WaitForSingleObject(process.hProcess, 10000);
			if (waitResult != WAIT_OBJECT_0)
			{
				TerminateProcess(process.hProcess, 124);
				WaitForSingleObject(process.hProcess, 1000);
			}

			std::string output;
			std::array<char, 4096> buffer{};
			while (output.size() < 64 * 1024)
			{
				DWORD available = 0;
				if (!PeekNamedPipe(readPipe, nullptr, 0, nullptr, &available, nullptr)
					|| available == 0)
					break;
				DWORD bytesRead = 0;
				const DWORD requested = (std::min)(available,
					static_cast<DWORD>(buffer.size()));
				if (!ReadFile(readPipe, buffer.data(), requested, &bytesRead, nullptr)
					|| bytesRead == 0)
					break;
				output.append(buffer.data(), bytesRead);
			}
			CloseHandle(readPipe);

			DWORD exitCode = 1;
			GetExitCodeProcess(process.hProcess, &exitCode);
			CloseHandle(process.hThread);
			CloseHandle(process.hProcess);
			if (waitResult != WAIT_OBJECT_0 || exitCode != 0 || output.empty()
				|| output.size() >= 64 * 1024)
				return std::nullopt;
			return output;
		}

#elif defined(TC_PLATFORM_LINUX)
        std::optional<std::string> QueryProductInfo(const std::filesystem::path& executablePath)
        {
            auto result = Linux::RunProcess({PathToUTF8(executablePath), "--product-info-json"},
                executablePath.parent_path(), std::chrono::seconds(10), false);
            if (result.ExitCode != 0 || result.Output.empty() || result.Output.size() >= 64 * 1024)
                return std::nullopt;
            return result.Output;
        }
#endif
#if defined(TC_PLATFORM_WINDOWS) || defined(TC_PLATFORM_LINUX)
		std::optional<EditorInstallation> InspectEditorExecutable(
			const std::filesystem::path& executablePath)
		{
			const auto productInfo = QueryProductInfo(executablePath);
			if (!productInfo)
				return std::nullopt;
			try
			{
				const JsonValue root = JsonParser{ *productInfo }.Parse();
				if (root.Type != JsonValueType::Object)
					return std::nullopt;
				const JsonValue* product = root.Find("product");
				const JsonValue* version = root.Find("version");
				const JsonValue* buildID = root.Find("buildId");
				if (!product || product->Type != JsonValueType::String
					|| product->Text != "Editor"
					|| !version || version->Type != JsonValueType::String
					|| version->Text.empty()
					|| !buildID || buildID->Type != JsonValueType::String
					|| buildID->Text.empty())
					return std::nullopt;
				return EditorInstallation{
					version->Text, buildID->Text, executablePath.lexically_normal() };
			}
			catch (const std::exception&)
			{
				return std::nullopt;
			}
		}

#endif

	}

	ProjectManager& ProjectManager::Get()
	{
		static ProjectManager instance;
		return instance;
	}

	ProjectManager::ProjectManager()
	{
		LoadHubSettings();
	}

	ProjectManager::ProjectManager(const std::filesystem::path& hubSettingsPath)
		: m_HubSettingsPathOverride(hubSettingsPath)
	{
		if (!hubSettingsPath.is_absolute())
			throw std::invalid_argument("Hub settings path must be absolute");
		LoadHubSettings();
	}

	bool ProjectManager::SetProjectDirectory(const std::filesystem::path& directory)
	{
		std::filesystem::path preparedDirectory;
		if (!PrepareManagedDirectory(directory, preparedDirectory, "Project"))
			return false;

		const std::filesystem::path previousDirectory = m_ProjectDirectory;
		const std::vector<Ref<Project>> previousProjects = m_Projects;
		const std::unordered_map<std::string, std::string> previousLastOpenedTimes = m_ProjectLastOpenedTimes;
		m_ProjectDirectory = std::move(preparedDirectory);
		if (!ScanProjectsInternal() || !SaveHubSettings())
		{
			m_ProjectDirectory = previousDirectory;
			m_Projects = previousProjects;
			m_ProjectLastOpenedTimes = previousLastOpenedTimes;
			return false;
		}
		return true;
	}

	bool ProjectManager::SetEditorDirectory(const std::filesystem::path& directory)
	{
		std::filesystem::path preparedDirectory;
		if (!PrepareManagedDirectory(directory, preparedDirectory, "Editor"))
			return false;
		const std::filesystem::path previousDirectory = m_EditorDirectory;
		const std::vector<EditorInstallation> previousInstallations = m_EditorInstallations;
		m_EditorDirectory = std::move(preparedDirectory);
		if (!ScanEditorInstallations() || !SaveHubSettings())
		{
			m_EditorDirectory = previousDirectory;
			m_EditorInstallations = previousInstallations;
			return false;
		}
		return true;
	}

	bool ProjectManager::ScanEditorInstallations()
	{
		std::vector<EditorInstallation> installations;
		std::error_code error;
		if (!std::filesystem::is_directory(m_EditorDirectory, error) || error)
		{
			TC_Core_Error("Editor directory is not accessible: {0}{1}", PathToUTF8(m_EditorDirectory),
				error ? " (" + error.message() + ")" : std::string{});
			return false;
		}

		// Enumerate each directory independently: an EVB virtual folder or a
		// disappearing child must not discard Editors found in sibling folders.
		std::vector<std::filesystem::path> pending{ m_EditorDirectory };
		std::vector<std::filesystem::path> candidates;
		while (!pending.empty())
		{
			const auto directory = pending.back();
			pending.pop_back();
			std::filesystem::directory_iterator iterator(directory, error), end;
			if (error)
			{
				TC_Core_Warn("Could not enumerate Editor search folder '{0}': {1}",
					PathToUTF8(directory), error.message());
				if (directory == m_EditorDirectory)
					return false;
				error.clear();
				continue;
			}
			while (iterator != end)
			{
				const auto entry = *iterator;
				std::error_code entryError;
				const auto status = entry.symlink_status(entryError);
				if (entryError)
					TC_Core_Warn("Could not inspect Editor search entry '{0}': {1}",
						PathToUTF8(entry.path()), entryError.message());
				else if (std::filesystem::is_directory(status))
					pending.push_back(entry.path());
				else if (entry.is_regular_file(entryError) && !entryError)
				{
#ifdef TC_PLATFORM_LINUX
                    if (entry.path().extension().empty() && access(entry.path().c_str(), X_OK) == 0)
#else
					std::wstring extension = entry.path().extension().wstring();
					std::transform(extension.begin(), extension.end(), extension.begin(),
						[](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
					if (extension == L".exe")
#endif
						candidates.push_back(entry.path());
				}
				iterator.increment(error);
				if (error)
				{
					TC_Core_Warn("Editor search folder '{0}' changed during enumeration: {1}",
						PathToUTF8(directory), error.message());
					error.clear();
					break;
				}
			}
		}
		// Probing starts only after directory handles are closed. A packaged
		// executable may initialize its virtual filesystem during the probe.
		for (const auto& candidate : candidates)
			if (auto installation = InspectEditorExecutable(candidate))
				installations.push_back(std::move(*installation));
		std::sort(installations.begin(), installations.end(),
			[](const EditorInstallation& left, const EditorInstallation& right)
			{
				if (left.Version != right.Version)
					return left.Version < right.Version;
				return PathToUTF8(left.ExecutablePath) < PathToUTF8(right.ExecutablePath);
			});
		m_EditorInstallations = std::move(installations);
		return true;
	}

	std::optional<std::vector<std::string>> ProjectManager::GetEditorVersions()
	{
		std::vector<std::string> versions;
		for (const EditorInstallation& installation : m_EditorInstallations)
		{
			if (versions.empty() || versions.back() != installation.Version)
				versions.push_back(installation.Version);
		}
		return versions;
	}

	bool ProjectManager::ScanProjects()
	{
		return ScanProjectsInternal();
	}

	bool ProjectManager::ScanProjectsInternal()
	{
		std::vector<Ref<Project>> scannedProjects;
		std::unordered_set<std::string> seen;

		auto addProjectFile = [&](const std::filesystem::path& file) -> bool
		{
			std::error_code error;
			const bool regularFile = std::filesystem::is_regular_file(file, error);
			if (error)
			{
				if (error == std::errc::no_such_file_or_directory)
					return true;
				TC_Core_Error("Could not inspect project file '{0}': {1}",
					PathToUTF8(file), error.message());
				return false;
			}
			if (!regularFile)
				return true;

			const std::string key = ProjectPathKey(file);
			if (m_IgnoredProjectPaths.find(key) != m_IgnoredProjectPaths.end()
				|| seen.find(key) != seen.end())
				return true;

			Ref<Project> project;
			try
			{
				project = InspectProject(file);
			}
			catch (const std::exception& exception)
			{
				TC_Core_Error("Could not load project '{0}': {1}", PathToUTF8(file), exception.what());
				return true;
			}
			if (project)
			{
				ApplyStoredLastOpenedTime(project, m_ProjectLastOpenedTimes);
				seen.insert(key);
				scannedProjects.push_back(project);
			}
			return true;
		};

		// 1. Scan the default project directory (one level deep). Build a new
		// result off to the side so a transient I/O error cannot wipe the Hub list.
		if (!m_ProjectDirectory.empty())
		{
			std::error_code error;
			const bool directoryExists = std::filesystem::is_directory(m_ProjectDirectory, error);
			if (error)
			{
				TC_Core_Error("Could not inspect Project directory '{0}': {1}",
					PathToUTF8(m_ProjectDirectory), error.message());
				return false;
			}
			if (directoryExists)
			{
				std::filesystem::directory_iterator projects(m_ProjectDirectory, error), end;
				if (error)
				{
					TC_Core_Error("Could not enumerate Project directory '{0}': {1}",
						PathToUTF8(m_ProjectDirectory), error.message());
					return false;
				}
				for (; projects != end; projects.increment(error))
				{
					std::error_code entryError;
					if (!projects->is_directory(entryError))
					{
						if (entryError)
						{
							TC_Core_Error("Could not inspect Project directory entry '{0}': {1}",
								PathToUTF8(projects->path()), entryError.message());
							return false;
						}
						continue;
					}

					std::filesystem::directory_iterator files(projects->path(), entryError), fileEnd;
					if (entryError)
					{
						TC_Core_Error("Could not enumerate project folder '{0}': {1}",
							PathToUTF8(projects->path()), entryError.message());
						return false;
					}
					for (; files != fileEnd; files.increment(entryError))
					{
						if (IsProjectFile(files->path()))
						{
							if (!addProjectFile(files->path()))
								return false;
							break;
						}
					}
					if (entryError)
					{
						TC_Core_Error("Failed while enumerating project folder '{0}': {1}",
							PathToUTF8(projects->path()), entryError.message());
						return false;
					}
				}
				if (error)
				{
					TC_Core_Error("Failed while enumerating Project directory '{0}': {1}",
						PathToUTF8(m_ProjectDirectory), error.message());
					return false;
				}
			}
		}

		// 2. Add projects serialized locally (added from any other path).
		for (const auto& path : m_KnownProjectPaths)
		{
			if (!addProjectFile(path))
				return false;
		}

		std::sort(scannedProjects.begin(), scannedProjects.end(),
			[](const Ref<Project>& a, const Ref<Project>& b) {
				return a->GetLastOperationTime() > b->GetLastOperationTime();
			});
		m_Projects = std::move(scannedProjects);
		return true;
	}

	namespace {
		bool HasNonEmptySampleFile(const std::filesystem::path& path)
		{
			std::error_code error;
			if (!std::filesystem::is_regular_file(path, error) || error)
				return false;
			const auto size = std::filesystem::file_size(path, error);
			return !error && size > 0;
		}

		bool WriteSampleScene(const std::filesystem::path& destination, const std::string& templateName)
		{
			// SceneSerializer owns the current schema version and field set. Generating
			// starter scenes through it prevents packaged templates from drifting.
			auto scene = CreateRef<Scene>();
			scene->SetSceneName("sample");
			Entity mainCamera = scene->CreateEntityWithUUID(
				UUID(1000000000000000001ULL), "MainCamera");
			auto& camera = mainCamera.AddComponent<C_Camera>();
			if (templateName == "2D")
			{
				camera._Camera.SetOrthographic(10.0f, 0.0f, 1000.0f);
			}
			else
			{
				camera._Camera.SetPerspective(glm::radians(45.0f), 0.01f, 1000.0f);
				Entity sun = scene->CreateEntityWithUUID(
					UUID(1000000000000000002ULL), "Directional Light");
				sun.AddComponent<Light3D>().Type = 0;
				auto& sunTransform = sun.GetComponent<Transform>();
				sunTransform._LocalRotation = glm::radians(glm::vec3(55.0f, -30.0f, 0.0f));
				sunTransform._Rotation = sunTransform._LocalRotation;

				Entity environment = scene->CreateEntityWithUUID(
					UUID(1000000000000000003ULL), "Environment");
				environment.AddComponent<Environment3D>().ShowSky = true;
			}

			// The active Editor may still own a different project. Encode the
			// starter without importing it through the active AssetManager.
			std::string document, error;
			if (!SceneArchiveCodec::Encode(scene, document, error)
				|| !FileSystem::WriteFileAtomically(destination, document, error))
			{
				TC_Core_Error("Cannot create starter scene '{0}': {1}", PathToUTF8(destination), error);
				return false;
			}
			return HasNonEmptySampleFile(destination);
		}
	}

	bool ProjectManager::InstallSampleScene(const Ref<Project>& project, const std::string& templateName)
	{
		if (!project)
			return false;

		const std::filesystem::path destination = project->GetAssetPath() / "sample.tomcat";
		std::error_code error;
		std::filesystem::create_directories(destination.parent_path(), error);
		if (error)
		{
			TC_Core_Error("Could not create the project's asset directory '{0}': {1}",
				PathToUTF8(destination.parent_path()), error.message());
			return false;
		}

		AssetRegistry registry;
		if (!registry.Initialize(project->GetAssetPath(), project->GetLibraryPath())
			|| !registry.IsManagedPath(destination, true))
			return false;
		auto registerSample = [&]()
		{
			const AssetHandle handle = registry.ImportAsset(destination);
			registry.Shutdown();
			if (static_cast<uint64_t>(handle) == 0)
				return false;
			project->SetStartSceneHandle(handle);
			return project->SetStartScene("sample.tomcat") && project->Save();
		};
		if (HasNonEmptySampleFile(destination))
		{
			if (!SceneSerializer::ValidateCurrentFormat(destination))
			{
				TC_Core_Error("Existing starter scene is not in the current format: {0}",
					PathToUTF8(destination));
				return false;
			}
			return registerSample();
		}

		return WriteSampleScene(destination, templateName) && registerSample();
	}

	Ref<Project> ProjectManager::CreateProject(const std::filesystem::path& projectPath, const ProjectConfig& config)
	{
		auto project = Project::CreateNew(projectPath, config);
		if (project)
		{
			const std::vector<std::filesystem::path> previousKnownProjectPaths = m_KnownProjectPaths;
			const std::unordered_set<std::string> previousIgnoredProjectPaths = m_IgnoredProjectPaths;
			m_IgnoredProjectPaths.erase(ProjectPathKey(project->GetProjectPath()));

			// Remember the project even when it lives outside any mount, so it
			// stays in the list after a restart.
			const std::string projectKey = ProjectPathKey(project->GetProjectPath());
			bool found = false;
			for (const auto& known : m_KnownProjectPaths)
			{
				if (ProjectPathKey(known) == projectKey)
				{
					found = true;
					break;
				}
			}
			if (!found)
				m_KnownProjectPaths.push_back(projectPath);

			if (!RecordProjectOpened(project))
			{
				m_KnownProjectPaths = previousKnownProjectPaths;
				m_IgnoredProjectPaths = previousIgnoredProjectPaths;
				TC_Core_Error("Project '{0}' was created on disk, but could not be added to the Hub",
					PathToUTF8(project->GetProjectPath()));
				return nullptr;
			}

			m_Projects.push_back(project);
		}
		return project;
	}

	Ref<Project> ProjectManager::InspectProject(
		const std::filesystem::path& projectPath) const
	{
		return Project::Inspect(projectPath);
	}

	Ref<Project> ProjectManager::LoadProject(const std::filesystem::path& projectPath)
	{
		return ActivateLoadedProject(Project::Load(projectPath));
	}

	Ref<Project> ProjectManager::ActivateLoadedProject(Ref<Project> project)
	{
		if (project)
		{
			const std::unordered_set<std::string> previousIgnoredProjectPaths = m_IgnoredProjectPaths;
			m_IgnoredProjectPaths.erase(ProjectPathKey(project->GetProjectPath()));
			if (!RecordProjectOpened(project))
			{
				m_IgnoredProjectPaths = previousIgnoredProjectPaths;
				TC_Core_Warn("Project loaded, but its Hub recency metadata could not be saved");
			}
			m_ActiveProject = project;
		}
		return project;
	}

	Ref<Project> ProjectManager::AddProject(const std::filesystem::path& projectPath)
	{
		// The Hub only needs metadata and must never upgrade a project merely
		// because the user added it to the list. The Editor owns the preview,
		// confirmation, write lock and transactional migration flow.
		auto project = Project::Inspect(projectPath);
		if (project)
		{
			const std::vector<std::filesystem::path> previousKnownProjectPaths = m_KnownProjectPaths;
			const std::unordered_set<std::string> previousIgnoredProjectPaths = m_IgnoredProjectPaths;
			const std::unordered_map<std::string, std::string> previousLastOpenedTimes = m_ProjectLastOpenedTimes;
			const std::vector<Ref<Project>> previousProjects = m_Projects;
			const bool removedFromIgnored = m_IgnoredProjectPaths.erase(
				ProjectPathKey(project->GetProjectPath())) != 0;
			const std::string projectKey = ProjectPathKey(project->GetProjectPath());
			bool found = false;
			for (const auto& known : m_KnownProjectPaths)
			{
				if (ProjectPathKey(known) == projectKey)
				{
					found = true;
					break;
				}
			}
			if (!found)
				m_KnownProjectPaths.push_back(projectPath);

			if (!ScanProjectsInternal())
			{
				m_KnownProjectPaths = previousKnownProjectPaths;
				m_IgnoredProjectPaths = previousIgnoredProjectPaths;
				m_ProjectLastOpenedTimes = previousLastOpenedTimes;
				m_Projects = previousProjects;
				return nullptr;
			}

			if ((!found || removedFromIgnored) && !SaveHubSettings())
			{
				m_KnownProjectPaths = previousKnownProjectPaths;
				m_IgnoredProjectPaths = previousIgnoredProjectPaths;
				m_ProjectLastOpenedTimes = previousLastOpenedTimes;
				m_Projects = previousProjects;
				return nullptr;
			}
			ApplyStoredLastOpenedTime(project, m_ProjectLastOpenedTimes);
		}
		return project;
	}

	bool ProjectManager::RemoveProject(const std::filesystem::path& projectPath)
	{
		const std::string projectKey = ProjectPathKey(projectPath);
		auto it = std::find_if(m_Projects.begin(), m_Projects.end(),
			[&projectKey](const Ref<Project>& p) {
				return ProjectPathKey(p->GetProjectPath()) == projectKey;
			});

		if (it != m_Projects.end())
		{
			const std::vector<Ref<Project>> previousProjects = m_Projects;
			const Ref<Project> previousActiveProject = m_ActiveProject;
			const std::vector<std::filesystem::path> previousKnownProjectPaths = m_KnownProjectPaths;
			const std::unordered_map<std::string, std::string> previousLastOpenedTimes = m_ProjectLastOpenedTimes;
			const std::unordered_set<std::string> previousIgnoredProjectPaths = m_IgnoredProjectPaths;

			if (m_ActiveProject && ProjectPathKey(m_ActiveProject->GetProjectPath()) == projectKey)
				m_ActiveProject = nullptr;

			m_Projects.erase(it);

			// Also forget the project in the persisted known list.
			m_KnownProjectPaths.erase(
				std::remove_if(m_KnownProjectPaths.begin(), m_KnownProjectPaths.end(),
					[&projectKey](const std::filesystem::path& known)
					{
						return ProjectPathKey(known) == projectKey;
					}),
				m_KnownProjectPaths.end());
			m_ProjectLastOpenedTimes.erase(projectKey);
			m_IgnoredProjectPaths.insert(projectKey);
			if (!SaveHubSettings())
			{
				m_Projects = previousProjects;
				m_ActiveProject = previousActiveProject;
				m_KnownProjectPaths = previousKnownProjectPaths;
				m_ProjectLastOpenedTimes = previousLastOpenedTimes;
				m_IgnoredProjectPaths = previousIgnoredProjectPaths;
				return false;
			}
			return true;
		}
		return false;
	}

	void ProjectManager::ApplyStoredLastOpenedTime(const Ref<Project>& project,
		std::unordered_map<std::string, std::string>& lastOpenedTimes) const
	{
		if (!project)
			return;

		const std::string key = ProjectPathKey(project->GetProjectPath());
		auto stored = lastOpenedTimes.find(key);
		if (stored != lastOpenedTimes.end())
		{
			project->m_Config.LastOperationTime = stored->second;
		}
	}

	bool ProjectManager::RecordProjectOpened(const Ref<Project>& project)
	{
		if (!project)
			return false;

		const std::string key = ProjectPathKey(project->GetProjectPath());
		const std::string previousProjectTimestamp = project->m_Config.LastOperationTime;
		const auto previousStoredTimestamp = m_ProjectLastOpenedTimes.find(key);
		const bool hadStoredTimestamp = previousStoredTimestamp != m_ProjectLastOpenedTimes.end();
		const std::string storedTimestamp = hadStoredTimestamp ? previousStoredTimestamp->second : std::string{};
		project->Touch();
		m_ProjectLastOpenedTimes[key] = project->GetLastOperationTime();
		if (SaveHubSettings())
			return true;

		project->m_Config.LastOperationTime = previousProjectTimestamp;
		if (hadStoredTimestamp)
			m_ProjectLastOpenedTimes[key] = storedTimestamp;
		else
			m_ProjectLastOpenedTimes.erase(key);
		return false;
	}

	std::optional<std::filesystem::path> ProjectManager::ResolveEditorExecutable(
		const std::vector<EditorInstallation>& installations, std::string_view editorVersion)
	{
		if (editorVersion.empty())
			return std::nullopt;
		const auto found = std::find_if(installations.begin(), installations.end(),
			[editorVersion](const EditorInstallation& installation)
			{
				return installation.Version == editorVersion;
			});
		return found == installations.end()
			? std::nullopt
			: std::optional<std::filesystem::path>(found->ExecutablePath);
	}

	void ProjectManager::OpenProjectInEditor(Ref<Project> project)
	{
		if (!project)
			return;
		const auto launchStart = std::chrono::steady_clock::now();

		if (!ScanEditorInstallations())
			return;
		TC_Core_Info("Looking for Editor version {0} in: {1}",
			project->GetEditorVersion(), PathToUTF8(m_EditorDirectory));
		const auto resolvedEditor = ResolveEditorExecutable(
			m_EditorInstallations, project->GetEditorVersion());
		if (!resolvedEditor)
		{
			TC_Core_Error("The requested Editor version is not installed: {0}",
				project->GetEditorVersion());
			return;
		}
		const std::filesystem::path& editorPath = *resolvedEditor;
		TC_Core_Info("Using Editor executable: {0}", PathToUTF8(editorPath));

#ifdef TC_PLATFORM_WINDOWS
		const std::wstring applicationPath = ExtendedLengthPath(editorPath);
		const std::wstring projectPath = ExtendedLengthPath(project->GetProjectPath());
		std::wstring command = QuoteWindowsArgument(applicationPath) + L" " + QuoteWindowsArgument(projectPath);
		STARTUPINFOW si{};
		si.cb = sizeof(si);
		PROCESS_INFORMATION pi = {};
		const std::wstring workingDirectory = ExtendedLengthPath(editorPath.parent_path());

		if (CreateProcessW(applicationPath.c_str(), command.data(), nullptr, nullptr,
			FALSE, 0, nullptr, workingDirectory.c_str(), &si, &pi))
		{
			const double launchMs = std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - launchStart).count();
			TC_Core_Info("[Hub] Editor process launched in {0:.2f} ms", launchMs);
			CloseHandle(pi.hProcess);
			CloseHandle(pi.hThread);
			if (!RecordProjectOpened(project))
				TC_Core_Warn("Editor launched, but the project's Hub recency metadata could not be saved");
		}
		else
		{
			TC_Core_Error("Failed to open editor. Error code: {0}", GetLastError());
		}
#elif defined(TC_PLATFORM_LINUX)
        std::string error;
        if (Linux::StartProcess({PathToUTF8(editorPath), PathToUTF8(project->GetProjectPath())}, editorPath.parent_path(), error))
            (void)RecordProjectOpened(project);
        else TC_Core_Error("Failed to open editor: {0}", error);
#endif
	}

	bool ProjectManager::IsProjectFile(const std::filesystem::path& path) const
	{
		return path.extension() == ".tcproj" && path.filename() == "Project.tcproj";
	}


	std::optional<std::filesystem::path> ProjectManager::GetHubSettingsPath() const
	{
		if (m_HubSettingsPathOverride)
			return m_HubSettingsPathOverride;
		const std::optional<std::filesystem::path> settingsRoot =
			ApplicationPaths::GetProductDataRoot(ApplicationProduct::Hub);
		if (!settingsRoot)
			return std::nullopt;
		return *settingsRoot / "hub.json";
	}

	void ProjectManager::ApplyHubDirectoryDefaults(const std::filesystem::path& executableDirectory)
	{
		if (!executableDirectory.is_absolute())
			throw std::invalid_argument("Hub executable directory must be absolute");
		// Apply only at Hub startup. Editor saves of recent projects preserve the
		// owning Hub location and its explicit directory choices.
		if (m_HubDirectoryOwner.empty() ||
			ProjectPathKey(m_HubDirectoryOwner) != ProjectPathKey(executableDirectory))
		{
			m_ProjectDirectory.clear();
			m_EditorDirectory.clear();
			m_EditorInstallations.clear();
		}
		m_HubDirectoryOwner = executableDirectory.lexically_normal();
		if (m_ProjectListOwner.empty() ||
			ProjectPathKey(m_ProjectListOwner) != ProjectPathKey(executableDirectory))
		{
			m_KnownProjectPaths.clear();
			m_IgnoredProjectPaths.clear();
			m_ProjectLastOpenedTimes.clear();
			m_Projects.clear();
		}
		m_ProjectListOwner = m_HubDirectoryOwner;
		if (m_ProjectDirectory.empty())
			m_ProjectDirectory = m_HubDirectoryOwner / "Projects";
		if (m_EditorDirectory.empty())
			m_EditorDirectory = m_HubDirectoryOwner / "Editors";
	}

	void ProjectManager::LoadHubSettings()
	{
		m_HubDirectoryOwner.clear();
		m_ProjectListOwner.clear();
		m_ProjectDirectory.clear();
		m_EditorDirectory.clear();
		m_EditorInstallations.clear();
		m_KnownProjectPaths.clear();
		m_ProjectLastOpenedTimes.clear();
		m_IgnoredProjectPaths.clear();
		m_HubSettingsWriteBlocked = false;

		const std::optional<std::filesystem::path> settingsPathResult = GetHubSettingsPath();
		if (!settingsPathResult)
			return;
		const std::filesystem::path& settingsPath = *settingsPathResult;

		std::error_code settingsError;
		const bool settingsExist = std::filesystem::exists(settingsPath, settingsError);
		if (settingsError)
		{
			m_HubSettingsWriteBlocked = true;
			TC_Core_Error("Could not inspect Hub settings '{0}': {1}",
				PathToUTF8(settingsPath), settingsError.message());
			return;
		}

		if (settingsExist)
		{
			try
			{
				std::error_code sizeError;
				const std::uintmax_t settingsSize = std::filesystem::file_size(settingsPath, sizeError);
				if (sizeError)
					throw std::runtime_error("could not inspect the file size: " + sizeError.message());
				if (settingsSize > 16 * 1024 * 1024)
					throw std::runtime_error("the file exceeds the 16 MiB safety limit");

				std::ifstream input(settingsPath, std::ios::binary);
				if (!input)
					throw std::runtime_error("could not open the file");

				const std::string contents{
					std::istreambuf_iterator<char>{ input }, std::istreambuf_iterator<char>{} };
				if (input.bad())
					throw std::runtime_error("failed while reading the file");
				const JsonValue root = JsonParser{ contents }.Parse();
				if (root.Type != JsonValueType::Object)
					throw std::runtime_error("the JSON root must be an object");

				const JsonValue* schemaVersion = root.Find("schemaVersion");
				if (!schemaVersion || schemaVersion->Type != JsonValueType::Number)
					throw std::runtime_error("schemaVersion is missing or invalid");
				if (schemaVersion->Text != std::to_string(s_HubSettingsSchemaVersion))
					throw std::runtime_error("unsupported schemaVersion " + schemaVersion->Text);

				std::filesystem::path projectDirectory;
				std::filesystem::path editorDirectory;
				std::vector<std::filesystem::path> knownProjectPaths;
				std::unordered_set<std::string> ignoredProjectPaths;
				std::unordered_map<std::string, std::string> projectLastOpenedTimes;

				auto readOptionalPath = [&root](const char* name) -> std::filesystem::path
				{
					const JsonValue* value = root.Find(name);
					if (!value)
						return {};
					if (value->Type != JsonValueType::String)
						throw std::runtime_error(std::string(name) + " must be a string");
					return UTF8ToPath(value->Text);
				};
				projectDirectory = readOptionalPath("projectDirectory");
				editorDirectory = readOptionalPath("editorDirectory");
				const auto directoryOwner = readOptionalPath("directoryOwner");
				const auto projectListOwner = readOptionalPath("projectListOwner");

				const JsonValue* knownProjects = root.Find("knownProjects");
				if (knownProjects)
				{
					if (knownProjects->Type != JsonValueType::Array)
						throw std::runtime_error("knownProjects must be an array");
					for (const JsonValue& project : knownProjects->Array)
					{
						if (project.Type != JsonValueType::String)
							throw std::runtime_error("knownProjects entries must be strings");
						knownProjectPaths.emplace_back(UTF8ToPath(project.Text));
					}
				}

				const JsonValue* ignoredProjects = root.Find("ignoredProjects");
				if (ignoredProjects)
				{
					if (ignoredProjects->Type != JsonValueType::Array)
						throw std::runtime_error("ignoredProjects must be an array");
					for (const JsonValue& project : ignoredProjects->Array)
					{
						if (project.Type != JsonValueType::String)
							throw std::runtime_error("ignoredProjects entries must be strings");
						const std::string& path = project.Text;
						if (!path.empty())
							ignoredProjectPaths.insert(ProjectPathKey(UTF8ToPath(path)));
					}
				}

				const JsonValue* lastOpened = root.Find("projectLastOpened");
				if (lastOpened)
				{
					if (lastOpened->Type != JsonValueType::Array)
						throw std::runtime_error("projectLastOpened must be an array");
					for (const JsonValue& entry : lastOpened->Array)
					{
						if (entry.Type != JsonValueType::Object)
							throw std::runtime_error("projectLastOpened entries must be objects");
						const JsonValue* projectPath = entry.Find("projectPath");
						const JsonValue* timestamp = entry.Find("lastOpened");
						if (!projectPath || projectPath->Type != JsonValueType::String ||
							!timestamp || timestamp->Type != JsonValueType::String)
						{
							throw std::runtime_error(
								"projectLastOpened entries require string projectPath and lastOpened fields");
						}
						const std::string& encodedPath = projectPath->Text;
						const std::string& encodedTimestamp = timestamp->Text;
						if (!encodedPath.empty() && !encodedTimestamp.empty())
						{
							projectLastOpenedTimes[ProjectPathKey(UTF8ToPath(encodedPath))] =
								encodedTimestamp;
						}
					}
				}

				m_ProjectDirectory = std::move(projectDirectory);
				m_HubDirectoryOwner = directoryOwner;
				m_ProjectListOwner = projectListOwner;
				m_EditorDirectory = std::move(editorDirectory);
				m_KnownProjectPaths = std::move(knownProjectPaths);
				m_IgnoredProjectPaths = std::move(ignoredProjectPaths);
				m_ProjectLastOpenedTimes = std::move(projectLastOpenedTimes);
			}
			catch (const std::exception& error)
			{
				// Never silently replace a malformed or unreadable settings file. The
				// user can repair/delete it, while this process continues with defaults.
				m_HubSettingsWriteBlocked = true;
				TC_Core_Error("Failed to load Hub settings '{0}': {1}. Writes are disabled to preserve the file",
					PathToUTF8(settingsPath), error.what());
			}
			return;
		}
	}

	bool ProjectManager::SaveHubSettings()
	{
		try
		{
			if (m_HubSettingsWriteBlocked)
				throw std::runtime_error(
					"writes are disabled because the existing hub.json could not be loaded");

			const std::optional<std::filesystem::path> settingsPathResult = GetHubSettingsPath();
			if (!settingsPathResult)
				return false;
			const std::filesystem::path& settingsPath = *settingsPathResult;

			std::error_code directoryError;
			std::filesystem::create_directories(settingsPath.parent_path(), directoryError);
			if (directoryError)
				throw std::runtime_error("Could not create Hub settings directory '"
					+ PathToUTF8(settingsPath.parent_path()) + "': " + directoryError.message());
			directoryError.clear();
			if (!std::filesystem::is_directory(settingsPath.parent_path(), directoryError) || directoryError)
				throw std::runtime_error("Hub settings parent path is not an accessible directory: "
					+ PathToUTF8(settingsPath.parent_path()));

			std::vector<std::string> ignoredProjects(
				m_IgnoredProjectPaths.begin(), m_IgnoredProjectPaths.end());
			std::sort(ignoredProjects.begin(), ignoredProjects.end());
			std::vector<std::pair<std::string, std::string>> lastOpened(
				m_ProjectLastOpenedTimes.begin(), m_ProjectLastOpenedTimes.end());
			std::sort(lastOpened.begin(), lastOpened.end(),
				[](const auto& left, const auto& right) { return left.first < right.first; });

			std::string json;
			json += "{\n";
			json += "  \"schemaVersion\": " + std::to_string(s_HubSettingsSchemaVersion) + ",\n";
			json += "  \"directoryOwner\": " + EscapeJsonString(PathToUTF8(m_HubDirectoryOwner)) + ",\n";
			json += "  \"projectListOwner\": " + EscapeJsonString(PathToUTF8(m_ProjectListOwner)) + ",\n";
			json += "  \"projectDirectory\": " + EscapeJsonString(PathToUTF8(m_ProjectDirectory)) + ",\n";
			json += "  \"editorDirectory\": " + EscapeJsonString(PathToUTF8(m_EditorDirectory)) + ",\n";
			json += "  \"knownProjects\": [\n";
			for (size_t index = 0; index < m_KnownProjectPaths.size(); ++index)
			{
				json += "    " + EscapeJsonString(PathToUTF8(m_KnownProjectPaths[index]));
				json += index + 1 < m_KnownProjectPaths.size() ? ",\n" : "\n";
			}
			json += "  ],\n";
			json += "  \"ignoredProjects\": [\n";
			for (size_t index = 0; index < ignoredProjects.size(); ++index)
			{
				json += "    " + EscapeJsonString(ignoredProjects[index]);
				json += index + 1 < ignoredProjects.size() ? ",\n" : "\n";
			}
			json += "  ],\n";
			json += "  \"projectLastOpened\": [\n";
			for (size_t index = 0; index < lastOpened.size(); ++index)
			{
				json += "    { \"projectPath\": " + EscapeJsonString(lastOpened[index].first)
					+ ", \"lastOpened\": " + EscapeJsonString(lastOpened[index].second) + " }";
				json += index + 1 < lastOpened.size() ? ",\n" : "\n";
			}
			json += "  ]\n";
			json += "}\n";

			std::string writeError;
			if (!FileSystem::WriteFileAtomically(settingsPath, json, writeError))
				throw std::runtime_error("Could not atomically replace Hub settings: " + writeError);
			return true;
		}
		catch (const std::exception& e)
		{
			TC_Core_Error("Failed to save Hub settings: {0}", e.what());
			return false;
		}
	}

}
