#include "tcpch.h"
#include "AudioEngine.h"

#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/AssetJobSystem.h"
#include <fstream>
#include "TomCat/Core/Log.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace TomCat {

    struct AudioEngine::AudioPreparation {
        AssetHandle Handle = AssetHandle(0);
        bool Streaming = false, Queued = false, Cooked = false, ForceResident = false;
        CookedAssetRange Range;
        std::shared_ptr<AssetLoadCancellation> Cancellation = std::make_shared<AssetLoadCancellation>();
        std::atomic_bool Complete = false;
        Ref<AudioClip> Clip;
        Ref<AudioStreamSource> Stream;
        std::string Error;
    };

    AudioVoiceHandle AudioEngine::CreateDeferredVoice(AssetHandle handle, bool streaming,
        AudioMixerGroup group, const AudioVoiceSettings& settings, std::string& error)
    {
        error.clear();
        if (!Initialize() || static_cast<uint64_t>(handle) == 0 || !IsValidMixerGroup(group)
            || !IsValidVolume(settings.Volume) || !std::isfinite(settings.Pitch)
            || settings.Pitch < MinimumAudioPitch || settings.Pitch > MaximumAudioPitch) {
            error = "Invalid deferred audio voice"; return 0;
        }
        if (!streaming && m_ClipCache.contains(handle))
            return CreateVoice(m_ClipCache.at(handle), group, settings, error);
        if (m_StreamCache.contains(handle) && (streaming || m_AutoStream[handle]))
            return streaming ? CreateStreamingVoice(m_StreamCache.at(handle), group, settings, error)
                : CreateVoice(handle, group, settings, error);
        auto& jobs = streaming ? m_StreamPreparations : m_AutoPreparations;
        auto& job = jobs[handle];
        if (!job) {
            job = std::make_shared<AudioPreparation>();
            job->Handle = handle; job->Streaming = streaming;
            auto& assets = AssetManager::Get();
            job->Cooked = assets.IsCookedPackageMounted();
            if (job->Cooked) {
                if (!assets.TryGetCookedAssetRange(handle, job->Range) || job->Range.Type != AssetType::Audio)
                    error = "Cooked audio asset is missing";
            } else {
                const auto metadata = assets.GetDatabase().GetMetadataSnapshot(handle);
                if (!metadata || metadata->IsMissing || metadata->Type != AssetType::Audio)
                    error = "Authoring audio asset is missing";
            }
            if (!error.empty()) { jobs.erase(handle); return 0; }
        }
        VoiceRecord record;
        record.Preparation = job; record.Settings = settings; record.Group = group;
        const auto voice = AllocateVoiceHandle();
        m_Voices.emplace(voice, std::move(record));
        return voice;
    }

    bool AudioEngine::IsVoicePreparing(AudioVoiceHandle voice) const {
        const auto found = m_Voices.find(voice);
        return found != m_Voices.end() && found->second.Preparation != nullptr;
    }

    void AudioEngine::PumpPreparations()
    {
        auto schedule = [](const std::shared_ptr<AudioPreparation>& job) {
            if (job->Queued || job->Complete.load(std::memory_order_acquire)
                || job->Cancellation->IsCancellationRequested()) return;
            auto finish = [job](AudioArtifactRange range) {
                try {
                    if (!range.Succeeded()) job->Error = range.Error;
                    else if (!job->Cancellation->IsCancellationRequested()) {
                        std::string error;
                        if (range.Path.empty() && !job->Streaming) {
                            AudioWaveProbe probe;
                            if (ProbeWaveBytes(range.Bytes, probe, error) && (job->ForceResident
                                || probe.DecodedByteCount < AutoStreamingDecodedByteThreshold)) {
                                job->Clip = AudioClip::Decode(range.Bytes, job->Error);
                                job->Complete.store(true, std::memory_order_release);
                                return;
                            }
                        }
                        auto stream = range.Path.empty()
                            ? AudioStreamSource::Open(std::move(range.Bytes), error)
                            : AudioStreamSource::OpenFileRange(range.Path, range.Offset, range.Size, error,
                                {}, job->Cooked && job->Range.HasSHA256Digest ? &job->Range.SHA256Digest : nullptr);
                        if (!stream) job->Error = error;
                        else if (!job->ForceResident && (job->Streaming || stream->GetFrameCount() * stream->GetFormat().BlockAlign
                            >= AutoStreamingDecodedByteThreshold)) job->Stream = std::move(stream);
                        else {
                            // Only short clips become resident. Decoding remains on this worker.
                            std::vector<uint8_t> bytes;
                            if (!range.Path.empty()) {
                                bytes.resize(static_cast<size_t>(range.Size));
                                std::ifstream file(range.Path, std::ios::binary);
                                file.seekg(static_cast<std::streamoff>(range.Offset));
                                if (!file.read(reinterpret_cast<char*>(bytes.data()), bytes.size()))
                                    throw std::runtime_error("Could not read prepared audio range");
                            } else {
                                // A non-persisted cold artifact is still available through its stream.
                                // Reconstruct the canonical WAV is unnecessary: preserve the stream.
                                job->Stream = std::move(stream);
                            }
                            if (!bytes.empty()) {
                                job->Clip = AudioClip::Decode(bytes, error);
                                if (!job->Clip) job->Error = error;
                            }
                        }
                    }
                } catch (const std::exception& e) { job->Error = e.what(); }
                catch (...) { job->Error = "Audio preparation failed"; }
                job->Complete.store(true, std::memory_order_release);
            };
            try {
                if (job->Cooked) {
                    job->Queued = AssetJobSystem::Get().TrySchedule(AutoStreamingDecodedByteThreshold * 3,
                        [job, finish] {
                            AudioArtifactRange range;
                            range.Path = job->Range.PackagePath; range.Offset = job->Range.Offset; range.Size = job->Range.Size;
                            finish(std::move(range));
                        });
                } else {
                    AssetLoadOptions options; options.Cancellation = job->Cancellation;
                    job->Queued = AssetManager::Get().GetDatabase().TryLoadAudioArtifactRangeAsync(job->Handle, options, finish);
                }
            } catch (const std::exception& e) {
                job->Error = e.what(); job->Complete.store(true, std::memory_order_release);
            }
        };
        for (auto& [handle, voice] : m_Voices) {
            const auto job = voice.Preparation;
            if (!job) continue;
            if (job->Cancellation->IsCancellationRequested()) {
                voice.Preparation.reset(); voice.DesiredState = AudioPlaybackState::Stopped; continue;
            }
            schedule(job);
            if (!job->Complete.load(std::memory_order_acquire)) continue;
            voice.Preparation.reset();
            if (!job->Error.empty()) {
                TC_Core_Warn("Audio preparation failed: {0}", job->Error);
                voice.DesiredState = AudioPlaybackState::Stopped; continue;
            }
            voice.Clip = job->Clip; voice.StreamSource = job->Stream;
            if (job->Clip) m_ClipCache.insert_or_assign(job->Handle, job->Clip);
            if (job->Stream) m_StreamCache.insert_or_assign(job->Handle, job->Stream);
            if (!job->Streaming) m_AutoStream.insert_or_assign(job->Handle, job->Stream != nullptr);
            std::string error;
            if (!RebuildVoice(voice, error)) {
                if (!job->Streaming && job->Stream && !job->ForceResident) {
                    // Preserve the automatic-streaming fallback on devices that
                    // cannot stream. Decode on a worker, never inside this pump.
                    auto& fallback = m_AutoPreparations[job->Handle];
                    if (!fallback || !fallback->ForceResident) {
                        fallback = std::make_shared<AudioPreparation>();
                        fallback->Handle = job->Handle; fallback->Cooked = job->Cooked;
                        fallback->Range = job->Range; fallback->ForceResident = true;
                    }
                    if (voice.BackendVoice) m_Device->DestroyVoice(voice.BackendVoice);
                    voice.BackendVoice = 0;
                    voice.StreamSource.reset(); voice.Preparation = fallback;
                    m_StreamCache.erase(job->Handle); m_AutoStream.erase(job->Handle);
                    continue;
                }
                TC_Core_Warn("Prepared audio playback failed: {0}", error);
                voice.DesiredState = AudioPlaybackState::Stopped;
            }
        }
    }

	AudioEngine::~AudioEngine()
	{
		Shutdown();
	}

	AudioEngine& AudioEngine::Get()
	{
		static AudioEngine instance;
		return instance;
	}

	bool AudioEngine::Initialize()
	{
		if (m_Device)
			return true;
		m_Device = CreateDefaultAudioDevice(m_FallbackReason);
		if (!m_Device)
			return false;
		m_UseDefaultRecovery = true;
		m_StreamingUnsupportedWarned = false;
		++m_DeviceGeneration;
		if (!m_FallbackReason.empty())
			TC_Core_Warn("Audio hardware is unavailable; using NullAudioDevice: {0}",
				m_FallbackReason);
		else
			TC_Core_Info("Audio backend initialized: {0}", m_Device->GetBackendName());
		return true;
	}

	bool AudioEngine::Initialize(std::unique_ptr<IAudioDevice> device,
		std::string& error)
	{
		error.clear();
		if (!device)
		{
			error = "Audio device is null";
			return false;
		}
		Shutdown();
		if (!device->Initialize(error))
			return false;
		m_Device = std::move(device);
		m_UseDefaultRecovery = false;
		m_StreamingUnsupportedWarned = false;
		m_FallbackReason.clear();
		++m_DeviceGeneration;
		return true;
	}

	void AudioEngine::Shutdown()
	{
		m_Voices.clear();
		m_OneShotVoices.clear();
		ReleaseAllClips();
		m_ClipCache.clear();
		m_StreamCache.clear();
		m_AutoStream.clear();
		if (m_Device)
			m_Device->Shutdown();
		m_Device.reset();
		m_FallbackReason.clear();
		m_MixerVolumes = { 1.0f, 1.0f, 1.0f };
        m_BusGraph=AudioBusGraph{};
        m_MixerMuted = {}; m_MixerSolo = {}; m_FadeDuration = 0; m_FadeElapsed = 0; m_Ducking = false; m_DuckEnvelope = 1;
		m_NextVoice = 1;
		m_UseDefaultRecovery = true;
		m_StreamingUnsupportedWarned = false;
	}

	Ref<AudioClip> AudioEngine::LoadClip(AssetHandle handle, std::string& error)
	{
		error.clear();
		if (static_cast<uint64_t>(handle) == 0)
		{
			error = "AudioClip AssetHandle must be nonzero";
			return {};
		}
		if (const auto iterator = m_ClipCache.find(handle);
			iterator != m_ClipCache.end())
			return iterator->second;

		AssetLoadResult imported = AssetManager::Get().LoadImportedArtifact(handle);
		if (!imported.Succeeded())
		{
			error = imported.Error.empty()
				? "Audio asset bytes could not be imported" : imported.Error;
			return {};
		}
		if (imported.Artifact.Type != AssetType::Audio)
		{
			error = "AssetHandle does not reference an Audio asset";
			return {};
		}
		Ref<AudioClip> clip = AudioClip::Decode(imported.Artifact.Bytes, error, nullptr,
			"Audio asset " + std::to_string(static_cast<uint64_t>(handle)));
		if (!clip)
			return {};
		m_ClipCache.emplace(handle, clip);
		return clip;
	}

	Ref<AudioStreamSource> AudioEngine::OpenAuthoringStreamSource(AssetHandle handle,
		AssetLoadResult& imported, std::string& error)
	{
		if (!imported.Succeeded() || imported.Artifact.Type != AssetType::Audio)
		{
			error = imported.Error.empty()
				? "Audio artifact could not be imported" : imported.Error;
			return {};
		}
		std::filesystem::path artifactPath;
		uint64_t artifactOffset = 0;
		uint64_t artifactSize = 0;
		// DDC entries wrap the artifact in a TCIMP envelope; the byte range
		// skips it so the stream reads the raw canonical WAV from disk.
		if (AssetManager::Get().GetDatabase().TryGetArtifactByteRange(
			imported.Artifact.ArtifactKey, artifactPath, artifactOffset,
			artifactSize))
			return AudioStreamSource::OpenFileRange(artifactPath,
				artifactOffset, artifactSize, error,
				"Audio artifact " + std::to_string(static_cast<uint64_t>(handle)));
		return AudioStreamSource::Open(std::move(imported.Artifact.Bytes),
			error, "Audio artifact " + std::to_string(static_cast<uint64_t>(handle)));
	}

	Ref<AudioStreamSource> AudioEngine::LoadStreamSource(AssetHandle handle,
		std::string& error)
	{
		error.clear();
		if (static_cast<uint64_t>(handle) == 0)
		{
			error = "Audio stream AssetHandle must be nonzero";
			return {};
		}
		if (const auto iterator = m_StreamCache.find(handle);
			iterator != m_StreamCache.end())
			return iterator->second;
		AssetManager& assets = AssetManager::Get();
		Ref<AudioStreamSource> source;
		if (assets.IsCookedPackageMounted())
		{
			CookedAssetRange range;
			if (!assets.TryGetCookedAssetRange(handle, range)
				|| range.Type != AssetType::Audio)
			{
				error = "AssetHandle does not reference a cooked Audio asset range";
				return {};
			}
			source = AudioStreamSource::OpenFileRange(range.PackagePath,
				range.Offset, range.Size, error,
				"Cooked audio asset "
					+ std::to_string(static_cast<uint64_t>(handle)),
				range.HasSHA256Digest ? &range.SHA256Digest : nullptr);
		}
		else
		{
			const AssetMetadata* metadata = assets.GetRegistry().GetMetadata(handle);
			if (!metadata || metadata->IsMissing || metadata->Type != AssetType::Audio)
			{
				error = "AssetHandle does not reference an authoring Audio source";
				return {};
			}
			auto range = assets.GetDatabase().LoadAudioArtifactRange(handle);
			if (!range.Succeeded()) { error = range.Error; return {}; }
			source = range.Path.empty() ? AudioStreamSource::Open(std::move(range.Bytes), error)
				: AudioStreamSource::OpenFileRange(range.Path, range.Offset, range.Size, error);
		}
		if (!source)
			return {};
		m_StreamCache.emplace(handle, source);
		return source;
	}

	void AudioEngine::ReleaseClip(AssetHandle handle)
	{
        for (auto* jobs : { &m_AutoPreparations, &m_StreamPreparations }) {
            const auto found = jobs->find(handle);
            if (found != jobs->end()) { found->second->Cancellation->Cancel(); jobs->erase(found); }
        }
		m_ClipCache.erase(handle);
		m_StreamCache.erase(handle);
		m_AutoStream.erase(handle);
	}

	void AudioEngine::ReleaseAllClips()
	{
        for (auto* jobs : { &m_AutoPreparations, &m_StreamPreparations }) {
            for (const auto& [handle, job] : *jobs) job->Cancellation->Cancel();
            jobs->clear();
        }
		m_ClipCache.clear();
		m_StreamCache.clear();
		m_AutoStream.clear();
	}

	bool AudioEngine::ShouldAutoStream(AssetHandle handle)
	{
		if (static_cast<uint64_t>(handle) == 0)
			return false;
		// A resident clip already paid for decoding; play it back directly.
		if (m_ClipCache.contains(handle))
			return false;
		const auto cached = m_AutoStream.find(handle);
		if (cached != m_AutoStream.end())
			return cached->second;
		bool decision = false;
		std::string probeError;
		AssetManager& assets = AssetManager::Get();
		if (assets.IsCookedPackageMounted())
		{
			// Header-only probe against the package range; no digest walk and
			// no artifact bytes are loaded for the decision.
			CookedAssetRange range;
			if (assets.TryGetCookedAssetRange(handle, range)
				&& range.Type == AssetType::Audio)
			{
				AudioWaveProbe probe;
				if (ProbeWaveFileRange(range.PackagePath, range.Offset,
					range.Size, probe, probeError))
					decision = probe.DecodedByteCount
						>= AutoStreamingDecodedByteThreshold;
			}
		}
		else
		{
			const AssetMetadata* metadata =
				assets.GetRegistry().GetMetadata(handle);
			if (metadata && !metadata->IsMissing
				&& metadata->Type == AssetType::Audio)
			{
                auto range = assets.GetDatabase().LoadAudioArtifactRange(handle);
                AudioWaveProbe probe;
                if (range.Succeeded() && (range.Path.empty()
                    ? ProbeWaveBytes(range.Bytes, probe, probeError)
                    : ProbeWaveFileRange(range.Path, range.Offset, range.Size, probe, probeError))) {
                    decision = probe.DecodedByteCount >= AutoStreamingDecodedByteThreshold;
                    if (decision && !m_StreamCache.contains(handle)) {
                        auto source = range.Path.empty()
                            ? AudioStreamSource::Open(std::move(range.Bytes), probeError)
                            : AudioStreamSource::OpenFileRange(range.Path, range.Offset, range.Size, probeError);
                        if (source) m_StreamCache.emplace(handle, std::move(source));
                    }
                }
			}
		}
		m_AutoStream.emplace(handle, decision);
		return decision;
	}

	bool AudioEngine::IsVoiceStreaming(AudioVoiceHandle voice) const
	{
		const auto iterator = m_Voices.find(voice);
		return iterator != m_Voices.end()
			&& iterator->second.StreamSource != nullptr;
	}

	AudioVoiceHandle AudioEngine::AllocateVoiceHandle()
	{
		AudioVoiceHandle handle = m_NextVoice++;
		if (handle == 0)
			handle = m_NextVoice++;
		while (m_Voices.contains(handle))
		{
			handle = m_NextVoice++;
			if (handle == 0)
				handle = m_NextVoice++;
		}
		return handle;
	}

	AudioVoiceHandle AudioEngine::CreateVoice(Ref<AudioClip> clip,
		AudioMixerGroup group, const AudioVoiceSettings& settings,
		std::string& error)
	{
		error.clear();
		if (!Initialize())
		{
			error = "Audio engine initialization failed";
			return 0;
		}
		if (!clip || !IsValidMixerGroup(group) || !IsValidVolume(settings.Volume)
			|| !std::isfinite(settings.Pitch) || settings.Pitch < MinimumAudioPitch
			|| settings.Pitch > MaximumAudioPitch)
		{
			error = "Audio voice settings are invalid";
			return 0;
		}
		VoiceRecord record;
		record.Clip = std::move(clip);
		record.Settings = settings;
		record.Group = group;
		AudioVoiceSettings effective = settings;
		effective.Volume = EffectiveVolume(record);
		record.BackendVoice = m_Device->CreateVoice(record.Clip, effective, error);
		if (record.BackendVoice == 0)
			return 0;
		const AudioVoiceHandle handle = AllocateVoiceHandle();
		m_Voices.emplace(handle, std::move(record));
		return handle;
	}

	AudioVoiceHandle AudioEngine::CreateVoice(AssetHandle clipHandle,
		AudioMixerGroup group, const AudioVoiceSettings& settings,
		std::string& error)
	{
		// Large clips play through the streaming path even without an
		// explicit opt-in, so BGM and long voice-over never decode into
		// resident memory by accident. Backends without streaming (Web)
		// reject the streaming voice and fall back to a decoded clip here.
		if (!m_ClipCache.contains(clipHandle) && ShouldAutoStream(clipHandle))
		{
			std::string streamError;
			const AudioVoiceHandle streamed = CreateStreamingVoice(clipHandle,
				group, settings, streamError);
			if (streamed != 0)
				return streamed;
			TC_Core_Warn("Auto-streaming audio asset {0} failed ({1});"
				" decoding a resident clip instead",
				static_cast<uint64_t>(clipHandle), streamError);
		}
		Ref<AudioClip> clip = LoadClip(clipHandle, error);
		return clip ? CreateVoice(std::move(clip), group, settings, error) : 0;
	}

	AudioVoiceHandle AudioEngine::CreateStreamingVoice(
		Ref<AudioStreamSource> source, AudioMixerGroup group,
		const AudioVoiceSettings& settings, std::string& error)
	{
		error.clear();
		if (!Initialize())
		{
			error = "Audio engine initialization failed";
			return 0;
		}
		if (!source || !IsValidMixerGroup(group) || !IsValidVolume(settings.Volume)
			|| !std::isfinite(settings.Pitch) || settings.Pitch < MinimumAudioPitch
			|| settings.Pitch > MaximumAudioPitch)
		{
			error = "Audio streaming voice settings are invalid";
			return 0;
		}
		// Ask the backend before building a streaming voice. A backend that
		// cannot stream is a capability gap, not a per-asset failure, so it
		// is reported as such and degrades to a resident clip.
		if (!m_Device->SupportsStreaming())
		{
			error = "The active audio backend cannot play streaming voices";
			WarnStreamingUnsupported();
			return 0;
		}
		VoiceRecord record;
		record.StreamSource = std::move(source);
		record.Settings = settings;
		record.Group = group;
		AudioVoiceSettings effective = settings;
		effective.Volume = EffectiveVolume(record);
		record.BackendVoice = m_Device->CreateStreamingVoice(
			record.StreamSource->CreateReader(), effective, error);
		if (record.BackendVoice == 0)
			return 0;
		const AudioVoiceHandle handle = AllocateVoiceHandle();
		m_Voices.emplace(handle, std::move(record));
		return handle;
	}

	AudioVoiceHandle AudioEngine::CreateStreamingVoice(AssetHandle clipHandle,
		AudioMixerGroup group, const AudioVoiceSettings& settings,
		std::string& error)
	{
		Ref<AudioStreamSource> source = LoadStreamSource(clipHandle, error);
		return source ? CreateStreamingVoice(std::move(source), group, settings, error)
			: 0;
	}

	bool AudioEngine::DestroyVoice(AudioVoiceHandle voice)
	{
		const auto iterator = m_Voices.find(voice);
		if (iterator == m_Voices.end())
			return false;
		if (m_Device && iterator->second.BackendVoice != 0)
			m_Device->DestroyVoice(iterator->second.BackendVoice);
		m_Voices.erase(iterator);
		return true;
	}

	bool AudioEngine::RebuildVoice(VoiceRecord& voice, std::string& error)
	{
		error.clear();
        if (voice.Preparation) return true;
		if (!m_Device)
		{
			error = "Audio device is unavailable";
			return false;
		}
		if (voice.StreamSource && !m_Device->SupportsStreaming())
		{
			error = "The active audio backend cannot play streaming voices";
			WarnStreamingUnsupported();
			return false;
		}
		AudioVoiceSettings effective = voice.Settings;
		effective.Volume = EffectiveVolume(voice);
		voice.BackendVoice = voice.StreamSource
			? m_Device->CreateStreamingVoice(voice.StreamSource->CreateReader(),
				effective, error)
			: m_Device->CreateVoice(voice.Clip, effective, error);
		if (voice.BackendVoice == 0)
			return false;
		if (!m_Device->SetSpatial(voice.BackendVoice, voice.Spatial))
		{
			error = "Audio device rejected restored spatial settings";
			return false;
		}
		if (voice.DesiredState == AudioPlaybackState::Playing
			&& !m_Device->Play(voice.BackendVoice))
		{
			error = "Audio device rejected restored playback";
			return false;
		}
		if (voice.DesiredState == AudioPlaybackState::Paused
			&& (!m_Device->Play(voice.BackendVoice)
				|| !m_Device->Pause(voice.BackendVoice)))
		{
			error = "Audio device rejected restored paused playback";
			return false;
		}
		return true;
	}

	void AudioEngine::WarnStreamingUnsupported()
	{
		if (m_StreamingUnsupportedWarned)
			return;
		m_StreamingUnsupportedWarned = true;
		TC_Core_Warn("Audio backend '{0}' does not support streaming playback;"
			" streaming voices degrade to decoded resident clips", GetBackendName());
	}

	bool AudioEngine::RecoverDevice()
	{
		if (!m_Device)
			return false;
		const std::string failedBackend = m_Device->GetBackendName();
		m_Device->Shutdown();
		m_Device.reset();

		std::string recoveryReason;
		if (m_UseDefaultRecovery)
			m_Device = CreateDefaultAudioDevice(recoveryReason);
		else
		{
			m_Device = CreateNullAudioDevice();
			if (m_Device && !m_Device->Initialize(recoveryReason))
				m_Device.reset();
		}
		if (!m_Device)
		{
			m_FallbackReason = recoveryReason.empty()
				? "audio device recovery failed" : recoveryReason;
			return false;
		}
		++m_DeviceGeneration;
		m_StreamingUnsupportedWarned = false;
		m_FallbackReason = recoveryReason.empty()
			? "Recovered after " + failedBackend + " became unavailable"
			: recoveryReason;
		for (auto& [handle, voice] : m_Voices)
		{
			(void)handle;
			voice.BackendVoice = 0;
			std::string voiceError;
			if (!RebuildVoice(voice, voiceError))
				TC_Core_Warn("Could not rebuild an audio voice after device loss: {0}",
					voiceError);
		}
		TC_Core_Warn("Audio backend '{0}' was lost; active voices were rebuilt on '{1}'",
			failedBackend, m_Device->GetBackendName());
		return true;
	}

	bool AudioEngine::Play(AudioVoiceHandle voice)
	{
		auto iterator = m_Voices.find(voice);
		if (iterator == m_Voices.end() || !m_Device)
			return false;
        if (iterator->second.Preparation) { iterator->second.DesiredState = AudioPlaybackState::Playing; return true; }
		if (iterator->second.BackendVoice == 0)
		{
			std::string error;
			if (!RebuildVoice(iterator->second, error))
				return false;
		}
		if (!m_Device->Play(iterator->second.BackendVoice))
			return false;
		iterator->second.DesiredState = AudioPlaybackState::Playing;
		return true;
	}

	bool AudioEngine::Pause(AudioVoiceHandle voice)
	{
		auto iterator = m_Voices.find(voice);
        if (iterator != m_Voices.end() && iterator->second.Preparation) {
            iterator->second.DesiredState = AudioPlaybackState::Paused; return true;
        }
		if (iterator == m_Voices.end() || !m_Device
			|| iterator->second.BackendVoice == 0
			|| !m_Device->Pause(iterator->second.BackendVoice))
			return false;
		iterator->second.DesiredState = AudioPlaybackState::Paused;
		return true;
	}

	bool AudioEngine::Stop(AudioVoiceHandle voice)
	{
		auto iterator = m_Voices.find(voice);
		if (iterator == m_Voices.end())
			return false;
		if (m_Device && iterator->second.BackendVoice != 0
			&& !m_Device->Stop(iterator->second.BackendVoice))
			return false;
		iterator->second.DesiredState = AudioPlaybackState::Stopped;
		return true;
	}

	bool AudioEngine::SetLoop(AudioVoiceHandle voice, bool loop)
	{
		auto iterator = m_Voices.find(voice);
		if (iterator == m_Voices.end())
			return false;
		if (m_Device && iterator->second.BackendVoice != 0
			&& !m_Device->SetLoop(iterator->second.BackendVoice, loop))
			return false;
		iterator->second.Settings.Loop = loop;
		return true;
	}

	bool AudioEngine::SetVolume(AudioVoiceHandle voice, float volume)
	{
		if (!IsValidVolume(volume))
			return false;
		auto iterator = m_Voices.find(voice);
		if (iterator == m_Voices.end())
			return false;
		VoiceRecord updated = iterator->second;
		updated.Settings.Volume = volume;
		if (!ApplyVolume(voice, updated))
			return false;
		iterator->second.Settings.Volume = volume;
		return true;
	}

	bool AudioEngine::SetPitch(AudioVoiceHandle voice, float pitch)
	{
		if (!std::isfinite(pitch) || pitch < MinimumAudioPitch || pitch > MaximumAudioPitch)
			return false;
		auto iterator = m_Voices.find(voice);
		if (iterator == m_Voices.end())
			return false;
		if (m_Device && iterator->second.BackendVoice != 0
			&& !m_Device->SetPitch(iterator->second.BackendVoice, pitch))
			return false;
		iterator->second.Settings.Pitch = pitch;
		return true;
	}

	bool AudioEngine::SetSpatial(AudioVoiceHandle voice,
		const AudioSpatialSettings& settings)
	{
		if (!std::isfinite(settings.Pan) || !std::isfinite(settings.DistanceGain)
			|| settings.Pan < -1.0f || settings.Pan > 1.0f
			|| settings.DistanceGain < 0.0f || settings.DistanceGain > 1.0f)
			return false;
		auto iterator = m_Voices.find(voice);
		if (iterator == m_Voices.end())
			return false;
		if (m_Device && iterator->second.BackendVoice != 0
			&& !m_Device->SetSpatial(iterator->second.BackendVoice, settings))
			return false;
		iterator->second.Spatial = settings;
		return true;
	}

	bool AudioEngine::SetMixerGroup(AudioVoiceHandle voice, AudioMixerGroup group)
	{
		if (!IsValidMixerGroup(group))
			return false;
		auto iterator = m_Voices.find(voice);
		if (iterator == m_Voices.end())
			return false;
		VoiceRecord updated = iterator->second;
		updated.Group = group;
		if (!ApplyVolume(voice, updated))
			return false;
		iterator->second.Group = group;
		return true;
	}

	AudioPlaybackState AudioEngine::GetState(AudioVoiceHandle voice) const
	{
		const auto iterator = m_Voices.find(voice);
		return iterator == m_Voices.end()
			? AudioPlaybackState::Stopped : iterator->second.DesiredState;
	}

	double AudioEngine::GetPlaybackSeconds(AudioVoiceHandle voice) const
	{
		const auto iterator = m_Voices.find(voice);
		return iterator != m_Voices.end() && m_Device
			&& iterator->second.BackendVoice != 0
			? m_Device->GetPlaybackSeconds(iterator->second.BackendVoice) : 0.0;
	}

	bool AudioEngine::SetMixerVolume(AudioMixerGroup group, float volume)
	{
		if (!IsValidMixerGroup(group) || !IsValidVolume(volume))
			return false;
		const size_t index = static_cast<size_t>(group);
		const float previous = m_MixerVolumes[index];
		m_MixerVolumes[index] = volume;
		for (const auto& [handle, voice] : m_Voices)
		{
			if (group != AudioMixerGroup::Master && voice.Group != group)
				continue;
			if (!ApplyVolume(handle, voice))
			{
				m_MixerVolumes[index] = previous;
				for (const auto& [rollbackHandle, rollbackVoice] : m_Voices)
					ApplyVolume(rollbackHandle, rollbackVoice);
				return false;
			}
		}
        m_FadeDuration = 0;
		return true;
	}

    AudioMixerSnapshot AudioEngine::GetMixerSnapshot() const { return {m_MixerVolumes, m_MixerMuted, m_MixerSolo}; }
    bool AudioEngine::ApplyMixerSnapshot(const AudioMixerSnapshot& snapshot, double fadeSeconds) {
        if (!std::isfinite(fadeSeconds) || fadeSeconds < 0) return false;
        for (float volume : snapshot.Volumes) if (!IsValidVolume(volume)) return false;
        if (fadeSeconds > 0) {
            m_FadeStart = GetMixerSnapshot(); m_FadeTarget = snapshot;
            m_FadeDuration = fadeSeconds; m_FadeElapsed = 0; return true;
        }
        const auto previous = GetMixerSnapshot();
        m_MixerVolumes = snapshot.Volumes; m_MixerMuted = snapshot.Muted; m_MixerSolo = snapshot.Solo;
        for (const auto& [handle, voice] : m_Voices) if (!ApplyVolume(handle, voice)) {
            m_MixerVolumes = previous.Volumes; m_MixerMuted = previous.Muted; m_MixerSolo = previous.Solo;
            for (const auto& [h, v] : m_Voices) ApplyVolume(h, v);
            return false;
        }
        m_FadeDuration = 0; return true;
    }
    bool AudioEngine::SetMixerMuted(AudioMixerGroup group, bool muted) {
        if (!IsValidMixerGroup(group)) return false;
        auto snapshot = GetMixerSnapshot(); snapshot.Muted[static_cast<size_t>(group)] = muted; return ApplyMixerSnapshot(snapshot);
    }
    bool AudioEngine::SetMixerSolo(AudioMixerGroup group, bool solo) {
        if (!IsValidMixerGroup(group)) return false;
        auto snapshot = GetMixerSnapshot(); snapshot.Solo[static_cast<size_t>(group)] = solo; return ApplyMixerSnapshot(snapshot);
    }
    bool AudioEngine::SetDucking(AudioMixerGroup trigger, AudioMixerGroup target, float gain, double attack, double release) {
        if (!IsValidMixerGroup(trigger) || !IsValidMixerGroup(target) || trigger == target || target == AudioMixerGroup::Master
            || !std::isfinite(gain) || gain < 0 || gain > 1 || !std::isfinite(attack) || !std::isfinite(release) || attack < 0 || release < 0) return false;
        m_Ducking = true; m_DuckTrigger = trigger; m_DuckTarget = target;
        m_DuckGain = gain; m_DuckAttack = attack; m_DuckRelease = release; return true;
    }
    void AudioEngine::ClearDucking() {
        m_Ducking = false; m_DuckEnvelope = 1;
        for (const auto& [handle, voice] : m_Voices) ApplyVolume(handle, voice);
    }

	float AudioEngine::GetMixerVolume(AudioMixerGroup group) const
	{
		return IsValidMixerGroup(group)
			? m_MixerVolumes[static_cast<size_t>(group)] : 0.0f;
	}

	void AudioEngine::Update(double deltaSeconds)
    {
        if (!std::isfinite(deltaSeconds) || deltaSeconds < 0) return;
        PumpPreparations();
        if (m_FadeDuration > 0) {
            const double duration = m_FadeDuration;
            const double elapsed = std::min(duration, m_FadeElapsed + deltaSeconds);
            const float t = static_cast<float>(elapsed / duration);
            auto next = m_FadeStart;
            for (size_t i = 0; i < 3; ++i) next.Volumes[i] += (m_FadeTarget.Volumes[i] - next.Volumes[i]) * t;
            if (elapsed >= duration) next = m_FadeTarget;
            if (ApplyMixerSnapshot(next)) { m_FadeElapsed = elapsed; m_FadeDuration = elapsed < duration ? duration : 0; }
        }
        if (m_Ducking) {
            bool triggered = false;
            for (const auto& [handle, voice] : m_Voices)
                if (voice.Group == m_DuckTrigger && voice.DesiredState == AudioPlaybackState::Playing && EffectiveVolume(voice) > 0) { triggered = true; break; }
            const float target = triggered ? m_DuckGain : 1.f;
            const double seconds = triggered ? m_DuckAttack : m_DuckRelease;
            const float next = seconds <= 0 ? target : m_DuckEnvelope + (target - m_DuckEnvelope) * static_cast<float>(1 - std::exp(-deltaSeconds / seconds));
            const float previous = m_DuckEnvelope; m_DuckEnvelope = next;
            for (const auto& [handle, voice] : m_Voices) if (!ApplyVolume(handle, voice)) {
                m_DuckEnvelope = previous;
                for (const auto& [h, v] : m_Voices) ApplyVolume(h, v);
                break;
            }
        }
		if (!m_Device)
			return;
		m_Device->Update(deltaSeconds);
		if (!m_Device->IsOperational())
		{
			RecoverDevice();
			return;
		}
		for (auto& [handle, voice] : m_Voices)
		{
			(void)handle;
			if (voice.BackendVoice != 0
				&& voice.DesiredState == AudioPlaybackState::Playing
				&& m_Device->GetState(voice.BackendVoice)
					== AudioPlaybackState::Stopped)
				voice.DesiredState = AudioPlaybackState::Stopped;
		}
		// Reap finished one-shots so repeated PlayOneShot calls never leak
		// voice records, and the implicit pool stays bounded by live sounds.
		for (size_t index = 0; index < m_OneShotVoices.size(); )
		{
			const auto found = m_Voices.find(m_OneShotVoices[index]);
			if (found == m_Voices.end()
				|| found->second.DesiredState != AudioPlaybackState::Playing)
			{
				(void)DestroyVoice(m_OneShotVoices[index]);
				m_OneShotVoices.erase(m_OneShotVoices.begin()
					+ static_cast<std::ptrdiff_t>(index));
				continue;
			}
			++index;
		}
	}

	AudioVoiceHandle AudioEngine::CreateOneShotVoice(AssetHandle clipHandle,
		AudioMixerGroup group, const AudioVoiceSettings& settings,
		const AudioSpatialSettings& spatial, uint32_t bus, std::string& error)
	{
		AudioVoiceSettings oneShot = settings;
		oneShot.Loop = false;
		const AudioVoiceHandle voice = CreateDeferredVoice(clipHandle, false, group, oneShot,
			error);
		if (voice == 0)
			return 0;
		if (!SetSpatial(voice, spatial) || !SetVoiceBus(voice, bus)
			|| !Play(voice))
		{
			std::string destroyError;
			(void)DestroyVoice(voice);
			error = "audio backend rejected the one-shot voice";
			return 0;
		}
		m_OneShotVoices.push_back(voice);
		return voice;
	}

	bool AudioEngine::IsValidMixerGroup(AudioMixerGroup group)
	{
		return group == AudioMixerGroup::Master || group == AudioMixerGroup::Music
			|| group == AudioMixerGroup::SFX;
	}

	bool AudioEngine::IsValidVolume(float volume)
	{
		return std::isfinite(volume) && volume >= 0.0f && volume <= 4.0f;
	}

    bool AudioEngine::ConfigureBusGraph(std::string_view document,std::string& error) {
        auto next=m_BusGraph;if(!next.Configure(document,error))return false;
        for(const auto& [handle,voice]:m_Voices)if(voice.Bus!=UINT32_MAX && !next.Contains(voice.Bus)) {error="audio graph removes a bus used by a live voice";return false;}
        auto old=m_BusGraph;m_BusGraph=std::move(next);
        for(const auto& [handle,voice]:m_Voices)if(!ApplyVolume(handle,voice)) {m_BusGraph=std::move(old);for(const auto& [h,v]:m_Voices)ApplyVolume(h,v);error="backend rejected graph update";return false;}return true;
    }
    bool AudioEngine::SetBus(uint32_t id,float volume,bool muted,bool solo) {
        auto old=m_BusGraph;if(!m_BusGraph.Set(id,volume,muted,solo))return false;
        for(const auto& [handle,voice]:m_Voices)if(!ApplyVolume(handle,voice)) {m_BusGraph=std::move(old);for(const auto& [h,v]:m_Voices)ApplyVolume(h,v);return false;}return true;
    }
    bool AudioEngine::SetVoiceBus(AudioVoiceHandle handle,uint32_t bus) {
        auto found=m_Voices.find(handle);if(found==m_Voices.end() || (bus!=UINT32_MAX && !m_BusGraph.Contains(bus)))return false;
        auto candidate=found->second;candidate.Bus=bus;if(!ApplyVolume(handle,candidate))return false;found->second.Bus=bus;return true;
    }

	float AudioEngine::EffectiveVolume(const VoiceRecord& voice) const
	{
        auto volumes=m_MixerVolumes;
        if(m_Ducking) volumes[static_cast<size_t>(m_DuckTarget)]*=m_DuckEnvelope;
        const uint32_t bus=voice.Bus==UINT32_MAX ? static_cast<uint32_t>(voice.Group) : voice.Bus;
        return std::clamp(voice.Settings.Volume*m_BusGraph.Gain(bus,volumes,m_MixerMuted,m_MixerSolo),0.f,4.f);
	}

	bool AudioEngine::ApplyVolume(AudioVoiceHandle,
		const VoiceRecord& voice)
	{
		return !m_Device || voice.BackendVoice == 0
			|| m_Device->SetVolume(voice.BackendVoice, EffectiveVolume(voice));
	}

	bool BuildAudioOutputMatrix(uint32_t sourceChannels, uint32_t outputChannels,
		const AudioSpatialSettings& settings, std::vector<float>& matrix)
	{
		matrix.clear();
		if (sourceChannels == 0 || outputChannels == 0
			|| sourceChannels > 64 || outputChannels > 64
			|| !std::isfinite(settings.Pan)
			|| !std::isfinite(settings.DistanceGain)
			|| settings.Pan < -1.0f || settings.Pan > 1.0f
			|| settings.DistanceGain < 0.0f || settings.DistanceGain > 1.0f)
			return false;

		std::vector<float> candidate(static_cast<size_t>(sourceChannels)
			* outputChannels, 0.0f);
		if (sourceChannels == 1)
		{
			if (outputChannels == 1)
				candidate[0] = settings.DistanceGain;
			else
			{
				const float angle = (settings.Pan + 1.0f)
					* 0.7853981633974483f;
				candidate[0] = std::cos(angle) * settings.DistanceGain;
				candidate[1] = std::sin(angle) * settings.DistanceGain;
			}
		}
		else
		{
			// A pan pair represents one point emitter. Applying it independently to
			// each source channel sums stereo into identical L/R output. Keep each
			// authored channel discrete and apply only distance attenuation.
			for (uint32_t source = 0; source < sourceChannels; ++source)
			{
				const uint32_t destination = source % outputChannels;
				candidate[static_cast<size_t>(source) * outputChannels
					+ destination] = settings.DistanceGain;
			}
		}
		matrix = std::move(candidate);
		return true;
	}

    AudioSpatialSettings CalculateAudioSpatial3D(glm::vec3 source, glm::vec3 listener, glm::vec3 right,
        float blend, float minDistance, float maxDistance, bool logarithmic) {
        const auto delta=glm::dvec3(source)-glm::dvec3(listener);
        const double distance=glm::length(delta), rightLength=glm::length(glm::dvec3(right));
        AudioSpatialSettings result;
        if(!std::isfinite(distance) || !std::isfinite(rightLength) || !std::isfinite(blend)
            || !std::isfinite(minDistance) || !std::isfinite(maxDistance) || minDistance<0 || maxDistance<=minDistance)
            return result;
        blend=std::clamp(blend,0.f,1.f);
        if(distance>0 && rightLength>0)
            result.Pan=float(std::clamp(glm::dot(delta,glm::dvec3(right))/(distance*rightLength),-1.,1.))*blend;
        const double normalized=std::clamp((distance-minDistance)/(maxDistance-minDistance),0.,1.);
        const double falloff=logarithmic ? std::log1p(9.*normalized)/std::log(10.) : normalized;
        result.DistanceGain=float(1.-blend*falloff);
        return result;
    }

	AudioSpatialSettings CalculateAudioSpatial2D(float sourceX, float sourceY,
		float listenerX, float listenerY, float listenerRightX,
		float listenerRightY, float spatialBlend, float minDistance,
		float maxDistance)
	{
		AudioSpatialSettings result;
		if (!std::isfinite(sourceX) || !std::isfinite(sourceY)
			|| !std::isfinite(listenerX) || !std::isfinite(listenerY)
			|| !std::isfinite(listenerRightX) || !std::isfinite(listenerRightY)
			|| !std::isfinite(spatialBlend) || !std::isfinite(minDistance)
			|| !std::isfinite(maxDistance) || minDistance < 0.0f
			|| maxDistance <= minDistance)
			return result;
		const float blend = std::clamp(spatialBlend, 0.0f, 1.0f);
		const float dx = sourceX - listenerX;
		const float dy = sourceY - listenerY;
		const float distance = std::sqrt(dx * dx + dy * dy);
		const float rightLength = std::sqrt(listenerRightX * listenerRightX
			+ listenerRightY * listenerRightY);
		if (distance > 1.0e-6f && rightLength > 1.0e-6f)
			result.Pan = std::clamp((dx * listenerRightX + dy * listenerRightY)
				/ (distance * rightLength), -1.0f, 1.0f) * blend;
		float distanceGain = 1.0f;
		if (distance >= maxDistance)
			distanceGain = 0.0f;
		else if (distance > minDistance)
			distanceGain = 1.0f - (distance - minDistance)
				/ (maxDistance - minDistance);
		result.DistanceGain = 1.0f + (distanceGain - 1.0f) * blend;
		return result;
	}

}
