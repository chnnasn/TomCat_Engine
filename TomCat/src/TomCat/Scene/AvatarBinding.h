#pragma once

#include "CharacterAnimationAdvanced.h"
#include "PoseSolver.h"

namespace TomCat {

inline HumanoidAvatarAsset GuessAvatar(const SkeletonArtifact& rig)
{
    std::vector<std::string> names;
    for (const auto& b:rig.Bones) names.push_back(b.Name);
    auto avatar=HumanoidAvatarAsset::AutoGuessFromSkeleton("Avatar",names);
    for (auto& m:avatar.Mappings)
        if (m.SourceBoneIndex>=0)
            m.ReferenceLocalRotation=rig.Bones[m.SourceBoneIndex].Rest.Rotation;
    return avatar;
}

// Resolve names after reimport. A stale numeric index must never drive a different bone.
inline HumanoidValidationReport BindAvatar(HumanoidAvatarAsset& avatar,const SkeletonArtifact& rig)
{
    std::vector<int32_t> parents;
    for (const auto& b:rig.Bones) parents.push_back(b.Parent);
    for (auto& m:avatar.Mappings)
        m.SourceBoneIndex=m.SourceBoneName.empty() ? -1 : PoseSolver::Resolve(rig,m.SourceBoneName);
    auto report=avatar.Validate(parents);
    for (size_t i=0;i<avatar.Goals.size();++i) {
        if (avatar.Goals[i].Weight<=0) continue;
        size_t first=size_t(HumanoidBone::LeftUpperArm)+3*i;
        int root=avatar.Mappings[first].SourceBoneIndex;
        int mid=avatar.Mappings[first+1].SourceBoneIndex;
        int tip=avatar.Mappings[first+2].SourceBoneIndex;
        if (root<0 || mid<0 || tip<0 || parents[mid]!=root || parents[tip]!=mid) {
            report.Valid=false;
            report.Errors.push_back(std::string("Invalid two-bone chain for ")+
                HumanoidAvatarAsset::BoneToString(HumanoidBone(first+2)));
        }
    }
    return report;
}

inline float SolveAvatarGoals(const HumanoidAvatarAsset& avatar,const SkeletonArtifact& rig,
                              PoseSolver::Pose& pose)
{
    float residual=0;
    if (pose.size()!=rig.Bones.size()) return residual;
    for (size_t i=0;i<avatar.Goals.size();++i) {
        const auto& goal=avatar.Goals[i];
        if (goal.Weight<=0) continue;
        size_t first=size_t(HumanoidBone::LeftUpperArm)+3*i;
        int root=avatar.Mappings[first].SourceBoneIndex;
        int mid=avatar.Mappings[first+1].SourceBoneIndex;
        int tip=avatar.Mappings[first+2].SourceBoneIndex;
        if (size_t(root)>=pose.size() || size_t(mid)>=pose.size() || size_t(tip)>=pose.size()) continue;
        PoseSolver::TwoBone(rig,pose,root,mid,tip,goal.Target,goal.Pole,goal.Weight);
        residual=std::max(residual,glm::distance(goal.Target,PoseSolver::Global(rig,pose,tip).Translation));
    }
    return residual;
}

}
