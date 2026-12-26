#include "tcpch.h"
#include "TomCat/Scene/OpenWorldToolchain.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Utils/FileSystemUtils.h"

#include <meshoptimizer.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>

namespace TomCat {

	namespace {

		uint64_t HashMix64(uint64_t x)
		{
			x ^= x >> 30;
			x *= 0xbf58476d1ce4e5b9ULL;
			x ^= x >> 27;
			x *= 0x94d049bb133111ebULL;
			x ^= x >> 31;
			return x;
		}

		float HashToUnitFloat(uint64_t h)
		{
			return static_cast<float>((h >> 40) & 0xFFFFFFu) / static_cast<float>(0x1000000u);
		}

		uint64_t PackCellKey(int32_t cx, int32_t cz)
		{
			return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32)
				| static_cast<uint64_t>(static_cast<uint32_t>(cz));
		}

	} // namespace

	// ---- 1. FoliageBrushEngine ----

	void FoliageBrushEngine::Clear()
	{
		m_Instances.clear();
		m_SpatialHash.clear();
		m_UndoStack.clear();
		m_RedoStack.clear();
		m_StrokeActive = false;
	}

	void FoliageBrushEngine::RebuildSpatialHash(float cellSize)
	{
		m_HashCellSize = std::max(0.5f, cellSize);
		m_SpatialHash.clear();
		for (size_t i = 0; i < m_Instances.size(); ++i)
		{
			const int32_t cx = static_cast<int32_t>(std::floor(m_Instances[i].LocalPosition.x / m_HashCellSize));
			const int32_t cz = static_cast<int32_t>(std::floor(m_Instances[i].LocalPosition.z / m_HashCellSize));
			m_SpatialHash[PackCellKey(cx, cz)].push_back(i);
		}
	}

	bool FoliageBrushEngine::HasNearbyInstance(const glm::vec2& xz, float minSpacing) const
	{
		if (minSpacing <= 1e-4f)
			return false;
		const float minSq = minSpacing * minSpacing;
		const int32_t r = std::max(1, static_cast<int32_t>(std::ceil(minSpacing / m_HashCellSize)));
		const int32_t cx = static_cast<int32_t>(std::floor(xz.x / m_HashCellSize));
		const int32_t cz = static_cast<int32_t>(std::floor(xz.y / m_HashCellSize));
		for (int32_t dz = -r; dz <= r; ++dz)
		{
			for (int32_t dx = -r; dx <= r; ++dx)
			{
				auto it = m_SpatialHash.find(PackCellKey(cx + dx, cz + dz));
				if (it == m_SpatialHash.end()) continue;
				for (size_t idx : it->second)
				{
					const auto& inst = m_Instances[idx];
					const float ddx = inst.LocalPosition.x - xz.x;
					const float ddz = inst.LocalPosition.z - xz.y;
					if (ddx * ddx + ddz * ddz < minSq)
						return true;
				}
			}
		}
		return false;
	}

	void FoliageBrushEngine::BeginStroke(uint64_t strokeId)
	{
		if (m_StrokeActive)
			return;
		m_StrokeActive = true;
		m_CurrentStrokeId = strokeId != 0 ? strokeId : m_NextFallbackId++;
		m_StrokeBefore = m_Instances;
	}

	uint32_t FoliageBrushEngine::PaintStrokePath(
		const glm::vec2& fromXZ,
		const glm::vec2& toXZ,
		const FoliageBrushSettings& settings,
		const FoliageSurfaceSamplerFn& sampler,
		const glm::mat4& ownerWorldInverse)
	{
		if (!sampler || settings.Radius <= 0.0f || settings.Density <= 0.0f)
			return 0;
		if (!m_StrokeActive)
			BeginStroke(m_NextFallbackId++);

		const float minSpacing = std::max(0.25f, settings.MinSpacing);
		if (m_SpatialHash.empty() && !m_Instances.empty())
			RebuildSpatialHash(minSpacing);
		else if (std::abs(m_HashCellSize - minSpacing) > 1e-3f)
			RebuildSpatialHash(minSpacing);

		// Deterministic lattice candidates inside swept AABB of the stroke segment.
		// Using a fixed world cell grid ensures 30 Hz and 120 Hz replays along the same path
		// evaluate the exact same candidate coordinates and produce identical instance IDs & positions!
		const float cellStep = minSpacing;
		const glm::vec2 minB = glm::min(fromXZ, toXZ) - glm::vec2(settings.Radius);
		const glm::vec2 maxB = glm::max(fromXZ, toXZ) + glm::vec2(settings.Radius);
		const int32_t gx0 = static_cast<int32_t>(std::floor(minB.x / cellStep));
		const int32_t gx1 = static_cast<int32_t>(std::ceil(maxB.x / cellStep));
		const int32_t gz0 = static_cast<int32_t>(std::floor(minB.y / cellStep));
		const int32_t gz1 = static_cast<int32_t>(std::ceil(maxB.y / cellStep));

		const glm::vec2 seg = toXZ - fromXZ;
		const float segLenSq = glm::dot(seg, seg);
		const float rSq = settings.Radius * settings.Radius;
		const float acceptProb = std::clamp(settings.Density * (cellStep * cellStep) / 100.0f, 0.0f, 1.0f);
		const float cosMaxSlope = std::cos(glm::radians(std::clamp(settings.MaxSlopeDeg, 0.0f, 89.9f)));
		const float cosMinSlope = std::cos(glm::radians(std::clamp(settings.MinSlopeDeg, 0.0f, 89.9f)));

		uint32_t added = 0;
		for (int32_t gz = gz0; gz <= gz1; ++gz)
		{
			for (int32_t gx = gx0; gx <= gx1; ++gx)
			{
				const uint64_t seedKey = HashMix64(
					(static_cast<uint64_t>(static_cast<uint32_t>(gx)) << 32)
					^ static_cast<uint64_t>(static_cast<uint32_t>(gz))
					^ HashMix64(m_CurrentStrokeId)
					^ HashMix64(static_cast<uint64_t>(settings.PrototypeId) * 0x9e3779b97f4a7c15ULL)
					^ HashMix64(settings.Seed));
				if (HashToUnitFloat(seedKey) > acceptProb)
					continue;

				const float jx = (HashToUnitFloat(HashMix64(seedKey + 1)) - 0.5f) * 0.7f * cellStep;
				const float jz = (HashToUnitFloat(HashMix64(seedKey + 2)) - 0.5f) * 0.7f * cellStep;
				const glm::vec2 posXZ((gx + 0.5f) * cellStep + jx, (gz + 0.5f) * cellStep + jz);

				// Check distance to segment [fromXZ, toXZ].
				float t = 0.0f;
				if (segLenSq > 1e-6f)
					t = std::clamp(glm::dot(posXZ - fromXZ, seg) / segLenSq, 0.0f, 1.0f);
				const glm::vec2 closest = fromXZ + seg * t;
				const glm::vec2 diff = posXZ - closest;
				if (glm::dot(diff, diff) > rSq)
					continue;

				const FoliageSurfaceSample s = sampler(posXZ.x, posXZ.y);
				if (!s.Valid || s.IsHole)
					continue;
				if (s.Height < settings.MinHeight || s.Height > settings.MaxHeight)
					continue;
				const float ny = glm::normalize(s.Normal).y;
				if (ny < cosMaxSlope || ny > cosMinSlope)
					continue;
				if (settings.RequiredLayer >= 0 && static_cast<int32_t>(s.DominantLayer) != settings.RequiredLayer)
					continue;

				const glm::vec3 worldPos(posXZ.x, s.Height, posXZ.y);
				const glm::vec3 localPos = glm::vec3(ownerWorldInverse * glm::vec4(worldPos, 1.0f));
				if (HasNearbyInstance({ localPos.x, localPos.z }, minSpacing))
					continue;

				ManagedFoliageInstance inst;
				inst.InstanceId = seedKey != 0 ? seedKey : 1;
				inst.PrototypeId = settings.PrototypeId;
				inst.LocalPosition = localPos;
				inst.RotationEuler.y = HashToUnitFloat(HashMix64(seedKey + 3)) * 6.2831853f;
				if (settings.AlignToNormal)
				{
					inst.RotationEuler.x = std::asin(std::clamp(-s.Normal.z, -1.0f, 1.0f));
					inst.RotationEuler.z = std::asin(std::clamp(s.Normal.x, -1.0f, 1.0f));
				}
				inst.UniformScale = glm::mix(settings.ScaleRange.x, settings.ScaleRange.y,
					HashToUnitFloat(HashMix64(seedKey + 4)));

				const size_t idx = m_Instances.size();
				m_Instances.push_back(inst);
				const int32_t hcx = static_cast<int32_t>(std::floor(localPos.x / m_HashCellSize));
				const int32_t hcz = static_cast<int32_t>(std::floor(localPos.z / m_HashCellSize));
				m_SpatialHash[PackCellKey(hcx, hcz)].push_back(idx);
				added++;
			}
		}
		return added;
	}

	uint32_t FoliageBrushEngine::EraseStrokePath(
		const glm::vec2& fromXZ, const glm::vec2& toXZ, float radius, int32_t prototypeFilter)
	{
		if (radius <= 0.0f) return 0;
		if (!m_StrokeActive)
			BeginStroke(m_NextFallbackId++);

		const glm::vec2 seg = toXZ - fromXZ;
		const float segLenSq = glm::dot(seg, seg);
		const float rSq = radius * radius;
		const size_t before = m_Instances.size();
		m_Instances.erase(std::remove_if(m_Instances.begin(), m_Instances.end(),
			[&](const ManagedFoliageInstance& inst) {
				if (inst.Locked) return false;
				if (prototypeFilter >= 0 && static_cast<int32_t>(inst.PrototypeId) != prototypeFilter)
					return false;
				const glm::vec2 p(inst.LocalPosition.x, inst.LocalPosition.z);
				float t = segLenSq > 1e-6f ? std::clamp(glm::dot(p - fromXZ, seg) / segLenSq, 0.0f, 1.0f) : 0.0f;
				const glm::vec2 d = p - (fromXZ + seg * t);
				return glm::dot(d, d) <= rSq;
			}), m_Instances.end());
		const uint32_t removed = static_cast<uint32_t>(before - m_Instances.size());
		if (removed > 0)
			RebuildSpatialHash(m_HashCellSize);
		return removed;
	}

	bool FoliageBrushEngine::EndStroke(bool cancel)
	{
		if (!m_StrokeActive)
			return false;
		m_StrokeActive = false;
		if (cancel)
		{
			m_Instances = std::move(m_StrokeBefore);
			m_StrokeBefore.clear();
			RebuildSpatialHash(m_HashCellSize);
			return false;
		}
		if (m_Instances.size() == m_StrokeBefore.size())
		{
			bool identical = true;
			for (size_t i = 0; i < m_Instances.size(); ++i)
			{
				if (m_Instances[i].InstanceId != m_StrokeBefore[i].InstanceId
					|| m_Instances[i].LocalPosition != m_StrokeBefore[i].LocalPosition)
				{
					identical = false;
					break;
				}
			}
			if (identical)
			{
				m_StrokeBefore.clear();
				return false;
			}
		}
		if (m_UndoStack.size() >= 32)
			m_UndoStack.erase(m_UndoStack.begin());
		m_UndoStack.push_back(std::move(m_StrokeBefore));
		m_RedoStack.clear();
		return true;
	}

	bool FoliageBrushEngine::Undo()
	{
		if (m_StrokeActive || m_UndoStack.empty())
			return false;
		m_RedoStack.push_back(std::move(m_Instances));
		m_Instances = std::move(m_UndoStack.back());
		m_UndoStack.pop_back();
		RebuildSpatialHash(m_HashCellSize);
		return true;
	}

	bool FoliageBrushEngine::Redo()
	{
		if (m_StrokeActive || m_RedoStack.empty())
			return false;
		m_UndoStack.push_back(std::move(m_Instances));
		m_Instances = std::move(m_RedoStack.back());
		m_RedoStack.pop_back();
		RebuildSpatialHash(m_HashCellSize);
		return true;
	}

	FoliageReprojectReport FoliageBrushEngine::ReprojectDirtyRect(
		const glm::vec2& rectMinXZ, const glm::vec2& rectMaxXZ, const FoliageSurfaceSamplerFn& sampler)
	{
		FoliageReprojectReport rep;
		if (!sampler) return rep;
		std::vector<ManagedFoliageInstance> kept;
		kept.reserve(m_Instances.size());
		for (auto& inst : m_Instances)
		{
			const float x = inst.LocalPosition.x;
			const float z = inst.LocalPosition.z;
			if (x < rectMinXZ.x || x > rectMaxXZ.x || z < rectMinXZ.y || z > rectMaxXZ.y)
			{
				kept.push_back(inst);
				continue;
			}
			const FoliageSurfaceSample s = sampler(x, z);
			if (inst.Locked)
			{
				// Locked trees are never auto-relocated; emit warning if support disappeared or shifted.
				if (!s.Valid || s.IsHole || std::abs(s.Height - inst.LocalPosition.y) > 0.25f)
				{
					inst.UnsupportedWarning = true;
					rep.LockedWarnings++;
				}
				else
				{
					inst.UnsupportedWarning = false;
				}
				kept.push_back(inst);
				continue;
			}
			if (!s.Valid || s.IsHole)
			{
				rep.RemovedOverHoles++;
				continue;
			}
			inst.LocalPosition.y = s.Height;
			rep.Reprojected++;
			kept.push_back(inst);
		}
		m_Instances = std::move(kept);
		RebuildSpatialHash(m_HashCellSize);
		return rep;
	}

	// ---- 2. FoliageLodSystem ----

	BillboardAtlasDesc FoliageLodSystem::GenerateBillboardAtlasDesc(
		uint32_t prototypeId, const glm::vec3& boundsMin, const glm::vec3& boundsMax,
		uint32_t views, uint32_t tileRes)
	{
		BillboardAtlasDesc desc;
		desc.PrototypeId = prototypeId;
		desc.AzimuthViews = std::clamp<uint32_t>(views, 4, 16);
		desc.TileResolution = std::clamp<uint32_t>(tileRes, 32, 512);
		desc.RootPivotLocal = glm::vec3((boundsMin.x + boundsMax.x) * 0.5f, boundsMin.y, (boundsMin.z + boundsMax.z) * 0.5f);
		desc.WindPhaseSeed = HashToUnitFloat(HashMix64(prototypeId)) * 6.2831853f;
		desc.HasNormalAndDepth = true;
		return desc;
	}

	FoliageLodFrameResult FoliageLodSystem::EvaluateAndBucket(
		const std::vector<ManagedFoliageInstance>& instances, const glm::vec3& cameraPos)
	{
		FoliageLodFrameResult res;
		struct BucketKey
		{
			uint32_t Proto = 0;
			uint8_t Tier = 0;
			bool operator==(const BucketKey&) const = default;
		};
		struct BucketKeyHash
		{
			size_t operator()(const BucketKey& k) const { return (static_cast<size_t>(k.Proto) << 4) ^ k.Tier; }
		};
		std::unordered_map<BucketKey, size_t, BucketKeyHash> bucketMap;

		for (const auto& inst : instances)
		{
			const float dist = glm::length(inst.LocalPosition - cameraPos);
			auto prevIt = m_PreviousTiers.find(inst.InstanceId);
			FoliageLodTier tier = prevIt != m_PreviousTiers.end() ? prevIt->second : FoliageLodTier::NearMesh;

			// Hysteresis tier selection.
			if (dist >= CullDist)
				tier = FoliageLodTier::Culled;
			else if (tier == FoliageLodTier::Culled)
				tier = dist >= BillboardExitDist ? FoliageLodTier::FarBillboard
					: (dist >= MidExitDist ? FoliageLodTier::MidSimplified : FoliageLodTier::NearMesh);
			else if (tier == FoliageLodTier::NearMesh && dist >= MidEnterDist)
				tier = dist >= BillboardEnterDist ? FoliageLodTier::FarBillboard : FoliageLodTier::MidSimplified;
			else if (tier == FoliageLodTier::MidSimplified)
			{
				if (dist < MidExitDist) tier = FoliageLodTier::NearMesh;
				else if (dist >= BillboardEnterDist) tier = FoliageLodTier::FarBillboard;
			}
			else if (tier == FoliageLodTier::FarBillboard && dist < BillboardExitDist)
				tier = dist < MidExitDist ? FoliageLodTier::NearMesh : FoliageLodTier::MidSimplified;

			m_PreviousTiers[inst.InstanceId] = tier;
			if (tier == FoliageLodTier::Culled)
			{
				res.CulledCount++;
				continue;
			}

			res.VisibleInstances++;
			if (tier == FoliageLodTier::NearMesh) res.NearCount++;
			else if (tier == FoliageLodTier::MidSimplified) res.MidCount++;
			else res.BillboardCount++;

			float dither = 1.0f;
			if (tier == FoliageLodTier::FarBillboard && dist > CullDist - FadeBand)
				dither = std::clamp((CullDist - dist) / std::max(0.1f, FadeBand), 0.0f, 1.0f);

			const BucketKey bk{ inst.PrototypeId, static_cast<uint8_t>(tier) };
			auto bIt = bucketMap.find(bk);
			if (bIt == bucketMap.end())
			{
				size_t idx = res.Buckets.size();
				FoliageLodBucket bucket;
				bucket.PrototypeId = inst.PrototypeId;
				bucket.MaterialId = inst.PrototypeId;
				bucket.Tier = tier;
				// Far billboards disable high-cost vertex wind & per-tree shadows.
				bucket.EnableWind = (tier != FoliageLodTier::FarBillboard);
				bucket.CastShadows = (tier == FoliageLodTier::NearMesh);
				res.Buckets.push_back(std::move(bucket));
				bucketMap[bk] = idx;
				bIt = bucketMap.find(bk);
			}
			auto& bucket = res.Buckets[bIt->second];
			bucket.InstanceIds.push_back(inst.InstanceId);
			bucket.DitherCrossfade.push_back(dither);
		}

		res.DrawCallBuckets = static_cast<uint32_t>(res.Buckets.size());
		return res;
	}

	// ---- 3. TreeCollisionRing ----

	TreeTrunkCapsule TreeCollisionRing::AutoFitTrunkCapsule(const glm::vec3& meshMin, const glm::vec3& meshMax)
	{
		TreeTrunkCapsule cap;
		const glm::vec3 size = glm::max(meshMax - meshMin, glm::vec3(0.2f));
		// Trunk occupies roughly lower 55% of tree height and 16% of crown radius.
		const float trunkHeight = std::max(0.6f, size.y * 0.55f);
		cap.Radius = std::clamp(std::min(size.x, size.z) * 0.16f, 0.12f, 1.5f);
		cap.HalfHeight = std::max(0.2f, trunkHeight * 0.5f - cap.Radius);
		cap.CenterOffset = glm::vec3((meshMin.x + meshMax.x) * 0.5f, meshMin.y + trunkHeight * 0.5f, (meshMin.z + meshMax.z) * 0.5f);
		cap.ManualOverride = false;
		return cap;
	}

	uint32_t TreeCollisionRing::UpdateRing(
		const glm::vec3& playerWorldPos,
		const std::vector<ManagedFoliageInstance>& instances,
		const std::unordered_map<uint32_t, TreeTrunkCapsule>& prototypeCapsules)
	{
		m_Active.clear();
		m_InstanceToSubShape.clear();
		m_PrewarmedCount = 0;
		const float activeSq = ActiveRadius * ActiveRadius;
		const float prewarmSq = std::max(ActiveRadius, PrewarmRadius) * std::max(ActiveRadius, PrewarmRadius);

		for (const auto& inst : instances)
		{
			auto capIt = prototypeCapsules.find(inst.PrototypeId);
			if (capIt == prototypeCapsules.end())
				continue; // Grass / prototypes without trunk capsules produce zero collision cost!
			const glm::vec2 d(inst.LocalPosition.x - playerWorldPos.x, inst.LocalPosition.z - playerWorldPos.z);
			const float dSq = glm::dot(d, d);
			if (dSq > prewarmSq)
				continue;
			if (dSq > activeSq)
			{
				m_PrewarmedCount++;
				continue;
			}
			const auto& cap = capIt->second;
			const uint32_t subIdx = static_cast<uint32_t>(m_Active.size());
			m_Active.push_back({
				inst.InstanceId,
				subIdx,
				inst.LocalPosition + cap.CenterOffset * inst.UniformScale,
				cap.Radius * inst.UniformScale,
				cap.HalfHeight * inst.UniformScale
			});
			m_InstanceToSubShape[inst.InstanceId] = subIdx;
		}
		return static_cast<uint32_t>(m_Active.size());
	}

	// ---- 4. WorldManifest ----

	const char* WorldCellStreamStateToString(WorldCellStreamState state)
	{
		switch (state)
		{
			case WorldCellStreamState::Unloaded: return "Unloaded";
			case WorldCellStreamState::Requested: return "Requested";
			case WorldCellStreamState::Activated: return "Activated";
			case WorldCellStreamState::WaitingAssets: return "WaitingAssets";
			case WorldCellStreamState::Traversable: return "Traversable";
			case WorldCellStreamState::WaitingUnload: return "WaitingUnload";
			case WorldCellStreamState::Failed: return "Failed";
		}
		return "Unloaded";
	}

	WorldManifest WorldManifest::CreateGrid(const std::string& name, int32_t minX, int32_t maxX,
		int32_t minZ, int32_t maxZ, double cellSize)
	{
		WorldManifest m;
		m.WorldName = name;
		m.CellSize = std::max(1.0, cellSize);
		uint64_t nextHandle = 100001ULL;
		for (int32_t z = minZ; z <= maxZ; ++z)
		{
			for (int32_t x = minX; x <= maxX; ++x)
			{
				WorldManifestCell cell;
				cell.X = x;
				cell.Z = z;
				cell.SceneHandle = AssetHandle(nextHandle++);
				cell.ScenePathHint = "Assets/World/Cell_" + std::to_string(x) + "_" + std::to_string(z) + ".tomcat";
				cell.BoundsMin = { static_cast<float>(x * m.CellSize), -500.0f, static_cast<float>(z * m.CellSize) };
				cell.BoundsMax = { static_cast<float>((x + 1) * m.CellSize), 1000.0f, static_cast<float>((z + 1) * m.CellSize) };
				m.Cells.push_back(std::move(cell));
			}
		}
		return m;
	}

	glm::ivec2 WorldManifest::WorldCellFromPosition(
		const glm::dvec3& localPos, const glm::dvec3& floatingOriginOffset, double cellSize)
	{
		const double safeSize = std::max(1e-3, cellSize);
		const double worldX = localPos.x + floatingOriginOffset.x;
		const double worldZ = localPos.z + floatingOriginOffset.z;
		return {
			static_cast<int32_t>(std::floor(worldX / safeSize)),
			static_cast<int32_t>(std::floor(worldZ / safeSize))
		};
	}

	WorldManifestValidation WorldManifest::Validate() const
	{
		WorldManifestValidation v;
		if (CellSize <= 0.0 || !std::isfinite(CellSize))
		{
			v.Valid = false;
			v.Errors.push_back("WorldManifest CellSize must be positive and finite.");
		}
		if (ActiveRadius < 0 || RetainRadius < ActiveRadius)
		{
			v.Valid = false;
			v.Errors.push_back("WorldManifest RetainRadius must be >= ActiveRadius >= 0.");
		}
		std::unordered_set<uint64_t> seenCoords;
		std::unordered_set<uint64_t> seenScenes;
		for (const auto& c : Cells)
		{
			if (!seenCoords.insert(PackCellKey(c.X, c.Z)).second)
			{
				v.Valid = false;
				v.Errors.push_back("Duplicate world cell (" + std::to_string(c.X) + ", " + std::to_string(c.Z) + ").");
			}
			const uint64_t h = static_cast<uint64_t>(c.SceneHandle);
			if (h == 0)
			{
				v.Valid = false;
				v.Errors.push_back("Dangling zero SceneHandle on cell (" + std::to_string(c.X) + ", " + std::to_string(c.Z) + ").");
			}
			else if (!seenScenes.insert(h).second)
			{
				v.Valid = false;
				v.Errors.push_back("Duplicate SceneHandle " + std::to_string(h) + " referenced by multiple cells.");
			}
		}
		return v;
	}

	std::string WorldManifest::SerializeToYaml() const
	{
		YAML::Emitter out;
		out << YAML::BeginMap;
		out << YAML::Key << "schema" << YAML::Value << SchemaVersion;
		out << YAML::Key << "worldName" << YAML::Value << WorldName;
		out << YAML::Key << "cellSize" << YAML::Value << CellSize;
		out << YAML::Key << "activeRadius" << YAML::Value << ActiveRadius;
		out << YAML::Key << "retainRadius" << YAML::Value << RetainRadius;
		out << YAML::Key << "cells" << YAML::Value << YAML::BeginSeq;
		for (const auto& c : Cells)
		{
			out << YAML::BeginMap;
			out << YAML::Key << "x" << YAML::Value << c.X;
			out << YAML::Key << "z" << YAML::Value << c.Z;
			out << YAML::Key << "sceneHandle" << YAML::Value << static_cast<uint64_t>(c.SceneHandle);
			out << YAML::Key << "scenePath" << YAML::Value << c.ScenePathHint;
			out << YAML::Key << "hlodProxy" << YAML::Value << static_cast<uint64_t>(c.HlodProxyHandle);
			out << YAML::Key << "bakeHash" << YAML::Value << c.BakeDependencyHash;
			out << YAML::EndMap;
		}
		out << YAML::EndSeq;
		out << YAML::EndMap;
		return out.c_str();
	}

	bool WorldManifest::DeserializeFromYaml(const std::string& yaml, std::string* outError)
	{
		try
		{
			YAML::Node root = YAML::Load(yaml);
			if (!root.IsMap() || !root["cells"] || !root["cells"].IsSequence())
			{
				if (outError) *outError = "Invalid WorldManifest YAML: missing cells.";
				return false;
			}
			WorldManifest loaded;
			if (root["schema"]) loaded.SchemaVersion = root["schema"].as<uint32_t>();
			if (root["worldName"]) loaded.WorldName = root["worldName"].as<std::string>();
			if (root["cellSize"]) loaded.CellSize = root["cellSize"].as<double>();
			if (root["activeRadius"]) loaded.ActiveRadius = root["activeRadius"].as<int32_t>();
			if (root["retainRadius"]) loaded.RetainRadius = root["retainRadius"].as<int32_t>();
			for (const auto& cn : root["cells"])
			{
				WorldManifestCell c;
				c.X = cn["x"].as<int32_t>();
				c.Z = cn["z"].as<int32_t>();
				c.SceneHandle = AssetHandle(cn["sceneHandle"].as<uint64_t>());
				if (cn["scenePath"]) c.ScenePathHint = cn["scenePath"].as<std::string>();
				if (cn["hlodProxy"]) c.HlodProxyHandle = AssetHandle(cn["hlodProxy"].as<uint64_t>());
				if (cn["bakeHash"]) c.BakeDependencyHash = cn["bakeHash"].as<uint64_t>();
				c.BoundsMin = { static_cast<float>(c.X * loaded.CellSize), -500.0f, static_cast<float>(c.Z * loaded.CellSize) };
				c.BoundsMax = { static_cast<float>((c.X + 1) * loaded.CellSize), 1000.0f, static_cast<float>((c.Z + 1) * loaded.CellSize) };
				loaded.Cells.push_back(std::move(c));
			}
			*this = std::move(loaded);
			return true;
		}
		catch (const std::exception& ex)
		{
			if (outError) *outError = ex.what();
			return false;
		}
	}

	bool WorldManifest::SaveToFile(const std::filesystem::path& path, std::string* outError) const
	{
		std::error_code ec;
		if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
		std::string error;
		if (FileSystem::WriteFileAtomically(path, SerializeToYaml(), error)) return true;
		if (outError) *outError = error;
		return false;
	}

	bool WorldManifest::LoadFromFile(const std::filesystem::path& path, std::string* outError)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in.is_open())
		{
			if (outError) *outError = "Cannot open WorldManifest: " + path.string();
			return false;
		}
		std::ostringstream ss;
		ss << in.rdbuf();
		return DeserializeFromYaml(ss.str(), outError);
	}

	// ---- 5. BatchHlodBuilder ----

	bool BatchHlodBuilder::IsEligibleForHlod(const HlodSourceMeshEntry& entry)
	{
		return entry.IsStatic && !entry.IsSkinned && !entry.IsTransparent && !entry.IsInteractableOrDynamic
			&& static_cast<uint64_t>(entry.MeshHandle) != 0;
	}

	uint64_t BatchHlodBuilder::MakeClusterKey(int32_t cellX, int32_t cellZ, uint32_t clusterIdx)
	{
		return HashMix64(PackCellKey(cellX, cellZ)) ^ HashMix64(static_cast<uint64_t>(clusterIdx) + 0x517cc1b727220a95ULL);
	}

	BatchHlodBuildReport BatchHlodBuilder::Build(
		const std::vector<HlodSourceMeshEntry>& entries,
		const BatchHlodBuildOptions& options,
		const std::unordered_map<uint64_t, HlodClusterResult>* previousByClusterKey,
		const std::function<bool()>& cancelCheck)
	{
		BatchHlodBuildReport rep;
		const double cellSize = std::max(1.0, options.CellSize);

		// Assign each eligible entity to EXACTLY ONE cell cluster by its bounds center (cross-cell object -> single owner!).
		std::unordered_map<uint64_t, std::vector<const HlodSourceMeshEntry*>> cellGroups;
		std::unordered_map<uint64_t, glm::ivec2> keyToCoord;
		for (const auto& entry : entries)
		{
			if (!IsEligibleForHlod(entry))
			{
				rep.ExcludedEntities++;
				continue;
			}
			const glm::vec3 center = (entry.BoundsMin + entry.BoundsMax) * 0.5f;
			const int32_t cx = static_cast<int32_t>(std::floor(static_cast<double>(center.x) / cellSize));
			const int32_t cz = static_cast<int32_t>(std::floor(static_cast<double>(center.z) / cellSize));
			const uint64_t key = PackCellKey(cx, cz);
			cellGroups[key].push_back(&entry);
			keyToCoord[key] = { cx, cz };
		}

		for (auto& [key, list] : cellGroups)
		{
			if (cancelCheck && cancelCheck())
			{
				rep.Canceled = true;
				rep.Succeeded = false;
				return rep;
			}
			// Sort deterministically by EntityId for stable incremental hashing.
			std::sort(list.begin(), list.end(), [](const HlodSourceMeshEntry* a, const HlodSourceMeshEntry* b) {
				return static_cast<uint64_t>(a->EntityId) < static_cast<uint64_t>(b->EntityId);
			});

			uint64_t h = HashMix64(options.AlgorithmVersion);
			auto mix = [&](uint64_t value) { h = HashMix64(h ^ value); };
			mix(options.TargetTrianglesPerCluster);
			mix(std::bit_cast<uint64_t>(cellSize));
			mix(MESHOPTIMIZER_VERSION);
			glm::vec3 bMin(1e30f), bMax(-1e30f);
			uint32_t srcTris = 0;
			for (const auto* e : list)
			{
				h = HashMix64(h ^ static_cast<uint64_t>(e->EntityId));
				h = HashMix64(h ^ static_cast<uint64_t>(e->MeshHandle));
				h = HashMix64(h ^ static_cast<uint64_t>(e->MaterialHandle));
				// Hash the OBJ inputs explicitly. Vertex padding and GPU state are not stable.
				mix(e->PrimitiveType);
				mix(e->TriangleCount);
				mix(e->WorldVertices.size());
				for (const auto& v : e->WorldVertices)
				{
					for (int axis = 0; axis < 3; ++axis) mix(std::bit_cast<uint32_t>(v.Position[axis]));
					for (int axis = 0; axis < 3; ++axis) mix(std::bit_cast<uint32_t>(v.Normal[axis]));
					for (int axis = 0; axis < 2; ++axis) mix(std::bit_cast<uint32_t>(v.TexCoord[axis]));
				}
				mix(e->Indices.size());
				for (auto index : e->Indices) mix(index);
				const auto* mf = &e->WorldTransform[0][0];
				for (int i = 0; i < 16; ++i)
				{
					uint32_t bits = 0;
					std::memcpy(&bits, mf + i, sizeof(uint32_t));
					h = HashMix64(h ^ bits);
				}
				bMin = glm::min(bMin, e->BoundsMin);
				bMax = glm::max(bMax, e->BoundsMax);
				srcTris += e->TriangleCount;
			}

			const glm::ivec2 coord = keyToCoord[key];
			const uint64_t clusterKey = MakeClusterKey(coord.x, coord.y, 0);
			HlodClusterResult built;
			built.CellX = coord.x;
			built.CellZ = coord.y;
			built.ClusterIndex = 0;
			built.InputHash = h;
			built.Rebuilt = true;
			built.ReusedFromCache = false;
			built.ClusterOrigin = (bMin + bMax) * 0.5f;
			built.BoundsMin = bMin;
			built.BoundsMax = bMax;
			built.SourceTriangleCount = srcTris;
			built.ProxyTriangleCount = std::min(srcTris, std::max<uint32_t>(12, options.TargetTrianglesPerCluster));
			for (const auto* e : list)
				built.SourceEntities.push_back(e->EntityId);
			// The CLI persists only the hash. Always reconstruct membership and bounds
			// so a missing file can be regenerated from the real source geometry.
			if (options.Incremental && previousByClusterKey)
			{
				auto prevIt = previousByClusterKey->find(clusterKey);
				if (prevIt != previousByClusterKey->end() && prevIt->second.InputHash == h)
				{
					built.Rebuilt = false;
					built.ReusedFromCache = true;
					if (prevIt->second.ProxyTriangleCount)
						built.ProxyTriangleCount = prevIt->second.ProxyTriangleCount;
					built.ExportedObjPath = prevIt->second.ExportedObjPath;
				}
			}
			if (built.Rebuilt) ++rep.ClustersRebuilt;
			else ++rep.ClustersReused;
			rep.Clusters.push_back(std::move(built));
		}

		rep.Succeeded = true;
		return rep;
	}

	uint32_t BatchHlodBuilder::CollectEntriesFromScene(Scene& scene, std::vector<HlodSourceMeshEntry>& outEntries,
		std::string* outError)
	{
		if (outError) outError->clear();
		uint32_t added = 0;
		auto& registry = scene.GetRegistry();
		auto& assets = AssetManager::Get();
		auto view = registry.view<ID, Transform, MeshComponent>();
		for (auto raw : view)
		{
			Entity entity(raw, &scene);
			const auto& mc = view.get<MeshComponent>(raw);
			if (!mc.Enabled || !scene.IsActiveInHierarchy(entity))
				continue;

			HlodSourceMeshEntry entry;
			entry.EntityId = view.get<ID>(raw).id;
			entry.MeshHandle = mc.MeshHandle;
			entry.MaterialHandle = !mc.MaterialSlots.empty() ? mc.MaterialSlots[0] : AssetHandle(0);
			entry.PrimitiveType = mc.PrimitiveType;
			entry.WorldTransform = scene.GetRuntimeRenderTransform(entry.EntityId);
			entry.IsSkinned = entity.HasComponent<Animator3DComponent>() || entity.HasComponent<AnimatorComponent>();
			entry.IsInteractableOrDynamic = entity.HasComponent<CSharpScripts>() || (entity.HasComponent<Rigidbody3D>() && entity.ReadComponent<Rigidbody3D>().Type != Rigidbody3D::BodyType::Static)
				|| entity.HasComponent<VehicleComponent>()
				|| entity.HasComponent<RagdollComponent>()
				|| entity.HasComponent<ClothComponent>()
				|| entity.HasComponent<SoftBodyComponent>();
			entry.IsTransparent = mc.Color.a < 0.99f;
			entry.IsStatic = !entry.IsInteractableOrDynamic && !entry.IsSkinned;

			Ref<Mesh> mesh = mc.MeshAsset;
			Ref<Model> model = mc.Model;
			if (!mesh && !model && static_cast<uint64_t>(mc.MeshHandle) != 0)
				assets.ResolveSharedMeshResource(mc.MeshHandle, mesh, model, true);
			if (!mesh && !model && mc.PrimitiveType > 0 && uint64_t(mc.MeshHandle) == 0)
			{
				mesh = Mesh::GetSharedPrimitive(static_cast<MeshPrimitive>(mc.PrimitiveType));
				if (static_cast<uint64_t>(entry.MeshHandle) == 0)
					entry.MeshHandle = AssetHandle(0xFFFF000000000000ULL | static_cast<uint64_t>(mc.PrimitiveType));
			}

			glm::vec3 bMin(1e30f), bMax(-1e30f);
			bool hasVerts = false;
			const glm::mat3 normMat = glm::mat3(glm::transpose(glm::inverse(entry.WorldTransform)));
			auto appendMesh = [&](const Mesh& m) {
				const auto& verts = m.GetVertices();
				const auto& inds = m.GetTriangleIndices();
				if (!verts || verts->empty() || inds.size() < 3) return;
				const uint32_t base = static_cast<uint32_t>(entry.WorldVertices.size());
				entry.WorldVertices.reserve(entry.WorldVertices.size() + verts->size());
				for (const auto& v : *verts)
				{
					Vertex wv = v;
					wv.Position = glm::vec3(entry.WorldTransform * glm::vec4(v.Position, 1.0f));
					const glm::vec3 n = normMat * v.Normal;
					wv.Normal = glm::dot(n, n) > 1e-8f ? glm::normalize(n) : glm::vec3(0.0f, 1.0f, 0.0f);
					bMin = glm::min(bMin, wv.Position);
					bMax = glm::max(bMax, wv.Position);
					hasVerts = true;
					entry.WorldVertices.push_back(wv);
				}
				entry.Indices.reserve(entry.Indices.size() + inds.size());
				for (uint32_t idx : inds)
					entry.Indices.push_back(base + idx);
			};

			if (model)
			{
				if (!model->GetSkeleton().Bones.empty()) entry.IsSkinned = true;
				for (const auto& part : model->GetSubmeshes())
					if (part.Mesh) appendMesh(*part.Mesh);
			}
			else if (mesh)
			{
				appendMesh(*mesh);
			}

			if (!hasVerts || entry.Indices.size() < 3)
			{
				if (outError && IsEligibleForHlod(entry))
					*outError = "Unresolved HLOD mesh " + std::to_string(uint64_t(entry.MeshHandle))
						+ " for entity " + std::to_string(uint64_t(entry.EntityId));
				continue;
			}
			entry.BoundsMin = bMin;
			entry.BoundsMax = bMax;
			entry.TriangleCount = static_cast<uint32_t>(entry.Indices.size() / 3);
			outEntries.push_back(std::move(entry));
			++added;
		}
		// One source per instance so fields spanning partition boundaries are split correctly.
		// Use CPU primitive geometry so command-line bakes work without a rendering context.
		auto foliage=registry.view<ID,Transform,FoliageComponent>();
		for (auto raw:foliage)
		{
			Entity entity(raw,&scene);
			auto& fc=foliage.get<FoliageComponent>(raw);
			if (!fc.Enabled || fc.Color.a<.99f || !scene.IsActiveInHierarchy(entity) ||
				entity.HasComponent<CSharpScripts>() || entity.HasComponent<Rigidbody3D>()) continue;
			fc.EnsureInstancesDecoded();
			if (fc.Instances.empty()) continue;
			std::vector<Vertex> vertices;
			std::vector<uint32_t> indices;
			AssetHandle meshID=fc.MeshHandle;
			if (!uint64_t(meshID))
			{
				if (!Mesh::GeneratePrimitive(static_cast<MeshPrimitive>(fc.PrimitiveType),vertices,indices)) continue;
				meshID=AssetHandle(0xFFFF000000000000ULL|uint64_t(fc.PrimitiveType));
			}
			else
			{
				Ref<Mesh> mesh;
				Ref<Model> model;
				assets.ResolveSharedMeshResource(meshID,mesh,model,true);
				auto append=[&](const Ref<Mesh>& part) {
					if (!part || !part->GetVertices()) return;
					uint32_t offset=uint32_t(vertices.size());
					for (auto i:part->GetTriangleIndices()) indices.push_back(offset+i);
					auto& src=*part->GetVertices();
					vertices.insert(vertices.end(),src.begin(),src.end());
				};
				if (model && model->GetSkeleton().Bones.empty())
					for (auto& part:model->GetSubmeshes()) append(part.Mesh);
				else if (!model) append(mesh);
			}
			if (indices.empty() || vertices.empty()) {
				if (outError) *outError="Unresolved foliage mesh";
				continue;
			}
			// Simplify the prototype once, before replicating it across a dense field.
			if (indices.size()>96) {
				std::vector<uint32_t> lod(indices.size());
				size_t n=meshopt_simplify(lod.data(),indices.data(),indices.size(),&vertices[0].Position.x,
					vertices.size(),sizeof(Vertex),96,.1f);
				if (n>=3) { lod.resize(n); indices.swap(lod); }
			}
			std::vector<uint32_t> remap(vertices.size(),UINT32_MAX);
			std::vector<Vertex> compact;
			for (auto& index:indices) {
				auto& mapped=remap[index];
				if (mapped==UINT32_MAX) {
					mapped=uint32_t(compact.size());
					compact.push_back(vertices[index]);
				}
				index=mapped;
			}
			vertices.swap(compact);
			auto parent=scene.GetRuntimeRenderTransform(entity.GetUUID());
			for (size_t i=0;i<fc.Instances.size();++i)
			{
				const auto& inst=fc.Instances[i];
				float c=std::cos(inst.Yaw)*inst.Scale, s=std::sin(inst.Yaw)*inst.Scale;
				glm::mat4 local({c,0,-s,0},{0,inst.Scale,0,0},{s,0,c,0},{inst.Position,1});
				HlodSourceMeshEntry entry;
				entry.EntityId=UUID(HashMix64(uint64_t(entity.GetUUID())^HashMix64(i+1)));
				entry.MeshHandle=meshID;
				entry.MaterialHandle=fc.MaterialHandle;
				entry.PrimitiveType=fc.PrimitiveType;
				entry.WorldTransform=parent*local;
				if (std::abs(glm::determinant(glm::mat3(entry.WorldTransform)))<1e-10f) continue;
				auto normals=glm::transpose(glm::inverse(glm::mat3(entry.WorldTransform)));
				entry.BoundsMin=glm::vec3(1e30f);
				entry.BoundsMax=glm::vec3(-1e30f);
				entry.WorldVertices=vertices;
				for(auto& v:entry.WorldVertices) {
					v.Position=glm::vec3(entry.WorldTransform*glm::vec4(v.Position,1));
					auto normal=normals*v.Normal;
					v.Normal=glm::dot(normal,normal)>1e-8f ? glm::normalize(normal) : glm::vec3(0,1,0);
					entry.BoundsMin=glm::min(entry.BoundsMin,v.Position);
					entry.BoundsMax=glm::max(entry.BoundsMax,v.Position);
				}
				entry.Indices=indices;
				entry.TriangleCount=uint32_t(indices.size()/3);
				outEntries.push_back(std::move(entry));
				++added;
			}
		}
		return added;
	}

	BatchHlodBuildReport BatchHlodBuilder::BuildAndExportProxies(
		const std::vector<HlodSourceMeshEntry>& entries,
		const BatchHlodBuildOptions& options,
		const std::filesystem::path& outputDirectory,
		const std::unordered_map<uint64_t, HlodClusterResult>* previousByClusterKey,
		const std::function<bool()>& cancelCheck)
	{
		BatchHlodBuildReport report = Build(entries, options, previousByClusterKey, cancelCheck);
		if (!report.Succeeded || report.Clusters.empty())
			return report;

		std::error_code ec;
		std::filesystem::create_directories(outputDirectory, ec);
		if (ec)
		{
			report.Succeeded = false;
			report.Error = "Failed to create HLOD output directory: " + ec.message();
			return report;
		}

		std::unordered_map<uint64_t, const HlodSourceMeshEntry*> byEntity;
		byEntity.reserve(entries.size());
		for (const auto& e : entries)
			if (IsEligibleForHlod(e) && !byEntity.emplace(uint64_t(e.EntityId), &e).second)
			{
				report.Succeeded = false;
				report.Error = "Duplicate HLOD source entity " + std::to_string(uint64_t(e.EntityId));
				return report;
			}

		for (auto& cluster : report.Clusters)
		{
			const std::filesystem::path objPath = outputDirectory /
				("hlod_" + std::to_string(cluster.CellX) + "_" + std::to_string(cluster.CellZ) + ".obj");
			cluster.ExportedObjPath = objPath.string();
			if (cluster.ReusedFromCache)
			{
				if (std::filesystem::is_regular_file(objPath, ec) && std::filesystem::file_size(objPath, ec) > 0 && !ec)
					continue;
				cluster.ReusedFromCache = false;
				cluster.Rebuilt = true;
				--report.ClustersReused;
				++report.ClustersRebuilt;
			}

			std::vector<Vertex> mergedVerts;
			std::vector<uint32_t> mergedIndices;
			for (UUID id : cluster.SourceEntities)
			{
				auto it = byEntity.find(static_cast<uint64_t>(id));
				if (it == byEntity.end() || it->second->WorldVertices.empty() || it->second->Indices.empty()
					|| it->second->Indices.size() % 3 || std::any_of(it->second->Indices.begin(), it->second->Indices.end(),
						[&](uint32_t i) { return i >= it->second->WorldVertices.size(); }))
				{
					report.Succeeded = false;
					report.Error = "Missing or invalid HLOD geometry for entity " + std::to_string(uint64_t(id));
					return report;
				}
				const auto* e = it->second;
				const uint32_t base = static_cast<uint32_t>(mergedVerts.size());
				mergedVerts.reserve(mergedVerts.size() + e->WorldVertices.size());
				for (const auto& v : e->WorldVertices)
				{
					Vertex local = v;
					local.Position -= cluster.ClusterOrigin;
					mergedVerts.push_back(local);
				}
				mergedIndices.reserve(mergedIndices.size() + e->Indices.size());
				for (uint32_t idx : e->Indices)
					mergedIndices.push_back(base + idx);
			}

			{
				const size_t targetIdx = std::max<size_t>(12u, size_t(options.TargetTrianglesPerCluster) * 3u);
				if (mergedIndices.size() > targetIdx)
				{
					std::vector<uint32_t> simplified(mergedIndices.size());
					const size_t reduced = meshopt_simplify(
						simplified.data(), mergedIndices.data(), mergedIndices.size(),
						&mergedVerts[0].Position.x, mergedVerts.size(), sizeof(Vertex),
						targetIdx, 0.15f);
					if (reduced >= 12 && reduced <= targetIdx * 2)
					{
						simplified.resize(reduced);
						mergedIndices.swap(simplified);
					}
				}
			}

			cluster.ProxyTriangleCount = static_cast<uint32_t>(mergedIndices.size() / 3);

			std::ostringstream out;
			out.imbue(std::locale::classic());
			out << std::setprecision(7);
			out << "# TomCat HLOD Cell (" << cluster.CellX << ", " << cluster.CellZ << ")\n";
			for (const auto& v : mergedVerts)
			{
				out << "v " << v.Position.x << ' ' << v.Position.y << ' ' << v.Position.z << '\n'
					<< "vn " << v.Normal.x << ' ' << v.Normal.y << ' ' << v.Normal.z << '\n'
					<< "vt " << v.TexCoord.x << ' ' << v.TexCoord.y << '\n';
			}
			for (size_t i = 0; i + 2 < mergedIndices.size(); i += 3)
			{
				const uint32_t a = mergedIndices[i + 0] + 1;
				const uint32_t b = mergedIndices[i + 1] + 1;
				const uint32_t c = mergedIndices[i + 2] + 1;
				out << "f " << a << '/' << a << '/' << a << ' '
					<< b << '/' << b << '/' << b << ' '
					<< c << '/' << c << '/' << c << '\n';
			}

			std::string error;
			if (!FileSystem::WriteFileAtomically(objPath, out.str(), error))
			{
				report.Succeeded = false;
				report.Error = "Failed to write HLOD proxy OBJ: " + objPath.string() + " " + error;
				return report;
			}
		}

		return report;
	}

	HlodSwapDecision BatchHlodBuilder::EvaluateSwap(
		bool wantProxyDistance, bool proxyDrawableReady, bool sourcesDrawableReady)
	{
		if (wantProxyDistance)
		{
			// Only suppress sources once proxy is drawable; otherwise keep sources to avoid blank pop!
			if (proxyDrawableReady) return { true, false };
			return { false, sourcesDrawableReady };
		}
		else
		{
			// Only drop proxy once detailed sources are ready; otherwise keep proxy to avoid gap!
			if (sourcesDrawableReady) return { false, true };
			return { proxyDrawableReady, false };
		}
	}

} // namespace TomCat
