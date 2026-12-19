// Included in the controller draft. Node layout belongs to the editor session.
auto& nodes = asset.PoseNodes;
auto& view = editor.PoseView;
static const char* names[] = {"State Machine","Clip","Blend Tree","Blend","Layer Mask",
	"Additive","One Shot","Aim IK","Two Bone IK","Foot Placement","Output","Montage Slot"};
auto label = [&](const PoseNode& n) {
	return std::to_string(n.Id) + " " + (n.Name.empty() ? names[int(n.Op)] : n.Name);
};
auto nextId = [&] {
	uint64_t id = 1;
	for (auto& n : nodes) id = std::max(id, n.Id + 1);
	return id;
};
if (nodes.empty())
{
	ImGui::TextWrapped("The state machine supplies the base pose. Create a graph to layer clips and solve IK.");
	if (ImGui::Button("Create Pose Graph"))
	{
		nodes.resize(2);
		nodes[0].Id = 1;
		nodes[1].Id = 2; nodes[1].Op = PoseOp::Output; nodes[1].A = 1;
		AnimatorControllerAssetCodec::UpgradeToV2(asset);
		editor.Dirty = true;
		view.SelectedState = label(nodes[0]);
	}
	return;
}
auto output = std::find_if(nodes.begin(),nodes.end(),[](auto& n){return n.Op==PoseOp::Output;});
if (output == nodes.end()) { ImGui::TextWrapped("Missing output"); return; }
ImGui::SameLine();
if (ImGui::Button("Add Node")) ImGui::OpenPopup("PoseOps");
if (ImGui::BeginPopup("PoseOps"))
{
	for (int i=1; i<=int(PoseOp::Slot); ++i)
	{
		if (i==int(PoseOp::Output) || !ImGui::MenuItem(names[i])) continue;
		PoseNode n;
		n.Id = nextId();
		n.Op = PoseOp(i);
		if (PoseInputs(n.Op)>0)
		{
			n.A = output->A;
			output->A = n.Id;
			if (PoseInputs(n.Op)==2)
			{
				PoseNode clip;
				clip.Id = n.B = n.Id+1;
				clip.Op = PoseOp::Clip;
				nodes.push_back(clip);
			}
			else if (n.Op==PoseOp::Slot) n.SlotKey="FullBody";
			else n.Weight = 0;
		}
		view.SelectedState = label(n);
		nodes.push_back(n);
		editor.Dirty = true;
		break;
	}
	ImGui::EndPopup();
}
std::vector<std::string> titles;
std::vector<AnimatorGraphEdge> links;
auto title = [&](uint64_t id) {
	for (const auto& n : nodes) if (n.Id == id) return label(n);
	return std::string("Unbound");
};
for (const auto& n : nodes)
{
	titles.push_back(label(n));
	for (auto input : {n.A,n.B}) if (input) links.push_back({title(input),label(n),false});
}
DrawAnimatorGraphView(view,titles,links,titles.front());
std::string problem;
if (editor.Dirty) AnimatorControllerAssetCodec::UpgradeToV2(asset);
if (!AnimatorControllerAssetCodec::Validate(asset,problem)) ImGui::TextWrapped("%s",problem.c_str());
for (auto& n : nodes)
{
	if (view.SelectedState != label(n)) continue;
	ImGui::PushID(std::to_string(n.Id).c_str());
	ImGui::TextDisabled("%s",names[int(n.Op)]);
	auto field = [&](const char* key, std::string& value) {
		char buf[512]{};
		std::snprintf(buf,sizeof(buf),"%s",value.c_str());
		if (InspectorUI::InputText(key,buf,sizeof(buf)))
		{
			value = buf;
			view.SelectedState = label(n);
			editor.Dirty = true;
		}
	};
	field("Name", n.Name);
	auto input = [&](const char* key,uint64_t& id) {
		if (!InspectorUI::BeginCombo(key,title(id).c_str())) return;
		for (auto& src : nodes)
			if (src.Id!=n.Id && src.Op!=PoseOp::Output && ImGui::Selectable(label(src).c_str(),src.Id==id))
			{ id=src.Id; editor.Dirty=true; }
		ImGui::EndCombo();
	};
	if (PoseInputs(n.Op)>0) input("Input pose",n.A);
	if (PoseInputs(n.Op)==2) input("Layer pose",n.B);
	if (n.Op==PoseOp::Clip)
	{
		editor.Dirty |= DrawTypedAuthoringAssetField("Motion",AssetType::SkeletalClip,n.Asset);
		field("Clip name",n.Clip);
	}
	if (n.Op==PoseOp::BlendTree && InspectorUI::BeginCombo("Tree",std::to_string(n.Tree).c_str()))
	{
		for (auto& tree : asset.BlendTrees)
			if (ImGui::Selectable(std::to_string(tree.Id).c_str(),tree.Id==n.Tree))
			{ n.Tree=tree.Id; editor.Dirty=true; }
		ImGui::EndCombo();
	}
	if (n.Op==PoseOp::Clip || n.Op==PoseOp::BlendTree)
		editor.Dirty |= InspectorUI::Checkbox("Sync base phase",&n.Sync);
	if (((n.Op==PoseOp::Clip || n.Op==PoseOp::BlendTree) && !n.Sync) || n.Op==PoseOp::OneShot)
		editor.Dirty |= InspectorUI::DragFloat("Speed",&n.Speed,.01f,0,100);
	if (n.Op>=PoseOp::Blend && n.Op<PoseOp::Output)
	{
		editor.Dirty |= InspectorUI::DragFloat("Weight",&n.Weight,.005f,0,1,"%.3f",ImGuiSliderFlags_AlwaysClamp);
		const char* name="Constant";
		for (auto& p : asset.Parameters) if (n.Parameter && p.Id==n.Parameter) name=p.Name.c_str();
		if (InspectorUI::BeginCombo(n.Op==PoseOp::OneShot?"Trigger":"Weight input",name))
		{
			if (ImGui::Selectable("Constant",!n.Parameter)) { n.Parameter=0; editor.Dirty=true; }
			for (auto& p : asset.Parameters)
				if (p.Type==(n.Op==PoseOp::OneShot?AnimatorParameterType::Bool:AnimatorParameterType::Float)
					&& ImGui::Selectable(p.Name.c_str(),p.Id==n.Parameter))
				{ n.Parameter=p.Id; editor.Dirty=true; }
			ImGui::EndCombo();
		}
	}
	if (n.Op==PoseOp::Slot) field("Slot key",n.SlotKey);
	if (n.Op==PoseOp::LayerMask || n.Op==PoseOp::Additive || n.Op==PoseOp::Slot) field("Mask root",n.Bone);
	if (n.Op==PoseOp::Additive)
		editor.Dirty |= InspectorUI::DragFloat("Reference (s)",&n.ReferenceTime,.01f,-1,3600);
	if (n.Op>=PoseOp::AimIK && n.Op<=PoseOp::FootPlacement)
	{
		field("Root bone",n.Bone);
		if (n.Op!=PoseOp::FootPlacement)
		{
			editor.Dirty |= InspectorUI::InputScalar("Target ID",ImGuiDataType_U64,&n.Target);
			if (!n.Target) editor.Dirty |= InspectorUI::DragFloat3("World point",&n.Point.x,.01f);
		}
		if (n.Op==PoseOp::AimIK)
		{
			editor.Dirty |= InspectorUI::DragFloat3("Local axis",&n.Axis.x,.01f);
			editor.Dirty |= InspectorUI::DragFloat("Yaw (rad)",&n.Yaw,.01f,0,3.14159f);
			editor.Dirty |= InspectorUI::DragFloat("Pitch (rad)",&n.Pitch,.01f,0,1.5708f);
		}
		else
		{
			field("Middle",n.Middle); field("Tip",n.Tip);
			editor.Dirty |= InspectorUI::DragFloat3("Local pole",&n.Pole.x,.01f);
			if (n.Op==PoseOp::FootPlacement) editor.Dirty |= InspectorUI::DragFloat("Sole height",&n.Sole,.005f,0,1);
		}
	}
	if (n.Op!=PoseOp::Output && n.Op!=PoseOp::StateMachine && ImGui::SmallButton("Remove Node"))
	{
		auto id=n.Id, replace=n.A;
		for (auto& dst : nodes)
		{
			if (dst.A==id) dst.A=replace;
			if (dst.B==id) dst.B=replace;
		}
		std::erase_if(nodes,[&](auto& item){return item.Id==id;});
		editor.Dirty=true;
		view.SelectedState.clear();
	}
	ImGui::PopID();
	break;
}
