// Included inside namespace TomCat by AssetAuthoringPanel.cpp.

void AssetAuthoringPanel::DrawSoundGraphWorkspace(AssetDocumentSession& session)
{
	const uint64_t handleVal = static_cast<uint64_t>(session.Key.Handle);
	auto& state = m_SoundViews[handleVal];

	if (state.ParsedGeneration != session.PreviewGeneration)
	{
		SoundGraphAsset parsed;
		std::string err;
		if (SoundGraphAsset::Decode(session.DraftPayload, parsed, err))
		{
			state.Asset = std::move(parsed);
			state.AuditSeed = state.Asset.DefaultSeed;
			if (!state.Program.Compile(state.Asset, state.CompileError, &AudioEngine::Get().GetBusGraph()))
				session.ValidationError = state.CompileError;
			else
				session.ValidationError.clear();
		}
		else if (!session.DraftPayload.empty())
		{
			session.ValidationError = err;
		}
		state.ParsedGeneration = session.PreviewGeneration;
	}

	auto commitGraph = [&](const char* label) {
		std::string yaml, err;
		if (state.Asset.Encode(yaml, err))
		{
			m_Sessions.CommitEdit(session, label, std::move(yaml));
			state.ParsedGeneration = session.PreviewGeneration;
			state.Program.Compile(state.Asset, state.CompileError, &AudioEngine::Get().GetBusGraph());
		}
		else
		{
			state.CompileError = err;
			session.ValidationError = err;
		}
	};

	const float scale = EditorUI::Scale();
	const float availW = ImGui::GetContentRegionAvail().x;
	const float availH = std::max(240.0f, ImGui::GetContentRegionAvail().y);
	const float rightW = std::min(m_InspectorWidth * scale, availW * 0.45f);
	const float canvasW = std::max(220.0f, availW - rightW - 8.0f);

	// Left/Center Node Graph Canvas
	if (ImGui::BeginChild("SoundGraphCanvasPane", ImVec2(canvasW, availH), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		if (ImGui::SmallButton(Tr("Reset Zoom", "重置缩放"))) { state.Zoom = 1.0f; }
		ImGui::SameLine();
		if (ImGui::SmallButton(Tr("Frame All", "居中适配")))
		{
			state.Zoom = 1.0f;
			state.Pan = glm::vec2(24.0f, 24.0f);
		}
		ImGui::SameLine();
		ImGui::TextDisabled(Tr("Zoom %.0f%%", "缩放 %.0f%%"), state.Zoom * 100.0f);
		ImGui::SameLine();
		ImGui::BeginDisabled(!session.Writable);
		if (ImGui::SmallButton(Tr("+ Clip", "+ 片段")))
		{
			SoundGraphNode n;
			n.Id = state.Asset.AllocateNextNodeId();
			n.Kind = SoundGraphNodeKind::Clip;
			n.Name = "Clip_" + std::to_string(n.Id);
			n.PosX = 480.0f;
			n.PosY = 120.0f + float(state.Asset.Nodes.size()) * 32.0f;
			state.Asset.Nodes.push_back(std::move(n));
			state.SelectedNodeId = state.Asset.Nodes.back().Id;
			commitGraph("Add Clip Node");
		}
		ImGui::SameLine();
		if (ImGui::SmallButton(Tr("+ Gain", "+ 增益")))
		{
			SoundGraphNode n;
			n.Id = state.Asset.AllocateNextNodeId();
			n.Kind = SoundGraphNodeKind::Gain;
			n.Name = "Gain_" + std::to_string(n.Id);
			n.PosX = 680.0f;
			n.PosY = 160.0f;
			state.Asset.Nodes.push_back(std::move(n));
			state.SelectedNodeId = state.Asset.Nodes.back().Id;
			commitGraph("Add Gain Node");
		}
		ImGui::EndDisabled();
		ImGui::Separator();

		const ImVec2 canvasMin = ImGui::GetCursorScreenPos();
		const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
		const ImVec2 canvasMax(canvasMin.x + canvasSize.x, canvasMin.y + canvasSize.y);
		ImDrawList* dl = ImGui::GetWindowDrawList();
		const bool lightTheme = IsLightImGuiTheme();
		dl->PushClipRect(canvasMin, canvasMax, true);
		dl->AddRectFilled(canvasMin, canvasMax, lightTheme ? IM_COL32(218, 220, 224, 255) : IM_COL32(34, 34, 36, 255));

		// Background grid scaled with Zoom & Pan
		const float gridStep = 32.0f * state.Zoom;
		const ImU32 gridCol = lightTheme ? IM_COL32(198, 200, 206, 255) : IM_COL32(48, 48, 52, 255);
		if (gridStep >= 8.0f)
		{
			for (float x = std::fmod(state.Pan.x, gridStep); x < canvasSize.x; x += gridStep)
				dl->AddLine(ImVec2(canvasMin.x + x, canvasMin.y), ImVec2(canvasMin.x + x, canvasMax.y), gridCol);
			for (float y = std::fmod(state.Pan.y, gridStep); y < canvasSize.y; y += gridStep)
				dl->AddLine(ImVec2(canvasMin.x, canvasMin.y + y), ImVec2(canvasMax.x, canvasMin.y + y), gridCol);
		}

		// Mouse-anchor zoom + middle-drag pan (matching AnimatorGraphView conventions)
		const bool canvasHovered = ImGui::IsMouseHoveringRect(canvasMin, canvasMax);
		if (canvasHovered)
		{
			auto& io = ImGui::GetIO();
			if (io.MouseWheel != 0.0f)
			{
				const float oldZoom = state.Zoom;
				const float newZoom = std::clamp(oldZoom * std::pow(1.12f, io.MouseWheel), 0.35f, 2.5f);
				const ImVec2 rel(io.MousePos.x - canvasMin.x, io.MousePos.y - canvasMin.y);
				state.Pan.x = rel.x - (rel.x - state.Pan.x) * (newZoom / oldZoom);
				state.Pan.y = rel.y - (rel.y - state.Pan.y) * (newZoom / oldZoom);
				state.Zoom = newZoom;
			}
			if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
			{
				state.Pan.x += io.MouseDelta.x;
				state.Pan.y += io.MouseDelta.y;
			}
		}

		auto toScreen = [&](float gx, float gy) -> ImVec2 {
			return ImVec2(canvasMin.x + state.Pan.x + gx * state.Zoom, canvasMin.y + state.Pan.y + gy * state.Zoom);
		};

		// Edges colored by wire type (Trigger=amber, Number=cyan, ClipRef=green)
		std::unordered_map<uint64_t, const SoundGraphNode*> nodeById;
		for (const auto& n : state.Asset.Nodes) nodeById[n.Id] = &n;
		const float nodeW = 156.0f * state.Zoom * scale;
		const float nodeH = 54.0f * state.Zoom * scale;
		for (const auto& e : state.Asset.Edges)
		{
			auto fi = nodeById.find(e.FromNode);
			auto ti = nodeById.find(e.ToNode);
			if (fi == nodeById.end() || ti == nodeById.end()) continue;
			const ImVec2 a = toScreen(fi->second->PosX + 156.0f * scale, fi->second->PosY + 27.0f * scale);
			const ImVec2 b = toScreen(ti->second->PosX, ti->second->PosY + 27.0f * scale);
			const ImU32 wireCol = lightTheme
				? (e.Kind == SoundGraphWireKind::Trigger ? IM_COL32(185, 112, 16, 240)
					: e.Kind == SoundGraphWireKind::Number ? IM_COL32(24, 115, 175, 240)
					: IM_COL32(34, 138, 62, 240))
				: (e.Kind == SoundGraphWireKind::Trigger ? IM_COL32(235, 185, 85, 230)
					: e.Kind == SoundGraphWireKind::Number ? IM_COL32(95, 195, 245, 230)
					: IM_COL32(115, 225, 145, 230));
			const float dx = std::max(40.0f * state.Zoom, std::abs(b.x - a.x) * 0.45f);
			dl->AddBezierCubic(a, ImVec2(a.x + dx, a.y), ImVec2(b.x - dx, b.y), b, wireCol, 2.0f * state.Zoom);
		}

		// Nodes
		for (auto& n : state.Asset.Nodes)
		{
			const ImVec2 p0 = toScreen(n.PosX, n.PosY);
			const ImVec2 p1(p0.x + nodeW, p0.y + nodeH);
			const bool selected = (state.SelectedNodeId == n.Id);
			const bool hit = state.HasTrace && std::find(state.LastTrace.VisitedNodeIds.begin(), state.LastTrace.VisitedNodeIds.end(), n.Id) != state.LastTrace.VisitedNodeIds.end();
			const ImU32 bg = lightTheme
				? (selected ? IM_COL32(212, 230, 247, 255) : IM_COL32(244, 244, 244, 255))
				: (selected ? IM_COL32(48, 79, 107, 255) : IM_COL32(54, 54, 58, 255));
			const ImU32 border = hit ? (lightTheme ? IM_COL32(30, 148, 64, 255) : IM_COL32(115, 235, 145, 255))
				: (selected ? (lightTheme ? IM_COL32(35, 104, 159, 255) : IM_COL32(117, 183, 233, 255))
					: (lightTheme ? IM_COL32(170, 170, 176, 255) : IM_COL32(92, 92, 98, 255)));
			const ImU32 titleCol = lightTheme ? IM_COL32(35, 35, 35, 255) : IM_COL32(222, 222, 222, 255);
			const ImU32 subCol = lightTheme ? IM_COL32(91, 91, 91, 255) : IM_COL32(165, 165, 172, 255);
			dl->AddRectFilled(p0, p1, bg, 3.0f);
			dl->AddRect(p0, p1, border, 3.0f, 0, selected || hit ? 2.0f : 1.0f);
			dl->AddText(ImVec2(p0.x + 8.0f * scale, p0.y + 6.0f * scale), titleCol, n.Name.c_str());
			dl->AddText(ImVec2(p0.x + 8.0f * scale, p0.y + 26.0f * scale), subCol, SoundGraphNodeKindToString(n.Kind));

			ImGui::SetCursorScreenPos(p0);
			ImGui::InvisibleButton(("##SGNode_" + std::to_string(n.Id)).c_str(), ImVec2(nodeW, nodeH));
			if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
				state.SelectedNodeId = n.Id;
			if (session.Writable && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
			{
				n.PosX += ImGui::GetIO().MouseDelta.x / state.Zoom;
				n.PosY += ImGui::GetIO().MouseDelta.y / state.Zoom;
			}
			if (session.Writable && ImGui::IsItemDeactivatedAfterEdit())
				commitGraph("Move SoundGraph Node");
		}
		dl->PopClipRect();
	}
	ImGui::EndChild();
	ImGui::SameLine();

	// Right Inspector + Audition Panel
	if (ImGui::BeginChild("SoundGraphInspector", ImVec2(rightW, availH), true))
	{
		ImGui::TextUnformatted(Tr("Sound Event Settings", "声音事件设置"));
		ImGui::Separator();
		ImGui::BeginDisabled(!session.Writable);
		char evtBuf[128] = {};
		std::snprintf(evtBuf, sizeof(evtBuf), "%s", state.Asset.EventName.c_str());
		if (EditorUI::InputText(Tr("Event Name", "事件名称"), evtBuf, sizeof(evtBuf), ImGuiInputTextFlags_EnterReturnsTrue))
		{
			state.Asset.EventName = evtBuf;
			commitGraph("Edit Event Name");
		}
		int maxPoly = static_cast<int>(state.Asset.MaxPolyphony);
		if (EditorUI::DragInt(Tr("Max Polyphony", "最大同时发声数"), &maxPoly, 1.0f, 1, 64))
		{
			state.Asset.MaxPolyphony = static_cast<uint32_t>(std::clamp(maxPoly, 1, 64));
			commitGraph("Edit Max Polyphony");
		}
		ImGui::EndDisabled();

		// Selected Node Properties
		ImGui::Separator();
		SoundGraphNode* selNode = nullptr;
		for (auto& n : state.Asset.Nodes)
			if (n.Id == state.SelectedNodeId) { selNode = &n; break; }
		if (selNode)
		{
			ImGui::Text("Node #%llu (%s)", static_cast<unsigned long long>(selNode->Id), SoundGraphNodeKindToString(selNode->Kind));
			ImGui::BeginDisabled(!session.Writable);
			char nBuf[128] = {};
			std::snprintf(nBuf, sizeof(nBuf), "%s", selNode->Name.c_str());
			if (EditorUI::InputText("Node Name", nBuf, sizeof(nBuf), ImGuiInputTextFlags_EnterReturnsTrue))
			{
				selNode->Name = nBuf;
				commitGraph("Rename Sound Node");
			}
			if (selNode->Kind == SoundGraphNodeKind::Gain)
			{
				bool gEdit = false;
				gEdit |= EditorUI::SliderFloat("Gain", &selNode->Gain, 0.0f, 2.0f, "%.2f");
				gEdit |= EditorUI::SliderFloat("Pitch", &selNode->Pitch, 0.25f, 2.5f, "%.2f");
				gEdit |= EditorUI::Checkbox("Map Parameter to Gain", &selNode->MapParameterToGain);
				if (selNode->MapParameterToGain)
				{
					gEdit |= EditorUI::SliderFloat("Min Gain", &selNode->MinGain, 0.0f, 2.0f, "%.2f");
					gEdit |= EditorUI::SliderFloat("Max Gain", &selNode->MaxGain, 0.0f, 2.0f, "%.2f");
				}
				if (gEdit) commitGraph("Edit Gain Node");
			}
			else if (selNode->Kind == SoundGraphNodeKind::Output)
			{
				int busId = static_cast<int>(selNode->BusId);
				if (EditorUI::InputInt("Bus ID", &busId))
				{
					selNode->BusId = static_cast<uint32_t>(std::max(0, busId));
					commitGraph("Edit Output Bus");
				}
			}
			else if (selNode->Kind == SoundGraphNodeKind::Clip)
			{
				const auto* clipMeta = AssetManager::Get().GetRegistry().GetMetadata(selNode->ClipHandle);
				const std::string cLbl = clipMeta ? PathToUTF8(clipMeta->FilePath.filename())
					: (static_cast<uint64_t>(selNode->ClipHandle) ? "Missing Audio Clip" : "None (Drop Audio Clip)");
				ImGui::Button(("Clip: " + cLbl).c_str(), ImVec2(-1.0f, 0.0f));
				if (ImGui::BeginDragDropTarget())
				{
					if (const auto* payload = ImGui::AcceptDragDropPayload(AssetDragDropPayloadID);
						payload && payload->DataSize == sizeof(uint64_t))
					{
						uint64_t h = 0;
						std::memcpy(&h, payload->Data, sizeof(h));
						const auto* dropped = AssetManager::Get().GetRegistry().GetMetadata(AssetHandle(h));
						if (dropped && dropped->Type == AssetType::Audio)
						{
							selNode->ClipHandle = AssetHandle(h);
							commitGraph("Assign Audio Clip");
						}
					}
					ImGui::EndDragDropTarget();
				}
			}
			ImGui::EndDisabled();
		}

		// Audition & Trace Panel
		ImGui::Separator();
		ImGui::TextUnformatted(Tr("Audition & Deterministic Trace", "预听与确定性追踪"));
		int seedInt = static_cast<int>(state.AuditSeed);
		if (EditorUI::InputInt(Tr("Seed", "随机种子"), &seedInt))
			state.AuditSeed = static_cast<uint64_t>(std::max(1, seedInt));
		EditorUI::InputText("surface", state.AuditSurface, sizeof(state.AuditSurface));
		EditorUI::SliderFloat("speed", &state.AuditSpeed, 0.0f, 10.0f, "%.2f");

		ImGui::BeginDisabled(!state.Program.IsCompiled());
		if (ImGui::Button(Tr("Play Preview", "预听播放")))
		{
			SoundGraphEvalContext ctx;
			ctx.Seed = state.AuditSeed;
			ctx.StringParams["surface"] = state.AuditSurface;
			ctx.FloatParams["speed"] = state.AuditSpeed;
			ctx.Spatial = false;
			(void)SoundGraphRuntime::Get().Trigger(session.Key.Handle, state.Program, ctx, &state.LastCommand, &state.LastTrace);
			state.HasTrace = true;
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (ImGui::Button(Tr("Stop Preview", "停止预听")))
			SoundGraphRuntime::Get().StopGraphVoices(session.Key.Handle);

		m_Sessions.Telemetry().ActiveVoices = static_cast<uint32_t>(SoundGraphRuntime::Get().GetActiveVoiceCount());
		ImGui::TextDisabled("%s: %u", Tr("Active Voices", "活跃声部"), m_Sessions.Telemetry().ActiveVoices);

		if (state.HasTrace)
		{
			ImGui::Text("%s: %s", Tr("Hit Branch", "命中分支"), state.LastTrace.HitBranch.empty() ? Tr("(default)", "（默认）") : state.LastTrace.HitBranch.c_str());
			const auto* selClipMeta = static_cast<uint64_t>(state.LastTrace.SelectedClip) != 0
				? AssetManager::Get().GetRegistry().GetMetadata(state.LastTrace.SelectedClip) : nullptr;
			const std::string selClipText = selClipMeta
				? PathToUTF8(selClipMeta->FilePath.filename())
				: std::to_string(static_cast<unsigned long long>(static_cast<uint64_t>(state.LastTrace.SelectedClip)));
			ImGui::Text("%s: %s", Tr("Selected Clip", "选中片段"), selClipText.c_str());
			ImGui::Text("%s: %s (%u) | %s %.2f | %s %.2f",
				Tr("Bus", "总线"), state.LastTrace.ResolvedBusName.c_str(), state.LastTrace.ResolvedBusId,
				Tr("Vol", "音量"), state.LastTrace.ResolvedVolume,
				Tr("Pitch", "音调"), state.LastTrace.ResolvedPitch);
			if (!state.LastTrace.RejectReason.empty())
			{
				ImGui::PushStyleColor(ImGuiCol_Text, ThemeErrorColor());
				ImGui::TextWrapped("%s: %s", Tr("Rejected", "拒绝原因"), state.LastTrace.RejectReason.c_str());
				ImGui::PopStyleColor();
			}
		}
	}
	ImGui::EndChild();
}
