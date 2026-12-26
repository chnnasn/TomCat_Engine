#pragma once
#include "TomCat/Core/Base.h"
#include "TomCat/Core/FrameTask.h"
#include "entt.hpp"
#include "TomCat/Core/TimeStep.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Asset/Asset.h"
#include "TomCat/Project/ProjectSettings.h"
#include "TomCat/Renderer/RenderCameraView.h"
#include "Physics2DEvents.h"
#include "TomCat/Physics3D/Physics3DEvents.h"
#include "TomCat/Physics3D/Physics3DWorld.h"
#include "TomCat/Physics3D/Physics3DAdvanced.h"
#include "SceneRenderCache.h"
#include "SceneChunkCache.h"
#include "Cinematics.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>


class b2World;
class b2Body;
class b2Fixture;
class b2Joint;

namespace TomCat {
    enum class RuntimeUIVisibilityMode : uint8_t;
	namespace Scripting { class ScriptEngine; }

	class Entity;
	class SceneContactFilter2D;
	class SceneContactListener;
	// Components.h type used through pointers in Scene member signatures.
	struct Grid2D;
	class SceneInstanceManager;
	struct RuntimePathState;
	struct RuntimeBatchCommand;

	enum class ColliderDebugShapeType
	{
		Box,
		Circle
	};

	struct ColliderDebugShape
	{
		ColliderDebugShapeType Type = ColliderDebugShapeType::Box;
		UUID EntityID{ 0 };
		bool Enabled = true;
		bool IsTrigger = false;
		uint16_t CollisionLayer = 0x0001;
		// Unit quad/circle transform, ready for Renderer2D::DrawRect/DrawCircle.
		glm::mat4 Transform{ 1.0f };
		glm::vec2 Center{ 0.0f };
		glm::vec2 HalfSize{ 0.0f };
		float Radius = 0.0f;
		float Rotation = 0.0f;
	};

	struct RaycastHit2D
	{
		UUID EntityID{ 0 };
		glm::vec2 Point{ 0.0f };
		glm::vec2 Normal{ 0.0f };
		float Fraction = 0.0f;
		bool IsTrigger = false;
		// Bit corresponding to EntityMetadata::Layer, not the fixture's raw
		// Box2D categoryBits value.
		uint16_t CollisionLayer = 0;
	};

	struct PhysicsQueryHit2D
	{
		UUID EntityID{ 0 };
		bool IsTrigger = false;
		// Bit corresponding to EntityMetadata::Layer, not the fixture's raw
		// Box2D categoryBits value.
		uint16_t CollisionLayer = 0;
	};

	// Cumulative counters for runtime physics definition synchronization. These
	// count definition snapshot scans and Box2D mutations, rather than simulation
	// steps, so regressions can distinguish safe-point coalescing from object work.
	struct RuntimePhysicsSyncStatistics
	{
		uint64_t DefinitionScans = 0;
		uint64_t CoalescedRequests = 0;
		uint64_t WorldRebuilds = 0;
		uint64_t BodiesCreated = 0;
		uint64_t BodiesDestroyed = 0;
		uint64_t BodiesUpdatedInPlace = 0;
		uint64_t BoxFixturesCreated = 0;
		uint64_t BoxFixturesDestroyed = 0;
		uint64_t CircleFixturesCreated = 0;
		uint64_t CircleFixturesDestroyed = 0;
		uint64_t TilemapFixturesCreated = 0;
		uint64_t TilemapFixturesDestroyed = 0;
		uint64_t DistanceJointsCreated = 0;
		uint64_t DistanceJointsDestroyed = 0;
		uint64_t RevoluteJointsCreated = 0;
		uint64_t RevoluteJointsDestroyed = 0;
		uint64_t WeldJointsCreated = 0;
		uint64_t WeldJointsDestroyed = 0;
	};

	class Scene
	{
	public:
		using CollisionListenerHandle = uint64_t;
		using CollisionEnter2DCallback = std::function<void(const CollisionEnter2D&)>;
		using CollisionExit2DCallback = std::function<void(const CollisionExit2D&)>;
		using TriggerEnter2DCallback = std::function<void(const TriggerEnter2D&)>;
		using TriggerExit2DCallback = std::function<void(const TriggerExit2D&)>;
		using CollisionEnter3DCallback = std::function<void(const Collision3D&)>;
		using CollisionStay3DCallback = std::function<void(const Collision3D&)>;
		using CollisionExit3DCallback = std::function<void(const Collision3D&)>;
		using TriggerEnter3DCallback = std::function<void(const Trigger3D&)>;
		using TriggerStay3DCallback = std::function<void(const Trigger3D&)>;
		using TriggerExit3DCallback = std::function<void(const Trigger3D&)>;
		using RuntimeEntityBatchCreatedCallback =
			std::function<void(std::span<const UUID>)>;

		static constexpr float FixedRuntimeTimestep = 1.0f / 60.0f;
		// Project-defined fixed simulation step, clamped to the validated
		// range so a malformed settings payload cannot stall the runtime.
		float GetFixedTimestep() const
		{
			const float step = m_Physics2DSettings.FixedTimestep;
			return step < Physics2DMinimumFixedTimestep ? Physics2DMinimumFixedTimestep
				: (step > Physics2DMaximumFixedTimestep
					? Physics2DMaximumFixedTimestep : step);
		}
		float GetFixedTimestep3D() const
		{
			const float step = m_Physics3DSettings.FixedTimestep;
			if (!(step >= Physics2DMinimumFixedTimestep && step <= Physics2DMaximumFixedTimestep))
				return FixedRuntimeTimestep;
			return step;
		}
		static constexpr float MaximumRuntimeFrameDelta = 0.25f;
		static constexpr uint32_t MaximumRuntimeSubsteps = 8;

		enum class EntityPlacement
		{
			Before,
			Child,
			After,
			Root
		};

		Scene();
		~Scene();

		static Ref<Scene> Copy(Ref<Scene> other);

		const std::string& GetSceneName() const { return m_SceneName; }
		void SetSceneName(const std::string& sceneName) { m_SceneName = sceneName.empty() ? "Untitled" : sceneName; }

		// Floating Origin Rebasing: shifts all root transforms, active 3D physics bodies,
		// and character controllers by -delta while tracking cumulative world origin offset.
		void ShiftOrigin(const glm::vec3& delta);
		glm::dvec3 GetWorldOriginOffset() const { return m_WorldOriginOffset; }
		void AdvanceOpenWorldTime(float dt) { if (std::isfinite(dt) && dt > 0.0f) m_OpenWorldTime += dt; }
		float GetOpenWorldTime() const { return m_OpenWorldTime; }

		// Module SDK access to component storage. Module components live in the
		// same registry as built-ins; the built-in OnComponentAdded hooks do not
		// run for module-defined types.
		entt::registry& GetRegistry() { return m_Registry; }
		[[nodiscard]] const entt::registry& GetRegistry() const { return m_Registry; }
		[[nodiscard]] const entt::registry& GetConstRegistry() const { return m_Registry; }
		// Serialization-order UUIDs of every live entity.
		[[nodiscard]] const std::vector<UUID>& GetEntityOrder() const { return m_EntityOrder; }

		Entity CreateEntity(const std::string& name = std::string());
		Entity CreateEntityWithUUID(UUID uuid, const std::string& name = std::string());
		bool RenameEntity(Entity entity, const std::string& requestedName);
		void DestroyEntity(Entity entity);
		bool SetParent(Entity child, Entity parent);
		bool MoveEntity(Entity entity, Entity target, EntityPlacement placement);
		bool SetWorldTransform(Entity entity, const glm::mat4& worldTransform);
		bool SetLocalTransform(Entity entity, const glm::mat4& localTransform);
		// Component setters preserve the supplied TRS representation, including scale signs.
		bool SetWorldTransform(Entity entity, const glm::vec3& translation,
			const glm::vec3& rotation, const glm::vec3& scale);
		bool SetLocalTransform(Entity entity, const glm::vec3& translation,
			const glm::vec3& rotation, const glm::vec3& scale);
		bool SyncTransformHierarchy();
		Entity GetParent(Entity entity);
		std::vector<UUID> GetChildrenUUIDs(Entity entity);
		const std::vector<UUID>& GetChildrenUUIDsRef(Entity entity) const;
		const std::vector<UUID>& GetChildrenUUIDsByUUIDRef(UUID uuid) const;
		std::vector<UUID> GetRootEntityUUIDs();
		bool IsActiveInHierarchy(Entity entity) const;
		bool IsEditorHidden(Entity entity) const;
		bool IsVisibleInEditorHierarchy(Entity entity) const;
		// Scene view gate: an entity participates in the editor viewport only
		// when it is active in its hierarchy AND not editor-hidden. The
		// Inspector activation checkbox is the master switch, so an unchecked
		// entity disappears from the Scene view; the hierarchy eye then only
		// decides whether an active entity stays visible while editing
		// without affecting its runtime behaviour.
		bool IsVisibleInEditorScene(Entity entity) const;
		bool SetEditorHidden(Entity entity, bool hidden);
		bool HasAuthoredPrimaryCamera() const;
		bool HasActiveCanvas();
		bool HasGameViewRenderSource();
		bool SetCameraPrimary(Entity entity, bool primary);

		// Starts physics and the managed scripting scene transactionally. A false
		// result means all partially-created runtime state has already been rolled
		// back and the caller must remain outside Play mode.
		bool OnRuntimeStart();
        FrameTask StartRuntimeIncrementally();
		void OnRuntimeStop();
		// Fast Play re-entry support: DetachRuntimeScripts destroys only the
		// managed session (OnDestroy runs; the runtime scene, physics and audio
		// keep running), and StartRuntimeScripts rebuilds the session from the
		// live entity state after the owner has installed a fresh managed
		// runtime. Together they restart the script assembly - fresh statics,
		// authored field values - without recopying the Scene.
		void DetachRuntimeScripts();
		bool StartRuntimeScripts();
		// Advances scripts and physics by exactly one fixed 1/60 second step,
		// independent of the most recent display-frame delta.
		void EvaluateDirectors(double delta, bool preview = false);
		void UpdateCameraBrains(double delta, bool cut = false);
		void ResetCinematics();
		void SamplePreviewPose() { AdvanceAnimations3D(0,true); UpdateCameraBrains(0,true); }
		void SampleCinematicPreview() { EvaluateDirectors(0,true); SamplePreviewPose(); }
		glm::mat4 GetOutputCameraTransform(Entity camera);
		void OnRuntimeStep(bool render = true);

		// Screen-space Canvas content is rendered on its reference-resolution
		// authoring plane in Scene view, observed by an editor camera view. Runtime and
		// Game view rendering continue to map the same content to the real viewport.
		void SetEditorPreviewEntity(UUID entity) { m_EditorPreviewEntity=entity; }
		void OnUpdateEditor(Timestep ts, const RenderCameraView& view, bool allowSky = true, bool defaultSky = false);
		// True when the Scene holds content that advances with time in the
		// editor (3D animation, particle previews, ...). The editor Scene view
		// is redrawn on demand, so this query decides whether the viewport has
		// to redraw every frame instead of waiting for user interaction.
		bool HasEditorAnimatedContent();
		// Accumulates display-frame time and advances scripts and physics in fixed
		// increments. Rendering occurs once per display frame unless a headless
		// runtime explicitly disables it.
		void OnUpdateRuntime(Timestep ts, bool render = true);
		void OnRenderRuntime();
		// Draw the screen-space rectangles of a pixel-perfect frame: the content
		// background, or the letterbox bars around it.
		void DrawPixelPerfectBackground(const struct PixelPerfectFrame& frame,
			const glm::vec4& color);
		void DrawPixelPerfectLetterbox(const struct PixelPerfectFrame& frame,
			const glm::vec4& color);
		void DrawScreenRectangles(const struct PixelPerfectFrame& frame,
			const glm::vec4& color, bool content);
		// Physics simulation keeps authoritative current transforms in the ECS.
		// Rendering reads this matrix to interpolate between the two most recent
		// fixed poses without feeding a presentation-only pose back into physics.
		glm::mat4 GetRuntimeRenderTransform(UUID entityID) const;
        bool HasIndependentRenderTransform(UUID id) const {
            return !m_ParentMap.contains(id) && (!m_RuntimeRunning
                || (!m_RuntimePhysicsPoses.contains(id) && (!m_Physics3DWorld || !m_Physics3DWorld->HasSimulatedPose(id))));
        }
		// Camera projection follows the Transform rotation and translation while
		// deliberately ignoring scale, matching the authored +Z forward contract.
		glm::mat4 GetRuntimeCameraTransform(UUID entityID) const;
		float GetRuntimeInterpolationAlpha() const { return m_RuntimeInterpolationAlpha; }
		void OnViewportResize(uint32_t width, uint32_t height);
		uint32_t GetViewportWidth() const { return m_ViewportWidth; }
		uint32_t GetViewportHeight() const { return m_ViewportHeight; }
		void SetRuntimeUIViewportMetrics(const glm::vec2& screenOrigin,
			float dpiScale,
			const glm::vec2& screenToFramebufferScale = glm::vec2(1.0f));
		// View-projection the runtime render path uses for cameraEntity at the
		// current viewport size, including PixelPerfectCamera2D zoom/letterbox.
		bool GetRuntimeCameraViewProjection(Entity cameraEntity,
			glm::mat4& viewProjection);
		// Screen points use window coordinates with a top-left origin, the same
		// space as Input mouse position, mapped through the runtime UI viewport
		// metrics. ScreenToWorld returns the hit on the world z = 0 plane.
        bool ScreenPointToRay(Entity camera, const glm::vec2& screen, glm::vec3& origin, glm::vec3& direction);
        bool SetMaterialInstanceValue(MeshComponent&, uint32_t slot, int field, glm::vec4 value, AssetHandle texture);
        std::optional<MeshRayHit> RaycastMesh(glm::vec3 origin, glm::vec3 direction, float maxDistance);
		bool ScreenToWorld(Entity cameraEntity, const glm::vec2& screen,
			glm::vec3& world);
		bool WorldToScreen(Entity cameraEntity, const glm::vec3& world,
			glm::vec2& screen);
		// Maps a screen point (same space as ScreenToWorld) into runtime UI layout
		// space: framebuffer pixels with a bottom-left origin, as RuntimeRect uses.
		glm::vec2 ScreenToRuntimeUILayout(const glm::vec2& screen) const;
		// Gameplay time scale shared by every runtime scene. It scales particle
		// stepping; managed Time applies it to DeltaTime and Yield.Seconds.
		// Physics, FixedUpdate and audio stay on real time.
		static void SetRuntimeTimeScale(float scale);
		static float GetRuntimeTimeScale();
		bool IsRuntimeRunning() const { return m_RuntimeRunning; }
		SceneInstanceManager& GetSceneInstances();
		const SceneInstanceManager& GetSceneInstances() const;
		void TickRuntimeInstancesAndBatches(float fixedDt);
		bool SetSplineFollowing(UUID entity, bool enabled);
		bool TakeRuntimeCommand(RuntimeBatchCommand& command);
		bool ResolveMapMarker(uint64_t publication, uint32_t slot, UUID& entity, float& worldY) const;
		// Marks runtime subsystems (such as 2D physics definition scanning) dirty
		// after an Inspector edit directly mutates components on a running scene.
		void NotifyRuntimeComponentEdited();
		// Prefab commits enqueue a complete UUID batch. Delivery occurs only after
		// managed callbacks / Box2D locked regions have returned to a Scene safe
		// point, allowing ScriptEngine to attach dynamic managed instances safely.
		void SetRuntimeEntityBatchCreatedCallback(
			RuntimeEntityBatchCreatedCallback callback);
		void QueueRuntimeEntityBatchCreated(std::vector<UUID> entityIDs);
		void FlushPendingRuntimeEntityCreates();
		size_t GetPendingRuntimeEntityCreateCount() const
		{
			return m_PendingRuntimeEntityCreates.size();
		}
		void SetPhysics2DSettings(const Physics2DSettings& settings);
		const Physics2DSettings& GetPhysics2DSettings() const { return m_Physics2DSettings; }
		const RuntimePhysicsSyncStatistics& GetRuntimePhysicsSyncStatistics() const
		{
			return m_RuntimePhysicsSyncStatistics;
		}
		void ResetRuntimePhysicsSyncStatistics()
		{
			m_RuntimePhysicsSyncStatistics = {};
		}

		CollisionListenerHandle AddCollisionEnter2DListener(CollisionEnter2DCallback callback);
		CollisionListenerHandle AddCollisionExit2DListener(CollisionExit2DCallback callback);
		CollisionListenerHandle AddTriggerEnter2DListener(TriggerEnter2DCallback callback);
		CollisionListenerHandle AddTriggerExit2DListener(TriggerExit2DCallback callback);
		bool RemoveCollision2DListener(CollisionListenerHandle handle);

		// layerMask addresses EntityMetadata::Layer slots (bit N selects layer N).
		std::optional<RaycastHit2D> Raycast2D(const glm::vec2& start, const glm::vec2& end,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = true);
		// Returns at most one result per entity from Box2D's broad-phase AABB query;
		// a solid fixture is preferred when an entity also has a sensor. Rotated
		// fixture bounds can be conservative. layerMask addresses
		// EntityMetadata::Layer slots (bit N selects layer N).
		std::vector<PhysicsQueryHit2D> QueryAABB2D(const glm::vec2& lowerBound,
			const glm::vec2& upperBound, uint16_t layerMask = 0xFFFF,
			bool includeTriggers = true);

		bool ApplyForce2D(UUID entityID, const glm::vec2& force, bool wake = true);
		bool ApplyForceAtPoint2D(UUID entityID, const glm::vec2& force,
			const glm::vec2& worldPoint, bool wake = true);
		bool ApplyLinearImpulse2D(UUID entityID, const glm::vec2& impulse, bool wake = true);
		bool ApplyLinearImpulseAtPoint2D(UUID entityID, const glm::vec2& impulse,
			const glm::vec2& worldPoint, bool wake = true);
		bool SetLinearVelocity2D(UUID entityID, const glm::vec2& velocity);
		std::optional<glm::vec2> GetLinearVelocity2D(UUID entityID);

		// 3D Physics (Jolt)
		void SetPhysics3DSettings(const Physics3DSettings& settings);
		const Physics3DSettings& GetPhysics3DSettings() const { return m_Physics3DSettings; }
		// After editing physics fields through a native component reference, invalidate for the
		// next query or call SyncRuntimePhysics3D to apply the changes immediately. EnTT patch
		// signals already invalidate. Mesh source and controller enable changes are polled.
		void SyncRuntimePhysics3D();
		void InvalidatePhysics3DSync();
		// After a later write through a retained Transform&, call this before drawing or querying.
		// SetWorldTransform, SetLocalTransform and registry.patch<Transform> notify automatically.
		void MarkEntityTransformDirty(entt::entity entity, bool includePhysics3D = true, bool includeRender3D = true);
		void MarkEntityVisibilityDirty(entt::entity entity);
		void MarkEntityPhysics3DDirty(entt::entity entity, bool propagateChildren = false);
		void MarkEntityRender3DDirty(entt::entity entity, bool propagateChildren = false);
		void MarkAllPhysics3DDirty();
		void MarkAllRender3DDirty();
		void MarkRender3DMaterialDirty();
		bool HasAny2DPhysicsComponents() const;
		const SceneRenderCache& GetRenderCache() const { return m_RenderCache; }
		SceneRenderCache& GetRenderCache() { return m_RenderCache; }
		Physics3DWorld* GetPhysics3DWorld() { return m_Physics3DWorld.get(); }
		const Physics3DWorld* GetPhysics3DWorld() const { return m_Physics3DWorld.get(); }
		void ConsumePhysics3DDirty(bool& outFullResync, std::vector<entt::entity>& outDirty, std::vector<UUID>& outDestroyed);
		bool HasPendingPhysics3DDirty() const { return m_Physics3DSyncRequired || m_Physics3DFullResyncRequired || !m_DirtyPhysics3DEntities.empty() || !m_DestroyedPhysics3DUUIDs.empty(); }
		void ConsumeRender3DDirty(bool& outFullResync, bool& outMaterialsDirty, std::vector<entt::entity>& outDirty, std::vector<entt::entity>& outDestroyed,
			std::unordered_set<entt::entity>* outSurfaceChanges = nullptr);
		bool HasPendingRender3DDirty() const { return m_Render3DFullResyncRequired || m_Render3DMaterialsDirty || !m_DirtyRender3DEntities.empty() || !m_DestroyedRender3DEntities.empty(); }

		CollisionListenerHandle AddCollisionEnter3DListener(CollisionEnter3DCallback callback);
		CollisionListenerHandle AddCollisionStay3DListener(CollisionStay3DCallback callback);
		CollisionListenerHandle AddCollisionExit3DListener(CollisionExit3DCallback callback);
		CollisionListenerHandle AddTriggerEnter3DListener(TriggerEnter3DCallback callback);
		CollisionListenerHandle AddTriggerStay3DListener(TriggerStay3DCallback callback);
		CollisionListenerHandle AddTriggerExit3DListener(TriggerExit3DCallback callback);
		bool RemoveCollision3DListener(CollisionListenerHandle handle);

		void AddDebugLine(const glm::vec3& start, const glm::vec3& end,
			const glm::vec4& color, float duration = 0.0f);
		void AdvanceDebugLines(float dt);
		void ClearDebugLines();

		std::optional<RaycastHit3D> Raycast3D(const glm::vec3& origin, const glm::vec3& direction,
			float maxDistance, uint16_t layerMask = 0xFFFF, bool includeTriggers = false);
		std::vector<RaycastHit3D> RaycastAll3D(const glm::vec3& origin, const glm::vec3& direction,
			float maxDistance, uint16_t layerMask = 0xFFFF, bool includeTriggers = false);
		std::optional<RaycastHit3D> SphereCast3D(const glm::vec3& origin, float radius,
			const glm::vec3& direction, float maxDistance,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false);
		std::optional<RaycastHit3D> BoxCast3D(const glm::vec3& origin, const glm::vec3& halfExtents,
			const glm::vec3& eulerRadians, const glm::vec3& direction, float maxDistance,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false);
		std::optional<RaycastHit3D> CapsuleCast3D(const glm::vec3& origin, float radius, float height,
			int32_t directionAxis, const glm::vec3& eulerRadians, const glm::vec3& direction,
			float maxDistance, uint16_t layerMask = 0xFFFF, bool includeTriggers = false);
		std::vector<PhysicsQueryHit3D> OverlapSphere3D(const glm::vec3& center, float radius,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false);
		std::vector<PhysicsQueryHit3D> OverlapBox3D(const glm::vec3& center, const glm::vec3& halfExtents,
			const glm::vec3& eulerRadians, uint16_t layerMask = 0xFFFF, bool includeTriggers = false);
		std::vector<PhysicsQueryHit3D> OverlapCapsule3D(const glm::vec3& center, float radius, float height,
			int32_t directionAxis, const glm::vec3& eulerRadians,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false);
		bool CheckSphere3D(const glm::vec3& center, float radius,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false);
		bool CheckBox3D(const glm::vec3& center, const glm::vec3& halfExtents,
			const glm::vec3& eulerRadians, uint16_t layerMask = 0xFFFF, bool includeTriggers = false);
		bool CheckCapsule3D(const glm::vec3& center, float radius, float height,
			int32_t directionAxis, const glm::vec3& eulerRadians,
			uint16_t layerMask = 0xFFFF, bool includeTriggers = false);

		std::optional<glm::vec3> GetLinearVelocity3D(UUID entityID);
		bool SetLinearVelocity3D(UUID entityID, const glm::vec3& velocity);
		std::optional<glm::vec3> GetAngularVelocity3D(UUID entityID);
		bool SetAngularVelocity3D(UUID entityID, const glm::vec3& velocity);
		bool AddForce3D(UUID entityID, const glm::vec3& force, ForceMode3D mode = ForceMode3D::Force);
		bool AddForceAtPosition3D(UUID entityID, const glm::vec3& force, const glm::vec3& worldPosition,
			ForceMode3D mode = ForceMode3D::Force);
		bool AddTorque3D(UUID entityID, const glm::vec3& torque, ForceMode3D mode = ForceMode3D::Force);
		bool MovePosition3D(UUID entityID, const glm::vec3& position);
		bool MoveRotation3D(UUID entityID, const glm::vec3& eulerRadians);
		bool WakeUp3D(UUID entityID);
		bool Sleep3D(UUID entityID);
		bool IsSleeping3D(UUID entityID);
		bool MoveCharacter3D(UUID entityID, const glm::vec3& displacement, float dt = 0.0f);
		bool TeleportCharacter3D(UUID entityID, const glm::vec3& position);

		// Edit mode derives outlines from authoring components. Runtime mode reads
		// the actual Box2D fixtures, making this suitable for exact debug overlays.
		std::vector<ColliderDebugShape> GetColliderDebugShapes(bool useRuntimeFixtures) const;

		Entity DuplicateEntity(Entity entity);

		Entity GetPrimaryCameraEntity();
		Entity FindEntityByUUID(UUID uuid);
		std::vector<AssetReference> FindAssetReferences(AssetHandle handle);
	private:
		// Stage body of StartRuntimeIncrementally. The public wrapper rolls back
		// runtime state when a stage throws instead of returning false.
		FrameTask StartRuntimeStages();
		std::string MakeUniqueEntityName(const std::string& requestedName) const;
		bool ValidateTransformHierarchy();
		bool RunFixedRuntimeStep();
		bool SynchronizeRuntimePhysicsDefinitions(
			bool observeDirectComponentWrites = false);
		void InvalidateRuntimePhysicsDefinitionScan();
		void FlushPendingRuntimeEntityCreatesAtSafePoint();
		uint64_t ComputeRuntimePhysicsDefinitionHash() const;
		uint64_t ComputeRuntimePhysicsSettingsHash() const;
		uint64_t ComputeRuntimeBodyDefinitionHash(UUID entityID) const;
		struct RuntimePhysicsDefinitions
		{
			uint64_t SettingsHash = 0;
			std::unordered_map<UUID, uint64_t> Bodies;
			std::unordered_map<UUID, uint64_t> BoxFixtures;
			std::unordered_map<UUID, uint64_t> CircleFixtures;
			std::unordered_map<UUID, uint64_t> TilemapFixtures;
			std::unordered_map<UUID, uint64_t> DistanceJoints;
		std::unordered_map<UUID, uint64_t> RevoluteJoints;
		std::unordered_map<UUID, uint64_t> WeldJoints;
		};
		RuntimePhysicsDefinitions BuildRuntimePhysicsDefinitions() const;
		bool RebuildRuntimePhysicsWorld(bool preserveState);
		void ResetRuntimePhysicsPointers();
		void ArmRuntimeScriptBatchCallback();
		b2Body* FindRuntimeBody(UUID entityID) const;
		// Resolves the Grid2D layout owner a tilemap renders with, readable
		// from const definition scans. The tilemap's own stride is used when no
		// parent carries a Grid2D.
		const Grid2D* FindTilemapGrid2D(UUID entityID) const;
		void SynchronizeRuntimeTransforms();
		bool DispatchPendingCollisionEvents();
		void StartRuntimePhysics3D();
		void StopRuntimePhysics3D();
		void EnsurePhysics3DSynced();
		void ConnectPhysics3DSignals(bool connect);
		void OnPhysics3DComponentChanged(entt::registry&, entt::entity);
		void ConnectRender3DSignals(bool connect);
		void QueueRender3DChange(entt::entity entity, bool propagateChildren, bool surfaceChanged);
		void RecordRender3DDestroyed(entt::entity entity);
		void RecordPhysics3DDestroyed(UUID entityUUID);
		void CollapsePendingRender3DIfOversized();
		void OnRender3DComponentChanged(entt::registry&, entt::entity);
		void OnRender3DComponentDestroyed(entt::registry&, entt::entity);
		void OnRender3DTransformOrVisibilityChanged(entt::registry&, entt::entity);
		void StepRuntimePhysics3D(float dt);
		void StepRuntimeAdvancedPhysics3D(float stepDt);
		bool DispatchPendingCollisionEvents3D();
		void RenderRuntimeScene();
		struct PixelPerfectFrame ResolveRuntimeCameraFrame(Entity cameraEntity,
			glm::mat4& projection, glm::mat4& cameraTransform);
		glm::vec2 MapScreenToFramebuffer(const glm::vec2& screen) const;
		template<typename T>
		void OnComponentAdded(Entity entity, T& component);
		// Internal bulk-copy path: caller has validated UUID uniqueness and owns
		// the exact name. Public authoring creation still resolves unique names.
		Entity CreateEntityIdentity(UUID uuid, const std::string& name);
		// Per-render-pass cache for GetRuntimeRenderTransform. Resolving a sprite
		// otherwise allocates a visited set and re-walks shared ancestors once per
		// submitted item; each outer pass checks authored TRS and parent matrices so a stale
		// pose can never outlive the frame. Nesting is supported for calls that
		// render more than one view through the same Scene.
		class RenderTransformCacheScope
		{
		public:
			explicit RenderTransformCacheScope(const Scene& scene);
			~RenderTransformCacheScope();
			RenderTransformCacheScope(const RenderTransformCacheScope&) = delete;
			RenderTransformCacheScope& operator=(const RenderTransformCacheScope&) = delete;
		private:
			const Scene& m_Scene;
		};
	private:
        void AdvanceAnimations3D(float delta, bool editor);
		void PrepareRootMotion(float dt);
		uint64_t m_MotionStep = 0;
        void SubmitSkinnedMeshes(bool editor);
        void UpdateParticles3D(float delta,bool editor);
        void SubmitParticles3D(bool editor);
        void Render3DComponents(bool editor, bool allowSky = true, bool defaultSky = false);
        void Render2DComponents(const glm::mat4& viewProjection, RuntimeUIVisibilityMode visibility);
		SceneRenderCache m_RenderCache;
        SceneChunkCache m_ChunkCache;
		UUID m_EditorPreviewEntity{0};
		entt::registry m_Registry;
		std::string m_SceneName = "Untitled";
		uint32_t m_ViewportWidth = 0, m_ViewportHeight = 0;
		glm::vec2 m_RuntimeUIViewportOrigin{ 0.0f };
		float m_RuntimeUIDPIScale = 1.0f;
		glm::vec2 m_RuntimeUIScreenToFramebufferScale{ 1.0f };

		b2World* m_PhysicsWorld = nullptr;
		SceneContactFilter2D* m_ContactFilter = nullptr;
		SceneContactListener* m_ContactListener = nullptr;
		bool m_RuntimeRunning = false;
        bool m_RuntimeActivating = false;
		double m_RuntimeAccumulator = 0.0;
		double m_Physics3DAccumulator = 0.0;
		float m_RuntimeInterpolationAlpha = 1.0f;
		uint64_t m_RuntimeSessionGeneration = 0;
		uint64_t m_ScriptSceneSessionID = 0;
		std::vector<UUID> m_EntitiesBeingDestroyed;
		CollisionListenerHandle m_NextCollisionListenerHandle = 1;
		std::unordered_map<CollisionListenerHandle, CollisionEnter2DCallback> m_CollisionEnterListeners;
		std::unordered_map<CollisionListenerHandle, CollisionExit2DCallback> m_CollisionExitListeners;
		std::unordered_map<CollisionListenerHandle, TriggerEnter2DCallback> m_TriggerEnterListeners;
		std::unordered_map<CollisionListenerHandle, TriggerExit2DCallback> m_TriggerExitListeners;
		std::unordered_map<UUID, b2Body*> m_RuntimeBodies;
		std::unordered_map<UUID, b2Fixture*> m_RuntimeBoxFixtures;
		std::unordered_map<UUID, b2Fixture*> m_RuntimeCircleFixtures;
		// Merged tilemap rects create several fixtures on one body, so the
		// runtime ownership map keeps a vector per tilemap entity.
		std::unordered_map<UUID, std::vector<b2Fixture*>> m_RuntimeTilemapFixtures;
		std::unordered_map<UUID, b2Joint*> m_RuntimeDistanceJoints;
		std::unordered_map<UUID, b2Joint*> m_RuntimeRevoluteJoints;
		std::unordered_map<UUID, b2Joint*> m_RuntimeWeldJoints;
		RuntimePhysicsDefinitions m_RuntimePhysicsDefinitions;
		struct RuntimePhysicsPose
		{
			glm::vec2 PreviousPosition{ 0.0f };
			glm::vec2 CurrentPosition{ 0.0f };
			float PreviousAngle = 0.0f;
			float CurrentAngle = 0.0f;
		};
		std::unordered_map<UUID, RuntimePhysicsPose> m_RuntimePhysicsPoses;
		TimelineOutputs m_TimelineOutputs;
		struct RenderTransformEntry {
            uint64_t Generation = 0;
            glm::mat4 World{1}, Parent{1};
            glm::vec3 Translation{}, Rotation{}, Scale{};
            bool Authored = false;
        };
        mutable std::unordered_map<UUID, RenderTransformEntry> m_RuntimeRenderTransformCache;
        mutable uint64_t m_RenderGeneration = 0;
		// Reused per top-level resolution so a cache miss does not allocate a
		// visited set per entity. Rendering resolves transforms on one thread.
		mutable std::unordered_set<UUID> m_RuntimeRenderTransformVisitScratch;
		mutable uint32_t m_RuntimeRenderTransformCacheDepth = 0;
		struct SuspendedRuntimeBodyState
		{
			float LinearVelocityX = 0.0f;
			float LinearVelocityY = 0.0f;
			float AngularVelocity = 0.0f;
			bool Awake = true;
		};
		std::unordered_map<UUID, SuspendedRuntimeBodyState>
			m_SuspendedRuntimeBodyStates;
		uint64_t m_RuntimePhysicsDefinitionHash = 0;
		bool m_HasRuntimePhysicsDefinition = false;
		bool m_RuntimePhysicsDefinitionScanRequired = true;
		RuntimePhysicsSyncStatistics m_RuntimePhysicsSyncStatistics;
		RuntimeEntityBatchCreatedCallback m_RuntimeEntityBatchCreatedCallback;
		std::vector<UUID> m_PendingRuntimeEntityCreates;
		bool m_FlushingRuntimeEntityCreates = false;
		uint64_t m_RuntimeEntityBatchFailureSerial = 0;
		struct DebugLine3D
		{
			glm::vec3 Start{ 0.0f };
			glm::vec3 End{ 0.0f };
			glm::vec4 Color{ 1.0f };
			float RemainingSeconds = 0.0f;
		};

		Physics2DSettings m_Physics2DSettings;
		Physics3DSettings m_Physics3DSettings;
		Scope<Physics3DWorld> m_Physics3DWorld;
		std::unordered_map<uint64_t, VehicleSimulation3D> m_RuntimeVehicles;
		std::unordered_map<uint64_t, RagdollController> m_RuntimeRagdolls;
		std::unordered_map<uint64_t, std::vector<RagdollBonePose>> m_RagdollPrevPoses;
		std::unordered_map<uint64_t, std::vector<int32_t>> m_RagdollBoneIndices;
		std::unordered_map<uint64_t, std::pair<uint64_t, uint64_t>> m_RagdollAssetBindingRev;
		std::unordered_map<uint64_t, ClothSimulator> m_RuntimeCloths;
		std::unordered_map<uint64_t, SoftBodySimulator> m_RuntimeSoftBodies;
		bool m_Physics3DSyncRequired = true;
		bool m_Physics3DFullResyncRequired = true;
		bool m_SuppressPhysics3DSyncInvalidation = false;
		bool m_Physics3DSignalsConnected = false;
		bool m_Render3DSignalsConnected = false;
		bool m_Render3DFullResyncRequired = true;
		bool m_Render3DMaterialsDirty = false;
		uint64_t m_LastPhysics3DImportRevision = ~uint64_t(0);
		std::vector<entt::entity> m_DirtyPhysics3DEntities;
		std::vector<entt::entity> m_DirtyPhysics3DMarks;
		std::vector<UUID> m_DestroyedPhysics3DUUIDs;
		std::vector<entt::entity> m_DirtyRender3DEntities;
		std::unordered_set<entt::entity> m_Render3DSurfaceChanges;
		std::vector<entt::entity> m_DirtyRender3DMarks;
		std::vector<entt::entity> m_DestroyedRender3DEntities;
		std::vector<entt::entity> m_AnimActorsScratch;
		std::unordered_set<uint64_t> m_AnimDirectedScratch;
		std::unordered_set<uint64_t> m_AnimSocketsScratch;
		std::unordered_map<CollisionListenerHandle, CollisionEnter3DCallback> m_CollisionEnter3DListeners;
		std::unordered_map<CollisionListenerHandle, CollisionStay3DCallback> m_CollisionStay3DListeners;
		std::unordered_map<CollisionListenerHandle, CollisionExit3DCallback> m_CollisionExit3DListeners;
		std::unordered_map<CollisionListenerHandle, TriggerEnter3DCallback> m_TriggerEnter3DListeners;
		std::unordered_map<CollisionListenerHandle, TriggerStay3DCallback> m_TriggerStay3DListeners;
		std::unordered_map<CollisionListenerHandle, TriggerExit3DCallback> m_TriggerExit3DListeners;
		std::vector<DebugLine3D> m_DebugLines;
		std::unordered_map<UUID, entt::entity> m_EntityMap;
		std::unordered_map<UUID, UUID> m_ParentMap;
		std::unordered_map<UUID, std::vector<UUID>> m_ChildrenMap;
		std::vector<UUID> m_EntityOrder;
		Scope<SceneInstanceManager> m_SceneInstances;
		Ref<RuntimePathState> m_RuntimePaths;
		glm::dvec3 m_WorldOriginOffset{ 0.0, 0.0, 0.0 };
		float m_OpenWorldTime = 0.0f;

		friend class SceneRenderCache;
		friend class SceneChunkCache;
		friend class Physics3DWorld;
		friend class AudioSceneRuntime;
		friend class Entity;
		friend class RuntimeUISystem;
		friend class SceneContactFilter2D;
		friend class SceneSerializer;
		friend class SceneManager;
		friend class Scripting::ScriptEngine;

	};
}
