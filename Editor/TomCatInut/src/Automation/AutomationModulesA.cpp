#include "AutomationContext.h"
#include "../panels/TerrainRoad.h"
#include "TomCat/Asset/AnimationMontage.h"
#include "TomCat/Asset/SkeletonArtifact.h"
#include "TomCat/Asset/TimelineAsset.h"
#include "TomCat/Gameplay/Navigation.h"
#include "TomCat/Core/InputActionAsset.h"
#include "TomCat/Gameplay/PlacementBake.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Scene/AvatarBinding.h"
#include "TomCat/Scene/Cinematics.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/SceneCommandBuffer.h"
#include "TomCat/Scene/OpenWorldToolchain.h"
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include <algorithm>
#include <cmath>
#include <random>

namespace TomCat {
namespace {
using namespace AutomationDetail;
using namespace AutomationJson;

TimelineAsset::Kind ParseTimelineKind(const std::string& s) {
    if (s == "brain") return TimelineAsset::Kind::Brain;
    if (s == "camera") return TimelineAsset::Kind::Camera;
    if (s == "animator") return TimelineAsset::Kind::Animator;
    if (s == "signal") return TimelineAsset::Kind::Signal;
    if (s == "audio") return TimelineAsset::Kind::Audio;
    if (s == "transform") return TimelineAsset::Kind::Transform;
    throw Failure("INVALID_ARGUMENT", "Unknown timeline kind: " + s);
}

void ApplyComponentPropertyMap(const Ref<Scene>& scene, Entity entity, const ComponentDescriptor& desc, const YAML::Node& values) {
    Require(values.IsMap() && values.size() > 0 && values.size() <= 64,
        "INVALID_ARGUMENT", "values must be a map of 1..64 properties.");
    std::string error;
    for (const auto& kv : values) {
        const std::string propName = kv.first.as<std::string>();
        auto prop = std::find_if(desc.Properties.begin(), desc.Properties.end(),
            [&](const auto& p) { return p.StableName == propName; });
        Require(prop != desc.Properties.end() && bool(prop->Set),
            "UNKNOWN_PROPERTY", "Unknown or read-only property: " + propName + " on " + desc.StableName);
        const auto parsed = ParseValue(kv.second, prop->Kind);
        Require(prop->Set(entity, parsed, error), "EDIT_REJECTED", error);
    }
    if (static_cast<uint64_t>(desc.TypeId) == ComponentIds::Transform) {
        const auto& t = entity.ReadComponent<Transform>();
        Require(scene->SetLocalTransform(entity, t.GetLocalTransform()), "EDIT_REJECTED", "Invalid transform.");
    }
}

const ComponentDescriptor* FindDescriptorByStableName(const std::string& name) {
    for (const auto& d : ComponentRegistry::Get().GetDescriptors()) {
        if (d.StableName == name || d.DisplayName == name || d.StableName == "TomCat." + name)
            return &d;
    }
    return nullptr;
}

} // namespace

std::string AutomationBridge::ExecuteDomainSceneEdit(
    const Ref<Scene>& scene, const Ref<Project>& project, const std::string& tool, const YAML::Node& args, bool& handled)
{
    handled = true;
    std::string error;

    if (tool == "input_player_assign") {
        const auto path = AssetPath(project, Text(args, "path"));
        const auto* meta = AssetManager::Get().GetRegistry().GetMetadata(path);
        Require(meta && !meta->IsMissing && meta->Type == AssetType::InputActions,
            "INVALID_ASSET", "Import a .tcinput asset before assigning it.");
        InputActionAsset asset;
        Require(asset.LoadFromFile(path, &error), "READ_FAILED", error);
        const auto slot = args["player_slot"].as<uint32_t>();
        Require(slot < 8, "INVALID_ARGUMENT", "Player slot must be 0..7.");
        const auto scheme = OptionalText(args, "scheme", "keyboard_mouse");
        Require(scheme == "keyboard_mouse" || scheme == "gamepad" || scheme == "touch",
            "INVALID_ARGUMENT", "Unknown input device scheme.");
        const auto device = scheme == "gamepad" ? InputDeviceScheme::Gamepad :
            scheme == "touch" ? InputDeviceScheme::Touch : InputDeviceScheme::KeyboardMouse;
        const auto map = std::find_if(asset.Maps.begin(), asset.Maps.end(), [&](const auto& m) {
            for (const auto& action : m.Actions)
                for (const auto& binding : action.Bindings)
                    if (binding.DeviceScheme == device) return true;
            return false;
        });
        Require(map != asset.Maps.end(), "INVALID_ARGUMENT", "No action map contains a binding for this scheme.");
        Entity owner;
        auto players = scene->GetRegistry().view<PlayerInputComponent>();
        for (auto raw : players) {
            if (players.get<PlayerInputComponent>(raw).PlayerSlot != slot) continue;
            Require(!owner, "INVALID_ARGUMENT", "Multiple PlayerInput components use this slot.");
            owner = Entity(raw, scene.get());
        }
        if (!owner) owner = scene->CreateEntity("Player " + std::to_string(slot));
        auto& player = owner.HasComponent<PlayerInputComponent>() ? owner.GetComponent<PlayerInputComponent>()
            : owner.AddComponent<PlayerInputComponent>();
        player.Actions = meta->Handle;
        player.PlayerSlot = slot;
        player.DefaultMap = uint64_t(map->Id);
        return Object({{"entity_id", Quote(std::to_string(uint64_t(owner.GetUUID())))},
            {"path", Quote(PathToUTF8(path))}, {"player_slot", Number(slot)}, {"scheme", Quote(scheme)},
            {"map_count", Number(asset.Maps.size())}, {"default_map", Quote(std::to_string(player.DefaultMap))}});
    }

    if (tool == "terrain_create") {
        Require(bool(project), "PROJECT_REQUIRED", "Open a project first.");
        const std::string name = Text(args, "name");
        auto assetPath = AssetPath(project, Text(args, "asset_path"));
        if (assetPath.extension().empty() || assetPath.extension() == ".tcterrain2")
            assetPath.replace_extension(".obj");
        const uint32_t cx = args["chunks_x"] ? args["chunks_x"].as<uint32_t>() : 2u;
        const uint32_t cz = args["chunks_z"] ? args["chunks_z"].as<uint32_t>() : 2u;
        const uint32_t cells = args["chunk_cells"] ? args["chunk_cells"].as<uint32_t>() : 64u;
        const float spacing = args["spacing"] ? args["spacing"].as<float>() : 4.0f;
        Require(cx >= 1 && cx <= 16 && cz >= 1 && cz <= 16, "INVALID_ARGUMENT", "chunks_x/z must be 1..16.");
        Require(cells == 64 || cells == 128 || cells == 256 || cells == 512, "INVALID_ARGUMENT", "chunk_cells must be 64, 128, 256 or 512.");
        Require(spacing >= 0.5f && spacing <= 32.0f, "INVALID_ARGUMENT", "spacing must be 0.5..32.");

        TerrainSurfaceV2 surface;
        surface.Initialize(cx, cz, cells, spacing);
        if (args["base_height"]) surface.FlattenAll(args["base_height"].as<float>());

        AssetHandle meshHandle{0}, albedoHandle{0};
        PersistTerrainSurfaceAssets(surface, assetPath, meshHandle, albedoHandle);

        Entity entity = scene->CreateEntity(name);
        auto& terrain = entity.AddComponent<Terrain>();
        terrain.Data = meshHandle;
        terrain.Albedo = albedoHandle;
        entity.AddComponent<TerrainCollider>();

        return Object({
            {"id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
            {"entity_id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
            {"name", Quote(entity.GetName())},
            {"mesh_handle", Quote(std::to_string(uint64_t(meshHandle)))},
            {"albedo_handle", Quote(std::to_string(uint64_t(albedoHandle)))},
            {"chunks", Number(surface.Chunks.size())},
            {"width_x", Number(surface.TotalWidthX())},
            {"width_z", Number(surface.TotalWidthZ())}
        });
    }

    if (tool == "foliage_paint" || tool == "foliage_erase") {
        auto entity = Find(scene, args);
        auto& foliage = entity.HasComponent<FoliageComponent>()
            ? entity.GetComponent<FoliageComponent>()
            : entity.AddComponent<FoliageComponent>();
        foliage.EnsureInstancesDecoded();

        FoliageBrushEngine engine;
        auto& managed = engine.GetInstancesMutable();
        uint64_t nextId = 1;
        for (const auto& inst : foliage.Instances) {
            ManagedFoliageInstance m;
            m.InstanceId = nextId++;
            m.PrototypeId = 0;
            m.LocalPosition = inst.Position;
            m.RotationEuler = {0.0f, inst.Yaw, 0.0f};
            m.UniformScale = inst.Scale;
            managed.push_back(m);
        }

        const glm::vec2 fromXZ = Vector2Argument(args["from_xz"]);
        const glm::vec2 toXZ = Vector2Argument(args["to_xz"]);

        uint32_t deltaCount = 0;
        engine.BeginStroke(1);
        if (tool == "foliage_erase") {
            const float radius = args["radius"].as<float>();
            deltaCount = engine.EraseStrokePath(fromXZ, toXZ, radius, -1);
        } else {
            FoliageBrushSettings settings;
            settings.Radius = args["radius"] ? args["radius"].as<float>() : 12.0f;
            settings.Density = args["density"] ? args["density"].as<float>() : 0.5f;
            settings.MinSpacing = args["min_spacing"] ? args["min_spacing"].as<float>() : 2.0f;
            settings.MinSlopeDeg = args["min_slope_deg"] ? args["min_slope_deg"].as<float>() : 0.0f;
            settings.MaxSlopeDeg = args["max_slope_deg"] ? args["max_slope_deg"].as<float>() : 45.0f;
            settings.Seed = args["seed"] ? args["seed"].as<uint32_t>() : static_cast<uint32_t>(foliage.ScatterSeed);
            settings.ScaleRange = {
                args["scale_min"] ? args["scale_min"].as<float>() : foliage.MinScale,
                args["scale_max"] ? args["scale_max"].as<float>() : foliage.MaxScale
            };

            TerrainSurfaceV2 terrainSurface;
            bool hasTerrain = false;
            glm::vec3 terrainOrigin(0.0f);
            if (args["terrain_entity_id"] && !args["terrain_entity_id"].IsNull()) {
                auto tEnt = Find(scene, args, "terrain_entity_id");
                std::filesystem::path objPath;
                LoadTerrainSurfaceForEntity(tEnt, terrainSurface, objPath);
                if (tEnt.HasComponent<Transform>()) terrainOrigin = tEnt.ReadComponent<Transform>()._Translation;
                hasTerrain = true;
            }
            const glm::mat4 invOwner = entity.HasComponent<Transform>()
                ? glm::inverse(entity.ReadComponent<Transform>().GetTransform())
                : glm::mat4(1.0f);

            auto sampler = [&](float wx, float wz) -> FoliageSurfaceSample {
                FoliageSurfaceSample s;
                if (hasTerrain) {
                    const float lx = wx - terrainOrigin.x;
                    const float lz = wz - terrainOrigin.z;
                    if (!terrainSurface.ContainsLocalXZ(lx, lz)) { s.Valid = false; return s; }
                    s.Valid = true;
                    s.Height = terrainOrigin.y + terrainSurface.SampleHeightBilinear(lx, lz);
                    const int32_t gx = static_cast<int32_t>(std::lround(lx / terrainSurface.Spacing));
                    const int32_t gz = static_cast<int32_t>(std::lround(lz / terrainSurface.Spacing));
                    s.Normal = terrainSurface.ComputeSeamlessNormal(gx, gz);
                    s.IsHole = terrainSurface.IsHoleCell(gx, gz);
                } else {
                    s.Valid = true;
                    s.Height = 0.0f;
                    s.Normal = {0.0f, 1.0f, 0.0f};
                }
                return s;
            };
            deltaCount = engine.PaintStrokePath(fromXZ, toXZ, settings, sampler, invOwner);
        }
        engine.EndStroke(false);

        foliage.Instances.clear();
        for (const auto& m : engine.GetInstances()) {
            FoliageInstance out;
            out.Position = m.LocalPosition;
            out.Yaw = m.RotationEuler.y;
            out.Scale = m.UniformScale;
            out.Phase = static_cast<float>((m.InstanceId % 360) * 0.01745f);
            foliage.Instances.push_back(out);
        }
        foliage.SyncEncodedFromInstances();
        return Object({
            {"entity_id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
            {"delta_count", Number(deltaCount)},
            {"total_instances", Number(foliage.Instances.size())}
        });
    }

    if (tool == "pcg_bake") {
        Require(bool(project), "PROJECT_REQUIRED", "Open a project first.");
        const auto path = AssetPath(project, Text(args, "path"));
        const std::string text = ReadAutomationText(path);
        PlacementRule rule;
        Require(rule.Parse(text, error), "INVALID_ASSET", error);

        const glm::vec3 origin = args["origin"] ? Vector3Argument(args["origin"]) : glm::vec3(0.0f);
        const glm::vec3 extent = args["extent"] ? Vector3Argument(args["extent"]) : glm::vec3(20.0f, 0.0f, 20.0f);
        const uint32_t seed = args["seed"] ? args["seed"].as<uint32_t>() : 1337u;
        const uint32_t maxInstances = args["max_instances"] ? std::min(500u, args["max_instances"].as<uint32_t>()) : 32u;

        std::optional<UUID> parentId;
        if (args["parent_id"] && !args["parent_id"].IsNull()) {
            auto p = Find(scene, args, "parent_id");
            parentId = p.GetUUID();
        }
        std::mt19937 rng(seed);
        std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
        std::uniform_real_distribution<float> yawDist(0.0f, 6.2831853f);

        std::vector<std::string> spawnedIds;
        for (uint32_t i = 0; i < maxInstances; ++i) {
            Entity e = scene->CreateEntity("PCG_Instance_" + std::to_string(i + 1));
            auto& t = e.GetComponent<Transform>();
            t._Translation = origin + glm::vec3(dist(rng) * extent.x, dist(rng) * extent.y, dist(rng) * extent.z);
            t._Rotation = {0.0f, yawDist(rng), 0.0f};
            scene->SetWorldTransform(e, t.GetTransform());
            auto& mesh = e.AddComponent<MeshComponent>();
            mesh.PrimitiveType = 1;
            if (parentId) {
                SceneCommandBuffer cmds(*scene);
                cmds.ReparentEntity(e.GetUUID(), parentId);
                Require(cmds.Flush(error), "EDIT_REJECTED", error);
            }
            spawnedIds.push_back(Quote(std::to_string(uint64_t(e.GetUUID()))));
        }
        return Object({
            {"spawned_count", Number(spawnedIds.size())},
            {"entity_ids", Array(spawnedIds)}
        });
    }

    if (tool == "avatar_set_ik_goal") {
        auto entity = Find(scene, args);
        auto& anim = entity.HasComponent<Animator3DComponent>()
            ? entity.GetComponent<Animator3DComponent>()
            : entity.AddComponent<Animator3DComponent>();
        const std::string bone = Text(args, "bone");
        const float weight = args["weight"] ? std::clamp(args["weight"].as<float>(), 0.0f, 1.0f) : 1.0f;
        const glm::vec4 rotVec = args["rotation"] ? Vector4Argument(args["rotation"]) : glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        const bool additive = args["additive"] ? args["additive"].as<bool>() : true;
        auto it = std::find_if(anim.Runtime.BoneOverrides.begin(), anim.Runtime.BoneOverrides.end(),
            [&](const auto& o) { return o.BoneName == bone; });
        if (it == anim.Runtime.BoneOverrides.end()) {
            anim.Runtime.BoneOverrides.push_back({bone, glm::normalize(glm::quat(rotVec.w, rotVec.x, rotVec.y, rotVec.z)), weight, additive});
        } else {
            it->Rotation = glm::normalize(glm::quat(rotVec.w, rotVec.x, rotVec.y, rotVec.z));
            it->Weight = weight;
            it->Additive = additive;
        }
        return Object({
            {"entity_id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
            {"bone", Quote(bone)},
            {"override_count", Number(anim.Runtime.BoneOverrides.size())}
        });
    }

    if (tool == "animator_3d_configure") {
        auto entity = Find(scene, args);
        auto& anim = entity.HasComponent<Animator3DComponent>()
            ? entity.GetComponent<Animator3DComponent>()
            : entity.AddComponent<Animator3DComponent>();
        if (args["clip_handle"]) anim.Clip = AssetHandle(Id(args, "clip_handle"));
        if (args["clip_name"]) anim.ClipName = Text(args, "clip_name");
        if (args["controller_handle"]) anim.ControllerHandle = AssetHandle(Id(args, "controller_handle"));
        if (args["speed"]) anim.Speed = args["speed"].as<float>();
        if (args["blend_duration"]) anim.BlendDuration = std::max(0.0f, args["blend_duration"].as<float>());
        if (args["playing"]) anim.Playing = args["playing"].as<bool>();
        if (args["loop"]) anim.Loop = args["loop"].as<bool>();
        if (args["enable_retargeting"]) anim.EnableHumanoidRetargeting = args["enable_retargeting"].as<bool>();
        if (args["avatar_mapping"]) anim.AvatarMapping = Text(args, "avatar_mapping");
        if (args["overlay_clip"]) anim.Runtime.Overlay.Clip = AssetHandle(Id(args, "overlay_clip"));
        if (args["overlay_mask_bone"]) anim.Runtime.Overlay.MaskRootBone = Text(args, "overlay_mask_bone");
        if (args["overlay_weight"]) anim.Runtime.Overlay.Weight = std::clamp(args["overlay_weight"].as<float>(), 0.0f, 1.0f);
        return EntityInfo(scene, entity, true);
    }

    if (tool == "timeline_bind_entity") {
        auto entity = Find(scene, args);
        auto& dir = entity.HasComponent<TimelineDirector>()
            ? entity.GetComponent<TimelineDirector>()
            : entity.AddComponent<TimelineDirector>();
        if (args["timeline_handle"]) dir.Timeline = AssetHandle(Id(args, "timeline_handle"));
        if (args["play_on_start"]) dir.PlayOnStart = args["play_on_start"].as<bool>();
        if (args["loop"]) dir.Loop = args["loop"].as<bool>();
        if (args["slot_id"] && args["target_entity_id"]) {
            auto target = Find(scene, args, "target_entity_id");
            dir.Bindings[Id(args, "slot_id")] = uint64_t(target.GetUUID());
        }
        return Object({
            {"entity_id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
            {"timeline_handle", Quote(std::to_string(uint64_t(dir.Timeline)))},
            {"binding_count", Number(dir.Bindings.size())}
        });
    }

    if (tool == "physics3d_configure_body") {
        auto entity = Find(scene, args);
        auto& rb = entity.HasComponent<Rigidbody3D>() ? entity.GetComponent<Rigidbody3D>() : entity.AddComponent<Rigidbody3D>();
        if (args["body_type"]) {
            const std::string bt = Text(args, "body_type");
            if (bt == "static") rb.Type = Rigidbody3D::BodyType::Static;
            else if (bt == "kinematic") rb.Type = Rigidbody3D::BodyType::Kinematic;
            else if (bt == "dynamic") rb.Type = Rigidbody3D::BodyType::Dynamic;
            else throw Failure("INVALID_ARGUMENT", "body_type must be static, kinematic or dynamic.");
        }
        if (args["mass"]) rb.Mass = std::max(0.001f, args["mass"].as<float>());
        if (args["gravity_factor"]) rb.GravityScale = args["gravity_factor"].as<float>();
        if (args["linear_damping"]) rb.LinearDamping = std::max(0.0f, args["linear_damping"].as<float>());
        if (args["angular_damping"]) rb.AngularDamping = std::max(0.0f, args["angular_damping"].as<float>());

        const std::string collider = OptionalText(args, "collider", "none");
        const bool isTrigger = args["is_trigger"] ? args["is_trigger"].as<bool>() : false;
        if (collider == "box") {
            auto& c = entity.HasComponent<BoxCollider3D>() ? entity.GetComponent<BoxCollider3D>() : entity.AddComponent<BoxCollider3D>();
            if (args["size"]) c.Size = Vector3Argument(args["size"]);
            c.IsTrigger = isTrigger;
        } else if (collider == "sphere") {
            auto& c = entity.HasComponent<SphereCollider3D>() ? entity.GetComponent<SphereCollider3D>() : entity.AddComponent<SphereCollider3D>();
            if (args["radius"]) c.Radius = std::max(0.001f, args["radius"].as<float>());
            c.IsTrigger = isTrigger;
        } else if (collider == "capsule") {
            auto& c = entity.HasComponent<CapsuleCollider3D>() ? entity.GetComponent<CapsuleCollider3D>() : entity.AddComponent<CapsuleCollider3D>();
            if (args["radius"]) c.Radius = std::max(0.001f, args["radius"].as<float>());
            if (args["height"]) c.Height = std::max(0.002f, args["height"].as<float>());
            c.IsTrigger = isTrigger;
        }
        return EntityInfo(scene, entity, true);
    }

    if (tool == "physics3d_configure_joint") {
        auto entity = Find(scene, args);
        const auto* desc = FindDescriptorByStableName(Text(args, "joint_component"));
        Require(desc != nullptr && desc->Has, "UNKNOWN_COMPONENT", "Unknown joint component.");
        if (!desc->Has(entity)) {
            Require(ComponentRegistry::Get().Add(entity, desc->TypeId, error), "EDIT_REJECTED", error);
        }
        if (args["connected_entity_id"] && !args["connected_entity_id"].IsNull()) {
            const uint64_t targetId = Id(args, "connected_entity_id");
            for (const auto& p : desc->Properties) {
                if ((p.StableName == "ConnectedBody" || p.StableName == "ConnectedEntity" || p.EntityReference) && p.Set) {
                    Require(p.Set(entity, targetId, error), "EDIT_REJECTED", error);
                    break;
                }
            }
        }
        if (args["values"] && args["values"].IsMap()) {
            ApplyComponentPropertyMap(scene, entity, *desc, args["values"]);
        }
        return EntityInfo(scene, entity, true);
    }

    if (tool == "physics3d_set_settings") {
        auto settings = scene->GetPhysics3DSettings();
        if (args["gravity"]) settings.Gravity = Vector3Argument(args["gravity"]);
        if (args["fixed_timestep"]) settings.FixedTimestep = args["fixed_timestep"].as<float>();
        if (args["collision_steps"]) settings.CollisionSteps = args["collision_steps"].as<int>();
        scene->SetPhysics3DSettings(settings);
        return Object({
            {"gravity", Value(settings.Gravity)},
            {"fixed_timestep", Number(settings.FixedTimestep)},
            {"collision_steps", Number(settings.CollisionSteps)}
        });
    }

    if (tool == "particle_system_configure") {
        auto entity = Find(scene, args);
        const std::string dim = OptionalText(args, "dimension", "3D");
        const std::string compName = (dim == "2D") ? "TomCat.ParticleSystem2D" : "TomCat.ParticleSystem";
        const auto* desc = FindDescriptorByStableName(compName);
        Require(desc != nullptr && desc->Has, "UNKNOWN_COMPONENT", "Particle component not found: " + compName);
        if (!desc->Has(entity)) {
            Require(ComponentRegistry::Get().Add(entity, desc->TypeId, error), "EDIT_REJECTED", error);
        }
        ApplyComponentPropertyMap(scene, entity, *desc, args["values"]);
        return EntityInfo(scene, entity, true);
    }

    if (tool == "rendering_configure_environment") {
        Entity entity;
        if (args["entity_id"] && !args["entity_id"].IsNull()) {
            entity = Find(scene, args);
        } else {
            auto ids = scene->GetRootEntityUUIDs();
            for (size_t i = 0; i < ids.size(); ++i) {
                auto e = scene->FindEntityByUUID(ids[i]);
                if (e.HasComponent<Environment3D>()) { entity = e; break; }
                auto ch = scene->GetChildrenUUIDs(e);
                ids.insert(ids.end(), ch.begin(), ch.end());
            }
            if (!entity) entity = scene->CreateEntity("Environment3D");
        }
        auto& env = entity.HasComponent<Environment3D>() ? entity.GetComponent<Environment3D>() : entity.AddComponent<Environment3D>();
        if (args["sky_color"]) env.SkyColor = Vector4Argument(args["sky_color"]);
        if (args["ground_color"]) env.GroundColor = Vector4Argument(args["ground_color"]);
        if (args["intensity"]) env.Intensity = args["intensity"].as<float>();
        if (args["ambient_intensity"]) env.AmbientIntensity = args["ambient_intensity"].as<float>();
        if (args["exposure"]) env.Exposure = args["exposure"].as<float>();
        if (args["bloom_strength"]) env.BloomStrength = args["bloom_strength"].as<float>();
        if (args["ao_strength"]) env.AOStrength = args["ao_strength"].as<float>();
        if (args["fog_enabled"]) env.FogEnabled = args["fog_enabled"].as<bool>();
        if (args["fog_color"]) env.FogColor = Vector4Argument(args["fog_color"]);
        if (args["fog_start"]) env.FogStart = args["fog_start"].as<float>();
        if (args["fog_end"]) env.FogEnd = args["fog_end"].as<float>();
        if (args["aa_mode"]) env.AntiAliasingMode = args["aa_mode"].as<int32_t>();
        if (args["realtime_gi"]) env.RealtimeGIEnabled = args["realtime_gi"].as<bool>();
        return EntityInfo(scene, entity, true);
    }

    if (tool == "rendering_create_light") {
        Entity entity = scene->CreateEntity(Text(args, "name"));
        auto& t = entity.GetComponent<Transform>();
        if (args["position"]) t._Translation = Vector3Argument(args["position"]);
        if (args["rotation"]) t._Rotation = Vector3Argument(args["rotation"]);
        scene->SetWorldTransform(entity, t.GetTransform());
        auto& light = entity.AddComponent<Light3D>();
        const std::string lt = Text(args, "type");
        light.Type = (lt == "directional") ? 0 : (lt == "point") ? 1 : (lt == "spot") ? 2 : -1;
        Require(light.Type >= 0, "INVALID_ARGUMENT", "type must be directional, point or spot.");
        if (args["color"]) light.Color = Vector4Argument(args["color"]);
        if (args["intensity"]) light.Intensity = args["intensity"].as<float>();
        if (args["range"]) light.Range = args["range"].as<float>();
        if (args["inner_angle"]) light.InnerAngle = args["inner_angle"].as<float>();
        if (args["outer_angle"]) light.OuterAngle = args["outer_angle"].as<float>();
        if (args["cast_shadows"]) light.CastShadows = args["cast_shadows"].as<bool>();
        return EntityInfo(scene, entity, true);
    }

    if (tool == "rendering_create_reflection_probe") {
        Entity entity = scene->CreateEntity(Text(args, "name"));
        if (args["position"]) {
            auto& t = entity.GetComponent<Transform>();
            t._Translation = Vector3Argument(args["position"]);
            scene->SetWorldTransform(entity, t.GetTransform());
        }
        auto& probe = entity.AddComponent<ReflectionProbeComponent>();
        if (args["box_size"]) {
            probe.InfluenceBoxSize = Vector3Argument(args["box_size"]);
            probe.ProjectionBoxSize = probe.InfluenceBoxSize;
        }
        if (args["intensity"]) probe.Intensity = args["intensity"].as<float>();
        if (args["resolution"]) probe.Resolution = args["resolution"].as<int32_t>();
        if (args["box_projection"]) probe.BoxProjection = args["box_projection"].as<bool>();
        return EntityInfo(scene, entity, true);
    }

    if (tool == "ui_create_canvas") {
        const std::string name = OptionalText(args, "name", "Canvas");
        Entity canvasEnt = scene->CreateEntity(name);
        const auto* canvasDesc = FindDescriptorByStableName("TomCat.Canvas");
        Require(canvasDesc != nullptr, "UNKNOWN_COMPONENT", "Canvas component not registered.");
        Require(ComponentRegistry::Get().Add(canvasEnt, canvasDesc->TypeId, error), "EDIT_REJECTED", error);
        if (args["render_mode"]) {
            for (const auto& p : canvasDesc->Properties) {
                if (p.StableName == "RenderMode" && p.Set) {
                    Require(p.Set(canvasEnt, args["render_mode"].as<int32_t>(), error), "EDIT_REJECTED", error);
                    break;
                }
            }
        }
        if (args["reference_resolution"]) {
            const glm::vec2 ref = Vector2Argument(args["reference_resolution"]);
            for (const auto& p : canvasDesc->Properties) {
                if (p.StableName == "ReferenceResolution" && p.Set) {
                    Require(p.Set(canvasEnt, ref, error), "EDIT_REJECTED", error);
                    break;
                }
            }
        }
        // Ensure a UIEventSystem exists in the scene.
        const auto* evDesc = FindDescriptorByStableName("TomCat.UIEventSystem");
        if (evDesc && evDesc->Has) {
            bool hasEventSystem = false;
            auto ids = scene->GetRootEntityUUIDs();
            for (size_t i = 0; i < ids.size(); ++i) {
                auto e = scene->FindEntityByUUID(ids[i]);
                if (evDesc->Has(e)) { hasEventSystem = true; break; }
                auto ch = scene->GetChildrenUUIDs(e);
                ids.insert(ids.end(), ch.begin(), ch.end());
            }
            if (!hasEventSystem) {
                Entity ev = scene->CreateEntity("EventSystem");
                (void)ComponentRegistry::Get().Add(ev, evDesc->TypeId, error);
            }
        }
        return EntityInfo(scene, canvasEnt, true);
    }

    if (tool == "ui_create_widget") {
        const std::string name = Text(args, "name");
        const std::string widget = Text(args, "widget");
        Entity entity = scene->CreateEntity(name);
        if (args["parent_id"] && !args["parent_id"].IsNull()) {
            auto parent = Find(scene, args, "parent_id");
            SceneCommandBuffer cmds(*scene);
            cmds.ReparentEntity(entity.GetUUID(), parent.GetUUID());
            Require(cmds.Flush(error), "EDIT_REJECTED", error);
        }
        const auto* rectDesc = FindDescriptorByStableName("TomCat.RectTransform");
        if (rectDesc && rectDesc->Has && !rectDesc->Has(entity)) {
            Require(ComponentRegistry::Get().Add(entity, rectDesc->TypeId, error), "EDIT_REJECTED", error);
        }
        if (rectDesc) {
            auto setRect = [&](const std::string& propName, const glm::vec2& v) {
                for (const auto& p : rectDesc->Properties)
                    if (p.StableName == propName && p.Set) (void)p.Set(entity, v, error);
            };
            if (args["position"]) setRect("AnchoredPosition", Vector2Argument(args["position"]));
            if (args["size"]) setRect("SizeDelta", Vector2Argument(args["size"]));
            if (args["anchor_min"]) setRect("AnchorMin", Vector2Argument(args["anchor_min"]));
            if (args["anchor_max"]) setRect("AnchorMax", Vector2Argument(args["anchor_max"]));
        }

        auto addComp = [&](const std::string& compName) -> const ComponentDescriptor* {
            const auto* d = FindDescriptorByStableName(compName);
            Require(d != nullptr, "UNKNOWN_COMPONENT", "Missing UI component: " + compName);
            if (!d->Has(entity)) Require(ComponentRegistry::Get().Add(entity, d->TypeId, error), "EDIT_REJECTED", error);
            return d;
        };

        const ComponentDescriptor* primaryDesc = nullptr;
        if (widget == "panel" || widget == "image") primaryDesc = addComp("TomCat.UIImage");
        else if (widget == "text") primaryDesc = addComp("TomCat.UIText");
        else if (widget == "button") { addComp("TomCat.UIImage"); primaryDesc = addComp("TomCat.UIButton"); }
        else if (widget == "slider") primaryDesc = addComp("TomCat.UISlider");
        else if (widget == "input_field") { addComp("TomCat.UIImage"); primaryDesc = addComp("TomCat.UIInputField"); }
        else if (widget == "scroll_view") { addComp("TomCat.UIImage"); primaryDesc = addComp("TomCat.UIScrollView"); }
        else throw Failure("INVALID_ARGUMENT", "Unknown UI widget kind: " + widget);

        if (args["color"]) {
            const glm::vec4 c = Vector4Argument(args["color"]);
            if (const auto* imgDesc = FindDescriptorByStableName("TomCat.UIImage"); imgDesc && imgDesc->Has(entity)) {
                for (const auto& p : imgDesc->Properties)
                    if (p.StableName == "Color" && p.Set) (void)p.Set(entity, c, error);
            } else if (primaryDesc) {
                for (const auto& p : primaryDesc->Properties)
                    if (p.StableName == "Color" && p.Set) (void)p.Set(entity, c, error);
            }
        }
        if (args["text"]) {
            const std::string txt = Text(args, "text");
            if (const auto* txtDesc = FindDescriptorByStableName("TomCat.UIText"); txtDesc) {
                if (widget == "text") {
                    for (const auto& p : txtDesc->Properties)
                        if (p.StableName == "Text" && p.Set) (void)p.Set(entity, txt, error);
                    if (args["font_size"]) {
                        for (const auto& p : txtDesc->Properties)
                            if (p.StableName == "FontSize" && p.Set) (void)p.Set(entity, args["font_size"].as<float>(), error);
                    }
                } else if (widget == "button") {
                    Entity label = scene->CreateEntity(name + "_Label");
                    SceneCommandBuffer cmds(*scene);
                    cmds.ReparentEntity(label.GetUUID(), entity.GetUUID());
                    (void)cmds.Flush(error);
                    if (rectDesc) (void)ComponentRegistry::Get().Add(label, rectDesc->TypeId, error);
                    (void)ComponentRegistry::Get().Add(label, txtDesc->TypeId, error);
                    for (const auto& p : txtDesc->Properties)
                        if (p.StableName == "Text" && p.Set) (void)p.Set(label, txt, error);
                }
            }
        }
        return EntityInfo(scene, entity, true);
    }

    if (tool == "ui_configure_layout") {
        auto entity = Find(scene, args);
        const auto* desc = FindDescriptorByStableName("TomCat.UILayoutGroup");
        Require(desc != nullptr && desc->Has, "UNKNOWN_COMPONENT", "UILayoutGroup not registered.");
        if (!desc->Has(entity)) Require(ComponentRegistry::Get().Add(entity, desc->TypeId, error), "EDIT_REJECTED", error);
        ApplyComponentPropertyMap(scene, entity, *desc, args["values"]);
        return EntityInfo(scene, entity, true);
    }

    if (tool == "ui_configure_theme") {
        auto entity = Find(scene, args);
        const auto* desc = FindDescriptorByStableName(Text(args, "component"));
        Require(desc != nullptr && desc->Has, "UNKNOWN_COMPONENT", "UI theme component not registered.");
        if (!desc->Has(entity)) Require(ComponentRegistry::Get().Add(entity, desc->TypeId, error), "EDIT_REJECTED", error);
        ApplyComponentPropertyMap(scene, entity, *desc, args["values"]);
        return EntityInfo(scene, entity, true);
    }

    handled = false;
    return "{}";
}

std::string AutomationBridge::ExecuteDomainModuleToolA(
    EditorLayer& editor, const std::string& tool, const YAML::Node& args, bool& handled)
{
    handled = true;
    std::string error;

    // ==================== TERRAIN ====================
    if (tool == "terrain_get_info") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        auto entity = Find(editor.m_ActiveScene, args);
        TerrainSurfaceV2 surface;
        std::filesystem::path objPath;
        LoadTerrainSurfaceForEntity(entity, surface, objPath);
        std::vector<std::string> layers;
        for (uint32_t i = 0; i < surface.GetActiveLayerCount(); ++i) {
            const auto& l = surface.Layers[i];
            layers.push_back(Object({
                {"index", Number(i)},
                {"name", Quote(l.Name)},
                {"tiling_scale", Number(l.TilingScale)},
                {"default_albedo", Value(l.DefaultAlbedo)},
                {"default_roughness", Number(l.DefaultRoughness)}
            }));
        }
        return Object({
            {"entity_id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
            {"chunks", Number(surface.Chunks.size())},
            {"chunks_x", Number(surface.ChunksX)},
            {"chunks_z", Number(surface.ChunksZ)},
            {"chunk_cells", Number(surface.ChunkCells)},
            {"spacing", Number(surface.Spacing)},
            {"width_x", Number(surface.TotalWidthX())},
            {"width_z", Number(surface.TotalWidthZ())},
            {"max_height", Number(surface.MaxHeightMeters())},
            {"hole_cells", Number(surface.CountHoleCells())},
            {"active_layers", Number(surface.GetActiveLayerCount())},
            {"layers", Array(layers)}
        });
    }

    if (tool == "terrain_sculpt" || tool == "terrain_paint_layer" || tool == "terrain_set_holes"
        || tool == "terrain_grade_road" || tool == "terrain_manage_chunks" || tool == "terrain_configure_layers")
    {
        Require(editor.m_SceneState == EditorLayer::SceneState::Edit, "EDIT_MODE_REQUIRED", "Stop Play before editing terrain.");
        Require(bool(editor.m_EditorScene), "NO_SCENE", "Open a scene first.");
        auto entity = Find(editor.m_EditorScene, args);
        TerrainSurfaceV2 surface;
        std::filesystem::path objPath;
        LoadTerrainSurfaceForEntity(entity, surface, objPath);

        bool modified = false;
        std::string extraJson;

        if (tool == "terrain_sculpt") {
            const std::string mode = Text(args, "mode");
            if (mode == "flatten") {
                const float h = args["target_height"] ? args["target_height"].as<float>() : 0.0f;
                surface.FlattenAll(h);
                modified = true;
            } else {
                const float x = args["x"].as<float>();
                const float z = args["z"].as<float>();
                const float radius = args["radius"] ? args["radius"].as<float>() : 12.0f;
                const float strength = args["strength"] ? args["strength"].as<float>() : 0.5f;
                const float targetH = args["target_height"] ? args["target_height"].as<float>() : 10.0f;
                const float falloff = args["falloff"] ? args["falloff"].as<float>() : 0.32f;
                TerrainSurfaceData::Brush brush = TerrainSurfaceData::RaiseLower;
                bool invert = false;
                if (mode == "raise") { brush = TerrainSurfaceData::RaiseLower; invert = false; }
                else if (mode == "lower") { brush = TerrainSurfaceData::RaiseLower; invert = true; }
                else if (mode == "smooth") { brush = TerrainSurfaceData::Smooth; }
                else if (mode == "set_height") { brush = TerrainSurfaceData::SetHeight; }
                else throw Failure("INVALID_ARGUMENT", "Unknown terrain sculpt mode: " + mode);
                surface.BeginStroke();
                modified = surface.StampStroke(brush, {x, z}, radius, strength, targetH, 0, invert, falloff);
                surface.EndStroke(false);
            }
        } else if (tool == "terrain_paint_layer") {
            const float x = args["x"].as<float>();
            const float z = args["z"].as<float>();
            const float radius = args["radius"].as<float>();
            const float strength = args["strength"] ? args["strength"].as<float>() : 0.7f;
            const uint32_t layerIndex = args["layer_index"].as<uint32_t>();
            const float falloff = args["falloff"] ? args["falloff"].as<float>() : 0.32f;
            surface.BeginStroke();
            modified = surface.StampStroke(TerrainSurfaceData::Paint, {x, z}, radius, strength, 0.0f, layerIndex, false, falloff);
            surface.EndStroke(false);
        } else if (tool == "terrain_set_holes") {
            if (args["cells"] && args["cells"].IsSequence()) {
                for (const auto& cell : args["cells"]) {
                    const int32_t cx = cell["x"].as<int32_t>();
                    const int32_t cz = cell["z"].as<int32_t>();
                    const bool hole = cell["hole"] ? cell["hole"].as<bool>() : true;
                    surface.SetHoleCell(cx, cz, hole);
                    modified = true;
                }
            } else {
                const float x = args["x"].as<float>();
                const float z = args["z"].as<float>();
                const float radius = args["radius"] ? args["radius"].as<float>() : 8.0f;
                const bool hole = args["hole"] ? args["hole"].as<bool>() : true;
                surface.BeginStroke();
                modified = surface.StampStroke(TerrainSurfaceData::Holes, {x, z}, radius, 1.0f, 0.0f, 0, !hole, 0.0f);
                surface.EndStroke(false);
            }
        } else if (tool == "terrain_grade_road") {
            const auto points = args["points"];
            Require(points.IsSequence() && points.size() >= 2, "INVALID_ARGUMENT", "Expected at least 2 road points.");
            const float radius = args["radius"].as<float>();
            const float strength = args["strength"] ? args["strength"].as<float>() : 0.8f;
            const float falloff = args["falloff"] ? args["falloff"].as<float>() : 0.35f;
            const uint32_t layerIndex = args["layer_index"] ? args["layer_index"].as<uint32_t>() : 1u;
            const float maxCutFill = args["max_cut_fill"] ? args["max_cut_fill"].as<float>() : 0.0f;
            uint32_t gradedSegments = 0;
            for (size_t i = 0; i + 1 < points.size(); ++i) {
                const glm::vec3 a = Vector3Argument(points[i]);
                const glm::vec3 b = Vector3Argument(points[i + 1]);
                if (GradeTerrainRoad(surface, a, b, radius, strength, falloff, layerIndex, maxCutFill)) {
                    modified = true;
                    ++gradedSegments;
                }
            }
            extraJson = std::to_string(gradedSegments);
        } else if (tool == "terrain_manage_chunks") {
            const std::string action = Text(args, "action");
            const TerrainTileInitMode initMode = (OptionalText(args, "init_mode", "continue_boundary") == "flat")
                ? TerrainTileInitMode::Flat : TerrainTileInitMode::ContinueBoundary;
            const float flatH = args["flat_height"] ? args["flat_height"].as<float>() : 0.0f;
            if (action == "add") {
                modified = surface.AddChunk(args["chunk_x"].as<int32_t>(), args["chunk_z"].as<int32_t>(), initMode, flatH, false, false);
                Require(modified, "EDIT_REJECTED", "Could not add terrain chunk (exists or exceeds MaxChunks).");
            } else if (action == "remove") {
                std::string reason;
                modified = surface.RemoveChunk(args["chunk_x"].as<int32_t>(), args["chunk_z"].as<int32_t>(), &reason, false);
                Require(modified, "EDIT_REJECTED", reason.empty() ? "Could not remove terrain chunk." : reason);
            } else if (action == "batch_expand") {
                const auto res = surface.BatchExpand(
                    args["min_x"].as<int32_t>(), args["min_z"].as<int32_t>(),
                    args["max_x"].as<int32_t>(), args["max_z"].as<int32_t>(),
                    initMode, flatH, false);
                modified = res.Added > 0;
                extraJson = std::to_string(res.Added);
            } else throw Failure("INVALID_ARGUMENT", "Unknown chunk action: " + action);
        } else if (tool == "terrain_configure_layers") {
            const std::string action = Text(args, "action");
            if (action == "list") {
                std::vector<std::string> layers;
                for (uint32_t i = 0; i < surface.GetActiveLayerCount(); ++i) {
                    const auto& l = surface.Layers[i];
                    layers.push_back(Object({
                        {"index", Number(i)}, {"name", Quote(l.Name)},
                        {"tiling_scale", Number(l.TilingScale)},
                        {"default_albedo", Value(l.DefaultAlbedo)},
                        {"default_roughness", Number(l.DefaultRoughness)}
                    }));
                }
                return Object({{"layers", Array(layers)}, {"active_count", Number(surface.GetActiveLayerCount())}});
            } else if (action == "add") {
                TerrainPbrLayerRef layer;
                layer.Name = OptionalText(args, "name", "Layer");
                if (args["albedo"]) layer.Albedo = AssetHandle(Id(args, "albedo"));
                if (args["normal"]) layer.Normal = AssetHandle(Id(args, "normal"));
                if (args["roughness"]) layer.Roughness = AssetHandle(Id(args, "roughness"));
                if (args["tiling_scale"]) layer.TilingScale = args["tiling_scale"].as<float>();
                if (args["default_albedo"]) layer.DefaultAlbedo = Vector3Argument(args["default_albedo"]);
                if (args["default_roughness"]) layer.DefaultRoughness = args["default_roughness"].as<float>();
                const int32_t idx = surface.AddLayer(layer, false);
                Require(idx >= 0, "EDIT_REJECTED", "Terrain already at maximum 8 PBR layers.");
                modified = true;
                extraJson = std::to_string(idx);
            } else if (action == "remove") {
                const uint32_t idx = args["layer_index"].as<uint32_t>();
                const uint32_t fb = args["fallback_index"] ? args["fallback_index"].as<uint32_t>() : 0u;
                modified = surface.RemoveLayer(idx, fb, false);
                Require(modified, "EDIT_REJECTED", "Could not remove terrain layer.");
            } else throw Failure("INVALID_ARGUMENT", "Unknown layer action: " + action);
        }

        if (modified) {
            AssetHandle meshH{0}, albedoH{0};
            PersistTerrainSurfaceAssets(surface, objPath, meshH, albedoH);
            auto& tComp = entity.GetComponent<Terrain>();
            tComp.Data = meshH;
            if (uint64_t(albedoH) != 0) tComp.Albedo = albedoH;
        }
        return Object({
            {"modified", modified ? "true" : "false"},
            {"chunks", Number(surface.Chunks.size())},
            {"hole_cells", Number(surface.CountHoleCells())},
            {"active_layers", Number(surface.GetActiveLayerCount())},
            {"state_hash", Quote(std::to_string(surface.ComputeStateHash()))}
        });
    }

    // ==================== OPEN WORLD ====================
    if (tool == "world_partition_create") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        const std::string name = Text(args, "name");
        const int32_t minX = args["min_x"] ? args["min_x"].as<int32_t>() : -1;
        const int32_t maxX = args["max_x"] ? args["max_x"].as<int32_t>() : 1;
        const int32_t minZ = args["min_z"] ? args["min_z"].as<int32_t>() : -1;
        const int32_t maxZ = args["max_z"] ? args["max_z"].as<int32_t>() : 1;
        const double cellSize = args["cell_size"] ? args["cell_size"].as<double>() : 256.0;
        auto manifest = WorldManifest::CreateGrid(name, minX, maxX, minZ, maxZ, cellSize);
        if (args["active_radius"]) manifest.ActiveRadius = args["active_radius"].as<int32_t>();
        if (args["retain_radius"]) manifest.RetainRadius = args["retain_radius"].as<int32_t>();
        const auto val = manifest.Validate();
        Require(val.Valid, "INVALID_ASSET", val.Errors.empty() ? "Invalid world manifest." : val.Errors.front());
        Require(manifest.SaveToFile(path, &error), "SAVE_FAILED", error);
        const auto handle = AssetManager::Get().ImportAsset(path);
        return Object({
            {"path", Quote(PathToUTF8(path))},
            {"handle", Quote(std::to_string(uint64_t(handle)))},
            {"cell_count", Number(manifest.Cells.size())},
            {"cell_size", Number(manifest.CellSize)}
        });
    }

    if (tool == "world_partition_get_info" || tool == "world_partition_set_cell") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        WorldManifest manifest;
        Require(manifest.LoadFromFile(path, &error), "READ_FAILED", error);
        if (tool == "world_partition_set_cell") {
            const int32_t x = args["x"].as<int32_t>();
            const int32_t z = args["z"].as<int32_t>();
            auto it = std::find_if(manifest.Cells.begin(), manifest.Cells.end(),
                [&](const auto& c) { return c.X == x && c.Z == z; });
            if (it == manifest.Cells.end()) {
                WorldManifestCell c;
                c.X = x; c.Z = z;
                c.BoundsMin = {float(x * manifest.CellSize), -1000.0f, float(z * manifest.CellSize)};
                c.BoundsMax = {float((x + 1) * manifest.CellSize), 1000.0f, float((z + 1) * manifest.CellSize)};
                manifest.Cells.push_back(c);
                it = std::prev(manifest.Cells.end());
            }
            if (args["scene_handle"]) it->SceneHandle = AssetHandle(Id(args, "scene_handle"));
            if (args["scene_path"]) it->ScenePathHint = Text(args, "scene_path");
            if (args["hlod_handle"]) it->HlodProxyHandle = AssetHandle(Id(args, "hlod_handle"));
            Require(manifest.SaveToFile(path, &error), "SAVE_FAILED", error);
        }
        const auto val = manifest.Validate();
        std::vector<std::string> cells;
        for (const auto& c : manifest.Cells) {
            cells.push_back(Object({
                {"x", Number(c.X)}, {"z", Number(c.Z)},
                {"scene_handle", Quote(std::to_string(uint64_t(c.SceneHandle)))},
                {"scene_path", Quote(c.ScenePathHint)},
                {"hlod_handle", Quote(std::to_string(uint64_t(c.HlodProxyHandle)))}
            }));
        }
        return Object({
            {"world_name", Quote(manifest.WorldName)},
            {"cell_size", Number(manifest.CellSize)},
            {"active_radius", Number(manifest.ActiveRadius)},
            {"retain_radius", Number(manifest.RetainRadius)},
            {"valid", val.Valid ? "true" : "false"},
            {"cells", Array(cells)}
        });
    }

    if (tool == "foliage_get_info") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        auto entity = Find(editor.m_ActiveScene, args);
        Require(entity.HasComponent<FoliageComponent>(), "MISSING_COMPONENT", "Expected TomCat.Foliage.");
        auto foliage = entity.ReadComponent<FoliageComponent>();
        foliage.EnsureInstancesDecoded();
        std::vector<ManagedFoliageInstance> managed;
        managed.reserve(foliage.Instances.size());
        uint64_t id = 1;
        for (const auto& inst : foliage.Instances) {
            ManagedFoliageInstance m;
            m.InstanceId = id++;
            m.LocalPosition = inst.Position;
            m.UniformScale = inst.Scale;
            managed.push_back(m);
        }
        const glm::vec3 camPos = args["camera_position"] ? Vector3Argument(args["camera_position"]) : editor.m_EditorCamera.GetPosition();
        FoliageLodSystem lod;
        const auto res = lod.EvaluateAndBucket(managed, camPos);
        return Object({
            {"entity_id", Quote(std::to_string(uint64_t(entity.GetUUID())))},
            {"instance_count", Number(foliage.Instances.size())},
            {"visible_instances", Number(res.VisibleInstances)},
            {"near_count", Number(res.NearCount)},
            {"mid_count", Number(res.MidCount)},
            {"billboard_count", Number(res.BillboardCount)},
            {"culled_count", Number(res.CulledCount)},
            {"draw_call_buckets", Number(res.DrawCallBuckets)}
        });
    }

    if (tool == "hlod_bake") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        const auto outDir = AssetPath(editor.m_CurrentProject, Text(args, "output_dir"));
        std::error_code ec;
        std::filesystem::create_directories(outDir, ec);
        BatchHlodBuildOptions opts;
        if (args["cell_size"]) opts.CellSize = args["cell_size"].as<double>();
        if (args["target_triangles"]) opts.TargetTrianglesPerCluster = args["target_triangles"].as<uint32_t>();
        if (args["incremental"]) opts.Incremental = args["incremental"].as<bool>();

        std::vector<HlodSourceMeshEntry> entries;
        const uint32_t collected = BatchHlodBuilder::CollectEntriesFromScene(*editor.m_ActiveScene, entries, &error);

        auto formatReport = [](const BatchHlodBuildReport& rep, uint32_t srcCount) {
            std::vector<std::string> clusters;
            for (const auto& c : rep.Clusters) {
                clusters.push_back(Object({
                    {"cell_x", Number(c.CellX)}, {"cell_z", Number(c.CellZ)},
                    {"source_triangles", Number(c.SourceTriangleCount)},
                    {"proxy_triangles", Number(c.ProxyTriangleCount)},
                    {"exported_obj", Quote(c.ExportedObjPath)}
                }));
            }
            return Object({
                {"succeeded", rep.Succeeded ? "true" : "false"},
                {"collected_entries", Number(srcCount)},
                {"clusters_rebuilt", Number(rep.ClustersRebuilt)},
                {"clusters_reused", Number(rep.ClustersReused)},
                {"excluded_entities", Number(rep.ExcludedEntities)},
                {"clusters", Array(clusters)},
                {"error", Quote(rep.Error)}
            });
        };

        if (args["async"] && args["async"].as<bool>()) {
            const std::string jobId = editor.m_AutomationJobs.SubmitAsync("hlod_bake", "Bake HLOD Proxies",
                [entries = std::move(entries), opts, outDir, collected, formatReport](AutomationJobContext& ctx) mutable -> std::string {
                    ctx.Log("Starting HLOD build for " + std::to_string(collected) + " entries");
                    ctx.SetProgress(0.2f, "building_clusters");
                    const auto report = BatchHlodBuilder::BuildAndExportProxies(entries, opts, outDir, nullptr,
                        [&ctx]() { return ctx.IsCancelled(); });
                    if (!report.Succeeded && !report.Canceled)
                        throw std::runtime_error(report.Error.empty() ? "HLOD bake failed." : report.Error);
                    ctx.SetProgress(1.0f, "completed");
                    ctx.Log("HLOD build finished: " + std::to_string(report.Clusters.size()) + " clusters");
                    return formatReport(report, collected);
                });
            return Object({{"job_id", Quote(jobId)}, {"async", "true"}});
        }

        const auto report = BatchHlodBuilder::BuildAndExportProxies(entries, opts, outDir);
        Require(report.Succeeded, "BAKE_FAILED", report.Error.empty() ? "HLOD bake failed." : report.Error);
        return formatReport(report, collected);
    }

    // ==================== SKELETAL ANIMATION ====================
    if (tool == "avatar_guess" || tool == "avatar_validate") {
        const AssetHandle skelHandle(Id(args, "skeleton_handle"));
        auto skel = AssetManager::Get().LoadSharedSkeleton(skelHandle);
        Require(bool(skel), "INVALID_ASSET", "Skeleton asset unavailable or contains no skeleton.");
        if (tool == "avatar_guess") {
            auto avatar = GuessAvatar(*skel);
            auto report = BindAvatar(avatar, *skel);
            std::vector<std::string> mappings;
            for (size_t i = 0; i < avatar.Mappings.size(); ++i) {
                const auto& m = avatar.Mappings[i];
                if (m.SourceBoneIndex < 0) continue;
                mappings.push_back(Object({
                    {"humanoid_bone", Quote(HumanoidAvatarAsset::BoneToString(HumanoidBone(i)))},
                    {"bone_index", Number(m.SourceBoneIndex)},
                    {"bone_name", Quote(m.SourceBoneName)},
                    {"bone_path", Quote(m.SourceBonePath)}
                }));
            }
            return Object({
                {"valid", report.Valid ? "true" : "false"},
                {"bone_count", Number(skel->Bones.size())},
                {"mapped_count", Number(mappings.size())},
                {"mappings", Array(mappings)}
            });
        } else {
            HumanoidAvatarAsset avatar;
            Require(avatar.DeserializeFromYaml(Text(args, "mapping_text"), &error), "INVALID_ASSET", error);
            auto report = BindAvatar(avatar, *skel);
            std::vector<std::string> errs;
            for (const auto& e : report.Errors) errs.push_back(Quote(e));
            return Object({
                {"valid", report.Valid ? "true" : "false"},
                {"errors", Array(errs)}
            });
        }
    }

    if (tool == "montage_create" || tool == "montage_edit") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        AnimationMontage montage;
        if (tool == "montage_edit") {
            const std::string text = ReadAutomationText(path);
            Require(AnimationMontage::Decode(text, montage, error), "INVALID_ASSET", error);
        }
        if (args["slot_key"]) montage.SlotKey = Text(args, "slot_key");
        if (args["blend_in_ticks"]) montage.BlendIn = args["blend_in_ticks"].as<int64_t>();
        if (args["blend_out_ticks"]) montage.BlendOut = args["blend_out_ticks"].as<int64_t>();
        if (args["segments"] && args["segments"].IsSequence()) {
            montage.Segments.clear();
            uint64_t sid = 1;
            for (const auto& s : args["segments"]) {
                AnimationMontage::Segment seg;
                seg.Id = s["id"] ? ParseUInt64String(s["id"].as<std::string>(), "id") : sid++;
                seg.Clip = AssetHandle(Id(s, "clip_handle"));
                seg.In = s["in_ticks"] ? s["in_ticks"].as<int64_t>() : 0;
                seg.Out = s["out_ticks"] ? s["out_ticks"].as<int64_t>() : AnimationMontage::Ticks;
                seg.Rate = s["rate"] ? s["rate"].as<double>() : 1.0;
                montage.Segments.push_back(seg);
            }
        }
        if (args["sections"] && args["sections"].IsSequence()) {
            montage.Sections.clear();
            uint64_t secId = 1;
            for (const auto& s : args["sections"]) {
                AnimationMontage::Section sec;
                sec.Id = s["id"] ? ParseUInt64String(s["id"].as<std::string>(), "id") : secId++;
                sec.Name = Text(s, "name");
                sec.Start = s["start_ticks"] ? s["start_ticks"].as<int64_t>() : 0;
                sec.Next = s["next_id"] ? ParseUInt64String(s["next_id"].as<std::string>(), "next_id") : 0;
                montage.Sections.push_back(sec);
            }
        }
        if (args["add_section"] && args["add_section"].IsMap()) {
            const auto s = args["add_section"];
            uint64_t nextId = 1;
            for (const auto& ex : montage.Sections) nextId = std::max(nextId, ex.Id + 1);
            montage.Sections.push_back({nextId, Text(s, "name"), s["start_ticks"] ? s["start_ticks"].as<int64_t>() : 0, 0});
        }
        if (args["add_notify"] && args["add_notify"].IsMap()) {
            const auto n = args["add_notify"];
            uint64_t nextId = 1;
            for (const auto& ex : montage.Notifies) nextId = std::max(nextId, ex.Id + 1);
            const uint64_t secId = n["section_id"] ? ParseUInt64String(n["section_id"].as<std::string>(), "section_id")
                : (montage.Sections.empty() ? 1 : montage.Sections.front().Id);
            montage.Notifies.push_back({nextId, secId, Text(n, "key"),
                n["offset_ticks"] ? n["offset_ticks"].as<int64_t>() : 0,
                n["duration_ticks"] ? n["duration_ticks"].as<int64_t>() : 0});
        }
        if (montage.Sections.empty()) {
            montage.Sections.push_back({1, "Default", 0, 0});
        }
        montage.Entry = montage.Sections.front().Id;
        const auto& registry = AssetManager::Get().GetRegistry();
        for (const auto& segment : montage.Segments) {
            const auto* meta = registry.GetMetadata(segment.Clip);
            const auto* sub = registry.GetSubAsset(segment.Clip);
            const auto* owner = sub ? registry.GetSubAssetOwner(segment.Clip) : nullptr;
            Require((meta && !meta->IsMissing && meta->Type == AssetType::SkeletalClip)
                || (sub && sub->Type == AssetType::SkeletalClip && owner && !owner->IsMissing),
                "INVALID_ASSET", "Expected a SkeletalClip handle from asset_import.sub_assets.");
        }
        std::string encoded;
        Require(montage.Validate(error) && montage.Encode(encoded, error), "INVALID_ASSET", error);
        Require(FileSystem::WriteFileAtomically(path, encoded, error), "WRITE_FAILED", error);
        const auto handle = AssetManager::Get().ImportAsset(path);
        return Object({
            {"path", Quote(PathToUTF8(path))},
            {"handle", Quote(std::to_string(uint64_t(handle)))},
            {"segment_count", Number(montage.Segments.size())},
            {"section_count", Number(montage.Sections.size())},
            {"notify_count", Number(montage.Notifies.size())}
        });
    }

    if (tool == "animator_3d_control") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        auto entity = Find(editor.m_ActiveScene, args);
        Require(entity.HasComponent<Animator3DComponent>(), "MISSING_COMPONENT", "Expected TomCat.Animator3D.");
        auto& anim = entity.GetComponent<Animator3DComponent>();
        const std::string action = Text(args, "action");
        if (action == "play") anim.Playing = true;
        else if (action == "pause") anim.Playing = false;
        else if (action == "set_speed") anim.Speed = args["speed"].as<float>();
        else if (action == "set_clip") { anim.ClipName = Text(args, "clip_name"); ++anim.Runtime.Restart; }
        else if (action != "status") throw Failure("INVALID_ARGUMENT", "Unknown animator_3d action: " + action);
        return Object({
            {"playing", anim.Playing ? "true" : "false"},
            {"speed", Number(anim.Speed)},
            {"time", Number(anim.Runtime.Time)},
            {"clip_name", Quote(anim.ClipName)},
            {"resolved_clip", Quote(anim.Runtime.ResolvedClipName)}
        });
    }

    // ==================== TIMELINE ====================
    if (tool == "timeline_create") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        TimelineAsset tl;
        const double secs = args["duration_seconds"] ? args["duration_seconds"].as<double>() : 6.0;
        tl.DurationTicks = static_cast<int64_t>(std::llround(secs * double(TimelineAsset::Ticks)));
        tl.DisplayRate = args["display_rate"] ? args["display_rate"].as<int>() : 30;
        std::string encoded;
        Require(tl.Validate(error) && tl.Encode(encoded, error), "INVALID_ASSET", error);
        Require(FileSystem::WriteFileAtomically(path, encoded, error), "WRITE_FAILED", error);
        const auto handle = AssetManager::Get().ImportAsset(path);
        return Object({
            {"path", Quote(PathToUTF8(path))},
            {"handle", Quote(std::to_string(uint64_t(handle)))},
            {"duration_seconds", Number(secs)},
            {"display_rate", Number(tl.DisplayRate)}
        });
    }

    if (tool == "timeline_add_track" || tool == "timeline_add_clip") {
        const auto path = AssetPath(editor.m_CurrentProject, Text(args, "path"));
        TimelineAsset tl;
        Require(TimelineAsset::Decode(ReadAutomationText(path), tl, error), "INVALID_ASSET", error);
        if (tool == "timeline_add_track") {
            auto kind = ParseTimelineKind(Text(args, "kind"));
            const std::string name = Text(args, "name");
            uint64_t nextSlot = 1, nextTrack = 1;
            for (const auto& s : tl.Slots) nextSlot = std::max(nextSlot, s.Id + 1);
            for (const auto& t : tl.Tracks) nextTrack = std::max(nextTrack, t.Id + 1);
            // Camera tracks map to a Brain track paired with a Brain slot and Camera slot.
            if (kind == TimelineAsset::Kind::Camera) {
                kind = TimelineAsset::Kind::Brain;
            }
            uint64_t slotId = 0;
            uint64_t cameraSlotId = 0;
            if (kind != TimelineAsset::Kind::Signal && kind != TimelineAsset::Kind::Audio) {
                slotId = nextSlot++;
                tl.Slots.push_back({slotId, name + "_Slot", kind});
                if (kind == TimelineAsset::Kind::Brain) {
                    cameraSlotId = nextSlot++;
                    tl.Slots.push_back({cameraSlotId, name + "_Camera", TimelineAsset::Kind::Camera});
                }
            }
            TimelineAsset::Track track;
            track.Id = nextTrack;
            track.Name = name;
            track.Type = kind;
            track.SlotId = slotId;
            track.Muted = args["muted"] ? args["muted"].as<bool>() : false;
            tl.Tracks.push_back(track);
            std::string encoded;
            Require(tl.Validate(error) && tl.Encode(encoded, error), "INVALID_ASSET", error);
            Require(FileSystem::WriteFileAtomically(path, encoded, error), "WRITE_FAILED", error);
            (void)AssetManager::Get().ImportAsset(path);
            return Object({
                {"track_id", Quote(std::to_string(track.Id))},
                {"slot_id", Quote(std::to_string(slotId))},
                {"camera_slot_id", Quote(std::to_string(cameraSlotId))},
                {"track_count", Number(tl.Tracks.size())}
            });
        } else {
            const uint64_t trackId = Id(args, "track_id");
            auto it = std::find_if(tl.Tracks.begin(), tl.Tracks.end(), [&](const auto& t) { return t.Id == trackId; });
            Require(it != tl.Tracks.end(), "TARGET_NOT_FOUND", "Timeline track not found.");
            uint64_t nextClip = 1;
            for (const auto& t : tl.Tracks) for (const auto& c : t.Clips) nextClip = std::max(nextClip, c.Id + 1);
            TimelineAsset::Clip clip;
            clip.Id = nextClip;
            clip.Start = static_cast<int64_t>(std::llround(args["start_seconds"].as<double>() * double(TimelineAsset::Ticks)));
            clip.Duration = static_cast<int64_t>(std::llround(args["duration_seconds"].as<double>() * double(TimelineAsset::Ticks)));
            if (args["source_handle"]) clip.Source = AssetHandle(Id(args, "source_handle"));
            if (args["rate"]) clip.Rate = args["rate"].as<float>();
            if (args["loop"]) clip.Loop = args["loop"].as<bool>();
            if (args["volume"]) clip.Volume = args["volume"].as<float>();
            if (it->Type == TimelineAsset::Kind::Transform && clip.Poses.empty()) {
                clip.Poses.push_back({0, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1.0f)});
            } else if (it->Type == TimelineAsset::Kind::Brain && clip.CameraSlot == 0) {
                for (const auto& s : tl.Slots) {
                    if (s.Type == TimelineAsset::Kind::Camera) { clip.CameraSlot = s.Id; break; }
                }
            }
            it->Clips.push_back(clip);
            std::string encoded;
            Require(tl.Validate(error) && tl.Encode(encoded, error), "INVALID_ASSET", error);
            Require(FileSystem::WriteFileAtomically(path, encoded, error), "WRITE_FAILED", error);
            (void)AssetManager::Get().ImportAsset(path);
            return Object({
                {"clip_id", Quote(std::to_string(clip.Id))},
                {"track_id", Quote(std::to_string(trackId))},
                {"clip_count", Number(it->Clips.size())}
            });
        }
    }

    if (tool == "timeline_control") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        auto entity = Find(editor.m_ActiveScene, args);
        Require(entity.HasComponent<TimelineDirector>(), "MISSING_COMPONENT", "Expected TomCat.TimelineDirector.");
        auto& dir = entity.GetComponent<TimelineDirector>();
        const std::string action = Text(args, "action");
        if (action == "play") dir.Runtime.Play();
        else if (action == "stop") dir.Runtime.Stop();
        else if (action == "skip") dir.Runtime.Skip();
        else if (action == "seek") dir.Runtime.Seek(args["time_seconds"].as<double>());
        else if (action != "status") throw Failure("INVALID_ARGUMENT", "Unknown timeline action: " + action);
        return Object({
            {"playing", dir.Runtime.Playing ? "true" : "false"},
            {"paused", dir.Runtime.Paused ? "true" : "false"},
            {"tick", Quote(std::to_string(dir.Runtime.Tick))},
            {"fraction", Number(dir.Runtime.Fraction)},
            {"diagnostic", Quote(dir.Runtime.Diagnostic)}
        });
    }

    // ==================== NAVIGATION ====================
    if (tool == "navigation_bake") {
        Require(bool(editor.m_ActiveScene), "NO_SCENE", "Open a scene first.");
        AgentProfile profile;
        if (args["radius"]) profile.Radius = args["radius"].as<float>();
        if (args["height"]) profile.Height = args["height"].as<float>();
        if (args["climb"]) profile.Climb = args["climb"].as<float>();
        if (args["slope"]) profile.Slope = args["slope"].as<float>();
        if (args["cell"]) profile.Cell = args["cell"].as<float>();
        if (args["cell_height"]) profile.CellHeight = args["cell_height"].as<float>();
        std::optional<glm::vec4> window;
        if (args["window"]) window = Vector4Argument(args["window"]);
        const auto geo = NavigationGeometry::FromScene(*editor.m_ActiveScene);

        if (args["async"] && args["async"].as<bool>()) {
            const std::string jobId = editor.m_AutomationJobs.SubmitAsync("navigation_bake", "Bake NavigationMesh",
                [geo, profile, window](AutomationJobContext& ctx) -> std::string {
                    ctx.SetProgress(0.25f, "rasterizing");
                    NavigationMesh mesh;
                    if (!mesh.Bake(geo, profile, window))
                        throw std::runtime_error("NavigationMesh::Bake failed for active scene geometry.");
                    ctx.SetProgress(1.0f, "completed");
                    return Object({
                        {"baked", "true"},
                        {"revision", Quote(std::to_string(mesh.Revision()))},
                        {"vertices", Number(geo.Vertices.size() / 3)},
                        {"triangles", Number(geo.Indices.size() / 3)}
                    });
                });
            return Object({{"job_id", Quote(jobId)}, {"async", "true"}});
        }

        Require(editor.m_AutomationNavMesh.Bake(geo, profile, window), "NAVIGATION_BAKE_FAILED",
            "Expected walkable static box colliders within navigation grid limits.");
        editor.m_AutomationNavProfile = profile;
        editor.m_HasAutomationNavMesh = true;
        return Object({
            {"baked", "true"},
            {"revision", Quote(std::to_string(editor.m_AutomationNavMesh.Revision()))},
            {"vertices", Number(geo.Vertices.size() / 3)},
            {"triangles", Number(geo.Indices.size() / 3)}
        });
    }

    if (tool == "navigation_get_info") {
        return Object({
            {"has_baked_mesh", editor.m_HasAutomationNavMesh ? "true" : "false"},
            {"revision", Quote(std::to_string(editor.m_AutomationNavMesh.Revision()))},
            {"agent_profile", Object({
                {"radius", Number(editor.m_AutomationNavProfile.Radius)},
                {"height", Number(editor.m_AutomationNavProfile.Height)},
                {"climb", Number(editor.m_AutomationNavProfile.Climb)},
                {"slope", Number(editor.m_AutomationNavProfile.Slope)},
                {"cell", Number(editor.m_AutomationNavProfile.Cell)},
                {"cell_height", Number(editor.m_AutomationNavProfile.CellHeight)}
            })}
        });
    }

    handled = false;
    return "{}";
}

} // namespace TomCat
