#include "tcpch.h"
#include "Scene.h"
#include "SceneInternal.h"

#include "TomCat/Audio/AudioSceneRuntime.h"
#include "TomCat/Asset/Advanced2DAuthoringAssets.h"
#include "TomCat/Asset/AssetManager.h"

#include "Components.h"
#include "TomCat/Renderer/PixelPerfect.h"
#include "Advanced2D.h"
#include "SpriteAnimation.h"
#include "TomCat/Scripting/ScriptEngine.h"
#include "TomCat/Renderer/Renderer2D.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/PostProcessPipeline.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Math/Math.h"
#include "Entity.h"
#include "EntityNameIndex.h"
#include "Serialization/ComponentCodecs.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iterator>
#include <limits>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

// Box2D
#include "box2d/b2_world.h"
#include "box2d/b2_body.h"
#include "box2d/b2_circle_shape.h"
#include "box2d/b2_contact.h"
#include "box2d/b2_fixture.h"
#include "box2d/b2_distance_joint.h"
#include "box2d/b2_joint.h"
#include "box2d/b2_polygon_shape.h"
#include "box2d/b2_revolute_joint.h"
#include "box2d/b2_weld_joint.h"
#include "box2d/b2_world_callbacks.h"

namespace TomCat {
	using namespace SceneDetail;

	namespace {

		class ScriptFixedStepScope final
		{
		public:
			ScriptFixedStepScope(Scripting::ScriptEngine& engine, uint64_t sceneSessionId)
				: m_Engine(engine), m_SceneSessionId(sceneSessionId),
				m_Active(sceneSessionId == 0 || engine.BeginFixedStep(sceneSessionId))
			{
			}

			~ScriptFixedStepScope()
			{
				if (m_SceneSessionId != 0 && m_Active)
					m_Engine.EndFixedStep(m_SceneSessionId);
			}

			ScriptFixedStepScope(const ScriptFixedStepScope&) = delete;
			ScriptFixedStepScope& operator=(const ScriptFixedStepScope&) = delete;

			explicit operator bool() const { return m_Active; }

		private:
			Scripting::ScriptEngine& m_Engine;
			uint64_t m_SceneSessionId = 0;
			bool m_Active = false;
		};

	}

	namespace {

		bool TryNormalizeDirection(const glm::vec3& value, glm::vec3& direction)
		{
			if (!IsFinite(value))
				return false;
			const float lengthSquared = glm::dot(value, value);
			constexpr float minimumLengthSquared = 1.0e-12f;
			if (!std::isfinite(lengthSquared)
				|| lengthSquared <= minimumLengthSquared)
				return false;
			direction = value / std::sqrt(lengthSquared);
			return IsFinite(direction);
		}

		glm::vec3 RemoveScaleReflection(const glm::vec3& axis, float scale)
		{
			// Camera scale never changes its pose. The sign is still useful metadata:
			// remove the reflection before orthogonalizing the render-matrix axes.
			return axis * (std::isfinite(scale) && std::signbit(scale)
				? -1.0f : 1.0f);
		}

		glm::mat4 MakeScaleFreeCameraTransform(const glm::mat4& renderTransform,
			const Transform& authoredTransform)
		{
			const glm::mat4 referenceRotation = Math::ComposeTransform(glm::vec3(0.0f),
				authoredTransform._Rotation, glm::vec3(1.0f));
			const glm::vec3 referenceRight(referenceRotation[0]);
			const glm::vec3 referenceUp(referenceRotation[1]);
			const glm::vec3 referenceForward(referenceRotation[2]);

			const glm::vec3 sourceRight = RemoveScaleReflection(
				glm::vec3(renderTransform[0]), authoredTransform._Scale.x);
			const glm::vec3 sourceUp = RemoveScaleReflection(
				glm::vec3(renderTransform[1]), authoredTransform._Scale.y);
			const glm::vec3 sourceForward = RemoveScaleReflection(
				glm::vec3(renderTransform[2]), authoredTransform._Scale.z);

			// A camera looks along local +Z. Preserve that direction first, then make
			// +Y orthogonal to it and derive +X = +Y x +Z. This keeps the camera basis
			// right-handed even when the hierarchy introduces non-uniform scale/shear.
			glm::vec3 forward;
			if (!TryNormalizeDirection(sourceForward, forward)
				&& !TryNormalizeDirection(glm::cross(sourceRight, sourceUp), forward)
				&& !TryNormalizeDirection(referenceForward, forward))
				forward = glm::vec3(0.0f, 0.0f, 1.0f);

			glm::vec3 up;
			const glm::vec3 projectedUp = sourceUp
				- forward * glm::dot(sourceUp, forward);
			if (!TryNormalizeDirection(projectedUp, up)
				&& !TryNormalizeDirection(glm::cross(forward, sourceRight), up))
			{
				const glm::vec3 projectedReferenceUp = referenceUp
					- forward * glm::dot(referenceUp, forward);
				if (!TryNormalizeDirection(projectedReferenceUp, up))
				{
					const glm::vec3 fallbackUp = std::abs(forward.y) < 0.999f
						? glm::vec3(0.0f, 1.0f, 0.0f)
						: glm::vec3(1.0f, 0.0f, 0.0f);
					TryNormalizeDirection(fallbackUp
						- forward * glm::dot(fallbackUp, forward), up);
				}
			}

			glm::vec3 right;
			if (!TryNormalizeDirection(glm::cross(up, forward), right))
			{
				// The branches above guarantee a finite, non-parallel up direction. Keep
				// a deterministic final fallback for malformed authoring data.
				right = referenceRight;
				if (!TryNormalizeDirection(right, right))
					right = glm::vec3(1.0f, 0.0f, 0.0f);
			}
			TryNormalizeDirection(glm::cross(forward, right), up);

			glm::mat4 cameraTransform(1.0f);
			cameraTransform[0] = glm::vec4(right, 0.0f);
			cameraTransform[1] = glm::vec4(up, 0.0f);
			cameraTransform[2] = glm::vec4(forward, 0.0f);
			cameraTransform[3] = glm::vec4(glm::vec3(renderTransform[3]), 1.0f);
			return cameraTransform;
		}

	}

	namespace SceneDetail {

		void HydrateSpriteAnimatorController(SpriteAnimator& animator)
		{
			if (static_cast<uint64_t>(animator.ControllerHandle) != 0)
			{
				std::string controllerError;
				auto& assets = AssetManager::Get();
				std::vector<uint8_t> controllerBytes;
				AssetType controllerType = AssetType::None;
				AnimatorControllerAsset controller;
				if (!assets.ReadAssetBytes(animator.ControllerHandle,
					controllerBytes, &controllerType)
					|| controllerType != AssetType::AnimatorController)
					controllerError = "controller asset is missing or has the wrong type";
				else if (!AnimatorControllerAssetCodec::Decode(controllerBytes,
					controller, controllerError))
				{
				}
				else
				{
					std::vector<SpriteAnimationClip> clips;
					std::vector<AnimatorState> states;
					std::unordered_map<uint64_t, std::string> clipNamesByHandle;
					std::unordered_map<std::string, uint64_t> handlesByClipName;
					states.reserve(controller.States.size());
					for (const AnimatorControllerAsset::State& sourceState
						: controller.States)
					{
						const uint64_t rawClip = static_cast<uint64_t>(
							sourceState.ClipHandle);
						std::string clipName;
						if (const auto cached = clipNamesByHandle.find(rawClip);
							cached != clipNamesByHandle.end())
							clipName = cached->second;
						else
						{
							std::vector<uint8_t> clipBytes;
							AssetType clipType = AssetType::None;
							AnimationClipAsset clipAsset;
							if (!assets.ReadAssetBytes(sourceState.ClipHandle,
								clipBytes, &clipType)
								|| clipType != AssetType::AnimationClip)
							{
								controllerError = "state '" + sourceState.Name
									+ "' references a missing Animation Clip";
								break;
							}
							if (!AnimationClipAssetCodec::Decode(clipBytes,
								clipAsset, controllerError))
								break;
							clipName = clipAsset.Clip.Name;
							if (const auto duplicate = handlesByClipName.find(clipName);
								duplicate != handlesByClipName.end()
								&& duplicate->second != rawClip)
							{
								controllerError = "controller references different clips named '"
									+ clipName + "'";
								break;
							}
							clipNamesByHandle.emplace(rawClip, clipName);
							handlesByClipName.emplace(clipName, rawClip);
							clips.push_back(std::move(clipAsset.Clip));
						}
						states.push_back({ sourceState.Name, clipName,
							sourceState.Speed });
					}
					if (controllerError.empty())
					{
						animator.Clips = std::move(clips);
						animator.Parameters = controller.Parameters;
						animator.States = std::move(states);
						animator.Transitions = controller.Transitions;
						animator.InitialState = controller.InitialState;
						animator.InitialClip = animator.Clips.empty()
							? std::string{} : animator.Clips.front().Name;
					}
				}
				if (!controllerError.empty())
					TC_Core_Warn("Could not load Animator Controller {0}: {1}",
						static_cast<uint64_t>(animator.ControllerHandle),
						controllerError);
			}
		}

	}

	namespace {

		void InitializeSpriteAnimations(Scene& scene, entt::registry& registry)
		{
			auto view = registry.view<SpriteAnimator, SpriteRenderer>();
			for (const entt::entity entity : view)
			{
				auto [animator, renderer] =
					view.get<SpriteAnimator, SpriteRenderer>(entity);
				HydrateSpriteAnimatorController(animator);
				if (!scene.IsActiveInHierarchy(Entity(entity, &scene)))
					continue;
				SpriteAnimatorRuntime::Initialize(animator, renderer);
			}
		}

		void UpdateSpriteAnimations(Scene& scene, entt::registry& registry,
			double deltaSeconds)
		{
			auto view = registry.view<SpriteAnimator, SpriteRenderer>();
			for (const entt::entity entity : view)
			{
				if (!scene.IsActiveInHierarchy(Entity(entity, &scene)))
					continue;
				auto [animator, renderer] =
					view.get<SpriteAnimator, SpriteRenderer>(entity);
				SpriteAnimatorRuntime::Update(animator, renderer, deltaSeconds);
			}
		}

		void ResetSpriteAnimations(entt::registry& registry)
		{
			for (const entt::entity entity : registry.view<SpriteAnimator>())
				SpriteAnimatorRuntime::Reset(registry.get<SpriteAnimator>(entity));
		}

		void InitializeParticleSystems(Scene& scene, entt::registry& registry)
		{
			for (const entt::entity entity : registry.view<ParticleSystem2D>())
			{
				auto& system = registry.get<ParticleSystem2D>(entity);
				ParticleSystem2DRuntime::Reset(system);
				if (system.PlayOnStart
					&& scene.IsActiveInHierarchy(Entity(entity, &scene)))
					ParticleSystem2DRuntime::Play(system);
			}
		}

		void UpdateParticleSystems(Scene& scene, entt::registry& registry,
			float deltaSeconds)
		{
			for (const entt::entity entity : registry.view<ParticleSystem2D>())
			{
				if (!scene.IsActiveInHierarchy(Entity(entity, &scene)))
					continue;
				ParticleSystem2DRuntime::Update(
					registry.get<ParticleSystem2D>(entity), deltaSeconds);
			}
		}

		void ResetParticleSystems(entt::registry& registry)
		{
			for (const entt::entity entity : registry.view<ParticleSystem2D>())
				ParticleSystem2DRuntime::Reset(
					registry.get<ParticleSystem2D>(entity));
		}

		void UpdateParticlePreviews(Scene& scene, entt::registry& registry,
			float deltaSeconds)
		{
			const float previewDelta = std::clamp(deltaSeconds, 0.0f, 0.1f);
			for (const entt::entity entity : registry.view<ParticleSystem2D>())
			{
				auto& system = registry.get<ParticleSystem2D>(entity);
				if (!system.RuntimeInitialized
					|| !scene.IsVisibleInEditorScene(Entity(entity, &scene)))
					continue;
				ParticleSystem2DRuntime::Update(system, previewDelta);
			}
		}

	}

	void Scene::SetRuntimeEntityBatchCreatedCallback(
		RuntimeEntityBatchCreatedCallback callback)
	{
		m_RuntimeEntityBatchCreatedCallback = std::move(callback);
	}

	void Scene::ArmRuntimeScriptBatchCallback()
	{
		const uint64_t runtimeGeneration = m_RuntimeSessionGeneration;
		SetRuntimeEntityBatchCreatedCallback(
			[this, runtimeGeneration](std::span<const UUID> entityIDs)
			{
				if (!m_RuntimeRunning || m_ScriptSceneSessionID != 0
					|| runtimeGeneration != m_RuntimeSessionGeneration)
					return;

				const bool hasManagedAttachments = std::any_of(entityIDs.begin(),
					entityIDs.end(), [this](UUID entityID)
					{
						Entity entity = FindEntityByUUID(entityID);
						return entity && entity.HasComponent<CSharpScripts>()
							&& !entity.GetComponent<CSharpScripts>().Scripts.empty();
					});
				if (!hasManagedAttachments)
					return;

				m_ScriptSceneSessionID =
					Scripting::ScriptEngine::Get().StartSceneForRuntimeBatch(
						*this, runtimeGeneration, entityIDs);
				if (m_ScriptSceneSessionID != 0)
					return;

				TC_Core_Error("A scripted runtime entity batch was rolled back because the managed runtime or current project assembly is unavailable");
				// StartSceneCore replaces the lazy callback while attempting its
				// transaction and clears it on failure. Re-arm so a later valid batch
				// can retry without restarting the native Scene.
				if (m_RuntimeRunning && runtimeGeneration == m_RuntimeSessionGeneration)
					ArmRuntimeScriptBatchCallback();
			});
	}

	void Scene::QueueRuntimeEntityBatchCreated(std::vector<UUID> entityIDs)
	{
		if (!m_RuntimeRunning || entityIDs.empty())
			return;
		for (UUID entityID : entityIDs)
		{
			if (static_cast<uint64_t>(entityID) != 0 && FindEntityByUUID(entityID))
				m_PendingRuntimeEntityCreates.push_back(entityID);
		}
		if (!m_PendingRuntimeEntityCreates.empty())
			m_HasRuntimePhysicsDefinition = false;
	}

	void Scene::InvalidateRuntimePhysicsDefinitionScan()
	{
		if (m_RuntimeRunning)
		{
			m_RuntimePhysicsDefinitionScanRequired = true;
		}
	}

	void Scene::FlushPendingRuntimeEntityCreates()
	{
		// This public entry point can be reached directly from ScriptEngine after
		// managed OnCreate. Treat the preceding code as an unobservable component
		// write phase before entering the shared Scene safe point.
		InvalidateRuntimePhysicsDefinitionScan();
		FlushPendingRuntimeEntityCreatesAtSafePoint();
	}

	void Scene::FlushPendingRuntimeEntityCreatesAtSafePoint()
	{
		if (!m_RuntimeRunning)
		{
			m_PendingRuntimeEntityCreates.clear();
			return;
		}
		if (m_FlushingRuntimeEntityCreates || m_PendingRuntimeEntityCreates.empty())
			return;
		// This function is the authoritative safe-point commit. Never expose a
		// just-created entity to managed OnCreate until its physics proxies exist.
		// Keep the pending batch intact when physics cannot be synchronized so the
		// next safe point can retry instead of silently losing lifecycle delivery.
		if (!SynchronizeRuntimePhysicsDefinitions())
		{
			TC_Core_Error("Could not synchronize runtime physics before delivering a created-entity batch");
			return;
		}

		std::vector<UUID> batch;
		batch.swap(m_PendingRuntimeEntityCreates);
		batch.erase(std::remove_if(batch.begin(), batch.end(), [this](UUID entityID)
		{
			return !FindEntityByUUID(entityID);
		}), batch.end());
		if (batch.empty())
			return;

		// Copy the callback before invoking it. Lazy managed-runtime startup
		// replaces this callback from inside the call, and the active target must
		// remain alive until it returns.
		RuntimeEntityBatchCreatedCallback callback =
			m_RuntimeEntityBatchCreatedCallback;
		if (!callback)
		{
			const bool hasManagedAttachments = std::any_of(batch.begin(), batch.end(),
				[this](UUID entityID)
				{
					Entity entity = FindEntityByUUID(entityID);
					return entity && entity.HasComponent<CSharpScripts>()
						&& !entity.GetComponent<CSharpScripts>().Scripts.empty();
				});
			if (!hasManagedAttachments)
				return;

			// This is a defensive invariant path (normal runtime startup always
			// installs either a lazy or active callback). Never leave scripted
			// entities alive without their managed lifecycle.
			TC_Core_Error("Discarding a scripted runtime entity batch because no managed batch callback is installed");
			++m_RuntimeEntityBatchFailureSerial;
			for (UUID entityID : batch)
			{
				Entity entity = FindEntityByUUID(entityID);
				if (entity && entity.HasComponent<CSharpScripts>())
					entity.RemoveComponent<CSharpScripts>();
			}
			for (auto iterator = batch.rbegin(); iterator != batch.rend(); ++iterator)
			{
				Entity entity = FindEntityByUUID(*iterator);
				if (entity)
					DestroyEntity(entity);
			}
			if (!SynchronizeRuntimePhysicsDefinitions())
				TC_Core_Error("Could not synchronize runtime physics after rolling back an undeliverable entity batch");
			return;
		}

		m_FlushingRuntimeEntityCreates = true;
		try
		{
			callback(batch);
		}
		catch (const std::exception& exception)
		{
			TC_Core_Error("Runtime entity-created callback failed: {0}", exception.what());
			++m_RuntimeEntityBatchFailureSerial;
		}
		catch (...)
		{
			TC_Core_Error("Runtime entity-created callback failed with an unknown exception");
			++m_RuntimeEntityBatchFailureSerial;
		}
		m_FlushingRuntimeEntityCreates = false;
		// OnCreate/OnEnable may mutate authoring physics or queue another Prefab.
		// Reconcile those changes before returning from the same safe boundary;
		// any newly queued lifecycle batch remains pending for a later flush.
		InvalidateRuntimePhysicsDefinitionScan();
		if (!SynchronizeRuntimePhysicsDefinitions())
			TC_Core_Error("Could not synchronize runtime physics after delivering a created-entity batch");
	}

    static std::string DescribeRuntimeStartException(const std::exception_ptr& error)
    {
        try { std::rethrow_exception(error); }
        catch (const std::exception& exception) { return exception.what(); }
        catch (...) { return "non-standard exception"; }
    }

    bool Scene::OnRuntimeStart() {
        auto task = StartRuntimeIncrementally();
        while (!task.Done()) task.Advance(UINT32_MAX, 1e30);
        if (const std::exception_ptr error = task.Error())
            TC_Core_Error("Scene runtime rollback threw: {0}", DescribeRuntimeStartException(error));
        return task.Succeeded();
    }
	FrameTask Scene::StartRuntimeIncrementally()
	{
		// Explicit failures inside the stages already call OnRuntimeStop. An
		// exception would otherwise be parked in the promise with physics,
		// audio or scripts half-started and m_RuntimeRunning left true.
		auto stages = StartRuntimeStages();
		while (!stages.Done()) { stages.Advance(1, 1e30); if (!stages.Done()) co_yield 1; }
		if (const std::exception_ptr error = stages.Error())
		{
			TC_Core_Error("Scene runtime startup threw: {0}", DescribeRuntimeStartException(error));
			OnRuntimeStop();
			co_return false;
		}
		co_return stages.Succeeded();
	}
	FrameTask Scene::StartRuntimeStages()
	{
        m_RuntimeActivating = true;
        struct ActivatingGuard { bool& Value; ~ActivatingGuard() { Value = false; } } activatingGuard{m_RuntimeActivating};
		if (m_RuntimeRunning)
			co_return true;

		m_RuntimeAccumulator = 0.0;
		m_RuntimeInterpolationAlpha = 1.0f;
		m_RuntimeBodies.clear();
		m_RuntimeBoxFixtures.clear();
		m_RuntimeCircleFixtures.clear();
		m_RuntimeTilemapFixtures.clear();
		m_RuntimeDistanceJoints.clear();
		m_RuntimeRevoluteJoints.clear();
		m_RuntimeWeldJoints.clear();
		m_RuntimePhysicsPoses.clear();
		m_RuntimePhysicsDefinitions = {};
		m_SuspendedRuntimeBodyStates.clear();
		m_HasRuntimePhysicsDefinition = false;
		m_RuntimePhysicsDefinitionScanRequired = true;
		m_RuntimePhysicsSyncStatistics = {};
		ResetRuntimePhysicsPointers();
		m_PendingRuntimeEntityCreates.clear();
		m_FlushingRuntimeEntityCreates = false;
		m_ContactFilter = new SceneContactFilter2D(this);
		m_ContactListener = new SceneContactListener();
		++m_RuntimeSessionGeneration;
		m_RuntimeRunning = true;
		if (!RebuildRuntimePhysicsWorld(false))
		{
			TC_Core_Error("Failed to initialize the runtime 2D physics world");
			OnRuntimeStop();
			co_return false;
		}
		StartRuntimePhysics3D();
		co_yield 1;
        AudioSceneRuntime::Start(*this);
        co_yield 1;
		InitializeSpriteAnimations(*this, m_Registry);
		InitializeParticleSystems(*this, m_Registry);
		RuntimeUISystem::Reset(m_Registry);
        co_yield 1;

		if (!StartRuntimeScripts())
		{
			OnRuntimeStop();
			co_return false;
		}
		// Audio preparation happened before scripts, but PlayOnStart must observe
		// the hierarchy and source values after managed OnCreate/OnEnable.
		AudioSceneRuntime::Update(*this, 0.0);
		co_return true;
	}

	void Scene::OnRuntimeStop()
	{
		TC_PROFILE_SCOPE("Scene Runtime Stop");
		// Disable collection before any script/body teardown. Stop never emits
		// synthetic Exit events for a world that is being discarded.
		m_RuntimeRunning = false;
		m_RuntimeAccumulator = 0.0;
		m_RuntimeInterpolationAlpha = 1.0f;
		m_PendingRuntimeEntityCreates.clear();
		m_FlushingRuntimeEntityCreates = false;
		DetachRuntimeScripts();
		// OnDestroy may legally touch AudioSource while its Entity is alive. A final
		// scene-wide sweep guarantees that no callback can leave a voice playing.
		AudioSceneRuntime::Stop(*this);
		ResetSpriteAnimations(m_Registry);
		ResetParticleSystems(m_Registry);
        for(auto raw:m_Registry.view<ParticleSystem3D>()) m_Registry.get<ParticleSystem3D>(raw).Runtime={};
        for(auto raw:m_Registry.view<TrailRenderer3D>()) m_Registry.get<TrailRenderer3D>(raw).Runtime={};
        for(auto raw:m_Registry.view<Animator3DComponent>()) m_Registry.get<Animator3DComponent>(raw).Runtime={};
        for(auto raw:m_Registry.view<LineRenderer>()) m_Registry.get<LineRenderer>(raw).Points.clear();
		RuntimeUISystem::Reset(m_Registry);
		SetRuntimeEntityBatchCreatedCallback({});
		++m_RuntimeSessionGeneration;
		if (m_PhysicsWorld)
			m_PhysicsWorld->SetContactFilter(nullptr);
		if (m_PhysicsWorld)
			m_PhysicsWorld->SetContactListener(nullptr);
		if (m_ContactListener)
			m_ContactListener->Clear();

		ResetRuntimePhysicsPointers();
		ClearDebugLines();
		m_RuntimeBodies.clear();
		m_RuntimeBoxFixtures.clear();
		m_RuntimeCircleFixtures.clear();
		m_RuntimeTilemapFixtures.clear();
		m_RuntimeDistanceJoints.clear();
		m_RuntimeRevoluteJoints.clear();
		m_RuntimeWeldJoints.clear();
		m_RuntimePhysicsPoses.clear();
		m_RuntimePhysicsDefinitions = {};
		m_SuspendedRuntimeBodyStates.clear();
		m_HasRuntimePhysicsDefinition = false;
		m_RuntimePhysicsDefinitionScanRequired = true;
		m_RuntimePhysicsDefinitionHash = 0;

		StopRuntimePhysics3D();
		delete m_PhysicsWorld;
		m_PhysicsWorld = nullptr;
		delete m_ContactListener;
		m_ContactListener = nullptr;
		delete m_ContactFilter;
		m_ContactFilter = nullptr;
	}

	
	void Scene::DetachRuntimeScripts()
	{
		if (m_ScriptSceneSessionID == 0)
			return;
		const uint64_t session = m_ScriptSceneSessionID;
		m_ScriptSceneSessionID = 0;
		Scripting::ScriptEngine::Get().StopScene(session);
	}
	bool Scene::StartRuntimeScripts()
	{
		bool hasManagedScripts = false;
		for (const entt::entity entity : m_Registry.view<CSharpScripts>())
		{
			if (!m_Registry.get<CSharpScripts>(entity).Scripts.empty())
			{
				hasManagedScripts = true;
				break;
			}
		}
		if (!hasManagedScripts)
		{
			// Do not create CoreCLR state for an empty Scene. The callback consumes
			// script-free batches and lazily starts a managed Scene only when a
			// batch with actual attachments reaches this safe point.
			ArmRuntimeScriptBatchCallback();
			return true;
		}
		auto scripts = Scripting::ScriptEngine::Get().StartSceneIncrementally(
			*this, m_RuntimeSessionGeneration, m_ScriptSceneSessionID);
		while (!scripts.Done()) scripts.Advance(UINT32_MAX, 1e30);
		if (const std::exception_ptr error = scripts.Error())
			TC_Core_Error("Managed Scene startup threw: {0}",
				DescribeRuntimeStartException(error));
		if (!scripts.Succeeded())
			m_ScriptSceneSessionID = 0;
		if (m_ScriptSceneSessionID == 0)
		{
			TC_Core_Error("C# scripts are attached, but the managed runtime or current project assembly is unavailable");
			return false;
		}
		return true;
	}
void Scene::SynchronizeRuntimeTransforms()
	{
		auto view = m_Registry.view<Transform, Rigidbody2D>();
		for (auto e : view)
		{
			Entity entity = { e, this };
			auto& transform = view.get<Transform>(e);
			auto& rb2d = view.get<Rigidbody2D>(e);
			if (!rb2d.Enabled || !rb2d.RuntimeBody)
				continue;

			b2Body* body = static_cast<b2Body*>(rb2d.RuntimeBody);
			const b2Vec2& position = body->GetPosition();
			glm::vec3 translation = transform._Translation;
			glm::vec3 rotation = transform._Rotation;
			const glm::vec3 scale = transform._Scale;
			translation.x = position.x;
			translation.y = position.y;
			rotation.z = body->GetAngle();
			if (!SetWorldTransform(entity, translation, rotation, scale))
				TC_Core_Warn("Could not apply the physics transform to entity '{0}'", entity.GetName());
		}
	}

	bool Scene::RunFixedRuntimeStep()
	{
		TC_PROFILE_SCOPE("Scene Fixed Step");
		if (!m_RuntimeRunning || !m_PhysicsWorld)
			return false;
		if (!SynchronizeRuntimePhysicsDefinitions())
			return false;

		auto& scriptEngine = Scripting::ScriptEngine::Get();
		ScriptFixedStepScope fixedStepScope(scriptEngine, m_ScriptSceneSessionID);
		if (!fixedStepScope)
			return false;
		// BeginFixedStep activates the accumulated fixed input batch. Freeze the
		// matching UI ownership decision before managed InputActions evaluate.
		// RuntimeUISystem keeps this idempotent across catch-up substeps until the
		// display UI update commits focus/click state once.
		RuntimeUISystem::PrepareFixedInputCapture(*this, m_ViewportWidth,
			m_ViewportHeight, 96.0f * m_RuntimeUIDPIScale,
			m_RuntimeUIViewportOrigin, m_RuntimeUIScreenToFramebufferScale);
		if (m_ScriptSceneSessionID != 0)
		{
			TC_PROFILE_SCOPE("Managed FixedUpdate");
			scriptEngine.FixedUpdateAll(m_ScriptSceneSessionID, GetFixedTimestep());
			// Component structs are writable through managed proxies. Closing the
			// callback phase always requires one fallback snapshot scan.
			InvalidateRuntimePhysicsDefinitionScan();
		}
		if (!m_RuntimeRunning || !m_PhysicsWorld)
			return false;
		// Managed callbacks may add, remove, replace, or directly edit physics
		// components. Reconcile again before entering Box2D's locked Step region.
		if (!SynchronizeRuntimePhysicsDefinitions())
			return false;
		// Materialize bodies/joints before dynamic managed OnCreate. Scripts may
		// then inspect the new physics proxies immediately; reconcile once more in
		// case OnCreate changes authoring components.
		FlushPendingRuntimeEntityCreatesAtSafePoint();
		if (!SynchronizeRuntimePhysicsDefinitions())
			return false;

		constexpr int32_t velocityIterations = 6;
		constexpr int32_t positionIterations = 2;
		for (const auto& [uuid, body] : m_RuntimeBodies)
		{
			if (!body)
				continue;
			auto poseIt = m_RuntimePhysicsPoses.find(uuid);
			if (poseIt == m_RuntimePhysicsPoses.end())
			{
				const b2Vec2 position = body->GetPosition();
				poseIt = m_RuntimePhysicsPoses.emplace(uuid, RuntimePhysicsPose{
					{ position.x, position.y }, { position.x, position.y },
					body->GetAngle(), body->GetAngle() }).first;
			}
			poseIt->second.PreviousPosition = poseIt->second.CurrentPosition;
			poseIt->second.PreviousAngle = poseIt->second.CurrentAngle;
		}
		m_ContactListener->BeginStep();
		{
			TC_PROFILE_SCOPE("Physics Box2D Step");
			m_PhysicsWorld->Step(GetFixedTimestep(), velocityIterations, positionIterations);
		}
		m_ContactListener->EndStep();
		StepRuntimePhysics3D(GetFixedTimestep());
		for (const auto& [uuid, body] : m_RuntimeBodies)
		{
			if (!body)
				continue;
			const b2Vec2 position = body->GetPosition();
			auto& pose = m_RuntimePhysicsPoses[uuid];
			pose.CurrentPosition = { position.x, position.y };
			pose.CurrentAngle = body->GetAngle();
		}
		SynchronizeRuntimeTransforms();
		// SetWorldTransform writes the simulated pose into public ECS fields. The
		// per-body hashes below accept those known writes without another full ECS
		// snapshot; hierarchy side effects keep the scan invalidated.
		m_RuntimePhysicsDefinitionScanRequired = true;
		// Accept the pose written by physics before invoking user callbacks. A
		// callback-side teleport then differs from this snapshot on the next step.
		// If hierarchy propagation moved an implicit/static physics entity whose
		// Box2D body was not written back, leave the old hash in place so the next
		// boundary rebuilds that body at its new ECS pose.
		bool runtimePosesMatchScene = true;
		for (const auto& [uuid, body] : m_RuntimeBodies)
		{
			Entity entity = FindEntityByUUID(uuid);
			if (!body || !entity || !entity.HasComponent<Transform>())
			{
				runtimePosesMatchScene = false;
				break;
			}
			const auto& transform = entity.ReadComponent<Transform>();
			const b2Vec2 position = body->GetPosition();
			const float angleDelta = std::remainder(transform._Rotation.z - body->GetAngle(),
				2.0f * b2_pi);
			if (std::abs(transform._Translation.x - position.x) > 1.0e-5f
				|| std::abs(transform._Translation.y - position.y) > 1.0e-5f
				|| std::abs(angleDelta) > 1.0e-5f)
			{
				runtimePosesMatchScene = false;
				break;
			}
		}
		if (runtimePosesMatchScene)
		{
			for (const auto& [uuid, body] : m_RuntimeBodies)
			{
				if (body)
					m_RuntimePhysicsDefinitions.Bodies.insert_or_assign(uuid,
						ComputeRuntimeBodyDefinitionHash(uuid));
			}
			m_HasRuntimePhysicsDefinition = true;
			m_RuntimePhysicsDefinitionScanRequired = false;
		}
		if (DispatchPendingCollisionEvents())
			InvalidateRuntimePhysicsDefinitionScan();
		if (DispatchPendingCollisionEvents3D() && (HasAny2DPhysicsComponents() || !m_RuntimeBodies.empty()))
			InvalidateRuntimePhysicsDefinitionScan();
		if (!SynchronizeRuntimePhysicsDefinitions())
			return false;
		FlushPendingRuntimeEntityCreatesAtSafePoint();
		if (!SynchronizeRuntimePhysicsDefinitions())
			return false;
		UpdateSpriteAnimations(*this, m_Registry,
			static_cast<double>(GetFixedTimestep()));
		AdvanceAnimations3D(GetFixedTimestep()*GetRuntimeTimeScale(),false);
        UpdateParticles3D(GetFixedTimestep()*GetRuntimeTimeScale(),false);
		UpdateParticleSystems(*this, m_Registry,
			GetFixedTimestep() * GetRuntimeTimeScale());
		return m_RuntimeRunning && m_PhysicsWorld;
	}

	void Scene::OnUpdateRuntime(Timestep ts, bool render)
	{
        if (m_RuntimeActivating) return;
		TC_PROFILE_SCOPE("Scene Runtime Update");
		if (!m_RuntimeRunning || !m_PhysicsWorld)
		{
			TC_Core_Warn("Ignoring runtime update for a scene that has not been started");
			return;
		}
		// Capture native/editor writes through public component references once at
		// the display-frame boundary. Calls inside the frame reuse this snapshot
		// until a managed/native user-code phase is crossed.
		InvalidateRuntimePhysicsDefinitionScan();

		const float rawFrameDelta = ts.GetSeconds();
		const float frameDelta = std::isfinite(rawFrameDelta) && rawFrameDelta > 0.0f
			? std::min(rawFrameDelta, MaximumRuntimeFrameDelta)
			: 0.0f;
		AdvanceDebugLines(frameDelta);
		m_RuntimeAccumulator += static_cast<double>(frameDelta);

		uint32_t substeps = 0;
		const double fixedTimestep = static_cast<double>(GetFixedTimestep());
		// Display deltas enter through a float Timestep. Allow one float epsilon
		// when recognizing a fixed-step boundary (for example 144 * float(1/144))
		// and discard only that sub-microsecond negative remainder after stepping.
		const double stepBoundaryTolerance =
			static_cast<double>(std::numeric_limits<float>::epsilon());
		while (m_RuntimeAccumulator + stepBoundaryTolerance >= fixedTimestep
			&& substeps < MaximumRuntimeSubsteps)
		{
			m_RuntimeAccumulator = std::max(0.0, m_RuntimeAccumulator - fixedTimestep);
			++substeps;
			if (!RunFixedRuntimeStep())
				break;
		}

		// Drop whole overdue steps once the per-frame budget is exhausted. Keep
		// only the fractional remainder so a hitch cannot cause a spiral of death.
		if (substeps == MaximumRuntimeSubsteps
			&& m_RuntimeAccumulator + stepBoundaryTolerance >= fixedTimestep)
		{
			m_RuntimeAccumulator = std::fmod(m_RuntimeAccumulator, fixedTimestep);
			if (m_RuntimeAccumulator + stepBoundaryTolerance >= fixedTimestep)
				m_RuntimeAccumulator = 0.0;
		}
		m_RuntimeInterpolationAlpha = static_cast<float>(std::clamp(
			m_RuntimeAccumulator / fixedTimestep, 0.0, 1.0));

		if (m_RuntimeRunning)
		{
			{
				TC_PROFILE_SCOPE("Runtime UI Update");
				RuntimeUISystem::Update(*this, m_Registry, m_ViewportWidth,
					m_ViewportHeight, 96.0f * m_RuntimeUIDPIScale,
					m_RuntimeUIViewportOrigin,
					m_RuntimeUIScreenToFramebufferScale);
			}
			if (m_ScriptSceneSessionID != 0)
			{
				TC_PROFILE_SCOPE("Managed Update");
				Scripting::ScriptEngine::Get().UpdateAll(m_ScriptSceneSessionID, frameDelta);
				InvalidateRuntimePhysicsDefinitionScan();
			}
			if (!SynchronizeRuntimePhysicsDefinitions())
				return;
			FlushPendingRuntimeEntityCreatesAtSafePoint();
			if (!SynchronizeRuntimePhysicsDefinitions())
				return;
			{
				TC_PROFILE_SCOPE("Audio Update");
				AudioSceneRuntime::Update(*this, frameDelta);
			}
		}

		if (render)
			RenderRuntimeScene();
	}

	void Scene::OnRuntimeStep(bool render)
	{
		if (!m_RuntimeRunning || !m_PhysicsWorld)
		{
			TC_Core_Warn("Ignoring runtime step for a scene that has not been started");
			return;
		}
		InvalidateRuntimePhysicsDefinitionScan();

		// Single-step has no relationship to the most recent display-frame dt.
		m_RuntimeAccumulator = 0.0;
		if (!RunFixedRuntimeStep())
		{
			m_RuntimeAccumulator = 0.0;
			return;
		}
		m_RuntimeAccumulator = 0.0;
		m_RuntimeInterpolationAlpha = 1.0f;
		RuntimeUISystem::Update(*this, m_Registry, m_ViewportWidth,
			m_ViewportHeight, 96.0f * m_RuntimeUIDPIScale,
			m_RuntimeUIViewportOrigin,
			m_RuntimeUIScreenToFramebufferScale);
		AudioSceneRuntime::Update(*this, GetFixedTimestep());
		if (render) RenderRuntimeScene();
	}

	glm::mat4 Scene::GetRuntimeCameraTransform(UUID entityID) const
	{
		auto entityIt = m_EntityMap.find(entityID);
		if (entityIt == m_EntityMap.end() || !m_Registry.valid(entityIt->second)
			|| !m_Registry.all_of<Transform>(entityIt->second))
			return glm::mat4(1.0f);

		const glm::mat4 renderTransform = GetRuntimeRenderTransform(entityID);
		return MakeScaleFreeCameraTransform(renderTransform,
			m_Registry.get<Transform>(entityIt->second));
	}

	namespace {
		float s_RuntimeTimeScale = 1.0f;
	}

	void Scene::SetRuntimeTimeScale(float scale)
	{
		s_RuntimeTimeScale = std::isfinite(scale) ? std::clamp(scale, 0.0f, 100.0f) : 1.0f;
	}

	float Scene::GetRuntimeTimeScale()
	{
		return s_RuntimeTimeScale;
	}

	PixelPerfectFrame Scene::ResolveRuntimeCameraFrame(Entity cameraEntity,
		glm::mat4& projection, glm::mat4& cameraTransform)
	{
		auto& camera = cameraEntity.GetComponent<C_Camera>();
		cameraTransform = GetRuntimeCameraTransform(cameraEntity.GetUUID());
		projection = camera._Camera.GetProjection();
		PixelPerfectFrame pixelFrame;
		if (cameraEntity.HasComponent<PixelPerfectCamera2D>()
			&& camera._Camera.GetProjectionType()
				== SceneCamera::ProjectionType::Orthographic)
		{
			const PixelPerfectCamera2D& pixel =
				cameraEntity.GetComponent<PixelPerfectCamera2D>();
			if (pixel.Enabled)
				pixelFrame = ComputePixelPerfectFrame(m_ViewportWidth,
					m_ViewportHeight, pixel.ReferenceWidth, pixel.ReferenceHeight,
					pixel.PixelsPerUnit, cameraTransform,
					camera._Camera.GetOrthographicNearClip(),
					camera._Camera.GetOrthographicFarClip(), pixel.SnapToScreenPixels);
			if (pixelFrame.Valid)
			{
				projection = pixelFrame.Projection;
				cameraTransform = pixelFrame.CameraTransform;
			}
		}
		return pixelFrame;
	}

	bool Scene::GetRuntimeCameraViewProjection(Entity cameraEntity,
		glm::mat4& viewProjection)
	{
		if (!cameraEntity || !cameraEntity.HasComponent<C_Camera>()
			|| m_ViewportWidth == 0 || m_ViewportHeight == 0)
			return false;
		glm::mat4 projection(1.0f), cameraTransform(1.0f);
		(void)ResolveRuntimeCameraFrame(cameraEntity, projection, cameraTransform);
		viewProjection = projection * glm::inverse(cameraTransform);
		return true;
	}

	glm::vec2 Scene::MapScreenToFramebuffer(const glm::vec2& screen) const
	{
		return (screen - m_RuntimeUIViewportOrigin)
			* m_RuntimeUIScreenToFramebufferScale;
	}

	glm::vec2 Scene::ScreenToRuntimeUILayout(const glm::vec2& screen) const
	{
		const glm::vec2 pixel = MapScreenToFramebuffer(screen);
		return { pixel.x, static_cast<float>(m_ViewportHeight) - pixel.y };
	}

	void Scene::RenderRuntimeScene()
	{
		TC_PROFILE_SCOPE("Scene Runtime Render");
		RenderTransformCacheScope transformCache(*this);
		Entity mainCameraEntity = GetPrimaryCameraEntity();
		if (mainCameraEntity)
		{
			auto& camera = mainCameraEntity.GetComponent<C_Camera>();
			glm::mat4 cameraTransform(1.0f);
			glm::mat4 projection(1.0f);
			const PixelPerfectFrame pixelFrame = ResolveRuntimeCameraFrame(
				mainCameraEntity, projection, cameraTransform);
			const glm::mat4 viewProjection = projection * glm::inverse(cameraTransform);
			const RenderCameraView view{ viewProjection, glm::vec3(cameraTransform[3]) };
			RenderCommand::SetClearColor(pixelFrame.Valid
				? mainCameraEntity.GetComponent<PixelPerfectCamera2D>().LetterboxColor
				: camera.BackgroundColor);
			RenderCommand::Clear();
			if (pixelFrame.Valid)
				DrawPixelPerfectBackground(pixelFrame, camera.BackgroundColor);
			if (pixelFrame.Valid)
				Renderer3D::BeginScene(view);
			else
				Renderer3D::BeginScene(camera._Camera, cameraTransform);
			Render3DComponents(false);
			Renderer3D::EndScene();
			if (pixelFrame.Valid)
				Renderer2D::BeginScene(view);
			else
				Renderer2D::BeginScene(camera._Camera, cameraTransform);
			Renderer2D::SetPixelSnap(pixelFrame.Valid ? pixelFrame.WorldUnitsPerPixel : 0.0f);
			// Allow later sorted sprites and text to paint over coplanar fragments.
			RenderCommand::SetDepthLessEqual(true);
			Render2DComponents(viewProjection,
				RuntimeUIVisibilityMode::Gameplay);
			Renderer2D::EndScene();
			RenderCommand::SetDepthLessEqual(false);
			Renderer2D::SetPixelSnap(0.0f);
			PostProcessPipeline::Get().ApplyColorGrade(
				camera.Exposure, camera.Saturation, camera.Vignette);
			// PostProcess2D extends the camera's built-in grade with engine
			// built-in full-screen passes. The fixed order is grade, palette
			// swap, mask transition, mirroring repaint-then-cover semantics;
			// gameplay UI renders afterwards and stays unfiltered.
			if (mainCameraEntity.HasComponent<PostProcess2D>())
			{
				const PostProcess2D& postProcess =
					mainCameraEntity.GetComponent<PostProcess2D>();
				if (postProcess.Enabled)
				{
					if (postProcess.PaletteSwapEnabled)
					{
						const glm::vec4 oldColors[4] = {
							postProcess.PaletteOldDark,
							postProcess.PaletteOldLight,
							postProcess.PaletteOldPrimary,
							postProcess.PaletteOldSecondary };
						const glm::vec4 newColors[4] = {
							postProcess.PaletteNewDark,
							postProcess.PaletteNewLight,
							postProcess.PaletteNewPrimary,
							postProcess.PaletteNewSecondary };
						PostProcessPipeline::Get().ApplyPaletteSwap(oldColors, newColors,
							postProcess.PaletteMatchThreshold);
					}
					if (postProcess.MaskEnabled)
					{
						const Ref<Texture2D> mask = static_cast<uint64_t>(
							postProcess.MaskSprite) != 0
							? AssetManager::Get().LoadTexture(
								postProcess.MaskSprite)
							: Ref<Texture2D>();
						// A missing mask asset skips the pass; a resolved one
						// with zero progress early-outs inside the pipeline.
						PostProcessPipeline::Get().ApplyMaskTransition(mask,
							postProcess.MaskProgress, postProcess.MaskColor, postProcess.RotatingIris);
					}
				}
			}
			// Composite viewport bars over scene depth and after all world color effects.
			if (pixelFrame.Valid && (pixelFrame.ContentWidth < m_ViewportWidth
				|| pixelFrame.ContentHeight < m_ViewportHeight))
			{
				RenderCommand::SetDepthTest(false);
				RenderCommand::SetDepthWrite(false);
				DrawPixelPerfectLetterbox(pixelFrame,
					mainCameraEntity.GetComponent<PixelPerfectCamera2D>().LetterboxColor);
				RenderCommand::SetDepthWrite(true);
				RenderCommand::SetDepthTest(true);
			}
		}
		RuntimeUISystem::RenderScreen(*this, m_Registry, m_ViewportWidth,
			m_ViewportHeight, 96.0f * m_RuntimeUIDPIScale,
			RuntimeUIVisibilityMode::Gameplay);
	}

	void Scene::DrawPixelPerfectBackground(const PixelPerfectFrame& frame,
		const glm::vec4& color)
	{
		// The clear used the letterbox color; paint the camera background inside
		// the content rectangle only.
		DrawScreenRectangles(frame, color, true);
	}

	void Scene::DrawPixelPerfectLetterbox(const PixelPerfectFrame& frame,
		const glm::vec4& color)
	{
		// Covers anything (large sprites, particles) drawn outside the content
		// rectangle, keeping the visible area exactly the reference resolution.
		DrawScreenRectangles(frame, color, false);
	}

	void Scene::DrawScreenRectangles(const PixelPerfectFrame& frame,
		const glm::vec4& color, bool content)
	{
		const float width = static_cast<float>(m_ViewportWidth);
		const float height = static_cast<float>(m_ViewportHeight);
		if (width <= 0.0f || height <= 0.0f)
			return;
		RenderCameraView screen;
		screen.ViewProjection = glm::orthoLH_NO(0.0f, width, 0.0f, height, -1.0f, 1.0f);
		Renderer2D::BeginScene(screen);
		const auto rectangle = [](float x, float y, float w, float h, const glm::vec4& tint)
		{
			if (w > 0.0f && h > 0.0f)
				Renderer2D::DrawQuad(glm::vec3(x + w * 0.5f, y + h * 0.5f, 0.0f),
					glm::vec2(w, h), tint);
		};
		const float x0 = static_cast<float>(frame.ContentX);
		const float y0 = static_cast<float>(frame.ContentY);
		const float x1 = x0 + frame.ContentWidth;
		const float y1 = y0 + frame.ContentHeight;
		if (content)
			rectangle(x0, y0, x1 - x0, y1 - y0, color);
		else
		{
			rectangle(0.0f, 0.0f, width, y0, color);
			rectangle(0.0f, y1, width, height - y1, color);
			rectangle(0.0f, y0, x0, y1 - y0, color);
			rectangle(x1, y0, width - x1, y1 - y0, color);
		}
		Renderer2D::EndScene();
	}

	void Scene::OnUpdateEditor(Timestep ts, const RenderCameraView& view)
	{
		TC_PROFILE_SCOPE("Scene Editor Render");
		RenderTransformCacheScope transformCache(*this);
		if (!m_RuntimeRunning)
			{ UpdateParticlePreviews(*this, m_Registry, ts.GetSeconds()); UpdateParticles3D(ts.GetSeconds(),true); AdvanceAnimations3D(ts.GetSeconds(),true); }
		Renderer3D::BeginScene(view);
		Render3DComponents(true);
		Renderer3D::EndScene();
		Renderer2D::BeginScene(view);

		// Allow later sorted sprites and text to paint over coplanar fragments.
		RenderCommand::SetDepthLessEqual(true);
		Render2DComponents(view.ViewProjection,
			RuntimeUIVisibilityMode::Editor);

		Renderer2D::EndScene();
		RenderCommand::SetDepthLessEqual(false);
		RuntimeUISystem::RenderEditorCanvas(*this, m_Registry,
			view.ViewProjection,
			RuntimeUIVisibilityMode::Editor);
	}

	void Scene::AddDebugLine(const glm::vec3& start, const glm::vec3& end,
		const glm::vec4& color, float duration)
	{
		if (!std::isfinite(start.x) || !std::isfinite(start.y) || !std::isfinite(start.z)
			|| !std::isfinite(end.x) || !std::isfinite(end.y) || !std::isfinite(end.z)
			|| !std::isfinite(color.r) || !std::isfinite(color.g) || !std::isfinite(color.b) || !std::isfinite(color.a))
			return;
		constexpr size_t MaxDebugLines = 16384;
		if (m_DebugLines.size() >= MaxDebugLines)
			return;
		const float clampedDuration = std::isfinite(duration) && duration > 0.0f ? duration : 0.0f;
		m_DebugLines.push_back({ start, end, color, clampedDuration });
	}

	void Scene::AdvanceDebugLines(float dt)
	{
		if (m_DebugLines.empty())
			return;
		std::erase_if(m_DebugLines, [dt](DebugLine3D& line)
		{
			if (line.RemainingSeconds <= 0.0f)
				return true;
			line.RemainingSeconds -= dt;
			return line.RemainingSeconds <= 0.0f;
		});
	}

	void Scene::ClearDebugLines()
	{
		m_DebugLines.clear();
	}

	void Scene::OnRenderRuntime()
	{
		RenderRuntimeScene();
	}

	void Scene::OnViewportResize(uint32_t width, uint32_t height)
	{
		m_ViewportWidth = width;
		m_ViewportHeight = height;

		// Resize our non-FixedAspectRatio cameras
		auto view = m_Registry.view<C_Camera>();
		for (auto entity : view)
		{
			auto& camera = view.get<C_Camera>(entity);
			if (!camera.FixedAspectRatio)
				camera._Camera.SetViewportSize(width, height);
		}

	}

	void Scene::SetRuntimeUIViewportMetrics(const glm::vec2& screenOrigin,
		float dpiScale, const glm::vec2& screenToFramebufferScale)
	{
		m_RuntimeUIViewportOrigin = std::isfinite(screenOrigin.x)
			&& std::isfinite(screenOrigin.y)
			? screenOrigin : glm::vec2(0.0f);
		m_RuntimeUIDPIScale = std::isfinite(dpiScale) && dpiScale > 0.0f
			? std::clamp(dpiScale, 0.25f, 8.0f) : 1.0f;
		m_RuntimeUIScreenToFramebufferScale =
			std::isfinite(screenToFramebufferScale.x)
			&& std::isfinite(screenToFramebufferScale.y)
			&& screenToFramebufferScale.x > 0.0f
			&& screenToFramebufferScale.y > 0.0f
			? glm::clamp(screenToFramebufferScale, glm::vec2(0.1f),
				glm::vec2(32.0f)) : glm::vec2(1.0f);
	}

}
