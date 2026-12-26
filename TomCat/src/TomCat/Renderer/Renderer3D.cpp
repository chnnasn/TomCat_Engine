#include "tcpch.h"
#include "TomCat/Gameplay/VfxGraph.h"
#include "TomCat/Renderer/GpuExecutionError.h"
#include "TomCat/Renderer/ScreenLightingBudget.h"
#include "TomCat/Renderer/RenderGraph.h"
#include "TomCat/Renderer/AdvancedRendering.h"
#include "TomCat/Module/ModuleSystem.h"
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
#include "TomCat/Renderer/ParticleStream.h"
#include "TomCat/Renderer/LightGrid.h"
#include "TomCat/Debug/FrameProfiler.h"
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
        struct alignas(16) GpuGIData
        {
            glm::vec4 LightmapSO{ 1.0f, 1.0f, 0.0f, 0.0f };
            glm::vec4 GIParams{ -1.0f, 0.0f, 0.0f, 0.0f }; // x=lightmapSlot, y=probeWeight, z=windStrength, w=windTime
            glm::vec4 WindDirSpeed{ 1.0f, 0.0f, 0.0f, 0.0f }; // xyz=windDir, w=windSpeed
            glm::vec4 SH[9]{};
        };
        static_assert(sizeof(GpuGIData) == 192);

        constexpr int MaxGpuProbes = 8;
        constexpr int MaxCapturedProbes = 4;
        constexpr int MaxGpuDecals = 64;
        constexpr int MaxPointShadowLights = 4;
        constexpr uint32_t PointShadowFaceSize = 256;
        constexpr uint32_t ProbeCaptureFaceSize = 64;
        struct alignas(16) GpuProbeData
        {
            glm::vec4 PositionIntensity{ 0.0f };    // xyz=worldPos, w=intensity
            glm::vec4 CaptureOffsetBlend{ 0.0f };   // xyz=captureOffset, w=blendDistance
            glm::vec4 InfluenceHalfFlags{ 0.0f };   // xyz=influenceHalf, w=boxProjection(1/0)
            glm::vec4 ProjectionHalfUnused{ 0.0f }; // xyz=projHalf, w=priority
            glm::vec4 TintAtlasSlot{ 1.0f, 1.0f, 1.0f, -1.0f }; // rgb=tint, w=capturedAtlasSlot(-1 if none)
        };
        struct alignas(16) GpuDecalData
        {
            glm::mat4 InvModel{ 1.0f };
            glm::vec4 Color{ 1.0f };
            glm::vec4 ForwardCutoff{ 0.0f, 0.0f, 1.0f, 0.5f }; // xyz=local+Z in world, w=cosMaxAngle
            glm::vec4 Params{ 0.5f, 1.0f, 0.0f, 0.0f };        // x=roughness, y=affectsAlbedo, z=affectsRoughness, w=0
        };
        struct alignas(16) GpuSceneEffectsData
        {
            glm::ivec4 Counts{ 0, 0, 0, 0 };                   // x=probes, y=decals, z=volFog, w=pointShadowLightCount
            glm::ivec4 PointShadowLightIndices{ -1, -1, -1, -1 };
            glm::vec4 PointShadowParams[MaxPointShadowLights]{};
            glm::vec4 PointLightPosRange[MaxPointShadowLights]{};
            glm::mat4 PointFaces[MaxPointShadowLights * 6]{};
            glm::vec4 VolFogAlbedoDensity{ 0.65f, 0.72f, 0.82f, 0.02f };
            glm::vec4 VolFogParams{ 0.35f, 120.0f, 0.0f, 0.0f }; // x=anisotropy, y=maxDist, z=time, w=0
            GpuProbeData Probes[MaxGpuProbes]{};
            GpuDecalData Decals[MaxGpuDecals]{};
        };
        static_assert(sizeof(GpuSceneEffectsData) <= 16384);
        struct alignas(16) GpuWaterData
        {
            glm::mat4 Model{ 1.0f };
            glm::vec4 ShallowAbsorption{ 0.12f, 0.52f, 0.58f, 4.0f };
            glm::vec4 DeepFresnel{ 0.02f, 0.10f, 0.18f, 5.0f };
            glm::vec4 WaveParams{ 1.0f, 0.8f, 0.0f, 0.025f }; // x=rippleScale, y=rippleSpeed, z=time, w=refraction
            glm::ivec4 EntitySize{ -1, 0, 0, 0 };
        };

        struct Submission
        {
            Ref<Mesh> Geometry;
            Ref<PBRMaterial3D> Material;
            Ref<std::vector<glm::mat4>> Skin;
            float SortDepth=0;
            Ref<Texture2D> Texture;
            Ref<Texture2D> Lightmap;
            glm::vec4 LightmapScaleOffset{ 1.0f, 1.0f, 0.0f, 0.0f };
            std::array<glm::vec3, 9> ProbeSH{};
            float ProbeWeight = 0.0f;
            glm::vec4 WindParams{ 0.0f };
            glm::vec3 WindDirection{ 1.0f, 0.0f, 0.0f };
            uint64_t GIKey = 0;
            bool HasGI = false;
            InstanceData Instance;
            RenderBounds Bounds;
            bool Cast, Cull, MainCull, Mirrored, Particle, Additive;
            uint16_t Depth;
            unsigned Lod = 0;
        };
#include "ScreenLighting.inl"
        struct Data
        {
            Ref<Shader> Lit, LitColorOnly, LitMRT, Depth, Sky, SkyMRT, Water;
            Ref<UniformBuffer> CameraUBO, LightingUBO, MaterialUBO, GIUBO, SceneEffectsUBO, WaterUBO;
            Ref<Texture2D> BoneTexture;
            Ref<Texture2D> LightGrid;
            ScreenLighting Effects[2];
            bool UseRenderGraph = true;
            uint64_t ActiveHistoryKey = 0;
            RGTransientPool TransientPool;
            RGCompileReport LastRenderGraphReport, LastFrameGraphReport;
            uint32_t GridSlot = 0, GridRows = 0, GridUploadRows = 0;
            uint32_t PointShadowSlot = 0;
            uint32_t ProbeAtlasSlot = 0;
            uint32_t TerrainColorArraySlot = 0;
            uint32_t TerrainDetailArraySlot = 0;
            bool TerrainArrays = false;
            Ref<Texture2DArray> FallbackTerrainColorArray, FallbackTerrainDetailArray;
            uint32_t TemporalFrameIndex = 0;
            glm::vec3 LastHistoryPosition{0};
            uint64_t LastHistoryScene = 0;
            struct CapturedProbeSlot {
                uint64_t ProbeId = 0;
                glm::vec3 Position{ 0.0f };
                bool Valid = false;
            };
            std::array<CapturedProbeSlot, MaxCapturedProbes> CapturedProbes{};
            std::vector<glm::vec4> GridData;
            std::vector<glm::ivec4> GridBounds;
            std::vector<int> GridCoverage;
            std::vector<uint32_t> GridClusterCounts, GridClusterOffsets;
            Ref<LightGridCompute> GridCompute;
            bool GridChecked = false;

            uint32_t BoneTexSlot = 0;
            uint32_t BoneTexRows = 0;
            std::vector<glm::mat4> BoneUploadBuffer;
            std::vector<glm::mat4> LastUploadedBoneData;
            bool BoneTextureValid = false;
            Ref<Shader> SkinnedLit, SkinnedLitColorOnly, SkinnedLitMRT, SkinnedDepth;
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
            std::vector<Renderer3D::ReflectionProbe> ReflectionProbes;
            std::vector<Renderer3D::Decal> Decals;
            std::vector<Renderer3D::WaterSurface> WaterSurfaces;
            Renderer3D::VolumetricFog VolumetricFog;
            GpuSceneEffectsData SceneEffects;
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
            Ref<Framebuffer> ShadowTarget, SpotTarget, PointTarget, ProbeAtlasTarget;
            Ref<VertexArray> SkyArray, WaterQuad;
            Ref<Shader> VfxShader;
            std::shared_ptr<ParticleStream> ParticleCompute;
            std::vector<ParticleJob> PreviousJobs;
            uint32_t SubmittedParticles=0;
            std::vector<VfxBurst> Bursts;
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
        const std::string GIBlock=R"GLSL(
layout(std140,binding=4) uniform GI3D {
 vec4 u_LightmapSO;
 vec4 u_GIParams;
 vec4 u_WindDirSpeed;
 vec4 u_SH[9];
};
vec3 evalProbeSH(vec3 n) {
 const float c0=0.2820947918, c1=0.4886025119, c2=1.0925484306, c3=0.3153915653, c4=0.5462742153;
 vec3 r=u_SH[0].rgb*c0;
 r+=u_SH[1].rgb*(c1*n.y)+u_SH[2].rgb*(c1*n.z)+u_SH[3].rgb*(c1*n.x);
 r+=u_SH[4].rgb*(c2*n.x*n.y)+u_SH[5].rgb*(c2*n.y*n.z)+u_SH[6].rgb*(c3*(3.0*n.z*n.z-1.0))
   +u_SH[7].rgb*(c2*n.x*n.z)+u_SH[8].rgb*(c4*(n.x*n.x-n.y*n.y));
 return max(r,vec3(0.0));
}
)GLSL";
        const std::string SceneEffectsBlock=R"GLSL(
struct GpuProbe { vec4 posInt; vec4 capBlend; vec4 infHalfFlags; vec4 projHalfPrio; vec4 tintAtlas; };
struct GpuDecal { mat4 invModel; vec4 color; vec4 forwardCutoff; vec4 params; };
layout(std140,binding=5) uniform SceneEffects3D {
 ivec4 u_EffectsCounts;
 ivec4 u_PointShadowLightIndices;
 vec4 u_PointShadowParams[4];
 vec4 u_PointLightPosRange[4];
 mat4 u_PointFaces[24];
 vec4 u_VolFogAlbedoDensity;
 vec4 u_VolFogParams;
 GpuProbe u_Probes[8];
 GpuDecal u_Decals[64];
};
vec3 boxProjectDir(vec3 worldPos, vec3 reflDir, GpuProbe p) {
 if(p.infHalfFlags.w<0.5) return reflDir;
 vec3 lp=worldPos-p.posInt.xyz;
 vec3 he=max(p.projHalfPrio.xyz,vec3(0.0001));
 if(any(greaterThan(abs(lp),he))) return reflDir;
 float tMin=1e20;
 for(int a=0;a<3;++a){
  float d=reflDir[a];
  if(abs(d)<=1e-6) continue;
  float plane=d>0.0?he[a]:-he[a];
  float t=(plane-lp[a])/d;
  if(t>1e-5 && t<tMin) tMin=t;
 }
 if(tMin>1e19) return reflDir;
 vec3 corr=(lp+reflDir*tMin)-p.capBlend.xyz;
 float cl=length(corr);
 return cl>1e-6 ? corr/cl : reflDir;
}
vec2 probeAtlasUV(int slot, vec3 dir) {
 vec3 ad=abs(dir);
 int face=0;
 vec2 st=vec2(0.5);
 float ma=1.0;
 if(ad.x>=ad.y && ad.x>=ad.z) {
  ma=max(ad.x,1e-5);
  if(dir.x>=0.0) { face=0; st=vec2(-dir.z,-dir.y); }
  else           { face=1; st=vec2( dir.z,-dir.y); }
 } else if(ad.y>=ad.x && ad.y>=ad.z) {
  ma=max(ad.y,1e-5);
  if(dir.y>=0.0) { face=2; st=vec2( dir.x, dir.z); }
  else           { face=3; st=vec2( dir.x,-dir.z); }
 } else {
  ma=max(ad.z,1e-5);
  if(dir.z>=0.0) { face=4; st=vec2( dir.x,-dir.y); }
  else           { face=5; st=vec2(-dir.x,-dir.y); }
 }
 vec2 uv=clamp(0.5*(st/ma)+0.5, vec2(0.02), vec2(0.98));
 return vec2((float(face)+uv.x)/6.0, (float(slot)+uv.y)/4.0);
}
vec3 applyVolumetricFog(vec3 col, vec3 worldPos, vec3 camPos) {
 if(u_EffectsCounts.z<=0 || u_VolFogAlbedoDensity.w<=0.0) return col;
 vec3 delta=worldPos-camPos;
 float dist=min(length(delta),max(u_VolFogParams.y,0.1));
 vec3 viewDir=dist>1e-4 ? delta/length(delta) : vec3(0,0,-1);
 float g=clamp(u_VolFogParams.x,-0.9,0.9);
 vec3 lightDir=u_Counts.x>0 ? normalize(-u_Lights[0].directionRange.xyz) : vec3(0,1,0);
 vec3 lightCol=u_Counts.x>0 ? u_Lights[0].colorIntensity.rgb*min(u_Lights[0].colorIntensity.a,4.0) : vec3(1.0);
 float cosT=dot(viewDir,lightDir);
 float denom=max(1.0+g*g-2.0*g*cosT,0.05);
 float phase=(1.0-g*g)/(4.0*PI*pow(denom,1.5));
 float heightFactor=exp(-max(0.0,0.5*(worldPos.y+camPos.y))*0.04);
 float opticalDepth=u_VolFogAlbedoDensity.w*dist*heightFactor;
 float trans=exp(-opticalDepth);
 vec3 inScatter=u_VolFogAlbedoDensity.rgb*(vec3(0.35)+lightCol*(0.25+phase*2.5))*(1.0-trans);
 return col*trans+inScatter;
}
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
            const int tileSide = LightGridLayout::ChooseTileSide(extent.x, extent.y);
            const glm::ivec2 tiles((extent + uint32_t(tileSide - 1)) / uint32_t(tileSide));
            const int slicesZ = LightGridLayout::ChooseSlicesZ(tiles.x, tiles.y);
            const int numClusters = tiles.x * tiles.y * slicesZ;
            const int headerBase = LightGridLayout::HeaderPrefixVec4 + 4 * count;
            const int headerVec4s = (numClusters + 1) / 2;
            const int poolBase = headerBase + headerVec4s;
            const int maxTotalVec4s = LightGridLayout::Width * LightGridLayout::MaxRows;
            if (poolBase >= maxTotalVec4s) return false;

            // Extract camera forward depth plane and near/far bounds from InverseVP for logarithmic Z slicing.
            glm::vec4 viewDepthPlane(0.0f, 0.0f, -1.0f, 0.0f);
            float nearZ = 0.05f, farZ = 100.0f;
            {
                const glm::vec4 a = s.Camera.InverseVP * glm::vec4(0.0f, 0.0f, -1.0f, 1.0f);
                const glm::vec4 b = s.Camera.InverseVP * glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
                if (std::abs(a.w) > 1e-10f && std::abs(b.w) > 1e-10f) {
                    const glm::vec3 nearCenter = glm::vec3(a) / a.w;
                    const glm::vec3 farCenter = glm::vec3(b) / b.w;
                    const glm::vec3 delta = farCenter - nearCenter;
                    const float len = glm::length(delta);
                    if (len > 1e-5f) {
                        const glm::vec3 forward = delta / len;
                        const glm::vec3 camPos(s.Camera.Position);
                        viewDepthPlane = glm::vec4(forward, -glm::dot(forward, camPos));
                        const float nZ = glm::dot(forward, nearCenter) + viewDepthPlane.w;
                        const float fZ = glm::dot(forward, farCenter) + viewDepthPlane.w;
                        nearZ = std::max(0.05f, nZ);
                        farZ = std::max(nearZ + 1.0f, fZ);
                    }
                }
            }
            const float logScale = float(slicesZ) / std::log(farZ / nearZ);
            const float logBias = -logScale * std::log(nearZ);

            auto& data = s.GridData;
            data.resize(headerBase);
            s.GridBounds.assign(size_t(2 + 2 * count), glm::ivec4(0, 0, -1, -1));
            auto& coverage = s.GridCoverage;
            const int pitch = tiles.x + 1;
            coverage.assign(size_t(pitch) * size_t(tiles.y + 1), 0);
            const Frustum frustum(s.Camera.VP);
            const glm::vec3 camPos(s.Camera.Position);

            static constexpr int kBoxEdges[12][2] = {
                {0,1},{2,3},{4,5},{6,7},
                {0,2},{1,3},{4,6},{5,7},
                {0,4},{1,5},{2,6},{3,7}
            };

            uint64_t totalClusterIndices = 0;
            for (int i = 0; i < count; ++i) {
                const auto& l = s.Lights[i];
                glm::ivec2 lo(0), hi = tiles - 1;
                int sliceLo = 0, sliceHi = slicesZ - 1;
                if (l.Type != 0) {
                    const float range = std::max(0.01f, l.Range);
                    glm::vec3 boxCenter = l.Position;
                    glm::vec3 boxExtent(range);
                    // Tighten spotlight bounding box to the cone frustum intersection with its sphere.
                    if (l.Type == 2) {
                        const glm::vec3 dir = glm::length(l.Direction) > 1e-6f ? glm::normalize(l.Direction) : glm::vec3(0, -1, 0);
                        const float outerRad = glm::radians(glm::clamp(l.OuterAngle, 0.1f, 89.0f));
                        const float sinA = std::sin(outerRad);
                        const float cosA = std::cos(outerRad);
                        const glm::vec3 baseCenter = l.Position + dir * (range * cosA);
                        const float baseR = range * sinA;
                        const glm::vec3 perpExtent = baseR * glm::sqrt(glm::max(glm::vec3(0.0f), glm::vec3(1.0f) - dir * dir));
                        const glm::vec3 tip = l.Position;
                        const glm::vec3 capTip = l.Position + dir * range;
                        const glm::vec3 loW = glm::max(l.Position - glm::vec3(range),
                            glm::min(glm::min(tip, capTip), baseCenter - perpExtent));
                        const glm::vec3 hiW = glm::min(l.Position + glm::vec3(range),
                            glm::max(glm::max(tip, capTip), baseCenter + perpExtent));
                        boxCenter = 0.5f * (loW + hiW);
                        boxExtent = 0.5f * (hiW - loW);
                    }
                    if (!frustum.Intersects({boxCenter, boxExtent, true})) continue;

                    // Depth slice bounds along camera forward axis.
                    const float centerZ = glm::dot(glm::vec4(boxCenter, 1.0f), viewDepthPlane);
                    const float projR = glm::dot(glm::abs(glm::vec3(viewDepthPlane)), boxExtent);
                    const float zMin = centerZ - projR;
                    const float zMax = centerZ + projR;
                    if (zMax < nearZ || zMin > farZ) continue;
                    sliceLo = glm::clamp(int(std::floor(std::log(std::max(zMin, nearZ)) * logScale + logBias)), 0, slicesZ - 1);
                    sliceHi = glm::clamp(int(std::floor(std::log(std::min(std::max(zMax, nearZ), farZ)) * logScale + logBias)), 0, slicesZ - 1);
                    if (sliceLo > sliceHi) continue;

                    // Tight screen-space AABB with near-plane edge clipping when straddling the camera plane.
                    const bool cameraInside = glm::all(glm::lessThanEqual(glm::abs(camPos - boxCenter), boxExtent + glm::vec3(0.02f)));
                    if (!cameraInside) {
                        glm::vec4 clips[8];
                        bool anyBehind = false, anyFront = false;
                        constexpr float wEps = 1e-4f;
                        for (int k = 0; k < 8; ++k) {
                            const glm::vec3 corner = boxCenter + glm::vec3(k & 1 ? 1.f : -1.f, k & 2 ? 1.f : -1.f, k & 4 ? 1.f : -1.f) * boxExtent;
                            clips[k] = s.Camera.VP * glm::vec4(corner, 1.0f);
                            if (clips[k].w <= wEps) anyBehind = true;
                            else anyFront = true;
                        }
                        if (!anyFront) continue;
                        glm::vec2 mn(1e30f), mx(-1e30f);
                        for (int k = 0; k < 8; ++k) {
                            if (clips[k].w > wEps) {
                                const glm::vec2 ndc = glm::vec2(clips[k]) / clips[k].w;
                                mn = glm::min(mn, ndc);
                                mx = glm::max(mx, ndc);
                            }
                        }
                        if (anyBehind) {
                            for (const auto& edge : kBoxEdges) {
                                const glm::vec4& a = clips[edge[0]];
                                const glm::vec4& b = clips[edge[1]];
                                if ((a.w > wEps) != (b.w > wEps)) {
                                    const float t = (wEps - a.w) / (b.w - a.w);
                                    const glm::vec4 c = glm::mix(a, b, t);
                                    const glm::vec2 ndc = glm::vec2(c) / std::max(c.w, wEps);
                                    mn = glm::min(mn, ndc);
                                    mx = glm::max(mx, ndc);
                                }
                            }
                        }
                        if (mn.x > 1.0f || mn.y > 1.0f || mx.x < -1.0f || mx.y < -1.0f) continue;
                        auto toTile = [&](glm::vec2 p) {
                            return glm::clamp(glm::ivec2((glm::clamp(p, -1.f, 1.f) * 0.5f + 0.5f) * glm::vec2(extent) / float(tileSide)), glm::ivec2(0), tiles - 1);
                        };
                        lo = toTile(mn - 1e-5f);
                        hi = toTile(mx + 1e-5f);
                    }
                }
                s.GridBounds[2 + 2 * i] = glm::ivec4(lo, hi);
                s.GridBounds[3 + 2 * i] = glm::ivec4(sliceLo, sliceHi, 0, 0);
                totalClusterIndices += uint64_t(hi.x - lo.x + 1) * uint64_t(hi.y - lo.y + 1) * uint64_t(sliceHi - sliceLo + 1);
                ++coverage[lo.x + pitch * lo.y];
                --coverage[hi.x + 1 + pitch * lo.y];
                --coverage[lo.x + pitch * (hi.y + 1)];
                ++coverage[hi.x + 1 + pitch * (hi.y + 1)];
            }

            // Compute 2D tile density telemetry (tiles with >64 overlapping lights).
            uint32_t denseTiles = 0, maxTile2D = 0;
            for (int y = 0; y < tiles.y; ++y) {
                int row = 0;
                for (int x = 0; x < tiles.x; ++x) {
                    int pos = y * pitch + x;
                    row += coverage[pos];
                    coverage[pos] = row + (y ? coverage[pos - pitch] : 0);
                    if (coverage[pos] > TileEntries) ++denseTiles;
                    if (uint32_t(coverage[pos]) > maxTile2D) maxTile2D = uint32_t(coverage[pos]);
                }
            }

            // Size the compact index pool cleanly to fit exact totalClusterIndices (capped at MaxRows).
            const int maxPoolVec4s = maxTotalVec4s - poolBase;
            const int maxPoolIndices = std::min(maxPoolVec4s * 4, (1 << 24) - 4);
            const uint64_t alignedNeeded = (totalClusterIndices + 3ULL) & ~3ULL;
            const int poolCapacity = int(std::min<uint64_t>(std::max<uint64_t>(4ULL, alignedNeeded), uint64_t(maxPoolIndices)));
            const int poolVec4s = poolCapacity / 4;
            const uint32_t uploadRows = uint32_t((poolBase + poolVec4s + GridWidth - 1) / GridWidth);
            if (!LightGridLayout::FitsClustered(tiles.x, tiles.y, slicesZ, count, headerBase, poolBase,
                                                poolCapacity, s.GridBounds.size(), data.size(), GridWidth, uploadRows))
                return false;

            const uint32_t allocRows = std::min<uint32_t>(LightGridLayout::MaxRows, ((uploadRows + 63u) / 64u) * 64u);
            if (!s.LightGrid || s.GridRows < uploadRows || s.GridRows > allocRows * 3u + 128u) {
                auto table = CreateFloatTable(allocRows, GridWidth, "TomCat.ForwardPlus");
                if (!table) return false;
                s.LightGrid = std::move(table);
                s.GridRows = allocRows;
            }
            s.GridUploadRows = uploadRows;

            s.GridBounds[0] = {tiles.x, tiles.y, slicesZ, count};
            s.GridBounds[1] = {headerBase, poolBase, poolCapacity, numClusters};
            data[0] = {float(extent.x), float(extent.y), float(headerBase), float(s.Environment.DebugView)};
            data[1] = {float(tiles.x), float(tiles.y), float(slicesZ), float(poolBase)};
            data[2] = viewDepthPlane;
            data[3] = {nearZ, logScale, logBias, float(tileSide)};

            s.Stats.LightTiles = uint32_t(tiles.x * tiles.y);
            s.Stats.LightClusters = uint32_t(numClusters);
            s.Stats.DenseTiles = denseTiles;
            s.Stats.OverflowTiles = totalClusterIndices > uint64_t(poolCapacity) ? 1u : 0u;
            s.Stats.MaxLightsPerCluster = maxTile2D;
            s.Stats.LightPoolUsed = uint32_t(std::min<uint64_t>(totalClusterIndices, uint64_t(UINT32_MAX)));
            s.Stats.LightPoolCapacity = uint32_t(poolCapacity);
            s.Stats.LightGridBytes = uint32_t(GridWidth * uploadRows * sizeof(glm::vec4));
            s.Stats.LightGridMs = std::chrono::duration<float, std::milli>(Clock::now() - start).count();
            s.Lighting.Counts.z = tiles.x;
            s.Lighting.Counts.w = count;
            return true;
        }

        void UploadLightGrid() {
            auto start = Clock::now();
            RenderCommand::ScopedGpuPass gpuPass("GPU LightGrid");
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
                if (s.GridCompute) computed = s.GridCompute->Dispatch(*s.LightGrid, s.GridBounds, s.GridData, s.GridUploadRows);
            } catch (const GpuExecutionError&) { throw; }
            catch (const std::exception& error) {
                TC_Core_Warn("Forward+ compute unavailable: {0}", error.what());
                s.GridCompute.reset();
            }
#endif
            if (computed) {
                s.Stats.QualityReason = "Clustered Forward+ (GPU compact pool)";
            } else {
                const auto b0 = s.GridBounds[0];
                const auto b1 = s.GridBounds[1];
                const int tilesX = b0.x, tilesY = b0.y, slicesZ = b0.z, lightCount = b0.w;
                const int headerBase = b1.x, poolBase = b1.y, poolCap = b1.z, numClusters = b1.w;
                auto& data = s.GridData;
                data.resize(size_t(GridWidth) * s.GridRows, glm::vec4(0));
                s.GridClusterCounts.assign(size_t(numClusters), 0u);
                s.GridClusterOffsets.resize(size_t(numClusters));
                // Stage 1 (CPU): Count
                for (int i = 0; i < lightCount; ++i) {
                    const auto xy = s.GridBounds[2 + 2 * i];
                    const auto z = s.GridBounds[3 + 2 * i];
                    if (xy.x > xy.z || xy.y > xy.w || z.x > z.y) continue;
                    for (int tz = z.x; tz <= z.y; ++tz)
                        for (int ty = xy.y; ty <= xy.w; ++ty) {
                            const int rowBase = (tz * tilesY + ty) * tilesX;
                            for (int tx = xy.x; tx <= xy.z; ++tx)
                                ++s.GridClusterCounts[size_t(rowBase + tx)];
                        }
                }
                // Stage 2 (CPU): Prefix Sum
                uint32_t running = 0, overflowClusters = 0, maxPerCluster = 0;
                for (int c = 0; c < numClusters; ++c) {
                    const uint32_t cnt = s.GridClusterCounts[size_t(c)];
                    maxPerCluster = std::max(maxPerCluster, cnt);
                    s.GridClusterOffsets[size_t(c)] = running;
                    auto& hdrVec = data[size_t(headerBase + (c >> 1))];
                    const bool overflow = (running + cnt > uint32_t(poolCap));
                    if (overflow) ++overflowClusters;
                    const float offF = overflow ? -1.0f : float(running);
                    const float cntF = overflow ? float(lightCount) : float(cnt);
                    if ((c & 1) == 0) { hdrVec.x = offF; hdrVec.y = cntF; }
                    else { hdrVec.z = offF; hdrVec.w = cntF; }
                    running += cnt;
                }
                s.Stats.OverflowTiles = overflowClusters;
                s.Stats.MaxLightsPerCluster = maxPerCluster;
                // Stage 3 (CPU): Fill
                std::fill(s.GridClusterCounts.begin(), s.GridClusterCounts.end(), 0u);
                for (int i = 0; i < lightCount; ++i) {
                    const auto xy = s.GridBounds[2 + 2 * i];
                    const auto z = s.GridBounds[3 + 2 * i];
                    if (xy.x > xy.z || xy.y > xy.w || z.x > z.y) continue;
                    for (int tz = z.x; tz <= z.y; ++tz)
                        for (int ty = xy.y; ty <= xy.w; ++ty) {
                            const int rowBase = (tz * tilesY + ty) * tilesX;
                            for (int tx = xy.x; tx <= xy.z; ++tx) {
                                const size_t c = size_t(rowBase + tx);
                                const uint32_t off = s.GridClusterOffsets[c];
                                const uint32_t k = s.GridClusterCounts[c]++;
                                if (off + k < uint32_t(poolCap)) {
                                    const uint32_t idx = off + k;
                                    data[size_t(poolBase + (idx >> 2))][idx & 3u] = float(i);
                                }
                            }
                        }
                }
                s.LightGrid->SetData(data.data(), uint32_t(size_t(GridWidth) * s.GridRows * sizeof(glm::vec4)));
            }
            s.Stats.LightGridMs += std::chrono::duration<float, std::milli>(Clock::now() - start).count();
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
layout(location=14) in vec2 a_UV2;
layout(location=3) flat out vec4 u_Color;
layout(location=4) flat out vec4 u_Params;
layout(location=5) flat out vec4 u_Emission;
layout(location=6) flat out ivec4 u_Entity;
layout(location=0) out vec3 v_Position;
layout(location=1) out vec3 v_Normal;
layout(location=2) out vec2 v_UV;
layout(location=7) out vec4 v_Tangent;
layout(location=8) out vec2 v_UV2;
void main() {
#ifdef TC_SKINNED
 mat4 model=a_Model*deformation(a_Entity.z);
 vec2 atlasOffset=vec2(0.0);
#else
 mat4 model=a_Model*deformation(0);
 vec2 atlasOffset=vec2(a_Entity.zw);
#endif
 vec3 localPos=a_Position;
 if(u_GIParams.z>0.0){
  float hWeight=clamp(localPos.y+0.5,0.0,1.0);
  float phase=dot(a_Model[3].xz,vec2(0.73,1.19))+u_GIParams.w*u_WindDirSpeed.w;
  float sway=sin(phase)*u_GIParams.z*hWeight*hWeight;
  localPos.xz+=u_WindDirSpeed.xz*sway;
 }
 vec4 w=model*vec4(localPos,1);
 mat3 basis=mat3(model);
 float orientation=determinant(basis);
 v_Normal=abs(orientation)>1e-8 ? transpose(inverse(basis))*a_Normal : a_Normal;
 int matIdx=a_Entity.y>=0 ? clamp(a_Entity.y>>8,0,63) : 0;
 vec4 uvScaleOffset=u_Materials[matIdx].UVScaleOffset;
 v_Position=w.xyz; v_UV=(a_UV+atlasOffset)*uvScaleOffset.xy+uvScaleOffset.zw;
 v_UV2=a_UV2*u_LightmapSO.xy+u_LightmapSO.zw;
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
layout(location=8) in vec2 v_UV2;
layout(location=0) out vec4 color;
#ifndef TC_COLOR_ONLY
layout(location=1) out int entity;
#endif
#ifdef TC_MRT_OUTPUT
layout(location=2) out vec4 outIndirectDiff;
layout(location=3) out vec4 outSpecRough;
#endif
layout(location=3) flat in vec4 u_Color;
layout(location=4) flat in vec4 u_Params;
layout(location=5) flat in vec4 u_Emission;
layout(location=6) flat in ivec4 u_Entity;
layout(binding=0) uniform sampler2D u_ShadowMap;
void writeAuxZero() {
#ifdef TC_MRT_OUTPUT
 outIndirectDiff=vec4(0);
 outSpecRough=vec4(0);
#endif
}
#ifdef TC_LIGHT_GRID
vec4 gridFetch(int offset) {
 ivec2 size=textureSize(u_LightGrid,0);
 if(offset<0 || size.x!=1024 || (offset>>10)>=size.y) return vec4(0);
 return texelFetch(u_LightGrid,ivec2(offset&1023,offset>>10),0);
}
#endif
ivec3 lightClusterSpan() {
#ifdef TC_LIGHT_GRID
 if(u_Counts.z>0) {
  vec4 info0=gridFetch(0);
  vec4 info1=gridFetch(1);
  vec4 depthPlane=gridFetch(2);
  vec4 sliceInfo=gridFetch(3);
  vec4 p=u_VP*vec4(v_Position,1);
  int poolBase=int(info1.w);
  if(abs(p.w)<1e-7 || info0.x<1. || info0.y<1.) return ivec3(-1,u_Counts.w,poolBase);
  ivec2 tiles=ivec2(info1.xy);
  int slicesZ=max(1,int(info1.z));
  ivec2 tile=ivec2(clamp((p.xy/p.w*.5+.5)*info0.xy,vec2(0),info0.xy-1.)/sliceInfo.w);
  float linearZ=max(dot(vec4(v_Position,1.0),depthPlane),sliceInfo.x);
  int slice=clamp(int(log(linearZ)*sliceInfo.y+sliceInfo.z),0,slicesZ-1);
  int cluster=(slice*tiles.y+tile.y)*tiles.x+tile.x;
  vec4 hdrPair=gridFetch(int(info0.z)+(cluster>>1));
  vec2 hdr=(cluster&1)==0 ? hdrPair.xy : hdrPair.zw;
  int offset=int(hdr.x);
  int n=int(hdr.y);
  if(offset<0) return ivec3(-1,u_Counts.w,poolBase);
  return ivec3(offset,n,poolBase);
 }
#endif
 return ivec3(-1,u_Counts.x,0);
}
int lightIndex(int start,int j,int poolBase) {
#ifdef TC_LIGHT_GRID
 if(start>=0) {
  int idx=start+j;
  return clamp(int(gridFetch(poolBase+(idx>>2))[idx&3]),0,max(0,u_Counts.w-1));
 }
#endif
 return j;
}
vec4 lightPosType(int i) {
#ifdef TC_LIGHT_GRID
 if(u_Counts.z>0) return gridFetch(4+i*4);
#endif
 return u_Lights[i].positionType;
}
vec4 lightDirRange(int i) {
#ifdef TC_LIGHT_GRID
 if(u_Counts.z>0) return gridFetch(5+i*4);
#endif
 return u_Lights[i].directionRange;
}
vec4 lightColorIntensity(int i) {
#ifdef TC_LIGHT_GRID
 if(u_Counts.z>0) return gridFetch(6+i*4);
#endif
 return u_Lights[i].colorIntensity;
}
vec4 lightCone(int i) {
#ifdef TC_LIGHT_GRID
 if(u_Counts.z>0) return gridFetch(7+i*4);
#endif
 return u_Lights[i].cone;
}
vec3 fresnel(float h,vec3 f0) { float m=1.0-clamp(h,0.0,1.0); float m2=m*m; return f0+(1.0-f0)*(m2*m2*m); }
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
  return shadowTile(u_SpotMap,u_Spots[k],vec2(float(k)*0.5,0),vec2(0.5,1),lightCone(index).z*slope);
#endif
#ifdef TC_POINT_SHADOWS
 for(int p=0;p<u_EffectsCounts.w && p<4;++p) {
  if(index==u_PointShadowLightIndices[p] && u_PointShadowParams[p].x>0.5) {
   vec3 dv=v_Position-u_PointLightPosRange[p].xyz;
   vec3 ad=abs(dv);
   int face=0;
   if(ad.x>=ad.y && ad.x>=ad.z) face=dv.x>=0.0 ? 0 : 1;
   else if(ad.y>=ad.x && ad.y>=ad.z) face=dv.y>=0.0 ? 2 : 3;
   else face=dv.z>=0.0 ? 4 : 5;
   vec2 offset=vec2(float(face)/6.0, float(p)*0.25);
   return shadowTile(u_PointShadowMap,u_PointFaces[p*6+face],offset,vec2(1.0/6.0,0.25),u_PointShadowParams[p].y*slope);
  }
 }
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
  writeAuxZero();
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
  color=vec4(0);
  writeAuxZero();
  return;
 }
 // Double-sided instances share a draw even when their model transforms have opposite parity.
 float faceSign=u_Emission.w!=0.0 && (gl_FrontFacing!=(u_Emission.w>0.0)) ? -1.0 : 1.0;
 n*=faceSign;
 // Packed terrain material: atlas RGB is sRGB, normal XY and roughness B are linear.
 // Weights use the authored UV; tiling uses a stable world-space phase.
 bool terrain=u_MaterialParams.w<0.0;
 vec4 mr=vec4(1);
 float ao=u_Params.z;
 vec3 emissive=u_Emission.rgb;
 if(terrain){
  int count=int(-u_MaterialParams.w);
  vec4 low=sampleAlbedo(u_Maps.z,v_UV,uvDx,uvDy);
  vec4 high=count==8?sampleAlbedo(u_Maps.w,v_UV,uvDx,uvDy):vec4(0);
  float total=dot(low+high,vec4(1));
  vec2 tiles=vec2(4.0,float(count/4));
  vec2 coord=v_Position.xz;
  if(total>0.001){
   vec3 rgb=vec3(0), local=vec3(0);
   float roughness=0.0;
#ifdef TC_TERRAIN_ARRAY
   if(u_Maps.x==-2 && u_Maps.y==-2){
    vec2 dx=dFdx(coord), dy=dFdy(coord);
    for(int i=0;i<count;++i){
     float w=(i<4?low[i]:high[i-4])/total;
     if(w<=0.0) continue;
     float periodCode=texelFetch(u_TerrainDetails,ivec3(0,0,i),0).a*255.0;
     float period=periodCode<0.5 ? 8.0 : exp2((periodCode-1.0)/31.75-1.0);
     vec2 uv=coord/period;
     vec2 gx=dx/period, gy=dy/period;
     rgb+=w*textureGrad(u_TerrainColors,vec3(uv,float(i)),gx,gy).rgb;
     vec3 detail=textureGrad(u_TerrainDetails,vec3(uv,float(i)),gx,gy).rgb;
     vec2 xy=detail.rg*2.0-1.0;
     local+=w*vec3(xy,sqrt(max(0.0,1.0-dot(xy,xy))));
     roughness+=w*detail.b;
    }
   } else
#endif
   {
    vec2 dx=dFdx(coord)/tiles, dy=dFdy(coord)/tiles;
    for(int i=0;i<count;++i){
     float w=(i<4?low[i]:high[i-4])/total;
     if(w<=0.0) continue;
     vec2 tile=vec2(i%4,i/4);
     float periodCode=sampleAlbedo(u_Maps.y,(tile+0.5)/tiles,vec2(0),vec2(0)).a*255.0;
     float period=periodCode<0.5 ? 8.0 : exp2((periodCode-1.0)/31.75-1.0);
     // Fallback 2D atlas path for devices without Texture2DArray slots.
     vec2 gx=dx/period, gy=dy/period;
     vec2 atlasSize=tiles*64.0;
     float footprint=max(length(gx*atlasSize),length(gy*atlasSize));
     float clampedFp=min(footprint,64.0);
     float gradScale=footprint>64.0 ? (64.0/footprint) : 1.0;
     float mipCeil=ceil(log2(max(clampedFp,1.0)));
     float inset=clamp(0.5*exp2(mipCeil)/64.0,0.5/64.0,0.5);
     vec2 uv=(tile+mix(vec2(inset),vec2(1.0-inset),fract(coord/period)))/tiles;
     rgb+=w*sampleAlbedo(u_Maps.x,uv,gx*gradScale,gy*gradScale).rgb;
     vec3 detail=sampleAlbedo(u_Maps.y,uv,gx*gradScale,gy*gradScale).rgb;
     vec2 xy=detail.rg*2.0-1.0;
     local+=w*vec3(xy,sqrt(max(0.0,1.0-dot(xy,xy))));
     roughness+=w*detail.b;
    }
   }
   vec3 t=vec3(1,0,0)-n*n.x;
   if(dot(t,t)>1e-8 && dot(local,local)>1e-8){
    t=normalize(t);
    n=normalize(mat3(t,cross(t,n),n)*local);
   }
   base.rgb=rgb;
   mr.g=roughness;
  }
 } else {
 if(u_Maps.x>=0){
  vec3 t=v_Tangent.xyz-n*dot(n,v_Tangent.xyz);
  if(dot(t,t)>1e-10){
   t=normalize(t); vec3 b=cross(n,t)*v_Tangent.w;
   vec3 local=sampleAlbedo(u_Maps.x,v_UV,uvDx,uvDy).xyz*2.0-1.0;
   local.xy*=u_MaterialParams.x; n=normalize(mat3(t*faceSign,b,n)*local);
  }
 }
 if(u_Maps.y>=0) mr=sampleAlbedo(u_Maps.y,v_UV,uvDx,uvDy);
 if(u_Maps.z>=0) ao*=sampleAlbedo(u_Maps.z,v_UV,uvDx,uvDy).r;
 if(u_Maps.w>=0) emissive*=sampleAlbedo(u_Maps.w,v_UV,uvDx,uvDy).rgb;
 }
 float nv=max(dot(n,v),0.001), metal=clamp(u_Params.x*mr.b,0.0,1.0), rough=clamp(u_Params.y*mr.g,0.045,1.0);
 for(int di=0;di<u_EffectsCounts.y;++di){
  vec3 dlp=(u_Decals[di].invModel*vec4(v_Position,1.0)).xyz;
  if(all(lessThanEqual(abs(dlp),vec3(0.5)))){
   vec3 dFwd=normalize(u_Decals[di].forwardCutoff.xyz);
   float nd=dot(n,dFwd);
   if(nd>=u_Decals[di].forwardCutoff.w){
    float zFade=1.0-clamp(abs(dlp.z)*2.0,0.0,1.0);
    float aFade=clamp((nd-u_Decals[di].forwardCutoff.w)/max(1.0-u_Decals[di].forwardCutoff.w,0.001),0.0,1.0);
    float w=clamp(u_Decals[di].color.a*zFade*aFade,0.0,1.0);
    if(u_Decals[di].params.y>0.5) base.rgb=mix(base.rgb,u_Decals[di].color.rgb,w);
    if(u_Decals[di].params.z>0.5) rough=clamp(mix(rough,u_Decals[di].params.x,w),0.045,1.0);
   }
  }
 }
 vec3 rimGlow=u_Stylized.rgb*pow(1.0-clamp(nv,0.0,1.0),max(u_Stylized.a,0.25));
 vec3 result=vec3(0);
 if(shadingModel==2) {
  result=base.rgb+rimGlow+emissive;
  color=vec4(displayColor(result),base.a);
#ifndef TC_COLOR_ONLY
  entity=u_Entity.x;
#endif
  writeAuxZero();
  return;
 }
 ivec3 span=lightClusterSpan();
#ifdef TC_LIGHT_GRID
 if(u_Counts.z>0 && gridFetch(0).w==1.0) {
  color=vec4(span.x<0 ? vec3(1,0,0) : vec3(min(float(span.y)/64.,1.),.4,max(0.,1.-float(span.y)/64.)),1);
#ifndef TC_COLOR_ONLY
  entity=u_Entity.x;
#endif
  writeAuxZero();
  return;
 }
#endif
 if(shadingModel==1) {
  for(int j=0;j<span.y;++j) {
   int i=lightIndex(span.x,j,span.z);
   vec4 posType=lightPosType(i);
   vec3 l; float atten=1.0; float nl;
   if(posType.w>0.5) {
    vec3 delta=posType.xyz-v_Position;
    float d2=dot(delta,delta);
    vec4 dirRange=lightDirRange(i);
    float r2=dirRange.w*dirRange.w;
    if(d2>=r2) continue;
    float invDist=inversesqrt(max(d2,1e-8));
    l=delta*invDist;
    nl=dot(n,l);
    if(nl<=0.0) continue;
    vec4 cone=lightCone(i);
    float x=d2*cone.w;
    float fade=1.0-x*x;
    atten=(fade*fade)/max(d2,0.01);
    if(posType.w>1.5) {
     float sc=dot(-l,dirRange.xyz);
     if(sc<=cone.y) continue;
     atten*=smoothstep(cone.y,cone.x,sc);
    }
   } else {
    vec4 dirRange=lightDirRange(i);
    l=-dirRange.xyz;
    nl=dot(n,l);
    if(nl<=0.0) continue;
   }
   vec4 colInt=lightColorIntensity(i);
   if(colInt.a<=0.0) continue;
   float band=clamp(nl*toonSteps,0.0,toonSteps);
   float stepped=(floor(band)+smoothstep(0.45,0.55,fract(band)))/toonSteps;
   vec3 h=normalize(v+l);
   float nh=max(dot(n,h),0.0);
   float specCut=0.92-(1.0-rough)*0.20;
   float specBand=smoothstep(specCut,specCut+0.04,nh)*(1.0-rough)*0.65;
   float shadow=visibility(i,n,l);
   result+=(base.rgb*stepped+vec3(specBand))*colInt.rgb*(colInt.a*atten*shadow);
  }
  result+=base.rgb*environment(n)*u_Ground.a*ao+rimGlow+emissive;
  color=vec4(displayColor(result),base.a);
#ifndef TC_COLOR_ONLY
  entity=u_Entity.x;
#endif
  writeAuxZero();
  return;
 }
 float a=rough*rough, a2=a*a;
 float k=(rough+1.0)*(rough+1.0)*0.125;
 float gv=nv/(nv*(1.0-k)+k);
 vec3 f0=mix(vec3(0.04),base.rgb,metal);
 vec3 diffBase=(1.0-metal)*base.rgb*(1.0/PI);
 for(int j=0;j<span.y;++j) {
  int i=lightIndex(span.x,j,span.z);
  vec4 posType=lightPosType(i);
  vec3 l; float atten=1.0; float nl;
  if(posType.w>0.5) {
   vec3 delta=posType.xyz-v_Position;
   float d2=dot(delta,delta);
   vec4 dirRange=lightDirRange(i);
   float r2=dirRange.w*dirRange.w;
   if(d2>=r2) continue;
   float invDist=inversesqrt(max(d2,1e-8));
   l=delta*invDist;
   nl=dot(n,l);
   if(nl<=0.0) continue;
   vec4 cone=lightCone(i);
   float x=d2*cone.w;
   float fade=1.0-x*x;
   atten=(fade*fade)/max(d2,0.01);
   if(posType.w>1.5) {
    float sc=dot(-l,dirRange.xyz);
    if(sc<=cone.y) continue;
    atten*=smoothstep(cone.y,cone.x,sc);
   }
  } else {
   vec4 dirRange=lightDirRange(i);
   l=-dirRange.xyz;
   nl=dot(n,l);
   if(nl<=0.0) continue;
  }
  vec4 colInt=lightColorIntensity(i);
  if(colInt.a<=0.0) continue;
  vec3 h=normalize(v+l);
  float nh=max(dot(n,h),0.0), hv=max(dot(h,v),0.0);
  float denom=nh*nh*(a2-1.0)+1.0;
  float d=a2/max(PI*denom*denom,0.000001);
  float g=gv*(nl/(nl*(1.0-k)+k));
  vec3 f=fresnel(hv,f0);
  vec3 brdf=(1.0-f)*diffBase + d*g*f/max(4.0*nv*nl,0.0001);
  float shadow=visibility(i,n,l);
  result+=brdf*colInt.rgb*(colInt.a*nl*atten*shadow);
 }
 vec3 f=fresnel(nv,f0);
#ifdef TC_BAKED_IBL
 vec3 diffuse=texture(u_Irradiance,envUV(n)).rgb*u_Ground.a;
 if(u_GIParams.x>=0.0) {
  vec2 lmDx=dFdx(v_UV2), lmDy=dFdy(v_UV2);
  diffuse=sampleAlbedo(int(u_GIParams.x),v_UV2,lmDx,lmDy).rgb;
 } else if(u_GIParams.y>0.001) {
  diffuse=mix(diffuse,evalProbeSH(n),clamp(u_GIParams.y,0.0,1.0));
 }
 vec3 reflDir=reflect(-v,n);
 vec3 specular=textureLod(u_Prefilter,envUV(reflDir),rough*4.0).rgb;
 if(u_EffectsCounts.x>0) {
  float rem=1.0;
  vec3 probeAccum=vec3(0.0);
  int usedProbes=0;
  for(int pi=0;pi<u_EffectsCounts.x && usedProbes<2 && rem>0.001;++pi){
   vec3 lp=v_Position-u_Probes[pi].posInt.xyz;
   vec3 dEdge=max(u_Probes[pi].infHalfFlags.xyz,vec3(0.001))-abs(lp);
   float minEdge=min(dEdge.x,min(dEdge.y,dEdge.z));
   if(minEdge<=0.0) continue;
   float pw=min(clamp(minEdge/max(u_Probes[pi].capBlend.w,0.001),0.0,1.0),rem);
   vec3 pDir=boxProjectDir(v_Position,reflDir,u_Probes[pi]);
   vec3 pSample=textureLod(u_Prefilter,envUV(pDir),rough*4.0).rgb;
#ifdef TC_PROBE_ATLAS
   if(u_Probes[pi].tintAtlas.w>=0.0) {
    int pSlot=clamp(int(u_Probes[pi].tintAtlas.w+0.5),0,3);
    pSample=texture(u_ProbeAtlas,probeAtlasUV(pSlot,pDir)).rgb;
   }
#endif
   vec3 pSpec=pSample*u_Probes[pi].tintAtlas.rgb*u_Probes[pi].posInt.w;
   probeAccum+=pSpec*pw;
   rem-=pw;
   ++usedProbes;
  }
  specular=probeAccum+specular*max(rem,0.0);
 }
 vec2 brdf=texture(u_Brdf,vec2(nv,rough)).rg;
 vec3 indirectDiff=(1.0-f)*(1.0-metal)*base.rgb*diffuse*ao;
 vec3 specFactor=(f0*brdf.x+brdf.y)*ao;
 vec3 indirectSpec=specular*u_Ground.a*specFactor;
 result+=indirectDiff+indirectSpec;
#ifdef TC_MRT_OUTPUT
 outIndirectDiff=vec4(indirectDiff,1.0);
 outSpecRough=vec4(clamp(specFactor,0.0,1.0),rough);
#endif
#else
 vec3 diffuse=environment(n)*u_Ground.a;
 if(u_GIParams.x>=0.0) {
  vec2 lmDx=dFdx(v_UV2), lmDy=dFdy(v_UV2);
  diffuse=sampleAlbedo(int(u_GIParams.x),v_UV2,lmDx,lmDy).rgb;
 } else if(u_GIParams.y>0.001) {
  diffuse=mix(diffuse,evalProbeSH(n),clamp(u_GIParams.y,0.0,1.0));
 }
 vec3 reflDir=reflect(-v,n);
 vec3 envSpec=environment(reflDir);
 if(u_EffectsCounts.x>0) {
  float rem=1.0;
  vec3 probeAccum=vec3(0.0);
  int usedProbes=0;
  for(int pi=0;pi<u_EffectsCounts.x && usedProbes<2 && rem>0.001;++pi){
   vec3 lp=v_Position-u_Probes[pi].posInt.xyz;
   vec3 dEdge=max(u_Probes[pi].infHalfFlags.xyz,vec3(0.001))-abs(lp);
   float minEdge=min(dEdge.x,min(dEdge.y,dEdge.z));
   if(minEdge<=0.0) continue;
   float pw=min(clamp(minEdge/max(u_Probes[pi].capBlend.w,0.001),0.0,1.0),rem);
   vec3 pDir=boxProjectDir(v_Position,reflDir,u_Probes[pi]);
   probeAccum+=environment(pDir)*u_Probes[pi].tintAtlas.rgb*u_Probes[pi].posInt.w*pw;
   rem-=pw;
   ++usedProbes;
  }
  envSpec=probeAccum+envSpec*max(rem,0.0);
 }
 result+=((1.0-f)*(1.0-metal)*base.rgb*diffuse+f*envSpec*u_Ground.a)*ao;
 writeAuxZero();
#endif
 result+=rimGlow+emissive;
 result=applyVolumetricFog(result,v_Position,u_CameraPosition.xyz);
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
            s.ReflectionProbes.clear();
            s.Decals.clear();
            s.WaterSurfaces.clear();
            s.Bursts.clear();
            s.SubmittedParticles=0;
            s.VolumetricFog = {};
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
                    if (item.Skin || item.Particle || item.HasGI) return false;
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
                const bool useTerrainArr = s.TerrainArrays && material && material->TerrainLayers > 0
                    && material->TerrainColorArray && material->TerrainColorArray->IsLoaded()
                    && material->TerrainDetailArray && material->TerrainDetailArray->IsLoaded();
                Texture2DArray *tca = useTerrainArr ? material->TerrainColorArray.get() : nullptr;
                Texture2DArray *tda = useTerrainArr ? material->TerrainDetailArray.get() : nullptr;
                pushNeeded(item.Texture.get());
                if (material) {
                    if (!useTerrainArr) {
                        pushNeeded(material->Normal.get());
                        pushNeeded(material->MetallicRoughness.get());
                    }
                    pushNeeded(material->Occlusion.get());
                    pushNeeded(material->Emissive.get());
                }

                auto *batch = s.GpuBatches.empty() ? nullptr : &s.GpuBatches.back();
                auto fitsBatch = [&](const GpuPersistentBatch &b) -> bool {
                    if (b.Cull != item.Cull || b.MainCull != item.MainCull || b.Mirrored != item.Mirrored
                        || b.TerrainColorArray != tca || b.TerrainDetailArray != tda)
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
                    batch->TerrainColorArray = tca;
                    batch->TerrainDetailArray = tda;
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
                    matData.Params = {material->NormalScale, material->AlphaCutoff, float(material->Mode), -float(material->TerrainLayers)};
                    matData.Stylized = {material->RimColor.r, material->RimColor.g, material->RimColor.b, material->RimPower};
                    matData.Maps = {
                        useTerrainArr ? -2 : findOrAddTex(material->Normal.get()),
                        useTerrainArr ? -2 : findOrAddTex(material->MetallicRoughness.get()),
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
            if (!shadow) {
                GpuGIData defaultGI{};
                if (s.GIUBO) s.GIUBO->SetData(&defaultGI, sizeof(defaultGI));
                for (unsigned i = 0; i < s.AlbedoSlots; ++i)
                    s.WhiteTexture->Bind(i + 2);
            }
            for (const auto &batch : batches) {
                const uint32_t matCount = std::max(1u, std::min(batch.MaterialCount, MaxGpuBatchMaterials));
                s.MaterialUBO->SetData(batch.Materials.data(), matCount * sizeof(GpuMaterialData));
                if (!shadow || batch.HasCutout)
                    for (unsigned i = 0; i < batch.Slots; ++i)
                        batch.Textures[i]->Bind(i + 2);
                if (!shadow && s.TerrainArrays) {
                    (batch.TerrainColorArray ? batch.TerrainColorArray : s.FallbackTerrainColorArray.get())->Bind(s.TerrainColorArraySlot);
                    (batch.TerrainDetailArray ? batch.TerrainDetailArray : s.FallbackTerrainDetailArray.get())->Bind(s.TerrainDetailArraySlot);
                }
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

        void DrawPass(const glm::mat4 &vp, bool shadow, bool transparent=false, bool picking=false,
                      bool mrt=false, RenderState* activeState=nullptr, bool forceColorOnly=false) {
            if (s.GpuReady && !transparent) {
                (shadow ? s.Depth : (forceColorOnly ? s.LitColorOnly : (mrt && s.LitMRT ? s.LitMRT : s.Lit)))->Bind();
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
                                  item->Lod, item->Skin != nullptr, reinterpret_cast<uintptr_t>(item->Material.get()), shadow ? 0ULL : item->GIKey};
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
                const bool colorOnlyPass = forceColorOnly || (!shadow && transparent && !picking);
                const Ref<Shader>& fallbackShader = first->Skin
                    ? (shadow ? s.SkinnedDepth : (colorOnlyPass ? s.SkinnedLitColorOnly : (mrt && s.SkinnedLitMRT ? s.SkinnedLitMRT : s.SkinnedLit)))
                    : (shadow ? s.Depth : (colorOnlyPass ? s.LitColorOnly : (mrt && s.LitMRT ? s.LitMRT : s.Lit)));
                if (first->Skin && s.BoneTexture)
                    s.BoneTexture->Bind(s.BoneTexSlot);
                if (useCustomShader) {
                    if (mrt && activeState) activeState->SetOutputMask(0x3u);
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
                bool useTerrainArr = false;
                if(auto material=first->Material) {
                    data.UV=material->UVScaleOffset;
                    data.Params={material->NormalScale,material->AlphaCutoff,float(material->Mode),picking?1.f:-float(material->TerrainLayers)};
                    data.Stylized={material->RimColor.r,material->RimColor.g,material->RimColor.b,material->RimPower};
                    if(!shadow) {
                        useTerrainArr = s.TerrainArrays && material->TerrainLayers > 0
                            && material->TerrainColorArray && material->TerrainColorArray->IsLoaded()
                            && material->TerrainDetailArray && material->TerrainDetailArray->IsLoaded();
                        const Ref<Texture2D> maps[]={
                            useTerrainArr ? Ref<Texture2D>{} : material->Normal,
                            useTerrainArr ? Ref<Texture2D>{} : material->MetallicRoughness,
                            material->Occlusion,
                            material->Emissive
                        };
                        if (useTerrainArr) {
                            data.Maps[0] = -2;
                            data.Maps[1] = -2;
                        }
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
                GpuGIData giData{};
                if (!shadow && first->HasGI) {
                    giData.LightmapSO = first->LightmapScaleOffset;
                    if (first->Lightmap) {
                        auto it = std::find(textures.begin(), textures.begin() + used, first->Lightmap.get());
                        const auto lmSlot = uint32_t(it - textures.begin());
                        if (lmSlot == used) {
                            if (used < s.AlbedoSlots) {
                                textures[used++] = first->Lightmap.get();
                                giData.GIParams.x = float(lmSlot);
                            }
                        } else {
                            giData.GIParams.x = float(lmSlot);
                        }
                    }
                    giData.GIParams.y = first->ProbeWeight;
                    giData.GIParams.z = first->WindParams.x;
                    giData.GIParams.w = first->WindParams.z;
                    giData.WindDirSpeed = glm::vec4(first->WindDirection, first->WindParams.y);
                    if (first->ProbeWeight > 0.0f) {
                        for (int k = 0; k < 9; ++k)
                            giData.SH[k] = glm::vec4(first->ProbeSH[k], 0.0f);
                    }
                }
                if (s.GIUBO)
                    s.GIUBO->SetData(&giData, sizeof(giData));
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
                    if (!shadow && s.TerrainArrays) {
                        auto* colorArr = (useTerrainArr && first->Material) ? first->Material->TerrainColorArray.get() : s.FallbackTerrainColorArray.get();
                        auto* detailArr = (useTerrainArr && first->Material) ? first->Material->TerrainDetailArray.get() : s.FallbackTerrainDetailArray.get();
                        if (colorArr) colorArr->Bind(s.TerrainColorArraySlot);
                        if (detailArr) detailArr->Bind(s.TerrainDetailArraySlot);
                    }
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
                    } catch (const GpuExecutionError&) {
                        if (mrt && activeState) activeState->SetOutputMask(0xFu);
                        throw;
                    }
                    catch (const std::exception& ex) {
                        static std::unordered_set<const Shader*> s_WarnedCustomShaders;
                        if (s_WarnedCustomShaders.insert(first->Material->CustomShader.get()).second)
                            TC_Core_Warn("Custom 3D shader draw failed ('{}'); falling back to built-in 3D shader", ex.what());
                        if (mrt && activeState) activeState->SetOutputMask(0xFu);
                        fallbackShader->Bind();
                        RenderCommand::DrawIndexedInstanced(first->Geometry->GetInstancedArray(s.InstanceBuffer, first->Lod, skinned),
                                                            indices, static_cast<uint32_t>(end - begin));
                    }
                    if (mrt && activeState) activeState->SetOutputMask(0xFu);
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
        const bool pointShadows = bakedIBL && maxTextureSlots >= 12;
        const bool grid = bakedIBL && maxTextureSlots >= 15;
        const uint32_t baseOverhead = grid ? 12u : pointShadows ? 10u : bakedIBL ? 7u : reservedTextureSlots;
        bool terrainArrays = false;
        if (maxTextureSlots >= baseOverhead + 4u) {
            auto fbColor = Texture2DArray::Create(1, 1, 1, true);
            auto fbDetail = Texture2DArray::Create(1, 1, 1, false);
            if (fbColor && fbColor->IsLoaded() && fbDetail && fbDetail->IsLoaded()) {
                const uint8_t white[4] = { 255, 255, 255, 255 };
                const uint8_t flatDetail[4] = { 128, 128, 255, 0 };
                fbColor->SetLayerData(0, white, sizeof(white));
                fbDetail->SetLayerData(0, flatDetail, sizeof(flatDetail));
                s.FallbackTerrainColorArray = std::move(fbColor);
                s.FallbackTerrainDetailArray = std::move(fbDetail);
                terrainArrays = true;
            }
        }
        s.TerrainArrays = terrainArrays;
        s.AlbedoSlots = std::min(16u, maxTextureSlots - (baseOverhead + (terrainArrays ? 2u : 0u)));
        s.PointShadowSlot = pointShadows ? (s.AlbedoSlots + 6u) : 0u;
        s.ProbeAtlasSlot = pointShadows ? (s.AlbedoSlots + 7u) : 0u;
        s.BoneTexSlot = s.AlbedoSlots + (pointShadows ? 8u : bakedIBL ? 6u : 2u);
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
            if (pointShadows) {
                iblBindings += "#define TC_POINT_SHADOWS\nlayout(binding=" + std::to_string(s.PointShadowSlot) + ") uniform sampler2D u_PointShadowMap;\n";
                iblBindings += "#define TC_PROBE_ATLAS\nlayout(binding=" + std::to_string(s.ProbeAtlasSlot) + ") uniform sampler2D u_ProbeAtlas;\n";
            }
            s.IBL.Bake=Shader::Create("TomCat.Renderer3D.BakeIBL", header + R"GLSL(
layout(location=0) out vec2 uv;
void main(){ uv=vec2(float((gl_VertexIndex<<1)&2),float(gl_VertexIndex&2)); gl_Position=vec4(uv*2.0-1.0,0,1); }
)GLSL", header + Blocks + EnvironmentFunctions + BakeIBL);
        }
        if (grid) {
            s.GridSlot = s.BoneTexSlot + 1;
            iblBindings += "#define TC_LIGHT_GRID\nlayout(binding=" + std::to_string(s.GridSlot) + ") uniform sampler2D u_LightGrid;\n";
        }
        if (terrainArrays) {
            s.TerrainColorArraySlot = (grid ? s.GridSlot : s.BoneTexSlot) + 1u;
            s.TerrainDetailArraySlot = s.TerrainColorArraySlot + 1u;
            iblBindings += "#define TC_TERRAIN_ARRAY\nlayout(binding=" + std::to_string(s.TerrainColorArraySlot)
                + ") uniform sampler2DArray u_TerrainColors;\nlayout(binding=" + std::to_string(s.TerrainDetailArraySlot)
                + ") uniform sampler2DArray u_TerrainDetails;\n";
            s.FallbackTerrainColorArray->Bind(s.TerrainColorArraySlot);
            s.FallbackTerrainDetailArray->Bind(s.TerrainDetailArraySlot);
        }
        const std::string skinFunctions = SkinFunctions(s.BoneTexSlot);
        const std::string meshFragment=header+Blocks+MaterialBlock+GIBlock+EnvironmentFunctions+SceneEffectsBlock+iblBindings+AlbedoSampler(s.AlbedoSlots)+LitFragment;
        const std::string meshFragmentColorOnly=header+"#define TC_COLOR_ONLY\n"+Blocks+MaterialBlock+GIBlock+EnvironmentFunctions+SceneEffectsBlock+iblBindings+AlbedoSampler(s.AlbedoSlots)+LitFragment;
        const std::string meshFragmentMRT=header+"#define TC_MRT_OUTPUT\n"+Blocks+MaterialBlock+GIBlock+EnvironmentFunctions+SceneEffectsBlock+iblBindings+AlbedoSampler(s.AlbedoSlots)+LitFragment;
        const auto meshVertex=Blocks+MaterialBlock+GIBlock+skinFunctions+MeshVertex;
        const auto skinned=header+"#define TC_SKINNED\n";
        s.Lit=Shader::Create("TomCat.Renderer3D.PBR",header+meshVertex,meshFragment);
        s.LitColorOnly=Shader::Create("TomCat.Renderer3D.PBRColorOnly",header+meshVertex,meshFragmentColorOnly);
        s.SkinnedLit=Shader::Create("TomCat.Renderer3D.SkinnedLit",skinned+meshVertex,meshFragment);
        s.SkinnedLitColorOnly=Shader::Create("TomCat.Renderer3D.SkinnedLitColorOnly",skinned+meshVertex,meshFragmentColorOnly);
        if (grid) {
            s.LitMRT=Shader::Create("TomCat.Renderer3D.PBRMRT",header+meshVertex,meshFragmentMRT);
            s.SkinnedLitMRT=Shader::Create("TomCat.Renderer3D.SkinnedLitMRT",skinned+meshVertex,meshFragmentMRT);
        }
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

        const std::string skyVertex = header + R"GLSL(
 layout(location=0) out vec2 v_NDC;
 void main(){ vec2 p=vec2(float((gl_VertexIndex<<1)&2),float(gl_VertexIndex&2));
 v_NDC=p*2.0-1.0;gl_Position=vec4(v_NDC,1,1); }
 )GLSL";
        s.Sky = Shader::Create("TomCat.Renderer3D.Sky", skyVertex,
                               header + Blocks + EnvironmentFunctions + R"GLSL(
 layout(location=0) in vec2 v_NDC;
 layout(location=0) out vec4 color; layout(location=1) out int entity;
 void main(){vec4 a=u_InverseVP*vec4(v_NDC,-1,1), b=u_InverseVP*vec4(v_NDC,1,1);
 vec3 d=normalize(b.xyz/b.w-a.xyz/a.w);color=vec4(displayColor(environment(d)),1);entity=-1;}
 )GLSL");
        if (grid) {
            s.SkyMRT = Shader::Create("TomCat.Renderer3D.SkyMRT", skyVertex,
                                      header + Blocks + EnvironmentFunctions + R"GLSL(
 layout(location=0) in vec2 v_NDC;
 layout(location=0) out vec4 color; layout(location=1) out int entity;
 layout(location=2) out vec4 outIndirectDiff; layout(location=3) out vec4 outSpecRough;
 void main(){vec4 a=u_InverseVP*vec4(v_NDC,-1,1), b=u_InverseVP*vec4(v_NDC,1,1);
 vec3 d=normalize(b.xyz/b.w-a.xyz/a.w);color=vec4(displayColor(environment(d)),1);entity=-1;
 outIndirectDiff=vec4(0);outSpecRough=vec4(0);}
 )GLSL");
        }
        s.BoneTexture = CreateBonePaletteTexture(1);
        s.BoneTexRows = 1;
        s.BoneTexture->Bind(s.BoneTexSlot);
        s.SkinnedLit->Bind();
        s.SkinnedLit->SetInt("u_BoneTex", static_cast<int>(s.BoneTexSlot));
        s.SkinnedLitColorOnly->Bind();
        s.SkinnedLitColorOnly->SetInt("u_BoneTex", static_cast<int>(s.BoneTexSlot));
        if (s.SkinnedLitMRT) {
            s.SkinnedLitMRT->Bind();
            s.SkinnedLitMRT->SetInt("u_BoneTex", static_cast<int>(s.BoneTexSlot));
        }
        s.SkinnedDepth->Bind();
        s.SkinnedDepth->SetInt("u_BoneTex", static_cast<int>(s.BoneTexSlot));
        std::array<int, 16> initSlots{};
        std::iota(initSlots.begin(), initSlots.end(), 2);
        for (const Ref<Shader>& litShader : { s.Lit, s.LitColorOnly, s.LitMRT, s.SkinnedLit, s.SkinnedLitColorOnly, s.SkinnedLitMRT }) {
            if (!litShader) continue;
            litShader->Bind();
            litShader->SetInt("u_Panorama", 1);
            litShader->SetInt("u_ShadowMap", 0);
            if (grid) {
                litShader->SetInt("u_LightGrid", s.GridSlot);
            }
            if (terrainArrays) {
                litShader->SetInt("u_TerrainColors", static_cast<int>(s.TerrainColorArraySlot));
                litShader->SetInt("u_TerrainDetails", static_cast<int>(s.TerrainDetailArraySlot));
            }
            litShader->SetIntArray("u_Albedos", initSlots.data(), s.AlbedoSlots);
            if (bakedIBL) {
                const auto slot = s.AlbedoSlots + 2;
                litShader->SetInt("u_Irradiance", slot);
                litShader->SetInt("u_Prefilter", slot + 1);
                litShader->SetInt("u_Brdf", slot + 2);
                litShader->SetInt("u_SpotMap", s.AlbedoSlots + 5);
                if (pointShadows) {
                    litShader->SetInt("u_PointShadowMap", static_cast<int>(s.PointShadowSlot));
                    litShader->SetInt("u_ProbeAtlas", static_cast<int>(s.ProbeAtlasSlot));
                }
            }
        }
        const std::string waterBlock = R"GLSL(
layout(std140,binding=6) uniform WaterSurface3D {
 mat4 u_WaterModel;
 vec4 u_WaterShallowAbs;
 vec4 u_WaterDeepFresnel;
 vec4 u_WaterWaveParams;
 ivec4 u_WaterEntity;
};
)GLSL";
#ifndef TC_PLATFORM_WEB
        // Each vertex reconstructs a particle from the instance ID and fixed-step age.
        // No readback or per-particle CPU upload, and rendering another camera cannot advance time.
        try {
            try { s.ParticleCompute=ParticleStream::Create(); }
            catch(const std::exception& e) { TC_Core_Warn("Particle compute fallback: {0}",e.what()); }
            std::string variant=s.ParticleCompute ? "#define PARTICLE_COMPUTE 1\n" : "";
            s.VfxShader=Shader::Create(s.ParticleCompute ? "TomCat.Renderer3D.VfxIndirect" : "TomCat.Renderer3D.Vfx",header+variant+R"GLSL(
#ifdef PARTICLE_COMPUTE
layout(location=0) in vec2 corner;
layout(location=1) in vec4 positionLife;
layout(location=2) in vec4 velocity;
#else
layout(location=0) in vec3 a_Pos;
layout(location=1) in vec2 a_UV;
#endif
layout(std140,binding=0) uniform Camera { mat4 vp; mat4 inverseVP; vec4 camera; };
layout(std140,binding=6) uniform Burst {
 vec4 originAge; vec4 speedLiftGravityDrag; vec4 sizeLife; vec4 shape; vec4 startColor; vec4 endColor;
 vec4 right; vec4 up;
};
layout(location=0) out vec2 uv;
layout(location=1) out vec4 tint;
void main(){
#ifdef PARTICLE_COMPUTE
 vec2 local=corner;
 vec3 p=positionLife.xyz;
 vec3 tangent=velocity.xyz;
 float f=positionLife.w;
 uv=corner*2.;
#else
 uint i=uint(gl_InstanceIndex);
 float a=6.283185307*(shape.x+float(i)/shape.y);
 float t=originAge.w-sizeLife.w*float(i);
 if(t<0. || t>=sizeLife.z){ gl_Position=vec4(2.,2.,2.,1.); tint=vec4(0.); uv=vec2(0.); return; }
 float f=clamp(t/sizeLife.z,0.,1.);
 float y=shape.z>0.5 ? (float((i*40503u)&65535u)/32768.-1.) : 0.;
 float r=sqrt(max(0.,1.-y*y))*speedLiftGravityDrag.x;
 vec3 v=vec3(sin(a)*r,speedLiftGravityDrag.y+(shape.z>0.5?y*speedLiftGravityDrag.x:float(i%3u)),cos(a)*r);
 float drag=speedLiftGravityDrag.w;
 float decay=drag>.001 ? exp(-drag*t):1.;
 vec3 p=originAge.xyz+v*(drag>.001?(1.-decay)/drag:t)+vec3(0.,.5*speedLiftGravityDrag.z*t*t,0.);
 vec2 local=a_Pos.xz;
 vec3 tangent=v*decay+vec3(0.,speedLiftGravityDrag.z*t,0.);
 uv=a_UV*2.-1.;
#endif
 if(shape.w>0.5){
    vec2 d=vec2(dot(tangent,right.xyz),dot(tangent,up.xyz));
    float speed=length(d);
    if(speed>.0001){
       d/=speed;
       local=vec2(d.y,-d.x)*local.x+d*local.y*(1.+min(6.,speed*.3));
    }
 }
 p+=(right.xyz*local.x+up.xyz*local.y)*mix(sizeLife.x,sizeLife.y,f);
 gl_Position=vp*vec4(p,1.);
 tint=mix(startColor,endColor,f);
}
)GLSL",header+R"GLSL(
layout(location=0) in vec2 uv;
layout(location=1) in vec4 tint;
layout(location=0) out vec4 result;
void main(){
 float coverage=1.-smoothstep(.18,1.,dot(uv,uv));
 result=vec4(tint.rgb,tint.a*coverage);
}
)GLSL");
        } catch (const std::exception& e) { TC_Core_Warn("GPU particles unavailable: {0}",e.what()); }
#endif
        s.Water = Shader::Create("TomCat.Renderer3D.Water",
            header + Blocks + waterBlock + R"GLSL(
layout(location=0) in vec3 a_Pos;
layout(location=1) in vec2 a_UV;
layout(location=0) out vec3 v_WorldPos;
layout(location=1) out vec2 v_UV;
void main(){
 vec4 w=u_WaterModel*vec4(a_Pos,1.0);
 v_WorldPos=w.xyz;
 v_UV=a_UV;
 gl_Position=u_VP*w;
}
)GLSL",
            header + Blocks + EnvironmentFunctions + SceneEffectsBlock + waterBlock + R"GLSL(
layout(location=0) in vec3 v_WorldPos;
layout(location=1) in vec2 v_UV;
layout(location=0) out vec4 color;
layout(location=1) out int entity;
void main(){
 vec3 v=normalize(u_CameraPosition.xyz-v_WorldPos);
 float scale=max(u_WaterWaveParams.x,0.01);
 float t=u_WaterWaveParams.z*u_WaterWaveParams.y;
 float wx=sin(v_WorldPos.x*scale*2.1+t*1.7)+0.5*cos(v_WorldPos.z*scale*3.3-t*1.3);
 float wz=cos(v_WorldPos.z*scale*2.5+t*1.4)+0.5*sin(v_WorldPos.x*scale*2.9+t*1.9);
 vec3 n=normalize(vec3(wx*0.06,1.0,wz*0.06));
 float nv=max(dot(n,v),0.001);
 float fresnel=clamp(0.02+0.98*pow(1.0-nv,max(u_WaterDeepFresnel.w,1.0)),0.0,1.0);
 float viewDepth=clamp((1.0-nv)*u_WaterShallowAbs.w,0.0,max(u_WaterShallowAbs.w,0.1));
 float absorb=exp(-viewDepth/max(u_WaterShallowAbs.w,0.05));
 vec3 bodyCol=mix(u_WaterDeepFresnel.rgb,u_WaterShallowAbs.rgb,absorb);
 vec3 reflDir=reflect(-v,n);
 vec3 reflCol=environment(reflDir);
 if(u_EffectsCounts.x>0) {
  float rem=1.0;
  vec3 pAcc=vec3(0.0);
  int used=0;
  for(int pi=0;pi<u_EffectsCounts.x && used<2 && rem>0.001;++pi){
   vec3 lp=v_WorldPos-u_Probes[pi].posInt.xyz;
   vec3 dEdge=max(u_Probes[pi].infHalfFlags.xyz,vec3(0.001))-abs(lp);
   float minEdge=min(dEdge.x,min(dEdge.y,dEdge.z));
   if(minEdge<=0.0) continue;
   float pw=min(clamp(minEdge/max(u_Probes[pi].capBlend.w,0.001),0.0,1.0),rem);
   pAcc+=environment(boxProjectDir(v_WorldPos,reflDir,u_Probes[pi]))*u_Probes[pi].tintAtlas.rgb*u_Probes[pi].posInt.w*pw;
   rem-=pw;
   ++used;
  }
  reflCol=pAcc+reflCol*max(rem,0.0);
 }
 vec3 sunSpec=vec3(0.0);
 if(u_Counts.x>0 && u_Lights[0].colorIntensity.a>0.0){
  vec3 l=normalize(-u_Lights[0].directionRange.xyz);
  vec3 h=normalize(v+l);
  float nh=max(dot(n,h),0.0);
  sunSpec=u_Lights[0].colorIntensity.rgb*(u_Lights[0].colorIntensity.a*pow(nh,96.0)*0.45);
 }
 vec3 outCol=mix(bodyCol,reflCol,fresnel)+sunSpec;
 outCol=applyVolumetricFog(outCol,v_WorldPos,u_CameraPosition.xyz);
 color=vec4(displayColor(outCol),clamp(0.72+0.25*fresnel,0.0,0.98));
 entity=u_WaterEntity.x;
}
)GLSL");
        s.Water->Bind();
        s.Water->SetInt("u_Panorama", 1);
        s.SceneEffectsUBO = UniformBuffer::Create(sizeof(GpuSceneEffectsData), 5);
        {
            GpuSceneEffectsData defaultFx{};
            s.SceneEffectsUBO->SetData(&defaultFx, sizeof(defaultFx));
        }
        s.WaterUBO = UniformBuffer::Create(sizeof(GpuWaterData), 6);
        {
            GpuWaterData defaultWater{};
            s.WaterUBO->SetData(&defaultWater, sizeof(defaultWater));
        }
        s.WaterQuad = VertexArray::Create();
        {
            struct WaterVtx { float x, y, z, u, v; };
            WaterVtx verts[4] = {
                { -0.5f, 0.0f, -0.5f, 0.0f, 0.0f },
                {  0.5f, 0.0f, -0.5f, 1.0f, 0.0f },
                {  0.5f, 0.0f,  0.5f, 1.0f, 1.0f },
                { -0.5f, 0.0f,  0.5f, 0.0f, 1.0f },
            };
            uint32_t idx[6] = { 0, 1, 2, 0, 2, 3 };
            auto vb = VertexBuffer::Create(reinterpret_cast<float*>(verts), static_cast<uint32_t>(sizeof(verts)));
            vb->SetLayout({
                { ShaderDataType::Float3, "a_Pos" },
                { ShaderDataType::Float2, "a_UV" }
            });
            s.WaterQuad->AddVertexBuffer(vb);
            s.WaterQuad->SetIndexBuffer(IndexBuffer::Create(idx, 6));
        }
        s.MaterialUBO=UniformBuffer::Create(sizeof(MaterialTable),3);
        s.GIUBO = UniformBuffer::Create(sizeof(GpuGIData), 4);
        {
            GpuGIData defaultGI{};
            s.GIUBO->SetData(&defaultGI, sizeof(defaultGI));
        }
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
        if(pointShadows) {
            FramebufferSpecification ptSpec;
            ptSpec.Width = PointShadowFaceSize * 6;
            ptSpec.Height = PointShadowFaceSize * MaxPointShadowLights;
            ptSpec.Attachments = { FramebufferTextureFormat::DEPTH32F };
            s.PointTarget = Framebuffer::Create(ptSpec);

            FramebufferSpecification probeSpec;
            probeSpec.Width = ProbeCaptureFaceSize * 6;
            probeSpec.Height = ProbeCaptureFaceSize * MaxCapturedProbes;
            probeSpec.Attachments = { FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::Depth };
            s.ProbeAtlasTarget = Framebuffer::Create(probeSpec);
        }
    }
    namespace {
        void ReleaseGrid() {
            s.LightGrid.reset();
            s.GridCompute.reset();
            s.GridRows=0;
            s.GridUploadRows=0;
            s.GridChecked=false;
            // Discard the large CPU fallback table when switching to compatibility.
            if (!s.GridData.empty()) std::vector<glm::vec4>().swap(s.GridData);
            if (!s.GridCoverage.empty()) std::vector<int>().swap(s.GridCoverage);
            if (!s.GridClusterCounts.empty()) std::vector<uint32_t>().swap(s.GridClusterCounts);
            if (!s.GridClusterOffsets.empty()) std::vector<uint32_t>().swap(s.GridClusterOffsets);
        }
    }
    bool Renderer3D::GpuParticlesAvailable() { return s.VfxShader && s.WaterQuad && s.WaterUBO; }
    void Renderer3D::SubmitBurst(const VfxBurst& burst)
    {
        if (!GpuParticlesAvailable() || s.Bursts.size()>=ParticleStream::Emitters || !burst.Graph.Count ||
            burst.Graph.Count>ParticleStream::Capacity-s.SubmittedParticles || !std::isfinite(burst.Age)) return;
        s.SubmittedParticles+=burst.Graph.Count;
        s.Bursts.push_back(burst);
        s.HasTransparent=true;
    }
    void Renderer3D::Shutdown()
    {
        Mesh::ClearSharedPrimitives();
        s.TransientPool.Clear();
        s = Data();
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
    void Renderer3D::SetSceneEffects(const std::vector<ReflectionProbe>& probes,
        const std::vector<Decal>& decals, const VolumetricFog& volumetricFog)
    {
        s.ReflectionProbes = probes;
        s.Decals = decals;
        s.VolumetricFog = volumetricFog;
    }
    void Renderer3D::SubmitWaterSurface(const WaterSurface& water)
    {
        s.WaterSurfaces.push_back(water);
    }
    glm::vec3 Renderer3D::GetCameraPosition() { return s.Camera.Position; }
    const glm::mat4& Renderer3D::GetViewProjection() { return s.Camera.VP; }

    namespace {
        void AppendAuxCaptureViewProjections(std::vector<glm::mat4>& projections)
        {
            if (s.PointTarget && s.PointShadowSlot) {
                int pointCount = 0;
                for (size_t i = 0; i < std::min(s.Lights.size(), LightLimit()) && pointCount < MaxPointShadowLights; ++i) {
                    const auto& light = s.Lights[i];
                    if (light.Type == 1 && light.CastShadows && light.Intensity > 0.0f && light.Range > 0.01f) {
                        const auto faces = PointLightShadowManager::BuildCubemapFaceMatrices(
                            light.Position, 0.05f, std::max(0.5f, light.Range));
                        projections.insert(projections.end(), faces.begin(), faces.end());
                        ++pointCount;
                    }
                }
            }
            if (s.ProbeAtlasTarget && s.ProbeAtlasSlot && !s.ReflectionProbes.empty()) {
                auto sorted = s.ReflectionProbes;
                std::stable_sort(sorted.begin(), sorted.end(), [](const Renderer3D::ReflectionProbe& a, const Renderer3D::ReflectionProbe& b) {
                    return a.Priority > b.Priority;
                });
                const int count = static_cast<int>(std::min<size_t>(sorted.size(), MaxCapturedProbes));
                for (int i = 0; i < count; ++i) {
                    const auto& p = sorted[i];
                    const auto& slot = s.CapturedProbes[i];
                    const bool moved = glm::length(slot.Position - p.Position) > 0.05f;
                    if (!slot.Valid || slot.ProbeId != p.ProbeId || moved || p.NeedsCapture || p.Realtime) {
                        const auto faces = PointLightShadowManager::BuildCubemapFaceMatrices(
                            p.Position + p.CaptureOffset, 0.1f, 80.0f);
                        projections.insert(projections.end(), faces.begin(), faces.end());
                    }
                }
            }
        }
    }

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
        AppendAuxCaptureViewProjections(projections);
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
        AppendAuxCaptureViewProjections(projections);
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
        const bool hasGeometry = !s.Bursts.empty() || !s.Queue.empty() || s.PersistentGpuSubmitted || !s.WaterSurfaces.empty();
        const bool wantsRealtimeGI = s.Environment.RealtimeGIEnabled && s.Environment.RealtimeGIIntensity > 0.0f;
        if (!hasGeometry || (s.Environment.Quality<2 && !wantsRealtimeGI)) {
            for (auto& effect : s.Effects) {
                effect.Release();
                effect.FailedSize={};
            }
        }
        if (!hasGeometry || (s.Environment.Quality<=0 && !wantsRealtimeGI)) ReleaseGrid();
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
        s.Stats.LightClusters = s.Stats.DenseTiles = s.Stats.MaxLightsPerCluster = 0;
        s.Stats.LightPoolUsed = s.Stats.LightPoolCapacity = 0;
        s.Stats.LightGridMs = 0;
        bool tiled = false;
        if (hasGeometry && (env.Quality > 0 || wantsRealtimeGI)) {
            try { tiled = BuildLightGrid(RenderCommand::GetRendererAPI().GetViewportSize(), requested); }
            catch (const GpuExecutionError&) { throw; }
            catch (const std::exception& ex) { TC_Core_Warn("Light grid unavailable: {0}",ex.what()); }
        }
        if (!tiled && s.LightGrid) ReleaseGrid();
        const int submitted = tiled ? requested : b.Counts.x;
        s.Stats.SubmittedLights = submitted;
        s.Stats.DroppedLights = uint32_t(s.Lights.size() - submitted);
        s.Stats.EffectiveQuality = tiled ? 1 : 0;
        s.Stats.QualityReason = tiled ? "Clustered Forward+ (CPU compact pool)" : env.Quality > 0 ? "Light table unavailable" : "Compatibility";
        int shadow = -1, spotCount = 0;
        std::array<int, MaxPointShadowLights> pointShadowIndices{ -1, -1, -1, -1 };
        int pointShadowCount = 0;
        for (int i = 0; i < submitted; i++)
        {
            const auto &l = s.Lights[i];
            GPULight g{};
            glm::vec3 direction = glm::length(l.Direction) > 1e-6f ? glm::normalize(l.Direction) : glm::vec3(0, -1, 0);
            const float range = std::max(l.Range, 0.01f);
            g.PositionType = glm::vec4(l.Position, float(l.Type));
            g.DirectionRange = glm::vec4(direction, range);
            g.ColorIntensity = glm::vec4(l.Color, std::max(l.Intensity, 0.0f));
            float outer = glm::clamp(l.OuterAngle, 0.1f, 89.0f), inner = glm::clamp(l.InnerAngle, 0.0f, outer - 0.01f);
            g.Cone = {cos(glm::radians(inner)), cos(glm::radians(outer)), std::max(0.f, l.ShadowBias), 1.0f / (range * range)};
            if (i < MaxLights) b.Lights[i] = g;
            if (tiled) {
                auto* dst = &s.GridData[LightGridLayout::HeaderPrefixVec4 + 4 * i];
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
            } else if (s.PointTarget && pointShadowCount < MaxPointShadowLights && l.Type == 1 && l.CastShadows && l.Intensity > 0) {
                pointShadowIndices[pointShadowCount++] = i;
            }
        }
        const glm::mat4 unjitteredVP = s.Camera.VP;
        const glm::mat4 unjitteredInvVP = s.Camera.InverseVP;
        const auto viewportSize = RenderCommand::GetRendererAPI().GetViewportSize();
        const auto historyScene=s.ShadowScopeActive ? s.ShadowSceneToken : 0;
        const auto cameraPosition=glm::vec3(s.Camera.Position);
        if (historyScene!=s.LastHistoryScene || glm::distance(cameraPosition,s.LastHistoryPosition)>32.f) {
            PostProcessPipeline::Get().ResetTemporalHistory();
            s.TemporalFrameIndex=0;
        }
        s.LastHistoryScene=historyScene;
        s.LastHistoryPosition=cameraPosition;
        if (b.Counts.y && (env.AntiAliasingMode == 1 || env.AntiAliasingMode == 2) && viewportSize.x > 0 && viewportSize.y > 0) {
            const glm::vec2 jitter = Renderer3D::ComputeHaltonJitter(s.TemporalFrameIndex, viewportSize);
            glm::mat4 jMat(1.0f);
            jMat[3][0] = jitter.x;
            jMat[3][1] = jitter.y;
            s.Camera.VP = jMat * unjitteredVP;
            s.Camera.InverseVP = glm::inverse(s.Camera.VP);
            ++s.TemporalFrameIndex;
        }
        s.Stats.ActiveAntiAliasingMode = env.AntiAliasingMode;

        // Pack SceneEffects3D UBO (ReflectionProbes + 6-face atlas slots, 64 frustum-culled Decals, VolumetricFog, 4-light PointShadow Atlas)
        s.SceneEffects = GpuSceneEffectsData{};
        std::vector<std::pair<int, ReflectionProbe>> probesToCapture;
        {
            auto sortedProbes = s.ReflectionProbes;
            std::stable_sort(sortedProbes.begin(), sortedProbes.end(), [](const ReflectionProbe& a, const ReflectionProbe& b) {
                return a.Priority > b.Priority;
            });
            const int probeCount = static_cast<int>(std::min<size_t>(sortedProbes.size(), MaxGpuProbes));
            s.SceneEffects.Counts.x = probeCount;
            s.Stats.ActiveReflectionProbes = static_cast<uint32_t>(probeCount);
            bool anyProbeDirty = false;
            const int atlasProbeCount = (s.ProbeAtlasTarget && s.ProbeAtlasSlot)
                ? std::min(probeCount, MaxCapturedProbes) : 0;
            for (int i = 0; i < atlasProbeCount; ++i) {
                const auto& p = sortedProbes[i];
                const auto& slot = s.CapturedProbes[i];
                const bool moved = glm::length(slot.Position - p.Position) > 0.05f;
                if (!slot.Valid || slot.ProbeId != p.ProbeId || moved || p.NeedsCapture || p.Realtime) {
                    anyProbeDirty = true;
                    break;
                }
            }
            for (int i = 0; i < probeCount; ++i) {
                const auto& p = sortedProbes[i];
                int atlasSlot = -1;
                if (i < atlasProbeCount) {
                    atlasSlot = i;
                    auto& slot = s.CapturedProbes[atlasSlot];
                    if (anyProbeDirty) {
                        slot.ProbeId = p.ProbeId;
                        slot.Position = p.Position;
                        slot.Valid = true;
                        probesToCapture.emplace_back(atlasSlot, p);
                    }
                }
                s.SceneEffects.Probes[i].PositionIntensity = glm::vec4(p.Position, std::max(0.0f, p.Intensity));
                s.SceneEffects.Probes[i].CaptureOffsetBlend = glm::vec4(p.CaptureOffset, std::max(0.01f, p.BlendDistance));
                s.SceneEffects.Probes[i].InfluenceHalfFlags = glm::vec4(glm::max(p.InfluenceHalfExtents, glm::vec3(0.01f)), p.BoxProjection ? 1.0f : 0.0f);
                s.SceneEffects.Probes[i].ProjectionHalfUnused = glm::vec4(glm::max(p.ProjectionHalfExtents, glm::vec3(0.01f)), static_cast<float>(p.Priority));
                s.SceneEffects.Probes[i].TintAtlasSlot = glm::vec4(p.Tint, static_cast<float>(atlasSlot));
            }

            // Spatial frustum culling + priority/distance sorting for up to 64 active GPU decals
            const Frustum camFrustum(unjitteredVP);
            const glm::vec3 camPos = glm::vec3(s.Camera.Position);
            s.Stats.SubmittedDecals = static_cast<uint32_t>(s.Decals.size());
            std::vector<std::pair<float, const Decal*>> visibleDecals;
            visibleDecals.reserve(s.Decals.size());
            uint32_t culledDecals = 0;
            for (const auto& d : s.Decals) {
                RenderBounds db;
                if (d.HasWorldBounds) {
                    db = RenderBounds{ d.WorldCenter, d.WorldHalfExtents, true };
                } else {
                    const glm::mat4 model = glm::inverse(d.InvModel);
                    db = RenderBounds::Transform(glm::vec3(-0.5f), glm::vec3(0.5f), model);
                }
                if (db.Valid && !camFrustum.Intersects(db)) {
                    ++culledDecals;
                    continue;
                }
                const float distSq = glm::dot(db.Center - camPos, db.Center - camPos);
                visibleDecals.emplace_back(distSq, &d);
            }
            std::stable_sort(visibleDecals.begin(), visibleDecals.end(), [](const auto& a, const auto& b) {
                if (a.second->Priority != b.second->Priority) return a.second->Priority < b.second->Priority;
                return a.first < b.first;
            });
            const int decalCount = static_cast<int>(std::min<size_t>(visibleDecals.size(), MaxGpuDecals));
            s.Stats.CulledDecals = culledDecals + static_cast<uint32_t>(visibleDecals.size() - static_cast<size_t>(decalCount));
            s.SceneEffects.Counts.y = decalCount;
            s.Stats.ActiveDecals = static_cast<uint32_t>(decalCount);
            for (int i = 0; i < decalCount; ++i) {
                const auto& d = *visibleDecals[i].second;
                s.SceneEffects.Decals[i].InvModel = d.InvModel;
                s.SceneEffects.Decals[i].Color = d.Color;
                const glm::vec3 fwd = glm::length(d.Forward) > 1e-6f ? glm::normalize(d.Forward) : glm::vec3(0.0f, 0.0f, 1.0f);
                s.SceneEffects.Decals[i].ForwardCutoff = glm::vec4(fwd, d.CosMaxAngle);
                s.SceneEffects.Decals[i].Params = glm::vec4(d.Roughness, d.AffectsAlbedo ? 1.0f : 0.0f, d.AffectsRoughness ? 1.0f : 0.0f, 0.0f);
            }
            const bool volFogEnabled = s.VolumetricFog.Enabled && s.VolumetricFog.Density > 0.0f;
            const bool useTemporalVolFog = volFogEnabled && (b.Counts.y != 0) && (s.VolumetricFog.TemporalBlend > 0.01f);
            s.SceneEffects.Counts.z = (volFogEnabled && !useTemporalVolFog) ? 1 : 0;
            s.Stats.VolumetricFogActive = volFogEnabled;
            s.Stats.TemporalVolumetricFogActive = useTemporalVolFog;
            s.SceneEffects.VolFogAlbedoDensity = glm::vec4(s.VolumetricFog.Albedo, std::max(0.0f, s.VolumetricFog.Density));
            s.SceneEffects.VolFogParams = glm::vec4(s.VolumetricFog.Anisotropy, std::max(0.1f, s.VolumetricFog.MaxDistance), 0.0f, 0.0f);

            s.SceneEffects.Counts.w = pointShadowCount;
            s.Stats.ActivePointShadowLights = static_cast<uint32_t>(pointShadowCount);
            for (int p = 0; p < pointShadowCount; ++p) {
                const int lightIdx = pointShadowIndices[p];
                s.SceneEffects.PointShadowLightIndices[p] = lightIdx;
                const auto& pl = s.Lights[lightIdx];
                const float range = std::max(pl.Range, 0.25f);
                const auto faces = PointLightShadowManager::BuildCubemapFaceMatrices(pl.Position, std::min(0.05f, range * 0.01f), range);
                for (int f = 0; f < 6; ++f) s.SceneEffects.PointFaces[p * 6 + f] = faces[f];
                s.SceneEffects.PointLightPosRange[p] = glm::vec4(pl.Position, range);
                s.SceneEffects.PointShadowParams[p] = glm::vec4(1.0f, std::max(0.002f, pl.ShadowBias * 2.0f), range, 1.0f / float(PointShadowFaceSize * 6));
            }
            if (s.SceneEffectsUBO)
                s.SceneEffectsUBO->SetData(&s.SceneEffects, sizeof(s.SceneEffects));
        }
        s.CameraUBO->SetData(&s.Camera, sizeof(s.Camera));
        if (tiled) UploadLightGrid();
        if (FrameProfiler::Get().IsRecording() && tiled) {
            if (const uint64_t activeFrame = FrameProfiler::Get().ActiveFrame()) {
                FrameProfiler::Get().SetLightGridStats(activeFrame, {
                    s.Stats.SubmittedLights, s.Stats.LightTiles, s.Stats.LightClusters,
                    s.Stats.OverflowTiles, s.Stats.DenseTiles, s.Stats.MaxLightsPerCluster,
                    s.Stats.LightPoolUsed, s.Stats.LightPoolCapacity
                });
            }
        }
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
        const bool drawShadows = (shadow >= 0 || spotCount || pointShadowCount > 0) && hasGeometry;
        const bool captureProbes = !probesToCapture.empty() && s.ProbeAtlasTarget && s.LitColorOnly && hasGeometry;
        const bool drawWater = !s.WaterSurfaces.empty() && s.Water && s.WaterQuad && s.WaterUBO;
        auto shadowPass = [&] {
            RenderCommand::ScopedGpuPass gpuPass("GPU ShadowMap");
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
            if (pointShadowCount > 0 && s.PointTarget) {
                s.Depth->Bind();
                std::array<int, 16> slots{};
                std::iota(slots.begin(), slots.end(), 2);
                s.Depth->SetIntArray("u_Albedos", slots.data(), s.AlbedoSlots);
                for (uint32_t i = 0; i < s.AlbedoSlots; ++i) s.WhiteTexture->Bind(i + 2);
                s.PointTarget->Bind();
                s.PointTarget->ClearDepth();
                {
                    DrawGroup group;
                    for (int p = 0; p < pointShadowCount; ++p) {
                        for (int face = 0; face < 6; ++face) {
                            const uint32_t tx = static_cast<uint32_t>(face) * PointShadowFaceSize;
                            const uint32_t ty = static_cast<uint32_t>(p) * PointShadowFaceSize;
                            RenderCommand::SetViewport(tx, ty, PointShadowFaceSize, PointShadowFaceSize);
                            b.ShadowVP = s.SceneEffects.PointFaces[p * 6 + face];
                            s.LightingUBO->SetData(&b, sizeof(b));
                            DrawPass(b.ShadowVP, true);
                            ++s.Stats.PointShadowFacesRedrawn;
                        }
                    }
                }
            }
        };
        auto probePass = [&] {
            RenderCommand::ScopedGpuPass gpuPass("GPU ReflectionProbeCapture");
            const CameraData savedCam = s.Camera;
            const int savedProbeCount = s.SceneEffects.Counts.x;
            const int savedHdrFlag = b.Counts.y;
            s.SceneEffects.Counts.x = 0;
            s.SceneEffectsUBO->SetData(&s.SceneEffects, sizeof(s.SceneEffects));
            b.Counts.y = 1;
            s.LightingUBO->SetData(&b, sizeof(b));

            s.ProbeAtlasTarget->Bind();
            RenderCommand::SetClearColor(glm::vec4(env.SkyColor * env.Intensity, 1.0f));
            RenderCommand::Clear();
            s.LitColorOnly->Bind();
            BindEnvironment(s.LitColorOnly);
            if (s.IBL.Source) {
                const auto slot = s.AlbedoSlots + 2;
                s.IBL.Irradiance->BindColorAttachment(slot);
                s.IBL.Prefilter->BindColorAttachment(slot + 1);
                s.IBL.Brdf->BindColorAttachment(slot + 2);
                s.LitColorOnly->SetInt("u_Irradiance", slot);
                s.LitColorOnly->SetInt("u_Prefilter", slot + 1);
                s.LitColorOnly->SetInt("u_Brdf", slot + 2);
            }
            std::array<int, 16> pSlots{};
            std::iota(pSlots.begin(), pSlots.end(), 2);
            s.LitColorOnly->SetIntArray("u_Albedos", pSlots.data(), s.AlbedoSlots);
            s.LitColorOnly->SetInt("u_ShadowMap", 0);
            s.ShadowTarget->BindDepthAttachment(0);
            if (s.SpotTarget) { s.SpotTarget->BindDepthAttachment(s.AlbedoSlots + 5); s.LitColorOnly->SetInt("u_SpotMap", s.AlbedoSlots + 5); }
            if (s.PointTarget && s.PointShadowSlot) { s.PointTarget->BindDepthAttachment(s.PointShadowSlot); s.LitColorOnly->SetInt("u_PointShadowMap", static_cast<int>(s.PointShadowSlot)); }
            if (s.ProbeAtlasSlot) { s.WhiteTexture->Bind(s.ProbeAtlasSlot); s.LitColorOnly->SetInt("u_ProbeAtlas", static_cast<int>(s.ProbeAtlasSlot)); }
            if (s.GridSlot) { (tiled ? s.LightGrid : s.WhiteTexture)->Bind(s.GridSlot); }

            for (const auto& [atlasSlot, probe] : probesToCapture) {
                const glm::vec3 capPos = probe.Position + probe.CaptureOffset;
                const auto faceMats = PointLightShadowManager::BuildCubemapFaceMatrices(capPos, 0.1f, 80.0f);
                const uint32_t ty = static_cast<uint32_t>(atlasSlot) * ProbeCaptureFaceSize;
                for (int face = 0; face < 6; ++face) {
                    const uint32_t tx = static_cast<uint32_t>(face) * ProbeCaptureFaceSize;
                    RenderCommand::SetViewport(tx, ty, ProbeCaptureFaceSize, ProbeCaptureFaceSize);
                    s.Camera = { faceMats[face], glm::inverse(faceMats[face]), glm::vec4(capPos, 1.0f) };
                    s.CameraUBO->SetData(&s.Camera, sizeof(s.Camera));
                    s.LitColorOnly->Bind();
                    { DrawGroup group; DrawPass(faceMats[face], false, false, false, false, nullptr, true); }
                }
                ++s.Stats.CapturedReflectionProbes;
            }

            s.Camera = savedCam;
            s.CameraUBO->SetData(&s.Camera, sizeof(s.Camera));
            s.SceneEffects.Counts.x = savedProbeCount;
            s.SceneEffectsUBO->SetData(&s.SceneEffects, sizeof(s.SceneEffects));
            b.Counts.y = savedHdrFlag;
            s.LightingUBO->SetData(&b, sizeof(b));
        };
        auto opaquePass = [&] {
            state->RestoreTarget();
            auto bindMain = [&](bool mrt) {
                const Ref<Shader>& primary = (mrt && s.LitMRT) ? s.LitMRT : s.Lit;
                primary->Bind();
                BindEnvironment(primary);
                if (s.IBL.Source) {
                    const auto slot = s.AlbedoSlots + 2;
                    s.IBL.Irradiance->BindColorAttachment(slot);
                    s.IBL.Prefilter->BindColorAttachment(slot+1);
                    s.IBL.Brdf->BindColorAttachment(slot+2);
                    primary->SetInt("u_Irradiance",slot);
                    primary->SetInt("u_Prefilter",slot+1);
                    primary->SetInt("u_Brdf",slot+2);
                }
                std::array<int, 16> slots{};
                std::iota(slots.begin(), slots.end(), 2);
                primary->SetIntArray("u_Albedos", slots.data(), s.AlbedoSlots);
                primary->SetInt("u_ShadowMap", 0);
                s.ShadowTarget->BindDepthAttachment(0);
                if(s.SpotTarget) {
                    s.SpotTarget->BindDepthAttachment(s.AlbedoSlots+5);
                    primary->SetInt("u_SpotMap",s.AlbedoSlots+5);
                }
                if (s.PointTarget && s.PointShadowSlot) {
                    s.PointTarget->BindDepthAttachment(s.PointShadowSlot);
                    primary->SetInt("u_PointShadowMap", static_cast<int>(s.PointShadowSlot));
                }
                if (s.ProbeAtlasTarget && s.ProbeAtlasSlot) {
                    s.ProbeAtlasTarget->BindColorAttachment(s.ProbeAtlasSlot);
                    primary->SetInt("u_ProbeAtlas", static_cast<int>(s.ProbeAtlasSlot));
                }
                if (s.GridSlot) {
                    (tiled ? s.LightGrid : s.WhiteTexture)->Bind(s.GridSlot);
                }
            };
            // Single-pass MRT opaque lighting + fullscreen GTAO/SSR composite:
            // eliminates the second opaque draw and all redundant light/shadow/skinning work.
            const bool ultra = env.Quality >= 3;
            auto& effects = s.Effects[ultra];
            s.Effects[!ultra].Release();
            const auto size = RenderCommand::GetRendererAPI().GetViewportSize();
            const bool wantsScreen = tiled && b.Counts.y && (env.Quality >= 2 || wantsRealtimeGI) && hasGeometry;
            bool useMRT = false;
            if (wantsScreen && effects.CanRun(size, ultra, env.AOStrength > 0) && s.LitMRT && s.SkinnedLitMRT && s.SkyMRT) {
                try {
                    if (effects.EnsureOpaqueMRT(size) && state->CopyToTarget(effects.OpaqueMRT))
                        useMRT = true;
                } catch (const GpuExecutionError&) { throw; }
                catch (const std::exception& ex) {
                    effects.FailedSize = size;
                    effects.FailedAO = env.AOStrength > 0;
                    TC_Core_Warn("Screen MRT target unavailable: {0}", ex.what());
                    effects.Release();
                    s.Stats.QualityReason = "Screen pass unavailable";
                }
            }
            if (useMRT) {
                effects.OpaqueMRT->Bind();
                effects.OpaqueMRT->ClearAttachment(2, 0);
                effects.OpaqueMRT->ClearAttachment(3, 0);
                state->SetOutputMask(0xFu);
                bindMain(true);
                {
                    RenderCommand::ScopedGpuPass gpuPass("GPU Opaque");
                    DrawGroup mainPass;
                    DrawPass(s.Camera.VP, false, false, false, true, state.get());
                    if (env.ShowSky) {
                        RenderCommand::SetDepthLessEqual(true);
                        RenderCommand::SetDepthWrite(false);
                        s.SkyMRT->Bind();
                        BindEnvironment(s.SkyMRT);
                        RenderCommand::DrawIndexed(s.SkyArray, 3);
                        s.Stats.DrawCalls++;
                        RenderCommand::SetDepthLessEqual(false);
                        RenderCommand::SetDepthWrite(true);
                    }
                }
                bool complete = false;
                try {
                    if (s.UseRenderGraph) {
                        RenderGraph graph;
                        const auto work = ultra ? size : (size + 1u) / 2u;
                        const int depthLevels = ScreenLightingDepthLevels(size.x, size.y);
                        effects.DepthLevels = depthLevels;
                        using Fmt = FramebufferTextureFormat;
                        RGResourceDesc desc{ size.x, size.y, Fmt::RGBA16F, 1, false, "OpaqueMRT" };
                        auto hOpaque = graph.ImportTexture("OpaqueMRT", effects.OpaqueMRT, desc);
                        auto hNormals = graph.CreateTransient("ScreenNormals", { size.x, size.y, Fmt::RGBA16F, 1, false, "ScreenNormals" });
                        std::array<RGResourceHandle, 5> hDepth{};
                        glm::uvec2 mipExtent = size;
                        for (int i = 0; i < depthLevels; ++i) {
                            mipExtent = (mipExtent + 1u) / 2u;
                            hDepth[i] = graph.CreateTransient("HiZDepth_" + std::to_string(i),
                                { mipExtent.x, mipExtent.y, Fmt::RG16F, 1, false, "HiZDepth_" + std::to_string(i) });
                        }
                        const bool wantsAO = env.AOStrength > 0.0f;
                        RGResourceHandle hAORaw{}, hAOFiltered{};
                        if (wantsAO) {
                            hAORaw = graph.CreateTransient("GTAORaw", { work.x, work.y, Fmt::RG16F, 1, false, "GTAORaw" });
                            hAOFiltered = graph.CreateTransient("GTAOFiltered", { size.x, size.y, Fmt::RG16F, 1, false, "GTAOFiltered" });
                        }
                        auto hSSR = graph.CreateTransient("SSR", { work.x, work.y, Fmt::RGBA16F, 1, false, "SSR" });
                        RGResourceHandle hSSGIRaw{}, hSSGIFiltered{};
                        if (wantsRealtimeGI) {
                            hSSGIRaw = graph.CreateTransient("SSGIRaw", { work.x, work.y, Fmt::RGBA16F, 1, false, "SSGIRaw" });
                            hSSGIFiltered = graph.CreateTransient("SSGIFiltered", { work.x, work.y, Fmt::RGBA16F, 1, false, "SSGIFiltered" });
                        }
                        auto hOut = graph.ImportTexture("ScreenCompositeOut", nullptr, desc);

                        auto savedEval = RenderCommand::CaptureState();

                        // Pass 1: Reconstruct screen normals + linear metric depth
                        graph.AddPass("ScreenNormals", [&](RGPassBuilder& b) {
                            b.Read(hOpaque, RGUsage::SampledRead);
                            hNormals = b.Write(hNormals, RGUsage::ColorWrite);
                            b.SetExecute([&, hOpaque, hNormals](const RGPassContext& ctx) {
                                RenderCommand::ScopedGpuPass gpuPass("GPU ScreenNormals");
                                auto mrt = ctx.GetFramebuffer(hOpaque);
                                mrt->BindColorAttachmentIndex(0, 0);
                                mrt->BindDepthAttachment(1);
                                effects.RunTargetPass(0, ctx.GetFramebuffer(hNormals), ultra);
                            });
                        });

                        // Pass 2: Hierarchical min-depth pyramid
                        for (int i = 0; i < depthLevels; ++i) {
                            const RGResourceHandle srcH = (i == 0) ? hNormals : hDepth[i - 1];
                            graph.AddPass("HiZDepth_" + std::to_string(i), [&](RGPassBuilder& b) {
                                b.Read(hOpaque, RGUsage::SampledRead);
                                b.Read(srcH, RGUsage::SampledRead);
                                hDepth[i] = b.Write(hDepth[i], RGUsage::ColorWrite);
                                b.SetExecute([&, hOpaque, srcH, dstH = hDepth[i]](const RGPassContext& ctx) {
                                    ctx.GetFramebuffer(hOpaque)->BindDepthAttachment(1);
                                    ctx.GetFramebuffer(srcH)->BindColorAttachment(0);
                                    effects.RunTargetPass(1, ctx.GetFramebuffer(dstH), ultra);
                                });
                            });
                        }

                        // Pass 3 & 4: GTAO Raw + Bilateral Filter (hAORaw aliases after filter when not debug-viewed)
                        if (wantsAO) {
                            graph.AddPass("GTAORaw", [&](RGPassBuilder& b) {
                                b.Read(hOpaque, RGUsage::SampledRead);
                                b.Read(hNormals, RGUsage::SampledRead);
                                hAORaw = b.Write(hAORaw, RGUsage::ColorWrite);
                                b.SetExecute([&, hOpaque, hNormals, hAORaw](const RGPassContext& ctx) {
                                    RenderCommand::ScopedGpuPass gpuPass("GPU GTAO Raw");
                                    ctx.GetFramebuffer(hOpaque)->BindDepthAttachment(1);
                                    ctx.GetFramebuffer(hNormals)->BindColorAttachment(2);
                                    effects.RunTargetPass(2, ctx.GetFramebuffer(hAORaw), ultra);
                                });
                            });
                            graph.AddPass("GTAOFilter", [&](RGPassBuilder& b) {
                                b.Read(hAORaw, RGUsage::SampledRead);
                                b.Read(hNormals, RGUsage::SampledRead);
                                hAOFiltered = b.Write(hAOFiltered, RGUsage::ColorWrite);
                                b.SetExecute([&, hAORaw, hNormals, hAOFiltered](const RGPassContext& ctx) {
                                    RenderCommand::ScopedGpuPass gpuPass("GPU GTAO Filter");
                                    ctx.GetFramebuffer(hAORaw)->BindColorAttachment(0);
                                    ctx.GetFramebuffer(hNormals)->BindColorAttachment(2);
                                    effects.RunTargetPass(3, ctx.GetFramebuffer(hAOFiltered), ultra);
                                });
                            });
                        }

                        // Pass 5: Screen-Space Reflections (SSR)
                        graph.AddPass("SSR", [&](RGPassBuilder& b) {
                            b.Read(hOpaque, RGUsage::SampledRead);
                            b.Read(hNormals, RGUsage::SampledRead);
                            for (int i = 0; i < depthLevels; ++i) b.Read(hDepth[i], RGUsage::SampledRead);
                            hSSR = b.Write(hSSR, RGUsage::ColorWrite);
                            b.SetExecute([&, hOpaque, hNormals, hDepth, depthLevels, hSSR](const RGPassContext& ctx) {
                                RenderCommand::ScopedGpuPass gpuPass("GPU SSR");
                                auto mrt = ctx.GetFramebuffer(hOpaque);
                                mrt->BindColorAttachmentIndex(0, 0);
                                mrt->BindDepthAttachment(1);
                                ctx.GetFramebuffer(hNormals)->BindColorAttachment(2);
                                for (int i = 0; i < 5; ++i)
                                    ctx.GetFramebuffer(hDepth[std::min(i, depthLevels - 1)])->BindColorAttachment(3 + i);
                                mrt->BindColorAttachmentIndex(8, 3);
                                effects.RunTargetPass(4, ctx.GetFramebuffer(hSSR), ultra);
                            });
                        });

                        // Pass 6 & 7: Real-time SSGI Raw + Edge-Preserving Denoise
                        if (wantsRealtimeGI) {
                            graph.AddPass("SSGIRaw", [&](RGPassBuilder& b) {
                                b.Read(hOpaque, RGUsage::SampledRead);
                                b.Read(hNormals, RGUsage::SampledRead);
                                for (int i = 0; i < depthLevels; ++i) b.Read(hDepth[i], RGUsage::SampledRead);
                                hSSGIRaw = b.Write(hSSGIRaw, RGUsage::ColorWrite);
                                b.SetExecute([&, hOpaque, hNormals, hDepth, depthLevels, hSSGIRaw](const RGPassContext& ctx) {
                                    RenderCommand::ScopedGpuPass gpuPass("GPU SSGI Raw");
                                    auto mrt = ctx.GetFramebuffer(hOpaque);
                                    mrt->BindColorAttachmentIndex(0, 0);
                                    mrt->BindDepthAttachment(1);
                                    ctx.GetFramebuffer(hNormals)->BindColorAttachment(2);
                                    for (int i = 0; i < 5; ++i)
                                        ctx.GetFramebuffer(hDepth[std::min(i, depthLevels - 1)])->BindColorAttachment(3 + i);
                                    effects.RunTargetPass(6, ctx.GetFramebuffer(hSSGIRaw), ultra);
                                });
                            });
                            graph.AddPass("SSGIFilter", [&](RGPassBuilder& b) {
                                b.Read(hSSGIRaw, RGUsage::SampledRead);
                                b.Read(hNormals, RGUsage::SampledRead);
                                hSSGIFiltered = b.Write(hSSGIFiltered, RGUsage::ColorWrite);
                                b.SetExecute([&, hSSGIRaw, hNormals, hSSGIFiltered](const RGPassContext& ctx) {
                                    RenderCommand::ScopedGpuPass gpuPass("GPU SSGI Filter");
                                    ctx.GetFramebuffer(hSSGIRaw)->BindColorAttachment(0);
                                    ctx.GetFramebuffer(hNormals)->BindColorAttachment(2);
                                    effects.RunTargetPass(7, ctx.GetFramebuffer(hSSGIFiltered), ultra);
                                });
                            });
                        }

                        // Pass 8: Final Screen Composite
                        const int depthDebugIdx = std::min(2, depthLevels - 1);
                        graph.AddPass("ScreenComposite", [&](RGPassBuilder& b) {
                            b.Read(hOpaque, RGUsage::SampledRead);
                            b.Read(hNormals, RGUsage::SampledRead);
                            if (env.DebugView == 3) b.Read(hDepth[depthDebugIdx], RGUsage::SampledRead);
                            if (wantsAO) {
                                if (env.DebugView == 4) b.Read(hAORaw, RGUsage::SampledRead);
                                b.Read(hAOFiltered, RGUsage::SampledRead);
                            }
                            b.Read(hSSR, RGUsage::SampledRead);
                            if (wantsRealtimeGI) b.Read(hSSGIFiltered, RGUsage::SampledRead);
                            b.Write(hOut, RGUsage::ColorWrite);
                            b.SetSideEffect(true);
                            b.SetExecute([&, hOpaque, hNormals, hDepthDebug = hDepth[depthDebugIdx], hAORaw, hAOFiltered, hSSR, hSSGIFiltered, wantsAO](const RGPassContext& ctx) {
                                auto mrt = ctx.GetFramebuffer(hOpaque);
                                state->CopyDepthAndPickingFrom(mrt);
                                auto savedComp = RenderCommand::CaptureState();
                                effects.CompositeTargets(
                                    mrt, *state,
                                    ctx.GetFramebuffer(hNormals),
                                    env.DebugView == 3 ? ctx.GetFramebuffer(hDepthDebug) : nullptr,
                                    (wantsAO && env.DebugView == 4) ? ctx.GetFramebuffer(hAORaw) : nullptr,
                                    wantsAO ? ctx.GetFramebuffer(hAOFiltered) : nullptr,
                                    ctx.GetFramebuffer(hSSR),
                                    wantsRealtimeGI ? ctx.GetFramebuffer(hSSGIFiltered) : nullptr,
                                    ultra, env.DebugView, env.AOStrength, env.AmbientIntensity,
                                    s.IBL.Prefilter, s.WhiteTexture,
                                    wantsRealtimeGI ? env.RealtimeGIIntensity : 0.0f);
                            });
                        });

                        std::string graphErr;
                        if (!graph.Compile(&graphErr))
                            throw std::runtime_error("RenderGraph compile failed: " + graphErr);
                        graph.Execute(&s.TransientPool, true);
                        s.LastRenderGraphReport = graph.GetReport();
                    } else {
                        effects.Evaluate(effects.OpaqueMRT, ultra, env.AOStrength > 0, wantsRealtimeGI);
                    }
                    effects.FailedSize = {};
                    complete = true;
                } catch (const GpuExecutionError&) { throw; }
                catch (const std::exception& ex) {
                    effects.FailedSize = size;
                    effects.FailedAO = env.AOStrength > 0;
                    TC_Core_Warn("Screen lighting unavailable: {0}", ex.what());
                    s.Stats.QualityReason = "Screen pass unavailable";
                }
                if (!s.UseRenderGraph || !complete)
                    state->CopyDepthAndPickingFrom(effects.OpaqueMRT);
                if (complete) {
                    s.Stats.EffectiveQuality = ultra ? 3 : 2;
                    s.Stats.QualityReason = wantsRealtimeGI
                        ? (ultra ? "Clustered Forward+ / MRT + SSGI full resolution" : "Clustered Forward+ / MRT + SSGI half resolution")
                        : (ultra ? "Clustered Forward+ / MRT full resolution" : "Clustered Forward+ / MRT half resolution");
                    if (!s.UseRenderGraph) {
                        auto savedComp = RenderCommand::CaptureState();
                        effects.Composite(effects.OpaqueMRT, *state, ultra, env.DebugView,
                                          env.AOStrength, env.AmbientIntensity,
                                          s.IBL.Prefilter, s.WhiteTexture,
                                          wantsRealtimeGI ? env.RealtimeGIIntensity : 0.0f);
                    }
                } else {
                    state->RestoreTarget();
                    bindMain(false);
                    { DrawGroup fallbackPass; DrawPass(s.Camera.VP, false); }
                    if (env.ShowSky) {
                        RenderCommand::SetDepthLessEqual(true);
                        RenderCommand::SetDepthWrite(false);
                        s.Sky->Bind();
                        BindEnvironment(s.Sky);
                        RenderCommand::DrawIndexed(s.SkyArray, 3);
                        s.Stats.DrawCalls++;
                        RenderCommand::SetDepthLessEqual(false);
                        RenderCommand::SetDepthWrite(true);
                    }
                    effects.Release();
                }
                state->RestoreTarget();
                bindMain(false);
            } else {
                effects.Release();
                if (wantsScreen) s.Stats.QualityReason = "Screen target budget or previous allocation failure";
                if (env.Quality >= 2 && tiled && !b.Counts.y) s.Stats.QualityReason = "HDR depth unavailable";
                bindMain(false);
                {
                    RenderCommand::ScopedGpuPass gpuPass("GPU Opaque");
                    DrawGroup mainPass;
                    DrawPass(s.Camera.VP, false);
                    if (env.ShowSky) {
                        RenderCommand::SetDepthLessEqual(true);
                        RenderCommand::SetDepthWrite(false);
                        s.Sky->Bind();
                        BindEnvironment(s.Sky);
                        RenderCommand::DrawIndexed(s.SkyArray, 3);
                        s.Stats.DrawCalls++;
                        RenderCommand::SetDepthLessEqual(false);
                        RenderCommand::SetDepthWrite(true);
                    }
                }
            }
        };
        auto transparentPass = [&] {
                {
                    RenderCommand::ScopedGpuPass gpuPass("GPU Transparent");
                    RenderCommand::SetDepthWrite(false);RenderCommand::SetBlending(true);
                    state->SelectOutputs(true,false);
                    DrawPass(s.Camera.VP,false,true);
                }
                if (!s.Bursts.empty())
                {
                    RenderCommand::ScopedGpuPass particlePass("GPU Particles");
                    if (s.ParticleCompute) {
                        std::vector<ParticleJob> jobs;
                        jobs.reserve(s.Bursts.size());
                        uint32_t offset=0;
                        for(const auto& b:s.Bursts) {
                            const auto& g=b.Graph;
                            jobs.push_back({{b.Origin,b.Age},{g.Speed,g.Lift,g.Gravity,g.Drag},
                                {float(b.Seed&65535)/65536.f,0,float(g.Sphere),0},{g.Lifetime,g.Interval,0,0},
                                {offset,g.Count,uint32_t(s.Bursts.size()),s.SubmittedParticles}});
                            offset+=g.Count;
                        }
                        // Camera-independent compacted streams survive subsequent views of the same simulation step.
                        if (jobs!=s.PreviousJobs) {
                            s.ParticleCompute->Simulate(jobs);
                            s.PreviousJobs=std::move(jobs);
                        }
                    }
                    s.VfxShader->Bind();
                    RenderCommand::SetCullFaces(false);
                    RenderCommand::SetDepthWrite(false);
                    RenderCommand::SetBlending(true);
                    const auto inv=s.Camera.InverseVP;
                    auto point=[&](float x,float y) { auto p=inv*glm::vec4(x,y,0,1); return glm::vec3(p)/p.w; };
                    auto right=glm::normalize(point(1,0)-point(0,0)), up=glm::normalize(point(0,1)-point(0,0));
                    std::array<uint32_t,ParticleStream::Emitters> order{};
                    for(uint32_t i=0;i<s.Bursts.size();++i) order[i]=i;
                    std::stable_sort(order.begin(),order.begin()+s.Bursts.size(),[&](auto a,auto b){
                        return (s.Camera.VP*glm::vec4(s.Bursts[a].Origin,1)).w>(s.Camera.VP*glm::vec4(s.Bursts[b].Origin,1)).w;
                    });
                    for (size_t i=0;i<s.Bursts.size();++i)
                    {
                        const auto& burst=s.Bursts[order[i]];
                        const auto& g=burst.Graph;
                        const glm::vec4 data[8]={
                            {burst.Origin,burst.Age},{g.Speed,g.Lift,g.Gravity,g.Drag},{g.Size,g.EndSize,g.Lifetime,g.Interval},
                            {float(burst.Seed&65535)/65536.f,float(g.Count),float(g.Sphere),float(g.Stretched)},
                            g.Color,g.EndColor,{right,0},{up,0}};
                        static_assert(sizeof(data)==sizeof(GpuWaterData));
                        s.WaterUBO->SetData(data,sizeof(data));
                        RenderCommand::GetRendererAPI().SetAdditive(g.Additive);
                        if (s.ParticleCompute) {
                            s.ParticleCompute->Draw(order[i]);
                            ++s.Stats.IndirectDrawCalls;
                        } else RenderCommand::DrawIndexedInstanced(s.WaterQuad,6,g.Count);
                        ++s.Stats.DrawCalls;
                        ++s.Stats.InstancedBatches;
                    }
                    RenderCommand::GetRendererAPI().SetAdditive(false);
                }
                RenderCommand::ScopedGpuPass pickingPass("GPU Transparent Picking");
                state->SelectOutputs(false,true);
                RenderCommand::SetBlending(false);
                DrawPass(s.Camera.VP,false,true,true);
        };
        auto waterPass = [&] {
                RenderCommand::ScopedGpuPass gpuPass("GPU Water");
                RenderCommand::SetDepthTest(true);
                RenderCommand::SetDepthWrite(false);
                RenderCommand::SetCullFaces(false);
                RenderCommand::SetBlending(true);
                state->SelectOutputs(true, true);
                s.Water->Bind();
                BindEnvironment(s.Water);
                for (const auto& w : s.WaterSurfaces) {
                    GpuWaterData wd{};
                    const glm::mat4 scale = glm::scale(glm::mat4(1.0f), glm::vec3(std::max(0.01f, w.Size.x), 1.0f, std::max(0.01f, w.Size.y)));
                    wd.Model = w.Transform * scale;
                    wd.ShallowAbsorption = glm::vec4(w.ShallowColor, std::max(0.05f, w.AbsorptionDepth));
                    wd.DeepFresnel = glm::vec4(w.DeepColor, std::max(1.0f, w.FresnelPower));
                    wd.WaveParams = glm::vec4(w.RippleScale, w.RippleSpeed, w.Time, w.RefractionStrength);
                    wd.EntitySize = glm::ivec4(w.EntityID, 0, 0, 0);
                    s.WaterUBO->SetData(&wd, sizeof(wd));
                    RenderCommand::DrawIndexed(s.WaterQuad, 6);
                    ++s.Stats.DrawCalls;
                    ++s.Stats.WaterDraws;
                }
                RenderCommand::SetBlending(false);
                RenderCommand::SetDepthWrite(true);
        };
        auto postPass = [&] {
            RenderCommand::ScopedGpuPass gpuPass("GPU PostProcess");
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
            stylized.VolumetricFogEnabled = s.Stats.TemporalVolumetricFogActive;
            stylized.VolFogAlbedo = s.VolumetricFog.Albedo;
            stylized.VolFogDensity = s.VolumetricFog.Density;
            stylized.VolFogAnisotropy = s.VolumetricFog.Anisotropy;
            stylized.VolFogMaxDistance = s.VolumetricFog.MaxDistance;
            stylized.VolFogTemporalBlend = s.VolumetricFog.TemporalBlend;
            if (!s.Lights.empty()) {
                stylized.PrimaryLightDir = glm::length(s.Lights[0].Direction) > 1e-5f
                    ? glm::normalize(s.Lights[0].Direction) : glm::vec3(0.0f, -1.0f, 0.0f);
                stylized.PrimaryLightColor = s.Lights[0].Color * std::min(s.Lights[0].Intensity, 4.0f);
            }
            stylized.AntiAliasingMode = env.AntiAliasingMode;
            stylized.TemporalBlend = env.TemporalBlend;
            stylized.Sharpness = env.Sharpness;
            stylized.FrameIndex = s.TemporalFrameIndex;
            stylized.CameraHistoryKey = s.ActiveHistoryKey;
            PostProcessPipeline::Get().Apply3D(*state, unjitteredVP, unjitteredInvVP, env.Exposure, env.Saturation, env.BloomStrength, s.Stats.EffectiveQuality >= 2 ? 0.f : env.AOStrength, stylized);
        };
        using Hook = TomCatModule::RenderPassHookPoint;
        const bool plugins = !ModuleSystem::Get().GetRenderPasses().empty();
        auto invoke = [&](Hook point) {
            if (!plugins) return;
            auto guard = RenderCommand::CaptureState();
            TomCatModule::RenderPassContextV1 context{};
            context.Width=viewportSize.x;
            context.Height=viewportSize.y;
            context.Hook=point;
            try {
                ModuleSystem::Get().ExecuteRenderPasses(point,context);
            } catch (const std::exception& ex) {
                TC_Core_Error("Plugin render pass threw exception at hook {0}: {1}", static_cast<int>(point), ex.what());
            } catch (...) {
                TC_Core_Error("Plugin render pass threw unknown exception at hook {0}", static_cast<int>(point));
            }
        };
        s.LastFrameGraphReport = {};
        s.LastRenderGraphReport = {};
        if (s.UseRenderGraph) {
            RenderGraph frame;
            using Format = FramebufferTextureFormat;
            auto depth = [&](const char* name, const Ref<Framebuffer>& fb) {
                return frame.ImportTexture(name,fb,{0,0,Format::DEPTH32F});
            };
            auto sun = depth("Cascades",s.ShadowTarget);
            auto spots = depth("SpotAtlas",s.SpotTarget);
            auto points = depth("PointAtlas",s.PointTarget);
            auto probes = frame.ImportTexture("ProbeAtlas",s.ProbeAtlasTarget);
            // The captured RenderState owns the external framebuffer including picking and depth.
            auto camera = frame.ImportTexture("CameraMRT",nullptr,{viewportSize.x,viewportSize.y});
            auto readLights = [&](RGPassBuilder& pass) {
                pass.Read(sun);
                if (s.SpotTarget) pass.Read(spots);
                if (s.PointTarget) pass.Read(points);
            };
            if (drawShadows) frame.AddPass("ShadowMaps",[&](RGPassBuilder& pass) {
                if (shadow >= 0) sun = pass.Write(sun,RGUsage::DepthWrite,RGLoadOp::Load);
                if (spotCount) spots = pass.Write(spots,RGUsage::DepthWrite,RGLoadOp::Load);
                if (pointShadowCount) points = pass.Write(points,RGUsage::DepthWrite,RGLoadOp::Load);
                pass.SetExecute([&](const RGPassContext&) { shadowPass(); });
            });
            if (captureProbes) frame.AddPass("ReflectionProbes",[&](RGPassBuilder& pass) {
                readLights(pass);
                probes = pass.Write(probes,RGUsage::ColorWrite,RGLoadOp::Load);
                pass.SetExecute([&](const RGPassContext&) { probePass(); });
            });
            auto cameraPass = [&](const char* name, bool lights, auto execute) {
                frame.AddPass(name,[&](RGPassBuilder& pass) {
                    if (lights) {
                        readLights(pass);
                        if (s.ProbeAtlasTarget) pass.Read(probes);
                    }
                    camera = pass.Write(camera,RGUsage::ColorWrite,RGLoadOp::Load);
                    pass.SetExecute([execute](const RGPassContext&) { execute(); });
                });
            };
            cameraPass("OpaqueSkyAndScreenLighting",true,opaquePass);
            if (plugins) {
                cameraPass("AfterOpaque",false,[&]{ invoke(Hook::AfterOpaque); });
                cameraPass("BeforeTransparent",false,[&]{ invoke(Hook::BeforeTransparent); });
            }
            if (s.HasTransparent) cameraPass("TransparentPicking",true,transparentPass);
            if (drawWater) cameraPass("Water",false,waterPass);
            if (plugins) cameraPass("BeforeTonemap",false,[&]{ invoke(Hook::BeforeTonemap); });
            if (b.Counts.y) cameraPass("PostProcess",false,postPass);
            if (plugins) cameraPass("AfterTonemap",false,[&]{ invoke(Hook::AfterTonemap); });
            std::string error;
            if (!frame.Compile(&error) || !frame.Execute())
                throw std::runtime_error("Frame graph failed: "+error);
            s.LastFrameGraphReport = frame.GetReport();
        } else {
            if (drawShadows) shadowPass();
            if (captureProbes) probePass();
            opaquePass();
            invoke(Hook::AfterOpaque);
            invoke(Hook::BeforeTransparent);
            if (s.HasTransparent) transparentPass();
            if (drawWater) waterPass();
            invoke(Hook::BeforeTonemap);
            if (b.Counts.y) postPass();
            invoke(Hook::AfterTonemap);
        }
        state.reset();
        s.Stats.CpuFlushMs += std::chrono::duration<float, std::milli>(Clock::now() - flushStarted).count();
        s.SubmitStarted = Clock::now();
        s.Queue.clear();
        s.WaterSurfaces.clear();
            s.Bursts.clear();
            s.SubmittedParticles=0;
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
        item.Lightmap = s.Surface.Lightmap;
        item.LightmapScaleOffset = s.Surface.LightmapScaleOffset;
        item.ProbeSH = s.Surface.ProbeSH;
        item.ProbeWeight = glm::clamp(s.Surface.ProbeWeight, 0.0f, 1.0f);
        item.WindParams = s.Surface.WindParams;
        item.WindDirection = s.Surface.WindDirection;
        item.HasGI = (item.Lightmap != nullptr) || (item.ProbeWeight > 1e-4f) || (item.WindParams.x > 1e-4f);
        if (item.HasGI) {
            uint64_t h = 14695981039346656037ULL;
            auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
            auto mixF = [&](float f) { uint32_t u = 0; std::memcpy(&u, &f, 4); mix(u); };
            mix(reinterpret_cast<uintptr_t>(item.Lightmap.get()));
            for (int c = 0; c < 4; ++c) mixF(item.LightmapScaleOffset[c]);
            mixF(item.ProbeWeight);
            if (item.ProbeWeight > 1e-4f) {
                for (int k = 0; k < 9; ++k) {
                    mixF(item.ProbeSH[k].r); mixF(item.ProbeSH[k].g); mixF(item.ProbeSH[k].b);
                }
            }
            for (int c = 0; c < 4; ++c) mixF(item.WindParams[c]);
            for (int c = 0; c < 3; ++c) mixF(item.WindDirection[c]);
            item.GIKey = h ? h : 1ULL;
        }
        s.HasMaterial |= (item.Material != nullptr) || bool(item.Skin) || item.HasGI;
        item.Particle=s.Surface.Particle; item.Additive=s.Surface.Additive || (s.Surface.Material && s.Surface.Material->Additive);
        const auto* material=item.Material.get();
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
    void Renderer3D::SetUseRenderGraph(bool enabled)
    {
        s.UseRenderGraph = enabled;
    }
    void Renderer3D::SetActiveHistoryKey(uint64_t cameraKey)
    {
        s.ActiveHistoryKey = cameraKey;
    }
    bool Renderer3D::IsUsingRenderGraph()
    {
        return s.UseRenderGraph;
    }
    RGCompileReport Renderer3D::GetLastFrameGraphReport()
    {
        return s.LastFrameGraphReport;
    }
    RGCompileReport Renderer3D::GetLastRenderGraphReport()
    {
        return s.LastRenderGraphReport;
    }
    glm::vec2 Renderer3D::ComputeHaltonJitter(uint32_t frameIndex, glm::uvec2 viewportSize)
    {
        if (viewportSize.x == 0 || viewportSize.y == 0) return glm::vec2(0.0f);
        auto halton = [](uint32_t idx, uint32_t base) -> float {
            float f = 1.0f, r = 0.0f;
            while (idx > 0) {
                f /= static_cast<float>(base);
                r += f * static_cast<float>(idx % base);
                idx /= base;
            }
            return r;
        };
        const uint32_t sampleIdx = (frameIndex % 16u) + 1u;
        const float jx = (halton(sampleIdx, 2u) - 0.5f) * (2.0f / static_cast<float>(viewportSize.x));
        const float jy = (halton(sampleIdx, 3u) - 0.5f) * (2.0f / static_cast<float>(viewportSize.y));
        return { jx, jy };
    }
    void Renderer3D::InvalidateTemporalHistory()
    {
        s.TemporalFrameIndex = 0;
        PostProcessPipeline::Get().ResetTemporalHistory();
    }
    void Renderer3D::InvalidateReflectionProbes()
    {
        for (auto& slot : s.CapturedProbes)
            slot = {};
    }
} // namespace TomCat
