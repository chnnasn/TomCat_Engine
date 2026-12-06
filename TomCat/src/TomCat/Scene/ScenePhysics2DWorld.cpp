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

		bool IsValidPhysicsMaterial(float density, float friction, float restitution)
		{
			return std::isfinite(density) && density >= 0.0f
				&& std::isfinite(friction) && friction >= 0.0f
				&& std::isfinite(restitution) && restitution >= 0.0f && restitution <= 1.0f;
		}

		void HashPhysicsValue(uint64_t& hash, uint64_t value)
		{
			// 64-bit FNV-1a over a fixed-width value.
			for (uint32_t byte = 0; byte < 8; ++byte)
			{
				hash ^= (value >> (byte * 8)) & 0xffu;
				hash *= 1099511628211ull;
			}
		}

		void HashPhysicsFloat(uint64_t& hash, float value)
		{
			HashPhysicsValue(hash, std::bit_cast<uint32_t>(value));
		}

		// Concrete Box2D joint definitions for the runtime reconcile path. The
		// rebuild path builds these inline; both must stay field-compatible.
		// b2JointDef has no virtual destructor, so the owner must delete
		// through the concrete definition type that was allocated.
		using Box2DJointDefinitionPtr = std::unique_ptr<b2JointDef, void (*)(b2JointDef*)>;

		template<typename Definition>
		Box2DJointDefinitionPtr WrapBox2DJointDefinition(std::unique_ptr<Definition> definition)
		{
			return Box2DJointDefinitionPtr(definition.release(), [](b2JointDef* value)
			{
				delete static_cast<Definition*>(value);
			});
		}

		Box2DJointDefinitionPtr MakeBox2DJointDefinition(const RevoluteJoint2D& joint,
			b2Body* bodyA, b2Body* bodyB, const glm::vec2& scaledAnchorA,
			const glm::vec2& scaledAnchorB, float referenceAngle)
		{
			auto def = std::make_unique<b2RevoluteJointDef>();
			def->bodyA = bodyA;
			def->bodyB = bodyB;
			def->localAnchorA.Set(scaledAnchorA.x, scaledAnchorA.y);
			def->localAnchorB.Set(scaledAnchorB.x, scaledAnchorB.y);
			def->referenceAngle = referenceAngle;
			def->enableLimit = joint.EnableLimit;
			def->lowerAngle = joint.LowerAngle;
			def->upperAngle = joint.UpperAngle;
			def->enableMotor = joint.EnableMotor;
			def->motorSpeed = joint.MotorSpeed;
			def->maxMotorTorque = joint.MaxMotorTorque;
			def->collideConnected = joint.CollideConnected;
			return WrapBox2DJointDefinition(std::move(def));
		}

		Box2DJointDefinitionPtr MakeBox2DJointDefinition(const WeldJoint2D& joint,
			b2Body* bodyA, b2Body* bodyB, const glm::vec2& scaledAnchorA,
			const glm::vec2& scaledAnchorB, float referenceAngle)
		{
			auto def = std::make_unique<b2WeldJointDef>();
			def->bodyA = bodyA;
			def->bodyB = bodyB;
			def->localAnchorA.Set(scaledAnchorA.x, scaledAnchorA.y);
			def->localAnchorB.Set(scaledAnchorB.x, scaledAnchorB.y);
			def->referenceAngle = referenceAngle;
			def->collideConnected = joint.CollideConnected;
			if (joint.Frequency > 0.0f)
				b2AngularStiffness(def->stiffness, def->damping, joint.Frequency,
					joint.Damping, bodyA, bodyB);
			else
			{
				// Zero frequency means a rigid weld. A positive frequency uses
				// Damping as Box2D's damping ratio for a soft joint.
				def->stiffness = 0.0f;
				def->damping = 0.0f;
			}
			return WrapBox2DJointDefinition(std::move(def));
		}

		// Body-local, entity-scale-baked geometry of one merged tilemap rect.
		struct TilemapFixtureGeometry
		{
			glm::vec2 Center{ 0.0f };
			glm::vec2 HalfExtent{ 0.0f };
		};

		// Everything the fixture generation and the definition signature need,
		// computed once per tilemap collider so both paths agree by construction.
		struct TilemapCollisionPlan
		{
			bool WantsCollision = false;
			bool SupportedLayout = false;
			bool ValidParameters = false;
			uint64_t Signature = 0;
			// Empty when the plan wants collision but the layout cannot merge.
			std::vector<TilemapFixtureGeometry> Fixtures;
		};

		TilemapCollisionPlan PlanTilemapCollision(const Tilemap2D& tilemap,
			const TilemapCollider2D& collider, const Grid2D* grid,
			const Transform& transform, uint8_t entityLayer)
		{
			TilemapCollisionPlan plan;
			plan.WantsCollision = collider.Enabled;
			if (!plan.WantsCollision)
				return plan;
			plan.SupportedLayout = Tilemap2DRuntime::SupportsCollisionMerging(grid);
			const glm::vec2 stride = grid
				? grid->CellSize + grid->CellGap
				: tilemap.CellSize + tilemap.CellGap;
			plan.ValidParameters = std::isfinite(transform._Scale.x)
				&& std::isfinite(transform._Scale.y)
				&& std::isfinite(stride.x) && std::isfinite(stride.y)
				&& stride.x > 0.0f && stride.y > 0.0f
				&& collider.CollisionLayer != 0
				&& IsValidPhysicsMaterial(1.0f, collider.Friction,
					collider.Restitution)
				&& std::isfinite(collider.RestitutionThreshold)
				&& collider.RestitutionThreshold >= 0.0f;
			if (!plan.SupportedLayout || !plan.ValidParameters)
				return plan;

			const std::vector<Tilemap2DRuntime::CollisionRect2D> rects =
				Tilemap2DRuntime::GenerateCollisionRects(tilemap, grid);
			plan.Signature = 1469598103934665603ull;
			HashPhysicsValue(plan.Signature, entityLayer);
			HashPhysicsValue(plan.Signature, collider.CollisionLayer);
			HashPhysicsValue(plan.Signature, collider.CollisionMask);
			HashPhysicsFloat(plan.Signature, collider.Friction);
			HashPhysicsFloat(plan.Signature, collider.Restitution);
			HashPhysicsFloat(plan.Signature, collider.RestitutionThreshold);
			HashPhysicsFloat(plan.Signature, transform._Scale.x);
			HashPhysicsFloat(plan.Signature, transform._Scale.y);
			HashPhysicsFloat(plan.Signature, stride.x);
			HashPhysicsFloat(plan.Signature, stride.y);
			HashPhysicsValue(plan.Signature, rects.size());
			plan.Fixtures.reserve(rects.size());
			for (const Tilemap2DRuntime::CollisionRect2D& rect : rects)
			{
				// A row of cells spans a continuous wall: the merged rect is
				// CellCount * stride wide and centered between the end cells,
				// so CellGap is bridged instead of leaving seams.
				TilemapFixtureGeometry geometry;
				geometry.Center.x = (rect.Min.x + rect.Max.x) * 0.5f
					* stride.x * transform._Scale.x;
				geometry.Center.y = (rect.Min.y + rect.Max.y) * 0.5f
					* stride.y * transform._Scale.y;
				geometry.HalfExtent.x = (rect.Max.x - rect.Min.x + 1) * 0.5f
					* stride.x * std::abs(transform._Scale.x);
				geometry.HalfExtent.y = (rect.Max.y - rect.Min.y + 1) * 0.5f
					* stride.y * std::abs(transform._Scale.y);
				const bool rectValid = std::isfinite(geometry.Center.x)
					&& std::isfinite(geometry.Center.y)
					&& std::isfinite(geometry.HalfExtent.x)
					&& std::isfinite(geometry.HalfExtent.y)
					&& geometry.HalfExtent.x > b2_epsilon
					&& geometry.HalfExtent.y > b2_epsilon;
				if (!rectValid)
				{
					plan.Fixtures.clear();
					return plan;
				}
				HashPhysicsValue(plan.Signature,
					static_cast<uint64_t>(static_cast<uint32_t>(rect.Min.x)));
				HashPhysicsValue(plan.Signature,
					static_cast<uint64_t>(static_cast<uint32_t>(rect.Min.y)));
				HashPhysicsValue(plan.Signature,
					static_cast<uint64_t>(static_cast<uint32_t>(rect.Max.x)));
				HashPhysicsValue(plan.Signature,
					static_cast<uint64_t>(static_cast<uint32_t>(rect.Max.y)));
				plan.Fixtures.push_back(geometry);
			}
			return plan;
		}

		struct RuntimeBodyState
		{
			b2Vec2 Position{ 0.0f, 0.0f };
			float Angle = 0.0f;
			b2Vec2 LinearVelocity{ 0.0f, 0.0f };
			float AngularVelocity = 0.0f;
			bool Awake = true;
		};

	}

	static b2BodyType Rigidbody2DTypeToBox2DBody(Rigidbody2D::BodyType bodyType)
	{
		switch (bodyType)
		{
		case Rigidbody2D::BodyType::Static:    return b2_staticBody;
		case Rigidbody2D::BodyType::Dynamic:   return b2_dynamicBody;
		case Rigidbody2D::BodyType::Kinematic: return b2_kinematicBody;
		}

		TC_Core_Assert(false, "Unknown body type");
		return b2_staticBody;
	}

	void Scene::ResetRuntimePhysicsPointers()
	{
		for (entt::entity entity : m_Registry.view<Rigidbody2D>())
			m_Registry.get<Rigidbody2D>(entity).RuntimeBody = nullptr;
		for (entt::entity entity : m_Registry.view<BoxCollider2D>())
			m_Registry.get<BoxCollider2D>(entity).RuntimeFixture = nullptr;
		for (entt::entity entity : m_Registry.view<CircleCollider2D>())
			m_Registry.get<CircleCollider2D>(entity).RuntimeFixture = nullptr;
		for (entt::entity entity : m_Registry.view<DistanceJoint2D>())
			m_Registry.get<DistanceJoint2D>(entity).RuntimeJoint = nullptr;
		for (entt::entity entity : m_Registry.view<RevoluteJoint2D>())
			m_Registry.get<RevoluteJoint2D>(entity).RuntimeJoint = nullptr;
		for (entt::entity entity : m_Registry.view<WeldJoint2D>())
			m_Registry.get<WeldJoint2D>(entity).RuntimeJoint = nullptr;
	}

	b2Body* Scene::FindRuntimeBody(UUID entityID) const
	{
		auto bodyIt = m_RuntimeBodies.find(entityID);
		return bodyIt == m_RuntimeBodies.end() ? nullptr : bodyIt->second;
	}

	const Grid2D* Scene::FindTilemapGrid2D(UUID entityID) const
	{
		auto parentIt = m_ParentMap.find(entityID);
		if (parentIt == m_ParentMap.end())
			return nullptr;
		auto mapIt = m_EntityMap.find(parentIt->second);
		if (mapIt == m_EntityMap.end() || !m_Registry.valid(mapIt->second)
			|| !m_Registry.all_of<Grid2D>(mapIt->second))
			return nullptr;
		return &m_Registry.get<Grid2D>(mapIt->second);
	}

	uint64_t Scene::ComputeRuntimePhysicsDefinitionHash() const
	{
		uint64_t hash = 1469598103934665603ull;
		for (uint16_t mask : m_Physics2DSettings.CollisionMasks)
			HashPhysicsValue(hash, mask);
		std::unordered_set<UUID> physicsEntities;
		for (UUID uuid : m_EntityOrder)
		{
			auto mapIt = m_EntityMap.find(uuid);
			if (mapIt == m_EntityMap.end() || !m_Registry.valid(mapIt->second))
				continue;
			const entt::entity entity = mapIt->second;
			if (!IsActiveInHierarchy(Entity(entity, const_cast<Scene*>(this))))
				continue;
			if (m_Registry.any_of<Rigidbody2D, BoxCollider2D, CircleCollider2D,
				DistanceJoint2D, RevoluteJoint2D, WeldJoint2D>(entity))
				physicsEntities.insert(uuid);
			if (m_Registry.all_of<DistanceJoint2D>(entity))
			{
				const UUID connected = m_Registry.get<DistanceJoint2D>(entity).ConnectedEntity;
				auto connectedIt = m_EntityMap.find(connected);
				if (static_cast<uint64_t>(connected) != 0
					&& connectedIt != m_EntityMap.end()
					&& IsActiveInHierarchy(Entity(connectedIt->second,
						const_cast<Scene*>(this))))
					physicsEntities.insert(connected);
			}
			if (m_Registry.all_of<RevoluteJoint2D>(entity))
			{
				const UUID connected = m_Registry.get<RevoluteJoint2D>(entity).ConnectedEntity;
				auto connectedIt = m_EntityMap.find(connected);
				if (static_cast<uint64_t>(connected) != 0
					&& connectedIt != m_EntityMap.end()
					&& IsActiveInHierarchy(Entity(connectedIt->second,
						const_cast<Scene*>(this))))
					physicsEntities.insert(connected);
			}
			if (m_Registry.all_of<WeldJoint2D>(entity))
			{
				const UUID connected = m_Registry.get<WeldJoint2D>(entity).ConnectedEntity;
				auto connectedIt = m_EntityMap.find(connected);
				if (static_cast<uint64_t>(connected) != 0
					&& connectedIt != m_EntityMap.end()
					&& IsActiveInHierarchy(Entity(connectedIt->second,
						const_cast<Scene*>(this))))
					physicsEntities.insert(connected);
			}
		}

		HashPhysicsValue(hash, physicsEntities.size());
		for (UUID uuid : m_EntityOrder)
		{
			if (physicsEntities.find(uuid) == physicsEntities.end())
				continue;
			auto mapIt = m_EntityMap.find(uuid);
			if (mapIt == m_EntityMap.end() || !m_Registry.valid(mapIt->second))
				continue;
			const entt::entity entity = mapIt->second;
			HashPhysicsValue(hash, static_cast<uint64_t>(uuid));
			const bool hasMetadata = m_Registry.all_of<EntityMetadata>(entity);
			HashPhysicsValue(hash, hasMetadata);
			if (hasMetadata)
				HashPhysicsValue(hash, m_Registry.get<EntityMetadata>(entity).Layer);

			const bool hasTransform = m_Registry.all_of<Transform>(entity);
			HashPhysicsValue(hash, hasTransform);
			if (hasTransform)
			{
				const auto& transform = m_Registry.get<Transform>(entity);
				// The accepted hash is refreshed immediately after physics writes its
				// pose back. Any subsequent change therefore represents an authored or
				// scripted teleport and is applied at the next safe step boundary.
				HashPhysicsFloat(hash, transform._Translation.x);
				HashPhysicsFloat(hash, transform._Translation.y);
				HashPhysicsFloat(hash, transform._Rotation.z);
				HashPhysicsFloat(hash, transform._Scale.x);
				HashPhysicsFloat(hash, transform._Scale.y);
			}

			const bool hasRigidbody = m_Registry.all_of<Rigidbody2D>(entity);
			HashPhysicsValue(hash, hasRigidbody);
			if (hasRigidbody)
			{
				const auto& rigidbody = m_Registry.get<Rigidbody2D>(entity);
				HashPhysicsValue(hash, rigidbody.Enabled);
				HashPhysicsValue(hash, static_cast<uint64_t>(rigidbody.Type));
				HashPhysicsFloat(hash, rigidbody.GravityScale);
				HashPhysicsValue(hash, rigidbody.FixedRotation);
			}

			const bool hasBox = m_Registry.all_of<BoxCollider2D>(entity);
			HashPhysicsValue(hash, hasBox);
			if (hasBox)
			{
				const auto& collider = m_Registry.get<BoxCollider2D>(entity);
				HashPhysicsValue(hash, collider.Enabled);
				HashPhysicsValue(hash, collider.IsTrigger);
				HashPhysicsValue(hash, collider.CollisionLayer);
				HashPhysicsValue(hash, collider.CollisionMask);
				HashPhysicsFloat(hash, collider.Offset.x);
				HashPhysicsFloat(hash, collider.Offset.y);
				HashPhysicsFloat(hash, collider.Size.x);
				HashPhysicsFloat(hash, collider.Size.y);
				HashPhysicsFloat(hash, collider.Density);
				HashPhysicsFloat(hash, collider.Friction);
				HashPhysicsFloat(hash, collider.Restitution);
				HashPhysicsFloat(hash, collider.RestitutionThreshold);
			}

			const bool hasCircle = m_Registry.all_of<CircleCollider2D>(entity);
			HashPhysicsValue(hash, hasCircle);
			if (hasCircle)
			{
				const auto& collider = m_Registry.get<CircleCollider2D>(entity);
				HashPhysicsValue(hash, collider.Enabled);
				HashPhysicsValue(hash, collider.IsTrigger);
				HashPhysicsValue(hash, collider.CollisionLayer);
				HashPhysicsValue(hash, collider.CollisionMask);
				HashPhysicsFloat(hash, collider.Offset.x);
				HashPhysicsFloat(hash, collider.Offset.y);
				HashPhysicsFloat(hash, collider.Radius);
				HashPhysicsFloat(hash, collider.Density);
				HashPhysicsFloat(hash, collider.Friction);
				HashPhysicsFloat(hash, collider.Restitution);
			}

			const bool hasJoint = m_Registry.all_of<DistanceJoint2D>(entity);
			HashPhysicsValue(hash, hasJoint);
			if (hasJoint)
			{
				const auto& joint = m_Registry.get<DistanceJoint2D>(entity);
				HashPhysicsValue(hash, joint.Enabled);
				HashPhysicsValue(hash, static_cast<uint64_t>(joint.ConnectedEntity));
				HashPhysicsFloat(hash, joint.Anchor.x);
				HashPhysicsFloat(hash, joint.Anchor.y);
				HashPhysicsFloat(hash, joint.ConnectedAnchor.x);
				HashPhysicsFloat(hash, joint.ConnectedAnchor.y);
				HashPhysicsFloat(hash, joint.Distance);
				HashPhysicsFloat(hash, joint.Frequency);
				HashPhysicsFloat(hash, joint.Damping);
				HashPhysicsValue(hash, joint.CollideConnected);
			}
			const bool hasRevoluteJoint = m_Registry.all_of<RevoluteJoint2D>(entity);
			HashPhysicsValue(hash, hasRevoluteJoint);
			if (hasRevoluteJoint)
			{
				const auto& joint = m_Registry.get<RevoluteJoint2D>(entity);
				HashPhysicsValue(hash, joint.Enabled);
				HashPhysicsValue(hash, static_cast<uint64_t>(joint.ConnectedEntity));
				HashPhysicsFloat(hash, joint.Anchor.x);
				HashPhysicsFloat(hash, joint.Anchor.y);
				HashPhysicsFloat(hash, joint.ConnectedAnchor.x);
				HashPhysicsFloat(hash, joint.ConnectedAnchor.y);
				HashPhysicsValue(hash, joint.EnableLimit);
				HashPhysicsFloat(hash, joint.LowerAngle);
				HashPhysicsFloat(hash, joint.UpperAngle);
				HashPhysicsValue(hash, joint.EnableMotor);
				HashPhysicsFloat(hash, joint.MotorSpeed);
				HashPhysicsFloat(hash, joint.MaxMotorTorque);
				HashPhysicsValue(hash, joint.CollideConnected);
			}
			const bool hasWeldJoint = m_Registry.all_of<WeldJoint2D>(entity);
			HashPhysicsValue(hash, hasWeldJoint);
			if (hasWeldJoint)
			{
				const auto& joint = m_Registry.get<WeldJoint2D>(entity);
				HashPhysicsValue(hash, joint.Enabled);
				HashPhysicsValue(hash, static_cast<uint64_t>(joint.ConnectedEntity));
				HashPhysicsFloat(hash, joint.Anchor.x);
				HashPhysicsFloat(hash, joint.Anchor.y);
				HashPhysicsFloat(hash, joint.ConnectedAnchor.x);
				HashPhysicsFloat(hash, joint.ConnectedAnchor.y);
				HashPhysicsFloat(hash, joint.Frequency);
				HashPhysicsFloat(hash, joint.Damping);
				HashPhysicsValue(hash, joint.CollideConnected);
			}
		}
		return hash;
	}

	uint64_t Scene::ComputeRuntimePhysicsSettingsHash() const
	{
		uint64_t hash = 1469598103934665603ull;
		for (uint16_t mask : m_Physics2DSettings.CollisionMasks)
			HashPhysicsValue(hash, mask);
		return hash;
	}

	uint64_t Scene::ComputeRuntimeBodyDefinitionHash(UUID entityID) const
	{
		auto mapIt = m_EntityMap.find(entityID);
		if (mapIt == m_EntityMap.end() || !m_Registry.valid(mapIt->second)
			|| !m_Registry.all_of<Transform>(mapIt->second))
			return 0;
		const entt::entity handle = mapIt->second;
		const auto& transform = m_Registry.get<Transform>(handle);
		uint64_t hash = 1469598103934665603ull;
		HashPhysicsValue(hash, static_cast<uint64_t>(entityID));
		HashPhysicsFloat(hash, transform._Translation.x);
		HashPhysicsFloat(hash, transform._Translation.y);
		HashPhysicsFloat(hash, transform._Rotation.z);
		const bool explicitRigidbody = m_Registry.all_of<Rigidbody2D>(handle)
			&& m_Registry.get<Rigidbody2D>(handle).Enabled;
		HashPhysicsValue(hash, explicitRigidbody);
		if (explicitRigidbody)
		{
			const auto& rigidbody = m_Registry.get<Rigidbody2D>(handle);
			HashPhysicsValue(hash, static_cast<uint64_t>(rigidbody.Type));
			HashPhysicsFloat(hash, rigidbody.GravityScale);
			HashPhysicsValue(hash, rigidbody.FixedRotation);
		}
		return hash;
	}

	Scene::RuntimePhysicsDefinitions Scene::BuildRuntimePhysicsDefinitions() const
	{
		RuntimePhysicsDefinitions definitions;
		definitions.SettingsHash = ComputeRuntimePhysicsSettingsHash();
		if (!HasAny2DPhysicsComponents())
			return definitions;

		std::unordered_set<UUID> requiredBodies;
		auto inspectCandidate = [&](entt::entity handle)
		{
			if (!m_Registry.valid(handle) || !m_Registry.all_of<ID>(handle))
				return;
			const UUID uuid = m_Registry.get<ID>(handle).id;
			if (requiredBodies.contains(uuid))
				return;
			auto mapIt = m_EntityMap.find(uuid);
			if (mapIt == m_EntityMap.end() || mapIt->second != handle)
				return;
			Entity entity(handle, const_cast<Scene*>(this));
			if (!IsActiveInHierarchy(entity))
				return;

			const bool hasRigidbody = m_Registry.all_of<Rigidbody2D>(handle);
			const bool rigidbodyEnabled = hasRigidbody
				&& m_Registry.get<Rigidbody2D>(handle).Enabled;
			const bool colliderEnabled =
				(m_Registry.all_of<BoxCollider2D>(handle)
					&& m_Registry.get<BoxCollider2D>(handle).Enabled)
				|| (m_Registry.all_of<CircleCollider2D>(handle)
					&& m_Registry.get<CircleCollider2D>(handle).Enabled);
			const bool tilemapCollisionEnabled =
				m_Registry.all_of<Tilemap2D, TilemapCollider2D>(handle)
				&& m_Registry.get<TilemapCollider2D>(handle).Enabled;
			if (rigidbodyEnabled
				|| (!hasRigidbody
					&& (colliderEnabled || tilemapCollisionEnabled)))
				requiredBodies.insert(uuid);
		};
		for (entt::entity h : m_Registry.view<Rigidbody2D>()) inspectCandidate(h);
		for (entt::entity h : m_Registry.view<BoxCollider2D>()) inspectCandidate(h);
		for (entt::entity h : m_Registry.view<CircleCollider2D>()) inspectCandidate(h);
		for (entt::entity h : m_Registry.view<Tilemap2D, TilemapCollider2D>()) inspectCandidate(h);

		// Valid distance, revolute and weld joints materialize implicit static endpoint bodies.
		auto materializeJointEndpoints = [&](auto componentTag)
		{
			using JointType = decltype(componentTag);
			(void)sizeof(componentTag);
			for (entt::entity handle : m_Registry.view<ID, JointType>())
			{
				const UUID uuid = m_Registry.get<ID>(handle).id;
				auto mapIt = m_EntityMap.find(uuid);
				if (mapIt == m_EntityMap.end() || mapIt->second != handle)
					continue;
				Entity entity(handle, const_cast<Scene*>(this));
				const auto& joint = m_Registry.get<JointType>(handle);
				Entity connected;
				auto connectedIt = m_EntityMap.find(joint.ConnectedEntity);
				if (connectedIt != m_EntityMap.end() && m_Registry.valid(connectedIt->second))
					connected = Entity(connectedIt->second, const_cast<Scene*>(this));
				if (!joint.Enabled || !connected || joint.ConnectedEntity == uuid
					|| !IsActiveInHierarchy(entity) || !IsActiveInHierarchy(connected))
					continue;
				const bool ownerBlocked = entity.HasComponent<Rigidbody2D>()
					&& !m_Registry.get<Rigidbody2D>(handle).Enabled;
				const bool connectedBlocked = connected.HasComponent<Rigidbody2D>()
					&& !m_Registry.get<Rigidbody2D>(connectedIt->second).Enabled;
				if (!ownerBlocked && !connectedBlocked)
				{
					requiredBodies.insert(uuid);
					requiredBodies.insert(joint.ConnectedEntity);
				}
			}
		};
		materializeJointEndpoints(DistanceJoint2D{});
		materializeJointEndpoints(RevoluteJoint2D{});
		materializeJointEndpoints(WeldJoint2D{});

		for (UUID uuid : requiredBodies)
		{
			auto mapIt = m_EntityMap.find(uuid);
			if (mapIt == m_EntityMap.end() || !m_Registry.valid(mapIt->second)
				|| !m_Registry.all_of<Transform>(mapIt->second))
				continue;
			const entt::entity handle = mapIt->second;
			const auto& transform = m_Registry.get<Transform>(handle);
			if (!std::isfinite(transform._Translation.x)
				|| !std::isfinite(transform._Translation.y)
				|| !std::isfinite(transform._Rotation.z))
				continue;

			definitions.Bodies.emplace(uuid,
				ComputeRuntimeBodyDefinitionHash(uuid));

			const uint8_t entityLayer = m_Registry.all_of<EntityMetadata>(handle)
				? m_Registry.get<EntityMetadata>(handle).Layer : 0;
			if (m_Registry.all_of<BoxCollider2D>(handle))
			{
				const auto& collider = m_Registry.get<BoxCollider2D>(handle);
				const float halfWidth = std::abs(collider.Size.x * transform._Scale.x);
				const float halfHeight = std::abs(collider.Size.y * transform._Scale.y);
				const float centerX = collider.Offset.x * transform._Scale.x;
				const float centerY = collider.Offset.y * transform._Scale.y;
				const bool valid = collider.Enabled
					&& std::isfinite(collider.Offset.x) && std::isfinite(collider.Offset.y)
					&& std::isfinite(collider.Size.x) && std::isfinite(collider.Size.y)
					&& collider.Size.x > 0.0f && collider.Size.y > 0.0f
					&& std::isfinite(transform._Scale.x) && std::isfinite(transform._Scale.y)
					&& IsValidPhysicsMaterial(collider.Density, collider.Friction,
						collider.Restitution)
					&& std::isfinite(collider.RestitutionThreshold)
					&& collider.RestitutionThreshold >= 0.0f
					&& collider.CollisionLayer != 0
					&& std::isfinite(halfWidth) && std::isfinite(halfHeight)
					&& std::isfinite(centerX) && std::isfinite(centerY)
					&& halfWidth > b2_epsilon && halfHeight > b2_epsilon;
				if (valid)
				{
					uint64_t hash = 1469598103934665603ull;
					HashPhysicsValue(hash, entityLayer);
					HashPhysicsValue(hash, collider.IsTrigger);
					HashPhysicsValue(hash, collider.CollisionLayer);
					HashPhysicsValue(hash, collider.CollisionMask);
					HashPhysicsFloat(hash, collider.Offset.x);
					HashPhysicsFloat(hash, collider.Offset.y);
					HashPhysicsFloat(hash, collider.Size.x);
					HashPhysicsFloat(hash, collider.Size.y);
					HashPhysicsFloat(hash, transform._Scale.x);
					HashPhysicsFloat(hash, transform._Scale.y);
					HashPhysicsFloat(hash, collider.Density);
					HashPhysicsFloat(hash, collider.Friction);
					HashPhysicsFloat(hash, collider.Restitution);
					HashPhysicsFloat(hash, collider.RestitutionThreshold);
					definitions.BoxFixtures.emplace(uuid, hash);
				}
			}

			if (m_Registry.all_of<CircleCollider2D>(handle))
			{
				const auto& collider = m_Registry.get<CircleCollider2D>(handle);
				const float radiusScale = std::max(std::abs(transform._Scale.x),
					std::abs(transform._Scale.y));
				const float radius = collider.Radius * radiusScale;
				const float centerX = collider.Offset.x * transform._Scale.x;
				const float centerY = collider.Offset.y * transform._Scale.y;
				const bool valid = collider.Enabled
					&& std::isfinite(collider.Offset.x) && std::isfinite(collider.Offset.y)
					&& std::isfinite(collider.Radius) && collider.Radius > 0.0f
					&& std::isfinite(radiusScale)
					&& IsValidPhysicsMaterial(collider.Density, collider.Friction,
						collider.Restitution)
					&& collider.CollisionLayer != 0
					&& std::isfinite(radius) && std::isfinite(centerX)
					&& std::isfinite(centerY) && radius > b2_epsilon;
				if (valid)
				{
					uint64_t hash = 1469598103934665603ull;
					HashPhysicsValue(hash, entityLayer);
					HashPhysicsValue(hash, collider.IsTrigger);
					HashPhysicsValue(hash, collider.CollisionLayer);
					HashPhysicsValue(hash, collider.CollisionMask);
					HashPhysicsFloat(hash, collider.Offset.x);
					HashPhysicsFloat(hash, collider.Offset.y);
					HashPhysicsFloat(hash, collider.Radius);
					HashPhysicsFloat(hash, transform._Scale.x);
					HashPhysicsFloat(hash, transform._Scale.y);
					HashPhysicsFloat(hash, collider.Density);
					HashPhysicsFloat(hash, collider.Friction);
					HashPhysicsFloat(hash, collider.Restitution);
					definitions.CircleFixtures.emplace(uuid, hash);
				}
			}

			if (m_Registry.all_of<Tilemap2D, TilemapCollider2D>(handle))
			{
				const auto& collider =
					m_Registry.get<TilemapCollider2D>(handle);
				const auto& tilemap = m_Registry.get<Tilemap2D>(handle);
				const TilemapCollisionPlan plan = PlanTilemapCollision(tilemap,
					collider, FindTilemapGrid2D(uuid), transform, entityLayer);
				if (!plan.Fixtures.empty())
					definitions.TilemapFixtures.emplace(uuid, plan.Signature);
			}
		}

		for (entt::entity handle : m_Registry.view<ID, DistanceJoint2D, Transform>())
		{
			const UUID uuid = m_Registry.get<ID>(handle).id;
			auto mapIt = m_EntityMap.find(uuid);
			if (mapIt == m_EntityMap.end() || mapIt->second != handle)
				continue;
			const auto& joint = m_Registry.get<DistanceJoint2D>(handle);
			auto connectedIt = m_EntityMap.find(joint.ConnectedEntity);
			if (!joint.Enabled || connectedIt == m_EntityMap.end()
				|| !m_Registry.valid(connectedIt->second)
				|| !m_Registry.all_of<Transform>(connectedIt->second)
				|| definitions.Bodies.find(uuid) == definitions.Bodies.end()
				|| definitions.Bodies.find(joint.ConnectedEntity)
					== definitions.Bodies.end()
				|| uuid == joint.ConnectedEntity)
				continue;

			const glm::vec2 scaleA =
				glm::vec2(m_Registry.get<Transform>(mapIt->second)._Scale);
			const glm::vec2 scaleB =
				glm::vec2(m_Registry.get<Transform>(connectedIt->second)._Scale);
			const glm::vec2 scaledAnchorA = joint.Anchor * scaleA;
			const glm::vec2 scaledAnchorB = joint.ConnectedAnchor * scaleB;
			const bool valid = std::isfinite(joint.Anchor.x)
				&& std::isfinite(joint.Anchor.y)
				&& std::isfinite(joint.ConnectedAnchor.x)
				&& std::isfinite(joint.ConnectedAnchor.y)
				&& IsFinite(scaleA) && IsFinite(scaleB)
				&& IsFinite(scaledAnchorA) && IsFinite(scaledAnchorB)
				&& std::isfinite(joint.Distance) && joint.Distance > 0.0f
				&& std::isfinite(joint.Frequency) && joint.Frequency >= 0.0f
				&& std::isfinite(joint.Damping)
				&& joint.Damping >= 0.0f && joint.Damping <= 1.0f;
			if (!valid)
				continue;

			uint64_t hash = 1469598103934665603ull;
			HashPhysicsValue(hash, static_cast<uint64_t>(joint.ConnectedEntity));
			HashPhysicsFloat(hash, joint.Anchor.x);
			HashPhysicsFloat(hash, joint.Anchor.y);
			HashPhysicsFloat(hash, joint.ConnectedAnchor.x);
			HashPhysicsFloat(hash, joint.ConnectedAnchor.y);
			HashPhysicsFloat(hash, joint.Distance);
			HashPhysicsFloat(hash, joint.Frequency);
			HashPhysicsFloat(hash, joint.Damping);
			HashPhysicsValue(hash, joint.CollideConnected);
			HashPhysicsFloat(hash, scaleA.x);
			HashPhysicsFloat(hash, scaleA.y);
			HashPhysicsFloat(hash, scaleB.x);
			HashPhysicsFloat(hash, scaleB.y);
			auto hashEndpointBodyType = [&](entt::entity endpoint)
			{
				const bool explicitRigidbody =
					m_Registry.all_of<Rigidbody2D>(endpoint)
					&& m_Registry.get<Rigidbody2D>(endpoint).Enabled;
				HashPhysicsValue(hash, explicitRigidbody);
				if (explicitRigidbody)
				{
					const auto& rigidbody = m_Registry.get<Rigidbody2D>(endpoint);
					HashPhysicsValue(hash,
						static_cast<uint64_t>(rigidbody.Type));
					HashPhysicsFloat(hash, rigidbody.GravityScale);
					HashPhysicsValue(hash, rigidbody.FixedRotation);
				}
			};
			hashEndpointBodyType(mapIt->second);
			hashEndpointBodyType(connectedIt->second);
			if (auto it = definitions.BoxFixtures.find(uuid);
				it != definitions.BoxFixtures.end())
				HashPhysicsValue(hash, it->second);
			if (auto it = definitions.CircleFixtures.find(uuid);
				it != definitions.CircleFixtures.end())
				HashPhysicsValue(hash, it->second);
			if (auto it = definitions.BoxFixtures.find(joint.ConnectedEntity);
				it != definitions.BoxFixtures.end())
				HashPhysicsValue(hash, it->second);
			if (auto it = definitions.CircleFixtures.find(joint.ConnectedEntity);
				it != definitions.CircleFixtures.end())
				HashPhysicsValue(hash, it->second);
			definitions.DistanceJoints.emplace(uuid, hash);
		}

		// Revolute and weld joints collect their runtime definitions through
		// the same endpoint rules as distance joints; only validity and the
		// hashed fields differ per joint type.
		auto defineJoint = [&](auto componentTag,
			std::unordered_map<UUID, uint64_t>& definitionsMap,
			auto&& isValidJoint, auto&& hashJointFields)
		{
			using JointType = decltype(componentTag);
			for (entt::entity handle : m_Registry.view<ID, JointType, Transform>())
			{
				const UUID uuid = m_Registry.get<ID>(handle).id;
				auto mapIt = m_EntityMap.find(uuid);
				if (mapIt == m_EntityMap.end() || mapIt->second != handle)
					continue;
				const auto& joint = m_Registry.get<JointType>(handle);
				auto connectedIt = m_EntityMap.find(joint.ConnectedEntity);
				if (!joint.Enabled || connectedIt == m_EntityMap.end()
					|| !m_Registry.valid(connectedIt->second)
					|| !m_Registry.all_of<Transform>(connectedIt->second)
					|| definitions.Bodies.find(uuid) == definitions.Bodies.end()
					|| definitions.Bodies.find(joint.ConnectedEntity)
						== definitions.Bodies.end()
					|| uuid == joint.ConnectedEntity)
					continue;

				const glm::vec2 scaleA =
					glm::vec2(m_Registry.get<Transform>(mapIt->second)._Scale);
				const glm::vec2 scaleB =
					glm::vec2(m_Registry.get<Transform>(connectedIt->second)._Scale);
				const glm::vec2 scaledAnchorA = joint.Anchor * scaleA;
				const glm::vec2 scaledAnchorB = joint.ConnectedAnchor * scaleB;
				if (!std::isfinite(joint.Anchor.x) || !std::isfinite(joint.Anchor.y)
					|| !std::isfinite(joint.ConnectedAnchor.x)
					|| !std::isfinite(joint.ConnectedAnchor.y)
					|| !IsFinite(scaleA) || !IsFinite(scaleB)
					|| !IsFinite(scaledAnchorA) || !IsFinite(scaledAnchorB)
					|| !isValidJoint(joint))
					continue;

				uint64_t hash = 1469598103934665603ull;
				HashPhysicsValue(hash, static_cast<uint64_t>(joint.ConnectedEntity));
				hashJointFields(hash, joint);
				HashPhysicsFloat(hash, scaleA.x);
				HashPhysicsFloat(hash, scaleA.y);
				HashPhysicsFloat(hash, scaleB.x);
				HashPhysicsFloat(hash, scaleB.y);
				auto hashEndpointBodyType = [&](entt::entity endpoint)
				{
					const bool explicitRigidbody =
						m_Registry.all_of<Rigidbody2D>(endpoint)
						&& m_Registry.get<Rigidbody2D>(endpoint).Enabled;
					HashPhysicsValue(hash, explicitRigidbody);
					if (explicitRigidbody)
					{
						const auto& rigidbody = m_Registry.get<Rigidbody2D>(endpoint);
						HashPhysicsValue(hash,
							static_cast<uint64_t>(rigidbody.Type));
						HashPhysicsFloat(hash, rigidbody.GravityScale);
						HashPhysicsValue(hash, rigidbody.FixedRotation);
					}
				};
				hashEndpointBodyType(mapIt->second);
				hashEndpointBodyType(connectedIt->second);
				if (auto it = definitions.BoxFixtures.find(uuid);
					it != definitions.BoxFixtures.end())
					HashPhysicsValue(hash, it->second);
				if (auto it = definitions.CircleFixtures.find(uuid);
					it != definitions.CircleFixtures.end())
					HashPhysicsValue(hash, it->second);
				if (auto it = definitions.BoxFixtures.find(joint.ConnectedEntity);
					it != definitions.BoxFixtures.end())
					HashPhysicsValue(hash, it->second);
				if (auto it = definitions.CircleFixtures.find(joint.ConnectedEntity);
					it != definitions.CircleFixtures.end())
					HashPhysicsValue(hash, it->second);
				definitionsMap.emplace(uuid, hash);
			}
		};
		defineJoint(RevoluteJoint2D{}, definitions.RevoluteJoints,
			[](const RevoluteJoint2D& joint)
			{
				return std::isfinite(joint.LowerAngle) && std::isfinite(joint.UpperAngle)
					&& std::isfinite(joint.MotorSpeed) && std::isfinite(joint.MaxMotorTorque)
					&& (!joint.EnableLimit || joint.LowerAngle <= joint.UpperAngle)
					&& (!joint.EnableMotor || joint.MaxMotorTorque >= 0.0f);
			},
			[](uint64_t& hash, const RevoluteJoint2D& joint)
			{
				HashPhysicsFloat(hash, joint.Anchor.x);
				HashPhysicsFloat(hash, joint.Anchor.y);
				HashPhysicsFloat(hash, joint.ConnectedAnchor.x);
				HashPhysicsFloat(hash, joint.ConnectedAnchor.y);
				HashPhysicsValue(hash, joint.EnableLimit);
				HashPhysicsFloat(hash, joint.LowerAngle);
				HashPhysicsFloat(hash, joint.UpperAngle);
				HashPhysicsValue(hash, joint.EnableMotor);
				HashPhysicsFloat(hash, joint.MotorSpeed);
				HashPhysicsFloat(hash, joint.MaxMotorTorque);
				HashPhysicsValue(hash, joint.CollideConnected);
			});
		defineJoint(WeldJoint2D{}, definitions.WeldJoints,
			[](const WeldJoint2D& joint)
			{
				return std::isfinite(joint.Frequency) && joint.Frequency >= 0.0f
					&& std::isfinite(joint.Damping)
					&& joint.Damping >= 0.0f && joint.Damping <= 1.0f;
			},
			[](uint64_t& hash, const WeldJoint2D& joint)
			{
				HashPhysicsFloat(hash, joint.Anchor.x);
				HashPhysicsFloat(hash, joint.Anchor.y);
				HashPhysicsFloat(hash, joint.ConnectedAnchor.x);
				HashPhysicsFloat(hash, joint.ConnectedAnchor.y);
				HashPhysicsFloat(hash, joint.Frequency);
				HashPhysicsFloat(hash, joint.Damping);
				HashPhysicsValue(hash, joint.CollideConnected);
			});

		return definitions;
	}

	bool Scene::RebuildRuntimePhysicsWorld(bool preserveState)
	{
		if (!m_RuntimeRunning || !m_ContactListener || !m_ContactFilter)
			return false;
		if (m_PhysicsWorld && m_PhysicsWorld->IsLocked())
			return false;
		++m_RuntimePhysicsSyncStatistics.WorldRebuilds;

		std::unordered_map<UUID, RuntimeBodyState> previousStates;
		if (preserveState)
		{
			previousStates.reserve(m_RuntimeBodies.size());
			for (const auto& [uuid, body] : m_RuntimeBodies)
			{
				if (!body)
					continue;
				previousStates.emplace(uuid, RuntimeBodyState{ body->GetPosition(), body->GetAngle(),
					body->GetLinearVelocity(), body->GetAngularVelocity(), body->IsAwake() });
				Entity entity = FindEntityByUUID(uuid);
				if (entity && !IsActiveInHierarchy(entity)
					&& entity.HasComponent<Rigidbody2D>())
				{
					const auto& rigidbody = entity.GetComponent<Rigidbody2D>();
					if (rigidbody.Enabled
						&& rigidbody.Type != Rigidbody2D::BodyType::Static)
					{
						const b2Vec2 velocity = body->GetLinearVelocity();
						m_SuspendedRuntimeBodyStates.insert_or_assign(uuid,
							SuspendedRuntimeBodyState{ velocity.x, velocity.y,
								body->GetAngularVelocity(), body->IsAwake() });
					}
				}
			}
			for (auto iterator = m_SuspendedRuntimeBodyStates.begin();
				iterator != m_SuspendedRuntimeBodyStates.end();)
			{
				Entity entity = FindEntityByUUID(iterator->first);
				const bool remainsSuspendable = entity
					&& entity.HasComponent<Rigidbody2D>()
					&& entity.GetComponent<Rigidbody2D>().Enabled
					&& entity.GetComponent<Rigidbody2D>().Type
						!= Rigidbody2D::BodyType::Static;
				if (!remainsSuspendable)
					iterator = m_SuspendedRuntimeBodyStates.erase(iterator);
				else
					++iterator;
			}
		}
		else
			m_SuspendedRuntimeBodyStates.clear();

		if (m_PhysicsWorld)
		{
			m_RuntimePhysicsSyncStatistics.BodiesDestroyed += m_RuntimeBodies.size();
			m_RuntimePhysicsSyncStatistics.BoxFixturesDestroyed
				+= m_RuntimeBoxFixtures.size();
			m_RuntimePhysicsSyncStatistics.CircleFixturesDestroyed
				+= m_RuntimeCircleFixtures.size();
			{
				uint64_t tilemapFixtures = 0;
				for (const auto& [uuid, fixtures] : m_RuntimeTilemapFixtures)
					tilemapFixtures += fixtures.size();
				m_RuntimePhysicsSyncStatistics.TilemapFixturesDestroyed
					+= tilemapFixtures;
			}
			m_RuntimePhysicsSyncStatistics.DistanceJointsDestroyed
				+= m_RuntimeDistanceJoints.size();
			m_RuntimePhysicsSyncStatistics.RevoluteJointsDestroyed
				+= m_RuntimeRevoluteJoints.size();
			m_RuntimePhysicsSyncStatistics.WeldJointsDestroyed
				+= m_RuntimeWeldJoints.size();
			m_PhysicsWorld->SetContactListener(nullptr);
			m_ContactListener->PrepareForWorldRebuild();
			delete m_PhysicsWorld;
		}
		ResetRuntimePhysicsPointers();
		m_RuntimeBodies.clear();
		m_RuntimeBoxFixtures.clear();
		m_RuntimeCircleFixtures.clear();
		m_RuntimeTilemapFixtures.clear();
		m_RuntimeDistanceJoints.clear();
		m_RuntimeRevoluteJoints.clear();
		m_RuntimeWeldJoints.clear();
		m_RuntimePhysicsPoses.clear();
		// Gravity is project data (Project Settings > Physics 2D); it is fixed
		// for the lifetime of the runtime world, like Unity.
		m_PhysicsWorld = new b2World({ m_Physics2DSettings.GravityX,
			m_Physics2DSettings.GravityY });
		m_PhysicsWorld->SetContactFilter(m_ContactFilter);
		m_PhysicsWorld->SetContactListener(m_ContactListener);

		std::unordered_set<UUID> requiredBodies;
		for (UUID uuid : m_EntityOrder)
		{
			Entity entity = FindEntityByUUID(uuid);
			if (!entity || !IsActiveInHierarchy(entity))
				continue;
			const bool hasRigidbody = entity.HasComponent<Rigidbody2D>();
			const bool rigidbodyEnabled = hasRigidbody && entity.GetComponent<Rigidbody2D>().Enabled;
			const bool colliderEnabled = (entity.HasComponent<BoxCollider2D>()
				&& entity.GetComponent<BoxCollider2D>().Enabled)
				|| (entity.HasComponent<CircleCollider2D>()
					&& entity.GetComponent<CircleCollider2D>().Enabled);
			const bool tilemapCollisionEnabled =
				entity.HasComponent<Tilemap2D>() && entity.HasComponent<TilemapCollider2D>()
				&& entity.GetComponent<TilemapCollider2D>().Enabled;
			if (rigidbodyEnabled
				|| (!hasRigidbody && (colliderEnabled || tilemapCollisionEnabled)))
				requiredBodies.insert(uuid);
		}

		for (UUID uuid : m_EntityOrder)
		{
			Entity entity = FindEntityByUUID(uuid);
			if (!entity || !entity.HasComponent<DistanceJoint2D>())
				continue;
			const auto& joint = entity.GetComponent<DistanceJoint2D>();
			Entity connected = FindEntityByUUID(joint.ConnectedEntity);
			if (!joint.Enabled || !connected || joint.ConnectedEntity == uuid
				|| !IsActiveInHierarchy(entity)
				|| !IsActiveInHierarchy(connected))
				continue;
			const bool ownerBlocked = entity.HasComponent<Rigidbody2D>()
				&& !entity.GetComponent<Rigidbody2D>().Enabled;
			const bool connectedBlocked = connected.HasComponent<Rigidbody2D>()
				&& !connected.GetComponent<Rigidbody2D>().Enabled;
			if (!ownerBlocked && !connectedBlocked)
			{
				requiredBodies.insert(uuid);
				requiredBodies.insert(joint.ConnectedEntity);
			}
		}

		// Valid revolute and weld joints materialize implicit static endpoint
		// bodies through the same rule as distance joints.
		auto materializeJointEndpoints = [&](auto componentTag)
		{
			using JointType = decltype(componentTag);
			(void)sizeof(componentTag);
			for (UUID uuid : m_EntityOrder)
			{
				auto mapIt = m_EntityMap.find(uuid);
				if (mapIt == m_EntityMap.end() || !m_Registry.valid(mapIt->second)
					|| !m_Registry.all_of<JointType>(mapIt->second))
					continue;
				Entity entity(mapIt->second, const_cast<Scene*>(this));
				const auto& joint = m_Registry.get<JointType>(mapIt->second);
				Entity connected;
				auto connectedIt = m_EntityMap.find(joint.ConnectedEntity);
				if (connectedIt != m_EntityMap.end() && m_Registry.valid(connectedIt->second))
					connected = Entity(connectedIt->second, const_cast<Scene*>(this));
				if (!joint.Enabled || !connected || joint.ConnectedEntity == uuid
					|| !IsActiveInHierarchy(entity) || !IsActiveInHierarchy(connected))
					continue;
				const bool ownerBlocked = entity.HasComponent<Rigidbody2D>()
					&& !entity.GetComponent<Rigidbody2D>().Enabled;
				const bool connectedBlocked = connected.HasComponent<Rigidbody2D>()
					&& !connected.GetComponent<Rigidbody2D>().Enabled;
				if (!ownerBlocked && !connectedBlocked)
				{
					requiredBodies.insert(uuid);
					requiredBodies.insert(joint.ConnectedEntity);
				}
			}
		};
		materializeJointEndpoints(RevoluteJoint2D{});
		materializeJointEndpoints(WeldJoint2D{});

		for (UUID uuid : m_EntityOrder)
		{
			if (requiredBodies.find(uuid) == requiredBodies.end())
				continue;
			Entity entity = FindEntityByUUID(uuid);
			if (!entity || !entity.HasComponent<Transform>())
				continue;
			auto& transform = entity.GetComponent<Transform>();
			if (!std::isfinite(transform._Translation.x) || !std::isfinite(transform._Translation.y)
				|| !std::isfinite(transform._Rotation.z))
			{
				TC_Core_Warn("Skipping 2D physics body with a non-finite transform on entity '{0}'",
					entity.GetName());
				continue;
			}

			b2BodyDef bodyDef;
			if (entity.HasComponent<Rigidbody2D>() && entity.GetComponent<Rigidbody2D>().Enabled)
			{
				const auto& rigidbody = entity.GetComponent<Rigidbody2D>();
				bodyDef.type = Rigidbody2DTypeToBox2DBody(rigidbody.Type);
				bodyDef.gravityScale = rigidbody.GravityScale;
				bodyDef.fixedRotation = rigidbody.FixedRotation;
			}
			else
				bodyDef.type = b2_staticBody;
			bodyDef.position.Set(transform._Translation.x, transform._Translation.y);
			bodyDef.angle = transform._Rotation.z;
			if (auto stateIt = previousStates.find(uuid); stateIt != previousStates.end())
			{
				// ECS is the authoritative pose at a definition boundary. It already
				// contains the last physics pose unless a script intentionally moved the
				// entity. Preserve motion state only for bodies that can move.
				if (bodyDef.type != b2_staticBody)
				{
					bodyDef.linearVelocity = stateIt->second.LinearVelocity;
					bodyDef.angularVelocity = bodyDef.fixedRotation
						? 0.0f
						: stateIt->second.AngularVelocity;
				}
				bodyDef.awake = stateIt->second.Awake;
			}
			else if (auto stateIt = m_SuspendedRuntimeBodyStates.find(uuid);
				stateIt != m_SuspendedRuntimeBodyStates.end())
			{
				if (bodyDef.type != b2_staticBody)
				{
					bodyDef.linearVelocity.Set(stateIt->second.LinearVelocityX,
						stateIt->second.LinearVelocityY);
					bodyDef.angularVelocity = bodyDef.fixedRotation
						? 0.0f : stateIt->second.AngularVelocity;
				}
				bodyDef.awake = stateIt->second.Awake;
			}
			bodyDef.userData.pointer = static_cast<uint64_t>(uuid);

			b2Body* body = m_PhysicsWorld->CreateBody(&bodyDef);
			++m_RuntimePhysicsSyncStatistics.BodiesCreated;
			m_RuntimeBodies.emplace(uuid, body);
			m_RuntimePhysicsPoses.emplace(uuid, RuntimePhysicsPose{
				{ bodyDef.position.x, bodyDef.position.y },
				{ bodyDef.position.x, bodyDef.position.y },
				bodyDef.angle, bodyDef.angle });
			if (entity.HasComponent<Rigidbody2D>() && entity.GetComponent<Rigidbody2D>().Enabled)
				entity.GetComponent<Rigidbody2D>().RuntimeBody = body;
			m_SuspendedRuntimeBodyStates.erase(uuid);
		}

		for (UUID uuid : m_EntityOrder)
		{
			b2Body* body = FindRuntimeBody(uuid);
			Entity entity = FindEntityByUUID(uuid);
			if (!body || !entity || !entity.HasComponent<Transform>())
				continue;
			const auto& transform = entity.ReadComponent<Transform>();

			if (entity.HasComponent<BoxCollider2D>())
			{
				auto& collider = entity.GetComponent<BoxCollider2D>();
				const float halfWidth = std::abs(collider.Size.x * transform._Scale.x);
				const float halfHeight = std::abs(collider.Size.y * transform._Scale.y);
				const float centerX = collider.Offset.x * transform._Scale.x;
				const float centerY = collider.Offset.y * transform._Scale.y;
				const bool valid = collider.Enabled
					&& std::isfinite(collider.Offset.x) && std::isfinite(collider.Offset.y)
					&& std::isfinite(collider.Size.x) && std::isfinite(collider.Size.y)
					&& collider.Size.x > 0.0f && collider.Size.y > 0.0f
					&& std::isfinite(transform._Scale.x) && std::isfinite(transform._Scale.y)
					&& IsValidPhysicsMaterial(collider.Density, collider.Friction, collider.Restitution)
					&& std::isfinite(collider.RestitutionThreshold)
					&& collider.RestitutionThreshold >= 0.0f
					&& collider.CollisionLayer != 0
					&& std::isfinite(halfWidth) && std::isfinite(halfHeight)
					&& std::isfinite(centerX) && std::isfinite(centerY)
					&& halfWidth > b2_epsilon && halfHeight > b2_epsilon;
				if (valid)
				{
					b2PolygonShape shape;
					shape.SetAsBox(halfWidth, halfHeight, { centerX, centerY }, 0.0f);
					b2FixtureDef fixtureDef;
					fixtureDef.shape = &shape;
					fixtureDef.density = collider.Density;
					fixtureDef.friction = collider.Friction;
					fixtureDef.restitution = collider.Restitution;
					fixtureDef.restitutionThreshold = collider.RestitutionThreshold;
					fixtureDef.isSensor = collider.IsTrigger;
					fixtureDef.filter.categoryBits = collider.CollisionLayer;
					fixtureDef.filter.maskBits = collider.CollisionMask;
					collider.RuntimeFixture = body->CreateFixture(&fixtureDef);
					++m_RuntimePhysicsSyncStatistics.BoxFixturesCreated;
					m_RuntimeBoxFixtures.insert_or_assign(uuid,
						static_cast<b2Fixture*>(collider.RuntimeFixture));
				}
				else if (collider.Enabled)
					TC_Core_Warn("Skipping invalid BoxCollider2D on entity '{0}'", entity.GetName());
			}

			if (entity.HasComponent<CircleCollider2D>())
			{
				auto& collider = entity.GetComponent<CircleCollider2D>();
				const float radiusScale = std::max(std::abs(transform._Scale.x),
					std::abs(transform._Scale.y));
				const float radius = collider.Radius * radiusScale;
				const float centerX = collider.Offset.x * transform._Scale.x;
				const float centerY = collider.Offset.y * transform._Scale.y;
				const bool valid = collider.Enabled
					&& std::isfinite(collider.Offset.x) && std::isfinite(collider.Offset.y)
					&& std::isfinite(collider.Radius) && collider.Radius > 0.0f
					&& std::isfinite(radiusScale)
					&& IsValidPhysicsMaterial(collider.Density, collider.Friction, collider.Restitution)
					&& collider.CollisionLayer != 0
					&& std::isfinite(radius) && std::isfinite(centerX) && std::isfinite(centerY)
					&& radius > b2_epsilon;
				if (valid)
				{
					b2CircleShape shape;
					shape.m_p.Set(centerX, centerY);
					shape.m_radius = radius;
					b2FixtureDef fixtureDef;
					fixtureDef.shape = &shape;
					fixtureDef.density = collider.Density;
					fixtureDef.friction = collider.Friction;
					fixtureDef.restitution = collider.Restitution;
					fixtureDef.isSensor = collider.IsTrigger;
					fixtureDef.filter.categoryBits = collider.CollisionLayer;
					fixtureDef.filter.maskBits = collider.CollisionMask;
					collider.RuntimeFixture = body->CreateFixture(&fixtureDef);
					++m_RuntimePhysicsSyncStatistics.CircleFixturesCreated;
					m_RuntimeCircleFixtures.insert_or_assign(uuid,
						static_cast<b2Fixture*>(collider.RuntimeFixture));
				}
				else if (collider.Enabled)
					TC_Core_Warn("Skipping invalid CircleCollider2D on entity '{0}'", entity.GetName());
			}

			if (entity.HasComponent<Tilemap2D>() && entity.HasComponent<TilemapCollider2D>())
			{
				auto& collider = entity.GetComponent<TilemapCollider2D>();
				const auto& tilemap = entity.GetComponent<Tilemap2D>();
				const uint8_t entityLayer = entity.HasComponent<EntityMetadata>()
					? entity.GetComponent<EntityMetadata>().Layer : 0;
				const TilemapCollisionPlan plan = PlanTilemapCollision(tilemap,
					collider, FindTilemapGrid2D(uuid), transform, entityLayer);
				if (!plan.WantsCollision)
				{
					// Disabled colliders stay quiet; merging is opt-in.
				}
				else if (!plan.SupportedLayout)
				{
					TC_Core_Warn("Tilemap Collider 2D only merges Rectangle grids; "
						"skipping collision on entity '{0}'", entity.GetName());
				}
				else if (!plan.ValidParameters)
				{
					TC_Core_Warn("Skipping invalid Tilemap Collider 2D on entity '{0}'",
						entity.GetName());
				}
				else if (!plan.Fixtures.empty())
				{
					if (entity.HasComponent<Rigidbody2D>()
						&& entity.GetComponent<Rigidbody2D>().Enabled
						&& entity.GetComponent<Rigidbody2D>().Type
							!= Rigidbody2D::BodyType::Static)
						TC_Core_Warn("Tilemap Collider 2D expects a static body; "
							"merged fixtures on entity '{0}' follow its Rigidbody 2D",
							entity.GetName());
					std::vector<b2Fixture*> fixtures;
					fixtures.reserve(plan.Fixtures.size());
					for (const TilemapFixtureGeometry& geometry : plan.Fixtures)
					{
						b2PolygonShape shape;
						shape.SetAsBox(geometry.HalfExtent.x, geometry.HalfExtent.y,
							{ geometry.Center.x, geometry.Center.y }, 0.0f);
						b2FixtureDef fixtureDef;
						fixtureDef.shape = &shape;
						fixtureDef.density = 0.0f;
						fixtureDef.friction = collider.Friction;
						fixtureDef.restitution = collider.Restitution;
						fixtureDef.restitutionThreshold = collider.RestitutionThreshold;
						fixtureDef.filter.categoryBits = collider.CollisionLayer;
						fixtureDef.filter.maskBits = collider.CollisionMask;
						b2Fixture* fixture = body->CreateFixture(&fixtureDef);
						if (fixture)
							fixtures.push_back(fixture);
					}
					if (!fixtures.empty())
					{
						m_RuntimePhysicsSyncStatistics.TilemapFixturesCreated
							+= fixtures.size();
						m_RuntimeTilemapFixtures.emplace(uuid, std::move(fixtures));
					}
				}
			}
		}

		for (UUID uuid : m_EntityOrder)
		{
			Entity entity = FindEntityByUUID(uuid);
			if (!entity || !entity.HasComponent<DistanceJoint2D>())
				continue;
			auto& joint = entity.GetComponent<DistanceJoint2D>();
			if (!joint.Enabled || static_cast<uint64_t>(joint.ConnectedEntity) == 0)
				continue;
			Entity connected = FindEntityByUUID(joint.ConnectedEntity);
			b2Body* bodyA = FindRuntimeBody(uuid);
			b2Body* bodyB = FindRuntimeBody(joint.ConnectedEntity);
			const bool hasTransforms = entity.HasComponent<Transform>()
				&& connected && connected.HasComponent<Transform>();
			const glm::vec2 scaleA = hasTransforms
				? glm::vec2(entity.ReadComponent<Transform>()._Scale)
				: glm::vec2(0.0f);
			const glm::vec2 scaleB = hasTransforms
				? glm::vec2(connected.ReadComponent<Transform>()._Scale)
				: glm::vec2(0.0f);
			const glm::vec2 scaledAnchorA = joint.Anchor * scaleA;
			const glm::vec2 scaledAnchorB = joint.ConnectedAnchor * scaleB;
			const bool valid = connected && bodyA && bodyB && uuid != joint.ConnectedEntity
				&& std::isfinite(joint.Anchor.x) && std::isfinite(joint.Anchor.y)
				&& std::isfinite(joint.ConnectedAnchor.x) && std::isfinite(joint.ConnectedAnchor.y)
				&& IsFinite(scaleA) && IsFinite(scaleB)
				&& IsFinite(scaledAnchorA) && IsFinite(scaledAnchorB)
				&& std::isfinite(joint.Distance) && joint.Distance > 0.0f
				&& std::isfinite(joint.Frequency) && joint.Frequency >= 0.0f
				&& std::isfinite(joint.Damping) && joint.Damping >= 0.0f && joint.Damping <= 1.0f
				&& hasTransforms;
			if (!valid)
			{
				TC_Core_Warn("Skipping invalid DistanceJoint2D on entity '{0}'", entity.GetName());
				continue;
			}

			b2DistanceJointDef jointDef;
			jointDef.bodyA = bodyA;
			jointDef.bodyB = bodyB;
			jointDef.localAnchorA.Set(scaledAnchorA.x, scaledAnchorA.y);
			jointDef.localAnchorB.Set(scaledAnchorB.x, scaledAnchorB.y);
			const float box2DDistance = std::max(joint.Distance, b2_linearSlop);
			jointDef.length = box2DDistance;
			jointDef.collideConnected = joint.CollideConnected;
			jointDef.userData.pointer = static_cast<uint64_t>(uuid);
			if (joint.Frequency > 0.0f)
				b2LinearStiffness(jointDef.stiffness, jointDef.damping, joint.Frequency,
					joint.Damping, bodyA, bodyB);
			else
			{
				// Zero frequency means a rigid distance constraint. A positive
				// frequency uses Damping as Box2D's damping ratio for a soft spring.
				jointDef.minLength = box2DDistance;
				jointDef.maxLength = box2DDistance;
			}
			joint.RuntimeJoint = m_PhysicsWorld->CreateJoint(&jointDef);
			++m_RuntimePhysicsSyncStatistics.DistanceJointsCreated;
			m_RuntimeDistanceJoints.insert_or_assign(uuid,
				static_cast<b2Joint*>(joint.RuntimeJoint));
		}

		for (UUID uuid : m_EntityOrder)
		{
			Entity entity = FindEntityByUUID(uuid);
			if (!entity || !entity.HasComponent<RevoluteJoint2D>())
				continue;
			auto& joint = entity.GetComponent<RevoluteJoint2D>();
			if (!joint.Enabled || static_cast<uint64_t>(joint.ConnectedEntity) == 0)
				continue;
			Entity connected = FindEntityByUUID(joint.ConnectedEntity);
			b2Body* bodyA = FindRuntimeBody(uuid);
			b2Body* bodyB = FindRuntimeBody(joint.ConnectedEntity);
			const bool hasTransforms = entity.HasComponent<Transform>()
				&& connected && connected.HasComponent<Transform>();
			const glm::vec2 scaleA = hasTransforms
				? glm::vec2(entity.ReadComponent<Transform>()._Scale)
				: glm::vec2(0.0f);
			const glm::vec2 scaleB = hasTransforms
				? glm::vec2(connected.ReadComponent<Transform>()._Scale)
				: glm::vec2(0.0f);
			const glm::vec2 scaledAnchorA = joint.Anchor * scaleA;
			const glm::vec2 scaledAnchorB = joint.ConnectedAnchor * scaleB;
			const bool valid = connected && bodyA && bodyB && uuid != joint.ConnectedEntity
				&& std::isfinite(joint.Anchor.x) && std::isfinite(joint.Anchor.y)
				&& std::isfinite(joint.ConnectedAnchor.x) && std::isfinite(joint.ConnectedAnchor.y)
				&& IsFinite(scaleA) && IsFinite(scaleB)
				&& IsFinite(scaledAnchorA) && IsFinite(scaledAnchorB)
				&& std::isfinite(joint.LowerAngle) && std::isfinite(joint.UpperAngle)
				&& std::isfinite(joint.MotorSpeed) && std::isfinite(joint.MaxMotorTorque)
				&& (!joint.EnableLimit || joint.LowerAngle <= joint.UpperAngle)
				&& (!joint.EnableMotor || joint.MaxMotorTorque >= 0.0f)
				&& hasTransforms;
			if (!valid)
			{
				TC_Core_Warn("Skipping invalid RevoluteJoint2D on entity '{0}'", entity.GetName());
				continue;
			}

			b2RevoluteJointDef jointDef;
			jointDef.bodyA = bodyA;
			jointDef.bodyB = bodyB;
			jointDef.localAnchorA.Set(scaledAnchorA.x, scaledAnchorA.y);
			jointDef.localAnchorB.Set(scaledAnchorB.x, scaledAnchorB.y);
			// Limits are relative to the endpoints' authored rotation, matching
			// b2RevoluteJointDef::Initialize semantics.
			jointDef.referenceAngle =
				connected.ReadComponent<Transform>()._Rotation.z
				- entity.ReadComponent<Transform>()._Rotation.z;
			jointDef.enableLimit = joint.EnableLimit;
			jointDef.lowerAngle = joint.LowerAngle;
			jointDef.upperAngle = joint.UpperAngle;
			jointDef.enableMotor = joint.EnableMotor;
			jointDef.motorSpeed = joint.MotorSpeed;
			jointDef.maxMotorTorque = joint.MaxMotorTorque;
			jointDef.collideConnected = joint.CollideConnected;
			jointDef.userData.pointer = static_cast<uint64_t>(uuid);
			joint.RuntimeJoint = m_PhysicsWorld->CreateJoint(&jointDef);
			++m_RuntimePhysicsSyncStatistics.RevoluteJointsCreated;
			m_RuntimeRevoluteJoints.insert_or_assign(uuid,
				static_cast<b2Joint*>(joint.RuntimeJoint));
		}

		for (UUID uuid : m_EntityOrder)
		{
			Entity entity = FindEntityByUUID(uuid);
			if (!entity || !entity.HasComponent<WeldJoint2D>())
				continue;
			auto& joint = entity.GetComponent<WeldJoint2D>();
			if (!joint.Enabled || static_cast<uint64_t>(joint.ConnectedEntity) == 0)
				continue;
			Entity connected = FindEntityByUUID(joint.ConnectedEntity);
			b2Body* bodyA = FindRuntimeBody(uuid);
			b2Body* bodyB = FindRuntimeBody(joint.ConnectedEntity);
			const bool hasTransforms = entity.HasComponent<Transform>()
				&& connected && connected.HasComponent<Transform>();
			const glm::vec2 scaleA = hasTransforms
				? glm::vec2(entity.ReadComponent<Transform>()._Scale)
				: glm::vec2(0.0f);
			const glm::vec2 scaleB = hasTransforms
				? glm::vec2(connected.ReadComponent<Transform>()._Scale)
				: glm::vec2(0.0f);
			const glm::vec2 scaledAnchorA = joint.Anchor * scaleA;
			const glm::vec2 scaledAnchorB = joint.ConnectedAnchor * scaleB;
			const bool valid = connected && bodyA && bodyB && uuid != joint.ConnectedEntity
				&& std::isfinite(joint.Anchor.x) && std::isfinite(joint.Anchor.y)
				&& std::isfinite(joint.ConnectedAnchor.x) && std::isfinite(joint.ConnectedAnchor.y)
				&& IsFinite(scaleA) && IsFinite(scaleB)
				&& IsFinite(scaledAnchorA) && IsFinite(scaledAnchorB)
				&& std::isfinite(joint.Frequency) && joint.Frequency >= 0.0f
				&& std::isfinite(joint.Damping)
				&& joint.Damping >= 0.0f && joint.Damping <= 1.0f
				&& hasTransforms;
			if (!valid)
			{
				TC_Core_Warn("Skipping invalid WeldJoint2D on entity '{0}'", entity.GetName());
				continue;
			}

			b2WeldJointDef jointDef;
			jointDef.bodyA = bodyA;
			jointDef.bodyB = bodyB;
			jointDef.localAnchorA.Set(scaledAnchorA.x, scaledAnchorA.y);
			jointDef.localAnchorB.Set(scaledAnchorB.x, scaledAnchorB.y);
			jointDef.referenceAngle =
				connected.ReadComponent<Transform>()._Rotation.z
				- entity.ReadComponent<Transform>()._Rotation.z;
			jointDef.collideConnected = joint.CollideConnected;
			jointDef.userData.pointer = static_cast<uint64_t>(uuid);
			if (joint.Frequency > 0.0f)
				b2AngularStiffness(jointDef.stiffness, jointDef.damping, joint.Frequency,
					joint.Damping, bodyA, bodyB);
			else
			{
				// Zero frequency means a rigid weld. A positive frequency uses
				// Damping as Box2D's damping ratio for a soft joint.
				jointDef.stiffness = 0.0f;
				jointDef.damping = 0.0f;
			}
			joint.RuntimeJoint = m_PhysicsWorld->CreateJoint(&jointDef);
			++m_RuntimePhysicsSyncStatistics.WeldJointsCreated;
			m_RuntimeWeldJoints.insert_or_assign(uuid,
				static_cast<b2Joint*>(joint.RuntimeJoint));
		}

		++m_RuntimePhysicsSyncStatistics.DefinitionScans;
		m_RuntimePhysicsDefinitions = BuildRuntimePhysicsDefinitions();
		m_HasRuntimePhysicsDefinition = true;
		m_RuntimePhysicsDefinitionScanRequired = false;
		m_RuntimeInterpolationAlpha = 1.0f;
		return true;
	}

	bool Scene::SynchronizeRuntimePhysicsDefinitions(bool observeDirectComponentWrites)
	{
		if (observeDirectComponentWrites)
			InvalidateRuntimePhysicsDefinitionScan();
		if (!m_RuntimeRunning || !m_ContactListener || !m_PhysicsWorld)
			return false;
		if (m_HasRuntimePhysicsDefinition
			&& !m_RuntimePhysicsDefinitionScanRequired)
		{
			++m_RuntimePhysicsSyncStatistics.CoalescedRequests;
			return true;
		}
		if (m_PhysicsWorld->IsLocked())
			return false;

		++m_RuntimePhysicsSyncStatistics.DefinitionScans;
		RuntimePhysicsDefinitions desired = BuildRuntimePhysicsDefinitions();
		// Collision-matrix changes affect every existing broad-phase pair. Retain
		// the full rebuild as a narrow recovery path for this global definition.
		if (desired.SettingsHash != m_RuntimePhysicsDefinitions.SettingsHash)
			return RebuildRuntimePhysicsWorld(true);

		auto hasNullPointer = [](const auto& pointers)
		{
			return std::any_of(pointers.begin(), pointers.end(),
				[](const auto& entry) { return entry.second == nullptr; });
		};
		const auto hasNullFixtureVector = [](const auto& vectors)
		{
			return std::any_of(vectors.begin(), vectors.end(),
				[](const auto& entry)
				{
					return entry.second.empty()
						|| std::any_of(entry.second.begin(), entry.second.end(),
							[](const b2Fixture* fixture) { return fixture == nullptr; });
				});
		};
		const bool ownershipIsConsistent =
			m_RuntimeBodies.size() == m_RuntimePhysicsDefinitions.Bodies.size()
			&& m_RuntimeBoxFixtures.size()
				== m_RuntimePhysicsDefinitions.BoxFixtures.size()
			&& m_RuntimeCircleFixtures.size()
				== m_RuntimePhysicsDefinitions.CircleFixtures.size()
			&& m_RuntimeTilemapFixtures.size()
				== m_RuntimePhysicsDefinitions.TilemapFixtures.size()
			&& m_RuntimeDistanceJoints.size()
				== m_RuntimePhysicsDefinitions.DistanceJoints.size()
			&& m_RuntimeRevoluteJoints.size()
				== m_RuntimePhysicsDefinitions.RevoluteJoints.size()
			&& m_RuntimeWeldJoints.size()
				== m_RuntimePhysicsDefinitions.WeldJoints.size()
			&& !hasNullPointer(m_RuntimeBodies)
			&& !hasNullPointer(m_RuntimeBoxFixtures)
			&& !hasNullPointer(m_RuntimeCircleFixtures)
			&& !hasNullFixtureVector(m_RuntimeTilemapFixtures)
			&& !hasNullPointer(m_RuntimeDistanceJoints)
			&& !hasNullPointer(m_RuntimeRevoluteJoints)
			&& !hasNullPointer(m_RuntimeWeldJoints);
		if (!ownershipIsConsistent)
		{
			TC_Core_Warn("Runtime 2D physics ownership became inconsistent; rebuilding the world");
			return RebuildRuntimePhysicsWorld(true);
		}

		const bool hasMutation =
			m_RuntimePhysicsDefinitions.Bodies != desired.Bodies
			|| m_RuntimePhysicsDefinitions.BoxFixtures != desired.BoxFixtures
			|| m_RuntimePhysicsDefinitions.CircleFixtures != desired.CircleFixtures
			|| m_RuntimePhysicsDefinitions.TilemapFixtures != desired.TilemapFixtures
			|| m_RuntimePhysicsDefinitions.DistanceJoints != desired.DistanceJoints
			|| m_RuntimePhysicsDefinitions.RevoluteJoints != desired.RevoluteJoints
			|| m_RuntimePhysicsDefinitions.WeldJoints != desired.WeldJoints;
		if (!hasMutation)
		{
			m_RuntimePhysicsDefinitions = std::move(desired);
			m_HasRuntimePhysicsDefinition = true;
			m_RuntimePhysicsDefinitionScanRequired = false;
			return true;
		}

		// Destroying/recreating a fixture can make Box2D emit End/Begin callbacks
		// outside Step. Carry active entity pairs into the next fixed step so the
		// listener produces one semantic transition from the final topology.
		m_ContactListener->PrepareForWorldRebuild();

		auto signatureChanged = [](const auto& previous, const auto& next, UUID uuid)
		{
			auto previousIt = previous.find(uuid);
			auto nextIt = next.find(uuid);
			return previousIt == previous.end() || nextIt == next.end()
				|| previousIt->second != nextIt->second;
		};

		// Joints must be removed first because DestroyBody invalidates every joint
		// attached to it. Keeping explicit ownership here prevents stale component
		// pointers when an endpoint disappears.
		for (auto iterator = m_RuntimeDistanceJoints.begin();
			iterator != m_RuntimeDistanceJoints.end();)
		{
			const UUID uuid = iterator->first;
			if (!signatureChanged(m_RuntimePhysicsDefinitions.DistanceJoints,
				desired.DistanceJoints, uuid))
			{
				++iterator;
				continue;
			}
			b2Joint* joint = iterator->second;
			Entity entity = FindEntityByUUID(uuid);
			if (entity && entity.HasComponent<DistanceJoint2D>())
				entity.GetComponent<DistanceJoint2D>().RuntimeJoint = nullptr;
			m_PhysicsWorld->DestroyJoint(joint);
			++m_RuntimePhysicsSyncStatistics.DistanceJointsDestroyed;
			iterator = m_RuntimeDistanceJoints.erase(iterator);
		}
		// The same removal rule covers revolute and weld joints.
		auto destroyChangedJoints = [&](auto componentTag, auto& runtimeJoints,
			const std::unordered_map<UUID, uint64_t>& previousDefinitions,
			const std::unordered_map<UUID, uint64_t>& desiredDefinitions,
			uint64_t& destroyedCount)
		{
			using JointType = decltype(componentTag);
			(void)sizeof(componentTag);
			for (auto iterator = runtimeJoints.begin(); iterator != runtimeJoints.end();)
			{
				const UUID uuid = iterator->first;
				if (!signatureChanged(previousDefinitions, desiredDefinitions, uuid))
				{
					++iterator;
					continue;
				}
				b2Joint* joint = iterator->second;
				Entity entity = FindEntityByUUID(uuid);
				if (entity && entity.HasComponent<JointType>())
					entity.GetComponent<JointType>().RuntimeJoint = nullptr;
				m_PhysicsWorld->DestroyJoint(joint);
				++destroyedCount;
				iterator = runtimeJoints.erase(iterator);
			}
		};
		destroyChangedJoints(RevoluteJoint2D{}, m_RuntimeRevoluteJoints,
			m_RuntimePhysicsDefinitions.RevoluteJoints, desired.RevoluteJoints,
			m_RuntimePhysicsSyncStatistics.RevoluteJointsDestroyed);
		destroyChangedJoints(WeldJoint2D{}, m_RuntimeWeldJoints,
			m_RuntimePhysicsDefinitions.WeldJoints, desired.WeldJoints,
			m_RuntimePhysicsSyncStatistics.WeldJointsDestroyed);

		auto destroyChangedFixtures = [&](auto& runtimeFixtures,
			const auto& previousDefinitions, const auto& desiredDefinitions,
			auto clearComponentPointer, uint64_t& destroyedCount)
		{
			for (auto iterator = runtimeFixtures.begin(); iterator != runtimeFixtures.end();)
			{
				const UUID uuid = iterator->first;
				if (!signatureChanged(previousDefinitions, desiredDefinitions, uuid))
				{
					++iterator;
					continue;
				}
				b2Fixture* fixture = iterator->second;
				Entity entity = FindEntityByUUID(uuid);
				if (entity)
					clearComponentPointer(entity);
				b2Body* body = fixture->GetBody();
				if (body)
					body->DestroyFixture(fixture);
				++destroyedCount;
				iterator = runtimeFixtures.erase(iterator);
			}
		};
		destroyChangedFixtures(m_RuntimeBoxFixtures,
			m_RuntimePhysicsDefinitions.BoxFixtures, desired.BoxFixtures,
			[](Entity entity)
			{
				if (entity.HasComponent<BoxCollider2D>())
					entity.GetComponent<BoxCollider2D>().RuntimeFixture = nullptr;
			}, m_RuntimePhysicsSyncStatistics.BoxFixturesDestroyed);
		destroyChangedFixtures(m_RuntimeCircleFixtures,
			m_RuntimePhysicsDefinitions.CircleFixtures, desired.CircleFixtures,
			[](Entity entity)
			{
				if (entity.HasComponent<CircleCollider2D>())
					entity.GetComponent<CircleCollider2D>().RuntimeFixture = nullptr;
			}, m_RuntimePhysicsSyncStatistics.CircleFixturesDestroyed);
		// Tilemap colliders own a whole fixture vector per entity; a signature
		// change rebuilds the merged set on the entity's body in one step.
		for (auto iterator = m_RuntimeTilemapFixtures.begin();
			iterator != m_RuntimeTilemapFixtures.end();)
		{
			const UUID uuid = iterator->first;
			if (!signatureChanged(m_RuntimePhysicsDefinitions.TilemapFixtures,
				desired.TilemapFixtures, uuid))
			{
				++iterator;
				continue;
			}
			if (b2Body* body = !iterator->second.empty()
				? iterator->second.front()->GetBody() : nullptr)
				for (b2Fixture* fixture : iterator->second)
					body->DestroyFixture(fixture);
			m_RuntimePhysicsSyncStatistics.TilemapFixturesDestroyed
				+= iterator->second.size();
			iterator = m_RuntimeTilemapFixtures.erase(iterator);
		}

		for (auto iterator = m_RuntimeBodies.begin(); iterator != m_RuntimeBodies.end();)
		{
			const UUID uuid = iterator->first;
			if (desired.Bodies.find(uuid) != desired.Bodies.end())
			{
				++iterator;
				continue;
			}
			b2Body* body = iterator->second;
			Entity entity = FindEntityByUUID(uuid);
			if (entity && !IsActiveInHierarchy(entity)
				&& entity.HasComponent<Rigidbody2D>())
			{
				const auto& rigidbody = entity.GetComponent<Rigidbody2D>();
				if (rigidbody.Enabled
					&& rigidbody.Type != Rigidbody2D::BodyType::Static)
				{
					const b2Vec2 velocity = body->GetLinearVelocity();
					m_SuspendedRuntimeBodyStates.insert_or_assign(uuid,
						SuspendedRuntimeBodyState{ velocity.x, velocity.y,
							body->GetAngularVelocity(), body->IsAwake() });
				}
			}
			else
				m_SuspendedRuntimeBodyStates.erase(uuid);
			if (entity && entity.HasComponent<Rigidbody2D>())
				entity.GetComponent<Rigidbody2D>().RuntimeBody = nullptr;
			m_PhysicsWorld->DestroyBody(body);
			++m_RuntimePhysicsSyncStatistics.BodiesDestroyed;
			m_RuntimePhysicsPoses.erase(uuid);
			iterator = m_RuntimeBodies.erase(iterator);
		}

		for (auto iterator = m_SuspendedRuntimeBodyStates.begin();
			iterator != m_SuspendedRuntimeBodyStates.end();)
		{
			Entity entity = FindEntityByUUID(iterator->first);
			const bool remainsSuspendable = entity
				&& entity.HasComponent<Rigidbody2D>()
				&& entity.GetComponent<Rigidbody2D>().Enabled
				&& entity.GetComponent<Rigidbody2D>().Type
					!= Rigidbody2D::BodyType::Static;
			if (!remainsSuspendable)
				iterator = m_SuspendedRuntimeBodyStates.erase(iterator);
			else
				++iterator;
		}

		// Body type, fixed rotation, and authored teleports are all safe in-place
		// Box2D mutations. This preserves contacts, sleep state, velocities, and the
		// address exposed through Rigidbody2D.RuntimeBody.
		for (UUID uuid : m_EntityOrder)
		{
			auto desiredIt = desired.Bodies.find(uuid);
			if (desiredIt == desired.Bodies.end())
				continue;
			Entity entity = FindEntityByUUID(uuid);
			if (!entity || !entity.HasComponent<Transform>())
				return RebuildRuntimePhysicsWorld(true);
			const auto& transform = entity.ReadComponent<Transform>();
			const bool explicitRigidbody = entity.HasComponent<Rigidbody2D>()
				&& entity.GetComponent<Rigidbody2D>().Enabled;
			const b2BodyType desiredType = explicitRigidbody
				? Rigidbody2DTypeToBox2DBody(entity.GetComponent<Rigidbody2D>().Type)
				: b2_staticBody;
			const bool fixedRotation = explicitRigidbody
				&& entity.GetComponent<Rigidbody2D>().FixedRotation;

			b2Body* body = FindRuntimeBody(uuid);
			bool resetPoseHistory = false;
			if (!body)
			{
				b2BodyDef bodyDef;
				bodyDef.type = desiredType;
				bodyDef.gravityScale = explicitRigidbody ? entity.GetComponent<Rigidbody2D>().GravityScale : 1.f;
				bodyDef.fixedRotation = fixedRotation;
				bodyDef.position.Set(transform._Translation.x, transform._Translation.y);
				bodyDef.angle = transform._Rotation.z;
				if (auto suspendedIt = m_SuspendedRuntimeBodyStates.find(uuid);
					suspendedIt != m_SuspendedRuntimeBodyStates.end())
				{
					if (bodyDef.type != b2_staticBody)
					{
						bodyDef.linearVelocity.Set(
							suspendedIt->second.LinearVelocityX,
							suspendedIt->second.LinearVelocityY);
						bodyDef.angularVelocity = fixedRotation ? 0.0f
							: suspendedIt->second.AngularVelocity;
					}
					bodyDef.awake = suspendedIt->second.Awake;
				}
				bodyDef.userData.pointer =
					static_cast<uint64_t>(uuid);
				body = m_PhysicsWorld->CreateBody(&bodyDef);
				++m_RuntimePhysicsSyncStatistics.BodiesCreated;
				m_RuntimeBodies.emplace(uuid, body);
				m_SuspendedRuntimeBodyStates.erase(uuid);
				resetPoseHistory = true;
			}
			else if (signatureChanged(m_RuntimePhysicsDefinitions.Bodies,
				desired.Bodies, uuid))
			{
				const b2Vec2 linearVelocity = body->GetLinearVelocity();
				const float angularVelocity = body->GetAngularVelocity();
				const bool awake = body->IsAwake();
				body->SetType(desiredType);
				body->SetGravityScale(explicitRigidbody ? entity.GetComponent<Rigidbody2D>().GravityScale : 1.f);
				body->SetFixedRotation(fixedRotation);
				body->SetTransform(
					{ transform._Translation.x, transform._Translation.y },
					transform._Rotation.z);
				if (desiredType != b2_staticBody)
				{
					body->SetLinearVelocity(linearVelocity);
					body->SetAngularVelocity(fixedRotation ? 0.0f : angularVelocity);
				}
				body->SetAwake(awake);
				++m_RuntimePhysicsSyncStatistics.BodiesUpdatedInPlace;
				resetPoseHistory = true;
			}

			if (explicitRigidbody)
				entity.GetComponent<Rigidbody2D>().RuntimeBody = body;
			if (resetPoseHistory
				|| m_RuntimePhysicsPoses.find(uuid) == m_RuntimePhysicsPoses.end())
			{
				const b2Vec2 position = body->GetPosition();
				m_RuntimePhysicsPoses.insert_or_assign(uuid, RuntimePhysicsPose{
					{ position.x, position.y }, { position.x, position.y },
					body->GetAngle(), body->GetAngle() });
			}
		}

		for (UUID uuid : m_EntityOrder)
		{
			b2Body* body = FindRuntimeBody(uuid);
			Entity entity = FindEntityByUUID(uuid);
			if (!body || !entity || !entity.HasComponent<Transform>())
				continue;
			const auto& transform = entity.ReadComponent<Transform>();

			if (desired.BoxFixtures.find(uuid) != desired.BoxFixtures.end())
			{
				auto runtimeIt = m_RuntimeBoxFixtures.find(uuid);
				if (runtimeIt == m_RuntimeBoxFixtures.end())
				{
					auto& collider = entity.GetComponent<BoxCollider2D>();
					b2PolygonShape shape;
					shape.SetAsBox(std::abs(collider.Size.x * transform._Scale.x),
						std::abs(collider.Size.y * transform._Scale.y),
						{ collider.Offset.x * transform._Scale.x,
							collider.Offset.y * transform._Scale.y }, 0.0f);
					b2FixtureDef fixtureDef;
					fixtureDef.shape = &shape;
					fixtureDef.density = collider.Density;
					fixtureDef.friction = collider.Friction;
					fixtureDef.restitution = collider.Restitution;
					fixtureDef.restitutionThreshold = collider.RestitutionThreshold;
					fixtureDef.isSensor = collider.IsTrigger;
					fixtureDef.filter.categoryBits = collider.CollisionLayer;
					fixtureDef.filter.maskBits = collider.CollisionMask;
					b2Fixture* fixture = body->CreateFixture(&fixtureDef);
					++m_RuntimePhysicsSyncStatistics.BoxFixturesCreated;
					collider.RuntimeFixture = fixture;
					m_RuntimeBoxFixtures.emplace(uuid, fixture);
				}
				else
					entity.GetComponent<BoxCollider2D>().RuntimeFixture = runtimeIt->second;
			}
			else if (entity.HasComponent<BoxCollider2D>())
			{
				entity.GetComponent<BoxCollider2D>().RuntimeFixture = nullptr;
				if (entity.GetComponent<BoxCollider2D>().Enabled)
					TC_Core_Warn("Skipping invalid BoxCollider2D on entity '{0}'",
						entity.GetName());
			}

			if (desired.CircleFixtures.find(uuid) != desired.CircleFixtures.end())
			{
				auto runtimeIt = m_RuntimeCircleFixtures.find(uuid);
				if (runtimeIt == m_RuntimeCircleFixtures.end())
				{
					auto& collider = entity.GetComponent<CircleCollider2D>();
					b2CircleShape shape;
					shape.m_p.Set(collider.Offset.x * transform._Scale.x,
						collider.Offset.y * transform._Scale.y);
					shape.m_radius = collider.Radius
						* std::max(std::abs(transform._Scale.x),
							std::abs(transform._Scale.y));
					b2FixtureDef fixtureDef;
					fixtureDef.shape = &shape;
					fixtureDef.density = collider.Density;
					fixtureDef.friction = collider.Friction;
					fixtureDef.restitution = collider.Restitution;
					fixtureDef.isSensor = collider.IsTrigger;
					fixtureDef.filter.categoryBits = collider.CollisionLayer;
					fixtureDef.filter.maskBits = collider.CollisionMask;
					b2Fixture* fixture = body->CreateFixture(&fixtureDef);
					++m_RuntimePhysicsSyncStatistics.CircleFixturesCreated;
					collider.RuntimeFixture = fixture;
					m_RuntimeCircleFixtures.emplace(uuid, fixture);
				}
				else
					entity.GetComponent<CircleCollider2D>().RuntimeFixture = runtimeIt->second;
			}
			else if (entity.HasComponent<CircleCollider2D>())
			{
				entity.GetComponent<CircleCollider2D>().RuntimeFixture = nullptr;
				if (entity.GetComponent<CircleCollider2D>().Enabled)
					TC_Core_Warn("Skipping invalid CircleCollider2D on entity '{0}'",
						entity.GetName());
			}

			if (desired.TilemapFixtures.find(uuid) != desired.TilemapFixtures.end()
				&& entity.HasComponent<Tilemap2D>() && entity.HasComponent<TilemapCollider2D>()
				&& m_RuntimeTilemapFixtures.find(uuid)
					== m_RuntimeTilemapFixtures.end())
			{
				auto& collider = entity.GetComponent<TilemapCollider2D>();
				const auto& tilemap = entity.GetComponent<Tilemap2D>();
				const uint8_t entityLayer = entity.HasComponent<EntityMetadata>()
					? entity.GetComponent<EntityMetadata>().Layer : 0;
				const TilemapCollisionPlan plan = PlanTilemapCollision(tilemap,
					collider, FindTilemapGrid2D(uuid), transform, entityLayer);
				if (!plan.Fixtures.empty())
				{
					std::vector<b2Fixture*> fixtures;
					fixtures.reserve(plan.Fixtures.size());
					for (const TilemapFixtureGeometry& geometry : plan.Fixtures)
					{
						b2PolygonShape shape;
						shape.SetAsBox(geometry.HalfExtent.x, geometry.HalfExtent.y,
							{ geometry.Center.x, geometry.Center.y }, 0.0f);
						b2FixtureDef fixtureDef;
						fixtureDef.shape = &shape;
						fixtureDef.density = 0.0f;
						fixtureDef.friction = collider.Friction;
						fixtureDef.restitution = collider.Restitution;
						fixtureDef.restitutionThreshold
							= collider.RestitutionThreshold;
						fixtureDef.filter.categoryBits = collider.CollisionLayer;
						fixtureDef.filter.maskBits = collider.CollisionMask;
						if (b2Fixture* fixture = body->CreateFixture(&fixtureDef))
							fixtures.push_back(fixture);
					}
					if (!fixtures.empty())
					{
						m_RuntimePhysicsSyncStatistics.TilemapFixturesCreated
							+= fixtures.size();
						m_RuntimeTilemapFixtures.emplace(uuid,
							std::move(fixtures));
					}
				}
			}
		}

		for (UUID uuid : m_EntityOrder)
		{
			if (desired.DistanceJoints.find(uuid) == desired.DistanceJoints.end())
				continue;
			Entity entity = FindEntityByUUID(uuid);
			if (!entity || !entity.HasComponent<DistanceJoint2D>()
				|| !entity.HasComponent<Transform>())
				return RebuildRuntimePhysicsWorld(true);
			auto& joint = entity.GetComponent<DistanceJoint2D>();
			Entity connected = FindEntityByUUID(joint.ConnectedEntity);
			b2Body* bodyA = FindRuntimeBody(uuid);
			b2Body* bodyB = FindRuntimeBody(joint.ConnectedEntity);
			if (!connected || !bodyA || !bodyB || !connected.HasComponent<Transform>())
				return RebuildRuntimePhysicsWorld(true);
			auto runtimeIt = m_RuntimeDistanceJoints.find(uuid);
			if (runtimeIt == m_RuntimeDistanceJoints.end())
			{
				const glm::vec2 scaleA =
					glm::vec2(entity.ReadComponent<Transform>()._Scale);
				const glm::vec2 scaleB =
					glm::vec2(connected.ReadComponent<Transform>()._Scale);
				const glm::vec2 scaledAnchorA = joint.Anchor * scaleA;
				const glm::vec2 scaledAnchorB = joint.ConnectedAnchor * scaleB;
				b2DistanceJointDef jointDef;
				jointDef.bodyA = bodyA;
				jointDef.bodyB = bodyB;
				jointDef.localAnchorA.Set(scaledAnchorA.x, scaledAnchorA.y);
				jointDef.localAnchorB.Set(scaledAnchorB.x, scaledAnchorB.y);
				const float distance = std::max(joint.Distance, b2_linearSlop);
				jointDef.length = distance;
				jointDef.collideConnected = joint.CollideConnected;
				jointDef.userData.pointer =
					static_cast<uint64_t>(uuid);
				if (joint.Frequency > 0.0f)
					b2LinearStiffness(jointDef.stiffness, jointDef.damping,
						joint.Frequency, joint.Damping, bodyA, bodyB);
				else
				{
					jointDef.minLength = distance;
					jointDef.maxLength = distance;
				}
				b2Joint* runtimeJoint = m_PhysicsWorld->CreateJoint(&jointDef);
				++m_RuntimePhysicsSyncStatistics.DistanceJointsCreated;
				joint.RuntimeJoint = runtimeJoint;
				m_RuntimeDistanceJoints.emplace(uuid, runtimeJoint);
			}
			else
				joint.RuntimeJoint = runtimeIt->second;
		}
		auto reconcileJointRuntime = [&](auto componentTag,
			auto& runtimeJoints,
			const std::unordered_map<UUID, uint64_t>& desiredJoints,
			uint64_t& createdCount)
		{
			using JointType = decltype(componentTag);
			(void)sizeof(componentTag);
			for (UUID uuid : m_EntityOrder)
			{
				if (desiredJoints.find(uuid) == desiredJoints.end())
					continue;
				Entity entity = FindEntityByUUID(uuid);
				if (!entity || !entity.HasComponent<JointType>()
					|| !entity.HasComponent<Transform>())
					return false;
				auto& joint = entity.GetComponent<JointType>();
				Entity connected = FindEntityByUUID(joint.ConnectedEntity);
				b2Body* bodyA = FindRuntimeBody(uuid);
				b2Body* bodyB = FindRuntimeBody(joint.ConnectedEntity);
				if (!connected || !bodyA || !bodyB || !connected.HasComponent<Transform>())
					return false;
				auto runtimeIt = runtimeJoints.find(uuid);
				if (runtimeIt == runtimeJoints.end())
				{
					const glm::vec2 scaleA =
						glm::vec2(entity.ReadComponent<Transform>()._Scale);
					const glm::vec2 scaleB =
						glm::vec2(connected.ReadComponent<Transform>()._Scale);
					auto jointDef = MakeBox2DJointDefinition(joint, bodyA, bodyB,
						joint.Anchor * scaleA, joint.ConnectedAnchor * scaleB,
						connected.ReadComponent<Transform>()._Rotation.z
							- entity.ReadComponent<Transform>()._Rotation.z);
					jointDef->userData.pointer = static_cast<uint64_t>(uuid);
					b2Joint* runtimeJoint = m_PhysicsWorld->CreateJoint(jointDef.get());
					++createdCount;
					joint.RuntimeJoint = runtimeJoint;
					runtimeJoints.emplace(uuid, runtimeJoint);
				}
				else
					joint.RuntimeJoint = runtimeIt->second;
			}
			return true;
		};
		if (!reconcileJointRuntime(RevoluteJoint2D{}, m_RuntimeRevoluteJoints,
				desired.RevoluteJoints,
				m_RuntimePhysicsSyncStatistics.RevoluteJointsCreated)
			|| !reconcileJointRuntime(WeldJoint2D{}, m_RuntimeWeldJoints,
				desired.WeldJoints,
				m_RuntimePhysicsSyncStatistics.WeldJointsCreated))
			return RebuildRuntimePhysicsWorld(true);
		for (UUID uuid : m_EntityOrder)
		{
			Entity entity = FindEntityByUUID(uuid);
			if (entity && entity.HasComponent<DistanceJoint2D>()
				&& desired.DistanceJoints.find(uuid) == desired.DistanceJoints.end())
			{
				entity.GetComponent<DistanceJoint2D>().RuntimeJoint = nullptr;
				if (entity.GetComponent<DistanceJoint2D>().Enabled)
					TC_Core_Warn("Skipping invalid DistanceJoint2D on entity '{0}'",
						entity.GetName());
			}
			if (entity && entity.HasComponent<RevoluteJoint2D>()
				&& desired.RevoluteJoints.find(uuid) == desired.RevoluteJoints.end())
			{
				entity.GetComponent<RevoluteJoint2D>().RuntimeJoint = nullptr;
				if (entity.GetComponent<RevoluteJoint2D>().Enabled)
					TC_Core_Warn("Skipping invalid RevoluteJoint2D on entity '{0}'",
						entity.GetName());
			}
			if (entity && entity.HasComponent<WeldJoint2D>()
				&& desired.WeldJoints.find(uuid) == desired.WeldJoints.end())
			{
				entity.GetComponent<WeldJoint2D>().RuntimeJoint = nullptr;
				if (entity.GetComponent<WeldJoint2D>().Enabled)
					TC_Core_Warn("Skipping invalid WeldJoint2D on entity '{0}'",
						entity.GetName());
			}
		}

		m_ContactListener->SeedExistingContacts(m_PhysicsWorld);
		m_RuntimePhysicsDefinitions = std::move(desired);
		m_HasRuntimePhysicsDefinition = true;
		m_RuntimePhysicsDefinitionScanRequired = false;
		return true;
	}

}
