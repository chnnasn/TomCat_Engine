#pragma once
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Utils/PngWriter.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string_view>

namespace TomCat {
    // Authoring data only. Player scenes reference the exported mesh and palette.
    class VoxelTerrainData {
    public:
        static constexpr int X=41, Y=29, Z=41, Count=X*Y*Z;
        static constexpr int Floor=10;
        static constexpr size_t Bytes=4+2*Count;
        enum class Tool { Add, Dig, Smooth, Flatten, Paint };
        struct Sample {
            int8_t density;
            uint8_t layer;
            bool operator==(const Sample&) const = default;
        };
        struct Surface {
            std::vector<Vertex> vertices;
            std::vector<uint32_t> indices;
            std::string Obj() const {
                std::ostringstream out;
                out.imbue(std::locale::classic());
                out<<std::setprecision(8);
                for (auto& v:vertices) {
                    out<<"v "<<v.Position.x<<" "<<v.Position.y<<" "<<v.Position.z<<"\n"
                       <<"vn "<<v.Normal.x<<" "<<v.Normal.y<<" "<<v.Normal.z<<"\n"
                       <<"vt "<<v.TexCoord.x<<" "<<v.TexCoord.y<<"\n";
                }
                for (size_t i=0;i<indices.size();++i) {
                    auto n=indices[i]+1;
                    out<<(i%3?" ":"f ")<<n<<"/"<<n<<"/"<<n;
                    if (i%3==2) out<<"\n";
                }
                return out.str();
            }
        };

        static std::vector<uint8_t> Palette() {
            // Two by two, sampled at texel centres. The image importer flips rows.
            return EncodePngRGBA(2,2,std::array<uint8_t,16>{
                103,153,81,255, 163,113,70,255, 122,128,138,255, 230,238,248,255});
        }
        static int At(int x,int y,int z) { return x+X*(y+Y*z); }
        static glm::vec3 Offset() { return {X/2,Floor,Z/2}; }
        std::vector<Sample> points=std::vector<Sample>(Count);
        VoxelTerrainData() {
            for(int z=0;z<Z;++z) for(int y=0;y<Y;++y) for(int x=0;x<X;++x) {
                int d=std::min({2*(Floor-y)+1,2*x-1,2*z-1,2*y-1,2*(X-1-x)-1,2*(Z-1-z)-1});
                points[At(x,y,z)]={int8_t(std::clamp(d*16,-127,127)),0};
            }
        }
        std::string Encode() const {
            std::string out="TCV1";
            out.reserve(Bytes);
            for(auto s:points) { out+=char(s.density+128); out+=char(s.layer); }
            return out;
        }
        bool Decode(std::string_view src) {
            if(src.size()!=Bytes || !src.starts_with("TCV1")) return false;
            std::vector<Sample> copy(Count);
            for(int i=0;i<Count;++i) {
                int d=int(uint8_t(src[4+2*i]))-128;
                auto layer=uint8_t(src[5+2*i]);
                int x=i%X,y=(i/X)%Y,z=i/(X*Y);
                bool boundary=!x || !y || !z || x==X-1 || y==Y-1 || z==Z-1;
                if(!d || d==-128 || layer>=4 || (boundary && d>0) || (!boundary && y==1 && d<0))
                    return false;
                copy[i]={int8_t(d),layer};
            }
            points.swap(copy);
            return true;
        }

        bool Stamp(Tool tool,glm::vec3 center,float radius,float strength,int layer,float level) {
            center+=Offset();
            if(!(radius>=1.25f && radius<=10 && strength>0 && strength<=1) ||
                layer<0 || layer>=4 || !std::isfinite(level) || !(glm::length(center)<100)) return false;
            auto lo=glm::max(glm::ivec3(1,2,1),glm::ivec3(glm::floor(center-radius)));
            auto hi=glm::min(glm::ivec3(X-2,Y-2,Z-2),glm::ivec3(glm::ceil(center+radius)));
            std::vector<Sample> old;
            if(tool==Tool::Smooth) old=points;
            bool changed=false;
            for(int z=lo.z;z<=hi.z;++z) for(int y=lo.y;y<=hi.y;++y) for(int x=lo.x;x<=hi.x;++x) {
                float distance=glm::length(glm::vec3(x,y,z)-center);
                if(distance>=radius) continue;
                int i=At(x,y,z);
                auto& s=points[i];
                auto before=s;
                float w=1-distance/radius;
                float d=s.density;
                if(tool==Tool::Paint) s.layer=uint8_t(layer);
                else {
                    if(tool==Tool::Smooth) {
                        float sum=0;
                        for(int step:{1,X,X*Y}) sum+=old[i-step].density+old[i+step].density;
                        d=std::lerp(d,sum/6,strength*w);
                    } else if(tool==Tool::Flatten) {
                        d=std::lerp(d,std::clamp(32*(level+Floor-y),-127.f,127.f),strength*w);
                    } else {
                        float target=std::min(127.f,(radius-distance)*32);
                        d=std::lerp(d,tool==Tool::Add?std::max(d,target):std::min(d,-target),strength);
                    }
                    s.density=int8_t(std::round(std::clamp(d,-127.f,127.f)));
                    if(!s.density) s.density=d>=0?1:-1;
                    if(before.density<0 && s.density>0) s.layer=uint8_t(layer);
                }
                changed|=s!=before;
            }
            return changed;
        }

        Surface Build() const {
            // Surface nets. A sign-changing cell contributes one shared vertex.
            Surface result;
            auto& vertices=result.vertices;
            auto& indices=result.indices;
            std::vector<uint32_t> cells(Count);
            constexpr int steps[]={1,X,X*Y};
            constexpr int offsets[]={0,1,X,X+1,X*Y,X*Y+1,X*Y+X,X*Y+X+1};
            for(int z=0;z<Z-1;++z) for(int y=0;y<Y-1;++y) for(int x=0;x<X-1;++x) {
                int base=At(x,y,z);
                const Sample* s=points.data()+base;
                int mask=0;
                for(int k=0;k<8;++k) if(s[offsets[k]].density>0) mask|=1<<k;
                if(!mask || mask==255) continue;
                glm::vec3 position(0);
                int count=0, layer=0, nearest=128;
                for(int k=0;k<8;++k) {
                    const auto a=s[offsets[k]];
                    if(a.density>0 && a.density<nearest) { nearest=a.density; layer=a.layer; }
                    for(int axis=0;axis<3;++axis) {
                        if(k&(1<<axis)) continue;
                        int b=s[offsets[k]+steps[axis]].density;
                        if((a.density>0)==(b>0)) continue;
                        position+=glm::vec3(k&1,(k>>1)&1,k>>2);
                        position[axis]+=float(a.density)/(a.density-b);
                        ++count;
                    }
                }
                cells[base]=uint32_t(vertices.size());
                glm::vec2 uv{.25f+.5f*(layer%2),.75f-.5f*(layer/2)};
                vertices.emplace_back(glm::vec3(x,y,z)+position/float(count)-Offset(),glm::vec3(0),uv);
                // All four neighbouring cell vertices already exist in this traversal.
                for(int axis=0;axis<3;++axis) {
                    if((s[0].density>0)==(s[steps[axis]].density>0)) continue;
                    int u=steps[(axis+1)%3],v=steps[(axis+2)%3];
                    if(s[0].density<0) std::swap(u,v);
                    auto a=cells[base],b=cells[base-u],c=cells[base-u-v],d=cells[base-v];
                    indices.insert(indices.end(),{a,b,c,a,c,d});
                }
            }
            for(size_t i=0;i<indices.size();i+=3) {
                auto& a=vertices[indices[i]];
                auto& b=vertices[indices[i+1]];
                auto& c=vertices[indices[i+2]];
                auto n=glm::cross(b.Position-a.Position,c.Position-a.Position);
                a.Normal+=n; b.Normal+=n; c.Normal+=n;
            }
            for(auto& v:vertices)
                v.Normal=glm::length(v.Normal)>1e-7f?glm::normalize(v.Normal):glm::vec3(0,1,0);
            return result;
        }
    };
}
