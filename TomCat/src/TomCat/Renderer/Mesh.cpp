#include "tcpch.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Asset/MeshArtifact.h"
#include "TomCat/Utils/PathUtils.h"

#include <array>
#include "TomCat/Math/MeshTangents.h"
#include <glm/gtc/constants.hpp>
#include <fstream>
#include <sstream>

namespace TomCat {

	Ref<Mesh> Mesh::Create(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices)
	{
		return CreateRef<Mesh>(vertices, indices);
	}

	Ref<Mesh> Mesh::Create(const Ref<VertexBuffer>& vertexBuffer, const Ref<std::vector<glm::vec3>>& positions, const std::vector<uint32_t>& indices)
	{
		return CreateRef<Mesh>(vertexBuffer, positions, indices);
	}

	Mesh::Mesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices)
	{
        m_Vertices = CreateRef<std::vector<Vertex>>(vertices);
        m_Positions = CreateRef<std::vector<glm::vec3>>();
        m_Positions->reserve(vertices.size());
        for (const auto& vertex : vertices) m_Positions->push_back(vertex.Position);
        m_TriangleIndices = indices;
		m_IndexCount = (uint32_t)indices.size();
        m_VertexCount = static_cast<uint32_t>(vertices.size());
        if (!indices.empty())
        {
            m_BoundsMinimum = m_BoundsMaximum = vertices.at(indices.front()).Position;
            for (uint32_t index : indices)
            {
                const glm::vec3& position = vertices.at(index).Position;
                m_BoundsMinimum = glm::min(m_BoundsMinimum, position);
                m_BoundsMaximum = glm::max(m_BoundsMaximum, position);
            }
        }

		if (RenderCommand::HasRendererAPI())
		{
			m_VertexArray = VertexArray::Create();

			Ref<VertexBuffer> vertexBuffer = VertexBuffer::Create((float*)vertices.data(), (uint32_t)(vertices.size() * sizeof(Vertex)));
			vertexBuffer->SetLayout({
				{ ShaderDataType::Float3, "a_Position" },
				{ ShaderDataType::Float3, "a_Normal"   },
				{ ShaderDataType::Float2, "a_TexCoord" },
				{ ShaderDataType::Float4, "a_Tangent" },
				{ ShaderDataType::Float2, "a_TexCoord2", false, false, 14 }
				});
			m_VertexArray->AddVertexBuffer(vertexBuffer);

			Ref<IndexBuffer> indexBuffer = IndexBuffer::Create((uint32_t*)indices.data(), m_IndexCount);
			m_VertexArray->SetIndexBuffer(indexBuffer);
		}
	}

	Mesh::Mesh(const Ref<VertexBuffer>& vertexBuffer, const Ref<std::vector<glm::vec3>>& positions, const std::vector<uint32_t>& indices)
		: m_Positions(positions), m_TriangleIndices(indices), m_VertexCount(positions ? static_cast<uint32_t>(positions->size()) : 0), m_IndexCount(static_cast<uint32_t>(indices.size()))
	{
        if (m_Positions && !indices.empty())
        {
            m_BoundsMinimum = m_BoundsMaximum = m_Positions->at(indices.front());
            for (uint32_t index : indices)
            {
                const glm::vec3& position = m_Positions->at(index);
                m_BoundsMinimum = glm::min(m_BoundsMinimum, position);
                m_BoundsMaximum = glm::max(m_BoundsMaximum, position);
            }
        }

		m_VertexArray = VertexArray::Create();
		m_VertexArray->AddVertexBuffer(vertexBuffer);
		Ref<IndexBuffer> indexBuffer = IndexBuffer::Create(const_cast<uint32_t*>(indices.data()), m_IndexCount);
		m_VertexArray->SetIndexBuffer(indexBuffer);
	}

    bool Mesh::IntersectRay(glm::dvec3 origin, glm::dvec3 direction, double& distance, glm::dvec3& normal,
        std::span<const SkinWeights> skin, std::span<const glm::mat4> palette) const {
        if (!m_Positions) return false;
        const auto& positions = *m_Positions;
        auto position=[&](uint32_t i)->glm::dvec3 {
            if(palette.empty() || skin.size()!=positions.size()) return positions[i];
            glm::vec4 point(0);
            for(int j=0;j<4;++j) if(skin[i].Weights[j]>0 && skin[i].Bones[j]<palette.size())
                point+=skin[i].Weights[j]*(palette[skin[i].Bones[j]]*glm::vec4(positions[i],1));
            return glm::vec3(point);
        };
        bool hit = false;
        for (size_t i=0;i+2<m_TriangleIndices.size();i+=3) {
            const glm::dvec3 a=position(m_TriangleIndices[i]);
            const glm::dvec3 e1=position(m_TriangleIndices[i+1])-a;
            const glm::dvec3 e2=position(m_TriangleIndices[i+2])-a;
            const auto p=glm::cross(direction,e2);
            const double det=glm::dot(e1,p);
            if (std::abs(det)<=1e-12*glm::length(e1)*glm::length(p)) continue;
            const auto t=origin-a;
            const double u=glm::dot(t,p)/det;
            if (u<0 || u>1) continue;
            const auto q=glm::cross(t,e1);
            const double v=glm::dot(direction,q)/det;
            if(v<0 || u+v>1) continue;
            const double d=glm::dot(e2,q)/det;
            if(d<0 || d>distance) continue;
            distance=d;
            normal=glm::normalize(glm::cross(e1,e2));
            hit=true;
        }
        return hit;
    }

	Ref<Mesh> Mesh::LoadOBJ(const std::string& filepath)
	{
        const std::filesystem::path sourcePath = UTF8ToPath(filepath);
		std::ifstream file(sourcePath, std::ios::binary);
		if (!file)
		{
			TC_Core_Error("Mesh::LoadOBJ: failed to open '{0}'", filepath);
			return nullptr;
		}
		std::vector<uint8_t> source(std::istreambuf_iterator<char>(file), {});
		std::vector<uint8_t> bytes;
		std::string error;
		MeshArtifact artifact;
		if (!BuildMeshArtifact(source, sourcePath, bytes, error)
			|| !DecodeMeshArtifact(std::move(bytes), artifact, error))
		{
			TC_Core_Error("Mesh::LoadOBJ: {0} ({1})", filepath, error);
			return nullptr;
		}
		std::vector<Vertex> vertices(artifact.GetVertexCount());
		std::vector<uint32_t> indices(artifact.GetIndexCount());
		for (uint32_t index = 0; index < artifact.GetVertexCount(); ++index)
		{
			MeshArtifactVertex vertex;
			if (!artifact.DecodeVertex(index, vertex)) return nullptr;
			vertices[index] = {{vertex.Position[0], vertex.Position[1], vertex.Position[2]},
				{vertex.Normal[0], vertex.Normal[1], vertex.Normal[2]},
				{vertex.TexCoord[0], vertex.TexCoord[1]},
                {vertex.Tangent[0], vertex.Tangent[1], vertex.Tangent[2], vertex.Tangent[3]},
				{vertex.TexCoord2[0], vertex.TexCoord2[1]}};
		}
		for (uint32_t index = 0; index < artifact.GetIndexCount(); ++index)
			if (!artifact.DecodeIndex(index, indices[index])) return nullptr;
		auto mesh = Create(vertices, indices);
		if (artifact.GetParts().empty()) mesh->SetLods(artifact.GetLods());
		std::istringstream text(std::string(source.begin(), source.end()));
		std::string line;
		while (std::getline(text, line))
		{
			std::istringstream fields(line);
			std::string kind, name;
			if (fields >> kind >> name && (kind == "o" || kind == "g"))
			{
				mesh->SetName(name);
				break;
			}
		}
		return mesh;
	}

    static void BuildCube(float size, std::vector<Vertex> &vertices, std::vector<uint32_t> &indices)
    {
        const float h = size * 0.5f;

        vertices = {
            // +X
            Vertex(glm::vec3(h, -h, -h), glm::vec3(1, 0, 0), glm::vec2(0, 0)),
            Vertex(glm::vec3(h, h, -h), glm::vec3(1, 0, 0), glm::vec2(1, 0)),
            Vertex(glm::vec3(h, h, h), glm::vec3(1, 0, 0), glm::vec2(1, 1)),
            Vertex(glm::vec3(h, -h, h), glm::vec3(1, 0, 0), glm::vec2(0, 1)),
            // -X
            Vertex(glm::vec3(-h, -h, h), glm::vec3(-1, 0, 0), glm::vec2(0, 0)),
            Vertex(glm::vec3(-h, h, h), glm::vec3(-1, 0, 0), glm::vec2(1, 0)),
            Vertex(glm::vec3(-h, h, -h), glm::vec3(-1, 0, 0), glm::vec2(1, 1)),
            Vertex(glm::vec3(-h, -h, -h), glm::vec3(-1, 0, 0), glm::vec2(0, 1)),
            // +Y
            Vertex(glm::vec3(-h, h, -h), glm::vec3(0, 1, 0), glm::vec2(0, 0)),
            Vertex(glm::vec3(-h, h, h), glm::vec3(0, 1, 0), glm::vec2(1, 0)),
            Vertex(glm::vec3(h, h, h), glm::vec3(0, 1, 0), glm::vec2(1, 1)),
            Vertex(glm::vec3(h, h, -h), glm::vec3(0, 1, 0), glm::vec2(0, 1)),
            // -Y
            Vertex(glm::vec3(-h, -h, h), glm::vec3(0, -1, 0), glm::vec2(0, 0)),
            Vertex(glm::vec3(-h, -h, -h), glm::vec3(0, -1, 0), glm::vec2(1, 0)),
            Vertex(glm::vec3(h, -h, -h), glm::vec3(0, -1, 0), glm::vec2(1, 1)),
            Vertex(glm::vec3(h, -h, h), glm::vec3(0, -1, 0), glm::vec2(0, 1)),
            // +Z
            Vertex(glm::vec3(-h, -h, h), glm::vec3(0, 0, 1), glm::vec2(0, 0)),
            Vertex(glm::vec3(h, -h, h), glm::vec3(0, 0, 1), glm::vec2(1, 0)),
            Vertex(glm::vec3(h, h, h), glm::vec3(0, 0, 1), glm::vec2(1, 1)),
            Vertex(glm::vec3(-h, h, h), glm::vec3(0, 0, 1), glm::vec2(0, 1)),
            // -Z
            Vertex(glm::vec3(h, -h, -h), glm::vec3(0, 0, -1), glm::vec2(0, 0)),
            Vertex(glm::vec3(-h, -h, -h), glm::vec3(0, 0, -1), glm::vec2(1, 0)),
            Vertex(glm::vec3(-h, h, -h), glm::vec3(0, 0, -1), glm::vec2(1, 1)),
            Vertex(glm::vec3(h, h, -h), glm::vec3(0, 0, -1), glm::vec2(0, 1)),
        };

        indices.clear();
        for (uint32_t face = 0; face < 6; face++)
        {
            uint32_t base = face * 4;
            const float col = float(face % 3);
            const float row = float(face / 3);
            const float tileW = 1.0f / 3.0f;
            const float tileH = 0.5f;
            const float pad = 0.02f;
            for (uint32_t corner = 0; corner < 4; ++corner) {
                const auto& uv = vertices[base + corner].TexCoord;
                vertices[base + corner].TexCoord2 = {
                    col * tileW + pad + uv.x * (tileW - 2.0f * pad),
                    row * tileH + pad + uv.y * (tileH - 2.0f * pad)
                };
            }
            uint32_t quad[6] = {base, base + 1, base + 2, base, base + 2, base + 3};
            for (uint32_t i = 0; i < 6; i++)
                indices.push_back(quad[i]);
        }
    }

    static void BuildQuad(float width, float height, std::vector<Vertex> &vertices, std::vector<uint32_t> &indices)
    {
        const float hw = width * 0.5f;
        const float hh = height * 0.5f;

        vertices = {
            Vertex(glm::vec3(-hw, -hh, 0.0f), glm::vec3(0, 0, 1), glm::vec2(0, 0)),
            Vertex(glm::vec3(hw, -hh, 0.0f), glm::vec3(0, 0, 1), glm::vec2(1, 0)),
            Vertex(glm::vec3(hw, hh, 0.0f), glm::vec3(0, 0, 1), glm::vec2(1, 1)),
            Vertex(glm::vec3(-hw, hh, 0.0f), glm::vec3(0, 0, 1), glm::vec2(0, 1)),
        };

        indices = {0, 1, 2, 0, 2, 3};
    }

    namespace
    {
        constexpr uint32_t Segments = 32;
        void BuildRound(bool capsule, std::vector<Vertex> &vertices, std::vector<uint32_t> &indices)
        {
            struct Ring
            {
                float Radius, Y, NormalY, NormalRadius;
            };
            std::vector<Ring> rings;
            constexpr uint32_t hemisphereSteps = 16;
            for (uint32_t i = 0; i <= hemisphereSteps * 2; ++i)
            {
                float latitude = -glm::half_pi<float>() + glm::pi<float>() * float(i) / float(hemisphereSteps * 2);
                float nr = (i == 0 || i == hemisphereSteps * 2) ? 0.0f : std::cos(latitude);
                float ny = std::sin(latitude);
                float offset = capsule ? (i <= hemisphereSteps ? -.5f : .5f) : 0.0f;
                rings.push_back({nr * .5f, ny * .5f + offset, ny, nr});
                if (capsule && i == hemisphereSteps)
                    rings.push_back({.5f, .5f, 0, 1});
            }
            for (const auto &ring : rings)
                for (uint32_t j = 0; j <= Segments; ++j)
                {
                    float angle = glm::two_pi<float>() * float(j % Segments) / float(Segments);
                    float x = std::cos(angle), z = std::sin(angle);
                    vertices.emplace_back(
                        glm::vec3(ring.Radius * x, ring.Y, ring.Radius * z),
                        glm::vec3(ring.NormalRadius * x, ring.NormalY, ring.NormalRadius * z),
                        glm::vec2(float(j) / Segments, (ring.Y + (capsule ? 1.0f : .5f)) / (capsule ? 2.0f : 1.0f)));
                }
            for (uint32_t i = 0; i + 1 < rings.size(); ++i)
                for (uint32_t j = 0; j < Segments; ++j)
                {
                    uint32_t a = i * (Segments + 1) + j, b = a + Segments + 1;
                    if (i != 0)
                        indices.insert(indices.end(), {a, b, a + 1});
                    if (i + 2 != rings.size())
                        indices.insert(indices.end(), {a + 1, b, b + 1});
                }
        }
        void BuildCylinder(std::vector<Vertex> &vertices, std::vector<uint32_t> &indices)
        {
            for (int y = -1; y <= 1; y += 2)
                for (uint32_t j = 0; j <= Segments; ++j)
                {
                    float angle = glm::two_pi<float>() * float(j % Segments) / Segments;
                    glm::vec3 normal(std::cos(angle), 0, std::sin(angle));
                    vertices.emplace_back(glm::vec3(normal.x * .5f, float(y), normal.z * .5f), normal,
                                          glm::vec2(float(j) / Segments, float(y + 1) * .5f),
                                          glm::vec4(1, 0, 0, 1),
                                          glm::vec2(0.02f + 0.96f * float(j) / Segments, 0.02f + 0.44f * float(y + 1) * 0.5f));
                }
            for (uint32_t j = 0; j < Segments; ++j)
            {
                uint32_t b = j + Segments + 1;
                indices.insert(indices.end(), {j, b, j + 1, j + 1, b, b + 1});
            }
            // Separate cap vertices retain hard rim normals and planar UVs.
            for (int y = -1; y <= 1; y += 2)
            {
                const float capU0 = y < 0 ? 0.02f : 0.52f;
                const float capV0 = 0.52f;
                uint32_t center = static_cast<uint32_t>(vertices.size());
                vertices.emplace_back(glm::vec3(0, y, 0), glm::vec3(0, y, 0), glm::vec2(.5f),
                                      glm::vec4(1, 0, 0, 1), glm::vec2(capU0 + 0.23f, capV0 + 0.23f));
                for (uint32_t j = 0; j <= Segments; ++j)
                {
                    float angle = glm::two_pi<float>() * float(j % Segments) / Segments;
                    float x = std::cos(angle) * .5f, z = std::sin(angle) * .5f;
                    vertices.emplace_back(glm::vec3(x, y, z), glm::vec3(0, y, 0), glm::vec2(x + .5f, z + .5f),
                                          glm::vec4(1, 0, 0, 1),
                                          glm::vec2(capU0 + (x + .5f) * 0.46f, capV0 + (z + .5f) * 0.46f));
                }
                for (uint32_t j = 0; j < Segments; ++j)
                {
                    uint32_t a = center + 1 + j, b = a + 1;
                    indices.insert(indices.end(), {center, y < 0 ? a : b, y < 0 ? b : a});
                }
            }
        }
        void BuildGround(float width, float depth, std::vector<Vertex> &vertices, std::vector<uint32_t> &indices)
        {
            constexpr uint32_t cells = 10;
            for (uint32_t z = 0; z <= cells; ++z)
                for (uint32_t x = 0; x <= cells; ++x)
                {
                    glm::vec2 uv(float(x) / cells, float(z) / cells);
                    vertices.emplace_back(glm::vec3((uv.x - .5f) * width, 0, (uv.y - .5f) * depth), glm::vec3(0, 1, 0),
                                          uv);
                }
            for (uint32_t z = 0; z < cells; ++z)
                for (uint32_t x = 0; x < cells; ++x)
                {
                    uint32_t a = z * (cells + 1) + x, b = a + cells + 1;
                    indices.insert(indices.end(), {a, b, a + 1, a + 1, b, b + 1});
                }
        }
    } // namespace

    bool Mesh::GeneratePrimitive(MeshPrimitive type, std::vector<Vertex> &vertices, std::vector<uint32_t> &indices)
    {
        vertices.clear();
        indices.clear();
        switch (type)
        {
        case MeshPrimitive::Cube:
            BuildCube(1, vertices, indices);
            break;
        case MeshPrimitive::Quad:
            BuildQuad(1, 1, vertices, indices);
            break;
        case MeshPrimitive::Sphere:
            BuildRound(false, vertices, indices);
            break;
        case MeshPrimitive::Capsule:
            BuildRound(true, vertices, indices);
            break;
        case MeshPrimitive::Cylinder:
            BuildCylinder(vertices, indices);
            break;
        case MeshPrimitive::Plane:
            BuildGround(10, 10, vertices, indices);
            break;
        default:
            return false;
        }
        GenerateMeshTangents(vertices,indices);
        return true;
    }
    namespace {
        std::array<Ref<Mesh>, static_cast<size_t>(MeshPrimitive::Plane) + 1> sharedPrimitives;
    }

    Ref<Mesh> Mesh::GetSharedPrimitive(MeshPrimitive type)
    {
        const size_t index = static_cast<size_t>(type);
        if (!index || index >= sharedPrimitives.size()) return nullptr;
        auto& mesh = sharedPrimitives[index];
        if (!mesh) mesh = CreatePrimitive(type);
        return mesh;
    }

    void Mesh::ClearSharedPrimitives() { sharedPrimitives = {}; }

    void Mesh::SetLods(const std::vector<std::vector<uint32_t>>& levels)
    {
        if (levels.size() > 3) throw std::invalid_argument("Too many mesh LODs");
        ++m_GeometryRevision;
        m_InstancedArrays = {};
        m_SkinnedInstancedArrays = {};
        m_LodBuffers.clear();
        m_VertexArray->Bind();
        for (const auto& level : levels)
            m_LodBuffers.push_back(IndexBuffer::Create(const_cast<uint32_t*>(level.data()), static_cast<uint32_t>(level.size())));
        const auto original = m_VertexArray->GetIndexBuffer();
        m_VertexArray->SetIndexBuffer(original);
    }

    Ref<VertexArray> Mesh::GetInstancedArray(const Ref<VertexBuffer>& instances, unsigned lod, bool skinned)
    {
        const bool attachSkin = skinned && bool(m_Skin);
        auto& array = (attachSkin ? m_SkinnedInstancedArrays : m_InstancedArrays).at(lod);
        if (!array || array->GetVertexBuffers().at(m_VertexArray->GetVertexBuffers().size()) != instances) {
            array = VertexArray::Create();
            for (const auto& buffer : m_VertexArray->GetVertexBuffers())
                array->AddVertexBuffer(buffer);
            array->AddVertexBuffer(instances);
            if (attachSkin) array->AddVertexBuffer(m_Skin);
            array->SetIndexBuffer(lod ? m_LodBuffers.at(lod - 1) : m_VertexArray->GetIndexBuffer());
        }
        return array;
    }

    Ref<Mesh> Mesh::CreatePrimitive(MeshPrimitive type)
    {
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
        if (!GeneratePrimitive(type, vertices, indices)) return nullptr;
        auto mesh = Create(vertices, indices);
        mesh->m_SolidCube = type == MeshPrimitive::Cube;
        mesh->m_ClosedPrimitive = type != MeshPrimitive::Plane && type != MeshPrimitive::Quad;
        return mesh;
    }
    Ref<Mesh> Mesh::CreateCube(float size)
    {
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
        BuildCube(size, vertices, indices);
        GenerateMeshTangents(vertices,indices);
        auto mesh = Create(vertices, indices);
        mesh->m_ClosedPrimitive = mesh->m_SolidCube = size > 0;
        return mesh;
    }
    Ref<Mesh> Mesh::CreateQuad(float width, float height)
    {
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
        BuildQuad(width, height, vertices, indices);
        GenerateMeshTangents(vertices,indices);
        return Create(vertices, indices);
    }
    Ref<Mesh> Mesh::CreatePlane(float width, float height)
    {
        return CreateQuad(width, height);
    }
    Ref<Mesh> Mesh::CreateGroundPlane(float width, float depth)
    {
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
        BuildGround(width, depth, vertices, indices);
        GenerateMeshTangents(vertices,indices);
        return Create(vertices, indices);
    }
    Ref<Mesh> Mesh::CreateSphere()
    {
        return CreatePrimitive(MeshPrimitive::Sphere);
    }
    Ref<Mesh> Mesh::CreateCapsule()
    {
        return CreatePrimitive(MeshPrimitive::Capsule);
    }
    Ref<Mesh> Mesh::CreateCylinder()
    {
        return CreatePrimitive(MeshPrimitive::Cylinder);
    }
} // namespace TomCat
