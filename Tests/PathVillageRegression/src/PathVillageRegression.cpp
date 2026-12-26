#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Core/ApplicationPaths.h"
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
#include "Scripting/ScriptMetadataCache.h"
#include "Scripting/ScriptProjectCompiler.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define TC_GETPID _getpid
#else
#include <unistd.h>
#define TC_GETPID getpid
#endif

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

		auto otherWorld = CreateRef<Scene>();
		auto& other = otherWorld->GetSceneInstances();
		const auto otherHandle = other.InstantiateFromSceneTemplate(*otherWorld, *roomTemplate, AssetHandle(9001), optA, err);
		Require(otherHandle.Slot == handleA.Slot && !other.IsAlive(handleA) && !other.UnloadInstance(*otherWorld, handleA),
			"Old session handle must not unload a reused slot in a new scene");
		Require(other.IsAlive(otherHandle), "Unrelated new room must survive");
		auto failedRoots = other.FindRecord(otherHandle)->OwnedEntities;
		other.RollbackCreatedRoots(*otherWorld, failedRoots);
		Require(!other.IsAlive(otherHandle) && !otherWorld->FindEntityByUUID(failedRoots.front()),
			"Failed dynamic startup must retire the handle as well as the ECS root");
		Require(instances.FindOwner(doorB.GetUUID())->PlacementKey == "village/b", "Room membership must be queryable");
		Require(instances.UnloadInstance(*world, handleA2, true), "Unload A2");
		optA.RestoreSavedState = false;
		Require(instances.InstantiateFromSceneTemplate(*world, *roomTemplate, AssetHandle(9001), optA, err).IsValid()
			&& !instances.TryGetInstanceStateValue("village/a", "door_open", restoredState),
			"A fresh instance must honor RestoreSavedState=false");
		std::cout << "[PASS] Cross-session handle rejection, failed root rollback and fresh room state" << std::endl;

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
		RuntimeBatchService::Get().BeginSession(300);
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

	uint64_t HashBytesFNV1a(const std::vector<uint8_t>& bytes)
	{
		uint64_t h = 14695981039346656037ULL;
		for (uint8_t b : bytes)
		{
			h ^= static_cast<uint64_t>(b);
			h *= 1099511628211ULL;
		}
		return h;
	}

	std::map<std::string, std::pair<uint64_t, uint64_t>> SnapshotSampleTree(const std::filesystem::path& sampleRoot)
	{
		std::map<std::string, std::pair<uint64_t, uint64_t>> snap;
		auto recordFile = [&](const std::filesystem::path& filePath)
		{
			std::ifstream in(filePath, std::ios::binary);
			Require(static_cast<bool>(in), "Snapshot failed to read: " + filePath.generic_string());
			std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			const std::string rel = std::filesystem::relative(filePath, sampleRoot).generic_string();
			snap[rel] = { static_cast<uint64_t>(data.size()), HashBytesFNV1a(data) };
		};

		if (std::filesystem::exists(sampleRoot / "Project.tcproj"))
			recordFile(sampleRoot / "Project.tcproj");
		for (const char* sub : { "ProjectSettings", "Assets" })
		{
			const std::filesystem::path dir = sampleRoot / sub;
			if (!std::filesystem::exists(dir))
				continue;
			for (const auto& entry : std::filesystem::recursive_directory_iterator(dir))
			{
				if (entry.is_symlink())
					continue;
				if (entry.is_regular_file())
					recordFile(entry.path());
			}
		}
		return snap;
	}

	void CopySampleWithoutLibrary(const std::filesystem::path& srcRoot, const std::filesystem::path& dstRoot)
	{
		std::filesystem::create_directories(dstRoot);
		std::filesystem::copy_file(srcRoot / "Project.tcproj", dstRoot / "Project.tcproj",
			std::filesystem::copy_options::overwrite_existing);
		for (const char* sub : { "ProjectSettings", "Assets" })
		{
			const std::filesystem::path srcSub = srcRoot / sub;
			const std::filesystem::path dstSub = dstRoot / sub;
			if (!std::filesystem::exists(srcSub))
				continue;
			for (const auto& entry : std::filesystem::recursive_directory_iterator(srcSub))
			{
				if (entry.is_symlink())
					continue;
				const auto rel = std::filesystem::relative(entry.path(), srcSub);
				const auto target = dstSub / rel;
				if (entry.is_directory())
					std::filesystem::create_directories(target);
				else if (entry.is_regular_file())
				{
					std::filesystem::create_directories(target.parent_path());
					std::filesystem::copy_file(entry.path(), target, std::filesystem::copy_options::overwrite_existing);
				}
			}
		}
	}

	std::filesystem::path LocatePathVillageSample(const std::filesystem::path& explicitSampleDir, const char* argv0)
	{
		if (!explicitSampleDir.empty())
		{
			Require(std::filesystem::exists(explicitSampleDir / "Project.tcproj"),
				"Explicit --sample-dir missing Project.tcproj: " + explicitSampleDir.generic_string());
			return std::filesystem::weakly_canonical(explicitSampleDir);
		}
		// Search cwd and executable ancestors so running from any working directory works
		std::vector<std::filesystem::path> bases = { std::filesystem::current_path() };
		if (argv0 && argv0[0] != '\0')
		{
			std::error_code ec;
			auto exePath = std::filesystem::weakly_canonical(argv0, ec);
			if (!ec && exePath.has_parent_path())
				bases.push_back(exePath.parent_path());
		}
		for (auto cur : bases)
		{
			for (int depth = 0; depth < 8 && !cur.empty(); ++depth)
			{
				const auto candidate = cur / "Samples" / "PathVillage";
				if (std::filesystem::exists(candidate / "Project.tcproj"))
					return std::filesystem::weakly_canonical(candidate);
				if (!cur.has_parent_path() || cur == cur.parent_path())
					break;
				cur = cur.parent_path();
			}
		}
		throw std::runtime_error("Could not locate Samples/PathVillage/Project.tcproj; pass --sample-dir <path>.");
	}

	// Synthetic fixture test: generates project/scenes/prefab/data from scratch strictly inside scratchDir.
	void TestSyntheticAuthoringAndCook(const std::filesystem::path& scratchDir)
	{
		const std::filesystem::path synthRoot = scratchDir / "SyntheticProject";
		std::filesystem::create_directories(synthRoot / "ProjectSettings");
		std::filesystem::create_directories(synthRoot / "Assets" / "Scenes");
		std::filesystem::create_directories(synthRoot / "Assets" / "Prefabs");
		std::filesystem::create_directories(synthRoot / "Assets" / "Data");

		{
			std::ofstream out(synthRoot / "Project.tcproj");
			out << "Project:\n  Name: SynthPathVillage\n  Version: 1.0.0\n  Description: \"Synthetic fixture\"\n  EditorVersion: 0.8.0\n  Template: 3D\n  AssetDirectory: Assets\nSchemaVersion: 4\n";
		}
		{
			std::ofstream out(synthRoot / "ProjectSettings" / "BuildSettings.json");
			out << "{\n  \"schemaVersion\": 1,\n  \"entrySceneHandle\": 0,\n  \"scenes\": []\n}\n";
		}
		{
			std::ofstream out(synthRoot / "ProjectSettings" / "PlayerSettings.json");
			out << "{\n  \"schemaVersion\": 1,\n  \"productName\": \"SynthPathVillage\",\n  \"companyName\": \"TomCat\",\n  \"version\": \"1.0.0\",\n  \"icon\": 0,\n  \"display\": {\"width\":1280,\"height\":720,\"windowMode\":\"Windowed\",\"resizable\":true,\"vSync\":true},\n  \"directories\": {\"save\":\"Saves\",\"log\":\"Logs\",\"crash\":\"Crashes\"}\n}\n";
		}
		{
			std::ofstream out(synthRoot / "ProjectSettings" / "ProjectSettings.json");
			out << "{\n  \"schemaVersion\": 2,\n  \"tagsAndLayers\": {\"tags\":[\"Untagged\",\"Player\"],\"layerNames\":[\"Default\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\"]},\n  \"physics2D\": {\"collisionMasks\":[65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535]}\n}\n";
		}
		{
			std::string err;
			Require(ScriptableObjectDraft::CreateNewFile(synthRoot / "Assets" / "Data" / "DoorConfigA.tcdata",
				"PathVillage.DoorConfig", "DoorConfigA", {
					{ "OpenSpeed", DataAssetFieldKind::Double, 2.5 },
					{ "LockedByDefault", DataAssetFieldKind::Bool, false },
					{ "IconAssetHandle", DataAssetFieldKind::Int64, int64_t(0) }
				}, err), "Create synthetic DoorConfigA failed: " + err);
		}

		Ref<Project> project = Project::Load(synthRoot / "Project.tcproj");
		Require(project != nullptr, "Failed to load synthetic Project.tcproj");

		AssetManager& assets = AssetManager::Get();
		assets.Shutdown();
		Require(assets.SetProject(project), "Failed to initialize AssetManager for synthetic project");

		Ref<Scene> doorStage = CreateRef<Scene>();
		Entity doorRoot = doorStage->CreateEntity("Door");
		Entity doorLeaf = doorStage->CreateEntity("DoorLeaf");
		doorStage->SetParent(doorLeaf, doorRoot);
		doorLeaf.AddComponent<BoxCollider3D>().Size = { 1.0f, 2.0f, 0.2f };
		AssetHandle doorPrefabHandle(0);
		Require(PrefabArchiveCodec::SaveSubtree(doorStage, doorRoot, synthRoot / "Assets" / "Prefabs" / "Door.tcprefab", &doorPrefabHandle),
			"Failed saving synthetic Door.tcprefab");

		Ref<Scene> roomScene = CreateRef<Scene>();
		Entity roomFloor = roomScene->CreateEntity("RoomFloor");
		roomFloor.AddComponent<BoxCollider3D>().Size = { 5.0f, 0.25f, 5.0f };
		Entity roomDoor = roomScene->CreateEntity("FrontDoor");
		roomDoor.AddComponent<BoxCollider3D>().Size = { 1.0f, 2.0f, 0.2f };
		SceneSerializer roomSer(roomScene);
		const std::filesystem::path roomPath = synthRoot / "Assets" / "Scenes" / "VillageRoom.tomcat";
		roomSer.Serialize(roomPath.string());
		const AssetHandle roomHandle = assets.ImportAsset(roomPath);
		Require(static_cast<uint64_t>(roomHandle) != 0, "Failed importing synthetic VillageRoom.tomcat");

		Ref<Scene> mainScene = CreateRef<Scene>();
		Entity cam = mainScene->CreateEntity("MainCamera");
		cam.AddComponent<C_Camera>().Primary = true;
		Entity ground = mainScene->CreateEntity("VillageGround");
		ground.AddComponent<BoxCollider3D>().Size = { 60.0f, 0.5f, 60.0f };
		SceneSerializer mainSer(mainScene);
		const std::filesystem::path mainPath = synthRoot / "Assets" / "Scenes" / "PathVillageMain.tomcat";
		mainSer.Serialize(mainPath.string());
		const AssetHandle mainHandle = assets.ImportAsset(mainPath);
		Require(static_cast<uint64_t>(mainHandle) != 0, "Failed importing synthetic PathVillageMain.tomcat");

		const AssetHandle configAHandle = assets.ImportAsset(synthRoot / "Assets" / "Data" / "DoorConfigA.tcdata");
		Require(static_cast<uint64_t>(configAHandle) != 0, "Failed importing synthetic DoorConfigA.tcdata");
		AssetImportSettings alwaysPkg = assets.GetRegistry().GetMetadata(configAHandle)->ImportSettings;
		alwaysPkg[AlwaysPackageSettingKey] = "true";
		Require(assets.SetImportSettings(configAHandle, alwaysPkg), "SetImportSettings failed on synthetic DoorConfigA");

		AssetImportSettings roomAlways = assets.GetRegistry().GetMetadata(roomHandle)->ImportSettings;
		roomAlways[AlwaysPackageSettingKey] = "true";
		Require(assets.SetImportSettings(roomHandle, roomAlways), "SetImportSettings failed on synthetic VillageRoom");

		BuildSettings buildSettings;
		buildSettings.EntrySceneHandle = mainHandle;
		buildSettings.Scenes.push_back({ mainHandle, true, "Scenes/PathVillageMain.tomcat" });
		Require(project->SetBuildSettings(buildSettings), "Failed saving synthetic BuildSettings.json");

		const std::filesystem::path pakPath = scratchDir / "SyntheticPathVillage.tcpak";
		Require(assets.CookToPackage(pakPath, mainHandle), "CookToPackage failed for synthetic project");

		assets.Shutdown();
		Require(assets.MountCookedPackage(pakPath), "MountCookedPackage failed for synthetic tcpak");
		std::vector<uint8_t> cookedBytes;
		AssetType cookedType = AssetType::None;
		Require(assets.ReadAssetBytes(configAHandle, cookedBytes, &cookedType) && cookedType == AssetType::DataAsset && !cookedBytes.empty(),
			"Cooked synthetic tcpak must serve DataAsset by handle");

		Ref<Scene> cookedWorld = CreateRef<Scene>();
		SceneInstanceManager cookedInstances;
		std::string err;
		SceneInstanceSpawnOptions cA{ "village/a", glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), glm::vec3(1.0f) };
		SceneInstanceSpawnOptions cB{ "village/b", glm::vec3(20.0f, 0.0f, 10.0f), glm::vec3(0.0f), glm::vec3(1.0f) };
		const auto hA = cookedInstances.InstantiateFromSceneAsset(*cookedWorld, roomHandle, cA, err);
		const auto hB = cookedInstances.InstantiateFromSceneAsset(*cookedWorld, roomHandle, cB, err);
		Require(hA.IsValid() && hB.IsValid() && hA != hB, "Cooked synthetic dual room instantiation failed: " + err);

		assets.UnmountCookedPackage();
		assets.Shutdown();
		std::cout << "[PASS] I0-Synthetic authoring, TCPAK v9 cook, cooked DataAsset & dual SceneInstance load" << std::endl;
	}

	// Read-only validation of the real Samples/PathVillage project using an isolated copy.
	// Never writes to sourceSampleRoot; verifies byte-for-byte source integrity before & after,
	// and verifies a missing-door negative copy fails rather than recreating assets.
	void TestRealPathVillageSampleReadOnly(const std::filesystem::path& sourceSampleRoot,
		const std::filesystem::path& scratchDir)
	{
		const auto beforeSnap = SnapshotSampleTree(sourceSampleRoot);
		Require(!beforeSnap.empty(), "Source Samples/PathVillage tree is empty");

		auto validateCopy = [&](const std::filesystem::path& copyRoot, const std::filesystem::path& pakOut, std::string& outErr) -> bool
		{
			outErr.clear();
			const std::filesystem::path doorPrefab = copyRoot / "Assets" / "Prefabs" / "Door.tcprefab";
			const std::filesystem::path roomScenePath = copyRoot / "Assets" / "Scenes" / "VillageRoom.tomcat";
			const std::filesystem::path mainScenePath = copyRoot / "Assets" / "Scenes" / "PathVillageMain.tomcat";
			const std::filesystem::path configAPath = copyRoot / "Assets" / "Data" / "DoorConfigA.tcdata";
			if (!std::filesystem::exists(doorPrefab)) { outErr = "Missing required authored asset: Assets/Prefabs/Door.tcprefab"; return false; }
			if (!std::filesystem::exists(roomScenePath)) { outErr = "Missing required authored asset: Assets/Scenes/VillageRoom.tomcat"; return false; }
			if (!std::filesystem::exists(mainScenePath)) { outErr = "Missing required authored asset: Assets/Scenes/PathVillageMain.tomcat"; return false; }
			if (!std::filesystem::exists(configAPath)) { outErr = "Missing required authored asset: Assets/Data/DoorConfigA.tcdata"; return false; }

			Ref<Project> project = Project::Load(copyRoot / "Project.tcproj");
			if (!project) { outErr = "Failed to load copied Project.tcproj"; return false; }

			AssetManager& assets = AssetManager::Get();
			assets.Shutdown();
			if (!assets.SetProject(project)) { outErr = "AssetManager::SetProject failed"; return false; }

			const AssetHandle entryHandle = project->GetBuildSettings().EntrySceneHandle;
			if (static_cast<uint64_t>(entryHandle) == 0) { outErr = "BuildSettings.EntrySceneHandle is zero"; assets.Shutdown(); return false; }

			const AssetMetadata* doorMeta = assets.GetRegistry().GetMetadata("Prefabs/Door.tcprefab");
			const AssetMetadata* roomMeta = assets.GetRegistry().GetMetadata("Scenes/VillageRoom.tomcat");
			const AssetMetadata* cfgMeta = assets.GetRegistry().GetMetadata("Data/DoorConfigA.tcdata");
			if (!doorMeta || !roomMeta || !cfgMeta) { outErr = "Required sample assets missing from AssetRegistry"; assets.Shutdown(); return false; }

			// Copy handles by value before assets.Shutdown() frees the registry metadata entries.
			const AssetHandle doorHandle = doorMeta->Handle;
			const AssetHandle roomHandle = roomMeta->Handle;
			const AssetHandle cfgHandle = cfgMeta->Handle;

			PrefabArchive doorArc;
			if (!PrefabArchiveCodec::Load(doorHandle, doorArc, outErr))
			{
				if (outErr.empty())
					outErr = "PrefabArchiveCodec::Load failed for Door.tcprefab";
				assets.Shutdown();
				return false;
			}

			// Compile C# scripts in the isolated copy so CookToPackage gets a real managed payload
			// AND verify end-to-end Roslyn -> ScriptGenerator -> ScriptMetadataCache SO discovery!
			ScriptProjectCompiler compiler;
			const std::filesystem::path repoRoot = sourceSampleRoot.parent_path().parent_path();
			const std::filesystem::path managedDll = repoRoot / "Managed" / "TomCat.Managed" / "bin" / "Release" / "net10.0" / "TomCat.Managed.dll";
			const std::filesystem::path generatorDll = repoRoot / "Managed" / "TomCat.ScriptGenerator" / "bin" / "Release" / "net10.0" / "TomCat.ScriptGenerator.dll";
			const bool configured = (std::filesystem::exists(managedDll) && std::filesystem::exists(generatorDll))
				? compiler.Configure(project, managedDll, generatorDll)
				: compiler.Configure(project);
			if (!configured)
			{
				outErr = "ScriptProjectCompiler::Configure failed on copied sample";
				assets.Shutdown();
				return false;
			}
			const ScriptBuildResult scriptBuild = compiler.CompileNow();
			if (!scriptBuild.Succeeded)
			{
				std::ostringstream diag;
				diag << "C# script compilation failed (exit " << scriptBuild.ExitCode << "): ";
				for (const auto& d : scriptBuild.Diagnostics)
					diag << d.Code << " " << d.Message << "; ";
				outErr = diag.str();
				assets.Shutdown();
				return false;
			}
			ScriptMetadataCache liveMeta;
			std::string metaErr;
			if (!liveMeta.ParseAndReplace(scriptBuild.ManifestJson, metaErr))
			{
				outErr = "Live ScriptMetadataCache parse failed: " + metaErr;
				assets.Shutdown();
				return false;
			}
			bool foundDoorCfg = false, foundThemeCfg = false;
			for (const auto& da : liveMeta.GetDataAssets())
			{
				if (da.TypeName == "PathVillage.DoorConfig") foundDoorCfg = true;
				if (da.TypeName == "PathVillage.Themes.VillageThemeConfig") foundThemeCfg = true;
			}
			if (!foundDoorCfg || !foundThemeCfg)
			{
				outErr = "Live Roslyn ScriptManifest did not discover both PathVillage.DoorConfig and PathVillage.Themes.VillageThemeConfig";
				assets.Shutdown();
				return false;
			}

			if (!assets.CookToPackage(pakOut, entryHandle))
			{
				outErr = "CookToPackage failed on copied sample";
				assets.Shutdown();
				return false;
			}
			assets.Shutdown();
			if (!assets.MountCookedPackage(pakOut))
			{
				outErr = "MountCookedPackage failed on copied sample tcpak";
				return false;
			}

			std::vector<uint8_t> bytes;
			AssetType type = AssetType::None;
			const bool hasData = assets.ReadAssetBytes(cfgHandle, bytes, &type) && type == AssetType::DataAsset && !bytes.empty();
			Ref<Scene> world = CreateRef<Scene>();
			SceneInstanceManager mgr;
			std::string instErr;
			const auto hA = mgr.InstantiateFromSceneAsset(*world, roomHandle, { "village/a", glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f), glm::vec3(1.0f) }, instErr);
			const auto hB = mgr.InstantiateFromSceneAsset(*world, roomHandle, { "village/b", glm::vec3(20.0f, 0.0f, 10.0f), glm::vec3(0.0f), glm::vec3(1.0f) }, instErr);
			assets.UnmountCookedPackage();
			assets.Shutdown();

			if (!hasData) { outErr = "Cooked sample missing DoorConfigA.tcdata"; return false; }
			if (!hA.IsValid() || !hB.IsValid() || hA == hB) { outErr = "Cooked sample failed dual VillageRoom instantiation: " + instErr; return false; }
			return true;
		};

		// 1. Positive read-only copy validation
		const std::filesystem::path cleanCopy = scratchDir / "RealSampleCopy";
		CopySampleWithoutLibrary(sourceSampleRoot, cleanCopy);
		std::string err;
		const bool cleanOk = validateCopy(cleanCopy, scratchDir / "RealSample.tcpak", err);
		Require(cleanOk, "Read-only real PathVillage sample validation failed: " + err);

		// 2. Negative test: delete Door.tcprefab in a damaged copy -> must FAIL (never recreate!)
		const std::filesystem::path damagedCopy = scratchDir / "DamagedSampleCopy";
		CopySampleWithoutLibrary(sourceSampleRoot, damagedCopy);
		std::filesystem::remove(damagedCopy / "Assets" / "Prefabs" / "Door.tcprefab");
		std::string damagedErr;
		const bool damagedOk = validateCopy(damagedCopy, scratchDir / "DamagedSample.tcpak", damagedErr);
		Require(!damagedOk && !damagedErr.empty(),
			"Damaged sample missing Door.tcprefab MUST fail validation rather than regenerating it");
		Require(!std::filesystem::exists(damagedCopy / "Assets" / "Prefabs" / "Door.tcprefab"),
			"Validation must never recreate missing Door.tcprefab");

		// 3. Assert source Samples/PathVillage is 100% byte-for-byte untouched!
		const auto afterSnap = SnapshotSampleTree(sourceSampleRoot);
		Require(beforeSnap == afterSnap, "CRITICAL: Source Samples/PathVillage was modified during regression run!");

		std::cout << "[PASS] I0-RealSample read-only copy validation, missing-door negative check & source SHA integrity" << std::endl;
	}

	void TestI2RuntimeBatchHardeningAndSceneLifecycle(const std::filesystem::path& scratchDir)
	{
		// 1. Cross-session snapshot isolation (v1.3 Ch.04 Defect 1)
		auto& svc = RuntimeBatchService::Get();
		svc.BeginSession(100);
		svc.MapMarkers().Publish({
			MapMarkerSample{ 1.0f, 2.0f, 0.0f, 12.0f, 1u, 0xFFFFFFFFu, 11u, 0u },
			MapMarkerSample{ 3.0f, 4.0f, 0.0f, 12.0f, 2u, 0xFFFFFFFFu, 12u, 0u }
		});
		RuntimeBatchReadLease oldLease{};
		Require(svc.AcquireRead(RuntimeBatchChannelId::MapMarkers, sizeof(MapMarkerSample), 1, oldLease)
			&& oldLease.Count == 2 && oldLease.SessionId == 100,
			"Session 100 must acquire 2 markers");

		// Start Session 101 while Session 100 reader is STILL holding its lease!
		svc.BeginSession(101);
		RuntimeBatchReadLease newLease{};
		Require(svc.AcquireRead(RuntimeBatchChannelId::MapMarkers, sizeof(MapMarkerSample), 1, newLease)
			&& newLease.Count == 0 && newLease.SessionId == 101,
			"Session 101 MUST immediately observe clean 0 markers (no cross-session leak!)");
		Require(svc.ReleaseRead(RuntimeBatchChannelId::MapMarkers, newLease.LeaseToken), "Release newLease");

		// Old reader's snapshot memory must still be valid & intact until released
		const auto* oldSamples = reinterpret_cast<const MapMarkerSample*>(oldLease.Data);
		Require(oldSamples != nullptr && oldSamples[0].LookupSlot == 11u && oldSamples[1].LookupSlot == 12u,
			"Session 100 lingering lease must remain memory-safe");
		Require(svc.ReleaseRead(RuntimeBatchChannelId::MapMarkers, oldLease.LeaseToken), "Release oldLease");

		// 2. Multi-producer batch merge (v1.3 Ch.04 Defect 3)
		svc.MapMarkers().SetProducerBatch(10ULL, { MapMarkerSample{ 1.0f, 0.0f, 0, 10, 2, 0xFFFFFFFFu, 101u, 0 } });
		svc.MapMarkers().SetProducerBatch(20ULL, {
			MapMarkerSample{ 2.0f, 0.0f, 0, 10, 2, 0xFFFFFFFFu, 201u, 0 },
			MapMarkerSample{ 3.0f, 0.0f, 0, 10, 2, 0xFFFFFFFFu, 202u, 0 }
		});
		{
			RuntimeBatchChannel<MapMarkerSample>::ScopedRead rd(svc.MapMarkers());
			Require(rd.Valid() && rd.Span().size() == 3 && rd.Span()[0].LookupSlot == 101u && rd.Span()[2].LookupSlot == 202u,
				"Multi-producer batches must merge deterministically without overwriting each other");
		}
		svc.MapMarkers().RemoveProducer(10ULL);
		{
			RuntimeBatchChannel<MapMarkerSample>::ScopedRead rd(svc.MapMarkers());
			Require(rd.Valid() && rd.Span().size() == 2 && rd.Span()[0].LookupSlot == 201u,
				"Removing producer 10 must preserve producer 20's slice");
		}

		// 3. Command queue slot-reuse generation validation BEFORE dedup (v1.3 Ch.04 Defect 2)
		RuntimeBatchCommand c1{};
		c1.CommandType = 1; c1.TargetInstanceId = 1; c1.TargetGeneration = 1; c1.SequenceId = 50;
		Require(svc.Commands().Enqueue(c1), "Enqueue gen1 seq50");
		auto drained1 = svc.Commands().DrainValidated([](uint64_t id, uint32_t gen) { return id == 1 && gen == 1; });
		Require(drained1.size() == 1, "Gen 1 seq 50 must pass");

		// Slot 1 unloads and reloads as Gen 2; send stale Gen 1 seq 51 AND fresh Gen 2 seq 1
		RuntimeBatchCommand stale{};
		stale.CommandType = 1; stale.TargetInstanceId = 1; stale.TargetGeneration = 1; stale.SequenceId = 51;
		RuntimeBatchCommand reloaded{};
		reloaded.CommandType = 1; reloaded.TargetInstanceId = 1; reloaded.TargetGeneration = 2; reloaded.SequenceId = 1;
		Require(svc.Commands().Enqueue(stale) && svc.Commands().Enqueue(reloaded), "Enqueue stale & reloaded cmds");
		auto drained2 = svc.Commands().DrainValidated([](uint64_t id, uint32_t gen) { return id == 1 && gen == 2; });
		Require(drained2.size() == 1 && drained2[0].TargetGeneration == 2 && drained2[0].SequenceId == 1,
			"Stale Gen 1 must be rejected and reloaded Gen 2 Seq 1 MUST be accepted (not blocked by Gen 1 watermark!)");

		// 4. Scene runtime auto-instantiation of SceneInstanceAnchor + SplineSamples + MapMarkers publishing
		const std::filesystem::path projRoot = scratchDir / "I2RuntimeProj";
		std::filesystem::create_directories(projRoot / "Assets" / "Scenes");
		std::filesystem::create_directories(projRoot / "ProjectSettings");
		{
			std::ofstream out(projRoot / "Project.tcproj");
			out << "Project:\n  Name: I2Runtime\n  Version: 1.0.0\n  Description: \"I2 test\"\n  EditorVersion: 0.8.0\n  Template: 3D\n  AssetDirectory: Assets\nSchemaVersion: 4\n";
		}
		{
			std::ofstream out(projRoot / "ProjectSettings" / "BuildSettings.json");
			out << "{\"schemaVersion\":1,\"entrySceneHandle\":0,\"scenes\":[]}\n";
		}
		{
			std::ofstream out(projRoot / "ProjectSettings" / "PlayerSettings.json");
			out << "{\"schemaVersion\":1,\"productName\":\"I2Runtime\",\"companyName\":\"TomCat\",\"version\":\"1.0.0\",\"icon\":0,\"display\":{\"width\":1280,\"height\":720,\"windowMode\":\"Windowed\",\"resizable\":true,\"vSync\":true},\"directories\":{\"save\":\"Saves\",\"log\":\"Logs\",\"crash\":\"Crashes\"}}\n";
		}
		{
			std::ofstream out(projRoot / "ProjectSettings" / "ProjectSettings.json");
			out << "{\"schemaVersion\":2,\"tagsAndLayers\":{\"tags\":[\"Untagged\",\"Player\"],\"layerNames\":[\"Default\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\"]},\"physics2D\":{\"collisionMasks\":[65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535]}}\n";
		}

		Ref<Project> proj = Project::Load(projRoot / "Project.tcproj");
		AssetManager& assets = AssetManager::Get();
		assets.Shutdown();
		Require(assets.SetProject(proj), "I2 SetProject failed");

		Ref<Scene> roomTpl = CreateRef<Scene>();
		Entity frontDoor = roomTpl->CreateEntity("FrontDoor");
		frontDoor.AddComponent<BoxCollider3D>().Size = { 1.6f, 2.1f, 0.2f };
		frontDoor.AddComponent<MapMarkerComponent>().IconId = 2u;
		SceneSerializer roomSer(roomTpl);
		const std::filesystem::path roomPath = projRoot / "Assets" / "Scenes" / "RoomTpl.tomcat";
		roomSer.Serialize(roomPath.string());
		const AssetHandle roomHandle = assets.ImportAsset(roomPath);
		Require(static_cast<uint64_t>(roomHandle) != 0, "Import RoomTpl failed");

		Ref<Scene> host = CreateRef<Scene>();
		Entity a = host->CreateEntity("RoomAnchorA");
		host->SetWorldTransform(a, { -10.0f, 0.0f, 10.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
		auto& anchorA = a.AddComponent<SceneInstanceAnchor>();
		anchorA.TemplateScene = roomHandle;
		anchorA.PlacementKey = "village/a";

		Entity b = host->CreateEntity("RoomAnchorB");
		host->SetWorldTransform(b, { 10.0f, 0.0f, 10.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
		auto& anchorB = b.AddComponent<SceneInstanceAnchor>();
		anchorB.TemplateScene = roomHandle;
		anchorB.PlacementKey = "village/b";

		Entity road = host->CreateEntity("VillageRoad");
		auto& sp = road.AddComponent<SplinePathComponent>();
		sp.Points.push_back({ 1, { -10.0f, 0.0f, 0.0f }, { 0,0,0 }, { 0,0,4 }, 0 });
		sp.Points.push_back({ 2, { 10.0f, 0.0f, 10.0f }, { -4,0,0 }, { 0,0,0 }, 0 });

		Require(host->OnRuntimeStart(), "Host Scene::OnRuntimeStart failed");
		Require(host->GetPendingRuntimeEntityCreateCount() == 0,
			"Startup anchors must never be queued for a second dynamic activation");
		Require(host->GetSceneInstances().GetActiveInstanceCount() == 2,
			"OnRuntimeStart must auto-instantiate both SceneInstanceAnchor rooms");
		const auto hA = host->GetSceneInstances().FindByPlacementKey("village/a");
		const auto hB = host->GetSceneInstances().FindByPlacementKey("village/b");
		Require(hA.IsValid() && hB.IsValid() && hA != hB, "Both auto-instantiated room handles must be valid and distinct");
		Entity doorA = host->GetSceneInstances().ResolveEntityByName(*host, hA, "FrontDoor");
		Entity doorB = host->GetSceneInstances().ResolveEntityByName(*host, hB, "FrontDoor");
		Require(doorA && doorB && doorA.GetUUID() != doorB.GetUUID(),
			"Auto-instantiated rooms must resolve distinct FrontDoor entities");

		host->OnRuntimeStep(false);
		{
			RuntimeBatchChannel<MapMarkerSample>::ScopedRead mRd(svc.MapMarkers());
			RuntimeBatchChannel<SplineSamplePoint>::ScopedRead sRd(svc.SplineSamples());
			Require(mRd.Valid() && mRd.Span().size() == 2, "Runtime step must publish both room FrontDoor markers");
			Require(sRd.Valid() && sRd.Span().size() >= 8, "Runtime step must publish active SplinePath samples");
		}
		auto version = svc.SplineSamples().GetDataVersion();
		host->OnRuntimeStep(false);
		Require(svc.SplineSamples().GetDataVersion() == version, "Static spline must reuse its published snapshot");
		Entity parallel = host->CreateEntity("Parallel");
		auto& second = parallel.AddComponent<SplinePathComponent>();
		second.Interpolation = 0;
		second.Points = { {1, {0,0,0}}, {2, {10,0,0}} };
		road.GetComponent<SplinePathComponent>().Points[1].LocalPosition.x += 1;
		auto actor = host->CreateEntity("Runner");
		host->SetWorldTransform(actor, {6,0,0}, glm::vec3(0), glm::vec3(1));
		auto& follower = actor.AddComponent<SplineFollowerComponent>();
		follower.SplineEntity = parallel.GetUUID();
		follower.AutoMove = false;
		Require(host->SetSplineFollowing(actor.GetUUID(), true) && std::abs(follower.CurrentDistance - 6) < 0.001f,
			"Follow toggle must resume at the closest point");
		host->OnRuntimeStep(false);
		Require(follower.CurrentDistance > 6 && actor.ReadComponent<Transform>()._Translation.x > 6
			&& host->SetSplineFollowing(actor.GetUUID(), false) && !follower.AutoMove, "Toggle must control real movement");
		RuntimeBatchChannel<SplineSamplePoint>::ScopedRead oldRoutes(svc.SplineSamples());
		Require(oldRoutes.Lease().Ranges && oldRoutes.Lease().Ranges->size() == 2 &&
			svc.SplineSamples().GetDataVersion() == version + 1, "Two modified paths must publish once with two ranges");
		Require(oldRoutes.Lease().Ranges->at(1).Offset == oldRoutes.Lease().Ranges->at(0).Count,
			"The next route must begin at a distinct sample boundary");
		second.Enabled = false;
		host->OnRuntimeStep(false);
		Require(svc.SplineSamples().GetActiveCount() < oldRoutes.Span().size() && oldRoutes.Lease().Ranges->size() == 2,
			"Disabling a route must retire only that range without invalidating prior leases");
		host->DestroyEntity(road);
		host->OnRuntimeStep(false);
		Require(svc.SplineSamples().GetActiveCount() == 0, "Deleted spline must disappear on next fixed step");
		SceneInstanceSpawnOptions dynamicOptions;
		dynamicOptions.PlacementKey = "village/dynamic";
		std::string dynamicError;
		auto dyn = host->GetSceneInstances().InstantiateFromSceneTemplate(*host, *roomTpl, roomHandle, dynamicOptions, dynamicError);
		Require(dyn.IsValid() && host->GetPendingRuntimeEntityCreateCount() != 0, "Dynamic rooms must still queue activation");
		host->OnRuntimeStep(false);
		auto dynamicRoot = host->GetSceneInstances().FindRecord(dyn)->RootEntityUUID;
		Require(host->GetPendingRuntimeEntityCreateCount() == 0 && host->GetSceneInstances().RequestUnload(dyn, true)
			&& !host->GetSceneInstances().IsAlive(dyn) && host->FindEntityByUUID(dynamicRoot),
			"Managed unload must expire the handle immediately and defer destruction");
		host->FlushPendingRuntimeEntityCreates();
		Require(!host->FindEntityByUUID(dynamicRoot), "A safe point with no pending creates must still flush unloads");
		std::cout << "[PASS] Startup and dynamic activation, follower toggle, cache invalidation and route boundaries" << std::endl;
		Require(host->GetSceneInstances().UnloadInstance(*host, hA, true), "Unload room A during runtime");
		Require(!host->GetSceneInstances().IsAlive(hA) && host->GetSceneInstances().IsAlive(hB),
			"Unloading room A must leave room B alive");

		host->OnRuntimeStop();
		Require(host->GetSceneInstances().GetActiveInstanceCount() == 0 && svc.MapMarkers().IsRetiring(),
			"OnRuntimeStop must clear all SceneInstances and retire RuntimeBatchService");
		assets.Shutdown();

		std::cout << "[PASS] I2 RuntimeBatch hardening (snapshot isolation, gen-reuse cmd validation, multi-producer merge) & Scene runtime lifecycle" << std::endl;
	}

	void TestI3SplineComponentAndRealPrefabInstancing(const std::filesystem::path& scratchDir)
	{
		const std::filesystem::path projRoot = scratchDir / "I3SplineProj";
		std::filesystem::create_directories(projRoot / "Assets" / "Prefabs");
		std::filesystem::create_directories(projRoot / "Assets" / "Scenes");
		std::filesystem::create_directories(projRoot / "ProjectSettings");
		{
			std::ofstream out(projRoot / "Project.tcproj");
			out << "Project:\n  Name: I3Spline\n  Version: 1.0.0\n  Description: \"I3 test\"\n  EditorVersion: 0.8.0\n  Template: 3D\n  AssetDirectory: Assets\nSchemaVersion: 4\n";
		}
		{
			std::ofstream out(projRoot / "ProjectSettings" / "BuildSettings.json");
			out << "{\"schemaVersion\":1,\"entrySceneHandle\":0,\"scenes\":[]}\n";
		}
		{
			std::ofstream out(projRoot / "ProjectSettings" / "PlayerSettings.json");
			out << "{\"schemaVersion\":1,\"productName\":\"I3Spline\",\"companyName\":\"TomCat\",\"version\":\"1.0.0\",\"icon\":0,\"display\":{\"width\":1280,\"height\":720,\"windowMode\":\"Windowed\",\"resizable\":true,\"vSync\":true},\"directories\":{\"save\":\"Saves\",\"log\":\"Logs\",\"crash\":\"Crashes\"}}\n";
		}
		{
			std::ofstream out(projRoot / "ProjectSettings" / "ProjectSettings.json");
			out << "{\"schemaVersion\":2,\"tagsAndLayers\":{\"tags\":[\"Untagged\"],\"layerNames\":[\"Default\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\",\"\"]},\"physics2D\":{\"collisionMasks\":[65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535,65535]}}\n";
		}

		Ref<Project> proj = Project::Load(projRoot / "Project.tcproj");
		AssetManager& assets = AssetManager::Get();
		assets.Shutdown();
		Require(assets.SetProject(proj), "I3 SetProject failed");

		// Save a real multi-entity LampPost.tcprefab with visible MeshComponent children
		Ref<Scene> lampStage = CreateRef<Scene>();
		Entity lampRoot = lampStage->CreateEntity("LampPost");
		Entity pole = lampStage->CreateEntity("Pole");
		lampStage->SetParent(pole, lampRoot);
		lampStage->SetLocalTransform(pole, { 0.0f, 1.3f, 0.0f }, glm::vec3(0.0f), { 0.16f, 2.6f, 0.16f });
		pole.AddComponent<MeshComponent>().PrimitiveType = 5; // Cylinder
		Entity lantern = lampStage->CreateEntity("Lantern");
		lampStage->SetParent(lantern, lampRoot);
		lampStage->SetLocalTransform(lantern, { 0.0f, 2.75f, 0.0f }, glm::vec3(0.0f), { 0.4f, 0.4f, 0.4f });
		lantern.AddComponent<MeshComponent>().PrimitiveType = 1; // Cube
		AssetHandle lampPrefabHandle(0);
		Require(PrefabArchiveCodec::SaveSubtree(lampStage, lampRoot, projRoot / "Assets" / "Prefabs" / "LampPost.tcprefab", &lampPrefabHandle)
			&& static_cast<uint64_t>(lampPrefabHandle) != 0, "Save LampPost.tcprefab failed");

		// Build scene with SplinePathComponent + serialize/deserialize YAML roundtrip
		Ref<Scene> srcScene = CreateRef<Scene>();
		Entity road = srcScene->CreateEntity("RoadSpline");
		auto& sp = road.AddComponent<SplinePathComponent>();
		sp.Interpolation = 1;
		sp.InstancerPrefab = lampPrefabHandle;
		sp.GeneratorId = "RoadLamps";
		sp.Spacing = 6.0f;
		sp.Points.push_back({ 1, { 0.0f, 0.0f, 0.0f }, { 0,0,0 }, { 0,0,4 }, 0.0f });
		sp.Points.push_back({ 2, { 0.0f, 0.0f, 18.0f }, { 0,0,-4 }, { 0,0,0 }, 0.0f });
		sp.Events.push_back({ 10, "MidpointEvent", 9.0f, 0, true });

		const std::filesystem::path scenePath = projRoot / "Assets" / "Scenes" / "SplineRoundtrip.tomcat";
		{
			SceneSerializer ser(srcScene);
			ser.Serialize(scenePath.string());
		}

		Ref<Scene> loadedScene = CreateRef<Scene>();
		{
			SceneSerializer ser(loadedScene);
			Require(ser.Deserialize(scenePath.string()), "Deserialize SplineRoundtrip.tomcat failed");
		}
		Entity loadedRoad = loadedScene->FindEntityByUUID(road.GetUUID());
		Require(loadedRoad && loadedRoad.HasComponent<SplinePathComponent>(), "Loaded scene missing SplinePathComponent");
		auto& loadedSp = loadedRoad.GetComponent<SplinePathComponent>();
		Require(loadedSp.Points.size() == 2 && loadedSp.Events.size() == 1 && loadedSp.Events[0].Name == "MidpointEvent"
			&& loadedSp.InstancerPrefab == lampPrefabHandle,
			"SplinePathComponent YAML roundtrip must preserve points, events, and InstancerPrefab");

		// Real Prefab instancing along the spline
		Entity handPlaced = loadedScene->CreateEntity("HandPlacedRock");
		SplinePath evaluated = SplinePath::FromComponent(loadedSp, loadedRoad.ReadComponent<Transform>());
		const auto slots = evaluated.ComputeFixedSpacingPlacements(loadedSp.GeneratorId, loadedSp.Spacing, 2.0f, true);
		Require(slots.size() >= 3, "Expected >=3 lamp placement slots");
		std::string err;
		Require(evaluated.RebuildGeneratedPrefabs(*loadedScene, loadedSp.InstancerPrefab, loadedSp.GeneratorId,
			slots, loadedSp.GeneratedEntities, err), "Real Prefab spline instancing failed: " + err);
		Require(loadedSp.GeneratedEntities.size() == slots.size(), "Generated entity count must match slots");
		Entity firstLamp = loadedScene->FindEntityByUUID(loadedSp.GeneratedEntities.front());
		Require(firstLamp && loadedScene->GetChildrenUUIDs(firstLamp).size() == 2,
			"Instantiated LampPost must contain real Pole and Lantern child entities (not an empty stub!)");

		// Negative test: invalid prefab handle MUST fail and keep prior generated entities + hand-placed entities intact!
		const std::vector<UUID> prevGenerated = loadedSp.GeneratedEntities;
		std::string failErr;
		Require(!evaluated.RebuildGeneratedPrefabs(*loadedScene, AssetHandle(999999999ULL), loadedSp.GeneratorId,
			slots, loadedSp.GeneratedEntities, failErr) && !failErr.empty(),
			"Invalid InstancerPrefab handle must fail cleanly");
		Require(loadedSp.GeneratedEntities == prevGenerated
			&& loadedScene->FindEntityByUUID(prevGenerated.front())
			&& loadedScene->FindEntityByUUID(handPlaced.GetUUID()),
			"Failed prefab rebuild must preserve existing generated and hand-placed entities");

		assets.Shutdown();
		std::cout << "[PASS] I3 SplinePathComponent YAML roundtrip, real .tcprefab instancing & failure rollback" << std::endl;
	}

	void TestLoopCrossings()
	{
		SplinePath path;
		path.Interpolation = SplineInterpolation::Linear;
		path.AddPoint({0,0,0});
		path.AddPoint({10,0,0});
		path.RebuildArcLengthTable();
		path.Events = { {1,"end",9.5f,SplineEventDirection::Forward,false},
			{2,"start",0.5f,SplineEventDirection::Forward,false},
			{3,"back",9.5f,SplineEventDirection::Backward,false},
			{4,"once",0,SplineEventDirection::Forward,true} };
		std::unordered_set<std::string> seen;
		const auto laps = path.CollectLoopEvents(9, 12, "loop", seen);
		Require(laps.size() == 5 && laps.front().Name == "end" && laps[1].Name == "once"
			&& laps[2].Name == "start" && laps.back().Name == "start", "Forward seam order and one-shot dedup");
		const auto reverse = path.CollectLoopEvents(1, -2, "loop", seen);
		Require(reverse.size() == 1 && reverse[0].Name == "back", "Backward seam must preserve travel direction");
		std::cout << "[PASS] Forward, reverse and multiple-lap event delivery" << std::endl;
	}

	void TestI4UIMapViewClickAndPerfBenchmark()
	{
		// 1. Live UIMapViewComponent click inside Circle mask enqueues RuntimeBatchCommand & rejects corners
		RuntimeBatchService::Get().BeginSession(404);
		Ref<Scene> scene = CreateRef<Scene>();
		Entity player = scene->CreateEntity("Player");
		scene->SetWorldTransform(player, { 0.0f, 0.0f, 0.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
		player.AddComponent<MapMarkerComponent>().IconId = 1u;

		Entity roomTarget = scene->CreateEntity("RoomBMarker");
		scene->SetWorldTransform(roomTarget, { 10.0f, 0.0f, 5.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
		auto& rm = roomTarget.AddComponent<MapMarkerComponent>();
		rm.IconId = 5u;
		rm.ClampToEdge = true;

		Entity canvas = scene->CreateEntity("HUDCanvas");
		auto& c = canvas.AddComponent<Canvas>();
		c.ScaleMode = CanvasScaleMode::ConstantPixelSize;
		canvas.AddComponent<UIEventSystem>();

		Entity mask = scene->CreateEntity("MinimapMask");
		scene->SetParent(mask, canvas);
		auto& mRect = mask.AddComponent<RectTransform>();
		mRect.SizeDelta = { 200.0f, 200.0f };
		mRect.ClipChildren = true;
		mRect.MaskShape = UIMaskShape::Circle;

		Entity mapEnt = scene->CreateEntity("MinimapView");
		scene->SetParent(mapEnt, mask);
		auto& mvRect = mapEnt.AddComponent<RectTransform>();
		mvRect.SizeDelta = { 200.0f, 200.0f };
		auto& mv = mapEnt.AddComponent<UIMapViewComponent>();
		mv.FollowTargetEntity = player.GetUUID();
		mv.PixelsPerMeter = 4.0f;

		const RuntimeUILayoutSnapshot layout = RuntimeUISystem::BuildLayout(*scene, 1280, 720, 96.0f);
		const UIRect rect = layout.Rectangles.at(mapEnt.GetUUID());
		const glm::vec2 cornerPt{ rect.X + 4.0f, 720.0f - (rect.Y + 4.0f) };
		const glm::vec2 centerPt{ rect.X + rect.Width * 0.5f + 40.0f, 720.0f - (rect.Y + rect.Height * 0.5f + 20.0f) };

		auto click = [&](glm::vec2 pt)
		{
			RuntimeUIInputFrame down{};
			down.PointerPosition = pt;
			down.MousePressed = true;
			RuntimeUISystem::UpdateWithInput(*scene, 1280, 720, 96.0f, down);
			RuntimeUIInputFrame up{};
			up.PointerPosition = pt;
			up.MouseReleased = true;
			RuntimeUISystem::UpdateWithInput(*scene, 1280, 720, 96.0f, up);
		};

		// Corner outside circular mask -> must NOT register click
		click(cornerPt);
		Require(mv.ClickSerial == 0, "Corner click outside circular UIMapView mask must be rejected");

		// Valid click at (+40px, +20px) from center at 4 px/m -> world (+10, +5) hitting RoomBMarker!
		click(centerPt);
		Require(mv.ClickSerial == 1 && mv.LastClickedTargetId == static_cast<uint64_t>(roomTarget.GetUUID()),
			"Valid UIMapView click must update ClickSerial and resolve RoomBMarker target ID");
		const auto cmds = RuntimeBatchService::Get().Commands().DrainDeduplicated();
		Require(cmds.size() == 1 && cmds[0].CommandType == 101u && cmds[0].TargetInstanceId == static_cast<uint64_t>(roomTarget.GetUUID()),
			"UIMapView click must enqueue validated RuntimeBatchCommand");

		Entity anchor = scene->CreateEntity("MapAnchorXY");
		auto& calibration = anchor.AddComponent<MapAnchorComponent>();
		calibration.ProjectionPlane = 1;
		calibration.CalibrationMode = 1;
		mv.AnchorEntity = anchor.GetUUID();
		scene->SetWorldTransform(roomTarget, {10,5,-40}, glm::vec3(0), glm::vec3(1));
		Require(scene->OnRuntimeStart(), "Start real UI map runtime");
		scene->TickRuntimeInstancesAndBatches(1.0f/60);
		click(centerPt);
		Require(mv.LastClickedTargetId == static_cast<uint64_t>(roomTarget.GetUUID()),
			"XY batch click must preserve the entire UUID and use world Y, not Z");
		scene->TickRuntimeInstancesAndBatches(1.0f/60);
		RuntimeBatchCommand delivered{};
		Require(scene->TakeRuntimeCommand(delivered) && delivered.CommandType == 101 &&
			delivered.TargetInstanceId == static_cast<uint64_t>(roomTarget.GetUUID()) &&
			!scene->TakeRuntimeCommand(delivered), "Gameplay inbox must deliver exactly once after validation");
		click(centerPt);
		scene->TickRuntimeInstancesAndBatches(1.0f/60);
		scene->DestroyEntity(roomTarget);
		Require(!scene->TakeRuntimeCommand(delivered), "Unloaded marker must not receive a delayed command");
		scene->OnRuntimeStop();
		RuntimeBatchService::Get().BeginSession(405);
		std::cout << "[PASS] XY live map lookup, gameplay dispatch and stale click rejection" << std::endl;

		// 2. CPU performance benchmark: 100 / 1,000 / 10,000 markers projection + RuntimeBatch publish
		UIMapViewConfig benchCfg;
		benchCfg.WorldCenter = { 0.0f, 0.0f };
		benchCfg.WidgetCenter = { 100.0f, 100.0f };
		benchCfg.WidgetSize = { 200.0f, 200.0f };
		benchCfg.PixelsPerMeter = 2.0f;
		benchCfg.MaskShape = UIMaskShape::Circle;

		for (size_t count : { size_t(100), size_t(1000), size_t(10000) })
		{
			std::vector<UIMapTrackedMarker> markers(count);
			for (size_t i = 0; i < count; ++i)
			{
				markers[i].TargetId = i + 1;
				markers[i].WorldPos = { static_cast<float>((i % 100) - 50), static_cast<float>((i / 100) - 50) };
				markers[i].ClampToEdgeWhenOutside = (i % 20 == 0);
				markers[i].Visible = true;
			}
			const auto t0 = std::chrono::steady_clock::now();
			const auto proj = UIMapSystem::ProjectMarkers(benchCfg, markers);
			UIMapSystem::PublishMarkersToRuntimeBatch(markers);
			const auto t1 = std::chrono::steady_clock::now();
			const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
			Require(!proj.empty(), "Benchmark markers produced empty projection");
			std::cout << "  [PERF] UIMapSystem " << count << " markers project+publish: "
				<< std::fixed << std::setprecision(3) << ms << " ms (" << proj.size() << " visible)" << std::endl;
		}
		std::cout << "[PASS] I4 UIMapView click-command dispatch & 100/1000/10000 marker benchmark" << std::endl;
	}

	void TestE4MultiNamespaceScriptMetadataCache()
	{
		const std::string manifest = R"JSON({
			"version": 1,
			"scripts": [],
			"scriptableObjects": [
				{
					"typeName": "PathVillage.DoorConfig",
					"menuName": "PathVillage/Door Config",
					"fileName": "DoorConfig",
					"order": 1,
					"fields": [
						{ "id": "00000000000000000000000000000001", "name": "OpenSpeed", "type": "Float" },
						{ "id": "00000000000000000000000000000002", "name": "LockedByDefault", "type": "Bool" }
					]
				},
				{
					"typeName": "PathVillage.Themes.VillageThemeConfig",
					"menuName": "PathVillage/Theme Config",
					"fileName": "VillageTheme",
					"order": 2,
					"fields": [
						{ "id": "00000000000000000000000000000003", "name": "PaletteName", "type": "String" },
						{ "id": "00000000000000000000000000000004", "name": "LampSpacingMeters", "type": "Int32" }
					]
				}
			]
		})JSON";

		ScriptMetadataCache cache;
		std::string err;
		Require(cache.ParseAndReplace(manifest, err), "ScriptMetadataCache::ParseAndReplace failed: " + err);
		const auto& das = cache.GetDataAssets();
		Require(das.size() == 2, "Expected 2 discovered ScriptableObject types");
		Require(das[0].TypeName == "PathVillage.DoorConfig" && das[0].MenuName == "PathVillage/Door Config" && das[0].Fields.size() == 2,
			"First SO metadata mismatch");
		Require(das[1].TypeName == "PathVillage.Themes.VillageThemeConfig" && das[1].MenuName == "PathVillage/Theme Config" && das[1].Fields.size() == 2,
			"Second SO metadata mismatch across separate namespace");
		std::cout << "[PASS] E4 ScriptMetadataCache dynamic multi-namespace ScriptableObject discovery" << std::endl;
	}

	// Explicit opt-in tool (--author-sample <dir>) to author real playable PathVillage assets
	// cleanly via engine serializers. NEVER called during normal regression runs!
	void AuthorRealPathVillageSample(const std::filesystem::path& sampleRoot)
	{
		std::filesystem::create_directories(sampleRoot / "Assets" / "Data");
		std::filesystem::create_directories(sampleRoot / "Assets" / "Prefabs");
		std::filesystem::create_directories(sampleRoot / "Assets" / "Scenes");

		std::string err;
		Require(ScriptableObjectDraft::CreateNewFile(sampleRoot / "Assets" / "Data" / "DoorConfigA.tcdata",
			"PathVillage.DoorConfig", "DoorConfigA", {
				{ "OpenSpeed", DataAssetFieldKind::Double, 2.5 },
				{ "LockedByDefault", DataAssetFieldKind::Bool, false },
				{ "IconAssetHandle", DataAssetFieldKind::Int64, int64_t(0) }
			}, err), "Create DoorConfigA failed: " + err);
		Require(ScriptableObjectDraft::CreateNewFile(sampleRoot / "Assets" / "Data" / "DoorConfigB.tcdata",
			"PathVillage.DoorConfig", "DoorConfigB", {
				{ "OpenSpeed", DataAssetFieldKind::Double, 1.5 },
				{ "LockedByDefault", DataAssetFieldKind::Bool, true },
				{ "IconAssetHandle", DataAssetFieldKind::Int64, int64_t(0) }
			}, err), "Create DoorConfigB failed: " + err);
		Require(ScriptableObjectDraft::CreateNewFile(sampleRoot / "Assets" / "Data" / "DefaultTheme.tcdata",
			"PathVillage.Themes.VillageThemeConfig", "DefaultTheme", {
				{ "PaletteName", DataAssetFieldKind::String, std::string("GoldenDusk") },
				{ "AmbientIntensity", DataAssetFieldKind::Double, 0.85 },
				{ "LampSpacingMeters", DataAssetFieldKind::Int64, int64_t(8) },
				{ "EnableFog", DataAssetFieldKind::Bool, true }
			}, err), "Create DefaultTheme failed: " + err);

		Ref<Project> project = Project::Load(sampleRoot / "Project.tcproj");
		Require(project != nullptr, "Failed loading Project.tcproj in --author-sample");
		AssetManager& assets = AssetManager::Get();
		assets.Shutdown();
		Require(assets.SetProject(project), "SetProject failed in --author-sample");

		const AssetHandle doorScriptHandle = assets.ImportAsset(sampleRoot / "Assets" / "Scripts" / "DoorController.cs");
		const AssetHandle playerScriptHandle = assets.ImportAsset(sampleRoot / "Assets" / "Scripts" / "PlayerMover.cs");
		Require(static_cast<uint64_t>(doorScriptHandle) != 0 && static_cast<uint64_t>(playerScriptHandle) != 0,
			"Failed importing PathVillage C# scripts");

		auto addDoorAssembly = [&](Ref<Scene>& scene, const std::string& rootName, const glm::vec3& pos) -> Entity
		{
			Entity doorRoot = scene->CreateEntity(rootName);
			scene->SetWorldTransform(doorRoot, pos, glm::vec3(0.0f), glm::vec3(1.0f));
			auto& marker = doorRoot.AddComponent<MapMarkerComponent>();
			marker.IconId = 2u;
			marker.Color = { 0.95f, 0.75f, 0.25f, 1.0f };
			marker.IconSize = 14.0f;

			// Left, Right, Top frame pillars (NO collider spanning the opening!)
			auto makePart = [&](const std::string& name, const glm::vec3& localPos, const glm::vec3& scale,
				int32_t prim, bool collider, bool isTrigger) -> Entity
			{
				Entity p = scene->CreateEntity(name);
				scene->SetParent(p, doorRoot);
				scene->SetLocalTransform(p, localPos, glm::vec3(0.0f), scale);
				if (prim > 0)
				{
					auto& mesh = p.AddComponent<MeshComponent>();
					mesh.PrimitiveType = prim;
					mesh.Color = name == "DoorLeaf" ? glm::vec4(0.11f, 0.58f, 0.65f, 1.0f) : glm::vec4(0.22f, 0.1f, 0.04f, 1.0f);
				}
				if (collider)
				{
					auto& bc = p.AddComponent<BoxCollider3D>();
					bc.Size = { 1.0f, 1.0f, 1.0f };
					bc.IsTrigger = isTrigger;
				}
				return p;
			};

			(void)makePart("DoorFrameLeft",  { -0.95f, 1.20f, 0.0f }, { 0.25f, 2.40f, 0.35f }, 1, true, false);
			(void)makePart("DoorFrameRight", {  0.95f, 1.20f, 0.0f }, { 0.25f, 2.40f, 0.35f }, 1, true, false);
			(void)makePart("DoorFrameTop",   {  0.00f, 2.35f, 0.0f }, { 2.15f, 0.25f, 0.35f }, 1, true, false);
			(void)makePart("DoorLeaf",       {  0.00f, 1.08f, 0.0f }, { 1.60f, 2.15f, 0.18f }, 1, true, false);
			(void)makePart("InteractionTrigger", { 0.0f, 1.10f, 0.0f }, { 2.80f, 2.20f, 2.80f }, 0, true, true);

			auto& scripts = doorRoot.AddComponent<CSharpScripts>();
			CSharpScriptEntry entry;
			entry.ScriptAsset = doorScriptHandle;
			entry.LastKnownClassName = "PathVillage.DoorController";
			scripts.Scripts.push_back(std::move(entry));
			return doorRoot;
		};

		// 1. Save real playable Door.tcprefab
		AssetHandle doorPrefabHandle(0);
		{
			Ref<Scene> doorStage = CreateRef<Scene>();
			Entity doorRoot = addDoorAssembly(doorStage, "Door", glm::vec3(0.0f));
			Require(PrefabArchiveCodec::SaveSubtree(doorStage, doorRoot,
				sampleRoot / "Assets" / "Prefabs" / "Door.tcprefab", &doorPrefabHandle),
				"Failed saving Door.tcprefab");
		}

		// 2. Save real visible LampPost.tcprefab for Spline instancing
		AssetHandle lampPrefabHandle(0);
		{
			Ref<Scene> lampStage = CreateRef<Scene>();
			Entity lampRoot = lampStage->CreateEntity("LampPost");
			Entity pole = lampStage->CreateEntity("Pole");
			lampStage->SetParent(pole, lampRoot);
			lampStage->SetLocalTransform(pole, { 0.0f, 1.3f, 0.0f }, glm::vec3(0.0f), { 0.16f, 2.6f, 0.16f });
			pole.AddComponent<MeshComponent>().PrimitiveType = 5; // Cylinder
			pole.GetComponent<MeshComponent>().Color = glm::vec4(0.13f, 0.09f, 0.07f, 1.0f);
			Entity lantern = lampStage->CreateEntity("Lantern");
			lampStage->SetParent(lantern, lampRoot);
			lampStage->SetLocalTransform(lantern, { 0.0f, 2.75f, 0.0f }, glm::vec3(0.0f), { 0.42f, 0.42f, 0.42f });
			lantern.AddComponent<MeshComponent>().PrimitiveType = 1; // Cube
			lantern.GetComponent<MeshComponent>().Color = glm::vec4(1.0f, 0.65f, 0.1f, 1.0f);
			lantern.GetComponent<MeshComponent>().Emission = {1, 0.5f, 0.1f, 1};
			lantern.GetComponent<MeshComponent>().EmissionIntensity = 2.0f;
			Require(PrefabArchiveCodec::SaveSubtree(lampStage, lampRoot,
				sampleRoot / "Assets" / "Prefabs" / "LampPost.tcprefab", &lampPrefabHandle),
				"Failed saving LampPost.tcprefab");
		}

		// 3. Author real repeatable VillageRoom.tomcat (NO HealthComponent, NO Primary Camera!)
		const std::filesystem::path roomPath = sampleRoot / "Assets" / "Scenes" / "VillageRoom.tomcat";
		{
			Ref<Scene> roomScene = CreateRef<Scene>();
			roomScene->SetSceneName("VillageRoom");
			auto makeWall = [&](const std::string& name, const glm::vec3& pos, const glm::vec3& scale)
			{
				Entity e = roomScene->CreateEntity(name);
				roomScene->SetWorldTransform(e, pos, glm::vec3(0.0f), scale);
				e.AddComponent<MeshComponent>().PrimitiveType = 1;
				e.GetComponent<MeshComponent>().CastShadows = name != "RoomFloor";
				e.GetComponent<MeshComponent>().Color = name == "RoomFloor" ? glm::vec4(0.62f, 0.45f, 0.28f, 1.0f) : glm::vec4(0.88f, 0.78f, 0.54f, 1.0f);
				e.AddComponent<BoxCollider3D>().Size = { 1.0f, 1.0f, 1.0f };
			};
			makeWall("RoomFloor",     {  0.0f, -0.1f, 0.0f }, { 6.0f, 0.25f, 6.0f });
			makeWall("RoomWallBack",  {  0.0f,  1.50f,  2.9f }, { 6.0f, 3.00f, 0.25f });
			makeWall("RoomWallLeft",  { -2.9f,  1.50f,  0.0f }, { 0.25f, 3.00f, 6.0f });
			makeWall("RoomWallRight", {  2.9f,  1.50f,  0.0f }, { 0.25f, 3.00f, 6.0f });
			(void)addDoorAssembly(roomScene, "FrontDoor", { 0.0f, 0.0f, -2.85f });

			Entity roomMarker = roomScene->CreateEntity("RoomMarker");
			roomScene->SetWorldTransform(roomMarker, { 0.0f, 0.5f, 0.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
			auto& rm = roomMarker.AddComponent<MapMarkerComponent>();
			rm.IconId = 5u;
			rm.Color = { 0.30f, 0.85f, 0.95f, 1.0f };
			rm.ClampToEdge = true;

			SceneSerializer ser(roomScene);
			ser.Serialize(roomPath.string());
		}
		const AssetHandle roomHandle = assets.ImportAsset(roomPath);
		Require(static_cast<uint64_t>(roomHandle) != 0, "Import VillageRoom.tomcat failed");

		// 4. Author full playable PathVillageMain.tomcat
		const std::filesystem::path mainPath = sampleRoot / "Assets" / "Scenes" / "PathVillageMain.tomcat";
		{
			Ref<Scene> mainScene = CreateRef<Scene>();
			mainScene->SetSceneName("PathVillageMain");

			Entity cam = mainScene->CreateEntity("MainCamera");
			mainScene->SetWorldTransform(cam, { 0.0f, 24.0f, -12.0f }, { 0.785398185f, 0.0f, 0.0f }, glm::vec3(1.0f));
			auto& camera = cam.AddComponent<C_Camera>();
			camera.Primary = true;
			Require(camera._Camera.SetOrthographic(13.5f, 0.0f, 1000.0f), "Village camera projection");

			Entity sun = mainScene->CreateEntity("SunLight");
			mainScene->SetWorldTransform(sun, { 0.0f, 20.0f, 0.0f }, { 0.78f, 0.45f, 0.0f }, glm::vec3(1.0f));
			auto& light = sun.AddComponent<Light3D>();
			light.Type = 0; // Directional
			light.Intensity = 2.0f;

			Entity ground = mainScene->CreateEntity("VillageGround");
			mainScene->SetWorldTransform(ground, { 0.0f, -0.25f, 10.0f }, glm::vec3(0.0f), { 80.0f, 0.5f, 80.0f });
			ground.AddComponent<MeshComponent>().PrimitiveType = 1;
			ground.GetComponent<MeshComponent>().CastShadows = false;
			ground.GetComponent<MeshComponent>().Color = glm::vec4(0.12f, 0.32f, 0.24f, 1.0f);
			ground.AddComponent<BoxCollider3D>().Size = { 1.0f, 1.0f, 1.0f };

			// Spline Road connecting spawn -> Room_A -> Checkpoint -> Room_B
			Entity road = mainScene->CreateEntity("VillageRoad");
			auto& line = road.AddComponent<LineRenderer>();
			line.WorldSpace = true;
			line._Color = {1, 0.75f, 0.25f, 1};
			line.Width = 4;
			line.Start = line.End = glm::vec3(0);
			auto& sp = road.AddComponent<SplinePathComponent>();
			sp.Interpolation = 1;
			sp.Closed = false;
			sp.SubdivisionsPerSegment = 24;
			sp.PublishToRuntimeBatch = true;
			sp.ShowInMinimap = true;
			sp.InstancerPrefab = lampPrefabHandle;
			sp.GeneratorId = "VillageLamps";
			sp.Spacing = 8.0f;
			sp.LateralOffset = 2.8f;
			sp.AlignToTangent = true;
			sp.Points.push_back({ 1, {  0.0f, 0.0f,  0.0f }, {  0.0f, 0.0f, -2.0f }, { -3.0f, 0.0f,  4.0f }, 0.0f });
			sp.Points.push_back({ 2, { -10.0f, 0.0f, 10.0f }, {  0.0f, 0.0f, -4.0f }, {  4.0f, 0.0f,  4.0f }, 0.0f });
			sp.Points.push_back({ 3, {  12.0f, 0.0f, 16.0f }, { -5.0f, 0.0f, -2.0f }, {  2.0f, 0.0f,  2.0f }, 0.0f });
			sp.Events.push_back({ 1, "MidRoadCheckpoint", 16.0f, 0, true });

			// Instantiate real LampPost prefabs along VillageRoad
			SplinePath evaluatedRoad = SplinePath::FromComponent(sp, road.ReadComponent<Transform>());
			const auto lampSlots = evaluatedRoad.ComputeFixedSpacingPlacements(sp.GeneratorId, sp.Spacing, sp.LateralOffset, true);
			std::string lampErr;
			Require(evaluatedRoad.RebuildGeneratedPrefabs(*mainScene, lampPrefabHandle, sp.GeneratorId, lampSlots, sp.GeneratedEntities, lampErr),
				"Failed generating LampPost prefabs along VillageRoad: " + lampErr);

			// Player with CharacterController3D, PlayerMover, SplineFollower (toggleable via F), and MapMarker
			Entity player = mainScene->CreateEntity("Player");
			player.GetComponent<EntityMetadata>().GameplayTag = "Player";
			mainScene->SetWorldTransform(player, { 0.0f, 1.0f, 0.0f }, glm::vec3(0.0f), { 0.7f, 1.8f, 0.7f });
			player.AddComponent<MeshComponent>().PrimitiveType = 4; // Capsule
			player.GetComponent<MeshComponent>().Color = glm::vec4(0.95f, 0.18f, 0.06f, 1.0f);
			player.AddComponent<CharacterController3D>();
			auto& pm = player.AddComponent<CSharpScripts>();
			CSharpScriptEntry pmEntry;
			pmEntry.ScriptAsset = playerScriptHandle;
			pmEntry.LastKnownClassName = "PathVillage.PlayerMover";
			pm.Scripts.push_back(std::move(pmEntry));
			auto& follower = player.AddComponent<SplineFollowerComponent>();
			follower.SplineEntity = road.GetUUID();
			follower.PlacementKey = "player/main";
			follower.Speed = 5.0f;
			follower.HeightOffset = 1.0f;
			follower.AutoMove = false;
			auto& playerMarker = player.AddComponent<MapMarkerComponent>();
			playerMarker.IconId = 1u;
			playerMarker.Color = { 0.25f, 1.0f, 0.45f, 1.0f };
			playerMarker.IconSize = 14.0f;
			playerMarker.FollowEntityHeading = true;

			// Room_A and Room_B SceneInstanceAnchors pointing to the SAME VillageRoom.tomcat template!
			Entity roomA = mainScene->CreateEntity("Room_A");
			mainScene->SetWorldTransform(roomA, { -10.0f, 0.0f, 14.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
			auto& anchorA = roomA.AddComponent<SceneInstanceAnchor>();
			anchorA.TemplateScene = roomHandle;
			anchorA.PlacementKey = "village/a";

			Entity roomB = mainScene->CreateEntity("Room_B");
			mainScene->SetWorldTransform(roomB, { 12.0f, 0.0f, 20.0f }, glm::vec3(0.0f), glm::vec3(1.0f));
			auto& anchorB = roomB.AddComponent<SceneInstanceAnchor>();
			anchorB.TemplateScene = roomHandle;
			anchorB.PlacementKey = "village/b";

			// Map calibration anchor (XZ plane)
			Entity mapAnchor = mainScene->CreateEntity("MapAnchor");
			auto& ma = mapAnchor.AddComponent<MapAnchorComponent>();
			ma.ProjectionPlane = 0;
			ma.WorldPointA = { -40.0f, -20.0f };
			ma.MapUVA = { 0.0f, 0.0f };
			ma.WorldPointB = { 40.0f, 50.0f };
			ma.MapUVB = { 1.0f, 1.0f };

			// HUD Canvas + Circular-Masked UIMapView (zero extra scene camera!)
			Entity hudCanvas = mainScene->CreateEntity("HUDCanvas");
			auto& canvasComp = hudCanvas.AddComponent<Canvas>();
			canvasComp.ScaleMode = CanvasScaleMode::ScaleWithScreenSize;
			canvasComp.ReferenceResolution = { 1280.0f, 720.0f };
			canvasComp.ScaleWithDPI = false;
			hudCanvas.AddComponent<UIEventSystem>();

			Entity minimapMask = mainScene->CreateEntity("MinimapMask");
			mainScene->SetParent(minimapMask, hudCanvas);
			auto& mmRect = minimapMask.AddComponent<RectTransform>();
			mmRect.AnchorMin = { 1.0f, 1.0f };
			mmRect.AnchorMax = { 1.0f, 1.0f };
			mmRect.Pivot = { 1.0f, 1.0f };
			mmRect.AnchoredPosition = { -24.0f, -24.0f };
			mmRect.SizeDelta = { 210.0f, 210.0f };
			mmRect.ClipChildren = true;
			mmRect.MaskShape = UIMaskShape::Circle;

			Entity minimapView = mainScene->CreateEntity("MinimapView");
			mainScene->SetParent(minimapView, minimapMask);
			auto& mvRect = minimapView.AddComponent<RectTransform>();
			mvRect.AnchorMin = { 0.0f, 0.0f };
			mvRect.AnchorMax = { 1.0f, 1.0f };
			mvRect.SizeDelta = { 0.0f, 0.0f };
			auto& mv = minimapView.AddComponent<UIMapViewComponent>();
			mv.FollowTargetEntity = player.GetUUID();
			mv.AnchorEntity = mapAnchor.GetUUID();
			mv.PixelsPerMeter = 4.0f;
			mv.ShowSplineRoute = true;
			mv.ShowEdgeIndicators = true;

			Entity prompt = mainScene->CreateEntity("InteractionPrompt");
			mainScene->SetParent(prompt, hudCanvas);
			auto& pRect = prompt.AddComponent<RectTransform>();
			pRect.AnchorMin = { 0.5f, 0.0f };
			pRect.AnchorMax = { 0.5f, 0.0f };
			pRect.Pivot = { 0.5f, 0.0f };
			pRect.AnchoredPosition = { 0.0f, 24.0f };
			pRect.SizeDelta = { 620.0f, 36.0f };
			auto& pText = prompt.AddComponent<UIText>();
			pText.Text = "WASD Move | E Interact Door | F Spline Follow | L Lock | K Reset";
			pText.FontSize = 18.0f;
			pText.Color = { 0.95f, 0.96f, 0.98f, 1.0f };

			SceneSerializer ser(mainScene);
			ser.Serialize(mainPath.string());
		}

		const AssetHandle mainHandle = assets.ImportAsset(mainPath);
		const AssetHandle cfgAHandle = assets.ImportAsset(sampleRoot / "Assets" / "Data" / "DoorConfigA.tcdata");
		const AssetHandle cfgBHandle = assets.ImportAsset(sampleRoot / "Assets" / "Data" / "DoorConfigB.tcdata");
		const AssetHandle themeHandle = assets.ImportAsset(sampleRoot / "Assets" / "Data" / "DefaultTheme.tcdata");
		for (AssetHandle h : { cfgAHandle, cfgBHandle, themeHandle, roomHandle, doorPrefabHandle, lampPrefabHandle })
		{
			if (const AssetMetadata* m = assets.GetRegistry().GetMetadata(h))
			{
				AssetImportSettings s = m->ImportSettings;
				s[AlwaysPackageSettingKey] = "true";
				Require(assets.SetImportSettings(h, s), "Failed marking AlwaysPackage for sample asset");
			}
		}

		BuildSettings bs;
		bs.EntrySceneHandle = mainHandle;
		bs.Scenes.push_back({ mainHandle, true, "Scenes/PathVillageMain.tomcat" });
		Require(project->SetBuildSettings(bs), "Failed saving PathVillage BuildSettings.json");
		assets.Shutdown();

		// Remove temporary Library directory so source sample stays clean for git
		std::error_code rmEc;
		std::filesystem::remove_all(sampleRoot / "Library", rmEc);
		std::cout << "[DONE] Authored complete playable PathVillage sample at " << sampleRoot.generic_string() << std::endl;
	}

} // namespace

int main(int argc, char** argv)
{
	Log::Init();
	if (auto exePath = ApplicationPaths::GetExecutablePath(); exePath && exePath->has_parent_path())
		ApplicationPaths::SetRuntimePackageRoot(exePath->parent_path());
	std::filesystem::path explicitSampleDir;
	std::filesystem::path authorSampleDir;
	for (int i = 1; i < argc; ++i)
	{
		if (std::string(argv[i]) == "--sample-dir" && i + 1 < argc)
			explicitSampleDir = argv[++i];
		else if (std::string(argv[i]) == "--author-sample" && i + 1 < argc)
			authorSampleDir = argv[++i];
	}

	if (!authorSampleDir.empty())
	{
		try
		{
			AuthorRealPathVillageSample(std::filesystem::weakly_canonical(authorSampleDir));
			return 0;
		}
		catch (const std::exception& e)
		{
			std::cerr << "--author-sample FAILED: " << e.what() << std::endl;
			return 1;
		}
	}

	const auto nowTicks = std::chrono::steady_clock::now().time_since_epoch().count();
	const std::string uniqueFolder = "TomCat_PathVillageRegression_" + std::to_string(TC_GETPID()) + "_" + std::to_string(nowTicks);
	const std::filesystem::path scratchDir = std::filesystem::temp_directory_path() / uniqueFolder;
	std::error_code ec;
	std::filesystem::create_directories(scratchDir, ec);

	try
	{
		const std::filesystem::path sourceSampleRoot = LocatePathVillageSample(explicitSampleDir, argc > 0 ? argv[0] : nullptr);

		TestE9ShortcutRouter();
		TestE1CommandPalette();
		TestE8AlignmentAndGroundDrop();
		TestE7ImportPresetRules();
		TestE4ScriptableObjectDraft(scratchDir);
		TestE4MultiNamespaceScriptMetadataCache();
		TestE5CurrentSceneAssetReplacement();
		TestV1PrefabMultiExportAndF6Isolation(scratchDir);
		TestV2RepeatedSceneInstancesAndCh02RuntimeBatch();
		TestI2RuntimeBatchHardeningAndSceneLifecycle(scratchDir);
		TestV3SplinePathAndEvents();
		TestLoopCrossings();
		TestI3SplineComponentAndRealPrefabInstancing(scratchDir);
		TestV4UIMapAndSingleLayerNonRectMask();
		TestI4UIMapViewClickAndPerfBenchmark();
		TestSyntheticAuthoringAndCook(scratchDir);
		TestRealPathVillageSampleReadOnly(sourceSampleRoot, scratchDir);

		std::filesystem::remove_all(scratchDir, ec);
		std::cout << "PathVillageRegression ALL PASSED." << std::endl;
		return 0;
	}
	catch (const std::exception& e)
	{
		std::cerr << "PathVillageRegression FAILED: " << e.what() << std::endl;
		std::cerr << "Diagnostics preserved in scratch directory: " << scratchDir.generic_string() << std::endl;
		return 1;
	}
}
