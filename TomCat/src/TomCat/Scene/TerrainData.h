#pragma once
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PngWriter.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <vector>

namespace TomCat {
    // A shared lattice prevents divergent edge samples. Exported tiles are ordinary
    // engine inputs, so cooking, border-locked mesh LOD and triangle collision agree.
    class TerrainData {
    public:
        static constexpr int Cells=64, Side=Cells*2+1, Spacing=4;
        enum class Tool { Raise, Lower, Smooth, Flatten, Paint };
        struct Sample {
            uint16_t Height=0;
            std::array<uint8_t,4> Weight{255,0,0,0};
            bool operator==(const Sample&) const = default;
        };
        std::vector<Sample> Points=std::vector<Sample>(Side*Side);
        const Sample& At(int x,int z) const {
            return Points[std::clamp(z,0,Side-1)*Side+std::clamp(x,0,Side-1)];
        }
        float Height(int x,int z) const { return At(x,z).Height*.01f; }
        static std::array<uint8_t,4> Color(const Sample& p) {
            constexpr int palette[4][3]={{82,132,72},{167,130,85},{116,121,129},{226,232,235}};
            std::array<uint8_t,4> out{0,0,0,255};
            for (int c=0;c<3;++c) {
                int v=0;
                for (int i=0;i<4;++i) v+=p.Weight[i]*palette[i][c];
                out[c]=uint8_t((v+127)/255);
            }
            return out;
        }
        void Stamp(Tool tool,int cx,int cz,int radius,float strength,float level=0,int layer=0) {
            if (radius<1 || radius>Side || cx<0 || cz<0 || cx>=Side || cz>=Side ||
                layer<0 || layer>=4 || !std::isfinite(strength) || !std::isfinite(level)) return;
            auto before=tool==Tool::Smooth ? Points : std::vector<Sample>{};
            for (int z=std::max(0,cz-radius);z<=std::min(Side-1,cz+radius);++z)
            for (int x=std::max(0,cx-radius);x<=std::min(Side-1,cx+radius);++x) {
                float f=(1-std::hypot(float(x-cx),float(z-cz))/radius)*std::clamp(strength,0.f,1.f);
                if (f<=0) continue;
                Sample& p=Points[z*Side+x];
                if (tool==Tool::Paint) {
                    int rest=255;
                    for (int i=0;i<4;++i) if (i!=layer) {
                        p.Weight[i]=uint8_t(std::lround(p.Weight[i]*(1-f)));
                        rest-=p.Weight[i];
                    }
                    p.Weight[layer]=uint8_t(rest);
                    continue;
                }
                float target=p.Height+(tool==Tool::Raise?100.f:-100.f);
                if (tool==Tool::Flatten) target=std::clamp(level,0.f,655.35f)*100;
                if (tool==Tool::Smooth) {
                    target=0;
                    for(int dz=-1;dz<=1;++dz) for(int dx=-1;dx<=1;++dx)
                        target+=before[std::clamp(z+dz,0,Side-1)*Side+std::clamp(x+dx,0,Side-1)].Height/9.f;
                }
                p.Height=uint16_t(std::lround(std::clamp(std::lerp(float(p.Height),target,f),0.f,65535.f)));
            }
        }
        std::string Encode() const {
            std::string data="TCT1";
            for (auto& p:Points) {
                data+=char(p.Height&255); data+=char(p.Height>>8);
                for (auto w:p.Weight) data+=char(w);
            }
            return data;
        }
        bool Decode(std::string_view data) {
            if (!data.starts_with("TCT1") || data.size()!=4+Side*Side*6) return false;
            auto copy=Points;
            size_t i=4;
            for(auto& p:copy) {
                p.Height=uint8_t(data[i])|(uint16_t(uint8_t(data[i+1]))<<8); i+=2;
                int sum=0;
                for(auto& w:p.Weight) { w=uint8_t(data[i++]); sum+=w; }
                if(sum!=255) return false;
            }
            Points.swap(copy);
            return true;
        }
        void Tile(int tx,int tz,std::string& mesh,std::string& texture) const {
            std::ostringstream obj;
            obj.imbue(std::locale::classic());
            std::vector<uint8_t> rgba;
            for(int z=0;z<=Cells;++z) for(int x=0;x<=Cells;++x) {
                int gx=tx*Cells+x,gz=tz*Cells+z;
                obj<<"v "<<x*Spacing<<" "<<Height(gx,gz)<<" "<<z*Spacing<<"\n";
                float dx=Height(gx-1,gz)-Height(gx+1,gz),dz=Height(gx,gz-1)-Height(gx,gz+1);
                float len=std::sqrt(dx*dx+dz*dz+4*Spacing*Spacing);
                obj<<"vn "<<dx/len<<" "<<2*Spacing/len<<" "<<dz/len<<"\n";
                // PNG rows start at z=0. Texture import flips rows, plain OBJ keeps UVs.
                obj<<"vt "<<(x+.5)/(Cells+1)<<" "<<(Cells-z+.5)/(Cells+1)<<"\n";
                auto color=Color(At(gx,gz));
                rgba.insert(rgba.end(),color.begin(),color.end());
            }
            auto face=[&](int a,int b,int c){
                obj<<"f";
                for(int v:{a,b,c}) obj<<" "<<v<<"/"<<v<<"/"<<v;
                obj<<"\n";
            };
            for(int z=0;z<Cells;++z) for(int x=0;x<Cells;++x) {
                int a=z*(Cells+1)+x+1,b=a+Cells+1;
                face(a,b,a+1); face(a+1,b,b+1);
            }
            mesh=obj.str();
            auto png=EncodePngRGBA(Cells+1,Cells+1,rgba);
            texture.assign(reinterpret_cast<const char*>(png.data()),png.size());
        }
        bool Save(const std::filesystem::path& folder,std::string& error) const {
            std::error_code ec;
            std::filesystem::create_directories(folder,ec);
            if (ec) { error=ec.message(); return false; }
            auto write=[&](const auto& path,const std::string& value) {
                std::ifstream input(path,std::ios::binary);
                if(input && std::filesystem::file_size(path,ec)==value.size()
                    && std::string(std::istreambuf_iterator<char>(input),{})==value) return true;
                input.close();
                return FileSystem::WriteFileAtomically(path,value,error);
            };
            for(int z=0;z<2;++z) for(int x=0;x<2;++x) {
                auto stem="Tile"+std::to_string(x)+std::to_string(z);
                std::string obj,png;
                Tile(x,z,obj,png);
                if(!write(folder/(stem+".obj"),obj) || !write(folder/(stem+".png"),png)) return false;
            }
            return write(folder/"World.tcterrain",Encode());
        }
    };
}
