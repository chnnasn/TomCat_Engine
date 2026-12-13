#include "tcpch.h"
#include "Scene.h"
#include "Entity.h"
#include "PoseSolver.h"
#include "TomCat/Scripting/ScriptEngine.h"
#include "TomCat/Asset/TimelineAsset.h"
#include "TomCat/Asset/BoneSampling.h"
#include "TomCat/Asset/Advanced2DAuthoringAssets.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Renderer/Renderer3D.h"
#include <glm/gtc/matrix_transform.hpp>
#include <unordered_set>

namespace TomCat {
	namespace {

		float ClipTime(const SkeletonArtifact& rig, int index, float time, bool loop)
		{
			if (index < 0 || size_t(index) >= rig.Clips.size())
				return 0.0f;
			const float duration = rig.Clips[index].Duration;
			return duration > 0.0f && loop
				? std::fmod(std::max(0.0f, time), duration)
				: std::clamp(time, 0.0f, duration);
		}

		struct ResolvedSkeletalMotion
		{
			const SkeletonArtifact* Rig = nullptr;
			Ref<const SkeletonArtifact> ExternalOwner;
			int ClipIndex = -1;
			bool External = false;
			bool Valid = false;
		};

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

		void EvaluateSkeletalPose(SkinnedMeshComponent& mesh, Animator3DComponent* a)
		{
			const auto& rig = mesh.Model->GetSkeleton();
			std::vector<BonePose> pose;
			if (a && a->Enabled)
			{
				auto& state = a->Runtime;
				const bool useGraph = (state.Graph.Graph != nullptr
					&& state.Graph.Graph->TargetKind == AnimatorTargetKind::Skeletal
					&& state.Graph.Initialized);

				if (useGraph)
				{
					// Graph-driven skeletal pose sampling (with optional non-interruptible transition blend).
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
							std::vector<BonePose> from;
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
					// Direct clip + CrossFade mode.
					const bool useExternal = state.ExternalSkeleton != nullptr && state.CurrentRig == state.ExternalSkeleton.get();
					const SkeletonArtifact& activeRig = useExternal ? *state.ExternalSkeleton : rig;
					if (useExternal)
						rig.SampleFrom(activeRig, state.Current, ClipTime(activeRig, state.Current, state.Time, a->Loop), pose);
					else
						rig.Sample(state.Current, ClipTime(rig, state.Current, state.Time, a->Loop), pose);

					if (state.Previous >= 0 && state.BlendTime < a->BlendDuration && a->BlendDuration > 0.0f)
					{
						std::vector<BonePose> from;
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
						std::vector<BonePose> ovPose;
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
				++state.PoseRevision;
			}

			// Graph-driven Skeletal Controller path via shared AnimatorCore.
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

			// Direct clip + CrossFade path (always updates clock, clip index, and restart epoch even offscreen).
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
				// Resolve leaf indices against the live mesh at sampling time. Re-importing
				// a clip invalidates the pose without restarting a compatible state clock.
				if (rt.BoundDependencyRevision != assets.GetImportRevision())
				{
					rt.BoundDependencyRevision = assets.GetImportRevision();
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
				++state.PoseRevision;
			}

			HydrateUnifiedSkeletalController(a);

			auto& instance = state.Graph;
			if (instance.Graph && hasRig && !instance.Graph->PoseProgram.empty())
			{
				const auto& rig = mesh->Model->GetSkeleton();
				if (state.CurrentRig && state.CurrentRig != &rig && !state.ExternalSkeleton) state.Layers.clear();
				for (const auto& n : instance.Graph->PoseProgram)
				{
					auto [it, fresh] = state.Layers.try_emplace(n.Id);
					auto& layer = it->second;
					if (fresh)
					{
						layer.Root = PoseSolver::Resolve(rig, n.Bone);
						layer.Middle = PoseSolver::Resolve(rig, n.Middle);
						layer.Tip = PoseSolver::Resolve(rig, n.Tip);
						if ((n.Op == PoseOp::LayerMask || n.Op == PoseOp::Additive) && !n.Bone.empty() && layer.Root >= 0)
							for (size_t i=0; i<rig.Bones.size(); ++i)
								if (rig.IsDescendantOf(int(i), layer.Root)) layer.Mask.push_back(uint16_t(i));
					}
					if (n.Op == PoseOp::OneShot && n.Parameter)
					{
						bool active = instance.Parameters[instance.Graph->FindParameterById(n.Parameter)].BoolValue;
						if (active && !layer.Trigger) layer.Time = 0;
						layer.Trigger = active;
					}
					if (advanceClock && !instance.Paused && !instance.Stopped)
						layer.Time += delta * n.Speed * std::clamp(a.Speed,0.f,100.f);
				}
				if (advanceClock) ++state.PoseRevision;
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
					if (advanceClock && delta > 0.0f)
					{
						if (AnimatorCore::Tick(state.Graph, static_cast<double>(delta),
							std::clamp(a.Speed, 0.0f, 100.0f), a.LoopOverride, query))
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

		void BlendPose(std::vector<BonePose>& base, const std::vector<BonePose>& target, float weight)
		{
			for (size_t i = 0; i < std::min(base.size(),target.size()); ++i)
			{
				base[i].Translation = glm::mix(base[i].Translation,target[i].Translation,weight);
				base[i].Scale = glm::mix(base[i].Scale,target[i].Scale,weight);
				base[i].Rotation = glm::normalize(glm::slerp(base[i].Rotation,target[i].Rotation,weight));
			}
		}

		bool SampleMotion(const SkeletonArtifact& rig, AssetHandle mesh, const AnimatorMotionRef& motion,
			const BlendTree1D* tree, float x, double time, bool loop, std::vector<BonePose>& out,
			const AnimatorGraphInstance* graph=nullptr,const AnimatorControllerAsset* controller=nullptr,
			int extract=-1,double step=0,bool rigid=false)
		{
			TC_PROFILE_SCOPE("Skeletal motion sampling");
			auto sample = [&](const AnimatorMotionRef& ref,double phase,std::vector<BonePose>& result) {
				const auto clip = ResolveMotionRefForSkeleton(rig,mesh,ref);
				if (!clip.Valid) return false;
				const float duration = clip.Rig->Clips[clip.ClipIndex].Duration;
				if (!(duration > 0)) return false;
				const double period=tree ? tree->CycleSeconds : duration;
				if (!(period>0)) return false;
				double end=time/period+phase;
				auto seconds = [&](double u) { return float(std::clamp(u,0.,1.)*duration); };
				const float now = seconds(loop ? end-std::floor(end) : end);
				if (extract<0) {
					if (clip.External) rig.SampleFrom(*clip.Rig,clip.ClipIndex,now,result);
					else rig.Sample(clip.ClipIndex,now,result);
					return true;
				}
				if (size_t(extract)>=rig.Bones.size()) return false;
				auto at = [&](float t) {
					return SampleLocalBone(rig,extract,clip.External ? clip.Rig : nullptr,clip.ClipIndex,t);
				};
				// During extraction the whole tree blends one local delta per leaf.
				// The visible pose is still evaluated separately after physics.
				result.resize(1);
				auto& root=result.front();
				root=at(now);
				// Compute a per-leaf delta before blending, so changing weights cannot
				// move the actor between unrelated absolute root positions.
				double begin=std::max(0.,time-step)/period+phase;
				const auto start=at(seconds(loop ? begin-std::floor(begin) : begin));
				if (rigid)
				{
					// Concatenate inverse(start) * cycle^n * end in local space.
					glm::quat q = glm::inverse(start.Rotation);
					glm::vec3 d = q * -start.Translation;
					double n = loop ? std::floor(end)-std::floor(begin) : 0;
					if (n >= 1)
					{
						const auto first=at(0), last=at(duration);
						auto turn = last.Rotation * glm::inverse(first.Rotation);
						auto stride = last.Translation - turn * first.Translation;
						for (; n >= 1; n = std::floor(n / 2))
						{
							if (std::fmod(n, 2.) >= 1)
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
				glm::vec3 delta=root.Translation-start.Translation;
				auto rotation=root.Rotation*glm::inverse(start.Rotation);
				if (loop && std::floor(end)>std::floor(begin))
				{
					double cycles=std::floor(end)-std::floor(begin);
					const auto first=at(0), last=at(duration);
					delta+=float(cycles)*(last.Translation-first.Translation);
					auto cycle=last.Rotation*glm::inverse(first.Rotation);
					auto power=glm::quat(1,0,0,0);
					for (;cycles>=1;cycles=std::floor(cycles/2))
					{
						if (std::fmod(cycles,2.)>=1) power=glm::normalize(power*cycle);
						cycle=glm::normalize(cycle*cycle);
					}
					rotation=root.Rotation*glm::inverse(first.Rotation)*power*first.Rotation*glm::inverse(start.Rotation);
				}
				root.Translation=delta;
				root.Rotation=glm::normalize(rotation);
				return true;
			};
			if (!tree) return sample(motion,0,out);
			TC_PROFILE_SCOPE("Blend Tree");
			auto value=[&](uint64_t id){
				if (graph && graph->Graph)
				{
					auto i=graph->Graph->FindParameterById(id);
					if (i<graph->Parameters.size()) return graph->Parameters[i].FloatValue;
				}
				if (controller) for (auto& p : controller->Parameters) if (p.Id==id) return p.FloatValue;
				return 0.f;
			};
			int budget=256;
			auto visit=[&](auto&& self,const BlendTree1D& node,double phase,int level,std::vector<BonePose>& dst)->bool {
				if (level>8 || node.Children.size()>32) return false;
				auto weights=node.EvaluateWeights(node.ParameterXId==tree->ParameterXId ? x : value(node.ParameterXId),
					node.ParameterYId ? value(node.ParameterYId) : 0.f);
				float total=0;
				std::vector<BonePose> scratch;
				for (size_t i=0;i<node.Children.size();++i)
				{
					if (weights[i]<=0) continue;
					if (--budget<0) return false;
					auto& child=node.Children[i];
					auto& result=total>0 ? scratch : dst;
					if (child.TreeId)
					{
						const BlendTree1D* nested=nullptr;
						if (graph && graph->Graph)
						{
							auto it=graph->Graph->BlendTrees.find(child.TreeId);
							if (it!=graph->Graph->BlendTrees.end()) nested=&it->second;
						}
						if (controller) for (auto& t : controller->BlendTrees) if (t.Id==child.TreeId) nested=&t;
						if (!nested || !self(self,*nested,phase+child.PhaseOffset,level+1,result)) continue;
					}
					else
					{
						auto kind=uint64_t(child.ClipHandle) ? AnimatorMotionKind::SkeletalClipAsset : AnimatorMotionKind::SkeletalClipName;
						if (!sample({kind,child.ClipHandle,child.ClipName},phase+child.PhaseOffset,result)) continue;
					}
					if (total>0) BlendPose(dst,result,weights[i]/(total+weights[i]));
					total+=weights[i];
				}
				return total>0;
			};
			return visit(visit,*tree,0,1,out);
		}

		void ApplyRootMotion(Scene& scene,Entity entity,SkinnedMeshComponent& mesh,AnimatorComponent& a,float delta)
		{
			auto& state=a.Runtime;
			auto& g=state.Graph;
			auto& rig=mesh.Model->GetSkeleton();
			if (a.RootBone<0 || size_t(a.RootBone)>=rig.Bones.size())
			{
				g.LastDiagnostic="Invalid root motion bone index";
				state.ExtractBone=-1;
				return;
			}
			state.ExtractBone=a.RootBone;
			if (!g.Initialized || g.Paused || g.Stopped || delta<=0 || a.Speed<=0) return;
			std::vector<BonePose> roots;
			bool graph=g.Graph && !state.DirectSkeletalOverrideActive;
			auto evaluate=[&](const AnimatorMotionRef& m,double time,bool loop,float speed,std::vector<BonePose>& dst) {
				const BlendTree1D* tree=nullptr;
				float x=0;
				if (graph && m.Kind==AnimatorMotionKind::BlendTree)
				{
					auto it=g.Graph->BlendTrees.find(m.EntryId);
					if (it==g.Graph->BlendTrees.end()) return false;
					tree=&it->second;
					x=g.Parameters[g.Graph->FindParameterById(tree->ParameterXId)].FloatValue;
				}
				return SampleMotion(rig,mesh.MeshHandle,m,tree,x,time,loop,dst,&g,nullptr,a.RootBone,
					delta*std::clamp(a.Speed,0.f,100.f)*speed,a.RootMotionTarget!=0);
			};
			if (graph)
			{
				float speed=g.CurrentStateIndex<g.Graph->States.size() ? g.Graph->States[g.CurrentStateIndex].Speed : 1;
				if (!evaluate(g.ActiveMotion,g.Clock.CumulativeSeconds,g.ActiveLoop,speed,roots)) return;
				if (g.TransitionActive && g.TransitionBlendDuration>0)
				{
					std::vector<BonePose> from;
					if (evaluate(g.TransitionSourceMotion,g.TransitionSourceClock.CumulativeSeconds,g.TransitionSourceLoop,g.TransitionSourceSpeed,from))
						BlendPose(roots,from,1-std::clamp(float(g.TransitionBlendElapsed/g.TransitionBlendDuration),0.f,1.f));
				}
			}
			else
			{
				if (!g.Playing || !state.CurrentRig || state.Current<0 || size_t(state.Current)>=state.CurrentRig->Clips.size()) return;
				auto asset=state.DirectSkeletalOverrideActive ? state.DirectSkeletalClip : a.DefaultMotion.Asset;
				AnimatorMotionRef m{uint64_t(asset) ? AnimatorMotionKind::SkeletalClipAsset : AnimatorMotionKind::SkeletalClipName,
					asset,state.CurrentRig->Clips[state.Current].Name};
				if (!evaluate(m,state.Time,a.LoopOverride!=AnimatorLoopOverride::Once,1,roots)) return;
			}
			const auto& root=roots.front();
			auto& tr=entity.ReadComponent<Transform>();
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
			scene.SetLocalTransform(entity,tr._LocalTranslation+q*(root.Translation*tr._LocalScale),
				glm::eulerAngles(glm::normalize(q*root.Rotation)),tr._LocalScale);
		}

		void EvaluatePoseProgram(Scene& scene, Entity actor, const SkinnedMeshComponent& mesh,
			AnimatorComponent& animator, PoseSolver::Pose& pose)
		{
			using namespace PoseSolver;
			auto& state = animator.Runtime;
			auto& instance = state.Graph;
			const auto& program = instance.Graph->PoseProgram;
			if (program.empty() || state.Directed.Owner) return;
			const auto& rig = mesh.Model->GetSkeleton();
			auto world = actor.ReadComponent<Transform>().GetTransform();
			if (std::abs(glm::determinant(world)) < 1e-8f) return;
			auto inverse = glm::inverse(world);
			// Propagate demand backwards so disabled branches keep their clocks
			// but do not sample clips or issue IK queries. Count live edges only.
			auto weight = [&](const PoseNode& n) {
				if (!n.Parameter || n.Op == PoseOp::OneShot) return n.Weight;
				return n.Weight * std::clamp(instance.Parameters[instance.Graph->FindParameterById(n.Parameter)].FloatValue,0.f,1.f);
			};
			decltype(instance.Graph->PoseUses) uses;
			uses[program.back().Id] = 1;
			for (auto it=program.rbegin(); it!=program.rend(); ++it)
			{
				if (!uses.contains(it->Id)) { state.Layers[it->Id].Platform=0; continue; }
				if (it->A) ++uses[it->A];
				if (it->B && weight(*it)>0 && it->Op!=PoseOp::OneShot) ++uses[it->B];
			}
			std::unordered_map<uint64_t, Pose> cache;
			std::unordered_map<uint64_t, const PoseNode*> sources;
			std::unordered_set<uint64_t> invalid;
			state.IKResidual = 0;
			auto sample = [&](const PoseNode& n, double t, bool loop, Pose& out) {
				if (n.Op == PoseOp::BlendTree)
				{
					auto& tree = instance.Graph->BlendTrees.at(n.Tree);
					float value = instance.Parameters[instance.Graph->FindParameterById(tree.ParameterXId)].FloatValue;
					return SampleMotion(rig, mesh.MeshHandle, {}, &tree, value, t, loop, out, &instance);
				}
				auto kind = uint64_t(n.Asset) ? AnimatorMotionKind::SkeletalClipAsset : AnimatorMotionKind::SkeletalClipName;
				return SampleMotion(rig, mesh.MeshHandle, {kind,n.Asset,n.Clip}, nullptr, 0, t, loop, out);
			};
			auto duration = [&](const PoseNode& n) -> double {
				if (n.Op == PoseOp::BlendTree) return instance.Graph->BlendTrees.at(n.Tree).CycleSeconds;
				auto kind = uint64_t(n.Asset) ? AnimatorMotionKind::SkeletalClipAsset : AnimatorMotionKind::SkeletalClipName;
				auto clip = ResolveMotionRefForSkeleton(rig,mesh.MeshHandle,{kind,n.Asset,n.Clip});
				return clip.Valid ? clip.Rig->Clips[clip.ClipIndex].Duration : 0;
			};
			struct Contact { glm::vec3 Point{}, Normal{}; float Drop=0; bool Valid=false; };
			std::unordered_map<uint64_t,Contact> contacts;
			auto ground = [&](const PoseNode& n, const Pose& input) {
				Contact contact;
				auto& layer = state.Layers[n.Id];
				if (layer.Root<0 || layer.Middle<0 || layer.Tip<0 ||
					rig.Bones[layer.Tip].Parent!=layer.Middle || rig.Bones[layer.Middle].Parent!=layer.Root)
					return contact;
				glm::vec3 ankle = world * glm::vec4(Global(rig,input,layer.Tip).Translation,1);
				auto hits = scene.RaycastAll3D(ankle+glm::vec3(0,.5f,0),{0,-1,0},1.25f);
				auto hit = std::find_if(hits.begin(),hits.end(),[&](auto& h){return h.Entity!=actor.GetUUID() && !h.IsTrigger;});
				if (hit == hits.end()) { layer.Platform=0; return contact; }
				auto& normal = contact.Normal;
				normal = hit->Normal;
				auto& point = contact.Point;
				point = hit->Point + normal*n.Sole;
				auto platform = scene.FindEntityByUUID(hit->Entity);
				if (n.Parameter && platform && platform.HasComponent<Transform>())
				{
					auto support = platform.ReadComponent<Transform>().GetTransform();
					if (std::abs(glm::determinant(support))<1e-7f) return contact;
					if (layer.Platform != uint64_t(hit->Entity) || glm::distance(layer.Origin,glm::vec3(world[3]))>1.f)
						layer.Anchor = glm::inverse(support)*glm::vec4(point,1);
					layer.Platform = uint64_t(hit->Entity);
					layer.Origin = world[3];
					point = support*glm::vec4(layer.Anchor,1);
				}
				glm::vec3 hip = world * glm::vec4(Global(rig,input,layer.Root).Translation,1);
				glm::vec3 knee = world * glm::vec4(Global(rig,input,layer.Middle).Translation,1);
				contact.Drop = HipDrop(hip,knee,ankle,point)*weight(n);
				contact.Valid = true;
				return contact;
			};
			for (const auto& n : program)
			{
				if (n.Op == PoseOp::BlendTree || n.Op == PoseOp::Clip) sources[n.Id] = &n;
				if (!uses.contains(n.Id)) continue;
				auto& layer = state.Layers[n.Id];
				auto& result = cache[n.Id];
				auto fail = [&](const char* msg) {
					instance.LastDiagnostic = "Pose node " + std::to_string(n.Id) + ": " + msg;
				};
				if (!n.A)
				{
					if (n.Op == PoseOp::StateMachine) result = pose;
					else
					{
						double time = n.Sync && instance.ActiveDuration > 0 ?
							instance.Clock.LoopTime / instance.ActiveDuration * duration(n) : layer.Time;
						// Only the state machine owns extracted channels, including
						// graphs that connect a timed source straight to Output.
						if (!sample(n,time,true,result))
						{
							result = pose;
							invalid.insert(n.Id);
							fail("missing motion");
						}
						if (state.ExtractBone >= 0 && size_t(state.ExtractBone) < result.size())
							result[state.ExtractBone] = pose[state.ExtractBone];
					}
					continue;
				}
				auto& base = cache.at(n.A);
				if (--uses[n.A] == 0) result.swap(base);
				else result = base;
				if (n.Op == PoseOp::Output) { pose.swap(result); return; }
				float w = weight(n);
				if (w <= 0) { layer.Platform=0; continue; }
				if (n.B)
				{
					if (invalid.contains(n.B)) continue;
					auto* source = sources.contains(n.B) ? sources[n.B] : nullptr;
					Pose reference, shot;
					if (n.Op == PoseOp::OneShot)
					{
						if ((n.Parameter && !layer.Trigger) || !source || layer.Time >= duration(*source) ||
							!sample(*source,layer.Time,false,shot)) continue;
					}
					if (n.Op == PoseOp::Additive && n.ReferenceTime >= 0 &&
						(!source || !sample(*source,n.ReferenceTime,false,reference))) { fail("invalid reference"); continue; }
					const auto& overlay = shot.empty() ? cache.at(n.B) : shot;
					bool masked = (n.Op == PoseOp::Additive || n.Op == PoseOp::LayerMask) && !n.Bone.empty();
					if (masked && layer.Root < 0) { fail("missing or ambiguous mask"); continue; }
					auto apply = [&](size_t i) {
						if (int(i) == state.ExtractBone) return;
						auto& ref = reference.empty() ? rig.Bones[i].Rest : reference[i];
						if (!Layer(result[i],overlay[i],n.Op == PoseOp::Additive ? &ref : nullptr,w))
							fail("zero reference scale");
					};
					if (masked) for (auto i : layer.Mask) apply(i);
					else for (size_t i=0; i<result.size(); ++i) apply(i);
					if (n.Op != PoseOp::OneShot && --uses[n.B]==0) cache.erase(n.B);
					continue;
				}
				if (layer.Root < 0) { fail("missing or ambiguous bone"); continue; }
				glm::vec3 point = n.Point;
				if (n.Target)
				{
					Entity target = scene.FindEntityByUUID(UUID(n.Target));
					if (!target || !target.HasComponent<Transform>()) { fail("missing target"); continue; }
					point = target.ReadComponent<Transform>()._Translation;
				}
				glm::vec3 normal(0,1,0);
				if (n.Op == PoseOp::FootPlacement)
				{
					if (layer.Tip < 0) continue;
					// Adjacent feet with one shared pelvis use contacts from the
					// same incoming pose. Lower it once, before solving either leg.
					const int pelvis = rig.Bones[layer.Root].Parent;
					if (!contacts.contains(n.Id))
					{
						auto hit = ground(n,result);
						contacts[n.Id] = hit;
						if (pelvis >= 0 && pelvis != state.ExtractBone && instance.Graph->PoseUses.at(n.Id)==1)
						{
							for (const auto& other : program)
							{
								if (other.Op!=PoseOp::FootPlacement || other.A!=n.Id || weight(other)<=0) continue;
								auto& leg = state.Layers[other.Id];
								if (leg.Root<0 || leg.Root==layer.Root || rig.Bones[leg.Root].Parent!=pelvis) continue;
								auto second = ground(other,result);
								contacts[other.Id] = second;
								float drop = std::max(hit.Drop,second.Drop);
								if (drop>0)
								{
									glm::vec3 shift = inverse*glm::vec4(0,-drop,0,0);
									int parent = rig.Bones[pelvis].Parent;
									if (parent>=0)
									{
										shift = glm::inverse(Global(rig,result,parent).Rotation)*shift;
										for (; parent>=0; parent=rig.Bones[parent].Parent)
										{
											auto scale=result[parent].Scale;
											if (glm::any(glm::lessThan(glm::abs(scale),glm::vec3(1e-6f)))) { shift={}; break; }
											shift /= scale;
										}
									}
									result[pelvis].Translation += shift;
								}
								break;
							}
						}
					}
					auto& hit = contacts.at(n.Id);
					if (!hit.Valid) continue;
					normal = hit.Normal;
					point = hit.Point;
				}
				point = inverse*glm::vec4(point,1);
				if (n.Op == PoseOp::AimIK)
				{
					if (!Aim(rig,result,layer.Root,n.Axis,point,n.Yaw,n.Pitch,w)) fail("invalid aim");
				}
				else if (TwoBone(rig,result,layer.Root,layer.Middle,layer.Tip,point,n.Pole,w))
				{
					auto tip = Global(rig,result,layer.Tip);
					state.IKResidual = std::max(state.IKResidual,glm::distance(point,tip.Translation));
					if (n.Op == PoseOp::FootPlacement)
						Turn(rig,result,layer.Tip,glm::slerp(glm::quat(1,0,0,0),
							Arc(tip.Rotation*glm::vec3(0,1,0),glm::transpose(glm::mat3(world))*normal),w));
				}
				else fail("invalid two-bone chain");
			}
		}

		void EvaluateUnifiedSkeletalPose(Scene& scene, Entity actor, SkinnedMeshComponent& mesh, AnimatorComponent& a)
		{
			const auto& rig = mesh.Model->GetSkeleton();
			auto& state = a.Runtime;
			std::vector<BonePose> pose;
			const bool loopDefault = (a.LoopOverride != AnimatorLoopOverride::Once);
			const bool useGraph = !state.DirectSkeletalOverrideActive
				&& state.Graph.Graph != nullptr
				&& state.Graph.Graph->TargetKind == AnimatorTargetKind::Skeletal
				&& state.Graph.Initialized;

			if (a.Enabled)
			{
				if (useGraph)
				{
					auto sample = [&](const AnimatorMotionRef& motion, double time, bool loop, std::vector<BonePose>& out)
					{
						const BlendTree1D* tree = nullptr;
						float parameter = 0;
						if (motion.Kind == AnimatorMotionKind::BlendTree)
						{
							const auto& graph = *state.Graph.Graph;
							auto it = graph.BlendTrees.find(motion.EntryId);
							if (it == graph.BlendTrees.end()) return false;
							tree = &it->second;
							parameter = state.Graph.Parameters[graph.FindParameterById(tree->ParameterXId)].FloatValue;
						}
						return SampleMotion(rig, mesh.MeshHandle, motion, tree, parameter, time, loop, out,&state.Graph);
					};
					if (!sample(state.Graph.ActiveMotion, state.Graph.Clock.LoopTime, state.Graph.ActiveLoop, pose))
					{
						state.Graph.LastDiagnostic = "Missing motion in " + std::string(AnimatorCore::CurrentStateName(state.Graph));
						rig.Sample(-1,0,pose);
					}
					if (state.Graph.TransitionActive && state.Graph.TransitionBlendDuration > 0)
					{
						std::vector<BonePose> from;
						if (sample(state.Graph.TransitionSourceMotion, state.Graph.TransitionSourceClock.LoopTime,
							state.Graph.TransitionSourceLoop, from))
							BlendPose(pose,from,1 - std::clamp(float(state.Graph.TransitionBlendElapsed /
								state.Graph.TransitionBlendDuration),0.f,1.f));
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
						std::vector<BonePose> from;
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
				if (request.Owner && request.Weight > 0)
				{
					auto sample = [&](const DirectedAnimation::Sample& src, std::vector<BonePose>& out) {
						return SampleMotion(rig,mesh.MeshHandle,src.Motion,src.Tree.get(),src.Parameter,src.Time,src.Loop,out,nullptr,src.Controller.get());
					};
					std::vector<BonePose> base, next;
					bool valid = sample(request.A,base);
					if (request.Mix > 0 && sample(request.B,next))
					{
						if (valid) BlendPose(base,next,request.Mix);
						else base.swap(next);
						valid = true;
					}
					if (valid) BlendPose(pose,base,request.Weight);
					else state.Graph.LastDiagnostic = "Timeline motion missing on actor";
				}

				if (state.ExtractBone>=0 && size_t(state.ExtractBone)<pose.size())
				{
					auto i=state.ExtractBone;
					const auto& rest = rig.Bones[i].Rest;
					if (a.RootMotionTarget == 1)
					{
						pose[i].Translation.x = rest.Translation.x;
						pose[i].Translation.z = rest.Translation.z;
						auto delta = pose[i].Rotation * glm::inverse(rest.Rotation);
						glm::quat yaw(delta.w, 0, delta.y, 0);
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
						std::vector<BonePose> ovPose;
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

				if (useGraph) EvaluatePoseProgram(scene, actor, mesh, a, pose);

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
			}
			else
			{
				rig.Sample(-1, 0.0f, pose);
			}

			if (!mesh.Palette)
				mesh.Palette = CreateRef<std::vector<glm::mat4>>();
			rig.Matrices(pose, mesh.Bones, *mesh.Palette);
		}

	}

	void Scene::PrepareRootMotion(float dt)
	{
		TC_PROFILE_SCOPE("Prepare root motion");
		const float delta = dt * GetRuntimeTimeScale();
		++m_MotionStep;
		if (!(delta > 0) || !std::isfinite(delta)) return;
		std::vector<entt::entity> actors;
		for (auto raw : m_Registry.view<AnimatorComponent, Transform>())
		{
			auto& a = m_Registry.get<AnimatorComponent>(raw);
			if (a.Enabled && a.RootMotion && a.RootMotionTarget != 0 &&
				a.BindingKind == AnimatorTargetKind::Skeletal) actors.push_back(raw);
		}
		if (actors.empty()) return;

		// Advance private clocks only. The live director still owns event and audio delivery.
		std::unordered_set<uint64_t> directed;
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
				if (it != d.Bindings.end() && track.At(std::min(clock.Tick, clock.Asset->DurationTicks-1)).A)
					directed.insert(it->second);
			}
		}
		for (auto raw : actors)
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
			if (directed.contains(id) || entity.HasComponent<BoneAttachmentComponent>() ||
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
				if (!(scale.x > 0 && std::abs(scale.x-scale.y) < 1e-5f && std::abs(scale.x-scale.z) < 1e-5f))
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
				motion.Rotation = glm::dot(yaw, yaw) > 1e-8f ? glm::normalize(yaw) : glm::quat(1,0,0,0);
				auto rotation = glm::normalize(motion.Rotation * glm::quat(tr._Rotation));
				bool ok = m_Physics3DWorld && m_Physics3DWorld->MoveCharacter(*this, id, motion.Requested, dt, &rotation);
				motion.Status = ok ? "Character Controller" : "Explicit Move or unavailable controller";
				motion.Actual = entity.ReadComponent<Transform>()._Translation - tr._Translation;
			}
			else
			{
				auto d = motion.Requested;
				auto q = motion.Rotation;
				float data[] = {d.x,d.y,d.z,q.x,q.y,q.z,q.w,dt};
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

		std::unordered_set<uint64_t> sockets;
		for (auto raw : m_Registry.view<VirtualCamera>())
		{
			const auto& v = m_Registry.get<VirtualCamera>(raw);
			if (!v.Enabled) continue;
			for (uint64_t id : {v.FollowEnabled ? v.Follow : 0, v.LookAtEnabled ? v.LookAt : 0})
			{
				Entity e = id ? FindEntityByUUID(UUID(id)) : Entity{};
				if (!e || !e.HasComponent<BoneAttachmentComponent>()) continue;
				auto owner = e.ReadComponent<BoneAttachmentComponent>().Target;
				if (!uint64_t(owner) && GetParent(e)) owner = GetParent(e).GetUUID();
				sockets.insert(owner);
			}
		}

		// Update animation state machines, clocks, clip resolutions, restart epochs,
		// and AlwaysUpdate poses once per tick. Culled entities without AlwaysUpdate
		// still advance their control graph & clocks so offscreen state transitions
		// and frame events are never lost, while deferring expensive pose solving
		// until visible submission.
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

			if (hasValidMesh && (a.AlwaysUpdate || sockets.contains(entity.GetUUID()))
				&& (a.Runtime.EvaluatedPoseRevision != a.Runtime.PoseRevision || !mesh->Palette || mesh->Bones.empty()))
			{
				EvaluateSkeletalPose(*mesh, &a);
			}
		}

		// Also advance unified AnimatorComponent instances bound to Skeletal targets.
		for (auto raw : m_Registry.view<AnimatorComponent>())
		{
			auto& a = m_Registry.get<AnimatorComponent>(raw);
			if (a.BindingKind != AnimatorTargetKind::Skeletal || !a.Enabled)
				continue;
			Entity entity(raw, this);
			if (editor ? !IsVisibleInEditorScene(entity) : !IsActiveInHierarchy(entity))
				continue;
			auto* mesh = m_Registry.try_get<SkinnedMeshComponent>(raw);
			bool hasValidMesh = false;
			if (mesh && mesh->Enabled)
			{
				m_RenderCache.ResolveGeometry(*mesh);
				hasValidMesh = ResolveSkinnedMeshSkeleton(*mesh);
			}
			auto before=a.Runtime.Graph.Clock.CumulativeSeconds;
			auto oldRevision=a.Runtime.PoseRevision;
			const bool prepared = !editor && a.Runtime.Motion.Prepared && a.Runtime.Motion.StepId == m_MotionStep;
			a.Runtime.Motion.Prepared = false;
			if (!prepared)
				SynchronizeUnifiedSkeletalAnimator(a, hasValidMesh ? mesh : nullptr,
					validDelta ? delta : 0.0f, validDelta);
			int oldBone=a.Runtime.ExtractBone;
			if (!prepared || a.Runtime.Directed.Owner) a.Runtime.ExtractBone=-1;
			if (!editor && !prepared && hasValidMesh && a.RootMotion && a.RootMotionTarget == 0 && !a.Runtime.Directed.Owner &&
				!m_TimelineOutputs.Transforms.contains(entity.GetUUID()) && !entity.HasComponent<Rigidbody2D>() &&
				!entity.HasComponent<Rigidbody3D>() && !entity.HasComponent<CharacterController3D>() &&
				!entity.HasComponent<BoneAttachmentComponent>())
			{
				bool moved=oldRevision!=a.Runtime.PoseRevision && a.Runtime.Graph.Clock.CumulativeSeconds!=before;
				ApplyRootMotion(*this,entity,*mesh,a,moved && validDelta ? delta : 0.f);
			}
			if (oldBone!=a.Runtime.ExtractBone) ++a.Runtime.PoseRevision;
			if (hasValidMesh && (a.AlwaysUpdate || sockets.contains(entity.GetUUID()))
				&& (a.Runtime.EvaluatedPoseRevision != a.Runtime.PoseRevision || !mesh->Palette || mesh->Bones.empty()))
			{
				EvaluateUnifiedSkeletalPose(*this, entity, *mesh, a);
			}
		}

		// Update BoneAttachment transforms for AlwaysUpdate targets right away during
		// the update phase so scripts observe fresh offscreen sockets.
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
			if (!alwaysUpdate && !sockets.contains(target.GetUUID()))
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
			if (useUnified && unified->Enabled)
			{
				if (unified->Runtime.ModelIdentity != mesh.Model.get()
					|| unified->Runtime.CurrentRig == nullptr
					|| unified->Runtime.Restart != unified->Runtime.AppliedRestart)
				{
					SynchronizeUnifiedSkeletalAnimator(*unified, &mesh, 0.0f, false);
				}
				if (unified->Runtime.EvaluatedPoseRevision != unified->Runtime.PoseRevision
					|| !mesh.Palette || mesh.Bones.empty())
				{
					EvaluateUnifiedSkeletalPose(*this, entity, mesh, *unified);
				}
			}
			else if (a && a->Enabled)
			{
				// Ensure initial clip metadata is synchronized if SubmitSkinnedMeshes is called before
				// any AdvanceAnimations3D tick (e.g., first static render frame), with advanceClock=false.
				if (a->Runtime.ModelIdentity != mesh.Model.get()
					|| a->Runtime.CurrentRig == nullptr
					|| a->Runtime.Restart != a->Runtime.AppliedRestart)
				{
					SynchronizeAnimator3DState(*a, &mesh, 0.0f, false);
				}
				if (a->Runtime.EvaluatedPoseRevision != a->Runtime.PoseRevision
					|| !mesh.Palette || mesh.Bones.empty())
				{
					EvaluateSkeletalPose(mesh, a);
				}
			}
			else if (!mesh.Palette || mesh.Bones.empty())
			{
				EvaluateSkeletalPose(mesh, nullptr);
			}

			size_t i = 0;
			for (const auto& part : mesh.Model->GetSubmeshes())
			{
				Renderer3D::Surface surface;
				surface.CastShadows = mesh.CastShadows;
				surface.ReceiveShadows = mesh.ReceiveShadows;
				surface.BoundsPadding = mesh.BoundsPadding;
				surface.Skin = mesh.Palette;
				const auto override = mesh.SlotMaterial(i);
				surface.Material = override ? override : part.Material;
				Renderer3D::SetSurface(surface);
				Renderer3D::DrawMesh(part.Mesh, world, override ? nullptr : part.DiffuseTexture,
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
