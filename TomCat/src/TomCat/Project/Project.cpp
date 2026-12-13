#include "tcpch.h"
#include "Project.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"
#include "TomCat/Runtime/RuntimeCompatibility.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string_view>
#include <system_error>
#include <unordered_set>

#include <yaml-cpp/yaml.h>

namespace TomCat {

	namespace {

		template<typename T>
		T ReadOptional(const YAML::Node& node, const char* key, const T& fallback)
		{
			const YAML::Node value = node[key];
			return value ? value.as<T>() : fallback;
		}

		bool IsSafeRelativePath(const std::filesystem::path& path, bool allowEmpty = false)
		{
			if (path.empty())
				return allowEmpty;
			if (path.is_absolute() || path.has_root_name() || path.has_root_directory())
				return false;
			const std::filesystem::path normalized = path.lexically_normal();
			for (const auto& part : normalized)
			{
				if (part == "..")
					return false;
			}
			return normalized != ".";
		}

		bool UsesReservedProjectRoot(const std::filesystem::path& path)
		{
			const std::filesystem::path normalized = path.lexically_normal();
			if (normalized.empty())
				return false;
			std::string first = PathToUTF8(*normalized.begin());
			std::transform(first.begin(), first.end(), first.begin(),
				[](unsigned char value) { return static_cast<char>(std::tolower(value)); });
			return first == "library" || first == "cache" || first == "usersettings" ||
				first == "projectsettings" ||
				first == ".git" || first == ".svn" || first == ".hg" ||
				first == ".bzr" || first == ".jj";
		}

		std::filesystem::path AbsoluteNormalized(const std::filesystem::path& path)
		{
			std::error_code error;
			std::filesystem::path result = std::filesystem::weakly_canonical(path, error);
			if (!error)
				return result;
			error.clear();
			result = std::filesystem::absolute(path, error);
			return error ? path.lexically_normal() : result.lexically_normal();
		}

		bool IsPathWithinOrEqual(const std::filesystem::path& root, const std::filesystem::path& candidate)
		{
			std::error_code error;
			const std::filesystem::path relative = std::filesystem::relative(
				AbsoluteNormalized(candidate), AbsoluteNormalized(root), error);
			if (error || relative.is_absolute())
				return false;
			for (const auto& part : relative)
			{
				if (part == "..")
					return false;
			}
			return true;
		}

		std::filesystem::path ResolveBrowserPath(const std::string& storedPath,
			const std::filesystem::path& assetRoot)
		{
			if (storedPath.empty())
				return {};

			const std::filesystem::path value = UTF8ToPath(storedPath);
			if (value.lexically_normal() == ".")
				return AbsoluteNormalized(assetRoot);
			if (!IsSafeRelativePath(value))
				return {};
			const std::filesystem::path assetCandidate = AbsoluteNormalized(assetRoot / value);
			return IsPathWithinOrEqual(assetRoot, assetCandidate) ? assetCandidate : std::filesystem::path{};
		}

		std::string StoreAssetRelativePath(const std::filesystem::path& absolutePath,
			const std::filesystem::path& assetRoot)
		{
			if (absolutePath.empty() || !IsPathWithinOrEqual(assetRoot, absolutePath))
				return {};

			std::error_code error;
			const std::filesystem::path relative = std::filesystem::relative(
				AbsoluteNormalized(absolutePath), AbsoluteNormalized(assetRoot), error);
			if (error || relative.empty() || relative.is_absolute())
				return {};
			for (const auto& part : relative)
			{
				if (part == "..")
					return {};
			}
			return PathToUTF8(relative.lexically_normal());
		}

		std::string NormalizeBrowserStatePath(const std::string& storedPath,
			const std::filesystem::path& assetRoot)
		{
			std::string normalized = storedPath;
			std::replace(normalized.begin(), normalized.end(), '\\', '/');
			for (const std::string_view root : { std::string_view("@assets"), std::string_view("@packages") })
			{
				if (normalized == root)
					return std::string(root);
				const std::string prefix = std::string(root) + "/";
				if (normalized.rfind(prefix, 0) != 0)
					continue;

				const std::filesystem::path relative = UTF8ToPath(normalized.substr(prefix.size()));
				if (!IsSafeRelativePath(relative))
					return {};
				std::string relativeText = PathToUTF8(relative.lexically_normal());
				std::replace(relativeText.begin(), relativeText.end(), '\\', '/');
				return prefix + relativeText;
			}

			// Schema v1 originally stored Assets-relative paths without a root token.
			const std::filesystem::path resolved = ResolveBrowserPath(storedPath, assetRoot);
			return StoreAssetRelativePath(resolved, assetRoot);
		}

		bool BuildAssetSystemIgnoreRulesUpdate(
			const std::filesystem::path& projectDirectory, std::string& contents,
			bool& changed, std::string& errorMessage)
		{
			const std::filesystem::path ignorePath = projectDirectory / ".gitignore";
			contents.clear();
			changed = false;
			errorMessage.clear();
			std::error_code error;
			const std::filesystem::file_status status =
				std::filesystem::symlink_status(ignorePath, error);
			if (error && error != std::errc::no_such_file_or_directory)
			{
				errorMessage = "Could not inspect .gitignore: " + error.message();
				return false;
			}
			if (!error && std::filesystem::exists(status))
			{
				if (!std::filesystem::is_regular_file(status) || std::filesystem::is_symlink(status))
				{
					errorMessage = ".gitignore is not a regular, non-symlink file";
					return false;
				}
				std::ifstream input(ignorePath, std::ios::binary);
				if (!input)
				{
					errorMessage = "Could not open .gitignore";
					return false;
				}
				std::ostringstream buffer;
				buffer << input.rdbuf();
				if (input.bad())
				{
					errorMessage = "Failed while reading .gitignore";
					return false;
				}
				contents = buffer.str();
			}

			constexpr std::array<std::string_view, 3> required = {
				"/Library/", "/Cache/", "/UserSettings/"
			};
			std::array<bool, required.size()> present{};
			std::istringstream lines(contents);
			std::string line;
			while (std::getline(lines, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				for (size_t index = 0; index < required.size(); ++index)
				{
					const std::string_view rule = required[index];
					const std::string_view withoutLeadingSlash = rule.substr(1);
					if (line == rule || line == withoutLeadingSlash)
						present[index] = true;
				}
			}

			for (size_t index = 0; index < required.size(); ++index)
			{
				if (present[index])
					continue;
				if (!contents.empty() && contents.back() != '\n')
					contents.push_back('\n');
				contents.append(required[index]);
				contents.push_back('\n');
				changed = true;
			}
			return true;
		}

		bool EnsureAssetSystemIgnoreRules(const std::filesystem::path& projectDirectory)
		{
			std::string contents;
			std::string preparationError;
			bool changed = false;
			if (!BuildAssetSystemIgnoreRulesUpdate(
				projectDirectory, contents, changed, preparationError))
			{
				TC_Core_Warn("Could not prepare project ignore file '{0}': {1}",
					PathToUTF8(projectDirectory / ".gitignore"), preparationError);
				return false;
			}
			if (!changed)
				return true;

			const std::filesystem::path ignorePath = projectDirectory / ".gitignore";
			std::string writeError;
			if (!FileSystem::WriteFileAtomically(ignorePath, contents, writeError))
			{
				TC_Core_Warn("Could not update project ignore file '{0}': {1}",
					PathToUTF8(ignorePath), writeError);
				return false;
			}
			return true;
		}

		bool NormalizeAndValidateConfig(ProjectConfig& config, std::string& errorMessage)
		{
			if (config.Name.empty())
			{
				errorMessage = "Project.Name cannot be empty";
				return false;
			}
			if (config.Template != "2D" && config.Template != "3D")
			{
				errorMessage = "Project.Template must be either '2D' or '3D'";
				return false;
			}
			if (!IsSafeRelativePath(config.AssetDirectory))
			{
				errorMessage = "Project.AssetDirectory must be a non-empty relative path inside the project";
				return false;
			}
			config.AssetDirectory = config.AssetDirectory.lexically_normal();
			if (UsesReservedProjectRoot(config.AssetDirectory))
			{
				errorMessage = "Project.AssetDirectory cannot overlap Library, Cache, UserSettings, ProjectSettings, or version-control metadata";
				return false;
			}

			return true;
		}

		void NormalizeEditorState(EditorProjectState& state,
			const std::filesystem::path& assetRoot)
		{
			state.ContentBrowserCurrentDirectory = NormalizeBrowserStatePath(
				state.ContentBrowserCurrentDirectory, assetRoot);
			if (state.ContentBrowserCurrentDirectory.empty())
				state.ContentBrowserCurrentDirectory = ".";

			std::vector<std::string> validExpandedNodes;
			validExpandedNodes.reserve(state.ContentBrowserExpandedNodes.size());
			for (const std::string& node : state.ContentBrowserExpandedNodes)
			{
				const std::string normalized = NormalizeBrowserStatePath(node, assetRoot);
				if (!normalized.empty())
					validExpandedNodes.push_back(normalized);
			}
			std::sort(validExpandedNodes.begin(), validExpandedNodes.end());
			validExpandedNodes.erase(std::unique(validExpandedNodes.begin(), validExpandedNodes.end()),
				validExpandedNodes.end());
			state.ContentBrowserExpandedNodes = std::move(validExpandedNodes);
		}

		bool NormalizeExternalScriptEditor(std::filesystem::path& editor,
			std::string& errorMessage)
		{
			if (editor.empty())
				return true;
			if (!editor.is_absolute() || !editor.has_filename())
			{
				errorMessage = "externalScriptEditor must be an absolute executable path";
				return false;
			}

			std::string extension = PathToUTF8(editor.extension());
			std::transform(extension.begin(), extension.end(), extension.begin(),
				[](unsigned char value) { return static_cast<char>(std::tolower(value)); });
			if (extension != ".exe")
			{
				errorMessage = "externalScriptEditor must name a Windows .exe file";
				return false;
			}
			// Preserve the path representation selected by the user. Resolving an
			// existing parent with weakly_canonical can expand a Windows 8.3 path
			// (for example RUNNER~1) even when the executable itself does not exist,
			// which makes a saved setting change after a round trip.
			editor = editor.lexically_normal();
			return true;
		}

		std::string EscapeJsonString(std::string_view value)
		{
			std::ostringstream escaped;
			escaped << std::hex << std::uppercase;
			for (const unsigned char character : value)
			{
				switch (character)
				{
					case '"': escaped << "\\\""; break;
					case '\\': escaped << "\\\\"; break;
					case '\b': escaped << "\\b"; break;
					case '\f': escaped << "\\f"; break;
					case '\n': escaped << "\\n"; break;
					case '\r': escaped << "\\r"; break;
					case '\t': escaped << "\\t"; break;
					default:
						if (character < 0x20)
						{
							escaped << "\\u00" << std::setw(2) << std::setfill('0')
								<< static_cast<unsigned int>(character);
						}
						else
							escaped << static_cast<char>(character);
						break;
				}
			}
			return escaped.str();
		}

		class JsonSyntaxValidator
		{
		public:
			explicit JsonSyntaxValidator(std::string_view input)
				: m_Input(input)
			{
			}

			bool Validate()
			{
				SkipWhitespace();
				if (!ParseValue(0))
					return false;
				SkipWhitespace();
				return m_Position == m_Input.size();
			}

		private:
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

			bool ParseValue(uint32_t depth)
			{
				if (depth > 128U || m_Position >= m_Input.size())
					return false;
				switch (m_Input[m_Position])
				{
					case '{': return ParseObject(depth + 1U);
					case '[': return ParseArray(depth + 1U);
					case '"': return ParseString();
					case 't': return ParseLiteral("true");
					case 'f': return ParseLiteral("false");
					case 'n': return ParseLiteral("null");
					default: return ParseNumber();
				}
			}

			bool ParseObject(uint32_t depth)
			{
				if (!Consume('{'))
					return false;
				SkipWhitespace();
				if (Consume('}'))
					return true;
				while (true)
				{
					if (!ParseString())
						return false;
					SkipWhitespace();
					if (!Consume(':'))
						return false;
					SkipWhitespace();
					if (!ParseValue(depth))
						return false;
					SkipWhitespace();
					if (Consume('}'))
						return true;
					if (!Consume(','))
						return false;
					SkipWhitespace();
				}
			}

			bool ParseArray(uint32_t depth)
			{
				if (!Consume('['))
					return false;
				SkipWhitespace();
				if (Consume(']'))
					return true;
				while (true)
				{
					if (!ParseValue(depth))
						return false;
					SkipWhitespace();
					if (Consume(']'))
						return true;
					if (!Consume(','))
						return false;
					SkipWhitespace();
				}
			}

			bool ParseString()
			{
				if (!Consume('"'))
					return false;
				while (m_Position < m_Input.size())
				{
					const unsigned char character = static_cast<unsigned char>(m_Input[m_Position++]);
					if (character == '"')
						return true;
					if (character < 0x20)
						return false;
					if (character != '\\')
						continue;
					if (m_Position >= m_Input.size())
						return false;
					const char escape = m_Input[m_Position++];
					if (escape == '"' || escape == '\\' || escape == '/' || escape == 'b' ||
						escape == 'f' || escape == 'n' || escape == 'r' || escape == 't')
						continue;
					if (escape != 'u' || m_Position + 4 > m_Input.size())
						return false;
					for (size_t index = 0; index < 4; ++index)
					{
						const char digit = m_Input[m_Position++];
						if (!((digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f') ||
							(digit >= 'A' && digit <= 'F')))
							return false;
					}
				}
				return false;
			}

			bool ParseLiteral(std::string_view literal)
			{
				if (m_Input.substr(m_Position, literal.size()) != literal)
					return false;
				m_Position += literal.size();
				return true;
			}

			bool ParseNumber()
			{
				const size_t start = m_Position;
				Consume('-');
				if (m_Position >= m_Input.size())
					return false;
				if (m_Input[m_Position] == '0')
					++m_Position;
				else
				{
					if (m_Input[m_Position] < '1' || m_Input[m_Position] > '9')
						return false;
					while (m_Position < m_Input.size() && m_Input[m_Position] >= '0' &&
						m_Input[m_Position] <= '9')
						++m_Position;
				}
				if (m_Position < m_Input.size() && m_Input[m_Position] == '.')
				{
					++m_Position;
					const size_t fractionStart = m_Position;
					while (m_Position < m_Input.size() && m_Input[m_Position] >= '0' &&
						m_Input[m_Position] <= '9')
						++m_Position;
					if (m_Position == fractionStart)
						return false;
				}
				if (m_Position < m_Input.size() &&
					(m_Input[m_Position] == 'e' || m_Input[m_Position] == 'E'))
				{
					++m_Position;
					if (m_Position < m_Input.size() &&
						(m_Input[m_Position] == '+' || m_Input[m_Position] == '-'))
						++m_Position;
					const size_t exponentStart = m_Position;
					while (m_Position < m_Input.size() && m_Input[m_Position] >= '0' &&
						m_Input[m_Position] <= '9')
						++m_Position;
					if (m_Position == exponentStart)
						return false;
				}
				return m_Position > start;
			}

			std::string_view m_Input;
			size_t m_Position = 0;
		};

		std::string ReadWholeFile(const std::filesystem::path& path)
		{
			std::ifstream input(path, std::ios::binary);
			if (!input)
				return {};
			std::ostringstream stream;
			stream << input.rdbuf();
			return input.bad() ? std::string{} : stream.str();
		}

		template<size_t FieldCount, size_t OptionalCount>
		void RequireMapFields(const YAML::Node& node, const std::string& context,
			const std::array<const char*, FieldCount>& fields,
			const std::array<const char*, OptionalCount>& optionalFields)
		{
			if (!node || !node.IsMap())
				throw std::runtime_error(context + " must be a map");

			std::unordered_set<std::string> seenFields;
			for (const auto& entry : node)
			{
				if (!entry.first.IsScalar())
					throw std::runtime_error(context + " contains a non-scalar field name");
				const std::string field = entry.first.as<std::string>();
				if (!seenFields.emplace(field).second)
					throw std::runtime_error(context + " contains duplicate field '" + field + "'");

				bool known = false;
				for (const char* expected : fields)
				{
					if (field == expected)
					{
						known = true;
						break;
					}
				}
				if (!known)
				{
					for (const char* expected : optionalFields)
					{
						if (field == expected)
						{
							known = true;
							break;
						}
					}
				}
				if (!known)
					throw std::runtime_error(context + " contains unknown field '" + field + "'");
			}

			for (const char* field : fields)
			{
				if (!node[field])
					throw std::runtime_error(context + " is missing required field '" + field + "'");
			}
		}

		template<size_t FieldCount>
		void RequireExactMapFields(const YAML::Node& node, const std::string& context,
			const std::array<const char*, FieldCount>& fields)
		{
			RequireMapFields(node, context, fields, std::array<const char*, 0>{});
		}

		YAML::Node RequireSupportedProjectDocument(const YAML::Node& root,
			uint32_t& schemaVersion)
		{
			constexpr std::array<const char*, 2> rootFields = { "SchemaVersion", "Project" };
			RequireExactMapFields(root, "Project document", rootFields);

			const YAML::Node schemaNode = root["SchemaVersion"];
			schemaVersion = schemaNode.as<uint32_t>();
			// The accepted window is the one the version header declares, so the
			// reported range and the enforced range cannot drift apart. Both ends
			// are the current schema: no older project document has a reader.
			if (schemaVersion < Project::OldestSupportedSchemaVersion
				|| schemaVersion > Project::CurrentSchemaVersion)
				throw std::runtime_error("Unsupported project SchemaVersion " +
					std::to_string(schemaVersion) + "; expected between " +
					std::to_string(Project::OldestSupportedSchemaVersion) + " and " +
					std::to_string(Project::CurrentSchemaVersion));

			const YAML::Node projectNode = root["Project"];
			constexpr std::array<const char*, 6> currentProjectFields = {
				"Name", "Version", "Description", "EditorVersion", "Template",
				"AssetDirectory"
			};

			RequireExactMapFields(projectNode, "Project", currentProjectFields);
			return projectNode;
		}

		ProjectConfig ReadProjectConfig(const YAML::Node& projectNode,
			uint32_t schemaVersion)
		{
			ProjectConfig config;
			config.Name = projectNode["Name"].as<std::string>();
			config.Version = projectNode["Version"].as<std::string>();
			config.Description = projectNode["Description"].as<std::string>();
			config.EditorVersion = projectNode["EditorVersion"].as<std::string>();
			config.Template = projectNode["Template"].as<std::string>();
			config.AssetDirectory = UTF8ToPath(projectNode["AssetDirectory"].as<std::string>());
			config.StartScene.clear();
			config.StartSceneHandle = AssetHandle(0);

			std::string validationError;
			if (!NormalizeAndValidateConfig(config, validationError))
				throw std::runtime_error(validationError);
			return config;
		}

		constexpr uint32_t kBuildSettingsSchemaVersion = 1;

		bool NormalizeAndValidateBuildSettings(BuildSettings& settings,
			std::string& errorMessage)
		{
			if (settings.Scenes.size() > RuntimeCompatibility::MaximumBuildSceneCount)
			{
				errorMessage = "BuildSettings.Scenes contains too many entries";
				return false;
			}

			std::unordered_set<AssetHandle> sceneHandles;
			AssetHandle firstEnabledScene(0);
			for (std::size_t index = 0; index < settings.Scenes.size(); ++index)
			{
				BuildSceneSettings& scene = settings.Scenes[index];
				if (static_cast<uint64_t>(scene.Handle) == 0)
				{
					errorMessage = "BuildSettings.Scenes[" + std::to_string(index) +
						"].Handle cannot be 0";
					return false;
				}
				if (!sceneHandles.emplace(scene.Handle).second)
				{
					errorMessage = "BuildSettings.Scenes contains duplicate handle " +
						std::to_string(static_cast<uint64_t>(scene.Handle));
					return false;
				}
				if (!scene.PathHint.empty())
				{
					if (!IsSafeRelativePath(scene.PathHint))
					{
						errorMessage = "BuildSettings.Scenes[" + std::to_string(index) +
							"].PathHint must be a relative path inside AssetDirectory";
						return false;
					}
					scene.PathHint = scene.PathHint.lexically_normal();
				}
				if (scene.Enabled && static_cast<uint64_t>(firstEnabledScene) == 0)
					firstEnabledScene = scene.Handle;
			}

			// Keep the schema-v1 field as a compatibility mirror. Author order is
			// authoritative, including when loading an older independent entry.
			settings.EntrySceneHandle = firstEnabledScene;
			return true;
		}

		enum class BuildSettingsLoadResult
		{
			Missing,
			Loaded,
			Failed
		};

		BuildSettingsLoadResult LoadBuildSettingsFile(
			const std::filesystem::path& path, BuildSettings& settings,
			std::string& errorMessage)
		{
			std::error_code filesystemError;
			const bool exists = std::filesystem::exists(path, filesystemError);
			if (filesystemError)
			{
				errorMessage = "Could not inspect build settings: " + filesystemError.message();
				return BuildSettingsLoadResult::Failed;
			}
			if (!exists)
			{
				settings = BuildSettings{};
				return BuildSettingsLoadResult::Missing;
			}
			if (!std::filesystem::is_regular_file(path, filesystemError) || filesystemError)
			{
				errorMessage = "Build settings path is not a regular file";
				return BuildSettingsLoadResult::Failed;
			}

			try
			{
				std::ifstream input(path, std::ios::binary);
				if (!input)
					throw std::runtime_error("Could not open build settings");
				std::ostringstream contents;
				contents << input.rdbuf();
				if (input.bad())
					throw std::runtime_error("Failed while reading build settings");
				const std::string document = contents.str();
				if (!JsonSyntaxValidator(document).Validate())
					throw std::runtime_error("Build settings file is not valid JSON");

				const YAML::Node root = YAML::Load(document);
				RequireExactMapFields(root, "Build settings document",
					std::array<const char*, 3>{ "schemaVersion", "entrySceneHandle", "scenes" });
				const uint32_t schemaVersion = root["schemaVersion"].as<uint32_t>();
				if (schemaVersion != kBuildSettingsSchemaVersion)
					throw std::runtime_error("Unsupported build settings schemaVersion " +
						std::to_string(schemaVersion) + "; expected " +
						std::to_string(kBuildSettingsSchemaVersion));

				const YAML::Node scenes = root["scenes"];
				if (!scenes.IsSequence())
					throw std::runtime_error("BuildSettings.Scenes must be a sequence");
				if (scenes.size() > RuntimeCompatibility::MaximumBuildSceneCount)
					throw std::runtime_error("BuildSettings.Scenes contains too many entries");

				BuildSettings loaded;
				loaded.EntrySceneHandle = AssetHandle(root["entrySceneHandle"].as<uint64_t>());
				loaded.Scenes.reserve(scenes.size());
				for (std::size_t index = 0; index < scenes.size(); ++index)
				{
					const YAML::Node scene = scenes[index];
					RequireExactMapFields(scene,
						"BuildSettings.Scenes[" + std::to_string(index) + "]",
						std::array<const char*, 3>{ "handle", "enabled", "pathHint" });
					BuildSceneSettings entry;
					entry.Handle = AssetHandle(scene["handle"].as<uint64_t>());
					entry.Enabled = scene["enabled"].as<bool>();
					entry.PathHint = UTF8ToPath(scene["pathHint"].as<std::string>());
					loaded.Scenes.push_back(std::move(entry));
				}
				if (!NormalizeAndValidateBuildSettings(loaded, errorMessage))
					return BuildSettingsLoadResult::Failed;
				settings = std::move(loaded);
				return BuildSettingsLoadResult::Loaded;
			}
			catch (const std::exception& exception)
			{
				errorMessage = exception.what();
				return BuildSettingsLoadResult::Failed;
			}
		}

		constexpr uint32_t kPlayerSettingsSchemaVersion = 1;

		enum class PlayerSettingsLoadResult
		{
			Missing,
			Loaded,
			Failed
		};

		PlayerSettingsLoadResult LoadPlayerSettingsFile(
			const std::filesystem::path& path, PlayerSettings& settings,
			std::string& errorMessage)
		{
			std::error_code filesystemError;
			const bool exists = std::filesystem::exists(path, filesystemError);
			if (filesystemError)
			{
				errorMessage = "Could not inspect Player settings: " + filesystemError.message();
				return PlayerSettingsLoadResult::Failed;
			}
			if (!exists)
				return PlayerSettingsLoadResult::Missing;
			if (!std::filesystem::is_regular_file(path, filesystemError) || filesystemError)
			{
				errorMessage = "Player settings path is not a regular file";
				return PlayerSettingsLoadResult::Failed;
			}

			try
			{
				const std::string document = ReadWholeFile(path);
				if (document.empty() || !JsonSyntaxValidator(document).Validate())
					throw std::runtime_error("Player settings file is not valid JSON");
				const YAML::Node root = YAML::Load(document);
				if (root["useCustomStartupVideo"])
					RequireExactMapFields(root, "Player settings document", std::array<const char*, 8>{
						"schemaVersion", "productName", "companyName", "version", "icon",
						"display", "directories", "useCustomStartupVideo" });
				else RequireExactMapFields(root, "Player settings document",
					std::array<const char*, 7>{ "schemaVersion", "productName",
						"companyName", "version", "icon", "display", "directories" });
				const uint32_t schemaVersion = root["schemaVersion"].as<uint32_t>();
				if (schemaVersion != kPlayerSettingsSchemaVersion)
					throw std::runtime_error("Unsupported Player settings schemaVersion "
						+ std::to_string(schemaVersion) + "; expected "
						+ std::to_string(kPlayerSettingsSchemaVersion));

				const YAML::Node display = root["display"];
				if (display["renderQuality"])
					RequireExactMapFields(display, "PlayerSettings.Display", std::array<const char*, 7>{
						"width", "height", "windowMode", "resizable", "vSync", "defaultIsNativeResolution", "renderQuality" });
				else if (display["defaultIsNativeResolution"])
					RequireExactMapFields(display, "PlayerSettings.Display", std::array<const char*, 6>{
						"width", "height", "windowMode", "resizable", "vSync", "defaultIsNativeResolution" });
				else RequireExactMapFields(display, "PlayerSettings.Display",
					std::array<const char*, 5>{ "width", "height", "windowMode",
						"resizable", "vSync" });
				const YAML::Node directories = root["directories"];
				RequireExactMapFields(directories, "PlayerSettings.Directories",
					std::array<const char*, 3>{ "save", "log", "crash" });

				PlayerSettings loaded;
				loaded.ProductName = root["productName"].as<std::string>();
				loaded.CompanyName = root["companyName"].as<std::string>();
				loaded.Version = root["version"].as<std::string>();
				loaded.Icon = AssetHandle(root["icon"].as<uint64_t>());
				loaded.UseCustomStartupVideo = root["useCustomStartupVideo"].as<bool>(false);
				loaded.Width = display["width"].as<uint32_t>();
				loaded.Height = display["height"].as<uint32_t>();
				if (!PlayerWindowModeFromString(
					display["windowMode"].as<std::string>(), loaded.WindowMode))
					throw std::runtime_error("PlayerSettings.Display.WindowMode is invalid");
				loaded.DefaultIsNativeResolution = display["defaultIsNativeResolution"]
                    ? display["defaultIsNativeResolution"].as<bool>() : loaded.WindowMode == PlayerWindowMode::Borderless;
				loaded.Resizable = display["resizable"].as<bool>();
				loaded.VSync = display["vSync"].as<bool>();
				if (display["renderQuality"]) loaded.RenderQuality = display["renderQuality"].as<int>();
				loaded.SaveDirectory = UTF8ToPath(directories["save"].as<std::string>());
				loaded.LogDirectory = UTF8ToPath(directories["log"].as<std::string>());
				loaded.CrashDirectory = UTF8ToPath(directories["crash"].as<std::string>());
				if (!NormalizeAndValidatePlayerSettings(loaded, errorMessage))
					return PlayerSettingsLoadResult::Failed;
				settings = std::move(loaded);
				return PlayerSettingsLoadResult::Loaded;
			}
			catch (const std::exception& exception)
			{
				errorMessage = exception.what();
				return PlayerSettingsLoadResult::Failed;
			}
		}

		// Schema 3 added Physics2D gravity and fixed timestep. Schema 2 files
		// load with the pre-schema-3 defaults for those fields.
		constexpr uint32_t kProjectSettingsSchemaVersion = 3;
		constexpr uint32_t kProjectSettingsOldestSchemaVersion = 2;

		bool ValidateProjectSettings(const ProjectSettings& settings,
			std::string& errorMessage)
		{
			if (settings.TagsAndLayers.Tags.empty()
				|| settings.TagsAndLayers.Tags.front() != "Untagged")
			{
				errorMessage = "TagsAndLayers.Tags must begin with the reserved 'Untagged' tag";
				return false;
			}

			std::unordered_set<std::string> tags;
			for (const std::string& tag : settings.TagsAndLayers.Tags)
			{
				if (tag.empty())
				{
					errorMessage = "TagsAndLayers.Tags cannot contain an empty tag";
					return false;
				}
				if (!tags.emplace(tag).second)
				{
					errorMessage = "TagsAndLayers.Tags contains duplicate tag '" + tag + "'";
					return false;
				}
			}

			if (settings.TagsAndLayers.LayerNames[0] != "Default")
			{
				errorMessage = "TagsAndLayers.LayerNames[0] must be the reserved 'Default' layer";
				return false;
			}
			std::unordered_set<std::string> layerNames;
			for (const std::string& layerName : settings.TagsAndLayers.LayerNames)
			{
				if (layerName.empty())
					continue;
				if (!layerNames.emplace(layerName).second)
				{
					errorMessage = "TagsAndLayers.LayerNames contains duplicate layer '" +
						layerName + "'";
					return false;
				}
			}

			if (!std::isfinite(settings.Physics2D.GravityX)
				|| !std::isfinite(settings.Physics2D.GravityY))
			{
				errorMessage = "Physics2D gravity must be finite numbers";
				return false;
			}
			if (!std::isfinite(settings.Physics2D.FixedTimestep)
				|| settings.Physics2D.FixedTimestep < Physics2DMinimumFixedTimestep
				|| settings.Physics2D.FixedTimestep > Physics2DMaximumFixedTimestep)
			{
				errorMessage = "Physics2D.FixedTimestep must be between "
					+ std::to_string(Physics2DMinimumFixedTimestep) + " and "
					+ std::to_string(Physics2DMaximumFixedTimestep) + " seconds";
				return false;
			}

			for (std::size_t layerA = 0; layerA < Physics2DLayerCount; ++layerA)
			{
				for (std::size_t layerB = layerA; layerB < Physics2DLayerCount; ++layerB)
				{
					const bool aAcceptsB = (settings.Physics2D.CollisionMasks[layerA]
						& (uint16_t(1) << layerB)) != 0;
					const bool bAcceptsA = (settings.Physics2D.CollisionMasks[layerB]
						& (uint16_t(1) << layerA)) != 0;
					if (aAcceptsB != bAcceptsA)
					{
						errorMessage = "Physics2D.CollisionMasks must be symmetric";
						return false;
					}
				}
			}

			if (!std::isfinite(settings.Physics3D.GravityX)
				|| !std::isfinite(settings.Physics3D.GravityY)
				|| !std::isfinite(settings.Physics3D.GravityZ))
			{
				errorMessage = "Physics3D gravity must be finite numbers";
				return false;
			}
			if (!std::isfinite(settings.Physics3D.FixedTimestep)
				|| settings.Physics3D.FixedTimestep < Physics2DMinimumFixedTimestep
				|| settings.Physics3D.FixedTimestep > Physics2DMaximumFixedTimestep)
			{
				errorMessage = "Physics3D.FixedTimestep must be between "
					+ std::to_string(Physics2DMinimumFixedTimestep) + " and "
					+ std::to_string(Physics2DMaximumFixedTimestep) + " seconds";
				return false;
			}
			if (settings.Physics3D.CollisionSteps < 1 || settings.Physics3D.CollisionSteps > 8)
			{
				errorMessage = "Physics3D.CollisionSteps must be between 1 and 8";
				return false;
			}
			if (settings.Physics3D.WorkerThreads < 0
				|| settings.Physics3D.WorkerThreads > Physics3DMaximumWorkerThreads)
			{
				errorMessage = "Physics3D.WorkerThreads must be between 0 and "
					+ std::to_string(Physics3DMaximumWorkerThreads)
					+ " (0 selects the automatic worker count)";
				return false;
			}
			if (settings.Physics3D.MaxBodies > Physics3DMaximumBodies)
			{
				errorMessage = "Physics3D.MaxBodies must not exceed "
					+ std::to_string(Physics3DMaximumBodies);
				return false;
			}
			if (settings.Physics3D.MaxBodyPairs > Physics3DMaximumBodyPairs)
			{
				errorMessage = "Physics3D.MaxBodyPairs must not exceed "
					+ std::to_string(Physics3DMaximumBodyPairs);
				return false;
			}
			if (settings.Physics3D.MaxContactConstraints > Physics3DMaximumContactConstraints)
			{
				errorMessage = "Physics3D.MaxContactConstraints must not exceed "
					+ std::to_string(Physics3DMaximumContactConstraints);
				return false;
			}
			for (std::size_t layerA = 0; layerA < Physics2DLayerCount; ++layerA)
			{
				for (std::size_t layerB = layerA; layerB < Physics2DLayerCount; ++layerB)
				{
					const bool aAcceptsB = (settings.Physics3D.CollisionMasks[layerA]
						& (uint16_t(1) << layerB)) != 0;
					const bool bAcceptsA = (settings.Physics3D.CollisionMasks[layerB]
						& (uint16_t(1) << layerA)) != 0;
					if (aAcceptsB != bAcceptsA)
					{
						errorMessage = "Physics3D.CollisionMasks must be symmetric";
						return false;
					}
				}
			}
			return true;
		}

		enum class ProjectSettingsLoadResult
		{
			Missing,
			Loaded,
			Failed
		};

		ProjectSettingsLoadResult LoadProjectSettingsFile(
			const std::filesystem::path& path, ProjectSettings& settings,
			std::string& errorMessage)
		{
			std::error_code filesystemError;
			const bool exists = std::filesystem::exists(path, filesystemError);
			if (filesystemError)
			{
				errorMessage = "Could not inspect project settings: " + filesystemError.message();
				return ProjectSettingsLoadResult::Failed;
			}
			if (!exists)
			{
				settings = ProjectSettings{};
				return ProjectSettingsLoadResult::Missing;
			}
			if (!std::filesystem::is_regular_file(path, filesystemError) || filesystemError)
			{
				errorMessage = "Project settings path is not a regular file";
				return ProjectSettingsLoadResult::Failed;
			}

			try
			{
				std::ifstream input(path, std::ios::binary);
				if (!input)
					throw std::runtime_error("Could not open project settings");
				std::ostringstream contents;
				contents << input.rdbuf();
				if (input.bad())
					throw std::runtime_error("Failed while reading project settings");
				const std::string document = contents.str();
				if (!JsonSyntaxValidator(document).Validate())
				{
					throw std::runtime_error("Project settings file is not valid JSON");
				}
				const YAML::Node root = YAML::Load(document);
				const char* schemaField = "schemaVersion";
				const char* tagsAndLayersField = "tagsAndLayers";
				const char* tagsField = "tags";
				const char* layerNamesField = "layerNames";
				const char* physicsField = "physics2D";
				const char* physics3DField = "physics3D";
				const char* masksField = "collisionMasks";
				const char* gravityXField = "gravityX";
				const char* gravityYField = "gravityY";
				const char* gravityZField = "gravityZ";
				const char* fixedTimestepField = "fixedTimestep";
				const char* collisionStepsField = "collisionSteps";
				const char* workerThreadsField = "workerThreads";
				const char* maxBodiesField = "maxBodies";
				const char* maxBodyPairsField = "maxBodyPairs";
				const char* maxContactConstraintsField = "maxContactConstraints";
				if (root[physics3DField])
				{
					RequireExactMapFields(root, "Project settings document",
						std::array<const char*, 4>{ schemaField, tagsAndLayersField, physicsField, physics3DField });
				}
				else
				{
					RequireExactMapFields(root, "Project settings document",
						std::array<const char*, 3>{ schemaField, tagsAndLayersField, physicsField });
				}
				const uint32_t schemaVersion = root[schemaField].as<uint32_t>();
				if (schemaVersion < kProjectSettingsOldestSchemaVersion
					|| schemaVersion > kProjectSettingsSchemaVersion)
					throw std::runtime_error("Unsupported project settings SchemaVersion " +
						std::to_string(schemaVersion) + "; expected between "
						+ std::to_string(kProjectSettingsOldestSchemaVersion) + " and "
						+ std::to_string(kProjectSettingsSchemaVersion));
				// Schema 3 added Physics2D gravity and the fixed timestep;
				// older documents keep the pre-schema-3 defaults.
				const bool hasPhysicsDynamics = schemaVersion >= 3;

				const YAML::Node tagsAndLayers = root[tagsAndLayersField];
				RequireExactMapFields(tagsAndLayers, "TagsAndLayers",
					std::array<const char*, 2>{ tagsField, layerNamesField });
				const YAML::Node tags = tagsAndLayers[tagsField];
				if (!tags.IsSequence())
					throw std::runtime_error("TagsAndLayers.Tags must be a sequence");
				const YAML::Node layerNames = tagsAndLayers[layerNamesField];
				if (!layerNames.IsSequence() || layerNames.size() != Physics2DLayerCount)
					throw std::runtime_error("TagsAndLayers.LayerNames must contain exactly 16 entries");

				const YAML::Node physics = root[physicsField];
				if (hasPhysicsDynamics)
				{
					RequireExactMapFields(physics, "Physics2D",
						std::array<const char*, 4>{ masksField, gravityXField,
							gravityYField, fixedTimestepField });
				}
				else
				{
					RequireExactMapFields(physics, "Physics2D",
						std::array<const char*, 1>{ masksField });
				}
				const YAML::Node masks = physics[masksField];
				if (!masks.IsSequence() || masks.size() != Physics2DLayerCount)
					throw std::runtime_error("Physics2D.CollisionMasks must contain exactly 16 entries");

				ProjectSettings loaded;
				loaded.TagsAndLayers.Tags.clear();
				for (const YAML::Node& tag : tags)
					loaded.TagsAndLayers.Tags.push_back(tag.as<std::string>());
				for (std::size_t index = 0; index < Physics2DLayerCount; ++index)
				{
					loaded.TagsAndLayers.LayerNames[index] = layerNames[index].as<std::string>();
					loaded.Physics2D.CollisionMasks[index] = masks[index].as<uint16_t>();
				}
				if (hasPhysicsDynamics)
				{
					loaded.Physics2D.GravityX = physics[gravityXField].as<float>();
					loaded.Physics2D.GravityY = physics[gravityYField].as<float>();
					loaded.Physics2D.FixedTimestep =
						physics[fixedTimestepField].as<float>();
				}
				if (const YAML::Node physics3D = root[physics3DField])
				{
					// The capacity knobs are optional so documents written before
					// they existed keep loading with the platform defaults.
					RequireMapFields(physics3D, "Physics3D",
						std::array<const char*, 6>{ masksField, gravityXField, gravityYField,
							gravityZField, fixedTimestepField, collisionStepsField },
						std::array<const char*, 4>{ workerThreadsField, maxBodiesField,
							maxBodyPairsField, maxContactConstraintsField });
					const YAML::Node masks3D = physics3D[masksField];
					if (!masks3D.IsSequence() || masks3D.size() != Physics2DLayerCount)
						throw std::runtime_error("Physics3D.CollisionMasks must contain exactly 16 entries");
					for (std::size_t index = 0; index < Physics2DLayerCount; ++index)
						loaded.Physics3D.CollisionMasks[index] = masks3D[index].as<uint16_t>();
					loaded.Physics3D.GravityX = physics3D[gravityXField].as<float>();
					loaded.Physics3D.GravityY = physics3D[gravityYField].as<float>();
					loaded.Physics3D.GravityZ = physics3D[gravityZField].as<float>();
					loaded.Physics3D.FixedTimestep = physics3D[fixedTimestepField].as<float>();
					loaded.Physics3D.CollisionSteps = physics3D[collisionStepsField].as<int32_t>();
					loaded.Physics3D.WorkerThreads = ReadOptional(physics3D,
						workerThreadsField, int32_t(0));
					loaded.Physics3D.MaxBodies = ReadOptional(physics3D, maxBodiesField,
						uint32_t(0));
					loaded.Physics3D.MaxBodyPairs = ReadOptional(physics3D, maxBodyPairsField,
						uint32_t(0));
					loaded.Physics3D.MaxContactConstraints = ReadOptional(physics3D,
						maxContactConstraintsField, uint32_t(0));
				}
				if (!ValidateProjectSettings(loaded, errorMessage))
					return ProjectSettingsLoadResult::Failed;
				settings = std::move(loaded);
				return ProjectSettingsLoadResult::Loaded;
			}
			catch (const std::exception& exception)
			{
				errorMessage = exception.what();
				return ProjectSettingsLoadResult::Failed;
			}
		}


	}

	Physics3DSettings ToRuntimePhysics3DSettings(const Physics3DProjectSettings& settings)
	{
		Physics3DSettings runtime;
		runtime.Gravity = glm::vec3(settings.GravityX, settings.GravityY, settings.GravityZ);
		runtime.FixedTimestep = settings.FixedTimestep;
		runtime.CollisionSteps = settings.CollisionSteps;
		runtime.WorkerThreads = settings.WorkerThreads;
		runtime.MaxBodies = settings.MaxBodies;
		runtime.MaxBodyPairs = settings.MaxBodyPairs;
		runtime.MaxContactConstraints = settings.MaxContactConstraints;
		for (std::size_t index = 0; index < Physics2DLayerCount; ++index)
			runtime.LayerCollisionMasks[index] = settings.CollisionMasks[index];
		return runtime;
	}

	Project::Project(const std::filesystem::path& projectPath)
		: m_ProjectPath(projectPath.lexically_normal()), m_Directory(projectPath.parent_path())
	{
	}

	bool Project::SaveSettings() const
	{
		try
		{
			if (m_ProjectPath.empty())
				throw std::runtime_error("Project path is empty");
			std::string validationError;
			if (!ValidateProjectSettings(m_Settings, validationError))
				throw std::runtime_error(validationError);

			const std::filesystem::path settingsPath = GetSettingsPath();
			std::error_code directoryError;
			std::filesystem::create_directories(settingsPath.parent_path(), directoryError);
			if (directoryError)
				throw std::runtime_error("Could not create ProjectSettings directory: " +
					directoryError.message());

			std::ostringstream output;
			output << "{\n"
				<< "  \"schemaVersion\": " << kProjectSettingsSchemaVersion << ",\n"
				<< "  \"tagsAndLayers\": {\n"
				<< "    \"tags\": [";
			for (std::size_t index = 0; index < m_Settings.TagsAndLayers.Tags.size(); ++index)
			{
				if (index != 0)
					output << ", ";
				output << '"' << EscapeJsonString(m_Settings.TagsAndLayers.Tags[index]) << '"';
			}
			output << "],\n"
				<< "    \"layerNames\": [";
			for (std::size_t index = 0; index < m_Settings.TagsAndLayers.LayerNames.size(); ++index)
			{
				if (index != 0)
					output << ", ";
				output << '"' << EscapeJsonString(m_Settings.TagsAndLayers.LayerNames[index]) << '"';
			}
			output << "]\n"
				<< "  },\n"
				<< "  \"physics2D\": {\n"
				<< "    \"collisionMasks\": [";
			for (std::size_t index = 0; index < m_Settings.Physics2D.CollisionMasks.size(); ++index)
			{
				if (index != 0)
					output << ", ";
				output << m_Settings.Physics2D.CollisionMasks[index];
			}
			// Emit float dynamics at round-trip precision so loading a saved
			// document reproduces the exact in-memory settings.
			output << std::setprecision(std::numeric_limits<float>::max_digits10);
			output << "],\n"
				<< "    \"gravityX\": " << m_Settings.Physics2D.GravityX << ",\n"
				<< "    \"gravityY\": " << m_Settings.Physics2D.GravityY << ",\n"
				<< "    \"fixedTimestep\": " << m_Settings.Physics2D.FixedTimestep
				<< "\n"
				<< "  }";
			if (m_Settings.Physics3D != Physics3DProjectSettings{})
			{
				output << ",\n"
					<< "  \"physics3D\": {\n"
					<< "    \"collisionMasks\": [";
				for (std::size_t index = 0; index < m_Settings.Physics3D.CollisionMasks.size(); ++index)
				{
					if (index != 0)
						output << ", ";
					output << m_Settings.Physics3D.CollisionMasks[index];
				}
				output << "],\n"
					<< "    \"gravityX\": " << m_Settings.Physics3D.GravityX << ",\n"
					<< "    \"gravityY\": " << m_Settings.Physics3D.GravityY << ",\n"
					<< "    \"gravityZ\": " << m_Settings.Physics3D.GravityZ << ",\n"
					<< "    \"fixedTimestep\": " << m_Settings.Physics3D.FixedTimestep << ",\n"
					<< "    \"collisionSteps\": " << m_Settings.Physics3D.CollisionSteps << ",\n"
					<< "    \"workerThreads\": " << m_Settings.Physics3D.WorkerThreads << ",\n"
					<< "    \"maxBodies\": " << m_Settings.Physics3D.MaxBodies << ",\n"
					<< "    \"maxBodyPairs\": " << m_Settings.Physics3D.MaxBodyPairs << ",\n"
					<< "    \"maxContactConstraints\": " << m_Settings.Physics3D.MaxContactConstraints << "\n"
					<< "  }\n";
			}
			else
			{
				output << "\n";
			}
			output << "}\n";
			if (!output.good())
				throw std::runtime_error("Could not serialize project settings JSON");

			std::string writeError;
			if (!FileSystem::WriteFileAtomically(settingsPath, output.str(), writeError))
				throw std::runtime_error("Could not atomically replace project settings: " + writeError);
			return true;
		}
		catch (const std::exception& exception)
		{
			TC_Core_Error("Failed to save project settings '{0}': {1}",
				PathToUTF8(GetSettingsPath()), exception.what());
			return false;
		}
	}

	bool Project::SavePlayerSettings() const
	{
		try
		{
			if (m_ProjectPath.empty())
				throw std::runtime_error("Project path is empty");
			PlayerSettings normalized = m_PlayerSettings;
			std::string validationError;
			if (!NormalizeAndValidatePlayerSettings(normalized, validationError))
				throw std::runtime_error(validationError);

			const std::filesystem::path settingsPath = GetPlayerSettingsPath();
			std::error_code directoryError;
			std::filesystem::create_directories(settingsPath.parent_path(), directoryError);
			if (directoryError)
				throw std::runtime_error("Could not create ProjectSettings directory: "
					+ directoryError.message());

			std::ostringstream output;
			output << "{\n"
				<< "  \"schemaVersion\": " << kPlayerSettingsSchemaVersion << ",\n"
				<< "  \"productName\": \"" << EscapeJsonString(normalized.ProductName) << "\",\n"
				<< "  \"companyName\": \"" << EscapeJsonString(normalized.CompanyName) << "\",\n"
				<< "  \"version\": \"" << EscapeJsonString(normalized.Version) << "\",\n"
				<< "  \"icon\": " << static_cast<uint64_t>(normalized.Icon) << ",\n"
				<< "  \"useCustomStartupVideo\": " << (normalized.UseCustomStartupVideo ? "true" : "false") << ",\n"
				<< "  \"display\": {\n"
				<< "    \"width\": " << normalized.Width << ",\n"
				<< "    \"height\": " << normalized.Height << ",\n"
				<< "    \"defaultIsNativeResolution\": " << (normalized.DefaultIsNativeResolution ? "true" : "false") << ",\n"
				<< "    \"renderQuality\": " << normalized.RenderQuality << ",\n"
				<< "    \"windowMode\": \""
				<< PlayerWindowModeToString(normalized.WindowMode) << "\",\n"
				<< "    \"resizable\": " << (normalized.Resizable ? "true" : "false") << ",\n"
				<< "    \"vSync\": " << (normalized.VSync ? "true" : "false") << "\n"
				<< "  },\n"
				<< "  \"directories\": {\n"
				<< "    \"save\": \"" << EscapeJsonString(PathToUTF8(normalized.SaveDirectory)) << "\",\n"
				<< "    \"log\": \"" << EscapeJsonString(PathToUTF8(normalized.LogDirectory)) << "\",\n"
				<< "    \"crash\": \"" << EscapeJsonString(PathToUTF8(normalized.CrashDirectory)) << "\"\n"
				<< "  }\n"
				<< "}\n";
			if (!output.good())
				throw std::runtime_error("Could not serialize Player settings JSON");
			std::string writeError;
			if (!FileSystem::WriteFileAtomically(settingsPath, output.str(), writeError))
				throw std::runtime_error("Could not atomically replace Player settings: " + writeError);
			return true;
		}
		catch (const std::exception& exception)
		{
			TC_Core_Error("Failed to save Player settings '{0}': {1}",
				PathToUTF8(GetPlayerSettingsPath()), exception.what());
			return false;
		}
	}

	bool Project::SaveBuildSettings() const
	{
		try
		{
			if (m_ProjectPath.empty())
				throw std::runtime_error("Project path is empty");
			BuildSettings normalized = m_BuildSettings;
			std::string validationError;
			if (!NormalizeAndValidateBuildSettings(normalized, validationError))
				throw std::runtime_error(validationError);

			const std::filesystem::path settingsPath = GetBuildSettingsPath();
			std::error_code directoryError;
			std::filesystem::create_directories(settingsPath.parent_path(), directoryError);
			if (directoryError)
				throw std::runtime_error("Could not create ProjectSettings directory: " +
					directoryError.message());

			std::ostringstream output;
			output << "{\n"
				<< "  \"schemaVersion\": " << kBuildSettingsSchemaVersion << ",\n"
				<< "  \"entrySceneHandle\": "
				<< static_cast<uint64_t>(normalized.EntrySceneHandle) << ",\n"
				<< "  \"scenes\": [";
			for (std::size_t index = 0; index < normalized.Scenes.size(); ++index)
			{
				const BuildSceneSettings& scene = normalized.Scenes[index];
				if (index != 0)
					output << ',';
				output << "\n    {\n"
					<< "      \"handle\": " << static_cast<uint64_t>(scene.Handle) << ",\n"
					<< "      \"enabled\": " << (scene.Enabled ? "true" : "false") << ",\n"
					<< "      \"pathHint\": \""
					<< EscapeJsonString(PathToUTF8(scene.PathHint)) << "\"\n"
					<< "    }";
			}
			if (!normalized.Scenes.empty())
				output << '\n';
			output << "  ]\n}\n";
			if (!output.good())
				throw std::runtime_error("Could not serialize build settings JSON");

			std::string writeError;
			if (!FileSystem::WriteFileAtomically(settingsPath, output.str(), writeError))
				throw std::runtime_error("Could not atomically replace build settings: " + writeError);
			return true;
		}
		catch (const std::exception& exception)
		{
			TC_Core_Error("Failed to save build settings '{0}': {1}",
				PathToUTF8(GetBuildSettingsPath()), exception.what());
			return false;
		}
	}

	bool Project::SetSettings(const ProjectSettings& settings)
	{
		std::string validationError;
		if (!ValidateProjectSettings(settings, validationError))
		{
			TC_Core_Error("Cannot save project settings: {0}", validationError);
			return false;
		}
		const ProjectSettings previous = m_Settings;
		m_Settings = settings;
		if (SaveSettings())
			return true;
		m_Settings = previous;
		return false;
	}

	bool Project::SetPlayerSettings(const PlayerSettings& settings)
	{
		PlayerSettings normalized = settings;
		std::string validationError;
		if (!NormalizeAndValidatePlayerSettings(normalized, validationError))
		{
			TC_Core_Error("Cannot save Player settings: {0}", validationError);
			return false;
		}
		const PlayerSettings previous = m_PlayerSettings;
		m_PlayerSettings = std::move(normalized);
		if (SavePlayerSettings())
			return true;
		m_PlayerSettings = previous;
		return false;
	}

	bool Project::SetBuildSettings(const BuildSettings& settings)
	{
		BuildSettings normalized = settings;
		std::string validationError;
		if (!NormalizeAndValidateBuildSettings(normalized, validationError))
		{
			TC_Core_Error("Cannot save build settings: {0}", validationError);
			return false;
		}

		const BuildSettings previous = m_BuildSettings;
		const std::filesystem::path previousStartScene = m_Config.StartScene;
		const AssetHandle previousStartSceneHandle = m_Config.StartSceneHandle;
		m_BuildSettings = std::move(normalized);
		SynchronizeLegacyStartSceneMirror();
		if (SaveBuildSettings())
			return true;
		m_BuildSettings = previous;
		m_Config.StartScene = previousStartScene;
		m_Config.StartSceneHandle = previousStartSceneHandle;
		return false;
	}

	void Project::SynchronizeLegacyStartSceneMirror()
	{
		m_Config.StartSceneHandle = m_BuildSettings.EntrySceneHandle;
		m_Config.StartScene.clear();
		if (static_cast<uint64_t>(m_BuildSettings.EntrySceneHandle) == 0)
			return;
		const auto entry = std::find_if(m_BuildSettings.Scenes.begin(),
			m_BuildSettings.Scenes.end(), [this](const BuildSceneSettings& scene)
			{
				return scene.Handle == m_BuildSettings.EntrySceneHandle;
			});
		if (entry != m_BuildSettings.Scenes.end())
			m_Config.StartScene = entry->PathHint;
	}

	bool Project::SetStartScene(const std::filesystem::path& scenePath)
	{
		if (!IsSafeRelativePath(scenePath))
		{
			TC_Core_Error("Start scene must be a relative path inside the project's AssetDirectory: {0}",
				PathToUTF8(scenePath));
			return false;
		}
		m_Config.StartScene = scenePath.lexically_normal();
		for (BuildSceneSettings& scene : m_BuildSettings.Scenes)
		{
			if (scene.Handle == m_BuildSettings.EntrySceneHandle)
			{
				scene.PathHint = m_Config.StartScene;
				break;
			}
		}
		return true;
	}

	bool Project::SetStartSceneHandle(AssetHandle handle)
	{
		BuildSettings candidate = m_BuildSettings;
		candidate.EntrySceneHandle = handle;
		if (static_cast<uint64_t>(handle) != 0)
		{
			auto scene = std::find_if(candidate.Scenes.begin(), candidate.Scenes.end(),
				[handle](const BuildSceneSettings& value) { return value.Handle == handle; });
			if (scene == candidate.Scenes.end())
			{
				BuildSceneSettings entry;
				entry.Handle = handle;
				entry.Enabled = true;
				entry.PathHint = m_Config.StartScene;
				candidate.Scenes.insert(candidate.Scenes.begin(), std::move(entry));
			}
			else
			{
				scene->Enabled = true;
				if (!m_Config.StartScene.empty())
					scene->PathHint = m_Config.StartScene;
				std::rotate(candidate.Scenes.begin(), scene, scene + 1);
			}
		}

		std::string validationError;
		if (!NormalizeAndValidateBuildSettings(candidate, validationError))
		{
			TC_Core_Error("Cannot set entry scene: {0}", validationError);
			return false;
		}
		m_BuildSettings = std::move(candidate);
		SynchronizeLegacyStartSceneMirror();
		return true;
	}

	EditorProjectStateLoadResult Project::LoadEditorState(EditorProjectState& state) const
	{
		if (m_ProjectPath.empty())
			return EditorProjectStateLoadResult::Missing;

		const std::filesystem::path settingsPath = GetUserSettingsPath() / "editor.json";
		std::error_code error;
		const bool exists = std::filesystem::exists(settingsPath, error);
		if (error)
		{
			TC_Core_Warn("Could not inspect Editor settings '{0}': {1}",
				PathToUTF8(settingsPath), error.message());
			return EditorProjectStateLoadResult::Failed;
		}
		if (!exists)
			return EditorProjectStateLoadResult::Missing;

		try
		{
			std::ifstream input(settingsPath, std::ios::binary);
			if (!input)
				throw std::runtime_error("Could not open the settings file");
			std::ostringstream contents;
			contents << input.rdbuf();
			if (input.bad())
				throw std::runtime_error("Failed while reading the settings file");
			const std::string json = contents.str();
			if (!JsonSyntaxValidator(json).Validate())
				throw std::runtime_error("File is not valid JSON");
			YAML::Node root = YAML::Load(json);
			if (!root.IsMap())
				throw std::runtime_error("Root must be a JSON object");

			const YAML::Node schemaNode = root["schemaVersion"];
			if (!schemaNode)
				throw std::runtime_error("schemaVersion is required");
			const uint32_t schemaVersion = schemaNode.as<uint32_t>();
			if (schemaVersion != 1U)
				throw std::runtime_error("Unsupported schemaVersion " + std::to_string(schemaVersion));

			const YAML::Node browserNode = root["contentBrowser"];
			if (!browserNode || !browserNode.IsMap())
				throw std::runtime_error("contentBrowser must be a JSON object");

			EditorProjectState loaded;
			loaded.ContentBrowserCurrentDirectory = ReadOptional<std::string>(
				browserNode, "currentDirectory", ".");
			loaded.ExternalScriptEditor = UTF8ToPath(ReadOptional<std::string>(
				root, "externalScriptEditor", ""));
			const YAML::Node expandedNodes = browserNode["expandedNodes"];
			if (expandedNodes)
			{
				if (!expandedNodes.IsSequence())
					throw std::runtime_error("contentBrowser.expandedNodes must be an array");
				for (const YAML::Node& node : expandedNodes)
					loaded.ContentBrowserExpandedNodes.push_back(node.as<std::string>());
			}

			std::string editorError;
			if (!NormalizeExternalScriptEditor(loaded.ExternalScriptEditor, editorError))
				throw std::runtime_error(editorError);
			NormalizeEditorState(loaded, GetAssetPath());
			state = std::move(loaded);
			return EditorProjectStateLoadResult::Loaded;
		}
		catch (const std::exception& exception)
		{
			TC_Core_Warn("Failed to load Editor settings '{0}': {1}",
				PathToUTF8(settingsPath), exception.what());
			return EditorProjectStateLoadResult::Failed;
		}
	}

	bool Project::SaveEditorState(const EditorProjectState& state) const
	{
		if (m_ProjectPath.empty())
			return false;

		const std::filesystem::path settingsPath = GetUserSettingsPath() / "editor.json";
		std::error_code error;
		std::filesystem::create_directories(settingsPath.parent_path(), error);
		if (error)
		{
			TC_Core_Error("Could not create Editor settings directory '{0}': {1}",
				PathToUTF8(settingsPath.parent_path()), error.message());
			return false;
		}

		EditorProjectState normalized = state;
		std::string editorError;
		if (!NormalizeExternalScriptEditor(normalized.ExternalScriptEditor, editorError))
		{
			TC_Core_Error("Cannot save Editor settings '{0}': {1}",
				PathToUTF8(settingsPath), editorError);
			return false;
		}
		NormalizeEditorState(normalized, GetAssetPath());

		std::ostringstream json;
		json << "{\n"
			<< "  \"schemaVersion\": 1,\n"
			<< "  \"contentBrowser\": {\n"
			<< "    \"currentDirectory\": \""
			<< EscapeJsonString(normalized.ContentBrowserCurrentDirectory) << "\",\n"
			<< "    \"expandedNodes\": [";
		for (size_t index = 0; index < normalized.ContentBrowserExpandedNodes.size(); ++index)
		{
			if (index == 0)
				json << '\n';
			else
				json << ",\n";
			json << "      \"" << EscapeJsonString(normalized.ContentBrowserExpandedNodes[index]) << '"';
		}
		if (!normalized.ContentBrowserExpandedNodes.empty())
			json << '\n' << "    ";
		json << "]\n"
			<< "  },\n"
			<< "  \"externalScriptEditor\": \""
			<< EscapeJsonString(PathToUTF8(normalized.ExternalScriptEditor)) << "\"\n"
			<< "}\n";

		std::string writeError;
		if (!FileSystem::WriteFileAtomically(settingsPath, json.str(), writeError))
		{
			TC_Core_Error("Failed to save Editor settings '{0}': {1}",
				PathToUTF8(settingsPath), writeError);
			return false;
		}
		return true;
	}

	void Project::UpdateLastOperationTime()
	{
		const auto now = std::chrono::system_clock::now();
		const std::time_t nowTime = std::chrono::system_clock::to_time_t(now);
		std::tm localTime{};
#ifdef _WIN32
		localtime_s(&localTime, &nowTime);
#else
		localtime_r(&nowTime, &localTime);
#endif
		std::ostringstream stream;
		stream << std::put_time(&localTime, "%Y-%m-%d %H:%M:%S");
		m_Config.LastOperationTime = stream.str();
	}

	void Project::Touch()
	{
		// Recency belongs to local Hub settings; opening a project must not rewrite
		// a shared or version-controlled Project.tcproj file.
		UpdateLastOperationTime();
	}

	std::string Project::GetLastOperationTimeAgo() const
	{
		if (m_Config.LastOperationTime.empty())
			return "Unknown";

		std::tm operationTime{};
		std::istringstream stream(m_Config.LastOperationTime);
		stream >> std::get_time(&operationTime, "%Y-%m-%d %H:%M:%S");
		if (stream.fail())
			return "Unknown";
		const double difference = std::difftime(std::time(nullptr), std::mktime(&operationTime));
		if (difference < 0)
			return "Unknown";

		constexpr double minute = 60.0;
		constexpr double hour = 3600.0;
		constexpr double day = 86400.0;
		constexpr double month = 30.0 * day;
		constexpr double year = 365.0 * day;
		if (difference < minute) return "Just now";
		if (difference < hour)
		{
			const int value = static_cast<int>(difference / minute);
			return std::to_string(value) + (value == 1 ? " minute ago" : " minutes ago");
		}
		if (difference < day)
		{
			const int value = static_cast<int>(difference / hour);
			return std::to_string(value) + (value == 1 ? " hour ago" : " hours ago");
		}
		if (difference < month)
		{
			const int value = static_cast<int>(difference / day);
			return std::to_string(value) + (value == 1 ? " day ago" : " days ago");
		}
		if (difference < year)
		{
			const int value = static_cast<int>(difference / month);
			return std::to_string(value) + (value == 1 ? " month ago" : " months ago");
		}
		const int value = static_cast<int>(difference / year);
		return std::to_string(value) + (value == 1 ? " year ago" : " years ago");
	}

	Ref<Project> Project::CreateNew(const std::filesystem::path& projectPath, const ProjectConfig& config)
	{
		if (projectPath.empty() || projectPath.extension() != ".tcproj")
		{
			TC_Core_Error("A project path must point to a .tcproj file: {0}", PathToUTF8(projectPath));
			return nullptr;
		}

		std::error_code error;
		if (std::filesystem::exists(projectPath, error) || error)
		{
			TC_Core_Error("Refusing to overwrite existing project file: {0}", PathToUTF8(projectPath));
			return nullptr;
		}

		std::filesystem::path projectDirectory = projectPath.parent_path();
		if (projectDirectory.empty())
		{
			projectDirectory = std::filesystem::current_path(error);
			if (error)
			{
				TC_Core_Error("Could not resolve the directory for new project '{0}'", PathToUTF8(projectPath));
				return nullptr;
			}
		}

		error.clear();
		const bool projectDirectoryExisted = std::filesystem::exists(projectDirectory, error);
		if (error)
		{
			TC_Core_Error("Could not inspect new project directory '{0}': {1}", PathToUTF8(projectDirectory), error.message());
			return nullptr;
		}
		if (projectDirectoryExisted)
		{
			if (!std::filesystem::is_directory(projectDirectory, error) || error)
			{
				TC_Core_Error("New project path is not a directory: {0}", PathToUTF8(projectDirectory));
				return nullptr;
			}

			std::filesystem::directory_iterator first(projectDirectory, error);
			if (error)
			{
				TC_Core_Error("Could not inspect new project directory '{0}': {1}", PathToUTF8(projectDirectory), error.message());
				return nullptr;
			}
			if (first != std::filesystem::directory_iterator{})
			{
				TC_Core_Error("Refusing to create a project in non-empty directory '{0}'", PathToUTF8(projectDirectory));
				return nullptr;
			}
		}

		std::filesystem::path normalizedProjectPath = projectPath;
		if (projectPath.parent_path().empty())
			normalizedProjectPath = projectDirectory / projectPath.filename();
		auto project = CreateRef<Project>(normalizedProjectPath);
		project->m_Config = config;
		std::string validationError;
		if (!NormalizeAndValidateConfig(project->m_Config, validationError))
		{
			TC_Core_Error("Cannot create project '{0}': {1}", PathToUTF8(projectPath), validationError);
			return nullptr;
		}
		project->m_BuildSettings = BuildSettings{};
		project->m_PlayerSettings = MakeDefaultPlayerSettings(
			project->m_Config.Name, project->m_Config.Version);
		if (static_cast<uint64_t>(project->m_Config.StartSceneHandle) != 0)
		{
			BuildSceneSettings entry;
			entry.Handle = project->m_Config.StartSceneHandle;
			entry.Enabled = true;
			entry.PathHint = project->m_Config.StartScene;
			project->m_BuildSettings.EntrySceneHandle = entry.Handle;
			project->m_BuildSettings.Scenes.push_back(std::move(entry));
		}
		project->SynchronizeLegacyStartSceneMirror();

		const std::filesystem::path assetPath = project->GetAssetPath();
		std::vector<std::filesystem::path> missingDirectories;
		for (std::filesystem::path current = assetPath; !current.empty(); current = current.parent_path())
		{
			error.clear();
			const bool exists = std::filesystem::exists(current, error);
			if (error)
			{
				TC_Core_Error("Could not inspect directory '{0}' while creating project: {1}",
					PathToUTF8(current), error.message());
				return nullptr;
			}
			if (exists)
				break;
			missingDirectories.push_back(current);
			if (current == current.root_path() || current.parent_path() == current)
				break;
		}
		std::reverse(missingDirectories.begin(), missingDirectories.end());

		std::vector<std::filesystem::path> createdDirectories;
		auto rollbackCreatedDirectories = [&createdDirectories]()
		{
			for (auto iterator = createdDirectories.rbegin(); iterator != createdDirectories.rend(); ++iterator)
			{
				std::error_code cleanupError;
				// remove() only removes an empty directory. A concurrent writer's files
				// therefore prevent rollback instead of being deleted recursively.
				std::filesystem::remove(*iterator, cleanupError);
			}
		};

		for (const std::filesystem::path& directory : missingDirectories)
		{
			error.clear();
			const bool created = std::filesystem::create_directory(directory, error);
			if (error)
			{
				rollbackCreatedDirectories();
				TC_Core_Error("Could not create project directory '{0}': {1}",
					PathToUTF8(directory), error.message());
				return nullptr;
			}
			if (created)
				createdDirectories.push_back(directory);
			else
			{
				error.clear();
				if (!std::filesystem::is_directory(directory, error) || error)
				{
					rollbackCreatedDirectories();
					TC_Core_Error("Project directory became unavailable while it was being created: {0}",
						PathToUTF8(directory));
					return nullptr;
				}
			}
		}
		if (!project->Save() || !project->SaveSettings())
		{
			std::error_code cleanupError;
			std::filesystem::remove(project->GetSettingsPath(), cleanupError);
			cleanupError.clear();
			std::filesystem::remove(project->GetBuildSettingsPath(), cleanupError);
			cleanupError.clear();
			std::filesystem::remove(project->GetPlayerSettingsPath(), cleanupError);
			cleanupError.clear();
			std::filesystem::remove(project->GetSettingsPath().parent_path(), cleanupError);
			cleanupError.clear();
			std::filesystem::remove(project->GetProjectPath(), cleanupError);
			rollbackCreatedDirectories();
			TC_Core_Error("Could not save new project and its settings '{0}'",
				PathToUTF8(normalizedProjectPath));
			return nullptr;
		}

		// Only Assets and their .tcmeta sidecars are project source content. Local
		// Editor state and derived/imported data must never be committed.
		if (!EnsureAssetSystemIgnoreRules(projectDirectory))
			TC_Core_Warn("Could not ensure asset-system ignore rules for '{0}'",
				PathToUTF8(projectDirectory));

		project->UpdateLastOperationTime();
		return project;
	}

	Ref<Project> Project::Inspect(const std::filesystem::path& projectPath)
	{
		return LoadInternal(projectPath);
	}

	Ref<Project> Project::Load(const std::filesystem::path& projectPath)
	{
		return LoadInternal(projectPath);
	}

	Ref<Project> Project::LoadInternal(const std::filesystem::path& projectPath)
	{
		std::error_code error;
#ifdef __EMSCRIPTEN__
		// Let the stream open inside the guarded load path be authoritative.
		// MEMFS does not implement every std::filesystem status query consistently.
#else
		if (!std::filesystem::is_regular_file(projectPath, error) || error)
			return nullptr;
#endif

		try
		{
			YAML::Node data;
			{
				std::ifstream input(projectPath, std::ios::binary);
				if (!input)
					throw std::runtime_error("Could not open the project file");
				data = YAML::Load(input);
				if (input.bad())
					throw std::runtime_error("Failed while reading the project file");
			}
			uint32_t schemaVersion = 0;
			const YAML::Node projectNode = RequireSupportedProjectDocument(data, schemaVersion);

			auto project = CreateRef<Project>(projectPath);
			project->m_Config = ReadProjectConfig(projectNode, schemaVersion);
			std::string buildSettingsError;
			const BuildSettingsLoadResult buildSettingsResult = LoadBuildSettingsFile(
				project->GetBuildSettingsPath(), project->m_BuildSettings, buildSettingsError);
			if (buildSettingsResult == BuildSettingsLoadResult::Failed)
				throw std::runtime_error("Invalid build settings: " + buildSettingsError);
			if (buildSettingsResult == BuildSettingsLoadResult::Missing)
				throw std::runtime_error("ProjectSettings/BuildSettings.json is required");
			project->SynchronizeLegacyStartSceneMirror();
			std::string settingsError;
			ProjectSettingsLoadResult settingsResult = LoadProjectSettingsFile(
				project->GetSettingsPath(), project->m_Settings, settingsError);
			if (settingsResult == ProjectSettingsLoadResult::Missing)
				throw std::runtime_error("ProjectSettings/ProjectSettings.json is required");
			if (settingsResult == ProjectSettingsLoadResult::Failed)
				throw std::runtime_error("Invalid project settings: " + settingsError);

			project->m_PlayerSettings = MakeDefaultPlayerSettings(
				project->m_Config.Name, project->m_Config.Version);
			std::string playerSettingsError;
			const PlayerSettingsLoadResult playerSettingsResult = LoadPlayerSettingsFile(
				project->GetPlayerSettingsPath(), project->m_PlayerSettings,
				playerSettingsError);
			if (playerSettingsResult == PlayerSettingsLoadResult::Missing)
				throw std::runtime_error("ProjectSettings/PlayerSettings.json is required");
			if (playerSettingsResult == PlayerSettingsLoadResult::Failed)
				throw std::runtime_error("Invalid Player settings: " + playerSettingsError);

			project->m_PreservedDocument = ReadWholeFile(projectPath);
			return project;
		}
		catch (const std::exception& exception)
		{
			TC_Core_Error("Failed to load project '{0}': {1}", PathToUTF8(projectPath), exception.what());
			return nullptr;
		}
	}

	bool Project::Save()
	{
		try
		{
			if (m_ProjectPath.empty())
				throw std::runtime_error("Project path is empty");
			std::string validationError;
			if (!NormalizeAndValidateConfig(m_Config, validationError))
				throw std::runtime_error(validationError);
			if (!NormalizeAndValidateBuildSettings(m_BuildSettings, validationError))
				throw std::runtime_error(validationError);
			PlayerSettings normalizedPlayerSettings = m_PlayerSettings;
			if (!NormalizeAndValidatePlayerSettings(normalizedPlayerSettings, validationError))
				throw std::runtime_error(validationError);
			SynchronizeLegacyStartSceneMirror();

			std::error_code error;
			const bool destinationExists = std::filesystem::exists(m_ProjectPath, error);
			if (error)
				throw std::runtime_error("Could not inspect the destination project file");

			YAML::Node root;
			if (destinationExists)
			{
				std::ifstream input(m_ProjectPath, std::ios::binary);
				if (!input)
					throw std::runtime_error("Could not open the existing project document");
				root = YAML::Load(input);
				if (input.bad())
					throw std::runtime_error("Failed while reading the existing project document");
				uint32_t schemaVersion = 0;
				const YAML::Node projectNode = RequireSupportedProjectDocument(root, schemaVersion);
				(void)ReadProjectConfig(projectNode, schemaVersion);
			}
			else if (!m_PreservedDocument.empty())
			{
				root = YAML::Load(m_PreservedDocument);
				uint32_t schemaVersion = 0;
				const YAML::Node projectNode = RequireSupportedProjectDocument(root, schemaVersion);
				(void)ReadProjectConfig(projectNode, schemaVersion);
			}
			else
			{
				root = YAML::Node(YAML::NodeType::Map);
				root["Project"] = YAML::Node(YAML::NodeType::Map);
			}

			if (!SaveBuildSettings())
				throw std::runtime_error("Could not save ProjectSettings/BuildSettings.json");
			if (!SavePlayerSettings())
				throw std::runtime_error("Could not save ProjectSettings/PlayerSettings.json");

			root["SchemaVersion"] = CurrentSchemaVersion;
			YAML::Node projectNode(YAML::NodeType::Map);
			projectNode["Name"] = m_Config.Name;
			projectNode["Version"] = m_Config.Version;
			projectNode["Description"] = m_Config.Description;
			projectNode["EditorVersion"] = m_Config.EditorVersion;
			projectNode["Template"] = m_Config.Template;
			projectNode["AssetDirectory"] = PathToUTF8(m_Config.AssetDirectory);
			root["Project"] = projectNode;

			YAML::Emitter out;
			out << root;
			if (!out.good())
				throw std::runtime_error(out.GetLastError());
			std::string writeError;
			if (!FileSystem::WriteFileAtomically(m_ProjectPath, out.c_str(), writeError))
				throw std::runtime_error("Could not atomically replace the project file: " + writeError);

			m_PreservedDocument = out.c_str();
			return true;
		}
		catch (const std::exception& exception)
		{
			TC_Core_Error("Failed to save project '{0}': {1}", PathToUTF8(m_ProjectPath), exception.what());
			return false;
		}
	}

	bool Project::Reload()
	{
		const std::string localLastOperationTime = m_Config.LastOperationTime;
		Ref<Project> reloaded = Load(m_ProjectPath);
		if (!reloaded)
			return false;
		m_Directory = std::move(reloaded->m_Directory);
		m_Config = std::move(reloaded->m_Config);
		m_Settings = std::move(reloaded->m_Settings);
		m_PlayerSettings = std::move(reloaded->m_PlayerSettings);
		m_BuildSettings = std::move(reloaded->m_BuildSettings);
		if (!localLastOperationTime.empty())
			m_Config.LastOperationTime = localLastOperationTime;
		m_PreservedDocument = std::move(reloaded->m_PreservedDocument);
		return true;
	}

}
