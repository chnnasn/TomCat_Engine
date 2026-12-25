#pragma once

#include "TomCat/Core/UUID.h"
#include "TomCat/Scene/Scene.h"

#include <glm/glm.hpp>
#include <cstdint>
#include <span>
#include <vector>

namespace TomCat {

	enum class AlignAxis : uint8_t
	{
		X = 0,
		Y = 1,
		Z = 2
	};

	enum class AlignEdge : uint8_t
	{
		Min = 0,
		Center = 1,
		Max = 2
	};

	enum class AlignReferenceMode : uint8_t
	{
		SelectionBounds = 0,
		PrimarySelection = 1
	};

	enum class DistributeMode : uint8_t
	{
		EqualCenters = 0,
		EqualGaps = 1
	};

	struct GroundDropResult
	{
		size_t MovedCount = 0;
		size_t UnchangedNoSurfaceCount = 0;
	};

	// Pure, scene-level alignment, distribution, ground-drop (E8) and vertex snap (E9)
	// helpers. Handles parent/child deduplication, world Transform, and Canvas RectTransform.
	class EditorAlignmentTools final
	{
	public:
		// Removes entities whose ancestor is already present in `selection`.
		[[nodiscard]] static std::vector<UUID> FilterTopLevelSelection(
			const Scene& scene,
			std::span<const UUID> selection);

		// Computes axis-aligned world bounds of an entity (mesh/sprite/collider/transform).
		[[nodiscard]] static bool ComputeEntityWorldBounds(
			const Scene& scene,
			Entity entity,
			glm::vec3& outMin,
			glm::vec3& outMax);

		// Aligns top-level selected entities along `axis`. Returns number of entities moved.
		static size_t AlignEntities(
			Scene& scene,
			std::span<const UUID> selection,
			UUID primarySelection,
			AlignAxis axis,
			AlignEdge edge,
			AlignReferenceMode referenceMode = AlignReferenceMode::SelectionBounds,
			bool useBounds = true);

		// Distributes 3+ top-level selected entities along `axis` while keeping outer endpoints fixed.
		static size_t DistributeEntities(
			Scene& scene,
			std::span<const UUID> selection,
			AlignAxis axis,
			DistributeMode mode = DistributeMode::EqualCenters);

		// Drops each top-level selected entity down (-Y) onto the highest non-self surface
		// beneath its bounds bottom. Entities with no hit below remain completely unchanged.
		static GroundDropResult DropEntitiesToGround(
			Scene& scene,
			std::span<const UUID> selection,
			float maxDropDistance = 1000.0f);

		// Finds the closest world-space bounds corner or pivot on any other visible entity
		// (excluding `movingEntity` and its descendants) within `maxRadius`.
		[[nodiscard]] static bool FindNearestSnapVertex(
			const Scene& scene,
			Entity movingEntity,
			const glm::vec3& queryWorldPoint,
			float maxRadius,
			glm::vec3& outSnapPoint);
	};

}
