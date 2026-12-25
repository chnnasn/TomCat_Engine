// Included inside namespace TomCat by AssetAuthoringPanel.cpp.

void AssetAuthoringPanel::DrawTextureWorkspace(AssetDocumentSession& session)
{
	auto& assets = AssetManager::Get();
	const uint64_t handleVal = static_cast<uint64_t>(session.Key.Handle);
	auto& state = m_TextureViews[handleVal];
	const uint64_t liveRev = assets.GetAssetImportRevision(session.Key.Handle);
	const auto* meta = assets.GetRegistry().GetMetadata(session.Key.Handle);

	if (state.LoadedHandle != session.Key.Handle || state.LoadedRevision != liveRev)
	{
		state.LoadedHandle = session.Key.Handle;
		state.LoadedRevision = liveRev;
		state.MipWidths.clear();
		state.MipHeights.clear();
		state.MipBytes.clear();
		state.CookedMipRGBA.clear();
		state.PreviewTexture.reset();
		state.BuiltChannelMode = -1;
		state.BuiltMip = -1;
		state.SelectedMip = 0;

		std::error_code ec;
		state.SourceFileBytes = (!session.AbsolutePath.empty() && std::filesystem::exists(session.AbsolutePath, ec))
			? std::filesystem::file_size(session.AbsolutePath, ec) : 0ULL;

		auto loaded = assets.LoadImportedArtifact(session.Key.Handle);
		if (loaded.Status == AssetLoadStatus::Success && loaded.Artifact.Type == AssetType::Texture2D)
		{
			state.CookedArtifactBytes = loaded.Artifact.Bytes.size();
			TextureArtifactView view;
			std::string err;
			if (ParseTextureArtifact(loaded.Artifact.Bytes, view, err))
			{
				state.Width = view.Width;
				state.Height = view.Height;
				state.CookedFormat = view.Format;
				state.CookedSRGB = view.SRGB;
				for (const auto& mip : view.Mips)
				{
					state.MipWidths.push_back(mip.Width);
					state.MipHeights.push_back(mip.Height);
					state.MipBytes.push_back(mip.Bytes.size());
				}
			}
		}
		if (meta && !state.ImportDirty)
		{
			state.ImportBase = meta->ImportSettings;
			state.ImportDraft = meta->ImportSettings;
		}
	}

	// Rebuild filtered preview texture when view controls or mip change.
	state.SelectedMip = std::clamp(state.SelectedMip, 0, std::max(0, int(state.MipWidths.size()) - 1));
	if (!state.MipWidths.empty() && (state.BuiltChannelMode != state.ChannelMode
		|| state.BuiltMip != state.SelectedMip
		|| state.BuiltChecker != state.ShowCheckerboard
		|| state.BuiltLinear != state.LinearDisplay))
	{
		auto loaded = assets.LoadImportedArtifact(session.Key.Handle);
		TextureArtifactView view;
		std::string err;
		if (loaded.Status == AssetLoadStatus::Success && ParseTextureArtifact(loaded.Artifact.Bytes, view, err)
			&& static_cast<size_t>(state.SelectedMip) < view.Mips.size())
		{
			const auto& mip = view.Mips[static_cast<size_t>(state.SelectedMip)];
			if (DecompressTextureMip(mip, view.Format, state.CookedMipRGBA, err))
			{
				std::vector<uint8_t> display(state.CookedMipRGBA.size(), 255);
				for (uint32_t y = 0; y < mip.Height; ++y)
				{
					for (uint32_t x = 0; x < mip.Width; ++x)
					{
						const size_t idx = (size_t(y) * mip.Width + x) * 4;
						uint8_t r = state.CookedMipRGBA[idx + 0];
						uint8_t g = state.CookedMipRGBA[idx + 1];
						uint8_t b = state.CookedMipRGBA[idx + 2];
						uint8_t a = state.CookedMipRGBA[idx + 3];
						if (state.LinearDisplay && state.CookedSRGB)
						{
							auto toLin = [](uint8_t c) -> uint8_t {
								const float f = float(c) / 255.0f;
								return static_cast<uint8_t>(std::clamp(std::pow(f, 2.2f), 0.0f, 1.0f) * 255.0f + 0.5f);
							};
							r = toLin(r); g = toLin(g); b = toLin(b);
						}
						if (state.ChannelMode == 1) { g = b = r; a = 255; }
						else if (state.ChannelMode == 2) { r = b = g; a = 255; }
						else if (state.ChannelMode == 3) { r = g = b; a = 255; }
						else if (state.ChannelMode == 4) { r = g = b = a; a = 255; }
						else if (state.ShowCheckerboard && a < 255)
						{
							const uint8_t bg = (((x / 8) + (y / 8)) & 1) ? 140 : 96;
							const float alpha = float(a) / 255.0f;
							r = static_cast<uint8_t>(r * alpha + bg * (1.0f - alpha));
							g = static_cast<uint8_t>(g * alpha + bg * (1.0f - alpha));
							b = static_cast<uint8_t>(b * alpha + bg * (1.0f - alpha));
							a = 255;
						}
						display[idx + 0] = r; display[idx + 1] = g; display[idx + 2] = b; display[idx + 3] = a;
					}
				}
				state.PreviewTexture = Texture2D::Create(mip.Width, mip.Height);
				state.PreviewTexture->SetData(display.data(), static_cast<uint32_t>(display.size()));
			}
		}
		state.BuiltChannelMode = state.ChannelMode;
		state.BuiltMip = state.SelectedMip;
		state.BuiltChecker = state.ShowCheckerboard;
		state.BuiltLinear = state.LinearDisplay;
	}

	const float scale = EditorUI::Scale();
	const float availW = ImGui::GetContentRegionAvail().x;
	const float availH = std::max(240.0f, ImGui::GetContentRegionAvail().y);
	const float rightW = std::min(m_InspectorWidth * scale, availW * 0.45f);
	const float centerW = std::max(200.0f, availW - rightW - 8.0f);

	// Center texture canvas
	if (ImGui::BeginChild("TextureCanvasPane", ImVec2(centerW, availH), true))
	{
		static constexpr const char* kCh[] = { "RGB", "R", "G", "B", "A" };
		for (int i = 0; i < 5; ++i)
		{
			if (i) ImGui::SameLine();
			if (ImGui::RadioButton(kCh[i], state.ChannelMode == i))
				state.ChannelMode = i;
		}
		ImGui::SameLine();
		ImGui::Checkbox(Tr("Checker", "棋盘"), &state.ShowCheckerboard);
		ImGui::SameLine();
		ImGui::Checkbox(Tr("Linear", "线性"), &state.LinearDisplay);
		ImGui::SameLine();
		ImGui::Checkbox(Tr("Compare", "对照"), &state.SideBySideCompare);
		ImGui::SameLine();
		if (ImGui::SmallButton("100%")) { state.Zoom = 1.0f; state.Pan = glm::vec2(0.0f); }

		if (!state.MipWidths.empty())
		{
			ImGui::SameLine();
			std::string curMip = "Mip " + std::to_string(state.SelectedMip) + " ("
				+ std::to_string(state.MipWidths[static_cast<size_t>(state.SelectedMip)]) + "x"
				+ std::to_string(state.MipHeights[static_cast<size_t>(state.SelectedMip)]) + ")";
			ImGui::SetNextItemWidth(145.0f * scale);
			if (ImGui::BeginCombo("##MipSel", curMip.c_str()))
			{
				for (size_t i = 0; i < state.MipWidths.size(); ++i)
				{
					std::string item = "Mip " + std::to_string(i) + " (" + std::to_string(state.MipWidths[i]) + "x" + std::to_string(state.MipHeights[i]) + ")";
					if (ImGui::Selectable(item.c_str(), state.SelectedMip == int(i)))
						state.SelectedMip = int(i);
				}
				ImGui::EndCombo();
			}
			if (state.MipWidths.size() == 1)
			{
				ImGui::SameLine();
				ImGui::TextDisabled("(1 mip: generateMipmaps off or 1x1)");
			}
		}

		ImGui::Separator();
		if (state.PreviewTexture)
		{
			const uint32_t mw = state.MipWidths[static_cast<size_t>(state.SelectedMip)];
			const uint32_t mh = state.MipHeights[static_cast<size_t>(state.SelectedMip)];
			const ImVec2 imgSize(float(mw) * state.Zoom, float(mh) * state.Zoom);
			const ImVec2 imgMin = ImGui::GetCursorScreenPos();
			ImGui::Image(ToPreviewTexID(state.PreviewTexture), imgSize, ImVec2(0, 1), ImVec2(1, 0));
			if (ImGui::IsItemHovered())
			{
				if (ImGui::GetIO().MouseWheel != 0.0f)
					state.Zoom = std::clamp(state.Zoom * std::pow(1.15f, ImGui::GetIO().MouseWheel), 0.125f, 32.0f);
				const ImVec2 mp = ImGui::GetIO().MousePos;
				const float u = (mp.x - imgMin.x) / std::max(1.0f, imgSize.x);
				const float v = (mp.y - imgMin.y) / std::max(1.0f, imgSize.y);
				state.HoverTexelX = std::clamp(int(u * float(mw)), 0, int(mw) - 1);
				state.HoverTexelY = std::clamp(int((1.0f - v) * float(mh)), 0, int(mh) - 1);
			}
			if (state.SideBySideCompare)
			{
				ImGui::SameLine();
				ImGui::BeginGroup();
				ImGui::TextDisabled("Cooked (%s) | Locked Zoom %.0f%%", TextureArtifactFormatName(state.CookedFormat), state.Zoom * 100.0f);
				ImGui::Image(ToPreviewTexID(state.PreviewTexture), imgSize, ImVec2(0, 1), ImVec2(1, 0));
				ImGui::EndGroup();
			}
			if (state.HoverTexelX >= 0 && state.HoverTexelY >= 0 && !state.CookedMipRGBA.empty())
			{
				const size_t idx = (size_t(state.HoverTexelY) * mw + size_t(state.HoverTexelX)) * 4;
				if (idx + 3 < state.CookedMipRGBA.size())
				{
					ImGui::Text("Pixel (%d, %d)  Decoded RGBA: (%u, %u, %u, %u)",
						state.HoverTexelX, state.HoverTexelY,
						state.CookedMipRGBA[idx], state.CookedMipRGBA[idx + 1],
						state.CookedMipRGBA[idx + 2], state.CookedMipRGBA[idx + 3]);
				}
			}
		}
		else
		{
			ImGui::TextDisabled("No decoded texture mip available.");
		}
	}
	ImGui::EndChild();
	ImGui::SameLine();

	// Right inspector: Import Settings + Exact Memory Analysis
	if (ImGui::BeginChild("TextureInspectorPane", ImVec2(rightW, availH), true))
	{
		ImGui::TextUnformatted(Tr("Texture Import Settings", "纹理导入设置"));
		ImGui::Separator();
		auto getBool = [&](const char* key, bool fallback) {
			auto it = state.ImportDraft.find(key);
			return it == state.ImportDraft.end() ? fallback : (it->second == "true" || it->second == "1");
		};
		bool srgb = getBool("sRGB", true);
		bool mips = getBool("generateMipmaps", true);
		ImGui::BeginDisabled(!session.Writable);
		if (EditorUI::Checkbox(Tr("sRGB (Color)", "sRGB（颜色贴图）"), &srgb)) state.ImportDraft["sRGB"] = srgb ? "true" : "false";
		if (EditorUI::Checkbox(Tr("Generate Mipmaps", "生成 Mipmaps"), &mips)) state.ImportDraft["generateMipmaps"] = mips ? "true" : "false";

		const std::string lowerName = PathToUTF8(session.AbsolutePath.filename());
		if (srgb && (lowerName.find("Normal") != std::string::npos || lowerName.find("normal") != std::string::npos
			|| lowerName.find("Rough") != std::string::npos || lowerName.find("AO") != std::string::npos))
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ThemeWarnColor());
			ImGui::TextWrapped("%s", Tr(
				"Hint: Name suggests a data texture (normal/roughness/AO). Check whether sRGB should be disabled.",
				"提示：该贴图可能为法线/粗糙度/遮蔽数据纹理，请检查是否需要关闭 sRGB。"));
			ImGui::PopStyleColor();
		}

		auto samplingCombo = [&](const char* label, const char* key, const char* a, const char* b, const char* va, const char* vb) {
			auto it = state.ImportDraft.find(key);
			int sel = (it != state.ImportDraft.end() && it->second == vb) ? 1 : 0;
			const char* opts[] = { a, b };
			if (EditorUI::Combo(label, &sel, opts, 2))
				state.ImportDraft[key] = sel ? vb : va;
		};
		samplingCombo("Filter", "filterMode", "Linear", "Nearest", "linear", "nearest");
		samplingCombo("Wrap U", "wrapU", "Repeat", "Clamp", "repeat", "clamp");
		samplingCombo("Wrap V", "wrapV", "Repeat", "Clamp", "repeat", "clamp");

		const char* compChoices[] = { "Automatic", "RGBA32 (Uncompressed)", "BC3 / DXT5" };
		auto compIt = state.ImportDraft.find("compression");
		const std::string compStr = compIt == state.ImportDraft.end() ? "auto" : compIt->second;
		int compIdx = (compStr == "none" || compStr == "rgba8") ? 1 : (compStr == "bc3" || compStr == "dxt5") ? 2 : 0;
		if (EditorUI::Combo("Compression", &compIdx, compChoices, 3))
			state.ImportDraft["compression"] = compIdx == 1 ? "none" : compIdx == 2 ? "bc3" : "auto";

		state.ImportDirty = (state.ImportDraft != state.ImportBase);
		ImGui::BeginDisabled(!state.ImportDirty);
		if (DocumentCommands::Button("Apply"))
		{
			if (assets.SetImportSettings(session.Key.Handle, state.ImportDraft))
			{
				state.ImportBase = state.ImportDraft;
				state.ImportDirty = false;
				state.ImportMessage = "Saved import settings & queued reimport.";
			}
			else state.ImportMessage = "Could not apply texture import settings.";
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

		ImGui::Separator();
		ImGui::TextUnformatted(Tr("Memory & Format Breakdown", "显存载荷与格式分析"));
		const uint64_t theoreticalBytes = ComputeTextureMipChainBytes(
			state.Width, state.Height, state.CookedFormat, static_cast<uint32_t>(state.MipWidths.size()));
		ImGui::Text("%s: %u x %u (%zu mips)", Tr("Dimensions", "尺寸"), state.Width, state.Height, state.MipWidths.size());
		ImGui::Text("%s: %s", Tr("Requested Compression", "请求压缩"), compChoices[compIdx]);
		ImGui::Text("%s: %s", Tr("Cooked Artifact Format", "目标产物格式"), TextureArtifactFormatName(state.CookedFormat));
		ImGui::Text("%s: %s", Tr("Source File Size", "源文件大小"), FormatByteSize(state.SourceFileBytes).c_str());
		ImGui::Text("%s: %s", Tr("Cooked Artifact Size", "派生产物大小"), FormatByteSize(state.CookedArtifactBytes).c_str());
		ImGui::Text("%s: %s", Tr("Theoretical Mip Payload", "理论 Mip 载荷"), FormatByteSize(theoreticalBytes).c_str());
		ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
		ImGui::TextWrapped("%s", Tr("Device GPU allocation depends on driver alignment/tiling (not queried directly).",
			"设备实际显存分配取决于驱动对齐（未查询设备分配器时不虚构精确显存）。"));
		ImGui::PopStyleColor();
	}
	ImGui::EndChild();
}
