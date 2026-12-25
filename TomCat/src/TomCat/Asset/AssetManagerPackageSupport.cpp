#include "tcpch.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "AssetManager.h"
#include "AssetManagerInternal.h"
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

	using namespace AssetManagerDetail;

	namespace {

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

	}

	namespace AssetManagerDetail {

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

	}

	namespace {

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

	}

	namespace AssetManagerDetail {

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

	}

	namespace {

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

	}

	namespace AssetManagerDetail {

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
				if (!HasExactFields(root, { "version", "scripts" }, { "scriptableObjects" },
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
					if ((lifecycle & ~0x7ffffU) != 0)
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
						const bool allowsOptionalManagedType = fieldType == ScriptFieldType::Int32
							|| fieldType == ScriptFieldType::Vector4
							|| fieldType == ScriptFieldType::String
							|| fieldType == ScriptFieldType::Entity;
						const YAML::Node managedType = field["typeName"];
						const bool hasManagedType = managedType && !managedType.IsNull();
						if ((needsManagedType && !hasManagedType)
							|| (!needsManagedType && !allowsOptionalManagedType && hasManagedType)
							|| (hasManagedType && !IsNonemptyMetadataString(managedType)))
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

	}

	namespace {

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

	}

	namespace AssetManagerDetail {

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

}
