#pragma once
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include <algorithm>
#include <cmath>

namespace TomCat {
    // Endpoints are local metres relative to the terrain origin. Visit each
    // shared sample once so strength does not depend on pointer event rate.
    inline bool GradeTerrainRoad(TerrainSurfaceV2& data, glm::vec3 a, glm::vec3 b,
        float radius, float strength, float falloff, uint32_t layer, float maxCutFill=0.f)
    {
        const glm::vec2 start(a.x,a.z), end(b.x,b.z), axis=end-start;
        const float lengthSquared=glm::dot(axis,axis);
        if (!(lengthSquared>1e-6f) || !std::isfinite(lengthSquared) || !std::isfinite(a.y) || !std::isfinite(b.y)
            || !(radius>=data.Spacing) || !std::isfinite(radius) || !(strength>0 && strength<=1)
            || !std::isfinite(falloff) || !std::isfinite(maxCutFill) || maxCutFill<0 || layer>=data.GetActiveLayerCount()) return false;
        // Scan perpendicular to the dominant axis, bounded by the road width
        // even for a diagonal through a large sparse terrain.
        const bool alongX=std::abs(axis.x)>=std::abs(axis.y);
        const int u=alongX?0:1, v=1-u;
        const glm::ivec2 lo(data.MinSampleX(),data.MinSampleZ()), hi(data.MaxSampleX(),data.MaxSampleZ());
        const auto index=[&](float p,int dim) {
            return static_cast<int>(std::clamp(std::floor(p/data.Spacing),float(lo[dim]),float(hi[dim])));
        };
        const int first=index(std::min(start[u],end[u])-radius,u);
        const int last=index(std::max(start[u],end[u])+radius,u);
        data.BeginStroke();
        for(int i=first;i<=last;++i) {
            const float t=std::clamp((i*data.Spacing-start[u])/axis[u],0.f,1.f);
            const float mid=start[v]+t*axis[v];
            const int limit=index(mid+2*radius,v);
            for(int j=index(mid-2*radius,v);j<=limit;++j) {
                const int x=alongX?i:j, z=alongX?j:i;
                const glm::vec2 p=glm::vec2(x,z)*data.Spacing-start;
                const float s=std::clamp(glm::dot(p,axis)/lengthSquared,0.f,1.f);
                const float distance=glm::length(p-s*axis)/radius;
                if(distance>=1 || !data.HasSample(x,z)) continue;
                const float weight=strength*(1-glm::smoothstep(std::clamp(falloff,0.f,.99f),1.f,distance));
                const float target=std::clamp(std::lerp(a.y,b.y,s),0.f,data.MaxHeightMeters());
                const float current=data.GetHeightMeters(x,z);
                const float bounded=maxCutFill>0 ? std::clamp(target,current-maxCutFill,current+maxCutFill) : target;
                const float h=std::lerp(current,bounded,weight);
                data.SetHeightCm(x,z,static_cast<uint16_t>(std::lround(h*100.f)));
                data.PaintLayerWeight(x,z,layer,weight);
            }
        }
        return data.EndStroke(false);
    }
}
