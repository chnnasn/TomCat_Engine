#include "tcpch.h"
#include "TomCat/Renderer/GpuExecutionError.h"
#include "TomCat/Renderer/ScreenLightingBudget.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Renderer/Shader.h"
#include "TomCat/Renderer/UniformBuffer.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/MaterialCache.h"
#include "TomCat/Renderer/Framebuffer.h"
#include "TomCat/Renderer/PostProcessPipeline.h"
#include "TomCat/Renderer/Frustum.h"
#include "TomCat/Renderer/GpuScene.h"
#include "TomCat/Renderer/LightGrid.h"
#include "TomCat/RHI/RenderDevice.h"
#include <algorithm>
#include <chrono>
#include <numeric>
#include <tuple>
#include <glm/gtc/matrix_transform.hpp>

namespace TomCat
{
    namespace
    {
        constexpr int MaxLights = 16, ShadowSize = 2048;
        struct DrawGroup {
            DrawGroup() { RenderCommand::GetRendererAPI().BeginDrawGroup(); }
            ~DrawGroup() { RenderCommand::GetRendererAPI().EndDrawGroup(); }
        };
        struct CameraData
        {
            glm::mat4 VP{1}, InverseVP{1};
            glm::vec4 Position{0};
        };
        using Clock = std::chrono::steady_clock;
        struct GPULight
        {
            glm::vec4 PositionType, DirectionRange, ColorIntensity, Cone;
        };
        struct LightingData
        {
            glm::mat4 ShadowVP{1};
            glm::vec4 Sky{.3f, .5f, .8f, 1}, Ground{.08f, .07f, .06f, .3f};
            glm::vec4 Environment{0, 1, 0, 0};                // rotation, exposure, panorama, unused
            glm::vec4 Shadow{0, .002f, 1.0f / ShadowSize, 0}; // enabled, bias, texel, light index
            glm::ivec4 Counts{0};
            GPULight Lights[MaxLights]{};
            glm::mat4 Cascades[4]{}, Spots[2]{};
            glm::vec4 Splits{}, ViewDepth{};
            glm::ivec4 SpotIndices{-1};
        };
        struct Submission
        {
            Ref<Mesh> Geometry;
            Ref<PBRMaterial3D> Material;
            Ref<std::vector<glm::mat4>> Skin;
            float SortDepth=0;
            Ref<Texture2D> Texture;
            InstanceData Instance;
            RenderBounds Bounds;
            bool Cast, Cull, MainCull, Mirrored, Particle, Additive;
            uint16_t Depth;
            unsigned Lod = 0;
        };
#include "ScreenLighting.inl"
        struct Data
        {
            Ref<Shader> Lit, LitColorOnly, Depth, Sky;
            Ref<UniformBuffer> CameraUBO, LightingUBO, MaterialUBO;
            Ref<Texture2D> BoneTexture;
            Ref<Texture2D> LightGrid;
            ScreenLighting Effects[2];
            uint32_t GridSlot = 0, GridRows = 0;
            std::vector<glm::vec4> GridData;
            std::vector<glm::ivec4> GridBounds;
            std::vector<int> GridCoverage;
            Ref<LightGridCompute> GridCompute;
            bool GridChecked = false;

            uint32_t BoneTexSlot = 0;
            uint32_t BoneTexRows = 0;
            std::vector<glm::mat4> BoneUploadBuffer;
            std::vector<glm::mat4> LastUploadedBoneData;
            bool BoneTextureValid = false;
            Ref<Shader> SkinnedLit, SkinnedLitColorOnly, SkinnedDepth;
            bool HasMaterial=false, HasTransparent=false;
            Ref<VertexBuffer> InstanceBuffer;
            size_t InstanceCapacity = 0;
            uint32_t AlbedoSlots = 0;
            std::vector<const Submission*> Visible;
            std::vector<InstanceData> Instances;
            Clock::time_point SubmitStarted;
            CameraData Camera;
            LightingData Lighting;
            Renderer3D::Environment Environment;
            Renderer3D::Surface Surface;
            std::vector<Renderer3D::Light> Lights;
            std::vector<Submission> Queue, MaterialQueue;
            GpuSceneCache* GpuCache = nullptr;
            GpuSceneCache* PersistentGpu = nullptr;
            bool PersistentGpuSubmitted = false;
            std::vector<GpuPersistentBatch> GpuBatches;
            std::vector<std::pair<bool,GpuCountReadback>> PendingCounts;
            // GPU-culling counts arrive asynchronously. The current stats window
            // keeps them apart from CPU-side counts so a non-blocking GetStats can
            // pair this window's CPU fields with the newest fully completed GPU
            // counts of the same view instead of stalling on the GPU.
            struct GpuCountTotals {
                uint32_t MainVisible = 0, ShadowVisible = 0;
                uint64_t MainTriangles = 0, ShadowTriangles = 0;
                uint32_t Lod[4]{};
            };
            struct InFlightCounts {
                uint64_t Window = 0;
                uint32_t View = 0;
                GpuCountTotals Totals;
                std::vector<std::pair<bool,GpuCountReadback>> Counts;
            };
            struct CompletedCounts {
                uint64_t Window = 0;
                GpuCountTotals Totals;
            };
            GpuCountTotals CurrentGpuCounts;
            std::vector<InFlightCounts> InFlightCountWindows;
            std::unordered_map<uint32_t, CompletedCounts> CompletedGpuCounts;
            uint64_t StatsWindow = 1;
            uint32_t StatsView = 0;
            bool StatsWindowHasGpuCounts = false;
            bool GpuReady = false;
            size_t GpuCount=0;
            uint32_t GpuEnterThreshold = 16384, GpuExitThreshold = 12288;
            bool ShadowScopeActive = false;
            uint64_t ShadowSceneToken = 0;
            bool ShadowEditorView = false;
            bool ShadowGlobalDirty = true;
            std::vector<RenderBounds> ShadowDirtyBounds;
            std::vector<RenderBounds> SkinnedShadowBounds;
            bool HasUnboundedSkinnedShadow = false;
            uint64_t LastCascadeAtlasOwner = 0;
            uint64_t LastSpotAtlasOwner = 0;
            Renderer3D::Statistics Stats;
            struct IBLCache {
                Ref<Framebuffer> Irradiance, Prefilter, Brdf;
                std::vector<Ref<Framebuffer>> RoughnessLevels;
                Ref<Shader> Bake;
                std::optional<Renderer3D::Environment> Source;
                uint64_t PanoramaRevision = 0;
            } IBL;
            Ref<Framebuffer> ShadowTarget, SpotTarget;
            Ref<VertexArray> SkyArray;
            Ref<Texture2D> WhiteTexture;
        } s;
        const std::string Blocks = R"GLSL(
layout(std140, binding=0) uniform Camera { mat4 u_VP; mat4 u_InverseVP; vec4 u_CameraPosition; };

struct Light { vec4 positionType; vec4 directionRange; vec4 colorIntensity; vec4 cone; };
layout(std140, binding=2) uniform Lighting {
 mat4 u_ShadowVP; vec4 u_Sky; vec4 u_Ground; vec4 u_Environment; vec4 u_Shadow;
 ivec4 u_Counts; Light u_Lights[16]; mat4 u_Cascades[4],u_Spots[2]; vec4 u_Splits,u_ViewDepth; ivec4 u_SpotIndices;
};
)GLSL";
        const std::string EnvironmentFunctions = R"GLSL(
layout(binding=1) uniform sampler2D u_Panorama;
const float PI=3.14159265359;
vec2 envUV(vec3 d) { return vec2(atan(d.z,d.x)/(2.0*PI)+0.5, asin(clamp(d.y,-1.0,1.0))/PI+0.5); }
vec3 environment(vec3 d) {
 float c=cos(u_Environment.x), s=sin(u_Environment.x);
 d=vec3(c*d.x+s*d.z,d.y,-s*d.x+c*d.z);
 if(u_Environment.z>0.5) {
  vec2 uv=vec2(atan(d.z,d.x)/(2.0*PI)+0.5,asin(clamp(d.y,-1.0,1.0))/PI+0.5);
  return textureLod(u_Panorama,uv,0.0).rgb*u_Sky.a;
 }
 return mix(u_Ground.rgb,u_Sky.rgb,smoothstep(-0.2,0.6,d.y))*u_Sky.a;
}
vec3 displayColor(vec3 linearColor) {
 if(u_Counts.y!=0) return linearColor;
 vec3 x=max(linearColor*u_Environment.y,vec3(0));
 // ACES fitted tone curve, followed by explicit display gamma (scene target is RGBA8).
 x=clamp((x*(2.51*x+0.03))/(x*(2.43*x+0.59)+0.14),0.0,1.0);
 return pow(x,vec3(1.0/2.2));
}
vec3 basisDirection(vec3 n,vec3 v) {
 vec3 up=abs(n.y)<0.99?vec3(0,1,0):vec3(1,0,0);
 vec3 t=normalize(cross(up,n)); return t*v.x+cross(n,t)*v.y+n*v.z;
}
)GLSL";
        const std::string BakeIBL = R"GLSL(
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
void main() {
 const uint count=128u;
 float mode=u_Environment.w;
 float phi=(uv.x-0.5)*2.0*PI, lat=(uv.y-0.5)*PI;
 vec3 n=vec3(cos(lat)*cos(phi),sin(lat),cos(lat)*sin(phi));
 float rough=mode < -1.5 ? uv.y : clamp(mode,0.0,1.0);
 float nv=clamp(uv.x,0.0001,1.0), a=rough*rough;
 vec3 v=vec3(sqrt(max(0.0,1.0-nv*nv)),0,nv);
 vec3 sum=vec3(0); float weight=0.0;
 for (uint i=0u;i<count;++i) {
  vec2 xi=vec2(float(i)/float(count),float(bitfieldReverse(i))*2.3283064365386963e-10);
  float az=2.0*PI*xi.x;
  float ct=mode == -1.0 ? sqrt(1.0-xi.y) : sqrt((1.0-xi.y)/(1.0+(a*a-1.0)*xi.y));
  float st=sqrt(max(0.0,1.0-ct*ct));
  vec3 h=vec3(cos(az)*st,sin(az)*st,ct);
  if (mode < -1.5) {
   float vh=max(dot(v,h),0.0);
   float nl=max(2.0*vh*h.z-nv,0.0);
   float k=a*0.5;
   float vis=nl*vh/max((nv*(1.0-k)+k)*(nl*(1.0-k)+k)*h.z,0.000001);
   float fc=pow(1.0-vh,5.0);
   sum.xy+=vec2(1.0-fc,fc)*vis;
   weight+=1.0;
  } else if(mode < 0.0) {
   sum+=environment(basisDirection(n,h)); weight+=1.0;
  } else {
   vec3 l=reflect(-n,basisDirection(n,h));
   float nl=max(dot(n,l),0.0);
   sum+=environment(l)*nl; weight+=nl;
  }
 }
 color=vec4(sum/max(weight,0.0001),1);
}
)GLSL";
        struct alignas(16) MaterialTable {
            GpuMaterialData Entries[MaxGpuBatchMaterials]{};
        };
        static_assert(sizeof(GpuMaterialData) == 64 && sizeof(MaterialTable) == 64 * MaxGpuBatchMaterials);
        bool MaterialDataEqual(const GpuMaterialData& a, const GpuMaterialData& b) {
            return a.UV == b.UV && a.Params == b.Params && a.Stylized == b.Stylized && a.Maps == b.Maps;
        }
        bool Mat4NearEqual(const glm::mat4& a, const glm::mat4& b) {
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    if (std::abs(a[c][r] - b[c][r]) > 1e-6f)
                        return false;
            return true;
        }
        const std::string MaterialBlock=R"GLSL(
struct MaterialEntry { vec4 UVScaleOffset, MaterialParams, Stylized; ivec4 Maps; };
layout(std140,binding=3) uniform Material3D { MaterialEntry u_Materials[64]; };
)GLSL";
        std::string SkinFunctions(uint32_t boneTexSlot) {
            return "#ifdef TC_SKINNED\n"
                   "layout(location=12) in ivec4 a_Bones;\n"
                   "layout(location=13) in vec4 a_Weights;\n"
                   "layout(binding=" + std::to_string(boneTexSlot) + ") uniform sampler2D u_BoneTex;\n"
                   "mat4 fetchBone(int idx){\n"
                   " int row=idx>>6; int col=(idx&63)<<2;\n"
                   " return mat4(\n"
                   "  texelFetch(u_BoneTex,ivec2(col+0,row),0),\n"
                   "  texelFetch(u_BoneTex,ivec2(col+1,row),0),\n"
                   "  texelFetch(u_BoneTex,ivec2(col+2,row),0),\n"
                   "  texelFetch(u_BoneTex,ivec2(col+3,row),0));\n"
                   "}\n"
                   "mat4 deformation(int base){return fetchBone(base+a_Bones.x)*a_Weights.x+fetchBone(base+a_Bones.y)*a_Weights.y+\n"
                   " fetchBone(base+a_Bones.z)*a_Weights.z+fetchBone(base+a_Bones.w)*a_Weights.w;}\n"
                   "#else\n"
                   "mat4 deformation(int base){return mat4(1);}\n"
                   "#endif\n";
        }
        Ref<Texture2D> CreateFloatTable(uint32_t rows, uint32_t width, const char* name) {
            rows = std::max(1u, rows);
            const uint64_t payloadBytes = static_cast<uint64_t>(width) * rows * 16ULL;
            constexpr uint32_t headerSize = 32;
            constexpr uint32_t mipEntrySize = 24;
            std::vector<uint8_t> artifact;
            artifact.reserve(headerSize + mipEntrySize + static_cast<size_t>(payloadBytes));
            auto push16 = [&](uint16_t v) { artifact.push_back(uint8_t(v)); artifact.push_back(uint8_t(v >> 8)); };
            auto push32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) artifact.push_back(uint8_t(v >> (8 * i))); };
            auto push64 = [&](uint64_t v) { for (int i = 0; i < 8; ++i) artifact.push_back(uint8_t(v >> (8 * i))); };
            artifact.insert(artifact.end(), { 'T', 'C', 'T', 'X' });
            push16(2); push16(headerSize);
            push32(width); push32(rows); push32(1);
            push32(7); // TextureArtifactFormat::RGBA32F
            push32(2u | 4u | 8u); // Nearest | ClampU | ClampV (linear float)
            push32(headerSize);
            push32(width); push32(rows); push64(headerSize + mipEntrySize); push64(payloadBytes);
            std::vector<glm::mat4> identity(static_cast<size_t>(rows) * (width / 4), glm::mat4(1.0f));
            const auto* raw = reinterpret_cast<const uint8_t*>(identity.data());
            artifact.insert(artifact.end(), raw, raw + payloadBytes);
            return Texture2D::Create(artifact.data(), artifact.size(), name);
        }
        Ref<Texture2D> CreateBonePaletteTexture(uint32_t rows) {
            return CreateFloatTable(rows, 256, "TomCat.Renderer3D.BonePalette");
        }
        // A read-only float texture keeps the same layout on GL and Vulkan. Integers
        // below 2^24 are exact. Row zero begins with the viewport and record count.
        constexpr int GridWidth = LightGridLayout::Width, GridCapacity = LightGridLayout::MaxLights;
        constexpr int TileSize = LightGridLayout::TileSide, TileEntries = LightGridLayout::Entries;
        constexpr int TileStride = 1 + TileEntries / 4;
        size_t LightLimit() {
            return s.Environment.Quality > 0 && s.GridSlot ? GridCapacity : MaxLights;
        }

        bool BuildLightGrid(glm::uvec2 extent, int count) {
            if (!s.GridSlot || !extent.x || !extent.y || extent.x > 8192 || extent.y > 8192) return false;
            auto start = Clock::now();
            const glm::ivec2 tiles((extent + 15u) / 16u);
            const int base = 1 + 4 * count;
            const int rows = (base + tiles.x * tiles.y * TileStride + GridWidth - 1) / GridWidth;
            if (!LightGridLayout::Fits(tiles.x,tiles.y,count,base,count+1,base,GridWidth,rows)) return false;
            if (!s.LightGrid || s.GridRows != uint32_t(rows)) {
                auto table = CreateFloatTable(rows, GridWidth, "TomCat.ForwardPlus");
                if (!table) return false;
                s.LightGrid = std::move(table);
                s.GridRows = rows;
            }
            auto& data = s.GridData;
            data.resize(base);
            s.GridBounds.assign(1+count,glm::ivec4(0,0,-1,-1));
            s.GridBounds[0] = {tiles.x,tiles.y,count,base};
            // Four corner updates per light give exact overflow diagnostics
            // without waiting on a GPU readback or walking the light lists.
            auto& coverage = s.GridCoverage;
            int pitch = tiles.x+1;
            coverage.assign(pitch * (tiles.y+1),0);
            const Frustum frustum(s.Camera.VP);
            data[0] = {float(extent.x), float(extent.y), float(base), float(s.Environment.DebugView)};
            s.Stats.LightTiles = tiles.x * tiles.y;
            s.Stats.OverflowTiles = 0;
            for (int i = 0; i < count; ++i) {
                auto& l = s.Lights[i];
                glm::ivec2 lo(0), hi = tiles - 1;
                if (l.Type != 0) {
                    // Reject fully invisible lights first. A box entirely behind
                    // the eye would otherwise take the near-plane fallback.
                    const float range = std::max(.01f,l.Range);
                    if (!frustum.Intersects({l.Position,glm::vec3(range),true})) continue;
                    // The projected AABB encloses the sphere. A box crossing the eye
                    // plane uses every tile, including for transparent fragments.
                    glm::vec3 mn(1e30f), mx(-1e30f);
                    bool crosses = false;
                    for (int k = 0; k < 8; ++k) {
                        auto corner = l.Position + glm::vec3(k&1?1:-1,k&2?1:-1,k&4?1:-1) * std::max(.01f,l.Range);
                        auto clip = s.Camera.VP * glm::vec4(corner,1);
                        if (clip.w <= 1e-5f) { crosses = true; break; }
                        auto ndc = glm::vec3(clip) / clip.w;
                        mn = glm::min(mn, ndc);
                        mx = glm::max(mx, ndc);
                    }
                    if (!crosses) {
                        if (glm::any(glm::greaterThan(mn,glm::vec3(1))) || glm::any(glm::lessThan(mx,glm::vec3(-1)))) continue;
                        auto tile = [&](glm::vec2 p) {
                            return glm::clamp(glm::ivec2((glm::clamp(p,-1.f,1.f)*.5f+.5f)*glm::vec2(extent)/float(TileSize)),glm::ivec2(0),tiles-1);
                        };
                        lo = tile(glm::vec2(mn)-1e-5f);
                        hi = tile(glm::vec2(mx)+1e-5f);
                    }
                }
                s.GridBounds[i+1] = glm::ivec4(lo,hi);
                ++coverage[lo.x+pitch*lo.y];
                --coverage[hi.x+1+pitch*lo.y];
                --coverage[lo.x+pitch*(hi.y+1)];
                ++coverage[hi.x+1+pitch*(hi.y+1)];
            }
            for (int y=0; y<tiles.y; ++y) {
                int row=0;
                for (int x=0; x<tiles.x; ++x) {
                    int pos = y*pitch+x;
                    row += coverage[pos];
                    coverage[pos] = row + (y ? coverage[pos-pitch] : 0);
                    if (coverage[pos]>TileEntries) ++s.Stats.OverflowTiles;
                }
            }
            s.Stats.LightGridBytes = uint32_t(GridWidth*rows*sizeof(glm::vec4));
            s.Stats.LightGridMs = std::chrono::duration<float,std::milli>(Clock::now()-start).count();
            s.Lighting.Counts.z = tiles.x;
            s.Lighting.Counts.w = count;
            return true;
        }

        void UploadLightGrid() {
            auto start = Clock::now();
            bool computed = false;
#ifndef TC_PLATFORM_WEB
            try {
                if (!s.GridChecked) {
                    s.GridChecked = true;
                    if (!std::getenv("TC_FORWARD_PLUS_CPU")) {
                        if (RendererAPI::GetAPI()==RendererAPI::API::OpenGL)
                            s.GridCompute = CreateOpenGLLightGrid();
                        if (RendererAPI::GetAPI()==RendererAPI::API::Vulkan)
                            s.GridCompute = CreateVulkanLightGrid();
                    }
                }
                if (s.GridCompute) computed = s.GridCompute->Dispatch(*s.LightGrid,s.GridBounds,s.GridData);
            } catch (const GpuExecutionError&) { throw; }
            catch (const std::exception& error) {
                TC_Core_Warn("Forward+ compute unavailable: {0}",error.what());
                s.GridCompute.reset();
            }
#endif
            if (computed) {
                s.Stats.QualityReason = "Forward+ (GPU tiles)";
            } else {
                auto& data = s.GridData;
                data.resize(GridWidth * s.GridRows,glm::vec4(0));
                const auto info = s.GridBounds.front();
                for (int i=0; i<info.z; ++i) {
                    auto rect = s.GridBounds[1+i];
                    for (int y=rect.y; y<=rect.w; ++y)
                        for (int x=rect.x; x<=rect.z; ++x) {
                            int pos = info.w + TileStride*(x+info.x*y);
                            int n = int(data[pos].x);
                            if (n > TileEntries) continue;
                            if (n < TileEntries) data[pos+1+n/4][n%4] = float(i);
                            data[pos].x += 1;
                        }
                }
                s.LightGrid->SetData(data.data(),s.Stats.LightGridBytes);
            }
            s.Stats.LightGridMs += std::chrono::duration<float,std::milli>(Clock::now()-start).count();
        }
        const std::string MeshVertex = R"GLSL(
layout(location=0) in vec3 a_Position;
layout(location=1) in vec3 a_Normal;
layout(location=2) in vec2 a_UV;
layout(location=3) in vec4 a_Tangent;
layout(location=4) in mat4 a_Model;
layout(location=8) in vec4 a_Color;
layout(location=9) in vec4 a_Params;
layout(location=10) in vec4 a_Emission;
layout(location=11) in ivec4 a_Entity;
layout(location=3) flat out vec4 u_Color;
layout(location=4) flat out vec4 u_Params;
layout(location=5) flat out vec4 u_Emission;
layout(location=6) flat out ivec4 u_Entity;
layout(location=0) out vec3 v_Position;
layout(location=1) out vec3 v_Normal;
layout(location=2) out vec2 v_UV;
layout(location=7) out vec4 v_Tangent;
void main() {
#ifdef TC_SKINNED
 mat4 model=a_Model*deformation(a_Entity.z);
 vec2 atlasOffset=vec2(0.0);
#else
 mat4 model=a_Model*deformation(0);
 vec2 atlasOffset=vec2(a_Entity.zw);
#endif
 vec4 w=model*vec4(a_Position,1);
 mat3 basis=mat3(model);
 float orientation=determinant(basis);
 v_Normal=abs(orientation)>1e-8 ? transpose(inverse(basis))*a_Normal : a_Normal;
 int matIdx=a_Entity.y>=0 ? clamp(a_Entity.y>>8,0,63) : 0;
 vec4 uvScaleOffset=u_Materials[matIdx].UVScaleOffset;
 v_Position=w.xyz; v_UV=(a_UV+atlasOffset)*uvScaleOffset.xy+uvScaleOffset.zw;
 float handedness=orientation<0.0 ? -1.0 : 1.0;
 v_Tangent=vec4(basis*a_Tangent.xyz,a_Tangent.w*handedness);
 u_Color=a_Color; u_Params=a_Params; u_Entity=a_Entity;
 u_Emission=vec4(a_Emission.rgb,a_Emission.w*handedness);
 gl_Position=u_VP*w;
}
)GLSL";
        const std::string LitFragment = R"GLSL(
layout(location=0) in vec3 v_Position;
layout(location=1) in vec3 v_Normal;
layout(location=2) in vec2 v_UV;
layout(location=7) in vec4 v_Tangent;
layout(location=0) out vec4 color;
#ifndef TC_COLOR_ONLY
layout(location=1) out int entity;
#endif
layout(location=3) flat in vec4 u_Color;
layout(location=4) flat in vec4 u_Params;
layout(location=5) flat in vec4 u_Emission;
layout(location=6) flat in ivec4 u_Entity;
layout(binding=0) uniform sampler2D u_ShadowMap;
#ifdef TC_LIGHT_GRID
vec4 gridFetch(int offset) {
 ivec2 size=textureSize(u_LightGrid,0);
 if(offset<0 || size.x!=1024 || offset/1024>=size.y) return vec4(0);
 return texelFetch(u_LightGrid,ivec2(offset%1024,offset/1024),0);
}
#endif
ivec2 lightRange() {
#ifdef TC_LIGHT_GRID
 if(u_Counts.z>0) {
  vec4 info=gridFetch(0);
  vec4 p=u_VP*vec4(v_Position,1);
  if(abs(p.w)<1e-7 || info.x<1. || info.y<1.) return ivec2(0,u_Counts.w);
  ivec2 tile=ivec2(clamp((p.xy/p.w*.5+.5)*info.xy,vec2(0),info.xy-1.)/16.);
  int head=int(info.z)+17*(tile.y*u_Counts.z+tile.x);
  int n=int(gridFetch(head).x);
  return n>64 ? ivec2(0,u_Counts.w) : ivec2(head+1,n);
 }
#endif
 return ivec2(0,u_Counts.x);
}
int lightIndex(int start,int j) {
#ifdef TC_LIGHT_GRID
 if(start!=0) return clamp(int(gridFetch(start+j/4)[j%4]),0,max(0,u_Counts.w-1));
#endif
 return j;
}
Light sceneLight(int i) {
#ifdef TC_LIGHT_GRID
 if(u_Counts.z>0) return Light(gridFetch(1+i*4),gridFetch(2+i*4),gridFetch(3+i*4),gridFetch(4+i*4));
#endif
 return u_Lights[i];
}
vec3 fresnel(float h,vec3 f0) { return f0+(1.0-f0)*pow(1.0-clamp(h,0.0,1.0),5.0); }
float shadowTile(sampler2D atlas,mat4 vp,vec2 offset,vec2 scale,float bias) {
 vec4 clip=vp*vec4(v_Position,1);
 if(clip.w<=0.0) return 1.0;
 vec3 p=clip.xyz/clip.w*0.5+0.5;
 if(any(lessThan(p,vec3(0)))||any(greaterThan(p,vec3(1)))) return 1.0;
 vec2 texel=1.0/vec2(textureSize(atlas,0));
 float sum=0.0;
 for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++){
  vec2 uv=clamp(offset+p.xy*scale+vec2(x,y)*texel,offset+0.5*texel,offset+scale-0.5*texel);
  sum+=p.z-bias<=texture(atlas,uv).r?1.0:0.0;
 }
 return sum/9.0;
}
float cascade(int c,float bias) {
 return shadowTile(u_ShadowMap,u_Cascades[c],0.5*vec2(c%2,c/2),vec2(0.5),bias);
}
float visibility(int index,vec3 n,vec3 l) {
 if((u_Entity.y&1)==0) return 1.0;
 float slope=max(0.2,1.0-dot(n,l));
 if(u_Shadow.x>0.5 && index==int(u_Shadow.w)) {
  float d=dot(vec4(v_Position,1),u_ViewDepth);
  int c=int(d>u_Splits.x)+int(d>u_Splits.y)+int(d>u_Splits.z);
  if(d>u_Splits.w) return 1.0;
  float current=cascade(c,u_Shadow.y*slope);
  float prev=c==0?0.0:u_Splits[c-1];
  float blend=smoothstep(mix(prev,u_Splits[c],0.9),u_Splits[c],d);
  if(blend>0.0 && c<3) return mix(current,cascade(c+1,u_Shadow.y*slope),blend);
  return current;
 }
#ifdef TC_SPOT_SHADOWS
 for(int k=0;k<2;k++) if(index==u_SpotIndices[k])
  return shadowTile(u_SpotMap,u_Spots[k],vec2(float(k)*0.5,0),vec2(0.5,1),sceneLight(index).cone.z*slope);
#endif
 return 1.0;
}
void main() {
 vec4 base=u_Color;
 vec2 uvDx=dFdx(v_UV), uvDy=dFdy(v_UV);
 if(u_Params.w>=0.0) base*=sampleAlbedo(int(u_Params.w),v_UV,uvDx,uvDy);
 if(u_Entity.y<0){
  color=vec4(displayColor(base.rgb),base.a);
#ifndef TC_COLOR_ONLY
  entity=-1;
#endif
  return;
 }
 int matIdx=clamp(u_Entity.y>>8,0,63);
 vec4 u_MaterialParams=u_Materials[matIdx].MaterialParams;
 vec4 u_Stylized=u_Materials[matIdx].Stylized;
 ivec4 u_Maps=u_Materials[matIdx].Maps;
 int shadingModel=(u_Entity.y>>1)&3;
 int toonStepsInt=(u_Entity.y>>3)&15;
 float toonSteps=float(max(toonStepsInt>0?toonStepsInt:3,2));
 vec3 n=normalize(v_Normal), v=normalize(u_CameraPosition.xyz-v_Position);
 if(u_MaterialParams.z==1.0 && base.a<u_MaterialParams.y) discard;
 if(u_MaterialParams.w>0.5) {
  if(base.a<=0.1) discard;
#ifndef TC_COLOR_ONLY
  entity=u_Entity.x;
#endif
  color=vec4(0); return;
 }
 // Double-sided instances share a draw even when their model transforms have opposite parity.
 float faceSign=u_Emission.w!=0.0 && (gl_FrontFacing!=(u_Emission.w>0.0)) ? -1.0 : 1.0;
 n*=faceSign;
 if(u_Maps.x>=0){
  vec3 t=v_Tangent.xyz-n*dot(n,v_Tangent.xyz);
  if(dot(t,t)>1e-10){
   t=normalize(t); vec3 b=cross(n,t)*v_Tangent.w;
   vec3 local=sampleAlbedo(u_Maps.x,v_UV,uvDx,uvDy).xyz*2.0-1.0;
   local.xy*=u_MaterialParams.x; n=normalize(mat3(t*faceSign,b,n)*local);
  }
 }
 vec4 mr=u_Maps.y>=0?sampleAlbedo(u_Maps.y,v_UV,uvDx,uvDy):vec4(1);
 float ao=u_Params.z*(u_Maps.z>=0?sampleAlbedo(u_Maps.z,v_UV,uvDx,uvDy).r:1.0);
 vec3 emissive=u_Emission.rgb*(u_Maps.w>=0?sampleAlbedo(u_Maps.w,v_UV,uvDx,uvDy).rgb:vec3(1));
 float nv=max(dot(n,v),0.001), metal=clamp(u_Params.x*mr.b,0.0,1.0), rough=clamp(u_Params.y*mr.g,0.045,1.0);
 vec3 rimGlow=u_Stylized.rgb*pow(1.0-clamp(nv,0.0,1.0),max(u_Stylized.a,0.25));
 vec3 result=vec3(0);
 if(shadingModel==2) {
  result=base.rgb+rimGlow+emissive;
  color=vec4(displayColor(result),base.a);
#ifndef TC_COLOR_ONLY
  entity=u_Entity.x;
#endif
  return;
 }
 ivec2 span=lightRange();
#ifdef TC_LIGHT_GRID
 if(u_Counts.z>0 && gridFetch(0).w==1.0) {
  color=vec4(span.y>64 ? vec3(1,0,0) : vec3(float(span.y)/64.,.4,1.-float(span.y)/64.),1);
#ifndef TC_COLOR_ONLY
  entity=u_Entity.x;
#endif
  return;
 }
#endif
 if(shadingModel==1) {
  for(int j=0;j<span.y;++j) {
   int i=lightIndex(span.x,j);
   Light light=sceneLight(i); vec3 l=-light.directionRange.xyz; float atten=1.0;
   if(light.positionType.w>0.5) {
    vec3 delta=light.positionType.xyz-v_Position; float dist=length(delta);
    l=delta/max(dist,0.0001);
    float cutoff=pow(clamp(1.0-pow(dist/light.directionRange.w,4.0),0.0,1.0),2.0);
    atten=cutoff/max(dist*dist,0.01);
    if(light.positionType.w>1.5)
     atten*=smoothstep(light.cone.y,light.cone.x,dot(-l,light.directionRange.xyz));
   }
   float nl=max(dot(n,l),0.0);
   if(nl==0.0 || atten==0.0) continue;
   float band=clamp(nl*toonSteps,0.0,toonSteps);
   float stepped=(floor(band)+smoothstep(0.45,0.55,fract(band)))/toonSteps;
   vec3 h=normalize(v+l);
   float nh=max(dot(n,h),0.0);
   float specCut=0.92-(1.0-rough)*0.20;
   float specBand=smoothstep(specCut,specCut+0.04,nh)*(1.0-rough)*0.65;
   float shadow=visibility(i,n,l);
   result+=(base.rgb*stepped+vec3(specBand))*light.colorIntensity.rgb*light.colorIntensity.a*atten*shadow;
  }
  result+=base.rgb*environment(n)*u_Ground.a*ao+rimGlow+emissive;
  color=vec4(displayColor(result),base.a);
#ifndef TC_COLOR_ONLY
  entity=u_Entity.x;
#endif
  return;
 }
 float a=rough*rough, a2=a*a;
 vec3 f0=mix(vec3(0.04),base.rgb,metal);
 for(int j=0;j<span.y;++j) {
  int i=lightIndex(span.x,j);
  Light light=sceneLight(i); vec3 l=-light.directionRange.xyz; float atten=1.0;
  if(light.positionType.w>0.5) {
   vec3 delta=light.positionType.xyz-v_Position; float dist=length(delta);
   l=delta/max(dist,0.0001);
   float cutoff=pow(clamp(1.0-pow(dist/light.directionRange.w,4.0),0.0,1.0),2.0);
   atten=cutoff/max(dist*dist,0.01);
   if(light.positionType.w>1.5)
    atten*=smoothstep(light.cone.y,light.cone.x,dot(-l,light.directionRange.xyz));
  }
  float nl=max(dot(n,l),0.0);
  if(nl==0.0 || atten==0.0) continue;
  vec3 h=normalize(v+l);
  float nh=max(dot(n,h),0.0), hv=max(dot(h,v),0.0);
  float denom=nh*nh*(a2-1.0)+1.0;
  float d=a2/max(PI*denom*denom,0.000001);
  float k=(rough+1.0)*(rough+1.0)/8.0;
  float g=(nv/(nv*(1.0-k)+k))*(nl/(nl*(1.0-k)+k));
  vec3 f=fresnel(hv,f0);
  vec3 brdf=(1.0-f)*(1.0-metal)*base.rgb/PI + d*g*f/max(4.0*nv*nl,0.0001);
  float shadow=visibility(i,n,l);
  result+=brdf*light.colorIntensity.rgb*light.colorIntensity.a*nl*atten*shadow;
 }
 vec3 f=fresnel(nv,f0);
 float occlusion=1.;
 vec4 reflection=vec4(0);
#ifdef TC_LIGHT_GRID
 if(u_Environment.w>0.) {
  vec4 clip=u_VP*vec4(v_Position,1.);
  vec2 uv=clip.xy/clip.w*.5+.5;
  vec4 value=texture(u_AO,uv);
  occlusion=clamp(1.-(1.-value.r)*max(0.,u_Environment.w-.001),0.,1.);
  reflection=texture(u_Reflection,uv);
  float debugMode=gridFetch(0).w;
  if(debugMode>=2.) {
   vec3 visual=debugMode==2.?value.xyz*.5+.5:debugMode==3.?vec3(min(value.x/30.,1.)):
      debugMode==6.?vec3(reflection.w):vec3(value.r);
   color=vec4(visual,1);
#ifndef TC_COLOR_ONLY
   entity=u_Entity.x;
#endif
   return;
  }
  reflection.w*=1.-smoothstep(.15,.75,rough);
 }
#endif
#ifdef TC_BAKED_IBL
 vec3 diffuse=texture(u_Irradiance,envUV(n)).rgb;
 vec3 specular=textureLod(u_Prefilter,envUV(reflect(-v,n)),rough*4.0).rgb;
 vec2 brdf=texture(u_Brdf,vec2(nv,rough)).rg;
 vec3 indirect=(1.0-f)*(1.0-metal)*base.rgb*diffuse*occlusion;
 result+=(indirect*u_Ground.a+mix(specular*u_Ground.a,reflection.rgb,reflection.w)*(f0*brdf.x+brdf.y))*ao;
#else
 result+=((1.0-f)*(1.0-metal)*base.rgb*environment(n)+f*environment(reflect(-v,n)))*u_Ground.a*ao;
#endif
 result+=rimGlow+emissive;
 color=vec4(displayColor(result),base.a);
#ifndef TC_COLOR_ONLY
 entity=u_Entity.x;
#endif
}
)GLSL";
        using GpuCountList = std::vector<std::pair<bool,GpuCountReadback>>;
        void PollGpuCounts(GpuCountList &pending, decltype(s.CurrentGpuCounts) &totals, bool wait) {
            for (auto it = pending.begin(); it != pending.end();) {
                auto &[shadow, read] = *it;
                auto ready = read(wait);
                if (!ready) {
                    ++it;
                    continue;
                }
                const auto &counts = *ready;
                if (shadow) {
                    totals.ShadowVisible += counts.Visible;
                    totals.ShadowTriangles += counts.Triangles;
                } else {
                    totals.MainVisible += counts.Visible;
                    totals.MainTriangles += counts.Triangles;
                    for (unsigned l = 0; l < 4; ++l)
                        totals.Lod[l] += counts.Lod[l];
                }
                it = pending.erase(it);
            }
        }
        void CollectGpuCounts(bool wait) {
            PollGpuCounts(s.PendingCounts, s.CurrentGpuCounts, wait);
            // Earlier windows are only polled, never waited on.
            for (auto it = s.InFlightCountWindows.begin(); it != s.InFlightCountWindows.end();) {
                PollGpuCounts(it->Counts, it->Totals, false);
                if (!it->Counts.empty()) {
                    ++it;
                    continue;
                }
                auto &completed = s.CompletedGpuCounts[it->View];
                if (it->Window > completed.Window)
                    completed = {it->Window, it->Totals};
                it = s.InFlightCountWindows.erase(it);
            }
        }
        void AddGpuCounts(Renderer3D::Statistics &stats, const decltype(s.CurrentGpuCounts) &totals) {
            stats.ShadowVisibleCount += totals.ShadowVisible;
            stats.ShadowTriangles += totals.ShadowTriangles;
            stats.MainVisibleCount += totals.MainVisible;
            stats.MeshCount += totals.MainVisible;
            stats.MainTriangles += totals.MainTriangles;
            for (unsigned l = 0; l < 4; ++l)
                stats.MainLodCounts[l] += totals.Lod[l];
        }
        void Begin(const glm::mat4 &vp, const glm::vec3 &position)
        {
            s.SubmitStarted = Clock::now();
            CollectGpuCounts(false);
            s.GpuCache = nullptr;
            s.PersistentGpu = nullptr;
            s.PersistentGpuSubmitted = false;
            s.GpuReady = false;
            s.GpuCount = 0;
            s.ShadowScopeActive = false;
            s.ShadowSceneToken = 0;
            s.ShadowEditorView = false;
            s.ShadowGlobalDirty = true;
            s.ShadowDirtyBounds.clear();
            s.SkinnedShadowBounds.clear();
            s.HasUnboundedSkinnedShadow = false;
            s.Camera = {vp, glm::inverse(vp), glm::vec4(position, 1)};
            s.Queue.clear();
            s.HasMaterial=s.HasTransparent=false;
            s.Lights = {Renderer3D::Light{}};
            s.Environment = {};
            s.Surface = {};
        }
        struct ShadowViews {
            std::vector<glm::mat4> Matrices;
            glm::vec4 Splits{}, Depth{};
        };
        ShadowViews BuildShadowViews(const Renderer3D::Light& light) {
            ShadowViews result;
            glm::vec3 direction=glm::length(light.Direction)>1e-6f?glm::normalize(light.Direction):glm::vec3(0,-1,0);
            const auto up=std::abs(direction.y)>.99f?glm::vec3(1,0,0):glm::vec3(0,1,0);
            if(light.Type==2) {
                const float range=std::max(light.Range,.01f);
                result.Matrices.push_back(glm::perspective(glm::radians(2.f*glm::clamp(light.OuterAngle,.1f,89.f)),1.f,
                    std::min(.05f,range*.01f),range)*glm::lookAt(light.Position,light.Position+direction,up));
                return result;
            }
            std::array<glm::vec3,4> nearCorners,farCorners;
            for (int i=0;i<4;++i) {
                const glm::vec2 xy{float((i&1)*2-1),float((i>>1)*2-1)};
                const auto a=s.Camera.InverseVP*glm::vec4(xy,-1,1);
                const auto b=s.Camera.InverseVP*glm::vec4(xy,1,1);
                if(std::abs(a.w)<1e-10f || std::abs(b.w)<1e-10f) return {};
                nearCorners[i]=glm::vec3(a)/a.w; farCorners[i]=glm::vec3(b)/b.w;
            }
            const auto nearCenter=(nearCorners[0]+nearCorners[3])*.5f;
            const auto farCenter=(farCorners[0]+farCorners[3])*.5f;
            const auto forward=glm::normalize(farCenter-nearCenter);
            result.Depth={forward,-glm::dot(forward,glm::vec3(s.Camera.Position))};
            const float realNear=glm::dot(forward,nearCenter)+result.Depth.w;
            const float nearDepth=std::max(.001f,realNear);
            const float depthRange=glm::length(farCenter-nearCenter);
            const float extent=std::max(1.f,light.ShadowExtent);
            const float farDepth=std::min(realNear+depthRange,nearDepth+extent*4);
            if(!(farDepth>nearDepth)) return {};
            const auto rotation=glm::lookAt(glm::vec3(0),direction,up);
            float previous=realNear;
            for(int c=0;c<4;++c) {
                const float fraction=float(c+1)/4;
                const float split=glm::mix(glm::mix(nearDepth,farDepth,fraction),
                    nearDepth*std::pow(farDepth/nearDepth,fraction),.7f);
                result.Splits[c]=split;
                const float begin=(previous-realNear)/depthRange, end=(split-realNear)/depthRange;
                const auto center=glm::mix(nearCenter,farCenter,(begin+end)*.5f);
                float radius=0;
                for(int i=0;i<4;++i)
                    for(float t : {begin,end}) radius=std::max(radius,glm::distance(center,glm::mix(nearCorners[i],farCorners[i],t)));
                radius=std::ceil(std::max(.0625f,radius)*16.f)/16.f;
                const float texel=2.f*radius/(ShadowSize/2);
                const glm::vec3 viewCenter=rotation*glm::vec4(center,1);
                const auto snap=glm::round(glm::vec2(viewCenter)/texel)*texel;
                const float z=std::round((-viewCenter.z)/texel)*texel;
                result.Matrices.push_back(glm::ortho(snap.x-radius,snap.x+radius,snap.y-radius,snap.y+radius,
                    z-radius-extent*2.f,z+radius+extent)*rotation);
                previous=split-(split-previous)*.1f;
            }
            return result;
        }
        void BindEnvironment(const Ref<Shader>& shader)
        {
            shader->SetInt("u_Panorama", 1);
            (s.Environment.Panorama ? s.Environment.Panorama : s.WhiteTexture)->Bind(1);
        }
        void UpdateIBL() {
            auto& cache = s.IBL;
            if (!cache.Bake) return;
            const auto& env = s.Environment;
            const uint64_t revision = env.Panorama ? env.Panorama->GetContentRevision() : 0;
            if (cache.Source && cache.Source->Panorama == env.Panorama && cache.PanoramaRevision == revision
                && cache.Source->SkyColor == env.SkyColor && cache.Source->GroundColor == env.GroundColor
                && cache.Source->Intensity == env.Intensity && cache.Source->Rotation == env.Rotation) return;
            auto state = RenderCommand::CaptureState();
            auto target = [](uint32_t w, uint32_t h, FramebufferTextureFormat format) {
                FramebufferSpecification spec;
                spec.Width=w; spec.Height=h; spec.Attachments={format};
                return Framebuffer::Create(spec);
            };
            auto bake = [&](const Ref<Framebuffer>& destination, float mode) {
                destination->Bind();
                s.Lighting.Environment.w=mode;
                s.LightingUBO->SetData(&s.Lighting, sizeof(s.Lighting));
                cache.Bake->Bind();
                BindEnvironment(cache.Bake);
                RenderCommand::DrawFullscreenColorPass();
            };
            if (!cache.Brdf) {
                cache.Brdf=target(256,256,FramebufferTextureFormat::RG16F);
                bake(cache.Brdf,-2.f);
                cache.Irradiance=target(64,32,FramebufferTextureFormat::RGBA16F);
                cache.Prefilter=target(256,128,FramebufferTextureFormat::RGBA16F);
                for (uint32_t i=1;i<=4;++i)
                    cache.RoughnessLevels.push_back(target(256>>i,128>>i,FramebufferTextureFormat::RGBA16F));
            }
            bake(cache.Irradiance,-1.f);
            bake(cache.Prefilter,0.f);
            for (size_t i=0;i<cache.RoughnessLevels.size();++i)
                bake(cache.RoughnessLevels[i],float(i+1)/4.f);
            cache.Prefilter->SetColorMipChain(cache.RoughnessLevels);
            cache.Source=env;
            cache.PanoramaRevision=revision;
            ++s.Stats.EnvironmentBakes;
            s.Lighting.Environment.w=0;
        }
        std::string AlbedoSampler(uint32_t count)
        {
            // Constant sampler indices also work on devices without descriptor indexing.
            std::string source = "layout(binding=2) uniform sampler2D u_Albedos[" + std::to_string(count)
                + "];\nvec4 sampleAlbedo(int slot,vec2 uv,vec2 dx,vec2 dy){switch(slot){\n";
            for (uint32_t i = 0; i < count; ++i) {
                const auto slot = std::to_string(i);
                source += "case " + slot + ": return textureGrad(u_Albedos[" + slot + "],uv,dx,dy);\n";
            }
            return source + "}return vec4(1);}\n";
        }

        void UploadInstances()
        {
            if (s.Instances.size() > s.InstanceCapacity) {
                size_t capacity = std::max(size_t(4096), s.InstanceCapacity);
                while (capacity < s.Instances.size()) capacity *= 2;
                if (capacity > UINT32_MAX / sizeof(InstanceData))
                    throw std::length_error("3D instance buffer exceeds the graphics API limit");
                s.InstanceBuffer = VertexBuffer::Create(static_cast<uint32_t>(capacity * sizeof(InstanceData)));
                s.InstanceBuffer->SetLayout({
                    {ShaderDataType::Mat4, "a_Model", false, true},
                    {ShaderDataType::Float4, "a_Color", false, true},
                    {ShaderDataType::Float4, "a_Params", false, true},
                    {ShaderDataType::Float4, "a_Emission", false, true},
                    {ShaderDataType::Int4, "a_Entity", false, true}});
                if (s.InstanceBuffer->GetLayout().GetStride() != sizeof(InstanceData))
                    throw std::logic_error("Instance buffer layout and CPU stride differ");
                s.InstanceCapacity = capacity;
            }
            const size_t bytes = s.Instances.size() * sizeof(InstanceData);
            s.InstanceBuffer->SetData(s.Instances.data(), static_cast<uint32_t>(bytes));
            s.Stats.GpuUploadBytes += bytes;
        }

        // Bound the projected sphere even at the edges of a perspective viewport.
        unsigned SelectLod(const RenderBounds &bounds, const glm::mat4 &vp, glm::uvec2 viewport, unsigned levels) {
            if (!bounds.Valid || !viewport.x || !viewport.y)
                return 0;
            const auto rows = glm::transpose(vp);
            const float r = glm::length(bounds.Extent);
            const glm::vec4 center = vp * glm::vec4(bounds.Center, 1);
            const float rw = r * glm::length(glm::vec3(rows[3]));
            if (center.w <= rw)
                return 0;
            auto span = [&](unsigned axis) {
                return (r * glm::length(glm::vec3(rows[axis])) + std::abs(center[axis] / center.w) * rw) /
                       (center.w - rw);
            };
            const float h = span(1);
            if (h * viewport.y < .25f && span(0) * viewport.x < .25f)
                return levels;
            return std::min(levels - 1, h < .08f ? 3u : h < .2f ? 2u : h < .4f ? 1u : 0u);
        }

        bool IsShadowTileHit(const ShadowTileCacheEntry& tile, uint64_t atlasOwner, uint64_t lightEntityID, const glm::mat4& vp) {
            if (!s.ShadowScopeActive || !s.GpuCache || s.ShadowSceneToken == 0 || atlasOwner != s.ShadowSceneToken)
                return false;
            if (!tile.Valid || tile.EditorView != s.ShadowEditorView || tile.LightEntityID != lightEntityID)
                return false;
            if (s.ShadowGlobalDirty || s.HasUnboundedSkinnedShadow || !Mat4NearEqual(tile.VP, vp))
                return false;
            if (!s.ShadowDirtyBounds.empty() || !s.SkinnedShadowBounds.empty()) {
                const Frustum frustum(vp);
                for (const auto& b : s.ShadowDirtyBounds)
                    if (b.Valid && frustum.Intersects(b))
                        return false;
                for (const auto& b : s.SkinnedShadowBounds)
                    if (b.Valid && frustum.Intersects(b))
                        return false;
            }
            return true;
        }

        bool PrepareGpuScene() {
            auto *cache = s.GpuCache;
            if (!cache || cache->Unavailable)
                return false;
            const bool wasActive = cache->Stream != nullptr && !cache->Objects.empty();
            const uint32_t threshold = wasActive ? s.GpuExitThreshold : s.GpuEnterThreshold;
            if (s.Queue.size() < threshold)
                return false;
            s.GpuCount = s.Queue.size();
            if (s.HasMaterial) {
                auto eligible = [](const Submission& item) {
                    if (item.Skin || item.Particle) return false;
                    const auto& m = item.Material;
                    return !m || (m->Mode != RenderMode3D::Transparent && !m->Additive && !m->CustomShader);
                };
                s.MaterialQueue.clear();
                size_t count = 0;
                for (size_t i = 0; i < s.Queue.size(); ++i) {
                    if (!eligible(s.Queue[i])) s.MaterialQueue.push_back(std::move(s.Queue[i]));
                    else {
                        if (i != count) s.Queue[count] = std::move(s.Queue[i]);
                        ++count;
                    }
                }
                s.GpuCount = count;
                for (auto& item : s.MaterialQueue) s.Queue[count++] = std::move(item);
                s.MaterialQueue.clear();
                if (s.GpuCount < threshold) return false;
            }
            if (!cache->Stream) {
                cache->Stream = GpuDrawStream::Create();
                if (!cache->Stream) {
                    cache->Unavailable = true;
                    return false;
                }
            }
            std::vector<GpuGeometry> geometry;
            std::unordered_map<const Mesh *, size_t> lookup;
            size_t vertices = 0, indices = 0;
            for (const auto &item : std::span(s.Queue).first(s.GpuCount)) {
                const auto &mesh = item.Geometry;
                if (!lookup.emplace(mesh.get(), geometry.size()).second)
                    continue;
                GpuGeometry range{mesh, static_cast<uint32_t>(vertices)};
                range.Revision = mesh->GetGeometryRevision();
                vertices += mesh->GetVertexCount();
                for (unsigned l = 0; l < mesh->GetLodCount(); ++l) {
                    range.First[l] = static_cast<uint32_t>(indices);
                    range.Count[l] = mesh->GetIndexCount(l);
                    indices += range.Count[l];
                }
                geometry.push_back(range);
            }
            auto &stream = *cache->Stream;
            if (!stream.Supports(s.GpuCount, vertices, indices))
                return false;
            if (geometry.size() != cache->Geometry.size() ||
                !std::equal(geometry.begin(), geometry.end(), cache->Geometry.begin(),
                            [](const auto &a, const auto &b) {
                                const bool sameMesh = !a.Geometry.owner_before(b.Geometry) && !b.Geometry.owner_before(a.Geometry);
                                return sameMesh && a.Revision == b.Revision && a.First == b.First && a.Count == b.Count;
                            })) {
                stream.Pack(geometry, vertices, indices);
                cache->Geometry = std::move(geometry);
            }
            const size_t n = s.GpuCount;
            const bool resize = cache->Objects.size() != n;
            if (resize) {
                stream.Resize(n);
                cache->Objects.resize(n);
            }
            s.GpuBatches.clear();
            cache->SolidCubes.clear();
            size_t firstDirty = n, lastDirty = 0;
            auto upload = [&]() {
                if (firstDirty < n) {
                    const size_t count = lastDirty - firstDirty + 1;
                    stream.Update(
                        firstDirty,
                        std::span<const GpuObject>(cache->Objects).subspan(firstDirty, count));
                    s.Stats.GpuObjectUpdates += static_cast<uint32_t>(count);
                    s.Stats.GpuUploadBytes += count * sizeof(GpuObject);
                    firstDirty = n;
                }
            };
            for (uint32_t i = 0; i < n; ++i) {
                const auto &item = s.Queue[i];
                const auto *material = item.Material.get();
                Texture2D *needed[5]{};
                uint32_t neededCount = 0;
                auto pushNeeded = [&](Texture2D *tex) {
                    if (!tex) return;
                    for (uint32_t k = 0; k < neededCount; ++k) if (needed[k] == tex) return;
                    needed[neededCount++] = tex;
                };
                pushNeeded(item.Texture.get());
                if (material) {
                    pushNeeded(material->Normal.get());
                    pushNeeded(material->MetallicRoughness.get());
                    pushNeeded(material->Occlusion.get());
                    pushNeeded(material->Emissive.get());
                }

                auto *batch = s.GpuBatches.empty() ? nullptr : &s.GpuBatches.back();
                auto fitsBatch = [&](const GpuPersistentBatch &b) -> bool {
                    if (b.Cull != item.Cull || b.MainCull != item.MainCull || b.Mirrored != item.Mirrored)
                        return false;
                    uint32_t extra = 0;
                    for (uint32_t k = 0; k < neededCount; ++k) {
                        if (std::find(b.Textures.begin(), b.Textures.begin() + b.Slots, needed[k]) == b.Textures.begin() + b.Slots)
                            ++extra;
                    }
                    if (b.Slots + extra > s.AlbedoSlots) return false;
                    return b.MaterialCount < MaxGpuBatchMaterials;
                };
                if (!batch || !fitsBatch(*batch)) {
                    batch = &s.GpuBatches.emplace_back();
                    batch->First = i;
                    batch->Cull = item.Cull;
                    batch->MainCull = item.MainCull;
                    batch->Mirrored = item.Mirrored;
                    batch->MaterialCount = 0;
                }
                auto findOrAddTex = [&](Texture2D *tex) -> int {
                    if (!tex) return -1;
                    auto it = std::find(batch->Textures.begin(), batch->Textures.begin() + batch->Slots, tex);
                    if (it != batch->Textures.begin() + batch->Slots)
                        return static_cast<int>(it - batch->Textures.begin());
                    const int slot = static_cast<int>(batch->Slots);
                    batch->Textures[batch->Slots++] = tex;
                    return slot;
                };
                const int albedoSlot = findOrAddTex(item.Texture.get());
                GpuMaterialData matData{};
                if (material) {
                    matData.UV = material->UVScaleOffset;
                    matData.Params = {material->NormalScale, material->AlphaCutoff, float(material->Mode), 0.f};
                    matData.Stylized = {material->RimColor.r, material->RimColor.g, material->RimColor.b, material->RimPower};
                    matData.Maps = {
                        findOrAddTex(material->Normal.get()),
                        findOrAddTex(material->MetallicRoughness.get()),
                        findOrAddTex(material->Occlusion.get()),
                        findOrAddTex(material->Emissive.get())
                    };
                }
                uint32_t matIdx = batch->MaterialCount;
                for (uint32_t mi = 0; mi < batch->MaterialCount; ++mi) {
                    if (MaterialDataEqual(batch->Materials[mi], matData)) { matIdx = mi; break; }
                }
                if (matIdx == batch->MaterialCount)
                    batch->Materials[batch->MaterialCount++] = matData;
                if (material && material->Mode == RenderMode3D::AlphaCutout)
                    batch->HasCutout = true;
                ++batch->Count;

                const auto &g = cache->Geometry[lookup.at(item.Geometry.get())];
                GpuObject record;
                record.Instance = item.Instance;
                record.Instance.Params.w = float(albedoSlot);
                record.Instance.Entity.y = (static_cast<int>(matIdx) << 8) | (item.Instance.Entity.y & 0x7F);
                record.Center = glm::vec4(item.Bounds.Center, 0);
                record.Extent = glm::vec4(item.Bounds.Extent, 0);
                record.First = g.First;
                record.Count = g.Count;
                record.Draw = {g.BaseVertex, item.Geometry->GetLodCount(), item.Cast ? 1u : 0u,
                               item.Bounds.Valid ? 1u : 0u};
                if (item.Geometry->IsSolidCube() && item.Bounds.Valid && (!material || material->Mode == RenderMode3D::Opaque)) {
                    glm::vec3 lo, hi;
                    const float half = item.Geometry->GetBounds(lo, hi) ? (hi.x - lo.x) * 0.5f : 0.5f;
                    cache->SolidCubes.push_back({item.Bounds.Center, glm::dot(item.Bounds.Extent, item.Bounds.Extent), i, half, item.Cast ? 1u : 0u});
                }
                if (!resize && !std::memcmp(&cache->Objects[i], &record, sizeof(record)))
                    continue;
                if (firstDirty < n && i - lastDirty > 32)
                    upload();
                if (firstDirty == n)
                    firstDirty = i;
                lastDirty = i;
                cache->Objects[i] = record;
            }
            upload();
            return true;
        }

        // A rectangle wholly inside a projected cube face is a conservative occluder.
        // Imported/open geometry never claims coverage. The pyramid is rebuilt per view.
        void AddOccluder(const glm::mat4 &model, float halfExtent, GpuCullView &view) {
            const glm::vec3 lo(-halfExtent), hi(halfExtent);
            const auto m = view.VP * model;
            glm::vec3 p[8];
            for (unsigned i = 0; i < 8; ++i) {
                const auto clip = m * glm::vec4(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z, 1);
                if (clip.w <= 0 || std::abs(clip.z) >= clip.w)
                    return;
                p[i] = glm::vec3(clip) / clip.w;
            }
            constexpr unsigned faces[6][4] = {{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1},
                                              {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}};
            for (const auto &face : faces) {
                glm::vec2 center{}, low(1e30f), high(-1e30f);
                float z = -1;
                for (auto i : face) {
                    glm::vec2 pos = glm::vec2(p[i]) * .5f + .5f;
                    center += pos * .25f;
                    low = glm::min(low, pos);
                    high = glm::max(high, pos);
                    z = std::max(z, p[i].z);
                }
                glm::vec2 half = (high - low) * .5f;
                float scale = 1;
                for (unsigned j = 0; j < 4; ++j) {
                    glm::vec2 a = glm::vec2(p[face[j]]) * .5f + .5f, b = glm::vec2(p[face[(j + 1) % 4]]) * .5f + .5f;
                    glm::vec2 normal(b.y - a.y, a.x - b.x);
                    const float denominator = glm::dot(glm::abs(normal), half);
                    if (denominator <= 1e-12f) {
                        scale = 0;
                        break;
                    }
                    scale = std::min(scale, std::abs(glm::dot(normal, center - a)) / denominator);
                }
                half = half * scale - glm::vec2(1) / glm::vec2(view.Info);
                if (half.x <= 0 || half.y <= 0)
                    continue;
                const auto rect = glm::clamp(glm::vec4(center - half, center + half), 0.f, 1.f);
                const float area = (rect.z - rect.x) * (rect.w - rect.y);
                if (area <= 1.f / 1024)
                    continue;
                unsigned slot = 0;
                for (unsigned j = 1; j < 16; ++j)
                    if (view.Depths[j].y < view.Depths[slot].y)
                        slot = j;
                if (area > view.Depths[slot].y) {
                    view.Rects[slot] = rect;
                    view.Depths[slot] = {z, area, 0, 0};
                }
            }
        }

        void DrawGpuScene(const glm::mat4 &vp, bool shadow) {
            auto &stream = *s.GpuCache->Stream;
            const auto &objects = s.GpuCache->Objects;
            const auto &batches = s.PersistentGpuSubmitted ? s.PersistentGpu->PersistentBatches : s.GpuBatches;
            GpuCullView view;
            view.VP = vp;
            const auto size = RenderCommand::GetRendererAPI().GetViewportSize();
            view.Info = {std::max(1u, size.x), std::max(1u, size.y), static_cast<unsigned>(s.GpuCount),
                         shadow ? 1u : 0u};
            // Rank by approximate projected radius first; only project faces of the largest cubes.
            // Uses contiguous GpuSolidCube metadata and row-3 dot product without per-cube division.
            std::array<std::pair<float, uint32_t>, 16> candidates{};
            const float r3x = vp[0][3], r3y = vp[1][3], r3z = vp[2][3], r3w = vp[3][3];
            float minScore = 0.f;
            const auto &cubes = s.GpuCache->SolidCubes;
            for (uint32_t idx = 0, count = static_cast<uint32_t>(cubes.size()); idx < count; ++idx) {
                const auto &cube = cubes[idx];
                if (cube.ExtentSq <= 0.f || (shadow && cube.CastShadow == 0u))
                    continue;
                const float cw = r3x * cube.Center.x + r3y * cube.Center.y + r3z * cube.Center.z + r3w;
                if (cw <= 0.f)
                    continue;
                const float cw2 = cw * cw;
                if (cube.ExtentSq <= minScore * cw2)
                    continue;
                const float score = cube.ExtentSq / cw2;
                auto it = std::lower_bound(candidates.begin(), candidates.end(), score,
                                           [](const auto &a, float b) { return a.first > b; });
                std::move_backward(it, candidates.end() - 1, candidates.end());
                *it = {score, idx};
                minScore = candidates.back().first;
            }
            for (auto &c : candidates)
                if (c.first > 0.f) {
                    const auto &cube = cubes[c.second];
                    if (cube.ObjectIndex < objects.size())
                        AddOccluder(objects[cube.ObjectIndex].Instance.Model, cube.HalfExtent, view);
                }
            s.PendingCounts.emplace_back(shadow, stream.Dispatch(view));
            s.StatsWindowHasGpuCounts = true;
            if (!shadow)
                for (unsigned i = 0; i < s.AlbedoSlots; ++i)
                    s.WhiteTexture->Bind(i + 2);
            for (const auto &batch : batches) {
                const uint32_t matCount = std::max(1u, std::min(batch.MaterialCount, MaxGpuBatchMaterials));
                s.MaterialUBO->SetData(batch.Materials.data(), matCount * sizeof(GpuMaterialData));
                if (!shadow || batch.HasCutout)
                    for (unsigned i = 0; i < batch.Slots; ++i)
                        batch.Textures[i]->Bind(i + 2);
                uint32_t calls = 0;
                auto drawRange = [&](uint32_t first, uint32_t end, bool cull) {
                    if (first >= end) return;
                    RenderCommand::SetCullFaces(cull);
                    RenderCommand::SetFrontClockwise((glm::determinant(vp) > 0) != (cull && batch.Mirrored));
                    calls += stream.Draw(first, end - first);
                };
                uint32_t first = batch.First;
                const uint32_t end = first + batch.Count;
                const bool cull = shadow ? batch.Cull : batch.MainCull;
                if (cull && !shadow && s.PersistentGpuSubmitted) {
                    const auto& interior = s.GpuCache->InteriorObjects;
                    auto it = std::lower_bound(interior.begin(), interior.end(), first);
                    while (it != interior.end() && *it < end) {
                        const uint32_t inside = *it;
                        if (inside < first) { ++it; continue; }
                        drawRange(first, inside, true);
                        first = inside;
                        do { ++it; ++first; } while (it != interior.end() && *it == first && first < end);
                        drawRange(inside, first, false);
                    }
                }
                drawRange(first, end, cull);
                s.Stats.IndirectDrawCalls += calls;
                s.Stats.DrawCalls += calls;
                (shadow ? s.Stats.ShadowDrawCalls : s.Stats.MainDrawCalls) += calls;
            }
            RenderCommand::SetCullFaces(false);
        }

        void PrepareBonePaletteForFlush() {
            struct PoseRegion {
                uint64_t Hash = 0;
                uint32_t BoneOffset = 0;
                uint32_t BoneCount = 0;
            };
            std::vector<PoseRegion> regions;
            s.BoneUploadBuffer.clear();
            bool hasSkinned = false;
            auto hashPose = [](const std::vector<glm::mat4>& pose) -> uint64_t {
                uint64_t h = 14695981039346656037ULL;
                const auto* bytes = reinterpret_cast<const uint8_t*>(pose.data());
                const size_t len = pose.size() * sizeof(glm::mat4);
                for (size_t i = 0; i < len; ++i) {
                    h ^= bytes[i];
                    h *= 1099511628211ULL;
                }
                return h;
            };
            for (auto& item : s.Queue) {
                if (!item.Skin) continue;
                hasSkinned = true;
                const auto& pose = *item.Skin;
                const uint32_t count = std::max<uint32_t>(1u, static_cast<uint32_t>(pose.size()));
                const uint64_t h = pose.empty() ? 0ULL : hashPose(pose);
                uint32_t assignedOffset = UINT32_MAX;
                for (const auto& r : regions) {
                    if (r.Hash == h && r.BoneCount == count) {
                        if (pose.empty() || std::memcmp(
                                s.BoneUploadBuffer.data() + r.BoneOffset,
                                pose.data(), pose.size() * sizeof(glm::mat4)) == 0) {
                            assignedOffset = r.BoneOffset;
                            break;
                        }
                    }
                }
                if (assignedOffset == UINT32_MAX) {
                    assignedOffset = static_cast<uint32_t>(s.BoneUploadBuffer.size());
                    if (pose.empty()) {
                        s.BoneUploadBuffer.push_back(glm::mat4(1.0f));
                    } else {
                        s.BoneUploadBuffer.insert(s.BoneUploadBuffer.end(), pose.begin(), pose.end());
                    }
                    regions.push_back({ h, assignedOffset, count });
                }
                item.Instance.Entity.z = static_cast<int>(assignedOffset);
            }
            if (!hasSkinned)
                return;
            const uint32_t totalBones = std::max<uint32_t>(1u, static_cast<uint32_t>(s.BoneUploadBuffer.size()));
            const uint32_t neededRows = (totalBones + 63u) / 64u;
            if (!s.BoneTexture || s.BoneTexRows < neededRows) {
                s.BoneTexture = CreateBonePaletteTexture(neededRows);
                s.BoneTexRows = neededRows;
                s.BoneTextureValid = false;
            }
            const size_t targetSize = static_cast<size_t>(s.BoneTexRows) * 64u;
            if (s.BoneUploadBuffer.size() < targetSize)
                s.BoneUploadBuffer.resize(targetSize, glm::mat4(1.0f));
            const size_t payloadBytes = s.BoneUploadBuffer.size() * sizeof(glm::mat4);
            const bool unchanged = s.BoneTextureValid
                && s.LastUploadedBoneData.size() == s.BoneUploadBuffer.size()
                && std::memcmp(s.LastUploadedBoneData.data(), s.BoneUploadBuffer.data(), payloadBytes) == 0;
            if (!unchanged) {
                s.BoneTexture->SetData(s.BoneUploadBuffer.data(), static_cast<uint32_t>(payloadBytes));
                s.LastUploadedBoneData = s.BoneUploadBuffer;
                s.BoneTextureValid = true;
                ++s.Stats.BoneUploads;
                s.Stats.BoneUploadBytes += payloadBytes;
            }
            s.BoneTexture->Bind(s.BoneTexSlot);
        }

        void DrawPass(const glm::mat4 &vp, bool shadow, bool transparent=false, bool picking=false) {
            if (s.GpuReady && !transparent) {
                (shadow?s.Depth:s.Lit)->Bind();
                DrawGpuScene(vp, shadow);
            }
            const size_t queueStart = (s.GpuReady && !s.PersistentGpuSubmitted) ? s.GpuCount : 0;
            if (queueStart >= s.Queue.size()) return;
            const Frustum frustum(vp);
            const bool clockwise = glm::determinant(vp) > 0;
            s.Visible.clear();
            glm::uvec2 viewport{};
            for (auto &item : std::span(s.Queue).subspan(queueStart)) {
                if ((picking && item.Particle) || (shadow && !item.Cast) || ((!shadow) && (bool(item.Additive || (item.Material && item.Material->Mode==RenderMode3D::Transparent))!=transparent)) || !frustum.Intersects(item.Bounds))
                    continue;
                const unsigned levels = item.Geometry->GetLodCount();
                if (levels > 1 && !item.Particle) {
                    if (!viewport.x)
                        viewport = RenderCommand::GetRendererAPI().GetViewportSize();
                    item.Lod = SelectLod(item.Bounds, vp, viewport, levels);
                    if (item.Lod == levels)
                        continue;
                }
                if (!shadow && !picking)
                    ++s.Stats.MainLodCounts[item.Lod];
                s.Visible.push_back(&item);
            }
            const auto count = static_cast<uint32_t>(s.Visible.size());
            if (shadow)
                s.Stats.ShadowVisibleCount += count;
            else if (!picking) {
                s.Stats.MainVisibleCount += count;
                s.Stats.MeshCount += count;
            }
            auto group = [shadow](const Submission *item) {
                const bool cull = shadow ? item->Cull : item->MainCull;
                const auto mode = item->Material ? item->Material->Mode : RenderMode3D::Opaque;
                return std::tuple{mode, item->Particle, item->Additive, cull, cull && item->Mirrored, reinterpret_cast<uintptr_t>(item->Geometry.get()),
                                  item->Lod, item->Skin != nullptr, reinterpret_cast<uintptr_t>(item->Material.get())};
            };
            std::stable_sort(s.Visible.begin(), s.Visible.end(), [&](const Submission *a, const Submission *b) {
                if (transparent) return a->SortDepth>b->SortDepth;
                if (group(a) != group(b))
                    return group(a) < group(b);
                if (shadow)
                    return false;
                if (a->Texture != b->Texture)
                    return std::less<Texture2D *>{}(a->Texture.get(), b->Texture.get());
                return a->Depth < b->Depth;
            });
            if (count)
                for (uint32_t i = 0; i < s.AlbedoSlots; ++i)
                    s.WhiteTexture->Bind(i + 2);
            for (size_t begin = 0; begin < s.Visible.size();) {
                const auto *first = s.Visible[begin];
                uint32_t used = 0;
                std::array<Texture2D *, 16> textures{};
                const bool useCustomShader = !shadow && first->Material && first->Material->CustomShader;
                const bool colorOnlyPass = !shadow && transparent && !picking;
                const Ref<Shader>& fallbackShader = first->Skin
                    ? (shadow ? s.SkinnedDepth : (colorOnlyPass ? s.SkinnedLitColorOnly : s.SkinnedLit))
                    : (shadow ? s.Depth : (colorOnlyPass ? s.LitColorOnly : s.Lit));
                if (first->Skin && s.BoneTexture)
                    s.BoneTexture->Bind(s.BoneTexSlot);
                if (useCustomShader) {
                    const Ref<Shader>& cs = first->Material->CustomShader;
                    cs->Bind();
                    BindEnvironment(cs);
                    std::array<int, 16> slots{};
                    std::iota(slots.begin(), slots.end(), 2);
                    cs->SetIntArray("u_Albedos", slots.data(), s.AlbedoSlots);
                    cs->SetInt("u_ShadowMap", 0);
                    if (s.SpotTarget) cs->SetInt("u_SpotMap", s.AlbedoSlots + 5);
                    if (s.IBL.Source) {
                        const auto slot = s.AlbedoSlots + 2;
                        cs->SetInt("u_Irradiance", slot);
                        cs->SetInt("u_Prefilter", slot + 1);
                        cs->SetInt("u_Brdf", slot + 2);
                    }
                } else {
                    fallbackShader->Bind();
                }
                GpuMaterialData data{};
                if(auto material=first->Material) {
                    data.UV=material->UVScaleOffset;
                    data.Params={material->NormalScale,material->AlphaCutoff,float(material->Mode),picking?1.f:0.f};
                    data.Stylized={material->RimColor.r,material->RimColor.g,material->RimColor.b,material->RimPower};
                    if(!shadow) {
                        const Ref<Texture2D> maps[]={material->Normal,material->MetallicRoughness,material->Occlusion,material->Emissive};
                        for(int j=0;j<4;++j) if(maps[j]) {
                            auto it=std::find(textures.begin(),textures.begin()+used,maps[j].get());
                            const auto slot=uint32_t(it-textures.begin());
                            if(slot==used) {
                                if (used>=s.AlbedoSlots) throw std::runtime_error("Material texture set exceeds device limits");
                                textures[used++]=maps[j].get();
                            }
                            data.Maps[j]=static_cast<int>(slot);
                        }
                    }
                }
                s.MaterialUBO->SetData(&data,sizeof(data));
                s.Instances.clear();
                size_t end = begin;
                while (end < s.Visible.size() && group(s.Visible[end]) == group(first)) {
                    const auto *item = s.Visible[end];
                    int slot = -1;
                    if ((!shadow || (item->Material && item->Material->Mode==RenderMode3D::AlphaCutout)) && item->Texture) {
                        const auto it = std::find(textures.begin(), textures.begin() + used, item->Texture.get());
                        slot = static_cast<int>(it - textures.begin());
                        if (slot == used) {
                            if (used == s.AlbedoSlots) {
                                if(end==begin) throw std::runtime_error("Material albedo exceeds device texture limits");
                                break;
                            }
                            textures[used++] = item->Texture.get();
                        }
                    }
                    s.Instances.push_back(item->Instance);
                    s.Instances.back().Params.w = float(slot);
                    ++end;
                }
                {
                    for (uint32_t i = 0; i < used; ++i)
                        textures[i]->Bind(i + 2);
                }
                if(transparent && !picking) RenderCommand::GetRendererAPI().SetAdditive(first->Additive);
                UploadInstances();
                const bool cull = shadow ? first->Cull : first->MainCull;
                RenderCommand::SetCullFaces(cull);
                RenderCommand::SetFrontClockwise(clockwise != (cull && first->Mirrored));
                const auto indices = first->Geometry->GetIndexCount(first->Lod);
                const bool skinned = first->Skin != nullptr;
                (shadow ? s.Stats.ShadowTriangles : s.Stats.MainTriangles) += uint64_t(indices / 3) * (end - begin);
                if (useCustomShader) {
                    try {
                        RenderCommand::DrawIndexedInstanced(first->Geometry->GetInstancedArray(s.InstanceBuffer, first->Lod, skinned),
                                                            indices, static_cast<uint32_t>(end - begin));
                    } catch (const GpuExecutionError&) { throw; }
                    catch (const std::exception& ex) {
                        static std::unordered_set<const Shader*> s_WarnedCustomShaders;
                        if (s_WarnedCustomShaders.insert(first->Material->CustomShader.get()).second)
                            TC_Core_Warn("Custom 3D shader draw failed ('{}'); falling back to built-in 3D shader", ex.what());
                        fallbackShader->Bind();
                        RenderCommand::DrawIndexedInstanced(first->Geometry->GetInstancedArray(s.InstanceBuffer, first->Lod, skinned),
                                                            indices, static_cast<uint32_t>(end - begin));
                    }
                } else {
                    RenderCommand::DrawIndexedInstanced(first->Geometry->GetInstancedArray(s.InstanceBuffer, first->Lod, skinned),
                                                        indices, static_cast<uint32_t>(end - begin));
                }
                ++s.Stats.DrawCalls;
                if (shadow)
                    ++s.Stats.ShadowDrawCalls;
                else
                    ++s.Stats.MainDrawCalls;
                if (end - begin > 1)
                    ++s.Stats.InstancedBatches;
                begin = end;
            }
            RenderCommand::GetRendererAPI().SetAdditive(false);
            RenderCommand::SetCullFaces(false);
        }
    } // namespace
    void Renderer3D::Init()
    {
        if (s.Lit)
            return;
        constexpr uint32_t reservedTextureSlots = 3; // Shadow map, environment panorama, and bone palette texture.
        const auto capabilities=RHI::RenderDevice::Get().Capabilities();
        const uint32_t maxTextureSlots=capabilities.MaxTextureSlots;
        if (maxTextureSlots <= reservedTextureSlots)
            throw std::runtime_error("Renderer3D requires at least 4 texture slots for shadow, environment, skinning and albedo");
        // Spot shadows currently share this gate: the TC_SPOT_SHADOWS define and the
        // u_SpotMap binding are emitted only inside the bakedIBL branch below, so a
        // device without float render targets or with fewer than 11 texture slots
        // silently loses spot shadows while Light3D still exposes CastShadows.
        // Decoupling them requires reworking the hardcoded +2/+3/+4/+5 binding
        // offsets used at Init, and in the draw paths around SetInt("u_SpotMap", ...).
        bool bakedIBL = capabilities.FloatRenderTargets && maxTextureSlots >= 11;
#ifdef __EMSCRIPTEN__
        bakedIBL = false;
#endif
        const bool grid = bakedIBL && maxTextureSlots >= 14;
        s.AlbedoSlots = std::min(16u, maxTextureSlots - (grid ? 10u : bakedIBL ? 7u : reservedTextureSlots));
        s.BoneTexSlot = s.AlbedoSlots + (bakedIBL ? 6u : 2u);
        auto state = RenderCommand::CaptureState();
        const std::string header = "#version 450 core\n";
        std::string iblBindings;
        if (bakedIBL) {
            iblBindings = "#define TC_BAKED_IBL\n";
            const char* names[] = {"u_Irradiance","u_Prefilter","u_Brdf"};
            for (uint32_t i=0;i<3;++i)
                iblBindings += "layout(binding=" + std::to_string(s.AlbedoSlots+2+i)
                    + ") uniform sampler2D " + names[i] + ";\n";
            iblBindings+="#define TC_SPOT_SHADOWS\nlayout(binding="+std::to_string(s.AlbedoSlots+5)+") uniform sampler2D u_SpotMap;\n";
            s.IBL.Bake=Shader::Create("TomCat.Renderer3D.BakeIBL", header + R"GLSL(
layout(location=0) out vec2 uv;
void main(){ uv=vec2(float((gl_VertexIndex<<1)&2),float(gl_VertexIndex&2)); gl_Position=vec4(uv*2.0-1.0,0,1); }
)GLSL", header + Blocks + EnvironmentFunctions + BakeIBL);
        }
        if (grid) {
            s.GridSlot = s.BoneTexSlot + 1;
            iblBindings += "#define TC_LIGHT_GRID\nlayout(binding=" + std::to_string(s.GridSlot) + ") uniform sampler2D u_LightGrid;\n";
            iblBindings += "layout(binding=" + std::to_string(s.GridSlot+1) + ") uniform sampler2D u_AO;\n";
            iblBindings += "layout(binding=" + std::to_string(s.GridSlot+2) + ") uniform sampler2D u_Reflection;\n";
        }
        const std::string skinFunctions = SkinFunctions(s.BoneTexSlot);
        const std::string meshFragment=header+Blocks+MaterialBlock+EnvironmentFunctions+iblBindings+AlbedoSampler(s.AlbedoSlots)+LitFragment;
        const std::string meshFragmentColorOnly=header+"#define TC_COLOR_ONLY\n"+Blocks+MaterialBlock+EnvironmentFunctions+iblBindings+AlbedoSampler(s.AlbedoSlots)+LitFragment;
        const auto meshVertex=Blocks+MaterialBlock+skinFunctions+MeshVertex;
        const auto skinned=header+"#define TC_SKINNED\n";
        s.Lit=Shader::Create("TomCat.Renderer3D.PBR",header+meshVertex,meshFragment);
        s.LitColorOnly=Shader::Create("TomCat.Renderer3D.PBRColorOnly",header+meshVertex,meshFragmentColorOnly);
        s.SkinnedLit=Shader::Create("TomCat.Renderer3D.SkinnedLit",skinned+meshVertex,meshFragment);
        s.SkinnedLitColorOnly=Shader::Create("TomCat.Renderer3D.SkinnedLitColorOnly",skinned+meshVertex,meshFragmentColorOnly);
        const auto depthVertex=Blocks+MaterialBlock+skinFunctions+R"GLSL(
 layout(location=0) in vec3 a_Position;
 layout(location=4) in mat4 a_Model;
 layout(location=2) in vec2 a_UV; layout(location=8) in vec4 a_Color; layout(location=9) in vec4 a_Params;
 layout(location=11) in ivec4 a_Entity;
 layout(location=0) out vec2 v_UV; layout(location=1) flat out vec2 v_Mask; layout(location=2) flat out int v_MatIdx;
 void main(){
  int matIdx=a_Entity.y>=0 ? clamp(a_Entity.y>>8,0,63) : 0;
  vec4 uvso=u_Materials[matIdx].UVScaleOffset;
#ifdef TC_SKINNED
  vec2 atlasOffset=vec2(0.0);
  mat4 def=deformation(a_Entity.z);
#else
  vec2 atlasOffset=vec2(a_Entity.zw);
  mat4 def=deformation(0);
#endif
  v_UV=(a_UV+atlasOffset)*uvso.xy+uvso.zw;
  v_Mask=vec2(a_Color.a,a_Params.w);
  v_MatIdx=matIdx;
  gl_Position=u_ShadowVP*a_Model*def*vec4(a_Position,1);
 }
 )GLSL";
        const auto depthFragment=header + MaterialBlock + AlbedoSampler(s.AlbedoSlots) + R"GLSL(
 layout(location=0) in vec2 v_UV; layout(location=1) flat in vec2 v_Mask; layout(location=2) flat in int v_MatIdx;
 void main(){
  vec4 mp=u_Materials[v_MatIdx].MaterialParams;
  if(mp.z==1.0){
   float alpha=v_Mask.x;if(v_Mask.y>=0.0)alpha*=sampleAlbedo(int(v_Mask.y),v_UV,dFdx(v_UV),dFdy(v_UV)).a;
   if(alpha<mp.y) discard;
  }
 }
 )GLSL";
        s.Depth=Shader::Create("TomCat.Renderer3D.Shadow",header+depthVertex,depthFragment);
        s.SkinnedDepth=Shader::Create("TomCat.Renderer3D.SkinnedDepth",skinned+depthVertex,depthFragment);

        s.Sky = Shader::Create("TomCat.Renderer3D.Sky", header + R"GLSL(
 layout(location=0) out vec2 v_NDC;
 void main(){ vec2 p=vec2(float((gl_VertexIndex<<1)&2),float(gl_VertexIndex&2));
 v_NDC=p*2.0-1.0;gl_Position=vec4(v_NDC,1,1); }
 )GLSL",
                               header + Blocks + EnvironmentFunctions + R"GLSL(
 layout(location=0) in vec2 v_NDC;
 layout(location=0) out vec4 color; layout(location=1) out int entity;
 void main(){vec4 a=u_InverseVP*vec4(v_NDC,-1,1), b=u_InverseVP*vec4(v_NDC,1,1);
 vec3 d=normalize(b.xyz/b.w-a.xyz/a.w);color=vec4(displayColor(environment(d)),1);entity=-1;}
 )GLSL");
        s.BoneTexture = CreateBonePaletteTexture(1);
        s.BoneTexRows = 1;
        s.BoneTexture->Bind(s.BoneTexSlot);
        s.SkinnedLit->Bind();
        s.SkinnedLit->SetInt("u_BoneTex", static_cast<int>(s.BoneTexSlot));
        s.SkinnedLitColorOnly->Bind();
        s.SkinnedLitColorOnly->SetInt("u_BoneTex", static_cast<int>(s.BoneTexSlot));
        s.SkinnedDepth->Bind();
        s.SkinnedDepth->SetInt("u_BoneTex", static_cast<int>(s.BoneTexSlot));
        std::array<int, 16> initSlots{};
        std::iota(initSlots.begin(), initSlots.end(), 2);
        for (const Ref<Shader>& litShader : { s.Lit, s.LitColorOnly, s.SkinnedLit, s.SkinnedLitColorOnly }) {
            litShader->Bind();
            litShader->SetInt("u_Panorama", 1);
            litShader->SetInt("u_ShadowMap", 0);
            if (grid) {
                litShader->SetInt("u_LightGrid",s.GridSlot);
                litShader->SetInt("u_AO",s.GridSlot+1);
                litShader->SetInt("u_Reflection",s.GridSlot+2);
            }
            litShader->SetIntArray("u_Albedos", initSlots.data(), s.AlbedoSlots);
            if (bakedIBL) {
                const auto slot = s.AlbedoSlots + 2;
                litShader->SetInt("u_Irradiance", slot);
                litShader->SetInt("u_Prefilter", slot + 1);
                litShader->SetInt("u_Brdf", slot + 2);
                litShader->SetInt("u_SpotMap", s.AlbedoSlots + 5);
            }
        }
        s.MaterialUBO=UniformBuffer::Create(sizeof(MaterialTable),3);
        s.CameraUBO = UniformBuffer::Create(sizeof(CameraData), 0);
        s.LightingUBO = UniformBuffer::Create(sizeof(LightingData), 2);
        s.SkyArray = VertexArray::Create();
        s.SkyArray->Bind();
        uint32_t indices[] = {0, 1, 2};
        s.SkyArray->SetIndexBuffer(IndexBuffer::Create(indices, 3));
        s.WhiteTexture = Texture2D::Create(1, 1);
        const uint32_t white = 0xffffffff;
        s.WhiteTexture->SetData(&white, sizeof(white));
        FramebufferSpecification shadow;
        shadow.Width = shadow.Height = ShadowSize;
        shadow.Attachments = {FramebufferTextureFormat::DEPTH32F};
        s.ShadowTarget = Framebuffer::Create(shadow);
        if(bakedIBL) {
            shadow.Height=ShadowSize/2;
            s.SpotTarget=Framebuffer::Create(shadow);
        }
    }
    namespace {
        void ReleaseGrid() {
            s.LightGrid.reset();
            s.GridCompute.reset();
            s.GridRows=0;
            s.GridChecked=false;
            // Discard the large CPU fallback table when switching to compatibility.
            if (!s.GridData.empty()) std::vector<glm::vec4>().swap(s.GridData);
            if (!s.GridCoverage.empty()) std::vector<int>().swap(s.GridCoverage);
        }
    }
    void Renderer3D::Shutdown()
    {
        Mesh::ClearSharedPrimitives();
        s = {};
    }
    void Renderer3D::BeginScene(const RenderCameraView &view)
    {
        Begin(view.ViewProjection, view.Position);
    }
    void Renderer3D::BeginScene(const Camera &camera, const glm::mat4 &transform)
    {
        Begin(camera.GetProjection() * glm::inverse(transform), glm::vec3(transform[3]));
    }
    void Renderer3D::SetLighting(const std::vector<Light> &lights, const Environment &environment)
    {
        s.Lights = lights;
        s.Environment = environment;
    }
    glm::vec3 Renderer3D::GetCameraPosition() { return s.Camera.Position; }
    const glm::mat4& Renderer3D::GetViewProjection() { return s.Camera.VP; }

    std::vector<glm::mat4> Renderer3D::GetShadowViewProjections()
    {
        std::vector<glm::mat4> projections;
        bool directional=false;
        int spots=0;
        for(size_t i=0;i<std::min(s.Lights.size(),LightLimit());++i) {
            const auto& light=s.Lights[i];
            if(!light.CastShadows || light.Intensity<=0) continue;
            if(light.Type==0 && !directional) directional=true;
            else if(light.Type==2 && s.SpotTarget && spots<2) ++spots;
            else continue;
            auto views=BuildShadowViews(light);
            projections.insert(projections.end(),views.Matrices.begin(),views.Matrices.end());
        }
        return projections;
    }
    std::vector<glm::mat4> Renderer3D::GetActiveShadowViewProjections()
    {
        if (!s.ShadowScopeActive || !s.GpuCache)
            return GetShadowViewProjections();
        std::vector<glm::mat4> projections;
        bool directional = false;
        int spots = 0;
        const auto& cache = s.GpuCache->ShadowCache;
        for (size_t i = 0; i < std::min(s.Lights.size(), LightLimit()); ++i) {
            const auto& light = s.Lights[i];
            if (!light.CastShadows || light.Intensity <= 0) continue;
            if (light.Type == 0 && !directional) {
                directional = true;
                auto views = BuildShadowViews(light);
                if (views.Matrices.size() == 4) {
                    for (int c = 0; c < 4; ++c) {
                        if (!IsShadowTileHit(cache.Cascades[c], s.LastCascadeAtlasOwner, light.EntityID, views.Matrices[c]))
                            projections.push_back(views.Matrices[c]);
                    }
                }
            } else if (light.Type == 2 && s.SpotTarget && spots < 2) {
                const int spotIdx = spots++;
                auto views = BuildShadowViews(light);
                if (!views.Matrices.empty()) {
                    if (!IsShadowTileHit(cache.Spots[spotIdx], s.LastSpotAtlasOwner, light.EntityID, views.Matrices.front()))
                        projections.push_back(views.Matrices.front());
                }
            }
        }
        return projections;
    }
    void Renderer3D::SetGpuSceneCache(GpuSceneCache* cache) { s.GpuCache = cache; }
    void Renderer3D::SetShadowCacheScope(uint64_t sceneToken, bool editorView, bool globalDirty,
        std::span<const RenderBounds> dirtyBounds)
    {
        s.ShadowScopeActive = true;
        s.ShadowSceneToken = sceneToken;
        s.ShadowEditorView = editorView;
        s.ShadowGlobalDirty = globalDirty;
        s.ShadowDirtyBounds.assign(dirtyBounds.begin(), dirtyBounds.end());
    }
    void Renderer3D::SetGpuSceneThreshold(uint32_t enterCount, uint32_t exitCount)
    {
        s.GpuEnterThreshold = std::max(1u, enterCount);
        s.GpuExitThreshold = std::min(s.GpuEnterThreshold, exitCount);
    }
    void Renderer3D::GetGpuSceneThreshold(uint32_t& enterCount, uint32_t& exitCount)
    {
        enterCount = s.GpuEnterThreshold;
        exitCount = s.GpuExitThreshold;
    }
    bool Renderer3D::SubmitPersistentGpuScene(GpuSceneCache& cache)
    {
        if (!cache.PersistentReady || !cache.Stream || cache.Objects.empty())
            return false;
        s.GpuCache = &cache;
        s.PersistentGpu = &cache;
        s.PersistentGpuSubmitted = true;
        s.Stats.SubmittedSubmeshes += static_cast<uint32_t>(cache.Objects.size());
        if (cache.FrameUploadCount > 0) {
            s.Stats.GpuObjectUpdates += cache.FrameUploadCount;
            s.Stats.GpuUploadBytes += uint64_t(cache.FrameUploadCount) * sizeof(GpuObject);
            cache.FrameUploadCount = 0;
        }
        return true;
    }
    uint32_t Renderer3D::GetAlbedoSlotLimit()
    {
        if (!s.AlbedoSlots)
            Init();
        return s.AlbedoSlots;
    }
    void Renderer3D::SetSurface(const Surface &surface)
    {
        s.Surface = surface;
    }
    void Renderer3D::EndScene()
    {
        Flush();
    }
    void Renderer3D::Flush()
    {
        const auto flushStarted = Clock::now();
        s.Stats.CpuSubmitMs += std::chrono::duration<float, std::milli>(flushStarted - s.SubmitStarted).count();
        s.SubmitStarted = flushStarted;
        const bool hasGeometry = !s.Queue.empty() || s.PersistentGpuSubmitted;
        if (!hasGeometry || s.Environment.Quality<2) {
            for (auto& effect : s.Effects) {
                effect.Release();
                effect.FailedSize={};
            }
        }
        if (!hasGeometry || s.Environment.Quality<=0) ReleaseGrid();
        if (!hasGeometry && !s.Environment.ShowSky) {
            if (s.ShadowScopeActive && s.GpuCache && (s.ShadowGlobalDirty || !s.ShadowDirtyBounds.empty()))
                s.GpuCache->ShadowCache = ShadowCacheState{};
            return;
        }
        // RenderState can save non-owning bindings. Keep the old grid alive
        // through state restoration, including allocation failures on resize.
        const auto previousGrid = s.LightGrid;
        auto state = RenderCommand::CaptureState();
        Init();
        RenderCommand::SetDepthTest(true);
        RenderCommand::SetDepthLessEqual(false);
        RenderCommand::SetDepthWrite(true);
        RenderCommand::SetCullFaces(false);
        RenderCommand::SetBlending(false);
        s.Lighting = {};
        auto &b = s.Lighting;
        const auto &env = s.Environment;
        b.Sky = glm::vec4(env.SkyColor, env.Intensity);
        b.Ground = glm::vec4(env.GroundColor, env.AmbientIntensity);
        b.Environment = {glm::radians(env.Rotation), env.Exposure, env.Panorama ? 1.0f : 0.0f, 0};
        b.Counts.y=state->BindHdrSource(0,1)?1:0;
        b.Counts.x = static_cast<int>(std::min(s.Lights.size(), size_t(MaxLights)));
        const int requested = int(std::min(s.Lights.size(), LightLimit()));
        s.Stats.LightTiles = s.Stats.OverflowTiles = s.Stats.LightGridBytes = 0;
        s.Stats.LightGridMs = 0;
        bool tiled = false;
        if (hasGeometry && env.Quality > 0) {
            try { tiled = BuildLightGrid(RenderCommand::GetRendererAPI().GetViewportSize(), requested); }
            catch (const GpuExecutionError&) { throw; }
            catch (const std::exception& ex) { TC_Core_Warn("Light grid unavailable: {0}",ex.what()); }
        }
        if (!tiled && s.LightGrid) ReleaseGrid();
        const int submitted = tiled ? requested : b.Counts.x;
        s.Stats.SubmittedLights = submitted;
        s.Stats.DroppedLights = uint32_t(s.Lights.size() - submitted);
        s.Stats.EffectiveQuality = tiled ? 1 : 0;
        s.Stats.QualityReason = tiled ? "Forward+ (CPU tiles)" : env.Quality > 0 ? "Light table unavailable" : "Compatibility";
        int shadow = -1, spotCount=0;
        for (int i = 0; i < submitted; i++)
        {
            const auto &l = s.Lights[i];
            GPULight g{};
            glm::vec3 direction = glm::length(l.Direction) > 1e-6f ? glm::normalize(l.Direction) : glm::vec3(0, -1, 0);
            g.PositionType = glm::vec4(l.Position, float(l.Type));
            g.DirectionRange = glm::vec4(direction, std::max(l.Range, 0.01f));
            g.ColorIntensity = glm::vec4(l.Color, std::max(l.Intensity, 0.0f));
            float outer = glm::clamp(l.OuterAngle, 0.1f, 89.0f), inner = glm::clamp(l.InnerAngle, 0.0f, outer - 0.01f);
            g.Cone = {cos(glm::radians(inner)), cos(glm::radians(outer)), std::max(0.f,l.ShadowBias), 0};
            if (i < MaxLights) b.Lights[i] = g;
            if (tiled) {
                auto* dst = &s.GridData[1+4*i];
                dst[0]=g.PositionType; dst[1]=g.DirectionRange; dst[2]=g.ColorIntensity; dst[3]=g.Cone;
            }
            if (shadow < 0 && l.Type == 0 && l.CastShadows && l.Intensity > 0)
            {
                auto views=BuildShadowViews(l);
                if(views.Matrices.size()!=4) continue;
                shadow = i;
                std::copy(views.Matrices.begin(),views.Matrices.end(),b.Cascades);
                b.Splits=views.Splits; b.ViewDepth=views.Depth;
                b.Shadow = {1, std::max(l.ShadowBias, 0.0f), 1.0f / ShadowSize, float(i)};
            } else if(s.SpotTarget && spotCount<2 && l.Type==2 && l.CastShadows && l.Intensity>0) {
                b.Spots[spotCount]=BuildShadowViews(l).Matrices.front();
                b.SpotIndices[spotCount++]=i;
            }
        }
        s.CameraUBO->SetData(&s.Camera, sizeof(s.Camera));
        if (tiled) UploadLightGrid();
        if (hasGeometry) UpdateIBL();
        s.LightingUBO->SetData(&b, sizeof(b));
        MaterialTable defaults{};
        s.MaterialUBO->SetData(&defaults, sizeof(defaults));
        if (s.PersistentGpuSubmitted && s.PersistentGpu && s.PersistentGpu->PersistentReady) {
            s.GpuReady = true;
            s.GpuCount = s.PersistentGpu->Objects.size();
        } else {
            s.GpuReady = PrepareGpuScene();
        }
        if (s.ShadowScopeActive && s.GpuCache) {
            if (shadow < 0) {
                for (auto& c : s.GpuCache->ShadowCache.Cascades) c = {};
            }
            for (int k = spotCount; k < 2; ++k)
                s.GpuCache->ShadowCache.Spots[k] = {};
        }
        if (hasGeometry)
            PrepareBonePaletteForFlush();
        if ((shadow >= 0 || spotCount) && hasGeometry)
        {
            auto drawAtlas=[&](const Ref<Framebuffer>& target, const glm::mat4* matrices, int count,
                               ShadowTileCacheEntry* cacheEntries, uint64_t& atlasOwner, const uint64_t* lightIDs) {
                const bool useCache = s.ShadowScopeActive && s.GpuCache != nullptr && cacheEntries != nullptr;
                bool needRedraw[4]{};
                int redrawCount = 0;
                for (int j = 0; j < count; ++j) {
                    if (useCache && IsShadowTileHit(cacheEntries[j], atlasOwner, lightIDs[j], matrices[j])) {
                        ++s.Stats.ShadowTilesCached;
                        needRedraw[j] = false;
                    } else {
                        needRedraw[j] = true;
                        ++redrawCount;
                    }
                }
                if (!useCache)
                    atlasOwner = 0;
                if (redrawCount == 0)
                    return;

                s.Depth->Bind();
                std::array<int,16> slots{};std::iota(slots.begin(),slots.end(),2);
                s.Depth->SetIntArray("u_Albedos",slots.data(),s.AlbedoSlots);
                for(uint32_t i=0;i<s.AlbedoSlots;++i)s.WhiteTexture->Bind(i+2);

                target->Bind();
                const bool clearWhole = !useCache || redrawCount == count;
                if (clearWhole)
                    target->ClearDepth();
                {
                    DrawGroup group;
                    for(int j=0;j<count;++j) {
                        if (!needRedraw[j])
                            continue;
                        constexpr uint32_t size = ShadowSize / 2;
                        const uint32_t tx = static_cast<uint32_t>((j % 2) * size);
                        const uint32_t ty = static_cast<uint32_t>((j / 2) * size);
                        if (!clearWhole)
                            target->ClearDepthRect(tx, ty, size, size);
                        RenderCommand::SetViewport(tx, ty, size, size);
                        b.ShadowVP=matrices[j];
                        s.LightingUBO->SetData(&b,sizeof(b));
                        DrawPass(b.ShadowVP,true);
                        ++s.Stats.ShadowTilesRedrawn;
                        if (useCache) {
                            cacheEntries[j].LightEntityID = lightIDs[j];
                            cacheEntries[j].EditorView = s.ShadowEditorView;
                            cacheEntries[j].VP = matrices[j];
                            cacheEntries[j].Valid = true;
                        }
                    }
                }
                if (useCache)
                    atlasOwner = s.ShadowSceneToken;
            };
            if(shadow>=0) {
                const uint64_t dirID = s.Lights[shadow].EntityID;
                const uint64_t dirIDs[4] = {dirID, dirID, dirID, dirID};
                drawAtlas(s.ShadowTarget, b.Cascades, 4,
                          s.GpuCache ? s.GpuCache->ShadowCache.Cascades : nullptr,
                          s.LastCascadeAtlasOwner, dirIDs);
            }
            if(spotCount) {
                uint64_t spotIDs[2]{};
                for (int k = 0; k < spotCount; ++k)
                    spotIDs[k] = s.Lights[b.SpotIndices[k]].EntityID;
                drawAtlas(s.SpotTarget, b.Spots, spotCount,
                          s.GpuCache ? s.GpuCache->ShadowCache.Spots : nullptr,
                          s.LastSpotAtlasOwner, spotIDs);
            }
        }
        state->RestoreTarget();
        {
            auto bindMain = [&]() {
            s.Lit->Bind();
            BindEnvironment(s.Lit);
            if (s.IBL.Source) {
                const auto slot = s.AlbedoSlots + 2;
                s.IBL.Irradiance->BindColorAttachment(slot);
                s.IBL.Prefilter->BindColorAttachment(slot+1);
                s.IBL.Brdf->BindColorAttachment(slot+2);
                s.Lit->SetInt("u_Irradiance",slot);
                s.Lit->SetInt("u_Prefilter",slot+1);
                s.Lit->SetInt("u_Brdf",slot+2);
            }
            std::array<int, 16> slots{};
            std::iota(slots.begin(), slots.end(), 2);
            s.Lit->SetIntArray("u_Albedos", slots.data(), s.AlbedoSlots);
            s.Lit->SetInt("u_ShadowMap", 0);
            s.ShadowTarget->BindDepthAttachment(0);
            if(s.SpotTarget) {
                s.SpotTarget->BindDepthAttachment(s.AlbedoSlots+5);
                s.Lit->SetInt("u_SpotMap",s.AlbedoSlots+5);
            }
            if (s.GridSlot) {
                (tiled ? s.LightGrid : s.WhiteTexture)->Bind(s.GridSlot);
                s.WhiteTexture->Bind(s.GridSlot+1);
                s.WhiteTexture->Bind(s.GridSlot+2);
            }
            };
            bindMain();
            { DrawGroup mainPass; DrawPass(s.Camera.VP, false); }
            if (env.ShowSky)
            {
                RenderCommand::SetDepthLessEqual(true);
                RenderCommand::SetDepthWrite(false);
                s.Sky->Bind();
                BindEnvironment(s.Sky);
                RenderCommand::DrawIndexed(s.SkyArray, 3);
                s.Stats.DrawCalls++;
                RenderCommand::SetDepthLessEqual(false);
                RenderCommand::SetDepthWrite(true);
            }
            // Freeze opaque color and depth before transparent draws. Reuse the PBR
            // material shader for composition so only indirect lighting is replaced.
            const bool ultra = env.Quality >= 3;
            auto& effects = s.Effects[ultra];
            s.Effects[!ultra].Release();
            const auto size=RenderCommand::GetRendererAPI().GetViewportSize();
            const bool wantsScreen=tiled && b.Counts.y && env.Quality>=2 && hasGeometry;
            if (wantsScreen && effects.CanRun(size,ultra,env.AOStrength>0)) {
                bool complete = false;
                try {
                    effects.Evaluate(*state,ultra,env.AOStrength>0);
                    effects.FailedSize={};
                    complete = true;
                } catch (const GpuExecutionError&) { throw; }
                catch (const std::exception& ex) {
                    effects.FailedSize=size;
                    effects.FailedAO=env.AOStrength>0;
                    TC_Core_Warn("Screen lighting unavailable: {0}",ex.what());
                    effects.Release();
                    s.Stats.QualityReason = "Screen pass unavailable";
                }
                state->RestoreTarget();
                bindMain();
                if (complete) {
                    s.Stats.EffectiveQuality = ultra ? 3 : 2;
                    s.Stats.QualityReason = ultra ? "Forward+ / full resolution" : "Forward+ / half resolution";
                    auto ao = env.DebugView==2 ? effects.Normals : env.DebugView==3 ? effects.Depth[2] :
                        env.DebugView==4 ? effects.Raw : effects.Filtered;
                    if (ao) ao->BindColorAttachment(s.GridSlot+1);
                    effects.Reflection->BindColorAttachment(s.GridSlot+2);
                    b.Environment.w = .001f + std::max(0.f,env.AOStrength);
                    s.LightingUBO->SetData(&b,sizeof(b));
                    RenderCommand::SetDepthTest(true);
                    RenderCommand::SetDepthLessEqual(true);
                    RenderCommand::SetDepthWrite(false);
                    { DrawGroup composition; DrawPass(s.Camera.VP,false); }
                    RenderCommand::SetDepthLessEqual(false);
                    RenderCommand::SetDepthWrite(true);
                    b.Environment.w = 0;
                    s.LightingUBO->SetData(&b,sizeof(b));
                }
            } else {
                effects.Release();
                if (wantsScreen) s.Stats.QualityReason="Screen target budget or previous allocation failure";
                if (env.Quality>=2 && tiled && !b.Counts.y) s.Stats.QualityReason="HDR depth unavailable";
            }
            if(s.HasTransparent) {
                RenderCommand::SetDepthWrite(false);RenderCommand::SetBlending(true);
                state->SelectOutputs(true,false);
                DrawPass(s.Camera.VP,false,true);
                state->SelectOutputs(false,true);
                RenderCommand::SetBlending(false);
                DrawPass(s.Camera.VP,false,true,true);
            }
        }
        if(b.Counts.y) {
            state->RestoreTarget();
            PostProcessPipeline::Stylized3DSettings stylized{};
            stylized.CameraPosition = glm::vec3(s.Camera.Position);
            stylized.FogEnabled = env.FogEnabled;
            stylized.FogColor = env.FogColor;
            stylized.FogStart = env.FogStart;
            stylized.FogEnd = env.FogEnd;
            stylized.OutlineEnabled = env.OutlineEnabled;
            stylized.OutlineColor = env.OutlineColor;
            stylized.OutlineThickness = env.OutlineThickness;
            stylized.OutlineDepthSensitivity = env.OutlineDepthSensitivity;
            stylized.OutlineNormalSensitivity = env.OutlineNormalSensitivity;
            PostProcessPipeline::Get().Apply3D(*state,s.Camera.VP,s.Camera.InverseVP,env.Exposure,env.Saturation,env.BloomStrength,s.Stats.EffectiveQuality>=2 ? 0.f : env.AOStrength,stylized);
        }
        state.reset();
        s.Stats.CpuFlushMs += std::chrono::duration<float, std::milli>(Clock::now() - flushStarted).count();
        s.SubmitStarted = Clock::now();
        s.Queue.clear();
    }
    void Renderer3D::DrawMesh(const Ref<Mesh> &mesh, const glm::mat4 &transform, const Ref<Texture2D> &texture,
                              const glm::vec4 &color, bool useTexture, int entityID)
    {
        if (!mesh || !mesh->GetVertexArray())
            return;
        Submission item;
        item.Geometry = mesh;
        item.Material=s.Surface.Material;
        item.Skin=mesh->HasSkin()?s.Surface.Skin:nullptr;
        item.Particle=s.Surface.Particle; item.Additive=s.Surface.Additive || (s.Surface.Material && s.Surface.Material->Additive);
        const auto* material=item.Material.get();
        s.HasMaterial|=material!=nullptr || bool(item.Skin);
        s.HasTransparent|=item.Additive || (material && material->Mode==RenderMode3D::Transparent);
        item.Texture = material && material->Albedo ? material->Albedo : (useTexture ? texture : nullptr);
        item.Cast = s.Surface.CastShadows && !item.Additive && (!material || material->Mode!=RenderMode3D::Transparent);
        item.Cull = (material ? !material->DoubleSided : mesh->IsClosedPrimitive()) && !s.Surface.DoubleSided;
        item.Mirrored = item.Cull && glm::determinant(glm::mat3(transform)) < 0;
        glm::vec3 lo, hi;
        if (mesh->GetBounds(lo, hi)) {
            const glm::vec3 padding(std::max(0.f,s.Surface.BoundsPadding));
            item.Bounds=RenderBounds::Transform(lo-padding,hi+padding,transform);
        }
        // Preserve interior views in existing scenes when the camera enters a closed primitive.
        item.MainCull = item.Cull && item.Bounds.Valid && glm::any(glm::greaterThan(
            glm::abs(glm::vec3(s.Camera.Position) - item.Bounds.Center), item.Bounds.Extent));
        const auto clip = s.Camera.VP * glm::vec4(item.Particle ? s.Surface.EmitterOrigin : item.Bounds.Center, 1);
        const float depth = clip.w > 0 ? clip.z / clip.w : -1;
        item.SortDepth=std::isfinite(depth)?depth:0.f;
        item.Depth = std::isfinite(depth) ? uint16_t((glm::clamp(depth, -1.f, 1.f) + 1.f) * 32767.f) : 0;
        ++s.Stats.SubmittedSubmeshes;
        auto &m = item.Instance;
        m.Model = transform;
        m.Color = material ? color*material->BaseColor : color;
        m.Params = {s.Surface.Metallic, s.Surface.Roughness, s.Surface.AmbientOcclusion, item.Texture ? 1.0f : 0.0f};
        if(material) {m.Params.x=material->Metallic;m.Params.y=material->Roughness;m.Params.z=material->AO;}
        const bool doubleSided = s.Surface.DoubleSided || (material && material->DoubleSided);
        m.Emission = glm::vec4(material?material->Emission:s.Surface.Emission, doubleSided ? 1.f : 0.f);
        const int shadingBits = material ? ((static_cast<int>(material->Shading) & 3) << 1) : 0;
        const int toonBits = material ? ((glm::clamp(material->ToonSteps, 2, 8) & 15) << 3) : (3 << 3);
        m.Entity = {entityID, item.Particle ? -1 : ((s.Surface.ReceiveShadows ? 1 : 0) | shadingBits | toonBits), s.Surface.AtlasCell.x,s.Surface.AtlasCell.y};
        if (item.Skin && item.Cast) {
            if (item.Bounds.Valid) s.SkinnedShadowBounds.push_back(item.Bounds);
            else s.HasUnboundedSkinnedShadow = true;
        }
        s.Queue.push_back(std::move(item));
    }
    void Renderer3D::DrawModel(const Ref<Model> &model, const glm::mat4 &transform, int entityID, const glm::vec4 &tint,
                               const Ref<Texture2D> &texture)
    {
        if (!model) return;
        const auto previous = s.Surface.Material;
        for (const auto &part : model->GetSubmeshes()) {
            s.Surface.Material = previous ? previous : part.Material;
            DrawMesh(part.Mesh, transform, texture ? texture : part.DiffuseTexture, part.DiffuseColor * tint,
                     texture || part.UseTexture, entityID);
        }
        s.Surface.Material = previous;
    }
    void Renderer3D::ResetStats(uint32_t view)
    {
        CollectGpuCounts(false);
        // Retire the closing window. Its readbacks own their result buffers, so
        // they stay valid while they are polled in later frames.
        if (!s.PendingCounts.empty()) {
            constexpr size_t kMaxInFlightWindows = 8;
            if (s.InFlightCountWindows.size() >= kMaxInFlightWindows)
                s.InFlightCountWindows.erase(s.InFlightCountWindows.begin());
            s.InFlightCountWindows.push_back(
                {s.StatsWindow, s.StatsView, s.CurrentGpuCounts, std::move(s.PendingCounts)});
        } else if (s.StatsWindowHasGpuCounts) {
            auto &completed = s.CompletedGpuCounts[s.StatsView];
            completed = {s.StatsWindow, s.CurrentGpuCounts};
        }
        s.PendingCounts.clear();
        s.CurrentGpuCounts = {};
        s.StatsWindowHasGpuCounts = false;
        s.Stats = {};
        s.StatsView = view;
        ++s.StatsWindow;
    }
    Renderer3D::Statistics Renderer3D::GetStats()
    {
        CollectGpuCounts(false);
        Statistics stats = s.Stats;
        stats.StatsWindow = s.StatsWindow;
        stats.StatsView = s.StatsView;
        if (s.PendingCounts.empty()) {
            AddGpuCounts(stats, s.CurrentGpuCounts);
            stats.GpuCountsWindow = s.StatsWindowHasGpuCounts ? s.StatsWindow : 0;
            return stats;
        }
        // This window's GPU counts are still in flight: report the newest window
        // of the same view whose counts all completed, and say which window it was.
        stats.GpuCountsPending = true;
        if (const auto found = s.CompletedGpuCounts.find(s.StatsView); found != s.CompletedGpuCounts.end()) {
            AddGpuCounts(stats, found->second.Totals);
            stats.GpuCountsWindow = found->second.Window;
        }
        return stats;
    }
    Renderer3D::Statistics Renderer3D::GetStatsBlocking()
    {
        CollectGpuCounts(true);
        Statistics stats = s.Stats;
        AddGpuCounts(stats, s.CurrentGpuCounts);
        stats.StatsWindow = s.StatsWindow;
        stats.StatsView = s.StatsView;
        stats.GpuCountsWindow = s.StatsWindowHasGpuCounts ? s.StatsWindow : 0;
        return stats;
    }
} // namespace TomCat
