// Included inside namespace TomCat by AssetAuthoringPanel.cpp.

void AssetAuthoringPanel::DrawStaticMeshWorkspace(
	AssetDocumentSession& session, Scene* activeScene, Entity selectedEntity)
{
	(void)activeScene;
	auto& assets = AssetManager::Get();
	const uint64_t handleVal = static_cast<uint64_t>(session.Key.Handle);
	auto& state = m_MeshViews[handleVal];
	const uint64_t liveRev = assets.GetAssetImportRevision(session.Key.Handle);
	const auto* meta = assets.GetRegistry().GetMetadata(session.Key.Handle);

	if (state.LoadedHandle != session.Key.Handle || state.LoadedRevision != liveRev)
	{
		state.LoadedHandle = session.Key.Handle;
		state.LoadedRevision = liveRev;
		state.PreviewModel.reset();
		state.HasLoadedArtifact = false;
		auto loaded = assets.LoadMesh(session.Key.Handle);
		if (loaded.Succeeded())
		{
			state.LoadedArtifact = std::move(loaded.Asset);
			state.HasLoadedArtifact = true;
			state.PreviewModel = Model::FromArtifact(state.LoadedArtifact);
			state.Diagnostics = InspectMeshArtifactDiagnostics(state.LoadedArtifact);
			glm::vec3 lo(state.Diagnostics.BoundsMin[0], state.Diagnostics.BoundsMin[1], state.Diagnostics.BoundsMin[2]);
			glm::vec3 hi(state.Diagnostics.BoundsMax[0], state.Diagnostics.BoundsMax[1], state.Diagnostics.BoundsMax[2]);
			state.Camera.Target = 0.5f * (lo + hi);
			state.Camera.Distance = std::max(0.8f, 1.4f * glm::length(hi - lo));
			state.Camera.Dirty = true;
		}
		if (meta && !state.ImportDirty)
		{
			state.ImportBase = meta->ImportSettings;
			state.ImportDraft = meta->ImportSettings;
		}
	}

	// Sub-tabs: Preview | Import | Materials | UV | LOD | Sockets (one-shot pending select avoids i=0 overwrite).
	if (ImGui::BeginTabBar("StaticMeshSubTabs"))
	{
		const char* kTabsEn[] = { "Preview", "Import", "Materials", "UV", "LOD", "Sockets" };
		const char* kTabsZh[] = { "预览", "导入", "材质", "UV", "LOD", "挂点" };
		const auto pendingSub = state.PendingSubTabSelect;
		for (int i = 0; i < 6; ++i)
		{
			const ImGuiTabItemFlags tFlags = (pendingSub && *pendingSub == i) ? ImGuiTabItemFlags_SetSelected : 0;
			const char* lbl = m_ChineseUI ? kTabsZh[i] : kTabsEn[i];
			if (ImGui::BeginTabItem((std::string(lbl) + "###SMTab_" + std::to_string(i)).c_str(), nullptr, tFlags))
			{
				if (!pendingSub || *pendingSub == i)
					state.ActiveSubTab = i;
				ImGui::EndTabItem();
			}
		}
		state.PendingSubTabSelect.reset();
		ImGui::EndTabBar();
	}

	const float scale = EditorUI::Scale();
	const float availW = ImGui::GetContentRegionAvail().x;
	const float availH = std::max(240.0f, ImGui::GetContentRegionAvail().y);
	const float leftW = m_LeftTreeCollapsed ? 0.0f : std::min(m_LeftTreeWidth * scale, availW * 0.28f);
	const float rightW = std::min(m_InspectorWidth * scale, availW * 0.45f);
	const float centerW = std::max(180.0f, availW - leftW - rightW - (leftW > 0.0f ? 12.0f : 6.0f));

	// Left tree: mesh parts & bones
	if (!m_LeftTreeCollapsed)
	{
		if (ImGui::BeginChild("MeshPartsTree", ImVec2(leftW, availH), true))
		{
			ImGui::TextUnformatted(Tr("Parts / Submeshes", "分部 / 子网格"));
			ImGui::Separator();
			if (ImGui::Selectable(Tr("All Parts", "全部分部"), state.IsolatedPart == -1))
				state.IsolatedPart = -1;
			for (const auto& part : state.Diagnostics.Parts)
			{
				std::string lbl = part.Name + " (" + std::to_string(part.TriangleCount) + (m_ChineseUI ? " 面)" : " tris)");
				if (ImGui::Selectable(lbl.c_str(), state.IsolatedPart == int(part.PartIndex)))
				{
					state.IsolatedPart = int(part.PartIndex);
					state.SelectedMaterialSlot = int(part.PartIndex);
				}
			}
			if (state.HasLoadedArtifact && !state.LoadedArtifact.GetSkeleton().Bones.empty())
			{
				ImGui::Separator();
				ImGui::Text(Tr("Skeleton (%zu bones)", "骨架（%zu 根骨骼）"), state.LoadedArtifact.GetSkeleton().Bones.size());
				const auto bonePaths = PhysicsAsset::BuildSkeletonBonePaths(state.LoadedArtifact.GetSkeleton());
				for (size_t bi = 0; bi < bonePaths.size(); ++bi)
				{
					if (ImGui::Selectable(bonePaths[bi].c_str(), state.SelectedSocketBone == int(bi)))
						state.SelectedSocketBone = int(bi);
				}
			}
		}
		ImGui::EndChild();
		ImGui::SameLine();
	}

	// Center viewport (3D preview or UV canvas)
	if (ImGui::BeginChild("MeshCenterViewport", ImVec2(centerW, availH), true))
	{
		if (state.ActiveSubTab == 3 && state.HasLoadedArtifact)
		{
			// UV / UV2 2D Inspector Canvas
			ImGui::TextUnformatted(state.UVChannel == 0
				? Tr("UV0 Layout (Tileable Base UV)", "UV0 布局（基础平铺 UV）")
				: Tr("UV2 Layout (Lightmap UV Validation)", "UV2 布局（光照贴图 UV 校验）"));
			ImGui::SameLine();
			ImGui::Checkbox(Tr("Checkerboard", "棋盘背景"), &state.UVCheckerboard);
			const ImVec2 canvasAvail = ImGui::GetContentRegionAvail();
			const float side = std::max(140.0f, std::min(canvasAvail.x, canvasAvail.y) - 8.0f);
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const ImVec2 canvasMax(origin.x + side, origin.y + side);
			ImDrawList* dl = ImGui::GetWindowDrawList();
			dl->PushClipRect(origin, canvasMax, true);
			dl->AddRectFilled(origin, canvasMax, IM_COL32(34, 34, 38, 255));
			if (state.UVCheckerboard)
			{
				const int cells = 8;
				const float cs = side / float(cells);
				for (int y = 0; y < cells; ++y)
					for (int x = 0; x < cells; ++x)
						if (((x + y) & 1) == 0)
							dl->AddRectFilled(ImVec2(origin.x + x * cs, origin.y + y * cs),
								ImVec2(origin.x + (x + 1) * cs, origin.y + (y + 1) * cs), IM_COL32(46, 46, 52, 255));
			}
			dl->AddRect(origin, canvasMax, IM_COL32(110, 110, 120, 255));

			if (state.UVChannel == 1 && !state.Diagnostics.HasUV2)
			{
				const char* emptyMsg = Tr("No UV2 channel present in mesh artifact", "当前网格资产不包含 UV2 通道");
				const ImVec2 ts = ImGui::CalcTextSize(emptyMsg);
				const ImVec2 msgPos(origin.x + std::max(8.0f, (side - ts.x) * 0.5f), origin.y + (side - ts.y) * 0.5f);
				dl->AddRectFilled(ImVec2(msgPos.x - 10.0f, msgPos.y - 6.0f),
					ImVec2(msgPos.x + ts.x + 10.0f, msgPos.y + ts.y + 6.0f), IM_COL32(24, 24, 28, 215), 4.0f);
				dl->AddText(msgPos, IM_COL32(215, 215, 222, 255), emptyMsg);
			}
			else
			{
				std::unordered_set<uint32_t> badOob(state.Diagnostics.UV2Validation.OutOfBoundsTriangles.begin(),
					state.Diagnostics.UV2Validation.OutOfBoundsTriangles.end());
				std::unordered_set<uint32_t> badOverlap(state.Diagnostics.UV2Validation.OverlapTriangles.begin(),
					state.Diagnostics.UV2Validation.OverlapTriangles.end());

				const uint32_t triTotal = state.LoadedArtifact.GetIndexCount() / 3;
				const uint32_t triCap = std::min(triTotal, 6000u);
				for (uint32_t t = 0; t < triCap; ++t)
				{
					uint32_t i0 = 0, i1 = 0, i2 = 0;
					MeshArtifactVertex v0, v1, v2;
					if (!state.LoadedArtifact.DecodeIndex(t * 3 + 0, i0)
						|| !state.LoadedArtifact.DecodeIndex(t * 3 + 1, i1)
						|| !state.LoadedArtifact.DecodeIndex(t * 3 + 2, i2))
						continue;
					if (!state.LoadedArtifact.DecodeVertex(i0, v0)
						|| !state.LoadedArtifact.DecodeVertex(i1, v1)
						|| !state.LoadedArtifact.DecodeVertex(i2, v2))
						continue;
					const auto& a = state.UVChannel == 0 ? v0.TexCoord : v0.TexCoord2;
					const auto& b = state.UVChannel == 0 ? v1.TexCoord : v1.TexCoord2;
					const auto& c = state.UVChannel == 0 ? v2.TexCoord : v2.TexCoord2;
					const ImVec2 p0(origin.x + a[0] * side, origin.y + (1.0f - a[1]) * side);
					const ImVec2 p1(origin.x + b[0] * side, origin.y + (1.0f - b[1]) * side);
					const ImVec2 p2(origin.x + c[0] * side, origin.y + (1.0f - c[1]) * side);
					ImU32 col = IM_COL32(115, 195, 245, 200);
					if (state.UVChannel == 1)
					{
						if (badOob.contains(t)) col = IM_COL32(245, 95, 95, 240);
						else if (badOverlap.contains(t)) col = IM_COL32(245, 190, 75, 240);
					}
					dl->AddTriangle(p0, p1, p2, col, 1.0f);
				}
			}
			dl->PopClipRect();
			ImGui::Dummy(ImVec2(side, side));
		}
		else
		{
			// 3D Preview Toolbar (wrap automatically when viewport is narrow at high DPI)
			auto toolbarCheck = [](const char* label, bool* v, bool disabled = false) {
				const float needed = ImGui::CalcTextSize(label).x + ImGui::GetFrameHeight() + 18.0f;
				if (ImGui::GetCursorPosX() > 16.0f && ImGui::GetContentRegionAvail().x < needed)
					ImGui::NewLine();
				if (disabled) ImGui::BeginDisabled();
				ImGui::Checkbox(label, v);
				if (disabled) ImGui::EndDisabled();
				ImGui::SameLine();
			};
			toolbarCheck(Tr("Wireframe", "线框"), &state.ShowWireframe);
			toolbarCheck(Tr("Normals", "法线"), &state.ShowNormals);
			toolbarCheck(Tr("Tangents", "切线"), &state.ShowTangents, !state.Diagnostics.HasValidTangents);
			toolbarCheck(Tr("Bounds", "包围盒"), &state.ShowBounds);
			ImGui::NewLine();

			const ImVec2 vpAvail = ImGui::GetContentRegionAvail();
			const uint32_t fbW = static_cast<uint32_t>(std::max(128.0f, vpAvail.x));
			const uint32_t fbH = static_cast<uint32_t>(std::max(128.0f, vpAvail.y));
			Ensure3DPreviewFramebuffer(fbW, fbH);

			const ImVec2 rectMin = ImGui::GetCursorScreenPos();
			const ImVec2 rectSize{ static_cast<float>(fbW), static_cast<float>(fbH) };
			glm::mat4 vpMat(1.0f);
			Render3DPreviewBase(state.Camera, state.PreviewModel, nullptr, state.ShowWireframe,
				[&](const glm::mat4& vp) { vpMat = vp; });

			ImGui::Image(reinterpret_cast<ImTextureID>(m_PreviewFB->GetColorAttachmentUITextureID()),
				rectSize, ImVec2(0, 1), ImVec2(1, 0));
			const bool hovered = ImGui::IsItemHovered();
			const glm::vec3 lo(state.Diagnostics.BoundsMin[0], state.Diagnostics.BoundsMin[1], state.Diagnostics.BoundsMin[2]);
			const glm::vec3 hi(state.Diagnostics.BoundsMax[0], state.Diagnostics.BoundsMax[1], state.Diagnostics.BoundsMax[2]);
			HandleOrbitCameraInput(state.Camera, 0.5f * (lo + hi), std::max(0.1f, 0.5f * glm::length(hi - lo)), hovered);

			ImDrawList* dl = ImGui::GetWindowDrawList();
			dl->PushClipRect(rectMin, ImVec2(rectMin.x + rectSize.x, rectMin.y + rectSize.y), true);
			if (state.ShowBounds)
			{
				const glm::vec3 bCenter = 0.5f * (lo + hi);
				const glm::vec3 bHalf = glm::max(0.5f * (hi - lo), glm::vec3(0.01f));
				DrawProjectedWireBox(dl, vpMat, rectMin, rectSize, bCenter, glm::quat(1, 0, 0, 0), bHalf, IM_COL32(115, 220, 145, 220), 1.6f);
			}
			if (state.IsolatedPart >= 0 && static_cast<size_t>(state.IsolatedPart) < state.Diagnostics.Parts.size())
			{
				const auto& pd = state.Diagnostics.Parts[static_cast<size_t>(state.IsolatedPart)];
				const glm::vec3 plo(pd.BoundsMin[0], pd.BoundsMin[1], pd.BoundsMin[2]);
				const glm::vec3 phi(pd.BoundsMax[0], pd.BoundsMax[1], pd.BoundsMax[2]);
				DrawProjectedWireBox(dl, vpMat, rectMin, rectSize, 0.5f * (plo + phi), glm::quat(1, 0, 0, 0),
					glm::max(0.5f * (phi - plo), glm::vec3(0.01f)), IM_COL32(95, 190, 255, 235), 2.0f);
			}
			dl->PopClipRect();
		}
	}
	ImGui::EndChild();
	ImGui::SameLine();

	// Right properties column
	if (ImGui::BeginChild("MeshInspector", ImVec2(rightW, availH), true))
	{
		if (state.ActiveSubTab == 0)
		{
			ImGui::TextUnformatted(Tr("Geometry Summary", "几何统计"));
			ImGui::Separator();
			ImGui::Text("%s: %u", Tr("Vertices", "顶点数"), state.Diagnostics.VertexCount);
			ImGui::Text("%s: %u", Tr("Indices", "索引数"), state.Diagnostics.IndexCount);
			ImGui::Text("%s: %u", Tr("Triangles", "三角形数"), state.Diagnostics.TriangleCount);
			ImGui::Text("%s: %zu", Tr("Parts", "分部数"), state.Diagnostics.Parts.size());
			ImGui::Text("%s: %s", Tr("UV2 Present", "包含 UV2"), state.Diagnostics.HasUV2 ? Tr("Yes", "是") : Tr("No", "否"));
			if (!state.Diagnostics.HasValidTangents && !state.Diagnostics.TangentUnavailableReason.empty())
				ImGui::TextWrapped("Tangents unavailable: %s", state.Diagnostics.TangentUnavailableReason.c_str());
			ImGui::Separator();
			if (ImGui::Button(Tr("Create Mesh Collider (.tccollider)", "生成网格碰撞体 (.tccollider)")) && session.Writable)
			{
				auto fitted = MeshColliderAsset::FitPartBoxes(state.LoadedArtifact, session.Key.Handle);
				std::string yaml, err;
				if (fitted.Encode(yaml, err))
				{
					const auto outPath = session.AbsolutePath.parent_path()
						/ UTF8ToPath(PathToUTF8(session.AbsolutePath.stem()) + ".tccollider");
					if (FileSystem::WriteFileAtomically(outPath, yaml, err))
					{
						const AssetHandle colHandle = assets.ImportAsset(outPath);
						if (static_cast<uint64_t>(colHandle) != 0)
							OpenAsset(colHandle, AssetAuthoringToolKind::MeshCollider);
					}
				}
			}
			if (state.HasLoadedArtifact && !state.LoadedArtifact.GetSkeleton().Bones.empty())
			{
				if (ImGui::Button(Tr("Create Physics Asset (.tcphysics)", "生成物理资产 (.tcphysics)")) && session.Writable)
				{
					auto fitted = PhysicsAsset::AutoFitFromSkeleton(state.LoadedArtifact.GetSkeleton(), session.Key.Handle);
					std::string yaml, err;
					if (fitted.Encode(yaml, err))
					{
						const auto outPath = session.AbsolutePath.parent_path()
							/ UTF8ToPath(PathToUTF8(session.AbsolutePath.stem()) + ".tcphysics");
						if (FileSystem::WriteFileAtomically(outPath, yaml, err))
						{
							const AssetHandle physHandle = assets.ImportAsset(outPath);
							if (static_cast<uint64_t>(physHandle) != 0)
								OpenAsset(physHandle, AssetAuthoringToolKind::PhysicsAsset);
						}
					}
				}
			}
		}
		else if (state.ActiveSubTab == 1)
		{
			ImGui::TextUnformatted("Model Import Settings (.tcmeta)");
			ImGui::Separator();
			float modelScale = 1.0f;
			if (auto it = state.ImportDraft.find("modelScale"); it != state.ImportDraft.end())
			{
				try { modelScale = std::clamp(std::stof(it->second), 0.001f, 10000.0f); } catch (...) {}
			}
			bool flipUVs = true;
			if (auto it = state.ImportDraft.find("flipUVs"); it != state.ImportDraft.end())
				flipUVs = (it->second != "false" && it->second != "0");
			bool importAnims = true;
			if (auto it = state.ImportDraft.find("importAnimations"); it != state.ImportDraft.end())
				importAnims = (it->second != "false" && it->second != "0");

			ImGui::BeginDisabled(!session.Writable);
			if (EditorUI::DragFloat("Scale Factor", &modelScale, 0.01f, 0.001f, 10000.0f, "%.4f", ImGuiSliderFlags_AlwaysClamp))
			{
				std::ostringstream ss; ss.imbue(std::locale::classic()); ss << modelScale;
				if (std::abs(modelScale - 1.0f) > 1e-5f) state.ImportDraft["modelScale"] = ss.str();
				else state.ImportDraft.erase("modelScale");
			}
			if (EditorUI::Checkbox("Flip UVs", &flipUVs))
			{
				if (!flipUVs) state.ImportDraft["flipUVs"] = "false";
				else state.ImportDraft.erase("flipUVs");
			}
			if (EditorUI::Checkbox("Import Animations", &importAnims))
			{
				if (!importAnims) state.ImportDraft["importAnimations"] = "false";
				else state.ImportDraft.erase("importAnimations");
			}
			state.ImportDirty = (state.ImportDraft != state.ImportBase);
			ImGui::BeginDisabled(!state.ImportDirty);
			if (DocumentCommands::Button("Apply & Reimport"))
			{
				if (assets.SetImportSettings(session.Key.Handle, state.ImportDraft))
				{
					state.ImportBase = state.ImportDraft;
					state.ImportDirty = false;
					state.ImportMessage = "Applied & reimported. Dependent colliders and skeletons will refresh.";
				}
				else
				{
					state.ImportMessage = "Failed to save import settings.";
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Revert"))
			{
				state.ImportDraft = state.ImportBase;
				state.ImportDirty = false;
			}
			ImGui::EndDisabled();
			ImGui::EndDisabled();
			if (!state.ImportMessage.empty())
				ImGui::TextWrapped("%s", state.ImportMessage.c_str());
		}
		else if (state.ActiveSubTab == 2)
		{
			ImGui::TextUnformatted("Material Slots (Original Indices)");
			ImGui::Separator();
			const size_t slotCount = state.PreviewModel ? state.PreviewModel->GetSubmeshes().size() : 0;
			ImGui::Text("Slots: %zu (fixed model slots)", slotCount);
			if (ImGui::BeginChild("MatSlotList", ImVec2(0, std::min(160.0f * scale, float(std::max<size_t>(1, slotCount)) * 26.0f * scale + 8.0f)), true))
			{
				for (size_t i = 0; i < slotCount; ++i)
				{
					std::string lbl = "Slot " + std::to_string(i) + " [Embedded Read-Only]";
					if (ImGui::Selectable(lbl.c_str(), state.SelectedMaterialSlot == int(i)))
						state.SelectedMaterialSlot = int(i);
				}
			}
			ImGui::EndChild();
			if (ImGui::Button("Open Shader Graph") && m_Callbacks.OpenShaderGraph)
				m_Callbacks.OpenShaderGraph();
			if (selectedEntity && m_Callbacks.ClearSelectedInstanceMaterialOverride)
			{
				if (ImGui::Button("Clear Selected Instance Override"))
					m_Callbacks.ClearSelectedInstanceMaterialOverride(state.SelectedMaterialSlot);
			}
		}
		else if (state.ActiveSubTab == 3)
		{
			ImGui::TextUnformatted("UV / Lightmap UV2 Inspection");
			ImGui::Separator();
			const char* chItems[] = { "UV0 (Base)", "UV2 (Lightmap)" };
			EditorUI::Combo("Channel", &state.UVChannel, chItems, 2);
			if (state.UVChannel == 0)
			{
				ImGui::TextWrapped("Base UV0 allows tiling outside [0, 1]. Lightmap validation applies only to UV2.");
			}
			else if (!state.Diagnostics.HasUV2)
			{
				ImGui::TextWrapped("This mesh artifact does not contain a UV2 channel.");
			}
			else
			{
				const auto& v = state.Diagnostics.UV2Validation;
				ImGui::Text("Valid: %s", v.Valid ? "Pass" : "Issues Detected");
				ImGui::Text("Out-of-bounds triangles: %zu", v.OutOfBoundsTriangles.size());
				ImGui::Text("Degenerate triangles: %zu", v.DegenerateTriangles.size());
				ImGui::Text("Overlapping triangles: %zu", v.OverlapTriangles.size());
				ImGui::Text("Min UV Margin: %.4f", v.MinMargin);
			}
		}
		else if (state.ActiveSubTab == 4)
		{
			ImGui::TextUnformatted("LOD Chain Diagnostics");
			ImGui::Separator();
			const char* modes[] = { "Auto", "Lock Level", "Side-by-Side" };
			EditorUI::Combo("Mode", &state.LodMode, modes, 3);
			if (state.LodMode == 1)
				EditorUI::SliderInt("Locked LOD", &state.LockedLod, 0, 3);
			ImGui::TextDisabled("Model LOD is separate from World HLOD. M1 inspects real imported levels.");
			for (const auto& pd : state.Diagnostics.Parts)
			{
				if (ImGui::TreeNodeEx(pd.Name.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
				{
					for (const auto& ld : pd.Lods)
						ImGui::BulletText("LOD %u: %u tris (target %u, %u indices)", ld.Level, ld.ActualTriangles, ld.TargetTriangles, ld.ActualIndices);
					if (!pd.LodSkipReason.empty())
						ImGui::TextWrapped("%s", pd.LodSkipReason.c_str());
					ImGui::TreePop();
				}
			}
		}
		else if (state.ActiveSubTab == 5)
		{
			ImGui::TextUnformatted("Sockets / Bone Attachments");
			ImGui::Separator();
			if (!state.HasLoadedArtifact || state.LoadedArtifact.GetSkeleton().Bones.empty())
			{
				ImGui::TextWrapped("Static mesh shared Socket persistence format is not enabled in M1. Select a skeletal mesh to create BoneAttachmentComponent entries on a scene entity.");
			}
			else
			{
				const auto bonePaths = PhysicsAsset::BuildSkeletonBonePaths(state.LoadedArtifact.GetSkeleton());
				state.SelectedSocketBone = std::clamp(state.SelectedSocketBone, 0, std::max(0, int(bonePaths.size()) - 1));
				ImGui::TextWrapped("Target Bone: %s", bonePaths[static_cast<size_t>(state.SelectedSocketBone)].c_str());
				DrawResponsiveVec3("Local Offset", state.SocketOffset, 0.01f);
				ImGui::BeginDisabled(!selectedEntity || !m_Callbacks.CreateBoneAttachmentOnSelected);
				if (ImGui::Button("Create BoneAttachmentComponent"))
					m_Callbacks.CreateBoneAttachmentOnSelected(bonePaths[static_cast<size_t>(state.SelectedSocketBone)], state.SocketOffset);
				ImGui::EndDisabled();
				if (!selectedEntity)
					ImGui::TextDisabled("Select an entity in Hierarchy to attach.");
			}
		}
	}
	ImGui::EndChild();
}
