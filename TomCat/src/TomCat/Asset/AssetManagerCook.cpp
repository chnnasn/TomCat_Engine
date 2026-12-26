#include "tcpch.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "AssetManager.h"
#include "AssetManagerInternal.h"
#include "AssetJobSystem.h"
#include "SpriteAsset.h"
#include "ShaderArtifact.h"
#include "TextureArtifact.h"
#include "TimelineAsset.h"
#include "MeshColliderAsset.h"
#include "PhysicsAsset.h"
#include "SoundGraphAsset.h"
#include "TomCat/Scene/MontagePlayer.h"
#include "TomCat/Scene/Entity.h"

#include "TomCat/Audio/AudioEngine.h"
#include "TomCat/Module/ModuleSystem.h"
#include "TomCat/Module/ModulePackage.h"
#include "TomCat/Project/Project.h"
#include "TomCat/Renderer/Font.h"
#include "TomCat/Renderer/Shader.h"
#include "TomCat/Runtime/RuntimeCompatibility.h"
#include "TomCat/Scene/Serialization/AssetReferenceVisitor.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"
#include "TomCat/Scene/Serialization/PrefabLink.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Scripting/ScriptField.h"
#include "TomCat/Scripting/ScriptTypes.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <new>
#include <span>
#include <sstream>
#include <type_traits>
#include <unordered_set>

#include <yaml-cpp/yaml.h>

namespace TomCat {

	using namespace AssetManagerDetail;

	namespace {

		// Pixel dimensions of an imported texture: TextureArtifact header, or the
		// decoder header for loose encoded images.
		bool ReadCookedTextureDimensions(std::span<const uint8_t> bytes,
			uint32_t& width, uint32_t& height)
		{
			width = height = 0;
			std::string error;
			if (IsTextureArtifact(bytes))
			{
				TextureArtifactView artifact;
				if (!ParseTextureArtifact(bytes, artifact, error))
					return false;
				width = artifact.Width;
				height = artifact.Height;
			}
			else
			{
				uint64_t reservation = 0;
				if (!EstimateTextureBuildMemory(bytes, reservation, error, &width, &height))
					return false;
			}
			return width != 0 && height != 0;
		}


		template<typename UInt>
		bool WriteLittleEndian(std::ostream& output, UInt value)
		{
			static_assert(std::is_unsigned_v<UInt>);
			std::array<unsigned char, sizeof(UInt)> bytes{};
			for (size_t index = 0; index < bytes.size(); ++index)
				bytes[index] = static_cast<unsigned char>((value >> (index * 8)) & static_cast<UInt>(0xff));
			output.write(reinterpret_cast<const char*>(bytes.data()),
				static_cast<std::streamsize>(bytes.size()));
			return output.good();
		}

		bool WriteLittleEndianFloat(std::ostream& output, float value)
		{
			static_assert(sizeof(float) == sizeof(uint32_t));
			uint32_t bits = 0;
			std::memcpy(&bits, &value, sizeof(bits));
			return WriteLittleEndian<uint32_t>(output, bits);
		}

		std::filesystem::path CanonicalForContainment(const std::filesystem::path& path)
		{
			const std::filesystem::path absolute = AbsoluteLexical(path);
			if (absolute.empty())
				return {};
			std::error_code error;
			const std::filesystem::path canonical = std::filesystem::weakly_canonical(absolute, error);
			return PathForComparison(error ? absolute : canonical);
		}

		bool IsWithinOrEqual(const std::filesystem::path& root,
			const std::filesystem::path& candidate)
		{
			const std::filesystem::path normalizedRoot = CanonicalForContainment(root);
			const std::filesystem::path normalizedCandidate = CanonicalForContainment(candidate);
			if (normalizedRoot.empty() || normalizedCandidate.empty())
				return false;
			const std::filesystem::path relative = normalizedCandidate.lexically_relative(normalizedRoot);
			if (relative.empty() || relative.is_absolute())
				return false;
			for (const auto& part : relative)
			{
				if (part == "..")
					return false;
			}
			return true;
		}

		bool CopyFileBytes(const std::filesystem::path& source, uint64_t expectedSize,
			std::ostream& output)
		{
			std::ifstream input(source, std::ios::binary);
			if (!input)
				return false;

			std::array<char, kCopyBufferSize> buffer{};
			uint64_t remaining = expectedSize;
			while (remaining > 0)
			{
				const size_t chunk = static_cast<size_t>((std::min)(remaining,
					static_cast<uint64_t>(buffer.size())));
				if (!input.read(buffer.data(), static_cast<std::streamsize>(chunk)))
					return false;
				output.write(buffer.data(), static_cast<std::streamsize>(chunk));
				if (!output.good())
					return false;
				remaining -= chunk;
			}

			// Detect a source that grew after the index was built. A source that
			// shrank is caught by the short read above.
			return input.peek() == std::char_traits<char>::eof();
		}

		bool ComputeFileSHA256(const std::filesystem::path& path,
			uint64_t expectedSize, std::array<uint8_t, 32>& digest)
		{
			std::ifstream input(path, std::ios::binary | std::ios::ate);
			if (!input)
				return false;
			const std::streamoff end = input.tellg();
			if (end < 0 || static_cast<uint64_t>(end) != expectedSize)
				return false;
			return ComputeStreamRangeSHA256(input, 0, expectedSize, digest);
		}

		bool ComputeFileSHA256String(const std::filesystem::path& path,
			std::string& digest)
		{
			digest.clear();
			std::error_code error;
			const uintmax_t size = std::filesystem::file_size(path, error);
			if (error || size > (std::numeric_limits<uint64_t>::max)())
				return false;
			std::array<uint8_t, 32> bytes{};
			if (!ComputeFileSHA256(path, static_cast<uint64_t>(size), bytes))
				return false;
			digest = SHA256ToString(bytes);
			return true;
		}

		template<typename UInt>
		void AppendLittleEndian(std::vector<uint8_t>& output, UInt value)
		{
			static_assert(std::is_unsigned_v<UInt>);
			for (size_t index = 0; index < sizeof(UInt); ++index)
				output.push_back(static_cast<uint8_t>(
					(value >> (index * 8)) & static_cast<UInt>(0xff)));
		}

		void AppendBytes(std::vector<uint8_t>& output, std::string_view value)
		{
			output.insert(output.end(), value.begin(), value.end());
		}

		void AppendBytes(std::vector<uint8_t>& output,
			std::span<const uint8_t> value)
		{
			output.insert(output.end(), value.begin(), value.end());
		}

		bool BuildManagedEnvelope(const ManagedPackagePayload& payload,
			std::vector<uint8_t>& envelope, std::string& errorMessage)
		{
			envelope.clear();
			if (!ValidateManagedPackagePayload(payload, nullptr, errorMessage)
				|| payload.TargetFramework.size() > (std::numeric_limits<uint32_t>::max)()
				|| payload.RuntimeIdentifier.size() > (std::numeric_limits<uint32_t>::max)()
				|| payload.BuildID.size() > (std::numeric_limits<uint32_t>::max)()
				|| payload.AssemblySHA256.size() > (std::numeric_limits<uint32_t>::max)())
				return false;

			uint64_t total = kManagedEnvelopeHeaderSize;
			for (const uint64_t size : {
				static_cast<uint64_t>(payload.TargetFramework.size()),
				static_cast<uint64_t>(payload.RuntimeIdentifier.size()),
				static_cast<uint64_t>(payload.BuildID.size()),
				static_cast<uint64_t>(payload.AssemblySHA256.size()),
				static_cast<uint64_t>(payload.ScriptManifestJson.size()),
				static_cast<uint64_t>(payload.Assembly.size()),
				static_cast<uint64_t>(payload.Pdb.size()) })
			{
				if (!CheckedAdd(total, size, total))
				{
					errorMessage = "Managed payload envelope size overflow";
					return false;
				}
			}
			if (total > static_cast<uint64_t>((std::numeric_limits<size_t>::max)())
				|| total > envelope.max_size())
			{
				errorMessage = "Managed payload envelope is too large";
				return false;
			}

			try
			{
				envelope.reserve(static_cast<size_t>(total));
				AppendBytes(envelope, std::string_view(kManagedEnvelopeMagic.data(),
					kManagedEnvelopeMagic.size()));
				AppendLittleEndian<uint32_t>(envelope, kManagedEnvelopeVersion);
				AppendLittleEndian<uint32_t>(envelope, payload.NativeApiVersion);
				AppendLittleEndian<uint32_t>(envelope, payload.ManagedApiVersion);
				AppendLittleEndian<uint32_t>(envelope, payload.ScriptManifestVersion);
				AppendLittleEndian<uint32_t>(envelope,
					static_cast<uint32_t>(payload.TargetFramework.size()));
				AppendLittleEndian<uint32_t>(envelope,
					static_cast<uint32_t>(payload.RuntimeIdentifier.size()));
				AppendLittleEndian<uint32_t>(envelope,
					static_cast<uint32_t>(payload.BuildID.size()));
				AppendLittleEndian<uint32_t>(envelope,
					static_cast<uint32_t>(payload.AssemblySHA256.size()));
				AppendLittleEndian<uint64_t>(envelope,
					static_cast<uint64_t>(payload.ScriptManifestJson.size()));
				AppendLittleEndian<uint64_t>(envelope,
					static_cast<uint64_t>(payload.Assembly.size()));
				AppendLittleEndian<uint64_t>(envelope,
					static_cast<uint64_t>(payload.Pdb.size()));
				AppendBytes(envelope, payload.TargetFramework);
				AppendBytes(envelope, payload.RuntimeIdentifier);
				AppendBytes(envelope, payload.BuildID);
				AppendBytes(envelope, payload.AssemblySHA256);
				AppendBytes(envelope, payload.ScriptManifestJson);
				AppendBytes(envelope, payload.Assembly);
				AppendBytes(envelope, payload.Pdb);
			}
			catch (const std::exception& error)
			{
				envelope.clear();
				errorMessage = std::string("Could not build managed payload envelope: ")
					+ error.what();
				return false;
			}
			return envelope.size() == total;
		}

		bool IsSafeRelativePayloadPath(const std::filesystem::path& path)
		{
			if (path.empty() || path.is_absolute() || path.has_root_name()
				|| path.has_root_directory())
				return false;
			for (const auto& component : path)
			{
				if (component.empty() || component == "." || component == "..")
					return false;
			}
			return true;
		}

		bool IsAuthoringOnlyCookPath(const std::filesystem::path& path)
		{
			std::string extension = PathToUTF8(path.extension());
			std::transform(extension.begin(), extension.end(), extension.begin(),
				[](unsigned char character)
				{
					return static_cast<char>(std::tolower(character));
				});
			if (extension == ".cs" || extension == ".csproj")
				return true;

			for (const auto& component : path)
			{
				std::string name = PathToUTF8(component);
				std::transform(name.begin(), name.end(), name.begin(),
					[](unsigned char character)
					{
						return static_cast<char>(std::tolower(character));
					});
				if (name == "obj" || name == "library")
					return true;
			}
			return false;
		}

		bool ReadUtf8File(const std::filesystem::path& path, uint64_t maximumSize,
			std::string& contents)
		{
			std::vector<uint8_t> bytes;
			if (!ReadWholeFile(path, bytes) || bytes.size() > maximumSize
				|| std::find(bytes.begin(), bytes.end(), uint8_t{ 0 }) != bytes.end())
				return false;
			contents.assign(bytes.begin(), bytes.end());
			return true;
		}

		bool ValidateScriptAssetMap(const std::filesystem::path& path,
			const std::unordered_set<uint64_t>& manifestHandles,
			std::string& errorMessage)
		{
			try
			{
				std::string json;
				if (!ReadUtf8File(path, kMaximumScriptManifestSize, json))
				{
					errorMessage = "Could not read Library/ScriptProject/ScriptAssets.json";
					return false;
				}
				const YAML::Node root = YAML::Load(json);
				if (!HasExactFields(root, { "version", "assets" }, {},
					"ScriptAssets.json", errorMessage)
					|| root["version"].as<uint32_t>() != 1
					|| !root["assets"].IsMap())
				{
					if (errorMessage.empty())
						errorMessage = "ScriptAssets.json version/assets are invalid";
					return false;
				}
				std::unordered_set<std::string> paths;
				std::unordered_set<uint64_t> handles;
				for (const auto& pair : root["assets"])
				{
					const std::string pathText = pair.first.as<std::string>();
					const std::filesystem::path sourcePath = UTF8ToPath(pathText);
					std::string extension = PathToUTF8(sourcePath.extension());
					std::transform(extension.begin(), extension.end(), extension.begin(),
						[](unsigned char value)
						{
							return static_cast<char>(std::tolower(value));
						});
					const uint64_t handle = pair.second.as<uint64_t>();
					if (!IsSafeRelativePayloadPath(sourcePath) || extension != ".cs"
						|| handle == 0 || handle == kManagedPayloadHandle
						|| !paths.emplace(PathToUTF8(sourcePath.lexically_normal())).second
						|| !handles.emplace(handle).second)
					{
						errorMessage = "ScriptAssets.json contains an invalid path or handle";
						return false;
					}
				}
				// ScriptAssets maps every compiled C# source file, including helper
				// classes. The generated manifest only contains mountable behaviours.
				// Every behaviour still needs its source mapping; unused helper handles
				// must not become script types or bypass the scene-reference checks.
				for (const uint64_t handle : manifestHandles)
				{
					if (handles.find(handle) == handles.end())
					{
						errorMessage = "ScriptAssets.json is missing a generated manifest handle";
						return false;
					}
				}
				return true;
			}
			catch (const std::exception& error)
			{
				errorMessage = std::string("Invalid ScriptAssets.json: ") + error.what();
				return false;
			}
		}

		bool LoadProjectManagedPayload(const Project& project,
			ManagedPackagePayload& payload, std::string& errorMessage)
		{
			try
			{
				const std::filesystem::path library = project.GetLibraryPath();
				const std::filesystem::path assemblies =
					library / "ScriptAssemblies";
				const std::filesystem::path lastGoodPath = assemblies / "last-good.json";
				std::string lastGoodJson;
				if (!ReadUtf8File(lastGoodPath, 1024 * 1024, lastGoodJson))
				{
					errorMessage = "C# scripts require Library/ScriptAssemblies/last-good.json";
					return false;
				}
				const YAML::Node lastGood = YAML::Load(lastGoodJson);
				if (!HasExactFields(lastGood,
					{ "version", "sourceHash", "buildId", "assembly" },
					{ "pdb" }, "last-good.json", errorMessage)
					|| lastGood["version"].as<uint32_t>() != 1)
				{
					if (errorMessage.empty())
						errorMessage = "last-good.json version is not 1";
					return false;
				}
				const std::string sourceHash = lastGood["sourceHash"].as<std::string>();
				const std::string buildID = lastGood["buildId"].as<std::string>();
				if (!IsLowerHex(sourceHash, 16) || !IsSafeBuildID(buildID))
				{
					errorMessage = "last-good.json sourceHash or buildId is invalid";
					return false;
				}

				const std::filesystem::path rawRelativeAssembly = UTF8ToPath(
					lastGood["assembly"].as<std::string>());
				const std::filesystem::path relativeAssembly =
					rawRelativeAssembly.lexically_normal();
				const std::filesystem::path expectedAssembly =
					std::filesystem::path("Build") / buildID / "Assembly-CSharp.dll";
				if (!IsSafeRelativePayloadPath(rawRelativeAssembly)
					|| relativeAssembly != expectedAssembly)
				{
					errorMessage = "last-good.json assembly path is not the selected immutable build";
					return false;
				}
				const std::filesystem::path assemblyPath =
					AbsoluteLexical(assemblies / relativeAssembly);
				if (!IsWithinOrEqual(assemblies, assemblyPath)
					|| !ReadWholeFile(assemblyPath, payload.Assembly)
					|| payload.Assembly.empty())
				{
					errorMessage = "Could not read the selected Assembly-CSharp.dll";
					return false;
				}

				payload.Pdb.clear();
				if (lastGood["pdb"])
				{
					const std::filesystem::path rawRelativePdb = UTF8ToPath(
						lastGood["pdb"].as<std::string>());
					const std::filesystem::path relativePdb =
						rawRelativePdb.lexically_normal();
					const std::filesystem::path expectedPdb =
						std::filesystem::path("Build") / buildID / "Assembly-CSharp.pdb";
					const std::filesystem::path pdbPath =
						AbsoluteLexical(assemblies / relativePdb);
					if (!IsSafeRelativePayloadPath(rawRelativePdb)
						|| relativePdb != expectedPdb
						|| !IsWithinOrEqual(assemblies, pdbPath)
						|| !ReadWholeFile(pdbPath, payload.Pdb))
					{
						errorMessage = "Could not read the selected Assembly-CSharp.pdb";
						return false;
					}
				}

				payload.NativeApiVersion = Scripting::NativeApiVersion;
				payload.ManagedApiVersion = Scripting::ManagedApiVersion;
				payload.ScriptManifestVersion = Scripting::ScriptManifestVersion;
				payload.TargetFramework = kManagedTargetFramework;
				payload.RuntimeIdentifier = kManagedRuntimeIdentifier;
				payload.BuildID = buildID;
				payload.AssemblySHA256 = ComputeSHA256(payload.Assembly);
				if (!ExtractEmbeddedScriptManifest(payload.Assembly,
					payload.ScriptManifestJson, errorMessage))
					return false;

				std::unordered_set<uint64_t> manifestHandles;
				if (!ValidateScriptManifest(payload.ScriptManifestJson,
					manifestHandles, errorMessage)
					|| !ValidateScriptAssetMap(library / "ScriptProject"
						/ "ScriptAssets.json", manifestHandles, errorMessage))
					return false;
				return ValidateManagedPackagePayload(payload, nullptr, errorMessage);
			}
			catch (const std::exception& error)
			{
				errorMessage = std::string("Could not load last-good managed payload: ")
					+ error.what();
				return false;
			}
		}

		bool ValidateCookAssetReference(AssetDatabase& database,
			const std::filesystem::path& assetDirectory,
			const SerializedAssetReference& reference,
			const std::filesystem::path& scenePath, bool& hasCSharpScripts,
			std::unordered_set<uint64_t>& scriptHandles,
			std::unordered_set<uint64_t>& runtimeDependencies,
			std::string& errorMessage)
		{
			const uint64_t rawHandle = static_cast<uint64_t>(reference.Handle);
			if (reference.Kind == SerializedAssetReferenceKind::CSharpScript)
				hasCSharpScripts = true;
			if (rawHandle == 0)
			{
				// Font=0 was the historical default for TextRenderer/UIText. Runtime
				// treats it as Legacy Runtime, so Cook must include that same built-in
				// dependency for old scenes instead of producing an editor-only result.
				if (reference.Kind == SerializedAssetReferenceKind::Font)
					runtimeDependencies.emplace(static_cast<uint64_t>(
						GetDefaultRuntimeFontHandle()));
				if (!reference.Required)
					return true;
				errorMessage = "Scene '" + PathToUTF8(scenePath) + "' property "
					+ reference.PropertyPath + " requires a nonzero AssetHandle";
				return false;
			}
			if (rawHandle == kManagedPayloadHandle || rawHandle == ModulePackage::Handle
				|| rawHandle == kPhysics3DSettingsHandle)
			{
				errorMessage = "Scene '" + PathToUTF8(scenePath) + "' property "
					+ reference.PropertyPath + " uses the reserved managed-payload handle";
				return false;
			}
			if (FindBuiltInSpriteAsset(reference.Handle))
			{
				if ((reference.ExpectedType != AssetType::None
						&& reference.ExpectedType != AssetType::Texture2D)
					|| reference.Kind == SerializedAssetReferenceKind::CSharpScript)
				{
					errorMessage = "Scene '" + PathToUTF8(scenePath) + "' property "
						+ reference.PropertyPath + " uses an engine Sprite where a different "
							"asset type is required";
					return false;
				}
				runtimeDependencies.emplace(rawHandle);
				return true;
			}
			if (FindBuiltInFontAsset(reference.Handle))
			{
				if ((reference.ExpectedType != AssetType::None
						&& reference.ExpectedType != AssetType::Font)
					|| reference.Kind == SerializedAssetReferenceKind::CSharpScript)
				{
					errorMessage = "Scene '" + PathToUTF8(scenePath) + "' property "
						+ reference.PropertyPath + " uses an engine Font where a different "
							"asset type is required";
					return false;
				}
				runtimeDependencies.emplace(rawHandle);
				return true;
			}

			AssetMetadata metadata;
			AssetSubAsset subAsset;
			bool isSubAsset = false;
			if (const std::optional<AssetMetadata> direct =
				database.GetMetadataSnapshot(reference.Handle))
				metadata = *direct;
			else
				isSubAsset = database.GetSubAssetSnapshot(reference.Handle,
					metadata, subAsset);
			const AssetType effectiveType = isSubAsset ? subAsset.Type : metadata.Type;
			bool current = static_cast<bool>(metadata)
				&& effectiveType != AssetType::None && !metadata.IsMissing;
			if (current && reference.ExpectedType != AssetType::None)
				current = effectiveType == reference.ExpectedType;
			if (current)
			{
				const std::optional<AssetMetadata> pathMetadata =
					database.GetMetadataSnapshot(metadata.FilePath);
				current = pathMetadata && pathMetadata->Handle == metadata.Handle
					&& pathMetadata->Type == metadata.Type && !pathMetadata->IsMissing;
			}
			if (!current)
			{
				const std::string expected = reference.ExpectedType == AssetType::None
					? "runtime asset"
					: std::string(AssetTypeToString(reference.ExpectedType)) + " asset";
				errorMessage = "Scene '" + PathToUTF8(scenePath) + "' property "
					+ reference.PropertyPath
					+ " references a missing or incorrectly typed " + expected + " "
					+ std::to_string(rawHandle);
				return false;
			}

			if (reference.Kind == SerializedAssetReferenceKind::ScriptField
				&& (metadata.Type == AssetType::CSharpScript
					|| IsAuthoringOnlyCookPath(metadata.FilePath)))
			{
				errorMessage = "Scene '" + PathToUTF8(scenePath) + "' property "
					+ reference.PropertyPath + " references authoring-only asset "
					+ std::to_string(rawHandle) + " ("
					+ AssetTypeToString(metadata.Type) + ")";
				return false;
			}

			const std::filesystem::path source =
				(assetDirectory / metadata.FilePath).lexically_normal();
			std::error_code fileError;
			if (source.empty() || !std::filesystem::is_regular_file(source, fileError)
				|| fileError)
			{
				errorMessage = "Scene '" + PathToUTF8(scenePath) + "' property "
					+ reference.PropertyPath + " references asset "
					+ std::to_string(rawHandle) + " whose source file is missing";
				return false;
			}
			if (reference.Kind == SerializedAssetReferenceKind::CSharpScript)
				scriptHandles.emplace(rawHandle);
			else
				runtimeDependencies.emplace(rawHandle);
			return true;
		}

        struct SceneReferenceRule
        {
            std::string ID, Name;
            std::vector<std::string> FormerNames, TargetTypes;
            bool Required;
        };

        struct SceneReferenceSchema
        {
            std::unordered_map<uint64_t, std::string> ClassNames;
            std::unordered_map<uint64_t, std::vector<SceneReferenceRule>> Fields;

            explicit SceneReferenceSchema(const YAML::Node& manifest)
            {
                for (const auto& script : manifest["scripts"])
                {
                    const auto handle = script["assetHandle"].as<uint64_t>();
                    ClassNames.emplace(handle, script["typeName"].as<std::string>());
                    for (const auto& field : script["fields"])
                    {
                        if (!field["referenceRequired"]) continue;
                        Fields[handle].push_back({
                            field["id"].as<std::string>(), field["name"].as<std::string>(),
                            field["formerNames"].as<std::vector<std::string>>(),
                            field["referenceScripts"].as<std::vector<std::string>>(),
                            field["referenceRequired"].as<bool>() });
                    }
                }
            }

            bool Validate(const YAML::Node& scene, const std::filesystem::path& path) const
            {
                std::unordered_map<uint64_t, YAML::Node> entities;
                for (const auto& entity : scene["Entities"])
                    entities.emplace(entity["Entity"].as<uint64_t>(), entity);
                for (const auto& entity : scene["Entities"])
                {
                    if (!entity["CSharpScripts"]) continue;
                    for (const auto& script : entity["CSharpScripts"]["Scripts"])
                    {
                        const auto rules = Fields.find(script["ScriptHandle"].as<uint64_t>());
                        if (rules == Fields.end()) continue;
                        for (const auto& rule : rules->second)
                        {
                            uint64_t value = 0;
                            for (const auto& field : script["Fields"])
                            {
                                if (field["Type"].as<std::string>() != "Entity") continue;
                                if (field["FieldID"].as<std::string>() == rule.ID)
                                {
                                    value = field["Value"].as<uint64_t>();
                                    break;
                                }
                                const auto name = field["Name"].as<std::string>();
                                if (name == rule.Name || std::find(rule.FormerNames.begin(),
                                    rule.FormerNames.end(), name) != rule.FormerNames.end())
                                    value = field["Value"].as<uint64_t>();
                            }
                            if (!value && !rule.Required) continue;
                            const auto target = entities.find(value);
                            std::string reason;
                            if (!value) reason = "required target is unassigned";
                            else if (target == entities.end()) reason = "missing entity " + std::to_string(value);
                            else if (!rule.TargetTypes.empty())
                            {
                                bool matched = false;
                                if (target->second["CSharpScripts"])
                                    for (const auto& attachment : target->second["CSharpScripts"]["Scripts"])
                                    {
                                        const auto type = ClassNames.find(attachment["ScriptHandle"].as<uint64_t>());
                                        if (type != ClassNames.end() && std::find(rule.TargetTypes.begin(),
                                            rule.TargetTypes.end(), type->second) != rule.TargetTypes.end()) matched = true;
                                    }
                                if (!matched)
                                {
                                    reason = target->second["Tag"]["Tag"].as<std::string>() + " requires one of:";
                                    for (const auto& type : rule.TargetTypes) reason += " " + type;
                                }
                            }
                            if (!reason.empty())
                            {
                                TC_Core_Error("{0} -> {1} -> {2}.{3}: {4}", PathToUTF8(path),
                                    entity["Tag"]["Tag"].as<std::string>(), ClassNames.at(rules->first), rule.Name, reason);
                                return false;
                            }
                        }
                    }
                }
                return true;
            }
        };

		bool PrepareSceneBytesForCook(AssetDatabase& database,
			const std::filesystem::path& assetDirectory,
			const std::filesystem::path& scenePath, std::vector<uint8_t>& bytes,
			bool& hasCSharpScripts,
			std::unordered_set<uint64_t>& scriptHandles,
			std::unordered_set<uint64_t>& runtimeDependencies,
			std::string& sourceSHA256, std::string& errorMessage)
		{
			bytes.clear();
			sourceSHA256.clear();
			std::vector<uint8_t> sourceBytes;
			if (!ReadWholeFile(scenePath, sourceBytes))
			{
				errorMessage = "Could not read scene '" + PathToUTF8(scenePath) + "'";
				return false;
			}
			sourceSHA256 = ComputeSHA256(sourceBytes);
			if (!SceneSerializer::ValidateCurrentFormat(sourceBytes, scenePath))
			{
				errorMessage = "Scene '" + PathToUTF8(scenePath) +
					"' does not conform to the complete current scene schema";
				return false;
			}
			try
			{
				auto resolvedScene = CreateRef<Scene>();
				bool prefabsChanged = false;
				std::string serialized;
				if (!SceneArchiveCodec::Decode(sourceBytes, resolvedScene, scenePath, false)
					|| !PrefabLinkedInstance::RefreshAll(resolvedScene, prefabsChanged, errorMessage, false)
					|| !SceneArchiveCodec::Encode(resolvedScene, serialized, errorMessage)) return false;
				std::istringstream input(std::move(serialized));
				YAML::Node root = YAML::Load(input);
				// Schema 9 is read-only migration input. Every newly emitted scene,
				// including the normalized copy stored in tcpak v5, uses schema 10.
				root["SchemaVersion"] = SceneSerializer::CurrentSchemaVersion;
				if (!AssetReferenceVisitor::VisitScene(root,
					[&](const SerializedAssetReference& reference)
					{
						return ValidateCookAssetReference(database, assetDirectory,
							reference, scenePath, hasCSharpScripts, scriptHandles,
							runtimeDependencies, errorMessage);
					}, errorMessage))
					return false;

				YAML::Emitter output;
				output << root;
				if (!output.good())
				{
					errorMessage = "Could not emit cooked scene '" + PathToUTF8(scenePath) +
						"': " + output.GetLastError();
					return false;
				}
				const std::string cooked = output.c_str();
				bytes.assign(cooked.begin(), cooked.end());
				return true;
			}
			catch (const std::exception& error)
			{
				errorMessage = "Could not prepare scene '" + PathToUTF8(scenePath) +
					"' for cooking: " + error.what();
				return false;
			}
		}

		bool PreparePrefabBytesForCook(AssetDatabase& database,
			const std::filesystem::path& assetDirectory,
			const std::filesystem::path& prefabPath, std::vector<uint8_t>& bytes,
			bool& hasCSharpScripts,
			std::unordered_set<uint64_t>& scriptHandles,
			std::unordered_set<uint64_t>& runtimeDependencies,
			std::string& sourceSHA256, std::string& errorMessage)
		{
			bytes.clear();
			sourceSHA256.clear();
			if (!ReadWholeFile(prefabPath, bytes))
			{
				errorMessage = "Could not read Prefab '" + PathToUTF8(prefabPath) + "'";
				return false;
			}
			sourceSHA256 = ComputeSHA256(bytes);
			if (!PrefabArchiveCodec::ValidateCurrentFormat(bytes, prefabPath))
			{
				errorMessage = "Prefab '" + PathToUTF8(prefabPath)
					+ "' does not conform to the complete Prefab schema";
				return false;
			}
			try
			{
				PrefabArchive resolved;
				std::string serialized;
				if (!PrefabArchiveCodec::Load(prefabPath, resolved, errorMessage)
					|| !PrefabArchiveCodec::Encode(resolved, serialized, errorMessage)) return false;
				bytes.assign(serialized.begin(), serialized.end());
				const YAML::Node root = YAML::Load(serialized);
				if (!AssetReferenceVisitor::VisitPrefab(root,
					[&](const SerializedAssetReference& reference)
					{
						return ValidateCookAssetReference(database, assetDirectory,
							reference, prefabPath, hasCSharpScripts, scriptHandles,
							runtimeDependencies, errorMessage);
					}, errorMessage))
					return false;
				return true;
			}
			catch (const std::exception& exception)
			{
				errorMessage = "Could not prepare Prefab '" + PathToUTF8(prefabPath)
					+ "' for cooking: " + exception.what();
				return false;
			}
		}

		void RemoveTemporaryFile(const std::filesystem::path& path)
		{
			if (path.empty())
				return;
			std::error_code ignored;
			std::filesystem::remove(path, ignored);
		}

	}

	bool AssetManager::CookToPackage(const std::filesystem::path& packagePath)
	{
		if (m_UsesProjectConfiguration)
		{
			const Ref<Project> project = m_AuthoringProject.lock();
			if (!project)
			{
				TC_Core_Error("Cannot cook because the active Project is no longer available");
				return false;
			}
			return CookToPackage(packagePath,
				project->GetBuildSettings().EntrySceneHandle);
		}
		return CookToPackage(packagePath, AssetHandle(0));
	}

	bool AssetManager::CookToPackage(const std::filesystem::path& packagePath,
		AssetHandle startSceneHandle, std::vector<std::string>* inclusionReport)
	{
		if (inclusionReport) inclusionReport->clear();
		if (!m_RegistryInitialized || IsCookedPackageMounted() || packagePath.empty())
			return false;
		const std::filesystem::path assetDirectory = m_Registry.GetAssetDirectory();
		if (IsWithinOrEqual(assetDirectory, packagePath))
		{
			TC_Core_Error("Cooked package must be written outside Assets: {0}", PathToUTF8(packagePath));
			return false;
		}
		if (!Refresh() || !m_Database.EnsureAllDependenciesVerified())
			return false;
		Physics2DSettings packagePhysicsSettings;
		Physics3DProjectSettings packagePhysics3DSettings;
		bool hasProjectPhysics3DSettings = false;
		std::vector<uint8_t> modulePayload;
		if (const Ref<Project> project = m_AuthoringProject.lock())
		{
			std::string moduleError;
			if (!ModuleSystem::Get().LoadProjectModules(project->GetProjectDirectory(),
				moduleError, true, ModuleSystem::Get().GetHostKind()) || !ModulePackage::Build(project->GetProjectDirectory(), modulePayload, moduleError))
			{ TC_Core_Error("Module cook failed: {0}", moduleError); return false; }
		}
		PlayerSettings packagePlayerSettings;
		std::vector<AssetHandle> packageBuildScenes;
		if (m_UsesProjectConfiguration)
		{
			const Ref<Project> project = m_AuthoringProject.lock();
			if (!project)
			{
				TC_Core_Error("Cannot cook because the active Project is no longer available");
				return false;
			}
			const BuildSettings& build = project->GetBuildSettings();
			if (static_cast<uint64_t>(build.EntrySceneHandle) == 0)
			{
				TC_Core_Error("A project cook requires a nonzero BuildSettings.EntrySceneHandle");
				return false;
			}
			if (startSceneHandle != build.EntrySceneHandle)
			{
				TC_Core_Error("Explicit cook entry scene {0} does not match BuildSettings.EntrySceneHandle {1}",
					static_cast<uint64_t>(startSceneHandle),
					static_cast<uint64_t>(build.EntrySceneHandle));
				return false;
			}

			packageBuildScenes.reserve(build.Scenes.size());
			for (std::size_t index = 0; index < build.Scenes.size(); ++index)
			{
				const BuildSceneSettings& scene = build.Scenes[index];
				if (!scene.Enabled)
					continue;
				const std::optional<AssetMetadata> metadata =
					m_Database.GetMetadataSnapshot(scene.Handle);
				if (static_cast<uint64_t>(scene.Handle) == 0 || !metadata
					|| !IsCurrentAsset(m_Database, *metadata, AssetType::Scene))
				{
					TC_Core_Error("BuildSettings.Scenes[{0}] must identify a live Scene asset: {1}",
						index, static_cast<uint64_t>(scene.Handle));
					return false;
				}
				packageBuildScenes.push_back(scene.Handle);
			}
			if (std::find(packageBuildScenes.begin(), packageBuildScenes.end(),
				startSceneHandle) == packageBuildScenes.end())
			{
				TC_Core_Error("BuildSettings.EntrySceneHandle must identify an enabled build scene");
				return false;
			}
			packagePhysicsSettings = project->GetSettings().Physics2D;
			packagePhysics3DSettings = project->GetSettings().Physics3D;
			hasProjectPhysics3DSettings = true;
			packagePlayerSettings = project->GetPlayerSettings();
			std::string playerSettingsError;
			if (!NormalizeAndValidatePlayerSettings(packagePlayerSettings,
				playerSettingsError))
			{
				TC_Core_Error("Cannot cook invalid PlayerSettings: {0}",
					playerSettingsError);
				return false;
			}
			if (static_cast<uint64_t>(packagePlayerSettings.Icon) != 0)
			{
				const std::optional<AssetMetadata> icon =
					m_Database.GetMetadataSnapshot(packagePlayerSettings.Icon);
				if (!FindBuiltInSpriteAsset(packagePlayerSettings.Icon)
					&& (!icon || !IsCurrentAsset(m_Database, *icon, AssetType::Texture2D)))
				{
					TC_Core_Error("PlayerSettings.Icon must identify a live Texture2D asset: {0}",
						static_cast<uint64_t>(packagePlayerSettings.Icon));
					return false;
				}
			}
		}
		else if (static_cast<uint64_t>(startSceneHandle) != 0)
			packageBuildScenes.push_back(startSceneHandle);
		if (!IsSymmetricCollisionMatrix(packagePhysicsSettings))
		{
			TC_Core_Error("Cannot cook an asymmetric Physics2D collision matrix");
			return false;
		}
		if (hasProjectPhysics3DSettings)
		{
			for (size_t a = 0; a < packagePhysics3DSettings.CollisionMasks.size(); ++a)
			{
				for (size_t b = a; b < packagePhysics3DSettings.CollisionMasks.size(); ++b)
				{
					const bool ab = (packagePhysics3DSettings.CollisionMasks[a] & (1u << b)) != 0;
					const bool ba = (packagePhysics3DSettings.CollisionMasks[b] & (1u << a)) != 0;
					if (ab != ba)
					{
						TC_Core_Error("Cannot cook an asymmetric Physics3D collision matrix");
						return false;
					}
				}
			}
		}
		if (static_cast<uint64_t>(startSceneHandle) != 0)
		{
			const std::optional<AssetMetadata> startScene =
				m_Database.GetMetadataSnapshot(startSceneHandle);
			if (!startScene
				|| !IsCurrentAsset(m_Database, *startScene, AssetType::Scene))
			{
				TC_Core_Error("Cook start scene {0} is missing or is not a Scene asset",
					static_cast<uint64_t>(startSceneHandle));
				return false;
			}
		}

		struct SourceEntry
		{
			uint64_t RawHandle = 0;
			uint16_t RawType = 0;
			uint16_t Flags = 0;
			uint32_t Reserved = 0;
			std::filesystem::path Path;
			std::vector<uint8_t> CookedBytes;
			bool HasCookedBytes = false;
			uint64_t Offset = 0;
			uint64_t Size = 0;
			std::array<uint8_t, 32> SHA256Digest{};
		};

		const std::vector<AssetMetadata> registryAssets =
			m_Database.GetAllMetadataSnapshots();
		std::vector<SourceEntry> entries;
		entries.reserve(registryAssets.size() + 1);
		bool hasCSharpScripts = false;
		std::unordered_set<uint64_t> referencedScriptHandles;
		std::deque<AssetHandle> pendingAssets;
		std::unordered_set<uint64_t> queuedAssets;
        struct Inclusion { uint64_t Parent; const char* Reason; };
        std::unordered_map<uint64_t, Inclusion> inclusions;
        auto enqueueAsset = [&](AssetHandle handle, uint64_t parent, const char* reason)
		{
			const uint64_t rawHandle = static_cast<uint64_t>(handle);
			if (rawHandle != 0 && queuedAssets.emplace(rawHandle).second)
            {
                pendingAssets.push_back(handle);
                if (inclusionReport) inclusions.emplace(rawHandle, Inclusion{parent, reason});
            }
		};
		for (AssetHandle scene : packageBuildScenes)
			enqueueAsset(scene, 0, "Build scene");
		enqueueAsset(packagePlayerSettings.Icon, 0, "Player icon");
		// Assets marked AlwaysPackage are explicit roots of the closure.
		for (const AssetMetadata& metadata : registryAssets)
		{
			// Generated action wrappers reference handles directly, including script-only maps.
			if (metadata.Type == AssetType::InputActions && !metadata.IsMissing && !IsAuthoringOnlyCookPath(metadata.FilePath))
				enqueueAsset(metadata.Handle, 0, "Script input actions");
			if (!IsAlwaysPackaged(metadata.ImportSettings))
				continue;
			if (metadata.IsMissing || metadata.Type == AssetType::None
				|| metadata.Type == AssetType::CSharpScript
				|| IsAuthoringOnlyCookPath(metadata.FilePath))
			{
				TC_Core_Error("AlwaysPackage asset {0} ('{1}') is missing or cannot ship",
					static_cast<uint64_t>(metadata.Handle), PathToUTF8(metadata.FilePath));
				return false;
			}
			enqueueAsset(metadata.Handle, 0, "AlwaysPackage");
			for (const AssetSubAsset& child : metadata.SubAssets)
				enqueueAsset(child.Handle, static_cast<uint64_t>(metadata.Handle), "Sprite slice");
		}
		// Standalone AssetManager users have no build-scene graph. Preserve that
		// authoring utility mode by treating its current runtime assets as roots;
		// project cooks always use the strict enabled-scene dependency closure.
		if (packageBuildScenes.empty() && !m_UsesProjectConfiguration)
		{
			for (const AssetMetadata& metadata : registryAssets)
			{
				if (metadata.Type != AssetType::None
					&& metadata.Type != AssetType::CSharpScript && !metadata.IsMissing
					&& !IsAuthoringOnlyCookPath(metadata.FilePath))
					enqueueAsset(metadata.Handle, 0, "Standalone cook");
			}
		}

		const uint64_t cookGraphRevision =
			m_Database.GetDependencySnapshot(AssetHandle(0)).Revision;
		struct CookObservation
		{
			AssetHandle Handle = AssetHandle(0);
			AssetDependencySnapshot Dependencies;
			AssetMetadata Metadata;
			std::filesystem::path SourcePath;
			std::string SourceSHA256;
			bool IsSubAsset = false;
			AssetSubAsset SubAsset;
			AssetDependencySnapshot OwnerDependencies;
		};
		std::vector<CookObservation> observations;
		observations.reserve(queuedAssets.size());
		struct BuiltInCookObservation
		{
			AssetHandle Handle = AssetHandle(0);
			std::filesystem::path SourcePath;
			std::string SourceSHA256;
		};
		std::vector<BuiltInCookObservation> builtInObservations;

		const auto sameSubAsset = [](const AssetSubAsset& left,
			const AssetSubAsset& right)
		{
			return left.Handle == right.Handle
				&& left.PersistentID == right.PersistentID
				&& left.Name == right.Name && left.Type == right.Type
				&& left.Sprite == right.Sprite;
		};
		const auto sameMetadata = [&sameSubAsset](const AssetMetadata& left,
			const AssetMetadata& right)
		{
			if (left.Handle != right.Handle || left.Type != right.Type
				|| left.FilePath != right.FilePath
				|| left.ImportSettings != right.ImportSettings
				|| left.IsMissing != right.IsMissing
				|| left.SubAssets.size() != right.SubAssets.size())
				return false;
			for (size_t index = 0; index < left.SubAssets.size(); ++index)
			{
				if (!sameSubAsset(left.SubAssets[index], right.SubAssets[index]))
					return false;
			}
			return true;
		};
		const auto sameDependencySnapshot =
			[](const AssetDependencySnapshot& left,
				const AssetDependencySnapshot& right)
		{
			return left.Revision == right.Revision
				&& left.Dependencies == right.Dependencies
				&& left.ArtifactDependencies == right.ArtifactDependencies
				&& left.SourceSHA256 == right.SourceSHA256;
		};

		while (!pendingAssets.empty())
		{
			const AssetHandle handle = pendingAssets.front();
			pendingAssets.pop_front();
			const uint64_t rawHandle = static_cast<uint64_t>(handle);
			if (rawHandle == kManagedPayloadHandle || rawHandle == ModulePackage::Handle
				|| rawHandle == kPhysics3DSettingsHandle)
			{
				TC_Core_Error("AssetHandle is reserved by tcpak special payloads");
				return false;
			}
			if (FindBuiltInSpriteAsset(handle))
			{
				const std::filesystem::path source = GetBuiltInSpriteAssetPath(handle);
				std::vector<uint8_t> sourceBytes;
				if (source.empty() || !ReadWholeFile(source, sourceBytes))
				{
					TC_Core_Error("Cannot cook missing engine Sprite {0} ('{1}')",
						rawHandle, PathToUTF8(source));
					return false;
				}
				const std::string sourceSHA256 = ComputeSHA256(sourceBytes);
				SourceEntry entry;
				entry.RawHandle = rawHandle;
				entry.RawType = static_cast<uint16_t>(AssetType::Texture2D);
				AssetImportSettings settings = {
					{ "compression", "RGBA8" },
					{ "generateMipmaps", "false" },
					{ "sRGB", "true" }
				};
				std::string textureError;
				if (!BuildTextureArtifact(sourceBytes, settings, "windows-x64",
					entry.CookedBytes, textureError))
				{
					TC_Core_Error("Cannot cook engine Sprite {0}: {1}",
						rawHandle, textureError);
					return false;
				}
				std::string currentSHA256;
				if (!ComputeFileSHA256String(source, currentSHA256)
					|| currentSHA256 != sourceSHA256)
				{
					TC_Core_Error("Engine Sprite {0} changed while cooking; retry Cook",
						rawHandle);
					return false;
				}
				entry.HasCookedBytes = true;
				entry.Size = static_cast<uint64_t>(entry.CookedBytes.size());
				entries.push_back(std::move(entry));
				builtInObservations.push_back({ handle, source, sourceSHA256 });
				continue;
			}
			if (FindBuiltInFontAsset(handle))
			{
				const std::filesystem::path source = GetBuiltInFontAssetPath(handle);
				std::vector<uint8_t> sourceBytes;
				if (source.empty() || !ReadWholeFile(source, sourceBytes))
				{
					TC_Core_Error("Cannot cook missing engine Font {0} ('{1}')",
						rawHandle, PathToUTF8(source));
					return false;
				}
				const std::string sourceSHA256 = ComputeSHA256(sourceBytes);
				std::string currentSHA256;
				if (!ComputeFileSHA256String(source, currentSHA256)
					|| currentSHA256 != sourceSHA256)
				{
					TC_Core_Error("Engine Font {0} changed while cooking; retry Cook",
						rawHandle);
					return false;
				}
				SourceEntry entry;
				entry.RawHandle = rawHandle;
				entry.RawType = static_cast<uint16_t>(AssetType::Font);
				entry.CookedBytes = std::move(sourceBytes);
				entry.HasCookedBytes = true;
				entry.Size = static_cast<uint64_t>(entry.CookedBytes.size());
				entries.push_back(std::move(entry));
				builtInObservations.push_back({ handle, source, sourceSHA256 });
				continue;
			}

			// Every logical asset, including a Sprite slice, owns a graph node.
			// Capture that node before resolving its storage owner so the exact
			// dependency closure is queued from one Cook-wide graph epoch.
			const AssetDependencySnapshot dependencySnapshot =
				m_Database.GetDependencySnapshot(handle);
			if (dependencySnapshot.Revision != cookGraphRevision)
			{
				TC_Core_Error("Asset dependency graph changed while collecting Cook asset {0}; retry Cook",
					rawHandle);
				return false;
			}

			AssetMetadata slicedOwner;
			AssetSubAsset slicedSprite;
			if (m_Database.GetSubAssetSnapshot(handle, slicedOwner, slicedSprite))
			{
				for (AssetHandle dependency : dependencySnapshot.Dependencies)
					enqueueAsset(dependency, rawHandle, "Dependency");

                const bool rigChild=slicedOwner.Type==AssetType::Mesh
                    && (slicedSprite.Type==AssetType::Skeleton || slicedSprite.Type==AssetType::SkeletalClip);
                if(rigChild)enqueueAsset(slicedOwner.Handle,rawHandle,"Skeletal asset owner");
				if (slicedOwner.IsMissing
					|| static_cast<uint64_t>(slicedOwner.Handle) == 0
					|| static_cast<uint64_t>(slicedOwner.Handle)
						== kManagedPayloadHandle
					|| slicedSprite.Handle != handle
                    || (!rigChild && (slicedOwner.Type!=AssetType::Texture2D || slicedSprite.Type!=AssetType::Texture2D
                        || !slicedSprite.Sprite.Width || !slicedSprite.Sprite.Height)))
				{
					TC_Core_Error("Cook Sprite sub-asset {0} is invalid", rawHandle);
					return false;
				}
				const AssetHandle ownerHandle = slicedOwner.Handle;
				const AssetDependencySnapshot ownerDependencySnapshot =
					m_Database.GetDependencySnapshot(ownerHandle);
				if (ownerDependencySnapshot.Revision != cookGraphRevision)
				{
					TC_Core_Error("Sprite atlas dependency graph changed while cooking sub-asset {0}; retry Cook",
						rawHandle);
					return false;
				}
				for (AssetHandle dependency : ownerDependencySnapshot.Dependencies)
					enqueueAsset(dependency, rawHandle, "Dependency");

				const std::optional<AssetMetadata> ownerByPath =
					m_Database.GetMetadataSnapshot(slicedOwner.FilePath);
				if (!ownerByPath || !sameMetadata(*ownerByPath, slicedOwner))
				{
					TC_Core_Error("Sprite atlas metadata is stale while cooking sub-asset {0}",
						rawHandle);
					return false;
				}
				const std::filesystem::path source =
					(assetDirectory / slicedOwner.FilePath).lexically_normal();
				std::error_code sourceError;
				if (source.empty()
					|| !std::filesystem::is_regular_file(source, sourceError)
					|| sourceError)
				{
					TC_Core_Error("Cannot cook missing Sprite atlas {0} ('{1}')",
						static_cast<uint64_t>(ownerHandle),
						PathToUTF8(slicedOwner.FilePath));
					return false;
				}

				AssetLoadOptions importOptions;
				importOptions.Platform = "windows-x64";
				importOptions.Backend = RendererAPI::GetAPI() == RendererAPI::API::Vulkan ? "vulkan" : "opengl";
				// Cook observes authoring metadata; it must never publish importer
				// side effects halfway through a package transaction.
				importOptions.DeferMetadataCommit = true;
				AssetLoadResult imported = m_Database.LoadArtifact(ownerHandle,
					std::move(importOptions));
				if (!imported.Succeeded())
				{
					TC_Core_Error("Cannot import Sprite atlas {0} while cooking: {1}",
						static_cast<uint64_t>(ownerHandle), imported.Error);
					return false;
				}
				if (imported.Artifact.Handle != ownerHandle
					|| imported.Artifact.Type != slicedOwner.Type
					|| imported.Artifact.SourceSHA256.empty()
					|| (!ownerDependencySnapshot.SourceSHA256.empty()
						&& imported.Artifact.SourceSHA256
							!= ownerDependencySnapshot.SourceSHA256))
				{
					TC_Core_Error("Imported Sprite atlas {0} does not match its pinned Cook snapshot",
						static_cast<uint64_t>(ownerHandle));
					return false;
				}
				const auto importedSlice = std::find_if(
					imported.Artifact.SubAssets.begin(),
					imported.Artifact.SubAssets.end(),
					[&slicedSprite](const AssetSubAsset& child)
					{
						return child.PersistentID == slicedSprite.PersistentID;
					});
				if (importedSlice == imported.Artifact.SubAssets.end()
					|| importedSlice->Name != slicedSprite.Name
					|| importedSlice->Type != slicedSprite.Type
					|| importedSlice->Sprite != slicedSprite.Sprite)
				{
					TC_Core_Error("Imported {0} {1} no longer defines pinned sub-asset {2}",
                        rigChild ? "mesh" : "Sprite atlas",
						static_cast<uint64_t>(ownerHandle), rawHandle);
					return false;
				}

				AssetMetadata currentOwner;
				AssetSubAsset currentSlice;
				const std::optional<AssetMetadata> currentOwnerByPath =
					m_Database.GetMetadataSnapshot(slicedOwner.FilePath);
				const AssetDependencySnapshot currentSliceDependencies =
					m_Database.GetDependencySnapshot(handle);
				const AssetDependencySnapshot currentOwnerDependencies =
					m_Database.GetDependencySnapshot(ownerHandle);
				if (!m_Database.GetSubAssetSnapshot(handle, currentOwner, currentSlice)
					|| !sameMetadata(currentOwner, slicedOwner)
					|| !sameSubAsset(currentSlice, slicedSprite)
					|| !currentOwnerByPath
					|| !sameMetadata(*currentOwnerByPath, slicedOwner)
					|| !sameDependencySnapshot(currentSliceDependencies,
						dependencySnapshot)
					|| !sameDependencySnapshot(currentOwnerDependencies,
						ownerDependencySnapshot))
				{
					TC_Core_Error("Sprite sub-asset {0}, its atlas metadata, or dependency graph changed during Cook",
						rawHandle);
					return false;
				}
				std::string currentSourceSHA256;
				if (!ComputeFileSHA256String(source, currentSourceSHA256)
					|| currentSourceSHA256 != imported.Artifact.SourceSHA256)
				{
					TC_Core_Error("Sprite atlas {0} changed while cooking sub-asset {1}; retry Cook",
						static_cast<uint64_t>(ownerHandle), rawHandle);
					return false;
				}

				SourceEntry entry;
				entry.RawHandle = rawHandle;
				entry.RawType = static_cast<uint16_t>(slicedSprite.Type);
                if(rigChild) {
                    entry.CookedBytes={'T','C','R','1'};
                    for(int i=0;i<8;++i)entry.CookedBytes.push_back(uint8_t(uint64_t(ownerHandle)>>(8*i)));
                    entry.CookedBytes.insert(entry.CookedBytes.end(),slicedSprite.Name.begin(),slicedSprite.Name.end());
                } else entry.CookedBytes = BuildCookedSpriteSubAsset(ownerHandle,
					slicedSprite.Sprite, imported.Artifact.Bytes);
				if (entry.CookedBytes.empty())
				{
					TC_Core_Error("Could not build cooked Sprite sub-asset {0}",
						rawHandle);
					return false;
				}
				entry.HasCookedBytes = true;
				entry.Size = static_cast<uint64_t>(entry.CookedBytes.size());
				entries.push_back(std::move(entry));

				CookObservation observation;
				observation.Handle = handle;
				observation.Dependencies = dependencySnapshot;
				observation.Metadata = slicedOwner;
				observation.SourcePath = source;
				observation.SourceSHA256 = imported.Artifact.SourceSHA256;
				observation.IsSubAsset = true;
				observation.SubAsset = slicedSprite;
				observation.OwnerDependencies = ownerDependencySnapshot;
				observations.push_back(std::move(observation));
				continue;
			}

			const std::optional<AssetMetadata> metadataSnapshot =
				m_Database.GetMetadataSnapshot(handle);
			if (!metadataSnapshot || metadataSnapshot->Type == AssetType::None
				|| metadataSnapshot->IsMissing)
			{
				TC_Core_Error("Cook dependency {0} is missing", rawHandle);
				return false;
			}
			const AssetMetadata metadata = *metadataSnapshot;
            if(metadata.Type==AssetType::Mesh) for(const auto& child:metadata.SubAssets)
                if(child.Type==AssetType::Skeleton || child.Type==AssetType::SkeletalClip)
                    enqueueAsset(child.Handle,rawHandle,"Model skeleton or animation");
			if (metadata.Type == AssetType::CSharpScript
				|| IsAuthoringOnlyCookPath(metadata.FilePath))
			{
				TC_Core_Error("Cook dependency {0} is authoring-only", rawHandle);
				return false;
			}
			const std::optional<AssetMetadata> current =
				m_Database.GetMetadataSnapshot(metadata.FilePath);
			if (!current || !sameMetadata(*current, metadata))
			{
				TC_Core_Error("Cook dependency {0} is stale or shadowed", rawHandle);
				return false;
			}
			const bool hasSourceDiscoveredGraph =
				metadata.Type == AssetType::Scene
					|| metadata.Type == AssetType::Prefab
					|| metadata.Type == AssetType::Material;
			if (hasSourceDiscoveredGraph && dependencySnapshot.SourceSHA256.empty())
			{
				TC_Core_Error("Cook dependency graph has no source snapshot for {0} {1}",
					AssetTypeToString(metadata.Type), rawHandle);
				return false;
			}
			// Scene/Prefab ScriptHandle edges are represented by the managed payload
			// and validated separately. Every other logical edge re-enters this queue.
			for (AssetHandle dependency : dependencySnapshot.Dependencies)
			{
				const std::optional<AssetMetadata> dependencyMetadata =
					m_Database.GetMetadataSnapshot(dependency);
				if ((metadata.Type == AssetType::Scene
						|| metadata.Type == AssetType::Prefab)
					&& dependencyMetadata
					&& dependencyMetadata->Type == AssetType::CSharpScript)
					continue;
				enqueueAsset(dependency, rawHandle, "Dependency");
			}
			const std::filesystem::path source =
				(assetDirectory / metadata.FilePath).lexically_normal();
			std::error_code error;
			if (source.empty() || !std::filesystem::is_regular_file(source, error)
				|| error)
			{
				TC_Core_Error("Cannot cook missing asset {0} ('{1}')",
					rawHandle, PathToUTF8(metadata.FilePath));
				return false;
			}
			SourceEntry entry;
			entry.RawHandle = rawHandle;
			entry.RawType = static_cast<uint16_t>(metadata.Type);
			entry.Path = source;
			std::unordered_set<uint64_t> discoveredDependencies;
			std::string cookedSourceSHA256;
			if (metadata.Type == AssetType::Scene)
			{
				std::string sceneError;
				if (!PrepareSceneBytesForCook(m_Database, assetDirectory, source,
					entry.CookedBytes, hasCSharpScripts, referencedScriptHandles,
					discoveredDependencies, cookedSourceSHA256, sceneError))
				{
					TC_Core_Error("Cannot cook scene: {0}", sceneError);
					return false;
				}
				entry.HasCookedBytes = true;
				entry.Size = static_cast<uint64_t>(entry.CookedBytes.size());
			}
			else if (metadata.Type == AssetType::Prefab)
			{
				std::string prefabError;
				if (!PreparePrefabBytesForCook(m_Database, assetDirectory, source,
					entry.CookedBytes, hasCSharpScripts, referencedScriptHandles,
					discoveredDependencies, cookedSourceSHA256, prefabError))
				{
					TC_Core_Error("Cannot cook Prefab: {0}", prefabError);
					return false;
				}
				entry.HasCookedBytes = true;
				entry.Size = static_cast<uint64_t>(entry.CookedBytes.size());
			}
			else
			{
				AssetLoadOptions importOptions;
				importOptions.Platform = "windows-x64";
				// Ship both compiled shader targets so the same package can select
				// Vulkan or fall back to OpenGL on the destination machine. The
				// distinct backend key cannot reuse old single-target shader caches.
				importOptions.Backend = metadata.Type == AssetType::Shader ? "desktop"
					: RendererAPI::GetAPI() == RendererAPI::API::Vulkan ? "vulkan" : "opengl";
				// Cook is a read-only transaction over the pinned authoring snapshot.
				importOptions.DeferMetadataCommit = true;
				AssetLoadResult imported = m_Database.LoadArtifact(handle,
					std::move(importOptions));
				if (!imported.Succeeded())
				{
					TC_Core_Error("Cannot import asset {0} while cooking: {1}",
						rawHandle, imported.Error);
					return false;
				}
				cookedSourceSHA256 = imported.Artifact.SourceSHA256;
				entry.CookedBytes = std::move(imported.Artifact.Bytes);
				// Pixel-sized whole textures ship as a full-image Sprite envelope
				// so the Player sizes them exactly like the Editor does, without
				// needing the .tcmeta import settings.
				if (metadata.Type == AssetType::Texture2D)
				{
					const float wholePPU =
						GetWholeTexturePixelsPerUnit(metadata.ImportSettings);
					if (wholePPU > 0.0f)
					{
						uint32_t width = 0, height = 0;
						if (!ReadCookedTextureDimensions(entry.CookedBytes, width, height))
						{
							TC_Core_Error("Cannot read dimensions of pixel-sized texture {0} while cooking",
								rawHandle);
							return false;
						}
						entry.CookedBytes = BuildCookedSpriteSubAsset(handle,
							MakeWholeTextureSpriteData(width, height, wholePPU),
							entry.CookedBytes);
						if (entry.CookedBytes.empty())
						{
							TC_Core_Error("Could not build cooked pixel-sized texture {0}",
								rawHandle);
							return false;
						}
					}
				}
				entry.HasCookedBytes = true;
				entry.Size = static_cast<uint64_t>(entry.CookedBytes.size());
			}
			const AssetDependencySnapshot currentDependencySnapshot =
				m_Database.GetDependencySnapshot(handle);
			if (!sameDependencySnapshot(currentDependencySnapshot,
				dependencySnapshot))
			{
				TC_Core_Error("Asset dependency graph changed while cooking asset {0}; retry Cook to keep closure and artifact keys on one snapshot",
					rawHandle);
				return false;
			}
			if (!dependencySnapshot.SourceSHA256.empty()
				&& cookedSourceSHA256 != dependencySnapshot.SourceSHA256)
			{
				TC_Core_Error("Asset {0} changed after the Cook dependency snapshot; retry Cook to avoid an incomplete package",
					rawHandle);
				return false;
			}
			std::string currentSourceSHA256;
			if (cookedSourceSHA256.empty()
				|| !ComputeFileSHA256String(source, currentSourceSHA256)
				|| currentSourceSHA256 != cookedSourceSHA256)
			{
				TC_Core_Error("Asset source changed while cooking asset {0}; retry Cook",
					rawHandle);
				return false;
			}
			const std::optional<AssetMetadata> finalMetadata =
				m_Database.GetMetadataSnapshot(handle);
			const std::optional<AssetMetadata> finalPathMetadata =
				m_Database.GetMetadataSnapshot(metadata.FilePath);
			if (!finalMetadata || !finalPathMetadata
				|| !sameMetadata(*finalMetadata, metadata)
				|| !sameMetadata(*finalPathMetadata, metadata))
			{
				TC_Core_Error("Asset metadata changed while cooking asset {0}; retry Cook",
					rawHandle);
				return false;
			}

			entries.push_back(std::move(entry));
			CookObservation observation;
			observation.Handle = handle;
			observation.Dependencies = dependencySnapshot;
			observation.Metadata = metadata;
			observation.SourcePath = source;
			observation.SourceSHA256 = std::move(cookedSourceSHA256);
			observations.push_back(std::move(observation));
			for (uint64_t dependency : discoveredDependencies)
				enqueueAsset(AssetHandle(dependency), rawHandle, "Dependency");
			// Script-created sprites (TomCat.SpriteBar) default to the built-in
			// Square, which no scene may reference. It is 16 KiB, so ship it with
			// every scripted package when the engine package provides it; a scene
			// that references it explicitly still fails Cook if it is missing.
			if (hasCSharpScripts && !queuedAssets.contains(BuiltInSquareSpriteHandleValue))
			{
				const AssetHandle square(BuiltInSquareSpriteHandleValue);
				std::error_code squareError;
				const std::filesystem::path squarePath = GetBuiltInSpriteAssetPath(square);
				if (!squarePath.empty()
					&& std::filesystem::is_regular_file(squarePath, squareError))
					enqueueAsset(square, 0, "C# runtime sprite");
			}
		}

		// Check the actual bytes pinned for this package. A controller can change
		// tree IDs without changing the referring Timeline's dependency handles.
		std::unordered_map<uint64_t,TimelineAsset> timelines;
		std::unordered_map<uint64_t,AnimatorControllerAsset> controllers;
		for (auto& entry : entries)
		{
			std::string error;
			if (entry.RawType==uint16_t(AssetType::AnimationMontage))
			{
				AnimationMontage asset;
				AssetHandle owner(0);
				std::vector<int> clips;
				if (!AnimationMontage::Decode({reinterpret_cast<const char*>(entry.CookedBytes.data()),entry.CookedBytes.size()},asset,error)
					|| !CheckMontageClips(asset,owner,clips,error))
				{ TC_Core_Error("Invalid Montage {0}: {1}",entry.RawHandle,error); return false; }
			}
			if (entry.RawType == uint16_t(AssetType::MeshCollider))
			{
				MeshColliderAsset asset;
				if (!MeshColliderAsset::Decode({ reinterpret_cast<const char*>(entry.CookedBytes.data()), entry.CookedBytes.size() }, asset, error))
				{ TC_Core_Error("Invalid MeshCollider {0}: {1}", entry.RawHandle, error); return false; }
			}
			if (entry.RawType == uint16_t(AssetType::PhysicsAsset))
			{
				PhysicsAsset asset;
				if (!PhysicsAsset::Decode({ reinterpret_cast<const char*>(entry.CookedBytes.data()), entry.CookedBytes.size() }, asset, error))
				{ TC_Core_Error("Invalid PhysicsAsset {0}: {1}", entry.RawHandle, error); return false; }
			}
			if (entry.RawType == uint16_t(AssetType::SoundGraph))
			{
				SoundGraphAsset asset;
				SoundGraphProgram program;
				if (!SoundGraphAsset::Decode({ reinterpret_cast<const char*>(entry.CookedBytes.data()), entry.CookedBytes.size() }, asset, error)
					|| !program.Compile(asset, error, &AudioEngine::Get().GetBusGraph()))
				{ TC_Core_Error("Invalid SoundGraph {0}: {1}", entry.RawHandle, error); return false; }
			}
			if (entry.RawType==uint16_t(AssetType::Timeline))
			{
				if (!TimelineAsset::Decode({reinterpret_cast<const char*>(entry.CookedBytes.data()),entry.CookedBytes.size()},
					timelines[entry.RawHandle],error))
				{ TC_Core_Error("Invalid Timeline {0}: {1}",entry.RawHandle,error); return false; }
			}
			if (entry.RawType==uint16_t(AssetType::AnimatorController) &&
				!AnimatorControllerAssetCodec::Decode(entry.CookedBytes,controllers[entry.RawHandle],error))
			{ TC_Core_Error("Invalid Animator Controller {0}: {1}",entry.RawHandle,error); return false; }
		}
		auto treeFor=[&](const TimelineAsset::Clip& c)->const BlendTree1D* {
			auto it=controllers.find(c.Source);
			if (it!=controllers.end())
				for (const auto& tree : it->second.BlendTrees)
					if (tree.Id==c.TreeId && (!c.ParameterId || c.ParameterId==tree.ParameterXId)) return &tree;
			return nullptr;
		};
		for (auto& [handle,timeline] : timelines)
			for (auto& track : timeline.Tracks)
				for (auto& clip : track.Clips)
					if (clip.TreeId && !treeFor(clip))
					{
						TC_Core_Error("Timeline {0}, clip {1}: missing tree {2} or wrong parameter",handle,clip.Id,clip.TreeId);
						return false;
					}
		auto checkModel=[&](auto&& self,Entity actor,const BlendTree1D& tree,const AnimatorControllerAsset& controller)->bool {
			if (!actor || !actor.HasComponent<SkinnedMeshComponent>()) return true;
			const auto mesh=m_Database.GetMetadataSnapshot(actor.ReadComponent<SkinnedMeshComponent>().MeshHandle);
			if (!mesh) return true;
			for (const auto& leaf : tree.Children)
			{
				if (leaf.TreeId)
					for (auto& nested : controller.BlendTrees)
						if (nested.Id==leaf.TreeId && !self(self,actor,nested,controller)) return false;
				if (!leaf.ClipName.empty() && std::none_of(mesh->SubAssets.begin(),mesh->SubAssets.end(),[&](const auto& sub) {
					return sub.Type==AssetType::SkeletalClip && sub.Name==leaf.ClipName;
				}))
				{
					TC_Core_Error("Animator {0}, tree {1}: model has no clip {2}",actor.GetName(),tree.Id,leaf.ClipName);
					return false;
				}
			}
			return true;
		};
		if (std::any_of(controllers.begin(),controllers.end(),[](auto& pair){return !pair.second.BlendTrees.empty();}))
			for (const auto& entry : entries)
			{
				if (entry.RawType!=uint16_t(AssetType::Scene)) continue;
				auto scene=CreateRef<Scene>();
				if (!SceneArchiveCodec::Decode(entry.CookedBytes,scene,entry.Path,false)) return false;
				for (auto id : scene->GetEntityOrder())
				{
					Entity e=scene->FindEntityByUUID(id);
					if (e.HasComponent<AnimatorComponent>())
					{
						auto it=controllers.find(e.ReadComponent<AnimatorComponent>().ControllerHandle);
						if (it!=controllers.end())
							for (const auto& state : it->second.States)
								for (const auto& tree : it->second.BlendTrees)
									if (tree.Id==state.TreeId && !checkModel(checkModel,e,tree,it->second)) return false;
					}
					if (!e.HasComponent<TimelineDirector>()) continue;
					const auto& director=e.ReadComponent<TimelineDirector>();
					auto it=timelines.find(director.Timeline);
					if (it==timelines.end()) continue;
					for (auto& track : it->second.Tracks)
					{
						auto binding=director.Bindings.find(track.SlotId);
						if (binding==director.Bindings.end()) continue;
						for (auto& clip : track.Clips)
							if (clip.TreeId && !checkModel(checkModel,scene->FindEntityByUUID(UUID(binding->second)),*treeFor(clip),controllers.at(clip.Source))) return false;
					}
				}
			}

		if (!modulePayload.empty())
		{
			SourceEntry entry;
			entry.RawHandle = ModulePackage::Handle;
			entry.RawType = static_cast<uint16_t>(AssetType::None);
			entry.Flags = ModulePackage::EntryFlag;
			entry.Reserved = ModulePackage::EntryTag;
			entry.CookedBytes = modulePayload;
			entry.HasCookedBytes = true;
			entry.Size = entry.CookedBytes.size();
			entries.push_back(std::move(entry));
		}
		if (hasProjectPhysics3DSettings)
		{
			const Physics3DProjectSettings defaults{};
			const bool nonDefault =
				packagePhysics3DSettings.GravityX != defaults.GravityX
				|| packagePhysics3DSettings.GravityY != defaults.GravityY
				|| packagePhysics3DSettings.GravityZ != defaults.GravityZ
				|| packagePhysics3DSettings.FixedTimestep != defaults.FixedTimestep
				|| packagePhysics3DSettings.CollisionSteps != defaults.CollisionSteps
				|| packagePhysics3DSettings.WorkerThreads != defaults.WorkerThreads
				|| packagePhysics3DSettings.MaxBodies != defaults.MaxBodies
				|| packagePhysics3DSettings.MaxBodyPairs != defaults.MaxBodyPairs
				|| packagePhysics3DSettings.MaxContactConstraints != defaults.MaxContactConstraints
				|| packagePhysics3DSettings.CollisionMasks != defaults.CollisionMasks;
			if (nonDefault)
			{
				std::vector<uint8_t> bytes;
				bytes.reserve(kPhysics3DSettingsPayloadBytes);
				auto appendU16 = [&](uint16_t v) {
					bytes.push_back(static_cast<uint8_t>(v & 0xFFu));
					bytes.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
				};
				auto appendU32 = [&](uint32_t v) {
					for (int shift = 0; shift < 32; shift += 8)
						bytes.push_back(static_cast<uint8_t>((v >> shift) & 0xFFu));
				};
				auto appendF32 = [&](float f) {
					uint32_t bits = 0;
					std::memcpy(&bits, &f, sizeof(bits));
					appendU32(bits);
				};
				for (uint16_t mask : packagePhysics3DSettings.CollisionMasks)
					appendU16(mask);
				appendF32(packagePhysics3DSettings.GravityX);
				appendF32(packagePhysics3DSettings.GravityY);
				appendF32(packagePhysics3DSettings.GravityZ);
				appendF32(packagePhysics3DSettings.FixedTimestep);
				appendU32(static_cast<uint32_t>(std::clamp(packagePhysics3DSettings.CollisionSteps, 1, 8)));
				appendU32(static_cast<uint32_t>(std::clamp(packagePhysics3DSettings.WorkerThreads,
					0, Physics3DMaximumWorkerThreads)));
				appendU32(packagePhysics3DSettings.MaxBodies);
				appendU32(packagePhysics3DSettings.MaxBodyPairs);
				appendU32(packagePhysics3DSettings.MaxContactConstraints);

				SourceEntry p3dEntry;
				p3dEntry.RawHandle = kPhysics3DSettingsHandle;
				p3dEntry.RawType = static_cast<uint16_t>(AssetType::None);
				p3dEntry.Flags = kPhysics3DSettingsEntryFlag;
				p3dEntry.Reserved = kPhysics3DSettingsEntryTag;
				p3dEntry.CookedBytes = std::move(bytes);
				p3dEntry.HasCookedBytes = true;
				p3dEntry.Size = p3dEntry.CookedBytes.size();
				entries.push_back(std::move(p3dEntry));
			}
		}
		std::optional<ManagedPackagePayload> managedPayload;
		if (m_ManagedCookPayloadOverride)
			managedPayload = *m_ManagedCookPayloadOverride;
		else if (hasCSharpScripts)
		{
			const Ref<Project> project = m_AuthoringProject.lock();
			std::string payloadError;
			ManagedPackagePayload discovered;
			if (!project || !LoadProjectManagedPayload(*project, discovered, payloadError))
			{
				TC_Core_Error("Cannot cook CSharpScripts without a current managed payload: {0}",
					payloadError.empty() ? "no authoring Project is available" : payloadError);
				return false;
			}
			managedPayload = std::move(discovered);
		}

		if (managedPayload)
		{
			std::string payloadError;
			if (!ValidateManagedPackagePayload(*managedPayload,
				&referencedScriptHandles, payloadError))
			{
				TC_Core_Error("Cannot cook invalid managed payload: {0}", payloadError);
				return false;
			}
            const SceneReferenceSchema references(YAML::Load(managedPayload->ScriptManifestJson));
            if (!references.Fields.empty())
            {
                for (const auto& entry : entries)
                {
                    if (entry.RawType != static_cast<uint16_t>(AssetType::Scene)) continue;
                    const std::string archive(entry.CookedBytes.begin(), entry.CookedBytes.end());
                    if (!references.Validate(YAML::Load(archive), entry.Path)) return false;
                }
            }
			SourceEntry managedEntry;
			managedEntry.RawHandle = kManagedPayloadHandle;
			managedEntry.RawType = static_cast<uint16_t>(AssetType::None);
			managedEntry.Flags = kManagedPayloadEntryFlag;
			managedEntry.Reserved = kManagedPayloadEntryTag;
			std::string envelopeError;
			if (!BuildManagedEnvelope(*managedPayload, managedEntry.CookedBytes,
				envelopeError))
			{
				TC_Core_Error("Cannot build managed tcpak payload: {0}", envelopeError);
				return false;
			}
			managedEntry.HasCookedBytes = true;
			managedEntry.Size = static_cast<uint64_t>(managedEntry.CookedBytes.size());
			entries.push_back(std::move(managedEntry));
		}
		else if (hasCSharpScripts)
		{
			TC_Core_Error("Cannot cook CSharpScripts without Assembly-CSharp.dll");
			return false;
		}

		std::sort(entries.begin(), entries.end(), [](const SourceEntry& left, const SourceEntry& right) {
			return left.RawHandle < right.RawHandle;
		});

		for (SourceEntry& entry : entries)
		{
			if (entry.HasCookedBytes)
			{
				if (entry.Size != static_cast<uint64_t>(entry.CookedBytes.size()))
				{
					TC_Core_Error("Cooked asset {0} changed size before package hashing",
						entry.RawHandle);
					return false;
				}
				entry.SHA256Digest = ComputeSHA256Digest(entry.CookedBytes);
			}
			else if (!ComputeFileSHA256(entry.Path, entry.Size,
				entry.SHA256Digest))
			{
				TC_Core_Error("Could not hash cooked asset {0} ('{1}')",
					entry.RawHandle, PathToUTF8(entry.Path));
				return false;
			}
		}

		const std::array<std::string, 6> bootManifestStrings = {
			packagePlayerSettings.ProductName,
			packagePlayerSettings.CompanyName,
			packagePlayerSettings.Version,
			PathToUTF8(packagePlayerSettings.SaveDirectory),
			PathToUTF8(packagePlayerSettings.LogDirectory),
			PathToUTF8(packagePlayerSettings.CrashDirectory)
		};
		uint64_t bootManifestBytes = 0;
		for (const std::string& value : bootManifestStrings)
		{
			if (value.size() > RuntimeCompatibility::MaximumBootManifestStringBytes
				|| !CheckedAdd(bootManifestBytes, static_cast<uint64_t>(value.size()),
					bootManifestBytes))
			{
				TC_Core_Error("PlayerSettings BootManifest string data is too large");
				return false;
			}
		}
		if (bootManifestBytes > RuntimeCompatibility::MaximumBootManifestBytes)
		{
			TC_Core_Error("PlayerSettings BootManifest exceeds its size limit");
			return false;
		}

		uint64_t buildSceneBytes = 0;
		uint64_t packageHeaderSize64 = 0;
		if (!CheckedMultiply(static_cast<uint64_t>(packageBuildScenes.size()),
			static_cast<uint64_t>(sizeof(uint64_t)), buildSceneBytes)
			|| !CheckedAdd(RuntimeCompatibility::TcpakBaseHeaderSize,
				bootManifestBytes, packageHeaderSize64)
			|| !CheckedAdd(packageHeaderSize64, buildSceneBytes,
				packageHeaderSize64)
			|| packageHeaderSize64 > (std::numeric_limits<uint32_t>::max)())
		{
			TC_Core_Error("Cooked build-scene manifest is too large");
			return false;
		}
		const uint32_t packageHeaderSize = static_cast<uint32_t>(packageHeaderSize64);

		uint64_t indexSize = 0;
		uint64_t dataOffset = 0;
		if (!CheckedMultiply(static_cast<uint64_t>(entries.size()),
			RuntimeCompatibility::TcpakEntrySize, indexSize) ||
			!CheckedAdd(packageHeaderSize64, indexSize, dataOffset))
		{
			TC_Core_Error("Cooked package index is too large");
			return false;
		}
		for (SourceEntry& entry : entries)
		{
			entry.Offset = dataOffset;
			if (!CheckedAdd(dataOffset, entry.Size, dataOffset))
			{
				TC_Core_Error("Cooked package exceeds the supported 64-bit size");
				return false;
			}
		}

		std::error_code directoryError;
		if (!packagePath.parent_path().empty())
			std::filesystem::create_directories(packagePath.parent_path(), directoryError);
		if (directoryError)
		{
			TC_Core_Error("Cannot create cooked package directory '{0}': {1}",
				PathToUTF8(packagePath.parent_path()), directoryError.message());
			return false;
		}

		const std::filesystem::path temporary = FileSystem::MakeTemporarySiblingPath(packagePath);
		if (temporary.empty())
		{
			TC_Core_Error("Could not allocate a temporary cooked package path");
			return false;
		}

		std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
		if (!output)
		{
			TC_Core_Error("Could not open temporary cooked package '{0}'", PathToUTF8(temporary));
			return false;
		}

		output.write(RuntimeCompatibility::TcpakMagic.data(),
			static_cast<std::streamsize>(RuntimeCompatibility::TcpakMagic.size()));
		bool succeeded = output.good() &&
			WriteLittleEndian<uint32_t>(output, RuntimeCompatibility::TcpakVersion) &&
			WriteLittleEndian<uint32_t>(output, packageHeaderSize) &&
			WriteLittleEndian<uint64_t>(output, static_cast<uint64_t>(entries.size())) &&
			WriteLittleEndian<uint64_t>(output, static_cast<uint64_t>(startSceneHandle)) &&
			WriteLittleEndian<uint64_t>(output,
				static_cast<uint64_t>(packageBuildScenes.size()));
		for (uint16_t mask : packagePhysicsSettings.CollisionMasks)
			succeeded = succeeded && WriteLittleEndian<uint16_t>(output, mask);
		succeeded = succeeded
			&& WriteLittleEndianFloat(output, packagePhysicsSettings.GravityX)
			&& WriteLittleEndianFloat(output, packagePhysicsSettings.GravityY)
			&& WriteLittleEndianFloat(output, packagePhysicsSettings.FixedTimestep);
		const uint32_t playerFlags = (uint32_t(packagePlayerSettings.RenderQuality) << 4)
			| (packagePlayerSettings.Resizable ? 1U : 0U)
			| (packagePlayerSettings.VSync ? 2U : 0U)
			| (packagePlayerSettings.DefaultIsNativeResolution ? 4U :
				(packagePlayerSettings.WindowMode == PlayerWindowMode::Borderless ? 8U : 0U));
		succeeded = succeeded
			&& WriteLittleEndian<uint32_t>(output,
				RuntimeCompatibility::BootManifestSchemaVersion)
			&& WriteLittleEndian<uint32_t>(output,
				static_cast<uint32_t>(packagePlayerSettings.WindowMode))
			&& WriteLittleEndian<uint32_t>(output, packagePlayerSettings.Width)
			&& WriteLittleEndian<uint32_t>(output, packagePlayerSettings.Height)
			&& WriteLittleEndian<uint64_t>(output,
				static_cast<uint64_t>(packagePlayerSettings.Icon))
			&& WriteLittleEndian<uint32_t>(output, playerFlags);
		for (const std::string& value : bootManifestStrings)
			succeeded = succeeded && WriteLittleEndian<uint32_t>(output,
				static_cast<uint32_t>(value.size()));
		for (const std::string& value : bootManifestStrings)
		{
			if (!succeeded)
				break;
			if (!value.empty())
				output.write(value.data(), static_cast<std::streamsize>(value.size()));
			succeeded = output.good();
		}
		for (AssetHandle scene : packageBuildScenes)
			succeeded = succeeded && WriteLittleEndian<uint64_t>(output,
				static_cast<uint64_t>(scene));
		for (const SourceEntry& entry : entries)
		{
			if (!succeeded)
				break;
			succeeded = WriteLittleEndian<uint64_t>(output, entry.RawHandle) &&
				WriteLittleEndian<uint16_t>(output, entry.RawType) &&
				WriteLittleEndian<uint16_t>(output, entry.Flags) &&
				WriteLittleEndian<uint32_t>(output, entry.Reserved) &&
				WriteLittleEndian<uint64_t>(output, entry.Offset) &&
				WriteLittleEndian<uint64_t>(output, entry.Size);
			if (succeeded)
			{
				output.write(reinterpret_cast<const char*>(
					entry.SHA256Digest.data()),
					static_cast<std::streamsize>(entry.SHA256Digest.size()));
				succeeded = output.good();
			}
		}
		for (const SourceEntry& entry : entries)
		{
			if (!succeeded)
				break;
			if (entry.HasCookedBytes)
			{
				if (!entry.CookedBytes.empty())
					output.write(reinterpret_cast<const char*>(entry.CookedBytes.data()),
						static_cast<std::streamsize>(entry.CookedBytes.size()));
				succeeded = output.good();
			}
			else
				succeeded = CopyFileBytes(entry.Path, entry.Size, output);
		}

		output.flush();
		succeeded = succeeded && output.good();
		output.close();
		succeeded = succeeded && !output.fail();
		if (!succeeded)
		{
			RemoveTemporaryFile(temporary);
			TC_Core_Error("Failed while writing cooked package '{0}'", PathToUTF8(packagePath));
			return false;
		}

		std::ifstream verification(temporary, std::ios::binary);
		for (size_t index = 0; index < entries.size(); ++index)
		{
			const SourceEntry& entry = entries[index];
			const uint64_t digestOffset = packageHeaderSize64
				+ static_cast<uint64_t>(index)
					* RuntimeCompatibility::TcpakEntrySize
				+ RuntimeCompatibility::TcpakEntryDigestOffset;
			std::array<uint8_t, 32> storedDigest{};
			std::array<uint8_t, 32> actualDigest{};
			if (!verification
				|| digestOffset > static_cast<uint64_t>(
					(std::numeric_limits<std::streamoff>::max)())
				|| !(verification.clear(),
					verification.seekg(static_cast<std::streamoff>(digestOffset),
						std::ios::beg),
					verification.read(reinterpret_cast<char*>(storedDigest.data()),
						static_cast<std::streamsize>(storedDigest.size())))
				|| storedDigest != entry.SHA256Digest
				|| !ComputeStreamRangeSHA256(verification,
				entry.Offset, entry.Size, actualDigest)
				|| actualDigest != storedDigest)
			{
				verification.close();
				RemoveTemporaryFile(temporary);
				TC_Core_Error("Cooked package verification failed for asset {0}",
					entry.RawHandle);
				return false;
			}
		}
		verification.close();

		// The package has been built only in a temporary sibling. Revalidate every
		// source and metadata observation, plus the Cook-wide dependency epoch,
		// immediately before the atomic install so a mixed snapshot is never
		// published over the last known-good package.
		if (m_Database.GetDependencySnapshot(AssetHandle(0)).Revision
			!= cookGraphRevision)
		{
			RemoveTemporaryFile(temporary);
			TC_Core_Error("Asset dependency graph changed before Cook publication; retry Cook");
			return false;
		}
		for (const BuiltInCookObservation& observation : builtInObservations)
		{
			std::string currentSHA256;
			if (!ComputeFileSHA256String(observation.SourcePath, currentSHA256)
				|| currentSHA256 != observation.SourceSHA256)
			{
				RemoveTemporaryFile(temporary);
				TC_Core_Error("Engine package asset {0} changed before Cook publication",
					static_cast<uint64_t>(observation.Handle));
				return false;
			}
		}
		for (const CookObservation& observation : observations)
		{
			const AssetDependencySnapshot currentDependencies =
				m_Database.GetDependencySnapshot(observation.Handle);
			if (!sameDependencySnapshot(currentDependencies,
				observation.Dependencies))
			{
				RemoveTemporaryFile(temporary);
				TC_Core_Error("Asset dependency graph changed before publishing Cook asset {0}",
					static_cast<uint64_t>(observation.Handle));
				return false;
			}

			AssetMetadata currentMetadata;
			if (observation.IsSubAsset)
			{
				AssetSubAsset currentSubAsset;
				const AssetDependencySnapshot currentOwnerDependencies =
					m_Database.GetDependencySnapshot(observation.Metadata.Handle);
				if (!m_Database.GetSubAssetSnapshot(observation.Handle,
					currentMetadata, currentSubAsset)
					|| !sameSubAsset(currentSubAsset, observation.SubAsset)
					|| !sameDependencySnapshot(currentOwnerDependencies,
						observation.OwnerDependencies))
				{
					RemoveTemporaryFile(temporary);
					TC_Core_Error("Sprite sub-asset {0} or its atlas graph changed before Cook publication",
						static_cast<uint64_t>(observation.Handle));
					return false;
				}
			}
			else
			{
				const std::optional<AssetMetadata> direct =
					m_Database.GetMetadataSnapshot(observation.Handle);
				if (!direct)
				{
					RemoveTemporaryFile(temporary);
					TC_Core_Error("Cook asset {0} disappeared before publication",
						static_cast<uint64_t>(observation.Handle));
					return false;
				}
				currentMetadata = *direct;
			}
			const std::optional<AssetMetadata> currentByPath =
				m_Database.GetMetadataSnapshot(observation.Metadata.FilePath);
			if (!sameMetadata(currentMetadata, observation.Metadata)
				|| !currentByPath
				|| !sameMetadata(*currentByPath, observation.Metadata))
			{
				RemoveTemporaryFile(temporary);
				TC_Core_Error("Asset metadata changed before publishing Cook asset {0}",
					static_cast<uint64_t>(observation.Handle));
				return false;
			}

			std::string currentSourceSHA256;
			if (!ComputeFileSHA256String(observation.SourcePath,
				currentSourceSHA256)
				|| currentSourceSHA256 != observation.SourceSHA256)
			{
				RemoveTemporaryFile(temporary);
				TC_Core_Error("Asset source changed before publishing Cook asset {0}",
					static_cast<uint64_t>(observation.Handle));
				return false;
			}
		}
		if (m_Database.GetDependencySnapshot(AssetHandle(0)).Revision
			!= cookGraphRevision)
		{
			RemoveTemporaryFile(temporary);
			TC_Core_Error("Asset dependency graph changed during final Cook validation; retry Cook");
			return false;
		}

        if (const auto project = m_AuthoringProject.lock())
        {
            std::vector<uint8_t> currentModules;
            std::string moduleError;
            if (!ModulePackage::Build(project->GetProjectDirectory(), currentModules, moduleError)
                || currentModules != modulePayload)
            {
                RemoveTemporaryFile(temporary);
                TC_Core_Error("Module inputs changed before publishing Cook: {0}", moduleError);
                return false;
            }
        }
		std::string installError;
		if (!FileSystem::InstallTemporaryFileAtomically(temporary, packagePath, installError))
		{
			TC_Core_Error("Could not install cooked package '{0}': {1}",
				PathToUTF8(packagePath), installError);
			return false;
		}
        if (inclusionReport)
        {
            std::unordered_map<uint64_t, std::string> paths;
            for (const auto& asset : registryAssets)
            {
                const auto path = PathToUTF8(asset.FilePath);
                paths.emplace(static_cast<uint64_t>(asset.Handle), path);
                for (const auto& child : asset.SubAssets)
                    paths.emplace(static_cast<uint64_t>(child.Handle), path + "#" + child.Name);
            }
            std::unordered_set<uint64_t> packed;
            for (const auto& entry : entries) packed.insert(entry.RawHandle);
            for (const auto& [id, path] : paths)
            {
                std::string row = path + " [" + std::to_string(id) + "]  ";
                if (!packed.contains(id))
                    row += "No separate package entry";
                else
                {
                    row += "Packaged";
                    for (auto it = inclusions.find(id); it != inclusions.end(); it = inclusions.find(it->second.Parent))
                    {
                        const auto parent = it->second.Parent;
                        row += " <- ";
                        if (!parent) { row += it->second.Reason; break; }
                        const auto name = paths.find(parent);
                        row += name == paths.end() ? std::to_string(parent) : name->second;
                    }
                }
                inclusionReport->push_back(std::move(row));
            }
            std::sort(inclusionReport->begin(), inclusionReport->end());
        }
		return true;
	}

}
