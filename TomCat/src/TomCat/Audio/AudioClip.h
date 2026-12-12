#pragma once

#include "TomCat/Core/Base.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace TomCat {

	enum class AudioDecodeStatus : uint8_t
	{
		Success = 0,
		EmptyData,
		UnsupportedContainer,
		MalformedData,
		UnsupportedEncoding,
		LimitExceeded
	};

	// Immutable, interleaved PCM data ready for a platform audio voice. WAV is
	// decoded directly; OGG/Vorbis uses the vendored, bounded stb decoder.
	class AudioClip final
	{
	public:
		static Ref<AudioClip> Decode(std::span<const uint8_t> bytes,
			std::string& error, AudioDecodeStatus* status = nullptr,
			std::string_view sourceName = {});

		uint16_t GetChannels() const { return m_Channels; }
		uint32_t GetSampleRate() const { return m_SampleRate; }
		uint16_t GetBitsPerSample() const { return m_BitsPerSample; }
		uint16_t GetBlockAlign() const { return m_BlockAlign; }
		uint32_t GetAverageBytesPerSecond() const { return m_AverageBytesPerSecond; }
		bool IsFloatingPoint() const { return m_FloatingPoint; }
		uint64_t GetFrameCount() const
		{
			return m_BlockAlign == 0 ? 0 : m_PcmBytes.size() / m_BlockAlign;
		}
		double GetDurationSeconds() const
		{
			return m_SampleRate == 0 ? 0.0
				: static_cast<double>(GetFrameCount()) / m_SampleRate;
		}
		const std::vector<uint8_t>& GetPcmBytes() const { return m_PcmBytes; }

		// Timeline seek for resident clips. Return a frame-aligned suffix.
		Ref<AudioClip> FromFrame(uint64_t frame) const
		{
			if (frame>=GetFrameCount()) return {};
			auto clip=CreateRef<AudioClip>();
			clip->m_Channels=m_Channels;
			clip->m_SampleRate=m_SampleRate;
			clip->m_BitsPerSample=m_BitsPerSample;
			clip->m_BlockAlign=m_BlockAlign;
			clip->m_AverageBytesPerSecond=m_AverageBytesPerSecond;
			clip->m_FloatingPoint=m_FloatingPoint;
			clip->m_PcmBytes.assign(m_PcmBytes.begin()+frame*m_BlockAlign,m_PcmBytes.end());
			return clip;
		}

	private:
		uint16_t m_Channels = 0;
		uint32_t m_SampleRate = 0;
		uint16_t m_BitsPerSample = 0;
		uint16_t m_BlockAlign = 0;
		uint32_t m_AverageBytesPerSecond = 0;
		bool m_FloatingPoint = false;
		std::vector<uint8_t> m_PcmBytes;
	};

}
