#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Asset/MeshArtifact.h"
#include "TomCat/Asset/MeshColliderAsset.h"
#include "TomCat/Asset/PhysicsAsset.h"
#include "TomCat/Asset/SoundGraphAsset.h"
#include "TomCat/Asset/TextureArtifact.h"
#include "TomCat/Editor/AssetAuthoringSession.h"
#include "TomCat/Physics3D/Physics3DAdvanced.h"
#include "TomCat/Renderer/Framebuffer.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/Texture.h"
#include "TomCat/Scene/Entity.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace TomCat {

	class Project;
	class Scene;

	// Unified dockable Asset Editor workspace hosting:
	// - Static Mesh Editor (M1)
	// - Texture Editor (M1)
	// - Mesh Collider Editor (M2)
	// - Physics Asset Editor (M3)
	// - Sound Graph Editor (M4)
	// - Material Editor quick tab (M0/M1)
	class AssetAuthoringPanel
	{
	public:
		struct Callbacks
		{
			std::function<void(const std::filesystem::path&)> LocateInContentBrowser;
			std::function<void()> OpenShaderGraph;
			std::function<void()> OpenHumanoidAvatar;
			std::function<void()> OpenMontageEditor;
			std::function<void()> OpenAnimator;
			std::function<void()> OpenTimeline;
			std::function<bool(AssetHandle materialHandle, int slotIndex)> ApplyMaterialToSelectedInstance;
			std::function<bool(int slotIndex)> ClearSelectedInstanceMaterialOverride;
			std::function<bool(const std::string& bonePath, const glm::vec3& localOffset)> CreateBoneAttachmentOnSelected;
		};

		void SetProject(const Ref<Project>& project);
		void SetCallbacks(Callbacks callbacks) { m_Callbacks = std::move(callbacks); }

		bool OpenAsset(AssetHandle handle, std::optional<AssetAuthoringToolKind> explicitTool = std::nullopt);
		void OnImGuiRender(bool* open, Scene* activeScene = nullptr, Entity selectedEntity = {});
		void Shutdown();

		[[nodiscard]] AssetAuthoringSessionManager& Sessions() noexcept { return m_Sessions; }
		[[nodiscard]] const AssetAuthoringSessionManager& Sessions() const noexcept { return m_Sessions; }
		[[nodiscard]] bool IsFocused() const noexcept { return m_Focused; }

		void SetChineseUI(bool enabled) noexcept { m_ChineseUI = enabled; }
		[[nodiscard]] bool IsChineseUI() const noexcept { return m_ChineseUI; }
		void SetInspectorWidth(float width) noexcept { m_InspectorWidth = std::clamp(width, 240.0f, 640.0f); }
		void SetLeftTreeCollapsed(bool collapsed) noexcept { m_LeftTreeCollapsed = collapsed; }
		void SetShowConflictDiff(bool show) noexcept { m_ShowConflictDiff = show; }
		void SetStaticMeshSubTab(AssetHandle handle, int subTab, int uvChannel = 0);
		void SetColliderClearancePreview(AssetHandle handle, bool showTest,
			const std::string& resultText = {}, const std::string& resultTextZh = {});
		void StartPhysicsPreviewSimulation(AssetHandle handle, int stepCount = 12);
		void TriggerSoundGraphPreview(AssetHandle handle, uint64_t seed, const std::string& surface, float speed);

	private:
		struct PreviewOrbitCamera
		{
			float YawDeg = 32.0f;
			float PitchDeg = 20.0f;
			float Distance = 3.5f;
			glm::vec3 Target{ 0.0f };
			bool Dirty = true;
		};

		struct MeshViewState
		{
			int ActiveSubTab = 0; // 0=Preview 1=Import 2=Materials 3=UV 4=LOD 5=Sockets
			std::optional<int> PendingSubTabSelect;
			bool ShowWireframe = false;
			bool ShowNormals = false;
			bool ShowTangents = false;
			bool ShowBounds = false;
			int IsolatedPart = -1;
			int SelectedMaterialSlot = 0;
			int UVChannel = 0; // 0=UV0, 1=UV2
			bool UVCheckerboard = true;
			int LodMode = 0; // 0=Auto, 1=Locked, 2=Compare
			int LockedLod = 0;
			int SelectedSocketBone = 0;
			glm::vec3 SocketOffset{ 0.0f };
			AssetHandle LoadedHandle{ 0 };
			uint64_t LoadedRevision = 0;
			Ref<Model> PreviewModel;
			MeshArtifact LoadedArtifact;
			bool HasLoadedArtifact = false;
			MeshArtifactDiagnosticReport Diagnostics;
			AssetImportSettings ImportDraft;
			AssetImportSettings ImportBase;
			bool ImportDirty = false;
			std::string ImportMessage;
			PreviewOrbitCamera Camera;
		};

		struct TextureViewState
		{
			int ChannelMode = 0; // 0=RGB 1=R 2=G 3=B 4=A
			bool ShowCheckerboard = true;
			bool LinearDisplay = false;
			bool SideBySideCompare = false;
			int SelectedMip = 0;
			float Zoom = 1.0f;
			glm::vec2 Pan{ 0.0f };
			int HoverTexelX = -1;
			int HoverTexelY = -1;
			AssetHandle LoadedHandle{ 0 };
			uint64_t LoadedRevision = 0;
			uint32_t Width = 0;
			uint32_t Height = 0;
			uint64_t SourceFileBytes = 0;
			uint64_t CookedArtifactBytes = 0;
			TextureArtifactFormat CookedFormat = TextureArtifactFormat::RGBA8;
			bool CookedSRGB = true;
			std::vector<uint32_t> MipWidths;
			std::vector<uint32_t> MipHeights;
			std::vector<uint64_t> MipBytes;
			std::vector<uint8_t> SourceRGBA;
			std::vector<uint8_t> CookedMipRGBA;
			Ref<Texture2D> PreviewTexture;
			Ref<Texture2D> CompareSourceTexture;
			int BuiltChannelMode = -1;
			int BuiltMip = -1;
			bool BuiltChecker = true;
			bool BuiltLinear = false;
			AssetImportSettings ImportDraft;
			AssetImportSettings ImportBase;
			bool ImportDirty = false;
			std::string ImportMessage;
		};

		struct ColliderViewState
		{
			MeshColliderAsset Asset;
			uint64_t ParsedGeneration = 0;
			int SelectedShape = 0;
			bool ShowSourceMesh = true;
			bool ShowColliderWire = true;
			bool ShowArchwayTest = false;
			float TestRadius = 0.4f;
			float TestHeight = 1.8f;
			glm::vec3 TestOrigin{ 0.0f, 0.9f, -2.0f };
			glm::vec3 TestDir{ 0.0f, 0.0f, 1.0f };
			std::string TestResult;
			std::string TestResultZh;
			AssetHandle LoadedMeshHandle{ 0 };
			Ref<Model> SourceModel;
			MeshArtifact SourceMeshArtifact;
			bool HasSourceArtifact = false;
			bool CameraFramed = false;
			PreviewOrbitCamera Camera;
		};

		struct PhysicsViewState
		{
			PhysicsAsset Asset;
			uint64_t ParsedGeneration = 0;
			int SelectedBone = 0;
			int PreviewMode = 0; // 0=BindPose, 1=Animation, 2=SimulateRagdoll
			int SelectedClip = 0;
			float AnimTime = 0.0f;
			bool SimRunning = false;
			bool ShowCapsules = true;
			bool ShowBoneAxes = true;
			bool ShowCenterOfMass = true;
			RagdollController SimController;
			std::vector<RagdollBonePose> SimBindPoses;
			PhysicsAssetFitDiff LastFitDiff;
			bool HasFitDiff = false;
			AssetHandle LoadedMeshHandle{ 0 };
			Ref<Model> SourceModel;
			PreviewOrbitCamera Camera;
		};

		struct SoundGraphViewState
		{
			SoundGraphAsset Asset;
			uint64_t ParsedGeneration = 0;
			SoundGraphProgram Program;
			std::string CompileError;
			uint64_t SelectedNodeId = 0;
			float Zoom = 1.0f;
			glm::vec2 Pan{ 24.0f, 24.0f };
			uint64_t AuditSeed = 1337;
			char AuditSurface[64] = "stone";
			float AuditSpeed = 3.2f;
			SoundGraphPlayCommand LastCommand;
			SoundGraphTrace LastTrace;
			bool HasTrace = false;
			uint64_t PendingConnectFromNode = 0;
			std::string PendingConnectFromPort;
			SoundGraphWireKind PendingConnectKind = SoundGraphWireKind::Trigger;
		};

		void DrawTopTabBarAndToolbar(AssetDocumentSession& session, bool* open);
		void DrawStatusBanners(AssetDocumentSession& session);
		void DrawCloseConfirmationModal();
		void DrawSaveCopyAsModal(AssetDocumentSession& session);

		void DrawStaticMeshWorkspace(AssetDocumentSession& session, Scene* activeScene, Entity selectedEntity);
		void DrawTextureWorkspace(AssetDocumentSession& session);
		void DrawColliderWorkspace(AssetDocumentSession& session);
		void DrawPhysicsWorkspace(AssetDocumentSession& session);
		void DrawSoundGraphWorkspace(AssetDocumentSession& session);
		void DrawMaterialWorkspace(AssetDocumentSession& session);

		[[nodiscard]] const char* Tr(const char* en, const char* zh) const noexcept { return m_ChineseUI ? zh : en; }
		[[nodiscard]] const char* ToolLabel(AssetAuthoringToolKind kind) const noexcept;
		void Ensure3DPreviewFramebuffer(uint32_t width, uint32_t height);
		void HandleOrbitCameraInput(PreviewOrbitCamera& cam, const glm::vec3& boundsCenter, float boundsRadius, bool hovered);
		void Render3DPreviewBase(const PreviewOrbitCamera& cam, Ref<Model> model,
			const std::vector<glm::mat4>* skinPalette, bool wireframe,
			const std::function<void(const glm::mat4& viewProj)>& drawOverlays = {});
		bool ValidateSessionPayload(const AssetDocumentSession& session, const std::string& payload, std::string& error) const;
		void SaveActiveSession(AssetDocumentSession& session, bool forceOverwriteConflict = false);

		Ref<Project> m_Project;
		Callbacks m_Callbacks;
		AssetAuthoringSessionManager m_Sessions;
		Ref<Framebuffer> m_PreviewFB;

		std::unordered_map<uint64_t, MeshViewState> m_MeshViews;
		std::unordered_map<uint64_t, TextureViewState> m_TextureViews;
		std::unordered_map<uint64_t, ColliderViewState> m_ColliderViews;
		std::unordered_map<uint64_t, PhysicsViewState> m_PhysicsViews;
		std::unordered_map<uint64_t, SoundGraphViewState> m_SoundViews;

		float m_InspectorWidth = 360.0f;
		float m_LeftTreeWidth = 220.0f;
		bool m_LeftTreeCollapsed = false;
		bool m_ChineseUI = false;
		std::optional<size_t> m_PendingTabSelect;
		bool m_ShowConflictDiff = false;
		bool m_OpenSaveCopyPopup = false;
		char m_SaveCopyNameBuf[256] = {};
		double m_NextExternalPollTime = 0.0;
		bool m_Focused = false;
	};

}
