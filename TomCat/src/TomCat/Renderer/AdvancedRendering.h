#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Scene/Components.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace TomCat {

	// ---- 1. Local Reflection Probes (Box Projection, Roughness Prefilter, Max-2 Blending) ----

	struct CubemapFaceHDR
	{
		uint32_t Size = 0;
		std::vector<glm::vec3> Pixels; // Size * Size linear HDR RGB

		glm::vec3 SampleBilinear(float u, float v) const;
	};

	struct PrefilteredCubemap
	{
		uint32_t BaseResolution = 0;
		// Mips[mipLevel][faceIndex 0..5]
		std::vector<std::array<CubemapFaceHDR, 6>> Mips;

		glm::vec3 SampleDirection(const glm::vec3& dir, float roughness) const;
	};

	struct ReflectionProbeRuntime
	{
		UUID Id{ 0 };
		glm::vec3 WorldPosition{ 0.0f };
		glm::mat3 WorldToLocalRot{ 1.0f };
		glm::mat3 LocalToWorldRot{ 1.0f };
		glm::vec3 CaptureOffsetLocal{ 0.0f };
		glm::vec3 InfluenceHalfExtents{ 5.0f };
		glm::vec3 ProjectionHalfExtents{ 5.0f };
		float BlendDistance = 1.0f;
		int32_t Priority = 0;
		float Intensity = 1.0f;
		bool BoxProjection = true;
		const PrefilteredCubemap* Cubemap = nullptr;
	};

	struct ReflectionBlendResult
	{
		glm::vec3 Color{ 0.0f };
		UUID PrimaryProbeId{ 0 };
		UUID SecondaryProbeId{ 0 };
		float PrimaryWeight = 0.0f;
		float SecondaryWeight = 0.0f;
		float SkyWeight = 1.0f;
	};

	struct ReflectionProbeBudgetStats
	{
		uint32_t ResidentProbes = 0;
		uint32_t UpdatedThisFrame = 0;
		uint32_t DeferredByBudget = 0;
	};

	glm::vec3 ComputeBoxProjectedDirection(
		const glm::vec3& worldPos,
		const glm::vec3& worldReflDir,
		const ReflectionProbeRuntime& probe,
		bool* outUsedParallax = nullptr);

	PrefilteredCubemap PrefilterCubemapMips(
		const std::array<CubemapFaceHDR, 6>& baseFaces,
		uint32_t maxMips = 5);

	uint64_t ComputeReflectionProbeCacheKey(
		UUID probeId, uint64_t sceneGeometryHash, uint64_t lightingHash,
		uint32_t resolution, uint32_t cullingMask);

	ReflectionBlendResult BlendReflectionProbes(
		const glm::vec3& worldPos,
		const glm::vec3& worldNormal,
		const glm::vec3& viewDir,
		float roughness,
		const std::vector<ReflectionProbeRuntime>& probes,
		const glm::vec3& skySpecular,
		const glm::vec3& ssrColor = glm::vec3(0.0f),
		float ssrConfidence = 0.0f);

	// ---- 2. Point Light 6-Face Cubemap Shadows ----

	struct PointLightShadowCandidate
	{
		UUID LightId{ 0 };
		glm::vec3 Position{ 0.0f };
		float Range = 10.0f;
		float Intensity = 1.0f;
		bool MovedThisFrame = false;
		bool OccluderDirty = false;
	};

	struct PointLightShadowSlot
	{
		UUID LightId{ 0 };
		uint32_t Resolution = 256;
		bool NeedsRedraw = true;
		std::array<glm::mat4, 6> FaceViewProjections{};
	};

	class PointLightShadowManager
	{
	public:
		void SetBudget(uint32_t maxShadowCastingPointLights, uint32_t defaultFaceResolution = 256);
		std::vector<PointLightShadowSlot> SelectAndUpdate(
			const glm::vec3& cameraPosition,
			const std::vector<PointLightShadowCandidate>& candidates);

		static std::array<glm::mat4, 6> BuildCubemapFaceMatrices(
			const glm::vec3& lightPosition, float nearPlane, float farPlane);

		uint32_t GetEvictedCount() const { return m_LastEvictedCount; }

	private:
		uint32_t m_MaxLights = 2;
		uint32_t m_DefaultResolution = 256;
		uint32_t m_LastEvictedCount = 0;
		std::vector<UUID> m_CachedLights;
	};

	// ---- 3. Shadowmask 4-Channel Static Visibility Allocator ----

	struct MixedLightDesc
	{
		UUID LightId{ 0 };
		glm::vec3 Position{ 0.0f };
		float Range = 10.0f;
		bool IsDirectional = false;
	};

	struct ShadowmaskChannelAssignment
	{
		UUID LightId{ 0 };
		int32_t Channel = -1; // 0..3 -> RGBA, -1 -> fallback realtime
		bool FallbackRealtime = false;
		std::string Diagnostic;
	};

	class ShadowmaskAllocator
	{
	public:
		static std::vector<ShadowmaskChannelAssignment> AllocateChannels(
			const std::vector<MixedLightDesc>& mixedLights);

		static float BlendShadowmaskVisibility(
			float realtimeVisibility,
			float bakedVisibility,
			float viewDistance,
			float shadowDistance,
			float fadeRange);
	};

	// ---- 4. Decals (Box Projection, Normal Angle Cutoff, Forward+ Tiled List) ----

	struct DecalInstance
	{
		UUID Id{ 0 };
		glm::vec3 Position{ 0.0f };
		glm::mat3 WorldToLocalRot{ 1.0f };
		glm::vec3 HalfExtents{ 1.0f };
		glm::vec4 AlbedoTint{ 1.0f };
		float Roughness = 0.5f;
		float MaxNormalAngleDeg = 60.0f;
		uint32_t ReceiverLayerMask = 0xFFFFFFFFu;
		bool AffectsAlbedo = true;
		bool AffectsNormal = true;
		bool AffectsRoughness = false;
		int32_t Priority = 0;
	};

	struct DecalProjectionSample
	{
		bool Hit = false;
		glm::vec2 UV{ 0.0f };
		float Fade = 0.0f;
		glm::vec4 Albedo{ 0.0f };
		float Roughness = 0.5f;
	};

	DecalProjectionSample EvaluateDecalProjection(
		const glm::vec3& worldPos,
		const glm::vec3& worldNormal,
		uint32_t receiverLayerBit,
		const DecalInstance& decal);

	struct DecalTileGridResult
	{
		uint32_t TilesX = 0;
		uint32_t TilesY = 0;
		uint32_t MaxPerTile = 16;
		uint32_t OverflowTileCount = 0;
		std::vector<std::vector<uint32_t>> TileDecalIndices;
	};

	DecalTileGridResult BinDecalsToTiles(
		const std::vector<DecalInstance>& decals,
		const glm::mat4& viewProjection,
		uint32_t viewportWidth,
		uint32_t viewportHeight,
		uint32_t tileSize = 16,
		uint32_t maxPerTile = 16);

	// ---- 5. Transparent Refraction & Water Surface ----

	struct WaterEvalInput
	{
		glm::vec3 WorldPos{ 0.0f };
		glm::vec3 CameraPos{ 0.0f };
		glm::vec2 ScreenUV{ 0.5f };
		float SceneDepth = 10.0f;
		float WaterDepth = 2.0f;
		float TimeSeconds = 0.0f;
		glm::vec3 ShallowColor{ 0.12f, 0.52f, 0.58f };
		glm::vec3 DeepColor{ 0.02f, 0.10f, 0.18f };
		float AbsorptionDepth = 4.0f;
		float RippleScale = 1.0f;
		float RippleSpeed = 0.8f;
		float FresnelPower = 5.0f;
		float RefractionStrength = 0.025f;
		bool LowQualityDisableRefraction = false;
	};

	struct WaterEvalOutput
	{
		glm::vec3 SurfaceNormal{ 0.0f, 1.0f, 0.0f };
		glm::vec3 AbsorbedColor{ 0.0f };
		float Fresnel = 0.0f;
		glm::vec2 RefractedUV{ 0.5f };
		bool RefractionValid = false;
	};

	WaterEvalOutput EvaluateWaterSurface(const WaterEvalInput& input);

	// ---- 6. Volumetric Fog (3D Froxel Grid + Raymarch Integration + Temporal History) ----

	class FroxelFogGrid
	{
	public:
		FroxelFogGrid(uint32_t gridX = 16, uint32_t gridY = 9, uint32_t gridZ = 32);

		void Resize(uint32_t gridX, uint32_t gridY, uint32_t gridZ);
		void InvalidateHistory();

		// Injects uniform + height-falloff density/scattering with directional shadow visibility,
		// blends temporally with previous frame if history is valid, and integrates along Z.
		void BuildAndIntegrate(
			float nearPlane, float farPlane,
			const glm::vec3& fogAlbedo,
			float baseDensity,
			float scatteringAnisotropy,
			float directionalVisibility,
			float temporalBlend = 0.85f);

		// Returns (inscatteredRGB, transmittance) at normalized screen UV and linear view depth.
		glm::vec4 SampleAtDepth(const glm::vec2& uv, float linearDepth, float nearPlane, float farPlane) const;

		bool IsHistoryValid() const { return m_HistoryValid; }
		uint32_t GetFroxelCount() const { return m_GridX * m_GridY * m_GridZ; }

	private:
		uint32_t m_GridX = 16, m_GridY = 9, m_GridZ = 32;
		bool m_HistoryValid = false;
		std::vector<glm::vec4> m_DensityScattering; // rgb = inscatter, a = extinction
		std::vector<glm::vec4> m_HistoryGrid;
		std::vector<glm::vec4> m_IntegratedGrid;    // rgb = accumulated inscatter, a = transmittance
	};

	// ---- 7. Subsurface Scattering (Depth/Normal-Constrained Separable Filter) ----

	struct SubsurfaceProfile
	{
		glm::vec3 ScatterColor{ 0.9f, 0.35f, 0.25f };
		float ScatterRadius = 2.0f;
		float DepthRejectThreshold = 0.05f;
		float NormalRejectCos = 0.7f;
	};

	struct SSSPixel
	{
		glm::vec3 Diffuse{ 0.0f };
		float Depth = 1.0f;
		glm::vec3 Normal{ 0.0f, 0.0f, 1.0f };
		float Thickness = 0.0f; // 0 -> non-SSS PBR surface (no diffusion)
	};

	class SeparableSSSFilter
	{
	public:
		static std::vector<glm::vec3> FilterScanline(
			const std::vector<SSSPixel>& scanline,
			const SubsurfaceProfile& profile);
	};

} // namespace TomCat
