#pragma once

#include <filesystem>
#include "../ProjectBrowserCache.h"
#include <deque>
#include <array>
#include <functional>
#include <string>
#include <unordered_set>
#include <unordered_map>
#include <vector>
#include "TomCat/Asset/Asset.h"
#include "TomCat/Renderer/Texture.h"
#include "TomCat/Project/Project.h"
#include "../EditorIcons.h"
#include "Scripting/ScriptEditorMetadata.h"
#include "TomCat/Editor/ScriptableObjectDraft.h"
#include "TomCat/Editor/ImportPresetRules.h"

namespace TomCat {

	class Framebuffer;
    class Model;
    struct PBRMaterial3D;
	class ContentBrowserPanel
	{
	public:
		enum LayoutMode
		{
			OneColumn,
			TwoColumn
		};

		ContentBrowserPanel();
		~ContentBrowserPanel();
		void SetProject(Ref<Project> project, bool assetManagerAlreadyCommitted = false);
		// Embedded hosts may own persistence/import and expose browsing only.
		void SetAssetsChangedCallback(std::function<void()> callback) { m_AssetsChangedCallback = std::move(callback); }
		void SetAssetMutationsEnabled(bool enabled) { m_AssetMutationsEnabled = enabled; }
		void SetAssetDeletionEnabled(bool enabled) { m_AssetDeletionEnabled = enabled; }
		void SetIcons(const Ref<EditorIconSet>& icons) { m_Icons = icons; }
		void SetActiveScenePath(const std::filesystem::path& path);
		// Saves non-layout navigation state to project-local UserSettings/editor.json.
		bool Serialize();

		using SceneOpenCallback = std::function<void(AssetHandle)>;
		using AuthoringAssetOpenCallback = std::function<void(AssetHandle, AssetType)>;
		using AssetRenamedCallback = std::function<bool(const std::filesystem::path&, const std::filesystem::path&)>;
		using AssetDeletedCallback = std::function<void(const std::filesystem::path&)>;
		using EntityPrefabCreateCallback =
			std::function<bool(UUID, const std::filesystem::path&)>;
		void SetSceneOpenCallback(SceneOpenCallback callback) { m_SceneOpenCallback = std::move(callback); }
		void SetAuthoringAssetOpenCallback(AuthoringAssetOpenCallback callback)
		{
			m_AuthoringAssetOpenCallback = std::move(callback);
		}
		void SetAssetRenamedCallback(AssetRenamedCallback callback) { m_AssetRenamedCallback = std::move(callback); }
		void SetAssetDeletedCallback(AssetDeletedCallback callback) { m_AssetDeletedCallback = std::move(callback); }
		void SetEntityPrefabCreateCallback(EntityPrefabCreateCallback callback)
		{
			m_EntityPrefabCreateCallback = std::move(callback);
		}
		std::filesystem::path GetWritableCreationDirectory() const;
		void RevealAsset(const std::filesystem::path& path);

		// Layout uses LocalAppData without a project, otherwise project UserSettings/imgui.ini.
		void LoadLayoutSetting();
		void SaveLayoutSetting();
		LayoutMode GetLayoutMode() const { return m_LayoutMode; }
		void SetLayoutMode(LayoutMode mode) { m_LayoutMode = mode; }

		// Draws the top-level Assets menu using the same commands and target
		// semantics as the Project panel context menus. The caller owns BeginMenu.
		void DrawAssetsMenu();
		bool CanOpenSpriteAtlasTools() const;
		bool OpenSpriteAtlasToolsForSelection();
		bool IsFocused() const { return m_Focused; }
		bool IsDocked() const { return m_Docked; }
        void OnAssetInspectorRender(bool* open);
        void DrawAssetInspector(const std::filesystem::path& path);
        using AssetSelectionCallback = std::function<void(const std::filesystem::path&)>;
        void SetAssetSelectionCallback(AssetSelectionCallback callback) { m_AssetSelectionCallback = std::move(callback); }
        void SetInspectReferencesCallback(std::function<void(AssetHandle)> callback) { m_InspectReferencesCallback = std::move(callback); }
        void SetScriptMetadataProvider(std::function<std::optional<EditorScriptMetadata>(AssetHandle)> provider) { m_ScriptMetadataProvider = std::move(provider); }
        void SetDataAssetTypesProvider(std::function<std::vector<EditorDataAssetMetadata>()> provider) { m_DataAssetTypesProvider = std::move(provider); }
        const std::filesystem::path& GetSelectedAssetPath() const { return m_InspectedPath; }
        bool OpenDiagnosticSource(const std::filesystem::path& path, uint32_t line = 0, uint32_t column = 0);
        void OnImGuiRender(bool* open = nullptr);
		bool OnFileDrop(const std::vector<std::filesystem::path>& paths, float x, float y);
	private:
        void SelectAssetPath(const std::filesystem::path& path);
        void RefreshInspectorDetails(const std::filesystem::path& path, AssetType type, bool directory);
        AssetSelectionCallback m_AssetSelectionCallback;
        std::function<void(AssetHandle)> m_InspectReferencesCallback;
        std::function<std::optional<EditorScriptMetadata>(AssetHandle)> m_ScriptMetadataProvider;
        std::function<std::vector<EditorDataAssetMetadata>()> m_DataAssetTypesProvider;
        std::optional<EditorDataAssetMetadata> m_PendingCreateDataAssetType;
        std::filesystem::path m_InspectedPath;
        std::filesystem::file_time_type m_InspectorSourceTime{};
        double m_NextInspectorRefresh = 0.0;
        std::vector<std::pair<std::string, std::string>> m_InspectorDetails;
        std::vector<std::pair<std::string, std::string>> m_InspectorShaderResources;
        std::string m_InspectorSource, m_InspectorReadError, m_InspectorCompileMessage;
        Ref<Texture2D> m_InspectorPreview;
        Ref<Framebuffer> m_Inspector3DTarget;
        Ref<Model> m_InspectorModel;
        Ref<PBRMaterial3D> m_InspectorSurface;
        std::array<uint64_t,5> m_InspectorMaps{};
        uint64_t m_Inspector3DHandle=0, m_Inspector3DRevision=0;
        float m_ModelImportScale = 1.0f;
        bool m_ModelImportFlipUVs = true;
        bool m_ModelImportAnimations = true;
        std::string m_MaterialSource;
        bool m_PreviewPlaying=false, m_MaterialDirty=false, m_PreviewDirty=true;
        int m_PreviewClip=0;
        float m_PreviewTime=0;
        void Draw3DAssetInspector(const std::filesystem::path&, const AssetMetadata&, bool writable);
        struct ImportDraft { AssetImportSettings Settings; AssetImportSettings Base; };
        std::unordered_map<std::filesystem::path, ImportDraft> m_ImportDrafts;
        std::unordered_map<std::filesystem::path, ScriptableObjectDraft> m_DataAssetDrafts;
        std::string m_DataAssetMessage;
        std::array<char, 64> m_NewDataFieldName{};
        int m_NewDataFieldKind = 2; // Double by default
        ImportPresetRuleSet m_ImportPresets = ImportPresetRuleSet::CreateDefaultTextureRules();
        AssetImportSettings m_AssetSettingsBase;
        AssetHandle m_InspectedAsset{0};
        AssetImportSettings m_AssetSettingsDraft;
        bool m_AssetSettingsDirty=false;
        std::string m_AssetInspectorMessage;
        std::array<char, 256> m_Search{};
        int m_TypeFilter = 0;
        size_t m_AtlasSelectedSlice = 0;
        float m_AtlasZoom=1.0f;
        bool m_AtlasDragging=false, m_AtlasDragResize=false, m_AtlasDragPivot=false;
        std::array<float,2> m_AtlasDragStart{};
        std::array<int,4> m_AtlasDragRect{};
        std::filesystem::path m_CurrentDirectory;
		std::filesystem::path m_SelectedPath;
		std::filesystem::path m_PendingRevealPath;
		// 只有用户真正点击/右键选中的目录才显示蓝色选中态，
		// 避免项目刚打开时 Assets 只是作为默认当前目录而被高亮。
		bool m_UserSelectedDirectory = false;

		struct PreviewEntry
		{
			Ref<Texture2D> Texture;
            bool Queued = false;
            uint32_t SourceWidth = 0, SourceHeight = 0;
			std::filesystem::file_time_type Modified{};
			int LastUsedFrame = 0;
		};
		std::unordered_map<std::filesystem::path, PreviewEntry> m_Previews;
		double m_NextPreviewRefresh = 0.0;
        ProjectBrowserCache m_BrowserCache;
        std::filesystem::path m_CachedAssetRoot, m_CachedPackagesRoot;
        uint64_t m_BrowserRevision = ~uint64_t(0);
        double m_NextMetadataRefresh = 0;
        std::string m_SearchCacheKey;
        std::vector<std::filesystem::path> m_SearchMatches;
        std::unordered_map<std::filesystem::path, AssetHandle> m_BrowserHandles;
        const AssetMetadata* BrowserMetadata(const std::filesystem::path& path) const;
        void UpdateBrowserCache();
        struct PreviewResult { std::filesystem::path Path; std::vector<uint8_t> Artifact; uint64_t Generation = 0; std::filesystem::file_time_type Modified{}; };
        std::future<PreviewResult> m_PreviewJob;
        std::deque<std::filesystem::path> m_PreviewQueue;
        uint64_t m_PreviewGeneration = 0;
		Ref<Texture2D> GetImagePreview(const std::filesystem::path& path);
		void RefreshImagePreviews();
		Ref<EditorIconSet> m_Icons;
		std::filesystem::path m_ActiveScenePath;

		LayoutMode m_LayoutMode;
		Ref<Project> m_Project;
		bool m_ProjectStateWritable = true;
		std::function<void()> m_AssetsChangedCallback;
		bool m_AssetMutationsEnabled = true;
		bool m_AssetDeletionEnabled = false;
		std::filesystem::path m_ExternalScriptEditor;
		bool m_Focused = false;
		struct FileDropTarget { std::array<float, 4> Bounds; std::filesystem::path Directory; };
		std::vector<FileDropTarget> m_FileDropTargets;
		void CopyIntoProject(const std::vector<std::filesystem::path>& paths, const std::filesystem::path& directory);
		bool m_Docked = true;

		// 存储树节点的打开状态
		std::unordered_set<std::string> m_ExpandedNodes;
		// 创建子文件夹后需要强制展开的一次性路径。
		std::unordered_set<std::string> m_PendingOpenDirectories;
		// 等待下一帧创建的文件夹（从右键菜单里创建后立即进入重命名）
		std::filesystem::path m_PendingCreateFolderParent;
		std::filesystem::path m_PendingCreateScriptParent;
		enum class AuthoringAssetKind : uint8_t
		{
			None = 0,
			Scene,
			AnimationClip,
			AnimatorController,
			AnimationMontage,
			Timeline,
			TilePalette,
			MeshCollider,
			PhysicsAsset,
			SoundGraph,
			InputActions, VisualEffect, ProceduralGraph,
			DataAsset
		};
		std::filesystem::path m_PendingCreateAuthoringAssetParent;
		AssetHandle m_MontageClip{0};
		AuthoringAssetKind m_PendingCreateAuthoringAsset = AuthoringAssetKind::None;

		// 行内重命名状态
		std::filesystem::path m_RenamePath;
		AssetHandle m_RenameHandle = AssetHandle(0);
		char m_RenameBuffer[512] = {};
		bool m_RenameFocus = false;
		bool m_OpenRenamePopup = false;

		std::filesystem::path m_DeletePath;
		AssetHandle m_DeleteHandle = AssetHandle(0);
		bool m_DeleteIsDirectory = false;
		bool m_OpenDeletePopup = false;
		std::vector<AssetReference> m_DeleteReferences;
		struct AtlasSliceDraft
		{
			std::string StableID;
			std::string Name;
			int Rect[4] = { 0, 0, 1, 1 };
			float Pivot[2] = { 0.5f, 0.5f };
			float PixelsPerUnit = 100.0f;
			float Border[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		};
		std::filesystem::path m_AtlasEditorPath;
		AssetHandle m_AtlasEditorHandle = AssetHandle(0);
		AssetImportSettings m_AtlasBaseSettings;
		std::vector<AtlasSliceDraft> m_AtlasSlices;
		std::string m_AtlasEditorError;
		uint32_t m_AtlasWidth = 1;
		uint32_t m_AtlasHeight = 1;
		int m_AtlasAlphaThreshold = 1;
		int m_AtlasMinimumOpaquePixels = 1;
		int m_AtlasSlicePadding = 0;
		int m_AtlasGridCell[2] = { 32, 32 };
		int m_AtlasGridOffset[2] = { 0, 0 };
		int m_AtlasGridSpacing[2] = { 0, 0 };
		bool m_AtlasGridIncludePartial = false;
		int m_AtlasPackMaximumSize = 2048;
		int m_AtlasPackPadding = 1;
		bool m_AtlasPackPowerOfTwo = true;
		bool m_OpenAtlasEditorPopup = false;
		float m_LeftPanelWidth = 250.0f;
		float m_ThumbnailSize = 128.0f;
		bool m_OpenLayoutOptions = false;
		float m_LayoutOptionsX = 0.0f;
		float m_LayoutOptionsY = 0.0f;

		SceneOpenCallback m_SceneOpenCallback;
		AuthoringAssetOpenCallback m_AuthoringAssetOpenCallback;
		AssetRenamedCallback m_AssetRenamedCallback;
		AssetDeletedCallback m_AssetDeletedCallback;
		EntityPrefabCreateCallback m_EntityPrefabCreateCallback;

		std::filesystem::path GetAssetRoot() const;
		std::filesystem::path GetPackagesRoot() const;
		std::filesystem::path GetRootForPath(const std::filesystem::path& path) const;
		bool IsWritablePath(const std::filesystem::path& path) const;
		void RestoreProjectState();
		void DrawDirectoryTree(const std::filesystem::path& directoryPath,
			const std::filesystem::path& root, const char* rootLabel, bool isRoot, bool includeFiles);
		void DrawFileTreeNode(const std::filesystem::path& path, const std::filesystem::path& root);
		void DrawBreadcrumbs(const std::filesystem::path& root, const char* rootLabel);
		void DrawAssetGrid(const std::filesystem::path& root, const char* rootLabel);
		void DrawAssetItem(const ProjectBrowserCache::Entry& entry, const std::filesystem::path& root);
		Ref<Texture2D> GetAssetIcon(const std::filesystem::path& path, bool isDirectory,
			bool isOpen = false);
		void SubmitDragPayload(const std::filesystem::path& path, const std::filesystem::path& assetRoot, const Ref<Texture2D>& icon);
		void SubmitDirectoryDragPayload(const std::filesystem::path& path, const std::filesystem::path& assetRoot);
		void AcceptAssetMoveTarget(const std::filesystem::path& destinationDirectory);
		bool ApplyMovedPath(const std::filesystem::path& oldPath,
			const std::filesystem::path& newPath, AssetHandle movedHandle = AssetHandle(0));

		void FlushPendingCreateFolder();
		void FlushPendingCreateScript();
		void FlushPendingCreateAuthoringAsset();
		void DrawNodeContextMenu();
		void DrawContextMenuBody(const std::filesystem::path& target,
			bool isDirectory, bool isRoot);
		void DrawLayoutMenu();
		void DrawEmptyContextMenu(const std::filesystem::path& assetRoot);
		void DrawRenamePopup();
		void DrawDeleteConfirmation();
		void BeginAtlasEditor(const std::filesystem::path& path);
		void DrawAtlasEditorPopup();
		bool SaveAtlasEditor();
		bool AutoSliceAtlas(bool grid);
		bool ExportPackedAtlas();

		void OpenAsset(const std::filesystem::path& path, bool isDirectory);
		bool OpenCSharpScript(const std::filesystem::path& path, uint32_t line = 0, uint32_t column = 0);
		void ChooseExternalScriptEditor(const std::filesystem::path& scriptPath);
		void RequestDeleteAsset(const std::filesystem::path& path, bool isDirectory);
		void DeleteAsset(const std::filesystem::path& path, bool force);
		void BeginRename(const std::filesystem::path& path);
		std::filesystem::path CommitRename();
		void CancelRename();
	};
}

