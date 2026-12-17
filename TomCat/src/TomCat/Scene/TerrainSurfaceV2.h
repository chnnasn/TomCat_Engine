#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Scene/TerrainSurfaceData.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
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
	};

	struct TerrainPbrSample
	{
		glm::vec3 LinearAlbedo{ 0.5f };
		glm::vec3 WorldNormal{ 0.0f, 1.0f, 0.0f };
		float Roughness = 0.85f;
		bool IsPainted = false;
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

	struct TerrainStrokeUndoRecord
	{
		std::vector<TerrainChunkDelta> Chunks;
	};

	class TerrainSurfaceV2
	{
	public:
		static constexpr uint32_t SchemaVersion = 2;
		static constexpr uint32_t MaxLayers = 8;
		static constexpr uint32_t MaxLodLevel = 3;

		glm::vec3 LocalOrigin{ 0.0f };
		float Spacing = 4.0f;
		uint32_t ChunksX = 2;
		uint32_t ChunksZ = 2;
		uint32_t ChunkCells = 64;
		uint16_t HeightLimitCm = 60000;
		uint32_t ManifestVersion = 1;
		bool EightLayerMode = false;

		std::array<TerrainPbrLayerRef, MaxLayers> Layers;
		std::array<UUID, 4> NeighborTerrains{ UUID(0), UUID(0), UUID(0), UUID(0) }; // N, S, W, E
		std::vector<TerrainChunkV2> Chunks;

		TerrainSurfaceV2();

		void Initialize(uint32_t chunksX = 2, uint32_t chunksZ = 2, uint32_t chunkCells = 64, float spacing = 4.0f);

		uint32_t TotalCellsX() const { return ChunksX * ChunkCells; }
		uint32_t TotalCellsZ() const { return ChunksZ * ChunkCells; }
		uint32_t TotalSamplesX() const { return TotalCellsX() + 1; }
		uint32_t TotalSamplesZ() const { return TotalCellsZ() + 1; }
		float TotalWidthX() const { return static_cast<float>(TotalCellsX()) * Spacing; }
		float TotalWidthZ() const { return static_cast<float>(TotalCellsZ()) * Spacing; }
		float MaxHeightMeters() const { return HeightLimitCm * 0.01f; }

		// Lossless upgrade from legacy TCS1 preserving all 16,641 heights & triangle count.
		static TerrainSurfaceV2 UpgradeFromTCS1(const TerrainSurfaceData& tcs1);

		// Sample access with unique shared-edge ownership synchronization across chunks.
		uint16_t GetHeightCm(int32_t gx, int32_t gz) const;
		float GetHeightMeters(int32_t gx, int32_t gz) const { return GetHeightCm(gx, gz) * 0.01f; }
		float SampleHeightBilinear(float localX, float localZ) const;
		void SetHeightCm(int32_t gx, int32_t gz, uint16_t cm);
		void FlattenAll(float heightMeters);
		bool SetHeightLimitMeters(float maxHeightMeters);

		bool IsHoleCell(int32_t cx, int32_t cz) const;
		void SetHoleCell(int32_t cx, int32_t cz, bool hole);
		uint32_t CountHoleCells() const;
		uint64_t ComputeStateHash() const;
		uint64_t ComputePaintHash() const;

		// Paints a PBR layer weight (0..7) normalizing remaining weights proportionally so sum == 255.
		void PaintLayerWeight(int32_t gx, int32_t gz, uint32_t layerIndex, float paintStrength);
		std::array<uint8_t, 8> GetLayerWeights(int32_t gx, int32_t gz) const;
		bool IsPaintedSample(int32_t gx, int32_t gz) const;
		TerrainPbrSample EvaluatePBRSurfaceAt(float localX, float localZ) const;

		// Cross-chunk seamless normal reading 1-ring neighbor samples across chunk boundaries.
		glm::vec3 ComputeSeamlessNormal(int32_t gx, int32_t gz) const;

		// Atomic cross-chunk brush stroke transaction + multi-chunk Undo/Redo.
		void BeginStroke();
		bool StampStroke(TerrainSurfaceData::Brush brush, glm::vec2 center, float radius,
			float strength, float targetHeight, uint32_t layerIndex, bool secondaryInvert);
		bool EndStroke(bool cancel = false);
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
		};
		std::vector<ChunkMetrics> BuildChunkMetrics() const;
		static uint32_t SelectChunkLOD(const ChunkMetrics& chunk, float pixelsPerMeter, uint32_t currentLod);
		// Compatibility path: a single measurement can justify only one transition.
		static uint32_t SelectChunkLOD(float screenErrorPx, uint32_t currentLod,
			const std::array<float, MaxLodLevel>& enterThresholds = { 1.4f, 1.4f, 1.4f },
			const std::array<float, MaxLodLevel>& exitThresholds = { 2.0f, 2.0f, 2.0f });
		void EnforceNeighborLodDelta(std::vector<uint32_t>& chunkLods) const;
		void BuildChunkMeshLOD(uint32_t chunkX, uint32_t chunkZ, uint32_t requestedLod,
			uint8_t stitchMask, std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const;
		void BuildStitchedLodMesh(const std::vector<uint32_t>& chunkLods,
			std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const;
		void BuildFullCollisionMesh(std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const;
		std::string ExportObj(const std::vector<uint32_t>* chunkLods = nullptr) const;
		std::vector<uint8_t> BuildCompositeAlbedoPng(bool linearPreview = false) const;

		// Raycast honoring holes (ignoreHoles=true hits unclipped heightfield for Fill-Hole tool).
		TerrainRaycastHit Raycast(const glm::vec3& localOriginRay, const glm::vec3& localDir,
			float maxDistance, bool ignoreHoles = false) const;

		// Collects all referenced PBR layer texture handles for AssetReferenceVisitor / Cook.
		std::vector<AssetHandle> CollectReferencedAssets() const;

		// Atomic versioned directory persistence (writes chunks -> verifies checksums -> swaps manifest).
		bool SaveToDirectory(const std::filesystem::path& dir, std::string* outError = nullptr);
		bool LoadFromDirectory(const std::filesystem::path& dir, std::string* outError = nullptr);

	private:
		size_t ChunkIndex(uint32_t cx, uint32_t cz) const { return static_cast<size_t>(cz) * ChunksX + cx; }
		void SyncSharedSampleToTouchingChunks(int32_t gx, int32_t gz, uint16_t cm,
			const std::array<uint8_t, 4>* w0, const std::array<uint8_t, 4>* w1, const uint8_t* painted);

		bool m_StrokeActive = false;
		std::vector<TerrainChunkV2> m_StrokeSnapshot;
		std::vector<TerrainStrokeUndoRecord> m_UndoStack;
		std::vector<TerrainStrokeUndoRecord> m_RedoStack;
	};

} // namespace TomCat
