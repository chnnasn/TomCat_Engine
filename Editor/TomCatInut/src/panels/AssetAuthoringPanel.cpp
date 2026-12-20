#include "AssetAuthoringPanel.h"

#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/MaterialArtifact.h"
#include "TomCat/Editor/EditorControls.h"
#include "TomCat/Project/Project.h"
#include "TomCat/Renderer/Mesh.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"

#include <ImGui/imgui.h>
#include <ImGui/imgui_internal.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

namespace TomCat {

	namespace {

		ImTextureID ToPreviewTexID(const Ref<Texture2D>& tex)
		{
			return tex ? reinterpret_cast<ImTextureID>(tex->GetUITextureID()) : ImTextureID(0);
		}

		bool IsLightImGuiTheme()
		{
			return ImGui::GetStyleColorVec4(ImGuiCol_WindowBg).x > 0.5f;
		}

		ImU32 ThemeWarnColor() { return IsLightImGuiTheme() ? IM_COL32(158, 92, 0, 255) : IM_COL32(235, 195, 110, 255); }
		ImU32 ThemeErrorColor() { return IsLightImGuiTheme() ? IM_COL32(185, 32, 32, 255) : IM_COL32(240, 100, 100, 255); }

		// Responsive vector row adhering to EDITOR_COMPONENT_DESIGN.zh-CN.md:
		// keeps X/Y/Z on one row; when inspector width < 310px, stacks label above axes.
		bool DrawResponsiveVec3(const char* label, glm::vec3& v, float speed = 0.05f, float minVal = 0.0f, float maxVal = 0.0f)
		{
			const float avail = ImGui::GetContentRegionAvail().x;
			if (avail < 310.0f * EditorUI::Scale())
			{
				ImGui::TextUnformatted(label);
				ImGui::PushID(label);
				const bool changed = EditorUI::Vector("##Vec", &v.x, 3, speed, minVal, maxVal, "%.3f");
				ImGui::PopID();
				return changed;
			}
			return EditorUI::Vector(label, &v.x, 3, speed, minVal, maxVal, "%.3f");
		}

		std::string FormatByteSize(uint64_t bytes)
		{
			char buf[64];
			if (bytes >= 1024ULL * 1024ULL)
				std::snprintf(buf, sizeof(buf), "%.2f MiB (%llu B)", double(bytes) / (1024.0 * 1024.0), static_cast<unsigned long long>(bytes));
			else if (bytes >= 1024ULL)
				std::snprintf(buf, sizeof(buf), "%.2f KiB (%llu B)", double(bytes) / 1024.0, static_cast<unsigned long long>(bytes));
			else
				std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
			return buf;
		}

		bool ProjectWorldToViewport(const glm::mat4& vp, const glm::vec3& world,
			const ImVec2& rectMin, const ImVec2& rectSize, ImVec2& outScreen)
		{
			const glm::vec4 clip = vp * glm::vec4(world, 1.0f);
			if (clip.w <= 1e-4f)
				return false;
			const glm::vec3 ndc = glm::vec3(clip) / clip.w;
			outScreen.x = rectMin.x + (ndc.x * 0.5f + 0.5f) * rectSize.x;
			outScreen.y = rectMin.y + (1.0f - (ndc.y * 0.5f + 0.5f)) * rectSize.y;
			return true;
		}

		void DrawProjectedWireBox(ImDrawList* draw, const glm::mat4& vp,
			const ImVec2& rMin, const ImVec2& rSize,
			const glm::vec3& center, const glm::quat& rot, const glm::vec3& halfExtents,
			ImU32 color, float thickness = 1.6f)
		{
			static constexpr glm::vec3 corners[8] = {
				{ -1, -1, -1 }, { 1, -1, -1 }, { 1, 1, -1 }, { -1, 1, -1 },
				{ -1, -1,  1 }, { 1, -1,  1 }, { 1, 1,  1 }, { -1, 1,  1 }
			};
			static constexpr int edges[12][2] = {
				{0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}
			};
			ImVec2 pts[8];
			bool ok[8];
			for (int i = 0; i < 8; ++i)
			{
				const glm::vec3 w = center + rot * (corners[i] * halfExtents);
				ok[i] = ProjectWorldToViewport(vp, w, rMin, rSize, pts[i]);
			}
			for (const auto& e : edges)
			{
				if (ok[e[0]] && ok[e[1]])
					draw->AddLine(pts[e[0]], pts[e[1]], color, thickness);
			}
		}

		void DrawProjectedWireCircle(ImDrawList* draw, const glm::mat4& vp,
			const ImVec2& rMin, const ImVec2& rSize,
			const glm::vec3& center, const glm::vec3& axisA, const glm::vec3& axisB,
			float radius, ImU32 color, float thickness = 1.5f, int segments = 20)
		{
			ImVec2 prev{};
			bool prevOk = false;
			for (int i = 0; i <= segments; ++i)
			{
				const float ang = (float(i) / float(segments)) * 6.2831853f;
				const glm::vec3 p = center + (axisA * std::cos(ang) + axisB * std::sin(ang)) * radius;
				ImVec2 cur{};
				const bool curOk = ProjectWorldToViewport(vp, p, rMin, rSize, cur);
				if (prevOk && curOk)
					draw->AddLine(prev, cur, color, thickness);
				prev = cur;
				prevOk = curOk;
			}
		}

		void DrawProjectedWireSphere(ImDrawList* draw, const glm::mat4& vp,
			const ImVec2& rMin, const ImVec2& rSize,
			const glm::vec3& center, const glm::quat& rot, float radius,
			ImU32 color, float thickness = 1.5f)
		{
			const glm::vec3 rx = rot * glm::vec3(1, 0, 0);
			const glm::vec3 ry = rot * glm::vec3(0, 1, 0);
			const glm::vec3 rz = rot * glm::vec3(0, 0, 1);
			DrawProjectedWireCircle(draw, vp, rMin, rSize, center, rx, ry, radius, color, thickness);
			DrawProjectedWireCircle(draw, vp, rMin, rSize, center, ry, rz, radius, color, thickness);
			DrawProjectedWireCircle(draw, vp, rMin, rSize, center, rz, rx, radius, color, thickness);
		}

		void DrawProjectedWireCapsule(ImDrawList* draw, const glm::mat4& vp,
			const ImVec2& rMin, const ImVec2& rSize,
			const glm::vec3& center, const glm::quat& rot, float radius, float cylHalfHeight,
			ImU32 color, float thickness = 1.5f)
		{
			const glm::vec3 rx = rot * glm::vec3(1, 0, 0);
			const glm::vec3 ry = rot * glm::vec3(0, 1, 0);
			const glm::vec3 rz = rot * glm::vec3(0, 0, 1);
			const glm::vec3 top = center + ry * cylHalfHeight;
			const glm::vec3 bot = center - ry * cylHalfHeight;
			DrawProjectedWireCircle(draw, vp, rMin, rSize, top, rx, rz, radius, color, thickness);
			DrawProjectedWireCircle(draw, vp, rMin, rSize, bot, rx, rz, radius, color, thickness);
			DrawProjectedWireCircle(draw, vp, rMin, rSize, top, rx, ry, radius, color, thickness, 12);
			DrawProjectedWireCircle(draw, vp, rMin, rSize, bot, rx, ry, radius, color, thickness, 12);
			for (const glm::vec3& dir : { rx, -rx, rz, -rz })
			{
				ImVec2 a{}, b{};
				if (ProjectWorldToViewport(vp, top + dir * radius, rMin, rSize, a)
					&& ProjectWorldToViewport(vp, bot + dir * radius, rMin, rSize, b))
					draw->AddLine(a, b, color, thickness);
			}
		}

	}

	void AssetAuthoringPanel::SetProject(const Ref<Project>& project)
	{
		if (m_Project == project)
			return;
		// Release any audition voices & simulation caches on project switch.
		SoundGraphRuntime::Get().StopAllVoices();
		m_MeshViews.clear();
		m_TextureViews.clear();
		m_ColliderViews.clear();
		m_PhysicsViews.clear();
		m_SoundViews.clear();
		m_Project = project;
		if (project)
		{
			const auto assetsRoot = project->GetAssetPath();
			const auto packagesRoot = assetsRoot.parent_path() / "Packages";
			m_Sessions.SetProjectContext(assetsRoot, packagesRoot);
		}
		else
		{
			m_Sessions.ClearAll();
		}
	}

	void AssetAuthoringPanel::Shutdown()
	{
		SoundGraphRuntime::Get().StopAllVoices();
		m_PreviewFB.reset();
		m_MeshViews.clear();
		m_TextureViews.clear();
		m_ColliderViews.clear();
		m_PhysicsViews.clear();
		m_SoundViews.clear();
		m_Sessions.ClearAll();
	}

	bool AssetAuthoringPanel::OpenAsset(AssetHandle handle, std::optional<AssetAuthoringToolKind> explicitTool)
	{
		if (static_cast<uint64_t>(handle) == 0)
			return false;
		auto& assets = AssetManager::Get();
		const auto* meta = assets.GetRegistry().GetMetadata(handle);
		if (!meta)
			return false;

		auto toolOpt = explicitTool ? explicitTool : DefaultAuthoringToolForAssetType(meta->Type);
		if (!toolOpt)
			return false;

		const std::filesystem::path absPath = assets.ResolvePath(handle);
		const bool inPackages = !m_Sessions.GetPackagesRoot().empty()
			&& AssetAuthoringSessionManager::IsPathWithinDirectory(m_Sessions.GetPackagesRoot(), absPath);
		const bool writable = !inPackages && !absPath.empty()
			&& (m_Sessions.GetProjectAssetsRoot().empty()
				|| AssetAuthoringSessionManager::IsPathWithinDirectory(m_Sessions.GetProjectAssetsRoot(), absPath));

		std::string payload;
		const bool isTextAsset = *toolOpt == AssetAuthoringToolKind::MeshCollider
			|| *toolOpt == AssetAuthoringToolKind::PhysicsAsset
			|| *toolOpt == AssetAuthoringToolKind::SoundGraph
			|| *toolOpt == AssetAuthoringToolKind::Material;
		if (isTextAsset && !absPath.empty())
			AssetAuthoringSessionManager::ReadFileText(absPath, payload);

		m_Sessions.OpenOrFocus(
			handle, *toolOpt, absPath, meta->FilePath, writable, inPackages,
			std::move(payload), assets.GetAssetImportRevision(handle));
		m_PendingTabSelect = m_Sessions.GetActiveIndex();
		return true;
	}

	void AssetAuthoringPanel::Ensure3DPreviewFramebuffer(uint32_t width, uint32_t height)
	{
		const uint32_t w = std::clamp(width, 64u, 2048u);
		const uint32_t h = std::clamp(height, 64u, 2048u);
		if (!m_PreviewFB)
		{
			FramebufferSpecification spec;
			spec.Width = w;
			spec.Height = h;
			spec.Attachments = {
				FramebufferTextureFormat::RGBA8,
				FramebufferTextureFormat::RED_INTEGER,
				FramebufferTextureFormat::Depth
			};
			m_PreviewFB = Framebuffer::Create(spec);
		}
		else if (m_PreviewFB->GetSpecification().Width != w || m_PreviewFB->GetSpecification().Height != h)
		{
			m_PreviewFB->Resize(w, h);
		}
	}

	void AssetAuthoringPanel::HandleOrbitCameraInput(
		PreviewOrbitCamera& cam, const glm::vec3& boundsCenter, float boundsRadius, bool hovered)
	{
		auto& io = ImGui::GetIO();
		if (hovered)
		{
			if (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Left))
			{
				const ImVec2 delta = io.MouseDelta;
				if (delta.x != 0.0f || delta.y != 0.0f)
				{
					cam.YawDeg -= delta.x * 0.45f;
					cam.PitchDeg = std::clamp(cam.PitchDeg + delta.y * 0.45f, -85.0f, 85.0f);
					cam.Dirty = true;
				}
			}
			if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
			{
				const ImVec2 delta = io.MouseDelta;
				const float panScale = std::max(0.002f, cam.Distance * 0.002f);
				const float yawRad = glm::radians(cam.YawDeg);
				const glm::vec3 right(std::cos(yawRad), 0.0f, -std::sin(yawRad));
				cam.Target -= right * (delta.x * panScale);
				cam.Target.y += delta.y * panScale;
				cam.Dirty = true;
			}
			if (io.MouseWheel != 0.0f)
			{
				cam.Distance = std::clamp(cam.Distance * std::pow(0.88f, io.MouseWheel), 0.25f, 200.0f);
				cam.Dirty = true;
			}
			if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_F))
			{
				cam.Target = boundsCenter;
				cam.Distance = std::max(0.8f, boundsRadius * 2.8f);
				cam.Dirty = true;
			}
		}
	}

	void AssetAuthoringPanel::Render3DPreviewBase(
		const PreviewOrbitCamera& cam, Ref<Model> model,
		const std::vector<glm::mat4>* skinPalette, bool wireframe,
		const std::function<void(const glm::mat4&)>& drawOverlays)
	{
		if (!m_PreviewFB)
			return;
		const auto t0 = std::chrono::steady_clock::now();
		const auto& spec = m_PreviewFB->GetSpecification();
		const float aspect = float(spec.Width) / float(std::max(1u, spec.Height));

		const float yaw = glm::radians(cam.YawDeg);
		const float pitch = glm::radians(cam.PitchDeg);
		// Adapt camera distance when viewport aspect < 1 so bounds never clip horizontally at 150/200% DPI.
		const float aspectDistFactor = aspect < 1.0f ? (1.0f / std::max(0.45f, aspect)) : 1.0f;
		const float effDist = cam.Distance * aspectDistFactor;
		const glm::vec3 offset(
			std::cos(pitch) * std::sin(yaw) * effDist,
			std::sin(pitch) * effDist,
			std::cos(pitch) * std::cos(yaw) * effDist);
		const glm::vec3 eye = cam.Target + offset;
		const glm::mat4 proj = glm::perspective(glm::radians(45.0f), aspect, 0.05f, 500.0f);
		const glm::mat4 view = glm::lookAt(eye, cam.Target, glm::vec3(0.0f, 1.0f, 0.0f));
		const glm::mat4 vp = proj * view;

		auto state = RenderCommand::CaptureState();
		m_PreviewFB->Bind();
		RenderCommand::SetClearColor({ 0.16f, 0.16f, 0.17f, 1.0f });
		RenderCommand::Clear();

		RenderCameraView rv;
		rv.Position = eye;
		rv.ViewProjection = vp;
		Renderer3D::BeginScene(rv);
		Renderer3D::Light key;
		key.Direction = glm::normalize(glm::vec3(-0.45f, -0.75f, -0.9f));
		key.CastShadows = false;
		Renderer3D::SetLighting({ key }, {});
		Renderer3D::Surface surface;
		surface.CastShadows = false;
		surface.ReceiveShadows = false;
		if (skinPalette && !skinPalette->empty())
			surface.Skin = CreateRef<std::vector<glm::mat4>>(*skinPalette);
		Renderer3D::SetSurface(surface);
		if (model)
			Renderer3D::DrawModel(model, glm::mat4(1.0f));
		(void)wireframe;
		Renderer3D::EndScene();
		m_PreviewFB->Unbind();

		if (drawOverlays)
			drawOverlays(vp);

		const auto t1 = std::chrono::steady_clock::now();
		m_Sessions.Telemetry().LastPreviewMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
		++m_Sessions.Telemetry().PreviewRenders;
	}

	bool AssetAuthoringPanel::ValidateSessionPayload(
		const AssetDocumentSession& session, const std::string& payload, std::string& error) const
	{
		switch (session.Key.Tool)
		{
		case AssetAuthoringToolKind::MeshCollider:
		{
			MeshColliderAsset tmp;
			return MeshColliderAsset::Decode(payload, tmp, error);
		}
		case AssetAuthoringToolKind::PhysicsAsset:
		{
			PhysicsAsset tmp;
			return PhysicsAsset::Decode(payload, tmp, error);
		}
		case AssetAuthoringToolKind::SoundGraph:
		{
			SoundGraphAsset tmp;
			SoundGraphProgram prog;
			return SoundGraphAsset::Decode(payload, tmp, error)
				&& prog.Compile(tmp, error, &AudioEngine::Get().GetBusGraph());
		}
		case AssetAuthoringToolKind::Material:
		{
			std::vector<uint8_t> artifact;
			return BuildMaterialArtifact(
				std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(payload.data()), payload.size()),
				artifact, error);
		}
		default:
			return true;
		}
	}

	void AssetAuthoringPanel::SaveActiveSession(AssetDocumentSession& session, bool forceOverwriteConflict)
	{
		std::string err;
		if (m_Sessions.CommitToDisk(session,
			[&](const std::string& text, std::string& e) { return ValidateSessionPayload(session, text, e); },
			err, forceOverwriteConflict))
		{
			if (!session.RelativePath.empty())
				AssetManager::Get().ImportAsset(session.RelativePath);
		}
	}

	const char* AssetAuthoringPanel::ToolLabel(AssetAuthoringToolKind kind) const noexcept
	{
		if (!m_ChineseUI)
			return AssetAuthoringToolName(kind);
		switch (kind)
		{
		case AssetAuthoringToolKind::StaticMesh: return "静态网格编辑器";
		case AssetAuthoringToolKind::Texture: return "纹理编辑器";
		case AssetAuthoringToolKind::MeshCollider: return "网格碰撞体编辑器";
		case AssetAuthoringToolKind::PhysicsAsset: return "物理资产编辑器";
		case AssetAuthoringToolKind::SoundGraph: return "声音图编辑器";
		case AssetAuthoringToolKind::Material: return "材质编辑器";
		}
		return "资产编辑器";
	}

	void AssetAuthoringPanel::SetStaticMeshSubTab(AssetHandle handle, int subTab, int uvChannel)
	{
		auto& st = m_MeshViews[static_cast<uint64_t>(handle)];
		st.ActiveSubTab = std::clamp(subTab, 0, 5);
		st.PendingSubTabSelect = st.ActiveSubTab;
		st.UVChannel = std::clamp(uvChannel, 0, 1);
		st.ShowBounds = true;
	}

	void AssetAuthoringPanel::SetColliderClearancePreview(
		AssetHandle handle, bool showTest, const std::string& resultText, const std::string& resultTextZh)
	{
		auto& st = m_ColliderViews[static_cast<uint64_t>(handle)];
		st.ShowArchwayTest = showTest;
		if (!resultText.empty())
			st.TestResult = resultText;
		if (!resultTextZh.empty())
			st.TestResultZh = resultTextZh;
	}

	void AssetAuthoringPanel::StartPhysicsPreviewSimulation(AssetHandle handle, int stepCount)
	{
		auto* s = m_Sessions.Find(handle, AssetAuthoringToolKind::PhysicsAsset);
		if (!s) return;
		auto& st = m_PhysicsViews[static_cast<uint64_t>(handle)];
		PhysicsAsset parsed;
		std::string err;
		if (PhysicsAsset::Decode(s->DraftPayload, parsed, err))
		{
			st.Asset = std::move(parsed);
			st.ParsedGeneration = s->PreviewGeneration;
		}
		std::vector<RagdollBoneConfig> cfgs;
		double sumW = 0.0;
		for (const auto& b : st.Asset.Bones) sumW += std::max(0.0f, b.MassWeight);
		if (sumW <= 0.0) sumW = 1.0;
		for (const auto& b : st.Asset.Bones)
		{
			RagdollBoneConfig c;
			c.BoneName = b.BonePath; c.ParentBone = b.ParentPath;
			c.MassFraction = float(std::max(0.0f, b.MassWeight) / sumW);
			c.CapsuleRadius = b.CapsuleRadius; c.CapsuleHalfHeight = b.CapsuleHalfHeight;
			c.LimitsEnabled = b.LimitsEnabled; c.SwingConeDeg = b.SwingConeDeg;
			c.TwistMinDeg = b.TwistMinDeg; c.TwistMaxDeg = b.TwistMaxDeg;
			cfgs.push_back(std::move(c));
		}
		st.SimController.Configure(cfgs, st.Asset.TotalMass);
		st.SimBindPoses.clear();
		for (size_t i = 0; i < st.Asset.Bones.size(); ++i)
			st.SimBindPoses.push_back({ { 0.0f, 1.0f + 0.25f * float(i), 0.0f }, glm::quat(1.0f, 0.0f, 0.0f, 0.0f) });
		st.SimController.ActivatePhysical(st.SimBindPoses, st.SimBindPoses, 1.0f / 60.0f);
		for (int i = 0; i < stepCount; ++i)
			st.SimController.Step(1.0f / 60.0f, 0.0f, &st.SimBindPoses);
		st.PreviewMode = 2;
		st.SimRunning = false;
	}

	void AssetAuthoringPanel::TriggerSoundGraphPreview(AssetHandle handle, uint64_t seed, const std::string& surface, float speed)
	{
		auto* s = m_Sessions.Find(handle, AssetAuthoringToolKind::SoundGraph);
		if (!s) return;
		auto& st = m_SoundViews[static_cast<uint64_t>(handle)];
		SoundGraphAsset parsed;
		std::string err;
		if (SoundGraphAsset::Decode(s->DraftPayload, parsed, err))
		{
			st.Asset = std::move(parsed);
			st.ParsedGeneration = s->PreviewGeneration;
			(void)st.Program.Compile(st.Asset, st.CompileError, &AudioEngine::Get().GetBusGraph());
		}
		st.AuditSeed = seed;
		std::snprintf(st.AuditSurface, sizeof(st.AuditSurface), "%s", surface.c_str());
		st.AuditSpeed = speed;
		if (st.Program.IsCompiled())
		{
			SoundGraphEvalContext ctx;
			ctx.Seed = seed;
			ctx.Sequence = 1;
			ctx.StringParams["surface"] = surface;
			ctx.FloatParams["speed"] = speed;
			ctx.Spatial = false;
			st.LastCommand = st.Program.Evaluate(ctx, &st.LastTrace);
			st.HasTrace = true;
		}
	}

	void AssetAuthoringPanel::DrawTopTabBarAndToolbar(AssetDocumentSession& session, bool* open)
	{
		(void)open;
		const float scale = EditorUI::Scale();

		// Tab bar for open asset documents (one-shot pending programmatic select avoids i=0 overwrite).
		if (ImGui::BeginTabBar("AssetAuthoringTabs", ImGuiTabBarFlags_AutoSelectNewTabs | ImGuiTabBarFlags_Reorderable))
		{
			auto& sessions = m_Sessions.GetSessions();
			const auto pending = m_PendingTabSelect;
			for (size_t i = 0; i < sessions.size(); ++i)
			{
				auto& s = sessions[i];
				std::string label = s.DisplayName + (s.Dirty ? " *" : "") + " [" + ToolLabel(s.Key.Tool) + "]###Tab_"
					+ std::to_string(static_cast<uint64_t>(s.Key.Handle)) + "_" + std::to_string(int(s.Key.Tool));
				bool tabOpen = true;
				ImGuiTabItemFlags flags = (pending && *pending == i) ? ImGuiTabItemFlags_SetSelected : 0;
				if (ImGui::BeginTabItem(label.c_str(), &tabOpen, flags))
				{
					if (!pending || *pending == i)
						m_Sessions.SetActiveIndex(i);
					ImGui::EndTabItem();
				}
				if (!tabOpen)
				{
					m_Sessions.RequestClose(i);
					break;
				}
			}
			m_PendingTabSelect.reset();
			ImGui::EndTabBar();
		}

		// Toolbar (~30px logical height).
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f * scale, 4.0f * scale));
		if (ImGui::Button(m_LeftTreeCollapsed ? Tr("Show Tree", "展开左树") : Tr("Hide Tree", "折叠左树")))
			m_LeftTreeCollapsed = !m_LeftTreeCollapsed;
		ImGui::SameLine();
		if (ImGui::Button(Tr("Locate Source", "定位源文件")) && m_Callbacks.LocateInContentBrowser && !session.AbsolutePath.empty())
			m_Callbacks.LocateInContentBrowser(session.AbsolutePath);

		const bool isTextDoc = session.Key.Tool == AssetAuthoringToolKind::MeshCollider
			|| session.Key.Tool == AssetAuthoringToolKind::PhysicsAsset
			|| session.Key.Tool == AssetAuthoringToolKind::SoundGraph
			|| session.Key.Tool == AssetAuthoringToolKind::Material;

		if (isTextDoc)
		{
			ImGui::SameLine();
			ImGui::BeginDisabled(!session.Writable || !session.Dirty || session.ExternalConflict);
			if (ImGui::Button(Tr("Save", "保存")))
				SaveActiveSession(session, false);
			ImGui::EndDisabled();

			ImGui::SameLine();
			if (ImGui::Button(Tr("Save Copy As...", "另存副本...")))
			{
				const std::string stem = PathToUTF8(session.AbsolutePath.stem()) + "_Copy" + PathToUTF8(session.AbsolutePath.extension());
				std::snprintf(m_SaveCopyNameBuf, sizeof(m_SaveCopyNameBuf), "%s", stem.c_str());
				m_OpenSaveCopyPopup = true;
			}

			ImGui::SameLine();
			ImGui::BeginDisabled(!session.CanUndo());
			if (ImGui::Button(Tr("Undo", "撤销")))
				m_Sessions.Undo(session);
			ImGui::EndDisabled();

			ImGui::SameLine();
			ImGui::BeginDisabled(!session.CanRedo());
			if (ImGui::Button(Tr("Redo", "重做")))
				m_Sessions.Redo(session);
			ImGui::EndDisabled();
		}

		// Inspector width preset selector (280 / 360 / 520 per design spec) + Language switch.
		ImGui::SameLine();
		ImGui::TextUnformatted(Tr("Width:", "属性栏:"));
		auto drawWidthPreset = [&](const char* lbl, float w) {
			ImGui::SameLine();
			const bool activePreset = std::abs(m_InspectorWidth - w) < 1.0f;
			if (activePreset)
			{
				const ImVec4 acc = ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive);
				ImGui::PushStyleColor(ImGuiCol_Button, acc);
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, acc);
			}
			if (ImGui::SmallButton(lbl)) m_InspectorWidth = w;
			if (activePreset) ImGui::PopStyleColor(2);
		};
		drawWidthPreset("280", 280.0f);
		drawWidthPreset("360", 360.0f);
		drawWidthPreset("520", 520.0f);
		ImGui::SameLine();
		if (ImGui::SmallButton(m_ChineseUI ? "EN" : "中文"))
			m_ChineseUI = !m_ChineseUI;

		ImGui::PopStyleVar();
		ImGui::Separator();

		// Global keyboard shortcuts (disabled while typing in text inputs).
		if (m_Focused && !ImGui::GetIO().WantTextInput && isTextDoc)
		{
			const bool ctrl = ImGui::GetIO().KeyCtrl;
			if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z))
			{
				if (ImGui::GetIO().KeyShift) m_Sessions.Redo(session);
				else m_Sessions.Undo(session);
			}
			else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y))
			{
				m_Sessions.Redo(session);
			}
			else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_S) && session.Writable && session.Dirty && !session.ExternalConflict)
			{
				SaveActiveSession(session, false);
			}
			else if (ImGui::IsKeyPressed(ImGuiKey_Escape) && session.InTransaction)
			{
				m_Sessions.CancelEditTransaction(session);
			}
		}
	}

	void AssetAuthoringPanel::DrawStatusBanners(AssetDocumentSession& session)
	{
		if (session.ReadOnlyPackage || !session.Writable)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ThemeWarnColor());
			ImGui::TextWrapped(Tr(
				"Read-only source (%s). In-place saving is disabled; use 'Save Copy As...' to write a copy into Assets/.",
				"只读来源（%s）。禁止原地写入，请点击“另存副本...”保存到可写项目 Assets/ 目录。"),
				PathToUTF8(session.RelativePath).c_str());
			ImGui::PopStyleColor();
		}
		if (session.IsMissing)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ThemeErrorColor());
			ImGui::TextWrapped(Tr(
				"Missing source asset on disk (Handle %llu, Path '%s'). Original identity is preserved.",
				"磁盘源资产丢失（句柄 %llu，路径“%s”）。已保留原句柄与路径供重新绑定。"),
				static_cast<unsigned long long>(static_cast<uint64_t>(session.Key.Handle)),
				PathToUTF8(session.RelativePath).c_str());
			ImGui::PopStyleColor();
		}
		if (session.ExternalConflict)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ThemeWarnColor());
			ImGui::TextWrapped("%s", Tr(
				"External disk modification detected while draft has unsaved changes. Save is paused.",
				"检测到外部磁盘修改冲突且当前草稿未保存，已暂停原地写入。"));
			ImGui::PopStyleColor();
			if (ImGui::SmallButton(Tr("View Diff", "查看差异"))) m_ShowConflictDiff = !m_ShowConflictDiff;
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Reload Disk (Discard Draft)", "重新载入（放弃草稿）"))) m_Sessions.ReloadFromDisk(session);
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Overwrite Disk", "覆盖磁盘"))) SaveActiveSession(session, true);
			if (m_ShowConflictDiff)
			{
				if (ImGui::BeginTable("ConflictDiff", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY, ImVec2(0, 140.0f * EditorUI::Scale())))
				{
					ImGui::TableSetupColumn(Tr("Local Draft", "本地草稿"));
					ImGui::TableSetupColumn(Tr("External Disk", "外部磁盘"));
					ImGui::TableHeadersRow();
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(session.DraftPayload.c_str());
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(session.ExternalDiskPayload.c_str());
					ImGui::EndTable();
				}
			}
		}
		if (!session.ValidationError.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ThemeErrorColor());
			ImGui::TextWrapped("%s: %s", Tr("Error", "错误"), session.ValidationError.c_str());
			ImGui::PopStyleColor();
		}
		else if (!session.StatusMessage.empty())
		{
			ImGui::TextDisabled("%s", session.StatusMessage.c_str());
		}
	}

	void AssetAuthoringPanel::DrawCloseConfirmationModal()
	{
		auto pending = m_Sessions.GetPendingCloseIndex();
		if (!pending)
			return;
		ImGui::OpenPopup("Unsaved Asset Changes");
		if (ImGui::BeginPopupModal("Unsaved Asset Changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			auto& sessions = m_Sessions.GetSessions();
			if (*pending < sessions.size())
			{
				auto& s = sessions[*pending];
				ImGui::TextWrapped("'%s' has unsaved changes. Save before closing?", s.DisplayName.c_str());
				ImGui::Separator();
				ImGui::BeginDisabled(!s.Writable || s.ExternalConflict);
				if (ImGui::Button("Save"))
				{
					SaveActiveSession(s, false);
					if (!s.Dirty)
						m_Sessions.ForceClose(*pending);
					ImGui::CloseCurrentPopup();
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				if (ImGui::Button("Discard"))
				{
					m_Sessions.ForceClose(*pending);
					ImGui::CloseCurrentPopup();
				}
				ImGui::SameLine();
				if (ImGui::Button("Cancel"))
				{
					m_Sessions.CancelPendingClose();
					ImGui::CloseCurrentPopup();
				}
			}
			else
			{
				m_Sessions.CancelPendingClose();
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	void AssetAuthoringPanel::DrawSaveCopyAsModal(AssetDocumentSession& session)
	{
		if (m_OpenSaveCopyPopup)
		{
			ImGui::OpenPopup("Save Asset Copy As");
			m_OpenSaveCopyPopup = false;
		}
		if (ImGui::BeginPopupModal("Save Asset Copy As", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::TextWrapped("Save a writable copy inside the project Assets folder:");
			ImGui::InputText("Filename", m_SaveCopyNameBuf, sizeof(m_SaveCopyNameBuf));
			if (ImGui::Button("Create Copy"))
			{
				const auto destRoot = !m_Sessions.GetProjectAssetsRoot().empty()
					? m_Sessions.GetProjectAssetsRoot() : session.AbsolutePath.parent_path();
				const auto dest = destRoot / UTF8ToPath(m_SaveCopyNameBuf);
				std::string err;
				if (m_Sessions.SaveCopyAs(session, dest,
					[&](const std::string& text, std::string& e) { return ValidateSessionPayload(session, text, e); }, err))
				{
					const AssetHandle newHandle = AssetManager::Get().ImportAsset(dest);
					if (static_cast<uint64_t>(newHandle) != 0)
						OpenAsset(newHandle, session.Key.Tool);
					ImGui::CloseCurrentPopup();
				}
				else
				{
					session.ValidationError = err;
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel"))
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}
	}

	void AssetAuthoringPanel::DrawMaterialWorkspace(AssetDocumentSession& session)
	{
		ImGui::TextUnformatted("Material Authoring Document (.tcmat)");
		ImGui::TextDisabled("Edit parameters in the YAML document or open Shader Graph for node-based shaders.");
		if (ImGui::Button("Open Shader Graph") && m_Callbacks.OpenShaderGraph)
			m_Callbacks.OpenShaderGraph();
		ImGui::Separator();

		std::string buf = session.DraftPayload;
		buf.resize(std::max<size_t>(buf.size() + 512, 4096));
		ImGui::BeginDisabled(!session.Writable);
		if (ImGui::InputTextMultiline("##MaterialSource", buf.data(), buf.size(),
			ImVec2(-1.0f, std::max(200.0f, ImGui::GetContentRegionAvail().y - 36.0f))))
		{
			buf.resize(std::strlen(buf.c_str()));
			m_Sessions.CommitEdit(session, "Edit Material", std::move(buf));
		}
		ImGui::EndDisabled();
	}

	void AssetAuthoringPanel::OnImGuiRender(bool* open, Scene* activeScene, Entity selectedEntity)
	{
		if (open && !*open)
		{
			// Pause any active ragdoll simulation when hidden per plan section 4.3.
			for (auto& [k, pv] : m_PhysicsViews)
				pv.SimRunning = false;
			m_Focused = false;
			return;
		}

		if (!(GImGui->NextWindowData.Flags & ImGuiNextWindowDataFlags_HasSize))
			ImGui::SetNextWindowSize(ImVec2(1180.0f * EditorUI::Scale(), 720.0f * EditorUI::Scale()), ImGuiCond_FirstUseEver);
		const std::string winTitle = std::string(Tr("Asset Editor", "资产编辑器")) + "###Asset Editor";
		if (!ImGui::Begin(winTitle.c_str(), open))
		{
			m_Focused = false;
			for (auto& [k, pv] : m_PhysicsViews)
				pv.SimRunning = false;
			ImGui::End();
			return;
		}
		m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

		if (ImGui::GetTime() >= m_NextExternalPollTime)
		{
			m_Sessions.PollExternalChanges();
			m_NextExternalPollTime = ImGui::GetTime() + 1.0;
		}

		auto* active = m_Sessions.GetActive();
		if (!active)
		{
			ImGui::TextWrapped("No asset document open. Double-click a Mesh, Texture, Material, Mesh Collider (.tccollider), Physics Asset (.tcphysics), or Sound Graph (.tcsound) in the Project browser to open it here.");
			ImGui::End();
			return;
		}

		DrawTopTabBarAndToolbar(*active, open);
		// Re-fetch active in case a tab was closed above.
		active = m_Sessions.GetActive();
		if (!active)
		{
			DrawCloseConfirmationModal();
			ImGui::End();
			return;
		}

		DrawStatusBanners(*active);

		// Keep the document (including unsaved changes) open when switching tools.
		if (active->Key.Tool == AssetAuthoringToolKind::StaticMesh ||
			active->Key.Tool == AssetAuthoringToolKind::PhysicsAsset)
		{
			if (ImGui::Button(Tr("Animation tools", "动画工具")))
				ImGui::OpenPopup("##MotionTools");
			if (ImGui::BeginPopup("##MotionTools"))
			{
				auto tool = [](const char* name, const std::function<void()>& open) {
					if (open && ImGui::MenuItem(name)) open();
				};
				tool(Tr("State machine", "动画状态机"), m_Callbacks.OpenAnimator);
				tool(Tr("Montage", "蒙太奇"), m_Callbacks.OpenMontageEditor);
				tool(Tr("Humanoid / IK", "人形映射 / IK"), m_Callbacks.OpenHumanoidAvatar);
				tool(Tr("Timeline", "时间轴"), m_Callbacks.OpenTimeline);
				ImGui::EndPopup();
			}
		}

		switch (active->Key.Tool)
		{
		case AssetAuthoringToolKind::StaticMesh:
			DrawStaticMeshWorkspace(*active, activeScene, selectedEntity);
			break;
		case AssetAuthoringToolKind::Texture:
			DrawTextureWorkspace(*active);
			break;
		case AssetAuthoringToolKind::MeshCollider:
			DrawColliderWorkspace(*active);
			break;
		case AssetAuthoringToolKind::PhysicsAsset:
			DrawPhysicsWorkspace(*active);
			break;
		case AssetAuthoringToolKind::SoundGraph:
			DrawSoundGraphWorkspace(*active);
			break;
		case AssetAuthoringToolKind::Material:
			DrawMaterialWorkspace(*active);
			break;
		}

		DrawSaveCopyAsModal(*active);
		DrawCloseConfirmationModal();
		ImGui::End();
	}

#include "AssetWorkspaceStaticMesh.inl"
#include "AssetWorkspaceTexture.inl"
#include "AssetWorkspaceCollider.inl"
#include "AssetWorkspacePhysics.inl"
#include "AssetWorkspaceSoundGraph.inl"

}
