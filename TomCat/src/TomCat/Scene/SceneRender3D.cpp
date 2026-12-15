#include "tcpch.h"
#include "Scene.h"
#include "Entity.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/MaterialCache.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Scene/SceneOpenWorld.h"
#include "TomCat/Scene/StaticVisibility.h"
#include "TomCat/Renderer/Frustum.h"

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
                environment.AntiAliasingMode = e.AntiAliasingMode;
                environment.TemporalBlend = e.TemporalBlend;
                environment.Sharpness = e.Sharpness;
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

            // Submit local ReflectionProbes, Decals, VolumetricFog, and WaterSurfaces into Renderer3D
            std::vector<Renderer3D::ReflectionProbe> probes;
            auto probeView = registry.view<ID, Transform, ReflectionProbeComponent>();
            for (auto raw : probeView) {
                auto& p = probeView.get<ReflectionProbeComponent>(raw);
                if (!p.Enabled || !visible(raw)) continue;
                const auto xform = scene.GetRuntimeRenderTransform(probeView.get<ID>(raw).id);
                Renderer3D::ReflectionProbe rp;
                rp.ProbeId = static_cast<uint64_t>(probeView.get<ID>(raw).id);
                rp.Position = glm::vec3(xform[3]);
                rp.CaptureOffset = p.CaptureOffset;
                rp.InfluenceHalfExtents = glm::max(p.InfluenceBoxSize * 0.5f, glm::vec3(0.05f));
                rp.ProjectionHalfExtents = glm::max(p.ProjectionBoxSize * 0.5f, glm::vec3(0.05f));
                rp.BlendDistance = p.BlendDistance;
                rp.Intensity = p.Intensity;
                rp.Priority = p.Priority;
                rp.BoxProjection = p.BoxProjection;
                rp.Realtime = (p.UpdateMode == ReflectionProbeUpdateMode::Realtime);
                rp.NeedsCapture = p.NeedsCapture || rp.Realtime;
                p.NeedsCapture = false;
                probes.push_back(rp);
            }

            std::vector<Renderer3D::Decal> decals;
            auto decalView = registry.view<ID, Transform, DecalComponent>();
            for (auto raw : decalView) {
                const auto& d = decalView.get<DecalComponent>(raw);
                if (!d.Enabled || !visible(raw)) continue;
                const auto xform = scene.GetRuntimeRenderTransform(decalView.get<ID>(raw).id);
                const glm::vec3 boxSz = glm::max(d.BoxSize, glm::vec3(0.01f));
                const glm::mat4 scaled = xform * glm::scale(glm::mat4(1.0f), boxSz);
                Renderer3D::Decal rd;
                rd.InvModel = glm::inverse(scaled);
                const glm::vec3 fwd = glm::vec3(xform * glm::vec4(0.0f, 0.0f, 1.0f, 0.0f));
                rd.Forward = glm::length(fwd) > 1e-6f ? glm::normalize(fwd) : glm::vec3(0.0f, 0.0f, 1.0f);
                rd.Color = d.Color;
                rd.Roughness = d.Roughness;
                rd.CosMaxAngle = std::cos(glm::radians(std::clamp(d.MaxNormalAngleDeg, 0.0f, 89.0f)));
                rd.AffectsAlbedo = d.AffectsAlbedo;
                rd.AffectsRoughness = d.AffectsRoughness;
                rd.Priority = d.Priority;
                const auto decalBounds = RenderBounds::Transform(glm::vec3(-0.5f), glm::vec3(0.5f), scaled);
                rd.WorldCenter = decalBounds.Center;
                rd.WorldHalfExtents = decalBounds.Extent;
                rd.HasWorldBounds = decalBounds.Valid;
                decals.push_back(rd);
            }

            Renderer3D::VolumetricFog volFog;
            auto fogView = registry.view<ID, VolumetricFogComponent>();
            uint64_t chosenFog = UINT64_MAX;
            for (auto raw : fogView) {
                const auto& vf = fogView.get<VolumetricFogComponent>(raw);
                const uint64_t id = static_cast<uint64_t>(fogView.get<ID>(raw).id);
                if (!vf.Enabled || !visible(raw) || id >= chosenFog) continue;
                chosenFog = id;
                volFog.Enabled = true;
                volFog.Albedo = vf.Albedo;
                volFog.Density = vf.Density;
                volFog.Anisotropy = vf.Anisotropy;
                volFog.MaxDistance = vf.MaxDistance;
                volFog.TemporalBlend = vf.TemporalBlend;
            }
            Renderer3D::SetSceneEffects(probes, decals, volFog);

            auto waterView = registry.view<ID, Transform, WaterSurfaceComponent>();
            for (auto raw : waterView) {
                const auto& w = waterView.get<WaterSurfaceComponent>(raw);
                if (!w.Enabled || !visible(raw)) continue;
                Renderer3D::WaterSurface rw;
                rw.Transform = scene.GetRuntimeRenderTransform(waterView.get<ID>(raw).id);
                rw.Size = w.Size;
                rw.ShallowColor = w.ShallowColor;
                rw.DeepColor = w.DeepColor;
                rw.AbsorptionDepth = w.AbsorptionDepth;
                rw.RippleScale = w.RippleScale;
                rw.RippleSpeed = w.RippleSpeed;
                rw.FresnelPower = w.FresnelPower;
                rw.RefractionStrength = w.RefractionStrength;
                rw.Time = m_OpenWorldTime;
                rw.EntityID = static_cast<int>(static_cast<uint32_t>(raw));
                Renderer3D::SubmitWaterSurface(rw);
            }

            const glm::vec3 camPos = Renderer3D::GetCameraPosition();
            std::unordered_set<entt::entity> suppressedByProxy;
            OpenWorldSystems::EvaluateAndSubmitDistantProxies(scene, editor, camPos, suppressedByProxy);

            // Static Portal + PVS culling for indoor rooms when PortalRoomComponent entities exist
            auto roomView = registry.view<ID, Transform, PortalRoomComponent>();
            if (roomView.begin() != roomView.end()) {
                std::vector<PvsRoomDef> pvsRooms;
                for (auto raw : roomView) {
                    const auto& rc = roomView.get<PortalRoomComponent>(raw);
                    if (!rc.Enabled || !visible(raw)) continue;
                    const auto xform = scene.GetRuntimeRenderTransform(roomView.get<ID>(raw).id);
                    const glm::vec3 center = glm::vec3(xform[3]);
                    const glm::vec3 he = glm::max(rc.BoundsHalfExtents, glm::vec3(0.05f));
                    PvsRoomDef room;
                    room.RoomId = rc.RoomId;
                    room.BoundsMin = center - he;
                    room.BoundsMax = center + he;
                    pvsRooms.push_back(room);
                }
                if (!pvsRooms.empty()) {
                    std::vector<PvsPortalDef> pvsPortals;
                    auto portalView = registry.view<ID, Transform, PortalComponent>();
                    uint32_t nextPortalId = 1;
                    for (auto raw : portalView) {
                        const auto& pc = portalView.get<PortalComponent>(raw);
                        if (!pc.Enabled || !visible(raw)) continue;
                        const auto xform = scene.GetRuntimeRenderTransform(portalView.get<ID>(raw).id);
                        PvsPortalDef pw;
                        pw.PortalId = nextPortalId++;
                        pw.RoomA = pc.RoomA;
                        pw.RoomB = pc.RoomB;
                        pw.Center = glm::vec3(xform[3]);
                        const glm::vec3 nrm = glm::vec3(xform * glm::vec4(0.0f, 0.0f, 1.0f, 0.0f));
                        const glm::vec3 rgt = glm::vec3(xform * glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
                        const glm::vec3 upv = glm::vec3(xform * glm::vec4(0.0f, 1.0f, 0.0f, 0.0f));
                        pw.Normal = glm::length(nrm) > 1e-6f ? glm::normalize(nrm) : glm::vec3(0.0f, 0.0f, 1.0f);
                        pw.Right = glm::length(rgt) > 1e-6f ? glm::normalize(rgt) : glm::vec3(1.0f, 0.0f, 0.0f);
                        pw.Up = glm::length(upv) > 1e-6f ? glm::normalize(upv) : glm::vec3(0.0f, 1.0f, 0.0f);
                        pw.HalfSize = glm::max(pc.HalfSize, glm::vec2(0.05f));
                        pw.IsOpen = pc.IsOpen;
                        pw.CrossCell = pc.CrossCell;
                        pvsPortals.push_back(pw);
                    }

                    std::vector<PvsStaticCluster> clusters;
                    std::unordered_map<uint64_t, entt::entity> clusterToEntity;
                    auto meshView = registry.view<ID, Transform, MeshComponent>();
                    for (auto raw : meshView) {
                        const auto& mc = meshView.get<MeshComponent>(raw);
                        if (!mc.Enabled || !visible(raw)) continue;
                        const uint64_t eid = static_cast<uint64_t>(meshView.get<ID>(raw).id);
                        const auto xform = scene.GetRuntimeRenderTransform(meshView.get<ID>(raw).id);
                        const glm::vec3 pos = glm::vec3(xform[3]);
                        PvsStaticCluster cluster;
                        cluster.ClusterId = UUID(eid);
                        cluster.IsDynamic = registry.any_of<Rigidbody3D>(raw);
                        cluster.BoundsMin = pos - glm::vec3(0.5f);
                        cluster.BoundsMax = pos + glm::vec3(0.5f);
                        uint32_t roomMatches = 0;
                        for (const auto& r : pvsRooms) {
                            if (pos.x >= r.BoundsMin.x && pos.x <= r.BoundsMax.x &&
                                pos.y >= r.BoundsMin.y && pos.y <= r.BoundsMax.y &&
                                pos.z >= r.BoundsMin.z && pos.z <= r.BoundsMax.z) {
                                if (roomMatches == 0) cluster.RoomId = r.RoomId;
                                ++roomMatches;
                            }
                        }
                        cluster.SpansMultipleRooms = (roomMatches > 1);
                        clusters.push_back(cluster);
                        clusterToEntity[eid] = raw;
                    }

                    const CompressedPvsData pvs = PortalVisibilitySolver::BakeConservativePvs(pvsRooms, pvsPortals);
                    const auto vis = PortalVisibilitySolver::EvaluateVisibleSet(
                        camPos, Renderer3D::GetViewProjection(),
                        VisibilityCameraRole::MainCamera,
                        pvsRooms, pvsPortals, clusters, &pvs, pvs.BakeHash, true);
                    for (const auto& [eid, raw] : clusterToEntity) {
                        if (vis.VisibleClusters.count(eid) == 0)
                            suppressedByProxy.insert(raw);
                    }
                }
            }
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
