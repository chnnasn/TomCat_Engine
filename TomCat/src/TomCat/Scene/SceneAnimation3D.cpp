#include "tcpch.h"
#include "Scene.h"
#include "Entity.h"
#include "PoseSolver.h"
#include "MontagePlayer.h"
#include "AvatarBinding.h"
#include "TomCat/Scripting/ScriptEngine.h"
#include "TomCat/Asset/TimelineAsset.h"
#include "TomCat/Asset/BoneSampling.h"
#include "TomCat/Asset/Advanced2DAuthoringAssets.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Lighting/LightmapBaker.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/Renderer3D.h"
#include "TomCat/Scene/CharacterAnimationAdvanced.h"
#include <glm/gtc/matrix_transform.hpp>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_set>

namespace TomCat {
	struct AvatarRuntimeCache {
		const Model* ModelKey = nullptr;
		Ref<const SkeletonArtifact> Motion;
		uint64_t ImportRevision = 0, ClipRevision = 0;
		std::string Mapping;
		HumanoidAvatarAsset Source, Target;
		std::vector<std::pair<size_t,size_t>> Channels;
		std::vector<float> Weights;
		bool Valid = false;
	};

	namespace {
		AvatarRuntimeCache& BindControls(Animator3DComponent& a, const SkinnedMeshComponent& mesh)
		{
			auto& cache=a.AvatarCache;
			const auto& state=a.Runtime;
			if (cache && cache->ModelKey==mesh.Model.get() && cache->Motion==state.ExternalSkeleton
				&& cache->ImportRevision==mesh.ImportRevision && cache->ClipRevision==state.ClipRevision
				&& cache->Mapping==a.AvatarMapping) return *cache;
			cache=std::make_shared<AvatarRuntimeCache>();
			cache->ModelKey=mesh.Model.get();
			cache->ImportRevision=mesh.ImportRevision;
			cache->ClipRevision=state.ClipRevision;
			cache->Motion=state.ExternalSkeleton;
			cache->Mapping=a.AvatarMapping;
			if (cache->Motion) cache->Source=GuessAvatar(*cache->Motion);
			const auto& rig=mesh.Model->GetSkeleton();
			if (cache->Mapping.empty()) cache->Target=GuessAvatar(rig);
			else if (!cache->Target.DeserializeFromYaml(cache->Mapping)) {
				TC_Core_Warn("Invalid avatar mapping, using skeleton fallback");
				return *cache;
			}
			cache->Valid=BindAvatar(cache->Target,rig).Valid;
			if (!cache->Valid && !cache->Mapping.empty()) TC_Core_Warn("Avatar no longer matches the target skeleton");
			const auto& shapes=mesh.Model->GetMorphTargets();
			for (size_t i=0;i<cache->Target.Expressions.size();++i)
				for (size_t j=0;j<shapes.size() && j<256;++j)
					if (shapes[j].Name==cache->Target.Expressions[i].Target) {
						cache->Channels.emplace_back(i,j);
						break;
					}
			return *cache;
		}


#ifndef TC_PLATFORM_WEB
		// Low-latency persistent worker pool for parallel skeletal pose evaluation.
		// Main thread also participates in work stealing; zero heap allocations per frame.
		class AnimationWorkerPool
		{
		public:
			static AnimationWorkerPool& Get()
			{
				static AnimationWorkerPool pool;
				return pool;
			}

			template<typename Fn>
			void ParallelFor(size_t count, Fn&& fn)
			{
				if (count == 0) return;
				if (count < 4 || m_Workers.empty())
				{
					for (size_t i = 0; i < count; ++i) fn(i);
					return;
				}
				std::function<void(size_t)> job = std::ref(fn);
				{
					std::lock_guard lock(m_Mutex);
					m_Task = &job;
					m_Count = count;
					m_NextIndex.store(0, std::memory_order_relaxed);
					m_ActiveWorkers = m_Workers.size();
					++m_Generation;
					m_GenerationAtomic.store(m_Generation, std::memory_order_release);
				}
				m_WorkCV.notify_all();

				// Main thread participates in stealing tasks immediately.
				for (;;)
				{
					const size_t idx = m_NextIndex.fetch_add(1, std::memory_order_relaxed);
					if (idx >= count) break;
					job(idx);
				}

				std::unique_lock lock(m_Mutex);
				m_DoneCV.wait(lock, [this]() { return m_ActiveWorkers == 0; });
				m_Task = nullptr;
				m_Count = 0;
			}

		private:
			AnimationWorkerPool()
			{
				const uint32_t hw = std::thread::hardware_concurrency();
				const uint32_t workerCount = hw > 1 ? std::min<uint32_t>(hw - 1u, 7u) : 0u;
				m_Workers.reserve(workerCount);
				for (uint32_t i = 0; i < workerCount; ++i)
					m_Workers.emplace_back([this]() { WorkerLoop(); });
			}

			~AnimationWorkerPool()
			{
				{
					std::lock_guard lock(m_Mutex);
					m_Stop = true;
					++m_Generation;
					m_GenerationAtomic.store(m_Generation, std::memory_order_release);
				}
				m_WorkCV.notify_all();
				for (auto& t : m_Workers)
					if (t.joinable()) t.join();
			}

			void WorkerLoop()
			{
				uint64_t seenGen = 0;
				for (;;)
				{
					std::function<void(size_t)>* task = nullptr;
					size_t count = 0;
					// Brief spin before sleeping keeps Stage A -> Stage C wakeup under 1us.
					for (int spin = 0; spin < 2000; ++spin)
					{
						if (m_GenerationAtomic.load(std::memory_order_acquire) != seenGen) break;
						std::this_thread::yield();
					}
					{
						std::unique_lock lock(m_Mutex);
						m_WorkCV.wait(lock, [this, seenGen]() { return m_Generation != seenGen; });
						seenGen = m_Generation;
						if (m_Stop) return;
						task = m_Task;
						count = m_Count;
					}
					if (task)
					{
						for (;;)
						{
							const size_t idx = m_NextIndex.fetch_add(1, std::memory_order_relaxed);
							if (idx >= count) break;
							(*task)(idx);
						}
					}
					{
						std::lock_guard lock(m_Mutex);
						if (--m_ActiveWorkers == 0)
							m_DoneCV.notify_one();
					}
				}
			}

			std::vector<std::thread> m_Workers;
			std::mutex m_Mutex;
			std::condition_variable m_WorkCV;
			std::condition_variable m_DoneCV;
			std::function<void(size_t)>* m_Task = nullptr;
			size_t m_Count = 0;
			std::atomic<size_t> m_NextIndex{ 0 };
			std::atomic<uint64_t> m_GenerationAtomic{ 0 };
			size_t m_ActiveWorkers = 0;
			uint64_t m_Generation = 0;
			bool m_Stop = false;
		};
#endif

		template<typename Fn>
		void RunAnimationParallel(size_t count, Fn&& fn)
		{
#ifndef TC_PLATFORM_WEB
			AnimationWorkerPool::Get().ParallelFor(count, std::forward<Fn>(fn));
#else
			for (size_t i = 0; i < count; ++i) fn(i);
#endif
		}

		AnimationLODTier ComputeAnimationLODTier(float distance)
		{
			if (distance <= 10.0f) return AnimationLODTier::Full;
			if (distance <= 25.0f) return AnimationLODTier::Reduced30Hz;
			if (distance <= 50.0f) return AnimationLODTier::Low15Hz;
			return AnimationLODTier::Distant10Hz;
		}

		float AnimationLODInterval(AnimationLODTier tier)
		{
			switch (tier)
			{
			case AnimationLODTier::Full:        return 0.0f;
			case AnimationLODTier::Reduced30Hz: return 1.0f / 30.0f;
			case AnimationLODTier::Low15Hz:     return 1.0f / 15.0f;
			case AnimationLODTier::Distant10Hz: return 1.0f / 7.5f;
			}
			return 0.0f;
		}

		float ClipTime(const SkeletonArtifact& rig, int index, float time, bool loop)
		{
			if (index < 0 || size_t(index) >= rig.Clips.size())
				return 0.0f;
			const float duration = rig.Clips[index].Duration;
			return duration > 0.0f && loop
				? std::fmod(std::max(0.0f, time), duration)
				: std::clamp(time, 0.0f, duration);
		}

		using ResolvedSkeletalMotion = AnimationScratchBuffer::ResolvedClipEntry;

		ResolvedSkeletalMotion ResolveSkeletalClipAssetOrName(
			const SkeletonArtifact& baseRig,
			AssetHandle meshHandle,
			AssetHandle clipHandle,
			const std::string& clipName,
			AssetHandle& cachedCheckedClip,
			AssetHandle& cachedClipOwner,
			uint64_t& cachedClipRevision,
			std::string& cachedResolvedName,
			Ref<const SkeletonArtifact>& cachedExternalSkeleton)
		{
			auto& assets = AssetManager::Get();
			const uint64_t clipAssetRev = uint64_t(clipHandle)
				? assets.GetAssetImportRevision(clipHandle) : 0ULL;
			if (uint64_t(clipHandle)
				&& (cachedCheckedClip != clipHandle || cachedClipRevision != clipAssetRev))
			{
				cachedClipOwner = AssetHandle(0);
				cachedResolvedName.clear();
				assets.ResolveRigChild(clipHandle, AssetType::SkeletalClip,
					cachedClipOwner, cachedResolvedName);
				cachedCheckedClip = clipHandle;
				cachedClipRevision = clipAssetRev;
				cachedExternalSkeleton.reset();
				if (uint64_t(cachedClipOwner) && cachedClipOwner != meshHandle)
					cachedExternalSkeleton = assets.LoadSharedSkeleton(cachedClipOwner);
			}
			else if (!uint64_t(clipHandle) && cachedExternalSkeleton)
			{
				cachedExternalSkeleton.reset();
				cachedCheckedClip = AssetHandle(0);
				cachedClipOwner = AssetHandle(0);
				cachedResolvedName.clear();
			}

			const bool unresolvedExternal = uint64_t(clipHandle) != 0
				&& cachedClipOwner != meshHandle && !cachedExternalSkeleton;
			const bool useExternal = uint64_t(clipHandle) != 0
				&& cachedClipOwner != meshHandle && cachedExternalSkeleton != nullptr;
			const SkeletonArtifact& activeRig = useExternal ? *cachedExternalSkeleton : baseRig;
			const std::string& name = uint64_t(clipHandle) ? cachedResolvedName : clipName;
			const int current = unresolvedExternal ? -1
				: ((name.empty() && !activeRig.Clips.empty()) ? 0 : activeRig.FindClip(name));

			ResolvedSkeletalMotion result;
			result.Rig = &activeRig;
			result.ExternalOwner = useExternal ? cachedExternalSkeleton : Ref<const SkeletonArtifact>{};
			result.ClipIndex = current;
			result.External = useExternal;
			result.Valid = (current >= 0 && size_t(current) < activeRig.Clips.size());
			return result;
		}

		ResolvedSkeletalMotion ResolveMotionRefForSkeleton(
			const SkeletonArtifact& baseRig,
			AssetHandle meshHandle,
			const AnimatorMotionRef& motion)
		{
			ResolvedSkeletalMotion result;
			if (motion.IsEmpty())
				return result;

			if (motion.Kind == AnimatorMotionKind::SkeletalClipAsset && uint64_t(motion.Asset) != 0)
			{
				auto& assets = AssetManager::Get();
				AssetHandle owner(0);
				std::string resolvedName;
				assets.ResolveRigChild(motion.Asset, AssetType::SkeletalClip, owner, resolvedName);
				if (uint64_t(owner) != 0 && owner != meshHandle)
				{
					result.ExternalOwner = assets.LoadSharedSkeleton(owner);
					if (!result.ExternalOwner)
						return result;
					result.Rig = result.ExternalOwner.get();
					result.External = true;
				}
				else if (uint64_t(owner) == uint64_t(meshHandle))
				{
					result.Rig = &baseRig;
				}
				else
				{
					return result;
				}
				const int idx = (resolvedName.empty() && !result.Rig->Clips.empty())
					? 0 : result.Rig->FindClip(resolvedName);
				result.ClipIndex = idx;
				result.Valid = (idx >= 0 && size_t(idx) < result.Rig->Clips.size());
				return result;
			}

			if (motion.Kind == AnimatorMotionKind::SkeletalClipName || !motion.Name.empty())
			{
				result.Rig = &baseRig;
				const int idx = (motion.Name.empty() && !baseRig.Clips.empty())
					? 0 : baseRig.FindClip(motion.Name);
				result.ClipIndex = idx;
				result.Valid = (idx >= 0 && size_t(idx) < baseRig.Clips.size());
				return result;
			}
			return result;
		}

		// Compile-time binding of all graph clip references, blend tree leaves,
		// and pose node bone masks against the live skeleton. Runs only when the
		// graph, skeleton, mesh handle, or asset import revision changes.
		void EnsureCompiledSkeletalBinding(
			AnimationScratchBuffer& scratch,
			const CompiledAnimatorGraph& graph,
			const SkeletonArtifact& rig,
			AssetHandle meshHandle,
			std::vector<AnimatorComponent::State::LayerState>* layers)
		{
			const uint64_t importRev = AssetManager::Get().GetImportRevision();
			const bool needsRebind = (scratch.BoundGraph != &graph
				|| scratch.BoundRig != &rig
				|| scratch.BoundMeshHandle != meshHandle
				|| scratch.BoundImportRevision != importRev);
			if (!needsRebind && (!layers || layers->size() == graph.PoseProgram.size()))
				return;

			scratch.BoundGraph = &graph;
			scratch.BoundRig = &rig;
			scratch.BoundMeshHandle = meshHandle;
			scratch.BoundImportRevision = importRev;

			scratch.StateClips.resize(graph.States.size());
			for (size_t i = 0; i < graph.States.size(); ++i)
			{
				const auto& m = graph.States[i].Motion;
				if (m.Kind == AnimatorMotionKind::SkeletalClipAsset || m.Kind == AnimatorMotionKind::SkeletalClipName)
					scratch.StateClips[i] = ResolveMotionRefForSkeleton(rig, meshHandle, m);
				else
					scratch.StateClips[i] = {};
			}

			scratch.BlendTreeChildClips.resize(graph.BlendTreeList.size());
			for (size_t ti = 0; ti < graph.BlendTreeList.size(); ++ti)
			{
				const auto& tree = graph.BlendTreeList[ti];
				auto& arr = scratch.BlendTreeChildClips[ti];
				for (size_t ci = 0; ci < 32; ++ci)
				{
					if (ci < tree.Children.size() && tree.Children[ci].TreeId == 0)
					{
						const auto& child = tree.Children[ci];
						const auto kind = uint64_t(child.ClipHandle)
							? AnimatorMotionKind::SkeletalClipAsset
							: AnimatorMotionKind::SkeletalClipName;
						arr[ci] = ResolveMotionRefForSkeleton(rig, meshHandle, { kind, child.ClipHandle, child.ClipName });
					}
					else
					{
						arr[ci] = {};
					}
				}
			}

			scratch.PoseNodeClips.resize(graph.PoseProgram.size());
			for (size_t i = 0; i < graph.PoseProgram.size(); ++i)
			{
				const auto& n = graph.PoseProgram[i];
				if (n.Op == PoseOp::Clip)
				{
					const auto kind = uint64_t(n.Asset)
						? AnimatorMotionKind::SkeletalClipAsset
						: AnimatorMotionKind::SkeletalClipName;
					scratch.PoseNodeClips[i] = ResolveMotionRefForSkeleton(rig, meshHandle, { kind, n.Asset, n.Clip });
				}
				else
				{
					scratch.PoseNodeClips[i] = {};
				}
			}

			if (layers)
			{
				const size_t nCount = graph.PoseProgram.size();
				if (layers->size() != nCount)
				{
					layers->clear();
					layers->resize(nCount);
				}
				for (size_t i = 0; i < nCount; ++i)
				{
					const auto& n = graph.PoseProgram[i];
					auto& layer = (*layers)[i];
					layer.Root = PoseSolver::Resolve(rig, n.Bone);
					layer.Middle = PoseSolver::Resolve(rig, n.Middle);
					layer.Tip = PoseSolver::Resolve(rig, n.Tip);
					layer.Mask.clear();
					layer.BoneWeights.clear();
					layer.InvalidMask = false;
					if (!n.AvatarMask.empty())
					{
						// Resolve names once on binding. The closest explicit ancestor wins.
						std::vector<float> rules(rig.Bones.size(), -1.f);
						for (const auto& rule : n.AvatarMask)
						{
							int bone = PoseSolver::Resolve(rig, rule.Bone);
							if (bone < 0 || rules[bone] >= 0) { layer.InvalidMask = true; break; }
							rules[bone] = rule.Weight;
						}
						layer.BoneWeights.resize(rules.size(), 1.f);
						for (size_t b = 0; b < rules.size(); ++b)
						{
							int parent = int(b);
							for (size_t depth = 0; depth < rules.size() && size_t(parent) < rules.size(); ++depth)
							{
								if (rules[parent] >= 0) { layer.BoneWeights[b] = rules[parent]; break; }
								parent = rig.Bones[parent].Parent;
							}
						}
					}
					if ((n.Op == PoseOp::LayerMask || n.Op == PoseOp::Additive) && !n.Bone.empty() && layer.Root >= 0)
					{
						for (size_t b = 0; b < rig.Bones.size(); ++b)
							if (rig.IsDescendantOf(int(b), layer.Root))
								layer.Mask.push_back(uint16_t(b));
					}
				}
			}
		}

		bool ResolveSkinnedMeshSkeleton(SkinnedMeshComponent& mesh)
		{
			if (!mesh.Model || mesh.Model->GetSkeleton().Bones.empty())
				return false;
			if (uint64_t(mesh.Skeleton))
			{
				auto& assets = AssetManager::Get();
				if (mesh.CheckedSkeleton != mesh.Skeleton
					|| mesh.SkeletonRevision != assets.GetImportRevision())
				{
					std::string name;
					assets.ResolveRigChild(mesh.Skeleton, AssetType::Skeleton,
						mesh.SkeletonOwner, name);
					mesh.CheckedSkeleton = mesh.Skeleton;
					mesh.SkeletonRevision = assets.GetImportRevision();
				}
				if (mesh.SkeletonOwner != mesh.MeshHandle)
					return false;
			}
			return true;
		}

		void BlendPose(std::vector<BonePose>& base, const std::vector<BonePose>& target, float weight)
		{
			const size_t count = std::min(base.size(), target.size());
			for (size_t i = 0; i < count; ++i)
			{
				base[i].Translation = glm::mix(base[i].Translation, target[i].Translation, weight);
				base[i].Scale = glm::mix(base[i].Scale, target[i].Scale, weight);
				base[i].Rotation = glm::normalize(glm::slerp(base[i].Rotation, target[i].Rotation, weight));
			}
		}

		void EvaluateSkeletalPose(SkinnedMeshComponent& mesh, Animator3DComponent* a,
			Scene* scene = nullptr, UUID ownerId = UUID(0))
		{
			const auto& rig = mesh.Model->GetSkeleton();
			thread_local std::vector<BonePose> fallbackPose;
			std::vector<BonePose>& pose = a ? a->Runtime.Scratch.BasePose : fallbackPose;
			if (a && a->Enabled)
			{
				auto& state = a->Runtime;
				auto* controls = (a->EnableHumanoidRetargeting || !a->AvatarMapping.empty()) ? &BindControls(*a,mesh) : nullptr;
				auto& scratch = state.Scratch;
				const bool useGraph = (state.Graph.Graph != nullptr
					&& state.Graph.Graph->TargetKind == AnimatorTargetKind::Skeletal
					&& state.Graph.Initialized);

				if (useGraph)
				{
					const ResolvedSkeletalMotion dst = ResolveMotionRefForSkeleton(
						rig, mesh.MeshHandle, state.Graph.ActiveMotion);
					if (dst.Valid)
					{
						const float t = ClipTime(*dst.Rig, dst.ClipIndex,
							static_cast<float>(state.Graph.Clock.LoopTime), state.Graph.ActiveLoop);
						if (dst.External)
							rig.SampleFrom(*dst.Rig, dst.ClipIndex, t, pose);
						else
							rig.Sample(dst.ClipIndex, t, pose);
					}
					else
					{
						rig.Sample(-1, 0.0f, pose);
					}

					if (state.Graph.TransitionActive && state.Graph.TransitionBlendDuration > 0.0)
					{
						const ResolvedSkeletalMotion src = ResolveMotionRefForSkeleton(
							rig, mesh.MeshHandle, state.Graph.TransitionSourceMotion);
						if (src.Valid)
						{
							auto& from = scratch.TransitionPose;
							const float srcT = ClipTime(*src.Rig, src.ClipIndex,
								static_cast<float>(state.Graph.TransitionSourceClock.LoopTime),
								state.Graph.TransitionSourceLoop);
							if (src.External)
								rig.SampleFrom(*src.Rig, src.ClipIndex, srcT, from);
							else
								rig.Sample(src.ClipIndex, srcT, from);
							const float mix = static_cast<float>(std::clamp(
								state.Graph.TransitionBlendElapsed / state.Graph.TransitionBlendDuration,
								0.0, 1.0));
							for (size_t i = 0; i < pose.size() && i < from.size(); ++i)
							{
								pose[i].Translation = glm::mix(from[i].Translation, pose[i].Translation, mix);
								pose[i].Scale = glm::mix(from[i].Scale, pose[i].Scale, mix);
								pose[i].Rotation = glm::normalize(glm::slerp(from[i].Rotation, pose[i].Rotation, mix));
							}
						}
					}
				}
				else
				{
					const bool useExternal = state.ExternalSkeleton != nullptr && state.CurrentRig == state.ExternalSkeleton.get();
					const SkeletonArtifact& activeRig = useExternal ? *state.ExternalSkeleton : rig;
					if (useExternal)
					{
						bool retargeted = false;
						if (a->EnableHumanoidRetargeting && controls && controls->Valid && !activeRig.Bones.empty() && !rig.Bones.empty())
						{
							const auto& srcAv=controls->Source;
							const auto& dstAv=controls->Target;
							std::vector<BonePose> srcPose;
							activeRig.Sample(state.Current, ClipTime(activeRig, state.Current, state.Time, a->Loop), srcPose);
							HumanoidPoseFrame srcFrame;
							for (size_t hb = 0; hb < static_cast<size_t>(HumanoidBone::Count); ++hb)
							{
								const int32_t sIdx = srcAv.Mappings[hb].SourceBoneIndex;
								if (sIdx >= 0 && static_cast<size_t>(sIdx) < srcPose.size())
								{
									srcFrame.LocalRotations[hb] = srcPose[sIdx].Rotation;
									if (hb == static_cast<size_t>(HumanoidBone::Hips))
										srcFrame.RootTranslation = srcPose[sIdx].Translation;
								}
							}
							const RetargetResult ret = HumanoidRetargeter::RetargetFrame(srcAv, dstAv, srcFrame);
							if (ret.Succeeded)
							{
								rig.Sample(-1, 0.0f, pose);
								for (size_t hb = 0; hb < static_cast<size_t>(HumanoidBone::Count); ++hb)
								{
									const int32_t dIdx = dstAv.Mappings[hb].SourceBoneIndex;
									if (dIdx >= 0 && static_cast<size_t>(dIdx) < pose.size())
									{
										pose[dIdx].Rotation = ret.Pose.LocalRotations[hb];
										if (hb == static_cast<size_t>(HumanoidBone::Hips))
											pose[dIdx].Translation = ret.Pose.RootTranslation;
									}
								}
								retargeted = true;
							}
						}
						if (!retargeted)
							rig.SampleFrom(activeRig, state.Current, ClipTime(activeRig, state.Current, state.Time, a->Loop), pose);
					}
					else
						rig.Sample(state.Current, ClipTime(rig, state.Current, state.Time, a->Loop), pose);

					if (state.Previous >= 0 && state.BlendTime < a->BlendDuration && a->BlendDuration > 0.0f)
					{
						auto& from = scratch.TransitionPose;
						const SkeletonArtifact& prevRig = state.PreviousSkeleton ? *state.PreviousSkeleton : rig;
						if (&prevRig == &rig)
							rig.Sample(state.Previous, ClipTime(rig, state.Previous, state.PreviousTime, a->Loop), from);
						else
							rig.SampleFrom(prevRig, state.Previous, ClipTime(prevRig, state.Previous, state.PreviousTime, a->Loop), from);
						const float mix = state.BlendTime / a->BlendDuration;
						for (size_t i = 0; i < pose.size() && i < from.size(); ++i)
						{
							pose[i].Translation = glm::mix(from[i].Translation, pose[i].Translation, mix);
							pose[i].Scale = glm::mix(from[i].Scale, pose[i].Scale, mix);
							pose[i].Rotation = glm::normalize(glm::slerp(from[i].Rotation, pose[i].Rotation, mix));
						}
					}
					else
					{
						state.Previous = -1;
						state.PreviousSkeleton.reset();
					}
				}

				// Step 2: Optional AvatarMask single-layer overlay (upper-body aiming/reloading).
				auto& ov = state.Overlay;
				if (ov.Weight > 0.001f && (uint64_t(ov.Clip) || !ov.ClipName.empty()))
				{
					const ResolvedSkeletalMotion ovMotion = ResolveSkeletalClipAssetOrName(
						rig, mesh.MeshHandle, ov.Clip, ov.ClipName,
						ov.CheckedClip, ov.ClipOwner, ov.ClipRevision,
						ov.ResolvedClipName, ov.ExternalSkeleton);
					const int maskRoot = ov.MaskRootBone.empty() ? -1 : rig.FindBone(ov.MaskRootBone);
					const bool validMask = ov.MaskRootBone.empty() || maskRoot >= 0;
					if (ovMotion.Valid && validMask)
					{
						auto& ovPose = scratch.OverlayPose;
						const float ovTime = ClipTime(*ovMotion.Rig, ovMotion.ClipIndex, ov.Time, ov.Loop);
						if (ovMotion.External)
							rig.SampleFrom(*ovMotion.Rig, ovMotion.ClipIndex, ovTime, ovPose);
						else
							rig.Sample(ovMotion.ClipIndex, ovTime, ovPose);
						const float w = std::clamp(ov.Weight, 0.0f, 1.0f);
						for (size_t i = 0; i < pose.size() && i < ovPose.size(); ++i)
						{
							if (maskRoot >= 0 && !rig.IsDescendantOf(int(i), maskRoot))
								continue;
							pose[i].Translation = glm::mix(pose[i].Translation, ovPose[i].Translation, w);
							pose[i].Scale = glm::mix(pose[i].Scale, ovPose[i].Scale, w);
							pose[i].Rotation = glm::normalize(glm::slerp(pose[i].Rotation, ovPose[i].Rotation, w));
						}
					}
				}

				// Step 3: Procedural bone rotation overrides (Aim / LookAt).
				for (const auto& bo : state.BoneOverrides)
				{
					const int boneIdx = rig.FindBone(bo.BoneName);
					if (boneIdx < 0 || size_t(boneIdx) >= pose.size())
						continue;
					const float qLenSq = glm::dot(bo.Rotation, bo.Rotation);
					if (!std::isfinite(qLenSq) || qLenSq < 1e-6f)
						continue;
					const glm::quat unitOverride = glm::normalize(bo.Rotation);
					const float w = std::clamp(bo.Weight, 0.0f, 1.0f);
					const glm::quat targetRot = bo.Additive
						? glm::normalize(unitOverride * pose[boneIdx].Rotation)
						: unitOverride;
					pose[boneIdx].Rotation = glm::normalize(glm::slerp(pose[boneIdx].Rotation, targetRot, w));
				}

				if (controls && controls->Valid && state.CurrentLODTier!=AnimationLODTier::Distant10Hz) {
					const bool hasEntityGoal = scene && static_cast<uint64_t>(ownerId) != 0
						&& std::any_of(controls->Target.Goals.begin(), controls->Target.Goals.end(),
							[](const LimbGoal& g) { return g.Weight > 0.0f && g.TargetEntityId != 0; });
					if (hasEntityGoal) {
						HumanoidAvatarAsset resolved = controls->Target;
						const glm::mat4 ownerWorld = scene->GetRuntimeRenderTransform(ownerId);
						if (std::abs(glm::determinant(ownerWorld)) > 1e-7f) {
							const glm::mat4 invOwner = glm::inverse(ownerWorld);
							for (auto& g : resolved.Goals) {
								if (g.Weight <= 0.0f || g.TargetEntityId == 0) continue;
								Entity targetEnt = scene->FindEntityByUUID(UUID(g.TargetEntityId));
								if (!targetEnt || !scene->IsActiveInHierarchy(targetEnt)) {
									g.Weight = 0.0f; // Graceful fade/disable if target entity was unloaded.
									continue;
								}
								const glm::mat4 targetWorld = scene->GetRuntimeRenderTransform(UUID(g.TargetEntityId));
								const glm::vec3 worldPt = glm::vec3(targetWorld * glm::vec4(g.LocalOffset, 1.0f));
								g.Target = glm::vec3(invOwner * glm::vec4(worldPt, 1.0f));
							}
						}
						SolveAvatarGoals(resolved,rig,pose);
					} else {
						SolveAvatarGoals(controls->Target,rig,pose);
					}
				}
				state.EvaluatedPoseRevision = state.PoseRevision;
				++state.PoseEvaluations;
			}
			else
			{
				rig.Sample(-1, 0.0f, pose);
			}

			if (!mesh.Palette)
				mesh.Palette = CreateRef<std::vector<glm::mat4>>();
			rig.Matrices(pose, mesh.Bones, *mesh.Palette);
		}

		void SynchronizeAnimator3DState(Animator3DComponent& a, SkinnedMeshComponent* mesh,
			float delta, bool advanceClock)
		{
			auto& state = a.Runtime;
			const Model* modelPtr = mesh ? mesh->Model.get() : nullptr;
			const bool hasRig = (mesh && mesh->Model && !mesh->Model->GetSkeleton().Bones.empty());

			if (modelPtr != state.ModelIdentity)
			{
				state.CheckedClip = AssetHandle(0);
				state.Overlay.CheckedClip = AssetHandle(0);
				state.ModelIdentity = modelPtr;
				state.Previous = -1;
				state.PreviousSkeleton.reset();
				state.Scratch.InvalidateBindings();
				++state.PoseRevision;
			}

			if (state.Graph.Graph && state.Graph.Graph->TargetKind == AnimatorTargetKind::Skeletal)
			{
				if (hasRig)
				{
					const SkeletonArtifact& baseRig = mesh->Model->GetSkeleton();
					const AssetHandle meshHandle = mesh->MeshHandle;
					auto query = [&](const AnimatorMotionRef& motion) -> AnimatorMotionMetrics
					{
						AnimatorMotionMetrics metrics;
						const ResolvedSkeletalMotion resolved = ResolveMotionRefForSkeleton(baseRig, meshHandle, motion);
						if (!resolved.Valid)
							return metrics;
						metrics.Playable = true;
						metrics.DurationSeconds = static_cast<double>(resolved.Rig->Clips[resolved.ClipIndex].Duration);
						metrics.DefaultLoop = a.Loop;
						metrics.ResolvedIndex = static_cast<uint32_t>(resolved.ClipIndex);
						return metrics;
					};
					const AnimatorLoopOverride loopOverride = a.Loop
						? AnimatorLoopOverride::Loop : AnimatorLoopOverride::Once;
					if (!state.Graph.Initialized)
					{
						AnimatorCore::Initialize(state.Graph, a.Enabled, a.Playing, {}, loopOverride, query);
						++state.PoseRevision;
					}
					if (advanceClock && a.Playing && delta > 0.0f)
					{
						if (AnimatorCore::Tick(state.Graph, static_cast<double>(delta),
							std::clamp(a.Speed, 0.0f, 100.0f), loopOverride, query))
							++state.PoseRevision;
					}
					const ResolvedSkeletalMotion active = ResolveMotionRefForSkeleton(
						baseRig, meshHandle, state.Graph.ActiveMotion);
					state.ExternalSkeleton = active.ExternalOwner;
					state.CurrentRig = active.Valid ? active.Rig : &baseRig;
					state.Current = active.Valid ? active.ClipIndex : -1;
					state.Time = static_cast<float>(state.Graph.Clock.CumulativeSeconds);
					state.AppliedRestart = state.Graph.Clock.RestartEpoch;
				}
				if (advanceClock && a.Playing && delta > 0.0f && state.Overlay.Weight > 0.0f)
				{
					state.Overlay.Time += delta * std::clamp(state.Overlay.Speed, 0.0f, 100.0f);
					++state.PoseRevision;
				}
				return;
			}

			if (hasRig)
			{
				const SkeletonArtifact& rig = mesh->Model->GetSkeleton();
				const Ref<const SkeletonArtifact> prevActiveSkeleton = state.ExternalSkeleton;
				const ResolvedSkeletalMotion resolved = ResolveSkeletalClipAssetOrName(
					rig, mesh->MeshHandle, a.Clip, a.ClipName,
					state.CheckedClip, state.ClipOwner, state.ClipRevision,
					state.ResolvedClipName, state.ExternalSkeleton);
				const SkeletonArtifact* activeRigPtr = resolved.Rig ? resolved.Rig : &rig;
				const int current = resolved.ClipIndex;
				if (state.CurrentRig == nullptr)
				{
					state.CurrentRig = activeRigPtr;
					state.Current = current;
					state.Previous = -1;
					state.PreviousSkeleton.reset();
					state.AppliedRestart = state.Restart;
					++state.PoseRevision;
				}
				else if (state.Current != current || state.CurrentRig != activeRigPtr
					|| state.Restart != state.AppliedRestart)
				{
					state.Previous = state.Current;
					state.PreviousSkeleton = prevActiveSkeleton;
					state.PreviousTime = state.Time;
					state.Current = current;
					state.CurrentRig = activeRigPtr;
					state.Time = 0.0f;
					state.BlendTime = 0.0f;
					state.AppliedRestart = state.Restart;
					++state.PoseRevision;
				}
			}

			if (advanceClock && a.Playing && delta > 0.0f)
			{
				const float step = delta * std::clamp(a.Speed, 0.0f, 100.0f);
				state.Time += step;
				state.PreviousTime += step;
				state.BlendTime += delta;
				if (state.Overlay.Weight > 0.0f)
					state.Overlay.Time += delta * std::clamp(state.Overlay.Speed, 0.0f, 100.0f);
				++state.PoseRevision;
			}
		}

		void HydrateUnifiedSkeletalController(AnimatorComponent& a)
		{
			auto& rt = a.Runtime;
			if (static_cast<uint64_t>(a.ControllerHandle) == 0)
				return;
			auto& assets = AssetManager::Get();
			const uint64_t ctrlRev = assets.GetAssetImportRevision(a.ControllerHandle);
			if (rt.BoundController == a.ControllerHandle && rt.BoundControllerRevision == ctrlRev && rt.Graph.Graph)
			{
				if (rt.BoundDependencyRevision != assets.GetImportRevision())
				{
					rt.BoundDependencyRevision = assets.GetImportRevision();
					rt.Scratch.InvalidateBindings();
					++rt.PoseRevision;
				}
				return;
			}

			std::vector<uint8_t> bytes;
			AssetType type = AssetType::None;
			AnimatorControllerAsset controller;
			std::string err;
			if (!assets.ReadAssetBytes(a.ControllerHandle, bytes, &type)
				|| type != AssetType::AnimatorController
				|| !AnimatorControllerAssetCodec::Decode(bytes, controller, err)
				|| controller.TargetKind != AnimatorTargetKind::Skeletal)
			{
				rt.Graph.LastDiagnostic = err.empty()
					? "Skeletal Animator Controller is missing, invalid, or wrong TargetKind" : err;
				return;
			}
			auto build = controller.BuildGraph(ctrlRev);
			const auto depRev = assets.GetImportRevision();
			build.DependencyRevision = depRev;
			const AnimatorGraphCache::Key key{
				static_cast<uint64_t>(a.ControllerHandle), build.SchemaVersion, ctrlRev, depRev
			};
			Ref<const CompiledAnimatorGraph> compiled = AnimatorGraphCache::Find(key);
			if (!compiled)
			{
				auto fresh = CreateRef<CompiledAnimatorGraph>();
				if (!CompiledAnimatorGraph::Compile(build, *fresh, err))
				{
					rt.Graph.LastDiagnostic = err;
					return;
				}
				AnimatorGraphCache::Store(key, fresh);
				compiled = std::move(fresh);
			}
			if (rt.Graph.Graph != compiled)
			{
				AnimatorCore::BindGraph(rt.Graph, compiled);
				rt.Layers.clear();
				rt.Scratch.InvalidateBindings();
				++rt.PoseRevision;
			}
			rt.Graph.ClipOverrides = a.ClipOverrides;
			rt.BoundController = a.ControllerHandle;
			rt.BoundControllerRevision = ctrlRev;
			rt.BoundDependencyRevision = depRev;
		}

		void SynchronizeUnifiedSkeletalAnimator(AnimatorComponent& a, SkinnedMeshComponent* mesh,
			float delta, bool advanceClock)
		{
			auto& state = a.Runtime;
			const Model* modelPtr = mesh ? mesh->Model.get() : nullptr;
			const bool hasRig = (mesh && mesh->Model && !mesh->Model->GetSkeleton().Bones.empty());

			if (modelPtr != state.ModelIdentity)
			{
				state.Layers.clear();
				state.CheckedClip = AssetHandle(0);
				state.Overlay.CheckedClip = AssetHandle(0);
				state.ModelIdentity = modelPtr;
				state.Previous = -1;
				state.PreviousSkeleton.reset();
				state.Scratch.InvalidateBindings();
				++state.PoseRevision;
			}

			HydrateUnifiedSkeletalController(a);

			auto& instance = state.Graph;
			if (instance.Graph && hasRig)
			{
				const auto& rig = mesh->Model->GetSkeleton();
				if (state.CurrentRig && state.CurrentRig != &rig && !state.ExternalSkeleton)
				{
					state.Layers.clear();
					state.Scratch.InvalidateBindings();
				}
				EnsureCompiledSkeletalBinding(state.Scratch, *instance.Graph, rig, mesh->MeshHandle, &state.Layers);
				const auto& program = instance.Graph->PoseProgram;
				const auto& compiled = instance.Graph->CompiledPoseProgram;
				if (!program.empty())
				{
					const float clampedSpeed = std::clamp(a.Speed, 0.f, 100.f);
					const bool tickLayerClock = advanceClock && !instance.Paused && !instance.Stopped;
					for (size_t i = 0; i < program.size(); ++i)
					{
						const auto& n = program[i];
						const auto& cn = compiled[i];
						auto& layer = state.Layers[i];
						if (n.Op == PoseOp::OneShot && cn.ParameterIndex < instance.Parameters.size())
						{
							const bool active = instance.Parameters[cn.ParameterIndex].BoolValue;
							if (active && !layer.Trigger) layer.Time = 0;
							layer.Trigger = active;
						}
						if (tickLayerClock)
							layer.Time += delta * n.Speed * clampedSpeed;
					}
					if (advanceClock) ++state.PoseRevision;
				}
			}

			const bool loopDefault = (a.LoopOverride != AnimatorLoopOverride::Once);
			const bool useGraph = !state.DirectSkeletalOverrideActive
				&& state.Graph.Graph != nullptr
				&& state.Graph.Graph->TargetKind == AnimatorTargetKind::Skeletal;

			if (useGraph)
			{
				if (hasRig)
				{
					const SkeletonArtifact& baseRig = mesh->Model->GetSkeleton();
					const AssetHandle meshHandle = mesh->MeshHandle;
					auto query = [&](const AnimatorMotionRef& motion) -> AnimatorMotionMetrics
					{
						AnimatorMotionMetrics metrics;
						if (motion.Kind == AnimatorMotionKind::BlendTree && state.Graph.Graph)
						{
							auto it = state.Graph.Graph->IdToBlendTreeIndex.find(motion.EntryId);
							if (it != state.Graph.Graph->IdToBlendTreeIndex.end())
							{
								metrics.Playable = true;
								metrics.DurationSeconds = state.Graph.Graph->BlendTreeList[it->second].CycleSeconds;
								metrics.DefaultLoop = loopDefault;
								metrics.ResolvedIndex = it->second;
								return metrics;
							}
						}
						if (state.Graph.ClipOverrides.empty() && state.Graph.CurrentStateIndex < state.Scratch.StateClips.size())
						{
							const auto& st = state.Graph.Graph->States[state.Graph.CurrentStateIndex];
							if (st.Motion == motion && state.Scratch.StateClips[state.Graph.CurrentStateIndex].Valid)
							{
								const auto& c = state.Scratch.StateClips[state.Graph.CurrentStateIndex];
								metrics.Playable = true;
								metrics.DurationSeconds = static_cast<double>(c.Rig->Clips[c.ClipIndex].Duration);
								metrics.DefaultLoop = loopDefault;
								metrics.ResolvedIndex = static_cast<uint32_t>(c.ClipIndex);
								return metrics;
							}
						}
						const ResolvedSkeletalMotion resolved = ResolveMotionRefForSkeleton(baseRig, meshHandle, motion);
						if (!resolved.Valid) return metrics;
						metrics.Playable = true;
						metrics.DurationSeconds = static_cast<double>(resolved.Rig->Clips[resolved.ClipIndex].Duration);
						metrics.DefaultLoop = loopDefault;
						metrics.ResolvedIndex = static_cast<uint32_t>(resolved.ClipIndex);
						return metrics;
					};
					if (!state.Graph.Initialized)
					{
						AnimatorCore::Initialize(state.Graph, a.Enabled, a.PlayOnStart,
							a.DefaultMotion, a.LoopOverride, query);
						++state.PoseRevision;
					}
					for (size_t i=0;i<instance.Graph->PoseProgram.size();++i)
					{
						const auto& node=instance.Graph->PoseProgram[i];
						if (!node.EntryState) continue;
						auto& machine=state.Layers[i].Machine;
						if (!machine) machine=CreateRef<AnimatorGraphInstance>();
						else if (machine.use_count()>1) machine=CreateRef<AnimatorGraphInstance>(*machine);
						if (AnimatorCore::TickLayer(*machine,instance,node.EntryState,advanceClock ? delta : 0.f,
							std::clamp(a.Speed,0.f,100.f)*node.Speed,a.LoopOverride,query))
							++state.PoseRevision;
					}
					if (advanceClock && delta > 0.0f)
					{
						if (AnimatorCore::Tick(state.Graph, static_cast<double>(delta),
							std::clamp(a.Speed, 0.0f, 100.0f), a.LoopOverride, query))
							++state.PoseRevision;
					}
					const uint32_t curIdx = state.Graph.CurrentStateIndex;
					if (state.Graph.ClipOverrides.empty()
						&& curIdx < state.Scratch.StateClips.size()
						&& state.Scratch.StateClips[curIdx].Valid)
					{
						const auto& active = state.Scratch.StateClips[curIdx];
						state.ExternalSkeleton = active.ExternalOwner;
						state.CurrentRig = active.Rig;
						state.Current = active.ClipIndex;
					}
					else if (state.Graph.ActiveMotion.Kind == AnimatorMotionKind::BlendTree)
					{
						state.ExternalSkeleton.reset();
						state.CurrentRig = &baseRig;
						state.Current = -1;
					}
					else
					{
						const ResolvedSkeletalMotion active = ResolveMotionRefForSkeleton(
							baseRig, meshHandle, state.Graph.ActiveMotion);
						state.ExternalSkeleton = active.ExternalOwner;
						state.CurrentRig = active.Valid ? active.Rig : &baseRig;
						state.Current = active.Valid ? active.ClipIndex : -1;
					}
					state.Time = static_cast<float>(state.Graph.Clock.CumulativeSeconds);
					state.AppliedRestart = state.Graph.Clock.RestartEpoch;
				}
				if (advanceClock && delta > 0.0f && state.Overlay.Weight > 0.0f && !state.Graph.Paused && !state.Graph.Stopped)
				{
					state.Overlay.Time += delta * std::clamp(state.Overlay.Speed, 0.0f, 100.0f);
					++state.PoseRevision;
				}
				return;
			}

			// Direct motion / CrossFade path for unified Skeletal Animator.
			const AssetHandle clipAsset = state.DirectSkeletalOverrideActive
				? state.DirectSkeletalClip : a.DefaultMotion.Asset;
			const std::string& clipName = state.DirectSkeletalOverrideActive
				? state.DirectSkeletalClipName : a.DefaultMotion.Name;

			if (!state.Graph.Initialized)
			{
				state.Graph.Initialized = true;
				state.Graph.Playing = a.PlayOnStart || state.DirectSkeletalOverrideActive;
				state.Graph.Paused = false;
				state.Graph.Stopped = !state.Graph.Playing;
			}

			if (hasRig)
			{
				const SkeletonArtifact& rig = mesh->Model->GetSkeleton();
				const Ref<const SkeletonArtifact> prevActiveSkeleton = state.ExternalSkeleton;
				const ResolvedSkeletalMotion resolved = ResolveSkeletalClipAssetOrName(
					rig, mesh->MeshHandle, clipAsset, clipName,
					state.CheckedClip, state.ClipOwner, state.ClipRevision,
					state.ResolvedClipName, state.ExternalSkeleton);
				const SkeletonArtifact* activeRigPtr = resolved.Rig ? resolved.Rig : &rig;
				const int current = resolved.ClipIndex;
				if (state.CurrentRig == nullptr)
				{
					state.CurrentRig = activeRigPtr;
					state.Current = current;
					state.Previous = -1;
					state.PreviousSkeleton.reset();
					state.AppliedRestart = state.Restart;
					++state.PoseRevision;
				}
				else if (state.Current != current || state.CurrentRig != activeRigPtr
					|| state.Restart != state.AppliedRestart)
				{
					state.Previous = state.Current;
					state.PreviousSkeleton = prevActiveSkeleton;
					state.PreviousTime = state.Time;
					state.Current = current;
					state.CurrentRig = activeRigPtr;
					state.Time = 0.0f;
					state.BlendTime = 0.0f;
					state.AppliedRestart = state.Restart;
					state.Graph.Clock.CumulativeSeconds = 0.0;
					state.Graph.Clock.LoopTime = 0.0;
					state.Graph.Clock.RestartEpoch = state.AppliedRestart;
					++state.PoseRevision;
				}
			}

			if (advanceClock && state.Graph.Playing && !state.Graph.Paused && !state.Graph.Stopped && delta > 0.0f)
			{
				const float step = delta * std::clamp(a.Speed, 0.0f, 100.0f);
				state.Time += step;
				state.PreviousTime += step;
				state.BlendTime += delta;
				state.Graph.Clock.CumulativeSeconds = static_cast<double>(state.Time);
				if (state.CurrentRig && state.Current >= 0 && size_t(state.Current) < state.CurrentRig->Clips.size())
				{
					const float dur = state.CurrentRig->Clips[state.Current].Duration;
					state.Graph.ActiveDuration = static_cast<double>(dur);
					state.Graph.ActiveLoop = loopDefault;
					state.Graph.Clock.LoopTime = static_cast<double>(ClipTime(*state.CurrentRig, state.Current, state.Time, loopDefault));
				}
				if (state.Overlay.Weight > 0.0f)
					state.Overlay.Time += delta * std::clamp(state.Overlay.Speed, 0.0f, 100.0f);
				++state.PoseRevision;
			}
		}

		bool SampleResolvedClip(
			const SkeletonArtifact& rig,
			const ResolvedSkeletalMotion& clip,
			double period,
			double phase,
			double time,
			bool loop,
			std::vector<BonePose>& result,
			int extract,
			double step,
			bool rigid)
		{
			if (!clip.Valid || !clip.Rig) return false;
			const float duration = clip.Rig->Clips[clip.ClipIndex].Duration;
			if (!(duration > 0.0f)) return false;
			const double effectivePeriod = period > 0.0 ? period : double(duration);
			if (!(effectivePeriod > 0.0)) return false;
			const double end = time / effectivePeriod + phase;
			auto seconds = [&](double u) { return float(std::clamp(u, 0.0, 1.0) * duration); };
			const float now = seconds(loop ? end - std::floor(end) : end);
			if (extract < 0)
			{
				if (clip.External) rig.SampleFrom(*clip.Rig, clip.ClipIndex, now, result);
				else rig.Sample(clip.ClipIndex, now, result);
				return true;
			}
			if (size_t(extract) >= rig.Bones.size()) return false;
			auto at = [&](float t) {
				return SampleLocalBone(rig, extract, clip.External ? clip.Rig : nullptr, clip.ClipIndex, t);
			};
			result.resize(1);
			auto& root = result.front();
			root = at(now);
			const double begin = std::max(0.0, time - step) / effectivePeriod + phase;
			const auto start = at(seconds(loop ? begin - std::floor(begin) : begin));
			if (rigid)
			{
				glm::quat q = glm::inverse(start.Rotation);
				glm::vec3 d = q * -start.Translation;
				double n = loop ? std::floor(end) - std::floor(begin) : 0.0;
				if (n >= 1.0)
				{
					const auto first = at(0.0f), last = at(duration);
					auto turn = last.Rotation * glm::inverse(first.Rotation);
					auto stride = last.Translation - turn * first.Translation;
					for (; n >= 1.0; n = std::floor(n / 2.0))
					{
						if (std::fmod(n, 2.0) >= 1.0)
						{
							d += q * stride;
							q = glm::normalize(q * turn);
						}
						stride += turn * stride;
						turn = glm::normalize(turn * turn);
					}
				}
				root.Translation = d + q * root.Translation;
				root.Rotation = glm::normalize(q * root.Rotation);
				return true;
			}
			glm::vec3 delta = root.Translation - start.Translation;
			auto rotation = root.Rotation * glm::inverse(start.Rotation);
			if (loop && std::floor(end) > std::floor(begin))
			{
				double cycles = std::floor(end) - std::floor(begin);
				const auto first = at(0.0f), last = at(duration);
				delta += float(cycles) * (last.Translation - first.Translation);
				auto cycle = last.Rotation * glm::inverse(first.Rotation);
				auto power = glm::quat(1, 0, 0, 0);
				for (; cycles >= 1.0; cycles = std::floor(cycles / 2.0))
				{
					if (std::fmod(cycles, 2.0) >= 1.0) power = glm::normalize(power * cycle);
					cycle = glm::normalize(cycle * cycle);
				}
				rotation = root.Rotation * glm::inverse(first.Rotation) * power * first.Rotation * glm::inverse(start.Rotation);
			}
			root.Translation = delta;
			root.Rotation = glm::normalize(rotation);
			return true;
		}

		// Zero-allocation, worker-thread-safe motion sampling when scratch bindings are warm.
		bool SampleMotion(const SkeletonArtifact& rig, AssetHandle mesh, const AnimatorMotionRef& motion,
			const BlendTree1D* tree, float x, double time, bool loop, std::vector<BonePose>& out,
			const AnimatorGraphInstance* graph = nullptr, const AnimatorControllerAsset* controller = nullptr,
			int extract = -1, double step = 0, bool rigid = false,
			AnimationScratchBuffer* scratch = nullptr, int32_t compiledTreeIdx = -1,
			const ResolvedSkeletalMotion* preResolved = nullptr)
		{
			if (!tree)
			{
				if (preResolved)
					return SampleResolvedClip(rig, *preResolved, 0.0, 0.0, time, loop, out, extract, step, rigid);
				const auto clip = ResolveMotionRefForSkeleton(rig, mesh, motion);
				return SampleResolvedClip(rig, clip, 0.0, 0.0, time, loop, out, extract, step, rigid);
			}

			const CompiledAnimatorGraph* cg = (graph && graph->Graph) ? graph->Graph.get() : nullptr;
			const bool hasCompiledBindings = (cg && scratch && scratch->BoundGraph == cg && scratch->BoundRig == &rig);

			auto valueById = [&](uint64_t id) {
				if (cg)
				{
					auto i = cg->FindParameterById(id);
					if (i < graph->Parameters.size()) return graph->Parameters[i].FloatValue;
				}
				if (controller)
					for (auto& p : controller->Parameters)
						if (p.Id == id) return p.FloatValue;
				return 0.f;
			};

			if (compiledTreeIdx < 0 && cg)
			{
				auto it = cg->IdToBlendTreeIndex.find(tree->Id);
				if (it != cg->IdToBlendTreeIndex.end())
					compiledTreeIdx = static_cast<int32_t>(it->second);
			}

			int budget = 256;
			auto visit = [&](auto&& self, const BlendTree1D& node, int32_t nodeTreeIdx, double phase, int level, std::vector<BonePose>& dst) -> bool {
				if (level > 8 || node.Children.size() > 32) return false;
				float px = 0.0f, py = 0.0f;
				if (node.ParameterXId == tree->ParameterXId)
				{
					px = x;
				}
				else if (cg && nodeTreeIdx >= 0 && size_t(nodeTreeIdx) < cg->CompiledBlendTrees.size())
				{
					const uint32_t idx = cg->CompiledBlendTrees[size_t(nodeTreeIdx)].ParamXIndex;
					px = idx < graph->Parameters.size() ? graph->Parameters[idx].FloatValue : 0.0f;
				}
				else
				{
					px = valueById(node.ParameterXId);
				}

				if (node.ParameterYId)
				{
					if (cg && nodeTreeIdx >= 0 && size_t(nodeTreeIdx) < cg->CompiledBlendTrees.size())
					{
						const uint32_t idx = cg->CompiledBlendTrees[size_t(nodeTreeIdx)].ParamYIndex;
						py = idx < graph->Parameters.size() ? graph->Parameters[idx].FloatValue : 0.0f;
					}
					else
					{
						py = valueById(node.ParameterYId);
					}
				}

				const auto weights = node.EvaluateWeights(px, py);
				float total = 0.0f;
				thread_local std::vector<BonePose> localFallbackScratch;
				std::vector<BonePose>& levelScratch = scratch
					? scratch->BlendTreeScratch[size_t(level)]
					: localFallbackScratch;

				for (size_t i = 0; i < node.Children.size(); ++i)
				{
					if (weights[i] <= 0.0f) continue;
					if (--budget < 0) return false;
					const auto& child = node.Children[i];
					auto& result = total > 0.0f ? levelScratch : dst;
					if (child.TreeId)
					{
						const BlendTree1D* nested = nullptr;
						int32_t nestedIdx = -1;
						if (cg && nodeTreeIdx >= 0 && size_t(nodeTreeIdx) < cg->CompiledBlendTrees.size())
						{
							nestedIdx = cg->CompiledBlendTrees[size_t(nodeTreeIdx)].ChildTreeIndex[i];
							if (nestedIdx >= 0 && size_t(nestedIdx) < cg->BlendTreeList.size())
								nested = &cg->BlendTreeList[size_t(nestedIdx)];
						}
						if (!nested && cg)
						{
							auto it = cg->IdToBlendTreeIndex.find(child.TreeId);
							if (it != cg->IdToBlendTreeIndex.end())
							{
								nestedIdx = static_cast<int32_t>(it->second);
								nested = &cg->BlendTreeList[it->second];
							}
						}
						if (!nested && controller)
							for (auto& t : controller->BlendTrees)
								if (t.Id == child.TreeId) { nested = &t; break; }
						if (!nested || !self(self, *nested, nestedIdx, phase + child.PhaseOffset, level + 1, result))
							continue;
					}
					else
					{
						bool ok = false;
						if (hasCompiledBindings && nodeTreeIdx >= 0
							&& size_t(nodeTreeIdx) < scratch->BlendTreeChildClips.size())
						{
							const auto& boundClip = scratch->BlendTreeChildClips[size_t(nodeTreeIdx)][i];
							ok = SampleResolvedClip(rig, boundClip, node.CycleSeconds, phase + child.PhaseOffset,
								time, loop, result, extract, step, rigid);
						}
						else
						{
							const auto kind = uint64_t(child.ClipHandle)
								? AnimatorMotionKind::SkeletalClipAsset
								: AnimatorMotionKind::SkeletalClipName;
							const auto clip = ResolveMotionRefForSkeleton(rig, mesh, { kind, child.ClipHandle, child.ClipName });
							ok = SampleResolvedClip(rig, clip, node.CycleSeconds, phase + child.PhaseOffset,
								time, loop, result, extract, step, rigid);
						}
						if (!ok) continue;
					}
					if (total > 0.0f) BlendPose(dst, result, weights[i] / (total + weights[i]));
					total += weights[i];
				}
				return total > 0.0f;
			};
			return visit(visit, *tree, compiledTreeIdx, 0.0, 1, out);
		}

		void ApplyRootMotion(Scene& scene, Entity entity, SkinnedMeshComponent& mesh, AnimatorComponent& a, float delta)
		{
			auto& state = a.Runtime;
			auto& g = state.Graph;
			auto& rig = mesh.Model->GetSkeleton();
			if (a.RootBone < 0 || size_t(a.RootBone) >= rig.Bones.size())
			{
				g.LastDiagnostic = "Invalid root motion bone index";
				state.ExtractBone = -1;
				return;
			}
			state.ExtractBone = a.RootBone;
			if (!g.Initialized || g.Paused || g.Stopped || delta <= 0 || a.Speed <= 0) return;
			auto& roots = state.Scratch.RootA;
			const bool useGraph = g.Graph && !state.DirectSkeletalOverrideActive;
			auto evaluate = [&](const AnimatorMotionRef& m, uint32_t stateIdx, double time, bool loop, float speed, std::vector<BonePose>& dst) {
				const BlendTree1D* tree = nullptr;
				int32_t treeIdx = -1;
				float x = 0.0f;
				const ResolvedSkeletalMotion* preResolved = nullptr;
				if (useGraph)
				{
					const auto& cg = *g.Graph;
					if (m.Kind == AnimatorMotionKind::BlendTree)
					{
						auto it = cg.IdToBlendTreeIndex.find(m.EntryId);
						if (it == cg.IdToBlendTreeIndex.end()) return false;
						treeIdx = static_cast<int32_t>(it->second);
						tree = &cg.BlendTreeList[it->second];
						const uint32_t pIdx = cg.CompiledBlendTrees[it->second].ParamXIndex;
						x = pIdx < g.Parameters.size() ? g.Parameters[pIdx].FloatValue : 0.0f;
					}
					else if (g.ClipOverrides.empty() && stateIdx < state.Scratch.StateClips.size()
						&& state.Scratch.StateClips[stateIdx].Valid)
					{
						preResolved = &state.Scratch.StateClips[stateIdx];
					}
				}
				return SampleMotion(rig, mesh.MeshHandle, m, tree, x, time, loop, dst, &g, nullptr, a.RootBone,
					delta * std::clamp(a.Speed, 0.f, 100.f) * speed, a.RootMotionTarget != 0,
					&state.Scratch, treeIdx, preResolved);
			};
			if (useGraph)
			{
				const float speed = g.CurrentStateIndex < g.Graph->States.size() ? g.Graph->States[g.CurrentStateIndex].Speed : 1.0f;
				if (!evaluate(g.ActiveMotion, g.CurrentStateIndex, g.Clock.CumulativeSeconds, g.ActiveLoop, speed, roots)) return;
				if (g.TransitionActive && g.TransitionBlendDuration > 0.0)
				{
					auto& from = state.Scratch.RootB;
					if (evaluate(g.TransitionSourceMotion, g.TransitionSourceStateIndex,
						g.TransitionSourceClock.CumulativeSeconds, g.TransitionSourceLoop, g.TransitionSourceSpeed, from))
						BlendPose(roots, from, 1.0f - std::clamp(float(g.TransitionBlendElapsed / g.TransitionBlendDuration), 0.f, 1.f));
				}
			}
			else
			{
				if (!g.Playing || !state.CurrentRig || state.Current < 0 || size_t(state.Current) >= state.CurrentRig->Clips.size()) return;
				ResolvedSkeletalMotion directClip;
				directClip.Rig = state.CurrentRig;
				directClip.ExternalOwner = state.ExternalSkeleton;
				directClip.ClipIndex = state.Current;
				directClip.External = (state.ExternalSkeleton != nullptr && state.CurrentRig == state.ExternalSkeleton.get());
				directClip.Valid = true;
				if (!SampleResolvedClip(rig, directClip, 0.0, 0.0, state.Time, a.LoopOverride != AnimatorLoopOverride::Once,
					roots, a.RootBone, delta * std::clamp(a.Speed, 0.f, 100.f), a.RootMotionTarget != 0))
					return;
			}
			const auto& root = roots.front();
			auto& tr = entity.ReadComponent<Transform>();
			if (a.RootMotionTarget != 0)
			{
				auto& snapshot = state.Motion;
				glm::quat world(tr._Rotation);
				snapshot.Requested = world * (root.Translation * tr._Scale);
				snapshot.Rotation = glm::normalize(world * root.Rotation * glm::inverse(world));
				snapshot.Status.clear();
				return;
			}
			glm::quat q(tr._LocalRotation);
			scene.SetLocalTransform(entity, tr._LocalTranslation + q * (root.Translation * tr._LocalScale),
				glm::eulerAngles(glm::normalize(q * root.Rotation)), tr._LocalScale);
		}

		// Main-thread helper: pre-resolve entity transform targets for AimIK / TwoBoneIK
		// so worker threads never touch the Scene registry.
		void PreResolvePoseTargets(Scene& scene, Entity actor, AnimatorComponent& animator)
		{
			auto& state = animator.Runtime;
			auto& scratch = state.Scratch;
			const auto& graph = state.Graph.Graph;
			scratch.CachedWorld = actor.ReadComponent<Transform>().GetTransform();
			scratch.CachedWorldValid = std::abs(glm::determinant(scratch.CachedWorld)) >= 1e-8f;
			if (scratch.CachedWorldValid)
				scratch.CachedInverseWorld = glm::inverse(scratch.CachedWorld);
			if (!graph || graph->PoseProgram.empty())
				return;
			const size_t nCount = graph->PoseProgram.size();
			if (!graph->HasSceneTargets)
			{
				scratch.PreResolvedTargetValid.assign(nCount, 0);
				return;
			}
			scratch.PreResolvedTargets.resize(nCount);
			scratch.PreResolvedTargetValid.assign(nCount, 0);
			for (size_t i = 0; i < nCount; ++i)
			{
				const auto& n = graph->PoseProgram[i];
				if (!n.Target) continue;
				Entity target = scene.FindEntityByUUID(UUID(n.Target));
				if (target && target.HasComponent<Transform>())
				{
					scratch.PreResolvedTargets[i] = target.ReadComponent<Transform>()._Translation;
					scratch.PreResolvedTargetValid[i] = 1;
				}
			}
		}

		// Worker-thread-safe base pose sampling + overlay + Pose Graph evaluation up to
		// the next unevaluated FootPlacement raycast barrier (or completion).
		// Returns true if finished; returns false if paused awaiting main-thread FootPlacement raycasts.
		bool EvaluateUnifiedPoseWorkerStep(
			const SkinnedMeshComponent& mesh,
			AnimatorComponent& a,
			bool resumeFromPause)
		{
			using namespace PoseSolver;
			const auto& rig = mesh.Model->GetSkeleton();
			auto& state = a.Runtime;
			auto& scratch = state.Scratch;
			auto& instance = state.Graph;
			auto& pose = scratch.BasePose;
			const bool loopDefault = (a.LoopOverride != AnimatorLoopOverride::Once);
			const bool useGraph = !state.DirectSkeletalOverrideActive
				&& instance.Graph != nullptr
				&& instance.Graph->TargetKind == AnimatorTargetKind::Skeletal
				&& instance.Initialized;
			const AnimationLODTier lod = a.AlwaysUpdate ? AnimationLODTier::Full : state.CurrentLODTier;
			auto sampleState = [&](const AnimatorMotionRef& motion, uint32_t stateIdx, double time, bool loop, std::vector<BonePose>& out)
			{
				const auto& cg = *instance.Graph;
				const BlendTree1D* tree = nullptr;
				int32_t treeIdx = -1;
				float parameter = 0.0f;
				const ResolvedSkeletalMotion* preResolved = nullptr;
				if (motion.Kind == AnimatorMotionKind::BlendTree)
				{
					auto it = cg.IdToBlendTreeIndex.find(motion.EntryId);
					if (it == cg.IdToBlendTreeIndex.end()) return false;
					treeIdx = static_cast<int32_t>(it->second);
					tree = &cg.BlendTreeList[it->second];
					const uint32_t pIdx = cg.CompiledBlendTrees[it->second].ParamXIndex;
					parameter = pIdx < instance.Parameters.size() ? instance.Parameters[pIdx].FloatValue : 0.0f;
				}
				else if (instance.ClipOverrides.empty()
					&& stateIdx < scratch.StateClips.size()
					&& scratch.StateClips[stateIdx].Valid)
				{
					preResolved = &scratch.StateClips[stateIdx];
				}
				return SampleMotion(rig, mesh.MeshHandle, motion, tree, parameter, time, loop, out,
					&instance, nullptr, -1, 0.0, false, &scratch, treeIdx, preResolved);
			};
			auto sampleMachine = [&](const AnimatorGraphInstance& machine, std::vector<BonePose>& out)
			{
				if (!machine.Initialized || !sampleState(machine.ActiveMotion,machine.CurrentStateIndex,
					machine.Clock.LoopTime,machine.ActiveLoop,out)) return false;
				if (machine.TransitionActive && machine.TransitionBlendDuration>0)
				{
					auto& from=scratch.TransitionPose;
					if (sampleState(machine.TransitionSourceMotion,machine.TransitionSourceStateIndex,
						machine.TransitionSourceClock.LoopTime,machine.TransitionSourceLoop,from))
						BlendPose(out,from,1.f-std::clamp(float(machine.TransitionBlendElapsed /
							machine.TransitionBlendDuration),0.f,1.f));
				}
				return true;
			};

			if (!resumeFromPause)
			{
				scratch.PausedNodeIndex = -1;
				scratch.PendingFootQueries.clear();

				if (a.Enabled)
				{
					if (useGraph)
					{
						if (!sampleMachine(instance,pose))
						{
							instance.LastDiagnostic = "Missing motion in " + std::string(AnimatorCore::CurrentStateName(instance));
							rig.Sample(-1, 0.0f, pose);
						}
					}
					else
					{
						const bool useExternal = state.ExternalSkeleton != nullptr && state.CurrentRig == state.ExternalSkeleton.get();
						const SkeletonArtifact& activeRig = useExternal ? *state.ExternalSkeleton : rig;
						if (useExternal)
							rig.SampleFrom(activeRig, state.Current, ClipTime(activeRig, state.Current, state.Time, loopDefault), pose);
						else
							rig.Sample(state.Current, ClipTime(rig, state.Current, state.Time, loopDefault), pose);

						if (state.Previous >= 0 && state.BlendTime < a.BlendDuration && a.BlendDuration > 0.0f)
						{
							auto& from = scratch.TransitionPose;
							const SkeletonArtifact& prevRig = state.PreviousSkeleton ? *state.PreviousSkeleton : rig;
							if (&prevRig == &rig)
								rig.Sample(state.Previous, ClipTime(rig, state.Previous, state.PreviousTime, loopDefault), from);
							else
								rig.SampleFrom(prevRig, state.Previous, ClipTime(prevRig, state.Previous, state.PreviousTime, loopDefault), from);
							const float mix = state.BlendTime / a.BlendDuration;
							for (size_t i = 0; i < pose.size() && i < from.size(); ++i)
							{
								pose[i].Translation = glm::mix(from[i].Translation, pose[i].Translation, mix);
								pose[i].Scale = glm::mix(from[i].Scale, pose[i].Scale, mix);
								pose[i].Rotation = glm::normalize(glm::slerp(from[i].Rotation, pose[i].Rotation, mix));
							}
						}
						else
						{
							state.Previous = -1;
							state.PreviousSkeleton.reset();
						}
					}

					const auto& request = state.Directed;
					if (request.Owner && request.Weight > 0.0f)
					{
						auto sampleDir = [&](const DirectedAnimation::Sample& src, std::vector<BonePose>& out) {
							return SampleMotion(rig, mesh.MeshHandle, src.Motion, src.Tree.get(), src.Parameter,
								src.Time, src.Loop, out, nullptr, src.Controller.get(), -1, 0.0, false, &scratch);
						};
						auto& base = scratch.DirectedA;
						auto& next = scratch.DirectedB;
						bool valid = sampleDir(request.A, base);
						if (request.Mix > 0.0f && sampleDir(request.B, next))
						{
							if (valid) BlendPose(base, next, request.Mix);
							else base.swap(next);
							valid = true;
						}
						if (valid) BlendPose(pose, base, request.Weight);
						else instance.LastDiagnostic = "Timeline motion missing on actor";
					}

					if (state.ExtractBone >= 0 && size_t(state.ExtractBone) < pose.size())
					{
						const auto i = state.ExtractBone;
						const auto& rest = rig.Bones[i].Rest;
						if (a.RootMotionTarget == 1)
						{
							pose[i].Translation.x = rest.Translation.x;
							pose[i].Translation.z = rest.Translation.z;
							auto deltaRot = pose[i].Rotation * glm::inverse(rest.Rotation);
							glm::quat yaw(deltaRot.w, 0, deltaRot.y, 0);
							if (glm::dot(yaw, yaw) > 1e-8f)
								pose[i].Rotation = glm::inverse(glm::normalize(yaw)) * pose[i].Rotation;
						}
						else
						{
							pose[i].Translation = rest.Translation;
							pose[i].Rotation = rest.Rotation;
						}
					}

					// Overlay layer
					auto& ov = state.Overlay;
					if (ov.Weight > 0.001f && (uint64_t(ov.Clip) || !ov.ClipName.empty()))
					{
						const ResolvedSkeletalMotion ovMotion = ResolveSkeletalClipAssetOrName(
							rig, mesh.MeshHandle, ov.Clip, ov.ClipName,
							ov.CheckedClip, ov.ClipOwner, ov.ClipRevision,
							ov.ResolvedClipName, ov.ExternalSkeleton);
						const int maskRoot = ov.MaskRootBone.empty() ? -1 : rig.FindBone(ov.MaskRootBone);
						const bool validMask = ov.MaskRootBone.empty() || maskRoot >= 0;
						if (ovMotion.Valid && validMask)
						{
							auto& ovPose = scratch.OverlayPose;
							const float ovTime = ClipTime(*ovMotion.Rig, ovMotion.ClipIndex, ov.Time, ov.Loop);
							if (ovMotion.External) rig.SampleFrom(*ovMotion.Rig, ovMotion.ClipIndex, ovTime, ovPose);
							else rig.Sample(ovMotion.ClipIndex, ovTime, ovPose);
							const float w = std::clamp(ov.Weight, 0.0f, 1.0f);
							for (size_t i = 0; i < pose.size() && i < ovPose.size(); ++i)
							{
								if (int(i) == state.ExtractBone && a.RootMotionTarget != 0) continue;
								if (maskRoot >= 0 && !rig.IsDescendantOf(int(i), maskRoot)) continue;
								pose[i].Translation = glm::mix(pose[i].Translation, ovPose[i].Translation, w);
								pose[i].Scale = glm::mix(pose[i].Scale, ovPose[i].Scale, w);
								pose[i].Rotation = glm::normalize(glm::slerp(pose[i].Rotation, ovPose[i].Rotation, w));
							}
						}
					}
					if (state.Montage && !request.Owner)
						state.Montage->Apply(rig,pose,a.RootMotion ? a.RootBone : -1,{});
				}
				else
				{
					rig.Sample(-1, 0.0f, pose);
					rig.Matrices(pose, const_cast<SkinnedMeshComponent&>(mesh).Bones, *mesh.Palette);
					return true;
				}
			}

			// Evaluate compiled Pose Graph (contiguous arrays, zero hash maps!).
			if (useGraph && !instance.Graph->PoseProgram.empty() && !state.Directed.Owner && scratch.CachedWorldValid)
			{
				const auto& cg = *instance.Graph;
				const auto& program = cg.PoseProgram;
				const auto& compiled = cg.CompiledPoseProgram;
				const size_t nCount = program.size();
				const glm::mat4& world = scratch.CachedWorld;
				const glm::mat4& inverse = scratch.CachedInverseWorld;

				auto weightOf = [&](size_t idx) -> float {
					const auto& n = program[idx];
					const auto& cn = compiled[idx];
					const float weight = n.EvaluateWeight(instance.ActiveDuration > 0
						? float(instance.Clock.LoopTime / instance.ActiveDuration) : 0.f);
					if (!n.Parameter || n.Op == PoseOp::OneShot) return weight;
					const float pVal = cn.ParameterIndex < instance.Parameters.size()
						? instance.Parameters[cn.ParameterIndex].FloatValue : 0.0f;
					return weight * std::clamp(pVal, 0.0f, 1.0f);
				};

				size_t startIdx = 0;
				if (!resumeFromPause)
				{
					scratch.GraphUses.assign(nCount, 0u);
					scratch.GraphInvalid.assign(nCount, 0u);
					if (scratch.GraphPoses.size() < nCount) scratch.GraphPoses.resize(nCount);
					if (scratch.Contacts.size() < nCount) scratch.Contacts.resize(nCount);
					for (size_t i = 0; i < nCount; ++i)
						scratch.Contacts[i] = {};

					scratch.GraphUses[nCount - 1] = 1u;
					for (size_t idx = nCount; idx-- > 0;)
					{
						if (scratch.GraphUses[idx] == 0u)
						{
							state.Layers[idx].Platform = 0;
							continue;
						}
						const auto& n = program[idx];
						const auto& cn = compiled[idx];
						if (cn.InputA >= 0) ++scratch.GraphUses[size_t(cn.InputA)];
						if (cn.InputB >= 0 && weightOf(idx) > 0.0f && n.Op != PoseOp::OneShot)
							++scratch.GraphUses[size_t(cn.InputB)];
					}
					state.IKResidual = 0.0f;
				}
				else
				{
					startIdx = size_t(scratch.PausedNodeIndex);
					scratch.PausedNodeIndex = -1;
				}

				auto sampleNode = [&](size_t idx, double t, bool loop, Pose& out) {
					const auto& n = program[idx];
					const auto& cn = compiled[idx];
					if (n.Op == PoseOp::BlendTree)
					{
						if (cn.TreeIndex < 0 || size_t(cn.TreeIndex) >= cg.BlendTreeList.size()) return false;
						const auto& tree = cg.BlendTreeList[size_t(cn.TreeIndex)];
						const uint32_t pIdx = cg.CompiledBlendTrees[size_t(cn.TreeIndex)].ParamXIndex;
						const float value = pIdx < instance.Parameters.size() ? instance.Parameters[pIdx].FloatValue : 0.0f;
						return SampleMotion(rig, mesh.MeshHandle, {}, &tree, value, t, loop, out,
							&instance, nullptr, -1, 0.0, false, &scratch, cn.TreeIndex);
					}
					const ResolvedSkeletalMotion* bound = (idx < scratch.PoseNodeClips.size())
						? &scratch.PoseNodeClips[idx] : nullptr;
					const auto kind = uint64_t(n.Asset) ? AnimatorMotionKind::SkeletalClipAsset : AnimatorMotionKind::SkeletalClipName;
					return SampleMotion(rig, mesh.MeshHandle, { kind, n.Asset, n.Clip }, nullptr, 0.0f, t, loop, out,
						nullptr, nullptr, -1, 0.0, false, &scratch, -1, bound);
				};

				auto durationOf = [&](size_t idx) -> double {
					const auto& n = program[idx];
					const auto& cn = compiled[idx];
					if (n.Op == PoseOp::BlendTree)
						return (cn.TreeIndex >= 0 && size_t(cn.TreeIndex) < cg.BlendTreeList.size())
							? cg.BlendTreeList[size_t(cn.TreeIndex)].CycleSeconds : 0.0;
					if (idx < scratch.PoseNodeClips.size())
					{
						const auto& c = scratch.PoseNodeClips[idx];
						return c.Valid ? c.Rig->Clips[c.ClipIndex].Duration : 0.0;
					}
					return 0.0;
				};

				for (size_t idx = startIdx; idx < nCount; ++idx)
				{
					const auto& n = program[idx];
					const auto& cn = compiled[idx];
					if (scratch.GraphUses[idx] == 0u) continue;
					auto& layer = state.Layers[idx];
					auto& result = scratch.GraphPoses[idx];
					auto fail = [&](const char* msg) {
						instance.LastDiagnostic = "Pose node " + std::to_string(n.Id) + ": " + msg;
					};

					const bool isResumingThisNode = (resumeFromPause && idx == startIdx);
					if (!isResumingThisNode)
					{
						if (cn.InputA < 0)
						{
							if (n.Op == PoseOp::StateMachine)
							{
								if (!n.EntryState) result=pose;
								else if (!layer.Machine || !sampleMachine(*layer.Machine,result))
								{
									result=pose;
									scratch.GraphInvalid[idx]=1u;
									if (!instance.Stopped) fail("invalid layer state motion");
								}
								else if (state.ExtractBone>=0 && size_t(state.ExtractBone)<result.size())
									result[state.ExtractBone]=pose[state.ExtractBone];
							}
							else
							{
								const double time = (n.Sync && instance.ActiveDuration > 0.0)
									? (instance.Clock.LoopTime / instance.ActiveDuration * durationOf(idx))
									: layer.Time;
								if (!sampleNode(idx, time, true, result))
								{
									result = pose;
									scratch.GraphInvalid[idx] = 1u;
									fail("missing motion");
								}
								if (state.ExtractBone >= 0 && size_t(state.ExtractBone) < result.size())
									result[state.ExtractBone] = pose[state.ExtractBone];
							}
							continue;
						}
						auto& base = scratch.GraphPoses[size_t(cn.InputA)];
						if (--scratch.GraphUses[size_t(cn.InputA)] == 0u) result.swap(base);
						else result = base;
					}

					if (n.Op == PoseOp::Slot)
					{
						if (state.Montage)
							state.Montage->Apply(rig,result,a.RootMotion ? a.RootBone : -1,n.SlotKey);
						continue;
					}
					if (n.Op == PoseOp::Output)
					{
						pose.swap(result);
						break;
					}
					const float w = weightOf(idx);
					if (w <= 0.0f) { layer.Platform = 0; continue; }

					if (cn.InputB >= 0)
					{
						const size_t idxB = size_t(cn.InputB);
						if (scratch.GraphInvalid[idxB]) continue;
						const bool bIsSource = compiled[idxB].IsTimedSource;
						bool hasShot = false, hasRef = false;
						if (n.Op == PoseOp::OneShot)
						{
							if ((n.Parameter && !layer.Trigger) || !bIsSource || layer.Time >= durationOf(idxB)
								|| !sampleNode(idxB, layer.Time, false, scratch.ShotPose))
								continue;
							hasShot = true;
						}
						if (n.Op == PoseOp::Additive && n.ReferenceTime >= 0.0f)
						{
							if (!bIsSource || !sampleNode(idxB, n.ReferenceTime, false, scratch.ReferencePose))
							{
								fail("invalid reference");
								continue;
							}
							hasRef = true;
						}
						const auto& overlay = hasShot ? scratch.ShotPose : scratch.GraphPoses[idxB];
						const bool masked = (n.Op == PoseOp::Additive || n.Op == PoseOp::LayerMask) && !n.Bone.empty();
						if (layer.InvalidMask || (masked && layer.Root < 0)) { fail("missing or ambiguous mask"); continue; }
						auto apply = [&](size_t bi) {
							if (int(bi) == state.ExtractBone) return;
							const auto& ref = hasRef ? scratch.ReferencePose[bi] : rig.Bones[bi].Rest;
							const float alpha = layer.BoneWeights.empty() ? w : w * layer.BoneWeights[bi];
							if (alpha > 0 && !Layer(result[bi], overlay[bi], n.Op == PoseOp::Additive ? &ref : nullptr, alpha))
								fail("zero reference scale");
						};
						if (masked) for (auto bi : layer.Mask) apply(bi);
						else for (size_t bi = 0; bi < result.size(); ++bi) apply(bi);
						if (n.Op != PoseOp::OneShot && scratch.GraphUses[idxB] > 0u)
							--scratch.GraphUses[idxB];
						continue;
					}

					// Animation LOD IK gating (AlwaysUpdate always uses Full tier):
					// - Distant10Hz (>50m): skip all IK
					// - Low15Hz (25..50m): skip non-essential IK (AimIK, TwoBoneIK, FootPlacement)
					// - Reduced30Hz (10..25m): keep FootPlacement, skip AimIK & secondary TwoBoneIK
					if (lod == AnimationLODTier::Distant10Hz) continue;
					if (lod == AnimationLODTier::Low15Hz && (n.Op == PoseOp::AimIK || n.Op == PoseOp::TwoBoneIK || n.Op == PoseOp::FootPlacement))
						continue;
					if (lod == AnimationLODTier::Reduced30Hz && (n.Op == PoseOp::AimIK || n.Op == PoseOp::TwoBoneIK))
						continue;

					if (layer.Root < 0) { fail("missing or ambiguous bone"); continue; }
					glm::vec3 point = n.Point;
					if (n.Target)
					{
						if (idx >= scratch.PreResolvedTargetValid.size() || !scratch.PreResolvedTargetValid[idx])
						{
							fail("missing target");
							continue;
						}
						point = scratch.PreResolvedTargets[idx];
					}

					glm::vec3 normal(0, 1, 0);
					if (n.Op == PoseOp::FootPlacement)
					{
						if (layer.Tip < 0) continue;
						const int pelvis = rig.Bones[layer.Root].Parent;
						if (!scratch.Contacts[idx].Evaluated)
						{
							// Pause worker to run thread-safe physics raycasts on main thread.
							auto queueFoot = [&](size_t fIdx, int32_t partnerIdx) {
								const auto& fl = state.Layers[fIdx];
								if (fl.Root < 0 || fl.Middle < 0 || fl.Tip < 0
									|| rig.Bones[fl.Tip].Parent != fl.Middle
									|| rig.Bones[fl.Middle].Parent != fl.Root)
								{
									scratch.Contacts[fIdx].Evaluated = true;
									scratch.Contacts[fIdx].Valid = false;
									return;
								}
								AnimationScratchBuffer::PendingFootQuery q;
								q.NodeIndex = static_cast<int32_t>(fIdx);
								q.PartnerIndex = partnerIdx;
								q.AnkleWorld = glm::vec3(world * glm::vec4(Global(rig, result, fl.Tip).Translation, 1.0f));
								q.HipWorld = glm::vec3(world * glm::vec4(Global(rig, result, fl.Root).Translation, 1.0f));
								q.KneeWorld = glm::vec3(world * glm::vec4(Global(rig, result, fl.Middle).Translation, 1.0f));
								q.Weight = weightOf(fIdx);
								scratch.PendingFootQueries.push_back(q);
							};

							int32_t partnerIdx = -1;
							if (pelvis >= 0 && pelvis != state.ExtractBone && cn.StaticUses == 1u
								&& cn.FootPartnerIndex >= 0 && size_t(cn.FootPartnerIndex) < nCount)
							{
								const size_t pIdx = size_t(cn.FootPartnerIndex);
								const auto& leg = state.Layers[pIdx];
								if (weightOf(pIdx) > 0.0f && leg.Root >= 0 && leg.Root != layer.Root
									&& rig.Bones[leg.Root].Parent == pelvis)
								{
									partnerIdx = cn.FootPartnerIndex;
								}
							}
							queueFoot(idx, partnerIdx);
							if (partnerIdx >= 0)
								queueFoot(size_t(partnerIdx), -1);

							if (!scratch.PendingFootQueries.empty())
							{
								scratch.PausedNodeIndex = static_cast<int32_t>(idx);
								return false;
							}
						}

						// Apply shared pelvis drop once when paired feet completed raycasts.
						auto& hit = scratch.Contacts[idx];
						if (pelvis >= 0 && pelvis != state.ExtractBone && cn.StaticUses == 1u
							&& cn.FootPartnerIndex >= 0 && size_t(cn.FootPartnerIndex) < nCount
							&& isResumingThisNode)
						{
							const size_t pIdx = size_t(cn.FootPartnerIndex);
							const auto& leg = state.Layers[pIdx];
							if (weightOf(pIdx) > 0.0f && leg.Root >= 0 && leg.Root != layer.Root
								&& rig.Bones[leg.Root].Parent == pelvis && scratch.Contacts[pIdx].Evaluated)
							{
								const float drop = std::max(hit.Drop, scratch.Contacts[pIdx].Drop);
								if (drop > 0.0f)
								{
									glm::vec3 shift = inverse * glm::vec4(0.0f, -drop, 0.0f, 0.0f);
									int parent = rig.Bones[pelvis].Parent;
									if (parent >= 0)
									{
										shift = glm::inverse(Global(rig, result, parent).Rotation) * shift;
										for (; parent >= 0; parent = rig.Bones[parent].Parent)
										{
											const auto scale = result[parent].Scale;
											if (glm::any(glm::lessThan(glm::abs(scale), glm::vec3(1e-6f)))) { shift = {}; break; }
											shift /= scale;
										}
									}
									result[pelvis].Translation += shift;
								}
							}
						}

						if (!hit.Valid) continue;
						normal = hit.Normal;
						point = hit.Point;
					}

					point = inverse * glm::vec4(point, 1.0f);
					if (n.Op == PoseOp::AimIK)
					{
						if (!Aim(rig, result, layer.Root, n.Axis, point, n.Yaw, n.Pitch, w)) fail("invalid aim");
					}
					else if (TwoBone(rig, result, layer.Root, layer.Middle, layer.Tip, point, n.Pole, w))
					{
						const auto tip = Global(rig, result, layer.Tip);
						state.IKResidual = std::max(state.IKResidual, glm::distance(point, tip.Translation));
						if (n.Op == PoseOp::FootPlacement)
							Turn(rig, result, layer.Tip, glm::slerp(glm::quat(1, 0, 0, 0),
								Arc(tip.Rotation * glm::vec3(0, 1, 0), glm::transpose(glm::mat3(world)) * normal), w));
					}
					else
					{
						fail("invalid two-bone chain");
					}
				}
			}

			// Bone overrides
			for (const auto& bo : state.BoneOverrides)
			{
				const int boneIdx = rig.FindBone(bo.BoneName);
				if (boneIdx < 0 || size_t(boneIdx) >= pose.size()) continue;
				const float qLenSq = glm::dot(bo.Rotation, bo.Rotation);
				if (!std::isfinite(qLenSq) || qLenSq < 1e-6f) continue;
				const glm::quat unitOverride = glm::normalize(bo.Rotation);
				const float w = std::clamp(bo.Weight, 0.0f, 1.0f);
				const glm::quat targetRot = bo.Additive
					? glm::normalize(unitOverride * pose[boneIdx].Rotation)
					: unitOverride;
				pose[boneIdx].Rotation = glm::normalize(glm::slerp(pose[boneIdx].Rotation, targetRot, w));
			}

			state.EvaluatedPoseRevision = state.PoseRevision;
			++state.PoseEvaluations;
			rig.Matrices(pose, const_cast<SkinnedMeshComponent&>(mesh).Bones, *mesh.Palette);
			return true;
		}

		// Main-thread physics raycast pass for paused FootPlacement nodes.
		void ExecuteMainThreadFootQueries(Scene& scene, Entity actor, AnimatorComponent& a)
		{
			auto& state = a.Runtime;
			auto& scratch = state.Scratch;
			if (scratch.PendingFootQueries.empty() || !state.Graph.Graph) return;
			const auto& program = state.Graph.Graph->PoseProgram;
			const glm::mat4& world = scratch.CachedWorld;
			const UUID actorID = actor.GetUUID();
			for (const auto& q : scratch.PendingFootQueries)
			{
				const size_t idx = size_t(q.NodeIndex);
				const auto& n = program[idx];
				auto& layer = state.Layers[idx];
				auto& contact = scratch.Contacts[idx];
				contact = {};
				contact.Evaluated = true;

				auto hits = scene.RaycastAll3D(q.AnkleWorld + glm::vec3(0.0f, 0.5f, 0.0f), { 0.0f, -1.0f, 0.0f }, 1.25f);
				auto hit = std::find_if(hits.begin(), hits.end(),
					[&](const auto& h) { return h.Entity != actorID && !h.IsTrigger; });
				if (hit == hits.end())
				{
					layer.Platform = 0;
					continue;
				}
				contact.Normal = hit->Normal;
				contact.Point = hit->Point + contact.Normal * n.Sole;
				auto platform = scene.FindEntityByUUID(hit->Entity);
				if (n.Parameter && platform && platform.HasComponent<Transform>())
				{
					const auto support = platform.ReadComponent<Transform>().GetTransform();
					if (std::abs(glm::determinant(support)) < 1e-7f) continue;
					if (layer.Platform != uint64_t(hit->Entity) || glm::distance(layer.Origin, glm::vec3(world[3])) > 1.0f)
						layer.Anchor = glm::inverse(support) * glm::vec4(contact.Point, 1.0f);
					layer.Platform = uint64_t(hit->Entity);
					layer.Origin = world[3];
					contact.Point = support * glm::vec4(layer.Anchor, 1.0f);
				}
				contact.Drop = PoseSolver::HipDrop(q.HipWorld, q.KneeWorld, q.AnkleWorld, contact.Point) * q.Weight;
				contact.Valid = true;
			}
			scratch.PendingFootQueries.clear();
		}

		void EvaluateUnifiedSkeletalPose(Scene& scene, Entity actor, SkinnedMeshComponent& mesh, AnimatorComponent& a)
		{
			if (!mesh.Palette)
				mesh.Palette = CreateRef<std::vector<glm::mat4>>();
			PreResolvePoseTargets(scene, actor, a);
			bool done = EvaluateUnifiedPoseWorkerStep(mesh, a, false);
			while (!done)
			{
				ExecuteMainThreadFootQueries(scene, actor, a);
				done = EvaluateUnifiedPoseWorkerStep(mesh, a, true);
			}
		}

	}

	void Scene::PrepareRootMotion(float dt)
	{
		TC_PROFILE_SCOPE("Prepare root motion");
		const float delta = dt * GetRuntimeTimeScale();
		++m_MotionStep;
		if (!(delta > 0) || !std::isfinite(delta)) return;
		m_AnimActorsScratch.clear();
		for (auto raw : m_Registry.view<AnimatorComponent, Transform>())
		{
			auto& a = m_Registry.get<AnimatorComponent>(raw);
			if (a.Enabled && a.RootMotion && a.RootMotionTarget != 0 &&
				a.BindingKind == AnimatorTargetKind::Skeletal) m_AnimActorsScratch.push_back(raw);
		}
		if (m_AnimActorsScratch.empty()) return;

		// Advance private clocks only. The live director still owns event and audio delivery.
		m_AnimDirectedScratch.clear();
		for (auto raw : m_Registry.view<TimelineDirector>())
		{
			const auto& d = m_Registry.get<TimelineDirector>(raw);
			if (!d.Enabled || !d.Runtime.Asset || !IsActiveInHierarchy(Entity(raw, this))) continue;
			auto clock = d.Runtime;
			clock.Loop = d.Loop;
			clock.Advance(delta);
			if (!clock.Playing) continue;
			bool solo = clock.Asset->HasSolo();
			for (const auto& track : clock.Asset->Tracks)
			{
				if ((solo && !track.Solo) || (track.Type != TimelineAsset::Kind::Animator &&
					track.Type != TimelineAsset::Kind::Transform)) continue;
				auto it = d.Bindings.find(track.SlotId);
				if (it != d.Bindings.end() && track.At(std::min(clock.Tick, clock.Asset->DurationTicks - 1)).A)
					m_AnimDirectedScratch.insert(it->second);
			}
		}
		for (auto raw : m_AnimActorsScratch)
		{
			if (!m_RuntimeRunning || !m_Registry.valid(raw)) continue;
			Entity entity(raw, this);
			auto* animator = m_Registry.try_get<AnimatorComponent>(raw);
			auto* mesh = m_Registry.try_get<SkinnedMeshComponent>(raw);
			if (!animator || !mesh || !mesh->Enabled || !IsActiveInHierarchy(entity)) continue;
			auto& a = *animator;
			if (!a.Enabled || !a.RootMotion || !a.RootMotionTarget || a.BindingKind != AnimatorTargetKind::Skeletal) continue;
			m_RenderCache.ResolveGeometry(*mesh);
			if (!ResolveSkinnedMeshSkeleton(*mesh)) continue;
			auto& state = a.Runtime;
			const auto id = entity.GetUUID();
			const auto previous = state.Graph.Clock.CumulativeSeconds;
			SynchronizeUnifiedSkeletalAnimator(a, mesh, delta, true);
			auto& motion = state.Motion;
			motion = {};
			motion.StepId = m_MotionStep;
			motion.Prepared = true;
			if (state.ExtractBone >= 0) ++state.PoseRevision;
			state.ExtractBone = -1;
			if (m_AnimDirectedScratch.contains(id) || entity.HasComponent<BoneAttachmentComponent>() ||
				entity.HasComponent<Rigidbody3D>() || entity.HasComponent<Rigidbody2D>())
			{
				motion.Status = "Timeline, attachment or rigid body owns motion";
				continue;
			}
			if (a.RootMotionTarget != 1 && a.RootMotionTarget != 2) { motion.Status = "Invalid target"; continue; }
			if (a.RootMotionTarget == 1 && !entity.HasComponent<CharacterController3D>())
			{ motion.Status = "Missing controller"; continue; }
			bool uniform = true;
			for (Entity node = entity; node; node = GetParent(node))
			{
				auto scale = node.ReadComponent<Transform>()._LocalScale;
				if (!(scale.x > 0 && std::abs(scale.x - scale.y) < 1e-5f && std::abs(scale.x - scale.z) < 1e-5f))
				{ uniform = false; break; }
			}
			if (!uniform) { motion.Status = "Requires positive uniform scale"; continue; }
			motion.Status = "No motion sampled";
			ApplyRootMotion(*this, entity, *mesh, a, previous != state.Graph.Clock.CumulativeSeconds ? delta : 0);
			if (!motion.Status.empty()) continue;
			const auto tr = entity.ReadComponent<Transform>();
			if (a.RootMotionTarget == 1)
			{
				EnsurePhysics3DSynced();
				motion.Requested.y = 0;
				glm::quat yaw(motion.Rotation.w, 0, motion.Rotation.y, 0);
				motion.Rotation = glm::dot(yaw, yaw) > 1e-8f ? glm::normalize(yaw) : glm::quat(1, 0, 0, 0);
				auto rotation = glm::normalize(motion.Rotation * glm::quat(tr._Rotation));
				bool ok = m_Physics3DWorld && m_Physics3DWorld->MoveCharacter(*this, id, motion.Requested, dt, &rotation);
				motion.Status = ok ? "Character Controller" : "Explicit Move or unavailable controller";
				motion.Actual = entity.ReadComponent<Transform>()._Translation - tr._Translation;
			}
			else
			{
				auto d = motion.Requested;
				auto q = motion.Rotation;
				float data[] = { d.x, d.y, d.z, q.x, q.y, q.z, q.w, dt };
				bool handled = Scripting::ScriptEngine::Get().DispatchRootMotion(m_ScriptSceneSessionID, id, m_MotionStep, data);
				if (!m_Registry.valid(raw) || !entity.HasComponent<AnimatorComponent>() || !entity.HasComponent<Transform>()) continue;
				auto& result = entity.GetComponent<AnimatorComponent>().Runtime.Motion;
				if (result.StepId != m_MotionStep) continue;
				result.Status = handled ? "Script" : "No active IRootMotionReceiver";
				result.Actual = entity.ReadComponent<Transform>()._Translation - tr._Translation;
			}
		}
	}

	void Scene::AdvanceAnimations3D(float delta, bool editor)
	{
		TC_PROFILE_SCOPE("Advance skeletal poses");
		const bool validDelta = std::isfinite(delta) && delta > 0.0f;

		m_AnimSocketsScratch.clear();
		for (auto raw : m_Registry.view<VirtualCamera>())
		{
			const auto& v = m_Registry.get<VirtualCamera>(raw);
			if (!v.Enabled) continue;
			for (uint64_t id : { v.FollowEnabled ? v.Follow : 0, v.LookAtEnabled ? v.LookAt : 0 })
			{
				Entity e = id ? FindEntityByUUID(UUID(id)) : Entity{};
				if (!e || !e.HasComponent<BoneAttachmentComponent>()) continue;
				auto owner = e.ReadComponent<BoneAttachmentComponent>().Target;
				if (!uint64_t(owner) && GetParent(e)) owner = GetParent(e).GetUUID();
				m_AnimSocketsScratch.insert(owner);
			}
		}

		// Primary camera position for distance-based Animation LOD (opt-in and bypassed by AlwaysUpdate).
		bool hasCameraPos = false;
		glm::vec3 cameraPos{ 0.0f };
		if (!editor)
		{
			Entity cam = GetPrimaryCameraEntity();
			if (cam && cam.HasComponent<Transform>())
			{
				cameraPos = cam.ReadComponent<Transform>()._Translation;
				hasCameraPos = true;
			}
		}

		struct Anim3DJob { SkinnedMeshComponent* Mesh = nullptr; Animator3DComponent* Anim = nullptr; };
		struct UnifiedJob { entt::entity Raw = entt::null; SkinnedMeshComponent* Mesh = nullptr; AnimatorComponent* Anim = nullptr; bool Done = false; };
		thread_local std::vector<Anim3DJob> legacyJobs;
		thread_local std::vector<UnifiedJob> unifiedJobs;
		legacyJobs.clear();
		unifiedJobs.clear();

		// Phase 1 (Main Thread): Synchronize state machines, clocks, Root Motion,
		// Animation LOD tiers, and pre-resolve scene targets & palettes.
		for (auto raw : m_Registry.view<Animator3DComponent>())
		{
			auto& a = m_Registry.get<Animator3DComponent>(raw);
			Entity entity(raw, this);
			if (!a.Enabled || (editor ? !IsVisibleInEditorScene(entity) : !IsActiveInHierarchy(entity)))
				continue;

			auto* mesh = m_Registry.try_get<SkinnedMeshComponent>(raw);
			bool hasValidMesh = false;
			if (mesh && mesh->Enabled)
			{
				m_RenderCache.ResolveGeometry(*mesh);
				hasValidMesh = ResolveSkinnedMeshSkeleton(*mesh);
			}

			SynchronizeAnimator3DState(a, hasValidMesh ? mesh : nullptr,
				validDelta ? delta : 0.0f, validDelta);

			bool lodAllowsEval = true;
			if (a.EnableAnimationLOD && !a.AlwaysUpdate && hasCameraPos && entity.HasComponent<Transform>())
			{
				const float dist = glm::distance(cameraPos, entity.ReadComponent<Transform>()._Translation);
				a.Runtime.CurrentLODTier = ComputeAnimationLODTier(dist);
				const float interval = AnimationLODInterval(a.Runtime.CurrentLODTier);
				if (interval > 0.0f && validDelta && mesh && mesh->Palette && !mesh->Bones.empty())
				{
					a.Runtime.LODAccumulator += delta;
					if (a.Runtime.LODAccumulator + 1e-6f < interval)
						lodAllowsEval = false;
					else
						a.Runtime.LODAccumulator = std::fmod(a.Runtime.LODAccumulator, interval);
				}
			}
			else
			{
				a.Runtime.CurrentLODTier = AnimationLODTier::Full;
				a.Runtime.LODAccumulator = 0.0f;
			}

			if (hasValidMesh && lodAllowsEval && (a.AlwaysUpdate || a.EnableAnimationLOD || m_AnimSocketsScratch.contains(entity.GetUUID()))
				&& (a.Runtime.EvaluatedPoseRevision != a.Runtime.PoseRevision || !mesh->Palette || mesh->Bones.empty()))
			{
				if (!mesh->Palette) mesh->Palette = CreateRef<std::vector<glm::mat4>>();
				legacyJobs.push_back({ mesh, &a });
			}
		}

		for (auto raw : m_Registry.view<AnimatorComponent>())
		{
			auto& a = m_Registry.get<AnimatorComponent>(raw);
			Entity entity(raw, this);
			const bool active=a.BindingKind==AnimatorTargetKind::Skeletal && a.Enabled &&
				(editor ? IsVisibleInEditorScene(entity) : IsActiveInHierarchy(entity));
			auto* mesh = m_Registry.try_get<SkinnedMeshComponent>(raw);
			// Gameplay time advances once per fixed step, including on actors whose
			// base motion was prepared before physics or whose pose is culled.
			if (auto* m=a.Runtime.Montage.get(); m && !editor && (m->Instance || m->FadeLeft))
			{
				const auto& b=m->Binding ? m->Binding : m->Tail.Binding;
				if (!active || !mesh || a.Runtime.Directed.Owner || !b || !b->Current(a,*mesh))
				{
					m->Stop(m->Instance,a.Runtime.Directed.Owner ? MontagePlayer::Reason::Interrupted : MontagePlayer::Reason::Invalidated,0);
					m->Tail={};
					m->FadeLeft=0;
					++a.Runtime.PoseRevision;
				}
				else if (validDelta && m->LastStep!=m_MotionStep && !a.Runtime.Graph.Paused)
				{
					m->LastStep=m_MotionStep;
					m->Advance(double(delta)*std::clamp(a.Speed,0.f,100.f));
					++a.Runtime.PoseRevision;
				}
			}
			if (!active) continue;
			bool hasValidMesh = false;
			if (mesh && mesh->Enabled)
			{
				m_RenderCache.ResolveGeometry(*mesh);
				hasValidMesh = ResolveSkinnedMeshSkeleton(*mesh);
			}
			const auto before = a.Runtime.Graph.Clock.CumulativeSeconds;
			const auto oldRevision = a.Runtime.PoseRevision;
			const bool prepared = !editor && a.Runtime.Motion.Prepared && a.Runtime.Motion.StepId == m_MotionStep;
			a.Runtime.Motion.Prepared = false;
			if (!prepared)
				SynchronizeUnifiedSkeletalAnimator(a, hasValidMesh ? mesh : nullptr,
					validDelta ? delta : 0.0f, validDelta);
			const int oldBone = a.Runtime.ExtractBone;
			if (!prepared || a.Runtime.Directed.Owner) a.Runtime.ExtractBone = -1;
			if (!editor && !prepared && hasValidMesh && a.RootMotion && a.RootMotionTarget == 0 && !a.Runtime.Directed.Owner &&
				!m_TimelineOutputs.Transforms.contains(entity.GetUUID()) && !entity.HasComponent<Rigidbody2D>() &&
				!entity.HasComponent<Rigidbody3D>() && !entity.HasComponent<CharacterController3D>() &&
				!entity.HasComponent<BoneAttachmentComponent>())
			{
				const bool moved = oldRevision != a.Runtime.PoseRevision && a.Runtime.Graph.Clock.CumulativeSeconds != before;
				ApplyRootMotion(*this, entity, *mesh, a, moved && validDelta ? delta : 0.f);
			}
			if (oldBone != a.Runtime.ExtractBone) ++a.Runtime.PoseRevision;

			bool lodAllowsEval = true;
			if (a.EnableAnimationLOD && !a.AlwaysUpdate && hasCameraPos && entity.HasComponent<Transform>())
			{
				const float dist = glm::distance(cameraPos, entity.ReadComponent<Transform>()._Translation);
				a.Runtime.CurrentLODTier = ComputeAnimationLODTier(dist);
				const float interval = AnimationLODInterval(a.Runtime.CurrentLODTier);
				if (interval > 0.0f && validDelta && mesh && mesh->Palette && !mesh->Bones.empty())
				{
					a.Runtime.LODAccumulator += delta;
					if (a.Runtime.LODAccumulator + 1e-6f < interval)
						lodAllowsEval = false;
					else
						a.Runtime.LODAccumulator = std::fmod(a.Runtime.LODAccumulator, interval);
				}
			}
			else
			{
				a.Runtime.CurrentLODTier = AnimationLODTier::Full;
				a.Runtime.LODAccumulator = 0.0f;
			}

			if (hasValidMesh && lodAllowsEval && (a.AlwaysUpdate || a.EnableAnimationLOD || m_AnimSocketsScratch.contains(entity.GetUUID()))
				&& (a.Runtime.EvaluatedPoseRevision != a.Runtime.PoseRevision || !mesh->Palette || mesh->Bones.empty()))
			{
				if (!mesh->Palette) mesh->Palette = CreateRef<std::vector<glm::mat4>>();
				PreResolvePoseTargets(*this, entity, a);
				unifiedJobs.push_back({ raw, mesh, &a, false });
			}
		}

		// Phase 2 (Parallel): Legacy Animator3D poses + Stage A of unified skeletal poses.
		if (!legacyJobs.empty())
		{
			auto* legacyData = legacyJobs.data();
			RunAnimationParallel(legacyJobs.size(), [legacyData](size_t i) {
				EvaluateSkeletalPose(*legacyData[i].Mesh, legacyData[i].Anim);
			});
		}

		if (!unifiedJobs.empty())
		{
			auto* unifiedData = unifiedJobs.data();
			RunAnimationParallel(unifiedJobs.size(), [unifiedData](size_t i) {
				unifiedData[i].Done = EvaluateUnifiedPoseWorkerStep(*unifiedData[i].Mesh, *unifiedData[i].Anim, false);
			});

			// Phase 3 & 4: Main-thread physics raycast barrier -> Parallel IK solve & bone matrices.
			thread_local std::vector<size_t> pendingIndices;
			for (;;)
			{
				pendingIndices.clear();
				for (size_t i = 0; i < unifiedJobs.size(); ++i)
				{
					if (!unifiedJobs[i].Done)
					{
						ExecuteMainThreadFootQueries(*this, Entity(unifiedJobs[i].Raw, this), *unifiedJobs[i].Anim);
						pendingIndices.push_back(i);
					}
				}
				if (pendingIndices.empty()) break;
				auto* pendingData = pendingIndices.data();
				RunAnimationParallel(pendingIndices.size(), [unifiedData, pendingData](size_t k) {
					auto& job = unifiedData[pendingData[k]];
					job.Done = EvaluateUnifiedPoseWorkerStep(*job.Mesh, *job.Anim, true);
				});
			}
		}

		// Phase 5 (Main Thread): Update BoneAttachment transforms for AlwaysUpdate targets
		// right away during the update phase so scripts observe fresh offscreen sockets.
		for (auto raw : m_Registry.view<BoneAttachmentComponent, Transform>())
		{
			Entity socket(raw, this);
			const auto& bind = socket.GetComponent<BoneAttachmentComponent>();
			if (!bind.Enabled || (editor ? !IsVisibleInEditorScene(socket) : !IsActiveInHierarchy(socket)))
				continue;
			const Entity target = uint64_t(bind.Target)
				? FindEntityByUUID(bind.Target) : GetParent(socket);
			if (!target || !target.HasComponent<SkinnedMeshComponent>())
				continue;
			const auto* a3d = m_Registry.try_get<Animator3DComponent>(static_cast<entt::entity>(target));
			const auto* unified = m_Registry.try_get<AnimatorComponent>(static_cast<entt::entity>(target));
			const bool alwaysUpdate = (unified && unified->BindingKind == AnimatorTargetKind::Skeletal && unified->AlwaysUpdate)
				|| (a3d && a3d->AlwaysUpdate);
			if (!alwaysUpdate && !m_AnimSocketsScratch.contains(target.GetUUID()))
				continue;
			const auto& mesh = target.GetComponent<SkinnedMeshComponent>();
			if (!mesh.Enabled || !mesh.Model)
				continue;
			const int index = mesh.Model->GetSkeleton().FindBone(bind.Bone);
			if (index < 0 || size_t(index) >= mesh.Bones.size())
				continue;
			SetWorldTransform(socket, GetRuntimeRenderTransform(target.GetUUID()) * mesh.Bones[index]
				* Math::ComposeTransform(bind.Offset, bind.Rotation, bind.Scale));
		}
	}

	void Scene::SubmitSkinnedMeshes(bool editor)
	{
		const Frustum camera(Renderer3D::GetViewProjection());
		const auto shadows = Renderer3D::GetShadowViewProjections();
		for (auto raw : m_Registry.view<SkinnedMeshComponent, Transform, ID>())
		{
			Entity entity(raw, this);
			auto& mesh = m_Registry.get<SkinnedMeshComponent>(raw);
			if (!mesh.Enabled || (editor ? !IsVisibleInEditorScene(entity) : !IsActiveInHierarchy(entity)))
				continue;
			m_RenderCache.ResolveGeometry(mesh);
			if (!ResolveSkinnedMeshSkeleton(mesh))
				continue;
			auto* unified = m_Registry.try_get<AnimatorComponent>(raw);
			const bool useUnified = (unified && unified->BindingKind == AnimatorTargetKind::Skeletal);
			auto* a = useUnified ? nullptr : m_Registry.try_get<Animator3DComponent>(raw);
			const auto world = GetRuntimeRenderTransform(entity.GetUUID());
			const bool alwaysUpdate = (useUnified && unified->AlwaysUpdate) || (a && a->AlwaysUpdate);
			glm::vec3 lo, hi;
			if (mesh.Model->GetBounds(lo, hi) && !alwaysUpdate)
			{
				const glm::vec3 padding(std::max(0.0f, mesh.BoundsPadding));
				const auto bounds = RenderBounds::Transform(lo - padding, hi + padding, world);
				if (!camera.Intersects(bounds) && (!mesh.CastShadows || std::none_of(shadows.begin(), shadows.end(),
					[&](const auto& vp) { return Frustum(vp).Intersects(bounds); })))
					continue;
			}

			// Pure read/lazy-cache pose evaluation: never advances clocks or state machines.
			// Multiple cameras or shadow passes reuse the exact evaluated palette for the current PoseRevision.
			// Skip overwriting bone palette while Ragdoll owns the skeleton (Physical or Recovering blend)
			const auto* rag = m_Registry.try_get<RagdollComponent>(raw);
			const bool ragdollOwnsPose = rag && rag->Enabled && rag->RuntimeState != 0 && mesh.Palette && !mesh.Bones.empty();
			if (!ragdollOwnsPose)
			{
				if (useUnified && unified->Enabled)
				{
					if (unified->Runtime.ModelIdentity != mesh.Model.get()
						|| unified->Runtime.CurrentRig == nullptr
						|| unified->Runtime.Restart != unified->Runtime.AppliedRestart)
					{
						SynchronizeUnifiedSkeletalAnimator(*unified, &mesh, 0.0f, false);
					}
					const bool lodThrottled = unified->EnableAnimationLOD && !unified->AlwaysUpdate && !editor
						&& mesh.Palette && !mesh.Bones.empty();
					if (!lodThrottled && (unified->Runtime.EvaluatedPoseRevision != unified->Runtime.PoseRevision
						|| !mesh.Palette || mesh.Bones.empty()))
					{
						EvaluateUnifiedSkeletalPose(*this, entity, mesh, *unified);
					}
				}
				else if (a && a->Enabled)
				{
					if (a->Runtime.ModelIdentity != mesh.Model.get()
						|| a->Runtime.CurrentRig == nullptr
						|| a->Runtime.Restart != a->Runtime.AppliedRestart)
					{
						SynchronizeAnimator3DState(*a, &mesh, 0.0f, false);
					}
					const bool lodThrottled = a->EnableAnimationLOD && !a->AlwaysUpdate && !editor
						&& mesh.Palette && !mesh.Bones.empty();
					if (!lodThrottled && (a->Runtime.EvaluatedPoseRevision != a->Runtime.PoseRevision
						|| !mesh.Palette || mesh.Bones.empty()))
					{
						EvaluateSkeletalPose(mesh, a, this, entity.GetUUID());
					}
				}
				else if (!mesh.Palette || mesh.Bones.empty())
				{
					EvaluateSkeletalPose(mesh, nullptr);
				}
			}

			// Evaluate Blend Shapes / Morph Targets on skinned character submeshes (preserves GPU skin weights)
			const auto* weights=&mesh.MorphWeights;
			if (a && a->Enabled && !a->AvatarMapping.empty()) {
				auto& controls=BindControls(*a,mesh);
				if (!controls.Channels.empty()) {
					controls.Weights=mesh.MorphWeights;
					const float duration=controls.Target.ExpressionDuration;
					const float t=a->Loop ? std::fmod(a->Runtime.Time,duration) : std::min(a->Runtime.Time,duration);
					for (auto [curve,index]:controls.Channels) {
						if (controls.Weights.size()<=index) controls.Weights.resize(index+1);
						controls.Weights[index]=controls.Target.Expressions[curve].Sample(t);
					}
					weights=&controls.Weights;
				}
			}
			if (weights->empty()) {
				mesh.MorphedSubmeshes.clear();
				mesh.ActiveMorphTargets=0;
				mesh.AppliedMorphModel=nullptr;
			}
			if (!mesh.Model->GetMorphTargets().empty() && !weights->empty())
			{
				uint64_t wh = 14695981039346656037ULL;
				bool anyWeight = false;
				for (float w : *weights) {
					if (std::abs(w) > 1e-5f) anyWeight = true;
					uint32_t bits = 0; std::memcpy(&bits, &w, sizeof(uint32_t));
					wh ^= bits; wh *= 1099511628211ULL;
				}
				if (mesh.AppliedMorphModel != mesh.Model.get() || mesh.AppliedMorphHash != wh
					|| (anyWeight && mesh.MorphedSubmeshes.size() != mesh.Model->GetSubmeshes().size()))
				{
					mesh.AppliedMorphModel = mesh.Model.get();
					mesh.AppliedMorphHash = wh;
					const auto& parts = mesh.Model->GetSubmeshes();
					const auto& modelMorphs = mesh.Model->GetMorphTargets();
					if (!anyWeight) {
						mesh.MorphedSubmeshes.clear();
						mesh.ActiveMorphTargets = 0;
					} else {
						mesh.MorphedSubmeshes.resize(parts.size());
						size_t vertexOffset = 0;
						uint32_t maxActive = 0;
						for (size_t sj = 0; sj < parts.size(); ++sj) {
							mesh.MorphedSubmeshes[sj].reset();
							const auto& part = parts[sj];
							if (!part.Mesh || !part.Mesh->GetVertices() || part.Mesh->GetVertices()->empty()) continue;
							const auto& baseVerts = *part.Mesh->GetVertices();
							const size_t vc = baseVerts.size();
							MorphTargetChunk chunk;
							chunk.BaseVertexCount = static_cast<uint32_t>(vc);
							chunk.Targets.reserve(modelMorphs.size());
							for (const auto& mt : modelMorphs) {
								MorphTargetDef def;
								def.Name = mt.Name;
								def.DefaultWeight = 0.0f;
								const auto copyVec3Slice = [](const std::vector<std::array<float, 3>>& src,
								                              size_t offset, size_t count,
								                              std::vector<glm::vec3>& dst) {
									size_t start = 0;
									if (src.size() >= offset + count)
										start = offset;
									else if (src.size() != count)
										return;
									dst.resize(count);
									for (size_t k = 0; k < count; ++k) {
										const auto& a = src[start + k];
										dst[k] = glm::vec3(a[0], a[1], a[2]);
									}
								};
								copyVec3Slice(mt.PositionDeltas, vertexOffset, vc, def.PositionDeltas);
								copyVec3Slice(mt.NormalDeltas, vertexOffset, vc, def.NormalDeltas);
								chunk.Targets.push_back(std::move(def));
							}
							std::vector<Vertex> deformed;
							const MorphEvalReport rep = MorphTargetEvaluator::Evaluate(baseVerts, chunk, *weights, deformed);
							maxActive = std::max(maxActive, rep.ActiveTargetCount);
							if (!rep.BypassedZeroWeight && !deformed.empty()) {
								auto dm = Mesh::Create(deformed, part.Mesh->GetTriangleIndices());
								if (part.Mesh->HasSkin()) dm->SetSkin(part.Mesh->GetSkin());
								mesh.MorphedSubmeshes[sj] = std::move(dm);
							}
							vertexOffset += vc;
						}
						mesh.ActiveMorphTargets = maxActive;
					}
				}
			}

			SH9 probeSH; float probeWeight = 0.0f;
			const bool hasProbe = LightmapBaker::EvaluateLightProbesAt(*this, glm::vec3(world[3]), probeSH, probeWeight);
			size_t i = 0;
			for (const auto& part : mesh.Model->GetSubmeshes())
			{
				Renderer3D::Surface surface;
				surface.CastShadows = mesh.CastShadows;
				surface.ReceiveShadows = mesh.ReceiveShadows;
				surface.BoundsPadding = mesh.BoundsPadding;
				surface.Skin = mesh.Palette;
				if (hasProbe) {
					surface.ProbeSH = probeSH.Coeffs;
					surface.ProbeWeight = probeWeight;
				}
				const auto override = mesh.SlotMaterial(i);
				surface.Material = override ? override : part.Material;
				Renderer3D::SetSurface(surface);
				const Ref<Mesh>& drawMesh = (i < mesh.MorphedSubmeshes.size() && mesh.MorphedSubmeshes[i]) ? mesh.MorphedSubmeshes[i] : part.Mesh;
				Renderer3D::DrawMesh(drawMesh, world, override ? nullptr : part.DiffuseTexture,
					override ? mesh.Color : mesh.Color * part.DiffuseColor, part.UseTexture, int(raw));
				++i;
			}
		}
		Renderer3D::SetSurface({});

		// Keep editor/first-frame sockets synchronized if SubmitSkinnedMeshes lazily evaluated a newly visible mesh.
		for (auto raw : m_Registry.view<BoneAttachmentComponent, Transform>())
		{
			Entity socket(raw, this);
			const auto& bind = socket.GetComponent<BoneAttachmentComponent>();
			if (!bind.Enabled || (editor ? !IsVisibleInEditorScene(socket) : !IsActiveInHierarchy(socket)))
				continue;
			const Entity target = uint64_t(bind.Target)
				? FindEntityByUUID(bind.Target) : GetParent(socket);
			if (!target || !target.HasComponent<SkinnedMeshComponent>())
				continue;
			const auto& mesh = target.GetComponent<SkinnedMeshComponent>();
			if (!mesh.Enabled || !mesh.Model)
				continue;
			const int index = mesh.Model->GetSkeleton().FindBone(bind.Bone);
			if (index < 0 || size_t(index) >= mesh.Bones.size())
				continue;
			SetWorldTransform(socket, GetRuntimeRenderTransform(target.GetUUID()) * mesh.Bones[index]
				* Math::ComposeTransform(bind.Offset, bind.Rotation, bind.Scale));
		}
	}
}
