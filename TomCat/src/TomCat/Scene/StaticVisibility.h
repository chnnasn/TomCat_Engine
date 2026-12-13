#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace TomCat {

	struct PvsRoomDef
	{
		uint32_t RoomId = 0;
		glm::vec3 BoundsMin{ 0.0f };
		glm::vec3 BoundsMax{ 0.0f };
	};

	struct PvsPortalDef
	{
		uint32_t PortalId = 0;
		uint32_t RoomA = 0;
		uint32_t RoomB = 0;
		glm::vec3 Center{ 0.0f };
		glm::vec3 Normal{ 0.0f, 0.0f, 1.0f };
		glm::vec3 Right{ 1.0f, 0.0f, 0.0f };
		glm::vec3 Up{ 0.0f, 1.0f, 0.0f };
		glm::vec2 HalfSize{ 1.0f, 1.5f };
		bool IsOpen = true;
		bool StateUnknown = false;
		bool CrossCell = false;
	};

	struct PvsStaticCluster
	{
		UUID ClusterId{ 0 };
		uint32_t RoomId = UINT32_MAX; // UINT32_MAX = unclassified / exterior
		bool IsDynamic = false;
		bool SpansMultipleRooms = false;
		glm::vec3 BoundsMin{ 0.0f };
		glm::vec3 BoundsMax{ 0.0f };
	};

	struct CompressedPvsData
	{
		uint32_t Version = 1;
		uint64_t BakeHash = 0;
		uint32_t RoomCount = 0;
		// For each room r: packed bitset of potentially visible rooms (bit k => room k visible from r).
		std::vector<std::vector<uint64_t>> RoomVisibilityBits;
		bool Valid = false;

		bool IsRoomPotentiallyVisible(uint32_t fromRoom, uint32_t targetRoom) const;
		void SetRoomVisible(uint32_t fromRoom, uint32_t targetRoom);
	};

	enum class VisibilityCameraRole : uint8_t
	{
		MainCamera = 0,
		ShadowCaster,
		ReflectionCapture,
		SecondaryCamera
	};

	struct VisibilityEvalResult
	{
		std::unordered_set<uint64_t> VisibleClusters;
		uint32_t TraversedRooms = 0;
		uint32_t CulledClusters = 0;
		bool UsedConservativeFallback = false;
	};

	class PortalVisibilitySolver
	{
	public:
		// Offline conservative PVS bake: rooms connected through reachable portals are marked potentially visible.
		// Never culls a room unless topological/portal separation proves invisibility.
		static CompressedPvsData BakeConservativePvs(
			const std::vector<PvsRoomDef>& rooms,
			const std::vector<PvsPortalDef>& portals,
			uint32_t maxPortalDepth = 6);

		static VisibilityEvalResult EvaluateVisibleSet(
			const glm::vec3& cameraPos,
			const glm::mat4& viewProjection,
			VisibilityCameraRole role,
			const std::vector<PvsRoomDef>& rooms,
			const std::vector<PvsPortalDef>& portals,
			const std::vector<PvsStaticCluster>& clusters,
			const CompressedPvsData* pvs,
			uint64_t currentGeometryHash = 0,
			bool enabled = true);
	};

} // namespace TomCat
