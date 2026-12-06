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

		bool TryDecomposeFiniteTransform(const glm::mat4& value,
			glm::vec3& translation, glm::vec3& rotation, glm::vec3& scale)
		{
			return IsFinite(value)
				&& Math::DecomposeTransform(value, translation, rotation, scale)
				&& IsFinite(translation) && IsFinite(rotation) && IsFinite(scale);
		}

		struct PendingWorldTransform
		{
			Entity Target;
			glm::vec3 Translation{};
			glm::vec3 Rotation{};
			glm::vec3 Scale{};
		};

		bool CollectPendingWorldTransforms(Scene* scene, Entity entity,
			const glm::mat4& parentWorldTransform, const glm::vec3& parentWorldScale,
			bool hasParent, const PendingWorldTransform* localTransformOverride,
			std::vector<PendingWorldTransform>& pendingTransforms,
			std::unordered_set<UUID>& visited,
			const PendingWorldTransform* worldTransformOverride = nullptr)
		{
			if (!scene || !entity || !entity.HasComponent<ID>() || !entity.HasComponent<Transform>())
				return false;

			const UUID entityUUID = entity.GetUUID();
			if (!visited.emplace(entityUUID).second)
				return false;

			const auto& transform = entity.ReadComponent<Transform>();
			const PendingWorldTransform local = localTransformOverride
				? *localTransformOverride : PendingWorldTransform{ entity,
					transform._LocalTranslation, transform._LocalRotation, transform._LocalScale };
			const glm::mat4 localTransform = Math::ComposeTransform(
				local.Translation, local.Rotation, local.Scale);
			const glm::mat4 worldTransform = parentWorldTransform * localTransform;

			PendingWorldTransform pending{ entity };
			if (worldTransformOverride || !hasParent)
			{
				// Validate representability, but do not replace explicitly authored TRS
				// with one of the other equivalent signed-scale decompositions.
				glm::vec3 translation{}, rotation{}, scale{};
				if (!TryDecomposeFiniteTransform(worldTransform, translation, rotation, scale))
					return false;
				pending = worldTransformOverride ? *worldTransformOverride : local;
			}
			else if (!Math::DecomposeTransformWithScaleSigns(worldTransform,
				parentWorldScale * local.Scale,
				pending.Translation, pending.Rotation, pending.Scale))
				return false;

			const glm::mat4 normalizedWorldTransform = Math::ComposeTransform(
				pending.Translation, pending.Rotation, pending.Scale);
			pendingTransforms.push_back(pending);
			for (UUID childUUID : scene->GetChildrenUUIDsRef(entity))
			{
				Entity child = scene->FindEntityByUUID(childUUID);
				if (!child || scene->GetParent(child) != entity
					|| !CollectPendingWorldTransforms(scene, child, normalizedWorldTransform,
						pending.Scale, true, nullptr,
					pendingTransforms, visited))
					return false;
			}

			return true;
		}

		void ApplyPendingWorldTransforms(const std::vector<PendingWorldTransform>& pendingTransforms)
		{
			for (const auto& pending : pendingTransforms)
			{
				Entity target = pending.Target;
				auto& transform = target.GetComponent<Transform>();
				transform._Translation = pending.Translation;
				transform._Rotation = pending.Rotation;
				transform._Scale = pending.Scale;
			}
		}

		bool CollectScenePendingWorldTransforms(Scene* scene, const std::vector<UUID>& entityOrder,
			std::vector<PendingWorldTransform>& pendingTransforms)
		{
			if (!scene)
				return false;

			std::unordered_set<UUID> visited;
			for (UUID rootUUID : scene->GetRootEntityUUIDs())
			{
				Entity root = scene->FindEntityByUUID(rootUUID);
				if (!root || !CollectPendingWorldTransforms(scene, root, glm::mat4(1.0f),
					glm::vec3(1.0f), false, nullptr,
					pendingTransforms, visited))
					return false;
			}

			// Missing entities, cycles, orphaned child entries, and duplicate child
			// references all make a complete root traversal impossible.
			for (UUID entityUUID : entityOrder)
			{
				if (!scene->FindEntityByUUID(entityUUID)
					|| visited.find(entityUUID) == visited.end())
					return false;
			}

			return visited.size() == entityOrder.size();
		}

	}

	bool Scene::SetWorldTransform(Entity entity, const glm::mat4& worldTransform)
	{
		glm::vec3 translation{}, rotation{}, scale{};
		return TryDecomposeFiniteTransform(worldTransform, translation, rotation, scale)
			&& SetWorldTransform(entity, translation, rotation, scale);
	}

	bool Scene::SetWorldTransform(Entity entity, const glm::vec3& translation,
		const glm::vec3& rotation, const glm::vec3& scale)
	{
		if (!entity || entity.m_Scene != this || !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<ID>() || !entity.HasComponent<Transform>()
			|| !IsFinite(translation) || !IsFinite(rotation) || !IsFinite(scale))
			return false;

		const glm::mat4 worldTransform = Math::ComposeTransform(translation, rotation, scale);
		const Entity parent = GetParent(entity);
		const glm::mat4 parentWorld = parent ? parent.ReadComponent<Transform>().GetTransform() : glm::mat4(1.0f);
		const glm::vec3 parentScale = parent ? parent.ReadComponent<Transform>()._Scale : glm::vec3(1.0f);
		const float parentDeterminant = glm::determinant(parentWorld);
		if (!IsFinite(parentWorld) || !std::isfinite(parentDeterminant)
			|| std::abs(parentDeterminant) <= 1.0e-8f)
		{
			TC_Core_Warn("Cannot set world transform under a singular parent");
			return false;
		}

		const PendingWorldTransform requestedWorld{ entity, translation, rotation, scale };
		PendingWorldTransform requestedLocal = requestedWorld;
		if (parent && !Math::DecomposeTransformWithScaleSigns(
			glm::inverse(parentWorld) * worldTransform, scale / parentScale,
			requestedLocal.Translation, requestedLocal.Rotation, requestedLocal.Scale))
			return false;
		std::vector<PendingWorldTransform> pendingTransforms;
		std::unordered_set<UUID> visited;
		if (!CollectPendingWorldTransforms(this, entity, parentWorld, parentScale,
			static_cast<bool>(parent), &requestedLocal, pendingTransforms, visited, &requestedWorld))
			return false;

		auto& transform = m_Registry.get<Transform>(entity.m_EntityHandle);
		transform._LocalTranslation = requestedLocal.Translation;
		transform._LocalRotation = requestedLocal.Rotation;
		transform._LocalScale = requestedLocal.Scale;
		ApplyPendingWorldTransforms(pendingTransforms);
		for (const auto& pending : pendingTransforms)
		{
			QueueRender3DChange(pending.Target.m_EntityHandle, false, false);
			MarkEntityPhysics3DDirty(pending.Target.m_EntityHandle, false);
		}
		return true;
	}

	bool Scene::SetLocalTransform(Entity entity, const glm::mat4& localTransform)
	{
		glm::vec3 translation{}, rotation{}, scale{};
		return TryDecomposeFiniteTransform(localTransform, translation, rotation, scale)
			&& SetLocalTransform(entity, translation, rotation, scale);
	}

	bool Scene::SetLocalTransform(Entity entity, const glm::vec3& translation,
		const glm::vec3& rotation, const glm::vec3& scale)
	{
		if (!entity || entity.m_Scene != this || !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<ID>() || !entity.HasComponent<Transform>()
			|| !IsFinite(translation) || !IsFinite(rotation) || !IsFinite(scale))
			return false;

		const Entity parent = GetParent(entity);
		const glm::mat4 parentWorld = parent ? parent.ReadComponent<Transform>().GetTransform() : glm::mat4(1.0f);
		const glm::vec3 parentScale = parent ? parent.ReadComponent<Transform>()._Scale : glm::vec3(1.0f);
		const PendingWorldTransform requestedLocal{ entity, translation, rotation, scale };
		std::vector<PendingWorldTransform> pendingTransforms;
		std::unordered_set<UUID> visited;
		if (!CollectPendingWorldTransforms(this, entity, parentWorld, parentScale,
			static_cast<bool>(parent), &requestedLocal,
			pendingTransforms, visited))
			return false;

		auto& transform = m_Registry.get<Transform>(entity.m_EntityHandle);
		transform._LocalTranslation = translation;
		transform._LocalRotation = rotation;
		transform._LocalScale = scale;
		ApplyPendingWorldTransforms(pendingTransforms);
		for (const auto& pending : pendingTransforms)
		{
			QueueRender3DChange(pending.Target.m_EntityHandle, false, false);
			MarkEntityPhysics3DDirty(pending.Target.m_EntityHandle, false);
		}
		return true;
	}

	bool Scene::SyncTransformHierarchy()
	{
		std::vector<PendingWorldTransform> pendingTransforms;
		if (!CollectScenePendingWorldTransforms(this, m_EntityOrder, pendingTransforms))
			return false;
		ApplyPendingWorldTransforms(pendingTransforms);
		MarkAllPhysics3DDirty();
		MarkAllRender3DDirty();
		return true;
	}

	bool Scene::ValidateTransformHierarchy()
	{
		std::vector<PendingWorldTransform> pendingTransforms;
		return CollectScenePendingWorldTransforms(this, m_EntityOrder, pendingTransforms);
	}

	bool Scene::SetParent(Entity child, Entity parent)
	{
		if (!child || child.m_Scene != this || !m_Registry.valid(child.m_EntityHandle)
			|| !child.HasComponent<ID>() || !child.HasComponent<Transform>())
			return false;

		const UUID childUUID = child.GetUUID();
		const bool hasNewParent = static_cast<bool>(parent);
		if (hasNewParent && (parent.m_Scene != this || !m_Registry.valid(parent.m_EntityHandle)
			|| !parent.HasComponent<ID>() || !parent.HasComponent<Transform>()))
			return false;

		const UUID newParentUUID = hasNewParent ? parent.GetUUID() : UUID(0);
		auto existingParentIt = m_ParentMap.find(childUUID);
		if ((existingParentIt == m_ParentMap.end() && !hasNewParent)
			|| (existingParentIt != m_ParentMap.end() && hasNewParent && existingParentIt->second == newParentUUID))
			return true;

		if (hasNewParent)
		{
			if (newParentUUID == childUUID)
				return false;

			UUID cursor = newParentUUID;
			std::unordered_set<UUID> visited;
			while (true)
			{
				if (cursor == childUUID || !visited.emplace(cursor).second)
					return false;

				auto parentIt = m_ParentMap.find(cursor);
				if (parentIt == m_ParentMap.end())
					break;

				cursor = parentIt->second;
			}
		}

		const auto& childTransform = child.ReadComponent<Transform>();
		const glm::mat4 childWorld = childTransform.GetTransform();
		glm::vec3 localTranslation = childTransform._Translation;
		glm::vec3 localRotation = childTransform._Rotation;
		glm::vec3 localScale = childTransform._Scale;
		glm::mat4 newParentWorld(1.0f);
		std::vector<PendingWorldTransform> pendingTransforms;
		if (!IsFinite(childWorld) || !IsFinite(localTranslation)
			|| !IsFinite(localRotation) || !IsFinite(localScale))
			return false;

		if (hasNewParent)
		{
			newParentWorld = parent.ReadComponent<Transform>().GetTransform();
			const float determinant = glm::determinant(newParentWorld);
			if (!IsFinite(newParentWorld) || !std::isfinite(determinant) || std::abs(determinant) <= 1.0e-8f)
			{
				TC_Core_Warn("Cannot parent an entity under a singular transform");
				return false;
			}

			const glm::mat4 newLocal = glm::inverse(newParentWorld) * childWorld;
			if (!Math::DecomposeTransformWithScaleSigns(newLocal,
				childTransform._Scale / parent.ReadComponent<Transform>()._Scale,
				localTranslation, localRotation, localScale))
				return false;

			const PendingWorldTransform requestedLocal{ child,
				localTranslation, localRotation, localScale };
			const PendingWorldTransform requestedWorld{ child, childTransform._Translation,
				childTransform._Rotation, childTransform._Scale };
			std::unordered_set<UUID> visited;
			if (!CollectPendingWorldTransforms(this, child, newParentWorld,
				parent.ReadComponent<Transform>()._Scale, true, &requestedLocal,
				pendingTransforms, visited, &requestedWorld))
				return false;
		}

		UUID oldParentUUID{ 0 };
		if (existingParentIt != m_ParentMap.end())
		{
			oldParentUUID = existingParentIt->second;
			auto oldChildrenIt = m_ChildrenMap.find(oldParentUUID);
			if (oldChildrenIt != m_ChildrenMap.end())
			{
				auto& oldChildren = oldChildrenIt->second;
				oldChildren.erase(std::remove(oldChildren.begin(), oldChildren.end(), childUUID), oldChildren.end());
				if (oldChildren.empty())
					m_ChildrenMap.erase(oldChildrenIt);
			}
			m_ParentMap.erase(existingParentIt);
		}

		if (hasNewParent)
		{
			auto& children = m_ChildrenMap[newParentUUID];
			children.erase(std::remove(children.begin(), children.end(), childUUID), children.end());
			children.push_back(childUUID);
			m_ParentMap[childUUID] = newParentUUID;
		}

		auto& mutableTransform = m_Registry.get<Transform>(child.m_EntityHandle);
		mutableTransform._LocalTranslation = localTranslation;
		mutableTransform._LocalRotation = localRotation;
		mutableTransform._LocalScale = localScale;
		if (hasNewParent)
			ApplyPendingWorldTransforms(pendingTransforms);
		if (static_cast<uint64_t>(oldParentUUID) != 0)
		{
			if (Entity oldParent = FindEntityByUUID(oldParentUUID))
				MarkEntityPhysics3DDirty(oldParent.m_EntityHandle, false);
		}
		if (hasNewParent)
			MarkEntityPhysics3DDirty(parent.m_EntityHandle, false);
		MarkEntityPhysics3DDirty(child.m_EntityHandle, true);
		MarkEntityRender3DDirty(child.m_EntityHandle, true);
		return true;
	}

	bool Scene::MoveEntity(Entity entity, Entity target, EntityPlacement placement)
	{
		auto isValidSceneEntity = [this](Entity candidate)
		{
			return candidate && candidate.m_Scene == this
				&& m_Registry.valid(candidate.m_EntityHandle)
				&& candidate.HasComponent<ID>() && candidate.HasComponent<Transform>()
				&& static_cast<uint64_t>(candidate.GetUUID()) != 0
				&& FindEntityByUUID(candidate.GetUUID()) == candidate;
		};

		if (!isValidSceneEntity(entity))
			return false;
		if (placement != EntityPlacement::Root && !isValidSceneEntity(target))
			return false;
		if (placement != EntityPlacement::Root && entity == target)
			return false;
		if (placement != EntityPlacement::Before && placement != EntityPlacement::Child
			&& placement != EntityPlacement::After && placement != EntityPlacement::Root)
			return false;

		if (m_EntityOrder.size() != m_EntityMap.size() || !ValidateTransformHierarchy())
			return false;
		std::unordered_set<UUID> orderedEntities;
		for (UUID uuid : m_EntityOrder)
		{
			Entity orderedEntity = FindEntityByUUID(uuid);
			if (!orderedEntity || !orderedEntity.HasComponent<Transform>()
				|| !orderedEntities.emplace(uuid).second)
				return false;
		}

		auto collectSubtree = [this](UUID root, std::unordered_set<UUID>& subtree)
		{
			std::vector<UUID> pending{ root };
			while (!pending.empty())
			{
				const UUID current = pending.back();
				pending.pop_back();
				Entity currentEntity = FindEntityByUUID(current);
				if (!currentEntity || !currentEntity.HasComponent<Transform>()
					|| !subtree.emplace(current).second)
					return false;

				auto childrenIt = m_ChildrenMap.find(current);
				if (childrenIt == m_ChildrenMap.end())
					continue;
				for (UUID child : childrenIt->second)
				{
					auto parentIt = m_ParentMap.find(child);
					if (parentIt == m_ParentMap.end() || parentIt->second != current)
						return false;
					pending.push_back(child);
				}
			}
			return true;
		};

		const UUID entityUUID = entity.GetUUID();
		std::unordered_set<UUID> movingSubtree;
		if (!collectSubtree(entityUUID, movingSubtree))
			return false;

		UUID targetUUID(0);
		if (placement != EntityPlacement::Root)
		{
			targetUUID = target.GetUUID();
			if (movingSubtree.find(targetUUID) != movingSubtree.end())
				return false;
		}

		bool hasNewParent = false;
		UUID newParentUUID(0);
		if (placement == EntityPlacement::Child)
		{
			hasNewParent = true;
			newParentUUID = targetUUID;
		}
		else if (placement == EntityPlacement::Before || placement == EntityPlacement::After)
		{
			auto targetParentIt = m_ParentMap.find(targetUUID);
			if (targetParentIt != m_ParentMap.end())
			{
				hasNewParent = true;
				newParentUUID = targetParentIt->second;
			}
		}
		if (hasNewParent && movingSubtree.find(newParentUUID) != movingSubtree.end())
			return false;

		auto candidateParentMap = m_ParentMap;
		auto candidateChildrenMap = m_ChildrenMap;
		auto oldParentIt = candidateParentMap.find(entityUUID);
		if (oldParentIt != candidateParentMap.end())
		{
			auto oldSiblingsIt = candidateChildrenMap.find(oldParentIt->second);
			if (oldSiblingsIt == candidateChildrenMap.end())
				return false;
			auto& oldSiblings = oldSiblingsIt->second;
			const size_t oldSiblingCount = oldSiblings.size();
			oldSiblings.erase(std::remove(oldSiblings.begin(), oldSiblings.end(), entityUUID),
				oldSiblings.end());
			if (oldSiblings.size() + 1 != oldSiblingCount)
				return false;
			if (oldSiblings.empty())
				candidateChildrenMap.erase(oldSiblingsIt);
			candidateParentMap.erase(oldParentIt);
		}

		if (hasNewParent)
		{
			auto& newSiblings = candidateChildrenMap[newParentUUID];
			newSiblings.erase(std::remove(newSiblings.begin(), newSiblings.end(), entityUUID),
				newSiblings.end());
			if (placement == EntityPlacement::Child)
				newSiblings.push_back(entityUUID);
			else
			{
				auto targetIt = std::find(newSiblings.begin(), newSiblings.end(), targetUUID);
				if (targetIt == newSiblings.end())
					return false;
				newSiblings.insert(placement == EntityPlacement::Before ? targetIt : std::next(targetIt),
					entityUUID);
			}
			candidateParentMap[entityUUID] = newParentUUID;
		}

		std::vector<UUID> movingBlock;
		std::vector<UUID> candidateOrder;
		movingBlock.reserve(movingSubtree.size());
		candidateOrder.reserve(m_EntityOrder.size());
		for (UUID uuid : m_EntityOrder)
		{
			if (movingSubtree.find(uuid) != movingSubtree.end())
				movingBlock.push_back(uuid);
			else
				candidateOrder.push_back(uuid);
		}
		if (movingBlock.size() != movingSubtree.size())
			return false;

		size_t insertionIndex = candidateOrder.size();
		if (placement == EntityPlacement::Before)
		{
			auto targetIt = std::find(candidateOrder.begin(), candidateOrder.end(), targetUUID);
			if (targetIt == candidateOrder.end())
				return false;
			insertionIndex = static_cast<size_t>(std::distance(candidateOrder.begin(), targetIt));
		}
		else if (placement == EntityPlacement::After || placement == EntityPlacement::Child)
		{
			std::unordered_set<UUID> targetSubtree;
			if (!collectSubtree(targetUUID, targetSubtree))
				return false;
			bool foundTargetSubtree = false;
			for (size_t index = 0; index < candidateOrder.size(); ++index)
			{
				if (targetSubtree.find(candidateOrder[index]) != targetSubtree.end())
				{
					insertionIndex = index + 1;
					foundTargetSubtree = true;
				}
			}
			if (!foundTargetSubtree)
				return false;
		}
		candidateOrder.insert(candidateOrder.begin() + static_cast<std::ptrdiff_t>(insertionIndex),
			movingBlock.begin(), movingBlock.end());

		if (candidateOrder == m_EntityOrder && candidateParentMap == m_ParentMap
			&& candidateChildrenMap == m_ChildrenMap)
			return false;

		Entity newParent = hasNewParent ? FindEntityByUUID(newParentUUID) : Entity{};
		if (hasNewParent && !newParent)
			return false;
		if (!SetParent(entity, newParent))
			return false;

		m_ParentMap.swap(candidateParentMap);
		m_ChildrenMap.swap(candidateChildrenMap);
		m_EntityOrder.swap(candidateOrder);
		return true;
	}

	Entity Scene::GetParent(Entity entity)
	{
		if (!entity || entity.m_Scene != this || !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<ID>())
			return {};

		auto parentIt = m_ParentMap.find(entity.GetUUID());
		if (parentIt == m_ParentMap.end())
			return {};

		return FindEntityByUUID(parentIt->second);
	}

	bool Scene::IsActiveInHierarchy(Entity entity) const
	{
		if (!entity || entity.m_Scene != this
			|| !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<ID>())
			return false;

		UUID cursor = entity.GetUUID();
        if (!m_ParentMap.contains(cursor)) {
            const auto* tag = m_Registry.try_get<Tag>(entity.m_EntityHandle);
            return tag && tag->ActiveSelf;
        }
		uint64_t visitedStack[32];
		size_t visitedCount = 0;
		std::unordered_set<uint64_t> visitedOverflow;
		while (static_cast<uint64_t>(cursor) != 0)
		{
			if (visitedCount < 32)
			{
				for (size_t i = 0; i < visitedCount; ++i)
					if (visitedStack[i] == cursor)
						return false;
				visitedStack[visitedCount++] = cursor;
			}
			else
			{
				if (visitedOverflow.empty())
					visitedOverflow.insert(visitedStack, visitedStack + visitedCount);
				if (!visitedOverflow.emplace(cursor).second)
					return false;
			}
			auto entityIt = m_EntityMap.find(cursor);
			if (entityIt == m_EntityMap.end()
				|| !m_Registry.valid(entityIt->second)
				|| !m_Registry.all_of<Tag>(entityIt->second)
				|| !m_Registry.get<Tag>(entityIt->second).ActiveSelf)
				return false;
			auto parentIt = m_ParentMap.find(cursor);
			if (parentIt == m_ParentMap.end())
				return true;
			cursor = parentIt->second;
		}
		return false;
	}

	bool Scene::IsEditorHidden(Entity entity) const
	{
		if (!entity || entity.m_Scene != this
			|| !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<ID>())
			return false;
		return m_Registry.all_of<EditorVisibility>(entity.m_EntityHandle)
			&& m_Registry.get<EditorVisibility>(entity.m_EntityHandle).Hidden;
	}

	bool Scene::IsVisibleInEditorHierarchy(Entity entity) const
	{
		if (!entity || entity.m_Scene != this
			|| !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<ID>())
			return false;

		UUID cursor = entity.GetUUID();
        if (!m_ParentMap.contains(cursor)) return !IsEditorHidden(entity);
		uint64_t visitedStack[32];
		size_t visitedCount = 0;
		std::unordered_set<uint64_t> visitedOverflow;
		while (static_cast<uint64_t>(cursor) != 0)
		{
			if (visitedCount < 32)
			{
				for (size_t i = 0; i < visitedCount; ++i)
					if (visitedStack[i] == cursor)
						return false;
				visitedStack[visitedCount++] = cursor;
			}
			else
			{
				if (visitedOverflow.empty())
					visitedOverflow.insert(visitedStack, visitedStack + visitedCount);
				if (!visitedOverflow.emplace(cursor).second)
					return false;
			}
			auto entityIt = m_EntityMap.find(cursor);
			if (entityIt == m_EntityMap.end()
				|| !m_Registry.valid(entityIt->second))
				return false;
			if (m_Registry.all_of<EditorVisibility>(entityIt->second)
				&& m_Registry.get<EditorVisibility>(entityIt->second).Hidden)
				return false;
			auto parentIt = m_ParentMap.find(cursor);
			if (parentIt == m_ParentMap.end())
				return true;
			cursor = parentIt->second;
		}
		return false;
	}

	bool Scene::IsVisibleInEditorScene(Entity entity) const
	{
		if (!entity || entity.m_Scene != this
			|| !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<ID>())
			return false;
		return IsActiveInHierarchy(entity) && IsVisibleInEditorHierarchy(entity);
	}

	bool Scene::SetEditorHidden(Entity entity, bool hidden)
	{
		if (!entity || entity.m_Scene != this
			|| !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<ID>())
			return false;

		const bool hasState = m_Registry.all_of<EditorVisibility>(
			entity.m_EntityHandle);
		if (hidden)
		{
			if (hasState)
			{
				auto& state = m_Registry.get<EditorVisibility>(
					entity.m_EntityHandle);
				if (state.Hidden)
					return false;
				state.Hidden = true;
			}
			else
			{
				m_Registry.emplace<EditorVisibility>(entity.m_EntityHandle);
			}
			MarkEntityRender3DDirty(entity.m_EntityHandle, true);
			return true;
		}

		if (!hasState)
			return false;
		m_Registry.remove<EditorVisibility>(entity.m_EntityHandle);
		MarkEntityRender3DDirty(entity.m_EntityHandle, true);
		return true;
	}

	bool Scene::HasAuthoredPrimaryCamera() const
	{
		for (const entt::entity handle : m_Registry.view<C_Camera>())
		{
			if (m_Registry.get<C_Camera>(handle).Primary)
				return true;
		}
		return false;
	}

	bool Scene::HasActiveCanvas()
	{
		auto view = m_Registry.view<Canvas>();
		for (const entt::entity handle : view)
		{
			Entity entity(handle, this);
			if (view.get<Canvas>(handle).Enabled && IsActiveInHierarchy(entity))
				return true;
		}
		return false;
	}

	bool Scene::HasGameViewRenderSource()
	{
		return static_cast<bool>(GetPrimaryCameraEntity()) || HasActiveCanvas();
	}

	bool Scene::SetCameraPrimary(Entity entity, bool primary)
	{
		if (!entity || entity.m_Scene != this
			|| !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<C_Camera>())
			return false;

		if (primary)
		{
			for (const entt::entity handle : m_Registry.view<C_Camera>())
				m_Registry.get<C_Camera>(handle).Primary = false;
		}
		entity.GetComponent<C_Camera>().Primary = primary;
		return true;
	}

	std::vector<UUID> Scene::GetChildrenUUIDs(Entity entity)
	{
		return GetChildrenUUIDsRef(entity);
	}

	const std::vector<UUID>& Scene::GetChildrenUUIDsRef(Entity entity) const
	{
		static const std::vector<UUID> s_Empty;
		if (!entity || entity.m_Scene != this || !m_Registry.valid(entity.m_EntityHandle)
			|| !entity.HasComponent<ID>())
			return s_Empty;
		return GetChildrenUUIDsByUUIDRef(entity.GetUUID());
	}

	const std::vector<UUID>& Scene::GetChildrenUUIDsByUUIDRef(UUID uuid) const
	{
		static const std::vector<UUID> s_Empty;
		auto childrenIt = m_ChildrenMap.find(uuid);
		if (childrenIt == m_ChildrenMap.end())
			return s_Empty;
		return childrenIt->second;
	}

	bool Scene::HasAny2DPhysicsComponents() const
	{
		return !m_Registry.view<Rigidbody2D>().empty()
			|| !m_Registry.view<BoxCollider2D>().empty()
			|| !m_Registry.view<CircleCollider2D>().empty()
			|| !m_Registry.view<TilemapCollider2D>().empty()
			|| !m_Registry.view<DistanceJoint2D>().empty()
			|| !m_Registry.view<RevoluteJoint2D>().empty()
			|| !m_Registry.view<WeldJoint2D>().empty();
	}

	std::vector<UUID> Scene::GetRootEntityUUIDs()
	{
		std::vector<UUID> result;
		for (UUID uuid : m_EntityOrder)
		{
			auto parentIt = m_ParentMap.find(uuid);
			if (parentIt == m_ParentMap.end() || !FindEntityByUUID(parentIt->second))
				result.push_back(uuid);
		}
		return result;
	}

}
