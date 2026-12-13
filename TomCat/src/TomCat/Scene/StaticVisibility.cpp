#include "tcpch.h"
#include "TomCat/Scene/StaticVisibility.h"

#include <algorithm>
#include <cmath>
#include <queue>

namespace TomCat {

	namespace {

		bool PointInBox(const glm::vec3& p, const glm::vec3& bMin, const glm::vec3& bMax, float eps = 0.0f)
		{
			return p.x >= bMin.x - eps && p.x <= bMax.x + eps
				&& p.y >= bMin.y - eps && p.y <= bMax.y + eps
				&& p.z >= bMin.z - eps && p.z <= bMax.z + eps;
		}

		struct ScreenRect2D
		{
			float MinX = -1.0f, MinY = -1.0f;
			float MaxX =  1.0f, MaxY =  1.0f;
			bool Valid() const { return MaxX > MinX && MaxY > MinY; }
			static ScreenRect2D Intersect(const ScreenRect2D& a, const ScreenRect2D& b)
			{
				return { std::max(a.MinX, b.MinX), std::max(a.MinY, b.MinY),
					std::min(a.MaxX, b.MaxX), std::min(a.MaxY, b.MaxY) };
			}
		};

		// Conservatively projects a portal quad into NDC rect; returns full screen if camera crosses portal plane.
		bool ProjectPortalToScreen(const PvsPortalDef& portal, const glm::mat4& vp, ScreenRect2D& outRect)
		{
			const glm::vec3 r = portal.Right * portal.HalfSize.x;
			const glm::vec3 u = portal.Up * portal.HalfSize.y;
			const glm::vec3 corners[4] = {
				portal.Center - r - u,
				portal.Center + r - u,
				portal.Center + r + u,
				portal.Center - r + u
			};
			bool anyInFront = false;
			bool anyBehind = false;
			float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
			for (const auto& c : corners)
			{
				const glm::vec4 clip = vp * glm::vec4(c, 1.0f);
				if (clip.w <= 1e-4f)
				{
					anyBehind = true;
					continue;
				}
				anyInFront = true;
				const float nx = clip.x / clip.w;
				const float ny = clip.y / clip.w;
				minX = std::min(minX, nx);
				minY = std::min(minY, ny);
				maxX = std::max(maxX, nx);
				maxY = std::max(maxY, ny);
			}
			if (!anyInFront)
				return false;
			if (anyBehind)
			{
				// Straddling near plane -> conservatively open full screen window so we NEVER false-cull.
				outRect = { -1.0f, -1.0f, 1.0f, 1.0f };
				return true;
			}
			outRect = ScreenRect2D::Intersect({ -1.0f, -1.0f, 1.0f, 1.0f }, { minX, minY, maxX, maxY });
			return outRect.Valid();
		}

		bool BoxIntersectsScreenRect(const glm::vec3& bMin, const glm::vec3& bMax, const glm::mat4& vp, const ScreenRect2D& win)
		{
			bool anyInFront = false;
			bool anyBehind = false;
			float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
			for (int i = 0; i < 8; ++i)
			{
				const glm::vec3 p(
					(i & 1) ? bMax.x : bMin.x,
					(i & 2) ? bMax.y : bMin.y,
					(i & 4) ? bMax.z : bMin.z);
				const glm::vec4 clip = vp * glm::vec4(p, 1.0f);
				if (clip.w <= 1e-4f) { anyBehind = true; continue; }
				anyInFront = true;
				minX = std::min(minX, clip.x / clip.w);
				minY = std::min(minY, clip.y / clip.w);
				maxX = std::max(maxX, clip.x / clip.w);
				maxY = std::max(maxY, clip.y / clip.w);
			}
			if (!anyInFront) return false;
			if (anyBehind) return true;
			return ScreenRect2D::Intersect(win, { minX, minY, maxX, maxY }).Valid();
		}

	} // namespace

	bool CompressedPvsData::IsRoomPotentiallyVisible(uint32_t fromRoom, uint32_t targetRoom) const
	{
		if (!Valid || fromRoom >= RoomVisibilityBits.size() || targetRoom >= RoomCount)
			return true; // Conservative fallback
		const size_t word = targetRoom / 64;
		if (word >= RoomVisibilityBits[fromRoom].size())
			return true;
		return ((RoomVisibilityBits[fromRoom][word] >> (targetRoom & 63)) & 1ULL) != 0;
	}

	void CompressedPvsData::SetRoomVisible(uint32_t fromRoom, uint32_t targetRoom)
	{
		if (fromRoom >= RoomVisibilityBits.size() || targetRoom >= RoomCount)
			return;
		const size_t word = targetRoom / 64;
		if (word < RoomVisibilityBits[fromRoom].size())
			RoomVisibilityBits[fromRoom][word] |= (1ULL << (targetRoom & 63));
	}

	CompressedPvsData PortalVisibilitySolver::BakeConservativePvs(
		const std::vector<PvsRoomDef>& rooms,
		const std::vector<PvsPortalDef>& portals,
		uint32_t maxPortalDepth)
	{
		CompressedPvsData data;
		uint32_t maxId = 0;
		for (const auto& r : rooms) maxId = std::max(maxId, r.RoomId + 1);
		data.RoomCount = maxId;
		const size_t words = (static_cast<size_t>(maxId) + 63) / 64;
		data.RoomVisibilityBits.assign(maxId, std::vector<uint64_t>(std::max<size_t>(1, words), 0ULL));

		// Build undirected portal adjacency (offline PVS assumes openable doors can open).
		std::unordered_map<uint32_t, std::vector<uint32_t>> adj;
		uint64_t hash = 14695981039346656037ULL;
		for (const auto& r : rooms)
		{
			hash ^= r.RoomId; hash *= 1099511628211ULL;
		}
		for (const auto& p : portals)
		{
			adj[p.RoomA].push_back(p.RoomB);
			adj[p.RoomB].push_back(p.RoomA);
			hash ^= (static_cast<uint64_t>(p.RoomA) << 32) | p.RoomB;
			hash *= 1099511628211ULL;
		}
		data.BakeHash = hash;

		for (const auto& startRoom : rooms)
		{
			std::queue<std::pair<uint32_t, uint32_t>> q;
			std::unordered_set<uint32_t> visited;
			q.push({ startRoom.RoomId, 0 });
			visited.insert(startRoom.RoomId);
			data.SetRoomVisible(startRoom.RoomId, startRoom.RoomId);

			while (!q.empty())
			{
				const auto [cur, depth] = q.front();
				q.pop();
				if (depth >= maxPortalDepth)
					continue;
				auto it = adj.find(cur);
				if (it == adj.end()) continue;
				for (uint32_t next : it->second)
				{
					if (visited.insert(next).second)
					{
						data.SetRoomVisible(startRoom.RoomId, next);
						q.push({ next, depth + 1 });
					}
				}
			}
		}

		data.Valid = true;
		return data;
	}

	VisibilityEvalResult PortalVisibilitySolver::EvaluateVisibleSet(
		const glm::vec3& cameraPos,
		const glm::mat4& viewProjection,
		VisibilityCameraRole role,
		const std::vector<PvsRoomDef>& rooms,
		const std::vector<PvsPortalDef>& portals,
		const std::vector<PvsStaticCluster>& clusters,
		const CompressedPvsData* pvs,
		uint64_t currentGeometryHash,
		bool enabled)
	{
		VisibilityEvalResult res;
		auto passAll = [&]() -> VisibilityEvalResult {
			res.UsedConservativeFallback = true;
			for (const auto& c : clusters)
				res.VisibleClusters.insert(static_cast<uint64_t>(c.ClusterId));
			res.TraversedRooms = static_cast<uint32_t>(rooms.size());
			return res;
		};

		// Main camera PVS must NEVER cull shadow casters, reflection captures, or secondary cameras!
		if (!enabled || role != VisibilityCameraRole::MainCamera || rooms.empty())
			return passAll();

		const bool pvsUsable = pvs && pvs->Valid
			&& (currentGeometryHash == 0 || pvs->BakeHash == currentGeometryHash);

		// Find all rooms containing cameraPos (including boundary epsilon -> union if on boundary!).
		std::vector<uint32_t> startRooms;
		for (const auto& r : rooms)
			if (PointInBox(cameraPos, r.BoundsMin, r.BoundsMax, 0.05f))
				startRooms.push_back(r.RoomId);

		if (startRooms.empty())
			return passAll(); // Exterior / unclassified camera position -> conservative pass-all.

		// Traverse open (or unknown-state) portals conservatively clipped to screen windows.
		std::unordered_map<uint32_t, ScreenRect2D> visibleRoomWindows;
		struct QueueNode { uint32_t RoomId; ScreenRect2D Window; uint32_t Depth; };
		std::queue<QueueNode> q;
		for (uint32_t sr : startRooms)
		{
			visibleRoomWindows[sr] = { -1.0f, -1.0f, 1.0f, 1.0f };
			q.push({ sr, { -1.0f, -1.0f, 1.0f, 1.0f }, 0 });
		}

		while (!q.empty())
		{
			const QueueNode cur = q.front();
			q.pop();
			if (cur.Depth >= 8) continue;

			for (const auto& portal : portals)
			{
				if (portal.RoomA != cur.RoomId && portal.RoomB != cur.RoomId)
					continue;
				// Closed portal blocks traversal ONLY when state is known closed!
				if (!portal.IsOpen && !portal.StateUnknown)
					continue;
				const uint32_t nextRoom = (portal.RoomA == cur.RoomId) ? portal.RoomB : portal.RoomA;

				// Intersect with PVS if valid (union over startRooms when on boundary).
				if (pvsUsable)
				{
					bool anyPvsAllows = false;
					for (uint32_t sr : startRooms)
						if (pvs->IsRoomPotentiallyVisible(sr, nextRoom)) { anyPvsAllows = true; break; }
					if (!anyPvsAllows)
						continue;
				}

				ScreenRect2D portalRect;
				if (!ProjectPortalToScreen(portal, viewProjection, portalRect))
					continue;
				const ScreenRect2D clipped = ScreenRect2D::Intersect(cur.Window, portalRect);
				if (!clipped.Valid())
					continue;

				auto it = visibleRoomWindows.find(nextRoom);
				if (it == visibleRoomWindows.end())
				{
					visibleRoomWindows[nextRoom] = clipped;
					q.push({ nextRoom, clipped, cur.Depth + 1 });
				}
				else
				{
					// Union multiple portal windows into the same room.
					const ScreenRect2D expanded{
						std::min(it->second.MinX, clipped.MinX),
						std::min(it->second.MinY, clipped.MinY),
						std::max(it->second.MaxX, clipped.MaxX),
						std::max(it->second.MaxY, clipped.MaxY)
					};
					if (expanded.MinX < it->second.MinX - 1e-3f || expanded.MinY < it->second.MinY - 1e-3f
						|| expanded.MaxX > it->second.MaxX + 1e-3f || expanded.MaxY > it->second.MaxY + 1e-3f)
					{
						it->second = expanded;
						q.push({ nextRoom, expanded, cur.Depth + 1 });
					}
				}
			}
		}

		res.TraversedRooms = static_cast<uint32_t>(visibleRoomWindows.size());
		for (const auto& cluster : clusters)
		{
			// Dynamic, cross-room, or unclassified clusters always pass conservatively!
			if (cluster.IsDynamic || cluster.SpansMultipleRooms || cluster.RoomId == UINT32_MAX)
			{
				res.VisibleClusters.insert(static_cast<uint64_t>(cluster.ClusterId));
				continue;
			}
			auto winIt = visibleRoomWindows.find(cluster.RoomId);
			if (winIt != visibleRoomWindows.end()
				&& BoxIntersectsScreenRect(cluster.BoundsMin, cluster.BoundsMax, viewProjection, winIt->second))
			{
				res.VisibleClusters.insert(static_cast<uint64_t>(cluster.ClusterId));
			}
			else
			{
				res.CulledClusters++;
			}
		}
		return res;
	}

} // namespace TomCat
