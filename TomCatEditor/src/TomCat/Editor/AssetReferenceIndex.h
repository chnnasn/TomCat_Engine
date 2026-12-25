#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Asset/AssetDatabase.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Scene/Scene.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace TomCat {

	struct ReferenceViewerEdge
	{
		AssetHandle Asset{ 0 };
		AssetType Type = AssetType::None;
		std::filesystem::path FilePath;
		std::string PropertyPath;
		UUID EntityId{ 0 };
		std::string EntityPath;
		bool IsActiveSceneDraft = false;
		bool IsMissing = false;
		bool IsVerified = true;
	};

	struct AssetReferenceQueryResult
	{
		AssetHandle TargetAsset{ 0 };
		AssetType TargetType = AssetType::None;
		std::filesystem::path TargetPath;
		uint64_t CacheRevision = 0;
		uint64_t ActiveSceneRevision = 0;
		bool DependenciesVerified = true;
		std::vector<ReferenceViewerEdge> UsedBy;
		std::vector<ReferenceViewerEdge> DependsOn;
	};

	// Version-cached bidirectional asset reference query service (E3).
	// Never rescans disk on ImGui draw frames; refreshes only when AssetDatabase
	// revision or active scene history revision advances.
	class AssetReferenceIndex final
	{
	public:
		const AssetReferenceQueryResult& Query(
			AssetHandle target,
			AssetManager& assetManager,
			const Scene* activeScene,
			uint64_t activeSceneRevision);

		void InvalidateAll() { m_Cache.clear(); }
		void Invalidate(AssetHandle target) { m_Cache.erase(static_cast<uint64_t>(target)); }

	private:
		std::unordered_map<uint64_t, AssetReferenceQueryResult> m_Cache;
	};

	// E5 (v1.2 bounded scope): Current-scene typed asset replacement (Material / Texture2D).
	struct SceneAssetReplacementCandidate
	{
		UUID EntityId{ 0 };
		std::string EntityPath;
		UUID ComponentTypeId{ 0 };
		std::string ComponentName;
		UUID PropertyId{ 0 };
		std::string PropertyName;
		AssetType ExpectedType = AssetType::None;
		AssetHandle CurrentHandle{ 0 };
		bool Selected = true;
	};

	struct SceneAssetReplacementPreview
	{
		AssetHandle SourceHandle{ 0 };
		AssetHandle TargetHandle{ 0 };
		AssetType AssetKind = AssetType::None;
		std::vector<SceneAssetReplacementCandidate> Candidates;
		std::vector<std::string> UnsupportedNotes;
	};

	[[nodiscard]] SceneAssetReplacementPreview PreviewSceneAssetReplacement(
		const Scene& scene,
		AssetHandle sourceHandle,
		AssetHandle targetHandle,
		AssetType assetKind);

	// Applies only selected candidates via ComponentRegistry setters with full rollback
	// if any target fails validation. Returns the number of modified properties, or
	// std::nullopt on rollback/error.
	bool ApplySceneAssetReplacement(
		Scene& scene,
		const SceneAssetReplacementPreview& preview,
		size_t& outReplacedCount,
		std::string& outError);

}
