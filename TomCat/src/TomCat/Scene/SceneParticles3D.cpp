#include "tcpch.h"
#include "Scene.h"
#include "Entity.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Renderer/MaterialCache.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/Renderer3D.h"
#include <glm/gtc/constants.hpp>

namespace TomCat {
    namespace {
        float Random01(uint32_t& state) {
            state=1664525u*state+1013904223u;
            return float(state>>8)*(1.f/16777216.f);
        }
        ParticleSystem3D::Particle Spawn(const ParticleSystem3D& e, uint32_t& seed, const glm::mat4* world) {
            const float az=Random01(seed)*glm::two_pi<float>();
            const float z=e.Shape==2?Random01(seed):e.Shape==3?
                glm::mix(std::cos(glm::radians(std::clamp(e.ConeAngle,0.f,179.f))),1.f,Random01(seed)):2*Random01(seed)-1;
            const float r=std::sqrt(std::max(0.f,1-z*z));
            glm::vec3 direction{std::cos(az)*r,std::sin(az)*r,z},offset{0};
            if(e.Shape==1 || e.Shape==2 || e.Shape==3)
                offset=direction*std::cbrt(Random01(seed))*e.Radius;
            if(e.Shape==4)
                offset=(glm::vec3(Random01(seed),Random01(seed),Random01(seed))*2.f-1.f)*e.Radius;
            const float speedVar = e.SpeedVariance > 0.f ? (Random01(seed) * 2.f - 1.f) * e.SpeedVariance : 0.f;
            const float lifeVar = e.LifetimeVariance > 0.f ? (Random01(seed) * 2.f - 1.f) * e.LifetimeVariance : 0.f;
            const float sizeVar = e.SizeVariance > 0.f ? (Random01(seed) * 2.f - 1.f) * e.SizeVariance : 0.f;
            const float maxAge = std::max(0.01f, e.Lifetime + lifeVar);
            const float sizeScale = std::max(0.05f, 1.0f + sizeVar);
            glm::vec3 vel = direction * (e.Speed + speedVar);
            if (world) {
                offset = glm::vec3((*world) * glm::vec4(offset, 1.0f));
                glm::mat3 rot(1.0f);
                for (int col = 0; col < 3; ++col) {
                    const glm::vec3 axis = glm::vec3((*world)[col]);
                    const float len = glm::length(axis);
                    rot[col] = len > 1e-6f ? (axis / len) : glm::vec3(col == 0, col == 1, col == 2);
                }
                vel = rot * vel;
            }
            const float initialRot = std::abs(e.AngularVelocity) > 1e-4f ? Random01(seed) * glm::two_pi<float>() : 0.0f;
            return { offset, vel, 0.0f, maxAge, sizeScale, initialRot };
        }
        glm::vec3 WorldPoint(const glm::mat4& inverseVP,glm::vec2 xy) {
            auto h=inverseVP*glm::vec4(xy,0,1);
            return glm::vec3(h)/h.w;
        }
    }
    void Scene::UpdateParticles3D(float delta,bool editor) {
        if(!std::isfinite(delta) || delta<0) return;
        for(auto raw:m_Registry.view<ParticleSystem3D>()) {
            auto& e=m_Registry.get<ParticleSystem3D>(raw);
            Entity entity(raw,this);
            if(!e.Enabled || (editor ? ((!e.Preview && entity.GetUUID()!=m_EditorPreviewEntity) || !IsVisibleInEditorScene(entity)) : !IsActiveInHierarchy(entity))) continue;
            auto& state=e.Runtime;
            const float dt=editor?std::min(delta,.1f):delta;
            const auto limit=static_cast<size_t>(std::clamp(e.MaxParticles,0,100000));
            const float drag=std::exp(-std::max(0.f,e.Drag)*dt);
            const float angVel = glm::radians(e.AngularVelocity);
            for(auto& particle:state.Live) {
                particle.Age+=dt;
                const float life = std::max(0.0001f, particle.MaxAge);
                if(particle.Age>=life) continue;
                particle.Velocity=particle.Velocity*drag+e.Gravity*dt;
                particle.Position+=particle.Velocity*dt*glm::mix(1.f,e.EndSpeed,particle.Age/life);
                particle.Rotation+=angVel*dt;
            }
            std::erase_if(state.Live,[](const auto& p){return p.Age>=std::max(0.0001f,p.MaxAge);});
            if(state.Live.size()>limit) state.Live.resize(limit);
            if(!e.Emitting) {state.Started=false;state.Accumulator=0;state.Elapsed=0.f;continue;}
            if(!e.Loop) {
                state.Elapsed += dt;
                if(state.Elapsed > std::max(0.001f, e.Duration)) {
                    if(state.Started) continue;
                }
            }
            const glm::mat4 world = e.WorldSpace && entity.HasComponent<Transform>()
                ? GetRuntimeRenderTransform(entity.GetUUID()) : glm::mat4(1.0f);
            const glm::mat4* worldPtr = e.WorldSpace ? &world : nullptr;
            state.Accumulator+=double(std::clamp(e.Rate,0.f,1e6f))*dt;
            const double whole=std::floor(state.Accumulator);
            state.Accumulator-=whole;
            size_t count=size_t(std::min(whole+(!state.Started?std::max(0,e.Burst):0),double(limit-state.Live.size())));
            state.Started=true;
            for(size_t i=0;i<count;++i) state.Live.push_back(Spawn(e,state.Random,worldPtr));
        }

        // Advance TrailRenderer3D ribbons.
        for (auto raw : m_Registry.view<ID, Transform, TrailRenderer3D>()) {
            Entity entity(raw, this);
            auto& tr = m_Registry.get<TrailRenderer3D>(raw);
            if (!tr.Enabled || (editor ? !IsVisibleInEditorScene(entity) : !IsActiveInHierarchy(entity))) continue;
            const float dt = editor ? std::min(delta, 0.1f) : delta;
            const float maxTime = std::max(0.01f, tr.Time);
            for (auto& pt : tr.Runtime.Points) pt.Age += dt;
            std::erase_if(tr.Runtime.Points, [maxTime](const auto& pt) { return pt.Age >= maxTime; });
            if (!tr.Emitting) continue;
            const glm::vec3 pos = glm::vec3(GetRuntimeRenderTransform(entity.GetUUID())[3]);
            const float minDist = std::max(0.001f, tr.MinVertexDistance);
            if (tr.Runtime.Points.empty() || glm::length(pos - tr.Runtime.Points.back().Position) >= minDist) {
                tr.Runtime.Points.push_back({ pos, 0.0f });
                if (tr.Runtime.Points.size() > 512)
                    tr.Runtime.Points.erase(tr.Runtime.Points.begin());
            }
        }
    }
    void Scene::SubmitParticles3D(bool editor) {
        const auto view=m_Registry.view<ID,Transform,ParticleSystem3D>();
        const auto trailView = m_Registry.view<ID, Transform, TrailRenderer3D>();
        if(view.begin()==view.end() && trailView.begin()==trailView.end()) return;
        const auto inverseVP=glm::inverse(Renderer3D::GetViewProjection());
        const auto center=WorldPoint(inverseVP,{0,0});
        const auto right=glm::normalize(WorldPoint(inverseVP,{1,0})-center);
        const auto up=glm::normalize(WorldPoint(inverseVP,{0,1})-center);
        const auto normal=glm::normalize(glm::cross(right,up));
        const glm::vec3 camPos = Renderer3D::GetCameraPosition();
        for(auto raw:view) {
            auto& e=view.get<ParticleSystem3D>(raw);
            Entity entity(raw,this);
            if(!e.Enabled || (editor?((!e.Preview && entity.GetUUID()!=m_EditorPreviewEntity) || !IsVisibleInEditorScene(entity)):!IsActiveInHierarchy(entity))) continue;
            auto& runtime=e.Runtime;
            if(runtime.Live.empty()) continue;
            if(!runtime.Material) runtime.Material=CreateRef<PBRMaterial3D>();
            auto& material=*runtime.Material;
            material.Mode=RenderMode3D::Transparent;material.DoubleSided=true;
            const int columns=std::clamp(e.Columns,1,256),rows=std::clamp(e.Rows,1,256);
            material.UVScaleOffset={1.f/columns,1.f/rows,0,0};
            auto& assets = AssetManager::Get();
            const auto revision = assets.GetTextureCacheRevision();
            if (runtime.ResolvedTexture != e.Texture || runtime.TextureCacheRevision != revision) {
                material.Albedo = uint64_t(e.Texture) ? assets.LoadTexture(e.Texture) : nullptr;
                runtime.ResolvedTexture = e.Texture;
                runtime.TextureCacheRevision = revision;
            }
            Ref<Mesh> geometry;
            if(e.RenderMode==2) {
                runtime.Geometry.MeshHandle=e.MeshAsset;
                runtime.Geometry.PrimitiveType=int(MeshPrimitive::Cube);
                m_RenderCache.ResolveGeometry(runtime.Geometry);
                geometry=runtime.Geometry.MeshAsset;
                if(!geometry && runtime.Geometry.Model)
                    geometry=runtime.Geometry.Model->GetParticleGeometry(e.MeshAsset);
            } else geometry=Mesh::GetSharedPrimitive(MeshPrimitive::Quad);
            if(!geometry) continue;
            const auto world=GetRuntimeRenderTransform(entity.GetUUID());
            Renderer3D::Surface surface;
            surface.Particle=true;surface.Additive=e.Additive;surface.CastShadows=false;surface.ReceiveShadows=false;
            surface.Material=runtime.Material;surface.EmitterOrigin=glm::vec3(world[3]);
            for(const auto& particle:runtime.Live) {
                const float life = std::max(.0001f, particle.MaxAge);
                const float t=glm::clamp(particle.Age/life,0.f,1.f);
                const float size=std::max(0.f,glm::mix(e.StartSize,e.EndSize,t)*particle.SizeScale);
                if(size<=0) continue;
                glm::mat4 pose = e.WorldSpace ? glm::mat4(1.0f) : world;
                pose[3] = e.WorldSpace ? glm::vec4(particle.Position, 1.0f) : world * glm::vec4(particle.Position, 1.0f);
                if(e.RenderMode!=2) {
                    glm::vec3 vertical=up,horizontal=right;
                    float stretch=1;
                    if(e.RenderMode==1) {
                        const glm::vec3 velocity = e.WorldSpace ? particle.Velocity : (glm::mat3(world)*particle.Velocity);
                        const auto projected=velocity-normal*glm::dot(velocity,normal);
                        if(glm::dot(projected,projected)>1e-8f) {
                            vertical=glm::normalize(projected);horizontal=glm::cross(vertical,normal);
                            stretch+=std::max(0.f,e.Stretch)*glm::length(projected);
                        }
                    } else if (std::abs(particle.Rotation) > 1e-4f) {
                        const float c = std::cos(particle.Rotation), s = std::sin(particle.Rotation);
                        horizontal = right * c + up * s;
                        vertical = -right * s + up * c;
                    }
                    pose[0]=glm::vec4(horizontal,0);pose[1]=glm::vec4(vertical*stretch,0);pose[2]=glm::vec4(normal,0);
                } else if (std::abs(particle.Rotation) > 1e-4f) {
                    pose = glm::rotate(pose, particle.Rotation, glm::vec3(0.0f, 1.0f, 0.0f));
                }
                surface.EmitterOrigin = e.WorldSpace ? particle.Position : glm::vec3(world[3]);
                const auto frame=std::min(columns*rows-1,int(t*columns*rows));
                surface.AtlasCell={frame%columns,frame/columns};
                Renderer3D::SetSurface(surface);
                Renderer3D::DrawMesh(geometry,glm::scale(pose,glm::vec3(size)),nullptr,
                    glm::mix(e.StartColor,e.EndColor,t),false,-1);
            }
        }

        // Submit TrailRenderer3D camera-facing ribbons via instanced shared quads (zero per-frame GPU allocation).
        const Ref<Mesh> trailQuad = Mesh::GetSharedPrimitive(MeshPrimitive::Quad);
        for (auto raw : trailView) {
            Entity entity(raw, this);
            auto& tr = trailView.get<TrailRenderer3D>(raw);
            if (!tr.Enabled || !trailQuad || (editor ? !IsVisibleInEditorScene(entity) : !IsActiveInHierarchy(entity))) continue;
            const auto& pts = tr.Runtime.Points;
            if (pts.size() < 2) continue;
            if (!tr.Runtime.Material) tr.Runtime.Material = CreateRef<PBRMaterial3D>();
            auto& mat = *tr.Runtime.Material;
            mat.Mode = RenderMode3D::Transparent;
            mat.DoubleSided = true;
            mat.Roughness = 1.0f;
            mat.Metallic = 0.0f;
            const float maxTime = std::max(0.01f, tr.Time);
            const float emissionMul = std::max(0.0f, tr.EmissionIntensity);
            Renderer3D::Surface surface;
            surface.Particle = true;
            surface.Additive = tr.Additive;
            surface.CastShadows = false;
            surface.ReceiveShadows = false;
            surface.DoubleSided = true;
            surface.Material = tr.Runtime.Material;
            glm::vec3 prevSide(0.0f);
            bool hasPrevSide = false;
            for (size_t i = 0; i + 1 < pts.size(); ++i) {
                const glm::vec3 p0 = pts[i].Position;
                const glm::vec3 p1 = pts[i + 1].Position;
                const glm::vec3 segVec = p1 - p0;
                const float segLen = glm::length(segVec);
                if (segLen < 1e-6f) continue;
                const glm::vec3 tangent = segVec / segLen;
                const glm::vec3 mid = 0.5f * (p0 + p1);
                glm::vec3 toCam = camPos - mid;
                if (glm::dot(toCam, toCam) < 1e-8f) toCam = normal;
                else toCam = glm::normalize(toCam);
                glm::vec3 side = glm::cross(tangent, toCam);
                if (glm::dot(side, side) < 1e-8f) side = hasPrevSide ? prevSide : right;
                else side = glm::normalize(side);
                if (hasPrevSide && glm::dot(side, prevSide) < 0.0f) side = -side;
                prevSide = side;
                hasPrevSide = true;
                const float tSeg = glm::clamp(0.5f * (pts[i].Age + pts[i + 1].Age) / maxTime, 0.0f, 1.0f);
                const float segWidth = std::max(0.0f, glm::mix(tr.StartWidth, tr.EndWidth, tSeg));
                if (segWidth <= 1e-5f) continue;
                glm::vec3 faceN = glm::cross(tangent, side);
                if (glm::dot(faceN, faceN) < 1e-8f) faceN = toCam;
                else faceN = glm::normalize(faceN);
                glm::mat4 segPose(1.0f);
                segPose[0] = glm::vec4(tangent * segLen, 0.0f);
                segPose[1] = glm::vec4(side * segWidth, 0.0f);
                segPose[2] = glm::vec4(faceN, 0.0f);
                segPose[3] = glm::vec4(mid, 1.0f);
                glm::vec4 segColor = glm::mix(tr.StartColor, tr.EndColor, tSeg);
                segColor.r *= emissionMul;
                segColor.g *= emissionMul;
                segColor.b *= emissionMul;
                surface.EmitterOrigin = mid;
                Renderer3D::SetSurface(surface);
                Renderer3D::DrawMesh(trailQuad, segPose, nullptr, segColor, false, -1);
            }
        }
        Renderer3D::SetSurface({});
    }
}
