#include "tcpch.h"
#include "TomCat/Gameplay/VfxGraph.h"
#include "ActionBridge.h"
#include "TomCat/Gameplay/Navigation.h"
#include "ScriptGlueInternal.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/SoundGraphAsset.h"
#include "TomCat/Audio/AudioEngine.h"
#include "TomCat/Core/Application.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/Core/InputActionRuntime.h"
#include "TomCat/Core/GamepadPairing.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Cinematics.h"
#include "TomCat/Scene/Scene.h"

namespace TomCat::Scripting {
namespace {
	using namespace detail;
	struct Player
	{
		EntityHandleV1 Owner;
		uint32_t Slot;
		InputActionRuntime Runtime;
		std::filesystem::path Path;
		bool Writable = false;
		std::unordered_set<uint64_t> Gameplay;
		uint64_t Map = 0, Consumed = 0;
		double Age = 0;
		bool Recording = false;
		std::optional<InputActionRuntime> Initial;
		ActionRecording RecordingData;
		void Track(uint64_t action, uint64_t sequence)
		{
			if (!Recording || RecordingData.Steps.empty()) return;
			auto& commands = RecordingData.Steps.back().After;
			if (commands.size() >= 1024) { Recording = false; return; }
			commands.push_back({action,sequence});
		}
	};
	std::unordered_map<uint64_t, Player> s_Players;
	uint64_t s_Next = 0;
	std::unordered_map<uint64_t, GamepadPairing> s_Pairs;
	GamepadPairing::Devices RefreshDevices(uint64_t session)
	{
		GamepadPairing::Devices devices;
		std::array<bool,GamepadPairing::None> active{};
		for (uint32_t i=0;i<devices.size();++i) devices[i]=GamepadModel(i);
		for (auto& [id,p]:s_Players)
			if (p.Owner.SceneSessionId==session) active[p.Slot]=true;
		s_Pairs[session].Refresh(devices,active);
		return devices;
	}
	void ResetDevice(Player& p)
	{
		p.Runtime.DeviceChanged();
		p.Recording=false;
	}
	struct WorldMesh
	{
		NavigationGeometry Geometry;
		NavigationMesh Mesh;
		AgentProfile Agent;
		glm::vec4 Window{};
	};
	std::unordered_map<uint64_t, WorldMesh> s_Navigation;
	std::unordered_map<uint64_t, std::unordered_map<uint64_t, SoundGraphProgram>> s_Sounds;

	int Open(PlayerActionRequest& r)
	{
		auto e = Resolve(r.Owner);
		if (!e) return Code(ScriptStatus::NotFound);
		if (e.HasComponent<PlayerInputComponent>())
		{
			auto& component = e.ReadComponent<PlayerInputComponent>();
			if (!component.Enabled || (r.Asset && r.Asset != uint64_t(component.Actions)))
				return Code(ScriptStatus::InvalidState);
			r.Asset = component.Actions;
			r.Map = component.DefaultMap;
			r.Slot = component.PlayerSlot;
		}
		if (!r.Asset || r.Slot >= Input::MaximumGamepads) return Code(ScriptStatus::InvalidArgument);
		auto loaded = AssetManager::Get().LoadTypedArtifact<AssetType::InputActions>(AssetHandle(r.Asset));
		InputActionAsset asset;
		std::string error;
		if (!loaded.Succeeded() || !asset.DeserializeFromYaml(
			std::string(loaded.Artifact.Bytes.begin(), loaded.Artifact.Bytes.end()), &error) || asset.Maps.empty())
			return Code(ScriptStatus::NotFound);
		if (!r.Map) r.Map = asset.Maps.front().Id;
		if (!asset.FindMapById(UUID(r.Map))) return Code(ScriptStatus::NotFound);
		r.Capacity = 0;
		for (auto& m : asset.Maps) r.Capacity = std::max(r.Capacity, uint32_t(m.Actions.size()) * 2);
		Player player{ r.Owner, r.Slot, InputActionRuntime(asset, r.Slot) };
		for (auto& map : asset.Maps)
			if (map.Context == "Gameplay") player.Gameplay.insert(map.Id);
		if (auto root = ApplicationPaths::GetRuntimeSaveDirectory())
		{
			const auto& args = Application::Get().GetTestArguments();
			bool qa = args.contains("input-qa");
			player.Path = *root / ((qa ? "InputQA-" : "Input-") + std::to_string(r.Asset) + "-" + std::to_string(r.Slot) + ".yaml");
			player.Writable = !std::filesystem::exists(player.Path) || player.Runtime.LoadOverrides(player.Path, error);
			if (!player.Writable) TC_Core_Warn("Invalid player bindings, using defaults: {0}", error);
		}
		r.Instance = ++s_Next;
		s_Players.emplace(r.Instance, std::move(player));
		return 0;
	}

	int Dispatch(PlayerActionRequest& r)
	{
		if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
		if (!r.Operation) return Open(r);
		auto it = s_Players.find(r.Instance);
		if (it == s_Players.end()) return Code(ScriptStatus::NotFound);
		auto& p = it->second;
		auto& runtime = p.Runtime;
		auto session=p.Owner.SceneSessionId;
		if (r.Operation == 5)
		{
			auto slot=p.Slot;
			s_Players.erase(it);
			for (auto& [id,other]:s_Players)
				if (other.Owner.SceneSessionId==session && other.Slot==slot) return 0;
			s_Pairs[session].Close(slot);
			return 0;
		}
		auto owner = Resolve(p.Owner);
		if (!owner) return Code(ScriptStatus::NotFound);
		if (r.Operation>=7 && r.Operation<=10)
		{
			auto devices=RefreshDevices(session);
			auto& pairs=s_Pairs[session];
			if (r.Operation==9) { r.Slot=pairs.Device(p.Slot); return 0; }
			if (r.Operation==8) pairs.Release(p.Slot);
			else if (r.Operation==7)
			{
				if (!pairs.Assign(p.Slot,r.Slot,devices)) return Code(ScriptStatus::InvalidState);
			}
			else
			{
				if (pairs.Device(p.Slot)!=GamepadPairing::None || r.Action>=Input::GamepadButtonCount ||
					!ScriptEngine::Get().InputEnabled() || !ScriptEngine::Get().IsWindowFocused())
					return Code(ScriptStatus::InvalidArgument);
				bool joined=false;
				auto& snap=Input::GetFrameSnapshot();
				for (uint32_t i=0;i<devices.size();++i)
					if (snap.GamepadButtonsPressed[i][r.Action] && pairs.Assign(p.Slot,i,devices))
					{ joined=true; break; }
				if (!joined) return Code(ScriptStatus::NotFound);
			}
			for (auto& [id,other]:s_Players)
				if (other.Owner.SceneSessionId==session && other.Slot==p.Slot) ResetDevice(other);
			return 0;
		}
		if (r.Operation == 2)
		{
			if (!runtime.Confirm(r.Action,r.Sequence)) return Code(ScriptStatus::InvalidState);
			p.Consumed = r.Sequence;
			for (const auto& sample : runtime.Samples())
				if (sample.Action == r.Action) p.Age = 1000*(r.Time - sample.SourceTime);
			p.Track(r.Action,r.Sequence);
			return 0;
		}
		if (r.Operation == 3) { runtime.Clear(r.Action); p.Track(r.Action,0); return 0; }
		if (r.Operation == 4)
		{
			std::string error;
			if (p.Writable && runtime.SetKey(r.Action, r.Slot, p.Path, error)) { p.Recording=false; return 0; }
			TC_Core_Warn("Cannot save input override: {0}", error);
			return Code(ScriptStatus::InvalidState);
		}
		if (r.Operation == 6) { runtime.Reset(); p.Track(0,0); return 0; }
		if (r.Operation != 1 || !std::isfinite(r.Time)) return Code(ScriptStatus::InvalidArgument);
		auto& engine = ScriptEngine::Get();
		ActionFrame frame;
		frame.Snapshot = Input::GetFrameSnapshot();
		bool injected = Input::HasInjectedPointer() || Input::HasAutomationFrame();
		for (uint32_t i=0; i<frame.Snapshot.KeysHeld.size(); ++i)
		{
			if (!frame.Snapshot.KeysHeld[i] && !frame.Snapshot.KeysPressed[i]) continue;
			frame.Snapshot.KeysHeld[i] = engine.IsKeyHeld(i);
			frame.Snapshot.KeysPressed[i] = engine.WasKeyPressed(i);
			injected |= Input::IsKeyInjected(i);
		}
		for (uint32_t i=0; i<frame.Snapshot.MouseButtonsHeld.size(); ++i)
		{
			frame.Snapshot.MouseButtonsHeld[i] = engine.IsMouseButtonHeld(i);
			frame.Snapshot.MouseButtonsPressed[i] = engine.WasMouseButtonPressed(i);
		}
		const bool directed =
			(owner.HasComponent<CameraBrain>() && owner.ReadComponent<CameraBrain>().Runtime.Directed) ||
			(owner.HasComponent<AnimatorComponent>() && owner.ReadComponent<AnimatorComponent>().Runtime.Directed.Owner);
		frame.Focused = engine.InputEnabled() && (engine.IsWindowFocused() || injected) &&
			(!p.Gameplay.contains(r.Map) || (!directed && !RuntimeUISystem::IsGameplayInputCaptured()));
		RefreshDevices(session);
		const auto device=s_Pairs[session].Device(p.Slot);
		if (device<Input::MaximumGamepads)
		{
			frame.Pad=Input::GetGamepadSnapshot(device);
			frame.Snapshot.GamepadButtonsPressed[p.Slot]=frame.Snapshot.GamepadButtonsPressed[device];
		}
		else frame.Snapshot.GamepadButtonsPressed[p.Slot]={};
		frame.Mouse = ToGlm(engine.GetMouseDelta());
		frame.Wheel = ToGlm(engine.GetScrollDelta());
		frame.Time = r.Time;
		p.Map = r.Map;
		if (p.Recording)
		{
			// Never retain text input or unbounded raw event vectors.
			frame.Snapshot.Events.clear();
			if (!frame.Focused) frame.Snapshot = {};
			p.Recording = p.RecordingData.Record(runtime,frame,r.Map);
		}
		if (!p.Recording) runtime.Evaluate(frame,r.Map);
		const auto& samples = runtime.Samples();
		if (samples.size() > r.Capacity || (!samples.empty() && !r.Samples))
			return Code(ScriptStatus::BufferTooSmall);
		std::copy(samples.begin(), samples.end(), r.Samples);
		r.Count = uint32_t(samples.size());
		return 0;
	}
}
VfxApi BuildVfxApi()
{
	VfxApi api;
	api.Spawn=+[](EntityHandleV1 owner,uint64_t asset,NativeVector3 position,uint64_t seed) noexcept {
		return detail::Guard([&] {
			if (!detail::RequireMainThread()) return detail::Code(ScriptStatus::WrongThread);
			auto entity=detail::Resolve(owner);
			if (!entity || !Vfx::Spawn(*entity.GetScene(),asset,detail::ToGlm(position),seed))
				return detail::Code(ScriptStatus::InvalidState);
			return 0;
		});
	};
	return api;
}
GameplayAssetsApi BuildGameplayAssetsApi()
{
	GameplayAssetsApi api;
	api.Read = +[](uint64_t id, uint32_t type, uint8_t* bytes, uint32_t size, uint32_t* count) noexcept {
		return detail::Guard([&] {
			if (!detail::RequireMainThread()) return detail::Code(ScriptStatus::WrongThread);
			if (!count || type < uint32_t(AssetType::Navigation) || type > uint32_t(AssetType::MotionDatabase))
				return detail::Code(ScriptStatus::InvalidArgument);
			auto result = AssetManager::Get().LoadImportedArtifact(AssetHandle(id));
			if (!result.Succeeded() || uint32_t(result.Artifact.Type) != type || result.Artifact.Bytes.size() > 16*1024*1024)
				return detail::Code(ScriptStatus::NotFound);
			if (type==uint32_t(AssetType::VisualEffect)) {
				VfxGraph graph;
				std::vector<VfxGraph> programs;
				std::string error;
				if (!graph.Parse(std::string(result.Artifact.Bytes.begin(),result.Artifact.Bytes.end()),error) ||
					!graph.Compile(programs,error)) return detail::Code(ScriptStatus::InvalidArgument);
				// Use the exact same compiler as GPU spawning for the managed reference path.
				std::string data="{\"Version\":3,\"Programs\":[";
				for (auto& p:programs) {
					if (&p!=&programs.front()) data+=",";
					data+=p.Serialize();
				}
				data+="]}";
				result.Artifact.Bytes.assign(data.begin(),data.end());
			}
			*count = uint32_t(result.Artifact.Bytes.size());
			if (!bytes) return 0;
			if (size < *count) return detail::Code(ScriptStatus::BufferTooSmall);
			std::memcpy(bytes, result.Artifact.Bytes.data(), *count);
			return 0;
		});
	};
	api.Sound = +[](EntityHandleV1 owner, uint64_t graph, NativeUtf8View key, NativeVector3 position,
		uint64_t seed, uint64_t* voice) noexcept {
		return detail::Guard([&] {
			if (!detail::RequireMainThread()) return detail::Code(ScriptStatus::WrongThread);
			if (!voice || !detail::Resolve(owner)) return detail::Code(ScriptStatus::InvalidArgument);
			auto& programs = s_Sounds[owner.SceneSessionId];
			std::string error, name;
			if (!detail::ReadUtf8(key, name)) return detail::Code(ScriptStatus::InvalidArgument);
			if (!programs.contains(graph))
			{
				SoundGraphAsset asset;
				SoundGraphProgram program;
				if (!AssetManager::Get().LoadSoundGraphAsset(AssetHandle(graph), asset, error) || !program.Compile(asset,error))
					return detail::Code(ScriptStatus::NotFound);
				programs.emplace(graph, std::move(program));
			}
			*voice = 0;
			if (name.empty()) return 0;
			if (!AudioEngine::Get().Initialize()) return detail::Code(ScriptStatus::InvalidState);
			auto emitter = detail::Resolve(owner);
			auto* scene = emitter.GetScene();
			auto world = emitter.ReadComponent<Transform>().GetTransform();
			auto listeners = scene->GetRegistry().view<ID,Transform,AudioListener>();
			for (auto raw : listeners)
			{
				auto& listener = listeners.get<AudioListener>(raw);
				Entity entity(raw,scene);
				if (!listener.Enabled || !scene->IsActiveInHierarchy(entity)) continue;
				world = entity.HasComponent<CameraBrain>() && entity.HasComponent<C_Camera>() &&
					entity.ReadComponent<CameraBrain>().Runtime.Valid ? scene->GetOutputCameraTransform(entity)
					: listeners.get<Transform>(raw).GetTransform();
				if (listener.Primary) break;
			}
			glm::vec3 relative = detail::ToGlm(position)-glm::vec3(world[3]);
			glm::vec3 right = world[0];
			if (glm::length(right)>1e-5f)
			{
				float pan = glm::dot(relative,glm::normalize(right));
				relative = {pan,0,std::sqrt(std::max(0.f,glm::dot(relative,relative)-pan*pan))};
			}
			SoundGraphPlayCommand command;
			*voice = SoundGraphRuntime::Get().DispatchMontageNotify(
				AssetHandle(graph), programs.at(graph), name, "", 0.f, relative, seed, &command);
			if (!*voice && !command.RejectReason.empty() && !command.RejectReason.starts_with("Polyphony"))
				TC_Core_Warn("Sound event {0} rejected: {1}", name, command.RejectReason);
			return 0;
		});
	};
	return api;
}
NavigationApi BuildNavigationApi()
{
	NavigationApi api;
	api.Find = +[](EntityHandleV1 owner, NativeVector3 goal, NativeVector3* corners, uint32_t capacity, uint32_t* count) noexcept {
		return detail::Guard([&] {
			if (!detail::RequireMainThread()) return detail::Code(ScriptStatus::WrongThread);
			auto* scene = detail::ResolveScene(owner);
			auto e = detail::Resolve(owner);
			if (!scene || !e || !e.HasComponent<Transform>() || !count || !corners)
				return detail::Code(ScriptStatus::InvalidArgument);
			*count = 0;
			auto& world = s_Navigation[owner.SceneSessionId];
			auto geo = NavigationGeometry::FromScene(*scene);
			AgentProfile profile;
			if (e.HasComponent<CharacterController3D>())
			{
				auto& controller = e.ReadComponent<CharacterController3D>();
				profile = { controller.Radius, controller.Height, controller.StepOffset, controller.SlopeLimit };
			}
			// Bound the raster to this leg. Quantize so nearby agents reuse the same mesh.
			auto from=e.ReadComponent<Transform>()._Translation;
			auto to=detail::ToGlm(goal);
			glm::vec2 a(from.x,from.z), b(to.x,to.z);
			glm::vec4 window(glm::floor(glm::min(a,b)/32.f)*32.f-32.f,
				glm::ceil(glm::max(a,b)/32.f)*32.f+32.f);
			if (!world.Mesh.Revision() || window!=world.Window || geo.Vertices != world.Geometry.Vertices ||
				world.Agent.Radius != profile.Radius || world.Agent.Height != profile.Height ||
				world.Agent.Climb != profile.Climb || world.Agent.Slope != profile.Slope)
			{
				if (!world.Mesh.Bake(geo, profile,window)) return 0;
				world.Window=window;
				world.Geometry = std::move(geo);
				world.Agent = profile;
			}
			auto path = world.Mesh.Find(from,to);
			if (path.Status != PathStatus::Complete || path.Corners.size() > capacity) return 0;
			for (auto corner : path.Corners) corners[(*count)++] = detail::ToNative(corner);
			return 0;
		});
	};
	return api;
}
PlayerActionsApi BuildPlayerActionsApi()
{
	PlayerActionsApi api;
	api.Call = +[](PlayerActionRequest* r) noexcept {
		return detail::Guard([&] { return r ? Dispatch(*r) : detail::Code(ScriptStatus::InvalidArgument); });
	};
	return api;
}
std::vector<PlayerActionDebug> InspectPlayerActions()
{
	std::vector<PlayerActionDebug> result;
	for (auto& [id,p] : s_Players)
	{
		PlayerActionDebug info{ id, p.Owner.EntityId, p.Map, p.Runtime.Dropped(), p.Consumed, p.Slot,
			p.Age, p.RecordingData.Steps.size(), p.Recording };
		auto device=s_Pairs[p.Owner.SceneSessionId].Device(p.Slot);
		if (device<GamepadPairing::None) info.Gamepad=int32_t(device);
		auto* map = p.Runtime.Asset().FindMapById(UUID(p.Map));
		if (map) info.Context = map->Name;
		for (const auto& s : p.Runtime.Samples())
		{
			std::string name=std::to_string(s.Action);
			if (map) for (auto& a : map->Actions) if (uint64_t(a.Id)==s.Action) { name=a.Name; break; }
			info.Rows.push_back({name,s.Binding,s.Sequence,s.X,s.Y,s.Progress,s.Flags});
		}
		result.push_back(std::move(info));
	}
	return result;
}
bool RecordPlayerActions(uint64_t instance, bool start)
{
	auto it=s_Players.find(instance);
	if (it==s_Players.end()) return false;
	auto& p=it->second;
	p.Recording=start;
	if (start) { p.Initial=p.Runtime; p.RecordingData.Steps.clear(); }
	return true;
}
size_t ReplayPlayerActions(uint64_t instance)
{
	auto it=s_Players.find(instance);
	if (it==s_Players.end() || !it->second.Initial) return SIZE_MAX;
	return it->second.RecordingData.Compare(*it->second.Initial);
}
uint32_t PairedGamepad(Scene& scene, uint32_t slot)
{
	for (auto& [id,p]:s_Players)
		if (p.Slot==slot && detail::ResolveScene(p.Owner)==&scene)
		{
			RefreshDevices(p.Owner.SceneSessionId);
			return s_Pairs[p.Owner.SceneSessionId].Device(slot);
		}
	return slot;
}
void ReleasePlayerActions(uint64_t session)
{
	s_Pairs.erase(session);
	s_Navigation.erase(session);
	s_Sounds.erase(session);
	std::erase_if(s_Players, [session](const auto& entry) { return entry.second.Owner.SceneSessionId == session; });
}
}
