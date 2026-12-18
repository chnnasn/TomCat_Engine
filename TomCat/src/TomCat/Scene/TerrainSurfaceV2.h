#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Scene/TerrainSurfaceData.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace TomCat {

	struct TerrainPbrLayerRef
	{
		std::string Name;
		AssetHandle Albedo{ 0 };
		AssetHandle Normal{ 0 };
		AssetHandle Roughness{ 0 };
		float TilingScale = 8.0f;
		glm::vec3 DefaultAlbedo{ 0.5f, 0.5f, 0.5f };
		float DefaultRoughness = 0.85f;
		uint32_t Id = 0;
	};

	struct TerrainPbrSample
	{
		glm::vec3 LinearAlbedo{ 0.5f };
		glm::vec3 WorldNormal{ 0.0f, 1.0f, 0.0f };
		float Roughness = 0.85f;
		bool IsPainted = false;
	};

	enum class TerrainTileInitMode : uint8_t
	{
		ContinueBoundary = 0,
		Flat = 1,
		Heightmap = 2
	};

	struct TerrainBatchExpandResult
	{
		uint32_t Added = 0;
		uint32_t Kept = 0;
		uint64_t EstimatedBytes = 0;
	};

	struct TerrainChunkV2
	{
		int32_t ChunkX = 0;
		int32_t ChunkZ = 0;
		uint32_t Version = 1;
		uint64_t Checksum = 0;

		// 65x65 samples per 64x64 cell chunk (4m spacing = 256m chunk).
		uint32_t Cells = 64;
		uint32_t Side = 65;

		std::vector<uint16_t> HeightsCm;
		// 4-layer primary RGBA8 splatmap + optional 4-layer extended RGBA8 splatmap (total 8 layers).
		std::vector<std::array<uint8_t, 4>> Weights0;
		std::vector<std::array<uint8_t, 4>> Weights1;
		std::vector<uint8_t> PaintedFlags;
		// 1 bit per cell (Cells * Cells bits).
		std::vector<uint8_t> HolesBitmap;

		void Initialize(int32_t cx, int32_t cz, uint32_t cells = 64);
		bool IsHole(uint32_t lx, uint32_t lz) const;
		void SetHole(uint32_t lx, uint32_t lz, bool hole);
		bool HasAnyHole() const;
		bool IsAllHoles() const;
		uint64_t ComputeChecksum() const;
		uint64_t EstimateMemoryBytes() const;
	};

	struct TerrainNeighborCompatibility
	{
		bool Compatible = false;
		std::string Reason;
	};

	struct TerrainRaycastHit
	{
		bool Hit = false;
		glm::vec3 Point{ 0.0f };
		glm::vec3 Normal{ 0.0f, 1.0f, 0.0f };
		float Distance = 0.0f;
		int32_t CellX = -1;
		int32_t CellZ = -1;
		int32_t ChunkX = 0;
		int32_t ChunkZ = 0;
	};

	// Stitch bitmask for GeoMipMap chunk edges (1 = neighbor is 1 LOD coarser -> stitch edge).
	enum TerrainStitchEdge : uint8_t
	{
		TerrainStitchNone  = 0,
		TerrainStitchNorth = 1 << 0, // -Z
		TerrainStitchSouth = 1 << 1, // +Z
		TerrainStitchWest  = 1 << 2, // -X
		TerrainStitchEast  = 1 << 3  // +X
	};

	struct TerrainChunkDelta
	{
		size_t ChunkIndex = 0;
		TerrainChunkV2 Before;
		TerrainChunkV2 After;
	};

	struct TerrainSurfaceStateSnapshot
	{
		float Spacing = 4.0f;
		uint32_t ChunkCells = 64;
		uint16_t HeightLimitCm = 60000;
		bool EightLayerMode = false;
		uint32_t ActiveLayerCount = 4;
		std::array<TerrainPbrLayerRef, 8> Layers;
		std::vector<TerrainChunkV2> Chunks;
	};

	struct TerrainStrokeUndoRecord
	{
		bool IsFullSnapshot = false;
		std::vector<TerrainChunkDelta> Chunks;
		TerrainSurfaceStateSnapshot BeforeState;
		TerrainSurfaceStateSnapshot AfterState;
	};

	class TerrainSurfaceV2
	{
	public:
		static constexpr uint32_t SchemaVersion = 2;
		static constexpr uint32_t MaxLayers = 8;
		static constexpr uint32_t MaxLodLevel = 3;
		static constexpr uint32_t MaxChunks = 256;

		glm::vec3 LocalOrigin{ 0.0f };
		float Spacing = 4.0f;
		uint32_t ChunksX = 2;
		uint32_t ChunksZ = 2;
		int32_t MinChunkX = 0;
		int32_t MinChunkZ = 0;
		int32_t MaxChunkX = 1;
		int32_t MaxChunkZ = 1;
		uint32_t ChunkCells = 64;
		uint16_t HeightLimitCm = 60000;
		uint32_t ManifestVersion = 1;
		bool EightLayerMode = false;
		uint32_t ActiveLayerCount = 4;

		std::array<TerrainPbrLayerRef, MaxLayers> Layers;
		std::array<UUID, 4> NeighborTerrains{ UUID(0), UUID(0), UUID(0), UUID(0) }; // N, S, W, E
		std::vector<TerrainChunkV2> Chunks;

		TerrainSurfaceV2();

		void Initialize(uint32_t chunksX = 2, uint32_t chunksZ = 2, uint32_t chunkCells = 64, float spacing = 4.0f);
		void InitializeSingleTile(int32_t cx = 0, int32_t cz = 0, uint32_t chunkCells = 64, float spacing = 4.0f);
		void RebuildChunkLookup();

		// Bounding grid span (for sparse layouts this is the tight enclosing rectangle of active tiles).
		uint32_t TotalCellsX() const { return ChunksX * ChunkCells; }
		uint32_t TotalCellsZ() const { return ChunksZ * ChunkCells; }
		uint32_t TotalSamplesX() const { return TotalCellsX() + 1; }
		uint32_t TotalSamplesZ() const { return TotalCellsZ() + 1; }
		float TileSizeMeters() const { return static_cast<float>(ChunkCells) * Spacing; }
		float TotalWidthX() const { return static_cast<float>(TotalCellsX()) * Spacing; }
		float TotalWidthZ() const { return static_cast<float>(TotalCellsZ()) * Spacing; }
		float MaxHeightMeters() const { return HeightLimitCm * 0.01f; }
		int32_t MinSampleX() const { return MinChunkX * static_cast<int32_t>(ChunkCells); }
		int32_t MaxSampleX() const { return (MaxChunkX + 1) * static_cast<int32_t>(ChunkCells); }
		int32_t MinSampleZ() const { return MinChunkZ * static_cast<int32_t>(ChunkCells); }
		int32_t MaxSampleZ() const { return (MaxChunkZ + 1) * static_cast<int32_t>(ChunkCells); }
		glm::vec2 BoundsMinLocalXZ() const { return { static_cast<float>(MinChunkX) * TileSizeMeters(), static_cast<float>(MinChunkZ) * TileSizeMeters() }; }
		glm::vec2 BoundsMaxLocalXZ() const { return { static_cast<float>(MaxChunkX + 1) * TileSizeMeters(), static_cast<float>(MaxChunkZ + 1) * TileSizeMeters() }; }

		// Sparse signed-coordinate chunk directory queries.
		size_t GetChunkCount() const { return Chunks.size(); }
		bool IsSparse() const { return Chunks.size() < static_cast<uint64_t>(ChunksX) * static_cast<uint64_t>(ChunksZ); }
		int32_t FindChunkIndex(int32_t cx, int32_t cz) const;
		bool HasChunk(int32_t cx, int32_t cz) const { return FindChunkIndex(cx, cz) >= 0; }
		TerrainChunkV2* FindChunk(int32_t cx, int32_t cz);
		const TerrainChunkV2* FindChunk(int32_t cx, int32_t cz) const;
		glm::ivec2 LocalXZToChunkCoord(float localX, float localZ) const;
		bool ContainsLocalXZ(float localX, float localZ) const;
		bool HasSample(int32_t gx, int32_t gz) const;
		uint64_t EstimateTotalMemoryBytes() const;

		// Single-Terrain tile authoring: adjacent '+' expansion, batch expansion, and removal.
		std::vector<glm::ivec2> GetExpandableSlots() const;
		bool AddChunk(int32_t cx, int32_t cz, TerrainTileInitMode initMode = TerrainTileInitMode::ContinueBoundary,
			float flatHeightMeters = 0.0f, bool requireAdjacent = true, bool recordUndo = true);
		TerrainBatchExpandResult PreviewBatchExpand(int32_t minX, int32_t minZ, int32_t maxX, int32_t maxZ) const;
		TerrainBatchExpandResult BatchExpand(int32_t minX, int32_t minZ, int32_t maxX, int32_t maxZ,
			TerrainTileInitMode initMode = TerrainTileInitMode::ContinueBoundary,
			float flatHeightMeters = 0.0f, bool recordUndo = true);
		bool RemoveChunk(int32_t cx, int32_t cz, std::string* outReason = nullptr, bool recordUndo = true);
		bool ResizeResolution(uint32_t newChunkCells, float newTileWidthMeters, bool recordUndo = true);

		// Lossless upgrade from legacy TCS1 preserving all 16,641 heights & triangle count.
		static TerrainSurfaceV2 UpgradeFromTCS1(const TerrainSurfaceData& tcs1);

		// Sample access with unique shared-edge ownership synchronization across touching sparse chunks.
		uint16_t GetHeightCm(int32_t gx, int32_t gz) const;
		float GetHeightMeters(int32_t gx, int32_t gz) const { return GetHeightCm(gx, gz) * 0.01f; }
		float SampleHeightBilinear(float localX, float localZ) const;
		void SetHeightCm(int32_t gx, int32_t gz, uint16_t cm);
		void FlattenAll(float heightMeters);
		bool SetHeightLimitMeters(float maxHeightMeters);
		bool RemapHeightLimitMeters(float maxHeightMeters, bool proportionalRemap, bool recordUndo = true);

		bool IsHoleCell(int32_t cx, int32_t cz) const;
		void SetHoleCell(int32_t cx, int32_t cz, bool hole);
		uint32_t CountHoleCells() const;
		uint64_t ComputeStateHash() const;
		uint64_t ComputePaintHash() const;

		// PBR layer management (auto-enables 8-layer mode on 5th layer) and weight painting.
		uint32_t GetActiveLayerCount() const { return std::clamp(ActiveLayerCount, 1u, MaxLayers); }
		int32_t AddLayer(const TerrainPbrLayerRef& layer, bool recordUndo = true);
		bool RemoveLayer(uint32_t layerIndex, uint32_t fallbackLayerIndex, bool recordUndo = true);
		void PaintLayerWeight(int32_t gx, int32_t gz, uint32_t layerIndex, float paintStrength);
		bool ApplyWeightMask(uint32_t layerIndex, const std::vector<float>& normalizedMask,
			uint32_t maskW, uint32_t maskH, int32_t minChunkX, int32_t minChunkZ,
			int32_t maxChunkX, int32_t maxChunkZ, bool recordUndo = true);
		std::array<uint8_t, 8> GetLayerWeights(int32_t gx, int32_t gz) const;
		bool IsPaintedSample(int32_t gx, int32_t gz) const;
		TerrainPbrSample EvaluatePBRSurfaceAt(float localX, float localZ) const;

		// Cross-chunk seamless normal reading 1-ring neighbor samples across sparse chunk boundaries.
		glm::vec3 ComputeSeamlessNormal(int32_t gx, int32_t gz) const;

		// Atomic cross-chunk brush stroke transaction + multi-chunk/topology Undo/Redo.
		void BeginStroke();
		bool StampStroke(TerrainSurfaceData::Brush brush, glm::vec2 center, float radius,
			float strength, float targetHeight, uint32_t layerIndex, bool secondaryInvert, float falloff = 0.32f);
		bool StampHeightmapBrush(glm::vec2 center, float radius, float strength, float rotationRad,
			float maxDeltaMeters, const std::vector<float>& stamp01, uint32_t stampW, uint32_t stampH,
			bool invert);
		bool EndStroke(bool cancel = false);
		void RecordStateSnapshotTransaction(TerrainSurfaceStateSnapshot before);
		TerrainSurfaceStateSnapshot CaptureStateSnapshot() const;
		void RestoreStateSnapshot(const TerrainSurfaceStateSnapshot& snapshot);
		bool Undo();
		bool Redo();
		size_t GetUndoDepth() const { return m_UndoStack.size(); }
		size_t GetRedoDepth() const { return m_RedoStack.size(); }

		// Cross-terrain neighbor stitching & compatibility check.
		static TerrainNeighborCompatibility CheckNeighborStitchCompatibility(
			const TerrainSurfaceV2& a, const TerrainSurfaceV2& b, int edgeFromA);
		static bool StitchNeighborEdge(TerrainSurfaceV2& owner, TerrainSurfaceV2& neighbor, int edgeFromOwner);

		// GeoMipMap LOD selection with hysteresis, max-1 neighbor constraint, and 4-edge stitched mesh.
		struct ChunkMetrics
		{
			glm::vec3 Min, Max;
			std::array<float, MaxLodLevel> ErrorsMeters{}; // LOD 1..3 against the full-resolution triangles
			uint32_t MaxLevel = 0;
			int32_t ChunkX = 0;
			int32_t ChunkZ = 0;
		};
		std::vector<ChunkMetrics> BuildChunkMetrics() const;
		static uint32_t SelectChunkLOD(const ChunkMetrics& chunk, float pixelsPerMeter, uint32_t currentLod,
			float pixelErrorPx = 2.0f);
		// Compatibility path: a single measurement can justify only one transition.
		static uint32_t SelectChunkLOD(float screenErrorPx, uint32_t currentLod,
			const std::array<float, MaxLodLevel>& enterThresholds = { 1.4f, 1.4f, 1.4f },
			const std::array<float, MaxLodLevel>& exitThresholds = { 2.0f, 2.0f, 2.0f });
		void EnforceNeighborLodDelta(std::vector<uint32_t>& chunkLods) const;
		uint8_t ComputeChunkStitchMask(size_t chunkIndex, const std::vector<uint32_t>& chunkLods) const;
		void BuildChunkMeshLODByIndex(size_t chunkIndex, uint32_t requestedLod,
			uint8_t stitchMask, std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const;
		void BuildChunkMeshLOD(int32_t chunkX, int32_t chunkZ, uint32_t requestedLod,
			uint8_t stitchMask, std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const;
		void BuildStitchedLodMesh(const std::vector<uint32_t>& chunkLods,
			std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const;
		void BuildFullCollisionMesh(std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const;
		std::string ExportObj(const std::vector<uint32_t>* chunkLods = nullptr) const;
		std::vector<uint8_t> BuildCompositeAlbedoPng(bool linearPreview = false) const;

		// Raycast honoring sparse chunks and holes (ignoreHoles=true hits unclipped heightfield for Fill-Hole tool).
		TerrainRaycastHit Raycast(const glm::vec3& localOriginRay, const glm::vec3& localDir,
			float maxDistance, bool ignoreHoles = false) const;

		// Collects all referenced PBR layer texture handles for AssetReferenceVisitor / Cook.
		std::vector<AssetHandle> CollectReferencedAssets() const;

		// Atomic versioned directory persistence (writes chunks -> verifies checksums -> swaps manifest).
		bool SaveToDirectory(const std::filesystem::path& dir, std::string* outError = nullptr);
		bool LoadFromDirectory(const std::filesystem::path& dir, std::string* outError = nullptr);

		// Shared boundary sync helper (public for Heightmap IO).
		void SyncSharedSampleToTouchingChunks(int32_t gx, int32_t gz, uint16_t cm,
			const std::array<uint8_t, 4>* w0, const std::array<uint8_t, 4>* w1, const uint8_t* painted);

	private:
		static uint64_t PackChunkCoord(int32_t cx, int32_t cz)
		{
			return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint64_t>(static_cast<uint32_t>(cz));
		}
		bool ResolveExistingSample(int32_t gx, int32_t gz, size_t& outChunkIdx, uint32_t& outLx, uint32_t& outLz) const;
		void InitializeChunkFromNeighbors(TerrainChunkV2& chunk, TerrainTileInitMode initMode, float flatHeightMeters) const;
		void PushUndoRecord(TerrainStrokeUndoRecord&& record);

		std::unordered_map<uint64_t, size_t> m_ChunkLookup;
		bool m_StrokeActive = false;
		std::vector<TerrainChunkV2> m_StrokeSnapshot;
		std::vector<TerrainStrokeUndoRecord> m_UndoStack;
		std::vector<TerrainStrokeUndoRecord> m_RedoStack;
	};

} // namespace TomCat
