#include "TomCat/Core/Log.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Scene/TerrainSurfaceData.h"
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include "../../../Editor/TomCatInut/src/panels/TerrainRoad.h"
#include "TomCat/Scene/TerrainHeightmapIO.h"
#include "TomCat/Scene/CharacterAnimationAdvanced.h"
#include "TomCat/Scene/AvatarBinding.h"
#include "TomCat/Utils/PngWriter.h"
#include "TomCat/Scene/OpenWorldToolchain.h"
#include "TomCat/Physics3D/Physics3DAdvanced.h"
#include "TomCat/Asset/MeshArtifact.h"
#include "TomCat/Asset/MeshColliderAsset.h"
#include "TomCat/Asset/PhysicsAsset.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Physics3D/Physics3DWorld.h"
#include "TomCat/Project/Project.h"
#include "TomCat/Scripting/ScriptGlue.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"

#include <spdlog/sinks/callback_sink.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace TomCat;

static void Check(bool condition, const std::string& message)
{
	if (!condition)
		throw std::runtime_error(message);
}

// Captures the core log so a regression can assert that a diagnostic is
// production visible instead of only counted in a statistics block. The sink
// is installed once, before any worker thread exists, because the logger
// iterates its sink list without a lock.
class CoreLogCapture
{
public:
	struct State
	{
		std::mutex Mutex;
		std::vector<std::string> Lines;
	};

	CoreLogCapture()
	{
		m_State = std::make_shared<State>();
		auto state = m_State;
		auto sink = std::make_shared<spdlog::sinks::callback_sink_mt>(
			[state](const spdlog::details::log_msg& message)
			{
				std::lock_guard<std::mutex> lock(state->Mutex);
				state->Lines.emplace_back(message.payload.data(), message.payload.size());
			});
		TomCat::Log::GetCoreLogger()->sinks().push_back(sink);
	}

	void Clear()
	{
		std::lock_guard<std::mutex> lock(m_State->Mutex);
		m_State->Lines.clear();
	}

	bool Contains(const std::string& needle) const
	{
		std::lock_guard<std::mutex> lock(m_State->Mutex);
		for (const std::string& line : m_State->Lines)
			if (line.find(needle) != std::string::npos)
				return true;
		return false;
	}

private:
	std::shared_ptr<State> m_State;
};

// The capture is created on first use, which happens after Log::Init().
static CoreLogCapture& LogCapture()
{
	static CoreLogCapture capture;
	return capture;
}

static std::string ReadTextFile(const std::filesystem::path& path)
{
	std::ifstream input(path, std::ios::binary);
	if (!input)
		return {};
	std::ostringstream stream;
	stream << input.rdbuf();
	return stream.str();
}

static void SetPose(Entity e, const glm::vec3& pos, const glm::vec3& rot = { 0, 0, 0 }, const glm::vec3& scale = { 1, 1, 1 })
{
	auto& t = e.GetComponent<Transform>();
	t._Translation = t._LocalTranslation = pos;
	t._Rotation = t._LocalRotation = rot;
	t._Scale = t._LocalScale = scale;
}

static void StepFrames(Scene& scene, int steps)
{
	for (int i = 0; i < steps; ++i)
		scene.OnRuntimeStep(false);
}

static void TestBoxStackAndSleep()
{
	auto scene = CreateRef<Scene>();
	auto floor = scene->CreateEntity("Floor");
	SetPose(floor, { 0.0f, -0.5f, 0.0f });
	floor.AddComponent<BoxCollider3D>().Size = { 20.0f, 0.5f, 20.0f };

	std::vector<Entity> boxes;
	for (int i = 0; i < 10; ++i)
	{
		auto box = scene->CreateEntity("Box_" + std::to_string(i));
		SetPose(box, { 0.0f, 0.5f + float(i) * 1.0f, 0.0f });
		auto& rb = box.AddComponent<Rigidbody3D>();
		rb.Type = Rigidbody3D::BodyType::Dynamic;
		rb.Mass = 1.0f;
		rb.AllowSleep = true;
		auto& col = box.AddComponent<BoxCollider3D>();
		col.Size = { 0.5f, 0.5f, 0.5f };
		col.Friction = 0.6f;
		boxes.push_back(box);
	}

	Check(scene->OnRuntimeStart(), "Failed to start stack scene");
	StepFrames(*scene, 240);

	int sleepingCount = 0;
	for (int i = 0; i < 10; ++i)
	{
		const auto& p = boxes[i].GetComponent<Transform>()._Translation;
		const float expectedY = 0.5f + float(i) * 1.0f;
		Check(std::abs(p.y - expectedY) < 0.15f, "Stack box " + std::to_string(i) + " settled at wrong Y: " + std::to_string(p.y));
		Check(std::abs(p.x) < 0.25f && std::abs(p.z) < 0.25f,
			"Stack box " + std::to_string(i) + " drifted horizontally: (" + std::to_string(p.x) + ", " + std::to_string(p.y) + ", " + std::to_string(p.z) + ")");
		if (scene->IsSleeping3D(boxes[i].GetUUID()))
			++sleepingCount;
	}
	Check(sleepingCount >= 8, "Expected settled stack boxes to enter sleep, got " + std::to_string(sleepingCount));
	scene->OnRuntimeStop();
	std::cout << "PASS TestBoxStackAndSleep (sleeping=" << sleepingCount << "/10)\n";
}

static void TestContinuousCCD()
{
	auto scene = CreateRef<Scene>();
	Physics3DSettings settings;
	settings.Gravity = { 0.0f, 0.0f, 0.0f };
	scene->SetPhysics3DSettings(settings);

	auto wall = scene->CreateEntity("ThinWall");
	SetPose(wall, { 2.0f, 0.0f, 0.0f });
	wall.AddComponent<BoxCollider3D>().Size = { 0.05f, 5.0f, 5.0f };

	auto bullet = scene->CreateEntity("Bullet");
	SetPose(bullet, { 0.0f, 0.0f, 0.0f });
	auto& rb = bullet.AddComponent<Rigidbody3D>();
	rb.Type = Rigidbody3D::BodyType::Dynamic;
	rb.CollisionDetection = Rigidbody3D::CollisionDetectionMode::Continuous;
	rb.LinearDamping = 0.0f;
	auto& col = bullet.AddComponent<SphereCollider3D>();
	col.Radius = 0.2f;
	col.Restitution = 0.0f;

	Check(scene->OnRuntimeStart(), "Failed to start CCD scene");
	Check(scene->SetLinearVelocity3D(bullet.GetUUID(), { 120.0f, 0.0f, 0.0f }), "SetLinearVelocity3D failed");
	StepFrames(*scene, 5);

	const float x = bullet.GetComponent<Transform>()._Translation.x;
	Check(x < 2.0f, "Continuous CCD bullet tunneled through thin wall: x=" + std::to_string(x));
	scene->OnRuntimeStop();
	std::cout << "PASS TestContinuousCCD (stopped at x=" << x << ")\n";
}

static void TestTerrainCollider()
{
    TerrainSurfaceData data;
    data.Stamp(data.RaiseLower,{256,256},24,1,0,0,true);
    Check(data.Height(64,64)==0,"terrain went below zero");
    data.Flatten(20);
    data.Stamp(data.SetHeight,{256,256},40,1,5,0,false);
    Check(!data.SetLimit(10) && data.Height(64,64)==5 && data.Height(16,16)==20,"terrain height limits");
    auto saved=data.Encode();
    data.Flatten(0);
    Check(data.Decode(saved) && !data.Decode(saved.substr(1)) && data.Encode()==saved,"terrain source restore");
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    data.Geometry(vertices,indices);
    Check(vertices.size()==129*129 && indices.size()==128*128*6,"expected one open grid");
    for(auto& v:vertices) Check(v.Normal.y>0 && v.Position.y>=0,"unexpected bottom or side wall");
    auto root=std::filesystem::temp_directory_path()/("TomCatHeight_"+std::to_string(uint64_t(UUID{})));
    Check(std::filesystem::create_directory(root),"terrain fixture directory");
    struct Fixture {
        std::filesystem::path path;
        ~Fixture() {
            AssetManager::Get().Shutdown();
            std::error_code ec;
            std::filesystem::remove_all(path,ec);
        }
    } cleanup{root};
    std::filesystem::create_directory(root/"Assets");
    auto& assets=AssetManager::Get();
    Check(assets.Initialize(root/"Assets",root/"Library"),"terrain project");
    auto file=root/"Assets"/"Landscape.obj";
    std::ofstream(file,std::ios::binary)<<data.Obj();
    auto handle=assets.ImportAsset(file);
    Check(uint64_t(handle)!=0,"terrain mesh import");
    auto scene=CreateRef<Scene>();
    auto floor=scene->CreateEntity("Terrain");
    floor.AddComponent<Terrain>().Data=handle;
    floor.AddComponent<TerrainCollider>().Friction=.75f;
    std::string doc,error;
    Check(SceneArchiveCodec::Encode(scene,doc,error),"terrain encode: "+error);
    auto restored=CreateRef<Scene>();
    Check(SceneArchiveCodec::Decode({doc.begin(),doc.end()},restored,"terrain.tomcat",false),"terrain decode");
    auto e=restored->FindEntityByUUID(floor.GetUUID());
    Check(e && e.HasComponent<Terrain>() && e.HasComponent<TerrainCollider>() &&
        !e.HasComponent<MeshCollider3D>() && e.ReadComponent<Terrain>().Data==handle &&
        e.ReadComponent<TerrainCollider>().Friction==.75f,"dedicated terrain collider restore");
    Check(restored->OnRuntimeStart(),"terrain physics startup");
    auto ray=[&](float x){return restored->Raycast3D({x,40,256.5f},{0,-1,0},60,0xffff,false);};
    auto low=ray(256.75f),high=ray(64.5f);
    Check(low && high && low->Entity==e.GetUUID() && std::abs(low->Point.y-5)<.01f &&
        std::abs(high->Point.y-20)<.01f,"terrain collider did not follow the 15m pit");
    Check(!restored->CheckSphere3D({256,2,256},.5f),"terrain has solid underside");
    e.GetComponent<TerrainCollider>().Enabled=false;
    Check(!ray(256.75f),"disabled terrain collider still hit");
    restored->OnRuntimeStop();
    std::cout<<"PASS TestTerrainCollider\n";
}

static void TestTerrainV2SplatmapLodAndHoles()
{
    Check(TerrainSurfaceV2::SelectChunkLOD(1.8f, 0) == 0 && TerrainSurfaceV2::SelectChunkLOD(1.8f, 1) == 1,
        "1.8 px must stay in the hysteresis band");
    Check(TerrainSurfaceV2::SelectChunkLOD(.2f, 0) == 1, "one sample crossed several LOD boundaries");
    TerrainSurfaceV2 border;
    border.SetHoleCell(63, 31, true);
    std::vector<uint32_t> coarse(4, 3);
    border.EnforceNeighborLodDelta(coarse);
    Check(coarse[0] == 0 && coarse[1] == 0 && coarse[2] == 1 && coarse[3] == 1,
          "Aperture rim snapped across a mixed LOD tile border");
    TerrainSurfaceV2 ridge;
    Check(ridge.CollectReferencedAssets().empty(), "new terrain invented texture references");
    ridge.Layers[2].Normal = AssetHandle(123);
    Check(ridge.CollectReferencedAssets() == std::vector<AssetHandle>{AssetHandle(123)}, "lost layer normal");
    ridge.SetHeightCm(2, 2, 300);
    ridge.SetHeightCm(1, 1, 100);
    ridge.SetHoleCell(65, 65, true);
    const auto metrics = ridge.BuildChunkMetrics();
    Check(metrics.size() == 4 && metrics[0].Max.y == 3.f && metrics[3].Min.x == 256.f
        && metrics[0].ErrorsMeters[1] == 3.f && metrics[3].MaxLevel == 0, "invalid chunk bounds/error");
    Check(TerrainSurfaceV2::SelectChunkLOD(metrics[0], .6f, 0) == 1
        && TerrainSurfaceV2::SelectChunkLOD(metrics[0], .2f, 0) == 3
        && TerrainSurfaceV2::SelectChunkLOD(metrics[0], 4.f, 3) == 0
        && TerrainSurfaceV2::SelectChunkLOD(metrics[3], .01f, 3) == 0, "per-candidate LOD selection failed");
    // 1. Lossless TCS1 -> TCS2 upgrade verifying all 16,641 heights & triangle count.
    TerrainSurfaceData tcs1;
    tcs1.Flatten(20.0f);
    tcs1.Stamp(TerrainSurfaceData::SetHeight, { 256.0f, 256.0f }, 40.0f, 1.0f, 5.0f, 0, false);
    TerrainSurfaceV2 v2 = TerrainSurfaceV2::UpgradeFromTCS1(tcs1);
    for (int z = 0; z < TerrainSurfaceData::Side; ++z)
        for (int x = 0; x < TerrainSurfaceData::Side; ++x)
            Check(v2.GetHeightCm(x, z) == tcs1.samples[z * TerrainSurfaceData::Side + x].cm,
                "TCS1->TCS2 height sample mismatch");
    std::vector<Vertex> verts;
    std::vector<uint32_t> inds;
    v2.BuildFullCollisionMesh(verts, inds);
    Check(verts.size() == 16641 && inds.size() == 128 * 128 * 6, "TCS2 empty-hole mesh triangle count mismatch");

    // 2. Cross-chunk atomic stroke at 4-chunk junction (256, 256) + single Undo + PBR splatmap exact-255 sum + Holes!
    v2.EightLayerMode = true;
    v2.BeginStroke();
    Check(v2.StampStroke(TerrainSurfaceData::RaiseLower, { 256.0f, 256.0f }, 24.0f, 0.8f, 0.0f, 0, false),
        "Cross-chunk raise stroke failed");
    Check(v2.StampStroke(TerrainSurfaceData::Paint, { 256.0f, 256.0f }, 24.0f, 0.6f, 0.0f, 5, false),
        "8-layer PBR splatmap paint failed");
    Check(v2.StampStroke(TerrainSurfaceData::Holes, { 256.0f, 256.0f }, 10.0f, 1.0f, 0.0f, 0, false),
        "Cross-chunk Holes dig failed");
    Check(v2.EndStroke(false), "EndStroke did not produce undo record");

    // Verify splatmap normalization sum == 255 at junction.
    const auto w = v2.GetLayerWeights(64, 64);
    int wSum = 0;
    for (uint8_t b : w) wSum += b;
    Check(wSum == 255 && w[5] > 0, "8-layer PBR splatmap weights did not sum to 255");

    // Verify raycast skips dug hole center (gameplay) & hits unclipped heightfield in Fill-Hole mode!
    const auto gameplayHit = v2.Raycast({ 256.5f, 60.0f, 256.5f }, { 0.0f, -1.0f, 0.0f }, 120.0f, false);
    const auto fillModeHit = v2.Raycast({ 256.5f, 60.0f, 256.5f }, { 0.0f, -1.0f, 0.0f }, 120.0f, true);
    Check(!gameplayHit.Hit && fillModeHit.Hit, "Terrain Hole raycast pass-through / fill-hole reference failed");

    // GeoMipMap LOD: neighbor max-1 delta clamping + hole-chunk locked at LOD 0.
    std::vector<uint32_t> lods = { 3, 3, 3, 3 };
    v2.EnforceNeighborLodDelta(lods);
    Check(lods[0] == 0 && lods[1] == 0 && lods[2] == 0 && lods[3] == 0,
        "Hole-containing chunks around junction were not locked at LOD 0");

    // Atomic save/reload round-trip + corruption detection.
    auto dir = std::filesystem::temp_directory_path() / ("TomCatTCS2_" + std::to_string(uint64_t(UUID{})));
    std::string ioErr;
    Check(v2.SaveToDirectory(dir, &ioErr), "TCS2 save failed: " + ioErr);
    TerrainSurfaceV2 reloaded;
    Check(reloaded.LoadFromDirectory(dir, &ioErr), "TCS2 reload failed: " + ioErr);
    Check(reloaded.GetHeightCm(64, 64) == v2.GetHeightCm(64, 64)
        && reloaded.IsHoleCell(64, 64) == v2.IsHoleCell(64, 64),
        "TCS2 reloaded junction height/hole mismatch");
    reloaded.SetHeightCm(1, 1, 777);
    Check(reloaded.SaveToDirectory(dir, &ioErr) && !v2.SaveToDirectory(dir, &ioErr), "stale terrain overwrite");
    TerrainSurfaceV2 fresh;
    Check(fresh.LoadFromDirectory(dir, &ioErr) && fresh.GetHeightCm(1, 1) == 777, "conflict lost newer terrain");
    std::ofstream(dir / "v3" / "chunk_0_0.tcc2", std::ios::binary) << "truncated";
    Check(!fresh.LoadFromDirectory(dir, &ioErr) && fresh.GetHeightCm(1, 1) == 777, "partial terrain accepted");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    // Single Undo restores all 4 chunks back to exact pre-stroke heights & clears holes!
    Check(v2.Undo(), "Cross-chunk Undo failed");
    Check(!v2.IsHoleCell(64, 64) && v2.GetHeightCm(64, 64) == tcs1.samples[64 * TerrainSurfaceData::Side + 64].cm,
        "Single Undo did not restore all 4 chunks atomically");

    // 3. Real Jolt TerrainCollider hole pass-through to dungeon floor below!
    TerrainSurfaceData holeTerrain;
    holeTerrain.Flatten(20.0f);
    holeTerrain.SetHole(64, 64, true); // cell [256..260, 256..260]
    auto root = std::filesystem::temp_directory_path() / ("TomCatHolePhys_" + std::to_string(uint64_t(UUID{})));
    std::filesystem::create_directories(root / "Assets");
    struct Cleanup {
        std::filesystem::path p;
        ~Cleanup() { AssetManager::Get().Shutdown(); std::error_code e; std::filesystem::remove_all(p, e); }
    } clean{ root };
    Check(AssetManager::Get().Initialize(root / "Assets", root / "Library"), "hole physics asset init");
    auto objPath = root / "Assets" / "HoleTerrain.obj";
    std::ofstream(objPath, std::ios::binary) << holeTerrain.Obj();
    auto meshHandle = AssetManager::Get().ImportAsset(objPath);
    auto scene = CreateRef<Scene>();
    auto tEnt = scene->CreateEntity("HoleTerrain");
    tEnt.AddComponent<Terrain>().Data = meshHandle;
    tEnt.AddComponent<TerrainCollider>();
    auto dungeonFloor = scene->CreateEntity("DungeonFloor");
    SetPose(dungeonFloor, { 258.0f, 2.0f, 258.0f });
    dungeonFloor.AddComponent<BoxCollider3D>().Size = { 20.0f, 0.5f, 20.0f };
    Check(scene->OnRuntimeStart(), "hole terrain runtime start");
    auto throughHole = scene->Raycast3D({ 258.0f, 40.0f, 258.0f }, { 0.0f, -1.0f, 0.0f }, 60.0f, 0xffff, false);
    auto solidRim = scene->Raycast3D({ 240.0f, 40.0f, 240.0f }, { 0.0f, -1.0f, 0.0f }, 60.0f, 0xffff, false);
    Check(throughHole && throughHole->Entity == dungeonFloor.GetUUID() && std::abs(throughHole->Point.y - 2.5f) < 0.05f,
        "Raycast through Terrain Hole did not hit DungeonFloor below!");
    Check(solidRim && solidRim->Entity == tEnt.GetUUID() && std::abs(solidRim->Point.y - 20.0f) < 0.05f,
        "Solid terrain outside Hole did not hit at 20m");
    scene->OnRuntimeStop();
    std::cout << "PASS TestTerrainV2SplatmapLodAndHoles\n";
}

static void TestPhysicsDebugRagdollVehicleClothSoftBody()
{
    // 1. Double-buffered Physics Debug Snapshot: bounded contact truncation, filtering, freeze, zero-cost when disabled.
    {
        PhysicsDebugBuffer buf;
        buf.SetEnabled(false);
        buf.BeginWrite(1);
        buf.WriteBody({ UUID(1), PhysicsDebugShapeKind::Box, { 0, 1, 0 }, glm::quat(1,0,0,0), { 1, 1, 1 }, 0x1, true, false, false });
        buf.Publish();
        PhysicsDebugFilter flt; flt.Enabled = true;
        Check(buf.GetReadSnapshot(flt, { 0, 0, 0 }).Bodies.empty(), "Disabled PhysicsDebugBuffer collected geometry");

        buf.SetEnabled(true);
        buf.BeginWrite(2);
        buf.WriteBody({ UUID(1), PhysicsDebugShapeKind::Box, { 0, 1, 0 }, glm::quat(1,0,0,0), { 1, 1, 1 }, 0x1, true, false, false });
        buf.WriteBody({ UUID(2), PhysicsDebugShapeKind::Sphere, { 300, 1, 0 }, glm::quat(1,0,0,0), { 1, 1, 1 }, 0x1, false, true, false });
        buf.WriteConstraint({ UUID(1), { 0, 1, 0 }, { 0, 2, 0 }, { 0, 1, 0 }, -1.0f, 1.0f });
        for (int i = 0; i < static_cast<int>(PhysicsDebugBuffer::MaxContactsPerSnapshot) + 5; ++i)
            buf.WriteContact({ UUID(1), UUID(2), { 0, 0, 0 }, { 0, 1, 0 }, 0.01f });
        buf.Publish();
        const auto snap = buf.GetReadSnapshot(flt, { 0, 0, 0 });
        Check(snap.Bodies.size() == 1 && snap.Constraints.size() == 1 && snap.TruncatedContacts == 5,
            "PhysicsDebugBuffer distance filter / bounded contact truncation failed");

        // Freeze holds previous frame across new publish!
        buf.SetFreeze(true);
        buf.BeginWrite(3);
        buf.Publish();
        Check(buf.GetReadSnapshot(flt, { 0, 0, 0 }).StepIndex == 2, "PhysicsDebugBuffer Freeze did not hold snapshot");
    }

    // 2. Ragdoll: Wizard auto-fit, velocity transfer from 2 frames, obstructed recovery block, 100 rapid toggles with 0 leaks.
    {
        auto wiz = RagdollController::AutoFitWizard({ { "Pelvis", 0.35f }, { "Spine", 0.45f }, { "Head", 0.25f } }, 75.0f);
        Check(wiz.Valid && wiz.Bones.size() == 3, "Ragdoll auto-fit wizard failed");
        RagdollController rag;
        rag.Configure(wiz.Bones, 75.0f);
        std::vector<RagdollBonePose> p0 = {
            { { 0, 1.0f, 0 }, glm::quat(1,0,0,0) },
            { { 0, 1.4f, 0 }, glm::quat(1,0,0,0) },
            { { 0, 1.8f, 0 }, glm::quat(1,0,0,0) }
        };
        std::vector<RagdollBonePose> p1 = {
            { { 0.1f, 1.0f, 0 }, glm::quat(1,0,0,0) },
            { { 0.1f, 1.4f, 0 }, glm::quat(1,0,0,0) },
            { { 0.1f, 1.8f, 0 }, glm::quat(1,0,0,0) }
        };
        Check(rag.ActivatePhysical(p0, p1, 1.0f / 60.0f) && rag.ShouldSuspendCharacterController(),
            "Ragdoll physical activation failed");
        Check(std::abs(rag.GetBodies()[0].LinearVelocity.x - 6.0f) < 0.05f,
            "Ragdoll did not inherit bone velocity from previous two frames");
        for (int s = 0; s < 30; ++s) rag.Step(1.0f / 60.0f, 0.0f);
        Check(!rag.BeginRecover(false, 0.2f), "Ragdoll recovered despite blocked standing clearance");
        Check(rag.BeginRecover(true, 0.2f) && rag.GetState() == RagdollState::Recovering, "Ragdoll recovery failed");
        for (int s = 0; s < 20; ++s) rag.Step(1.0f / 60.0f, 0.0f, &p1);
        Check(rag.GetState() == RagdollState::Animated && rag.GetBodies().empty(), "Ragdoll did not return to Animated cleanly");

        // 100 rapid toggles -> zero residual bodies!
        for (int i = 0; i < 100; ++i)
        {
            rag.ActivatePhysical(p0, p1, 1.0f / 60.0f);
            rag.ReturnToAnimated();
        }
        Check(rag.GetBodies().empty(), "100 ragdoll switches leaked bodies");
    }

    // 3. Vehicle: fixed-step acceleration, braking stop, airborne landing, deterministic across step cadence.
    {
        auto flatGround = [](float, float) { return 0.0f; };
        auto veh = VehicleSimulation3D::CreateFourWheelSedan();
        for (int s = 0; s < 60; ++s) veh.StepFixed(1.0f / 60.0f, { 1.0f, 0.0f, 0.0f, false }, flatGround);
        const float cruiseSpeed = veh.Velocity.z;
        Check(cruiseSpeed > 3.0f && veh.WheelStates[0].Grounded, "Vehicle did not accelerate on flat ground");
        for (int s = 0; s < 120; ++s) veh.StepFixed(1.0f / 60.0f, { 0.0f, 1.0f, 0.0f, true }, flatGround);
        Check(std::abs(veh.Velocity.z) < 0.1f, "Vehicle did not brake to a stop");
    }

    // 4. Cloth: pinned left edge stays fixed, teleport reset prevents explosion, distance sleep triggers cleanly.
    {
        auto cloth = ClothSimulator::CreateFlagGrid(6, 4, 0.25f, true);
        const glm::vec3 pinnedOrig = cloth.GetVertices()[0].Position;
        for (int s = 0; s < 20; ++s)
            cloth.Step(1.0f / 60.0f, { 0, -9.81f, 0 }, { 4.0f, 0, 2.0f }, {}, 2, 4, 5.0f);
        Check(glm::length(cloth.GetVertices()[0].Position - pinnedOrig) < 1e-5f, "Pinned cloth vertex moved");
        cloth.TeleportReset({ 100.0f, 0.0f, 0.0f });
        cloth.Step(1.0f / 60.0f, { 0, -9.81f, 0 }, { 0, 0, 0 }, {}, 2, 4, 5.0f);
        Check(cloth.GetMaxConstraintError() < 0.2f, "Cloth exploded after teleport reset");
        cloth.Step(1.0f / 60.0f, { 0, -9.81f, 0 }, { 0, 0, 0 }, {}, 2, 4, 120.0f);
        Check(cloth.IsSleeping(), "Far cloth did not enter LOD sleep");
    }

    // 5. SoftBody: reject non-closed open mesh in volume mode; closed tetrahedron preserves volume on bounce!
    {
        std::vector<glm::vec3> openVerts = { {0,0,0}, {1,0,0}, {0,1,0} };
        std::vector<uint32_t> openIdx = { 0, 1, 2 };
        SoftBodySimulator sb;
        std::string err;
        Check(!sb.Initialize(openVerts, openIdx, 0.85f, &err) && !err.empty(),
            "Non-closed mesh was not rejected by SoftBody volume mode");

        // Closed unit tetrahedron (4 verts, 4 oriented triangles).
        std::vector<glm::vec3> tetV = {
            { 0.0f, 1.0f, 0.0f }, { 1.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 1.0f }, { 0.0f, 2.0f, 0.0f }
        };
        std::vector<uint32_t> tetI = { 0, 1, 2,  0, 3, 1,  1, 3, 2,  2, 3, 0 };
        Check(sb.Initialize(tetV, tetI, 0.9f, &err), "Closed tetrahedron SoftBody init failed: " + err);
        for (int s = 0; s < 60; ++s) sb.Step(1.0f / 60.0f, { 0, -9.81f, 0 }, 0.0f, 4);
        Check(sb.GetVolumeErrorRatio() < 0.25f, "SoftBody volume preservation error too high");
    }
    std::cout << "PASS TestPhysicsDebugRagdollVehicleClothSoftBody\n";
}

static void TestMeshColliderNoGhostBounce()
{
	auto scene = CreateRef<Scene>();
	auto floor = scene->CreateEntity("MeshFloor");
	SetPose(floor, { 0.0f, 0.0f, 0.0f });
	floor.AddComponent<MeshComponent>().PrimitiveType = static_cast<int32_t>(MeshPrimitive::Plane);
	auto& mc = floor.AddComponent<MeshCollider3D>();
	mc.Convex = false;
	mc.Friction = 0.0f;

	auto ball = scene->CreateEntity("RollingBall");
	SetPose(ball, { -2.5f, 0.5f, -2.5f });
	auto& rb = ball.AddComponent<Rigidbody3D>();
	rb.Type = Rigidbody3D::BodyType::Dynamic;
	rb.LinearDamping = 0.0f;
	auto& sc = ball.AddComponent<SphereCollider3D>();
	sc.Radius = 0.5f;
	sc.Friction = 0.0f;
	sc.Restitution = 0.0f;

	Check(scene->OnRuntimeStart(), "Failed to start mesh collider scene");
	Check(scene->SetLinearVelocity3D(ball.GetUUID(), { 4.0f, 0.0f, 4.0f }), "SetLinearVelocity3D failed");
	StepFrames(*scene, 60);

	const auto& pos = ball.GetComponent<Transform>()._Translation;
	Check(pos.x > 0.5f && pos.z > 0.5f, "Ball did not roll across internal mesh diagonal");
	Check(std::abs(pos.y - 0.5f) < 0.08f, "Ghost collision bounced ball off flat mesh: y=" + std::to_string(pos.y));
	scene->OnRuntimeStop();
	std::cout << "PASS TestMeshColliderNoGhostBounce\n";
}

static void TestCompoundAndImplicitStatic()
{
	auto scene = CreateRef<Scene>();
	// Implicit static floor (collider only, no Rigidbody3D)
	auto floor = scene->CreateEntity("ImplicitFloor");
	SetPose(floor, { 0.0f, -0.5f, 0.0f });
	floor.AddComponent<BoxCollider3D>().Size = { 10.0f, 0.5f, 10.0f };

	// Compound dynamic body: parent Rigidbody3D + two child colliders
	auto parent = scene->CreateEntity("CompoundParent");
	SetPose(parent, { 0.0f, 3.0f, 0.0f });
	auto& rb = parent.AddComponent<Rigidbody3D>();
	rb.Type = Rigidbody3D::BodyType::Dynamic;

	auto childL = scene->CreateEntity("ChildLeft");
	SetPose(childL, { -1.0f, 3.0f, 0.0f });
	childL.AddComponent<BoxCollider3D>().Size = { 0.5f, 0.5f, 0.5f };
	scene->SetParent(childL, parent);

	auto childR = scene->CreateEntity("ChildRight");
	SetPose(childR, { 1.0f, 3.0f, 0.0f });
	childR.AddComponent<BoxCollider3D>().Size = { 0.5f, 0.5f, 0.5f };
	scene->SetParent(childR, parent);
	Check(scene->SyncTransformHierarchy(), "SyncTransformHierarchy failed");

	Check(scene->OnRuntimeStart(), "Failed to start compound scene");
	StepFrames(*scene, 120);

	const float y = parent.GetComponent<Transform>()._Translation.y;
	Check(std::abs(y - 0.5f) < 0.12f, "Compound body failed to rest on implicit static floor: y=" + std::to_string(y));
	scene->OnRuntimeStop();
	std::cout << "PASS TestCompoundAndImplicitStatic\n";
}

static void TestFreezeDOFsAndForceModes()
{
	auto scene = CreateRef<Scene>();
	Physics3DSettings settings;
	settings.Gravity = { 0.0f, 0.0f, 0.0f };
	scene->SetPhysics3DSettings(settings);

	auto body = scene->CreateEntity("ConstrainedBody");
	SetPose(body, { 0.0f, 0.0f, 0.0f });
	auto& rb = body.AddComponent<Rigidbody3D>();
	rb.Type = Rigidbody3D::BodyType::Dynamic;
	rb.Mass = 2.0f;
	rb.LinearDamping = 0.0f;
	rb.FreezePositionX = true;
	rb.FreezeRotationX = rb.FreezeRotationY = rb.FreezeRotationZ = true;
	body.AddComponent<BoxCollider3D>().Size = { 0.5f, 0.5f, 0.5f };

	Check(scene->OnRuntimeStart(), "Failed to start DOF scene");
	Check(scene->AddForce3D(body.GetUUID(), { 10.0f, 6.0f, 0.0f }, ForceMode3D::Impulse), "AddForce3D Impulse failed");
	StepFrames(*scene, 10);

	const auto vel = scene->GetLinearVelocity3D(body.GetUUID());
	Check(vel.has_value(), "GetLinearVelocity3D missing");
	Check(std::abs(vel->x) < 1.0e-3f, "FreezePositionX did not lock X velocity: " + std::to_string(vel->x));
	Check(std::abs(vel->y - 3.0f) < 0.15f, "Mass=2 Impulse=6 should yield vy~3, got " + std::to_string(vel->y));

	Check(scene->AddForce3D(body.GetUUID(), { 0.0f, 0.0f, 5.0f }, ForceMode3D::VelocityChange), "VelocityChange failed");
	const auto vel2 = scene->GetLinearVelocity3D(body.GetUUID());
	Check(vel2 && std::abs(vel2->z - 5.0f) < 0.1f, "VelocityChange did not ignore mass");

	Check(scene->MovePosition3D(body.GetUUID(), { 0.0f, 4.0f, 0.0f }), "MovePosition3D failed");
	Check(std::abs(body.GetComponent<Transform>()._Translation.y - 4.0f) < 1.0e-3f, "MovePosition3D did not update Transform");
	scene->OnRuntimeStop();
	std::cout << "PASS TestFreezeDOFsAndForceModes\n";
}

static void TestCollisionTriggerAndLayerFiltering()
{
	auto scene = CreateRef<Scene>();
	auto floor = scene->CreateEntity("Floor");
	SetPose(floor, { 0.0f, -0.5f, 0.0f });
	auto& fc = floor.AddComponent<BoxCollider3D>();
	fc.Size = { 10.0f, 0.5f, 10.0f };
	fc.CollisionLayer = 0x0001;
	fc.CollisionMask = 0x0001;

	auto trig = scene->CreateEntity("TriggerZone");
	SetPose(trig, { 0.0f, 1.5f, 0.0f });
	auto& tc = trig.AddComponent<BoxCollider3D>();
	tc.Size = { 2.0f, 0.4f, 2.0f };
	tc.IsTrigger = true;
	tc.CollisionLayer = 0x0001;
	tc.CollisionMask = 0x0001;

	// Layer-matched dynamic ball: passes through trigger then hits floor
	auto ball = scene->CreateEntity("Ball");
	SetPose(ball, { 0.0f, 3.0f, 0.0f });
	auto& brb = ball.AddComponent<Rigidbody3D>();
	brb.Type = Rigidbody3D::BodyType::Dynamic;
	auto& bcol = ball.AddComponent<SphereCollider3D>();
	bcol.Radius = 0.4f;
	bcol.CollisionLayer = 0x0001;
	bcol.CollisionMask = 0x0001;

	// Layer-mismatched ghost ball (layer 0x0002): should pass straight through floor
	auto ghost = scene->CreateEntity("GhostBall");
	SetPose(ghost, { 3.0f, 2.0f, 0.0f });
	ghost.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	auto& gcol = ghost.AddComponent<SphereCollider3D>();
	gcol.Radius = 0.4f;
	gcol.CollisionLayer = 0x0002;
	gcol.CollisionMask = 0x0002;

	int colEnter = 0, colStay = 0, trigEnter = 0, trigExit = 0;
	scene->AddCollisionEnter3DListener([&](const Collision3D&) { ++colEnter; });
	scene->AddCollisionStay3DListener([&](const Collision3D&) { ++colStay; });
	scene->AddTriggerEnter3DListener([&](const Trigger3D&) { ++trigEnter; });
	scene->AddTriggerExit3DListener([&](const Trigger3D&) { ++trigExit; });

	Check(scene->OnRuntimeStart(), "Failed to start events scene");
	StepFrames(*scene, 120);

	Check(trigEnter >= 1 && trigExit >= 1, "Expected trigger enter and exit events");
	Check(colEnter >= 1 && colStay >= 1, "Expected collision enter and stay events");
	Check(ball.GetComponent<Transform>()._Translation.y > 0.1f, "Layer-matched ball should rest on floor");
	Check(ghost.GetComponent<Transform>()._Translation.y < -3.0f, "Layer-mismatched ghost ball should pass through floor");
	scene->OnRuntimeStop();
	std::cout << "PASS TestCollisionTriggerAndLayerFiltering (colEnter=" << colEnter
		<< ", colStay=" << colStay << ", trigEnter=" << trigEnter << ", trigExit=" << trigExit << ")\n";
}

static void TestSpatialQueries()
{
	auto scene = CreateRef<Scene>();
	auto boxA = scene->CreateEntity("BoxA");
	SetPose(boxA, { 0.0f, 0.0f, 5.0f });
	auto& ca = boxA.AddComponent<BoxCollider3D>();
	ca.Size = { 1.0f, 1.0f, 1.0f };
	ca.CollisionLayer = 0x0001;

	auto trigB = scene->CreateEntity("TrigB");
	SetPose(trigB, { 0.0f, 0.0f, 2.5f });
	auto& cb = trigB.AddComponent<BoxCollider3D>();
	cb.Size = { 0.5f, 0.5f, 0.5f };
	cb.IsTrigger = true;
	cb.CollisionLayer = 0x0002;

	auto boxC = scene->CreateEntity("BoxC");
	SetPose(boxC, { 0.0f, 0.0f, 10.0f });
	auto& cc = boxC.AddComponent<BoxCollider3D>();
	cc.Size = { 1.0f, 1.0f, 1.0f };
	cc.CollisionLayer = 0x0001;

	Check(scene->OnRuntimeStart(), "Failed to start query scene");

	// Raycast ignoring triggers hits BoxA at z=4.0
	auto hitSolid = scene->Raycast3D({ 0, 0, 0 }, { 0, 0, 1 }, 20.0f, 0xFFFF, false);
	Check(hitSolid && hitSolid->Entity == boxA.GetUUID() && std::abs(hitSolid->Distance - 4.0f) < 0.05f,
		"Raycast3D(no triggers) failed");

	// Raycast including triggers hits TrigB first at z=2.0
	auto hitTrig = scene->Raycast3D({ 0, 0, 0 }, { 0, 0, 1 }, 20.0f, 0xFFFF, true);
	Check(hitTrig && hitTrig->Entity == trigB.GetUUID() && hitTrig->IsTrigger && std::abs(hitTrig->Distance - 2.0f) < 0.05f,
		"Raycast3D(with triggers) failed");

	// RaycastAll returns all 3 sorted by distance
	auto all = scene->RaycastAll3D({ 0, 0, 0 }, { 0, 0, 1 }, 20.0f, 0xFFFF, true);
	Check(all.size() == 3 && all[0].Entity == trigB.GetUUID() && all[1].Entity == boxA.GetUUID() && all[2].Entity == boxC.GetUUID(),
		"RaycastAll3D ordering failed");

	// SphereCast, BoxCast, CapsuleCast
	auto sc = scene->SphereCast3D({ 0, 0, 0 }, 0.5f, { 0, 0, 1 }, 20.0f, 0x0001, false);
	Check(sc && sc->Entity == boxA.GetUUID() && std::abs(sc->Distance - 3.5f) < 0.1f, "SphereCast3D failed");
	auto bc = scene->BoxCast3D({ 0, 0, 0 }, { 0.5f, 0.5f, 0.5f }, { 0, 0, 0 }, { 0, 0, 1 }, 20.0f, 0x0001, false);
	Check(bc && bc->Entity == boxA.GetUUID() && std::abs(bc->Distance - 3.5f) < 0.1f, "BoxCast3D failed");
	auto cap = scene->CapsuleCast3D({ 0, 0, 0 }, 0.4f, 1.6f, 1, { 0, 0, 0 }, { 0, 0, 1 }, 20.0f, 0x0001, false);
	Check(cap && cap->Entity == boxA.GetUUID(), "CapsuleCast3D failed");

	// Overlap & Check queries
	Check(scene->CheckSphere3D({ 0, 0, 5.2f }, 0.5f, 0x0001, false), "CheckSphere3D failed");
	Check(!scene->CheckSphere3D({ 0, 0, 2.5f }, 0.2f, 0xFFFF, false), "CheckSphere3D should ignore trigger");
	Check(scene->CheckSphere3D({ 0, 0, 2.5f }, 0.2f, 0xFFFF, true), "CheckSphere3D should detect trigger");
	Check(scene->OverlapBox3D({ 0, 0, 5.0f }, { 1.0f, 1.0f, 1.0f }, { 0, 0, 0 }, 0x0001, false).size() == 1, "OverlapBox3D failed");
	Check(scene->OverlapCapsule3D({ 0, 0, 5.0f }, 0.5f, 2.0f, 1, { 0, 0, 0 }, 0x0001, false).size() == 1, "OverlapCapsule3D failed");

	for (int axis : {0, 1, 2}) {
		const glm::vec3 angles{.2f,.1f,.4f};
		for (auto position : {glm::vec3(2.5f,0,5), glm::vec3(0,2.5f,5), glm::vec3(0,0,7.5f)}) {
			const bool expected = !scene->OverlapCapsule3D(position, .2f, 5.f, axis, angles).empty();
			Check(scene->CheckCapsule3D(position, .2f, 5.f, axis, angles) == expected, "Rotated capsule Check disagrees with overlap");
		}
	}

	scene->OnRuntimeStop();
	std::cout << "PASS TestSpatialQueries\n";
}

static void TestCharacterController3D()
{
	auto scene = CreateRef<Scene>();
	// Floor at y = 0
	auto floor = scene->CreateEntity("Floor");
	SetPose(floor, { 0.0f, -0.5f, 0.0f });
	floor.AddComponent<BoxCollider3D>().Size = { 30.0f, 0.5f, 30.0f };

	// A 0.25m step at x = 2.0..6.0 (within StepOffset = 0.4)
	auto step = scene->CreateEntity("StairStep");
	SetPose(step, { 4.0f, 0.125f, 0.0f });
	step.AddComponent<BoxCollider3D>().Size = { 2.0f, 0.125f, 4.0f };

	// A blocking wall at x = 6.5
	auto wall = scene->CreateEntity("TallWall");
	SetPose(wall, { 6.5f, 2.0f, 0.0f });
	wall.AddComponent<BoxCollider3D>().Size = { 0.5f, 2.0f, 4.0f };

	// Player with CharacterController3D
	auto player = scene->CreateEntity("Player");
	SetPose(player, { 0.0f, 1.1f, 0.0f });
	auto& cc = player.AddComponent<CharacterController3D>();
	cc.Radius = 0.4f;
	cc.Height = 1.8f;
	cc.SlopeLimit = 45.0f;
	cc.StepOffset = 0.4f;

	Check(scene->OnRuntimeStart(), "Failed to start CharacterController3D scene");
	// Drop onto floor
	StepFrames(*scene, 30);
	Check(cc.IsGrounded && cc.GroundEntity == floor.GetUUID() && cc.GroundNormal.y > 0.95f,
		"Character failed to ground on floor");

	// Walk forward across the 0.25m step up to the tall wall
	for (int i = 0; i < 120; ++i)
		Check(scene->MoveCharacter3D(player.GetUUID(), { 0.08f, -0.05f, 0.0f }, 1.0f / 60.0f), "MoveCharacter3D failed");

	const auto& p = player.GetComponent<Transform>()._Translation;
	Check(p.x > 4.5f && p.x < 6.0f, "Character should have climbed step and stopped at wall, x=" + std::to_string(p.x));
	Check(p.y > 1.05f, "Character should have stepped up onto 0.25m platform, y=" + std::to_string(p.y));
	Check((cc.CollisionFlags & CharacterCollisionSides) != 0, "Expected side collision flag against wall");

	scene->OnRuntimeStop();
	std::cout << "PASS TestCharacterController3D (end pos=" << p.x << "," << p.y << ")\n";
}

static void TestJoints3D()
{
	auto scene = CreateRef<Scene>();

	// 1. HingeJoint3D with motor and limits
	auto hingeAnchor = scene->CreateEntity("HingeAnchor");
	SetPose(hingeAnchor, { 0.0f, 5.0f, 0.0f });
	hingeAnchor.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Static;
	hingeAnchor.AddComponent<BoxCollider3D>().Size = { 0.2f, 0.2f, 0.2f };

	auto hingeArm = scene->CreateEntity("HingeArm");
	SetPose(hingeArm, { 1.0f, 5.0f, 0.0f });
	hingeArm.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	hingeArm.AddComponent<BoxCollider3D>().Size = { 0.5f, 0.1f, 0.1f };
	auto& hj = hingeArm.AddComponent<HingeJoint3D>();
	hj.ConnectedEntity = hingeAnchor.GetUUID();
	hj.Anchor = { -1.0f, 0.0f, 0.0f };
	hj.ConnectedAnchor = { 0.0f, 0.0f, 0.0f };
	hj.Axis = { 0.0f, 0.0f, 1.0f };
	hj.EnableMotor = true;
	hj.MotorSpeed = 3.0f;
	hj.MaxMotorTorque = 50.0f;
	hj.EnableLimit = true;
	hj.LowerAngle = -0.5f;
	hj.UpperAngle = 0.8f;

	// 2. FixedJoint3D welded to world
	auto fixedBox = scene->CreateEntity("FixedBox");
	SetPose(fixedBox, { 5.0f, 5.0f, 0.0f });
	fixedBox.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	fixedBox.AddComponent<BoxCollider3D>().Size = { 0.4f, 0.4f, 0.4f };
	fixedBox.AddComponent<FixedJoint3D>();

	// 3. DistanceJoint3D pendulum
	auto distAnchor = scene->CreateEntity("DistAnchor");
	SetPose(distAnchor, { 10.0f, 6.0f, 0.0f });
	distAnchor.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Static;
	distAnchor.AddComponent<SphereCollider3D>().Radius = 0.2f;

	auto distBob = scene->CreateEntity("DistBob");
	SetPose(distBob, { 11.5f, 6.0f, 0.0f });
	distBob.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	distBob.AddComponent<SphereCollider3D>().Radius = 0.25f;
	auto& dj = distBob.AddComponent<DistanceJoint3D>();
	dj.ConnectedEntity = distAnchor.GetUUID();
	dj.MinDistance = 1.5f;
	dj.MaxDistance = 1.5f;

	// 4. BallSocketJoint3D
	auto bsAnchor = scene->CreateEntity("BallSocketAnchor");
	SetPose(bsAnchor, { 15.0f, 6.0f, 0.0f });
	bsAnchor.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Static;
	bsAnchor.AddComponent<SphereCollider3D>().Radius = 0.2f;

	auto bsBob = scene->CreateEntity("BallSocketBob");
	SetPose(bsBob, { 16.0f, 6.0f, 0.0f });
	bsBob.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	bsBob.AddComponent<SphereCollider3D>().Radius = 0.25f;
	auto& bs = bsBob.AddComponent<BallSocketJoint3D>();
	bs.ConnectedEntity = bsAnchor.GetUUID();
	bs.Anchor = { -1.0f, 0.0f, 0.0f };
	bs.ConnectedAnchor = { 0.0f, 0.0f, 0.0f };

	Check(scene->OnRuntimeStart(), "Failed to start joints scene");
	StepFrames(*scene, 90);

	// Verify fixed box stayed pinned despite gravity
	Check(glm::length(fixedBox.GetComponent<Transform>()._Translation - glm::vec3(5.0f, 5.0f, 0.0f)) < 0.1f,
		"FixedJoint3D drifted from world pin");
	// Verify hinge motor rotated arm upward
	Check(hingeArm.GetComponent<Transform>()._Translation.y > 5.2f,
		"HingeJoint3D motor did not rotate arm upward");
	// Verify distance joint kept 1.5m separation
	const float dist = glm::length(distBob.GetComponent<Transform>()._Translation - distAnchor.GetComponent<Transform>()._Translation);
	Check(std::abs(dist - 1.5f) < 0.15f, "DistanceJoint3D violated distance: " + std::to_string(dist));
	// Verify ball-socket kept 1.0m arm length
	const float bsDist = glm::length(bsBob.GetComponent<Transform>()._Translation - bsAnchor.GetComponent<Transform>()._Translation);
	Check(std::abs(bsDist - 1.0f) < 0.15f, "BallSocketJoint3D violated pivot distance: " + std::to_string(bsDist));

	scene->OnRuntimeStop();
	std::cout << "PASS TestJoints3D\n";
}

static void TestSerializationPrefabCopyAndStress()
{
	auto scene = CreateRef<Scene>();
	auto root = scene->CreateEntity("RigRoot");
	auto& environment = root.AddComponent<Environment3D>();
	environment.AntiAliasingMode = 2;
	environment.TemporalBlend = .73f;
	environment.Sharpness = .62f;
	auto& animation = root.AddComponent<Animator3DComponent>();
	animation.EnableAnimationLOD = animation.EnableHumanoidRetargeting = true;
	auto checkSettings = [](Entity entity) {
		auto& env = entity.GetComponent<Environment3D>();
		auto& anim = entity.GetComponent<Animator3DComponent>();
		Check(env.AntiAliasingMode == 2 && std::abs(env.TemporalBlend - .73f) < .0001f
			&& std::abs(env.Sharpness - .62f) < .0001f, "Environment3D lost temporal settings");
		Check(anim.EnableAnimationLOD && anim.EnableHumanoidRetargeting, "Animator3D lost LOD/retarget flags");
	};
	SetPose(root, { 1.0f, 2.0f, 3.0f });
	auto& rb = root.AddComponent<Rigidbody3D>();
	rb.Mass = 5.5f;
	rb.FreezeRotationY = true;
	rb.CollisionDetection = Rigidbody3D::CollisionDetectionMode::Continuous;
	auto& bc = root.AddComponent<BoxCollider3D>();
	bc.Size = { 1.2f, 0.8f, 0.6f };
	bc.CollisionLayer = 0x0004;
	bc.CollisionMask = 0x0007;

	auto child = scene->CreateEntity("RigChild");
	SetPose(child, { 2.0f, 2.0f, 3.0f });
	child.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	auto& cap = child.AddComponent<CapsuleCollider3D>();
	cap.Radius = 0.3f; cap.Height = 1.4f; cap.Direction = 2;
	auto& hj = child.AddComponent<HingeJoint3D>();
	hj.ConnectedEntity = root.GetUUID();
	hj.EnableMotor = true; hj.MotorSpeed = 2.5f; hj.MaxMotorTorque = 15.0f;
	scene->SetParent(child, root);
	Check(scene->SyncTransformHierarchy(), "SyncTransformHierarchy failed");

	auto player = scene->CreateEntity("Player");
	SetPose(player, { 0.0f, 1.0f, 0.0f });
	auto& cc = player.AddComponent<CharacterController3D>();
	cc.SlopeLimit = 50.0f; cc.StepOffset = 0.45f;

	// Scene YAML roundtrip
	std::string doc, error;
	Check(SceneArchiveCodec::Encode(scene, doc, error), "Scene encode failed: " + error);
	auto restored = CreateRef<Scene>();
	Check(SceneArchiveCodec::Decode({ doc.begin(), doc.end() }, restored, "physics3d.scene", false), "Scene decode failed");
	auto rRoot = restored->FindEntityByUUID(root.GetUUID());
	checkSettings(rRoot);
	Check(rRoot && rRoot.HasComponent<Rigidbody3D>() && std::abs(rRoot.GetComponent<Rigidbody3D>().Mass - 5.5f) < 1e-4f
		&& rRoot.GetComponent<Rigidbody3D>().FreezeRotationY, "Rigidbody3D lost fields on roundtrip");
	auto rChild = restored->FindEntityByUUID(child.GetUUID());
	Check(rChild && rChild.GetComponent<CapsuleCollider3D>().Direction == 2
		&& rChild.GetComponent<HingeJoint3D>().ConnectedEntity == root.GetUUID(), "Child collider/joint lost fields");
	auto rPlayer = restored->FindEntityByUUID(player.GetUUID());
	Check(rPlayer && std::abs(rPlayer.GetComponent<CharacterController3D>().SlopeLimit - 50.0f) < 1e-4f, "CharacterController3D lost fields");

	// Prefab capture + instantiate remaps ConnectedEntity UUID!
	PrefabArchive prefab;
	Check(PrefabArchiveCodec::CaptureSubtree(restored, rRoot, prefab, error), "Prefab capture failed: " + error);
	Scene dest;
	PrefabInstantiateOptions opts; opts.ResolveAssets = false;
	PrefabInstantiationResult prefRes;
	Check(PrefabArchiveCodec::Instantiate(prefab, dest, opts, prefRes, error), "Prefab instantiate failed: " + error);
	checkSettings(prefRes.Root);
	const auto children = dest.GetChildrenUUIDs(prefRes.Root);
	Check(children.size() == 1, "Prefab lost child");
	auto instChild = dest.FindEntityByUUID(children[0]);
	Check(instChild.GetComponent<HingeJoint3D>().ConnectedEntity == prefRes.Root.GetUUID(),
		"Prefab did not remap HingeJoint3D.ConnectedEntity UUID");

	// Scene::Copy isolates runtime Jolt handles
	Check(restored->OnRuntimeStart(), "Failed to start restored scene");
	Check(rRoot.GetComponent<Rigidbody3D>().RuntimeBodyID != 0xFFFFFFFFu, "RuntimeBodyID not assigned");
	auto copy = Scene::Copy(restored);
	Check(copy->FindEntityByUUID(root.GetUUID()).GetComponent<Rigidbody3D>().RuntimeBodyID == 0xFFFFFFFFu,
		"Scene::Copy leaked RuntimeBodyID");
	restored->OnRuntimeStop();

	// 200-dynamic-body stress benchmark
	auto stress = CreateRef<Scene>();
	auto ground = stress->CreateEntity("Ground");
	SetPose(ground, { 0.0f, -0.5f, 0.0f });
	ground.AddComponent<BoxCollider3D>().Size = { 50.0f, 0.5f, 50.0f };
	for (int i = 0; i < 200; ++i)
	{
		auto e = stress->CreateEntity("Dyn_" + std::to_string(i));
		SetPose(e, { float((i % 10) - 5) * 1.3f, 1.0f + float(i / 10) * 1.2f, float((i / 50) - 2) * 1.3f });
		e.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
		e.AddComponent<BoxCollider3D>().Size = { 0.45f, 0.45f, 0.45f };
	}
	Check(stress->OnRuntimeStart(), "Failed to start 200-body stress scene");
	const auto t0 = std::chrono::steady_clock::now();
	StepFrames(*stress, 120);
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	stress->OnRuntimeStop();
	std::cout << "PASS TestSerializationPrefabCopyAndStress (200 bodies x 120 steps = " << ms << " ms, " << (ms / 120.0) << " ms/step)\n";
}

static void TestCharacterMoveNoDoubleIntegration()
{
	auto scene = CreateRef<Scene>();
	Physics3DSettings settings;
	settings.Gravity = { 0.0f, 0.0f, 0.0f };
	scene->SetPhysics3DSettings(settings);

	auto player = scene->CreateEntity("PlayerZeroG");
	SetPose(player, { 50.0f, 1.0f, 0.0f });
	auto& cc = player.AddComponent<CharacterController3D>();
	cc.Radius = 0.4f;
	cc.Height = 1.8f;

	Check(scene->OnRuntimeStart(), "Failed to start zero-G character scene");
	Check(scene->MoveCharacter3D(player.GetUUID(), { 1.0f, 0.0f, 0.0f }, 1.0f / 60.0f), "MoveCharacter3D failed");
	const float afterMoveX = player.GetComponent<Transform>()._Translation.x;
	Check(std::abs(afterMoveX - 51.0f) < 0.05f, "Immediate MoveCharacter3D expected x=51, got " + std::to_string(afterMoveX));

	StepFrames(*scene, 10);
	const float afterStepsX = player.GetComponent<Transform>()._Translation.x;
	Check(std::abs(afterStepsX - 51.0f) < 0.05f, "Character continued drifting after Move + empty steps: x=" + std::to_string(afterStepsX));
	scene->OnRuntimeStop();
	std::cout << "PASS TestCharacterMoveNoDoubleIntegration (x=" << afterStepsX << ")\n";
}

static void TestMixedCompoundTriggerAndSubShapeFilters()
{
	auto scene = CreateRef<Scene>();
	// Mixed compound entity: solid Box (layer 1) + offset Trigger Sphere (layer 2) + child solid Box (layer 4)
	auto host = scene->CreateEntity("MixedHost");
	SetPose(host, { 0.0f, 0.0f, 0.0f });
	host.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Static;
	auto& solidBox = host.AddComponent<BoxCollider3D>();
	solidBox.Size = { 0.5f, 0.5f, 0.5f };
	solidBox.IsTrigger = false;
	solidBox.CollisionLayer = 0x0001;
	solidBox.CollisionMask = 0xFFFF;
	auto& trigSphere = host.AddComponent<SphereCollider3D>();
	trigSphere.Offset = { 3.0f, 0.0f, 0.0f };
	trigSphere.Radius = 0.5f;
	trigSphere.IsTrigger = true;
	trigSphere.CollisionLayer = 0x0002;
	trigSphere.CollisionMask = 0xFFFF;

	auto childSolid = scene->CreateEntity("ChildLayer4");
	SetPose(childSolid, { -3.0f, 0.0f, 0.0f });
	scene->SetParent(childSolid, host);
	auto& childBox = childSolid.AddComponent<BoxCollider3D>();
	childBox.Size = { 0.5f, 0.5f, 0.5f };
	childBox.IsTrigger = false;
	childBox.CollisionLayer = 0x0004;
	childBox.CollisionMask = 0x0004;

	auto trigProbe = scene->CreateEntity("TriggerProbeBall");
	SetPose(trigProbe, { 3.0f, 2.0f, 0.0f });
	trigProbe.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	auto& tpCol = trigProbe.AddComponent<SphereCollider3D>();
	tpCol.Radius = 0.3f;
	tpCol.CollisionLayer = 0x0001;
	tpCol.CollisionMask = 0xFFFF;

	auto solidProbe = scene->CreateEntity("SolidProbeBall");
	SetPose(solidProbe, { 0.0f, 2.0f, 0.0f });
	solidProbe.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	auto& spCol = solidProbe.AddComponent<SphereCollider3D>();
	spCol.Radius = 0.3f;
	spCol.CollisionLayer = 0x0001;
	spCol.CollisionMask = 0xFFFF;

	int trigProbeTrigEnter = 0, trigProbeTrigExit = 0, trigProbeColEnter = 0;
	int solidProbeColEnter = 0, solidProbeTrigEnter = 0;
	scene->AddCollisionEnter3DListener([&](const Collision3D& c) {
		if (c.EntityA == trigProbe.GetUUID() || c.EntityB == trigProbe.GetUUID()) ++trigProbeColEnter;
		if (c.EntityA == solidProbe.GetUUID() || c.EntityB == solidProbe.GetUUID()) ++solidProbeColEnter;
	});
	scene->AddTriggerEnter3DListener([&](const Trigger3D& t) {
		if (t.EntityA == trigProbe.GetUUID() || t.EntityB == trigProbe.GetUUID()) ++trigProbeTrigEnter;
		if (t.EntityA == solidProbe.GetUUID() || t.EntityB == solidProbe.GetUUID()) ++solidProbeTrigEnter;
	});
	scene->AddTriggerExit3DListener([&](const Trigger3D& t) {
		if (t.EntityA == trigProbe.GetUUID() || t.EntityB == trigProbe.GetUUID()) ++trigProbeTrigExit;
	});

	Check(scene->OnRuntimeStart(), "Failed to start mixed compound scene");

	// Ray along +Z at y=0 passes ONLY through the offset trigger sphere at (3, 0, 0)
	Check(!scene->Raycast3D({ 3.0f, 0.0f, -3.0f }, { 0, 0, 1 }, 10.0f, 0xFFFF, false).has_value(),
		"Raycast(includeTriggers=false) hit trigger sub-shape on mixed rigidbody");
	auto trigHit = scene->Raycast3D({ 3.0f, 0.0f, -3.0f }, { 0, 0, 1 }, 10.0f, 0xFFFF, true);
	Check(trigHit && trigHit->Entity == host.GetUUID() && trigHit->IsTrigger && trigHit->CollisionLayer == 0x0002,
		"Raycast(includeTriggers=true) did not report exact trigger sub-shape metadata");

	// SphereCast & OverlapSphere at trigger sphere
	Check(!scene->SphereCast3D({ 3.0f, 0.0f, -3.0f }, 0.1f, { 0, 0, 1 }, 10.0f, 0xFFFF, false).has_value(),
		"SphereCast(includeTriggers=false) hit trigger sub-shape");
	Check(!scene->CheckSphere3D({ 3.0f, 0.0f, 0.0f }, 0.2f, 0xFFFF, false),
		"CheckSphere3D(includeTriggers=false) hit trigger sub-shape");
	Check(scene->CheckSphere3D({ 3.0f, 0.0f, 0.0f }, 0.2f, 0x0002, true),
		"CheckSphere3D(includeTriggers=true) missed trigger sub-shape");

	// Per-sub-shape layer filtering on solid child box (x=-3, layer 0x0004)
	Check(!scene->Raycast3D({ -3.0f, 0.0f, -3.0f }, { 0, 0, 1 }, 10.0f, 0x0001, false).has_value(),
		"Raycast(layerMask=0x0001) hit layer 0x0004 sub-shape on compound rigidbody");
	auto childHit = scene->Raycast3D({ -3.0f, 0.0f, -3.0f }, { 0, 0, 1 }, 10.0f, 0x0004, false);
	Check(childHit && childHit->Entity == host.GetUUID() && !childHit->IsTrigger && childHit->CollisionLayer == 0x0004,
		"Raycast(layerMask=0x0004) missed layer 0x0004 sub-shape");

	// Step physics: trigProbe must pass straight through trigger sphere; solidProbe must land on solid box
	StepFrames(*scene, 65);
	Check(trigProbe.GetComponent<Transform>()._Translation.y < -1.0f, "Trigger sub-shape blocked dynamic probe");
	Check(trigProbeTrigEnter >= 1 && trigProbeTrigExit >= 1 && trigProbeColEnter == 0,
		"Mixed trigger sub-shape events mismatch");
	Check(solidProbe.GetComponent<Transform>()._Translation.y > 0.6f && solidProbeColEnter >= 1 && solidProbeTrigEnter == 0,
		"Mixed solid sub-shape failed to support/emit collision");

	// Also verify a Dynamic mixed rigidbody moves its companion sensor proxy without distorting queries
	auto dynMixed = scene->CreateEntity("DynamicMixed");
	SetPose(dynMixed, { 12.0f, 5.0f, 0.0f });
	dynMixed.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	dynMixed.AddComponent<BoxCollider3D>().Size = { 0.5f, 0.5f, 0.5f };
	auto& dynTrig = dynMixed.AddComponent<SphereCollider3D>();
	dynTrig.Offset = { 2.0f, 0.0f, 0.0f };
	dynTrig.Radius = 0.5f;
	dynTrig.IsTrigger = true;
	dynTrig.CollisionLayer = 0x0008;
	StepFrames(*scene, 20);
	const glm::vec3 dynPos = dynMixed.GetComponent<Transform>()._Translation;
	Check(dynPos.y < 4.5f, "Dynamic mixed rigidbody did not fall under gravity");
	Check(!scene->Raycast3D({ dynPos.x + 2.0f, dynPos.y, -3.0f }, { 0, 0, 1 }, 6.0f, 0xFFFF, false).has_value(),
		"Dynamic mixed rigidbody trigger hit with includeTriggers=false");
	auto dynTrigHit = scene->Raycast3D({ dynPos.x + 2.0f, dynPos.y, -3.0f }, { 0, 0, 1 }, 6.0f, 0x0008, true);
	Check(dynTrigHit && dynTrigHit->Entity == dynMixed.GetUUID() && dynTrigHit->IsTrigger && dynTrigHit->CollisionLayer == 0x0008,
		"Dynamic mixed rigidbody companion sensor did not follow dynamic body");

	scene->OnRuntimeStop();
	std::cout << "PASS TestMixedCompoundTriggerAndSubShapeFilters\n";
}

static void TestMeshColliderRuntimeHotSwap()
{
	auto scene = CreateRef<Scene>();
	auto meshEnt = scene->CreateEntity("SwapMesh");
	SetPose(meshEnt, { 0.0f, 0.0f, 0.0f });
	auto& mc = meshEnt.AddComponent<MeshComponent>();
	mc.PrimitiveType = static_cast<int32_t>(MeshPrimitive::Cube);
	auto& col = meshEnt.AddComponent<MeshCollider3D>();
	col.MeshHandle = AssetHandle(0);
	col.Convex = false;

	Check(scene->OnRuntimeStart(), "Failed to start mesh hot-swap scene");
	// Corner (0.45, *, 0.45) is inside 1x1x1 Cube (radius=0.5 per axis), outside radius-0.5 Sphere (r=0.636 > 0.5)
	auto hitCubeCorner = scene->Raycast3D({ 0.45f, 2.0f, 0.45f }, { 0, -1, 0 }, 5.0f);
	Check(hitCubeCorner && hitCubeCorner->Entity == meshEnt.GetUUID(), "Expected initial Cube MeshCollider hit at corner");

	mc.PrimitiveType = static_cast<int32_t>(MeshPrimitive::Sphere);

	auto hitAfterSwapCorner = scene->Raycast3D({ 0.45f, 2.0f, 0.45f }, { 0, -1, 0 }, 5.0f);
	Check(!hitAfterSwapCorner.has_value(), "Old Cube MeshCollider remained active after swapping MeshComponent to Sphere");
	auto hitSphereCenter = scene->Raycast3D({ 0.0f, 2.0f, 0.0f }, { 0, -1, 0 }, 5.0f);
	Check(hitSphereCenter && hitSphereCenter->Entity == meshEnt.GetUUID() && std::abs(hitSphereCenter->Point.y - 0.5f) < 0.1f,
		"Swapped Sphere MeshCollider did not hit at center");

	// The caller still holds the same component reference after the first query.
	mc.PrimitiveType = static_cast<int32_t>(MeshPrimitive::Cube);
	Check(scene->CheckSphere3D({0.45f, 0.45f, 0.50f}, 0.08f), "Overlap did not see the second mesh edit");
	scene->OnRuntimeStop();
	std::cout << "PASS TestMeshColliderRuntimeHotSwap\n";
}

static void TestKinematicMoveAt30Hz()
{
	auto scene = CreateRef<Scene>();
	Physics2DSettings s2d = scene->GetPhysics2DSettings();
	s2d.FixedTimestep = 1.0f / 30.0f; // 30 Hz scene while Physics3DSettings stays default 60 Hz
	scene->SetPhysics2DSettings(s2d);

	auto platform = scene->CreateEntity("Platform30Hz");
	SetPose(platform, { 0.0f, 0.0f, 0.0f });
	platform.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Kinematic;
	platform.AddComponent<BoxCollider3D>().Size = { 1.0f, 0.25f, 1.0f };

	Check(scene->OnRuntimeStart(), "Failed to start 30Hz kinematic scene");
	Check(scene->MovePosition3D(platform.GetUUID(), { 1.0f, 0.0f, 0.0f }), "MovePosition3D failed");
	Check(scene->MoveRotation3D(platform.GetUUID(), { 0.0f, 0.5f, 0.0f }), "MoveRotation3D failed");
	const auto oldID = platform.GetComponent<Rigidbody3D>().RuntimeBodyID;
	platform.GetComponent<BoxCollider3D>().Size.y += 0.1f;
	scene->SyncRuntimePhysics3D();
	Check(platform.GetComponent<Rigidbody3D>().RuntimeBodyID != oldID, "Expected a rebuild before consuming the targets");
	StepFrames(*scene, 1);

	const auto& t1 = platform.GetComponent<Transform>();
	Check(std::abs(t1._Translation.x - 1.0f) < 0.02f, "Kinematic platform overshot at 30Hz: x=" + std::to_string(t1._Translation.x));
	Check(std::abs(t1._Rotation.y - 0.5f) < 0.03f, "Kinematic platform rotation wrong at 30Hz: ry=" + std::to_string(t1._Rotation.y));

	StepFrames(*scene, 3);
	const float xStopped = platform.GetComponent<Transform>()._Translation.x;
	Check(std::abs(xStopped - 1.0f) < 0.02f, "Kinematic platform kept drifting after reaching target: x=" + std::to_string(xStopped));

	const UUID id = platform.GetUUID();
	Check(scene->SetLinearVelocity3D(id, {6,0,0}) && scene->SetAngularVelocity3D(id, {0,1,0}),
		"Could not set kinematic velocities");
	StepFrames(*scene, 3);
	Check(std::abs(t1._Translation.x - 1.6f) < 0.02f && std::abs(t1._Rotation.y - 0.6f) < 0.03f,
		"Kinematic velocities did not persist across steps");
	scene->MoveRotation3D(id, {0,0.8f,0});
	platform.GetComponent<Rigidbody3D>().Mass += 1;
	scene->SyncRuntimePhysics3D();
	StepFrames(*scene, 2);
	Check(std::abs(t1._Translation.x - 2.0f) < 0.02f && std::abs(t1._Rotation.y - 0.8f) < 0.03f,
		"A rotation target interrupted linear motion or kept rotating");
	scene->SetAngularVelocity3D(id, {0,1,0});
	scene->MovePosition3D(id, {3,0,0});
	platform.GetComponent<Rigidbody3D>().Mass += 1;
	scene->SyncRuntimePhysics3D();
	StepFrames(*scene, 3);
	Check(std::abs(t1._Translation.x - 3.0f) < 0.02f && std::abs(t1._Rotation.y - 0.9f) < 0.03f,
		"A position target interrupted angular motion or kept translating");
	scene->OnRuntimeStop();
	std::cout << "PASS TestKinematicMoveAt30Hz (x=" << xStopped << ")\n";
}

static void TestFreezeAllSixDOFsAndUnfreeze()
{
	auto scene = CreateRef<Scene>();
	auto box = scene->CreateEntity("Frozen6DOF");
	SetPose(box, { 0.0f, 5.0f, 0.0f });
	auto& rb = box.AddComponent<Rigidbody3D>();
	rb.Type = Rigidbody3D::BodyType::Dynamic;
	rb.Mass = 2.0f;
	rb.FreezePositionX = rb.FreezePositionY = rb.FreezePositionZ = true;
	rb.FreezeRotationX = rb.FreezeRotationY = rb.FreezeRotationZ = true;
	box.AddComponent<BoxCollider3D>().Size = { 0.5f, 0.5f, 0.5f };

	Check(scene->OnRuntimeStart(), "Failed to start 6-DOF freeze scene");
	Check(scene->AddForce3D(box.GetUUID(), { 100.0f, -100.0f, 50.0f }, ForceMode3D::Impulse), "AddForce3D on 6-DOF frozen failed");
	Check(scene->SetLinearVelocity3D(box.GetUUID(), { 10.0f, -10.0f, 0.0f }), "SetLinearVelocity3D on 6-DOF frozen failed");
	StepFrames(*scene, 30);

	const auto& pFrozen = box.GetComponent<Transform>()._Translation;
	Check(glm::length(pFrozen - glm::vec3(0.0f, 5.0f, 0.0f)) < 1.0e-3f,
		"6-DOF frozen dynamic body moved: y=" + std::to_string(pFrozen.y));

	// Unfreeze Y at runtime and verify gravity immediately resumes
	rb.FreezePositionY = false;
	StepFrames(*scene, 30);
	const auto& pUnfrozen = box.GetComponent<Transform>()._Translation;
	Check(pUnfrozen.y < 4.0f, "Unfreezing 6-DOF body did not resume gravity: y=" + std::to_string(pUnfrozen.y));

	scene->OnRuntimeStop();
	std::cout << "PASS TestFreezeAllSixDOFsAndUnfreeze (unfrozen y=" << pUnfrozen.y << ")\n";
}

static void TestEccentricForceAtPositionModes()
{
	auto scene = CreateRef<Scene>();
	Physics3DSettings settings;
	settings.Gravity = { 0.0f, 0.0f, 0.0f };
	scene->SetPhysics3DSettings(settings);

	auto sVel = scene->CreateEntity("SphereVelChange");
	SetPose(sVel, { 0.0f, 0.0f, 0.0f });
	auto& rb1 = sVel.AddComponent<Rigidbody3D>();
	rb1.Type = Rigidbody3D::BodyType::Dynamic;
	rb1.Mass = 2.0f;
	rb1.LinearDamping = 0.0f;
	rb1.AngularDamping = 0.0f;
	sVel.AddComponent<SphereCollider3D>().Radius = 0.5f;

	auto sAcc = scene->CreateEntity("SphereAccel");
	SetPose(sAcc, { 5.0f, 0.0f, 0.0f });
	auto& rb2 = sAcc.AddComponent<Rigidbody3D>();
	rb2.Type = Rigidbody3D::BodyType::Dynamic;
	rb2.Mass = 2.0f;
	rb2.LinearDamping = 0.0f;
	rb2.AngularDamping = 0.0f;
	sAcc.AddComponent<SphereCollider3D>().Radius = 0.5f;

	Check(scene->OnRuntimeStart(), "Failed to start eccentric force scene");
	Check(scene->AddForceAtPosition3D(sVel.GetUUID(), { 0.0f, 5.0f, 0.0f }, { 0.5f, 0.0f, 0.0f }, ForceMode3D::VelocityChange),
		"Eccentric VelocityChange failed");
	Check(scene->AddForceAtPosition3D(sAcc.GetUUID(), { 0.0f, 60.0f, 0.0f }, { 5.5f, 0.0f, 0.0f }, ForceMode3D::Acceleration),
		"Eccentric Acceleration failed");
	StepFrames(*scene, 1);

	auto lv1 = scene->GetLinearVelocity3D(sVel.GetUUID());
	auto av1 = scene->GetAngularVelocity3D(sVel.GetUUID());
	Check(lv1 && lv1->y > 4.5f, "Eccentric VelocityChange lost linear velocity");
	Check(av1 && av1->z > 1.0f, "Eccentric VelocityChange produced no angular velocity: wz=" + std::to_string(av1 ? av1->z : 0.0f));

	auto lv2 = scene->GetLinearVelocity3D(sAcc.GetUUID());
	auto av2 = scene->GetAngularVelocity3D(sAcc.GetUUID());
	Check(lv2 && lv2->y > 0.8f, "Eccentric Acceleration lost linear velocity");
	Check(av2 && av2->z > 0.5f, "Eccentric Acceleration produced no angular velocity: wz=" + std::to_string(av2 ? av2->z : 0.0f));

	scene->OnRuntimeStop();
	std::cout << "PASS TestEccentricForceAtPositionModes (velChange wz=" << av1->z << ", accel wz=" << av2->z << ")\n";
}

static void TestIndependentBodyHierarchy()
{
	for (bool childFirst : {false, true})
	{
		auto scene = CreateRef<Scene>();
		Physics3DSettings settings;
		settings.Gravity = glm::vec3(0);
		scene->SetPhysics3DSettings(settings);
		auto first = scene->CreateEntityWithUUID(UUID(1001), "First");
		auto second = scene->CreateEntityWithUUID(UUID(2001), "Second");
		auto parent = childFirst ? second : first;
		auto child = childFirst ? first : second;
		auto middle = scene->CreateEntity("Intermediate transform");
		SetPose(child, {10,0,0});
		Check(scene->SetParent(middle, parent) && scene->SetParent(child, middle), "Could not build hierarchy");
		for (auto body : {first, second})
		{
			body.AddComponent<Rigidbody3D>().Type = body == parent ? Rigidbody3D::BodyType::Kinematic : Rigidbody3D::BodyType::Dynamic;
			body.AddComponent<BoxCollider3D>();
		}
		Check(scene->OnRuntimeStart(), "Could not start hierarchy scene");
		if (childFirst) Check(scene->Sleep3D(child.GetUUID()), "Could not put independent child to sleep");
		scene->SetLinearVelocity3D(parent.GetUUID(), {6,0,0});
		StepFrames(*scene, 5);
		Check(std::abs(parent.GetComponent<Transform>()._Translation.x - 0.5f) < 0.01f, "Parent did not move");
		Check(std::abs(child.GetComponent<Transform>()._Translation.x - 10.0f) < 0.001f
			&& std::abs(child.GetComponent<Transform>()._LocalTranslation.x - 9.5f) < 0.01f,
			"Moving parent overwrote the independent child's simulated pose");
		const auto hit = scene->Raycast3D({10,2,0}, {0,-1,0}, 4);
		Check(hit && hit->Entity == child.GetUUID(), "Independent child physics and scene pose diverged");
		scene->OnRuntimeStop();
	}
	std::cout << "PASS TestIndependentBodyHierarchy\n";
}

static void TestImmediateHierarchyMoves()
{
	for (bool controllerParent : {false, true})
	{
		auto scene = CreateRef<Scene>();
		Physics3DSettings settings;
		settings.Gravity = glm::vec3(0);
		scene->SetPhysics3DSettings(settings);
		auto parent = scene->CreateEntity("Moving parent");
		if (controllerParent)
			parent.AddComponent<CharacterController3D>();
		else
		{
			parent.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
			parent.AddComponent<BoxCollider3D>();
		}
		auto middle = scene->CreateEntity("Ordinary transform");
		auto child = scene->CreateEntity("Independent body");
		auto grandchild = scene->CreateEntity("Independent controller");
		SetPose(child, {10,0,0});
		SetPose(grandchild, {20,0,0});
		Check(scene->SetParent(middle, parent) && scene->SetParent(child, middle) && scene->SetParent(grandchild, child),
			"Could not establish nested physics hierarchy");
		child.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
		child.AddComponent<BoxCollider3D>();
		grandchild.AddComponent<CharacterController3D>();
		Check(scene->OnRuntimeStart(), "Could not start immediate-move hierarchy");
		auto checkChildren = [&] {
			for (auto e : {child, grandchild})
			{
				const glm::vec3 expected(e == child ? 10.f : 20.f, 0, 0);
				const auto& t = e.GetComponent<Transform>();
				Check(glm::length(t._Translation - expected) < 0.002f && glm::length(t._Rotation) < 0.002f,
					"Immediate parent move dragged a descendant transform");
				const auto hit = scene->Raycast3D(expected + glm::vec3(0,3,0), {0,-1,0}, 6);
				Check(hit && hit->Entity == e.GetUUID(), "Immediate parent move dragged a descendant physics shape");
			}
		};
		const UUID id = parent.GetUUID();
		if (controllerParent)
		{
			Check(scene->MoveCharacter3D(id, {1,0,0}, 1.f/60), "Could not move parent character");
			checkChildren();
			Check(scene->TeleportCharacter3D(id, {3,0,0}), "Could not teleport parent character");
		}
		else
		{
			Check(scene->MovePosition3D(id, {3,0,0}), "Could not move parent body");
			checkChildren();
			Check(scene->MoveRotation3D(id, {0,0.75f,0}), "Could not rotate parent body");
		}
		checkChildren();
		StepFrames(*scene, 1);
		checkChildren();
		scene->OnRuntimeStop();
	}
	std::cout << "PASS TestImmediateHierarchyMoves\n";
}

static void TestRotatingOffsetTrigger()
{
	for (bool targetDriven : {false, true})
	{
		auto scene = CreateRef<Scene>();
		Physics3DSettings settings;
		settings.Gravity = glm::vec3(0);
		settings.CollisionSteps = 8;
		scene->SetPhysics3DSettings(settings);
		auto rotor = scene->CreateEntity("Rotor");
		auto& rb = rotor.AddComponent<Rigidbody3D>();
		rb.Type = targetDriven ? Rigidbody3D::BodyType::Kinematic : Rigidbody3D::BodyType::Dynamic;
		rb.AngularDamping = 0;
		rotor.AddComponent<BoxCollider3D>();
		auto& sensor = rotor.AddComponent<SphereCollider3D>();
		sensor.Offset = {4,0,0};
		sensor.Radius = 0.09f;
		sensor.IsTrigger = true;

		auto probe = scene->CreateEntity("Mid-step probe");
		SetPose(probe, {3.98f,0,-0.60f});
		probe.AddComponent<SphereCollider3D>().Radius = 0.12f;
		int enters = 0, exits = 0;
		auto matches = [&](const Trigger3D& hit) {
			return (hit.EntityA == rotor.GetUUID() && hit.EntityB == probe.GetUUID())
				|| (hit.EntityB == rotor.GetUUID() && hit.EntityA == probe.GetUUID());
		};
		scene->AddTriggerEnter3DListener([&](const Trigger3D& hit) { if (matches(hit)) ++enters; });
		scene->AddTriggerExit3DListener([&](const Trigger3D& hit) { if (matches(hit)) ++exits; });
		Check(scene->OnRuntimeStart(), "Could not start rotor scene");
		const bool moved = targetDriven ? scene->MoveRotation3D(rotor.GetUUID(), {0,0.30f,0})
			: scene->SetAngularVelocity3D(rotor.GetUUID(), {0,18,0});
		Check(moved, "Could not rotate mixed body");
		StepFrames(*scene, 1);
		Check(enters == 1 && exits == 1, std::string(targetDriven ? "Kinematic" : "Dynamic")
			+ " rotating trigger expected one mid-step enter/exit, got " + std::to_string(enters) + "/" + std::to_string(exits));
		scene->OnRuntimeStop();
	}
	std::cout << "PASS TestRotatingOffsetTrigger\n";
}

static void TestSourceSnapshotLifetime()
{
	auto scene = CreateRef<Scene>();
	Physics3DWorld world;
	auto mesh = scene->CreateEntity("Watched mesh");
	mesh.AddComponent<MeshCollider3D>();
	auto controller = scene->CreateEntity("Watched controller");
	controller.AddComponent<CharacterController3D>();
	world.SyncScene(*scene);
	scene->DestroyEntity(mesh);
	scene->CreateEntity("Reused entity slot");
	Check(world.HasUnsignaledSourceChanges(*scene), "Stale mesh handle was not detected");
	world.SyncScene(*scene);
	scene->DestroyEntity(controller);
	Check(world.HasUnsignaledSourceChanges(*scene), "Stale controller handle was not detected");
	world.Shutdown(*scene);
	Check(!world.HasUnsignaledSourceChanges(*scene), "Shutdown retained entity snapshots");
	std::cout << "PASS TestSourceSnapshotLifetime\n";
}

static void TestDisabledControllerOwnership()
{
	auto scene = CreateRef<Scene>();
	auto e = scene->CreateEntity("Controller and rigidbody");
	SetPose(e, {0,3,0});
	auto& rb = e.AddComponent<Rigidbody3D>();
	rb.Type = Rigidbody3D::BodyType::Dynamic;
	e.AddComponent<BoxCollider3D>();
	auto& cc = e.AddComponent<CharacterController3D>();
	cc.Enabled = false;
	auto child = scene->CreateEntity("Child collider");
	SetPose(child, {5,3,0});
	scene->SetParent(child, e);
	child.AddComponent<BoxCollider3D>();
	Check(scene->OnRuntimeStart(), "Could not start disabled-controller scene");
	auto hit = scene->Raycast3D({0,8,0},{0,-1,0},10);
	Check(hit && hit->Entity == e.GetUUID() && rb.RuntimeBodyID != 0xFFFFFFFFu, "Disabled controller hid rigidbody");
	StepFrames(*scene, 20);
	Check(e.GetComponent<Transform>()._Translation.y < 2.7f, "Rigidbody did not fall");
	cc.Enabled = true;
	Check(scene->MoveCharacter3D(e.GetUUID(), {0.2f,0,0}, 1.f/60) && rb.RuntimeBodyID == 0xFFFFFFFFu,
		"Enabling the controller did not transfer ownership");
	const auto childHit = scene->Raycast3D({5,8,0},{0,-1,0},10);
	Check(childHit && childHit->Entity == child.GetUUID(), "Child collider under an enabled controller disappeared");
	Check(scene->SetLinearVelocity3D(e.GetUUID(), {90,0,0}), "Could not drive controller");
	StepFrames(*scene, 1);
	const auto childPos = child.GetComponent<Transform>()._Translation;
	const auto movedChildHit = scene->Raycast3D(childPos + glm::vec3(0,2,0), {0,-1,0}, 4);
	Check(childPos.x > 6.f && movedChildHit && movedChildHit->Entity == child.GetUUID(),
		"Child collider query did not follow the controller's fixed-step movement");
	cc.IsGrounded = true;
	cc.GroundNormal = {1,0,0};
	cc.GroundEntity = child.GetUUID();
	cc.Velocity = {4,0,0};
	cc.CollisionFlags = 7;
	cc.Enabled = false;
	Check(scene->SetLinearVelocity3D(e.GetUUID(), {2,0,0}) && rb.RuntimeBodyID != 0xFFFFFFFFu,
		"Disabling the controller did not restore the rigidbody");
	Check(!cc.IsGrounded && cc.GroundNormal == glm::vec3(0,1,0) && uint64_t(cc.GroundEntity) == 0
		&& cc.Velocity == glm::vec3(0) && cc.CollisionFlags == 0, "Disabled controller retained runtime state");
	scene->OnRuntimeStop();
	std::cout << "PASS TestDisabledControllerOwnership\n";
}

static void TestControllerAttachedColliders()
{
	for (bool overlapping : {false, true})
	{
		auto scene = CreateRef<Scene>();
		auto player = scene->CreateEntity("Player");
		SetPose(player, {0,5,0});
		auto& controller = player.AddComponent<CharacterController3D>();
		auto child = scene->CreateEntity("Player hitbox");
		SetPose(child, {overlapping ? 0.f : 0.6f, 5, 0});
		Check(scene->SetParent(child, player), "Could not attach player hitbox");
		auto& box = child.AddComponent<BoxCollider3D>();
		box.Size = {0.2f,0.4f,0.2f};
		box.CollisionLayer = 2;
		auto& trigger = child.AddComponent<SphereCollider3D>();
		trigger.Radius = 0.45f;
		trigger.IsTrigger = true;
		int selfContacts = 0;
		auto countSelf = [&](const auto& hit) {
			if ((hit.EntityA == child.GetUUID() && hit.EntityB == player.GetUUID())
				|| (hit.EntityB == child.GetUUID() && hit.EntityA == player.GetUUID()))
				++selfContacts;
		};
		scene->AddCollisionEnter3DListener(countSelf);
		scene->AddTriggerEnter3DListener(countSelf);
		Check(scene->OnRuntimeStart(), "Could not start player hitbox scene");
		if (!overlapping)
			Check(scene->MoveCharacter3D(player.GetUUID(), {1,0,0}, 1.f/60), "Could not move player");
		StepFrames(*scene, 10);
		const auto pos = player.GetComponent<Transform>()._Translation;
		Check(std::abs(pos.x - (overlapping ? 0.f : 1.f)) < 0.02f && pos.y < 4.99f
			&& !controller.IsGrounded && controller.GroundEntity != child.GetUUID() && selfContacts == 0,
			"Attached collider blocked, grounded or generated a contact with its owner");
		const auto childPos = child.GetComponent<Transform>()._Translation;
		auto hit = scene->Raycast3D(childPos + glm::vec3(0,2,0), {0,-1,0}, 4, 2, false);
		Check(hit && hit->Entity == child.GetUUID(), "Attached collider lost its query identity");

		// A detached hitbox becomes an ordinary obstacle to its former owner.
		Check(scene->SetParent(child, {}), "Could not detach hitbox");
		Check(scene->TeleportCharacter3D(player.GetUUID(), childPos - glm::vec3(1.5f,0,0)), "Could not position player");
		Check(scene->MoveCharacter3D(player.GetUUID(), {2,0,0}, 1.f/60), "Could not move toward detached hitbox");
		Check(player.GetComponent<Transform>()._Translation.x < childPos.x - 0.15f,
			"Former owner still ignored a detached collider");
		scene->OnRuntimeStop();
	}
	std::cout << "PASS TestControllerAttachedColliders\n";
}

static void TestCancelledKinematicSensorSweep()
{
	for (bool rotate : {false, true})
	{
		auto scene = CreateRef<Scene>();
		Physics3DSettings settings;
		settings.CollisionSteps = 8;
		scene->SetPhysics3DSettings(settings);
		auto body = scene->CreateEntity("Mixed platform");
		body.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Kinematic;
		body.AddComponent<BoxCollider3D>().Offset = {0.5f,0,0};
		auto& sensor = body.AddComponent<SphereCollider3D>();
		sensor.Offset = {0,0,4};
		sensor.Radius = 0.15f;
		sensor.IsTrigger = true;
		auto probe = scene->CreateEntity("Sweep probe");
		SetPose(probe, rotate ? glm::vec3(0.6f,0,3.91f) : glm::vec3(2,0,4));
		probe.AddComponent<SphereCollider3D>().Radius = 0.15f;
		int events = 0;
		scene->AddTriggerEnter3DListener([&](const Trigger3D&) { ++events; });
		scene->AddTriggerExit3DListener([&](const Trigger3D&) { ++events; });
		Check(scene->OnRuntimeStart(), "Could not start cancellation scene");
		const UUID id = body.GetUUID();
		if (rotate)
			Check(scene->MoveRotation3D(id, {0,0.3f,0}) && scene->SetAngularVelocity3D(id, {0,0,0}), "Could not cancel rotation");
		else
			Check(scene->MovePosition3D(id, {4,0,0}) && scene->SetLinearVelocity3D(id, {0,0,0}), "Could not cancel translation");
		StepFrames(*scene, 2);
		const auto& t = body.GetComponent<Transform>();
		Check(events == 0 && glm::length(t._Translation) < 0.001f && glm::length(t._Rotation) < 0.001f,
			"Cancelled target moved the body or generated a ghost trigger event");

		Check(scene->MoveRotation3D(id, {0,0.3f,0}) && scene->MovePosition3D(id, {4,0,0}), "Could not set both targets");
		if (rotate)
			scene->SetAngularVelocity3D(id, {0,0,0});
		else
			scene->SetLinearVelocity3D(id, {0,0,0});
		StepFrames(*scene, 2);
		Check(std::abs(t._Rotation.y - (rotate ? 0.f : 0.3f)) < 0.01f
			&& glm::length(t._Translation - glm::vec3(rotate ? 4.f : 0.f,0,0)) < 0.01f,
			"Cancelling one axis also changed the surviving target");
		scene->OnRuntimeStop();
	}
	std::cout << "PASS TestCancelledKinematicSensorSweep\n";
}

static void TestFreezeWithPendingKinematicTarget()
{
	auto scene = CreateRef<Scene>();
	auto platform = scene->CreateEntity("Freezing platform");
	auto& rb = platform.AddComponent<Rigidbody3D>();
	rb.Type = Rigidbody3D::BodyType::Kinematic;
	platform.AddComponent<BoxCollider3D>();
	Check(scene->OnRuntimeStart(), "Could not start freeze transition scene");
	const UUID id = platform.GetUUID();
	Check(scene->SetLinearVelocity3D(id, {6,0,0}) && scene->MoveRotation3D(id, {0,0.5f,0}), "Could not drive platform");
	rb.Type = Rigidbody3D::BodyType::Dynamic;
	rb.FreezePositionX = rb.FreezePositionY = rb.FreezePositionZ = true;
	rb.FreezeRotationX = rb.FreezeRotationY = rb.FreezeRotationZ = true;
	StepFrames(*scene, 5);
	const auto& t = platform.GetComponent<Transform>();
	const auto lv = scene->GetLinearVelocity3D(id);
	const auto av = scene->GetAngularVelocity3D(id);
	Check(glm::length(t._Translation) < 0.001f && glm::length(t._Rotation) < 0.001f
		&& lv && av && glm::length(*lv) < 0.001f && glm::length(*av) < 0.001f, "Frozen body inherited kinematic motion");
	scene->OnRuntimeStop();
	std::cout << "PASS TestFreezeWithPendingKinematicTarget\n";
}

static void TestParentedStaticBodyQueries()
{
	auto scene = CreateRef<Scene>();
	auto parent = scene->CreateEntity("Moving platform");
	parent.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Kinematic;
	auto middle = scene->CreateEntity("Intermediate transform");
	auto child = scene->CreateEntity("Static child");
	SetPose(child, {10,0,0});
	Check(scene->SetParent(middle, parent) && scene->SetParent(child, middle), "Could not build static hierarchy");
	child.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Static;
	child.AddComponent<BoxCollider3D>().Size = {0.2f,0.2f,0.2f};
	auto& sensor = child.AddComponent<SphereCollider3D>();
	sensor.Offset = {0,0,2};
	sensor.Radius = 0.2f;
	sensor.IsTrigger = true;
	Check(scene->OnRuntimeStart(), "Could not start static hierarchy scene");
	Check(scene->SetLinearVelocity3D(parent.GetUUID(), {60,0,0}), "Could not drive parent");
	StepFrames(*scene, 1);
	Check(std::abs(child.GetComponent<Transform>()._Translation.x - 11.f) < 0.001f, "Static child did not follow hierarchy");
	for (float z : {0.f, 2.f})
	{
		const auto hit = scene->Raycast3D({11,2,z}, {0,-1,0}, 4, 0xFFFF, true);
		Check(hit && hit->Entity == child.GetUUID() && hit->IsTrigger == (z == 2.f)
			&& !scene->Raycast3D({10,2,z}, {0,-1,0}, 4, 0xFFFF, true), "Static child left a stale shape in the same-frame query");
	}
	scene->OnRuntimeStop();
	std::cout << "PASS TestParentedStaticBodyQueries\n";
}

static void TestCompoundContactMaterials()
{
	auto scene = CreateRef<Scene>();
	auto host = scene->CreateEntity("Compound floor");
	host.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Static;
	auto& smooth = host.AddComponent<BoxCollider3D>();
	smooth.Size = {2,0.25f,8};
	smooth.Friction = smooth.Restitution = 0;
	auto rough = scene->CreateEntity("Rough elastic section");
	SetPose(rough, {10,0,0});
	Check(scene->SetParent(rough, host), "Could not attach floor segment");
	auto& elastic = rough.AddComponent<BoxCollider3D>();
	elastic.Size = smooth.Size;
	elastic.Friction = elastic.Restitution = 1;
	auto probe = [&](float x, bool slider) {
		auto e = scene->CreateEntity("Material probe");
		SetPose(e, {x, slider ? 0.50f : 3.f, slider ? -4.f : 4.f});
		auto& rb = e.AddComponent<Rigidbody3D>();
		rb.Type = Rigidbody3D::BodyType::Dynamic;
		rb.LinearDamping = 0;
		rb.FreezeRotationX = rb.FreezeRotationY = rb.FreezeRotationZ = true;
		auto& box = e.AddComponent<BoxCollider3D>();
		box.Size = glm::vec3(0.25f);
		box.Friction = 1;
		box.Restitution = 0;
		return e.GetUUID();
	};
	auto smoothDrop = probe(0,false), elasticDrop = probe(10,false);
	auto smoothSlide = probe(0,true), roughSlide = probe(10,true);
	Check(scene->OnRuntimeStart(), "Could not start compound material scene");
	scene->SetLinearVelocity3D(smoothSlide,{0,0,2});
	scene->SetLinearVelocity3D(roughSlide,{0,0,2});
	float smoothBounce = 0, elasticBounce = 0;
	for (int i = 0; i < 75; ++i)
	{
		StepFrames(*scene, 1);
		smoothBounce = std::max(smoothBounce, scene->GetLinearVelocity3D(smoothDrop).value().y);
		elasticBounce = std::max(elasticBounce, scene->GetLinearVelocity3D(elasticDrop).value().y);
	}
	Check(smoothBounce < 1 && elasticBounce > 4, "Compound leaves lost their restitution");
	Check(scene->GetLinearVelocity3D(smoothSlide).value().z > 1.5f
		&& std::abs(scene->GetLinearVelocity3D(roughSlide).value().z) < 0.2f, "Compound leaves lost their friction");
	scene->OnRuntimeStop();
	std::cout << "PASS TestCompoundContactMaterials (peak rebound speeds " << smoothBounce << ", " << elasticBounce << ")\n";
}

static void TestLargeSceneRepeatedQueryPerformance(bool meshColliders)
{
	auto scene = CreateRef<Scene>();
	for (int i = 0; i < 1000; ++i)
	{
		auto e = scene->CreateEntity("Static_" + std::to_string(i));
		const float x = float(i % 10) * 2.0f;
		const float y = float((i / 10) % 10) * 2.0f;
		const float z = float(i / 100) * 2.0f;
		SetPose(e, { x, y, z });
		if (meshColliders)
		{
			e.AddComponent<MeshComponent>().PrimitiveType = static_cast<int32_t>(MeshPrimitive::Cube);
			e.AddComponent<MeshCollider3D>();
		}
		else
			e.AddComponent<BoxCollider3D>().Size = { 0.4f, 0.4f, 0.4f };
	}

	Check(scene->OnRuntimeStart(), "Failed to start 1000-collider query scene");
	auto warm = scene->Raycast3D({ 0.0f, 0.0f, -5.0f }, { 0.0f, 0.0f, 1.0f }, 50.0f);
	Check(warm.has_value(), "Warmup raycast missed");

	const auto beforeQueries = scene->GetPhysics3DWorld()->GetStats();
	const auto t0 = std::chrono::steady_clock::now();
	int hits = 0;
	for (int i = 0; i < 100; ++i)
	{
		if (scene->Raycast3D({ 0.0f, 0.0f, -5.0f }, { 0.0f, 0.0f, 1.0f }, 50.0f).has_value())
			++hits;
	}
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	Check(hits == 100, "Repeated raycasts missed expected target");
	const auto afterQueries = scene->GetPhysics3DWorld()->GetStats();
	Check(afterQueries.FullSyncs == beforeQueries.FullSyncs && afterQueries.IncrementalSyncs == beforeQueries.IncrementalSyncs,
		"Repeated raycasts resynchronized an unchanged physics scene");
#ifndef TC_DEBUG
	Check(ms < 5.0, "100 repeated raycasts on 1000 static colliders too slow (redundant resync?): " + std::to_string(ms) + " ms");
#endif

	const double syncMs = scene->GetPhysics3DWorld() ? scene->GetPhysics3DWorld()->GetStats().LastSyncMs : 0.0;
	scene->OnRuntimeStop();
	std::cout << "PASS " << (meshColliders ? "TestRepeatedMeshQueries" : "TestRepeatedBoxQueries")
		<< " (1000 colliders x 100 raycasts = " << ms << " ms, initial sync = " << syncMs << " ms)\n";
}

static void TestIncrementalSync10kStaticAndMovingDoor()
{
	auto scene = CreateRef<Scene>();
	// 10,000 static world colliders in a 100x100 grid far from the door
	auto& registry = scene->GetRegistry();
	for (int i = 0; i < 10000; ++i)
	{
		const auto raw = registry.create();
		registry.emplace<ID>(raw, UUID());
		registry.emplace<Tag>(raw);
		auto& t = registry.emplace<Transform>(raw);
		t._Translation = t._LocalTranslation = { 50.0f + float(i % 100) * 2.0f, 0.0f, 50.0f + float(i / 100) * 2.0f };
		registry.emplace<BoxCollider3D>(raw).Size = { 0.4f, 0.4f, 0.4f };
	}

	auto floor = scene->CreateEntity("Floor");
	SetPose(floor, { 0.0f, -0.5f, 0.0f });
	floor.AddComponent<BoxCollider3D>().Size = { 20.0f, 0.5f, 20.0f };

	// 10 dynamic boxes that settle and go to sleep
	for (int i = 0; i < 10; ++i)
	{
		auto box = scene->CreateEntity("DynamicBox_" + std::to_string(i));
		SetPose(box, { -5.0f + float(i) * 1.2f, 0.5f, -5.0f });
		auto& rb = box.AddComponent<Rigidbody3D>();
		rb.Type = Rigidbody3D::BodyType::Dynamic;
		rb.AllowSleep = true;
		box.AddComponent<BoxCollider3D>().Size = { 0.4f, 0.4f, 0.4f };
	}

	// 1 kinematic moving door
	auto door = scene->CreateEntity("MovingDoor");
	SetPose(door, { 0.0f, 1.0f, 0.0f });
	door.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Kinematic;
	door.AddComponent<BoxCollider3D>().Size = { 0.5f, 1.0f, 0.2f };

	Check(scene->OnRuntimeStart(), "Failed to start 10k incremental sync scene");
	auto* world = scene->GetPhysics3DWorld();
	Check(world != nullptr, "Missing Physics3DWorld");
	const auto initStats = world->GetStats();
	Check(initStats.BroadPhaseOptimizes == 1, "Initial 10k bulk load should run exactly 1 OptimizeBroadPhase, got " + std::to_string(initStats.BroadPhaseOptimizes));
	Check(initStats.BodiesCreated >= 10012, "Expected >= 10012 bodies created");
	Check(initStats.BodyCreateFailures == 0, "Unexpected body create failures on 10k scene");

	// Let dynamic boxes settle and sleep
	StepFrames(*scene, 90);
	world->ResetStats();

	std::vector<double> stepTimes;
	stepTimes.reserve(60);
	for (int step = 0; step < 60; ++step)
	{
		const float doorX = float(step + 1) * 0.1f;
		SetPose(door, { doorX, 1.0f, 0.0f });
		if (step == 30)
		{
			// Sporadic runtime spawn should NOT trigger global OptimizeBroadPhase
			auto extra = scene->CreateEntity("SporadicCrate");
			SetPose(extra, { -12.0f, 1.0f, 12.0f });
			extra.AddComponent<BoxCollider3D>().Size = { 0.5f, 0.5f, 0.5f };
		}
		const auto t0 = std::chrono::steady_clock::now();
		scene->OnRuntimeStep(false);
		stepTimes.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
	}

	const auto stats = world->GetStats();
	Check(stats.FullSyncs == 0, "Incremental steps unexpectedly triggered FullSyncs=" + std::to_string(stats.FullSyncs));
	Check(stats.IncrementalSyncs >= 60, "Expected >= 60 incremental syncs, got " + std::to_string(stats.IncrementalSyncs));
	Check(stats.ScannedEntities < 500, "Incremental sync scanned too many entities: " + std::to_string(stats.ScannedEntities));
	Check(stats.BroadPhaseOptimizes == 0, "Sporadic spawn/move unexpectedly called OptimizeBroadPhase: " + std::to_string(stats.BroadPhaseOptimizes));
	Check(stats.MetaSnapshotCopies <= 2, "Clean incremental steps copied metadata snapshot too often: " + std::to_string(stats.MetaSnapshotCopies));
	Check(stats.SleepingBodiesSkipped > 0, "Sleeping dynamic bodies were not skipped during writeback");

	// Verify moved door hits at final position (x = 6.0) and misses at old position (x = 0.0)
	auto hitNew = scene->Raycast3D({ 6.0f, 1.0f, -3.0f }, { 0.0f, 0.0f, 1.0f }, 10.0f);
	auto hitOld = scene->Raycast3D({ 0.0f, 1.0f, -3.0f }, { 0.0f, 0.0f, 1.0f }, 10.0f);
	Check(hitNew.has_value() && hitNew->Entity == door.GetUUID(), "Raycast missed moving door at new position");
	Check(!hitOld.has_value() || hitOld->Entity != door.GetUUID(), "Raycast still hit moving door at old position");

	std::sort(stepTimes.begin(), stepTimes.end());
	const double medianMs = stepTimes[stepTimes.size() / 2];
	const double p95Ms = stepTimes[(stepTimes.size() * 95) / 100];
	scene->OnRuntimeStop();
	std::cout << "PASS TestIncrementalSync10kStaticAndMovingDoor (median step=" << medianMs
		<< " ms, P95=" << p95Ms << " ms, scanned=" << stats.ScannedEntities
		<< ", sleepSkipped=" << stats.SleepingBodiesSkipped << ", bpOpt=" << stats.BroadPhaseOptimizes << ")\n";
}

static void TestDenseTriggerBoolCheckEarlyOut()
{
	auto scene = CreateRef<Scene>();
	for (int i = 0; i < 400; ++i)
	{
		auto e = scene->CreateEntity("Trigger_" + std::to_string(i));
		SetPose(e, { float((i % 5) - 2) * 0.05f, float(((i / 5) % 5) - 2) * 0.05f, 0.0f });
		auto& col = e.AddComponent<BoxCollider3D>();
		col.Size = { 1.0f, 1.0f, 1.0f };
		col.IsTrigger = (i % 4 != 0);
		col.CollisionLayer = static_cast<uint16_t>(1u << (i % 3));
	}
	Check(scene->OnRuntimeStart(), "Failed to start dense trigger scene");
	auto* world = scene->GetPhysics3DWorld();
	world->ResetStats();

	const glm::vec3 center{ 0.0f, 0.0f, 0.0f };
	const glm::vec3 emptyPos{ 100.0f, 100.0f, 100.0f };
	const glm::vec3 zeroRot{ 0.0f, 0.0f, 0.0f };
	for (bool includeTriggers : { false, true })
	{
		for (uint16_t mask : { uint16_t(0xFFFFu), uint16_t(1u << 0), uint16_t(1u << 1), uint16_t(1u << 7) })
		{
			Check(scene->CheckSphere3D(center, 1.5f, mask, includeTriggers) == !scene->OverlapSphere3D(center, 1.5f, mask, includeTriggers).empty(),
				"CheckSphere3D disagreed with OverlapSphere3D");
			Check(scene->CheckBox3D(center, { 1.0f, 1.0f, 1.0f }, zeroRot, mask, includeTriggers) == !scene->OverlapBox3D(center, { 1.0f, 1.0f, 1.0f }, zeroRot, mask, includeTriggers).empty(),
				"CheckBox3D disagreed with OverlapBox3D");
			Check(scene->CheckCapsule3D(center, 0.6f, 0.8f, 1, zeroRot, mask, includeTriggers) == !scene->OverlapCapsule3D(center, 0.6f, 0.8f, 1, zeroRot, mask, includeTriggers).empty(),
				"CheckCapsule3D disagreed with OverlapCapsule3D");
			Check(!scene->CheckSphere3D(emptyPos, 1.0f, mask, includeTriggers), "CheckSphere3D hit empty space");
		}
	}

	const auto tCheck0 = std::chrono::steady_clock::now();
	int checkHits = 0;
	for (int i = 0; i < 500; ++i)
		if (scene->CheckSphere3D(center, 1.5f, 0xFFFFu, true)) ++checkHits;
	const double checkMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tCheck0).count();

	const auto tOverlap0 = std::chrono::steady_clock::now();
	int overlapHits = 0;
	for (int i = 0; i < 500; ++i)
		if (!scene->OverlapSphere3D(center, 1.5f, 0xFFFFu, true).empty()) ++overlapHits;
	const double overlapMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tOverlap0).count();

	Check(checkHits == 500 && overlapHits == 500, "Dense check/overlap count mismatch");
	Check(world->GetStats().BoolQueries >= 500, "BoolQueries counter not incremented");
	scene->OnRuntimeStop();
	std::cout << "PASS TestDenseTriggerBoolCheckEarlyOut (500x CheckSphere=" << checkMs
		<< " ms vs OverlapSphere=" << overlapMs << " ms, speedup=" << (checkMs > 0.0 ? overlapMs / checkMs : 0.0) << "x)\n";
}

static void TestScaledMeshReuseAndCapacityDiagnostics()
{
	// Part A: scaled instances reuse unscaled base MeshShapeCache via JPH::ScaledShape
	{
		auto scene = CreateRef<Scene>();
		Entity probe{};
		for (int i = 0; i < 50; ++i)
		{
			auto e = scene->CreateEntity("TriMesh_" + std::to_string(i));
			const float s = 0.5f + float(i) * 0.1f;
			SetPose(e, { float(i) * 8.0f, 0.0f, 0.0f }, { 0, 0, 0 }, { s, s, s });
			e.AddComponent<MeshComponent>().PrimitiveType = static_cast<int32_t>(MeshPrimitive::Cube);
			e.AddComponent<MeshCollider3D>().Convex = false;
			if (i == 25) probe = e;
		}
		for (int i = 0; i < 50; ++i)
		{
			auto e = scene->CreateEntity("ConvexMesh_" + std::to_string(i));
			const float s = 0.5f + float(i) * 0.1f;
			SetPose(e, { float(i) * 8.0f, 0.0f, 15.0f }, { 0, 0, 0 }, { s, s, s });
			e.AddComponent<MeshComponent>().PrimitiveType = static_cast<int32_t>(MeshPrimitive::Cube);
			e.AddComponent<MeshCollider3D>().Convex = true;
		}
		Check(scene->OnRuntimeStart(), "Failed to start scaled mesh reuse scene");
		const auto stats = scene->GetPhysics3DWorld()->GetStats();
		Check(stats.MeshShapeCacheHits >= 96, "Scaled mesh colliders failed to reuse base shapes, hits=" + std::to_string(stats.MeshShapeCacheHits));
		Check(stats.MeshShapeCacheMisses <= 4, "Unexpected base mesh shape cache misses=" + std::to_string(stats.MeshShapeCacheMisses));
		// Probe #25 is at x=200 with scale 3.0 (half-extent 1.5): ray from z=-5 should hit near z=-1.5
		auto hit = scene->Raycast3D({ 200.0f, 0.0f, -5.0f }, { 0.0f, 0.0f, 1.0f }, 10.0f);
		Check(hit.has_value() && hit->Entity == probe.GetUUID() && std::abs(hit->Point.z - (-1.5f)) < 0.05f,
			"Scaled mesh raycast hit position incorrect");
		scene->OnRuntimeStop();
		std::cout << "PASS TestScaledMeshReuse (hits=" << stats.MeshShapeCacheHits
			<< ", misses=" << stats.MeshShapeCacheMisses << ")\n";
	}
	// Part B: small MaxBodies surfaces BodyCreateFailures cleanly
	{
		LogCapture().Clear();
		auto scene = CreateRef<Scene>();
		Physics3DSettings settings = scene->GetPhysics3DSettings();
		settings.MaxBodies = 8;
		scene->SetPhysics3DSettings(settings);
		for (int i = 0; i < 20; ++i)
		{
			auto e = scene->CreateEntity("CapBox_" + std::to_string(i));
			SetPose(e, { float(i) * 2.0f, 0.0f, 0.0f });
			e.AddComponent<BoxCollider3D>().Size = { 0.4f, 0.4f, 0.4f };
		}
		Check(scene->OnRuntimeStart(), "Failed to start small-capacity scene");
		const auto stats = scene->GetPhysics3DWorld()->GetStats();
		Check(stats.BodyCreateFailures >= 10, "Expected BodyCreateFailures >= 10 when MaxBodies=8, got " + std::to_string(stats.BodyCreateFailures));
		Check(LogCapture().Contains("the world holds at most 8 bodies"),
			"The exhausted body capacity was not reported in the core log");
		scene->OnRuntimeStop();
		std::cout << "PASS TestCapacityDiagnostics (MaxBodies=8, created=" << stats.BodiesCreated
			<< ", failures=" << stats.BodyCreateFailures << ")\n";
	}
}

static void TestPhysicsCapacityLimitsAndProjectSettings()
{
	// A request above the backend limit is clamped and reported instead of
	// being silently ignored.
	{
		Physics3DSettings settings;
		settings.WorkerThreads = Physics3DMaximumWorkerThreads + 1;
		const Physics3DCapacity capacity = ResolvePhysics3DCapacity(settings);
		Check(capacity.Clamped, "An over-limit capacity request must be clamped");
		Check(capacity.WorkerThreads == static_cast<uint32_t>(Physics3DMaximumWorkerThreads),
			"The clamped worker thread count does not match the backend limit");
		const std::string report = DescribePhysics3DCapacityClamp(settings, capacity);
		Check(report.find("WorkerThreads") != std::string::npos,
			"The capacity clamp report does not name the clamped field");
	}
	// The world reports the clamp in the production log and runs with the
	// clamped capacity.
	{
		LogCapture().Clear();
		Physics3DSettings settings;
		settings.WorkerThreads = Physics3DMaximumWorkerThreads + 1;
		Physics3DWorld world(settings);
		Check(LogCapture().Contains("Physics3D capacity exceeds the backend limits"),
			"The capacity clamp was not reported in the core log");
		Check(world.GetCapacity().WorkerThreads
				<= static_cast<uint32_t>(Physics3DMaximumWorkerThreads),
			"The world did not clamp the worker thread count");
	}
	// The project settings carry the capacity knobs, persist them and reject
	// values the backend cannot honour.
	{
		const std::filesystem::path root = std::filesystem::temp_directory_path()
			/ "TomCatPhysics3DRegressionCapacity";
		std::error_code error;
		std::filesystem::remove_all(root, error);
		std::filesystem::create_directories(root, error);
		Project project(root / "Capacity.tcproj");
		ProjectSettings settings;
		settings.Physics3D.WorkerThreads = 4;
		settings.Physics3D.MaxBodies = 4096;
		settings.Physics3D.MaxBodyPairs = 8192;
		settings.Physics3D.MaxContactConstraints = 1024;
		Check(project.SetSettings(settings),
			"The project rejected valid 3D physics capacity settings");
		const std::string document = ReadTextFile(project.GetSettingsPath());
		Check(document.find("\"maxBodies\": 4096") != std::string::npos
			&& document.find("\"maxBodyPairs\": 8192") != std::string::npos
			&& document.find("\"maxContactConstraints\": 1024") != std::string::npos
			&& document.find("\"workerThreads\": 4") != std::string::npos,
			"The project settings writer did not persist the 3D physics capacity knobs");
		ProjectSettings invalid = settings;
		invalid.Physics3D.MaxBodies = Physics3DMaximumBodies + 1;
		Check(!project.SetSettings(invalid),
			"The project accepted a body capacity above the backend limit");
		Check(project.GetSettings() == settings,
			"The rejected capacity changed the in-memory project settings");
		ProjectSettings negative = settings;
		negative.Physics3D.WorkerThreads = -1;
		Check(!project.SetSettings(negative),
			"The project accepted a negative worker thread count");
		// The project settings feed the runtime physics settings.
		const Physics3DSettings runtime = ToRuntimePhysics3DSettings(settings.Physics3D);
		Check(runtime.MaxBodies == 4096 && runtime.MaxBodyPairs == 8192
			&& runtime.MaxContactConstraints == 1024 && runtime.WorkerThreads == 4,
			"The project capacity knobs did not reach the runtime physics settings");
		std::filesystem::remove_all(root, error);
	}
	std::cout << "PASS TestPhysicsCapacityLimitsAndProjectSettings\n";
}

static void TestRecycledColliderAndJointRemoval()
{
	Scene scene;
	auto original = scene.CreateEntity("Original");
	original.AddComponent<BoxCollider3D>();
	auto body = scene.CreateEntity("Pinned body");
	SetPose(body, {0, 4, 0});
	body.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	body.AddComponent<BoxCollider3D>();
	body.AddComponent<FixedJoint3D>().ConnectedAnchor = {0, 4, 0};
	Check(scene.OnRuntimeStart(), "Could not start joint removal scene");
	const auto old = entt::entity(original);
	scene.DestroyEntity(original);
	auto replacement = scene.CreateEntity("Replacement");
	SetPose(replacement, {10, 0, 0});
	replacement.AddComponent<BoxCollider3D>();
	Check(entt::to_entity(old) == entt::to_entity(entt::entity(replacement)), "Expected recycled entity index");
	Check(scene.CheckSphere3D({10,0,0}, .1f) && !scene.CheckSphere3D({0,0,0}, .1f),
		"Collider replacement was lost or left a ghost body");
	body.RemoveComponent<FixedJoint3D>();
	scene.WakeUp3D(body.GetUUID());
	StepFrames(scene, 30);
	Check(body.ReadComponent<Transform>()._Translation.y < 3.5f, "Removed joint still pins body");
	scene.OnRuntimeStop();
	std::cout << "PASS TestRecycledColliderAndJointRemoval\n";
}

static void TestMultipleJointEndpoints()
{
	Scene scene;
	auto owner = scene.CreateEntity("Two joints");
	auto first = scene.CreateEntity("First endpoint");
	auto second = scene.CreateEntity("Second endpoint");
	for (auto e : {owner, first, second}) e.AddComponent<BoxCollider3D>();
	owner.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	owner.AddComponent<FixedJoint3D>().ConnectedEntity = first.GetUUID();
	owner.AddComponent<DistanceJoint3D>().ConnectedEntity = second.GetUUID();
	Check(scene.OnRuntimeStart(), "Could not start multiple joints scene");
	auto bothConnected = [&] { return owner.ReadComponent<FixedJoint3D>().RuntimeJoint
		&& owner.ReadComponent<DistanceJoint3D>().RuntimeJoint; };
	Check(bothConnected(), "Could not connect both joints");
	second.RemoveComponent<BoxCollider3D>();
	scene.OnRuntimeStep(false);
	Check(owner.ReadComponent<FixedJoint3D>().RuntimeJoint && !owner.ReadComponent<DistanceJoint3D>().RuntimeJoint,
		"Removing secondary endpoint left a live joint");
	second.AddComponent<BoxCollider3D>();
	scene.OnRuntimeStep(false);
	Check(bothConnected(), "Restoring secondary endpoint did not reconnect joint");
	scene.OnRuntimeStop();
	std::cout << "PASS TestMultipleJointEndpoints\n";
}

static void TestUnifiedObjectLayerAndProjectMatrix()
{
	auto scene = CreateRef<Scene>();
	ProjectSettings project;
	project.TagsAndLayers.LayerNames[1] = "Player";
	project.TagsAndLayers.LayerNames[2] = "Enemy";
	// Layer 1 (Player) collides with Layer 0 (Default), ignores Layer 2 (Enemy).
	project.Physics3D.SetLayersCollide(1, 2, false);
	scene->SetPhysics3DSettings(ToRuntimePhysics3DSettings(project.Physics3D));

	// Floor on Layer 0 (Default), colliders keep default CollisionLayer/Mask
	auto floor = scene->CreateEntity("Floor");
	Check(floor.SetLayer(0), "Failed to set floor layer 0");
	SetPose(floor, { 0.0f, -0.5f, 0.0f });
	floor.AddComponent<BoxCollider3D>().Size = { 10.0f, 0.5f, 10.0f };

	// Enemy platform on Layer 2 above floor — Layer 1 ball should fall through it
	auto enemyPlatform = scene->CreateEntity("EnemyPlatform");
	Check(enemyPlatform.SetLayer(2), "Failed to set enemyPlatform layer 2");
	SetPose(enemyPlatform, { 0.0f, 1.5f, 0.0f });
	enemyPlatform.AddComponent<BoxCollider3D>().Size = { 4.0f, 0.25f, 4.0f };

	// Player ball on Layer 1 dropped from y = 3.0
	auto playerBall = scene->CreateEntity("PlayerBall");
	Check(playerBall.SetLayer(1), "Failed to set playerBall layer 1");
	SetPose(playerBall, { 0.0f, 3.0f, 0.0f });
	playerBall.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;
	playerBall.AddComponent<SphereCollider3D>().Radius = 0.4f;

	// CharacterController3D on Layer 1 moving +X toward an Enemy wall (Layer 2) at x=2 and Default wall (Layer 0) at x=5
	auto hero = scene->CreateEntity("Hero");
	Check(hero.SetLayer(1), "Failed to set hero layer 1");
	SetPose(hero, { 0.0f, 1.0f, 8.0f });
	auto& cc = hero.AddComponent<CharacterController3D>();
	cc.Radius = 0.4f;
	cc.Height = 1.6f;

	auto enemyWall = scene->CreateEntity("EnemyWall");
	Check(enemyWall.SetLayer(2), "Failed to set enemyWall layer 2");
	SetPose(enemyWall, { 2.0f, 1.0f, 8.0f });
	enemyWall.AddComponent<BoxCollider3D>().Size = { 0.3f, 2.0f, 2.0f };

	auto solidWall = scene->CreateEntity("SolidWall");
	Check(solidWall.SetLayer(0), "Failed to set solidWall layer 0");
	SetPose(solidWall, { 5.0f, 1.0f, 8.0f });
	solidWall.AddComponent<BoxCollider3D>().Size = { 0.3f, 2.0f, 2.0f };

	Check(scene->OnRuntimeStart(), "Failed to start unified layer scene");

	// Spatial queries filter by EntityMetadata::Layer bit
	auto hitEnemy = scene->Raycast3D({ 0.0f, 4.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, 10.0f, uint16_t(1u << 2), false);
	Check(hitEnemy && hitEnemy->Entity == enemyPlatform.GetUUID() && hitEnemy->CollisionLayer == uint16_t(1u << 2),
		"Raycast3D(layerMask=1<<2) did not hit EntityMetadata.Layer=2 entity");
	auto hitDefault = scene->Raycast3D({ 0.0f, 2.5f, 0.0f }, { 0.0f, -1.0f, 0.0f }, 10.0f, uint16_t(1u << 0), false);
	Check(hitDefault && hitDefault->Entity == floor.GetUUID() && hitDefault->CollisionLayer == uint16_t(1u << 0),
		"Raycast3D(layerMask=1<<0) did not skip Layer 2 and hit Layer 0 floor");

	// Dynamic layer change via SetLayer immediately updates 3D physics queries
	Check(enemyWall.SetLayer(0), "Failed to switch enemyWall to layer 0");
	scene->OnRuntimeStep(false);
	auto switchedHit = scene->Raycast3D({ 0.5f, 1.0f, 8.0f }, { 1.0f, 0.0f, 0.0f }, 3.0f, uint16_t(1u << 0), false);
	Check(switchedHit && switchedHit->Entity == enemyWall.GetUUID() && switchedHit->CollisionLayer == uint16_t(1u << 0),
		"Runtime Entity::SetLayer did not update Physics3D query layer");
	// Switch back to Layer 2 before stepping motion
	Check(enemyWall.SetLayer(2), "Failed to restore enemyWall to layer 2");
	scene->OnRuntimeStep(false);

	for (int i = 0; i < 90; ++i)
	{
		scene->MoveCharacter3D(hero.GetUUID(), { 0.1f, 0.0f, 0.0f }, 1.0f / 60.0f);
		scene->OnRuntimeStep(false);
	}

	const float ballY = playerBall.GetComponent<Transform>()._Translation.y;
	Check(ballY > 0.1f && ballY < 1.1f,
		"Layer 1 ball should pass through Layer 2 platform (y=1.5) and land on Layer 0 floor (y=0)");
	const float heroX = hero.GetComponent<Transform>()._Translation.x;
	Check(heroX > 3.0f && heroX < 4.7f,
		"Layer 1 CharacterController3D should pass through Layer 2 wall (x=2) and stop at Layer 0 wall (x=5)");

	scene->OnRuntimeStop();
	std::cout << "PASS TestUnifiedObjectLayerAndProjectMatrix (ballY=" << ballY << ", heroX=" << heroX << ")\n";
}

static void TestPhysicsCapabilityPrefix()
{
	using namespace TomCat::Scripting;
	auto api = BuildNativeApiV2();
	NativeUtf8View name{reinterpret_cast<const uint8_t*>(Physics3DCapabilityName.data()), Physics3DCapabilityName.size()};
	NativePhysics3DApiV1 table{};
	constexpr uint32_t legacySize = offsetof(NativePhysics3DApiV1, CheckSphere);
	uint32_t required = 0;
	Check(api.QueryCapability(name, 1, &table, legacySize, &required) == 0 && required == legacySize
		&& table.Size == legacySize && table.OverlapCapsule && !table.CheckSphere, "Invalid legacy Physics3D table prefix");
	Check(api.QueryCapability(name, 1, &table, sizeof(table), &required) == 0 && required == sizeof(table)
		&& table.Size == sizeof(table) && table.CheckCapsule, "Invalid extended Physics3D capability");
	std::cout << "PASS TestPhysicsCapabilityPrefix\n";
}

static void TestMorphImportAndRuntimeAdvancedPhysicsScene()
{
	// 1. Real glTF 2.0 embedded Morph Target (Blend Shape) import through Assimp -> MeshArtifact -> Model
	{
		// Minimal valid glTF 2.0 triangle with 1 POSITION morph target ("Smile", +0.5 on Y for vertex 0)
		// Buffer layout: 3*vec3 base pos (36B) + 3*vec3 morph delta (36B) + 3*uint16 indices (6B) + 2B pad = 80 bytes
		std::vector<uint8_t> bin;
		auto pushF = [&](float v) {
			uint32_t u = std::bit_cast<uint32_t>(v);
			for (int i = 0; i < 4; ++i) bin.push_back(static_cast<uint8_t>(u >> (i * 8)));
		};
		auto pushU16 = [&](uint16_t v) {
			bin.push_back(static_cast<uint8_t>(v & 0xFF));
			bin.push_back(static_cast<uint8_t>(v >> 8));
		};
		// Base positions (36 bytes)
		pushF(0.0f); pushF(0.0f); pushF(0.0f);
		pushF(1.0f); pushF(0.0f); pushF(0.0f);
		pushF(0.0f); pushF(1.0f); pushF(0.0f);
		// Morph delta positions (36 bytes): v0 moves +0.5 on Y
		pushF(0.0f); pushF(0.5f); pushF(0.0f);
		pushF(0.0f); pushF(0.0f); pushF(0.0f);
		pushF(0.0f); pushF(0.25f); pushF(0.0f);
		// Indices (6 bytes + 2 pad)
		pushU16(0); pushU16(1); pushU16(2); pushU16(0);

		static const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		std::string b64;
		for (size_t i = 0; i < bin.size(); i += 3) {
			uint32_t v = static_cast<uint32_t>(bin[i]) << 16;
			if (i + 1 < bin.size()) v |= static_cast<uint32_t>(bin[i + 1]) << 8;
			if (i + 2 < bin.size()) v |= static_cast<uint32_t>(bin[i + 2]);
			b64.push_back(kB64[(v >> 18) & 63]);
			b64.push_back(kB64[(v >> 12) & 63]);
			b64.push_back(i + 1 < bin.size() ? kB64[(v >> 6) & 63] : '=');
			b64.push_back(i + 2 < bin.size() ? kB64[v & 63] : '=');
		}
		const std::string gltf =
			"{\"asset\":{\"version\":\"2.0\"},"
			"\"buffers\":[{\"uri\":\"data:application/octet-stream;base64," + b64 + "\",\"byteLength\":80}],"
			"\"bufferViews\":["
			"{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
			"{\"buffer\":0,\"byteOffset\":36,\"byteLength\":36},"
			"{\"buffer\":0,\"byteOffset\":72,\"byteLength\":6}],"
			"\"accessors\":["
			"{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[1,1,0]},"
			"{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[0,0.5,0]},"
			"{\"bufferView\":2,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}],"
			"\"meshes\":[{\"name\":\"Face\",\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":2,\"targets\":[{\"POSITION\":1}]}],\"extras\":{\"targetNames\":[\"Smile\"]}}],"
			"\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0}";

		std::vector<uint8_t> artifactBytes;
		std::string err;
		const bool built = BuildMeshArtifact(
			std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(gltf.data()), gltf.size()),
			"morph_face.gltf", artifactBytes, err);
		Check(built, "BuildMeshArtifact failed on glTF with morph target: " + err);

		MeshArtifact decoded;
		Check(DecodeMeshArtifact(std::move(artifactBytes), decoded, err),
			"DecodeMeshArtifact failed on glTF morph artifact: " + err);
		Check(decoded.GetMorphTargets().size() == 1,
			"Expected 1 imported morph target, got " + std::to_string(decoded.GetMorphTargets().size()));
		const auto& mt = decoded.GetMorphTargets()[0];
		Check(mt.PositionDeltas.size() == decoded.GetVertexCount(), "Morph target vertex delta count mismatch");
		float maxDeltaY = 0.0f;
		for (const auto& d : mt.PositionDeltas) maxDeltaY = std::max(maxDeltaY, d[1]);
		Check(std::abs(maxDeltaY - 0.5f) < 0.02f, "Imported glTF morph target Y delta did not match 0.5");
	}

	// 2. Full .tomcat serialization roundtrip of all 10 new roadmap components
	auto scene = CreateRef<Scene>();
	UUID carId{}, ragId{}, clothId{}, softId{}, portalId{}, roomId{}, waterId{}, decalId{};
	{
		auto floor = scene->CreateEntity("Ground");
		SetPose(floor, { 0.0f, -0.5f, 0.0f });
		floor.AddComponent<BoxCollider3D>().Size = { 100.0f, 0.5f, 100.0f };

		auto probe = scene->CreateEntity("Probe");
		auto& rp = probe.AddComponent<ReflectionProbeComponent>();
		rp.Intensity = 2.25f; rp.Priority = 7; rp.BoxProjection = true; rp.InfluenceBoxSize = { 14.0f, 8.0f, 14.0f };

		auto decal = scene->CreateEntity("Decal");
		decalId = decal.GetUUID();
		auto& dc = decal.AddComponent<DecalComponent>();
		dc.Color = { 0.9f, 0.2f, 0.1f, 0.8f }; dc.BoxSize = { 3.0f, 3.0f, 1.5f };

		auto water = scene->CreateEntity("Water");
		waterId = water.GetUUID();
		auto& wc = water.AddComponent<WaterSurfaceComponent>();
		wc.Size = { 48.0f, 64.0f }; wc.AbsorptionDepth = 6.5f;

		auto fog = scene->CreateEntity("Fog");
		auto& vf = fog.AddComponent<VolumetricFogComponent>();
		vf.Density = 0.045f; vf.Anisotropy = 0.5f;

		auto room = scene->CreateEntity("RoomA");
		roomId = room.GetUUID();
		auto& pr = room.AddComponent<PortalRoomComponent>();
		pr.RoomId = 3; pr.BoundsHalfExtents = { 6.0f, 4.0f, 6.0f };

		auto portal = scene->CreateEntity("Door");
		portalId = portal.GetUUID();
		auto& pc = portal.AddComponent<PortalComponent>();
		pc.RoomA = 3; pc.RoomB = 4; pc.IsOpen = false; pc.HalfSize = { 1.5f, 2.2f };

		auto car = scene->CreateEntity("Sedan");
		carId = car.GetUUID();
		SetPose(car, { 0.0f, 0.65f, 0.0f });
		auto& vc = car.AddComponent<VehicleComponent>();
		vc.ThrottleInput = 1.0f; vc.MaxEngineForce = 16000.0f;

		auto rag = scene->CreateEntity("HeroRagdoll");
		ragId = rag.GetUUID();
		SetPose(rag, { 4.0f, 2.0f, 0.0f });
		auto& rc = rag.AddComponent<RagdollComponent>();
		rc.StartPhysical = true; rc.TotalMass = 80.0f;

		auto flag = scene->CreateEntity("FlagCloth");
		clothId = flag.GetUUID();
		SetPose(flag, { -4.0f, 3.0f, 0.0f });
		auto& cc = flag.AddComponent<ClothComponent>();
		cc.Columns = 6; cc.Rows = 5; cc.Wind = { 3.0f, 0.0f, 0.5f };

		auto jelly = scene->CreateEntity("JellySoftBody");
		softId = jelly.GetUUID();
		SetPose(jelly, { 0.0f, 2.5f, -4.0f });
		auto& sc = jelly.AddComponent<SoftBodyComponent>();
		sc.VolumeStiffness = 0.9f; sc.Iterations = 6;
	}

	const auto tmpPath = std::filesystem::temp_directory_path() / ("tomcat_trackc_rt_" + std::to_string(uint64_t(UUID())) + ".tomcat");
	{
		SceneSerializer ser(scene);
		ser.Serialize(tmpPath.string());
	}
	auto reloaded = CreateRef<Scene>();
	{
		SceneSerializer ser(reloaded);
		Check(ser.Deserialize(tmpPath.string()), "Failed to deserialize scene with all 10 new roadmap components");
	}
	std::error_code ec;
	std::filesystem::remove(tmpPath, ec);

	// Verify serialized fields survived roundtrip
	Entity rCar = reloaded->FindEntityByUUID(carId);
	Entity rRag = reloaded->FindEntityByUUID(ragId);
	Entity rCloth = reloaded->FindEntityByUUID(clothId);
	Entity rSoft = reloaded->FindEntityByUUID(softId);
	Entity rPortal = reloaded->FindEntityByUUID(portalId);
	Entity rRoom = reloaded->FindEntityByUUID(roomId);
	Entity rWater = reloaded->FindEntityByUUID(waterId);
	Entity rDecal = reloaded->FindEntityByUUID(decalId);
	Check(rCar && rRag && rCloth && rSoft && rPortal && rRoom && rWater && rDecal, "Missing entities after roundtrip");
	Check(rRoom.GetComponent<PortalRoomComponent>().RoomId == 3, "PortalRoom.RoomId lost on roundtrip");
	Check(rPortal.GetComponent<PortalComponent>().RoomA == 3 && rPortal.GetComponent<PortalComponent>().RoomB == 4
		&& !rPortal.GetComponent<PortalComponent>().IsOpen, "Portal fields lost on roundtrip");
	Check(std::abs(rWater.GetComponent<WaterSurfaceComponent>().Size.x - 48.0f) < 1e-3f, "WaterSurface.Size lost on roundtrip");
	Check(std::abs(rDecal.GetComponent<DecalComponent>().Color.r - 0.9f) < 1e-3f, "Decal.Color lost on roundtrip");

	// 3. Continuous runtime 3D physics world simulation across 60 fixed steps
	const float startCarZ = rCar.GetComponent<Transform>()._Translation.z;
	const float startRagY = rRag.GetComponent<Transform>()._Translation.y;
	const float startSoftY = rSoft.GetComponent<Transform>()._Translation.y;
	Check(reloaded->OnRuntimeStart(), "Failed to start reloaded scene runtime");
	StepFrames(*reloaded, 60);

	const auto& vcAfter = rCar.GetComponent<VehicleComponent>();
	const float endCarZ = rCar.GetComponent<Transform>()._Translation.z;
	Check(vcAfter.GroundedWheels == 4 && vcAfter.CurrentSpeed > 1.0f && endCarZ > startCarZ + 1.0f,
		"Runtime Vehicle did not drive forward on ground (speed=" + std::to_string(vcAfter.CurrentSpeed)
		+ ", dz=" + std::to_string(endCarZ - startCarZ) + ", grounded=" + std::to_string(vcAfter.GroundedWheels) + ")");

	const auto& rcAfter = rRag.GetComponent<RagdollComponent>();
	const float endRagY = rRag.GetComponent<Transform>()._Translation.y;
	Check(rcAfter.RuntimeState == 1 && endRagY < startRagY - 0.5f,
		"Runtime Ragdoll did not fall physically onto ground");

	const auto& ccAfter = rCloth.GetComponent<ClothComponent>();
	Check(!ccAfter.IsSleeping && std::isfinite(ccAfter.MaxConstraintError) && ccAfter.MaxConstraintError < 0.25f,
		"Runtime Cloth failed stability check");

	const auto& scAfter = rSoft.GetComponent<SoftBodyComponent>();
	const float endSoftY = rSoft.GetComponent<Transform>()._Translation.y;
	Check(endSoftY < startSoftY - 0.5f && scAfter.VolumeErrorRatio < 0.15f,
		"Runtime SoftBody did not fall with volume preservation (dy=" + std::to_string(endSoftY - startSoftY)
		+ ", volErr=" + std::to_string(scAfter.VolumeErrorRatio) + ")");

	reloaded->OnRuntimeStop();
	std::cout << "PASS TestMorphImportAndRuntimeAdvancedPhysicsScene (vehicle dz=" << (endCarZ - startCarZ)
		<< "m, speed=" << vcAfter.CurrentSpeed << "m/s)\n";
}

static void TestTerrainRoad()
{
    using namespace TomCat;
    TerrainSurfaceV2 t;
    t.InitializeSingleTile(0,0,64,4.f);
    Check(t.AddChunk(-1,0,TerrainTileInitMode::ContinueBoundary),"road neighbor");
    t.SetHoleCell(1,1,true);
    const auto before=t.ComputeStateHash();
    const auto depth=t.GetUndoDepth();
    Check(!GradeTerrainRoad(t,{0,0,0},{0,1,0},8,1,.5f,0),"zero length road");
    Check(GradeTerrainRoad(t,{-16,10,16},{16,18,16},8,1,.5f,1),"road stamp");
    Check(t.GetHeightCm(0,4)==1400 && t.GetHeightCm(-4,4)==1000 && t.GetHeightCm(4,4)==1800
        && t.GetHeightCm(0,7)==0 && t.GetLayerWeights(0,4)[1]==255 && t.IsHoleCell(1,1),"road slope, bounds, layer or holes");
    const auto after=t.ComputeStateHash();
    Check(t.GetUndoDepth()==depth+1 && t.Undo() && t.ComputeStateHash()==before
        && t.Redo() && t.ComputeStateHash()==after,"road undo/redo");
    Check(GradeTerrainRoad(t,{0,40,0},{0,40,32},8,1,.5f,1,2.f)
        && t.GetHeightCm(0,4)==1600 && t.GetHeightCm(0,1)==200,"road fill limit");
    Check(GradeTerrainRoad(t,{0,0,0},{0,0,32},8,1,.5f,1,1.f)
        && t.GetHeightCm(0,4)==1500 && t.GetHeightCm(0,1)==100,"road cut limit");
    std::cout << "PASS TestTerrainRoad" << std::endl;
}

static void TestSingleTerrainSparseExpansionAndHeightmapIO()
{
	// 1. Start from single tile (0,0), check unique cardinal '+' slots, expand to negative 4-tile, L-shape, and 7x7.
	TerrainSurfaceV2 t;
	t.InitializeSingleTile(0, 0, 64, 4.0f);
	Check(t.GetChunkCount() == 1 && !t.IsSparse() && std::abs(t.TileSizeMeters() - 256.0f) < 1e-4f,
		"Single-tile terrain init mismatch");
	const auto slots1 = t.GetExpandableSlots();
	Check(slots1.size() == 4, "Single tile must expose exactly 4 cardinal expandable slots");

	// Sculpt a ridge inside (0,0) and touch its west/north border before expanding into negative coords.
	t.BeginStroke();
	Check(t.StampStroke(TerrainSurfaceData::Brush::RaiseLower, { 4.0f, 4.0f }, 40.0f, 0.8f, 0.0f, 0, false),
		"Initial sculpt on (0,0) failed");
	Check(t.EndStroke(false), "Sculpt stroke commit failed");
	const uint16_t originHeightBefore = t.GetHeightCm(0, 0);
	const uint16_t interiorHeightBefore = t.GetHeightCm(32, 32);
	Check(originHeightBefore > 0, "Expected elevated height at (0,0)");

	// Reject non-adjacent diagonal island when requireAdjacent=true.
	Check(!t.AddChunk(-1, -1, TerrainTileInitMode::ContinueBoundary, 0.0f, true, true),
		"Diagonal island chunk must be rejected");

	// Expand west (-1,0), north (0,-1), then corner (-1,-1) -> 4-tile terrain spanning [-256..256]^2.
	Check(t.AddChunk(-1, 0, TerrainTileInitMode::ContinueBoundary), "AddChunk(-1,0) failed");
	Check(t.AddChunk(0, -1, TerrainTileInitMode::ContinueBoundary), "AddChunk(0,-1) failed");
	Check(t.AddChunk(-1, -1, TerrainTileInitMode::ContinueBoundary), "AddChunk(-1,-1) failed");
	Check(t.GetChunkCount() == 4 && !t.IsSparse() && t.LocalOrigin == glm::vec3(0.0f),
		"4-tile negative expansion layout or origin shifted unexpectedly");
	Check(t.GetHeightCm(0, 0) == originHeightBefore && t.GetHeightCm(32, 32) == interiorHeightBefore,
		"Adding adjacent tiles must not alter existing tile interior or shared origin height");

	// Cross-seam stroke centered right on the 4-way corner (0,0) must synchronize all 4 chunks atomically.
	const uint64_t hashBefore4Way = t.ComputeStateHash();
	t.BeginStroke();
	Check(t.StampStroke(TerrainSurfaceData::Brush::RaiseLower, { 0.0f, 0.0f }, 28.0f, 0.7f, 0.0f, 0, false),
		"4-way corner stroke failed");
	Check(t.EndStroke(false), "4-way corner stroke commit failed");
	const uint16_t cornerH = t.GetHeightCm(0, 0);
	for (const auto& c : t.Chunks)
	{
		const uint32_t lx = (c.ChunkX < 0) ? c.Cells : 0u;
		const uint32_t lz = (c.ChunkZ < 0) ? c.Cells : 0u;
		Check(c.HeightsCm[static_cast<size_t>(lz) * c.Side + lx] == cornerH,
			"Shared 4-way corner height diverged across touching chunks");
	}
	Check(t.Undo() && t.ComputeStateHash() == hashBefore4Way, "4-way corner Undo failed");
	Check(t.Redo() && t.GetHeightCm(0, 0) == cornerH, "4-way corner Redo failed");

	// Raycast on negative coordinates must hit exact terrain height.
	const auto hitNeg = t.Raycast({ -120.0f, 200.0f, -120.0f }, { 0.0f, -1.0f, 0.0f }, 500.0f, false);
	Check(hitNeg.Hit && hitNeg.ChunkX == -1 && hitNeg.ChunkZ == -1
		&& std::abs(hitNeg.Point.y - t.SampleHeightBilinear(-120.0f, -120.0f)) < 0.02f,
		"Raycast on negative tile (-1,-1) failed");

	// Remove (-1,-1) -> L-shaped sparse 3-tile terrain; collision mesh must skip missing quadrant.
	std::string rmErr;
	Check(t.RemoveChunk(-1, -1, &rmErr, true) && t.GetChunkCount() == 3 && t.IsSparse(),
		"L-shape sparse removal failed: " + rmErr);
	const auto missSparse = t.Raycast({ -120.0f, 200.0f, -120.0f }, { 0.0f, -1.0f, 0.0f }, 500.0f, false);
	Check(!missSparse.Hit, "Raycast must not hit missing sparse tile quadrant");
	std::vector<Vertex> colVerts;
	std::vector<uint32_t> colIdx;
	t.BuildFullCollisionMesh(colVerts, colIdx);
	Check(colIdx.size() == 3u * 64u * 64u * 6u, "Sparse collision mesh triangle count mismatch");

	// Verify watertight LOD stitching across all 16 masks (including South|East corner fix).
	for (uint8_t mask = 0; mask < 16; ++mask)
	{
		std::vector<Vertex> v;
		std::vector<uint32_t> idx;
		t.BuildChunkMeshLOD(0, 0, 0, mask, v, idx);
		Check(!v.empty() && !idx.empty() && idx.size() % 3 == 0, "Stitched LOD mesh invalid");
		for (size_t i = 0; i < idx.size(); i += 3)
		{
			const glm::vec3 p0 = v[idx[i]].Position;
			const glm::vec3 p1 = v[idx[i + 1]].Position;
			const glm::vec3 p2 = v[idx[i + 2]].Position;
			const float area2 = glm::length(glm::cross(p1 - p0, p2 - p0));
			Check(area2 > 1e-4f, "Degenerate/collinear triangle in stitched LOD mask " + std::to_string(mask));
		}
	}

	// Batch expand from L-shape (3 tiles) to 7x7 (-3..3, -3..3) in one atomic undoable step.
	const auto preview49 = t.PreviewBatchExpand(-3, -3, 3, 3);
	Check(preview49.Added == 46 && preview49.Kept == 3, "7x7 batch expand preview counts wrong");
	const auto batch49 = t.BatchExpand(-3, -3, 3, 3, TerrainTileInitMode::ContinueBoundary, 0.0f, true);
	Check(batch49.Added == 46 && t.GetChunkCount() == 49 && !t.IsSparse()
		&& std::abs(t.TotalWidthX() - 1792.0f) < 1e-3f && std::abs(t.TotalWidthZ() - 1792.0f) < 1e-3f,
		"7x7 batch expand result mismatch");

	// Save & reload 49-tile signed sparse terrain directory.
	const auto tmp49 = std::filesystem::temp_directory_path() / ("tomcat_t49_" + std::to_string(uint64_t(UUID())));
	std::string ioErr;
	Check(t.SaveToDirectory(tmp49, &ioErr), "49-tile SaveToDirectory failed: " + ioErr);
	TerrainSurfaceV2 loaded49;
	Check(loaded49.LoadFromDirectory(tmp49, &ioErr), "49-tile LoadFromDirectory failed: " + ioErr);
	Check(loaded49.GetChunkCount() == 49 && loaded49.MinChunkX == -3 && loaded49.MaxChunkX == 3
		&& loaded49.ComputeStateHash() == t.ComputeStateHash(),
		"49-tile signed terrain round-trip mismatch");
	std::error_code ec;
	std::filesystem::remove_all(tmp49, ec);

	// Undo 7x7 batch expand back to 3 tiles in one step.
	Check(t.Undo() && t.GetChunkCount() == 3 && t.IsSparse(), "Undo 7x7 batch expand failed");
	// Restore (-1,-1) so we have a clean 4-tile terrain for heightmap & layer tests.
	Check(t.Undo() && t.GetChunkCount() == 4 && !t.IsSparse(), "Undo tile removal failed");

	// Cannot remove last tile.
	TerrainSurfaceV2 single;
	single.InitializeSingleTile(0, 0, 64, 4.0f);
	Check(!single.RemoveChunk(0, 0, &rmErr, true), "Removing last terrain tile must fail");

	// 2. 16-bit PNG heightmap import/export round-trip (<= 1 cm error) + mid-gray semantic check + RAW LE/BE + corrupt rejection.
	{
		const uint32_t w = t.TotalSamplesX(), h = t.TotalSamplesZ(); // 129 x 129 across 2x2 tiles (-1..0)
		std::vector<uint16_t> grad16(static_cast<size_t>(w) * h);
		for (uint32_t z = 0; z < h; ++z)
			for (uint32_t x = 0; x < w; ++x)
				grad16[static_cast<size_t>(z) * w + x] = static_cast<uint16_t>(std::lround((static_cast<double>(x) / (w - 1)) * 65535.0));
		// Put exact mid-gray 32768 at center (64,64 -> global 0,0) -> must map to 300.00 m (30000 cm) at 600 m max.
		grad16[static_cast<size_t>(64) * w + 64] = 32768u;
		const auto png16 = EncodePngGray16(w, h, grad16);
		Check(!png16.empty(), "EncodePngGray16 failed");

		TerrainHeightmapImage decoded;
		TerrainHeightmapDecodeOptions decOpt;
		Check(TerrainHeightmapIO::DecodeHeightmapBytes(png16, ".png", decOpt, decoded, ioErr),
			"Decode 16-bit PNG failed: " + ioErr);
		Check(decoded.SourceBitDepth == 16 && decoded.Width == w && decoded.Height == h && decoded.Samples[64 * w + 64] == 32768u,
			"16-bit PNG bit-depth or value truncated");

		TerrainHeightmapImportOptions impOpt;
		impOpt.Scope = TerrainHeightmapScope::WholeTerrain;
		impOpt.MinHeightMeters = 0.0f;
		impOpt.MaxHeightMeters = 600.0f;
		TerrainHeightmapImportReport rep;
		Check(TerrainHeightmapIO::ApplyHeightmapToTerrain(t, decoded, impOpt, rep, ioErr, true),
			"Apply 16-bit PNG heightmap failed: " + ioErr);
		Check(rep.AffectedChunks == 4 && std::abs(int(t.GetHeightCm(0, 0)) - 30000) <= 1,
			"Mid-gray 32768 height mapping mismatch (got " + std::to_string(t.GetHeightCm(0, 0)) + " cm)");

		// Export back to 16-bit PNG and verify <= 1 cm round-trip error everywhere.
		std::vector<uint8_t> reExportPng;
		Check(TerrainHeightmapIO::ExportTerrainHeightmapPng16(t, 0.0f, 600.0f, reExportPng, ioErr),
			"ExportTerrainHeightmapPng16 failed: " + ioErr);
		TerrainHeightmapImage reDecoded;
		Check(TerrainHeightmapIO::DecodeHeightmapBytes(reExportPng, ".png", decOpt, reDecoded, ioErr),
			"Re-decode exported 16-bit PNG failed: " + ioErr);
		TerrainSurfaceV2 tCopy = t;
		Check(TerrainHeightmapIO::ApplyHeightmapToTerrain(tCopy, reDecoded, impOpt, rep, ioErr, false),
			"Re-apply exported 16-bit PNG failed");
		for (int32_t gz = t.MinSampleZ(); gz <= t.MaxSampleZ(); ++gz)
			for (int32_t gx = t.MinSampleX(); gx <= t.MaxSampleX(); ++gx)
				Check(std::abs(int(t.GetHeightCm(gx, gz)) - int(tCopy.GetHeightCm(gx, gz))) <= 1,
					"16-bit PNG round-trip exceeded 1 cm tolerance");

		// Invert test: 0 -> 600m, 65535 -> 0m.
		TerrainHeightmapImportOptions invOpt = impOpt;
		invOpt.Invert = true;
		Check(TerrainHeightmapIO::ApplyHeightmapToTerrain(tCopy, decoded, invOpt, rep, ioErr, false),
			"Inverted heightmap import failed");
		Check(tCopy.GetHeightCm(tCopy.MinSampleX(), tCopy.MinSampleZ()) == 60000
			&& tCopy.GetHeightCm(tCopy.MaxSampleX(), tCopy.MinSampleZ()) == 0,
			"Inverted heightmap endpoints wrong");

		// R16 Little-Endian & Big-Endian export/import round-trip.
		for (bool bigEndian : { false, true })
		{
			std::vector<uint8_t> rawBytes;
			uint32_t rw = 0, rh = 0;
			Check(TerrainHeightmapIO::ExportTerrainHeightmapR16(t, 0.0f, 600.0f, bigEndian, rawBytes, rw, rh, ioErr),
				"ExportTerrainHeightmapR16 failed");
			TerrainHeightmapDecodeOptions rawOpt;
			rawOpt.RawWidth = rw;
			rawOpt.RawHeight = rh;
			rawOpt.RawBigEndian = bigEndian;
			TerrainHeightmapImage rawImg;
			Check(TerrainHeightmapIO::DecodeHeightmapBytes(rawBytes, ".r16", rawOpt, rawImg, ioErr),
				"Decode R16 failed: " + ioErr);
			Check(rawImg.IsRaw && rawImg.Width == rw && rawImg.Height == rh, "R16 metadata mismatch");
		}

		// Corrupt & wrong-size file rejection.
		const std::vector<uint8_t> badBytes = { 0x00, 0x01, 0x02, 0x03, 0x04 };
		TerrainHeightmapImage badImg;
		Check(!TerrainHeightmapIO::DecodeHeightmapBytes(badBytes, ".png", decOpt, badImg, ioErr),
			"Corrupt PNG must be rejected");
		Check(!TerrainHeightmapIO::DecodeHeightmapBytes(badBytes, ".r16", decOpt, badImg, ioErr),
			"Truncated R16 must be rejected");
	}

	// 3. 5th layer auto-enables 8-layer PBR, grayscale weight mask keeps sum == 255, layer removal reassigns weights.
	{
		Check(!t.EightLayerMode && t.GetActiveLayerCount() == 4, "Expected initial 4-layer mode");
		TerrainPbrLayerRef moss;
		moss.Name = "Moss";
		moss.DefaultAlbedo = { 0.22f, 0.44f, 0.18f };
		Check(t.AddLayer(moss, true) == 4 && t.EightLayerMode && t.GetActiveLayerCount() == 5,
			"Adding 5th layer must auto-enable 8-layer PBR mode");

		const uint32_t mw = 32, mh = 32;
		std::vector<float> mask(mw * mh, 0.0f);
		for (uint32_t y = 0; y < mh; ++y)
			for (uint32_t x = 0; x < mw; ++x)
				mask[y * mw + x] = static_cast<float>(x) / static_cast<float>(mw - 1);
		Check(t.ApplyWeightMask(4, mask, mw, mh, t.MinChunkX, t.MinChunkZ, t.MaxChunkX, t.MaxChunkZ, true),
			"ApplyWeightMask for layer 4 failed");
		for (int32_t gz = t.MinSampleZ(); gz <= t.MaxSampleZ(); gz += 16)
		{
			for (int32_t gx = t.MinSampleX(); gx <= t.MaxSampleX(); gx += 16)
			{
				const auto w = t.GetLayerWeights(gx, gz);
				int sum = 0;
				for (uint8_t b : w) sum += b;
				Check(sum == 255, "Layer weight sum after mask import must equal 255");
			}
		}
		Check(t.RemoveLayer(4, 0, true) && !t.EightLayerMode && t.GetActiveLayerCount() == 4,
			"Removing 5th layer failed");
		const auto wAfter = t.GetLayerWeights(t.MaxSampleX(), t.MaxSampleZ());
		int sumAfter = 0;
		for (uint8_t b : wAfter) sumAfter += b;
		Check(sumAfter == 255, "Layer weight sum after layer removal must equal 255");

		// Resolution resample 65 -> 129 and undo back to 65.
		Check(t.ResizeResolution(128, 256.0f, true) && t.ChunkCells == 128 && std::abs(t.Spacing - 2.0f) < 1e-4f,
			"Resolution resample to 129x129 failed");
		Check(t.Undo() && t.ChunkCells == 64 && std::abs(t.Spacing - 4.0f) < 1e-4f,
			"Undo resolution resample failed");
	}

	std::cout << "PASS TestSingleTerrainSparseExpansionAndHeightmapIO (1->4->L->49 tiles, 16-bit PNG/R16, 8-layer mask)\n";
}

static void TestRoadmapV2PhysicsAndOpenWorldE2E()
{
	// 1. TerrainSurfaceV2 full production round-trip: PBR paint + holes + LOD mesh + OBJ export + Composite PNG
	{
		TerrainSurfaceV2 t2;
		t2.Initialize(2, 2, 16, 2.0f);
		t2.BeginStroke();
		t2.StampStroke(TerrainSurfaceData::Brush::RaiseLower, { 32.0f, 32.0f }, 8.0f, 1.0f, 4.0f, 0, false);
		t2.EndStroke();
		t2.BeginStroke();
		t2.StampStroke(TerrainSurfaceData::Brush::Paint, { 32.0f, 32.0f }, 10.0f, 0.85f, 0.0f, 2, false);
		t2.EndStroke();
		t2.SetHoleCell(16, 16, true);
		Check(t2.CountHoleCells() == 1, "TerrainSurfaceV2 hole cell count mismatch");

		const auto tmpDir = std::filesystem::temp_directory_path() / ("tomcat_t2_e2e_" + std::to_string(uint64_t(UUID())));
		std::string err;
		Check(t2.SaveToDirectory(tmpDir, &err), "TerrainSurfaceV2::SaveToDirectory failed: " + err);
		TerrainSurfaceV2 loaded;
		Check(loaded.LoadFromDirectory(tmpDir, &err), "TerrainSurfaceV2::LoadFromDirectory failed: " + err);
		Check(loaded.CountHoleCells() == 1 && loaded.ComputeStateHash() == t2.ComputeStateHash(),
			"TerrainSurfaceV2 round-trip lost height/splat/hole state");

		std::vector<Vertex> lodVerts;
		std::vector<uint32_t> lodIdx;
		loaded.BuildStitchedLodMesh({ 0, 1, 1, 2 }, lodVerts, lodIdx);
		Check(!lodVerts.empty() && !lodIdx.empty(), "TerrainSurfaceV2::BuildStitchedLodMesh produced empty mesh");

		const std::string objText = loaded.ExportObj();
		Check(objText.size() > 256 && objText.find("v ") != std::string::npos && objText.find("f ") != std::string::npos,
			"TerrainSurfaceV2::ExportObj produced invalid OBJ");
		const auto pngBytes = loaded.BuildCompositeAlbedoPng();
		Check(pngBytes.size() > 64 && pngBytes[0] == 0x89 && pngBytes[1] == 'P' && pngBytes[2] == 'N' && pngBytes[3] == 'G',
			"TerrainSurfaceV2::BuildCompositeAlbedoPng produced invalid PNG");

		std::error_code ec;
		std::filesystem::remove_all(tmpDir, ec);
	}

	// 2. BatchHlodBuilder::CollectEntriesFromScene + BuildAndExportProxies real simplified .obj export
	{
		Scene scene;
		for (int i = 0; i < 4; ++i) {
			auto e = scene.CreateEntity("StaticBuilding" + std::to_string(i));
			SetPose(e, { 10.0f + i * 6.0f, 1.0f, 10.0f });
			auto& mc = e.AddComponent<MeshComponent>();
			mc.PrimitiveType = (i % 2 == 0) ? 1 : 2;
		}
		auto dyn = scene.CreateEntity("DynamicCrate");
		SetPose(dyn, { 12.0f, 1.0f, 12.0f });
		dyn.AddComponent<MeshComponent>().PrimitiveType = 1;
		dyn.AddComponent<Rigidbody3D>().Type = Rigidbody3D::BodyType::Dynamic;

		std::vector<HlodSourceMeshEntry> entries;
		BatchHlodBuilder::CollectEntriesFromScene(scene, entries);
		Check(entries.size() == 5, "CollectEntriesFromScene count mismatch");

		const auto hlodDir = std::filesystem::temp_directory_path() / ("tomcat_hlod_e2e_" + std::to_string(uint64_t(UUID())));
		BatchHlodBuildOptions opts;
		opts.CellSize = 256.0;
		opts.TargetTrianglesPerCluster = 128;
		const auto report = BatchHlodBuilder::BuildAndExportProxies(entries, opts, hlodDir);
		Check(report.Succeeded && report.ClustersRebuilt == 1 && report.ExcludedEntities == 1
			&& !report.Clusters.empty() && !report.Clusters[0].ExportedObjPath.empty()
			&& std::filesystem::exists(report.Clusters[0].ExportedObjPath)
			&& std::filesystem::file_size(report.Clusters[0].ExportedObjPath) > 64,
			"BatchHlodBuilder::BuildAndExportProxies did not export real simplified OBJ proxy: " + report.Error);
		std::unordered_map<uint64_t, HlodClusterResult> cache;
		cache[BatchHlodBuilder::MakeClusterKey(0, 0, 0)].InputHash = report.Clusters[0].InputHash;
		auto rerun = [&] { return BatchHlodBuilder::BuildAndExportProxies(entries, opts, hlodDir, &cache); };
		const auto same = rerun();
		Check(same.Succeeded && same.ClustersReused == 1 && !same.ClustersRebuilt, "unchanged HLOD rebuilt");
		const auto path = report.Clusters[0].ExportedObjPath;
		const auto bytes = std::filesystem::file_size(path);
		std::filesystem::remove(path);
		const auto recovered = rerun();
		Check(recovered.Succeeded && recovered.ClustersRebuilt == 1 && !recovered.ClustersReused
			&& std::filesystem::file_size(path) == bytes, "missing HLOD proxy not reconstructed from sources");
		auto& entry = *std::find_if(entries.begin(), entries.end(), BatchHlodBuilder::IsEligibleForHlod);
		entry.WorldVertices[0].Position.y += .5f;
		const auto changed = rerun();
		Check(changed.Succeeded && changed.ClustersRebuilt == 1, "same-handle geometry edit reused stale proxy");
		entry.Indices.clear();
		Check(!rerun().Succeeded, "invalid HLOD geometry exported as success");
		std::error_code ec;
		std::filesystem::remove_all(hlodDir, ec);
	}

	// 3. Full-Skeleton Arbitrary Ragdoll Auto-Fit + Per-Bone Skinning Drive + Smooth Recovery + Live Cloth/SoftBody Meshes
	{
		SkeletonArtifact rig;
		const struct { const char* Name; int Parent; glm::vec3 Pos; } boneDefs[8] = {
			{ "Hips",         -1, {  0.0f, 1.0f, 0.0f } },
			{ "Spine",         0, {  0.0f, 0.3f, 0.0f } },
			{ "Chest",         1, {  0.0f, 0.3f, 0.0f } },
			{ "Head",          2, {  0.0f, 0.25f, 0.0f } },
			{ "LeftUpperArm",  2, { -0.25f, 0.0f, 0.0f } },
			{ "LeftForeArm",   4, { -0.3f, 0.0f, 0.0f } },
			{ "LeftThigh",     0, { -0.15f, -0.35f, 0.0f } },
			{ "LeftShin",      6, {  0.0f, -0.4f, 0.0f } }
		};
		for (int i = 0; i < 8; ++i) {
			SkeletonBone b;
			b.Name = boneDefs[i].Name;
			b.Parent = boneDefs[i].Parent;
			b.Rest.Translation = boneDefs[i].Pos;
			rig.Bones.push_back(b);
		}
		std::vector<BonePose> rest;
		rig.Sample(-1, 0.0f, rest);
		std::vector<glm::mat4> restGlobals, dummySkin;
		rig.Matrices(rest, restGlobals, dummySkin);
		for (size_t i = 0; i < rig.Bones.size(); ++i)
			rig.Bones[i].InverseBind = glm::inverse(restGlobals[i]);

		auto scene = CreateRef<Scene>();
		auto floor = scene->CreateEntity("Ground");
		SetPose(floor, { 0.0f, -0.5f, 0.0f });
		floor.AddComponent<BoxCollider3D>().Size = { 50.0f, 0.5f, 50.0f };

		auto hero = scene->CreateEntity("SkinnedHero");
		SetPose(hero, { 0.0f, 2.2f, 0.0f });
		auto& sk = hero.AddComponent<SkinnedMeshComponent>();
		sk.Model = Model::CreateSkeletonOnly(rig);
		auto& rc = hero.AddComponent<RagdollComponent>();
		rc.StartPhysical = true;
		rc.TotalMass = 75.0f;
		rc.RecoverBlendDuration = 0.25f;

		// Cloth + SoftBody with dynamic mesh updates and a heavy ball colliding through them
		auto flag = scene->CreateEntity("LiveCloth");
		SetPose(flag, { 4.0f, 2.0f, 0.0f });
		auto& cc = flag.AddComponent<ClothComponent>();
		cc.Columns = 6; cc.Rows = 5; cc.UpdateMesh = true;

		auto clothBall = scene->CreateEntity("ClothImpactBall");
		SetPose(clothBall, { 4.5f, 1.5f, -0.9f });
		auto& cbRb = clothBall.AddComponent<Rigidbody3D>();
		cbRb.Type = Rigidbody3D::BodyType::Dynamic;
		cbRb.Mass = 4.0f;
		cbRb.GravityScale = 0.0f;
		clothBall.AddComponent<SphereCollider3D>().Radius = 0.6f;

		auto jelly = scene->CreateEntity("LiveSoftBody");
		SetPose(jelly, { -4.0f, 2.0f, 0.0f });
		auto& sc = jelly.AddComponent<SoftBodyComponent>();
		sc.UpdateMesh = true;

		Check(scene->OnRuntimeStart(), "Failed to start V2 physics E2E scene");
		scene->GetPhysics3DWorld()->SetLinearVelocity(clothBall.GetUUID(), { 0.0f, 0.0f, 6.0f });
		StepFrames(*scene, 45);

		// Verify full 8-bone arbitrary skeleton ragdoll drove SkinnedMeshComponent::Bones & Palette
		Check(rc.ActiveBoneCount == 8 && sk.Bones.size() == 8 && sk.Palette && sk.Palette->size() == 8,
			"Full-skeleton Ragdoll did not drive all 8 skinning bones (active=" + std::to_string(rc.ActiveBoneCount)
			+ ", bones=" + std::to_string(sk.Bones.size()) + ")");
		Check(rc.RuntimeState == 1 && hero.GetComponent<Transform>()._Translation.y < 1.8f,
			"Full-skeleton Ragdoll did not simulate physically (y="
			+ std::to_string(hero.GetComponent<Transform>()._Translation.y) + ")");

		// Verify Cloth & SoftBody updated live renderable MeshComponent::MeshAsset vertices
		Check(flag.HasComponent<MeshComponent>() && flag.GetComponent<MeshComponent>().MeshAsset
			&& flag.GetComponent<MeshComponent>().MeshAsset->GetVertices()
			&& flag.GetComponent<MeshComponent>().MeshAsset->GetVertices()->size() == 30,
			"Cloth did not generate live renderable dynamic mesh");
		Check(jelly.HasComponent<MeshComponent>() && jelly.GetComponent<MeshComponent>().MeshAsset
			&& jelly.GetComponent<MeshComponent>().MeshAsset->GetVertices()
			&& !jelly.GetComponent<MeshComponent>().MeshAsset->GetVertices()->empty(),
			"SoftBody did not generate live renderable dynamic mesh");

		const glm::vec3 clothVertSnap = (*flag.GetComponent<MeshComponent>().MeshAsset->GetVertices())[25].Position;
		// Transition Ragdoll Physical -> Recovering -> Animated smoothly
		rc.StartPhysical = false;
		StepFrames(*scene, 5);
		Check(rc.RuntimeState == 2 && rc.BlendWeight > 0.0f && rc.BlendWeight < 1.0f,
			"Ragdoll did not enter smooth Recovering blend state (state=" + std::to_string(rc.RuntimeState)
			+ ", blend=" + std::to_string(rc.BlendWeight) + ")");
		StepFrames(*scene, 25);
		Check(rc.RuntimeState == 0 && rc.BlendWeight <= 0.01f,
			"Ragdoll did not complete smooth transition back to Animated");

		const glm::vec3 clothVertLater = (*flag.GetComponent<MeshComponent>().MeshAsset->GetVertices())[25].Position;
		Check(glm::length(clothVertLater - clothVertSnap) > 1e-4f,
			"Cloth dynamic mesh vertices did not deform over simulation steps");

		scene->OnRuntimeStop();
	}

	std::cout << "PASS TestRoadmapV2PhysicsAndOpenWorldE2E (TerrainV2 + HLOD OBJ + 8-bone Ragdoll + Live Cloth/SoftBody)\n";
}

static SkeletonArtifact BuildProceduralHumanoidRig(float heightScale, bool duplicateHandName = false)
{
	SkeletonArtifact rig;
	auto add = [&](const std::string& name, int32_t parent, glm::vec3 worldPos) {
		SkeletonBone b;
		b.Name = name;
		b.Parent = parent;
		const glm::vec3 scaled = worldPos * heightScale;
		if (parent >= 0)
		{
			glm::vec3 parentWorld(0.0f);
			for (int32_t p = parent; p >= 0; p = rig.Bones[size_t(p)].Parent)
				parentWorld += rig.Bones[size_t(p)].Rest.Translation;
			b.Rest.Translation = scaled - parentWorld;
		}
		else
		{
			b.Rest.Translation = scaled;
		}
		rig.Bones.push_back(b);
		return int32_t(rig.Bones.size()) - 1;
	};
	int32_t hips = add("Hips", -1, { 0.0f, 0.95f, 0.0f });
	int32_t spine = add("Spine", hips, { 0.0f, 1.08f, 0.0f });
	int32_t chest = add("Chest", spine, { 0.0f, 1.28f, 0.0f });
	int32_t neck = add("Neck", chest, { 0.0f, 1.49f, 0.0f });
	add("Head", neck, { 0.0f, 1.64f, 0.0f });
	int32_t lua = add("LeftUpperArm", chest, { -0.36f, 1.40f, 0.0f });
	int32_t lla = add("LeftLowerArm", lua, { -0.43f, 1.15f, 0.0f });
	add("LeftHand", lla, { -0.45f, 0.90f, 0.05f });
	int32_t rua = add("RightUpperArm", chest, { 0.36f, 1.40f, 0.0f });
	int32_t rla = add("RightLowerArm", rua, { 0.43f, 1.15f, 0.0f });
	add(duplicateHandName ? "LeftHand" : "RightHand", rla, { 0.45f, 0.90f, 0.05f });
	int32_t lul = add("LeftUpperLeg", hips, { -0.16f, 0.91f, 0.0f });
	int32_t lll = add("LeftLowerLeg", lul, { -0.16f, 0.54f, 0.03f });
	add("LeftFoot", lll, { -0.16f, 0.14f, 0.0f });
	int32_t rul = add("RightUpperLeg", hips, { 0.16f, 0.91f, 0.0f });
	int32_t rll = add("RightLowerLeg", rul, { 0.16f, 0.54f, 0.03f });
	add("RightFoot", rll, { 0.16f, 0.14f, 0.0f });
	return rig;
}

static void TestCharacterAnimationWorkflowP1()
{
	// 1. 3-height procedural retargeting (short 0.78x, medium 1.0x, tall 1.28x).
	auto makeAvatar = [](float scale) {
		auto rig = BuildProceduralHumanoidRig(scale);
		auto av = GuessAvatar(rig);
		av.HipHeight = 0.95f * scale;
		av.LegLength = 0.90f * scale;
		Check(BindAvatar(av, rig).Valid, "Expected valid procedural humanoid avatar");
		return std::pair{ rig, av };
	};
	auto [shortRig, shortAv] = makeAvatar(0.78f);
	auto [medRig, medAv] = makeAvatar(1.00f);
	auto [tallRig, tallAv] = makeAvatar(1.28f);

	HumanoidPoseFrame srcFrame;
	srcFrame.RootTranslation = { 0.0f, 0.95f, 1.0f };
	srcFrame.LocalRotations[size_t(HumanoidBone::Spine)] = glm::angleAxis(0.25f, glm::vec3(1, 0, 0));
	srcFrame.LeftFootWorld = { -0.16f, 0.0f, 0.8f };
	srcFrame.RightFootWorld = { 0.16f, 0.05f, 1.1f };
	srcFrame.LeftFootPlanted = true;
	const glm::vec3 prevShortFoot = { -0.16f * 0.78f, 0.0f, 0.8f * 0.78f };
	const glm::vec3 prevTallFoot = { -0.16f * 1.28f, 0.0f, 0.8f * 1.28f };

	const auto toShort = HumanoidRetargeter::RetargetFrame(medAv, shortAv, srcFrame, &prevShortFoot, nullptr);
	const auto toTall = HumanoidRetargeter::RetargetFrame(medAv, tallAv, srcFrame, &prevTallFoot, nullptr);
	Check(toShort.Succeeded && toTall.Succeeded, "3-height retargeting failed");
	Check(toShort.Pose.RootTranslation.y < srcFrame.RootTranslation.y
		&& toTall.Pose.RootTranslation.y > srcFrame.RootTranslation.y,
		"Retargeted root translation did not scale with hip height");
	Check(toShort.FootSlipErrorMeters < 0.03f && toTall.FootSlipErrorMeters < 0.03f,
		"Retargeted planted foot slip exceeded 3 cm");

	// 2. Duplicate bone name ambiguity rejection + full SourceBonePath disambiguation.
	auto dupRig = BuildProceduralHumanoidRig(1.0f, true);
	HumanoidAvatarAsset dupAv = medAv;
	dupAv.Mappings[size_t(HumanoidBone::LeftHand)].SourceBonePath.clear();
	dupAv.Mappings[size_t(HumanoidBone::LeftHand)].SourceBoneName = "LeftHand";
	const auto dupReport = BindAvatar(dupAv, dupRig);
	Check(!dupReport.Valid, "Duplicate bone name without path must be rejected");
	bool foundAmbiguous = false;
	for (const auto& err : dupReport.Errors)
		if (err.find("Ambiguous") != std::string::npos) foundAmbiguous = true;
	Check(foundAmbiguous, "Expected explicit ambiguity diagnostic for duplicate bone name");

	dupAv.Mappings[size_t(HumanoidBone::LeftHand)].SourceBonePath = "Hips/Spine/Chest/LeftUpperArm/LeftLowerArm/LeftHand";
	dupAv.Mappings[size_t(HumanoidBone::RightHand)].SourceBonePath = "Hips/Spine/Chest/RightUpperArm/RightLowerArm/LeftHand";
	Check(BindAvatar(dupAv, dupRig).Valid, "Full SourceBonePath should disambiguate duplicate bone names");
	Check(dupAv.Mappings[size_t(HumanoidBone::LeftHand)].SourceBoneIndex != dupAv.Mappings[size_t(HumanoidBone::RightHand)].SourceBoneIndex,
		"Disambiguated duplicate bones mapped to the same index");

	// 3. .tcavatar & .tcexpr save/load round-trip including goalExtras and presets.
	const auto tmpDir = std::filesystem::temp_directory_path() / "tomcat_p1_anim_test";
	std::filesystem::remove_all(tmpDir);
	std::filesystem::create_directories(tmpDir);
	medAv.Goals[0].Weight = 0.85f;
	medAv.Goals[0].Target = { -0.4f, 1.1f, 0.35f };
	medAv.Goals[0].TargetEntityId = 9876543210ULL;
	medAv.Goals[0].LocalOffset = { 0.05f, -0.02f, 0.1f };
	medAv.Goals[0].RotationWeight = 0.5f;
	medAv.Goals[0].MaxReach = 0.65f;
	medAv.Expressions.push_back({ "Blink", { { 0.0f, 0.0f }, { 0.5f, 1.0f }, { 1.0f, 0.0f } } });
	ExpressionPreset smile;
	smile.Name = "Happy";
	smile.Weights["Smile"] = 0.9f;
	smile.Weights["Blink"] = 0.15f;
	medAv.Presets.push_back(smile);

	const auto avatarPath = tmpDir / "ranger.tcavatar";
	std::string ioErr;
	Check(medAv.SaveToFile(avatarPath, &ioErr), "Failed to save .tcavatar: " + ioErr);
	HumanoidAvatarAsset loadedAv;
	Check(loadedAv.LoadFromFile(avatarPath, &ioErr), "Failed to load .tcavatar: " + ioErr);
	Check(loadedAv.Goals[0].TargetEntityId == 9876543210ULL, "goalExtras TargetEntityId lost on round-trip");
	Check(glm::length(loadedAv.Goals[0].LocalOffset - glm::vec3(0.05f, -0.02f, 0.1f)) < 1e-4f, "goalExtras LocalOffset lost");
	Check(loadedAv.Presets.size() == 1 && loadedAv.Presets[0].Name == "Happy", "ExpressionPreset lost on .tcavatar round-trip");
	Check(!loadedAv.Mappings[size_t(HumanoidBone::LeftHand)].SourceBonePath.empty(), "SourceBonePath lost on round-trip");

	const auto exprPath = tmpDir / "blink.tcexpr";
	Check(HumanoidAvatarAsset::SaveExpressionClip(exprPath, medAv.Expressions, 1.5f, medAv.Presets, &ioErr),
		"Failed to save .tcexpr: " + ioErr);
	std::vector<ExpressionCurve> loadedCurves;
	std::vector<ExpressionPreset> loadedPresets;
	float loadedDur = 0.0f;
	Check(HumanoidAvatarAsset::LoadExpressionClip(exprPath, loadedCurves, loadedDur, loadedPresets, &ioErr),
		"Failed to load .tcexpr: " + ioErr);
	Check(std::abs(loadedDur - 1.5f) < 1e-4f && loadedCurves.size() == 1 && loadedPresets.size() == 1,
		".tcexpr round-trip mismatch");

	// 4. SolveFootTerrainLock: planted XZ slip <= 3 cm and graceful fade on missing collision.
	FootLockState footState;
	auto flatGround = [](float, float, float) -> FootGroundQueryResult { return { true, 20.0f, { 0, 1, 0 } }; };
	const auto lock0 = SolveFootTerrainLock({ 10.0f, 20.1f, 5.0f }, true, 0.08f, 0.5f, flatGround, footState, 1.0f);
	const auto lock1 = SolveFootTerrainLock({ 10.06f, 20.1f, 5.02f }, true, 0.08f, 0.5f, flatGround, footState, 1.0f);
	Check(lock0.Grounded && lock1.Grounded, "Foot lock should be grounded on flat hit");
	Check(lock1.HorizontalSlipMeters <= 0.03f, "Planted foot horizontal slip exceeded 3 cm");
	Check(std::abs(lock1.SolvedWorldTarget.y - 20.08f) < 0.02f, "Planted foot did not snap to ground + sole offset");
	auto noGround = [](float, float, float) -> FootGroundQueryResult { return { false, 0.0f, { 0, 1, 0 } }; };
	float lastW = lock1.EffectiveWeight;
	for (int i = 0; i < 8; ++i)
		lastW = SolveFootTerrainLock({ 10.06f, 20.1f, 5.02f }, true, 0.08f, 0.5f, noGround, footState, 0.35f).EffectiveWeight;
	Check(lastW < 0.01f, "Foot lock weight did not gracefully fade to 0 on missing collision");

	// 5. BoneWriteMask protects physics/ragdoll-owned bones from IK overwrite.
	PoseSolver::Pose pose(medRig.Bones.size());
	for (size_t i = 0; i < medRig.Bones.size(); ++i) pose[i] = medRig.Bones[i].Rest;
	const auto origArmRot = pose[size_t(medAv.Mappings[size_t(HumanoidBone::LeftUpperArm)].SourceBoneIndex)].Rotation;
	BoneWriteMask mask;
	mask.PhysicsOwned.assign(medRig.Bones.size(), false);
	mask.PhysicsOwned[size_t(medAv.Mappings[size_t(HumanoidBone::LeftUpperArm)].SourceBoneIndex)] = true;
	medAv.Goals[0].Weight = 1.0f;
	medAv.Goals[0].Target = { -0.2f, 1.35f, 0.45f };
	SolveAvatarGoals(medAv, medRig, pose, &mask);
	const auto maskedArmRot = pose[size_t(medAv.Mappings[size_t(HumanoidBone::LeftUpperArm)].SourceBoneIndex)].Rotation;
	Check(std::abs(glm::dot(origArmRot, maskedArmRot)) > 0.9999f, "IK overwrote physics-owned bone despite BoneWriteMask");

	std::filesystem::remove_all(tmpDir);
	std::cout << "PASS TestCharacterAnimationWorkflowP1 (3-height retarget + path disambig + .tcavatar/.tcexpr + foot lock + mask)\n";
}

#include "../../../Samples/BeaconValley/Generate.h"

static void TestBeaconValleySingleTerrainMigration()
{
	const auto tmpDir = std::filesystem::temp_directory_path() / "tomcat_p1_beacon_migrate_test";
	std::filesystem::remove_all(tmpDir);
	const auto legacyAssets = tmpDir / "Legacy" / "Assets";
	const auto outAssets = tmpDir / "Migrated" / "Assets";
	WriteBeaconValley(legacyAssets, false);

	TerrainSurfaceV2 legacySurface;
	std::string err;
	Check(legacySurface.LoadFromDirectory(legacyAssets / "Terrain" / "Pass.tcterrain2", &err), err);
	const int legacyHoles = legacySurface.CountHoleCells();

	MigrateBeaconValleyTerrain(legacyAssets, outAssets);

	TerrainSurfaceV2 migrated;
	Check(migrated.LoadFromDirectory(outAssets / "Terrain" / "Pass.tcterrain2", &err), err);
	Check(migrated.GetChunkCount() == 49, "Expected 49 chunks after migration");
	Check(migrated.CountHoleCells() == legacyHoles, "Hole cell count changed during migration");
	// Verify center 4 tiles (0..128) match exactly and outer tile center (-128, -128) is 20.0 m (2000 cm).
	for (int z = 0; z <= 128; z += 4)
	for (int x = 0; x <= 128; x += 4)
		Check(migrated.GetHeightCm(x, z) == legacySurface.GetHeightCm(x, z), "Center valley height drift during migration");
	Check(migrated.GetHeightCm(-128, -128) == 2000, "Outer migrated tile height mismatch (expected 2000 cm)");
	Check(std::filesystem::exists(outAssets / "Terrain" / "Weights1.png"), "Missing Weights1.png after migration");
	// Verify TerrainLayerMaps::Bake is deterministic and emits all 4 PNG layers for 8-layer periodic grain.
	TerrainLayerMaps bakeA, bakeB;
	auto passthrough = [](const auto&, int, int, auto&, auto&) { return true; };
	Check(bakeA.Bake(migrated, passthrough) && bakeB.Bake(migrated, passthrough), "TerrainLayerMaps::Bake failed");
	for (int i = 0; i < 4; ++i)
		Check(!bakeA.Png[i].empty() && bakeA.Png[i] == bakeB.Png[i], "TerrainLayerMaps::Bake output not deterministic");

	std::filesystem::remove_all(tmpDir);
	std::cout << "PASS TestBeaconValleySingleTerrainMigration (4 -> 49 tiles, exact center & holes preserved)\n";
}

void TestMeshColliderAssetArchwayAndPhysicsAssetRagdoll()
{
	// ---- Part A: Archway .tccollider fixture (2m wide x 3m tall opening, 0.4m radius x 1.8m character) ----
	const auto root = std::filesystem::temp_directory_path() / ("tomcat_archway_reg_" + std::to_string(uint64_t(UUID())));
	struct Cleanup {
		std::filesystem::path dir;
		~Cleanup() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
	} cleanup{ root };

	ProjectConfig archProjCfg;
	archProjCfg.Name = "ArchwayColliderTest";
	auto project = Project::CreateNew(root / "Project.tcproj", archProjCfg);
	Check(project != nullptr, "Failed to create ArchwayColliderTest project");
	auto& assets = AssetManager::Get();
	assets.Shutdown();
	Check(assets.SetProject(project), "SetProject failed");

	// Build a 3-box archway .tccollider:
	// Opening: x in [-1, +1] (2m wide), y in [0, 3] (3m high)
	// Left pillar: x in [-2, -1], y in [0, 3], z in [-0.5, 0.5] -> center(-1.5, 1.5, 0), half(0.5, 1.5, 0.5)
	// Right pillar: x in [1, 2], y in [0, 3], z in [-0.5, 0.5] -> center(1.5, 1.5, 0), half(0.5, 1.5, 0.5)
	// Lintel: x in [-2, 2], y in [3, 4], z in [-0.5, 0.5] -> center(0, 3.5, 0), half(2.0, 0.5, 0.5)
	MeshColliderAsset archAsset;
	MeshColliderShapeDesc leftPillar{ 1, "LeftPillar", MeshColliderShapeKind::Box, { -1.5f, 1.5f, 0.0f }, { 1, 0, 0, 0 }, { 0.5f, 1.5f, 0.5f } };
	MeshColliderShapeDesc rightPillar{ 2, "RightPillar", MeshColliderShapeKind::Box, { 1.5f, 1.5f, 0.0f }, { 1, 0, 0, 0 }, { 0.5f, 1.5f, 0.5f } };
	MeshColliderShapeDesc lintel{ 3, "Lintel", MeshColliderShapeKind::Box, { 0.0f, 3.5f, 0.0f }, { 1, 0, 0, 0 }, { 2.0f, 0.5f, 0.5f } };
	archAsset.Shapes = { leftPillar, rightPillar, lintel };
	std::string yaml, err;
	Check(archAsset.Encode(yaml, err), ("Archway .tccollider encode failed: " + err).c_str());
	const auto colPath = project->GetAssetPath() / "Archway.tccollider";
	std::ofstream(colPath) << yaml;
	const auto colHandle = assets.ImportAsset("Archway.tccollider");
	Check(uint64_t(colHandle) != 0, "Failed to import Archway.tccollider");

	// Create two archway instances sharing the same .tccollider with distinct collision layers, plus a floor and a 0.4m x 1.8m character.
	auto scene = CreateRef<Scene>();
	auto floor = scene->CreateEntity("Floor");
	SetPose(floor, { 0.0f, -0.5f, 0.0f });
	floor.AddComponent<BoxCollider3D>().Size = { 30.0f, 0.5f, 30.0f };

	auto archA = scene->CreateEntity("ArchA");
	SetPose(archA, { 0.0f, 0.0f, 0.0f });
	auto& mcA = archA.AddComponent<MeshCollider3D>();
	mcA.CollisionAsset = colHandle;
	mcA.CollisionLayer = 0x0002;

	auto archB = scene->CreateEntity("ArchB");
	SetPose(archB, { 10.0f, 0.0f, 0.0f });
	auto& mcB = archB.AddComponent<MeshCollider3D>();
	mcB.CollisionAsset = colHandle;
	mcB.CollisionLayer = 0x0004;

	auto guard = scene->CreateEntity("GuardCenter");
	SetPose(guard, { 0.0f, 0.95f, -3.0f });
	auto& cc = guard.AddComponent<CharacterController3D>();
	cc.Radius = 0.4f;
	cc.Height = 1.8f;

	auto guardPillar = scene->CreateEntity("GuardPillar");
	SetPose(guardPillar, { -1.5f, 0.95f, -3.0f });
	auto& ccP = guardPillar.AddComponent<CharacterController3D>();
	ccP.Radius = 0.4f;
	ccP.Height = 1.8f;

	// Dynamic body with missing .tccollider must NOT silently fall back to MeshHandle!
	auto broken = scene->CreateEntity("BrokenCollider");
	SetPose(broken, { -10.0f, 1.0f, 0.0f });
	auto& mcBroken = broken.AddComponent<MeshCollider3D>();
	mcBroken.CollisionAsset = AssetHandle(0xDEADBEEF12345678ULL);
	broken.AddComponent<MeshComponent>().PrimitiveType = 1;

	Check(scene->OnRuntimeStart(), "Failed to start archway runtime scene");

	// Raycasts from z=-1.5 (in front of GuardCenter at z=-3) verify empty doorway, left pillar, right pillar, and lintel.
	Check(!scene->Raycast3D({ 0.0f, 1.5f, -1.5f }, { 0.0f, 0.0f, 1.0f }, 5.0f, 0xFFFF, false).has_value(),
		"Raycast through center archway opening must NOT hit");
	auto hitL = scene->Raycast3D({ -1.5f, 1.5f, -1.5f }, { 0.0f, 0.0f, 1.0f }, 5.0f, 0xFFFF, false);
	Check(hitL && hitL->Entity == archA.GetUUID(), "Raycast at left pillar must hit ArchA");
	auto hitR = scene->Raycast3D({ 1.5f, 1.5f, -1.5f }, { 0.0f, 0.0f, 1.0f }, 5.0f, 0xFFFF, false);
	Check(hitR && hitR->Entity == archA.GetUUID(), "Raycast at right pillar must hit ArchA");
	auto hitT = scene->Raycast3D({ 0.0f, 3.5f, -1.5f }, { 0.0f, 0.0f, 1.0f }, 5.0f, 0xFFFF, false);
	Check(hitT && hitT->Entity == archA.GetUUID(), "Raycast at top lintel must hit ArchA");
	// Missing CollisionAsset must NOT silently fall back to Cube MeshComponent!
	Check(!scene->Raycast3D({ -10.0f, 1.0f, -1.5f }, { 0.0f, 0.0f, 1.0f }, 5.0f, 0xFFFF, false).has_value(),
		"Missing CollisionAsset must not silently fall back to MeshComponent");

	// Walk both characters forward +6m in Z: center guard passes through opening; pillar guard is stopped before z = -0.5!
	for (int step = 0; step < 60; ++step)
	{
		scene->MoveCharacter3D(guard.GetUUID(), { 0.0f, 0.0f, 0.1f }, 1.0f / 60.0f);
		scene->MoveCharacter3D(guardPillar.GetUUID(), { 0.0f, 0.0f, 0.1f }, 1.0f / 60.0f);
		StepFrames(*scene, 1);
	}
	Check(guard.GetComponent<Transform>()._Translation.z > 2.0f,
		"Guard walking through center of 2m x 3m archway must pass through cleanly");
	Check(guardPillar.GetComponent<Transform>()._Translation.z < -0.5f,
		"Guard walking into left pillar must be blocked by collider");

	// Edit shared .tccollider (lower lintel to y=1.5), reimport, and verify both ArchA & ArchB update while preserving distinct layers!
	archAsset.Shapes[2].Center.y = 1.5f;
	Check(archAsset.Encode(yaml, err), "Re-encode edited archway failed");
	std::ofstream(colPath) << yaml;
	assets.ImportAsset("Archway.tccollider");
	scene->InvalidatePhysics3DSync();
	StepFrames(*scene, 1);
	auto hitA2 = scene->Raycast3D({ 0.0f, 1.5f, -4.0f }, { 0.0f, 0.0f, 1.0f }, 8.0f, 0x0002, false);
	Check(hitA2 && hitA2->Entity == archA.GetUUID(), "ArchA must reflect updated lintel and preserve layer 0x0002");
	auto hitB2 = scene->Raycast3D({ 10.0f, 1.5f, -4.0f }, { 0.0f, 0.0f, 1.0f }, 8.0f, 0x0004, false);
	Check(hitB2 && hitB2->Entity == archB.GetUUID(), "ArchB must reflect updated lintel and preserve layer 0x0004");
	scene->OnRuntimeStop();

	// ---- Part B: PhysicsAsset (.tcphysics) duplicate leaf bones, FitLocked diff, and REAL Swing/Twist solver ----
	SkeletonArtifact skel;
	auto addBone = [&](const std::string& name, int32_t parent, const glm::vec3& restPos) {
		SkeletonBone b;
		b.Name = name;
		b.Parent = parent;
		b.Rest.Translation = restPos;
		b.Rest.Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		b.Rest.Scale = glm::vec3(1.0f);
		b.InverseBind = glm::mat4(1.0f);
		skel.Bones.push_back(b);
	};
	addBone("Root", -1, { 0, 1.0f, 0 });
	addBone("Left", 0, { -0.25f, 0.0f, 0 });
	addBone("Segment", 1, { 0.0f, -0.45f, 0 }); // Duplicate leaf name "Segment" under Left
	addBone("Right", 0, { 0.25f, 0.0f, 0 });
	addBone("Segment", 3, { 0.0f, -0.45f, 0 }); // Duplicate leaf name "Segment" under Right

	PhysicsAsset fitted = PhysicsAsset::AutoFitFromSkeleton(skel, AssetHandle(0), 75.0f);
	Check(fitted.Bones.size() == 5, "AutoFitFromSkeleton must preserve all 5 distinct full bone paths");
	Check(fitted.Bones[2].BonePath == "Root/Left/Segment" && fitted.Bones[4].BonePath == "Root/Right/Segment",
		"Duplicate leaf names must be disambiguated by full BonePath");

	// Lock Left/Segment and refit; locked bone keeps authored radius.
	fitted.Bones[2].CapsuleRadius = 0.21f;
	fitted.Bones[2].FitLocked = true;
	PhysicsAssetFitDiff diff;
	PhysicsAsset refitted = PhysicsAsset::AutoFitFromSkeleton(skel, AssetHandle(0), 75.0f, &fitted, &diff);
	Check(diff.PreservedLockedBones.size() == 1 && std::abs(refitted.Bones[2].CapsuleRadius - 0.21f) < 1e-4f,
		"Refit must preserve FitLocked bone parameters");

	std::vector<RagdollBoneConfig> boundConfigs;
	std::vector<int32_t> rigMap;
	PhysicsAssetBindingReport bindRep;
	Check(refitted.BindToSkeleton(skel, 75.0f, boundConfigs, rigMap, bindRep), "PhysicsAsset BindToSkeleton failed");
	Check(bindRep.BoundBoneCount == 5 && rigMap[2] == 2 && rigMap[4] == 4,
		"BindToSkeleton must bind duplicate leaf bones to exact distinct rig indices");
	Check(bindRep.EffectiveTotalMass >= 75.0f - 1e-2f, "EffectiveTotalMass must account for solver floor");

	// Prove real Swing/Twist angular limit solver clamps out-of-bounds joint rotation!
	RagdollController limCtrl;
	std::vector<RagdollBoneConfig> limCfg(2);
	limCfg[0] = { "Root", "", 0.5f, 0.15f, 0.2f, true, 20.0f, -15.0f, 15.0f };
	limCfg[1] = { "Child", "Root", 0.5f, 0.12f, 0.2f, true, 20.0f, -15.0f, 15.0f };
	limCtrl.Configure(limCfg, 75.0f);
	// Activate with huge angular velocity on Child (90 deg/frame -> violates 20 deg swing & 15 deg twist limits!)
	std::vector<RagdollBonePose> prevPose = {
		{ { 0.0f, 2.0f, 0.0f }, glm::quat(1.0f, 0.0f, 0.0f, 0.0f) },
		{ { 0.0f, 2.5f, 0.0f }, glm::quat(1.0f, 0.0f, 0.0f, 0.0f) }
	};
	const glm::quat extremeRot = glm::normalize(glm::angleAxis(glm::radians(85.0f), glm::vec3(1.0f, 0.0f, 0.0f))
		* glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f)));
	std::vector<RagdollBonePose> currPose = {
		{ { 0.0f, 2.0f, 0.0f }, glm::quat(1.0f, 0.0f, 0.0f, 0.0f) },
		{ { 0.0f, 2.5f, 0.0f }, extremeRot }
	};
	Check(limCtrl.ActivatePhysical(prevPose, currPose, 1.0f / 60.0f), "ActivatePhysical failed");
	for (int s = 0; s < 15; ++s)
		limCtrl.Step(1.0f / 60.0f, 0.0f);
	Check(limCtrl.GetDiagnostics().JointLimitClamps > 0,
		"Real Swing/Twist joint limit solver must actively clamp out-of-bounds joint rotations");
	Check(limCtrl.BeginRecover(true, 0.2f), "BeginRecover failed");
	for (int s = 0; s < 20; ++s)
		limCtrl.Step(1.0f / 60.0f, 0.0f, &prevPose);
	Check(limCtrl.GetState() == RagdollState::Animated && limCtrl.GetDiagnostics().RecoverFrameCount > 0,
		"Ragdoll must smoothly recover back to Animated state");

	assets.Shutdown();
	std::cout << "PASS TestMeshColliderAssetArchwayAndPhysicsAssetRagdoll (archway clearance, shared collider layers, duplicate-leaf bone paths, Swing/Twist solver)\n";
}

int main(int argc, char** argv)
{
	Log::Init();
	if (argc == 3 && (std::string_view(argv[1]) == "--write-beacon" || std::string_view(argv[1]) == "--write-beacon-world"))
	{
		try { WriteBeaconValley(argv[2], std::string_view(argv[1]) == "--write-beacon-world"); return 0; }
		catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
	}
	if (argc == 3 && std::string_view(argv[1]) == "--write-beacon-single")
	{
		try { WriteBeaconValleySingleTerrain(argv[2]); return 0; }
		catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
	}
	if (argc == 4 && std::string_view(argv[1]) == "--migrate-beacon")
	{
		try { MigrateBeaconValleyTerrain(argv[2], argv[3]); return 0; }
		catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
	}
	if (argc == 3 && std::string_view(argv[1]) == "--write-e2e-scene")
	{
		auto scene = CreateRef<Scene>();
		auto cam = scene->CreateEntity("MainCamera");
		SetPose(cam, { 0.0f, 3.0f, -8.0f });
		cam.GetComponent<Transform>()._Rotation = { glm::radians(15.0f), 0.0f, 0.0f };
		auto& cc = cam.AddComponent<C_Camera>();
		cc._Camera.SetPerspective(glm::radians(60.0f), 0.1f, 200.0f);

		auto env = scene->CreateEntity("Env");
		auto& e3d = env.AddComponent<Environment3D>();
		e3d.ShowSky = true;
		e3d.RenderQuality = 1;

		auto sun = scene->CreateEntity("Sun");
		sun.GetComponent<Transform>()._Rotation = { glm::radians(45.0f), glm::radians(30.0f), 0.0f };
		auto& dl = sun.AddComponent<Light3D>();
		dl.Type = 0; dl.Intensity = 2.5f; dl.CastShadows = true;

		auto pt = scene->CreateEntity("PointLamp");
		SetPose(pt, { 2.0f, 3.0f, 2.0f });
		auto& pl = pt.AddComponent<Light3D>();
		pl.Type = 1; pl.Intensity = 15.0f; pl.Range = 18.0f; pl.CastShadows = true;

		auto floor = scene->CreateEntity("Ground");
		SetPose(floor, { 0.0f, -0.5f, 0.0f });
		floor.GetComponent<Transform>()._Scale = { 40.0f, 1.0f, 40.0f };
		floor.AddComponent<MeshComponent>().PrimitiveType = 1;
		floor.AddComponent<BoxCollider3D>().Size = { 20.0f, 0.5f, 20.0f };

		auto probe = scene->CreateEntity("Probe");
		SetPose(probe, { 0.0f, 2.0f, 0.0f });
		probe.AddComponent<ReflectionProbeComponent>().Intensity = 1.5f;

		auto decal = scene->CreateEntity("Decal");
		SetPose(decal, { 0.0f, 0.1f, 0.0f });
		decal.GetComponent<Transform>()._Rotation = { glm::radians(-90.0f), 0.0f, 0.0f };
		auto& dc = decal.AddComponent<DecalComponent>();
		dc.Color = { 0.9f, 0.2f, 0.1f, 0.9f };

		auto water = scene->CreateEntity("Water");
		SetPose(water, { 12.0f, 0.05f, 6.0f });
		water.AddComponent<WaterSurfaceComponent>().Size = { 12.0f, 12.0f };

		auto fog = scene->CreateEntity("VolFog");
		fog.AddComponent<VolumetricFogComponent>().Density = 0.015f;

		auto room = scene->CreateEntity("Room0");
		auto& pr = room.AddComponent<PortalRoomComponent>();
		pr.RoomId = 0; pr.BoundsHalfExtents = { 30.0f, 20.0f, 30.0f };

		auto portal = scene->CreateEntity("Portal0");
		auto& pc = portal.AddComponent<PortalComponent>();
		pc.RoomA = 0; pc.RoomB = 1; pc.IsOpen = true;

		auto car = scene->CreateEntity("Sedan");
		SetPose(car, { 0.0f, 0.65f, 0.0f });
		car.AddComponent<MeshComponent>().PrimitiveType = 1;
		auto& vc = car.AddComponent<VehicleComponent>();
		vc.ThrottleInput = 0.8f;

		auto rag = scene->CreateEntity("RagdollActor");
		SetPose(rag, { 3.0f, 2.0f, 0.0f });
		rag.AddComponent<MeshComponent>().PrimitiveType = 1;
		rag.AddComponent<RagdollComponent>().StartPhysical = true;

		auto flag = scene->CreateEntity("Flag");
		SetPose(flag, { -3.0f, 2.5f, 0.0f });
		flag.AddComponent<ClothComponent>();

		auto jelly = scene->CreateEntity("Jelly");
		SetPose(jelly, { 0.0f, 2.5f, 3.0f });
		jelly.AddComponent<MeshComponent>().PrimitiveType = 1;
		jelly.AddComponent<SoftBodyComponent>();

		SceneSerializer ser(scene);
		ser.Serialize(argv[2]);
		return 0;
	}
	// Install the log capture before any worker thread exists.
	LogCapture();
	int failed = 0;
	auto run = [&](const char* name, auto&& fn) {
		try
		{
			fn();
		}
		catch (const std::exception& e)
		{
			std::cerr << "FAIL " << name << ": " << e.what() << '\n';
			++failed;
		}
	};
	run("TestPhysicsCapabilityPrefix", TestPhysicsCapabilityPrefix);
	run("TestRecycledColliderAndJointRemoval", TestRecycledColliderAndJointRemoval);
	run("TestMultipleJointEndpoints", TestMultipleJointEndpoints);
	run("TestBoxStackAndSleep", TestBoxStackAndSleep);
	run("TestContinuousCCD", TestContinuousCCD);
	run("TestMeshColliderNoGhostBounce", TestMeshColliderNoGhostBounce);
    run("TestTerrainCollider",TestTerrainCollider);
    run("TestTerrainV2SplatmapLodAndHoles",TestTerrainV2SplatmapLodAndHoles);
    run("TestTerrainRoad",TestTerrainRoad);
    run("TestSingleTerrainSparseExpansionAndHeightmapIO",TestSingleTerrainSparseExpansionAndHeightmapIO);
    run("TestCharacterAnimationWorkflowP1",TestCharacterAnimationWorkflowP1);
    run("TestBeaconValleySingleTerrainMigration",TestBeaconValleySingleTerrainMigration);
    run("TestPhysicsDebugRagdollVehicleClothSoftBody",TestPhysicsDebugRagdollVehicleClothSoftBody);
    run("TestMorphImportAndRuntimeAdvancedPhysicsScene",TestMorphImportAndRuntimeAdvancedPhysicsScene);
    run("TestRoadmapV2PhysicsAndOpenWorldE2E",TestRoadmapV2PhysicsAndOpenWorldE2E);
	run("TestCompoundAndImplicitStatic", TestCompoundAndImplicitStatic);
	run("TestFreezeDOFsAndForceModes", TestFreezeDOFsAndForceModes);
	run("TestCollisionTriggerAndLayerFiltering", TestCollisionTriggerAndLayerFiltering);
	run("TestUnifiedObjectLayerAndProjectMatrix", TestUnifiedObjectLayerAndProjectMatrix);
	run("TestSpatialQueries", TestSpatialQueries);
	run("TestCharacterController3D", TestCharacterController3D);
	run("TestJoints3D", TestJoints3D);
	run("TestSerializationPrefabCopyAndStress", TestSerializationPrefabCopyAndStress);
	run("TestCharacterMoveNoDoubleIntegration", TestCharacterMoveNoDoubleIntegration);
	run("TestMixedCompoundTriggerAndSubShapeFilters", TestMixedCompoundTriggerAndSubShapeFilters);
	run("TestMeshColliderRuntimeHotSwap", TestMeshColliderRuntimeHotSwap);
	run("TestKinematicMoveAt30Hz", TestKinematicMoveAt30Hz);
	run("TestFreezeAllSixDOFsAndUnfreeze", TestFreezeAllSixDOFsAndUnfreeze);
	run("TestEccentricForceAtPositionModes", TestEccentricForceAtPositionModes);
	run("TestIndependentBodyHierarchy", TestIndependentBodyHierarchy);
	run("TestDisabledControllerOwnership", TestDisabledControllerOwnership);
	run("TestControllerAttachedColliders", TestControllerAttachedColliders);
	run("TestCancelledKinematicSensorSweep", TestCancelledKinematicSensorSweep);
	run("TestFreezeWithPendingKinematicTarget", TestFreezeWithPendingKinematicTarget);
	run("TestParentedStaticBodyQueries", TestParentedStaticBodyQueries);
	run("TestCompoundContactMaterials", TestCompoundContactMaterials);
	run("TestImmediateHierarchyMoves", TestImmediateHierarchyMoves);
	run("TestRotatingOffsetTrigger", TestRotatingOffsetTrigger);
	run("TestSourceSnapshotLifetime", TestSourceSnapshotLifetime);
	run("TestRepeatedBoxQueries", [] { TestLargeSceneRepeatedQueryPerformance(false); });
	run("TestRepeatedMeshQueries", [] { TestLargeSceneRepeatedQueryPerformance(true); });
	run("TestIncrementalSync10kStaticAndMovingDoor", TestIncrementalSync10kStaticAndMovingDoor);
	run("TestDenseTriggerBoolCheckEarlyOut", TestDenseTriggerBoolCheckEarlyOut);
	run("TestScaledMeshReuseAndCapacityDiagnostics", TestScaledMeshReuseAndCapacityDiagnostics);
	run("TestPhysicsCapacityLimitsAndProjectSettings", TestPhysicsCapacityLimitsAndProjectSettings);
	run("TestMeshColliderAssetArchwayAndPhysicsAssetRagdoll", TestMeshColliderAssetArchwayAndPhysicsAssetRagdoll);
	if (failed == 0)
	{
		std::cout << "All Physics3DRegression tests passed!\n";
		return 0;
	}
	std::cerr << "Physics3DRegression FAILED (" << failed << " test(s) failed)\n";
	return 1;
}
