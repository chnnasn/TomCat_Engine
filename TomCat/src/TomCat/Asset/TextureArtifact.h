#pragma once

#include "Asset.h"
#include "TomCat/Renderer/TextureSampling.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace TomCat {

	enum class TextureArtifactFormat : uint32_t
	{
		RGBA8 = 1,
		BC3 = 2,
        BC1 = 3,
        BC5 = 4,
        ASTC4x4 = 5,
        ETC2RGBA8 = 6,
        RGBA32F = 7 // Linear HDR radiance, little-endian IEEE 754 floats.
	};

	struct TextureArtifactMip
	{
		uint32_t Width = 0;
		uint32_t Height = 0;
		std::span<const uint8_t> Bytes;
	};

	struct TextureArtifactView
	{
		uint16_t Version = 1;
		uint32_t Width = 0;
		uint32_t Height = 0;
		bool SRGB = true;
		TextureArtifactFormat Format = TextureArtifactFormat::RGBA8;
		TextureSampling Sampling;
		std::vector<TextureArtifactMip> Mips;
	};

	[[nodiscard]] bool IsTextureArtifact(std::span<const uint8_t> bytes);
	[[nodiscard]] bool ParseTextureArtifact(std::span<const uint8_t> bytes,
		TextureArtifactView& artifact, std::string& error);
	// Performs decoder header inspection without allocating the pixel surface and
	// returns a conservative peak reservation for decode, mip generation and the
	// final artifact. The same dimension limits are enforced by the builder.
	[[nodiscard]] bool EstimateTextureBuildMemory(
		std::span<const uint8_t> encodedSource, uint64_t& reservationBytes,
		std::string& error, uint32_t* width = nullptr, uint32_t* height = nullptr,
		TextureArtifactFormat format = TextureArtifactFormat::ASTC4x4);
	[[nodiscard]] bool EstimateTextureBuildMemory(
		const std::filesystem::path& sourcePath, uint64_t& reservationBytes,
		std::string& error, uint32_t* width = nullptr, uint32_t* height = nullptr,
		TextureArtifactFormat format = TextureArtifactFormat::ASTC4x4);
	[[nodiscard]] bool BuildTextureArtifact(std::span<const uint8_t> encodedSource,
		const AssetImportSettings& settings, std::string_view platform,
		std::vector<uint8_t>& artifact, std::string& error,
		uint32_t* decodedWidth = nullptr, uint32_t* decodedHeight = nullptr);
	[[nodiscard]] bool DecompressTextureMip(const TextureArtifactMip& mip,
		TextureArtifactFormat format, std::vector<uint8_t>& rgba,
		std::string& error);
	[[nodiscard]] const char* TextureArtifactFormatName(TextureArtifactFormat format) noexcept;
	[[nodiscard]] uint64_t ComputeTextureMipBytes(uint32_t width, uint32_t height,
		TextureArtifactFormat format) noexcept;
	// Computes exact payload byte count across mipCount levels (or full chain down to 1x1 if mipCount == 0).
	[[nodiscard]] uint64_t ComputeTextureMipChainBytes(uint32_t width, uint32_t height,
		TextureArtifactFormat format, uint32_t mipCount = 0,
		std::vector<uint64_t>* perMipBytes = nullptr);

}
