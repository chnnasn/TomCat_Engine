#include "tcpch.h"
#include "TomCat/Renderer/Model.h"
#include "ScriptGlue.h"
#include "ScriptGlueInternal.h"

#include "ScriptEngine.h"
#include "ScriptDiagnosticSink.h"
#include "TomCat/Audio/AudioEngine.h"
#include "TomCat/Audio/AudioSceneRuntime.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Core/Application.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/Core/Input.h"
#include "TomCat/Core/Log.h"
#include "TomCat/Math/Math.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/SceneManager.h"
#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Scene/SpriteAnimation.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Save/SaveDataStore.h"
#include "TomCat/Utils/PathUtils.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>

#include <glm/gtc/type_ptr.hpp>

namespace TomCat::Scripting {

	namespace detail {

		const PropertyDescriptor* FindProperty(const ComponentDescriptor& component,
			uint64_t propertyId)
		{
			for (const PropertyDescriptor& property : component.Properties)
			{
				if (static_cast<uint64_t>(property.PropertyId) == propertyId)
					return &property;
			}
			return nullptr;
		}

		bool WriteNativeProperty(PropertyKind kind, const PropertyValue& source,
			NativePropertyValueV1& output)
		{
			output = {};
			switch (kind)
			{
				case PropertyKind::Bool:
					output.Kind = static_cast<uint32_t>(NativePropertyKindV1::Bool);
					output.Integer = std::get<bool>(source) ? 1 : 0;
					return true;
				case PropertyKind::Int32:
					output.Kind = static_cast<uint32_t>(NativePropertyKindV1::Int32);
					output.Integer = std::get<int32_t>(source);
					return true;
				case PropertyKind::Int64:
					output.Kind = static_cast<uint32_t>(NativePropertyKindV1::Int64);
					output.Integer = std::get<int64_t>(source);
					return true;
				case PropertyKind::UInt32:
					output.Kind = static_cast<uint32_t>(NativePropertyKindV1::UInt32);
					output.Integer = static_cast<int64_t>(std::get<uint32_t>(source));
					return true;
				case PropertyKind::UInt64:
				{
					output.Kind = static_cast<uint32_t>(NativePropertyKindV1::UInt64);
					const uint64_t value = std::get<uint64_t>(source);
					std::memcpy(&output.Integer, &value, sizeof(value));
					return true;
				}
				case PropertyKind::Float:
					output.Kind = static_cast<uint32_t>(NativePropertyKindV1::Float);
					output.Number = std::get<float>(source);
					return true;
				case PropertyKind::Double:
					output.Kind = static_cast<uint32_t>(NativePropertyKindV1::Double);
					output.Number = std::get<double>(source);
					return true;
				case PropertyKind::Vector2:
				{
					output.Kind = static_cast<uint32_t>(NativePropertyKindV1::Vector2);
					const glm::vec2 value = std::get<glm::vec2>(source);
					output.Vector = { value.x, value.y, 0.0f, 0.0f };
					return true;
				}
				case PropertyKind::Vector3:
				{
					output.Kind = static_cast<uint32_t>(NativePropertyKindV1::Vector3);
					const glm::vec3 value = std::get<glm::vec3>(source);
					output.Vector = { value.x, value.y, value.z, 0.0f };
					return true;
				}
				case PropertyKind::Vector4:
				{
					output.Kind = static_cast<uint32_t>(NativePropertyKindV1::Vector4);
					const glm::vec4 value = std::get<glm::vec4>(source);
					output.Vector = { value.x, value.y, value.z, value.w };
					return true;
				}
				case PropertyKind::String:
					return false;
			}
			return false;
		}

		namespace {

		bool ReadNativeProperty(PropertyKind kind, const NativePropertyValueV1& source,
			PropertyValue& output)
		{
			if (source.Reserved != 0)
				return false;
			switch (kind)
			{
				case PropertyKind::Bool:
					if (source.Kind != static_cast<uint32_t>(NativePropertyKindV1::Bool)
						|| (source.Integer != 0 && source.Integer != 1)) return false;
					output = source.Integer != 0;
					return true;
				case PropertyKind::Int32:
					if (source.Kind != static_cast<uint32_t>(NativePropertyKindV1::Int32)
						|| source.Integer < std::numeric_limits<int32_t>::min()
						|| source.Integer > std::numeric_limits<int32_t>::max()) return false;
					output = static_cast<int32_t>(source.Integer);
					return true;
				case PropertyKind::Int64:
					if (source.Kind != static_cast<uint32_t>(NativePropertyKindV1::Int64))
						return false;
					output = source.Integer;
					return true;
				case PropertyKind::UInt32:
					if (source.Kind != static_cast<uint32_t>(NativePropertyKindV1::UInt32)
						|| source.Integer < 0
						|| static_cast<uint64_t>(source.Integer)
							> std::numeric_limits<uint32_t>::max()) return false;
					output = static_cast<uint32_t>(source.Integer);
					return true;
				case PropertyKind::UInt64:
				{
					if (source.Kind != static_cast<uint32_t>(NativePropertyKindV1::UInt64))
						return false;
					uint64_t value = 0;
					std::memcpy(&value, &source.Integer, sizeof(value));
					output = value;
					return true;
				}
				case PropertyKind::Float:
					if (source.Kind != static_cast<uint32_t>(NativePropertyKindV1::Float)
						|| !std::isfinite(source.Number)
						|| source.Number < -std::numeric_limits<float>::max()
						|| source.Number > std::numeric_limits<float>::max()) return false;
					output = static_cast<float>(source.Number);
					return true;
				case PropertyKind::Double:
					if (source.Kind != static_cast<uint32_t>(NativePropertyKindV1::Double)
						|| !std::isfinite(source.Number)) return false;
					output = source.Number;
					return true;
				case PropertyKind::Vector2:
					if (source.Kind != static_cast<uint32_t>(NativePropertyKindV1::Vector2))
						return false;
					output = glm::vec2(source.Vector.X, source.Vector.Y);
					return true;
				case PropertyKind::Vector3:
					if (source.Kind != static_cast<uint32_t>(NativePropertyKindV1::Vector3))
						return false;
					output = glm::vec3(source.Vector.X, source.Vector.Y, source.Vector.Z);
					return true;
				case PropertyKind::Vector4:
					if (source.Kind != static_cast<uint32_t>(NativePropertyKindV1::Vector4))
						return false;
					output = glm::vec4(source.Vector.X, source.Vector.Y, source.Vector.Z,
						source.Vector.W);
					return true;
				case PropertyKind::String:
					return false;
			}
			return false;
		}

		}

		const ComponentDescriptor* FindScriptComponent(uint64_t typeId)
		{
			const ComponentDescriptor* descriptor =
				ComponentRegistry::Get().Find(UUID(typeId));
			return descriptor && descriptor->ScriptAccessible ? descriptor : nullptr;
		}

		namespace {

		int32_t ComponentHasCallback(EntityHandleV1 handle, uint64_t typeId) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				const ComponentDescriptor* descriptor = FindScriptComponent(typeId);
				if (!descriptor) return Code(ScriptStatus::InvalidArgument);
				bool present = false;
				return ScriptEngine::Get().GetProjectedRegisteredComponentPresence(
					handle, typeId, present) ? (present ? 1 : 0)
					: Code(ScriptStatus::NotFound);
			});
		}

		int32_t ComponentAddCallback(EntityHandleV1 handle, uint64_t typeId) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				const ComponentDescriptor* descriptor = FindScriptComponent(typeId);
				if (!descriptor)
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument,
						"Registered component type is unavailable");
				return ScriptEngine::Get().QueueAddRegisteredComponent(handle, typeId)
					? Code(ScriptStatus::Success)
					: RejectDeferredMutation(handle, ScriptStatus::InvalidState,
						"Registered component could not be added");
			});
		}

		int32_t ComponentRemoveCallback(EntityHandleV1 handle, uint64_t typeId) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				const ComponentDescriptor* descriptor = FindScriptComponent(typeId);
				if (!descriptor)
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument,
						"Registered component type is unavailable");
				if (!descriptor->Removable)
					return RejectDeferredMutation(handle, ScriptStatus::InvalidState,
						"Registered component is not removable");
				return ScriptEngine::Get().QueueRemoveRegisteredComponent(handle, typeId)
					? Code(ScriptStatus::Success)
					: RejectDeferredMutation(handle, ScriptStatus::InvalidState,
						"Registered component could not be removed");
			});
		}

		bool TryTranslateLegacyUnifiedProperty(Entity entity, uint64_t& typeId, uint64_t& propertyId,
			bool& isGravityScale2D)
		{
			isGravityScale2D = false;
			namespace AP = ComponentIds::AnimatorProperties;
			namespace PP = ComponentIds::ParticleSystemProperties;
			if (typeId == ComponentIds::Animator3D && !entity.HasComponent<Animator3DComponent>()
				&& entity.HasComponent<AnimatorComponent>()
				&& entity.GetComponent<AnimatorComponent>().BindingKind == AnimatorTargetKind::Skeletal)
			{
				typeId = ComponentIds::Animator;
				switch (propertyId)
				{
					case 2200: propertyId = AP::Enabled; return true;
					case 2203: propertyId = AP::AlwaysUpdate; return true;
					case 2204: propertyId = AP::Speed; return true;
					case 2205: propertyId = AP::BlendDuration; return true;
					case 2206: propertyId = AP::DefaultMotionAsset; return true;
					case 2207: propertyId = AP::DefaultMotionName; return true;
					default: return false;
				}
			}
			if (typeId == ComponentIds::ParticleSystem3D && !entity.HasComponent<ParticleSystem3D>()
				&& entity.HasComponent<ParticleSystemComponent>()
				&& entity.GetComponent<ParticleSystemComponent>().Config.Dimension == ParticleDimension::XYZ)
			{
				typeId = ComponentIds::ParticleSystem;
				switch (propertyId)
				{
					case 2000: propertyId = PP::Enabled; return true;
					case 2001: propertyId = PP::EmissionEnabled; return true;
					case 2003: propertyId = PP::Additive; return true;
					case 2004: propertyId = PP::Shape3D; return true;
					case 2006: propertyId = PP::BurstCount; return true;
					case 2007: propertyId = PP::Capacity; return true;
					case 2008: propertyId = PP::TextureSheetColumns; return true;
					case 2009: propertyId = PP::TextureSheetRows; return true;
					case 2010: propertyId = PP::EmissionRate; return true;
					case 2011: propertyId = PP::Lifetime; return true;
					case 2012: propertyId = PP::StartSpeed; return true;
					case 2013: propertyId = PP::EndSpeedFactor; return true;
					case 2014: propertyId = PP::Drag; return true;
					case 2015: propertyId = PP::ShapeRadius; return true;
					case 2016: propertyId = PP::ConeAngle; return true;
					case 2017: propertyId = PP::StartSize; return true;
					case 2018: propertyId = PP::EndSize; return true;
					case 2019: propertyId = PP::Stretch; return true;
					case 2020: propertyId = PP::Gravity; return true;
					case 2021: propertyId = PP::StartColor; return true;
					case 2022: propertyId = PP::EndColor; return true;
					case 2023: propertyId = PP::TextureAsset; return true;
					case 2024: propertyId = PP::MeshAsset; return true;
					case 2026: propertyId = PP::Loop; return true;
					case 2027: propertyId = PP::Duration; return true;
					case 2028: propertyId = PP::SpeedVariance; return true;
					case 2029: propertyId = PP::LifetimeVariance; return true;
					case 2030: propertyId = PP::SizeVariance; return true;
					case 2031: propertyId = PP::AngularVelocity; return true;
					default: return false;
				}
			}
			if (typeId == ComponentIds::ParticleSystem2D && !entity.HasComponent<ParticleSystem2D>()
				&& entity.HasComponent<ParticleSystemComponent>()
				&& entity.GetComponent<ParticleSystemComponent>().Config.Dimension == ParticleDimension::XY)
			{
				typeId = ComponentIds::ParticleSystem;
				switch (propertyId)
				{
					case ComponentIds::ParticleSystem2DProperties::Enabled: propertyId = PP::Enabled; return true;
					case ComponentIds::ParticleSystem2DProperties::PlayOnStart: propertyId = PP::PlayOnStart; return true;
					case ComponentIds::ParticleSystem2DProperties::Loop: propertyId = PP::Loop; return true;
					case ComponentIds::ParticleSystem2DProperties::Duration: propertyId = PP::Duration; return true;
					case ComponentIds::ParticleSystem2DProperties::EmissionRate: propertyId = PP::EmissionRate; return true;
					case ComponentIds::ParticleSystem2DProperties::MaxParticles: propertyId = PP::Capacity; return true;
					case ComponentIds::ParticleSystem2DProperties::StartLifetime: propertyId = PP::Lifetime; return true;
					case ComponentIds::ParticleSystem2DProperties::StartSpeed: propertyId = PP::StartSpeed; return true;
					case ComponentIds::ParticleSystem2DProperties::StartSize: propertyId = PP::StartSize; return true;
					case ComponentIds::ParticleSystem2DProperties::EndSize: propertyId = PP::EndSize; return true;
					case ComponentIds::ParticleSystem2DProperties::GravityScale: isGravityScale2D = true; return true;
					case ComponentIds::ParticleSystem2DProperties::Direction: propertyId = PP::DirectionXY; return true;
					case ComponentIds::ParticleSystem2DProperties::SpreadDegrees: propertyId = PP::SpreadDegrees; return true;
					case ComponentIds::ParticleSystem2DProperties::StartColor: propertyId = PP::StartColor; return true;
					case ComponentIds::ParticleSystem2DProperties::EndColor: propertyId = PP::EndColor; return true;
					case ComponentIds::ParticleSystem2DProperties::Sprite: propertyId = PP::SpriteAsset; return true;
					case ComponentIds::ParticleSystem2DProperties::SortingLayer: propertyId = PP::SortingLayer; return true;
					case ComponentIds::ParticleSystem2DProperties::OrderInLayer: propertyId = PP::OrderInLayer; return true;
					case ComponentIds::ParticleSystem2DProperties::Seed: propertyId = PP::Seed; return true;
					default: return false;
				}
			}
			return false;
		}

		bool IsLegacyUnifiedTranslatableType(uint64_t typeId) noexcept
		{
			return typeId == ComponentIds::Animator3D
				|| typeId == ComponentIds::ParticleSystem3D
				|| typeId == ComponentIds::ParticleSystem2D;
		}

		int32_t ComponentGetPropertyCallback(EntityHandleV1 handle, uint64_t typeId,
			uint64_t propertyId, NativePropertyValueV1* value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!value) return Code(ScriptStatus::InvalidArgument);
				bool isGravityScale2D = false;
				if (IsLegacyUnifiedTranslatableType(typeId))
				{
					Entity resolvedEarly = ScriptEngine::Get().ResolveEntity(handle);
					if (resolvedEarly && TryTranslateLegacyUnifiedProperty(resolvedEarly, typeId, propertyId, isGravityScale2D))
					{
						if (isGravityScale2D)
						{
							propertyId = ComponentIds::ParticleSystemProperties::Gravity;
						}
					}
				}
				const ComponentDescriptor* descriptor = FindScriptComponent(typeId);
				if (!descriptor) return Code(ScriptStatus::InvalidArgument);
				const PropertyDescriptor* property = FindProperty(*descriptor, propertyId);
				if (!property) return Code(ScriptStatus::InvalidArgument);
				bool present = false;
				if (!ScriptEngine::Get().GetProjectedRegisteredComponentPresence(
					handle, typeId, present) || !present)
					return Code(ScriptStatus::NotFound);
				NativePropertyValueV1 projected{};
				bool useDefault = false;
				if (ScriptEngine::Get().TryGetProjectedRegisteredComponentProperty(
					handle, typeId, propertyId, projected, useDefault))
				{
					if (isGravityScale2D)
					{
						PropertyValue grav;
						if (ReadNativeProperty(PropertyKind::Vector3, projected, grav))
						{
							const float scale = std::get<glm::vec3>(grav).y / -9.81f;
							return WriteNativeProperty(PropertyKind::Float, PropertyValue(scale), *value)
								? Code(ScriptStatus::Success) : Code(ScriptStatus::Unavailable);
						}
					}
					*value = projected;
					return Code(ScriptStatus::Success);
				}
				if (useDefault)
				{
					if (isGravityScale2D)
					{
						return WriteNativeProperty(PropertyKind::Float, PropertyValue(1.0f), *value)
							? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidState);
					}
					return property->DefaultValue
						&& WriteNativeProperty(property->Kind,
							*property->DefaultValue, *value)
						? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidState);
				}
				Entity entity = Resolve(handle);
				if (!entity || !descriptor->Has(entity)) return Code(ScriptStatus::NotFound);
				if (isGravityScale2D)
				{
					const PropertyValue grav = property->Get(entity);
					const float scale = std::get<glm::vec3>(grav).y / -9.81f;
					return WriteNativeProperty(PropertyKind::Float, PropertyValue(scale), *value)
						? Code(ScriptStatus::Success) : Code(ScriptStatus::Unavailable);
				}
				return WriteNativeProperty(property->Kind, property->Get(entity), *value)
					? Code(ScriptStatus::Success) : Code(ScriptStatus::Unavailable);
			});
		}

		}

		int32_t ComponentSetPropertyCallback(EntityHandleV1 handle, uint64_t typeId,
			uint64_t propertyId, NativePropertyValueV1 value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (IsLegacyUnifiedTranslatableType(typeId))
				{
					Entity resolvedEarly = ScriptEngine::Get().ResolveEntity(handle);
					bool isGravityScale2D = false;
					if (resolvedEarly && TryTranslateLegacyUnifiedProperty(resolvedEarly, typeId, propertyId, isGravityScale2D))
					{
						if (isGravityScale2D)
						{
							PropertyValue decodedScale;
							if (!ReadNativeProperty(PropertyKind::Float, value, decodedScale))
								return RejectDeferredMutation(handle, ScriptStatus::InvalidArgument,
									"GravityScale value is invalid");
							const float s = std::get<float>(decodedScale);
							if (!std::isfinite(s))
								return RejectDeferredMutation(handle, ScriptStatus::InvalidArgument,
									"GravityScale must be finite");
							propertyId = ComponentIds::ParticleSystemProperties::Gravity;
							WriteNativeProperty(PropertyKind::Vector3,
								PropertyValue(glm::vec3(0.0f, -9.81f * s, 0.0f)), value);
						}
					}
				}
				const ComponentDescriptor* descriptor = FindScriptComponent(typeId);
				if (!descriptor)
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument,
						"Registered component type is unavailable");
				const PropertyDescriptor* property = FindProperty(*descriptor, propertyId);
				if (!property)
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument,
						"Registered component property is unavailable");
				PropertyValue decoded;
				if (!ReadNativeProperty(property->Kind, value, decoded))
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument,
						"Registered component property value is invalid");
				if (!ApplyComponentPropertyImmediately)
				{
					bool present = false;
					if (!ScriptEngine::Get().GetProjectedRegisteredComponentPresence(
						handle, typeId, present) || !present)
						return RejectDeferredMutation(handle,
							ScriptStatus::NotFound,
							"Registered component property target is unavailable");
					return ScriptEngine::Get().QueueSetRegisteredComponentProperty(
						handle, typeId, propertyId, value)
						? Code(ScriptStatus::Success)
						: RejectDeferredMutation(handle, ScriptStatus::InvalidState,
							"Registered component property could not be queued");
				}
				Entity entity = ScriptEngine::Get().ResolveEntity(handle);
				if (!entity || !descriptor->Has(entity))
					return Code(ScriptStatus::NotFound);
				std::string error;
				if (!property->Set(entity, decoded, error))
					return Code(ScriptStatus::InvalidArgument);
				if (Scene* scene = ScriptEngine::Get().ResolveScene(handle))
					scene->InvalidatePhysics3DSync();
				return Code(ScriptStatus::Success);
			});
		}

		NativeComponentApiV1 BuildComponentApiV1()
		{
			NativeComponentApiV1 api;
			api.Has = &ComponentHasCallback;
			api.Add = &ComponentAddCallback;
			api.Remove = &ComponentRemoveCallback;
			api.GetProperty = &ComponentGetPropertyCallback;
			api.SetProperty = &ComponentSetPropertyCallback;
			return api;
		}

		namespace {

		int32_t ComponentStringGetPropertyCallback(EntityHandleV1 handle,
			uint64_t typeId, uint64_t propertyId, uint8_t* buffer,
			uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!required) return Code(ScriptStatus::InvalidArgument);
				*required = 0;
				const ComponentDescriptor* descriptor = FindScriptComponent(typeId);
				if (!descriptor) return Code(ScriptStatus::InvalidArgument);
				const PropertyDescriptor* property = FindProperty(*descriptor, propertyId);
				if (!property || property->Kind != PropertyKind::String)
					return Code(ScriptStatus::InvalidArgument);
				bool present = false;
				if (!ScriptEngine::Get().GetProjectedRegisteredComponentPresence(
					handle, typeId, present) || !present)
					return Code(ScriptStatus::NotFound);
				std::string projected;
				bool useDefault = false;
				if (ScriptEngine::Get()
					.TryGetProjectedRegisteredComponentStringProperty(
						handle, typeId, propertyId, projected, useDefault))
				{
					if (projected.size() > ComponentStringMaximumBytesV1
						|| !IsValidUtf8(projected))
						return Code(ScriptStatus::InvalidState);
					return WriteUtf8(projected, buffer, capacity, required);
				}
				if (useDefault)
				{
					if (!property->DefaultValue)
						return Code(ScriptStatus::InvalidState);
					const std::string* text = std::get_if<std::string>(
						&*property->DefaultValue);
					if (!text || text->size() > ComponentStringMaximumBytesV1
						|| !IsValidUtf8(*text))
						return Code(ScriptStatus::InvalidState);
					return WriteUtf8(*text, buffer, capacity, required);
				}
				Entity entity = Resolve(handle);
				if (!entity || !descriptor->Has(entity))
					return Code(ScriptStatus::NotFound);
				const PropertyValue value = property->Get(entity);
				const std::string* text = std::get_if<std::string>(&value);
				if (!text || text->size() > ComponentStringMaximumBytesV1
					|| !IsValidUtf8(*text))
					return Code(ScriptStatus::InvalidState);
				return WriteUtf8(*text, buffer, capacity, required);
			});
		}

		}

		int32_t ComponentStringSetPropertyCallback(EntityHandleV1 handle,
			uint64_t typeId, uint64_t propertyId, NativeUtf8View value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				const ComponentDescriptor* descriptor = FindScriptComponent(typeId);
				if (!descriptor)
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument,
						"Registered component type is unavailable");
				const PropertyDescriptor* property = FindProperty(*descriptor, propertyId);
				if (!property || property->Kind != PropertyKind::String
					|| value.Length > ComponentStringMaximumBytesV1)
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument,
						"Registered string property is unavailable or too large");
				std::string decoded;
				if (!ReadUtf8(value, decoded))
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument,
						"Registered string property is invalid UTF-8");
				if (!ApplyComponentPropertyImmediately)
				{
					bool present = false;
					if (!ScriptEngine::Get().GetProjectedRegisteredComponentPresence(
						handle, typeId, present) || !present)
						return RejectDeferredMutation(handle,
							ScriptStatus::NotFound,
							"Registered string property target is unavailable");
					return ScriptEngine::Get().QueueSetRegisteredComponentStringProperty(
						handle, typeId, propertyId, std::move(decoded))
						? Code(ScriptStatus::Success)
						: RejectDeferredMutation(handle, ScriptStatus::InvalidState,
							"Registered string property could not be queued");
				}
				Entity entity = ScriptEngine::Get().ResolveEntity(handle);
				if (!entity || !descriptor->Has(entity))
					return Code(ScriptStatus::NotFound);
				std::string error;
				return property->Set(entity, PropertyValue(std::move(decoded)), error)
					? Code(ScriptStatus::Success)
					: Code(ScriptStatus::InvalidArgument);
			});
		}

		NativeComponentStringApiV1 BuildComponentStringApiV1()
		{
			NativeComponentStringApiV1 api;
			api.GetProperty = &ComponentStringGetPropertyCallback;
			api.SetProperty = &ComponentStringSetPropertyCallback;
			return api;
		}

		namespace {

		NativeUtf8View BorrowComponentSchemaString(const std::string& value)
		{
			return {
				reinterpret_cast<const uint8_t*>(value.data()),
				static_cast<uint64_t>(value.size())
			};
		}

		uint32_t ToNativeSchemaPropertyKind(PropertyKind kind)
		{
			switch (kind)
			{
				case PropertyKind::Bool:
					return static_cast<uint32_t>(NativePropertyKindV1::Bool);
				case PropertyKind::Int32:
					return static_cast<uint32_t>(NativePropertyKindV1::Int32);
				case PropertyKind::Int64:
					return static_cast<uint32_t>(NativePropertyKindV1::Int64);
				case PropertyKind::UInt32:
					return static_cast<uint32_t>(NativePropertyKindV1::UInt32);
				case PropertyKind::UInt64:
					return static_cast<uint32_t>(NativePropertyKindV1::UInt64);
				case PropertyKind::Float:
					return static_cast<uint32_t>(NativePropertyKindV1::Float);
				case PropertyKind::Double:
					return static_cast<uint32_t>(NativePropertyKindV1::Double);
				case PropertyKind::String:
					return static_cast<uint32_t>(NativePropertyKindV1::String);
				case PropertyKind::Vector2:
					return static_cast<uint32_t>(NativePropertyKindV1::Vector2);
				case PropertyKind::Vector3:
					return static_cast<uint32_t>(NativePropertyKindV1::Vector3);
				case PropertyKind::Vector4:
					return static_cast<uint32_t>(NativePropertyKindV1::Vector4);
			}
			return 0;
		}

		int32_t ComponentSchemaGetComponentCountCallback(uint32_t* count) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!count) return Code(ScriptStatus::InvalidArgument);
				const size_t size = ComponentRegistry::Get().GetDescriptors().size();
				if (size > std::numeric_limits<uint32_t>::max())
					return Code(ScriptStatus::Unavailable);
				*count = static_cast<uint32_t>(size);
				return Code(ScriptStatus::Success);
			});
		}

		int32_t ComponentSchemaGetComponentCallback(uint32_t index,
			NativeComponentSchemaInfoV1* component) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!component) return Code(ScriptStatus::InvalidArgument);
				const std::span<const ComponentDescriptor> descriptors =
					ComponentRegistry::Get().GetDescriptors();
				if (index >= descriptors.size()) return Code(ScriptStatus::NotFound);
				const ComponentDescriptor& descriptor = descriptors[index];
				*component = {};
				component->TypeId = static_cast<uint64_t>(descriptor.TypeId);
				component->ProviderId = static_cast<uint64_t>(descriptor.ProviderId);
				component->SchemaVersion = descriptor.SchemaVersion;
				if (descriptor.Properties.size()
					> std::numeric_limits<uint32_t>::max())
					return Code(ScriptStatus::Unavailable);
				component->PropertyCount =
					static_cast<uint32_t>(descriptor.Properties.size());
				if (descriptor.ScriptAccessible)
					component->Flags |= static_cast<uint32_t>(
						NativeComponentSchemaFlagsV1::ScriptAccessible);
				if (descriptor.InspectorVisible)
					component->Flags |= static_cast<uint32_t>(
						NativeComponentSchemaFlagsV1::InspectorVisible);
				component->StableName =
					BorrowComponentSchemaString(descriptor.StableName);
				component->DisplayName =
					BorrowComponentSchemaString(descriptor.DisplayName);
				return Code(ScriptStatus::Success);
			});
		}

		int32_t ComponentSchemaGetPropertyCountCallback(uint64_t componentTypeId,
			uint32_t* count) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!count) return Code(ScriptStatus::InvalidArgument);
				const ComponentDescriptor* descriptor =
					ComponentRegistry::Get().Find(UUID(componentTypeId));
				if (!descriptor) return Code(ScriptStatus::NotFound);
				if (descriptor->Properties.size()
					> std::numeric_limits<uint32_t>::max())
					return Code(ScriptStatus::Unavailable);
				*count = static_cast<uint32_t>(descriptor->Properties.size());
				return Code(ScriptStatus::Success);
			});
		}

		int32_t ComponentSchemaGetPropertyCallback(uint64_t componentTypeId,
			uint32_t index, NativeComponentPropertySchemaInfoV1* property) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!property) return Code(ScriptStatus::InvalidArgument);
				const ComponentDescriptor* descriptor =
					ComponentRegistry::Get().Find(UUID(componentTypeId));
				if (!descriptor) return Code(ScriptStatus::NotFound);
				if (index >= descriptor->Properties.size())
					return Code(ScriptStatus::NotFound);
				const PropertyDescriptor& descriptorProperty =
					descriptor->Properties[index];
				*property = {};
				property->ComponentTypeId = componentTypeId;
				property->PropertyId =
					static_cast<uint64_t>(descriptorProperty.PropertyId);
				property->Kind = ToNativeSchemaPropertyKind(
					descriptorProperty.Kind);
				if (descriptorProperty.AssetReference)
					property->Flags |= static_cast<uint32_t>(
						NativeComponentPropertyFlagsV1::AssetReference);
				if (descriptorProperty.EntityReference)
					property->Flags |= static_cast<uint32_t>(
						NativeComponentPropertyFlagsV1::EntityReference);
				property->StableName =
					BorrowComponentSchemaString(descriptorProperty.StableName);
				property->DisplayName =
					BorrowComponentSchemaString(descriptorProperty.DisplayName);
				return property->Kind != 0 ? Code(ScriptStatus::Success)
					: Code(ScriptStatus::Unavailable);
			});
		}

		}

		NativeComponentSchemaApiV1 BuildComponentSchemaApiV1()
		{
			NativeComponentSchemaApiV1 api;
			api.GetComponentCount = &ComponentSchemaGetComponentCountCallback;
			api.GetComponent = &ComponentSchemaGetComponentCallback;
			api.GetPropertyCount = &ComponentSchemaGetPropertyCountCallback;
			api.GetProperty = &ComponentSchemaGetPropertyCallback;
			return api;
		}

	}

}
