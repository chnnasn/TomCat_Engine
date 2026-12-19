#pragma once

#include "Asset.h"
#include "SkeletonArtifact.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace TomCat {

	inline constexpr uint32_t MeshArtifactUV2VertexStride = sizeof(float) * 14;
	inline constexpr uint32_t MeshArtifactVertexStride = sizeof(float) * 12;
	inline constexpr uint32_t LegacyMeshArtifactVertexStride = sizeof(float) * 8;

	struct MeshArtifactVertex
	{
		std::array<float, 3> Position{};
		std::array<float, 3> Normal{};
		std::array<float, 2> TexCoord{};
		std::array<float, 4> Tangent{1,0,0,1};
		std::array<float, 2> TexCoord2{};
	};

	struct LightmapUVValidation
	{
		bool Valid = false;
		bool HasOutOfBounds = false;
		bool HasDegenerateTriangles = false;
		bool HasOverlap = false;
		float MinMargin = 0.0f;
		std::vector<uint32_t> OutOfBoundsTriangles;
		std::vector<uint32_t> DegenerateTriangles;
		std::vector<uint32_t> OverlapTriangles;
	};

	struct MeshLodDiagnostic
	{
		uint32_t Level = 0;
		uint32_t TargetTriangles = 0;
		uint32_t ActualTriangles = 0;
		uint32_t ActualIndices = 0;
		bool Present = false;
		std::string Note;
	};

	struct MeshPartDiagnostic
	{
		uint32_t PartIndex = 0;
		std::string Name;
		uint32_t FirstIndex = 0;
		uint32_t IndexCount = 0;
		uint32_t TriangleCount = 0;
		uint64_t Signature = 0;
		std::array<float, 3> BoundsMin{ 0.0f, 0.0f, 0.0f };
		std::array<float, 3> BoundsMax{ 0.0f, 0.0f, 0.0f };
		std::vector<MeshLodDiagnostic> Lods;
		std::string LodSkipReason;
	};

	struct MeshArtifactDiagnosticReport
	{
		uint32_t VertexCount = 0;
		uint32_t IndexCount = 0;
		uint32_t TriangleCount = 0;
		uint32_t VertexStride = LegacyMeshArtifactVertexStride;
		bool HasUV2 = false;
		bool HasValidTangents = false;
		std::string TangentUnavailableReason;
		std::array<float, 3> BoundsMin{ 0.0f, 0.0f, 0.0f };
		std::array<float, 3> BoundsMax{ 0.0f, 0.0f, 0.0f };
		std::vector<MeshPartDiagnostic> Parts;
		LightmapUVValidation UV2Validation;
	};

	struct MeshArtifactView
	{
		uint32_t VertexStride = LegacyMeshArtifactVertexStride;
		uint32_t VertexCount = 0;
		uint32_t IndexCount = 0;
		bool HasUV2 = false;
		std::span<const uint8_t> PackedVertices;
		std::span<const uint8_t> PackedIndices;

		[[nodiscard]] bool DecodeVertex(uint32_t index,
			MeshArtifactVertex& vertex) const noexcept;
		[[nodiscard]] bool DecodeIndex(uint32_t index,
			uint32_t& value) const noexcept;
	};

	using MeshLodIndices = std::vector<std::vector<uint32_t>>;

    struct MeshArtifactMaterial {
        float Metallic=0, Roughness=.5f, NormalScale=1, AlphaCutoff=.5f;
        std::array<float,3> Emission{};
        uint32_t Mode=0;
        bool DoubleSided=false;
        std::array<std::vector<uint8_t>,4> Maps; // normal, metallic-roughness, occlusion, emissive
    };
	struct MeshArtifactPart
	{
		uint32_t FirstIndex = 0;
		uint32_t IndexCount = 0;
		std::array<float, 4> Color{1, 1, 1, 1};
		std::vector<uint8_t> Texture;
        bool HasPBR=false;
        MeshArtifactMaterial Material;
	};

	struct MeshArtifactMorphTarget
	{
		std::string Name;
		std::vector<std::array<float, 3>> PositionDeltas;
		std::vector<std::array<float, 3>> NormalDeltas;
	};

	// Owning packed mesh. Vertex/index spans returned by this object remain valid
	// until the object is moved, assigned or destroyed.
	class MeshArtifact
	{
	public:
        const SkeletonArtifact& GetSkeleton() const {return m_Skeleton;}
		const MeshLodIndices& GetLods(size_t part = 0) const {
			static const MeshLodIndices empty;
			return part < m_Lods.size() ? m_Lods[part] : empty;
		}
		const std::vector<MeshArtifactPart>& GetParts() const { return m_Parts; }
		const std::vector<MeshArtifactMorphTarget>& GetMorphTargets() const { return m_MorphTargets; }
		[[nodiscard]] uint32_t GetVertexCount() const noexcept { return m_VertexCount; }
		[[nodiscard]] uint32_t GetIndexCount() const noexcept { return m_IndexCount; }
		[[nodiscard]] uint32_t GetVertexStride() const noexcept { return m_VertexStride; }
		[[nodiscard]] bool HasUV2() const noexcept { return m_HasUV2; }
		[[nodiscard]] std::span<const uint8_t> GetPackedVertices() const noexcept;
		[[nodiscard]] std::span<const uint8_t> GetPackedIndices() const noexcept;
		[[nodiscard]] bool DecodeVertex(uint32_t index,
			MeshArtifactVertex& vertex) const noexcept;
		[[nodiscard]] bool DecodeIndex(uint32_t index,
			uint32_t& value) const noexcept;

	private:
		friend bool DecodeMeshArtifact(std::vector<uint8_t> bytes,
			MeshArtifact& artifact, std::string& error);
        SkeletonArtifact m_Skeleton;
		std::vector<uint8_t> m_Bytes;
		std::vector<MeshArtifactPart> m_Parts;
		std::vector<MeshArtifactMorphTarget> m_MorphTargets;
		std::vector<MeshLodIndices> m_Lods;
		std::vector<std::array<float,4>> m_LegacyTangents;
		uint32_t m_VertexStride = LegacyMeshArtifactVertexStride;
		uint32_t m_VertexCount = 0;
		uint32_t m_IndexCount = 0;
		uint32_t m_VertexOffset = 0;
		uint32_t m_IndexOffset = 0;
		bool m_HasUV2 = false;
	};

	[[nodiscard]] LightmapUVValidation ValidateLightmapUV2(
		std::span<const MeshArtifactVertex> vertices,
		std::span<const uint32_t> indices,
		uint32_t gridResolution = 64);
	[[nodiscard]] MeshArtifactDiagnosticReport InspectMeshArtifactDiagnostics(
		const MeshArtifact& artifact, uint32_t uvGridResolution = 64);
	void GenerateLightmapUV2(
		std::vector<MeshArtifactVertex>& vertices,
		std::vector<uint32_t>& indices,
		float margin = 0.02f,
		bool allowVertexSplit = true);

	[[nodiscard]] bool IsMeshArtifact(std::span<const uint8_t> bytes);
	[[nodiscard]] bool ParseMeshArtifact(std::span<const uint8_t> bytes,
		MeshArtifactView& artifact, std::string& error);
	// Takes the artifact bytes by value so async loaders can move their buffer
	// directly into the owning mesh without a second bulk allocation.
	[[nodiscard]] bool DecodeMeshArtifact(std::vector<uint8_t> bytes,
		MeshArtifact& artifact, std::string& error);
	[[nodiscard]] bool CollectModelDependencies(std::span<const uint8_t> source,
		const std::filesystem::path& sourcePath, std::vector<std::filesystem::path>& paths, std::string& error);
	[[nodiscard]] bool BuildMeshArtifact(std::span<const uint8_t> source,
		const std::filesystem::path& sourcePath,
		std::vector<uint8_t>& artifact, std::string& error);
	[[nodiscard]] bool BuildMeshArtifact(std::span<const uint8_t> source,
		const std::filesystem::path& sourcePath,
		const AssetImportSettings& settings,
		std::vector<uint8_t>& artifact, std::string& error);

}
