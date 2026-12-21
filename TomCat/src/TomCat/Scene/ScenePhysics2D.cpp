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

// Butter
#include "TomCat/Physics/Physics2D.h"

namespace TomCat {
	using namespace SceneDetail;

	namespace {

		glm::mat4 MakeColliderDebugTransform(const glm::vec2& center, float z,
			float rotation, const glm::vec2& size)
		{
			return glm::translate(glm::mat4(1.0f), glm::vec3(center, z))
				* glm::rotate(glm::mat4(1.0f), rotation, glm::vec3(0.0f, 0.0f, 1.0f))
				* glm::scale(glm::mat4(1.0f), glm::vec3(size, 1.0f));
		}

		bool IsValidColliderTransform2D(const Transform& transform)
		{
			return std::isfinite(transform._Translation.x)
				&& std::isfinite(transform._Translation.y)
				&& std::isfinite(transform._Translation.z)
				&& std::isfinite(transform._Rotation.z)
				&& std::isfinite(transform._Scale.x)
				&& std::isfinite(transform._Scale.y);
		}

		glm::vec2 TransformColliderOffset2D(const Transform& transform, const glm::vec2& offset)
		{
			const glm::vec2 scaledOffset = offset * glm::vec2(transform._Scale);
			const float cosine = std::cos(transform._Rotation.z);
			const float sine = std::sin(transform._Rotation.z);
			return glm::vec2(transform._Translation)
				+ glm::vec2(cosine * scaledOffset.x - sine * scaledOffset.y,
					sine * scaledOffset.x + cosine * scaledOffset.y);
		}

		bool TryResolveEntityLayerBit(Scene* scene, Physics2D::Fixture* fixture,
			UUID& entityID, uint16_t& layerBit)
		{
			if (!scene || !fixture)
				return false;
			Physics2D::Body* body = fixture->GetBody();
			const uint64_t rawUUID = body
				? static_cast<uint64_t>(body->GetUserData().pointer)
				: 0;
			if (rawUUID == 0)
				return false;

			Entity entity = scene->FindEntityByUUID(UUID(rawUUID));
			if (!entity || !entity.HasComponent<EntityMetadata>())
				return false;
			const uint8_t layer = entity.GetComponent<EntityMetadata>().Layer;
			if (layer >= Physics2DLayerCount)
				return false;

			entityID = UUID(rawUUID);
			layerBit = static_cast<uint16_t>(uint16_t(1) << layer);
			return true;
		}

		class ClosestRaycastCallback2D final : public Physics2D::RayCastCallback
		{
		public:
			ClosestRaycastCallback2D(Scene* scene, uint16_t layerMask, bool includeTriggers)
				: m_Scene(scene), m_LayerMask(layerMask), m_IncludeTriggers(includeTriggers)
			{
			}

			float ReportFixture(Physics2D::Fixture* fixture, const Physics2D::Vec2& point,
				const Physics2D::Vec2& normal, float fraction) override
			{
				if (!fixture || (!m_IncludeTriggers && fixture->IsSensor()))
					return -1.0f;
				UUID entityID{ 0 };
				uint16_t layerBit = 0;
				if (!TryResolveEntityLayerBit(m_Scene, fixture, entityID, layerBit)
					|| (layerBit & m_LayerMask) == 0)
					return -1.0f;

				Hit = RaycastHit2D{ entityID, { point.x, point.y },
					{ normal.x, normal.y }, fraction, fixture->IsSensor(), layerBit };
				return fraction;
			}

			std::optional<RaycastHit2D> Hit;

		private:
			Scene* m_Scene = nullptr;
			uint16_t m_LayerMask = 0xFFFF;
			bool m_IncludeTriggers = true;
		};

		class AABBQueryCallback2D final : public Physics2D::QueryCallback
		{
		public:
			AABBQueryCallback2D(Scene* scene, uint16_t layerMask, bool includeTriggers)
				: m_Scene(scene), m_LayerMask(layerMask), m_IncludeTriggers(includeTriggers)
			{
			}

			bool ReportFixture(Physics2D::Fixture* fixture) override
			{
				if (!fixture || (!m_IncludeTriggers && fixture->IsSensor()))
					return true;
				UUID entityID{ 0 };
				uint16_t layerBit = 0;
				if (TryResolveEntityLayerBit(m_Scene, fixture, entityID, layerBit)
					&& (layerBit & m_LayerMask) != 0)
					Hits.push_back({ entityID, fixture->IsSensor(), layerBit });
				return true;
			}

			std::vector<PhysicsQueryHit2D> Hits;

		private:
			Scene* m_Scene = nullptr;
			uint16_t m_LayerMask = 0xFFFF;
			bool m_IncludeTriggers = true;
		};

	}

	Scene::CollisionListenerHandle Scene::AddCollisionEnter2DListener(
		CollisionEnter2DCallback callback)
	{
		if (!callback)
			return 0;

		CollisionListenerHandle handle = 0;
		do
		{
			handle = m_NextCollisionListenerHandle++;
		} while (handle == 0 || m_CollisionEnterListeners.find(handle) != m_CollisionEnterListeners.end()
			|| m_CollisionExitListeners.find(handle) != m_CollisionExitListeners.end()
			|| m_TriggerEnterListeners.find(handle) != m_TriggerEnterListeners.end()
			|| m_TriggerExitListeners.find(handle) != m_TriggerExitListeners.end());
		m_CollisionEnterListeners.emplace(handle, std::move(callback));
		return handle;
	}

	Scene::CollisionListenerHandle Scene::AddCollisionExit2DListener(
		CollisionExit2DCallback callback)
	{
		if (!callback)
			return 0;

		CollisionListenerHandle handle = 0;
		do
		{
			handle = m_NextCollisionListenerHandle++;
		} while (handle == 0 || m_CollisionEnterListeners.find(handle) != m_CollisionEnterListeners.end()
			|| m_CollisionExitListeners.find(handle) != m_CollisionExitListeners.end()
			|| m_TriggerEnterListeners.find(handle) != m_TriggerEnterListeners.end()
			|| m_TriggerExitListeners.find(handle) != m_TriggerExitListeners.end());
		m_CollisionExitListeners.emplace(handle, std::move(callback));
		return handle;
	}

	Scene::CollisionListenerHandle Scene::AddTriggerEnter2DListener(
		TriggerEnter2DCallback callback)
	{
		if (!callback)
			return 0;

		CollisionListenerHandle handle = 0;
		do
		{
			handle = m_NextCollisionListenerHandle++;
		} while (handle == 0 || m_CollisionEnterListeners.find(handle) != m_CollisionEnterListeners.end()
			|| m_CollisionExitListeners.find(handle) != m_CollisionExitListeners.end()
			|| m_TriggerEnterListeners.find(handle) != m_TriggerEnterListeners.end()
			|| m_TriggerExitListeners.find(handle) != m_TriggerExitListeners.end());
		m_TriggerEnterListeners.emplace(handle, std::move(callback));
		return handle;
	}

	Scene::CollisionListenerHandle Scene::AddTriggerExit2DListener(
		TriggerExit2DCallback callback)
	{
		if (!callback)
			return 0;

		CollisionListenerHandle handle = 0;
		do
		{
			handle = m_NextCollisionListenerHandle++;
		} while (handle == 0 || m_CollisionEnterListeners.find(handle) != m_CollisionEnterListeners.end()
			|| m_CollisionExitListeners.find(handle) != m_CollisionExitListeners.end()
			|| m_TriggerEnterListeners.find(handle) != m_TriggerEnterListeners.end()
			|| m_TriggerExitListeners.find(handle) != m_TriggerExitListeners.end());
		m_TriggerExitListeners.emplace(handle, std::move(callback));
		return handle;
	}

	bool Scene::RemoveCollision2DListener(CollisionListenerHandle handle)
	{
		if (handle == 0)
			return false;
		const size_t enterRemoved = m_CollisionEnterListeners.erase(handle);
		const size_t exitRemoved = m_CollisionExitListeners.erase(handle);
		const size_t triggerEnterRemoved = m_TriggerEnterListeners.erase(handle);
		const size_t triggerExitRemoved = m_TriggerExitListeners.erase(handle);
		return enterRemoved != 0 || exitRemoved != 0
			|| triggerEnterRemoved != 0 || triggerExitRemoved != 0;
	}

	bool Scene::DispatchPendingCollisionEvents()
	{
		if (!m_ContactListener)
			return false;

		const uint64_t runtimeGeneration = m_RuntimeSessionGeneration;
		const std::vector<SceneContactListener::PendingEvent> events =
			m_ContactListener->TakePendingEvents();
		const bool mayHaveInvokedUserCode = !events.empty()
			&& (m_ScriptSceneSessionID != 0
				|| !m_CollisionEnterListeners.empty()
				|| !m_CollisionExitListeners.empty()
				|| !m_TriggerEnterListeners.empty()
				|| !m_TriggerExitListeners.empty());
		if (m_ScriptSceneSessionID != 0 && !events.empty())
		{
			std::vector<Scripting::NativePhysicsEventV1> managedEvents;
			managedEvents.reserve(events.size());
			for (const SceneContactListener::PendingEvent& pending : events)
			{
				Scripting::NativePhysicsEventV1 event;
				if (pending.Pair.IsTrigger)
					event.Kind = static_cast<uint32_t>(pending.Type
						== SceneContactListener::PendingType::Enter
						? Scripting::NativePhysicsEventKind::TriggerEnter
						: Scripting::NativePhysicsEventKind::TriggerExit);
				else
					event.Kind = static_cast<uint32_t>(pending.Type
						== SceneContactListener::PendingType::Enter
						? Scripting::NativePhysicsEventKind::CollisionEnter
						: Scripting::NativePhysicsEventKind::CollisionExit);
				event.EntityA = { m_ScriptSceneSessionID, pending.Pair.A,
					m_RuntimeSessionGeneration };
				event.EntityB = { m_ScriptSceneSessionID, pending.Pair.B,
					m_RuntimeSessionGeneration };
				managedEvents.push_back(event);
			}
			Scripting::ScriptEngine::Get().DispatchPhysicsEvents(
				m_ScriptSceneSessionID, managedEvents);
		}

		// Snapshot callbacks so listener add/remove operations are iteration-safe.
		// A removed handle is checked again before invocation; listeners added by a
		// callback begin receiving events on the next dispatch batch.
		std::vector<std::pair<CollisionListenerHandle, CollisionEnter2DCallback>> enterListeners;
		enterListeners.reserve(m_CollisionEnterListeners.size());
		for (const auto& listener : m_CollisionEnterListeners)
			enterListeners.push_back(listener);
		std::vector<std::pair<CollisionListenerHandle, CollisionExit2DCallback>> exitListeners;
		exitListeners.reserve(m_CollisionExitListeners.size());
		for (const auto& listener : m_CollisionExitListeners)
			exitListeners.push_back(listener);
		std::vector<std::pair<CollisionListenerHandle, TriggerEnter2DCallback>> triggerEnterListeners;
		triggerEnterListeners.reserve(m_TriggerEnterListeners.size());
		for (const auto& listener : m_TriggerEnterListeners)
			triggerEnterListeners.push_back(listener);
		std::vector<std::pair<CollisionListenerHandle, TriggerExit2DCallback>> triggerExitListeners;
		triggerExitListeners.reserve(m_TriggerExitListeners.size());
		for (const auto& listener : m_TriggerExitListeners)
			triggerExitListeners.push_back(listener);
		std::sort(enterListeners.begin(), enterListeners.end(),
			[](const auto& left, const auto& right) { return left.first < right.first; });
		std::sort(exitListeners.begin(), exitListeners.end(),
			[](const auto& left, const auto& right) { return left.first < right.first; });
		std::sort(triggerEnterListeners.begin(), triggerEnterListeners.end(),
			[](const auto& left, const auto& right) { return left.first < right.first; });
		std::sort(triggerExitListeners.begin(), triggerExitListeners.end(),
			[](const auto& left, const auto& right) { return left.first < right.first; });

		for (const SceneContactListener::PendingEvent& pending : events)
		{
			if (!m_RuntimeRunning || runtimeGeneration != m_RuntimeSessionGeneration)
				break;

			const UUID uuidA(pending.Pair.A);
			const UUID uuidB(pending.Pair.B);
			const Entity originalA = FindEntityByUUID(uuidA);
			const Entity originalB = FindEntityByUUID(uuidB);
			if (!originalA || !originalB)
				continue;

			auto pairStillExists = [&]()
			{
				return m_RuntimeRunning && runtimeGeneration == m_RuntimeSessionGeneration
					&& FindEntityByUUID(uuidA) == originalA && FindEntityByUUID(uuidB) == originalB;
			};

			if (pending.Pair.IsTrigger)
			{
				if (pending.Type == SceneContactListener::PendingType::Enter)
				{
					const TriggerEnter2D event{ uuidA, uuidB };
					for (const auto& [handle, callback] : triggerEnterListeners)
					{
						if (!pairStillExists())
							break;
						if (m_TriggerEnterListeners.find(handle) != m_TriggerEnterListeners.end())
							callback(event);
					}
				}
				else
				{
					const TriggerExit2D event{ uuidA, uuidB };
					for (const auto& [handle, callback] : triggerExitListeners)
					{
						if (!pairStillExists())
							break;
						if (m_TriggerExitListeners.find(handle) != m_TriggerExitListeners.end())
							callback(event);
					}
				}
			}
			else if (pending.Type == SceneContactListener::PendingType::Enter)
			{
				const CollisionEnter2D event{ uuidA, uuidB };
				for (const auto& [handle, callback] : enterListeners)
				{
					if (!pairStillExists())
						break;
					if (m_CollisionEnterListeners.find(handle) != m_CollisionEnterListeners.end())
						callback(event);
				}
			}
			else
			{
				const CollisionExit2D event{ uuidA, uuidB };
				for (const auto& [handle, callback] : exitListeners)
				{
					if (!pairStillExists())
						break;
					if (m_CollisionExitListeners.find(handle) != m_CollisionExitListeners.end())
						callback(event);
				}
			}
		}
		return mayHaveInvokedUserCode;
	}

	std::optional<RaycastHit2D> Scene::Raycast2D(const glm::vec2& start,
		const glm::vec2& end, uint16_t layerMask, bool includeTriggers)
	{
		if (!m_RuntimeRunning || layerMask == 0 || !IsFinite(start) || !IsFinite(end))
			return std::nullopt;
		const glm::vec2 ray = end - start;
		if (glm::dot(ray, ray) <= std::numeric_limits<float>::epsilon())
			return std::nullopt;
		if (!SynchronizeRuntimePhysicsDefinitions(true) || !m_PhysicsWorld
			|| m_PhysicsWorld->IsLocked())
			return std::nullopt;

		ClosestRaycastCallback2D callback(this, layerMask, includeTriggers);
		m_PhysicsWorld->RayCast(&callback, { start.x, start.y }, { end.x, end.y });
		if (!callback.Hit || !FindEntityByUUID(callback.Hit->EntityID))
			return std::nullopt;
		return callback.Hit;
	}

	std::vector<PhysicsQueryHit2D> Scene::QueryAABB2D(const glm::vec2& lowerBound,
		const glm::vec2& upperBound, uint16_t layerMask, bool includeTriggers)
	{
		std::vector<PhysicsQueryHit2D> result;
		if (!m_RuntimeRunning || layerMask == 0
			|| !IsFinite(lowerBound) || !IsFinite(upperBound))
			return result;
		if (!SynchronizeRuntimePhysicsDefinitions(true) || !m_PhysicsWorld
			|| m_PhysicsWorld->IsLocked())
			return result;

		Physics2D::AABB bounds;
		bounds.lowerBound.Set(std::min(lowerBound.x, upperBound.x),
			std::min(lowerBound.y, upperBound.y));
		bounds.upperBound.Set(std::max(lowerBound.x, upperBound.x),
			std::max(lowerBound.y, upperBound.y));
		AABBQueryCallback2D callback(this, layerMask, includeTriggers);
		m_PhysicsWorld->QueryAABB(&callback, bounds);

		result.reserve(callback.Hits.size());
		for (const PhysicsQueryHit2D& hit : callback.Hits)
			if (FindEntityByUUID(hit.EntityID))
				result.push_back(hit);
		std::sort(result.begin(), result.end(), [](const auto& left, const auto& right)
		{
			const uint64_t leftID = static_cast<uint64_t>(left.EntityID);
			const uint64_t rightID = static_cast<uint64_t>(right.EntityID);
			if (leftID != rightID)
				return leftID < rightID;
			if (left.IsTrigger != right.IsTrigger)
				return left.IsTrigger < right.IsTrigger;
			return left.CollisionLayer < right.CollisionLayer;
		});
		result.erase(std::unique(result.begin(), result.end(), [](const auto& left, const auto& right)
		{
			return left.EntityID == right.EntityID;
		}), result.end());
		return result;
	}

	bool Scene::ApplyForce2D(UUID entityID, const glm::vec2& force, bool wake)
	{
		if (!IsFinite(force) || !SynchronizeRuntimePhysicsDefinitions(true)
			|| !m_PhysicsWorld || m_PhysicsWorld->IsLocked())
			return false;
		Physics2D::Body* body = FindRuntimeBody(entityID);
		if (!body || body->GetType() != Physics2D::dynamicBody)
			return false;
		body->ApplyForceToCenter({ force.x, force.y }, wake);
		return true;
	}

	bool Scene::ApplyForceAtPoint2D(UUID entityID, const glm::vec2& force,
		const glm::vec2& worldPoint, bool wake)
	{
		if (!IsFinite(force) || !IsFinite(worldPoint)
			|| !SynchronizeRuntimePhysicsDefinitions(true)
			|| !m_PhysicsWorld || m_PhysicsWorld->IsLocked())
			return false;
		Physics2D::Body* body = FindRuntimeBody(entityID);
		if (!body || body->GetType() != Physics2D::dynamicBody)
			return false;
		body->ApplyForce({ force.x, force.y }, { worldPoint.x, worldPoint.y }, wake);
		return true;
	}

	bool Scene::ApplyLinearImpulse2D(UUID entityID, const glm::vec2& impulse, bool wake)
	{
		if (!IsFinite(impulse) || !SynchronizeRuntimePhysicsDefinitions(true)
			|| !m_PhysicsWorld || m_PhysicsWorld->IsLocked())
			return false;
		Physics2D::Body* body = FindRuntimeBody(entityID);
		if (!body || body->GetType() != Physics2D::dynamicBody)
			return false;
		body->ApplyLinearImpulseToCenter({ impulse.x, impulse.y }, wake);
		return true;
	}

	bool Scene::ApplyLinearImpulseAtPoint2D(UUID entityID, const glm::vec2& impulse,
		const glm::vec2& worldPoint, bool wake)
	{
		if (!IsFinite(impulse) || !IsFinite(worldPoint)
			|| !SynchronizeRuntimePhysicsDefinitions(true)
			|| !m_PhysicsWorld || m_PhysicsWorld->IsLocked())
			return false;
		Physics2D::Body* body = FindRuntimeBody(entityID);
		if (!body || body->GetType() != Physics2D::dynamicBody)
			return false;
		body->ApplyLinearImpulse({ impulse.x, impulse.y },
			{ worldPoint.x, worldPoint.y }, wake);
		return true;
	}

	bool Scene::SetLinearVelocity2D(UUID entityID, const glm::vec2& velocity)
	{
		if (!IsFinite(velocity) || !SynchronizeRuntimePhysicsDefinitions(true)
			|| !m_PhysicsWorld || m_PhysicsWorld->IsLocked())
			return false;
		Physics2D::Body* body = FindRuntimeBody(entityID);
		if (!body || body->GetType() == Physics2D::staticBody)
			return false;
		body->SetLinearVelocity({ velocity.x, velocity.y });
		return true;
	}

	std::optional<glm::vec2> Scene::GetLinearVelocity2D(UUID entityID)
	{
		if (!SynchronizeRuntimePhysicsDefinitions(true) || !m_PhysicsWorld
			|| m_PhysicsWorld->IsLocked())
			return std::nullopt;
		Physics2D::Body* body = FindRuntimeBody(entityID);
		if (!body)
			return std::nullopt;
		const Physics2D::Vec2 velocity = body->GetLinearVelocity();
		return glm::vec2(velocity.x, velocity.y);
	}

	std::vector<ColliderDebugShape> Scene::GetColliderDebugShapes(bool useRuntimeFixtures) const
	{
		std::vector<ColliderDebugShape> result;

		if (useRuntimeFixtures)
		{
			if (!m_PhysicsWorld)
				return result;

			for (Physics2D::Body* body = m_PhysicsWorld->GetBodyList(); body; body = body->GetNext())
			{
				const uint64_t rawUUID = static_cast<uint64_t>(body->GetUserData().pointer);
				if (rawUUID == 0)
					continue;
				const UUID uuid(rawUUID);
				auto entityIt = m_EntityMap.find(uuid);
				if (entityIt == m_EntityMap.end() || !m_Registry.valid(entityIt->second)
					|| !m_Registry.all_of<ID>(entityIt->second)
					|| m_Registry.get<ID>(entityIt->second).id != uuid)
					continue;

				float z = 0.0f;
				if (m_Registry.all_of<Transform>(entityIt->second))
					z = m_Registry.get<Transform>(entityIt->second)._Translation.z;

				for (Physics2D::Fixture* fixture = body->GetFixtureList(); fixture; fixture = fixture->GetNext())
				{
					const Physics2D::Shape* shape = fixture->GetShape();
					if (!shape)
						continue;

					if (shape->GetType() == Physics2D::Shape::e_polygon)
					{
						const auto* polygon = static_cast<const Physics2D::PolygonShape*>(shape);
						if (polygon->m_count != 4)
							continue;

						Physics2D::Vec2 vertices[4];
						for (int32_t index = 0; index < 4; ++index)
							vertices[index] = Physics2D::Mul(body->GetTransform(), polygon->m_vertices[index]);
						const Physics2D::Vec2 edgeX = vertices[1] - vertices[0];
						const Physics2D::Vec2 edgeY = vertices[2] - vertices[1];
						const float width = edgeX.Length();
						const float height = edgeY.Length();
						if (!std::isfinite(width) || !std::isfinite(height)
							|| width <= Physics2D::epsilon || height <= Physics2D::epsilon)
							continue;

						const Physics2D::Vec2 center = 0.25f * (vertices[0] + vertices[1] + vertices[2] + vertices[3]);
						const float rotation = std::atan2(edgeX.y, edgeX.x);
						ColliderDebugShape debugShape;
						debugShape.Type = ColliderDebugShapeType::Box;
						debugShape.EntityID = uuid;
						debugShape.Enabled = true;
						debugShape.IsTrigger = fixture->IsSensor();
						debugShape.CollisionLayer = fixture->GetFilterData().categoryBits;
						debugShape.Center = { center.x, center.y };
						debugShape.HalfSize = { width * 0.5f, height * 0.5f };
						debugShape.Rotation = rotation;
						debugShape.Transform = MakeColliderDebugTransform(debugShape.Center, z,
							rotation, { width, height });
						result.push_back(debugShape);
					}
					else if (shape->GetType() == Physics2D::Shape::e_circle)
					{
						const auto* circle = static_cast<const Physics2D::CircleShape*>(shape);
						const Physics2D::Vec2 center = Physics2D::Mul(body->GetTransform(), circle->m_p);
						const float radius = circle->m_radius;
						if (!std::isfinite(center.x) || !std::isfinite(center.y)
							|| !std::isfinite(radius) || radius <= Physics2D::epsilon)
							continue;

						ColliderDebugShape debugShape;
						debugShape.Type = ColliderDebugShapeType::Circle;
						debugShape.EntityID = uuid;
						debugShape.Enabled = true;
						debugShape.IsTrigger = fixture->IsSensor();
						debugShape.CollisionLayer = fixture->GetFilterData().categoryBits;
						debugShape.Center = { center.x, center.y };
						debugShape.Radius = radius;
						debugShape.Rotation = body->GetAngle();
						debugShape.Transform = MakeColliderDebugTransform(debugShape.Center, z,
							0.0f, glm::vec2(radius * 2.0f));
						result.push_back(debugShape);
					}
				}
			}
			return result;
		}

		const auto boxView = m_Registry.view<ID, Transform, BoxCollider2D>();
		result.reserve(boxView.size_hint());
		for (ekit::Entity entity : boxView)
		{
			const auto& transform = boxView.get<Transform>(entity);
			const auto& collider = boxView.get<BoxCollider2D>(entity);
			if (!std::isfinite(collider.Offset.x) || !std::isfinite(collider.Offset.y)
				|| !std::isfinite(collider.Size.x) || !std::isfinite(collider.Size.y)
				|| collider.Size.x <= 0.0f || collider.Size.y <= 0.0f
				|| !IsValidColliderTransform2D(transform))
				continue;

			const glm::vec2 halfSize = glm::abs(collider.Size * glm::vec2(transform._Scale));
			const glm::vec2 center = TransformColliderOffset2D(transform, collider.Offset);
			if (!std::isfinite(center.x) || !std::isfinite(center.y)
				|| !std::isfinite(halfSize.x) || !std::isfinite(halfSize.y)
				|| halfSize.x <= Physics2D::epsilon || halfSize.y <= Physics2D::epsilon)
				continue;

			ColliderDebugShape debugShape;
			debugShape.Type = ColliderDebugShapeType::Box;
			debugShape.EntityID = boxView.get<ID>(entity).id;
			debugShape.Enabled = collider.Enabled;
			debugShape.IsTrigger = collider.IsTrigger;
			debugShape.CollisionLayer = collider.CollisionLayer;
			debugShape.Center = center;
			debugShape.HalfSize = halfSize;
			debugShape.Rotation = transform._Rotation.z;
			debugShape.Transform = MakeColliderDebugTransform(debugShape.Center, transform._Translation.z,
				debugShape.Rotation, halfSize * 2.0f);
			result.push_back(debugShape);
		}

		const auto circleView = m_Registry.view<ID, Transform, CircleCollider2D>();
		result.reserve(result.size() + circleView.size_hint());
		for (ekit::Entity entity : circleView)
		{
			const auto& transform = circleView.get<Transform>(entity);
			const auto& collider = circleView.get<CircleCollider2D>(entity);
			if (!std::isfinite(collider.Offset.x) || !std::isfinite(collider.Offset.y)
				|| !std::isfinite(collider.Radius) || collider.Radius <= 0.0f
				|| !IsValidColliderTransform2D(transform))
				continue;

			const float radiusScale = std::max(std::abs(transform._Scale.x),
				std::abs(transform._Scale.y));
			const float radius = collider.Radius * radiusScale;
			const glm::vec2 center = TransformColliderOffset2D(transform, collider.Offset);
			if (!std::isfinite(center.x) || !std::isfinite(center.y)
				|| !std::isfinite(radius) || radius <= Physics2D::epsilon)
				continue;

			ColliderDebugShape debugShape;
			debugShape.Type = ColliderDebugShapeType::Circle;
			debugShape.EntityID = circleView.get<ID>(entity).id;
			debugShape.Enabled = collider.Enabled;
			debugShape.IsTrigger = collider.IsTrigger;
			debugShape.CollisionLayer = collider.CollisionLayer;
			debugShape.Center = center;
			debugShape.Radius = radius;
			debugShape.Rotation = transform._Rotation.z;
			debugShape.Transform = MakeColliderDebugTransform(debugShape.Center, transform._Translation.z,
				0.0f, glm::vec2(radius * 2.0f));
			result.push_back(debugShape);
		}

		return result;
	}

}
