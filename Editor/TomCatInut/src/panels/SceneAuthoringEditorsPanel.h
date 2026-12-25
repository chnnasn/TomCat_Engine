#pragma once
#include "../AnimatorGraphView.h"
#include "../DraftHistory.h"
#include "TomCat/Asset/TimelineAsset.h"
#include "TomCat/Asset/AnimationMontage.h"

// Animator Graph, Animation timeline and Tile Palette authoring editors,
// extracted from SceneHierarchyPanel. Owns all standalone authoring window
// state; embedded (Inspector) animator editing calls into this class.

#include "HierarchyPanelShared.h"
#include "TomCat/Asset/Advanced2DAuthoringAssets.h"
#include "TomCat/Scene/SpriteAnimatorAuthoring.h"
#include "TomCat/Scene/Components.h"

#include <array>
#include <optional>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>

namespace TomCat {

	class SceneAuthoringEditorsPanel
	{
	public:
		enum class AnimatorRenameTarget
		{
			None = 0,
			Clip,
			Parameter,
			State
		};

		explicit SceneAuthoringEditorsPanel(HierarchyPanelShared& shared)
			: m_Shared(shared) {}

		void DrawMontage(bool& open, bool edit);
		void DrawTimeline(bool& open, bool edit);
		Ref<Scene> TimelinePreview() const
		{
			if (m_MontagePreview && m_MontageSource.lock()==m_Shared.Context) return m_MontagePreview;
			if (m_TimelinePreview && m_PreviewSource.lock()==m_Shared.Context) return m_TimelinePreview;
			return m_Shared.PreviewSource.lock()==m_Shared.Context ? m_Shared.CameraPreview : nullptr;
		}
		void OnAnimatorGraphImGuiRender(bool* open = nullptr, bool edit = true);
		void OnAnimationImGuiRender(bool* open = nullptr);
		void SetTileTarget(Entity entity);
		Entity TileBrushTarget();
		bool UpdateTileStroke(bool enabled, std::optional<glm::ivec2> hit);
		void OnTilePaletteImGuiRender(bool* open = nullptr, bool edit = true);
		// Advances the Animation preview timeline outside the ImGui pass. The
		// timeline used to advance while the Animation window was drawn, so
		// playback stalled as soon as another panel took the focus. Driving it
		// from the editor update keeps the preview running while the editor is
		// in the foreground, no matter which window owns the focus.
		void UpdateAnimationPreviews(double deltaSeconds, bool animationPanelOpen);
		// True while a timeline is advancing and the Scene view must redraw.
		bool IsAnimationPreviewActive() const { return m_AnimationPreviewActive; }
		// Loads a standalone 2D authoring asset into its matching dockable editor.
		// Content Browser double-clicks use this instead of editing an entity's
		// embedded animator snapshot.
		bool OpenAuthoringAsset(AssetHandle handle, AssetType type);
		bool ConsumeAnimatorGraphOpenRequest()
		{
			const bool requested = m_AnimatorGraphOpenRequested;
			m_AnimatorGraphOpenRequested = false;
			return requested;
		}
		bool ConsumeAnimationOpenRequest()
		{
			const bool requested = m_AnimationOpenRequested;
			m_AnimationOpenRequested = false;
			return requested;
		}
		bool ConsumeTilePaletteOpenRequest()
		{
			const bool requested = m_TilePaletteOpenRequested;
			m_TilePaletteOpenRequested = false;
			return requested;
		}
		bool IsAnimatorGraphFocused() const { return m_AnimatorGraphFocused; }
		bool CheckAnimatorBreakpoint(Scene& scene);
		bool IsAnimationFocused() const { return m_AnimationFocused; }
		bool IsTilePaletteFocused() const { return m_TilePaletteFocused; }
		bool IsAnimatorGraphDocked() const { return m_AnimatorGraphDocked; }
		bool IsAnimationDocked() const { return m_AnimationDocked; }
		bool IsTilePaletteDocked() const { return m_TilePaletteDocked; }

		// Embedded SpriteAnimator editing, called by SceneInspectorPanel.
		void DrawSpriteAnimatorGraph(SpriteAnimator& animator, Entity entity,
			std::function<void()>& pendingMutation, bool standaloneWindow = false);
		void RequestAnimatorRename(AnimatorRenameTarget target, Entity entity,
			size_t index, const std::string& currentName, bool graphWindow);
		void DrawAnimatorRenamePopup(SpriteAnimator& animator, Entity entity,
			bool graphWindow);
		void DismissAnimatorRenamePopup(bool graphWindow);
		// Inspector-window counterpart of the stale-popup dismissal performed
		// before the standalone graph window existed.
		void DismissEmbeddedRenamePopupIfStale(Entity selection);
		void ApplyAnimatorPendingMutation(Entity entity,
			std::function<void()>& pendingMutation);

		// Facade lifecycle hooks. OnSceneContextChanging must run while
		// m_Shared.Context still refers to the outgoing scene.
		void OnSceneContextChanging();
		void SwitchDocumentProject(const std::filesystem::path& previous, const std::filesystem::path& next);
		void OnSceneContextChanged(bool contextChanged);
		void ClearSceneState();
		void ResetRenamePopupState();
		void ResetRenamePopupSelection();
		void StopTimelinePreview(UUID entityId);

	public:
		// Rename-popup and open-request state is shared with SceneInspectorPanel
		// (embedded animator editing mutates it directly).
		AnimatorRenameTarget m_AnimatorRenameTarget = AnimatorRenameTarget::None;
		UUID m_AnimatorRenameEntity = UUID(0);
		std::string m_AnimatorRenameError;
		bool m_AnimatorRenamePopupRequested = false;
		bool m_AnimatorRenamePopupGraphOwner = false;
		bool m_AnimatorGraphOpenRequested = false;
		bool m_AnimationOpenRequested = false;
		bool m_TilePaletteOpenRequested = false;

	private:
		struct AnimatorGraphEditorState
		{
			SpriteAnimatorAuthoring::AnimatorGraphLayout Layout;
			float PanX = 0.0f;
			float PanY = 0.0f;
			float Zoom = 1.0f;
			std::string SelectedState;
			std::string TransitionSource;
			size_t SelectedTransition = static_cast<size_t>(-1);
			bool SelectedAnyState = false;
			bool TransitionSourceAnyState = false;
		};

		struct AnimationTimelineState
		{
			std::string SelectedClip;
			size_t SelectedFrame = 0;
			float FrameRate = 12.0f;
			double Time = 0.0;
			bool Preview = false;
			bool Recording = false;
			bool Playing = false;
		};

		enum class TilePaletteTool : uint8_t
		{
			Select = 0,
			Move,
			Paint,
			Box,
			Eyedropper,
			Erase,
			Fill,
			Collision
		};

		struct TilePaletteState
		{
			TilePaletteTool Tool = TilePaletteTool::Paint;
			glm::ivec2 Coordinate{ 0, 0 };
			glm::ivec2 BoxEnd{ 0, 0 };
			glm::ivec2 MoveDestination{ 0, 0 };
			AssetHandle SpriteHandle = AssetHandle(0);
			glm::vec4 Tint{ 1.0f };
			TilemapCollisionMode2D Collision = TilemapCollisionMode2D::None;
		};

		struct AnimationClipAssetEditorState
		{
			AssetHandle Handle = AssetHandle(0);
			std::filesystem::path Path;
			AnimationClipAsset Asset;
			DraftHistory<AnimationClipAsset> History;
			std::string Baseline;
			size_t SelectedFrame = 0;
			bool PreviewPlaying = false;
			float PreviewTime = 0;
			AssetHandle DraftSprite = AssetHandle(0);
			bool Loaded = false;
			bool Dirty = false;
			std::string Message;
		};

		struct MontageDraft
		{
			AnimationMontage Asset, Committed;
			MontageProgram Map;
			std::string Baseline, Message, Error;
			std::vector<AnimationMontage> Undo, Redo;
			bool Dirty=false, Loaded=false, Editing=false, Snap=true, Playing=false, Validate=true;
			uint64_t Actor=0, Selection=0, Revision=0;
			int Track=1;
			int64_t Cursor=0, DragTick=0;
			float Zoom=1, Pan=0;
		};
		std::unordered_map<uint64_t,MontageDraft> m_Montages;
		uint64_t m_MontageHandle=0;
		Ref<Scene> m_MontagePreview;
		std::weak_ptr<Scene> m_MontageSource;
		void DrawMontageContent(bool edit);
		void DrawMontageProperties(MontageDraft& draft,bool writable,bool& changed);

		struct TimelineDraft
		{
			TimelineAsset Asset;
			std::string Baseline, Message;
			bool Edited=false, WasDirty=false;
			std::string Validation;
			bool Valid=true;
			double LastPreviewTick=-1;
			bool Loaded=false, Dirty=false, Snap=true, SnapEdges=true;
			uint64_t Track=0, Clip=0, Marker=0, Director=0;
			double Tick=0, Origin=0, Zoom=1;
			std::vector<TimelineAsset> Undo, Redo;
			std::optional<TimelineAsset> Before;
			TimelineAsset::Clip DragStart;
			float DragX=0;
			int DragMode=0;
		};
		std::unordered_map<uint64_t,TimelineDraft> m_Timelines;
		uint64_t m_TimelineHandle=0;
		bool m_PreviewPlaying=false;
		Ref<Scene> m_TimelinePreview;
		std::weak_ptr<Scene> m_PreviewSource;
		void DrawTimelineContent(bool edit);
		void DrawBlendTree(AnimatorControllerAsset::State& state);

		struct AnimatorControllerAssetEditorState
		{
			AnimatorGraphView PoseView;
			bool ShowPose = false, ShowLayers = false;
			uint64_t Layer = 0;
			int CurveKey = -1;
			AnimatorGraphView Graph;
			AssetHandle Handle = AssetHandle(0);
			std::filesystem::path Path;
			AnimatorControllerAsset Asset;
			DraftHistory<AnimatorControllerAsset> History;
			std::string Baseline;
			uint64_t Tree=0, Leaf=0;
			float Preview=0, PreviewY=0;
			bool PreviewMotion=false;
			int LastDraw=-1;
			double PreviewTime=0;
			AssetHandle DraftClip = AssetHandle(0);
			bool Loaded = false;
			bool Dirty = false;
			std::string Message;
		};

		struct TilePaletteAssetEditorState
		{
			AssetHandle Handle = AssetHandle(0);
			std::filesystem::path Path;
			TilePaletteAsset Asset;
			DraftHistory<TilePaletteAsset> History;
			std::string Baseline;
			glm::ivec2 DraftCoordinate{ 0, 0 };
			AssetHandle DraftSprite = AssetHandle(0);
			bool Loaded = false;
			bool Dirty = false;
			std::string Message;
		};

		// Keep only unsaved work while visiting another project. Asset handles
		// and Scene UUIDs have meaning only in their originating project.
		struct ProjectDrafts
		{
			AnimationClipAssetEditorState Clip;
			AnimatorControllerAssetEditorState Controller;
			TilePaletteAssetEditorState Palette;
			std::unordered_map<uint64_t,TimelineDraft> Timelines;
			std::unordered_map<uint64_t,MontageDraft> Montages;
			uint64_t Timeline = 0, Montage = 0;
		};
		std::unordered_map<std::filesystem::path,ProjectDrafts> m_ProjectDrafts;
		void DrawAnimationClipAssetEditor();
		void DrawAnimatorControllerAssetEditor();
		void DrawTilePaletteAssetEditor();
		bool ApplyTileTool(Entity target);
		AssetHandle CreateDocument(AssetType type, std::string& message);
		void DrawControllerSidebar(bool loaded);
		std::array<char, 128> m_ParameterFilter{};
		bool m_AnimatorLocked = false, m_TimelineLocked = false;
		uint64_t m_AnimatorSelection = 0, m_TimelineSelection = 0;
		uint64_t m_LastController = 0, m_LastSequence = 0;
		std::string m_AnimatorMessage, m_TimelineMessage;
		struct AnimatorBreakpoint
		{
			uint64_t Actor=0, Controller=0, State=0;
			std::string Label;
			bool Hit=false;
		} m_Breakpoint;
		bool SaveAnimationClipAsset();
		bool SaveAnimatorControllerAsset();
		bool SaveTilePaletteAsset();
		// Preview helpers shared by the ImGui pass and the per-frame update.
		void RestoreAnimationPreview(uint64_t entityID, AnimationTimelineState& state);
		void ApplyAnimationPreview(uint64_t entityID, SpriteAnimator& animator,
			AnimationTimelineState& state);

	private:
		HierarchyPanelShared& m_Shared;
		size_t m_AnimatorRenameIndex = 0;
		std::array<char, 128> m_AnimatorRenameBuffer{};
		std::unordered_map<uint64_t, AnimatorGraphEditorState> m_AnimatorGraphStates;
		std::unordered_map<uint64_t, AnimationTimelineState> m_AnimationTimelineStates;
		TilePaletteState m_Brush;
		uint64_t m_TileTarget = 0, m_TileSelection = 0;
		bool m_BrushArmed = false, m_EditPalette = false, m_Contiguous = true;
		bool m_FindInitialTilemap = true;
		std::vector<glm::ivec2> m_Stroke;
		std::string m_TileMessage;
		AnimationClipAssetEditorState m_AnimationClipAssetEditor;
		AnimatorControllerAssetEditorState m_AnimatorControllerAssetEditor;
		TilePaletteAssetEditorState m_TilePaletteAssetEditor;
		bool m_AnimatorGraphFocused = false;
		bool m_AnimationFocused = false;
		bool m_TilePaletteFocused = false;
		bool m_AnimatorGraphDocked = true;
		bool m_AnimationDocked = true;
		bool m_TilePaletteDocked = true;
		bool m_AnimationPreviewActive = false;
	};
}
