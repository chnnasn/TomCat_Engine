#pragma once

#include <glm/glm.hpp>
#include <array>
#include <span>
#include <string>
#include <vector>

#include "TomCat/Core/Base.h"
#include "TomCat/Renderer/Buffer.h"
#include "TomCat/Renderer/VertexArray.h"

namespace TomCat {

    struct SkinWeights;
	struct Vertex
	{
		glm::vec3 Position{ 0.0f };
		glm::vec3 Normal{ 0.0f, 0.0f, 1.0f };
		glm::vec2 TexCoord{ 0.0f };
        glm::vec4 Tangent{1,0,0,1};
		glm::vec2 TexCoord2{ 0.0f };

		Vertex() = default;
		Vertex(const glm::vec3& position, const glm::vec3& normal, const glm::vec2& texCoord, const glm::vec4& tangent = {1,0,0,1})
			: Position(position), Normal(normal), TexCoord(texCoord), Tangent(tangent), TexCoord2(texCoord) {}
		Vertex(const glm::vec3& position, const glm::vec3& normal, const glm::vec2& texCoord, const glm::vec4& tangent, const glm::vec2& texCoord2)
			: Position(position), Normal(normal), TexCoord(texCoord), Tangent(tangent), TexCoord2(texCoord2) {}
	};

    // Persisted values: 2 retains the original XY "Plane" geometry in old scenes.
    enum class MeshPrimitive : int32_t { None = 0, Cube = 1, Quad = 2, Sphere = 3, Capsule = 4, Cylinder = 5, Plane = 6 };

	class Mesh
	{
	public:
		static Ref<Mesh> Create(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices);
		static Ref<Mesh> Create(const Ref<VertexBuffer>& vertexBuffer, const Ref<std::vector<glm::vec3>>& positions, const std::vector<uint32_t>& indices);
		static Ref<Mesh> LoadOBJ(const std::string& filepath);
        static bool GeneratePrimitive(MeshPrimitive type, std::vector<Vertex>& vertices, std::vector<uint32_t>& indices);
        static Ref<Mesh> CreatePrimitive(MeshPrimitive type);
        static Ref<Mesh> GetSharedPrimitive(MeshPrimitive type);
        static void ClearSharedPrimitives();
        bool IsSolidCube() const { return m_SolidCube; }
        uint64_t GetGeometryRevision() const { return m_GeometryRevision; }
        uint32_t GetVertexCount() const { return m_VertexCount; }
        Ref<IndexBuffer> GetLodBuffer(unsigned lod) const { return lod ? m_LodBuffers.at(lod-1) : m_VertexArray->GetIndexBuffer(); }
        bool IsClosedPrimitive() const { return m_ClosedPrimitive; }
        Ref<VertexArray> GetInstancedArray(const Ref<VertexBuffer>& instances, unsigned lod = 0, bool skinned = false);
        void SetSkin(const Ref<VertexBuffer>& weights) { m_Skin=weights; m_InstancedArrays={}; m_SkinnedInstancedArrays={}; }
        const Ref<VertexBuffer>& GetSkin() const { return m_Skin; }
        bool HasSkin() const {return bool(m_Skin);}
        void SetLods(const std::vector<std::vector<uint32_t>>& levels);
        unsigned GetLodCount() const { return 1 + static_cast<unsigned>(m_LodBuffers.size()); }
        static Ref<Mesh> CreateSphere();
        static Ref<Mesh> CreateCapsule();
        static Ref<Mesh> CreateCylinder();
        static Ref<Mesh> CreateQuad(float width = 1.0f, float height = 1.0f);
        static Ref<Mesh> CreateGroundPlane(float width = 10.0f, float depth = 10.0f);
		static Ref<Mesh> CreateCube(float size = 1.0f);
        // Legacy XY plane API. Prefer CreateQuad or CreateGroundPlane in new code.
		static Ref<Mesh> CreatePlane(float width = 1.0f, float height = 1.0f);

		const std::string& GetName() const { return m_Name; }
		void SetName(const std::string& name) { m_Name = name; }

		const Ref<VertexArray>& GetVertexArray() const { return m_VertexArray; }
		const Ref<std::vector<Vertex>>& GetVertices() const { return m_Vertices; }
		void SetCpuVertices(const Ref<std::vector<Vertex>>& vertices) { m_Vertices = vertices; }
		const std::vector<uint32_t>& GetTriangleIndices() const { return m_TriangleIndices; }
		uint32_t GetIndexCount(unsigned lod = 0) const { return lod ? m_LodBuffers.at(lod - 1)->GetCount() : m_IndexCount; }
        // direction is the world unit ray transformed into local space. Keeping its
        // length preserves hit distances under nonuniform scale.
        bool IntersectRay(glm::dvec3 origin, glm::dvec3 direction, double& distance, glm::dvec3& normal,
            std::span<const SkinWeights> skin={}, std::span<const glm::mat4> palette={}) const;
        bool GetBounds(glm::vec3& minimum, glm::vec3& maximum) const
        {
            if (m_IndexCount == 0) return false;
            minimum = m_BoundsMinimum;
            maximum = m_BoundsMaximum;
            return true;
        }

		Mesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices);
		Mesh(const Ref<VertexBuffer>& vertexBuffer, const Ref<std::vector<glm::vec3>>& positions, const std::vector<uint32_t>& indices);

	private:
        Ref<VertexBuffer> m_Skin;
        Ref<std::vector<glm::vec3>> m_Positions;
        Ref<std::vector<Vertex>> m_Vertices;
        std::vector<uint32_t> m_TriangleIndices;
		Ref<VertexArray> m_VertexArray;
        std::array<Ref<VertexArray>, 4> m_InstancedArrays;
        std::array<Ref<VertexArray>, 4> m_SkinnedInstancedArrays;
        std::vector<Ref<IndexBuffer>> m_LodBuffers;
        bool m_ClosedPrimitive = false, m_SolidCube = false;
        uint64_t m_GeometryRevision = 0;
        uint32_t m_VertexCount = 0;
		uint32_t m_IndexCount = 0;
        glm::vec3 m_BoundsMinimum{0.0f};
        glm::vec3 m_BoundsMaximum{0.0f};
		std::string m_Name;
	};

}
