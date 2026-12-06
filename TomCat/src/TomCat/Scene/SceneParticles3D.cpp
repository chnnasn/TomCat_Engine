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
        ParticleSystem3D::Particle Spawn(const ParticleSystem3D& e,uint32_t& seed) {
            const float az=Random01(seed)*glm::two_pi<float>();
            const float z=e.Shape==2?Random01(seed):e.Shape==3?
                glm::mix(std::cos(glm::radians(std::clamp(e.ConeAngle,0.f,179.f))),1.f,Random01(seed)):2*Random01(seed)-1;
            const float r=std::sqrt(std::max(0.f,1-z*z));
            glm::vec3 direction{std::cos(az)*r,std::sin(az)*r,z},offset{0};
            if(e.Shape==1 || e.Shape==2 || e.Shape==3)
                offset=direction*std::cbrt(Random01(seed))*e.Radius;
            if(e.Shape==4)
                offset=(glm::vec3(Random01(seed),Random01(seed),Random01(seed))*2.f-1.f)*e.Radius;
            return {offset,direction*e.Speed,0};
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
            const float life=std::max(.0001f,e.Lifetime);
            const float drag=std::exp(-std::max(0.f,e.Drag)*dt);
            for(auto& particle:state.Live) {
                particle.Age+=dt;
                if(particle.Age>=life) continue;
                particle.Velocity=particle.Velocity*drag+e.Gravity*dt;
                particle.Position+=particle.Velocity*dt*glm::mix(1.f,e.EndSpeed,particle.Age/life);
            }
            std::erase_if(state.Live,[life](const auto& p){return p.Age>=life;});
            if(state.Live.size()>limit) state.Live.resize(limit);
            if(!e.Emitting) {state.Started=false;state.Accumulator=0;continue;}
            state.Accumulator+=double(std::clamp(e.Rate,0.f,1e6f))*dt;
            const double whole=std::floor(state.Accumulator);
            state.Accumulator-=whole;
            size_t count=size_t(std::min(whole+(!state.Started?std::max(0,e.Burst):0),double(limit-state.Live.size())));
            state.Started=true;
            for(size_t i=0;i<count;++i) state.Live.push_back(Spawn(e,state.Random));
        }
    }
    void Scene::SubmitParticles3D(bool editor) {
        const auto view=m_Registry.view<ID,Transform,ParticleSystem3D>();
        if(view.begin()==view.end()) return;
        const auto inverseVP=glm::inverse(Renderer3D::GetViewProjection());
        const auto center=WorldPoint(inverseVP,{0,0});
        const auto right=glm::normalize(WorldPoint(inverseVP,{1,0})-center);
        const auto up=glm::normalize(WorldPoint(inverseVP,{0,1})-center);
        const auto normal=glm::normalize(glm::cross(right,up));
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
                const float t=glm::clamp(particle.Age/std::max(.0001f,e.Lifetime),0.f,1.f);
                const float size=std::max(0.f,glm::mix(e.StartSize,e.EndSize,t));
                if(size<=0) continue;
                glm::mat4 pose=world;
                pose[3]=world*glm::vec4(particle.Position,1);
                if(e.RenderMode!=2) {
                    glm::vec3 vertical=up,horizontal=right;
                    float stretch=1;
                    if(e.RenderMode==1) {
                        const glm::vec3 velocity=glm::mat3(world)*particle.Velocity;
                        const auto projected=velocity-normal*glm::dot(velocity,normal);
                        if(glm::dot(projected,projected)>1e-8f) {
                            vertical=glm::normalize(projected);horizontal=glm::cross(vertical,normal);
                            stretch+=std::max(0.f,e.Stretch)*glm::length(projected);
                        }
                    }
                    pose[0]=glm::vec4(horizontal,0);pose[1]=glm::vec4(vertical*stretch,0);pose[2]=glm::vec4(normal,0);
                }
                const auto frame=std::min(columns*rows-1,int(t*columns*rows));
                surface.AtlasCell={frame%columns,frame/columns};
                Renderer3D::SetSurface(surface);
                Renderer3D::DrawMesh(geometry,glm::scale(pose,glm::vec3(size)),nullptr,
                    glm::mix(e.StartColor,e.EndColor,t),false,-1);
            }
        }
        Renderer3D::SetSurface({});
    }
}
