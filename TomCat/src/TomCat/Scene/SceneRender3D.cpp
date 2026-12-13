#include "tcpch.h"
#include "Scene.h"
#include "Entity.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/MaterialCache.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Scene/SceneOpenWorld.h"

namespace TomCat {
    bool Scene::SetMaterialInstanceValue(MeshComponent& mesh,uint32_t slot,int field,glm::vec4 value,AssetHandle texture)
    {
        if(slot>=4096 || field<0 || field>19) return false;
        for(int i=0;i<4;++i) if(!std::isfinite(value[i])) return false;
        if((field>=1 && field<=3 || field==5) && (value.x<0 || value.x>1)) return false;
        if(field==6 && value.x<0) return false;
        if((field==8 || field==15) && (value.x<0 || value.x>2 || std::floor(value.x)!=value.x)) return false;
        if(field==16 && (value.x<2 || value.x>8)) return false;
        if(field==18 && value.x<0.1f) return false;
        Ref<Texture2D> map;
        if(field>=10 && field<=14 && uint64_t(texture)) {
            map=AssetManager::Get().LoadTexture(texture);
            if(!map) return false;
        }
        m_RenderCache.ResolveGeometry(mesh);
        if(slot>=(mesh.Model?mesh.Model->GetSubmeshes().size():1)) return false;
        if(mesh.InstanceMaterials.size()<=slot) mesh.InstanceMaterials.resize(slot+1);
        auto& instance=mesh.InstanceMaterials[slot];
        if(!instance) {
            auto base=mesh.SlotMaterial(slot);
            const bool imported=!base && mesh.Model;
            if(imported) base=mesh.Model->GetSubmeshes()[slot].Material;
            instance=base?CreateRef<PBRMaterial3D>(*base):CreateRef<PBRMaterial3D>();
            if(!base) {
                instance->Metallic=mesh.Metallic;instance->Roughness=mesh.Roughness;
                instance->AO=mesh.AmbientOcclusion;instance->Emission=glm::vec3(mesh.Emission)*mesh.EmissionIntensity;
            }
            if(!instance->Albedo) instance->Albedo=mesh.AlbedoTexture;
            if(imported) {
                const auto& part=mesh.Model->GetSubmeshes()[slot];
                instance->BaseColor*=part.DiffuseColor;
                if(!instance->Albedo) instance->Albedo=part.DiffuseTexture;
            }
        }
        switch(field) {
        case 0: instance->BaseColor=value;break;
        case 1: instance->Metallic=value.x;break;
        case 2: instance->Roughness=value.x;break;
        case 3: instance->AO=value.x;break;
        case 4: instance->Emission=value;break;
        case 5: instance->AlphaCutoff=value.x;break;
        case 6: instance->NormalScale=value.x;break;
        case 7: instance->UVScaleOffset=value;break;
        case 8: instance->Mode=RenderMode3D(int(value.x));break;
        case 9: instance->DoubleSided=value.x!=0;break;
        case 10: instance->Albedo=map;break;
        case 11: instance->Normal=map;break;
        case 12: instance->MetallicRoughness=map;break;
        case 13: instance->Occlusion=map;break;
        case 14: instance->Emissive=map;break;
        case 15: instance->Shading=ShadingModel3D(int(value.x));break;
        case 16: instance->ToonSteps=glm::clamp(int(std::lround(value.x)), 2, 8);break;
        case 17: instance->RimColor=glm::vec3(value);break;
        case 18: instance->RimPower=value.x;break;
        case 19: instance->Additive=value.x!=0.0f;break;
        }
        MarkRender3DMaterialDirty();
        return true;
    }

		void Scene::Render3DComponents(bool editor, bool allowSky, bool defaultSky)
		{
			TC_PROFILE_SCOPE("Scene 3D Meshes");
            auto& scene=*this;
            auto& registry=m_Registry;
            auto visible = [&](entt::entity raw) {
                Entity e(raw, &scene);
                return editor ? scene.IsVisibleInEditorScene(e) : scene.IsActiveInHierarchy(e);
            };
            std::vector<std::pair<uint64_t, Renderer3D::Light>> orderedLights;
            auto lights = registry.view<ID, Transform, Light3D>();
            for (auto raw : lights) {
                const auto& light = lights.get<Light3D>(raw);
                if (!light.Enabled || !visible(raw)) continue;
                const auto transform = scene.GetRuntimeRenderTransform(lights.get<ID>(raw).id);
                Renderer3D::Light l;
                const uint64_t lightID = static_cast<uint64_t>(lights.get<ID>(raw).id);
                l.EntityID = lightID;
                l.Position = glm::vec3(transform[3]); l.Direction = glm::vec3(transform * glm::vec4(0, 0, 1, 0));
                l.Type = light.Type; l.Color = glm::vec3(light.Color); l.Intensity = light.Intensity;
                l.Range = light.Range; l.InnerAngle = light.InnerAngle; l.OuterAngle = light.OuterAngle;
                l.CastShadows = light.CastShadows; l.ShadowBias = light.ShadowBias; l.ShadowExtent = light.ShadowExtent;
                orderedLights.emplace_back(lightID, l);
            }
            if (orderedLights.size() <= 16) {
                std::sort(orderedLights.begin(), orderedLights.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            } else {
                const glm::mat4 vp = Renderer3D::GetViewProjection();
                const Frustum frustum(vp);
                const glm::mat4 invVP = glm::inverse(vp);
                const glm::vec4 camW = invVP * glm::vec4(0, 0, -1, 1);
                const glm::vec3 camPos = std::abs(camW.w) > 1e-6f ? glm::vec3(camW) / camW.w : glm::vec3(0);
                auto priority = [&](const std::pair<uint64_t, Renderer3D::Light>& entry) {
                    const auto& l = entry.second;
                    if (l.Type == 0) return std::tuple<int, int, float, uint64_t>{2, l.CastShadows ? 1 : 0, l.Intensity, ~entry.first};
                    const float range = std::max(l.Range, 0.01f);
                    const RenderBounds bounds{l.Position, glm::vec3(range), true};
                    const int inView = frustum.Intersects(bounds) ? 1 : 0;
                    const glm::vec3 delta = l.Position - camPos;
                    const float distSq = std::max(glm::dot(delta, delta), 0.25f);
                    const float score = (l.Intensity * range) / distSq;
                    return std::tuple<int, int, float, uint64_t>{inView, l.CastShadows ? 1 : 0, score, ~entry.first};
                };
                std::sort(orderedLights.begin(), orderedLights.end(), [&](const auto& a, const auto& b) {
                    return priority(a) > priority(b);
                });
            }
            std::vector<Renderer3D::Light> renderLights;
            renderLights.reserve(orderedLights.size());
            for (const auto& [id, l] : orderedLights) renderLights.push_back(l);
            // Legacy scenes without light components retain a default directional light.
            // Once a component exists, disabling every light deliberately leaves only the environment.
            if ((lights.begin() == lights.end())) renderLights.emplace_back();
            Renderer3D::Environment environment;
            auto environments = registry.view<ID, Environment3D>();
            uint64_t chosen = UINT64_MAX;
            for (auto raw : environments) {
                const auto& e = environments.get<Environment3D>(raw);
                auto id = static_cast<uint64_t>(environments.get<ID>(raw).id);
                if (!e.Enabled || !visible(raw) || id >= chosen) continue;
                chosen = id; environment.ShowSky = e.ShowSky;
                environment.Panorama = static_cast<uint64_t>(e.Panorama) ? AssetManager::Get().RenderTexture(e.Panorama) : nullptr;
                environment.SkyColor = glm::vec3(e.SkyColor); environment.GroundColor = glm::vec3(e.GroundColor);
                environment.Intensity = e.Intensity; environment.AmbientIntensity = e.AmbientIntensity;
                environment.Rotation = e.Rotation; environment.Exposure = e.Exposure;
                environment.BloomStrength = e.BloomStrength; environment.AOStrength = e.AOStrength;
                environment.Quality = e.RenderQuality;
                environment.FogEnabled = e.FogEnabled; environment.FogColor = glm::vec3(e.FogColor);
                environment.FogStart = e.FogStart; environment.FogEnd = e.FogEnd;
                environment.OutlineEnabled = e.OutlineEnabled; environment.OutlineColor = glm::vec3(e.OutlineColor);
                environment.OutlineThickness = e.OutlineThickness;
                environment.OutlineDepthSensitivity = e.OutlineDepthSensitivity;
                environment.OutlineNormalSensitivity = e.OutlineNormalSensitivity;
                environment.RealtimeGIEnabled = e.RealtimeGIEnabled;
                environment.RealtimeGIIntensity = e.RealtimeGIIntensity;
            }
            if (environments.begin() == environments.end())
                environment.ShowSky = defaultSky;
            else if (chosen == UINT64_MAX)
                environment.AmbientIntensity = 0;
            if (!allowSky)
                environment.ShowSky = false;
            environment.Quality = AssetManager::Get().ResolveRenderQuality(environment.Quality);
            environment.DebugView = AssetManager::Get().GetRenderDebug();
            Renderer3D::SetLighting(renderLights, environment);
            const glm::vec3 camPos = Renderer3D::GetCameraPosition();
            std::unordered_set<entt::entity> suppressedByProxy;
            OpenWorldSystems::EvaluateAndSubmitDistantProxies(scene, editor, camPos, suppressedByProxy);
			SubmitSkinnedMeshes(editor);
            m_RenderCache.SubmitMeshes(scene, editor, suppressedByProxy.empty() ? nullptr : &suppressedByProxy);
            OpenWorldSystems::SubmitFoliage(scene, editor, camPos, m_OpenWorldTime);
            SubmitParticles3D(editor);
		}

	bool Scene::ScreenPointToRay(Entity cameraEntity, const glm::vec2& screen,
        glm::vec3& origin, glm::vec3& direction)
	{
		glm::mat4 viewProjection(1.0f);
		if (!std::isfinite(screen.x) || !std::isfinite(screen.y)
			|| !GetRuntimeCameraViewProjection(cameraEntity, viewProjection))
			return false;
		// Same mapping as runtime UI pointer input: window coordinates (top-left
		// origin) -> framebuffer pixels -> NDC. The projection already carries
		// any PixelPerfectCamera2D zoom and letterbox, so this matches what is
		// drawn rather than the camera's authored OrthographicSize.
		const glm::vec2 pixel = MapScreenToFramebuffer(screen);
		const float ndcX = pixel.x / static_cast<float>(m_ViewportWidth) * 2.0f - 1.0f;
		const float ndcY = 1.0f - pixel.y / static_cast<float>(m_ViewportHeight) * 2.0f;
		const glm::mat4 inverse = glm::inverse(viewProjection);
		glm::vec4 nearPoint = inverse * glm::vec4(ndcX, ndcY, -1.0f, 1.0f);
		glm::vec4 farPoint = inverse * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
		if (std::abs(nearPoint.w) < 1e-12f || std::abs(farPoint.w) < 1e-12f)
			return false;
		const glm::vec3 a = glm::vec3(nearPoint) / nearPoint.w;
		const glm::vec3 b = glm::vec3(farPoint) / farPoint.w;
        origin=a;
        direction=glm::normalize(b-a);
        return std::isfinite(direction.x) && std::isfinite(direction.y) && std::isfinite(direction.z);
    }

    std::optional<MeshRayHit> Scene::RaycastMesh(glm::vec3 origin, glm::vec3 direction, float maxDistance) {
        RenderTransformCacheScope transforms(*this);
        return m_RenderCache.Raycast(*this,origin,direction,maxDistance);
    }

    bool Scene::ScreenToWorld(Entity cameraEntity, const glm::vec2& screen, glm::vec3& world) {
        glm::vec3 a, direction;
        if (!ScreenPointToRay(cameraEntity,screen,a,direction)) return false;
		// Intersect the pick ray with the z = 0 world plane that 2D content uses.
		const float dz = direction.z;
		world = std::abs(dz) > 1e-12f ? a + direction * (-a.z / dz)
			: glm::vec3(a.x, a.y, 0.0f);
		return std::isfinite(world.x) && std::isfinite(world.y)
			&& std::isfinite(world.z);
	}

	bool Scene::WorldToScreen(Entity cameraEntity, const glm::vec3& world,
		glm::vec2& screen)
	{
		glm::mat4 viewProjection(1.0f);
		if (!std::isfinite(world.x) || !std::isfinite(world.y) || !std::isfinite(world.z)
			|| !GetRuntimeCameraViewProjection(cameraEntity, viewProjection))
			return false;
		const glm::vec4 clip = viewProjection * glm::vec4(world, 1.0f);
		if (std::abs(clip.w) < 1e-12f)
			return false;
		const glm::vec2 ndc = glm::vec2(clip) / clip.w;
		const glm::vec2 pixel((ndc.x + 1.0f) * 0.5f * static_cast<float>(m_ViewportWidth),
			(1.0f - ndc.y) * 0.5f * static_cast<float>(m_ViewportHeight));
		screen = pixel / m_RuntimeUIScreenToFramebufferScale + m_RuntimeUIViewportOrigin;
		return std::isfinite(screen.x) && std::isfinite(screen.y);
	}
}
