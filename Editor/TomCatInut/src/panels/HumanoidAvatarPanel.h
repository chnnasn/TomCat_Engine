#pragma once

#include "TomCat/Scene/CharacterAnimationAdvanced.h"

namespace TomCat {
    class Entity;
    class HumanoidAvatarPanel
    {
        struct Draft
        {
            HumanoidAvatarAsset Avatar;
            std::string Saved, Error;
            std::vector<float> Weights, SavedWeights;
            uint64_t Mesh = 0;
            bool Initialized = false, Retarget = false, WasRetarget = false;
            bool MoveGoal = false, EditPole = false, Dragging = false, Cancelled = false;
            int Limb = 0;
            float Time = 0;
            glm::vec3 DragStart{0};
        };
        std::unordered_map<uint64_t,Draft> m_Drafts;
        const void* m_Scene = nullptr;
        bool Draw(Entity entity, bool edit);

    public:
        bool OnImGuiRender(bool* open, Entity entity, bool edit);
        bool DrawGoal(Entity entity, const glm::mat4& view, const glm::mat4& projection,
                      bool& dragging, bool& hovered);
    };
} // namespace TomCat
