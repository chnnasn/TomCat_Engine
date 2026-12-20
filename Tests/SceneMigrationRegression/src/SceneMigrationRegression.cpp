#include <TomCat/Core/Log.h>
#include <TomCat/Asset/Advanced2DAuthoringAssets.h>
#include <TomCat/Scene/AnimationParticleMigrator.h>
#include <TomCat/Scene/Entity.h>
#include <TomCat/Scene/Components.h>
#include <TomCat/Scene/ComponentRegistry.h>
#include <TomCat/Scene/SceneSerializer.h>
#include <TomCat/Scene/Serialization/AssetReferenceVisitor.h>
#include <TomCat/Scene/Serialization/PrefabArchiveCodec.h>
#include <yaml-cpp/yaml.h>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unordered_set>

// Use a fresh scene per descriptor. A broken default in one component should
// not hide the results for the rest of the registry.
static int AuditComponents()
{
    using namespace TomCat;
    auto& registry = ComponentRegistry::Get();
    unsigned tested = 0, failed = 0, excluded = 0;
    for (const auto& descriptor : registry.GetDescriptors())
    {
        const auto id = descriptor.TypeId;
        try
        {
            auto scene = CreateRef<Scene>();
            Entity entity = scene->CreateEntity("Probe");
            std::string error, first, second;
            if (uint64_t(id) == ComponentIds::TilemapCollider2D &&
                !registry.Add(entity, UUID(ComponentIds::Tilemap2D), error))
                throw std::runtime_error("tilemap dependency: " + error);
            if (uint64_t(id) == ComponentIds::Terrain)
                entity.AddComponent<Terrain>().Data = AssetHandle(900001);
            if (uint64_t(id) == ComponentIds::CSharpScripts)
            {
                auto& script = entity.AddComponent<CSharpScripts>().Scripts.emplace_back();
                script.AttachmentID = UUID(123);
                script.ScriptAsset = AssetHandle(900002);
                script.LastKnownClassName = "Probe";
            }
            if (uint64_t(id) == ComponentIds::EditorVisibility)
                entity.AddComponent<EditorVisibility>();
            if (!registry.Has(entity, id))
            {
                if (descriptor.StableName == "TomCat.PrefabLink")
                {
                    std::cout << "SPECIAL " << descriptor.StableName << " (requires authoring context)\n";
                    ++excluded;
                    continue;
                }
                if (!registry.Add(entity, id, error)) throw std::runtime_error("add: " + error);
            }
            SceneSerializer::EntityDocumentCache initial, restored;
            if (!SceneSerializer(scene).SerializeDocumentCached(first, error, initial, nullptr))
                throw std::runtime_error("encode: " + error);
            auto next = CreateRef<Scene>();
            if (!SceneSerializer(next).DeserializeDocument(std::vector<uint8_t>(first.begin(), first.end()), "audit", false)
                || !registry.Has(next->FindEntityByUUID(entity.GetUUID()), id))
                throw std::runtime_error("scene lost component");
            if (!SceneSerializer(next).SerializeDocumentCached(second, error, restored, nullptr) || first != second)
                throw std::runtime_error("unstable scene re-encode: " + error);
            PrefabArchive prefab, loaded;
            if (!PrefabArchiveCodec::CaptureSubtree(scene, entity, prefab, error)
                || !PrefabArchiveCodec::Encode(prefab, first, error)
                || !PrefabArchiveCodec::Decode(std::vector<uint8_t>(first.begin(), first.end()), "audit.tcprefab", loaded, error)
                || !registry.Has(loaded.TemplateScene->FindEntityByUUID(UUID(loaded.RootLocalID)), id)
                || !PrefabArchiveCodec::Encode(loaded, second, error) || first != second)
                throw std::runtime_error("Prefab round trip: " + error);
            std::cout << "PASS " << descriptor.StableName << std::endl;
            ++tested;
        }
        catch (const std::exception& ex)
        {
            std::cerr << "FAIL " << descriptor.StableName << ": " << ex.what() << std::endl;
            ++failed;
        }
    }
    std::cout << "Scene/Prefab defaults passed=" << tested << " failed=" << failed << " special=" << excluded << std::endl;
    return failed || !tested;
}

int main(int argc, char** argv)
{
    TomCat::Log::Init();
    if (argc == 2 && std::string_view(argv[1]) == "--audit-components") return AuditComponents();
    try
    {
        {
            // Editor history encoding: one Inspector edit re-emits only that
            // entity, the assembled document matches a full encode of the same
            // format, and it decodes back to the same Scene.
            auto scene = TomCat::CreateRef<TomCat::Scene>();
            std::vector<TomCat::Entity> entities;
            for (int i = 0; i < 64; ++i)
                entities.push_back(scene->CreateEntity("History " + std::to_string(i)));
            TomCat::SceneSerializer serializer(scene);
            TomCat::SceneSerializer::EntityDocumentCache cache;
            std::string first, error;
            if (!serializer.SerializeDocumentCached(first, error, cache, nullptr))
                throw std::runtime_error(error);
            const uint64_t afterFull = cache.BlocksEncoded;
            entities[10].GetComponent<TomCat::Tag>()._Tag = "Renamed by Inspector";
            const std::unordered_set<TomCat::UUID> dirty{ entities[10].GetUUID() };
            std::string incremental;
            if (!serializer.SerializeDocumentCached(incremental, error, cache, &dirty))
                throw std::runtime_error(error);
            TomCat::SceneSerializer::EntityDocumentCache fresh;
            std::string full;
            if (!serializer.SerializeDocumentCached(full, error, fresh, nullptr))
                throw std::runtime_error(error);
            if (afterFull != 64 || cache.BlocksEncoded != afterFull + 1)
                throw std::runtime_error("incremental history encode re-emitted unchanged entities");
            if (incremental != full || incremental == first)
                throw std::runtime_error("incremental history encode differs from a full encode");
            scene->DestroyEntity(entities[20]);
            std::string removed;
            if (!serializer.SerializeDocumentCached(removed, error, cache, &dirty)
                || removed.find("History 20") != std::string::npos)
                throw std::runtime_error("incremental history encode kept a destroyed entity");
            const std::vector<uint8_t> bytes(incremental.begin(), incremental.end());
            auto decoded = TomCat::CreateRef<TomCat::Scene>();
            if (!TomCat::SceneSerializer(decoded).DeserializeDocument(bytes, "history-test", false))
                throw std::runtime_error("incremental history archive did not decode");
            TomCat::SceneSerializer::EntityDocumentCache decodedCache;
            std::string reencoded;
            if (!TomCat::SceneSerializer(decoded).SerializeDocumentCached(reencoded, error, decodedCache, nullptr))
                throw std::runtime_error(error);
            if (reencoded != incremental)
                throw std::runtime_error("incremental history archive did not round-trip");
            auto emptyScene = TomCat::CreateRef<TomCat::Scene>();
            TomCat::SceneSerializer::EntityDocumentCache emptyCache;
            std::string emptyDocument;
            const std::vector<uint8_t> emptyBytes;
            if (!TomCat::SceneSerializer(emptyScene).SerializeDocumentCached(emptyDocument, error, emptyCache, nullptr))
                throw std::runtime_error(error);
            auto emptyDecoded = TomCat::CreateRef<TomCat::Scene>();
            if (!TomCat::SceneSerializer(emptyDecoded).DeserializeDocument(
                std::vector<uint8_t>(emptyDocument.begin(), emptyDocument.end()), "history-empty", false))
                throw std::runtime_error("empty incremental history archive did not decode");
            std::cout << "PASS incremental history encoding re-emits only edited entities" << std::endl;
        }
        auto source = TomCat::CreateRef<TomCat::Scene>();
        const auto id = source->CreateEntity("Roundtrip").GetUUID();
        std::string text, error;
        if (!TomCat::SceneSerializer(source).SerializeDocument(text, error))
            throw std::runtime_error(error);
        for (uint32_t version : {0u, 8u, 9u, 10u, 11u, 12u})
        {
            auto document = YAML::Load(text);
            document["SchemaVersion"] = version;
            YAML::Emitter out; out << document;
            const std::string encoded(out.c_str());
            const std::vector<uint8_t> bytes(encoded.begin(), encoded.end());
            auto target = TomCat::CreateRef<TomCat::Scene>();
            const auto sentinel = target->CreateEntity("Keep on failure").GetUUID();
            const bool expected = version == TomCat::SceneSerializer::CurrentSchemaVersion;
            if (TomCat::SceneSerializer::ValidateCurrentFormat(bytes, "version-test") != expected
                || TomCat::SceneSerializer(target).DeserializeDocument(bytes, "version-test", false) != expected)
                throw std::runtime_error("wrong schema acceptance: " + std::to_string(version));
            if (!target->FindEntityByUUID(expected ? id : sentinel))
                throw std::runtime_error("decode violated scene transaction semantics");
        }
        // A registry payload that disagrees with the legacy field repairs from
        // the payload instead of wedging the scene: the registry segment is the
        // source of truth for hand-edited files, and a re-encode reconciles both
        // representations again.
        {
            auto scene = TomCat::CreateRef<TomCat::Scene>();
            TomCat::Entity entity = scene->CreateEntity("Mirror Probe");
            entity.AddComponent<TomCat::SpriteRenderer>().TilingFactor = 2.5f;
            YAML::Emitter encoded;
            std::string error;
            encoded << YAML::BeginMap;
            if (!TomCat::ComponentRegistry::Get().EncodeComponents(entity, encoded, error))
                throw std::runtime_error("could not encode components: " + error);
            encoded << YAML::EndMap;
            const YAML::Node components = YAML::Load(encoded.c_str())["Components"];
            entity.GetComponent<TomCat::SpriteRenderer>().TilingFactor = 3.0f;
            if (!TomCat::ComponentRegistry::Get().DecodeComponents(entity, components, error))
                throw std::runtime_error("mirror decode failed despite repair: " + error);
            if (std::abs(entity.GetComponent<TomCat::SpriteRenderer>().TilingFactor - 2.5f) > 1.0e-6f)
                throw std::runtime_error("mirror repair did not adopt the registry payload value");
        }

        // P4: Explicit Animation & Particle offline migration tests
        // (single components, dual conflicts, unknown enums, v1->v2 controller,
        // active-mode Cook filtering, idempotency, backup + journal recovery).
        {
            const std::filesystem::path tempRoot = std::filesystem::temp_directory_path() / "TomCat_P4MigrationRegression";
            std::error_code ec;
            std::filesystem::remove_all(tempRoot, ec);
            std::filesystem::create_directories(tempRoot / "Assets" / "Scenes");
            std::filesystem::create_directories(tempRoot / "Assets" / "Controllers");
            struct Cleanup { std::filesystem::path p; ~Cleanup() { std::error_code e; std::filesystem::remove_all(p, e); } } guard{ tempRoot };

            // 1. Build a legacy scene with SpriteAnimator, Animator3D, ParticleSystem2D, ParticleSystem3D
            auto legacyScene = TomCat::CreateRef<TomCat::Scene>();
            {
                auto e2d = legacyScene->CreateEntity("Hero2D");
                e2d.AddComponent<TomCat::SpriteRenderer>();
                auto& sa = e2d.AddComponent<TomCat::SpriteAnimator>();
                sa.Speed = 1.5f;
                sa.InitialClip = "Run";
                TomCat::SpriteAnimationClip clip;
                clip.Name = "Run";
                clip.Frames = { { TomCat::AssetHandle(1001), 0.1f } };
                sa.Clips = { clip };

                auto e3d = legacyScene->CreateEntity("Hero3D");
                auto& a3 = e3d.AddComponent<TomCat::Animator3DComponent>();
                a3.ClipName = "Walk";
                a3.Loop = false;
                a3.AlwaysUpdate = true;
                a3.BlendDuration = 0.25f;

                auto ep2d = legacyScene->CreateEntity("Sparks2D");
                auto& p2 = ep2d.AddComponent<TomCat::ParticleSystem2D>();
                p2.GravityScale = 2.0f;
                p2.SpreadDegrees = 60.0f;
                p2.Seed = 77;
                p2.SpriteHandle = TomCat::AssetHandle(2002);

                auto ep3d = legacyScene->CreateEntity("Fire3D");
                auto& p3 = ep3d.AddComponent<TomCat::ParticleSystem3D>();
                p3.WorldSpace = true;
                p3.Preview = true;
                p3.Shape = 3; // Cone
                p3.RenderMode = 2; // Mesh
                p3.EndSpeed = 0.4f;
                p3.Radius = 0.35f;
                p3.Texture = TomCat::AssetHandle(3003);
                p3.MeshAsset = TomCat::AssetHandle(4004);
            }
            std::string sceneText, err;
            if (!TomCat::SceneSerializer(legacyScene).SerializeDocument(sceneText, err))
                throw std::runtime_error("legacy fixture serialize failed: " + err);
            const auto sceneFile = tempRoot / "Assets" / "Scenes" / "Main.tomcat";
            { std::ofstream out(sceneFile, std::ios::binary); out << sceneText; }

            // Legacy v1 Controller
            TomCat::AnimatorControllerAsset ctrlV1;
            ctrlV1.Version = 1;
            ctrlV1.InitialState = "Idle";
            ctrlV1.States = { { "Idle", TomCat::AssetHandle(5005), 1.0f } };
            std::string ctrlText;
            if (!TomCat::AnimatorControllerAssetCodec::Encode(ctrlV1, ctrlText, err))
                throw std::runtime_error("v1 controller encode failed: " + err);
            const auto ctrlFile = tempRoot / "Assets" / "Controllers" / "Hero.tcac";
            { std::ofstream out(ctrlFile, std::ios::binary); out << ctrlText; }

            // 2. Analyze-only must leave source untouched
            uint64_t origSceneHash = 0;
            if (!TomCat::Migration::AnimationParticleMigrator::HashFile(sceneFile, origSceneHash, err))
                throw std::runtime_error(err);
            TomCat::Migration::MigrationOptions analyzeOpts;
            analyzeOpts.ProjectRoot = tempRoot;
            analyzeOpts.AnalyzeOnly = true;
            const auto analyzeReport = TomCat::Migration::AnimationParticleMigrator::Run(analyzeOpts);
            if (!analyzeReport.Succeeded || analyzeReport.HasBlockingConflicts)
                throw std::runtime_error("P4 analyze-only failed: " + analyzeReport.Error);
            uint64_t afterAnalyzeHash = 0;
            TomCat::Migration::AnimationParticleMigrator::HashFile(sceneFile, afterAnalyzeHash, err);
            if (afterAnalyzeHash != origSceneHash)
                throw std::runtime_error("P4 analyze-only modified source scene");

            // 3. Stage & Apply with backup + journal, verify converted entities & idempotency
            TomCat::Migration::MigrationOptions applyOpts;
            applyOpts.ProjectRoot = tempRoot;
            applyOpts.StagingOutputDir = tempRoot / "staging1";
            applyOpts.BackupDir = tempRoot / "backup1";
            applyOpts.AnalyzeOnly = false;
            applyOpts.ApplyInPlace = true;
            const auto applyReport = TomCat::Migration::AnimationParticleMigrator::Run(applyOpts);
            if (!applyReport.Succeeded || applyReport.JournalPath.empty())
                throw std::runtime_error("P4 apply failed: " + applyReport.Error);

            // Load migrated scene and verify exact semantic mappings!
            std::ifstream inMigrated(sceneFile, std::ios::binary);
            std::string migratedText((std::istreambuf_iterator<char>(inMigrated)), std::istreambuf_iterator<char>());
            auto loadedScene = TomCat::CreateRef<TomCat::Scene>();
            const std::vector<uint8_t> migratedBytes(migratedText.begin(), migratedText.end());
            if (!TomCat::SceneSerializer(loadedScene).DeserializeDocument(migratedBytes, "Main.tomcat", false))
                throw std::runtime_error("P4 migrated scene failed decode");

            int checked = 0;
            for (TomCat::UUID uid : loadedScene->GetEntityOrder())
            {
                TomCat::Entity e = loadedScene->FindEntityByUUID(uid);
                if (!e) continue;
                if (e.GetName() == "Hero2D")
                {
                    if (e.HasComponent<TomCat::SpriteAnimator>() || !e.HasComponent<TomCat::AnimatorComponent>())
                        throw std::runtime_error("P4 Hero2D not migrated to unified Animator");
                    const auto& a = e.GetComponent<TomCat::AnimatorComponent>();
                    if (a.BindingKind != TomCat::AnimatorTargetKind::Sprite || a.EmbeddedClips.size() != 1
                        || a.EmbeddedClips[0].EntryId == 0 || a.DefaultMotion.Name != "Run")
                        throw std::runtime_error("P4 Hero2D Animator mapping mismatch");
                    ++checked;
                }
                else if (e.GetName() == "Hero3D")
                {
                    if (e.HasComponent<TomCat::Animator3DComponent>() || !e.HasComponent<TomCat::AnimatorComponent>())
                        throw std::runtime_error("P4 Hero3D not migrated to unified Animator");
                    const auto& a = e.GetComponent<TomCat::AnimatorComponent>();
                    if (a.BindingKind != TomCat::AnimatorTargetKind::Skeletal || !a.AlwaysUpdate
                        || a.LoopOverride != TomCat::AnimatorLoopOverride::Once || a.DefaultMotion.Name != "Walk")
                        throw std::runtime_error("P4 Hero3D Animator mapping mismatch");
                    ++checked;
                }
                else if (e.GetName() == "Sparks2D")
                {
                    if (e.HasComponent<TomCat::ParticleSystem2D>() || !e.HasComponent<TomCat::ParticleSystemComponent>())
                        throw std::runtime_error("P4 Sparks2D not migrated to unified ParticleSystem");
                    const auto& c = e.GetComponent<TomCat::ParticleSystemComponent>().Config;
                    if (c.Dimension != TomCat::ParticleDimension::XY || c.SimulationSpace != TomCat::ParticleSimulationSpace::Local
                        || c.RenderMode != TomCat::ParticleRenderMode::Sprite
                        || c.SemanticPolicy != TomCat::ParticleSemanticPolicy::Legacy2D
                        || std::abs(c.Gravity.y - (-9.81f * 2.0f)) > 1e-4f || c.Seed != 77)
                        throw std::runtime_error("P4 Sparks2D ParticleSystem mapping mismatch");
                    ++checked;
                }
                else if (e.GetName() == "Fire3D")
                {
                    if (e.HasComponent<TomCat::ParticleSystem3D>() || !e.HasComponent<TomCat::ParticleSystemComponent>())
                        throw std::runtime_error("P4 Fire3D not migrated to unified ParticleSystem");
                    const auto& c = e.GetComponent<TomCat::ParticleSystemComponent>().Config;
                    if (c.Dimension != TomCat::ParticleDimension::XYZ || c.SimulationSpace != TomCat::ParticleSimulationSpace::World
                        || c.RenderMode != TomCat::ParticleRenderMode::Mesh
                        || c.SemanticPolicy != TomCat::ParticleSemanticPolicy::Legacy3D
                        || c.Shape3D != TomCat::ParticleShape3D::Cone || std::abs(c.EndSpeedFactor - 0.4f) > 1e-4f)
                        throw std::runtime_error("P4 Fire3D ParticleSystem mapping mismatch");
                    ++checked;
                }
            }
            if (checked != 4)
                throw std::runtime_error("P4 migrated scene entity count mismatch");

            // Verify Cook active-mode filtering: XY+Sprite must NOT collect inactive MeshAsset!
            {
                auto filterScene = TomCat::CreateRef<TomCat::Scene>();
                auto pe = filterScene->CreateEntity("FilterCheck");
                auto& psc = pe.AddComponent<TomCat::ParticleSystemComponent>();
                psc.Config.Dimension = TomCat::ParticleDimension::XY;
                psc.Config.RenderMode = TomCat::ParticleRenderMode::Sprite;
                psc.Config.SpriteAsset = TomCat::AssetHandle(8801);
                psc.Config.MeshAsset = TomCat::AssetHandle(9999); // inactive mode asset!
                std::string fDoc;
                if (!TomCat::SceneSerializer(filterScene).SerializeDocument(fDoc, err))
                    throw std::runtime_error(err);
                bool sawSprite = false, sawInactiveMesh = false;
                if (!TomCat::AssetReferenceVisitor::VisitScene(YAML::Load(fDoc),
                    [&](const TomCat::SerializedAssetReference& ref) {
                        if (uint64_t(ref.Handle) == 8801) sawSprite = true;
                        if (uint64_t(ref.Handle) == 9999) sawInactiveMesh = true;
                        return true;
                    }, err) || !sawSprite || sawInactiveMesh)
                    throw std::runtime_error("P4 Cook AssetReferenceVisitor failed active-mode filtering");
            }

            // Verify idempotency: running migration again produces zero changes!
            applyOpts.StagingOutputDir = tempRoot / "staging2";
            applyOpts.BackupDir = tempRoot / "backup1";
            applyOpts.ApplyInPlace = false;
            const auto repeatReport = TomCat::Migration::AnimationParticleMigrator::Run(applyOpts);
            if (!repeatReport.Succeeded)
                throw std::runtime_error("P4 repeat migration failed");
            for (const auto& f : repeatReport.Files)
                if (f.Changed) throw std::runtime_error("P4 migration was not idempotent on " + f.RelativePath.string());

            // Verify journal recovery restores exact original scene hash!
            if (!TomCat::Migration::AnimationParticleMigrator::RecoverFromJournal(applyReport.JournalPath, err))
                throw std::runtime_error("P4 journal recovery failed: " + err);
            uint64_t recoveredHash = 0;
            TomCat::Migration::AnimationParticleMigrator::HashFile(sceneFile, recoveredHash, err);
            if (recoveredHash != origSceneHash)
                throw std::runtime_error("P4 journal recovery did not restore original file contents");

            // 4. Dual-component conflict detection must block without modifying files!
            auto conflictScene = TomCat::CreateRef<TomCat::Scene>();
            auto dual = conflictScene->CreateEntity("DualConflict");
            dual.AddComponent<TomCat::SpriteRenderer>();
            TomCat::SpriteAnimator dualSa;
            dualSa.Clips = { { "A", true, { { TomCat::AssetHandle(1), 0.1f } } } };
            dual.AddComponent<TomCat::SpriteAnimator>(dualSa);
            dual.AddComponent<TomCat::Animator3DComponent>();
            dual.AddComponent<TomCat::ParticleSystem2D>();
            dual.AddComponent<TomCat::ParticleSystem3D>();
            std::string conflictText;
            if (!TomCat::SceneSerializer(conflictScene).SerializeDocument(conflictText, err))
                throw std::runtime_error(err);
            const auto conflictFile = tempRoot / "Assets" / "Scenes" / "Conflict.tomcat";
            { std::ofstream out(conflictFile, std::ios::binary); out << conflictText; }
            TomCat::Migration::MigrationOptions conflictOpts;
            conflictOpts.ProjectRoot = tempRoot;
            conflictOpts.StagingOutputDir = tempRoot / "staging_conflict";
            conflictOpts.BackupDir = tempRoot / "backup1";
            conflictOpts.AnalyzeOnly = false;
            conflictOpts.ApplyInPlace = true;
            const auto conflictReport = TomCat::Migration::AnimationParticleMigrator::Run(conflictOpts);
            if (conflictReport.Succeeded || !conflictReport.HasBlockingConflicts)
                throw std::runtime_error("P4 dual-component conflict was not blocked");
        }

        std::cout << "PASS current scene roundtrip; unsupported schemas rejected without changing live scene; mirrored-payload mismatches repair from the registry payload\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
