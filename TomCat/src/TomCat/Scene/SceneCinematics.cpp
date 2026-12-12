#include "tcpch.h"
#include "Scene.h"
#include "Entity.h"
#include "TomCat/Asset/TimelineAsset.h"
#include "TomCat/Asset/AssetManager.h"
#include <algorithm>
#include <set>
#include "TomCat/Audio/AudioEngine.h"
#include <cmath>

namespace TomCat {
	using Kind = TimelineAsset::Kind;

	glm::mat4 CameraPose::Transform() const
	{
		auto transform = glm::mat4_cast(Rotation);
		transform[3] = glm::vec4(Position,1);
		return transform;
	}

	CameraPose CameraPose::Mix(const CameraPose& a,const CameraPose& b,float t)
	{
		return {glm::mix(a.Position,b.Position,t),glm::normalize(glm::slerp(a.Rotation,b.Rotation,t)),
			std::lerp(a.Lens,b.Lens,t)};
	}

	void TimelineDirector::State::Stop()
	{
		Playing = Paused = First = Cut = false;
		Tick = 0;
		Fraction = 0;
		Events.clear();
		Delivered=0;
	}

	void TimelineDirector::State::Play()
	{
		Stop();
		++Restart;
		bool solo=Asset && Asset->HasSolo();
		if (!Asset || std::none_of(Asset->Tracks.begin(),Asset->Tracks.end(),[solo](const auto& t) {
			return (!solo || t.Solo) && !t.Muted && (!t.Clips.empty() || !t.Markers.empty());
		}))
		{
			Diagnostic = "Empty or unloaded Timeline";
			return;
		}
		Playing = First = Cut = true;
		Diagnostic.clear();
	}

	void TimelineDirector::State::Skip()
	{
		if (!Playing) return;
		Playing = Paused = First = false;
		Tick = Asset->DurationTicks;
		Events.push_back({0,{},true,true});
	}

	void TimelineDirector::State::Seek(double seconds)
	{
		if (!Asset || !std::isfinite(seconds)) return;
		++Restart;
		Tick = std::llround(std::clamp(seconds*TimelineAsset::Ticks,0.,double(Asset->DurationTicks)));
		Fraction = 0;
		First = false;
		Cut = true;
	}

	void TimelineDirector::State::Advance(double delta)
	{
		if (!Playing || Paused || !Asset || !std::isfinite(delta) || delta < 0) return;
		double ticks = Fraction + delta*TimelineAsset::Ticks;
		// Snap sub-nanotick representation noise at display-rate boundaries.
		if (std::abs(ticks-std::round(ticks)) < 1e-9) ticks=std::round(ticks);
		const auto end = Asset->DurationTicks;
		auto overflow = [&] {
			Paused = true;
			Diagnostic = "Timeline paused: signal or loop budget exceeded";
		};
		if (Loop && ticks/end > 4096) return overflow();
		auto remaining = int64_t(std::floor(std::min(ticks,Loop ? ticks : double(end))));
		const double fraction = ticks-std::floor(ticks);
		struct Hit { int64_t Tick; size_t Track; const TimelineAsset::Marker* Item; };
		std::vector<Hit> hits;
		int64_t cursor = Tick;
		bool includeZero = First;
		const bool solo=Asset->HasSolo();
		// Collect transactionally so an over-budget step can be retried without losing signals.
		for (;;)
		{
			const int64_t next = std::min(cursor+remaining,end);
			const auto start = hits.size();
			for (size_t i=0; i<Asset->Tracks.size(); ++i)
			{
				const auto& track = Asset->Tracks[i];
				if (track.Muted || (solo && !track.Solo) || track.Type != Kind::Signal) continue;
				for (auto& m : track.Markers)
					if ((m.Tick > cursor || (includeZero && m.Tick == 0)) && m.Tick <= next)
					{
						if (hits.size() >= 4096) return overflow();
						hits.push_back({m.Tick,i,&m});
					}
			}
			std::sort(hits.begin()+start,hits.end(),[](auto& a,auto& b) {
				return std::tie(a.Tick,a.Track,a.Item->Id) < std::tie(b.Tick,b.Track,b.Item->Id);
			});
			remaining -= next-cursor;
			cursor = next;
			if (next != end || !Loop) break;
			cursor = 0;
			includeZero = true;
		}
		First = false;
		Fraction = fraction;
		Tick = cursor;
		for (auto& hit : hits) Events.push_back({hit.Item->Id,hit.Item->Key});
		if (Tick == end)
		{
			Playing = false;
			Events.push_back({0,{},true,false});
		}
	}

	static void ReleaseVoice(TimelineOutputs::Voice& v)
	{
		auto& audio=AudioEngine::Get();
		if (v.Handle && v.Generation==audio.GetDeviceGeneration()) audio.DestroyVoice(v.Handle);
		v={};
	}

	static void UpdateVoice(TimelineOutputs::Voice& v,const TimelineAsset::Clip& clip,
		TimelineDirector::State& rt,float weight)
	{
		auto& engine=AudioEngine::Get();
		if (!engine.IsInitialized()) { rt.Diagnostic="Audio device unavailable"; return; }
		double time=(double(rt.Tick-clip.Start)+clip.SourceIn)/TimelineAsset::Ticks;
		float speed=Scene::GetRuntimeTimeScale();
		bool paused=rt.Paused || speed<=0;
		if (v.Generation!=engine.GetDeviceGeneration() || v.Restart!=rt.Restart || time<v.LastTime ||
			(clip.Loop && v.Duration>0 && std::floor(time/v.Duration)!=std::floor(v.LastTime/v.Duration)))
			ReleaseVoice(v);
		if (!v.Handle && !paused)
		{
			auto pcm=engine.LoadClip(clip.Source,rt.Diagnostic);
			if (!pcm || pcm->GetDurationSeconds()<=0) return;
			v.Duration=pcm->GetDurationSeconds();
			const double offset=clip.Loop ? std::fmod(time,v.Duration) : time;
			if (offset>=v.Duration) return;
			const auto frame=uint64_t(offset*pcm->GetSampleRate());
			AudioVoiceSettings settings;
			settings.Volume=clip.Volume*weight;
			settings.Pitch=std::clamp(speed,MinimumAudioPitch,MaximumAudioPitch);
			v.Handle=engine.CreateVoice(frame ? pcm->FromFrame(frame) : pcm,AudioMixerGroup::Music,settings,rt.Diagnostic);
			v.Generation=engine.GetDeviceGeneration();
			v.Restart=rt.Restart;
			if (!v.Handle || !engine.Play(v.Handle)) { ReleaseVoice(v); return; }
		}
		if (!v.Handle) return;
		if (paused!=v.Paused)
		{
			if (paused) engine.Pause(v.Handle);
			else engine.Play(v.Handle);
			v.Paused=paused;
		}
		engine.SetVolume(v.Handle,clip.Volume*weight);
		engine.SetPitch(v.Handle,std::clamp(speed,MinimumAudioPitch,MaximumAudioPitch));
		v.LastTime=time;
	}

	static void RestorePose(Scene& scene,uint64_t id,const TimelineOutputs::Original& original)
	{
		auto entity=scene.FindEntityByUUID(UUID(id));
		if (entity && !entity.HasComponent<Rigidbody2D>() && !entity.HasComponent<Rigidbody3D>() &&
			!entity.HasComponent<CharacterController3D>())
			scene.SetLocalTransform(entity,original.Position,original.Rotation,original.Scale);
	}

	void Scene::ResetCinematics()
	{
		for (auto& [id,v] : m_TimelineOutputs.Audio) ReleaseVoice(v);
		for (auto& [id,pose] : m_TimelineOutputs.Transforms) RestorePose(*this,id,pose);
		m_TimelineOutputs={};
		for (auto raw : m_Registry.view<VirtualCamera>()) m_Registry.get<VirtualCamera>(raw).RuntimeTime=0;
		for (auto raw : m_Registry.view<CameraBrain>()) m_Registry.get<CameraBrain>(raw).Runtime = {};
		for (auto raw : m_Registry.view<TimelineDirector>()) m_Registry.get<TimelineDirector>(raw).Runtime = {};
		for (auto raw : m_Registry.view<AnimatorComponent>())
		{
			auto& state=m_Registry.get<AnimatorComponent>(raw).Runtime;
			if (state.Directed.Owner) { state.Directed={}; ++state.PoseRevision; }
		}
	}

	static bool ResolveSample(TimelineDirector::State& rt, const TimelineAsset::Clip& clip,
		int64_t tick, DirectedAnimation::Sample& sample)
	{
		sample.Time = (clip.SourceIn + double(tick-clip.Start)*clip.Rate)/TimelineAsset::Ticks;
		sample.Loop = clip.Loop;
		if (!clip.TreeId)
		{
			sample.Motion = {AnimatorMotionKind::SkeletalClipAsset,clip.Source};
			return true;
		}
		auto& assets = AssetManager::Get();
		auto& cache = rt.Controllers[clip.Source];
		const auto revision = assets.GetAssetImportRevision(clip.Source);
		if (!cache.Asset || revision != cache.Revision)
		{
			std::vector<uint8_t> bytes;
			AssetType type{};
			auto controller = CreateRef<AnimatorControllerAsset>();
			if (!assets.ReadAssetBytes(clip.Source,bytes,&type) || type != AssetType::AnimatorController ||
				!AnimatorControllerAssetCodec::Decode(bytes,*controller,rt.Diagnostic)) return false;
			cache = {revision,controller};
		}
		for (const auto& tree : cache.Asset->BlendTrees)
		{
			if (tree.Id != clip.TreeId || (clip.ParameterId && tree.ParameterXId != clip.ParameterId)) continue;
			for (const auto& param : cache.Asset->Parameters)
				if (param.Id == tree.ParameterXId)
				{
					sample.Controller=cache.Asset;
					sample.Tree = Ref<const BlendTree1D>(cache.Asset,&tree);
					sample.Parameter = clip.Value(tick-clip.Start,param.FloatValue);
					return true;
				}
		}
		return false;
	}

	void Scene::EvaluateDirectors(double delta, bool preview)
	{
		TC_PROFILE_SCOPE("Timeline tracks");
		for (auto raw : m_Registry.view<CameraBrain>())
		{
			auto& r=m_Registry.get<CameraBrain>(raw).Runtime;
			r.Owner=r.ShotA=r.ShotB=0;
		}
		for (auto raw : m_Registry.view<AnimatorComponent>())
		{
			auto& rt=m_Registry.get<AnimatorComponent>(raw).Runtime;
			if (rt.Directed.Owner) { rt.Directed={}; ++rt.PoseRevision; }
		}
		std::vector<Entity> active;
		for (auto raw : m_Registry.view<TimelineDirector>())
		{
			Entity e(raw,this);
			auto& director=e.GetComponent<TimelineDirector>();
			auto& rt=director.Runtime;
			if (!director.Enabled || !IsActiveInHierarchy(e)) { rt={}; continue; }
			if (!preview)
			{
				auto& assets=AssetManager::Get();
				const auto revision=assets.GetAssetImportRevision(director.Timeline);
				if (rt.Handle != director.Timeline || rt.Revision != revision)
				{
					rt={};
					rt.Handle=director.Timeline;
					rt.Revision=revision;
					auto asset=CreateRef<TimelineAsset>();
					AssetType type{};
					std::vector<uint8_t> bytes;
					if (!uint64_t(rt.Handle) || !assets.ReadAssetBytes(rt.Handle,bytes,&type) || type!=AssetType::Timeline)
						rt.Diagnostic="Missing Timeline";
					else if (TimelineAsset::Decode({reinterpret_cast<const char*>(bytes.data()),bytes.size()},*asset,rt.Diagnostic))
					{
						rt.Asset=asset;
						if (director.PlayOnStart) rt.Play();
					}
				}
				rt.Loop=director.Loop;
				if (rt.Delivered)
				{
					rt.Events.erase(rt.Events.begin(),rt.Events.begin()+rt.Delivered);
					rt.Delivered=0;
				}
				rt.Advance(delta);
			}
			if (rt.Asset && rt.Playing) active.push_back(e);
		}
		std::sort(active.begin(),active.end(),[](Entity a,Entity b) {
			auto x=a.ReadComponent<TimelineDirector>().Priority, y=b.ReadComponent<TimelineDirector>().Priority;
			return x!=y ? x>y : uint64_t(a.GetUUID())<uint64_t(b.GetUUID());
		});
		const auto primary=GetPrimaryCameraEntity();
		std::set<uint64_t> claimed;
		std::set<std::pair<uint64_t,uint64_t>> playing;
		for (Entity e : active)
		{
			auto& d=e.GetComponent<TimelineDirector>();
			auto& rt=d.Runtime;
			if (!rt.Paused) rt.Diagnostic.clear();
			auto resolve = [&](uint64_t slot,Kind kind)->Entity {
				auto it=d.Bindings.find(slot);
				Entity target=it==d.Bindings.end() ? Entity{} : FindEntityByUUID(UUID(it->second));
				if (target && IsActiveInHierarchy(target))
				{
					if (kind==Kind::Transform && target.HasComponent<Transform>() && !target.HasComponent<Rigidbody2D>() &&
						!target.HasComponent<Rigidbody3D>() && !target.HasComponent<CharacterController3D>() &&
						!target.HasComponent<BoneAttachmentComponent>()) return target;
					if (kind==Kind::Camera && target.HasComponent<VirtualCamera>() && target.ReadComponent<VirtualCamera>().Enabled) return target;
					if (kind==Kind::Brain && target==primary && target.HasComponent<CameraBrain>() && target.ReadComponent<CameraBrain>().Enabled) return target;
					if (kind==Kind::Animator && target.HasComponent<AnimatorComponent>() &&
						target.ReadComponent<AnimatorComponent>().Enabled && target.ReadComponent<AnimatorComponent>().BindingKind==AnimatorTargetKind::Skeletal) return target;
				}
				rt.Diagnostic="Missing, inactive or incompatible slot " + std::to_string(slot);
				return {};
			};
			const auto tick=std::min(rt.Tick,rt.Asset->DurationTicks-1);
			const bool solo=rt.Asset->HasSolo();
			for (const auto& track : rt.Asset->Tracks)
			{
				if (solo && !track.Solo) continue;
				auto range=track.At(tick);
				if (!range.A) continue;
				if (track.Type==Kind::Audio)
				{
					if (preview) continue;
					auto play=[&](const TimelineAsset::Clip& clip,float gain) {
						auto key=std::make_pair(uint64_t(e.GetUUID()),clip.Id);
						playing.insert(key);
						UpdateVoice(m_TimelineOutputs.Audio[key],clip,rt,gain);
					};
					play(*range.A,range.B ? 1-range.Mix : range.Weight);
					if (range.B) play(*range.B,range.Mix);
					continue;
				}
				Entity output=resolve(track.SlotId,track.Type);
				if (!output) continue;
				if (track.Type==Kind::Transform)
				{
					uint64_t id=output.GetUUID();
					if (!claimed.insert(id).second) {rt.Diagnostic="Transform already controlled";continue;}
					auto& tr=output.ReadComponent<Transform>();
					auto& original=m_TimelineOutputs.Transforms.try_emplace(id,TimelineOutputs::Original{
						tr._LocalTranslation,tr._LocalRotation,tr._LocalScale}).first->second;
					auto pose=range.A->Pose(tick-range.A->Start);
					glm::quat rotation(glm::radians(pose.RotationDegrees));
					if (range.B)
					{
						auto b=range.B->Pose(tick-range.B->Start);
						pose.Position=glm::mix(pose.Position,b.Position,range.Mix);
						pose.Scale=glm::mix(pose.Scale,b.Scale,range.Mix);
						rotation=glm::slerp(rotation,glm::quat(glm::radians(b.RotationDegrees)),range.Mix);
					}
					if (!SetLocalTransform(output,glm::mix(original.Position,pose.Position,range.Weight),
						glm::eulerAngles(glm::slerp(glm::quat(original.Rotation),rotation,range.Weight)),
						glm::mix(original.Scale,pose.Scale,range.Weight))) rt.Diagnostic="Transform write rejected";
				}
				else if (track.Type==Kind::Brain)
				{
					auto& dst=output.GetComponent<CameraBrain>().Runtime;
					if (dst.Owner) { rt.Diagnostic="Camera owned by "+std::to_string(dst.Owner); continue; }
					Entity a=resolve(range.A->CameraSlot,Kind::Camera);
					Entity b=range.B ? resolve(range.B->CameraSlot,Kind::Camera) : Entity{};
					if (!a && !b) continue;
					dst.Owner=e.GetUUID();
					dst.ShotA=a ? uint64_t(a.GetUUID()) : 0;
					dst.ShotB=b ? uint64_t(b.GetUUID()) : 0;
					dst.ShotMix=range.Mix;
					dst.ShotTime=double(tick)/TimelineAsset::Ticks;
					dst.Cut |= rt.Cut;
				}
				else
				{
					auto& actor=output.GetComponent<AnimatorComponent>().Runtime;
					auto& dst=actor.Directed;
					if (dst.Owner) { rt.Diagnostic="Actor owned by "+std::to_string(dst.Owner); continue; }
					bool first=ResolveSample(rt,*range.A,tick,dst.A);
					bool second=range.B && ResolveSample(rt,*range.B,tick,dst.B);
					if (!first || (range.B && !second)) rt.Diagnostic="Invalid motion in "+track.Name;
					if (!first && !second) continue;
					if (!first) dst.A=dst.B;
					dst.Owner=e.GetUUID();
					dst.Mix=first && second ? range.Mix : 0;
					dst.Weight=range.Weight;
					++actor.PoseRevision;
				}
			}
			rt.Cut=false;
		}
		for (auto it=m_TimelineOutputs.Audio.begin();it!=m_TimelineOutputs.Audio.end();)
			if (!playing.contains(it->first)) { ReleaseVoice(it->second);it=m_TimelineOutputs.Audio.erase(it); }
			else ++it;
		for (auto it=m_TimelineOutputs.Transforms.begin();it!=m_TimelineOutputs.Transforms.end();)
			if (!claimed.contains(it->first))
			{
				RestorePose(*this,it->first,it->second);
				it=m_TimelineOutputs.Transforms.erase(it);
			}
			else ++it;
	}

	CameraPose ResolveVirtualPose(Scene& scene, Entity e, Entity main, const CameraPose* previous, double delta)
	{
		const auto& camera=main.ReadComponent<C_Camera>()._Camera;
		bool ortho=camera.GetProjectionType()==SceneCamera::ProjectionType::Orthographic;
		const auto* pixel=ortho && main.HasComponent<PixelPerfectCamera2D>() ? &main.ReadComponent<PixelPerfectCamera2D>() : nullptr;
		if (pixel && !pixel->Enabled) pixel=nullptr;
		auto world=scene.GetRuntimeCameraTransform(e.GetUUID());
		CameraPose result{glm::vec3(world[3]),glm::normalize(glm::quat_cast(world)),
			ortho ? camera.GetOrthographicSize() : camera.GetPerspectiveVerticalFOV()};
		const auto& c=e.ReadComponent<VirtualCamera>();
		if (c.OverrideLens && !pixel) result.Lens=ortho ? c.OrthoSize : glm::radians(c.FovDegrees);
		if (c.FollowEnabled)
		{
			auto desired=glm::vec3(scene.GetRuntimeRenderTransform(UUID(c.Follow))[3])+c.Offset;
			if (!ortho && c.Orbit)
			{
				float azimuth=glm::radians(c.Azimuth+float(std::fmod(c.RuntimeTime*c.OrbitSpeed,360.)));
				float elevation=glm::radians(c.Elevation);
				desired+=c.Radius*glm::vec3(std::sin(azimuth)*std::cos(elevation),std::sin(elevation),
					-std::cos(azimuth)*std::cos(elevation));
			}
			if (ortho) desired.z=result.Position.z;
			if (previous && !c.ResetDamping)
			{
				auto prev=previous->Position;
				if (ortho)
				{
					float height=pixel ? 0.5f*pixel->ReferenceHeight/pixel->PixelsPerUnit : result.Lens;
					float aspect=pixel ? float(pixel->ReferenceWidth)/pixel->ReferenceHeight :
						std::abs(camera.GetProjection()[1][1]/camera.GetProjection()[0][0]);
					auto half=c.DeadZone*glm::vec2(height*aspect,height);
					glm::vec3 offset=glm::inverse(result.Rotation)*(desired-prev);
					desired-=result.Rotation*glm::vec3(glm::clamp(glm::vec2(offset),-half,half),0);
					prev.z=desired.z=result.Position.z;
				}
				if (c.Damping>0) desired=glm::mix(prev,desired,float(-std::expm1(-delta/c.Damping)));
			}
			result.Position=desired;
		}
		if (!ortho && (c.LookAtEnabled || (c.Orbit && c.FollowEnabled)))
		{
			auto aim=c.LookAtEnabled ? glm::vec3(scene.GetRuntimeRenderTransform(UUID(c.LookAt))[3]) :
				glm::vec3(scene.GetRuntimeRenderTransform(UUID(c.Follow))[3])+c.Offset;
			auto dir=aim-result.Position;
			if (glm::length(dir)>1e-6f)
			{
				dir=glm::normalize(dir);
				auto up=std::abs(dir.y)>0.999f ? glm::vec3(0,0,1) : glm::vec3(0,1,0);
				auto right=glm::normalize(glm::cross(up,dir));
				result.Rotation=glm::quat_cast(glm::mat3(right,glm::cross(dir,right),dir));
			}
			else if (previous) result.Rotation=previous->Rotation;
		}
		return result;
	}

	void Scene::UpdateCameraBrains(double delta, bool cut)
	{
		TC_PROFILE_SCOPE("Camera Brain");
		if (m_Registry.view<CameraBrain>().empty()) return;
		Entity main=GetPrimaryCameraEntity();
		for (auto raw : m_Registry.view<CameraBrain>())
		{
			Entity e(raw,this);
			auto& brain=e.GetComponent<CameraBrain>();
			if (e!=main || !brain.Enabled) brain.Runtime={};
		}
		if (!main || !main.HasComponent<CameraBrain>()) return;
		auto& brain=main.GetComponent<CameraBrain>();
		if (!brain.Enabled) return;
		auto& state=brain.Runtime;
		const auto& camera=main.ReadComponent<C_Camera>()._Camera;
		bool ortho=camera.GetProjectionType()==SceneCamera::ProjectionType::Orthographic;
		cut |= state.Cut || !state.Valid || state.Ortho!=ortho;
		state.Cut=false;
		state.Ortho=ortho;
		state.Diagnostic.clear();
		for (auto raw : m_Registry.view<C_Camera>())
		{
			auto& other=m_Registry.get<C_Camera>(raw);
			Entity e(raw,this);
			if (e!=main && other.Enabled && other.Primary && IsActiveInHierarchy(e))
			{ state.Diagnostic="Multiple active primary cameras"; break; }
		}
		auto target = [&](uint64_t id) {
			Entity entity=id ? FindEntityByUUID(UUID(id)) : Entity{};
			return entity && IsActiveInHierarchy(entity) ? entity : Entity{};
		};
		auto valid = [&](Entity e) {
			if (!e || !e.HasComponent<VirtualCamera>()) return false;
			const auto& c=e.ReadComponent<VirtualCamera>();
			return c.Enabled && (!c.FollowEnabled || target(c.Follow)) && (ortho || !c.LookAtEnabled || target(c.LookAt));
		};
		Entity game;
		for (auto raw : m_Registry.view<VirtualCamera>())
		{
			Entity candidate(raw,this);
			auto& config=candidate.GetComponent<VirtualCamera>();
			if (config.Enabled) config.RuntimeTime+=delta;
			if (!config.AllowGameplay || !IsActiveInHierarchy(candidate) || !valid(candidate)) continue;
			auto id=uint64_t(candidate.GetUUID());
			if (!game || config.Priority>game.ReadComponent<VirtualCamera>().Priority ||
				(config.Priority==game.ReadComponent<VirtualCamera>().Priority &&
				(id==state.Gameplay || (uint64_t(game.GetUUID())!=state.Gameplay && id<uint64_t(game.GetUUID())))))
				game=candidate;
		}
		state.Gameplay=game ? uint64_t(game.GetUUID()) : 0;
		auto pose = [&](Entity e,bool history) {
			auto& v=e.GetComponent<VirtualCamera>();
			const double saved=v.RuntimeTime;
			if (state.Owner) v.RuntimeTime=state.ShotTime;
			auto result=ResolveVirtualPose(*this,e,main,history ? &state.Destination : nullptr,delta);
			v.RuntimeTime=saved;
			e.GetComponent<VirtualCamera>().ResetDamping=false;
			return result;
		};
		// Keep shake out of the damped destination to avoid integrating noise.
		auto shake=[&](Entity e,double time) {
			const auto& v=e.ReadComponent<VirtualCamera>();
			double t=time*v.ShakeFrequency*6.28318530718;
			return v.ShakeAmplitude*glm::vec3(std::sin(t)*0.7+std::sin(t*1.71)*0.3,
				std::sin(t*1.29)*0.65+std::sin(t*2.33)*0.35,0);
		};
		Entity a=target(state.ShotA),b=target(state.ShotB);
		if (!valid(a)) a={};
		if (!valid(b)) b={};
		if (a || b)
		{
			state.Weight=a && b ? state.ShotMix : 1;
			state.Output=a && b ? CameraPose::Mix(pose(a,false),pose(b,false),state.Weight) : pose(a ? a : b,false);
			state.Current=(b && (!a || state.Weight>=0.5f) ? b : a).GetUUID();
			auto offset=a && b ? glm::mix(shake(a,state.ShotTime),shake(b,state.ShotTime),state.Weight) :
				shake(a ? a : b,state.ShotTime);
			state.Output.Position+=state.Output.Rotation*offset;
			state.Directed=state.Valid=true;
			state.Elapsed=brain.DefaultBlend;
			return;
		}
		if (!game)
		{
			state={};
			state.Diagnostic="No available virtual camera";
			return;
		}
		state.Owner=0;
		const bool changed=state.Current!=state.Gameplay;
		if (changed || cut)
		{
			state.From=state.Output;
			state.Elapsed=cut ? brain.DefaultBlend : 0;
		}
		state.Destination=pose(game,!cut && !changed && !state.Directed);
		state.Current=state.Gameplay;
		state.Elapsed+=float(delta);
		float u=brain.DefaultBlend>0 ? std::clamp(state.Elapsed/brain.DefaultBlend,0.f,1.f) : 1.f;
		state.Weight=brain.Smooth ? u*u*(3-2*u) : u;
		state.Output=CameraPose::Mix(state.From,state.Destination,state.Weight);
		state.Output.Position+=state.Output.Rotation*shake(game,game.ReadComponent<VirtualCamera>().RuntimeTime)*state.Weight;
		state.Valid=true;
		state.Directed=false;
	}
}
