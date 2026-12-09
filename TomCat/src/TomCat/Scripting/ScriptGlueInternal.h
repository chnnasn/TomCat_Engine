#pragma once

// Private to the ScriptGlue*.cpp translation units. Declares the helpers and
// native callbacks that are defined in one ScriptGlue*.cpp file and used by
// another. Not part of the public scripting API; do not include elsewhere.

#include "ScriptTypes.h"
#include "ScriptEngine.h"
#include "TomCat/Core/Log.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Entity.h"

#include <cstdint>
#include <exception>
#include <string>
#include <string_view>

#include <glm/glm.hpp>

namespace TomCat::Scripting {

	namespace detail {

		inline int32_t Code(ScriptStatus status)
		{
			return static_cast<int32_t>(status);
		}

		template<typename Callback>
		int32_t Guard(Callback&& callback) noexcept
		{
			try
			{
				return callback();
			}
			catch (const std::exception& error)
			{
				TC_Core_Error("NativeApiV1 callback failed: {0}", error.what());
				return Code(ScriptStatus::InvalidState);
			}
			catch (...)
			{
				TC_Core_Error("NativeApiV1 callback failed with an unknown exception");
				return Code(ScriptStatus::InvalidState);
			}
		}

		inline bool RequireMainThread()
		{
			return ScriptEngine::Get().IsMainThread();
		}

		inline NativeVector2 ToNative(const glm::vec2& value) { return { value.x, value.y }; }
		inline NativeVector3 ToNative(const glm::vec3& value) { return { value.x, value.y, value.z }; }
		inline glm::vec2 ToGlm(NativeVector2 value) { return { value.X, value.Y }; }
		inline glm::vec3 ToGlm(NativeVector3 value) { return { value.X, value.Y, value.Z }; }

		// Defined once in ScriptGlue.cpp.
		extern thread_local bool ApplyComponentPropertyImmediately;

		// ScriptGlue.cpp: shared helpers.
		int32_t RejectDeferredMutation(const EntityHandleV1& context,
			ScriptStatus status, std::string reason);
		bool IsValidUtf8(std::string_view value);
		bool ReadUtf8(NativeUtf8View value, std::string& result);
		int32_t WriteUtf8(const std::string& value, uint8_t* buffer,
			uint32_t capacity, uint32_t* required);
		Entity Resolve(EntityHandleV1 handle);
		Scene* ResolveScene(EntityHandleV1 handle);

		// ScriptGlueScene.cpp: frozen NativeApiV1 entity, transform, Physics2D,
		// asset, behaviour, scene and prefab callbacks; texture asset and scene tables.
		int32_t EntityIsAliveCallback(EntityHandleV1 handle) noexcept;
		int32_t EntityGetNameCallback(EntityHandleV1 handle, uint8_t* buffer,
			uint32_t capacity, uint32_t* required) noexcept;
		int32_t EntitySetNameCallback(EntityHandleV1 handle, NativeUtf8View value) noexcept;
		int32_t EntityGetTagCallback(EntityHandleV1 handle, uint8_t* buffer,
			uint32_t capacity, uint32_t* required) noexcept;
		int32_t EntitySetTagCallback(EntityHandleV1 handle, NativeUtf8View value) noexcept;
		int32_t EntityGetLayerCallback(EntityHandleV1 handle, uint32_t* layer) noexcept;
		int32_t EntitySetLayerCallback(EntityHandleV1 handle, uint32_t layer) noexcept;
		int32_t DestroyEntityDeferredCallback(EntityHandleV1 handle) noexcept;
		int32_t HasComponentCallback(EntityHandleV1 handle, int32_t componentType) noexcept;
		int32_t AddComponentDeferredCallback(EntityHandleV1 handle, int32_t type) noexcept;
		int32_t RemoveComponentDeferredCallback(EntityHandleV1 handle, int32_t type) noexcept;
		int32_t GetTransformVector(EntityHandleV1 handle, NativeVector3* output,
			uint32_t propertyId) noexcept;
		int32_t SetTransformVector(EntityHandleV1 handle, NativeVector3 input,
			uint32_t propertyId) noexcept;
		int32_t TransformGetPositionCallback(EntityHandleV1 h, NativeVector3* v) noexcept;
		int32_t TransformSetPositionCallback(EntityHandleV1 h, NativeVector3 v) noexcept;
		int32_t TransformGetRotationCallback(EntityHandleV1 h, NativeVector3* v) noexcept;
		int32_t TransformSetRotationCallback(EntityHandleV1 h, NativeVector3 v) noexcept;
		int32_t TransformGetScaleCallback(EntityHandleV1 h, NativeVector3* v) noexcept;
		int32_t TransformSetScaleCallback(EntityHandleV1 h, NativeVector3 v) noexcept;
		int32_t TransformGetWorldMatrixCallback(EntityHandleV1 handle,
			NativeMatrix4* value) noexcept;
		NativeTextureAssetsApiV1 BuildTextureAssetsApiV1();
		NativeSceneApiV1 BuildSceneApiV1();
		int32_t RigidbodyGetVelocityCallback(EntityHandleV1 handle, NativeVector2* value) noexcept;
		int32_t RigidbodySetVelocityCallback(EntityHandleV1 handle, NativeVector2 value) noexcept;
		int32_t RigidbodyApplyForceCallback(EntityHandleV1 handle, NativeVector2 value) noexcept;
		int32_t RigidbodyApplyImpulseCallback(EntityHandleV1 handle, NativeVector2 value) noexcept;
		int32_t PhysicsRaycastCallback(EntityHandleV1 context, NativeVector2 start,
			NativeVector2 end, uint32_t mask, int32_t triggers, NativeRaycastHit2D* value) noexcept;
		int32_t PhysicsQueryAabbCallback(EntityHandleV1 context, NativeVector2 minimum,
			NativeVector2 maximum, uint32_t mask, int32_t triggers,
			NativePhysicsQueryHit2D* output, uint32_t capacity, uint32_t* required) noexcept;
		int32_t AssetIsValidCallback(uint64_t handle) noexcept;
		int32_t AssetGetTypeCallback(uint64_t handle, int32_t* output) noexcept;
		int32_t BehaviourGetEnabledCallback(uint64_t handle) noexcept;
		int32_t BehaviourSetEnabledCallback(uint64_t handle, int32_t enabled) noexcept;
		int32_t BehaviourRemoveCallback(uint64_t handle) noexcept;
		int32_t SceneGetActiveHandleCallback(uint64_t* sceneHandle) noexcept;
		int32_t SceneGetActiveBuildIndexCallback(int32_t* buildIndex) noexcept;
		int32_t SceneRequestLoadHandleCallback(uint64_t sceneHandle) noexcept;
		int32_t SceneRequestLoadIndexCallback(int32_t buildIndex) noexcept;
		int32_t SceneRequestReloadCallback() noexcept;
		int32_t PrefabInstantiateDeferredCallback(EntityHandleV1 context,
			uint64_t prefabHandle, NativeVector3 worldPosition,
			EntityHandleV1 parent) noexcept;

		// ScriptGlueApplication.cpp: input, input events, application paths,
		// application and save data tables.
		int32_t InputIsKeyHeldCallback(uint32_t key) noexcept;
		int32_t InputWasKeyPressedCallback(uint32_t key) noexcept;
		int32_t InputWasKeyReleasedCallback(uint32_t key) noexcept;
		int32_t InputGetMousePositionCallback(NativeVector2* value) noexcept;
		int32_t InputGetMouseDeltaCallback(NativeVector2* value) noexcept;
		int32_t InputGetModifiersCallback(uint32_t* value) noexcept;
		NativeInputApiV1 BuildInputApiV1();
		NativeInputEventsApiV1 BuildInputEventsApiV1();
		NativeApplicationPathsApiV1 BuildApplicationPathsApiV1();
		NativeApplicationApiV1 BuildApplicationApiV1();
		NativeSaveDataApiV1 BuildSaveDataApiV1();

		// ScriptGlueComponents.cpp: registered component property, string
		// property and schema tables.
		const PropertyDescriptor* FindProperty(const ComponentDescriptor& component,
			uint64_t propertyId);
		bool WriteNativeProperty(PropertyKind kind, const PropertyValue& source,
			NativePropertyValueV1& output);
		const ComponentDescriptor* FindScriptComponent(uint64_t typeId);
		int32_t ComponentSetPropertyCallback(EntityHandleV1 handle, uint64_t typeId,
			uint64_t propertyId, NativePropertyValueV1 value) noexcept;
		NativeComponentApiV1 BuildComponentApiV1();
		int32_t ComponentStringSetPropertyCallback(EntityHandleV1 handle,
			uint64_t typeId, uint64_t propertyId, NativeUtf8View value) noexcept;
		NativeComponentStringApiV1 BuildComponentStringApiV1();
		NativeComponentSchemaApiV1 BuildComponentSchemaApiV1();

		// ScriptGlueAudioUI.cpp: audio, audio spatial/one-shot/bus/mixer,
		// runtime UI, mouse injection and runtime services tables.
		NativeAudioBusApiV1 BuildAudioBusApiV1();
		NativeAudioMixerApiV1 BuildAudioMixerApiV1();
		NativeAudioApiV1 BuildAudioApiV1();
		NativeAudioSpatialApiV1 BuildAudioSpatialApiV1();
		NativeAudioOneShotApiV1 BuildAudioOneShotApiV1();
		NativeMouseInjectionApiV1 BuildMouseInjectionApiV1();
		NativeRuntimeServicesApiV1 BuildRuntimeServicesApiV1();
		NativeRuntimeUIApiV1 BuildRuntimeUIApiV1();

		// ScriptGlueGraphics.cpp: render backend name and RHI device
		// capability tables.
		NativeGraphicsApiV1 BuildGraphicsApiV1();

		// ScriptGlueGameplay.cpp: gameplay entity, hierarchy, property and
		// sprite animator tables; deferred command and callback transaction tables.
		EntityHandleV1 ToHandle(const EntityHandleV1& context, Entity entity);
		int32_t GameplaySetComponentPropertyCallback(EntityHandleV1 handle,
			int32_t componentType, uint32_t propertyId,
			NativePropertyValueV1 input) noexcept;
		NativeDeferredCommandsApiV1 BuildDeferredCommandsApiV1();
		NativeDeferredCallbackTransactionsApiV1
			BuildDeferredCallbackTransactionsApiV1();
		NativeGameplayApiV1 BuildGameplayApiV1();

	}

}
