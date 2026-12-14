#pragma once

#include "TomCat/Core/Base.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Asset/SkeletonArtifact.h"
#include "TomCat/Asset/MeshArtifact.h"
#include "TomCat/Asset/Asset.h"
#include "TomCat/Renderer/Texture.h"

#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace TomCat {

    struct PBRMaterial3D;
	struct ModelSubmesh
	{
		Ref<TomCat::Mesh> Mesh;
		Ref<Texture2D> DiffuseTexture;
		glm::vec4 DiffuseColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		Ref<PBRMaterial3D> Material;
		bool UseTexture = false;
	};

	class Model
	{
	public:
		Model() = default;
        Ref<Mesh> GetParticleGeometry(AssetHandle source);
        const SkeletonArtifact& GetSkeleton() const {return m_Rig;}
        const std::vector<MeshArtifactMorphTarget>& GetMorphTargets() const { return m_MorphTargets; }
		static Ref<Model> CreateSkeletonOnly(SkeletonArtifact rig) { auto m = CreateRef<Model>(); m->m_Rig = std::move(rig); return m; }

		static Ref<Model> FromArtifact(const class MeshArtifact& artifact);

		static Ref<Model> Load(const std::string& filepath);

		const std::vector<ModelSubmesh>& GetSubmeshes() const { return m_Submeshes; }
		const std::string& GetPath() const { return m_Path; }
        bool GetBounds(glm::vec3& minimum, glm::vec3& maximum) const
        {
            bool hasBounds = false;
            for (const ModelSubmesh& submesh : m_Submeshes)
            {
                glm::vec3 submeshMinimum, submeshMaximum;
                if (!submesh.Mesh || !submesh.Mesh->GetBounds(submeshMinimum, submeshMaximum))
                    continue;
                if (!hasBounds)
                {
                    minimum = submeshMinimum;
                    maximum = submeshMaximum;
                    hasBounds = true;
                }
                else
                {
                    minimum = glm::min(minimum, submeshMinimum);
                    maximum = glm::max(maximum, submeshMaximum);
                }
            }
            return hasBounds;
        }

	private:
        Ref<Mesh> m_ParticleGeometry;
        SkeletonArtifact m_Rig;
        std::vector<MeshArtifactMorphTarget> m_MorphTargets;
		std::vector<ModelSubmesh> m_Submeshes;
		std::string m_Path;
	};

}
