#include "tcpch.h"
#include "AudioSceneRuntime.h"

#include "TomCat/Core/Log.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace TomCat {

	namespace {

		struct DeferredVoiceDestroy
		{
			Scene* Owner = nullptr;
			AudioVoiceHandle Voice = 0;
		};

		std::vector<DeferredVoiceDestroy> DeferredVoiceDestroys;

		void FlushDeferredVoiceDestroys(Scene& scene)
		{
			AudioEngine& engine = AudioEngine::Get();
			for (auto iterator = DeferredVoiceDestroys.begin();
				iterator != DeferredVoiceDestroys.end();)
			{
				if (iterator->Owner != &scene)
				{
					++iterator;
					continue;
				}
				if (iterator->Voice != 0 && engine.HasVoice(iterator->Voice)
					&& !engine.DestroyVoice(iterator->Voice))
					TC_Core_Warn("Could not destroy deferred audio voice {0}",
						iterator->Voice);
				iterator = DeferredVoiceDestroys.erase(iterator);
			}
		}

		bool ValidSource(const AudioSource& source)
		{
			return std::isfinite(source.Volume) && source.Volume >= 0.0f
				&& source.Volume <= 4.0f && std::isfinite(source.Pitch)
				&& source.Pitch >= MinimumAudioPitch && source.Pitch <= MaximumAudioPitch
				&& source.MixerGroup <= static_cast<uint8_t>(AudioMixerGroup::SFX)
				&& std::isfinite(source.SpatialBlend)
				&& source.SpatialBlend >= 0.0f && source.SpatialBlend <= 1.0f
				&& std::isfinite(source.MinDistance) && source.MinDistance >= 0.0f
				&& std::isfinite(source.MaxDistance)
				&& source.MaxDistance > source.MinDistance;
		}

		AudioMixerGroup ToMixerGroup(uint8_t value)
		{
			return static_cast<AudioMixerGroup>(value);
		}

		std::vector<Entity> CollectEntities(Scene& scene)
		{
			std::vector<Entity> result;
			std::vector<UUID> pending = scene.GetRootEntityUUIDs();
			while (!pending.empty())
			{
				const UUID id = pending.back();
				pending.pop_back();
				Entity entity = scene.FindEntityByUUID(id);
				if (!entity)
					continue;
				result.push_back(entity);
				for (UUID child : scene.GetChildrenUUIDs(entity))
					pending.push_back(child);
			}
			return result;
		}

		struct ListenerPose
		{
			bool Available = false;
			bool Primary = false;
			glm::vec3 Position{ 0.0f };
			glm::vec2 Right{ 1.0f, 0.0f };
            glm::vec3 WorldPosition{}, WorldRight{1,0,0};
		};

		ListenerPose FindListener(Scene& scene,
			const std::vector<Entity>& entities)
		{
			ListenerPose result;
			for (Entity entity : entities)
			{
				if (!entity.HasComponent<AudioListener>()
					|| !scene.IsActiveInHierarchy(entity))
					continue;
				const auto& listener = entity.GetComponent<AudioListener>();
				if (!listener.Enabled || (result.Available && (result.Primary
					|| !listener.Primary)))
					continue;
				const auto& transform = entity.GetComponent<Transform>();
				const float rotation = transform._Rotation.z;
				result.Available = true;
				result.Primary = listener.Primary;
				result.Position = transform._Translation;
				result.Right = { std::cos(rotation), std::sin(rotation) };
                const bool directed=entity.HasComponent<CameraBrain>() && entity.HasComponent<C_Camera>()
					&& entity.ReadComponent<CameraBrain>().Runtime.Valid;
				const auto world=directed ? scene.GetOutputCameraTransform(entity) : scene.GetRuntimeRenderTransform(entity.GetUUID());
				if (directed) { result.Position=glm::vec3(world[3]); result.Right=glm::vec2(world[0]); }
                result.WorldPosition=glm::vec3(world[3]);
                result.WorldRight=glm::vec3(world[0]);
			}
			return result;
		}

        AudioSpatialSettings Spatialize(Scene& scene, Entity entity, const ListenerPose& listener, const AudioSource& source) {
            if (source.SpatialMode != 0) {
                const glm::vec3 position=scene.GetRuntimeRenderTransform(entity.GetUUID())[3];
                return CalculateAudioSpatial3D(position,listener.WorldPosition,listener.WorldRight,
                    source.SpatialBlend,source.MinDistance,source.MaxDistance,source.SpatialMode==2);
            }
            const auto position=entity.GetComponent<Transform>()._Translation;
            return CalculateAudioSpatial2D(position.x,position.y,listener.Position.x,listener.Position.y,
                listener.Right.x,listener.Right.y,source.SpatialBlend,source.MinDistance,source.MaxDistance);
        }
	}

	void AudioSceneRuntime::Start(Scene& scene)
	{
		FlushDeferredVoiceDestroys(scene);
		// Prepare runtime fields before managed OnCreate. Auto-play is reconciled by
		// Update only after managed startup has finalized ActiveSelf and source data.
		for (Entity entity : CollectEntities(scene))
		{
			if (!entity.HasComponent<AudioSource>())
				continue;
			auto& source = entity.GetComponent<AudioSource>();
			source.RuntimeVoice = 0;
			source.RuntimeClipHandle = AssetHandle(0);
			source.RuntimeAutoPlayEvaluated = false;
			source.RuntimeStreaming = false;
            source.RuntimeRequestedStreaming = false;
		}
	}

	void AudioSceneRuntime::Stop(Scene& scene)
	{
		FlushDeferredVoiceDestroys(scene);
		// Stop runs after managed OnDestroy, including any sources it created.
		// DestroySource only releases a backend voice and resets runtime fields;
		// none of the audio backends invoke script callbacks or mutate this storage.
		// Do not walk every non-audio entity when a validation Scene is discarded.
		auto sources = scene.m_Registry.view<AudioSource>();
		for (const entt::entity handle : sources)
		{
			DestroySource(Entity(handle, &scene));
			sources.get<AudioSource>(handle).RuntimeAutoPlayEvaluated = false;
		}
	}

	void AudioSceneRuntime::Update(Scene& scene, double deltaSeconds)
	{
		FlushDeferredVoiceDestroys(scene);
		AudioEngine::Get().Update(deltaSeconds);
		const std::vector<Entity> entities = CollectEntities(scene);
		const ListenerPose listener = FindListener(scene, entities);
		for (Entity entity : entities)
		{
			if (!entity.HasComponent<AudioSource>())
				continue;
			auto& source = entity.GetComponent<AudioSource>();
			if (!scene.IsActiveInHierarchy(entity))
			{
				DestroySource(entity);
				source.RuntimeAutoPlayEvaluated = false;
				continue;
			}
			if (!source.RuntimeAutoPlayEvaluated)
			{
				source.RuntimeAutoPlayEvaluated = true;
				if (source.Enabled && source.PlayOnStart
					&& static_cast<uint64_t>(source.Clip) != 0)
				{
					std::string error;
					if (!Play(entity, &error))
						TC_Core_Warn("Could not auto-play a runtime AudioSource on entity '{0}': {1}",
							entity.GetName(), error);
				}
			}
			if (!source.Enabled || source.RuntimeClipHandle != source.Clip
				|| (source.RuntimeVoice != 0
					&& source.RuntimeRequestedStreaming != source.Streaming)
				|| !ValidSource(source))
			{
				DestroySource(entity);
				continue;
			}
			if (source.RuntimeVoice != 0)
			{
                source.RuntimeStreaming = AudioEngine::Get().IsVoiceStreaming(source.RuntimeVoice);
				if (!ApplySettings(entity))
					TC_Core_Warn("Could not reconcile AudioSource settings on entity '{0}'",
						entity.GetName());
				AudioSpatialSettings spatial;
				if (listener.Available)
				{
					spatial=Spatialize(scene,entity,listener,source);
				}
				if (!AudioEngine::Get().SetSpatial(source.RuntimeVoice, spatial))
					TC_Core_Warn("Could not reconcile AudioSource spatial settings on entity '{0}'",
						entity.GetName());
			}
		}
	}

	bool AudioSceneRuntime::Play(Entity entity, std::string* error)
	{
		if (error)
			error->clear();
		if (!entity || !entity.HasComponent<AudioSource>()
			|| !entity.IsActiveInHierarchy())
		{
			if (error) *error =
				"Entity does not have an active AudioSource";
			return false;
		}
		auto& source = entity.GetComponent<AudioSource>();
		source.RuntimeAutoPlayEvaluated = true;
		if (!source.Enabled || static_cast<uint64_t>(source.Clip) == 0
			|| !ValidSource(source))
		{
			if (error) *error = "AudioSource is disabled, missing a clip, or has invalid settings";
			return false;
		}

		AudioEngine& engine = AudioEngine::Get();
		if (source.RuntimeVoice != 0 && source.RuntimeClipHandle != source.Clip)
			DestroySource(entity);
		if (source.RuntimeVoice == 0)
		{
			AudioVoiceSettings settings;
			settings.Loop = source.Loop;
			settings.Volume = source.Volume;
			settings.Pitch = source.Pitch;
			std::string createError;
            source.RuntimeVoice = engine.CreateDeferredVoice(source.Clip, source.Streaming,
                ToMixerGroup(source.MixerGroup), settings, createError);
			if (source.RuntimeVoice == 0)
			{
				source.RuntimeClipHandle = AssetHandle(0);
				if (error) *error = std::move(createError);
				return false;
			}
			source.RuntimeClipHandle = source.Clip;
			source.RuntimeStreaming = engine.IsVoiceStreaming(source.RuntimeVoice);
            source.RuntimeRequestedStreaming = source.Streaming;
		}
		if (!ApplySettings(entity) || !engine.Play(source.RuntimeVoice))
		{
			if (error) *error = "Audio backend rejected playback";
			return false;
		}
		return true;
	}

	bool AudioSceneRuntime::PlayOneShot(Entity entity, AssetHandle clip,
		float volumeScale, std::string* error)
	{
		if (error)
			error->clear();
		if (!entity || !entity.HasComponent<AudioSource>()
			|| !entity.IsActiveInHierarchy())
		{
			if (error) *error =
				"Entity does not have an active AudioSource";
			return false;
		}
		auto& source = entity.GetComponent<AudioSource>();
		if (!source.Enabled || static_cast<uint64_t>(clip) == 0
			|| !ValidSource(source))
		{
			if (error) *error =
				"AudioSource is disabled or misconfigured, or the one-shot clip handle is zero";
			return false;
		}
		const float scale = std::isfinite(volumeScale) && volumeScale > 0.0f
			? std::min(volumeScale, 1.0f) : 0.0f;
		AudioVoiceSettings settings;
		// One-shots overlay the source: they never loop and play at the
		// source's own volume scaled by the caller's factor.
		settings.Loop = false;
		settings.Volume = source.Volume * scale;
		settings.Pitch = source.Pitch;
		AudioSpatialSettings spatial;
		if (Scene* scene = entity.GetScene())
		{
			const ListenerPose listener = FindListener(*scene,
				CollectEntities(*scene));
			if (listener.Available)
			{
				spatial=Spatialize(*scene,entity,listener,source);
			}
		}
		AudioEngine& engine = AudioEngine::Get();
		std::string createError;
		if (engine.CreateOneShotVoice(clip, ToMixerGroup(source.MixerGroup),
				settings, spatial, source.Bus, createError) == 0)
		{
			if (error) *error = std::move(createError);
			return false;
		}
		return true;
	}

	bool AudioSceneRuntime::Pause(Entity entity)
	{
		if (!entity || !entity.HasComponent<AudioSource>())
			return false;
		const auto& source = entity.GetComponent<AudioSource>();
		return source.RuntimeVoice != 0
			&& AudioEngine::Get().Pause(source.RuntimeVoice);
	}

	bool AudioSceneRuntime::Stop(Entity entity)
	{
		if (!entity || !entity.HasComponent<AudioSource>())
			return false;
		const auto& source = entity.GetComponent<AudioSource>();
		return source.RuntimeVoice != 0
			&& AudioEngine::Get().Stop(source.RuntimeVoice);
	}

	AudioPlaybackState AudioSceneRuntime::GetState(Entity entity)
	{
		if (!entity || !entity.HasComponent<AudioSource>())
			return AudioPlaybackState::Stopped;
		const auto& source = entity.GetComponent<AudioSource>();
		return source.RuntimeVoice == 0 ? AudioPlaybackState::Stopped
			: AudioEngine::Get().GetState(source.RuntimeVoice);
	}

	bool AudioSceneRuntime::ApplySettings(Entity entity)
	{
		if (!entity || !entity.HasComponent<AudioSource>())
			return false;
		const auto& source = entity.GetComponent<AudioSource>();
		if (source.RuntimeVoice == 0 || !ValidSource(source))
			return false;
		AudioEngine& engine = AudioEngine::Get();
		return engine.SetLoop(source.RuntimeVoice, source.Loop)
			&& engine.SetVolume(source.RuntimeVoice, source.Volume)
			&& engine.SetPitch(source.RuntimeVoice, source.Pitch)
			&& engine.SetMixerGroup(source.RuntimeVoice,
				ToMixerGroup(source.MixerGroup))
            && engine.SetVoiceBus(source.RuntimeVoice,source.Bus);
	}

	void AudioSceneRuntime::DeferDestroySource(Entity entity)
	{
		if (!entity || !entity.HasComponent<AudioSource>())
			return;
		auto& source = entity.GetComponent<AudioSource>();
		if (source.RuntimeVoice != 0)
		{
			const DeferredVoiceDestroy pending{ entity.GetScene(), source.RuntimeVoice };
			const bool alreadyQueued = std::any_of(DeferredVoiceDestroys.begin(),
				DeferredVoiceDestroys.end(), [&](const DeferredVoiceDestroy& item)
				{
					return item.Owner == pending.Owner && item.Voice == pending.Voice;
				});
			if (!alreadyQueued)
				DeferredVoiceDestroys.push_back(pending);
		}
		source.RuntimeVoice = 0;
		source.RuntimeClipHandle = AssetHandle(0);
		source.RuntimeStreaming = false;
            source.RuntimeRequestedStreaming = false;
	}

	void AudioSceneRuntime::DestroySource(Entity entity)
	{
		if (!entity || !entity.HasComponent<AudioSource>())
			return;
		auto& source = entity.GetComponent<AudioSource>();
		if (source.RuntimeVoice != 0)
			AudioEngine::Get().DestroyVoice(source.RuntimeVoice);
		source.RuntimeVoice = 0;
		source.RuntimeClipHandle = AssetHandle(0);
		source.RuntimeStreaming = false;
            source.RuntimeRequestedStreaming = false;
	}

}
