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
            if (a.Runtime.Overlay.Weight > 0.0f)
                a.Runtime.Overlay.Time += delta * std::clamp(a.Runtime.Overlay.Speed, 0.0f, 100.0f);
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
                const bool meshChanged = state.ModelIdentity != mesh.Model.get();
                if (meshChanged) {
                    state.CheckedClip = AssetHandle(0);
                    state.Overlay.CheckedClip = AssetHandle(0);
                }
                const Ref<Model> prevActiveModel = state.ExternalModel ? state.ExternalModel : mesh.Model;
                if(uint64_t(a->Clip) && (state.CheckedClip!=a->Clip || state.ClipRevision!=assets.GetImportRevision())) {
                    state.ClipOwner = AssetHandle(0);
                    state.ResolvedClipName.clear();
                    assets.ResolveRigChild(a->Clip,AssetType::SkeletalClip,state.ClipOwner,state.ResolvedClipName);
                    state.CheckedClip=a->Clip;state.ClipRevision=assets.GetImportRevision();
                    state.ExternalModel.reset();
                    if(uint64_t(state.ClipOwner) && state.ClipOwner!=mesh.MeshHandle) {
                        auto ext = assets.LoadMesh(state.ClipOwner);
                        if(ext.Succeeded()) state.ExternalModel = Model::FromArtifact(ext.Asset);
                    }
                } else if (!uint64_t(a->Clip) && state.ExternalModel) {
                    state.ExternalModel.reset();
                    state.CheckedClip = AssetHandle(0);
                    state.ClipOwner = AssetHandle(0);
                    state.ResolvedClipName.clear();
                }
                const bool unresolvedExternal = uint64_t(a->Clip) != 0 && state.ClipOwner != mesh.MeshHandle && !state.ExternalModel;
                const bool useExternal = uint64_t(a->Clip) != 0 && state.ClipOwner != mesh.MeshHandle && state.ExternalModel != nullptr;
                const Model* activeRigModel = useExternal ? state.ExternalModel.get() : mesh.Model.get();
                const SkeletonArtifact& activeRig = useExternal ? state.ExternalModel->GetSkeleton() : rig;
                const auto& name=uint64_t(a->Clip)?state.ResolvedClipName:a->ClipName;
                const int current=unresolvedExternal ? -1 : ((name.empty() && !activeRig.Clips.empty())?0:activeRig.FindClip(name));
                if(state.ModelIdentity!=mesh.Model.get()){
                    state.ModelIdentity=mesh.Model.get();state.CurrentRigModel=activeRigModel;
                    state.Current=current;state.Previous=-1;state.PreviousModel.reset();
                }
                if(state.Current!=current || state.CurrentRigModel!=activeRigModel || state.Restart!=state.AppliedRestart) {
                    state.Previous=state.Current;state.PreviousModel=prevActiveModel;state.PreviousTime=state.Time;
                    state.Current=current;state.CurrentRigModel=activeRigModel;state.Time=0;state.BlendTime=0;state.AppliedRestart=state.Restart;
                }
                if (useExternal)
                    rig.SampleFrom(activeRig, current, ClipTime(activeRig, current, state.Time, a->Loop), pose);
                else
                    rig.Sample(current, ClipTime(rig, current, state.Time, a->Loop), pose);
                if(state.Previous>=0 && state.BlendTime<a->BlendDuration && a->BlendDuration>0.0f) {
                    std::vector<BonePose> from;
                    const SkeletonArtifact& prevRig = state.PreviousModel ? state.PreviousModel->GetSkeleton() : rig;
                    if (&prevRig == &rig)
                        rig.Sample(state.Previous, ClipTime(rig, state.Previous, state.PreviousTime, a->Loop), from);
                    else
                        rig.SampleFrom(prevRig, state.Previous, ClipTime(prevRig, state.Previous, state.PreviousTime, a->Loop), from);
                    const float mix=state.BlendTime/a->BlendDuration;
                    for(size_t i=0;i<pose.size() && i<from.size();++i) {
                        pose[i].Translation=glm::mix(from[i].Translation,pose[i].Translation,mix);
                        pose[i].Scale=glm::mix(from[i].Scale,pose[i].Scale,mix);
                        pose[i].Rotation=glm::normalize(glm::slerp(from[i].Rotation,pose[i].Rotation,mix));
                    }
                } else { state.Previous=-1; state.PreviousModel.reset(); }

                // Optional AvatarMask overlay layer (e.g., upper-body shooting/reloading over lower-body walk).
                auto& ov = state.Overlay;
                if (ov.Weight > 0.001f && (uint64_t(ov.Clip) || !ov.ClipName.empty())) {
                    if (uint64_t(ov.Clip) && (ov.CheckedClip != ov.Clip || ov.ClipRevision != assets.GetImportRevision())) {
                        ov.ClipOwner = AssetHandle(0);
                        ov.ResolvedClipName.clear();
                        assets.ResolveRigChild(ov.Clip, AssetType::SkeletalClip, ov.ClipOwner, ov.ResolvedClipName);
                        ov.CheckedClip = ov.Clip; ov.ClipRevision = assets.GetImportRevision();
                        ov.ExternalModel.reset();
                        if (uint64_t(ov.ClipOwner) && ov.ClipOwner != mesh.MeshHandle) {
                            auto ext = assets.LoadMesh(ov.ClipOwner);
                            if (ext.Succeeded()) ov.ExternalModel = Model::FromArtifact(ext.Asset);
                        }
                    } else if (!uint64_t(ov.Clip) && ov.ExternalModel) {
                        ov.ExternalModel.reset();
                        ov.CheckedClip = AssetHandle(0);
                        ov.ClipOwner = AssetHandle(0);
                        ov.ResolvedClipName.clear();
                    }
                    const bool ovUnresolved = uint64_t(ov.Clip) != 0 && ov.ClipOwner != mesh.MeshHandle && !ov.ExternalModel;
                    const bool ovExt = uint64_t(ov.Clip) != 0 && ov.ClipOwner != mesh.MeshHandle && ov.ExternalModel != nullptr;
                    const SkeletonArtifact& ovRig = ovExt ? ov.ExternalModel->GetSkeleton() : rig;
                    const std::string& ovName = uint64_t(ov.Clip) ? ov.ResolvedClipName : ov.ClipName;
                    const int ovIdx = ovUnresolved ? -1 : ((ovName.empty() && !ovRig.Clips.empty()) ? 0 : ovRig.FindClip(ovName));
                    const int maskRoot = ov.MaskRootBone.empty() ? -1 : rig.FindBone(ov.MaskRootBone);
                    const bool validMask = ov.MaskRootBone.empty() || maskRoot >= 0;
                    if (ovIdx >= 0 && validMask) {
                        std::vector<BonePose> ovPose;
                        const float ovTime = ClipTime(ovRig, ovIdx, ov.Time, ov.Loop);
                        if (ovExt) rig.SampleFrom(ovRig, ovIdx, ovTime, ovPose);
                        else rig.Sample(ovIdx, ovTime, ovPose);
                        const float w = std::clamp(ov.Weight, 0.0f, 1.0f);
                        for (size_t i = 0; i < pose.size() && i < ovPose.size(); ++i) {
                            if (maskRoot >= 0 && !rig.IsDescendantOf(int(i), maskRoot)) continue;
                            pose[i].Translation = glm::mix(pose[i].Translation, ovPose[i].Translation, w);
                            pose[i].Scale = glm::mix(pose[i].Scale, ovPose[i].Scale, w);
                            pose[i].Rotation = glm::normalize(glm::slerp(pose[i].Rotation, ovPose[i].Rotation, w));
                        }
                    }
                }

                // Procedural bone overrides (Aim / LookAt / MultiAimConstraint equivalent).
                for (const auto& bo : state.BoneOverrides) {
                    const int boneIdx = rig.FindBone(bo.BoneName);
                    if (boneIdx < 0 || size_t(boneIdx) >= pose.size()) continue;
                    const float qLenSq = glm::dot(bo.Rotation, bo.Rotation);
                    if (!std::isfinite(qLenSq) || qLenSq < 1e-6f) continue;
                    const glm::quat unitOverride = glm::normalize(bo.Rotation);
                    const float w = std::clamp(bo.Weight, 0.0f, 1.0f);
                    const glm::quat targetRot = bo.Additive
                        ? glm::normalize(unitOverride * pose[boneIdx].Rotation)
                        : unitOverride;
                    pose[boneIdx].Rotation = glm::normalize(glm::slerp(pose[boneIdx].Rotation, targetRot, w));
                }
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
