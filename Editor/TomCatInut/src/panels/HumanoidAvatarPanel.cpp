#include "panels/HumanoidAvatarPanel.h"
#include "../WeightCurveEditor.h"
#include "../DocumentCommands.h"
#include "SceneHierarchyDetail.h"
#include "TomCat/Editor/EditorControls.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Scene/AvatarBinding.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Utils/PlatformUtils.h"
#include <glm/gtc/type_ptr.hpp>
#include <array>
#include <cstdio>
#include "ImGuizmo.h"

namespace TomCat {

    bool HumanoidAvatarPanel::OnImGuiRender(bool* open, Entity entity, bool edit)
    {
        ImGui::SetNextWindowSize({490,600},ImGuiCond_FirstUseEver);
        bool changed=false;
        if (ImGui::Begin("Humanoid Avatar",open)) changed=Draw(entity,edit);
        ImGui::End();
        return changed;
    }

    bool HumanoidAvatarPanel::Draw(Entity e,bool edit)
    {
        if (!e || !e.HasComponent<SkinnedMeshComponent>() || !e.HasComponent<Animator3DComponent>()) {
            ImGui::TextWrapped("Select an entity with Skinned Mesh and Animator 3D.");
            return false;
        }
        auto& mesh=e.GetComponent<SkinnedMeshComponent>();
        auto& animator=e.GetComponent<Animator3DComponent>();
        if (!mesh.Model || mesh.Model->GetSkeleton().Bones.empty()) {
            ImGui::TextWrapped("Assign a skinned model and wait for its skeleton to load.");
            return false;
        }
        if (e.HasComponent<AnimatorComponent>() && e.ReadComponent<AnimatorComponent>().Enabled) {
            ImGui::TextWrapped("The unified Animator owns this pose. Disable it to edit Animator 3D controls.");
            return false;
        }
        if (edit && m_Scene!=e.GetScene()) { m_Scene=e.GetScene(); m_Drafts.clear(); }
        const auto& rig=mesh.Model->GetSkeleton();
        const auto& shapes=mesh.Model->GetMorphTargets();
        ImGui::Text("%s    /    %zu bones    /    %zu shapes",e.GetName().c_str(),rig.Bones.size(),shapes.size());
        if (!edit) {
            ImGui::TextDisabled("Runtime    %.2f s    %u active shapes",animator.Runtime.Time,mesh.ActiveMorphTargets);
            return false;
        }
        auto& draft=m_Drafts[uint64_t(e.GetUUID())];
        auto& avatar=draft.Avatar;
        if (!draft.Initialized || draft.Mesh!=uint64_t(mesh.MeshHandle) || draft.Saved!=animator.AvatarMapping
            || draft.WasRetarget!=animator.EnableHumanoidRetargeting || draft.SavedWeights!=mesh.MorphWeights) {
            draft=Draft{};
            draft.Initialized=true;
            draft.Saved=animator.AvatarMapping;
            draft.Mesh=uint64_t(mesh.MeshHandle);
            draft.Retarget=draft.WasRetarget=animator.EnableHumanoidRetargeting;
            draft.Weights=draft.SavedWeights=mesh.MorphWeights;
            draft.Weights.resize(std::min<size_t>(256,shapes.size()));
            if (draft.Saved.empty() || !avatar.DeserializeFromYaml(draft.Saved,&draft.Error))
                avatar=GuessAvatar(rig);
        }
        auto report=BindAvatar(avatar,rig);
        if (ImGui::Button("Auto map")) {
            avatar.Mappings=GuessAvatar(rig).Mappings;
            draft.Error.clear();
        }
        ImGui::SameLine();
        if (ImGui::Button("Revert")) { draft.Initialized=false; return false; }
        ImGui::SameLine();
        if (ImGui::Button("Copy YAML")) ImGui::SetClipboardText(avatar.SerializeToYaml().c_str());
        ImGui::SameLine();
        if (ImGui::Button("Paste YAML")) {
            const char* text=ImGui::GetClipboardText();
            draft.Error.clear();
            if (!text || std::strlen(text)>131072) draft.Error="Missing or oversized avatar";
            else avatar.DeserializeFromYaml(text,&draft.Error);
        }
        ImGui::SameLine();
        if (ImGui::Button("Save .tcavatar")) {
            const auto dst = FileDialogs::SaveFile("TomCat Avatar (*.tcavatar)\0*.tcavatar\0");
            if (!dst.empty()) {
                draft.Error.clear();
                avatar.SaveToFile(dst, &draft.Error);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Load .tcavatar")) {
            const auto src = FileDialogs::OpenFile("TomCat Avatar (*.tcavatar;*.yaml)\0*.tcavatar;*.yaml\0");
            if (!src.empty()) {
                draft.Error.clear();
                avatar.LoadFromFile(src, &draft.Error);
            }
        }
        EditorUI::Checkbox("Retarget external clips",&draft.Retarget);
        if (ImGui::BeginTabBar("##AvatarTools")) {
            if (ImGui::BeginTabItem("Skeleton")) {
                EditorUI::DragFloat("Hip height",&avatar.HipHeight,.01f,.1f,5.f,"%.2f m");
                EditorUI::DragFloat("Leg length",&avatar.LegLength,.01f,.1f,5.f,"%.2f m");
                for (size_t i=0;i<avatar.Mappings.size();++i) {
                    auto& m=avatar.Mappings[i];
                    auto bone=HumanoidBone(i);
                    std::string label=HumanoidAvatarAsset::BoneToString(bone);
                    if (HumanoidAvatarAsset::IsRequiredBone(bone)) label+=" *";
                    if (EditorUI::BeginCombo(label.c_str(),m.SourceBoneName.empty() ? "Unmapped" : m.SourceBoneName.c_str())) {
                        if (ImGui::Selectable("Unmapped",m.SourceBoneIndex<0)) m={};
                        for (size_t j=0;j<rig.Bones.size();++j) {
                            const auto& b=rig.Bones[j];
                            ImGui::PushID(int(j));
                            if (ImGui::Selectable(b.Name.c_str(),m.SourceBoneIndex==int(j)))
                                m={b.Name,int(j),b.Rest.Rotation,glm::length(b.Rest.Translation),BuildBonePath(rig,j)};
                            ImGui::PopID();
                        }
                        ImGui::EndCombo();
                    }
                }
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Hand & foot IK")) {
                const char* limbs[]={"Left hand","Right hand","Left foot","Right foot"};
                EditorUI::Combo("Limb",&draft.Limb,limbs,4);
                auto& goal=avatar.Goals[draft.Limb];
                EditorUI::SliderFloat("Influence",&goal.Weight,0.f,1.f);
                ImGui::PushID(draft.Limb);
                EditorUI::Label("Target");
                HierarchyDetail::DrawCinematicEntity(*e.GetScene(),goal.TargetEntityId,TimelineAsset::Kind::Transform);
                ImGui::PopID();
                if (goal.TargetEntityId) {
                    EditorUI::DragFloat3("Local offset",&goal.LocalOffset.x,.01f,-100.f,100.f);
                    const auto target=e.GetScene()->FindEntityByUUID(UUID(goal.TargetEntityId));
                    if (!target || !e.GetScene()->IsActiveInHierarchy(target))
                        ImGui::TextWrapped("Target missing or inactive. IK will pause until it is available.");
                    if (ImGui::SmallButton("Clear target entity")) goal.TargetEntityId = 0;
                } else EditorUI::DragFloat3("Local goal",&goal.Target.x,.01f,-1000.f,1000.f);
                EditorUI::DragFloat3("Pole",&goal.Pole.x,.01f,-1000.f,1000.f);
                EditorUI::Checkbox("Scene handle",&draft.MoveGoal);
                if (draft.MoveGoal) EditorUI::Checkbox("Move pole",&draft.EditPole);
                PoseSolver::Pose pose;
                for (const auto& bone:rig.Bones) pose.push_back(bone.Rest);
                const int tip=avatar.Mappings[size_t(HumanoidBone::LeftHand)+3*draft.Limb].SourceBoneIndex;
                if (!goal.TargetEntityId && tip>=0 && size_t(tip)<pose.size() && ImGui::Button("Use rest position"))
                    goal.Target=PoseSolver::Global(rig,pose,tip).Translation;
                if (!goal.TargetEntityId) ImGui::TextDisabled("Rest pose residual   %.1f mm",1000.f*SolveAvatarGoals(avatar,rig,pose));
                ImGui::TextWrapped("Use the move tool in Scene. Escape cancels a drag. Apply saves all draft changes together.");
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Expressions")) {
                if (draft.Weights.empty()) ImGui::TextDisabled("No morph targets in this model.");
                if (ImGui::SmallButton("Save .tcexpr")) {
                    const auto dst = FileDialogs::SaveFile("TomCat Expression (*.tcexpr)\0*.tcexpr\0");
                    if (!dst.empty()) HumanoidAvatarAsset::SaveExpressionClip(dst, avatar.Expressions, avatar.ExpressionDuration, avatar.Presets, &draft.Error);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Load .tcexpr")) {
                    const auto src = FileDialogs::OpenFile("TomCat Expression (*.tcexpr)\0*.tcexpr\0");
                    if (!src.empty()) HumanoidAvatarAsset::LoadExpressionClip(src, avatar.Expressions, avatar.ExpressionDuration, avatar.Presets, &draft.Error);
                }
                if (!avatar.Presets.empty() && ImGui::CollapsingHeader("Presets", ImGuiTreeNodeFlags_DefaultOpen)) {
                    for (size_t pi = 0; pi < avatar.Presets.size(); ++pi) {
                        ImGui::PushID(int(pi));
                        if (ImGui::SmallButton(avatar.Presets[pi].Name.c_str())) {
                            for (size_t wi = 0; wi < draft.Weights.size() && wi < shapes.size(); ++wi) {
                                auto it = avatar.Presets[pi].Weights.find(shapes[wi].Name);
                                draft.Weights[wi] = it != avatar.Presets[pi].Weights.end() ? it->second : 0.0f;
                            }
                        }
                        ImGui::SameLine();
                        bool rm = ImGui::SmallButton("x");
                        ImGui::PopID();
                        if (rm) { avatar.Presets.erase(avatar.Presets.begin() + pi); break; }
                    }
                }
                if (!draft.Weights.empty() && ImGui::SmallButton("Save as Preset")) {
                    ExpressionPreset p;
                    p.Name = "Preset " + std::to_string(avatar.Presets.size() + 1);
                    for (size_t wi = 0; wi < draft.Weights.size() && wi < shapes.size(); ++wi)
                        if (draft.Weights[wi] > 1e-4f) p.Weights[shapes[wi].Name] = draft.Weights[wi];
                    avatar.Presets.push_back(std::move(p));
                }
                float minimum=.01f;
                for (const auto& curve:avatar.Expressions)
                    if (!curve.Keys.empty()) minimum=std::max(minimum,curve.Keys.back().x);
                EditorUI::DragFloat("Duration",&avatar.ExpressionDuration,.01f,minimum,3600.f,"%.2f s",ImGuiSliderFlags_AlwaysClamp);
                draft.Time=std::clamp(draft.Time,0.f,avatar.ExpressionDuration);
                EditorUI::SliderFloat("Sample time",&draft.Time,0.f,avatar.ExpressionDuration,"%.3f s");
                for (size_t i=0;i<draft.Weights.size();++i) {
                    const auto& name=shapes[i].Name;
                    ImGui::PushID(int(i));
                    EditorUI::SliderFloat(name.c_str(),&draft.Weights[i],0.f,1.f);
                    auto& curves=avatar.Expressions;
                    auto curve=std::find_if(curves.begin(),curves.end(),[&](auto& c){return c.Target==name;});
                    if (ImGui::SmallButton("Set key")) {
                        if (curve==curves.end()) { curves.push_back({name,{}}); curve=std::prev(curves.end()); }
                        auto& keys=curve->Keys;
                        auto it=std::lower_bound(keys.begin(),keys.end(),draft.Time,
                            [](glm::vec2 k,float t){return k.x<t;});
                        if (it!=keys.end() && it->x==draft.Time) it->y=draft.Weights[i];
                        else keys.insert(it,{draft.Time,draft.Weights[i]});
                    }
                    if (curve!=curves.end()) {
                        ImGui::SameLine();
                        ImGui::TextDisabled("Sample %.3f",curve->Sample(draft.Time));
                        if (ImGui::TreeNode("Edit Curve"))
                        {
                            const auto keyId=ImGui::GetID("##SelectedKey");
                            std::vector<LayerWeightKey> keys;
                            for (const auto& k:curve->Keys) keys.push_back({k.x,k.y});
                            int selected=ImGui::GetStateStorage()->GetInt(keyId,-1);
                            if (DrawWeightCurve(keys,selected,avatar.ExpressionDuration,false,draft.Time))
                            {
                                curve->Keys.clear();
                                for (const auto& k:keys) curve->Keys.push_back({k.Phase,k.Weight});
                                if (selected>=0)
                                {
                                    draft.Time=keys[selected].Phase;
                                    draft.Weights[i]=keys[selected].Weight;
                                }
                            }
                            ImGui::GetStateStorage()->SetInt(keyId,selected);
                            ImGui::TreePop();
                        }
                        for (auto it=curve->Keys.begin();it!=curve->Keys.end();++it) {
                            ImGui::PushID(int(it-curve->Keys.begin()));
                            if (ImGui::SmallButton("Load")) { draft.Time=it->x; draft.Weights[i]=it->y; }
                            ImGui::SameLine();
                            ImGui::Text("%.3f s    %.3f",it->x,it->y);
                            ImGui::SameLine();
                            bool remove=ImGui::SmallButton("Remove");
                            ImGui::PopID();
                            if (remove) { curve->Keys.erase(it); break; }
                        }
                        if (curve->Keys.empty()) curves.erase(curve);
                    }
                    ImGui::PopID();
                }
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        report=BindAvatar(avatar,rig);
        for (auto& message:report.Errors) ImGui::TextWrapped("%s",message.c_str());
        if (!report.Warnings.empty() && ImGui::TreeNode("Optional bones")) {
            for (auto& message:report.Warnings) ImGui::TextWrapped("%s",message.c_str());
            ImGui::TreePop();
        }
        if (!draft.Error.empty()) ImGui::TextWrapped("%s",draft.Error.c_str());
        const bool needsRig=draft.Retarget || std::any_of(avatar.Goals.begin(),avatar.Goals.end(),
            [](const LimbGoal& goal){return goal.Weight>0;});
        ImGui::BeginDisabled(needsRig && !report.Valid);
        bool apply=DocumentCommands::Button("Apply to Animator 3D");
        ImGui::EndDisabled();
        if (!apply) return false;
        const auto yaml=avatar.SerializeToYaml();
        HumanoidAvatarAsset check;
        if (yaml.size()>131072) { draft.Error="Mapping exceeds 128 KiB"; return false; }
        if (!check.DeserializeFromYaml(yaml,&draft.Error)) return false;
        animator.AvatarMapping=yaml;
        animator.EnableHumanoidRetargeting=draft.Retarget;
        ++animator.Runtime.PoseRevision;
        mesh.MorphWeights=draft.Weights;
        draft.Initialized=false;
        return true;
    }

    bool HumanoidAvatarPanel::DrawGoal(Entity e,const glm::mat4& view,const glm::mat4& projection,
                                        bool& dragging,bool& hovered)
    {
        if (!e || e.GetScene()!=m_Scene || !e.HasComponent<SkinnedMeshComponent>()) return false;
        auto it=m_Drafts.find(uint64_t(e.GetUUID()));
        if (it==m_Drafts.end() || !it->second.MoveGoal) return false;
        auto& draft=it->second;
        auto& goal=draft.Avatar.Goals[draft.Limb];
        const bool bound=!draft.EditPole && goal.TargetEntityId!=0;
        auto& point=draft.EditPole ? goal.Pole : (bound ? goal.LocalOffset : goal.Target);
        const auto reference=bound ? e.GetScene()->FindEntityByUUID(UUID(goal.TargetEntityId)) : e;
        if (!reference || !reference.HasComponent<Transform>()) { draft.Dragging=false; return false; }
        auto world=reference.ReadComponent<Transform>().GetTransform();
        if (!(std::abs(glm::determinant(world))>1e-7f)) return true;
        glm::mat4 handle(1);
        handle[3]=world*glm::vec4(point,1);
        ImGuizmo::Manipulate(glm::value_ptr(view),glm::value_ptr(projection),ImGuizmo::TRANSLATE,
            ImGuizmo::WORLD,glm::value_ptr(handle));
        dragging=ImGuizmo::IsUsing();
        hovered=ImGuizmo::IsOver(ImGuizmo::TRANSLATE);
        if (dragging && !draft.Dragging) { draft.DragStart=point; draft.Cancelled=false; }
        if (dragging && ImGui::IsKeyPressed(ImGuiKey_Escape)) draft.Cancelled=true;
        if (dragging) point=draft.Cancelled ? draft.DragStart : glm::vec3(glm::inverse(world)*handle[3]);
        draft.Dragging=dragging;
        return true;
    }

} // namespace TomCat
