#include "tcpch.h"
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Utils/PngWriter.h"

#include <yaml-cpp/yaml.h>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace TomCat {

	namespace {

		uint64_t Fnv1a64(const void* data, size_t len, uint64_t seed = 14695981039346656037ULL)
		{
			uint64_t h = seed;
			const auto* bytes = static_cast<const uint8_t*>(data);
			for (size_t i = 0; i < len; ++i)
			{
				h ^= bytes[i];
				h *= 1099511628211ULL;
			}
			return h;
		}

		bool WriteBytesAtomically(const std::filesystem::path& path, const void* data, size_t size, std::string* outError)
		{
			std::error_code ec;
			if (path.has_parent_path())
				std::filesystem::create_directories(path.parent_path(), ec);
			std::filesystem::path tmp = path;
			tmp += ".tmp-" + std::to_string(static_cast<uint64_t>(UUID()));
			{
				std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
				if (!out.is_open())
				{
					if (outError) *outError = "Cannot open temp file: " + tmp.string();
					return false;
				}
				out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
				if (!out.good())
				{
					out.close();
					std::filesystem::remove(tmp, ec);
					if (outError) *outError = "Failed writing temp file: " + tmp.string();
					return false;
				}
			}
			std::filesystem::rename(tmp, path, ec);
			if (ec)
			{
				std::error_code rmEc;
				std::filesystem::remove(tmp, rmEc);
				if (outError) *outError = "Atomic replace failed: " + ec.message();
				return false;
			}
			return true;
		}

		float SrgbToLinear(float c)
		{
			return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
		}

	} // namespace

	// ---- TerrainChunkV2 ----

	void TerrainChunkV2::Initialize(int32_t cx, int32_t cz, uint32_t cells)
	{
		ChunkX = cx;
		ChunkZ = cz;
		Cells = std::max<uint32_t>(4, cells);
		Side = Cells + 1;
		const size_t count = static_cast<size_t>(Side) * Side;
		HeightsCm.assign(count, 0);
		Weights0.assign(count, { 255, 0, 0, 0 });
		Weights1.assign(count, { 0, 0, 0, 0 });
		PaintedFlags.assign(count, 0);
		HolesBitmap.assign((static_cast<size_t>(Cells) * Cells + 7) / 8, 0);
		Version = 1;
		Checksum = ComputeChecksum();
	}

	bool TerrainChunkV2::IsHole(uint32_t lx, uint32_t lz) const
	{
		if (lx >= Cells || lz >= Cells)
			return false;
		const size_t bit = static_cast<size_t>(lz) * Cells + lx;
		return (bit / 8) < HolesBitmap.size() && ((HolesBitmap[bit / 8] >> (bit & 7)) & 1u) != 0;
	}

	void TerrainChunkV2::SetHole(uint32_t lx, uint32_t lz, bool hole)
	{
		if (lx >= Cells || lz >= Cells)
			return;
		const size_t bit = static_cast<size_t>(lz) * Cells + lx;
		const size_t byteIdx = bit / 8;
		if (byteIdx >= HolesBitmap.size())
			HolesBitmap.resize(byteIdx + 1, 0);
		if (hole) HolesBitmap[byteIdx] |= static_cast<uint8_t>(1u << (bit & 7));
		else HolesBitmap[byteIdx] &= static_cast<uint8_t>(~(1u << (bit & 7)));
	}

	bool TerrainChunkV2::HasAnyHole() const
	{
		for (uint8_t b : HolesBitmap)
			if (b != 0) return true;
		return false;
	}

	bool TerrainChunkV2::IsAllHoles() const
	{
		for (uint32_t z = 0; z < Cells; ++z)
			for (uint32_t x = 0; x < Cells; ++x)
				if (!IsHole(x, z))
					return false;
		return true;
	}

	uint64_t TerrainChunkV2::ComputeChecksum() const
	{
		uint64_t h = Fnv1a64(HeightsCm.data(), HeightsCm.size() * sizeof(uint16_t));
		h = Fnv1a64(Weights0.data(), Weights0.size() * 4, h);
		h = Fnv1a64(Weights1.data(), Weights1.size() * 4, h);
		h = Fnv1a64(PaintedFlags.data(), PaintedFlags.size(), h);
		h = Fnv1a64(HolesBitmap.data(), HolesBitmap.size(), h);
		return h;
	}

	// ---- TerrainSurfaceV2 ----

	TerrainSurfaceV2::TerrainSurfaceV2()
	{
		// AssetHandle{} generates a new UUID. Unassigned texture slots must stay null.
		const AssetHandle none(0);
		Layers[0] = { "Grass", none, none, none, 8.0f, { 0.38f, 0.55f, 0.28f }, 0.85f };
		Layers[1] = { "Earth", none, none, none, 8.0f, { 0.65f, 0.47f, 0.33f }, 0.90f };
		Layers[2] = { "Rock",  none, none, none, 6.0f, { 0.46f, 0.48f, 0.51f }, 0.78f };
		Layers[3] = { "Snow",  none, none, none, 8.0f, { 0.88f, 0.91f, 0.94f }, 0.65f };
		for (uint32_t i = 4; i < MaxLayers; ++i)
			Layers[i] = { "Layer " + std::to_string(i), none, none, none, 8.0f, { 0.5f, 0.5f, 0.5f }, 0.8f };
		Initialize(2, 2, 64, 4.0f);
	}

	void TerrainSurfaceV2::Initialize(uint32_t chunksX, uint32_t chunksZ, uint32_t chunkCells, float spacing)
	{
		ChunksX = std::max<uint32_t>(1, chunksX);
		ChunksZ = std::max<uint32_t>(1, chunksZ);
		ChunkCells = std::max<uint32_t>(8, chunkCells);
		Spacing = std::max(0.25f, spacing);
		Chunks.resize(static_cast<size_t>(ChunksX) * ChunksZ);
		for (uint32_t cz = 0; cz < ChunksZ; ++cz)
			for (uint32_t cx = 0; cx < ChunksX; ++cx)
				Chunks[ChunkIndex(cx, cz)].Initialize(static_cast<int32_t>(cx), static_cast<int32_t>(cz), ChunkCells);
		m_UndoStack.clear();
		m_RedoStack.clear();
		m_StrokeActive = false;
	}

	TerrainSurfaceV2 TerrainSurfaceV2::UpgradeFromTCS1(const TerrainSurfaceData& tcs1)
	{
		TerrainSurfaceV2 v2;
		v2.Initialize(2, 2, 64, TerrainSurfaceData::Spacing);
		v2.HeightLimitCm = tcs1.limit;

		for (int32_t gz = 0; gz < TerrainSurfaceData::Side; ++gz)
		{
			for (int32_t gx = 0; gx < TerrainSurfaceData::Side; ++gx)
			{
				const auto& pt = tcs1.samples[static_cast<size_t>(gz) * TerrainSurfaceData::Side + gx];
				std::array<uint8_t, 4> w0{ 255, 0, 0, 0 };
				std::array<uint8_t, 4> w1{ 0, 0, 0, 0 };
				uint8_t painted = 0;
				if (pt.color >= 1 && pt.color <= 4)
				{
					w0 = { 0, 0, 0, 0 };
					w0[pt.color - 1] = 255;
					painted = 1;
				}
				v2.SyncSharedSampleToTouchingChunks(gx, gz, pt.cm, &w0, &w1, &painted);
			}
		}

		for (int32_t cz = 0; cz < TerrainSurfaceData::Cells; ++cz)
			for (int32_t cx = 0; cx < TerrainSurfaceData::Cells; ++cx)
				if (tcs1.IsHole(cx, cz))
					v2.SetHoleCell(cx, cz, true);

		for (auto& chunk : v2.Chunks)
			chunk.Checksum = chunk.ComputeChecksum();
		return v2;
	}

	uint16_t TerrainSurfaceV2::GetHeightCm(int32_t gx, int32_t gz) const
	{
		gx = std::clamp<int32_t>(gx, 0, static_cast<int32_t>(TotalCellsX()));
		gz = std::clamp<int32_t>(gz, 0, static_cast<int32_t>(TotalCellsZ()));
		const uint32_t cx = std::min<uint32_t>(static_cast<uint32_t>(gx) / ChunkCells, ChunksX - 1);
		const uint32_t cz = std::min<uint32_t>(static_cast<uint32_t>(gz) / ChunkCells, ChunksZ - 1);
		const uint32_t lx = static_cast<uint32_t>(gx) - cx * ChunkCells;
		const uint32_t lz = static_cast<uint32_t>(gz) - cz * ChunkCells;
		const auto& chunk = Chunks[ChunkIndex(cx, cz)];
		return chunk.HeightsCm[static_cast<size_t>(lz) * chunk.Side + lx];
	}

	void TerrainSurfaceV2::SyncSharedSampleToTouchingChunks(int32_t gx, int32_t gz, uint16_t cm,
		const std::array<uint8_t, 4>* w0, const std::array<uint8_t, 4>* w1, const uint8_t* painted)
	{
		if (gx < 0 || gz < 0 || gx > static_cast<int32_t>(TotalCellsX()) || gz > static_cast<int32_t>(TotalCellsZ()))
			return;
		const uint16_t clampedCm = std::min(cm, HeightLimitCm);

		// A sample on an interior chunk boundary (gx % ChunkCells == 0 or gz % ChunkCells == 0)
		// belongs to up to 4 touching chunks; synchronize all of them atomically so shared edges never crack.
		std::vector<uint32_t> cxs;
		const uint32_t baseCx = std::min<uint32_t>(static_cast<uint32_t>(gx) / ChunkCells, ChunksX - 1);
		cxs.push_back(baseCx);
		if (gx > 0 && (static_cast<uint32_t>(gx) % ChunkCells == 0) && baseCx > 0 && static_cast<uint32_t>(gx) < TotalCellsX())
			cxs.push_back(baseCx - 1);

		std::vector<uint32_t> czs;
		const uint32_t baseCz = std::min<uint32_t>(static_cast<uint32_t>(gz) / ChunkCells, ChunksZ - 1);
		czs.push_back(baseCz);
		if (gz > 0 && (static_cast<uint32_t>(gz) % ChunkCells == 0) && baseCz > 0 && static_cast<uint32_t>(gz) < TotalCellsZ())
			czs.push_back(baseCz - 1);

		for (uint32_t cz : czs)
		{
			for (uint32_t cx : cxs)
			{
				auto& chunk = Chunks[ChunkIndex(cx, cz)];
				const uint32_t lx = static_cast<uint32_t>(gx) - cx * ChunkCells;
				const uint32_t lz = static_cast<uint32_t>(gz) - cz * ChunkCells;
				if (lx >= chunk.Side || lz >= chunk.Side) continue;
				const size_t idx = static_cast<size_t>(lz) * chunk.Side + lx;
				chunk.HeightsCm[idx] = clampedCm;
				if (w0) chunk.Weights0[idx] = *w0;
				if (w1) chunk.Weights1[idx] = *w1;
				if (painted) chunk.PaintedFlags[idx] = *painted;
			}
		}
	}

	void TerrainSurfaceV2::SetHeightCm(int32_t gx, int32_t gz, uint16_t cm)
	{
		SyncSharedSampleToTouchingChunks(gx, gz, cm, nullptr, nullptr, nullptr);
	}

	float TerrainSurfaceV2::SampleHeightBilinear(float localX, float localZ) const
	{
		const float fx = std::clamp(localX / Spacing, 0.0f, static_cast<float>(TotalCellsX()));
		const float fz = std::clamp(localZ / Spacing, 0.0f, static_cast<float>(TotalCellsZ()));
		const int32_t x0 = std::min<int32_t>(static_cast<int32_t>(std::floor(fx)), static_cast<int32_t>(TotalCellsX()) - 1);
		const int32_t z0 = std::min<int32_t>(static_cast<int32_t>(std::floor(fz)), static_cast<int32_t>(TotalCellsZ()) - 1);
		const float tx = fx - static_cast<float>(x0);
		const float tz = fz - static_cast<float>(z0);
		if (tx + tz <= 1.0f)
		{
			return GetHeightMeters(x0, z0) * (1.0f - tx - tz)
				+ GetHeightMeters(x0 + 1, z0) * tx
				+ GetHeightMeters(x0, z0 + 1) * tz;
		}
		return GetHeightMeters(x0 + 1, z0 + 1) * (tx + tz - 1.0f)
			+ GetHeightMeters(x0, z0 + 1) * (1.0f - tx)
			+ GetHeightMeters(x0 + 1, z0) * (1.0f - tz);
	}

	void TerrainSurfaceV2::FlattenAll(float heightMeters)
	{
		if (!std::isfinite(heightMeters))
			return;
		const uint16_t cm = static_cast<uint16_t>(std::lround(std::clamp(heightMeters, 0.0f, MaxHeightMeters()) * 100.0f));
		for (auto& chunk : Chunks)
		{
			std::fill(chunk.HeightsCm.begin(), chunk.HeightsCm.end(), cm);
			++chunk.Version;
		}
	}

	bool TerrainSurfaceV2::SetHeightLimitMeters(float maxHeightMeters)
	{
		if (!std::isfinite(maxHeightMeters) || maxHeightMeters < 1.0f || maxHeightMeters > 655.35f)
			return false;
		const uint16_t next = static_cast<uint16_t>(std::lround(maxHeightMeters * 100.0f));
		for (const auto& chunk : Chunks)
			for (uint16_t h : chunk.HeightsCm)
				if (h > next)
					return false;
		HeightLimitCm = next;
		return true;
	}

	uint32_t TerrainSurfaceV2::CountHoleCells() const
	{
		uint32_t holes = 0;
		for (const auto& chunk : Chunks)
		{
			for (uint8_t byte : chunk.HolesBitmap)
			{
				uint8_t v = byte;
				while (v) { v &= static_cast<uint8_t>(v - 1); ++holes; }
			}
		}
		return holes;
	}

	uint64_t TerrainSurfaceV2::ComputeStateHash() const
	{
		uint64_t h = 14695981039346656037ULL;
		auto mix = [&](uint64_t v) {
			h ^= v;
			h *= 1099511628211ULL;
		};
		mix(HeightLimitCm);
		mix(EightLayerMode ? 1ULL : 0ULL);
		mix(ChunksX);
		mix(ChunksZ);
		mix(ChunkCells);
		for (const auto& chunk : Chunks)
			mix(chunk.ComputeChecksum());
		mix(ComputePaintHash());
		return h;
	}

	uint64_t TerrainSurfaceV2::ComputePaintHash() const
	{
		uint64_t h = 14695981039346656037ULL;
		auto mixBytes = [&](const void* ptr, size_t n) {
			const auto* b = static_cast<const uint8_t*>(ptr);
			for (size_t i = 0; i < n; ++i)
			{
				h ^= b[i];
				h *= 1099511628211ULL;
			}
		};
		mixBytes(&EightLayerMode, sizeof(EightLayerMode));
		for (const auto& l : Layers)
		{
			mixBytes(&l.DefaultAlbedo, sizeof(l.DefaultAlbedo));
			mixBytes(&l.DefaultRoughness, sizeof(l.DefaultRoughness));
			mixBytes(&l.TilingScale, sizeof(l.TilingScale));
			const uint64_t a = static_cast<uint64_t>(l.Albedo);
			mixBytes(&a, sizeof(a));
		}
		for (const auto& chunk : Chunks)
		{
			mixBytes(chunk.Weights0.data(), chunk.Weights0.size() * 4);
			mixBytes(chunk.Weights1.data(), chunk.Weights1.size() * 4);
			mixBytes(chunk.PaintedFlags.data(), chunk.PaintedFlags.size());
		}
		return h;
	}

	bool TerrainSurfaceV2::IsHoleCell(int32_t cx, int32_t cz) const
	{
		if (cx < 0 || cz < 0 || cx >= static_cast<int32_t>(TotalCellsX()) || cz >= static_cast<int32_t>(TotalCellsZ()))
			return false;
		const uint32_t chX = static_cast<uint32_t>(cx) / ChunkCells;
		const uint32_t chZ = static_cast<uint32_t>(cz) / ChunkCells;
		return Chunks[ChunkIndex(chX, chZ)].IsHole(static_cast<uint32_t>(cx) - chX * ChunkCells,
			static_cast<uint32_t>(cz) - chZ * ChunkCells);
	}

	void TerrainSurfaceV2::SetHoleCell(int32_t cx, int32_t cz, bool hole)
	{
		if (cx < 0 || cz < 0 || cx >= static_cast<int32_t>(TotalCellsX()) || cz >= static_cast<int32_t>(TotalCellsZ()))
			return;
		const uint32_t chX = static_cast<uint32_t>(cx) / ChunkCells;
		const uint32_t chZ = static_cast<uint32_t>(cz) / ChunkCells;
		Chunks[ChunkIndex(chX, chZ)].SetHole(static_cast<uint32_t>(cx) - chX * ChunkCells,
			static_cast<uint32_t>(cz) - chZ * ChunkCells, hole);
	}

	std::array<uint8_t, 8> TerrainSurfaceV2::GetLayerWeights(int32_t gx, int32_t gz) const
	{
		gx = std::clamp<int32_t>(gx, 0, static_cast<int32_t>(TotalCellsX()));
		gz = std::clamp<int32_t>(gz, 0, static_cast<int32_t>(TotalCellsZ()));
		const uint32_t cx = std::min<uint32_t>(static_cast<uint32_t>(gx) / ChunkCells, ChunksX - 1);
		const uint32_t cz = std::min<uint32_t>(static_cast<uint32_t>(gz) / ChunkCells, ChunksZ - 1);
		const auto& chunk = Chunks[ChunkIndex(cx, cz)];
		const size_t idx = static_cast<size_t>(static_cast<uint32_t>(gz) - cz * ChunkCells) * chunk.Side
			+ (static_cast<uint32_t>(gx) - cx * ChunkCells);
		return {
			chunk.Weights0[idx][0], chunk.Weights0[idx][1], chunk.Weights0[idx][2], chunk.Weights0[idx][3],
			chunk.Weights1[idx][0], chunk.Weights1[idx][1], chunk.Weights1[idx][2], chunk.Weights1[idx][3]
		};
	}

	bool TerrainSurfaceV2::IsPaintedSample(int32_t gx, int32_t gz) const
	{
		gx = std::clamp<int32_t>(gx, 0, static_cast<int32_t>(TotalCellsX()));
		gz = std::clamp<int32_t>(gz, 0, static_cast<int32_t>(TotalCellsZ()));
		const uint32_t cx = std::min<uint32_t>(static_cast<uint32_t>(gx) / ChunkCells, ChunksX - 1);
		const uint32_t cz = std::min<uint32_t>(static_cast<uint32_t>(gz) / ChunkCells, ChunksZ - 1);
		const auto& chunk = Chunks[ChunkIndex(cx, cz)];
		const size_t idx = static_cast<size_t>(static_cast<uint32_t>(gz) - cz * ChunkCells) * chunk.Side
			+ (static_cast<uint32_t>(gx) - cx * ChunkCells);
		return chunk.PaintedFlags[idx] != 0;
	}

	void TerrainSurfaceV2::PaintLayerWeight(int32_t gx, int32_t gz, uint32_t layerIndex, float paintStrength)
	{
		const uint32_t activeCount = EightLayerMode ? 8u : 4u;
		if (layerIndex >= activeCount || !std::isfinite(paintStrength))
			return;
		const float alpha = std::clamp(paintStrength, 0.0f, 1.0f);
		if (alpha <= 0.0f)
			return;

		const auto curU8 = GetLayerWeights(gx, gz);
		std::array<float, 8> f{};
		float sumOther = 0.0f;
		for (uint32_t i = 0; i < activeCount; ++i)
		{
			f[i] = curU8[i] / 255.0f;
			if (i != layerIndex) sumOther += f[i];
		}

		// Increase target layer weight and proportionally rescale remaining layers so total == 1.0.
		const float targetNext = std::clamp(f[layerIndex] + alpha * (1.0f - f[layerIndex]), 0.0f, 1.0f);
		const float rem = std::max(0.0f, 1.0f - targetNext);
		f[layerIndex] = targetNext;
		if (sumOther > 1e-6f)
		{
			const float scale = rem / sumOther;
			for (uint32_t i = 0; i < activeCount; ++i)
				if (i != layerIndex) f[i] *= scale;
		}
		else
		{
			for (uint32_t i = 0; i < activeCount; ++i)
				if (i != layerIndex) f[i] = 0.0f;
			f[layerIndex] = 1.0f;
		}

		// Quantize to uint8 and assign quantization remainder to largest active component so sum == 255.
		std::array<uint8_t, 8> q{};
		int sumQ = 0;
		uint32_t maxIdx = layerIndex;
		float maxVal = -1.0f;
		for (uint32_t i = 0; i < activeCount; ++i)
		{
			if (f[i] > maxVal) { maxVal = f[i]; maxIdx = i; }
			q[i] = static_cast<uint8_t>(std::floor(f[i] * 255.0f));
			sumQ += q[i];
		}
		const int diff = 255 - sumQ;
		q[maxIdx] = static_cast<uint8_t>(std::clamp(static_cast<int>(q[maxIdx]) + diff, 0, 255));

		std::array<uint8_t, 4> w0{ q[0], q[1], q[2], q[3] };
		std::array<uint8_t, 4> w1{ q[4], q[5], q[6], q[7] };
		const uint8_t painted = 1;
		SyncSharedSampleToTouchingChunks(gx, gz, GetHeightCm(gx, gz), &w0, &w1, &painted);
	}

	TerrainPbrSample TerrainSurfaceV2::EvaluatePBRSurfaceAt(float localX, float localZ) const
	{
		TerrainPbrSample out;
		const float fx = std::clamp(localX / Spacing, 0.0f, static_cast<float>(TotalCellsX()));
		const float fz = std::clamp(localZ / Spacing, 0.0f, static_cast<float>(TotalCellsZ()));
		const int32_t gx = static_cast<int32_t>(std::lround(fx));
		const int32_t gz = static_cast<int32_t>(std::lround(fz));
		out.WorldNormal = ComputeSeamlessNormal(gx, gz);
		out.IsPainted = IsPaintedSample(gx, gz);

		const auto weights = GetLayerWeights(gx, gz);
		const uint32_t count = EightLayerMode ? 8u : 4u;
		glm::vec3 linAlbedo(0.0f);
		float rough = 0.0f;
		float wSum = 0.0f;
		for (uint32_t i = 0; i < count; ++i)
		{
			const float w = weights[i] / 255.0f;
			if (w <= 0.0f) continue;
			const auto& layer = Layers[i];
			linAlbedo += glm::vec3(SrgbToLinear(layer.DefaultAlbedo.r),
				SrgbToLinear(layer.DefaultAlbedo.g), SrgbToLinear(layer.DefaultAlbedo.b)) * w;
			rough += layer.DefaultRoughness * w;
			wSum += w;
		}
		if (wSum > 1e-5f)
		{
			out.LinearAlbedo = linAlbedo / wSum;
			out.Roughness = rough / wSum;
		}
		return out;
	}

	glm::vec3 TerrainSurfaceV2::ComputeSeamlessNormal(int32_t gx, int32_t gz) const
	{
		const int32_t maxX = static_cast<int32_t>(TotalCellsX());
		const int32_t maxZ = static_cast<int32_t>(TotalCellsZ());
		const float hL = GetHeightMeters(gx - 1, gz);
		const float hR = GetHeightMeters(gx + 1, gz);
		const float hD = GetHeightMeters(gx, gz - 1);
		const float hU = GetHeightMeters(gx, gz + 1);
		const float spanX = Spacing * ((gx <= 0 || gx >= maxX) ? 1.0f : 2.0f);
		const float spanZ = Spacing * ((gz <= 0 || gz >= maxZ) ? 1.0f : 2.0f);
		return glm::normalize(glm::vec3((hL - hR) / spanX, 1.0f, (hD - hU) / spanZ));
	}

	void TerrainSurfaceV2::BeginStroke()
	{
		if (m_StrokeActive)
			return;
		m_StrokeSnapshot = Chunks;
		m_StrokeActive = true;
	}

	bool TerrainSurfaceV2::StampStroke(TerrainSurfaceData::Brush brush, glm::vec2 center, float radius,
		float strength, float targetHeight, uint32_t layerIndex, bool secondaryInvert)
	{
		if (!m_StrokeActive)
			BeginStroke();
		if (radius < Spacing || strength <= 0.0f || strength > 1.0f || !std::isfinite(targetHeight))
			return false;

		if (brush == TerrainSurfaceData::Holes)
		{
			const int32_t x0 = std::max<int32_t>(0, static_cast<int32_t>(std::floor((center.x - radius) / Spacing)));
			const int32_t z0 = std::max<int32_t>(0, static_cast<int32_t>(std::floor((center.y - radius) / Spacing)));
			const int32_t x1 = std::min<int32_t>(static_cast<int32_t>(TotalCellsX()) - 1, static_cast<int32_t>(std::ceil((center.x + radius) / Spacing)));
			const int32_t z1 = std::min<int32_t>(static_cast<int32_t>(TotalCellsZ()) - 1, static_cast<int32_t>(std::ceil((center.y + radius) / Spacing)));
			bool changed = false;
			for (int32_t cz = z0; cz <= z1; ++cz)
			{
				for (int32_t cx = x0; cx <= x1; ++cx)
				{
					const glm::vec2 cc((cx + 0.5f) * Spacing, (cz + 0.5f) * Spacing);
					if (glm::length(cc - center) >= radius) continue;
					const bool wantHole = !secondaryInvert;
					if (IsHoleCell(cx, cz) != wantHole)
					{
						SetHoleCell(cx, cz, wantHole);
						changed = true;
					}
				}
			}
			return changed;
		}

		const int32_t x0 = std::max<int32_t>(0, static_cast<int32_t>(std::floor((center.x - radius) / Spacing)));
		const int32_t z0 = std::max<int32_t>(0, static_cast<int32_t>(std::floor((center.y - radius) / Spacing)));
		const int32_t x1 = std::min<int32_t>(static_cast<int32_t>(TotalCellsX()), static_cast<int32_t>(std::ceil((center.x + radius) / Spacing)));
		const int32_t z1 = std::min<int32_t>(static_cast<int32_t>(TotalCellsZ()), static_cast<int32_t>(std::ceil((center.y + radius) / Spacing)));

		std::vector<uint16_t> smoothBefore;
		const int32_t wSpan = x1 - x0 + 3;
		const int32_t hSpan = z1 - z0 + 3;
		if (brush == TerrainSurfaceData::Smooth && wSpan > 0 && hSpan > 0)
		{
			smoothBefore.resize(static_cast<size_t>(wSpan) * hSpan);
			for (int32_t z = z0 - 1; z <= z1 + 1; ++z)
				for (int32_t x = x0 - 1; x <= x1 + 1; ++x)
					smoothBefore[static_cast<size_t>(z - (z0 - 1)) * wSpan + (x - (x0 - 1))] = GetHeightCm(x, z);
		}

		bool changed = false;
		for (int32_t gz = z0; gz <= z1; ++gz)
		{
			for (int32_t gx = x0; gx <= x1; ++gx)
			{
				const float d = glm::length(glm::vec2(gx, gz) * Spacing - center) / radius;
				if (d >= 1.0f) continue;
				const float w = (1.0f - glm::smoothstep(0.32f, 1.0f, d)) * strength;
				if (brush == TerrainSurfaceData::Paint)
				{
					PaintLayerWeight(gx, gz, layerIndex, w);
					changed = true;
				}
				else
				{
					const uint16_t oldCm = GetHeightCm(gx, gz);
					float h = oldCm * 0.01f;
					if (brush == TerrainSurfaceData::SetHeight)
						h = std::lerp(h, std::clamp(targetHeight, 0.0f, MaxHeightMeters()), w);
					else if (brush == TerrainSurfaceData::RaiseLower)
						h += (secondaryInvert ? -1.0f : 1.0f) * w * radius * 0.18f;
					else if (brush == TerrainSurfaceData::Smooth)
					{
						int sum = 0;
						for (int dz = -1; dz <= 1; ++dz)
							for (int dx = -1; dx <= 1; ++dx)
								sum += smoothBefore[static_cast<size_t>(gz + dz - (z0 - 1)) * wSpan + (gx + dx - (x0 - 1))];
						h = std::lerp(h, sum / 900.0f, w);
					}
					const uint16_t nextCm = static_cast<uint16_t>(std::lround(std::clamp(h, 0.0f, MaxHeightMeters()) * 100.0f));
					if (nextCm != oldCm)
					{
						SetHeightCm(gx, gz, nextCm);
						changed = true;
					}
				}
			}
		}
		return changed;
	}

	bool TerrainSurfaceV2::EndStroke(bool cancel)
	{
		if (!m_StrokeActive)
			return false;
		m_StrokeActive = false;
		if (cancel)
		{
			Chunks = std::move(m_StrokeSnapshot);
			m_StrokeSnapshot.clear();
			return false;
		}
		TerrainStrokeUndoRecord record;
		for (size_t i = 0; i < Chunks.size() && i < m_StrokeSnapshot.size(); ++i)
		{
			const uint64_t newHash = Chunks[i].ComputeChecksum();
			if (newHash != m_StrokeSnapshot[i].Checksum)
			{
				Chunks[i].Version++;
				Chunks[i].Checksum = newHash;
				record.Chunks.push_back({ i, m_StrokeSnapshot[i], Chunks[i] });
			}
		}
		m_StrokeSnapshot.clear();
		if (record.Chunks.empty())
			return false;
		if (m_UndoStack.size() >= 32)
			m_UndoStack.erase(m_UndoStack.begin());
		m_UndoStack.push_back(std::move(record));
		m_RedoStack.clear();
		return true;
	}

	bool TerrainSurfaceV2::Undo()
	{
		if (m_StrokeActive || m_UndoStack.empty())
			return false;
		TerrainStrokeUndoRecord rec = std::move(m_UndoStack.back());
		m_UndoStack.pop_back();
		for (const auto& delta : rec.Chunks)
			if (delta.ChunkIndex < Chunks.size())
				Chunks[delta.ChunkIndex] = delta.Before;
		m_RedoStack.push_back(std::move(rec));
		return true;
	}

	bool TerrainSurfaceV2::Redo()
	{
		if (m_StrokeActive || m_RedoStack.empty())
			return false;
		TerrainStrokeUndoRecord rec = std::move(m_RedoStack.back());
		m_RedoStack.pop_back();
		for (const auto& delta : rec.Chunks)
			if (delta.ChunkIndex < Chunks.size())
				Chunks[delta.ChunkIndex] = delta.After;
		m_UndoStack.push_back(std::move(rec));
		return true;
	}

	TerrainNeighborCompatibility TerrainSurfaceV2::CheckNeighborStitchCompatibility(
		const TerrainSurfaceV2& a, const TerrainSurfaceV2& b, int edgeFromA)
	{
		if (std::abs(a.Spacing - b.Spacing) > 1e-4f)
			return { false, "Sampling spacing mismatch between neighboring terrains." };
		const bool eastWest = (edgeFromA == 2 || edgeFromA == 3);
		if (eastWest)
		{
			if (a.TotalCellsZ() != b.TotalCellsZ())
				return { false, "Shared Z cell count mismatch for East/West neighbor." };
			const float expectedX = (edgeFromA == 3) ? (a.LocalOrigin.x + a.TotalWidthX()) : (a.LocalOrigin.x - b.TotalWidthX());
			if (std::abs(b.LocalOrigin.x - expectedX) > 1e-3f || std::abs(b.LocalOrigin.z - a.LocalOrigin.z) > 1e-3f)
				return { false, "Neighbor origin is not aligned with shared boundary." };
		}
		else
		{
			if (a.TotalCellsX() != b.TotalCellsX())
				return { false, "Shared X cell count mismatch for North/South neighbor." };
			const float expectedZ = (edgeFromA == 1) ? (a.LocalOrigin.z + a.TotalWidthZ()) : (a.LocalOrigin.z - b.TotalWidthZ());
			if (std::abs(b.LocalOrigin.z - expectedZ) > 1e-3f || std::abs(b.LocalOrigin.x - a.LocalOrigin.x) > 1e-3f)
				return { false, "Neighbor origin is not aligned with shared boundary." };
		}
		return { true, {} };
	}

	bool TerrainSurfaceV2::StitchNeighborEdge(TerrainSurfaceV2& owner, TerrainSurfaceV2& neighbor, int edgeFromOwner)
	{
		if (!CheckNeighborStitchCompatibility(owner, neighbor, edgeFromOwner).Compatible)
			return false;
		if (edgeFromOwner == 3) // East: owner's maxX -> neighbor's x=0
		{
			const int32_t ox = static_cast<int32_t>(owner.TotalCellsX());
			for (int32_t gz = 0; gz <= static_cast<int32_t>(owner.TotalCellsZ()); ++gz)
				neighbor.SetHeightCm(0, gz, owner.GetHeightCm(ox, gz));
		}
		else if (edgeFromOwner == 2) // West: owner's x=0 -> neighbor's maxX
		{
			const int32_t nx = static_cast<int32_t>(neighbor.TotalCellsX());
			for (int32_t gz = 0; gz <= static_cast<int32_t>(owner.TotalCellsZ()); ++gz)
				neighbor.SetHeightCm(nx, gz, owner.GetHeightCm(0, gz));
		}
		else if (edgeFromOwner == 1) // South: owner's maxZ -> neighbor's z=0
		{
			const int32_t oz = static_cast<int32_t>(owner.TotalCellsZ());
			for (int32_t gx = 0; gx <= static_cast<int32_t>(owner.TotalCellsX()); ++gx)
				neighbor.SetHeightCm(gx, 0, owner.GetHeightCm(gx, oz));
		}
		else // North: owner's z=0 -> neighbor's maxZ
		{
			const int32_t nz = static_cast<int32_t>(neighbor.TotalCellsZ());
			for (int32_t gx = 0; gx <= static_cast<int32_t>(owner.TotalCellsX()); ++gx)
				neighbor.SetHeightCm(gx, nz, owner.GetHeightCm(gx, 0));
		}
		return true;
	}

	std::vector<TerrainSurfaceV2::ChunkMetrics> TerrainSurfaceV2::BuildChunkMetrics() const
	{
		std::vector<ChunkMetrics> result;
		result.reserve(Chunks.size());
		for (const auto& chunk : Chunks)
		{
			auto& metrics = result.emplace_back();
			const auto [lo, hi] = std::minmax_element(chunk.HeightsCm.begin(), chunk.HeightsCm.end());
			const float width = ChunkCells * Spacing;
			metrics.Min = LocalOrigin + glm::vec3(chunk.ChunkX * width, *lo * .01f, chunk.ChunkZ * width);
			metrics.Max = LocalOrigin + glm::vec3((chunk.ChunkX + 1) * width, *hi * .01f, (chunk.ChunkZ + 1) * width);
			if (chunk.HasAnyHole()) continue;
			auto height = [&](uint32_t x, uint32_t z) { return float(chunk.HeightsCm[z * chunk.Side + x]); };
			for (uint32_t level = 1; level <= MaxLodLevel; ++level)
			{
				const uint32_t step = 1u << level;
				if (ChunkCells % step) break;
				metrics.MaxLevel = level;
				float worst = 0;
				for (uint32_t z = 0; z <= ChunkCells; ++z)
				for (uint32_t x = 0; x <= ChunkCells; ++x)
				{
					const uint32_t i = std::min(x / step * step, ChunkCells - step);
					const uint32_t j = std::min(z / step * step, ChunkCells - step);
					const float u = float(x - i) / step, v = float(z - j) / step;
					// Same anti-diagonal as BuildChunkMeshLOD, not a bilinear patch.
					const float a = height(i, j), b = height(i, j + step);
					const float c = height(i + step, j), d = height(i + step, j + step);
					const float y = u + v <= 1 ? a + u * (c - a) + v * (b - a)
						: d + (1 - u) * (b - d) + (1 - v) * (c - d);
					worst = std::max(worst, std::abs(y - height(x, z)));
				}
				metrics.ErrorsMeters[level - 1] = worst * .01f;
			}
		}
		return result;
	}

	uint32_t TerrainSurfaceV2::SelectChunkLOD(const ChunkMetrics& chunk, float pixelsPerMeter, uint32_t currentLod)
	{
		if (!std::isfinite(pixelsPerMeter) || pixelsPerMeter <= 0) return 0;
		const uint32_t limit = std::min(chunk.MaxLevel, MaxLodLevel);
		uint32_t lod = std::min(currentLod, limit);
		while (lod && chunk.ErrorsMeters[lod - 1] * pixelsPerMeter > 2.f) --lod;
		while (lod < limit && chunk.ErrorsMeters[lod] * pixelsPerMeter < 1.4f) ++lod;
		return lod;
	}

	uint32_t TerrainSurfaceV2::SelectChunkLOD(float screenErrorPx, uint32_t currentLod,
		const std::array<float, MaxLodLevel>& enterThresholds,
		const std::array<float, MaxLodLevel>& exitThresholds)
	{
		uint32_t lod = std::min(currentLod, MaxLodLevel);
		if (!std::isfinite(screenErrorPx) || screenErrorPx < 0) return 0;
		if (lod > 0 && screenErrorPx > exitThresholds[lod - 1]) return lod - 1;
		if (lod < MaxLodLevel && screenErrorPx < enterThresholds[lod]) return lod + 1;
		return lod;
	}

	void TerrainSurfaceV2::EnforceNeighborLodDelta(std::vector<uint32_t>& chunkLods) const
	{
		if (chunkLods.size() != Chunks.size())
			return;
		// Lock hole-containing chunks at LOD 0 first.
		for (size_t i = 0; i < Chunks.size(); ++i)
			if (Chunks[i].HasAnyHole())
				chunkLods[i] = 0;

		bool changed = true;
		while (changed)
		{
			changed = false;
			for (uint32_t cz = 0; cz < ChunksZ; ++cz)
			{
				for (uint32_t cx = 0; cx < ChunksX; ++cx)
				{
					const size_t idx = ChunkIndex(cx, cz);
					const uint32_t cur = chunkLods[idx];
					const int dirs[4][2] = { { 0, -1 }, { 0, 1 }, { -1, 0 }, { 1, 0 } };
					for (const auto& d : dirs)
					{
						const int nx = static_cast<int>(cx) + d[0];
						const int nz = static_cast<int>(cz) + d[1];
						if (nx < 0 || nz < 0 || nx >= static_cast<int>(ChunksX) || nz >= static_cast<int>(ChunksZ))
							continue;
						const uint32_t nLod = chunkLods[ChunkIndex(static_cast<uint32_t>(nx), static_cast<uint32_t>(nz))];
						if (cur > nLod + 1)
						{
							chunkLods[idx] = nLod + 1;
							changed = true;
						}
					}
				}
			}
		}
	}

	void TerrainSurfaceV2::BuildChunkMeshLOD(uint32_t chunkX, uint32_t chunkZ, uint32_t requestedLod,
		uint8_t stitchMask, std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const
	{
		outVertices.clear();
		outIndices.clear();
		if (chunkX >= ChunksX || chunkZ >= ChunksZ)
			return;

		const auto& chunk = Chunks[ChunkIndex(chunkX, chunkZ)];
		if (chunk.IsAllHoles())
			return; // Never produce empty/degenerate geometry for an all-hole chunk.

		// Hole-containing chunks stay at full LOD 0 to preserve exact hole borders.
		uint32_t lod = chunk.HasAnyHole() ? 0u : std::min(requestedLod, MaxLodLevel);
		while (lod && ChunkCells % (1u << lod)) --lod;
		const uint32_t step = 1u << lod;
		const uint32_t baseGx = chunkX * ChunkCells;
		const uint32_t baseGz = chunkZ * ChunkCells;
		const float invW = 1.0f / static_cast<float>(TotalCellsX());
		const float invH = 1.0f / static_cast<float>(TotalCellsZ());

		const uint32_t side = chunk.Side;
		outVertices.reserve(static_cast<size_t>(side) * side);
		for (uint32_t lz = 0; lz < side; ++lz)
		{
			for (uint32_t lx = 0; lx < side; ++lx)
			{
				const int32_t gx = static_cast<int32_t>(baseGx + lx);
				const int32_t gz = static_cast<int32_t>(baseGz + lz);
				const glm::vec3 pos = LocalOrigin + glm::vec3(gx * Spacing, GetHeightMeters(gx, gz), gz * Spacing);
				const glm::vec3 norm = ComputeSeamlessNormal(gx, gz);
				outVertices.emplace_back(pos, norm,
					glm::vec2(gx * invW, 1.0f - gz * invH),
					glm::vec4(1, 0, 0, 1),
					glm::vec2(gx * invW, gz * invH));
			}
		}

		auto vIdx = [side](uint32_t x, uint32_t z) -> uint32_t { return z * side + x; };
		auto snapEdge = [&](uint32_t& x, uint32_t& z) {
			const uint32_t coarse = step * 2;
			if ((stitchMask & TerrainStitchNorth) && z == 0 && (x % coarse) != 0) x -= step;
			if ((stitchMask & TerrainStitchSouth) && z == ChunkCells && (x % coarse) != 0) x -= step;
			if ((stitchMask & TerrainStitchWest)  && x == 0 && (z % coarse) != 0) z -= step;
			if ((stitchMask & TerrainStitchEast)  && x == ChunkCells && (z % coarse) != 0) z -= step;
		};

		for (uint32_t lz = 0; lz < ChunkCells; lz += step)
		{
			for (uint32_t lx = 0; lx < ChunkCells; lx += step)
			{
				if (lod == 0 && chunk.IsHole(lx, lz))
					continue;
				uint32_t x0 = lx, z0 = lz;
				uint32_t x1 = lx + step, z1 = lz;
				uint32_t x2 = lx, z2 = lz + step;
				uint32_t x3 = lx + step, z3 = lz + step;
				if (stitchMask != TerrainStitchNone)
				{
					snapEdge(x0, z0); snapEdge(x1, z1);
					snapEdge(x2, z2); snapEdge(x3, z3);
				}
				const uint32_t a = vIdx(x0, z0);
				const uint32_t c = vIdx(x1, z1);
				const uint32_t b = vIdx(x2, z2);
				const uint32_t d = vIdx(x3, z3);
				if (a != b && b != c && a != c)
					outIndices.insert(outIndices.end(), { a, b, c });
				if (c != b && b != d && c != d)
					outIndices.insert(outIndices.end(), { c, b, d });
			}
		}
	}

	void TerrainSurfaceV2::BuildFullCollisionMesh(std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const
	{
		outVertices.clear();
		outIndices.clear();
		const uint32_t sx = TotalSamplesX();
		const uint32_t sz = TotalSamplesZ();
		const float invW = 1.0f / static_cast<float>(TotalCellsX());
		const float invH = 1.0f / static_cast<float>(TotalCellsZ());
		outVertices.reserve(static_cast<size_t>(sx) * sz);
		for (uint32_t gz = 0; gz < sz; ++gz)
		{
			for (uint32_t gx = 0; gx < sx; ++gx)
			{
				const glm::vec3 pos = LocalOrigin + glm::vec3(gx * Spacing, GetHeightMeters(static_cast<int32_t>(gx), static_cast<int32_t>(gz)), gz * Spacing);
				const glm::vec3 norm = ComputeSeamlessNormal(static_cast<int32_t>(gx), static_cast<int32_t>(gz));
				outVertices.emplace_back(pos, norm,
					glm::vec2(gx * invW, 1.0f - gz * invH),
					glm::vec4(1, 0, 0, 1),
					glm::vec2(gx * invW, gz * invH));
			}
		}
		for (uint32_t cz = 0; cz < TotalCellsZ(); ++cz)
		{
			for (uint32_t cx = 0; cx < TotalCellsX(); ++cx)
			{
				if (IsHoleCell(static_cast<int32_t>(cx), static_cast<int32_t>(cz)))
					continue;
				const uint32_t a = cz * sx + cx;
				const uint32_t b = a + sx;
				outIndices.insert(outIndices.end(), { a, b, a + 1, a + 1, b, b + 1 });
			}
		}
	}

	void TerrainSurfaceV2::BuildStitchedLodMesh(const std::vector<uint32_t>& chunkLods,
		std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const
	{
		outVertices.clear();
		outIndices.clear();
		std::vector<uint32_t> clamped(Chunks.size(), 0u);
		for (size_t i = 0; i < std::min(chunkLods.size(), clamped.size()); ++i)
			clamped[i] = std::min(chunkLods[i], MaxLodLevel);
		EnforceNeighborLodDelta(clamped);

		std::vector<Vertex> chunkVerts;
		std::vector<uint32_t> chunkIdx;
		for (uint32_t cz = 0; cz < ChunksZ; ++cz)
		{
			for (uint32_t cx = 0; cx < ChunksX; ++cx)
			{
				const uint32_t lod = clamped[ChunkIndex(cx, cz)];
				uint8_t stitch = TerrainStitchNone;
				if (cz > 0 && clamped[ChunkIndex(cx, cz - 1)] > lod) stitch |= TerrainStitchNorth;
				if (cz + 1 < ChunksZ && clamped[ChunkIndex(cx, cz + 1)] > lod) stitch |= TerrainStitchSouth;
				if (cx > 0 && clamped[ChunkIndex(cx - 1, cz)] > lod) stitch |= TerrainStitchWest;
				if (cx + 1 < ChunksX && clamped[ChunkIndex(cx + 1, cz)] > lod) stitch |= TerrainStitchEast;
				BuildChunkMeshLOD(cx, cz, lod, stitch, chunkVerts, chunkIdx);
				const uint32_t base = static_cast<uint32_t>(outVertices.size());
				outVertices.insert(outVertices.end(), chunkVerts.begin(), chunkVerts.end());
				outIndices.reserve(outIndices.size() + chunkIdx.size());
				for (uint32_t idx : chunkIdx)
					outIndices.push_back(base + idx);
			}
		}
	}

	std::string TerrainSurfaceV2::ExportObj(const std::vector<uint32_t>* chunkLods) const
	{
		std::vector<Vertex> vertices;
		std::vector<uint32_t> indices;
		if (chunkLods && !chunkLods->empty())
			BuildStitchedLodMesh(*chunkLods, vertices, indices);
		else
			BuildFullCollisionMesh(vertices, indices);

		std::ostringstream out;
		out.imbue(std::locale::classic());
		out << std::setprecision(8);
		for (const auto& v : vertices)
		{
			out << "v " << v.Position.x << " " << v.Position.y << " " << v.Position.z << "\n"
				<< "vn " << v.Normal.x << " " << v.Normal.y << " " << v.Normal.z << "\n"
				<< "vt " << v.TexCoord.x << " " << v.TexCoord.y << "\n";
		}
		for (size_t i = 0; i < indices.size(); ++i)
		{
			const uint32_t j = indices[i] + 1;
			out << (i % 3 ? " " : "f ") << j << "/" << j << "/" << j;
			if (i % 3 == 2) out << "\n";
		}
		return out.str();
	}

	std::vector<uint8_t> TerrainSurfaceV2::BuildCompositeAlbedoPng(bool linearPreview) const
	{
		const uint32_t cellsX = TotalCellsX();
		const uint32_t cellsZ = TotalCellsZ();
		const uint32_t texW = std::clamp(cellsX * 4u, 64u, 1024u);
		const uint32_t texH = std::clamp(cellsZ * 4u, 64u, 1024u);
		const uint32_t layerCount = EightLayerMode ? 8u : 4u;
		std::vector<uint8_t> pixels(static_cast<size_t>(texW) * texH * 4u, 255u);

		auto toByte = [&](float srgb) -> uint8_t {
			const float c = std::clamp(srgb, 0.0f, 1.0f);
			const float v = linearPreview
				? (c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f))
				: c;
			return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
		};

		for (uint32_t z = 0; z < texH; ++z)
		{
			const float fz = (static_cast<float>(z) + 0.5f) / static_cast<float>(texH) * static_cast<float>(cellsZ);
			const int32_t z0 = std::clamp<int32_t>(static_cast<int32_t>(std::floor(fz)), 0, static_cast<int32_t>(cellsZ));
			const int32_t z1 = std::min<int32_t>(z0 + 1, static_cast<int32_t>(cellsZ));
			const float tz = fz - static_cast<float>(z0);

			for (uint32_t x = 0; x < texW; ++x)
			{
				const float fx = (static_cast<float>(x) + 0.5f) / static_cast<float>(texW) * static_cast<float>(cellsX);
				const int32_t x0 = std::clamp<int32_t>(static_cast<int32_t>(std::floor(fx)), 0, static_cast<int32_t>(cellsX));
				const int32_t x1 = std::min<int32_t>(x0 + 1, static_cast<int32_t>(cellsX));
				const float tx = fx - static_cast<float>(x0);

				const bool painted = IsPaintedSample(x0, z0) || IsPaintedSample(x1, z0)
					|| IsPaintedSample(x0, z1) || IsPaintedSample(x1, z1);
				glm::vec3 rgb(0.0f);
				if (!painted)
				{
					const float gray = (((x / 4u + z / 4u) & 1u) ? 158.0f : 190.0f) / 255.0f;
					rgb = glm::vec3(gray);
				}
				else
				{
					const auto w00 = GetLayerWeights(x0, z0);
					const auto w10 = GetLayerWeights(x1, z0);
					const auto w01 = GetLayerWeights(x0, z1);
					const auto w11 = GetLayerWeights(x1, z1);
					float sumW = 0.0f;
					for (uint32_t li = 0; li < layerCount; ++li)
					{
						const float a = glm::mix(static_cast<float>(w00[li]), static_cast<float>(w10[li]), tx);
						const float b = glm::mix(static_cast<float>(w01[li]), static_cast<float>(w11[li]), tx);
						const float w = glm::mix(a, b, tz) / 255.0f;
						if (w <= 1e-5f) continue;
						rgb += Layers[li].DefaultAlbedo * w;
						sumW += w;
					}
					if (sumW > 1e-5f) rgb /= sumW;
					else rgb = Layers[0].DefaultAlbedo;
				}
				const size_t px = (static_cast<size_t>(z) * texW + x) * 4u;
				pixels[px + 0] = toByte(rgb.r);
				pixels[px + 1] = toByte(rgb.g);
				pixels[px + 2] = toByte(rgb.b);
				pixels[px + 3] = 255u;
			}
		}
		return EncodePngRGBA(static_cast<int>(texW), static_cast<int>(texH), pixels);
	}

	TerrainRaycastHit TerrainSurfaceV2::Raycast(const glm::vec3& rayOrigin, const glm::vec3& rayDir,
		float maxDistance, bool ignoreHoles) const
	{
		TerrainRaycastHit result;
		const float dirLen = glm::length(rayDir);
		if (dirLen <= 1e-6f || maxDistance <= 0.0f)
			return result;
		const glm::vec3 o = rayOrigin - LocalOrigin;
		const glm::vec3 d = rayDir / dirLen;

		float enter = 0.0f, exitT = maxDistance;
		const float widths[2] = { TotalWidthX(), TotalWidthZ() };
		const int axes[2] = { 0, 2 };
		for (int i = 0; i < 2; ++i)
		{
			const int axis = axes[i];
			if (std::abs(d[axis]) < 1e-8f)
			{
				if (o[axis] < 0.0f || o[axis] > widths[i]) return result;
				continue;
			}
			const float tA = -o[axis] / d[axis];
			const float tB = (widths[i] - o[axis]) / d[axis];
			enter = std::max(enter, std::min(tA, tB));
			exitT = std::min(exitT, std::max(tA, tB));
		}
		if (enter > exitT)
			return result;

		const glm::vec3 start = o + d * enter;
		int32_t cx = std::clamp<int32_t>(static_cast<int32_t>(std::floor(start.x / Spacing)), 0, static_cast<int32_t>(TotalCellsX()) - 1);
		int32_t cz = std::clamp<int32_t>(static_cast<int32_t>(std::floor(start.z / Spacing)), 0, static_cast<int32_t>(TotalCellsZ()) - 1);
		const int32_t maxSteps = static_cast<int32_t>(2 * (TotalSamplesX() + TotalSamplesZ()));

		auto posOf = [&](int32_t gx, int32_t gz) {
			return glm::vec3(gx * Spacing, GetHeightMeters(gx, gz), gz * Spacing);
		};
		auto hitTri = [&](const glm::vec3& v0, const glm::vec3& v1, const glm::vec3& v2, glm::vec3& outN) -> float {
			const glm::vec3 e1 = v1 - v0;
			const glm::vec3 e2 = v2 - v0;
			const glm::vec3 p = glm::cross(d, e2);
			const float det = glm::dot(e1, p);
			if (std::abs(det) < 1e-7f) return 1e30f;
			const float invDet = 1.0f / det;
			const glm::vec3 tv = o - v0;
			const float u = glm::dot(tv, p) * invDet;
			if (u < -1e-4f || u > 1.0001f) return 1e30f;
			const glm::vec3 q = glm::cross(tv, e1);
			const float v = glm::dot(d, q) * invDet;
			if (v < -1e-4f || u + v > 1.0001f) return 1e30f;
			const float t = glm::dot(e2, q) * invDet;
			if (t < 0.0f || t > exitT + 1e-3f) return 1e30f;
			outN = glm::normalize(glm::cross(e1, e2));
			return t;
		};

		for (int32_t step = 0; step < maxSteps && cx >= 0 && cz >= 0
			&& cx < static_cast<int32_t>(TotalCellsX()) && cz < static_cast<int32_t>(TotalCellsZ()); ++step)
		{
			if (ignoreHoles || !IsHoleCell(cx, cz))
			{
				const glm::vec3 a = posOf(cx, cz);
				const glm::vec3 b = posOf(cx, cz + 1);
				const glm::vec3 c = posOf(cx + 1, cz);
				const glm::vec3 e = posOf(cx + 1, cz + 1);
				glm::vec3 n1(0, 1, 0), n2(0, 1, 0);
				const float t1 = hitTri(a, b, c, n1);
				const float t2 = hitTri(c, b, e, n2);
				const float tBest = std::min(t1, t2);
				if (tBest < 1e29f)
				{
					result.Hit = true;
					result.Distance = tBest;
					result.Point = LocalOrigin + o + d * tBest;
					result.Normal = (t1 <= t2) ? n1 : n2;
					result.CellX = cx;
					result.CellZ = cz;
					return result;
				}
			}
			const float tx = std::abs(d.x) < 1e-8f ? 1e30f : (((cx + (d.x > 0.0f ? 1 : 0)) * Spacing) - o.x) / d.x;
			const float tz = std::abs(d.z) < 1e-8f ? 1e30f : (((cz + (d.z > 0.0f ? 1 : 0)) * Spacing) - o.z) / d.z;
			if (std::min(tx, tz) > exitT) break;
			if (tx <= tz) cx += (d.x > 0.0f ? 1 : -1);
			if (tz <= tx) cz += (d.z > 0.0f ? 1 : -1);
		}
		return result;
	}

	std::vector<AssetHandle> TerrainSurfaceV2::CollectReferencedAssets() const
	{
		std::vector<AssetHandle> handles;
		for (const auto& layer : Layers)
		{
			if (static_cast<uint64_t>(layer.Albedo) != 0) handles.push_back(layer.Albedo);
			if (static_cast<uint64_t>(layer.Normal) != 0) handles.push_back(layer.Normal);
			if (static_cast<uint64_t>(layer.Roughness) != 0) handles.push_back(layer.Roughness);
		}
		return handles;
	}

	bool TerrainSurfaceV2::SaveToDirectory(const std::filesystem::path& dir, std::string* outError)
	{
		std::error_code ec;
		std::filesystem::create_directories(dir, ec);
		const auto manifest = dir / "manifest.tcs2";
		if (std::filesystem::exists(manifest, ec))
		{
			try
			{
				if (YAML::LoadFile(manifest.string())["manifestVersion"].as<uint32_t>() != ManifestVersion)
				{
					if (outError) *outError = "Terrain version changed on disk. Reload before saving.";
					return false;
				}
			}
			catch (const YAML::Exception& e)
			{
				if (outError) *outError = e.what();
				return false;
			}
		}
		if (ec || ManifestVersion == UINT32_MAX)
		{
			if (outError) *outError = ec ? ec.message() : "Terrain version exhausted.";
			return false;
		}
		const uint32_t nextVersion = ManifestVersion + 1;
		const std::filesystem::path versionDir = dir / ("v" + std::to_string(nextVersion));
		std::filesystem::create_directories(versionDir, ec);

		for (auto& chunk : Chunks)
		{
			chunk.Checksum = chunk.ComputeChecksum();
			std::vector<uint8_t> blob;
			auto append = [&](const void* p, size_t n) {
				const auto* b = static_cast<const uint8_t*>(p);
				blob.insert(blob.end(), b, b + n);
			};
			const char magic[4] = { 'T', 'C', 'C', '2' };
			append(magic, 4);
			append(&chunk.Cells, sizeof(chunk.Cells));
			append(&chunk.Version, sizeof(chunk.Version));
			append(&chunk.Checksum, sizeof(chunk.Checksum));
			append(chunk.HeightsCm.data(), chunk.HeightsCm.size() * sizeof(uint16_t));
			append(chunk.Weights0.data(), chunk.Weights0.size() * 4);
			append(chunk.Weights1.data(), chunk.Weights1.size() * 4);
			append(chunk.PaintedFlags.data(), chunk.PaintedFlags.size());
			append(chunk.HolesBitmap.data(), chunk.HolesBitmap.size());

			const std::filesystem::path chunkPath = versionDir / ("chunk_" + std::to_string(chunk.ChunkX) + "_" + std::to_string(chunk.ChunkZ) + ".tcc2");
			if (!WriteBytesAtomically(chunkPath, blob.data(), blob.size(), outError))
				return false;
		}

		// Atomic manifest swap only AFTER every chunk blob has been written & checksummed.
		YAML::Emitter out;
		out << YAML::BeginMap;
		out << YAML::Key << "format" << YAML::Value << "TCS2";
		out << YAML::Key << "schema" << YAML::Value << SchemaVersion;
		out << YAML::Key << "manifestVersion" << YAML::Value << nextVersion;
		out << YAML::Key << "localOrigin" << YAML::Value << YAML::Flow << YAML::BeginSeq << LocalOrigin.x << LocalOrigin.y << LocalOrigin.z << YAML::EndSeq;
		out << YAML::Key << "spacing" << YAML::Value << Spacing;
		out << YAML::Key << "chunksX" << YAML::Value << ChunksX;
		out << YAML::Key << "chunksZ" << YAML::Value << ChunksZ;
		out << YAML::Key << "chunkCells" << YAML::Value << ChunkCells;
		out << YAML::Key << "heightLimitCm" << YAML::Value << HeightLimitCm;
		out << YAML::Key << "eightLayerMode" << YAML::Value << EightLayerMode;
		out << YAML::Key << "layers" << YAML::Value << YAML::BeginSeq;
		for (const auto& l : Layers)
		{
			out << YAML::BeginMap;
			out << YAML::Key << "name" << YAML::Value << l.Name;
			out << YAML::Key << "albedo" << YAML::Value << static_cast<uint64_t>(l.Albedo);
			out << YAML::Key << "normal" << YAML::Value << static_cast<uint64_t>(l.Normal);
			out << YAML::Key << "roughness" << YAML::Value << static_cast<uint64_t>(l.Roughness);
			out << YAML::Key << "tiling" << YAML::Value << l.TilingScale;
			out << YAML::Key << "defaultAlbedo" << YAML::Value << YAML::Flow << YAML::BeginSeq
				<< l.DefaultAlbedo.r << l.DefaultAlbedo.g << l.DefaultAlbedo.b << YAML::EndSeq;
			out << YAML::Key << "defaultRoughness" << YAML::Value << l.DefaultRoughness;
			out << YAML::EndMap;
		}
		out << YAML::EndSeq;
		out << YAML::Key << "chunks" << YAML::Value << YAML::BeginSeq;
		for (const auto& c : Chunks)
		{
			out << YAML::BeginMap;
			out << YAML::Key << "x" << YAML::Value << c.ChunkX;
			out << YAML::Key << "z" << YAML::Value << c.ChunkZ;
			out << YAML::Key << "version" << YAML::Value << c.Version;
			out << YAML::Key << "checksum" << YAML::Value << c.Checksum;
			out << YAML::EndMap;
		}
		out << YAML::EndSeq;
		out << YAML::EndMap;

		const std::string manifestStr = out.c_str();
		if (!WriteBytesAtomically(dir / "manifest.tcs2", manifestStr.data(), manifestStr.size(), outError))
			return false;
		ManifestVersion = nextVersion;
		return true;
	}

	bool TerrainSurfaceV2::LoadFromDirectory(const std::filesystem::path& dir, std::string* outError)
	{
		try
		{
			const std::filesystem::path manifestPath = dir / "manifest.tcs2";
			YAML::Node root = YAML::LoadFile(manifestPath.string());
			if (!root.IsMap() || !root["format"] || root["format"].as<std::string>() != "TCS2")
			{
				if (outError) *outError = "Invalid TCS2 manifest header.";
				return false;
			}
			const uint32_t manVer = root["manifestVersion"].as<uint32_t>();
			const uint32_t cxCount = root["chunksX"].as<uint32_t>();
			const uint32_t czCount = root["chunksZ"].as<uint32_t>();
			const uint32_t cCells = root["chunkCells"].as<uint32_t>();
			const float sp = root["spacing"].as<float>();
			const auto records = root["chunks"];
			if (root["schema"].as<uint32_t>() != SchemaVersion || !cxCount || !czCount || cCells < 8
				|| !std::isfinite(sp) || sp < .25f || !records.IsSequence()
				|| records.size() != uint64_t(cxCount) * czCount)
				throw std::runtime_error("Invalid TCS2 schema, dimensions or chunk count.");
			const auto versionDir = dir / ("v" + std::to_string(manVer));
			std::set<std::pair<uint32_t, uint32_t>> seen;
			for (const auto& cn : records)
			{
				const auto x = cn["x"].as<uint32_t>(), z = cn["z"].as<uint32_t>();
				if (x >= cxCount || z >= czCount || !seen.emplace(x, z).second)
					throw std::runtime_error("Invalid or duplicate TCS2 chunk coordinate.");
				const auto file = versionDir / ("chunk_" + std::to_string(x) + "_" + std::to_string(z) + ".tcc2");
				const uint64_t side = uint64_t(cCells) + 1;
				if (side > UINT32_MAX / side || std::filesystem::file_size(file) !=
					20 + side * side * 11 + (uint64_t(cCells) * cCells + 7) / 8)
					throw std::runtime_error("Invalid TCS2 chunk size: " + file.string());
			}

			TerrainSurfaceV2 loaded;
			loaded.Initialize(cxCount, czCount, cCells, sp);
			loaded.ManifestVersion = manVer;
			if (root["localOrigin"] && root["localOrigin"].size() == 3)
				loaded.LocalOrigin = { root["localOrigin"][0].as<float>(), root["localOrigin"][1].as<float>(), root["localOrigin"][2].as<float>() };
			if (root["heightLimitCm"]) loaded.HeightLimitCm = root["heightLimitCm"].as<uint16_t>();
			if (root["eightLayerMode"]) loaded.EightLayerMode = root["eightLayerMode"].as<bool>();

			if (root["layers"] && root["layers"].IsSequence())
			{
				size_t li = 0;
				for (const auto& ln : root["layers"])
				{
					if (li >= MaxLayers) break;
					if (ln["name"]) loaded.Layers[li].Name = ln["name"].as<std::string>();
					if (ln["albedo"]) loaded.Layers[li].Albedo = AssetHandle(ln["albedo"].as<uint64_t>());
					if (ln["normal"]) loaded.Layers[li].Normal = AssetHandle(ln["normal"].as<uint64_t>());
					if (ln["roughness"]) loaded.Layers[li].Roughness = AssetHandle(ln["roughness"].as<uint64_t>());
					if (ln["tiling"]) loaded.Layers[li].TilingScale = ln["tiling"].as<float>();
					if (ln["defaultAlbedo"] && ln["defaultAlbedo"].size() == 3)
						loaded.Layers[li].DefaultAlbedo = { ln["defaultAlbedo"][0].as<float>(), ln["defaultAlbedo"][1].as<float>(), ln["defaultAlbedo"][2].as<float>() };
					if (ln["defaultRoughness"]) loaded.Layers[li].DefaultRoughness = ln["defaultRoughness"].as<float>();
					++li;
				}
			}

			for (const auto& cn : records)
			{
				const int32_t x = cn["x"].as<int32_t>();
				const int32_t z = cn["z"].as<int32_t>();
				const uint64_t expectedChecksum = cn["checksum"].as<uint64_t>();
				const std::filesystem::path chunkPath = versionDir / ("chunk_" + std::to_string(x) + "_" + std::to_string(z) + ".tcc2");
				std::ifstream in(chunkPath, std::ios::binary);
				if (!in.is_open())
				{
					if (outError) *outError = "Missing TCS2 chunk file: " + chunkPath.string();
					return false;
				}
				std::vector<uint8_t> blob((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
				auto& chunk = loaded.Chunks[loaded.ChunkIndex(static_cast<uint32_t>(x), static_cast<uint32_t>(z))];
				const size_t sampleCount = static_cast<size_t>(chunk.Side) * chunk.Side;
				const size_t holeBytes = (static_cast<size_t>(chunk.Cells) * chunk.Cells + 7) / 8;
				const size_t expectedBytes = 4 + 4 + 4 + 8 + sampleCount * (2 + 4 + 4 + 1) + holeBytes;
				if (blob.size() != expectedBytes || blob[0] != 'T' || blob[1] != 'C' || blob[2] != 'C' || blob[3] != '2')
				{
					if (outError) *outError = "Corrupt TCS2 chunk header/size: " + chunkPath.string();
					return false;
				}
				size_t off = 4;
				auto read = [&](void* dst, size_t n) { std::memcpy(dst, blob.data() + off, n); off += n; };
				uint32_t fileCells = 0;
				uint64_t fileChecksum = 0;
				read(&fileCells, 4);
				read(&chunk.Version, 4);
				read(&fileChecksum, 8);
				if (fileCells != cCells || chunk.Version != cn["version"].as<uint32_t>())
					throw std::runtime_error("TCS2 chunk metadata mismatch: " + chunkPath.string());
				read(chunk.HeightsCm.data(), sampleCount * 2);
				read(chunk.Weights0.data(), sampleCount * 4);
				read(chunk.Weights1.data(), sampleCount * 4);
				read(chunk.PaintedFlags.data(), sampleCount);
				read(chunk.HolesBitmap.data(), holeBytes);
				chunk.Checksum = chunk.ComputeChecksum();
				if (chunk.Checksum != expectedChecksum || chunk.Checksum != fileChecksum)
				{
					if (outError) *outError = "TCS2 chunk checksum mismatch: " + chunkPath.string();
					return false;
				}
			}

			*this = std::move(loaded);
			return true;
		}
		catch (const std::exception& ex)
		{
			if (outError) *outError = ex.what();
			return false;
		}
	}

} // namespace TomCat
