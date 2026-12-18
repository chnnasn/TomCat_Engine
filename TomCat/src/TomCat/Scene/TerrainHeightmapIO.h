#pragma once

#include "TomCat/Scene/TerrainSurfaceV2.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace TomCat {

	enum class TerrainHeightmapChannel : uint8_t
	{
		Luminance = 0,
		Red = 1,
		Green = 2,
		Blue = 3
	};

	enum class TerrainHeightmapScope : uint8_t
	{
		WholeTerrain = 0,
		CurrentTile = 1,
		RectSelection = 2
	};

	enum class TerrainHeightmapFitMode : uint8_t
	{
		ResampleFit = 0,
		CenterCrop = 1
	};

	struct TerrainHeightmapDecodeOptions
	{
		uint32_t RawWidth = 0;
		uint32_t RawHeight = 0;
		bool RawBigEndian = false;
		TerrainHeightmapChannel Channel = TerrainHeightmapChannel::Luminance;
	};

	struct TerrainHeightmapImage
	{
		uint32_t Width = 0;
		uint32_t Height = 0;
		uint32_t SourceBitDepth = 16;
		uint32_t SourceChannels = 1;
		bool IsRaw = false;
		uint16_t MinValue = 0;
		uint16_t MaxValue = 0;
		uint64_t SourceHash = 0;
		// Linear 16-bit samples in [0..65535], row-major top-left = (minX, minZ).
		std::vector<uint16_t> Samples;

		bool Valid() const { return Width > 0 && Height > 0 && Samples.size() == static_cast<size_t>(Width) * Height; }
	};

	struct TerrainHeightmapImportOptions
	{
		TerrainHeightmapScope Scope = TerrainHeightmapScope::WholeTerrain;
		int32_t TargetMinChunkX = 0;
		int32_t TargetMinChunkZ = 0;
		int32_t TargetMaxChunkX = 0;
		int32_t TargetMaxChunkZ = 0;
		bool FillMissingSparseTiles = false;
		bool Invert = false;
		bool FlipX = false;
		bool FlipY = false;
		float MinHeightMeters = 0.0f;
		float MaxHeightMeters = 600.0f;
		TerrainHeightmapFitMode FitMode = TerrainHeightmapFitMode::ResampleFit;
		uint32_t BorderTransitionCells = 4;
	};

	struct TerrainHeightmapImportReport
	{
		uint32_t TargetSamplesX = 0;
		uint32_t TargetSamplesZ = 0;
		uint32_t AffectedChunks = 0;
		uint32_t CreatedChunks = 0;
		uint32_t SkippedMissingChunks = 0;
		float AppliedMinMeters = 0.0f;
		float AppliedMaxMeters = 0.0f;
	};

	class TerrainHeightmapIO
	{
	public:
		static constexpr uint32_t MaxDimension = 16384;
		static constexpr uint64_t MaxPixels = 64ULL * 1024ULL * 1024ULL;

		static bool DecodeHeightmapBytes(std::span<const uint8_t> bytes, std::string_view extension,
			const TerrainHeightmapDecodeOptions& options, TerrainHeightmapImage& outImage, std::string& outError);

		static bool DecodeHeightmapFile(const std::filesystem::path& path,
			const TerrainHeightmapDecodeOptions& options, TerrainHeightmapImage& outImage, std::string& outError);

		static bool DecodeGrayscaleMaskFile(const std::filesystem::path& path, TerrainHeightmapChannel channel,
			bool invert, bool flipY, uint32_t& outWidth, uint32_t& outHeight,
			std::vector<float>& outMask01, std::string& outError);

		static bool ApplyHeightmapToTerrain(TerrainSurfaceV2& terrain, const TerrainHeightmapImage& image,
			const TerrainHeightmapImportOptions& options, TerrainHeightmapImportReport& outReport,
			std::string& outError, bool recordUndo = true);

		static bool ExportTerrainHeightmapPng16(const TerrainSurfaceV2& terrain,
			float minHeightMeters, float maxHeightMeters,
			std::vector<uint8_t>& outPngBytes, std::string& outError);

		static bool ExportTerrainHeightmapR16(const TerrainSurfaceV2& terrain,
			float minHeightMeters, float maxHeightMeters, bool bigEndian,
			std::vector<uint8_t>& outRawBytes, uint32_t& outWidth, uint32_t& outHeight,
			std::string& outError);
	};

} // namespace TomCat
