// A layer edits the same two-input node as Pose Graph. Never duplicate motions.
auto& nodes = asset.PoseNodes;
auto findNode = [&](uint64_t id) -> PoseNode* {
	for (auto& n : nodes) if (n.Id == id) return &n;
	return nullptr;
};
auto isLayer = [](const PoseNode& n) {
	return n.Op == PoseOp::LayerMask || n.Op == PoseOp::Additive;
};
PoseNode* output = nullptr;
for (auto& n : nodes) if (n.Op == PoseOp::Output) output = &n;
ImGui::SameLine();
ImGui::BeginDisabled((!nodes.empty() && !output) || nodes.size() > 254);
if (ImGui::Button("+ Layer"))
{
	if (nodes.empty())
	{
		nodes.resize(2);
		nodes[0].Id = 1;
		output = &nodes[1];
		output->Id = 2;
		output->A = 1;
		output->Op = PoseOp::Output;
	}
	uint64_t id = 1;
	while (findNode(id) || findNode(id+1)) ++id;
	PoseNode layer, source;
	layer.Id = editor.Layer = id;
	layer.Name = "Layer " + std::to_string(id);
	layer.Op = PoseOp::LayerMask;
	layer.A = output->A;
	layer.B = source.Id = id+1;
	source.Op = PoseOp::Clip;
	for (const auto& state:asset.States)
		if (state.Name==asset.InitialState)
		{
			if (state.TreeId) { source.Op=PoseOp::BlendTree; source.Tree=state.TreeId; }
			else { source.Clip=state.ClipName; source.Asset=state.ClipHandle; }
			break;
		}
	output->A = id;
	nodes.push_back(std::move(source));
	nodes.push_back(std::move(layer));
	editor.CurveKey = -1;
	AnimatorControllerAssetCodec::UpgradeToV2(asset);
	editor.Dirty = true;
}
ImGui::EndDisabled();
auto* selected = findNode(editor.Layer);
if (!selected || !isLayer(*selected))
{
	selected = nullptr;
	for (auto& n : nodes) if (isLayer(n)) { selected = &n; editor.Layer = n.Id; break; }
	editor.CurveKey = -1;
}
if (!selected)
{
	ImGui::TextWrapped("Base Layer uses the state machine. Add a layer to blend a motion over the base pose.");
	return;
}
if (InspectorUI::BeginCombo("Layer", selected->Name.c_str()))
{
	for (auto& n : nodes) if (isLayer(n))
	{
		ImGui::PushID(std::to_string(n.Id).c_str());
		if (ImGui::Selectable(n.Name.empty() ? "Layer" : n.Name.c_str(), &n == selected))
		{
			selected = &n;
			editor.Layer = n.Id;
			editor.CurveKey = -1;
		}
		ImGui::PopID();
	}
	ImGui::EndCombo();
}
auto& layer = *selected;
auto field = [&](const char* label, std::string& value) {
	char text[512]{};
	std::snprintf(text,sizeof(text),"%s",value.c_str());
	if (InspectorUI::InputText(label,text,sizeof(text))) { value=text; editor.Dirty=true; }
};
auto unit = [&](const char* label, float& value) {
	editor.Dirty |= InspectorUI::DragFloat(label,&value,.005f,0,1,"%.3f",ImGuiSliderFlags_AlwaysClamp);
};
field("Name",layer.Name);
int mode = layer.Op == PoseOp::Additive;
const char* modes[] = {"Override","Additive"};
if (InspectorUI::Combo("Blending",&mode,modes,2))
{
	layer.Op = mode ? PoseOp::Additive : PoseOp::LayerMask;
	editor.Dirty = true;
}
unit("Weight",layer.Weight);
const char* binding="Constant";
for (const auto& param : asset.Parameters)
	if (layer.Parameter && layer.Parameter==param.Id) binding=param.Name.c_str();
if (InspectorUI::BeginCombo("Weight input",binding))
{
	if (ImGui::Selectable("Constant",!layer.Parameter)) { layer.Parameter=0; editor.Dirty=true; }
	for (const auto& param : asset.Parameters)
		if (param.Id && param.Type==AnimatorParameterType::Float &&
			ImGui::Selectable(param.Name.c_str(),param.Id==layer.Parameter))
		{ layer.Parameter=param.Id; editor.Dirty=true; }
	ImGui::EndCombo();
}
auto* source = findNode(layer.B);
if (mode && source && source->Op!=PoseOp::StateMachine)
	editor.Dirty |= InspectorUI::DragFloat("Reference (s)",&layer.ReferenceTime,.01f,-1,3600);
if (source && (source->Op == PoseOp::Clip || source->Op == PoseOp::BlendTree || source->EntryState))
{
	std::string title=source->Op==PoseOp::Clip ? "Clip" : "Blend Tree "+std::to_string(source->Tree);
	if (source->EntryState)
		for (const auto& st:asset.States) if (st.Id==source->EntryState) title="State Machine / "+st.Name;
	if (InspectorUI::BeginCombo("Source",title.c_str()))
	{
		if (ImGui::Selectable("Clip",source->Op == PoseOp::Clip))
		{
			source->Op = PoseOp::Clip;
			source->EntryState=0;
			source->Tree = 0;
			editor.Dirty = true;
		}
		for (auto& tree : asset.BlendTrees)
			if (ImGui::Selectable(("Blend Tree " + std::to_string(tree.Id)).c_str(),source->Tree==tree.Id))
			{
				source->Op = PoseOp::BlendTree;
				source->EntryState=0;
				source->Tree = tree.Id;
				source->Asset = AssetHandle(0);
				source->Clip.clear();
				editor.Dirty = true;
			}
		if (!asset.States.empty()) ImGui::TextDisabled("State Machine / entry");
		for (const auto& state:asset.States)
			if (state.Id && ImGui::Selectable(("Start at "+state.Name).c_str(),source->EntryState==state.Id))
			{
				source->Op=PoseOp::StateMachine;
				source->EntryState=state.Id;
				source->Sync=false;
				source->Tree=0;
				source->Asset=AssetHandle(0);
				source->Clip.clear();
				layer.ReferenceTime=-1;
				editor.Dirty=true;
			}
		ImGui::EndCombo();
	}
	if (source->Op == PoseOp::Clip)
	{
		editor.Dirty |= DrawTypedAuthoringAssetField("Motion",AssetType::SkeletalClip,source->Asset);
		field("Clip name",source->Clip);
		if (!uint64_t(source->Asset) && source->Clip.empty()) ImGui::TextDisabled("Assign a clip before saving.");
	}
	if (!source->EntryState) editor.Dirty |= InspectorUI::Checkbox("Sync base phase",&source->Sync);
	else
	{
		ImGui::TextWrapped("Independent playback. Uses this Controller's transitions and parameters, including Any State.");
		auto selectedActor=m_Shared.SelectionContext;
		if (selectedActor && selectedActor.HasComponent<AnimatorComponent>())
		{
			const auto& rt=selectedActor.ReadComponent<AnimatorComponent>().Runtime;
			if (rt.BoundController==editor.Handle && rt.Graph.Graph)
				for (size_t i=0;i<rt.Layers.size() && i<rt.Graph.Graph->PoseProgram.size();++i)
					if (rt.Graph.Graph->PoseProgram[i].Id==source->Id && rt.Layers[i].Machine)
					{
						const auto& machine=*rt.Layers[i].Machine;
						auto name=std::string(AnimatorCore::CurrentStateName(machine));
						ImGui::Text("Live  %s  %.3f / %.3f s",name.c_str(),machine.Clock.LoopTime,machine.ActiveDuration);
					}
		}
	}
	if (!source->Sync) editor.Dirty |= InspectorUI::DragFloat("Speed",&source->Speed,.01f,0,100);
}
else ImGui::TextDisabled("Edit the source in Pose Graph.");
if (ImGui::CollapsingHeader("Avatar Mask",ImGuiTreeNodeFlags_DefaultOpen))
{
	field("Mask root",layer.Bone);
	ImGui::TextWrapped("Empty root includes the full rig. Children inherit the nearest bone weight. Use 0 to exclude.");
	auto& mask = layer.AvatarMask;
	if (source && uint64_t(source->Asset) && mask.size()<512 && InspectorUI::BeginCombo("Add from rig","Choose bone"))
	{
		AssetHandle model(0);
		std::string clip;
		auto& manager=AssetManager::Get();
		auto rig=manager.ResolveRigChild(source->Asset,AssetType::SkeletalClip,model,clip)
			? manager.LoadSharedSkeleton(model) : nullptr;
		if (!rig) ImGui::TextDisabled("No skeleton for this clip");
		else for (size_t bone=0;bone<rig->Bones.size();++bone)
		{
			std::string path=rig->Bones[bone].Name;
			int parent=rig->Bones[bone].Parent;
			for (size_t depth=0;size_t(parent)<rig->Bones.size() && depth<rig->Bones.size();++depth)
			{
				path=rig->Bones[parent].Name+"/"+path;
				parent=rig->Bones[parent].Parent;
			}
			const bool used=std::any_of(mask.begin(),mask.end(),[&](const auto& row){return row.Bone==path;});
			if (ImGui::Selectable(path.c_str(),used) && !used)
			{
				mask.push_back({path,1.f});
				editor.Dirty=true;
			}
		}
		ImGui::EndCombo();
	}
	for (int i=0; i<int(mask.size()); ++i)
	{
		ImGui::PushID(i);
		field("Bone path",mask[i].Bone);
		unit("Influence",mask[i].Weight);
		if (ImGui::SmallButton("Remove Bone")) { mask.erase(mask.begin()+i--); editor.Dirty=true; }
		ImGui::PopID();
	}
	if (mask.size()<512 && ImGui::Button("+ Bone")) { mask.emplace_back(); editor.Dirty=true; }
}
if (ImGui::CollapsingHeader("Weight Curve",ImGuiTreeNodeFlags_DefaultOpen))
{
	ImGui::TextWrapped("Base phase 0 - 1. Double-click to add a key. Drag to move. Empty curve keeps full weight.");
	editor.Dirty |= DrawWeightCurve(layer.WeightCurve,editor.CurveKey);
}
ImGui::Separator();
// Reorder only an unbranched chain. Rewiring arbitrary fan-out would
// silently change other graph branches.
auto consumer = [&](uint64_t id) -> PoseNode* {
	PoseNode* result=nullptr;
	for (auto& node:nodes)
	{
		if (node.B==id) return nullptr;
		if (node.A!=id) continue;
		if (result) return nullptr;
		result=&node;
	}
	return result;
};
auto swapLayers = [&](PoseNode& lower,PoseNode& upper) {
	auto* next=consumer(upper.Id);
	if (!next || consumer(lower.Id)!=&upper) return;
	next->A=lower.Id;
	upper.A=lower.A;
	lower.A=upper.Id;
	// Match the sidebar to evaluation order without invalidating pointers.
	std::swap(lower,upper);
	editor.Dirty=true;
};
auto* below=findNode(layer.A);
auto* above=consumer(layer.Id);
ImGui::BeginDisabled(!below || !isLayer(*below) || !above || consumer(layer.A)!=&layer);
if (ImGui::Button("Blend Earlier") && below)
{
	swapLayers(*below,layer);
	ImGui::EndDisabled();
	return;
}
ImGui::EndDisabled();
ImGui::SameLine();
ImGui::BeginDisabled(!above || !isLayer(*above) || !consumer(above->Id));
if (ImGui::Button("Blend Later") && above)
{
	swapLayers(layer,*above);
	ImGui::EndDisabled();
	return;
}
ImGui::EndDisabled();
const bool simple = source && (source->Op==PoseOp::Clip || source->Op==PoseOp::BlendTree || source->EntryState);
ImGui::BeginDisabled(!simple);
if (ImGui::Button("Remove Layer"))
{
	auto id=layer.Id, base=layer.A, motion=layer.B;
	for (auto& n : nodes)
	{
		if (n.A==id) n.A=base;
		if (n.B==id) n.B=base;
	}
	std::erase_if(nodes,[&](const auto& n){return n.Id==id;});
	if (std::none_of(nodes.begin(),nodes.end(),[&](const auto& n){return n.A==motion || n.B==motion;}))
		std::erase_if(nodes,[&](const auto& n){return n.Id==motion;});
	editor.Layer=0;
	editor.CurveKey=-1;
	editor.Dirty=true;
	AnimatorControllerAssetCodec::UpgradeToV2(asset);
}
ImGui::EndDisabled();
