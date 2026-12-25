// Included in SceneAuthoringEditorsPanel.cpp, inside namespace TomCat.
static bool EditCinematicText(const char* label,std::string& text)
{
	std::array<char,512> buffer{};
	std::snprintf(buffer.data(),buffer.size(),"%s",text.c_str());
	if (!InspectorUI::InputText(label,buffer.data(),buffer.size())) return false;
	text=buffer.data();
	return true;
}

void SceneAuthoringEditorsPanel::DrawBlendTree(AnimatorControllerAsset::State& state)
{
	auto& editor=m_AnimatorControllerAssetEditor;
	editor.LastDraw=ImGui::GetFrameCount();
	auto& trees=editor.Asset.BlendTrees;
	auto it=std::find_if(trees.begin(),trees.end(),[&](auto& t){return t.Id==editor.Tree;});
	if (it==trees.end()) { editor.Tree=0; return; }
	auto& tree=*it;
	if (ImGui::Button("< Controller")) editor.Tree=0;
	ImGui::SameLine();
	ImGui::Text("%s / Tree %llu",state.Name.c_str(),static_cast<unsigned long long>(tree.Id));
	if (state.TreeId!=tree.Id)
	{
		ImGui::SameLine();
		if (ImGui::SmallButton("Root tree")) {editor.Tree=state.TreeId;editor.Leaf=0;return;}
	}
	auto& params=editor.Asset.Parameters;
	auto yParam=std::find_if(params.begin(),params.end(),[&](auto& p){return p.Id==tree.ParameterYId;});
	if (InspectorUI::BeginCombo("Y parameter",!tree.ParameterYId ? "None (1D)" : yParam==params.end() ? "Missing" : yParam->Name.c_str()))
	{
		if (ImGui::Selectable("None (1D)",!tree.ParameterYId)) {tree.ParameterYId=0;editor.Dirty=true;}
		for (auto& p : params)
			if (p.Type==AnimatorParameterType::Float && p.Id!=tree.ParameterXId && ImGui::Selectable(p.Name.c_str(),p.Id==tree.ParameterYId))
			{tree.ParameterYId=p.Id;editor.Dirty=true;}
		if (ImGui::Selectable("+ New Float for 2D"))
		{
			auto name=SpriteAnimatorAuthoring::MakeUniqueName(params,std::string("Direction"),[](auto& p){return p.Name;});
			tree.ParameterYId=UUID();
			params.push_back({name,AnimatorParameterType::Float,false,0,0,tree.ParameterYId});
			editor.Dirty=true;
		}
		ImGui::EndCombo();
	}
	auto param=std::find_if(params.begin(),params.end(),[&](auto& p){return p.Id==tree.ParameterXId;});
	if (InspectorUI::BeginCombo("X parameter",param==params.end() ? "Missing" : param->Name.c_str()))
	{
		for (auto& p : params)
			if (p.Type==AnimatorParameterType::Float && p.Id!=tree.ParameterYId && ImGui::Selectable(p.Name.c_str(),p.Id==tree.ParameterXId))
			{ tree.ParameterXId=p.Id; editor.Dirty=true; }
		ImGui::EndCombo();
	}
	editor.Dirty |= InspectorUI::DragFloat("Cycle (s)",&tree.CycleSeconds,0.01f,0.001f,3600.f);
	auto& leaves=tree.Children;
	const float low=leaves.front().Threshold, high=leaves.back().Threshold;
	const float width=std::max(1.f,ImGui::GetContentRegionAvail().x);
	const float height=ImGui::GetFrameHeight()*4;
	auto origin=ImGui::GetCursorScreenPos();
	auto draw=ImGui::GetWindowDrawList();
	ImGui::InvisibleButton("Weights",ImVec2(width,height));
	draw->AddRectFilled(origin,ImVec2(origin.x+width,origin.y+height),ImGui::GetColorU32(ImGuiCol_FrameBg));
	if (tree.ParameterYId)
	{
		float xmin=low-0.25f,xmax=high+0.25f,ymin=leaves.front().Y,ymax=ymin;
		for (auto& ch : leaves) {ymin=std::min(ymin,ch.Y);ymax=std::max(ymax,ch.Y);}
		ymin-=0.25f; ymax+=0.25f;
		if (ImGui::IsItemActive())
		{
			editor.Preview=std::lerp(xmin,xmax,std::clamp((ImGui::GetMousePos().x-origin.x)/width,0.f,1.f));
			editor.PreviewY=std::lerp(ymax,ymin,std::clamp((ImGui::GetMousePos().y-origin.y)/height,0.f,1.f));
		}
		editor.Preview=std::clamp(editor.Preview,xmin,xmax);
		editor.PreviewY=std::clamp(editor.PreviewY,ymin,ymax);
		auto point=[&](float x,float y){return ImVec2(origin.x+width*(x-xmin)/(xmax-xmin),origin.y+height*(ymax-y)/(ymax-ymin));};
		for (auto& ch : leaves) draw->AddCircleFilled(point(ch.Threshold,ch.Y),4*InspectorUI::Scale(),ImGui::GetColorU32(ImGuiCol_PlotLines));
		draw->AddCircle(point(editor.Preview,editor.PreviewY),6*InspectorUI::Scale(),ImGui::GetColorU32(ImGuiCol_Text),0,2);
		InspectorUI::SliderFloat("Preview X",&editor.Preview,xmin,xmax,"%.2f");
		InspectorUI::SliderFloat("Preview Y",&editor.PreviewY,ymin,ymax,"%.2f");
	}
	else if (high>low)
	{
		if (ImGui::IsItemActive()) editor.Preview=std::lerp(low,high,std::clamp((ImGui::GetMousePos().x-origin.x)/width,0.f,1.f));
		editor.Preview=std::clamp(editor.Preview,low,high);
		auto x=[&](float v) {return origin.x+width*(v-low)/(high-low);};
		for (size_t i=0;i<leaves.size();++i)
		{
			auto point=ImVec2(x(leaves[i].Threshold),origin.y+4);
			auto color=ImGui::GetColorU32(i%2 ? ImGuiCol_PlotLines : ImGuiCol_PlotHistogram);
			if (i) draw->AddLine(point,ImVec2(x(leaves[i-1].Threshold),origin.y+height),color,2);
			if (i+1<leaves.size()) draw->AddLine(point,ImVec2(x(leaves[i+1].Threshold),origin.y+height),color,2);
		}
		draw->AddLine({x(editor.Preview),origin.y},{x(editor.Preview),origin.y+height},ImGui::GetColorU32(ImGuiCol_Text),2);
		InspectorUI::SliderFloat("Preview",&editor.Preview,low,high,"%.2f");
	}
	if (auto actor=m_Shared.SelectionContext; actor && actor.HasComponent<AnimatorComponent>()
		&& actor.ReadComponent<AnimatorComponent>().BindingKind==AnimatorTargetKind::Skeletal && !m_Shared.Context->IsRuntimeRunning())
	{
		if (ImGui::Button(editor.PreviewMotion ? "Stop motion" : "Preview motion in Game"))
		{
			editor.PreviewMotion=!editor.PreviewMotion;
			editor.PreviewTime=0;
		}
		if (editor.PreviewMotion && tree.CycleSeconds>0)
		{
			if (!m_Shared.CameraPreview || m_Shared.PreviewSource.lock()!=m_Shared.Context)
			{
				m_Shared.CameraPreview=Scene::Copy(m_Shared.Context);
				m_Shared.PreviewSource=m_Shared.Context;
			}
			auto copy=m_Shared.CameraPreview;
			Entity target=copy ? copy->FindEntityByUUID(actor.GetUUID()) : Entity{};
			if (target && target.HasComponent<AnimatorComponent>())
			{
				auto& rt=target.GetComponent<AnimatorComponent>().Runtime;
				rt.Directed.Owner=actor.GetUUID();
				rt.Directed.Weight=1;
				auto controller=CreateRef<AnimatorControllerAsset>(editor.Asset);
				for (auto& p : controller->Parameters) if (p.Id==tree.ParameterYId) p.FloatValue=editor.PreviewY;
				rt.Directed.A.Controller=controller;
				rt.Directed.A.Tree=Ref<const BlendTree1D>(controller,&controller->BlendTrees[it-trees.begin()]);
				rt.Directed.A.Parameter=editor.Preview;
				editor.PreviewTime+=ImGui::GetIO().DeltaTime;
				rt.Directed.A.Time=editor.PreviewTime;
				++rt.PoseRevision;
				copy->SamplePreviewPose();
			}
		}
	}
	else ImGui::TextDisabled("Select a Skeletal Animator to preview motion.");
	auto weights=tree.EvaluateWeights(editor.Preview,editor.PreviewY);
	if (ImGui::BeginTable("Leaves",tree.ParameterYId ? 5 : 4,ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_Resizable|ImGuiTableFlags_RowBg))
	{
		ImGui::TableSetupColumn("Motion");
		ImGui::TableSetupColumn(tree.ParameterYId ? "X" : "Threshold");
		if (tree.ParameterYId) ImGui::TableSetupColumn("Y");
		ImGui::TableSetupColumn("Phase");
		ImGui::TableSetupColumn("Weight");
		ImGui::TableHeadersRow();
		for (size_t i=0;i<leaves.size();++i)
		{
			auto& c=leaves[i];
			ImGui::PushID(std::to_string(c.Id).c_str());
			ImGui::TableNextColumn();
			auto child=AssetManager::Get().GetRegistry().GetSubAsset(c.ClipHandle);
			auto label=c.TreeId ? "Tree "+std::to_string(c.TreeId) : uint64_t(c.ClipHandle) ? child ? child->Name : std::string("Missing") : c.ClipName;
			if (ImGui::Selectable((label.empty() ? "Select motion" : label.c_str()),editor.Leaf==c.Id)) editor.Leaf=c.Id;
			ImGui::TableNextColumn();
			ImGui::SetNextItemWidth(-1);
			editor.Dirty|=InspectorUI::CompactFloat(tree.ParameterYId ? "X" : "T",&c.Threshold,0.01f);
			if (tree.ParameterYId)
			{
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(-1);
				editor.Dirty|=InspectorUI::CompactFloat("Y",&c.Y,0.01f);
			}
			ImGui::TableNextColumn();
			ImGui::SetNextItemWidth(-1);
			editor.Dirty|=InspectorUI::CompactFloat("P",&c.PhaseOffset,0.005f,0,0.9999f,"%.3f",ImGuiSliderFlags_AlwaysClamp);
			ImGui::TableNextColumn();
			float weight=weights[i];
			ImGui::ProgressBar(weight,ImVec2(-1,ImGui::GetFrameHeight()));
			ImGui::PopID();
		}
		ImGui::EndTable();
	}
	auto selected=std::find_if(leaves.begin(),leaves.end(),[&](auto& c){return c.Id==editor.Leaf;});
	if (selected==leaves.end()) { selected=leaves.begin(); editor.Leaf=selected->Id; }
	auto action=InspectorUI::ListFooter("Leaves",leaves.size()<32,leaves.size()>2,"Add motion","Remove selected motion");
	if (action==InspectorUI::ListAction::Add)
	{
		editor.Leaf=UUID();
		leaves.push_back({editor.Leaf,high+1});
		editor.Dirty=true;
	}
	else if (action==InspectorUI::ListAction::Remove) { leaves.erase(selected); editor.Dirty=true; }
	else
	{
		ImGui::TextDisabled("Selected motion");
		if (InspectorUI::BeginCombo("Child",selected->TreeId ? std::to_string(selected->TreeId).c_str() : "Clip"))
		{
			if (ImGui::Selectable("Clip",!selected->TreeId)) {selected->TreeId=0;editor.Dirty=true;}
			for (auto& t : trees)
			{
				if (t.Id==tree.Id) continue;
				auto st=std::find_if(editor.Asset.States.begin(),editor.Asset.States.end(),[&](auto& item){return item.TreeId==t.Id;});
				auto name=(st==editor.Asset.States.end() ? std::string("Tree") : st->Name)+" / "+std::to_string(t.Id);
				if (ImGui::Selectable(name.c_str(),selected->TreeId==t.Id))
				{selected->TreeId=t.Id;selected->ClipHandle=AssetHandle(0);selected->ClipName.clear();editor.Dirty=true;}
			}
			ImGui::EndCombo();
		}
		if (selected->TreeId && ImGui::Button("Edit child tree"))
		{
			editor.Tree=selected->TreeId;
			editor.Leaf=0;
			return;
		}
		if (!selected->TreeId && DrawTypedAuthoringAssetField("Clip",AssetType::SkeletalClip,selected->ClipHandle))
		{
			selected->ClipName.clear();
			editor.Dirty=true;
		}
		if (!selected->TreeId && !uint64_t(selected->ClipHandle)) editor.Dirty|=EditCinematicText("Embedded clip",selected->ClipName);
	}
	if (editor.Dirty)
	{
		std::stable_sort(leaves.begin(),leaves.end(),[](auto& a,auto& b){return a.Threshold<b.Threshold;});
		std::string error;
		if (!AnimatorControllerAssetCodec::Validate(editor.Asset,error)) ImGui::TextWrapped("%s",error.c_str());
	}
}

void SceneAuthoringEditorsPanel::DrawTimeline(bool& open,bool edit)
{
	auto selected=m_Shared.SelectionContext;
	if (m_Shared.CameraPreview && (!edit || m_Shared.PreviewSource.lock()!=m_Shared.Context || !selected ||
		(m_Shared.PreviewCamera ? uint64_t(selected.GetUUID())!=m_Shared.PreviewCamera :
			ImGui::GetFrameCount()-m_AnimatorControllerAssetEditor.LastDraw>1 || !m_AnimatorControllerAssetEditor.PreviewMotion || !m_AnimatorControllerAssetEditor.Tree || !selected.HasComponent<AnimatorComponent>())))
	{
		m_Shared.CameraPreview.reset();
		m_Shared.PreviewCamera=0;
	}
	if (m_Shared.CameraPreview && m_Shared.PreviewCamera)
	{
		auto copy=m_Shared.CameraPreview;
		Entity primary=copy->GetPrimaryCameraEntity();
		Entity camera=copy->FindEntityByUUID(selected.GetUUID());
		if (primary && primary.HasComponent<CameraBrain>() && camera && selected.HasComponent<VirtualCamera>())
		{
			camera.GetComponent<VirtualCamera>()=selected.ReadComponent<VirtualCamera>();
			camera.GetComponent<Transform>()=selected.ReadComponent<Transform>();
			primary.GetComponent<CameraBrain>().Runtime.ShotA=m_Shared.PreviewCamera;
			copy->UpdateCameraBrains(0,true);
		}
		else { m_Shared.CameraPreview.reset(); m_Shared.PreviewCamera=0; }
	}
	if (m_PreviewSource.lock()!=m_Shared.Context || !edit) m_TimelinePreview.reset();
	const bool began=open;
	if (open) PrepareEditorToolWindow(ImVec2(940,520),ImVec2(420,300));
	bool visible=open && BeginEditorWindow("Timeline",&open);
	if (visible && open) DrawTimelineContent(edit);
	if (!visible || !open) { m_PreviewPlaying=false; m_TimelinePreview.reset(); }
	if (began) ImGui::End();
}

void SceneAuthoringEditorsPanel::DrawTimelineContent(bool edit)
{
	using Asset=TimelineAsset;
	using Kind=Asset::Kind;
	Entity selected = m_Shared.SelectionContext;
	const uint64_t selection = selected ? uint64_t(selected.GetUUID()) : 0;
	const bool hasDirector = selected && selected.HasComponent<TimelineDirector>();
	const uint64_t sequence = hasDirector ? uint64_t(selected.ReadComponent<TimelineDirector>().Timeline) : 0;
	ImGui::BeginDisabled(!m_TimelineHandle);
	if (ImGui::Checkbox("Lock",&m_TimelineLocked) && !m_TimelineLocked) m_TimelineSelection = UINT64_MAX;
	ImGui::EndDisabled();
	ImGui::SameLine();
	if (!m_TimelineLocked && (selection!=m_TimelineSelection || sequence!=m_LastSequence))
	{
		m_TimelineSelection=selection;
		m_LastSequence=sequence;
		m_TimelineMessage.clear();
		if (sequence && sequence!=m_TimelineHandle)
		{
			if (!OpenAuthoringAsset(AssetHandle(sequence),AssetType::Timeline))
				m_TimelineMessage="Missing Timeline. Repair the Director reference in Inspector.";
		}
		if (!sequence || sequence!=m_TimelineHandle)
		{
			m_TimelineHandle=0;
			m_TimelinePreview.reset();
			m_PreviewPlaying=false;
		}
		else if (m_Timelines[sequence].Director!=selection)
		{
			m_Timelines[sequence].Director=selection;
			m_TimelinePreview.reset();
			m_PreviewPlaying=false;
		}
	}
	AssetHandle handle(m_TimelineHandle);
	if (DrawTypedAuthoringAssetField("Sequence",AssetType::Timeline,handle))
	{
		if (uint64_t(handle)) OpenAuthoringAsset(handle,AssetType::Timeline);
		else { m_TimelineHandle=0; m_TimelineLocked=false; m_TimelinePreview.reset(); m_PreviewPlaying=false; }
	}
	if (!m_TimelineMessage.empty()) ImGui::TextWrapped("%s",m_TimelineMessage.c_str());
	if (!m_TimelineHandle)
	{
		ImGui::BeginDisabled();
		for (auto label : {"Preview","|<","<","Play",">",">|"})
		{ ImGui::Button(label); ImGui::SameLine(); }
		ImGui::TextDisabled("0");
		ImGui::EndDisabled();
		const auto avail=ImGui::GetContentRegionAvail();
		ImGui::SetCursorPosY(ImGui::GetCursorPosY()+std::max(0.f,avail.y*.5f-ImGui::GetFrameHeight()));
		const std::string hint = !selected ? "Choose a Timeline above or select an object to create one." :
			sequence ? "The selected Director references an unavailable Timeline." :
			"Create a Timeline and bind it to " + selected.GetName() + (hasDirector ? "." : " with a new Director.");
		const float x=ImGui::GetCursorPosX();
		ImGui::SetCursorPosX(x+std::max(0.f,(avail.x-ImGui::CalcTextSize(hint.c_str()).x)*.5f));
		ImGui::TextWrapped("%s",hint.c_str());
		const float width=100*InspectorUI::Scale();
		ImGui::SetCursorPosX(x+std::max(0.f,(avail.x-width)*.5f));
		ImGui::BeginDisabled(!edit || !selected || sequence || !m_Shared.Project);
		if (ImGui::Button("Create",{width,0}))
		{
			auto created=CreateDocument(AssetType::Timeline,m_TimelineMessage);
			if (uint64_t(created) && m_Timelines[uint64_t(created)].Loaded)
			{
				auto& director=hasDirector ? selected.GetComponent<TimelineDirector>() : selected.AddComponent<TimelineDirector>();
				director.Timeline=created;
				m_Timelines[uint64_t(created)].Director=selection;
				m_Shared.MarkModified(true);
			}
		}
		ImGui::EndDisabled();
		return;
	}
	auto& draft=m_Timelines[m_TimelineHandle];
	auto& asset=draft.Asset;
	const auto path=AssetManager::Get().ResolvePath(AssetHandle(m_TimelineHandle));
	if (!draft.Loaded) { ImGui::TextWrapped("%s",draft.Message.c_str()); return; }
	auto& scene=m_Shared.Context;
	auto find=[&](uint64_t id) {return scene && id ? scene->FindEntityByUUID(UUID(id)) : Entity{};};
	auto matches=[&](Entity e) {return e && e.HasComponent<TimelineDirector>() &&
		uint64_t(e.ReadComponent<TimelineDirector>().Timeline)==m_TimelineHandle;};
	if (edit && selected && !sequence && !m_TimelineLocked)
	{
		if (ImGui::Button(("Bind to "+selected.GetName()+"###BindDirector").c_str()))
		{
			auto& director=hasDirector ? selected.GetComponent<TimelineDirector>() : selected.AddComponent<TimelineDirector>();
			director.Timeline=AssetHandle(m_TimelineHandle);
			draft.Director=selection;
			m_Shared.MarkModified(true);
		}
	}
	Entity bound=find(draft.Director);
	if (!matches(bound)) { bound={}; m_TimelinePreview.reset(); m_PreviewPlaying=false; }
	int count=0;
	if (scene)
		for (auto id : scene->GetEntityOrder())
			if (auto e=find(id); matches(e)) ++count;
	if (!bound && !m_TimelineLocked && count==1)
		for (auto id : scene->GetEntityOrder())
			if (auto e=find(id); matches(e)) { bound=e; draft.Director=id; break; }
	if (!bound && count>1) ImGui::TextDisabled("Choose a Director to preview this sequence.");
	if (InspectorUI::BeginCombo("Director",bound ? bound.GetName().c_str() : "None"))
	{
		if (scene)
			for (auto id : scene->GetEntityOrder())
				if (auto e=find(id); matches(e) && ImGui::Selectable((e.GetName()+"###"+std::to_string(uint64_t(id))).c_str(),bound==e))
				{ bound=e; draft.Director=id; m_TimelinePreview.reset(); m_PreviewPlaying=false; }
		ImGui::EndCombo();
	}
	const auto writable=edit && WritableCinematicAsset(path);
	auto reset=[&]{ m_TimelinePreview.reset(); m_PreviewPlaying=false; };
	ImGui::BeginDisabled(!draft.Dirty || !writable);
	if (DocumentCommands::Button("Apply"))
	{
		std::string baseline,document,error;
		if (!ReadAuthoringAssetDocument(path,baseline,error) || baseline!=draft.Baseline)
			draft.Message="Asset changed on disk. Revert to reload.";
		else if (!asset.Encode(document,error) ||
			!AuthoringRecovery::KeepPrevious(AssetManager::Get().GetRegistry(),AssetHandle(m_TimelineHandle),baseline,error) ||
			!FileSystem::WriteFileAtomically(path,document,error)) draft.Message=error;
		else
		{
			draft.Baseline=document;
			draft.Dirty=false;
			draft.Message=uint64_t(AssetManager::Get().ImportAsset(path)) && AssetManager::Get().Refresh() ?
				"Saved" : "Saved, but import failed. Check dependencies.";
		}
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	if (ImGui::Button("Revert")) { draft.Dirty=false; OpenAuthoringAsset(AssetHandle(m_TimelineHandle),AssetType::Timeline); return; }
	auto history=[&](const char* label,auto& src,auto& dst) {
		ImGui::SameLine();
		ImGui::BeginDisabled(!writable || src.empty());
		if (DocumentCommands::HistoryButton(label,&src==&draft.Redo))
		{
			dst.push_back(std::move(asset)); asset=std::move(src.back()); src.pop_back();
			draft.Valid=asset.Validate(draft.Validation);
			draft.Before.reset();
			draft.Dirty=true; reset();
		}
		ImGui::EndDisabled();
	};
	history("Undo",draft.Undo,draft.Redo);
	history("Redo",draft.Redo,draft.Undo);
	ImGui::SameLine();
	ImGui::TextDisabled("%d Director(s)%s",count,!writable ? " (read-only)" : draft.Dirty ? " *" : "");
	if (!draft.Message.empty()) ImGui::TextWrapped("%s",draft.Message.c_str());

	const double frame=Asset::Ticks/asset.DisplayRate;
	auto clampTime=[&](double tick) { return std::clamp(tick,0.,double(asset.DurationTicks)); };
	auto snap=[&](double tick) { return int64_t(clampTime(draft.Snap ? std::round(tick/frame)*frame : std::round(tick))); };
	auto beginTimelinePreview=[&] {
		if (auto it=m_Montages.find(m_MontageHandle); it!=m_Montages.end())
			it->second.Playing=false;
		m_MontagePreview.reset();
		m_TimelinePreview=Scene::Copy(scene);
		m_PreviewSource=scene;
	};
	ImGui::BeginDisabled(!edit || !bound);
	if (ImGui::Button(m_PreviewPlaying ? "Pause" : "Play"))
	{
		if (draft.Tick>=asset.DurationTicks) draft.Tick=0;
		m_PreviewPlaying=!m_PreviewPlaying;
		if (!m_TimelinePreview) beginTimelinePreview();
	}
	ImGui::SameLine();
	if (ImGui::Button(m_TimelinePreview ? "Exit preview" : "Preview"))
	{
		if (m_TimelinePreview) reset();
		else beginTimelinePreview();
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	if (ImGui::Button("<")) { draft.Tick=clampTime(draft.Tick-frame); m_PreviewPlaying=false; }
	ImGui::SameLine();
	if (ImGui::Button(">")) { draft.Tick=clampTime(draft.Tick+frame); m_PreviewPlaying=false; }
	ImGui::SameLine();
	ImGui::Text("%.3f s  f%.0f",draft.Tick/Asset::Ticks,std::floor(draft.Tick/frame));
	if (m_PreviewPlaying && m_TimelinePreview)
	{
		draft.Tick=clampTime(draft.Tick+ImGui::GetIO().DeltaTime*Asset::Ticks);
		if (draft.Tick>=asset.DurationTicks) m_PreviewPlaying=false;
	}
	InspectorUI::Checkbox("Frame snap",&draft.Snap);
	ImGui::SameLine();
	InspectorUI::Checkbox("Edges",&draft.SnapEdges);
	ImGui::SameLine();
	if (ImGui::Button("Fit")) { draft.Zoom=1; draft.Origin=0; }

	// Take a single before-image for a continuous edit.
	const bool interacting=ImGui::IsMouseClicked(0) || ImGui::IsAnyItemActive() || ImGui::IsMouseDown(0)
		|| ImGui::GetIO().InputQueueCharacters.Size;
	if (interacting && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !draft.Before)
	{
		draft.Before=asset;
		draft.WasDirty=draft.Dirty;
		draft.Edited=false;
	}
	bool changed=false;
	auto slotName=[&](uint64_t id) -> const char* {
		for (auto& s : asset.Slots) if (s.Id==id) return s.Name.c_str();
		return "Missing slot";
	};
	auto addSlot=[&](Kind kind,const std::string& name) {
		asset.Slots.push_back({UUID(),name,kind});
		return asset.Slots.back().Id;
	};
	ImGui::BeginDisabled(!writable);
	if (ImGui::Button("+ Track")) ImGui::OpenPopup("Add Track");
	if (ImGui::BeginPopup("Add Track"))
	{
		for (auto kind : {Kind::Brain,Kind::Animator,Kind::Audio,Kind::Transform,Kind::Signal})
		{
			const char* label=kind==Kind::Brain ? "Camera Shot" : kind==Kind::Animator ? "Animation" :
				kind==Kind::Audio ? "Audio" : kind==Kind::Transform ? "Transform" : "Signal";
			if (!ImGui::MenuItem(label)) continue;
			std::string name=std::string(label)+" "+std::to_string(asset.Tracks.size()+1);
			uint64_t slot=(kind==Kind::Signal || kind==Kind::Audio) ? 0 : addSlot(kind,name);
			if (kind==Kind::Brain) addSlot(Kind::Camera,"Camera "+std::to_string(asset.Slots.size()));
			draft.Track=UUID(); draft.Clip=draft.Marker=0;
			asset.Tracks.push_back({draft.Track,name,kind,slot});
			changed=true;
		}
		ImGui::EndPopup();
	}
	ImGui::SameLine();
	if (ImGui::Button("+ Camera slot")) { addSlot(Kind::Camera,"Camera "+std::to_string(asset.Slots.size()+1)); changed=true; }
	if (ImGui::TreeNode("Sequence and slots"))
	{
		int rates[]={24,25,30,50,60};
		if (InspectorUI::BeginCombo("Frame rate",std::to_string(asset.DisplayRate).c_str()))
		{
			for (auto rate : rates) if (ImGui::Selectable(std::to_string(rate).c_str())) { asset.DisplayRate=rate; changed=true; }
			ImGui::EndCombo();
		}
		int64_t duration=asset.DurationTicks;
		if (InspectorUI::InputScalar("Duration (ticks)",ImGuiDataType_S64,&duration) && duration>0 && duration<=Asset::Ticks*86400*365)
		{ asset.DurationTicks=duration; changed=true; }
		uint64_t erase=0;
		for (auto& slot : asset.Slots)
		{
			ImGui::PushID(std::to_string(slot.Id).c_str());
			bool locked=std::any_of(asset.Tracks.begin(),asset.Tracks.end(),[&](auto& tr){
				return tr.Locked && (tr.SlotId==slot.Id || std::any_of(tr.Clips.begin(),tr.Clips.end(),[&](auto& clip){return clip.CameraSlot==slot.Id;}));
			});
			ImGui::BeginDisabled(locked);
			changed |= EditCinematicText(("Slot "+std::to_string(slot.Id)).c_str(),slot.Name);
			if (slot.Type==Kind::Camera && ImGui::SmallButton("Remove camera slot")) erase=slot.Id;
			ImGui::EndDisabled();
			ImGui::PopID();
		}
		if (erase) { std::erase_if(asset.Slots,[&](auto& s){return s.Id==erase;}); changed=true; }
		ImGui::TreePop();
	}
	ImGui::EndDisabled();
	const float row=ImGui::GetFrameHeightWithSpacing()*1.18f;
	const auto origin=ImGui::GetCursorScreenPos();
	const float width=std::max(1.f,ImGui::GetContentRegionAvail().x);
	const float gutter=std::min(width*0.35f,165*InspectorUI::Scale());
	const float left=origin.x+gutter, right=origin.x+width;
	const float bottom=origin.y+row*(1+asset.Tracks.size());
	const auto mouse=ImGui::GetMousePos();
	const float scale=(right-left)*float(draft.Zoom/asset.DurationTicks);
	auto x=[&](double tick){return left+float(tick-draft.Origin)*scale;};
	auto tickAt=[&](float px){return draft.Origin+(px-left)/scale;};
	auto draw=ImGui::GetWindowDrawList();
	auto color=[](ImGuiCol c){return ImGui::GetColorU32(c);};
	ImGui::InvisibleButton("Tracks",{width,bottom-origin.y},ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonMiddle);
	bool hovered=ImGui::IsItemHovered();
	if (hovered && mouse.x>=left)
	{
		ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
		if (auto wheel=ImGui::GetIO().MouseWheel; wheel!=0)
		{
			draft.Zoom=std::clamp(draft.Zoom*std::pow(1.25,wheel),1.,256.);
			draft.Origin=tickAt(mouse.x)-(mouse.x-left)*asset.DurationTicks/((right-left)*draft.Zoom);
		}
	}
	if (ImGui::IsItemActive() && ImGui::IsMouseDragging(2)) draft.Origin-=ImGui::GetIO().MouseDelta.x/scale;
	draft.Origin=std::clamp(draft.Origin,0.,asset.DurationTicks*(1-1/draft.Zoom));
	const bool pressed=hovered && ImGui::IsMouseClicked(0);
	if (pressed && mouse.y<origin.y+row && mouse.x>=left) draft.DragMode=4;
	if (draft.DragMode==4 && ImGui::IsMouseDown(0)) { draft.Tick=snap(tickAt(mouse.x)); m_PreviewPlaying=false; }
	draw->AddRectFilled(origin,{right,bottom},color(ImGuiCol_FrameBg));
	draw->PushClipRect({left,origin.y},{right,bottom},true);
	const auto stride=std::max(frame,std::ceil(78*InspectorUI::Scale()/(scale*frame))*frame);
	for (double t=std::ceil(draft.Origin/stride)*stride; t<=asset.DurationTicks && x(t)<=right; t+=stride)
	{
		draw->AddLine({x(t),origin.y},{x(t),bottom},color(ImGuiCol_Border));
		char label[32]; std::snprintf(label,sizeof(label),"%.2f",t/Asset::Ticks);
		draw->AddText({x(t)+3,origin.y+3},color(ImGuiCol_TextDisabled),label);
	}
	draw->PopClipRect();
	const bool solo=asset.HasSolo();
	for (size_t i=0;i<asset.Tracks.size();++i)
	{
		auto& track=asset.Tracks[i];
		float y=origin.y+(i+1)*row;
		bool onRow=pressed && mouse.y>=y && mouse.y<y+row;
		if (onRow) { draft.Track=track.Id; draft.Clip=draft.Marker=0; }
		draw->AddLine({origin.x,y},{right,y},color(ImGuiCol_Border));
		draw->PushClipRect({origin.x,y},{left,y+row},true);
		draw->AddRectFilled({origin.x,y},{left,y+row},color(draft.Track==track.Id ? ImGuiCol_Header : ImGuiCol_TitleBg));
		auto title=std::string(track.Locked ? "[L] " : "")+(track.Solo ? "[S] " : "")+(track.Muted ? "[M] " : "")+track.Name;
		draw->AddText({origin.x+4,y+4},color(track.Muted || (solo && !track.Solo) ? ImGuiCol_TextDisabled : ImGuiCol_Text),title.c_str());
		if (hovered && mouse.x<left && mouse.y>=y && mouse.y<y+row) ImGui::SetTooltip("%s",title.c_str());
		draw->PopClipRect();
		draw->PushClipRect({left,y},{right,y+row},true);
		for (auto& c : track.Clips)
		{
			float start=x(c.Start),end=x(c.End());
			if (end<left || start>right) continue;
			if (onRow && mouse.x>=std::max(left,start) && mouse.x<=end)
			{
				draft.Clip=c.Id;
				if (writable && !track.Locked)
				{
					draft.DragStart=c; draft.DragX=mouse.x;
					draft.DragMode=mouse.x-start<6 ? 1 : end-mouse.x<6 ? 3 : 2;
				}
			}
			bool selected=draft.Clip==c.Id;
			draw->AddRectFilled({start,y+2},{end,y+row-2},color(selected ? ImGuiCol_HeaderActive : ImGuiCol_Button));
			draw->AddRect({start,y+2},{end,y+row-2},color(selected ? ImGuiCol_Text : ImGuiCol_PlotLines));
			draw->PushClipRect({start,y},{end,y+row},true);
			const char* title=track.Type==Kind::Brain ? slotName(c.CameraSlot) : track.Type==Kind::Audio ? "Audio" : track.Type==Kind::Transform ? "Local TRS" : c.TreeId ? "Blend Tree" : "Clip";
			draw->AddText({start+5,y+4},color(ImGuiCol_Text),title);
			draw->PopClipRect();
		}
		for (auto& m : track.Markers)
		{
			float px=x(m.Tick);
			if (onRow && mouse.x>=left && std::abs(mouse.x-px)<10) draft.Marker=m.Id;
			draw->AddTriangleFilled({px-7,y+4},{px+7,y+4},{px,y+row-4},color(draft.Marker==m.Id ? ImGuiCol_Text : ImGuiCol_PlotHistogram));
			draw->AddText({px+9,y+4},color(ImGuiCol_Text),m.Key.c_str());
		}
		draw->PopClipRect();
	}
	if (x(draft.Tick)>=left && x(draft.Tick)<=right)
		draw->AddLine({x(draft.Tick),origin.y},{x(draft.Tick),bottom},color(ImGuiCol_PlotHistogram),2);
	ImGui::BeginDisabled(!writable);
	uint64_t removeTrack=0;
	for (auto& track : asset.Tracks)
	{
		if (track.Id!=draft.Track) continue;
		changed|=InspectorUI::Checkbox("Mute",&track.Muted);
		changed|=InspectorUI::Checkbox("Solo",&track.Solo);
		changed|=InspectorUI::Checkbox("Edit lock",&track.Locked);
		if (track.Locked) { ImGui::TextDisabled("Unlock to edit clips and track settings."); continue; }
		changed|=EditCinematicText("Track",track.Name);
		if (ImGui::SmallButton("Remove track")) removeTrack=track.Id;
		if (track.SlotId) ImGui::TextDisabled("Output  %s",slotName(track.SlotId));
		if (track.Type==Kind::Signal)
		{
			auto action=InspectorUI::ListFooter("Markers",true,draft.Marker!=0,"Add signal at cursor","Remove signal");
			if (action==InspectorUI::ListAction::Add)
			{
				draft.Marker=UUID();
				track.Markers.push_back({draft.Marker,std::min(asset.DurationTicks-1,snap(draft.Tick)),"Signal"});
				changed=true;
			}
			if (action==InspectorUI::ListAction::Remove)
			{
				std::erase_if(track.Markers,[&](auto& m){return m.Id==draft.Marker;}); draft.Marker=0; changed=true;
			}
			for (auto& m : track.Markers) if (m.Id==draft.Marker)
			{
				changed|=EditCinematicText("Signal key",m.Key);
				changed|=InspectorUI::InputScalar("Tick",ImGuiDataType_S64,&m.Tick);
			}
			continue;
		}
		auto action=InspectorUI::ListFooter("Clips",true,draft.Clip!=0,"Add clip at cursor","Remove selected clip");
		if (action==InspectorUI::ListAction::Add)
		{
			auto& clip=track.Clips.emplace_back();
			draft.Clip=clip.Id=UUID();
			clip.Start=std::min(asset.DurationTicks-1,snap(draft.Tick));
			clip.Duration=std::min(Asset::Ticks,asset.DurationTicks-clip.Start);
			if (track.Type==Kind::Audio) clip.Loop=false;
			if (track.Type==Kind::Transform) clip.Poses.push_back({0});
			if (track.Type==Kind::Brain)
				for (auto& s : asset.Slots) if (s.Type==Kind::Camera) {clip.CameraSlot=s.Id; break;}
			changed=true;
		}
		if (action==InspectorUI::ListAction::Remove)
		{
			std::erase_if(track.Clips,[&](auto& c){return c.Id==draft.Clip;}); draft.Clip=0; changed=true;
		}
		for (auto& c : track.Clips)
		{
			if (c.Id!=draft.Clip) continue;
			if (draft.DragMode>=1 && draft.DragMode<=3 && ImGui::IsMouseDragging(0))
			{
				auto& old=draft.DragStart;
				auto snapEdge=[&](double tick) {
					auto t=snap(tick);
					if (draft.SnapEdges)
						for (auto& other : track.Clips)
							if (other.Id!=c.Id)
								for (auto edge : {other.Start,other.End()})
									if (std::abs(tick-edge)*scale<=6) return edge;
					return t;
				};
				double delta=(mouse.x-draft.DragX)/scale;
				c=old;
				if (draft.DragMode==3) c.Duration=std::max<int64_t>(1,snapEdge(old.End()+delta)-old.Start);
				else if (draft.DragMode==2) c.Start=std::min(snapEdge(old.Start+delta),asset.DurationTicks-old.Duration);
				else
				{
					c.Start=std::min(snapEdge(old.Start+delta),old.End()-1);
					if (track.Type==Kind::Animator || track.Type==Kind::Audio)
					{
						c.Start=std::max(c.Start,old.Start-int64_t(std::min(double(old.Start),old.SourceIn/double(c.Rate))));
						c.SourceIn=old.SourceIn+std::llround((c.Start-old.Start)*double(c.Rate));
					}
					c.Duration=old.End()-c.Start;
				}
				changed=true;
			}
			ImGui::TextDisabled("Clip  %llu   /   60000 ticks per second",static_cast<unsigned long long>(c.Id));
			auto field=[&](const char* name,int64_t& v,int64_t min=0) {
				if (InspectorUI::InputScalar(name,ImGuiDataType_S64,&v)) {v=std::clamp(v,min,Asset::Ticks*86400*365);changed=true;}
			};
			field("Start",c.Start);
			field("Duration",c.Duration,1);
			if (track.Type==Kind::Brain)
			{
				if (InspectorUI::BeginCombo("Camera",slotName(c.CameraSlot)))
				{
					for (auto& s : asset.Slots) if (s.Type==Kind::Camera && ImGui::Selectable(s.Name.c_str(),s.Id==c.CameraSlot))
					{ c.CameraSlot=s.Id; changed=true; }
					ImGui::EndCombo();
				}
			}
			else if (track.Type==Kind::Audio)
			{
				changed|=DrawTypedAuthoringAssetField("Audio clip",AssetType::Audio,c.Source);
				field("Source in",c.SourceIn);
				field("Fade in",c.FadeIn);
				field("Fade out",c.FadeOut);
				changed|=InspectorUI::SliderFloat("Volume",&c.Volume,0.f,1.f,"%.2f");
				changed|=InspectorUI::Checkbox("Loop",&c.Loop);
				ImGui::TextWrapped("Resident audio on the Music bus. Silent during editor preview.");
			}
			else if (track.Type==Kind::Transform)
			{
				field("Fade in",c.FadeIn);
				field("Fade out",c.FadeOut);
				ImGui::TextWrapped("Local space. Rotation uses degrees. Physics bodies and bone attachments cannot be driven.");
				int erase=-1;
				if (c.Poses.size()>2) ImGui::BeginChild("Pose keys",ImVec2(0,row*9));
				for (int i=0;i<int(c.Poses.size());++i)
				{
					auto& k=c.Poses[i];
					ImGui::PushID(i);
					field("Local tick",k.Tick);
					changed|=InspectorUI::DragFloat3("Position",&k.Position.x,0.01f);
					changed|=InspectorUI::DragFloat3("Rotation",&k.RotationDegrees.x,0.5f);
					changed|=InspectorUI::DragFloat3("Scale",&k.Scale.x,0.01f,0.001f,10000.f);
					if (c.Poses.size()>1 && ImGui::SmallButton("Remove pose")) erase=i;
					ImGui::PopID();
				}
				if (c.Poses.size()>2) ImGui::EndChild();
				if (erase>=0) {c.Poses.erase(c.Poses.begin()+erase);changed=true;}
				auto local=std::clamp<int64_t>(snap(draft.Tick)-c.Start,0,c.Duration);
				auto keys=InspectorUI::ListFooter("PoseKeys",std::none_of(c.Poses.begin(),c.Poses.end(),[&](auto& k){return k.Tick==local;}),
					c.Poses.size()>1,"Insert pose at cursor","Remove last pose");
				if (keys==InspectorUI::ListAction::Add)
				{
					auto k=c.Pose(local); k.Tick=local; c.Poses.push_back(k); changed=true;
				}
				if (keys==InspectorUI::ListAction::Remove) {c.Poses.pop_back();changed=true;}
				if (changed) std::stable_sort(c.Poses.begin(),c.Poses.end(),[](auto& a,auto& b){return a.Tick<b.Tick;});
			}
			else
			{
				int motion=c.TreeId ? 1 : 0;
				const char* labels[]={"Skeletal clip","Blend Tree"};
				if (InspectorUI::Combo("Motion",&motion,labels,2))
				{
					c.TreeId=motion ? 1 : 0; c.ParameterId=0; c.Keys.clear(); c.Source=AssetHandle(0); changed=true;
				}
				changed|=DrawTypedAuthoringAssetField("Source",motion ? AssetType::AnimatorController : AssetType::SkeletalClip,c.Source);
				field("Source in",c.SourceIn);
				field("Fade in",c.FadeIn);
				field("Fade out",c.FadeOut);
				changed|=InspectorUI::DragFloat("Rate",&c.Rate,0.01f,0.001f,100.f,"%.3f",ImGuiSliderFlags_AlwaysClamp);
				changed|=InspectorUI::Checkbox("Loop",&c.Loop);
				if (!motion) continue;
				if (InspectorUI::BeginCombo("Tree ID",std::to_string(c.TreeId).c_str()))
				{
					AnimatorControllerAsset controller;
					std::string text,error;
					if (ReadAuthoringAssetDocument(AssetManager::Get().ResolvePath(c.Source),text,error) &&
						AnimatorControllerAssetCodec::Decode(text,controller,error))
						for (auto& tree : controller.BlendTrees)
							if (ImGui::Selectable(std::to_string(tree.Id).c_str(),tree.Id==c.TreeId))
							{c.TreeId=tree.Id; c.ParameterId=tree.ParameterXId; changed=true;}
					if (controller.BlendTrees.empty()) ImGui::TextDisabled("Select a Controller with a tree.");
					ImGui::EndCombo();
				}
				ImGui::TextDisabled("Parameter %llu",static_cast<unsigned long long>(c.ParameterId));
				if (c.Keys.size()>1)
				{
					float low=c.Keys.front().Value,high=low;
					for (auto& k : c.Keys) { low=std::min(low,k.Value); high=std::max(high,k.Value); }
					auto pos=ImGui::GetCursorScreenPos();
					float w=ImGui::GetContentRegionAvail().x;
					ImGui::Dummy({w,row*2});
					auto pt=[&](auto k) {return ImVec2(pos.x+w*float(k.Tick)/c.Duration,pos.y+row*2*(high-k.Value)/std::max(0.001f,high-low));};
					for (size_t j=1;j<c.Keys.size();++j) draw->AddLine(pt(c.Keys[j-1]),pt(c.Keys[j]),color(ImGuiCol_PlotHistogram),2);
				}
				int erase=-1;
				for (int i=0;i<int(c.Keys.size());++i)
				{
					ImGui::PushID(i);
					field("Local tick",c.Keys[i].Tick);
					changed|=InspectorUI::DragFloat("Value",&c.Keys[i].Value,0.05f);
					if (ImGui::SmallButton("Remove key")) erase=i;
					ImGui::PopID();
				}
				if (erase>=0) { c.Keys.erase(c.Keys.begin()+erase); changed=true; }
				auto keys=InspectorUI::ListFooter("Keys",true,!c.Keys.empty(),"Add key at cursor","Remove last key");
				if (keys==InspectorUI::ListAction::Add) { c.Keys.push_back({std::clamp<int64_t>(snap(draft.Tick)-c.Start,0,c.Duration),0}); changed=true; }
				if (keys==InspectorUI::ListAction::Remove) { c.Keys.pop_back(); changed=true; }
				if (changed) std::stable_sort(c.Keys.begin(),c.Keys.end(),[](auto a,auto b){return a.Tick<b.Tick;});
			}
		}
		if (changed) std::stable_sort(track.Clips.begin(),track.Clips.end(),[](auto& a,auto& b){return a.Start<b.Start;});
	}
	if (removeTrack)
	{
		for (auto& t : asset.Tracks)
			if (t.Id==removeTrack) std::erase_if(asset.Slots,[&](auto& s){return s.Id==t.SlotId;});
		std::erase_if(asset.Tracks,[&](auto& t){return t.Id==removeTrack;});
		draft.Track=0; changed=true;
	}
	ImGui::EndDisabled();
	if (changed) { draft.Edited=true; draft.Dirty=true; draft.Message.clear(); reset(); }
	if (changed) draft.Valid=asset.Validate(draft.Validation);
	const bool valid=draft.Valid;
	if (!valid) ImGui::TextWrapped("%s",draft.Validation.c_str());
	bool cancel=ImGui::IsKeyPressed(ImGuiKey_Escape);
	if (cancel || (!ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(0)))
	{
		if (draft.Before)
		{
			if (cancel || (!valid && draft.DragMode>0 && draft.DragMode<4))
			{
				asset=std::move(*draft.Before);
				draft.Dirty=draft.WasDirty;
				draft.Valid=asset.Validate(draft.Validation);
			}
			else if (draft.Edited)
			{
				if (draft.Undo.size()>=64) draft.Undo.erase(draft.Undo.begin());
				draft.Undo.push_back(std::move(*draft.Before));
				draft.Redo.clear();
			}
			draft.Before.reset();
		}
		draft.DragMode=0;
	}
	if (m_TimelinePreview && bound && valid)
	{
		auto copy=m_TimelinePreview->FindEntityByUUID(bound.GetUUID());
		if (!copy || !copy.HasComponent<TimelineDirector>()) { reset(); return; }
		auto& rt=copy.GetComponent<TimelineDirector>().Runtime;
		if (!rt.Asset) {rt.Asset=CreateRef<Asset>(asset); rt.Play(); draft.LastPreviewTick=-1;}
		if (draft.LastPreviewTick!=draft.Tick)
		{
			rt.Seek(draft.Tick/Asset::Ticks);
			m_TimelinePreview->SampleCinematicPreview();
			draft.LastPreviewTick=draft.Tick;
		}
		ImGui::TextDisabled("Game preview / frozen targets / signals muted");
		if (!rt.Diagnostic.empty()) ImGui::TextWrapped("%s",rt.Diagnostic.c_str());
	}
	else if (!valid || !bound) reset();
}
