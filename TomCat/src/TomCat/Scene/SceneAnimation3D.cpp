#include "tcpch.h"
#include "Scene.h"
#include "Entity.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/Renderer3D.h"
#include <glm/gtc/matrix_transform.hpp>

namespace TomCat {
    namespace {
        float ClipTime(const SkeletonArtifact& rig,int index,float time,bool loop) {
            if(index<0 || size_t(index)>=rig.Clips.size()) return 0;
            const float duration=rig.Clips[index].Duration;
            return duration>0 && loop ? std::fmod(std::max(0.f,time),duration) : std::clamp(time,0.f,duration);
        }
    }
    void Scene::AdvanceAnimations3D(float delta,bool editor) {
        if(!std::isfinite(delta) || delta<=0) return;
        for(auto raw:m_Registry.view<Animator3DComponent>()) {
            auto& a=m_Registry.get<Animator3DComponent>(raw);
            Entity entity(raw,this);
            if(!a.Enabled || !a.Playing || (editor?!IsVisibleInEditorScene(entity):!IsActiveInHierarchy(entity))) continue;
            const float step=delta*std::clamp(a.Speed,0.f,100.f);
            a.Runtime.Time+=step;a.Runtime.PreviousTime+=step;a.Runtime.BlendTime+=delta;
        }
    }
    void Scene::SubmitSkinnedMeshes(bool editor) {
        const Frustum camera(Renderer3D::GetViewProjection());
        const auto shadows=Renderer3D::GetShadowViewProjections();
        auto& assets=AssetManager::Get();
        for(auto raw:m_Registry.view<SkinnedMeshComponent,Transform,ID>()) {
            Entity entity(raw,this);
            auto& mesh=m_Registry.get<SkinnedMeshComponent>(raw);
            if(!mesh.Enabled || (editor?!IsVisibleInEditorScene(entity):!IsActiveInHierarchy(entity)))continue;
            m_RenderCache.ResolveGeometry(mesh);
            if(!mesh.Model || mesh.Model->GetSkeleton().Bones.empty())continue;
            if(uint64_t(mesh.Skeleton)){
                if(mesh.CheckedSkeleton!=mesh.Skeleton || mesh.SkeletonRevision!=assets.GetImportRevision()) {
                    std::string name;
                    assets.ResolveRigChild(mesh.Skeleton,AssetType::Skeleton,mesh.SkeletonOwner,name);
                    mesh.CheckedSkeleton=mesh.Skeleton;mesh.SkeletonRevision=assets.GetImportRevision();
                }
                if(mesh.SkeletonOwner!=mesh.MeshHandle) continue;
            }
            const auto& rig=mesh.Model->GetSkeleton();
            auto* a=m_Registry.try_get<Animator3DComponent>(raw);
            auto world=GetRuntimeRenderTransform(entity.GetUUID());
            glm::vec3 lo,hi;
            if(mesh.Model->GetBounds(lo,hi) && !(a && a->AlwaysUpdate)) {
                const glm::vec3 padding(std::max(0.f,mesh.BoundsPadding));
                const auto bounds=RenderBounds::Transform(lo-padding,hi+padding,world);
                if(!camera.Intersects(bounds) && (!mesh.CastShadows || std::none_of(shadows.begin(),shadows.end(),
                    [&](const auto& vp){return Frustum(vp).Intersects(bounds);})))continue;
            }
            std::vector<BonePose> pose;
            if(a && a->Enabled){
                auto& state=a->Runtime;
                if(uint64_t(a->Clip) && (state.CheckedClip!=a->Clip || state.ClipRevision!=assets.GetImportRevision())) {
                    assets.ResolveRigChild(a->Clip,AssetType::SkeletalClip,state.ClipOwner,state.ResolvedClipName);
                    state.CheckedClip=a->Clip;state.ClipRevision=assets.GetImportRevision();
                }
                const auto& name=uint64_t(a->Clip)?state.ResolvedClipName:a->ClipName;
                const bool valid=!uint64_t(a->Clip) || state.ClipOwner==mesh.MeshHandle;
                const int current=valid?(name.empty() && !rig.Clips.empty()?0:rig.FindClip(name)):-1;
                if(state.ModelIdentity!=mesh.Model.get()){
                    state.ModelIdentity=mesh.Model.get();state.Current=current;state.Previous=-1;
                }
                if(state.Current!=current || state.Restart!=state.AppliedRestart) {
                    state.Previous=state.Current;state.PreviousTime=state.Time;
                    state.Current=current;state.Time=0;state.BlendTime=0;state.AppliedRestart=state.Restart;
                }
                rig.Sample(current,ClipTime(rig,current,state.Time,a->Loop),pose);
                if(state.Previous>=0 && state.BlendTime<a->BlendDuration) {
                    std::vector<BonePose> from;
                    rig.Sample(state.Previous,ClipTime(rig,state.Previous,state.PreviousTime,a->Loop),from);
                    const float mix=state.BlendTime/a->BlendDuration;
                    for(size_t i=0;i<pose.size();++i) {
                        pose[i].Translation=glm::mix(from[i].Translation,pose[i].Translation,mix);
                        pose[i].Scale=glm::mix(from[i].Scale,pose[i].Scale,mix);
                        pose[i].Rotation=glm::normalize(glm::slerp(from[i].Rotation,pose[i].Rotation,mix));
                    }
                } else state.Previous=-1;
            } else rig.Sample(-1,0,pose);
            if(!mesh.Palette)mesh.Palette=CreateRef<std::vector<glm::mat4>>();
            rig.Matrices(pose,mesh.Bones,*mesh.Palette);
            size_t i=0;
            for(const auto& part:mesh.Model->GetSubmeshes()) {
                Renderer3D::Surface surface;
                surface.CastShadows=mesh.CastShadows;surface.ReceiveShadows=mesh.ReceiveShadows;
                surface.BoundsPadding=mesh.BoundsPadding;surface.Skin=mesh.Palette;
                const auto override=mesh.SlotMaterial(i);
                surface.Material=override?override:part.Material;
                Renderer3D::SetSurface(surface);
                Renderer3D::DrawMesh(part.Mesh,world,override?nullptr:part.DiffuseTexture,
                    override?mesh.Color:mesh.Color*part.DiffuseColor,part.UseTexture,int(raw));++i;
            }
        }
        Renderer3D::SetSurface({});
        for(auto raw:m_Registry.view<BoneAttachmentComponent,Transform>()) {
            Entity socket(raw,this);const auto& bind=socket.GetComponent<BoneAttachmentComponent>();
            if(!bind.Enabled || (editor?!IsVisibleInEditorScene(socket):!IsActiveInHierarchy(socket)))continue;
            const auto target=uint64_t(bind.Target)?FindEntityByUUID(bind.Target):GetParent(socket);
            if(!target || !target.HasComponent<SkinnedMeshComponent>())continue;
            const auto& mesh=target.GetComponent<SkinnedMeshComponent>();
            if(!mesh.Enabled || !mesh.Model)continue;
            int index=mesh.Model->GetSkeleton().FindBone(bind.Bone);
            if(index<0 || size_t(index)>=mesh.Bones.size())continue;
            SetWorldTransform(socket,GetRuntimeRenderTransform(target.GetUUID())*mesh.Bones[index]*
                Math::ComposeTransform(bind.Offset,bind.Rotation,bind.Scale));
        }
    }
}
