#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Core/UUID.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <glm/glm.hpp>

namespace TomCat {

	enum class ScriptFieldType : uint8_t
	{
		Bool = 0,
		Int32,
		Int64,
		Float,
		Double,
		String,
		Vector2,
		Vector3,
		Vector4,
		Color,
		Enum,
		Entity,
		AssetRef,
		Event
	};

	inline const char* ScriptFieldTypeToString(ScriptFieldType type)
	{
		switch (type)
		{
			case ScriptFieldType::Bool: return "Bool";
			case ScriptFieldType::Int32: return "Int32";
			case ScriptFieldType::Int64: return "Int64";
			case ScriptFieldType::Float: return "Float";
			case ScriptFieldType::Double: return "Double";
			case ScriptFieldType::String: return "String";
			case ScriptFieldType::Vector2: return "Vector2";
			case ScriptFieldType::Vector3: return "Vector3";
			case ScriptFieldType::Vector4: return "Vector4";
			case ScriptFieldType::Color: return "Color";
			case ScriptFieldType::Enum: return "Enum";
			case ScriptFieldType::Entity: return "Entity";
			case ScriptFieldType::AssetRef: return "AssetRef";
			case ScriptFieldType::Event: return "Event";
		}
		return "Unknown";
	}

	inline bool TryParseScriptFieldType(std::string_view value,
		ScriptFieldType& result)
	{
		if (value == "Bool") result = ScriptFieldType::Bool;
		else if (value == "Int32") result = ScriptFieldType::Int32;
		else if (value == "Int64") result = ScriptFieldType::Int64;
		else if (value == "Float") result = ScriptFieldType::Float;
		else if (value == "Double") result = ScriptFieldType::Double;
		else if (value == "String") result = ScriptFieldType::String;
		else if (value == "Vector2") result = ScriptFieldType::Vector2;
		else if (value == "Vector3") result = ScriptFieldType::Vector3;
		else if (value == "Vector4") result = ScriptFieldType::Vector4;
		else if (value == "Color") result = ScriptFieldType::Color;
		else if (value == "Enum") result = ScriptFieldType::Enum;
		else if (value == "Entity") result = ScriptFieldType::Entity;
		else if (value == "AssetRef") result = ScriptFieldType::AssetRef;
		else if (value == "Event") result = ScriptFieldType::Event;
		else return false;
		return true;
	}

	// Field.Type discriminates shared representations: Vector4/Color use
	// glm::vec4, Enum uses int64_t, and Entity/AssetRef use uint64_t.
	using ScriptFieldValue = std::variant<
		bool,
		int32_t,
		int64_t,
		float,
		double,
		std::string,
		glm::vec2,
		glm::vec3,
		glm::vec4,
		uint64_t>;

	inline ScriptFieldValue DefaultScriptFieldValue(ScriptFieldType type)
	{
		switch (type)
		{
			case ScriptFieldType::Bool: return false;
			case ScriptFieldType::Int32: return int32_t{ 0 };
			case ScriptFieldType::Int64:
			case ScriptFieldType::Enum: return int64_t{ 0 };
			case ScriptFieldType::Float: return 0.0f;
			case ScriptFieldType::Double: return 0.0;
			case ScriptFieldType::String: return std::string{};
			case ScriptFieldType::Vector2: return glm::vec2{ 0.0f };
			case ScriptFieldType::Vector3: return glm::vec3{ 0.0f };
			case ScriptFieldType::Vector4:
			case ScriptFieldType::Color: return glm::vec4{ 0.0f };
			case ScriptFieldType::Entity:
			case ScriptFieldType::AssetRef: return uint64_t{ 0 };
			// Event fields carry listeners in CSharpScriptEntry.Events;
			// the scalar slot stays an unused placeholder.
			case ScriptFieldType::Event: return false;
		}
		return false;
	}

	inline bool IsScriptFieldValueCompatible(ScriptFieldType type,
		const ScriptFieldValue& value)
	{
		switch (type)
		{
			case ScriptFieldType::Bool: return std::holds_alternative<bool>(value);
			case ScriptFieldType::Int32: return std::holds_alternative<int32_t>(value);
			case ScriptFieldType::Int64:
			case ScriptFieldType::Enum: return std::holds_alternative<int64_t>(value);
			case ScriptFieldType::Float: return std::holds_alternative<float>(value);
			case ScriptFieldType::Double: return std::holds_alternative<double>(value);
			case ScriptFieldType::String: return std::holds_alternative<std::string>(value);
			case ScriptFieldType::Vector2: return std::holds_alternative<glm::vec2>(value);
			case ScriptFieldType::Vector3: return std::holds_alternative<glm::vec3>(value);
			case ScriptFieldType::Vector4:
			case ScriptFieldType::Color: return std::holds_alternative<glm::vec4>(value);
			case ScriptFieldType::Entity:
			case ScriptFieldType::AssetRef: return std::holds_alternative<uint64_t>(value);
			case ScriptFieldType::Event: return std::holds_alternative<bool>(value);
		}
		return false;
	}

	struct ScriptField
	{
		// ScriptGenerator emits a stable 128-bit identifier as 32 lowercase hex
		// characters. Text avoids platform GUID byte-order ambiguity.
		std::string FieldID;
		std::string Name;
		ScriptFieldType Type = ScriptFieldType::Bool;
		// Managed field type retained for typed asset references such as
		// TomCat.SceneAsset and TomCat.PrefabAsset. Empty preserves legacy/orphan
		// fields whose metadata is unavailable.
		std::string TypeName;
		ScriptFieldValue Value = false;

		ScriptField() = default;
		ScriptField(std::string fieldID, std::string name, ScriptFieldType type,
			ScriptFieldValue value, std::string typeName = {})
			: FieldID(std::move(fieldID)), Name(std::move(name)), Type(type),
			  TypeName(std::move(typeName)), Value(std::move(value))
		{
		}
	};

	// Ordered storage preserves manifest/Inspector order and keeps orphaned
	// fields in place when current managed metadata no longer contains them.
	using ScriptFieldMap = std::vector<ScriptField>;

	// Persistent, authoring-time listener for a script event field. The
	// attachment identity is the exact C# component instance; ScriptAsset is
	// retained so a stale listener can never call another script.
	struct ScriptEventListener
	{
		bool Enabled = true;
		UUID TargetEntity{ 0 };
		UUID TargetAttachmentID{ 0 };
		AssetHandle ScriptAsset{ 0 };
		std::string MethodName;
	};

	// Authoring payload of one SerializableEvent script field. FieldID ties
	// the listener list to its Event-typed ScriptField in the same entry.
	struct ScriptEvent
	{
		std::string FieldID;
		std::string Name;
		std::vector<ScriptEventListener> Listeners;
	};

}
