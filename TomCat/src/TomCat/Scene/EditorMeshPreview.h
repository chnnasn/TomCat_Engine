#pragma once
#include "TomCat/Core/Base.h"
#include <glm/glm.hpp>

namespace TomCat {
    class Mesh;
    class Scene;
    class Texture2D;

    // A transient draw substitution, scoped to a single editor camera pass.
    // No authoring mesh or draft is installed on the ECS component.
    struct EditorMeshPreview {
        Scene* owner=nullptr;
        uint32_t entity=0;
        glm::mat4 world{1};
        Ref<Mesh> mesh;
        Ref<Texture2D> albedo;
        bool fallbackOnly=false;
        static inline thread_local const EditorMeshPreview* current=nullptr;
        struct Scope {
            const EditorMeshPreview* previous=current;
            explicit Scope(const EditorMeshPreview* preview) { current=preview; }
            ~Scope() { current=previous; }
        };
    };
}
