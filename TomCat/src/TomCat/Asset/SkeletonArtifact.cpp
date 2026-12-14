#include "tcpch.h"
#include "SkeletonArtifact.h"
#include "BoneSampling.h"
#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <bit>
#include <cmath>

namespace TomCat {
    namespace {
        struct Writer {
            std::vector<uint8_t>& Bytes;
            void Word(uint32_t n){for(unsigned i=0;i<4;++i)Bytes.push_back(uint8_t(n>>(8*i)));}
            void Float(float f){Word(std::bit_cast<uint32_t>(f));}
            void Text(const std::string& text){Word(uint32_t(text.size()));Bytes.insert(Bytes.end(),text.begin(),text.end());}
            template<class T> void Vector(const T& v){for(int i=0;i<v.length();++i)Float(v[i]);}
            template<class T> void Keys(const std::vector<BoneKey<T>>& keys){
                Word(uint32_t(keys.size()));for(const auto& k:keys){Float(k.Time);Vector(k.Value);}
            }
        };
        struct Reader {
            std::span<const uint8_t> Bytes;
            bool Good=true;
            uint32_t Word(){
                if(Bytes.size()<4){Good=false;return 0;}
                const uint32_t v=uint32_t(Bytes[0])|(uint32_t(Bytes[1])<<8)|(uint32_t(Bytes[2])<<16)|(uint32_t(Bytes[3])<<24);
                Bytes=Bytes.subspan(4);return v;
            }
            float Float(){float f=std::bit_cast<float>(Word());Good &= std::isfinite(f);return f;}
            uint32_t Count(uint32_t maximum,size_t minBytes){
                const auto n=Word();if(n>maximum || n>Bytes.size()/minBytes){Good=false;return 0;}return n;
            }
            std::string Text(){
                auto n=Count(4096,1);if(!Good)return {};
                std::string out(reinterpret_cast<const char*>(Bytes.data()),n);Bytes=Bytes.subspan(n);return out;
            }
            template<class T> void Vector(T& v){for(int i=0;i<v.length();++i)v[i]=Float();}
            template<class T> void Keys(std::vector<BoneKey<T>>& keys,float duration) {
                keys.resize(Count(1000000,4*(1+T::length())));
                float prev=-1;
                for(auto& k:keys){k.Time=Float();Vector(k.Value);
                    Good &= k.Time>=0 && k.Time>=prev && k.Time<=duration+.001f;prev=k.Time;
                    if constexpr(std::is_same_v<T,glm::quat>) {
                        const float norm=glm::dot(k.Value,k.Value);Good &= norm>.000001f;
                        if(norm>.000001f) k.Value=glm::normalize(k.Value);
                    }
                }
            }
        };
        template<class T> T Interpolate(const std::vector<BoneKey<T>>& keys,float time,const T& rest) {
            const size_t n = keys.size();
            if(n==0)return rest;
            if(n==1 || time<=keys.front().Time)return keys.front().Value;
            if(time>=keys.back().Time)return keys.back().Value;
            auto it=std::upper_bound(keys.begin()+1,keys.end(),time,[](float t,const BoneKey<T>& k){return t<k.Time;});
            const auto& a=*(it-1);
            const float span = it->Time - a.Time;
            const float blend = span > 1e-8f ? (time - a.Time) / span : 0.0f;
            if constexpr(std::is_same_v<T,glm::quat>)return glm::normalize(glm::slerp(a.Value,it->Value,blend));
            else return glm::mix(a.Value,it->Value,blend);
        }
    }
    void WriteSkeleton(const SkeletonArtifact& rig,std::vector<uint8_t>& bytes){
        Writer w{bytes};w.Word(uint32_t(rig.Bones.size()));
        for(const auto& b:rig.Bones){w.Text(b.Name);w.Word(uint32_t(b.Parent));
            for(int c=0;c<4;++c) w.Vector(b.InverseBind[c]);
            w.Vector(b.Rest.Translation);w.Vector(b.Rest.Rotation);w.Vector(b.Rest.Scale);}
        w.Word(uint32_t(rig.Skin.size()));for(const auto& s:rig.Skin){
            for(int j=0;j<4;j+=2)w.Word(s.Bones[j]|(uint32_t(s.Bones[j+1])<<16));w.Vector(s.Weights);}
        w.Word(uint32_t(rig.Clips.size()));for(const auto& c:rig.Clips){w.Text(c.Name);w.Float(c.Duration);w.Float(c.FrameRate);
            w.Word(uint32_t(c.Tracks.size()));for(const auto& t:c.Tracks){w.Word(t.Bone);w.Keys(t.Position);w.Keys(t.Rotation);w.Keys(t.Scale);}}
    }
    bool ReadSkeleton(std::span<const uint8_t> bytes,uint32_t vertexCount,SkeletonArtifact& rig,size_t* outConsumed) {
        Reader r{bytes};SkeletonArtifact result;
        result.Bones.resize(r.Count(MaxSkinBones,112));if(result.Bones.empty())return false;
        for(int i=0;i<int(result.Bones.size());++i){auto& b=result.Bones[i];b.Name=r.Text();b.Parent=std::bit_cast<int32_t>(r.Word());
            if(b.Name.empty() || b.Parent>=i || b.Parent< -1)return false;
            for(int j=0;j<4;++j)r.Vector(b.InverseBind[j]);r.Vector(b.Rest.Translation);r.Vector(b.Rest.Rotation);r.Vector(b.Rest.Scale);
            if(!r.Good || glm::dot(b.Rest.Rotation,b.Rest.Rotation)<.000001f)return false;
            b.Rest.Rotation=glm::normalize(b.Rest.Rotation);
        }
        if(r.Count(vertexCount,24)!=vertexCount || !r.Good)return false;
        result.Skin.resize(vertexCount);
        for(auto& s:result.Skin){for(int j=0;j<4;j+=2){const auto n=r.Word();s.Bones[j]=uint16_t(n);s.Bones[j+1]=uint16_t(n>>16);}
            r.Vector(s.Weights);float sum=0;for(int j=0;j<4;++j){
                if(s.Bones[j]>=result.Bones.size() || s.Weights[j]<0)return false;sum+=s.Weights[j];}
            if(!r.Good || std::abs(sum-1.f)>.0001f)return false;
        }
        result.Clips.resize(r.Count(4096,16));for(auto& c:result.Clips){
            c.Name=r.Text();c.Duration=r.Float();c.FrameRate=r.Float();if(c.Name.empty() || c.Duration<0 || c.FrameRate<=0)return false;
            c.Tracks.resize(r.Count(MaxSkinBones,16));for(auto& t:c.Tracks){
                t.Bone=r.Word();if(t.Bone>=result.Bones.size())return false;
                r.Keys(t.Position,c.Duration);r.Keys(t.Rotation,c.Duration);r.Keys(t.Scale,c.Duration);
                if(!r.Good)return false;}}
        if(!r.Good)return false;
        if(!outConsumed && !r.Bytes.empty())return false;
        if(outConsumed) *outConsumed = bytes.size() - r.Bytes.size();
        rig=std::move(result);return true;
    }
    int SkeletonArtifact::FindBone(const std::string& name) const {
        for(size_t i=0;i<Bones.size();++i)if(Bones[i].Name==name)return int(i);return -1;
    }
    int SkeletonArtifact::FindClip(const std::string& name) const {
        for(size_t i=0;i<Clips.size();++i)if(Clips[i].Name==name)return int(i);return -1;
    }
    bool SkeletonArtifact::IsDescendantOf(int boneIndex, int ancestorIndex) const {
        if (ancestorIndex < 0 || boneIndex < 0 || size_t(boneIndex) >= Bones.size()) return false;
        for (int cursor = boneIndex; cursor >= 0; cursor = Bones[cursor].Parent)
            if (cursor == ancestorIndex) return true;
        return false;
    }
    static void ApplyTrack(BonePose& pose, const BoneTrack& track, float time) {
        pose.Translation = Interpolate(track.Position,time,pose.Translation);
        pose.Rotation = Interpolate(track.Rotation,time,pose.Rotation);
        pose.Scale = Interpolate(track.Scale,time,pose.Scale);
    }
    BonePose SampleLocalBone(const SkeletonArtifact& rig, int bone,
                             const SkeletonArtifact* source, int clip, float time) {
        if (bone < 0 || size_t(bone) >= rig.Bones.size()) return {};
        auto pose = rig.Bones[bone].Rest;
        const auto& clips = source ? source->Clips : rig.Clips;
        if (clip < 0 || size_t(clip) >= clips.size()) return pose;
        const auto& tracks = clips[clip].Tracks;
        if (!source) {
            for (const auto& track : tracks) {
                if (track.Bone != uint32_t(bone)) continue;
                ApplyTrack(pose, track, time);
                if (bone == 0 && &track == &tracks.front() && (tracks.size() < 2 || tracks[1].Bone != 0u))
                    return pose;
            }
            return pose;
        }
        const auto& name = rig.Bones[bone].Name;
        // SampleFrom maps to the first matching destination, even for legacy
        // assets with duplicate names. Preserve channel order for split tracks.
        if (rig.FindBone(name) != bone) return pose;
        for (const auto& track : tracks) {
            if (track.Bone >= source->Bones.size() || source->Bones[track.Bone].Name != name) continue;
            ApplyTrack(pose, track, time);
        }
        return pose;
    }
    void SkeletonArtifact::Sample(int index,float time,std::vector<BonePose>& pose) const {
        pose.resize(Bones.size());for(size_t i=0;i<Bones.size();++i)pose[i]=Bones[i].Rest;
        if(index<0 || size_t(index)>=Clips.size())return;
        for(const auto& t:Clips[index].Tracks) ApplyTrack(pose[t.Bone],t,time);
    }
    void SkeletonArtifact::SampleFrom(const SkeletonArtifact& sourceRig,int index,float time,std::vector<BonePose>& pose) const {
        pose.resize(Bones.size());for(size_t i=0;i<Bones.size();++i)pose[i]=Bones[i].Rest;
        if(index<0 || size_t(index)>=sourceRig.Clips.size())return;
        for(const auto& t:sourceRig.Clips[index].Tracks){
            if(t.Bone>=sourceRig.Bones.size())continue;
            const int dst=FindBone(sourceRig.Bones[t.Bone].Name);
            if(dst<0)continue;
            ApplyTrack(pose[dst],t,time);
        }
    }
    void SkeletonArtifact::Matrices(std::span<const BonePose> pose,std::vector<glm::mat4>& globals,std::vector<glm::mat4>& skin) const {
        const size_t count = Bones.size();
        globals.resize(count);
        skin.resize(count);
        for(size_t i=0;i<count;++i){
            const auto& p=pose[i];
            const glm::mat3 r=glm::mat3_cast(p.Rotation);
            glm::mat4 local;
            local[0]=glm::vec4(r[0]*p.Scale.x,0.0f);
            local[1]=glm::vec4(r[1]*p.Scale.y,0.0f);
            local[2]=glm::vec4(r[2]*p.Scale.z,0.0f);
            local[3]=glm::vec4(p.Translation,1.0f);
            const int32_t parent=Bones[i].Parent;
            globals[i]=parent<0?local:globals[parent]*local;
            skin[i]=globals[i]*Bones[i].InverseBind;
        }
    }
}
