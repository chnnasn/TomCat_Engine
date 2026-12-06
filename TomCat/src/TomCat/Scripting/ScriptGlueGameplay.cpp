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

		namespace {

		std::vector<Entity> CollectSceneEntities(Scene& scene)
		{
			std::vector<Entity> result;
			std::vector<UUID> pending = scene.GetRootEntityUUIDs();
			while (!pending.empty())
			{
				const UUID id = pending.back();
				pending.pop_back();
				Entity entity = scene.FindEntityByUUID(id);
				if (!entity)
					continue;
				result.push_back(entity);
				auto children = scene.GetChildrenUUIDs(entity);
				pending.insert(pending.end(), children.rbegin(), children.rend());
			}
			return result;
		}

		}

		EntityHandleV1 ToHandle(const EntityHandleV1& context, Entity entity)
		{
			return entity ? EntityHandleV1{ context.SceneSessionId,
				static_cast<uint64_t>(entity.GetUUID()), context.RuntimeGeneration }
				: EntityHandleV1{};
		}

		namespace {

		int32_t GameplayCreateEntityCallback(EntityHandleV1 context,
			NativeUtf8View nameView, NativeVector3 worldPosition,
			EntityHandleV1 parent, EntityHandleV1* reserved) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!reserved)
					return RejectDeferredMutation(context,
						ScriptStatus::InvalidArgument,
						"CreateEntity reservation output is null");
				std::string name;
				if (!ReadUtf8(nameView, name))
					return RejectDeferredMutation(context,
						ScriptStatus::InvalidArgument,
						"CreateEntity name is invalid UTF-8");
				return ScriptEngine::Get().QueueCreateEntity(context, std::move(name),
					worldPosition, parent, *reserved)
					? Code(ScriptStatus::Success)
					: RejectDeferredMutation(context, ScriptStatus::InvalidArgument,
						"CreateEntity target, parent, or value is invalid");
			});
		}

		int32_t GameplayFindEntityCallback(EntityHandleV1 context,
			NativeUtf8View nameView, EntityHandleV1* output) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				std::string name;
				if (!output || !ReadUtf8(nameView, name) || name.empty())
					return Code(ScriptStatus::InvalidArgument);
				std::vector<EntityHandleV1> entities;
				if (!ScriptEngine::Get().GetProjectedEntities(context, entities))
					return Code(ScriptStatus::NotFound);
				for (const EntityHandleV1& entity : entities)
				{
					std::string candidate;
					if (ScriptEngine::Get().GetProjectedEntityName(entity, candidate)
						&& candidate == name)
					{
						*output = entity;
						return Code(ScriptStatus::Success);
					}
				}
				*output = {};
				return Code(ScriptStatus::NotFound);
			});
		}

		bool MatchesGameplayQueryProjected(const EntityHandleV1& entity,
			int32_t componentType, uint64_t registeredTypeId)
		{
			bool present = false;
			if (registeredTypeId != 0)
				return ScriptEngine::Get().GetProjectedRegisteredComponentPresence(
					entity, registeredTypeId, present) && present;
			if (componentType == 0)
				return true;
			return ScriptEngine::Get().GetProjectedComponentPresence(entity,
				static_cast<NativeComponentType>(componentType), present) && present;
		}

		int32_t GameplayQueryEntitiesCallback(EntityHandleV1 context,
			int32_t componentType, uint64_t registeredTypeId, EntityHandleV1* output,
			uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!required || componentType < 0
					|| (componentType != 0 && registeredTypeId != 0)
					|| (capacity != 0 && !output))
					return Code(ScriptStatus::InvalidArgument);
				std::vector<EntityHandleV1> entities;
				if (!ScriptEngine::Get().GetProjectedEntities(context, entities))
					return Code(ScriptStatus::NotFound);
				std::vector<EntityHandleV1> matches;
				matches.reserve(entities.size());
				for (const EntityHandleV1& entity : entities)
				{
					if (MatchesGameplayQueryProjected(entity, componentType,
						registeredTypeId))
						matches.push_back(entity);
				}
				if (matches.size() > std::numeric_limits<uint32_t>::max())
					return Code(ScriptStatus::InvalidState);
				*required = static_cast<uint32_t>(matches.size());
				const uint32_t count = std::min(capacity, *required);
				if (count != 0)
					std::copy_n(matches.begin(), count, output);
				return capacity < *required ? Code(ScriptStatus::BufferTooSmall)
					: Code(ScriptStatus::Success);
			});
		}

		int32_t GameplayGetParentCallback(EntityHandleV1 handle,
			EntityHandleV1* output) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!output) return Code(ScriptStatus::InvalidArgument);
				if (!ScriptEngine::Get().GetProjectedParent(handle, *output))
					return Code(ScriptStatus::NotFound);
				return Code(ScriptStatus::Success);
			});
		}

		int32_t GameplaySetParentCallback(EntityHandleV1 entity,
			EntityHandleV1 parent) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return ScriptEngine::Get().QueueSetParent(entity, parent)
					? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidArgument);
			});
		}

		int32_t GameplayGetChildrenCallback(EntityHandleV1 handle,
			EntityHandleV1* output, uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!required || (capacity != 0 && !output))
					return Code(ScriptStatus::InvalidArgument);
				std::vector<EntityHandleV1> children;
				if (!ScriptEngine::Get().GetProjectedChildren(handle, children))
					return Code(ScriptStatus::NotFound);
				if (children.size() > std::numeric_limits<uint32_t>::max())
					return Code(ScriptStatus::InvalidState);
				*required = static_cast<uint32_t>(children.size());
				const uint32_t count = std::min(capacity, *required);
				if (count != 0)
					std::copy_n(children.begin(), count, output);
				return capacity < *required ? Code(ScriptStatus::BufferTooSmall)
					: Code(ScriptStatus::Success);
			});
		}

		int32_t GameplayGetActiveSelfCallback(EntityHandleV1 handle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				bool active = false;
				return ScriptEngine::Get().GetProjectedActiveSelf(handle, active)
					? (active ? 1 : 0) : Code(ScriptStatus::NotFound);
			});
		}

		int32_t GameplaySetActiveSelfCallback(EntityHandleV1 handle,
			int32_t active) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (active != 0 && active != 1)
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument,
						"ActiveSelf value must be zero or one");
				return ScriptEngine::Get().QueueSetActiveSelf(handle, active != 0)
					? Code(ScriptStatus::Success)
					: RejectDeferredMutation(handle, ScriptStatus::NotFound,
						"ActiveSelf target is unavailable");
			});
		}

		int32_t GameplayGetActiveInHierarchyCallback(EntityHandleV1 handle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				bool active = false;
				return ScriptEngine::Get().GetProjectedActiveInHierarchy(
					handle, active) ? (active ? 1 : 0)
					: Code(ScriptStatus::NotFound);
			});
		}

		int32_t GameplayGetLocalPositionCallback(EntityHandleV1 h,
			NativeVector3* v) noexcept
		{ return GetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::LocalTranslation)); }
		int32_t GameplaySetLocalPositionCallback(EntityHandleV1 h,
			NativeVector3 v) noexcept
		{ return SetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::LocalTranslation)); }
		int32_t GameplayGetLocalRotationCallback(EntityHandleV1 h,
			NativeVector3* v) noexcept
		{ return GetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::LocalRotation)); }
		int32_t GameplaySetLocalRotationCallback(EntityHandleV1 h,
			NativeVector3 v) noexcept
		{ return SetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::LocalRotation)); }
		int32_t GameplayGetLocalScaleCallback(EntityHandleV1 h,
			NativeVector3* v) noexcept
		{ return GetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::LocalScale)); }
		int32_t GameplaySetLocalScaleCallback(EntityHandleV1 h,
			NativeVector3 v) noexcept
		{ return SetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::LocalScale)); }

		NativePropertyValueV1 GameplayBool(bool value)
		{
			NativePropertyValueV1 result;
			result.Kind = static_cast<uint32_t>(NativePropertyKindV1::Bool);
			result.Integer = value ? 1 : 0;
			return result;
		}

		NativePropertyValueV1 GameplayInt32(int32_t value)
		{
			NativePropertyValueV1 result;
			result.Kind = static_cast<uint32_t>(NativePropertyKindV1::Int32);
			result.Integer = value;
			return result;
		}

		NativePropertyValueV1 GameplayUInt32(uint32_t value)
		{
			NativePropertyValueV1 result;
			result.Kind = static_cast<uint32_t>(NativePropertyKindV1::UInt32);
			result.Integer = static_cast<int64_t>(value);
			return result;
		}

		NativePropertyValueV1 GameplayUInt64(uint64_t value)
		{
			NativePropertyValueV1 result;
			result.Kind = static_cast<uint32_t>(NativePropertyKindV1::UInt64);
			result.Integer = static_cast<int64_t>(value);
			return result;
		}

		NativePropertyValueV1 GameplayFloat(float value)
		{
			NativePropertyValueV1 result;
			result.Kind = static_cast<uint32_t>(NativePropertyKindV1::Float);
			result.Number = value;
			return result;
		}

		NativePropertyValueV1 GameplayVector2(const glm::vec2& value)
		{
			NativePropertyValueV1 result;
			result.Kind = static_cast<uint32_t>(NativePropertyKindV1::Vector2);
			result.Vector = { value.x, value.y, 0.0f, 0.0f };
			return result;
		}

		NativePropertyValueV1 GameplayVector3(const glm::vec3& value)
		{
			NativePropertyValueV1 result;
			result.Kind = static_cast<uint32_t>(NativePropertyKindV1::Vector3);
			result.Vector = { value.x, value.y, value.z, 0.0f };
			return result;
		}

		NativePropertyValueV1 GameplayVector4(const glm::vec4& value)
		{
			NativePropertyValueV1 result;
			result.Kind = static_cast<uint32_t>(NativePropertyKindV1::Vector4);
			result.Vector = { value.x, value.y, value.z, value.w };
			return result;
		}

		uint64_t GameplayRegisteredTypeId(NativeComponentType type)
		{
			switch (type)
			{
				case NativeComponentType::Rigidbody2D: return ComponentIds::Rigidbody2D;
				case NativeComponentType::BoxCollider2D: return ComponentIds::BoxCollider2D;
				case NativeComponentType::CircleCollider2D: return ComponentIds::CircleCollider2D;
				case NativeComponentType::DistanceJoint2D: return ComponentIds::DistanceJoint2D;
				case NativeComponentType::RevoluteJoint2D: return ComponentIds::RevoluteJoint2D;
				case NativeComponentType::WeldJoint2D: return ComponentIds::WeldJoint2D;
				case NativeComponentType::SpriteRenderer: return ComponentIds::SpriteRenderer;
				case NativeComponentType::Camera: return ComponentIds::Camera;
				case NativeComponentType::SpriteAnimator: return ComponentIds::SpriteAnimator;
				default: return 0;
			}
		}

		bool GameplayReadBool(const NativePropertyValueV1& value, bool& output)
		{
			if (value.Kind != static_cast<uint32_t>(NativePropertyKindV1::Bool)
				|| (value.Integer != 0 && value.Integer != 1))
				return false;
			output = value.Integer != 0;
			return true;
		}

		bool GameplayReadInt32(const NativePropertyValueV1& value, int32_t& output)
		{
			if (value.Kind != static_cast<uint32_t>(NativePropertyKindV1::Int32)
				|| value.Integer < std::numeric_limits<int32_t>::min()
				|| value.Integer > std::numeric_limits<int32_t>::max())
				return false;
			output = static_cast<int32_t>(value.Integer);
			return true;
		}

		bool GameplayReadUInt32(const NativePropertyValueV1& value, uint32_t& output)
		{
			if (value.Kind != static_cast<uint32_t>(NativePropertyKindV1::UInt32)
				|| value.Integer < 0
				|| static_cast<uint64_t>(value.Integer) > std::numeric_limits<uint32_t>::max())
				return false;
			output = static_cast<uint32_t>(value.Integer);
			return true;
		}

		bool GameplayReadUInt64(const NativePropertyValueV1& value, uint64_t& output)
		{
			if (value.Kind != static_cast<uint32_t>(NativePropertyKindV1::UInt64))
				return false;
			output = static_cast<uint64_t>(value.Integer);
			return true;
		}

		bool GameplayReadFloat(const NativePropertyValueV1& value, float& output)
		{
			if (value.Kind != static_cast<uint32_t>(NativePropertyKindV1::Float)
				|| !std::isfinite(value.Number)
				|| value.Number < -std::numeric_limits<float>::max()
				|| value.Number > std::numeric_limits<float>::max())
				return false;
			output = static_cast<float>(value.Number);
			return true;
		}

		bool GameplayReadVector2(const NativePropertyValueV1& value, glm::vec2& output)
		{
			if (value.Kind != static_cast<uint32_t>(NativePropertyKindV1::Vector2)
				|| !std::isfinite(value.Vector.X) || !std::isfinite(value.Vector.Y))
				return false;
			output = { value.Vector.X, value.Vector.Y };
			return true;
		}

		bool GameplayReadVector3(const NativePropertyValueV1& value, glm::vec3& output)
		{
			if (value.Kind != static_cast<uint32_t>(NativePropertyKindV1::Vector3)
				|| !std::isfinite(value.Vector.X) || !std::isfinite(value.Vector.Y)
				|| !std::isfinite(value.Vector.Z))
				return false;
			output = { value.Vector.X, value.Vector.Y, value.Vector.Z };
			return true;
		}

		bool GameplayReadVector4(const NativePropertyValueV1& value, glm::vec4& output)
		{
			if (value.Kind != static_cast<uint32_t>(NativePropertyKindV1::Vector4)
				|| !std::isfinite(value.Vector.X) || !std::isfinite(value.Vector.Y)
				|| !std::isfinite(value.Vector.Z) || !std::isfinite(value.Vector.W))
				return false;
			output = { value.Vector.X, value.Vector.Y, value.Vector.Z, value.Vector.W };
			return true;
		}

		int32_t GameplayGetComponentPropertyCallback(EntityHandleV1 handle,
			int32_t componentType, uint32_t propertyId,
			NativePropertyValueV1* output) noexcept
		{
			return Guard([&]()
			{
				using namespace GameplayPropertyIds;
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!output) return Code(ScriptStatus::InvalidArgument);
				const NativeComponentType nativeType =
					static_cast<NativeComponentType>(componentType);
				bool present = false;
				if (!ScriptEngine::Get().GetProjectedComponentPresence(handle,
					nativeType, present))
					return Code(ScriptStatus::InvalidArgument);
				if (!present)
					return Code(ScriptStatus::NotFound);
				if (nativeType == NativeComponentType::Transform)
				{
					NativeVector3 projected{};
					if (!ScriptEngine::Get().GetProjectedTransformProperty(
						handle, propertyId, projected))
						return Code(ScriptStatus::InvalidArgument);
					*output = GameplayVector3(ToGlm(projected));
					return Code(ScriptStatus::Success);
				}
				bool useDefault = false;
				if (ScriptEngine::Get().TryGetProjectedComponentProperty(handle,
					nativeType, propertyId, *output, useDefault))
					return Code(ScriptStatus::Success);
				if (useDefault)
				{
					if (nativeType == NativeComponentType::SpriteAnimator
						&& propertyId == AnimatorIsPlaying)
					{
						*output = GameplayBool(false);
						return Code(ScriptStatus::Success);
					}
					if (nativeType == NativeComponentType::SpriteAnimator
						&& propertyId == AnimatorCurrentFrame)
					{
						*output = GameplayUInt32(0);
						return Code(ScriptStatus::Success);
					}
					const ComponentDescriptor* descriptor = FindScriptComponent(
						GameplayRegisteredTypeId(nativeType));
					const PropertyDescriptor* property = descriptor
						? FindProperty(*descriptor, propertyId) : nullptr;
					return property && property->DefaultValue
						&& WriteNativeProperty(property->Kind,
							*property->DefaultValue, *output)
						? Code(ScriptStatus::Success) : Code(ScriptStatus::InvalidState);
				}
				Entity entity = Resolve(handle);
				if (!entity) return Code(ScriptStatus::NotFound);
				switch (nativeType)
				{
					case NativeComponentType::Transform:
					{
						NativeVector3 projected{};
						if (!ScriptEngine::Get().GetProjectedTransformProperty(
							handle, propertyId, projected))
							return Code(ScriptStatus::InvalidArgument);
						*output = GameplayVector3(ToGlm(projected));
						return Code(ScriptStatus::Success);
					}
					case NativeComponentType::Rigidbody2D:
					{
						if (!entity.HasComponent<Rigidbody2D>()) return Code(ScriptStatus::NotFound);
						const auto& value = entity.GetComponent<Rigidbody2D>();
						if (propertyId == RigidbodyEnabled) *output = GameplayBool(value.Enabled);
						else if (propertyId == RigidbodyBodyType) *output = GameplayInt32(static_cast<int32_t>(value.Type));
						else if (propertyId == RigidbodyGravityScale) *output = GameplayFloat(value.GravityScale);
						else if (propertyId == RigidbodyFixedRotation) *output = GameplayBool(value.FixedRotation);
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::SpriteRenderer:
					{
						if (!entity.HasComponent<SpriteRenderer>()) return Code(ScriptStatus::NotFound);
						const auto& value = entity.GetComponent<SpriteRenderer>();
						if (propertyId == SpriteEnabled) *output = GameplayBool(value.Enabled);
						else if (propertyId == SpriteColor) *output = GameplayVector4(value._Color);
						else if (propertyId == SpriteAsset) *output = GameplayUInt64(static_cast<uint64_t>(value.SpriteHandle));
						else if (propertyId == SpriteTilingFactor) *output = GameplayFloat(value.TilingFactor);
						else if (propertyId == SpriteSortingLayer) *output = GameplayInt32(value.SortingLayer);
						else if (propertyId == SpriteOrderInLayer) *output = GameplayInt32(value.OrderInLayer);
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::SpriteAnimator:
					{
						if (!entity.HasComponent<SpriteAnimator>()) return Code(ScriptStatus::NotFound);
						const auto& value = entity.GetComponent<SpriteAnimator>();
						if (propertyId == AnimatorEnabled) *output = GameplayBool(value.Enabled);
						else if (propertyId == AnimatorSpeed) *output = GameplayFloat(value.Speed);
						else if (propertyId == AnimatorIsPlaying) *output = GameplayBool(value.RuntimePlaying);
						else if (propertyId == AnimatorCurrentFrame) *output = GameplayUInt32(value.RuntimeFrameIndex);
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::Camera:
					{
						if (!entity.HasComponent<C_Camera>()) return Code(ScriptStatus::NotFound);
						const auto& value = entity.GetComponent<C_Camera>();
						if (propertyId == CameraPrimary) *output = GameplayBool(value.Primary);
						else if (propertyId == CameraFixedAspectRatio) *output = GameplayBool(value.FixedAspectRatio);
						else if (propertyId == CameraBackgroundColor) *output = GameplayVector4(value.BackgroundColor);
						else if (propertyId == CameraProjectionType) *output = GameplayInt32(static_cast<int32_t>(value._Camera.GetProjectionType()));
						else if (propertyId == CameraOrthographicSize) *output = GameplayFloat(value._Camera.GetOrthographicSize());
						else if (propertyId == CameraOrthographicNear) *output = GameplayFloat(value._Camera.GetOrthographicNearClip());
						else if (propertyId == CameraOrthographicFar) *output = GameplayFloat(value._Camera.GetOrthographicFarClip());
						else if (propertyId == CameraPerspectiveFov) *output = GameplayFloat(value._Camera.GetPerspectiveVerticalFOV());
						else if (propertyId == CameraPerspectiveNear) *output = GameplayFloat(value._Camera.GetPerspectiveNearClip());
						else if (propertyId == CameraPerspectiveFar) *output = GameplayFloat(value._Camera.GetPerspectiveFarClip());
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::BoxCollider2D:
					{
						if (!entity.HasComponent<BoxCollider2D>()) return Code(ScriptStatus::NotFound);
						const auto& value = entity.GetComponent<BoxCollider2D>();
						if (propertyId == BoxEnabled) *output = GameplayBool(value.Enabled);
						else if (propertyId == BoxIsTrigger) *output = GameplayBool(value.IsTrigger);
						else if (propertyId == BoxCollisionLayer) *output = GameplayUInt32(value.CollisionLayer);
						else if (propertyId == BoxCollisionMask) *output = GameplayUInt32(value.CollisionMask);
						else if (propertyId == BoxOffset) *output = GameplayVector2(value.Offset);
						else if (propertyId == BoxSize) *output = GameplayVector2(value.Size);
						else if (propertyId == BoxDensity) *output = GameplayFloat(value.Density);
						else if (propertyId == BoxFriction) *output = GameplayFloat(value.Friction);
						else if (propertyId == BoxRestitution) *output = GameplayFloat(value.Restitution);
						else if (propertyId == BoxRestitutionThreshold) *output = GameplayFloat(value.RestitutionThreshold);
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::CircleCollider2D:
					{
						if (!entity.HasComponent<CircleCollider2D>()) return Code(ScriptStatus::NotFound);
						const auto& value = entity.GetComponent<CircleCollider2D>();
						if (propertyId == CircleEnabled) *output = GameplayBool(value.Enabled);
						else if (propertyId == CircleIsTrigger) *output = GameplayBool(value.IsTrigger);
						else if (propertyId == CircleCollisionLayer) *output = GameplayUInt32(value.CollisionLayer);
						else if (propertyId == CircleCollisionMask) *output = GameplayUInt32(value.CollisionMask);
						else if (propertyId == CircleOffset) *output = GameplayVector2(value.Offset);
						else if (propertyId == CircleRadius) *output = GameplayFloat(value.Radius);
						else if (propertyId == CircleDensity) *output = GameplayFloat(value.Density);
						else if (propertyId == CircleFriction) *output = GameplayFloat(value.Friction);
						else if (propertyId == CircleRestitution) *output = GameplayFloat(value.Restitution);
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::DistanceJoint2D:

					case NativeComponentType::RevoluteJoint2D:
						{
							if (!entity.HasComponent<RevoluteJoint2D>()) return Code(ScriptStatus::NotFound);
							const auto& value = entity.GetComponent<RevoluteJoint2D>();
							if (propertyId == RevoluteJointEnabled) *output = GameplayBool(value.Enabled);
							else if (propertyId == RevoluteJointConnectedEntity) *output = GameplayUInt64(static_cast<uint64_t>(value.ConnectedEntity));
							else if (propertyId == RevoluteJointAnchor) *output = GameplayVector2(value.Anchor);
							else if (propertyId == RevoluteJointConnectedAnchor) *output = GameplayVector2(value.ConnectedAnchor);
							else if (propertyId == RevoluteJointEnableLimit) *output = GameplayBool(value.EnableLimit);
							else if (propertyId == RevoluteJointLowerAngle) *output = GameplayFloat(value.LowerAngle);
							else if (propertyId == RevoluteJointUpperAngle) *output = GameplayFloat(value.UpperAngle);
							else if (propertyId == RevoluteJointEnableMotor) *output = GameplayBool(value.EnableMotor);
							else if (propertyId == RevoluteJointMotorSpeed) *output = GameplayFloat(value.MotorSpeed);
							else if (propertyId == RevoluteJointMaxMotorTorque) *output = GameplayFloat(value.MaxMotorTorque);
							else if (propertyId == RevoluteJointCollideConnected) *output = GameplayBool(value.CollideConnected);
							else return Code(ScriptStatus::InvalidArgument);
							return 0;
						}

					case NativeComponentType::WeldJoint2D:
						{
							if (!entity.HasComponent<WeldJoint2D>()) return Code(ScriptStatus::NotFound);
							const auto& value = entity.GetComponent<WeldJoint2D>();
							if (propertyId == WeldJointEnabled) *output = GameplayBool(value.Enabled);
							else if (propertyId == WeldJointConnectedEntity) *output = GameplayUInt64(static_cast<uint64_t>(value.ConnectedEntity));
							else if (propertyId == WeldJointAnchor) *output = GameplayVector2(value.Anchor);
							else if (propertyId == WeldJointConnectedAnchor) *output = GameplayVector2(value.ConnectedAnchor);
							else if (propertyId == WeldJointFrequency) *output = GameplayFloat(value.Frequency);
							else if (propertyId == WeldJointDamping) *output = GameplayFloat(value.Damping);
							else if (propertyId == WeldJointCollideConnected) *output = GameplayBool(value.CollideConnected);
							else return Code(ScriptStatus::InvalidArgument);
							return 0;
						}
					{
						if (!entity.HasComponent<DistanceJoint2D>()) return Code(ScriptStatus::NotFound);
						const auto& value = entity.GetComponent<DistanceJoint2D>();
						if (propertyId == JointEnabled) *output = GameplayBool(value.Enabled);
						else if (propertyId == JointConnectedEntity) *output = GameplayUInt64(static_cast<uint64_t>(value.ConnectedEntity));
						else if (propertyId == JointAnchor) *output = GameplayVector2(value.Anchor);
						else if (propertyId == JointConnectedAnchor) *output = GameplayVector2(value.ConnectedAnchor);
						else if (propertyId == JointDistance) *output = GameplayFloat(value.Distance);
						else if (propertyId == JointFrequency) *output = GameplayFloat(value.Frequency);
						else if (propertyId == JointDamping) *output = GameplayFloat(value.Damping);
						else if (propertyId == JointCollideConnected) *output = GameplayBool(value.CollideConnected);
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					default: return Code(ScriptStatus::InvalidArgument);
				}
			});
		}

		}

		// Defined with the frozen V1 asset callbacks below. The Gameplay setter
		// reuses its strict authoring/cooked type resolution for Sprite references.
		int32_t AssetGetTypeCallback(uint64_t handle, int32_t* output) noexcept;

		namespace {

		bool ValidateGameplayPropertyInput(EntityHandleV1 handle,
			NativeComponentType componentType, uint32_t propertyId,
			const NativePropertyValueV1& input)
		{
			using namespace GameplayPropertyIds;
			bool boolean = false;
			int32_t integer = 0;
			uint32_t unsignedInteger = 0;
			uint64_t unsigned64 = 0;
			float number = 0.0f;
			glm::vec2 vector2{};
			glm::vec3 vector3{};
			glm::vec4 vector4{};
			switch (componentType)
			{
				case NativeComponentType::Transform:
					return propertyId >= static_cast<uint32_t>(
							ComponentIds::TransformProperties::Translation)
						&& propertyId <= static_cast<uint32_t>(
							ComponentIds::TransformProperties::LocalScale)
						&& GameplayReadVector3(input, vector3);
				case NativeComponentType::Rigidbody2D:
					return (propertyId == RigidbodyEnabled && GameplayReadBool(input, boolean))
						|| (propertyId == RigidbodyGravityScale && GameplayReadFloat(input, number))
						|| (propertyId == RigidbodyFixedRotation && GameplayReadBool(input, boolean))
						|| (propertyId == RigidbodyBodyType && GameplayReadInt32(input, integer)
							&& integer >= 0 && integer <= 2);
				case NativeComponentType::SpriteRenderer:
					if ((propertyId == SpriteEnabled && GameplayReadBool(input, boolean))
						|| (propertyId == SpriteColor && GameplayReadVector4(input, vector4))
						|| (propertyId == SpriteTilingFactor && GameplayReadFloat(input, number)
							&& number > 0.0f)
						|| ((propertyId == SpriteSortingLayer || propertyId == SpriteOrderInLayer)
							&& GameplayReadInt32(input, integer)))
						return true;
					if (propertyId != SpriteAsset || !GameplayReadUInt64(input, unsigned64))
						return false;
					if (unsigned64 == 0)
						return true;
					{
						int32_t assetType = 0;
						return AssetGetTypeCallback(unsigned64, &assetType) == 0
							&& static_cast<AssetType>(assetType) == AssetType::Texture2D;
					}
				case NativeComponentType::SpriteAnimator:
					return (propertyId == AnimatorEnabled && GameplayReadBool(input, boolean))
						|| (propertyId == AnimatorSpeed && GameplayReadFloat(input, number)
							&& number >= 0.0f);
				case NativeComponentType::Camera:
					return ((propertyId == CameraPrimary || propertyId == CameraFixedAspectRatio)
							&& GameplayReadBool(input, boolean))
						|| (propertyId == CameraBackgroundColor
							&& GameplayReadVector4(input, vector4))
						|| (propertyId == CameraProjectionType && GameplayReadInt32(input, integer)
							&& integer >= 0 && integer <= 1)
						|| (propertyId == CameraOrthographicSize && GameplayReadFloat(input, number)
							&& number > 0.0f)
						|| ((propertyId == CameraOrthographicNear
							|| propertyId == CameraOrthographicFar)
							&& GameplayReadFloat(input, number))
						|| (propertyId == CameraPerspectiveFov && GameplayReadFloat(input, number)
							&& number > 0.0f && number < 3.14159265358979323846f)
						|| ((propertyId == CameraPerspectiveNear
							|| propertyId == CameraPerspectiveFar)
							&& GameplayReadFloat(input, number) && number > 0.0f);
				case NativeComponentType::BoxCollider2D:
					return ((propertyId == BoxEnabled || propertyId == BoxIsTrigger)
							&& GameplayReadBool(input, boolean))
						|| (propertyId == BoxCollisionLayer
							&& GameplayReadUInt32(input, unsignedInteger)
							&& unsignedInteger > 0 && unsignedInteger <= 0xffff)
						|| (propertyId == BoxCollisionMask
							&& GameplayReadUInt32(input, unsignedInteger)
							&& unsignedInteger <= 0xffff)
						|| (propertyId == BoxOffset && GameplayReadVector2(input, vector2))
						|| (propertyId == BoxSize && GameplayReadVector2(input, vector2)
							&& vector2.x > 0.0f && vector2.y > 0.0f)
						|| ((propertyId == BoxDensity || propertyId == BoxFriction
							|| propertyId == BoxRestitutionThreshold)
							&& GameplayReadFloat(input, number) && number >= 0.0f)
						|| (propertyId == BoxRestitution && GameplayReadFloat(input, number)
							&& number >= 0.0f && number <= 1.0f);
				case NativeComponentType::CircleCollider2D:
					return ((propertyId == CircleEnabled || propertyId == CircleIsTrigger)
							&& GameplayReadBool(input, boolean))
						|| (propertyId == CircleCollisionLayer
							&& GameplayReadUInt32(input, unsignedInteger)
							&& unsignedInteger > 0 && unsignedInteger <= 0xffff)
						|| (propertyId == CircleCollisionMask
							&& GameplayReadUInt32(input, unsignedInteger)
							&& unsignedInteger <= 0xffff)
						|| (propertyId == CircleOffset && GameplayReadVector2(input, vector2))
						|| (propertyId == CircleRadius && GameplayReadFloat(input, number)
							&& number > 0.0f)
						|| ((propertyId == CircleDensity || propertyId == CircleFriction)
							&& GameplayReadFloat(input, number) && number >= 0.0f)
						|| (propertyId == CircleRestitution && GameplayReadFloat(input, number)
							&& number >= 0.0f && number <= 1.0f);
				case NativeComponentType::DistanceJoint2D:
					if ((propertyId == JointEnabled || propertyId == JointCollideConnected)
						&& GameplayReadBool(input, boolean)) return true;
					if ((propertyId == JointAnchor || propertyId == JointConnectedAnchor)
						&& GameplayReadVector2(input, vector2)) return true;
					if ((propertyId == JointDistance && GameplayReadFloat(input, number)
							&& number > 0.0f)
						|| (propertyId == JointFrequency && GameplayReadFloat(input, number)
							&& number >= 0.0f)
						|| (propertyId == JointDamping && GameplayReadFloat(input, number)
							&& number >= 0.0f && number <= 1.0f)) return true;
					if (propertyId != JointConnectedEntity
						|| !GameplayReadUInt64(input, unsigned64)
						|| unsigned64 == handle.EntityId) return false;
					if (unsigned64 == 0) return true;
					{
						const EntityHandleV1 target{ handle.SceneSessionId, unsigned64,
							handle.RuntimeGeneration };
						if (ApplyComponentPropertyImmediately)
							return static_cast<bool>(
								ScriptEngine::Get().ResolveEntity(target));
						bool targetAlive = false;
						return ScriptEngine::Get().GetProjectedEntityLiveness(
							target, targetAlive) && targetAlive;
					}
				case NativeComponentType::RevoluteJoint2D:
					if ((propertyId == RevoluteJointEnabled || propertyId == RevoluteJointEnableLimit
								|| propertyId == RevoluteJointEnableMotor || propertyId == RevoluteJointCollideConnected)
								&& GameplayReadBool(input, boolean)) return true;
					if ((propertyId == RevoluteJointAnchor || propertyId == RevoluteJointConnectedAnchor)
								&& GameplayReadVector2(input, vector2)) return true;
					if (((propertyId == RevoluteJointLowerAngle || propertyId == RevoluteJointUpperAngle
									|| propertyId == RevoluteJointMotorSpeed)
									&& GameplayReadFloat(input, number))
								|| (propertyId == RevoluteJointMaxMotorTorque && GameplayReadFloat(input, number)
									&& number >= 0.0f)) return true;
					if (propertyId != RevoluteJointConnectedEntity
								|| !GameplayReadUInt64(input, unsigned64)
								|| unsigned64 == handle.EntityId) return false;
					if (unsigned64 == 0) return true;
					{
						const EntityHandleV1 target{ handle.SceneSessionId, unsigned64,
							handle.RuntimeGeneration };
						if (ApplyComponentPropertyImmediately)
							return static_cast<bool>(
								ScriptEngine::Get().ResolveEntity(target));
						bool targetAlive = false;
						return ScriptEngine::Get().GetProjectedEntityLiveness(
							target, targetAlive) && targetAlive;
					}
				case NativeComponentType::WeldJoint2D:
					if ((propertyId == WeldJointEnabled || propertyId == WeldJointCollideConnected)
								&& GameplayReadBool(input, boolean)) return true;
					if ((propertyId == WeldJointAnchor || propertyId == WeldJointConnectedAnchor)
								&& GameplayReadVector2(input, vector2)) return true;
					if ((propertyId == WeldJointFrequency && GameplayReadFloat(input, number)
								&& number >= 0.0f)
								|| (propertyId == WeldJointDamping && GameplayReadFloat(input, number)
									&& number >= 0.0f && number <= 1.0f)) return true;
					if (propertyId != WeldJointConnectedEntity
								|| !GameplayReadUInt64(input, unsigned64)
								|| unsigned64 == handle.EntityId) return false;
					if (unsigned64 == 0) return true;
					{
						const EntityHandleV1 target{ handle.SceneSessionId, unsigned64,
							handle.RuntimeGeneration };
						if (ApplyComponentPropertyImmediately)
							return static_cast<bool>(
								ScriptEngine::Get().ResolveEntity(target));
						bool targetAlive = false;
						return ScriptEngine::Get().GetProjectedEntityLiveness(
							target, targetAlive) && targetAlive;
					}
				default: return false;
			}
		}

		}

		int32_t GameplaySetComponentPropertyCallback(EntityHandleV1 handle,
			int32_t componentType, uint32_t propertyId,
			NativePropertyValueV1 input) noexcept
		{
			return Guard([&]()
			{
				using namespace GameplayPropertyIds;
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				const NativeComponentType nativeType =
					static_cast<NativeComponentType>(componentType);
				if (!ValidateGameplayPropertyInput(handle, nativeType, propertyId, input))
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument,
						"Component property identifier or value is invalid");
				if (!ApplyComponentPropertyImmediately)
				{
					bool present = false;
					if (!ScriptEngine::Get().GetProjectedComponentPresence(handle,
						nativeType, present) || !present)
						return RejectDeferredMutation(handle,
							ScriptStatus::NotFound,
							"Component property target is unavailable");
					return ScriptEngine::Get().QueueSetComponentProperty(handle,
						nativeType, propertyId, input)
						? Code(ScriptStatus::Success)
						: RejectDeferredMutation(handle, ScriptStatus::InvalidState,
							"Component property could not be queued");
				}
				Entity entity = ScriptEngine::Get().ResolveEntity(handle);
				Scene* scene = ScriptEngine::Get().ResolveScene(handle);
				if (!entity || !scene)
					return Code(ScriptStatus::NotFound);
				bool boolean = false; int32_t integer = 0; uint32_t unsignedInteger = 0;
				uint64_t unsigned64 = 0; float number = 0.0f;
				glm::vec2 vector2{}; glm::vec3 vector3{}; glm::vec4 vector4{};
				switch (static_cast<NativeComponentType>(componentType))
				{
					case NativeComponentType::Transform:
					{
						if (!entity.HasComponent<Transform>()
							|| !GameplayReadVector3(input, vector3))
							return Code(ScriptStatus::NotFound);
						auto transform = entity.GetComponent<Transform>();
						using namespace ComponentIds::TransformProperties;
						if (propertyId == static_cast<uint32_t>(Translation))
							transform._Translation = vector3;
						else if (propertyId == static_cast<uint32_t>(Rotation))
							transform._Rotation = vector3;
						else if (propertyId == static_cast<uint32_t>(Scale))
							transform._Scale = vector3;
						else if (propertyId == static_cast<uint32_t>(LocalTranslation))
							transform._LocalTranslation = vector3;
						else if (propertyId == static_cast<uint32_t>(LocalRotation))
							transform._LocalRotation = vector3;
						else if (propertyId == static_cast<uint32_t>(LocalScale))
							transform._LocalScale = vector3;
						else
							return Code(ScriptStatus::InvalidArgument);
						const bool worldProperty =
							propertyId <= static_cast<uint32_t>(Scale);
						return (worldProperty
							? scene->SetWorldTransform(entity, transform._Translation,
								transform._Rotation, transform._Scale)
							: scene->SetLocalTransform(entity,
								transform._LocalTranslation, transform._LocalRotation, transform._LocalScale))
							? Code(ScriptStatus::Success)
							: Code(ScriptStatus::InvalidArgument);
					}
					case NativeComponentType::Rigidbody2D:
					{
						if (!entity.HasComponent<Rigidbody2D>()) return Code(ScriptStatus::NotFound);
						auto& value = entity.GetComponent<Rigidbody2D>();
						if (propertyId == RigidbodyEnabled && GameplayReadBool(input, boolean)) value.Enabled = boolean;
						else if (propertyId == RigidbodyGravityScale && GameplayReadFloat(input, number)) value.GravityScale = number;
						else if (propertyId == RigidbodyFixedRotation && GameplayReadBool(input, boolean)) value.FixedRotation = boolean;
						else if (propertyId == RigidbodyBodyType && GameplayReadInt32(input, integer)
							&& integer >= 0 && integer <= 2) value.Type = static_cast<Rigidbody2D::BodyType>(integer);
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::SpriteRenderer:
					{
						if (!entity.HasComponent<SpriteRenderer>()) return Code(ScriptStatus::NotFound);
						auto& value = entity.GetComponent<SpriteRenderer>();
						if (propertyId == SpriteEnabled && GameplayReadBool(input, boolean)) value.Enabled = boolean;
						else if (propertyId == SpriteColor && GameplayReadVector4(input, vector4)) value._Color = vector4;
						else if (propertyId == SpriteTilingFactor && GameplayReadFloat(input, number) && number > 0.0f) value.TilingFactor = number;
						else if (propertyId == SpriteSortingLayer && GameplayReadInt32(input, integer)) value.SortingLayer = integer;
						else if (propertyId == SpriteOrderInLayer && GameplayReadInt32(input, integer)) value.OrderInLayer = integer;
						else if (propertyId == SpriteAsset && GameplayReadUInt64(input, unsigned64))
						{
							if (unsigned64 != 0)
							{
								int32_t assetType = 0;
								if (AssetGetTypeCallback(unsigned64, &assetType) != 0
									|| static_cast<AssetType>(assetType) != AssetType::Texture2D)
									return Code(ScriptStatus::InvalidArgument);
							}
							value.SpriteHandle = AssetHandle(unsigned64);
							value.Sprite.reset();
						}
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::SpriteAnimator:
					{
						if (!entity.HasComponent<SpriteAnimator>()) return Code(ScriptStatus::NotFound);
						auto& value = entity.GetComponent<SpriteAnimator>();
						if (propertyId == AnimatorEnabled
							&& GameplayReadBool(input, boolean)) value.Enabled = boolean;
						else if (propertyId == AnimatorSpeed
							&& GameplayReadFloat(input, number) && number >= 0.0f) value.Speed = number;
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::Camera:
					{
						if (!entity.HasComponent<C_Camera>()) return Code(ScriptStatus::NotFound);
						auto& value = entity.GetComponent<C_Camera>();
						if (propertyId == CameraPrimary && GameplayReadBool(input, boolean)) value.Primary = boolean;
						else if (propertyId == CameraFixedAspectRatio && GameplayReadBool(input, boolean)) value.FixedAspectRatio = boolean;
						else if (propertyId == CameraBackgroundColor && GameplayReadVector4(input, vector4)) value.BackgroundColor = vector4;
						else if (propertyId == CameraProjectionType && GameplayReadInt32(input, integer)
							&& value._Camera.SetProjectionType(static_cast<SceneCamera::ProjectionType>(integer))) {}
						else if (propertyId == CameraOrthographicSize && GameplayReadFloat(input, number)
							&& value._Camera.SetOrthographicSize(number)) {}
						else if (propertyId == CameraOrthographicNear && GameplayReadFloat(input, number)
							&& value._Camera.SetOrthographicNearClip(number)) {}
						else if (propertyId == CameraOrthographicFar && GameplayReadFloat(input, number)
							&& value._Camera.SetOrthographicFarClip(number)) {}
						else if (propertyId == CameraPerspectiveFov && GameplayReadFloat(input, number)
							&& value._Camera.SetPerspectiveVerticalFOV(number)) {}
						else if (propertyId == CameraPerspectiveNear && GameplayReadFloat(input, number)
							&& value._Camera.SetPerspectiveNearClip(number)) {}
						else if (propertyId == CameraPerspectiveFar && GameplayReadFloat(input, number)
							&& value._Camera.SetPerspectiveFarClip(number)) {}
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::BoxCollider2D:
					{
						if (!entity.HasComponent<BoxCollider2D>()) return Code(ScriptStatus::NotFound);
						auto& value = entity.GetComponent<BoxCollider2D>();
						if (propertyId == BoxEnabled && GameplayReadBool(input, boolean)) value.Enabled = boolean;
						else if (propertyId == BoxIsTrigger && GameplayReadBool(input, boolean)) value.IsTrigger = boolean;
						else if (propertyId == BoxCollisionLayer && GameplayReadUInt32(input, unsignedInteger) && unsignedInteger > 0 && unsignedInteger <= 0xffff) value.CollisionLayer = static_cast<uint16_t>(unsignedInteger);
						else if (propertyId == BoxCollisionMask && GameplayReadUInt32(input, unsignedInteger) && unsignedInteger <= 0xffff) value.CollisionMask = static_cast<uint16_t>(unsignedInteger);
						else if (propertyId == BoxOffset && GameplayReadVector2(input, vector2)) value.Offset = vector2;
						else if (propertyId == BoxSize && GameplayReadVector2(input, vector2) && vector2.x > 0.0f && vector2.y > 0.0f) value.Size = vector2;
						else if (propertyId == BoxDensity && GameplayReadFloat(input, number) && number >= 0.0f) value.Density = number;
						else if (propertyId == BoxFriction && GameplayReadFloat(input, number) && number >= 0.0f) value.Friction = number;
						else if (propertyId == BoxRestitution && GameplayReadFloat(input, number) && number >= 0.0f && number <= 1.0f) value.Restitution = number;
						else if (propertyId == BoxRestitutionThreshold && GameplayReadFloat(input, number) && number >= 0.0f) value.RestitutionThreshold = number;
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::CircleCollider2D:
					{
						if (!entity.HasComponent<CircleCollider2D>()) return Code(ScriptStatus::NotFound);
						auto& value = entity.GetComponent<CircleCollider2D>();
						if (propertyId == CircleEnabled && GameplayReadBool(input, boolean)) value.Enabled = boolean;
						else if (propertyId == CircleIsTrigger && GameplayReadBool(input, boolean)) value.IsTrigger = boolean;
						else if (propertyId == CircleCollisionLayer && GameplayReadUInt32(input, unsignedInteger) && unsignedInteger > 0 && unsignedInteger <= 0xffff) value.CollisionLayer = static_cast<uint16_t>(unsignedInteger);
						else if (propertyId == CircleCollisionMask && GameplayReadUInt32(input, unsignedInteger) && unsignedInteger <= 0xffff) value.CollisionMask = static_cast<uint16_t>(unsignedInteger);
						else if (propertyId == CircleOffset && GameplayReadVector2(input, vector2)) value.Offset = vector2;
						else if (propertyId == CircleRadius && GameplayReadFloat(input, number) && number > 0.0f) value.Radius = number;
						else if (propertyId == CircleDensity && GameplayReadFloat(input, number) && number >= 0.0f) value.Density = number;
						else if (propertyId == CircleFriction && GameplayReadFloat(input, number) && number >= 0.0f) value.Friction = number;
						else if (propertyId == CircleRestitution && GameplayReadFloat(input, number) && number >= 0.0f && number <= 1.0f) value.Restitution = number;
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					case NativeComponentType::DistanceJoint2D:

					case NativeComponentType::RevoluteJoint2D:
						{
							if (!entity.HasComponent<RevoluteJoint2D>()) return Code(ScriptStatus::NotFound);
							auto& value = entity.GetComponent<RevoluteJoint2D>();
							if (propertyId == RevoluteJointEnabled && GameplayReadBool(input, boolean)) value.Enabled = boolean;
							else if (propertyId == RevoluteJointCollideConnected && GameplayReadBool(input, boolean)) value.CollideConnected = boolean;
							else if (propertyId == RevoluteJointEnableLimit && GameplayReadBool(input, boolean)) value.EnableLimit = boolean;
							else if (propertyId == RevoluteJointEnableMotor && GameplayReadBool(input, boolean)) value.EnableMotor = boolean;
							else if (propertyId == RevoluteJointAnchor && GameplayReadVector2(input, vector2)) value.Anchor = vector2;
							else if (propertyId == RevoluteJointConnectedAnchor && GameplayReadVector2(input, vector2)) value.ConnectedAnchor = vector2;
							else if (propertyId == RevoluteJointLowerAngle && GameplayReadFloat(input, number)) value.LowerAngle = number;
							else if (propertyId == RevoluteJointUpperAngle && GameplayReadFloat(input, number)) value.UpperAngle = number;
							else if (propertyId == RevoluteJointMotorSpeed && GameplayReadFloat(input, number)) value.MotorSpeed = number;
							else if (propertyId == RevoluteJointMaxMotorTorque && GameplayReadFloat(input, number) && number >= 0.0f) value.MaxMotorTorque = number;
							else if (propertyId == RevoluteJointConnectedEntity && GameplayReadUInt64(input, unsigned64))
							{
								if (unsigned64 != 0 && (!scene->FindEntityByUUID(UUID(unsigned64))
									|| unsigned64 == static_cast<uint64_t>(entity.GetUUID())))
									return Code(ScriptStatus::InvalidArgument);
								value.ConnectedEntity = UUID(unsigned64);
							}
							else return Code(ScriptStatus::InvalidArgument);
							return 0;
						}

					case NativeComponentType::WeldJoint2D:
						{
							if (!entity.HasComponent<WeldJoint2D>()) return Code(ScriptStatus::NotFound);
							auto& value = entity.GetComponent<WeldJoint2D>();
							if (propertyId == WeldJointEnabled && GameplayReadBool(input, boolean)) value.Enabled = boolean;
							else if (propertyId == WeldJointCollideConnected && GameplayReadBool(input, boolean)) value.CollideConnected = boolean;
							else if (propertyId == WeldJointAnchor && GameplayReadVector2(input, vector2)) value.Anchor = vector2;
							else if (propertyId == WeldJointConnectedAnchor && GameplayReadVector2(input, vector2)) value.ConnectedAnchor = vector2;
							else if (propertyId == WeldJointFrequency && GameplayReadFloat(input, number) && number >= 0.0f) value.Frequency = number;
							else if (propertyId == WeldJointDamping && GameplayReadFloat(input, number) && number >= 0.0f && number <= 1.0f) value.Damping = number;
							else if (propertyId == WeldJointConnectedEntity && GameplayReadUInt64(input, unsigned64))
							{
								if (unsigned64 != 0 && (!scene->FindEntityByUUID(UUID(unsigned64))
									|| unsigned64 == static_cast<uint64_t>(entity.GetUUID())))
									return Code(ScriptStatus::InvalidArgument);
								value.ConnectedEntity = UUID(unsigned64);
							}
							else return Code(ScriptStatus::InvalidArgument);
							return 0;
						}
					{
						if (!entity.HasComponent<DistanceJoint2D>()) return Code(ScriptStatus::NotFound);
						auto& value = entity.GetComponent<DistanceJoint2D>();
						if (propertyId == JointEnabled && GameplayReadBool(input, boolean)) value.Enabled = boolean;
						else if (propertyId == JointCollideConnected && GameplayReadBool(input, boolean)) value.CollideConnected = boolean;
						else if (propertyId == JointAnchor && GameplayReadVector2(input, vector2)) value.Anchor = vector2;
						else if (propertyId == JointConnectedAnchor && GameplayReadVector2(input, vector2)) value.ConnectedAnchor = vector2;
						else if (propertyId == JointDistance && GameplayReadFloat(input, number) && number > 0.0f) value.Distance = number;
						else if (propertyId == JointFrequency && GameplayReadFloat(input, number) && number >= 0.0f) value.Frequency = number;
						else if (propertyId == JointDamping && GameplayReadFloat(input, number) && number >= 0.0f && number <= 1.0f) value.Damping = number;
						else if (propertyId == JointConnectedEntity && GameplayReadUInt64(input, unsigned64))
						{
							if (unsigned64 != 0 && (!scene->FindEntityByUUID(UUID(unsigned64))
								|| unsigned64 == static_cast<uint64_t>(entity.GetUUID())))
								return Code(ScriptStatus::InvalidArgument);
							value.ConnectedEntity = UUID(unsigned64);
						}
						else return Code(ScriptStatus::InvalidArgument);
						return 0;
					}
					default: return Code(ScriptStatus::InvalidArgument);
				}
			});
		}

		namespace {

		int32_t GameplaySpriteAnimatorPlayCallback(EntityHandleV1 handle,
			NativeUtf8View clipNameView, int32_t restart) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (restart != 0 && restart != 1)
					return Code(ScriptStatus::InvalidArgument);
				Entity entity = Resolve(handle);
				if (!entity || !entity.HasComponent<SpriteAnimator>()
					|| !entity.HasComponent<SpriteRenderer>())
					return Code(ScriptStatus::NotFound);
				std::string clipName;
				if (!ReadUtf8(clipNameView, clipName) || clipName.empty())
					return Code(ScriptStatus::InvalidArgument);
				auto& animator = entity.GetComponent<SpriteAnimator>();
				auto& renderer = entity.GetComponent<SpriteRenderer>();
				const bool playing = SpriteAnimatorRuntime::Play(animator, renderer,
					clipName, restart != 0);
				// Play applies the first sprite immediately, outside the deferred queue.
				if (playing)
					ScriptEngine::Get().NotifyImmediateMutation();
				return playing ? 1 : 0;
			});
		}

		int32_t GameplaySpriteAnimatorStopCallback(EntityHandleV1 handle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity = Resolve(handle);
				if (!entity || !entity.HasComponent<SpriteAnimator>())
					return Code(ScriptStatus::NotFound);
				SpriteAnimatorRuntime::Stop(entity.GetComponent<SpriteAnimator>());
				ScriptEngine::Get().NotifyImmediateMutation();
				return Code(ScriptStatus::Success);
			});
		}

		int32_t GameplaySpriteAnimatorSetBoolCallback(EntityHandleV1 handle,
			NativeUtf8View parameterView, int32_t value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (value != 0 && value != 1) return Code(ScriptStatus::InvalidArgument);
				Entity entity = Resolve(handle); std::string parameter;
				if (!entity || !entity.HasComponent<SpriteAnimator>())
					return Code(ScriptStatus::NotFound);
				if (!ReadUtf8(parameterView, parameter) || parameter.empty())
					return Code(ScriptStatus::InvalidArgument);
				const bool changed = SpriteAnimatorRuntime::SetBool(
					entity.GetComponent<SpriteAnimator>(), parameter, value != 0);
				if (changed)
					ScriptEngine::Get().NotifyImmediateMutation();
				return changed ? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
			});
		}

		int32_t GameplaySpriteAnimatorSetIntCallback(EntityHandleV1 handle,
			NativeUtf8View parameterView, int32_t value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity = Resolve(handle); std::string parameter;
				if (!entity || !entity.HasComponent<SpriteAnimator>())
					return Code(ScriptStatus::NotFound);
				if (!ReadUtf8(parameterView, parameter) || parameter.empty())
					return Code(ScriptStatus::InvalidArgument);
				const bool changed = SpriteAnimatorRuntime::SetInt(
					entity.GetComponent<SpriteAnimator>(), parameter, value);
				if (changed)
					ScriptEngine::Get().NotifyImmediateMutation();
				return changed ? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
			});
		}

		int32_t GameplaySpriteAnimatorSetFloatCallback(EntityHandleV1 handle,
			NativeUtf8View parameterView, float value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity = Resolve(handle); std::string parameter;
				if (!entity || !entity.HasComponent<SpriteAnimator>())
					return Code(ScriptStatus::NotFound);
				if (!ReadUtf8(parameterView, parameter) || parameter.empty())
					return Code(ScriptStatus::InvalidArgument);
				const bool changed = SpriteAnimatorRuntime::SetFloat(
					entity.GetComponent<SpriteAnimator>(), parameter, value);
				if (changed)
					ScriptEngine::Get().NotifyImmediateMutation();
				return changed ? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
			});
		}

		int32_t GameplaySpriteAnimatorSetTriggerCallback(EntityHandleV1 handle,
			NativeUtf8View parameterView) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity = Resolve(handle); std::string parameter;
				if (!entity || !entity.HasComponent<SpriteAnimator>())
					return Code(ScriptStatus::NotFound);
				if (!ReadUtf8(parameterView, parameter) || parameter.empty())
					return Code(ScriptStatus::InvalidArgument);
				const bool changed = SpriteAnimatorRuntime::SetTrigger(
					entity.GetComponent<SpriteAnimator>(), parameter);
				if (changed)
					ScriptEngine::Get().NotifyImmediateMutation();
				return changed ? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
			});
		}

		int32_t GameplaySpriteAnimatorResetTriggerCallback(EntityHandleV1 handle,
			NativeUtf8View parameterView) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity = Resolve(handle); std::string parameter;
				if (!entity || !entity.HasComponent<SpriteAnimator>())
					return Code(ScriptStatus::NotFound);
				if (!ReadUtf8(parameterView, parameter) || parameter.empty())
					return Code(ScriptStatus::InvalidArgument);
				const bool changed = SpriteAnimatorRuntime::ResetTrigger(
					entity.GetComponent<SpriteAnimator>(), parameter);
				if (changed)
					ScriptEngine::Get().NotifyImmediateMutation();
				return changed ? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
			});
		}

		int32_t GameplaySpriteAnimatorGetCurrentStateCallback(EntityHandleV1 handle,
			uint8_t* buffer, uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Entity entity = Resolve(handle);
				if (!entity || !entity.HasComponent<SpriteAnimator>())
					return Code(ScriptStatus::NotFound);
				return WriteUtf8(std::string(SpriteAnimatorRuntime::CurrentState(
					entity.GetComponent<SpriteAnimator>())), buffer, capacity, required);
			});
		}

		int32_t AbortDeferredCommandBatchCallback(EntityHandleV1 context,
			NativeUtf8View reasonView) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread())
					return Code(ScriptStatus::WrongThread);
				std::string reason;
				if (reasonView.Length > DeferredCommandFailureMaximumBytesV1
					|| !ReadUtf8(reasonView, reason))
					reason = "Managed script callback faulted";
				return ScriptEngine::Get().MarkDeferredCommandBatchFailed(
					context, std::move(reason))
					? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
			});
		}

		}

		NativeDeferredCommandsApiV1 BuildDeferredCommandsApiV1()
		{
			NativeDeferredCommandsApiV1 api;
			api.AbortBatch = &AbortDeferredCommandBatchCallback;
			return api;
		}

		namespace {

		int32_t BeginDeferredCallbackTransactionCallback(
			EntityHandleV1 context, uint64_t* token) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread())
					return Code(ScriptStatus::WrongThread);
				if (!token)
					return Code(ScriptStatus::InvalidArgument);
				*token = 0;
				return ScriptEngine::Get().BeginDeferredCallbackTransaction(
					context, *token)
					? Code(ScriptStatus::Success)
					: Code(ScriptStatus::InvalidState);
			});
		}

		int32_t CompleteDeferredCallbackTransactionCallback(
			uint64_t token) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread())
					return Code(ScriptStatus::WrongThread);
				return ScriptEngine::Get().CompleteDeferredCallbackTransaction(token)
					? Code(ScriptStatus::Success)
					: Code(ScriptStatus::InvalidState);
			});
		}

		}

		NativeDeferredCallbackTransactionsApiV1
			BuildDeferredCallbackTransactionsApiV1()
		{
			NativeDeferredCallbackTransactionsApiV1 api;
			api.BeginCallback = &BeginDeferredCallbackTransactionCallback;
			api.CompleteCallback = &CompleteDeferredCallbackTransactionCallback;
			return api;
		}

		NativeGameplayApiV1 BuildGameplayApiV1()
		{
			NativeGameplayApiV1 api;
			api.CreateEntityDeferred = &GameplayCreateEntityCallback;
			api.FindEntityByName = &GameplayFindEntityCallback;
			api.QueryEntities = &GameplayQueryEntitiesCallback;
			api.GetParent = &GameplayGetParentCallback;
			api.SetParentDeferred = &GameplaySetParentCallback;
			api.GetChildren = &GameplayGetChildrenCallback;
			api.GetActiveSelf = &GameplayGetActiveSelfCallback;
			api.SetActiveSelf = &GameplaySetActiveSelfCallback;
			api.GetActiveInHierarchy = &GameplayGetActiveInHierarchyCallback;
			api.TransformGetLocalPosition = &GameplayGetLocalPositionCallback;
			api.TransformSetLocalPosition = &GameplaySetLocalPositionCallback;
			api.TransformGetLocalRotationEuler = &GameplayGetLocalRotationCallback;
			api.TransformSetLocalRotationEuler = &GameplaySetLocalRotationCallback;
			api.TransformGetLocalScale = &GameplayGetLocalScaleCallback;
			api.TransformSetLocalScale = &GameplaySetLocalScaleCallback;
			api.GetComponentProperty = &GameplayGetComponentPropertyCallback;
			api.SetComponentProperty = &GameplaySetComponentPropertyCallback;
			api.SpriteAnimatorPlay = &GameplaySpriteAnimatorPlayCallback;
			api.SpriteAnimatorStop = &GameplaySpriteAnimatorStopCallback;
			api.SpriteAnimatorSetBool = &GameplaySpriteAnimatorSetBoolCallback;
			api.SpriteAnimatorSetInt = &GameplaySpriteAnimatorSetIntCallback;
			api.SpriteAnimatorSetFloat = &GameplaySpriteAnimatorSetFloatCallback;
			api.SpriteAnimatorSetTrigger = &GameplaySpriteAnimatorSetTriggerCallback;
			api.SpriteAnimatorResetTrigger = &GameplaySpriteAnimatorResetTriggerCallback;
			api.SpriteAnimatorGetCurrentState =
				&GameplaySpriteAnimatorGetCurrentStateCallback;
			return api;
		}

	}

}
