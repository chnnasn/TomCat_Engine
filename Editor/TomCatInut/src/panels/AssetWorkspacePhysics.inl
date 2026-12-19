// Included inside namespace TomCat by AssetAuthoringPanel.cpp.

void AssetAuthoringPanel::DrawPhysicsWorkspace(AssetDocumentSession& session)
{
	auto& assets = AssetManager::Get();
	const uint64_t handleVal = static_cast<uint64_t>(session.Key.Handle);
	auto& state = m_PhysicsViews[handleVal];

	if (state.ParsedGeneration != session.PreviewGeneration)
	{
		PhysicsAsset parsed;
		std::string err;
		if (PhysicsAsset::Decode(session.DraftPayload, parsed, err))
		{
			state.Asset = std::move(parsed);
			state.SimRunning = false; // Editing geometry pauses simulation per plan 4.3.
			session.ValidationError.clear();
		}
		else if (!session.DraftPayload.empty())
		{
			session.ValidationError = err;
		}
		state.ParsedGeneration = session.PreviewGeneration;
	}

	if (state.LoadedMeshHandle != state.Asset.SourceMesh)
	{
		state.LoadedMeshHandle = state.Asset.SourceMesh;
		state.SourceModel.reset();
		if (static_cast<uint64_t>(state.Asset.SourceMesh) != 0)
		{
			auto loaded = assets.LoadMesh(state.Asset.SourceMesh);
			if (loaded.Succeeded())
			{
				state.SourceModel = Model::FromArtifact(loaded.Asset);
				glm::vec3 lo(-1.0f), hi(1.0f);
				if (state.SourceModel) state.SourceModel->GetBounds(lo, hi);
				state.Camera.Target = 0.5f * (lo + hi);
				state.Camera.Distance = std::max(1.4f, 1.6f * glm::length(hi - lo));
			}
		}
	}

	auto commitPhysics = [&](const char* label) {
		state.SimRunning = false;
		state.SimController.ReturnToAnimated();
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

	auto buildBindPoses = [&]() -> std::vector<RagdollBonePose> {
		std::vector<RagdollBonePose> poses;
		poses.reserve(state.Asset.Bones.size());
		for (size_t i = 0; i < state.Asset.Bones.size(); ++i)
		{
			RagdollBonePose p;
			p.Position = glm::vec3(0.0f, 0.8f + float(i) * 0.25f, 0.0f);
			p.Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			poses.push_back(p);
		}
		if (state.SourceModel && !state.SourceModel->GetSkeleton().Bones.empty())
		{
			const auto& rig = state.SourceModel->GetSkeleton();
			std::vector<BonePose> localPose;
			std::vector<glm::mat4> globals, palette;
			const int clipIdx = (state.PreviewMode == 1 && !rig.Clips.empty())
				? std::clamp(state.SelectedClip, 0, int(rig.Clips.size()) - 1) : -1;
			rig.Sample(clipIdx, state.AnimTime, localPose);
			rig.Matrices(localPose, globals, palette);

			std::vector<RagdollBoneConfig> cfgs;
			std::vector<int32_t> rigMap;
			PhysicsAssetBindingReport rep;
			if (state.Asset.BindToSkeleton(rig, state.Asset.TotalMass, cfgs, rigMap, rep))
			{
				poses.resize(rigMap.size());
				for (size_t i = 0; i < rigMap.size(); ++i)
				{
					const int32_t ri = rigMap[i];
					if (ri >= 0 && static_cast<size_t>(ri) < globals.size())
					{
						poses[i].Position = glm::vec3(globals[static_cast<size_t>(ri)][3]);
						poses[i].Rotation = glm::normalize(glm::quat_cast(glm::mat3(globals[static_cast<size_t>(ri)])));
					}
				}
			}
		}
		return poses;
	};

	auto startRagdollSim = [&]() {
		std::vector<RagdollBoneConfig> cfgs;
		std::vector<int32_t> rigMap;
		PhysicsAssetBindingReport rep;
		if (state.SourceModel && !state.SourceModel->GetSkeleton().Bones.empty()
			&& state.Asset.BindToSkeleton(state.SourceModel->GetSkeleton(), state.Asset.TotalMass, cfgs, rigMap, rep))
		{
			state.SimController.Configure(cfgs, state.Asset.TotalMass);
		}
		else
		{
			std::vector<RagdollBoneConfig> direct;
			double sumW = 0.0;
			for (const auto& b : state.Asset.Bones) sumW += std::max(0.0f, b.MassWeight);
			if (sumW <= 0.0) sumW = 1.0;
			for (const auto& b : state.Asset.Bones)
			{
				RagdollBoneConfig c;
				c.BoneName = b.BonePath;
				c.ParentBone = b.ParentPath;
				c.MassFraction = float(std::max(0.0f, b.MassWeight) / sumW);
				c.CapsuleRadius = b.CapsuleRadius;
				c.CapsuleHalfHeight = b.CapsuleHalfHeight;
				c.LimitsEnabled = b.LimitsEnabled;
				c.SwingConeDeg = b.SwingConeDeg;
				c.TwistMinDeg = b.TwistMinDeg;
				c.TwistMaxDeg = b.TwistMaxDeg;
				direct.push_back(std::move(c));
			}
			state.SimController.Configure(direct, state.Asset.TotalMass);
		}
		state.SimBindPoses = buildBindPoses();
		state.SimController.ActivatePhysical(state.SimBindPoses, state.SimBindPoses, 1.0f / 60.0f);
		state.PreviewMode = 2;
		state.SimRunning = true;
	};

	if (state.SimRunning && state.PreviewMode == 2)
		state.SimController.Step(1.0f / 60.0f, 0.0f, &state.SimBindPoses);
	else if (state.PreviewMode == 1 && state.SourceModel && !state.SourceModel->GetSkeleton().Clips.empty())
	{
		const float dur = state.SourceModel->GetSkeleton().Clips[static_cast<size_t>(std::clamp(state.SelectedClip, 0, int(state.SourceModel->GetSkeleton().Clips.size()) - 1))].Duration;
		if (dur > 0.0f) state.AnimTime = std::fmod(state.AnimTime + ImGui::GetIO().DeltaTime, dur);
	}

	const float scale = EditorUI::Scale();
	const float availW = ImGui::GetContentRegionAvail().x;
	const float availH = std::max(240.0f, ImGui::GetContentRegionAvail().y);
	const float leftW = m_LeftTreeCollapsed ? 0.0f : std::min(m_LeftTreeWidth * scale, availW * 0.28f);
	const float rightW = std::min(m_InspectorWidth * scale, availW * 0.45f);
	const float centerW = std::max(180.0f, availW - leftW - rightW - (leftW > 0.0f ? 12.0f : 6.0f));

	// Left skeleton bone path tree
	if (!m_LeftTreeCollapsed)
	{
		if (ImGui::BeginChild("PhysicsBonesTree", ImVec2(leftW, availH), true))
		{
			ImGui::Text("%s (%zu)", Tr("Bones", "骨架骨骼"), state.Asset.Bones.size());
			ImGui::Separator();
			for (size_t i = 0; i < state.Asset.Bones.size(); ++i)
			{
				const auto& b = state.Asset.Bones[i];
				std::string lbl = (b.FitLocked ? "[L] " : "") + b.BonePath;
				if (ImGui::Selectable(lbl.c_str(), state.SelectedBone == int(i)))
					state.SelectedBone = int(i);
			}
		}
		ImGui::EndChild();
		ImGui::SameLine();
	}

	// Center isolated ragdoll viewport + bottom transport controls
	if (ImGui::BeginChild("PhysicsViewport", ImVec2(centerW, availH), true))
	{
		ImGui::Checkbox(Tr("Capsules", "胶囊体"), &state.ShowCapsules);
		ImGui::SameLine();
		ImGui::Checkbox(Tr("Center of Mass", "质心"), &state.ShowCenterOfMass);
		ImGui::SameLine();
		if (ImGui::SmallButton(Tr("Avatar Panel", "人形映射面板")) && m_Callbacks.OpenHumanoidAvatar)
			m_Callbacks.OpenHumanoidAvatar();
		ImGui::SameLine();
		if (ImGui::SmallButton(Tr("Montage Panel", "蒙太奇面板")) && m_Callbacks.OpenMontageEditor)
			m_Callbacks.OpenMontageEditor();

		const float transportH = ImGui::GetFrameHeightWithSpacing() + 10.0f;
		const ImVec2 vpAvail = ImGui::GetContentRegionAvail();
		const uint32_t fbW = static_cast<uint32_t>(std::max(128.0f, vpAvail.x));
		const uint32_t fbH = static_cast<uint32_t>(std::max(128.0f, vpAvail.y - transportH));
		Ensure3DPreviewFramebuffer(fbW, fbH);

		const ImVec2 rectMin = ImGui::GetCursorScreenPos();
		const ImVec2 rectSize{ static_cast<float>(fbW), static_cast<float>(fbH) };
		glm::mat4 vpMat(1.0f);
		Render3DPreviewBase(state.Camera, state.SourceModel, nullptr, false,
			[&](const glm::mat4& vp) { vpMat = vp; });

		ImGui::Image(reinterpret_cast<ImTextureID>(m_PreviewFB->GetColorAttachmentUITextureID()),
			rectSize, ImVec2(0, 1), ImVec2(1, 0));
		HandleOrbitCameraInput(state.Camera, glm::vec3(0.0f, 1.0f, 0.0f), 1.5f, ImGui::IsItemHovered());

		ImDrawList* dl = ImGui::GetWindowDrawList();
		dl->PushClipRect(rectMin, ImVec2(rectMin.x + rectSize.x, rectMin.y + rectSize.y), true);
		const auto activeBodies = state.SimController.GetBodies();
		const auto poses = (state.PreviewMode == 2 && !activeBodies.empty()) ? std::vector<RagdollBonePose>{} : buildBindPoses();
		glm::vec3 comSum(0.0f);
		float massSum = 0.0f;
		for (size_t i = 0; i < state.Asset.Bones.size(); ++i)
		{
			const auto& b = state.Asset.Bones[i];
			glm::vec3 pos(0.0f, 0.5f + 0.25f * float(i), 0.0f);
			glm::quat rot(1.0f, 0.0f, 0.0f, 0.0f);
			if (state.PreviewMode == 2 && i < activeBodies.size())
			{
				pos = activeBodies[i].Position;
				rot = activeBodies[i].Rotation;
			}
			else if (i < poses.size())
			{
				pos = poses[i].Position;
				rot = poses[i].Rotation;
			}
			comSum += pos * std::max(0.01f, b.MassWeight);
			massSum += std::max(0.01f, b.MassWeight);
			if (state.ShowCapsules)
			{
				const bool sel = (int(i) == state.SelectedBone);
				const ImU32 col = sel ? IM_COL32(115, 225, 255, 255) : IM_COL32(235, 175, 95, 215);
				DrawProjectedWireCapsule(dl, vpMat, rectMin, rectSize, pos, rot, b.CapsuleRadius, b.CapsuleHalfHeight, col, sel ? 2.3f : 1.4f);
			}
		}
		if (state.ShowCenterOfMass && massSum > 0.0f)
		{
			ImVec2 comPt{};
			if (ProjectWorldToViewport(vpMat, comSum / massSum, rectMin, rectSize, comPt))
				dl->AddCircleFilled(comPt, 5.0f, IM_COL32(255, 95, 95, 255));
		}
		dl->PopClipRect();

		// Bottom simulation transport bar
		ImGui::Separator();
		if (ImGui::Button(Tr("Bind Pose", "绑定姿势"))) { state.PreviewMode = 0; state.SimRunning = false; state.SimController.ReturnToAnimated(); }
		ImGui::SameLine();
		if (ImGui::Button(Tr("Animation", "动画"))) { state.PreviewMode = 1; state.SimRunning = false; state.SimController.ReturnToAnimated(); }
		ImGui::SameLine();
		if (ImGui::Button(state.SimRunning ? Tr("Pause Sim", "暂停模拟") : Tr("Simulate", "物理模拟")))
		{
			if (!state.SimRunning && state.SimController.GetState() == RagdollState::Animated) startRagdollSim();
			else state.SimRunning = !state.SimRunning;
		}
		ImGui::SameLine();
		if (ImGui::Button(Tr("Step", "单步")))
		{
			if (state.SimController.GetState() == RagdollState::Animated) startRagdollSim();
			state.SimRunning = false;
			state.SimController.Step(1.0f / 60.0f, 0.0f, &state.SimBindPoses);
		}
		ImGui::SameLine();
		if (ImGui::Button(Tr("Recover", "恢复动画")))
		{
			state.SimController.BeginRecover(true, state.Asset.RecoverBlendDuration);
			state.SimRunning = true;
		}
		ImGui::SameLine();
		if (ImGui::Button(Tr("Reset", "重置")))
		{
			state.SimRunning = false;
			state.SimController.ReturnToAnimated();
			state.PreviewMode = 0;
		}
	}
	ImGui::EndChild();
	ImGui::SameLine();

	// Right Property Inspector (selected bone only + AutoFit diff + Read-only Diagnostics)
	if (ImGui::BeginChild("PhysicsInspector", ImVec2(rightW, availH), true))
	{
		ImGui::TextUnformatted(Tr("Physics Asset Settings", "物理资产设置"));
		ImGui::Separator();
		ImGui::BeginDisabled(!session.Writable);
		bool globalEdited = false;
		globalEdited |= EditorUI::DragFloat(Tr("Total Mass (kg)", "总质量（kg）"), &state.Asset.TotalMass, 0.5f, 1.0f, 10000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		globalEdited |= EditorUI::DragFloat(Tr("Recover Blend (s)", "恢复时间（秒）"), &state.Asset.RecoverBlendDuration, 0.01f, 0.05f, 5.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		globalEdited |= EditorUI::Checkbox(Tr("Start Physical", "启动即物理"), &state.Asset.StartPhysical);
		if (globalEdited)
			commitPhysics("Edit PhysicsAsset Defaults");

		if (state.SourceModel && !state.SourceModel->GetSkeleton().Bones.empty())
		{
			if (ImGui::Button(Tr("Refit Unlocked Bones", "重拟合未锁定骨骼")))
			{
				PhysicsAssetFitDiff diff;
				state.Asset = PhysicsAsset::AutoFitFromSkeleton(
					state.SourceModel->GetSkeleton(), state.Asset.SourceMesh,
					state.Asset.TotalMass, &state.Asset, &diff);
				state.LastFitDiff = std::move(diff);
				state.HasFitDiff = true;
				commitPhysics("Refit Unlocked Ragdoll Bones");
			}
			if (state.HasFitDiff)
			{
				ImGui::TextDisabled("Fit diff: +%zu added, -%zu removed, %zu updated, %zu locked kept",
					state.LastFitDiff.AddedBones.size(), state.LastFitDiff.RemovedBones.size(),
					state.LastFitDiff.UpdatedBones.size(), state.LastFitDiff.PreservedLockedBones.size());
			}
		}

		ImGui::Separator();
		if (!state.Asset.Bones.empty())
		{
			state.SelectedBone = std::clamp(state.SelectedBone, 0, int(state.Asset.Bones.size()) - 1);
			auto& bone = state.Asset.Bones[static_cast<size_t>(state.SelectedBone)];
			ImGui::TextWrapped("%s: %s", Tr("Bone", "骨骼"), bone.BonePath.c_str());
			ImGui::TextDisabled("%s: %s", Tr("Parent", "父骨骼"), bone.ParentPath.empty() ? Tr("(Root)", "（根骨骼）") : bone.ParentPath.c_str());

			bool boneEdited = false;
			boneEdited |= EditorUI::Checkbox(Tr("Lock Auto-Fit", "锁定拟合"), &bone.FitLocked);
			boneEdited |= EditorUI::DragFloat(Tr("Mass Weight", "质量权重"), &bone.MassWeight, 0.01f, 0.0f, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
			boneEdited |= EditorUI::DragFloat(Tr("Capsule Radius", "胶囊半径"), &bone.CapsuleRadius, 0.005f, 0.01f, 2.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
			boneEdited |= EditorUI::DragFloat(Tr("Capsule Half Height", "直柱半高"), &bone.CapsuleHalfHeight, 0.005f, 0.0f, 4.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
			boneEdited |= EditorUI::Checkbox(Tr("Joint Angular Limits", "关节角限位"), &bone.LimitsEnabled);
			if (bone.LimitsEnabled)
			{
				boneEdited |= EditorUI::SliderFloat(Tr("Swing Cone (deg)", "摆动锥角（度）"), &bone.SwingConeDeg, 0.0f, 175.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
				boneEdited |= EditorUI::SliderFloat(Tr("Twist Min (deg)", "最小扭转（度）"), &bone.TwistMinDeg, -175.0f, bone.TwistMaxDeg, "%.1f", ImGuiSliderFlags_AlwaysClamp);
				boneEdited |= EditorUI::SliderFloat(Tr("Twist Max (deg)", "最大扭转（度）"), &bone.TwistMaxDeg, bone.TwistMinDeg, 175.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
			}
			if (boneEdited)
				commitPhysics("Edit Ragdoll Bone");
		}
		ImGui::EndDisabled();

		if (ImGui::CollapsingHeader(Tr("Runtime Diagnostics", "运行时诊断"), ImGuiTreeNodeFlags_DefaultOpen))
		{
			const auto& diag = state.SimController.GetDiagnostics();
			ImGui::Text("%s: %.2f kg", Tr("Effective Total Mass", "实际有效总质量"), diag.EffectiveTotalMass);
			ImGui::Text("%s: %.4f m", Tr("Max Ground Penetration", "最大地面穿透"), diag.MaxGroundPenetration);
			ImGui::Text("%s: %.4f m", Tr("Max Bone Length Error", "最大骨长误差"), diag.MaxBoneLengthError);
			ImGui::Text("%s: %u", Tr("Recover Frames", "恢复帧数"), diag.RecoverFrameCount);
			ImGui::Text("%s: %u", Tr("Joint Limit Clamps", "限位约束次数"), diag.JointLimitClamps);
		}
	}
	ImGui::EndChild();
}
