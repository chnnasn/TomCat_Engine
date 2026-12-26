#include "panels/InputActionsPanel.h"
#include "../DocumentCommands.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Editor/EditorControls.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include <fstream>
#include <algorithm>

namespace TomCat {
namespace {
	std::optional<std::string> Read(const std::filesystem::path& path)
	{
		std::ifstream file(path, std::ios::binary);
		if (!file) return {};
		return std::string(std::istreambuf_iterator<char>(file), {});
	}
	bool Text(const char* label, std::string& value)
	{
		char buffer[256]{};
		std::copy_n(value.data(), std::min(value.size(), sizeof(buffer)-1), buffer);
		if (!EditorUI::InputText(label, buffer, sizeof(buffer))) return false;
		value = buffer;
		return true;
	}
}

bool InputActionsPanel::Capturing() const
{
	auto state = m_Session.GetState();
	return state == RebindSessionState::WaitingForRelease || state == RebindSessionState::Listening
		|| state == RebindSessionState::ConflictPending;
}

void InputActionsPanel::SetProjectRoot(const std::filesystem::path& root)
{
	if (m_Root == root) return;
	Cancel();
	m_Root = root;
	m_Documents.clear();
	m_Active = 0;
}

void InputActionsPanel::Open(const std::filesystem::path& path, uint64_t handle)
{
	Cancel();
	if (path.empty() || m_Root.empty()) return;
	auto [it, added] = m_Documents.try_emplace(handle);
	auto& doc = it->second;
	doc.Path = path;
	doc.OverridePath = m_Root / "Library" / "InputPreview" / (std::to_string(handle) + ".yaml");
	m_Active = handle;
	if (added) Load(doc);
}

void InputActionsPanel::Load(Document& doc)
{
	Cancel();
	doc.Status.clear();
	doc.Project = {};
	doc.Player = {};
	doc.Overrides = {};
	doc.Preview = false;
	doc.Project.Baseline = Read(doc.Path);
	doc.Player.Baseline = Read(doc.OverridePath);
	if (doc.Project.Baseline)
		doc.Project.Blocked = !doc.Project.Asset.DeserializeFromYaml(*doc.Project.Baseline, &doc.Status);
	else if (std::filesystem::exists(doc.Path) || m_Active)
	{
		doc.Project.Blocked = true;
		doc.Status = "Cannot read input asset. Restore the file and reload.";
	}
	else doc.Project.Asset = InputActionAsset::CreateDefault();
	if (doc.Player.Baseline)
		doc.Player.Blocked = !doc.Overrides.DeserializeFromYaml(*doc.Player.Baseline, &doc.Status);
	doc.Player.Asset = doc.Project.Asset.ApplyOverrides(doc.Overrides);
}

void InputActionsPanel::SyncOverrides(Document& doc)
{
	auto& entries = doc.Overrides.Overrides;
	std::erase_if(entries, [&](auto& e) { return doc.Project.Asset.FindBindingById(e.BindingId) != nullptr; });
	for (const auto& m : doc.Player.Asset.Maps)
		for (const auto& a : m.Actions)
			for (const auto& b : a.Bindings)
				if (auto* original = doc.Project.Asset.FindBindingById(b.Id); original && !original->ControlsEqual(b))
					entries.push_back({ b.DeviceScheme, b.Id, b });
}

void InputActionsPanel::Save(Document& doc)
{
	auto& draft = doc.Current();
	auto path = doc.Preview ? doc.OverridePath : doc.Path;
	if (draft.Blocked || doc.Project.Blocked || Capturing()) return;
	if (Read(path) != draft.Baseline || (!draft.Baseline && std::filesystem::exists(path)))
	{
		doc.Status = "Disk content changed. Draft kept. Reload to discard local changes.";
		return;
	}
	if (doc.Preview) SyncOverrides(doc);
	if (!(doc.Preview ? doc.Overrides.SaveToFile(path, &doc.Status) : draft.Asset.SaveToFile(path, &doc.Status))) return;
	draft.Baseline = Read(path);
	draft.Dirty = false;
	doc.Status = "Saved " + path.filename().string();
	if (!doc.Preview)
	{
		auto imported = uint64_t(AssetManager::Get().ImportAsset(path));
		if (!imported) doc.Status = "Saved to disk. Input import failed.";
		else if (m_Active == 0 && !m_Documents.contains(imported))
		{
			auto node=m_Documents.extract(m_Active);
			node.key()=m_Active=imported;
			m_Documents.insert(std::move(node));
			doc.OverridePath=m_Root / "Library" / "InputPreview" / (std::to_string(imported)+".yaml");
		}
	}
}

void InputActionsPanel::OnImGuiRender(bool* open, double now)
{
	if (!open || !*open) { Cancel(); return; }
	ImGui::SetNextWindowSize({960,520}, ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Input Actions", open)) { Cancel(); ImGui::End(); return; }
	if (!*open || !Input::IsWindowFocused()) Cancel();
	if (m_Documents.empty() && !m_Root.empty())
	{
		auto path = m_Root / "Assets" / "InputActions.tcinput";
		auto* meta = AssetManager::Get().GetRegistry().GetMetadata(path);
		Open(path, meta ? uint64_t(meta->Handle) : 0);
	}
	if (m_Documents.empty()) { ImGui::TextWrapped("Open a project to edit input actions."); ImGui::End(); return; }
	ImGui::BeginDisabled(Capturing());
	if (ImGui::BeginCombo("##document", m_Documents.at(m_Active).Path.filename().string().c_str()))
	{
		for (auto& [id, item] : m_Documents)
			if (ImGui::Selectable(item.Path.lexically_relative(m_Root).string().c_str(), id == m_Active))
				m_Active = id;
		ImGui::EndCombo();
	}
	auto& doc = m_Documents.at(m_Active);
	if (!doc.Project.Dirty && !doc.Player.Dirty)
	{
		ImGui::SameLine();
		if (ImGui::Button("Reload")) Load(doc);
	}
	else
	{
		ImGui::SameLine();
		if (ImGui::Button("Discard...")) ImGui::OpenPopup("Discard changes?");
		if (ImGui::BeginPopup("Discard changes?"))
		{
			if (ImGui::Button("Discard both drafts and reload")) { Load(doc); ImGui::CloseCurrentPopup(); }
			ImGui::EndPopup();
		}
	}
	ImGui::BeginDisabled(doc.Project.Blocked);
	if (ImGui::Button(doc.Preview ? "Player Preview" : "Project Defaults"))
	{
		if (doc.Preview) SyncOverrides(doc);
		doc.Preview = !doc.Preview;
		if (doc.Preview) doc.Player.Asset = doc.Project.Asset.ApplyOverrides(doc.Overrides);
	}
	auto& draft = doc.Current();
	auto& asset = draft.Asset;
	ImGui::BeginDisabled(draft.Blocked);
	ImGui::SameLine();
	if (DocumentCommands::Button(doc.Preview ? "Save Overrides" : "Save Asset")) Save(doc);
	if (ImGui::GetContentRegionAvail().x > 380) ImGui::SameLine();
	for (bool redo : {false, true})
	{
		auto& source = redo ? draft.Redo : draft.Undo;
		auto& target = redo ? draft.Undo : draft.Redo;
		ImGui::BeginDisabled(source.empty());
		if (DocumentCommands::HistoryButton(redo ? "Redo" : "Undo", redo) && !source.empty())
		{
			target.push_back(std::move(asset));
			asset = std::move(source.back());
			source.pop_back();
			draft.Dirty = true;
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
	}
	ImGui::TextDisabled("%s", draft.Dirty ? "Modified" : "");
	ImGui::EndDisabled();
	ImGui::EndDisabled();
	ImGui::EndDisabled();
	if (!doc.Status.empty()) ImGui::TextWrapped("%s", doc.Status.c_str());
	if (draft.Blocked || doc.Project.Blocked) { ImGui::End(); return; }

	auto& snapshot = Input::GetFrameSnapshot();
	auto pad = Input::GetGamepadSnapshot(0);
	m_Tracker.Update(snapshot, pad, now);
	// Snapshot only on interaction frames. A drag or text edit owns one history entry.
	std::optional<InputActionAsset> before;
	if (Capturing() || ImGui::IsAnyItemActive() || ImGui::IsMouseClicked(0) || ImGui::IsMouseReleased(0)
		|| ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_Space)) before = asset;
	bool changed = false;
	if (Capturing())
	{
		auto state = m_Session.Tick(snapshot, pad, asset, now);
		if (state == RebindSessionState::Applied || state == RebindSessionState::ConflictPending)
		{
			if (m_Session.GetCapturedBinding().DeviceScheme != m_Session.GetOriginalBinding().DeviceScheme)
			{
				Cancel();
				doc.Status = "Choose a control on the original device.";
			}
			else if (state == RebindSessionState::Applied) changed = m_Session.ResolveReplace(asset);
			else
			{
				for (auto& conflict : m_Session.GetConflicts())
					ImGui::TextWrapped("Conflict with %s / %s", conflict.MapName.c_str(), conflict.ActionName.c_str());
				const auto& conflicts = m_Session.GetConflicts();
				auto* other = conflicts.size() == 1 ? asset.FindBindingById(conflicts.front().BindingId) : nullptr;
				if (other && other->Kind != InputBindingKind::Composite2D)
				{
					if (ImGui::Button("Swap")) changed = m_Session.ResolveSwap(asset);
					ImGui::SameLine();
				}
				if (ImGui::Button("Use for both")) changed = m_Session.ResolveReplace(asset);
			}
		}
		else if (state == RebindSessionState::TimedOut) doc.Status = "Timed out. Binding preserved.";
		else ImGui::TextWrapped("Release the button, then press a control. Esc cancels.");
		if (Capturing() && ImGui::Button("Cancel")) Cancel();
	}

	const float width = ImGui::GetContentRegionAvail().x;
	const float em = ImGui::GetFontSize();
	const bool narrow = width < em * 44;
	const char* panes[] = { "Action Maps", "Actions / Bindings", "Properties" };
	if (narrow) ImGui::Combo("##pane", &doc.Pane, panes, 3);
	auto pane = [&](int index, float fraction) {
		if (narrow && index != doc.Pane) return false;
		if (!narrow && index) ImGui::SameLine();
		ImGui::BeginChild(panes[index], {narrow ? 0.f : fraction * width, 0}, true);
		ImGui::TextDisabled("%s", panes[index]);
		return true;
	};
	ImGui::BeginDisabled(Capturing());
	if (pane(0,.22f))
	{
		if (!doc.Preview && ImGui::SmallButton("+ Map"))
		{
			doc.Map = int(asset.Maps.size());
			InputActionMapDef map;
			map.Name = "Map" + std::to_string(doc.Map+1);
			asset.Maps.push_back(map);
			changed = true;
		}
		for (int i=0; i<int(asset.Maps.size()); ++i)
			if (ImGui::Selectable((asset.Maps[i].Name+"##"+std::to_string(i)).c_str(), i==doc.Map))
			{ doc.Map=i; doc.Action=doc.Binding=0; }
		ImGui::EndChild();
	}
	auto* map = doc.Map < int(asset.Maps.size()) ? &asset.Maps[doc.Map] : nullptr;
	if (pane(1,.36f))
	{
		if (map)
		{
			if (!doc.Preview && ImGui::SmallButton("+ Action"))
			{
				doc.Action=int(map->Actions.size());
				InputActionDef action;
				action.Name="Action"+std::to_string(doc.Action+1);
				map->Actions.push_back(action);
				changed=true;
			}
			for (int i=0; i<int(map->Actions.size()); ++i)
			{
				auto& a=map->Actions[i];
				ImGui::PushID(i);
				if (ImGui::Selectable(a.Name.c_str(), doc.Action==i)) { doc.Action=i; doc.Binding=0; }
				ImGui::Indent();
				for (int j=0; j<int(a.Bindings.size()); ++j)
				{
					ImGui::PushID(j);
					if (ImGui::Selectable(FormatInputBindingLabel(a.Bindings[j]).c_str(), doc.Action==i && doc.Binding==j))
					{ doc.Action=i; doc.Binding=j; }
					ImGui::PopID();
				}
				ImGui::Unindent();
				ImGui::PopID();
			}
		}
		ImGui::EndChild();
	}
	if (pane(2,0))
	{
		if (map)
		{
			ImGui::TextDisabled("Map ID %llu", (unsigned long long)map->Id);
			if (!doc.Preview)
			{
				changed |= Text("Map", map->Name);
				changed |= Text("Context", map->Context);
				changed |= EditorUI::InputInt("Priority", &map->Priority);
				changed |= EditorUI::Checkbox("Consume", &map->ConsumesInput);
			}
			if (doc.Action < int(map->Actions.size()))
			{
				auto& a=map->Actions[doc.Action];
				ImGui::Separator();
				if (!doc.Preview)
				{
					changed |= Text("Action", a.Name);
					const char* types[]={"Button","Axis1D","Axis2D"};
					int type=int(a.Type);
					if (EditorUI::Combo("Type",&type,types,3)) { a.Type=InputActionValueType(type); changed=true; }
					int policy=int(a.Arbitration);
					const char* policies[]={"Max Magnitude","Most Recent"};
					if (EditorUI::Combo("Arbitration",&policy,policies,2)) { a.Arbitration=InputDeviceArbitration(policy); changed=true; }
					changed |= EditorUI::DragFloat("Press Point",&a.PressPoint,.01f,.01f,1.f);
					if (ImGui::SmallButton("+ Binding"))
					{
						doc.Binding=int(a.Bindings.size());
						a.Bindings.emplace_back().Code=32;
						changed=true;
					}
				}
				if (doc.Binding < int(a.Bindings.size()))
				{
					auto& b=a.Bindings[doc.Binding];
					ImGui::TextWrapped("%s", FormatInputBindingLabel(b).c_str());
					if (b.Kind==InputBindingKind::Key || b.Kind==InputBindingKind::MouseButton || b.Kind==InputBindingKind::GamepadButton)
						if (ImGui::Button("Listen")) m_Session.Begin(b.Id,map->Context,b,now);
					if (doc.Preview)
					{
						if (ImGui::Button("Reset")) changed |= asset.ResetBindingFromDefault(doc.Project.Asset,b.Id);
						if (ImGui::Button("Reset All")) { asset=doc.Project.Asset; changed=true; }
					}
					else
					{
						const char* kinds[13];
						for (int k=0;k<13;k++) kinds[k]=InputBindingKindToString(InputBindingKind(k));
						int kind=int(b.Kind);
						if (EditorUI::Combo("Control",&kind,kinds,13))
						{
							auto id=b.Id;
							b={}; b.Id=id; b.Kind=InputBindingKind(kind);
							b.DeviceScheme=kind>=11 ? InputDeviceScheme::Touch :
								kind>=7 && kind<=9 ? InputDeviceScheme::Gamepad : InputDeviceScheme::KeyboardMouse;
							changed=true;
						}
						auto number=[&](const char* label, uint32_t& field){
							int v=int(field);
							if (EditorUI::InputInt(label,&v)) { field=uint32_t(std::max(0,v)); changed=true; }
						};
						if (kind==10) { number("Up",b.CompositeUp); number("Down",b.CompositeDown); number("Left",b.CompositeLeft); number("Right",b.CompositeRight); }
						else if (kind<2 || (kind>=7 && kind<=9) || kind==12) number(kind==12?"Radius":"Code",b.Code);
						const char* interactions[]={"Press","Tap","Hold","DoubleTap"};
						int interaction=int(b.Interaction);
						if (EditorUI::Combo("Interaction",&interaction,interactions,4)) { b.Interaction=InputInteractionKind(interaction); changed=true; }
						if (interaction==2) changed |= EditorUI::DragFloat("Hold (s)",&b.HoldMinDuration,.01f,0,60);
						if (interaction==1 || interaction==3) changed |= EditorUI::DragFloat("Tap (s)",&b.TapMaxDuration,.01f,0,60);
						if (interaction==3) changed |= EditorUI::DragFloat("Gap (s)",&b.DoubleTapMaxGap,.01f,0,60);
						changed |= EditorUI::DragFloat("Scale",&b.Scale,.01f);
						if (kind==8 || kind==9 || kind==12) changed |= EditorUI::DragFloat("Dead Zone",&b.DeadZone,.01f,0,.99f);
						if (ImGui::SmallButton("Remove Binding")) { a.Bindings.erase(a.Bindings.begin()+doc.Binding); doc.Binding=0; changed=true; }
					}
				}
				if (!doc.Preview && ImGui::SmallButton("Remove Action")) { map->Actions.erase(map->Actions.begin()+doc.Action); doc.Action=0; changed=true; }
			}
			if (!doc.Preview && ImGui::SmallButton("Remove Map")) { asset.Maps.erase(asset.Maps.begin()+doc.Map); doc.Map=0; changed=true; }
		}
		ImGui::Separator();
		ImGui::TextWrapped("Device %s   Touches %zu", InputDeviceSchemeToString(m_Tracker.GetActiveScheme()), snapshot.ActiveTouches.size());
		ImGui::TextWrapped("Gamepad 0   %s", pad.Connected ? pad.Name.c_str() : "Disconnected");
		ImGui::EndChild();
	}
	ImGui::EndDisabled();
	if (changed)
	{
		if (!doc.Preview)
		{
			doc.Player.Undo.clear();
			doc.Player.Redo.clear();
		}
		if (before && !doc.Editing)
		{
			if (draft.Undo.size() >= 64) draft.Undo.erase(draft.Undo.begin());
			draft.Undo.push_back(std::move(*before));
		}
		draft.Redo.clear();
		draft.Dirty=true;
		doc.Editing=ImGui::IsAnyItemActive();
	}
	if (!ImGui::IsAnyItemActive()) doc.Editing=false;
	ImGui::End();
}
}
