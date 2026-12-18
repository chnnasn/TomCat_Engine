#pragma once

#include "CharacterAnimationAdvanced.h"
#include "PoseSolver.h"

namespace TomCat {

inline std::string BuildBonePath(const SkeletonArtifact& rig, size_t index)
{
    std::vector<std::string> parts;
    int32_t cur = static_cast<int32_t>(index);
    int guard = 0;
    while (cur >= 0 && static_cast<size_t>(cur) < rig.Bones.size() && guard++ < 256) {
        parts.push_back(rig.Bones[static_cast<size_t>(cur)].Name);
        cur = rig.Bones[static_cast<size_t>(cur)].Parent;
    }
    std::string path;
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        if (!path.empty()) path += '/';
        path += *it;
    }
    return path;
}

inline HumanoidAvatarAsset GuessAvatar(const SkeletonArtifact& rig)
{
    std::vector<std::string> names;
    for (const auto& b:rig.Bones) names.push_back(b.Name);
    auto avatar=HumanoidAvatarAsset::AutoGuessFromSkeleton("Avatar",names);
    for (auto& m:avatar.Mappings)
        if (m.SourceBoneIndex>=0) {
            m.ReferenceLocalRotation=rig.Bones[m.SourceBoneIndex].Rest.Rotation;
            m.SourceBonePath=BuildBonePath(rig,static_cast<size_t>(m.SourceBoneIndex));
        }
    return avatar;
}

// Resolve full bone paths first, then unique names after reimport. Duplicate names without
// a disambiguating path are explicitly reported as invalid instead of silently hijacking a bone.
inline HumanoidValidationReport BindAvatar(HumanoidAvatarAsset& avatar,const SkeletonArtifact& rig)
{
    std::vector<int32_t> parents;
    std::unordered_map<std::string,int32_t> pathToIndex;
    std::unordered_map<std::string,std::vector<int32_t>> nameToIndices;
    for (size_t i=0;i<rig.Bones.size();++i) {
        parents.push_back(rig.Bones[i].Parent);
        pathToIndex[BuildBonePath(rig,i)]=static_cast<int32_t>(i);
        nameToIndices[rig.Bones[i].Name].push_back(static_cast<int32_t>(i));
    }
    std::vector<std::string> ambiguityErrors;
    for (size_t i=0;i<avatar.Mappings.size();++i) {
        auto& m=avatar.Mappings[i];
        m.SourceBoneIndex=-1;
        if (!m.SourceBonePath.empty()) {
            if (auto it=pathToIndex.find(m.SourceBonePath); it!=pathToIndex.end()) {
                m.SourceBoneIndex=it->second;
                m.SourceBoneName=rig.Bones[static_cast<size_t>(it->second)].Name;
                continue;
            }
        }
        if (m.SourceBoneName.empty()) continue;
        auto it=nameToIndices.find(m.SourceBoneName);
        if (it==nameToIndices.end()) continue;
        if (it->second.size()==1) {
            m.SourceBoneIndex=it->second.front();
            m.SourceBonePath=BuildBonePath(rig,static_cast<size_t>(m.SourceBoneIndex));
        } else {
            ambiguityErrors.push_back(std::string("Ambiguous duplicate bone name '")+m.SourceBoneName
                +"' for "+HumanoidAvatarAsset::BoneToString(HumanoidBone(i))+"; bind by full bone path.");
        }
    }
    auto report=avatar.Validate(parents);
    for (auto& err:ambiguityErrors) { report.Valid=false; report.Errors.push_back(std::move(err)); }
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
                              PoseSolver::Pose& pose,const BoneWriteMask* writeMask=nullptr)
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
        if (root<0 || mid<0 || tip<0 || size_t(root)>=pose.size() || size_t(mid)>=pose.size() || size_t(tip)>=pose.size()) continue;
        if (writeMask && (!writeMask->CanWriteInStage(size_t(root),PoseStage::IKSolve)
            || !writeMask->CanWriteInStage(size_t(mid),PoseStage::IKSolve)
            || !writeMask->CanWriteInStage(size_t(tip),PoseStage::IKSolve)))
            continue;
        PoseSolver::TwoBone(rig,pose,root,mid,tip,goal.Target,goal.Pole,goal.Weight);
        residual=std::max(residual,glm::distance(goal.Target,PoseSolver::Global(rig,pose,tip).Translation));
    }
    return residual;
}

}
