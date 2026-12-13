#pragma once

#include "TomCat/Lighting/LightmapBaker.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <future>
#include <mutex>
#include <string>
#include <vector>

namespace TomCat {

	// Flattened BVH node layout shared between CPU reference and Vulkan Compute lightmapper.
	struct FlattenedBvhNode
	{
		glm::vec3 BoundsMin{ 0.0f };
		uint32_t LeftFirst = 0; // child index if Count==0, else first triangle index
		glm::vec3 BoundsMax{ 0.0f };
		uint32_t TriCount = 0;
	};

	struct FlattenedBvh
	{
		std::vector<FlattenedBvhNode> Nodes;
		std::vector<uint32_t> TriangleIndices;
		uint64_t GeometryCacheKey = 0;
	};

	struct GpuLightmapperConfig
	{
		uint32_t TileSize = 64;
		uint32_t MaxInFlightTiles = 4;
		uint32_t MaxVramBudgetMB = 256;
		uint32_t MaxTileRetries = 2;
		bool AllowCpuFallback = true;
	};

	struct GpuBakeDiagnostics
	{
		bool UsedGpuCompute = false;
		bool FellBackToCpu = false;
		std::string BackendReason;
		uint32_t BvhNodeCount = 0;
		uint32_t TotalTiles = 0;
		uint32_t FailedTilesRetried = 0;
		uint32_t NanTexelsFixed = 0;
		uint64_t CacheKey = 0;
		double TotalMs = 0.0;
	};

	class GpuLightmapper
	{
	public:
		static FlattenedBvh BuildFlattenedBvh(const BakeSceneSnapshot& snapshot);

		static uint64_t ComputeBakeCacheKey(
			const BakeSceneSnapshot& snapshot,
			const LightmapBakeSettings& settings,
			uint32_t algorithmVersion = 1);

		// Executes chunked GPU compute bake (or falls back deterministically to CPU if Vulkan compute
		// or VRAM budget is unavailable), reusing the exact same snapshot, charts, and seed.
		static LightmapBakeResult Bake(
			const BakeSceneSnapshot& snapshot,
			const LightmapBakeSettings& settings,
			const GpuLightmapperConfig& gpuConfig,
			GpuBakeDiagnostics* outDiagnostics = nullptr,
			LightmapBaker::ProgressCallback progress = nullptr,
			const std::atomic<bool>* cancelFlag = nullptr);

		// Computes normalized RMSE across all valid texels between CPU and GPU linear HDR results.
		static double ComputeNormalizedRmse(
			const LightmapBakeResult& referenceCpu,
			const LightmapBakeResult& candidate,
			uint32_t* outValidTexels = nullptr,
			uint32_t* outNanCount = nullptr);
	};

	// Non-blocking background Lightmap bake job for Editor Lighting & GI panel.
	// Captures read-only snapshot + scene version; main thread applies ONLY if version still matches.
	class AsyncLightmapBakeJob
	{
	public:
		~AsyncLightmapBakeJob();

		bool Start(
			Scene& scene,
			uint64_t sceneVersion,
			const LightmapBakeSettings& settings,
			bool useGpu,
			bool incremental,
			const LightmapBakeResult* previousResult = nullptr);

		void RequestCancel();
		bool IsRunning() const { return m_Running.load(); }
		float GetProgress() const { return m_Progress.load(); }
		std::string GetStage() const;

		// Polls completion on main thread. Returns true once finished; populates outResult.
		bool PollCompleted(uint64_t currentSceneVersion, LightmapBakeResult& outResult,
			bool& outVersionMatched, GpuBakeDiagnostics* outGpuDiag = nullptr);

	private:
		std::atomic<bool> m_Running{ false };
		std::atomic<bool> m_CancelRequested{ false };
		std::atomic<float> m_Progress{ 0.0f };
		mutable std::mutex m_StageMutex;
		std::string m_Stage;
		uint64_t m_CapturedSceneVersion = 0;
		GpuBakeDiagnostics m_LastDiag;
		std::future<LightmapBakeResult> m_Future;
	};

	// Delivery helper for Cook / Player auto-restore: saves & reloads `.tclm` bundle cleanly.
	struct LightmapDeliveryBundle
	{
		static std::filesystem::path GetDefaultBundlePath(const std::filesystem::path& scenePath);
		static bool RestoreForScene(Scene& scene, const std::filesystem::path& bundlePath,
			std::string* outError = nullptr, bool uploadGpuTextures = true);
	};

} // namespace TomCat
