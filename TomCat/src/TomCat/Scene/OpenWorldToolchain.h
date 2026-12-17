#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Scene/Components.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace TomCat {

	class Scene;

	// ---- 1. Foliage Brush Engine (Deterministic Path-Interpolated Painting, Spatial Hash, Undo, Reprojection) ----

	struct FoliageSurfaceSample
	{
		bool Valid = false;
		bool IsHole = false;
		float Height = 0.0f;
		glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
		uint32_t DominantLayer = 0;
	};

	struct FoliageBrushSettings
	{
		uint32_t PrototypeId = 0;
		float Density = 0.5f;         // instances per 100 m^2
		float Radius = 12.0f;
		float MinSpacing = 2.0f;
		float MinSlopeDeg = 0.0f;
		float MaxSlopeDeg = 45.0f;
		float MinHeight = 0.0f;
		float MaxHeight = 600.0f;
		int32_t RequiredLayer = -1;   // -1 = any terrain layer
		uint32_t Seed = 1337;
		glm::vec2 ScaleRange{ 0.85f, 1.25f };
		bool AlignToNormal = false;
	};

	struct ManagedFoliageInstance
	{
		uint64_t InstanceId = 0;
		uint32_t PrototypeId = 0;
		glm::vec3 LocalPosition{ 0.0f };
		glm::vec3 RotationEuler{ 0.0f };
		float UniformScale = 1.0f;
		bool Locked = false;
		bool UnsupportedWarning = false;
	};

	struct FoliageReprojectReport
	{
		uint32_t Reprojected = 0;
		uint32_t RemovedOverHoles = 0;
		uint32_t LockedWarnings = 0;
	};

	using FoliageSurfaceSamplerFn = std::function<FoliageSurfaceSample(float worldX, float worldZ)>;

	class FoliageBrushEngine
	{
	public:
		void BeginStroke(uint64_t strokeId);
		// Frame-rate independent: interpolates along path at spacing step, deterministic by (cell, strokeId, prototype).
		uint32_t PaintStrokePath(
			const glm::vec2& fromXZ,
			const glm::vec2& toXZ,
			const FoliageBrushSettings& settings,
			const FoliageSurfaceSamplerFn& sampler,
			const glm::mat4& ownerWorldInverse = glm::mat4(1.0f));
		uint32_t EraseStrokePath(
			const glm::vec2& fromXZ,
			const glm::vec2& toXZ,
			float radius,
			int32_t prototypeFilter = -1);
		bool EndStroke(bool cancel = false);
		bool Undo();
		bool Redo();

		// Reprojects only instances inside dirty terrain rect; locked trees never move and get flagged if unsupported.
		FoliageReprojectReport ReprojectDirtyRect(
			const glm::vec2& rectMinXZ,
			const glm::vec2& rectMaxXZ,
			const FoliageSurfaceSamplerFn& sampler);

		const std::vector<ManagedFoliageInstance>& GetInstances() const { return m_Instances; }
		std::vector<ManagedFoliageInstance>& GetInstancesMutable() { return m_Instances; }
		void Clear();

	private:
		bool HasNearbyInstance(const glm::vec2& xz, float minSpacing) const;
		void RebuildSpatialHash(float cellSize);

		std::vector<ManagedFoliageInstance> m_Instances;
		bool m_StrokeActive = false;
		uint64_t m_CurrentStrokeId = 0;
		uint64_t m_NextFallbackId = 1;
		std::vector<ManagedFoliageInstance> m_StrokeBefore;
		std::vector<std::vector<ManagedFoliageInstance>> m_UndoStack;
		std::vector<std::vector<ManagedFoliageInstance>> m_RedoStack;
		float m_HashCellSize = 4.0f;
		std::unordered_map<uint64_t, std::vector<size_t>> m_SpatialHash;
	};

	// ---- 2. Distant Billboard Impostor Atlas & Hysteresis Instanced LOD Bucketing ----

	enum class FoliageLodTier : uint8_t
	{
		NearMesh = 0,
		MidSimplified = 1,
		FarBillboard = 2,
		Culled = 3
	};

	struct BillboardAtlasDesc
	{
		uint32_t PrototypeId = 0;
		uint32_t AzimuthViews = 8;
		uint32_t TileResolution = 128;
		glm::vec3 RootPivotLocal{ 0.0f };
		float WindPhaseSeed = 0.0f;
		bool HasNormalAndDepth = true;
	};

	struct FoliageLodBucket
	{
		uint32_t PrototypeId = 0;
		uint32_t MaterialId = 0;
		FoliageLodTier Tier = FoliageLodTier::NearMesh;
		bool EnableWind = true;
		bool CastShadows = true;
		std::vector<uint64_t> InstanceIds;
		std::vector<float> DitherCrossfade;
	};

	struct FoliageLodFrameResult
	{
		uint32_t VisibleInstances = 0;
		uint32_t NearCount = 0;
		uint32_t MidCount = 0;
		uint32_t BillboardCount = 0;
		uint32_t CulledCount = 0;
		uint32_t DrawCallBuckets = 0;
		std::vector<FoliageLodBucket> Buckets;
	};

	class FoliageLodSystem
	{
	public:
		float MidEnterDist = 45.0f;
		float MidExitDist = 40.0f;
		float BillboardEnterDist = 110.0f;
		float BillboardExitDist = 100.0f;
		float CullDist = 350.0f;
		float FadeBand = 8.0f;

		static BillboardAtlasDesc GenerateBillboardAtlasDesc(
			uint32_t prototypeId, const glm::vec3& boundsMin, const glm::vec3& boundsMax,
			uint32_t views = 8, uint32_t tileRes = 128);

		FoliageLodFrameResult EvaluateAndBucket(
			const std::vector<ManagedFoliageInstance>& instances,
			const glm::vec3& cameraPos);

	private:
		std::unordered_map<uint64_t, FoliageLodTier> m_PreviousTiers;
	};

	// ---- 3. Tree Trunk Capsule Auto-Fit & Player-Proximity Static Compound Collider Ring ----

	struct TreeTrunkCapsule
	{
		glm::vec3 CenterOffset{ 0.0f, 1.5f, 0.0f };
		float Radius = 0.35f;
		float HalfHeight = 1.5f;
		bool ManualOverride = false;
	};

	struct ActiveTreeColliderSubShape
	{
		uint64_t InstanceId = 0;
		uint32_t SubShapeIndex = 0;
		glm::vec3 WorldCenter{ 0.0f };
		float Radius = 0.35f;
		float HalfHeight = 1.5f;
	};

	class TreeCollisionRing
	{
	public:
		float ActiveRadius = 40.0f;
		float PrewarmRadius = 52.0f;

		static TreeTrunkCapsule AutoFitTrunkCapsule(const glm::vec3& meshMin, const glm::vec3& meshMax);

		// Updates player-proximity static compound capsule ring (completely independent of camera LOD!).
		uint32_t UpdateRing(
			const glm::vec3& playerWorldPos,
			const std::vector<ManagedFoliageInstance>& instances,
			const std::unordered_map<uint32_t, TreeTrunkCapsule>& prototypeCapsules);

		const std::vector<ActiveTreeColliderSubShape>& GetActiveSubShapes() const { return m_Active; }
		const std::unordered_map<uint64_t, uint32_t>& GetInstanceToSubShape() const { return m_InstanceToSubShape; }
		uint32_t GetPrewarmedCount() const { return m_PrewarmedCount; }

	private:
		std::vector<ActiveTreeColliderSubShape> m_Active;
		std::unordered_map<uint64_t, uint32_t> m_InstanceToSubShape;
		uint32_t m_PrewarmedCount = 0;
	};

	// ---- 4. Versioned World Manifest & Double-Precision Floating-Origin Partition Snapshot ----

	enum class WorldCellStreamState : uint8_t
	{
		Unloaded = 0,
		Requested,
		Activated,
		WaitingAssets,
		Traversable,
		WaitingUnload,
		Failed
	};

	struct WorldManifestCell
	{
		int32_t X = 0;
		int32_t Z = 0;
		AssetHandle SceneHandle{ 0 };
		std::string ScenePathHint;
		glm::vec3 BoundsMin{ 0.0f };
		glm::vec3 BoundsMax{ 256.0f };
		AssetHandle HlodProxyHandle{ 0 };
		uint64_t BakeDependencyHash = 0;
	};

	struct WorldManifestValidation
	{
		bool Valid = true;
		std::vector<std::string> Errors;
	};

	struct WorldManifest
	{
		uint32_t SchemaVersion = 1;
		std::string WorldName = "World";
		double CellSize = 256.0;
		int32_t ActiveRadius = 1;
		int32_t RetainRadius = 2;
		std::vector<WorldManifestCell> Cells;

		static WorldManifest CreateGrid(const std::string& name, int32_t minX, int32_t maxX,
			int32_t minZ, int32_t maxZ, double cellSize = 256.0);

		// Double-precision world cell coordinate accounting for floating-origin shifts.
		static glm::ivec2 WorldCellFromPosition(
			const glm::dvec3& localPos, const glm::dvec3& floatingOriginOffset, double cellSize);

		WorldManifestValidation Validate() const;
		std::string SerializeToYaml() const;
		bool DeserializeFromYaml(const std::string& yaml, std::string* outError = nullptr);
		bool SaveToFile(const std::filesystem::path& path, std::string* outError = nullptr) const;
		bool LoadFromFile(const std::filesystem::path& path, std::string* outError = nullptr);
	};

	struct WorldCellRuntimeInfo
	{
		int32_t X = 0;
		int32_t Z = 0;
		WorldCellStreamState State = WorldCellStreamState::Unloaded;
		uint64_t EstimatedResidencyBytes = 0;
		uint32_t EntityCount = 0;
		double LastActivationMs = 0.0;
		bool HlodProxyUpToDate = true;
		std::string WaitReason;
		std::string FailureLog;
	};

	struct WorldPartitionSnapshot
	{
		glm::ivec2 FocusCell{ 0, 0 };
		int32_t ActiveRadius = 1;
		int32_t RetainRadius = 2;
		std::vector<WorldCellRuntimeInfo> Cells;
	};

	const char* WorldCellStreamStateToString(WorldCellStreamState state);

	// ---- 5. Batch HLOD Builder (Spatial Clusters, Static Filter, Incremental Hash, Zero-Overlap Swap) ----

	struct HlodSourceMeshEntry
	{
		UUID EntityId{ 0 };
		AssetHandle MeshHandle{ 0 };
		AssetHandle MaterialHandle{ 0 };
		glm::mat4 WorldTransform{ 1.0f };
		glm::vec3 BoundsMin{ 0.0f };
		glm::vec3 BoundsMax{ 0.0f };
		uint32_t TriangleCount = 0;
		bool IsStatic = true;
		bool IsSkinned = false;
		bool IsTransparent = false;
		bool IsInteractableOrDynamic = false;
		int32_t PrimitiveType = 0;
		std::vector<Vertex> WorldVertices;
		std::vector<uint32_t> Indices;
	};

	struct HlodClusterResult
	{
		int32_t CellX = 0;
		int32_t CellZ = 0;
		uint32_t ClusterIndex = 0;
		uint64_t InputHash = 0;
		bool Rebuilt = false;
		bool ReusedFromCache = false;
		glm::vec3 ClusterOrigin{ 0.0f };
		glm::vec3 BoundsMin{ 0.0f };
		glm::vec3 BoundsMax{ 0.0f };
		uint32_t SourceTriangleCount = 0;
		uint32_t ProxyTriangleCount = 0;
		std::string ExportedObjPath;
		std::vector<UUID> SourceEntities;
	};

	struct BatchHlodBuildOptions
	{
		double CellSize = 256.0;
		uint32_t TargetTrianglesPerCluster = 256;
		uint32_t AlgorithmVersion = 1;
		bool Incremental = true;
	};

	struct BatchHlodBuildReport
	{
		bool Succeeded = false;
		bool Canceled = false;
		uint32_t ClustersRebuilt = 0;
		uint32_t ClustersReused = 0;
		uint32_t ExcludedEntities = 0;
		std::vector<HlodClusterResult> Clusters;
		std::string Error;
	};

	struct HlodSwapDecision
	{
		bool DrawProxy = false;
		bool DrawSourceEntities = true;
	};

	class BatchHlodBuilder
	{
	public:
		static bool IsEligibleForHlod(const HlodSourceMeshEntry& entry);

		static BatchHlodBuildReport Build(
			const std::vector<HlodSourceMeshEntry>& entries,
			const BatchHlodBuildOptions& options,
			const std::unordered_map<uint64_t, HlodClusterResult>* previousByClusterKey = nullptr,
			const std::function<bool()>& cancelCheck = nullptr);

		// Extracts real static mesh geometry (AssetManager meshes + primitives) from a Scene.
		static uint32_t CollectEntriesFromScene(Scene& scene, std::vector<HlodSourceMeshEntry>& outEntries,
			std::string* outError = nullptr);

		// Builds HLOD clusters AND writes simplified proxy .obj meshes per cell using meshoptimizer.
		static BatchHlodBuildReport BuildAndExportProxies(
			const std::vector<HlodSourceMeshEntry>& entries,
			const BatchHlodBuildOptions& options,
			const std::filesystem::path& outputDirectory,
			const std::unordered_map<uint64_t, HlodClusterResult>* previousByClusterKey = nullptr,
			const std::function<bool()>& cancelCheck = nullptr);

		static uint64_t MakeClusterKey(int32_t cellX, int32_t cellZ, uint32_t clusterIdx);

		// Guarantees zero overlap and zero visual gap during HLOD <-> detailed source handoff.
		static HlodSwapDecision EvaluateSwap(
			bool wantProxyDistance, bool proxyDrawableReady, bool sourcesDrawableReady);
	};

} // namespace TomCat
