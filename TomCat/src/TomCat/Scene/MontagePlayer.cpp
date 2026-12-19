#include "tcpch.h"
#include "MontagePlayer.h"
#include "Components.h"
#include "PoseSolver.h"
#include "TomCat/Asset/AssetManager.h"
#include <algorithm>
#include <atomic>
#include <cmath>

namespace TomCat {
	static constexpr int64_t TPS = AnimationMontage::Ticks;

	uint64_t MontagePlayer::Play(Ref<const MontageBinding> binding, std::string_view start, int priority, double rate)
	{
		if (!binding || !binding->Program || !(rate>0 && rate<=100) || (Instance && priority<Priority))
		{ Diagnostic="Invalid rate, binding or lower priority"; return 0; }
		auto& p=*binding->Program;
		size_t index=p.ById.at(p.Asset.Entry);
		if (!start.empty())
		{
			auto& s=p.Asset.Sections;
			auto it=std::find_if(s.begin(),s.end(),[&](auto& v){return v.Name==start;});
			if (it==s.end()) { Diagnostic="Unknown start section"; return 0; }
			index=size_t(it-s.begin());
		}
		if (Instance) Stop(Instance,Reason::Interrupted);
		static std::atomic<uint64_t> serial{0};
		Binding=std::move(binding);
		Instance=++serial;
		Rate=rate;
		Priority=priority;
		Fraction=0;
		Age=0;
		Iteration=0;
		Diagnostic.clear();
		Enter(index);
		return Instance;
	}

	uint64_t MontagePlayer::NextId() const
	{
		auto it=Routes.find(Section().Id);
		return it==Routes.end() ? Section().Next : it->second;
	}

	bool MontagePlayer::Next(uint64_t id, std::string_view from, std::string_view to, std::string_view window)
	{
		if (!id || id!=Instance) return false;
		auto& a=Binding->Program->Asset;
		if (!window.empty() && (Section().Name!=from || std::none_of(Windows.begin(),Windows.end(),
			[&](size_t i){return a.Notifies[i].Key==window;}))) return false;
		uint64_t src=0,dst=0;
		for (auto& s:a.Sections)
		{
			if (s.Name==from) src=s.Id;
			if (s.Name==to) dst=s.Id;
		}
		if (!src || (!dst && !to.empty())) return false;
		Routes[src]=dst;
		return true;
	}

	void MontagePlayer::Emit(Kind kind, Reason reason, int64_t tick, const AnimationMontage::Notify* n)
	{
		if (!Listening) return;
		Events.push_back({kind,reason,Instance,Section().Id,Iteration,n ? n->Id : 0,tick,n ? n->Key : Section().Name});
	}

	void MontagePlayer::Scan(int64_t from, int64_t through)
	{
		auto& p=*Binding->Program;
		auto& list=p.Marks[Index];
		auto it=std::upper_bound(list.begin(),list.end(),from,[](int64_t t,auto& mark){return t<mark.Time;});
		for (;it!=list.end() && it->Time<=through;++it)
		{
			if (it->Type==Kind::End) Windows.erase(it->Index);
			if (it->Type==Kind::Begin) Windows.insert(it->Index);
			Emit(it->Type,Reason::None,it->Time,&p.Asset.Notifies[it->Index]);
		}
	}

	void MontagePlayer::Enter(size_t index)
	{
		Index=index;
		Time=0;
		++Iteration;
		Scan(-1,0);
	}

	void MontagePlayer::Close(Reason reason)
	{
		for (auto i:Windows) Emit(Kind::End,reason,Time,&Binding->Program->Asset.Notifies[i]);
		Windows.clear();
	}

	bool MontagePlayer::Jump(uint64_t id, std::string_view name)
	{
		if (!id || id!=Instance) return false;
		auto& s=Binding->Program->Asset.Sections;
		for (size_t i=0;i<s.size();++i)
			if (s[i].Name==name)
			{
				Close(Reason::Jumped);
				Routes.erase(Section().Id);
				Enter(i);
				return true;
			}
		return false;
	}

	MontagePlayer::Sample MontagePlayer::Current() const
	{
		if (!Binding) return {};
		const auto& p=*Binding->Program;
		auto [i,t]=p.Sample(Section().Start+std::min(Time,p.Length(Index)-1));
		auto fade=p.Asset.BlendIn;
		return {Binding,Binding->Clips.at(i),float(t),fade ? std::min(1.f,float(Age)/float(fade)) : 1.f};
	}

	bool MontagePlayer::Stop(uint64_t id, Reason reason, int64_t fade)
	{
		if (!id || id!=Instance) return false;
		Close(reason);
		Emit(Kind::Ended,reason,Time);
		FadeLength=FadeLeft=fade<0 ? Binding->Program->Asset.BlendOut : fade;
		Tail=FadeLeft ? Current() : Sample{};
		Instance=0;
		Routes.clear();
		Binding.reset();
		return true;
	}

	void MontagePlayer::Fade(int64_t ticks)
	{
		if (FadeLeft>0 && (FadeLeft-=ticks)<=0) { FadeLeft=0; Tail={}; }
	}

	void MontagePlayer::Advance(double seconds)
	{
		if (!(seconds>0) || !std::isfinite(seconds)) return;
		auto delta=std::min(double(AnimationMontage::Limit),seconds*TPS*Rate+Fraction);
		auto whole=int64_t(std::floor(delta));
		Fraction=delta-whole;
		AdvanceTicks(whole);
	}

	void MontagePlayer::AdvanceTicks(int64_t ticks)
	{
		unsigned transitions=0;
		while (Instance && ticks>0)
		{
			auto& p=*Binding->Program;
			auto step=std::min(ticks,p.Length(Index)-Time);
			Fade(step);
			Scan(Time,Time+step);
			Time+=step;
			Age+=step;
			ticks-=step;
			if (Time!=p.Length(Index)) break;
			auto next=NextId();
			Routes.erase(Section().Id);
			if (!next) { Stop(Instance,Reason::Completed); break; }
			if (++transitions>64)
			{
				Diagnostic="Section limit exceeded at "+Section().Name;
				Stop(Instance,Reason::Invalidated,0);
				break;
			}
			Enter(p.ById.at(next));
		}
		Fade(ticks);
	}

	void MontagePlayer::Apply(const SkeletonArtifact& rig, std::vector<BonePose>& pose, int root, std::string_view slot)
	{
		auto blend=[&](const Sample& s, float weight) {
			if (!s.Binding || !(weight>0)) return;
			auto& b=*s.Binding;
			if (b.Implicit ? !slot.empty() : slot!=b.Program->Asset.SlotKey) return;
			if (s.Clip<0 || size_t(s.Clip)>=rig.Clips.size()) return;
			rig.Sample(s.Clip,s.Seconds,Buffer);
			for (auto i:b.Mask)
			{
				if (i==root || i>=pose.size() || i>=Buffer.size()) continue;
				auto& a=pose[i];
				auto& target=Buffer[i];
				a.Translation=glm::mix(a.Translation,target.Translation,weight);
				a.Scale=glm::mix(a.Scale,target.Scale,weight);
				a.Rotation=glm::normalize(glm::slerp(a.Rotation,target.Rotation,weight));
			}
		};
		if (FadeLeft>0) blend(Tail,Tail.Weight*float(FadeLeft)/float(FadeLength));
		auto sample=Current();
		blend(sample,sample.Weight);
	}

	bool CheckMontageClips(const AnimationMontage& asset, AssetHandle& owner, std::vector<int>& clips, std::string& error)
	{
		auto& am=AssetManager::Get();
		Ref<const SkeletonArtifact> rig;
		clips.clear();
		for (auto& s:asset.Segments)
		{
			AssetHandle mesh(0);
			std::string name;
			if (!am.ResolveRigChild(s.Clip,AssetType::SkeletalClip,mesh,name) || (uint64_t(owner) && mesh!=owner))
			{ error="Missing clip or wrong model in segment "+std::to_string(s.Id); return false; }
			owner=mesh;
			if (!rig) rig=am.LoadSharedSkeleton(mesh);
			int index=rig ? rig->FindClip(name) : -1;
			if (index<0 || s.Out>std::llround(double(rig->Clips[index].Duration)*TPS))
			{ error="Missing clip or trim exceeds duration: "+name; return false; }
			clips.push_back(index);
		}
		return true;
	}

	bool MontageBinding::Current(const AnimatorComponent& a,const SkinnedMeshComponent& mesh) const
	{
		auto& am=AssetManager::Get();
		return am.GetProjectGeneration()==ProjectGeneration && mesh.Enabled && mesh.MeshHandle==Mesh && a.ControllerHandle==Controller &&
			(Implicit || !a.Runtime.DirectSkeletalOverrideActive) &&
			(!uint64_t(Source) || am.GetAssetImportRevision(Source)==Revision) &&
			am.GetAssetImportRevision(Mesh)==MeshRevision &&
			(!uint64_t(Controller) || am.GetAssetImportRevision(Controller)==ControllerRevision);
	}

	// Called on the main thread. Preview bindings use a draft and never enter the cache.
	uint64_t PlayMontage(AnimatorComponent& a,const SkinnedMeshComponent& mesh,AssetHandle handle,
		std::string_view start,int priority,double rate,const AnimationMontage* preview)
	{
		auto& rt=a.Runtime;
		if (!rt.Montage) rt.Montage=CreateRef<MontagePlayer>();
		auto& player=*rt.Montage;
		auto fail=[&](std::string msg)->uint64_t { player.Diagnostic=std::move(msg); return 0; };
		if (!a.Enabled || a.BindingKind!=AnimatorTargetKind::Skeletal || !mesh.Enabled || rt.Directed.Owner)
			return fail("Requires an enabled skeletal animator without Timeline ownership");
		auto& am=AssetManager::Get();
		static std::unordered_map<uint64_t,std::weak_ptr<const MontageBinding>> cache;
		Ref<const MontageBinding> bound;
		if (!preview)
		{
			auto found=cache.find(handle);
			if (found!=cache.end()) bound=found->second.lock();
		}
		if (!bound || !bound->Current(a,mesh))
		{
			auto b=CreateRef<MontageBinding>();
			auto p=CreateRef<MontageProgram>();
			AnimationMontage loaded;
			std::string err;
			if (!preview)
			{
				std::vector<uint8_t> bytes;
				AssetType type{};
				if (!am.ReadAssetBytes(handle,bytes,&type) || type!=AssetType::AnimationMontage)
					return fail("Missing montage asset");
				if (!AnimationMontage::Decode({reinterpret_cast<const char*>(bytes.data()),bytes.size()},loaded,err))
					return fail(err);
				b->Source=handle;
				b->Revision=am.GetAssetImportRevision(handle);
			}
			if (!p->Compile(preview ? *preview : loaded,err)) return fail(err);
			b->Program=p;
			b->ProjectGeneration=am.GetProjectGeneration();
			b->Mesh=mesh.MeshHandle;
			if (!uint64_t(b->Mesh) || !CheckMontageClips(p->Asset,b->Mesh,b->Clips,err)) return fail(err.empty()?"Missing mesh":err);
			b->MeshRevision=am.GetAssetImportRevision(b->Mesh);
			b->Controller=a.ControllerHandle;
			AnimatorControllerAsset controller;
			if (uint64_t(b->Controller))
			{
				b->ControllerRevision=am.GetAssetImportRevision(b->Controller);
				auto bytes=am.ReadAssetBytes(b->Controller);
				if (!AnimatorControllerAssetCodec::Decode(bytes,controller,err) || controller.TargetKind!=AnimatorTargetKind::Skeletal)
					return fail("Invalid skeletal controller: "+err);
			}
			b->Implicit=controller.PoseNodes.empty();
			bool found=b->Implicit && p->Asset.SlotKey=="FullBody";
			auto rig=am.LoadSharedSkeleton(b->Mesh);
			if (!rig) return fail("Missing skeleton");
			int mask=-1;
			for (auto& n:controller.PoseNodes)
				if (n.Op==PoseOp::Slot && n.SlotKey==p->Asset.SlotKey)
				{
					found=true;
					if (!n.Bone.empty() && (mask=PoseSolver::Resolve(*rig,n.Bone))<0)
						return fail("Missing or ambiguous mask: "+n.Bone);
				}
			if (!found || (!b->Implicit && rt.DirectSkeletalOverrideActive)) return fail("Unavailable slot: "+p->Asset.SlotKey);
			for (size_t i=0;i<rig->Bones.size();++i)
				if (mask<0 || rig->IsDescendantOf(int(i),mask)) b->Mask.push_back(uint16_t(i));
			bound=b;
			if (!preview) cache[handle]=b;
		}
		auto id=player.Play(bound,start,priority,rate);
		if (id) ++rt.PoseRevision;
		return id;
	}
}
