#include "tcpch.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "AssetManager.h"
#include "AssetJobSystem.h"
#include "SpriteAsset.h"
#include "ShaderArtifact.h"
#include "TextureArtifact.h"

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


		constexpr size_t kCopyBufferSize = 64 * 1024;
		constexpr uint64_t kManagedPayloadHandle =
			(std::numeric_limits<uint64_t>::max)();
		constexpr uint16_t kManagedPayloadEntryFlag = 1;
		constexpr uint32_t kManagedPayloadEntryTag = 0x31444d54; // "TMD1"
		constexpr std::array<char, 8> kManagedEnvelopeMagic = {
			'T', 'C', 'M', 'A', 'N', '0', '0', '1' };
		constexpr uint32_t kManagedEnvelopeVersion = 1;
		constexpr uint64_t kManagedEnvelopeHeaderSize = 64;
		constexpr uint64_t kMaximumManagedAssemblySize = 512ULL * 1024ULL * 1024ULL;
		constexpr uint64_t kMaximumManagedPdbSize = 512ULL * 1024ULL * 1024ULL;
		constexpr uint64_t kMaximumScriptManifestSize = 16ULL * 1024ULL * 1024ULL;
		constexpr std::string_view kManagedTargetFramework = "net10.0";
		constexpr std::string_view kManagedRuntimeIdentifier = "portable";

		uint32_t RotateRight(uint32_t value, uint32_t amount)
		{
			return (value >> amount) | (value << (32U - amount));
		}

		class Sha256 final
		{
		public:
			void Update(std::span<const uint8_t> bytes)
			{
				m_TotalBytes += static_cast<uint64_t>(bytes.size());
				size_t offset = 0;
				if (m_BufferSize != 0)
				{
					const size_t copied = (std::min)(bytes.size(),
						m_Buffer.size() - m_BufferSize);
					std::memcpy(m_Buffer.data() + m_BufferSize, bytes.data(), copied);
					m_BufferSize += copied;
					offset += copied;
					if (m_BufferSize == m_Buffer.size())
					{
						Transform(m_Buffer.data());
						m_BufferSize = 0;
					}
				}
				while (bytes.size() - offset >= m_Buffer.size())
				{
					Transform(bytes.data() + offset);
					offset += m_Buffer.size();
				}
				if (offset < bytes.size())
				{
					m_BufferSize = bytes.size() - offset;
					std::memcpy(m_Buffer.data(), bytes.data() + offset, m_BufferSize);
				}
			}

			std::array<uint8_t, 32> Final()
			{
				const uint64_t bitLength = m_TotalBytes * 8ULL;
				std::array<uint8_t, 64> padding{};
				padding[0] = 0x80;
				const size_t paddingLength = m_BufferSize < 56
					? 56 - m_BufferSize : 120 - m_BufferSize;
				Update(std::span<const uint8_t>(padding.data(), paddingLength));
				std::array<uint8_t, 8> length{};
				for (size_t index = 0; index < length.size(); ++index)
					length[length.size() - 1 - index] = static_cast<uint8_t>(
						(bitLength >> (index * 8)) & 0xffULL);
				Update(length);

				std::array<uint8_t, 32> result{};
				for (size_t word = 0; word < m_State.size(); ++word)
				{
					for (size_t byte = 0; byte < 4; ++byte)
						result[word * 4 + byte] = static_cast<uint8_t>(
							m_State[word] >> ((3 - byte) * 8));
				}
				return result;
			}

		private:
			void Transform(const uint8_t* block)
			{
				static constexpr std::array<uint32_t, 64> constants = {
					0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
					0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
					0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
					0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
					0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
					0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
					0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
					0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
					0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
					0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
					0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
					0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
					0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
					0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
					0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
					0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
				std::array<uint32_t, 64> words{};
				for (size_t index = 0; index < 16; ++index)
				{
					words[index] = (static_cast<uint32_t>(block[index * 4]) << 24)
						| (static_cast<uint32_t>(block[index * 4 + 1]) << 16)
						| (static_cast<uint32_t>(block[index * 4 + 2]) << 8)
						| static_cast<uint32_t>(block[index * 4 + 3]);
				}
				for (size_t index = 16; index < words.size(); ++index)
				{
					const uint32_t left = RotateRight(words[index - 15], 7)
						^ RotateRight(words[index - 15], 18)
						^ (words[index - 15] >> 3);
					const uint32_t right = RotateRight(words[index - 2], 17)
						^ RotateRight(words[index - 2], 19)
						^ (words[index - 2] >> 10);
					words[index] = words[index - 16] + left
						+ words[index - 7] + right;
				}

				uint32_t a = m_State[0];
				uint32_t b = m_State[1];
				uint32_t c = m_State[2];
				uint32_t d = m_State[3];
				uint32_t e = m_State[4];
				uint32_t f = m_State[5];
				uint32_t g = m_State[6];
				uint32_t h = m_State[7];
				for (size_t index = 0; index < words.size(); ++index)
				{
					const uint32_t sum1 = RotateRight(e, 6) ^ RotateRight(e, 11)
						^ RotateRight(e, 25);
					const uint32_t choose = (e & f) ^ (~e & g);
					const uint32_t temporary1 = h + sum1 + choose
						+ constants[index] + words[index];
					const uint32_t sum0 = RotateRight(a, 2) ^ RotateRight(a, 13)
						^ RotateRight(a, 22);
					const uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
					const uint32_t temporary2 = sum0 + majority;
					h = g;
					g = f;
					f = e;
					e = d + temporary1;
					d = c;
					c = b;
					b = a;
					a = temporary1 + temporary2;
				}
				m_State[0] += a;
				m_State[1] += b;
				m_State[2] += c;
				m_State[3] += d;
				m_State[4] += e;
				m_State[5] += f;
				m_State[6] += g;
				m_State[7] += h;
			}

			std::array<uint32_t, 8> m_State = { 0x6a09e667, 0xbb67ae85,
				0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c,
				0x1f83d9ab, 0x5be0cd19 };
			std::array<uint8_t, 64> m_Buffer{};
			size_t m_BufferSize = 0;
			uint64_t m_TotalBytes = 0;
		};

		std::array<uint8_t, 32> ComputeSHA256Digest(
			std::span<const uint8_t> bytes)
		{
			Sha256 hasher;
			hasher.Update(bytes);
			return hasher.Final();
		}

		std::string SHA256ToString(const std::array<uint8_t, 32>& digest)
		{
			static constexpr char hex[] = "0123456789abcdef";
			std::string result;
			result.reserve(digest.size() * 2);
			for (const uint8_t byte : digest)
			{
				result.push_back(hex[byte >> 4]);
				result.push_back(hex[byte & 0x0f]);
			}
			return result;
		}

		std::string ComputeSHA256(std::span<const uint8_t> bytes)
		{
			return SHA256ToString(ComputeSHA256Digest(bytes));
		}

		bool HasExactFields(const YAML::Node& node,
			std::initializer_list<std::string_view> required,
			std::initializer_list<std::string_view> optional,
			std::string_view context, std::string& errorMessage)
		{
			if (!node || !node.IsMap())
			{
				errorMessage = std::string(context) + " must be an object";
				return false;
			}
			std::unordered_set<std::string> seen;
			for (const auto& pair : node)
			{
				if (!pair.first.IsScalar())
				{
					errorMessage = std::string(context) + " contains a non-string key";
					return false;
				}
				const std::string key = pair.first.as<std::string>();
				if (!seen.emplace(key).second)
				{
					errorMessage = std::string(context) + " contains duplicate key '"
						+ key + "'";
					return false;
				}
				const auto matches = [&](std::string_view candidate)
				{
					return candidate == key;
				};
				if (std::find_if(required.begin(), required.end(), matches)
					== required.end()
					&& std::find_if(optional.begin(), optional.end(), matches)
						== optional.end())
				{
					errorMessage = std::string(context) + " contains unknown key '"
						+ key + "'";
					return false;
				}
			}
			for (const std::string_view field : required)
			{
				if (!node[std::string(field)])
				{
					errorMessage = std::string(context) + " is missing key '"
						+ std::string(field) + "'";
					return false;
				}
			}
			return true;
		}

		bool IsLowerHex(std::string_view value, size_t length)
		{
			if (value.size() != length)
				return false;
			for (const unsigned char character : value)
			{
				if (!((character >= '0' && character <= '9')
					|| (character >= 'a' && character <= 'f')))
					return false;
			}
			return true;
		}

		bool IsSafeBuildID(std::string_view value)
		{
			if (value.empty() || value.size() > 128)
				return false;
			for (const unsigned char character : value)
			{
				if (!(std::isalnum(character) || character == '-'
					|| character == '_' || character == '.'))
					return false;
			}
			return value != "." && value != "..";
		}

		bool IsNonemptyMetadataString(const YAML::Node& node)
		{
			if (!node || !node.IsScalar())
				return false;
			const std::string value = node.as<std::string>();
			if (value.empty())
				return false;
			return std::none_of(value.begin(), value.end(), [](unsigned char character)
			{
				return character < 0x20;
			});
		}

		bool ExtractEmbeddedScriptManifest(std::span<const uint8_t> assembly,
			std::string& manifestJson, std::string& errorMessage)
		{
			manifestJson.clear();
			constexpr std::string_view marker = "{\"version\":1,\"scripts\":";
			for (size_t offset = 0; offset + marker.size() * 2 <= assembly.size();
				++offset)
			{
				bool matches = true;
				for (size_t index = 0; index < marker.size(); ++index)
				{
					if (assembly[offset + index * 2]
						!= static_cast<uint8_t>(marker[index])
						|| assembly[offset + index * 2 + 1] != 0)
					{
						matches = false;
						break;
					}
				}
				if (!matches)
					continue;

				std::string candidate;
				candidate.reserve(4096);
				int depth = 0;
				bool inString = false;
				bool escaped = false;
				for (size_t cursor = offset; cursor + 1 < assembly.size(); cursor += 2)
				{
					if (assembly[cursor + 1] != 0)
						break;
					const char character = static_cast<char>(assembly[cursor]);
					candidate.push_back(character);
					if (inString)
					{
						if (escaped)
							escaped = false;
						else if (character == '\\')
							escaped = true;
						else if (character == '"')
							inString = false;
						continue;
					}
					if (character == '"')
						inString = true;
					else if (character == '{' || character == '[')
						++depth;
					else if (character == '}' || character == ']')
					{
						--depth;
						if (depth == 0)
						{
							manifestJson = std::move(candidate);
							return true;
						}
						if (depth < 0)
							break;
					}
					if (candidate.size() > kMaximumScriptManifestSize)
						break;
				}
			}
			errorMessage = "Assembly-CSharp.dll does not contain the generated ScriptManifest.Json";
			return false;
		}

		bool ValidateScriptFieldDefaultValue(const YAML::Node& value,
			ScriptFieldType type, const std::string& context,
			std::string& errorMessage)
		{
			auto fail = [&](std::string_view expectation)
			{
				errorMessage = context + ".defaultValue " + std::string(expectation);
				return false;
			};
			auto validateReal = [&](const YAML::Node& node, bool requireFloatRange)
			{
				if (!node || !node.IsScalar())
					return false;
				const double parsed = node.as<double>();
				return std::isfinite(parsed) && (!requireFloatRange
					|| (parsed >= -static_cast<double>((std::numeric_limits<float>::max)())
						&& parsed <= static_cast<double>((std::numeric_limits<float>::max)())));
			};
			auto validateVector = [&](std::size_t length)
			{
				if (!value.IsSequence() || value.size() != length)
					return false;
				for (const YAML::Node& element : value)
				{
					if (!validateReal(element, true))
						return false;
				}
				return true;
			};

			try
			{
				switch (type)
				{
					case ScriptFieldType::Bool:
						if (!value.IsScalar()) return fail("must be boolean");
						(void)value.as<bool>();
						return true;
					case ScriptFieldType::Int32:
						if (!value.IsScalar()) return fail("must be a 32-bit integer");
						(void)value.as<int32_t>();
						return true;
					case ScriptFieldType::Int64:
					case ScriptFieldType::Enum:
						if (!value.IsScalar()) return fail("must be a 64-bit integer");
						(void)value.as<int64_t>();
						return true;
					case ScriptFieldType::Float:
						return validateReal(value, true) ? true : fail("must be a finite float");
					case ScriptFieldType::Double:
						return validateReal(value, false) ? true : fail("must be a finite number");
					case ScriptFieldType::String:
						return value.IsScalar() ? true : fail("must be a string");
					case ScriptFieldType::Vector2:
						return validateVector(2) ? true : fail("must be an array of 2 finite floats");
					case ScriptFieldType::Vector3:
						return validateVector(3) ? true : fail("must be an array of 3 finite floats");
					case ScriptFieldType::Vector4:
					case ScriptFieldType::Color:
						return validateVector(4) ? true : fail("must be an array of 4 finite floats");
					case ScriptFieldType::Entity:
					case ScriptFieldType::AssetRef:
						if (!value.IsScalar()) return fail("must be an unsigned 64-bit integer");
						(void)value.as<uint64_t>();
						return true;
					case ScriptFieldType::Event:
						if (!value.IsScalar()) return fail("must be an integer placeholder");
						(void)value.as<int64_t>();
						return true;
				}
			}
			catch (const std::exception&)
			{
				return fail("has the wrong type or is out of range");
			}
			return fail("has an unsupported type");
		}

		bool ValidateScriptManifest(std::string_view json,
			std::unordered_set<uint64_t>& scriptHandles, std::string& errorMessage)
		{
			scriptHandles.clear();
			if (json.empty() || json.size() > kMaximumScriptManifestSize
				|| json.front() != '{' || json.back() != '}'
				|| json.find('\0') != std::string_view::npos)
			{
				errorMessage = "Script manifest is empty, oversized, or not canonical JSON";
				return false;
			}
			try
			{
				const YAML::Node root = YAML::Load(std::string(json));
				if (!HasExactFields(root, { "version", "scripts" }, {},
					"script manifest", errorMessage)
					|| root["version"].as<uint32_t>()
						!= Scripting::ScriptManifestVersion)
				{
					if (errorMessage.empty())
						errorMessage = "Script manifest version is not 1";
					return false;
				}
				const YAML::Node scripts = root["scripts"];
				if (!scripts.IsSequence())
				{
					errorMessage = "Script manifest scripts must be an array";
					return false;
				}
				for (size_t scriptIndex = 0; scriptIndex < scripts.size(); ++scriptIndex)
				{
					const YAML::Node script = scripts[scriptIndex];
					const std::string context = "script manifest scripts["
						+ std::to_string(scriptIndex) + "]";
					if (!HasExactFields(script,
						{ "assetHandle", "typeName", "executionOrder",
							"disallowMultiple", "lifecycle", "fields" }, { "methods" },
						context, errorMessage))
						return false;
					const uint64_t handle = script["assetHandle"].as<uint64_t>();
					if (handle == 0 || handle == kManagedPayloadHandle
						|| !scriptHandles.emplace(handle).second
						|| !IsNonemptyMetadataString(script["typeName"]))
					{
						errorMessage = context
							+ " has an invalid/duplicate handle or typeName";
						return false;
					}
					(void)script["executionOrder"].as<int32_t>();
					(void)script["disallowMultiple"].as<bool>();
					const uint32_t lifecycle = script["lifecycle"].as<uint32_t>();
					if ((lifecycle & ~0xfffU) != 0)
					{
						errorMessage = context + " contains unknown lifecycle bits";
						return false;
					}
					// Manifest V1 gained optional public parameterless event methods.
					// Old manifests omit the array; generator/host metadata includes it.
					const YAML::Node methods = script["methods"];
					if (methods)
					{
						if (!methods.IsSequence())
						{
							errorMessage = context + ".methods must be an array";
							return false;
						}
						std::unordered_set<std::string> methodNames;
						for (const YAML::Node& method : methods)
						{
							if (!IsNonemptyMetadataString(method) || method.Tag() != "!")
							{
								errorMessage = context + ".methods must contain nonempty JSON strings";
								return false;
							}
							const std::string name = method.as<std::string>();
							if (name.size() > 512 || std::all_of(name.begin(), name.end(),
								[](unsigned char character) { return std::isspace(character) != 0; })
								|| !methodNames.emplace(name).second)
							{
								errorMessage = context + ".methods contains an invalid or duplicate method name";
								return false;
							}
						}
					}
					const YAML::Node fields = script["fields"];
					if (!fields.IsSequence())
					{
						errorMessage = context + ".fields must be an array";
						return false;
					}
					std::unordered_set<std::string> fieldIDs;
					std::unordered_set<std::string> fieldNames;
					for (size_t fieldIndex = 0; fieldIndex < fields.size(); ++fieldIndex)
					{
						const YAML::Node field = fields[fieldIndex];
						const std::string fieldContext = context + ".fields["
							+ std::to_string(fieldIndex) + "]";
						if (!HasExactFields(field,
							{ "id", "name", "type", "isPublic", "hidden",
								"formerNames" },
							{ "typeName", "header", "tooltip", "rangeMin",
								"rangeMax", "defaultValue", "referenceScripts", "referenceRequired" }, fieldContext, errorMessage))
							return false;
						const std::string id = field["id"].as<std::string>();
						const std::string name = field["name"].as<std::string>();
						if (!IsLowerHex(id, 32) || name.empty()
							|| !fieldIDs.emplace(id).second
							|| !fieldNames.emplace(name).second)
						{
							errorMessage = fieldContext
								+ " has an invalid or duplicate field identity";
							return false;
						}
						ScriptFieldType fieldType;
						const std::string typeName = field["type"].as<std::string>();
						if (!TryParseScriptFieldType(typeName, fieldType))
						{
							errorMessage = fieldContext + " has unknown field type '"
								+ typeName + "'";
							return false;
						}
                        if (field["referenceRequired"] || field["referenceScripts"])
                        {
                            if (fieldType != ScriptFieldType::Entity || !field["referenceRequired"]
                                || !field["referenceScripts"].IsSequence())
                            {
                                errorMessage = fieldContext + " has invalid scene reference constraints";
                                return false;
                            }
                            (void)field["referenceRequired"].as<bool>();
                            for (const auto& target : field["referenceScripts"])
                                if (!IsNonemptyMetadataString(target))
                                {
                                    errorMessage = fieldContext + " has an invalid target script type";
                                    return false;
                                }
                        }
						const bool needsManagedType = fieldType == ScriptFieldType::Enum
							|| fieldType == ScriptFieldType::AssetRef;
						const YAML::Node managedType = field["typeName"];
						const bool hasManagedType = managedType && !managedType.IsNull();
						if (hasManagedType != needsManagedType
							|| (needsManagedType
								&& !IsNonemptyMetadataString(managedType)))
						{
							errorMessage = fieldContext
								+ " has invalid managed type metadata";
							return false;
						}
						if (field["defaultValue"]
							&& !ValidateScriptFieldDefaultValue(field["defaultValue"],
								fieldType, fieldContext, errorMessage))
							return false;
						(void)field["isPublic"].as<bool>();
						(void)field["hidden"].as<bool>();
						for (const char* optionalText : { "header", "tooltip" })
						{
							if (field[optionalText] && !field[optionalText].IsNull()
								&& !field[optionalText].IsScalar())
							{
								errorMessage = fieldContext + "." + optionalText
									+ " must be a string";
								return false;
							}
						}
						const bool hasMinimum = field["rangeMin"]
							&& !field["rangeMin"].IsNull();
						const bool hasMaximum = field["rangeMax"]
							&& !field["rangeMax"].IsNull();
						if (hasMinimum != hasMaximum)
						{
							errorMessage = fieldContext
								+ " must provide both rangeMin and rangeMax";
							return false;
						}
						if (hasMinimum)
						{
							const double minimum = field["rangeMin"].as<double>();
							const double maximum = field["rangeMax"].as<double>();
							if (!std::isfinite(minimum) || !std::isfinite(maximum)
								|| minimum > maximum)
							{
								errorMessage = fieldContext + " has an invalid range";
								return false;
							}
						}
						const YAML::Node formerNames = field["formerNames"];
						if (!formerNames.IsSequence())
						{
							errorMessage = fieldContext + ".formerNames must be an array";
							return false;
						}
						std::unordered_set<std::string> aliases;
						for (const YAML::Node aliasNode : formerNames)
						{
							const std::string alias = aliasNode.as<std::string>();
							if (alias.empty() || alias == name
								|| !aliases.emplace(alias).second)
							{
								errorMessage = fieldContext
									+ " has an invalid former field name";
								return false;
							}
						}
					}
				}
				return true;
			}
			catch (const std::exception& error)
			{
				errorMessage = std::string("Invalid script manifest: ") + error.what();
				return false;
			}
		}

		struct ScriptFieldRuntimeSignature
		{
			std::string ID;
			std::string Name;
			std::string Type;
			std::string ManagedType;
			bool operator==(const ScriptFieldRuntimeSignature&) const = default;
		};

		struct ScriptRuntimeSignature
		{
			uint64_t AssetHandle = 0;
			std::string TypeName;
			std::vector<std::string> Methods;
			std::vector<ScriptFieldRuntimeSignature> Fields;
			bool operator==(const ScriptRuntimeSignature&) const = default;
		};

		bool BuildScriptManifestRuntimeSignature(std::string_view json,
			std::vector<ScriptRuntimeSignature>& signature,
			std::string& errorMessage)
		{
			signature.clear();
			try
			{
				const YAML::Node scripts = YAML::Load(std::string(json))["scripts"];
				signature.reserve(scripts.size());
				for (const YAML::Node& script : scripts)
				{
					ScriptRuntimeSignature scriptSignature;
					scriptSignature.AssetHandle = script["assetHandle"].as<uint64_t>();
					scriptSignature.TypeName = script["typeName"].as<std::string>();
					if (const YAML::Node methods = script["methods"])
					{
						for (const YAML::Node& method : methods)
							scriptSignature.Methods.push_back(method.as<std::string>());
						std::sort(scriptSignature.Methods.begin(), scriptSignature.Methods.end());
					}
					const YAML::Node fields = script["fields"];
					scriptSignature.Fields.reserve(fields.size());
					for (const YAML::Node& field : fields)
					{
						ScriptFieldRuntimeSignature fieldSignature;
						fieldSignature.ID = field["id"].as<std::string>();
						fieldSignature.Name = field["name"].as<std::string>();
						fieldSignature.Type = field["type"].as<std::string>();
						const YAML::Node managedType = field["typeName"];
						if (managedType && !managedType.IsNull())
							fieldSignature.ManagedType = managedType.as<std::string>();
						scriptSignature.Fields.push_back(std::move(fieldSignature));
					}
					std::sort(scriptSignature.Fields.begin(), scriptSignature.Fields.end(),
						[](const ScriptFieldRuntimeSignature& left,
							const ScriptFieldRuntimeSignature& right)
						{
							return left.ID < right.ID;
						});
					signature.push_back(std::move(scriptSignature));
				}
				std::sort(signature.begin(), signature.end(),
					[](const ScriptRuntimeSignature& left,
						const ScriptRuntimeSignature& right)
					{
						return left.AssetHandle < right.AssetHandle;
					});
				return true;
			}
			catch (const std::exception& error)
			{
				errorMessage = std::string("Could not compare script manifest runtime metadata: ")
					+ error.what();
				return false;
			}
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

		bool IsSymmetricCollisionMatrix(const Physics2DSettings& settings)
		{
			for (std::size_t layerA = 0; layerA < Physics2DLayerCount; ++layerA)
			{
				for (std::size_t layerB = layerA; layerB < Physics2DLayerCount; ++layerB)
				{
					if (settings.CanLayersCollide(static_cast<uint8_t>(layerA),
						static_cast<uint8_t>(layerB))
						!= settings.CanLayersCollide(static_cast<uint8_t>(layerB),
							static_cast<uint8_t>(layerA)))
						return false;
				}
			}
			return true;
		}

		template<typename UInt>
		bool ReadLittleEndian(std::istream& input, UInt& value)
		{
			static_assert(std::is_unsigned_v<UInt>);
			std::array<unsigned char, sizeof(UInt)> bytes{};
			if (!input.read(reinterpret_cast<char*>(bytes.data()),
				static_cast<std::streamsize>(bytes.size())))
				return false;
			value = 0;
			for (size_t index = 0; index < bytes.size(); ++index)
				value |= static_cast<UInt>(bytes[index]) << (index * 8);
			return true;
		}
		bool WriteLittleEndianFloat(std::ostream& output, float value)
		{
			static_assert(sizeof(float) == sizeof(uint32_t));
			uint32_t bits = 0;
			std::memcpy(&bits, &value, sizeof(bits));
			return WriteLittleEndian<uint32_t>(output, bits);
		}

		bool ReadLittleEndianFloat(std::istream& input, float& value)
		{
			uint32_t bits = 0;
			if (!ReadLittleEndian<uint32_t>(input, bits))
				return false;
			std::memcpy(&value, &bits, sizeof(value));
			return true;
		}


		bool CheckedAdd(uint64_t left, uint64_t right, uint64_t& result)
		{
			if (right > (std::numeric_limits<uint64_t>::max)() - left)
				return false;
			result = left + right;
			return true;
		}

		bool CheckedMultiply(uint64_t left, uint64_t right, uint64_t& result)
		{
			if (left != 0 && right > (std::numeric_limits<uint64_t>::max)() / left)
				return false;
			result = left * right;
			return true;
		}

		std::filesystem::path AbsoluteLexical(const std::filesystem::path& path)
		{
			if (path.empty())
				return {};
			std::error_code error;
			const std::filesystem::path absolute = std::filesystem::absolute(path, error);
			return (error ? path : absolute).lexically_normal();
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

		bool ReadWholeFile(const std::filesystem::path& path, std::vector<uint8_t>& bytes)
		{
			bytes.clear();
			std::ifstream input(path, std::ios::binary | std::ios::ate);
			if (!input)
				return false;
			const std::streamoff end = input.tellg();
			if (end < 0 || static_cast<uint64_t>(end) >
				static_cast<uint64_t>((std::numeric_limits<size_t>::max)()) ||
				static_cast<uint64_t>(end) > static_cast<uint64_t>(bytes.max_size()))
				return false;

			try
			{
				bytes.resize(static_cast<size_t>(end));
			}
			catch (const std::exception&)
			{
				return false;
			}

			input.seekg(0, std::ios::beg);
			size_t copied = 0;
			while (copied < bytes.size())
			{
				const size_t chunk = (std::min)(kCopyBufferSize, bytes.size() - copied);
				if (!input.read(reinterpret_cast<char*>(bytes.data() + copied),
					static_cast<std::streamsize>(chunk)))
				{
					bytes.clear();
					return false;
				}
				copied += chunk;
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

		bool ReadStreamRange(std::istream& input, uint64_t offset, uint64_t size,
			std::vector<uint8_t>& bytes)
		{
			bytes.clear();
			if (offset > static_cast<uint64_t>((std::numeric_limits<std::streamoff>::max)())
				|| size > static_cast<uint64_t>((std::numeric_limits<size_t>::max)())
				|| size > bytes.max_size())
				return false;
			try
			{
				bytes.resize(static_cast<size_t>(size));
			}
			catch (const std::exception&)
			{
				return false;
			}
			input.clear();
			input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
			if (!input)
				return false;
			size_t copied = 0;
			while (copied < bytes.size())
			{
				const size_t chunk = (std::min)(kCopyBufferSize,
					bytes.size() - copied);
				if (!input.read(reinterpret_cast<char*>(bytes.data() + copied),
					static_cast<std::streamsize>(chunk)))
				{
					bytes.clear();
					return false;
				}
				copied += chunk;
			}
			return true;
		}

		bool ComputeStreamRangeSHA256(std::istream& input, uint64_t offset,
			uint64_t size, std::array<uint8_t, 32>& digest)
		{
			digest = {};
			if (offset > static_cast<uint64_t>(
				(std::numeric_limits<std::streamoff>::max)()))
				return false;

			input.clear();
			input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
			if (!input)
				return false;

			Sha256 hasher;
			std::array<uint8_t, kCopyBufferSize> buffer{};
			uint64_t remaining = size;
			while (remaining > 0)
			{
				const size_t chunk = static_cast<size_t>((std::min)(remaining,
					static_cast<uint64_t>(buffer.size())));
				if (!input.read(reinterpret_cast<char*>(buffer.data()),
					static_cast<std::streamsize>(chunk)))
					return false;
				hasher.Update(std::span<const uint8_t>(buffer.data(), chunk));
				remaining -= chunk;
			}
			digest = hasher.Final();
			return true;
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

		bool ValidateManagedPackagePayload(const ManagedPackagePayload& payload,
			const std::unordered_set<uint64_t>* requiredScriptHandles,
			std::string& errorMessage)
		{
			if (payload.NativeApiVersion != Scripting::NativeApiVersion
				|| payload.ManagedApiVersion != Scripting::ManagedApiVersion
				|| payload.ScriptManifestVersion != Scripting::ScriptManifestVersion
				|| payload.TargetFramework != kManagedTargetFramework
				|| payload.RuntimeIdentifier != kManagedRuntimeIdentifier)
			{
				errorMessage = "Managed payload ABI, manifest, TFM, or RID is incompatible";
				return false;
			}
			if (!IsSafeBuildID(payload.BuildID)
				|| !IsLowerHex(payload.AssemblySHA256, 64)
				|| payload.Assembly.empty()
				|| payload.Assembly.size() > kMaximumManagedAssemblySize
				|| payload.Pdb.size() > kMaximumManagedPdbSize
				|| payload.ScriptManifestJson.empty()
				|| payload.ScriptManifestJson.size() > kMaximumScriptManifestSize)
			{
				errorMessage = "Managed payload sizes, build ID, or SHA-256 are invalid";
				return false;
			}
			if (payload.Assembly.size() < 2 || payload.Assembly[0] != 'M'
				|| payload.Assembly[1] != 'Z')
			{
				errorMessage = "Assembly-CSharp.dll is not a PE image";
				return false;
			}
			if (!payload.Pdb.empty() && (payload.Pdb.size() < 4
				|| payload.Pdb[0] != 'B' || payload.Pdb[1] != 'S'
				|| payload.Pdb[2] != 'J' || payload.Pdb[3] != 'B'))
			{
				errorMessage = "Assembly-CSharp.pdb is not a portable PDB";
				return false;
			}
			const std::string actualHash = ComputeSHA256(payload.Assembly);
			if (actualHash != payload.AssemblySHA256)
			{
				errorMessage = "Assembly-CSharp.dll SHA-256 does not match the envelope";
				return false;
			}

			std::unordered_set<uint64_t> manifestHandles;
			if (!ValidateScriptManifest(payload.ScriptManifestJson, manifestHandles,
				errorMessage))
				return false;
			std::string embeddedManifest;
			if (!ExtractEmbeddedScriptManifest(payload.Assembly, embeddedManifest,
				errorMessage) || embeddedManifest != payload.ScriptManifestJson)
			{
				if (errorMessage.empty())
					errorMessage = "Envelope manifest does not match Assembly-CSharp.dll";
				return false;
			}
			if (requiredScriptHandles)
			{
				for (const uint64_t handle : *requiredScriptHandles)
				{
					if (manifestHandles.find(handle) == manifestHandles.end())
					{
						errorMessage = "Script manifest does not contain attached AssetHandle "
							+ std::to_string(handle);
						return false;
					}
				}
			}
			return true;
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

		template<typename UInt>
		bool ReadLittleEndian(std::span<const uint8_t> bytes, size_t& cursor,
			UInt& value)
		{
			static_assert(std::is_unsigned_v<UInt>);
			if (cursor > bytes.size() || sizeof(UInt) > bytes.size() - cursor)
				return false;
			value = 0;
			for (size_t index = 0; index < sizeof(UInt); ++index)
				value |= static_cast<UInt>(bytes[cursor + index]) << (index * 8);
			cursor += sizeof(UInt);
			return true;
		}

		bool ReadEnvelopeString(std::span<const uint8_t> bytes, size_t& cursor,
			uint64_t length, std::string& value)
		{
			if (length > static_cast<uint64_t>((std::numeric_limits<size_t>::max)())
				|| cursor > bytes.size() || length > bytes.size() - cursor)
				return false;
			value.assign(reinterpret_cast<const char*>(bytes.data() + cursor),
				static_cast<size_t>(length));
			cursor += static_cast<size_t>(length);
			return value.find('\0') == std::string::npos;
		}

		bool ReadEnvelopeBytes(std::span<const uint8_t> bytes, size_t& cursor,
			uint64_t length, std::vector<uint8_t>& value)
		{
			if (length > static_cast<uint64_t>((std::numeric_limits<size_t>::max)())
				|| cursor > bytes.size() || length > bytes.size() - cursor)
				return false;
			value.assign(bytes.begin() + cursor,
				bytes.begin() + cursor + static_cast<size_t>(length));
			cursor += static_cast<size_t>(length);
			return true;
		}

		bool ParseManagedEnvelope(std::span<const uint8_t> envelope,
			ManagedPackagePayload& payload, std::string& errorMessage)
		{
			payload = {};
			if (envelope.size() < kManagedEnvelopeHeaderSize
				|| !std::equal(kManagedEnvelopeMagic.begin(), kManagedEnvelopeMagic.end(),
					envelope.begin()))
			{
				errorMessage = "Managed payload envelope magic/header is invalid";
				return false;
			}
			try
			{
				size_t cursor = kManagedEnvelopeMagic.size();
				uint32_t envelopeVersion = 0;
				uint32_t frameworkLength = 0;
				uint32_t runtimeLength = 0;
				uint32_t buildLength = 0;
				uint32_t hashLength = 0;
				uint64_t manifestLength = 0;
				uint64_t assemblyLength = 0;
				uint64_t pdbLength = 0;
				if (!ReadLittleEndian(envelope, cursor, envelopeVersion)
					|| !ReadLittleEndian(envelope, cursor, payload.NativeApiVersion)
					|| !ReadLittleEndian(envelope, cursor, payload.ManagedApiVersion)
					|| !ReadLittleEndian(envelope, cursor, payload.ScriptManifestVersion)
					|| !ReadLittleEndian(envelope, cursor, frameworkLength)
					|| !ReadLittleEndian(envelope, cursor, runtimeLength)
					|| !ReadLittleEndian(envelope, cursor, buildLength)
					|| !ReadLittleEndian(envelope, cursor, hashLength)
					|| !ReadLittleEndian(envelope, cursor, manifestLength)
					|| !ReadLittleEndian(envelope, cursor, assemblyLength)
					|| !ReadLittleEndian(envelope, cursor, pdbLength)
					|| envelopeVersion != kManagedEnvelopeVersion
					|| cursor != kManagedEnvelopeHeaderSize
					|| frameworkLength > 64 || runtimeLength > 64
					|| buildLength > 128 || hashLength != 64
					|| manifestLength > kMaximumScriptManifestSize
					|| assemblyLength == 0
					|| assemblyLength > kMaximumManagedAssemblySize
					|| pdbLength > kMaximumManagedPdbSize
					|| !ReadEnvelopeString(envelope, cursor, frameworkLength,
						payload.TargetFramework)
					|| !ReadEnvelopeString(envelope, cursor, runtimeLength,
						payload.RuntimeIdentifier)
					|| !ReadEnvelopeString(envelope, cursor, buildLength,
						payload.BuildID)
					|| !ReadEnvelopeString(envelope, cursor, hashLength,
						payload.AssemblySHA256)
					|| !ReadEnvelopeString(envelope, cursor, manifestLength,
						payload.ScriptManifestJson)
					|| !ReadEnvelopeBytes(envelope, cursor, assemblyLength,
						payload.Assembly)
					|| !ReadEnvelopeBytes(envelope, cursor, pdbLength, payload.Pdb)
					|| cursor != envelope.size())
				{
					errorMessage = "Managed payload envelope fields or lengths are invalid";
					return false;
				}
			}
			catch (const std::exception& error)
			{
				errorMessage = std::string("Could not parse managed payload envelope: ")
					+ error.what();
				return false;
			}
			return ValidateManagedPackagePayload(payload, nullptr, errorMessage);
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

		bool IsCurrentAsset(AssetDatabase& database,
			const AssetMetadata& metadata, AssetType expectedType)
		{
			if (metadata.IsMissing || metadata.Type != expectedType
				|| static_cast<uint64_t>(metadata.Handle) == 0)
				return false;
			const std::optional<AssetMetadata> current =
				database.GetMetadataSnapshot(metadata.FilePath);
			return current && current->Handle == metadata.Handle
				&& !current->IsMissing && current->Type == expectedType;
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
			if (rawHandle == kManagedPayloadHandle || rawHandle == ModulePackage::Handle)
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

		template<typename ArtifactData, AssetType ExpectedType, typename Decoder>
		DecodedAssetLoadResult<ArtifactData, ExpectedType> DecodeLoadedArtifact(
			AssetLoadResult loaded, Decoder&& decoder)
		{
			DecodedAssetLoadResult<ArtifactData, ExpectedType> result;
			result.Status = loaded.Status;
			result.Handle = loaded.Artifact.Handle;
			result.Type = loaded.Artifact.Type;
			result.ArtifactKey = std::move(loaded.Artifact.ArtifactKey);
			result.Format = std::move(loaded.Artifact.Format);
			result.SubAssets = std::move(loaded.Artifact.SubAssets);
			result.DependencyKeys = std::move(loaded.Artifact.DependencyKeys);
			result.FromCache = loaded.Artifact.FromCache;
			result.Error = std::move(loaded.Error);
			if (result.Status != AssetLoadStatus::Success)
				return result;
			if (result.Type != ExpectedType)
			{
				result.Status = AssetLoadStatus::UnsupportedType;
				result.Error = "asset type does not match the requested decoded loader";
				return result;
			}
			std::string decodeError;
			if (!decoder(std::move(loaded.Artifact.Bytes), result.Asset, decodeError))
			{
				result.Status = AssetLoadStatus::ImportFailed;
				result.Error = decodeError.empty()
					? "imported artifact failed typed decoding" : std::move(decodeError);
			}
			return result;
		}

	}

	AssetManager& AssetManager::Get()
	{
		static AssetManager manager;
		return manager;
	}

	bool AssetManager::Initialize(const std::filesystem::path& assetRoot,
		const std::filesystem::path& libraryRoot)
	{
		if (AssetJobSystem::Get().IsWorkerThread())
		{
			TC_Core_Error("AssetManager cannot be initialized from an asset worker thread");
			return false;
		}
		Shutdown();
		if (assetRoot.empty() || libraryRoot.empty())
		{
			TC_Core_Error("AssetManager requires non-empty Assets and Library roots");
			return false;
		}

		AssetImportCoordinatorOptions importOptions;
		importOptions.Backend = RendererAPI::GetAPI() == RendererAPI::API::Vulkan ? "vulkan" : "opengl";
		m_RegistryInitialized = m_Registry.Initialize(assetRoot, libraryRoot);
		if (!m_RegistryInitialized)
		{
			m_Registry.Shutdown();
			TC_Core_Error("Failed to initialize the asset registry for '{0}'", PathToUTF8(assetRoot));
		}
		else if (!m_Database.Initialize(m_Registry, libraryRoot))
		{
			m_Registry.Shutdown();
			m_RegistryInitialized = false;
			TC_Core_Error("Failed to initialize the asset database for '{0}'",
				PathToUTF8(assetRoot));
		}
		else if (!m_ImportCoordinator.Initialize(m_Registry, m_Database, assetRoot, importOptions) ||
			!m_ImportCoordinator.Start())
		{
			// Import remains usable through explicit calls if the authoring-only
			// monitor cannot start.
			m_ImportCoordinator.Shutdown();
			TC_Core_Warn("Asset file monitoring is unavailable for '{0}'",
				PathToUTF8(assetRoot));
		}
		if (m_RegistryInitialized)
			EnableAsyncLoads();
		return m_RegistryInitialized;
	}

	bool AssetManager::SetProject(const Ref<Project>& project)
	{
		if (AssetJobSystem::Get().IsWorkerThread())
		{
			TC_Core_Error("AssetManager project changes are not allowed from an asset worker thread");
			return false;
		}
		if (!project || project->GetProjectPath().empty())
		{
			Shutdown();
			return project == nullptr;
		}
		if (!Initialize(project->GetAssetPath(), project->GetLibraryPath()))
			return false;
		m_AuthoringProject = project;
		m_UsesProjectConfiguration = true;

		BuildSettings repaired = project->GetBuildSettings();
		bool changed = false;
		for (BuildSceneSettings& scene : repaired.Scenes)
		{
			const std::optional<AssetMetadata> metadata =
				m_Database.GetMetadataSnapshot(scene.Handle);
			if (metadata && IsCurrentAsset(m_Database, *metadata, AssetType::Scene)
				&& metadata->FilePath != scene.PathHint)
			{
				scene.PathHint = metadata->FilePath;
				changed = true;
			}
		}
		if (changed && !project->SetBuildSettings(repaired))
			TC_Core_Warn("Build scene paths were resolved by Handle, but BuildSettings.json could not be repaired");
		return true;
	}

	std::optional<uint32_t> AssetManager::GetCookedBuildSceneIndex(AssetHandle handle) const
	{
		if (!IsCookedPackageMounted() || static_cast<uint64_t>(handle) == 0)
			return std::nullopt;
		const auto found = std::find(m_CookedBuildSceneHandles.begin(),
			m_CookedBuildSceneHandles.end(), handle);
		if (found == m_CookedBuildSceneHandles.end())
			return std::nullopt;
		return static_cast<uint32_t>(std::distance(m_CookedBuildSceneHandles.begin(), found));
	}

	AssetHandle AssetManager::GetCookedBuildSceneHandle(uint32_t index) const
	{
		if (!IsCookedPackageMounted() || index >= m_CookedBuildSceneHandles.size())
			return AssetHandle(0);
		return m_CookedBuildSceneHandles[index];
	}

	Physics2DSettings AssetManager::GetPhysics2DSettings() const
	{
		if (IsCookedPackageMounted())
			return m_CookedPhysics2DSettings;
		if (const Ref<Project> project = m_AuthoringProject.lock())
			return project->GetSettings().Physics2D;
		return Physics2DSettings{};
	}

	void AssetManager::Shutdown()
	{
		if (!StopAndWaitForAsyncLoads())
		{
			TC_Core_Error("AssetManager shutdown was rejected on an asset worker thread");
			return;
		}
		m_ImportCoordinator.Shutdown();
		ReleaseAll();
		{
			std::lock_guard<std::mutex> lock(m_CookedPackageMutex);
			m_CookedPackageStream.close();
			m_CookedPackageStream.clear();
		}
		m_CookedEntries.clear();
		m_CookedPackagePath.clear();
		m_CookedPackageSize = 0;
		m_CookedPackageVersion = 0;
		m_CookedEntrySceneHandle = AssetHandle(0);
		m_CookedBuildSceneHandles.clear();
		m_CookedPhysics2DSettings = Physics2DSettings{};
		m_CookedPlayerSettings = PlayerSettings{};
		m_CookedManagedPayload.reset();
		m_CookedModulePayload.clear();
		m_ManagedCookPayloadOverride.reset();
		m_AuthoringProject.reset();
		m_UsesProjectConfiguration = false;
		m_Database.Shutdown();
		m_Registry.Shutdown();
		m_RegistryInitialized = false;
	}

	bool AssetManager::BeginAsyncLoad()
	{
		std::lock_guard lock(m_AsyncLoadMutex);
		if (!m_AcceptingAsyncLoads)
			return false;
		++m_AsyncLoadsInFlight;
		return true;
	}

	void AssetManager::FinishAsyncLoad() noexcept
	{
		bool becameIdle = false;
		{
			std::lock_guard lock(m_AsyncLoadMutex);
			if (m_AsyncLoadsInFlight == 0)
				return;
			becameIdle = --m_AsyncLoadsInFlight == 0;
		}
		if (becameIdle)
			m_AsyncLoadsIdle.notify_all();
	}

	void AssetManager::EnableAsyncLoads()
	{
		std::lock_guard lock(m_AsyncLoadMutex);
		m_AcceptingAsyncLoads = true;
	}

	bool AssetManager::StopAndWaitForAsyncLoads()
	{
		if (AssetJobSystem::Get().IsWorkerThread())
			return false;
		std::unique_lock lock(m_AsyncLoadMutex);
		m_AcceptingAsyncLoads = false;
		m_AsyncLoadsIdle.wait(lock,
			[this]() { return m_AsyncLoadsInFlight == 0; });
		return true;
	}

	bool AssetManager::Refresh(bool invalidateRuntimeResources)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted())
			return false;
		const auto before = invalidateRuntimeResources ? AssetRegistry::AssetMap{} : m_Registry.GetAssets();
		if (invalidateRuntimeResources)
			m_ImportCoordinator.CancelPendingImports();
		const bool complete = m_Database.RefreshRegistry();
		// Refresh may apply a safe partial scan while reporting damaged sidecars.
		// Any such metadata change must invalidate both successful and missing loads.
		// Script discovery runs several times per second. Dropping the font atlas
		// on every unchanged scan leaves blank frames until async publication.
		// Changed identities (including partial scans) must still invalidate caches;
		// source-only edits are published by the import coordinator per handle.
		if (invalidateRuntimeResources || before != m_Registry.GetAssets())
			ReleaseAll();
		return complete;
	}

	AssetHandle AssetManager::ImportAsset(const std::filesystem::path& path)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted())
			return AssetHandle(0);
		m_ImportCoordinator.CancelPendingImports();
		const AssetHandle handle = m_Registry.ImportAsset(path);
		// ImportAsset may perform a full registry refresh (for example when a
		// duplicate UUID appears or is resolved). A handle can therefore acquire a
		// different path even when the requested path has no before/after record.
		// Invalidate all typed instances so cached bytes can never cross identities.
		ReleaseAll();
		return handle;
	}

	bool AssetManager::SetImportSettings(AssetHandle handle,
		const AssetImportSettings& settings)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted() ||
			static_cast<uint64_t>(handle) == 0)
			return false;
		m_ImportCoordinator.CancelPendingImports();
		if (!m_Registry.SetImportSettings(handle, settings))
			return false;
		Release(handle);
		(void)m_ImportCoordinator.RequestReimport(handle);
		return true;
	}

	size_t AssetManager::PumpImportCoordinator(
		const AssetImportCoordinator::Callback& callback)
	{
		return m_ImportCoordinator.PumpMainThread(
			[this, &callback](const AssetImportEvent& event)
			{
				++m_ImportRevision;
				if (static_cast<uint64_t>(event.Handle) != 0)
				{
					RecordImportHandleChangeLocked(event.Handle);
					Release(event.Handle);
				}
				else
				{
					m_GlobalImportResetRevision = m_ImportRevision;
					m_ImportChangeLog.clear();
				}
				if (callback)
					callback(event);
			});
	}

	AssetLoadResult AssetManager::LoadImportedArtifact(AssetHandle handle,
		AssetLoadOptions options)
	{
		if (IsCookedPackageMounted())
		{
			AssetLoadResult result;
			AssetType type = AssetType::None;
			if (!ReadAssetBytes(handle, result.Artifact.Bytes, &type))
			{
				result.Status = AssetLoadStatus::NotFound;
				result.Error = "asset handle is not present in the cooked package";
				return result;
			}
			// Pixel-sized whole textures cook as a full-image Sprite envelope.
			// Raw-texture consumers see the embedded texture payload instead,
			// so the PixelsPerUnit default never changes how a texture entry
			// loads for non-sprite uses (HDR panoramas, material textures).
			if (type == AssetType::Texture2D)
			{
				ResolvedSpriteAsset envelope;
				std::span<const uint8_t> embedded;
				if (ParseCookedSpriteSubAsset(result.Artifact.Bytes, envelope,
					embedded))
					result.Artifact.Bytes.assign(embedded.begin(), embedded.end());
			}
			result.Status = AssetLoadStatus::Success;
			result.Artifact.Handle = handle;
			result.Artifact.Type = type;
			result.Artifact.Format = "cooked/tcpak";
			return result;
		}
		if (FindBuiltInFontAsset(handle))
		{
			AssetLoadResult result;
			if (options.Cancellation
				&& options.Cancellation->IsCancellationRequested())
			{
				result.Status = AssetLoadStatus::Cancelled;
				result.Error = "asset load was cancelled";
				return result;
			}
			const std::filesystem::path source = GetBuiltInFontAssetPath(handle);
			if (source.empty() || !ReadWholeFile(source, result.Artifact.Bytes))
			{
				result.Status = AssetLoadStatus::SourceReadFailed;
				result.Error = "engine Font source is missing or unreadable";
				return result;
			}
			if (options.Cancellation
				&& options.Cancellation->IsCancellationRequested())
			{
				result.Artifact.Bytes.clear();
				result.Status = AssetLoadStatus::Cancelled;
				result.Error = "asset load was cancelled";
				return result;
			}
			result.Status = AssetLoadStatus::Success;
			result.Artifact.Handle = handle;
			result.Artifact.Type = AssetType::Font;
			result.Artifact.SourceSHA256 = ComputeSHA256(result.Artifact.Bytes);
			result.Artifact.Format = "font/ttf";
			return result;
		}
		if (!m_RegistryInitialized)
		{
			AssetLoadResult result;
			result.Status = AssetLoadStatus::NotInitialized;
			result.Error = "asset registry is not initialized";
			return result;
		}
		return m_Database.LoadArtifact(handle, std::move(options));
	}

	std::future<AssetLoadResult> AssetManager::LoadImportedArtifactAsync(
		AssetHandle handle, AssetLoadOptions options)
	{
		if (!BeginAsyncLoad())
		{
			AssetLoadResult result;
			result.Status = AssetLoadStatus::NotInitialized;
			result.Error = "asset manager is not accepting asynchronous loads";
			std::promise<AssetLoadResult> promise;
			std::future<AssetLoadResult> future = promise.get_future();
			promise.set_value(std::move(result));
			return future;
		}

		if (!IsCookedPackageMounted())
		{
			try
			{
				if (m_RegistryInitialized && !FindBuiltInFontAsset(handle))
				{
					std::future<AssetLoadResult> future =
						m_Database.LoadArtifactAsync(handle, std::move(options));
					// The database owns the task after successful submission and its
					// shutdown gate protects the registry for the rest of the load.
					FinishAsyncLoad();
					return future;
				}
				std::promise<AssetLoadResult> promise;
				std::future<AssetLoadResult> future = promise.get_future();
				promise.set_value(LoadImportedArtifact(handle, std::move(options)));
				FinishAsyncLoad();
				return future;
			}
			catch (...)
			{
				FinishAsyncLoad();
				throw;
			}
		}
		uint64_t reservation = 0;
		const auto entry = m_CookedEntries.find(handle);
		if (entry != m_CookedEntries.end())
			reservation = entry->second.Size;
		try
		{
			return AssetJobSystem::Get().Submit(reservation,
				[this, handle, options = std::move(options)]() mutable
				{
					try
					{
						AssetLoadResult result = LoadImportedArtifact(handle,
							std::move(options));
						FinishAsyncLoad();
						return result;
					}
					catch (...)
					{
						FinishAsyncLoad();
						throw;
					}
				});
		}
		catch (...)
		{
			FinishAsyncLoad();
			throw;
		}
	}

    Ref<const MaterialArtifact> AssetManager::GetRuntimeMaterial(AssetHandle handle) {
        if (static_cast<uint64_t>(handle)==0) return {};
        if (const auto found=m_MaterialCache.find(handle); found!=m_MaterialCache.end()) return found->second;
        auto result=LoadMaterial(handle);
        Ref<const MaterialArtifact> material;
        if(result.Succeeded()) material=std::make_shared<MaterialArtifact>(std::move(result.Asset));
        else TC_Core_Warn("Material {0} could not be loaded: {1}",static_cast<uint64_t>(handle),result.Error);
        m_MaterialCache[handle]=material; return material;
    }

	bool AssetManager::SetMaterialParameterOverride(AssetHandle handle,
		std::string_view name, MaterialParameterType type,
		const std::array<uint32_t, 4>& rawValue, std::string& error)
	{
		if (name.empty() || name.size() > 256)
		{
			error = "material parameter name must be 1-256 bytes";
			return false;
		}
		if (type < MaterialParameterType::Bool || type > MaterialParameterType::Float4)
		{
			error = "material parameter type is invalid";
			return false;
		}
		const Ref<const MaterialArtifact> current = GetRuntimeMaterial(handle);
		if (!current)
		{
			error = "material could not be loaded";
			return false;
		}
		// Copy-on-write: a frame that already captured the previous Ref keeps
		// drawing with consistent values, and the new pointer starts a new batch.
		auto updated = std::make_shared<MaterialArtifact>(*current);
		auto found = std::find_if(updated->Parameters.begin(), updated->Parameters.end(),
			[&](const MaterialParameter& parameter) { return parameter.Name == name; });
		if (found == updated->Parameters.end())
		{
			MaterialParameter parameter;
			parameter.Name = std::string(name);
			parameter.Type = type;
			updated->Parameters.push_back(std::move(parameter));
			found = std::prev(updated->Parameters.end());
		}
		else if (found->Type != type)
		{
			error = "material parameter '" + std::string(name)
				+ "' has a different type";
			return false;
		}
		found->RawValue = rawValue;
		m_MaterialCache[handle] = std::move(updated);
		m_OverriddenMaterials.insert(handle);
        ++m_MaterialOverrideRevision;
		RecordMaterialHandleChangeLocked(handle);
		return true;
	}

	bool AssetManager::SetMaterialTextureOverride(AssetHandle handle,
		std::string_view name, AssetHandle texture, std::string& error)
	{
		if (name.empty() || name.size() > 256)
		{
			error = "material texture name must be 1-256 bytes";
			return false;
		}
		const Ref<const MaterialArtifact> current = GetRuntimeMaterial(handle);
		if (!current)
		{
			error = "material could not be loaded";
			return false;
		}
		auto updated = std::make_shared<MaterialArtifact>(*current);
		auto found = std::find_if(updated->Textures.begin(), updated->Textures.end(),
			[&](const MaterialTextureBinding& binding) { return binding.Name == name; });
		if (found == updated->Textures.end())
			updated->Textures.push_back({ std::string(name), texture });
		else
			found->Texture = texture;
		m_MaterialCache[handle] = std::move(updated);
		m_OverriddenMaterials.insert(handle);
        ++m_MaterialOverrideRevision;
		RecordMaterialHandleChangeLocked(handle);
		return true;
	}

	void AssetManager::ClearMaterialOverrides()
	{
        if (!m_OverriddenMaterials.empty())
		{
			++m_MaterialOverrideRevision;
			for (const AssetHandle handle : m_OverriddenMaterials)
			{
				RecordMaterialHandleChangeLocked(handle);
				m_MaterialCache.erase(handle);
			}
		}
		m_OverriddenMaterials.clear();
	}

	DecodedMaterialLoadResult AssetManager::LoadMaterial(AssetHandle handle,
		AssetLoadOptions options)
	{
		return DecodeLoadedArtifact<MaterialArtifact, AssetType::Material>(
			LoadImportedArtifact(handle, std::move(options)),
			[](std::vector<uint8_t>&& bytes, MaterialArtifact& artifact,
				std::string& error)
			{
				return DecodeMaterialArtifact(bytes, artifact, error);
			});
	}

	std::future<DecodedMaterialLoadResult> AssetManager::LoadMaterialAsync(
		AssetHandle handle, AssetLoadOptions options)
	{
		std::future<AssetLoadResult> untyped = LoadImportedArtifactAsync(handle,
			std::move(options));
		return AssetJobSystem::Get().Submit(0,
			[untyped = std::move(untyped)]() mutable
			{
				return DecodeLoadedArtifact<MaterialArtifact, AssetType::Material>(
					untyped.get(),
					[](std::vector<uint8_t>&& bytes, MaterialArtifact& artifact,
						std::string& error)
					{
						return DecodeMaterialArtifact(bytes, artifact, error);
					});
			});
	}

	DecodedMeshLoadResult AssetManager::LoadMesh(AssetHandle handle,
		AssetLoadOptions options)
	{
		return DecodeLoadedArtifact<MeshArtifact, AssetType::Mesh>(
			LoadImportedArtifact(handle, std::move(options)),
			[](std::vector<uint8_t>&& bytes, MeshArtifact& artifact,
				std::string& error)
			{
				return DecodeMeshArtifact(std::move(bytes), artifact, error);
			});
	}

	std::future<DecodedMeshLoadResult> AssetManager::LoadMeshAsync(
		AssetHandle handle, AssetLoadOptions options)
	{
		std::future<AssetLoadResult> untyped = LoadImportedArtifactAsync(handle,
			std::move(options));
		return AssetJobSystem::Get().Submit(0,
			[untyped = std::move(untyped)]() mutable
			{
				return DecodeLoadedArtifact<MeshArtifact, AssetType::Mesh>(
					untyped.get(),
					[](std::vector<uint8_t>&& bytes, MeshArtifact& artifact,
						std::string& error)
					{
						return DecodeMeshArtifact(std::move(bytes), artifact, error);
					});
			});
	}

	bool AssetManager::RequestCookedTexture(AssetHandle handle, bool prioritize)
	{
		if (!IsCookedPackageMounted() || static_cast<uint64_t>(handle) == 0)
			return false;
		const auto cooked = m_CookedEntries.find(handle);
		if (cooked == m_CookedEntries.end()
			|| cooked->second.Type != AssetType::Texture2D)
			return false;
		const AssetJobSystem::Limits limits = AssetJobSystem::Get().GetLimits();
		if (cooked->second.Size == 0
			|| cooked->second.Size > limits.MemoryBudgetBytes
			|| cooked->second.Size > static_cast<uint64_t>(
				(std::numeric_limits<int>::max)()))
		{
			std::lock_guard lock(m_TextureStreamingMutex);
			m_TextureFailures.emplace(handle,
				"texture artifact exceeds the streaming memory budget");
			return false;
		}

		{
			std::lock_guard lock(m_TextureStreamingMutex);
			if (m_TexturePending.contains(handle)
				|| m_TextureFailures.contains(handle))
				return true;
			if (m_TextureBacklogSet.contains(handle))
			{
				if (prioritize && (m_TexturePreloadBacklog.empty()
					|| m_TexturePreloadBacklog.front() != handle))
				{
					const auto existing = std::find(m_TexturePreloadBacklog.begin(),
						m_TexturePreloadBacklog.end(), handle);
					if (existing != m_TexturePreloadBacklog.end())
					{
						m_TexturePreloadBacklog.erase(existing);
						m_TexturePreloadBacklog.push_front(handle);
						TC_Core_Assert(m_TexturePreloadBacklog.front() == handle,
							"visible texture was not promoted in the preload backlog");
					}
				}
				return true;
			}
			if (prioritize)
				m_TexturePreloadBacklog.push_front(handle);
			else
				m_TexturePreloadBacklog.push_back(handle);
			m_TextureBacklogSet.emplace(handle);
		}
		ScheduleTextureBacklog();
		return true;
	}

	void AssetManager::ScheduleTextureBacklog()
	{
		const AssetJobSystem::Limits limits = AssetJobSystem::Get().GetLimits();
		// Web executes jobs inline (zero workers). A second prepared texture
		// would wait for capacity on the same thread that must publish the first.
		const size_t maximumPending = (std::max<size_t>)(1,
			static_cast<size_t>(limits.WorkerCount) * 2);
		for (;;)
		{
			AssetHandle handle(0);
			uint64_t generation = 0;
			CookedEntry entry;
			std::filesystem::path packagePath;
			uint32_t packageVersion = 0;
			{
				std::lock_guard lock(m_TextureStreamingMutex);
				if (m_TexturePending.size() >= maximumPending
					|| m_TexturePreloadBacklog.empty())
					return;
				handle = m_TexturePreloadBacklog.front();
				m_TexturePreloadBacklog.pop_front();
				m_TextureBacklogSet.erase(handle);
				const auto found = m_CookedEntries.find(handle);
				if (found == m_CookedEntries.end()
					|| found->second.Type != AssetType::Texture2D)
					continue;
				entry = found->second;
				packagePath = m_CookedPackagePath;
				packageVersion = m_CookedPackageVersion;
				generation = m_TextureStreamingGeneration;
				m_TexturePending.emplace(handle);
				++m_TextureJobsInFlight;
			}

			bool scheduled = false;
			try
			{
				scheduled = AssetJobSystem::Get().TrySchedule(entry.Size,
					[this, handle, generation, packagePath = std::move(packagePath),
						offset = entry.Offset, size = entry.Size,
						expectedDigest = entry.SHA256Digest,
						verifyDigest = entry.HasSHA256Digest,
						requireArtifact = true]() mutable
					{
						try
						{
							PrepareCookedTexture(handle, generation,
								std::move(packagePath), offset, size, expectedDigest,
								verifyDigest, requireArtifact);
						}
						catch (const std::exception& exception)
						{
							std::lock_guard lock(m_TextureStreamingMutex);
							if (generation == m_TextureStreamingGeneration)
							{
								m_TexturePending.erase(handle);
								try { m_TextureFailures[handle] = exception.what(); }
								catch (...) {}
							}
							--m_TextureJobsInFlight;
							m_TextureStreamingIdle.notify_all();
						}
						catch (...)
						{
							std::lock_guard lock(m_TextureStreamingMutex);
							if (generation == m_TextureStreamingGeneration)
								m_TexturePending.erase(handle);
							--m_TextureJobsInFlight;
							m_TextureStreamingIdle.notify_all();
						}
					});
			}
			catch (const std::exception& exception)
			{
				TC_Core_Error("Could not queue texture preload {0}: {1}",
					static_cast<uint64_t>(handle), exception.what());
			}
			if (scheduled)
				continue;

			// The global executor is at its queue or memory limit. Put this request
			// back without waiting; a later application-frame pump will retry it.
			{
				std::lock_guard lock(m_TextureStreamingMutex);
				m_TexturePending.erase(handle);
				if (generation == m_TextureStreamingGeneration
					&& !m_TextureBacklogSet.contains(handle))
				{
					m_TexturePreloadBacklog.push_front(handle);
					m_TextureBacklogSet.emplace(handle);
				}
				--m_TextureJobsInFlight;
			}
			m_TextureStreamingIdle.notify_all();
			return;
		}
	}

	void AssetManager::PrepareCookedTexture(AssetHandle handle,
		uint64_t generation, std::filesystem::path packagePath, uint64_t offset,
		uint64_t size, const std::array<uint8_t, 32>& expectedDigest,
		bool verifyDigest, bool requireArtifact)
	{
		PreparedTexture prepared;
		prepared.Handle = handle;
		prepared.Generation = generation;
		prepared.SourcePath = std::move(packagePath);
		{
			std::lock_guard lock(m_TextureStreamingMutex);
			if (generation != m_TextureStreamingGeneration)
			{
				--m_TextureJobsInFlight;
				m_TextureStreamingIdle.notify_all();
				return;
			}
		}

		std::ifstream input(prepared.SourcePath, std::ios::binary);
		if (!input || !ReadStreamRange(input, offset, size, prepared.Bytes))
			prepared.Error = "texture artifact bytes could not be read";
		else if (verifyDigest
			&& ComputeSHA256Digest(prepared.Bytes) != expectedDigest)
		{
			prepared.Error =
				"texture artifact SHA-256 no longer matches its tcpak index";
			prepared.Bytes.clear();
		}
		else
		{
			ResolvedSpriteAsset sprite;
			std::span<const uint8_t> atlasBytes;
			if (ParseCookedSpriteSubAsset(prepared.Bytes, sprite, atlasBytes))
			{
				std::vector<uint8_t> payload(atlasBytes.begin(), atlasBytes.end());
				prepared.Bytes = std::move(payload);
				prepared.Sprite = sprite;
				prepared.HasSpriteDescriptor = true;
			}
			else
			{
				prepared.Sprite.TextureHandle = handle;
				prepared.HasSpriteDescriptor = true;
			}

			if (IsTextureArtifact(prepared.Bytes))
			{
				TextureArtifactView artifact;
				if (!ParseTextureArtifact(prepared.Bytes, artifact, prepared.Error))
					prepared.Bytes.clear();
				else
				{
					// Budget against the worst-case RGBA upload. BC3 may be uploaded
					// natively, but OpenGL's compatibility fallback decompresses it.
					for (const TextureArtifactMip& mip : artifact.Mips)
					{
						const uint64_t pixels = static_cast<uint64_t>(mip.Width)
							* static_cast<uint64_t>(mip.Height);
						if (pixels > ((std::numeric_limits<uint64_t>::max)()
							- prepared.EstimatedUploadBytes) / 4ULL)
						{
							prepared.Error = "texture mip upload size overflows uint64";
							prepared.Bytes.clear();
							prepared.EstimatedUploadBytes = 0;
							break;
						}
						prepared.EstimatedUploadBytes += pixels * 4ULL;
					}
				}
			}
			else if (requireArtifact)
			{
				prepared.Error = "current package contains a source image instead of a texture artifact";
				prepared.Bytes.clear();
			}
			else
				prepared.EstimatedUploadBytes = static_cast<uint64_t>(
					prepared.Bytes.size());
		}

		const AssetJobSystem::Limits limits = AssetJobSystem::Get().GetLimits();
		const uint64_t preparedBudget = (std::max<uint64_t>)(1024ULL * 1024ULL,
			limits.MemoryBudgetBytes / 2);
		const size_t preparedCountLimit = (std::max<size_t>)(1,
			static_cast<size_t>(limits.WorkerCount) * 2);
		const uint64_t byteCount = static_cast<uint64_t>(prepared.Bytes.size());
		std::unique_lock lock(m_TextureStreamingMutex);
		m_TextureStreamingCapacity.wait(lock, [&]()
		{
			if (generation != m_TextureStreamingGeneration)
				return true;
			if (m_PreparedTextures.empty() && byteCount <= limits.MemoryBudgetBytes)
				return true;
			return m_PreparedTextures.size() < preparedCountLimit
				&& byteCount <= preparedBudget
				&& m_PreparedTextureBytes <= preparedBudget - byteCount;
		});
		if (generation == m_TextureStreamingGeneration)
		{
			m_PreparedTextures.emplace_back(std::move(prepared));
			m_PreparedTextureBytes += byteCount;
		}
		--m_TextureJobsInFlight;
		lock.unlock();
		m_TextureStreamingIdle.notify_all();
	}

	size_t AssetManager::BeginCookedTexturePreload()
	{
		if (!IsCookedPackageMounted())
			return 0;
		std::vector<AssetHandle> handles;
		handles.reserve(m_CookedEntries.size());
		for (const auto& [handle, entry] : m_CookedEntries)
			if (entry.Type == AssetType::Texture2D)
				handles.push_back(handle);
		std::sort(handles.begin(), handles.end(), [](AssetHandle left,
			AssetHandle right)
		{
			return static_cast<uint64_t>(left) < static_cast<uint64_t>(right);
		});
		size_t requested = 0;
		for (const AssetHandle handle : handles)
		{
			if (m_TextureCache.contains(handle))
				continue;
			std::lock_guard lock(m_TextureStreamingMutex);
			if (m_TexturePending.contains(handle)
				|| m_TextureBacklogSet.contains(handle)
				|| m_TextureFailures.contains(handle))
				continue;
			m_TexturePreloadBacklog.push_back(handle);
			m_TextureBacklogSet.emplace(handle);
			++requested;
		}
		ScheduleTextureBacklog();
		return requested;
	}

	size_t AssetManager::PumpTexturePublishes(uint32_t maximumUploads,
        uint64_t maximumUploadBytes, double maximumMilliseconds)
    {
        TC_PROFILE_SCOPE("Texture upload queue");
        if (!maximumUploads || !maximumUploadBytes || !std::isfinite(maximumMilliseconds) || maximumMilliseconds <= 0) return 0;
        const auto start = std::chrono::steady_clock::now();
        uint64_t selectedUploadBytes = 0;
        size_t published = 0;
        uint32_t attempted = 0;
        while (attempted < maximumUploads)
        {
            if (attempted && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() >= maximumMilliseconds) break;
            PreparedTexture prepared;
            {
                std::lock_guard lock(m_TextureStreamingMutex);
                if (m_PreparedTextures.empty()) break;
                const uint64_t next = m_PreparedTextures.front().EstimatedUploadBytes;
                if (attempted && (next > maximumUploadBytes || selectedUploadBytes > maximumUploadBytes - next)) break;
                // One oversized atomic texture is admitted to prevent starvation.
                if (next > maximumUploadBytes) ++m_OversizedUploads;
                selectedUploadBytes += next;
                m_PreparedTextureBytes -= m_PreparedTextures.front().Bytes.size();
                prepared = std::move(m_PreparedTextures.front());
                m_PreparedTextures.pop_front();
            }
            ++attempted;
            m_TextureStreamingCapacity.notify_all();

			{
				std::lock_guard lock(m_TextureStreamingMutex);
				if (prepared.Generation != m_TextureStreamingGeneration
					|| !m_TexturePending.contains(prepared.Handle))
					continue;
			}

			Ref<Texture2D> texture;
			if (prepared.Error.empty() && !prepared.Bytes.empty())
			{
				try
				{
					texture = Texture2D::Create(prepared.Bytes.data(),
						prepared.Bytes.size(), prepared.SourcePath);
				}
				catch (const std::exception& exception)
				{
					prepared.Error = exception.what();
				}
				catch (...)
				{
					prepared.Error = "unknown error while publishing texture to the GPU";
				}
			}
			std::lock_guard lock(m_TextureStreamingMutex);
			if (prepared.Generation != m_TextureStreamingGeneration
				|| !m_TexturePending.contains(prepared.Handle))
				continue;
			m_TexturePending.erase(prepared.Handle);
			if (texture && texture->IsLoaded())
			{
				m_TextureCache[prepared.Handle] = std::move(texture);
				++m_TextureCacheRevision;
				RecordTextureHandleChangeLocked(prepared.Handle);
				if (prepared.HasSpriteDescriptor)
					m_SpriteDescriptorCache[prepared.Handle] = prepared.Sprite;
				m_TextureFailures.erase(prepared.Handle);
				++published;
			}
			else
			{
				std::string error = prepared.Error.empty()
					? "texture artifact could not be published to the GPU"
					: std::move(prepared.Error);
				m_TextureFailures[prepared.Handle] = error;
				TC_Core_Warn("Using the missing texture for asset {0}: {1}",
					static_cast<uint64_t>(prepared.Handle), error);
			}
		}

        {
            std::lock_guard lock(m_TextureStreamingMutex);
            m_LastPublishMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            m_PeakPublishMilliseconds = std::max(m_PeakPublishMilliseconds, m_LastPublishMilliseconds);
            if (m_LastPublishMilliseconds > maximumMilliseconds) ++m_PublishOverruns;
        }
        ScheduleTextureBacklog();
        return published;
    }

	TextureStreamingStats AssetManager::GetTextureStreamingStats() const
	{
		std::lock_guard lock(m_TextureStreamingMutex);
		return { m_TexturePreloadBacklog.size(), m_TexturePending.size(),
			m_PreparedTextures.size(), m_PreparedTextureBytes,
			m_TextureJobsInFlight, m_LastPublishMilliseconds, m_PeakPublishMilliseconds,
            m_PublishOverruns, m_OversizedUploads };
	}

	void AssetManager::CancelTextureStreaming(bool waitForJobs)
	{
		std::unique_lock lock(m_TextureStreamingMutex);
		++m_TextureStreamingGeneration;
		++m_TextureCacheRevision;
		m_GlobalTextureResetRevision = m_TextureCacheRevision;
		m_TextureChangeLog.clear();
		m_TexturePreloadBacklog.clear();
		m_TextureBacklogSet.clear();
		m_TexturePending.clear();
		m_PreparedTextures.clear();
		m_PreparedTextureBytes = 0;
		m_TextureFailures.clear();
		lock.unlock();
		m_TextureStreamingCapacity.notify_all();
		if (!waitForJobs)
			return;
		lock.lock();
		m_TextureStreamingIdle.wait(lock,
			[this]() { return m_TextureJobsInFlight == 0; });
	}

	Ref<Texture2D> AssetManager::GetMissingTexture()
	{
		if (m_MissingTexture && m_MissingTexture->IsLoaded())
			return m_MissingTexture;

		m_MissingTexture = Texture2D::Create(2, 2);
		if (!m_MissingTexture || !m_MissingTexture->IsLoaded())
		{
			TC_Core_Error("Failed to create the missing-asset texture");
			m_MissingTexture.reset();
			return nullptr;
		}

		constexpr std::array<uint8_t, 16> pixels = {
			255, 0, 255, 255,   0, 0, 0, 255,
			0, 0, 0, 255,       255, 0, 255, 255
		};
		m_MissingTexture->SetData(pixels.data(), static_cast<uint32_t>(pixels.size()));
		return m_MissingTexture;
	}

	Ref<Texture2D> AssetManager::CacheMissingTexture(AssetHandle handle, const char* reason)
	{
		if (static_cast<uint64_t>(handle) != 0)
		{
			TC_Core_Warn("Using the missing texture for asset {0}: {1}",
				static_cast<uint64_t>(handle), reason ? reason : "asset is unavailable");
			std::lock_guard lock(m_TextureStreamingMutex);
			m_TextureFailures[handle] = reason ? reason : "asset is unavailable";
		}
		Ref<Texture2D> missing = GetMissingTexture();
		if (static_cast<uint64_t>(handle) != 0 && missing)
			m_TextureCache[handle] = missing;
		return missing;
	}

	bool AssetManager::ResolveTextureLoadHandle(AssetHandle handle, AssetHandle& resolved) const
	{
		resolved = handle;
		if (static_cast<uint64_t>(handle) == 0) return false;
		if (IsCookedPackageMounted())
		{
			const auto entry = m_CookedEntries.find(handle);
			return entry != m_CookedEntries.end() && entry->second.Type == AssetType::Texture2D;
		}
		if (FindBuiltInSpriteAsset(handle)) return true;
		if (!m_RegistryInitialized) return false;
		const AssetSubAsset* child = nullptr;
		const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
		if (!metadata) metadata = m_Registry.GetSubAssetOwner(handle, &child);
		if (!metadata || metadata->IsMissing || !m_Registry.IsCurrentAsset(metadata->Handle)
			|| (child ? child->Type : metadata->Type) != AssetType::Texture2D) return false;
		// LoadTexture and Release cache authoring sprite children by their requested
		// handle. The owner is used only to validate identity and read the artifact.
		return true;
	}

    bool AssetManager::ResolveRigChild(AssetHandle handle,AssetType expected,AssetHandle& owner,std::string& name) const {
        owner=AssetHandle(0);name.clear();
        if(!uint64_t(handle))return false;
        if(IsCookedPackageMounted()){
            std::vector<uint8_t> bytes;AssetType type;
            if(!ReadAssetBytes(handle,bytes,&type) || type!=expected || bytes.size()<13 || bytes.size()>4108
                || std::memcmp(bytes.data(),"TCR1",4)!=0)return false;
            uint64_t id=0;for(int j=0;j<8;++j)id|=uint64_t(bytes[4+j])<<(j*8);
            owner=AssetHandle(id);name.assign(reinterpret_cast<const char*>(bytes.data()+12),bytes.size()-12);
            return id!=0;
        }
        const AssetSubAsset* child=nullptr;
        auto metadata=m_Registry.GetSubAssetOwner(handle,&child);
        if(!metadata || !child || metadata->Type!=AssetType::Mesh || child->Type!=expected)return false;
        owner=metadata->Handle;name=child->Name;return true;
    }

	TextureLoadState AssetManager::GetTextureLoadState(AssetHandle handle) const
	{
		AssetHandle resolved;
		if (!ResolveTextureLoadHandle(handle, resolved)) return TextureLoadState::Invalid;
		const auto cached = m_TextureCache.find(resolved);
		if (cached != m_TextureCache.end())
			return cached->second && cached->second != m_MissingTexture && cached->second->IsLoaded()
				? TextureLoadState::Ready : TextureLoadState::Failed;
		std::lock_guard lock(m_TextureStreamingMutex);
		if (m_TextureFailures.contains(resolved)) return TextureLoadState::Failed;
		if (m_TextureBacklogSet.contains(resolved) || m_TexturePending.contains(resolved))
			return TextureLoadState::Loading;
		return TextureLoadState::NotRequested;
	}

	TextureLoadState AssetManager::RequestTextureLoad(AssetHandle handle)
	{
		const auto state = GetTextureLoadState(handle);
		if (state != TextureLoadState::NotRequested) return state;
		AssetHandle resolved;
		if (!ResolveTextureLoadHandle(handle, resolved)) return TextureLoadState::Invalid;
		if (IsCookedPackageMounted()) (void)RequestCookedTexture(resolved, false);
		else
		{
			try { (void)LoadTexture(resolved); }
			catch (const std::exception& exception)
			{
				std::lock_guard lock(m_TextureStreamingMutex);
				m_TextureFailures[resolved] = exception.what();
			}
			catch (...)
			{
				std::lock_guard lock(m_TextureStreamingMutex);
				m_TextureFailures[resolved] = "unknown error while loading texture";
			}
		}
		return GetTextureLoadState(handle);
	}

	std::string AssetManager::GetTextureLoadError(AssetHandle handle) const
	{
		const auto state = GetTextureLoadState(handle);
		if (state == TextureLoadState::Invalid) return "texture handle is missing or is not a Texture2D asset";
		if (state != TextureLoadState::Failed) return {};
		AssetHandle resolved;
		(void)ResolveTextureLoadHandle(handle, resolved);
		std::lock_guard lock(m_TextureStreamingMutex);
		const auto error = m_TextureFailures.find(resolved);
		return error != m_TextureFailures.end() ? error->second : "texture could not be published to the GPU";
	}

	Ref<Texture2D> AssetManager::LoadTexture(AssetHandle handle)
	{
		TC_PROFILE_FUNCTION();
		if (static_cast<uint64_t>(handle) == 0)
			return GetMissingTexture();
		if (!IsCookedPackageMounted())
		{
			if (FindBuiltInSpriteAsset(handle))
			{
				const auto cached = m_TextureCache.find(handle);
				if (cached != m_TextureCache.end() && cached->second
					&& cached->second != m_MissingTexture)
					return cached->second;
				const std::filesystem::path source = GetBuiltInSpriteAssetPath(handle);
				Ref<Texture2D> texture = source.empty() ? Ref<Texture2D>{}
					: Texture2D::Create(source);
				if (!texture || !texture->IsLoaded())
					return CacheMissingTexture(handle,
						"engine Sprite source is missing or invalid");
				m_TextureCache.insert_or_assign(handle, texture);
				return texture;
			}
		}

		AssetType registeredType = AssetType::None;
		AssetHandle sourceHandle = handle;
		if (IsCookedPackageMounted())
		{
			const auto cooked = m_CookedEntries.find(handle);
			if (cooked == m_CookedEntries.end())
				return CacheMissingTexture(handle, "handle is not present in the cooked package");
			registeredType = cooked->second.Type;
		}
		else
		{
			if (!m_RegistryInitialized)
				return CacheMissingTexture(handle, "asset registry is not initialized");
			const AssetSubAsset* child = nullptr;
			const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
			if (!metadata)
				metadata = m_Registry.GetSubAssetOwner(handle, &child);
			if (!metadata || metadata->IsMissing)
				return CacheMissingTexture(handle, "handle is not present in the asset registry");
			// Avoid filesystem canonicalization on every draw of a cached texture.
			// The published registry owns identity; LoadImportedArtifact validates
			// managed paths when the source actually needs to be loaded.
			if (!m_Registry.IsCurrentAsset(metadata->Handle))
				return CacheMissingTexture(handle, "handle no longer owns its registered path");
			registeredType = child ? child->Type : metadata->Type;
			sourceHandle = metadata->Handle;
		}
		if (registeredType != AssetType::Texture2D)
			return CacheMissingTexture(handle, "asset type is not Texture2D");

		const auto cached = m_TextureCache.find(handle);
		if (cached != m_TextureCache.end())
		{
			// A formerly missing handle may become valid after a conflict is fixed or
			// the source is restored. Never let the shared placeholder pin that stale
			// state once the current registry/package identity is valid again.
			if (cached->second && cached->second != m_MissingTexture)
				return cached->second;
			m_TextureCache.erase(cached);
		}
		if (IsCookedPackageMounted())
		{
			// Package I/O and artifact validation are never performed from a draw
			// call. Repeated callers observe the same pending request and keep using
			// the shared placeholder until the frame-start publisher swaps the real
			// texture into m_TextureCache.
			bool waitingOrFailed = false;
			{
				std::lock_guard lock(m_TextureStreamingMutex);
				waitingOrFailed = m_TextureFailures.contains(handle)
					|| m_TexturePending.contains(handle)
					|| m_TextureBacklogSet.contains(handle);
			}
			if (waitingOrFailed)
				return GetMissingTexture();
			(void)RequestCookedTexture(handle, true);
			return GetMissingTexture();
		}

		std::error_code error;
		const std::filesystem::path source = m_Registry.GetFileSystemPath(sourceHandle);
		const uintmax_t size = source.empty() ? 0 : std::filesystem::file_size(source, error);
		if (error || source.empty() || size >
			static_cast<uintmax_t>((std::numeric_limits<int>::max)()))
			return CacheMissingTexture(handle, "encoded texture exceeds the decoder size limit");

		AssetLoadResult imported = LoadImportedArtifact(sourceHandle);
		if (!imported.Succeeded())
			return CacheMissingTexture(handle, imported.Error.c_str());
		const AssetType type = imported.Artifact.Type;
		std::vector<uint8_t> bytes = std::move(imported.Artifact.Bytes);
		if (type != registeredType)
			return CacheMissingTexture(handle, "asset type changed while it was being loaded");

		const std::filesystem::path sourcePath = ResolvePath(sourceHandle);
		Ref<Texture2D> texture = Texture2D::Create(bytes.data(), bytes.size(), sourcePath);
		if (!texture || !texture->IsLoaded())
			return CacheMissingTexture(handle, "encoded image could not be decoded");

		m_TextureCache.emplace(handle, texture);
		return texture;
	}

	Ref<Shader> AssetManager::LoadShader(AssetHandle handle)
	{
		if (static_cast<uint64_t>(handle) == 0)
			return nullptr;
		if (const auto cached = m_ShaderCache.find(handle);
			cached != m_ShaderCache.end())
			return cached->second;

		AssetLoadOptions shaderOptions;
		shaderOptions.Backend = RendererAPI::GetAPI() == RendererAPI::API::Vulkan ? "vulkan" : "opengl";
		ShaderLoadResult loaded = LoadTypedArtifact<AssetType::Shader>(handle, std::move(shaderOptions));
		if (!loaded.Succeeded())
		{
			TC_Core_Error("Could not load Shader asset {0}: {1}",
				static_cast<uint64_t>(handle), loaded.Error);
			return nullptr;
		}

		const bool cooked = IsCookedPackageMounted();
		const std::filesystem::path sourcePath = cooked
			? std::filesystem::path{} : ResolvePath(handle);
		const std::string name = sourcePath.empty()
			? "Shader-" + std::to_string(static_cast<uint64_t>(handle))
			: PathToUTF8(sourcePath.stem());
		std::string error;
		std::span<const uint8_t> shaderBytes;
		Ref<Shader> shader;
		const ShaderArtifactTarget target = RendererAPI::GetAPI() == RendererAPI::API::Vulkan
			? ShaderArtifactTarget::Vulkan : ShaderArtifactTarget::OpenGL;
		if (SelectShaderArtifact(loaded.Artifact.Bytes, target, shaderBytes, error))
			shader = Shader::CreateFromArtifact(name, shaderBytes, &error);
		if (!shader && !cooked && !IsShaderArtifact(loaded.Artifact.Bytes)
			&& !sourcePath.empty())
		{
			// Old authoring caches could contain passthrough GLSL. Keep the source
			// path operational while the current importer rebuilds that cache; cooked
			// packages never have a source path and therefore cannot take this branch.
			try
			{
				TC_Core_Warn("Shader asset {0} uses the legacy GLSL fallback",
					static_cast<uint64_t>(handle));
				shader = Shader::Create(sourcePath);
			}
			catch (const std::exception& exception)
			{
				error = exception.what();
			}
		}
		if (!shader)
		{
			TC_Core_Error("Could not publish Shader asset {0}: {1}",
				static_cast<uint64_t>(handle), error.empty()
					? "artifact is invalid for the active renderer" : error);
			return nullptr;
		}
		m_ShaderCache.emplace(handle, shader);
		return shader;
	}

	bool AssetManager::PreloadCookedShaders(std::string& error)
	{
		error.clear();
		if (!IsCookedPackageMounted())
		{
			error = "no cooked package is mounted";
			return false;
		}
		std::vector<AssetHandle> handles;
		for (const auto& [handle, entry] : m_CookedEntries)
			if (entry.Type == AssetType::Shader)
				handles.push_back(handle);
		std::sort(handles.begin(), handles.end(), [](AssetHandle left,
			AssetHandle right)
		{
			return static_cast<uint64_t>(left) < static_cast<uint64_t>(right);
		});
		for (const AssetHandle handle : handles)
		{
			if (!LoadShader(handle))
			{
				error = "could not publish packaged Shader "
					+ std::to_string(static_cast<uint64_t>(handle));
				return false;
			}
		}
		return true;
	}

	bool AssetManager::ResolveSpriteAsset(AssetHandle handle,
		ResolvedSpriteAsset& sprite) const
	{
		sprite = {};
		if (static_cast<uint64_t>(handle) == 0)
			return false;
		if (IsCookedPackageMounted())
		{
			const auto cached = m_SpriteDescriptorCache.find(handle);
			if (cached != m_SpriteDescriptorCache.end())
			{
				sprite = cached->second;
				return true;
			}
			const auto cooked = m_CookedEntries.find(handle);
			if (cooked == m_CookedEntries.end()
				|| cooked->second.Type != AssetType::Texture2D)
				return false;
			// The descriptor shares the same package bytes as the texture. Queue one
			// background request instead of defeating async loading with a second
			// synchronous read from Renderer2D.
			(void)const_cast<AssetManager*>(this)->RequestCookedTexture(handle, true);
			return false;
		}
		if (FindBuiltInSpriteAsset(handle))
		{
			sprite.TextureHandle = handle;
			return true;
		}
		if (!m_RegistryInitialized)
			return false;
		if (const AssetMetadata* direct = m_Registry.GetMetadata(handle))
		{
			if (direct->Type != AssetType::Texture2D || direct->IsMissing)
				return false;
			sprite.TextureHandle = handle;
			sprite.WholeTexturePixelsPerUnit =
				GetWholeTexturePixelsPerUnit(direct->ImportSettings);
			return true;
		}
		const AssetSubAsset* child = nullptr;
		const AssetMetadata* owner = m_Registry.GetSubAssetOwner(handle, &child);
		if (!owner || !child || owner->IsMissing
			|| child->Type != AssetType::Texture2D
			|| child->Sprite.Width == 0 || child->Sprite.Height == 0)
			return false;
		sprite.TextureHandle = owner->Handle;
		sprite.Data = child->Sprite;
		sprite.IsSubAsset = true;
		return true;
	}

	void AssetManager::Release(AssetHandle handle)
	{
		CancelTextureStreaming(false);
		if (m_RegistryInitialized)
		{
			if (const AssetMetadata* metadata = m_Registry.GetMetadata(handle))
			{
				for (const AssetSubAsset& child : metadata->SubAssets)
				{
					m_TextureCache.erase(child.Handle);
					m_SpriteDescriptorCache.erase(child.Handle);
				}
			}
		}
		m_TextureCache.erase(handle);
		m_ShaderCache.erase(handle);
        m_MaterialCache.erase(handle);
		m_SpriteDescriptorCache.erase(handle);
		FontManager::Get().Release(handle);
		AudioEngine::Get().ReleaseClip(handle);
	}

	void AssetManager::ReleaseAll()
	{
		++m_ImportRevision;
		m_GlobalImportResetRevision = m_ImportRevision;
		m_ImportChangeLog.clear();
		m_AssetImportRevisions.clear();
		++m_MaterialOverrideRevision;
		m_GlobalMaterialResetRevision = m_MaterialOverrideRevision;
		m_MaterialChangeLog.clear();
		m_AssetMaterialRevisions.clear();
		CancelTextureStreaming(true);
		m_TextureCache.clear();
		m_ShaderCache.clear();
        m_MaterialCache.clear();
		m_SpriteDescriptorCache.clear();
		m_MissingTexture.reset();
		FontManager::Get().ReleaseAll();
		AudioEngine::Get().ReleaseAllClips();
	}

	void AssetManager::ReleaseHandles(const std::vector<AssetHandle>& handles)
	{
		if (!handles.empty())
		{
			++m_ImportRevision;
			++m_MaterialOverrideRevision;
		}
		CancelTextureStreaming(false);
		for (const AssetHandle handle : handles)
		{
			RecordImportHandleChangeLocked(handle);
			RecordMaterialHandleChangeLocked(handle);
			m_TextureCache.erase(handle);
			m_ShaderCache.erase(handle);
			m_MaterialCache.erase(handle);
			m_SpriteDescriptorCache.erase(handle);
			FontManager::Get().Release(handle);
			AudioEngine::Get().ReleaseClip(handle);
		}
	}

	void AssetManager::RecordImportHandleChangeLocked(AssetHandle handle)
	{
		if (!static_cast<uint64_t>(handle))
			return;
		m_AssetImportRevisions[static_cast<uint64_t>(handle)] = m_ImportRevision;
		if (m_ImportChangeLog.size() >= MaxAssetChangeLogEntries)
			m_ImportChangeLog.pop_front();
		m_ImportChangeLog.emplace_back(m_ImportRevision, handle);
	}

	void AssetManager::RecordTextureHandleChangeLocked(AssetHandle handle)
	{
		if (!static_cast<uint64_t>(handle))
			return;
		m_AssetTextureRevisions[static_cast<uint64_t>(handle)] = m_TextureCacheRevision;
		if (m_TextureChangeLog.size() >= MaxAssetChangeLogEntries)
			m_TextureChangeLog.pop_front();
		m_TextureChangeLog.emplace_back(m_TextureCacheRevision, handle);
	}

	void AssetManager::RecordMaterialHandleChangeLocked(AssetHandle handle)
	{
		if (!static_cast<uint64_t>(handle))
			return;
		m_AssetMaterialRevisions[static_cast<uint64_t>(handle)] = m_MaterialOverrideRevision;
		if (m_MaterialChangeLog.size() >= MaxAssetChangeLogEntries)
			m_MaterialChangeLog.pop_front();
		m_MaterialChangeLog.emplace_back(m_MaterialOverrideRevision, handle);
	}

	uint64_t AssetManager::GetAssetImportRevision(AssetHandle handle) const
	{
		uint64_t rev = m_GlobalImportResetRevision;
		if (const uint64_t raw = static_cast<uint64_t>(handle))
		{
			if (auto it = m_AssetImportRevisions.find(raw); it != m_AssetImportRevisions.end())
				rev = std::max(rev, it->second);
		}
		return rev;
	}

	uint64_t AssetManager::GetAssetTextureRevision(AssetHandle handle) const
	{
		std::lock_guard lock(m_TextureStreamingMutex);
		uint64_t rev = m_GlobalTextureResetRevision;
		if (const uint64_t raw = static_cast<uint64_t>(handle))
		{
			if (auto it = m_AssetTextureRevisions.find(raw); it != m_AssetTextureRevisions.end())
				rev = std::max(rev, it->second);
		}
		return rev;
	}

	uint64_t AssetManager::GetAssetMaterialRevision(AssetHandle handle) const
	{
		uint64_t rev = m_GlobalMaterialResetRevision;
		if (const uint64_t raw = static_cast<uint64_t>(handle))
		{
			if (auto it = m_AssetMaterialRevisions.find(raw); it != m_AssetMaterialRevisions.end())
				rev = std::max(rev, it->second);
		}
		return rev;
	}

	bool AssetManager::CollectChangedImportHandlesSince(uint64_t lastRevision, std::vector<AssetHandle>& outHandles) const
	{
		outHandles.clear();
		if (lastRevision == m_ImportRevision)
			return true;
		if (lastRevision == ~uint64_t(0) || lastRevision < m_GlobalImportResetRevision)
			return false;
		if (!m_ImportChangeLog.empty() && m_ImportChangeLog.front().first > lastRevision + 1)
			return false;
		for (const auto& [rev, handle] : m_ImportChangeLog)
			if (rev > lastRevision)
				outHandles.push_back(handle);
		return true;
	}

	bool AssetManager::CollectChangedTextureHandlesSince(uint64_t lastRevision, std::vector<AssetHandle>& outHandles) const
	{
		std::lock_guard lock(m_TextureStreamingMutex);
		outHandles.clear();
		if (lastRevision == m_TextureCacheRevision)
			return true;
		if (lastRevision == ~uint64_t(0) || lastRevision < m_GlobalTextureResetRevision)
			return false;
		if (!m_TextureChangeLog.empty() && m_TextureChangeLog.front().first > lastRevision + 1)
			return false;
		for (const auto& [rev, handle] : m_TextureChangeLog)
			if (rev > lastRevision)
				outHandles.push_back(handle);
		return true;
	}

	bool AssetManager::CollectChangedMaterialHandlesSince(uint64_t lastRevision, std::vector<AssetHandle>& outHandles) const
	{
		outHandles.clear();
		if (lastRevision == m_MaterialOverrideRevision)
			return true;
		if (lastRevision == ~uint64_t(0) || lastRevision < m_GlobalMaterialResetRevision)
			return false;
		if (!m_MaterialChangeLog.empty() && m_MaterialChangeLog.front().first > lastRevision + 1)
			return false;
		for (const auto& [rev, handle] : m_MaterialChangeLog)
			if (rev > lastRevision)
				outHandles.push_back(handle);
		return true;
	}

	bool AssetManager::MoveAsset(const std::filesystem::path& source,
		const std::filesystem::path& destination)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted())
			return false;
		if (!Refresh())
		{
			TC_Core_Error("Asset move refused because the registry refresh was incomplete");
			return false;
		}

		std::vector<AssetHandle> handles = m_Registry.GetHandlesUnderPath(source);
		if (handles.empty())
		{
			if (const AssetMetadata* metadata = m_Registry.GetMetadata(source))
				handles.push_back(metadata->Handle);
		}
		if (!m_Registry.MoveAsset(source, destination))
			return false;
		ReleaseHandles(handles);
		return true;
	}

	bool AssetManager::MoveAsset(AssetHandle handle, const std::filesystem::path& destination)
	{
		if (static_cast<uint64_t>(handle) == 0 || !m_RegistryInitialized ||
			IsCookedPackageMounted())
			return false;
		if (!Refresh())
			return false;
		const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
		if (!metadata || metadata->IsMissing)
			return false;
		const AssetMetadata* current = m_Registry.GetMetadata(metadata->FilePath);
		if (!current || current->Handle != handle)
			return false;
		const std::filesystem::path source = m_Registry.GetFileSystemPath(handle);
		if (source.empty() || !m_Registry.MoveAsset(source, destination, handle))
			return false;
		Release(handle);
		return true;
	}

	bool AssetManager::DeleteAsset(const std::filesystem::path& path, bool force,
		std::vector<AssetReference>* references)
	{
		return DeleteAssetInternal(path, force, references, AssetHandle(0));
	}

	bool AssetManager::DeleteAssetInternal(const std::filesystem::path& path, bool force,
		std::vector<AssetReference>* references, AssetHandle expectedHandle)
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted())
			return false;
		const bool refreshComplete = Refresh();
		if (!refreshComplete && (!force || static_cast<uint64_t>(expectedHandle) != 0))
		{
			TC_Core_Error("Asset delete refused because the registry refresh was incomplete");
			return false;
		}

		std::vector<AssetHandle> handles;
		if (static_cast<uint64_t>(expectedHandle) != 0)
		{
			const AssetMetadata* expected = m_Registry.GetMetadata(path);
			if (!expected || expected->IsMissing || expected->Handle != expectedHandle)
				return false;
			handles.push_back(expectedHandle);
		}
		else
		{
			handles = m_Registry.GetHandlesUnderPath(path);
			if (handles.empty())
			{
				if (const AssetMetadata* metadata = m_Registry.GetMetadata(path))
					handles.push_back(metadata->Handle);
			}
		}
		std::vector<AssetReference> liveReferences;
		for (AssetHandle handle : handles)
		{
			if (const Ref<Project> project = m_AuthoringProject.lock(); project)
			{
				const BuildSettings& build = project->GetBuildSettings();
				if (build.EntrySceneHandle == handle)
				{
					AssetReference reference;
					reference.ReferencedAsset = handle;
					reference.FilePath = project->GetBuildSettingsPath();
					reference.PropertyPath = "BuildSettings.EntrySceneHandle";
					liveReferences.emplace_back(std::move(reference));
				}
				for (std::size_t index = 0; index < build.Scenes.size(); ++index)
				{
					if (build.Scenes[index].Handle != handle)
						continue;
					AssetReference reference;
					reference.ReferencedAsset = handle;
					reference.FilePath = project->GetBuildSettingsPath();
					reference.PropertyPath = "BuildSettings.Scenes[" +
						std::to_string(index) + "].Handle";
					liveReferences.emplace_back(std::move(reference));
				}
			}
			if (!m_LiveReferenceProvider)
				continue;
			std::vector<AssetReference> current = m_LiveReferenceProvider(handle);
			liveReferences.insert(liveReferences.end(), current.begin(), current.end());
		}
		if (!force && !liveReferences.empty())
		{
			if (references)
				*references = std::move(liveReferences);
			return false;
		}

		std::vector<AssetReference> foundReferences;
		const bool deleted = m_Registry.DeleteAsset(path, force, foundReferences,
			expectedHandle);
		foundReferences.insert(foundReferences.end(), liveReferences.begin(), liveReferences.end());
		if (references)
			*references = foundReferences;
		if (!deleted)
			return false;

		ReleaseHandles(handles);
		return true;
	}

	bool AssetManager::DeleteAsset(AssetHandle handle, bool force,
		std::vector<AssetReference>* references)
	{
		if (static_cast<uint64_t>(handle) == 0 || !m_RegistryInitialized ||
			IsCookedPackageMounted())
			return false;
		if (!Refresh())
			return false;
		const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
		if (!metadata || metadata->IsMissing)
			return false;
		const AssetMetadata* current = m_Registry.GetMetadata(metadata->FilePath);
		if (!current || current->Handle != handle)
			return false;
		const std::filesystem::path path = m_Registry.GetFileSystemPath(handle);
		return !path.empty() && DeleteAssetInternal(path, force, references, handle);
	}

	std::vector<AssetReference> AssetManager::FindReferences(AssetHandle handle) const
	{
		if (!m_RegistryInitialized || IsCookedPackageMounted() ||
			static_cast<uint64_t>(handle) == 0)
			return {};
		std::vector<AssetReference> references = m_Registry.FindReferences(handle);
		if (const Ref<Project> project = m_AuthoringProject.lock(); project)
		{
			const BuildSettings& build = project->GetBuildSettings();
			if (build.EntrySceneHandle == handle)
			{
				AssetReference reference;
				reference.ReferencedAsset = handle;
				reference.FilePath = project->GetBuildSettingsPath();
				reference.PropertyPath = "BuildSettings.EntrySceneHandle";
				references.emplace_back(std::move(reference));
			}
			for (std::size_t index = 0; index < build.Scenes.size(); ++index)
			{
				if (build.Scenes[index].Handle != handle)
					continue;
				AssetReference reference;
				reference.ReferencedAsset = handle;
				reference.FilePath = project->GetBuildSettingsPath();
				reference.PropertyPath = "BuildSettings.Scenes[" +
					std::to_string(index) + "].Handle";
				references.emplace_back(std::move(reference));
			}
		}
		if (m_LiveReferenceProvider)
		{
			std::vector<AssetReference> live = m_LiveReferenceProvider(handle);
			references.insert(references.end(), live.begin(), live.end());
		}
		return references;
	}

	std::filesystem::path AssetManager::ResolvePath(AssetHandle handle) const
	{
		// A mounted package intentionally has no source-path fallback.
		if (IsCookedPackageMounted() ||
			static_cast<uint64_t>(handle) == 0)
			return {};
		if (FindBuiltInSpriteAsset(handle))
			return GetBuiltInSpriteAssetPath(handle);
		if (FindBuiltInFontAsset(handle))
			return GetBuiltInFontAssetPath(handle);
		if (!m_RegistryInitialized)
			return {};
		const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
		if (!metadata || metadata->IsMissing)
			return {};
		const AssetMetadata* current = m_Registry.GetMetadata(metadata->FilePath);
		return current && current->Handle == handle
			? m_Registry.GetFileSystemPath(handle) : std::filesystem::path{};
	}

	std::vector<AssetHandle> AssetManager::GetCookedEntryHandles() const
	{
		std::vector<std::pair<uint64_t, AssetHandle>> ordered;
		if (IsCookedPackageMounted())
		{
			ordered.reserve(m_CookedEntries.size());
			for (const auto& [handle, entry] : m_CookedEntries)
				ordered.emplace_back(entry.Offset, handle);
		}
		std::sort(ordered.begin(), ordered.end(), [](const auto& left, const auto& right)
		{
			return left.first != right.first ? left.first < right.first
				: static_cast<uint64_t>(left.second) < static_cast<uint64_t>(right.second);
		});
		std::vector<AssetHandle> handles;
		handles.reserve(ordered.size());
		for (const auto& item : ordered)
			handles.push_back(item.second);
		return handles;
	}

	bool AssetManager::TryGetCookedAssetRange(AssetHandle handle,
		CookedAssetRange& range) const
	{
		range = {};
		if (!IsCookedPackageMounted() || static_cast<uint64_t>(handle) == 0)
			return false;
		const auto found = m_CookedEntries.find(handle);
		if (found == m_CookedEntries.end())
			return false;
		range.PackagePath = m_CookedPackagePath;
		range.Offset = found->second.Offset;
		range.Size = found->second.Size;
		range.Type = found->second.Type;
		range.SHA256Digest = found->second.SHA256Digest;
		range.HasSHA256Digest = found->second.HasSHA256Digest;
		return !range.PackagePath.empty() && range.Type != AssetType::None &&
			range.Offset <= m_CookedPackageSize &&
			range.Size <= m_CookedPackageSize - range.Offset;
	}

	bool AssetManager::ReadAssetBytes(AssetHandle handle, std::vector<uint8_t>& bytes,
		AssetType* type) const
	{
		bytes.clear();
		if (type)
			*type = AssetType::None;
		if (static_cast<uint64_t>(handle) == 0)
			return false;

		if (!IsCookedPackageMounted())
		{
			if (!m_RegistryInitialized)
				return false;
			const AssetMetadata* metadata = m_Registry.GetMetadata(handle);
			if (!metadata || metadata->IsMissing)
				return false;
			const AssetMetadata* current = m_Registry.GetMetadata(metadata->FilePath);
			if (!current || current->Handle != handle)
				return false;
			const std::filesystem::path path = m_Registry.GetFileSystemPath(handle);
			if (path.empty() || !ReadWholeFile(path, bytes))
				return false;
			if (type)
				*type = metadata->Type;
			return true;
		}

		const auto iterator = m_CookedEntries.find(handle);
		if (iterator == m_CookedEntries.end())
			return false;
		const CookedEntry& entry = iterator->second;
		if (entry.Offset > m_CookedPackageSize || entry.Size > m_CookedPackageSize - entry.Offset ||
			entry.Size > static_cast<uint64_t>((std::numeric_limits<size_t>::max)()) ||
			entry.Size > static_cast<uint64_t>(bytes.max_size()) ||
			entry.Offset > static_cast<uint64_t>((std::numeric_limits<std::streamoff>::max)()))
			return false;

		try
		{
			bytes.resize(static_cast<size_t>(entry.Size));
		}
		catch (const std::exception&)
		{
			return false;
		}

		{
			std::lock_guard<std::mutex> lock(m_CookedPackageMutex);
			// A seek may reuse buffered bytes after the package was modified through
			// another file handle (notably with the Windows CRT). Every explicit
			// asset read must validate current bytes, not an earlier buffered copy.
			m_CookedPackageStream.close();
			m_CookedPackageStream.clear();
			m_CookedPackageStream.open(m_CookedPackagePath, std::ios::binary);
			m_CookedPackageStream.seekg(static_cast<std::streamoff>(entry.Offset), std::ios::beg);
			if (!m_CookedPackageStream)
			{
				bytes.clear();
				return false;
			}

			size_t copied = 0;
			while (copied < bytes.size())
			{
				const size_t chunk = (std::min)(kCopyBufferSize, bytes.size() - copied);
				if (!m_CookedPackageStream.read(
					reinterpret_cast<char*>(bytes.data() + copied),
					static_cast<std::streamsize>(chunk)))
				{
					bytes.clear();
					return false;
				}
				copied += chunk;
			}
		}
		if (entry.HasSHA256Digest
			&& ComputeSHA256Digest(bytes) != entry.SHA256Digest)
		{
			TC_Core_Error("Rejected cooked asset {0}: SHA-256 no longer matches "
				"its tcpak index entry", static_cast<uint64_t>(handle));
			bytes.clear();
			return false;
		}
		if (type)
			*type = entry.Type;
		return true;
	}

	std::vector<uint8_t> AssetManager::ReadAssetBytes(AssetHandle handle) const
	{
		std::vector<uint8_t> bytes;
		ReadAssetBytes(handle, bytes, nullptr);
		return bytes;
	}

	bool AssetManager::SetManagedCookPayload(std::vector<uint8_t> assembly,
		std::string scriptManifestJson, std::string buildID,
		std::vector<uint8_t> pdb)
	{
		ManagedPackagePayload payload;
		payload.NativeApiVersion = Scripting::NativeApiVersion;
		payload.ManagedApiVersion = Scripting::ManagedApiVersion;
		payload.ScriptManifestVersion = Scripting::ScriptManifestVersion;
		payload.TargetFramework = kManagedTargetFramework;
		payload.RuntimeIdentifier = kManagedRuntimeIdentifier;
		payload.BuildID = std::move(buildID);
		payload.ScriptManifestJson = std::move(scriptManifestJson);
		payload.Assembly = std::move(assembly);
		payload.Pdb = std::move(pdb);
		payload.AssemblySHA256 = ComputeSHA256(payload.Assembly);
		std::string errorMessage;
		std::unordered_set<uint64_t> suppliedHandles;
		if (!ValidateScriptManifest(payload.ScriptManifestJson, suppliedHandles,
			errorMessage))
		{
			TC_Core_Error("Invalid explicit managed Cook metadata: {0}", errorMessage);
			return false;
		}
		std::string embeddedManifest;
		std::unordered_set<uint64_t> embeddedHandles;
		if (!ExtractEmbeddedScriptManifest(payload.Assembly, embeddedManifest,
			errorMessage)
			|| !ValidateScriptManifest(embeddedManifest, embeddedHandles, errorMessage))
		{
			TC_Core_Error("Invalid explicit managed Cook assembly manifest: {0}",
				errorMessage);
			return false;
		}
		std::vector<ScriptRuntimeSignature> suppliedSignature;
		std::vector<ScriptRuntimeSignature> embeddedSignature;
		if (!BuildScriptManifestRuntimeSignature(payload.ScriptManifestJson,
			suppliedSignature, errorMessage)
			|| !BuildScriptManifestRuntimeSignature(embeddedManifest,
				embeddedSignature, errorMessage))
		{
			TC_Core_Error("Invalid explicit managed Cook payload: {0}", errorMessage);
			return false;
		}
		if (suppliedSignature != embeddedSignature)
		{
			TC_Core_Error("Invalid explicit managed Cook payload: Editor metadata and Assembly-CSharp.dll disagree on script/field runtime identity");
			return false;
		}
		// Editor metadata may enrich generator output with constructor-derived
		// defaults and explicit null optional values. The assembly-embedded manifest
		// is the runtime contract and therefore the canonical package payload.
		payload.ScriptManifestJson = std::move(embeddedManifest);
		if (!ValidateManagedPackagePayload(payload, nullptr, errorMessage))
		{
			TC_Core_Error("Invalid explicit managed Cook payload: {0}", errorMessage);
			return false;
		}
		m_ManagedCookPayloadOverride = std::move(payload);
		return true;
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
		if (!Refresh())
			return false;
		Physics2DSettings packagePhysicsSettings;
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
			if (rawHandle == kManagedPayloadHandle || rawHandle == ModulePackage::Handle)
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
					TC_Core_Error("Imported Sprite atlas {0} no longer defines pinned slice {1}",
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
		const uint32_t playerFlags = (packagePlayerSettings.Resizable ? 1U : 0U)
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

	bool AssetManager::MountCookedPackage(const std::filesystem::path& packagePath)
	{
		if (AssetJobSystem::Get().IsWorkerThread())
		{
			TC_Core_Error("Cooked packages cannot be mounted from an asset worker thread");
			return false;
		}
		if (packagePath.empty())
			return false;
		std::ifstream input(packagePath, std::ios::binary | std::ios::ate);
		if (!input)
			return false;
		const std::streamoff packageEnd = input.tellg();
		if (packageEnd < static_cast<std::streamoff>(
			RuntimeCompatibility::TcpakBaseHeaderSize))
			return false;
		const uint64_t packageSize = static_cast<uint64_t>(packageEnd);
		input.seekg(0, std::ios::beg);

		std::array<char, RuntimeCompatibility::TcpakMagic.size()> magic{};
		uint32_t version = 0;
		uint32_t headerSize = 0;
		uint64_t entryCount = 0;
		uint64_t rawEntrySceneHandle = 0;
		uint64_t buildSceneCount = 0;
		if (!input.read(magic.data(), static_cast<std::streamsize>(magic.size())) ||
			magic != RuntimeCompatibility::TcpakMagic ||
			!ReadLittleEndian<uint32_t>(input, version) ||
			!RuntimeCompatibility::IsSupportedTcpakVersion(version) ||
			!ReadLittleEndian<uint32_t>(input, headerSize) ||
			!ReadLittleEndian<uint64_t>(input, entryCount) ||
			!ReadLittleEndian<uint64_t>(input, rawEntrySceneHandle) ||
			!ReadLittleEndian<uint64_t>(input, buildSceneCount))
			return false;
		Physics2DSettings mountedPhysicsSettings;
		for (uint16_t& mask : mountedPhysicsSettings.CollisionMasks)
		{
			if (!ReadLittleEndian<uint16_t>(input, mask))
				return false;
		}
		if (!ReadLittleEndianFloat(input, mountedPhysicsSettings.GravityX)
			|| !ReadLittleEndianFloat(input, mountedPhysicsSettings.GravityY)
			|| !ReadLittleEndianFloat(input, mountedPhysicsSettings.FixedTimestep)
			|| !std::isfinite(mountedPhysicsSettings.GravityX)
			|| !std::isfinite(mountedPhysicsSettings.GravityY)
			|| !std::isfinite(mountedPhysicsSettings.FixedTimestep)
			|| mountedPhysicsSettings.FixedTimestep < Physics2DMinimumFixedTimestep
			|| mountedPhysicsSettings.FixedTimestep > Physics2DMaximumFixedTimestep)
			return false;
		PlayerSettings mountedPlayerSettings;
		uint64_t bootManifestBytes = 0;
		{
			uint32_t manifestSchema = 0;
			uint32_t rawWindowMode = 0;
			uint64_t rawIcon = 0;
			uint32_t playerFlags = 0;
			std::array<uint32_t, 6> stringLengths{};
			if (!ReadLittleEndian<uint32_t>(input, manifestSchema)
				|| manifestSchema != RuntimeCompatibility::BootManifestSchemaVersion
				|| !ReadLittleEndian<uint32_t>(input, rawWindowMode)
				|| !ReadLittleEndian<uint32_t>(input, mountedPlayerSettings.Width)
				|| !ReadLittleEndian<uint32_t>(input, mountedPlayerSettings.Height)
				|| !ReadLittleEndian<uint64_t>(input, rawIcon)
				|| !ReadLittleEndian<uint32_t>(input, playerFlags))
				return false;
			for (uint32_t& length : stringLengths)
			{
				if (!ReadLittleEndian<uint32_t>(input, length)
					|| length > RuntimeCompatibility::MaximumBootManifestStringBytes
					|| !CheckedAdd(bootManifestBytes, length, bootManifestBytes))
					return false;
			}
			if (bootManifestBytes > RuntimeCompatibility::MaximumBootManifestBytes
				|| rawWindowMode > static_cast<uint32_t>(
					PlayerWindowMode::MaximizedWindow)
				|| (playerFlags & 12U) == 12U || (playerFlags & ~15U) != 0)
				return false;

			std::array<std::string*, 6> strings = {
				&mountedPlayerSettings.ProductName,
				&mountedPlayerSettings.CompanyName,
				&mountedPlayerSettings.Version,
				nullptr, nullptr, nullptr
			};
			std::array<std::string, 3> directoryStrings;
			strings[3] = &directoryStrings[0];
			strings[4] = &directoryStrings[1];
			strings[5] = &directoryStrings[2];
			try
			{
				for (size_t index = 0; index < strings.size(); ++index)
				{
					strings[index]->resize(stringLengths[index]);
					if (stringLengths[index] != 0
						&& !input.read(strings[index]->data(),
							static_cast<std::streamsize>(stringLengths[index])))
						return false;
				}
			}
			catch (const std::exception&)
			{
				return false;
			}
			mountedPlayerSettings.Icon = AssetHandle(rawIcon);
			mountedPlayerSettings.WindowMode =
				static_cast<PlayerWindowMode>(rawWindowMode);
			mountedPlayerSettings.DefaultIsNativeResolution = (playerFlags & 4U) != 0 ||
				(mountedPlayerSettings.WindowMode == PlayerWindowMode::Borderless && !(playerFlags & 8U));
			mountedPlayerSettings.Resizable = (playerFlags & 1U) != 0;
			mountedPlayerSettings.VSync = (playerFlags & 2U) != 0;
			mountedPlayerSettings.SaveDirectory = UTF8ToPath(directoryStrings[0]);
			mountedPlayerSettings.LogDirectory = UTF8ToPath(directoryStrings[1]);
			mountedPlayerSettings.CrashDirectory = UTF8ToPath(directoryStrings[2]);
			std::string playerSettingsError;
			if (!NormalizeAndValidatePlayerSettings(mountedPlayerSettings,
				playerSettingsError))
				return false;
		}
		uint64_t buildSceneBytes = 0;
		uint64_t expectedHeaderSize = 0;
		const uint64_t baseHeaderSize =
			RuntimeCompatibility::TcpakBaseHeaderSize;
		if (buildSceneCount > RuntimeCompatibility::MaximumBuildSceneCount
			|| !CheckedMultiply(buildSceneCount,
				static_cast<uint64_t>(sizeof(uint64_t)), buildSceneBytes)
			|| !CheckedAdd(baseHeaderSize, bootManifestBytes, expectedHeaderSize)
			|| !CheckedAdd(expectedHeaderSize, buildSceneBytes, expectedHeaderSize)
			|| expectedHeaderSize != headerSize || headerSize > packageSize
			|| buildSceneCount > static_cast<uint64_t>((std::numeric_limits<size_t>::max)()))
			return false;
		if (!IsSymmetricCollisionMatrix(mountedPhysicsSettings))
			return false;

		std::vector<AssetHandle> buildSceneHandles;
		std::unordered_set<uint64_t> uniqueBuildSceneHandles;
		try
		{
			buildSceneHandles.reserve(static_cast<size_t>(buildSceneCount));
			uniqueBuildSceneHandles.reserve(static_cast<size_t>(buildSceneCount));
		}
		catch (const std::exception&)
		{
			return false;
		}
		for (uint64_t index = 0; index < buildSceneCount; ++index)
		{
			uint64_t rawHandle = 0;
			if (!ReadLittleEndian<uint64_t>(input, rawHandle) || rawHandle == 0
				|| rawHandle == kManagedPayloadHandle
				|| !uniqueBuildSceneHandles.emplace(rawHandle).second)
				return false;
			buildSceneHandles.emplace_back(rawHandle);
		}
		const bool hasEntryScene = rawEntrySceneHandle != 0;
		if (hasEntryScene != !buildSceneHandles.empty()
			|| (hasEntryScene && uniqueBuildSceneHandles.find(rawEntrySceneHandle)
				== uniqueBuildSceneHandles.end()))
			return false;

		uint64_t indexSize = 0;
		uint64_t dataStart = 0;
		const uint64_t entrySize =
			RuntimeCompatibility::TcpakEntrySize;
		constexpr bool hasEntryDigests = true;
		if (!CheckedMultiply(entryCount, entrySize, indexSize) ||
			!CheckedAdd(headerSize, indexSize, dataStart) || dataStart > packageSize ||
			entryCount > static_cast<uint64_t>((std::numeric_limits<size_t>::max)()))
			return false;

		input.seekg(static_cast<std::streamoff>(headerSize), std::ios::beg);
		if (!input)
			return false;

		std::unordered_map<AssetHandle, CookedEntry> entries;
		std::optional<CookedEntry> managedEnvelopeEntry;
		std::optional<CookedEntry> moduleEnvelopeEntry;
		std::vector<std::pair<uint64_t, uint64_t>> occupiedRanges;
		try
		{
			entries.reserve(static_cast<size_t>(entryCount));
			occupiedRanges.reserve(static_cast<size_t>(entryCount));
		}
		catch (const std::exception&)
		{
			return false;
		}

		for (uint64_t index = 0; index < entryCount; ++index)
		{
			uint64_t rawHandle = 0;
			uint16_t rawType = 0;
			uint16_t flags = 0;
			uint32_t reserved = 0;
			uint64_t offset = 0;
			uint64_t size = 0;
			std::array<uint8_t, 32> digest{};
			if (!ReadLittleEndian<uint64_t>(input, rawHandle) ||
				!ReadLittleEndian<uint16_t>(input, rawType) ||
				!ReadLittleEndian<uint16_t>(input, flags) ||
				!ReadLittleEndian<uint32_t>(input, reserved) ||
				!ReadLittleEndian<uint64_t>(input, offset) ||
				!ReadLittleEndian<uint64_t>(input, size))
				return false;
			if (!input.read(reinterpret_cast<char*>(digest.data()),
					static_cast<std::streamsize>(digest.size())))
				return false;

			if (offset < dataStart || offset > packageSize
				|| size > packageSize - offset)
				return false;

			if (rawHandle == ModulePackage::Handle)
			{
				if (moduleEnvelopeEntry || rawType != static_cast<uint16_t>(AssetType::None)
					|| flags != ModulePackage::EntryFlag || reserved != ModulePackage::EntryTag
					|| size == 0 || size > ModulePackage::MaximumBytes) return false;
				CookedEntry entry; entry.Offset = offset; entry.Size = size;
				entry.SHA256Digest = digest; entry.HasSHA256Digest = hasEntryDigests;
				moduleEnvelopeEntry = entry;
			}
			else if (rawHandle == kManagedPayloadHandle)
			{
				if (managedEnvelopeEntry
					|| rawType != static_cast<uint16_t>(AssetType::None)
					|| flags != kManagedPayloadEntryFlag
					|| reserved != kManagedPayloadEntryTag || size == 0)
					return false;
				CookedEntry managedEntry;
				managedEntry.Offset = offset;
				managedEntry.Size = size;
				managedEntry.SHA256Digest = digest;
				managedEntry.HasSHA256Digest = hasEntryDigests;
				managedEnvelopeEntry = managedEntry;
			}
			else
			{
				if (rawHandle == 0
					|| rawType == static_cast<uint16_t>(AssetType::None)
					|| rawType > static_cast<uint16_t>(AssetType::SkeletalClip)
					|| flags != 0 || reserved != 0)
					return false;
				const AssetHandle handle(rawHandle);
				CookedEntry cookedEntry;
				cookedEntry.Type = static_cast<AssetType>(rawType);
				cookedEntry.Offset = offset;
				cookedEntry.Size = size;
				cookedEntry.SHA256Digest = digest;
				cookedEntry.HasSHA256Digest = hasEntryDigests;
				if (!entries.emplace(handle, cookedEntry).second)
					return false;
			}
			if (size != 0)
				occupiedRanges.emplace_back(offset, offset + size);
		}

		std::sort(occupiedRanges.begin(), occupiedRanges.end());
		for (size_t index = 1; index < occupiedRanges.size(); ++index)
		{
			if (occupiedRanges[index].first < occupiedRanges[index - 1].second)
				return false;
		}

		auto verifyEntryDigest = [&](uint64_t rawHandle,
			const CookedEntry& entry)
		{
			if (!entry.HasSHA256Digest)
				return true;
			std::array<uint8_t, 32> actualDigest{};
			if (!ComputeStreamRangeSHA256(input, entry.Offset, entry.Size,
				actualDigest) || actualDigest != entry.SHA256Digest)
			{
				TC_Core_Error("Rejected tcpak asset {0}: payload SHA-256 does "
					"not match its index entry", rawHandle);
				return false;
			}
			return true;
		};
		std::vector<std::pair<uint64_t, CookedEntry>> digestEntries;
		try
		{
			digestEntries.reserve(entries.size()
				+ (managedEnvelopeEntry ? 1ULL : 0ULL));
			for (const auto& [handle, entry] : entries)
				digestEntries.emplace_back(static_cast<uint64_t>(handle), entry);
			if (managedEnvelopeEntry)
				digestEntries.emplace_back(kManagedPayloadHandle,
					*managedEnvelopeEntry);
			if (moduleEnvelopeEntry)
				digestEntries.emplace_back(ModulePackage::Handle, *moduleEnvelopeEntry);
		}
		catch (const std::exception&)
		{
			return false;
		}
		std::sort(digestEntries.begin(), digestEntries.end(),
			[](const auto& left, const auto& right)
			{
				return left.second.Offset < right.second.Offset;
			});
		for (const auto& [rawHandle, entry] : digestEntries)
		{
			if (!verifyEntryDigest(rawHandle, entry))
				return false;
		}
		for (AssetHandle buildSceneHandle : buildSceneHandles)
		{
			const auto scene = entries.find(buildSceneHandle);
			if (scene == entries.end() || scene->second.Type != AssetType::Scene)
				return false;
		}
		if (static_cast<uint64_t>(mountedPlayerSettings.Icon) != 0)
		{
			const auto icon = entries.find(mountedPlayerSettings.Icon);
			if (icon == entries.end() || icon->second.Type != AssetType::Texture2D)
				return false;
		}

		std::optional<ManagedPackagePayload> mountedManagedPayload;
		std::string validationError;
		std::vector<uint8_t> mountedModulePayload;
		if (moduleEnvelopeEntry && (!ReadStreamRange(input, moduleEnvelopeEntry->Offset,
			moduleEnvelopeEntry->Size, mountedModulePayload)
			|| ComputeSHA256Digest(mountedModulePayload) != moduleEnvelopeEntry->SHA256Digest
			|| !ModulePackage::Validate(mountedModulePayload, validationError)))
		{ TC_Core_Error("Rejected native module payload: {0}", validationError); return false; }
		if (managedEnvelopeEntry)
		{
			std::vector<uint8_t> envelope;
			if (!ReadStreamRange(input, managedEnvelopeEntry->Offset,
				managedEnvelopeEntry->Size, envelope))
				return false;
			if (managedEnvelopeEntry->HasSHA256Digest
				&& ComputeSHA256Digest(envelope)
					!= managedEnvelopeEntry->SHA256Digest)
			{
				TC_Core_Error(
					"Rejected managed tcpak payload: SHA-256 changed during mount");
				return false;
			}
			ManagedPackagePayload parsed;
			if (!ParseManagedEnvelope(envelope, parsed, validationError))
			{
				TC_Core_Error("Rejected managed tcpak payload: {0}", validationError);
				return false;
			}
			mountedManagedPayload = std::move(parsed);
		}

		bool hasCSharpScripts = false;
		std::unordered_set<uint64_t> referencedScriptHandles;
		for (const auto& [handle, entry] : entries)
		{
			(void)handle;
			if (entry.Type != AssetType::Scene && entry.Type != AssetType::Prefab)
				continue;
			std::vector<uint8_t> archiveBytes;
			if (!ReadStreamRange(input, entry.Offset, entry.Size, archiveBytes))
				return false;
			if (entry.HasSHA256Digest
				&& ComputeSHA256Digest(archiveBytes) != entry.SHA256Digest)
			{
				TC_Core_Error("Rejected cooked archive asset {0}: SHA-256 "
					"changed during mount", static_cast<uint64_t>(handle));
				return false;
			}
			const bool formatValid = entry.Type == AssetType::Scene
				? SceneSerializer::ValidateCurrentFormat(archiveBytes, packagePath)
				: PrefabArchiveCodec::ValidateCurrentFormat(archiveBytes, packagePath);
			if (!formatValid)
				return false;
			try
			{
				const std::string serialized(archiveBytes.begin(), archiveBytes.end());
				const YAML::Node root = YAML::Load(serialized);
				const uint32_t expectedSchema = entry.Type == AssetType::Scene
					? SceneSerializer::CurrentSchemaVersion
					: PrefabArchiveCodec::CurrentSchemaVersion;
				if (root["SchemaVersion"].as<uint32_t>() != expectedSchema)
					return false;
				const auto validateReference =
					[&](const SerializedAssetReference& reference)
					{
						const uint64_t rawHandle = static_cast<uint64_t>(reference.Handle);
						if (reference.Kind == SerializedAssetReferenceKind::CSharpScript)
						{
							hasCSharpScripts = true;
							if (rawHandle == 0 || rawHandle == kManagedPayloadHandle)
							{
								validationError = "Cooked archive property "
									+ reference.PropertyPath
									+ " contains an invalid ScriptHandle";
								return false;
							}
							referencedScriptHandles.emplace(rawHandle);
							return true;
						}
						if (rawHandle == 0)
							return true;
						const auto referenced = entries.find(reference.Handle);
						if (referenced == entries.end()
							|| (reference.ExpectedType != AssetType::None
								&& referenced->second.Type != reference.ExpectedType))
						{
							validationError = "Cooked archive property "
								+ reference.PropertyPath
								+ " references a missing or incorrectly typed package asset "
								+ std::to_string(rawHandle);
							return false;
						}
						return true;
					};
				const bool referencesValid = entry.Type == AssetType::Scene
					? AssetReferenceVisitor::VisitScene(root, validateReference,
						validationError)
					: AssetReferenceVisitor::VisitPrefab(root, validateReference,
						validationError);
				if (!referencesValid)
				{
					TC_Core_Error("Rejected cooked archive asset references: {0}",
						validationError);
					return false;
				}
			}
			catch (const std::exception&)
			{
				return false;
			}
		}
		if (hasCSharpScripts && !mountedManagedPayload)
		{
			TC_Core_Error("Rejected tcpak: an archive has CSharpScripts but no managed payload");
			return false;
		}
		if (mountedManagedPayload
			&& !ValidateManagedPackagePayload(*mountedManagedPayload,
				&referencedScriptHandles, validationError))
		{
			TC_Core_Error("Rejected managed tcpak references: {0}", validationError);
			return false;
		}

		if (!StopAndWaitForAsyncLoads())
			return false;
		ReleaseAll();
		{
			std::lock_guard<std::mutex> lock(m_CookedPackageMutex);
			m_CookedPackageStream = std::move(input);
			m_CookedPackageStream.clear();
		}
		m_CookedEntries = std::move(entries);
		m_CookedPackagePath = AbsoluteLexical(packagePath);
		m_CookedPackageSize = packageSize;
		m_CookedPackageVersion = version;
		m_CookedEntrySceneHandle = AssetHandle(rawEntrySceneHandle);
		m_CookedBuildSceneHandles = std::move(buildSceneHandles);
		m_CookedPhysics2DSettings = mountedPhysicsSettings;
		m_CookedPlayerSettings = std::move(mountedPlayerSettings);
		m_CookedManagedPayload = std::move(mountedManagedPayload);
		m_CookedModulePayload = std::move(mountedModulePayload);
		EnableAsyncLoads();
		return true;
	}

	void AssetManager::UnmountCookedPackage()
	{
		if (AssetJobSystem::Get().IsWorkerThread())
		{
			TC_Core_Error("Cooked packages cannot be unmounted from an asset worker thread");
			return;
		}
		if (!IsCookedPackageMounted())
			return;
		if (!StopAndWaitForAsyncLoads())
			return;
		ReleaseAll();
		{
			std::lock_guard<std::mutex> lock(m_CookedPackageMutex);
			m_CookedPackageStream.close();
			m_CookedPackageStream.clear();
		}
		m_CookedEntries.clear();
		m_CookedPackagePath.clear();
		m_CookedPackageSize = 0;
		m_CookedPackageVersion = 0;
		m_CookedEntrySceneHandle = AssetHandle(0);
		m_CookedBuildSceneHandles.clear();
		m_CookedPhysics2DSettings = Physics2DSettings{};
		m_CookedPlayerSettings = PlayerSettings{};
		m_CookedManagedPayload.reset();
		m_CookedModulePayload.clear();
		if (m_RegistryInitialized)
			EnableAsyncLoads();
	}

}
