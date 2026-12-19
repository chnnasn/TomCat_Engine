#pragma once
#include "TomCat/Asset/AnimationMontage.h"
#include "TomCat/Asset/SkeletonArtifact.h"
#include <deque>
#include <set>

namespace TomCat {
	struct AnimatorComponent;
	struct SkinnedMeshComponent;

	struct MontageBinding
	{
		Ref<const MontageProgram> Program;
		AssetHandle Source{0}, Mesh{0}, Controller{0};
		uint64_t Revision=0, MeshRevision=0, ControllerRevision=0, ProjectGeneration=0;
		std::vector<int> Clips;
		std::vector<uint16_t> Mask;
		bool Implicit = false;
		bool Current(const AnimatorComponent&, const SkinnedMeshComponent&) const;
	};

	struct MontagePlayer
	{
		using Kind = MontageProgram::Kind;
		enum class Reason { None, Completed, Interrupted, Stopped, Invalidated, Jumped };
		struct Event
		{
			Kind Type;
			Reason Exit;
			uint64_t Instance, Section, Iteration, Id;
			int64_t Tick;
			std::string Key;
		};
		struct Sample
		{
			Ref<const MontageBinding> Binding;
			int Clip=-1;
			float Seconds=0, Weight=0;
		};
		Ref<const MontageBinding> Binding;
		uint64_t Instance=0, Iteration=0, LastStep=~uint64_t(0);
		int Priority=0;
		double Rate=1, Fraction=0;
		size_t Index=0;
		int64_t Time=0, Age=0, FadeLeft=0, FadeLength=0;
		std::unordered_map<uint64_t,uint64_t> Routes;
		std::set<size_t> Windows;
		std::deque<Event> Events;
		Sample Tail;
		std::string Diagnostic;
		std::vector<BonePose> Buffer;
		bool Listening=false;

		uint64_t Play(Ref<const MontageBinding> binding, std::string_view start, int priority, double rate);
		bool Next(uint64_t id, std::string_view from, std::string_view to, std::string_view window={});
		bool Jump(uint64_t id, std::string_view name);
		bool Stop(uint64_t id, Reason reason=Reason::Stopped, int64_t fade=-1);
		void Advance(double seconds);
		void AdvanceTicks(int64_t ticks);
		void Apply(const SkeletonArtifact&, std::vector<BonePose>&, int root, std::string_view slot);
		const AnimationMontage::Section& Section() const { return Binding->Program->Asset.Sections[Index]; }
		uint64_t NextId() const;
		Sample Current() const;
	private:
		void Enter(size_t index);
		void Close(Reason reason);
		void Scan(int64_t from, int64_t through);
		void Emit(Kind kind, Reason reason, int64_t tick, const AnimationMontage::Notify* n=nullptr);
		void Fade(int64_t ticks);
	};

	bool CheckMontageClips(const AnimationMontage& asset, AssetHandle& owner, std::vector<int>& clips, std::string& error);
	uint64_t PlayMontage(AnimatorComponent&, const SkinnedMeshComponent&, AssetHandle, std::string_view start,
		int priority=0, double rate=1, const AnimationMontage* preview=nullptr);
}
