#include "tcpch.h"
#include "TomCat/Scene/TerrainHeightmapIO.h"
#include "TomCat/Utils/PngWriter.h"

#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <set>

namespace TomCat {

	namespace {

		std::string LowerAscii(std::string_view sv)
		{
			std::string out(sv);
			for (char& c : out)
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return out;
		}

		uint64_t HashBytes(std::span<const uint8_t> bytes)
		{
			uint64_t h = 14695981039346656037ULL;
			for (uint8_t b : bytes)
			{
				h ^= b;
				h *= 1099511628211ULL;
			}
			return h;
		}

		uint16_t ExtractChannel16(const uint16_t* px, int comp, TerrainHeightmapChannel ch)
		{
			if (comp <= 1) return px[0];
			if (comp == 2) return px[0];
			const double r = static_cast<double>(px[0]);
			const double g = static_cast<double>(px[1]);
			const double b = static_cast<double>(px[2]);
			switch (ch)
			{
				case TerrainHeightmapChannel::Red:   return px[0];
				case TerrainHeightmapChannel::Green: return px[1];
				case TerrainHeightmapChannel::Blue:  return px[2];
				case TerrainHeightmapChannel::Luminance:
				default:
					return static_cast<uint16_t>(std::lround(std::clamp(0.2126 * r + 0.7152 * g + 0.0722 * b, 0.0, 65535.0)));
			}
		}

		uint16_t ExtractChannel8To16(const uint8_t* px, int comp, TerrainHeightmapChannel ch)
		{
			if (comp <= 2) return static_cast<uint16_t>(px[0]) * 257u;
			const double r = static_cast<double>(px[0]) * 257.0;
			const double g = static_cast<double>(px[1]) * 257.0;
			const double b = static_cast<double>(px[2]) * 257.0;
			switch (ch)
			{
				case TerrainHeightmapChannel::Red:   return static_cast<uint16_t>(px[0]) * 257u;
				case TerrainHeightmapChannel::Green: return static_cast<uint16_t>(px[1]) * 257u;
				case TerrainHeightmapChannel::Blue:  return static_cast<uint16_t>(px[2]) * 257u;
				case TerrainHeightmapChannel::Luminance:
				default:
					return static_cast<uint16_t>(std::lround(std::clamp(0.2126 * r + 0.7152 * g + 0.0722 * b, 0.0, 65535.0)));
			}
		}

		double SampleImageBilinearOrBox(const TerrainHeightmapImage& img,
			uint32_t dstX, uint32_t dstZ, uint32_t dstW, uint32_t dstH,
			bool flipX, bool flipY, TerrainHeightmapFitMode fitMode)
		{
			const uint32_t sxMax = img.Width - 1;
			const uint32_t szMax = img.Height - 1;

			auto readPx = [&](uint32_t x, uint32_t z) -> double {
				const uint32_t rx = flipX ? (sxMax - x) : x;
				const uint32_t rz = flipY ? (szMax - z) : z;
				return static_cast<double>(img.Samples[static_cast<size_t>(rz) * img.Width + rx]);
			};

			if (fitMode == TerrainHeightmapFitMode::CenterCrop)
			{
				const int64_t offX = (static_cast<int64_t>(img.Width) - static_cast<int64_t>(dstW)) / 2;
				const int64_t offZ = (static_cast<int64_t>(img.Height) - static_cast<int64_t>(dstH)) / 2;
				const uint32_t x = static_cast<uint32_t>(std::clamp<int64_t>(offX + dstX, 0, sxMax));
				const uint32_t z = static_cast<uint32_t>(std::clamp<int64_t>(offZ + dstZ, 0, szMax));
				return readPx(x, z);
			}

			// Exact 1:1 fast path for lossless round-trip.
			if (img.Width == dstW && img.Height == dstH)
				return readPx(dstX, dstZ);

			const double scaleX = dstW > 1 ? static_cast<double>(img.Width - 1) / static_cast<double>(dstW - 1) : 0.0;
			const double scaleZ = dstH > 1 ? static_cast<double>(img.Height - 1) / static_cast<double>(dstH - 1) : 0.0;

			// Downsampling low-pass box filter when source resolution significantly exceeds target.
			if (scaleX > 1.5 || scaleZ > 1.5)
			{
				const double cx = dstX * scaleX;
				const double cz = dstZ * scaleZ;
				const double halfX = std::max(0.5, scaleX * 0.5);
				const double halfZ = std::max(0.5, scaleZ * 0.5);
				const uint32_t x0 = static_cast<uint32_t>(std::clamp<int64_t>(static_cast<int64_t>(std::floor(cx - halfX)), 0, sxMax));
				const uint32_t x1 = static_cast<uint32_t>(std::clamp<int64_t>(static_cast<int64_t>(std::ceil(cx + halfX)), 0, sxMax));
				const uint32_t z0 = static_cast<uint32_t>(std::clamp<int64_t>(static_cast<int64_t>(std::floor(cz - halfZ)), 0, szMax));
				const uint32_t z1 = static_cast<uint32_t>(std::clamp<int64_t>(static_cast<int64_t>(std::ceil(cz + halfZ)), 0, szMax));
				double sum = 0.0;
				uint64_t cnt = 0;
				for (uint32_t z = z0; z <= z1; ++z)
					for (uint32_t x = x0; x <= x1; ++x)
					{
						sum += readPx(x, z);
						++cnt;
					}
				return cnt > 0 ? (sum / static_cast<double>(cnt)) : 0.0;
			}

			// Bilinear upsampling / gentle resampling.
			const double fx = std::clamp(dstX * scaleX, 0.0, static_cast<double>(sxMax));
			const double fz = std::clamp(dstZ * scaleZ, 0.0, static_cast<double>(szMax));
			const uint32_t x0 = static_cast<uint32_t>(std::floor(fx));
			const uint32_t z0 = static_cast<uint32_t>(std::floor(fz));
			const uint32_t x1 = std::min(x0 + 1, sxMax);
			const uint32_t z1 = std::min(z0 + 1, szMax);
			const double tx = fx - static_cast<double>(x0);
			const double tz = fz - static_cast<double>(z0);

			const double v00 = readPx(x0, z0);
			const double v10 = readPx(x1, z0);
			const double v01 = readPx(x0, z1);
			const double v11 = readPx(x1, z1);
			const double a = v00 + (v10 - v00) * tx;
			const double b = v01 + (v11 - v01) * tx;
			return a + (b - a) * tz;
		}

		bool ReadWholeFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& outBytes, std::string& outError)
		{
			std::error_code ec;
			const uint64_t fileSize = std::filesystem::file_size(path, ec);
			if (ec)
			{
				outError = "Cannot stat heightmap file: " + ec.message();
				return false;
			}
			if (fileSize == 0 || fileSize > 256ULL * 1024ULL * 1024ULL)
			{
				outError = "Heightmap file is empty or exceeds 256 MB limit.";
				return false;
			}
			std::ifstream in(path, std::ios::binary);
			if (!in.is_open())
			{
				outError = "Failed to open heightmap file.";
				return false;
			}
			outBytes.resize(static_cast<size_t>(fileSize));
			if (!in.read(reinterpret_cast<char*>(outBytes.data()), static_cast<std::streamsize>(fileSize)))
			{
				outError = "Failed reading heightmap bytes.";
				return false;
			}
			return true;
		}

	} // namespace

	bool TerrainHeightmapIO::DecodeHeightmapBytes(std::span<const uint8_t> bytes, std::string_view extension,
		const TerrainHeightmapDecodeOptions& options, TerrainHeightmapImage& outImage, std::string& outError)
	{
		outImage = {};
		if (bytes.empty())
		{
			outError = "Heightmap data is empty.";
			return false;
		}
		const std::string ext = LowerAscii(extension);
		const bool isRaw = (ext == ".raw" || ext == ".r16");

		if (isRaw)
		{
			uint32_t w = options.RawWidth;
			uint32_t h = options.RawHeight;
			if (w == 0 && h == 0)
			{
				if ((bytes.size() & 1u) != 0)
				{
					outError = "RAW/R16 byte length must be even (2 bytes per sample).";
					return false;
				}
				const uint64_t pixels = bytes.size() / 2u;
				const uint32_t side = static_cast<uint32_t>(std::lround(std::sqrt(static_cast<double>(pixels))));
				if (side < 2 || static_cast<uint64_t>(side) * side != pixels)
				{
					outError = "RAW/R16 file is not square; specify explicit width and height.";
					return false;
				}
				w = h = side;
			}
			if (w == 0 || h == 0 || w > MaxDimension || h > MaxDimension
				|| static_cast<uint64_t>(w) * h > MaxPixels)
			{
				outError = "RAW/R16 dimensions exceed 16384-axis / 64M-pixel safety limits.";
				return false;
			}
			const uint64_t expectedBytes = static_cast<uint64_t>(w) * h * 2ULL;
			if (bytes.size() != expectedBytes)
			{
				outError = "RAW/R16 byte length mismatch: expected " + std::to_string(expectedBytes)
					+ " bytes, got " + std::to_string(bytes.size()) + ".";
				return false;
			}

			outImage.Width = w;
			outImage.Height = h;
			outImage.SourceBitDepth = 16;
			outImage.SourceChannels = 1;
			outImage.IsRaw = true;
			outImage.SourceHash = HashBytes(bytes);
			outImage.Samples.resize(static_cast<size_t>(w) * h);

			uint16_t minV = 65535, maxV = 0;
			const size_t count = outImage.Samples.size();
			for (size_t i = 0; i < count; ++i)
			{
				const uint8_t b0 = bytes[i * 2];
				const uint8_t b1 = bytes[i * 2 + 1];
				const uint16_t v = options.RawBigEndian
					? static_cast<uint16_t>((static_cast<uint16_t>(b0) << 8) | b1)
					: static_cast<uint16_t>((static_cast<uint16_t>(b1) << 8) | b0);
				outImage.Samples[i] = v;
				minV = std::min(minV, v);
				maxV = std::max(maxV, v);
			}
			outImage.MinValue = minV;
			outImage.MaxValue = maxV;
			outError.clear();
			return true;
		}

		// Standard image path (PNG / JPG / etc.) preserving full 16-bit depth without 8-bit truncation.
		if (bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
		{
			outError = "Heightmap image exceeds maximum supported buffer size.";
			return false;
		}
		int w = 0, h = 0, comp = 0;
		if (!stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp))
		{
			outError = std::string("Invalid or corrupt heightmap image: ")
				+ (stbi_failure_reason() ? stbi_failure_reason() : "decode failed");
			return false;
		}
		if (w <= 0 || h <= 0 || static_cast<uint32_t>(w) > MaxDimension || static_cast<uint32_t>(h) > MaxDimension
			|| static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > MaxPixels)
		{
			outError = "Heightmap image dimensions exceed safety limits.";
			return false;
		}

		// Preserve top-left pixel = (minX, minZ) regardless of OpenGL texture flip state.
		stbi_set_flip_vertically_on_load_thread(0);
		const bool is16 = stbi_is_16_bit_from_memory(bytes.data(), static_cast<int>(bytes.size())) != 0;
		outImage.Width = static_cast<uint32_t>(w);
		outImage.Height = static_cast<uint32_t>(h);
		outImage.SourceBitDepth = is16 ? 16u : 8u;
		outImage.SourceChannels = static_cast<uint32_t>(std::max(1, comp));
		outImage.IsRaw = false;
		outImage.SourceHash = HashBytes(bytes);
		outImage.Samples.resize(static_cast<size_t>(w) * static_cast<size_t>(h));

		uint16_t minV = 65535, maxV = 0;
		const size_t pixelCount = outImage.Samples.size();
		if (is16)
		{
			int dw = 0, dh = 0, dcomp = 0;
			stbi_us* raw16 = stbi_load_16_from_memory(bytes.data(), static_cast<int>(bytes.size()), &dw, &dh, &dcomp, 0);
			if (!raw16 || dw != w || dh != h || dcomp <= 0)
			{
				if (raw16) stbi_image_free(raw16);
				outError = "Failed to decode 16-bit heightmap pixels.";
				return false;
			}
			for (size_t i = 0; i < pixelCount; ++i)
			{
				const uint16_t v = ExtractChannel16(raw16 + i * static_cast<size_t>(dcomp), dcomp, options.Channel);
				outImage.Samples[i] = v;
				minV = std::min(minV, v);
				maxV = std::max(maxV, v);
			}
			stbi_image_free(raw16);
		}
		else
		{
			int dw = 0, dh = 0, dcomp = 0;
			stbi_uc* raw8 = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &dw, &dh, &dcomp, 0);
			if (!raw8 || dw != w || dh != h || dcomp <= 0)
			{
				if (raw8) stbi_image_free(raw8);
				outError = "Failed to decode 8-bit heightmap pixels.";
				return false;
			}
			for (size_t i = 0; i < pixelCount; ++i)
			{
				const uint16_t v = ExtractChannel8To16(raw8 + i * static_cast<size_t>(dcomp), dcomp, options.Channel);
				outImage.Samples[i] = v;
				minV = std::min(minV, v);
				maxV = std::max(maxV, v);
			}
			stbi_image_free(raw8);
		}

		outImage.MinValue = minV;
		outImage.MaxValue = maxV;
		outError.clear();
		return true;
	}

	bool TerrainHeightmapIO::DecodeHeightmapFile(const std::filesystem::path& path,
		const TerrainHeightmapDecodeOptions& options, TerrainHeightmapImage& outImage, std::string& outError)
	{
		std::vector<uint8_t> bytes;
		if (!ReadWholeFileBytes(path, bytes, outError))
			return false;
		return DecodeHeightmapBytes(bytes, path.extension().string(), options, outImage, outError);
	}

	bool TerrainHeightmapIO::DecodeGrayscaleMaskFile(const std::filesystem::path& path, TerrainHeightmapChannel channel,
		bool invert, bool flipY, uint32_t& outWidth, uint32_t& outHeight,
		std::vector<float>& outMask01, std::string& outError)
	{
		TerrainHeightmapDecodeOptions opt;
		opt.Channel = channel;
		TerrainHeightmapImage img;
		if (!DecodeHeightmapFile(path, opt, img, outError))
			return false;
		outWidth = img.Width;
		outHeight = img.Height;
		outMask01.resize(img.Samples.size());
		for (uint32_t y = 0; y < img.Height; ++y)
		{
			const uint32_t sy = flipY ? (img.Height - 1 - y) : y;
			for (uint32_t x = 0; x < img.Width; ++x)
			{
				float v = static_cast<float>(img.Samples[static_cast<size_t>(sy) * img.Width + x]) / 65535.0f;
				if (invert) v = 1.0f - v;
				outMask01[static_cast<size_t>(y) * img.Width + x] = std::clamp(v, 0.0f, 1.0f);
			}
		}
		return true;
	}

	bool TerrainHeightmapIO::ApplyHeightmapToTerrain(TerrainSurfaceV2& terrain, const TerrainHeightmapImage& image,
		const TerrainHeightmapImportOptions& options, TerrainHeightmapImportReport& outReport,
		std::string& outError, bool recordUndo)
	{
		outReport = {};
		if (!image.Valid())
		{
			outError = "Invalid heightmap image.";
			return false;
		}
		if (terrain.Chunks.empty())
		{
			outError = "Terrain has no tiles.";
			return false;
		}
		if (!std::isfinite(options.MinHeightMeters) || !std::isfinite(options.MaxHeightMeters)
			|| options.MinHeightMeters < 0.0f || options.MaxHeightMeters < options.MinHeightMeters)
		{
			outError = "Invalid height mapping range.";
			return false;
		}

		int32_t minCx = terrain.MinChunkX;
		int32_t minCz = terrain.MinChunkZ;
		int32_t maxCx = terrain.MaxChunkX;
		int32_t maxCz = terrain.MaxChunkZ;
		if (options.Scope == TerrainHeightmapScope::CurrentTile || options.Scope == TerrainHeightmapScope::RectSelection)
		{
			minCx = std::min(options.TargetMinChunkX, options.TargetMaxChunkX);
			maxCx = std::max(options.TargetMinChunkX, options.TargetMaxChunkX);
			minCz = std::min(options.TargetMinChunkZ, options.TargetMaxChunkZ);
			maxCz = std::max(options.TargetMinChunkZ, options.TargetMaxChunkZ);
		}

		const uint64_t spanChunksX = static_cast<uint64_t>(maxCx - minCx + 1);
		const uint64_t spanChunksZ = static_cast<uint64_t>(maxCz - minCz + 1);
		if (spanChunksX == 0 || spanChunksZ == 0 || spanChunksX * spanChunksZ > TerrainSurfaceV2::MaxChunks)
		{
			outError = "Target tile span exceeds supported terrain tile budget.";
			return false;
		}

		TerrainSurfaceStateSnapshot before;
		if (recordUndo) before = terrain.CaptureStateSnapshot();

		if (options.FillMissingSparseTiles)
		{
			const auto batch = terrain.BatchExpand(minCx, minCz, maxCx, maxCz, TerrainTileInitMode::Flat, 0.0f, false);
			outReport.CreatedChunks = batch.Added;
		}

		std::set<std::pair<int32_t, int32_t>> targetTiles;
		for (int32_t cz = minCz; cz <= maxCz; ++cz)
		{
			for (int32_t cx = minCx; cx <= maxCx; ++cx)
			{
				if (terrain.HasChunk(cx, cz))
					targetTiles.emplace(cx, cz);
				else
					++outReport.SkippedMissingChunks;
			}
		}

		if (targetTiles.empty())
		{
			outError = "Target region contains no existing terrain tiles.";
			return false;
		}

		const uint32_t cells = terrain.ChunkCells;
		const uint32_t targetW = static_cast<uint32_t>(spanChunksX * cells + 1u);
		const uint32_t targetH = static_cast<uint32_t>(spanChunksZ * cells + 1u);
		outReport.TargetSamplesX = targetW;
		outReport.TargetSamplesZ = targetH;
		outReport.AffectedChunks = static_cast<uint32_t>(targetTiles.size());

		// Compute unified resampled domain ONCE so every internal shared edge is identical across touching tiles.
		const int32_t baseGx = minCx * static_cast<int32_t>(cells);
		const int32_t baseGz = minCz * static_cast<int32_t>(cells);
		const double heightSpan = static_cast<double>(options.MaxHeightMeters - options.MinHeightMeters);
		const double maxLimitM = static_cast<double>(terrain.MaxHeightMeters());

		std::vector<uint16_t> domainCm(static_cast<size_t>(targetW) * targetH, 0);
		for (uint32_t dz = 0; dz < targetH; ++dz)
		{
			for (uint32_t dx = 0; dx < targetW; ++dx)
			{
				double raw = SampleImageBilinearOrBox(image, dx, dz, targetW, targetH,
					options.FlipX, options.FlipY, options.FitMode);
				double t = std::clamp(raw / 65535.0, 0.0, 1.0);
				if (options.Invert) t = 1.0 - t;
				const double meters = std::clamp(static_cast<double>(options.MinHeightMeters) + t * heightSpan, 0.0, maxLimitM);
				domainCm[static_cast<size_t>(dz) * targetW + dx] = static_cast<uint16_t>(std::lround(meters * 100.0));
			}
		}

		// For partial imports, lock outer boundary samples shared with untouched neighbor tiles and smoothly transition.
		const bool partialImport = (targetTiles.size() < terrain.Chunks.size());
		const float blendCells = partialImport ? static_cast<float>(options.BorderTransitionCells) : 0.0f;

		auto isLockedOuterBoundary = [&](int32_t cx, int32_t cz, uint32_t lx, uint32_t lz) -> bool {
			if (!partialImport) return false;
			if (lx == 0 && terrain.HasChunk(cx - 1, cz) && !targetTiles.contains({ cx - 1, cz })) return true;
			if (lx == cells && terrain.HasChunk(cx + 1, cz) && !targetTiles.contains({ cx + 1, cz })) return true;
			if (lz == 0 && terrain.HasChunk(cx, cz - 1) && !targetTiles.contains({ cx, cz - 1 })) return true;
			if (lz == cells && terrain.HasChunk(cx, cz + 1) && !targetTiles.contains({ cx, cz + 1 })) return true;
			return false;
		};

		uint16_t minApplied = 65535;
		uint16_t maxApplied = 0;

		for (const auto& [cx, cz] : targetTiles)
		{
			auto* chunk = terrain.FindChunk(cx, cz);
			if (!chunk) continue;
			const bool lockW = partialImport && terrain.HasChunk(cx - 1, cz) && !targetTiles.contains({ cx - 1, cz });
			const bool lockE = partialImport && terrain.HasChunk(cx + 1, cz) && !targetTiles.contains({ cx + 1, cz });
			const bool lockN = partialImport && terrain.HasChunk(cx, cz - 1) && !targetTiles.contains({ cx, cz - 1 });
			const bool lockS = partialImport && terrain.HasChunk(cx, cz + 1) && !targetTiles.contains({ cx, cz + 1 });

			const int32_t chunkBaseGx = cx * static_cast<int32_t>(cells);
			const int32_t chunkBaseGz = cz * static_cast<int32_t>(cells);

			for (uint32_t lz = 0; lz < chunk->Side; ++lz)
			{
				const uint32_t dz = static_cast<uint32_t>(chunkBaseGz + static_cast<int32_t>(lz) - baseGz);
				for (uint32_t lx = 0; lx < chunk->Side; ++lx)
				{
					const uint32_t dx = static_cast<uint32_t>(chunkBaseGx + static_cast<int32_t>(lx) - baseGx);
					const size_t sIdx = static_cast<size_t>(lz) * chunk->Side + lx;
					const uint16_t oldCm = chunk->HeightsCm[sIdx];
					uint16_t nextCm = domainCm[static_cast<size_t>(dz) * targetW + dx];

					if (isLockedOuterBoundary(cx, cz, lx, lz))
					{
						nextCm = oldCm;
					}
					else if (blendCells > 0.0f && (lockW || lockE || lockN || lockS))
					{
						float minEdgeDist = std::numeric_limits<float>::max();
						if (lockW) minEdgeDist = std::min(minEdgeDist, static_cast<float>(lx));
						if (lockE) minEdgeDist = std::min(minEdgeDist, static_cast<float>(cells - lx));
						if (lockN) minEdgeDist = std::min(minEdgeDist, static_cast<float>(lz));
						if (lockS) minEdgeDist = std::min(minEdgeDist, static_cast<float>(cells - lz));
						if (minEdgeDist < blendCells)
						{
							const float alpha = glm::smoothstep(0.0f, blendCells, minEdgeDist);
							nextCm = static_cast<uint16_t>(std::lround(glm::mix(static_cast<float>(oldCm), static_cast<float>(nextCm), alpha)));
						}
					}

					chunk->HeightsCm[sIdx] = nextCm;
					minApplied = std::min(minApplied, nextCm);
					maxApplied = std::max(maxApplied, nextCm);
				}
			}
		}

		// Re-sync all shared edges between target tiles to guarantee bit-exact shared borders.
		for (const auto& [cx, cz] : targetTiles)
		{
			auto* chunk = terrain.FindChunk(cx, cz);
			if (!chunk) continue;
			const int32_t chunkBaseGx = cx * static_cast<int32_t>(cells);
			const int32_t chunkBaseGz = cz * static_cast<int32_t>(cells);
			for (uint32_t i = 0; i < chunk->Side; ++i)
			{
				terrain.SetHeightCm(chunkBaseGx + static_cast<int32_t>(i), chunkBaseGz, chunk->HeightsCm[i]);
				terrain.SetHeightCm(chunkBaseGx + static_cast<int32_t>(i), chunkBaseGz + static_cast<int32_t>(cells),
					chunk->HeightsCm[static_cast<size_t>(cells) * chunk->Side + i]);
				terrain.SetHeightCm(chunkBaseGx, chunkBaseGz + static_cast<int32_t>(i),
					chunk->HeightsCm[static_cast<size_t>(i) * chunk->Side]);
				terrain.SetHeightCm(chunkBaseGx + static_cast<int32_t>(cells), chunkBaseGz + static_cast<int32_t>(i),
					chunk->HeightsCm[static_cast<size_t>(i) * chunk->Side + cells]);
			}
			++chunk->Version;
			chunk->Checksum = chunk->ComputeChecksum();
		}

		outReport.AppliedMinMeters = minApplied <= maxApplied ? minApplied * 0.01f : 0.0f;
		outReport.AppliedMaxMeters = minApplied <= maxApplied ? maxApplied * 0.01f : 0.0f;

		if (recordUndo)
			terrain.RecordStateSnapshotTransaction(std::move(before));
		outError.clear();
		return true;
	}

	bool TerrainHeightmapIO::ExportTerrainHeightmapPng16(const TerrainSurfaceV2& terrain,
		float minHeightMeters, float maxHeightMeters,
		std::vector<uint8_t>& outPngBytes, std::string& outError)
	{
		if (terrain.Chunks.empty() || maxHeightMeters <= minHeightMeters)
		{
			outError = "Invalid terrain or export height range.";
			return false;
		}
		const uint32_t w = terrain.TotalSamplesX();
		const uint32_t h = terrain.TotalSamplesZ();
		const int32_t minGx = terrain.MinSampleX();
		const int32_t minGz = terrain.MinSampleZ();
		const double invSpan = 1.0 / static_cast<double>(maxHeightMeters - minHeightMeters);

		std::vector<uint16_t> samples(static_cast<size_t>(w) * h, 0);
		for (uint32_t z = 0; z < h; ++z)
		{
			for (uint32_t x = 0; x < w; ++x)
			{
				const int32_t gx = minGx + static_cast<int32_t>(x);
				const int32_t gz = minGz + static_cast<int32_t>(z);
				if (!terrain.HasSample(gx, gz)) continue;
				const double m = static_cast<double>(terrain.GetHeightCm(gx, gz)) * 0.01;
				const double t = std::clamp((m - static_cast<double>(minHeightMeters)) * invSpan, 0.0, 1.0);
				samples[static_cast<size_t>(z) * w + x] = static_cast<uint16_t>(std::lround(t * 65535.0));
			}
		}

		outPngBytes = EncodePngGray16(w, h, samples);
		if (outPngBytes.empty())
		{
			outError = "Failed to encode 16-bit grayscale PNG.";
			return false;
		}
		outError.clear();
		return true;
	}

	bool TerrainHeightmapIO::ExportTerrainHeightmapR16(const TerrainSurfaceV2& terrain,
		float minHeightMeters, float maxHeightMeters, bool bigEndian,
		std::vector<uint8_t>& outRawBytes, uint32_t& outWidth, uint32_t& outHeight,
		std::string& outError)
	{
		if (terrain.Chunks.empty() || maxHeightMeters <= minHeightMeters)
		{
			outError = "Invalid terrain or export height range.";
			return false;
		}
		outWidth = terrain.TotalSamplesX();
		outHeight = terrain.TotalSamplesZ();
		const int32_t minGx = terrain.MinSampleX();
		const int32_t minGz = terrain.MinSampleZ();
		const double invSpan = 1.0 / static_cast<double>(maxHeightMeters - minHeightMeters);

		outRawBytes.resize(static_cast<size_t>(outWidth) * outHeight * 2u, 0);
		for (uint32_t z = 0; z < outHeight; ++z)
		{
			for (uint32_t x = 0; x < outWidth; ++x)
			{
				const int32_t gx = minGx + static_cast<int32_t>(x);
				const int32_t gz = minGz + static_cast<int32_t>(z);
				uint16_t q = 0;
				if (terrain.HasSample(gx, gz))
				{
					const double m = static_cast<double>(terrain.GetHeightCm(gx, gz)) * 0.01;
					const double t = std::clamp((m - static_cast<double>(minHeightMeters)) * invSpan, 0.0, 1.0);
					q = static_cast<uint16_t>(std::lround(t * 65535.0));
				}
				const size_t off = (static_cast<size_t>(z) * outWidth + x) * 2u;
				if (bigEndian)
				{
					outRawBytes[off + 0] = static_cast<uint8_t>(q >> 8);
					outRawBytes[off + 1] = static_cast<uint8_t>(q & 0xFF);
				}
				else
				{
					outRawBytes[off + 0] = static_cast<uint8_t>(q & 0xFF);
					outRawBytes[off + 1] = static_cast<uint8_t>(q >> 8);
				}
			}
		}
		outError.clear();
		return true;
	}

} // namespace TomCat
