#pragma once
#include "SkeletonArtifact.h"
struct aiScene;
namespace TomCat {
    bool ImportSkeleton(const aiScene& source,SkeletonArtifact& result,std::vector<glm::mat4>& meshWorld,std::string& error);
}
