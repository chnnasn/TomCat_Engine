#include "../EditorVisuals.h"
#include "../DocumentCommands.h"
#include "TomCat/Asset/AuthoringRecovery.h"
#include "../InspectorControls.h"
#include "tcpch.h"
#include "TomCat/Core/InputActionAsset.h"
#include "TomCat/Gameplay/VfxGraph.h"

#include "ContentBrowserPanel.h"
#include "AuthoringTemplates.h"
#include "TomCat/Asset/AnimationMontage.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Scene/Entity.h"
#include "../AssetFileTransfer.h"

#include <ImGui/imgui.h>
#include <ImGui/imgui_internal.h>
#include <yaml-cpp/yaml.h>
#include "TomCat/Asset/ShaderArtifact.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/Framebuffer.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/MaterialCache.h"
#include <glm/gtc/matrix_transform.hpp>
#include "TomCat/Audio/AudioClip.h"
#include "TomCat/Renderer/Font.h"
#include <stb_image/stb_image.h>

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef TC_PLATFORM_WINDOWS
#include <shellapi.h>
#pragma comment(lib, "Shell32.lib")
#endif

#include "TomCat/Editor/ProjectManager.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/ContentHash.h"
#include "TomCat/Asset/SpriteAsset.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/ImGui/ImGuiCallback.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"
#include "TomCat/Utils/PlatformUtils.h"
#include "../EditorDragDrop.h"

namespace TomCat {

	extern const std::filesystem::path g_AssetPath = "Assets";

	namespace {

		const std::unordered_set<std::string> s_ImageExtensions = {
			".png", ".jpg", ".jpeg", ".bmp", ".tga", ".gif", ".psd", ".hdr", ".pic"
		};
		constexpr const char* kAssetDirectoryPayloadID = "TOMCAT_ASSET_DIRECTORY";
		constexpr const char* kStoredAssetsRoot = "@assets";
		constexpr const char* kStoredPackagesRoot = "@packages";
		std::filesystem::path LexicalPath(const std::filesystem::path& path);

		const BuiltInSpriteAsset* FindBuiltInSpriteAtPath(
			const std::filesystem::path& path,
			const std::filesystem::path& packagesRoot)
		{
			for (const BuiltInSpriteAsset& asset : GetBuiltInSpriteAssets())
			{
				const std::filesystem::path assetPath = packagesRoot /
					UTF8ToPath(asset.PackageRelativePath);
				if (LexicalPath(path) == LexicalPath(assetPath))
					return &asset;
			}
			return nullptr;
		}

		ImTextureID ToImGuiTextureID(const Ref<Texture2D>& texture)
		{
			return texture
				? reinterpret_cast<ImTextureID>(static_cast<uintptr_t>(texture->GetUITextureID()))
				: nullptr;
		}

		void DrawTreeIcon(const Ref<Texture2D>& texture, const ImVec2& itemMin,
			const ImVec2& itemMax, ImU32 tint = IM_COL32_WHITE)
		{
			if (!texture)
				return;
			const float iconSize = std::min(ImGui::GetFontSize(), std::max(1.0f, itemMax.y - itemMin.y - 2.0f));
			const float scale = iconSize / static_cast<float>(std::max({ 1u, texture->GetWidth(), texture->GetHeight() }));
			const float width = std::max(1.0f, std::round(texture->GetWidth() * scale));
			const float height = std::max(1.0f, std::round(texture->GetHeight() * scale));
			const float x = std::round(itemMin.x + ImGui::GetTreeNodeToLabelSpacing() + (iconSize - width) * 0.5f);
			const float y = std::round(itemMin.y + (itemMax.y - itemMin.y - height) * 0.5f);
			ImGui::GetWindowDrawList()->AddImage(ToImGuiTextureID(texture), ImVec2(x, y),
				ImVec2(x + width, y + height), ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f), tint);
		}

		bool IsReadOnlyPath(const std::filesystem::path& path)
		{
			std::error_code error;
			const std::filesystem::perms permissions = std::filesystem::status(path, error).permissions();
			if (error || permissions == std::filesystem::perms::unknown)
				return false;
			constexpr std::filesystem::perms writePermissions =
				std::filesystem::perms::owner_write |
				std::filesystem::perms::group_write |
				std::filesystem::perms::others_write;
			return (permissions & writePermissions) == std::filesystem::perms::none;
		}

		std::string ToLower(std::string value)
		{
			std::transform(value.begin(), value.end(), value.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return value;
		}

		std::string TrimCopy(const std::string& value)
		{
			auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char c) { return std::isspace(c) != 0; });
			auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char c) { return std::isspace(c) != 0; }).base();
			return first < last ? std::string(first, last) : std::string{};
		}

		std::string::size_type FindIniSectionHeader(const std::string& ini,
			std::string_view sectionName)
		{
			std::string::size_type position = 0;
			while ((position = ini.find(sectionName, position)) != std::string::npos)
			{
				const bool lineStart = position == 0 || ini[position - 1] == '\n';
				const size_t end = position + sectionName.size();
				const bool lineEnd = end == ini.size() || ini[end] == '\n' || ini[end] == '\r';
				if (lineStart && lineEnd)
					return position;
				position = end;
			}
			return std::string::npos;
		}

		bool IsValidEntryName(const std::string& name)
		{
			if (name.empty() || name == "." || name == "..")
				return false;
			if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos)
				return false;
			return name.find_first_of("<>:\"|?*") == std::string::npos;
		}

		std::filesystem::path CanonicalPath(const std::filesystem::path& path)
		{
			if (path.empty())
				return {};
			std::error_code error;
			std::filesystem::path result = std::filesystem::weakly_canonical(path, error);
			if (!error)
				return result.lexically_normal();
			error.clear();
			result = std::filesystem::absolute(path, error);
			return (error ? path : result).lexically_normal();
		}

		std::filesystem::path LexicalPath(const std::filesystem::path& path)
		{
			if (path.empty())
				return {};
			std::error_code error;
			const std::filesystem::path absolute = std::filesystem::absolute(path, error);
			return (error ? path : absolute).lexically_normal();
		}

		bool IsWithinRoot(const std::filesystem::path& root, const std::filesystem::path& candidate, bool allowRoot = true)
		{
			const std::filesystem::path normalizedRoot = CanonicalPath(root);
			const std::filesystem::path normalizedCandidate = CanonicalPath(candidate);
			if (normalizedRoot.empty() || normalizedCandidate.empty())
				return false;
			if (normalizedRoot == normalizedCandidate)
				return allowRoot;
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

		bool IsWithinLexicalRoot(const std::filesystem::path& root,
			const std::filesystem::path& candidate, bool allowRoot = true)
		{
			const std::filesystem::path normalizedRoot = LexicalPath(root);
			const std::filesystem::path normalizedCandidate = LexicalPath(candidate);
			if (normalizedRoot.empty() || normalizedCandidate.empty())
				return false;
			if (normalizedRoot == normalizedCandidate)
				return allowRoot;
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

		// Resolve ancestors for containment checks, but deliberately keep the
		// final component lexical. This allows a symlink inside Assets to be
		// renamed or removed without ever applying the operation to its target.
		bool GetManagedMutationPath(const std::filesystem::path& root,
			const std::filesystem::path& candidate, std::filesystem::path& nativePath,
			bool mustExist = true)
		{
			nativePath = LexicalPath(candidate);
			const std::filesystem::path nativeRoot = LexicalPath(root);
			if (nativePath.empty() || nativeRoot.empty() || nativePath == nativeRoot ||
				!IsWithinRoot(root, nativePath.parent_path()))
				return false;

			std::error_code error;
			const std::filesystem::file_status status = std::filesystem::symlink_status(nativePath, error);
			if (error)
				return !mustExist && error == std::errc::no_such_file_or_directory;
			if (!std::filesystem::exists(status))
				return !mustExist;
			if (std::filesystem::is_symlink(status))
				return true;

			// Junctions/reparse directories that resolve outside the asset root are
			// rejected even if symlink_status does not classify them as symlinks.
			return IsWithinRoot(root, nativePath, false);
		}

		bool IsManagedEntry(const std::filesystem::path& root, const std::filesystem::path& candidate)
		{
			std::filesystem::path nativePath;
			return GetManagedMutationPath(root, candidate, nativePath);
		}

		std::filesystem::path RemapPath(const std::filesystem::path& value,
			const std::filesystem::path& oldRoot, const std::filesystem::path& newRoot)
		{
			const std::filesystem::path normalizedValue = LexicalPath(value);
			const std::filesystem::path normalizedOldRoot = LexicalPath(oldRoot);
			if (normalizedValue == normalizedOldRoot)
				return newRoot;
			if (!IsWithinLexicalRoot(normalizedOldRoot, normalizedValue, false))
				return value;
			return newRoot / normalizedValue.lexically_relative(normalizedOldRoot);
		}

		std::filesystem::path MakeUniqueFolderPath(const std::filesystem::path& parent)
		{
			for (uint32_t index = 0; index < 10000; ++index)
			{
				std::string name = "New Folder";
				if (index > 0)
					name += " (" + std::to_string(index) + ")";
				const std::filesystem::path candidate = parent / name;
				std::error_code error;
				if (!std::filesystem::exists(candidate, error))
					return candidate;
			}
			return {};
		}

		struct AtlasInputTextData
		{
			std::string* Value = nullptr;
		};

		int ResizeAtlasInputText(ImGuiInputTextCallbackData* data)
		{
			auto* context = static_cast<AtlasInputTextData*>(data->UserData);
			if (data->EventFlag != ImGuiInputTextFlags_CallbackResize
				|| !context || !context->Value)
				return 0;
			context->Value->resize(static_cast<size_t>(data->BufTextLen));
			data->Buf = context->Value->data();
			return 0;
		}

		bool AtlasInputText(const char* label, std::string& value,
			ImGuiInputTextFlags flags = 0)
		{
			AtlasInputTextData context{ &value };
			return InspectorUI::InputText(label, value.data(), value.capacity() + 1,
				flags | ImGuiInputTextFlags_CallbackResize, ResizeAtlasInputText,
				&context);
		}

		std::string AtlasFloat(float value)
		{
			char buffer[64]{};
			const auto converted = std::to_chars(buffer, buffer + sizeof(buffer), value,
				std::chars_format::general, std::numeric_limits<float>::max_digits10);
			return converted.ec == std::errc{}
				? std::string(buffer, converted.ptr) : std::to_string(value);
		}

		bool DecodeAtlasRGBA(const std::filesystem::path& path,
			std::vector<uint8_t>& pixels, uint32_t& width, uint32_t& height,
			std::string& error)
		{
			pixels.clear();
			width = 0;
			height = 0;
			std::vector<uint8_t> encoded;
			if (!ReadFileForImport(path, encoded, error))
				return false;
			if (encoded.empty() || encoded.size() > static_cast<size_t>(
				(std::numeric_limits<int>::max)()))
			{
				error = "Source image is empty or too large to decode.";
				return false;
			}
			int decodedWidth = 0;
			int decodedHeight = 0;
			int channels = 0;
			stbi_uc* decoded = stbi_load_from_memory(encoded.data(),
				static_cast<int>(encoded.size()), &decodedWidth, &decodedHeight,
				&channels, 4);
			if (!decoded || decodedWidth <= 0 || decodedHeight <= 0)
			{
				error = "Source image could not be decoded as RGBA.";
				if (decoded) stbi_image_free(decoded);
				return false;
			}
			const uint64_t byteCount = static_cast<uint64_t>(decodedWidth)
				* static_cast<uint64_t>(decodedHeight) * 4;
			if (byteCount > (std::numeric_limits<size_t>::max)())
			{
				stbi_image_free(decoded);
				error = "Decoded source image is too large.";
				return false;
			}
			try
			{
				pixels.assign(decoded, decoded + static_cast<size_t>(byteCount));
			}
			catch (const std::exception&)
			{
				stbi_image_free(decoded);
				error = "Decoded source image pixel allocation failed.";
				return false;
			}
			stbi_image_free(decoded);
			width = static_cast<uint32_t>(decodedWidth);
			height = static_cast<uint32_t>(decodedHeight);
			return true;
		}

		std::vector<uint8_t> EncodeAtlasTGA(std::span<const uint8_t> rgba,
			uint32_t width, uint32_t height)
		{
			if (width == 0 || height == 0 || width > 65535 || height > 65535
				|| rgba.size() != static_cast<size_t>(width) * height * 4)
				return {};
			std::vector<uint8_t> output(18 + rgba.size(), 0);
			output[2] = 2;
			output[12] = static_cast<uint8_t>(width & 0xff);
			output[13] = static_cast<uint8_t>(width >> 8);
			output[14] = static_cast<uint8_t>(height & 0xff);
			output[15] = static_cast<uint8_t>(height >> 8);
			output[16] = 32;
			output[17] = 0x28;
			for (size_t source = 0, destination = 18; source < rgba.size();
				source += 4, destination += 4)
			{
				output[destination + 0] = rgba[source + 2];
				output[destination + 1] = rgba[source + 1];
				output[destination + 2] = rgba[source + 0];
				output[destination + 3] = rgba[source + 3];
			}
			return output;
		}

		std::filesystem::path UniquePackedAtlasPath(
			const std::filesystem::path& source)
		{
			for (uint32_t index = 0; index < 10000; ++index)
			{
				std::string name = PathToUTF8(source.stem()) + "_packed";
				if (index != 0) name += "_" + std::to_string(index + 1);
				const std::filesystem::path candidate = source.parent_path()
					/ UTF8ToPath(name + ".tga");
				std::error_code statusError;
				if (!std::filesystem::exists(candidate, statusError) && !statusError)
					return candidate;
			}
			return {};
		}

		std::pair<std::filesystem::path, std::string> MakeUniqueCSharpScriptPath(
			const std::filesystem::path& parent)
		{
			for (uint32_t index = 0; index < 10000; ++index)
			{
				const std::string className = index == 0
					? "PlayerController"
					: "PlayerController" + std::to_string(index);
				const std::filesystem::path candidate = parent / UTF8ToPath(className + ".cs");
				std::error_code fileError;
				const bool fileExists = std::filesystem::exists(candidate, fileError);
				fileError.clear();
				const bool metadataExists = std::filesystem::exists(
					AssetRegistry::GetMetadataPath(candidate), fileError);
				if (!fileExists && !metadataExists)
					return { candidate, className };
			}
			return {};
		}

		std::filesystem::path MakeUniqueAuthoringAssetPath(
			const std::filesystem::path& parent, std::string_view baseName,
			std::string_view extension)
		{
			for (uint32_t index = 0; index < 10000; ++index)
			{
				std::string name(baseName);
				if (index > 0)
					name += " " + std::to_string(index + 1);
				const std::filesystem::path candidate = parent
					/ UTF8ToPath(name + std::string(extension));
				std::error_code fileError;
				const bool fileExists = std::filesystem::exists(candidate, fileError);
				fileError.clear();
				const bool metadataExists = std::filesystem::exists(
					AssetRegistry::GetMetadataPath(candidate), fileError);
				if (!fileExists && !metadataExists)
					return candidate;
			}
			return {};
		}

		bool OpenInAssociatedApplication(const std::filesystem::path& path)
		{
#ifdef TC_PLATFORM_WINDOWS
			const HINSTANCE result = ShellExecuteW(nullptr, L"open", path.c_str(),
				nullptr, path.parent_path().c_str(), SW_SHOWNORMAL);
			return reinterpret_cast<INT_PTR>(result) > 32;
#else
			(void)path;
			return false;
#endif
		}

		bool ResolveExternalScriptEditor(const std::filesystem::path& requested,
			std::filesystem::path& resolved, std::string& errorMessage)
		{
			resolved.clear();
			if (requested.empty())
			{
				errorMessage = "No external C# editor is configured";
				return false;
			}
			resolved = CanonicalPath(requested);
			if (!resolved.is_absolute() || ToLower(PathToUTF8(resolved.extension())) != ".exe")
			{
				errorMessage = "The external C# editor must be an absolute .exe path";
				return false;
			}
			std::error_code error;
			if (!std::filesystem::is_regular_file(resolved, error) || error)
			{
				errorMessage = "The configured external C# editor does not exist or is not a regular file: "
					+ PathToUTF8(resolved);
				return false;
			}
			return true;
		}

		bool OpenInExternalScriptEditor(const std::filesystem::path& editor,
			const std::filesystem::path& script, uint32_t line, uint32_t column, std::string& errorMessage)
		{
#ifdef TC_PLATFORM_WINDOWS
			std::error_code error;
			if (!std::filesystem::is_regular_file(script, error) || error)
			{
				errorMessage = "The C# source no longer exists: " + PathToUTF8(script);
				return false;
			}
			const std::wstring scriptArgument = script.native();
			if (scriptArgument.find(L'\"') != std::wstring::npos)
			{
				errorMessage = "The C# source path cannot be represented as a safe command-line argument";
				return false;
			}
			std::wstring parameters = L"\"" + scriptArgument + L"\"";
			const std::string name = ToLower(PathToUTF8(editor.stem()));
			if (line != 0)
			{
				if (name == "code" || name == "code - insiders")
					parameters = L"--reuse-window --goto \"" + scriptArgument + L":"
						+ std::to_wstring(line) + L":" + std::to_wstring(std::max(1u, column)) + L"\"";
				else if (name == "devenv")
					parameters = L"/Edit " + parameters + L" /Command \"Edit.Goto " + std::to_wstring(line) + L"\"";
				else if (name == "rider" || name == "rider64")
					parameters = L"--line " + std::to_wstring(line) + L" " + parameters;
			}
			const HINSTANCE result = ShellExecuteW(nullptr, L"open", editor.c_str(),
				parameters.c_str(), script.parent_path().c_str(), SW_SHOWNORMAL);
			const INT_PTR code = reinterpret_cast<INT_PTR>(result);
			if (code <= 32)
			{
				errorMessage = "Windows could not launch the configured C# editor (ShellExecute code "
					+ std::to_string(code) + ")";
				return false;
			}
			return true;
#else
			(void)editor;
			(void)script;
			errorMessage = "External C# editor launching is currently implemented for Windows only";
			return false;
#endif
		}

		std::vector<std::filesystem::directory_entry> ReadDirectory(const std::filesystem::path& directory)
		{
			std::vector<std::filesystem::directory_entry> entries;
			std::error_code error;
			for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error))
			{
				if (!AssetRegistry::IsMetaFile(it->path()))
					entries.emplace_back(*it);
			}
			if (error)
				TC_Core_Error("Failed to read directory {0}: {1}", PathToUTF8(directory), error.message());
			std::sort(entries.begin(), entries.end(), [](const auto& lhs, const auto& rhs) {
				std::error_code lhsError, rhsError;
				const bool lhsDirectory = lhs.is_directory(lhsError);
				const bool rhsDirectory = rhs.is_directory(rhsError);
				if (lhsDirectory != rhsDirectory)
					return lhsDirectory;
				return ToLower(PathToUTF8(lhs.path().filename())) < ToLower(PathToUTF8(rhs.path().filename()));
			});
			return entries;
		}

		bool IsRecursiveDirectory(const std::filesystem::directory_entry& entry)
		{
			std::error_code error;
			const bool directory = entry.is_directory(error);
			error.clear();
			return directory && !entry.is_symlink(error);
		}

		std::filesystem::path GetDefaultEditorLayoutPath()
		{
			std::error_code error;
			const std::filesystem::path currentDirectory = std::filesystem::current_path(error);
			return error ? std::filesystem::path("imgui.ini") : currentDirectory / "imgui.ini";
		}

		std::filesystem::path GetEditorLayoutPath(const Ref<Project>& project)
		{
			if (project)
			{
				if (project->GetProjectPath().empty())
				{
					TC_Core_Error("Cannot resolve a Content Browser layout for a project with an empty path");
					return {};
				}
				return project->GetProjectPath().parent_path() / "UserSettings" / "imgui.ini";
			}

			const std::optional<std::filesystem::path> settingsRoot =
				ApplicationPaths::GetProductDataRoot(ApplicationProduct::Editor);
			return settingsRoot ? *settingsRoot / "editor-layout.ini" : std::filesystem::path{};
		}

		bool EnsureSettingsDirectory(const std::filesystem::path& settingsPath)
		{
			if (settingsPath.empty())
				return false;
			const std::filesystem::path directory = settingsPath.parent_path();
			if (directory.empty())
				return true;

			std::error_code error;
			std::filesystem::create_directories(directory, error);
			if (!error)
				return true;

			TC_Core_Error("Failed to create Content Browser settings directory '{0}': {1}",
				PathToUTF8(directory), error.message());
			return false;
		}

		std::string AssetDisplayName(const std::filesystem::path& path, bool isDirectory)
		{
			const std::filesystem::path name = isDirectory ? path.filename() : path.stem();
			return PathToUTF8(name.empty() ? path.filename() : name);
		}

	}

	ContentBrowserPanel::ContentBrowserPanel()
		: m_LayoutMode(TwoColumn)
	{
		RegisterWindowMoreOptionsCallback("Project", [this](ImVec2 popupAnchor)
		{
			m_LayoutOptionsX = popupAnchor.x;
			m_LayoutOptionsY = popupAnchor.y;
			m_OpenLayoutOptions = true;
		});
#ifndef __EMSCRIPTEN__
		SetProject(ProjectManager::Get().GetActiveProject());
#endif
	}

	ContentBrowserPanel::~ContentBrowserPanel()
	{
		RemoveWindowMoreOptionsCallback("Project");
	}

	std::filesystem::path ContentBrowserPanel::GetAssetRoot() const
	{
		return m_CachedAssetRoot.empty() ? LexicalPath(g_AssetPath) : m_CachedAssetRoot;
	}

	std::filesystem::path ContentBrowserPanel::GetPackagesRoot() const
	{
		// EntryPoint places packaged builds in the executable directory before the
		// editor starts, so this resolves the same external Packages tree in both
		// development and distribution builds.
		return m_CachedPackagesRoot.empty() ? LexicalPath("Packages") : m_CachedPackagesRoot;
	}

	std::filesystem::path ContentBrowserPanel::GetRootForPath(const std::filesystem::path& path) const
	{
		const std::filesystem::path packagesRoot = GetPackagesRoot();
		if (IsWithinRoot(packagesRoot, path))
			return packagesRoot;

		const std::filesystem::path assetRoot = GetAssetRoot();
		return IsWithinRoot(assetRoot, path) ? assetRoot : std::filesystem::path{};
	}

	bool ContentBrowserPanel::IsWritablePath(const std::filesystem::path& path) const
	{
		if (!m_AssetMutationsEnabled) return false;
		const std::filesystem::path root = GetRootForPath(path);
		return !root.empty() && LexicalPath(root) == LexicalPath(GetAssetRoot());
	}

	void ContentBrowserPanel::SetActiveScenePath(const std::filesystem::path& path)
	{
		m_ActiveScenePath = path.empty() ? std::filesystem::path{} : LexicalPath(path);
	}

	std::filesystem::path ContentBrowserPanel::GetWritableCreationDirectory() const
	{
		if (!m_Project || !IsWritablePath(m_CurrentDirectory))
			return {};
		std::error_code error;
		const std::filesystem::path directory = CanonicalPath(m_CurrentDirectory);
		return std::filesystem::is_directory(directory, error) && !error
			? directory : std::filesystem::path{};
	}

	void ContentBrowserPanel::SelectAssetPath(const std::filesystem::path& path)
	{
		m_SelectedPath = path;
		if (m_AssetSelectionCallback) m_AssetSelectionCallback(path);
	}

	void ContentBrowserPanel::RevealAsset(const std::filesystem::path& path)
	{
		const std::filesystem::path asset = CanonicalPath(path);
		const std::filesystem::path root = GetRootForPath(asset);
		std::error_code error;
		if (!m_Project || root.empty()
			|| !std::filesystem::is_regular_file(asset, error) || error)
			return;
		m_CurrentDirectory = asset.parent_path();
		SelectAssetPath(asset);
		m_PendingRevealPath = asset;
		m_UserSelectedDirectory = true;
		for (std::filesystem::path directory = m_CurrentDirectory;
			directory.empty() == false && IsWithinRoot(root, directory);
			directory = directory.parent_path())
		{
			const std::string key = PathToUTF8(CanonicalPath(directory));
			m_ExpandedNodes.insert(key);
			m_PendingOpenDirectories.insert(key);
			if (LexicalPath(directory) == LexicalPath(root))
				break;
		}
	}

	void ContentBrowserPanel::SetProject(Ref<Project> project, bool assetManagerAlreadyCommitted)
	{
		m_Previews.clear();
        m_InspectedPath.clear(); m_ImportDrafts.clear(); m_InspectorPreview.reset();
        if (m_AssetSelectionCallback) m_AssetSelectionCallback({});
        m_InspectedAsset=AssetHandle(0); m_AssetSettingsDirty=false; m_AssetSettingsDraft.clear();
		m_Project = std::move(project);
        ++m_PreviewGeneration; m_PreviewQueue.clear();
        m_BrowserCache.Reset(); m_BrowserHandles.clear(); m_BrowserRevision = ~uint64_t(0);
        m_CachedAssetRoot = CanonicalPath(m_Project ? m_Project->GetAssetPath() : g_AssetPath);
        m_CachedPackagesRoot = CanonicalPath("Packages");
        m_BrowserCache.SetReadOnlyRoot(m_CachedPackagesRoot);
		if (!assetManagerAlreadyCommitted)
		{
			if (m_Project)
			{
				if (!AssetManager::Get().SetProject(m_Project))
					TC_Core_Warn("Asset registry scan completed with errors for '{0}'",
						PathToUTF8(m_Project->GetProjectPath()));
			}
			else
				AssetManager::Get().Shutdown();
		}
		m_ProjectStateWritable = true;
		m_ExternalScriptEditor.clear();
		m_CurrentDirectory.clear();
		m_SelectedPath.clear();
		m_PendingRevealPath.clear();
		m_UserSelectedDirectory = false;
		m_ExpandedNodes.clear();
		m_PendingOpenDirectories.clear();
		m_ActiveScenePath.clear();
		m_PendingCreateFolderParent.clear();
		m_PendingCreateScriptParent.clear();
		m_PendingCreateAuthoringAssetParent.clear();
		m_PendingCreateAuthoringAsset = AuthoringAssetKind::None;
		m_RenamePath.clear();
		m_DeletePath.clear();
		m_AtlasEditorPath.clear();
		m_AtlasEditorHandle = AssetHandle(0);
		m_AtlasBaseSettings.clear();
		m_AtlasSlices.clear();
        m_AtlasSelectedSlice=0;
        m_AtlasDragging=false;
        m_AtlasZoom=1.0f;
		m_AtlasEditorError.clear();
		m_OpenAtlasEditorPopup = false;
		LoadLayoutSetting();
		RestoreProjectState();
	}

	void ContentBrowserPanel::RestoreProjectState()
	{
		const std::filesystem::path assetRoot = GetAssetRoot();
		const std::filesystem::path packagesRoot = GetPackagesRoot();
		m_CurrentDirectory = assetRoot;
		if (!m_Project)
			return;

		EditorProjectState state;
		const EditorProjectStateLoadResult loadResult = m_Project->LoadEditorState(state);
		if (loadResult == EditorProjectStateLoadResult::Failed)
			m_ProjectStateWritable = false;
		else if (loadResult == EditorProjectStateLoadResult::Loaded)
			m_ExternalScriptEditor = state.ExternalScriptEditor;

		auto resolveStoredPath = [&](const std::string& stored) {
			if (stored.empty())
				return assetRoot;
			const std::filesystem::path value = UTF8ToPath(stored);
			if (value.is_absolute())
				return GetRootForPath(value).empty() ? assetRoot : CanonicalPath(value);

			std::string normalized = stored;
			std::replace(normalized.begin(), normalized.end(), '\\', '/');
			std::filesystem::path candidate;
			if (normalized == kStoredAssetsRoot)
				candidate = assetRoot;
			else if (normalized.rfind(std::string(kStoredAssetsRoot) + "/", 0) == 0)
				candidate = assetRoot / UTF8ToPath(normalized.substr(std::strlen(kStoredAssetsRoot) + 1));
			else if (normalized == kStoredPackagesRoot)
				candidate = packagesRoot;
			else if (normalized.rfind(std::string(kStoredPackagesRoot) + "/", 0) == 0)
				candidate = packagesRoot / UTF8ToPath(normalized.substr(std::strlen(kStoredPackagesRoot) + 1));
			else
				candidate = assetRoot / value; // Backward-compatible legacy Assets-relative state.

			return GetRootForPath(candidate).empty() ? assetRoot : CanonicalPath(candidate);
		};

		const std::filesystem::path restoredDirectory = resolveStoredPath(
			state.ContentBrowserCurrentDirectory);
		std::error_code error;
		if (std::filesystem::is_directory(restoredDirectory, error))
			m_CurrentDirectory = restoredDirectory;

		for (const std::string& stored : state.ContentBrowserExpandedNodes)
		{
			const std::filesystem::path node = resolveStoredPath(stored);
			error.clear();
			if (!GetRootForPath(node).empty() && std::filesystem::is_directory(node, error))
				m_ExpandedNodes.insert(PathToUTF8(node));
		}
	}

	bool ContentBrowserPanel::Serialize()
	{
		// Do not let automatic shutdown persistence overwrite an existing settings
		// file that failed validation or could not be read during this session.
		if (!m_Project || !m_ProjectStateWritable)
			return false;
		auto storePath = [&](const std::filesystem::path& value) {
			const std::filesystem::path root = GetRootForPath(value);
			if (root.empty())
				return std::string(kStoredAssetsRoot);
			const bool packages = LexicalPath(root) == LexicalPath(GetPackagesRoot());
			const std::string prefix = packages ? kStoredPackagesRoot : kStoredAssetsRoot;
			std::error_code error;
			std::filesystem::path relative = std::filesystem::relative(CanonicalPath(value), root, error);
			if (error || relative.empty() || relative == ".")
				return prefix;
			std::string relativeText = PathToUTF8(relative);
			std::replace(relativeText.begin(), relativeText.end(), '\\', '/');
			return prefix + "/" + relativeText;
		};

		EditorProjectState state;
		state.ContentBrowserCurrentDirectory = storePath(m_CurrentDirectory);
		state.ExternalScriptEditor = m_ExternalScriptEditor;
		std::vector<std::string> storedNodes;
		storedNodes.reserve(m_ExpandedNodes.size());
		for (const std::string& node : m_ExpandedNodes)
		{
			const std::filesystem::path nodePath = UTF8ToPath(node);
			if (!GetRootForPath(nodePath).empty())
				storedNodes.push_back(storePath(nodePath));
		}
		std::sort(storedNodes.begin(), storedNodes.end());
		state.ContentBrowserExpandedNodes = std::move(storedNodes);
		if (!m_Project->SaveEditorState(state))
		{
			m_ProjectStateWritable = false;
			TC_Core_Error("Failed to persist Content Browser state for {0}",
				PathToUTF8(m_Project->GetProjectPath()));
			return false;
		}
		return true;
	}

	void ContentBrowserPanel::LoadLayoutSetting()
	{
		// Always reset before default -> selected layout loading so switching
		// between global/project layouts cannot retain the previous override.
		m_LayoutMode = TwoColumn;

		auto loadFrom = [this](const std::filesystem::path& path)
		{
			std::ifstream input(path, std::ios::binary);
			std::string line;
			bool inSection = false;
			while (std::getline(input, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (line == "[ContentBrowser]")
				{
					inSection = true;
					continue;
				}
				if (!inSection)
					continue;
				if (line.rfind("Layout=", 0) == 0)
				{
					m_LayoutMode = line.substr(7) == "OneColumn" ? OneColumn : TwoColumn;
					break;
				}
				if (!line.empty() && line.front() == '[')
					break;
			}
		};

		// Custom sections need the same default-then-selected-layout precedence as
		// ImGui's managed Window/Table/Docking sections.
		loadFrom(GetDefaultEditorLayoutPath());
		loadFrom(GetEditorLayoutPath(m_Project));
	}

	void ContentBrowserPanel::SaveLayoutSetting()
	{
		const std::filesystem::path iniPath = GetEditorLayoutPath(m_Project);
		if (!EnsureSettingsDirectory(iniPath))
			return;
		std::string ini;
		{
			std::error_code existsError;
			const bool exists = std::filesystem::exists(iniPath, existsError);
			if (existsError)
			{
				TC_Core_Error("Could not inspect Content Browser settings '{0}': {1}",
					PathToUTF8(iniPath), existsError.message());
				return;
			}
			std::ifstream input(iniPath, std::ios::binary);
			if (exists && !input)
			{
				TC_Core_Error("Could not read Content Browser settings '{0}'", PathToUTF8(iniPath));
				return;
			}
			if (input)
			{
				std::ostringstream contents;
				contents << input.rdbuf();
				if (input.bad())
				{
					TC_Core_Error("Failed while reading Content Browser settings '{0}'", PathToUTF8(iniPath));
					return;
				}
				ini = contents.str();
			}
		}
		const std::string sectionName = "[ContentBrowser]";
		const size_t section = FindIniSectionHeader(ini, sectionName);
		if (section != std::string::npos)
		{
			const size_t next = ini.find("\n[", section + sectionName.size());
			ini.erase(section, next == std::string::npos ? std::string::npos : next - section);
		}
		if (!ini.empty() && ini.back() != '\n')
			ini.push_back('\n');
		ini += "[ContentBrowser]\nLayout=";
		ini += m_LayoutMode == OneColumn ? "OneColumn\n" : "TwoColumn\n";
		std::string writeError;
		if (!FileSystem::WriteFileAtomically(iniPath, ini, writeError))
			TC_Core_Error("Failed to save Content Browser layout '{0}': {1}", PathToUTF8(iniPath), writeError);
	}

	void ContentBrowserPanel::OpenAsset(const std::filesystem::path& path, bool isDirectory)
	{
		const std::filesystem::path managedPath = CanonicalPath(path);
		const std::filesystem::path root = GetRootForPath(managedPath);
		std::error_code error;
		if (root.empty() || !std::filesystem::exists(managedPath, error))
		{
			TC_Warn("Refusing to open a file outside the Project Browser roots: {0}", PathToUTF8(path));
			return;
		}
		if (isDirectory)
		{
			if (!std::filesystem::is_directory(managedPath, error))
				return;
			m_CurrentDirectory = managedPath;
			SelectAssetPath(managedPath);
			m_UserSelectedDirectory = true;
			m_ExpandedNodes.insert(PathToUTF8(managedPath));
			return;
		}
		if (!IsWritablePath(managedPath))
		{
			// Allow read-only Package assets supported by the Asset Editor to open in read-only preview mode.
			const auto* roMeta = BrowserMetadata(managedPath);
			if (roMeta && m_AuthoringAssetOpenCallback
				&& (roMeta->Type == AssetType::Mesh || roMeta->Type == AssetType::Texture2D
					|| roMeta->Type == AssetType::Material || roMeta->Type == AssetType::MeshCollider
					|| roMeta->Type == AssetType::PhysicsAsset || roMeta->Type == AssetType::SoundGraph))
			{
				m_AuthoringAssetOpenCallback(roMeta->Handle, roMeta->Type);
				return;
			}
			TC_Warn("Package files are read-only editor resources and cannot be opened as project assets: {0}",
				PathToUTF8(managedPath));
			return;
		}

		const AssetHandle handle = AssetManager::Get().ImportAsset(managedPath);
		const AssetMetadata* metadata = AssetManager::Get().GetRegistry().GetMetadata(handle);
		if (metadata && metadata->Type == AssetType::Scene && m_SceneOpenCallback)
			m_SceneOpenCallback(handle);
		else if (metadata && (metadata->Type == AssetType::AnimationClip
			|| metadata->Type == AssetType::AnimatorController || metadata->Type == AssetType::Timeline || metadata->Type == AssetType::AnimationMontage
			|| metadata->Type == AssetType::TilePalette
			|| metadata->Type == AssetType::Mesh || metadata->Type == AssetType::Texture2D
			|| metadata->Type == AssetType::Material || metadata->Type == AssetType::MeshCollider
			|| metadata->Type == AssetType::PhysicsAsset || metadata->Type == AssetType::SoundGraph || metadata->Type == AssetType::InputActions
			|| metadata->Type == AssetType::VisualEffect || metadata->Type == AssetType::ProceduralGraph)
			&& m_AuthoringAssetOpenCallback)
			m_AuthoringAssetOpenCallback(handle, metadata->Type);
		else if (metadata && metadata->Type == AssetType::CSharpScript)
			OpenCSharpScript(managedPath);
		else
			TC_Warn("Opening this file type is not supported yet: {0}", PathToUTF8(managedPath.filename()));
	}

	bool ContentBrowserPanel::OpenDiagnosticSource(const std::filesystem::path& path, uint32_t line, uint32_t column)
	{
		if (ToLower(PathToUTF8(path.extension())) != ".cs")
			return false;
		// Portable PDBs map the project root to '.', not the editor working directory.
		const auto source = path.is_relative() && m_Project
			? m_Project->GetProjectDirectory() / path : path;
		return OpenCSharpScript(source, line, column);
	}

	bool ContentBrowserPanel::OpenCSharpScript(const std::filesystem::path& path, uint32_t line, uint32_t column)
	{
		const std::filesystem::path scriptPath = CanonicalPath(path);
		if (!m_ExternalScriptEditor.empty())
		{
			std::filesystem::path editor;
			std::string errorMessage;
			if (!ResolveExternalScriptEditor(m_ExternalScriptEditor, editor, errorMessage)
				|| !OpenInExternalScriptEditor(editor, scriptPath, line, column, errorMessage))
			{
				TC_Core_Error("Could not open C# script '{0}' with the configured editor: {1}. "
					"Use Open With... to select another editor.", PathToUTF8(scriptPath),
					errorMessage);
				return false;
			}
			return true;
		}

		if (!OpenInAssociatedApplication(scriptPath))
		{
			TC_Core_Error("Could not open C# script with its associated application: {0}. "
				"Use Open With... to configure an editor.", PathToUTF8(scriptPath));
			return false;
		}
		return true;
	}

	void ContentBrowserPanel::ChooseExternalScriptEditor(
		const std::filesystem::path& scriptPath)
	{
		if (!m_Project || !m_ProjectStateWritable)
		{
			TC_Core_Error("Cannot configure an external C# editor because project user settings are unavailable");
			return;
		}

		const std::filesystem::path selected = FileDialogs::OpenFile(
			"Windows Executable (*.exe)\0*.exe\0");
		if (selected.empty())
			return;

		std::filesystem::path editor;
		std::string errorMessage;
		if (!ResolveExternalScriptEditor(selected, editor, errorMessage))
		{
			TC_Core_Error("Cannot use the selected C# editor: {0}", errorMessage);
			return;
		}

		const std::filesystem::path previous = m_ExternalScriptEditor;
		m_ExternalScriptEditor = editor;
		if (!Serialize())
		{
			m_ExternalScriptEditor = previous;
			TC_Core_Error("The selected C# editor could not be persisted to project user settings");
			return;
		}
		TC_Core_Info("External C# editor set to: {0}", PathToUTF8(editor));
		OpenCSharpScript(scriptPath);
	}

	void ContentBrowserPanel::BeginRename(const std::filesystem::path& path)
	{
		const std::filesystem::path root = GetAssetRoot();
		std::filesystem::path nativePath;
		if (!GetManagedMutationPath(root, path, nativePath))
			return;
		std::error_code typeError;
		if (!std::filesystem::is_directory(nativePath, typeError))
		{
			m_RenameHandle = AssetManager::Get().ImportAsset(nativePath);
			if (static_cast<uint64_t>(m_RenameHandle) == 0)
			{
				TC_Warn("Cannot rename an unregistered or conflicted asset: {0}",
					PathToUTF8(nativePath));
				return;
			}
		}
		else
			m_RenameHandle = AssetHandle(0);
		m_RenamePath = nativePath;
		std::fill(std::begin(m_RenameBuffer), std::end(m_RenameBuffer), '\0');
		const std::string name = PathToUTF8(m_RenamePath.filename());
		std::copy_n(name.begin(), std::min(name.size(), sizeof(m_RenameBuffer) - 1), m_RenameBuffer);
		m_RenameFocus = true;
		m_OpenRenamePopup = true;
	}

	void ContentBrowserPanel::CancelRename()
	{
		m_RenamePath.clear();
		m_RenameHandle = AssetHandle(0);
		m_RenameFocus = false;
	}

	std::filesystem::path ContentBrowserPanel::CommitRename()
	{
		const std::filesystem::path root = GetAssetRoot();
		std::filesystem::path oldPath;
		const std::string newName = TrimCopy(m_RenameBuffer);
		if (!GetManagedMutationPath(root, m_RenamePath, oldPath))
		{
			CancelRename();
			return {};
		}
		if (!IsValidEntryName(newName))
		{
			TC_Warn("'{0}' is not a valid asset name", newName);
			return {};
		}
		if (newName == PathToUTF8(oldPath.filename()))
		{
			CancelRename();
			return oldPath;
		}

		const std::filesystem::path requestedNewPath = oldPath.parent_path() / UTF8ToPath(newName);
		std::filesystem::path newPath;
		std::error_code error;
		const std::filesystem::file_status destinationStatus = std::filesystem::symlink_status(requestedNewPath, error);
		const bool destinationExists = !error && std::filesystem::exists(destinationStatus);
		bool destinationConflicts = destinationExists;
		if (destinationExists)
		{
			error.clear();
			destinationConflicts = !std::filesystem::equivalent(oldPath, requestedNewPath, error) || error;
		}
		error.clear();
		if (!GetManagedMutationPath(root, requestedNewPath, newPath, false) || destinationConflicts)
		{
			TC_Warn("Cannot rename asset to {0}", PathToUTF8(requestedNewPath));
			return {};
		}

		const AssetHandle movedHandle = m_RenameHandle;
		const bool moved = static_cast<uint64_t>(movedHandle) != 0
			? AssetManager::Get().MoveAsset(movedHandle, newPath)
			: AssetManager::Get().MoveAsset(oldPath, newPath);
		if (!moved)
		{
			TC_Core_Error("Failed to rename asset '{0}' to '{1}'",
				PathToUTF8(oldPath), PathToUTF8(newPath));
			return {};
		}

		if (!ApplyMovedPath(oldPath, newPath, movedHandle))
			return {};
		m_RenamePath.clear();
		m_RenameHandle = AssetHandle(0);
		m_RenameFocus = false;
		return newPath;
	}

	bool ContentBrowserPanel::ApplyMovedPath(const std::filesystem::path& oldPath,
		const std::filesystem::path& newPath, AssetHandle movedHandle)
	{
		if (m_AssetRenamedCallback && !m_AssetRenamedCallback(oldPath, newPath))
		{
			const bool rolledBack = static_cast<uint64_t>(movedHandle) != 0
				? AssetManager::Get().MoveAsset(movedHandle, oldPath)
				: AssetManager::Get().MoveAsset(newPath, oldPath);
			if (!rolledBack)
				TC_Core_Error("Asset move callback failed and the move could not be rolled back: '{0}'",
					PathToUTF8(newPath));
			return false;
		}
		m_CurrentDirectory = RemapPath(m_CurrentDirectory, oldPath, newPath);
		SelectAssetPath(RemapPath(m_SelectedPath, oldPath, newPath));
		m_DeletePath = RemapPath(m_DeletePath, oldPath, newPath);
		std::unordered_set<std::string> remappedNodes;
		for (const std::string& node : m_ExpandedNodes)
			remappedNodes.insert(PathToUTF8(RemapPath(UTF8ToPath(node), oldPath, newPath)));
		m_ExpandedNodes.swap(remappedNodes);
		return true;
	}

	void ContentBrowserPanel::RequestDeleteAsset(const std::filesystem::path& path, bool isDirectory)
	{
		const std::filesystem::path root = GetAssetRoot();
		std::filesystem::path nativePath;
		if (!GetManagedMutationPath(root, path, nativePath))
			return;
		m_DeletePath = nativePath;
		m_DeleteIsDirectory = isDirectory;
		m_DeleteHandle = AssetHandle(0);
		if (!isDirectory)
		{
			m_DeleteHandle = AssetManager::Get().ImportAsset(nativePath);
			if (static_cast<uint64_t>(m_DeleteHandle) == 0)
			{
				TC_Warn("Cannot delete an unregistered or conflicted asset through the Content Browser: {0}",
					PathToUTF8(nativePath));
				m_DeletePath.clear();
				return;
			}
		}
		m_DeleteReferences.clear();
		const std::vector<AssetHandle> handles =
			AssetManager::Get().GetRegistry().GetHandlesUnderPath(nativePath);
		std::unordered_set<std::string> seenReferences;
		for (AssetHandle handle : handles)
		{
			for (const AssetReference& reference : AssetManager::Get().FindReferences(handle))
			{
				const std::string key = std::to_string(static_cast<uint64_t>(reference.ReferencedAsset)) + "|" +
					PathToUTF8(reference.FilePath) + "|" + reference.PropertyPath;
				if (seenReferences.emplace(key).second)
					m_DeleteReferences.push_back(reference);
			}
		}
		m_OpenDeletePopup = true;
	}

	void ContentBrowserPanel::DeleteAsset(const std::filesystem::path& path, bool force)
	{
		const std::filesystem::path root = GetAssetRoot();
		std::filesystem::path managedPath;
		if (!GetManagedMutationPath(root, path, managedPath))
		{
			TC_Warn("Refusing to delete an asset outside the project root: {0}", PathToUTF8(path));
			return;
		}

		std::vector<AssetReference> references;
		const bool deleted = !m_DeleteIsDirectory &&
			static_cast<uint64_t>(m_DeleteHandle) != 0
			? AssetManager::Get().DeleteAsset(m_DeleteHandle, force, &references)
			: AssetManager::Get().DeleteAsset(managedPath, force, &references);
		if (!deleted)
		{
			TC_Core_Error("Failed to delete asset '{0}'", PathToUTF8(managedPath));
			return;
		}
		if (m_AssetDeletedCallback)
			m_AssetDeletedCallback(managedPath);

		for (auto it = m_ExpandedNodes.begin(); it != m_ExpandedNodes.end();)
		{
			const std::filesystem::path expandedPath = UTF8ToPath(*it);
			if (LexicalPath(expandedPath) == managedPath || IsWithinLexicalRoot(managedPath, expandedPath, false))
				it = m_ExpandedNodes.erase(it);
			else
				++it;
		}
		if (LexicalPath(m_CurrentDirectory) == managedPath || IsWithinLexicalRoot(managedPath, m_CurrentDirectory, false))
			m_CurrentDirectory = IsWithinRoot(root, managedPath.parent_path()) ? managedPath.parent_path() : root;
		if (LexicalPath(m_SelectedPath) == managedPath || IsWithinLexicalRoot(managedPath, m_SelectedPath, false))
		{
			m_SelectedPath.clear();
			m_UserSelectedDirectory = false;
		}
		m_DeleteHandle = AssetHandle(0);
		m_DeleteReferences.clear();
	}

	void ContentBrowserPanel::FlushPendingCreateFolder()
	{
        if (!m_PendingCreateFolderParent.empty()) m_BrowserCache.Invalidate();
		if (m_PendingCreateFolderParent.empty())
			return;
		const std::filesystem::path root = GetAssetRoot();
		std::filesystem::path parent = CanonicalPath(m_PendingCreateFolderParent);
		m_PendingCreateFolderParent.clear();
		std::error_code error;
		if (!IsWithinRoot(root, parent) || !std::filesystem::is_directory(parent, error))
		{
			TC_Core_Warn("Refusing to create a folder outside Assets: {0}", PathToUTF8(parent));
			return;
		}
		const std::filesystem::path newFolder = MakeUniqueFolderPath(parent);
		if (newFolder.empty() || !std::filesystem::create_directory(newFolder, error) || error)
		{
			TC_Core_Error("Failed to create folder in {0}: {1}", PathToUTF8(parent), error.message());
			return;
		}
		m_CurrentDirectory = parent;
		SelectAssetPath(newFolder);
		m_UserSelectedDirectory = true;
		m_ExpandedNodes.insert(PathToUTF8(parent));
		m_PendingOpenDirectories.insert(PathToUTF8(parent));
		BeginRename(newFolder);
        if(m_AssetsChangedCallback) m_AssetsChangedCallback();
	}

	void ContentBrowserPanel::FlushPendingCreateScript()
	{
        if (!m_PendingCreateScriptParent.empty()) m_BrowserCache.Invalidate();
		if (m_PendingCreateScriptParent.empty())
			return;

		const std::filesystem::path root = GetAssetRoot();
		const std::filesystem::path parent = CanonicalPath(m_PendingCreateScriptParent);
		m_PendingCreateScriptParent.clear();
		std::error_code error;
		if (!IsWithinRoot(root, parent) || !std::filesystem::is_directory(parent, error))
		{
			TC_Core_Warn("Refusing to create a C# script outside Assets: {0}", PathToUTF8(parent));
			return;
		}

		const auto [scriptPath, className] = MakeUniqueCSharpScriptPath(parent);
		if (scriptPath.empty())
		{
			TC_Core_Error("Could not find a unique C# script name in {0}", PathToUTF8(parent));
			return;
		}

		std::string source;
		source.reserve(256);
		source += "using TomCat;\n\n";
		source += "public sealed class " + className + " : MonoBehaviour\n";
		source += "{\n";
		source += "    private void Awake()\n";
		source += "    {\n";
		source += "    }\n\n";
		source += "    private void Update()\n";
		source += "    {\n";
		source += "    }\n";
		source += "}\n";

		std::string writeError;
		if (!FileSystem::WriteFileAtomically(scriptPath, source, writeError))
		{
			TC_Core_Error("Failed to create C# script '{0}': {1}",
				PathToUTF8(scriptPath), writeError);
			return;
		}

		const AssetHandle handle = AssetManager::Get().ImportAsset(scriptPath);
		if (static_cast<uint64_t>(handle) == 0)
		{
			TC_Core_Error("C# script was created but could not be imported: {0}",
				PathToUTF8(scriptPath));
			return;
		}

		m_CurrentDirectory = parent;
		SelectAssetPath(scriptPath);
        if(m_AssetsChangedCallback) m_AssetsChangedCallback();
		m_UserSelectedDirectory = true;
		m_ExpandedNodes.insert(PathToUTF8(parent));
		m_PendingOpenDirectories.insert(PathToUTF8(parent));
	}

	void ContentBrowserPanel::FlushPendingCreateAuthoringAsset()
	{
        if (!m_PendingCreateAuthoringAssetParent.empty()) m_BrowserCache.Invalidate();
		if (m_PendingCreateAuthoringAsset == AuthoringAssetKind::None
			|| m_PendingCreateAuthoringAssetParent.empty())
			return;

		const AuthoringAssetKind kind = m_PendingCreateAuthoringAsset;
		const std::filesystem::path parent = CanonicalPath(
			m_PendingCreateAuthoringAssetParent);
		m_PendingCreateAuthoringAsset = AuthoringAssetKind::None;
		m_PendingCreateAuthoringAssetParent.clear();
		std::error_code statusError;
		if (!IsWithinRoot(GetAssetRoot(), parent)
			|| !std::filesystem::is_directory(parent, statusError) || statusError)
		{
			TC_Core_Warn("Refusing to create an authoring asset outside Assets: {0}",
				PathToUTF8(parent));
			return;
		}

		std::string_view baseName;
		std::string_view extension;
		std::string contents;
		switch (kind)
		{
			case AuthoringAssetKind::Scene: {
                baseName = "New Scene"; extension = ".tomcat";
                auto scene = CreateRef<Scene>(); scene->SetSceneName("New Scene");
                scene->CreateEntity("Main Camera").AddComponent<C_Camera>();
                std::string error;
                if (!SceneSerializer(scene).SerializeDocument(contents,error)) {
                    TC_Core_Error("Could not create scene: {0}",error); return;
                }
                break;
            }
			case AuthoringAssetKind::AnimationClip:
				baseName = "New Animation";
				extension = ".tcanim";
				contents = "TomCatAnimationClip:\n  Version: 1\n  Name: New Animation\n  Loop: true\n  SampleRate: 12\n  Frames: []\n";
				break;
			case AuthoringAssetKind::AnimatorController:
				baseName = AuthoringTemplates::AnimatorController.Name;
				extension = AuthoringTemplates::AnimatorController.Extension;
				contents = AuthoringTemplates::AnimatorController.Text;
				break;
			case AuthoringAssetKind::AnimationMontage:
			{
				baseName="New Montage";
				extension=".tcmontage";
				auto& assets=AssetManager::Get();
				AssetHandle model(0);
				std::string name,error;
				if (!assets.ResolveRigChild(m_MontageClip,AssetType::SkeletalClip,model,name)) return;
				auto rig=assets.LoadSharedSkeleton(model);
				int index=rig ? rig->FindClip(name) : -1;
				if (index<0) { TC_Core_Error("Missing montage clip {0}",name); return; }
				AnimationMontage asset;
				asset.Segments.push_back({1,m_MontageClip,0,std::llround(double(rig->Clips[index].Duration)*AnimationMontage::Ticks)});
				asset.Sections.push_back({1,"Default"});
				if (!asset.Encode(contents,error)) { TC_Core_Error("Cannot create montage: {0}",error); return; }
				break;
			}
			case AuthoringAssetKind::Timeline:
				baseName = AuthoringTemplates::Timeline.Name;
				extension = AuthoringTemplates::Timeline.Extension;
				contents = AuthoringTemplates::Timeline.Text;
				break;
			case AuthoringAssetKind::TilePalette:
				baseName = AuthoringTemplates::TilePalette.Name;
				extension = AuthoringTemplates::TilePalette.Extension;
				contents = AuthoringTemplates::TilePalette.Text;
				break;
			case AuthoringAssetKind::MeshCollider:
				baseName = "New Mesh Collider";
				extension = ".tccollider";
				contents = "TomCatMeshCollider:\n  Version: 1\n  SourceMesh: 0\n  Shapes:\n    - ShapeId: 1\n      Name: Box_1\n      Kind: Box\n      Center: [0, 0, 0]\n      Rotation: [0, 0, 0, 1]\n      HalfExtents: [0.5, 0.5, 0.5]\n      Radius: 0.5\n      CylinderHalfHeight: 0.5\n      AllParts: true\n";
				break;
			case AuthoringAssetKind::PhysicsAsset:
				baseName = "New Physics Asset";
				extension = ".tcphysics";
				contents = "TomCatPhysicsAsset:\n  Version: 1\n  SourceMesh: 0\n  SkeletonSignature: 0\n  TotalMass: 75\n  RecoverBlendDuration: 0.35\n  StartPhysical: false\n  Bones:\n    - BonePath: Hips\n      ParentPath: \"\"\n      MassWeight: 1\n      CapsuleRadius: 0.16\n      CapsuleHalfHeight: 0.2\n      FitLocked: false\n      LimitsEnabled: true\n      SwingConeDeg: 45\n      TwistMinDeg: -30\n      TwistMaxDeg: 30\n";
				break;
			case AuthoringAssetKind::VisualEffect:
				baseName = "New VFX";
				extension = ".tcvfx";
				{ VfxGraph graph; graph.Expand(); contents = graph.Serialize(); }
				break;
			case AuthoringAssetKind::ProceduralGraph:
				baseName = "Placement";
				extension = ".tcpcg";
				contents = R"({"Version":1,"Seed":1,"Side":8,"CellSize":32,"Prototypes":1,"MinNormalY":0.8})";
				break;
			case AuthoringAssetKind::InputActions:
				baseName = "PlayerControls";
				extension = ".tcinput";
				contents = InputActionAsset::CreateDefault().SerializeToYaml();
				break;
			case AuthoringAssetKind::SoundGraph:
				baseName = "New Sound Graph";
				extension = ".tcsound";
				contents = "TomCatSoundGraph:\n  Version: 1\n  EventName: Footstep\n  DefaultSeed: 1337\n  MaxPolyphony: 8\n  Parameters:\n    - Name: surface\n      Kind: String\n      DefaultString: stone\n    - Name: speed\n      Kind: Float\n      DefaultFloat: 3.0\n  Nodes:\n    - Id: 1\n      Kind: EventEntry\n      Name: OnFootstep\n      Pos: [40, 160]\n    - Id: 2\n      Kind: Output\n      Name: SFX Output\n      Pos: [420, 160]\n      BusId: 2\n      BusName: SFX\n      MixerGroup: 2\n  Edges: []\n";
				break;
			case AuthoringAssetKind::DataAsset:
			{
				const std::string typeName = (m_PendingCreateDataAssetType && !m_PendingCreateDataAssetType->TypeName.empty())
					? m_PendingCreateDataAssetType->TypeName : "TomCat.ScriptableObject";
				baseName = (m_PendingCreateDataAssetType && !m_PendingCreateDataAssetType->FileName.empty())
					? m_PendingCreateDataAssetType->FileName : "NewDataAsset";
				extension = ".tcdata";
				std::vector<DataAssetField> fields;
				if (m_PendingCreateDataAssetType)
				{
					for (const auto& f : m_PendingCreateDataAssetType->Fields)
					{
						if (f.Hidden || f.Name == "Name")
							continue;
						DataAssetField df;
						df.Name = f.Name;
						switch (f.Type)
						{
							case ScriptFieldType::Bool:
								df.Kind = DataAssetFieldKind::Bool;
								df.Value = false;
								break;
							case ScriptFieldType::Int32:
							case ScriptFieldType::Int64:
								df.Kind = DataAssetFieldKind::Int64;
								df.Value = int64_t(0);
								break;
							case ScriptFieldType::Float:
							case ScriptFieldType::Double:
								df.Kind = DataAssetFieldKind::Double;
								df.Value = 0.0;
								break;
							case ScriptFieldType::AssetRef:
								df.Kind = DataAssetFieldKind::AssetHandle;
								df.Value = uint64_t(0);
								break;
							default:
								df.Kind = DataAssetFieldKind::String;
								df.Value = std::string{};
								break;
						}
						fields.push_back(std::move(df));
					}
				}
				m_PendingCreateDataAssetType.reset();
				const std::filesystem::path assetPath = MakeUniqueAuthoringAssetPath(
					parent, baseName, extension);
				if (assetPath.empty())
					return;
				std::string createErr;
				if (!ScriptableObjectDraft::CreateNewFile(assetPath, typeName,
					assetPath.stem().string(), fields, createErr))
				{
					TC_Core_Error("Failed to create DataAsset '{0}': {1}", PathToUTF8(assetPath), createErr);
					return;
				}
				if (static_cast<uint64_t>(AssetManager::Get().ImportAsset(assetPath)) == 0)
					return;
				m_CurrentDirectory = parent;
				SelectAssetPath(assetPath);
				m_UserSelectedDirectory = true;
				m_ExpandedNodes.insert(PathToUTF8(parent));
				m_PendingOpenDirectories.insert(PathToUTF8(parent));
				BeginRename(assetPath);
				if (m_AssetsChangedCallback) m_AssetsChangedCallback();
				return;
			}
			case AuthoringAssetKind::None:
				return;
		}

		const std::filesystem::path assetPath = MakeUniqueAuthoringAssetPath(
			parent, baseName, extension);
		if (assetPath.empty())
		{
			TC_Core_Error("Could not find a unique authoring asset name in {0}",
				PathToUTF8(parent));
			return;
		}
		std::string writeError;
		if (!FileSystem::WriteFileAtomically(assetPath, contents, writeError))
		{
			TC_Core_Error("Failed to create authoring asset '{0}': {1}",
				PathToUTF8(assetPath), writeError);
			return;
		}
		if (static_cast<uint64_t>(AssetManager::Get().ImportAsset(assetPath)) == 0)
		{
			TC_Core_Error("Authoring asset was created but could not be imported: {0}",
				PathToUTF8(assetPath));
			return;
		}
		m_CurrentDirectory = parent;
		SelectAssetPath(assetPath);
		m_UserSelectedDirectory = true;
		m_ExpandedNodes.insert(PathToUTF8(parent));
		m_PendingOpenDirectories.insert(PathToUTF8(parent));
		BeginRename(assetPath);
        if(m_AssetsChangedCallback) m_AssetsChangedCallback();
	}

	void ContentBrowserPanel::DrawContextMenuBody(const std::filesystem::path& target,
		bool isDirectory, bool isRoot)
	{
		if (target.empty())
			return;
		const bool writable = IsWritablePath(target);
		if (!writable)
		{
			if (ImGui::MenuItem("Open", nullptr, false, isDirectory))
				OpenAsset(target, true);
			ImGui::Separator();
			std::filesystem::path managedPath;
			const bool canDelete = m_AssetDeletionEnabled && !isRoot
				&& GetManagedMutationPath(GetAssetRoot(), target, managedPath);
			if (canDelete) {
				if (ImGui::MenuItem("Delete")) RequestDeleteAsset(managedPath, isDirectory);
			} else ImGui::MenuItem("Read Only", nullptr, false, false);
			return;
		}
		if (ImGui::BeginMenu("Create"))
		{
            if (ImGui::MenuItem("Scene")) {
                m_PendingCreateAuthoringAssetParent = isDirectory ? target : target.parent_path();
                m_PendingCreateAuthoringAsset = AuthoringAssetKind::Scene;
            }
			if (ImGui::MenuItem("Folder"))
				m_PendingCreateFolderParent = isDirectory ? target : target.parent_path();
			if (ImGui::MenuItem("C# Script"))
				m_PendingCreateScriptParent = isDirectory ? target : target.parent_path();
			ImGui::Separator();
			const std::filesystem::path createParent = isDirectory
				? target : target.parent_path();
			if (ImGui::MenuItem("Animation Clip"))
			{
				m_PendingCreateAuthoringAssetParent = createParent;
				m_PendingCreateAuthoringAsset = AuthoringAssetKind::AnimationClip;
			}
			if (ImGui::BeginMenu("Animation Montage"))
			{
				bool any=false;
				for (auto& [id,metadata]:AssetManager::Get().GetRegistry().GetAssets())
				{
					if (metadata.IsMissing || metadata.Type!=AssetType::Mesh) continue;
					for (auto& clip:metadata.SubAssets)
					{
						if (clip.Type!=AssetType::SkeletalClip) continue;
						any=true;
						auto label=PathToUTF8(metadata.FilePath)+" / "+clip.Name;
						if (ImGui::MenuItem(label.c_str()))
						{
							m_MontageClip=clip.Handle;
							m_PendingCreateAuthoringAssetParent=createParent;
							m_PendingCreateAuthoringAsset=AuthoringAssetKind::AnimationMontage;
						}
					}
				}
				if (!any) ImGui::TextDisabled("Import a model with skeletal clips first.");
				ImGui::EndMenu();
			}
			if (ImGui::MenuItem("Timeline"))
			{
				m_PendingCreateAuthoringAssetParent = createParent;
				m_PendingCreateAuthoringAsset = AuthoringAssetKind::Timeline;
			}
			if (ImGui::MenuItem("Animator Controller"))
			{
				m_PendingCreateAuthoringAssetParent = createParent;
				m_PendingCreateAuthoringAsset = AuthoringAssetKind::AnimatorController;
			}
			if (ImGui::BeginMenu("2D"))
			{
				if (ImGui::MenuItem("Tile Palette"))
				{
					m_PendingCreateAuthoringAssetParent = createParent;
					m_PendingCreateAuthoringAsset = AuthoringAssetKind::TilePalette;
				}
				ImGui::EndMenu();
			}
			ImGui::Separator();
			if (ImGui::MenuItem("Mesh Collider (.tccollider)"))
			{
				m_PendingCreateAuthoringAssetParent = createParent;
				m_PendingCreateAuthoringAsset = AuthoringAssetKind::MeshCollider;
			}
			if (ImGui::MenuItem("Physics Asset (.tcphysics)"))
			{
				m_PendingCreateAuthoringAssetParent = createParent;
				m_PendingCreateAuthoringAsset = AuthoringAssetKind::PhysicsAsset;
			}
			if (ImGui::MenuItem("VFX Graph (.tcvfx)"))
			{
				m_PendingCreateAuthoringAssetParent = createParent;
				m_PendingCreateAuthoringAsset = AuthoringAssetKind::VisualEffect;
			}
			if (ImGui::MenuItem("PCG Placement (.tcpcg)"))
			{
				m_PendingCreateAuthoringAssetParent = createParent;
				m_PendingCreateAuthoringAsset = AuthoringAssetKind::ProceduralGraph;
			}
			if (ImGui::MenuItem("Input Actions (.tcinput)"))
			{
				m_PendingCreateAuthoringAssetParent = createParent;
				m_PendingCreateAuthoringAsset = AuthoringAssetKind::InputActions;
			}
			if (ImGui::MenuItem("Sound Graph (.tcsound)"))
			{
				m_PendingCreateAuthoringAssetParent = createParent;
				m_PendingCreateAuthoringAsset = AuthoringAssetKind::SoundGraph;
			}
			if (ImGui::BeginMenu("ScriptableObject (.tcdata)"))
			{
				const std::vector<EditorDataAssetMetadata> types = m_DataAssetTypesProvider
					? m_DataAssetTypesProvider() : std::vector<EditorDataAssetMetadata>{};
				if (types.empty())
				{
					ImGui::TextDisabled("No compiled [CreateAssetMenu] ScriptableObject types");
					ImGui::Separator();
					if (ImGui::MenuItem("Generic Data Asset (.tcdata)"))
					{
						m_PendingCreateDataAssetType.reset();
						m_PendingCreateAuthoringAssetParent = createParent;
						m_PendingCreateAuthoringAsset = AuthoringAssetKind::DataAsset;
					}
				}
				else
				{
					for (const auto& da : types)
					{
						const std::string label = !da.MenuName.empty() ? da.MenuName : da.TypeName;
						if (ImGui::MenuItem(label.c_str()))
						{
							m_PendingCreateDataAssetType = da;
							m_PendingCreateAuthoringAssetParent = createParent;
							m_PendingCreateAuthoringAsset = AuthoringAssetKind::DataAsset;
						}
					}
				}
				ImGui::EndMenu();
			}
			ImGui::EndMenu();
		}
		if (ImGui::MenuItem("Open"))
			OpenAsset(target, isDirectory);
		const bool csharpScript = !isDirectory
			&& ToLower(PathToUTF8(target.extension())) == ".cs";
#ifndef __EMSCRIPTEN__
		if (csharpScript && ImGui::MenuItem("Open With...", nullptr, false,
			m_Project && m_ProjectStateWritable))
			ChooseExternalScriptEditor(target);
#endif
		if (!isDirectory && AssetTypeFromPath(target) == AssetType::Texture2D
			&& ImGui::MenuItem("Sprite Atlas Tools..."))
			BeginAtlasEditor(target);
		if (!isDirectory)
		{
			// Ship this asset even when no build scene references it.
			AssetManager& assets = AssetManager::Get();
			const AssetMetadata* metadata = assets.GetRegistry().GetMetadata(target);
			const bool packageable = metadata && !metadata->IsMissing
				&& metadata->Type != AssetType::CSharpScript
				&& metadata->Type != AssetType::None;
			if (m_InspectReferencesCallback && metadata && static_cast<uint64_t>(metadata->Handle) != 0 &&
				ImGui::MenuItem("Find References..."))
			{
				m_InspectReferencesCallback(metadata->Handle);
			}
			const bool always = metadata && IsAlwaysPackaged(metadata->ImportSettings);
			if (ImGui::MenuItem("Always Package", nullptr, always,
				packageable && m_ProjectStateWritable))
			{
				AssetImportSettings settings = metadata->ImportSettings;
				if (always)
					settings.erase(AlwaysPackageSettingKey);
				else
					settings[AlwaysPackageSettingKey] = "true";
				if (!assets.SetImportSettings(metadata->Handle, settings))
					TC_Core_Error("Could not update Always Package for '{0}'",
						PathToUTF8(target));
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Include this asset in Cook even when no build scene "
					"references it, e.g. assets C# loads by handle.");
		}
		if (ImGui::MenuItem("Delete", nullptr, false, !isRoot))
			RequestDeleteAsset(target, isDirectory);
		if (ImGui::MenuItem("Rename", nullptr, false, !isRoot))
			BeginRename(target);
	}

	void ContentBrowserPanel::DrawLayoutMenu()
	{
		if (!ImGui::BeginMenu("Layout"))
			return;
		if (ImGui::MenuItem("One Column", nullptr, m_LayoutMode == OneColumn))
		{
			m_LayoutMode = OneColumn;
			SaveLayoutSetting();
		}
		if (ImGui::MenuItem("Two Column", nullptr, m_LayoutMode == TwoColumn))
		{
			m_LayoutMode = TwoColumn;
			SaveLayoutSetting();
		}
		ImGui::EndMenu();
	}

	void ContentBrowserPanel::DrawAssetsMenu()
	{
		if (!m_Project)
		{
			ImGui::MenuItem("No project loaded", nullptr, false, false);
			return;
		}

		auto resolveExistingTarget = [this](const std::filesystem::path& candidate,
			bool requireDirectory, std::filesystem::path& target, bool& isDirectory)
		{
			if (candidate.empty() || GetRootForPath(candidate).empty())
				return false;

			std::error_code error;
			const std::filesystem::file_status status =
				std::filesystem::symlink_status(candidate, error);
			if (error || !std::filesystem::exists(status))
				return false;

			error.clear();
			isDirectory = std::filesystem::is_directory(candidate, error);
			if (error || (requireDirectory && !isDirectory))
				return false;

			target = LexicalPath(candidate);
			return true;
		};

		std::filesystem::path target;
		bool isDirectory = false;
		const bool hadExplicitSelection = m_UserSelectedDirectory;
		const bool hasSelectedTarget = hadExplicitSelection &&
			resolveExistingTarget(m_SelectedPath, false, target, isDirectory);
		if (hadExplicitSelection && !hasSelectedTarget)
		{
			// Never retarget a destructive top-menu command from a vanished asset to
			// its containing folder. Clear the stale selection and make the user
			// reopen the menu before exposing commands for a different target.
			m_SelectedPath.clear();
			m_UserSelectedDirectory = false;
			ImGui::MenuItem("Selected asset is no longer available", nullptr, false, false);
			ImGui::Separator();
			DrawLayoutMenu();
			// A menu popup can remain open across frames. Close it now so the next
			// frame cannot reinterpret this vanished selection as the current folder.
			ImGui::CloseCurrentPopup();
			return;
		}
		if (!hasSelectedTarget &&
			!resolveExistingTarget(m_CurrentDirectory, true, target, isDirectory))
		{
			const std::filesystem::path assetRoot = GetAssetRoot();
			if (!resolveExistingTarget(assetRoot, true, target, isDirectory))
			{
				ImGui::MenuItem("No accessible Assets directory", nullptr, false, false);
				return;
			}
		}

		const std::filesystem::path targetRoot = GetRootForPath(target);
		const bool isRoot = !targetRoot.empty() &&
			CanonicalPath(target) == CanonicalPath(targetRoot);
		DrawContextMenuBody(target, isDirectory, isRoot);
		ImGui::Separator();
		DrawLayoutMenu();
	}

	void ContentBrowserPanel::DrawNodeContextMenu()
	{
		// Item context menus are rendered next to their owning item so ImGui IDs do
		// not depend on a later tree/grid stack. Kept as the common call site hook.
	}

	void ContentBrowserPanel::DrawEmptyContextMenu(const std::filesystem::path& assetRoot)
	{
		if (ImGui::BeginPopupContextWindow("ProjectEmptyContext",
			ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
		{
			const std::filesystem::path target = IsWithinRoot(assetRoot, m_CurrentDirectory)
				? m_CurrentDirectory : assetRoot;
			DrawContextMenuBody(target, true,
				CanonicalPath(target) == CanonicalPath(assetRoot));
			ImGui::Separator();
			DrawLayoutMenu();
			ImGui::EndPopup();
		}
	}

	void ContentBrowserPanel::DrawRenamePopup()
	{
		if (m_OpenRenamePopup)
		{
			ImGui::OpenPopup("Rename Asset");
			m_OpenRenamePopup = false;
		}
		PrepareEditorPopup("Rename Asset",520,true);
        if (ImGui::BeginPopupModal("Rename Asset", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			if (m_RenameFocus)
			{
				ImGui::SetKeyboardFocusHere();
				m_RenameFocus = false;
			}
			ImGui::TextUnformatted("Name");
            ImGui::SetNextItemWidth(-1);
            const bool enter = InspectorUI::InputText("##Name", m_RenameBuffer, sizeof(m_RenameBuffer),
				ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
			if (enter || ImGui::Button("Rename"))
			{
				if (!CommitRename().empty())
					ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel"))
			{
				CancelRename();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	void ContentBrowserPanel::DrawDeleteConfirmation()
	{
		if (m_OpenDeletePopup)
		{
			ImGui::OpenPopup("Delete Asset?");
			m_OpenDeletePopup = false;
		}
		PrepareEditorPopup("Delete Asset?",580,true);
        if (ImGui::BeginPopupModal("Delete Asset?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::TextWrapped("This cannot be undone. Delete '%s'?", PathToUTF8(m_DeletePath.filename()).c_str());
			if (!m_DeleteReferences.empty())
			{
				ImGui::Spacing();
				ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.15f, 1.0f),
					"Referenced by %zu Build Settings, Scene, Prefab, or C# field(s). Forced deletion keeps those references missing:",
					m_DeleteReferences.size());
				const size_t shown = std::min<size_t>(m_DeleteReferences.size(), 6);
				for (size_t index = 0; index < shown; ++index)
				{
					const auto& reference = m_DeleteReferences[index];
					ImGui::BulletText("%s (%s)", PathToUTF8(reference.FilePath).c_str(),
						reference.PropertyPath.c_str());
				}
				if (shown < m_DeleteReferences.size())
					ImGui::TextDisabled("... and %zu more", m_DeleteReferences.size() - shown);
			}
			const char* deleteLabel = m_DeleteReferences.empty() ? "Delete" : "Delete Anyway";
			if (ImGui::Button(deleteLabel))
			{
				DeleteAsset(m_DeletePath, !m_DeleteReferences.empty());
				m_DeletePath.clear();
				m_DeleteHandle = AssetHandle(0);
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel"))
			{
				m_DeletePath.clear();
				m_DeleteHandle = AssetHandle(0);
				m_DeleteReferences.clear();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

    const AssetMetadata* ContentBrowserPanel::BrowserMetadata(const std::filesystem::path& path) const
    {
        TC_PROFILE_SCOPE("Project metadata lookup");
        const auto found = m_BrowserHandles.find(LexicalPath(path));
        return found == m_BrowserHandles.end() ? nullptr : AssetManager::Get().GetRegistry().GetMetadata(found->second);
    }

    void ContentBrowserPanel::UpdateBrowserCache()
    {
        TC_PROFILE_SCOPE("Project snapshot publication");
        const auto revision = AssetManager::Get().GetImportRevision();
        if (revision != m_BrowserRevision || ImGui::GetTime() >= m_NextMetadataRefresh) {
            m_NextMetadataRefresh = ImGui::GetTime() + 1.0;
            m_SearchCacheKey.clear();
            m_BrowserRevision = revision;
            m_BrowserCache.Invalidate();
            m_BrowserHandles.clear();
            for (const auto& [handle, metadata] : AssetManager::Get().GetRegistry().GetAssets())
                m_BrowserHandles.emplace(LexicalPath(GetAssetRoot() / metadata.FilePath), handle);
        }
        m_BrowserCache.Read(GetAssetRoot()); m_BrowserCache.Read(GetPackagesRoot());
        m_BrowserCache.Tick(ImGui::GetTime());
    }

    Ref<Texture2D> ContentBrowserPanel::GetImagePreview(const std::filesystem::path& path)
    {
        TC_PROFILE_SCOPE("Project thumbnail lookup");
        const auto key = LexicalPath(path);
        auto& preview = m_Previews[key];
        preview.LastUsedFrame = ImGui::GetFrameCount();
        if (!preview.Queued && !preview.Texture && m_PreviewQueue.size() < 128) {
            preview.Queued = true;
            if (const auto* entry = m_BrowserCache.Find(key)) preview.Modified = entry->Modified;
            m_PreviewQueue.push_back(key);
        }
        return preview.Texture;
    }

    void ContentBrowserPanel::RefreshImagePreviews()
    {
        TC_PROFILE_SCOPE("Project thumbnail publication");
        // A single worker bounds decoder memory; one <=512x512 RGBA upload per
        // frame bounds main-thread publication to 1 MiB. No GPU work on workers.
        if (m_PreviewJob.valid()) {
            const auto status = m_PreviewJob.wait_for(std::chrono::seconds(0));
            if (status == std::future_status::ready || status == std::future_status::deferred) {
                PreviewResult result;
                try { result = m_PreviewJob.get(); } catch (...) { m_PreviewJob = {}; }
                auto found = m_Previews.find(result.Path);
                if (result.Generation == m_PreviewGeneration && found != m_Previews.end() && found->second.Modified == result.Modified) {
                    TextureArtifactView view; std::string error;
                    if (ParseTextureArtifact(result.Artifact, view, error)) {
                        found->second.SourceWidth = view.Width; found->second.SourceHeight = view.Height;
                        for (const auto& mip : view.Mips) {
                            if (mip.Width > 512 || mip.Height > 512) continue;
                            auto texture = Texture2D::Create(mip.Width, mip.Height);
                            texture->SetData(const_cast<uint8_t*>(mip.Bytes.data()), static_cast<uint32_t>(mip.Bytes.size()));
                            found->second.Texture = std::move(texture);
                            break;
                        }
                    }
                }
            }
        }
        const int frame = ImGui::GetFrameCount();
        for (auto it = m_Previews.begin(); it != m_Previews.end();) {
            const auto* entry = m_BrowserCache.Find(it->first);
            const bool changed = entry && entry->Modified != it->second.Modified;
            if (changed || frame - it->second.LastUsedFrame > 300) it = m_Previews.erase(it);
            else ++it;
        }
        // Evict before drawing: ImGui retains raw texture IDs until submission.
        while (m_Previews.size() > 64) {
            auto oldest = std::min_element(m_Previews.begin(), m_Previews.end(),
                [](const auto& a, const auto& b) { return a.second.LastUsedFrame < b.second.LastUsedFrame; });
            if (oldest == m_Previews.end()) break;
            m_Previews.erase(oldest);
        }
        while (!m_PreviewJob.valid() && !m_PreviewQueue.empty()) {
            const auto path = m_PreviewQueue.front(); m_PreviewQueue.pop_front();
            if (!m_Previews.contains(path)) continue;
            const auto generation = m_PreviewGeneration;
            const auto modified = m_Previews.at(path).Modified;
#ifdef __EMSCRIPTEN__
            constexpr auto policy = std::launch::deferred;
#else
            constexpr auto policy = std::launch::async;
#endif
            m_PreviewJob = std::async(policy, [path, generation, modified] {
                TC_PROFILE_SCOPE("Project thumbnail decode");
                return PreviewResult{path, BuildEditorPreview(path), generation, modified};
            });
        }
    }

	Ref<Texture2D> ContentBrowserPanel::GetAssetIcon(const std::filesystem::path& path,
		bool isDirectory, bool isOpen)
	{
		if (!m_Icons)
			return {};
		auto icon = [&](EditorIcon id) { return m_Icons->Get(id); };

        const auto* file = m_BrowserCache.Find(path);
        if (file && file->Link) return icon(EditorIcon::Link);
        if (isDirectory) return icon(isOpen ? EditorIcon::FolderOpen : EditorIcon::FolderClosed);
        const bool projectAsset = IsWithinLexicalRoot(GetAssetRoot(), path);
        const BuiltInSpriteAsset* builtInSprite = nullptr;
        const AssetMetadata* metadata = projectAsset ? BrowserMetadata(path) : nullptr;
        if (metadata && metadata->IsMissing) return icon(EditorIcon::Missing);
        if (file && file->ReadOnly && AssetTypeFromPath(path) != AssetType::Texture2D)
            return icon(EditorIcon::ReadOnly);

		const std::string extension = ToLower(PathToUTF8(path.extension()));
		if (extension == ".tcproj")
			return icon(EditorIcon::Project);
		if (extension == ".zip" || extension == ".pak" || extension == ".tcpkg" ||
			extension == ".unitypackage")
			return icon(EditorIcon::Package);

		const AssetType type = builtInSprite ? AssetType::Texture2D
			: metadata ? metadata->Type : AssetTypeFromPath(path);
		switch (type)
		{
			case AssetType::Scene:
				return icon(!m_ActiveScenePath.empty() &&
					LexicalPath(path) == m_ActiveScenePath ? EditorIcon::SceneOpen : EditorIcon::SceneClosed);
			case AssetType::Texture2D:
			{
				Ref<Texture2D> texture = GetImagePreview(path);
				return texture ? texture : icon(EditorIcon::Texture);
			}
			case AssetType::Material: return icon(EditorIcon::Material);
			case AssetType::Shader: return icon(EditorIcon::Shader);
			case AssetType::CSharpScript: return icon(EditorIcon::Script);
			case AssetType::Mesh: return icon(EditorIcon::Mesh);
			case AssetType::Audio: return icon(EditorIcon::Audio);
			case AssetType::Font: return icon(EditorIcon::Font);
			case AssetType::None:
			case AssetType::Other:
			default: return icon(EditorIcon::GenericFile);
		}
	}

	void ContentBrowserPanel::BeginAtlasEditor(const std::filesystem::path& path)
	{
		m_AtlasEditorPath.clear();
		m_AtlasEditorHandle = AssetHandle(0);
		m_AtlasBaseSettings.clear();
		m_AtlasSlices.clear();
		m_AtlasEditorError.clear();
		if (!m_Project || !IsWritablePath(path)
			|| AssetTypeFromPath(path) != AssetType::Texture2D)
			return;

		AssetManager& assets = AssetManager::Get();
		const AssetHandle handle = assets.ImportAsset(path);
		const AssetMetadata* metadata = assets.GetRegistry().GetMetadata(handle);
		if (static_cast<uint64_t>(handle) == 0 || !metadata
			|| metadata->Type != AssetType::Texture2D || metadata->IsMissing)
		{
			TC_Core_Error("Could not open Sprite Atlas settings for '{0}'",
				PathToUTF8(path));
			return;
		}

		m_AtlasEditorPath = path;
		m_AtlasEditorHandle = handle;
		m_AtlasBaseSettings = metadata->ImportSettings;
		if (Ref<Texture2D> texture = assets.LoadTexture(handle))
		{
			m_AtlasWidth = std::max(1u, texture->GetWidth());
			m_AtlasHeight = std::max(1u, texture->GetHeight());
		}
		else
		{
			m_AtlasWidth = 1;
			m_AtlasHeight = 1;
		}

		std::vector<AssetSubAsset> parsed;
		std::string parseError;
		if (!ParseSpriteAtlasSettings(m_AtlasBaseSettings, parsed, parseError))
			m_AtlasEditorError = "Existing settings are invalid: " + parseError;
		else
		{
			for (const AssetSubAsset& source : parsed)
			{
				AtlasSliceDraft draft;
				const std::string_view persistent = source.PersistentID;
				draft.StableID = persistent.starts_with("sprite:")
					? persistent.substr(7) : persistent;
				draft.Name = source.Name;
				draft.Rect[0] = static_cast<int>(source.Sprite.X);
				draft.Rect[1] = static_cast<int>(source.Sprite.Y);
				draft.Rect[2] = static_cast<int>(source.Sprite.Width);
				draft.Rect[3] = static_cast<int>(source.Sprite.Height);
				draft.Pivot[0] = source.Sprite.PivotX;
				draft.Pivot[1] = source.Sprite.PivotY;
				draft.PixelsPerUnit = source.Sprite.PixelsPerUnit;
				draft.Border[0] = source.Sprite.BorderLeft;
				draft.Border[1] = source.Sprite.BorderBottom;
				draft.Border[2] = source.Sprite.BorderRight;
				draft.Border[3] = source.Sprite.BorderTop;
				m_AtlasSlices.push_back(std::move(draft));
			}
		}
		m_OpenAtlasEditorPopup = true;
	}

	bool ContentBrowserPanel::SaveAtlasEditor()
	{
		m_AtlasEditorError.clear();
		std::unordered_set<std::string> stableIDs;
		for (size_t index = 0; index < m_AtlasSlices.size(); ++index)
		{
			const AtlasSliceDraft& slice = m_AtlasSlices[index];
			const std::string& id = slice.StableID;
			const std::string& name = slice.Name;
			const bool finite = std::isfinite(slice.Pivot[0])
				&& std::isfinite(slice.Pivot[1])
				&& std::isfinite(slice.PixelsPerUnit)
				&& std::all_of(std::begin(slice.Border), std::end(slice.Border),
					[](float value) { return std::isfinite(value); });
			const uint64_t right = slice.Rect[0] >= 0 && slice.Rect[2] > 0
				? static_cast<uint64_t>(slice.Rect[0]) + slice.Rect[2] : 0;
			const uint64_t bottom = slice.Rect[1] >= 0 && slice.Rect[3] > 0
				? static_cast<uint64_t>(slice.Rect[1]) + slice.Rect[3] : 0;
			if (id.empty() || name.empty() || !stableIDs.emplace(id).second
				|| !finite || slice.Rect[0] < 0 || slice.Rect[1] < 0
				|| slice.Rect[2] <= 0 || slice.Rect[3] <= 0
				|| right > m_AtlasWidth || bottom > m_AtlasHeight
				|| slice.Pivot[0] < 0.0f || slice.Pivot[0] > 1.0f
				|| slice.Pivot[1] < 0.0f || slice.Pivot[1] > 1.0f
				|| slice.PixelsPerUnit <= 0.0f
				|| std::any_of(std::begin(slice.Border), std::end(slice.Border),
					[](float value) { return value < 0.0f; })
				|| slice.Border[0] + slice.Border[2] > slice.Rect[2]
				|| slice.Border[1] + slice.Border[3] > slice.Rect[3])
			{
				m_AtlasEditorError = "Slice " + std::to_string(index + 1)
					+ " has an empty/duplicate ID or invalid Rect, Pivot, PPU or Border.";
				return false;
			}
		}

		AssetImportSettings settings = m_AtlasBaseSettings;
		for (auto iterator = settings.begin(); iterator != settings.end();)
		{
			if (iterator->first.starts_with("Sprite."))
				iterator = settings.erase(iterator);
			else
				++iterator;
		}
		settings["SpriteMode"] = m_AtlasSlices.empty() ? "Single" : "Multiple";
		if (m_AtlasSlices.empty())
			settings.erase("SpriteAtlasSchema");
		else
			settings["SpriteAtlasSchema"] = "2";

		for (const AtlasSliceDraft& slice : m_AtlasSlices)
		{
			const std::string prefix = "Sprite." + slice.StableID + ".";
			settings[prefix + "Name"] = slice.Name;
			settings[prefix + "Rect"] = std::to_string(slice.Rect[0]) + ","
				+ std::to_string(slice.Rect[1]) + "," + std::to_string(slice.Rect[2])
				+ "," + std::to_string(slice.Rect[3]);
			settings[prefix + "Pivot"] = AtlasFloat(slice.Pivot[0]) + ","
				+ AtlasFloat(slice.Pivot[1]);
			settings[prefix + "PixelsPerUnit"] = AtlasFloat(slice.PixelsPerUnit);
			settings[prefix + "Border"] = AtlasFloat(slice.Border[0]) + ","
				+ AtlasFloat(slice.Border[1]) + "," + AtlasFloat(slice.Border[2])
				+ "," + AtlasFloat(slice.Border[3]);
		}

		std::vector<AssetSubAsset> verified;
		if (std::string error; !ParseSpriteAtlasSettings(settings, verified, error))
		{
			m_AtlasEditorError = error;
			return false;
		}
		if (!AssetManager::Get().SetImportSettings(m_AtlasEditorHandle, settings))
		{
			m_AtlasEditorError = "Could not atomically save the .tcmeta import settings.";
			return false;
		}
		m_AtlasBaseSettings = std::move(settings);
		return true;
	}

	bool ContentBrowserPanel::CanOpenSpriteAtlasTools() const
	{
		if (!m_Project || !m_UserSelectedDirectory || m_SelectedPath.empty())
			return false;
		std::error_code error;
		return !std::filesystem::is_directory(m_SelectedPath, error) && !error
			&& AssetTypeFromPath(m_SelectedPath) == AssetType::Texture2D;
	}

	bool ContentBrowserPanel::OpenSpriteAtlasToolsForSelection()
	{
		if (!CanOpenSpriteAtlasTools())
			return false;
		BeginAtlasEditor(m_SelectedPath);
		return true;
	}

	bool ContentBrowserPanel::AutoSliceAtlas(bool grid)
	{
		m_AtlasEditorError.clear();
		std::vector<SpriteAtlasRect> regions;
		std::string error;
		if (grid)
		{
			SpriteAtlasGridOptions options;
			options.CellWidth = static_cast<uint32_t>((std::max)(1, m_AtlasGridCell[0]));
			options.CellHeight = static_cast<uint32_t>((std::max)(1, m_AtlasGridCell[1]));
			options.OffsetX = static_cast<uint32_t>((std::max)(0, m_AtlasGridOffset[0]));
			options.OffsetY = static_cast<uint32_t>((std::max)(0, m_AtlasGridOffset[1]));
			options.SpacingX = static_cast<uint32_t>((std::max)(0, m_AtlasGridSpacing[0]));
			options.SpacingY = static_cast<uint32_t>((std::max)(0, m_AtlasGridSpacing[1]));
			options.IncludePartialCells = m_AtlasGridIncludePartial;
			if (!SliceSpriteAtlasGrid(m_AtlasWidth, m_AtlasHeight, options,
				regions, error))
			{
				m_AtlasEditorError = error;
				return false;
			}
		}
		else
		{
			std::vector<uint8_t> pixels;
			uint32_t width = 0;
			uint32_t height = 0;
			if (!DecodeAtlasRGBA(m_AtlasEditorPath, pixels, width, height, error))
			{
				m_AtlasEditorError = error;
				return false;
			}
			SpriteAtlasSliceOptions options;
			options.AlphaThreshold = static_cast<uint8_t>(std::clamp(
				m_AtlasAlphaThreshold, 1, 255));
			options.MinimumOpaquePixels = static_cast<uint32_t>((std::max)(
				1, m_AtlasMinimumOpaquePixels));
			options.Padding = static_cast<uint32_t>((std::max)(0,
				m_AtlasSlicePadding));
			if (!SliceSpriteAtlasByAlpha(pixels, width, height, options,
				regions, error))
			{
				m_AtlasEditorError = error;
				return false;
			}
			m_AtlasWidth = width;
			m_AtlasHeight = height;
			if (regions.empty())
			{
				m_AtlasEditorError = "Auto Slice found no opaque regions; existing slices were kept.";
				return false;
			}
		}

		std::vector<AssetSubAsset> existing;
		existing.reserve(m_AtlasSlices.size());
		for (const AtlasSliceDraft& draft : m_AtlasSlices)
		{
			if (draft.StableID.empty() || draft.Rect[0] < 0 || draft.Rect[1] < 0
				|| draft.Rect[2] <= 0 || draft.Rect[3] <= 0)
				continue;
			AssetSubAsset slice;
			slice.PersistentID = draft.StableID.starts_with("sprite:")
				? draft.StableID : "sprite:" + draft.StableID;
			slice.Name = draft.Name;
			slice.Type = AssetType::Texture2D;
			slice.Sprite = { static_cast<uint32_t>(draft.Rect[0]),
				static_cast<uint32_t>(draft.Rect[1]),
				static_cast<uint32_t>(draft.Rect[2]),
				static_cast<uint32_t>(draft.Rect[3]), draft.Pivot[0], draft.Pivot[1],
				draft.PixelsPerUnit, draft.Border[0], draft.Border[1],
				draft.Border[2], draft.Border[3] };
			existing.push_back(std::move(slice));
		}
		const float defaultPPU = existing.empty() ? 100.0f
			: existing.front().Sprite.PixelsPerUnit;
		const std::vector<AssetSubAsset> reconciled = ReconcileSpriteAtlasSlices(
			regions, existing, defaultPPU);
		m_AtlasSlices.clear();
		m_AtlasSlices.reserve(reconciled.size());
		for (const AssetSubAsset& source : reconciled)
		{
			AtlasSliceDraft draft;
			draft.StableID = source.PersistentID.starts_with("sprite:")
				? source.PersistentID.substr(7) : source.PersistentID;
			draft.Name = source.Name;
			draft.Rect[0] = static_cast<int>(source.Sprite.X);
			draft.Rect[1] = static_cast<int>(source.Sprite.Y);
			draft.Rect[2] = static_cast<int>(source.Sprite.Width);
			draft.Rect[3] = static_cast<int>(source.Sprite.Height);
			draft.Pivot[0] = source.Sprite.PivotX;
			draft.Pivot[1] = source.Sprite.PivotY;
			draft.PixelsPerUnit = source.Sprite.PixelsPerUnit;
			draft.Border[0] = source.Sprite.BorderLeft;
			draft.Border[1] = source.Sprite.BorderBottom;
			draft.Border[2] = source.Sprite.BorderRight;
			draft.Border[3] = source.Sprite.BorderTop;
			m_AtlasSlices.push_back(std::move(draft));
		}
		return true;
	}

	bool ContentBrowserPanel::ExportPackedAtlas()
	{
		m_AtlasEditorError.clear();
		if (m_AtlasSlices.empty())
		{
			m_AtlasEditorError = "Add or generate at least one slice before packing.";
			return false;
		}
		std::vector<SpriteAtlasRect> regions;
		regions.reserve(m_AtlasSlices.size());
		std::unordered_set<std::string> stableIDs;
		for (const AtlasSliceDraft& slice : m_AtlasSlices)
		{
			const bool finite = std::isfinite(slice.Pivot[0])
				&& std::isfinite(slice.Pivot[1])
				&& std::isfinite(slice.PixelsPerUnit)
				&& std::all_of(std::begin(slice.Border), std::end(slice.Border),
					[](float value) { return std::isfinite(value); });
			if (slice.StableID.empty() || slice.Name.empty()
				|| !stableIDs.emplace(slice.StableID).second || slice.Rect[0] < 0
				|| slice.Rect[1] < 0 || slice.Rect[2] <= 0 || slice.Rect[3] <= 0
				|| !finite || slice.Pivot[0] < 0.0f || slice.Pivot[0] > 1.0f
				|| slice.Pivot[1] < 0.0f || slice.Pivot[1] > 1.0f
				|| slice.PixelsPerUnit <= 0.0f
				|| std::any_of(std::begin(slice.Border), std::end(slice.Border),
					[](float value) { return value < 0.0f; })
				|| slice.Border[0] + slice.Border[2] > slice.Rect[2]
				|| slice.Border[1] + slice.Border[3] > slice.Rect[3])
			{
				m_AtlasEditorError = "Packed export requires valid, uniquely identified slices.";
				return false;
			}
			regions.push_back({ static_cast<uint32_t>(slice.Rect[0]),
				static_cast<uint32_t>(slice.Rect[1]),
				static_cast<uint32_t>(slice.Rect[2]),
				static_cast<uint32_t>(slice.Rect[3]) });
		}

		std::vector<uint8_t> sourcePixels;
		uint32_t sourceWidth = 0;
		uint32_t sourceHeight = 0;
		std::string error;
		if (!DecodeAtlasRGBA(m_AtlasEditorPath, sourcePixels, sourceWidth,
			sourceHeight, error))
		{
			m_AtlasEditorError = error;
			return false;
		}
		SpriteAtlasPackOptions options;
		options.MaximumWidth = static_cast<uint32_t>(std::clamp(
			m_AtlasPackMaximumSize, 1, 16384));
		options.MaximumHeight = options.MaximumWidth;
		options.Padding = static_cast<uint32_t>(std::clamp(
			m_AtlasPackPadding, 0, 1024));
		options.PowerOfTwo = m_AtlasPackPowerOfTwo;
		SpriteAtlasPackedLayout layout;
		std::vector<uint8_t> packedPixels;
		if (!BuildPackedSpriteAtlasRGBA(sourcePixels, sourceWidth, sourceHeight,
			regions, options, layout, packedPixels, error))
		{
			m_AtlasEditorError = error;
			return false;
		}
		const std::vector<uint8_t> encoded = EncodeAtlasTGA(packedPixels,
			layout.Width, layout.Height);
		if (encoded.empty())
		{
			m_AtlasEditorError = "Packed Atlas could not be encoded as TGA.";
			return false;
		}
		const std::filesystem::path outputPath = UniquePackedAtlasPath(
			m_AtlasEditorPath);
		if (outputPath.empty())
		{
			m_AtlasEditorError = "Could not choose a unique packed Atlas path.";
			return false;
		}
		const std::string_view bytes(reinterpret_cast<const char*>(encoded.data()),
			encoded.size());
		if (!FileSystem::WriteFileAtomically(outputPath, bytes, error))
		{
			m_AtlasEditorError = "Could not write packed Atlas: " + error;
			return false;
		}

		AssetImportSettings settings = m_AtlasBaseSettings;
		settings.erase("Primitive");
		for (auto iterator = settings.begin(); iterator != settings.end();)
		{
			if (iterator->first.starts_with("Sprite."))
				iterator = settings.erase(iterator);
			else ++iterator;
		}
		settings["SpriteMode"] = "Multiple";
		settings["SpriteAtlasSchema"] = "2";
		for (size_t index = 0; index < m_AtlasSlices.size(); ++index)
		{
			const AtlasSliceDraft& slice = m_AtlasSlices[index];
			const SpriteAtlasRect& placement = layout.Placements[index];
			const std::string prefix = "Sprite." + slice.StableID + ".";
			settings[prefix + "Name"] = slice.Name;
			settings[prefix + "Rect"] = std::to_string(placement.X) + ","
				+ std::to_string(placement.Y) + "," + std::to_string(placement.Width)
				+ "," + std::to_string(placement.Height);
			settings[prefix + "Pivot"] = AtlasFloat(slice.Pivot[0]) + ","
				+ AtlasFloat(slice.Pivot[1]);
			settings[prefix + "PixelsPerUnit"] = AtlasFloat(slice.PixelsPerUnit);
			settings[prefix + "Border"] = AtlasFloat(slice.Border[0]) + ","
				+ AtlasFloat(slice.Border[1]) + "," + AtlasFloat(slice.Border[2])
				+ "," + AtlasFloat(slice.Border[3]);
		}
		std::vector<AssetSubAsset> verified;
		if (!ParseSpriteAtlasSettings(settings, verified, error))
		{
			m_AtlasEditorError = "Packed Atlas settings are invalid: " + error;
			return false;
		}
		AssetManager& assets = AssetManager::Get();
		const AssetHandle packedHandle = assets.ImportAsset(outputPath);
		if (static_cast<uint64_t>(packedHandle) == 0
			|| !assets.SetImportSettings(packedHandle, settings))
		{
			m_AtlasEditorError = "Packed image was written, but its Sprite metadata could not be saved.";
			return false;
		}
		m_PendingRevealPath = outputPath;
		m_AtlasEditorError = "Created " + PathToUTF8(outputPath.filename()) + " ("
			+ std::to_string(layout.Width) + " x " + std::to_string(layout.Height)
			+ ") with stable slice IDs and metadata.";
		return true;
	}

	void ContentBrowserPanel::DrawAtlasEditorPopup()
	{
		if (m_OpenAtlasEditorPopup)
		{
			ImGui::OpenPopup("Sprite Atlas Tools");
			m_OpenAtlasEditorPopup = false;
		}
		PrepareEditorToolWindow(ImVec2(960,720),ImVec2(620,420));
		if (!ImGui::BeginPopupModal("Sprite Atlas Tools", nullptr))
			return;

		ImGui::TextUnformatted(PathToUTF8(m_AtlasEditorPath.filename()).c_str());
		ImGui::SameLine();
		ImGui::TextDisabled("%u x %u | empty list = Single Sprite",
			m_AtlasWidth, m_AtlasHeight);
		if (!m_AtlasEditorError.empty())
			ImGui::TextWrapped("%s", m_AtlasEditorError.c_str());
		if (ImGui::CollapsingHeader("Auto Slice / Grid Slice / Pack",
			ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::TextDisabled("Alpha islands keep IDs and metadata when they match existing slices.");
			ImGui::SetNextItemWidth(90.0f);
			InspectorUI::InputInt("Alpha threshold", &m_AtlasAlphaThreshold);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(90.0f);
			InspectorUI::InputInt("Minimum pixels", &m_AtlasMinimumOpaquePixels);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(90.0f);
			InspectorUI::InputInt("Slice padding", &m_AtlasSlicePadding);
			if (ImGui::Button("Auto Slice Alpha"))
				AutoSliceAtlas(false);

			ImGui::SetNextItemWidth(150.0f);
			InspectorUI::InputInt2("Grid cell", m_AtlasGridCell);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(150.0f);
			InspectorUI::InputInt2("Grid offset", m_AtlasGridOffset);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(150.0f);
			InspectorUI::InputInt2("Grid spacing", m_AtlasGridSpacing);
			InspectorUI::Toggle("Include partial edge cells", &m_AtlasGridIncludePartial);
			ImGui::SameLine();
			if (ImGui::Button("Slice Grid"))
				AutoSliceAtlas(true);

			ImGui::SetNextItemWidth(100.0f);
			InspectorUI::InputInt("Pack max size", &m_AtlasPackMaximumSize);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(90.0f);
			InspectorUI::InputInt("Pack padding", &m_AtlasPackPadding);
			ImGui::SameLine();
			InspectorUI::Toggle("Power of two", &m_AtlasPackPowerOfTwo);
			ImGui::SameLine();
			if (ImGui::Button("Create Packed TGA Copy"))
				ExportPackedAtlas();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Packs the current slice pixels into a new TGA beside the source. The source stays unchanged.");
		}
        if (Ref<Texture2D> texture = AssetManager::Get().LoadTexture(m_AtlasEditorHandle))
        {
            InspectorUI::SliderFloat("Zoom",&m_AtlasZoom,0.25f,4.0f,"%.2fx");
            ImGui::BeginChild("AtlasCanvas",ImVec2(0,250),true,ImGuiWindowFlags_HorizontalScrollbar);
            const float scale = std::max(0.0001f,std::min((ImGui::GetContentRegionAvail().x - 12.0f) / m_AtlasWidth, 220.0f / m_AtlasHeight)*m_AtlasZoom);
            const ImVec2 size(m_AtlasWidth * scale, m_AtlasHeight * scale);
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            ImGui::Image(ToImGuiTextureID(texture), size, ImVec2(0,1), ImVec2(1,0));
            const bool clicked = ImGui::IsItemClicked();
            if(clicked) m_AtlasDragging=false;
            for (size_t index = 0; index < m_AtlasSlices.size(); ++index)
            {
                const auto& slice = m_AtlasSlices[index];
                const ImVec2 min(origin.x + slice.Rect[0]*scale, origin.y + (m_AtlasHeight-slice.Rect[1]-slice.Rect[3])*scale);
                const ImVec2 max(min.x + slice.Rect[2]*scale, min.y + slice.Rect[3]*scale);
                ImGui::GetWindowDrawList()->AddRect(min, max, index == m_AtlasSelectedSlice ? IM_COL32(70,170,255,255) : IM_COL32(220,220,220,180), 0, 0, 2);
                if (clicked && ImGui::IsMouseHoveringRect(min,max))
                {
                    m_AtlasSelectedSlice=index; m_AtlasDragging=true;
                    m_AtlasDragResize=ImGui::GetIO().KeyShift;
                    m_AtlasDragPivot=ImGui::GetIO().KeyAlt;
                    m_AtlasDragStart={ImGui::GetMousePos().x,ImGui::GetMousePos().y};
                    std::copy_n(slice.Rect,4,m_AtlasDragRect.data());
                }
                if (index == m_AtlasSelectedSlice)
                    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(min.x + slice.Pivot[0]*(max.x-min.x), max.y-slice.Pivot[1]*(max.y-min.y)),4,IM_COL32(255,190,60,255));
            }
            if(m_AtlasDragging && m_AtlasSelectedSlice<m_AtlasSlices.size() && ImGui::IsMouseDown(0))
            {
                auto& selected=m_AtlasSlices[m_AtlasSelectedSlice];
                const int dx=static_cast<int>(std::round((ImGui::GetMousePos().x-m_AtlasDragStart[0])/scale));
                const int dy=static_cast<int>(std::round((ImGui::GetMousePos().y-m_AtlasDragStart[1])/scale));
                if(m_AtlasDragPivot)
                {
                    selected.Pivot[0]=std::clamp(((ImGui::GetMousePos().x-origin.x)/scale-selected.Rect[0])/std::max(1,selected.Rect[2]),0.0f,1.0f);
                    selected.Pivot[1]=std::clamp((m_AtlasHeight-(ImGui::GetMousePos().y-origin.y)/scale-selected.Rect[1])/std::max(1,selected.Rect[3]),0.0f,1.0f);
                }
                else if(m_AtlasDragResize)
                {
                    selected.Rect[2]=std::clamp(m_AtlasDragRect[2]+dx,1,std::max(1,static_cast<int>(m_AtlasWidth)-selected.Rect[0]));
                    selected.Rect[3]=std::clamp(m_AtlasDragRect[3]-dy,1,std::max(1,static_cast<int>(m_AtlasHeight)-selected.Rect[1]));
                }
                else
                {
                    selected.Rect[0]=std::clamp(m_AtlasDragRect[0]+dx,0,std::max(0,static_cast<int>(m_AtlasWidth)-selected.Rect[2]));
                    selected.Rect[1]=std::clamp(m_AtlasDragRect[1]-dy,0,std::max(0,static_cast<int>(m_AtlasHeight)-selected.Rect[3]));
                }
            }
            if(!ImGui::IsMouseDown(0)) m_AtlasDragging=false;
            ImGui::EndChild();
            ImGui::TextWrapped("Drag: move slice. Shift-drag: resize. Alt-drag: pivot. Save commits changes; Cancel discards this draft.");
        }
		const float footer = ImGui::GetFrameHeightWithSpacing() * 2.2f;
		ImGui::BeginChild("AtlasSliceList", ImVec2(0.0f, -footer), true);
		for (size_t index = 0; index < m_AtlasSlices.size(); ++index)
		{
            AtlasSliceDraft& slice = m_AtlasSlices[index];

			ImGui::PushID(static_cast<int>(index));
			const std::string title = slice.Name.empty()
				? "Unnamed Slice" : slice.Name;
			if (ImGui::Selectable((title + "###Slice").c_str(),index==m_AtlasSelectedSlice)) m_AtlasSelectedSlice=index;
            if(index==m_AtlasSelectedSlice)
			{
				AtlasInputText("Stable ID", slice.StableID,
					ImGuiInputTextFlags_ReadOnly);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Persistent identity; renaming the Slice keeps its AssetHandle.");
				AtlasInputText("Name", slice.Name);
				InspectorUI::InputInt4("Rect (X,Y,W,H)", slice.Rect);
				InspectorUI::DragFloat2("Pivot", slice.Pivot, 0.01f, 0.0f, 1.0f);
				InspectorUI::DragFloat("Pixels Per Unit", &slice.PixelsPerUnit, 1.0f, 0.001f);
				InspectorUI::DragFloat4("Border (L,B,R,T)", slice.Border, 0.25f, 0.0f);
			}
			ImGui::PopID();
		}
		ImGui::EndChild();

		const auto sliceAction = InspectorUI::ListFooter("AtlasSlicesFooter", true, m_AtlasSelectedSlice < m_AtlasSlices.size(),
			"Add slice", "Remove selected slice");
		if (sliceAction == InspectorUI::ListAction::Remove)
		{
			m_AtlasSlices.erase(m_AtlasSlices.begin() + m_AtlasSelectedSlice);
			m_AtlasSelectedSlice = m_AtlasSlices.empty() ? 0 : std::min(m_AtlasSelectedSlice, m_AtlasSlices.size() - 1);
		}
		if (sliceAction == InspectorUI::ListAction::Add)
		{
			AtlasSliceDraft slice;
			slice.StableID = std::to_string(static_cast<uint64_t>(UUID()));
			slice.Name = "Sprite " + std::to_string(m_AtlasSlices.size() + 1);
			slice.Rect[2] = static_cast<int>(std::min<uint32_t>(m_AtlasWidth,
				static_cast<uint32_t>(std::numeric_limits<int>::max())));
			slice.Rect[3] = static_cast<int>(std::min<uint32_t>(m_AtlasHeight,
				static_cast<uint32_t>(std::numeric_limits<int>::max())));
			m_AtlasSlices.push_back(std::move(slice));
			m_AtlasSelectedSlice = m_AtlasSlices.size() - 1;
		}
		if (DocumentCommands::Button("Save") && SaveAtlasEditor())
		{
			m_AtlasEditorPath.clear();
			m_AtlasEditorHandle = AssetHandle(0);
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if (ImGui::Button("Cancel"))
		{
			m_AtlasEditorPath.clear();
			m_AtlasEditorHandle = AssetHandle(0);
			m_AtlasSlices.clear();
			m_AtlasEditorError.clear();
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}

	void ContentBrowserPanel::SubmitDragPayload(const std::filesystem::path& path,
		const std::filesystem::path& assetRoot, const Ref<Texture2D>& icon)
	{
		// This is called for every visible file every frame. Importing before this
		// gate invalidates all runtime textures even when the user is not dragging.
		if (!ImGui::BeginDragDropSource())
			return;
		const BuiltInSpriteAsset* builtInSprite =
			FindBuiltInSpriteAtPath(path, GetPackagesRoot());
		// Referencing an asset is independent of creating, renaming or deleting it.
		// Web keeps filesystem mutation actions disabled but still needs Inspector drops.
		const bool projectAsset = LexicalPath(assetRoot) == LexicalPath(GetAssetRoot())
			&& IsWithinRoot(assetRoot, path, false);
		if (!builtInSprite && !projectAsset)
		{
			ImGui::EndDragDropSource();
			return;
		}
		const AssetMetadata* metadata = builtInSprite ? nullptr
			: AssetManager::Get().GetRegistry().GetMetadata(path);
		const AssetHandle handle = builtInSprite ? builtInSprite->Handle
			: metadata && !metadata->IsMissing ? metadata->Handle
			: AssetManager::Get().ImportAsset(path);
		const uint64_t rawHandle = static_cast<uint64_t>(handle);
		if (rawHandle == 0)
		{
			ImGui::EndDragDropSource();
			return;
		}
		ImGui::SetDragDropPayload(AssetDragDropPayloadID, &rawHandle, sizeof(rawHandle));
		if (icon)
			ImGui::Image(ToImGuiTextureID(icon), ImVec2(64.0f, 64.0f),
				ImVec2(0, 1), ImVec2(1, 0));
		ImGui::TextUnformatted(AssetDisplayName(path, false).c_str());
		ImGui::EndDragDropSource();
	}

	void ContentBrowserPanel::SubmitDirectoryDragPayload(const std::filesystem::path& path,
		const std::filesystem::path& assetRoot)
	{
		if (!ImGui::BeginDragDropSource()) return;
        if (!IsWritablePath(path) || LexicalPath(assetRoot) != LexicalPath(GetAssetRoot()) || !IsWithinRoot(assetRoot, path, false)) {
            ImGui::EndDragDropSource(); return;
        }
		std::error_code error;
		const std::filesystem::path relative = std::filesystem::relative(path, assetRoot, error);
		if (!error && !relative.empty())
		{
			const std::wstring payloadPath = relative.wstring();
			ImGui::SetDragDropPayload(kAssetDirectoryPayloadID, payloadPath.c_str(),
				(payloadPath.size() + 1) * sizeof(wchar_t));
			ImGui::TextUnformatted(PathToUTF8(path.filename()).c_str());
		}
		ImGui::EndDragDropSource();
	}

	void ContentBrowserPanel::CopyIntoProject(const std::vector<std::filesystem::path>& paths,
		const std::filesystem::path& directory)
	{
		if (!m_AssetMutationsEnabled || !m_Project || !IsWritablePath(directory)) return;
		bool copied = false;
		for (const auto& source : paths) {
			std::filesystem::path destination;
			std::string error;
			if (CopyAssetFiles(source, directory, destination, error)) {
				copied = true;
				m_PendingRevealPath = destination;
				TC_Core_Info("Imported '{0}' into Project", PathToUTF8(destination));
			} else TC_Core_Error("Could not import '{0}': {1}", PathToUTF8(source), error);
		}
		if (copied) AssetManager::Get().Refresh(false);
	}

	bool ContentBrowserPanel::OnFileDrop(const std::vector<std::filesystem::path>& paths, float x, float y)
	{
		if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) return false;
		const auto* projectWindow = ImGui::FindWindowByName("Project");
		if (!projectWindow) return false;
		// Do not import through another floating panel covering Project.
		const auto& windows = ImGui::GetCurrentContext()->Windows;
		for (int index = windows.Size - 1; index >= 0; --index) {
			const auto* window = windows[index];
			if (!window->WasActive || window->Hidden || (window->Flags & ImGuiWindowFlags_NoMouseInputs)) continue;
			if (!window->OuterRectClipped.Contains(ImVec2(x, y))) continue;
			if (window->RootWindow != projectWindow->RootWindow) return false;
			break;
		}
		// Specific folder rows take precedence over the Project background.
		for (auto target = m_FileDropTargets.rbegin(); target != m_FileDropTargets.rend(); ++target) {
			const auto& bounds = target->Bounds;
			if (x >= bounds[0] && y >= bounds[1] && x < bounds[2] && y < bounds[3]) {
				CopyIntoProject(paths, target->Directory);
				return true;
			}
		}
		return false;
	}

	void ContentBrowserPanel::AcceptAssetMoveTarget(const std::filesystem::path& destinationDirectory)
	{
		if (!m_AssetMutationsEnabled || !IsWithinLexicalRoot(GetAssetRoot(), destinationDirectory))
			return;
		if (ImGui::IsItemVisible()) {
			const auto minimum = ImGui::GetItemRectMin(), maximum = ImGui::GetItemRectMax();
			m_FileDropTargets.push_back({ { minimum.x, minimum.y, maximum.x, maximum.y }, destinationDirectory });
		}
		if (!ImGui::BeginDragDropTarget())
			return;
        if (!IsWritablePath(destinationDirectory)) { ImGui::EndDragDropTarget(); return; }
		if (m_EntityPrefabCreateCallback)
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
				SceneEntityDragDropPayloadID))
			{
				if (payload->IsDelivery() && payload->Data
					&& payload->DataSize == sizeof(uint64_t))
				{
					const uint64_t rawEntity =
						*static_cast<const uint64_t*>(payload->Data);
					if (rawEntity != 0)
						m_EntityPrefabCreateCallback(UUID(rawEntity),
							CanonicalPath(destinationDirectory));
				}
				ImGui::EndDragDropTarget();
				return;
			}
		}

		const std::filesystem::path root = GetAssetRoot();
		std::filesystem::path source;
		AssetHandle sourceHandle = AssetHandle(0);
		if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(AssetDragDropPayloadID))
		{
			if (payload->DataSize == sizeof(uint64_t))
			{
				sourceHandle = AssetHandle(*static_cast<const uint64_t*>(payload->Data));
				source = AssetManager::Get().ResolvePath(sourceHandle);
			}
		}
		else if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDirectoryPayloadID))
		{
			const bool validSize = payload->Data != nullptr &&
				payload->DataSize >= static_cast<int>(sizeof(wchar_t)) &&
				payload->DataSize % static_cast<int>(sizeof(wchar_t)) == 0;
			if (validSize)
			{
				const auto* characters = static_cast<const wchar_t*>(payload->Data);
				const size_t characterCount = static_cast<size_t>(payload->DataSize) / sizeof(wchar_t);
				if (characters[characterCount - 1] == L'\0')
				{
					const std::wstring relativeText(characters, characterCount - 1);
					const std::filesystem::path relativePath(relativeText);
					if (!relativeText.empty() && relativeText.find(L'\0') == std::wstring::npos &&
						!relativePath.is_absolute() && !relativePath.has_root_name() &&
						!relativePath.has_root_directory())
						source = root / relativePath;
				}
			}
		}

		if (!source.empty())
		{
			std::filesystem::path managedSource;
			const std::filesystem::path managedDestinationDirectory = CanonicalPath(destinationDirectory);
			std::error_code error;
			const bool validDestination = IsWithinRoot(root, managedDestinationDirectory) &&
				std::filesystem::is_directory(managedDestinationDirectory, error) && !error;
			if (!GetManagedMutationPath(root, source, managedSource) || !validDestination)
			{
				TC_Core_Error("Rejected invalid Content Browser move from '{0}' to '{1}'",
					PathToUTF8(source), PathToUTF8(destinationDirectory));
			}
			else if (ImGui::GetIO().KeyCtrl)
			{
				CopyIntoProject({ managedSource }, managedDestinationDirectory);
			}
			else if (LexicalPath(managedSource.parent_path()) == LexicalPath(managedDestinationDirectory))
			{
				// Dropping an entry into its current parent is a deliberate no-op, not a reorder.
			}
			else
			{
				error.clear();
				const std::filesystem::file_status sourceStatus =
					std::filesystem::symlink_status(managedSource, error);
				const bool sourceIsDirectory = !error && std::filesystem::is_directory(sourceStatus);
				if (sourceIsDirectory &&
					IsWithinLexicalRoot(managedSource, managedDestinationDirectory))
				{
					TC_Core_Warn("Cannot move directory '{0}' into itself or one of its descendants",
						PathToUTF8(managedSource));
					ImGui::EndDragDropTarget();
					return;
				}

				const std::filesystem::path destination =
					managedDestinationDirectory / managedSource.filename();
				error.clear();
				const std::filesystem::file_status destinationStatus =
					std::filesystem::symlink_status(destination, error);
				if (!error && std::filesystem::exists(destinationStatus))
				{
					TC_Core_Warn("Cannot move '{0}': destination already contains '{1}'",
						PathToUTF8(managedSource), PathToUTF8(destination.filename()));
					ImGui::EndDragDropTarget();
					return;
				}
				if (error && error != std::errc::no_such_file_or_directory)
				{
					TC_Core_Error("Cannot inspect asset move destination '{0}': {1}",
						PathToUTF8(destination), error.message());
					ImGui::EndDragDropTarget();
					return;
				}

				const bool moved = static_cast<uint64_t>(sourceHandle) != 0
					? AssetManager::Get().MoveAsset(sourceHandle, destination)
					: AssetManager::Get().MoveAsset(managedSource, destination);
				if (moved)
				{
					if (!ApplyMovedPath(managedSource, destination, sourceHandle))
						TC_Core_Error("Asset move callback rejected '{0}' -> '{1}'; rollback was requested",
							PathToUTF8(managedSource), PathToUTF8(destination));
				}
				else
					TC_Core_Error("Failed to move asset '{0}' to '{1}'",
						PathToUTF8(managedSource), PathToUTF8(destination));
			}
		}
		ImGui::EndDragDropTarget();
	}

	void ContentBrowserPanel::DrawFileTreeNode(const std::filesystem::path& path,
		const std::filesystem::path& root)
	{
				ImGui::PushID(PathToUTF8(LexicalPath(path)).c_str());
		const bool selected = m_UserSelectedDirectory && LexicalPath(m_SelectedPath) == LexicalPath(path);
		ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen |
			ImGuiTreeNodeFlags_SpanAvailWidth | (selected ? ImGuiTreeNodeFlags_Selected : 0);
		ImGui::TreeNodeEx("##File", flags, "     %s", AssetDisplayName(path, false).c_str());
		Ref<Texture2D> icon = ImGui::IsItemVisible() ? GetAssetIcon(path, false) : Ref<Texture2D>{};
		DrawTreeIcon(icon, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
		// Commit selection on release so a drag keeps the entity Inspector visible.
		if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left)
			&& !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left))
		{
			SelectAssetPath(path);
			m_UserSelectedDirectory = true;
		}
		if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			OpenAsset(path, false);
		SubmitDragPayload(path, root, icon);
		if (ImGui::BeginPopupContextItem("Context"))
		{
			DrawContextMenuBody(path, false, false);
			ImGui::EndPopup();
		}
		if (!m_PendingRevealPath.empty()
			&& LexicalPath(m_PendingRevealPath) == LexicalPath(path))
		{
			ImGui::SetScrollHereY(0.5f);
			m_PendingRevealPath.clear();
		}
		ImGui::PopID();
	}

	void ContentBrowserPanel::DrawDirectoryTree(const std::filesystem::path& directoryPath,
		const std::filesystem::path& root, const char* rootLabel, bool isRoot, bool includeFiles)
	{
        TC_PROFILE_SCOPE("Project tree layout");
        const std::string key = PathToUTF8(LexicalPath(directoryPath));
        const auto& entries = m_BrowserCache.Read(directoryPath);
        const bool hasVisibleChildren = std::any_of(entries.begin(), entries.end(), [&](const auto& entry) {
            return includeFiles || entry.Directory;
        });
        const bool selected = m_UserSelectedDirectory && LexicalPath(m_SelectedPath) == LexicalPath(directoryPath);

		ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow |
			ImGuiTreeNodeFlags_OpenOnDoubleClick | (selected ? ImGuiTreeNodeFlags_Selected : 0);
		if (!hasVisibleChildren)
			flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
		if (isRoot || m_ExpandedNodes.find(key) != m_ExpandedNodes.end())
			flags |= ImGuiTreeNodeFlags_DefaultOpen;
		if (m_PendingOpenDirectories.erase(key) > 0)
			ImGui::SetNextItemOpen(true);

		ImGui::PushID(key.c_str());
		const std::string directoryLabel = isRoot ? rootLabel : PathToUTF8(directoryPath.filename());
		const bool open = ImGui::TreeNodeEx("##Directory", flags, "     %s", directoryLabel.c_str());
		DrawTreeIcon(ImGui::IsItemVisible() ? GetAssetIcon(directoryPath, true, open) : Ref<Texture2D>{},
			ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
		if (isRoot && ImGui::IsItemHovered() && !IsWritablePath(directoryPath))
		{
			ImGui::BeginTooltip();
			ImGui::TextUnformatted("Read-only editor packages");
			ImGui::EndTooltip();
		}
		if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
		{
			SelectAssetPath(directoryPath);
			m_UserSelectedDirectory = true;
			m_CurrentDirectory = directoryPath;
		}
		if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			OpenAsset(directoryPath, true);
		if (ImGui::IsItemToggledOpen())
		{
			if (open) m_ExpandedNodes.insert(key);
			else m_ExpandedNodes.erase(key);
		}
		if (!isRoot)
			SubmitDirectoryDragPayload(directoryPath, root);
		AcceptAssetMoveTarget(directoryPath);
		if (ImGui::BeginPopupContextItem("Context"))
		{
			DrawContextMenuBody(directoryPath, true, isRoot);
			ImGui::EndPopup();
		}
		if (open && hasVisibleChildren)
		{
            size_t filesStart = 0;
            while (filesStart < entries.size() && entries[filesStart].Directory) {
                DrawDirectoryTree(entries[filesStart].Path, root, rootLabel, false, includeFiles);
                ++filesStart;
            }
            if (includeFiles) {
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(entries.size() - filesStart), ImGui::GetTextLineHeightWithSpacing());
                for (size_t index = filesStart; !m_PendingRevealPath.empty() && index < entries.size(); ++index)
                    if (entries[index].Path == m_PendingRevealPath) clipper.ForceDisplayRangeByIndices(static_cast<int>(index - filesStart), static_cast<int>(index - filesStart + 1));
                while (clipper.Step()) for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
                    DrawFileTreeNode(entries[filesStart + index].Path, root);
            }
			ImGui::TreePop();
		}
		ImGui::PopID();
	}

	void ContentBrowserPanel::DrawBreadcrumbs(const std::filesystem::path& root, const char* rootLabel)
	{
		if (ImGui::Button(rootLabel))
			OpenAsset(root, true);
		AcceptAssetMoveTarget(root);
		std::error_code error;
		const std::filesystem::path relative = m_CurrentDirectory.lexically_relative(root);
		if (error || relative == ".")
			return;
		std::filesystem::path accumulated = root;
		for (const auto& part : relative)
		{
			accumulated /= part;
			ImGui::SameLine();
			ImGui::TextDisabled(">");
			ImGui::SameLine();
			ImGui::PushID(PathToUTF8(accumulated).c_str());
			const std::string label = PathToUTF8(part);
			if (ImGui::Button(label.c_str()))
				OpenAsset(accumulated, true);
			AcceptAssetMoveTarget(accumulated);
			ImGui::PopID();
		}
	}

	void ContentBrowserPanel::DrawAssetItem(const ProjectBrowserCache::Entry& entry,
		const std::filesystem::path& root)
	{
		const std::filesystem::path& path = entry.Path;
        const bool isDirectory = entry.Directory;
		Ref<Texture2D> icon = GetAssetIcon(path, isDirectory);
		if (!icon && m_Icons)
			icon = m_Icons->Get(EditorIcon::GenericFile);
		const bool selected = m_UserSelectedDirectory && LexicalPath(m_SelectedPath) == LexicalPath(path);
		ImGui::PushID(PathToUTF8(LexicalPath(path)).c_str());
		if (selected)
			ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Header));
		if (icon)
		{
			ImGui::ImageButton(ToImGuiTextureID(icon), ImVec2(m_ThumbnailSize, m_ThumbnailSize),
				ImVec2(0, 1), ImVec2(1, 0), 0);
		}
		else
			ImGui::Button("##MissingAssetIcon", ImVec2(m_ThumbnailSize, m_ThumbnailSize));
		if (selected)
			ImGui::PopStyleColor();
		// Commit selection on release so a drag keeps the entity Inspector visible.
		if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left)
			&& !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left))
		{
			SelectAssetPath(path);
			m_UserSelectedDirectory = true;
		}
		if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			OpenAsset(path, isDirectory);
		if (isDirectory)
		{
			SubmitDirectoryDragPayload(path, root);
			AcceptAssetMoveTarget(path);
		}
		else
			SubmitDragPayload(path, root, icon);
		if (ImGui::BeginPopupContextItem("Context"))
		{
			DrawContextMenuBody(path, isDirectory, false);
			ImGui::EndPopup();
		}
		ImGui::TextUnformatted(AssetDisplayName(path, isDirectory).c_str());
		if (!m_PendingRevealPath.empty()
			&& LexicalPath(m_PendingRevealPath) == LexicalPath(path))
		{
			ImGui::SetScrollHereY(0.5f);
			m_PendingRevealPath.clear();
		}
		if (!isDirectory &&
			s_ImageExtensions.find(ToLower(PathToUTF8(path.extension()))) != s_ImageExtensions.end() &&
			ImGui::IsItemHovered())
		{
			ImGui::BeginTooltip();
			if (icon)
				ImGui::Image(ToImGuiTextureID(icon), ImVec2(200.0f, 200.0f),
					ImVec2(0, 1), ImVec2(1, 0));
			ImGui::EndTooltip();
		}
		ImGui::NextColumn();
		ImGui::PopID();
	}

	void ContentBrowserPanel::DrawAssetGrid(const std::filesystem::path& root, const char* rootLabel)
	{
		DrawBreadcrumbs(root, rootLabel);
		ImGui::Separator();
		const float cellSize = m_ThumbnailSize + 16.0f;
		const int columns = std::max(1, (int)(ImGui::GetContentRegionAvail().x / cellSize));
		ImGui::Columns(columns, nullptr, false);
		const auto& entries = m_BrowserCache.Read(m_CurrentDirectory);
        const float rowHeight = m_ThumbnailSize + ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y * 2;
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>((entries.size() + columns - 1) / columns), rowHeight);
        while (clipper.Step()) for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            for (int column = 0; column < columns; ++column) {
                const size_t index = static_cast<size_t>(row * columns + column);
                if (index < entries.size()) DrawAssetItem(entries[index], root);
                else ImGui::NextColumn();
            }
        }
		ImGui::Columns(1);
		if (ImGui::GetDragDropPayload())
		{
			const ImVec2 available = ImGui::GetContentRegionAvail();
			if (available.x > 1.0f && available.y > 1.0f)
			{
				ImGui::InvisibleButton("##CurrentDirectoryDropTarget", available);
				AcceptAssetMoveTarget(m_CurrentDirectory);
			}
		}
		if (ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows) && ImGui::GetIO().KeyCtrl)
		{
			m_ThumbnailSize = std::clamp(m_ThumbnailSize - ImGui::GetIO().MouseWheel * 8.0f, 64.0f, 512.0f);
		}
		DrawEmptyContextMenu(root);
	}

#include "ContentBrowserAssetInspector.inl"
#include "ContentBrowser3DInspector.inl"

	void ContentBrowserPanel::OnImGuiRender(bool* open)
	{
		TC_PROFILE_SCOPE("Panel Project");
        m_FileDropTargets.clear();
        UpdateBrowserCache();
		RefreshImagePreviews();
		m_Focused = false;
		// Assets-menu commands must keep advancing even when the docked Project
		// panel is hidden. Modal popups are also drawn after the panel window so
		// they always live in the same parent ImGui scope.
		FlushPendingCreateFolder();
		FlushPendingCreateScript();
		FlushPendingCreateAuthoringAsset();
		if (open && !*open)
		{
			DrawRenamePopup();
			DrawDeleteConfirmation();
			DrawAtlasEditorPopup();
			return;
		}
		const bool visible = BeginEditorWindow("Project", open);
		m_Docked = ImGui::IsWindowDocked();
		m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
		if (!visible)
		{
			ImGui::End();
			DrawRenamePopup();
			DrawDeleteConfirmation();
			DrawAtlasEditorPopup();
			return;
		}

		auto drawLayoutOptions = [this]()
		{
			ImGui::TextDisabled("Layout");
			ImGui::Separator();
			if (ImGui::MenuItem("One Column", nullptr, m_LayoutMode == OneColumn))
			{
				m_LayoutMode = OneColumn;
				SaveLayoutSetting();
			}
			if (ImGui::MenuItem("Two Column", nullptr, m_LayoutMode == TwoColumn))
			{
				m_LayoutMode = TwoColumn;
				SaveLayoutSetting();
			}
		};

		const bool positionLayoutOptions = m_OpenLayoutOptions;
		if (m_OpenLayoutOptions)
		{
			ImGui::OpenPopup("ProjectOptions");
			m_OpenLayoutOptions = false;
		}
		if (positionLayoutOptions)
			ImGui::SetNextWindowPos(ImVec2(m_LayoutOptionsX, m_LayoutOptionsY), ImGuiCond_Always);
		if (ImGui::BeginPopup("ProjectOptions"))
		{
			drawLayoutOptions();
			ImGui::EndPopup();
		}

		const std::filesystem::path assetRoot = GetAssetRoot();
		if (m_Project && m_AssetMutationsEnabled && IsWithinLexicalRoot(assetRoot, m_CurrentDirectory)) {
			const auto position = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
			m_FileDropTargets.push_back({ { position.x, position.y, position.x + size.x, position.y + size.y }, m_CurrentDirectory });
		}
		const std::filesystem::path packagesRoot = GetPackagesRoot();
		std::error_code error;
		if (!m_Project)
		{
			ImGui::TextWrapped("Open a project with File > Open Project to browse and create assets.");
			ImGui::End();
			DrawRenamePopup();
			DrawDeleteConfirmation();
			DrawAtlasEditorPopup();
			return;
		}
		error.clear();
		const bool packagesAvailable = !m_BrowserCache.Read(packagesRoot).empty();
		const std::filesystem::path currentRoot = IsWithinLexicalRoot(packagesRoot, m_CurrentDirectory) ? packagesRoot : assetRoot;
		const bool browsingPackages = packagesAvailable &&
			LexicalPath(currentRoot) == LexicalPath(packagesRoot);
		const std::filesystem::path activeRoot = browsingPackages ? packagesRoot : assetRoot;
		const char* activeRootLabel = browsingPackages ? "Packages" : "Assets";

        const bool wideToolbar=ImGui::GetContentRegionAvail().x>620;
        ImGui::SetNextItemWidth(wideToolbar ? ImGui::GetContentRegionAvail().x-210 : -1);
        EditorSearchField("##AssetSearch", "Search project assets...", m_Search.data(), m_Search.size());
        const char* typeLabels[] = { "All assets", "Textures", "Scenes", "Prefabs", "Scripts", "Audio", "Fonts", "Animation clips", "Animator controllers", "Tile palettes" };
        const AssetType types[] = { AssetType::None, AssetType::Texture2D, AssetType::Scene, AssetType::Prefab, AssetType::CSharpScript, AssetType::Audio, AssetType::Font, AssetType::AnimationClip, AssetType::AnimatorController, AssetType::TilePalette };
        if(wideToolbar) ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        InspectorUI::Combo("##AssetType", &m_TypeFilter, typeLabels, static_cast<int>(std::size(typeLabels)));
        ImGui::Separator();
        if (m_Search[0] || m_TypeFilter)
        {
            std::string query(m_Search.data());
            for (char& c : query) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            auto& matches = m_SearchMatches;
            const auto cacheKey = query + "|" + std::to_string(m_TypeFilter);
            if (cacheKey != m_SearchCacheKey) {
            TC_PROFILE_SCOPE("Project search index");
            m_SearchCacheKey = cacheKey; matches.clear();
            for (const auto& [handle, metadata] : AssetManager::Get().GetRegistry().GetAssets())
            {
                const auto path=AssetManager::Get().GetRegistry().GetFileSystemPath(handle);
                if (metadata.IsMissing) continue;
                if (m_TypeFilter && metadata.Type != types[m_TypeFilter]) continue;
                std::string name = PathToUTF8(metadata.FilePath);
                for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (name.find(query) != std::string::npos) matches.push_back(path);
            }
            std::sort(matches.begin(), matches.end());
            }
            ImGui::TextDisabled("%zu results in Assets", matches.size());
            ImGui::BeginChild("SearchResults");
            ImGuiListClipper resultsClipper; resultsClipper.Begin(static_cast<int>(matches.size()));
            while (resultsClipper.Step()) for (int i = resultsClipper.DisplayStart; i < resultsClipper.DisplayEnd; ++i) DrawFileTreeNode(matches[i], assetRoot);
            if (matches.empty()) ImGui::TextWrapped("No matching assets. Try another name or asset type.");
            ImGui::EndChild();
        }
        else if (m_LayoutMode == OneColumn)
        {
            DrawDirectoryTree(assetRoot, assetRoot, "Assets", true, true);
			if (packagesAvailable)
				DrawDirectoryTree(packagesRoot, packagesRoot, "Packages", true, true);
			DrawEmptyContextMenu(activeRoot);
		}
		else
		{
			const float splitterWidth = 8.0f;
			ImGui::BeginChild("DirectoryTree", ImVec2(m_LeftPanelWidth, 0.0f), false);
			DrawDirectoryTree(assetRoot, assetRoot, "Assets", true, false);
			if (packagesAvailable)
				DrawDirectoryTree(packagesRoot, packagesRoot, "Packages", true, false);
			DrawEmptyContextMenu(activeRoot);
			ImGui::EndChild();
			ImGui::SameLine(0.0f, 0.0f);
			ImGui::InvisibleButton("ProjectSplitter", ImVec2(splitterWidth, std::max(1.0f, ImGui::GetContentRegionAvail().y)));
			if (ImGui::IsItemActive())
				m_LeftPanelWidth = std::clamp(m_LeftPanelWidth + ImGui::GetIO().MouseDelta.x,
					120.0f, std::max(120.0f, ImGui::GetWindowWidth() - 240.0f));
			if (ImGui::IsItemHovered() || ImGui::IsItemActive())
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
			ImGui::SameLine(0.0f, 0.0f);
			ImGui::BeginChild("AssetGrid", ImVec2(0.0f, 0.0f), false);
			DrawAssetGrid(activeRoot, activeRootLabel);
			ImGui::EndChild();
		}

		DrawNodeContextMenu();
		ImGui::End();
		DrawRenamePopup();
		DrawDeleteConfirmation();
		DrawAtlasEditorPopup();
	}

}
