// Shared authoring panel context, included after CinematicEditors.inl.
void SceneAuthoringEditorsPanel::DrawMontage(bool& open,bool edit)
{
	if (!edit || m_MontageSource.lock()!=m_Shared.Context) m_MontagePreview.reset();
	bool began=open;
	if (open) PrepareEditorToolWindow(ImVec2(860,580),ImVec2(280,280));
	if (open && BeginEditorWindow("Montage",&open) && open) DrawMontageContent(edit);
	else
	{
		m_MontagePreview.reset();
		if (m_MontageHandle) m_Montages[m_MontageHandle].Playing=false;
	}
	if (began) ImGui::End();
}

void SceneAuthoringEditorsPanel::DrawMontageContent(bool edit)
{
	using M=AnimationMontage;
	auto& am=AssetManager::Get();
	AssetHandle handle(m_MontageHandle);
	if (DrawTypedAuthoringAssetField("Montage asset",AssetType::AnimationMontage,handle))
	{
		if (uint64_t(handle)) OpenAuthoringAsset(handle,AssetType::AnimationMontage);
		else { m_MontageHandle=0; m_MontagePreview.reset(); }
		return;
	}
	if (!m_MontageHandle) { ImGui::TextWrapped("Open a montage or create one from a skeletal clip in Project."); return; }
	auto& d=m_Montages[m_MontageHandle];
	auto& a=d.Asset;
	auto path=am.ResolvePath(handle);
	bool writable=edit && WritableCinematicAsset(path);
	auto reset=[&] { m_MontagePreview.reset(); d.Playing=false; };
	if (!d.Loaded) { ImGui::TextWrapped("%s",d.Message.c_str()); return; }
	if (d.Validate || d.Revision!=am.GetImportRevision())
	{
		d.Validate=false; d.Revision=am.GetImportRevision();
		d.Map={};
		if (d.Map.Compile(a,d.Error))
		{
			AssetHandle owner(0);
			std::vector<int> clips;
			CheckMontageClips(a,owner,clips,d.Error);
		}
	}
	const bool valid=d.Error.empty();
	ImGui::BeginDisabled(!writable || !valid || !d.Dirty);
	if (DocumentCommands::Button("Apply"))
	{
		std::string previous,document,error;
		if (!ReadAuthoringAssetDocument(path,previous,error) || previous!=d.Baseline)
			d.Message="External change detected. Revert to reload.";
		else if (!a.Encode(document,error) ||
			!AuthoringRecovery::KeepPrevious(AssetManager::Get().GetRegistry(),handle,previous,error) ||
			!FileSystem::WriteFileAtomically(path,document,error)) d.Message=error;
		else
		{
			d.Baseline=document; d.Dirty=false;
			d.Message=uint64_t(am.ImportAsset(path)) && am.Refresh() ? "Saved" : "Saved, but import failed";
		}
	}
	ImGui::EndDisabled();
	auto same=[&](float width) {
		if (ImGui::GetWindowContentRegionMax().x-ImGui::GetItemRectMax().x+ImGui::GetWindowPos().x>width*ImGui::GetFontSize())
			ImGui::SameLine();
	};
	same(5);
	if (ImGui::Button("Revert")) { reset(); d.Dirty=false; OpenAuthoringAsset(handle,AssetType::AnimationMontage); return; }
	auto history=[&](const char* label,auto& src,auto& dest) {
		same(4);
		ImGui::BeginDisabled(!writable || src.empty());
		bool clicked=DocumentCommands::HistoryButton(label,&src==&d.Redo);
		ImGui::EndDisabled();
		if (clicked)
		{
			dest.push_back(std::move(a)); a=std::move(src.back()); src.pop_back();
			d.Committed=a; d.Dirty=d.Validate=true; d.Editing=false; d.Message.clear(); reset();
		}
		return clicked;
	};
	if (history("Undo",d.Undo,d.Redo) || history("Redo",d.Redo,d.Undo)) return;
	if (!writable) ImGui::TextWrapped("Read only. Edit a project asset outside Play mode.");
	if (!valid) ImGui::TextWrapped("%s",d.Error.c_str());
	if (!d.Message.empty()) ImGui::TextWrapped("%s",d.Message.c_str());
	if (d.Dirty) ImGui::TextDisabled("Unsaved changes");

	auto& scene=m_Shared.Context;
	auto match=[](Entity actor) {return actor && actor.HasComponent<AnimatorComponent>() &&
		actor.HasComponent<SkinnedMeshComponent>() &&
		actor.ReadComponent<AnimatorComponent>().BindingKind==AnimatorTargetKind::Skeletal;};
	Entity actor=scene && d.Actor ? scene->FindEntityByUUID(UUID(d.Actor)) : Entity{};
	if (!match(actor))
	{
		actor={}; reset();
		if (match(m_Shared.SelectionContext)) { actor=m_Shared.SelectionContext; d.Actor=actor.GetUUID(); }
	}
	if (InspectorUI::BeginCombo("Preview actor",actor ? actor.GetName().c_str() : "Select skeletal Animator"))
	{
		if (scene) for (auto id:scene->GetEntityOrder())
		{
			auto candidate=scene->FindEntityByUUID(id);
			if (match(candidate) && ImGui::Selectable((candidate.GetName()+"##"+std::to_string(uint64_t(id))).c_str(),actor==candidate))
			{ d.Actor=id; actor=candidate; reset(); }
		}
		ImGui::EndCombo();
	}
	int64_t duration=d.Map.Ends.empty() ? M::Ticks : d.Map.Ends.back();
	auto seek=[&](int64_t t) {
		d.Cursor=std::clamp<int64_t>(t,0,duration-1);
		d.Playing=false;
	};
	ImGui::BeginDisabled(!edit || !actor || !valid);
	bool start=ImGui::Button(m_MontagePreview ? "Close preview" : "Preview");
	if (start && m_MontagePreview) { reset(); start=false; }
	same(5);
	bool toggle=ImGui::Button(d.Playing ? "Pause" : "Play");
	if (toggle) d.Playing=!d.Playing;
	same(4);
	if (ImGui::Button("Step")) seek(d.Cursor+M::Ticks/30);
	ImGui::EndDisabled();
	same(8);
	ImGui::Text("%.3f s",double(d.Cursor)/M::Ticks);
	InspectorUI::Checkbox("Snap 30 fps",&d.Snap);

	// All tracks use one time transform. Clipping and zoom never modify source data.
	const float row=ImGui::GetFrameHeight(), width=std::max(1.f,ImGui::GetContentRegionAvail().x);
	auto origin=ImGui::GetCursorScreenPos();
	ImGui::InvisibleButton("##MontageTracks",ImVec2(width,5*row));
	auto& io=ImGui::GetIO();
	float mouse=io.MousePos.x-origin.x;
	if (ImGui::IsItemHovered())
	{
		if (io.MouseWheel!=0)
		{
			float old=d.Zoom;
			d.Zoom=std::clamp(d.Zoom*std::pow(1.2f,io.MouseWheel),1.f,64.f);
			d.Pan=(mouse+d.Pan)*d.Zoom/old-mouse;
		}
		if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) d.Pan-=io.MouseDelta.x;
	}
	d.Pan=std::clamp(d.Pan,0.f,width*(d.Zoom-1));
	const double scale=width*d.Zoom/duration;
	auto x=[&](int64_t t){return origin.x+float(t*scale)-d.Pan;};
	auto snap=[&](int64_t t){ return d.Snap ? int64_t(std::llround(t/2000.)*2000) : t; };
	auto under=std::clamp<int64_t>(snap(std::llround((mouse+d.Pan)/scale)),0,duration-1);
	auto* draw=ImGui::GetWindowDrawList();
	draw->PushClipRect(origin,{origin.x+width,origin.y+5*row},true);
	draw->AddRectFilled(origin,{origin.x+width,origin.y+5*row},ImGui::GetColorU32(ImGuiCol_FrameBg));
	for (int i=0;i<=10;++i)
	{
		float at=origin.x+i*width/10;
		draw->AddLine({at,origin.y},{at,origin.y+5*row},ImGui::GetColorU32(ImGuiCol_Border));
		if (i%std::max(1,int(std::ceil(50*ImGui::GetFontSize()/width)))==0)
		{
			char label[32]; std::snprintf(label,sizeof(label),"%.2f",(at-origin.x+d.Pan)/scale/M::Ticks);
			draw->AddText({at+2,origin.y+2},ImGui::GetColorU32(ImGuiCol_TextDisabled),label);
		}
	}
	bool clicked=ImGui::IsItemClicked(),selected=false,changed=false;
	auto block=[&](int track,uint64_t id,int64_t begin,int64_t end,const std::string& name,float next=0) {
		float at=x(begin),left=track==3 ? at-row*.24f : at;
		float right=std::max(left+row*.48f,x(end));
		if (right<=origin.x || left>=origin.x+width) return;
		float y=origin.y+row*track;
		ImVec2 lo(left,y+1),hi(right-1,y+row-1);
		if (ImGui::IsItemHovered() && ImGui::IsMouseHoveringRect(lo,hi))
		{
			ImGui::SetTooltip("%s   %.3f s",name.c_str(),double(begin)/M::Ticks);
			if (clicked) { d.Track=track; d.Selection=id; d.DragTick=begin; selected=true; }
		}
		bool active=d.Track==track && d.Selection==id;
		const auto accent=ImGui::GetColorU32(active ? ImGuiCol_Text : ImGuiCol_CheckMark);
		if (track!=3)
			draw->AddRectFilled(lo,hi,ImGui::GetColorU32(active ? ImGuiCol_HeaderActive :
				track==1 ? ImGuiCol_Header : ImGuiCol_Button));
		if (track==3)
		{
			float r=row*.19f,mid=y+row*.5f;
			draw->AddQuadFilled({at,mid-r},{at+r,mid},{at,mid+r},{at-r,mid},accent);
		}
		if (track==4)
			draw->AddLine({at,hi.y-1},{x(end),hi.y-1},accent,2);
		float label=std::max(origin.x,track==3 ? right : left)+3;
		float limit=track>=3 ? next : hi.x;
		if (label+ImGui::CalcTextSize(name.c_str()).x<=limit)
			draw->AddText({label,y+(row-ImGui::GetFontSize())*.5f},ImGui::GetColorU32(ImGuiCol_Text),name.c_str());
	};
	for (size_t i=0;i<a.Sections.size();++i)
	{
		auto& s=a.Sections[i];
		block(1,s.Id,s.Start,i+1==a.Sections.size()?duration:a.Sections[i+1].Start,s.Name);
	}
	for (size_t i=0;i<a.Segments.size();++i)
	{
		auto& s=a.Segments[i];
		auto child=am.GetRegistry().GetSubAsset(s.Clip);
		auto t=[&](size_t j){return d.Map.Ends.empty()?int64_t(j*duration/a.Segments.size()):(j ? d.Map.Ends[j-1] : 0);};
		block(2,s.Id,t(i),t(i+1),child ? child->Name : "Missing");
	}
	std::vector<std::pair<int64_t,size_t>> notifications;
	for (size_t i=0;i<a.Notifies.size();++i)
	{
		auto& n=a.Notifies[i];
		auto sec=std::find_if(a.Sections.begin(),a.Sections.end(),[&](auto& s){return s.Id==n.SectionId;});
		if (sec==a.Sections.end()) continue;
		notifications.emplace_back(sec->Start+n.Offset,i);
	}
	std::sort(notifications.begin(),notifications.end());
	float nextPoint=origin.x+width,nextWindow=nextPoint;
	for (auto it=notifications.rbegin();it!=notifications.rend();++it)
	{
		auto& n=a.Notifies[it->second];
		auto t=it->first;
		float& next=n.Duration ? nextWindow : nextPoint;
		block(n.Duration ? 4 : 3,n.Id,t,t+n.Duration,n.Key,next);
		next=x(t)-(n.Duration ? 1.f : row*.24f);
	}
	if (clicked && !selected) { d.Track=0; d.Selection=0; seek(under); }
	if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0))
	{
		if (!d.Track) seek(under);
		else if (writable)
		{
			auto t=std::clamp<int64_t>(snap(d.DragTick+std::llround(ImGui::GetMouseDragDelta().x/scale)),0,duration-1);
			for (size_t i=0;i<a.Sections.size();++i)
			{
				auto& s=a.Sections[i];
				if (d.Track==1 && i && d.Selection==s.Id && t>a.Sections[i-1].Start &&
					(i+1==a.Sections.size() || t<a.Sections[i+1].Start)) { s.Start=t; changed=true; }
				if (d.Track>=3) for (auto& n:a.Notifies)
					if (n.SectionId==s.Id && n.Id==d.Selection)
					{ n.Offset=std::max<int64_t>(0,t-s.Start); changed=true; }
			}
		}
	}
	draw->AddLine({x(d.Cursor),origin.y},{x(d.Cursor),origin.y+5*row},ImGui::GetColorU32(ImGuiCol_Text),2);
	draw->PopClipRect();

	if ((start || toggle) && !m_MontagePreview && actor && valid)
	{
		// Both editors share the Game viewport. Stop the other preview, keep its draft and cursor.
		m_PreviewPlaying=false;
		m_TimelinePreview.reset();
		m_MontagePreview=Scene::Copy(scene);
		m_MontageSource=scene;
	}
	if (m_MontagePreview)
	{
		Entity copy=m_MontagePreview->FindEntityByUUID(UUID(d.Actor));
		if (!match(copy)) reset();
		else
		{
			auto& animator=copy.GetComponent<AnimatorComponent>();
			auto& rt=animator.Runtime;
			if (!rt.Montage || !rt.Montage->Instance)
			{
				if (!PlayMontage(animator,copy.ReadComponent<SkinnedMeshComponent>(),AssetHandle(0),"",0,1,&a))
				{ d.Message=rt.Montage->Diagnostic; reset(); }
			}
			if (m_MontagePreview)
			{
				auto& m=*rt.Montage;
				if (d.Playing)
				{
					if (toggle && d.Cursor==0 && m.Section().Id!=a.Entry)
						m.Jump(m.Instance,a.Sections[d.Map.ById.at(a.Entry)].Name);
					m.Advance(io.DeltaTime);
					if (!m.Instance) { d.Playing=false; d.Cursor=0; }
					else d.Cursor=m.Section().Start+m.Time;
				}
				else
				{
					size_t i=0;
					while (i+1<a.Sections.size() && a.Sections[i+1].Start<=d.Cursor) ++i;
					m.Index=i; m.Time=std::max<int64_t>(0,d.Cursor-a.Sections[i].Start); m.Age=a.BlendIn;
				}
				++rt.PoseRevision;
				m_MontagePreview->SamplePreviewPose();
			}
		}
	}
	DrawMontageProperties(d,writable,changed);
	if (changed)
	{
		d.Message.clear(); d.Validate=d.Dirty=d.Editing=true; reset();
	}
	if (d.Editing && ImGui::IsKeyPressed(ImGuiKey_Escape))
	{
		a=d.Committed; d.Editing=false; d.Validate=true; reset();
	}
	else if (d.Editing && !ImGui::IsAnyItemActive())
	{
		if (d.Undo.size()>=64) d.Undo.erase(d.Undo.begin());
		d.Undo.push_back(std::move(d.Committed)); d.Committed=a; d.Redo.clear(); d.Editing=false;
	}
}

void SceneAuthoringEditorsPanel::DrawMontageProperties(MontageDraft& d,bool writable,bool& changed)
{
	using M=AnimationMontage;
	auto& a=d.Asset;
	auto& am=AssetManager::Get();
	ImGui::BeginDisabled(!writable);
	auto ticks=[&](const char* name,int64_t& tick) {
		double seconds=double(tick)/M::Ticks;
		if (InspectorUI::InputScalar(name,ImGuiDataType_Double,&seconds,nullptr,nullptr,"%.5f") && std::isfinite(seconds))
		{
			tick=std::llround(std::clamp(seconds,0.,86400.)*M::Ticks);
			changed=true;
		}
	};
	auto section=[&](const char* name,uint64_t& id,bool allowEnd=false) {
		const char* label=id ? "Missing" : "End";
		for (auto& s:a.Sections) if (s.Id==id) label=s.Name.c_str();
		if (!InspectorUI::BeginCombo(name,label)) return;
		if (allowEnd && ImGui::Selectable("End",!id)) {id=0;changed=true;}
		for (auto& s:a.Sections)
			if (ImGui::Selectable((s.Name+"##"+std::to_string(s.Id)).c_str(),id==s.Id)) {id=s.Id;changed=true;}
		ImGui::EndCombo();
	};
	if (ImGui::TreeNodeEx("Playback",ImGuiTreeNodeFlags_DefaultOpen))
	{
		changed|=EditCinematicText("Slot key",a.SlotKey);
		section("Entry",a.Entry);
		ticks("Blend in (s)",a.BlendIn);
		ticks("Blend out (s)",a.BlendOut);
		ImGui::TreePop();
	}
	auto newId=[] {return uint64_t(UUID());};
	auto add=[&](int track,const char* title) {
		if (!ImGui::Button(title)) return;
		size_t i=0;
		while (i+1<a.Sections.size() && a.Sections[i+1].Start<=d.Cursor) ++i;
		auto& s=a.Sections[i];
		uint64_t id=newId();
		if (track==1)
		{
			if (s.Start==d.Cursor) { d.Message="Move the cursor away from an existing section."; return; }
			auto next=s.Next;
			s.Next=id;
			a.Sections.insert(a.Sections.begin()+i+1,{id,"Section "+std::to_string(a.Sections.size()+1),d.Cursor,next});
			for (auto& n:a.Notifies)
				if (n.SectionId==a.Sections[i].Id && n.Offset+a.Sections[i].Start>=d.Cursor)
				{ n.SectionId=id; n.Offset-=d.Cursor-a.Sections[i].Start; }
		}
		else if (track==2)
		{
			auto clip=a.Segments.back(); clip.Id=id;
			a.Segments.push_back(clip);
		}
		else
		{
			int64_t end=i+1<a.Sections.size()?a.Sections[i+1].Start:d.Map.Ends.empty()?d.Cursor+6000:d.Map.Ends.back();
			a.Notifies.push_back({id,s.Id,track==3 ? "Notify" : "Window",std::max<int64_t>(0,d.Cursor-s.Start),
				track==3 ? 0 : std::clamp<int64_t>(end-d.Cursor,1,6000)});
		}
		d.Track=track; d.Selection=id; changed=true;
	};
	add(1,"+ Section"); ImGui::SameLine(); add(2,"+ Clip");
	if (ImGui::GetContentRegionAvail().x>ImGui::GetFontSize()*22) ImGui::SameLine();
	add(3,"+ Point"); ImGui::SameLine(); add(4,"+ Window");
	ImGui::Separator();
	auto choose=[&](const char* title,auto& list,int track,auto getName) {
		std::string label="Select...";
		if (track==d.Track || (track==3 && d.Track==4))
			for (auto& item:list) if (item.Id==d.Selection) label=getName(item);
		if (!InspectorUI::BeginCombo(title,label.c_str())) return;
		for (auto& item:list)
			if (ImGui::Selectable((getName(item)+"##"+std::to_string(item.Id)).c_str(),(d.Track==track || (track==3 && d.Track==4)) && d.Selection==item.Id))
			{d.Selection=item.Id; d.Track=track;}
		ImGui::EndCombo();
	};
	choose("Sections",a.Sections,1,[](auto& item){return item.Name;});
	choose("Clips",a.Segments,2,[&](auto& item){
		auto child=am.GetRegistry().GetSubAsset(item.Clip);
		return child ? child->Name : std::string("Missing");
	});
	choose("Notifies",a.Notifies,3,[](auto& item){return item.Key;});
	ImGui::PushID(std::to_string(d.Selection).c_str());
	if (d.Track==1)
	{
		for (size_t i=0;i<a.Sections.size();++i)
		{
			auto& s=a.Sections[i];
			if (s.Id!=d.Selection) continue;
			changed|=EditCinematicText("Section name",s.Name);
			if (i) ticks("Start (s)",s.Start);
			section("Next",s.Next,true);
			if (s.Next==s.Id) ImGui::TextDisabled("Loop until redirected");
			bool referenced=!i || a.Entry==s.Id;
			for (auto& other:a.Sections) if (other.Id!=s.Id && other.Next==s.Id) referenced=true;
			for (auto& n:a.Notifies) if (n.SectionId==s.Id) referenced=true;
			ImGui::BeginDisabled(referenced);
			if (ImGui::Button("Remove section")) {a.Sections.erase(a.Sections.begin()+i);changed=true;d.Selection=0;}
			ImGui::EndDisabled();
			if (referenced) ImGui::TextWrapped(i ? "Change the entry, next links or assigned notifications before removal." : "The first section starts at zero.");
			break;
		}
	}
	else if (d.Track==2)
	{
		for (size_t i=0;i<a.Segments.size();++i)
		{
			auto& s=a.Segments[i];
			if (s.Id!=d.Selection) continue;
			if (DrawTypedAuthoringAssetField("Source",AssetType::SkeletalClip,s.Clip))
			{
				AssetHandle owner(0); std::string name;
				if (am.ResolveRigChild(s.Clip,AssetType::SkeletalClip,owner,name))
				{
					auto rig=am.LoadSharedSkeleton(owner);
					int index=rig ? rig->FindClip(name) : -1;
					if (index>=0) {s.In=0;s.Out=std::llround(double(rig->Clips[index].Duration)*M::Ticks);}
				}
				changed=true;
			}
			ticks("Source in (s)",s.In); ticks("Source out (s)",s.Out);
			changed|=InspectorUI::InputScalar("Rate",ImGuiDataType_Double,&s.Rate);
			if (i && ImGui::Button("Earlier")) {std::swap(a.Segments[i-1],s);changed=true;}
			if (i+1<a.Segments.size() && ImGui::Button("Later")) {std::swap(a.Segments[i+1],s);changed=true;}
			if (a.Segments.size()>1 && ImGui::Button("Remove clip"))
			{a.Segments.erase(a.Segments.begin()+i);changed=true;d.Selection=0;}
			break;
		}
	}
	else if (d.Track>=3)
	{
		for (size_t i=0;i<a.Notifies.size();++i)
		{
			auto& n=a.Notifies[i];
			if (n.Id!=d.Selection) continue;
			changed|=EditCinematicText("Event key",n.Key);
			section("Section",n.SectionId);
			ticks("Offset (s)",n.Offset); ticks("Duration (s)",n.Duration);
			d.Track=n.Duration ? 4 : 3;
			if (ImGui::Button("Remove notification"))
			{a.Notifies.erase(a.Notifies.begin()+i);changed=true;d.Selection=0;}
			break;
		}
	}
	ImGui::PopID();
	ImGui::EndDisabled();
}
