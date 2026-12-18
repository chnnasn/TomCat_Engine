#pragma once

#include "TerrainSurfaceV2.h"
#include "TomCat/Utils/PngWriter.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace TomCat {

// RGBA8 tiles. Albedo is sRGB, the detail and weight textures are linear.
// Detail A encodes a logarithmic period in metres. Zero denotes legacy 8 m.
struct TerrainLayerMaps {
    std::array<std::vector<uint8_t>,4> Png;
    static constexpr const char* Names[]={"Colors","Detail","Weights0","Weights1"};
    static AssetImportSettings Settings(size_t i) {
        return {{"colorSpace",i==0?"sRGB":"Linear"},{"compression","RGBA8"},
                {"wrapU","Clamp"},{"wrapV","Clamp"},{"generateMipmaps",i<2?"true":"false"}};
    }

    // The optional source callback replaces procedural channels with authored textures.
    template<class Sampler>
    bool Bake(const TerrainSurfaceV2& surface, Sampler sample)
    {
        const int rows=surface.EightLayerMode ? 2 : 1;
        const int w=surface.TotalSamplesX(), h=surface.TotalSamplesZ();
        const int minGx=surface.MinSampleX(), minGz=surface.MinSampleZ();
        if (w<=1 || h<=1 || int64_t(w)*h>64*1024*1024) return false;
        Png[3].clear();
        for (int row=0; row<rows; ++row) {
            std::vector<uint8_t> pixels;
            pixels.reserve(size_t(w)*h*4);
            for (int z=0; z<h; ++z)
            for (int x=0; x<w; ++x) {
                auto weights=surface.GetLayerWeights(minGx+x,minGz+z);
                pixels.insert(pixels.end(),weights.begin()+row*4,weights.begin()+row*4+4);
            }
            Png[2+row]=EncodePngRGBA(w,h,pixels);
            if (Png[2+row].empty()) return false;
        }
        std::vector<uint8_t> colors, normals;
        auto byte=[](float f){ return uint8_t(std::lround(255*std::clamp(f,0.f,1.f))); };
        for (int y=0; y<64*rows; ++y)
        for (int x=0; x<256; ++x) {
            const int i=(rows-1-y/64)*4+x/64;
            const int lx=x%64, ly=y%64;
            const auto& layer=surface.Layers[i];
            const float u=lx*.09817477f, v=ly*.09817477f;
            const float a=std::sin((4+i)*u+2*std::sin(3*v)), b=std::cos(7*v+std::sin(9*u));
            // Tile-local periodic grain so Texture2DArray REPEAT filters wrap seamlessly across 0/64.
            const uint32_t h=(uint32_t(lx)*73856093u)^(uint32_t(ly)*19349663u)^(uint32_t(i+1)*83492791u);
            const float grain=float(h%101u)/100.f-.5f;
            glm::vec3 rgb=layer.DefaultAlbedo*(1.f+.08f*a*b+.17f*grain);
            glm::vec3 detail(.5f+.066f*a,.5f+.066f*b,layer.DefaultRoughness+.12f*grain);
            if (!sample(layer,lx,ly,rgb,detail)) return false;
            float period=std::clamp(layer.TilingScale,.5f,128.f);
            colors.insert(colors.end(),{byte(rgb.r),byte(rgb.g),byte(rgb.b),255});
            normals.insert(normals.end(),{byte(detail.x),byte(detail.y),byte(detail.z),
                uint8_t(1+std::lround((std::log2(period)+1)*31.75f))});
        }
        Png[0]=EncodePngRGBA(256,64*rows,colors);
        Png[1]=EncodePngRGBA(256,64*rows,normals);
        return !Png[0].empty() && !Png[1].empty();
    }
};

}
