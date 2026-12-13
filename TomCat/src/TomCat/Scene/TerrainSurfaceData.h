#pragma once
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Utils/PngWriter.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>

namespace TomCat {
    // The authoring lattice contains exactly one non-negative height per XZ point.
    // No bottom, sides or volume. One baked grid drives graphics and static physics.
    struct TerrainSurfaceData {
        static constexpr int Cells=128, Side=Cells+1, Count=Side*Side;
        static constexpr float Spacing=4.f, Width=Cells*Spacing;
        static constexpr size_t Bytes=6+3*Count;
        enum Brush { RaiseLower, SetHeight, Smooth, Paint, Holes, Settings };
        struct Point {
            uint16_t cm=0;
            uint8_t color=0;
            bool operator==(const Point&) const = default;
        };
        uint16_t limit=60000;
        std::vector<Point> samples=std::vector<Point>(Count);
        std::vector<uint8_t> holes=std::vector<uint8_t>((Cells*Cells+7)/8,0);
        bool IsHole(int cx,int cz) const {
            if(cx<0||cz<0||cx>=Cells||cz>=Cells) return false;
            size_t bit=size_t(cz)*Cells+size_t(cx);
            return bit/8<holes.size() && ((holes[bit/8]>>(bit&7))&1u)!=0;
        }
        void SetHole(int cx,int cz,bool hole) {
            if(cx<0||cz<0||cx>=Cells||cz>=Cells) return;
            size_t bit=size_t(cz)*Cells+size_t(cx);
            if(holes.size()<(Cells*Cells+7)/8) holes.resize((Cells*Cells+7)/8,0);
            if(hole) holes[bit/8]|=uint8_t(1u<<(bit&7));
            else holes[bit/8]&=uint8_t(~(1u<<(bit&7)));
        }
        bool HasAnyHole() const {
            for(uint8_t b:holes) if(b!=0) return true;
            return false;
        }
        float Height(int x,int z) const {
            return samples[std::clamp(z,0,Cells)*Side+std::clamp(x,0,Cells)].cm*.01f;
        }
        glm::vec3 Position(int x,int z) const { return {x*Spacing,Height(x,z),z*Spacing}; }
        float MaxHeight() const { return limit*.01f; }
        uint16_t Cm(float meters) const {
            return uint16_t(std::lround(std::clamp(meters,0.f,MaxHeight())*100.f));
        }
        bool SetLimit(float meters) {
            if(!std::isfinite(meters) || meters<1 || meters>655.35f) return false;
            auto next=uint16_t(std::lround(meters*100.f));
            for(auto s:samples) if(s.cm>next) return false;
            limit=next;
            return true;
        }
        void Flatten(float height) {
            if(!std::isfinite(height)) return;
            for(auto& p:samples) p.cm=Cm(height);
        }
        bool Stamp(Brush brush,glm::vec2 center,float radius,float strength,float height,int layer,bool lower) {
            if(!(radius>=Spacing && radius<=Width && strength>0 && strength<=1) ||
                !(center.x>=0 && center.y>=0 && center.x<=Width && center.y<=Width) ||
                !std::isfinite(height) || layer<0 || layer>4 || brush==Settings) return false;
            if(brush==Holes) {
                auto loC=glm::max(glm::ivec2(0),glm::ivec2(glm::floor((center-radius)/Spacing)));
                auto hiC=glm::min(glm::ivec2(Cells-1),glm::ivec2(glm::ceil((center+radius)/Spacing)));
                bool changed=false;
                for(int cz=loC.y;cz<=hiC.y;++cz) for(int cx=loC.x;cx<=hiC.x;++cx) {
                    glm::vec2 cellCenter{(cx+0.5f)*Spacing,(cz+0.5f)*Spacing};
                    if(glm::length(cellCenter-center)>=radius) continue;
                    bool wantHole=!lower; // drag digs hole; Shift+drag fills hole
                    if(IsHole(cx,cz)!=wantHole) { SetHole(cx,cz,wantHole); changed=true; }
                }
                return changed;
            }
            std::vector<Point> before;
            if(brush==Smooth) before=samples;
            auto lo=glm::max(glm::ivec2(0),glm::ivec2(glm::floor((center-radius)/Spacing)));
            auto hi=glm::min(glm::ivec2(Cells),glm::ivec2(glm::ceil((center+radius)/Spacing)));
            bool changed=false;
            for(int z=lo.y;z<=hi.y;++z) for(int x=lo.x;x<=hi.x;++x) {
                float d=glm::length(glm::vec2(x,z)*Spacing-center)/radius;
                if(d>=1) continue;
                float w=(1-glm::smoothstep(.32f,1.f,d))*strength;
                auto& p=samples[z*Side+x];
                auto prev=p;
                if(brush==Paint) p.color=uint8_t(layer);
                else {
                    float h=p.cm*.01f;
                    if(brush==SetHeight) h=std::lerp(h,std::clamp(height,0.f,MaxHeight()),w);
                    if(brush==RaiseLower) h+=(lower?-1:1)*w*radius*.18f;
                    if(brush==Smooth) {
                        int sum=0;
                        for(int j=-1;j<=1;++j) for(int i=-1;i<=1;++i)
                            sum+=before[std::clamp(z+j,0,Cells)*Side+std::clamp(x+i,0,Cells)].cm;
                        h=std::lerp(h,sum/900.f,w);
                    }
                    p.cm=Cm(h);
                }
                changed|=p!=prev;
            }
            return changed;
        }
        std::string Encode() const {
            std::string out="TCS1";
            out.reserve(Bytes);
            auto word=[&](uint16_t n){ out+=char(n&255); out+=char(n>>8); };
            word(limit);
            for(auto s:samples) { word(s.cm); out+=char(s.color); }
            return out;
        }
        bool ColorsMatch(std::string_view src) const {
            if(src.size()!=Bytes || !src.starts_with("TCS1")) return false;
            for(size_t i=0;i<samples.size();++i)
                if(samples[i].color!=uint8_t(src[8+3*i])) return false;
            return true;
        }
        bool Decode(std::string_view src) {
            if(src.size()!=Bytes || !src.starts_with("TCS1")) return false;
            auto word=[&](int i){ return uint16_t(uint8_t(src[i])|(uint16_t(uint8_t(src[i+1]))<<8)); };
            auto cap=word(4);
            if(cap<100) return false;
            std::vector<Point> next(Count);
            for(int i=0;i<Count;++i) {
                next[i]={word(6+3*i),uint8_t(src[8+3*i])};
                if(next[i].cm>cap || next[i].color>4) return false;
            }
            samples.swap(next);
            limit=cap;
            return true;
        }

        void Geometry(std::vector<Vertex>& vertices,std::vector<uint32_t>& indices) const {
            vertices.clear(); indices.clear();
            vertices.reserve(Count); indices.reserve(6*Cells*Cells);
            for(int z=0;z<Side;++z) for(int x=0;x<Side;++x) {
                float dx=(Height(x-1,z)-Height(x+1,z))/(Spacing*(x==0 || x==Cells?1:2));
                float dz=(Height(x,z-1)-Height(x,z+1))/(Spacing*(z==0 || z==Cells?1:2));
                vertices.emplace_back(Position(x,z),glm::normalize(glm::vec3(dx,1,dz)),
                    glm::vec2(float(x)/Cells,1.f-float(z)/Cells),glm::vec4(1,0,0,1),
                    glm::vec2(float(x)/Cells,float(z)/Cells));
                if(x==Cells || z==Cells) continue;
                if(IsHole(x,z)) continue;
                uint32_t a=z*Side+x,b=a+Side;
                indices.insert(indices.end(),{a,b,a+1,a+1,b,b+1});
            }
        }
        std::string Obj() const {
            std::vector<Vertex> vertices;
            std::vector<uint32_t> indices;
            Geometry(vertices,indices);
            std::ostringstream out;
            out.imbue(std::locale::classic());
            out<<std::setprecision(8);
            for(auto& v:vertices) {
                out<<"v "<<v.Position.x<<" "<<v.Position.y<<" "<<v.Position.z<<"\n"
                   <<"vn "<<v.Normal.x<<" "<<v.Normal.y<<" "<<v.Normal.z<<"\n"
                   <<"vt "<<v.TexCoord.x<<" "<<v.TexCoord.y<<"\n";
            }
            for(size_t i=0;i<indices.size();++i) {
                auto j=indices[i]+1;
                out<<(i%3?" ":"f ")<<j<<"/"<<j<<"/"<<j;
                if(i%3==2) out<<"\n";
            }
            return out.str();
        }
        std::vector<uint8_t> Texture(bool linearPreview=false) const {
            constexpr int N=Cells*4;
            constexpr uint8_t colors[][3]={{0,0,0},{98,141,72},{165,119,83},{118,123,130},{225,233,241}};
            std::vector<uint8_t> pixels(N*N*4,255);
            uint8_t lut[256];
            for(int i=0;i<256;++i) {
                float s=i/255.f;
                float linear=s<=.04045f?s/12.92f:std::pow((s+.055f)/1.055f,2.4f);
                lut[i]=linearPreview?uint8_t(std::lround(255*linear)):uint8_t(i);
            }
            for(int z=0;z<N;++z) for(int x=0;x<N;++x) {
                int layer=samples[((z+2)/4)*Side+(x+2)/4].color;
                uint8_t gray=((x/4+z/4)%2)?158:190;
                for(int c=0;c<3;++c) pixels[(z*N+x)*4+c]=lut[layer?colors[layer][c]:gray];
            }
            return EncodePngRGBA(N,N,pixels);
        }
    };
}
