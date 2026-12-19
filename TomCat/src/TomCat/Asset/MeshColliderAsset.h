#pragma once

#include "Advanced2DAuthoringAssets.h"
#include "MeshArtifact.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace TomCat {

	enum class MeshColliderShapeKind : uint8_t
	{
		Box = 0,
		Sphere = 1,
		Capsule = 2,
		ConvexHull = 3,
		TriangleMesh = 4
	};

	[[nodiscard]] const char* MeshColliderShapeKindToString(MeshColliderShapeKind kind) noexcept;
	[[nodiscard]] bool MeshColliderShapeKindFromString(std::string_view text, MeshColliderShapeKind& out) noexcept;

	struct MeshColliderShapeDesc
	{
		uint64_t ShapeId = 1;
		std::string Name = "Shape";
		MeshColliderShapeKind Kind = MeshColliderShapeKind::Box;

		// Local space relative to imported mesh origin.
		glm::vec3 Center{ 0.0f };
		glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };

		// Box: HalfExtents (>0). Sphere: Radius (>0).
		// Capsule: Radius (>0), CylinderHalfHeight (>=0); total height = 2 * (CylinderHalfHeight + Radius).
		glm::vec3 HalfExtents{ 0.5f, 0.5f, 0.5f };
		float Radius = 0.5f;
		float CylinderHalfHeight = 0.5f;

		// Source mesh part binding (stable node path / original name / geometry signature; index is hint only).
		bool AllParts = true;
		std::string PartNodePath;
		std::string PartOriginalName;
		uint64_t PartSignature = 0;
		int32_t PartIndexHint = -1;

		// Optional cached local-space hull vertices for ConvexHull shapes (rebuilt from SourceMesh if empty).
		std::vector<glm::vec3> HullPoints;

		[[nodiscard]] float GetCapsuleTotalHeight() const noexcept
		{
			return 2.0f * (std::max(0.0f, CylinderHalfHeight) + std::max(0.0f, Radius));
		}

		bool operator==(const MeshColliderShapeDesc&) const = default;
	};

	struct MeshPartMatchResult
	{
		bool Matched = false;
		bool Ambiguous = false;
		int32_t PartIndex = -1;
		std::string Diagnostic;
	};

	struct MeshColliderAsset
	{
		static constexpr uint32_t CurrentVersion = 1;

		uint32_t Version = CurrentVersion;
		AssetHandle SourceMesh = AssetHandle(0);
		std::vector<MeshColliderShapeDesc> Shapes;

		bool Validate(std::string& error) const;
		bool Encode(std::string& text, std::string& error) const;
		static bool Decode(std::string_view text, MeshColliderAsset& out, std::string& error);
		bool VisitAssetReferences(const AuthoringAssetReferenceVisitor& visit) const;

		[[nodiscard]] uint64_t ComputeGeometryHash() const noexcept;
		[[nodiscard]] bool ContainsTriangleMesh() const noexcept;
		[[nodiscard]] uint64_t AllocateNextShapeId() const noexcept;

		// Auto-fit helpers shared between Editor and tests.
		static MeshColliderAsset FitPartBoxes(const MeshArtifact& mesh, AssetHandle sourceMesh);
		static MeshColliderAsset FitSingleConvexHull(const MeshArtifact& mesh, AssetHandle sourceMesh);
		static MeshColliderAsset FitTriangleMesh(const MeshArtifact& mesh, AssetHandle sourceMesh);
		static MeshPartMatchResult MatchMeshPart(const MeshArtifact& mesh, const MeshColliderShapeDesc& shape);
		static bool ExtractShapeMeshGeometry(const MeshArtifact& mesh, const MeshColliderShapeDesc& shape,
			std::vector<glm::vec3>& outVertices, std::vector<uint32_t>& outIndices, std::string& error);
	};

}
