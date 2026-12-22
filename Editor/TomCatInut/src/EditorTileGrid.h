#pragma once

#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include <ImGui/imgui.h>
#include <algorithm>
#include <cmath>
#include <optional>

namespace TomCat::EditorTileGrid {

// Draw on the Scene image, without submitting pickable geometry or accessing
// the sparse cell list. Grid-only selections have no Tilemap to enumerate.
inline int Draw(Entity selected, const glm::mat4& vp, glm::vec2 topLeft, glm::vec2 bottomRight,
    std::optional<glm::ivec2>* hit = nullptr)
{
    if (hit) hit->reset();
    if (!selected || (!selected.HasComponent<Grid2D>() && !selected.HasComponent<Tilemap2D>()))
        return 0;
    auto& scene = *selected.GetScene();
    if (!scene.IsVisibleInEditorScene(selected)) return 0;
    const glm::vec2 size = bottomRight - topLeft;
    if (!(size.x > 1 && size.y > 1)) return 0;
    const bool isMap = selected.HasComponent<Tilemap2D>();
    const Entity owner = isMap ? scene.GetParent(selected) : selected;
    const Grid2D* grid = owner && owner.HasComponent<Grid2D>() ? &owner.ReadComponent<Grid2D>() : nullptr;
    const Tilemap2D empty;
    const auto& map = isMap ? selected.ReadComponent<Tilemap2D>() : empty;
    const bool flat = grid && grid->Layout == GridCellLayout2D::HexagonFlatTop;
    const bool hex = flat || (grid && grid->Layout == GridCellLayout2D::Hexagon);

    // Work in units of the runtime cell lattice. For staggered hex rows,
    // using two rows gives the vertical axis without an odd-row offset.
    auto center = [&](int x,int y) {
        TilemapCell cell;
        cell.Coordinate = flat ? glm::ivec2(y,x) : glm::ivec2(x,y);
        return glm::vec3(Tilemap2DRuntime::GetCellTransform(map,cell,grid)[3]);
    };
    const glm::dmat4 clip = glm::dmat4(vp) * glm::dmat4(scene.GetRuntimeRenderTransform(selected.GetUUID()));
    const glm::dvec4 origin = clip[3];
    const glm::dvec4 dx = clip * glm::dvec4(center(1,0),0);
    const glm::dvec4 dy = clip * glm::dvec4(hex ? center(0,2)*.5f : center(0,1),0);
    auto xyw = [](glm::dvec4 v) { return glm::dvec3(v.x,v.y,v.w); };
    const glm::dmat3 plane(xyw(dx),xyw(dy),xyw(origin));
    const double det = glm::determinant(plane);
    if (!std::isfinite(det) || det == 0) return 0;

    // Back-project the viewport onto the plane. Bound the far extent near
    // a perspective horizon so very distant lines cannot swamp the UI.
    const auto inverse = glm::inverse(plane);
    glm::dvec3 corners[4];
    double nearest = 0;
    for (int i=0;i<4;++i) {
        corners[i] = inverse * glm::dvec3(i&1 ? 1 : -1,i&2 ? 1 : -1,1);
        nearest = std::max(nearest,corners[i].z);
    }
    if (!(nearest > 0)) return 0;
    glm::dvec2 lo(1e10), hi(-1e10);
    auto include = [&](glm::dvec3 p) {
        const glm::dvec2 cell = glm::dvec2(p)/p.z;
        lo = glm::min(lo,cell);
        hi = glm::max(hi,cell);
    };
    const double limit = nearest/24;
    for (int i=0;i<4;++i) {
        const auto p = corners[i];
        if (p.z < limit) continue;
        include(p);
        for (int neighbor : {i^1,i^2}) {
            const auto q = corners[neighbor];
            if (q.z < limit) include(glm::mix(p,q,(p.z-limit)/(p.z-q.z)));
        }
    }
    if (!(lo.x <= hi.x && lo.y <= hi.y) || glm::any(glm::greaterThan(glm::max(glm::abs(lo),glm::abs(hi)),glm::dvec2(1e10))))
        return 0;

    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect({topLeft.x,topLeft.y},{bottomRight.x,bottomRight.y},true);
    auto pixel = [&](glm::dvec4 p) {
        return ImVec2(float(topLeft.x + (.5+.5*p.x/p.w)*size.x),
                      float(topLeft.y + (.5-.5*p.y/p.w)*size.y));
    };
    const float scale = std::max(1.f,ImGui::GetFontSize()/16.f);
    int lines = 0;
    auto line = [&](glm::dvec2 from,glm::dvec2 to,bool major) {
        glm::dvec4 a = origin + dx*from.x + dy*from.y;
        glm::dvec4 b = origin + dx*to.x + dy*to.y;
        // Clip before dividing by w, including lines crossing the near plane.
        for (int k=0;k<3;++k) for (double sign : {-1.,1.}) {
            const double u = a.w+sign*a[k], v = b.w+sign*b[k];
            if (u<0 && v<0) return;
            if (u<0) a = glm::mix(a,b,u/(u-v));
            else if (v<0) b = glm::mix(a,b,u/(u-v));
        }
        if (!(a.w>0 && b.w>0)) return;
        const auto p = pixel(a), q = pixel(b);
        if (major) draw->AddLine(p,q,IM_COL32(14,23,34,115),3*scale);
        draw->AddLine(p,q,major ? IM_COL32(146,210,255,215) : IM_COL32(193,218,239,116),scale);
        ++lines;
    };

    const glm::dvec2 span = hi-lo;
    if (hex) {
        // Three unique edges per cell. At overview scales keep a bounded
        // lattice instead of submitting thousands of sub-pixel polygons.
        double step = 1;
        while ((span.x/step+4)*(span.y/step+4)>1200) step*=2;
        const double r = step/3;
        const auto first = static_cast<int64_t>(std::floor(lo.y/step))-1;
        for (auto row=first;row<=std::ceil(hi.y/step)+1;++row) {
            const double y = row*step;
            for (double col=std::floor(lo.x/step)-1;col<=std::ceil(hi.x/step)+1;++col) {
                const double x = (col + ((row&1) ? .5 : 0))*step;
                line({x-step*.5,y+r},{x,y+2*r},false);
                line({x,y+2*r},{x+step*.5,y+r},false);
                line({x+step*.5,y+r},{x+step*.5,y-r},false);
            }
        }
    } else {
        for (int axis=0;axis<2;++axis) {
            double step=1;
            while (span[axis]/step > std::min(256.,std::max(size.x,size.y)/(8.*scale))) step*=2;
            for (double i=std::ceil((lo[axis]+.5)/step); i*step-.5<=hi[axis]; ++i) {
                glm::dvec2 a=lo,b=hi;
                a[axis]=b[axis]=i*step-.5;
                line(a,b,std::fmod(i,5.)==0);
            }
        }
    }
    if (hit) {
        const auto mouse = ImGui::GetMousePos();
        const auto uv = (glm::vec2(mouse.x,mouse.y)-topLeft)/size;
        const auto p = inverse * glm::dvec3(2*uv.x-1,1-2*uv.y,1);
        const auto world = origin*p.z + dx*p.x + dy*p.y;
        if (uv.x>=0 && uv.x<1 && uv.y>=0 && uv.y<1 && p.z>=limit &&
            std::abs(world.z)<=world.w && std::max(std::abs(p.x),std::abs(p.y))<1e8*p.z) {
            const auto point = glm::dvec2(p)/p.z;
            // Nearest staggered center in regular hex space, before any swizzle.
            double best = 1e10;
            glm::dvec2 c{};
            int row = int(std::round(point.y));
            for (int y=row-int(hex);y<=row+int(hex);++y) {
                const double shift = hex && (y&1) ? .5 : 0;
                const int x = int(std::round(point.x-shift));
                const glm::dvec2 centerPoint(x+shift,y);
                const auto delta = point-centerPoint;
                const double dist = delta.x*delta.x + .75*delta.y*delta.y;
                if (dist>=best) continue;
                best=dist;
                c=centerPoint;
                *hit=flat ? glm::ivec2(y,x) : glm::ivec2(x,y);
            }
            const glm::dvec2 honeycomb[]={{0,2./3},{.5,1./3},{.5,-1./3},{0,-2./3},{-.5,-1./3},{-.5,1./3}};
            const glm::dvec2 square[]={{-.5,-.5},{.5,-.5},{.5,.5},{-.5,.5}};
            auto* outline=hex ? honeycomb : square;
            const int n=hex ? 6 : 4;
            for (int i=0;i<n;++i) line(c+outline[i],c+outline[(i+1)%n],true);
        }
    }
    draw->PopClipRect();
    return lines;
}

} // namespace TomCat::EditorTileGrid
