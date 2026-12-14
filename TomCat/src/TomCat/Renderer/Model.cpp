#include "tcpch.h"
#include "TomCat/Math/MeshTangents.h"
#include "TomCat/Renderer/MaterialCache.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Utils/PathUtils.h"

#ifndef TC_PLATFORM_WEB
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <assimp/material.h>
#endif

#include <filesystem>
#include "TomCat/Asset/MeshArtifact.h"
#include "TomCat/Asset/AssetManager.h"

#include <glm/gtc/matrix_inverse.hpp>

namespace TomCat {

#ifndef TC_PLATFORM_WEB
	static glm::mat4 AssimpMatrixToGlm(const aiMatrix4x4& m)
	{
		// aiMatrix4x4 是行主序，glm::mat4 构造函数按列主序读取，因此转置
		return glm::mat4(
			m.a1, m.b1, m.c1, m.d1,
			m.a2, m.b2, m.c2, m.d2,
			m.a3, m.b3, m.c3, m.d3,
			m.a4, m.b4, m.c4, m.d4);
	}

	static void ProcessNode(aiNode* node, const aiScene* scene, const std::string& baseDir,
		const glm::mat4& parentTransform, std::vector<ModelSubmesh>& submeshes)
	{
		glm::mat4 transform = parentTransform * AssimpMatrixToGlm(node->mTransformation);
		glm::mat3 normalMatrix = glm::inverseTranspose(glm::mat3(transform));

		for (uint32_t i = 0; i < node->mNumMeshes; i++)
		{
			aiMesh* mesh = scene->mMeshes[node->mMeshes[i]];

			std::vector<Vertex> vertices;
			std::vector<uint32_t> indices;
			vertices.reserve(mesh->mNumVertices);

			for (uint32_t v = 0; v < mesh->mNumVertices; v++)
			{
				Vertex vertex;
				glm::vec3 pos = transform * glm::vec4(mesh->mVertices[v].x, mesh->mVertices[v].y, mesh->mVertices[v].z, 1.0f);
				vertex.Position = pos;

				if (mesh->HasNormals())
				{
					glm::vec3 n = normalMatrix * glm::vec3(mesh->mNormals[v].x, mesh->mNormals[v].y, mesh->mNormals[v].z);
					if (glm::dot(n, n) > 0.000001f)
						n = glm::normalize(n);
					vertex.Normal = n;
				}

				if (mesh->HasTextureCoords(0))
					vertex.TexCoord = { mesh->mTextureCoords[0][v].x, mesh->mTextureCoords[0][v].y };

				vertices.push_back(vertex);
			}

			for (uint32_t f = 0; f < mesh->mNumFaces; f++)
			{
				aiFace& face = mesh->mFaces[f];
				for (uint32_t j = 0; j < face.mNumIndices; j++)
					indices.push_back(face.mIndices[j]);
			}

			ModelSubmesh sub;
			GenerateMeshTangents(vertices, indices);
			sub.Mesh = Mesh::Create(vertices, indices);

			if (mesh->mMaterialIndex >= 0 && scene->HasMaterials())
			{
				aiMaterial* material = scene->mMaterials[mesh->mMaterialIndex];

				aiColor4D color(1.0f, 1.0f, 1.0f, 1.0f);
				if (material->Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS)
					sub.DiffuseColor = { color.r, color.g, color.b, color.a };

				aiString texPath;
				if (material->GetTexture(aiTextureType_DIFFUSE, 0, &texPath) == AI_SUCCESS)
				{
					std::filesystem::path p = UTF8ToPath(baseDir) / UTF8ToPath(texPath.C_Str());
					Ref<Texture2D> tex = Texture2D::Create(PathToUTF8(p));
					if (tex && tex->IsLoaded())
					{
						sub.DiffuseTexture = tex;
						sub.UseTexture = true;
					}
				}
			}

			submeshes.push_back(sub);
		}

		for (uint32_t i = 0; i < node->mNumChildren; i++)
			ProcessNode(node->mChildren[i], scene, baseDir, transform, submeshes);
	}

#endif
    static bool DecodeVertices(const MeshArtifact& artifact,std::vector<Vertex>& vertices)
    {
        vertices.resize(artifact.GetVertexCount());
        for(uint32_t i=0;i<vertices.size();++i) {
            MeshArtifactVertex v;
            if(!artifact.DecodeVertex(i,v)) return false;
            vertices[i]={{v.Position[0],v.Position[1],v.Position[2]},{v.Normal[0],v.Normal[1],v.Normal[2]},
                {v.TexCoord[0],v.TexCoord[1]},{v.Tangent[0],v.Tangent[1],v.Tangent[2],v.Tangent[3]},
                {v.TexCoord2[0],v.TexCoord2[1]}};
        }
        return true;
    }

    Ref<Mesh> Model::GetParticleGeometry(AssetHandle source)
    {
        if(m_Submeshes.empty()) return {};
        if(m_Submeshes.size()==1) return m_Submeshes.front().Mesh;
        if(!m_ParticleGeometry) {
            auto loaded=AssetManager::Get().LoadMesh(source);
            std::vector<Vertex> vertices;
            if(!loaded.Succeeded() || !DecodeVertices(loaded.Asset,vertices)) return {};
            std::vector<uint32_t> indices(loaded.Asset.GetIndexCount());
            for(uint32_t i=0;i<indices.size();++i)
                if(!loaded.Asset.DecodeIndex(i,indices[i])) return {};
            m_ParticleGeometry=Mesh::Create(vertices,indices);
        }
        return m_ParticleGeometry;
    }

    Ref<Model> Model::FromArtifact(const MeshArtifact& artifact)
    {
        TC_PROFILE_SCOPE("Model GPU resource creation");
        std::vector<Vertex> vertices;
        if(!DecodeVertices(artifact,vertices)) return {};
		auto model = CreateRef<Model>();
        auto sharedVerticesCpu = CreateRef<std::vector<Vertex>>(vertices);
        auto sharedPositions = CreateRef<std::vector<glm::vec3>>();
        sharedPositions->reserve(vertices.size());
        for (const auto& v : vertices) sharedPositions->push_back(v.Position);
        Ref<VertexBuffer> sharedVertices = VertexBuffer::Create(
            reinterpret_cast<float*>(vertices.data()), static_cast<uint32_t>(vertices.size() * sizeof(Vertex)));
        sharedVertices->SetLayout({
            { ShaderDataType::Float3, "a_Position" },
            { ShaderDataType::Float3, "a_Normal"   },
            { ShaderDataType::Float2, "a_TexCoord" },
            { ShaderDataType::Float4, "a_Tangent"  },
            { ShaderDataType::Float2, "a_TexCoord2", false, false, 14 }
        });
        Ref<VertexBuffer> weights;
        if(!artifact.GetSkeleton().Bones.empty()) {
            const auto& rig=artifact.GetSkeleton();
            model->m_Rig=rig;
            model->m_MorphTargets = artifact.GetMorphTargets();
            struct GPUWeight {glm::ivec4 Bones;glm::vec4 Weights;};
            std::vector<GPUWeight> buffer;buffer.reserve(rig.Skin.size());
            for(const auto& s:rig.Skin) buffer.push_back({{s.Bones[0],s.Bones[1],s.Bones[2],s.Bones[3]},s.Weights});
            weights=VertexBuffer::Create(reinterpret_cast<float*>(buffer.data()),uint32_t(buffer.size()*sizeof(GPUWeight)));
            weights->SetLayout({{ShaderDataType::Int4,"a_Bones"},{ShaderDataType::Float4,"a_Weights"}});
        }
		for (const auto& part : artifact.GetParts()) {
			std::vector<uint32_t> indices(part.IndexCount);
			for (uint32_t i = 0; i < part.IndexCount; ++i)
				if (!artifact.DecodeIndex(part.FirstIndex + i, indices[i])) return nullptr;
			ModelSubmesh sub;
			sub.Mesh = Mesh::Create(sharedVertices, sharedPositions, indices);
            sub.Mesh->SetCpuVertices(sharedVerticesCpu);
            sub.Mesh->SetSkin(weights);
			sub.Mesh->SetLods(artifact.GetLods(model->m_Submeshes.size()));
			sub.DiffuseColor = {part.Color[0],part.Color[1],part.Color[2],part.Color[3]};
			if (!part.Texture.empty()) {
				sub.DiffuseTexture = Texture2D::Create(part.Texture.data(), part.Texture.size());
				sub.UseTexture = sub.DiffuseTexture && sub.DiffuseTexture->IsLoaded();
			}
            if(part.HasPBR) {
                const auto& p=part.Material;
                auto m=CreateRef<PBRMaterial3D>();
                m->Metallic=p.Metallic; m->Roughness=p.Roughness;m->NormalScale=p.NormalScale;m->AlphaCutoff=p.AlphaCutoff;
                m->Mode=static_cast<RenderMode3D>(p.Mode);m->DoubleSided=p.DoubleSided;
                m->Emission={p.Emission[0],p.Emission[1],p.Emission[2]};
                Ref<Texture2D>* maps[]={&m->Normal,&m->MetallicRoughness,&m->Occlusion,&m->Emissive};
                for(size_t j=0;j<p.Maps.size();++j) if(!p.Maps[j].empty()) *maps[j]=Texture2D::Create(p.Maps[j].data(),p.Maps[j].size());
                sub.Material=std::move(m);
            }
			model->m_Submeshes.push_back(std::move(sub));
		}
		return model;
	}

	Ref<Model> Model::Load(const std::string& filepath)
	{
#ifdef TC_PLATFORM_WEB
		return nullptr;
#else
		Assimp::Importer importer;
		const aiScene* scene = importer.ReadFile(filepath,
			aiProcess_Triangulate | aiProcess_JoinIdenticalVertices |
			aiProcess_GenNormals | aiProcess_FlipUVs | aiProcess_CalcTangentSpace);

		if (!scene || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) || !scene->mRootNode)
		{
			TC_Core_Error("Model::Load failed: {0} ({1})", filepath, importer.GetErrorString());
			return nullptr;
		}

		Ref<Model> model = CreateRef<Model>();
		model->m_Path = filepath;
		std::string baseDir = PathToUTF8(UTF8ToPath(filepath).parent_path());
		ProcessNode(scene->mRootNode, scene, baseDir, glm::mat4(1.0f), model->m_Submeshes);
		return model;
#endif
	}

}
