#include "tcpch.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Renderer/Shader.h"
#include "TomCat/Renderer/UniformBuffer.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/Framebuffer.h"
#include "TomCat/Renderer/Frustum.h"
#include "TomCat/Renderer/GpuScene.h"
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
        };
        struct Submission
        {
            Ref<Mesh> Geometry;
            Ref<Texture2D> Texture;
            InstanceData Instance;
            RenderBounds Bounds;
            bool Cast, Cull, MainCull, Mirrored;
            uint16_t Depth;
            unsigned Lod = 0;
        };
        struct Data
        {
            Ref<Shader> Lit, Depth, Sky;
            Ref<UniformBuffer> CameraUBO, LightingUBO;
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
            std::vector<Submission> Queue;
            GpuSceneCache* GpuCache = nullptr;
            struct Batch {
                uint32_t First{}, Count{}, Slots{};
                bool Cull{}, MainCull{}, Mirrored{};
                std::array<Texture2D*,16> Textures{};
            };
            std::vector<Batch> GpuBatches;
            std::vector<std::pair<bool,GpuCountReadback>> PendingCounts;
            bool GpuReady = false;
            Renderer3D::Statistics Stats;
            Ref<Framebuffer> ShadowTarget;
            Ref<VertexArray> SkyArray;
            Ref<Texture2D> WhiteTexture;
        } s;
        const std::string Blocks = R"GLSL(
layout(std140, binding=0) uniform Camera { mat4 u_VP; mat4 u_InverseVP; vec4 u_CameraPosition; };

struct Light { vec4 positionType; vec4 directionRange; vec4 colorIntensity; vec4 cone; };
layout(std140, binding=2) uniform Lighting {
 mat4 u_ShadowVP; vec4 u_Sky; vec4 u_Ground; vec4 u_Environment; vec4 u_Shadow;
 ivec4 u_Counts; Light u_Lights[16];
};
)GLSL";
        const std::string EnvironmentFunctions = R"GLSL(
layout(binding=1) uniform sampler2D u_Panorama;
const float PI=3.14159265359;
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
        const std::string MeshVertex = R"GLSL(
layout(location=0) in vec3 a_Position;
layout(location=1) in vec3 a_Normal;
layout(location=2) in vec2 a_UV;
layout(location=3) in mat4 a_Model;
layout(location=7) in vec4 a_Color;
layout(location=8) in vec4 a_Params;
layout(location=9) in vec4 a_Emission;
layout(location=10) in ivec4 a_Entity;
layout(location=3) flat out vec4 u_Color;
layout(location=4) flat out vec4 u_Params;
layout(location=5) flat out vec4 u_Emission;
layout(location=6) flat out ivec4 u_Entity;
layout(location=0) out vec3 v_Position;
layout(location=1) out vec3 v_Normal;
layout(location=2) out vec2 v_UV;
void main() {
 vec4 w=a_Model*vec4(a_Position,1);
 mat3 basis=mat3(a_Model);
 v_Normal=abs(determinant(basis))>1e-8 ? transpose(inverse(basis))*a_Normal : a_Normal;
 v_Position=w.xyz; v_UV=a_UV;
 u_Color=a_Color; u_Params=a_Params; u_Emission=a_Emission; u_Entity=a_Entity;
 gl_Position=u_VP*w;
}
)GLSL";
        const std::string LitFragment = R"GLSL(
layout(location=0) in vec3 v_Position;
layout(location=1) in vec3 v_Normal;
layout(location=2) in vec2 v_UV;
layout(location=0) out vec4 color;
layout(location=1) out int entity;
layout(location=3) flat in vec4 u_Color;
layout(location=4) flat in vec4 u_Params;
layout(location=5) flat in vec4 u_Emission;
layout(location=6) flat in ivec4 u_Entity;
layout(binding=0) uniform sampler2D u_ShadowMap;
vec3 fresnel(float h,vec3 f0) { return f0+(1.0-f0)*pow(1.0-clamp(h,0.0,1.0),5.0); }
float visibility(vec3 n,vec3 l) {
 if(u_Shadow.x<0.5 || u_Entity.y==0) return 1.0;
 vec4 clip=u_ShadowVP*vec4(v_Position,1);
 vec3 p=clip.xyz/clip.w*0.5+0.5;
 if(any(lessThan(p,vec3(0)))||any(greaterThan(p,vec3(1)))) return 1.0;
 float bias=u_Shadow.y*max(0.2,1.0-dot(n,l)), sum=0.0;
 for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++) {
  vec2 uv=p.xy+vec2(x,y)*u_Shadow.z;
  sum += (any(lessThan(uv,vec2(0)))||any(greaterThan(uv,vec2(1)))) ? 1.0 :
    (p.z-bias<=texture(u_ShadowMap,uv).r ? 1.0:0.0);
 }
 return sum/9.0;
}
void main() {
 vec4 base=u_Color;
 vec2 uvDx=dFdx(v_UV), uvDy=dFdy(v_UV);
 if(u_Params.w>=0.0) base*=sampleAlbedo(int(u_Params.w),v_UV,uvDx,uvDy);
 vec3 n=normalize(v_Normal), v=normalize(u_CameraPosition.xyz-v_Position);
 float nv=max(dot(n,v),0.001), metal=clamp(u_Params.x,0.0,1.0), rough=clamp(u_Params.y,0.045,1.0);
 float a=rough*rough, a2=a*a;
 vec3 f0=mix(vec3(0.04),base.rgb,metal), result=vec3(0);
 for(int i=0;i<16;i++) {
  if(i>=u_Counts.x) break;
  Light light=u_Lights[i]; vec3 l=-light.directionRange.xyz; float atten=1.0;
  if(light.positionType.w>0.5) {
   vec3 delta=light.positionType.xyz-v_Position; float dist=length(delta);
   l=delta/max(dist,0.0001);
   float cutoff=pow(clamp(1.0-pow(dist/light.directionRange.w,4.0),0.0,1.0),2.0);
   atten=cutoff/max(dist*dist,0.01);
   if(light.positionType.w>1.5)
    atten*=smoothstep(light.cone.y,light.cone.x,dot(-l,light.directionRange.xyz));
  }
  float nl=max(dot(n,l),0.0); vec3 h=normalize(v+l);
  float nh=max(dot(n,h),0.0), hv=max(dot(h,v),0.0);
  float denom=nh*nh*(a2-1.0)+1.0;
  float d=a2/max(PI*denom*denom,0.000001);
  float k=(rough+1.0)*(rough+1.0)/8.0;
  float g=(nv/(nv*(1.0-k)+k))*(nl/(nl*(1.0-k)+k));
  vec3 f=fresnel(hv,f0);
  vec3 brdf=(1.0-f)*(1.0-metal)*base.rgb/PI + d*g*f/max(4.0*nv*nl,0.0001);
  float shadow=i==int(u_Shadow.w)?visibility(n,l):1.0;
  result+=brdf*light.colorIntensity.rgb*light.colorIntensity.a*nl*atten*shadow;
 }
 // Deterministic cosine / GGX importance sampling of the environment. No stale probe cache
 // when a panorama, its import revision, rotation or procedural sky changes in the editor.
 vec3 diffuse=vec3(0), specular=vec3(0);
 for(int i=0;i<32;i++) {
  float x=(float(i)+0.5)/32.0, y=fract(float(i)*0.61803398875);
  float phi=2.0*PI*y;
  vec3 l=basisDirection(n,vec3(sqrt(x)*cos(phi),sqrt(x)*sin(phi),sqrt(1.0-x)));
  diffuse+=environment(l);
  float ct=sqrt((1.0-x)/(1.0+(a2-1.0)*x)), st=sqrt(max(0.0,1.0-ct*ct));
  vec3 h=basisDirection(n,vec3(st*cos(phi),st*sin(phi),ct));
  l=reflect(-v,h);
  float nl=max(dot(n,l),0.0), nh=max(dot(n,h),0.0001), vh=max(dot(v,h),0.0);
  if(nl>0.0) {
   float k=a*0.5;
   float g=(nv/(nv*(1.0-k)+k))*(nl/(nl*(1.0-k)+k));
   specular+=environment(l)*fresnel(vh,f0)*g*vh/max(nh*nv,0.0001);
  }
 }
 vec3 f=fresnel(nv,f0);
 result+=((1.0-f)*(1.0-metal)*base.rgb*diffuse+specular)/32.0*u_Ground.a*u_Params.z;
 result+=u_Emission.rgb;
 color=vec4(displayColor(result),base.a); entity=u_Entity.x;
}
)GLSL";
        void CollectGpuCounts(bool wait) {
            for (auto it = s.PendingCounts.begin(); it != s.PendingCounts.end();) {
                auto &[shadow, read] = *it;
                auto ready = read(wait);
                if (!ready) {
                    ++it;
                    continue;
                }
                const auto &counts = *ready;
                if (shadow) {
                    s.Stats.ShadowVisibleCount += counts.Visible;
                    s.Stats.ShadowTriangles += counts.Triangles;
                } else {
                    s.Stats.MainVisibleCount += counts.Visible;
                    s.Stats.MeshCount += counts.Visible;
                    s.Stats.MainTriangles += counts.Triangles;
                    for (unsigned l = 0; l < 4; ++l)
                        s.Stats.MainLodCounts[l] += counts.Lod[l];
                }
                it = s.PendingCounts.erase(it);
            }
        }
        void Begin(const glm::mat4 &vp, const glm::vec3 &position)
        {
            s.SubmitStarted = Clock::now();
            CollectGpuCounts(false);
            s.GpuCache = nullptr;
            s.GpuReady = false;
            s.Camera = {vp, glm::inverse(vp), glm::vec4(position, 1)};
            s.Queue.clear();
            s.Lights = {Renderer3D::Light{}};
            s.Environment = {};
            s.Surface = {};
        }
        glm::mat4 ShadowProjection(const Renderer3D::Light& light)
        {
            const float extent = std::max(light.ShadowExtent, 1.f);
            const glm::vec3 center(s.Camera.Position);
            const glm::vec3 direction = glm::length(light.Direction) > 1e-6f ? glm::normalize(light.Direction) : glm::vec3(0,-1,0);
            const glm::vec3 up = std::abs(direction.y) > .99f ? glm::vec3(1,0,0) : glm::vec3(0,1,0);
            return glm::ortho(-extent, extent, -extent, extent, .1f, extent * 4)
                * glm::lookAt(center - direction * extent * 2.f, center, up);
        }
        void BindEnvironment(const Ref<Shader>& shader)
        {
            shader->SetInt("u_Panorama", 1);
            (s.Environment.Panorama ? s.Environment.Panorama : s.WhiteTexture)->Bind(1);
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
            s.InstanceBuffer->SetData(s.Instances.data(), static_cast<uint32_t>(s.Instances.size() * sizeof(InstanceData)));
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

        bool PrepareGpuScene() {
            auto *cache = s.GpuCache;
            if (!cache || cache->Unavailable || s.Queue.size() < 100000)
                return false;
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
            for (const auto &item : s.Queue) {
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
            if (!stream.Supports(s.Queue.size(), vertices, indices))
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
            const size_t n = s.Queue.size();
            const bool resize = cache->Objects.size() != n;
            if (resize) {
                stream.Resize(n);
                cache->Objects.resize(n);
            }
            s.GpuBatches.clear();
            size_t firstDirty = n, lastDirty = 0;
            auto upload = [&]() {
                if (firstDirty < n) {
                    stream.Update(
                        firstDirty,
                        std::span<const GpuObject>(cache->Objects).subspan(firstDirty, lastDirty - firstDirty + 1));
                    s.Stats.GpuObjectUpdates += static_cast<uint32_t>(lastDirty - firstDirty + 1);
                    firstDirty = n;
                }
            };
            for (uint32_t i = 0; i < n; ++i) {
                const auto &item = s.Queue[i];
                auto *texture = item.Texture.get();
                auto *batch = s.GpuBatches.empty() ? nullptr : &s.GpuBatches.back();
                int slot = -1;
                if (batch && texture)
                    slot = static_cast<int>(
                        std::find(batch->Textures.begin(), batch->Textures.begin() + batch->Slots, texture) -
                        batch->Textures.begin());
                if (!batch || batch->Cull != item.Cull || batch->MainCull != item.MainCull ||
                    batch->Mirrored != item.Mirrored || slot == int(s.AlbedoSlots)) {
                    batch = &s.GpuBatches.emplace_back();
                    batch->First = i;
                    batch->Cull = item.Cull;
                    batch->MainCull = item.MainCull;
                    batch->Mirrored = item.Mirrored;
                    slot = texture ? 0 : -1;
                }
                if (texture && slot == int(batch->Slots))
                    batch->Textures[batch->Slots++] = texture;
                ++batch->Count;
                const auto &g = cache->Geometry[lookup.at(item.Geometry.get())];
                GpuObject record;
                record.Instance = item.Instance;
                record.Instance.Params.w = float(slot);
                record.Center = glm::vec4(item.Bounds.Center, 0);
                record.Extent = glm::vec4(item.Bounds.Extent, 0);
                record.First = g.First;
                record.Count = g.Count;
                record.Draw = {g.BaseVertex, item.Geometry->GetLodCount(), item.Cast ? 1u : 0u,
                               item.Bounds.Valid ? 1u : 0u};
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
        void AddOccluder(const Submission &item, GpuCullView &view) {
            glm::vec3 lo, hi;
            if (!item.Geometry->GetBounds(lo, hi))
                return;
            const auto m = view.VP * item.Instance.Model;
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
            GpuCullView view;
            view.VP = vp;
            const auto size = RenderCommand::GetRendererAPI().GetViewportSize();
            view.Info = {std::max(1u, size.x), std::max(1u, size.y), static_cast<unsigned>(s.Queue.size()),
                         shadow ? 1u : 0u};
            // Rank by approximate projected radius first; only project faces of the largest cubes.
            std::array<std::pair<float, const Submission *>, 16> candidates{};
            for (const auto &item : s.Queue) {
                if (!item.Geometry->IsSolidCube() || !item.Bounds.Valid || (shadow && !item.Cast))
                    continue;
                const auto clip = vp * glm::vec4(item.Bounds.Center, 1);
                if (clip.w <= 0)
                    continue;
                const float score = glm::dot(item.Bounds.Extent, item.Bounds.Extent) / (clip.w * clip.w);
                if (score <= candidates.back().first)
                    continue;
                auto it = std::lower_bound(candidates.begin(), candidates.end(), score,
                                           [](const auto &a, float b) { return a.first > b; });
                std::move_backward(it, candidates.end() - 1, candidates.end());
                *it = {score, &item};
            }
            for (auto &c : candidates)
                if (c.second)
                    AddOccluder(*c.second, view);
            s.PendingCounts.emplace_back(shadow, stream.Dispatch(view));
            if (!shadow)
                for (unsigned i = 0; i < s.AlbedoSlots; ++i)
                    s.WhiteTexture->Bind(i + 2);
            for (auto &batch : s.GpuBatches) {
                if (!shadow)
                    for (unsigned i = 0; i < batch.Slots; ++i)
                        batch.Textures[i]->Bind(i + 2);
                const bool cull = shadow ? batch.Cull : batch.MainCull;
                RenderCommand::SetCullFaces(cull);
                if (cull)
                    RenderCommand::SetFrontClockwise((glm::determinant(vp) > 0) != batch.Mirrored);
                const uint32_t calls = stream.Draw(batch.First, batch.Count);
                s.Stats.IndirectDrawCalls += calls;
                s.Stats.DrawCalls += calls;
                (shadow ? s.Stats.ShadowDrawCalls : s.Stats.MainDrawCalls) += calls;
            }
            RenderCommand::SetCullFaces(false);
        }

        void DrawPass(const glm::mat4 &vp, bool shadow) {
            if (s.GpuReady) {
                DrawGpuScene(vp, shadow);
                return;
            }
            const Frustum frustum(vp);
            const bool clockwise = glm::determinant(vp) > 0;
            s.Visible.clear();
            glm::uvec2 viewport{};
            for (auto &item : s.Queue) {
                if ((shadow && !item.Cast) || !frustum.Intersects(item.Bounds))
                    continue;
                const unsigned levels = item.Geometry->GetLodCount();
                if (levels > 1) {
                    if (!viewport.x)
                        viewport = RenderCommand::GetRendererAPI().GetViewportSize();
                    item.Lod = SelectLod(item.Bounds, vp, viewport, levels);
                    if (item.Lod == levels)
                        continue;
                }
                if (!shadow)
                    ++s.Stats.MainLodCounts[item.Lod];
                s.Visible.push_back(&item);
            }
            const auto count = static_cast<uint32_t>(s.Visible.size());
            if (shadow)
                s.Stats.ShadowVisibleCount += count;
            else {
                s.Stats.MainVisibleCount += count;
                s.Stats.MeshCount += count;
            }
            auto group = [shadow](const Submission *item) {
                const bool cull = shadow ? item->Cull : item->MainCull;
                return std::tuple{cull, cull && item->Mirrored, reinterpret_cast<uintptr_t>(item->Geometry.get()),
                                  item->Lod};
            };
            std::stable_sort(s.Visible.begin(), s.Visible.end(), [&](const Submission *a, const Submission *b) {
                if (group(a) != group(b))
                    return group(a) < group(b);
                if (shadow)
                    return false;
                if (a->Texture != b->Texture)
                    return std::less<Texture2D *>{}(a->Texture.get(), b->Texture.get());
                return a->Depth < b->Depth;
            });
            if (!shadow && count)
                for (uint32_t i = 0; i < s.AlbedoSlots; ++i)
                    s.WhiteTexture->Bind(i + 2);
            for (size_t begin = 0; begin < s.Visible.size();) {
                const auto *first = s.Visible[begin];
                uint32_t used = 0;
                std::array<Texture2D *, 16> textures{};
                s.Instances.clear();
                size_t end = begin;
                while (end < s.Visible.size() && group(s.Visible[end]) == group(first)) {
                    const auto *item = s.Visible[end];
                    int slot = -1;
                    if (!shadow && item->Texture) {
                        const auto it = std::find(textures.begin(), textures.begin() + used, item->Texture.get());
                        slot = static_cast<int>(it - textures.begin());
                        if (slot == used) {
                            if (used == s.AlbedoSlots)
                                break;
                            textures[used++] = item->Texture.get();
                        }
                    }
                    s.Instances.push_back(item->Instance);
                    s.Instances.back().Params.w = float(slot);
                    ++end;
                }
                if (!shadow) {
                    for (uint32_t i = 0; i < used; ++i)
                        textures[i]->Bind(i + 2);
                }
                UploadInstances();
                const bool cull = shadow ? first->Cull : first->MainCull;
                RenderCommand::SetCullFaces(cull);
                if (cull)
                    RenderCommand::SetFrontClockwise(clockwise != first->Mirrored);
                const auto indices = first->Geometry->GetIndexCount(first->Lod);
                (shadow ? s.Stats.ShadowTriangles : s.Stats.MainTriangles) += uint64_t(indices / 3) * (end - begin);
                RenderCommand::DrawIndexedInstanced(first->Geometry->GetInstancedArray(s.InstanceBuffer, first->Lod),
                                                    indices, static_cast<uint32_t>(end - begin));
                ++s.Stats.DrawCalls;
                if (shadow)
                    ++s.Stats.ShadowDrawCalls;
                else
                    ++s.Stats.MainDrawCalls;
                if (end - begin > 1)
                    ++s.Stats.InstancedBatches;
                begin = end;
            }
            RenderCommand::SetCullFaces(false);
        }
    } // namespace
    void Renderer3D::Init()
    {
        if (s.Lit)
            return;
        constexpr uint32_t reservedTextureSlots = 2; // Shadow map and environment panorama.
        const uint32_t maxTextureSlots = RHI::RenderDevice::Get().Capabilities().MaxTextureSlots;
        if (maxTextureSlots <= reservedTextureSlots)
            throw std::runtime_error("Renderer3D requires at least 3 texture slots for shadow, environment and albedo");
        s.AlbedoSlots = std::min(16u, maxTextureSlots - reservedTextureSlots);
        auto state = RenderCommand::CaptureState();
        const std::string header = "#version 450 core\n";
        s.Lit = Shader::Create("TomCat.Renderer3D.PBR", header + Blocks + MeshVertex,
                               header + Blocks + EnvironmentFunctions + AlbedoSampler(s.AlbedoSlots) + LitFragment);
        s.Depth = Shader::Create("TomCat.Renderer3D.Shadow", header + Blocks + R"GLSL(
 layout(location=0) in vec3 a_Position;
 layout(location=3) in mat4 a_Model;
 void main(){gl_Position=u_ShadowVP*a_Model*vec4(a_Position,1);}
 )GLSL",
                                 header + "void main(){}\n");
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
    const glm::mat4& Renderer3D::GetViewProjection() { return s.Camera.VP; }

    std::optional<glm::mat4> Renderer3D::GetShadowViewProjection()
    {
        for (size_t i = 0; i < std::min(s.Lights.size(), size_t(MaxLights)); ++i) {
            const auto& light = s.Lights[i];
            if (light.Type == 0 && light.CastShadows && light.Intensity > 0) return ShadowProjection(light);
        }
        return std::nullopt;
    }
    void Renderer3D::SetGpuSceneCache(GpuSceneCache* cache) { s.GpuCache = cache; }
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
        if (s.Queue.empty() && !s.Environment.ShowSky) return;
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
        b.Counts.x = static_cast<int>(std::min(s.Lights.size(), size_t(MaxLights)));
        int shadow = -1;
        for (int i = 0; i < b.Counts.x; i++)
        {
            const auto &l = s.Lights[i];
            auto &g = b.Lights[i];
            glm::vec3 direction = glm::length(l.Direction) > 1e-6f ? glm::normalize(l.Direction) : glm::vec3(0, -1, 0);
            g.PositionType = glm::vec4(l.Position, float(l.Type));
            g.DirectionRange = glm::vec4(direction, std::max(l.Range, 0.01f));
            g.ColorIntensity = glm::vec4(l.Color, std::max(l.Intensity, 0.0f));
            float outer = glm::clamp(l.OuterAngle, 0.1f, 89.0f), inner = glm::clamp(l.InnerAngle, 0.0f, outer - 0.01f);
            g.Cone = {cos(glm::radians(inner)), cos(glm::radians(outer)), 0, 0};
            if (shadow < 0 && l.Type == 0 && l.CastShadows && l.Intensity > 0)
            {
                shadow = i;
                b.ShadowVP = ShadowProjection(l);
                b.Shadow = {1, std::max(l.ShadowBias, 0.0f), 1.0f / ShadowSize, float(i)};
            }
        }
        s.CameraUBO->SetData(&s.Camera, sizeof(s.Camera));
        s.LightingUBO->SetData(&b, sizeof(b));
        s.GpuReady = PrepareGpuScene();
        if (shadow >= 0 && !s.Queue.empty())
        {
            s.ShadowTarget->Bind();
            s.ShadowTarget->ClearDepth();
            s.Depth->Bind();
            DrawGroup group;
            DrawPass(b.ShadowVP, true);
        }
        state->RestoreTarget();
        {
            DrawGroup mainPass;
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
            s.Lit->Bind();
            BindEnvironment(s.Lit);
            std::array<int, 16> slots{};
            std::iota(slots.begin(), slots.end(), 2);
            s.Lit->SetIntArray("u_Albedos", slots.data(), s.AlbedoSlots);
            s.Lit->SetInt("u_ShadowMap", 0);
            s.ShadowTarget->BindDepthAttachment(0);
            DrawPass(s.Camera.VP, false);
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
        item.Texture = useTexture ? texture : nullptr;
        item.Cast = s.Surface.CastShadows;
        item.Cull = mesh->IsClosedPrimitive() && !s.Surface.DoubleSided;
        item.Mirrored = item.Cull && glm::determinant(glm::mat3(transform)) < 0;
        glm::vec3 lo, hi;
        if (mesh->GetBounds(lo, hi)) item.Bounds = RenderBounds::Transform(lo, hi, transform);
        // Preserve interior views in existing scenes when the camera enters a closed primitive.
        item.MainCull = item.Cull && item.Bounds.Valid && glm::any(glm::greaterThan(
            glm::abs(glm::vec3(s.Camera.Position) - item.Bounds.Center), item.Bounds.Extent));
        const auto clip = s.Camera.VP * glm::vec4(item.Bounds.Center, 1);
        const float depth = clip.w > 0 ? clip.z / clip.w : -1;
        item.Depth = std::isfinite(depth) ? uint16_t((glm::clamp(depth, -1.f, 1.f) + 1.f) * 32767.f) : 0;
        ++s.Stats.SubmittedSubmeshes;
        auto &m = item.Instance;
        m.Model = transform;
        m.Color = color;
        m.Params = {s.Surface.Metallic, s.Surface.Roughness, s.Surface.AmbientOcclusion, item.Texture ? 1.0f : 0.0f};
        m.Emission = glm::vec4(s.Surface.Emission, 0);
        m.Entity = {entityID, s.Surface.ReceiveShadows ? 1 : 0, 0, 0};
        s.Queue.push_back(std::move(item));
    }
    void Renderer3D::DrawModel(const Ref<Model> &model, const glm::mat4 &transform, int entityID, const glm::vec4 &tint,
                               const Ref<Texture2D> &texture)
    {
        if (model)
            for (const auto &part : model->GetSubmeshes())
                DrawMesh(part.Mesh, transform, texture ? texture : part.DiffuseTexture, part.DiffuseColor * tint,
                         texture || part.UseTexture, entityID);
    }
    void Renderer3D::ResetStats()
    {
        s.Stats = {};
        s.PendingCounts.clear();
    }
    Renderer3D::Statistics Renderer3D::GetStats()
    {
        CollectGpuCounts(true);
        return s.Stats;
    }
} // namespace TomCat
