#include "TomCat/Gameplay/VfxGraph.h"
#include "TomCat/Core/Log.h"
#include <platform/Window/HighPerformanceGpu.h>
#include "TomCat/Core/Application.h"
#include "TomCat/RHI/RenderDevice.h"
#include "TomCat/Renderer/Renderer.h"
#include "TomCat/Renderer/Renderer2D.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Renderer/AdvancedRendering.h"
#include "TomCat/Scene/OpenWorldToolchain.h"
#include "TomCat/Scene/StaticVisibility.h"
#include "TomCat/Lighting/GpuLightmapper.h"
#include "TomCat/Scene/CharacterAnimationAdvanced.h"
#include "TomCat/Scene/AvatarBinding.h"
#include "TomCat/Module/ModuleSystem.h"
#include "TomCat/Renderer/ShaderGraph.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/Framebuffer.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Renderer/PostProcessPipeline.h"
#include "TomCat/Asset/SpriteAsset.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"
#include "TomCat/Scene/Serialization/AssetReferenceVisitor.h"
#include "TomCat/Asset/MeshArtifact.h"
#include "TomCat/Lighting/LightmapBaker.h"
#include "TomCat/Scene/SceneOpenWorld.h"
#include "TomCat/Scene/TerrainSurfaceData.h"
#include "TomCat/Renderer/GpuScene.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Project/Project.h"
#include "TomCat/Utils/PathUtils.h"
#include "TomCat/Renderer/Frustum.h"
#include "TomCat/Debug/FrameProfiler.h"
#include "platform/Vulkan/VulkanDevice.h"
#include <algorithm>
#include <chrono>
#include <thread>
#include <fstream>
#include <array>
#include <cstring>
#include <functional>
#include "TomCat/Asset/TextureArtifact.h"
#include <yaml-cpp/yaml.h>
#include <iostream>
#include <stdexcept>

using namespace TomCat;
static void Check(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }

static void TestPrimitives()
{
    auto scene = CreateRef<Scene>();
    for (int type = 1; type <= 6; ++type) {
        std::vector<Vertex> vertices; std::vector<uint32_t> indices;
        Check(Mesh::GeneratePrimitive(static_cast<MeshPrimitive>(type), vertices, indices), "Primitive generation failed");
        Check(!vertices.empty() && !indices.empty() && indices.size()%3 == 0, "Empty or incomplete primitive");
        glm::vec3 minimum(1e6f), maximum(-1e6f);
        for (const auto& vertex : vertices) {
            minimum = glm::min(minimum,vertex.Position); maximum = glm::max(maximum,vertex.Position);
            Check(std::isfinite(vertex.Position.x) && std::isfinite(vertex.Position.y) && std::isfinite(vertex.Position.z), "Nonfinite vertex");
            Check(std::abs(glm::length(vertex.Normal)-1.0f)<.0001f, "Non-unit primitive normal");
            Check(std::abs(glm::length(glm::vec3(vertex.Tangent))-1.f)<.0001f
                && std::abs(glm::dot(vertex.Normal,glm::vec3(vertex.Tangent)))<.0001f
                && std::abs(vertex.Tangent.w)==1.f, "Invalid primitive tangent frame");
            Check(vertex.TexCoord.x>=0 && vertex.TexCoord.x<=1 && vertex.TexCoord.y>=0 && vertex.TexCoord.y<=1, "UV outside unit range");
        }
        for(size_t i=0;i<indices.size();i+=3) {
            Check(indices[i]<vertices.size() && indices[i+1]<vertices.size() && indices[i+2]<vertices.size(), "Invalid primitive index");
            const auto& a=vertices[indices[i]]; const auto& b=vertices[indices[i+1]]; const auto& c=vertices[indices[i+2]];
            glm::vec3 cross=glm::cross(b.Position-a.Position,c.Position-a.Position);
            Check(glm::length(cross)>1e-7f && glm::dot(cross,a.Normal+b.Normal+c.Normal)>0, "Degenerate or inward triangle");
        }
        glm::vec3 expected(.5f);
        if(type==2) expected.z=0;
        if(type==4 || type==5) expected.y=1;
        if(type==6) expected={5,0,5};
        Check(glm::length(maximum-expected)<.0001f && glm::length(minimum+expected)<.0001f, "Primitive bounds incorrect");
        auto entity=scene->CreateEntityWithUUID(UUID(8100+type), "Primitive "+std::to_string(type));
        entity.AddComponent<MeshComponent>();
        auto* descriptor=ComponentRegistry::Get().Find(UUID(ComponentIds::MeshRenderer)); std::string error;
        Check(descriptor->Properties[3].Set(entity,int32_t(type),error),error);
    }
    std::string document,error;Check(SceneArchiveCodec::Encode(scene,document,error),error);
    auto restored=CreateRef<Scene>();Check(SceneArchiveCodec::Decode({document.begin(),document.end()},restored,"primitives.scene",false),"Primitive roundtrip failed");
    auto copy=Scene::Copy(restored);
    for(int type=1;type<=6;++type) {
        auto entity=copy->FindEntityByUUID(UUID(8100+type));
        Check(entity.GetComponent<MeshComponent>().PrimitiveType==type,"Primitive type changed on save/play copy");
        PrefabArchive prefab;Check(PrefabArchiveCodec::CaptureSubtree(copy,entity,prefab,error),error);
        Scene destination;PrefabInstantiateOptions options;options.ResolveAssets=false;PrefabInstantiationResult result;
        Check(PrefabArchiveCodec::Instantiate(prefab,destination,options,result,error),error);
        Check(result.Root.GetComponent<MeshComponent>().PrimitiveType==type,"Prefab lost primitive type");
    }
    std::vector<Vertex> vertices;std::vector<uint32_t> indices;
    Check(!Mesh::GeneratePrimitive(MeshPrimitive::None,vertices,indices),"None generated geometry");
    Check(!Mesh::GeneratePrimitive(static_cast<MeshPrimitive>(99),vertices,indices),"Unknown primitive accepted");
}

static void TestPersistence()
{
    auto scene = CreateRef<Scene>();
    auto cube = scene->CreateEntity("Cube");
    auto& mesh = cube.AddComponent<MeshComponent>();
    mesh.PrimitiveType = 1;
    mesh.Color = {0.2f, 0.4f, 0.6f, 1};
    mesh.MeshHandle = AssetHandle(4242);
    mesh.AlbedoHandle = AssetHandle(4243);
    mesh.UseTexture = true;
    mesh.Metallic = .8f; mesh.Roughness = .2f; mesh.EmissionIntensity = 2;
    auto& light = cube.AddComponent<Light3D>(); light.Type = 2; light.Intensity = 12;
    auto& environment = cube.AddComponent<Environment3D>(); environment.Rotation = 45; environment.Panorama = AssetHandle(4244);
    std::string document, error;
    Check(SceneArchiveCodec::Encode(scene, document, error), error);
    auto restored = CreateRef<Scene>();
    Check(SceneArchiveCodec::Decode({document.begin(), document.end()}, restored, "mesh.scene", false), "Mesh scene decode failed");
    auto loaded = restored->FindEntityByUUID(cube.GetUUID());
    Check(loaded.HasComponent<MeshComponent>() && loaded.GetComponent<MeshComponent>().Color == mesh.Color, "Scene lost mesh properties");
    Check(loaded.GetComponent<MeshComponent>().Metallic == .8f && loaded.GetComponent<Light3D>().Intensity == 12
        && loaded.GetComponent<Environment3D>().Rotation == 45, "Scene lost PBR/light/environment properties");
    auto copied = Scene::Copy(restored);
    Check(copied->FindEntityByUUID(cube.GetUUID()).GetComponent<MeshComponent>().MeshHandle == mesh.MeshHandle, "Play copy lost mesh handle");
    PrefabArchive prefab;
    Check(PrefabArchiveCodec::CaptureSubtree(scene, cube, prefab, error), error);
    Scene destination;
    PrefabInstantiateOptions options;
    options.ResolveAssets = false;
    PrefabInstantiationResult result;
    Check(PrefabArchiveCodec::Instantiate(prefab, destination, options, result, error), error);
    Check(result.Root.GetComponent<MeshComponent>().AlbedoHandle == mesh.AlbedoHandle, "Prefab lost albedo");
    Check(result.Root.GetComponent<Light3D>().Type == 2 && result.Root.GetComponent<Environment3D>().Panorama == environment.Panorama, "Prefab lost 3D lighting");
    Check(scene->FindAssetReferences(environment.Panorama).size() == 1, "Environment live reference missing");
    int references = 0;
    Check(AssetReferenceVisitor::VisitScene(YAML::Load(document), [&](const SerializedAssetReference& reference) {
        if (reference.Handle == mesh.MeshHandle || reference.Handle == mesh.AlbedoHandle || reference.Handle == environment.Panorama) ++references;
        return true;
    }, error), error);
    Check(references == 3, "Cook dependency visitor lost mesh references");
    Check(scene->FindAssetReferences(mesh.MeshHandle).size() == 1 && scene->FindAssetReferences(mesh.AlbedoHandle).size() == 1, "Live asset references lost");
    const auto* descriptor = ComponentRegistry::Get().Find(UUID(ComponentIds::MeshRenderer));
    Check(descriptor && descriptor->ScriptAccessible, "Mesh missing script descriptor");
    const auto& primitive = descriptor->Properties[3];
    Check(!primitive.Set(cube, int32_t(8), error) && mesh.PrimitiveType == 1, "Invalid primitive accepted");
    Check(!descriptor->Properties[7].Set(cube, 0.0f, error), "Invalid roughness accepted");
    YAML::Node legacy = YAML::Load(document);
    std::function<void(YAML::Node)> downgrade = [&](YAML::Node node) {
        if (node.IsMap() && node["StableName"] && node["StableName"].as<std::string>() == "TomCat.MeshRenderer") {
            node["SchemaVersion"] = 1;
            YAML::Node properties(YAML::NodeType::Sequence);
            for (auto property : node["Properties"]) if (property["PropertyId"].as<uint64_t>() < 1606) properties.push_back(property);
            node["Properties"] = properties; return;
        }
        if (node.IsMap()) for(auto child : node) downgrade(child.second);
        else if(node.IsSequence()) for(auto child : node) downgrade(child);
    };
    downgrade(legacy); YAML::Emitter output; output << legacy;
    const std::string oldDocument = output.c_str();
    auto unsupported = CreateRef<Scene>();
    Check(!SceneArchiveCodec::Decode({oldDocument.begin(), oldDocument.end()}, unsupported, "v1.scene", false),
        "Unsupported Mesh schema 1 was accepted");
}

static std::vector<uint8_t> HDRSource()
{
    const std::string header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
    std::vector<uint8_t> bytes(header.begin(), header.end());
    for(int i=0;i<4;i++) bytes.insert(bytes.end(), {128, 64, 32, 132}); // Linear RGB = 8, 4, 2.
    return bytes;
}
static void TestHDR()
{
    static_assert(static_cast<uint32_t>(TextureArtifactFormat::BC1) == 3);
    static_assert(static_cast<uint32_t>(TextureArtifactFormat::BC5) == 4);
    static_assert(static_cast<uint32_t>(TextureArtifactFormat::ASTC4x4) == 5);
    static_assert(static_cast<uint32_t>(TextureArtifactFormat::ETC2RGBA8) == 6);
    static_assert(static_cast<uint32_t>(TextureArtifactFormat::RGBA32F) == 7);
    std::vector<uint8_t> bytes; std::string error; TextureArtifactView view;
    const AssetImportSettings settings{
        {"filterMode", "nearest"}, {"wrapU", "clamp"}, {"wrapV", "clamp"}};
    Check(BuildTextureArtifact(HDRSource(), settings, "editor", bytes, error), error);
    Check(ParseTextureArtifact(bytes, view, error), error);
    Check(view.Format == TextureArtifactFormat::RGBA32F && !view.SRGB && view.Mips.size() == 2, "HDR format/mips lost");
    Check(view.Sampling.Filter == TextureFilterMode::Nearest && view.Sampling.WrapU == TextureWrapMode::Clamp
        && view.Sampling.WrapV == TextureWrapMode::Clamp, "HDR nearest/clamp sampling settings were lost");
    float red = 0; std::memcpy(&red, view.Mips[0].Bytes.data(), sizeof(red)); Check(red == 8, "HDR highlight clipped");
    std::vector<uint8_t> preview;
    Check(DecompressTextureMip(view.Mips[0], view.Format, preview, error) && preview.size() == 16, "HDR preview failed");
    bytes.pop_back(); Check(!ParseTextureArtifact(bytes, view, error), "Truncated HDR accepted");
}

static const std::string ModelSource = R"MODEL({"asset":{"version":"2.0"},"buffers":[{"uri":"data:application/octet-stream;base64,AAAAvwAAAL8AAAAAAAAAPwAAAL8AAAAAAAAAAAAAAD8AAAAAAAABAAIA","byteLength":42}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[-0.5,-0.5,0],"max":[0.5,0.5,0]},{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}],"materials":[{"pbrMetallicRoughness":{"baseColorFactor":[0.3,0.5,0.7,1]}}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],"nodes":[{"mesh":0,"translation":[0,0,2]}],"scenes":[{"nodes":[0]}],"scene":0})MODEL";

static void TestModelArtifact()
{
    const std::string& source = ModelSource;
    std::vector<uint8_t> packed;
    std::string error;
    Check(BuildMeshArtifact({reinterpret_cast<const uint8_t*>(source.data()), source.size()}, "memory.gltf", packed, error), error);
    MeshArtifact mesh;
    Check(DecodeMeshArtifact(packed, mesh, error), error);
    Check(mesh.GetVertexCount() == 3 && mesh.GetIndexCount() == 3 && mesh.GetParts().size() == 1, "Model geometry/parts lost");
    MeshArtifactVertex vertex;
    Check(mesh.DecodeVertex(0, vertex) && std::abs(vertex.Position[2] - 2.0f) < 0.001f, "Model node transform lost");
    Check(std::abs(mesh.GetParts()[0].Color[0] - 0.3f) < 0.001f, "Model material color lost");

    struct Fixture {
        std::filesystem::path Root = std::filesystem::temp_directory_path()
            / UTF8ToPath("tomcat_3d_模型_" + std::to_string(static_cast<uint64_t>(UUID())));
        ~Fixture() { AssetManager::Get().Shutdown(); std::error_code ignored; std::filesystem::remove_all(Root, ignored); }
    } fixture;
    auto& assets = AssetManager::Get();
    assets.Shutdown();
    std::filesystem::create_directories(fixture.Root / "Assets");
    const auto modelPath = fixture.Root / "Assets" / UTF8ToPath("模型.gltf");
    std::string externalSource = source;
    const size_t bufferUri = externalSource.find("data:application/octet-stream;base64,");
    const size_t bufferUriEnd = externalSource.find('"', bufferUri);
    externalSource.replace(bufferUri, bufferUriEnd - bufferUri, "几何.bin");
    { std::ofstream file(modelPath); file << externalSource; }
    const auto writeGeometry = [&](float z)
    {
        const std::array<float, 9> positions{-0.5f, -0.5f, z, 0.5f, -0.5f, z, 0, 0.5f, z};
        const std::array<uint16_t, 3> indices{0, 1, 2};
        std::ofstream file(fixture.Root / "Assets" / UTF8ToPath("几何.bin"), std::ios::binary);
        file.write(reinterpret_cast<const char*>(positions.data()), sizeof(positions));
        file.write(reinterpret_cast<const char*>(indices.data()), sizeof(indices));
    };
    writeGeometry(0);
    Check(assets.Initialize(fixture.Root / "Assets", fixture.Root / "Library"), "Asset initialization failed");
    const auto modelHandle = assets.ImportAsset(modelPath);
    Check(static_cast<uint64_t>(modelHandle) != 0, "Model not registered");
    auto imported = assets.LoadMesh(modelHandle);
    Check(imported.Succeeded() && imported.Asset.DecodeVertex(0, vertex)
        && std::abs(vertex.Position[2] - 2.0f) < 0.001f,
        "Unicode model path or external buffer failed to import");
    writeGeometry(1);
    auto refreshed = assets.LoadMesh(modelHandle);
    Check(refreshed.Succeeded() && refreshed.Asset.DecodeVertex(0, vertex)
        && std::abs(vertex.Position[2] - 3.0f) < 0.001f,
        "External model buffer change reused stale geometry");
    auto hdr = HDRSource();
    { std::ofstream file(fixture.Root / "Assets/sky.hdr", std::ios::binary); file.write(reinterpret_cast<const char*>(hdr.data()), hdr.size()); }
    const auto skyHandle = assets.ImportAsset(fixture.Root / "Assets/sky.hdr");
    Check(static_cast<uint64_t>(skyHandle) != 0, "HDR registration failed");
    auto scene = CreateRef<Scene>();
    scene->CreateEntity("Sky").AddComponent<Environment3D>().Panorama = skyHandle;
    scene->CreateEntity("Packed model").AddComponent<MeshComponent>().MeshHandle = modelHandle;
    std::string document;
    Check(SceneArchiveCodec::Encode(scene, document, error), error);
    { std::ofstream file(fixture.Root / "Assets/entry.tomcat"); file << document; }
    const auto sceneHandle = assets.ImportAsset(fixture.Root / "Assets/entry.tomcat");
    const auto package = fixture.Root / "game.tcpak";
    Check(assets.CookToPackage(package, sceneHandle), "3D scene cook failed");
    assets.Shutdown();
    std::filesystem::rename(fixture.Root / "Assets", fixture.Root / "AuthoringUnavailable");
    Check(assets.MountCookedPackage(package), "3D package mount failed");
    auto cooked = assets.LoadMesh(modelHandle);
    Check(cooked.Succeeded() && cooked.Asset.GetParts().size() == 1
        && std::abs(cooked.Asset.GetParts()[0].Color[0] - 0.3f) < 0.001f
        && cooked.Asset.DecodeVertex(0, vertex) && std::abs(vertex.Position[2] - 3.0f) < 0.001f,
        "Cooked model required authoring files or lost material/updated geometry");
    auto cookedSky = assets.LoadImportedArtifact(skyHandle); TextureArtifactView skyView;
    Check(cookedSky.Succeeded() && ParseTextureArtifact(cookedSky.Artifact.Bytes, skyView, error)
        && skyView.Format == TextureArtifactFormat::RGBA32F, "Cook lost HDR panorama dependency");
    assets.Shutdown();
    packed.pop_back();
    Check(!DecodeMeshArtifact(packed, mesh, error), "Truncated model artifact accepted");
}

static constexpr uint64_t RobotMesh=810000000000000002ULL, RobotRig=RobotMesh+1, IdleClip=RobotMesh+2, WalkClip=RobotMesh+3;

static void WriteProductionScene(const std::filesystem::path& path) {
    auto scene=CreateRef<Scene>();scene->SetSceneName("Production 3D");
    auto camera=scene->CreateEntityWithUUID(UUID(701),"Camera");
    camera.AddComponent<C_Camera>()._Camera.SetPerspective(glm::radians(50.f),.1f,150);
    camera.GetComponent<Transform>()._Translation={0,1.4f,-5};
    camera.GetComponent<Transform>()._Rotation.x=glm::radians(12.f);
    camera.AddComponent<AudioListener>();
    auto sky=scene->CreateEntityWithUUID(UUID(702),"Sky");
    sky.AddComponent<Environment3D>().ShowSky=true;
    auto sun=scene->CreateEntityWithUUID(UUID(703),"Sun");sun.AddComponent<Light3D>().ShadowExtent=40;
    sun.GetComponent<Transform>()._Rotation=glm::radians(glm::vec3(45,-25,0));
    auto ground=scene->CreateEntityWithUUID(UUID(704),"Ground");
    auto& floor=ground.AddComponent<MeshComponent>();floor.PrimitiveType=1;floor.Color={.12f,.16f,.2f,1};
    ground.GetComponent<Transform>()._Scale={25,.15f,100};ground.GetComponent<Transform>()._Translation={0,-.65f,42};
    auto rig=scene->CreateEntityWithUUID(UUID(705),"Animated armature");
    auto& mesh=rig.AddComponent<SkinnedMeshComponent>();mesh.MeshHandle=AssetHandle(RobotMesh);mesh.Skeleton=AssetHandle(RobotRig);
    auto& animator=rig.AddComponent<Animator3DComponent>();animator.Clip=AssetHandle(WalkClip);
    {
        CSharpScriptEntry entry;entry.AttachmentID=UUID(810000000000000010ULL);
        entry.ScriptAsset=AssetHandle(RobotMesh+7);entry.LastKnownClassName="ArmatureDemo";
        rig.AddComponent<CSharpScripts>().Scripts.push_back(std::move(entry));
    }
    auto socket=scene->CreateEntityWithUUID(UUID(706),"Hand light");
    auto& attachment=socket.AddComponent<BoneAttachmentComponent>();attachment.Target=rig.GetUUID();attachment.Bone="Hand";attachment.Offset.x=.5f;
    auto& sparks=socket.AddComponent<ParticleSystem3D>();sparks.Preview=true;sparks.Shape=3;sparks.Rate=20;sparks.Radius=.08f;sparks.StartSize=.08f;
    sparks.StartColor={1,.5f,.1f,1};sparks.EndColor={1,.05f,.01f,0};sparks.Additive=true;
    auto& light=socket.AddComponent<Light3D>();light.Type=2;light.Color={1,.6f,.2f,1};light.Range=9;
    auto glass=scene->CreateEntityWithUUID(UUID(707),"Glass");
    auto& sphere=glass.AddComponent<MeshComponent>();sphere.PrimitiveType=3;sphere.MaterialSlots={AssetHandle(RobotMesh+5)};
    glass.GetComponent<Transform>()._Translation={-1.3f,.15f,.3f};
    auto& audio=glass.AddComponent<AudioSource>();audio.Clip=AssetHandle(RobotMesh+6);audio.SpatialMode=2;audio.SpatialBlend=1;audio.Volume=.2f;
    for(int row=0;row<2;++row) for(int col=0;col<4;++col) {
        auto ball=scene->CreateEntityWithUUID(UUID(710+4*row+col),"PBR sphere "+std::to_string(4*row+col));
        auto& surface=ball.AddComponent<MeshComponent>();surface.PrimitiveType=3;
        surface.Metallic=float(row);surface.Roughness=.08f+col*.28f;
        surface.Color=row?glm::vec4(.86f,.54f,.2f,1):glm::vec4(.17f,.46f,.72f,1);
        auto& transform=ball.GetComponent<Transform>();
        transform._Translation={(col-1.5f)*1.35f,0,2.5f+2.f*row};transform._Scale=glm::vec3(.8f);
    }
    for(auto raw:scene->GetRegistry().view<Transform>()) {
        auto& t=scene->GetRegistry().get<Transform>(raw);
        t._LocalTranslation=t._Translation;t._LocalRotation=t._Rotation;t._LocalScale=t._Scale;
    }
    Check(scene->SyncTransformHierarchy(),"Production hierarchy failed");
    std::string document,error;Check(SceneArchiveCodec::Encode(scene,document,error),error);
    std::ofstream output(path);output<<document;Check(bool(output),"Production scene write failed");
}

static void TestSamples()
{
    struct Fixture
    {
        std::filesystem::path Root = std::filesystem::temp_directory_path()
            / ("tomcat_3d_samples_" + std::to_string(static_cast<uint64_t>(UUID())));
        ~Fixture()
        {
            AssetManager::Get().Shutdown();
            std::error_code ignored;
            std::filesystem::remove_all(Root, ignored);
        }
    } fixture;
    auto& assets = AssetManager::Get();
    for (const char* name : {"PBRLighting", "Primitives3D", "Production3D"})
    {
        const auto project = Project::Inspect(std::filesystem::path("Samples") / name / "Project.tcproj");
        Check(project && project->IsValid(), std::string("Sample project failed to load: ") + name);
        const auto root = fixture.Root / name;
        std::filesystem::create_directories(root);
        std::filesystem::copy(project->GetAssetPath(), root / "Assets", std::filesystem::copy_options::recursive);
        // The native-only cook fixture runs without a C# project build. The published sample exercises the script host.
        if(std::string_view(name)=="Production3D") {
            const auto path=root/"Assets/Scene/sample.tomcat";
            std::ifstream file(path,std::ios::binary);
            std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file),{}};file.close();
            auto authored=CreateRef<Scene>();
            Check(SceneArchiveCodec::Decode(bytes,authored,path,false),"Production source scene did not decode");
            auto robot=authored->FindEntityByUUID(UUID(705));
            Check(robot && robot.HasComponent<CSharpScripts>() && robot.GetComponent<CSharpScripts>().Scripts.size()==1,
                "Packaged script missing from authored armature");
            robot.RemoveComponent<CSharpScripts>();
            std::string nativeScene,error;
            Check(SceneArchiveCodec::Encode(authored,nativeScene,error),error);
            std::ofstream output(path);output<<nativeScene;Check(bool(output),"Native cook fixture write failed");
        }
        Check(assets.Initialize(root / "Assets", root / "Library"), "Sample asset initialization failed");
        const bool production=std::string_view(name)=="Production3D";
        if(production) {
            const auto fbx=root/"Assets/Armature.fbx";
            std::filesystem::copy_file("Tests/Renderer3DRegression/fixtures/Armature.fbx",fbx);
            auto fbxHandle=assets.ImportAsset(fbx);
            auto imported=assets.LoadMesh(fbxHandle);
            Check(imported.Succeeded() && imported.Asset.GetSkeleton().FindBone("Hand")>=0 &&
                imported.Asset.GetSkeleton().Clips.size()==3 && !imported.Asset.GetSkeleton().Skin.empty(),
                "FBX skin/clip import failed: "+imported.Error);
            std::ifstream input(fbx,std::ios::binary);std::string text{std::istreambuf_iterator<char>(input),{}};input.close();
            const std::string original="AnimStack::Walk";
            auto at=text.find(original);Check(at!=std::string::npos,"FBX fixture is missing Walk");
            text.replace(at,original.size(),"AnimStack::Sprint");
            {std::ofstream changed(fbx,std::ios::binary);changed<<text;}
            Check(assets.ImportAsset(fbx)==fbxHandle,"FBX hot reload replaced the parent asset handle");
            auto updated=assets.LoadMesh(fbxHandle);
            Check(updated.Succeeded() && updated.Asset.GetSkeleton().FindClip("Sprint")>=0 &&
                updated.Asset.GetSkeleton().FindClip("Walk")<0,"FBX hot reload retained stale clip data");
            auto mesh=assets.LoadMesh(AssetHandle(RobotMesh));
            Check(mesh.Succeeded(),"Skinned glTF import failed: "+mesh.Error);
            const auto& part=mesh.Asset.GetParts().front();
            std::string mapError;
            auto checkMap=[&](const std::vector<uint8_t>& bytes,bool srgb) {
                TextureArtifactView map;
                Check(ParseTextureArtifact(bytes,map,mapError) && map.SRGB==srgb && !map.Mips.empty(),
                    "Cooked PBR texture color space or mip chain was lost: "+mapError);
            };
            checkMap(part.Texture,true);
            for(size_t map=0;map<part.Material.Maps.size();++map) checkMap(part.Material.Maps[map],map==3);
            const auto& rig=mesh.Asset.GetSkeleton();
            Check(rig.Bones.size()>=2 && rig.FindBone("Hand")>=0 && rig.Clips.size()==3
                && rig.Skin.size()==mesh.Asset.GetVertexCount(),"Missing cooked bones, vertex weights or animation tracks");
            std::vector<BonePose> pose;std::vector<glm::mat4> global,skin;
            rig.Sample(rig.FindClip("Walk"),.5f,pose);rig.Matrices(pose,global,skin);
            Check(std::abs(skin[rig.FindBone("Hand")][0].y)>.5f,"Animated wrist did not rotate");
        }
        const auto sceneHandle = project->GetBuildSettings().EntrySceneHandle;
        const auto source = assets.LoadImportedArtifact(sceneHandle);
        Check(source.Succeeded(), "Sample scene import failed: " + source.Error);
        auto scene = CreateRef<Scene>();
        Check(SceneArchiveCodec::Decode(source.Artifact.Bytes, scene, root / "sample.tomcat", false),
            std::string("Sample current-schema decode failed: ") + name);
        Check(!scene->GetRegistry().view<MeshComponent>().empty()
            && !scene->GetRegistry().view<Light3D>().empty()
            && !scene->GetRegistry().view<Environment3D>().empty(), "Sample lost its 3D components");
        if(production) {
            auto camera=scene->FindEntityByUUID(UUID(701));
            Check(camera && camera.GetComponent<Transform>()._Translation.z < -4 &&
                scene->FindEntityByUUID(UUID(717)), "Production camera placement or PBR sphere matrix lost on reload");
        }
        const auto entityCount = scene->GetEntityOrder().size();
        const auto package = root / "sample.tcpak";
        Check(assets.CookToPackage(package, sceneHandle), "Sample cook failed");
        assets.Shutdown();
        std::filesystem::rename(root / "Assets", root / "AuthoringUnavailable");
        Check(assets.MountCookedPackage(package), "Sample package mount failed");
        const auto cooked = assets.LoadImportedArtifact(sceneHandle);
        Check(cooked.Succeeded(), "Sample packaged scene unavailable");
        if(production) {
            AssetHandle owner(0);std::string clipName;
            Check(assets.ResolveRigChild(AssetHandle(WalkClip),AssetType::SkeletalClip,owner,clipName)
                && uint64_t(owner)==RobotMesh && clipName=="Walk" && assets.LoadMesh(owner).Succeeded(),"Source-free skeletal subassets failed");
        }
        auto restored = CreateRef<Scene>();
        Check(SceneArchiveCodec::Decode(cooked.Artifact.Bytes, restored, "packaged-sample.tomcat", false)
            && restored->GetEntityOrder().size() == entityCount, "Sample cook/load lost scene entities");
        assets.Shutdown();
    }
}

static void TestMeshBounds()
{
    glm::vec3 minimum, maximum;
    auto cube = Mesh::CreateCube();
    Check(cube->GetBounds(minimum, maximum) && minimum == glm::vec3(-0.5f) && maximum == glm::vec3(0.5f),
        "Cube local bounds are incorrect");
    auto plane = Mesh::CreateGroundPlane();
    Check(plane->GetBounds(minimum, maximum) && minimum == glm::vec3(-5, 0, -5)
        && maximum == glm::vec3(5, 0, 5), "Plane local bounds are incorrect");
    const std::vector<Vertex> vertices{
        {{-1, -2, 3}, {0, 0, 1}, {0, 0}},
        {{2, -2, 3}, {0, 0, 1}, {1, 0}},
        {{0, 4, 3}, {0, 0, 1}, {0, 1}},
        {{1000, 1000, 1000}, {0, 0, 1}, {0, 0}}};
    auto subset = Mesh::Create(vertices, {0, 1, 2});
    Check(subset->GetBounds(minimum, maximum) && minimum == glm::vec3(-1, -2, 3)
        && maximum == glm::vec3(2, 4, 3), "Unused vertices expanded the drawable mesh bounds");
    std::vector<uint8_t> packed;
    std::string error;
    Check(BuildMeshArtifact({reinterpret_cast<const uint8_t*>(ModelSource.data()), ModelSource.size()},
        "bounds.gltf", packed, error), error);
    MeshArtifact artifact;
    Check(DecodeMeshArtifact(packed, artifact, error), error);
    auto model = Model::FromArtifact(artifact);
    Check(model && model->GetBounds(minimum, maximum)
        && glm::length(minimum - glm::vec3(-0.5f, -0.5f, 2)) < 0.0001f
        && glm::length(maximum - glm::vec3(0.5f, 0.5f, 2)) < 0.0001f,
        "Imported model bounds lost the baked node transform");
}

static void TestImportedMeshCache()
{
    struct Fixture {
        std::filesystem::path Root = std::filesystem::temp_directory_path()
            / ("tomcat_mesh_cache_" + std::to_string(uint64_t(UUID())));
        ~Fixture() { AssetManager::Get().Shutdown(); std::error_code ignored; std::filesystem::remove_all(Root, ignored); }
    } fixture;
    const auto dir = fixture.Root / "Assets";
    std::filesystem::create_directories(dir);
    { std::ofstream file(dir / "shared.gltf"); file << ModelSource; }
    auto& assets = AssetManager::Get();
    Check(assets.Initialize(dir, fixture.Root / "Library"), "Mesh cache fixture initialization failed");
    const auto handle = assets.ImportAsset(dir / "shared.gltf");
    MeshCache cache;
    MeshComponent first, second;
    first.MeshHandle = second.MeshHandle = handle;
    cache.Resolve(first);
    cache.Resolve(second);
    Check(first.Model && second.Model == first.Model, "Imported mesh was decoded separately for two components");
    const auto original = first.Model;
    std::string moved = ModelSource;
    const std::string translation = "\"translation\":[0,0,2]";
    moved.replace(moved.find(translation), translation.size(), "\"translation\":[0,0,4]");
    { std::ofstream file(dir / "shared.gltf"); file << moved; }
    Check(assets.ImportAsset(dir / "shared.gltf") == handle, "Reimport changed mesh identity");
    cache.Resolve(first);
    cache.Resolve(second);
    glm::vec3 lo, hi;
    Check(first.Model && first.Model != original && first.Model == second.Model
        && first.Model->GetBounds(lo, hi) && lo.z == 4, "Reimport left stale shared geometry");
    const std::weak_ptr<Model> old = first.Model;
    first = {};
    second = {};
    Check(old.expired(), "Geometry cache pinned an unloaded model");
    first.MeshHandle = handle;
    cache.Resolve(first);
    Check(first.Model && first.Model->GetSubmeshes().size() == 1, "Expired model cache entry did not reload");
}

static void TestFrustum()
{
    const Frustum gl(glm::mat4(1));
    const Frustum zo(glm::mat4(1), true);
    Check(gl.Intersects({}) && zo.Intersects({}), "Unknown bounds must remain visible");
    const RenderBounds negativeZ{{0, 0, -.5f}, {.1f,.1f,.1f}, true};
    Check(gl.Intersects(negativeZ) && !zo.Intersects(negativeZ), "Incorrect clip-space near plane");
    auto rotated = glm::rotate(glm::mat4(1), glm::radians(45.f), glm::vec3(0,0,1));
    auto transform = glm::translate(glm::mat4(1), glm::vec3(2,0,0)) *
        glm::scale(rotated, glm::vec3(-4,.1f,2));
    Check(gl.Intersects(RenderBounds::Transform(glm::vec3(-.5f),glm::vec3(.5f),transform)),
        "Mirrored nonuniform bounds crossing the right frustum plane were lost");
    transform[3].x += 4;
    Check(!gl.Intersects(RenderBounds::Transform(glm::vec3(-.5f),glm::vec3(.5f),transform)),
        "Outside transformed bounds were retained");
}

static void TestIndirectScene(const Ref<Framebuffer> &buffer, const Ref<Mesh> &grid) {
    GpuSceneCache cache;
    auto cube = Mesh::GetSharedPrimitive(MeshPrimitive::Cube);
    SceneCamera camera;
    camera.SetViewportSize(128, 128);
    camera.SetPerspective(glm::radians(60.f), .1f, 10000);
    auto pose = [](glm::vec3 p, glm::vec3 size) { return glm::scale(glm::translate(glm::mat4(1), p), size); };
    const auto hidden = pose({0, 0, 10}, {.02f, .02f, .02f});
    const auto outside = pose({1000, 0, 10}, {.02f, .02f, .02f});
    for (int frame = 0; frame < 4; ++frame) {
        buffer->Bind();
        RenderCommand::Clear();
        buffer->ClearAttachment(1, -1);
        Renderer3D::ResetStats();
        Renderer3D::BeginScene(camera, glm::mat4(1));
        Renderer3D::SetGpuSceneCache(&cache);
        Renderer3D::Light light;
        light.CastShadows = true;
        light.Direction = {0, -1, 1};
        light.ShadowExtent = 24;
        Renderer3D::SetLighting(frame == 3 ? std::vector<Renderer3D::Light>{light} : std::vector<Renderer3D::Light>{},
                                {});
        Renderer3D::SetSurface({});
        Renderer3D::DrawMesh(cube, pose({frame >= 2 ? 20.f : 0.f, 0, 3}, {1.6f, 2, .2f}), nullptr, glm::vec4(1), false,
                             100);
        Renderer3D::DrawMesh(grid, pose({20, 0, 45}, {1, 1, 1}), nullptr, glm::vec4(1), false, 101);
        for (int i = 2; i < 100000; ++i)
            Renderer3D::DrawMesh(cube, i < 50002 ? hidden : outside, nullptr, glm::vec4(1), false, 200 + i);
        Renderer3D::Surface glass;
        glass.Material=CreateRef<PBRMaterial3D>();glass.Material->Mode=RenderMode3D::Transparent;
        glass.Material->DoubleSided=true;Renderer3D::SetSurface(glass);
        Renderer3D::DrawMesh(cube,pose({-1,0,3},{.15f,.15f,.15f}),{},glm::vec4(1,1,1,.5f),false,901);
        Renderer3D::EndScene();
        const auto stats = Renderer3D::GetStatsBlocking();
        std::cout << "Indirect 100k frame " << frame << " draws=" << stats.IndirectDrawCalls
                  << " visible=" << stats.MainVisibleCount << " updates=" << stats.GpuObjectUpdates
                  << " triangles=" << stats.MainTriangles << std::endl;
        if (cache.Unavailable) {
            std::cout << "Device selected the instancing fallback" << std::endl;
            return;
        }
        Check(stats.IndirectDrawCalls > 0 && stats.MainLodCounts[3] == 1, "GPU indirect/LOD path was bypassed");
        Check(stats.MainVisibleCount == (frame >= 2 ? 50002 : 3), "GPU frustum, occlusion or disocclusion mismatch");
        Check(stats.GpuObjectUpdates == (frame == 0   ? 100000
                                         : frame == 2 ? 1
                                                      : 0),
              "Resident object updates were not incremental");
        Check(buffer->ReadPixel(1, 113, 64) == 101, "Merged indirect geometry or LOD lost picking");
        if (frame == 3)
            Check(stats.ShadowDrawCalls > 0 && stats.ShadowVisibleCount > 0 && stats.ShadowTriangles > 0,
                  "Independent GPU-driven shadow pass missing");
        if (frame < 2)
            Check(buffer->ReadPixel(1, 64, 64) == 100, "Indirect occluder picking failed");
    }
}

static void TestVfxBursts(const Ref<Framebuffer>& buffer)
{
    SceneCamera camera;
    camera.SetViewportSize(128,128);
    camera.SetPerspective(glm::radians(60.f),.1f,100.f);
    Renderer3D::Environment environment;
    environment.ShowSky=false;
    Renderer3D::Init();
    Check(Renderer3D::GpuParticlesAvailable(),"GPU particle shader unavailable");
    VfxGraph graph;
    graph.Speed=graph.Lift=graph.Gravity=0;
    graph.Count=1;
    graph.Size=graph.EndSize=1;
    graph.Color=graph.EndColor={1,0,0,1};
    auto render=[&](bool emit,float age=0,bool multiple=false)
    {
        buffer->Bind();
        RenderCommand::SetClearColor({0,0,0,1});
        RenderCommand::Clear();
        buffer->ClearAttachment(1,-1);
        Renderer3D::ResetStats();
        Renderer3D::BeginScene(camera,glm::mat4(1));
        Renderer3D::SetLighting({},environment);
        if (multiple) Renderer3D::SubmitBurst({graph,{20,0,3},10,0});
        if (emit) Renderer3D::SubmitBurst({graph,{0,0,3},17,age});
        Renderer3D::EndScene();
        auto stats=Renderer3D::GetStatsBlocking();
        Check(stats.IndirectDrawCalls==(emit ? (multiple ? 2 : 1) : 0),"Particle indirect path bypassed");
        Check(stats.InstancedBatches==(emit ? (multiple ? 2 : 1) : 0),"Unexpected particle batch count");
        std::vector<uint8_t> pixels;
        Check(buffer->ReadColorAttachment(0,pixels) && pixels.size()==128*128*4,"Particle readback failed");
        Check(buffer->ReadPixel(1,64,64)==-1,"Particles overwrote picking");
        return pixels[4*(128*64+64)];
    };
    Check(render(true)>128,"GPU burst produced no color");
    Check(render(false)<16,"Expired particles leaked into another camera");
    graph.Count=100000;
    graph.Size=.04f;
    graph.Sphere=graph.Stretched=true;
    graph.Additive=false;
    Check(render(true)>100,"100k particle batch lost");
    graph.Count=3;
    graph.Size=1;
    graph.Interval=.1f;
    graph.Lifetime=.05f;
    graph.Additive=true;
    Check(render(true)>128,"Staggered particle spawn lost");
    Check(render(true,.07f)<16,"Expired particles survived compaction");
    Check(render(true,.1f,true)>128,"Second indirect base instance or rate emission lost");
    std::cout<<"GPU particles: color, picking, camera isolation and 100k instances passed"<<std::endl;
}

static void BenchmarkVfx(const Ref<Framebuffer>& buffer) {
    SceneCamera camera;
    camera.SetViewportSize(1920,1080);
    camera.SetPerspective(glm::radians(60.f),.1f,100.f);
    Renderer3D::Environment environment;
    environment.ShowSky=false;
    VfxGraph g;
    g.Lifetime=2;
    g.Sphere=true;
    g.Count=100000;
    g.Size=g.EndSize=.02f;
    g.Color=g.EndColor={1,.5f,.2f,.6f};
    auto& profiler=FrameProfiler::Get();
    auto& device=RHI::RenderDevice::Get();
    profiler.Clear();
    profiler.SetRecording(true);
    buffer->Bind();
    for(int round=0;round<3;++round) {
        std::vector<double> times;
        for(int i=0;i<1500;++i) {
            const auto id=profiler.BeginFrame(1./60.);
            device.BeginProfileFrame(id);
            RenderCommand::Clear();
            Renderer3D::ResetStats();
            Renderer3D::BeginScene(camera,glm::mat4(1));
            Renderer3D::SetLighting({},environment);
            Renderer3D::SubmitBurst({g,{0,0,12},42,.15f+float(i%300)/600.f});
            Renderer3D::EndScene();
            device.EndProfileFrame();
            profiler.EndFrame(id);
            device.WaitIdle();
            device.BeginProfileFrame(0);
            Check(Renderer3D::GetStatsBlocking().IndirectDrawCalls==1,"Indirect benchmark fallback");
            if(i<300) continue;
            FrameProfile frame;
            if(profiler.ReadFrame(id,frame))
                for(const auto& pass:frame.GpuPasses)
                    if(pass.Name=="GPU Particles") times.push_back(pass.DurationMilliseconds);
        }
        Check(times.size()==1200,"Missing GPU particle timestamps");
        std::sort(times.begin(),times.end());
        std::cout<<"VFX GPU 1080p 100k round="<<round+1<<" samples="<<times.size()<<" P50="<<times[599]
            <<" P95="<<times[1139]<<" P99="<<times[1187]<<" ms"<<std::endl;
    }
    profiler.SetRecording(false);
    buffer->Unbind();
}

static void TestImportedLods(const Ref<Framebuffer> &buffer) {
    struct Fixture {
        std::filesystem::path Root =
            std::filesystem::temp_directory_path() / ("tomcat_lods_" + std::to_string(uint64_t(UUID())));
        ~Fixture() {
            AssetManager::Get().Shutdown();
            std::error_code ec;
            std::filesystem::remove_all(Root, ec);
        }
    } fixture;
    const auto assetsDir = fixture.Root / "Assets";
    std::filesystem::create_directories(assetsDir);
    const auto path = assetsDir / "grid.obj";
    std::ostringstream obj;
    constexpr int n = 32;
    for (int y = 0; y <= n; ++y)
        for (int x = 0; x <= n; ++x)
            obj << "v " << float(2 * x - n) / n << ' ' << float(2 * y - n) / n << " 0\n";
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const int a = 1 + x + y * (n + 1);
            obj << "f " << a << ' ' << a + 1 << ' ' << a + n + 2 << ' ' << a + n + 1 << '\n';
        }
    const auto source = obj.str();
    {
        std::ofstream file(path);
        file << source;
    }
    std::vector<uint8_t> packed;
    std::string error;
    Check(BuildMeshArtifact({reinterpret_cast<const uint8_t *>(source.data()), source.size()}, path, packed, error),
          error);
    MeshArtifact artifact;
    Check(DecodeMeshArtifact(packed, artifact, error) && artifact.GetLods().size() == 3,
          "Expected three packed mesh LODs");
    std::fill(packed.end() - 4, packed.end(), uint8_t(255));
    Check(!DecodeMeshArtifact(packed, artifact, error), "Invalid LOD index accepted");
    auto &assets = AssetManager::Get();
    Check(assets.Initialize(assetsDir, fixture.Root / "Library"), "LOD assets initialization failed");
    MeshComponent component;
    component.MeshHandle = assets.ImportAsset(path);
    MeshCache cache;
    cache.Resolve(component);
    Check(component.MeshAsset && component.MeshAsset->GetLodCount() == 4, "Cooked LODs missing from runtime mesh");
    SceneCamera camera;
    camera.SetViewportSize(128, 128);
    camera.SetPerspective(glm::radians(60.f), .1f, 10000.f);
    Renderer3D::Environment environment;
    environment.ShowSky = false;
    const std::array<float, 5> distances{3.f, 10.f, 22.f, 45.f, 3000.f};
    uint64_t previous = UINT64_MAX;
    for (unsigned l = 0; l < distances.size(); ++l) {
        buffer->Bind();
        RenderCommand::Clear();
        buffer->ClearAttachment(1, -1);
        Renderer3D::ResetStats();
        Renderer3D::BeginScene(camera, glm::mat4(1));
        Renderer3D::SetLighting({}, environment);
        Renderer3D::SetSurface({});
        Renderer3D::DrawMesh(component.MeshAsset, glm::translate(glm::mat4(1), glm::vec3(0, 0, distances[l])), nullptr,
                             glm::vec4(1), false, 728);
        Renderer3D::EndScene();
        const auto stats = Renderer3D::GetStatsBlocking();
        Check(stats.MainTriangles < previous, "Projected LOD did not reduce triangle count");
        previous = stats.MainTriangles;
        const int id = buffer->ReadPixel(1, 64, 64);
        std::cout << "Imported LOD distance=" << distances[l] << " triangles=" << previous << " pick=" << id << '\n';
        if (l < 4)
            Check(stats.MainLodCounts[l] == 1 && previous == component.MeshAsset->GetIndexCount(l) / 3 && id == 728,
                  "LOD or picking mismatch");
        else
            Check(stats.MainDrawCalls == 0 && id == -1, "Subpixel mesh was submitted");
    }
    std::string multipart = "mtllib two.mtl\n" + source;
    multipart.insert(multipart.find("f "), "usemtl red\n");
    const auto middle = multipart.find("f ", multipart.find("usemtl red") + source.size() / 5);
    multipart.insert(middle, "usemtl blue\n");
    {
        std::ofstream mtl(assetsDir / "two.mtl");
        mtl << "newmtl red\nKd 1 0 0\nnewmtl blue\nKd 0 0 1\n";
    }
    const auto modelPath = assetsDir / "two.obj";
    {
        std::ofstream modelFile(modelPath);
        modelFile << multipart;
    }
    MeshComponent parts;
    parts.MeshHandle = assets.ImportAsset(modelPath);
    cache.Resolve(parts);
    Check(parts.Model && parts.Model->GetSubmeshes().size() == 2 &&
              parts.Model->GetSubmeshes()[0].Mesh->GetLodCount() > 1 &&
              parts.Model->GetSubmeshes()[1].Mesh->GetLodCount() > 1,
          "Multipart model lost its material-specific LOD chains");
    TestIndirectScene(buffer, component.MeshAsset);
}

static void TestLargeScene(const Ref<Framebuffer>& buffer)
{
    auto scene = CreateRef<Scene>();
    scene->OnViewportResize(128, 128);
    auto camera = scene->CreateEntity("Large scene camera");
    camera.AddComponent<C_Camera>()._Camera.SetOrthographic(1, .1f, 20);
    camera.AddComponent<Light3D>().Enabled = false;
    std::vector<Entity> cubes;
    cubes.reserve(10000);
    for (int i = 0; i < 10000; ++i) {
        auto entity = scene->CreateEntity("Instance " + std::to_string(i));
        auto& mesh = entity.AddComponent<MeshComponent>();
        mesh.PrimitiveType = 1;
        mesh.Color = glm::vec4(float(i % 7) / 7, .5f, 1, 1);
        mesh.Metallic = float(i % 5) / 5;
        mesh.Roughness = float(i % 13 + 1) / 14;
        auto& t = entity.GetComponent<Transform>();
        t._Translation = {(float(i % 100) + .5f) / 50 - 1 + (i >= 1000 ? 100.f : 0.f),
            (float(i / 100) + .5f) / 50 - 1, 3};
        t._Scale = {.019f, .019f, .02f};
        cubes.push_back(entity);
    }
    buffer->Bind();
    auto measure = [&](const char* label, uint32_t visible) {
        auto& profiler = FrameProfiler::Get();
        auto& device = RHI::RenderDevice::Get();
        profiler.Clear();
        profiler.SetRecording(true);
        std::vector<float> submit, flush;
        for (int frame = 0; frame < 12; ++frame) {
            Renderer3D::ResetStats();
            const auto frameID = profiler.BeginFrame(1.0 / 60.0);
            device.BeginProfileFrame(frameID);
            scene->OnRenderRuntime();
            device.EndProfileFrame();
            profiler.EndFrame(frameID);
            device.WaitIdle();
            auto stats = Renderer3D::GetStatsBlocking();
            Check(stats.SubmittedSubmeshes == visible && stats.MainVisibleCount == visible
                && stats.MeshCount == visible && stats.MainDrawCalls == 1 && stats.InstancedBatches == 1,
                "Scene index or automatic batching failed for " + std::string(label));
            if (frame >= 2) {
                submit.push_back(stats.CpuSubmitMs);
                flush.push_back(stats.CpuFlushMs);
            }
        }
        device.BeginProfileFrame(0);
        profiler.SetRecording(false);
        std::vector<double> gpu;
        const auto samples = profiler.Summaries();
        for (size_t i = 2; i < samples.size(); ++i)
            if (samples[i].GpuMilliseconds >= 0) gpu.push_back(samples[i].GpuMilliseconds);
        auto median = [](auto& values) {
            std::sort(values.begin(), values.end());
            const auto middle = values.size()/2;
            return (values[middle] + values[(values.size()-1)/2]) * .5;
        };
        std::cout << label << ": " << visible << " submitted and visible, 1 main draw, median submit "
            << median(submit) << " ms, flush " << median(flush) << " ms, GPU elapsed "
            << (gpu.empty() ? -1 : median(gpu)) << " ms\n";
    };
    measure("Sparse 10k", 1000);
    const auto shared = cubes.front().GetComponent<MeshComponent>().MeshAsset;
    for (int i = 0; i < 10000; ++i) {
        Check(cubes[i].GetComponent<MeshComponent>().MeshAsset == shared, "Duplicate primitive GPU geometry");
        if (i >= 1000) cubes[i].GetComponent<Transform>()._Translation.x -= 100;
    }
    measure("Dense 10k", 10000);
    for (int pixel : {3, 26, 64, 97, 123}) {
        const int coord = int((float(pixel) + .5f) * 100 / 128);
        Check(buffer->ReadPixel(1, pixel, pixel) == static_cast<int>(static_cast<uint32_t>(cubes[coord * 100 + coord])),
            "Instance buffer growth or entity picking failed");
    }
    std::cout << "Dense 10k scene: 10000 visible, 1 main draw, 5 picking samples passed\n";
}

static void TestLargeSceneGpuEntry(const Ref<Framebuffer> &buffer) {
    Scene scene;
    scene.OnViewportResize(128, 128);
    auto camera = scene.CreateEntity("Camera");
    camera.AddComponent<C_Camera>()._Camera.SetPerspective(glm::radians(60.f), .1f, 100);
    camera.AddComponent<Light3D>().Enabled = false;
    auto wall = scene.CreateEntity("Occluder");
    wall.AddComponent<MeshComponent>().PrimitiveType = 1;
    wall.GetComponent<Transform>()._Translation.z = 3.f;
    wall.GetComponent<Transform>()._Scale = {2, 2, .3f};
    // Seed independent roots in the ECS. Editor name allocation is outside this rendering benchmark.
    auto& registry = scene.GetRegistry();
    for (int i = 1; i < 100000; ++i) {
        const auto entity = registry.create();
        registry.emplace<ID>(entity, UUID());
        registry.emplace<Tag>(entity);
        registry.emplace<MeshComponent>(entity).PrimitiveType = 1;
        auto& transform = registry.emplace<Transform>(entity);
        transform._Translation.z = 10.f;
        transform._Scale = glm::vec3(.02f);
    }
    buffer->Bind();
    RenderCommand::Clear();
    buffer->ClearAttachment(1, -1);
    Renderer3D::ResetStats();
    scene.OnRenderRuntime();
    auto stats = Renderer3D::GetStatsBlocking();
    Check(stats.SubmittedSubmeshes == 100000 &&
              buffer->ReadPixel(1, 64, 64) == static_cast<int>(static_cast<uint32_t>(wall)),
          "Scene-owned large-scene rendering or picking failed");
    if (stats.IndirectDrawCalls)
        Check(stats.MainVisibleCount == 1, "Scene-owned occlusion did not cull hidden geometry");
    std::cout << "Scene 100k visible=" << stats.MainVisibleCount << " main draws=" << stats.MainDrawCalls
              << " indirect=" << stats.IndirectDrawCalls << std::endl;
}

static void TestCachedVisibilityTransitions(const Ref<Framebuffer>& buffer)
{
    uint32_t enter, leave;
    Renderer3D::GetGpuSceneThreshold(enter, leave);
    for (bool indirect : {false, true}) {
        Renderer3D::SetGpuSceneThreshold(indirect ? 1 : 10000, indirect ? 1 : 8000);
        Scene scene;
        auto camera = scene.CreateEntity("Camera");
        camera.AddComponent<C_Camera>()._Camera.SetPerspective(glm::radians(60.f), .1f, 100.f);
        scene.OnViewportResize(128, 128);
        auto front = scene.CreateEntity("Front");
        auto rear = scene.CreateEntity("Rear");
        auto& mesh = front.AddComponent<MeshComponent>();
        mesh.PrimitiveType = 1;
        mesh.InstanceMaterials = {CreateRef<PBRMaterial3D>()};
        rear.AddComponent<MeshComponent>().PrimitiveType = 1;
        rear.GetComponent<Transform>()._Translation.z = 7.f;
        rear.GetComponent<Transform>()._Scale = {.4f,.4f,.003f};
        auto& pose = front.GetComponent<Transform>();
        pose._Translation.z = 3.f;
        pose._Scale = {3.f,3.f,.2f};
        auto checkPick = [&](Entity expected, const char* message) {
            buffer->Bind();
            RenderCommand::Clear();
            buffer->ClearAttachment(1, -1);
            Renderer3D::ResetStats();
            scene.OnRenderRuntime();
            Check(buffer->ReadPixel(1, 64, 64) == static_cast<int>(entt::entity(expected)), message);
        };
        checkPick(front, "Initial opaque foreground missing");
        auto mat = front.GetComponent<MeshComponent>().InstanceMaterials[0];
        mat->Mode = RenderMode3D::AlphaCutout;
        mat->BaseColor.a = 0.f;
        checkPick(rear, "Cutout foreground incorrectly occluded rear mesh");
        front.GetComponent<MeshComponent>().InstanceMaterials[0]->Mode = RenderMode3D::Opaque;
        mat->BaseColor.a = 1.f;
        checkPick(front, "Opaque foreground missing after material transition");
        pose._Translation.x = 200.f;
        scene.MarkEntityTransformDirty(front);
        checkPick(rear, "Retained transform left a stale foreground");
        pose._Translation.x = 0.f;
        pose._Scale.z = 2.f;
        scene.MarkEntityTransformDirty(front);
        camera.GetComponent<Transform>()._Translation.z = 3.f;
        checkPick(front, "Camera inside closed mesh lost its interior faces");
        camera.GetComponent<Transform>()._Translation.z = 0.f;
        checkPick(front, "Exterior faces missing after leaving mesh");
        const auto old = entt::entity(front);
        scene.DestroyEntity(front);
        auto replacement = scene.CreateEntity("Replacement");
        Check(entt::to_entity(old) == entt::to_entity(entt::entity(replacement)), "Expected recycled mesh index");
        replacement.AddComponent<MeshComponent>().PrimitiveType = 1;
        replacement.GetComponent<Transform>()._Translation.z = 3.f;
        checkPick(replacement, "Recycled mesh entity was lost during refresh");
        auto& rawPose = scene.GetRegistry().get<Transform>(entt::entity(replacement));
        checkPick(replacement, "Registry access changed the visible mesh");
        rawPose._Translation.x = -200.f;
        scene.GetRegistry().patch<Transform>(entt::entity(replacement));
        const auto hit = scene.GetRenderCache().Raycast(scene, {0,0,0}, {0,0,1}, 20.f);
        Check(hit && hit->EntityID == rear.GetUUID(), "Mesh raycast used the stale retained registry transform");
        checkPick(rear, "Render after mesh raycast used stale bounds");
    }
    Renderer3D::SetGpuSceneThreshold(enter, leave);
    std::cout << "Cached visibility transitions passed\n";
}

static void TestIncrementalRenderCache100kCameraPan(const Ref<Framebuffer>& buffer)
{
    Scene scene;
    scene.OnViewportResize(128, 128);
    auto camera = scene.CreateEntity("PanCamera");
    camera.AddComponent<C_Camera>()._Camera.SetPerspective(glm::radians(50.f), .1f, 200.f);
    camera.AddComponent<Light3D>().Enabled = false;

    auto targetCube = scene.CreateEntity("TargetCenter");
    targetCube.AddComponent<MeshComponent>().PrimitiveType = 1;
    targetCube.GetComponent<Transform>()._Translation = { 0.f, 0.f, 5.f };
    targetCube.GetComponent<Transform>()._Scale = { 0.8f, 0.8f, 0.8f };

    auto doorCube = scene.CreateEntity("MovingDoorCube");
    doorCube.AddComponent<MeshComponent>().PrimitiveType = 1;
    doorCube.GetComponent<Transform>()._Translation = { -3.f, 0.f, 5.f };
    doorCube.GetComponent<Transform>()._Scale = { 0.5f, 0.5f, 0.5f };

    auto& registry = scene.GetRegistry();
    for (int i = 2; i < 100000; ++i) {
        const auto entity = registry.create();
        registry.emplace<ID>(entity, UUID());
        registry.emplace<Tag>(entity);
        registry.emplace<MeshComponent>(entity).PrimitiveType = 1;
        auto& t = registry.emplace<Transform>(entity);
        const int gx = (i % 500) - 250;
        const int gy = (i / 500) - 100;
        t._Translation = { float(gx) * 2.5f, float(gy) * 2.5f, 20.f };
        t._Scale = glm::vec3(0.4f);
    }

    buffer->Bind();
    // Warmup frame builds static tree & persistent GPU scene
    RenderCommand::Clear();
    buffer->ClearAttachment(1, -1);
    Renderer3D::ResetStats();
    scene.OnRenderRuntime();
    const auto warmStats = Renderer3D::GetStatsBlocking();
    const bool hasIndirect = warmStats.IndirectDrawCalls > 0;
    Check(buffer->ReadPixel(1, 64, 64) == static_cast<int>(static_cast<uint32_t>(targetCube)),
        "100k pan warmup picking failed");

    // 20 camera pan frames: ZERO entity changes -> ZERO proxy refreshes, ZERO tree rebuilds, ZERO GPU uploads!
    scene.GetRenderCache().ResetStats();
    std::vector<float> submitMs, flushMs;
    uint32_t totalUpdates = 0, totalIndirect = 0;
    const bool vulkan = Renderer::GetAPI() == RendererAPI::API::Vulkan;
    uint64_t vulkanBuffersWarm = 0;
    for (int f = 0; f < 20; ++f) {
        // GPU culling params, count readbacks and object staging are pooled:
        // after a few warm frames steady panning must not allocate buffers.
        if (vulkan && f == 4) vulkanBuffersWarm = VulkanDevice::Current()->SubmissionStats().BufferAllocations;
        camera.GetComponent<Transform>()._Translation.x = (f == 19) ? 0.f : (float(f - 10) * 0.35f);
        RenderCommand::Clear();
        buffer->ClearAttachment(1, -1);
        Renderer3D::ResetStats();
        scene.OnRenderRuntime();
        const auto s = Renderer3D::GetStatsBlocking();
        totalUpdates += s.GpuObjectUpdates;
        totalIndirect += s.IndirectDrawCalls;
        submitMs.push_back(s.CpuSubmitMs);
        flushMs.push_back(s.CpuFlushMs);
    }
    if (vulkan && hasIndirect)
        Check(VulkanDevice::Current()->SubmissionStats().BufferAllocations == vulkanBuffersWarm,
            "Vulkan GPU culling allocated buffers during steady camera panning");
    if (hasIndirect) {
        // Non-blocking stats never wait for GPU culling counts. When the current
        // window is still in flight they come from the newest completed window of
        // the same view, and another view never borrows them.
        auto renderWindow = [&](uint32_t view) {
            RenderCommand::Clear();
            buffer->ClearAttachment(1, -1);
            Renderer3D::ResetStats(view);
            scene.OnRenderRuntime();
        };
        renderWindow(70);
        const auto exact = Renderer3D::GetStatsBlocking();
        Check(!exact.GpuCountsPending && exact.GpuCountsWindow == exact.StatsWindow
            && exact.MainVisibleCount > 0, "Blocking stats did not finish GPU counts");
        renderWindow(70);
        const auto delayed = Renderer3D::GetStats();
        Check(delayed.StatsWindow == exact.StatsWindow + 1, "Stats window was not advanced");
        if (delayed.GpuCountsPending)
            Check(delayed.GpuCountsWindow == exact.StatsWindow
                && delayed.MainVisibleCount == exact.MainVisibleCount
                && delayed.MainTriangles == exact.MainTriangles,
                "Delayed GPU counts did not come from the last completed window");
        else
            Check(delayed.GpuCountsWindow == delayed.StatsWindow
                && delayed.MainVisibleCount == exact.MainVisibleCount,
                "Ready GPU counts did not match the blocking result");
        renderWindow(71);
        const auto otherView = Renderer3D::GetStats();
        Check(!otherView.GpuCountsPending || otherView.GpuCountsWindow == 0,
            "A view borrowed GPU counts from another view");
        (void)Renderer3D::GetStatsBlocking();
    }
    const auto panCacheStats = scene.GetRenderCache().GetStats();
    Check(panCacheStats.RefreshedProxies == 0 && panCacheStats.BoundsRecomputed == 0 && panCacheStats.StaticTreeRebuilds == 0,
        "100k camera pan unexpectedly refreshed static proxies or rebuilt static tree");
    Check(totalUpdates == 0, "100k camera pan uploaded GPU objects when no entity changed");
    if (hasIndirect)
        Check(totalIndirect >= 20, "100k camera pan dropped off GPU indirect path");
    Check(buffer->ReadPixel(1, 64, 64) == static_cast<int>(static_cast<uint32_t>(targetCube)),
        "100k pan return-to-center picking failed");

    // Move 1 single entity: must refresh 1 proxy, NOT rebuild static tree, and upload 1 GPU object!
    scene.GetRenderCache().ResetStats();
    doorCube.GetComponent<Transform>()._Translation.x = -2.0f;
    RenderCommand::Clear();
    buffer->ClearAttachment(1, -1);
    Renderer3D::ResetStats();
    scene.OnRenderRuntime();
    const auto moveCacheStats = scene.GetRenderCache().GetStats();
    const auto moveRenderStats = Renderer3D::GetStatsBlocking();
    Check(moveCacheStats.StaticTreeRebuilds == 0, "Moving 1 entity in 100k scene rebuilt static tree");
    Check(moveCacheStats.RefreshedProxies == 1, "Moving 1 entity refreshed " + std::to_string(moveCacheStats.RefreshedProxies) + " proxies instead of 1");
    if (hasIndirect)
        Check(moveRenderStats.GpuObjectUpdates == 1, "Moving 1 entity uploaded " + std::to_string(moveRenderStats.GpuObjectUpdates) + " GPU objects instead of 1");

    std::sort(submitMs.begin(), submitMs.end());
    std::sort(flushMs.begin(), flushMs.end());
    std::cout << "Incremental 100k camera pan: median submit=" << submitMs[submitMs.size() / 2]
        << " ms (P95=" << submitMs[(submitMs.size() * 95) / 100] << " ms), flush=" << flushMs[flushMs.size() / 2]
        << " ms, indirect=" << totalIndirect << ", single-move updates=" << moveRenderStats.GpuObjectUpdates << "\n";
}

static void TestPbrCity30kGpuBatching(const Ref<Framebuffer>& buffer)
{
    uint32_t enterT = 0, exitT = 0;
    Renderer3D::GetGpuSceneThreshold(enterT, exitT);
    Check(enterT == 16384 && exitT == 12288, "Unexpected default GPU scene hysteresis thresholds");

    auto makeSolidTex = [](uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        auto tex = Texture2D::Create(2, 2);
        uint8_t px[16];
        for (int i = 0; i < 4; ++i) { px[i * 4 + 0] = r; px[i * 4 + 1] = g; px[i * 4 + 2] = b; px[i * 4 + 3] = a; }
        tex->SetData(px, sizeof(px));
        return tex;
    };
    auto albedoRed = makeSolidTex(230, 50, 40, 255);
    auto albedoBlue = makeSolidTex(40, 90, 235, 255);
    auto normalFlat = makeSolidTex(128, 128, 255, 255);
    auto mrMatte = makeSolidTex(255, 220, 10, 255);  // G=roughness ~0.86, B=metallic ~0.04
    auto mrMetal = makeSolidTex(255, 50, 240, 255);  // G=roughness ~0.20, B=metallic ~0.94
    auto cutoutOpaque = makeSolidTex(60, 220, 80, 255);

    auto matFacadeA = CreateRef<PBRMaterial3D>();
    matFacadeA->Mode = RenderMode3D::Opaque;
    matFacadeA->Albedo = albedoRed;
    matFacadeA->Normal = normalFlat;
    matFacadeA->MetallicRoughness = mrMatte;
    matFacadeA->UVScaleOffset = { 2.f, 2.f, 0.1f, 0.2f };

    auto matFacadeB = CreateRef<PBRMaterial3D>();
    matFacadeB->Mode = RenderMode3D::Opaque;
    matFacadeB->Albedo = albedoBlue;
    matFacadeB->Normal = normalFlat;
    matFacadeB->MetallicRoughness = mrMetal;
    matFacadeB->Metallic = 1.0f;
    matFacadeB->Roughness = 1.0f;
    matFacadeB->UVScaleOffset = { 3.f, 3.f, 0.f, 0.f };

    auto matCutout = CreateRef<PBRMaterial3D>();
    matCutout->Mode = RenderMode3D::AlphaCutout;
    matCutout->Albedo = cutoutOpaque;
    matCutout->AlphaCutoff = 0.5f;

    Scene scene;
    scene.OnViewportResize(128, 128);
    auto camera = scene.CreateEntity("CityCam");
    camera.AddComponent<C_Camera>()._Camera.SetPerspective(glm::radians(55.f), .1f, 300.f);
    auto sun = scene.CreateEntity("CitySun");
    auto& sunL = sun.AddComponent<Light3D>();
    sunL.Type = 0; sunL.Intensity = 4.f; sunL.CastShadows = true; sunL.ShadowExtent = 20.f;
    sun.GetComponent<Transform>()._Rotation = glm::radians(glm::vec3(10.f, 15.f, 0.f));

    // Two prominent hero PBR facades directly in front of camera for color & picking verification
    auto heroA = scene.CreateEntity("HeroFacadeA");
    auto& meshA = heroA.AddComponent<MeshComponent>();
    meshA.PrimitiveType = 1; meshA.InstanceMaterials = { matFacadeA };
    heroA.GetComponent<Transform>()._Translation = { -1.2f, 0.f, 4.f };
    heroA.GetComponent<Transform>()._Scale = { 1.4f, 2.f, 1.f };

    auto heroB = scene.CreateEntity("HeroFacadeB");
    auto& meshB = heroB.AddComponent<MeshComponent>();
    meshB.PrimitiveType = 1; meshB.InstanceMaterials = { matFacadeB };
    heroB.GetComponent<Transform>()._Translation = { 1.2f, 0.f, 4.f };
    heroB.GetComponent<Transform>()._Scale = { 1.4f, 2.f, 1.f };

    // 30,000 PBR city parts (with Normal + MetallicRoughness + UVScaleOffset + AlphaCutout)
    auto& registry = scene.GetRegistry();
    const Ref<PBRMaterial3D> mats[3] = { matFacadeA, matFacadeB, matCutout };
    for (int i = 2; i < 30000; ++i) {
        const auto entity = registry.create();
        registry.emplace<ID>(entity, UUID());
        registry.emplace<Tag>(entity);
        auto& mc = registry.emplace<MeshComponent>(entity);
        mc.PrimitiveType = 1;
        mc.InstanceMaterials = { mats[i % 3] };
        auto& t = registry.emplace<Transform>(entity);
        t._Translation = { float((i % 200) - 100) * 3.f, float((i / 200) - 75) * 3.f, 35.f };
        t._Scale = { 0.8f, 1.2f, 0.8f };
    }

    buffer->Bind();
    RenderCommand::Clear();
    buffer->ClearAttachment(1, -1);
    Renderer3D::ResetStats();
    scene.OnRenderRuntime();
    const auto warmStats = Renderer3D::GetStatsBlocking();
    Check(warmStats.SubmittedSubmeshes == 30000, "30k PBR city submitted count mismatch");

    // Verify picking & distinct PBR shading of HeroFacadeA (red matte) vs HeroFacadeB (blue metallic)
    Check(buffer->ReadPixel(1, 38, 64) == static_cast<int>(static_cast<uint32_t>(heroA)), "30k PBR HeroFacadeA picking failed");
    Check(buffer->ReadPixel(1, 90, 64) == static_cast<int>(static_cast<uint32_t>(heroB)), "30k PBR HeroFacadeB picking failed");
    std::vector<uint8_t> pixels;
    Check(buffer->ReadColorAttachment(0, pixels), "30k PBR color readback failed");
    const size_t idxA = (64 * 128 + 38) * 4;
    const size_t idxB = (64 * 128 + 90) * 4;
    Check(pixels[idxA + 0] > pixels[idxA + 2] + 30, "30k PBR HeroFacadeA lost red albedo/material table lookup");
    Check(pixels[idxB + 2] > pixels[idxB + 0] + 20, "30k PBR HeroFacadeB lost blue albedo/material table lookup");

    if (warmStats.IndirectDrawCalls > 0) {
        Check(warmStats.MainDrawCalls <= 8, "30k PBR city produced too many main draw calls: " + std::to_string(warmStats.MainDrawCalls));
        // Steady-state static frames: 0 uploads, 0 shadow redraws!
        std::vector<float> submitMs, flushMs;
        for (int f = 0; f < 8; ++f) {
            RenderCommand::Clear();
            buffer->ClearAttachment(1, -1);
            Renderer3D::ResetStats();
            scene.OnRenderRuntime();
            const auto st = Renderer3D::GetStatsBlocking();
            Check(st.GpuObjectUpdates == 0, "30k PBR steady frame re-uploaded GPU objects");
            Check(st.ShadowTilesRedrawn == 0 && st.ShadowTilesCached >= 4, "30k PBR steady frame redrew cached sun cascades");
            submitMs.push_back(st.CpuSubmitMs);
            flushMs.push_back(st.CpuFlushMs);
        }
        std::sort(submitMs.begin(), submitMs.end());
        std::sort(flushMs.begin(), flushMs.end());
        std::cout << "PBR City 30k GPU batching: mainDraws=" << warmStats.MainDrawCalls
            << ", steady submit=" << submitMs[submitMs.size() / 2] << " ms, flush=" << flushMs[flushMs.size() / 2]
            << " ms, initUploadKB=" << (warmStats.GpuUploadBytes / 1024) << "\n";
    }
}

static void TestAdvancedRenderingAndPortalPipeline(const Ref<Framebuffer>& buffer)
{
    auto renderSceneFrame = [&](Scene& scene, const glm::vec3& camPos, const glm::vec3& camRotEuler,
                                std::vector<uint8_t>& outPixels, Renderer3D::Statistics& outStats) {
        scene.OnViewportResize(128, 128);
        Entity camEntity = scene.GetPrimaryCameraEntity();
        if (!camEntity) {
            camEntity = scene.CreateEntity("TestCam");
            auto& cc = camEntity.AddComponent<C_Camera>();
            cc._Camera.SetPerspective(glm::radians(60.0f), 0.1f, 100.0f);
        }
        camEntity.GetComponent<Transform>()._Translation = camPos;
        camEntity.GetComponent<Transform>()._Rotation = camRotEuler;

        buffer->Bind();
        RenderCommand::SetClearColor({ 0.0f, 0.0f, 0.0f, 1.0f });
        RenderCommand::Clear();
        buffer->ClearAttachment(1, -1);
        Renderer3D::ResetStats();
        scene.OnRenderRuntime();
        outStats = Renderer3D::GetStatsBlocking();
        Check(buffer->ReadColorAttachment(0, outPixels), "Failed to read GPU color buffer in advanced rendering test");
    };
    auto pixelAt = [](const std::vector<uint8_t>& px, int x, int y) {
        const size_t i = (static_cast<size_t>(y) * 128 + static_cast<size_t>(x)) * 4;
        return glm::ivec4(px[i], px[i + 1], px[i + 2], px[i + 3]);
    };

    // 1. Point Light 6-Face Shadow + Decal Projection on a white receiver wall
    {
        Scene scene;
        auto env = scene.CreateEntity("Env");
        auto& e3d = env.AddComponent<Environment3D>();
        e3d.ShowSky = false;
        e3d.AmbientIntensity = 0.05f;
        e3d.RenderQuality = 0;

        auto wall = scene.CreateEntity("Wall");
        wall.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 6.0f };
        wall.GetComponent<Transform>()._Scale = { 12.0f, 12.0f, 0.4f };
        auto& wallMesh = wall.AddComponent<MeshComponent>();
        wallMesh.PrimitiveType = 1; // Cube
        wallMesh.Color = { 1.0f, 1.0f, 1.0f, 1.0f };
        wallMesh.Roughness = 0.8f;

        auto blocker = scene.CreateEntity("Blocker");
        blocker.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 3.5f };
        blocker.GetComponent<Transform>()._Scale = { 1.0f, 1.0f, 0.4f };
        auto& blockerMesh = blocker.AddComponent<MeshComponent>();
        blockerMesh.PrimitiveType = 1;
        blockerMesh.Color = { 0.2f, 0.2f, 0.2f, 1.0f };

        auto pt = scene.CreateEntity("PointLight");
        pt.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 1.0f };
        auto& light = pt.AddComponent<Light3D>();
        light.Type = 1; // Point
        light.Intensity = 40.0f;
        light.Range = 20.0f;
        light.CastShadows = true;

        std::vector<uint8_t> shadowPixels;
        Renderer3D::Statistics stats;
        // Camera looks slightly downward (+X pitch) from above past the blocker at the wall behind it (+Z)
        renderSceneFrame(scene, { 0.0f, 2.2f, -0.5f }, { glm::radians(18.0f), 0.0f, 0.0f }, shadowPixels, stats);
        Check(stats.PointShadowFacesRedrawn == 6, "Point light 6-face shadow pass did not redraw all 6 faces");
        // Verify wall has both dark shadowed region behind blocker and bright lit region on sides
        uint8_t minWallR = 255, maxWallR = 0;
        const int wallId = static_cast<int>(static_cast<uint32_t>(wall));
        for (int y = 20; y < 108; y += 2) {
            for (int x = 16; x < 112; x += 2) {
                if (buffer->ReadPixel(1, x, y) == wallId) {
                    const uint8_t r = static_cast<uint8_t>(pixelAt(shadowPixels, x, y).r);
                    minWallR = std::min(minWallR, r);
                    maxWallR = std::max(maxWallR, r);
                }
            }
        }
        Check(maxWallR > minWallR + 30,
            "Point light shadow did not create distinct lit vs shadowed contrast on receiver wall (max="
            + std::to_string(maxWallR) + ", min=" + std::to_string(minWallR) + ")");

        // Now remove blocker and project a bright red Decal onto the center of the wall (facing -Z)
        scene.DestroyEntity(blocker);
        auto decal = scene.CreateEntity("RedDecal");
        decal.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 5.8f };
        decal.GetComponent<Transform>()._Rotation = { 0.0f, glm::pi<float>(), 0.0f };
        auto& dc = decal.AddComponent<DecalComponent>();
        dc.BoxSize = { 2.5f, 2.5f, 1.2f };
        dc.Color = { 1.0f, 0.05f, 0.05f, 1.0f };
        dc.AffectsAlbedo = true;
        dc.MaxNormalAngleDeg = 75.0f;

        std::vector<uint8_t> decalPixels;
        renderSceneFrame(scene, { 0.0f, 0.0f, -0.5f }, { 0.0f, 0.0f, 0.0f }, decalPixels, stats);
        Check(stats.ActiveDecals == 1, "DecalComponent was not submitted to Renderer3D");
        const glm::ivec4 insideDecal = pixelAt(decalPixels, 64, 64);
        const glm::ivec4 outsideDecal = pixelAt(decalPixels, 10, 64);
        Check(insideDecal.r > insideDecal.g + 50 && insideDecal.r > insideDecal.b + 50,
            "Decal did not tint wall pixels red inside projection box");
        Check(std::abs(outsideDecal.r - outsideDecal.g) < 15,
            "Decal leaked outside projection box bounds");
    }

    // 2. Reflection Probe + Volumetric Fog + Water Surface live GPU rendering
    {
        Scene scene;
        auto env = scene.CreateEntity("Env");
        auto& e3d = env.AddComponent<Environment3D>();
        e3d.ShowSky = false;
        e3d.SkyColor = { 0.5f, 0.6f, 0.9f, 1.0f };
        e3d.GroundColor = { 0.2f, 0.2f, 0.25f, 1.0f };
        e3d.AmbientIntensity = 0.8f;
        e3d.RenderQuality = 0;

        auto dl = scene.CreateEntity("Sun");
        dl.GetComponent<Transform>()._Rotation = { glm::radians(45.0f), 0.0f, 0.0f };
        auto& sun = dl.AddComponent<Light3D>();
        sun.Type = 0;
        sun.Intensity = 0.2f;
        sun.CastShadows = false;

        auto metalSphere = scene.CreateEntity("MetalSphere");
        metalSphere.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 4.0f };
        metalSphere.GetComponent<Transform>()._Scale = { 2.0f, 2.0f, 2.0f };
        auto& sm = metalSphere.AddComponent<MeshComponent>();
        sm.PrimitiveType = 1; // Cube
        sm.Metallic = 1.0f;
        sm.Roughness = 0.08f;
        sm.Color = { 1.0f, 1.0f, 1.0f, 1.0f };

        std::vector<uint8_t> basePixels, probePixels, fogPixels;
        Renderer3D::Statistics stats;
        renderSceneFrame(scene, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, basePixels, stats);
        const glm::ivec4 baseCenter = pixelAt(basePixels, 64, 64);

        auto probe = scene.CreateEntity("Probe");
        probe.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 4.0f };
        auto& rp = probe.AddComponent<ReflectionProbeComponent>();
        rp.InfluenceBoxSize = { 12.0f, 12.0f, 12.0f };
        rp.ProjectionBoxSize = { 12.0f, 12.0f, 12.0f };
        rp.Intensity = 3.5f;
        rp.BoxProjection = true;

        renderSceneFrame(scene, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, probePixels, stats);
        const glm::ivec4 probeCenter = pixelAt(probePixels, 64, 64);
        Check(stats.ActiveReflectionProbes == 1, "ReflectionProbeComponent was not submitted to Renderer3D");
        Check(probeCenter.b > baseCenter.b + 15 || probeCenter.r > baseCenter.r + 15,
            "ReflectionProbe did not visibly affect glossy metallic surface specular");

        // Volumetric fog test: add strong bright fog over distant dark box
        scene.DestroyEntity(probe);
        sm.Metallic = 0.0f;
        sm.Color = { 0.02f, 0.02f, 0.02f, 1.0f };
        metalSphere.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 14.0f };
        metalSphere.GetComponent<Transform>()._Scale = { 8.0f, 8.0f, 2.0f };
        renderSceneFrame(scene, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, basePixels, stats);
        const glm::ivec4 noFogPx = pixelAt(basePixels, 64, 64);

        auto fog = scene.CreateEntity("VolFog");
        auto& vf = fog.AddComponent<VolumetricFogComponent>();
        vf.Albedo = { 0.85f, 0.90f, 1.0f };
        vf.Density = 0.12f;
        vf.Anisotropy = 0.4f;
        vf.MaxDistance = 80.0f;
        renderSceneFrame(scene, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, fogPixels, stats);
        const glm::ivec4 withFogPx = pixelAt(fogPixels, 64, 64);
        Check(stats.VolumetricFogActive, "VolumetricFogComponent was not active in Renderer3D");
        Check(withFogPx.b > noFogPx.b + 25, "VolumetricFog did not visibly scatter light over distance");

        // Water Surface test
        scene.DestroyEntity(fog);
        scene.DestroyEntity(metalSphere);
        auto water = scene.CreateEntity("Water");
        water.GetComponent<Transform>()._Translation = { 0.0f, -1.0f, 6.0f };
        auto& wc = water.AddComponent<WaterSurfaceComponent>();
        wc.Size = { 20.0f, 20.0f };
        wc.ShallowColor = { 0.08f, 0.65f, 0.78f };
        wc.DeepColor = { 0.02f, 0.14f, 0.30f };

        std::vector<uint8_t> waterPixels;
        renderSceneFrame(scene, { 0.0f, 3.0f, 0.0f }, { glm::radians(32.0f), 0.0f, 0.0f }, waterPixels, stats);
        Check(stats.WaterDraws == 1, "WaterSurfaceComponent was not drawn by Renderer3D");
        Check(buffer->ReadPixel(1, 64, 64) == static_cast<int>(static_cast<uint32_t>(water)),
            "WaterSurface picking ID mismatch");
        const glm::ivec4 waterPx = pixelAt(waterPixels, 64, 64);
        Check(waterPx.b > waterPx.r + 15 && waterPx.g > waterPx.r + 10,
            "WaterSurface did not render blue/teal absorption & reflection coloration");
    }

    // 3. Portal / PVS runtime culling in Scene::Render3DComponents
    {
        Scene scene;
        auto room0 = scene.CreateEntity("Room0");
        room0.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 0.0f };
        auto& r0 = room0.AddComponent<PortalRoomComponent>();
        r0.RoomId = 0;
        r0.BoundsHalfExtents = { 5.0f, 4.0f, 5.0f };

        auto room1 = scene.CreateEntity("Room1");
        room1.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 12.0f };
        auto& r1 = room1.AddComponent<PortalRoomComponent>();
        r1.RoomId = 1;
        r1.BoundsHalfExtents = { 5.0f, 4.0f, 5.0f };

        auto portal = scene.CreateEntity("DoorPortal");
        portal.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 6.0f };
        auto& pc = portal.AddComponent<PortalComponent>();
        pc.RoomA = 0;
        pc.RoomB = 1;
        pc.HalfSize = { 2.0f, 2.5f };
        pc.IsOpen = false;

        auto target = scene.CreateEntity("Room1Target");
        target.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 11.0f };
        target.GetComponent<Transform>()._Scale = { 3.0f, 3.0f, 3.0f };
        auto& tm = target.AddComponent<MeshComponent>();
        tm.PrimitiveType = 1;
        tm.Color = { 0.9f, 0.8f, 0.2f, 1.0f };

        std::vector<uint8_t> px;
        Renderer3D::Statistics stats;
        renderSceneFrame(scene, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, px, stats);
        Check(buffer->ReadPixel(1, 64, 64) != static_cast<int>(static_cast<uint32_t>(target)),
            "Closed portal failed to cull static mesh in Room 1");

        pc.IsOpen = true;
        renderSceneFrame(scene, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, px, stats);
        Check(buffer->ReadPixel(1, 64, 64) == static_cast<int>(static_cast<uint32_t>(target)),
            "Open portal failed to render static mesh in Room 1");
    }
}

static void TestGpuLightmapperComputePipeline()
{
    // Build a simple Cornell-style lit 3D scene and verify real GPU Compute Lightmap solving
    // matches CPU reference within normalized RMSE <= 5% with zero NaN texels.
    Scene scene;
    auto env = scene.CreateEntity("Env");
    auto& e3d = env.AddComponent<Environment3D>();
    e3d.SkyColor = { 0.45f, 0.55f, 0.75f, 1.0f };
    e3d.GroundColor = { 0.12f, 0.10f, 0.08f, 1.0f };
    e3d.Intensity = 1.0f;
    e3d.AmbientIntensity = 0.5f;

    auto sun = scene.CreateEntity("Sun");
    sun.GetComponent<Transform>()._Rotation = { glm::radians(45.0f), glm::radians(25.0f), 0.0f };
    auto& l = sun.AddComponent<Light3D>();
    l.Type = 0;
    l.Intensity = 2.5f;
    l.CastShadows = true;

    auto floor = scene.CreateEntity("Floor");
    floor.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 0.0f };
    floor.GetComponent<Transform>()._Scale = { 6.0f, 0.2f, 6.0f };
    auto& fm = floor.AddComponent<MeshComponent>();
    fm.PrimitiveType = 1;
    fm.Color = { 0.85f, 0.85f, 0.82f, 1.0f };
    fm.ContributeGI = true;
    fm.ReceiveLightmap = true;

    auto pillar = scene.CreateEntity("Pillar");
    pillar.GetComponent<Transform>()._Translation = { 0.0f, 1.2f, 0.0f };
    pillar.GetComponent<Transform>()._Scale = { 1.2f, 2.2f, 1.2f };
    auto& pm = pillar.AddComponent<MeshComponent>();
    pm.PrimitiveType = 1;
    pm.Color = { 0.85f, 0.25f, 0.20f, 1.0f };
    pm.ContributeGI = true;
    pm.ReceiveLightmap = true;

    const BakeSceneSnapshot snap = LightmapBaker::CaptureSnapshot(scene);
    LightmapBakeSettings settings;
    settings.AtlasResolution = 64;
    settings.SamplesPerTexel = 64;
    settings.Bounces = 2;
    settings.Seed = 1337;
    settings.FilterAtlas = true;

    const LightmapBakeResult cpuRef = LightmapBaker::Bake(snap, settings);
    Check(cpuRef.Succeeded && !cpuRef.Pages.empty(), "CPU reference lightmap bake failed");

    GpuLightmapperConfig cfg;
    cfg.TileSize = 32;
    cfg.MaxVramBudgetMB = 256;
    GpuBakeDiagnostics diag;
    const LightmapBakeResult gpuRes = GpuLightmapper::Bake(snap, settings, cfg, &diag);
    Check(gpuRes.Succeeded && diag.UsedGpuCompute && !diag.FellBackToCpu,
        "GPU Lightmapper did not execute real GPU Compute Shader path: " + diag.BackendReason);
    Check(diag.BvhNodeCount > 0 && diag.NanTexelsFixed == 0, "GPU Lightmapper BVH or NaN sanitization failed");

    uint32_t validTexels = 0, nanCount = 0;
    const double nrmse = GpuLightmapper::ComputeNormalizedRmse(cpuRef, gpuRes, &validTexels, &nanCount);
    Check(validTexels > 50 && nanCount == 0 && nrmse <= 0.05,
        "GPU Compute lightmap diverged from CPU reference (valid=" + std::to_string(validTexels)
        + ", nan=" + std::to_string(nanCount) + ", nRMSE=" + std::to_string(nrmse) + ")");

    // Verify VRAM budget overflow cleanly triggers CPU fallback
    GpuLightmapperConfig tightCfg;
    tightCfg.MaxVramBudgetMB = 0;
    tightCfg.AllowCpuFallback = true;
    GpuBakeDiagnostics fallbackDiag;
    const LightmapBakeResult fbRes = GpuLightmapper::Bake(snap, settings, tightCfg, &fallbackDiag);
    Check(fbRes.Succeeded && !fallbackDiag.UsedGpuCompute && fallbackDiag.FellBackToCpu,
        "GPU Lightmapper did not fall back to CPU when VRAM budget was exceeded");
}

static void TestShadowCachingStaticAndMovingDoor(const Ref<Framebuffer>& buffer)
{
    auto buildStreet = [&]() {
        auto sc = CreateRef<Scene>();
        sc->OnViewportResize(128, 128);
        auto cam = sc->CreateEntity("StreetCam");
        cam.AddComponent<C_Camera>()._Camera.SetPerspective(glm::radians(60.f), .1f, 100.f);
        auto env = sc->CreateEntity("StreetEnv");
        env.AddComponent<Environment3D>().AmbientIntensity = 0.03f;

        // Directional sun casting diagonally from +X so an offscreen building casts into view
        auto sun = sc->CreateEntity("Sun");
        auto& sl = sun.AddComponent<Light3D>();
        sl.Type = 0; sl.Intensity = 3.0f; sl.CastShadows = true; sl.ShadowExtent = 12.f;
        sun.GetComponent<Transform>()._Rotation = { 0.f, glm::radians(-35.f), 0.f };

        // Spot A shining slightly diagonally through the Door onto the main receiver wall
        auto spotA = sc->CreateEntity("SpotDoorway");
        auto& la = spotA.AddComponent<Light3D>();
        la.Type = 2; la.Intensity = 40.f; la.Range = 14.f; la.InnerAngle = 25.f; la.OuterAngle = 42.f; la.CastShadows = true;
        spotA.GetComponent<Transform>()._Translation = { 1.3f, 0.f, 0.5f };
        spotA.GetComponent<Transform>()._Rotation = { 0.f, glm::radians(-18.f), 0.f };

        // Spot B shining on a completely separate far alley (out of door's range)
        auto spotB = sc->CreateEntity("SpotFarAlley");
        auto& lb = spotB.AddComponent<Light3D>();
        lb.Type = 2; lb.Intensity = 25.f; lb.Range = 12.f; lb.InnerAngle = 20.f; lb.OuterAngle = 30.f; lb.CastShadows = true;
        spotB.GetComponent<Transform>()._Translation = { 120.f, 0.f, 0.5f };

        // Main receiver wall at z = 5 facing -Z
        auto wall = sc->CreateEntity("ReceiverWall");
        auto& wm = wall.AddComponent<MeshComponent>();
        wm.PrimitiveType = 2; wm.Color = { 0.8f, 0.75f, 0.7f, 1.f };
        wall.GetComponent<Transform>()._Translation = { 0.f, 0.f, 5.f };
        wall.GetComponent<Transform>()._Rotation = { 0.f, glm::pi<float>(), 0.f };
        wall.GetComponent<Transform>()._Scale = { 6.f, 6.f, 1.f };

        // Far alley receiver wall for Spot B
        auto farWall = sc->CreateEntity("FarWall");
        farWall.AddComponent<MeshComponent>().PrimitiveType = 2;
        farWall.GetComponent<Transform>()._Translation = { 120.f, 0.f, 5.f };
        farWall.GetComponent<Transform>()._Rotation = { 0.f, glm::pi<float>(), 0.f };
        farWall.GetComponent<Transform>()._Scale = { 4.f, 4.f, 1.f };

        // Offscreen static building casting directional shadow onto right side of wall
        auto offscreen = sc->CreateEntity("OffscreenCaster");
        offscreen.AddComponent<MeshComponent>().PrimitiveType = 1;
        offscreen.GetComponent<Transform>()._Translation = { 2.8f, 0.f, 2.5f };
        offscreen.GetComponent<Transform>()._Scale = { 0.8f, 2.5f, 0.8f };

        // Movable Door positioned to the right of camera center, casting a clear shadow across the center wall
        auto door = sc->CreateEntity("Door");
        door.AddComponent<MeshComponent>().PrimitiveType = 1;
        door.GetComponent<Transform>()._Translation = { 0.85f, 0.f, 3.0f };
        door.GetComponent<Transform>()._Scale = { 0.55f, 1.8f, 0.25f };

        return std::tuple{ sc, door, wall };
    };

    auto [scene, door, wall] = buildStreet();
    buffer->Bind();
    auto renderFrame = [&](std::vector<uint8_t>& outPixels) {
        RenderCommand::Clear();
        buffer->ClearAttachment(1, -1);
        Renderer3D::ResetStats();
        scene->OnRenderRuntime();
        auto st = Renderer3D::GetStatsBlocking();
        Check(buffer->ReadColorAttachment(0, outPixels), "Shadow cache color readback failed");
        return st;
    };

    // Phase 1: warmup frame draws all shadow tiles
    std::vector<uint8_t> warmPixels;
    const auto warmStats = renderFrame(warmPixels);
    Check(warmStats.ShadowTilesRedrawn >= 4, "Shadow cache warmup did not draw shadow tiles");

    // Phase 2: 5 static frames -> ZERO shadow redraws, pixel-identical output!
    std::vector<uint8_t> staticPixels;
    uint32_t totalRedrawn = 0, totalCached = 0, totalShadowDraws = 0;
    for (int f = 0; f < 5; ++f) {
        const auto st = renderFrame(staticPixels);
        totalRedrawn += st.ShadowTilesRedrawn;
        totalCached += st.ShadowTilesCached;
        totalShadowDraws += st.ShadowDrawCalls;
    }
    Check(totalRedrawn == 0 && totalShadowDraws == 0, "Static street scene redrew cached shadows");
    Check(totalCached >= 20, "Static street scene did not report cached shadow tiles");
    Check(staticPixels == warmPixels, "Cached shadow frame differed visually from warmup frame");

    // Hierarchy propagation can move a sleeping child and restore its simulated pose within one step.
    const auto pose = door.ReadComponent<Transform>();
    auto restoreDoor = [&]() {
        Check(scene->SetWorldTransform(door, pose._Translation, pose._Rotation, pose._Scale), "Could not restore door pose");
    };
    Check(scene->SetWorldTransform(door, pose._Translation + glm::vec3(1,0,0), pose._Rotation, pose._Scale),
        "Could not move door temporarily");
    restoreDoor();
    Check(renderFrame(staticPixels).ShadowTilesRedrawn == 0 && staticPixels == warmPixels,
        "Restored pose invalidated stationary caster shadows");
    door.GetComponent<MeshComponent>().CastShadows = false;
    restoreDoor();
    Check(renderFrame(staticPixels).ShadowTilesRedrawn > 0, "Pose notification masked a changed shadow caster");
    door.GetComponent<MeshComponent>().CastShadows = true;
    renderFrame(staticPixels);
    Check(staticPixels == warmPixels, "Re-enabling door shadows did not restore the warm frame");

    // Phase 3: open Door (move away from Spot A beam, still far from Spot B at x=120!)
    door.GetComponent<Transform>()._Translation = { -5.0f, 0.f, 3.0f };
    std::vector<uint8_t> openedPixels;
    const auto moveStats = renderFrame(openedPixels);
    Check(moveStats.ShadowTilesRedrawn > 0, "Moving door failed to invalidate its shadow tiles");
    Check(moveStats.ShadowTilesCached > 0, "Moving door unnecessarily invalidated unaffected shadow tiles (Spot B / far cascades)");
    // Count ReceiverWall pixels that brightened once the door's shadow was cleared!
    const int wallEntity = static_cast<int>(static_cast<uint32_t>(wall));
    int brightenedWallPixels = 0;
    for (int y = 0; y < 128; ++y) {
        for (int x = 0; x < 128; ++x) {
            const size_t idx = (size_t(y) * 128 + size_t(x)) * 4;
            if (int(openedPixels[idx]) > int(warmPixels[idx]) + 20 && buffer->ReadPixel(1, x, y) == wallEntity)
                ++brightenedWallPixels;
        }
    }
    Check(brightenedWallPixels > 30,
        "Opening door did not clear its old shadow on receiver wall (brightened pixels=" + std::to_string(brightenedWallPixels) + ")");

    // Phase 4: static again -> back to 0 redraws
    std::vector<uint8_t> settledPixels;
    const auto settledStats = renderFrame(settledPixels);
    Check(settledStats.ShadowTilesRedrawn == 0 && settledStats.ShadowTilesCached >= 4,
        "Shadow cache did not re-stabilize after door stopped moving");

    // Phase 5: cross-scene isolation (render another scene, then come back -> must redraw cleanly!)
    {
        Scene otherScene;
        otherScene.OnViewportResize(128, 128);
        auto c2 = otherScene.CreateEntity("OtherCam");
        c2.AddComponent<C_Camera>()._Camera.SetPerspective(glm::radians(60.f), .1f, 50.f);
        auto s2 = otherScene.CreateEntity("OtherSun");
        s2.AddComponent<Light3D>().CastShadows = true;
        auto box2 = otherScene.CreateEntity("OtherBox");
        box2.AddComponent<MeshComponent>().PrimitiveType = 1;
        box2.GetComponent<Transform>()._Translation = { 0.f, 0.f, 4.f };
        otherScene.OnRenderRuntime();
    }
    std::vector<uint8_t> restoredPixels;
    const auto restoredStats = renderFrame(restoredPixels);
    Check(restoredStats.ShadowTilesRedrawn >= 4, "Switching scenes failed to invalidate shared shadow atlas ownership");
    Check(restoredPixels == settledPixels, "Cross-scene shadow atlas restoration altered rendered output");

    std::cout << "Shadow caching passed (warmup redrawn=" << warmStats.ShadowTilesRedrawn
        << ", 5 static frames redrawn=0 cached=" << totalCached
        << ", door-move redrawn=" << moveStats.ShadowTilesRedrawn << " cached=" << moveStats.ShadowTilesCached << ")\n";
}

static void TestSpatialChanges(const Ref<Framebuffer>& buffer)
{
    Scene scene;
    auto parent = scene.CreateEntity("Moving parent");
    auto child = scene.CreateEntity("Child");
    child.AddComponent<MeshComponent>().PrimitiveType = 1;
    Check(scene.SetParent(child, parent), "Could not parent BVH fixture");
    RenderCameraView view;
    view.Position = {0,0,-2};
    auto render = [&](RenderCameraView camera, uint32_t count) {
        buffer->Bind();
        RenderCommand::Clear();
        Renderer3D::ResetStats();
        scene.OnUpdateEditor({}, camera);
        Check(Renderer3D::GetStatsBlocking().MainVisibleCount == count, "Stale mesh index across edit or camera change");
    };
    auto hit=scene.RaycastMesh({0,0,-3},{0,0,2},3);
    Check(hit && hit->EntityID==child.GetUUID() && std::abs(hit->Distance-2.5f)<.0001f
        && hit->Normal.z<-.99f && std::abs(hit->Point.z+.5f)<.0001f, "Exact mesh raycast failed before rendering");
    Check(!scene.RaycastMesh({0,0,-3},{0,0,1},2.49f), "Raycast ignored maximum distance");
    render(view, 1);
    parent.GetComponent<Transform>()._Translation.x = 5;
    Check(!scene.RaycastMesh({0,0,-3},{0,0,1},10), "Raycast used previous parent pose");
    render(view, 0);
    auto other = view;
    other.ViewProjection = glm::translate(glm::mat4(1),glm::vec3(-5,0,0));
    render(other, 1);
    parent.GetComponent<Transform>()._Translation.x = 5.02f;
    render(other, 1);
    parent.GetComponent<Transform>()._Translation.x = 0;
    render(view, 1);
    scene.SetEditorHidden(parent, true);
    render(view, 0);
    scene.SetEditorHidden(parent, false);
    render(view, 1);
    scene.DestroyEntity(child);
    render(view, 0);
    scene.CreateEntity("Replacement").AddComponent<MeshComponent>().PrimitiveType = 3;
    render(view, 1);
}

static void TestSpriteAndTileChunks(const Ref<Framebuffer>& buffer)
{
    Scene scene;
    auto nearSprite = scene.CreateEntity("Near sprite");
    nearSprite.AddComponent<SpriteRenderer>();
    auto farSprite = scene.CreateEntity("Far sprite");
    farSprite.AddComponent<SpriteRenderer>();
    farSprite.GetComponent<Transform>()._Translation.x = 64;
    auto entity = scene.CreateEntity("Tiles");
    auto& map = entity.AddComponent<Tilemap2D>();
    for (int x : {0,64}) {
        TilemapCell cell;
        cell.SpriteHandle = AssetHandle(BuiltInSquareSpriteHandleValue);
        cell.Coordinate.x = x;
        map.Cells.push_back(cell);
    }
    auto render = [&](float center, uint64_t sprites, uint64_t cells) {
        RenderCameraView view;
        view.ViewProjection = glm::translate(glm::mat4(1), glm::vec3(-center,0,0));
        buffer->Bind();
        RenderCommand::Clear();
        scene.OnUpdateEditor({}, view);
        const auto stats = Renderer2D::GetSceneDiagnostics();
        Check(stats.SpritesSubmitted == sprites && stats.TilesSubmitted == cells, "Stale 2D chunk candidates");
        Check(stats.Sprites == stats.SpritesSubmitted + stats.SpritesInactive + stats.SpritesCulled
            && stats.TileCells == stats.TilesSubmitted + stats.TilesCulled, "Chunk diagnostic totals disagree");
    };
    render(0,1,1);
    render(64,1,1);
    farSprite.GetComponent<Transform>()._Translation.x = 0;
    map.Cells[1].Coordinate.x = 0;
    render(0,2,2);
    scene.SetEditorHidden(nearSprite,true);
    entity.GetComponent<Transform>()._Translation.x = 32;
    render(0,1,0);
    render(32,0,2);
    scene.DestroyEntity(entity);
    render(32,0,0);
}

static void TestTextureBatches(const Ref<Framebuffer>& buffer)
{
    std::vector<Ref<Texture2D>> textures;
    auto cube = Mesh::GetSharedPrimitive(MeshPrimitive::Cube);
    auto quad = Mesh::GetSharedPrimitive(MeshPrimitive::Quad);
    RenderCameraView view;
    view.Position.z = -2;
    buffer->Bind();
    RenderCommand::Clear();
    buffer->ClearAttachment(1, -1);
    Renderer3D::ResetStats();
    Renderer3D::BeginScene(view);
    Renderer3D::SetLighting({}, {});
    for (int i = 0; i < 24; ++i) {
        auto texture = Texture2D::Create(1, 1);
        uint32_t rgba = 0xff000000u | (0xffu << (8 * (i % 3)));
        texture->SetData(&rgba, sizeof(rgba));
        textures.push_back(texture);
        int x = 8 + 16 * (i % 8), y = 16 + 32 * (i / 8);
        auto transform = glm::translate(glm::mat4(1), glm::vec3((x+.5f)/64-1, (y+.5f)/64-1, 0));
        transform = glm::scale(transform, glm::vec3(i == 22 ? -.1f : .1f, .1f, .1f));
        if (i == 23) transform = glm::rotate(transform, glm::pi<float>(), glm::vec3(0,1,0));
        Renderer3D::Surface surface;
        surface.DoubleSided = i == 21;
        Renderer3D::SetSurface(surface);
        Renderer3D::DrawMesh(i == 23 ? quad : cube, transform, texture, glm::vec4(1), true, 300+i);
    }
    Renderer3D::EndScene();
    auto stats = Renderer3D::GetStatsBlocking();
    Check(stats.MainVisibleCount == 24 && stats.MainDrawCalls == 5, "Texture overflow or cull-state grouping failed");
    std::vector<uint8_t> pixels;
    Check(buffer->ReadColorAttachment(0, pixels), "Texture batch color readback failed");
    for (int i = 0; i < 24; ++i) {
        int x = 8 + 16 * (i % 8), y = 16 + 32 * (i / 8);
        Check(buffer->ReadPixel(1, x, y) == 300+i, "Multi-texture picking failed");
        const auto offset = (y*128+x)*4;
        Check(pixels[offset+i%3] > pixels[offset+(i+1)%3]+10, "Wrong albedo in texture batch at instance " + std::to_string(i) + " RGB "
            + std::to_string(pixels[offset]) + "/" + std::to_string(pixels[offset+1]) + "/" + std::to_string(pixels[offset+2]));
    }
}

static void TestOffscreenShadow(const Ref<Framebuffer>& buffer)
{
    auto ground = Mesh::CreateQuad(2, 2);
    auto cube = Mesh::CreateCube();
    Renderer3D::Light light;
    light.Direction = glm::normalize(glm::vec3(-1,0,1));
    light.ShadowExtent = 3;
    for (float pan : {0.f, .03f, -.03f}) {
        RenderCameraView view;
        view.ViewProjection = glm::translate(glm::mat4(1),glm::vec3(-pan,0,0));
        view.Position = {pan,0,-2};
        auto render = [&](bool casts) {
            buffer->Bind();
            RenderCommand::Clear();
            buffer->ClearAttachment(1,-1);
            Renderer3D::ResetStats();
            Renderer3D::BeginScene(view);
            Renderer3D::SetLighting({light},{});
            auto plane = glm::translate(glm::mat4(1),glm::vec3(0,0,.7f));
            Renderer3D::DrawMesh(ground,glm::rotate(plane,glm::pi<float>(),glm::vec3(0,1,0)),
                nullptr,glm::vec4(1),false,10);
            Renderer3D::Surface surface;
            surface.CastShadows = casts;
            Renderer3D::SetSurface(surface);
            auto world = glm::translate(glm::mat4(1),glm::vec3(1.2f,0,0));
            Renderer3D::DrawMesh(cube,glm::scale(world,glm::vec3(.3f)),nullptr,glm::vec4(1),false,11);
            Renderer3D::EndScene();
            const auto stats = Renderer3D::GetStatsBlocking();
            Check(stats.MainVisibleCount == 1 && stats.ShadowVisibleCount >= (casts ? 2u : 1u),
                "Main-camera culling removed an offscreen shadow caster");
            std::vector<uint8_t> pixels;
            Check(buffer->ReadColorAttachment(0,pixels), "Offscreen shadow readback failed");
            return pixels;
        };
        auto shadowed = render(true), clear = render(false);
        size_t darkened = 0;
        for (size_t p = 0; p < clear.size(); p += 4)
            if (int(clear[p]) - int(shadowed[p]) > 15) ++darkened;
        Check(darkened > 20, "Offscreen caster lost its visible shadow while panning");
    }
}

static void TestRiggedScene(const Ref<Framebuffer>& buffer) {
    struct Fixture {
        std::filesystem::path Root=std::filesystem::temp_directory_path()/("tomcat_skin_"+std::to_string(uint64_t(UUID())));
        ~Fixture(){AssetManager::Get().Shutdown();std::error_code ignored;std::filesystem::remove_all(Root,ignored);}
    } fixture;
    std::filesystem::create_directories(fixture.Root);
    std::filesystem::copy("Samples/Production3D/Assets",fixture.Root/"Assets",std::filesystem::copy_options::recursive);
    Check(AssetManager::Get().Initialize(fixture.Root/"Assets",fixture.Root/"Library"),"Skin GPU fixture initialization failed");
    Scene scene;
    auto robot=scene.CreateEntity("Rig");auto& mesh=robot.AddComponent<SkinnedMeshComponent>();mesh.MeshHandle=AssetHandle(RobotMesh);
    auto& animator=robot.AddComponent<Animator3DComponent>();animator.ClipName="Attack";
    auto child=scene.CreateEntity("Hand socket");auto& socket=child.AddComponent<BoneAttachmentComponent>();
    socket.Target=robot.GetUUID();socket.Bone="Hand";socket.Offset.x=.5f;
    RenderCameraView camera;camera.ViewProjection=glm::scale(glm::mat4(1),glm::vec3(.8,.8,.2));camera.Position={0,0,-3};
    auto draw=[&](float dt){
        buffer->Bind();RenderCommand::Clear();buffer->ClearAttachment(1,-1);
        scene.OnUpdateEditor(Timestep(dt),camera);
        Check(mesh.Model && mesh.Palette && mesh.Palette->size()>=2,"Missing uploaded bone palette");
        int occupied=0;
        for(int y=65;y<110;y+=2)for(int x=82;x<121;x+=2)
            occupied+=buffer->ReadPixel(1,x,y)==int(uint32_t(robot));
        return occupied;
    };
    auto& glass=scene.CreateEntity("Material instance").AddComponent<MeshComponent>();
    glass.PrimitiveType=3;glass.MaterialSlots={AssetHandle(RobotMesh+5)};glass.Enabled=false;
    Check(scene.SetMaterialInstanceValue(glass,0,2,glm::vec4(.75f),AssetHandle(0)) &&
        glass.SlotMaterial(0)->Roughness==.75f && glass.ResolvedMaterials.front()->Roughness!=.75f,
        "Material instance modified the shared material");
    Check(!scene.SetMaterialInstanceValue(glass,1,2,glm::vec4(.2f),AssetHandle(0)) &&
        !scene.SetMaterialInstanceValue(glass,0,2,glm::vec4(-1),AssetHandle(0)),"Invalid material instance edit accepted");
    int rest=draw(0);auto before=child.GetComponent<Transform>()._Translation;
    int swung=draw(.5f);auto after=child.GetComponent<Transform>()._Translation;
    // Aim at a triangle attached to the moving hand, using its displayed skin palette.
    const auto source=AssetManager::Get().LoadMesh(AssetHandle(RobotMesh));
    const auto& weights=source.Asset.GetSkeleton().Skin;
    const auto hand=mesh.Model->GetSkeleton().FindBone("Hand");
    bool tracedWrist=false;
    for(uint32_t i=0;i+2<source.Asset.GetIndexCount() && !tracedWrist;i+=3) {
        glm::vec3 points[3]{};
        bool wrist=false;
        for(uint32_t j=0;j<3;++j) {
            uint32_t index; MeshArtifactVertex v;
            Check(source.Asset.DecodeIndex(i+j,index) && source.Asset.DecodeVertex(index,v),"Invalid wrist test mesh");
            for(int k=0;k<4;++k) {
                const auto bone=weights[index].Bones[k];const float weight=weights[index].Weights[k];
                wrist|=weight>.5f && bone==hand;
                points[j]+=weight*glm::vec3((*mesh.Palette)[bone]*glm::vec4(v.Position[0],v.Position[1],v.Position[2],1));
            }
        }
        if(!wrist) continue;
        const auto center=(points[0]+points[1]+points[2])/3.f;
        const auto normal=glm::normalize(glm::cross(points[1]-points[0],points[2]-points[0]));
        const auto hit=scene.RaycastMesh(center+normal*.01f,-normal,.02f);
        tracedWrist=hit && hit->EntityID==robot.GetUUID();
    }
    Check(tracedWrist,"BVH ray missed the displayed skinned wrist");
    Check(rest!=swung && glm::distance(before,after)>.4f,"GPU silhouette, integer picking or animated socket failed");
    animator.ClipName="Idle";animator.BlendDuration=.2f;draw(0);
    Check(glm::distance(after,child.GetComponent<Transform>()._Translation)<.001f,"Crossfade snapped on transition");
    draw(.2f);
    Check(glm::distance(after,child.GetComponent<Transform>()._Translation)>.3f,"Crossfade did not finish");
    animator.ClipName="Attack";
    animator.BlendDuration=0;
    mesh.CastShadows=false;
    draw(0);
    const auto onScreenSocket=child.GetComponent<Transform>()._Translation;
    auto offscreen=camera;
    offscreen.ViewProjection=camera.ViewProjection*glm::translate(glm::mat4(1),glm::vec3(-100,0,0));
    offscreen.Position.x+=100;
    scene.OnUpdateEditor(Timestep(.5f),offscreen);
    Check(glm::distance(onScreenSocket,child.GetComponent<Transform>()._Translation)<.001f,
        "Culled rig unexpectedly resampled its socket");
    animator.AlwaysUpdate=true;
    scene.OnUpdateEditor(Timestep(0),offscreen);
    Check(glm::distance(onScreenSocket,child.GetComponent<Transform>()._Translation)>.3f,
        "AlwaysUpdate did not sample the advanced clock for an offscreen socket");

    SceneCamera shadowCamera;shadowCamera.SetViewportSize(128,128);shadowCamera.SetOrthographic(3,.1f,15);
    auto plane=Mesh::CreatePlane();
    auto plate=glm::rotate(glm::translate(glm::mat4(1),glm::vec3(0,0,2)),glm::pi<float>(),glm::vec3(0,1,0))*
        glm::scale(glm::mat4(1),glm::vec3(8));
    auto mask=[&](float time) {
        const auto& rig=mesh.Model->GetSkeleton();
        std::vector<BonePose> pose;std::vector<glm::mat4> globals;
        auto palette=CreateRef<std::vector<glm::mat4>>();
        rig.Sample(rig.FindClip("Attack"),time,pose);rig.Matrices(pose,globals,*palette);
        std::vector<uint8_t> pixels[2];
        for(int cast=0;cast<2;++cast) {
            buffer->Bind();RenderCommand::Clear();
            Renderer3D::BeginScene(shadowCamera,glm::translate(glm::mat4(1),glm::vec3(0,0,-3)));
            Renderer3D::Light sun;sun.Direction={.6f,.15f,1};sun.ShadowExtent=8;
            Renderer3D::SetLighting({sun},{});Renderer3D::SetSurface({});
            Renderer3D::DrawMesh(plane,plate,{},glm::vec4(.8f),false,31);
            Renderer3D::Surface character;character.Skin=palette;character.CastShadows=cast!=0;character.ReceiveShadows=false;
            Renderer3D::SetSurface(character);Renderer3D::DrawModel(mesh.Model,glm::mat4(1),32);
            Renderer3D::EndScene();
            Check(buffer->ReadColorAttachment(0,pixels[cast]),"Skinned shadow readback failed");
        }
        std::vector<bool> result;
        for(size_t i=0;i<pixels[0].size();i+=4)
            result.push_back(int(pixels[0][i])-pixels[1][i]>10);
        return result;
    };
    const auto restShadow=mask(0), swungShadow=mask(.5f);
    size_t changedPixels=0;
    for(size_t i=0;i<restShadow.size();++i) changedPixels+=restShadow[i]!=swungShadow[i];
    Check(std::count(restShadow.begin(),restShadow.end(),true)>15 &&
        std::count(swungShadow.begin(),swungShadow.end(),true)>15 && changedPixels>10,
        "Skinned depth pass did not move the projected shadow");

    // P2: Verify multi-camera submission does not re-evaluate pose for the same tick,
    // and Skeletal Controller graph transitions + overlay + bone overrides work cleanly.
    {
        animator.AlwaysUpdate = false;
        draw(0.05f);
        const uint32_t evalCountBefore = animator.Runtime.PoseEvaluations;
        // Second camera render with dt=0 must reuse cached pose palette!
        scene.OnUpdateEditor(Timestep(0.0f), camera);
        Check(animator.Runtime.PoseEvaluations == evalCountBefore,
            "P2 Repeated camera render unnecessarily re-evaluated skeletal pose");

        // Bind a Skeletal CompiledAnimatorGraph (Walk -> Attack with 0.2s blend)
        AnimatorGraphBuildInput graphInput;
        graphInput.TargetKind = AnimatorTargetKind::Skeletal;
        graphInput.InitialStateName = "Walk";
        graphInput.Parameters = { { "Strike", AnimatorParameterType::Trigger, false, 0, 0.0f } };
        graphInput.States = {
            { "Walk", "Walk", 1.0f },
            { "Attack", "Attack", 1.0f }
        };
        AnimatorTransition toAttack;
        toAttack.FromState = "Walk";
        toAttack.ToState = "Attack";
        toAttack.DurationSeconds = 0.2f;
        toAttack.Conditions = { { "Strike", AnimatorConditionMode::If, 0.0f } };
        graphInput.Transitions = { toAttack };
        auto compiledGraph = CreateRef<CompiledAnimatorGraph>();
        std::string graphErr;
        Check(CompiledAnimatorGraph::Compile(graphInput, *compiledGraph, graphErr),
            "P2 Skeletal graph compile failed: " + graphErr);
        AnimatorCore::BindGraph(animator.Runtime.Graph, compiledGraph);
        animator.Runtime.PoseRevision++;
        draw(0.05f);
        Check(AnimatorCore::CurrentStateName(animator.Runtime.Graph) == "Walk",
            "P2 Skeletal controller did not start in Walk");
        Check(AnimatorCore::SetTrigger(animator.Runtime.Graph, "Strike"),
            "P2 Skeletal controller SetTrigger failed");
        draw(0.1f);
        Check(AnimatorCore::CurrentStateName(animator.Runtime.Graph) == "Attack"
            && animator.Runtime.Graph.TransitionActive,
            "P2 Skeletal controller did not enter Attack transition blend");
        // Verify offscreen controller still finishes blend and consumes pending tick!
        scene.OnUpdateEditor(Timestep(0.15f), offscreen);
        Check(!animator.Runtime.Graph.TransitionActive
            && AnimatorCore::CurrentStateName(animator.Runtime.Graph) == "Attack",
            "P2 Offscreen skeletal controller did not advance state machine clock");
    }

}

static void TestParticleEmitter(const Ref<Framebuffer>& buffer) {
    Scene scene;
    auto entity=scene.CreateEntity("3D particles");
    auto& e=entity.AddComponent<ParticleSystem3D>();
    scene.SetEditorPreviewEntity(entity.GetUUID());e.Burst=64;e.Rate=0;e.MaxParticles=64;e.Gravity={0,0,0};
    e.StartColor={1,.2f,.1f,1};e.EndColor=e.StartColor;
    buffer->Bind();RenderCommand::Clear();buffer->ClearAttachment(1,71);
    Renderer3D::ResetStats();
    RenderCameraView camera;camera.Position={0,0,-2};
    scene.OnUpdateEditor(Timestep(.016f),camera);
    auto stats=Renderer3D::GetStatsBlocking();
    const int pick = buffer->ReadPixel(1,64,64);
    Check(e.Runtime.Live.size()==64 && stats.MainDrawCalls==1 && stats.MainVisibleCount==64
        && stats.ShadowDrawCalls==0 && pick==71,
        "3D emitter batching or picking failed (live=" + std::to_string(e.Runtime.Live.size())
        + " mainDraws=" + std::to_string(stats.MainDrawCalls)
        + " mainVisible=" + std::to_string(stats.MainVisibleCount)
        + " shadowDraws=" + std::to_string(stats.ShadowDrawCalls)
        + " pick=" + std::to_string(pick)
        + " corner=" + std::to_string(buffer->ReadPixel(1,0,0)) + ")");

    const auto sprites=GetBuiltInSpriteAssets();
    Check(sprites.size()>=2,"Expected built-in sprites for emitter cache regression");
    auto render=[&] {
        buffer->Bind();
        scene.OnUpdateEditor(Timestep(0),camera);
    };
    auto& assets=AssetManager::Get();
    e.Texture=sprites[0].Handle;
    render();
    const auto firstTexture=e.Runtime.Material->Albedo;
    Check(firstTexture && firstTexture!=assets.GetMissingTexture() && firstTexture==assets.LoadTexture(e.Texture),
        "Emitter texture was not resolved");
    auto& profiler=FrameProfiler::Get();
    profiler.SetRecording(true);
    const auto frameID=profiler.BeginFrame(1./60);
    render();
    profiler.EndFrame(frameID);profiler.SetRecording(false);
    FrameProfile frame;
    Check(profiler.ReadFrame(frameID,frame) && std::none_of(frame.Samples.begin(),frame.Samples.end(),
        [](const auto& sample){return sample.Name.find("AssetManager::LoadTexture")!=std::string::npos;}),
        "Unchanged emitter performed another texture lookup");
    e.Texture=sprites[1].Handle;
    render();
    Check(e.Runtime.ResolvedTexture==e.Texture && e.Runtime.Material->Albedo==assets.LoadTexture(e.Texture),
        "Emitter did not switch texture handles");
    const auto secondTexture=e.Runtime.Material->Albedo;
    Check(secondTexture && secondTexture!=firstTexture,"Emitter did not bind the replacement sprite");
    assets.Release(e.Texture);
    render();
    Check(e.Runtime.TextureCacheRevision==assets.GetTextureCacheRevision() &&
        e.Runtime.Material->Albedo!=secondTexture && e.Runtime.Material->Albedo==assets.LoadTexture(e.Texture),
        "Emitter retained a released texture");
    e.Texture=AssetHandle(0);
    render();
    Check(!e.Runtime.Material->Albedo,"Emitter retained a cleared texture");
}

static void TestMaterialQueues(const Ref<Framebuffer>& buffer)
{
    SceneCamera camera;
    camera.SetViewportSize(128, 128);
    camera.SetOrthographic(4, .1f, 30);
    const auto plane = Mesh::CreatePlane();
    auto draw = [&](RenderMode3D mode, glm::vec4 tint, float z, int id) {
        Renderer3D::Surface surface;
        surface.Material = CreateRef<PBRMaterial3D>();
        surface.Material->DoubleSided = true;
        surface.Material->Mode = mode;
        surface.Material->Emission = glm::vec3(tint);
        Renderer3D::SetSurface(surface);
        Renderer3D::DrawMesh(plane, glm::translate(glm::mat4(1), glm::vec3(0, 0, z)),
            nullptr, tint, false, id);
    };
    auto render = [&](bool reverse, float nearAlpha) {
        buffer->Bind();
        RenderCommand::SetClearColor({0,0,0,1});
        RenderCommand::Clear();
        buffer->ClearAttachment(1, -1);
        Renderer3D::BeginScene(camera, glm::mat4(1));
        Renderer3D::SetLighting({}, {});
        auto nearObject = [&] { draw(RenderMode3D::Transparent, {0, 1, 0, nearAlpha}, 3, 33); };
        auto farObject = [&] { draw(RenderMode3D::Transparent, {1, 0, 0, .5f}, 5, 55); };
        if (reverse) { farObject(); nearObject(); } else { nearObject(); farObject(); }
        draw(RenderMode3D::Opaque, {0, 0, 1, 1}, 8, 88);
        draw(RenderMode3D::AlphaCutout, {1, 1, 1, .2f}, 2, 22);
        Renderer3D::EndScene();
        std::vector<uint8_t> pixels;
        Check(buffer->ReadColorAttachment(0, pixels), "Transparent color readback failed");
        Check(buffer->ReadPixel(1, 64, 64) == (nearAlpha > .1f ? 33 : 55),
            "Transparent picking or cutout threshold failed");
        return pixels;
    };
    const auto image = render(false, .5f);
    Check(image == render(true, .5f), "Transparent color depends on submission order");
    const auto center = (64 * 128 + 64) * 4;
    Check(image[center] > 5 && image[center+1] > image[center] && image[center+2] > 5,
        "Transparent layers did not blend back to front: RGB " + std::to_string(image[center]) + "," +
        std::to_string(image[center+1]) + "," + std::to_string(image[center+2]));
    Check(render(false, .08f) != render(true, 0.f), "Low-alpha surface lost color coverage");
}

static void TestCascadeStability() {
    SceneCamera camera;camera.SetViewportSize(128,128);camera.SetPerspective(glm::radians(60.f),.1f,150.f);
    Renderer3D::Light sun;sun.Direction={0,-1,0};sun.ShadowExtent=40;
    Renderer3D::Light spot;spot.Type=2;spot.Direction={0,0,1};
    auto matrices=[&](float x) {
        Renderer3D::BeginScene(camera,glm::translate(glm::mat4(1),glm::vec3(x,0,0)));
        Renderer3D::SetLighting({sun,spot,spot,spot},{});
        auto views=Renderer3D::GetShadowViewProjections();Renderer3D::EndScene();return views;
    };
    auto a=matrices(0),b=matrices(.0001f);
    Check(a.size()==6 && b.size()==6,"Four directional cascades and two spot shadows required");
    for(int c=0;c<4;++c) for(int column=0;column<4;++column)
        Check(glm::length(glm::vec2(a[c][column]-b[c][column]))<.000001f,"Subtexel movement shifted cascade XY");
    Check(Frustum(a[3]).Intersects(RenderBounds::Transform(glm::vec3(-1),glm::vec3(1),
        glm::translate(glm::mat4(1),glm::vec3(0,0,100)))),"Far cascade lost 100m geometry");
}

static void TestOptionalHDRPasses(const Ref<Framebuffer>& buffer)
{
    PostProcessPipeline pipeline(RenderCommand::GetRendererAPI());
    auto& profiler = FrameProfiler::Get();
    const auto initial = ProfileResourceTracker::Get().Snapshot().FramebufferCount;
    auto render = [&](float ao, float bloom, unsigned draws, unsigned targets) {
        buffer->Bind();
        RenderCommand::SetClearColor({8.f,.25f,.125f,1});
        RenderCommand::Clear();
        buffer->ClearAttachment(1, 73);
        auto state = RenderCommand::CaptureState();
        profiler.SetRecording(true);
        const auto frameID = profiler.BeginFrame(1./60);
        pipeline.Apply3D(*state, glm::mat4(1), glm::mat4(1), 1.f, 1.f, bloom, ao);
        profiler.EndFrame(frameID);
        profiler.SetRecording(false);
        state.reset();
        FrameProfile frame;
        Check(profiler.ReadFrame(frameID, frame) && frame.DrawCalls == draws &&
            frame.Resources.FramebufferCount == initial + targets, "Incorrect HDR pass or allocation count");
        std::vector<uint8_t> pixels;
        Check(buffer->ReadColorAttachment(0,pixels) && buffer->ReadPixel(1,64,64)==73,
            "Optional HDR pass corrupted picking or color");
        return pixels;
    };
    const auto neutral = render(0,0,2,1);
    Check(neutral[0]>200 && neutral[1]>80, "Neutral HDR inputs produced a black scene");
    Check(render(1,0,4,3)==neutral, "SSAO darkened the clear background");
    const auto bright = render(0,1,11,12);
    Check(bright!=neutral && render(1,1,13,12)==bright, "Bloom or AO fallback sampled stale data");
    Check(render(-1,-1,2,12)==neutral, "Disabling effects after use did not restore neutral inputs");
}

static void TestCrossSceneReuseAndMultiPoseSkinning(const Ref<Framebuffer>& buffer) {
    struct Fixture {
        std::filesystem::path Root = std::filesystem::temp_directory_path() / ("tomcat_reuse_" + std::to_string(uint64_t(UUID())));
        ~Fixture() { AssetManager::Get().Shutdown(); std::error_code ignored; std::filesystem::remove_all(Root, ignored); }
    } fixture;
    std::filesystem::create_directories(fixture.Root);
    std::filesystem::copy("Samples/Production3D/Assets", fixture.Root / "Assets", std::filesystem::copy_options::recursive);
    auto& assets = AssetManager::Get();
    Check(assets.Initialize(fixture.Root / "Assets", fixture.Root / "Library"), "Reuse fixture initialization failed");

    // 1. Cross-scene shared read-only model reuse across Scene::Copy() + Play state isolation.
    Ref<Scene> editScene = CreateRef<Scene>();
    auto editRobot = editScene->CreateEntity("EditRig");
    auto& editMesh = editRobot.AddComponent<SkinnedMeshComponent>();
    editMesh.MeshHandle = AssetHandle(RobotMesh);
    auto& editAnim = editRobot.AddComponent<Animator3DComponent>();
    editAnim.ClipName = "Attack";
    auto editGlassEntity = editScene->CreateEntity("MatTarget");
    auto& editGlass = editGlassEntity.AddComponent<MeshComponent>();
    editGlass.PrimitiveType = 3;
    editGlass.MaterialSlots = { AssetHandle(RobotMesh + 5) };

    RenderCameraView camera;
    camera.ViewProjection = glm::scale(glm::mat4(1), glm::vec3(0.45f, 0.8f, 0.2f));
    camera.Position = { 0, 0, -3 };
    auto renderScene = [&](Scene& target, float dt) {
        buffer->Bind();
        RenderCommand::Clear();
        buffer->ClearAttachment(1, -1);
        target.OnUpdateEditor(Timestep(dt), camera);
    };

    renderScene(*editScene, 0.0f);
    Check(editMesh.Model != nullptr, "Edit scene failed to resolve shared rigged model");
    const Ref<Model> editSharedModel = editMesh.Model;
    const float editOriginalRoughness = editGlass.SlotMaterial(0)->Roughness;
    const float editOriginalTime = editAnim.Runtime.Time;

    const auto diagBeforePlay = assets.GetCacheDiagnostics();
    Ref<Scene> playScene = Scene::Copy(editScene);
    Check(playScene != nullptr, "Scene::Copy failed for reuse regression");
    // Mutate Play scene material instance and advance Play animation.
    auto findByUuid = [](Scene& target, UUID id) -> Entity {
        for (auto raw : target.GetRegistry().view<ID>())
            if (Entity(raw, &target).GetUUID() == id)
                return Entity(raw, &target);
        return {};
    };
    auto playGlassEntity = findByUuid(*playScene, editGlassEntity.GetUUID());
    Check(bool(playGlassEntity), "Copied Play scene missing MatTarget");
    auto& playGlass = playGlassEntity.GetComponent<MeshComponent>();
    Check(playScene->SetMaterialInstanceValue(playGlass, 0, 2, glm::vec4(0.91f), AssetHandle(0)),
        "Failed to override material instance in Play scene");
    renderScene(*playScene, 0.45f);
    const auto diagAfterPlay = assets.GetCacheDiagnostics();
    auto playRobot = findByUuid(*playScene, editRobot.GetUUID());
    Check(bool(playRobot) && playRobot.GetComponent<SkinnedMeshComponent>().Model == editSharedModel,
        "Copied Play scene did not reuse the read-only shared Model");
    Check(diagAfterPlay.GlobalInvalidations == diagBeforePlay.GlobalInvalidations,
        "Play scene resolution triggered global cache invalidation");
    Check(diagAfterPlay.ModelCacheHits > diagBeforePlay.ModelCacheHits,
        "Play scene did not hit the project-scoped Model cache");
    Check(diagAfterPlay.ModelBuilds == diagBeforePlay.ModelBuilds
        && diagAfterPlay.MeshDecodes == diagBeforePlay.MeshDecodes
        && diagAfterPlay.StaticGpuBufferCreates == diagBeforePlay.StaticGpuBufferCreates,
        "Play scene redundantly rebuilt models or static GPU buffers on warm reuse");
    // Destroy Play scene (simulating Stop) and verify Edit scene is completely unpolluted.
    playScene.reset();
    Check(std::abs(editGlass.SlotMaterial(0)->Roughness - editOriginalRoughness) < 1e-5f,
        "Play material override polluted the Edit scene");
    Check(std::abs(editAnim.Runtime.Time - editOriginalTime) < 1e-5f,
        "Play animation state polluted the Edit scene");

    // 2. Multi-pose A -> B -> A bone atlas packing in one flush + unchanged pose upload skip.
    Scene multiPose;
    auto spawnRig = [&](const char* name, float x, const char* clip, float time) {
        auto e = multiPose.CreateEntity(name);
        e.GetComponent<Transform>()._Translation = { x, 0.0f, 0.0f };
        auto& sm = e.AddComponent<SkinnedMeshComponent>();
        sm.MeshHandle = AssetHandle(RobotMesh);
        sm.CastShadows = false;
        auto& anim = e.AddComponent<Animator3DComponent>();
        anim.ClipName = clip;
        anim.Runtime.Time = time;
        anim.Playing = false;
        return e;
    };
    auto leftA = spawnRig("RigA_Left", -1.4f, "Attack", 0.0f);
    auto midB = spawnRig("RigB_Mid", 0.0f, "Attack", 0.5f);
    auto rightA = spawnRig("RigA_Right", 1.4f, "Attack", 0.0f);
    (void)leftA; (void)midB; (void)rightA;

    Renderer3D::ResetStats();
    renderScene(multiPose, 0.0f);
    const auto firstStats = Renderer3D::GetStatsBlocking();
    Check(firstStats.BoneUploads == 1 && firstStats.BoneUploadBytes > 0,
        "Multi-pose A->B->A flush did not pack all poses into a single bone atlas upload");

    // Verify all 3 entities rendered and leftA / midB / rightA picked cleanly.
    auto countPicked = [&](Entity e) {
        int hits = 0;
        for (int y = 8; y < 120; y += 3)
            for (int x = 0; x < 128; x += 2)
                hits += (buffer->ReadPixel(1, x, y) == int(uint32_t(e))) ? 1 : 0;
        return hits;
    };
    const int hitsLeft = countPicked(leftA);
    const int hitsMid = countPicked(midB);
    const int hitsRight = countPicked(rightA);
    Check(hitsLeft > 15 && hitsMid > 15 && hitsRight > 15,
        "Multi-pose A->B->A skinned entities failed to render cleanly");

    // Re-rendering the exact same static poses must skip bone texture upload completely.
    Renderer3D::ResetStats();
    renderScene(multiPose, 0.0f);
    const auto secondStats = Renderer3D::GetStatsBlocking();
    Check(secondStats.BoneUploads == 0 && secondStats.BoneUploadBytes == 0,
        "Unchanged bone poses triggered redundant GPU bone upload");
}

static void TestDoubleSidedLighting(const Ref<Framebuffer>& buffer)
{
    SceneCamera camera;
    camera.SetViewportSize(128,128);
    camera.SetPerspective(glm::radians(60.f),.1f,100);
    const auto plane=Mesh::CreatePlane();
    Renderer3D::Surface surface;
    surface.Material=CreateRef<PBRMaterial3D>();
    surface.Material->DoubleSided=true;
    Renderer3D::Environment env;
    env.ShowSky=false; env.AmbientIntensity=0;
    Renderer3D::Light light;
    light.CastShadows=false;
    auto render = [&](bool front, bool mirrored, float lightZ) {
        buffer->Bind(); RenderCommand::Clear(); buffer->ClearAttachment(1,-1);
        auto pose=glm::translate(glm::mat4(1),glm::vec3(0,0,3));
        if(front) pose=glm::rotate(pose,glm::pi<float>(),glm::vec3(0,1,0));
        if(mirrored) pose=glm::scale(pose,glm::vec3(-1,1,1));
        light.Direction={0,0,lightZ};
        Renderer3D::BeginScene(camera,glm::mat4(1));
        Renderer3D::SetLighting({light},env);
        Renderer3D::SetSurface(surface);
        Renderer3D::DrawMesh(plane,pose,nullptr,glm::vec4(1),false,75);
        Renderer3D::EndScene();
        std::vector<uint8_t> pixels;
        Check(buffer->ReadColorAttachment(0,pixels) && buffer->ReadPixel(1,64,64)==75,
            "Double-sided quad was not drawn");
        return int(pixels[(64*128+64)*4]);
    };
    for(bool normalMap : {false,true}) {
        if(normalMap) {
            surface.Material->Normal=Texture2D::Create(1,1);
            const uint8_t normal[]={185,128,242,255};
            surface.Material->Normal->SetData(normal,sizeof(normal));
        }
        for(bool front : {false,true}) for(bool mirrored : {false,true}) {
            const int lit=render(front,mirrored,1);
            const int dark=render(front,mirrored,-1);
            Check(lit>dark+30,"Incorrect two-sided lighting for face, transform or normal map");
        }
    }
}

static void TestLightingPixels(const Ref<Framebuffer>& buffer)
{
    SceneCamera camera; camera.SetViewportSize(128,128); camera.SetPerspective(glm::radians(60.0f),.1f,100);
    auto plane = Mesh::CreatePlane(), cube = Mesh::CreateCube();
    Renderer3D::Environment environment; environment.ShowSky = true; environment.AmbientIntensity = .03f;
    Renderer3D::Light light; light.Direction = glm::normalize(glm::vec3(.6f,.2f,1)); light.ShadowExtent = 8;
    Renderer3D::Surface surface;
    auto planeTransform = glm::translate(glm::mat4(1),glm::vec3(0,0,5)) * glm::rotate(glm::mat4(1),glm::pi<float>(),glm::vec3(0,1,0)) * glm::scale(glm::mat4(1),glm::vec3(4));
    auto render = [&](bool blocker, const std::vector<Renderer3D::Light>& lights, bool cutout=false) {
        buffer->Bind(); RenderCommand::Clear(); buffer->ClearAttachment(1,-1);
        Renderer3D::BeginScene(camera,glm::mat4(1)); Renderer3D::SetLighting(lights,environment); Renderer3D::SetSurface(surface);
        Renderer3D::DrawMesh(plane,planeTransform,nullptr,glm::vec4(.7f,.4f,.2f,1),false,200);
        if(cutout) {
            Renderer3D::Surface mask; mask.Material=CreateRef<PBRMaterial3D>();mask.Material->Mode=RenderMode3D::AlphaCutout;
            mask.Material->BaseColor.a=.1f; Renderer3D::SetSurface(mask);
        }
        if(blocker) Renderer3D::DrawMesh(cube,glm::translate(glm::mat4(1),glm::vec3(0,0,3)),nullptr,glm::vec4(1),false,201);
        Renderer3D::EndScene();
        std::vector<uint8_t> pixels;
        Check(buffer->ReadColorAttachment(0, pixels) && pixels.size() == 128 * 128 * 4,
            "3D color attachment readback failed");
        return pixels;
    };
    // Only the last light contributes. Exercise the legacy cutoff, tile list and overflow path.
    Renderer3D::Light local;
    local.Type=1; local.Position={0,0,3}; local.Intensity=20; local.CastShadows=false;
    auto reference=render(false,{local});
    auto unlit=render(false,{});
    Check(reference!=unlit,"Point light fixture is dark");
    for(int count : {1,16,17,64,65,256,1024}) {
        std::vector<Renderer3D::Light> lamps(count,local);
        for(int i=0;i<count-1;++i) lamps[i].Intensity=0;
        environment.Quality=1;
        auto pixels=render(false,lamps);
        auto stats=Renderer3D::GetStats();
        if (count==1) std::cout << "Light list backend: " << stats.QualityReason << std::endl;
        Check(stats.SubmittedLights==uint32_t(count) && stats.LightTiles==64
            && stats.LightClusters==64*24 && stats.OverflowTiles==0
            && (stats.DenseTiles!=0)==(count>64),"Incorrect clustered light counts");
        Check(pixels==reference && buffer->ReadPixel(1,64,64)==200,"Tiled lighting differs from reference");
        environment.Quality=0;
        if(count==17) Check(render(false,lamps)==unlit,"Legacy light cap changed");
    }
    // Lights behind the eye should neither overflow the grid nor disturb
    // compaction of the visible light in the second group of 64.
    {
        auto behind=local;
        behind.Position.z=-2.f*behind.Range-1.f;
        std::vector<Renderer3D::Light> lamps(80,behind);
        lamps.push_back(local);
        environment.Quality=1;
        Check(render(false,lamps)==reference && Renderer3D::GetStats().OverflowTiles==0
            && Renderer3D::GetStats().DenseTiles==0,
            "Behind-camera lights filled the grid or lost the visible light");
        environment.Quality=0;
    }
    if (buffer->GetSpecification().Attachments.Attachments[0].TextureFormat==FramebufferTextureFormat::RGBA16F) {
        environment.Quality=1;
        Renderer3D::ResetStats();
        render(false,{local});
        const uint32_t singlePassMainDraws = Renderer3D::GetStats().MainDrawCalls;
        for (int quality : {2,3,2}) {
            environment.Quality=quality;
            environment.AmbientIntensity=0;
            environment.AOStrength=0;
            Renderer3D::ResetStats();
            auto direct=render(false,{local});
            Check(Renderer3D::GetStats().MainDrawCalls==singlePassMainDraws,
                "High/Ultra quality duplicated opaque main draw calls");
            environment.AOStrength=1;
            Check(render(false,{local})==direct && Renderer3D::GetStats().EffectiveQuality==quality
                && buffer->ReadPixel(1,64,64)==200,"Screen lighting altered direct light or picking");
            for (int mode : {2,3,4,5,6}) {
                environment.DebugView=mode;
                render(true,{local});
            }
            environment.DebugView=0;
        }
        environment.AmbientIntensity=.03f; environment.Quality=0; environment.AOStrength=.8f;
        Check(render(false,{local})==reference,"Screen lighting leaked into compatibility view");
    }
    Check(render(true,{light},true)==render(false,{light}),"Alpha-cutout shadow or color discarded incorrectly");
    auto shadowed = render(true,{light}); light.CastShadows = false; auto unshadowed = render(true,{light});
    int shadowPixels = 0;
    for (size_t pixel = 0; pixel < 128 * 128; ++pixel)
    {
        if (int(unshadowed[pixel * 4]) - int(shadowed[pixel * 4]) > 15
            && buffer->ReadPixel(1, static_cast<int>(pixel % 128), static_cast<int>(pixel / 128)) == 200)
            ++shadowPixels;
    }
    Check(shadowPixels>20,"Directional shadow failed to darken receiver");
    surface.ReceiveShadows=false;light.CastShadows=true;auto noReceive=render(true,{light});
    Check(noReceive==unshadowed,"ReceiveShadows toggle failed");surface.ReceiveShadows=true;
    auto lit=render(false,{light}), dark=render(false,{});
    const size_t center=(64*128+64)*4;
    Check(lit[center]>dark[center]+20,"Directional light has no effect");
    light.Type=1; light.Position={0,0,2}; light.Intensity=30; auto point=render(false,{light});
    Check(point[center]>dark[center]+20,"Point light has no effect");
    light.Type=2;light.Direction={0,0,1};auto spot=render(false,{light});light.Direction={0,0,-1};auto away=render(false,{light});
    Check(spot[center]>away[center]+20,"Spot cone direction has no effect");
    environment.AmbientIntensity=1;surface.Metallic=0;auto dielectric=render(false,{});
    surface.Metallic=1;auto metal=render(false,{});Check(dielectric!=metal,"Metallic BRDF has no effect");
    surface.Roughness=.08f;auto smooth=render(false,{});surface.Roughness=.9f;auto rough=render(false,{});
    Check(smooth!=rough,"Environment roughness has no effect");
    environment.ShowSky=false;auto noSky=render(false,{});environment.ShowSky=true;auto sky=render(false,{});
    Check(sky!=noSky && buffer->ReadPixel(1, 0, 0)==-1,"Sky background/picking failed");
    std::vector<uint8_t> hdr;std::string error;Check(BuildTextureArtifact(HDRSource(),{},"windows-x64",hdr,error),error);
    environment.Panorama=Texture2D::Create(hdr.data(),static_cast<uint32_t>(hdr.size()));
    Check(environment.Panorama && environment.Panorama->IsLoaded(),"HDR GPU upload failed");
    auto panorama=render(false,{});Check(panorama!=sky,"Panorama not sampled");
    auto bakes=Renderer3D::GetStatsBlocking().EnvironmentBakes;
    Check(bakes>0,"Environment was never convolved");
    Check(render(false,{})==panorama && Renderer3D::GetStatsBlocking().EnvironmentBakes==bakes,"Static IBL was rebaked");
    environment.Rotation+=90;
    render(false,{});
    Check(Renderer3D::GetStatsBlocking().EnvironmentBakes==bakes+1,"Environment rotation did not invalidate IBL");
    std::cout<<"Sky, HDR, directional/point/spot lights, shadow ("<<shadowPixels<<" pixels), PBR tests passed\n";
}

static void WriteDemo(const std::filesystem::path& path, bool primitives = false)
{
    auto scene = CreateRef<Scene>(); scene->SetSceneName("PBR Lighting");
    auto camera = scene->CreateEntityWithUUID(UUID(9001), "Camera");
    camera.AddComponent<C_Camera>()._Camera.SetPerspective(glm::radians(55.0f),.1f,100);
    camera.GetComponent<Transform>()._Translation = {0,3,-8};
    camera.GetComponent<Transform>()._Rotation = {glm::radians(15.0f),0,0};
    auto environment = scene->CreateEntityWithUUID(UUID(9002), "Sky and environment");
    environment.AddComponent<Environment3D>().AmbientIntensity = .7f;
    auto sun = scene->CreateEntityWithUUID(UUID(9003), "Sun - directional shadows");
    sun.AddComponent<Light3D>().ShadowExtent = 14;
    sun.GetComponent<Transform>()._Rotation = glm::radians(glm::vec3(50,-35,0));
    auto ground = scene->CreateEntityWithUUID(UUID(9004), "Ground");
    auto& floor = ground.AddComponent<MeshComponent>(); floor.PrimitiveType=2;floor.Roughness=.85f;floor.Color={.35f,.38f,.42f,1};
    ground.GetComponent<Transform>()._Rotation.x=-glm::half_pi<float>();
    ground.GetComponent<Transform>()._Translation={0,-.65f,3}; ground.GetComponent<Transform>()._Scale={18,18,1};
    for(int row=0;row<2;row++) for(int i=0;i<5;i++) {
        auto cube=scene->CreateEntityWithUUID(UUID(9010+row*5+i),std::string(row?"Metal ":"Dielectric ")+std::to_string(i+1));
        auto& mesh=cube.AddComponent<MeshComponent>();mesh.PrimitiveType=1;mesh.Metallic=float(row);mesh.Roughness=.08f+float(i)*.22f;
        mesh.Color=row?glm::vec4(.85f,.56f,.22f,1):glm::vec4(.13f,.38f,.65f,1);
        cube.GetComponent<Transform>()._Translation={float(i-2)*1.65f,0,float(row)*2.5f+1.0f};
        cube.GetComponent<Transform>()._Rotation.y=glm::radians(20.0f);
    }
    if (primitives) {
        scene->SetSceneName("Six Primitives");
        for(int row=0;row<2;++row) for(int i=0;i<5;++i) scene->DestroyEntity(scene->FindEntityByUUID(UUID(9010+row*5+i)));
        const char* names[]={"Cube","Sphere","Capsule","Cylinder","Plane","Quad"};
        const int types[]={1,3,4,5,6,2};
        for(int i=0;i<6;++i) {
            auto entity=scene->CreateEntityWithUUID(UUID(9050+i),names[i]);auto& mesh=entity.AddComponent<MeshComponent>();
            mesh.PrimitiveType=types[i];mesh.Roughness=.25f;mesh.Metallic=.25f;
            mesh.Color=glm::vec4(.15f+float(i)*.1f,.4f,.7f-float(i)*.06f,1);
            auto& t=entity.GetComponent<Transform>();t._Translation={float(i)*1.8f-4.5f,.4f,2};
            if(types[i]==6)t._Scale={.13f,1,.13f};
            if(types[i]==2)t._Rotation.y=glm::pi<float>();
        }
        camera.GetComponent<Transform>()._Translation={0,4,-10};
        camera.GetComponent<Transform>()._Rotation.x=glm::radians(18.0f);
    }
    // Every demo entity is a root, so local TRS equals world TRS. Loading rebuilds world from local,
    // so writing only the world block would reset every entity to the origin on reload.
    for(auto handle:scene->GetRegistry().view<Transform>()) {
        auto& t=scene->GetRegistry().get<Transform>(handle);
        t._LocalTranslation=t._Translation;t._LocalRotation=t._Rotation;t._LocalScale=t._Scale;
    }
    Check(scene->SyncTransformHierarchy(), "Demo transform hierarchy failed to synchronize");
    std::string document,error; Check(SceneArchiveCodec::Encode(scene,document,error),error);
    std::filesystem::create_directories(path.parent_path()); {std::ofstream file(path);file<<document;}
    FramebufferSpecification spec;spec.Width=960;spec.Height=540;
    spec.Attachments={FramebufferTextureFormat::RGBA8,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
    auto buffer=Framebuffer::Create(spec);buffer->Bind();scene->OnViewportResize(960,540);scene->OnRenderRuntime();
    std::vector<uint8_t> pixels;
    Check(buffer->ReadColorAttachment(0, pixels), "Demo color readback failed");
    std::ofstream image(path.string()+".ppm",std::ios::binary);image<<"P6\n960 540\n255\n";
    for (int y = 539; y >= 0; --y)
        for (int x = 0; x < 960; ++x)
            image.write(reinterpret_cast<const char*>(pixels.data() + (y * 960 + x) * 4), 3);
    buffer->Unbind();
}

static void TestStationMotion()
{
    struct ProjectCopy {
        std::filesystem::path Root = std::filesystem::temp_directory_path() /
            ("tomcat_station_" + std::to_string(uint64_t(UUID())));
        ~ProjectCopy() {
            AssetManager::Get().Shutdown();
            std::error_code ignored;
            std::filesystem::remove_all(Root,ignored);
        }
    } copy;
    const auto assets = copy.Root/"Assets";
    std::filesystem::create_directories(assets);
    for (auto file : {"Sprinter.gltf","Sprinter.gltf.tcmeta","Locomotion.tccontroller","Locomotion.tccontroller.tcmeta"})
        std::filesystem::copy_file(std::filesystem::path("Samples/NightStation/Assets")/file,assets/file);
    Check(AssetManager::Get().Initialize(assets,copy.Root/"Library"),"Station asset initialization");
    for (int rate : {30,60,144}) {
        auto scene = CreateRef<Scene>();
        auto box = [&](glm::vec3 pos,glm::vec3 half) {
            auto e = scene->CreateEntity("Collider");
            scene->SetLocalTransform(e,pos,glm::vec3(0),glm::vec3(1));
            e.AddComponent<BoxCollider3D>().Size=half;
        };
        box({0,-.5f,0},{20,.5f,20});
        auto sign=scene->CreateEntityWithUUID(UUID(1005),"Station sign");
        scene->SetLocalTransform(sign,{1,2,4},glm::vec3(0),glm::vec3(1));
        auto button=scene->CreateEntityWithUUID(UUID(1006),"Button");
        scene->SetLocalTransform(button,{.8f,1.5f,3},glm::vec3(0),glm::vec3(1));
        box({0,1.5f,3},{12,1.5f,.1f});
        auto player=scene->CreateEntity("Runner");
        scene->SetLocalTransform(player,{0,.95f,0},glm::vec3(0,glm::pi<float>(),0),glm::vec3(1));
        player.AddComponent<CharacterController3D>();
        auto& mesh=player.AddComponent<SkinnedMeshComponent>();
        mesh.MeshHandle=AssetHandle(820000000000000002ULL);
        mesh.Skeleton=AssetHandle(820000000000000003ULL);
        auto& anim=player.AddComponent<AnimatorComponent>();
        anim.BindingKind=AnimatorTargetKind::Skeletal;
        anim.ControllerHandle=AssetHandle(820000000000000007ULL);
        anim.RootMotion=anim.AlwaysUpdate=true;
        anim.RootMotionTarget=1;
        Check(scene->OnRuntimeStart(),"Station motion startup");
        for(int i=0;i<rate*3;++i) scene->OnUpdateRuntime(Timestep(1.f/rate),false);
        auto pos=player.ReadComponent<Transform>()._Translation;
        auto& motion=anim.Runtime.Motion;
        std::cout<<"Station "<<rate<<" Hz: x="<<pos.x<<" z="<<pos.z<<" phase="<<anim.Runtime.Time
            <<" steps="<<motion.StepId<<" owner="<<motion.Status<<" "<<anim.Runtime.Graph.LastDiagnostic<<std::endl;
        Check(anim.Runtime.Graph.Graph && anim.Runtime.Graph.Graph->PoseProgram.size()==8 && !mesh.Bones.empty(),
            "Pose graph or skeleton not sampled");
        Check(std::abs(anim.Runtime.Time-3.f)<.025f,"Root clock advanced twice");
        Check(pos.z>2.3f && pos.z<2.65f && motion.Requested.z>.02f && std::abs(motion.Actual.z)<.005f,
            "Root motion did not stop at wall");
        Check(scene->MoveCharacter3D(player.GetUUID(),{-.1f,0,0},1.f/60),"Manual override");
        scene->OnUpdateRuntime(Timestep(1.f/60),false);
        Check(motion.Status.find("Explicit")!=std::string::npos,"Root motion overwrote explicit move");
        // Restart past the barrier. Verify a half-speed 2 m cycle over 10 seconds,
        // with no catch-up movement after the controller has been blocked.
        Check(scene->TeleportCharacter3D(player.GetUUID(),{0,.95f,4.f}),"Station teleport");
        anim.Speed=.5f;
        const auto before=motion.StepId;
        for (int i=0; i<rate*10; ++i) scene->OnUpdateRuntime(Timestep(1.f/rate),false);
        auto freePos=player.ReadComponent<Transform>()._Translation;
        const auto steps=motion.StepId-before;
        std::cout<<"Free motion: "<<steps<<" steps, z="<<freePos.z<<std::endl;
        Check(steps>=599 && steps<=601 && std::abs(freePos.z-4.f-float(steps)/60.f)<.001f,
            "Half-speed unblocked displacement mismatch");
        scene->OnRuntimeStop();
    }
}

static void TestLightmapAndOpenWorldCPU()
{
    // 1. UV2 versioned MeshArtifact generation, validation, and legacy v4 backward compat.
    const std::string boxObj =
        "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\n"
        "v -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
        "f 1 2 3 4\nf 5 6 7 8\nf 1 2 6 5\nf 3 4 8 7\nf 1 4 8 5\nf 2 3 7 6\n";
    std::vector<uint8_t> packedV6, packedV4;
    std::string err;
    Check(BuildMeshArtifact({ reinterpret_cast<const uint8_t*>(boxObj.data()), boxObj.size() },
        "box.obj", { { "generateLightmapUV2", "true" } }, packedV6, err), "UV2 v6 mesh build failed: " + err);
    MeshArtifact artV6;
    Check(DecodeMeshArtifact(packedV6, artV6, err) && artV6.HasUV2(), "UV2 v6 mesh decode failed: " + err);
    std::vector<MeshArtifactVertex> uvVerts(artV6.GetVertexCount());
    std::vector<uint32_t> uvInds(artV6.GetIndexCount());
    for (uint32_t i = 0; i < uvVerts.size(); ++i) Check(artV6.DecodeVertex(i, uvVerts[i]), "v6 vertex decode");
    for (uint32_t i = 0; i < uvInds.size(); ++i) Check(artV6.DecodeIndex(i, uvInds[i]), "v6 index decode");
    const auto uvVal = ValidateLightmapUV2(uvVerts, uvInds);
    Check(uvVal.Valid && !uvVal.HasOutOfBounds && !uvVal.HasOverlap && !uvVal.HasDegenerateTriangles && uvVal.MinMargin >= 0.005f,
        "Auto-generated lightmap UV2 failed validation");

    Check(BuildMeshArtifact({ reinterpret_cast<const uint8_t*>(boxObj.data()), boxObj.size() },
        "box.obj", {}, packedV4, err), "Legacy v4 mesh build failed: " + err);
    MeshArtifact artV4;
    Check(DecodeMeshArtifact(packedV4, artV4, err) && !artV4.HasUV2(), "Legacy v4 decode failed: " + err);

    // 2. Terrain foliage scatter + brush paint/erase + serialization roundtrip.
    TerrainSurfaceData terrain;
    terrain.Flatten(10.0f);
    terrain.Stamp(TerrainSurfaceData::RaiseLower, glm::vec2(64.0f, 64.0f), 40.0f, 1.0f, 0.0f, 0, false);
    FoliageComponent foliage;
    foliage.Density = 0.05f;
    foliage.MaxSlopeDegrees = 45.0f;
    foliage.MinHeight = 5.0f;
    foliage.MaxHeight = 200.0f;
    const uint32_t scattered = OpenWorldSystems::ScatterFoliageOnTerrain(
        foliage, terrain, glm::mat4(1.0f), glm::vec2(16.0f, 16.0f), glm::vec2(112.0f, 112.0f));
    Check(scattered > 50, "Terrain foliage scatter produced too few instances");
    const uint32_t painted = OpenWorldSystems::PaintFoliageBrush(foliage, glm::vec3(50.0f, 10.0f, 50.0f), 5.0f, 12);
    Check(painted == 12 && foliage.Instances.size() == scattered + 12, "Foliage brush paint count mismatch");
    const uint32_t erased = OpenWorldSystems::EraseFoliageBrush(foliage, glm::vec3(50.0f, 10.0f, 50.0f), 5.1f);
    Check(erased >= 12, "Foliage brush erase did not remove painted instances");

    FoliageComponent decodedFoliage;
    decodedFoliage.EncodedInstances = foliage.EncodedInstances;
    decodedFoliage.InstancesDirtyFromEncoded = true;
    decodedFoliage.EnsureInstancesDecoded();
    Check(decodedFoliage.Instances.size() == foliage.Instances.size(), "Foliage encoding roundtrip lost instances");

    // 3. Floating Origin Rebasing precision check.
    Scene originScene;
    Entity root = originScene.CreateEntity("FarRoot");
    root.GetComponent<Transform>()._LocalTranslation = { 100000.0f, 5.0f, -80000.0f };
    root.GetComponent<Transform>()._Translation = { 100000.0f, 5.0f, -80000.0f };
    Entity child = originScene.CreateEntity("FarChild");
    originScene.SetParent(child, root);
    child.GetComponent<Transform>()._LocalTranslation = { 2.0f, 1.0f, 3.0f };
    originScene.ShiftOrigin({ 100000.0f, 0.0f, -80000.0f });
    const auto& rt = root.GetComponent<Transform>();
    const auto& ct = child.GetComponent<Transform>();
    Check(glm::length(rt._Translation - glm::vec3(0.0f, 5.0f, 0.0f)) < 1e-3f
        && glm::length(ct._Translation - glm::vec3(2.0f, 6.0f, 3.0f)) < 1e-3f
        && glm::length(originScene.GetWorldOriginOffset() - glm::dvec3(100000.0, 0.0, -80000.0)) < 1e-3,
        "Floating origin rebasing failed to shift hierarchy cleanly");
}

static void TestLightmapAndOpenWorldGPU(const Ref<Framebuffer>& hdrBuffer)
{
    Scene room;
    auto addBox = [&](const char* name, glm::vec3 pos, glm::vec3 scale, glm::vec4 color, bool recvLM = true) {
        Entity e = room.CreateEntity(name);
        auto& t = e.GetComponent<Transform>();
        t._LocalTranslation = t._Translation = pos;
        t._LocalScale = t._Scale = scale;
        auto& m = e.AddComponent<MeshComponent>();
        m.PrimitiveType = static_cast<int32_t>(MeshPrimitive::Cube);
        m.Color = color;
        m.Roughness = 0.9f;
        m.ContributeGI = true;
        m.ReceiveLightmap = recvLM;
        return e;
    };

    addBox("LeftRedWall",   { -3.0f, 0.0f, 0.0f }, { 0.2f, 5.0f, 6.0f }, { 0.95f, 0.08f, 0.06f, 1.0f });
    addBox("RightGreenWall",{  3.0f, 0.0f, 0.0f }, { 0.2f, 5.0f, 6.0f }, { 0.06f, 0.95f, 0.10f, 1.0f });
    addBox("BackWhiteWall", {  0.0f, 0.0f, 3.0f }, { 6.0f, 5.0f, 0.2f }, { 0.85f, 0.85f, 0.85f, 1.0f });
    addBox("Floor",         {  0.0f,-2.5f, 0.0f }, { 6.0f, 0.2f, 6.0f }, { 0.85f, 0.85f, 0.85f, 1.0f });
    addBox("Ceiling",       {  0.0f, 2.5f, 0.0f }, { 6.0f, 0.2f, 6.0f }, { 0.85f, 0.85f, 0.85f, 1.0f });

    Entity redSideCube = addBox("RedSideCube",     { -1.7f, -1.6f, 0.0f }, { 1.2f, 1.2f, 1.2f }, { 0.92f, 0.92f, 0.92f, 1.0f });
    Entity greenSideCube = addBox("GreenSideCube", {  1.7f, -1.6f, 0.0f }, { 1.2f, 1.2f, 1.2f }, { 0.92f, 0.92f, 0.92f, 1.0f });

    Entity lightEnt = room.CreateEntity("CenterLight");
    lightEnt.GetComponent<Transform>()._LocalTranslation = lightEnt.GetComponent<Transform>()._Translation = { 0.0f, 1.2f, 0.0f };
    auto& light = lightEnt.AddComponent<Light3D>();
    light.Type = 1;
    light.Color = { 1.0f, 1.0f, 1.0f, 1.0f };
    light.Intensity = 40.0f;
    light.Range = 16.0f;

    Entity envEnt = room.CreateEntity("Env");
    auto& env = envEnt.AddComponent<Environment3D>();
    env.ShowSky = false;
    env.AmbientIntensity = 0.05f;
    env.Intensity = 0.1f;

    Entity probeEnt = room.CreateEntity("ProbeVolume");
    auto& pv = probeEnt.AddComponent<LightProbeVolume>();
    pv.Extents = { 2.6f, 2.0f, 2.6f };
    pv.ResolutionX = 5; pv.ResolutionY = 2; pv.ResolutionZ = 3;
    pv.BlendDistance = 1.0f;

    LightmapBakeSettings settings;
    settings.AtlasResolution = 128;
    settings.TexelsPerUnit = 3.0f;
    settings.MinChartSize = 12;
    settings.SamplesPerTexel = 24;
    settings.ProbeSamples = 96;
    settings.Bounces = 2;
    settings.Seed = 4242;

    const auto snap = LightmapBaker::CaptureSnapshot(room);
    const auto baked = LightmapBaker::Bake(snap, settings);
    Check(baked.Succeeded && !baked.Pages.empty() && baked.Instances.size() >= 7 && baked.ProbeVolumes.size() == 1,
        "Cornell room lightmap bake failed");

    const auto canceled = LightmapBaker::Bake(snap, settings, [](float, const char*) { return false; });
    Check(!canceled.Succeeded && canceled.Canceled, "Canceled lightmap bake did not abort cleanly");

    const auto bundlePath = std::filesystem::temp_directory_path() / "tomcat_regression_lightmap.tclm";
    std::string ioErr;
    Check(LightmapBaker::SaveLightmapBundle(bundlePath, baked, ioErr), "SaveLightmapBundle failed: " + ioErr);
    LightmapBakeResult reloaded;
    Check(LightmapBaker::LoadLightmapBundle(bundlePath, reloaded, ioErr)
        && reloaded.Pages.size() == baked.Pages.size()
        && reloaded.Instances.size() == baked.Instances.size()
        && reloaded.ProbeVolumes.size() == baked.ProbeVolumes.size(),
        "LoadLightmapBundle roundtrip mismatch: " + ioErr);
    std::error_code rmEc;
    std::filesystem::remove(bundlePath, rmEc);

    const auto incNoChange = LightmapBaker::BakeIncremental(snap, baked, settings);
    Check(incNoChange.Succeeded && incNoChange.RebakedInstances == 0 && incNoChange.ReusedInstances == incNoChange.TotalInstances
        && incNoChange.RebakedProbes == 0 && incNoChange.ReusedProbes == incNoChange.TotalProbes,
        "Incremental rebake with unchanged scene did not reuse all cached instances and probes");

    const uint32_t applied = LightmapBaker::ApplyBakeResultToScene(room, baked);
    Check(applied >= 8, "ApplyBakeResultToScene did not bind lightmaps and probes");

    const auto& redMC = redSideCube.GetComponent<MeshComponent>();
    const auto& greenMC = greenSideCube.GetComponent<MeshComponent>();
    Check(redMC.ReceiveLightmap && greenMC.ReceiveLightmap && redMC.LightmapTexture && greenMC.LightmapTexture
        && redMC.LightmapScaleOffset != greenMC.LightmapScaleOffset,
        "Two instances of the same Cube mesh did not receive distinct lightmap regions");

    auto meanChartColor = [&](const MeshComponent& mc) -> glm::vec3 {
        const auto& page = baked.Pages[size_t(mc.LightmapIndex)];
        const uint32_t x0 = uint32_t(mc.LightmapScaleOffset.z * page.Width);
        const uint32_t y0 = uint32_t(mc.LightmapScaleOffset.w * page.Height);
        const uint32_t w = std::max(1u, uint32_t(mc.LightmapScaleOffset.x * page.Width));
        const uint32_t h = std::max(1u, uint32_t(mc.LightmapScaleOffset.y * page.Height));
        glm::vec3 sum(0.0f); float cnt = 0.0f;
        for (uint32_t y = y0; y < std::min(page.Height, y0 + h); ++y)
            for (uint32_t x = x0; x < std::min(page.Width, x0 + w); ++x) {
                const auto& t = page.Texels[size_t(y) * page.Width + x];
                if (t.a > 0.5f) { sum += glm::vec3(t); cnt += 1.0f; }
            }
        return cnt > 0.0f ? sum / cnt : glm::vec3(0.0f);
    };
    const glm::vec3 redCubeLM = meanChartColor(redMC);
    const glm::vec3 greenCubeLM = meanChartColor(greenMC);
    Check(redCubeLM.r > redCubeLM.g * 1.15f && greenCubeLM.g > greenCubeLM.r * 1.15f,
        "Cornell room lightmap did not produce red/green wall color bleeding");

    SH9 shRed, shGreen, shFar;
    float wRed = 0.0f, wGreen = 0.0f, wFar = 0.0f;
    Check(LightmapBaker::EvaluateLightProbesAt(room, { -2.1f, -0.5f, 0.0f }, shRed, wRed) && wRed > 0.99f,
        "Light probe evaluation failed near red wall");
    Check(LightmapBaker::EvaluateLightProbesAt(room, { 2.1f, -0.5f, 0.0f }, shGreen, wGreen) && wGreen > 0.99f,
        "Light probe evaluation failed near green wall");
    Check(!LightmapBaker::EvaluateLightProbesAt(room, { 500.0f, 0.0f, 0.0f }, shFar, wFar) && wFar == 0.0f,
        "Light probe outside volume did not fall back to IBL");
    const glm::vec3 probeRed = shRed.Evaluate({ -1.0f, 0.0f, 0.0f });
    const glm::vec3 probeGreen = shGreen.Evaluate({ 1.0f, 0.0f, 0.0f });
    Check(probeRed.r > probeRed.g * 1.15f && probeGreen.g > probeGreen.r * 1.15f,
        "Baked SH9 light probes did not capture directional red/green color bleeding");

    SceneCamera cam;
    cam.SetViewportSize(128, 128);
    cam.SetPerspective(glm::radians(60.0f), 0.1f, 50.0f);
    const glm::mat4 camTransform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.2f, -4.5f));
    RenderCameraView view{ cam.GetProjection() * glm::inverse(camTransform), glm::vec3(camTransform[3]) };

    light.Enabled = false;
    hdrBuffer->Bind();
    RenderCommand::SetClearColor({ 0, 0, 0, 1 });
    RenderCommand::Clear();
    hdrBuffer->ClearAttachment(1, -1);
    room.OnUpdateEditor(Timestep(0), view, false, false);
    std::vector<uint8_t> lmPixels;
    Check(hdrBuffer->ReadColorAttachment(0, lmPixels), "Baked lightmap GPU readback failed");
    auto sampleEntityRGB = [&](Entity ent) -> glm::vec3 {
        const int targetId = static_cast<int>(static_cast<entt::entity>(ent));
        glm::vec3 sum(0.0f); float cnt = 0.0f;
        for (int y = 0; y < 128; ++y) {
            for (int x = 0; x < 128; ++x) {
                if (hdrBuffer->ReadPixel(1, x, y) == targetId) {
                    const size_t idx = (size_t(y) * 128 + size_t(x)) * 4;
                    sum += glm::vec3(lmPixels[idx], lmPixels[idx + 1], lmPixels[idx + 2]);
                    cnt += 1.0f;
                }
            }
        }
        Check(cnt > 10.0f, "Expected visible pixels for lightmapped cube");
        return sum / cnt;
    };
    const glm::vec3 redCubeGPU = sampleEntityRGB(redSideCube);
    const glm::vec3 greenCubeGPU = sampleEntityRGB(greenSideCube);
    Check(redCubeGPU.r > redCubeGPU.g * 1.05f && greenCubeGPU.g > greenCubeGPU.r * 1.05f,
        "GPU rendered lightmap cubes did not display distinct red/green indirect bounce (redCube="
        + std::to_string(redCubeGPU.r) + "," + std::to_string(redCubeGPU.g) + "," + std::to_string(redCubeGPU.b)
        + " greenCube=" + std::to_string(greenCubeGPU.r) + "," + std::to_string(greenCubeGPU.g) + "," + std::to_string(greenCubeGPU.b) + ")");

    redSideCube.GetComponent<MeshComponent>().LightmapTexture.reset();
    env.AmbientIntensity = 0.5f;
    hdrBuffer->Bind();
    RenderCommand::Clear();
    room.OnUpdateEditor(Timestep(0), view, false, false);

    light.Enabled = true;
    env.RenderQuality = 2;
    env.RealtimeGIEnabled = true;
    env.RealtimeGIIntensity = 1.5f;
    hdrBuffer->Bind();
    RenderCommand::Clear();
    room.OnUpdateEditor(Timestep(0), view, false, false);
    std::vector<uint8_t> ssgiPixels;
    Check(hdrBuffer->ReadColorAttachment(0, ssgiPixels), "Real-time SSGI GPU readback failed");

    Scene openWorld;
    Entity hlodRoot = openWorld.CreateEntity("HLODBuilding");
    auto& dp = hlodRoot.AddComponent<DistantProxy>();
    dp.ProxyStartDistance = 20.0f;
    dp.HideChildrenWhenProxied = true;
    for (int i = 0; i < 8; ++i) {
        Entity part = openWorld.CreateEntity("Part" + std::to_string(i));
        openWorld.SetParent(part, hlodRoot);
        part.GetComponent<Transform>()._LocalTranslation = { float(i % 4) * 1.2f, float(i / 4) * 1.2f, 0.0f };
        auto& mc = part.AddComponent<MeshComponent>();
        mc.PrimitiveType = static_cast<int32_t>(MeshPrimitive::Cube);
    }
    Check(OpenWorldSystems::BuildDistantProxyMesh(openWorld, hlodRoot) != nullptr, "BuildDistantProxyMesh failed");

    Entity foliageEnt = openWorld.CreateEntity("GrassField");
    auto& fc = foliageEnt.AddComponent<FoliageComponent>();
    fc.PrimitiveType = static_cast<int32_t>(MeshPrimitive::Cube);
    fc.Density = 0.5f;
    fc.CullDistance = 30.0f;
    fc.WindStrength = 0.15f;
    OpenWorldSystems::ScatterFoliageOnPlane(fc, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec2(25.0f, 25.0f), 0.0f);

    SceneCamera owCam;
    owCam.SetViewportSize(128, 128);
    owCam.SetPerspective(glm::radians(60.0f), 0.1f, 200.0f);
    auto makeView = [&](const glm::vec3& pos) {
        const glm::mat4 t = glm::translate(glm::mat4(1.0f), pos);
        return RenderCameraView{ owCam.GetProjection() * glm::inverse(t), pos };
    };
    hdrBuffer->Bind();
    Renderer3D::ResetStats();
    openWorld.OnUpdateEditor(Timestep(0.016f), makeView({ 0, 2, -8 }), false, false);
    const auto closeStats = Renderer3D::GetStatsBlocking();
    Check(!dp.ActiveInLastFrame && closeStats.SubmittedSubmeshes >= 8, "DistantProxy activated prematurely at close range");
    Check(fc.VisibleInLastFrame > 0 && fc.VisibleInLastFrame < fc.Instances.size(), "Foliage frustum/distance culling did not run");

    hdrBuffer->Bind();
    Renderer3D::ResetStats();
    openWorld.OnUpdateEditor(Timestep(0.016f), makeView({ 0, 2, -45 }), false, false);
    const auto farStats = Renderer3D::GetStatsBlocking();
    Check(dp.ActiveInLastFrame && farStats.SubmittedSubmeshes < closeStats.SubmittedSubmeshes,
        "DistantProxy did not reduce submitted meshes at far range");

    hdrBuffer->Bind();
    openWorld.OnUpdateEditor(Timestep(0.016f), makeView({ 0, 2, -8 }), false, false);
    Check(!dp.ActiveInLastFrame, "DistantProxy did not restore detailed meshes on close approach");
}

static void TestRoadmapV2GpuEndToEnd(const Ref<Framebuffer>& hdrBuffer)
{
    auto renderFrame = [&](Scene& scene, const glm::vec3& camPos, const glm::vec3& camRot,
                           std::vector<uint8_t>& outPixels, Renderer3D::Statistics& outStats) {
        scene.OnViewportResize(128, 128);
        Entity cam = scene.GetPrimaryCameraEntity();
        if (!cam) {
            cam = scene.CreateEntity("TestCam");
            auto& cc = cam.AddComponent<C_Camera>();
            cc._Camera.SetPerspective(glm::radians(60.0f), 0.1f, 150.0f);
        }
        cam.GetComponent<Transform>()._Translation = camPos;
        cam.GetComponent<Transform>()._Rotation = camRot;
        hdrBuffer->Bind();
        RenderCommand::SetClearColor({ 0.0f, 0.0f, 0.0f, 1.0f });
        RenderCommand::Clear();
        hdrBuffer->ClearAttachment(1, -1);
        Renderer3D::ResetStats();
        scene.OnRenderRuntime();
        outStats = Renderer3D::GetStatsBlocking();
        Check(hdrBuffer->ReadColorAttachment(0, outPixels), "TestRoadmapV2GpuEndToEnd: ReadColorAttachment failed");
    };
    auto pxAt = [](const std::vector<uint8_t>& px, int x, int y) {
        const size_t i = (static_cast<size_t>(y) * 128 + static_cast<size_t>(x)) * 4;
        return glm::ivec4(px[i], px[i + 1], px[i + 2], px[i + 3]);
    };

    // 1. RenderGraph real GPU RGTransientPool execution + 4-light 24-face point shadow atlas + 128->64 culled decals
    {
        Renderer3D::SetUseRenderGraph(true);
        Scene scene;
        auto env = scene.CreateEntity("Env");
        auto& e3d = env.AddComponent<Environment3D>();
        e3d.ShowSky = false;
        e3d.AmbientIntensity = 0.25f;
        e3d.RenderQuality = 2; // High -> enables ScreenLighting GTAO/SSR via RenderGraph GPU pool
        e3d.RealtimeGIEnabled = true;

        auto floor = scene.CreateEntity("Floor");
        floor.GetComponent<Transform>()._Translation = { 0.0f, -1.5f, 5.0f };
        floor.GetComponent<Transform>()._Scale = { 16.0f, 0.4f, 16.0f };
        auto& fm = floor.AddComponent<MeshComponent>();
        fm.PrimitiveType = 1;
        fm.Color = { 0.75f, 0.75f, 0.75f, 1.0f };

        auto box = scene.CreateEntity("CenterBox");
        box.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 5.0f };
        box.GetComponent<Transform>()._Scale = { 1.6f, 1.6f, 1.6f };
        auto& bm = box.AddComponent<MeshComponent>();
        bm.PrimitiveType = 1;
        bm.Color = { 0.9f, 0.85f, 0.8f, 1.0f };

        // 4 simultaneous shadow-casting point lights -> 24 shadow faces
        const glm::vec3 lightPositions[4] = {
            { -2.5f, 1.8f, 3.0f }, { 2.5f, 1.8f, 3.0f },
            { -2.5f, 1.8f, 7.0f }, { 2.5f, 1.8f, 7.0f }
        };
        for (int i = 0; i < 4; ++i) {
            auto pt = scene.CreateEntity("PtLight" + std::to_string(i));
            pt.GetComponent<Transform>()._Translation = lightPositions[i];
            auto& l = pt.AddComponent<Light3D>();
            l.Type = 1; l.Intensity = 12.0f; l.Range = 14.0f; l.CastShadows = true;
        }

        // 48 decals in front of camera (+Z) + 80 decals behind camera (-Z) = 128 submitted -> spatial frustum culling
        for (int i = 0; i < 48; ++i) {
            auto d = scene.CreateEntity("FrontDecal" + std::to_string(i));
            d.GetComponent<Transform>()._Translation = { -4.0f + (i % 8) * 1.1f, -1.2f, 3.0f + (i / 8) * 1.0f };
            auto& dc = d.AddComponent<DecalComponent>();
            dc.BoxSize = { 0.5f, 0.5f, 0.5f };
            dc.Color = { 0.8f, 0.2f, 0.2f, 0.7f };
        }
        for (int i = 0; i < 80; ++i) {
            auto d = scene.CreateEntity("BackDecal" + std::to_string(i));
            d.GetComponent<Transform>()._Translation = { -6.0f + (i % 10) * 1.2f, 0.0f, -25.0f - (i / 10) * 2.0f };
            auto& dc = d.AddComponent<DecalComponent>();
            dc.BoxSize = { 1.0f, 1.0f, 1.0f };
            dc.Color = { 0.2f, 0.2f, 0.8f, 0.7f };
        }

        std::vector<uint8_t> pixels;
        Renderer3D::Statistics stats;
        static std::vector<int> hookOrder;
        hookOrder.clear();
        auto& modules=ModuleSystem::Get();
        for (int i=0;i<4;++i) {
            Check(modules.RegisterRenderPass(std::to_string(i).c_str(),TomCatModule::RenderPassHookPoint(i),
                [](const TomCatModule::RenderPassContextV1* ctx)->int32_t {
                    if (ctx->Width && ctx->Height) hookOrder.push_back(int(ctx->Hook));
                    return 0;
                },"FrameGraphTest")==0,"Register frame graph hook");
        }
        renderFrame(scene, { 0.0f, 0.8f, 0.0f }, { glm::radians(8.0f), 0.0f, 0.0f }, pixels, stats);
        modules.UnregisterRenderPassesForOwner("FrameGraphTest");
        Check(hookOrder==std::vector<int>({0,1,2,3}),"Frame hook order or duplicate callback");

        const auto frame = Renderer3D::GetLastFrameGraphReport();
        Check(frame.Valid && frame.ExecutedPasses >= 3 && frame.BarrierCount > 0 && frame.ExecutedBarrierCount > 0
            && frame.Passes.front().Name == "ShadowMaps" && frame.Passes.back().Name == "AfterTonemap" && frame.Passes[frame.Passes.size()-2].Name == "PostProcess",
            "3D frame graph missing shadow, camera, executed barrier, or post-processing dependencies");
        const RGCompileReport rg = Renderer3D::GetLastRenderGraphReport();
        Check(rg.UsedGpuPool && rg.RealGpuFramebuffers > 0 && rg.ExecutedPasses >= 4
            && rg.PhysicalAllocations > 0 && rg.PhysicalAllocations <= rg.VirtualTransients,
            "RenderGraph did not execute with real GPU RGTransientPool (usedPool=" + std::to_string(rg.UsedGpuPool)
            + ", realFBO=" + std::to_string(rg.RealGpuFramebuffers)
            + ", passes=" + std::to_string(rg.ExecutedPasses) + ")");
        Check(stats.ActivePointShadowLights == 4 && stats.PointShadowFacesRedrawn == 24,
            "4-light point shadow atlas mismatch (lights=" + std::to_string(stats.ActivePointShadowLights)
            + ", faces=" + std::to_string(stats.PointShadowFacesRedrawn) + ")");
        Check(stats.SubmittedDecals == 128 && stats.ActiveDecals <= 64 && stats.ActiveDecals >= 24 && stats.CulledDecals >= 64,
            "Decal frustum culling mismatch (submitted=" + std::to_string(stats.SubmittedDecals)
            + ", active=" + std::to_string(stats.ActiveDecals)
            + ", culled=" + std::to_string(stats.CulledDecals) + ")");
    }

    // 2. Real 6-face Local ReflectionProbe Capture Atlas (Red room vs Blue room reflection proof)
    {
        Renderer3D::InvalidateReflectionProbes();
        Scene scene;
        auto env = scene.CreateEntity("Env");
        auto& e3d = env.AddComponent<Environment3D>();
        e3d.ShowSky = false;
        e3d.SkyColor = { 0.05f, 0.05f, 0.05f, 1.0f };
        e3d.GroundColor = { 0.05f, 0.05f, 0.05f, 1.0f };
        e3d.AmbientIntensity = 1.6f;
        e3d.RenderQuality = 0;

        auto roomLight = scene.CreateEntity("RoomLight");
        roomLight.GetComponent<Transform>()._Translation = { 0.0f, 2.5f, 4.0f };
        auto& rl = roomLight.AddComponent<Light3D>();
        rl.Type = 1; rl.Intensity = 30.0f; rl.Range = 20.0f; rl.CastShadows = false;

        std::vector<Entity> walls;
        const struct { glm::vec3 Pos; glm::vec3 Scale; } wallSpecs[6] = {
            { {  0.0f,  0.0f,  9.0f }, { 12.0f, 12.0f, 0.5f } },
            { {  0.0f,  0.0f, -1.0f }, { 12.0f, 12.0f, 0.5f } },
            { {  5.5f,  0.0f,  4.0f }, {  0.5f, 12.0f, 12.0f } },
            { { -5.5f,  0.0f,  4.0f }, {  0.5f, 12.0f, 12.0f } },
            { {  0.0f,  5.5f,  4.0f }, { 12.0f,  0.5f, 12.0f } },
            { {  0.0f, -5.5f,  4.0f }, { 12.0f,  0.5f, 12.0f } },
        };
        for (int i = 0; i < 6; ++i) {
            auto w = scene.CreateEntity("Wall" + std::to_string(i));
            w.GetComponent<Transform>()._Translation = wallSpecs[i].Pos;
            w.GetComponent<Transform>()._Scale = wallSpecs[i].Scale;
            auto& wm = w.AddComponent<MeshComponent>();
            wm.PrimitiveType = 1;
            wm.Color = { 1.0f, 0.05f, 0.05f, 1.0f };
            wm.Roughness = 0.9f;
            walls.push_back(w);
        }

        auto sphere = scene.CreateEntity("MirrorSphere");
        sphere.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 4.0f };
        sphere.GetComponent<Transform>()._Scale = { 2.0f, 2.0f, 2.0f };
        auto& sm = sphere.AddComponent<MeshComponent>();
        sm.PrimitiveType = 2; // Sphere
        sm.Color = { 1.0f, 1.0f, 1.0f, 1.0f };
        sm.Metallic = 1.0f;
        sm.Roughness = 0.05f;

        auto probe = scene.CreateEntity("LocalProbe");
        probe.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 4.0f };
        auto& rp = probe.AddComponent<ReflectionProbeComponent>();
        rp.InfluenceBoxSize = { 14.0f, 14.0f, 14.0f };
        rp.Intensity = 2.0f;
        rp.UpdateMode = ReflectionProbeUpdateMode::Realtime;
        rp.NeedsCapture = true;

        std::vector<uint8_t> redPx, bluePx;
        Renderer3D::Statistics stats;
        renderFrame(scene, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, redPx, stats);
        Check(stats.CapturedReflectionProbes >= 1 && stats.ActiveReflectionProbes >= 1,
            "Local 6-face ReflectionProbe capture did not trigger (captured=" + std::to_string(stats.CapturedReflectionProbes) + ")");
        const glm::ivec4 redCenter = pxAt(redPx, 64, 64);

        for (auto& w : walls)
            w.GetComponent<MeshComponent>().Color = { 0.05f, 0.1f, 1.0f, 1.0f };
        Renderer3D::InvalidateReflectionProbes();
        rp.NeedsCapture = true;
        renderFrame(scene, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 0.0f }, bluePx, stats);
        Check(stats.CapturedReflectionProbes >= 1, "Re-capture of local ReflectionProbe did not trigger");
        const glm::ivec4 blueCenter = pxAt(bluePx, 64, 64);

        Check(redCenter.r > redCenter.b + 20 && blueCenter.b > blueCenter.r + 20,
            "6-face ReflectionProbe atlas did not reflect local room color (redRoom="
            + std::to_string(redCenter.r) + "," + std::to_string(redCenter.g) + "," + std::to_string(redCenter.b)
            + "; blueRoom=" + std::to_string(blueCenter.r) + "," + std::to_string(blueCenter.g) + "," + std::to_string(blueCenter.b) + ")");
    }

    // 3. Temporal Volumetric Fog + TAA & TSR (Halton jitter + reprojection + multi-frame stability)
    {
        const glm::vec2 j0 = Renderer3D::ComputeHaltonJitter(0, { 128, 128 });
        const glm::vec2 j1 = Renderer3D::ComputeHaltonJitter(1, { 128, 128 });
        Check(glm::length(j0 - j1) > 1e-5f, "Halton(2,3) TAA jitter sequence was static");

        Renderer3D::InvalidateTemporalHistory();
        Scene scene;
        auto env = scene.CreateEntity("Env");
        auto& e3d = env.AddComponent<Environment3D>();
        e3d.ShowSky = true;
        e3d.RenderQuality = 1;
        e3d.AntiAliasingMode = 1; // TAA
        e3d.TemporalBlend = 0.88f;

        auto fog = scene.CreateEntity("VolFog");
        auto& vf = fog.AddComponent<VolumetricFogComponent>();
        vf.Density = 0.07f; vf.Anisotropy = 0.5f; vf.Albedo = { 0.7f, 0.8f, 0.95f };

        auto cube = scene.CreateEntity("FogCube");
        cube.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 5.0f };
        cube.AddComponent<MeshComponent>().PrimitiveType = 1;

        std::vector<uint8_t> px;
        Renderer3D::Statistics stats;
        for (int f = 0; f < 5; ++f)
            renderFrame(scene, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, px, stats);
        Check(stats.TemporalVolumetricFogActive && stats.ActiveAntiAliasingMode == 1,
            "Temporal Volumetric Fog or TAA did not activate");

        e3d.AntiAliasingMode = 2; // TSR
        e3d.Sharpness = 0.45f;
        for (int f = 0; f < 5; ++f)
            renderFrame(scene, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, px, stats);
        Check(stats.ActiveAntiAliasingMode == 2, "TSR mode did not activate");
    }

    // 4. Morph Target main-pipeline GPU vertex deformation proof
    {
        std::vector<uint8_t> bin;
        auto pushF = [&](float v) {
            uint32_t u = 0; std::memcpy(&u, &v, 4);
            for (int i = 0; i < 4; ++i) bin.push_back(static_cast<uint8_t>(u >> (i * 8)));
        };
        auto pushU16 = [&](uint16_t v) {
            bin.push_back(static_cast<uint8_t>(v & 0xFF));
            bin.push_back(static_cast<uint8_t>(v >> 8));
        };
        // Quad facing -Z covering [-1.5, 1.5] on X/Y at Z=0
        pushF(-1.5f); pushF(-1.5f); pushF(0.0f);
        pushF( 1.5f); pushF(-1.5f); pushF(0.0f);
        pushF( 1.5f); pushF( 1.5f); pushF(0.0f);
        pushF(-1.5f); pushF( 1.5f); pushF(0.0f);
        // Morph delta: shift all 4 vertices +6.0m on Y (completely out of center camera ray)
        for (int i = 0; i < 4; ++i) { pushF(0.0f); pushF(6.0f); pushF(0.0f); }
        // Two CCW triangles facing -Z toward camera at (0,0,0) with well-defined (0,0,-1) normal
        pushU16(0); pushU16(2); pushU16(1);
        pushU16(0); pushU16(3); pushU16(2);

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
            "\"buffers\":[{\"uri\":\"data:application/octet-stream;base64," + b64 + "\",\"byteLength\":108}],"
            "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":48},"
            "{\"buffer\":0,\"byteOffset\":48,\"byteLength\":48},"
            "{\"buffer\":0,\"byteOffset\":96,\"byteLength\":12}],"
            "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\",\"min\":[-1.5,-1.5,0],\"max\":[1.5,1.5,0]},"
            "{\"bufferView\":1,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\",\"min\":[0,6,0],\"max\":[0,6,0]},"
            "{\"bufferView\":2,\"componentType\":5123,\"count\":6,\"type\":\"SCALAR\"}],"
            "\"meshes\":[{\"name\":\"MorphQuad\",\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":2,\"targets\":[{\"POSITION\":1}]}],\"extras\":{\"targetNames\":[\"LiftUp\"]}}],"
            "\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0}";

        std::vector<uint8_t> artifactBytes;
        std::string err;
        const bool builtMorph = BuildMeshArtifact(
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(gltf.data()), gltf.size()),
            "morph_quad.gltf", artifactBytes, err);
        Check(builtMorph, "Morph quad BuildMeshArtifact failed: " + err);
        MeshArtifact decoded;
        const bool decodedMorph = DecodeMeshArtifact(std::move(artifactBytes), decoded, err);
        Check(decodedMorph, "Morph quad DecodeMeshArtifact failed: " + err);
        auto model = Model::FromArtifact(decoded);
        Check(model && !model->GetMorphTargets().empty(), "Model::FromArtifact lost morph targets");

        Scene scene;
        auto env = scene.CreateEntity("Env");
        env.AddComponent<Environment3D>().ShowSky = false;
        auto quad = scene.CreateEntity("MorphedQuad");
        quad.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 4.0f };
        auto& mc = quad.AddComponent<MeshComponent>();
        mc.Model = model;
        mc.MorphWeights = { 0.0f };

        std::vector<uint8_t> px;
        Renderer3D::Statistics stats;
        renderFrame(scene, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, px, stats);
        const int quadId = static_cast<int>(static_cast<uint32_t>(quad));
        const int idAtZero = hdrBuffer->ReadPixel(1, 64, 64);
        Check(idAtZero == quadId, "Unmorphed quad was not visible at center pixel (got " + std::to_string(idAtZero) + ")");

        mc.MorphWeights = { 1.0f };
        renderFrame(scene, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, px, stats);
        const int idAtOne = hdrBuffer->ReadPixel(1, 64, 64);
        Check(mc.ActiveMorphTargets == 1 && idAtOne != quadId,
            "Morph target weight=1.0 did not deform rendered vertices away from center (active="
            + std::to_string(mc.ActiveMorphTargets) + ", centerId=" + std::to_string(idAtOne) + ")");
    }

    // 5. ShaderGraph -> Real GPU PBRMaterial3D (BuildRuntimeMaterial) + ExportMaterialAssets (.tcshadergraph/.glsl/.tcmat)
    {
        ShaderGraphAsset graph;
        graph.Name = "GreenGlowGraph";
        ShaderGraphNode colorNode;
        colorNode.Id = 1; colorNode.Kind = ShaderNodeKind::ConstantColor; colorNode.Name = "Green";
        colorNode.ConstValue = { 0.1f, 0.95f, 0.2f, 1.0f };
        ShaderGraphNode master;
        master.Id = 2; master.Kind = ShaderNodeKind::PbrMasterOutput; master.Name = "Master";
        graph.Nodes = { colorNode, master };
        graph.Links = { { 1, 0, 2, 0 } }; // BaseColor

        std::string err;
        auto runtimeMat = ShaderGraphCompiler::BuildRuntimeMaterial(graph, &err);
        Check(runtimeMat && runtimeMat->CustomShader, "ShaderGraphCompiler::BuildRuntimeMaterial failed: " + err);

        const auto tmpDir = std::filesystem::temp_directory_path() / ("tomcat_sg_export_" + std::to_string(uint64_t(UUID())));
        const auto exp = ShaderGraphCompiler::ExportMaterialAssets(graph, tmpDir, false);
        Check(exp.Succeeded
            && std::filesystem::exists(exp.GraphPath)
            && std::filesystem::exists(exp.ShaderPath)
            && std::filesystem::exists(exp.MaterialPath),
            "ShaderGraphCompiler::ExportMaterialAssets failed: " + exp.Error);
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);

        Scene scene;
        auto env = scene.CreateEntity("Env");
        auto& e3d = env.AddComponent<Environment3D>();
        e3d.ShowSky = false;
        e3d.AmbientIntensity = 0.8f;
        e3d.RenderQuality = 0;

        auto sun = scene.CreateEntity("Sun");
        sun.GetComponent<Transform>()._Rotation = { glm::radians(30.0f), 0.0f, 0.0f };
        auto& dl = sun.AddComponent<Light3D>();
        dl.Type = 0; dl.Intensity = 2.0f; dl.CastShadows = false;

        auto cube = scene.CreateEntity("ShaderGraphCube");
        cube.GetComponent<Transform>()._Translation = { 0.0f, 0.0f, 3.5f };
        cube.GetComponent<Transform>()._Scale = { 2.0f, 2.0f, 2.0f };
        auto& mc = cube.AddComponent<MeshComponent>();
        mc.PrimitiveType = 1;
        mc.InstanceMaterials = { runtimeMat };

        std::vector<uint8_t> px;
        Renderer3D::Statistics stats;
        renderFrame(scene, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, px, stats);
        const glm::ivec4 center = pxAt(px, 64, 64);
        const int picked = hdrBuffer->ReadPixel(1, 64, 64);
        Check(picked == static_cast<int>(static_cast<uint32_t>(cube))
            && center.g > center.r + 40 && center.g > center.b + 40,
            "ShaderGraph CustomShader material did not render green lit pixels + entity ID (rgb="
            + std::to_string(center.r) + "," + std::to_string(center.g) + "," + std::to_string(center.b)
            + ", pick=" + std::to_string(picked) + ")");
    }

    // 6. Large-Scale GPU Performance & 120-Frame Stability Soak (no FBO leaks, bounded submit time)
    {
        Renderer3D::SetUseRenderGraph(true);
        Renderer3D::InvalidateTemporalHistory();
        Renderer3D::InvalidateReflectionProbes();
        Scene scene;
        auto env = scene.CreateEntity("Env");
        auto& e3d = env.AddComponent<Environment3D>();
        e3d.ShowSky = true;
        e3d.RenderQuality = 2; // RenderGraph real GPU pool
        e3d.AntiAliasingMode = 2; // TSR

        auto fog = scene.CreateEntity("Fog");
        fog.AddComponent<VolumetricFogComponent>().Density = 0.02f;

        for (int i = 0; i < 4; ++i) {
            auto pt = scene.CreateEntity("SoakPt" + std::to_string(i));
            pt.GetComponent<Transform>()._Translation = { (i % 2 ? 6.0f : -6.0f), 3.0f, 4.0f + (i / 2) * 8.0f };
            auto& l = pt.AddComponent<Light3D>();
            l.Type = 1; l.Intensity = 10.0f; l.Range = 18.0f; l.CastShadows = true;
        }
        for (int i = 0; i < 120; ++i) {
            auto e = scene.CreateEntity("SoakProp" + std::to_string(i));
            e.GetComponent<Transform>()._Translation = { -12.0f + (i % 12) * 2.2f, 0.0f, 3.0f + (i / 12) * 2.2f };
            auto& mc = e.AddComponent<MeshComponent>();
            mc.PrimitiveType = (i % 2 == 0) ? 1 : 2;
            mc.Color = { 0.4f + 0.05f * (i % 10), 0.5f, 0.6f, 1.0f };
        }
        for (int i = 0; i < 72; ++i) {
            auto d = scene.CreateEntity("SoakDecal" + std::to_string(i));
            d.GetComponent<Transform>()._Translation = { -8.0f + (i % 9) * 2.0f, 0.0f, 3.0f + (i / 9) * 2.0f };
            d.AddComponent<DecalComponent>().BoxSize = { 0.8f, 0.8f, 0.8f };
        }
        auto probe = scene.CreateEntity("SoakProbe");
        probe.GetComponent<Transform>()._Translation = { 0.0f, 2.0f, 8.0f };
        auto& rp = probe.AddComponent<ReflectionProbeComponent>();
        rp.InfluenceBoxSize = { 30.0f, 20.0f, 30.0f };
        rp.NeedsCapture = true;

        std::vector<float> submitMs;
        submitMs.reserve(120);
        uint32_t maxRealFbos = 0;
        std::vector<uint8_t> px;
        Renderer3D::Statistics stats;
        for (int f = 0; f < 120; ++f) {
            const float angle = static_cast<float>(f) * 0.03f;
            renderFrame(scene, { std::sin(angle) * 4.0f, 2.5f, -3.0f }, { glm::radians(12.0f), -angle * 0.25f, 0.0f }, px, stats);
            submitMs.push_back(stats.CpuSubmitMs);
            maxRealFbos = std::max(maxRealFbos, Renderer3D::GetLastRenderGraphReport().RealGpuFramebuffers);
        }
        // Verify per-camera temporal history isolation across alternating views.
        Renderer3D::SetActiveHistoryKey(101);
        renderFrame(scene, { 0.0f, 2.5f, -3.0f }, { glm::radians(12.0f), 0.0f, 0.0f }, px, stats);
        Renderer3D::SetActiveHistoryKey(202);
        renderFrame(scene, { 3.0f, 2.5f, -3.0f }, { glm::radians(12.0f), -0.4f, 0.0f }, px, stats);
        Check(PostProcessPipeline::Get().GetTemporalHistorySlotCount() >= 2,
            "PostProcessPipeline did not isolate temporal history per camera key");
        Renderer3D::SetActiveHistoryKey(0);
        std::sort(submitMs.begin(), submitMs.end());
        const float medianSubmitMs = submitMs[submitMs.size() / 2];
        Check(maxRealFbos > 0 && maxRealFbos <= 16,
            "RenderGraph GPU pool leaked framebuffers across 120-frame soak (maxRealFbos=" + std::to_string(maxRealFbos) + ")");
        Check(medianSubmitMs < 35.0f,
            "Large-scale 120-frame soak exceeded CPU submit budget (median=" + std::to_string(medianSubmitMs) + " ms)");
        std::cout << "RoadmapV2 GPU E2E + 120-frame soak passed (medianSubmit=" << medianSubmitMs
            << " ms, maxRgPoolFbos=" << maxRealFbos << ")\n";
    }
}

static void TestRendering(const std::filesystem::path& demoPath = {}, bool primitives = false,
    const std::string& expectedBackend = {})
{
    WindowProps props("3D Regression", 128, 128);
    props.Visible = false;
    props.VSync = false;
    Application application(props, false);
    const std::string backend = Renderer::GetAPI() == RendererAPI::API::Vulkan ? "vulkan" : "opengl";
    Check(expectedBackend.empty() || backend == expectedBackend,
        "Expected backend " + expectedBackend + ", selected " + backend);
    std::cout << "Selected backend: " << backend << '\n';
    TestMeshBounds();
    TestImportedMeshCache();
    TestStationMotion();
    {
        FramebufferSpecification spec;
        spec.Width = spec.Height = 128;
        spec.Attachments = {FramebufferTextureFormat::RGBA8, FramebufferTextureFormat::RED_INTEGER, FramebufferTextureFormat::Depth};
        auto buffer = Framebuffer::Create(spec);
        buffer->Bind();
        auto scene = CreateRef<Scene>();
        auto camera = scene->CreateEntity("Camera");
        camera.AddComponent<C_Camera>()._Camera.SetPerspective(glm::radians(60.0f), 0.1f, 100.0f);
        auto cube = scene->CreateEntity("Cube");
        cube.AddComponent<MeshComponent>().PrimitiveType = 1;
        cube.GetComponent<Transform>()._Translation.z = 3;
        scene->OnViewportResize(128, 128);
        buffer->ClearAttachment(1, -1);
        scene->OnRenderRuntime();
        {
            const int picked = buffer->ReadPixel(1, 64, 64);
            const auto stats = Renderer3D::GetStatsBlocking();
            Check(picked == static_cast<int>(static_cast<uint32_t>(cube)),
                "Game view cube picking: expected " + std::to_string(static_cast<uint32_t>(cube))
                + ", got " + std::to_string(picked) + ", submitted " + std::to_string(stats.SubmittedSubmeshes)
                + ", main visible " + std::to_string(stats.MainVisibleCount));
        }
        if (backend == "opengl") {
            // Hover picking on OpenGL reads into a fenced pack buffer and is
            // consumed later; the request itself must never return the value.
            // Polls until the request with `seq` completes; earlier ones may finish first.
            auto pollPick = [&](AsyncPixelPickResult& result, uint64_t seq) {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                for (;;) {
                    AsyncPixelPickResult ready;
                    if (buffer->TryConsumePixelReadback(ready) && ready.RequestSeq >= seq) {
                        result = ready;
                        return true;
                    }
                    if (std::chrono::steady_clock::now() > deadline) return false;
                    std::this_thread::yield();
                }
            };
            Check(buffer->RequestPixelReadback(1, 64, 64, 9001, 1)
                && buffer->RequestPixelReadback(1, 10, 10, 9001, 2),
                "OpenGL async pixel readback was not available");
            AsyncPixelPickResult pick;
            const bool polled = pollPick(pick, 2);
            const int expectedCorner = buffer->ReadPixel(1, 10, 10);
            Check(polled && pick.Valid && pick.RequestSeq == 2 && pick.SceneToken == 9001
                && pick.X == 10 && pick.Y == 10 && pick.Value == expectedCorner
                && pick.ViewportWidth == 128 && pick.ViewportHeight == 128,
                "OpenGL async pick did not return the newest request with its metadata");
            Check(buffer->RequestPixelReadback(1, 64, 64, 9001, 3) && pollPick(pick, 3)
                && pick.Value == static_cast<int>(static_cast<uint32_t>(cube)),
                "OpenGL async pick returned the wrong entity");
            Check(buffer->RequestPixelReadback(1, 64, 64, 9001, 4) && buffer->Resize(96, 96),
                "OpenGL async pick resize setup failed");
            Check(!pollPick(pick, 4), "OpenGL async pick survived a framebuffer resize");
            Check(buffer->Resize(128, 128), "OpenGL framebuffer could not restore its size");
            buffer->Bind();
            buffer->ClearAttachment(1, -1);
            scene->OnRenderRuntime();
        }
        Check(cube.GetComponent<MeshComponent>().MeshAsset != nullptr, "Original scene did not resolve primitive GPU data");
        auto playCopy = Scene::Copy(scene);
        auto copiedCube = playCopy->FindEntityByUUID(cube.GetUUID());
        const auto& copiedMesh = copiedCube.GetComponent<MeshComponent>();
        Check(!copiedMesh.MeshAsset && !copiedMesh.Model && !copiedMesh.AlbedoTexture
            && static_cast<uint64_t>(copiedMesh.ResolvedHandle) == 0
            && uint64_t(copiedMesh.ResolvedAlbedoHandle) == 0 && copiedMesh.AlbedoImportRevision == ~uint64_t(0)
            && copiedMesh.ResolvedPrimitive == -1 && copiedMesh.ImportRevision == ~uint64_t(0),
            "Scene copy retained mesh runtime caches");
        playCopy->OnViewportResize(128, 128);
        buffer->ClearAttachment(1, -1);
        playCopy->OnRenderRuntime();
        Check(buffer->ReadPixel(1, 64, 64) == static_cast<int>(static_cast<uint32_t>(copiedCube)),
            "Copied scene did not rebuild and render primitive GPU data");
        playCopy.reset();
        scene->OnRenderRuntime();
        Check(buffer->ReadPixel(1, 64, 64) == static_cast<int>(static_cast<uint32_t>(cube)),
            "Destroying the play copy invalidated the original mesh");
        cube.GetComponent<MeshComponent>().Enabled = false;
        buffer->ClearAttachment(1, -1);
        scene->OnRenderRuntime();
        Check(buffer->ReadPixel(1, 64, 64) != static_cast<int>(static_cast<uint32_t>(cube)), "Disabled mesh rendered");
        cube.GetComponent<MeshComponent>().Enabled = true;
        SceneCamera ortho;
        ortho.SetOrthographic(4, 0, 10);
        buffer->ClearAttachment(1, -1);
        RenderCommand::Clear();
        Renderer2D::BeginScene(ortho, glm::mat4(1));
        Renderer2D::DrawQuad(glm::translate(glm::mat4(1), glm::vec3(0,0,2)), glm::vec4(1), 73);
        Renderer2D::EndScene();
        Check(buffer->ReadPixel(1, 64, 64) == 73, "2D camera binding broken after 3D");
        scene->OnRenderRuntime();
        Check(buffer->ReadPixel(1, 64, 64) == static_cast<int>(static_cast<uint32_t>(cube)), "3D camera binding broken after 2D");
        RenderCommand::Clear();
        Renderer2D::BeginScene(ortho, glm::mat4(1));
        Renderer2D::DrawQuad(glm::translate(glm::mat4(1), glm::vec3(0, 0, 2)), glm::vec4(0, 1, 0, 1), 74);
        Renderer2D::EndScene();
        Check(buffer->ReadPixel(1, 64, 64) == 74, "Repeated 3D pass broke the following 2D draw");
        std::vector<uint8_t> mixedPixels;
        Check(buffer->ReadColorAttachment(0, mixedPixels), "Mixed 2D/3D color readback failed");
        const size_t center = (64 * 128 + 64) * 4;
        Check(mixedPixels[center] == 0 && mixedPixels[center + 1] == 255 && mixedPixels[center + 2] == 0,
            "3D state altered the following 2D color");
        for(int type=1;type<=6;++type) {
            cube.GetComponent<MeshComponent>().PrimitiveType=type;
            cube.GetComponent<Transform>()._Rotation.x=type==6?glm::half_pi<float>():0;
            scene->OnRenderRuntime();
            Check(buffer->ReadPixel(1,64,64)==static_cast<int>(static_cast<uint32_t>(cube)),"Primitive "+std::to_string(type)+" GPU rendering/picking failed");
        }
        {
            auto hdrSpec=spec;
            hdrSpec.Attachments={FramebufferTextureFormat::RGBA16F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
            auto hdr=Framebuffer::Create(hdrSpec);
            TestOptionalHDRPasses(hdr);
            TestMaterialQueues(hdr);
            TestLightingPixels(hdr);
            buffer->Bind();
        }
        {
            // Verify 3D renders skybox by default (Scene 3D mode & Perspective Game view),
            // while 2D never renders skybox (Scene 2D mode & Orthographic Game view use clear / camera color).
            auto readCenter = [&]() -> std::array<uint8_t, 3> {
                std::vector<uint8_t> px;
                Check(buffer->ReadColorAttachment(0, px), "2D/3D sky separation readback failed");
                const size_t idx = (64 * 128 + 64) * 4;
                return { px[idx], px[idx + 1], px[idx + 2] };
            };

            Scene scene3D;
            auto cam3D = scene3D.CreateEntity("MainCamera");
            auto& c3 = cam3D.AddComponent<C_Camera>();
            c3._Camera.SetPerspective(glm::radians(45.0f), 0.1f, 100.0f);
            c3.BackgroundColor = { 0.9f, 0.1f, 0.1f, 1.0f };
            scene3D.OnViewportResize(128, 128);
            buffer->Bind();
            buffer->ClearAttachment(1, -1);
            scene3D.OnRenderRuntime();
            const auto game3D = readCenter();
            Check(!(game3D[0] > 200 && game3D[1] < 50 && game3D[2] < 50),
                "3D Perspective Game view did not render default skybox over camera background");

            SceneCamera editorPersp;
            editorPersp.SetViewportSize(128, 128);
            editorPersp.SetPerspective(glm::radians(45.0f), 0.1f, 100.0f);
            RenderCameraView editorView{ editorPersp.GetProjection(), glm::vec3(0.0f) };
            RenderCommand::SetClearColor({ 0.9f, 0.1f, 0.1f, 1.0f });
            RenderCommand::Clear();
            buffer->ClearAttachment(1, -1);
            scene3D.OnUpdateEditor({}, editorView, true, true);
            const auto scene3DPx = readCenter();
            Check(!(scene3DPx[0] > 200 && scene3DPx[1] < 50 && scene3DPx[2] < 50),
                "3D Scene view did not render default skybox");

            RenderCommand::SetClearColor({ 0.9f, 0.1f, 0.1f, 1.0f });
            RenderCommand::Clear();
            buffer->ClearAttachment(1, -1);
            scene3D.OnUpdateEditor({}, editorView, false, false);
            const auto scene2DPx = readCenter();
            Check(scene2DPx[0] > 200 && scene2DPx[1] < 50 && scene2DPx[2] < 50,
                "2D Scene view unexpectedly rendered 3D skybox");

            Scene scene2D;
            auto cam2D = scene2D.CreateEntity("MainCamera");
            auto& c2 = cam2D.AddComponent<C_Camera>();
            c2._Camera.SetOrthographic(10.0f, 0.0f, 100.0f);
            c2.BackgroundColor = { 0.1f, 0.85f, 0.2f, 1.0f };
            scene2D.CreateEntity("Env").AddComponent<Environment3D>().ShowSky = true;
            scene2D.OnViewportResize(128, 128);
            buffer->ClearAttachment(1, -1);
            scene2D.OnRenderRuntime();
            const auto game2D = readCenter();
            Check(game2D[0] < 60 && game2D[1] > 180 && game2D[2] < 80,
                "2D Orthographic Game view unexpectedly rendered 3D skybox instead of Camera BackgroundColor");
        }
        TestRiggedScene(buffer);
        TestCrossSceneReuseAndMultiPoseSkinning(buffer);
        TestDoubleSidedLighting(buffer);
        TestMaterialQueues(buffer);
        TestLightingPixels(buffer);
        TestCascadeStability();
        TestOffscreenShadow(buffer);
        TestVfxBursts(buffer);
        TestImportedLods(buffer);
        TestLargeScene(buffer);
        TestLargeSceneGpuEntry(buffer);
        TestCachedVisibilityTransitions(buffer);
        TestIncrementalRenderCache100kCameraPan(buffer);
        TestPbrCity30kGpuBatching(buffer);
        TestShadowCachingStaticAndMovingDoor(buffer);
        TestAdvancedRenderingAndPortalPipeline(buffer);
        TestGpuLightmapperComputePipeline();
        TestTextureBatches(buffer);
        TestSpatialChanges(buffer);
        {
            const auto original = ApplicationPaths::GetRuntimePackageRoot();
            ApplicationPaths::SetRuntimePackageRoot(std::filesystem::absolute("Editor/TomCatInut"));
            TestParticleEmitter(buffer);
            TestSpriteAndTileChunks(buffer);
            if (original) ApplicationPaths::SetRuntimePackageRoot(*original);
            else ApplicationPaths::ClearRuntimePackageRoot();
        }
        buffer->Unbind();
    }
    {
        FramebufferSpecification hdrSpec;
        hdrSpec.Width = hdrSpec.Height = 128;
        hdrSpec.Attachments = { FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RED_INTEGER, FramebufferTextureFormat::Depth };
        auto hdrBuffer = Framebuffer::Create(hdrSpec);
        TestLightmapAndOpenWorldGPU(hdrBuffer);
        TestRoadmapV2GpuEndToEnd(hdrBuffer);
        hdrBuffer->Unbind();
    }
    if (!demoPath.empty()) WriteDemo(demoPath, primitives);
    {
        auto directArr = Texture2DArray::Create(64, 64, 8, true);
        Check(directArr && directArr->IsLoaded() && directArr->GetWidth() == 64 && directArr->GetHeight() == 64
            && directArr->GetLayers() == 8 && directArr->GetMipLevels() == 7,
            "Texture2DArray::Create failed to allocate 64x64x8 mip chain");
        std::vector<uint8_t> tile(64 * 64 * 4, 255);
        for (uint32_t layer = 0; layer < 8; ++layer) {
            for (size_t p = 0; p < tile.size(); p += 4) {
                tile[p + 0] = static_cast<uint8_t>(20 + layer * 28);
                tile[p + 1] = static_cast<uint8_t>(220 - layer * 20);
                tile[p + 2] = static_cast<uint8_t>(80 + layer * 16);
                tile[p + 3] = 255;
            }
            directArr->SetLayerData(layer, tile.data(), static_cast<uint32_t>(tile.size()));
        }
        directArr->GenerateMips();

        auto atlas = Texture2D::Create(256, 128);
        std::vector<uint8_t> atlasPx(256 * 128 * 4, 128);
        atlas->SetData(atlasPx.data(), static_cast<uint32_t>(atlasPx.size()));
        auto fromAtlas = Texture2DArray::CreateFromAtlas(atlas, 4, 2, false);
        Check(fromAtlas && fromAtlas->IsLoaded() && fromAtlas->GetWidth() == 64 && fromAtlas->GetHeight() == 64
            && fromAtlas->GetLayers() == 8 && fromAtlas->GetMipLevels() == 7,
            "Texture2DArray::CreateFromAtlas failed to unpack 256x128 4x2 atlas");
        // Verify rejected non-divisible atlas dimensions return nullptr safely.
        Check(!Texture2DArray::CreateFromAtlas(atlas, 3, 2, false),
            "Texture2DArray::CreateFromAtlas should reject non-divisible atlas grid");
    }
    RHI::RenderDevice::Get().WaitIdle();
    Check(RHI::RenderDevice::Get().ValidationErrors() == 0, "3D rendering produced Vulkan validation errors");
}

    void TestRenderGraphCore()
    {
        // 1. Non-overlapping transient pooling: 2 same-spec intermediates -> 1 physical allocation + dead pass culling + barriers.
        {
            RenderGraph graph;
            RGResourceDesc desc{ 512, 512, FramebufferTextureFormat::RGBA16F, 1, false, "Intermediate" };
            auto hOut = graph.ImportTexture("FinalOut", nullptr, desc);
            auto hA = graph.CreateTransient("TempA", desc);
            auto hB = graph.CreateTransient("TempB", desc);
            auto hMid = graph.CreateTransient("Mid", { 512, 512, FramebufferTextureFormat::RG16F, 1, false, "Mid" });
            auto hDead = graph.CreateTransient("Dead", desc);

            std::vector<std::string> order;
            graph.AddPass("PassDead", [&](RGPassBuilder& b) {
                hDead = b.Write(hDead, RGUsage::ColorWrite);
                b.SetExecute([&](const RGPassContext&) { order.push_back("PassDead"); });
            });
            graph.AddPass("Pass1_WriteA", [&](RGPassBuilder& b) {
                hA = b.Write(hA, RGUsage::ColorWrite);
                b.SetExecute([&](const RGPassContext&) { order.push_back("Pass1"); });
            });
            graph.AddPass("Pass2_ReadA_WriteMid", [&](RGPassBuilder& b) {
                b.Read(hA, RGUsage::SampledRead);
                hMid = b.Write(hMid, RGUsage::ColorWrite);
                b.SetExecute([&](const RGPassContext&) { order.push_back("Pass2"); });
            });
            // TempA's last read is Pass2 (order index 1). TempB's first write is Pass3 (order index 2) -> non-overlapping!
            graph.AddPass("Pass3_ReadMid_WriteB", [&](RGPassBuilder& b) {
                b.Read(hMid, RGUsage::SampledRead);
                hB = b.Write(hB, RGUsage::ColorWrite);
                b.SetExecute([&](const RGPassContext&) { order.push_back("Pass3"); });
            });
            graph.AddPass("Pass4_ReadB_WriteOut", [&](RGPassBuilder& b) {
                b.Read(hB, RGUsage::SampledRead);
                b.Write(hOut, RGUsage::ColorWrite);
                b.SetExecute([&](const RGPassContext&) { order.push_back("Pass4"); });
            });

            std::string err;
            Check(graph.Compile(&err), "RenderGraph valid DAG failed to compile: " + err);
            const auto& rep = graph.GetReport();
            Check(rep.CulledPasses == 1 && rep.ExecutedPasses == 4, "Dead pass was not culled");
            Check(rep.VirtualTransients == 3 && rep.PhysicalAllocations == 2,
                "Non-overlapping TempA and TempB did not alias from 2 physical allocations down to 1");
            Check(rep.BarrierCount >= 3, "RenderGraph did not synthesize resource usage transition barriers");

            Check(graph.Execute(nullptr, false), "RenderGraph execute failed");
            Check(order.size() == 4 && order[0] == "Pass1" && order[3] == "Pass4",
                "RenderGraph execution order mismatch");
        }

        // 2. Reject uninitialized read.
        {
            RenderGraph g;
            auto hUninit = g.CreateTransient("Uninit", { 64, 64, FramebufferTextureFormat::RGBA8, 1, false, "Uninit" });
            auto hOut = g.ImportTexture("Out", nullptr, { 64, 64, FramebufferTextureFormat::RGBA8, 1, false, "Out" });
            g.AddPass("BadRead", [&](RGPassBuilder& b) {
                b.Read(hUninit, RGUsage::SampledRead);
                b.Write(hOut, RGUsage::ColorWrite);
            });
            std::string err;
            Check(!g.Compile(&err), "RenderGraph allowed reading uninitialized transient resource");
        }

        {
            RenderGraph g;
            auto old=g.ImportTexture("History",nullptr);
            auto output=g.ImportTexture("Output",nullptr);
            auto work=g.CreateTransient("Work",{32,32});
            std::string order;
            g.AddPass("Prepare",[&](RGPassBuilder& b){
                work=b.Write(work);
                b.SetExecute([&](const RGPassContext&){order+='P';});
            });
            g.AddPass("Overwrite",[&](RGPassBuilder& b){
                b.Write(old);
                b.SetExecute([&](const RGPassContext&){order+='W';});
            });
            g.AddPass("DelayedReader",[&](RGPassBuilder& b){
                b.Read(work); b.Read(old); b.Write(output);
                b.SetExecute([&](const RGPassContext&){order+='R';});
            });
            Check(g.Compile() && g.Execute(nullptr,false) && order=="PRW","GPU history overwritten before its last reader");
            g.Reset();
            work=g.CreateTransient("Empty",{32,32});
            g.AddPass("LoadEmpty",[&](RGPassBuilder& b){ b.Write(work,RGUsage::ColorWrite,RGLoadOp::Load); });
            Check(!g.Compile(),"Load of undefined contents passed");
            g.Reset();
            g.AddPass("Invalid",[&](RGPassBuilder& b){ b.Read({}); });
            Check(!g.Compile(),"Invalid graph resource silently ignored");
        }

        // 3. Reject same-pass read+write aliasing on same attachment.
        {
            RenderGraph g;
            auto hOut = g.ImportTexture("Out", nullptr, { 64, 64, FramebufferTextureFormat::RGBA8, 1, false, "Out" });
            g.AddPass("BadAlias", [&](RGPassBuilder& b) {
                b.Read(hOut, RGUsage::SampledRead);
                b.Write(hOut, RGUsage::ColorWrite);
            });
            std::string err;
            Check(!g.Compile(&err), "RenderGraph allowed simultaneous read+write on same resource");
        }

        // 4. Non-aliasing for readback/swapchain/history & redundant read->read barrier skipping.
        {
            RenderGraph g;
            RGResourceDesc baseDesc{ 128, 128, FramebufferTextureFormat::RGBA8, 1, false, "A" };
            RGResourceDesc rbDesc = baseDesc; rbDesc.IsReadback = true; rbDesc.DebugName = "Readback";
            RGResourceDesc swDesc = baseDesc; swDesc.IsSwapchain = true; swDesc.DebugName = "Swap";
            auto hOut = g.ImportTexture("Out", nullptr, baseDesc);
            auto hA = g.CreateTransient("A", baseDesc);
            auto hRB = g.CreateTransient("Readback", rbDesc);
            auto hSW = g.CreateTransient("Swap", swDesc);
            g.AddPass("WriteA", [&](RGPassBuilder& b) { hA = b.Write(hA, RGUsage::ColorWrite); });
            g.AddPass("ReadA1", [&](RGPassBuilder& b) { b.Read(hA, RGUsage::SampledRead); hRB = b.Write(hRB, RGUsage::ColorWrite); });
            g.AddPass("ReadA2", [&](RGPassBuilder& b) { b.Read(hA, RGUsage::StorageRead); b.Read(hRB, RGUsage::SampledRead); hSW = b.Write(hSW, RGUsage::ColorWrite); });
            g.AddPass("Final", [&](RGPassBuilder& b) { b.Read(hSW, RGUsage::SampledRead); b.Write(hOut, RGUsage::ColorWrite); });
            std::string err;
            Check(g.Compile(&err), "Non-alias RenderGraph compile failed: " + err);
            const auto& r = g.GetReport();
            Check(r.PhysicalAllocations == 3, "Readback/Swapchain transients must not alias with ordinary transients");
            Check(r.SkippedRedundantBarriers >= 1, "Read->Read transition should be skipped as redundant");
            Check(g.Execute(nullptr, false), "Non-alias RenderGraph execute failed");
        }
    }

    void TestAdvancedRenderingSystems()
    {
        // 1. Reflection Probes: box parallax, roughness prefilter mips, two-room doorway blend, sky fallback, SSR energy conservation.
        {
            auto makeSolidCube = [](glm::vec3 col) {
                std::array<CubemapFaceHDR, 6> faces;
                for (auto& f : faces) { f.Size = 8; f.Pixels.assign(64, col); }
                return PrefilterCubemapMips(faces, 4);
            };
            auto redCube = makeSolidCube({ 1.0f, 0.0f, 0.0f });
            auto blueCube = makeSolidCube({ 0.0f, 0.0f, 1.0f });
            Check(redCube.Mips.size() == 4, "Cubemap roughness prefilter did not build 4 mips");

            ReflectionProbeRuntime roomA;
            roomA.Id = UUID(101); roomA.WorldPosition = { -4.0f, 0.0f, 0.0f };
            roomA.InfluenceHalfExtents = { 5.0f, 4.0f, 4.0f };
            roomA.ProjectionHalfExtents = { 5.0f, 4.0f, 4.0f };
            roomA.BlendDistance = 2.0f; roomA.Priority = 1; roomA.Cubemap = &redCube;

            ReflectionProbeRuntime roomB;
            roomB.Id = UUID(102); roomB.WorldPosition = { 4.0f, 0.0f, 0.0f };
            roomB.InfluenceHalfExtents = { 5.0f, 4.0f, 4.0f };
            roomB.ProjectionHalfExtents = { 5.0f, 4.0f, 4.0f };
            roomB.BlendDistance = 2.0f; roomB.Priority = 1; roomB.Cubemap = &blueCube;

            bool usedParallax = false;
            const glm::vec3 projDir = ComputeBoxProjectedDirection({ -2.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, roomA, &usedParallax);
            Check(usedParallax && std::abs(glm::length(projDir) - 1.0f) < 1e-3f, "Box parallax direction invalid");

            // Doorway overlap at x = 0: blends both rooms, weights <= 1, sky gets remainder.
            const auto door = BlendReflectionProbes({ 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f },
                0.2f, { roomA, roomB }, { 0.0f, 1.0f, 0.0f });
            Check(door.PrimaryWeight > 0.0f && door.SecondaryWeight > 0.0f
                && (door.PrimaryWeight + door.SecondaryWeight + door.SkyWeight) <= 1.001f,
                "Doorway 2-probe blend weights invalid");
            // Outside all probes -> pure sky fallback.
            const auto outside = BlendReflectionProbes({ 50.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f },
                0.2f, { roomA, roomB }, { 0.0f, 1.0f, 0.0f });
            Check(outside.SkyWeight > 0.99f && outside.Color.g > 0.99f, "Sky fallback failed outside probes");
            // Full SSR confidence replaces probe energy without double accumulation.
            const auto ssrFull = BlendReflectionProbes({ -4.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f },
                0.05f, { roomA }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.5f, 0.0f }, 1.0f);
            Check(ssrFull.Color.r < 0.01f && std::abs(ssrFull.Color.g - 0.5f) < 0.01f,
                "SSR energy conservation failed (double accumulated)");
        }

        // 2. Point Light 6-Face Shadows + budget & cache invalidation.
        {
            PointLightShadowManager mgr;
            mgr.SetBudget(2, 256);
            std::vector<PointLightShadowCandidate> lights = {
                { UUID(1), { 0, 1, 2 }, 12.0f, 2.0f, false, false },
                { UUID(2), { 0, 1, 4 }, 10.0f, 1.5f, true, false },
                { UUID(3), { 0, 1, 30 }, 8.0f, 1.0f, false, false }
            };
            const auto f1 = mgr.SelectAndUpdate({ 0, 1, 0 }, lights);
            Check(f1.size() == 2 && mgr.GetEvictedCount() == 1 && f1[0].NeedsRedraw,
                "Point light shadow budget selection failed");
            lights[0].MovedThisFrame = false; lights[1].MovedThisFrame = false;
            const auto f2 = mgr.SelectAndUpdate({ 0, 1, 0 }, lights);
            Check(!f2[0].NeedsRedraw && !f2[1].NeedsRedraw, "Static point light shadow cache did not stay clean");
        }

        // 3. Shadowmask 4-channel overlap coloring + 5th conflicting light realtime fallback.
        {
            std::vector<MixedLightDesc> lights;
            for (uint64_t i = 1; i <= 5; ++i)
                lights.push_back({ UUID(i), { 0.0f, 0.0f, 0.0f }, 10.0f, false });
            const auto res = ShadowmaskAllocator::AllocateChannels(lights);
            Check(res.size() == 5 && res[0].Channel == 0 && res[3].Channel == 3
                && res[4].Channel == -1 && res[4].FallbackRealtime && !res[4].Diagnostic.empty(),
                "Shadowmask 5th overlapping light did not flag realtime fallback");
            const float visNear = ShadowmaskAllocator::BlendShadowmaskVisibility(0.2f, 0.9f, 5.0f, 30.0f, 5.0f);
            const float visFar = ShadowmaskAllocator::BlendShadowmaskVisibility(0.2f, 0.9f, 35.0f, 30.0f, 5.0f);
            Check(std::abs(visNear - 0.2f) < 0.01f && std::abs(visFar - 0.9f) < 0.01f,
                "Shadowmask realtime-to-baked visibility transition incorrect");
        }

        // 4. Decals: front-face hit, thin-wall backface reject, layer filter, Forward+ tile binning.
        {
            DecalInstance d;
            d.Position = { 0, 0, -5 }; d.HalfExtents = { 1, 1, 0.5f };
            d.MaxNormalAngleDeg = 60.0f; d.ReceiverLayerMask = 0x1u;
            const auto front = EvaluateDecalProjection({ 0, 0, -5 }, { 0, 0, 1 }, 0x1u, d);
            const auto back = EvaluateDecalProjection({ 0, 0, -5 }, { 0, 0, -1 }, 0x1u, d);
            const auto wrongLayer = EvaluateDecalProjection({ 0, 0, -5 }, { 0, 0, 1 }, 0x2u, d);
            Check(front.Hit && !back.Hit && !wrongLayer.Hit, "Decal projection backface/layer filtering failed");

            const glm::mat4 vp = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f)
                * glm::lookAt(glm::vec3(0, 0, 0), glm::vec3(0, 0, -1), glm::vec3(0, 1, 0));
            std::vector<DecalInstance> many(20, d);
            const auto tiles = BinDecalsToTiles(many, vp, 128, 128, 32, 4);
            Check(tiles.OverflowTileCount > 0, "Decal tile binning did not report overflow when exceeding cap");
        }

        // 5. Water surface: depth absorption, Fresnel, low-quality refraction disable.
        {
            WaterEvalInput w;
            w.CameraPos = { 0, 2, 5 }; w.WorldPos = { 0, 0, 0 };
            w.SceneDepth = 8.0f; w.WaterDepth = 2.0f; w.TimeSeconds = 1.5f;
            const auto hi = EvaluateWaterSurface(w);
            Check(hi.RefractionValid && hi.Fresnel > 0.02f && hi.Fresnel < 1.0f, "Water surface eval invalid");
            w.LowQualityDisableRefraction = true;
            const auto lo = EvaluateWaterSurface(w);
            Check(!lo.RefractionValid && lo.RefractedUV == w.ScreenUV, "Water low-quality refraction fallback failed");
        }

        // 6. Volumetric Fog Froxel Grid + temporal history invalidation.
        {
            FroxelFogGrid fog(8, 8, 16);
            Check(!fog.IsHistoryValid(), "Fresh fog grid should have invalid history");
            fog.BuildAndIntegrate(0.5f, 100.0f, { 0.7f, 0.75f, 0.8f }, 0.04f, 0.3f, 1.0f);
            Check(fog.IsHistoryValid(), "Fog history should become valid after build");
            const glm::vec4 nearFog = fog.SampleAtDepth({ 0.5f, 0.5f }, 2.0f, 0.5f, 100.0f);
            const glm::vec4 farFog = fog.SampleAtDepth({ 0.5f, 0.5f }, 80.0f, 0.5f, 100.0f);
            Check(farFog.a < nearFog.a && farFog.r > nearFog.r, "Volumetric fog transmittance did not attenuate with depth");
            fog.InvalidateHistory();
            Check(!fog.IsHistoryValid(), "Volumetric fog InvalidateHistory failed");
        }

        // 7. Separable SSS silhouette rejection & zero-thickness PBR fallback.
        {
            SubsurfaceProfile prof;
            prof.ScatterRadius = 2.0f; prof.DepthRejectThreshold = 0.1f; prof.NormalRejectCos = 0.8f;
            std::vector<SSSPixel> line = {
                { { 1.0f, 0.0f, 0.0f }, 1.0f, { 0, 0, 1 }, 1.0f },
                { { 0.0f, 0.0f, 0.0f }, 1.0f, { 0, 0, 1 }, 1.0f }, // same surface -> receives scatter
                { { 0.0f, 0.0f, 0.0f }, 5.0f, { 0, 0, 1 }, 1.0f }, // depth silhouette -> must NOT bleed!
                { { 0.2f, 0.4f, 0.6f }, 1.0f, { 0, 0, 1 }, 0.0f }  // zero thickness -> untouched PBR
            };
            const auto out = SeparableSSSFilter::FilterScanline(line, prof);
            Check(out[1].r > 0.05f, "SSS did not diffuse across continuous skin surface");
            Check(out[2].r < 1e-4f, "SSS bled across depth silhouette boundary!");
            Check(glm::length(out[3] - line[3].Diffuse) < 1e-5f, "SSS modified zero-thickness non-skin pixel");
        }
    }

    void TestOpenWorldToolchain()
    {
        // 1. Frame-rate independent foliage painting (30Hz vs 120Hz replay -> identical IDs & positions), Hole avoidance, Locked warning.
        {
            auto sampler = [](float x, float z) -> FoliageSurfaceSample {
                const bool inHole = (x >= 20.0f && x <= 28.0f && z >= 20.0f && z <= 28.0f);
                return { true, inHole, 10.0f, { 0.0f, 1.0f, 0.0f }, 0 };
            };
            FoliageBrushSettings cfg;
            cfg.PrototypeId = 1; cfg.Density = 12.0f; cfg.Radius = 15.0f; cfg.MinSpacing = 2.0f; cfg.Seed = 42;

            FoliageBrushEngine eng30;
            eng30.BeginStroke(9001);
            eng30.PaintStrokePath({ 0.0f, 24.0f }, { 50.0f, 24.0f }, cfg, sampler);
            eng30.EndStroke(false);

            // Replay same stroke split into 4 segments (120Hz cadence).
            FoliageBrushEngine eng120;
            eng120.BeginStroke(9001);
            for (int i = 0; i < 4; ++i)
                eng120.PaintStrokePath({ i * 12.5f, 24.0f }, { (i + 1) * 12.5f, 24.0f }, cfg, sampler);
            eng120.EndStroke(false);

            Check(!eng30.GetInstances().empty() && eng30.GetInstances().size() == eng120.GetInstances().size(),
                "30Hz vs 120Hz foliage brush replay produced different instance counts");
            for (size_t i = 0; i < eng30.GetInstances().size(); ++i)
            {
                const auto& a = eng30.GetInstances()[i];
                Check(!(a.LocalPosition.x >= 20.0f && a.LocalPosition.x <= 28.0f && a.LocalPosition.z >= 20.0f && a.LocalPosition.z <= 28.0f),
                    "Foliage spawned over terrain hole");
            }

            // Lock first tree, drop terrain under it -> stays locked & triggers UnsupportedWarning!
            eng30.GetInstancesMutable()[0].Locked = true;
            const float lockedY = eng30.GetInstances()[0].LocalPosition.y;
            auto droppedSampler = [](float, float) -> FoliageSurfaceSample {
                return { true, false, 4.0f, { 0.0f, 1.0f, 0.0f }, 0 };
            };
            const auto rep = eng30.ReprojectDirtyRect({ -20.0f, -20.0f }, { 80.0f, 80.0f }, droppedSampler);
            Check(rep.LockedWarnings == 1 && eng30.GetInstances()[0].LocalPosition.y == lockedY
                && eng30.GetInstances()[0].UnsupportedWarning,
                "Locked tree moved or failed to emit unsupported warning on terrain drop");

            // 2. Distant Billboard LOD bucketing + Player-Proximity TreeCollisionRing (independent of camera LOD!).
            FoliageLodSystem lodSys;
            const auto lodFrame = lodSys.EvaluateAndBucket(eng30.GetInstances(), { 200.0f, 10.0f, 24.0f });
            Check(lodFrame.BillboardCount > 0 && lodFrame.DrawCallBuckets > 0,
                "Far foliage did not transition to Billboard impostor bucket");

            TreeCollisionRing ring;
            ring.ActiveRadius = 35.0f;
            std::unordered_map<uint32_t, TreeTrunkCapsule> caps;
            caps[1] = TreeCollisionRing::AutoFitTrunkCapsule({ -2, 0, -2 }, { 2, 8, 2 });
            // Player stands right among the trees even while camera is 200m away in Billboard LOD!
            const uint32_t activeCol = ring.UpdateRing({ 25.0f, 10.0f, 24.0f }, eng30.GetInstances(), caps);
            Check(activeCol > 0 && ring.GetInstanceToSubShape().size() == activeCol,
                "Player-proximity tree collision ring was wrongly stripped by camera LOD");
        }

        // 3. WorldManifest validation, YAML round-trip & double-precision floating-origin negative/cross-zero cell math.
        {
            WorldManifest m = WorldManifest::CreateGrid("Route7x7", -3, 3, -3, 3, 256.0);
            Check(m.Cells.size() == 49 && m.Validate().Valid, "7x7 WorldManifest validation failed");
            const std::string yaml = m.SerializeToYaml();
            WorldManifest reloaded;
            std::string err;
            Check(reloaded.DeserializeFromYaml(yaml, &err) && reloaded.Cells.size() == 49,
                "WorldManifest YAML round-trip failed");
            // Duplicate cell must fail validation.
            reloaded.Cells.push_back(reloaded.Cells.front());
            Check(!reloaded.Validate().Valid, "Duplicate WorldManifest cell was not rejected");

            // Negative, cross-zero, and repeated floating-origin shift math.
            const glm::ivec2 cNeg = WorldManifest::WorldCellFromPosition({ -10.0, 0.0, -300.0 }, { 0.0, 0.0, 0.0 }, 256.0);
            const glm::ivec2 cShifted = WorldManifest::WorldCellFromPosition({ 10.0, 0.0, 10.0 }, { -2560.0, 0.0, 5120.0 }, 256.0);
            Check(cNeg == glm::ivec2(-1, -2) && cShifted == glm::ivec2(-10, 20),
                "Double-precision floating-origin WorldCellFromPosition mismatch");
        }

        // 4. Batch HLOD: exclude skinned/dynamic/transparent, single-tree incremental invalidation, zero-overlap/zero-gap swap.
        {
            std::vector<HlodSourceMeshEntry> items = {
                { UUID(1), AssetHandle(10), AssetHandle(20), glm::mat4(1.0f), { 10, 0, 10 }, { 14, 6, 14 }, 800, true, false, false, false },
                { UUID(2), AssetHandle(11), AssetHandle(20), glm::mat4(1.0f), { 300, 0, 10 }, { 304, 6, 14 }, 600, true, false, false, false },
                { UUID(3), AssetHandle(12), AssetHandle(20), glm::mat4(1.0f), { 15, 0, 15 }, { 17, 2, 17 }, 500, true, true, false, false }, // Skinned -> excluded
                { UUID(4), AssetHandle(13), AssetHandle(20), glm::mat4(1.0f), { 18, 0, 18 }, { 19, 2, 19 }, 300, true, false, false, true }  // Moving door -> excluded
            };
            BatchHlodBuildOptions opts;
            opts.CellSize = 256.0;
            const auto first = BatchHlodBuilder::Build(items, opts);
            Check(first.Succeeded && first.ClustersRebuilt == 2 && first.ExcludedEntities == 2,
                "Batch HLOD initial build / exclusion failed");

            std::unordered_map<uint64_t, HlodClusterResult> prevMap;
            for (const auto& c : first.Clusters)
                prevMap[BatchHlodBuilder::MakeClusterKey(c.CellX, c.CellZ, c.ClusterIndex)] = c;

            // Modify ONLY tree 1 in cell (0,0) -> cell (1,0) MUST be reused from cache!
            items[0].WorldTransform[3][0] = 12.0f;
            const auto inc = BatchHlodBuilder::Build(items, opts, &prevMap);
            Check(inc.Succeeded && inc.ClustersRebuilt == 1 && inc.ClustersReused == 1,
                "Incremental HLOD did not reuse unmodified cell cluster");

            // Swap invariant: never both drawn, never neither drawn when at least one is ready.
            const auto waitProxy = BatchHlodBuilder::EvaluateSwap(true, false, true);
            const auto readyProxy = BatchHlodBuilder::EvaluateSwap(true, true, true);
            const auto waitSources = BatchHlodBuilder::EvaluateSwap(false, true, false);
            Check(!waitProxy.DrawProxy && waitProxy.DrawSourceEntities
                && readyProxy.DrawProxy && !readyProxy.DrawSourceEntities
                && waitSources.DrawProxy && !waitSources.DrawSourceEntities,
                "HLOD swap violated zero-overlap / zero-gap invariant");
        }
    }

    void TestPortalPvsAndGpuLightmapper()
    {
        // 1. Portal / PVS indoor visibility: 3-room corridor with closable door, boundary union, shadow/reflection pass-through.
        {
            std::vector<PvsRoomDef> rooms = {
                { 0, { -5, 0, -5 }, {  5, 4,  5 } },
                { 1, { -5, 0, -15 }, { 5, 4, -5 } },
                { 2, { -5, 0, -25 }, { 5, 4, -15 } }
            };
            std::vector<PvsPortalDef> portals = {
                { 10, 0, 1, { 0, 1.5f, -5 }, { 0, 0, 1 }, { 1, 0, 0 }, { 0, 1, 0 }, { 1.5f, 1.5f }, true, false, false },
                { 11, 1, 2, { 0, 1.5f, -15 }, { 0, 0, 1 }, { 1, 0, 0 }, { 0, 1, 0 }, { 1.5f, 1.5f }, false, false, false } // closed door!
            };
            const auto pvs = PortalVisibilitySolver::BakeConservativePvs(rooms, portals, 4);
            Check(pvs.Valid && pvs.IsRoomPotentiallyVisible(0, 1) && pvs.IsRoomPotentiallyVisible(0, 2),
                "Offline PVS did not retain conservatively reachable rooms");

            std::vector<PvsStaticCluster> clusters = {
                { UUID(1), 0, false, false, { -1, 0.5f, -2 }, { 1, 2, -1 } },
                { UUID(2), 1, false, false, { -1, 0.5f, -10 }, { 1, 2, -9 } },
                { UUID(3), 2, false, false, { -1, 0.5f, -20 }, { 1, 2, -19 } },
                { UUID(4), 2, true,  false, { -1, 0.5f, -21 }, { 1, 2, -20 } } // dynamic -> always kept
            };
            const glm::mat4 vp = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f)
                * glm::lookAt(glm::vec3(0, 1.5f, 2), glm::vec3(0, 1.5f, -10), glm::vec3(0, 1, 0));

            // Door 11 closed -> Room 2 static cluster 3 is culled; dynamic cluster 4 passes conservatively!
            const auto closedRes = PortalVisibilitySolver::EvaluateVisibleSet(
                { 0, 1.5f, 2 }, vp, VisibilityCameraRole::MainCamera, rooms, portals, clusters, &pvs, pvs.BakeHash, true);
            Check(closedRes.VisibleClusters.count(1) == 1 && closedRes.VisibleClusters.count(2) == 1
                && closedRes.VisibleClusters.count(3) == 0 && closedRes.VisibleClusters.count(4) == 1,
                "Portal closed-door culling or dynamic conservative pass failed");

            // Open door 11 -> Room 2 static cluster 3 becomes visible immediately (zero false cull!).
            portals[1].IsOpen = true;
            const auto openRes = PortalVisibilitySolver::EvaluateVisibleSet(
                { 0, 1.5f, 2 }, vp, VisibilityCameraRole::MainCamera, rooms, portals, clusters, &pvs, pvs.BakeHash, true);
            Check(openRes.VisibleClusters.count(3) == 1, "Opened portal did not reveal Room 2 cluster");

            // ShadowCaster camera must NEVER inherit main-camera PVS culling.
            portals[1].IsOpen = false;
            const auto shadowRes = PortalVisibilitySolver::EvaluateVisibleSet(
                { 0, 1.5f, 2 }, vp, VisibilityCameraRole::ShadowCaster, rooms, portals, clusters, &pvs, pvs.BakeHash, true);
            Check(shadowRes.VisibleClusters.size() == 4 && shadowRes.UsedConservativeFallback,
                "ShadowCaster camera wrongly inherited main-camera PVS culling");
        }

        // 2. GPU Lightmapper flattened BVH + CPU parity (RMSE <= 5%, 0 NaNs) + Async job + Delivery Bundle restore.
        {
            BakeSceneSnapshot snap;
            BakeInstance quad;
            quad.EntityID = UUID(555);
            quad.Albedo = { 0.8f, 0.8f, 0.8f };
            quad.BoundsMin = { -2, 0, -2 }; quad.BoundsMax = { 2, 0, 2 };
            quad.SurfaceArea = 16.0f;
            quad.GeometryHash = 0x12345; quad.MaterialHash = 0x54321;
            quad.Vertices = {
                { { -2, 0, -2 }, { 0, 1, 0 }, { 0.05f, 0.05f } },
                { {  2, 0, -2 }, { 0, 1, 0 }, { 0.95f, 0.05f } },
                { {  2, 0,  2 }, { 0, 1, 0 }, { 0.95f, 0.95f } },
                { { -2, 0,  2 }, { 0, 1, 0 }, { 0.05f, 0.95f } }
            };
            quad.Indices = { 0, 1, 2, 0, 2, 3 };
            snap.Instances.push_back(quad);
            BakeLight sun;
            sun.EntityID = UUID(556); sun.Type = 0; sun.Direction = glm::normalize(glm::vec3(0.3f, -1.0f, 0.2f));
            sun.Color = { 1.0f, 0.96f, 0.9f }; sun.Intensity = 2.5f; sun.Hash = 0x999;
            snap.Lights.push_back(sun);

            LightmapBakeSettings cfg;
            cfg.AtlasResolution = 64; cfg.SamplesPerTexel = 8; cfg.Bounces = 1; cfg.Seed = 777;
            const auto cpuRes = LightmapBaker::Bake(snap, cfg);
            GpuLightmapperConfig gpuCfg;
            GpuBakeDiagnostics diag;
            const auto gpuRes = GpuLightmapper::Bake(snap, cfg, gpuCfg, &diag);
            Check(cpuRes.Succeeded && gpuRes.Succeeded && diag.BvhNodeCount > 0,
                "GPU/CPU lightmap bake failed");
            uint32_t validTexels = 0, nanCount = 0;
            const double rmse = GpuLightmapper::ComputeNormalizedRmse(cpuRes, gpuRes, &validTexels, &nanCount);
            Check(validTexels > 0 && nanCount == 0 && rmse <= 0.05,
                "GPU Lightmapper RMSE exceeded 5% threshold or produced NaNs");

            // Bundle save & Player delivery restore test.
            auto tmpPath = std::filesystem::temp_directory_path() / ("TomCatLM_" + std::to_string(uint64_t(UUID{})) + ".tclm");
            std::string err;
            Check(LightmapBaker::SaveLightmapBundle(tmpPath, gpuRes, err), "Lightmap bundle save failed: " + err);
            Scene restoreScene;
            auto ent = restoreScene.CreateEntityWithUUID(UUID(555), "Floor");
            ent.AddComponent<MeshComponent>();
            Check(LightmapDeliveryBundle::RestoreForScene(restoreScene, tmpPath, &err, false),
                "LightmapDeliveryBundle Player restore failed: " + err);
            Check(ent.GetComponent<MeshComponent>().ReceiveLightmap && ent.GetComponent<MeshComponent>().LightmapIndex >= 0,
                "LightmapDeliveryBundle did not apply restored lightmap mapping");
            std::error_code ec;
            std::filesystem::remove(tmpPath, ec);
        }
    }

    void TestCharacterAnimationAndShaderGraph()
    {
        // 1. IK Target Gizmo: parent inverse transform, singular-scale reject, reach clamp, undo cancel.
        {
            IkGizmoController gizmo;
            gizmo.BeginDrag({ 0.2f, 0.3f, 0.4f });
            const glm::mat4 singular(0.0f);
            const auto bad = gizmo.UpdateDrag({ 1, 1, 1 }, singular, { 0, 0, 0 }, 0.5f, 0.5f);
            Check(!bad.Valid && !bad.Diagnostic.empty(), "IK Gizmo did not reject singular parent matrix");

            const glm::mat4 rotParent = glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0, 1, 0));
            const auto clamped = gizmo.UpdateDrag({ 5.0f, 0.0f, 0.0f }, rotParent, { 0, 0, 0 }, 0.5f, 0.5f);
            Check(clamped.Valid && clamped.ClampedToReach && std::abs(glm::length(clamped.NewLocalOffset) - 0.999f) < 0.02f,
                "IK Gizmo reach clamp or parent inverse failed");
            const glm::vec3 canceled = gizmo.CancelDrag();
            Check(glm::length(canceled - glm::vec3(0.2f, 0.3f, 0.4f)) < 1e-5f, "IK Gizmo cancel did not restore original offset");
        }

        // 2. Blend Shapes / Morph Targets: vertex remap, zero-weight bypass, GPU 4-slot fast path, >4 CPU fallback, bounds update.
        {
            std::vector<Vertex> verts(3);
            verts[0].Position = { 0, 0, 0 }; verts[1].Position = { 1, 0, 0 }; verts[2].Position = { 0, 1, 0 };
            MorphTargetChunk chunk;
            chunk.BaseVertexCount = 3;
            for (int t = 0; t < 5; ++t)
            {
                MorphTargetDef d;
                d.Name = "Shape" + std::to_string(t);
                d.PositionDeltas = { { 0, 0.2f, 0 }, { 0, 0.2f, 0 }, { 0, 0.2f, 0 } };
                chunk.Targets.push_back(std::move(d));
            }
            // Remap for split vertices (4 vertices mapping back to original 0,1,2,0).
            auto remapped = chunk.RemapForVertices({ 0, 1, 2, 0 });
            Check(remapped.BaseVertexCount == 4 && remapped.Targets[0].PositionDeltas.size() == 4,
                "MorphTarget vertex split remap failed");

            std::vector<Vertex> out;
            const auto zeroRep = MorphTargetEvaluator::Evaluate(verts, chunk, { 0, 0, 0, 0, 0 }, out);
            Check(zeroRep.BypassedZeroWeight, "Zero-weight morph did not take zero-weight bypass");

            const auto gpuRep = MorphTargetEvaluator::Evaluate(verts, chunk, { 1.0f, 0.5f, 0.0f, 0.0f, 0.0f }, out);
            Check(gpuRep.UsedGpuFastPath && !gpuRep.UsedCpuFallback && std::abs(out[0].Position.y - 0.3f) < 1e-4f,
                "MorphTarget 2-active GPU fast path failed");

            const auto cpuRep = MorphTargetEvaluator::Evaluate(verts, chunk, { 1, 1, 1, 1, 1 }, out);
            Check(cpuRep.UsedCpuFallback && std::abs(out[0].Position.y - 1.0f) < 1e-4f
                && std::abs(cpuRep.DeformedBoundsMax.y - 2.0f) < 1e-4f,
                "MorphTarget >4 active CPU fallback or deformed AABB update failed");
        }

        // 3. Humanoid Avatar: auto-guess, missing required bone validation, 3-height retargeting & foot-lock slip <= 3cm.
        {
            const std::vector<std::string> bones = {
                "Hips", "Spine", "Chest", "Neck", "Head",
                "LeftUpperArm", "LeftLowerArm", "LeftHand",
                "RightUpperArm", "RightLowerArm", "RightHand",
                "LeftUpperLeg", "LeftLowerLeg", "LeftFoot",
                "RightUpperLeg", "RightLowerLeg", "RightFoot"
            };
            auto srcAvatar = HumanoidAvatarAsset::AutoGuessFromSkeleton("Medium", bones, 0.95f, 0.90f);
            auto tallAvatar = HumanoidAvatarAsset::AutoGuessFromSkeleton("Tall", bones, 1.25f, 1.20f);
            Check(srcAvatar.Validate().Valid && tallAvatar.Validate().Valid, "Humanoid auto-guess validation failed");

            auto authored = srcAvatar;
            authored.Goals[0] = {1.f,{1,1,0},{0,0,1}};
            authored.Expressions.push_back({"Smile",{{0,0},{.5f,1},{1,0}}});
            authored.Mappings[0].ReferenceLocalRotation=glm::angleAxis(.37f,glm::vec3(0,1,0));
            HumanoidAvatarAsset loaded;
            Check(loaded.DeserializeFromYaml(authored.SerializeToYaml()) && loaded.Expressions.size()==1
                && std::abs(loaded.Expressions[0].Sample(.75f)-.5f)<.001f
                && glm::dot(loaded.Mappings[0].ReferenceLocalRotation,authored.Mappings[0].ReferenceLocalRotation)>.999f,
                "Avatar expression or rest rotation round trip failed");
            SkeletonArtifact rig;
            for (const auto& name:bones) rig.Bones.emplace_back().Name=name;
            rig.Bones[1].Parent=0;
            rig.Bones[6].Parent=5;
            rig.Bones[7].Parent=6;
            loaded.Mappings[7].SourceBoneIndex=777;
            Check(BindAvatar(loaded,rig).Valid && loaded.Mappings[7].SourceBoneIndex==7,"Avatar name rebinding failed");
            PoseSolver::Pose pose(bones.size());
            pose[6].Translation=pose[7].Translation={1,0,0};
            Check(SolveAvatarGoals(loaded,rig,pose)<.001f,"Authored hand IK missed target");
            authored.Expressions[0].Keys[1].x=0;
            Check(!loaded.DeserializeFromYaml(authored.SerializeToYaml()) && loaded.Expressions.size()==1,
                "Invalid expression replaced a working avatar");

            // Missing required bone disables mapping cleanly.
            auto broken = srcAvatar;
            broken.Mappings[static_cast<size_t>(HumanoidBone::Hips)].SourceBoneIndex = -1;
            Check(!broken.Validate().Valid, "Humanoid validation did not reject missing Hips");

            HumanoidPoseFrame srcFrame;
            srcFrame.RootTranslation = { 0.0f, 0.0f, 1.0f };
            srcFrame.LeftFootPlanted = true;
            srcFrame.LeftFootWorld = { 0.0f, 0.0f, 0.02f };
            const glm::vec3 anchorFoot(0.0f, 0.0f, 0.0f);
            const auto ret = HumanoidRetargeter::RetargetFrame(srcAvatar, tallAvatar, srcFrame, &anchorFoot, nullptr);
            Check(ret.Succeeded && std::abs(ret.Pose.RootTranslation.z - (1.20f / 0.90f)) < 1e-3f
                && ret.FootSlipErrorMeters <= 0.03f,
                "Humanoid leg-length scaling or foot-lock slip <= 3cm failed");
        }

        // 4. Shader Graph: default PBR dual-backend GLSL compile, cycle rejection, sampler limit check, YAML round-trip.
        {
            auto graph = ShaderGraphAsset::CreateDefaultPbr();
            const std::string yaml = graph.SerializeToYaml();
            ShaderGraphAsset reloaded;
            std::string err;
            Check(reloaded.DeserializeFromYaml(yaml, &err) && reloaded.Nodes.size() == graph.Nodes.size(),
                "ShaderGraph YAML round-trip failed");

            const auto ok = ShaderGraphCompiler::Compile(reloaded);
            Check(ok.Succeeded && !ok.FragmentGlslOpenGL.empty() && !ok.FragmentGlslVulkan.empty()
                && ok.SamplerCount == 1 && ok.Reflection.size() == 1,
                "ShaderGraph valid PBR compile failed: " + ok.Error);

            for(auto kind:{ShaderNodeKind::Subtract,ShaderNodeKind::Minimum,ShaderNodeKind::Maximum,
                ShaderNodeKind::OneMinus,ShaderNodeKind::Saturate,ShaderNodeKind::Absolute,
                ShaderNodeKind::Dot3,ShaderNodeKind::Sine,ShaderNodeKind::Fraction})
            {
                auto extended=graph;
                ShaderGraphNode op;
                op.Id=77; op.Kind=kind;
                extended.Nodes.push_back(op);
                for(auto& edge:extended.Links) if(edge.ToNode==6 && edge.ToPort==0) edge.FromNode=77;
                extended.Links.push_back({4,0,77,0});
                ShaderGraphAsset decoded;
                Check(decoded.DeserializeFromYaml(extended.SerializeToYaml(),&err) &&
                    decoded.Nodes.back().Kind==kind && ShaderGraphCompiler::Compile(decoded).Succeeded,
                    "shader math node codec / generation failed");
            }
            auto invalid=graph;
            invalid.Links.push_back({3,0,6,4});
            Check(!ShaderGraphCompiler::Compile(invalid).Succeeded,"invalid PBR port accepted");
            invalid.Links.back()=invalid.Links.front();
            Check(!ShaderGraphCompiler::Compile(invalid).Succeeded,"duplicate input accepted");
            // Introduce cycle: Mul(4) -> AlbedoTex(2) -> Mul(4).
            std::erase_if(reloaded.Links,[](const auto& link){return link.ToNode==2 && link.ToPort==0;});
            reloaded.Links.push_back({ 4, 0, 2, 0 });
            const auto cyc = ShaderGraphCompiler::Compile(reloaded);
            Check(!cyc.Succeeded && cyc.ErrorNodeId != 0, "ShaderGraph did not reject cyclic graph");

            // Exceed 16 sampler limit.
            ShaderGraphAsset manyTex = ShaderGraphAsset::CreateDefaultPbr();
            for (uint32_t i = 0; i < ShaderGraphCompiler::MaxSamplerLimit + 1; ++i)
                manyTex.Nodes.push_back({ 100 + i, ShaderNodeKind::TextureSample, "Tex" + std::to_string(i), {}, {}, "u_T" + std::to_string(i), i });
            const auto over = ShaderGraphCompiler::Compile(manyTex);
            Check(!over.Succeeded && over.ErrorNodeId != 0, "ShaderGraph did not reject >16 texture samplers");
        }
    }

int main(int argc, char** argv)
{
    Log::Init();
    try {
        if(argc==3 && std::string_view(argv[1])=="--write-production") {
            WriteProductionScene(argv[2]);return 0;
        }
        if (argc==2 && std::string_view(argv[1])=="--station") {
            WindowProps props("Station regression",128,128);
            props.Visible=false;
            Application app(props,false);
            TestStationMotion();
            return 0;
        }
        if (argc==2 && (std::string_view(argv[1])=="--vfx" || std::string_view(argv[1])=="--vfx-bench")) {
            WindowProps props("VFX regression",128,128);
            props.Visible=false;
            Application app(props,false);
            FramebufferSpecification spec;
            spec.Width=spec.Height=128;
            spec.Attachments={FramebufferTextureFormat::RGBA8,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
            auto buffer=Framebuffer::Create(spec);
            TestVfxBursts(buffer);
            buffer->Unbind();
            if(std::string_view(argv[1])=="--vfx-bench") {
                spec.Width=1920; spec.Height=1080;
                BenchmarkVfx(Framebuffer::Create(spec));
            }
            return 0;
        }
        if (argc==2 && std::string_view(argv[1])=="--lighting") {
            WindowProps props("Light grid regression",128,128);
            props.Visible=false;
            Application app(props,false);
            for (auto format : {FramebufferTextureFormat::RGBA8,FramebufferTextureFormat::RGBA16F}) {
                FramebufferSpecification spec;
                spec.Width=spec.Height=128;
                spec.Attachments={format,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
                auto buffer=Framebuffer::Create(spec);
                TestLightingPixels(buffer);
                buffer->Unbind();
            }
            return 0;
        }
        TestFrustum();
        TestPrimitives();
        TestPersistence();
        TestModelArtifact();
        TestHDR();
        TestSamples();
        TestLightmapAndOpenWorldCPU();
        TestRenderGraphCore();
        TestAdvancedRenderingSystems();
        TestOpenWorldToolchain();
        TestPortalPvsAndGpuLightmapper();
        TestCharacterAnimationAndShaderGraph();
        bool gpu = false;
        bool primitives = false;
        std::filesystem::path demoPath;
        std::string expectedBackend;
        for (int index = 1; index < argc; ++index)
        {
            const std::string argument(argv[index]);
            if (argument == "--gpu")
                gpu = true;
            else if ((argument == "--demo" || argument == "--primitives-demo") && index + 1 < argc)
            {
                gpu = true;
                primitives = argument == "--primitives-demo";
                demoPath = argv[++index];
            }
            else if (argument == "--expect-backend" && index + 1 < argc)
            {
                expectedBackend = argv[++index];
                Check(expectedBackend == "opengl" || expectedBackend == "vulkan",
                    "--expect-backend must be opengl or vulkan");
            }
            else
                throw std::invalid_argument("Unknown or incomplete 3D regression option: " + argument);
        }
        Check(expectedBackend.empty() || gpu, "--expect-backend requires GPU rendering");
        if (gpu)
            TestRendering(demoPath, primitives, expectedBackend);
        std::cout << "Renderer3D regressions passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
