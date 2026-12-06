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

		int32_t EntityIsAliveCallback(EntityHandleV1 handle) noexcept
		{
			return Guard([&]()
			{
				bool alive = false;
				return ScriptEngine::Get().GetProjectedEntityLiveness(handle, alive)
					? (alive ? 1 : 0) : 0;
			});
		}

		int32_t EntityGetNameCallback(EntityHandleV1 handle, uint8_t* buffer,
			uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				std::string name;
				return ScriptEngine::Get().GetProjectedEntityName(handle, name)
					? WriteUtf8(name, buffer, capacity, required)
					: Code(ScriptStatus::NotFound);
			});
		}

		int32_t EntitySetNameCallback(EntityHandleV1 handle, NativeUtf8View value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				std::string name;
				if (!ReadUtf8(value, name) || name.empty())
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument, "Entity name is invalid");
				return ScriptEngine::Get().QueueSetEntityName(handle, std::move(name))
					? Code(ScriptStatus::Success)
					: RejectDeferredMutation(handle, ScriptStatus::NotFound,
						"Entity name target is unavailable");
			});
		}

		int32_t EntityGetTagCallback(EntityHandleV1 handle, uint8_t* buffer,
			uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				std::string tag;
				return ScriptEngine::Get().GetProjectedGameplayTag(handle, tag)
					? WriteUtf8(tag, buffer, capacity, required)
					: Code(ScriptStatus::NotFound);
			});
		}

		int32_t EntitySetTagCallback(EntityHandleV1 handle, NativeUtf8View value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				std::string tag;
				if (!ReadUtf8(value, tag) || tag.empty())
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument, "Gameplay tag is invalid");
				return ScriptEngine::Get().QueueSetGameplayTag(handle, std::move(tag))
					? Code(ScriptStatus::Success)
					: RejectDeferredMutation(handle, ScriptStatus::NotFound,
						"Gameplay tag target is unavailable");
			});
		}

		int32_t EntityGetLayerCallback(EntityHandleV1 handle, uint32_t* layer) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!layer) return Code(ScriptStatus::InvalidArgument);
				return ScriptEngine::Get().GetProjectedLayer(handle, *layer)
					? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
			});
		}

		int32_t EntitySetLayerCallback(EntityHandleV1 handle, uint32_t layer) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return ScriptEngine::Get().QueueSetLayer(handle, layer)
					? Code(ScriptStatus::Success)
					: RejectDeferredMutation(handle, ScriptStatus::InvalidArgument,
						"Entity layer target or value is invalid");
			});
		}

		int32_t DestroyEntityDeferredCallback(EntityHandleV1 handle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return ScriptEngine::Get().QueueDestroyEntity(handle)
					? Code(ScriptStatus::Success)
					: RejectDeferredMutation(handle, ScriptStatus::NotFound,
						"Entity destroy target is unavailable");
			});
		}

		int32_t HasComponentCallback(EntityHandleV1 handle, int32_t componentType) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				const NativeComponentType type = static_cast<NativeComponentType>(componentType);
				switch (type)
				{
					case NativeComponentType::Transform:
					case NativeComponentType::Rigidbody2D:
					case NativeComponentType::BoxCollider2D:
					case NativeComponentType::CircleCollider2D:
					case NativeComponentType::DistanceJoint2D:
					case NativeComponentType::RevoluteJoint2D:
					case NativeComponentType::WeldJoint2D:
					case NativeComponentType::SpriteRenderer:
					case NativeComponentType::Camera:
					case NativeComponentType::SpriteAnimator:
						break;
					default: return Code(ScriptStatus::InvalidArgument);
				}
				bool present = false;
				return ScriptEngine::Get().GetProjectedComponentPresence(handle, type, present)
					? (present ? 1 : 0) : Code(ScriptStatus::NotFound);
			});
		}

		int32_t AddComponentDeferredCallback(EntityHandleV1 handle, int32_t type) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return ScriptEngine::Get().QueueAddComponent(handle,
					static_cast<NativeComponentType>(type)) ? Code(ScriptStatus::Success)
					: RejectDeferredMutation(handle, ScriptStatus::InvalidArgument,
						"Component add target or type is invalid");
			});
		}

		int32_t RemoveComponentDeferredCallback(EntityHandleV1 handle, int32_t type) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return ScriptEngine::Get().QueueRemoveComponent(handle,
					static_cast<NativeComponentType>(type)) ? Code(ScriptStatus::Success)
					: RejectDeferredMutation(handle, ScriptStatus::InvalidArgument,
						"Component remove target or type is invalid");
			});
		}

		int32_t GetTransformVector(EntityHandleV1 handle, NativeVector3* output,
			uint32_t propertyId) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!output) return Code(ScriptStatus::InvalidArgument);
				return ScriptEngine::Get().GetProjectedTransformProperty(
					handle, propertyId, *output)
					? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
			});
		}

		int32_t SetTransformVector(EntityHandleV1 handle, NativeVector3 input,
			uint32_t propertyId) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!std::isfinite(input.X) || !std::isfinite(input.Y)
					|| !std::isfinite(input.Z))
					return RejectDeferredMutation(handle,
						ScriptStatus::InvalidArgument, "Transform value is not finite");
				NativePropertyValueV1 value{};
				value.Kind = static_cast<uint32_t>(NativePropertyKindV1::Vector3);
				value.Vector = { input.X, input.Y, input.Z, 0.0f };
				return ScriptEngine::Get().QueueSetComponentProperty(handle,
					NativeComponentType::Transform, propertyId, value)
					? Code(ScriptStatus::Success)
					: RejectDeferredMutation(handle, ScriptStatus::NotFound,
						"Transform target is unavailable");
			});
		}

		int32_t TransformGetPositionCallback(EntityHandleV1 h, NativeVector3* v) noexcept
		{ return GetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::Translation)); }
		int32_t TransformSetPositionCallback(EntityHandleV1 h, NativeVector3 v) noexcept
		{ return SetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::Translation)); }
		int32_t TransformGetRotationCallback(EntityHandleV1 h, NativeVector3* v) noexcept
		{ return GetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::Rotation)); }
		int32_t TransformSetRotationCallback(EntityHandleV1 h, NativeVector3 v) noexcept
		{ return SetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::Rotation)); }
		int32_t TransformGetScaleCallback(EntityHandleV1 h, NativeVector3* v) noexcept
		{ return GetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::Scale)); }
		int32_t TransformSetScaleCallback(EntityHandleV1 h, NativeVector3 v) noexcept
		{ return SetTransformVector(h, v, static_cast<uint32_t>(
			ComponentIds::TransformProperties::Scale)); }

		int32_t TransformGetWorldMatrixCallback(EntityHandleV1 handle,
			NativeMatrix4* value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!value) return Code(ScriptStatus::InvalidArgument);
				NativeVector3 translation{}, rotation{}, scale{};
				if (!ScriptEngine::Get().GetProjectedTransformProperty(handle,
						static_cast<uint32_t>(
							ComponentIds::TransformProperties::Translation),
						translation)
					|| !ScriptEngine::Get().GetProjectedTransformProperty(handle,
						static_cast<uint32_t>(
							ComponentIds::TransformProperties::Rotation),
						rotation)
					|| !ScriptEngine::Get().GetProjectedTransformProperty(handle,
						static_cast<uint32_t>(
							ComponentIds::TransformProperties::Scale),
						scale))
					return Code(ScriptStatus::NotFound);
				const glm::mat4 matrix = Math::ComposeTransform(ToGlm(translation),
					ToGlm(rotation), ToGlm(scale));
				std::memcpy(value->Values, glm::value_ptr(matrix),
					sizeof(value->Values));
				return Code(ScriptStatus::Success);
			});
		}

		NativeTextureAssetsApiV1 BuildTextureAssetsApiV1()
		{
			NativeTextureAssetsApiV1 api;
			api.RequestLoad = +[](uint64_t handle, uint32_t* state) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!state) return Code(ScriptStatus::InvalidArgument);
					*state = static_cast<uint32_t>(AssetManager::Get().RequestTextureLoad(AssetHandle(handle)));
					return Code(ScriptStatus::Success);
				});
			};
			api.GetLoadState = +[](uint64_t handle, uint32_t* state) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!state) return Code(ScriptStatus::InvalidArgument);
					*state = static_cast<uint32_t>(AssetManager::Get().GetTextureLoadState(AssetHandle(handle)));
					return Code(ScriptStatus::Success);
				});
			};
			api.GetLoadError = +[](uint64_t handle, uint8_t* buffer, uint32_t capacity, uint32_t* required) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					return WriteUtf8(AssetManager::Get().GetTextureLoadError(AssetHandle(handle)),
						buffer, capacity, required);
				});
			};
			return api;
		}

		NativeSceneApiV1 BuildSceneApiV1()
		{
			NativeSceneApiV1 api;
			api.RequestLoad = +[](uint64_t handle, int32_t index, uint32_t mode, int32_t asynchronous) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					auto* manager = SceneManager::GetRuntime();
					if (!manager) return Code(ScriptStatus::Unavailable);
					if (mode > 1 || (!handle && index < 0)) return 0;
					const auto loadMode = static_cast<SceneLoadMode>(mode);
					const bool result = asynchronous
						? (handle ? manager->RequestLoadSceneAsync(AssetHandle(handle), loadMode) : manager->RequestLoadSceneAsync(static_cast<uint32_t>(index), loadMode))
						: (handle ? manager->RequestLoadScene(AssetHandle(handle), loadMode) : manager->RequestLoadScene(static_cast<uint32_t>(index), loadMode));
					return result ? 1 : 0;
				});
			};
			api.RequestUnload = +[](uint64_t handle) noexcept -> int32_t
			{
				return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); auto* manager = SceneManager::GetRuntime(); return manager ? (manager->RequestUnloadScene(AssetHandle(handle)) ? 1 : 0) : Code(ScriptStatus::Unavailable); });
			};
			api.SetActive = +[](uint64_t handle) noexcept -> int32_t
			{
				return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); auto* manager = SceneManager::GetRuntime(); return manager ? (manager->SetActiveScene(AssetHandle(handle)) ? 1 : 0) : Code(ScriptStatus::Unavailable); });
			};
			api.SetPersistent = +[](EntityHandleV1 entity, int32_t persistent) noexcept -> int32_t
			{
				return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); auto* manager = SceneManager::GetRuntime(); return manager ? (manager->SetEntityPersistent(ScriptEngine::Get().ResolveEntity(entity), persistent != 0) ? 1 : 0) : Code(ScriptStatus::Unavailable); });
			};
			api.GetLoadStatus = +[](uint32_t* state, float* progress, int32_t* allow) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!state || !progress || !allow) return Code(ScriptStatus::InvalidArgument);
					auto* manager = SceneManager::GetRuntime();
					if (!manager) return Code(ScriptStatus::Unavailable);
					*state = static_cast<uint32_t>(manager->GetLoadState()); *progress = manager->GetLoadProgress(); *allow = manager->GetAllowSceneActivation() ? 1 : 0;
					return Code(ScriptStatus::Success);
				});
			};
			api.SetAllowActivation = +[](int32_t allow) noexcept -> int32_t
			{
				return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); auto* manager = SceneManager::GetRuntime(); if (!manager) return Code(ScriptStatus::Unavailable); manager->SetAllowSceneActivation(allow != 0); return Code(ScriptStatus::Success); });
			};
			api.CancelLoad = +[]() noexcept -> int32_t
			{
				return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); auto* manager = SceneManager::GetRuntime(); return manager ? (manager->CancelPendingLoad() ? 1 : 0) : Code(ScriptStatus::Unavailable); });
			};
			api.GetLoadedScenes = +[](uint64_t* handles, uint32_t capacity, uint32_t* required) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!required) return Code(ScriptStatus::InvalidArgument);
					auto* manager = SceneManager::GetRuntime();
					if (!manager) return Code(ScriptStatus::Unavailable);
					const auto& loaded = manager->GetLoadedSceneHandles();
					*required = static_cast<uint32_t>(loaded.size());
					if (capacity < loaded.size() || (!handles && !loaded.empty())) return Code(ScriptStatus::BufferTooSmall);
					for (size_t index = 0; index < loaded.size(); ++index) handles[index] = static_cast<uint64_t>(loaded[index]);
					return Code(ScriptStatus::Success);
				});
			};
			api.GetLastError = +[](uint8_t* buffer, uint32_t capacity, uint32_t* required) noexcept -> int32_t
			{
				return Guard([&]()
				{
					if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
					if (!required) return Code(ScriptStatus::InvalidArgument);
					auto* manager = SceneManager::GetRuntime();
					if (!manager) return Code(ScriptStatus::Unavailable);
					const auto& error = manager->GetLastError(); *required = static_cast<uint32_t>(error.size());
					if (capacity < error.size() || (!buffer && !error.empty())) return Code(ScriptStatus::BufferTooSmall);
					if (!error.empty()) std::memcpy(buffer, error.data(), error.size());
					return Code(ScriptStatus::Success);
				});
			};
			return api;
		}

		int32_t RigidbodyGetVelocityCallback(EntityHandleV1 handle, NativeVector2* value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Scene* scene = ResolveScene(handle); if (!scene || !value) return Code(ScriptStatus::NotFound);
				auto velocity = scene->GetLinearVelocity2D(UUID(handle.EntityId));
				if (!velocity) return Code(ScriptStatus::InvalidState);
				*value = ToNative(*velocity); return 0;
			});
		}

		int32_t RigidbodySetVelocityCallback(EntityHandleV1 handle, NativeVector2 value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Scene* s=ResolveScene(handle); return s && s->SetLinearVelocity2D(UUID(handle.EntityId),ToGlm(value)) ? 0 : Code(ScriptStatus::InvalidState); }); }
		int32_t RigidbodyApplyForceCallback(EntityHandleV1 handle, NativeVector2 value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Scene* s=ResolveScene(handle); return s && s->ApplyForce2D(UUID(handle.EntityId),ToGlm(value)) ? 0 : Code(ScriptStatus::InvalidState); }); }
		int32_t RigidbodyApplyImpulseCallback(EntityHandleV1 handle, NativeVector2 value) noexcept
		{ return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); Scene* s=ResolveScene(handle); return s && s->ApplyLinearImpulse2D(UUID(handle.EntityId),ToGlm(value)) ? 0 : Code(ScriptStatus::InvalidState); }); }

		int32_t PhysicsRaycastCallback(EntityHandleV1 context, NativeVector2 start,
			NativeVector2 end, uint32_t mask, int32_t triggers, NativeRaycastHit2D* value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Scene* scene = ResolveScene(context); if (!scene || !value) return Code(ScriptStatus::InvalidArgument);
				auto hit = scene->Raycast2D(ToGlm(start), ToGlm(end), static_cast<uint16_t>(mask), triggers != 0);
				if (!hit) return Code(ScriptStatus::NotFound);
				value->Entity = { context.SceneSessionId, static_cast<uint64_t>(hit->EntityID), context.RuntimeGeneration };
				value->Point = ToNative(hit->Point); value->Normal = ToNative(hit->Normal);
				value->Fraction = hit->Fraction; value->IsTrigger = hit->IsTrigger ? 1 : 0;
				value->CollisionLayer = hit->CollisionLayer; return 0;
			});
		}

		int32_t PhysicsQueryAabbCallback(EntityHandleV1 context, NativeVector2 minimum,
			NativeVector2 maximum, uint32_t mask, int32_t triggers,
			NativePhysicsQueryHit2D* output, uint32_t capacity, uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				Scene* scene = ResolveScene(context); if (!scene || !required) return Code(ScriptStatus::InvalidArgument);
				auto hits = scene->QueryAABB2D(ToGlm(minimum), ToGlm(maximum),
					static_cast<uint16_t>(mask), triggers != 0);
				if (hits.size() > std::numeric_limits<uint32_t>::max()) return Code(ScriptStatus::InvalidState);
				*required = static_cast<uint32_t>(hits.size());
				const uint32_t writeCount = std::min(capacity, *required);
				if (writeCount != 0 && !output) return Code(ScriptStatus::InvalidArgument);
				for (uint32_t i = 0; i < writeCount; ++i)
				{
					output[i].Entity = { context.SceneSessionId, static_cast<uint64_t>(hits[i].EntityID), context.RuntimeGeneration };
					output[i].IsTrigger = hits[i].IsTrigger ? 1 : 0;
					output[i].CollisionLayer = hits[i].CollisionLayer;
				}
				return capacity < *required ? Code(ScriptStatus::BufferTooSmall) : 0;
			});
		}

		int32_t AssetIsValidCallback(uint64_t handle) noexcept
		{
			return Guard([&]()
			{
				if (handle == 0) return 0;
				AssetManager& assets = AssetManager::Get();
				if (const AssetMetadata* metadata = assets.GetRegistry().GetMetadata(AssetHandle(handle)))
					return !metadata->IsMissing ? 1 : 0;
				if (const AssetSubAsset* child =
					assets.GetRegistry().GetSubAsset(AssetHandle(handle)))
					return child->Type != AssetType::None ? 1 : 0;
				if (!assets.IsCookedPackageMounted()) return 0;
				AssetType type = AssetType::None; std::vector<uint8_t> bytes;
				return assets.ReadAssetBytes(AssetHandle(handle), bytes, &type) ? 1 : 0;
			});
		}

		int32_t AssetGetTypeCallback(uint64_t handle, int32_t* output) noexcept
		{
			return Guard([&]()
			{
				if (!output || handle == 0) return Code(ScriptStatus::InvalidArgument);
				AssetManager& assets = AssetManager::Get(); AssetType type = AssetType::None;
				if (const AssetMetadata* metadata = assets.GetRegistry().GetMetadata(AssetHandle(handle))) type = metadata->Type;
				else if (const AssetSubAsset* child = assets.GetRegistry().GetSubAsset(AssetHandle(handle))) type = child->Type;
				else { std::vector<uint8_t> bytes; if (!assets.ReadAssetBytes(AssetHandle(handle), bytes, &type)) return Code(ScriptStatus::NotFound); }
				*output = static_cast<int32_t>(type); return 0;
			});
		}

		int32_t BehaviourGetEnabledCallback(uint64_t handle) noexcept
		{
			return Guard([&]() { bool enabled=false; return ScriptEngine::Get().GetBehaviourEnabled(handle,enabled) ? (enabled?1:0) : Code(ScriptStatus::NotFound); });
		}

		int32_t BehaviourSetEnabledCallback(uint64_t handle, int32_t enabled) noexcept
		{
			return Guard([&]() { if (!RequireMainThread()) return Code(ScriptStatus::WrongThread); return ScriptEngine::Get().QueueBehaviourEnabled(handle,enabled!=0) ? 0 : Code(ScriptStatus::NotFound); });
		}

		int32_t BehaviourRemoveCallback(uint64_t handle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				return ScriptEngine::Get().QueueRemoveBehaviour(handle)
					? Code(ScriptStatus::Success) : Code(ScriptStatus::NotFound);
			});
		}

		int32_t SceneGetActiveHandleCallback(uint64_t* sceneHandle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!sceneHandle) return Code(ScriptStatus::InvalidArgument);
				SceneManager* manager = SceneManager::GetRuntime();
				if (!manager) return Code(ScriptStatus::Unavailable);
				*sceneHandle = static_cast<uint64_t>(manager->GetActiveSceneHandle());
				return Code(ScriptStatus::Success);
			});
		}

		int32_t SceneGetActiveBuildIndexCallback(int32_t* buildIndex) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!buildIndex) return Code(ScriptStatus::InvalidArgument);
				SceneManager* manager = SceneManager::GetRuntime();
				if (!manager) return Code(ScriptStatus::Unavailable);
				*buildIndex = manager->GetActiveBuildIndex();
				return Code(ScriptStatus::Success);
			});
		}

		int32_t SceneRequestLoadHandleCallback(uint64_t sceneHandle) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				SceneManager* manager = SceneManager::GetRuntime();
				if (!manager) return Code(ScriptStatus::Unavailable);
				if (sceneHandle == 0) return 0;
				return manager->RequestLoadScene(AssetHandle(sceneHandle)) ? 1 : 0;
			});
		}

		int32_t SceneRequestLoadIndexCallback(int32_t buildIndex) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				SceneManager* manager = SceneManager::GetRuntime();
				if (!manager) return Code(ScriptStatus::Unavailable);
				if (buildIndex < 0) return 0;
				return manager->RequestLoadScene(static_cast<uint32_t>(buildIndex)) ? 1 : 0;
			});
		}

		int32_t SceneRequestReloadCallback() noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				SceneManager* manager = SceneManager::GetRuntime();
				if (!manager) return Code(ScriptStatus::Unavailable);
				return manager->RequestReload() ? 1 : 0;
			});
		}

		int32_t PrefabInstantiateDeferredCallback(EntityHandleV1 context,
			uint64_t prefabHandle, NativeVector3 worldPosition,
			EntityHandleV1 parent) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (prefabHandle == 0 || !std::isfinite(worldPosition.X)
					|| !std::isfinite(worldPosition.Y)
					|| !std::isfinite(worldPosition.Z))
					return RejectDeferredMutation(context,
						ScriptStatus::InvalidArgument,
						"Prefab handle or world position is invalid");
				return ScriptEngine::Get().QueueInstantiatePrefab(context,
					prefabHandle, worldPosition, parent) ? 1
					: RejectDeferredMutation(context, ScriptStatus::InvalidArgument,
						"Prefab context or parent is unavailable");
			});
		}

	}

}
