#pragma once

// Internal helpers shared by the SceneHierarchyPanel family of panels.
// Extracted verbatim from SceneHierarchyPanel.cpp when the panel was split
// into SceneHierarchyTreePanel / SceneInspectorPanel /
// SceneAuthoringEditorsPanel. Private to Editor/TomCatInut/src/panels.

#include "SceneHierarchyPanel.h"
#include "../InspectorControls.h"

#include <ImGui/imgui.h>
#include <yaml-cpp/yaml.h>
#include <set>
#include <ImGui/imgui_internal.h>

#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cmath>
#include <cstddef>
#include <functional>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "TomCat/Scene/Components.h"
#include "TomCat/Core/InputActionAsset.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Scene/SpriteAnimatorAuthoring.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/Advanced2DAuthoringAssets.h"
#include "TomCat/Asset/SpriteAsset.h"
#include "TomCat/Core/KeyCodes.h"
#include "TomCat/Math/Math.h"
#include "TomCat/Project/Project.h"
#include "TomCat/Renderer/Font.h"
#include "TomCat/Utils/PathUtils.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Scene/Serialization/PrefabLink.h"
#include "../EditorDragDrop.h"
#include "../EditorPropertyTransaction.h"
#include "../EditorVisuals.h"

#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Core/InputActionAsset.h"
#include "TomCat/Asset/Asset.h"
#include "../EditorIcons.h"
#include "Scripting/ScriptEditorMetadata.h"

namespace TomCat {
namespace HierarchyDetail {


	enum class HierarchyDropZone
	{
		Before,
		Child,
		After
	};

	inline Entity GetDraggedSceneEntity(const ImGuiPayload* payload, const Ref<Scene>& scene)
	{
		if (!payload || !scene || payload->DataSize != sizeof(uint64_t))
			return {};

		const uint64_t rawUUID = *static_cast<const uint64_t*>(payload->Data);
		if (rawUUID == 0)
			return {};
		return scene->FindEntityByUUID(UUID(rawUUID));
	}

	inline HierarchyDropZone GetHierarchyDropZone(const ImVec2& itemMin, const ImVec2& itemMax)
	{
		const float height = std::max(1.0f, itemMax.y - itemMin.y);
		const float relativeY = ImGui::GetMousePos().y - itemMin.y;
		if (relativeY < height / 3.0f)
			return HierarchyDropZone::Before;
		if (relativeY > height * 2.0f / 3.0f)
			return HierarchyDropZone::After;
		return HierarchyDropZone::Child;
	}

	inline void DrawHierarchyDropPreview(const ImVec2& itemMin, const ImVec2& itemMax,
		HierarchyDropZone zone)
	{
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImU32 color = ImGui::GetColorU32(ImGuiCol_DragDropTarget);
		if (zone == HierarchyDropZone::Child)
			drawList->AddRect(itemMin, itemMax, color, 2.0f, 0, 2.0f);
		else
		{
			const float y = zone == HierarchyDropZone::Before ? itemMin.y : itemMax.y;
			drawList->AddLine(ImVec2(itemMin.x, y), ImVec2(itemMax.x, y), color, 2.0f);
		}
	}


	// 前向声明DrawProperty函数
	inline void DrawProperty(const std::string& label, float columnWidth = 100.0f);
	inline bool DrawColorField(const char* label, float* color,
		ImGuiColorEditFlags extraFlags = ImGuiColorEditFlags_None)
	{
		return InspectorUI::Color(label, color, extraFlags);
	}

	inline constexpr size_t MaximumInspectorTextBytes = 65536;

	inline bool DrawBoundedMultilineText(const char* label, std::string& value,
		const ImVec2& size)
	{
		std::vector<char> buffer(MaximumInspectorTextBytes + 1, '\0');
		const size_t count = std::min(value.size(), MaximumInspectorTextBytes);
		std::copy_n(value.data(), count, buffer.data());
        InspectorUI::Field row(label);
		if (!ImGui::InputTextMultiline(row.id, buffer.data(), buffer.size(), size))
			return false;

		std::string edited(buffer.data());
		bool validUTF8 = false;
		(void)FontAtlasBuilder::DecodeUTF8(edited, &validUTF8);
		if (!validUTF8)
			return false;
		value = std::move(edited);
		return true;
	}
	inline ImTextureID ToImGuiTextureID(const Ref<Texture2D>& texture)
	{
		return texture
			? reinterpret_cast<ImTextureID>(static_cast<uintptr_t>(texture->GetUITextureID()))
			: nullptr;
	}

	inline void DrawIcon(const Ref<EditorIconSet>& icons, EditorIcon icon,
		const ImVec2& minimum, const ImVec2& maximum, ImU32 tint = IM_COL32_WHITE)
	{
        DrawEditorGlyph(ImGui::GetWindowDrawList(),icons,icon,minimum,maximum,tint);
	}

	inline std::string LowerASCII(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character)
		{
			return static_cast<char>(std::tolower(character));
		});
		return value;
	}

	inline const char* GetAddComponentCategory(const ComponentDescriptor& descriptor)
	{
		switch (static_cast<uint64_t>(descriptor.TypeId))
		{
		case ComponentIds::MeshRenderer:
		case ComponentIds::SkinnedMesh:
		case ComponentIds::Light3D:
		case ComponentIds::Environment3D:
		case ComponentIds::ParticleSystem:
		case ComponentIds::ParticleSystem3D:
		case ComponentIds::TrailRenderer3D:
		case ComponentIds::Camera:
		case ComponentIds::SpriteRenderer:
		case ComponentIds::LineRenderer:
		case ComponentIds::ParticleSystem2D:
		case ComponentIds::Light2D:
		case ComponentIds::TextRenderer:
		case ComponentIds::ReflectionProbe:
		case ComponentIds::Decal:
		case ComponentIds::WaterSurface:
		case ComponentIds::VolumetricFog:
		case ComponentIds::PortalRoom:
		case ComponentIds::Portal:
			return "Rendering";
		case ComponentIds::Animator:
		case ComponentIds::SpriteAnimator:
		case ComponentIds::Animator3D:
		case ComponentIds::BoneAttachment:
			return "Animation";
		case ComponentIds::Grid2D:
		case ComponentIds::Tilemap2D:
		case ComponentIds::TilemapRenderer2D:
			return "Tilemap";
		case ComponentIds::Rigidbody2D:
		case ComponentIds::BoxCollider2D:
		case ComponentIds::CircleCollider2D:
		case ComponentIds::DistanceJoint2D:
		case ComponentIds::RevoluteJoint2D:
		case ComponentIds::WeldJoint2D:
			return "Physics 2D";
		case ComponentIds::Rigidbody3D:
		case ComponentIds::BoxCollider3D:
		case ComponentIds::SphereCollider3D:
		case ComponentIds::CapsuleCollider3D:
		case ComponentIds::MeshCollider3D:
		case ComponentIds::CharacterController3D:
		case ComponentIds::FixedJoint3D:
		case ComponentIds::HingeJoint3D:
		case ComponentIds::DistanceJoint3D:
		case ComponentIds::BallSocketJoint3D:
		case ComponentIds::Ragdoll:
		case ComponentIds::Vehicle:
		case ComponentIds::Cloth:
		case ComponentIds::SoftBody:
			return "Physics 3D";
		case ComponentIds::AudioSource:
		case ComponentIds::AudioListener:
			return "Audio";
		case ComponentIds::Canvas:
		case ComponentIds::RectTransform:
		case ComponentIds::UIImage:
		case ComponentIds::UIText:
		case ComponentIds::UIButton:
		case ComponentIds::UIEventSystem:
		case ComponentIds::UILayoutGroup:
		case ComponentIds::UISlider:
		case ComponentIds::UIScrollView:
		case ComponentIds::UIInputField:
		case ComponentIds::UITheme:
		case ComponentIds::UILocalization:
		case ComponentIds::UILocalizedText:
		case ComponentIds::CanvasGroup:
			return "UI";
		case ComponentIds::CSharpScripts:
			return "Scripting";
		default:
			return "Gameplay";
		}
	}

	inline bool IsLegacyAnimationOrParticleComponent(uint64_t typeId)
	{
		return typeId == ComponentIds::SpriteAnimator
			|| typeId == ComponentIds::Animator3D
			|| typeId == ComponentIds::ParticleSystem2D
			|| typeId == ComponentIds::ParticleSystem3D;
	}

	inline bool MatchesAddComponentSearch(const ComponentDescriptor& descriptor,
		std::string_view lowercaseQuery)
	{
		if (lowercaseQuery.empty())
			return true;
		std::string searchable = descriptor.DisplayName + " "
			+ descriptor.StableName + " " + GetAddComponentCategory(descriptor);
		searchable = LowerASCII(std::move(searchable));
		return searchable.find(lowercaseQuery) != std::string::npos;
	}

	template<typename T>
	inline T ScriptRangeEndpoint(double value)
	{
		if (!std::isfinite(value))
			return T{};
		if (value <= static_cast<double>(std::numeric_limits<T>::lowest()))
			return std::numeric_limits<T>::lowest();
		if (value >= static_cast<double>(std::numeric_limits<T>::max()))
			return std::numeric_limits<T>::max();
		return static_cast<T>(value);
	}

	inline void DrawScriptFieldTooltip(const EditorScriptFieldMetadata* metadata)
	{
		if (metadata && !metadata->Tooltip.empty() &&
			ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
			ImGui::SetTooltip("%s", metadata->Tooltip.c_str());
	}

	inline std::string ScriptDisplayName(std::string_view name)
	{
		if (name.starts_with("m_")) name.remove_prefix(2);
		while (!name.empty() && name.front() == '_') name.remove_prefix(1);
		std::string result;
		for (size_t i=0; i<name.size(); ++i)
		{
			const auto c = static_cast<unsigned char>(name[i]);
			if (c == '_') { if (!result.empty() && result.back() != ' ') result += ' '; continue; }
			if (i > 0 && std::isupper(c) && !result.empty() && result.back() != ' '
				&& (std::islower(static_cast<unsigned char>(name[i-1]))
					|| (i+1<name.size() && std::islower(static_cast<unsigned char>(name[i+1]))))) result += ' ';
			result += result.empty() ? static_cast<char>(std::toupper(c)) : static_cast<char>(c);
		}
		return result;
	}

	// Persistent SerializableEvent listeners: target entity + public
	// parameterless void method, the same surface UIButton.OnClick offers.
	// The listener list lives on the owning CSharpScriptEntry keyed by FieldID.
	inline bool DrawScriptEventListeners(ScriptField& field,
		CSharpScriptEntry* ownerEntry, const HierarchyPanelShared* shared)
	{
		if (!ownerEntry)
		{
			ImGui::TextDisabled("Listeners are edited on the live script field");
			return false;
		}
		bool changed = false;
		std::optional<size_t> removeIndex;
		auto findSlot = [&ownerEntry, &field]() -> ScriptEvent*
		{
			const auto slot = std::find_if(ownerEntry->Events.begin(),
				ownerEntry->Events.end(), [&field](const ScriptEvent& candidate)
				{ return candidate.FieldID == field.FieldID; });
			return slot == ownerEntry->Events.end() ? nullptr : &*slot;
		};
		ScriptEvent* slot = findSlot();
		const size_t listenerCount = slot ? slot->Listeners.size() : 0;
		for (size_t index = 0; index < listenerCount; ++index)
		{
			ImGui::PushID(static_cast<int>(index));
			ScriptEventListener& listener = slot->Listeners[index];
			Entity target = shared && shared->Context
				? shared->Context->FindEntityByUUID(listener.TargetEntity) : Entity{};
			std::string targetLabel = target
				? target.GetName()
				: (static_cast<uint64_t>(listener.TargetEntity) == 0
					? "No Target" : "Missing");
			if (InspectorUI::BeginCombo("##EventTarget", targetLabel.c_str()))
			{
				if (ImGui::Selectable("No Target",
					static_cast<uint64_t>(listener.TargetEntity) == 0))
				{
					listener.TargetEntity = UUID(0);
					listener.TargetAttachmentID = UUID(0);
					listener.ScriptAsset = AssetHandle(0);
					listener.MethodName.clear();
					changed = true;
				}
				if (shared && shared->Context)
				{
					for (UUID id : shared->Context->GetEntityOrder())
					{
						Entity candidate = shared->Context->FindEntityByUUID(id);
						if (!candidate)
							continue;
						const bool selected = candidate.GetUUID() == listener.TargetEntity;
						if (ImGui::Selectable((candidate.GetName() + "##"
							+ std::to_string(static_cast<uint64_t>(id))).c_str(), selected))
						{
							listener.TargetEntity = candidate.GetUUID();
							listener.TargetAttachmentID = UUID(0);
							listener.ScriptAsset = AssetHandle(0);
							listener.MethodName.clear();
							changed = true;
						}
					}
				}
				ImGui::EndCombo();
			}
			ImGui::SameLine();
			if (InspectorUI::Checkbox("##EventListenerEnabled", &listener.Enabled))
				changed = true;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Enabled");
			ImGui::SameLine();
			std::string selectedMethod = "No Function";
			if (!listener.MethodName.empty())
			{
				selectedMethod = "Missing: " + listener.MethodName;
				if (target && target.HasComponent<CSharpScripts>())
				{
					for (const CSharpScriptEntry& script :
						target.GetComponent<CSharpScripts>().Scripts)
					{
						if (script.AttachmentID != listener.TargetAttachmentID)
							continue;
						std::string className = script.LastKnownClassName;
						if (shared && shared->ScriptMetadata)
						{
							const auto metadata = shared->ScriptMetadata(script.ScriptAsset);
							if (metadata && !metadata->TypeName.empty())
								className = metadata->TypeName;
						}
						selectedMethod = (className.empty() ? "Script" : className)
							+ "/" + listener.MethodName;
						break;
					}
				}
			}
			ImGui::BeginDisabled(!target);
			if (InspectorUI::BeginCombo("##EventMethod", selectedMethod.c_str()))
			{
				if (target && target.HasComponent<CSharpScripts>())
				{
					for (const CSharpScriptEntry& script :
						target.GetComponent<CSharpScripts>().Scripts)
					{
						const auto metadata = shared && shared->ScriptMetadata
							? shared->ScriptMetadata(script.ScriptAsset)
							: std::optional<EditorScriptMetadata>{};
						if (!metadata || metadata->EventMethods.empty())
							continue;
						const std::string className = metadata->TypeName.empty()
							? script.LastKnownClassName : metadata->TypeName;
						for (const std::string& method : metadata->EventMethods)
						{
							const std::string label = (className.empty()
								? "Script" : className) + "/" + method;
							const bool selected = listener.TargetAttachmentID
								== script.AttachmentID && listener.MethodName == method;
							if (ImGui::Selectable(label.c_str(), selected))
							{
								listener.TargetAttachmentID = script.AttachmentID;
								listener.ScriptAsset = script.ScriptAsset;
								listener.MethodName = method;
								changed = true;
							}
						}
					}
				}
				ImGui::EndCombo();
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			if (ImGui::SmallButton("-"))
				removeIndex = index;
			ImGui::PopID();
		}
		if (removeIndex)
		{
			slot = findSlot();
			if (slot)
			{
				slot->Listeners.erase(slot->Listeners.begin()
					+ static_cast<std::ptrdiff_t>(*removeIndex));
				if (slot->Listeners.empty())
				{
					const auto slotIterator = std::find_if(ownerEntry->Events.begin(),
						ownerEntry->Events.end(), [&field](const ScriptEvent& candidate)
						{ return candidate.FieldID == field.FieldID; });
					ownerEntry->Events.erase(slotIterator);
				}
				changed = true;
			}
		}
		slot = findSlot();
		const auto action = InspectorUI::ListFooter("ScriptEventFooter", true, slot && !slot->Listeners.empty(),
			"Add persistent listener: choose a target and a public parameterless void method", "Remove last listener");
		if (action == InspectorUI::ListAction::Remove)
		{
			slot->Listeners.pop_back();
			if (slot->Listeners.empty())
				ownerEntry->Events.erase(std::find_if(ownerEntry->Events.begin(), ownerEntry->Events.end(),
					[&field](const ScriptEvent& candidate) { return candidate.FieldID == field.FieldID; }));
			changed = true;
		}
		if (action == InspectorUI::ListAction::Add)
		{
			slot = findSlot();
			if (!slot)
			{
				ScriptEvent created;
				created.FieldID = field.FieldID;
				created.Name = field.Name;
				ownerEntry->Events.push_back(std::move(created));
			}
			slot = findSlot();
			if (slot)
			{
				slot->Listeners.emplace_back();
				changed = true;
			}
		}
		return changed;
	}

	inline bool DrawScriptFieldValue(ScriptField& field,
		const EditorScriptFieldMetadata* metadata, bool orphan, const HierarchyPanelShared* shared = nullptr,
		CSharpScriptEntry* ownerEntry = nullptr)
	{
		ImGui::PushID(field.FieldID.empty() ? field.Name.c_str() : field.FieldID.c_str());
		std::string label = field.Name.empty() ? "Unnamed Field" : field.Name;
		if (metadata && !metadata->Name.empty())
			label = metadata->Name;
		label = ScriptDisplayName(label);
		if (orphan)
			label += " (Orphan)";

        const bool numeric = IsScriptFieldValueCompatible(field.Type,field.Value) &&
            ((field.Type == ScriptFieldType::Int32 && !(metadata && metadata->TypeName == "TomCat.LayerMask")) ||
             field.Type == ScriptFieldType::Int64 || field.Type == ScriptFieldType::Float ||
             field.Type == ScriptFieldType::Double || field.Type == ScriptFieldType::Vector2 ||
             field.Type == ScriptFieldType::Vector3 || field.Type == ScriptFieldType::Vector4);
		const bool table = !numeric && ImGui::BeginTable("FieldRow", 2, ImGuiTableFlags_SizingStretchProp);
		if (table) {
			ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthStretch, 0.42f);
			ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.58f);
			ImGui::TableNextRow(); ImGui::TableNextColumn();
		}
		if (!numeric) {
			ImGui::AlignTextToFramePadding();
			if (orphan) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.68f, 0.25f, 1.0f));
			ImGui::TextUnformatted(label.c_str());
			if (orphan) ImGui::PopStyleColor();
			DrawScriptFieldTooltip(metadata);
			if (table) ImGui::TableNextColumn();
			ImGui::SetNextItemWidth(-1.0f);
		}

		if (!IsScriptFieldValueCompatible(field.Type, field.Value))
		{
			ImGui::TextDisabled("Stored value is incompatible with %s",
				ScriptFieldTypeToString(field.Type));
			bool changed = false;
			if (ImGui::SmallButton("Reset value"))
			{
				field.Value = DefaultScriptFieldValue(field.Type);
				changed = true;
			}
			if (table) ImGui::EndTable();
			ImGui::PopID();
			return changed;
		}

		const bool hasRange = metadata && metadata->RangeMinimum && metadata->RangeMaximum &&
			*metadata->RangeMinimum <= *metadata->RangeMaximum;
		bool changed = false;
		switch (field.Type)
		{
			case ScriptFieldType::Bool:
				changed = InspectorUI::Checkbox("##Value", &std::get<bool>(field.Value));
				break;
			case ScriptFieldType::Int32:
			{
				auto& value = std::get<int32_t>(field.Value);
				if (metadata && metadata->TypeName == "TomCat.LayerMask")
				{
					const ProjectSettings* settings = shared && shared->Project ? &shared->Project->GetSettings() : nullptr;
					const uint32_t mask = static_cast<uint32_t>(value) & 0xFFFFu;
					std::string preview;
					if (mask == 0) preview = "Nothing";
					else if (mask == 0xFFFFu) preview = "Everything";
					else
					{
						int count = 0;
						for (int layer = 0; layer < 16; ++layer)
						{
							if ((mask & (1u << layer)) == 0) continue;
							if (count == 0)
							{
								const std::string& name = (settings && layer < static_cast<int>(Physics2DLayerCount))
									? settings->TagsAndLayers.LayerNames[layer] : std::string{};
								preview = name.empty() ? ("Layer " + std::to_string(layer)) : name;
							}
							++count;
						}
						if (count > 1) preview = "Mixed (" + std::to_string(count) + " layers)";
					}
					if (InspectorUI::BeginCombo("##LayerMask", preview.c_str()))
					{
						if (ImGui::Selectable("Nothing", mask == 0)) { value = 0; changed = true; }
						if (ImGui::Selectable("Everything", mask == 0xFFFFu)) { value = 0xFFFF; changed = true; }
						ImGui::Separator();
						for (int layer = 0; layer < 16; ++layer)
						{
							const std::string& rawName = (settings && layer < static_cast<int>(Physics2DLayerCount))
								? settings->TagsAndLayers.LayerNames[layer] : std::string{};
							const std::string itemLabel = std::to_string(layer) + ": "
								+ (rawName.empty() ? ("Layer " + std::to_string(layer)) : rawName);
							std::string safeLabel = itemLabel;
							for (size_t pos = safeLabel.find("##"); pos != std::string::npos; pos = safeLabel.find("##", pos + 3))
								safeLabel.replace(pos, 2, "# #");
							safeLabel += "##Bit";
							bool bitSet = (mask & (1u << layer)) != 0;
							ImGui::PushID(layer);
							if (InspectorUI::Checkbox(safeLabel.c_str(), &bitSet))
							{
								uint32_t next = mask;
								if (bitSet) next |= (1u << layer);
								else next &= ~(1u << layer);
								value = static_cast<int32_t>(next);
								changed = true;
							}
							ImGui::PopID();
						}
						ImGui::EndCombo();
					}
				}
				else if (hasRange)
				{
					const int32_t minimum = ScriptRangeEndpoint<int32_t>(*metadata->RangeMinimum);
					const int32_t maximum = ScriptRangeEndpoint<int32_t>(*metadata->RangeMaximum);
					changed = InspectorUI::SliderScalar(label.c_str(), ImGuiDataType_S32, &value,
						&minimum, &maximum);
				}
				else
					changed = InspectorUI::InputScalar(label.c_str(), ImGuiDataType_S32, &value);
				break;
			}
			case ScriptFieldType::Int64:
			case ScriptFieldType::Enum:
			{
				auto& value = std::get<int64_t>(field.Value);
				if (hasRange)
				{
					const int64_t minimum = ScriptRangeEndpoint<int64_t>(*metadata->RangeMinimum);
					const int64_t maximum = ScriptRangeEndpoint<int64_t>(*metadata->RangeMaximum);
					changed = InspectorUI::SliderScalar(label.c_str(), ImGuiDataType_S64, &value,
						&minimum, &maximum);
				}
				else
					changed = InspectorUI::InputScalar(label.c_str(), ImGuiDataType_S64, &value);
				break;
			}
			case ScriptFieldType::Float:
			{
				auto& value = std::get<float>(field.Value);
				if (hasRange)
				{
					const float minimum = static_cast<float>(*metadata->RangeMinimum);
					const float maximum = static_cast<float>(*metadata->RangeMaximum);
					changed = InspectorUI::SliderFloat(label.c_str(), &value, minimum, maximum);
				}
				else
					changed = InspectorUI::DragFloat(label.c_str(), &value, 0.01f);
				break;
			}
			case ScriptFieldType::Double:
			{
				auto& value = std::get<double>(field.Value);
				if (hasRange)
				{
					const double minimum = *metadata->RangeMinimum;
					const double maximum = *metadata->RangeMaximum;
					changed = InspectorUI::SliderScalar(label.c_str(), ImGuiDataType_Double, &value,
						&minimum, &maximum, "%.6f");
				}
				else
					changed = InspectorUI::DragScalar(label.c_str(), ImGuiDataType_Double, &value,
						0.01f, nullptr, nullptr, "%.6f");
				break;
			}
			case ScriptFieldType::String:
			{
				auto& value = std::get<std::string>(field.Value);
				const bool isJson = metadata && metadata->TypeName.rfind("json:", 0) == 0;
				if (isJson)
				{
					auto isStrictJson = [](std::string_view s) -> bool
					{
						size_t i = 0;
						auto skipWs = [&]() {
							while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
						};
						auto parseString = [&]() -> bool {
							if (i >= s.size() || s[i] != '"') return false;
							++i;
							while (i < s.size()) {
								unsigned char c = static_cast<unsigned char>(s[i++]);
								if (c == '"') return true;
								if (c < 0x20) return false;
								if (c == '\\') {
									if (i >= s.size()) return false;
									char e = s[i++];
									if (e == '"' || e == '\\' || e == '/' || e == 'b' || e == 'f' || e == 'n' || e == 'r' || e == 't') continue;
									if (e == 'u') {
										if (i + 4 > s.size()) return false;
										for (int k = 0; k < 4; ++k) {
											char h = s[i++];
											if (!((h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') || (h >= 'A' && h <= 'F'))) return false;
										}
										continue;
									}
									return false;
								}
							}
							return false;
						};
						auto parseValue = [&](auto&& self, int depth) -> bool {
							if (depth > 64) return false;
							skipWs();
							if (i >= s.size()) return false;
							char c = s[i];
							if (c == '"') return parseString();
							if (c == '{') {
								++i; skipWs();
								if (i < s.size() && s[i] == '}') { ++i; return true; }
								while (true) {
									skipWs();
									if (!parseString()) return false;
									skipWs();
									if (i >= s.size() || s[i] != ':') return false;
									++i;
									if (!self(self, depth + 1)) return false;
									skipWs();
									if (i < s.size() && s[i] == ',') { ++i; continue; }
									if (i < s.size() && s[i] == '}') { ++i; return true; }
									return false;
								}
							}
							if (c == '[') {
								++i; skipWs();
								if (i < s.size() && s[i] == ']') { ++i; return true; }
								while (true) {
									if (!self(self, depth + 1)) return false;
									skipWs();
									if (i < s.size() && s[i] == ',') { ++i; continue; }
									if (i < s.size() && s[i] == ']') { ++i; return true; }
									return false;
								}
							}
							if (s.compare(i, 4, "true") == 0) { i += 4; return true; }
							if (s.compare(i, 5, "false") == 0) { i += 5; return true; }
							if (s.compare(i, 4, "null") == 0) { i += 4; return true; }
							if (c == '-' || (c >= '0' && c <= '9')) {
								if (s[i] == '-') ++i;
								if (i >= s.size()) return false;
								if (s[i] == '0') ++i;
								else if (s[i] >= '1' && s[i] <= '9') { while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i; }
								else return false;
								if (i < s.size() && s[i] == '.') {
									++i;
									if (i >= s.size() || s[i] < '0' || s[i] > '9') return false;
									while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
								}
								if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
									++i;
									if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
									if (i >= s.size() || s[i] < '0' || s[i] > '9') return false;
									while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
								}
								return true;
							}
							return false;
						};
						if (!parseValue(parseValue, 0)) return false;
						skipWs();
						return i == s.size();
					};
					if (value.size() > MaximumInspectorTextBytes)
					{
						ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f),
							"JSON exceeds inline editor limit (%zu bytes)", value.size());
					}
					else
					{
						const size_t cap = std::min<size_t>(MaximumInspectorTextBytes,
							std::max<size_t>(1024, value.size() + 256));
						std::vector<char> buffer(cap + 1, '\0');
						std::copy_n(value.data(), value.size(), buffer.data());
						if (ImGui::InputTextMultiline("##JsonValue", buffer.data(), buffer.size(),
							ImVec2(-1.0f, ImGui::GetTextLineHeight() * 3.2f)))
						{
							std::string edited(buffer.data());
							bool validUTF8 = false;
							(void)FontAtlasBuilder::DecodeUTF8(edited, &validUTF8);
							if (validUTF8)
							{
								value = std::move(edited);
								changed = true;
							}
						}
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("Structured JSON field (%s)", metadata->TypeName.c_str() + 5);
						if (!value.empty() && !isStrictJson(value))
							ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "Invalid JSON syntax");
					}
				}
				else
				{
					std::vector<char> buffer(std::max<size_t>(1024, value.size() + 256), '\0');
					std::copy(value.begin(), value.end(), buffer.begin());
					if (InspectorUI::InputText("##Value", buffer.data(), buffer.size()))
					{
						value = buffer.data();
						changed = true;
					}
				}
				break;
			}
			case ScriptFieldType::Vector2:
			{
				auto& value = std::get<glm::vec2>(field.Value);
				changed = hasRange
					? InspectorUI::SliderFloat2(label.c_str(), glm::value_ptr(value),
						static_cast<float>(*metadata->RangeMinimum),
						static_cast<float>(*metadata->RangeMaximum))
					: InspectorUI::DragFloat2(label.c_str(), glm::value_ptr(value), 0.01f);
				break;
			}
			case ScriptFieldType::Vector3:
			{
				auto& value = std::get<glm::vec3>(field.Value);
				changed = hasRange
					? InspectorUI::SliderFloat3(label.c_str(), glm::value_ptr(value),
						static_cast<float>(*metadata->RangeMinimum),
						static_cast<float>(*metadata->RangeMaximum))
					: InspectorUI::DragFloat3(label.c_str(), glm::value_ptr(value), 0.01f);
				break;
			}
			case ScriptFieldType::Vector4:
			{
				auto& value = std::get<glm::vec4>(field.Value);
				if (metadata && metadata->TypeName == "TomCat.Quaternion")
				{
					glm::quat q(value.w, value.x, value.y, value.z);
					const float lenSq = glm::dot(q, q);
					if (!std::isfinite(lenSq) || lenSq < 1e-8f) q = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
					else q = glm::normalize(q);
					static std::unordered_map<ImGuiID, glm::vec3> s_QuatEulerCache;
					if (s_QuatEulerCache.size() > 256)
						s_QuatEulerCache.clear();
					const ImGuiID widgetId = ImGui::GetID("##QuatEuler");
					glm::vec3 eulerDeg = glm::degrees(glm::eulerAngles(q));
					if (auto it = s_QuatEulerCache.find(widgetId); it != s_QuatEulerCache.end())
					{
						const glm::quat cachedQ = glm::normalize(glm::quat(glm::radians(it->second)));
						if (std::abs(glm::dot(cachedQ, q)) > 0.999999f)
							eulerDeg = it->second;
						else
							s_QuatEulerCache.erase(it);
					}
					if (InspectorUI::DragFloat3(label.c_str(), glm::value_ptr(eulerDeg), 0.5f, -360.0f, 360.0f, "%.1f"))
					{
						if (std::isfinite(eulerDeg.x) && std::isfinite(eulerDeg.y) && std::isfinite(eulerDeg.z))
						{
							s_QuatEulerCache[widgetId] = eulerDeg;
							const glm::quat updated = glm::normalize(glm::quat(glm::radians(eulerDeg)));
							value = glm::vec4(updated.x, updated.y, updated.z, updated.w);
							changed = true;
						}
					}
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Quaternion (edited as Euler degrees): (%.3f, %.3f, %.3f, %.3f)",
							value.x, value.y, value.z, value.w);
				}
				else
				{
					changed = hasRange
						? InspectorUI::SliderFloat4(label.c_str(), glm::value_ptr(value),
							static_cast<float>(*metadata->RangeMinimum),
							static_cast<float>(*metadata->RangeMaximum))
						: InspectorUI::DragFloat4(label.c_str(), glm::value_ptr(value), 0.01f);
				}
				break;
			}
			case ScriptFieldType::Color:
				changed = DrawColorField("##Value",
					glm::value_ptr(std::get<glm::vec4>(field.Value)));
				break;
			case ScriptFieldType::Event:
				changed = DrawScriptEventListeners(field, ownerEntry, shared);
				break;
			case ScriptFieldType::Entity:
			case ScriptFieldType::AssetRef:
			{
				auto& value = std::get<uint64_t>(field.Value);
				const bool assetField = field.Type == ScriptFieldType::AssetRef;
				const bool montage=assetField && (field.TypeName=="TomCat.AssetRef<TomCat.AnimationMontageAsset>" ||
					(metadata && metadata->TypeName=="TomCat.AssetRef<TomCat.AnimationMontageAsset>"));
				auto& registry = AssetManager::Get().GetRegistry();
				const auto* asset = assetField ? registry.GetMetadata(AssetHandle(value)) : nullptr;
				Entity target = !assetField && shared && shared->Context ? shared->Context->FindEntityByUUID(UUID(value)) : Entity{};
				std::string reference = value == 0 ? "None" : asset ? PathToUTF8(asset->FilePath.stem()) : target ? target.GetName() : "Missing";
				EditorIcon icon = !assetField ? EditorIcon::Entity : asset && asset->Type==AssetType::Audio ? EditorIcon::Audio : EditorIcon::GenericFile;
				const float picker = ImGui::GetFrameHeight();
				const float available = ImGui::GetContentRegionAvail().x;
				const ImVec2 start = ImGui::GetCursorScreenPos();
				ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0,0.5f));
				if (ImGui::Button(("    " + reference + "##Reference").c_str(), ImVec2(std::max(1.0f,available-picker-ImGui::GetStyle().ItemInnerSpacing.x),0))
					&& assetField && shared && shared->AssetReveal && asset) shared->AssetReveal(AssetHandle(value));
				ImGui::PopStyleVar();
				if (shared) DrawIcon(shared->Icons, icon, ImVec2(start.x+3,start.y+3), ImVec2(start.x+picker-3,start.y+picker-3));
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nHandle: %llu\nDrag a reference or use the picker.", asset ? PathToUTF8(asset->FilePath).c_str() : reference.c_str(), static_cast<unsigned long long>(value));

				if (ImGui::BeginDragDropTarget())
				{
					const char* payloadID = field.Type == ScriptFieldType::Entity
						? SceneEntityDragDropPayloadID : AssetDragDropPayloadID;
					const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(payloadID);
					if (!payload && !assetField)
						payload = ImGui::AcceptDragDropPayload(ScriptOwnerDragDropPayloadID);
					if (payload)
					{
						if (payload->DataSize == sizeof(uint64_t))
						{
							auto candidate=*static_cast<const uint64_t*>(payload->Data);
							auto item=montage ? registry.GetMetadata(AssetHandle(candidate)) : nullptr;
							if (!montage || (item && !item->IsMissing && item->Type==AssetType::AnimationMontage))
							{ value=candidate; changed=true; }
						}
					}
					ImGui::EndDragDropTarget();
				}
				ImGui::SameLine(0,ImGui::GetStyle().ItemInnerSpacing.x);
				if (ImGui::Button("o##ReferencePicker",ImVec2(picker,0))) ImGui::OpenPopup("ReferencePicker");
				if (ImGui::BeginPopup("ReferencePicker")) {
					if (ImGui::Selectable("None",value==0)) {value=0;changed=true;}
					ImGui::Separator();
					if (assetField) {
						for (const auto& [handle,candidate] : registry.GetAssets()) {
							if (candidate.IsMissing || (montage && candidate.Type!=AssetType::AnimationMontage)) continue;
							if (ImGui::Selectable((PathToUTF8(candidate.FilePath)+"##"+std::to_string(static_cast<uint64_t>(handle))).c_str(),value==static_cast<uint64_t>(handle))) {
								value=static_cast<uint64_t>(handle);changed=true;
							}
						}
					} else if (shared && shared->Context) {
						for (UUID id : shared->Context->GetEntityOrder()) {
							auto candidate=shared->Context->FindEntityByUUID(id);
							if (ImGui::Selectable((candidate.GetName()+"##"+std::to_string(static_cast<uint64_t>(id))).c_str(),value==static_cast<uint64_t>(id))) {value=static_cast<uint64_t>(id);changed=true;}
						}
					}
					ImGui::EndPopup();
				}

                if (metadata && metadata->ReferenceRequired.has_value())
                {
                    if (changed && shared && shared->Context)
                        target = shared->Context->FindEntityByUUID(UUID(value));
                    std::string issue;
                    if (!value && *metadata->ReferenceRequired) issue = "Required target is unassigned";
                    else if (value && !target) issue = "Target entity is missing";
                    else if (target && !metadata->ReferenceScripts.empty() && shared->ScriptMetadata)
                    {
                        bool matched = false;
                        if (target.HasComponent<CSharpScripts>())
                            for (const auto& script : target.GetComponent<CSharpScripts>().Scripts)
                            {
                                const auto type = shared->ScriptMetadata(script.ScriptAsset);
                                if (type && std::find(metadata->ReferenceScripts.begin(),
                                    metadata->ReferenceScripts.end(), type->TypeName) != metadata->ReferenceScripts.end())
                                    matched = true;
                            }
                        if (!matched)
                        {
                            issue = "Target requires one of:";
                            for (const auto& type : metadata->ReferenceScripts) issue += " " + type;
                        }
                    }
                    if (!issue.empty()) ImGui::TextWrapped("%s", issue.c_str());
                }
				break;
			}
		}
		DrawScriptFieldTooltip(metadata);
		if (table) ImGui::EndTable();
		ImGui::PopID();
		return changed;
	}

	inline bool MatchesSpriteSearch(const AssetMetadata& metadata, const char* search)
	{
		if (!search || search[0] == '\0')
			return true;
		const std::string query = LowerASCII(search);
		return LowerASCII(PathToUTF8(metadata.FilePath)).find(query) != std::string::npos;
	}

	inline bool ResolveSelectableSprite(AssetHandle handle,
		const AssetMetadata*& metadata, const AssetSubAsset*& subAsset)
	{
		metadata = nullptr;
		subAsset = nullptr;
		if (static_cast<uint64_t>(handle) == 0)
			return true;
		if (FindBuiltInSpriteAsset(handle))
			return true;
		AssetRegistry& registry = AssetManager::Get().GetRegistry();
		metadata = registry.GetMetadata(handle);
		if (!metadata)
			metadata = registry.GetSubAssetOwner(handle, &subAsset);
		return metadata && !metadata->IsMissing && IsSpriteAsset(*metadata)
			&& (!subAsset || subAsset->Type == AssetType::Texture2D);
	}

	inline std::string AnimatorSpriteLabel(AssetHandle handle)
	{
		if (static_cast<uint64_t>(handle) == 0)
			return "None";
		if (const BuiltInFontAsset* builtIn = FindBuiltInFontAsset(handle))
			return std::string(builtIn->Name);
		if (const BuiltInSpriteAsset* builtIn = FindBuiltInSpriteAsset(handle))
			return std::string(builtIn->Name);
		const AssetMetadata* metadata = nullptr;
		const AssetSubAsset* subAsset = nullptr;
		if (!ResolveSelectableSprite(handle, metadata, subAsset))
			return "Missing #" + std::to_string(static_cast<uint64_t>(handle));
		std::string label = PathToUTF8(metadata->FilePath.filename());
		if (subAsset)
			label += " / " + subAsset->Name;
		return label;
	}

	inline bool DrawAnimatorSpriteField(const char* id, AssetHandle& handle)
	{
		bool changed = false;
		const std::string label = AnimatorSpriteLabel(handle);
		const std::string buttonLabel = label + "###" + id;
		const float pickerWidth = ImGui::GetFrameHeight();
		if (InspectorUI::ReferenceButton(buttonLabel.c_str(), ImVec2(std::max(1.0f, ImGui::GetContentRegionAvail().x-pickerWidth), 0.0f)))
			ImGui::OpenPopup("Select Sprite");
		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
				AssetDragDropPayloadID))
			{
				if (payload->DataSize == sizeof(uint64_t))
				{
					const AssetHandle candidate(
						*static_cast<const uint64_t*>(payload->Data));
					const AssetMetadata* metadata = nullptr;
					const AssetSubAsset* subAsset = nullptr;
					if (ResolveSelectableSprite(candidate, metadata, subAsset)
						&& candidate != handle)
					{
						handle = candidate;
						changed = true;
					}
				}
			}
			ImGui::EndDragDropTarget();
		}
		if (ImGui::BeginPopupContextItem("Sprite Context"))
		{
			if (ImGui::MenuItem("Clear", nullptr, false,
				static_cast<uint64_t>(handle) != 0))
			{
				handle = AssetHandle(0);
				changed = true;
			}
			ImGui::EndPopup();
		}

		ImGui::SameLine(0, 0);
		if (InspectorUI::PickerButton("##SpritePicker")) ImGui::OpenPopup("Select Sprite");
		PrepareEditorPopup("Select Sprite",440);
        if (ImGui::BeginPopup("Select Sprite"))
		{
			if (ImGui::Selectable("None", static_cast<uint64_t>(handle) == 0))
			{
				handle = AssetHandle(0);
				changed = true;
				ImGui::CloseCurrentPopup();
			}
			for (const BuiltInSpriteAsset& builtIn : GetBuiltInSpriteAssets())
			{
				const std::string item = std::string(builtIn.Name) + "###Sprite_"
					+ std::to_string(static_cast<uint64_t>(builtIn.Handle));
				if (ImGui::Selectable(item.c_str(), handle == builtIn.Handle))
				{
					handle = builtIn.Handle;
					changed = true;
					ImGui::CloseCurrentPopup();
				}
			}
			std::vector<const AssetMetadata*> sprites;
			for (const auto& [assetHandle, metadata] :
				AssetManager::Get().GetRegistry().GetAssets())
			{
				(void)assetHandle;
				if (IsSpriteAsset(metadata) && !metadata.IsMissing)
					sprites.push_back(&metadata);
			}
			std::sort(sprites.begin(), sprites.end(), [](const AssetMetadata* left,
				const AssetMetadata* right)
			{
				return LowerASCII(PathToUTF8(left->FilePath))
					< LowerASCII(PathToUTF8(right->FilePath));
			});
			for (const AssetMetadata* metadata : sprites)
			{
				const std::string parentName = PathToUTF8(metadata->FilePath.filename());
				const std::string parentID = parentName + "###Sprite_"
					+ std::to_string(static_cast<uint64_t>(metadata->Handle));
				if (ImGui::Selectable(parentID.c_str(), handle == metadata->Handle))
				{
					handle = metadata->Handle;
					changed = true;
					ImGui::CloseCurrentPopup();
				}
				for (const AssetSubAsset& child : metadata->SubAssets)
				{
					if (child.Type != AssetType::Texture2D)
						continue;
					ImGui::Indent();
					const std::string childName = child.Name + "###Sprite_"
						+ std::to_string(static_cast<uint64_t>(child.Handle));
					if (ImGui::Selectable(childName.c_str(), handle == child.Handle))
					{
						handle = child.Handle;
						changed = true;
						ImGui::CloseCurrentPopup();
					}
					ImGui::Unindent();
				}
			}
			ImGui::EndPopup();
		}
		return changed;
	}

	inline bool ReadAuthoringAssetDocument(const std::filesystem::path& path,
		std::string& document, std::string& error)
	{
		document.clear();
		error.clear();
		std::error_code fileError;
		const uintmax_t size = std::filesystem::file_size(path, fileError);
		constexpr uintmax_t maximumBytes = 16u * 1024u * 1024u;
		if (fileError || size == 0 || size > maximumBytes)
		{
			error = fileError ? fileError.message()
				: "authoring asset is empty or exceeds 16 MiB";
			return false;
		}
		std::ifstream input(path, std::ios::binary);
		if (!input)
		{
			error = "could not open the source file";
			return false;
		}
		document.resize(static_cast<size_t>(size));
		if (!input.read(document.data(), static_cast<std::streamsize>(size)))
		{
			document.clear();
			error = "could not read the complete source file";
			return false;
		}
		return true;
	}

	inline bool DrawTypedAuthoringAssetField(const char* id, AssetType expectedType,
		AssetHandle& handle)
	{
		ImGui::PushID(id);
		bool changed = false;
		const AssetMetadata* current = static_cast<uint64_t>(handle) == 0 ? nullptr
			: AssetManager::Get().GetRegistry().GetMetadata(handle);
		std::string label = current && !current->IsMissing
			? PathToUTF8(current->FilePath.filename()) : "None";
		if (static_cast<uint64_t>(handle) != 0 && (!current || current->IsMissing))
			label = "Missing #" + std::to_string(static_cast<uint64_t>(handle));
		if (expectedType==AssetType::SkeletalClip)
			if (auto child=AssetManager::Get().GetRegistry().GetSubAsset(handle)) label=child->Name;
		label += "###";
		label += id;
		const float pickerWidth = ImGui::GetFrameHeight();
		if (InspectorUI::ReferenceButton(label.c_str(), ImVec2(std::max(1.0f, ImGui::GetContentRegionAvail().x-pickerWidth), 0.0f)))
			ImGui::OpenPopup("Select Authoring Asset");
		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
				AssetDragDropPayloadID, ImGuiDragDropFlags_AcceptBeforeDelivery))
			{
				if (payload->DataSize == sizeof(uint64_t))
				{
					const AssetHandle candidate(
						*static_cast<const uint64_t*>(payload->Data));
					const AssetMetadata* metadata =
						AssetManager::Get().GetRegistry().GetMetadata(candidate);
					const auto* child=AssetManager::Get().GetRegistry().GetSubAsset(candidate);
					if (((metadata && !metadata->IsMissing && metadata->Type == expectedType) ||
						(child && child->Type==expectedType && expectedType==AssetType::SkeletalClip))
						&& payload->IsDelivery() && candidate != handle)
					{
						handle = candidate;
						changed = true;
					}
				}
			}
			ImGui::EndDragDropTarget();
		}
		if (ImGui::BeginPopupContextItem("Authoring Asset Context"))
		{
			if (ImGui::MenuItem("Clear", nullptr, false,
				static_cast<uint64_t>(handle) != 0))
			{
				handle = AssetHandle(0);
				changed = true;
			}
			ImGui::EndPopup();
		}
		ImGui::SameLine(0, 0);
		if (InspectorUI::PickerButton("##AuthoringPicker")) ImGui::OpenPopup("Select Authoring Asset");
		PrepareEditorPopup("Select Authoring Asset",480);
        if (ImGui::BeginPopup("Select Authoring Asset"))
		{
			if (ImGui::Selectable("None", static_cast<uint64_t>(handle) == 0))
			{
				handle = AssetHandle(0);
				changed = true;
				ImGui::CloseCurrentPopup();
			}
			std::vector<const AssetMetadata*> candidates;
			for (const auto& [assetHandle, metadata] :
				AssetManager::Get().GetRegistry().GetAssets())
			{
				(void)assetHandle;
				if (!metadata.IsMissing && expectedType==AssetType::SkeletalClip)
					for (auto& child : metadata.SubAssets)
						if (child.Type==expectedType && ImGui::Selectable((PathToUTF8(metadata.FilePath.filename())+
							" / "+child.Name+"###"+std::to_string(uint64_t(child.Handle))).c_str(),child.Handle==handle))
						{ handle=child.Handle; changed=true; }
				if (!metadata.IsMissing && metadata.Type == expectedType)
					candidates.push_back(&metadata);
			}
			std::sort(candidates.begin(), candidates.end(),
				[](const AssetMetadata* left, const AssetMetadata* right)
				{
					return LowerASCII(PathToUTF8(left->FilePath))
						< LowerASCII(PathToUTF8(right->FilePath));
				});
			for (const AssetMetadata* metadata : candidates)
			{
				const std::string item = PathToUTF8(metadata->FilePath.filename())
					+ "###Asset_" + std::to_string(
						static_cast<uint64_t>(metadata->Handle));
				if (ImGui::Selectable(item.c_str(), handle == metadata->Handle))
				{
					handle = metadata->Handle;
					changed = true;
					ImGui::CloseCurrentPopup();
				}
			}
			ImGui::EndPopup();
		}
		ImGui::PopID();
		return changed;
	}

	inline bool DrawSpritePaletteTile(AssetHandle handle, const char* label,
		bool selected, float extent = 72.0f)
	{
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const ImVec2 size(extent, extent + ImGui::GetTextLineHeight() + 8.0f);
		const std::string id = std::string("##PaletteSprite_")
			+ std::to_string(static_cast<uint64_t>(handle));
		ImGui::InvisibleButton(id.c_str(), size);
		const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
		const bool hovered = ImGui::IsItemHovered();
		ImDrawList* draw = ImGui::GetWindowDrawList();
		const ImVec2 maximum(origin.x + size.x, origin.y + size.y);
		draw->AddRectFilled(origin, maximum, ImGui::GetColorU32(selected
			? ImGuiCol_HeaderActive : hovered ? ImGuiCol_HeaderHovered : ImGuiCol_FrameBg),
			3.0f);
		const ImVec2 imageMin(origin.x + 5.0f, origin.y + 5.0f);
		const ImVec2 imageMax(origin.x + extent - 5.0f, origin.y + extent - 5.0f);
		if (static_cast<uint64_t>(handle) != 0)
		{
			ResolvedSpriteAsset resolved;
			const bool resolvedSprite = AssetManager::Get().ResolveSpriteAsset(handle,
				resolved);
			const AssetHandle textureHandle = resolvedSprite
				? resolved.TextureHandle : handle;
			const Ref<Texture2D> texture = AssetManager::Get().LoadTexture(textureHandle);
			if (texture)
			{
				ImVec2 uvMin(0.0f, 1.0f);
				ImVec2 uvMax(1.0f, 0.0f);
				SpriteRenderGeometry geometry;
				if (resolvedSprite && resolved.IsSubAsset
					&& BuildSpriteRenderGeometry(resolved.Data, texture->GetWidth(),
						texture->GetHeight(), geometry))
				{
					uvMin = ImVec2(geometry.UMin, geometry.VMax);
					uvMax = ImVec2(geometry.UMax, geometry.VMin);
				}
				draw->AddImage(ToImGuiTextureID(texture), imageMin, imageMax, uvMin, uvMax);
			}
		}
		const ImRect labelRect(ImVec2(origin.x + 3.0f, origin.y + extent),
			ImVec2(maximum.x - 3.0f, maximum.y - 2.0f));
		ImGui::RenderTextClipped(labelRect.Min, labelRect.Max, label, nullptr,
			nullptr, ImVec2(0.5f, 0.5f), &labelRect);
		if (hovered)
			ImGui::SetTooltip("%s", label);
		return clicked;
	}

	inline void DrawAnimatorSectionLabel(const char* label)
	{
		ImGui::Spacing();
		ImGui::TextDisabled("%s", label);
		ImGui::Separator();
	}

	inline bool ResolveRegisteredAssetReference(
		const AssetPropertyMetadata& semantics, AssetHandle handle,
		const AssetMetadata*& metadata, const AssetSubAsset*& subAsset)
	{
		metadata = nullptr;
		subAsset = nullptr;
		if (static_cast<uint64_t>(handle) == 0)
			return true;
		if (FindBuiltInFontAsset(handle))
			return semantics.Accepts(AssetType::Font, false);
		AssetRegistry& registry = AssetManager::Get().GetRegistry();
		metadata = registry.GetMetadata(handle);
		if (!metadata)
			metadata = registry.GetSubAssetOwner(handle, &subAsset);
		const AssetType type = subAsset ? subAsset->Type
			: metadata ? metadata->Type : AssetType::None;
		return metadata && !metadata->IsMissing
			&& semantics.Accepts(type, subAsset != nullptr);
	}

	inline std::string RegisteredAssetReferenceLabel(
		const AssetPropertyMetadata& semantics, AssetHandle handle)
	{
		if (static_cast<uint64_t>(handle) == 0)
			return "None";
		if (const BuiltInFontAsset* builtIn = FindBuiltInFontAsset(handle))
		{
			std::string label(builtIn->Name);
			if (!semantics.Accepts(AssetType::Font, false))
				label += " (Incompatible)";
			else
				label += " (Built-in)";
			return label;
		}
		const AssetMetadata* metadata = nullptr;
		const AssetSubAsset* subAsset = nullptr;
		const bool compatible = ResolveRegisteredAssetReference(semantics,
			handle, metadata, subAsset);
		if (!metadata)
			return "Missing #" + std::to_string(static_cast<uint64_t>(handle));
		std::string label = PathToUTF8(metadata->FilePath.filename());
		if (subAsset)
			label += " / " + subAsset->Name;
		if (metadata->IsMissing)
			label += " (Missing)";
		else if (!compatible)
			label += " (Incompatible)";
		return label;
	}

	inline bool DrawRegisteredAssetReference(const PropertyDescriptor& property,
		AssetHandle& handle,
		const std::function<void(AssetHandle)>* revealAsset = nullptr)
	{
		const AssetPropertyMetadata& semantics = *property.AssetReference;
		InspectorUI::Label(InspectorUI::DisplayName(property.DisplayName).c_str());
		if (semantics.AllowSubAssets && semantics.AcceptedTypes.size() == 1
			&& semantics.AcceptedTypes.front() == AssetType::Texture2D)
			return DrawAnimatorSpriteField("RegisteredSpriteReference", handle);

		bool changed = false;
		const bool legacyDefaultFont = static_cast<uint64_t>(handle) == 0
			&& property.StableName == "Font"
			&& semantics.Accepts(AssetType::Font, false);
		const std::string label = (legacyDefaultFont
			? std::string("Legacy Runtime (Built-in default)")
			: RegisteredAssetReferenceLabel(semantics, handle))
			+ "###RegisteredAssetReference";
		const float pickerWidth = ImGui::GetFrameHeight();
		const float fieldWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x
			- pickerWidth - ImGui::GetStyle().ItemInnerSpacing.x);
		InspectorUI::ReferenceButton(label.c_str(), ImVec2(fieldWidth, 0.0f));
		if (ImGui::IsItemClicked(ImGuiMouseButton_Left)
			&& static_cast<uint64_t>(handle) != 0 && revealAsset && *revealAsset)
			(*revealAsset)(handle);
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
		{
			std::string accepted;
			for (const AssetType type : semantics.AcceptedTypes)
			{
				if (!accepted.empty())
					accepted += ", ";
				accepted += AssetTypeToString(type);
			}
			ImGui::SetTooltip("Accepted: %s\nDrag an asset here. Right-click to clear.",
				accepted.c_str());
		}
		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
				AssetDragDropPayloadID, ImGuiDragDropFlags_AcceptBeforeDelivery))
			{
				if (payload->DataSize == sizeof(uint64_t))
				{
					const AssetHandle candidate(
						*static_cast<const uint64_t*>(payload->Data));
					const AssetMetadata* metadata = nullptr;
					const AssetSubAsset* subAsset = nullptr;
					if (ResolveRegisteredAssetReference(semantics, candidate,
						metadata, subAsset) && payload->IsDelivery()
						&& candidate != handle)
					{
						handle = candidate;
						changed = true;
					}
				}
			}
			ImGui::EndDragDropTarget();
		}
		if (ImGui::BeginPopupContextItem("RegisteredAssetReferenceContext"))
		{
			if (ImGui::MenuItem("Clear", nullptr, false,
				static_cast<uint64_t>(handle) != 0))
			{
				handle = AssetHandle(0);
				changed = true;
			}
			ImGui::EndPopup();
		}
		ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
		if (InspectorUI::PickerButton("##RegisteredAssetPicker"))
			ImGui::OpenPopup("RegisteredAssetPicker");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Select %s", property.DisplayName.c_str());
		PrepareEditorPopup("RegisteredAssetPicker",480);
        if (ImGui::BeginPopup("RegisteredAssetPicker"))
		{
			if (ImGui::Selectable("None", static_cast<uint64_t>(handle) == 0))
			{
				handle = AssetHandle(0);
				changed = true;
				ImGui::CloseCurrentPopup();
			}
			ImGui::Separator();
			bool foundCompatibleAsset = false;
			if (semantics.Accepts(AssetType::Font, false))
			{
				for (const BuiltInFontAsset& builtIn : GetBuiltInFontAssets())
				{
					foundCompatibleAsset = true;
					const std::string label = std::string(builtIn.Name) + " (Built-in)";
					if (ImGui::Selectable(label.c_str(), builtIn.Handle == handle))
					{
						handle = builtIn.Handle;
						changed = true;
						ImGui::CloseCurrentPopup();
					}
				}
				ImGui::Separator();
			}
			for (const auto& [candidate, metadata] :
				AssetManager::Get().GetRegistry().GetAssets())
			{
				if (metadata.IsMissing
					|| !semantics.Accepts(metadata.Type, false))
					continue;
				foundCompatibleAsset = true;
				const std::string path = PathToUTF8(metadata.FilePath);
				ImGui::PushID(path.c_str());
				if (ImGui::Selectable(path.c_str(), candidate == handle))
				{
					handle = candidate;
					changed = true;
					ImGui::CloseCurrentPopup();
				}
				ImGui::PopID();
			}
			if (!foundCompatibleAsset)
				ImGui::TextDisabled("No compatible assets");
			ImGui::EndPopup();
		}
		return changed;
	}

	inline const PropertyDescriptor* FindRegisteredProperty(uint64_t componentType,
		std::string_view stableName)
	{
		const ComponentDescriptor* descriptor = ComponentRegistry::Get().Find(
			UUID(componentType));
		if (!descriptor)
			return nullptr;
		const auto found = std::find_if(descriptor->Properties.begin(),
			descriptor->Properties.end(), [stableName](const PropertyDescriptor& property)
			{
				return property.StableName == stableName;
			});
		return found == descriptor->Properties.end() ? nullptr : &*found;
	}

	inline float DrawTreeRowIcon(const Ref<EditorIconSet>& icons, EditorIcon icon,
		const ImVec2& itemMin, const ImVec2& itemMax, ImU32 tint = IM_COL32_WHITE)
	{
		const float iconSize = std::min(std::round(ImGui::GetFontSize() * 0.95f),
			std::max(1.0f, itemMax.y - itemMin.y - 4.0f));
		const float x = std::round(itemMin.x + ImGui::GetTreeNodeToLabelSpacing());
		const float y = std::round(itemMin.y + (itemMax.y - itemMin.y - iconSize) * 0.5f);
		DrawIcon(icons, icon, ImVec2(x, y), ImVec2(x + iconSize, y + iconSize), tint);
		return iconSize;
	}

	inline float GetHierarchyIconTextGap()
	{
		return std::max(3.0f, std::round(ImGui::GetFontSize() * 0.12f));
	}

	inline float GetCompactCheckboxWidth(float scale = 0.68f)
	{
		return std::max(10.0f, std::round(ImGui::GetFrameHeight() * scale));
	}

	inline bool DrawCompactCheckbox(const char* id, bool* v, float scale = 0.68f)
	{
		ImGuiWindow* window = ImGui::GetCurrentWindow();
		if (window->SkipItems)
			return false;

		ImGuiContext& g = *GImGui;
		const ImGuiStyle& style = g.Style;
		const ImGuiID widgetID = window->GetID(id);

		const float frameHeight = ImGui::GetFrameHeight();
		const float squareSize = GetCompactCheckboxWidth(scale);
		const ImVec2 pos = window->DC.CursorPos;
		const ImRect bb(pos, ImVec2(pos.x + squareSize, pos.y + frameHeight));

		ImGui::ItemSize(bb, style.FramePadding.y);
		if (!ImGui::ItemAdd(bb, widgetID))
			return false;

		bool hovered = false;
		bool held = false;
		bool pressed = ImGui::ButtonBehavior(bb, widgetID, &hovered, &held);
		if (pressed)
		{
			*v = !(*v);
			ImGui::MarkItemEdited(widgetID);
		}

		const ImVec2 squareMin(bb.Min.x,
			std::round(bb.Min.y + (bb.GetHeight() - squareSize) * 0.5f));
		const ImVec2 squareMax(squareMin.x + squareSize, squareMin.y + squareSize);
		const ImU32 frameColor = ImGui::GetColorU32(held ? ImGuiCol_FrameBgActive
			: hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
		ImGui::RenderFrame(squareMin, squareMax, frameColor, true,
			std::min(2.0f, style.FrameRounding));
		if (*v)
		{
			const float padding = std::max(2.0f, std::floor(squareSize / 6.0f));
			ImGui::RenderCheckMark(window->DrawList,
				ImVec2(squareMin.x + padding, squareMin.y + padding),
				ImGui::GetColorU32(ImGuiCol_CheckMark), squareSize - padding * 2.0f);
		}

		return pressed;
	}

	inline EditorIcon ResolveAutomaticEntityEditorIcon(Entity entity)
	{
		if (entity.HasComponent<C_Camera>())
			return EditorIcon::Camera;
		if (entity.HasComponent<SpriteRenderer>() || entity.HasComponent<Tilemap2D>()
			|| entity.HasComponent<ParticleSystem2D>()
			|| entity.HasComponent<ParticleSystemComponent>())
			return EditorIcon::Sprite;
		if (entity.HasComponent<Rigidbody2D>())
			return EditorIcon::Rigidbody2D;
		if (entity.HasComponent<BoxCollider2D>() || entity.HasComponent<CircleCollider2D>())
			return EditorIcon::BoxCollider2D;
		return EditorIcon::Entity;
	}

	inline EditorIcon ResolveEntityEditorIcon(Entity entity)
	{
		if (!entity || !entity.HasComponent<EntityMetadata>())
			return EditorIcon::Entity;

		switch (entity.GetComponent<EntityMetadata>().HierarchyIcon)
		{
			case EntityIconMode::Automatic: return ResolveAutomaticEntityEditorIcon(entity);
			case EntityIconMode::Entity: return EditorIcon::Entity;
			case EntityIconMode::Camera: return EditorIcon::Camera;
			case EntityIconMode::Sprite: return EditorIcon::Sprite;
			case EntityIconMode::Rigidbody2D: return EditorIcon::Rigidbody2D;
			case EntityIconMode::Collider2D: return EditorIcon::BoxCollider2D;
		}
		return EditorIcon::Entity;
	}

	inline EditorIcon ResolveEntityIconChoice(Entity entity, EntityIconMode mode)
	{
		if (mode == EntityIconMode::Automatic)
			return ResolveAutomaticEntityEditorIcon(entity);
		switch (mode)
		{
			case EntityIconMode::Entity: return EditorIcon::Entity;
			case EntityIconMode::Camera: return EditorIcon::Camera;
			case EntityIconMode::Sprite: return EditorIcon::Sprite;
			case EntityIconMode::Rigidbody2D: return EditorIcon::Rigidbody2D;
			case EntityIconMode::Collider2D: return EditorIcon::BoxCollider2D;
			case EntityIconMode::Automatic: break;
		}
		return EditorIcon::Entity;
	}

	inline const char* GetEntityIconModeLabel(EntityIconMode mode)
	{
		switch (mode)
		{
			case EntityIconMode::Automatic: return "Automatic";
			case EntityIconMode::Entity: return "Entity";
			case EntityIconMode::Camera: return "Camera";
			case EntityIconMode::Sprite: return "Sprite";
			case EntityIconMode::Rigidbody2D: return "Rigidbody 2D";
			case EntityIconMode::Collider2D: return "Collider 2D";
		}
		return "Entity";
	}

	inline bool DrawEntityIconSelector(const Ref<EditorIconSet>& icons, Entity entity,
		bool editable)
	{
		if (!entity || !entity.HasComponent<EntityMetadata>())
			return false;

		auto& metadata = entity.GetComponent<EntityMetadata>();
		const float buttonSize = ImGui::GetFrameHeight();
		ImGui::PushID("EntityIconSelector");
		if (!editable)
			ImGui::BeginDisabled();
		const bool pressed = ImGui::InvisibleButton("##EntityIconButton",
			ImVec2(buttonSize, buttonSize));
		const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
		if (!editable)
			ImGui::EndDisabled();

		const ImVec2 itemMin = ImGui::GetItemRectMin();
		const ImVec2 itemMax = ImGui::GetItemRectMax();
		if (hovered && editable)
			ImGui::GetWindowDrawList()->AddRectFilled(itemMin, itemMax,
				ImGui::GetColorU32(ImGuiCol_HeaderHovered), 2.0f);
		const float padding = std::max(2.0f, std::round(buttonSize * 0.14f));
		DrawIcon(icons, ResolveEntityEditorIcon(entity),
			ImVec2(itemMin.x + padding, itemMin.y + padding),
			ImVec2(itemMax.x - padding, itemMax.y - padding),
			editable ? IM_COL32_WHITE : IM_COL32(150, 150, 150, 210));

		if (hovered)
		{
			if (editable)
				ImGui::SetTooltip("Entity icon: %s\nClick to change.",
					GetEntityIconModeLabel(metadata.HierarchyIcon));
			else
				ImGui::SetTooltip("Entity icons are read-only while the scene is running.");
		}
		if (pressed && editable)
			ImGui::OpenPopup("EntityIconPicker");

		bool changed = false;
		PrepareEditorPopup("EntityIconPicker",380);
        if (ImGui::BeginPopup("EntityIconPicker"))
		{
			ImGui::TextUnformatted("Entity Icon");
			ImGui::Separator();
			struct IconChoice
			{
				EntityIconMode Mode;
				const char* Label;
			};
			static constexpr IconChoice choices[] = {
				{ EntityIconMode::Automatic, "Automatic" },
				{ EntityIconMode::Entity, "Entity" },
				{ EntityIconMode::Camera, "Camera" },
				{ EntityIconMode::Sprite, "Sprite" },
				{ EntityIconMode::Rigidbody2D, "Rigidbody 2D" },
				{ EntityIconMode::Collider2D, "Collider 2D" }
			};

			if (!editable)
				ImGui::BeginDisabled();
			for (const IconChoice& choice : choices)
			{
				ImGui::PushID(static_cast<int>(choice.Mode));
				const float rowHeight = ImGui::GetFrameHeight() + 4.0f;
				const bool selected = metadata.HierarchyIcon == choice.Mode;
				const bool selectedNow = ImGui::Selectable("##IconChoice", selected,
					ImGuiSelectableFlags_None, ImVec2(190.0f, rowHeight));
				const ImVec2 rowMin = ImGui::GetItemRectMin();
				const float iconPadding = 3.0f;
				const float iconSize = rowHeight - iconPadding * 2.0f;
				DrawIcon(icons, ResolveEntityIconChoice(entity, choice.Mode),
					ImVec2(rowMin.x + iconPadding, rowMin.y + iconPadding),
					ImVec2(rowMin.x + iconPadding + iconSize, rowMin.y + iconPadding + iconSize));
				ImGui::GetWindowDrawList()->AddText(
					ImVec2(rowMin.x + rowHeight + ImGui::GetStyle().ItemInnerSpacing.x,
						rowMin.y + (rowHeight - ImGui::GetTextLineHeight()) * 0.5f),
					ImGui::GetColorU32(ImGuiCol_Text), choice.Label);
				if (selectedNow && editable)
				{
					if (!selected)
					{
						metadata.HierarchyIcon = choice.Mode;
						changed = true;
					}
					ImGui::CloseCurrentPopup();
				}
				ImGui::PopID();
			}
			if (!editable)
				ImGui::EndDisabled();
			ImGui::EndPopup();
		}
		ImGui::PopID();
		return changed;
	}
inline bool DrawVec3Control(const std::string& label, glm::vec3& values, float resetValue = 0.0f, float columnWidth = 100.0f)
	{
        return InspectorUI::Vector(label.c_str(), glm::value_ptr(values), 3, 0.1f,
            0, 0, "%.2f", 0, &resetValue);
	}

	// 通用的两列布局绘制函数（标签在左侧，控件右对齐）
	inline void DrawProperty(const std::string& label, float columnWidth)
	{
        const float width = InspectorUI::LabelWidth(ImGui::GetContentRegionAvail().x);
        ImGui::Columns(2, nullptr, false);
        ImGui::SetColumnWidth(0, width);
        ImGui::AlignTextToFramePadding();
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const ImVec2 max(min.x + std::max(1.0f, width - 12.0f), min.y + ImGui::GetTextLineHeight());
        ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), min, max, max.x, max.x,
            label.c_str(), nullptr, nullptr);
        ImGui::Dummy(ImVec2(max.x - min.x, ImGui::GetTextLineHeight()));
        if (ImGui::IsItemHovered() && ImGui::CalcTextSize(label.c_str()).x > max.x-min.x)
            ImGui::SetTooltip("%s", label.c_str());
        ImGui::NextColumn();
        ImGui::SetNextItemWidth(-1.0f);
	}

	template<typename T> inline bool* GetComponentEnabledFlag(T&) { return nullptr; }
    template<> inline bool* GetComponentEnabledFlag<Terrain>(Terrain& t) {return &t.Enabled;}
	template<> inline bool* GetComponentEnabledFlag<C_Camera>(C_Camera& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<SpriteRenderer>(SpriteRenderer& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<SpriteAnimator>(SpriteAnimator& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<AnimatorComponent>(AnimatorComponent& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<LineRenderer>(LineRenderer& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<Tilemap2D>(Tilemap2D& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<TilemapRenderer2D>(TilemapRenderer2D& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<ParticleSystem2D>(ParticleSystem2D& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<ParticleSystemComponent>(ParticleSystemComponent& component) { return &component.Config.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<Light2D>(Light2D& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<Rigidbody2D>(Rigidbody2D& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<BoxCollider2D>(BoxCollider2D& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<CircleCollider2D>(CircleCollider2D& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<DistanceJoint2D>(DistanceJoint2D& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<RevoluteJoint2D>(RevoluteJoint2D& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<WeldJoint2D>(WeldJoint2D& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<AudioSource>(AudioSource& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<AudioListener>(AudioListener& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<UIButton>(UIButton& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<UIImage>(UIImage& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<UIText>(UIText& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<SceneInstanceAnchor>(SceneInstanceAnchor& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<SplinePathComponent>(SplinePathComponent& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<SplineFollowerComponent>(SplineFollowerComponent& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<MapAnchorComponent>(MapAnchorComponent& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<MapMarkerComponent>(MapMarkerComponent& component) { return &component.Enabled; }
	template<> inline bool* GetComponentEnabledFlag<UIMapViewComponent>(UIMapViewComponent& component) { return &component.Enabled; }

	inline bool DrawColliderMaterialProperties(float& density, float& friction, float& restitution)
	{
		float editedDensity = density;
		float editedFriction = friction;
		float editedRestitution = restitution;
		bool edited = InspectorUI::DragFloat("Density", &editedDensity, 0.01f, 0.0f, 0.0f);
		edited |= InspectorUI::DragFloat("Friction", &editedFriction, 0.01f, 0.0f, 0.0f);
		edited |= InspectorUI::DragFloat("Restitution", &editedRestitution, 0.01f, 0.0f, 1.0f,
			"%.3f", ImGuiSliderFlags_AlwaysClamp);
		if (!edited)
			return false;

		if (!std::isfinite(editedDensity))
			editedDensity = density;
		if (!std::isfinite(editedFriction))
			editedFriction = friction;
		if (!std::isfinite(editedRestitution))
			editedRestitution = restitution;
		editedDensity = std::max(0.0f, editedDensity);
		editedFriction = std::max(0.0f, editedFriction);
		editedRestitution = std::clamp(editedRestitution, 0.0f, 1.0f);

		const bool changed = editedDensity != density || editedFriction != friction
			|| editedRestitution != restitution;
		if (changed)
		{
			density = editedDensity;
			friction = editedFriction;
			restitution = editedRestitution;
		}
		return changed;
	}

	inline bool DrawCollisionFilterProperties(bool& isTrigger,
		uint16_t& collisionLayer, uint16_t& collisionMask)
	{
		bool changed = InspectorUI::Checkbox("Is Trigger", &isTrigger);
		if (ImGui::TreeNodeEx("Advanced Filter", ImGuiTreeNodeFlags_SpanAvailWidth))
		{
			ImGui::TextDisabled("Category Bits: 0x%04X", static_cast<unsigned int>(collisionLayer));
			ImGui::TextDisabled("Mask Bits: 0x%04X", static_cast<unsigned int>(collisionMask));
			ImGui::TextWrapped("Read-only fixture filter data. Both this Category/Mask filter and the Entity Layer/Project Physics 2D matrix must allow contact.");
			ImGui::TreePop();
		}
		return changed;
	}

    static bool DrawPropertyActions(const ComponentDescriptor* descriptor, Entity entity, const std::function<void()>& onModified, bool removable)
    {
        static uint64_t copiedType = 0;
        static std::string copiedProjectRoot;
        static bool copiedFromRuntime = false;
        static std::map<std::string, PropertyValue> copied;
        const std::string currentProjectRoot = AssetManager::Get().GetRegistry().IsInitialized()
            ? AssetManager::Get().GetRegistry().GetAssetDirectory().generic_string() : std::string{};
        if (copiedProjectRoot != currentProjectRoot && !copied.empty())
        {
            copied.clear();
            copiedType = 0;
            copiedProjectRoot.clear();
        }
        const bool hasProperties = descriptor && !descriptor->Properties.empty();
        const bool reset = ImGui::MenuItem("Reset", nullptr, false, hasProperties);
        ImGui::Separator();
        const bool remove = ImGui::MenuItem("Remove Component", nullptr, false, removable);
        ImGui::MenuItem("Move Up", nullptr, false, false);
        ImGui::MenuItem("Move Down", nullptr, false, false);
        if (ImGui::MenuItem("Copy Component", nullptr, false, hasProperties))
        {
            copied.clear();
            copiedType = static_cast<uint64_t>(descriptor->TypeId);
            copiedProjectRoot = currentProjectRoot;
            copiedFromRuntime = entity.GetScene() && entity.GetScene()->IsRuntimeRunning();
            for(const auto& property:descriptor->Properties)
                if(!property.EntityReference) copied.emplace(property.StableName,property.Get(entity));
        }
        ImGui::MenuItem("Paste Component As New", nullptr, false, false);
        const bool canPaste = hasProperties && copiedType==static_cast<uint64_t>(descriptor->TypeId) && !copied.empty();
        const bool paste = ImGui::MenuItem("Paste Component Values",nullptr,false,canPaste);
        if (canPaste && ImGui::IsItemHovered())
            ImGui::SetTooltip("Paste %zu copied property value(s) (captured during %s mode). Entity references are excluded.",
                copied.size(), copiedFromRuntime ? "Play" : "Edit");
        if (paste || reset)
        {
            std::vector<std::pair<const PropertyDescriptor*,PropertyValue>> before;
            std::string error;
            bool accepted=true;
            for(const auto& property:descriptor->Properties)
            {
                const PropertyValue* value=nullptr;
                if(reset && property.DefaultValue) value=&*property.DefaultValue;
                if(paste) { auto found=copied.find(property.StableName); if(found!=copied.end()) value=&found->second; }
                if(!value) continue;
                before.emplace_back(&property,property.Get(entity));
                if(!property.Set(entity,*value,error)) { accepted=false; break; }
            }
            if(accepted && !before.empty()) onModified();
            else if(!accepted)
            {
                for(auto it=before.rbegin();it!=before.rend();++it) { std::string rollback; it->first->Set(entity,it->second,rollback); }
                TC_Core_Warn("Property operation rolled back: {0}",error);
            }
        }
        ImGui::Separator();
        ImGui::MenuItem("Find References In Scene", nullptr, false, false);
        ImGui::Separator();
        ImGui::MenuItem("Properties...", nullptr, false, false);
        ImGui::MenuItem("Edit Script", nullptr, false, false);
        return remove;
    }

template<typename ModifiedFunction>
inline bool DrawComponentHeader(const std::string& name, const Ref<EditorIconSet>& icons,
	EditorIcon icon, bool* enabled, bool editable, ModifiedFunction onModified, const char* popup)
{
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{ 4 * InspectorUI::Scale(), 6 * InspectorUI::Scale() });
		ImGui::Separator();
		// Let ImGui draw the framed, full-width tree row and folding arrow. The
		// remaining header content is drawn on top of the empty row so every part
		// stays in one aligned header instead of being laid out as separate rows.
		const ImGuiTreeNodeFlags headerFlags = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_AllowItemOverlap | ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_NoTreePushOnOpen;
		bool open = ImGui::TreeNodeEx("##ComponentHeader", headerFlags, "##ComponentHeader");
		if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup(popup);
		ImGui::SetItemAllowOverlap();
		const ImVec2 headerMin = ImGui::GetItemRectMin();
		const ImVec2 headerMax = ImGui::GetItemRectMax();
		const float headerHeight = headerMax.y - headerMin.y;
		ImVec2 afterHeaderCursor = ImGui::GetCursorPos();
		ImGui::PopStyleVar();

		const float contentGap = std::max(3.0f,
			std::round(ImGui::GetFontSize() * 0.16f));
		float leftContentX = headerMin.x + ImGui::GetTreeNodeToLabelSpacing();
		if (icon != EditorIcon::Count)
		{
			const float iconSize = std::min(std::round(ImGui::GetFontSize() * 0.9f),
				std::max(1.0f, headerHeight - 8.0f));
			const float iconY = std::round(headerMin.y + (headerHeight - iconSize) * 0.5f);
			DrawIcon(icons, icon, ImVec2(leftContentX, iconY),
				ImVec2(leftContentX + iconSize, iconY + iconSize));
			leftContentX += iconSize + contentGap;
		}
		if (enabled)
		{
			const float checkboxPosY = headerMin.y +
				(headerHeight - ImGui::GetFrameHeight()) * 0.5f;
			ImGui::SetCursorScreenPos(ImVec2(leftContentX, checkboxPosY));
			ImGui::BeginDisabled(!editable);
			if (DrawCompactCheckbox("##Enabled", enabled))
				onModified();
			ImGui::EndDisabled();
			leftContentX += GetCompactCheckboxWidth() + contentGap;
		}
		const float textY = headerMin.y + (headerHeight - ImGui::GetTextLineHeight()) * 0.5f;
		ImGui::SetCursorScreenPos(ImVec2(leftContentX, textY));
		ImGui::PushClipRect(ImVec2(leftContentX, headerMin.y), ImVec2(std::max(leftContentX, headerMax.x-headerHeight), headerMax.y), true);
		ImGui::TextUnformatted(name.c_str());
		ImGui::PopClipRect();

		// The component menu is the only right-side control. It uses the exact
		// header height and draws a vertical three-dot glyph in the same bar.
		const ImVec2 menuSize{ headerHeight, headerHeight };
		const ImVec2 menuPos{ headerMax.x - headerHeight, headerMin.y };
		ImGui::SetCursorScreenPos(menuPos);
		const std::string menuID = std::string("##ComponentMenu_") + name;
		ImGui::BeginDisabled(!editable);
		bool menuClicked = ImGui::InvisibleButton(menuID.c_str(), menuSize);
		const bool menuHovered = ImGui::IsItemHovered();
		const bool menuHeld = ImGui::IsItemActive();
		ImGui::EndDisabled();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImU32 menuBg = ImGui::GetColorU32(menuHeld ? ImGuiCol_HeaderActive : menuHovered ? ImGuiCol_HeaderHovered : ImGuiCol_Header);
		drawList->AddRectFilled(menuPos, ImVec2(menuPos.x + headerHeight, menuPos.y + headerHeight), menuBg, ImGui::GetStyle().FrameRounding);
		const ImVec2 dotCenter{ menuPos.x + headerHeight * 0.5f, menuPos.y + headerHeight * 0.5f };
		const float dotRadius = std::max(1.5f, headerHeight * 0.07f);
		const float dotOffset = headerHeight * 0.2f;
		for (int dot = -1; dot <= 1; dot++)
			drawList->AddCircleFilled(ImVec2(dotCenter.x, dotCenter.y + dot * dotOffset), dotRadius, ImGui::GetColorU32(ImGuiCol_Text));
		if (menuClicked)
		{
			ImGui::OpenPopup(popup);
		}
		ImGui::SetCursorPos(afterHeaderCursor);

	return open;
}

template<typename T, typename UIFunction, typename ModifiedFunction>
inline void DrawComponent(const std::string& name, Entity entity,
	const Ref<EditorIconSet>& icons, EditorIcon icon,
	UIFunction uiFunction, ModifiedFunction onModified, bool editable = true)
{
	// 检查实体是否有效
	if (!entity)
		return;

	if (entity.HasComponent<T>())
	{
		auto& component = entity.GetComponent<T>();
		ImGui::PushID(name.c_str());

		const bool open = DrawComponentHeader(name, icons, icon, GetComponentEnabledFlag(component), editable, onModified, "ComponentSettings");

		bool removeComponent = false;
		if (ImGui::BeginPopup("ComponentSettings"))
		{
			ImGui::BeginDisabled(!editable);
            const ComponentDescriptor* properties = nullptr;
            for(const auto& descriptor:ComponentRegistry::Get().GetDescriptors())
                if(descriptor.DisplayName==name && descriptor.Has(entity)) { properties = &descriptor; break; }
            removeComponent = DrawPropertyActions(properties, entity, onModified,
                name != "Transform" && name != "Rect Transform");
			ImGui::EndDisabled();

			ImGui::EndPopup();
		}

		if (open)
		{
			ImGui::TreePush((void*)typeid(T).hash_code());
			ImGui::BeginDisabled(!editable);
			uiFunction(component);
			ImGui::EndDisabled();
			ImGui::TreePop();
		}

		if (removeComponent)
		{
			entity.RemoveComponent<T>();
			onModified();
		}
		ImGui::PopID();
	}
	}

	inline bool DrawCinematicEntity(Scene& scene,uint64_t& value,
		std::optional<TimelineAsset::Kind> kind={})
	{
		auto valid=[&](Entity e) {
			if (!e) return false;
			if (!kind) return true;
			if (*kind==TimelineAsset::Kind::Transform) return e.HasComponent<Transform>();
			if (*kind==TimelineAsset::Kind::Camera) return e.HasComponent<VirtualCamera>();
			if (*kind==TimelineAsset::Kind::Brain) return e.HasComponent<C_Camera>() && e.HasComponent<CameraBrain>();
			return e.HasComponent<AnimatorComponent>() && e.ReadComponent<AnimatorComponent>().BindingKind==AnimatorTargetKind::Skeletal;
		};
		auto current=scene.FindEntityByUUID(UUID(value));
		auto name=!value ? std::string("None") : valid(current) ? current.GetName() : "Missing #"+std::to_string(value);
		bool changed=false;
		if (InspectorUI::ReferenceButton((name+"###Target").c_str(),ImVec2(-1,0))) ImGui::OpenPopup("Targets");
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",name.c_str());
		if (ImGui::BeginDragDropTarget())
		{
			if (auto payload=ImGui::AcceptDragDropPayload(SceneEntityDragDropPayloadID))
				if (payload->DataSize==sizeof(uint64_t))
				{
					auto id=*static_cast<const uint64_t*>(payload->Data);
					if (valid(scene.FindEntityByUUID(UUID(id)))) { value=id; changed=true; }
				}
			ImGui::EndDragDropTarget();
		}
		if (ImGui::BeginPopup("Targets"))
		{
			if (ImGui::Selectable("None",!value)) { value=0; changed=true; }
			for (auto id : scene.GetEntityOrder())
			{
				auto e=scene.FindEntityByUUID(id);
				if (valid(e) && ImGui::Selectable((e.GetName()+"###"+std::to_string(uint64_t(id))).c_str(),uint64_t(id)==value))
				{ value=id; changed=true; }
			}
			ImGui::EndPopup();
		}
		return changed;
	}

	template<typename ModifiedFunction>
	inline void DrawDirectorBindings(Entity entity,ModifiedFunction modified)
	{
		auto& d=entity.GetComponent<TimelineDirector>();
		if (!uint64_t(d.Timeline)) { ImGui::TextDisabled("Assign a Timeline to bind its slots."); return; }
		struct Cache { uint64_t Revision=0; TimelineAsset Asset; std::string Error; bool Read=false; };
		static std::unordered_map<uint64_t,Cache> cache;
		auto& c=cache[d.Timeline];
		auto rev=AssetManager::Get().GetAssetImportRevision(d.Timeline);
		if (!c.Read || c.Revision!=rev)
		{
			c={}; c.Revision=rev; c.Read=true;
			std::string text;
			if (ReadAuthoringAssetDocument(AssetManager::Get().ResolvePath(d.Timeline),text,c.Error))
				TimelineAsset::Decode(text,c.Asset,c.Error);
		}
		if (!c.Error.empty()) ImGui::TextWrapped("%s",c.Error.c_str());
		const bool scroll=c.Asset.Slots.size()>6;
		if (scroll) ImGui::BeginChild("Bindings",ImVec2(0,6*ImGui::GetFrameHeightWithSpacing()));
		for (const auto& slot : c.Asset.Slots)
		{
			ImGui::PushID(std::to_string(slot.Id).c_str());
			bool narrow=ImGui::GetContentRegionAvail().x<300*InspectorUI::Scale();
			if (narrow) ImGui::TextUnformatted(slot.Name.c_str());
			else DrawProperty(slot.Name);
			uint64_t id=d.Bindings.contains(slot.Id) ? d.Bindings.at(slot.Id) : 0;
			if (DrawCinematicEntity(*entity.GetScene(),id,slot.Type))
			{
				if (id) d.Bindings[slot.Id]=id; else d.Bindings.erase(slot.Id);
				modified();
			}
			if (!narrow) ImGui::Columns(1);
			ImGui::PopID();
		}
		if (scroll) ImGui::EndChild();
		if (!d.Runtime.Diagnostic.empty()) ImGui::TextWrapped("%s",d.Runtime.Diagnostic.c_str());
		if (d.Runtime.Asset) ImGui::TextDisabled("%.3f s  %s",double(d.Runtime.Tick)/60000,
			d.Runtime.Paused ? "Paused" : d.Runtime.Playing ? "Playing" : "Stopped");
	}

	template<typename ModifiedFunction>
	inline void DrawRegisteredComponent(const ComponentDescriptor& descriptor,
		Entity entity, ModifiedFunction onModified, bool editable, const std::vector<Entity>* targets = nullptr, HierarchyPanelShared* shared=nullptr)
	{
		if (!entity || !descriptor.InspectorVisible || !descriptor.Has(entity))
			return;

		ImGui::PushID(descriptor.StableName.c_str());
		const PropertyDescriptor* enabledProperty = nullptr;
		bool enabled = true;
		if (!targets)
			for (const auto& property : descriptor.Properties)
				if (property.StableName == "Enabled" && property.Kind == PropertyKind::Bool)
				{
					enabledProperty = &property;
					enabled = std::get<bool>(property.Get(entity));
					break;
				}
		const bool open = DrawComponentHeader(descriptor.DisplayName, {}, EditorIcon::Count,
            enabledProperty ? &enabled : nullptr, editable && !targets, [&] {
				std::string error;
				if (enabledProperty->Set(entity, PropertyValue(enabled), error)) onModified();
				else TC_Core_Warn("Could not change component enabled state: {0}", error);
			}, "RegisteredComponentSettings");

		bool remove = false;
		if (ImGui::BeginPopup("RegisteredComponentSettings"))
		{
			ImGui::BeginDisabled(!editable || targets);
            remove = DrawPropertyActions(&descriptor,entity,onModified,true);
			ImGui::EndDisabled();
			ImGui::EndPopup();
		}

		if (open)
		{
			ImGui::TreePush("RegisteredComponentBody");
			ImGui::BeginDisabled(!editable);
			const uint64_t componentType = static_cast<uint64_t>(descriptor.TypeId);
            ImGui::PushTextWrapPos(0);
            if(componentType==ComponentIds::TerrainCollider && !targets) {
                if(entity.HasComponent<Terrain>()) {
                    const auto data=entity.ReadComponent<Terrain>().Data;
                    const auto* meta=AssetManager::Get().GetRegistry().GetMetadata(data);
                    auto name=meta?PathToUTF8(meta->FilePath.stem()):std::string("Missing");
                    ImGui::TextWrapped("Terrain Data    %s",name.c_str());
                } else ImGui::TextWrapped("Missing Terrain on this object. No collision surface.");
            }
			if (componentType==ComponentIds::VirtualCamera && shared && !entity.GetScene()->IsRuntimeRunning())
			{
				const auto& v=entity.ReadComponent<VirtualCamera>();
				Entity primary=entity.GetScene()->GetPrimaryCameraEntity();
				bool preview=shared->PreviewCamera==uint64_t(entity.GetUUID());
				bool available=primary && primary.HasComponent<CameraBrain>() && primary.ReadComponent<CameraBrain>().Enabled && v.Enabled;
				if (!available) ImGui::TextWrapped("Enable the virtual camera and primary Camera Brain to preview.");
				if (v.FollowEnabled && !entity.GetScene()->FindEntityByUUID(UUID(v.Follow))) ImGui::TextWrapped("Missing Follow target.");
				if (v.LookAtEnabled && !entity.GetScene()->FindEntityByUUID(UUID(v.LookAt))) ImGui::TextWrapped("Missing Look At target.");
				ImGui::BeginDisabled(!available && !preview);
				if (ImGui::Button(preview ? "Exit camera preview" : "View in Game"))
				{
					shared->PreviewCamera=preview ? 0 : uint64_t(entity.GetUUID());
					shared->PreviewSource=shared->Context;
					shared->CameraPreview=preview ? nullptr : Scene::Copy(shared->Context);
				}
				ImGui::EndDisabled();
			}
			if (componentType==ComponentIds::CameraBrain && !targets)
			{
				auto& r=entity.ReadComponent<CameraBrain>().Runtime;
				if (!entity.HasComponent<C_Camera>()) ImGui::TextWrapped("Add Camera to this entity.");
				else if (entity!=entity.GetScene()->GetPrimaryCameraEntity()) ImGui::TextWrapped("Standby. Only the primary camera outputs a view.");
				else if (r.Valid)
				{
					auto live=entity.GetScene()->FindEntityByUUID(UUID(r.Current));
					ImGui::TextDisabled("%s  %.0f%%",live ? live.GetName().c_str() : "Missing",r.Weight*100);
				}
				if (!r.Diagnostic.empty()) ImGui::TextWrapped("%s",r.Diagnostic.c_str());
			}
			if (componentType == ComponentIds::Canvas)
				ImGui::TextDisabled("Screen Space - Overlay");
			else if (componentType == ComponentIds::TextRenderer)
				ImGui::TextDisabled("World-space text rendered by the active camera");
            if (componentType == ComponentIds::Light3D)
                ImGui::TextDisabled("Local +Z direction. Four directional cascades and up to two spot shadows.");
            else if (componentType == ComponentIds::Environment3D)
                ImGui::TextDisabled("Panorama: equirectangular image / HDR. Rotation: degrees.");
            ImGui::PopTextWrapPos();
            {
                ColliderEditMode editMode3D = ColliderEditMode::None;
                if (componentType == ComponentIds::BoxCollider3D) editMode3D = ColliderEditMode::Box3D;
                else if (componentType == ComponentIds::SphereCollider3D) editMode3D = ColliderEditMode::Sphere3D;
                else if (componentType == ComponentIds::CapsuleCollider3D) editMode3D = ColliderEditMode::Capsule3D;
                else if (componentType == ComponentIds::CharacterController3D) editMode3D = ColliderEditMode::Character3D;
                if (editMode3D != ColliderEditMode::None && !targets && shared)
                {
                    const bool editingCollider = shared->GetColliderEdit() == editMode3D;
                    ImGui::BeginDisabled(!shared->ColliderEditingAllowed || !shared->ColliderGizmosEnabled);
                    if (editingCollider)
                        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
                    if (ImGui::Button("Edit Collider", ImVec2(-1.0f, 0.0f)))
                    {
                        if (editingCollider)
                            shared->ClearColliderEdit();
                        else
                        {
                            shared->ColliderEdit = editMode3D;
                            shared->ColliderEditEntity = entity.GetUUID();
                        }
                    }
                    if (editingCollider)
                        ImGui::PopStyleColor();
                    ImGui::EndDisabled();
                }
            }
            if(descriptor.AssetList && !targets) {
                const auto& list=*descriptor.AssetList;
                auto slots=list.Get(entity);
                const bool materialsOpen = ImGui::CollapsingHeader("Materials###MaterialSlots");
                const std::string count = std::to_string(slots.size());
                const ImVec2 countSize = ImGui::CalcTextSize(count.c_str());
                const ImVec2 headerMin = ImGui::GetItemRectMin(), headerMax = ImGui::GetItemRectMax();
                ImGui::GetWindowDrawList()->AddText(ImVec2(headerMax.x - countSize.x - ImGui::GetStyle().FramePadding.x,
                    headerMin.y + (headerMax.y - headerMin.y - countSize.y) * 0.5f),
                    ImGui::GetColorU32(ImGuiCol_TextDisabled), count.c_str());
                if(materialsOpen) {
                bool changed=false;
                const bool bounded=slots.size()>6;
                if(bounded) ImGui::BeginChild("MaterialSlotList",ImVec2(0,6*ImGui::GetFrameHeightWithSpacing()),false);
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(slots.size()),ImGui::GetFrameHeightWithSpacing());
                while(clipper.Step())
                for(int visible=clipper.DisplayStart;visible<clipper.DisplayEnd;++visible) {
                    const size_t i=static_cast<size_t>(visible);
                    ImGui::PushID(int(i));
                    PropertyDescriptor field;
                    field.DisplayName="Element "+std::to_string(i);
                    field.StableName=list.Name;
                    field.AssetReference=AssetPropertyMetadata{{list.Type},false};
                    changed|=DrawRegisteredAssetReference(field,slots[i]);
                    ImGui::PopID();
                }
                if(bounded) ImGui::EndChild();
                const auto action = InspectorUI::ListFooter("MaterialSlotsFooter", slots.size()<4096, !slots.empty(),
                    "Add material slot", "Remove last material slot");
                if(action == InspectorUI::ListAction::Add) { slots.emplace_back(0);changed=true; }
                if(action == InspectorUI::ListAction::Remove) { slots.pop_back();changed=true; }
                if(changed) {list.Set(entity,std::move(slots));onModified();}
                }
            }
            bool sectionOpen=true;
			for (const PropertyDescriptor& property : descriptor.Properties)
			{
				if (&property == enabledProperty) continue;
				if (componentType==ComponentIds::TimelineDirector && property.StableName=="Bindings")
				{
					if (!targets) DrawDirectorBindings(entity,onModified);
					continue;
				}
				if (!targets && componentType==ComponentIds::VirtualCamera)
				{
					const auto& v=entity.ReadComponent<VirtualCamera>();
					auto camera=entity.GetScene()->GetPrimaryCameraEntity();
					bool ortho=camera && camera.ReadComponent<C_Camera>()._Camera.GetProjectionType()==SceneCamera::ProjectionType::Orthographic;
					auto& key=property.StableName;
					if ((key=="Orbit" && (!v.FollowEnabled || ortho)) ||
						((key=="Radius" || key=="Elevation" || key=="Azimuth" || key=="OrbitSpeed") && (!v.Orbit || !v.FollowEnabled || ortho)) ||
						(key=="ShakeFrequency" && v.ShakeAmplitude<=0) ||
						(!v.FollowEnabled && (key=="Follow" || key=="Offset" || key=="Damping" || key=="DeadZone")) ||
						(key=="DeadZone" && !ortho) || (key=="LookAt" && !v.LookAtEnabled) ||
						(ortho && (key=="LookAtEnabled" || key=="LookAt")) ||
						(key=="OrthoSize" && (!v.OverrideLens || !ortho)) ||
						(key=="FovDegrees" && (!v.OverrideLens || ortho))) continue;
					if (key=="OrthoSize" && camera.HasComponent<PixelPerfectCamera2D>() && camera.ReadComponent<PixelPerfectCamera2D>().Enabled)
					{ ImGui::TextWrapped("Pixel Perfect controls orthographic size."); continue; }
				}
                const char* section=nullptr;
                if(componentType==ComponentIds::Environment3D) {
                    if(property.StableName=="ShowSky") section="Sky";
                    else if(property.StableName=="Intensity") section="Lighting";
                    else if(property.StableName=="Exposure") section="Post Processing";
                    else if(property.StableName=="FogEnabled") section="Fog";
                    else if(property.StableName=="OutlineEnabled") section="Outline";
                }
                if(componentType==ComponentIds::UISlider) {
                    if(property.StableName=="Minimum") section="Range";
                    else if(property.StableName=="TrackColor") section="Appearance";
                }
                if(componentType==ComponentIds::BoxCollider3D || componentType==ComponentIds::SphereCollider3D
                    || componentType==ComponentIds::CapsuleCollider3D || componentType==ComponentIds::MeshCollider3D) {
                    if(property.StableName=="Offset") section="Shape";
                    else if(property.StableName=="Density") section="Surface";
                }
                if(componentType==ComponentIds::BoxCollider3D || componentType==ComponentIds::SphereCollider3D
                    || componentType==ComponentIds::CapsuleCollider3D || componentType==ComponentIds::MeshCollider3D
                    || componentType==ComponentIds::CharacterController3D || componentType==ComponentIds::TerrainCollider) {
                    if (property.StableName == "CollisionMask")
                        continue;
                    if (property.StableName == "CollisionLayer")
                    {
                        const uint32_t layerBits = std::get<uint32_t>(property.Get(entity));
                        uint32_t maskBits = 0xFFFFu;
                        const PropertyDescriptor* maskProp = FindRegisteredProperty(componentType, "CollisionMask");
                        if (maskProp)
                            maskBits = std::get<uint32_t>(maskProp->Get(entity));
                        if (ImGui::TreeNodeEx("Advanced Filter", ImGuiTreeNodeFlags_SpanAvailWidth))
                        {
                            if (entity.HasComponent<EntityMetadata>())
                            {
                                const uint8_t entLayer = entity.ReadComponent<EntityMetadata>().Layer;
                                const char* layerName = nullptr;
                                if (shared && shared->Project && entLayer < Physics2DLayerCount)
                                {
                                    const std::string& n = shared->Project->GetSettings().TagsAndLayers.LayerNames[entLayer];
                                    if (!n.empty())
                                        layerName = n.c_str();
                                }
                                ImGui::TextDisabled("Object Layer: %u (%s)",
                                    static_cast<unsigned int>(entLayer), layerName ? layerName : "Unnamed");
                            }
                            ImGui::TextDisabled("Category Bits: 0x%04X", static_cast<unsigned int>(layerBits & 0xFFFFu));
                            ImGui::TextDisabled("Mask Bits: 0x%04X", static_cast<unsigned int>(maskBits & 0xFFFFu));
                            if ((layerBits != 0x0001u || maskBits != 0xFFFFu) && maskProp)
                            {
                                if (ImGui::SmallButton("Reset Legacy Bits"))
                                {
                                    const std::vector<Entity> single{ entity };
                                    const auto& applyTargets = targets ? *targets : single;
                                    std::string err;
                                    bool ok = EditorProperties::SetAll(property, applyTargets, PropertyValue(uint32_t(0x0001u)), err);
                                    ok &= EditorProperties::SetAll(*maskProp, applyTargets, PropertyValue(uint32_t(0xFFFFu)), err);
                                    if (ok) onModified();
                                }
                            }
                            ImGui::TextWrapped("Read-only shape filter data. Collision uses the Object's Layer and Project Settings > Physics 3D Layer Collision Matrix (and must also satisfy legacy Category/Mask bits).");
                            ImGui::TreePop();
                        }
                        continue;
                    }
                }
                if(componentType==ComponentIds::Light3D && property.StableName=="CastShadows") section="Shadows";
                if(section) sectionOpen=ImGui::CollapsingHeader(section,ImGuiTreeNodeFlags_DefaultOpen);
                if(!sectionOpen) continue;
                if(componentType==ComponentIds::Canvas) {
                    const auto& canvas=entity.GetComponent<Canvas>();
                    const bool screen=canvas.ScaleMode==CanvasScaleMode::ScaleWithScreenSize;
                    if(!screen && (property.StableName=="ReferenceResolution" || property.StableName=="MatchWidthOrHeight")) continue;
                    if(screen && property.StableName=="ScaleFactor") continue;
                    if(!canvas.ScaleWithDPI && property.StableName=="ReferenceDPI") continue;
                }
                if(componentType==ComponentIds::Light3D) {
                    const auto& light=entity.GetComponent<Light3D>();
                    if(light.Type==0 && property.StableName=="Range") continue;
                    if(light.Type!=2 && (property.StableName=="InnerAngle" || property.StableName=="OuterAngle")) continue;
                    if((!light.CastShadows || light.Type==1) && property.StableName.find("Shadow")==0) continue;
                    if(light.Type!=0 && property.StableName=="ShadowExtent") continue;
                }
                if(componentType==ComponentIds::Rigidbody3D && property.StableName.find("Freeze")==0) {
                    if(property.StableName!="FreezePositionX") continue;
                    if(ImGui::TreeNode("Constraints")) {
                        for(const char* group:{"Position","Rotation"}) {
                            DrawProperty(std::string("Freeze ")+group);
                            for(int axis=0;axis<3;++axis) {
                                const char* axes[]={"X","Y","Z"};
                                const std::string name=std::string("Freeze")+group+axes[axis];
                                const auto* axisProperty=FindRegisteredProperty(componentType,name.c_str());
                                if(!axisProperty) continue;
                                if(axis) ImGui::SameLine(0,12*InspectorUI::Scale());
                                ImGui::PushID(name.c_str());
                                bool flag=std::get<bool>(axisProperty->Get(entity));
                                bool mixed=false;
                                if(targets) for(Entity target:*targets) if(axisProperty->Get(target)!=PropertyValue(flag)) mixed=true;
                                if(mixed) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue,true);
                                const bool changed=InspectorUI::Checkbox("##Axis",&flag);
                                if(mixed) ImGui::PopItemFlag();
                                ImGui::SameLine(0,3); ImGui::TextUnformatted(axes[axis]);
                                if(changed) {
                                    const std::vector<Entity> single{entity}; std::string error;
                                    if(EditorProperties::SetAll(*axisProperty,targets?*targets:single,PropertyValue(flag),error)) onModified();
                                    else TC_Core_Warn("Could not set constraint: {0}",error);
                                }
                                ImGui::PopID();
                            }
                            ImGui::Columns(1);
                        }
                        ImGui::TreePop();
                    }
                    continue;
                }
				ImGui::PushID(property.StableName.c_str());
                PropertyValue value = property.Get(entity);
                bool mixed=false;
                if(targets) for(Entity target:*targets) if(property.Get(target)!=value) { mixed=true; break; }
                if(mixed) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue,true);
                const bool color = property.Kind == PropertyKind::Vector4 &&
                    (property.StableName.find("Color") != std::string::npos ||
                     property.StableName=="Emission" || property.StableName=="Tint");
                const bool inlineField = !property.AssetReference && (color ||
                    property.Kind == PropertyKind::Bool || property.Kind == PropertyKind::String ||
                    (property.Kind == PropertyKind::UInt64 && componentType==ComponentIds::VirtualCamera && property.EntityReference));
                const std::string caption = componentType==ComponentIds::BoxCollider3D && property.StableName=="Size"
                    ? "Half Size" : InspectorUI::DisplayName(property.DisplayName);
                if (inlineField) DrawProperty(caption);
                int editedAxis = -1;
                auto editVector = [&](auto& item) {
                    using V = std::decay_t<decltype(item)>;
                    unsigned mixedAxes = 0;
                    if (mixed && targets) {
                        for (Entity target : *targets) {
                            const auto other = std::get<V>(property.Get(target));
                            for (int i=0; i<item.length(); ++i)
                                if (item[i] != other[i]) mixedAxes |= 1u << i;
                        }
                    }
                    return InspectorUI::Components<float>(caption.c_str(), glm::value_ptr(item), item.length(),
                        0.1f, nullptr, nullptr, "%.6g", 0, 0, nullptr, &editedAxis, mixedAxes);
                };
                bool changed = false;
				switch (property.Kind)
				{
					case PropertyKind::Bool:
					{
						bool item = std::get<bool>(value);
						changed = InspectorUI::Checkbox("##Value", &item);
						value = item;
						break;
					}
					case PropertyKind::Int32:
					{
						int32_t item = std::get<int32_t>(value);
						const char* const* labels = nullptr;
						int labelCount = 0;
						static const char* textAlignmentLabels[] = {
							"Left", "Center", "Right" };
						static const char* canvasScaleLabels[] = {
							"Constant Pixel Size", "Scale With Screen Size" };
						static const char* layoutDirectionLabels[] = {
							"Horizontal", "Vertical", "Grid" };
						static const char* imageFillMethodLabels[] = {
							"None", "Horizontal", "Vertical", "Radial 360" };
						if ((componentType == ComponentIds::TextRenderer
							|| componentType == ComponentIds::UIText)
							&& property.StableName == "Alignment")
						{
							labels = textAlignmentLabels;
							labelCount = static_cast<int>(std::size(textAlignmentLabels));
						}
						else if (componentType == ComponentIds::UIText && property.StableName == "VerticalAlignment")
						{
							static const char* verticalLabels[] = { "Top", "Middle", "Bottom", "Glyph Midline" };
							labels = verticalLabels;
							labelCount = static_cast<int>(std::size(verticalLabels));
						}
						else if (componentType == ComponentIds::Canvas
							&& property.StableName == "ScaleMode")
						{
							labels = canvasScaleLabels;
							labelCount = static_cast<int>(std::size(canvasScaleLabels));
						}
						else if (componentType == ComponentIds::UILayoutGroup
							&& property.StableName == "Direction")
						{
							labels = layoutDirectionLabels;
							labelCount = static_cast<int>(std::size(layoutDirectionLabels));
						}
						else if (componentType == ComponentIds::UIImage
							&& property.StableName == "FillMethod")
						{
							labels = imageFillMethodLabels;
							labelCount = static_cast<int>(std::size(imageFillMethodLabels));
						}
                        if (componentType == ComponentIds::Rigidbody3D && property.StableName == "Type") {
                            static const char* bodyTypes[]={"Static","Dynamic","Kinematic"};
                            labels=bodyTypes; labelCount=3;
                        }
                        else if (componentType == ComponentIds::Rigidbody3D && property.StableName == "CollisionDetection") {
                            static const char* modes[]={"Discrete","Continuous"};
                            labels=modes; labelCount=2;
                        }
                        else if (componentType == ComponentIds::CapsuleCollider3D && property.StableName == "Direction") {
                            static const char* axes[]={"X Axis","Y Axis","Z Axis"};
                            labels=axes; labelCount=3;
                        }
                        else if (componentType == ComponentIds::Light3D && property.StableName == "Type")
                        {
                            static const char* lightTypes[] = {"Directional", "Point", "Spot"};
                            labels = lightTypes;
                            labelCount = static_cast<int>(std::size(lightTypes));
                        }
                        else if (componentType == ComponentIds::MeshRenderer && property.StableName == "Primitive")
                        {
                            static const char* primitives[] = {"None", "Cube", "Quad", "Sphere", "Capsule", "Cylinder", "Plane"};
                            labels = primitives;
                            labelCount = static_cast<int>(std::size(primitives));
                        }
						if (labels && item >= 0 && item < labelCount)
							changed = InspectorUI::Combo(caption.c_str(), &item,
								labels, labelCount);
						else
							changed = InspectorUI::DragInt(caption.c_str(), &item, 1.0f);
						value = item;
						break;
					}
					case PropertyKind::Int64:
					{
						int64_t item = std::get<int64_t>(value);
						changed = InspectorUI::InputScalar(caption.c_str(),
							ImGuiDataType_S64, &item);
						value = item;
						break;
					}
					case PropertyKind::UInt32:
					{
						uint32_t item = std::get<uint32_t>(value);
						changed = InspectorUI::InputScalar(caption.c_str(),
							ImGuiDataType_U32, &item);
						value = item;
						break;
					}
					case PropertyKind::UInt64:
					{
						uint64_t item = std::get<uint64_t>(value);
						if (componentType==ComponentIds::PlayerInput && property.StableName=="DefaultMap")
                        {
                            auto& manager=AssetManager::Get();
                            const auto handle=entity.ReadComponent<PlayerInputComponent>().Actions;
                            const auto revision=manager.GetAssetImportRevision(handle);
                            static uint64_t last=0, version=0, project=0;
                            static InputActionAsset actions;
                            if (last!=uint64_t(handle) || version!=revision || project!=manager.GetProjectGeneration())
                            {
                                last=handle; version=revision; project=manager.GetProjectGeneration();
                                actions={};
                                if (last) actions.LoadFromFile(manager.ResolvePath(handle));
                            }
                            auto* selected=actions.FindMapById(UUID(item));
                            auto preview=mixed ? "Mixed" : !last ? "Assign Actions first" : !item ?
                                "First map" : selected ? selected->Name.c_str() : "Missing map";
                            if (InspectorUI::BeginCombo(caption.c_str(),preview))
                            {
                                if (ImGui::Selectable("First map",!item)) { item=0; changed=true; }
                                for (const auto& map:actions.Maps)
                                    if (ImGui::Selectable(map.Name.c_str(),uint64_t(map.Id)==item))
                                    { item=map.Id; changed=true; }
                                ImGui::EndCombo();
                            }
                        }
                        else if (componentType==ComponentIds::VirtualCamera && property.EntityReference)
							changed=DrawCinematicEntity(*entity.GetScene(),item);
						else if (property.AssetReference)
						{
							AssetHandle handle(item);
							changed = DrawRegisteredAssetReference(property, handle);
							item = static_cast<uint64_t>(handle);
						}
						else
							changed = InspectorUI::InputScalar(caption.c_str(),
								ImGuiDataType_U64, &item);
						value = item;
						break;
					}
					case PropertyKind::Float:
					{
						float item = std::get<float>(value);
						if (componentType == ComponentIds::UISlider && property.StableName == "Value") {
                            const auto& slider=entity.GetComponent<UISlider>();
                            changed=InspectorUI::SliderFloat(caption.c_str(),&item,slider.Minimum,slider.Maximum);
                        }
                        else if (componentType == ComponentIds::Canvas
							&& property.StableName == "MatchWidthOrHeight")
							changed = InspectorUI::SliderFloat(caption.c_str(),
								&item, 0.0f, 1.0f, "%.2f");
						else
							changed = InspectorUI::DragFloat(caption.c_str(), &item, 0.1f);
						value = item;
						break;
					}
					case PropertyKind::Double:
					{
						double item = std::get<double>(value);
						changed = InspectorUI::InputDouble(caption.c_str(), &item);
						value = item;
						break;
					}
					case PropertyKind::String:
					{
						std::string item = std::get<std::string>(value);
						if (((componentType == ComponentIds::TextRenderer
							|| componentType == ComponentIds::UIText)
							&& property.StableName == "Text")
							|| (componentType == ComponentIds::UILocalization && property.StableName == "Table"))
							changed = DrawBoundedMultilineText("##Value",
								item, ImVec2(-1.0f,
									ImGui::GetTextLineHeight() * 3.5f));
						else
						{
							std::array<char, 4096> buffer{};
							const size_t count = std::min(item.size(), buffer.size() - 1);
							std::copy_n(item.data(), count, buffer.data());
							changed = InspectorUI::InputText("##Value",
								buffer.data(), buffer.size());
							item = std::string(buffer.data());
						}
						value = std::move(item);
						break;
					}
					case PropertyKind::Vector2:
					{
						auto item = std::get<glm::vec2>(value);
						changed = editVector(item);
						value = item;
						break;
					}
					case PropertyKind::Vector3:
					{
						auto item = std::get<glm::vec3>(value);
						changed = editVector(item);
						value = item;
						break;
					}
					case PropertyKind::Vector4:
					{
						auto item = std::get<glm::vec4>(value);
						if (color)
							changed = DrawColorField("##Value",
								glm::value_ptr(item));
						else
							changed = editVector(item);
						value = item;
						break;
					}
				}
                if (inlineField) ImGui::Columns(1);
                if(mixed) ImGui::PopItemFlag();
				if (changed)
				{
					std::string error;
                    const std::vector<Entity> single{entity};
                    const auto& edits=targets?*targets:single;
                    const bool accepted=EditorProperties::SetAll(property,edits,value,error,editedAxis);
                    if(accepted) onModified();
                    if(!accepted)
						TC_Core_Warn("Could not set {0}.{1}: {2}", descriptor.StableName,
							property.StableName, error);
				}
				ImGui::PopID();
			}
			ImGui::EndDisabled();
			ImGui::TreePop();
		}

		if (remove)
		{
			std::string error;
			if (descriptor.Remove(entity, error))
				onModified();
			else
				TC_Core_Warn("Could not remove {0}: {1}", descriptor.StableName, error);
		}
		ImGui::PopID();
	}


}
}
