#pragma once
#include "TomCat/Scene/TerrainLayerBake.h"
#include "TomCat/Scene/CharacterAnimationAdvanced.h"

// Included by the Physics3DRegression fixture writer. Use the production codecs
// so the sample exercises the same terrain and scene formats as the editor.
static void WriteBeaconValley(const std::filesystem::path& assets, bool world)
{
    constexpr uint64_t base = 840000000000000000ULL;
    if (!std::filesystem::create_directories(assets))
        throw std::runtime_error("Beacon Valley requires a new Assets directory");
    const auto terrainDir = assets / "Terrain";
    TerrainSurfaceV2 surface;
    surface.EightLayerMode = world;
    surface.Layers[4].DefaultAlbedo = {.58f,.62f,.26f};
    surface.Layers[5].DefaultAlbedo = {.18f,.33f,.31f};
    surface.Layers[6].DefaultAlbedo = {.45f,.32f,.27f};
    surface.Layers[7].DefaultAlbedo = {.25f,.29f,.36f};
    surface.Layers[0].DefaultAlbedo = {.32f, .51f, .37f};
    for (int z = 0; z <= 128; ++z)
    for (int x = 0; x <= 128; ++x)
    {
        const float dx = x * 4.f - 256, dz = z * 4.f - 256;
        const float ridge = std::max(0.f, std::hypot(dx, dz) - 60.f)
            * (world ? std::min(1.f,(256-std::max(std::abs(dx),std::abs(dz)))/108.f) : 1.f)
            * (.28f + .12f * std::cos(dx * .048f) + .1f * std::sin(dz * .082f));
        const float pit = std::max(0.f, 1 - std::hypot(dx, dz) / 8.f);
        surface.SetHeightCm(x, z, uint16_t(2000 + ridge * 100 - pit * 120));
        surface.PaintLayerWeight(x, z, 0, 1);
        const float trail = std::clamp(1.f - std::abs(dx - std::clamp(dz, -8.f, 8.f)) / 6.f, 0.f, 1.f);
        surface.PaintLayerWeight(x, z, 1, std::max(pit, trail));
        surface.PaintLayerWeight(x, z, 2, ridge / 26.f);
        surface.PaintLayerWeight(x, z, 3, (ridge - 39.f) / 13.f);
        if (world)
        {
            surface.PaintLayerWeight(x,z,4,.36f+.32f*std::sin(.13f*dx+.08f*dz));
            surface.PaintLayerWeight(x,z,5,.45f*std::max(0.f,std::cos(.22f*dz)));
            surface.PaintLayerWeight(x,z,6,pit);
            surface.PaintLayerWeight(x,z,7,ridge/65.f);
        }
    }
    // A real aperture over the ramp. The last 16 m of floor have a terrain roof.
    for (int x = 65; x < 67; ++x)
    for (int z = 67; z < 71; ++z) surface.SetHoleCell(x, z, true);
    std::string error;
    const auto source = terrainDir / "Pass.tcterrain2";
    Check(surface.SaveToDirectory(source, &error), "Cannot write terrain: " + error);
    TerrainSurfaceV2 verified;
    Check(verified.LoadFromDirectory(source, &error) && verified.CountHoleCells() == 8, "Terrain reload failed");
    const auto png = verified.BuildCompositeAlbedoPng();
    Check(bool(std::ofstream(terrainDir / "Pass.obj", std::ios::binary) << verified.ExportObj()), "OBJ write failed");
    Check(bool(std::ofstream(terrainDir / "Pass.png", std::ios::binary).write(
        reinterpret_cast<const char*>(png.data()), png.size())), "PNG write failed");

    TerrainLayerMaps maps;
    Check(maps.Bake(verified,[](const auto&,int,int,auto&,auto&){ return true; }),"Terrain bake failed");
    for (int i=0; i<(world?4:3); ++i)
    {
        auto file=terrainDir/(std::string(TerrainLayerMaps::Names[i])+".png");
        const auto& bytes=maps.Png[i];
        Check(bool(std::ofstream(file,std::ios::binary).write(
            reinterpret_cast<const char*>(bytes.data()),bytes.size())), "Cannot write terrain texture");
    }

    auto scene = CreateRef<Scene>();
    uint64_t id = 11000;
    auto entity = [&](const std::string& name, glm::vec3 p, glm::vec3 scale = glm::vec3(1), glm::vec3 rot = glm::vec3(0)) {
        auto e = scene->CreateEntityWithUUID(UUID(++id), name);
        SetPose(e, p, rot, scale);
        return e;
    };
    auto shape = [&](const char* name, glm::vec3 p, glm::vec3 size, glm::vec3 rgb,
                     int primitive = 1, int layer = 0, float pitch = 0.f) {
        auto e = entity(name, p, size, {pitch,0,0});
        auto& mesh = e.AddComponent<MeshComponent>();
        mesh.PrimitiveType = primitive;
        mesh.Color = {rgb, 1.f};
        if (layer)
        {
            auto& box = e.AddComponent<BoxCollider3D>();
            box.Size = glm::vec3(.5f);
            box.CollisionLayer = uint16_t(layer);
        }
        return e;
    };
    auto writeScene = [&](const std::string& name) {
        scene->SetSceneName(name);
        Check(scene->SyncTransformHierarchy(), "Hierarchy failure");
        Check(SceneSerializer(scene).Serialize(assets / (name + ".tomcat")), "Scene write failed: " + name);
        scene = CreateRef<Scene>();
    };
    const glm::vec3 stone(.22f,.32f,.39f), gold(1,.55f,.1f), cyan(.12f,.87f,.88f), wood(.34f,.18f,.1f);
    auto cam = entity("Main Camera", {248,23,234}, {1,1,1}, {.235f,0,0});
    cam.AddComponent<C_Camera>()._Camera.SetPerspective(glm::radians(60.f), .05f, 700.f);
    auto& script = cam.AddComponent<CSharpScripts>().Scripts.emplace_back();
    script.AttachmentID = UUID(120000);
    script.ScriptAsset = AssetHandle(base + 2);
    script.LastKnownClassName = "BeaconValley";
    auto& env = entity("Sky", {}).AddComponent<Environment3D>();
    env.FogEnabled = true;
    env.FogStart = 70;
    env.FogEnd = 340;
    env.AmbientIntensity = .68f;
    auto& sun = entity("Sun", {250,50,260}, {1,1,1}, {.85f,-.58f,0}).AddComponent<Light3D>();
    sun.Intensity = 3.2f;
    sun.ShadowBias = .008f;
    auto land = entity("Pass", {});
    auto& terrain = land.AddComponent<Terrain>();
    terrain.Data = AssetHandle(base + 10);
    terrain.Albedo = AssetHandle(base + 11);
    terrain.CastShadows = false;
    terrain.DynamicLOD = true;
    terrain.LayerColors = AssetHandle(base+12);
    terrain.LayerNormalsRoughness = AssetHandle(base+13);
    terrain.Weights0 = AssetHandle(base+14);
    if (world) terrain.Weights1 = AssetHandle(base+15);
    land.AddComponent<TerrainCollider>();
    if (world)
    {
        auto ranger=entity("Ranger",{248,20,240});
        auto& skin=ranger.AddComponent<SkinnedMeshComponent>();
        skin.MeshHandle=AssetHandle(base+20);
        skin.Skeleton=AssetHandle(base+21);
        skin.SetMorphWeight(0,0);
        auto& anim=ranger.AddComponent<Animator3DComponent>();
        anim.ClipName="Idle";
        anim.EnableAnimationLOD=true;
        std::vector<std::string> names;
        for (int i=0;i<=int(HumanoidBone::RightFoot);++i)
            names.emplace_back(HumanoidAvatarAsset::BoneToString(HumanoidBone(i)));
        auto avatar=HumanoidAvatarAsset::AutoGuessFromSkeleton("Ranger",names);
        avatar.Expressions.push_back({"Blink",{{0,0},{.74f,0},{.80f,1},{.88f,0},{1,0}}});
        avatar.Goals[0]={.28f,{-.49f,.94f,.18f},{0,0,-1}};
        anim.AvatarMapping=avatar.SerializeToYaml();
    }
    else
    {
        shape("Ranger", {248,21,240}, {.7f,.51f,.52f}, gold, 4);
        shape("Helmet", {248,21.65f,240}, {.74f,.73f,.74f}, stone, 3);
        shape("Brim", {248,21.7f,240}, {.86f,.09f,.86f}, gold, 5);
        shape("Pack", {248,21,239.65f}, {.52f,.61f,.28f}, stone);
        shape("Pack stripe", {248,21,239.5f}, {.42f,.08f,.04f}, cyan);
        for (int i : {-1,1})
        {
            shape(i < 0 ? "Left boot" : "Right boot", {248+i*.19f,20.35f,240}, {.29f,.35f,.32f}, stone, 4);
            shape(i < 0 ? "Left sleeve" : "Right sleeve", {248+i*.4f,21,240}, {.23f,.31f,.26f}, gold, 4);
        }
    }
    shape("Gate", {264,21.55f,268}, {8,3.1f,.4f}, wood);
    shape("Battery", {264,15,294}, {.7f,1.3f,.7f}, cyan, 5);
    shape("Signal", {244,29,264}, {2,2,2}, cyan, 3);
    shape("Guide", {248,23,240}, {.56f,.56f,.56f}, gold, 3);
    auto canvas = entity("HUD", {});
    canvas.AddComponent<Canvas>().ScaleWithDPI = false;
    auto label = entity("Objective", {});
    auto& rect = label.AddComponent<RectTransform>();
    rect.AnchorMin = rect.AnchorMax = {.5f,1};
    rect.AnchoredPosition = {0,-78};
    rect.SizeDelta = {1060,72};
    label.AddComponent<UIImage>().Color = {.025f,.07f,.11f,.84f};
    auto& text = label.AddComponent<UIText>();
    text.Alignment = TextAlignment::Center;
    text.VerticalAlignment = TextVerticalAlignment::Middle;
    text.Text = "BEACON VALLEY   /   Loading pass";
    text.FontSize = 34;
    text.OutlineWidth = 2;
    text.OutlineColor = {.02f,.06f,.1f,1};
    scene->SetParent(label, canvas);
    auto root=scene;
    scene=CreateRef<Scene>();
    std::vector<HlodSourceMeshEntry> entries;
    std::vector<std::pair<int,int>> cells;
    auto saveCell=[&](int x,int z) {
        Check(scene->SyncTransformHierarchy(), "Cell hierarchy failure");
        if (world) Check(BatchHlodBuilder::CollectEntriesFromScene(*scene,entries)>0,"Empty HLOD cell");
        writeScene("Cell"+std::to_string(cells.size()));
        cells.emplace_back(x,z);
    };

    for (int cell = 0; cell < 4; ++cell)
    {
        const int sx = cell % 2 ? 1 : -1, sz = cell / 2 ? 1 : -1;
        for (int n = 0; n < 12; ++n)
        {
            const float x = 256.f + sx * (20 + n * 7 % 24), z = 256.f + sz * (4 + n * 13 % 31);
            const float h = 4.f + n % 4;
            shape("Pine", {x,21.5f,z}, {.66f,3,.66f}, wood, 5, 2);
            shape("Crown", {x,22+h*.38f,z}, {3,h,3}, {.06f,.23f+.03f*(n%3),.16f}, 3);
        }
        if (cell == 0)
        {
            shape("Camp", {244,20.7f,238}, {3,1.4f,3}, gold, 1, 2);
            shape("Tent roof", {244,21.75f,238}, {3.5f,1,3.5f}, wood);
        }
        if (cell == 1)
            shape("Waystone", {269,21,251}, {1,2,1}, stone, 1, 2);
        if (cell == 2)
        {
            shape("Beacon", {244,24,264}, {1.8f,8,1.8f}, stone, 5, 2);
            for (int i = 0; i < 3; ++i)
                shape("Brass", {244,22.f+2*i,264}, {2.25f,.3f,2.25f}, gold, 5);
        }
        if (cell == 3)
        {
            const float pitch = std::atan(6.f / 16.f);
            shape("Ramp", {264,17-.25f*std::cos(pitch),276-.25f*std::sin(pitch)},
                {8,.5f,std::hypot(6.f,16.f)}, stone, 1, 1, pitch);
            shape("Vault", {264,13.75f,292}, {8,.5f,16}, stone, 1, 1);
            for (float x : {259.75f,268.25f})
            {
                shape("Wall", {x,17,284}, {.5f,6,32}, stone, 1, 2);
                shape("Post", {x,22,268}, {.8f,4,.8f}, gold, 1, 2);
            }
            shape("Lintel", {264,24,268}, {9,.5f,.7f}, stone);
            shape("End wall", {264,17,300}, {8,6,.5f}, stone, 1, 2);
            auto& lamp = entity("Vault lamp", {264,18,292}).AddComponent<Light3D>();
            lamp.Type = 1;
            lamp.Intensity = 22;
            lamp.Color = {.3f,.75f,1,1};
            lamp.Range = 15;
            lamp.CastShadows = false;
        }
        saveCell(cell%2,cell/2);
    }
    if (world)
    {
        for (int z=-3; z<=3; ++z)
        for (int x=-3; x<=3; ++x)
        {
            if (x>=0 && x<=1 && z>=0 && z<=1) continue;
            const float cx=x*256.f+128, cz=z*256.f+128;
            const int seed=(z+3)*7+x+3;
            shape("Meadow",{cx,19.5f,cz},{256,1,256},{.23f,.36f+.025f*(seed%4),.24f},1,1);
            shape("Shelter",{cx-18,22,cz+18},{8,4,6},wood,1,2);
            shape("Roof",{cx-18,24,cz+18},{9,.7f,7},stone);
            shape("Marker",{cx+5,23,cz+12},{1,6,1},gold,1,2);
            for (int n=0; n<20; ++n)
            {
                const float px=cx-116+(seed*41+n*67)%232, pz=cz-116+(seed*31+n*n*19)%232;
                if (std::abs(px-cx)<8 || std::abs(pz-cz)<8) continue;
                const float h=4.f+(seed+n)%6;
                shape("Fir",{px,22,pz},{1,4,1},wood,1,2);
                shape("Needles",{px,23+h*.35f,pz},{4,h,4},{.04f,.23f,.14f},1);
                shape("Tip",{px,23+h*.85f,pz},{2,h*.43f,2},{.09f,.32f,.2f},1);
            }
            saveCell(x,z);
        }
        const auto report=BatchHlodBuilder::BuildAndExportProxies(entries,{},assets/"HLOD");
        Check(report.Succeeded && report.Clusters.size()==49,"HLOD export failed: "+report.Error);
        scene=root;
        for (const auto& c:report.Clusters)
        {
            const auto it=std::find(cells.begin(),cells.end(),std::pair<int,int>{c.CellX,c.CellZ});
            Check(it!=cells.end() && c.ProxyTriangleCount>0,"Invalid HLOD cluster");
            const auto index=it-cells.begin();
            auto& proxy=entity("HLOD "+std::to_string(index),c.ClusterOrigin).AddComponent<DistantProxy>();
            proxy.SourceScene=AssetHandle(base+100+index);
            proxy.ProxyMeshHandle=AssetHandle(base+300+index);
            proxy.ProxyColor={.23f,.36f,.24f,1};
            proxy.ProxyStartDistance=260;
            proxy.FadeRange=12;
        }
    }
    scene=root;
    writeScene("Root");
}

static void ExportBeaconTerrainArtifacts(TerrainSurfaceV2& surface, const std::filesystem::path& terrainDir, bool eightLayer)
{
    std::string error;
    const auto source = terrainDir / "Pass.tcterrain2";
    Check(surface.SaveToDirectory(source, &error), "Cannot write terrain: " + error);
    TerrainSurfaceV2 verified;
    Check(verified.LoadFromDirectory(source, &error) && verified.CountHoleCells() == surface.CountHoleCells(), "Terrain reload failed");
    const auto png = verified.BuildCompositeAlbedoPng();
    Check(bool(std::ofstream(terrainDir / "Pass.obj", std::ios::binary) << verified.ExportObj()), "OBJ write failed");
    Check(bool(std::ofstream(terrainDir / "Pass.png", std::ios::binary).write(
        reinterpret_cast<const char*>(png.data()), png.size())), "PNG write failed");
    TerrainLayerMaps maps;
    Check(maps.Bake(verified, [](const auto&, int, int, auto&, auto&) { return true; }), "Terrain bake failed");
    for (int i = 0; i < (eightLayer ? 4 : 3); ++i)
    {
        auto file = terrainDir / (std::string(TerrainLayerMaps::Names[i]) + ".png");
        const auto& bytes = maps.Png[i];
        Check(bool(std::ofstream(file, std::ios::binary).write(
            reinterpret_cast<const char*>(bytes.data()), bytes.size())), "Cannot write terrain texture");
    }
}

static void MigrateBeaconValleyTerrain(const std::filesystem::path& legacyAssets, const std::filesystem::path& outAssets)
{
    const auto legacySource = legacyAssets / "Terrain" / "Pass.tcterrain2";
    TerrainSurfaceV2 surface;
    std::string error;
    Check(surface.LoadFromDirectory(legacySource, &error), "Cannot load legacy terrain: " + error);
    surface.EightLayerMode = true;
    surface.ActiveLayerCount = 8;
    // Preserve exact center 4-tile valley (0..1, 0..1) and expand outer 45 tiles at 20.0 m matching Meadow top height.
    const auto expanded = surface.BatchExpand(-3, -3, 3, 3, TerrainTileInitMode::Flat, 20.0f, false);
    Check(surface.GetChunkCount() == 49, "Migrated terrain must contain 49 tiles");
    const auto outTerrainDir = outAssets / "Terrain";
    std::filesystem::create_directories(outTerrainDir);
    ExportBeaconTerrainArtifacts(surface, outTerrainDir, true);
    std::cout << "Migrated BeaconValley terrain: kept=" << expanded.Kept << " added=" << expanded.Added << " total=49 tiles\n";
}

static void WriteBeaconValleySingleTerrain(const std::filesystem::path& assets)
{
    constexpr uint64_t base = 840000000000000000ULL;
    if (!std::filesystem::create_directories(assets))
        throw std::runtime_error("Beacon Valley single-terrain requires a new Assets directory");
    const auto terrainDir = assets / "Terrain";
    TerrainSurfaceV2 surface;
    surface.EightLayerMode = true;
    surface.ActiveLayerCount = 8;
    surface.Layers[4].DefaultAlbedo = { .58f, .62f, .26f };
    surface.Layers[5].DefaultAlbedo = { .18f, .33f, .31f };
    surface.Layers[6].DefaultAlbedo = { .45f, .32f, .27f };
    surface.Layers[7].DefaultAlbedo = { .25f, .29f, .36f };
    surface.Layers[0].DefaultAlbedo = { .32f, .51f, .37f };
    for (int z = 0; z <= 128; ++z)
    for (int x = 0; x <= 128; ++x)
    {
        const float dx = x * 4.f - 256, dz = z * 4.f - 256;
        const float ridge = std::max(0.f, std::hypot(dx, dz) - 60.f)
            * std::min(1.f, (256 - std::max(std::abs(dx), std::abs(dz))) / 108.f)
            * (.28f + .12f * std::cos(dx * .048f) + .1f * std::sin(dz * .082f));
        const float pit = std::max(0.f, 1 - std::hypot(dx, dz) / 8.f);
        surface.SetHeightCm(x, z, uint16_t(2000 + ridge * 100 - pit * 120));
        surface.PaintLayerWeight(x, z, 0, 1);
        const float trail = std::clamp(1.f - std::abs(dx - std::clamp(dz, -8.f, 8.f)) / 6.f, 0.f, 1.f);
        surface.PaintLayerWeight(x, z, 1, std::max(pit, trail));
        surface.PaintLayerWeight(x, z, 2, ridge / 26.f);
        surface.PaintLayerWeight(x, z, 3, (ridge - 39.f) / 13.f);
        surface.PaintLayerWeight(x, z, 4, .36f + .32f * std::sin(.13f * dx + .08f * dz));
        surface.PaintLayerWeight(x, z, 5, .45f * std::max(0.f, std::cos(.22f * dz)));
        surface.PaintLayerWeight(x, z, 6, pit);
        surface.PaintLayerWeight(x, z, 7, ridge / 65.f);
    }
    for (int x = 65; x < 67; ++x)
    for (int z = 67; z < 71; ++z) surface.SetHoleCell(x, z, true);

    // Expand to full 7x7 (-3..3 x -3..3 = 49 tiles, 1,792 x 1,792 m) inside one TerrainSurfaceV2.
    surface.BatchExpand(-3, -3, 3, 3, TerrainTileInitMode::Flat, 20.0f, false);
    Check(surface.GetChunkCount() == 49, "Expected 49 tiles in single-terrain Beacon Valley");
    ExportBeaconTerrainArtifacts(surface, terrainDir, true);

    auto scene = CreateRef<Scene>();
    uint64_t id = 11000;
    auto entity = [&](const std::string& name, glm::vec3 p, glm::vec3 scale = glm::vec3(1), glm::vec3 rot = glm::vec3(0)) {
        auto e = scene->CreateEntityWithUUID(UUID(++id), name);
        SetPose(e, p, rot, scale);
        return e;
    };
    auto shape = [&](const char* name, glm::vec3 p, glm::vec3 size, glm::vec3 rgb,
                     int primitive = 1, int layer = 0, float pitch = 0.f) {
        auto e = entity(name, p, size, { pitch, 0, 0 });
        auto& mesh = e.AddComponent<MeshComponent>();
        mesh.PrimitiveType = primitive;
        mesh.Color = { rgb, 1.f };
        if (layer)
        {
            auto& box = e.AddComponent<BoxCollider3D>();
            box.Size = glm::vec3(.5f);
            box.CollisionLayer = uint16_t(layer);
        }
        return e;
    };

    const glm::vec3 stone(.22f, .32f, .39f), gold(1, .55f, .1f), cyan(.12f, .87f, .88f), wood(.34f, .18f, .1f);
    auto cam = entity("Main Camera", { 248, 23, 234 }, { 1, 1, 1 }, { .235f, 0, 0 });
    cam.AddComponent<C_Camera>()._Camera.SetPerspective(glm::radians(60.f), .05f, 700.f);
    auto& script = cam.AddComponent<CSharpScripts>().Scripts.emplace_back();
    script.AttachmentID = UUID(120000);
    script.ScriptAsset = AssetHandle(base + 2);
    script.LastKnownClassName = "BeaconValley";
    auto& env = entity("Sky", {}).AddComponent<Environment3D>();
    env.FogEnabled = true;
    env.FogStart = 70;
    env.FogEnd = 340;
    env.AmbientIntensity = .68f;
    auto& sun = entity("Sun", { 250, 50, 260 }, { 1, 1, 1 }, { .85f, -.58f, 0 }).AddComponent<Light3D>();
    sun.Intensity = 3.2f;
    sun.ShadowBias = .008f;

    // Single Terrain entity covering the entire 7x7 world (no Cell scenes, no Meadow boxes, no DistantProxy stubs).
    auto land = entity("Pass", {});
    auto& terrain = land.AddComponent<Terrain>();
    terrain.Data = AssetHandle(base + 10);
    terrain.Albedo = AssetHandle(base + 11);
    terrain.CastShadows = false;
    terrain.DynamicLOD = true;
    terrain.PixelError = 2.0f;
    terrain.LayerColors = AssetHandle(base + 12);
    terrain.LayerNormalsRoughness = AssetHandle(base + 13);
    terrain.Weights0 = AssetHandle(base + 14);
    terrain.Weights1 = AssetHandle(base + 15);
    land.AddComponent<TerrainCollider>();

    auto ranger = entity("Ranger", { 248, 20, 240 });
    auto& skin = ranger.AddComponent<SkinnedMeshComponent>();
    skin.MeshHandle = AssetHandle(base + 20);
    skin.Skeleton = AssetHandle(base + 21);
    skin.SetMorphWeight(0, 0);
    auto& anim = ranger.AddComponent<Animator3DComponent>();
    anim.ClipName = "Idle";
    anim.EnableAnimationLOD = true;
    std::vector<std::string> names;
    for (int i = 0; i <= int(HumanoidBone::RightFoot); ++i)
        names.emplace_back(HumanoidAvatarAsset::BoneToString(HumanoidBone(i)));
    auto avatar = HumanoidAvatarAsset::AutoGuessFromSkeleton("Ranger", names);
    avatar.Expressions.push_back({ "Blink", { { 0, 0 }, { .74f, 0 }, { .80f, 1 }, { .88f, 0 }, { 1, 0 } } });
    avatar.Goals[0] = { .28f, { -.49f, .94f, .18f }, { 0, 0, -1 } };
    anim.AvatarMapping = avatar.SerializeToYaml();

    shape("Gate", { 264, 21.55f, 268 }, { 8, 3.1f, .4f }, wood);
    shape("Battery", { 264, 15, 294 }, { .7f, 1.3f, .7f }, cyan, 5);
    shape("Signal", { 244, 29, 264 }, { 2, 2, 2 }, cyan, 3);
    shape("Guide", { 248, 23, 240 }, { .56f, .56f, .56f }, gold, 3);
    auto canvas = entity("HUD", {});
    canvas.AddComponent<Canvas>().ScaleWithDPI = false;
    auto label = entity("Objective", {});
    auto& rect = label.AddComponent<RectTransform>();
    rect.AnchorMin = rect.AnchorMax = { .5f, 1 };
    rect.AnchoredPosition = { 0, -78 };
    rect.SizeDelta = { 1060, 72 };
    label.AddComponent<UIImage>().Color = { .025f, .07f, .11f, .84f };
    auto& text = label.AddComponent<UIText>();
    text.Alignment = TextAlignment::Center;
    text.VerticalAlignment = TextVerticalAlignment::Middle;
    text.Text = "BEACON VALLEY   /   Single Terrain 7x7";
    text.FontSize = 34;
    text.OutlineWidth = 2;
    text.OutlineColor = { .02f, .06f, .1f, 1 };
    scene->SetParent(label, canvas);

    // Center 4-tile valley props & vault (preserved directly in Root.tomcat).
    for (int cell = 0; cell < 4; ++cell)
    {
        const int sx = cell % 2 ? 1 : -1, sz = cell / 2 ? 1 : -1;
        for (int n = 0; n < 12; ++n)
        {
            const float x = 256.f + sx * (20 + n * 7 % 24), z = 256.f + sz * (4 + n * 13 % 31);
            const float h = 4.f + n % 4;
            shape("Pine", { x, 21.5f, z }, { .66f, 3, .66f }, wood, 5, 2);
            shape("Crown", { x, 22 + h * .38f, z }, { 3, h, 3 }, { .06f, .23f + .03f * (n % 3), .16f }, 3);
        }
    }
    shape("Camp", { 244, 20.7f, 238 }, { 3, 1.4f, 3 }, gold, 1, 2);
    shape("Tent roof", { 244, 21.75f, 238 }, { 3.5f, 1, 3.5f }, wood);
    shape("Waystone", { 269, 21, 251 }, { 1, 2, 1 }, stone, 1, 2);
    shape("Beacon", { 244, 24, 264 }, { 1.8f, 8, 1.8f }, stone, 5, 2);
    for (int i = 0; i < 3; ++i)
        shape("Brass", { 244, 22.f + 2 * i, 264 }, { 2.25f, .3f, 2.25f }, gold, 5);
    const float pitch = std::atan(6.f / 16.f);
    shape("Ramp", { 264, 17 - .25f * std::cos(pitch), 276 - .25f * std::sin(pitch) },
        { 8, .5f, std::hypot(6.f, 16.f) }, stone, 1, 1, pitch);
    shape("Vault", { 264, 13.75f, 292 }, { 8, .5f, 16 }, stone, 1, 1);
    for (float x : { 259.75f, 268.25f })
    {
        shape("Wall", { x, 17, 284 }, { .5f, 6, 32 }, stone, 1, 2);
        shape("Post", { x, 22, 268 }, { .8f, 4, .8f }, gold, 1, 2);
    }
    shape("Lintel", { 264, 24, 268 }, { 9, .5f, .7f }, stone);
    shape("End wall", { 264, 17, 300 }, { 8, 6, .5f }, stone, 1, 2);
    auto& lamp = entity("Vault lamp", { 264, 18, 292 }).AddComponent<Light3D>();
    lamp.Type = 1;
    lamp.Intensity = 22;
    lamp.Color = { .3f, .75f, 1, 1 };
    lamp.Range = 15;
    lamp.CastShadows = false;

    // Outer 45-tile landmarks (no Meadow boxes — ground is the single 49-tile Terrain!).
    for (int z = -3; z <= 3; ++z)
    for (int x = -3; x <= 3; ++x)
    {
        if (x >= 0 && x <= 1 && z >= 0 && z <= 1) continue;
        const float cx = x * 256.f + 128, cz = z * 256.f + 128;
        const int seed = (z + 3) * 7 + x + 3;
        shape("Shelter", { cx - 18, 22, cz + 18 }, { 8, 4, 6 }, wood, 1, 2);
        shape("Roof", { cx - 18, 24, cz + 18 }, { 9, .7f, 7 }, stone);
        shape("Marker", { cx + 5, 23, cz + 12 }, { 1, 6, 1 }, gold, 1, 2);
        for (int n = 0; n < 6; ++n)
        {
            const float px = cx - 116 + (seed * 41 + n * 67) % 232, pz = cz - 116 + (seed * 31 + n * n * 19) % 232;
            if (std::abs(px - cx) < 8 || std::abs(pz - cz) < 8) continue;
            const float h = 4.f + (seed + n) % 6;
            shape("Fir", { px, 22, pz }, { 1, 4, 1 }, wood, 1, 2);
            shape("Needles", { px, 23 + h * .35f, pz }, { 4, h, 4 }, { .04f, .23f, .14f }, 1);
        }
    }

    scene->SetSceneName("Root");
    Check(scene->SyncTransformHierarchy(), "Hierarchy failure");
    Check(SceneSerializer(scene).Serialize(assets / "Root.tomcat"), "Scene write failed: Root");
}
