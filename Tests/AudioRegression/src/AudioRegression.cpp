#include <TomCat/Asset/Asset.h>
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Audio/AudioClip.h"
#include "TomCat/Audio/AudioDevice.h"
#include "TomCat/Audio/AudioEngine.h"
#include "TomCat/Audio/AudioSceneRuntime.h"
#include "TomCat/Asset/SoundGraphAsset.h"
#include "TomCat/Asset/ContentHash.h"
#include "TomCat/Core/Log.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Scene/Serialization/AssetReferenceVisitor.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"
#include "TomCat/Scripting/ScriptGlue.h"

#include <yaml-cpp/yaml.h>

#include <spdlog/sinks/callback_sink.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>
#include <thread>

namespace {

	void Require(bool condition, const char* message)
	{
		if (!condition)
			throw std::runtime_error(message);
	}

	void AppendU16(std::vector<uint8_t>& bytes, uint16_t value)
	{
		bytes.push_back(static_cast<uint8_t>(value));
		bytes.push_back(static_cast<uint8_t>(value >> 8));
	}

	void AppendU32(std::vector<uint8_t>& bytes, uint32_t value)
	{
		bytes.push_back(static_cast<uint8_t>(value));
		bytes.push_back(static_cast<uint8_t>(value >> 8));
		bytes.push_back(static_cast<uint8_t>(value >> 16));
		bytes.push_back(static_cast<uint8_t>(value >> 24));
	}

	void AppendFourCC(std::vector<uint8_t>& bytes, const char* value)
	{
		bytes.insert(bytes.end(), value, value + 4);
	}

	std::vector<uint8_t> MakeWave(uint16_t channels = 1,
		uint32_t sampleRate = 8000, uint32_t frames = 800)
	{
		const uint16_t bits = 16;
		const uint16_t blockAlign = channels * bits / 8;
		const uint32_t dataSize = frames * blockAlign;
		std::vector<uint8_t> result;
		AppendFourCC(result, "RIFF"); AppendU32(result, 36 + dataSize);
		AppendFourCC(result, "WAVE"); AppendFourCC(result, "fmt ");
		AppendU32(result, 16); AppendU16(result, 1); AppendU16(result, channels);
		AppendU32(result, sampleRate); AppendU32(result, sampleRate * blockAlign);
		AppendU16(result, blockAlign); AppendU16(result, bits);
		AppendFourCC(result, "data"); AppendU32(result, dataSize);
		for (uint32_t frame = 0; frame < frames; ++frame)
		{
			const int16_t sample = static_cast<int16_t>((frame % 64) * 300 - 9600);
			for (uint16_t channel = 0; channel < channels; ++channel)
				AppendU16(result, static_cast<uint16_t>(sample));
		}
		return result;
	}

	class FailingAudioDevice final : public TomCat::IAudioDevice
	{
	public:
		bool Initialize(std::string& error) override
		{
			m_Inner = TomCat::CreateNullAudioDevice();
			m_Operational = m_Inner && m_Inner->Initialize(error);
			return m_Operational;
		}
		void Shutdown() override
		{
			if (m_Inner) m_Inner->Shutdown();
			m_Inner.reset();
			m_Operational = false;
		}
		bool IsHardwareAvailable() const override { return false; }
		bool IsOperational() const override
		{ return m_Operational && m_Inner && m_Inner->IsOperational(); }
		const char* GetBackendName() const override { return "FailingAudioDevice"; }
		bool SupportsStreaming() const override
		{ return m_Inner && m_Inner->SupportsStreaming(); }
		TomCat::AudioVoiceHandle CreateVoice(TomCat::Ref<TomCat::AudioClip> clip,
			const TomCat::AudioVoiceSettings& settings, std::string& error) override
		{ return m_Inner->CreateVoice(std::move(clip), settings, error); }
		TomCat::AudioVoiceHandle CreateStreamingVoice(
			std::unique_ptr<TomCat::IAudioStream> stream,
			const TomCat::AudioVoiceSettings& settings, std::string& error) override
		{ return m_Inner->CreateStreamingVoice(std::move(stream), settings, error); }
		bool DestroyVoice(TomCat::AudioVoiceHandle voice) override
		{
			++m_DestroyVoiceCalls;
			return m_Inner->DestroyVoice(voice);
		}
		bool Play(TomCat::AudioVoiceHandle voice) override { return m_Inner->Play(voice); }
		bool Pause(TomCat::AudioVoiceHandle voice) override { return m_Inner->Pause(voice); }
		bool Stop(TomCat::AudioVoiceHandle voice) override { return m_Inner->Stop(voice); }
		bool SetLoop(TomCat::AudioVoiceHandle voice, bool value) override
		{
			++m_SettingCalls;
			return !m_RejectSettingChanges && m_Inner->SetLoop(voice, value);
		}
		bool SetVolume(TomCat::AudioVoiceHandle voice, float value) override
		{
			++m_SettingCalls;
			return !m_RejectSettingChanges && m_Inner->SetVolume(voice, value);
		}
		bool SetPitch(TomCat::AudioVoiceHandle voice, float value) override
		{
			++m_SettingCalls;
			return !m_RejectSettingChanges && m_Inner->SetPitch(voice, value);
		}
		bool SetSpatial(TomCat::AudioVoiceHandle voice,
			const TomCat::AudioSpatialSettings& value) override
		{
			++m_SettingCalls;
			return !m_RejectSettingChanges && m_Inner->SetSpatial(voice, value);
		}
		TomCat::AudioPlaybackState GetState(TomCat::AudioVoiceHandle voice) const override
		{ return m_Inner->GetState(voice); }
		double GetPlaybackSeconds(TomCat::AudioVoiceHandle voice) const override
		{ return m_Inner->GetPlaybackSeconds(voice); }
		void Update(double deltaSeconds) override
		{
			m_Inner->Update(deltaSeconds);
			if (m_FailNextUpdate) m_Operational = false;
		}
		void FailNextUpdate() { m_FailNextUpdate = true; }
		void RejectSettingChanges(bool reject) { m_RejectSettingChanges = reject; }
		size_t GetSettingCallCount() const { return m_SettingCalls; }
		size_t GetDestroyVoiceCallCount() const { return m_DestroyVoiceCalls; }
	private:
		std::unique_ptr<TomCat::IAudioDevice> m_Inner;
		bool m_Operational = false;
		bool m_FailNextUpdate = false;
		bool m_RejectSettingChanges = false;
		size_t m_SettingCalls = 0;
		size_t m_DestroyVoiceCalls = 0;
	};

	// Models a backend that cannot stream, like the web backend: the engine
	// must learn that from the capability query instead of discovering it
	// through a failed voice creation.
	class RejectingStreamingDevice final : public TomCat::IAudioDevice
	{
	public:
		bool Initialize(std::string& error) override
		{
			m_Inner = TomCat::CreateNullAudioDevice();
			return m_Inner && m_Inner->Initialize(error);
		}
		void Shutdown() override
		{
			if (m_Inner) m_Inner->Shutdown();
			m_Inner.reset();
		}
		bool IsHardwareAvailable() const override { return false; }
		bool IsOperational() const override
		{ return m_Inner && m_Inner->IsOperational(); }
		const char* GetBackendName() const override { return "RejectingStreamingDevice"; }
		bool SupportsStreaming() const override { return false; }
		TomCat::AudioVoiceHandle CreateVoice(TomCat::Ref<TomCat::AudioClip> clip,
			const TomCat::AudioVoiceSettings& settings, std::string& error) override
		{ return m_Inner->CreateVoice(std::move(clip), settings, error); }
		TomCat::AudioVoiceHandle CreateStreamingVoice(
			std::unique_ptr<TomCat::IAudioStream>,
			const TomCat::AudioVoiceSettings&,
			std::string& error) override
		{
			error = "streaming is not supported by this backend";
			return 0;
		}
		bool DestroyVoice(TomCat::AudioVoiceHandle voice) override
		{ return m_Inner->DestroyVoice(voice); }
		bool Play(TomCat::AudioVoiceHandle voice) override
		{ return m_Inner->Play(voice); }
		bool Pause(TomCat::AudioVoiceHandle voice) override
		{ return m_Inner->Pause(voice); }
		bool Stop(TomCat::AudioVoiceHandle voice) override
		{ return m_Inner->Stop(voice); }
		bool SetLoop(TomCat::AudioVoiceHandle voice, bool loop) override
		{ return m_Inner->SetLoop(voice, loop); }
		bool SetVolume(TomCat::AudioVoiceHandle voice, float volume) override
		{ return m_Inner->SetVolume(voice, volume); }
		bool SetPitch(TomCat::AudioVoiceHandle voice, float pitch) override
		{ return m_Inner->SetPitch(voice, pitch); }
		bool SetSpatial(TomCat::AudioVoiceHandle voice,
			const TomCat::AudioSpatialSettings& value) override
		{ return m_Inner->SetSpatial(voice, value); }
		TomCat::AudioPlaybackState GetState(TomCat::AudioVoiceHandle voice) const override
		{ return m_Inner->GetState(voice); }
		double GetPlaybackSeconds(TomCat::AudioVoiceHandle voice) const override
		{ return m_Inner->GetPlaybackSeconds(voice); }
		void Update(double deltaSeconds) override
		{ m_Inner->Update(deltaSeconds); }
	private:
		std::unique_ptr<TomCat::IAudioDevice> m_Inner;
	};

	// Captures the core log so a regression can assert that a degradation is
	// production visible instead of a silent fallback. The sink is installed
	// once, before any worker thread exists, because the logger iterates its
	// sink list without a lock.
	class CoreLogCapture
	{
	public:
		struct State
		{
			std::mutex Mutex;
			std::vector<std::string> Lines;
		};

		CoreLogCapture()
		{
			m_State = std::make_shared<State>();
			auto state = m_State;
			auto sink = std::make_shared<spdlog::sinks::callback_sink_mt>(
				[state](const spdlog::details::log_msg& message)
				{
					std::lock_guard<std::mutex> lock(state->Mutex);
					state->Lines.emplace_back(message.payload.data(), message.payload.size());
				});
			TomCat::Log::GetCoreLogger()->sinks().push_back(sink);
		}

		void Clear()
		{
			std::lock_guard<std::mutex> lock(m_State->Mutex);
			m_State->Lines.clear();
		}

		bool Contains(const std::string& needle) const
		{
			std::lock_guard<std::mutex> lock(m_State->Mutex);
			for (const std::string& line : m_State->Lines)
				if (line.find(needle) != std::string::npos)
					return true;
			return false;
		}

	private:
		std::shared_ptr<State> m_State;
	};

	// The capture is created on first use, which happens after Log::Init().
	CoreLogCapture& LogCapture()
	{
		static CoreLogCapture capture;
		return capture;
	}

	void TestWaveDecode()
	{
		std::string error;
		TomCat::AudioDecodeStatus status{};
		auto clip = TomCat::AudioClip::Decode(MakeWave(2), error, &status, "valid.wav");
		Require(clip && error.empty() && status == TomCat::AudioDecodeStatus::Success,
			"valid WAV did not decode");
		Require(clip->GetChannels() == 2 && clip->GetSampleRate() == 8000
			&& clip->GetBitsPerSample() == 16 && clip->GetFrameCount() == 800,
			"decoded WAV metadata is wrong");
		Require(std::abs(clip->GetDurationSeconds() - 0.1) < 1.0e-9,
			"decoded WAV duration is wrong");
		auto tail=clip->FromFrame(320);
		Require(tail && tail->GetFrameCount()==480 && tail->GetChannels()==2 &&
			tail->GetSampleRate()==8000 && tail->GetBlockAlign()==clip->GetBlockAlign() &&
			std::equal(tail->GetPcmBytes().begin(),tail->GetPcmBytes().end(),
				clip->GetPcmBytes().begin()+320*clip->GetBlockAlign()) &&
			!clip->FromFrame(800),"Timeline seek must preserve complete interleaved frames");

		auto truncated = MakeWave();
		truncated.pop_back();
		Require(!TomCat::AudioClip::Decode(truncated, error, &status)
			&& status == TomCat::AudioDecodeStatus::MalformedData,
			"truncated WAV was accepted");
		const std::vector<uint8_t> ogg{ 'O','g','g','S',0,2,3,4 };
		Require(!TomCat::AudioClip::Decode(ogg, error, &status)
			&& status == TomCat::AudioDecodeStatus::MalformedData,
            "truncated OGG must report malformed data");
	}

    void TestVorbisFixture() {
        std::ifstream input(std::filesystem::path(__FILE__).parent_path().parent_path() / "Fixtures/sine-440-mono.ogg", std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), {});
        std::string error;
        auto clip = TomCat::AudioClip::Decode(bytes, error);
        Require(clip && clip->GetChannels() == 1 && clip->GetSampleRate() == 8000 && clip->GetFrameCount() == 8000, "real Vorbis fixture did not decode");
        bytes.resize(64);
        Require(!TomCat::AudioClip::Decode(bytes, error), "truncated Vorbis fixture was accepted");
    }

    void TestMp3Fixture() {
        std::ifstream input(std::filesystem::path(__FILE__).parent_path().parent_path() / "Fixtures/sine-440-mono.mp3", std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), {});
        Require(!bytes.empty(), "MP3 fixture is missing");
        std::string error;
        auto clip = TomCat::AudioClip::Decode(bytes, error);
        Require(clip != nullptr, ("real MP3 fixture did not decode: " + error).c_str());
        // MP3 encoders pad with encoder delay and a final partial frame, so the
        // frame count is at least the source length and below one extra second.
        Require(clip->GetChannels() == 1 && clip->GetSampleRate() == 8000
            && clip->GetFrameCount() >= 8000 && clip->GetFrameCount() < 16000,
            "MP3 fixture decoded with the wrong format or length");
        // The 440 Hz sine at amplitude 0.2 must survive decoding: check RMS.
        const auto& pcm = clip->GetPcmBytes();
        double sum = 0.0;
        const size_t samples = pcm.size() / 2;
        for (size_t index = 0; index < samples; ++index) {
            int16_t value = 0;
            std::memcpy(&value, pcm.data() + index * 2, 2);
            const double normalized = value / 32768.0;
            sum += normalized * normalized;
        }
        const double rms = std::sqrt(sum / std::max<size_t>(samples, 1));
        Require(rms > 0.08 && rms < 0.2, "MP3 fixture decoded without the expected signal");

        std::vector<uint8_t> truncated(bytes.begin(), bytes.begin() + 8);
        Require(!TomCat::AudioClip::Decode(truncated, error), "truncated MP3 header was accepted");
        std::vector<uint8_t> id3Only = { 'I', 'D', '3', 4, 0, 0, 0, 0, 0, 0 };
        Require(!TomCat::AudioClip::Decode(id3Only, error), "ID3 tag without audio was accepted");
        Require(TomCat::AssetTypeFromPath("Music/Theme.mp3") == TomCat::AssetType::Audio,
            ".mp3 files must import as Audio");
    }

	void TestNullDeviceStateMachine()
	{
		std::string error;
		auto device = TomCat::CreateNullAudioDevice();
		Require(device && device->Initialize(error) && error.empty(),
			"NullAudioDevice did not initialize");
		auto clip = TomCat::AudioClip::Decode(MakeWave(), error);
		TomCat::AudioVoiceSettings settings;
		settings.Volume = 0.5f; settings.Pitch = 2.0f;
		const auto voice = device->CreateVoice(clip, settings, error);
		Require(voice != 0 && device->Play(voice), "Null voice did not play");
		device->Update(0.02);
		Require(std::abs(device->GetPlaybackSeconds(voice) - 0.04) < 1.0e-9,
			"pitch did not affect Null playback cursor");
		Require(device->Pause(voice), "Null voice did not pause");
		device->Update(1.0);
		Require(std::abs(device->GetPlaybackSeconds(voice) - 0.04) < 1.0e-9,
			"paused Null voice advanced");
		Require(device->Play(voice) && device->SetLoop(voice, true),
			"Null voice did not resume/loop");
		device->Update(0.08);
		Require(device->GetState(voice) == TomCat::AudioPlaybackState::Playing
			&& device->GetPlaybackSeconds(voice) < clip->GetDurationSeconds(),
			"looping Null voice stopped");
		Require(device->SetVolume(voice, 4.0f) && !device->SetVolume(voice, -0.1f)
			&& device->SetPitch(voice, TomCat::MinimumAudioPitch)
			&& device->SetPitch(voice, 0.02f) && !device->SetPitch(voice, 0.009f)
			&& !device->SetPitch(voice, 0.0f),
			"Null voice parameter validation failed");
		Require(device->Stop(voice)
			&& device->GetState(voice) == TomCat::AudioPlaybackState::Stopped
			&& device->GetPlaybackSeconds(voice) == 0.0,
			"Null voice did not stop/reset");
		device->Shutdown();
	}

	void TestBoundedPcmWaveStreaming()
	{
		std::string error;
		std::vector<uint8_t> wave = MakeWave(2, 48000, 48000 * 90);
		const size_t encodedBytes = wave.size();
		const TomCat::ContentSHA256Digest waveDigest =
			TomCat::ComputeContentSHA256Digest(wave);
		const std::vector<uint8_t> packagePrefix(37, 0xA5);
		const std::filesystem::path path = std::filesystem::temp_directory_path()
			/ ("TomCatAudioRegression-" + std::to_string(
				std::chrono::steady_clock::now().time_since_epoch().count()) + ".wav");
		struct Cleanup
		{
			std::filesystem::path Path;
			~Cleanup() { std::error_code ignored; std::filesystem::remove(Path, ignored); }
		} cleanup{ path };
		{
			std::ofstream output(path, std::ios::binary | std::ios::trunc);
			Require(static_cast<bool>(output), "long WAV fixture could not be created");
			output.write(reinterpret_cast<const char*>(packagePrefix.data()),
				static_cast<std::streamsize>(packagePrefix.size()));
			output.write(reinterpret_cast<const char*>(wave.data()),
				static_cast<std::streamsize>(wave.size()));
			Require(static_cast<bool>(output), "long WAV fixture could not be written");
		}
		wave.clear();
		wave.shrink_to_fit();
		auto source = TomCat::AudioStreamSource::OpenFileRange(path,
			packagePrefix.size(),
			encodedBytes, error, "long-music.wav", &waveDigest);
		Require(source && error.empty()
			&& source->GetEncodedByteCount() == encodedBytes
			&& source->IsFileBacked() && source->GetResidentByteCount() == 0,
			"long PCM WAV source retained PCM instead of opening a file range");
		const std::streamoff damagedOffset = static_cast<std::streamoff>(
			packagePrefix.size() + encodedBytes / 2);
		auto flipFixtureByte = [&]()
		{
			std::fstream file(path, std::ios::binary | std::ios::in
				| std::ios::out);
			Require(static_cast<bool>(file),
				"long WAV fixture could not be reopened for digest testing");
			file.seekg(damagedOffset);
			char value = 0;
			file.read(&value, 1);
			Require(static_cast<bool>(file),
				"long WAV fixture digest byte could not be read");
			value ^= 0x01;
			file.seekp(damagedOffset);
			file.write(&value, 1);
			file.flush();
			Require(static_cast<bool>(file),
				"long WAV fixture digest byte could not be written");
		};
		flipFixtureByte();
		Require(!TomCat::AudioStreamSource::OpenFileRange(path,
			packagePrefix.size(), encodedBytes, error, "damaged-music.wav",
			&waveDigest)
			&& error.find("SHA-256") != std::string::npos,
			"file-backed audio accepted bytes that no longer matched the tcpak digest");
		flipFixtureByte();
		auto reader = source->CreateReader();
		// File-backed readers prefetch on a worker into a ring of about one
		// second; the decoded history stays bounded by that ring.
		const size_t blockAlign = source->GetFormat().BlockAlign;
		const size_t ringBound = (std::max<size_t>)(
			size_t(source->GetFormat().SampleRate) * blockAlign, 64 * 1024);
		Require(reader && reader->GetDecoderBufferedByteCount() <= ringBound,
			"PCM stream decoder retained an unexpected decoded history");
		std::vector<uint8_t> chunk(64 * 1024);
		std::vector<uint8_t> direct(64 * 1024);
		size_t total = 0;
		size_t maximumRead = 0;
		bool matches = true;
		for (;;)
		{
			const size_t read = reader->ReadFrames(chunk);
			if (read == 0) break;
			// The prefetched bytes must equal a direct read of the same frames.
			const size_t expected = source->CopyFrames(total / blockAlign,
				std::span<uint8_t>(direct.data(), read));
			matches = matches && expected == read
				&& std::equal(chunk.begin(), chunk.begin() + read, direct.begin());
			total += read;
			maximumRead = (std::max)(maximumRead, read);
			Require(reader->GetDecoderBufferedByteCount() <= ringBound,
				"PCM stream prefetch exceeded its ring");
		}
		Require(total == source->GetFrameCount() * blockAlign
			&& maximumRead <= chunk.size() && matches,
			"PCM stream did not read the long WAV through bounded chunks");
		Require(reader->SeekFrame(0) && reader->GetFramePosition() == 0,
			"PCM stream seek-to-loop boundary failed");
		{
			const uint64_t middle = source->GetFrameCount() / 2;
			Require(reader->SeekFrame(middle) && reader->GetFramePosition() == middle,
				"PCM stream seek into the middle failed");
			const size_t read = reader->ReadFrames(chunk);
			const size_t expected = source->CopyFrames(middle, std::span<uint8_t>(direct.data(), read));
			Require(read > 0 && expected == read
				&& std::equal(chunk.begin(), chunk.begin() + read, direct.begin()),
				"PCM stream returned stale prefetched data after a seek");
			auto clone = reader->Clone();
			Require(clone && clone->GetFramePosition() == middle + read / blockAlign,
				"PCM stream clone lost its position");
			Require(reader->SeekFrame(0), "PCM stream could not rewind after the middle seek");
		}

		TomCat::AudioEngine engine;
		Require(engine.Initialize(TomCat::CreateNullAudioDevice(), error),
			"stream test could not initialize NullAudioDevice");
		TomCat::AudioVoiceSettings settings;
		settings.Loop = true;
		const auto voice = engine.CreateStreamingVoice(source,
			TomCat::AudioMixerGroup::Music, settings, error);
		Require(voice != 0 && engine.Play(voice),
			"long PCM WAV streaming voice did not start");
		engine.Update(100.0);
		Require(engine.GetState(voice) == TomCat::AudioPlaybackState::Playing
			&& engine.Pause(voice) && engine.Play(voice),
			"streaming loop/pause/resume state machine failed");

		std::vector<uint8_t> ogg{ 'O','g','g','S',0,2,3,4 };
		Require(!TomCat::AudioStreamSource::Open(std::move(ogg), error)
			&& error.find("not available") != std::string::npos,
			"OGG streaming must remain an explicit unsupported extension point");
	}

	void TestSpatializationMath()
	{
        const auto front=TomCat::CalculateAudioSpatial3D({0,0,6},{0,0,0},{1,0,0},1,1,11,false);
        const auto turned=TomCat::CalculateAudioSpatial3D({0,0,6},{0,0,0},{0,0,-1},1,1,11,true);
        Require(front.Pan==0 && front.DistanceGain==.5f && turned.Pan==-1
            && turned.DistanceGain>0 && turned.DistanceGain<front.DistanceGain, "3D listener axes or falloff incorrect");
		const TomCat::AudioSpatialSettings right = TomCat::CalculateAudioSpatial2D(
			10.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 20.0f);
		Require(std::abs(right.Pan - 1.0f) < 1.0e-6f
			&& right.DistanceGain > 0.0f && right.DistanceGain < 1.0f,
			"right-side spatial pan/distance attenuation is wrong");
		const TomCat::AudioSpatialSettings twoD = TomCat::CalculateAudioSpatial2D(
			1000.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 20.0f);
		Require(twoD.Pan == 0.0f && twoD.DistanceGain == 1.0f,
			"SpatialBlend zero must preserve transform-independent 2D audio");

		std::vector<float> matrix;
		Require(TomCat::BuildAudioOutputMatrix(2, 2, twoD, matrix)
			&& matrix == std::vector<float>({ 1.0f, 0.0f, 0.0f, 1.0f }),
			"2D stereo routing must preserve an identity channel matrix");

		TomCat::AudioSpatialSettings hardRight;
		hardRight.Pan = 1.0f;
		hardRight.DistanceGain = 0.25f;
		Require(TomCat::BuildAudioOutputMatrix(1, 2, hardRight, matrix)
			&& std::abs(matrix[0]) < 1.0e-6f
			&& std::abs(matrix[1] - 0.25f) < 1.0e-6f,
			"mono point-source spatialization did not route to the correct channel");
		Require(TomCat::BuildAudioOutputMatrix(2, 2, hardRight, matrix)
			&& matrix == std::vector<float>({ 0.25f, 0.0f, 0.0f, 0.25f }),
			"stereo spatial routing collapsed authored channels instead of preserving them");

		matrix = { 9.0f };
		Require(!TomCat::BuildAudioOutputMatrix(0, 2, twoD, matrix)
			&& matrix.empty(),
			"invalid audio matrix dimensions were not rejected transactionally");
	}

	void TestDeviceLossRecovery()
	{
		std::string error;
		auto injected = std::make_unique<FailingAudioDevice>();
		FailingAudioDevice* failure = injected.get();
		TomCat::AudioEngine engine;
		Require(engine.Initialize(std::move(injected), error),
			"failure-injection audio device did not initialize");
		auto clip = TomCat::AudioClip::Decode(MakeWave(1, 8000, 8000), error);
		auto stream = TomCat::AudioStreamSource::Open(
			MakeWave(1, 8000, 8000 * 2), error, "recovery-stream.wav");
		TomCat::AudioVoiceSettings settings;
		settings.Loop = true;
		const auto voice = engine.CreateVoice(clip, TomCat::AudioMixerGroup::Music,
			settings, error);
		const auto streamVoice = engine.CreateStreamingVoice(stream,
			TomCat::AudioMixerGroup::Music, settings, error);
		Require(voice != 0 && streamVoice != 0
			&& engine.Play(voice) && engine.Play(streamVoice),
			"device-loss fixture voice did not start");
		const uint64_t generation = engine.GetDeviceGeneration();
		failure->FailNextUpdate();
		engine.Update(0.01);
		Require(engine.GetDeviceGeneration() == generation + 1
			&& std::string(engine.GetBackendName()) == "NullAudioDevice"
			&& engine.HasVoice(voice)
			&& engine.HasVoice(streamVoice)
			&& engine.GetState(voice) == TomCat::AudioPlaybackState::Playing
			&& engine.GetState(streamVoice) == TomCat::AudioPlaybackState::Playing,
			"device loss did not rebuild active clip and streaming voices on NullAudioDevice");
	}

    void TestAudioBusGraph() {
        using namespace TomCat;std::string error;
        const std::string document=R"(SchemaVersion: 1
Buses:
  - {ID: 0, Name: Master, Volume: 0.5}
  - {ID: 1, Name: Music, Sends: [{Target: 0}]}
  - {ID: 2, Name: SFX, Sends: [{Target: 0}]}
  - {ID: 10, Name: Weapons, Volume: 0.5, Sends: [{Target: 2, Gain: 0.5}, {Target: 1, Gain: 0.25}]}
  - {ID: 11, Name: Rifle, Sends: [{Target: 10}]}
)";
        AudioBusGraph graph;Require(graph.Configure(document,error),"valid bus graph rejected");
        const std::array<float,3> volumes{1,1,1};const std::array<bool,3> flags{};
        Require(std::abs(graph.Gain(11,volumes,flags,flags)-.1875f)<.0001f,"audio sends did not accumulate through hierarchy");
        Require(graph.Set(10,.5f,true,false) && graph.Gain(11,volumes,flags,flags)==0,"ancestor mute failed");
        Require(graph.Set(10,.5f,false,true) && graph.Gain(11,volumes,flags,flags)>0 && graph.Gain(1,volumes,flags,flags)==0,"bus solo did not isolate subtree");
        auto cyclic=document;auto position=cyclic.find("{Target: 10}");cyclic.replace(position,12,"{Target: 11}");
        Require(!graph.Configure(cyclic,error) && graph.Contains(10),"cycle accepted or failed update destroyed graph");
        AudioEngine engine;Require(engine.Initialize(CreateNullAudioDevice(),error) && engine.ConfigureBusGraph(document,error),"engine bus graph failed");
        auto clip=AudioClip::Decode(MakeWave(),error);auto voice=engine.CreateVoice(clip,AudioMixerGroup::SFX,{},error);
        Require(voice && engine.SetVoiceBus(voice,11) && !engine.SetVoiceBus(voice,999),"voice bus routing invalid");
        auto missing=document;missing.erase(missing.find("  - {ID: 11"));
        Require(!engine.ConfigureBusGraph(missing,error),"live voice bus removal accepted");
        Require(engine.DestroyVoice(voice) && engine.ConfigureBusGraph(missing,error),"unused bus removal failed");
    }

	void TestNoDeviceEngineAndMixers()
	{
		std::string error;
		TomCat::AudioEngine engine;
		Require(engine.Initialize(TomCat::CreateNullAudioDevice(), error),
			"AudioEngine rejected NullAudioDevice");
		Require(!engine.IsHardwareAvailable()
			&& std::string(engine.GetBackendName()) == "NullAudioDevice",
			"headless audio state is wrong");
		auto clip = TomCat::AudioClip::Decode(MakeWave(), error);
		TomCat::AudioVoiceSettings settings;
		const auto voice = engine.CreateVoice(clip, TomCat::AudioMixerGroup::Music,
			settings, error);
		Require(voice != 0 && engine.SetMixerVolume(TomCat::AudioMixerGroup::Master, 0.5f)
			&& engine.SetMixerVolume(TomCat::AudioMixerGroup::Music, 0.25f)
			&& engine.Play(voice), "headless mixer/voice startup failed");
        auto snapshot = engine.GetMixerSnapshot(); snapshot.Volumes[1] = .75f;
        Require(engine.ApplyMixerSnapshot(snapshot, 1), "mixer fade rejected");
        engine.Update(.5);
        Require(std::abs(engine.GetMixerVolume(TomCat::AudioMixerGroup::Music) - .5f) < .001f, "mixer fade midpoint wrong");
        engine.Update(.5);
        Require(std::abs(engine.GetMixerVolume(TomCat::AudioMixerGroup::Music) - .75f) < .001f, "mixer fade endpoint wrong");
        Require(engine.SetMixerMuted(TomCat::AudioMixerGroup::Music, true) && engine.GetMixerSnapshot().Muted[1], "mute failed");
        Require(engine.SetMixerSolo(TomCat::AudioMixerGroup::SFX, true) && engine.GetMixerSnapshot().Solo[2], "solo failed");
        Require(engine.SetDucking(TomCat::AudioMixerGroup::SFX, TomCat::AudioMixerGroup::Music, .2f), "ducking rejected");
        Require(!engine.SetDucking(TomCat::AudioMixerGroup::Music, TomCat::AudioMixerGroup::Music, .2f), "self ducking accepted");
        engine.ClearDucking();
		engine.Update(0.2);
		Require(engine.GetState(voice) == TomCat::AudioPlaybackState::Stopped,
			"non-looping Null engine voice did not finish");
	}

	void TestDefaultBackendColdStart()
	{
		std::string fallbackReason;
		auto device = TomCat::CreateDefaultAudioDevice(fallbackReason);
		Require(device != nullptr, "default audio factory returned no device");
		if (device->IsHardwareAvailable())
			Require((std::string(device->GetBackendName()) == "Windows XAudio2"
                || std::string(device->GetBackendName()) == "OpenAL Soft")
				&& fallbackReason.empty(), "hardware backend identity is wrong");
		else
			Require(std::string(device->GetBackendName()) == "NullAudioDevice"
				&& !fallbackReason.empty(), "no-device fallback did not explain itself");
		device->Shutdown();
	}

	void TestScenePrefabAndReferenceRoundTrip()
	{
		auto scene = TomCat::CreateRef<TomCat::Scene>();
		TomCat::Entity entity = scene->CreateEntity("AudioEntity");
		auto& source = entity.AddComponent<TomCat::AudioSource>();
		source.Clip = TomCat::AssetHandle(4242);
		source.Enabled = false; source.PlayOnStart = false; source.Loop = true;
		source.Volume = 0.75f; source.Pitch = 0.02f; source.MixerGroup = 1; source.Bus = 10;
		source.Streaming = true; source.SpatialBlend = 0.6f;
		source.MinDistance = 2.0f; source.MaxDistance = 40.0f;
		auto& listener = entity.AddComponent<TomCat::AudioListener>();
		listener.Enabled = true; listener.Primary = false;

		std::string document, error;
		if (!TomCat::SceneSerializer(scene).SerializeDocument(document, error)) throw std::runtime_error("Audio scene did not serialize: "+error);
		Require(document.find("AudioSource") != std::string::npos
			&& document.find("AudioListener") != std::string::npos,
			"Audio components are missing from scene document");
		auto decoded = TomCat::CreateRef<TomCat::Scene>();
		const std::vector<uint8_t> bytes(document.begin(), document.end());
		Require(TomCat::SceneSerializer(decoded).DeserializeDocument(bytes,
			"AudioRegression.tcscene", false), "Audio scene did not deserialize");
		TomCat::Entity loaded = decoded->FindEntityByUUID(entity.GetUUID());
		Require(loaded.HasComponent<TomCat::AudioSource>()
			&& loaded.HasComponent<TomCat::AudioListener>(),
			"Audio components did not round-trip");
		const auto& loadedSource = loaded.GetComponent<TomCat::AudioSource>();
		Require(static_cast<uint64_t>(loadedSource.Clip) == 4242
			&& loadedSource.Loop && loadedSource.MixerGroup == 1 && loadedSource.Bus == 10
			&& loadedSource.Streaming
			&& std::abs(loadedSource.Pitch - 0.02f) < 1.0e-6f
			&& std::abs(loadedSource.SpatialBlend - 0.6f) < 1.0e-6f
			&& loadedSource.MinDistance == 2.0f
			&& loadedSource.MaxDistance == 40.0f
			&& loadedSource.RuntimeVoice == 0,
			"AudioSource authoring/runtime fields round-tripped incorrectly");

		TomCat::PrefabArchive archive;
		Require(TomCat::PrefabArchiveCodec::CaptureSubtree(scene, entity, archive, error),
			"Audio prefab capture failed");
		std::string prefab;
		Require(TomCat::PrefabArchiveCodec::Encode(archive, prefab, error),
			"Audio prefab encode failed");
		TomCat::PrefabArchive decodedPrefab;
		Require(TomCat::PrefabArchiveCodec::Decode(
			std::vector<uint8_t>(prefab.begin(), prefab.end()),
			"AudioRegression.tcprefab", decodedPrefab, error),
			"Audio prefab decode failed");
		TomCat::Entity prefabEntity = decodedPrefab.TemplateScene->FindEntityByUUID(
			TomCat::UUID(decodedPrefab.RootLocalID));
		Require(prefabEntity.HasComponent<TomCat::AudioSource>()
			&& static_cast<uint64_t>(prefabEntity.GetComponent<TomCat::AudioSource>().Clip)
				== 4242 && prefabEntity.GetComponent<TomCat::AudioSource>().Bus == 10, "Audio prefab component did not round-trip");

		const YAML::Node root = YAML::Load(document);
		bool visited = false;
		Require(TomCat::AssetReferenceVisitor::VisitScene(root,
			[&](const TomCat::SerializedAssetReference& reference)
			{
				if (reference.Kind == TomCat::SerializedAssetReferenceKind::AudioSource)
				{
					visited = reference.ExpectedType == TomCat::AssetType::Audio
						&& static_cast<uint64_t>(reference.Handle) == 4242;
				}
				return true;
			}, error) && visited, "Cook traversal missed AudioSource.Clip");
	}

	void TestCapabilityTable()
	{
		TomCat::Scripting::NativeApiV2 envelope =
			TomCat::Scripting::BuildNativeApiV2();
		Require(envelope.V1.Size == sizeof(TomCat::Scripting::NativeApiV2),
			"NativeApiV2 envelope size is wrong");
		const std::string name(TomCat::Scripting::AudioCapabilityName);
		TomCat::Scripting::NativeAudioApiV1 audio{};
		uint32_t required = 0;
		const TomCat::Scripting::NativeUtf8View view{
			reinterpret_cast<const uint8_t*>(name.data()), name.size() };
		Require(envelope.QueryCapability(view, 1, &audio, sizeof(audio), &required) == 0
			&& required == sizeof(audio) && audio.Version == 1
			&& audio.Play && audio.SetVolume && audio.HasListener
			&& audio.SetMixerVolume, "TomCat.AudioApiV1 query/table failed");
		Require(envelope.QueryCapability(view, 2, &audio, sizeof(audio), &required)
			== static_cast<int32_t>(TomCat::Scripting::ScriptStatus::VersionMismatch),
			"audio capability version negotiation failed");
		const std::string spatialName(
			TomCat::Scripting::AudioSpatialCapabilityName);
		TomCat::Scripting::NativeAudioSpatialApiV1 spatial{};
		const TomCat::Scripting::NativeUtf8View spatialView{
			reinterpret_cast<const uint8_t*>(spatialName.data()), spatialName.size() };
		Require(envelope.QueryCapability(spatialView, 1, &spatial, sizeof(spatial),
			&required) == 0 && required == sizeof(spatial)
			&& spatial.Version == 1 && spatial.GetStreaming
			&& spatial.SetSpatialBlend && spatial.SetMaxDistance,
			"TomCat.AudioSpatialApiV1 query/table failed");
		const std::string oneShotName(
			TomCat::Scripting::AudioOneShotCapabilityName);
		TomCat::Scripting::NativeAudioOneShotApiV1 oneShot{};
		const TomCat::Scripting::NativeUtf8View oneShotView{
			reinterpret_cast<const uint8_t*>(oneShotName.data()), oneShotName.size() };
		Require(envelope.QueryCapability(oneShotView, 1, &oneShot, sizeof(oneShot),
			&required) == 0 && required == sizeof(oneShot)
			&& oneShot.Version == 1 && oneShot.PlayOneShot,
			"TomCat.AudioOneShotApiV1 query/table failed");
		Require(envelope.QueryCapability(oneShotView, 2, &oneShot, sizeof(oneShot),
			&required)
			== static_cast<int32_t>(TomCat::Scripting::ScriptStatus::VersionMismatch),
			"one-shot capability version negotiation failed");
	}

	void TestTransactionalAudioComponentMutation()
	{
		TomCat::AudioEngine& engine = TomCat::AudioEngine::Get();
		engine.Shutdown();
		struct EngineShutdown
		{
			TomCat::AudioEngine& Engine;
			~EngineShutdown() { Engine.Shutdown(); }
		} shutdown{ engine };

		std::string error;
		auto injected = std::make_unique<FailingAudioDevice>();
		FailingAudioDevice* device = injected.get();
		Require(engine.Initialize(std::move(injected), error),
			"transaction test could not initialize its audio device");
		auto clip = TomCat::AudioClip::Decode(MakeWave(1, 8000, 8000), error);
		Require(clip != nullptr, "transaction test audio clip did not decode");
		TomCat::AudioVoiceSettings settings;
		const TomCat::AudioVoiceHandle voice = engine.CreateVoice(clip,
			TomCat::AudioMixerGroup::SFX, settings, error);
		Require(voice != 0 && engine.Play(voice),
			"transaction test live voice did not start");

		auto scene = TomCat::CreateRef<TomCat::Scene>();
		TomCat::Entity entity = scene->CreateEntity("Transactional audio");
		auto& source = entity.AddComponent<TomCat::AudioSource>();
		source.Clip = TomCat::AssetHandle(7001);
		source.RuntimeClipHandle = source.Clip;
		source.RuntimeVoice = voice;
		source.RuntimeAutoPlayEvaluated = true;

		const TomCat::ComponentDescriptor* descriptor =
			TomCat::ComponentRegistry::Get().Find(
				TomCat::UUID(TomCat::ComponentIds::AudioSource));
		Require(descriptor && descriptor->Remove,
			"AudioSource descriptor is unavailable");
		auto findProperty = [&](uint64_t propertyId)
			-> const TomCat::PropertyDescriptor&
		{
			const auto found = std::find_if(descriptor->Properties.begin(),
				descriptor->Properties.end(),
				[propertyId](const TomCat::PropertyDescriptor& property)
				{
					return static_cast<uint64_t>(property.PropertyId) == propertyId;
				});
			Require(found != descriptor->Properties.end(),
				"AudioSource property is unavailable");
			return *found;
		};
		const auto& loopProperty = findProperty(
			TomCat::ComponentIds::AudioSourceProperties::Loop);
		const auto& volumeProperty = findProperty(
			TomCat::ComponentIds::AudioSourceProperties::Volume);
		const TomCat::PropertyValue loopEnabled = true;
		const TomCat::PropertyValue invalidVolume = -1.0f;

		TomCat::Ref<TomCat::Scene> staged;
		{
			TomCat::ComponentMutationPhaseScope validation(
				TomCat::ComponentMutationPhase::Validation);
			staged = TomCat::Scene::Copy(scene);
		}
		Require(staged != nullptr, "AudioSource validation snapshot failed");
		TomCat::Entity stagedEntity = staged->FindEntityByUUID(entity.GetUUID());
		Require(stagedEntity
			&& stagedEntity.GetComponent<TomCat::AudioSource>().RuntimeVoice == 0,
			"AudioSource validation snapshot retained a live voice");
		{
			TomCat::ComponentMutationPhaseScope validation(
				TomCat::ComponentMutationPhase::Validation);
			error.clear();
			Require(loopProperty.Set(stagedEntity, loopEnabled, error),
				"valid staged AudioSource property was rejected");
			error.clear();
			Require(!volumeProperty.Set(stagedEntity, invalidVolume, error),
				"invalid staged AudioSource property was accepted");
		}
		Require(!source.Loop && source.RuntimeVoice == voice
			&& engine.HasVoice(voice)
			&& engine.GetState(voice) == TomCat::AudioPlaybackState::Playing
			&& device->GetSettingCallCount() == 0
			&& device->GetDestroyVoiceCallCount() == 0,
			"aborted AudioSource property validation changed live ECS or voice state");

		TomCat::Ref<TomCat::Scene> stagedRemoval;
		{
			TomCat::ComponentMutationPhaseScope validation(
				TomCat::ComponentMutationPhase::Validation);
			stagedRemoval = TomCat::Scene::Copy(scene);
			Require(stagedRemoval != nullptr,
				"AudioSource removal validation snapshot failed");
			TomCat::Entity stagedRemovalEntity =
				stagedRemoval->FindEntityByUUID(entity.GetUUID());
			error.clear();
			Require(descriptor->Remove(stagedRemovalEntity, error),
				"staged AudioSource removal failed");
		}
		Require(entity.HasComponent<TomCat::AudioSource>()
			&& source.RuntimeVoice == voice && engine.HasVoice(voice)
			&& engine.GetState(voice) == TomCat::AudioPlaybackState::Playing
			&& device->GetDestroyVoiceCallCount() == 0,
			"aborted AudioSource removal changed live ECS or voice state");

		device->RejectSettingChanges(true);
		error.clear();
		Require(loopProperty.Set(entity, loopEnabled, error) && source.Loop
			&& device->GetSettingCallCount() == 0,
			"AudioSource live replay consulted the audio backend");
		TomCat::AudioSceneRuntime::Update(*scene, 0.0);
		Require(device->GetSettingCallCount() > 0 && engine.HasVoice(voice)
			&& engine.GetState(voice) == TomCat::AudioPlaybackState::Playing,
			"post-commit AudioSource reconciliation did not report/retry backend settings");

		const size_t destroysBeforeRemove = device->GetDestroyVoiceCallCount();
		error.clear();
		Require(descriptor->Remove(entity, error)
			&& !entity.HasComponent<TomCat::AudioSource>()
			&& engine.HasVoice(voice)
			&& engine.GetState(voice) == TomCat::AudioPlaybackState::Playing
			&& device->GetDestroyVoiceCallCount() == destroysBeforeRemove,
			"AudioSource removal destroyed its voice during ECS replay");
		TomCat::AudioSceneRuntime::Update(*scene, 0.0);
		Require(!engine.HasVoice(voice)
			&& device->GetDestroyVoiceCallCount() == destroysBeforeRemove + 1,
			"AudioSource deferred voice destroy was not reconciled after commit");
	}

	class TemporaryProject final
	{
	public:
		TemporaryProject()
		{
			Root = std::filesystem::temp_directory_path()
				/ ("tomcat_oneshot_" +
					std::to_string(static_cast<uint64_t>(TomCat::UUID())));
			Assets = Root / "Assets";
			Library = Root / "Library";
			std::filesystem::create_directories(Assets);
		}

		~TemporaryProject()
		{
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}

		std::filesystem::path Root;
		std::filesystem::path Assets;
		std::filesystem::path Library;
	};

	void TestOneShotVoiceLifecycle()
	{
		TemporaryProject project;
		TomCat::AssetManager& assets = TomCat::AssetManager::Get();
		assets.Shutdown();
		Require(assets.Initialize(project.Assets, project.Library),
			"one-shot test could not initialize the asset manager");
		struct AssetsShutdown
		{
			~AssetsShutdown() { TomCat::AssetManager::Get().Shutdown(); }
		} assetsShutdown;

		const std::vector<uint8_t> wave = MakeWave(1, 8000, 800);
		const std::filesystem::path wavePath = project.Assets / "oneshot.wav";
		{
			std::ofstream file(wavePath, std::ios::binary);
			file.write(reinterpret_cast<const char*>(wave.data()),
				static_cast<std::streamsize>(wave.size()));
		}
		const TomCat::AssetHandle clip = assets.ImportAsset(wavePath);
		Require(static_cast<uint64_t>(clip) != 0,
			"one-shot fixture WAV did not import");

		TomCat::AudioEngine& engine = TomCat::AudioEngine::Get();
		engine.Shutdown();
		struct EngineShutdown
		{
			~EngineShutdown() { TomCat::AudioEngine::Get().Shutdown(); }
		} engineShutdown;
		std::string error;
		Require(engine.Initialize(TomCat::CreateNullAudioDevice(), error),
			"one-shot test could not initialize the audio engine");

		TomCat::Scene scene;
		TomCat::Entity entity = scene.CreateEntity("OneShotSource");
		auto& source = entity.AddComponent<TomCat::AudioSource>();
		source.Clip = clip;

		std::string playError = "untouched";
		Require(!TomCat::AudioSceneRuntime::PlayOneShot(entity, TomCat::AssetHandle(0),
				1.0f, &playError) && !playError.empty(),
			"zero clip handle must be rejected");
		Require(!TomCat::AudioSceneRuntime::PlayOneShot(scene.CreateEntity("NoSource"),
				clip, 1.0f, &playError),
			"one-shot on an entity without AudioSource must be rejected");
		source.Enabled = false;
		Require(!TomCat::AudioSceneRuntime::PlayOneShot(entity, clip, 1.0f,
				&playError),
			"one-shot on a disabled AudioSource must be rejected");
		source.Enabled = true;
		Require(engine.GetOneShotVoiceCount() == 0,
			"rejected one-shots must not allocate voices");

		Require(TomCat::AudioSceneRuntime::PlayOneShot(entity, clip, 1.0f,
				&playError) && playError.empty(),
			"one-shot did not start on a valid AudioSource");
		Require(TomCat::AudioSceneRuntime::PlayOneShot(entity, clip, 0.5f,
				&playError),
			"overlapping one-shot did not start a second voice");
		Require(engine.GetOneShotVoiceCount() == 2,
			"one-shots must not disturb the source's own voice or each other");
		Require(source.RuntimeVoice == 0,
			"one-shots must not claim the AudioSource runtime voice");

		const auto preparationDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (engine.GetOneShotVoiceCount() != 0 && std::chrono::steady_clock::now() < preparationDeadline) {
			engine.Update(0.5); std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		Require(engine.GetOneShotVoiceCount() == 0,
			"finished one-shots were not reaped by Update");

		TomCat::AudioVoiceSettings looping;
		looping.Loop = true;
		TomCat::AudioSpatialSettings spatial;
		Require(engine.CreateOneShotVoice(clip, TomCat::AudioMixerGroup::SFX,
				looping, spatial, UINT32_MAX, error) != 0,
			"engine-level one-shot creation failed");
		Require(engine.GetOneShotVoiceCount() == 1,
			"engine-level one-shot was not tracked");
		engine.Update(0.5);
		Require(engine.GetOneShotVoiceCount() == 0,
			"loop-setting on a one-shot must not keep the voice alive");
	}

	void TestInactiveHierarchyStopsAudio()
	{
		TomCat::Scene scene;
		TomCat::Entity parent = scene.CreateEntity("Disabled audio parent");
		TomCat::Entity child = scene.CreateEntity("Audio child");
		Require(scene.SetParent(child, parent),
			"could not create audio hierarchy fixture");
		auto& source = child.AddComponent<TomCat::AudioSource>();
		source.Clip = TomCat::AssetHandle(777);
		source.RuntimeClipHandle = source.Clip;
		source.RuntimeVoice = 123;
		source.RuntimeAutoPlayEvaluated = true;
		parent.GetComponent<TomCat::Tag>().ActiveSelf = false;
		Require(!scene.IsActiveInHierarchy(child),
			"disabled parent did not deactivate child");
		TomCat::AudioSceneRuntime::Update(scene, 0.0);
		Require(source.RuntimeVoice == 0
			&& static_cast<uint64_t>(source.RuntimeClipHandle) == 0
			&& !source.RuntimeAutoPlayEvaluated,
			"inactive hierarchy did not stop and reset AudioSource");
	}

	void TestWaveFootprintProbe()
	{
		std::string error;
		const std::vector<uint8_t> wave = MakeWave(2, 48000, 100);
		TomCat::AudioWaveProbe probe;
		Require(TomCat::ProbeWaveBytes(wave, probe, error) && error.empty(),
			"WAV byte probe failed on a canonical wave");
		Require(probe.Format.Channels == 2 && probe.Format.SampleRate == 48000
			&& probe.Format.BitsPerSample == 16 && probe.FrameCount == 100
			&& probe.DecodedByteCount == 100 * 4,
			"WAV byte probe reported the wrong format or decoded footprint");
		const std::vector<uint8_t> ogg{ 'O','g','g','S', 0, 0, 0, 0,
			0, 0, 0, 0 };
		Require(!TomCat::ProbeWaveBytes(ogg, probe, error),
			"probe accepted an OGG payload that can never stream");
		const std::vector<uint8_t> truncated(wave.begin(), wave.begin() + 10);
		Require(!TomCat::ProbeWaveBytes(truncated, probe, error),
			"probe accepted a truncated wave");

		const std::vector<uint8_t> packagePrefix(37, 0x5A);
		const std::filesystem::path path = std::filesystem::temp_directory_path()
			/ ("TomCatAudioRegression-probe-" + std::to_string(
				std::chrono::steady_clock::now().time_since_epoch().count())
				+ ".wav");
		struct Cleanup
		{
			std::filesystem::path Path;
			~Cleanup() { std::error_code ignored; std::filesystem::remove(Path, ignored); }
		} cleanup{ path };
		{
			std::ofstream output(path, std::ios::binary | std::ios::trunc);
			output.write(reinterpret_cast<const char*>(packagePrefix.data()),
				static_cast<std::streamsize>(packagePrefix.size()));
			output.write(reinterpret_cast<const char*>(wave.data()),
				static_cast<std::streamsize>(wave.size()));
			Require(static_cast<bool>(output), "probe fixture could not be written");
		}
		Require(TomCat::ProbeWaveFileRange(path, packagePrefix.size(),
			wave.size(), probe, error) && error.empty(),
			"file-range probe failed on a prefixed wave");
		Require(probe.Format.Channels == 2 && probe.FrameCount == 100
			&& probe.DecodedByteCount == 100 * 4,
			"file-range probe reported the wrong footprint");
		Require(!TomCat::ProbeWaveFileRange(path, packagePrefix.size(),
			wave.size() + 1, probe, error),
			"probe accepted a file range beyond the file size");
	}

	void TestAutoStreamingPolicy()
	{
		Require(TomCat::AudioEngine::AutoStreamingDecodedByteThreshold
			== 16ULL * 1024 * 1024,
			"auto-streaming threshold drifted from the documented 16 MiB");

		TemporaryProject project;
		TomCat::AssetManager& assets = TomCat::AssetManager::Get();
		assets.Shutdown();
		Require(assets.Initialize(project.Assets, project.Library),
			"auto-streaming test could not initialize the asset manager");
		struct AssetsShutdown
		{
			~AssetsShutdown() { TomCat::AssetManager::Get().Shutdown(); }
		} assetsShutdown;

		// One frame past 16 MiB of stereo 44.1 kHz PCM16, plus a small clip.
		const uint32_t bigFrames = 4194304 + 4;
		const std::vector<uint8_t> bigWave = MakeWave(2, 44100, bigFrames);
		const std::filesystem::path bigPath = project.Assets / "long-bgm.wav";
		{
			std::ofstream file(bigPath, std::ios::binary);
			file.write(reinterpret_cast<const char*>(bigWave.data()),
				static_cast<std::streamsize>(bigWave.size()));
			Require(static_cast<bool>(file), "long BGM fixture could not be written");
		}
		const std::vector<uint8_t> smallWave = MakeWave(1, 8000, 800);
		const std::filesystem::path smallPath = project.Assets / "tick.wav";
		{
			std::ofstream file(smallPath, std::ios::binary);
			file.write(reinterpret_cast<const char*>(smallWave.data()),
				static_cast<std::streamsize>(smallWave.size()));
			Require(static_cast<bool>(file), "small clip fixture could not be written");
		}
		const TomCat::AssetHandle big = assets.ImportAsset(bigPath);
		const TomCat::AssetHandle small = assets.ImportAsset(smallPath);
		Require(static_cast<uint64_t>(big) != 0
			&& static_cast<uint64_t>(small) != 0,
			"auto-streaming fixtures did not import");

		TomCat::AudioEngine& engine = TomCat::AudioEngine::Get();
		engine.Shutdown();
		struct EngineShutdown
		{
			~EngineShutdown() { TomCat::AudioEngine::Get().Shutdown(); }
		} engineShutdown;
		std::string error;
		Require(engine.Initialize(TomCat::CreateNullAudioDevice(), error),
			"auto-streaming test could not initialize the audio engine");

		Require(engine.ShouldAutoStream(big) && !engine.ShouldAutoStream(small),
			"auto-stream decision did not follow the decoded footprint");
		const auto warmRange = assets.GetDatabase().LoadAudioArtifactRange(big);
		Require(warmRange.Succeeded() && warmRange.FromCache && warmRange.Bytes.empty()
			&& !warmRange.Path.empty(), "warm audio range materialized the full artifact");
		{
			std::fstream corrupt(warmRange.Path, std::ios::in | std::ios::out | std::ios::binary);
			corrupt.seekp(static_cast<std::streamoff>(warmRange.Offset + 44));
			corrupt.put('\x7f');
		}
		const auto repairedRange = assets.GetDatabase().LoadAudioArtifactRange(big);
		Require(repairedRange.Succeeded() && !repairedRange.FromCache,
			"range-only audio path accepted a corrupt payload");

		TomCat::AudioVoiceSettings settings;
		// The streaming decision already imported the artifact once; the first
		// streamed play reuses that preparation instead of loading it again.
		const uint64_t hashesBeforePlay =
			assets.GetDatabase().GetLoadSourceContentHashCount();
		const TomCat::AudioVoiceHandle streamed = engine.CreateVoice(big,
			TomCat::AudioMixerGroup::Music, settings, error);
		Require(assets.GetDatabase().GetLoadSourceContentHashCount() == hashesBeforePlay,
			"first auto-streamed play loaded the audio artifact a second time");
		Require(streamed != 0 && error.empty() && engine.IsVoiceStreaming(streamed),
			"large clip did not play through the streaming path automatically");
		const TomCat::AudioVoiceHandle resident = engine.CreateVoice(small,
			TomCat::AudioMixerGroup::SFX, settings, error);
		Require(resident != 0 && !engine.IsVoiceStreaming(resident),
			"small clip must keep the resident decode path");

		// Scene reconciliation must not rebuild an auto-streamed voice per frame.
		TomCat::Scene scene;
		TomCat::Entity entity = scene.CreateEntity("Bgm");
		auto& source = entity.AddComponent<TomCat::AudioSource>();
		source.Clip = big;
		Require(TomCat::AudioSceneRuntime::Play(entity, &error) && error.empty(),
			"scene audio did not start on a large clip");
		Require(source.RuntimeVoice != 0 && source.RuntimeStreaming
			&& !source.Streaming,
			"scene audio did not record the auto-streamed voice");
		const uint64_t streamedSceneVoice = source.RuntimeVoice;
		TomCat::AudioSceneRuntime::Update(scene, 1.0 / 60.0);
		TomCat::AudioSceneRuntime::Update(scene, 1.0 / 60.0);
		Require(source.RuntimeVoice == streamedSceneVoice,
			"auto-streamed scene voice was rebuilt by per-frame reconciliation");

		// A resident clip takes precedence once decoded.
		engine.ReleaseAllClips();
		const auto hashesBeforeDeferred = assets.GetDatabase().GetLoadSourceContentHashCount();
		const auto deferred = engine.CreateDeferredVoice(big, false, TomCat::AudioMixerGroup::Music, settings, error);
		Require(deferred && engine.IsVoicePreparing(deferred)
			&& assets.GetDatabase().GetLoadSourceContentHashCount() == hashesBeforeDeferred,
			"deferred voice performed source I/O during creation");
		Require(engine.Play(deferred) && engine.Pause(deferred) && engine.SetVolume(deferred, 0.25f),
			"pending voice did not retain playback/settings commands");
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
		while (engine.IsVoicePreparing(deferred) && std::chrono::steady_clock::now() < deadline) {
			engine.Update(0); std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		Require(!engine.IsVoicePreparing(deferred) && engine.IsVoiceStreaming(deferred)
			&& engine.GetState(deferred) == TomCat::AudioPlaybackState::Paused
			&& engine.GetVoiceVolume(deferred) == 0.25f, "prepared voice lost paused state or volume");
		engine.DestroyVoice(deferred);
		engine.ReleaseClip(small);
		const auto cancelled = engine.CreateDeferredVoice(small, false, TomCat::AudioMixerGroup::SFX, settings, error);
		Require(cancelled && engine.Play(cancelled), "cancel fixture did not create pending voice");
		engine.Update(0);
		engine.ReleaseClip(small);
		engine.Update(0);
		Require(engine.GetState(cancelled) == TomCat::AudioPlaybackState::Stopped,
			"invalidated pending clip was published");
		engine.DestroyVoice(cancelled);
		engine.ReleaseAllClips();
		const TomCat::Ref<TomCat::AudioClip> preloaded = engine.LoadClip(big,
			error);
		Require(preloaded && error.empty(),
			"pre-decoding the large clip failed");
		const TomCat::AudioVoiceHandle residentBig = engine.CreateVoice(big,
			TomCat::AudioMixerGroup::Music, settings, error);
		Require(residentBig != 0 && !engine.IsVoiceStreaming(residentBig),
			"resident clip must take precedence over the auto-stream decision");

		// Backends without streaming (Web) fall back to a decoded clip.
		engine.ReleaseAllClips();
		engine.Shutdown();
		Require(engine.Initialize(std::make_unique<RejectingStreamingDevice>(),
			error),
			"rejecting device test could not initialize the audio engine");
		const TomCat::AudioVoiceHandle fallback = engine.CreateVoice(big,
			TomCat::AudioMixerGroup::Music, settings, error);
		Require(fallback != 0 && !engine.IsVoiceStreaming(fallback),
			"backend without streaming must fall back to a decoded clip");

		engine.ReleaseAllClips();
		TomCat::Scene fallbackScene;
		TomCat::Entity bgm = fallbackScene.CreateEntity("Resident BGM");
		auto& bgmSource = bgm.AddComponent<TomCat::AudioSource>();
		bgmSource.Clip = big;
		Require(TomCat::AudioSceneRuntime::Play(bgm, &error),
			"scene playback must fall back when automatic streaming is unavailable");
		const auto residentVoice = bgmSource.RuntimeVoice;
		Require(residentVoice != 0 && !bgmSource.RuntimeStreaming,
			"scene must record the resident playback mode");
		TomCat::AudioSceneRuntime::Update(fallbackScene, 1.0 / 60.0);
		const auto fallbackDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
		while (engine.IsVoicePreparing(residentVoice) && std::chrono::steady_clock::now() < fallbackDeadline) {
			TomCat::AudioSceneRuntime::Update(fallbackScene, 0);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		Require(!engine.IsVoicePreparing(residentVoice) && !engine.IsVoiceStreaming(residentVoice)
			&& engine.GetState(residentVoice) == TomCat::AudioPlaybackState::Playing,
			"deferred playback failed to decode on a non-streaming backend");
		Require(bgmSource.RuntimeVoice == residentVoice,
			"reconciliation must preserve the resident fallback voice");
	}

	void TestStreamingCapabilityQuery()
	{
		std::string error;
		// The null backend streams, so the capability query answers true.
		{
			auto nullDevice = TomCat::CreateNullAudioDevice();
			Require(nullDevice && nullDevice->SupportsStreaming(),
				"the null audio backend must report streaming support");
		}

		TomCat::AudioEngine engine;
		Require(engine.Initialize(std::make_unique<RejectingStreamingDevice>(), error),
			"the non-streaming test device could not initialize the audio engine");
		Require(!engine.SupportsStreaming(),
			"the engine did not expose the missing streaming capability");
		Require(std::string(engine.GetBackendName()) == "RejectingStreamingDevice",
			"the engine did not report the active backend");

		// A streaming voice is refused with a clear error and a visible warning
		// instead of failing silently inside the backend.
		LogCapture().Clear();
		auto source = TomCat::AudioStreamSource::Open(MakeWave(), error);
		Require(source && error.empty(), "the streaming fixture could not be opened");
		TomCat::AudioVoiceSettings settings;
		const TomCat::AudioVoiceHandle voice = engine.CreateStreamingVoice(source,
			TomCat::AudioMixerGroup::Music, settings, error);
		Require(voice == 0 && error.find("streaming") != std::string::npos,
			"the engine created a streaming voice on a backend without streaming");
		Require(LogCapture().Contains("does not support streaming playback"),
			"the missing streaming capability was not reported in the core log");
		engine.Shutdown();

		// A streaming backend keeps the capability query and the voice path.
		Require(engine.Initialize(TomCat::CreateNullAudioDevice(), error),
			"the null audio backend could not initialize the audio engine");
		Require(engine.SupportsStreaming(),
			"the engine did not expose the streaming capability of the null backend");
		const TomCat::AudioVoiceHandle streamed = engine.CreateStreamingVoice(source,
			TomCat::AudioMixerGroup::Music, settings, error);
		Require(streamed != 0 && engine.IsVoiceStreaming(streamed),
			"a streaming backend did not create a streaming voice");
		engine.Shutdown();
	}

	void TestSoundGraphCompileDeterminismPolyphonyAndMontageNotify()
	{
		using namespace TomCat;
		const AssetHandle stoneA(0x1001ULL), stoneB(0x1002ULL), woodA(0x1003ULL), woodB(0x1004ULL);
		auto graph = SoundGraphAsset::CreateFootstepTemplate(stoneA, stoneB, woodA, woodB);
		graph.MaxPolyphony = 2;

		// 1. Valid compilation & YAML round-trip.
		std::string yaml, err;
		Require(graph.Encode(yaml, err), ("SoundGraphAsset::Encode failed: " + err).c_str());
		SoundGraphAsset decoded;
		Require(SoundGraphAsset::Decode(yaml, decoded, err), ("SoundGraphAsset::Decode failed: " + err).c_str());
		SoundGraphProgram prog;
		Require(prog.Compile(decoded, err), ("SoundGraphProgram::Compile failed: " + err).c_str());

		// 2. Reject invalid graphs: cycle, invalid bus, missing required clip.
		{
			SoundGraphAsset cyclic = graph;
			cyclic.Edges.push_back({ 99, 9, "Out", 2, "In", SoundGraphWireKind::ClipRef });
			SoundGraphProgram bad;
			Require(!bad.Compile(cyclic, err), "SoundGraphProgram must reject cyclic graphs");
		}
		{
			SoundGraphAsset badBus = graph;
			badBus.Nodes.back().BusId = 9999;
			SoundGraphProgram bad;
			Require(!bad.Compile(badBus, err), "SoundGraphProgram must reject invalid BusId");
		}
		{
			SoundGraphAsset missingClip = graph;
			missingClip.Nodes[4].ClipHandle = AssetHandle(0);
			SoundGraphProgram bad;
			Require(!bad.Compile(missingClip, err), "SoundGraphProgram must reject reachable Clip node with empty handle");
		}

		// 3. Deterministic same-seed parity (Editor preview == Player runtime command sequence).
		std::vector<SoundGraphPlayCommand> seqEditor, seqPlayer;
		for (uint64_t seq = 1; seq <= 8; ++seq)
		{
			SoundGraphEvalContext ctx;
			ctx.Seed = 4242;
			ctx.Sequence = seq;
			ctx.StringParams["surface"] = (seq % 2 == 0) ? "wood" : "stone";
			ctx.FloatParams["speed"] = 1.0f + float(seq) * 0.5f;
			ctx.WorldPosition = { 2.0f, 0.0f, -3.0f };
			SoundGraphTrace trA, trB;
			seqEditor.push_back(prog.Evaluate(ctx, &trA));
			seqPlayer.push_back(prog.Evaluate(ctx, &trB));
			Require(seqEditor.back().Accepted && seqEditor.back() == seqPlayer.back(),
				"Same-seed SoundGraph evaluation must be bit-identical across preview and runtime");
			if (seq % 2 == 1)
				Require(seqEditor.back().ClipHandle == stoneA || seqEditor.back().ClipHandle == stoneB,
					"Stone surface must select a stone clip");
			else
				Require(seqEditor.back().ClipHandle == woodA || seqEditor.back().ClipHandle == woodB,
					"Wood surface must select a wood clip");
		}

		// 4. Montage notify -> SoundGraphRuntime::DispatchMontageNotify + polyphony limit + StopAllVoices cleanup.
		auto& engine = AudioEngine::Get();
		engine.Shutdown();
		Require(engine.Initialize(CreateNullAudioDevice(), err), ("AudioEngine NullAudioDevice init failed: " + err).c_str());
		// Use a real tiny WAV asset in a temporary project so CreateOneShotVoice creates active voices!
		const auto root = std::filesystem::temp_directory_path() / ("tomcat_sg_audio_" + std::to_string(uint64_t(UUID())));
		struct Cleanup { std::filesystem::path d; ~Cleanup() { std::error_code ec; std::filesystem::remove_all(d, ec); } } cleanup{ root };
		std::filesystem::create_directories(root / "Assets");
		std::vector<uint8_t> wav(44 + 44100 * 2, 0); // 1 second silent mono PCM16 WAV
		std::memcpy(wav.data(), "RIFF", 4);
		uint32_t riffSize = 36 + 44100 * 2; std::memcpy(wav.data() + 4, &riffSize, 4);
		std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
		uint32_t fmtSize = 16; std::memcpy(wav.data() + 16, &fmtSize, 4);
		uint16_t pcm = 1, ch = 1, align = 2, bps = 16;
		uint32_t sr = 44100, br = 88200, dataSz = 44100 * 2;
		std::memcpy(wav.data() + 20, &pcm, 2); std::memcpy(wav.data() + 22, &ch, 2);
		std::memcpy(wav.data() + 24, &sr, 4); std::memcpy(wav.data() + 28, &br, 4);
		std::memcpy(wav.data() + 32, &align, 2); std::memcpy(wav.data() + 34, &bps, 2);
		std::memcpy(wav.data() + 36, "data", 4); std::memcpy(wav.data() + 40, &dataSz, 4);
		std::ofstream(root / "Assets/step.wav", std::ios::binary).write(reinterpret_cast<const char*>(wav.data()), wav.size());

		auto& assets = AssetManager::Get();
		assets.Shutdown();
		Require(assets.Initialize(root / "Assets", root / "Library"), "AssetManager init failed");
		const auto realClip = assets.ImportAsset("step.wav");
		auto liveGraph = SoundGraphAsset::CreateFootstepTemplate(realClip, realClip, realClip, realClip);
		liveGraph.MaxPolyphony = 2;
		SoundGraphProgram liveProg;
		Require(liveProg.Compile(liveGraph, err, &engine.GetBusGraph()), ("Live SoundGraph compile failed: " + err).c_str());

		const AssetHandle graphId(0x9001ULL);
		auto& sgRuntime = SoundGraphRuntime::Get();
		sgRuntime.StopAllVoices();
		SoundGraphPlayCommand c1, c2, c3;
		const auto v1 = sgRuntime.DispatchMontageNotify(graphId, liveProg, "Footstep", "stone", 3.0f, { 0, 0, 0 }, 77, &c1);
		const auto v2 = sgRuntime.DispatchMontageNotify(graphId, liveProg, "Sound:Footstep", "wood", 4.0f, { 1, 0, 0 }, 77, &c2);
		const auto v3 = sgRuntime.DispatchMontageNotify(graphId, liveProg, "Footstep", "stone", 5.0f, { 0, 0, 0 }, 77, &c3);
		Require(v1 != 0 && v2 != 0 && c1.Accepted && c2.Accepted, "First two Montage notifies must play voices");
		Require(v3 == 0 && !c3.Accepted && c3.RejectReason.find("Polyphony") != std::string::npos,
			"Third concurrent voice must be rejected by MaxPolyphony=2");
		Require(sgRuntime.GetActiveVoiceCount(graphId) == 2, "Active voice count must be 2");

		sgRuntime.StopAllVoices();
		Require(sgRuntime.GetActiveVoiceCount() == 0, "StopAllVoices must leave zero lingering voices");
		assets.Shutdown();
		engine.Shutdown();
	}

}

int main()
{
	try
	{
		TomCat::Log::Init();
		// Install the log capture before any worker thread exists.
		LogCapture();
		TestWaveDecode();
		TestVorbisFixture();
		TestMp3Fixture();
        TestNullDeviceStateMachine();
		TestBoundedPcmWaveStreaming();
		TestSpatializationMath();
		TestDeviceLossRecovery();
		TestAudioBusGraph();
        TestNoDeviceEngineAndMixers();
		TestDefaultBackendColdStart();
		TestScenePrefabAndReferenceRoundTrip();
		TestCapabilityTable();
		TestTransactionalAudioComponentMutation();
		TestInactiveHierarchyStopsAudio();
		TestOneShotVoiceLifecycle();
		TestWaveFootprintProbe();
		TestAutoStreamingPolicy();
		TestStreamingCapabilityQuery();
		TestSoundGraphCompileDeterminismPolyphonyAndMontageNotify();
		std::cout << "AudioRegression: PASS\n";
		return 0;
	}
	catch (const std::exception& error)
	{
		std::cerr << "AudioRegression: FAIL: " << error.what() << '\n';
		return 1;
	}
}
