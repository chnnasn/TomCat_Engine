#include "tcpch.h"
#include "Scene.h"
#include "Entity.h"
#include "TomCat/Math/Math.h"
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace TomCat {
	Scene::RenderTransformCacheScope::RenderTransformCacheScope(
		const Scene& scene) : m_Scene(scene)
	{
		if (m_Scene.m_RuntimeRenderTransformCacheDepth++ == 0) ++m_Scene.m_RenderGeneration;
	}

	Scene::RenderTransformCacheScope::~RenderTransformCacheScope()
	{
		--m_Scene.m_RuntimeRenderTransformCacheDepth;
	}

	glm::mat4 Scene::GetRuntimeRenderTransform(UUID entityID) const
	{
		const bool cacheEnabled = m_RuntimeRenderTransformCacheDepth > 0;
		// Single-threaded render resolution: reuse the visited set instead of
		// allocating one per cache miss. Nested calls are not expected; the set is
		// only alive for the duration of this traversal.
		std::unordered_set<UUID>& visited = m_RuntimeRenderTransformVisitScratch;
		visited.clear();
		auto resolve = [this, &visited, cacheEnabled](auto&& self, UUID uuid) -> glm::mat4
		{
			if (cacheEnabled)
			{
				const auto cached = m_RuntimeRenderTransformCache.find(uuid);
				if (cached != m_RuntimeRenderTransformCache.end() && cached->second.Generation == m_RenderGeneration)
					return cached->second.World;
			}
			auto entityIt = m_EntityMap.find(uuid);
			if (entityIt == m_EntityMap.end() || !m_Registry.valid(entityIt->second)
				|| !m_Registry.all_of<Transform>(entityIt->second))
				return glm::mat4(1.0f);
			const auto& transform = m_Registry.get<Transform>(entityIt->second);
			if (!visited.emplace(uuid).second)
				return transform.GetTransform();

			glm::mat4 world;
			bool poseResolved = false;
			if (m_RuntimeRunning)
			{
				auto poseIt = m_RuntimePhysicsPoses.find(uuid);
				if (poseIt != m_RuntimePhysicsPoses.end())
				{
					const RuntimePhysicsPose& pose = poseIt->second;
					const float alpha = std::clamp(m_RuntimeInterpolationAlpha,
						0.0f, 1.0f);
					const glm::vec2 position = glm::mix(pose.PreviousPosition,
						pose.CurrentPosition, alpha);
					const float angleDelta = std::remainder(
						pose.CurrentAngle - pose.PreviousAngle, 2.0f * glm::pi<float>());
					glm::vec3 translation = transform._Translation;
					glm::vec3 rotation = transform._Rotation;
					translation.x = position.x;
					translation.y = position.y;
					rotation.z = pose.PreviousAngle + angleDelta * alpha;
					world = Math::ComposeTransform(translation, rotation,
						transform._Scale);
					poseResolved = true;
				}
				else if (m_Physics3DWorld)
				{
					glm::vec3 pos;
					glm::quat rot;
					if (m_Physics3DWorld->GetInterpolatedPose(uuid, m_RuntimeInterpolationAlpha, pos, rot))
					{
						world = glm::translate(glm::mat4(1.0f), pos)
							* glm::mat4_cast(rot)
							* glm::scale(glm::mat4(1.0f), transform._Scale);
						poseResolved = true;
					}
				}
			}

            if (!poseResolved) {
                const auto parentIt = m_ParentMap.find(uuid);
                const bool child = parentIt != m_ParentMap.end() && m_EntityMap.contains(parentIt->second);
                const auto parent = child ? self(self, parentIt->second) : glm::mat4(1);
                const auto& t = child ? transform._LocalTranslation : transform._Translation;
                const auto& r = child ? transform._LocalRotation : transform._Rotation;
                const auto& scale = child ? transform._LocalScale : transform._Scale;
                if (cacheEnabled) {
                    auto& entry = m_RuntimeRenderTransformCache[uuid];
                    if (!entry.Authored || entry.Translation != t || entry.Rotation != r
                        || entry.Scale != scale || entry.Parent != parent) {
                        entry.Parent = parent;
                        entry.Translation = t; entry.Rotation = r; entry.Scale = scale;
                        entry.World = parent * Math::ComposeTransform(t, r, scale);
                        entry.Authored = true;
                    }
                    entry.Generation = m_RenderGeneration;
                    return entry.World;
                }
                world = parent * Math::ComposeTransform(t, r, scale);
            } else if (cacheEnabled) {
                auto& entry = m_RuntimeRenderTransformCache[uuid];
                entry.World = world;
                entry.Authored = false;
                entry.Generation = m_RenderGeneration;
            }
			return world;
		};
		return resolve(resolve, entityID);
	}
}
