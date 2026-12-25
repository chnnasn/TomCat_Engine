#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"

#include <glm/glm.hpp>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace TomCat {

	enum class PrefabExportPivotMode : uint8_t
	{
		PrimarySelection = 0,
		SelectionBoundsCenter = 1
	};

	struct PrefabDependencySlot
	{
		uint64_t LocalEntityID = 0;
		std::string LocalEntityName;
		std::string OwnerKind; // "Component" or "CSharpScript"
		std::string OwnerName;
		std::string FieldName;
		UUID ComponentOrAttachmentId{ 0 };
		uint64_t PropertyId = 0;
		std::string ScriptFieldId;
		UUID OriginalExternalUUID{ 0 };
		bool Required = true;
	};

	struct PrefabMultiExportOptions
	{
		std::string RootName = "ExportedPrefab";
		PrefabExportPivotMode PivotMode = PrefabExportPivotMode::PrimarySelection;
		bool StripExternalReferencesIntoSlots = true;
	};

	struct PrefabMultiExportResult
	{
		bool Succeeded = false;
		AssetHandle SavedHandle{ 0 };
		std::filesystem::path SavedPath;
		std::vector<PrefabDependencySlot> DiscoveredSlots;
		std::string Error;
	};

	struct IsolatedPrefabTestOptions
	{
		bool IncludeDefaultCamera = true;
		bool IncludeDefaultLight = true;
		bool IncludeGroundPlane = true;
		bool IncludeSyntheticPlayer = true;
		glm::vec3 TargetSpawnPosition{ 0.0f, 0.0f, 0.0f };
		glm::vec3 SyntheticPlayerPosition{ 0.0f, 1.0f, -4.0f };
		// Optional explicit bindings: key = FieldName (or LocalEntityName.FieldName), value = target entity name ("Player" etc.)
		std::unordered_map<std::string, std::string> SlotBindings;
	};

	struct IsolatedPrefabTestSession
	{
		bool Succeeded = false;
		Ref<Scene> TestScene;
		UUID TargetRootUUID{ 0 };
		UUID SyntheticPlayerUUID{ 0 };
		std::vector<PrefabDependencySlot> InjectedSlots;
		std::vector<PrefabDependencySlot> MissingRequiredSlots;
		std::string Error;
	};

	// V1 Prefab Authoring & Isolated Testing services:
	//  - Multi-selection export to .tcprefab copy with parent/child deduplication
	//    and external dependency slot extraction (never mutates original scene).
	//  - Isolated F6 test scene construction with pre-start slot validation/injection.
	class PrefabAuthoringTools final
	{
	public:
		// Inspects a selection in `source` and lists all external entity references
		// pointing outside the selected subtree.
		[[nodiscard]] static std::vector<PrefabDependencySlot> DetectExternalDependencies(
			const Scene& source,
			const std::vector<UUID>& selection);

		// Exports one or more selected entities as a single-root .tcprefab copy.
		// Never modifies `source`.
		[[nodiscard]] static PrefabMultiExportResult ExportSelectionToPrefabCopy(
			const Scene& source,
			const std::vector<UUID>& selection,
			UUID primarySelection,
			const std::filesystem::path& destinationFilePath,
			const PrefabMultiExportOptions& options = {});

		// Builds an isolated transient test Scene for a .tcprefab archive with camera,
		// light, ground, optional synthetic player, and pre-start dependency slot injection.
		[[nodiscard]] static IsolatedPrefabTestSession BuildIsolatedTestSceneFromArchive(
			const PrefabArchive& archive,
			const std::vector<PrefabDependencySlot>& declaredSlots,
			const IsolatedPrefabTestOptions& options = {});

		// Builds an isolated transient test Scene directly from selected entities in an
		// authoring scene (used by F6 when testing the selected Prefab/Door in place).
		[[nodiscard]] static IsolatedPrefabTestSession BuildIsolatedTestSceneFromSelection(
			const Scene& source,
			const std::vector<UUID>& selection,
			UUID primarySelection,
			const IsolatedPrefabTestOptions& options = {});
	};

}
