#pragma once
#include "TomCat/Core/Base.h"
#include "TomCat/Renderer/Renderer2D.h"
#include "TomCat/Scene/SceneWorld.h"

namespace TomCat {
    class Scene;
    struct Grid2D;
    struct Tilemap2D;

    class SceneChunkCache {
    public:
        SceneChunkCache();
        ~SceneChunkCache();
        struct Sprite { ekit::Entity Entity; glm::mat4 World; };
        struct Cell { size_t Index; glm::mat4 Local; };
        const std::vector<Sprite>& SelectSprites(Scene& scene, const glm::mat4& vp,
            bool editor, Renderer2D::SceneRenderDiagnostics& diagnostics);
        const std::vector<Cell>& SelectTiles(ekit::Entity entity, const Tilemap2D& map,
            const Grid2D* grid, const glm::mat4& localVP, Renderer2D::SceneRenderDiagnostics& diagnostics);
        void PruneTilemaps(const TomCat::SceneWorld& registry);
    private:
        struct Data;
        Scope<Data> m_Data;
    };
}
