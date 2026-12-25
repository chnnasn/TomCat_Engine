#include "ScriptableObjectDraft.h"

#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace TomCat {

	namespace {

		std::string EscapeJsonString(const std::string& input)
		{
			std::string out;
			out.reserve(input.size() + 8);
			for (unsigned char c : input)
			{
				switch (c)
				{
					case '\"': out += "\\\""; break;
					case '\\': out += "\\\\"; break;
					case '\b': out += "\\b"; break;
					case '\f': out += "\\f"; break;
					case '\n': out += "\\n"; break;
					case '\r': out += "\\r"; break;
					case '\t': out += "\\t"; break;
					default:
						if (c < 0x20)
						{
							char buf[8];
							std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
							out += buf;
						}
						else
						{
							out.push_back(static_cast<char>(c));
						}
						break;
				}
			}
			return out;
		}

		bool LooksLikeAssetHandleField(const std::string& name)
		{
			return name.size() >= 11 && name.rfind("AssetHandle") == name.size() - 11;
		}

		bool IsInt64Scalar(const std::string& s, int64_t& out)
		{
			if (s.empty())
				return false;
			size_t idx = 0;
			if (s[0] == '-' || s[0] == '+')
				idx = 1;
			if (idx >= s.size())
				return false;
			for (size_t i = idx; i < s.size(); ++i)
			{
				if (s[i] < '0' || s[i] > '9')
					return false;
			}
			try
			{
				size_t parsed = 0;
				out = std::stoll(s, &parsed, 10);
				return parsed == s.size();
			}
			catch (...)
			{
				return false;
			}
		}

		bool IsDoubleScalar(const std::string& s, double& out)
		{
			if (s.empty())
				return false;
			try
			{
				size_t parsed = 0;
				out = std::stod(s, &parsed);
				return parsed == s.size() && std::isfinite(out);
			}
			catch (...)
			{
				return false;
			}
		}

		std::string EmitNodeAsCompactJson(const YAML::Node& node)
		{
			if (!node || node.IsNull())
				return "null";
			if (node.IsScalar())
			{
				const std::string s = node.Scalar();
				if (node.Tag() == "!")
					return "\"" + EscapeJsonString(s) + "\"";
				if (s == "true" || s == "false" || s == "null")
					return s;
				int64_t iv = 0;
				double dv = 0.0;
				if (IsInt64Scalar(s, iv) || IsDoubleScalar(s, dv))
					return s;
				return "\"" + EscapeJsonString(s) + "\"";
			}
			if (node.IsSequence())
			{
				std::string out = "[";
				for (size_t i = 0; i < node.size(); ++i)
				{
					if (i > 0) out += ", ";
					out += EmitNodeAsCompactJson(node[i]);
				}
				out += "]";
				return out;
			}
			if (node.IsMap())
			{
				std::string out = "{";
				bool first = true;
				for (const auto& kv : node)
				{
					if (!first) out += ", ";
					first = false;
					out += "\"" + EscapeJsonString(kv.first.as<std::string>()) + "\": " + EmitNodeAsCompactJson(kv.second);
				}
				out += "}";
				return out;
			}
			return "null";
		}

	} // namespace

	bool ScriptableObjectDraft::LoadFromFile(const std::filesystem::path& path, std::string& outError)
	{
		outError.clear();
		FilePath = path;
		std::ifstream in(path, std::ios::binary);
		if (!in)
		{
			outError = "Could not open data asset file.";
			ReadOnlyCorrupt = true;
			return false;
		}
		std::ostringstream ss;
		ss << in.rdbuf();
		RawOriginalText = ss.str();

		std::error_code ec;
		m_LoadedWriteTime = std::filesystem::last_write_time(path, ec);
		m_HasLoadedWriteTime = !ec;

		if (!ParseJson(RawOriginalText, outError))
		{
			ReadOnlyCorrupt = true;
			Dirty = false;
			return false;
		}
		ReadOnlyCorrupt = false;
		Dirty = false;
		return true;
	}

	bool ScriptableObjectDraft::ParseJson(const std::string& jsonText, std::string& outError)
	{
		outError.clear();
		TypeName.clear();
		Name.clear();
		Fields.clear();
		try
		{
			const YAML::Node root = YAML::Load(jsonText);
			if (!root || !root.IsMap())
			{
				outError = "Data asset root must be a JSON object.";
				return false;
			}
			for (const auto& kv : root)
			{
				const std::string key = kv.first.as<std::string>();
				const YAML::Node& val = kv.second;
				if (key == "$type" && val.IsScalar())
				{
					TypeName = val.as<std::string>();
					continue;
				}
				if (key == "Name" && val.IsScalar())
				{
					Name = val.as<std::string>();
					continue;
				}

				DataAssetField field;
				field.Name = key;
				if (val.IsMap() && val["$assetHandle"] && val["$assetHandle"].IsScalar())
				{
					field.Kind = DataAssetFieldKind::AssetHandle;
					field.Value = val["$assetHandle"].as<uint64_t>();
				}
				else if (val.IsScalar())
				{
					const std::string raw = val.Scalar();
					if (val.Tag() == "!")
					{
						field.Kind = DataAssetFieldKind::String;
						field.Value = raw;
					}
					else if (raw == "true" || raw == "false")
					{
						field.Kind = DataAssetFieldKind::Bool;
						field.Value = (raw == "true");
					}
					else if (LooksLikeAssetHandleField(key))
					{
						uint64_t handleVal = 0;
						try { handleVal = std::stoull(raw); } catch (...) { handleVal = 0; }
						field.Kind = DataAssetFieldKind::AssetHandle;
						field.Value = handleVal;
					}
					else
					{
						int64_t iv = 0;
						double dv = 0.0;
						if (IsInt64Scalar(raw, iv))
						{
							field.Kind = DataAssetFieldKind::Int64;
							field.Value = iv;
						}
						else if (IsDoubleScalar(raw, dv))
						{
							field.Kind = DataAssetFieldKind::Double;
							field.Value = dv;
						}
						else
						{
							field.Kind = DataAssetFieldKind::String;
							field.Value = raw;
						}
					}
				}
				else
				{
					field.Kind = DataAssetFieldKind::RawJson;
					field.Value = EmitNodeAsCompactJson(val);
				}
				Fields.push_back(std::move(field));
			}
			return true;
		}
		catch (const std::exception& e)
		{
			outError = std::string("Invalid data asset JSON: ") + e.what();
			return false;
		}
	}

	std::string ScriptableObjectDraft::SerializeJson() const
	{
		std::ostringstream out;
		out << "{\n";
		bool first = true;
		auto comma = [&]()
		{
			if (!first) out << ",\n";
			first = false;
		};

		if (!TypeName.empty())
		{
			comma();
			out << "  \"$type\": \"" << EscapeJsonString(TypeName) << "\"";
		}
		comma();
		out << "  \"Name\": \"" << EscapeJsonString(Name) << "\"";

		for (const auto& field : Fields)
		{
			comma();
			out << "  \"" << EscapeJsonString(field.Name) << "\": ";
			switch (field.Kind)
			{
				case DataAssetFieldKind::Bool:
					out << (std::get<bool>(field.Value) ? "true" : "false");
					break;
				case DataAssetFieldKind::Int64:
					out << std::get<int64_t>(field.Value);
					break;
				case DataAssetFieldKind::Double:
				{
					const double v = std::get<double>(field.Value);
					std::ostringstream num;
					num << std::setprecision(9) << (std::isfinite(v) ? v : 0.0);
					std::string s = num.str();
					if (s.find('.') == std::string::npos && s.find('e') == std::string::npos && s.find('E') == std::string::npos)
						s += ".0";
					out << s;
					break;
				}
				case DataAssetFieldKind::String:
					out << "\"" << EscapeJsonString(std::get<std::string>(field.Value)) << "\"";
					break;
				case DataAssetFieldKind::AssetHandle:
					if (LooksLikeAssetHandleField(field.Name))
						out << std::get<uint64_t>(field.Value);
					else
						out << "{ \"$assetHandle\": " << std::get<uint64_t>(field.Value) << " }";
					break;
				case DataAssetFieldKind::RawJson:
					out << std::get<std::string>(field.Value);
					break;
			}
		}
		out << "\n}\n";
		return out.str();
	}

	bool ScriptableObjectDraft::HasExternalDiskConflict() const
	{
		if (!m_HasLoadedWriteTime || FilePath.empty())
			return false;
		std::error_code ec;
		const auto current = std::filesystem::last_write_time(FilePath, ec);
		if (ec)
			return true;
		return current != m_LoadedWriteTime;
	}

	bool ScriptableObjectDraft::ApplyToFile(std::string& outError, bool forceOverwrite)
	{
		outError.clear();
		if (ReadOnlyCorrupt || TypeMissing)
		{
			outError = "Refusing destructive write to corrupt or missing-type data asset.";
			return false;
		}
		if (FilePath.empty())
		{
			outError = "Data asset has no target path.";
			return false;
		}
		if (!forceOverwrite && HasExternalDiskConflict())
		{
			outError = "File changed externally on disk. Revert or confirm overwrite.";
			return false;
		}

		const std::string serialized = SerializeJson();

		// Roundtrip validation before touching the real file
		ScriptableObjectDraft roundtrip;
		if (!roundtrip.ParseJson(serialized, outError))
		{
			outError = "Roundtrip validation failed: " + outError;
			return false;
		}

		std::filesystem::path tempPath = FilePath;
		tempPath += ".tmp";
		{
			std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
			if (!out)
			{
				outError = "Could not create temporary staging file.";
				return false;
			}
			out.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
			out.flush();
			if (!out.good())
			{
				outError = "Failed writing staged data asset.";
				return false;
			}
		}

		std::error_code ec;
		std::filesystem::rename(tempPath, FilePath, ec);
		if (ec)
		{
			std::filesystem::copy_file(tempPath, FilePath, std::filesystem::copy_options::overwrite_existing, ec);
			std::error_code rmEc;
			std::filesystem::remove(tempPath, rmEc);
			if (ec)
			{
				outError = "Failed committing staged file: " + ec.message();
				return false;
			}
		}

		RawOriginalText = serialized;
		m_LoadedWriteTime = std::filesystem::last_write_time(FilePath, ec);
		m_HasLoadedWriteTime = !ec;
		Dirty = false;
		return true;
	}

	bool ScriptableObjectDraft::RevertFromFile(std::string& outError)
	{
		return LoadFromFile(FilePath, outError);
	}

	bool ScriptableObjectDraft::CreateNewFile(
		const std::filesystem::path& path,
		const std::string& typeName,
		const std::string& displayName,
		const std::vector<DataAssetField>& initialFields,
		std::string& outError)
	{
		ScriptableObjectDraft draft;
		draft.FilePath = path;
		draft.TypeName = typeName;
		draft.Name = displayName.empty() ? path.stem().string() : displayName;
		draft.Fields = initialFields;
		std::error_code ec;
		if (path.has_parent_path())
			std::filesystem::create_directories(path.parent_path(), ec);
		return draft.ApplyToFile(outError, true);
	}

	std::vector<AssetHandle> ScriptableObjectDraft::ExtractAssetReferences() const
	{
		std::vector<AssetHandle> refs;
		for (const auto& field : Fields)
		{
			if (field.Kind == DataAssetFieldKind::AssetHandle)
			{
				const uint64_t raw = std::get<uint64_t>(field.Value);
				if (raw != 0)
					refs.push_back(AssetHandle(raw));
			}
		}
		return refs;
	}

}
