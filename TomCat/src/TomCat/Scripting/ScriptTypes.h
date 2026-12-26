#pragma once

#include "TomCat/Runtime/RuntimeCompatibility.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

#if defined(_WIN32)
	#define TC_SCRIPT_CALL __cdecl
#else
	#define TC_SCRIPT_CALL
#endif

namespace TomCat::Scripting {

	inline constexpr uint32_t NativeApiVersion = RuntimeCompatibility::NativeApiVersion;
	inline constexpr uint32_t ManagedApiVersion = RuntimeCompatibility::ManagedApiVersion;
	inline constexpr uint32_t ScriptManifestVersion =
		RuntimeCompatibility::ScriptManifestVersion;

	enum class ScriptStatus : int32_t
	{
		Success = 0,
		InvalidArgument = -1,
		InvalidState = -2,
		NotFound = -3,
		VersionMismatch = -4,
		ManagedException = -5,
		BufferTooSmall = -6,
		WrongThread = -7,
		Unavailable = -8
	};

	struct NativeByteView
	{
		const uint8_t* Data = nullptr;
		uint64_t Length = 0;
	};

	using NativeUtf8View = NativeByteView;

	struct EntityHandleV1
	{
		uint64_t SceneSessionId = 0;
		uint64_t EntityId = 0;
		uint64_t RuntimeGeneration = 0;
	};

	struct ScriptInstanceHandleV1
	{
		uint64_t Value = 0;
	};

	struct NativeVector2
	{
		float X = 0.0f;
		float Y = 0.0f;
	};

	struct NativeVector3
	{
		float X = 0.0f;
		float Y = 0.0f;
		float Z = 0.0f;
	};

	struct NativeVector4
	{
		float X = 0.0f;
		float Y = 0.0f;
		float Z = 0.0f;
		float W = 0.0f;
	};

	struct NativeMatrix4
	{
		float Values[16]{};
	};

	struct NativeDiagnosticV1
	{
		int32_t Severity = 0;
		int32_t Reserved = 0;
		NativeUtf8View Message;
		NativeUtf8View File;
		int32_t Line = 0;
		int32_t Column = 0;
	};

	struct NativeRaycastHit2D
	{
		EntityHandleV1 Entity;
		NativeVector2 Point;
		NativeVector2 Normal;
		float Fraction = 0.0f;
		int32_t IsTrigger = 0;
		uint32_t CollisionLayer = 0;
	};

	struct NativePhysicsQueryHit2D
	{
		EntityHandleV1 Entity;
		int32_t IsTrigger = 0;
		uint32_t CollisionLayer = 0;
	};

	enum class NativeComponentType : int32_t
	{
		Transform = 1,
		Rigidbody2D = 2,
		BoxCollider2D = 3,
		CircleCollider2D = 4,
		DistanceJoint2D = 5,
		SpriteRenderer = 6,
		Camera = 7,
		SpriteAnimator = 8,
		RevoluteJoint2D = 9,
		WeldJoint2D = 10
	};

	struct NativeScriptAttachmentV1
	{
		EntityHandleV1 Entity;
		uint64_t AttachmentId = 0;
		uint64_t ScriptAsset = 0;
		int32_t Enabled = 0;
		int32_t Reserved = 0;
	};

	enum class NativePhysicsEventKind : uint32_t
	{
		CollisionEnter = 0,
		CollisionExit = 1,
		TriggerEnter = 2,
		TriggerExit = 3,
		CollisionEnter3D = 4,
		CollisionStay3D = 5,
		CollisionExit3D = 6,
		TriggerEnter3D = 7,
		TriggerStay3D = 8,
		TriggerExit3D = 9
	};

	struct NativePhysicsEventV1
	{
		uint32_t Kind = 0;
		uint32_t Reserved = 0;
		EntityHandleV1 EntityA;
		EntityHandleV1 EntityB;
		NativeVector3 ContactPoint{};
		NativeVector3 ContactNormal{};
		NativeVector3 RelativeVelocity{};
		float Impulse = 0.0f;
	};

	using MetadataReceiverV1 = int32_t(TC_SCRIPT_CALL*)(
		const NativeByteView* bytes, uint64_t receiverToken);

	struct NativeApiV1
	{
		uint32_t Version = NativeApiVersion;
		uint32_t Size = sizeof(NativeApiV1);

		int32_t(TC_SCRIPT_CALL* Log)(int32_t level, const NativeUtf8View* message) = nullptr;
		int32_t(TC_SCRIPT_CALL* EmitDiagnostic)(const NativeDiagnosticV1* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* IsMainThread)() = nullptr;
		int32_t(TC_SCRIPT_CALL* EntityIsAlive)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* EntityGetName)(EntityHandleV1 entity, uint8_t* buffer,
			uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* EntitySetName)(EntityHandleV1 entity, NativeUtf8View value) = nullptr;
		int32_t(TC_SCRIPT_CALL* EntityGetTag)(EntityHandleV1 entity, uint8_t* buffer,
			uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* EntitySetTag)(EntityHandleV1 entity, NativeUtf8View value) = nullptr;
		int32_t(TC_SCRIPT_CALL* EntityGetLayer)(EntityHandleV1 entity, uint32_t* layer) = nullptr;
		int32_t(TC_SCRIPT_CALL* EntitySetLayer)(EntityHandleV1 entity, uint32_t layer) = nullptr;
		int32_t(TC_SCRIPT_CALL* DestroyEntityDeferred)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* HasComponent)(EntityHandleV1 entity, int32_t componentType) = nullptr;
		int32_t(TC_SCRIPT_CALL* AddComponentDeferred)(EntityHandleV1 entity, int32_t componentType) = nullptr;
		int32_t(TC_SCRIPT_CALL* RemoveComponentDeferred)(EntityHandleV1 entity, int32_t componentType) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformGetPosition)(EntityHandleV1 entity, NativeVector3* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformSetPosition)(EntityHandleV1 entity, NativeVector3 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformGetRotationEuler)(EntityHandleV1 entity, NativeVector3* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformSetRotationEuler)(EntityHandleV1 entity, NativeVector3 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformGetScale)(EntityHandleV1 entity, NativeVector3* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformSetScale)(EntityHandleV1 entity, NativeVector3 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformGetWorldMatrix)(EntityHandleV1 entity, NativeMatrix4* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* InputIsKeyHeld)(uint32_t key) = nullptr;
		int32_t(TC_SCRIPT_CALL* InputWasKeyPressed)(uint32_t key) = nullptr;
		int32_t(TC_SCRIPT_CALL* InputWasKeyReleased)(uint32_t key) = nullptr;
		int32_t(TC_SCRIPT_CALL* InputGetMousePosition)(NativeVector2* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* InputGetMouseDelta)(NativeVector2* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* InputGetModifiers)(uint32_t* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* RigidbodyGetLinearVelocity)(EntityHandleV1 entity, NativeVector2* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* RigidbodySetLinearVelocity)(EntityHandleV1 entity, NativeVector2 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* RigidbodyApplyForce)(EntityHandleV1 entity, NativeVector2 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* RigidbodyApplyLinearImpulse)(EntityHandleV1 entity, NativeVector2 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* PhysicsRaycast)(EntityHandleV1 context, NativeVector2 start,
			NativeVector2 end, uint32_t layerMask, int32_t includeTriggers,
			NativeRaycastHit2D* result) = nullptr;
		int32_t(TC_SCRIPT_CALL* PhysicsQueryAabb)(EntityHandleV1 context, NativeVector2 minimum,
			NativeVector2 maximum, uint32_t layerMask, int32_t includeTriggers,
			NativePhysicsQueryHit2D* hits, uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* AssetIsValid)(uint64_t assetHandle) = nullptr;
		int32_t(TC_SCRIPT_CALL* AssetGetType)(uint64_t assetHandle, int32_t* type) = nullptr;
		int32_t(TC_SCRIPT_CALL* BehaviourGetEnabled)(uint64_t instanceHandle) = nullptr;
		int32_t(TC_SCRIPT_CALL* BehaviourSetEnabledDeferred)(uint64_t instanceHandle,
			int32_t enabled) = nullptr;
		int32_t(TC_SCRIPT_CALL* BehaviourRemoveDeferred)(uint64_t instanceHandle) = nullptr;
		int32_t(TC_SCRIPT_CALL* SceneGetActiveHandle)(uint64_t* sceneHandle) = nullptr;
		int32_t(TC_SCRIPT_CALL* SceneGetActiveBuildIndex)(int32_t* buildIndex) = nullptr;
		int32_t(TC_SCRIPT_CALL* SceneRequestLoadHandle)(uint64_t sceneHandle) = nullptr;
		int32_t(TC_SCRIPT_CALL* SceneRequestLoadIndex)(int32_t buildIndex) = nullptr;
		int32_t(TC_SCRIPT_CALL* SceneRequestReload)() = nullptr;
		int32_t(TC_SCRIPT_CALL* PrefabInstantiateDeferred)(EntityHandleV1 context,
			uint64_t prefabHandle, NativeVector3 worldPosition,
			EntityHandleV1 parent) = nullptr;
	};

	// NativeApiV1 is a frozen prefix. Optional services are discovered through
	// this V2 envelope, so adding input/audio/render services never shifts V1.
	using QueryCapabilityFnV2 = int32_t(TC_SCRIPT_CALL*)(NativeUtf8View name,
		uint32_t minimumVersion, void* output, uint32_t capacity, uint32_t* required);

	struct NativeApiV2
	{
		NativeApiV1 V1;
		QueryCapabilityFnV2 QueryCapability = nullptr;
	};

	inline constexpr std::string_view InputCapabilityName = "TomCat.InputApiV1";
	inline constexpr std::string_view TextureAssetsCapabilityName = "TomCat.TextureAssetsApiV1";
	struct NativeTextureAssetsApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeTextureAssetsApiV1);
		int32_t(TC_SCRIPT_CALL* RequestLoad)(uint64_t handle, uint32_t* state) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetLoadState)(uint64_t handle, uint32_t* state) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetLoadError)(uint64_t handle, uint8_t* buffer, uint32_t capacity, uint32_t* required) = nullptr;
	};
    struct NativeMeshRayHit {
        EntityHandleV1 Entity{};
        NativeVector3 Point{}, Normal{};
        float Distance=0;
    };
    struct NativeSceneQueriesApiV1 {
        uint32_t Version=1, Size=sizeof(NativeSceneQueriesApiV1);
        int32_t(TC_SCRIPT_CALL* ScreenRay)(EntityHandleV1, NativeVector2, NativeVector3*, NativeVector3*)=nullptr;
        int32_t(TC_SCRIPT_CALL* Raycast)(EntityHandleV1, NativeVector3, NativeVector3, float, NativeMeshRayHit*)=nullptr;
        int32_t(TC_SCRIPT_CALL* PlayClip)(EntityHandleV1,uint64_t,NativeUtf8View,float)=nullptr;
        int32_t(TC_SCRIPT_CALL* ClipClock)(EntityHandleV1,int32_t*,uint64_t*,NativeVector3*)=nullptr;
        int32_t(TC_SCRIPT_CALL* SetMaterialSlot)(EntityHandleV1,uint32_t,uint64_t)=nullptr;
        int32_t(TC_SCRIPT_CALL* SetInstanceValue)(EntityHandleV1,uint32_t,int32_t,NativeVector4,uint64_t)=nullptr;
        int32_t(TC_SCRIPT_CALL* InstantiatePrefabEx)(EntityHandleV1 context, uint64_t prefabHandle,
            NativeVector3 worldPosition, NativeVector3 worldRotationEuler, int32_t hasRotation,
            EntityHandleV1 parent, EntityHandleV1* reservedRoot) = nullptr;
        int32_t(TC_SCRIPT_CALL* DebugDrawLine)(EntityHandleV1 context, NativeVector3 start,
            NativeVector3 end, NativeVector4 color, float duration) = nullptr;
        int32_t(TC_SCRIPT_CALL* SetAnimationLayer)(EntityHandleV1 entity, uint64_t clipHandle,
            NativeUtf8View clipName, NativeUtf8View maskRootBone, float weight, float speed, int32_t loop) = nullptr;
        int32_t(TC_SCRIPT_CALL* SetBoneOverride)(EntityHandleV1 entity, NativeUtf8View boneName,
            NativeVector4 rotationQuat, float weight, int32_t additive, int32_t clearAll) = nullptr;
        int32_t(TC_SCRIPT_CALL* ControlParticle3D)(EntityHandleV1 entity, int32_t action,
            int32_t count, int32_t* outLiveCount) = nullptr;
        int32_t(TC_SCRIPT_CALL* ControlTrail3D)(EntityHandleV1 entity, int32_t clear) = nullptr;
        int32_t(TC_SCRIPT_CALL* SetLinePoints)(EntityHandleV1 entity, const NativeVector3* points,
            uint32_t count, int32_t worldSpace) = nullptr;
    };

	struct MontageApi
	{
		uint32_t Version=1, Size=sizeof(MontageApi);
		int32_t(TC_SCRIPT_CALL* Command)(EntityHandleV1,int32_t,uint64_t,int32_t,double,
			NativeUtf8View,NativeUtf8View,NativeUtf8View,uint64_t*,uint8_t*)=nullptr;
	};

	struct CinematicsApi
	{
		uint32_t Version=1, Size=sizeof(CinematicsApi);
		int32_t(TC_SCRIPT_CALL* Command)(EntityHandleV1,int32_t,uint64_t,EntityHandleV1,double*,uint64_t*,uint8_t*,uint32_t,uint32_t*) = nullptr;
	};

	inline constexpr std::string_view UnifiedAnimationParticleCapabilityName = "TomCat.UnifiedAnimationParticleApiV1";
	struct NativeUnifiedAnimationParticleApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeUnifiedAnimationParticleApiV1);
		int32_t(TC_SCRIPT_CALL* AnimatorPlayState)(EntityHandleV1 entity, NativeUtf8View stateName, int32_t restart) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorPlayMotion)(EntityHandleV1 entity, int32_t motionKind, uint64_t assetHandle,
			NativeUtf8View motionName, uint64_t entryId, int32_t restart, float blendSeconds) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorControl)(EntityHandleV1 entity, int32_t action) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorSetBool)(EntityHandleV1 entity, NativeUtf8View name, int32_t value) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorSetInt)(EntityHandleV1 entity, NativeUtf8View name, int32_t value) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorSetFloat)(EntityHandleV1 entity, NativeUtf8View name, float value) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorSetTrigger)(EntityHandleV1 entity, NativeUtf8View name) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorResetTrigger)(EntityHandleV1 entity, NativeUtf8View name) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorGetCurrentState)(EntityHandleV1 entity, uint8_t* buffer, uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorGetPlaybackInfo)(EntityHandleV1 entity, int32_t* clipIndex, uint64_t* epoch,
			double* cumulativeSeconds, double* loopTime, double* duration, float* frameRate, float* normalizedProgress) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorSetClipOverride)(EntityHandleV1 entity, uint64_t stateId, NativeUtf8View stateName,
			int32_t motionKind, uint64_t assetHandle, NativeUtf8View motionName, uint64_t entryId, int32_t clear) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorSetLayer)(EntityHandleV1 entity, uint64_t clipHandle, NativeUtf8View clipName,
			NativeUtf8View maskRootBone, float weight, float speed, int32_t loop) = nullptr;
		int32_t(TC_SCRIPT_CALL* AnimatorSetBoneOverride)(EntityHandleV1 entity, NativeUtf8View boneName,
			NativeVector4 rotQuat, float weight, int32_t additive, int32_t clearAll) = nullptr;
		int32_t(TC_SCRIPT_CALL* ParticleControl)(EntityHandleV1 entity, int32_t action, int32_t count,
			int32_t* outLiveCount, uint32_t* outFlags, float* outPlaybackTime) = nullptr;
	};

	inline constexpr std::string_view Physics3DCapabilityName = "TomCat.Physics3DApiV1";
	struct NativeRaycastHit3D
	{
		EntityHandleV1 Entity{};
		NativeVector3 Point{};
		NativeVector3 Normal{};
		float Distance = 0.0f;
		int32_t IsTrigger = 0;
		uint32_t CollisionLayer = 0;
	};
	struct NativePhysicsQueryHit3D
	{
		EntityHandleV1 Entity{};
		int32_t IsTrigger = 0;
		uint32_t CollisionLayer = 0;
	};
	struct NativeCharacterState3D
	{
		int32_t IsGrounded = 0;
		uint32_t CollisionFlags = 0;
		EntityHandleV1 GroundEntity{};
		NativeVector3 GroundNormal{};
		NativeVector3 Velocity{};
	};
	struct NativePhysics3DApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativePhysics3DApiV1);
		int32_t(TC_SCRIPT_CALL* GetLinearVelocity)(EntityHandleV1 entity, NativeVector3* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetLinearVelocity)(EntityHandleV1 entity, NativeVector3 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetAngularVelocity)(EntityHandleV1 entity, NativeVector3* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetAngularVelocity)(EntityHandleV1 entity, NativeVector3 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* AddForce)(EntityHandleV1 entity, NativeVector3 force, int32_t mode) = nullptr;
		int32_t(TC_SCRIPT_CALL* AddForceAtPosition)(EntityHandleV1 entity, NativeVector3 force, NativeVector3 position, int32_t mode) = nullptr;
		int32_t(TC_SCRIPT_CALL* AddTorque)(EntityHandleV1 entity, NativeVector3 torque, int32_t mode) = nullptr;
		int32_t(TC_SCRIPT_CALL* MovePosition)(EntityHandleV1 entity, NativeVector3 position) = nullptr;
		int32_t(TC_SCRIPT_CALL* MoveRotation)(EntityHandleV1 entity, NativeVector3 euler) = nullptr;
		int32_t(TC_SCRIPT_CALL* WakeUp)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* Sleep)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* IsSleeping)(EntityHandleV1 entity, int32_t* sleeping) = nullptr;
		int32_t(TC_SCRIPT_CALL* MoveCharacter)(EntityHandleV1 entity, NativeVector3 displacement, float dt) = nullptr;
		int32_t(TC_SCRIPT_CALL* TeleportCharacter)(EntityHandleV1 entity, NativeVector3 position) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetCharacterState)(EntityHandleV1 entity, NativeCharacterState3D* state) = nullptr;
		int32_t(TC_SCRIPT_CALL* Raycast)(EntityHandleV1 context, NativeVector3 origin, NativeVector3 direction,
			float maxDistance, uint32_t layerMask, int32_t includeTriggers, NativeRaycastHit3D* result) = nullptr;
		int32_t(TC_SCRIPT_CALL* RaycastAll)(EntityHandleV1 context, NativeVector3 origin, NativeVector3 direction,
			float maxDistance, uint32_t layerMask, int32_t includeTriggers,
			NativeRaycastHit3D* hits, uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* SphereCast)(EntityHandleV1 context, NativeVector3 origin, float radius,
			NativeVector3 direction, float maxDistance, uint32_t layerMask, int32_t includeTriggers,
			NativeRaycastHit3D* result) = nullptr;
		int32_t(TC_SCRIPT_CALL* BoxCast)(EntityHandleV1 context, NativeVector3 origin, NativeVector3 halfExtents,
			NativeVector3 euler, NativeVector3 direction, float maxDistance, uint32_t layerMask,
			int32_t includeTriggers, NativeRaycastHit3D* result) = nullptr;
		int32_t(TC_SCRIPT_CALL* CapsuleCast)(EntityHandleV1 context, NativeVector3 origin, float radius, float height,
			int32_t axis, NativeVector3 euler, NativeVector3 direction, float maxDistance, uint32_t layerMask,
			int32_t includeTriggers, NativeRaycastHit3D* result) = nullptr;
		int32_t(TC_SCRIPT_CALL* OverlapSphere)(EntityHandleV1 context, NativeVector3 center, float radius,
			uint32_t layerMask, int32_t includeTriggers, NativePhysicsQueryHit3D* hits, uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* OverlapBox)(EntityHandleV1 context, NativeVector3 center, NativeVector3 halfExtents,
			NativeVector3 euler, uint32_t layerMask, int32_t includeTriggers,
			NativePhysicsQueryHit3D* hits, uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* OverlapCapsule)(EntityHandleV1 context, NativeVector3 center, float radius, float height,
			int32_t axis, NativeVector3 euler, uint32_t layerMask, int32_t includeTriggers,
			NativePhysicsQueryHit3D* hits, uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* CheckSphere)(EntityHandleV1 context, NativeVector3 center, float radius,
			uint32_t layerMask, int32_t includeTriggers, int32_t* hit) = nullptr;
		int32_t(TC_SCRIPT_CALL* CheckBox)(EntityHandleV1 context, NativeVector3 center, NativeVector3 halfExtents,
			NativeVector3 euler, uint32_t layerMask, int32_t includeTriggers, int32_t* hit) = nullptr;
		int32_t(TC_SCRIPT_CALL* CheckCapsule)(EntityHandleV1 context, NativeVector3 center, float radius, float height,
			int32_t axis, NativeVector3 euler, uint32_t layerMask, int32_t includeTriggers, int32_t* hit) = nullptr;
	};
	inline constexpr std::string_view SceneCapabilityName = "TomCat.SceneApiV1";
	struct NativeSceneApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeSceneApiV1);
		int32_t(TC_SCRIPT_CALL* RequestLoad)(uint64_t handle, int32_t buildIndex, uint32_t mode, int32_t asynchronous) = nullptr;
		int32_t(TC_SCRIPT_CALL* RequestUnload)(uint64_t handle) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetActive)(uint64_t handle) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetPersistent)(EntityHandleV1 entity, int32_t persistent) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetLoadStatus)(uint32_t* state, float* progress, int32_t* allowActivation) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetAllowActivation)(int32_t allow) = nullptr;
		int32_t(TC_SCRIPT_CALL* CancelLoad)() = nullptr;
		int32_t(TC_SCRIPT_CALL* GetLoadedScenes)(uint64_t* handles, uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetLastError)(uint8_t* buffer, uint32_t capacity, uint32_t* required) = nullptr;
	};
	inline constexpr std::string_view InputEventsCapabilityName =
		"TomCat.InputEventsApiV1";
	inline constexpr std::string_view ApplicationPathsCapabilityName =
		"TomCat.ApplicationPathsApiV1";

	struct NativeInputApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeInputApiV1);
		uint32_t MaximumGamepads = 16;
		uint32_t GamepadButtonCount = 15;
		uint32_t GamepadAxisCount = 6;
		uint32_t Reserved = 0;

		int32_t(TC_SCRIPT_CALL* IsMouseButtonHeld)(uint32_t button) = nullptr;
		int32_t(TC_SCRIPT_CALL* WasMouseButtonPressed)(uint32_t button) = nullptr;
		int32_t(TC_SCRIPT_CALL* WasMouseButtonReleased)(uint32_t button) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetScrollDelta)(NativeVector2* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* IsWindowFocused)() = nullptr;
		int32_t(TC_SCRIPT_CALL* IsGamepadConnected)(uint32_t gamepad) = nullptr;
		int32_t(TC_SCRIPT_CALL* WasGamepadConnected)(uint32_t gamepad) = nullptr;
		int32_t(TC_SCRIPT_CALL* WasGamepadDisconnected)(uint32_t gamepad) = nullptr;
		int32_t(TC_SCRIPT_CALL* IsGamepadButtonHeld)(uint32_t gamepad,
			uint32_t button) = nullptr;
		int32_t(TC_SCRIPT_CALL* WasGamepadButtonPressed)(uint32_t gamepad,
			uint32_t button) = nullptr;
		int32_t(TC_SCRIPT_CALL* WasGamepadButtonReleased)(uint32_t gamepad,
			uint32_t button) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetGamepadAxis)(uint32_t gamepad, uint32_t axis,
			float* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetGamepadName)(uint32_t gamepad, uint8_t* buffer,
			uint32_t capacity, uint32_t* required) = nullptr;
	};

	enum class NativeInputDeviceV1 : uint32_t
	{
		Keyboard = 1,
		MouseButton = 2,
		GamepadConnection = 3,
		GamepadButton = 4
	};

	enum class NativeInputActionV1 : uint32_t
	{
		Pressed = 1,
		Released = 2,
		Repeated = 3
	};

	struct NativeInputEventV1
	{
		uint64_t Sequence = 0;
		double TimestampSeconds = 0.0;
		uint64_t FrameNumber = 0;
		NativeInputDeviceV1 Device = NativeInputDeviceV1::Keyboard;
		NativeInputActionV1 Action = NativeInputActionV1::Pressed;
		uint32_t Code = 0;
		uint32_t DeviceIndex = 0;
	};

	struct NativeInputEventBatchInfoV1
	{
		uint64_t FirstFrameNumber = 0;
		uint64_t LastFrameNumber = 0;
		uint64_t FirstSequence = 0;
		uint64_t LastSequence = 0;
		uint64_t DroppedEventCount = 0;
		uint32_t EventCount = 0;
		uint32_t Reserved = 0;
	};

	struct NativeInputEventsApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeInputEventsApiV1);
		int32_t(TC_SCRIPT_CALL* GetBatchInfo)(
			NativeInputEventBatchInfoV1* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* CopyEvents)(NativeInputEventV1* events,
			uint32_t capacity, uint32_t* required) = nullptr;
	};

	struct NativeApplicationPathsApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeApplicationPathsApiV1);
		int32_t(TC_SCRIPT_CALL* GetSaveDirectory)(uint8_t* buffer,
			uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetLogDirectory)(uint8_t* buffer,
			uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetCrashDirectory)(uint8_t* buffer,
			uint32_t capacity, uint32_t* required) = nullptr;
	};

	// Optional application service discovered through NativeApiV2::QueryCapability.
	// Lets gameplay code request a clean engine shutdown and observe whether a
	// real window exists (headless runs used by tooling and CI).
	inline constexpr std::string_view ApplicationCapabilityName =
		"TomCat.ApplicationApiV1";

	// Version 2 appends display mode, test arguments and synthetic key input.
	// A version 1 consumer reads only the first two entries.
	struct NativeApplicationApiV1
	{
		uint32_t Version = 2;
		uint32_t Size = sizeof(NativeApplicationApiV1);

		// Requests a clean application shutdown with the caller's exit code.
		int32_t(TC_SCRIPT_CALL* RequestExit)(int32_t exitCode) = nullptr;
		// Writes 1 when the process owns a real window, 0 for headless runs.
		int32_t(TC_SCRIPT_CALL* HasWindow)(int32_t* hasWindow) = nullptr;

		// 0 Windowed, 1 Borderless, 2 ExclusiveFullscreen. Unavailable without
		// a window or when the platform cannot switch.
		int32_t(TC_SCRIPT_CALL* GetDisplayMode)(int32_t* mode) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetDisplayMode)(int32_t mode) = nullptr;
		// UTF-8 value of a --test-arg key; NotFound when absent.
		int32_t(TC_SCRIPT_CALL* GetTestArgument)(NativeUtf8View key,
			uint8_t* buffer, uint32_t capacity, uint32_t* required) = nullptr;
		// Synthetic keyboard input independent of window focus.
		int32_t(TC_SCRIPT_CALL* InjectKey)(uint32_t key, int32_t pressed) = nullptr;
		int32_t(TC_SCRIPT_CALL* InjectKeyTap)(uint32_t key, uint32_t holdFrames) = nullptr;
		int32_t(TC_SCRIPT_CALL* ReleaseInjectedKeys)() = nullptr;
	};

	// Optional game save service discovered through NativeApiV2::QueryCapability.
	// Slots live in the running game's published save directory. Payloads are
	// opaque bytes owned by the caller; the store adds the versioned envelope,
	// checksum, atomic install and backup rotation.
	inline constexpr std::string_view SaveDataCapabilityName =
		"TomCat.SaveDataApiV1";
	inline constexpr uint32_t SaveDataMaximumSlotUtf8BytesV1 = 64;
	inline constexpr uint32_t SaveDataMaximumPayloadBytesV1 =
		16u * 1024u * 1024u;

	// ReadSlot status codes mirrored by the managed SaveReadStatus enum.
	inline constexpr int32_t SaveDataReadOkV1 = 0;
	inline constexpr int32_t SaveDataReadRecoveredFromBackupV1 = 1;
	inline constexpr int32_t SaveDataReadMissingV1 = 2;
	inline constexpr int32_t SaveDataReadCorruptedV1 = 3;

	struct NativeSaveDataSlotSummaryV1
	{
		uint32_t FormatVersion = 0;
		uint32_t DataVersion = 0;
		uint32_t SlotUtf8Bytes = 0;
		uint32_t Corrupted = 0;
		int64_t SavedAtUtcUnixSeconds = 0;
		uint64_t PayloadBytes = 0;
		uint8_t Slot[SaveDataMaximumSlotUtf8BytesV1] = {};
	};

	struct NativeSaveDataApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeSaveDataApiV1);

		// Writes an opaque payload atomically and rotates the previous slot to
		// the backup. SavedAtUtc is captured by the engine.
		int32_t(TC_SCRIPT_CALL* WriteSlot)(NativeUtf8View slot,
			uint32_t dataVersion, const uint8_t* payload,
			uint32_t payloadBytes) = nullptr;

		// Reads the slot with backup fallback. Returns SaveDataRead*V1 status.
		// payloadBuffer may be null to probe the required payload size through
		// requiredPayloadBytes.
		int32_t(TC_SCRIPT_CALL* ReadSlot)(NativeUtf8View slot,
			uint32_t* dataVersion, int64_t* savedAtUtcUnixSeconds,
			uint8_t* payloadBuffer, uint32_t payloadCapacity,
			uint32_t* requiredPayloadBytes) = nullptr;

		// removed reports whether any file was deleted; deleting an absent slot
		// succeeds with removed == 0.
		int32_t(TC_SCRIPT_CALL* DeleteSlot)(NativeUtf8View slot,
			int32_t* removed) = nullptr;

		int32_t(TC_SCRIPT_CALL* SlotExists)(NativeUtf8View slot,
			int32_t* exists) = nullptr;

		// Entries may be null to probe the required count.
		int32_t(TC_SCRIPT_CALL* ListSlots)(NativeSaveDataSlotSummaryV1* entries,
			uint32_t capacity, uint32_t* requiredCount) = nullptr;
	};


	inline constexpr std::string_view ComponentCapabilityName =
		"TomCat.ComponentApiV1";
	inline constexpr std::string_view ComponentStringCapabilityName =
		"TomCat.ComponentStringApiV1";
	inline constexpr uint32_t ComponentStringMaximumBytesV1 = 16u * 1024u * 1024u;
	inline constexpr std::string_view ComponentSchemaCapabilityName =
		"TomCat.ComponentSchemaApiV1";
	inline constexpr std::string_view DeferredCommandsCapabilityName =
		"TomCat.DeferredCommandsApiV1";
	inline constexpr std::string_view DeferredCallbackTransactionsCapabilityName =
		"TomCat.DeferredCallbackTransactionsApiV1";
	inline constexpr uint32_t DeferredCommandFailureMaximumBytesV1 = 4096;
	inline constexpr std::string_view GameplayCapabilityName =
		"TomCat.GameplayApiV1";

	inline constexpr std::string_view AudioCapabilityName = "TomCat.AudioApiV1";
	inline constexpr std::string_view AudioSpatialCapabilityName =
		"TomCat.AudioSpatialApiV1";
	inline constexpr std::string_view AudioOneShotCapabilityName =
		"TomCat.AudioOneShotApiV1";
	inline constexpr std::string_view RuntimeUICapabilityName =
		"TomCat.RuntimeUIApiV1";

	// Optional audio service discovered through NativeApiV2::QueryCapability.
	// The frozen NativeApiV1 prefix remains byte-for-byte unchanged.
    struct NativeAudioBusApiV1 {
        uint32_t Version=1, Size=sizeof(NativeAudioBusApiV1);
        int32_t(TC_SCRIPT_CALL* Configure)(NativeUtf8View)=nullptr;
        int32_t(TC_SCRIPT_CALL* SetBus)(uint32_t,float,int32_t,int32_t)=nullptr;
    };

    struct NativeAudioMixerApiV1 {
        uint32_t Version = 1, Size = sizeof(NativeAudioMixerApiV1);
        int32_t(TC_SCRIPT_CALL* SetMuted)(int32_t, int32_t) = nullptr;
        int32_t(TC_SCRIPT_CALL* SetSolo)(int32_t, int32_t) = nullptr;
        int32_t(TC_SCRIPT_CALL* ApplySnapshot)(const float*, uint32_t, uint32_t, double) = nullptr;
        int32_t(TC_SCRIPT_CALL* SetDucking)(int32_t, int32_t, float, double, double) = nullptr;
        int32_t(TC_SCRIPT_CALL* ClearDucking)() = nullptr;
    };

	struct NativeAudioApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeAudioApiV1);

		int32_t(TC_SCRIPT_CALL* IsHardwareAvailable)() = nullptr;
		int32_t(TC_SCRIPT_CALL* GetBackendName)(uint8_t* buffer,
			uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* HasSource)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* AddSource)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* RemoveSource)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetClip)(EntityHandleV1 entity,
			uint64_t* clipHandle) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetClip)(EntityHandleV1 entity,
			uint64_t clipHandle) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetEnabled)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetEnabled)(EntityHandleV1 entity,
			int32_t enabled) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetPlayOnStart)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetPlayOnStart)(EntityHandleV1 entity,
			int32_t playOnStart) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetLoop)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetLoop)(EntityHandleV1 entity, int32_t loop) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetVolume)(EntityHandleV1 entity, float* volume) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetVolume)(EntityHandleV1 entity, float volume) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetPitch)(EntityHandleV1 entity, float* pitch) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetPitch)(EntityHandleV1 entity, float pitch) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetMixerGroup)(EntityHandleV1 entity,
			int32_t* mixerGroup) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetMixerGroup)(EntityHandleV1 entity,
			int32_t mixerGroup) = nullptr;
		int32_t(TC_SCRIPT_CALL* Play)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* Pause)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* Stop)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetPlaybackState)(EntityHandleV1 entity,
			int32_t* state) = nullptr;
		int32_t(TC_SCRIPT_CALL* HasListener)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* AddListener)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* RemoveListener)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetListenerEnabled)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetListenerEnabled)(EntityHandleV1 entity,
			int32_t enabled) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetListenerPrimary)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetListenerPrimary)(EntityHandleV1 entity,
			int32_t primary) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetMixerVolume)(int32_t mixerGroup,
			float* volume) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetMixerVolume)(int32_t mixerGroup,
			float volume) = nullptr;
	};

	// Optional additive audio authoring/runtime fields. Kept separate so the
	// deployed AudioApiV1 layout remains a frozen binary contract.
	struct NativeAudioSpatialApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeAudioSpatialApiV1);
		int32_t(TC_SCRIPT_CALL* GetStreaming)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetStreaming)(EntityHandleV1 entity,
			int32_t streaming) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetSpatialBlend)(EntityHandleV1 entity,
			float* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetSpatialBlend)(EntityHandleV1 entity,
			float value) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetMinDistance)(EntityHandleV1 entity,
			float* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetMinDistance)(EntityHandleV1 entity,
			float value) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetMaxDistance)(EntityHandleV1 entity,
			float* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetMaxDistance)(EntityHandleV1 entity,
			float value) = nullptr;
	};

	// Additive PlayOneShot capability: a transient overlay voice the engine
	// destroys by itself. Kept out of the frozen NativeAudioApiV1 layout.
	struct NativeAudioOneShotApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeAudioOneShotApiV1);
		int32_t(TC_SCRIPT_CALL* PlayOneShot)(EntityHandleV1 entity,
			uint64_t clipHandle, float volumeScale) = nullptr;
	};

	// String properties and transient interaction state cannot be represented by
	// NativeComponentApiV1. Keep those operations in an additive capability so
	// the frozen component/property ABI remains unchanged.
	struct NativeRuntimeUIApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeRuntimeUIApiV1);

		int32_t(TC_SCRIPT_CALL* GetText)(EntityHandleV1 entity,
			uint64_t componentTypeId, uint8_t* buffer, uint32_t capacity,
			uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetText)(EntityHandleV1 entity,
			uint64_t componentTypeId, NativeUtf8View value) = nullptr;
		int32_t(TC_SCRIPT_CALL* WasButtonClicked)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetButtonClickSerial)(EntityHandleV1 entity,
			uint64_t* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* FocusButton)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetRect)(EntityHandleV1 entity,
			NativeVector4* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* IsGameplayInputCaptured)() = nullptr;
	};

	// Optional render-backend capability. Exposes the active graphics backend
	// and the RHI device capabilities so managed code can query the real GPU
	// feature set instead of assuming one.
	inline constexpr std::string_view GraphicsCapabilityName =
		"TomCat.GraphicsApiV1";

	// Mirrors RHI::DeviceCapabilities. The device name is a string and travels
	// through the buffer protocol, so only the fixed-size fields live here.
	// The boolean flags use int32_t to keep the C# layout blittable.
	struct NativeGraphicsCapabilitiesV1
	{
		uint32_t MaxTextureSlots = 0;
		uint32_t MaxSampleCount = 1;
		int32_t GpuTimestamps = 0;
		int32_t FloatRenderTargets = 1;
		int32_t ComputeShaders = 0;
		int32_t AsyncPixelReadback = 0;
		int32_t NativeCompressedTextureUpload = 0;
		int32_t IndependentTransferQueue = 0;
	};

	struct NativeGraphicsApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeGraphicsApiV1);
		// Renderer backend, for example "OpenGL" or "Vulkan".
		int32_t(TC_SCRIPT_CALL* GetBackendName)(uint8_t* buffer,
			uint32_t capacity, uint32_t* required) = nullptr;
		// RHI::DeviceCapabilities::Name.
		int32_t(TC_SCRIPT_CALL* GetDeviceName)(uint8_t* buffer,
			uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetCapabilities)(
			NativeGraphicsCapabilitiesV1* value) = nullptr;
	};

	// Synthetic mouse input for automation, mirroring the keyboard injection in
	// NativeApplicationApiV1. Positions use the Input mouse-position space.
	inline constexpr std::string_view MouseInjectionCapabilityName =
		"TomCat.MouseInjectionApiV1";
	struct NativeMouseInjectionApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeMouseInjectionApiV1);
		int32_t(TC_SCRIPT_CALL* InjectButton)(uint32_t button, int32_t pressed) = nullptr;
		int32_t(TC_SCRIPT_CALL* InjectButtonTap)(uint32_t button,
			uint32_t holdFrames) = nullptr;
		int32_t(TC_SCRIPT_CALL* InjectPosition)(NativeVector2 position) = nullptr;
		int32_t(TC_SCRIPT_CALL* ReleaseInjected)() = nullptr;
	};

	// Gameplay runtime services added after the frozen tables: camera/viewport
	// mapping, particle playback, time scale and runtime material overrides.
	inline constexpr std::string_view RuntimeServicesCapabilityName =
		"TomCat.RuntimeServicesApiV1";
	struct NativeRuntimeServicesApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeRuntimeServicesApiV1);

		// Framebuffer pixels of the scene that owns context.
		int32_t(TC_SCRIPT_CALL* GetViewportSize)(EntityHandleV1 context,
			uint32_t* width, uint32_t* height) = nullptr;
		// camera must carry a Camera component. Uses the rendered projection,
		// including PixelPerfectCamera2D.
		int32_t(TC_SCRIPT_CALL* ScreenToWorld)(EntityHandleV1 camera,
			NativeVector2 screen, NativeVector3* world) = nullptr;
		int32_t(TC_SCRIPT_CALL* WorldToScreen)(EntityHandleV1 camera,
			NativeVector3 world, NativeVector2* screen) = nullptr;

		int32_t(TC_SCRIPT_CALL* ParticlePlay)(EntityHandleV1 entity,
			int32_t restart) = nullptr;
		int32_t(TC_SCRIPT_CALL* ParticleStop)(EntityHandleV1 entity,
			int32_t clear) = nullptr;
		int32_t(TC_SCRIPT_CALL* ParticleGetState)(EntityHandleV1 entity,
			int32_t* playing, uint32_t* aliveCount) = nullptr;

		int32_t(TC_SCRIPT_CALL* GetTimeScale)(float* scale) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetTimeScale)(float scale) = nullptr;

		// type is a MaterialParameterType value; value components beyond the
		// type's width are ignored.
		int32_t(TC_SCRIPT_CALL* MaterialSetParameter)(uint64_t material,
			NativeUtf8View name, uint32_t type, NativeVector4 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* MaterialSetTexture)(uint64_t material,
			NativeUtf8View name, uint64_t texture) = nullptr;
		int32_t(TC_SCRIPT_CALL* MaterialClearOverrides)() = nullptr;

		// rect must carry a RectTransform laid out by the runtime UI. Maps a
		// screen point (same space as ScreenToWorld) into the rect's local space:
		// canvas units relative to its pivot, y up. Rotation/scale from the
		// rect's Transform is not applied.
		int32_t(TC_SCRIPT_CALL* ScreenToRectLocal)(EntityHandleV1 rect,
			NativeVector2 screen, NativeVector2* local) = nullptr;
	};

	// Optional data-asset byte reader (E4): enables ScriptableObject.LoadByHandle in cooked Players.
	inline constexpr std::string_view DataAssetCapabilityName =
		"TomCat.DataAssetApiV1";
	struct NativeDataAssetApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeDataAssetApiV1);
		int32_t(TC_SCRIPT_CALL* ReadAssetBytes)(uint64_t handle,
			uint8_t* buffer, uint32_t capacity, uint32_t* required) = nullptr;
	};

	// Minimal read-only batch buffer & command queue protocol (v1.2 Ch.02).
	struct NativeRuntimeBatchViewV1
	{
		const uint8_t* Data = nullptr;
		uint32_t Count = 0;
		uint32_t Stride = 0;
		uint32_t LayoutVersion = 0;
		uint32_t DataVersion = 0;
		uint64_t SessionId = 0;
		uint64_t PublishGeneration = 0;
		uint64_t LeaseToken = 0;
	};

	struct NativeRuntimeBatchCommandV1
	{
		uint32_t CommandType = 0;
		uint32_t TargetGeneration = 0;
		uint32_t SequenceId = 0;
		uint32_t Flags = 0;
		uint64_t TargetInstanceId = 0;
		float Param0 = 0.0f;
		float Param1 = 0.0f;
	};

	inline constexpr std::string_view RuntimeBatchCapabilityName =
		"TomCat.RuntimeBatchApiV1";
	struct NativeRuntimeBatchApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeRuntimeBatchApiV1);
		int32_t(TC_SCRIPT_CALL* AcquireRead)(uint32_t channelId,
			uint32_t expectedStride, uint32_t expectedLayoutVersion,
			NativeRuntimeBatchViewV1* outView) = nullptr;
		int32_t(TC_SCRIPT_CALL* ReleaseRead)(uint32_t channelId,
			uint64_t leaseToken) = nullptr;
		int32_t(TC_SCRIPT_CALL* EnqueueCommand)(
			const NativeRuntimeBatchCommandV1* command) = nullptr;
	};

	inline constexpr std::string_view SceneInstanceCapabilityName =
		"TomCat.SceneInstanceApiV1";
	struct NativeSceneInstanceApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeSceneInstanceApiV1);
		int32_t(TC_SCRIPT_CALL* InstantiateFromSceneAsset)(EntityHandleV1 context,
			uint64_t sceneAssetHandle, NativeUtf8View placementKey,
			NativeVector3 position, NativeVector3 rotation, NativeVector3 scale,
			uint64_t* outPackedHandle) = nullptr;
		int32_t(TC_SCRIPT_CALL* IsAlive)(EntityHandleV1 context,
			uint64_t packedHandle) = nullptr;
		int32_t(TC_SCRIPT_CALL* ResolveEntityByName)(EntityHandleV1 context,
			uint64_t packedHandle, NativeUtf8View entityName,
			EntityHandleV1* outEntity) = nullptr;
		int32_t(TC_SCRIPT_CALL* UnloadInstance)(EntityHandleV1 context,
			uint64_t packedHandle, int32_t saveState) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetStateValue)(EntityHandleV1 context,
			NativeUtf8View placementKey, NativeUtf8View key,
			NativeUtf8View value) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetStateValue)(EntityHandleV1 context,
			NativeUtf8View placementKey, NativeUtf8View key,
			uint8_t* buffer, uint32_t capacity, uint32_t* required) = nullptr;
	};

	struct NativePathGameplayApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativePathGameplayApiV1);
		int32_t(TC_SCRIPT_CALL* GetOwner)(EntityHandleV1, uint8_t*, uint32_t, uint32_t*, uint64_t*) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetFollowing)(EntityHandleV1, int32_t) = nullptr;
		int32_t(TC_SCRIPT_CALL* TakeCommand)(EntityHandleV1, NativeRuntimeBatchCommandV1*) = nullptr;
	};

	enum class NativePropertyKindV1 : uint32_t
	{
		Bool = 1,
		Int32,
		Int64,
		UInt32,
		UInt64,
		Float,
		Double,
		Vector2,
		Vector3,
		Vector4,
		// Metadata discovery can describe registry string properties even though
		// NativeComponentApiV1 intentionally has no string value transport.
		String
	};

	struct NativePropertyValueV1
	{
		uint32_t Kind = 0;
		uint32_t Reserved = 0;
		int64_t Integer = 0;
		double Number = 0.0;
		NativeVector4 Vector;
	};

	struct NativeComponentApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeComponentApiV1);
		int32_t(TC_SCRIPT_CALL* Has)(EntityHandleV1 entity,
			uint64_t componentTypeId) = nullptr;
		int32_t(TC_SCRIPT_CALL* Add)(EntityHandleV1 entity,
			uint64_t componentTypeId) = nullptr;
		int32_t(TC_SCRIPT_CALL* Remove)(EntityHandleV1 entity,
			uint64_t componentTypeId) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetProperty)(EntityHandleV1 entity,
			uint64_t componentTypeId, uint64_t propertyId,
			NativePropertyValueV1* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetProperty)(EntityHandleV1 entity,
			uint64_t componentTypeId, uint64_t propertyId,
			NativePropertyValueV1 value) = nullptr;
	};

	// Additive UTF-8 transport for ComponentRegistry string properties. The
	// deployed NativeComponentApiV1 layout stays frozen; callers discover this
	// table independently and copy returned bytes into owned storage.
	struct NativeComponentStringApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeComponentStringApiV1);
		int32_t(TC_SCRIPT_CALL* GetProperty)(EntityHandleV1 entity,
			uint64_t componentTypeId, uint64_t propertyId, uint8_t* buffer,
			uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetProperty)(EntityHandleV1 entity,
			uint64_t componentTypeId, uint64_t propertyId,
			NativeUtf8View value) = nullptr;
	};

	// Lets the managed host poison the current Scene transaction when a callback
	// faults before a failing mutation reaches a native setter.
	struct NativeDeferredCommandsApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeDeferredCommandsApiV1);
		int32_t(TC_SCRIPT_CALL* AbortBatch)(EntityHandleV1 context,
			NativeUtf8View reason) = nullptr;
	};

	// Opens and synchronously completes one native command transaction for the
	// outermost managed lifecycle callback. CompleteCallback may trigger managed
	// lifecycle publication recursively; nested completions are sealed and drained
	// by the outermost native call.
	struct NativeDeferredCallbackTransactionsApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeDeferredCallbackTransactionsApiV1);
		int32_t(TC_SCRIPT_CALL* BeginCallback)(EntityHandleV1 context,
			uint64_t* token) = nullptr;
		int32_t(TC_SCRIPT_CALL* CompleteCallback)(uint64_t token) = nullptr;
	};

	enum class NativeComponentSchemaFlagsV1 : uint32_t
	{
		None = 0,
		ScriptAccessible = 1u << 0,
		InspectorVisible = 1u << 1
	};

	enum class NativeComponentPropertyFlagsV1 : uint32_t
	{
		None = 0,
		AssetReference = 1u << 0,
		EntityReference = 1u << 1
	};

	// Returned UTF-8 views borrow ComponentRegistry storage. They remain valid
	// until the next main-thread registry mutation; callers should copy them into
	// owned memory before triggering a module lifecycle operation.
	struct NativeComponentSchemaInfoV1
	{
		uint64_t TypeId = 0;
		uint64_t ProviderId = 0;
		uint32_t SchemaVersion = 0;
		uint32_t PropertyCount = 0;
		uint32_t Flags = 0;
		uint32_t Reserved = 0;
		NativeUtf8View StableName;
		NativeUtf8View DisplayName;
	};

	struct NativeComponentPropertySchemaInfoV1
	{
		uint64_t ComponentTypeId = 0;
		uint64_t PropertyId = 0;
		uint32_t Kind = 0;
		uint32_t Flags = 0;
		NativeUtf8View StableName;
		NativeUtf8View DisplayName;
	};

	// Additive discovery surface. NativeComponentApiV1 is a frozen deployed
	// contract and must not grow when schema metadata gains new fields.
	struct NativeComponentSchemaApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeComponentSchemaApiV1);
		int32_t(TC_SCRIPT_CALL* GetComponentCount)(uint32_t* count) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetComponent)(uint32_t index,
			NativeComponentSchemaInfoV1* component) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetPropertyCount)(uint64_t componentTypeId,
			uint32_t* count) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetProperty)(uint64_t componentTypeId,
			uint32_t index, NativeComponentPropertySchemaInfoV1* property) = nullptr;
	};

	// Scene/world services intentionally live outside the frozen NativeApiV1.
	// Structural mutations are deferred by ScriptEngine and the returned entity
	// handle is a stable reservation that becomes live at the callback safe point.
	struct NativeGameplayApiV1
	{
		uint32_t Version = 1;
		uint32_t Size = sizeof(NativeGameplayApiV1);

		int32_t(TC_SCRIPT_CALL* CreateEntityDeferred)(EntityHandleV1 context,
			NativeUtf8View name, NativeVector3 worldPosition, EntityHandleV1 parent,
			EntityHandleV1* reservedEntity) = nullptr;
		int32_t(TC_SCRIPT_CALL* FindEntityByName)(EntityHandleV1 context,
			NativeUtf8View name, EntityHandleV1* entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* QueryEntities)(EntityHandleV1 context,
			int32_t componentType, uint64_t registeredTypeId, EntityHandleV1* entities,
			uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetParent)(EntityHandleV1 entity,
			EntityHandleV1* parent) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetParentDeferred)(EntityHandleV1 entity,
			EntityHandleV1 parent) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetChildren)(EntityHandleV1 entity,
			EntityHandleV1* children, uint32_t capacity, uint32_t* required) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetActiveSelf)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetActiveSelf)(EntityHandleV1 entity,
			int32_t active) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetActiveInHierarchy)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformGetLocalPosition)(EntityHandleV1 entity,
			NativeVector3* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformSetLocalPosition)(EntityHandleV1 entity,
			NativeVector3 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformGetLocalRotationEuler)(EntityHandleV1 entity,
			NativeVector3* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformSetLocalRotationEuler)(EntityHandleV1 entity,
			NativeVector3 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformGetLocalScale)(EntityHandleV1 entity,
			NativeVector3* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* TransformSetLocalScale)(EntityHandleV1 entity,
			NativeVector3 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* GetComponentProperty)(EntityHandleV1 entity,
			int32_t componentType, uint32_t propertyId,
			NativePropertyValueV1* value) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetComponentProperty)(EntityHandleV1 entity,
			int32_t componentType, uint32_t propertyId,
			NativePropertyValueV1 value) = nullptr;
		int32_t(TC_SCRIPT_CALL* SpriteAnimatorPlay)(EntityHandleV1 entity,
			NativeUtf8View clipName, int32_t restart) = nullptr;
		int32_t(TC_SCRIPT_CALL* SpriteAnimatorStop)(EntityHandleV1 entity) = nullptr;
		int32_t(TC_SCRIPT_CALL* SpriteAnimatorSetBool)(EntityHandleV1 entity,
			NativeUtf8View parameter, int32_t value) = nullptr;
		int32_t(TC_SCRIPT_CALL* SpriteAnimatorSetInt)(EntityHandleV1 entity,
			NativeUtf8View parameter, int32_t value) = nullptr;
		int32_t(TC_SCRIPT_CALL* SpriteAnimatorSetFloat)(EntityHandleV1 entity,
			NativeUtf8View parameter, float value) = nullptr;
		int32_t(TC_SCRIPT_CALL* SpriteAnimatorSetTrigger)(EntityHandleV1 entity,
			NativeUtf8View parameter) = nullptr;
		int32_t(TC_SCRIPT_CALL* SpriteAnimatorResetTrigger)(EntityHandleV1 entity,
			NativeUtf8View parameter) = nullptr;
		int32_t(TC_SCRIPT_CALL* SpriteAnimatorGetCurrentState)(EntityHandleV1 entity,
			uint8_t* buffer, uint32_t capacity, uint32_t* required) = nullptr;
	};

	// Capability-local IDs. These values are explicit ABI constants and may only
	// be appended; they are not persisted in Scene files.
	namespace GameplayPropertyIds {
		inline constexpr uint32_t RigidbodyEnabled = 100;
		inline constexpr uint32_t RigidbodyBodyType = 101;
		inline constexpr uint32_t RigidbodyFixedRotation = 102;
		inline constexpr uint32_t RigidbodyGravityScale = 103;
		inline constexpr uint32_t SpriteEnabled = 200;
		inline constexpr uint32_t SpriteColor = 201;
		inline constexpr uint32_t SpriteAsset = 202;
		inline constexpr uint32_t SpriteTilingFactor = 203;
		inline constexpr uint32_t SpriteSortingLayer = 204;
		inline constexpr uint32_t SpriteOrderInLayer = 205;
		inline constexpr uint32_t CameraPrimary = 300;
		inline constexpr uint32_t CameraFixedAspectRatio = 301;
		inline constexpr uint32_t CameraBackgroundColor = 302;
		inline constexpr uint32_t CameraProjectionType = 303;
		inline constexpr uint32_t CameraOrthographicSize = 304;
		inline constexpr uint32_t CameraOrthographicNear = 305;
		inline constexpr uint32_t CameraOrthographicFar = 306;
		inline constexpr uint32_t CameraPerspectiveFov = 307;
		inline constexpr uint32_t CameraPerspectiveNear = 308;
		inline constexpr uint32_t CameraPerspectiveFar = 309;
		inline constexpr uint32_t BoxEnabled = 400;
		inline constexpr uint32_t BoxIsTrigger = 401;
		inline constexpr uint32_t BoxCollisionLayer = 402;
		inline constexpr uint32_t BoxCollisionMask = 403;
		inline constexpr uint32_t BoxOffset = 404;
		inline constexpr uint32_t BoxSize = 405;
		inline constexpr uint32_t BoxDensity = 406;
		inline constexpr uint32_t BoxFriction = 407;
		inline constexpr uint32_t BoxRestitution = 408;
		inline constexpr uint32_t BoxRestitutionThreshold = 409;
		inline constexpr uint32_t CircleEnabled = 500;
		inline constexpr uint32_t CircleIsTrigger = 501;
		inline constexpr uint32_t CircleCollisionLayer = 502;
		inline constexpr uint32_t CircleCollisionMask = 503;
		inline constexpr uint32_t CircleOffset = 504;
		inline constexpr uint32_t CircleRadius = 505;
		inline constexpr uint32_t CircleDensity = 506;
		inline constexpr uint32_t CircleFriction = 507;
		inline constexpr uint32_t CircleRestitution = 508;
		inline constexpr uint32_t JointEnabled = 600;
		inline constexpr uint32_t JointConnectedEntity = 601;
		inline constexpr uint32_t JointAnchor = 602;
		inline constexpr uint32_t JointConnectedAnchor = 603;
		inline constexpr uint32_t JointDistance = 604;
		inline constexpr uint32_t JointFrequency = 605;
		inline constexpr uint32_t JointDamping = 606;
		inline constexpr uint32_t JointCollideConnected = 607;
		// Property IDs mirror ComponentIds::RevoluteJoint2DProperties.
		inline constexpr uint32_t RevoluteJointEnabled = 1800;
		inline constexpr uint32_t RevoluteJointConnectedEntity = 1801;
		inline constexpr uint32_t RevoluteJointAnchor = 1802;
		inline constexpr uint32_t RevoluteJointConnectedAnchor = 1803;
		inline constexpr uint32_t RevoluteJointEnableLimit = 1804;
		inline constexpr uint32_t RevoluteJointLowerAngle = 1805;
		inline constexpr uint32_t RevoluteJointUpperAngle = 1806;
		inline constexpr uint32_t RevoluteJointEnableMotor = 1807;
		inline constexpr uint32_t RevoluteJointMotorSpeed = 1808;
		inline constexpr uint32_t RevoluteJointMaxMotorTorque = 1809;
		inline constexpr uint32_t RevoluteJointCollideConnected = 1810;
		// Property IDs mirror ComponentIds::WeldJoint2DProperties.
		inline constexpr uint32_t WeldJointEnabled = 1900;
		inline constexpr uint32_t WeldJointConnectedEntity = 1901;
		inline constexpr uint32_t WeldJointAnchor = 1902;
		inline constexpr uint32_t WeldJointConnectedAnchor = 1903;
		inline constexpr uint32_t WeldJointFrequency = 1904;
		inline constexpr uint32_t WeldJointDamping = 1905;
		inline constexpr uint32_t WeldJointCollideConnected = 1906;
		inline constexpr uint32_t AnimatorEnabled = 700;
		inline constexpr uint32_t AnimatorSpeed = 701;
		inline constexpr uint32_t AnimatorIsPlaying = 702;
		inline constexpr uint32_t AnimatorCurrentFrame = 703;
	}

	struct ManagedApiV1
	{
		uint32_t Version = ManagedApiVersion;
		uint32_t Size = sizeof(ManagedApiV1);

		int32_t(TC_SCRIPT_CALL* CreateDomain)(int32_t domainKind, uint64_t* domainId) = nullptr;
		int32_t(TC_SCRIPT_CALL* LoadProjectAssembly)(uint64_t domainId,
			const NativeByteView* assembly, const NativeByteView* pdb) = nullptr;
		int32_t(TC_SCRIPT_CALL* ReadScriptMetadata)(uint64_t domainId,
			MetadataReceiverV1 receiver, uint64_t receiverToken) = nullptr;
		int32_t(TC_SCRIPT_CALL* CreateSceneRuntime)(uint64_t domainId, uint64_t sceneSessionId,
			uint64_t runtimeGeneration, uint64_t* sceneRuntimeId) = nullptr;
		int32_t(TC_SCRIPT_CALL* InstantiateAll)(uint64_t sceneRuntimeId,
			const NativeScriptAttachmentV1* items, uint32_t count) = nullptr;
		int32_t(TC_SCRIPT_CALL* ApplySerializedFields)(uint64_t sceneRuntimeId,
			const NativeByteView* fieldsJson) = nullptr;
		int32_t(TC_SCRIPT_CALL* InvokeCreateAll)(uint64_t sceneRuntimeId) = nullptr;
		int32_t(TC_SCRIPT_CALL* SetEnabled)(uint64_t sceneRuntimeId,
			uint64_t attachmentId, int32_t enabled) = nullptr;
		int32_t(TC_SCRIPT_CALL* UpdateAll)(uint64_t sceneRuntimeId, float deltaTime) = nullptr;
		int32_t(TC_SCRIPT_CALL* FixedUpdateAll)(uint64_t sceneRuntimeId,
			float fixedDeltaTime) = nullptr;
		int32_t(TC_SCRIPT_CALL* DispatchPhysicsEvents)(uint64_t sceneRuntimeId,
			const NativePhysicsEventV1* events, uint32_t count) = nullptr;
		int32_t(TC_SCRIPT_CALL* DestroyAll)(uint64_t sceneRuntimeId) = nullptr;
		int32_t(TC_SCRIPT_CALL* BeginUnloadDomain)(uint64_t domainId) = nullptr;
		int32_t(TC_SCRIPT_CALL* PollUnload)(uint64_t domainId, int32_t* unloaded) = nullptr;
		int32_t(TC_SCRIPT_CALL* DestroyAttachments)(uint64_t sceneRuntimeId,
			const uint64_t* attachmentIds, uint32_t count) = nullptr;
		int32_t(TC_SCRIPT_CALL* InstantiateAttachments)(uint64_t sceneRuntimeId,
			const NativeScriptAttachmentV1* items, uint32_t count,
			const NativeByteView* fieldsJson) = nullptr;
		// Added in ManagedApi version 2. Structural command projections are
		// resolved explicitly so a version-1 host is rejected during bootstrap.
		int32_t(TC_SCRIPT_CALL* ResolveDeferredCommandBatch)(
			uint64_t sceneRuntimeId, int32_t committed) = nullptr;
		// Added in ManagedApi version 3 for persistent UI/event callbacks.
		int32_t(TC_SCRIPT_CALL* InvokeMethod)(uint64_t sceneRuntimeId,
			uint64_t attachmentId, const NativeUtf8View* methodName) = nullptr;
		int32_t(TC_SCRIPT_CALL* RootMotion)(uint64_t, uint64_t, uint64_t, float*, int32_t*) = nullptr;
	};

	using GetManagedApiFn = int32_t(TC_SCRIPT_CALL*)(
		const NativeApiV1* nativeApi, ManagedApiV1* managedApi);

	static_assert(std::is_standard_layout_v<NativeApiV1>);
	static_assert(std::is_standard_layout_v<NativeApiV2>);
	static_assert(std::is_standard_layout_v<NativeInputApiV1>);
	static_assert(std::is_standard_layout_v<NativeInputEventV1>);
	static_assert(std::is_standard_layout_v<NativeInputEventBatchInfoV1>);
	static_assert(std::is_standard_layout_v<NativeInputEventsApiV1>);
	static_assert(std::is_standard_layout_v<NativeApplicationPathsApiV1>);
	static_assert(std::is_standard_layout_v<NativeApplicationApiV1>);
	static_assert(std::is_standard_layout_v<NativeSaveDataSlotSummaryV1>);
	static_assert(std::is_standard_layout_v<NativeSaveDataApiV1>);
	static_assert(std::is_standard_layout_v<NativeAudioApiV1>);
	static_assert(std::is_standard_layout_v<NativeAudioSpatialApiV1>);
	static_assert(std::is_standard_layout_v<NativeRuntimeUIApiV1>);
	static_assert(std::is_standard_layout_v<NativePropertyValueV1>);
	static_assert(std::is_standard_layout_v<NativeComponentApiV1>);
	static_assert(std::is_standard_layout_v<NativeComponentStringApiV1>);
	static_assert(std::is_standard_layout_v<NativeDeferredCommandsApiV1>);
	static_assert(std::is_standard_layout_v<NativeDeferredCallbackTransactionsApiV1>);
	static_assert(std::is_standard_layout_v<NativeComponentSchemaInfoV1>);
	static_assert(std::is_standard_layout_v<NativeComponentPropertySchemaInfoV1>);
	static_assert(std::is_standard_layout_v<NativeComponentSchemaApiV1>);
	static_assert(offsetof(NativeApiV2, V1) == 0);
	static_assert(std::is_standard_layout_v<ManagedApiV1>);
	static_assert(sizeof(NativeByteView) == 16);
	static_assert(sizeof(EntityHandleV1) == 24);
	static_assert(sizeof(NativeScriptAttachmentV1) == 48);
	static_assert(sizeof(NativePhysicsEventV1) == 96);
	static_assert(sizeof(NativeInputEventV1) == 40);
	static_assert(sizeof(NativeInputEventBatchInfoV1) == 48);
	static_assert(offsetof(NativeComponentStringApiV1, Version) == 0);
	static_assert(offsetof(NativeComponentStringApiV1, Size) == 4);
	static_assert(offsetof(NativeComponentStringApiV1, GetProperty) == 8);
	static_assert(offsetof(NativeComponentStringApiV1, SetProperty) == 8 + sizeof(void*));
	static_assert(sizeof(NativeComponentStringApiV1) == 8 + 2 * sizeof(void*));
	static_assert(offsetof(NativeDeferredCommandsApiV1, Version) == 0);
	static_assert(offsetof(NativeDeferredCommandsApiV1, Size) == 4);
	static_assert(offsetof(NativeDeferredCommandsApiV1, AbortBatch) == 8);
	static_assert(sizeof(NativeDeferredCommandsApiV1) == 8 + sizeof(void*));
	static_assert(offsetof(NativeDeferredCallbackTransactionsApiV1, Version) == 0);
	static_assert(offsetof(NativeDeferredCallbackTransactionsApiV1, Size) == 4);
	static_assert(offsetof(NativeDeferredCallbackTransactionsApiV1, BeginCallback) == 8);
	static_assert(offsetof(NativeDeferredCallbackTransactionsApiV1, CompleteCallback) == 8 + sizeof(void*));
	static_assert(sizeof(NativeDeferredCallbackTransactionsApiV1) == 8 + 2 * sizeof(void*));
	static_assert(std::is_standard_layout_v<NativeGraphicsCapabilitiesV1>);
	static_assert(std::is_standard_layout_v<NativeGraphicsApiV1>);
	static_assert(sizeof(NativeGraphicsCapabilitiesV1) == 32);
	static_assert(offsetof(NativeGraphicsApiV1, Version) == 0);
	static_assert(offsetof(NativeGraphicsApiV1, Size) == 4);
	static_assert(offsetof(NativeGraphicsApiV1, GetBackendName) == 8);
	static_assert(offsetof(NativeGraphicsApiV1, GetDeviceName) == 8 + sizeof(void*));
	static_assert(offsetof(NativeGraphicsApiV1, GetCapabilities) == 8 + 2 * sizeof(void*));
	static_assert(sizeof(NativeGraphicsApiV1) == 8 + 3 * sizeof(void*));

}

#undef TC_SCRIPT_CALL
