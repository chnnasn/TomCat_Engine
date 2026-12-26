#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Renderer/Camera.h"
#include "TomCat/Renderer/RenderCameraView.h"
#include "TomCat/Renderer/RenderGraph.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Renderer/Texture.h"

#include <glm/glm.hpp>
#include <array>
#include <vector>
#include <optional>
#include <span>

namespace TomCat {

	struct VfxBurst;
	class Model;
    struct PBRMaterial3D;
    struct GpuSceneCache;
    struct RenderBounds;

	class Renderer3D
	{
	public:
		static bool GpuParticlesAvailable();
		static void SubmitBurst(const VfxBurst& burst);
		struct Light
		{
			glm::vec3 Position{0}, Direction{0, -1, 0}, Color{1};
			int Type = 0;
			float Intensity = 3, Range = 10, InnerAngle = 20, OuterAngle = 30;
			bool CastShadows = true;
			float ShadowBias = 0.002f, ShadowExtent = 30;
			uint64_t EntityID = 0;
		};
		struct Environment
		{
			int Quality = 0, DebugView = 0;
			bool ShowSky = false;
			Ref<Texture2D> Panorama;
			glm::vec3 SkyColor{0.3f, 0.5f, 0.8f}, GroundColor{0.08f, 0.07f, 0.06f};
			float Saturation = 1, BloomStrength = .06f, AOStrength = .8f;
			float Intensity = 1, AmbientIntensity = 0.3f, Rotation = 0, Exposure = 1;
			bool FogEnabled = false;
			glm::vec3 FogColor{0.55f, 0.62f, 0.72f};
			float FogStart = 20.0f, FogEnd = 100.0f;
			bool OutlineEnabled = false;
			glm::vec3 OutlineColor{0.05f, 0.05f, 0.08f};
			float OutlineThickness = 1.0f;
			float OutlineDepthSensitivity = 0.8f;
			float OutlineNormalSensitivity = 0.45f;
			bool RealtimeGIEnabled = false;
			float RealtimeGIIntensity = 1.0f;
			int AntiAliasingMode = 0; // 0 = FXAA, 1 = TAA, 2 = TSR
			float TemporalBlend = 0.90f;
			float Sharpness = 0.35f;
		};
		struct Surface
		{
			float Metallic = 0, Roughness = 0.5f, AmbientOcclusion = 1;
			glm::vec3 Emission{0};
			bool CastShadows = true, ReceiveShadows = true, DoubleSided = false;
            Ref<PBRMaterial3D> Material;
            Ref<std::vector<glm::mat4>> Skin;
            float BoundsPadding=0;
            bool Particle=false, Additive=false;
            glm::vec3 EmitterOrigin{};
            glm::ivec2 AtlasCell{};
			Ref<Texture2D> Lightmap;
			glm::vec4 LightmapScaleOffset{ 1.0f, 1.0f, 0.0f, 0.0f };
			std::array<glm::vec3, 9> ProbeSH{};
			float ProbeWeight = 0.0f;
			glm::vec4 WindParams{ 0.0f }; // x=strength, y=speed, z=time, w=unused
			glm::vec3 WindDirection{ 1.0f, 0.0f, 0.0f };
		};
		struct ReflectionProbe
		{
			uint64_t ProbeId = 0;
			glm::vec3 Position{ 0.0f };
			glm::vec3 CaptureOffset{ 0.0f };
			glm::vec3 InfluenceHalfExtents{ 5.0f };
			glm::vec3 ProjectionHalfExtents{ 5.0f };
			float BlendDistance = 1.0f;
			float Intensity = 1.0f;
			int Priority = 0;
			bool BoxProjection = true;
			bool Realtime = false;
			bool NeedsCapture = true;
			glm::vec3 Tint{ 1.0f };
		};
		struct Decal
		{
			glm::mat4 InvModel{ 1.0f };
			glm::vec3 Forward{ 0.0f, 0.0f, 1.0f }; // local +Z in world space (surface normal must align with this)
			glm::vec4 Color{ 1.0f };
			float Roughness = 0.5f;
			float CosMaxAngle = 0.5f;
			bool AffectsAlbedo = true;
			bool AffectsRoughness = false;
			int Priority = 0;
			glm::vec3 WorldCenter{ 0.0f };
			glm::vec3 WorldHalfExtents{ 0.5f };
			bool HasWorldBounds = false;
		};
		struct WaterSurface
		{
			glm::mat4 Transform{ 1.0f };
			glm::vec2 Size{ 32.0f, 32.0f };
			glm::vec3 ShallowColor{ 0.12f, 0.52f, 0.58f };
			glm::vec3 DeepColor{ 0.02f, 0.10f, 0.18f };
			float AbsorptionDepth = 4.0f;
			float RippleScale = 1.0f;
			float RippleSpeed = 0.8f;
			float FresnelPower = 5.0f;
			float RefractionStrength = 0.025f;
			float Time = 0.0f;
			int EntityID = -1;
		};
		struct VolumetricFog
		{
			bool Enabled = false;
			glm::vec3 Albedo{ 0.65f, 0.72f, 0.82f };
			float Density = 0.02f;
			float Anisotropy = 0.35f;
			float MaxDistance = 120.0f;
			float TemporalBlend = 0.85f;
		};
		// Call between BeginScene and submission. An empty list intentionally disables direct light.
		static void SetLighting(const std::vector<Light>& lights, const Environment& environment);
		static void SetSceneEffects(const std::vector<ReflectionProbe>& probes,
			const std::vector<Decal>& decals, const VolumetricFog& volumetricFog);
		static void SubmitWaterSurface(const WaterSurface& water);
		static void SetGpuSceneCache(GpuSceneCache* cache);
		static void SetShadowCacheScope(uint64_t sceneToken, bool editorView, bool globalDirty,
			std::span<const RenderBounds> dirtyBounds);
		static void SetGpuSceneThreshold(uint32_t enterCount, uint32_t exitCount);
		static void GetGpuSceneThreshold(uint32_t& enterCount, uint32_t& exitCount);
		static bool SubmitPersistentGpuScene(GpuSceneCache& cache);
		static uint32_t GetAlbedoSlotLimit();
        static void SetSurface(const Surface& surface);
        static const glm::mat4& GetViewProjection();
        static glm::vec3 GetCameraPosition();
        static std::vector<glm::mat4> GetShadowViewProjections();
        static std::vector<glm::mat4> GetActiveShadowViewProjections();
		static void Init();
		static void Shutdown();

		static void BeginScene(const RenderCameraView& view);
		static void BeginScene(const Camera& camera, const glm::mat4& cameraTransform);
		static void EndScene();
		static void Flush();

		static void DrawMesh(const Ref<Mesh>& mesh, const glm::mat4& transform,
			const Ref<Texture2D>& albedoTexture, const glm::vec4& color, bool useTexture, int entityID = -1);

		static void DrawModel(const Ref<Model>& model, const glm::mat4& transform, int entityID = -1, const glm::vec4& tint = glm::vec4(1.0f), const Ref<Texture2D>& texture = nullptr);

		struct Statistics
		{
			uint32_t SubmittedLights = 0, DroppedLights = 0, LightTiles = 0, OverflowTiles = 0;
			uint32_t LightClusters = 0, DenseTiles = 0, MaxLightsPerCluster = 0;
			uint32_t LightPoolUsed = 0, LightPoolCapacity = 0;
			uint32_t LightGridBytes = 0;
			float LightGridMs = 0;
			int EffectiveQuality = 0;
			const char* QualityReason = "Compatibility";

			uint32_t DrawCalls = 0;
			uint32_t MeshCount = 0;
            uint64_t MainTriangles = 0, ShadowTriangles = 0;
            uint32_t MainLodCounts[4]{};
            uint32_t IndirectDrawCalls = 0, GpuObjectUpdates = 0;
            uint32_t SubmittedSubmeshes = 0, MainVisibleCount = 0, ShadowVisibleCount = 0;
            uint32_t BoneUploads = 0;
            uint64_t BoneUploadBytes = 0;
            uint32_t EnvironmentBakes = 0;
            uint32_t MainDrawCalls = 0, ShadowDrawCalls = 0, InstancedBatches = 0;
            uint32_t ShadowTilesCached = 0, ShadowTilesRedrawn = 0;
            uint64_t GpuUploadBytes = 0;
            float CpuSubmitMs = 0, CpuFlushMs = 0;
            // Stats window identity. With GPU culling, visible/triangle/LOD counts
            // come from GpuCountsWindow: the current window when its readbacks are
            // done, otherwise the newest completed window of the same view
            // (GpuCountsPending = true, 0 when none has completed yet).
            uint64_t StatsWindow = 0, GpuCountsWindow = 0;
            uint32_t StatsView = 0;
            bool GpuCountsPending = false;
            uint32_t ActiveReflectionProbes = 0;
            uint32_t CapturedReflectionProbes = 0;
            uint32_t SubmittedDecals = 0;
            uint32_t CulledDecals = 0;
            uint32_t ActiveDecals = 0;
            uint32_t WaterDraws = 0;
            uint32_t ActivePointShadowLights = 0;
            uint32_t PointShadowFacesRedrawn = 0;
            bool VolumetricFogActive = false;
            bool TemporalVolumetricFogActive = false;
            int32_t ActiveAntiAliasingMode = 0;
		};

		// Halton(2, 3) sub-pixel NDC jitter for TAA/TSR projection matrices.
		static glm::vec2 ComputeHaltonJitter(uint32_t frameIndex, glm::uvec2 viewportSize);
		static void InvalidateTemporalHistory();
		static void SetActiveHistoryKey(uint64_t cameraKey);
		static void InvalidateReflectionProbes();

		// Starts a new stats window. `view` keys completed GPU counts so a delayed
		// value is never borrowed from another view (for example, Scene vs. Game).
		static void ResetStats(uint32_t view = 0);
		// Never waits for the GPU; see Statistics::GpuCountsPending.
		static Statistics GetStats();
		// Waits for this window's GPU counts. For tests and offline captures only.
		static Statistics GetStatsBlocking();

		// RenderGraph switch for the 3D frame, screen lighting and HDR passes (default enabled;
		// toggleable to legacy direct path for A/B HDR parity verification).
		static void SetUseRenderGraph(bool enabled);
		static bool IsUsingRenderGraph();
		static RGCompileReport GetLastRenderGraphReport();
		static RGCompileReport GetLastFrameGraphReport();
	};

}
