// Shared by desktop EditorLayer and the embedded Web host.

		if (!m_Layer.m_ShowProjectSettingsPanel)
			return;
		if (m_ProjectSettingsDraftProject != m_Layer.m_CurrentProject)
			LoadProjectSettingsDraft();

		if (m_Layer.m_FocusProjectSettingsPanel)
		{
			ImGui::SetNextWindowFocus();
			m_Layer.m_FocusProjectSettingsPanel = false;
		}
		PrepareEditorToolWindow(ImVec2(900,680),ImVec2(640,420));
		if (!BeginEditorWindow("Project Settings", &m_Layer.m_ShowProjectSettingsPanel,
			ImGuiWindowFlags_NoDocking))
		{
			ImGui::End();
			return;
		}

		const bool hasProject = m_Layer.m_CurrentProject != nullptr;
		const bool editable = hasProject && !m_Layer.IsSceneRunning();
		if (!hasProject)
			ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.25f, 1.0f),
				"Open a project to edit Player, Tags, Layers, Physics 2D, and Physics 3D settings.");
		else if (m_Layer.IsSceneRunning())
			ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.25f, 1.0f),
				"Project settings are read-only while the scene is running. Stop Play Mode to edit them.");

        static char settingsSearch[128]{};
        ImGui::SetNextItemWidth(-1);
        EditorSearchField("##SettingsSearch", "Search settings pages...", settingsSearch, sizeof(settingsSearch));
        auto matchesSettings = [&](const char* terms) {
            std::string query(settingsSearch), text(terms);
            for (char& c : query) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return text.find(query) != std::string::npos;
        };
        ImGui::BeginChild("##ProjectSettingsNavigation", ImVec2(std::max(180.0f,ImGui::GetFontSize()*7.8f), 0), true);
        const char* pages[] = { "Tags and Layers", "Physics 2D", "Physics 3D", "Player", "Rendering" };
        const char* terms[] = { "tags layers names", "physics 2d collision matrix gravity fixed timestep", "physics 3d jolt collision matrix gravity fixed timestep steps", "player product company version icon startup splash video display width height window vsync directories", "render quality lighting ao ssr forward gtao" };
        for (int page = 0; page < 5; ++page)
            if (matchesSettings(terms[page]) && ImGui::Selectable(pages[page], m_ProjectSettingsPage == page)) m_ProjectSettingsPage = page;
		ImGui::EndChild();
		ImGui::SameLine();

		ImGui::BeginChild("##ProjectSettingsPage", ImVec2(0.0f, 0.0f), true);
        auto settingRow = [](const char* label) {
            InspectorUI::Label(label);
            return (std::string("##") + label);
        };
		ImGui::BeginDisabled(!editable);
		if (m_ProjectSettingsPage == 0)
		{
			ImGui::TextUnformatted("Tags");
			ImGui::Separator();
			ImGui::TextDisabled("Untagged is reserved and cannot be removed.");
			std::size_t tagToRemove = static_cast<std::size_t>(-1);
			const auto& tags = m_ProjectSettingsDraft.TagsAndLayers.Tags;
			for (std::size_t index = 0; index < tags.size(); ++index)
			{
				ImGui::PushID(static_cast<int>(index));
				ImGui::TextUnformatted(tags[index].empty() ? "<Empty>" : tags[index].c_str());
				if (index == 0)
				{
					ImGui::SameLine();
					ImGui::TextDisabled("(Reserved)");
				}
				else
				{
					const float removeWidth = ImGui::CalcTextSize("Remove").x +
						ImGui::GetStyle().FramePadding.x * 2.0f;
					ImGui::SameLine(std::max(ImGui::GetCursorPosX(),
						ImGui::GetWindowContentRegionMax().x - removeWidth));
					if (ImGui::SmallButton("Remove"))
						tagToRemove = index;
				}
				ImGui::PopID();
			}
			if (tagToRemove != static_cast<std::size_t>(-1))
			{
				m_ProjectSettingsDraft.TagsAndLayers.Tags.erase(
					m_ProjectSettingsDraft.TagsAndLayers.Tags.begin() + tagToRemove);
				PersistProjectSettingsDraft();
			}

			ImGui::Spacing();
			const float addButtonWidth = ImGui::CalcTextSize("Add Tag").x +
				ImGui::GetStyle().FramePadding.x * 2.0f;
			ImGui::SetNextItemWidth(std::max(80.0f,
				ImGui::GetContentRegionAvail().x - addButtonWidth - ImGui::GetStyle().ItemSpacing.x));
			bool addTag = ImGui::InputTextWithHint("##NewProjectTag", "New tag",
				m_NewProjectTagBuffer.data(), m_NewProjectTagBuffer.size(),
				ImGuiInputTextFlags_EnterReturnsTrue);
			ImGui::SameLine();
			addTag |= ImGui::Button("Add Tag");
			if (addTag)
			{
				const std::string newTag = TrimASCIIWhitespace(m_NewProjectTagBuffer.data());
				if (newTag.empty())
				{
					ClearProjectSettingsFeedback();
					m_ProjectSettingsError = "Tag names cannot be empty.";
				}
				else if (std::find(m_ProjectSettingsDraft.TagsAndLayers.Tags.begin(),
					m_ProjectSettingsDraft.TagsAndLayers.Tags.end(), newTag)
					!= m_ProjectSettingsDraft.TagsAndLayers.Tags.end())
				{
					ClearProjectSettingsFeedback();
					m_ProjectSettingsError = "A tag with that name already exists.";
				}
				else
				{
					m_ProjectSettingsDraft.TagsAndLayers.Tags.push_back(newTag);
					if (PersistProjectSettingsDraft())
						m_NewProjectTagBuffer.fill('\0');
				}
			}

			ImGui::Spacing();
			ImGui::TextUnformatted("Layers");
			ImGui::Separator();
			ImGui::TextWrapped("Layer slots are stable and shared by Object headers, Physics 2D, and Physics 3D. Clear a name to hide that layer from entity menus.");
			for (std::size_t layer = 0; layer < Physics2DLayerCount; ++layer)
			{
				ImGui::PushID(static_cast<int>(layer));
				ImGui::AlignTextToFramePadding();
				ImGui::Text("%02u", static_cast<unsigned int>(layer));
				ImGui::SameLine();
				ImGui::SetNextItemWidth(-1.0f);
				ImGui::BeginDisabled(layer == 0);
				if (ImGui::InputText("##LayerName", m_ProjectLayerNameBuffers[layer].data(),
					m_ProjectLayerNameBuffers[layer].size()))
				{
					m_ProjectSettingsDraft.TagsAndLayers.LayerNames[layer] =
						m_ProjectLayerNameBuffers[layer].data();
					PersistProjectSettingsDraft();
				}
				ImGui::EndDisabled();
				if (layer == 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("Layer 0 is reserved as Default.");
				ImGui::PopID();
			}
		}
		else if (m_ProjectSettingsPage == 1)
		{
			ImGui::TextUnformatted("Dynamics");
			ImGui::Separator();
			ImGui::SetNextItemWidth(-1);
			float gravity[2] = { m_ProjectSettingsDraft.Physics2D.GravityX,
				m_ProjectSettingsDraft.Physics2D.GravityY };
			if (ImGui::InputFloat2(settingRow("Gravity (X, Y)").c_str(), gravity, "%.3f"))
			{
				m_ProjectSettingsDraft.Physics2D.GravityX = gravity[0];
				m_ProjectSettingsDraft.Physics2D.GravityY = gravity[1];
			}
			if (ImGui::IsItemDeactivatedAfterEdit())
				PersistProjectSettingsDraft();
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextDisabled("Applied to Rigidbody2D bodies when Play starts, in world units per second (Y down is negative).");
			ImGui::PopTextWrapPos();
			float fixedTimestep = m_ProjectSettingsDraft.Physics2D.FixedTimestep;
			if (ImGui::InputFloat(settingRow("Fixed Timestep (seconds)").c_str(),
				&fixedTimestep, 0.0f, 0.0f, "%.4f"))
				m_ProjectSettingsDraft.Physics2D.FixedTimestep = fixedTimestep;
			if (ImGui::IsItemDeactivatedAfterEdit())
				PersistProjectSettingsDraft();
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextDisabled("Scripts, physics, and audio advance in fixed steps of this length. Default 1/60; allowed 0.001-0.25.");
			ImGui::PopTextWrapPos();

			ImGui::TextUnformatted("Physics 2D Layer Collision Matrix");
			ImGui::Separator();
			ImGui::TextWrapped("A checked cell allows the two named entity layers to collide. The matrix is symmetric.");

			std::vector<uint8_t> namedLayers;
			for (uint8_t layer = 0; layer < Physics2DLayerCount; ++layer)
			{
				if (!m_ProjectSettingsDraft.TagsAndLayers.LayerNames[layer].empty())
					namedLayers.push_back(layer);
			}
			if (ImGui::Button("Enable All"))
			{
				for (std::size_t row = 0; row < namedLayers.size(); ++row)
					for (std::size_t column = 0; column <= row; ++column)
						m_ProjectSettingsDraft.Physics2D.SetLayersCollide(
							namedLayers[row], namedLayers[column], true);
				PersistProjectSettingsDraft();
			}
			ImGui::SameLine();
			if (ImGui::Button("Disable All"))
			{
				for (std::size_t row = 0; row < namedLayers.size(); ++row)
					for (std::size_t column = 0; column <= row; ++column)
						m_ProjectSettingsDraft.Physics2D.SetLayersCollide(
							namedLayers[row], namedLayers[column], false);
				PersistProjectSettingsDraft();
			}

			if (namedLayers.empty())
				ImGui::TextDisabled("Define at least one named layer on the Tags and Layers page.");
			else
			{
				const ImGuiTableFlags flags = ImGuiTableFlags_Borders |
					ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit |
					ImGuiTableFlags_ScrollX;
				const float matrixHeight = std::min(430.0f,
					(static_cast<float>(namedLayers.size()) + 2.0f) * ImGui::GetFrameHeightWithSpacing());
				if (ImGui::BeginTable("##Physics2DLayerMatrix",
					static_cast<int>(namedLayers.size()) + 1, flags, ImVec2(0.0f, matrixHeight)))
				{
					ImGui::TableSetupScrollFreeze(1, 1);
					ImGui::TableSetupColumn("Layer", ImGuiTableColumnFlags_WidthFixed, 170.0f);
					std::array<std::string, Physics2DLayerCount> columnLabels;
					for (std::size_t column = 0; column < namedLayers.size(); ++column)
					{
						columnLabels[column] = m_ProjectSettingsDraft.TagsAndLayers.LayerNames[namedLayers[column]];
						ImGui::TableSetupColumn(columnLabels[column].c_str(),
							ImGuiTableColumnFlags_WidthFixed, 88.0f);
					}
					ImGui::TableHeadersRow();

					for (std::size_t row = 0; row < namedLayers.size(); ++row)
					{
						const uint8_t layerA = namedLayers[row];
						ImGui::TableNextRow();
						ImGui::TableSetColumnIndex(0);
						const std::string rowLabel = std::to_string(
							static_cast<unsigned int>(layerA)) + "  " +
							m_ProjectSettingsDraft.TagsAndLayers.LayerNames[layerA];
						ImGui::TextUnformatted(rowLabel.c_str());
						for (std::size_t column = 0; column < namedLayers.size(); ++column)
						{
							ImGui::TableSetColumnIndex(static_cast<int>(column) + 1);
							if (column > row)
							{
								ImGui::TextDisabled("-");
								continue;
							}
							const uint8_t layerB = namedLayers[column];
							bool collide = m_ProjectSettingsDraft.Physics2D.CanLayersCollide(layerA, layerB);
							ImGui::PushID(static_cast<int>(layerA) * 32 + layerB);
							if (InspectorUI::Checkbox("##Collide", &collide))
							{
								m_ProjectSettingsDraft.Physics2D.SetLayersCollide(layerA, layerB, collide);
								PersistProjectSettingsDraft();
							}
							if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
								ImGui::SetTooltip("%s / %s",
									m_ProjectSettingsDraft.TagsAndLayers.LayerNames[layerA].c_str(),
									m_ProjectSettingsDraft.TagsAndLayers.LayerNames[layerB].c_str());
							ImGui::PopID();
						}
					}
					ImGui::EndTable();
				}
			}
		}
		else if (m_ProjectSettingsPage == 2)
		{
			ImGui::TextUnformatted("3D Dynamics (Jolt)");
			ImGui::Separator();
			float gravity3D[3] = {
				m_ProjectSettingsDraft.Physics3D.GravityX,
				m_ProjectSettingsDraft.Physics3D.GravityY,
				m_ProjectSettingsDraft.Physics3D.GravityZ
			};
			if (ImGui::InputFloat3(settingRow("Gravity (X, Y, Z)").c_str(), gravity3D, "%.3f"))
			{
				m_ProjectSettingsDraft.Physics3D.GravityX = gravity3D[0];
				m_ProjectSettingsDraft.Physics3D.GravityY = gravity3D[1];
				m_ProjectSettingsDraft.Physics3D.GravityZ = gravity3D[2];
			}
			if (ImGui::IsItemDeactivatedAfterEdit())
				PersistProjectSettingsDraft();
			float fixedTimestep3D = m_ProjectSettingsDraft.Physics3D.FixedTimestep;
			if (ImGui::InputFloat(settingRow("Fixed Timestep (s)").c_str(), &fixedTimestep3D, 0.0f, 0.0f, "%.4f"))
				m_ProjectSettingsDraft.Physics3D.FixedTimestep = fixedTimestep3D;
			if (ImGui::IsItemDeactivatedAfterEdit())
				PersistProjectSettingsDraft();
			int steps3D = m_ProjectSettingsDraft.Physics3D.CollisionSteps;
			if (InspectorUI::SliderInt(settingRow("Collision Steps").c_str(), &steps3D, 1, 8, "%d", ImGuiSliderFlags_AlwaysClamp))
				m_ProjectSettingsDraft.Physics3D.CollisionSteps = steps3D;
			if (ImGui::IsItemDeactivatedAfterEdit())
				PersistProjectSettingsDraft();

			ImGui::Spacing();
			if (ImGui::CollapsingHeader("Capacity & Threading"))
			{
				int workerThreads = m_ProjectSettingsDraft.Physics3D.WorkerThreads;
				const char* workerFormat = workerThreads == 0 ? "0 (Auto)" : "%d";
				if (InspectorUI::SliderInt(settingRow("Worker Threads").c_str(), &workerThreads,
					0, Physics3DMaximumWorkerThreads, workerFormat, ImGuiSliderFlags_AlwaysClamp))
					m_ProjectSettingsDraft.Physics3D.WorkerThreads = workerThreads;
				if (ImGui::IsItemDeactivatedAfterEdit())
					PersistProjectSettingsDraft();

				auto editCapacity = [&](const char* label, uint32_t& field, uint32_t maximum)
				{
					int value = static_cast<int>(std::min<uint32_t>(field, maximum));
					if (ImGui::InputInt(settingRow(label).c_str(), &value, 0, 0))
						field = static_cast<uint32_t>(std::clamp(value, 0, static_cast<int>(maximum)));
					if (ImGui::IsItemDeactivatedAfterEdit())
						PersistProjectSettingsDraft();
				};
				editCapacity("Max Bodies", m_ProjectSettingsDraft.Physics3D.MaxBodies, Physics3DMaximumBodies);
				editCapacity("Max Body Pairs", m_ProjectSettingsDraft.Physics3D.MaxBodyPairs, Physics3DMaximumBodyPairs);
				editCapacity("Max Contact Constraints", m_ProjectSettingsDraft.Physics3D.MaxContactConstraints, Physics3DMaximumContactConstraints);
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextDisabled("0 uses the platform default (Desktop: 65536 bodies / 65536 pairs / 10240 contacts; Web: 8192 / 8192 / 2048, single-threaded). Applied when Play starts.");
				ImGui::PopTextWrapPos();
			}

			ImGui::Spacing();
			ImGui::TextUnformatted("Physics 3D Layer Collision Matrix");
			ImGui::Separator();
			ImGui::TextWrapped("A checked cell allows the two named entity layers to collide. The matrix is symmetric.");
			std::vector<uint8_t> namedLayers3D;
			for (uint8_t layer = 0; layer < Physics2DLayerCount; ++layer)
				if (!m_ProjectSettingsDraft.TagsAndLayers.LayerNames[layer].empty())
					namedLayers3D.push_back(layer);
			if (ImGui::Button("Enable All##3D"))
			{
				for (std::size_t r = 0; r < namedLayers3D.size(); ++r)
					for (std::size_t c = 0; c <= r; ++c)
						m_ProjectSettingsDraft.Physics3D.SetLayersCollide(namedLayers3D[r], namedLayers3D[c], true);
				PersistProjectSettingsDraft();
			}
			ImGui::SameLine();
			if (ImGui::Button("Disable All##3D"))
			{
				for (std::size_t r = 0; r < namedLayers3D.size(); ++r)
					for (std::size_t c = 0; c <= r; ++c)
						m_ProjectSettingsDraft.Physics3D.SetLayersCollide(namedLayers3D[r], namedLayers3D[c], false);
				PersistProjectSettingsDraft();
			}
			if (namedLayers3D.empty())
			{
				ImGui::TextDisabled("Define at least one named layer in Tags and Layers to edit the 3D collision matrix.");
			}
			else
			{
				const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX;
				const float matrixHeight = std::min(430.0f, (static_cast<float>(namedLayers3D.size()) + 2.0f) * ImGui::GetFrameHeightWithSpacing());
				if (ImGui::BeginTable("##Physics3DLayerMatrix", static_cast<int>(namedLayers3D.size()) + 1, flags, ImVec2(0.0f, matrixHeight)))
				{
					ImGui::TableSetupScrollFreeze(1, 1);
					ImGui::TableSetupColumn("Layer", ImGuiTableColumnFlags_WidthFixed, 170.0f);
					for (uint8_t layer : namedLayers3D)
						ImGui::TableSetupColumn(m_ProjectSettingsDraft.TagsAndLayers.LayerNames[layer].c_str(), ImGuiTableColumnFlags_WidthFixed, 88.0f);
					ImGui::TableHeadersRow();
					for (std::size_t r = 0; r < namedLayers3D.size(); ++r)
					{
						const uint8_t layerA = namedLayers3D[r];
						ImGui::TableNextRow();
						ImGui::TableSetColumnIndex(0);
						ImGui::Text("%u  %s", static_cast<unsigned>(layerA), m_ProjectSettingsDraft.TagsAndLayers.LayerNames[layerA].c_str());
						for (std::size_t c = 0; c < namedLayers3D.size(); ++c)
						{
							ImGui::TableSetColumnIndex(static_cast<int>(c) + 1);
							if (c > r) { ImGui::TextDisabled("-"); continue; }
							const uint8_t layerB = namedLayers3D[c];
							bool collide = m_ProjectSettingsDraft.Physics3D.CanLayersCollide(layerA, layerB);
							ImGui::PushID(1000 + static_cast<int>(layerA) * 32 + layerB);
							if (InspectorUI::Checkbox("##Collide3D", &collide))
							{
								m_ProjectSettingsDraft.Physics3D.SetLayersCollide(layerA, layerB, collide);
								PersistProjectSettingsDraft();
							}
							if (ImGui::IsItemHovered())
								ImGui::SetTooltip("%s <-> %s: %s",
									m_ProjectSettingsDraft.TagsAndLayers.LayerNames[layerA].c_str(),
									m_ProjectSettingsDraft.TagsAndLayers.LayerNames[layerB].c_str(),
									collide ? "Collide" : "Ignore");
							ImGui::PopID();
						}
					}
					ImGui::EndTable();
				}
			}
		}
		else if (m_ProjectSettingsPage == 4)
		{
			const char* levels[] = {"Compatibility", "Standard", "High", "Ultra"};
			const char* features[] = {"16 lights, SSAO, IBL", "Forward+, SSAO, IBL",
				"Forward+, half GTAO, 32-step SSR", "Forward+, full GTAO, 64-step SSR"};
			int& quality = m_PlayerSettingsDraft.RenderQuality;
			if (InspectorUI::Combo("Default quality", &quality, levels, 4)) PersistPlayerSettingsDraft();
			ImGui::TextWrapped("%s", features[std::clamp(quality,0,3)]);
#ifdef __EMSCRIPTEN__
			ImGui::TextWrapped("WebGL uses compatibility lighting. The project preset is retained.");
#else
			ImGui::Separator();
			const char* previews[] = {"Project", "Compatibility", "Standard", "High", "Ultra"};
			const char* debug[] = {"Final","Tile density / overflow","Normals","Depth / 8","Raw GTAO","Filtered GTAO","SSR confidence"};
			bool changed = InspectorUI::Combo("Preview",&m_RenderPreview,previews,5);
			changed |= InspectorUI::Combo("Debug",&m_RenderDebug,debug,7);
			if (changed) AssetManager::Get().SetRenderOverride(m_RenderPreview-1,m_RenderDebug);
			auto stats=Renderer3D::GetStats();
			ImGui::TextWrapped("Last view  %s",stats.QualityReason);
			ImGui::TextWrapped("Lights %u  Dropped %u  Overflow %u / %u",stats.SubmittedLights,
				stats.DroppedLights,stats.OverflowTiles,stats.LightTiles);
			ImGui::TextWrapped("CPU grid %.3f ms   %.2f MiB",stats.LightGridMs,stats.LightGridBytes/1048576.f);
			ImGui::TextDisabled("GPU pass timings unavailable");
#endif
		}
		else
		{
			ImGui::TextUnformatted("Player Identity");
			ImGui::Separator();
			auto drawString = [&](const char* label, auto& buffer, std::string& value)
			{
				if (ImGui::InputText(settingRow(label).c_str(), buffer.data(), buffer.size()))
					value = buffer.data();
				if (ImGui::IsItemDeactivatedAfterEdit())
					PersistPlayerSettingsDraft();
			};
			drawString("Product Name", m_PlayerProductNameBuffer,
				m_PlayerSettingsDraft.ProductName);
			drawString("Company Name", m_PlayerCompanyNameBuffer,
				m_PlayerSettingsDraft.CompanyName);
			drawString("Version", m_PlayerVersionBuffer,
				m_PlayerSettingsDraft.Version);

#ifdef TC_PLATFORM_WINDOWS
			ImGui::TextUnformatted("Startup Animation");
			ImGui::TextDisabled("%s", m_PlayerSettingsDraft.UseCustomStartupVideo
				? "Custom video (ProjectSettings/Startup.mp4)" : "TomCat engine logo");
			if (ImGui::Button("Choose MP4..."))
			{
				const auto selected = FileDialogs::OpenFile("MP4 video (*.mp4)\0*.mp4\0");
				if (!selected.empty())
				{
					const auto destination = m_Layer.m_CurrentProject->GetProjectDirectory() / "ProjectSettings" / "Startup.mp4";
					const auto temporary = FileSystem::MakeTemporarySiblingPath(destination);
					std::error_code error;
					if (!IsPlayableStartupVideo(selected))
						m_ProjectSettingsError = "Choose an MP4 with a decodable video stream (H.264 recommended).";
					else if (!std::filesystem::copy_file(selected, temporary, error))
						m_ProjectSettingsError = "Could not import startup video: " + error.message();
					else if (FileSystem::InstallTemporaryFileAtomically(temporary, destination, m_ProjectSettingsError))
					{
						m_PlayerSettingsDraft.UseCustomStartupVideo = true;
						PersistPlayerSettingsDraft();
					}
					std::filesystem::remove(temporary, error);
				}
			}
			if (m_PlayerSettingsDraft.UseCustomStartupVideo)
			{
				ImGui::SameLine();
				if (ImGui::Button("Use TomCat logo"))
				{
					m_PlayerSettingsDraft.UseCustomStartupVideo = false;
					PersistPlayerSettingsDraft();
				}
			}
#endif
            const AssetMetadata* iconMetadata = AssetManager::Get().GetRegistry().GetMetadata(m_PlayerSettingsDraft.Icon);
            const std::string iconName = iconMetadata ? PathToUTF8(iconMetadata->FilePath.filename()) : "None (Texture2D)";
            if (InspectorUI::BeginCombo(settingRow("Icon").c_str(), iconName.c_str()))
            {
                if (ImGui::Selectable("None")) { m_PlayerSettingsDraft.Icon = AssetHandle(0); PersistPlayerSettingsDraft(); }
                for (const auto& [handle, metadata] : AssetManager::Get().GetRegistry().GetAssets())
                    if (!metadata.IsMissing && metadata.Type == AssetType::Texture2D)
                    {
                        ImGui::PushID(std::to_string(static_cast<uint64_t>(handle)).c_str());
                        if (ImGui::Selectable(PathToUTF8(metadata.FilePath).c_str())) { m_PlayerSettingsDraft.Icon = handle; PersistPlayerSettingsDraft(); }
                        ImGui::PopID();
                    }
                ImGui::EndCombo();
            }
			if (ImGui::BeginDragDropTarget())
			{
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
					AssetDragDropPayloadID))
				{
					if (payload->DataSize == sizeof(uint64_t))
					{
						const AssetHandle handle(
							*static_cast<const uint64_t*>(payload->Data));
						const AssetMetadata* metadata = AssetManager::Get()
							.GetRegistry().GetMetadata(handle);
						if (metadata && !metadata->IsMissing
							&& metadata->Type == AssetType::Texture2D)
						{
							m_PlayerSettingsDraft.Icon = handle;
							PersistPlayerSettingsDraft();
						}
						else
							m_ProjectSettingsError =
								"Player icon must be a live Texture2D asset.";
					}
				}
				ImGui::EndDragDropTarget();
			}
			ImGui::PushTextWrapPos(0.0f); ImGui::TextDisabled("Select an imported image (for example, PNG), or drag a Texture2D here. Windows builds use it for the executable and game window."); ImGui::PopTextWrapPos();

			ImGui::Spacing();
			ImGui::TextUnformatted("Display");
			ImGui::Separator();
#ifdef __EMSCRIPTEN__
			ImGui::TextWrapped("Desktop Player options are preserved for export; browser preview follows its Game view.");
			ImGui::BeginDisabled();
#endif
            constexpr PlayerWindowMode modes[] = {PlayerWindowMode::Borderless,
                PlayerWindowMode::ExclusiveFullscreen, PlayerWindowMode::MaximizedWindow, PlayerWindowMode::Windowed};
            const char* labels[] = {"Fullscreen Window", "Exclusive Fullscreen", "Maximized Window", "Windowed"};
            int selected = static_cast<int>(std::find(std::begin(modes), std::end(modes),
                m_PlayerSettingsDraft.WindowMode) - std::begin(modes));
            if (InspectorUI::Combo(settingRow("Fullscreen Mode").c_str(), &selected, labels, 4))
            {
                m_PlayerSettingsDraft.WindowMode = modes[selected];
                PersistPlayerSettingsDraft();
            }
            if (InspectorUI::Checkbox(settingRow("Default Is Native Resolution").c_str(), &m_PlayerSettingsDraft.DefaultIsNativeResolution))
                PersistPlayerSettingsDraft();
            ImGui::BeginDisabled(m_PlayerSettingsDraft.DefaultIsNativeResolution);
            ImGui::InputScalar(settingRow("Default Screen Width").c_str(), ImGuiDataType_U32, &m_PlayerSettingsDraft.Width);
            if (ImGui::IsItemDeactivatedAfterEdit())
                PersistPlayerSettingsDraft();
            ImGui::InputScalar(settingRow("Default Screen Height").c_str(), ImGuiDataType_U32, &m_PlayerSettingsDraft.Height);
            if (ImGui::IsItemDeactivatedAfterEdit())
                PersistPlayerSettingsDraft();
            ImGui::EndDisabled();
			if (InspectorUI::Checkbox(settingRow("Resizable").c_str(), &m_PlayerSettingsDraft.Resizable))
				PersistPlayerSettingsDraft();
			if (InspectorUI::Checkbox(settingRow("VSync").c_str(), &m_PlayerSettingsDraft.VSync))
				PersistPlayerSettingsDraft();

			ImGui::Spacing();
			ImGui::TextUnformatted("Per-user Directories");
			ImGui::Separator();
			auto drawDirectory = [&](const char* label, auto& buffer,
				std::filesystem::path& value)
			{
				if (ImGui::InputText(settingRow(label).c_str(), buffer.data(), buffer.size()))
					value = UTF8ToPath(buffer.data());
				if (ImGui::IsItemDeactivatedAfterEdit())
					PersistPlayerSettingsDraft();
			};
			drawDirectory("Save Directory", m_PlayerSaveDirectoryBuffer,
				m_PlayerSettingsDraft.SaveDirectory);
			drawDirectory("Log Directory", m_PlayerLogDirectoryBuffer,
				m_PlayerSettingsDraft.LogDirectory);
			drawDirectory("Crash Directory", m_PlayerCrashDirectoryBuffer,
				m_PlayerSettingsDraft.CrashDirectory);
			ImGui::TextWrapped("Directories must be relative and remain under the game's per-user data root.");
#ifdef __EMSCRIPTEN__
			ImGui::EndDisabled();
#endif
		}
		ImGui::EndDisabled();

		ImGui::Separator();
#ifdef __EMSCRIPTEN__
		ImGui::TextWrapped("Changes apply immediately. Use File > Save to retain them in this browser, or Export project for a backup.");
#else
		ImGui::TextWrapped(m_ProjectSettingsPage >= 3
			? "Valid changes are saved automatically to ProjectSettings/PlayerSettings.json."
			: "Valid changes are saved automatically to ProjectSettings/ProjectSettings.json.");
#endif
		if (!m_ProjectSettingsError.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.35f, 0.35f, 1.0f));
			ImGui::TextWrapped("Error: %s", m_ProjectSettingsError.c_str());
			ImGui::PopStyleColor();
		}
		else if (!m_ProjectSettingsStatus.empty())
			ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1.0f), "%s",
				m_ProjectSettingsStatus.c_str());
		ImGui::EndChild();
		ImGui::End();
