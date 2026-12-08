#pragma once

// File-local helpers shared by EditorLayer and its extracted services.
// Extracted verbatim from EditorLayer.cpp; private to Editor/TomCatInut/src.

#include "EditorLayer.h"
#include "InspectorControls.h"
#include "EditorPlayToolbar.h"
#include "EditorDockSettings.h"
#include "SceneToolbarDrawing.h"
#include <ImGui/imgui.h>
#include <ImGui/imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef TC_PLATFORM_WINDOWS
	#include <Windows.h>
#endif

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Renderer/Font.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"
#include "TomCat/Scene/Serialization/PrefabLink.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/SpriteAsset.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/Editor/EditorShortcutRouter.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PlatformUtils.h"
#include "TomCat/Utils/PathUtils.h"
#include "TomCat/Editor/ProjectManager.h"
#include "TomCat/Scripting/ManagedRuntimeFactory.h"
#include "TomCat/Scripting/ScriptDiagnosticSink.h"
#include "TomCat/Scripting/ScriptEngine.h"
#include "TomCat/Runtime/RuntimeUI.h"

#include "Player/PlayerBuilder.h"
#include "ImGuizmo.h"

namespace TomCat {

	extern const std::filesystem::path g_AssetPath;

namespace EditorLayerDetail {

	namespace {
		constexpr float kDockedPanelMinimumWidthRatio = 0.08f;
		constexpr float kDockedPanelCompactMinimumWidth = 96.0f;
		constexpr float kDockedPanelExpandedMinimumWidth = 220.0f;
		constexpr std::array<const char*, 10> kMaximizableDockPanels = {
			"Scene###Scene", "Game", "Hierarchy", "Inspector", "Project", "Console",
			"Animation", "Animator", "Tile Palette", "Profiler"
		};

		struct GameViewResolutionPreset
		{
			const char* Label;
			uint32_t Width;
			uint32_t Height;
		};

		constexpr std::array<GameViewResolutionPreset, 5> kGameViewResolutions = { {
			{ "Free Aspect", 0, 0 },
			{ "HD (1280x720)", 1280, 720 },
			{ "Full HD (1920x1080)", 1920, 1080 },
			{ "QHD (2560x1440)", 2560, 1440 },
			{ "4K UHD (3840x2160)", 3840, 2160 }
		} };
		constexpr float kGameViewScaleMinimum = 0.8f;
		constexpr float kGameViewScaleMaximum = 8.8f;
		constexpr float kGameViewScaleWheelStep = 0.1f;

		bool DrawGameViewScaleSlider(float& value, float controlWidth)
		{
			// A menu bar advances items horizontally. The compound field owns its
			// internal row layout, then returns one item to that outer menu bar.
			auto* window = ImGui::GetCurrentWindow();
			const auto outerLayout = window->DC.LayoutType;
			window->DC.LayoutType = ImGuiLayoutType_Vertical;
			ImGui::BeginGroup();
			ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Scale");
			const float labelWidth=ImGui::GetItemRectSize().x;
			ImGui::SameLine(0,ImGui::GetStyle().ItemInnerSpacing.x);
			ImGui::SetNextItemWidth(std::max(1.0f,controlWidth-labelWidth-ImGui::GetStyle().ItemInnerSpacing.x));
			const bool changed=InspectorUI::SliderFloat("##GameViewScale",&value,
				kGameViewScaleMinimum,kGameViewScaleMaximum,"%.1fx");
			window->DC.LayoutType = outerLayout;
			ImGui::EndGroup();
			return changed;
		}

		ImTextureID ToImGuiTextureID(const Ref<Texture2D>& texture)
		{
			return texture
				? reinterpret_cast<ImTextureID>(static_cast<uintptr_t>(texture->GetUITextureID()))
				: nullptr;
		}

		void DrawEditorIcon(ImDrawList* drawList, const Ref<EditorIconSet>& icons,
			EditorIcon icon, const ImVec2& minimum, const ImVec2& maximum,
			ImU32 tint = IM_COL32_WHITE)
		{
			if (!drawList || !icons)
				return;
			const Ref<Texture2D>& texture = icons->Get(icon);
			if (!texture)
				return;
			drawList->AddImage(ToImGuiTextureID(texture), minimum, maximum,
				ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f), tint);
		}

		uint32_t ToFramebufferExtent(float value,
			float screenToFramebufferScale = 1.0f)
		{
			if (!std::isfinite(value) || value <= 0.0f
				|| !std::isfinite(screenToFramebufferScale)
				|| screenToFramebufferScale <= 0.0f)
				return 0;
			return static_cast<uint32_t>(std::round(std::clamp(
				value * screenToFramebufferScale, 1.0f,
				static_cast<float>(Framebuffer::MaxFramebufferSize))));
		}

		std::filesystem::path AbsoluteLexicalPath(const std::filesystem::path& path)
		{
			if (path.empty())
				return {};
			std::error_code error;
			const std::filesystem::path absolute = std::filesystem::absolute(path, error);
			return (error ? path : absolute).lexically_normal();
		}

		std::string SanitizePrefabFileStem(std::string value)
		{
			for (char& character : value)
			{
				const unsigned char byte = static_cast<unsigned char>(character);
				if (byte < 0x20 || character == '<' || character == '>'
					|| character == ':' || character == '"' || character == '/'
					|| character == '\\' || character == '|' || character == '?'
					|| character == '*')
					character = '_';
			}
			while (!value.empty() && (value.front() == ' ' || value.front() == '.'))
				value.erase(value.begin());
			while (!value.empty() && (value.back() == ' ' || value.back() == '.'))
				value.pop_back();
			if (value.empty())
				value = "Prefab";

			std::string deviceName = value.substr(0, value.find('.'));
			std::transform(deviceName.begin(), deviceName.end(), deviceName.begin(),
				[](unsigned char character)
				{
					return static_cast<char>(std::tolower(character));
				});
			bool reserved = deviceName == "con" || deviceName == "prn"
				|| deviceName == "aux" || deviceName == "nul";
			if (!reserved && deviceName.size() == 4
				&& (deviceName.rfind("com", 0) == 0
					|| deviceName.rfind("lpt", 0) == 0)
				&& deviceName[3] >= '1' && deviceName[3] <= '9')
				reserved = true;
			if (reserved)
				value.insert(value.begin(), '_');
			return value;
		}

		std::filesystem::path MakeUniquePrefabPath(
			const std::filesystem::path& directory, const std::string& entityName)
		{
			const std::string stem = SanitizePrefabFileStem(entityName);
			for (uint32_t index = 0; index < 10000; ++index)
			{
				std::string fileName = stem;
				if (index > 0)
					fileName += " (" + std::to_string(index) + ")";
				const std::filesystem::path candidate =
					directory / UTF8ToPath(fileName + ".tcprefab");
				std::error_code error;
				const bool assetExists = std::filesystem::exists(candidate, error);
				if (error)
					return {};
				const bool metadataExists = std::filesystem::exists(
					AssetRegistry::GetMetadataPath(candidate), error);
				if (error)
					return {};
				if (!assetExists && !metadataExists)
					return candidate;
			}
			return {};
		}

		bool TryGetRelativeWithin(const std::filesystem::path& root,
			const std::filesystem::path& candidate, std::filesystem::path& relative)
		{
			const std::filesystem::path normalizedRoot = AbsoluteLexicalPath(root);
			const std::filesystem::path normalizedCandidate = AbsoluteLexicalPath(candidate);
			if (normalizedRoot.empty() || normalizedCandidate.empty())
				return false;
			relative = normalizedCandidate.lexically_relative(normalizedRoot);
			if (relative.empty() || relative.is_absolute())
				return false;
			for (const auto& part : relative)
			{
				if (part == "..")
					return false;
			}
			if (relative == ".")
				relative.clear();
			return true;
		}

		std::string TrimASCIIWhitespace(std::string value)
		{
			auto isWhitespace = [](unsigned char character) { return std::isspace(character) != 0; };
			value.erase(value.begin(), std::find_if(value.begin(), value.end(),
				[&](unsigned char character) { return !isWhitespace(character); }));
			value.erase(std::find_if(value.rbegin(), value.rend(),
				[&](unsigned char character) { return !isWhitespace(character); }).base(), value.end());
			return value;
		}

		bool IsImGuiManagedIniSection(const std::string& header)
		{
			return header.rfind("[Window][", 0) == 0 ||
				header.rfind("[Table][", 0) == 0 ||
				header.rfind("[Docking][", 0) == 0;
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
					TC_Core_Error("Cannot resolve an Editor layout for a project with an empty path");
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

			TC_Core_Error("Failed to create editor settings directory '{0}': {1}",
				PathToUTF8(directory), error.message());
			return false;
		}

		bool LoadImGuiSettings(const std::filesystem::path& path)
		{
			std::ifstream input(path, std::ios::binary);
			if (!input)
				return false;
			std::ostringstream contents;
			contents << input.rdbuf();
			if (input.bad())
				return false;
			const std::string settings = SanitizeDockWindowReferences(contents.str());
			std::istringstream lines(settings);
			std::string line;
			bool hasManagedSection = false;
			while (std::getline(lines, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (IsImGuiManagedIniSection(line))
				{
					hasManagedSection = true;
					break;
				}
			}
			// A user file may initially contain only custom toolbar/browser sections.
			// Loading that through ImGui would clear the default Docking settings.
			if (!hasManagedSection)
				return false;
			ImGui::LoadIniSettingsFromMemory(settings.data(), settings.size());
			return true;
		}

		bool ReadCustomIniSections(const std::filesystem::path& path,
			std::vector<std::string>& sections)
		{
			sections.clear();
			std::error_code existsError;
			const bool exists = std::filesystem::exists(path, existsError);
			if (existsError)
			{
				TC_Core_Error("Could not inspect ImGui settings '{0}': {1}",
					PathToUTF8(path), existsError.message());
				return false;
			}

			std::ifstream input(path, std::ios::binary);
			if (exists && !input)
			{
				TC_Core_Error("Could not read ImGui settings '{0}'", PathToUTF8(path));
				return false;
			}
			if (!input)
				return true;
			std::ostringstream contents;
			contents << input.rdbuf();
			if (input.bad())
			{
				TC_Core_Error("Failed while reading ImGui settings '{0}'", PathToUTF8(path));
				return false;
			}
			const std::string ini = contents.str();

			std::string::size_type sectionStart = 0;
			while (sectionStart < ini.size())
			{
				if (ini[sectionStart] != '[' || (sectionStart > 0 && ini[sectionStart - 1] != '\n'))
				{
					sectionStart = ini.find("\n[", sectionStart);
					if (sectionStart == std::string::npos)
						break;
					++sectionStart;
				}
				const std::string::size_type headerEnd = ini.find('\n', sectionStart);
				const std::string header = ini.substr(sectionStart,
					headerEnd == std::string::npos ? std::string::npos : headerEnd - sectionStart);
				const std::string::size_type nextMarker = headerEnd == std::string::npos
					? std::string::npos : ini.find("\n[", headerEnd);
				const std::string::size_type sectionEnd = nextMarker == std::string::npos
					? ini.size() : nextMarker + 1;
				if (!IsImGuiManagedIniSection(header))
					sections.push_back(ini.substr(sectionStart, sectionEnd - sectionStart));
				if (nextMarker == std::string::npos)
					break;
				sectionStart = nextMarker + 1;
			}
			return true;
		}

		bool SaveImGuiSettingsPreservingCustomSections(const std::filesystem::path& path)
		{
			if (!EnsureSettingsDirectory(path))
				return false;

			std::vector<std::string> customSections;
			if (!ReadCustomIniSections(path, customSections))
				return false;
			size_t size = 0;
			const char* settings = ImGui::SaveIniSettingsToMemory(&size);
			if (!settings)
				return false;

			std::string ini(settings, size);
			for (const std::string& section : customSections)
			{
				if (!ini.empty() && ini.back() != '\n')
					ini.push_back('\n');
				ini += section;
			}
			std::string writeError;
			if (FileSystem::WriteFileAtomically(path, ini, writeError))
				return true;
			TC_Core_Error("Failed to save ImGui settings '{0}': {1}", PathToUTF8(path), writeError);
			return false;
		}


	}

}
}
