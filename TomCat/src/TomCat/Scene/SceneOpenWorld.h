#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"

#include <functional>
#include <unordered_set>
#include <glm/glm.hpp>

namespace TomCat {

	class Scene;
	struct TerrainSurfaceData;

	class OpenWorldSystems
	{
	public:
		// Deterministic procedural foliage scatter on a TerrainSurfaceData heightfield.
		static uint32_t ScatterFoliageOnTerrain(
			FoliageComponent& foliage,
			const TerrainSurfaceData& terrain,
			const glm::mat4& terrainWorld = glm::mat4(1.0f),
			const glm::vec2& areaMin = glm::vec2(0.0f),
			const glm::vec2& areaMax = glm::vec2(512.0f));

		// Deterministic procedural foliage scatter on a flat horizontal surface region.
		static uint32_t ScatterFoliageOnPlane(
			FoliageComponent& foliage,
			const glm::vec3& center,
			const glm::vec2& halfExtents,
			float surfaceY = 0.0f);

		// Paint/erase foliage instances within a world-space cylinder brush.
		using SurfaceSampler = std::function<bool(float worldX, float worldZ, float& outY, glm::vec3& outNormal)>;
		static uint32_t PaintFoliageBrush(
			FoliageComponent& foliage,
			const glm::vec3& brushCenter,
			float radius,
			uint32_t count,
			const SurfaceSampler& sampler = nullptr);

		static uint32_t EraseFoliageBrush(
			FoliageComponent& foliage,
			const glm::vec3& brushCenter,
			float radius);

		// Generates a lightweight simplified proxy mesh covering `rootEntity` and its descendants.
		static Ref<Mesh> BuildDistantProxyMesh(Scene& scene, Entity rootEntity, uint32_t maxTriangles = 256);

		// Evaluates DistantProxy components: returns the set of descendant entities suppressed
		// by active distant proxies and submits the proxy meshes directly to Renderer3D.
		static void EvaluateAndSubmitDistantProxies(
			Scene& scene,
			bool editor,
			const glm::vec3& cameraPos,
			std::unordered_set<entt::entity>& outSuppressed);

		// Submits GPU-instanced, frustum- and distance-culled FoliageComponent layers with wind sway.
		static void SubmitFoliage(
			Scene& scene,
			bool editor,
			const glm::vec3& cameraPos,
			float windTimeSeconds);
	};

}
