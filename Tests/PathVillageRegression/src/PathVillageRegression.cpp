#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Core/Log.h"
#include "TomCat/Core/RuntimeBatchBuffer.h"
#include "TomCat/Editor/AssetReferenceIndex.h"
#include "TomCat/Editor/EditorAlignmentTools.h"
#include "TomCat/Editor/EditorCommandPalette.h"
#include "TomCat/Editor/EditorShortcutRouter.h"
#include "TomCat/Editor/ImportPresetRules.h"
#include "TomCat/Editor/PrefabAuthoringTools.h"
#include "TomCat/Editor/ScriptableObjectDraft.h"
#include "TomCat/Project/Project.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Runtime/UIMapSystem.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/SceneInstanceManager.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"
#include "TomCat/Scene/SplinePath.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

using namespace TomCat;

namespace {

	void Require(bool condition, const std::string& message)
	{
		if (!condition)
		{
			std::cerr << "[FAIL] " << message << std::endl;
			throw std::runtime_error(message);
		}
	}

	void RequireNear(float actual, float expected, float eps, const std::string& label)
	{
		if (std::abs(actual - expected) > eps)
		{
			std::cerr << "[FAIL] " << label << ": expected " << expected << ", got " << actual << std::endl;
			throw std::runtime_error(label);
		}
	}

	void TestE9ShortcutRouter()
	{
		EditorShortcutContext ctx{};
		ctx.KeyCode = Key::K;
		ctx.Modifiers.Control = true;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::OpenCommandPalette, "Ctrl+K must open command palette");

		ctx = {};
		ctx.KeyCode = Key::F5;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::PlayProject, "F5 must trigger PlayProject");

		ctx.KeyCode = Key::F6;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::PlayIsolatedDocument, "F6 must trigger PlayIsolatedDocument");

		// Text input & camera navigation must suppress scene shortcuts
		ctx = {};
		ctx.KeyCode = Key::H;
		ctx.EntityContextFocused = true;
		ctx.HasSelection = true;
		ctx.EditingScene = true;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::ToggleHideSelection, "H must toggle hide");
		ctx.WantsTextInput = true;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::None, "WantsTextInput must suppress H");
		ctx.WantsTextInput = false;
		ctx.ViewportCameraNavigation = true;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::None, "Camera navigation must suppress H");

		// Shift+H, Slash, End, Key2 preserved
		ctx = {};
		ctx.EntityContextFocused = true;
		ctx.SceneFocused = true;
		ctx.HasSelection = true;
		ctx.EditingScene = true;
		ctx.KeyCode = Key::H;
		ctx.Modifiers.Shift = true;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::UnhideAll, "Shift+H must unhide all");

		ctx.Modifiers = {};
		ctx.KeyCode = Key::Slash;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::ToggleIsolateSelection, "Slash must toggle isolate");

		ctx.KeyCode = Key::End;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::DropSelectionToGround, "End must drop to ground");

		ctx.KeyCode = Key::Key2;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::ToggleScene2D, "Key2 must remain ToggleScene2D");

		ctx.KeyCode = Key::Space;
		ctx.Modifiers.Shift = true;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::MaximizeFocusedPanel, "Shift+Space must maximize panel");

		ctx.KeyCode = Key::F;
		ctx.Modifiers.Control = true;
		ctx.Modifiers.Shift = true;
		Require(ResolveEditorShortcut(ctx) == EditorShortcutAction::AlignCameraToView, "Ctrl+Shift+F must align camera");

		std::cout << "[PASS] E9 EditorShortcutRouter (Ctrl+K, F5/F6, H/Shift+H, /, End, Shift+Space, Ctrl+Shift+F, IME/nav guards)" << std::endl;
	}

	void TestE1CommandPalette()
	{
		Ref<Scene> scene = CreateRef<Scene>();
		Entity roomA = scene->CreateEntity("RoomA");
		Entity doorA = scene->CreateEntity("Door");
		scene->SetParent(doorA, roomA);

		Entity roomB = scene->CreateEntity("RoomB");
		Entity doorB = scene->CreateEntity("Door");
		scene->SetParent(doorB, roomB);

		Entity player = scene->CreateEntity("Hero");
		player.AddComponent<EntityMetadata>().GameplayTag = "Player";
		Entity cam = scene->CreateEntity("MainCam");
		cam.AddComponent<C_Camera>().Primary = true;

		EditorCommandPalette palette;
		bool buildAllowed = false;
		bool buildExecuted = false;
		palette.RegisterCommand({
			"build.player", "Build Player", "Build", "",
			[&](std::string& reason) {
				if (!buildAllowed) { reason = "Blocked while running"; return false; }
				return true;
			},
			[&]() { buildExecuted = true; }
		});

		CommandPaletteQueryContext ctx;
		ctx.ActiveScene = scene.get();

		// Duplicate entity disambiguation by full hierarchy path
		const auto doorResults = palette.Query("RoomB/Door", ctx);
		Require(!doorResults.empty() && doorResults.front().EntityId == doorB.GetUUID(),
			"Command palette must disambiguate duplicate Door names by hierarchy path");

		// Component filter t:Camera
		const auto camResults = palette.Query("t:Camera", ctx);
		Require(camResults.size() == 1 && camResults.front().EntityId == cam.GetUUID(),
			"t:Camera must locate Camera entity");

		// Tag filter tag:Player
		const auto tagResults = palette.Query("tag:Player", ctx);
		Require(tagResults.size() == 1 && tagResults.front().EntityId == player.GetUUID(),
			"tag:Player must locate Player entity");

		// Command prefix >build and re-validation on execute
		const auto cmdResults = palette.Query(">build", ctx);
		Require(cmdResults.size() == 1 && !cmdResults.front().Executable,
			">build must report command unavailable when context denies");
		std::string err;
		Require(!palette.ExecuteCommand("build.player", err) && !buildExecuted && !err.empty(),
			"ExecuteCommand must re-validate context before execution");
		buildAllowed = true;
		Require(palette.ExecuteCommand("build.player", err) && buildExecuted,
			"ExecuteCommand must succeed once context allows");

		std::cout << "[PASS] E1 EditorCommandPalette (path disambiguation, t:, tag:, >cmd, context re-validation)" << std::endl;
	}

	void TestE8AlignmentAndGroundDrop()
	{
		Ref<Scene> scene = CreateRef<Scene>();
		Entity parent = scene->CreateEntity("Parent");
		Entity child = scene->CreateEntity("Child");
		scene->SetParent(child, parent);
		scene->SetWorldTransform(parent, { 0.0f, 5.0f, 0.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
		scene->SetWorldTransform(child, { 1.0f, 5.0f, 0.0f }, glm::vec3(0.0f), glm::vec3(1.0f));

		// Parent/child deduplication
		const std::vector<UUID> parentChildSel{ parent.GetUUID(), child.GetUUID() };
		const auto dedup = EditorAlignmentTools::FilterTopLevelSelection(*scene, parentChildSel);
		Require(dedup.size() == 1 && dedup.front() == parent.GetUUID(),
			"FilterTopLevelSelection must strip child when parent is also selected");

		// Equal-centers distribution along X
		Entity lamp0 = scene->CreateEntity("Lamp0");
		Entity lamp1 = scene->CreateEntity("Lamp1");
		Entity lamp2 = scene->CreateEntity("Lamp2");
		scene->SetWorldTransform(lamp0, { 0.0f, 4.0f, 0.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
		scene->SetWorldTransform(lamp1, { 2.0f, 4.0f, 0.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
		scene->SetWorldTransform(lamp2, { 10.0f, 4.0f, 0.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
		const std::vector<UUID> lampSel{ lamp0.GetUUID(), lamp1.GetUUID(), lamp2.GetUUID() };
		const size_t movedDist = EditorAlignmentTools::DistributeEntities(*scene,
			lampSel, AlignAxis::X, DistributeMode::EqualCenters);
		Require(movedDist == 1, "Middle lamp must move during EqualCenters distribute");
		RequireNear(lamp1.GetComponent<Transform>()._Translation.x, 5.0f, 1e-4f, "Middle lamp X");

		// Drop to ground: floor under lamps 0..2, void under floatingLamp
		Entity floor = scene->CreateEntity("Floor");
		floor.AddComponent<BoxCollider3D>().Size = { 12.0f, 0.5f, 4.0f };
		scene->SetWorldTransform(floor, { 5.0f, -0.5f, 0.0f }, glm::vec3(0.0f), glm::vec3(1.0f)); // top surface y = 0.0

		lamp0.AddComponent<BoxCollider3D>().Size = { 0.5f, 0.5f, 0.5f }; // bottom at y - 0.5
		Entity overVoid = scene->CreateEntity("OverVoid");
		overVoid.AddComponent<BoxCollider3D>().Size = { 0.5f, 0.5f, 0.5f };
		scene->SetWorldTransform(overVoid, { 500.0f, 12.0f, 0.0f }, glm::vec3(0.0f), glm::vec3(1.0f));

		const std::vector<UUID> dropSel{ lamp0.GetUUID(), overVoid.GetUUID() };
		const GroundDropResult drop = EditorAlignmentTools::DropEntitiesToGround(*scene, dropSel);
		Require(drop.MovedCount == 1 && drop.UnchangedNoSurfaceCount == 1,
			"DropEntitiesToGround must drop hit object and leave over-void object untouched");
		RequireNear(lamp0.GetComponent<Transform>()._Translation.y, 0.5f, 1e-4f, "Lamp bottom sits flush on y=0");
		RequireNear(overVoid.GetComponent<Transform>()._Translation.y, 12.0f, 1e-4f, "Over-void Y unchanged");

		// Canvas UI RectTransform alignment
		Entity uiA = scene->CreateEntity("UiA");
		uiA.AddComponent<RectTransform>().AnchoredPosition = { 10.0f, 20.0f };
		Entity uiB = scene->CreateEntity("UiB");
		uiB.AddComponent<RectTransform>().AnchoredPosition = { 80.0f, 50.0f };
		const std::vector<UUID> uiSel{ uiA.GetUUID(), uiB.GetUUID() };
		const size_t uiMoved = EditorAlignmentTools::AlignEntities(*scene,
			uiSel, uiA.GetUUID(), AlignAxis::Y, AlignEdge::Center,
			AlignReferenceMode::PrimarySelection, false);
		Require(uiMoved == 1, "UI align must move secondary RectTransform");
		RequireNear(uiB.GetComponent<RectTransform>().AnchoredPosition.y, 20.0f, 1e-4f, "UI Y aligned to primary");

		std::cout << "[PASS] E8 EditorAlignmentTools (parent/child dedup, distribute, ground drop, Canvas RectTransform align)" << std::endl;
	}

	void TestE7ImportPresetRules()
	{
		const ImportPresetRuleSet rules = ImportPresetRuleSet::CreateDefaultTextureRules();

		// UI icon -> mipmaps false, Clamp
		const auto uiEval = rules.Evaluate("Textures/UI/Door_Icon.png", AssetType::Texture2D, {});
		Require(uiEval.Changed, "UI texture must trigger rule change");
		Require(uiEval.EffectiveSettings.at("generateMipmaps") == "false", "UI mipmaps must be false");
		Require(uiEval.EffectiveSettings.at("wrapU") == "Clamp", "UI wrapU must be Clamp");

		// Idempotent re-application -> Changed == false (zero redundant reimport)
		const auto uiSecond = rules.Evaluate("Textures/UI/Door_Icon.png", AssetType::Texture2D, uiEval.EffectiveSettings);
		Require(!uiSecond.Changed, "Re-applying identical preset must report Changed=false");

		// Pixel art -> Nearest filter
		const auto pxEval = rules.Evaluate("Sprites/PixelArt/Hero_Pixel.png", AssetType::Texture2D, {});
		Require(pxEval.EffectiveSettings.at("filterMode") == "Nearest", "Pixel art must use Nearest filter");

		// Normal map -> sRGB false / Linear
		const auto nrmEval = rules.Evaluate("Materials/Brick_Normal.png", AssetType::Texture2D, {});
		Require(nrmEval.EffectiveSettings.at("sRGB") == "false", "Normal map must disable sRGB");

		// User explicit override wins over rule
		AssetImportSettings userBase{ { "sRGB", "true" } };
		const auto overrideEval = rules.Evaluate("Materials/Brick_Normal.png", AssetType::Texture2D, userBase, { "sRGB" });
		Require(overrideEval.EffectiveSettings.at("sRGB") == "true", "User explicit override must win over preset rule");

		// Same-priority conflict detection
		ImportPresetRuleSet conflictRules;
		conflictRules.AddRule({ "RuleA", AssetType::Texture2D, 10, { "shared/" }, {}, { { "filterMode", "Linear" } } });
		conflictRules.AddRule({ "RuleB", AssetType::Texture2D, 10, { "shared/" }, {}, { { "filterMode", "Nearest" } } });
		const auto conflictEval = conflictRules.Evaluate("shared/tex.png", AssetType::Texture2D, {});
		Require(!conflictEval.Conflicts.empty() && conflictEval.Conflicts.front().SettingKey == "filterMode",
			"Same-priority conflicting rules must report explicit conflict");

		std::cout << "[PASS] E7 ImportPresetRules (UI/PixelArt/Normal, user override precedence, conflict detection, idempotency)" << std::endl;
	}

	void TestE4ScriptableObjectDraft(const std::filesystem::path& scratchDir)
	{
		const std::filesystem::path file = scratchDir / "DoorConfigDraftTest.tcdata";
		std::string err;
		Require(ScriptableObjectDraft::CreateNewFile(file, "PathVillage.DoorConfig", "DoorConfigA", {
			{ "OpenSpeed", DataAssetFieldKind::Double, 2.5 },
			{ "LockedByDefault", DataAssetFieldKind::Bool, false },
			{ "IconAssetHandle", DataAssetFieldKind::AssetHandle, uint64_t(123456789ULL) },
			{ "ExtraMetadata", DataAssetFieldKind::RawJson, std::string("{\"tags\": [\"village\", \"wood\"]}") }
		}, err), "CreateNewFile failed: " + err);

		ScriptableObjectDraft draft;
		Require(draft.LoadFromFile(file, err), "LoadFromFile failed: " + err);
		Require(draft.TypeName == "PathVillage.DoorConfig" && draft.Name == "DoorConfigA", "Loaded SO header mismatch");
		const auto refs = draft.ExtractAssetReferences();
		Require(refs.size() == 1 && static_cast<uint64_t>(refs.front()) == 123456789ULL,
			"ExtractAssetReferences must find IconAssetHandle");

		// Modify field and apply atomically
		draft.Fields[0].Value = 3.75;
		draft.Dirty = true;
		Require(draft.ApplyToFile(err), "ApplyToFile failed: " + err);

		ScriptableObjectDraft reloaded;
		Require(reloaded.LoadFromFile(file, err), "Reload failed: " + err);
		RequireNear(static_cast<float>(std::get<double>(reloaded.Fields[0].Value)), 3.75f, 1e-4f, "Reloaded OpenSpeed");
		// Preserved unknown/complex JSON field
		bool preservedRaw = false;
		for (const auto& f : reloaded.Fields)
			if (f.Name == "ExtraMetadata" && f.Kind == DataAssetFieldKind::RawJson)
				preservedRaw = true;
		Require(preservedRaw, "Unknown complex JSON fields must be preserved verbatim");

		std::cout << "[PASS] E4 ScriptableObjectDraft (create, edit, preserve unknown JSON, atomic roundtrip, asset refs)" << std::endl;
	}

	void TestE5CurrentSceneAssetReplacement()
	{
		Ref<Scene> scene = CreateRef<Scene>();
		Entity wallA = scene->CreateEntity("WallA");
		wallA.AddComponent<SpriteRenderer>().MaterialHandle = AssetHandle(1001);
		Entity wallB = scene->CreateEntity("WallB");
		wallB.AddComponent<SpriteRenderer>().MaterialHandle = AssetHandle(1001);

		auto preview = PreviewSceneAssetReplacement(*scene, AssetHandle(1001), AssetHandle(2002), AssetType::Material);
		Require(preview.Candidates.size() == 2, "Preview must find both WallA and WallB Material references");
		// Uncheck WallB -> only WallA should change
		preview.Candidates[1].Selected = false;

		size_t replaced = 0;
		std::string err;
		Require(ApplySceneAssetReplacement(*scene, preview, replaced, err) && replaced == 1,
			"ApplySceneAssetReplacement must replace only checked candidate");
		Require(wallA.GetComponent<SpriteRenderer>().MaterialHandle == AssetHandle(2002), "WallA material must update");
		Require(wallB.GetComponent<SpriteRenderer>().MaterialHandle == AssetHandle(1001), "WallB material must stay unchanged");

		// Failure rollback: destroy WallA then attempt batch replace on stale preview -> WallB must roll back cleanly
		preview.Candidates[0].Selected = true;
		preview.Candidates[1].Selected = true;
		scene->DestroyEntity(wallA);
		Require(!ApplySceneAssetReplacement(*scene, preview, replaced, err) && replaced == 0,
			"Missing target must fail and roll back entire batch");
		Require(wallB.GetComponent<SpriteRenderer>().MaterialHandle == AssetHandle(1001),
			"Rollback must preserve WallB original material");

		std::cout << "[PASS] E5 Current-Scene Asset Replacement (selective apply + failure rollback)" << std::endl;
	}

	void TestV1PrefabMultiExportAndF6Isolation(const std::filesystem::path& scratchDir)
	{
		Ref<Scene> authoring = CreateRef<Scene>();
		Entity player = authoring->CreateEntity("Player");
		player.AddComponent<EntityMetadata>().GameplayTag = "Player";

		Entity frame = authoring->CreateEntity("DoorFrame");
		Entity leaf = authoring->CreateEntity("DoorLeaf");
		Entity trigger = authoring->CreateEntity("DoorTrigger");
		authoring->SetWorldTransform(frame, { 10.0f, 0.0f, 0.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
		authoring->SetWorldTransform(leaf, { 10.0f, 1.0f, 0.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
		authoring->SetWorldTransform(trigger, { 10.0f, 0.5f, -1.0f }, glm::vec3(0.0f), glm::vec3(1.0f));

		// Attach a script on DoorTrigger that references external Player
		auto& scripts = trigger.AddComponent<CSharpScripts>();
		CSharpScriptEntry doorScript;
		doorScript.ScriptAsset = AssetHandle(7001);
		doorScript.LastKnownClassName = "PathVillage.DoorController";
		doorScript.Fields.emplace_back("0123456789abcdef0123456789abcdef", "TriggerPlayer", ScriptFieldType::Entity, static_cast<uint64_t>(player.GetUUID()));
		scripts.Scripts.push_back(doorScript);

		const size_t beforeEntityCount = authoring->GetEntityOrder().size();
		const std::filesystem::path prefabPath = scratchDir / "ExportedDoor.tcprefab";
		PrefabMultiExportOptions exportOpts;
		exportOpts.RootName = "Door";
		const auto exportRes = PrefabAuthoringTools::ExportSelectionToPrefabCopy(
			*authoring, { frame.GetUUID(), leaf.GetUUID(), trigger.GetUUID() },
			frame.GetUUID(), prefabPath, exportOpts);
		Require(exportRes.Succeeded, "Multi-select Prefab export failed: " + exportRes.Error);
		Require(exportRes.DiscoveredSlots.size() == 1 && exportRes.DiscoveredSlots.front().FieldName == "TriggerPlayer",
			"External Player reference must be exposed as a dependency slot");
		Require(authoring->GetEntityOrder().size() == beforeEntityCount,
			"Exporting Prefab copy must not modify original authoring scene");

		// Verify F6 isolated test scene injects Synthetic Player into TriggerPlayer slot
		IsolatedPrefabTestOptions isoOpts;
		isoOpts.IncludeSyntheticPlayer = true;
		const auto isoOk = PrefabAuthoringTools::BuildIsolatedTestSceneFromSelection(
			*authoring, { frame.GetUUID(), leaf.GetUUID(), trigger.GetUUID() }, frame.GetUUID(), isoOpts);
		Require(isoOk.Succeeded && isoOk.TestScene != nullptr, "F6 isolated test scene failed: " + isoOk.Error);
		Require(isoOk.InjectedSlots.size() == 1, "Synthetic Player must be injected into TriggerPlayer slot");

		// Verify missing required slot stops F6 startup with diagnostic
		isoOpts.IncludeSyntheticPlayer = false;
		const auto isoBlocked = PrefabAuthoringTools::BuildIsolatedTestSceneFromSelection(
			*authoring, { frame.GetUUID(), leaf.GetUUID(), trigger.GetUUID() }, frame.GetUUID(), isoOpts);
		Require(!isoBlocked.Succeeded && !isoBlocked.MissingRequiredSlots.empty(),
			"Missing required dependency slot must block F6 startup");

		std::cout << "[PASS] V1 Prefab Multi-Export, Dependency Slots & F6 Isolation Test" << std::endl;
	}

	void TestV2RepeatedSceneInstancesAndCh02RuntimeBatch()
	{
		// 1. Template validation must reject global singletons (Primary Camera)
		Ref<Scene> invalidRoom = CreateRef<Scene>();
		Entity badCam = invalidRoom->CreateEntity("MainCamera");
		badCam.AddComponent<C_Camera>().Primary = true;
		std::string valErr;
		Require(!SceneInstanceManager::ValidateTemplateScene(*invalidRoom, valErr),
			"Template containing Primary Camera must be rejected");

		// 2. Valid multi-root Room template (floor + door + trigger)
		Ref<Scene> roomTemplate = CreateRef<Scene>();
		Entity floor = roomTemplate->CreateEntity("RoomFloor");
		floor.AddComponent<BoxCollider3D>().Size = { 4.0f, 0.25f, 4.0f };
		Entity door = roomTemplate->CreateEntity("FrontDoor");
		door.AddComponent<HealthComponent>().Current = 0; // 0 = closed, 1 = open
		auto& doorScripts = door.AddComponent<CSharpScripts>();
		CSharpScriptEntry se;
		se.LastKnownClassName = "PathVillage.DoorController";
		doorScripts.Scripts.push_back(se);

		Ref<Scene> world = CreateRef<Scene>();
		SceneInstanceManager instances;
		std::string err;

		SceneInstanceSpawnOptions optA;
		optA.PlacementKey = "village/a";
		optA.Position = { 0.0f, 0.0f, 10.0f };
		const SceneInstanceHandle handleA = instances.InstantiateFromSceneTemplate(
			*world, *roomTemplate, AssetHandle(9001), optA, err);
		Require(handleA.IsValid(), "Instantiate room A failed: " + err);

		SceneInstanceSpawnOptions optB;
		optB.PlacementKey = "village/b";
		optB.Position = { 20.0f, 0.0f, 10.0f };
		const SceneInstanceHandle handleB = instances.InstantiateFromSceneTemplate(
			*world, *roomTemplate, AssetHandle(9001), optB, err);
		Require(handleB.IsValid() && handleA != handleB, "Instantiate room B from SAME template must produce distinct handle");

		Entity doorA = instances.ResolveEntityByName(*world, handleA, "FrontDoor");
		Entity doorB = instances.ResolveEntityByName(*world, handleB, "FrontDoor");
		Require(doorA && doorB && doorA.GetUUID() != doorB.GetUUID(), "Doors A and B must have independent UUIDs");
		Require(doorA.GetComponent<CSharpScripts>().Scripts[0].AttachmentID !=
			doorB.GetComponent<CSharpScripts>().Scripts[0].AttachmentID,
			"Doors A and B must have independent script AttachmentIDs");

		// Open A -> B stays closed
		doorA.GetComponent<HealthComponent>().Current = 1;
		instances.SetInstanceStateValue("village/a", "door_open", "1");
		Require(doorB.GetComponent<HealthComponent>().Current == 0, "Opening A must not affect B");

		// Unload A -> B still works, stale handleA rejected
		Require(instances.UnloadInstance(*world, handleA, true), "Unload A failed");
		Require(!instances.IsAlive(handleA), "Unloaded handleA must expire");
		Require(instances.IsAlive(handleB), "Room B must stay alive after unloading A");
		Require(instances.ResolveEntityByName(*world, handleB, "FrontDoor").GetComponent<HealthComponent>().Current == 0,
			"Room B door must remain intact");

		// Reload A -> gets new generation and restores PlacementKey state
		const SceneInstanceHandle handleA2 = instances.InstantiateFromSceneTemplate(
			*world, *roomTemplate, AssetHandle(9001), optA, err);
		Require(handleA2.IsValid() && handleA2.Generation > handleA.Generation,
			"Reloaded room A must receive bumped generation");
		std::string restoredState;
		Require(instances.TryGetInstanceStateValue("village/a", "door_open", restoredState) && restoredState == "1",
			"PlacementKey state for village/a must persist across unload & reload");

		// 100-cycle lifecycle leak & generation check
		for (int i = 0; i < 100; ++i)
		{
			SceneInstanceSpawnOptions cyc;
			cyc.PlacementKey = "cycle/room";
			cyc.Position = { static_cast<float>(i), 0.0f, 0.0f };
			SceneInstanceHandle h = instances.InstantiateFromSceneTemplate(*world, *roomTemplate, AssetHandle(9001), cyc, err);
			Require(h.IsValid(), "100-cycle instantiate failed");
			Require(instances.UnloadInstance(*world, h, false), "100-cycle unload failed");
			Require(!instances.IsAlive(h), "100-cycle handle did not expire");
		}
		Require(instances.GetActiveInstanceCount() == 2, "Only A2 and B should remain active after 100 cycles");

		// Ch.02 RuntimeBatchService: zero-copy ScopedRead, safe-point deferred publish, retirement, bounded queue dedup
		auto& batch = RuntimeBatchService::Get();
		batch.BeginSession(42);
		std::vector<MapMarkerSample> markers(10000);
		for (uint32_t i = 0; i < 10000; ++i)
		{
			markers[i].LocalX = static_cast<float>(i);
			markers[i].IconId = i % 8;
		}
		batch.MapMarkers().Publish(markers);

		{
			RuntimeBatchChannel<MapMarkerSample>::ScopedRead reader(batch.MapMarkers());
			Require(reader.Valid() && reader.Span().size() == 10000, "ScopedRead must borrow 10,000 markers zero-copy");
			const MapMarkerSample* ptrDuringRead = reader.Span().data();

			// Publish new batch while reader is active -> deferred until safe point!
			batch.MapMarkers().Publish(std::vector<MapMarkerSample>(5));
			Require(reader.Span().size() == 10000 && reader.Span().data() == ptrDuringRead,
				"Active reader pointer must remain valid while publish is deferred");
		}
		// Safe point reached -> swapped atomically!
		Require(batch.MapMarkers().GetActiveCount() == 5, "Deferred publish must swap once final reader exits");

		// Duplicate/invalid release rejected
		RuntimeBatchReadLease lease{};
		Require(batch.AcquireRead(RuntimeBatchChannelId::MapMarkers, sizeof(MapMarkerSample), 1, lease), "AcquireRead failed");
		Require(batch.ReleaseRead(RuntimeBatchChannelId::MapMarkers, lease.LeaseToken), "First ReleaseRead must succeed");
		Require(!batch.ReleaseRead(RuntimeBatchChannelId::MapMarkers, lease.LeaseToken), "Duplicate ReleaseRead must fail");

		// Wrong stride rejected
		Require(!batch.AcquireRead(RuntimeBatchChannelId::MapMarkers, 16, 1, lease), "Wrong stride must be rejected");

		// Retirement rejects new leases
		batch.RetireSession();
		Require(!batch.AcquireRead(RuntimeBatchChannelId::MapMarkers, sizeof(MapMarkerSample), 1, lease),
			"Retiring channel must reject new read leases");

		// Bounded command queue deduplication & overflow
		batch.BeginSession(43);
		RuntimeBatchCommand cmd1{ 1, handleA2.Generation, 10, 0, handleA2.Pack(), 1.0f, 0.0f };
		RuntimeBatchCommand dupCmd{ 1, handleA2.Generation, 10, 0, handleA2.Pack(), 1.0f, 0.0f };
		Require(batch.Commands().Enqueue(cmd1) && batch.Commands().Enqueue(dupCmd), "Enqueue failed");
		const auto drained = batch.Commands().DrainDeduplicated();
		Require(drained.size() == 1, "Duplicate sequence ID for same instance must deduplicate to 1");

		std::cout << "[PASS] V2 SceneInstanceManager (same-template A/B isolation, 100-cycle unload) & Ch.02 RuntimeBatchService" << std::endl;
	}

	void TestV3SplinePathAndEvents()
	{
		SplinePath path;
		path.Interpolation = SplineInterpolation::CubicBezier;
		path.AddPoint({ 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -10.0f }, { 0.0f, 0.0f, 15.0f });
		path.AddPoint({ 0.0f, 0.0f, 50.0f }, { 0.0f, 0.0f, -15.0f }, { 15.0f, 0.0f, 15.0f });
		path.AddPoint({ 50.0f, 0.0f, 50.0f }, { -15.0f, 0.0f, 0.0f }, { 10.0f, 0.0f, 0.0f });
		path.RebuildArcLengthTable(64);
		const float lenBeforeSplit = path.GetLength();
		Require(lenBeforeSplit > 90.0f, "Curved spline length must be > 90m");

		// Shape-preserving De Casteljau split
		const glm::vec3 midBefore = path.SampleDistance(lenBeforeSplit * 0.5f).Position;
		Require(path.InsertPointPreservingShape(0, 0.5f), "De Casteljau split failed");
		const float lenAfterSplit = path.GetLength();
		RequireNear(lenAfterSplit, lenBeforeSplit, lenBeforeSplit * 0.001f, "Split must preserve arc length <= 0.1%");
		const glm::vec3 midAfter = path.SampleDistance(lenAfterSplit * 0.5f).Position;
		Require(glm::length(midAfter - midBefore) < 0.05f, "Split must preserve curve geometry");

		// Event markers across 30Hz, 60Hz, and 144Hz must fire identically
		path.Events.push_back({ 1, "OpenRoomA", 20.0f, SplineEventDirection::Forward, true });
		path.Events.push_back({ 2, "OpenRoomB", 65.0f, SplineEventDirection::Forward, true });

		for (int hz : { 30, 60, 144 })
		{
			const float dt = 1.0f / static_cast<float>(hz);
			const float speed = 10.0f;
			float dist = 0.0f;
			std::unordered_set<std::string> triggered;
			std::vector<uint64_t> firedIds;
			for (int step = 0; step < hz * 10; ++step)
			{
				const float next = std::min(path.GetLength(), dist + speed * dt);
				for (const auto& ev : path.CollectCrossedEvents(dist, next, "run", triggered))
					firedIds.push_back(ev.EventId);
				dist = next;
			}
			Require(firedIds.size() == 2 && firedIds[0] == 1 && firedIds[1] == 2,
				"Event order and count must be identical at " + std::to_string(hz) + " Hz");
		}

		// Wall-blocked character: actual position stays at d=18m -> must NOT trigger d=20m door event!
		const auto step = path.ComputeFollowStep(path.SampleDistance(18.0f).Position, 18.0f, 10.0f, 0.5f);
		Require(step.TargetDistance > 20.0f, "Unblocked target would pass 20m");
		const glm::vec3 blockedPos = path.SampleDistance(18.5f).Position; // blocked by wall before 20m
		const float actualDist = path.ProjectActualProgress(blockedPos, 18.0f, 6.0f);
		std::unordered_set<std::string> blockedTriggered;
		const auto blockedEvents = path.CollectCrossedEvents(18.0f, actualDist, "blocked", blockedTriggered);
		Require(blockedEvents.empty(), "Wall-blocked character must NOT trigger forward door event");

		// Deterministic instancing preserves hand-placed entities
		Ref<Scene> scene = CreateRef<Scene>();
		Entity handPlaced = scene->CreateEntity("HandPlacedTree");
		std::vector<UUID> generatedOwned;
		const auto slots1 = path.ComputeFixedSpacingPlacements("lamps", 15.0f, 2.0f, true);
		const auto slots2 = path.ComputeFixedSpacingPlacements("lamps", 15.0f, 2.0f, true);
		Require(slots1.size() == slots2.size() && !slots1.empty(), "Deterministic spacing count mismatch");
		path.RebuildGeneratedEntities(*scene, "lamps", slots1, generatedOwned);
		path.RebuildGeneratedEntities(*scene, "lamps", slots2, generatedOwned);
		Require(static_cast<bool>(scene->FindEntityByUUID(handPlaced.GetUUID())),
			"Rebuilding generated spline entities must preserve hand-placed entities");

		// Publish spline samples to RuntimeBatchService
		path.PublishToRuntimeBatch();
		Require(RuntimeBatchService::Get().SplineSamples().GetActiveCount() == path.GetSamples().size(),
			"Spline samples must publish to RuntimeBatchService");

		std::cout << "[PASS] V3 SplinePath (Bezier split <=0.1%, 30/60/144Hz events, wall-block guard, deterministic instancing)" << std::endl;
	}

	void TestV4UIMapAndSingleLayerNonRectMask()
	{
		// 1. Calibration: 2-point & 3-point affine + collinear rejection retaining previous valid calibration
		MapCalibration cal;
		std::string err;
		Require(cal.ConfigureTwoPoint({ { 0.0f, 0.0f }, { 0.0f, 0.0f } }, { { 1000.0f, 1000.0f }, { 1.0f, 1.0f } }, err),
			"Two-point calibration failed");
		const glm::vec2 uv500 = cal.WorldToUV({ 500.0f, 500.0f });
		RequireNear(uv500.x, 0.5f, 1e-5f, "WorldToUV(500,500).x");
		RequireNear(uv500.y, 0.5f, 1e-5f, "WorldToUV(500,500).y");
		const glm::vec2 back500 = cal.UVToWorld(uv500);
		RequireNear(back500.x, 500.0f, 1e-3f, "UVToWorld roundtrip x");

		// 3-point affine with rotation & scale
		Require(cal.ConfigureThreePoint(
			{ { 0.0f, 0.0f }, { 0.1f, 0.1f } },
			{ { 100.0f, 0.0f }, { 0.1f, 0.6f } },
			{ { 0.0f, 100.0f }, { 0.6f, 0.1f } }, err), "Three-point affine failed");
		const uint32_t validVer = cal.GetVersion();
		const glm::vec2 affUV = cal.WorldToUV({ 40.0f, 60.0f });
		const glm::vec2 affBack = cal.UVToWorld(affUV);
		RequireNear(affBack.x, 40.0f, 1e-3f, "Affine roundtrip x");
		RequireNear(affBack.y, 60.0f, 1e-3f, "Affine roundtrip y");

		// Collinear anchors must be rejected while retaining previous valid calibration!
		Require(!cal.ConfigureThreePoint(
			{ { 0.0f, 0.0f }, { 0.0f, 0.0f } },
			{ { 50.0f, 50.0f }, { 0.5f, 0.5f } },
			{ { 100.0f, 100.0f }, { 1.0f, 1.0f } }, err), "Collinear three-point must be rejected");
		Require(cal.IsValid() && cal.GetVersion() == validVer,
			"Failed calibration must retain previous valid calibration");

		// 2. Exact numerical verification from v1.2 Ch.05:
		//    1000x1000m, center (500,500), 200x200px, radius 100m (k=1 px/m), target (530,540)
		//    theta=0 -> (130, 140), theta=90 deg -> (140, 70), inverse maps both back to (530, 540)
		UIMapViewConfig view;
		view.WorldCenter = { 500.0f, 500.0f };
		view.WidgetCenter = { 100.0f, 100.0f };
		view.WidgetSize = { 200.0f, 200.0f };
		view.PixelsPerMeter = 1.0f;
		view.RotationRadians = 0.0f;
		view.MaskShape = UIMaskShape::Circle;

		const glm::vec2 px0 = UIMapSystem::WorldToWidgetLocal(view, { 530.0f, 540.0f });
		RequireNear(px0.x, 130.0f, 1e-3f, "theta=0 target x");
		RequireNear(px0.y, 140.0f, 1e-3f, "theta=0 target y");
		const glm::vec2 inv0 = UIMapSystem::WidgetLocalToWorld(view, px0);
		RequireNear(inv0.x, 530.0f, 1e-3f, "theta=0 inverse x");
		RequireNear(inv0.y, 540.0f, 1e-3f, "theta=0 inverse y");

		view.RotationRadians = 1.5707963267948966f; // +90 degrees
		const glm::vec2 px90 = UIMapSystem::WorldToWidgetLocal(view, { 530.0f, 540.0f });
		RequireNear(px90.x, 140.0f, 1e-3f, "theta=90 target x");
		RequireNear(px90.y, 70.0f, 1e-3f, "theta=90 target y");
		const glm::vec2 inv90 = UIMapSystem::WidgetLocalToWorld(view, px90);
		RequireNear(inv90.x, 530.0f, 1e-3f, "theta=90 inverse x");
		RequireNear(inv90.y, 540.0f, 1e-3f, "theta=90 inverse y");

		// 3. Route polyline clipping where BOTH endpoints lie outside view
		view.RotationRadians = 0.0f;
		const auto segs = UIMapSystem::ClipWorldPolylineToView(view, { { 200.0f, 500.0f }, { 800.0f, 500.0f } });
		Require(segs.size() == 1, "Crossing line with both endpoints outside must still clip to visible segment");
		RequireNear(segs[0].A.x, 0.0f, 1e-3f, "Clipped line start x");
		RequireNear(segs[0].B.x, 200.0f, 1e-3f, "Clipped line end x");

		// 4. Edge-clamped objective arrow & circular corner hit rejection
		std::vector<UIMapTrackedMarker> markers = {
			{ 101ULL, 1, { 530.0f, 540.0f }, 0.0f, 6.0f, 1, 0xFF00FF00u, false, true },
			{ 202ULL, 1, { 800.0f, 500.0f }, 0.0f, 6.0f, 2, 0xFF0000FFu, true, true } // outside -> clamped arrow
		};
		const auto projected = UIMapSystem::ProjectMarkers(view, markers);
		Require(projected.size() == 2 && projected[1].ClampedToEdge && projected[1].TargetId == 202ULL,
			"Off-radius tracked target B must project as clamped edge arrow preserving TargetId");

		glm::vec2 hitWorld(0.0f);
		uint64_t hitTarget = 0;
		// Corner of 200x200 square (5, 5) is outside circle of radius 100 centered at (100, 100)
		Require(!UIMapSystem::HitTestMap(view, projected, { 5.0f, 5.0f }, 10.0f, hitWorld, hitTarget),
			"Corner outside circular minimap must reject clicks");
		// Click on clamped edge arrow must return real TargetId 202
		Require(UIMapSystem::HitTestMap(view, projected, projected[1].WidgetLocalPos, 10.0f, hitWorld, hitTarget)
			&& hitTarget == 202ULL,
			"Clicking clamped edge arrow must return true TargetId 202");

		// 5. RuntimeUI single-layer non-rect mask + conservative hide/hit-disable for >1 nested non-rect masks
		Ref<Scene> uiScene = CreateRef<Scene>();
		Entity canvas = uiScene->CreateEntity("Canvas");
		auto& cv = canvas.AddComponent<Canvas>();
		cv.Enabled = true;
		canvas.AddComponent<UIEventSystem>().Enabled = true;

		Entity circleMask = uiScene->CreateEntity("MinimapCircleMask");
		uiScene->SetParent(circleMask, canvas);
		auto& cmRect = circleMask.AddComponent<RectTransform>();
		cmRect.SizeDelta = { 200.0f, 200.0f };
		cmRect.ClipChildren = true;
		cmRect.MaskShape = UIMaskShape::Circle;

		Entity buttonInCircle = uiScene->CreateEntity("CenterButton");
		uiScene->SetParent(buttonInCircle, circleMask);
		auto& btnRect = buttonInCircle.AddComponent<RectTransform>();
		btnRect.SizeDelta = { 200.0f, 200.0f };
		buttonInCircle.AddComponent<UIImage>();
		buttonInCircle.AddComponent<UIButton>().Interactable = true;

		// Nested SECOND non-rect mask (exceeds v1.2 single-layer limit -> must conservatively disable hit!)
		Entity nestedMask = uiScene->CreateEntity("NestedRoundedMask");
		uiScene->SetParent(nestedMask, circleMask);
		auto& nmRect = nestedMask.AddComponent<RectTransform>();
		nmRect.SizeDelta = { 100.0f, 100.0f };
		nmRect.ClipChildren = true;
		nmRect.MaskShape = UIMaskShape::RoundedRect;
		nmRect.MaskCornerRadius = 12.0f;

		Entity blockedChild = uiScene->CreateEntity("BlockedChildButton");
		uiScene->SetParent(blockedChild, nestedMask);
		auto& bcRect = blockedChild.AddComponent<RectTransform>();
		bcRect.SizeDelta = { 80.0f, 80.0f };
		blockedChild.AddComponent<UIImage>();
		blockedChild.AddComponent<UIButton>().Interactable = true;

		const RuntimeUILayoutSnapshot layout = RuntimeUISystem::BuildLayout(*uiScene, 1280, 720, 96.0f);
		const UIRect circleRect = layout.Rectangles.at(circleMask.GetUUID());
		const glm::vec2 centerPt{ circleRect.X + circleRect.Width * 0.5f, 720.0f - (circleRect.Y + circleRect.Height * 0.5f) };
		const glm::vec2 cornerPt{ circleRect.X + 4.0f, 720.0f - (circleRect.Y + 4.0f) };

		auto clickAt = [&](glm::vec2 pt)
		{
			RuntimeUIInputFrame down{};
			down.PointerPosition = pt;
			down.MousePressed = true;
			RuntimeUISystem::UpdateWithInput(*uiScene, 1280, 720, 96.0f, down);
			RuntimeUIInputFrame up{};
			up.PointerPosition = pt;
			up.MouseReleased = true;
			RuntimeUISystem::UpdateWithInput(*uiScene, 1280, 720, 96.0f, up);
		};

		// Corner is outside circle of radius 100 -> must NOT click any button
		clickAt(cornerPt);
		Require(!RuntimeUISystem::WasButtonClicked(buttonInCircle) && !RuntimeUISystem::WasButtonClicked(blockedChild),
			"Corner click outside circular mask must NOT click any button");

		// Center is inside circleMask -> must hit buttonInCircle, NOT blockedChild (2nd nested non-rect mask disabled!)
		clickAt(centerPt);
		Require(RuntimeUISystem::WasButtonClicked(buttonInCircle) && !RuntimeUISystem::WasButtonClicked(blockedChild),
			"Center click must click buttonInCircle while nested 2nd non-rect mask child is conservatively disabled");

		std::cout << "[PASS] V4 UIMapSystem (2/3-pt calibration, 130/140 & 140/70 exact check, edge arrow) & RuntimeUI non-rect mask" << std::endl;
	}

	void TestV0PathVillageAuthoringAndCookedPackage(const std::filesystem::path& repoRoot,
		const std::filesystem::path& scratchDir)
	{
		const std::filesystem::path sampleRoot = repoRoot / "Samples" / "PathVillage";
		Require(std::filesystem::exists(sampleRoot / "Project.tcproj"), "Samples/PathVillage/Project.tcproj missing");

		Ref<Project> project = Project::Load(sampleRoot / "Project.tcproj");
		Require(project != nullptr, "Failed to load Samples/PathVillage/Project.tcproj");

		AssetManager& assets = AssetManager::Get();
		assets.Shutdown();
		Require(assets.SetProject(project), "Failed to initialize AssetManager for PathVillage");

		// Author valid schema-v11 Room template scene, Main scene, and Door prefab inside Samples/PathVillage/Assets
		const std::filesystem::path scenesDir = sampleRoot / "Assets" / "Scenes";
		const std::filesystem::path prefabsDir = sampleRoot / "Assets" / "Prefabs";
		std::filesystem::create_directories(scenesDir);
		std::filesystem::create_directories(prefabsDir);

		// 1. Door Prefab
		Ref<Scene> doorStage = CreateRef<Scene>();
		Entity doorRoot = doorStage->CreateEntity("Door");
		Entity doorFrame = doorStage->CreateEntity("DoorFrame");
		Entity doorLeaf = doorStage->CreateEntity("DoorLeaf");
		Entity doorTrigger = doorStage->CreateEntity("DoorTrigger");
		doorStage->SetParent(doorFrame, doorRoot);
		doorStage->SetParent(doorLeaf, doorRoot);
		doorStage->SetParent(doorTrigger, doorRoot);
		doorFrame.AddComponent<BoxCollider3D>().Size = { 1.2f, 2.2f, 0.2f };
		doorLeaf.AddComponent<HealthComponent>().Current = 0;
		doorTrigger.AddComponent<BoxCollider3D>().IsTrigger = true;
		AssetHandle doorPrefabHandle(0);
		Require(PrefabArchiveCodec::SaveSubtree(doorStage, doorRoot, prefabsDir / "Door.tcprefab", &doorPrefabHandle),
			"Failed saving Samples/PathVillage/Assets/Prefabs/Door.tcprefab");

		// 2. Repeatable Room Template Scene (no Primary Camera / Environment3D)
		Ref<Scene> roomScene = CreateRef<Scene>();
		Entity roomFloor = roomScene->CreateEntity("RoomFloor");
		roomFloor.AddComponent<BoxCollider3D>().Size = { 5.0f, 0.25f, 5.0f };
		Entity roomDoor = roomScene->CreateEntity("FrontDoor");
		roomDoor.AddComponent<HealthComponent>().Current = 0;
		SceneSerializer roomSer(roomScene);
		const std::filesystem::path roomPath = scenesDir / "VillageRoom.tomcat";
		roomSer.Serialize(roomPath.string());
		const AssetHandle roomHandle = assets.ImportAsset(roomPath);
		Require(static_cast<uint64_t>(roomHandle) != 0, "Failed importing VillageRoom.tomcat");

		// 3. Main Playable Scene (Camera + Sun + Ground + Player + Circular Minimap Canvas)
		Ref<Scene> mainScene = CreateRef<Scene>();
		Entity cam = mainScene->CreateEntity("MainCamera");
		cam.AddComponent<C_Camera>().Primary = true;
		mainScene->SetWorldTransform(cam, { 0.0f, 12.0f, -15.0f }, { -0.55f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f });
		Entity sun = mainScene->CreateEntity("Sun");
		sun.AddComponent<Light3D>().Type = 0; // Directional
		Entity ground = mainScene->CreateEntity("VillageGround");
		ground.AddComponent<BoxCollider3D>().Size = { 60.0f, 0.5f, 60.0f };
		Entity player = mainScene->CreateEntity("Player");
		player.AddComponent<EntityMetadata>().GameplayTag = "Player";
		player.AddComponent<CharacterController3D>();
		Entity minimapCanvas = mainScene->CreateEntity("MinimapCanvas");
		minimapCanvas.AddComponent<Canvas>().Enabled = true;
		Entity minimapMask = mainScene->CreateEntity("MinimapMask");
		mainScene->SetParent(minimapMask, minimapCanvas);
		auto& mmRect = minimapMask.AddComponent<RectTransform>();
		mmRect.SizeDelta = { 200.0f, 200.0f };
		mmRect.ClipChildren = true;
		mmRect.MaskShape = UIMaskShape::Circle;

		SceneSerializer mainSer(mainScene);
		const std::filesystem::path mainPath = scenesDir / "PathVillageMain.tomcat";
		mainSer.Serialize(mainPath.string());
		const AssetHandle mainHandle = assets.ImportAsset(mainPath);
		Require(static_cast<uint64_t>(mainHandle) != 0, "Failed importing PathVillageMain.tomcat");

		// Mark DoorConfigA.tcdata and VillageRoom.tomcat AlwaysPackage so cooked Player carries them
		const AssetHandle configAHandle = assets.ImportAsset(sampleRoot / "Assets" / "Data" / "DoorConfigA.tcdata");
		Require(static_cast<uint64_t>(configAHandle) != 0, "Failed importing DoorConfigA.tcdata");
		const AssetMetadata* cfgMeta = assets.GetRegistry().GetMetadata(configAHandle);
		Require(cfgMeta != nullptr && cfgMeta->Type == AssetType::DataAsset, "DoorConfigA.tcdata must be AssetType::DataAsset");
		AssetImportSettings alwaysPkg = cfgMeta->ImportSettings;
		alwaysPkg[AlwaysPackageSettingKey] = "true";
		Require(assets.SetImportSettings(configAHandle, alwaysPkg), "Failed setting AlwaysPackage on DoorConfigA.tcdata");

		const AssetMetadata* roomMeta = assets.GetRegistry().GetMetadata(roomHandle);
		AssetImportSettings roomAlways = roomMeta ? roomMeta->ImportSettings : AssetImportSettings{};
		roomAlways[AlwaysPackageSettingKey] = "true";
		Require(assets.SetImportSettings(roomHandle, roomAlways), "Failed setting AlwaysPackage on VillageRoom.tomcat");

		// Save BuildSettings so Editor / CLI / Player know PathVillageMain is entry scene
		BuildSettings buildSettings;
		buildSettings.EntrySceneHandle = mainHandle;
		buildSettings.Scenes.push_back({ mainHandle, true, "Scenes/PathVillageMain.tomcat" });
		Require(project->SetBuildSettings(buildSettings), "Failed saving PathVillage BuildSettings.json");

		// Cook into real .tcpak and mount it to verify zero-disk-path cooked reading of .tcdata & room scene!
		const std::filesystem::path pakPath = scratchDir / "PathVillage.tcpak";
		Require(assets.CookToPackage(pakPath, mainHandle), "CookToPackage failed for PathVillage");

		assets.Shutdown();
		Require(assets.MountCookedPackage(pakPath), "MountCookedPackage failed for PathVillage.tcpak");

		std::vector<uint8_t> cookedDataBytes;
		AssetType cookedType = AssetType::None;
		Require(assets.ReadAssetBytes(configAHandle, cookedDataBytes, &cookedType)
			&& cookedType == AssetType::DataAsset && !cookedDataBytes.empty(),
			"Cooked package must serve DoorConfigA.tcdata bytes by AssetHandle without source paths");

		// Instantiate two independent rooms directly from the mounted cooked package!
		Ref<Scene> cookedWorld = CreateRef<Scene>();
		SceneInstanceManager cookedInstances;
		std::string err;
		SceneInstanceSpawnOptions cA{ "village/a", glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), glm::vec3(1.0f) };
		SceneInstanceSpawnOptions cB{ "village/b", glm::vec3(20.0f, 0.0f, 10.0f), glm::vec3(0.0f), glm::vec3(1.0f) };
		const auto hA = cookedInstances.InstantiateFromSceneAsset(*cookedWorld, roomHandle, cA, err);
		const auto hB = cookedInstances.InstantiateFromSceneAsset(*cookedWorld, roomHandle, cB, err);
		Require(hA.IsValid() && hB.IsValid() && hA != hB,
			"Cooked Player must instantiate two independent VillageRoom instances from tcpak: " + err);

		assets.UnmountCookedPackage();
		assets.Shutdown();

		std::cout << "[PASS] V0/Cook PathVillage sample authoring, TCPAK v9 cook, cooked DataAsset & dual SceneInstance load" << std::endl;
	}

} // namespace

int main()
{
	Log::Init();
	const std::filesystem::path repoRoot = std::filesystem::current_path();
	const std::filesystem::path scratchDir = std::filesystem::temp_directory_path() / "TomCat_PathVillageRegression";
	std::error_code ec;
	std::filesystem::remove_all(scratchDir, ec);
	std::filesystem::create_directories(scratchDir, ec);

	try
	{
		TestE9ShortcutRouter();
		TestE1CommandPalette();
		TestE8AlignmentAndGroundDrop();
		TestE7ImportPresetRules();
		TestE4ScriptableObjectDraft(scratchDir);
		TestE5CurrentSceneAssetReplacement();
		TestV1PrefabMultiExportAndF6Isolation(scratchDir);
		TestV2RepeatedSceneInstancesAndCh02RuntimeBatch();
		TestV3SplinePathAndEvents();
		TestV4UIMapAndSingleLayerNonRectMask();
		TestV0PathVillageAuthoringAndCookedPackage(repoRoot, scratchDir);

		std::filesystem::remove_all(scratchDir, ec);
		std::cout << "PathVillageRegression ALL PASSED." << std::endl;
		return 0;
	}
	catch (const std::exception& e)
	{
		std::cerr << "PathVillageRegression FAILED: " << e.what() << std::endl;
		std::filesystem::remove_all(scratchDir, ec);
		return 1;
	}
}
