#include "EditorAlignmentTools.h"

#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace TomCat {

	namespace {

		bool IsDescendantOfAny(const Scene& scene, UUID candidate, const std::unordered_set<uint64_t>& set)
		{
			Scene& mutableScene = const_cast<Scene&>(scene);
			Entity entity = mutableScene.FindEntityByUUID(candidate);
			if (!entity)
				return false;
			Entity parent = mutableScene.GetParent(entity);
			std::unordered_set<uint64_t> guard;
			while (parent && guard.insert(static_cast<uint64_t>(parent.GetUUID())).second)
			{
				if (set.find(static_cast<uint64_t>(parent.GetUUID())) != set.end())
					return true;
				parent = mutableScene.GetParent(parent);
			}
			return false;
		}

		void CollectSubtreeUUIDs(const Scene& scene, UUID root, std::unordered_set<uint64_t>& out)
		{
			if (!out.insert(static_cast<uint64_t>(root)).second)
				return;
			for (UUID child : scene.GetChildrenUUIDsByUUIDRef(root))
				CollectSubtreeUUIDs(scene, child, out);
		}

		void ExpandBoundsByLocalAabb(const glm::mat4& worldMat, const glm::vec3& localMin, const glm::vec3& localMax,
			glm::vec3& outMin, glm::vec3& outMax, bool& hasBounds)
		{
			const glm::vec3 corners[8] = {
				{ localMin.x, localMin.y, localMin.z },
				{ localMax.x, localMin.y, localMin.z },
				{ localMin.x, localMax.y, localMin.z },
				{ localMax.x, localMax.y, localMin.z },
				{ localMin.x, localMin.y, localMax.z },
				{ localMax.x, localMin.y, localMax.z },
				{ localMin.x, localMax.y, localMax.z },
				{ localMax.x, localMax.y, localMax.z }
			};
			for (const glm::vec3& c : corners)
			{
				const glm::vec3 w = glm::vec3(worldMat * glm::vec4(c, 1.0f));
				if (!hasBounds)
				{
					outMin = outMax = w;
					hasBounds = true;
				}
				else
				{
					outMin = glm::min(outMin, w);
					outMax = glm::max(outMax, w);
				}
			}
		}

		bool IsUiRectEntity(Entity entity)
		{
			return entity && entity.HasComponent<RectTransform>();
		}

	} // namespace

	std::vector<UUID> EditorAlignmentTools::FilterTopLevelSelection(
		const Scene& scene,
		std::span<const UUID> selection)
	{
		std::unordered_set<uint64_t> selectedSet;
		std::vector<UUID> unique;
		unique.reserve(selection.size());
		for (UUID id : selection)
		{
			if (static_cast<uint64_t>(id) == 0)
				continue;
			if (selectedSet.insert(static_cast<uint64_t>(id)).second)
				unique.push_back(id);
		}

		std::vector<UUID> filtered;
		filtered.reserve(unique.size());
		for (UUID id : unique)
		{
			if (!IsDescendantOfAny(scene, id, selectedSet))
				filtered.push_back(id);
		}
		return filtered;
	}

	bool EditorAlignmentTools::ComputeEntityWorldBounds(
		const Scene& scene,
		Entity entity,
		glm::vec3& outMin,
		glm::vec3& outMax)
	{
		if (!entity || !entity.HasComponent<Transform>())
			return false;

		const auto& tc = entity.GetComponent<Transform>();
		const glm::mat4 world = tc.GetTransform();
		bool hasBounds = false;

		if (entity.HasComponent<BoxCollider3D>())
		{
			const auto& box = entity.GetComponent<BoxCollider3D>();
			ExpandBoundsByLocalAabb(world, box.Offset - box.Size, box.Offset + box.Size, outMin, outMax, hasBounds);
		}
		if (entity.HasComponent<SphereCollider3D>())
		{
			const auto& sphere = entity.GetComponent<SphereCollider3D>();
			const glm::vec3 r(sphere.Radius);
			ExpandBoundsByLocalAabb(world, sphere.Offset - r, sphere.Offset + r, outMin, outMax, hasBounds);
		}
		if (entity.HasComponent<CapsuleCollider3D>())
		{
			const auto& cap = entity.GetComponent<CapsuleCollider3D>();
			const glm::vec3 ext(cap.Radius, cap.Height * 0.5f + cap.Radius, cap.Radius);
			ExpandBoundsByLocalAabb(world, cap.Offset - ext, cap.Offset + ext, outMin, outMax, hasBounds);
		}
		if (entity.HasComponent<BoxCollider2D>())
		{
			const auto& box2 = entity.GetComponent<BoxCollider2D>();
			const glm::vec3 mn(box2.Offset.x - box2.Size.x, box2.Offset.y - box2.Size.y, -0.05f);
			const glm::vec3 mx(box2.Offset.x + box2.Size.x, box2.Offset.y + box2.Size.y, 0.05f);
			ExpandBoundsByLocalAabb(world, mn, mx, outMin, outMax, hasBounds);
		}
		if (!hasBounds && (entity.HasComponent<MeshComponent>() || entity.HasComponent<SpriteRenderer>()))
		{
			ExpandBoundsByLocalAabb(world, glm::vec3(-0.5f), glm::vec3(0.5f), outMin, outMax, hasBounds);
		}

		// Include children bounds
		Scene& mutableScene = const_cast<Scene&>(scene);
		for (UUID childId : scene.GetChildrenUUIDsByUUIDRef(entity.GetUUID()))
		{
			Entity child = mutableScene.FindEntityByUUID(childId);
			glm::vec3 cMin(0.0f), cMax(0.0f);
			if (ComputeEntityWorldBounds(scene, child, cMin, cMax))
			{
				if (!hasBounds)
				{
					outMin = cMin;
					outMax = cMax;
					hasBounds = true;
				}
				else
				{
					outMin = glm::min(outMin, cMin);
					outMax = glm::max(outMax, cMax);
				}
			}
		}

		if (!hasBounds)
		{
			outMin = outMax = tc._Translation;
			hasBounds = true;
		}
		return hasBounds;
	}

	size_t EditorAlignmentTools::AlignEntities(
		Scene& scene,
		std::span<const UUID> selection,
		UUID primarySelection,
		AlignAxis axis,
		AlignEdge edge,
		AlignReferenceMode referenceMode,
		bool useBounds)
	{
		const std::vector<UUID> roots = FilterTopLevelSelection(scene, selection);
		if (roots.size() < 2)
			return 0;

		const int axisIndex = static_cast<int>(axis);

		// Check if all selected roots are Canvas UI RectTransforms (use local Canvas coords)
		bool allUi = axisIndex < 2;
		for (UUID id : roots)
		{
			Entity e = scene.FindEntityByUUID(id);
			if (!IsUiRectEntity(e))
			{
				allUi = false;
				break;
			}
		}

		if (allUi)
		{
			struct UiItem
			{
				Entity Ent;
				float MinV = 0.0f;
				float MaxV = 0.0f;
				float CenterV = 0.0f;
			};
			std::vector<UiItem> items;
			items.reserve(roots.size());
			float refMin = std::numeric_limits<float>::max();
			float refMax = std::numeric_limits<float>::lowest();
			float primaryValue = 0.0f;
			bool foundPrimary = false;

			for (UUID id : roots)
			{
				Entity e = scene.FindEntityByUUID(id);
				const auto& rt = e.GetComponent<RectTransform>();
				const float pos = rt.AnchoredPosition[axisIndex];
				const float half = useBounds ? std::abs(rt.SizeDelta[axisIndex]) * 0.5f : 0.0f;
				const float mn = pos - half;
				const float mx = pos + half;
				refMin = std::min(refMin, mn);
				refMax = std::max(refMax, mx);
				if (id == primarySelection)
				{
					primaryValue = edge == AlignEdge::Min ? mn : (edge == AlignEdge::Max ? mx : pos);
					foundPrimary = true;
				}
				items.push_back({ e, mn, mx, pos });
			}

			const float targetValue = (referenceMode == AlignReferenceMode::PrimarySelection && foundPrimary)
				? primaryValue
				: (edge == AlignEdge::Min ? refMin : (edge == AlignEdge::Max ? refMax : (refMin + refMax) * 0.5f));

			size_t moved = 0;
			for (auto& item : items)
			{
				const float current = edge == AlignEdge::Min ? item.MinV : (edge == AlignEdge::Max ? item.MaxV : item.CenterV);
				const float delta = targetValue - current;
				if (std::abs(delta) > 1e-5f)
				{
					item.Ent.GetComponent<RectTransform>().AnchoredPosition[axisIndex] += delta;
					++moved;
				}
			}
			return moved;
		}

		struct WorldItem
		{
			Entity Ent;
			glm::vec3 MinB{ 0.0f };
			glm::vec3 MaxB{ 0.0f };
			glm::vec3 Translation{ 0.0f };
			glm::vec3 Rotation{ 0.0f };
			glm::vec3 Scale{ 1.0f };
		};
		std::vector<WorldItem> items;
		items.reserve(roots.size());

		float refMin = std::numeric_limits<float>::max();
		float refMax = std::numeric_limits<float>::lowest();
		float primaryValue = 0.0f;
		bool foundPrimary = false;

		for (UUID id : roots)
		{
			Entity e = scene.FindEntityByUUID(id);
			if (!e || !e.HasComponent<Transform>())
				continue;
			const auto& tc = e.GetComponent<Transform>();
			glm::vec3 mn = tc._Translation;
			glm::vec3 mx = tc._Translation;
			if (useBounds)
				(void)ComputeEntityWorldBounds(scene, e, mn, mx);
			const float center = (mn[axisIndex] + mx[axisIndex]) * 0.5f;
			refMin = std::min(refMin, mn[axisIndex]);
			refMax = std::max(refMax, mx[axisIndex]);
			if (id == primarySelection)
			{
				primaryValue = edge == AlignEdge::Min ? mn[axisIndex]
					: (edge == AlignEdge::Max ? mx[axisIndex] : center);
				foundPrimary = true;
			}
			items.push_back({ e, mn, mx, tc._Translation, tc._Rotation, tc._Scale });
		}

		if (items.size() < 2)
			return 0;

		const float targetValue = (referenceMode == AlignReferenceMode::PrimarySelection && foundPrimary)
			? primaryValue
			: (edge == AlignEdge::Min ? refMin : (edge == AlignEdge::Max ? refMax : (refMin + refMax) * 0.5f));

		size_t moved = 0;
		for (const auto& item : items)
		{
			const float current = edge == AlignEdge::Min ? item.MinB[axisIndex]
				: (edge == AlignEdge::Max ? item.MaxB[axisIndex] : (item.MinB[axisIndex] + item.MaxB[axisIndex]) * 0.5f);
			const float delta = targetValue - current;
			if (std::abs(delta) > 1e-5f)
			{
				glm::vec3 nextPos = item.Translation;
				nextPos[axisIndex] += delta;
				if (scene.SetWorldTransform(item.Ent, nextPos, item.Rotation, item.Scale))
					++moved;
			}
		}
		return moved;
	}

	size_t EditorAlignmentTools::DistributeEntities(
		Scene& scene,
		std::span<const UUID> selection,
		AlignAxis axis,
		DistributeMode mode)
	{
		const std::vector<UUID> roots = FilterTopLevelSelection(scene, selection);
		if (roots.size() < 3)
			return 0;

		const int axisIndex = static_cast<int>(axis);

		bool allUi = axisIndex < 2;
		for (UUID id : roots)
		{
			Entity e = scene.FindEntityByUUID(id);
			if (!IsUiRectEntity(e))
			{
				allUi = false;
				break;
			}
		}

		if (allUi)
		{
			struct UiDistItem
			{
				Entity Ent;
				float Center = 0.0f;
				float Size = 0.0f;
			};
			std::vector<UiDistItem> items;
			items.reserve(roots.size());
			for (UUID id : roots)
			{
				Entity e = scene.FindEntityByUUID(id);
				const auto& rt = e.GetComponent<RectTransform>();
				items.push_back({ e, rt.AnchoredPosition[axisIndex], std::abs(rt.SizeDelta[axisIndex]) });
			}
			std::sort(items.begin(), items.end(),
				[](const UiDistItem& a, const UiDistItem& b) { return a.Center < b.Center; });

			size_t moved = 0;
			if (mode == DistributeMode::EqualCenters)
			{
				const float start = items.front().Center;
				const float end = items.back().Center;
				const float step = (end - start) / static_cast<float>(items.size() - 1);
				for (size_t i = 1; i + 1 < items.size(); ++i)
				{
					const float target = start + step * static_cast<float>(i);
					if (std::abs(target - items[i].Center) > 1e-5f)
					{
						items[i].Ent.GetComponent<RectTransform>().AnchoredPosition[axisIndex] = target;
						++moved;
					}
				}
			}
			else
			{
				const float firstMin = items.front().Center - items.front().Size * 0.5f;
				const float lastMax = items.back().Center + items.back().Size * 0.5f;
				float totalSize = 0.0f;
				for (const auto& item : items)
					totalSize += item.Size;
				const float gap = ((lastMax - firstMin) - totalSize) / static_cast<float>(items.size() - 1);
				float cursor = firstMin + items.front().Size + gap;
				for (size_t i = 1; i + 1 < items.size(); ++i)
				{
					const float targetCenter = cursor + items[i].Size * 0.5f;
					if (std::abs(targetCenter - items[i].Center) > 1e-5f)
					{
						items[i].Ent.GetComponent<RectTransform>().AnchoredPosition[axisIndex] = targetCenter;
						++moved;
					}
					cursor += items[i].Size + gap;
				}
			}
			return moved;
		}

		struct WorldDistItem
		{
			Entity Ent;
			float MinV = 0.0f;
			float MaxV = 0.0f;
			float CenterV = 0.0f;
			glm::vec3 Translation{ 0.0f };
			glm::vec3 Rotation{ 0.0f };
			glm::vec3 Scale{ 1.0f };
		};
		std::vector<WorldDistItem> items;
		items.reserve(roots.size());
		for (UUID id : roots)
		{
			Entity e = scene.FindEntityByUUID(id);
			if (!e || !e.HasComponent<Transform>())
				continue;
			const auto& tc = e.GetComponent<Transform>();
			glm::vec3 mn = tc._Translation, mx = tc._Translation;
			(void)ComputeEntityWorldBounds(scene, e, mn, mx);
			items.push_back({ e, mn[axisIndex], mx[axisIndex], (mn[axisIndex] + mx[axisIndex]) * 0.5f,
				tc._Translation, tc._Rotation, tc._Scale });
		}
		if (items.size() < 3)
			return 0;

		std::sort(items.begin(), items.end(),
			[](const WorldDistItem& a, const WorldDistItem& b) { return a.CenterV < b.CenterV; });

		size_t moved = 0;
		if (mode == DistributeMode::EqualCenters)
		{
			const float start = items.front().CenterV;
			const float end = items.back().CenterV;
			const float step = (end - start) / static_cast<float>(items.size() - 1);
			for (size_t i = 1; i + 1 < items.size(); ++i)
			{
				const float delta = (start + step * static_cast<float>(i)) - items[i].CenterV;
				if (std::abs(delta) > 1e-5f)
				{
					glm::vec3 pos = items[i].Translation;
					pos[axisIndex] += delta;
					if (scene.SetWorldTransform(items[i].Ent, pos, items[i].Rotation, items[i].Scale))
						++moved;
				}
			}
		}
		else
		{
			float totalSpan = 0.0f;
			for (const auto& item : items)
				totalSpan += (item.MaxV - item.MinV);
			const float spanAvailable = items.back().MaxV - items.front().MinV;
			const float gap = (spanAvailable - totalSpan) / static_cast<float>(items.size() - 1);
			float cursor = items.front().MaxV + gap;
			for (size_t i = 1; i + 1 < items.size(); ++i)
			{
				const float width = items[i].MaxV - items[i].MinV;
				const float delta = cursor - items[i].MinV;
				if (std::abs(delta) > 1e-5f)
				{
					glm::vec3 pos = items[i].Translation;
					pos[axisIndex] += delta;
					if (scene.SetWorldTransform(items[i].Ent, pos, items[i].Rotation, items[i].Scale))
						++moved;
				}
				cursor += width + gap;
			}
		}
		return moved;
	}

	GroundDropResult EditorAlignmentTools::DropEntitiesToGround(
		Scene& scene,
		std::span<const UUID> selection,
		float maxDropDistance)
	{
		GroundDropResult result;
		const std::vector<UUID> roots = FilterTopLevelSelection(scene, selection);
		if (roots.empty())
			return result;

		for (UUID rootId : roots)
		{
			Entity entity = scene.FindEntityByUUID(rootId);
			if (!entity || !entity.HasComponent<Transform>())
				continue;

			std::unordered_set<uint64_t> excluded;
			CollectSubtreeUUIDs(scene, rootId, excluded);

			glm::vec3 selfMin(0.0f), selfMax(0.0f);
			if (!ComputeEntityWorldBounds(scene, entity, selfMin, selfMax))
				continue;

			const float cx = (selfMin.x + selfMax.x) * 0.5f;
			const float cz = (selfMin.z + selfMax.z) * 0.5f;
			const float startY = selfMin.y + 0.05f;
			float bestHitY = -std::numeric_limits<float>::infinity();
			bool foundHit = false;

			for (UUID otherId : scene.GetEntityOrder())
			{
				if (excluded.find(static_cast<uint64_t>(otherId)) != excluded.end())
					continue;
				Entity other = scene.FindEntityByUUID(otherId);
				if (!other || !other.HasComponent<Transform>() || !scene.IsVisibleInEditorScene(other))
					continue;
				if (!other.HasComponent<BoxCollider3D>() && !other.HasComponent<MeshComponent>() &&
					!other.HasComponent<TerrainCollider>() && !other.HasComponent<BoxCollider2D>())
					continue;

				glm::vec3 oMin(0.0f), oMax(0.0f);
				if (!ComputeEntityWorldBounds(scene, other, oMin, oMax))
					continue;

				const bool overlapsXZ = cx >= oMin.x - 1e-3f && cx <= oMax.x + 1e-3f &&
					cz >= oMin.z - 1e-3f && cz <= oMax.z + 1e-3f;
				if (!overlapsXZ)
					continue;

				if (oMax.y <= startY && (startY - oMax.y) <= maxDropDistance)
				{
					if (!foundHit || oMax.y > bestHitY)
					{
						bestHitY = oMax.y;
						foundHit = true;
					}
				}
			}

			if (!foundHit)
			{
				++result.UnchangedNoSurfaceCount;
				continue;
			}

			const float deltaY = bestHitY - selfMin.y;
			const auto& tc = entity.GetComponent<Transform>();
			if (std::abs(deltaY) > 1e-5f)
			{
				glm::vec3 nextPos = tc._Translation;
				nextPos.y += deltaY;
				if (scene.SetWorldTransform(entity, nextPos, tc._Rotation, tc._Scale))
					++result.MovedCount;
			}
			else
			{
				++result.MovedCount;
			}
		}

		return result;
	}

	bool EditorAlignmentTools::FindNearestSnapVertex(
		const Scene& scene,
		Entity movingEntity,
		const glm::vec3& queryWorldPoint,
		float maxRadius,
		glm::vec3& outSnapPoint)
	{
		if (!movingEntity || maxRadius <= 0.0f)
			return false;

		std::unordered_set<uint64_t> excluded;
		CollectSubtreeUUIDs(scene, movingEntity.GetUUID(), excluded);

		float bestDistSq = maxRadius * maxRadius;
		bool found = false;
		Scene& mutableScene = const_cast<Scene&>(scene);

		for (UUID otherId : scene.GetEntityOrder())
		{
			if (excluded.find(static_cast<uint64_t>(otherId)) != excluded.end())
				continue;
			Entity other = mutableScene.FindEntityByUUID(otherId);
			if (!other || !other.HasComponent<Transform>() || !scene.IsVisibleInEditorScene(other))
				continue;

			glm::vec3 mn(0.0f), mx(0.0f);
			if (!ComputeEntityWorldBounds(scene, other, mn, mx))
				continue;

			const glm::vec3 candidates[9] = {
				other.GetComponent<Transform>()._Translation,
				{ mn.x, mn.y, mn.z }, { mx.x, mn.y, mn.z },
				{ mn.x, mx.y, mn.z }, { mx.x, mx.y, mn.z },
				{ mn.x, mn.y, mx.z }, { mx.x, mn.y, mx.z },
				{ mn.x, mx.y, mx.z }, { mx.x, mx.y, mx.z }
			};

			for (const glm::vec3& pt : candidates)
			{
				const glm::vec3 diff = pt - queryWorldPoint;
				const float d2 = glm::dot(diff, diff);
				if (d2 < bestDistSq)
				{
					bestDistSq = d2;
					outSnapPoint = pt;
					found = true;
				}
			}
		}

		return found;
	}

}
