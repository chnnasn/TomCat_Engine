#include "tcpch.h"
#include "SkeletonImport.h"
#ifndef TC_PLATFORM_WEB
#include <assimp/scene.h>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>

namespace TomCat {
    static glm::mat4 ToMatrix(const aiMatrix4x4& a) {
        glm::mat4 m;for(int row=0;row<4;++row)for(int col=0;col<4;++col)m[col][row]=a[row][col];return m;
    }
    bool ImportSkeleton(const aiScene& source,SkeletonArtifact& result,std::vector<glm::mat4>& meshWorld,std::string& error) {
        std::unordered_map<std::string,int> ids;
        std::vector<int> meshNode(source.mNumMeshes,-1);
        meshWorld.resize(source.mNumMeshes);
        // Include animated ancestors and the rigid nodes carrying unweighted vertices.
        std::unordered_set<const aiNode*> needed;
        auto include=[&](const aiNode* node){while(node && needed.insert(node).second)node=node->mParent;};
        for(unsigned m=0;m<source.mNumMeshes;++m)for(unsigned j=0;j<source.mMeshes[m]->mNumBones;++j)
            include(source.mRootNode->FindNode(source.mMeshes[m]->mBones[j]->mName));
        for(unsigned a=0;a<source.mNumAnimations;++a)for(unsigned j=0;j<source.mAnimations[a]->mNumChannels;++j)
            include(source.mRootNode->FindNode(source.mAnimations[a]->mChannels[j]->mNodeName));
        auto collect=[&](auto&& self,const aiNode* n)->void{
            if(n->mNumMeshes)include(n);
            for(unsigned i=0;i<n->mNumChildren;++i)self(self,n->mChildren[i]);
        };
        collect(collect,source.mRootNode);
        if(needed.size()>MaxSkinBones){error="rig exceeds the 65535-bone index limit";return false;}
        auto visit=[&](auto&& self,const aiNode* n,int parent,const glm::mat4& parentWorld)->bool {
            if(!needed.contains(n))return true;
            const auto world=parentWorld*ToMatrix(n->mTransformation);
            const auto index=int(result.Bones.size());
            SkeletonBone b;b.Name=n->mName.C_Str();b.Parent=parent;
            if(b.Name.empty())b.Name="node-"+std::to_string(index);
            if(!ids.emplace(b.Name,index).second){error="duplicate bone name: "+b.Name;return false;}
            aiVector3D t,s;aiQuaternion q;n->mTransformation.Decompose(s,q,t);
            b.Rest.Translation={t.x,t.y,t.z};b.Rest.Scale={s.x,s.y,s.z};b.Rest.Rotation=glm::quat(q.w,q.x,q.y,q.z);
            b.InverseBind=glm::inverse(world);
            result.Bones.push_back(std::move(b));
            for(unsigned i=0;i<n->mNumMeshes;++i){
                auto m=n->mMeshes[i];if(m>=meshNode.size() || meshNode[m]>=0){error="ambiguous skinned mesh node binding";return false;}
                meshNode[m]=index;meshWorld[m]=world;
            }
            for(unsigned i=0;i<n->mNumChildren;++i)if(!self(self,n->mChildren[i],index,world))return false;
            return true;
        };
        if(!visit(visit,source.mRootNode,-1,glm::mat4(1)))return false;
        std::vector<bool> haveOffset(result.Bones.size(),false);
        for(unsigned m=0;m<source.mNumMeshes;++m){
            const auto& mesh=*source.mMeshes[m];const auto base=result.Skin.size();
            if(meshNode[m]<0){error="rigged mesh has no scene node";return false;}
            result.Skin.resize(base+mesh.mNumVertices);
            for(unsigned j=0;j<mesh.mNumBones;++j){
                const auto& bone=*mesh.mBones[j];auto found=ids.find(bone.mName.C_Str());
                if(found==ids.end()){error="skin bone has no scene node";return false;}
                const auto id=found->second;
                const auto offset=ToMatrix(bone.mOffsetMatrix)*glm::inverse(meshWorld[m]);
                if(haveOffset[id])for(int c=0;c<4;++c)if(glm::length(offset[c]-result.Bones[id].InverseBind[c])>.001f){
                    error="incompatible bind spaces for bone "+result.Bones[id].Name;return false;
                }
                result.Bones[id].InverseBind=offset;haveOffset[id]=true;
                for(unsigned k=0;k<bone.mNumWeights;++k){
                    auto weight=bone.mWeights[k];if(weight.mVertexId>=mesh.mNumVertices || !std::isfinite(weight.mWeight)){
                        error="invalid skin weight";return false;}
                    auto& skin=result.Skin[base+weight.mVertexId];
                    int smallest=0;for(int i=1;i<4;++i)if(skin.Weights[i]<skin.Weights[smallest])smallest=i;
                    if(weight.mWeight>skin.Weights[smallest]){skin.Bones[smallest]=uint16_t(id);skin.Weights[smallest]=weight.mWeight;}
                }
            }
            for(size_t i=base;i<result.Skin.size();++i){
                auto& s=result.Skin[i];float sum=glm::dot(s.Weights,glm::vec4(1));
                if(sum>0)s.Weights/=sum;else {s.Bones[0]=uint16_t(meshNode[m]);s.Weights.x=1;}
            }
        }
        for(unsigned i=0;i<source.mNumAnimations;++i){
            const auto& a=*source.mAnimations[i];auto& c=result.Clips.emplace_back();
            c.Name=a.mName.length?a.mName.C_Str():"Clip"+std::to_string(i);
            if(result.FindClip(c.Name)!=int(i))c.Name+="#"+std::to_string(i);
            c.FrameRate=a.mTicksPerSecond>0?float(a.mTicksPerSecond):25.f;
            c.Duration=std::max(0.f,float(a.mDuration/c.FrameRate));
            for(unsigned j=0;j<a.mNumChannels;++j){const auto& channel=*a.mChannels[j];
                auto it=ids.find(channel.mNodeName.C_Str());if(it==ids.end())continue;
                auto& track=c.Tracks.emplace_back();track.Bone=it->second;
                auto copy=[&](auto* keys,unsigned count,auto& dest,auto convert) {
                    for(unsigned k=0;k<count;++k){
                        float time=std::max(0.f,float(keys[k].mTime/c.FrameRate));c.Duration=std::max(c.Duration,time);
                        dest.push_back({time,convert(keys[k].mValue)});
                    }
                };
                auto vec=[](const auto& v){return glm::vec3(v.x,v.y,v.z);};
                copy(channel.mPositionKeys,channel.mNumPositionKeys,track.Position,vec);
                copy(channel.mScalingKeys,channel.mNumScalingKeys,track.Scale,vec);
                copy(channel.mRotationKeys,channel.mNumRotationKeys,track.Rotation,[](const auto& q){return glm::quat(q.w,q.x,q.y,q.z);});
            }
        }
        return true;
    }
}
#endif
