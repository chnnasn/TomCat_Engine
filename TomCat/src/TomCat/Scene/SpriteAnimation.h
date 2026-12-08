#pragma once

#include "AnimatorCore.h"
#include "Components.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>

namespace TomCat {

	// Sprite output adapter backed by the shared AnimatorCore state machine & clock.
	// Does not own a second state machine: compiles authored/hydrated graphs into
	// CompiledAnimatorGraph (TargetKind::Sprite) and maps AnimatorClock::LoopTime
	// onto SpriteAnimationClip frames -> SpriteRenderer.
	class SpriteAnimatorRuntime final
	{
	public:
		static bool IsPlayable(const SpriteAnimationClip& clip)
		{
			if (clip.Frames.empty())
				return false;
			for (const SpriteAnimationFrame& frame : clip.Frames)
				if (!std::isfinite(frame.DurationSeconds) || frame.DurationSeconds <= 0.0f)
					return false;
			return true;
		}

		static double ClipDuration(const SpriteAnimationClip& clip)
		{
			double duration = 0.0;
			for (const SpriteAnimationFrame& frame : clip.Frames)
				duration += static_cast<double>(frame.DurationSeconds);
			return duration;
		}

		static void SampleSpriteFrame(const SpriteAnimationClip& clip, double loopTime,
			bool loop, uint32_t& outFrameIndex, double& outFrameElapsed)
		{
			if (clip.Frames.empty())
			{
				outFrameIndex = 0;
				outFrameElapsed = 0.0;
				return;
			}
			const double duration = ClipDuration(clip);
			if (duration <= 0.0 || !std::isfinite(loopTime))
			{
				outFrameIndex = 0;
				outFrameElapsed = 0.0;
				return;
			}
			if (!loop && loopTime >= duration)
			{
				outFrameIndex = static_cast<uint32_t>(clip.Frames.size() - 1);
				outFrameElapsed = static_cast<double>(clip.Frames.back().DurationSeconds);
				return;
			}
			double t = loop ? std::fmod(std::max(0.0, loopTime), duration)
				: std::clamp(loopTime, 0.0, duration);
			for (size_t i = 0; i < clip.Frames.size(); ++i)
			{
				const double fd = static_cast<double>(clip.Frames[i].DurationSeconds);
				if (t < fd || i + 1 == clip.Frames.size())
				{
					outFrameIndex = static_cast<uint32_t>(i);
					outFrameElapsed = std::min(t, fd);
					return;
				}
				t -= fd;
			}
			outFrameIndex = static_cast<uint32_t>(clip.Frames.size() - 1);
			outFrameElapsed = static_cast<double>(clip.Frames.back().DurationSeconds);
		}

		static void ApplySpriteOutput(const SpriteAnimationClip& clip, uint32_t frameIndex,
			SpriteRenderer& renderer)
		{
			if (frameIndex >= clip.Frames.size())
				return;
			const AssetHandle handle = clip.Frames[frameIndex].SpriteHandle;
			if (renderer.SpriteHandle != handle)
			{
				renderer.SpriteHandle = handle;
				renderer.Sprite.reset();
			}
		}

		static void Reset(SpriteAnimator& animator)
		{
			AnimatorCore::Reset(animator.RuntimeGraph);
			animator.RuntimeGraph.Graph.reset();
			animator.RuntimeClipIndex = SpriteAnimator::InvalidClipIndex;
			animator.RuntimeFrameIndex = 0;
			animator.RuntimeFrameElapsed = 0.0;
			animator.RuntimePlaying = false;
			animator.RuntimeInitialized = false;
			animator.RuntimeStateIndex = SpriteAnimator::InvalidClipIndex;
			animator.RuntimeStateElapsed = 0.0;
			for (AnimatorParameter& parameter : animator.Parameters)
			{
				if (parameter.Type == AnimatorParameterType::Trigger)
					parameter.BoolValue = false;
			}
		}

		static void Initialize(SpriteAnimator& animator, SpriteRenderer& renderer)
		{
			Reset(animator);
			if (!animator.Enabled)
				return;

			CompileEmbeddedGraph(animator);
			const AnimatorMotionRef defaultMotion = ResolveDefaultMotion(animator);
			AnimatorCore::Initialize(animator.RuntimeGraph,
				animator.Enabled, animator.PlayOnStart, defaultMotion,
				AnimatorLoopOverride::Inherit, MakeMotionQuery(animator));
			SyncMirrorsAndApply(animator, renderer, true);
		}

		static bool Play(SpriteAnimator& animator, SpriteRenderer& renderer,
			std::string_view clipName, bool restart = true)
		{
			const size_t index = FindClip(animator, clipName);
			return index != InvalidIndex && Play(animator, renderer, index, restart);
		}

		static bool Play(SpriteAnimator& animator, SpriteRenderer& renderer,
			size_t clipIndex, bool restart = true)
		{
			if (clipIndex >= animator.Clips.size() || !IsPlayable(animator.Clips[clipIndex]))
				return false;
			AnimatorMotionRef motion;
			motion.Kind = AnimatorMotionKind::EmbeddedSpriteClip;
			motion.Name = animator.Clips[clipIndex].Name;
			motion.EntryId = animator.Clips[clipIndex].EntryId;
			const bool ok = AnimatorCore::PlayMotion(animator.RuntimeGraph, motion, restart,
				AnimatorLoopOverride::Inherit, MakeMotionQuery(animator));
			if (ok)
				SyncMirrorsAndApply(animator, renderer, restart);
			return ok;
		}

		static void Stop(SpriteAnimator& animator)
		{
			AnimatorCore::Stop(animator.RuntimeGraph);
			animator.RuntimePlaying = false;
		}

		static bool SetBool(SpriteAnimator& animator, std::string_view name, bool value)
		{
			if (animator.RuntimeGraph.Graph)
			{
				if (!AnimatorCore::SetBool(animator.RuntimeGraph, name, value))
					return false;
				SyncParametersToComponent(animator);
				return true;
			}
			AnimatorParameter* parameter = FindParameter(animator, name);
			if (!parameter || parameter->Type != AnimatorParameterType::Bool)
				return false;
			parameter->BoolValue = value;
			return true;
		}

		static bool SetInt(SpriteAnimator& animator, std::string_view name, int32_t value)
		{
			if (animator.RuntimeGraph.Graph)
			{
				if (!AnimatorCore::SetInt(animator.RuntimeGraph, name, value))
					return false;
				SyncParametersToComponent(animator);
				return true;
			}
			AnimatorParameter* parameter = FindParameter(animator, name);
			if (!parameter || parameter->Type != AnimatorParameterType::Int)
				return false;
			parameter->IntValue = value;
			return true;
		}

		static bool SetFloat(SpriteAnimator& animator, std::string_view name, float value)
		{
			if (animator.RuntimeGraph.Graph)
			{
				if (!AnimatorCore::SetFloat(animator.RuntimeGraph, name, value))
					return false;
				SyncParametersToComponent(animator);
				return true;
			}
			AnimatorParameter* parameter = FindParameter(animator, name);
			if (!parameter || parameter->Type != AnimatorParameterType::Float
				|| !std::isfinite(value))
				return false;
			parameter->FloatValue = value;
			return true;
		}

		static bool SetTrigger(SpriteAnimator& animator, std::string_view name)
		{
			if (animator.RuntimeGraph.Graph)
			{
				if (!AnimatorCore::SetTrigger(animator.RuntimeGraph, name))
					return false;
				SyncParametersToComponent(animator);
				return true;
			}
			AnimatorParameter* parameter = FindParameter(animator, name);
			if (!parameter || parameter->Type != AnimatorParameterType::Trigger)
				return false;
			parameter->BoolValue = true;
			return true;
		}

		static bool ResetTrigger(SpriteAnimator& animator, std::string_view name)
		{
			if (animator.RuntimeGraph.Graph)
			{
				if (!AnimatorCore::ResetTrigger(animator.RuntimeGraph, name))
					return false;
				SyncParametersToComponent(animator);
				return true;
			}
			AnimatorParameter* parameter = FindParameter(animator, name);
			if (!parameter || parameter->Type != AnimatorParameterType::Trigger)
				return false;
			parameter->BoolValue = false;
			return true;
		}

		static std::string_view CurrentState(const SpriteAnimator& animator)
		{
			if (animator.RuntimeGraph.Graph)
				return AnimatorCore::CurrentStateName(animator.RuntimeGraph);
			return animator.RuntimeStateIndex < animator.States.size()
				? std::string_view(animator.States[animator.RuntimeStateIndex].Name)
				: std::string_view{};
		}

		static void Update(SpriteAnimator& animator, SpriteRenderer& renderer,
			double deltaSeconds)
		{
			if (!animator.Enabled)
				return;
			if (!animator.RuntimeInitialized)
				Initialize(animator, renderer);
			if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0
				|| !std::isfinite(animator.Speed) || animator.Speed <= 0.0f)
				return;
			if (!animator.RuntimePlaying)
				return;

			const uint32_t prevClip = animator.RuntimeClipIndex;
			const uint32_t prevFrame = animator.RuntimeFrameIndex;
			const bool changed = AnimatorCore::Tick(animator.RuntimeGraph,
				deltaSeconds, animator.Speed, AnimatorLoopOverride::Inherit,
				MakeMotionQuery(animator));
			SyncParametersToComponent(animator);
			if (changed || animator.RuntimeGraph.Playing != animator.RuntimePlaying)
			{
				SyncMirrorsAndApply(animator, renderer,
					animator.RuntimeGraph.ActiveResolvedIndex != prevClip
					|| !animator.RuntimeGraph.Playing);
				(void)prevFrame;
			}
		}

	private:
		static constexpr size_t InvalidIndex = (std::numeric_limits<size_t>::max)();

		static AnimatorParameter* FindParameter(SpriteAnimator& animator,
			std::string_view name)
		{
			for (AnimatorParameter& parameter : animator.Parameters)
				if (parameter.Name == name)
					return &parameter;
			return nullptr;
		}

		static size_t FindClip(const SpriteAnimator& animator, std::string_view name)
		{
			for (size_t index = 0; index < animator.Clips.size(); ++index)
				if (animator.Clips[index].Name == name)
					return index;
			return InvalidIndex;
		}

		static AnimatorMotionRef ResolveDefaultMotion(const SpriteAnimator& animator)
		{
			AnimatorMotionRef motion;
			if (animator.Clips.empty())
				return motion;
			size_t clipIdx = 0;
			if (!animator.InitialClip.empty())
			{
				clipIdx = FindClip(animator, animator.InitialClip);
				if (clipIdx == InvalidIndex)
					return motion;
			}
			motion.Kind = AnimatorMotionKind::EmbeddedSpriteClip;
			motion.Name = animator.Clips[clipIdx].Name;
			motion.EntryId = animator.Clips[clipIdx].EntryId;
			return motion;
		}

		static void CompileEmbeddedGraph(SpriteAnimator& animator)
		{
			if (animator.States.empty())
			{
				animator.RuntimeGraph.Graph.reset();
				return;
			}
			AnimatorGraphBuildInput input;
			input.TargetKind = AnimatorTargetKind::Sprite;
			input.InitialStateName = animator.InitialState;
			input.Parameters = animator.Parameters;
			input.States = animator.States;
			input.Transitions = animator.Transitions;
			auto compiled = CreateRef<CompiledAnimatorGraph>();
			std::string error;
			if (CompiledAnimatorGraph::Compile(input, *compiled, error))
				AnimatorCore::BindGraph(animator.RuntimeGraph, std::move(compiled));
			else
			{
				animator.RuntimeGraph.Graph.reset();
				animator.RuntimeGraph.LastDiagnostic = error;
			}
		}

		static AnimatorCore::MotionQueryFn MakeMotionQuery(const SpriteAnimator& animator)
		{
			return [&animator](const AnimatorMotionRef& motion) -> AnimatorMotionMetrics
			{
				AnimatorMotionMetrics metrics;
				if (motion.IsEmpty())
					return metrics;
				size_t idx = InvalidIndex;
				if (motion.EntryId != 0)
				{
					for (size_t i = 0; i < animator.Clips.size(); ++i)
					{
						if (animator.Clips[i].EntryId == motion.EntryId)
						{
							idx = i;
							break;
						}
					}
				}
				if (idx == InvalidIndex && !motion.Name.empty())
					idx = FindClip(animator, motion.Name);
				if (idx == InvalidIndex || idx >= animator.Clips.size())
					return metrics;
				const SpriteAnimationClip& clip = animator.Clips[idx];
				if (!IsPlayable(clip))
					return metrics;
				metrics.Playable = true;
				metrics.DurationSeconds = ClipDuration(clip);
				metrics.DefaultLoop = clip.Loop;
				metrics.ResolvedIndex = static_cast<uint32_t>(idx);
				return metrics;
			};
		}

		static void SyncParametersToComponent(SpriteAnimator& animator)
		{
			if (!animator.RuntimeGraph.Graph)
				return;
			const auto& graph = *animator.RuntimeGraph.Graph;
			for (size_t i = 0; i < graph.Parameters.size() && i < animator.RuntimeGraph.Parameters.size(); ++i)
			{
				AnimatorParameter* dst = FindParameter(animator, graph.Parameters[i].Name);
				if (!dst) continue;
				dst->BoolValue = animator.RuntimeGraph.Parameters[i].BoolValue;
				dst->IntValue = animator.RuntimeGraph.Parameters[i].IntValue;
				dst->FloatValue = animator.RuntimeGraph.Parameters[i].FloatValue;
			}
		}

		static void SyncMirrorsAndApply(SpriteAnimator& animator, SpriteRenderer& renderer,
			bool forceApply)
		{
			const auto& inst = animator.RuntimeGraph;
			animator.RuntimeInitialized = inst.Initialized;
			animator.RuntimePlaying = inst.Playing;
			animator.RuntimeStateIndex = inst.CurrentStateIndex;
			animator.RuntimeStateElapsed = inst.StateElapsedSeconds;
			animator.RuntimeClipIndex = inst.ActiveResolvedIndex;

			if (animator.RuntimeClipIndex < animator.Clips.size())
			{
				const SpriteAnimationClip& clip = animator.Clips[animator.RuntimeClipIndex];
				const uint32_t oldFrame = animator.RuntimeFrameIndex;
				uint32_t newFrame = 0;
				double newElapsed = 0.0;
				SampleSpriteFrame(clip, inst.Clock.LoopTime, inst.ActiveLoop, newFrame, newElapsed);
				animator.RuntimeFrameIndex = newFrame;
				animator.RuntimeFrameElapsed = newElapsed;
				if (forceApply || newFrame != oldFrame)
					ApplySpriteOutput(clip, newFrame, renderer);
			}
			else
			{
				animator.RuntimeFrameIndex = 0;
				animator.RuntimeFrameElapsed = 0.0;
			}
		}
	};

}
