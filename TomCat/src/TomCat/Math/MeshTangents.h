#pragma once
#include <glm/glm.hpp>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace TomCat {
    // Position/UV seams are represented by distinct indexed vertices. Accumulate in
    // double precision so very small UV islands still produce a usable tangent frame.
    template<class VertexType>
    void GenerateMeshTangents(std::vector<VertexType>& vertices, std::span<const uint32_t> indices) {
        struct Frame { glm::dvec3 Tangent{0}, Bitangent{0}; };
        std::vector<Frame> frames(vertices.size());
        auto xyz = [](const auto& v) { return glm::dvec3(v[0],v[1],v[2]); };
        for (size_t i=0; i+2<indices.size(); i+=3) {
            const auto a=indices[i], b=indices[i+1], c=indices[i+2];
            const auto& uv=vertices[a].TexCoord;
            const auto e1=xyz(vertices[b].Position)-xyz(vertices[a].Position);
            const auto e2=xyz(vertices[c].Position)-xyz(vertices[a].Position);
            const auto& uv1=vertices[b].TexCoord; const auto& uv2=vertices[c].TexCoord;
            const glm::dvec2 d1=glm::dvec2(uv1[0],uv1[1])-glm::dvec2(uv[0],uv[1]);
            const glm::dvec2 d2=glm::dvec2(uv2[0],uv2[1])-glm::dvec2(uv[0],uv[1]);
            const double det=d1.x*d2.y-d1.y*d2.x;
            if (std::abs(det)<1e-24) continue;
            const auto t=(e1*d2.y-e2*d1.y)/det, bit=(e2*d1.x-e1*d2.x)/det;
            for (auto j : {a,b,c}) { frames[j].Tangent+=t; frames[j].Bitangent+=bit; }
        }
        for (size_t i=0;i<vertices.size();++i) {
            auto n=xyz(vertices[i].Normal);
            n=glm::dot(n,n)>0 ? glm::normalize(n) : glm::dvec3(0,0,1);
            auto t=frames[i].Tangent-n*glm::dot(n,frames[i].Tangent);
            if (glm::dot(t,t)<1e-24) {
                const auto axis=std::abs(n.x)<.8 ? glm::dvec3(1,0,0) : glm::dvec3(0,1,0);
                t=axis-n*glm::dot(n,axis);
            }
            t=glm::normalize(t);
            vertices[i].Tangent={float(t.x),float(t.y),float(t.z),glm::dot(glm::cross(n,t),frames[i].Bitangent)<0 ? -1.f : 1.f};
        }
    }
}
