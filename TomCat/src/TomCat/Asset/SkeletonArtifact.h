#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace TomCat {
    constexpr uint32_t MaxSkinBones = 65535;
    struct BonePose {
        glm::vec3 Translation{0}, Scale{1};
        glm::quat Rotation{1,0,0,0};
    };
    struct SkeletonBone {
        std::string Name;
        int32_t Parent=-1;
        glm::mat4 InverseBind{1};
        BonePose Rest;
    };
    struct SkinWeights {
        std::array<uint16_t,4> Bones{};
        glm::vec4 Weights{0};
    };
    template<class T> struct BoneKey {float Time=0; T Value{};};
    struct BoneTrack {
        uint32_t Bone=0;
        std::vector<BoneKey<glm::vec3>> Position,Scale;
        std::vector<BoneKey<glm::quat>> Rotation;
    };
    struct AnimationClipArtifact3D {
        std::string Name;
        float Duration=0,FrameRate=0;
        std::vector<BoneTrack> Tracks;
    };
    struct SkeletonArtifact {
        std::vector<SkeletonBone> Bones;
        std::vector<SkinWeights> Skin;
        std::vector<AnimationClipArtifact3D> Clips;
        int FindBone(const std::string& name) const;
        int FindClip(const std::string& name) const;
        bool IsDescendantOf(int boneIndex, int ancestorIndex) const;
        void Sample(int clip,float seconds,std::vector<BonePose>& pose) const;
        void SampleFrom(const SkeletonArtifact& sourceRig,int clip,float seconds,std::vector<BonePose>& pose) const;
        void Matrices(std::span<const BonePose> pose,std::vector<glm::mat4>& globals,std::vector<glm::mat4>& skin) const;
    };
    void WriteSkeleton(const SkeletonArtifact& rig,std::vector<uint8_t>& bytes);
    bool ReadSkeleton(std::span<const uint8_t> bytes,uint32_t vertexCount,SkeletonArtifact& rig,size_t* outConsumed=nullptr);
}
