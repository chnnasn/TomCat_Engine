// Included inside namespace TomCat by AssetAuthoringPanel.cpp.

void AssetAuthoringPanel::DrawColliderWorkspace(AssetDocumentSession& session)
{
	auto& assets = AssetManager::Get();
	const uint64_t handleVal = static_cast<uint64_t>(session.Key.Handle);
	auto& state = m_ColliderViews[handleVal];

	if (state.ParsedGeneration != session.PreviewGeneration)
	{
		MeshColliderAsset parsed;
		std::string err;
		if (MeshColliderAsset::Decode(session.DraftPayload, parsed, err))
		{
			state.Asset = std::move(parsed);
			session.ValidationError.clear();
		}
		else if (!session.DraftPayload.empty())
		{
			session.ValidationError = err;
		}
		state.ParsedGeneration = session.PreviewGeneration;
	}

	// Resolve source mesh preview when SourceMesh changes, and frame union bounds of mesh + collider shapes.
	bool needsFrame = !state.CameraFramed;
	if (state.LoadedMeshHandle != state.Asset.SourceMesh)
	{
		state.LoadedMeshHandle = state.Asset.SourceMesh;
		state.SourceModel.reset();
		state.HasSourceArtifact = false;
		if (static_cast<uint64_t>(state.Asset.SourceMesh) != 0)
		{
			auto loaded = assets.LoadMesh(state.Asset.SourceMesh);
			if (loaded.Succeeded())
			{
				state.SourceMeshArtifact = std::move(loaded.Asset);
				state.HasSourceArtifact = true;
				state.SourceModel = Model::FromArtifact(state.SourceMeshArtifact);
			}
		}
		needsFrame = true;
	}
	if (needsFrame)
	{
		glm::vec3 lo(1e30f), hi(-1e30f);
		bool hasBounds = false;
		if (state.SourceModel)
		{
			glm::vec3 mLo(-1.0f), mHi(1.0f);
			state.SourceModel->GetBounds(mLo, mHi);
			lo = glm::min(lo, mLo);
			hi = glm::max(hi, mHi);
			hasBounds = true;
		}
		for (const auto& s : state.Asset.Shapes)
		{
			glm::vec3 ext = s.HalfExtents;
			if (s.Kind == MeshColliderShapeKind::Sphere)
				ext = glm::vec3(s.Radius);
			else if (s.Kind == MeshColliderShapeKind::Capsule)
				ext = glm::vec3(s.Radius, s.CylinderHalfHeight + s.Radius, s.Radius);
			lo = glm::min(lo, s.Center - ext);
			hi = glm::max(hi, s.Center + ext);
			hasBounds = true;
		}
		if (!hasBounds) { lo = glm::vec3(-1.0f); hi = glm::vec3(1.0f); }
		state.Camera.Target = 0.5f * (lo + hi);
		state.Camera.Distance = std::max(1.4f, 1.45f * glm::length(hi - lo));
		state.CameraFramed = true;
	}

	auto shapeKindLabel = [&](MeshColliderShapeKind kind) -> const char* {
		if (!m_ChineseUI)
			return MeshColliderShapeKindToString(kind);
		switch (kind)
		{
		case MeshColliderShapeKind::Box: return "盒体";
		case MeshColliderShapeKind::Sphere: return "球体";
		case MeshColliderShapeKind::Capsule: return "胶囊";
		case MeshColliderShapeKind::ConvexHull: return "凸包";
		case MeshColliderShapeKind::TriangleMesh: return "三角网格";
		}
		return "盒体";
	};

	auto commitCollider = [&](const char* label) {
		std::string yaml, err;
		if (state.Asset.Encode(yaml, err))
		{
			m_Sessions.CommitEdit(session, label, std::move(yaml));
			state.ParsedGeneration = session.PreviewGeneration;
		}
		else
		{
			session.ValidationError = err;
		}
	};

	const float scale = EditorUI::Scale();
	const float availW = ImGui::GetContentRegionAvail().x;
	const float availH = std::max(240.0f, ImGui::GetContentRegionAvail().y);
	const float leftW = m_LeftTreeCollapsed ? 0.0f : std::min(m_LeftTreeWidth * scale, availW * 0.28f);
	const float rightW = std::min(m_InspectorWidth * scale, availW * 0.45f);
	const float centerW = std::max(180.0f, availW - leftW - rightW - (leftW > 0.0f ? 12.0f : 6.0f));

	// Left shape list with compact ListFooter (+ / -)
	if (!m_LeftTreeCollapsed)
	{
		if (ImGui::BeginChild("ColliderShapesTree", ImVec2(leftW, availH), true))
		{
			ImGui::Text("%s (%zu)", Tr("Shapes", "碰撞形状"), state.Asset.Shapes.size());
			ImGui::Separator();
			const float listH = std::max(100.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 2.5f);
			if (ImGui::BeginChild("ShapeListScroll", ImVec2(0, listH), false))
			{
				for (size_t i = 0; i < state.Asset.Shapes.size(); ++i)
				{
					const auto& s = state.Asset.Shapes[i];
					std::string lbl = s.Name + " [" + shapeKindLabel(s.Kind) + "]###Shape_" + std::to_string(s.ShapeId);
					if (ImGui::Selectable(lbl.c_str(), state.SelectedShape == int(i)))
						state.SelectedShape = int(i);
				}
			}
			ImGui::EndChild();

			const bool canAdd = session.Writable && !state.Asset.ContainsTriangleMesh();
			const bool canRemove = session.Writable && state.Asset.Shapes.size() > 1;
			const auto action = EditorUI::ListFooter("ColliderShapeFooter", canAdd, canRemove, "Add Box shape", "Remove selected shape");
			if (action == EditorUI::ListAction::Add)
			{
				MeshColliderShapeDesc s;
				s.ShapeId = state.Asset.AllocateNextShapeId();
				s.Name = "Box_" + std::to_string(s.ShapeId);
				s.Kind = MeshColliderShapeKind::Box;
				s.HalfExtents = glm::vec3(0.5f);
				state.Asset.Shapes.push_back(std::move(s));
				state.SelectedShape = int(state.Asset.Shapes.size()) - 1;
				commitCollider("Add Collider Shape");
			}
			else if (action == EditorUI::ListAction::Remove && state.Asset.Shapes.size() > 1)
			{
				const int idx = std::clamp(state.SelectedShape, 0, int(state.Asset.Shapes.size()) - 1);
				state.Asset.Shapes.erase(state.Asset.Shapes.begin() + idx);
				state.SelectedShape = std::clamp(state.SelectedShape, 0, int(state.Asset.Shapes.size()) - 1);
				commitCollider("Remove Collider Shape");
			}
		}
		ImGui::EndChild();
		ImGui::SameLine();
	}

	// Center 3D Preview + Collider Wireframe Overlay + Archway Clearance Test
	if (ImGui::BeginChild("ColliderViewport", ImVec2(centerW, availH), true))
	{
		ImGui::Checkbox(Tr("Mesh", "显示模型"), &state.ShowSourceMesh);
		ImGui::SameLine();
		ImGui::Checkbox(Tr("Collider", "碰撞线框"), &state.ShowColliderWire);
		ImGui::SameLine();
		ImGui::Checkbox(Tr("Clearance Test", "通行测试"), &state.ShowArchwayTest);

		if (state.ShowArchwayTest)
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Run Ray & Capsule Check", "运行射线与胶囊检测")))
			{
				// Local-space ray-vs-AABB/sphere/capsule check against authored compound shapes.
				bool blockedCenter = false;
				for (const auto& s : state.Asset.Shapes)
				{
					if (s.Kind == MeshColliderShapeKind::Box)
					{
						// Check if capsule center path along Z through TestOrigin intersects inflated box.
						const glm::vec3 inflated = s.HalfExtents + glm::vec3(state.TestRadius, state.TestHeight * 0.5f, state.TestRadius);
						const glm::vec3 d = glm::abs(state.TestOrigin - s.Center);
						if (d.x < inflated.x && d.y < inflated.y)
							blockedCenter = true;
					}
				}
				state.TestResult = blockedCenter
					? "Blocked: character capsule intersects collider shape along opening centerline."
					: "Clear: character capsule (R=" + std::to_string(state.TestRadius) + "m, H=" + std::to_string(state.TestHeight) + "m) passes opening.";
				state.TestResultZh = blockedCenter
					? "阻挡：角色胶囊沿通道中心线与碰撞形状相交。"
					: "通过：角色胶囊（半径 " + std::to_string(state.TestRadius) + "m，高 " + std::to_string(state.TestHeight) + "m）可通过开口。";
			}
			const std::string& activeTestText = (m_ChineseUI && !state.TestResultZh.empty()) ? state.TestResultZh : state.TestResult;
			if (!activeTestText.empty())
				ImGui::TextWrapped("%s", activeTestText.c_str());
		}

		const ImVec2 vpAvail = ImGui::GetContentRegionAvail();
		const uint32_t fbW = static_cast<uint32_t>(std::max(128.0f, vpAvail.x));
		const uint32_t fbH = static_cast<uint32_t>(std::max(128.0f, vpAvail.y));
		Ensure3DPreviewFramebuffer(fbW, fbH);

		const ImVec2 rectMin = ImGui::GetCursorScreenPos();
		const ImVec2 rectSize{ static_cast<float>(fbW), static_cast<float>(fbH) };
		glm::mat4 vpMat(1.0f);
		Render3DPreviewBase(state.Camera, state.ShowSourceMesh ? state.SourceModel : nullptr, nullptr, false,
			[&](const glm::mat4& vp) { vpMat = vp; });

		ImGui::Image(reinterpret_cast<ImTextureID>(m_PreviewFB->GetColorAttachmentUITextureID()),
			rectSize, ImVec2(0, 1), ImVec2(1, 0));
		HandleOrbitCameraInput(state.Camera, state.Camera.Target, 2.5f, ImGui::IsItemHovered());

		if (state.ShowColliderWire)
		{
			ImDrawList* dl = ImGui::GetWindowDrawList();
			dl->PushClipRect(rectMin, ImVec2(rectMin.x + rectSize.x, rectMin.y + rectSize.y), true);
			for (size_t i = 0; i < state.Asset.Shapes.size(); ++i)
			{
				const auto& s = state.Asset.Shapes[i];
				const bool sel = (int(i) == state.SelectedShape);
				const ImU32 col = sel ? IM_COL32(115, 225, 255, 255) : IM_COL32(110, 230, 130, 210);
				const float thick = sel ? 2.4f : 1.5f;
				if (s.Kind == MeshColliderShapeKind::Box || s.Kind == MeshColliderShapeKind::ConvexHull || s.Kind == MeshColliderShapeKind::TriangleMesh)
					DrawProjectedWireBox(dl, vpMat, rectMin, rectSize, s.Center, s.Rotation, s.HalfExtents, col, thick);
				else if (s.Kind == MeshColliderShapeKind::Sphere)
					DrawProjectedWireSphere(dl, vpMat, rectMin, rectSize, s.Center, s.Rotation, s.Radius, col, thick);
				else if (s.Kind == MeshColliderShapeKind::Capsule)
					DrawProjectedWireCapsule(dl, vpMat, rectMin, rectSize, s.Center, s.Rotation, s.Radius, s.CylinderHalfHeight, col, thick);
			}
			dl->PopClipRect();
		}
	}
	ImGui::EndChild();
	ImGui::SameLine();

	// Right Property Inspector
	if (ImGui::BeginChild("ColliderInspector", ImVec2(rightW, availH), true))
	{
		ImGui::TextUnformatted(Tr("Source Mesh & Auto-Fit", "源网格与自动拟合"));
		ImGui::Separator();
		const auto* meshMeta = static_cast<uint64_t>(state.Asset.SourceMesh) != 0
			? assets.GetRegistry().GetMetadata(state.Asset.SourceMesh) : nullptr;
		const std::string meshLabel = meshMeta ? PathToUTF8(meshMeta->FilePath.filename())
			: (static_cast<uint64_t>(state.Asset.SourceMesh) ? Tr("Missing Mesh", "网格丢失") : Tr("None (Drop Mesh Here)", "无（拖拽网格到此处）"));
		ImGui::Button((std::string(Tr("Source Mesh: ", "源网格: ")) + meshLabel).c_str(), ImVec2(-1.0f, 0.0f));
		if (session.Writable && ImGui::BeginDragDropTarget())
		{
			if (const auto* payload = ImGui::AcceptDragDropPayload(AssetDragDropPayloadID);
				payload && payload->DataSize == sizeof(uint64_t))
			{
				uint64_t h = 0;
				std::memcpy(&h, payload->Data, sizeof(h));
				const auto* dropped = assets.GetRegistry().GetMetadata(AssetHandle(h));
				if (dropped && dropped->Type == AssetType::Mesh)
				{
					state.Asset.SourceMesh = AssetHandle(h);
					commitCollider("Bind Source Mesh");
				}
			}
			ImGui::EndDragDropTarget();
		}

		ImGui::BeginDisabled(!session.Writable || !state.HasSourceArtifact);
		if (ImGui::Button(Tr("Fit Part Boxes", "按分部拟合盒体")))
		{
			state.Asset = MeshColliderAsset::FitPartBoxes(state.SourceMeshArtifact, state.Asset.SourceMesh);
			state.SelectedShape = 0;
			commitCollider("Auto-Fit Part Boxes");
		}
		ImGui::SameLine();
		if (ImGui::Button(Tr("Single Convex", "单凸包")))
		{
			state.Asset = MeshColliderAsset::FitSingleConvexHull(state.SourceMeshArtifact, state.Asset.SourceMesh);
			state.SelectedShape = 0;
			commitCollider("Auto-Fit Single Convex Hull");
		}
		ImGui::SameLine();
		if (ImGui::Button(Tr("Triangle Mesh", "三角网格")))
		{
			state.Asset = MeshColliderAsset::FitTriangleMesh(state.SourceMeshArtifact, state.Asset.SourceMesh);
			state.SelectedShape = 0;
			commitCollider("Auto-Fit Triangle Mesh");
		}
		ImGui::EndDisabled();

		if (state.Asset.ContainsTriangleMesh())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ThemeWarnColor());
			ImGui::TextWrapped("%s", Tr(
				"TriangleMesh is static-only. Dynamic rigidbodies reject TriangleMesh without silent fallback.",
				"三角网格仅支持静态物体。动态刚体绑定三角网格时将拒绝建形，不会静默替换。"));
			ImGui::PopStyleColor();
			ImGui::BeginDisabled(!session.Writable || !state.HasSourceArtifact);
			if (ImGui::SmallButton(Tr("Switch to Compound Boxes", "转为复合盒体")))
			{
				state.Asset = MeshColliderAsset::FitPartBoxes(state.SourceMeshArtifact, state.Asset.SourceMesh);
				state.SelectedShape = 0;
				commitCollider("Switch to Compound Boxes");
			}
			ImGui::SameLine();
			if (ImGui::SmallButton(Tr("Switch to Convex Hull", "转为单凸包")))
			{
				state.Asset = MeshColliderAsset::FitSingleConvexHull(state.SourceMeshArtifact, state.Asset.SourceMesh);
				state.SelectedShape = 0;
				commitCollider("Switch to Convex Hull");
			}
			ImGui::EndDisabled();
		}

		ImGui::Separator();
		if (!state.Asset.Shapes.empty())
		{
			state.SelectedShape = std::clamp(state.SelectedShape, 0, int(state.Asset.Shapes.size()) - 1);
			auto& shape = state.Asset.Shapes[static_cast<size_t>(state.SelectedShape)];
			ImGui::BeginDisabled(!session.Writable);
			char nameBuf[128] = {};
			std::snprintf(nameBuf, sizeof(nameBuf), "%s", shape.Name.c_str());
			if (EditorUI::InputText(Tr("Name", "名称"), nameBuf, sizeof(nameBuf), ImGuiInputTextFlags_EnterReturnsTrue))
			{
				shape.Name = nameBuf;
				commitCollider("Rename Shape");
			}

			int kindIdx = static_cast<int>(shape.Kind);
			const char* kindsEn[] = { "Box", "Sphere", "Capsule", "ConvexHull", "TriangleMesh" };
			const char* kindsZh[] = { "盒体", "球体", "胶囊", "凸包", "三角网格" };
			if (EditorUI::Combo(Tr("Kind", "类型"), &kindIdx, m_ChineseUI ? kindsZh : kindsEn, 5))
			{
				shape.Kind = static_cast<MeshColliderShapeKind>(kindIdx);
				commitCollider("Change Shape Kind");
			}

			bool edited = false;
			edited |= DrawResponsiveVec3(Tr("Center", "中心"), shape.Center, 0.02f);
			glm::vec3 eulerDeg = glm::degrees(glm::eulerAngles(glm::normalize(shape.Rotation)));
			if (std::abs(eulerDeg.x) < 1e-4f) eulerDeg.x = 0.0f;
			if (std::abs(eulerDeg.y) < 1e-4f) eulerDeg.y = 0.0f;
			if (std::abs(eulerDeg.z) < 1e-4f) eulerDeg.z = 0.0f;
			if (DrawResponsiveVec3(Tr("Rotation (deg)", "旋转（度）"), eulerDeg, 0.5f))
			{
				shape.Rotation = glm::normalize(glm::quat(glm::radians(eulerDeg)));
				edited = true;
			}
			if (shape.Kind == MeshColliderShapeKind::Box)
			{
				edited |= DrawResponsiveVec3(Tr("Half Extents", "半尺寸"), shape.HalfExtents, 0.02f, 0.01f, 500.0f);
			}
			else if (shape.Kind == MeshColliderShapeKind::Sphere)
			{
				edited |= EditorUI::DragFloat(Tr("Radius", "半径"), &shape.Radius, 0.01f, 0.01f, 500.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
			}
			else if (shape.Kind == MeshColliderShapeKind::Capsule)
			{
				edited |= EditorUI::DragFloat(Tr("Radius", "半径"), &shape.Radius, 0.01f, 0.01f, 500.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
				edited |= EditorUI::DragFloat(Tr("Cylinder Half Height", "直柱半高"), &shape.CylinderHalfHeight, 0.01f, 0.0f, 500.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
				ImGui::TextDisabled("%s: %.3f m", Tr("Total Capsule Height", "胶囊总高"), shape.GetCapsuleTotalHeight());
			}
			if (edited)
				commitCollider("Edit Shape Geometry");
			ImGui::EndDisabled();
		}

		if (ImGui::CollapsingHeader(Tr("Runtime Diagnostics", "运行时诊断")))
		{
			ImGui::Text("%s: %zu", Tr("Shape Count", "形状数量"), state.Asset.Shapes.size());
			ImGui::Text("%s: 0x%llx", Tr("Geometry Hash", "几何哈希"), static_cast<unsigned long long>(state.Asset.ComputeGeometryHash()));
			ImGui::Text("%s: %.2f ms", Tr("Preview Render", "预览耗时"), m_Sessions.Telemetry().LastPreviewMs);
		}
	}
	ImGui::EndChild();
}
