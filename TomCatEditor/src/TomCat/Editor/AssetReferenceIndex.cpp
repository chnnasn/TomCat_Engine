#include "AssetReferenceIndex.h"

#include "EditorCommandPalette.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"

#include <algorithm>
#include <unordered_set>

namespace TomCat {

	namespace {

		bool IsSupportedCurrentSceneReplacementType(AssetType type)
		{
			return type == AssetType::Material || type == AssetType::Texture2D;
		}

		void CollectActiveSceneReferencesTo(
			const Scene& scene,
			AssetHandle target,
			std::vector<ReferenceViewerEdge>& outEdges)
		{
			const uint64_t targetRaw = static_cast<uint64_t>(target);
			if (targetRaw == 0)
				return;

			Scene& mutableScene = const_cast<Scene&>(scene);
			const auto& descriptors = ComponentRegistry::Get().GetDescriptors();
			for (UUID uuid : scene.GetEntityOrder())
			{
				Entity entity = mutableScene.FindEntityByUUID(uuid);
				if (!entity)
					continue;
				const std::string entityPath = EditorCommandPalette::BuildEntityHierarchyPath(scene, uuid);

				for (const auto& desc : descriptors)
				{
					if (!desc.Has || !desc.Has(entity))
						continue;
					for (const auto& prop : desc.Properties)
					{
						if (!prop.AssetReference || !prop.Get)
							continue;
						const PropertyValue value = prop.Get(entity);
						if (const auto* h = std::get_if<uint64_t>(&value))
						{
							if (*h == targetRaw)
							{
								ReferenceViewerEdge edge;
								edge.Type = AssetType::Scene;
								edge.FilePath = "<Active Scene Draft>";
								edge.PropertyPath = desc.DisplayName + "." + prop.DisplayName;
								edge.EntityId = uuid;
								edge.EntityPath = entityPath;
								edge.IsActiveSceneDraft = true;
								edge.IsVerified = true;
								outEdges.push_back(std::move(edge));
							}
						}
					}
					if (desc.AssetList && desc.AssetList->Get)
					{
						const auto& list = desc.AssetList->Get(entity);
						for (size_t i = 0; i < list.size(); ++i)
						{
							if (static_cast<uint64_t>(list[i]) == targetRaw)
							{
								ReferenceViewerEdge edge;
								edge.Type = AssetType::Scene;
								edge.FilePath = "<Active Scene Draft>";
								edge.PropertyPath = desc.DisplayName + "." + desc.AssetList->Name + "[" + std::to_string(i) + "]";
								edge.EntityId = uuid;
								edge.EntityPath = entityPath;
								edge.IsActiveSceneDraft = true;
								edge.IsVerified = true;
								outEdges.push_back(std::move(edge));
							}
						}
					}
				}

				if (entity.HasComponent<CSharpScripts>())
				{
					const auto& scripts = entity.GetComponent<CSharpScripts>();
					for (const auto& inst : scripts.Scripts)
					{
						if (static_cast<uint64_t>(inst.ScriptAsset) == targetRaw)
						{
							ReferenceViewerEdge edge;
							edge.Type = AssetType::Scene;
							edge.FilePath = "<Active Scene Draft>";
							edge.PropertyPath = "CSharpScript." + (inst.LastKnownClassName.empty() ? std::string("Script") : inst.LastKnownClassName);
							edge.EntityId = uuid;
							edge.EntityPath = entityPath;
							edge.IsActiveSceneDraft = true;
							edge.IsVerified = true;
							outEdges.push_back(std::move(edge));
						}
					}
				}
			}
		}

	} // namespace

	const AssetReferenceQueryResult& AssetReferenceIndex::Query(
		AssetHandle target,
		AssetManager& assetManager,
		const Scene* activeScene,
		uint64_t activeSceneRevision)
	{
		const uint64_t rawTarget = static_cast<uint64_t>(target);
		const AssetDependencySnapshot depSnap = assetManager.GetDatabase().IsInitialized()
			? assetManager.GetDatabase().GetDependencySnapshot(target)
			: AssetDependencySnapshot{};
		const uint64_t dbRevision = depSnap.Revision + assetManager.GetRegistry().GetAssets().size() * 1315423911ULL;

		auto found = m_Cache.find(rawTarget);
		if (found != m_Cache.end() &&
			found->second.CacheRevision == dbRevision &&
			found->second.ActiveSceneRevision == activeSceneRevision)
		{
			return found->second;
		}

		AssetReferenceQueryResult result;
		result.TargetAsset = target;
		result.CacheRevision = dbRevision;
		result.ActiveSceneRevision = activeSceneRevision;
		result.DependenciesVerified = !assetManager.GetDatabase().IsInitialized() ||
			!assetManager.GetDatabase().HasUnverifiedDependencies();

		if (const AssetMetadata* meta = assetManager.GetRegistry().GetMetadata(target))
		{
			result.TargetType = meta->Type;
			result.TargetPath = meta->FilePath;
		}

		if (rawTarget != 0)
		{
			// Left column: Who uses target
			const std::vector<AssetReference> diskRefs = assetManager.FindReferences(target);
			for (const AssetReference& ref : diskRefs)
			{
				ReferenceViewerEdge edge;
				edge.Asset = ref.ReferencingAsset;
				edge.FilePath = ref.FilePath;
				edge.PropertyPath = ref.PropertyPath;
				if (const AssetMetadata* refMeta = assetManager.GetRegistry().GetMetadata(ref.ReferencingAsset))
				{
					edge.Type = refMeta->Type;
					edge.IsMissing = refMeta->IsMissing;
				}
				edge.IsVerified = true;
				result.UsedBy.push_back(std::move(edge));
			}

			if (assetManager.GetDatabase().IsInitialized())
			{
				std::unordered_set<uint64_t> seenReferencers;
				for (const auto& edge : result.UsedBy)
				{
					if (static_cast<uint64_t>(edge.Asset) != 0)
						seenReferencers.insert(static_cast<uint64_t>(edge.Asset));
				}
				for (AssetHandle dependent : assetManager.GetDatabase().GetDependents(target, false))
				{
					if (!seenReferencers.insert(static_cast<uint64_t>(dependent)).second)
						continue;
					ReferenceViewerEdge edge;
					edge.Asset = dependent;
					if (const AssetMetadata* depMeta = assetManager.GetRegistry().GetMetadata(dependent))
					{
						edge.Type = depMeta->Type;
						edge.FilePath = depMeta->FilePath;
						edge.IsMissing = depMeta->IsMissing;
					}
					edge.PropertyPath = "(Dependency graph)";
					edge.IsVerified = result.DependenciesVerified;
					result.UsedBy.push_back(std::move(edge));
				}
			}

			if (activeScene)
				CollectActiveSceneReferencesTo(*activeScene, target, result.UsedBy);

			// Right column: What target depends on
			if (assetManager.GetDatabase().IsInitialized())
			{
				std::unordered_set<uint64_t> seenDeps;
				for (AssetHandle dep : depSnap.Dependencies)
				{
					if (static_cast<uint64_t>(dep) == 0 || !seenDeps.insert(static_cast<uint64_t>(dep)).second)
						continue;
					ReferenceViewerEdge edge;
					edge.Asset = dep;
					if (const AssetMetadata* depMeta = assetManager.GetRegistry().GetMetadata(dep))
					{
						edge.Type = depMeta->Type;
						edge.FilePath = depMeta->FilePath;
						edge.IsMissing = depMeta->IsMissing;
					}
					else if (const AssetMetadata* subOwner = assetManager.GetRegistry().GetSubAssetOwner(dep))
					{
						edge.Type = subOwner->Type;
						edge.FilePath = subOwner->FilePath;
						edge.PropertyPath = "(Sub-asset)";
						edge.IsMissing = subOwner->IsMissing;
					}
					else
					{
						edge.IsMissing = true;
						edge.FilePath = "<Missing Handle " + std::to_string(static_cast<uint64_t>(dep)) + ">";
					}
					edge.IsVerified = result.DependenciesVerified;
					result.DependsOn.push_back(std::move(edge));
				}
			}
		}

		auto [insertedIt, _] = m_Cache.insert_or_assign(rawTarget, std::move(result));
		return insertedIt->second;
	}

	SceneAssetReplacementPreview PreviewSceneAssetReplacement(
		const Scene& scene,
		AssetHandle sourceHandle,
		AssetHandle targetHandle,
		AssetType assetKind)
	{
		SceneAssetReplacementPreview preview;
		preview.SourceHandle = sourceHandle;
		preview.TargetHandle = targetHandle;
		preview.AssetKind = assetKind;

		if (!IsSupportedCurrentSceneReplacementType(assetKind))
		{
			preview.UnsupportedNotes.push_back(
				"Current-scene quick replace only supports Material and Texture2D in v1.2; locate other types via Reference Viewer and edit manually.");
			return preview;
		}
		if (static_cast<uint64_t>(sourceHandle) == 0 || sourceHandle == targetHandle)
			return preview;

		Scene& mutableScene = const_cast<Scene&>(scene);
		const auto& descriptors = ComponentRegistry::Get().GetDescriptors();
		for (UUID uuid : scene.GetEntityOrder())
		{
			Entity entity = mutableScene.FindEntityByUUID(uuid);
			if (!entity)
				continue;
			const std::string entityPath = EditorCommandPalette::BuildEntityHierarchyPath(scene, uuid);

			for (const auto& desc : descriptors)
			{
				if (!desc.Has || !desc.Has(entity))
					continue;
				for (const auto& prop : desc.Properties)
				{
					if (!prop.AssetReference || !prop.Get || !prop.Set)
						continue;
					if (!prop.AssetReference->Accepts(assetKind, false))
						continue;
					const PropertyValue val = prop.Get(entity);
					if (const auto* h = std::get_if<uint64_t>(&val))
					{
						if (AssetHandle(*h) == sourceHandle)
						{
							SceneAssetReplacementCandidate candidate;
							candidate.EntityId = uuid;
							candidate.EntityPath = entityPath;
							candidate.ComponentTypeId = desc.TypeId;
							candidate.ComponentName = desc.DisplayName;
							candidate.PropertyId = prop.PropertyId;
							candidate.PropertyName = prop.DisplayName;
							candidate.ExpectedType = assetKind;
							candidate.CurrentHandle = AssetHandle(*h);
							candidate.Selected = true;
							preview.Candidates.push_back(std::move(candidate));
						}
					}
				}
			}
		}

		return preview;
	}

	bool ApplySceneAssetReplacement(
		Scene& scene,
		const SceneAssetReplacementPreview& preview,
		size_t& outReplacedCount,
		std::string& outError)
	{
		outReplacedCount = 0;
		outError.clear();

		if (!IsSupportedCurrentSceneReplacementType(preview.AssetKind))
		{
			outError = "Unsupported asset type for current-scene quick replacement.";
			return false;
		}
		if (static_cast<uint64_t>(preview.SourceHandle) == 0 ||
			static_cast<uint64_t>(preview.TargetHandle) == 0)
		{
			outError = "Source and target asset handles must be valid.";
			return false;
		}

		struct AppliedRecord
		{
			Entity TargetEntity;
			const PropertyDescriptor* Property = nullptr;
			AssetHandle PreviousValue{ 0 };
		};
		std::vector<AppliedRecord> applied;

		auto rollback = [&]()
		{
			std::string ignoreError;
			for (auto it = applied.rbegin(); it != applied.rend(); ++it)
			{
				if (it->Property && it->Property->Set)
					it->Property->Set(it->TargetEntity, PropertyValue(static_cast<uint64_t>(it->PreviousValue)), ignoreError);
			}
			outReplacedCount = 0;
		};

		for (const auto& candidate : preview.Candidates)
		{
			if (!candidate.Selected)
				continue;

			Entity entity = scene.FindEntityByUUID(candidate.EntityId);
			if (!entity)
			{
				outError = "Entity no longer exists: " + candidate.EntityPath;
				rollback();
				return false;
			}
			const ComponentDescriptor* desc = ComponentRegistry::Get().Find(candidate.ComponentTypeId);
			if (!desc || !desc->Has || !desc->Has(entity))
			{
				outError = "Component missing on " + candidate.EntityPath + ": " + candidate.ComponentName;
				rollback();
				return false;
			}
			const PropertyDescriptor* propDesc = nullptr;
			for (const auto& p : desc->Properties)
			{
				if (p.PropertyId == candidate.PropertyId)
				{
					propDesc = &p;
					break;
				}
			}
			if (!propDesc || !propDesc->Set || !propDesc->Get)
			{
				outError = "Property descriptor unavailable: " + candidate.PropertyName;
				rollback();
				return false;
			}

			std::string setError;
			if (!propDesc->Set(entity, PropertyValue(static_cast<uint64_t>(preview.TargetHandle)), setError))
			{
				outError = "Failed to replace " + candidate.EntityPath + "." + candidate.ComponentName + "." +
					candidate.PropertyName + ": " + setError;
				rollback();
				return false;
			}
			applied.push_back({ entity, propDesc, candidate.CurrentHandle });
			++outReplacedCount;
		}

		return true;
	}

}
