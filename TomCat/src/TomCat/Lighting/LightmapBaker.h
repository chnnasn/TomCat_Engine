#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Renderer/Texture.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace TomCat {

	class Scene;

	// L2 Spherical Harmonics irradiance representation (9 RGB coefficients).
	// Coefficients are stored already convolved with the cosine lobe and divided by PI
	// so Evaluate(normal) matches Renderer3D's u_Irradiance radiometric units.
	struct SH9
	{
		std::array<glm::vec3, 9> Coeffs{};

		void Clear()
		{
			Coeffs.fill(glm::vec3(0.0f));
		}

		// Evaluate diffuse irradiance/PI for a unit normal.
		glm::vec3 Evaluate(const glm::vec3& normal) const;

		// Project one radiance sample from direction `dir` with solid-angle weight `solidAngle`.
		void AccumulateRadiance(const glm::vec3& dir, const glm::vec3& radiance, float solidAngle);

		// Convert accumulated radiance SH coefficients into cosine-convolved irradiance/PI coefficients.
		void FinalizeIrradiance();

		static SH9 Lerp(const SH9& a, const SH9& b, float t);
	};

	struct LightmapBakeSettings
	{
		uint32_t AtlasResolution = 256;
		float TexelsPerUnit = 4.0f;
		uint32_t MinChartSize = 8;
		uint32_t ChartPadding = 2;
		uint32_t SamplesPerTexel = 32;
		uint32_t ProbeSamples = 128;
		uint32_t Bounces = 2;
		uint32_t Seed = 1337;
		float IndirectIntensity = 1.0f;
		float BounceInfluenceRadius = 25.0f;
		bool FilterAtlas = true;
		bool GenerateMipmaps = true;
		uint32_t ThreadCount = 0; // 0 = auto
	};

	struct BakeVertex
	{
		glm::vec3 Position{ 0.0f };
		glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
		glm::vec2 UV2{ 0.0f };
	};

	struct BakeInstance
	{
		UUID EntityID{ 0 };
		uint32_t SubmeshIndex = 0;
		bool ContributeGI = true;
		bool ReceiveLightmap = true;
		bool DoubleSided = false;
		glm::vec3 Albedo{ 1.0f };
		float Metallic = 0.0f;
		float Roughness = 0.5f;
		glm::vec3 Emission{ 0.0f };
		glm::vec3 BoundsMin{ 0.0f };
		glm::vec3 BoundsMax{ 0.0f };
		float SurfaceArea = 0.0f;
		uint64_t GeometryHash = 0;
		uint64_t MaterialHash = 0;
		std::vector<BakeVertex> Vertices;
		std::vector<uint32_t> Indices;
	};

	struct BakeLight
	{
		UUID EntityID{ 0 };
		int32_t Type = 0; // 0=Directional, 1=Point, 2=Spot
		glm::vec3 Position{ 0.0f };
		glm::vec3 Direction{ 0.0f, -1.0f, 0.0f };
		glm::vec3 Color{ 1.0f };
		float Intensity = 3.0f;
		float Range = 10.0f;
		float InnerCos = 0.94f;
		float OuterCos = 0.86f;
		bool CastShadows = true;
		uint64_t Hash = 0;
	};

	struct BakeSky
	{
		glm::vec3 SkyColor{ 0.3f, 0.5f, 0.8f };
		glm::vec3 GroundColor{ 0.08f, 0.07f, 0.06f };
		float Intensity = 1.0f;
		float AmbientIntensity = 0.3f;
		uint64_t Hash = 0;
	};

	struct BakeProbeVolume
	{
		UUID EntityID{ 0 };
		glm::mat4 LocalToWorld{ 1.0f };
		glm::mat4 WorldToLocal{ 1.0f };
		glm::vec3 Extents{ 10.0f, 5.0f, 10.0f };
		glm::ivec3 Resolution{ 4, 2, 4 };
		float BlendDistance = 1.0f;
		float Intensity = 1.0f;
		int32_t Priority = 0;
		glm::vec3 BoundsMin{ 0.0f };
		glm::vec3 BoundsMax{ 0.0f };
		uint64_t Hash = 0;
	};

	struct BakeSceneSnapshot
	{
		std::vector<BakeInstance> Instances;
		std::vector<BakeLight> Lights;
		BakeSky Sky;
		std::vector<BakeProbeVolume> ProbeVolumes;
		uint64_t DirectionalLightsHash = 0;
	};

	struct LightmapAtlasPage
	{
		uint32_t Width = 0;
		uint32_t Height = 0;
		// Linear HDR irradiance/PI in RGB, validity mask (0 or 1) in A.
		std::vector<glm::vec4> Texels;
		std::vector<std::vector<glm::vec4>> MipChain;
	};

	struct BakedInstanceMapping
	{
		UUID EntityID{ 0 };
		uint32_t SubmeshIndex = 0;
		int32_t LightmapIndex = -1;
		glm::vec4 ScaleOffset{ 1.0f, 1.0f, 0.0f, 0.0f };
		glm::vec3 BoundsMin{ 0.0f };
		glm::vec3 BoundsMax{ 0.0f };
		uint64_t GeometryHash = 0;
		uint64_t MaterialHash = 0;
		uint32_t RectX = 0, RectY = 0, RectW = 0, RectH = 0;
	};

	struct BakedProbeVolumeData
	{
		UUID EntityID{ 0 };
		glm::ivec3 Resolution{ 1, 1, 1 };
		glm::vec3 BoundsMin{ 0.0f };
		glm::vec3 BoundsMax{ 0.0f };
		uint64_t Hash = 0;
		std::vector<SH9> Probes;
	};

	struct LightmapBakeResult
	{
		bool Succeeded = false;
		bool Canceled = false;
		std::string Error;
		LightmapBakeSettings Settings;
		uint64_t SkyHash = 0;
		uint64_t DirectionalLightsHash = 0;
		std::vector<BakeLight> CachedLocalLights;
		std::vector<LightmapAtlasPage> Pages;
		std::vector<BakedInstanceMapping> Instances;
		std::vector<BakedProbeVolumeData> ProbeVolumes;

		uint32_t TotalInstances = 0;
		uint32_t RebakedInstances = 0;
		uint32_t ReusedInstances = 0;
		uint32_t TotalProbes = 0;
		uint32_t RebakedProbes = 0;
		uint32_t ReusedProbes = 0;
		double ElapsedMs = 0.0;
	};

	class LightmapBaker
	{
	public:
		// Return false from callback to cancel an in-progress bake.
		using ProgressCallback = std::function<bool(float progress, const char* stage)>;

		static BakeSceneSnapshot CaptureSnapshot(Scene& scene);

		static LightmapBakeResult Bake(
			const BakeSceneSnapshot& snapshot,
			const LightmapBakeSettings& settings = {},
			ProgressCallback progress = nullptr,
			const std::atomic<bool>* cancelFlag = nullptr);

		static LightmapBakeResult BakeIncremental(
			const BakeSceneSnapshot& snapshot,
			const LightmapBakeResult& previous,
			const LightmapBakeSettings& settings = {},
			ProgressCallback progress = nullptr,
			const std::atomic<bool>* cancelFlag = nullptr);

		// Builds a linear HDR RGBA32F GPU texture (with mip chain if present) for an atlas page.
		static Ref<Texture2D> CreateLightmapTexture(
			const LightmapAtlasPage& page,
			const std::string& debugName = "TomCat.Lightmap");

		static bool SaveLightmapBundle(
			const std::filesystem::path& path,
			const LightmapBakeResult& result,
			std::string& error);

		static bool LoadLightmapBundle(
			const std::filesystem::path& path,
			LightmapBakeResult& result,
			std::string& error);

		// Applies baked lightmaps and probe SH data onto scene entities.
		// Never mutates the scene if result.Succeeded is false.
		static uint32_t ApplyBakeResultToScene(
			Scene& scene,
			const LightmapBakeResult& result,
			std::vector<Ref<Texture2D>>* outTextures = nullptr);

		// Evaluates trilinearly interpolated SH9 irradiance for a dynamic object at worldPos.
		// Returns true with outWeight in (0, 1] if inside or within blend range of any baked volume;
		// returns false with outWeight = 0 if outside all volumes (caller falls back to IBL).
		static bool EvaluateLightProbesAt(
			const Scene& scene,
			const glm::vec3& worldPos,
			SH9& outSH,
			float& outWeight);
	};

}
