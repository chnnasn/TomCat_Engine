#include "tcpch.h"
#include "MeshColliderAsset.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>

namespace TomCat {

	namespace {

		bool IsFiniteVec3(const glm::vec3& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
		}

		bool IsFiniteQuat(const glm::quat& q)
		{
			return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
		}

		uint64_t HashCombine64(uint64_t seed, uint64_t value) noexcept
		{
			return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
		}

		uint64_t HashFloat64(uint64_t seed, float value) noexcept
		{
			const float norm = (value == 0.0f) ? 0.0f : value;
			uint32_t bits = 0;
			std::memcpy(&bits, &norm, sizeof(bits));
			return HashCombine64(seed, bits);
		}

		bool ReadVec3(const YAML::Node& node, glm::vec3& out)
		{
			if (!node || !node.IsSequence() || node.size() != 3)
				return false;
			out.x = node[0].as<float>();
			out.y = node[1].as<float>();
			out.z = node[2].as<float>();
			return IsFiniteVec3(out);
		}

		bool ReadQuat(const YAML::Node& node, glm::quat& out)
		{
			if (!node || !node.IsSequence() || node.size() != 4)
				return false;
			// Stored as [x, y, z, w].
			out.x = node[0].as<float>();
			out.y = node[1].as<float>();
			out.z = node[2].as<float>();
			out.w = node[3].as<float>();
			if (!IsFiniteQuat(out))
				return false;
			const float len = glm::length(out);
			if (len <= 1e-5f)
				return false;
			out /= len;
			return true;
		}

	}

	const char* MeshColliderShapeKindToString(MeshColliderShapeKind kind) noexcept
	{
		switch (kind)
		{
		case MeshColliderShapeKind::Box: return "Box";
		case MeshColliderShapeKind::Sphere: return "Sphere";
		case MeshColliderShapeKind::Capsule: return "Capsule";
		case MeshColliderShapeKind::ConvexHull: return "ConvexHull";
		case MeshColliderShapeKind::TriangleMesh: return "TriangleMesh";
		}
		return "Box";
	}

	bool MeshColliderShapeKindFromString(std::string_view text, MeshColliderShapeKind& out) noexcept
	{
		if (text == "Box") { out = MeshColliderShapeKind::Box; return true; }
		if (text == "Sphere") { out = MeshColliderShapeKind::Sphere; return true; }
		if (text == "Capsule") { out = MeshColliderShapeKind::Capsule; return true; }
		if (text == "ConvexHull") { out = MeshColliderShapeKind::ConvexHull; return true; }
		if (text == "TriangleMesh") { out = MeshColliderShapeKind::TriangleMesh; return true; }
		return false;
	}

	bool MeshColliderAsset::ContainsTriangleMesh() const noexcept
	{
		for (const auto& s : Shapes)
			if (s.Kind == MeshColliderShapeKind::TriangleMesh)
				return true;
		return false;
	}

	uint64_t MeshColliderAsset::AllocateNextShapeId() const noexcept
	{
		uint64_t next = 1;
		for (const auto& s : Shapes)
			next = std::max(next, s.ShapeId + 1);
		return next;
	}

	uint64_t MeshColliderAsset::ComputeGeometryHash() const noexcept
	{
		uint64_t h = 14695981039346656037ULL;
		h = HashCombine64(h, Version);
		h = HashCombine64(h, static_cast<uint64_t>(SourceMesh));
		h = HashCombine64(h, Shapes.size());
		for (const auto& s : Shapes)
		{
			h = HashCombine64(h, s.ShapeId);
			h = HashCombine64(h, static_cast<uint64_t>(s.Kind));
			h = HashFloat64(h, s.Center.x);
			h = HashFloat64(h, s.Center.y);
			h = HashFloat64(h, s.Center.z);
			h = HashFloat64(h, s.Rotation.x);
			h = HashFloat64(h, s.Rotation.y);
			h = HashFloat64(h, s.Rotation.z);
			h = HashFloat64(h, s.Rotation.w);
			h = HashFloat64(h, s.HalfExtents.x);
			h = HashFloat64(h, s.HalfExtents.y);
			h = HashFloat64(h, s.HalfExtents.z);
			h = HashFloat64(h, s.Radius);
			h = HashFloat64(h, s.CylinderHalfHeight);
			h = HashCombine64(h, s.AllParts ? 1ULL : 0ULL);
			h = HashCombine64(h, s.PartSignature);
			h = HashCombine64(h, s.HullPoints.size());
			for (const auto& pt : s.HullPoints)
			{
				h = HashFloat64(h, pt.x);
				h = HashFloat64(h, pt.y);
				h = HashFloat64(h, pt.z);
			}
		}
		return h;
	}

	bool MeshColliderAsset::Validate(std::string& error) const
	{
		error.clear();
		if (Version != CurrentVersion)
		{
			error = "Unsupported .tccollider version: " + std::to_string(Version);
			return false;
		}
		if (Shapes.empty())
		{
			error = "MeshColliderAsset must contain at least one collider shape.";
			return false;
		}

		std::unordered_set<uint64_t> ids;
		bool hasTriangleMesh = false;
		for (size_t i = 0; i < Shapes.size(); ++i)
		{
			const auto& s = Shapes[i];
			const std::string prefix = "Shape[" + std::to_string(i) + "] ('" + s.Name + "'): ";
			if (s.ShapeId == 0)
			{
				error = prefix + "ShapeId must be non-zero.";
				return false;
			}
			if (!ids.insert(s.ShapeId).second)
			{
				error = prefix + "Duplicate ShapeId " + std::to_string(s.ShapeId) + ".";
				return false;
			}
			if (!IsFiniteVec3(s.Center))
			{
				error = prefix + "Center contains non-finite values.";
				return false;
			}
			if (!IsFiniteQuat(s.Rotation) || glm::length(s.Rotation) <= 1e-5f)
			{
				error = prefix + "Rotation must be a valid finite quaternion.";
				return false;
			}
			switch (s.Kind)
			{
			case MeshColliderShapeKind::Box:
				if (!IsFiniteVec3(s.HalfExtents) || s.HalfExtents.x <= 0.0f || s.HalfExtents.y <= 0.0f || s.HalfExtents.z <= 0.0f)
				{
					error = prefix + "Box HalfExtents must be strictly positive and finite.";
					return false;
				}
				break;
			case MeshColliderShapeKind::Sphere:
				if (!std::isfinite(s.Radius) || s.Radius <= 0.0f)
				{
					error = prefix + "Sphere Radius must be strictly positive and finite.";
					return false;
				}
				break;
			case MeshColliderShapeKind::Capsule:
				if (!std::isfinite(s.Radius) || s.Radius <= 0.0f)
				{
					error = prefix + "Capsule Radius must be strictly positive and finite.";
					return false;
				}
				if (!std::isfinite(s.CylinderHalfHeight) || s.CylinderHalfHeight < 0.0f)
				{
					error = prefix + "Capsule CylinderHalfHeight must be non-negative and finite.";
					return false;
				}
				break;
			case MeshColliderShapeKind::ConvexHull:
				if (static_cast<uint64_t>(SourceMesh) == 0 && s.HullPoints.size() < 4)
				{
					error = prefix + "ConvexHull requires a valid SourceMesh handle or at least 4 hull points.";
					return false;
				}
				for (const auto& pt : s.HullPoints)
				{
					if (!IsFiniteVec3(pt))
					{
						error = prefix + "HullPoints contains non-finite coordinates.";
						return false;
					}
				}
				break;
			case MeshColliderShapeKind::TriangleMesh:
				hasTriangleMesh = true;
				if (static_cast<uint64_t>(SourceMesh) == 0)
				{
					error = prefix + "TriangleMesh requires a valid SourceMesh handle.";
					return false;
				}
				break;
			}
		}

		if (hasTriangleMesh && Shapes.size() > 1)
		{
			error = "TriangleMesh shapes cannot be combined in a compound collider; use a single TriangleMesh shape or primitives/convex hulls.";
			return false;
		}
		return true;
	}

	bool MeshColliderAsset::Encode(std::string& text, std::string& error) const
	{
		if (!Validate(error))
			return false;
		YAML::Node root;
		YAML::Node doc = root["TomCatMeshCollider"];
		doc["Version"] = Version;
		doc["SourceMesh"] = static_cast<uint64_t>(SourceMesh);
		YAML::Node shapesNode(YAML::NodeType::Sequence);
		for (const auto& s : Shapes)
		{
			YAML::Node n;
			n["ShapeId"] = s.ShapeId;
			n["Name"] = s.Name;
			n["Kind"] = MeshColliderShapeKindToString(s.Kind);
			n["Center"] = std::vector<float>{ s.Center.x, s.Center.y, s.Center.z };
			const glm::quat q = glm::normalize(s.Rotation);
			n["Rotation"] = std::vector<float>{ q.x, q.y, q.z, q.w };
			n["HalfExtents"] = std::vector<float>{ s.HalfExtents.x, s.HalfExtents.y, s.HalfExtents.z };
			n["Radius"] = s.Radius;
			n["CylinderHalfHeight"] = s.CylinderHalfHeight;
			n["AllParts"] = s.AllParts;
			if (!s.PartNodePath.empty()) n["PartNodePath"] = s.PartNodePath;
			if (!s.PartOriginalName.empty()) n["PartOriginalName"] = s.PartOriginalName;
			if (s.PartSignature != 0) n["PartSignature"] = s.PartSignature;
			if (s.PartIndexHint >= 0) n["PartIndexHint"] = s.PartIndexHint;
			if (!s.HullPoints.empty())
			{
				YAML::Node pts(YAML::NodeType::Sequence);
				for (const auto& p : s.HullPoints)
					pts.push_back(std::vector<float>{ p.x, p.y, p.z });
				n["HullPoints"] = pts;
			}
			shapesNode.push_back(n);
		}
		doc["Shapes"] = shapesNode;
		YAML::Emitter out;
		out << root;
		text = out.c_str();
		return true;
	}

	bool MeshColliderAsset::Decode(std::string_view text, MeshColliderAsset& out, std::string& error)
	{
		error.clear();
		try
		{
			const YAML::Node root = YAML::Load(std::string(text));
			if (!root || !root.IsMap() || !root["TomCatMeshCollider"] || !root["TomCatMeshCollider"].IsMap())
			{
				error = "Missing TomCatMeshCollider root node.";
				return false;
			}
			const YAML::Node doc = root["TomCatMeshCollider"];
			MeshColliderAsset parsed;
			parsed.Version = doc["Version"] ? doc["Version"].as<uint32_t>() : 0u;
			parsed.SourceMesh = AssetHandle(doc["SourceMesh"] ? doc["SourceMesh"].as<uint64_t>() : 0ULL);
			const YAML::Node shapesNode = doc["Shapes"];
			if (!shapesNode || !shapesNode.IsSequence())
			{
				error = "TomCatMeshCollider.Shapes must be a sequence.";
				return false;
			}
			for (size_t i = 0; i < shapesNode.size(); ++i)
			{
				const YAML::Node n = shapesNode[i];
				if (!n.IsMap())
				{
					error = "Shape entry is not a map.";
					return false;
				}
				MeshColliderShapeDesc s;
				s.ShapeId = n["ShapeId"] ? n["ShapeId"].as<uint64_t>() : 0ULL;
				if (n["Name"]) s.Name = n["Name"].as<std::string>();
				if (!n["Kind"] || !MeshColliderShapeKindFromString(n["Kind"].as<std::string>(), s.Kind))
				{
					error = "Unknown or missing collider shape Kind.";
					return false;
				}
				if (n["Center"] && !ReadVec3(n["Center"], s.Center))
				{
					error = "Invalid Center vector in .tccollider.";
					return false;
				}
				if (n["Rotation"] && !ReadQuat(n["Rotation"], s.Rotation))
				{
					error = "Invalid Rotation quaternion in .tccollider.";
					return false;
				}
				if (n["HalfExtents"] && !ReadVec3(n["HalfExtents"], s.HalfExtents))
				{
					error = "Invalid HalfExtents vector in .tccollider.";
					return false;
				}
				if (n["Radius"]) s.Radius = n["Radius"].as<float>();
				if (n["CylinderHalfHeight"]) s.CylinderHalfHeight = n["CylinderHalfHeight"].as<float>();
				if (n["AllParts"]) s.AllParts = n["AllParts"].as<bool>();
				if (n["PartNodePath"]) s.PartNodePath = n["PartNodePath"].as<std::string>();
				if (n["PartOriginalName"]) s.PartOriginalName = n["PartOriginalName"].as<std::string>();
				if (n["PartSignature"]) s.PartSignature = n["PartSignature"].as<uint64_t>();
				if (n["PartIndexHint"]) s.PartIndexHint = n["PartIndexHint"].as<int32_t>();
				if (n["HullPoints"] && n["HullPoints"].IsSequence())
				{
					s.HullPoints.reserve(n["HullPoints"].size());
					for (const auto& ptNode : n["HullPoints"])
					{
						glm::vec3 pt{};
						if (!ReadVec3(ptNode, pt))
						{
							error = "Invalid HullPoints entry in .tccollider.";
							return false;
						}
						s.HullPoints.push_back(pt);
					}
				}
				parsed.Shapes.push_back(std::move(s));
			}
			if (!parsed.Validate(error))
				return false;
			out = std::move(parsed);
			return true;
		}
		catch (const std::exception& ex)
		{
			error = ex.what();
			return false;
		}
	}

	bool MeshColliderAsset::VisitAssetReferences(const AuthoringAssetReferenceVisitor& visit) const
	{
		if (static_cast<uint64_t>(SourceMesh) != 0)
		{
			AuthoringAssetReference ref;
			ref.Handle = SourceMesh;
			ref.ExpectedType = AssetType::Mesh;
			ref.PropertyPath = "TomCatMeshCollider.SourceMesh";
			if (!visit(ref))
				return false;
		}
		return true;
	}

	MeshColliderAsset MeshColliderAsset::FitPartBoxes(const MeshArtifact& mesh, AssetHandle sourceMesh)
	{
		MeshColliderAsset asset;
		asset.SourceMesh = sourceMesh;
		const auto report = InspectMeshArtifactDiagnostics(mesh);
		uint64_t nextId = 1;
		for (const auto& part : report.Parts)
		{
			if (part.IndexCount < 3)
				continue;
			const glm::vec3 lo(part.BoundsMin[0], part.BoundsMin[1], part.BoundsMin[2]);
			const glm::vec3 hi(part.BoundsMax[0], part.BoundsMax[1], part.BoundsMax[2]);
			const glm::vec3 center = 0.5f * (lo + hi);
			const glm::vec3 half = glm::max(0.5f * (hi - lo), glm::vec3(0.02f));

			MeshColliderShapeDesc shape;
			shape.ShapeId = nextId++;
			shape.Name = part.Name;
			shape.Kind = MeshColliderShapeKind::Box;
			shape.Center = center;
			shape.Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			shape.HalfExtents = half;
			shape.Radius = std::max({ half.x, half.y, half.z });
			shape.CylinderHalfHeight = std::max(0.0f, half.y - std::min(half.x, half.z));
			shape.AllParts = report.Parts.size() <= 1;
			shape.PartNodePath = part.Name;
			shape.PartOriginalName = part.Name;
			shape.PartSignature = part.Signature;
			shape.PartIndexHint = static_cast<int32_t>(part.PartIndex);
			asset.Shapes.push_back(std::move(shape));
		}
		if (asset.Shapes.empty())
		{
			MeshColliderShapeDesc fallback;
			fallback.ShapeId = 1;
			fallback.Name = "Box";
			fallback.Kind = MeshColliderShapeKind::Box;
			fallback.HalfExtents = glm::vec3(0.5f);
			asset.Shapes.push_back(std::move(fallback));
		}
		return asset;
	}

	MeshColliderAsset MeshColliderAsset::FitSingleConvexHull(const MeshArtifact& mesh, AssetHandle sourceMesh)
	{
		MeshColliderAsset asset;
		asset.SourceMesh = sourceMesh;
		const auto report = InspectMeshArtifactDiagnostics(mesh);
		const glm::vec3 lo(report.BoundsMin[0], report.BoundsMin[1], report.BoundsMin[2]);
		const glm::vec3 hi(report.BoundsMax[0], report.BoundsMax[1], report.BoundsMax[2]);
		MeshColliderShapeDesc shape;
		shape.ShapeId = 1;
		shape.Name = "ConvexHull";
		shape.Kind = MeshColliderShapeKind::ConvexHull;
		shape.Center = glm::vec3(0.0f);
		shape.Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		shape.HalfExtents = glm::max(0.5f * (hi - lo), glm::vec3(0.02f));
		shape.Radius = std::max(0.02f, 0.5f * glm::length(hi - lo));
		shape.AllParts = true;
		asset.Shapes.push_back(std::move(shape));
		return asset;
	}

	MeshColliderAsset MeshColliderAsset::FitTriangleMesh(const MeshArtifact& mesh, AssetHandle sourceMesh)
	{
		MeshColliderAsset asset;
		asset.SourceMesh = sourceMesh;
		const auto report = InspectMeshArtifactDiagnostics(mesh);
		const glm::vec3 lo(report.BoundsMin[0], report.BoundsMin[1], report.BoundsMin[2]);
		const glm::vec3 hi(report.BoundsMax[0], report.BoundsMax[1], report.BoundsMax[2]);
		MeshColliderShapeDesc shape;
		shape.ShapeId = 1;
		shape.Name = "TriangleMesh";
		shape.Kind = MeshColliderShapeKind::TriangleMesh;
		shape.Center = glm::vec3(0.0f);
		shape.Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		shape.HalfExtents = glm::max(0.5f * (hi - lo), glm::vec3(0.02f));
		shape.AllParts = true;
		asset.Shapes.push_back(std::move(shape));
		return asset;
	}

	MeshPartMatchResult MeshColliderAsset::MatchMeshPart(const MeshArtifact& mesh, const MeshColliderShapeDesc& shape)
	{
		MeshPartMatchResult result;
		if (shape.AllParts)
		{
			result.Matched = true;
			result.PartIndex = -1;
			return result;
		}
		const auto report = InspectMeshArtifactDiagnostics(mesh);
		// 1. Prefer exact geometry signature match.
		if (shape.PartSignature != 0)
		{
			std::vector<int32_t> sigMatches;
			for (const auto& p : report.Parts)
				if (p.Signature == shape.PartSignature)
					sigMatches.push_back(static_cast<int32_t>(p.PartIndex));
			if (sigMatches.size() == 1)
			{
				result.Matched = true;
				result.PartIndex = sigMatches[0];
				return result;
			}
			if (sigMatches.size() > 1)
			{
				// Narrow down using node path / original name if available.
				for (int32_t idx : sigMatches)
				{
					const auto& p = report.Parts[static_cast<size_t>(idx)];
					if (!shape.PartNodePath.empty() && p.Name == shape.PartNodePath)
					{
						result.Matched = true;
						result.PartIndex = idx;
						return result;
					}
				}
				result.Ambiguous = true;
				result.Diagnostic = "Multiple mesh parts share the same geometry signature; explicit rebind required.";
				return result;
			}
		}
		// 2. Match by node path / original name if unambiguous.
		const std::string targetName = !shape.PartNodePath.empty() ? shape.PartNodePath : shape.PartOriginalName;
		if (!targetName.empty())
		{
			std::vector<int32_t> nameMatches;
			for (const auto& p : report.Parts)
				if (p.Name == targetName)
					nameMatches.push_back(static_cast<int32_t>(p.PartIndex));
			if (nameMatches.size() == 1)
			{
				result.Matched = true;
				result.PartIndex = nameMatches[0];
				return result;
			}
			if (nameMatches.size() > 1)
			{
				result.Ambiguous = true;
				result.Diagnostic = "Part name '" + targetName + "' is ambiguous after reimport; explicit rebind required.";
				return result;
			}
		}
		result.Matched = false;
		result.Diagnostic = "Bound mesh part could not be uniquely matched after reimport; rebind required.";
		return result;
	}

	bool MeshColliderAsset::ExtractShapeMeshGeometry(
		const MeshArtifact& mesh, const MeshColliderShapeDesc& shape,
		std::vector<glm::vec3>& outVertices, std::vector<uint32_t>& outIndices, std::string& error)
	{
		outVertices.clear();
		outIndices.clear();
		error.clear();

		const uint32_t vCount = mesh.GetVertexCount();
		const uint32_t iCount = mesh.GetIndexCount();
		if (vCount == 0 || iCount < 3)
		{
			error = "Source mesh has no geometry.";
			return false;
		}

		uint32_t firstIndex = 0;
		uint32_t indexCount = iCount;
		if (!shape.AllParts)
		{
			const auto match = MatchMeshPart(mesh, shape);
			if (!match.Matched || match.PartIndex < 0)
			{
				error = match.Diagnostic.empty() ? "Source mesh part not found." : match.Diagnostic;
				return false;
			}
			const auto& parts = mesh.GetParts();
			if (static_cast<size_t>(match.PartIndex) < parts.size())
			{
				firstIndex = parts[static_cast<size_t>(match.PartIndex)].FirstIndex;
				indexCount = parts[static_cast<size_t>(match.PartIndex)].IndexCount;
			}
		}

		outVertices.resize(vCount);
		for (uint32_t i = 0; i < vCount; ++i)
		{
			MeshArtifactVertex v;
			if (!mesh.DecodeVertex(i, v))
			{
				error = "Failed to decode vertex from source mesh.";
				return false;
			}
			outVertices[i] = glm::vec3(v.Position[0], v.Position[1], v.Position[2]);
		}

		const uint32_t endIdx = std::min(iCount, firstIndex + indexCount);
		outIndices.reserve(endIdx - firstIndex);
		for (uint32_t i = firstIndex; i < endIdx; ++i)
		{
			uint32_t idx = 0;
			if (!mesh.DecodeIndex(i, idx) || idx >= vCount)
			{
				error = "Failed to decode index from source mesh.";
				return false;
			}
			outIndices.push_back(idx);
		}
		if (outIndices.size() < 3)
		{
			error = "Selected mesh part has fewer than 3 indices.";
			return false;
		}
		return true;
	}

}
