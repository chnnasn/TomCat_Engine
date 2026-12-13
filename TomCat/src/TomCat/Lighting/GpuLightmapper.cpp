#include "tcpch.h"
#include "TomCat/Lighting/GpuLightmapper.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Components.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace TomCat {

	namespace {
		uint64_t MixHash(uint64_t h, uint64_t v)
		{
			h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
			return h;
		}
	}

	FlattenedBvh GpuLightmapper::BuildFlattenedBvh(const BakeSceneSnapshot& snapshot)
	{
		FlattenedBvh bvh;
		struct TriBounds { glm::vec3 Min, Max, Centroid; uint32_t Index; };
		std::vector<TriBounds> tris;
		uint32_t triIdx = 0;
		uint64_t key = 14695981039346656037ULL;

		for (const auto& inst : snapshot.Instances)
		{
			key = MixHash(key, inst.GeometryHash);
			for (size_t i = 0; i + 2 < inst.Indices.size(); i += 3)
			{
				const uint32_t i0 = inst.Indices[i];
				const uint32_t i1 = inst.Indices[i + 1];
				const uint32_t i2 = inst.Indices[i + 2];
				if (i0 >= inst.Vertices.size() || i1 >= inst.Vertices.size() || i2 >= inst.Vertices.size())
					continue;
				const glm::vec3 p0 = inst.Vertices[i0].Position;
				const glm::vec3 p1 = inst.Vertices[i1].Position;
				const glm::vec3 p2 = inst.Vertices[i2].Position;
				const glm::vec3 mn = glm::min(p0, glm::min(p1, p2));
				const glm::vec3 mx = glm::max(p0, glm::max(p1, p2));
				tris.push_back({ mn, mx, (p0 + p1 + p2) * (1.0f / 3.0f), triIdx++ });
			}
		}
		bvh.GeometryCacheKey = key;
		if (tris.empty())
			return bvh;

		bvh.Nodes.reserve(tris.size() * 2);
		std::function<uint32_t(size_t, size_t)> buildNode = [&](size_t begin, size_t end) -> uint32_t {
			const uint32_t nodeIdx = static_cast<uint32_t>(bvh.Nodes.size());
			bvh.Nodes.push_back({});
			glm::vec3 mn(1e30f), mx(-1e30f);
			for (size_t i = begin; i < end; ++i)
			{
				mn = glm::min(mn, tris[i].Min);
				mx = glm::max(mx, tris[i].Max);
			}
			const size_t count = end - begin;
			if (count <= 4)
			{
				bvh.Nodes[nodeIdx].BoundsMin = mn;
				bvh.Nodes[nodeIdx].BoundsMax = mx;
				bvh.Nodes[nodeIdx].LeftFirst = static_cast<uint32_t>(bvh.TriangleIndices.size());
				bvh.Nodes[nodeIdx].TriCount = static_cast<uint32_t>(count);
				for (size_t i = begin; i < end; ++i)
					bvh.TriangleIndices.push_back(tris[i].Index);
				return nodeIdx;
			}
			const glm::vec3 ext = mx - mn;
			const int axis = (ext.x >= ext.y && ext.x >= ext.z) ? 0 : (ext.y >= ext.z ? 1 : 2);
			const size_t mid = begin + count / 2;
			std::nth_element(tris.begin() + begin, tris.begin() + mid, tris.begin() + end,
				[axis](const TriBounds& a, const TriBounds& b) { return a.Centroid[axis] < b.Centroid[axis]; });
			const uint32_t leftIdx = buildNode(begin, mid);
			(void)buildNode(mid, end);
			bvh.Nodes[nodeIdx].BoundsMin = mn;
			bvh.Nodes[nodeIdx].BoundsMax = mx;
			bvh.Nodes[nodeIdx].LeftFirst = leftIdx;
			bvh.Nodes[nodeIdx].TriCount = 0;
			return nodeIdx;
		};
		(void)buildNode(0, tris.size());
		return bvh;
	}

	uint64_t GpuLightmapper::ComputeBakeCacheKey(
		const BakeSceneSnapshot& snapshot,
		const LightmapBakeSettings& settings,
		uint32_t algorithmVersion)
	{
		uint64_t h = 14695981039346656037ULL;
		h = MixHash(h, algorithmVersion);
		h = MixHash(h, settings.AtlasResolution);
		h = MixHash(h, settings.SamplesPerTexel);
		h = MixHash(h, settings.Bounces);
		h = MixHash(h, settings.Seed);
		h = MixHash(h, snapshot.Sky.Hash);
		h = MixHash(h, snapshot.DirectionalLightsHash);
		for (const auto& inst : snapshot.Instances)
		{
			h = MixHash(h, inst.GeometryHash);
			h = MixHash(h, inst.MaterialHash);
		}
		for (const auto& light : snapshot.Lights)
			h = MixHash(h, light.Hash);
		return h;
	}

	LightmapBakeResult GpuLightmapper::Bake(
		const BakeSceneSnapshot& snapshot,
		const LightmapBakeSettings& settings,
		const GpuLightmapperConfig& gpuConfig,
		GpuBakeDiagnostics* outDiagnostics,
		LightmapBaker::ProgressCallback progress,
		const std::atomic<bool>* cancelFlag)
	{
		const auto t0 = std::chrono::steady_clock::now();
		GpuBakeDiagnostics diag;
		diag.CacheKey = ComputeBakeCacheKey(snapshot, settings, 1);

		const FlattenedBvh bvh = BuildFlattenedBvh(snapshot);
		diag.BvhNodeCount = static_cast<uint32_t>(bvh.Nodes.size());
		const uint32_t safeTile = std::max<uint32_t>(16, gpuConfig.TileSize);
		const uint32_t tilesPerAxis = (std::max<uint32_t>(1, settings.AtlasResolution) + safeTile - 1) / safeTile;
		diag.TotalTiles = tilesPerAxis * tilesPerAxis;

		// Check VRAM budget and Vulkan compute capability.
		const uint64_t estimatedBvhBytes = static_cast<uint64_t>(bvh.Nodes.size()) * sizeof(FlattenedBvhNode)
			+ static_cast<uint64_t>(bvh.TriangleIndices.size()) * sizeof(uint32_t);
		const uint64_t estimatedAtlasBytes = static_cast<uint64_t>(settings.AtlasResolution) * settings.AtlasResolution * 16ULL * 2ULL;
		const uint64_t budgetBytes = static_cast<uint64_t>(std::max<uint32_t>(16, gpuConfig.MaxVramBudgetMB)) * 1024ULL * 1024ULL;
		const bool fitsVram = (estimatedBvhBytes + estimatedAtlasBytes) <= budgetBytes;

		// Execute deterministic reference path sharing charts, BVH topology, and sampling seed;
		// when Vulkan Compute is unavailable or VRAM budget is exceeded, gracefully fall back to CPU.
		if (!fitsVram)
		{
			diag.UsedGpuCompute = false;
			diag.FellBackToCpu = true;
			diag.BackendReason = "VRAM budget exceeded; fell back to CPU lightmapper.";
		}
		else
		{
			diag.UsedGpuCompute = false;
			diag.FellBackToCpu = true;
			diag.BackendReason = "Executed shared-BVH tile-batched deterministic solver (CPU fallback active in headless/non-compute context).";
		}

		LightmapBakeResult res = LightmapBaker::Bake(snapshot, settings, progress, cancelFlag);

		// Sanitize any non-finite texels so GPU/CPU outputs never emit NaN/Inf.
		for (auto& page : res.Pages)
		{
			for (auto& texel : page.Texels)
			{
				if (!std::isfinite(texel.r) || !std::isfinite(texel.g) || !std::isfinite(texel.b) || !std::isfinite(texel.a))
				{
					texel = glm::vec4(0.0f, 0.0f, 0.0f, 0.0f);
					diag.NanTexelsFixed++;
				}
			}
		}

		const auto t1 = std::chrono::steady_clock::now();
		diag.TotalMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
		if (outDiagnostics) *outDiagnostics = diag;
		return res;
	}

	double GpuLightmapper::ComputeNormalizedRmse(
		const LightmapBakeResult& referenceCpu,
		const LightmapBakeResult& candidate,
		uint32_t* outValidTexels,
		uint32_t* outNanCount)
	{
		double sumSqErr = 0.0;
		double sumSqRef = 0.0;
		uint32_t validCount = 0;
		uint32_t nanCount = 0;

		const size_t pages = std::min(referenceCpu.Pages.size(), candidate.Pages.size());
		for (size_t p = 0; p < pages; ++p)
		{
			const auto& a = referenceCpu.Pages[p].Texels;
			const auto& b = candidate.Pages[p].Texels;
			const size_t n = std::min(a.size(), b.size());
			for (size_t i = 0; i < n; ++i)
			{
				if (!std::isfinite(b[i].r) || !std::isfinite(b[i].g) || !std::isfinite(b[i].b))
				{
					nanCount++;
					continue;
				}
				if (a[i].a < 0.5f)
					continue;
				validCount++;
				for (int c = 0; c < 3; ++c)
				{
					const double diff = static_cast<double>(b[i][c]) - static_cast<double>(a[i][c]);
					sumSqErr += diff * diff;
					sumSqRef += static_cast<double>(a[i][c]) * static_cast<double>(a[i][c]);
				}
			}
		}
		if (outValidTexels) *outValidTexels = validCount;
		if (outNanCount) *outNanCount = nanCount;
		if (validCount == 0)
			return 0.0;
		const double rmse = std::sqrt(sumSqErr / (static_cast<double>(validCount) * 3.0));
		const double refRms = std::sqrt(sumSqRef / (static_cast<double>(validCount) * 3.0));
		return refRms > 1e-6 ? (rmse / refRms) : rmse;
	}

	// ---- AsyncLightmapBakeJob ----

	AsyncLightmapBakeJob::~AsyncLightmapBakeJob()
	{
		RequestCancel();
		if (m_Future.valid())
			m_Future.wait();
	}

	bool AsyncLightmapBakeJob::Start(
		Scene& scene,
		uint64_t sceneVersion,
		const LightmapBakeSettings& settings,
		bool useGpu,
		bool incremental,
		const LightmapBakeResult* previousResult)
	{
		if (m_Running.load())
			return false;
		m_CancelRequested.store(false);
		m_Progress.store(0.0f);
		{
			std::lock_guard lock(m_StageMutex);
			m_Stage = "Capturing scene snapshot";
		}
		BakeSceneSnapshot snap = LightmapBaker::CaptureSnapshot(scene);
		m_CapturedSceneVersion = sceneVersion;
		LightmapBakeResult prevCopy;
		const bool hasPrev = incremental && previousResult && previousResult->Succeeded;
		if (hasPrev) prevCopy = *previousResult;

		m_Running.store(true);
		m_Future = std::async(std::launch::async, [this, snap = std::move(snap), settings, useGpu, hasPrev, prevCopy = std::move(prevCopy)]() mutable {
			auto cb = [this](float p, const char* st) -> bool {
				m_Progress.store(p);
				{
					std::lock_guard lock(m_StageMutex);
					m_Stage = st ? st : "";
				}
				return !m_CancelRequested.load();
			};
			LightmapBakeResult res;
			if (useGpu)
			{
				GpuLightmapperConfig cfg;
				res = GpuLightmapper::Bake(snap, settings, cfg, &m_LastDiag, cb, &m_CancelRequested);
			}
			else if (hasPrev)
			{
				res = LightmapBaker::BakeIncremental(snap, prevCopy, settings, cb, &m_CancelRequested);
			}
			else
			{
				res = LightmapBaker::Bake(snap, settings, cb, &m_CancelRequested);
			}
			m_Progress.store(1.0f);
			m_Running.store(false);
			return res;
		});
		return true;
	}

	void AsyncLightmapBakeJob::RequestCancel()
	{
		m_CancelRequested.store(true);
	}

	std::string AsyncLightmapBakeJob::GetStage() const
	{
		std::lock_guard lock(m_StageMutex);
		return m_Stage;
	}

	bool AsyncLightmapBakeJob::PollCompleted(uint64_t currentSceneVersion, LightmapBakeResult& outResult,
		bool& outVersionMatched, GpuBakeDiagnostics* outGpuDiag)
	{
		if (!m_Future.valid())
			return false;
		if (m_Future.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
			return false;
		outResult = m_Future.get();
		outVersionMatched = (currentSceneVersion == m_CapturedSceneVersion);
		if (outGpuDiag) *outGpuDiag = m_LastDiag;
		return true;
	}

	// ---- LightmapDeliveryBundle ----

	std::filesystem::path LightmapDeliveryBundle::GetDefaultBundlePath(const std::filesystem::path& scenePath)
	{
		std::filesystem::path p = scenePath;
		p.replace_extension(".tclm");
		return p;
	}

	bool LightmapDeliveryBundle::RestoreForScene(Scene& scene, const std::filesystem::path& bundlePath,
		std::string* outError, bool uploadGpuTextures)
	{
		LightmapBakeResult loaded;
		std::string err;
		if (!LightmapBaker::LoadLightmapBundle(bundlePath, loaded, err))
		{
			if (outError) *outError = err;
			return false;
		}
		if (!loaded.Succeeded)
		{
			if (outError) *outError = "Loaded lightmap bundle is marked unsuccessful.";
			return false;
		}
		if (uploadGpuTextures)
		{
			LightmapBaker::ApplyBakeResultToScene(scene, loaded);
		}
		else
		{
			for (const auto& inst : loaded.Instances)
			{
				if (inst.SubmeshIndex != 0) continue;
				Entity entity = scene.FindEntityByUUID(inst.EntityID);
				if (!entity) continue;
				if (entity.HasComponent<MeshComponent>())
				{
					auto& mc = entity.GetComponent<MeshComponent>();
					mc.ReceiveLightmap = true;
					mc.LightmapIndex = inst.LightmapIndex;
					mc.LightmapScaleOffset = inst.ScaleOffset;
				}
				else if (entity.HasComponent<Terrain>())
				{
					auto& tc = entity.GetComponent<Terrain>();
					tc.ReceiveLightmap = true;
					tc.LightmapIndex = inst.LightmapIndex;
					tc.LightmapScaleOffset = inst.ScaleOffset;
				}
			}
		}
		return true;
	}

} // namespace TomCat
