#include "tcpch.h"
#include "TomCat/Scene/TerrainSurfaceV2.h"
#include "TomCat/Core/UUID.h"
#include "TomCat/Utils/PngWriter.h"

#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <queue>
#include <set>
#include <sstream>

namespace TomCat {

	namespace {

		int32_t FloorDiv(int32_t a, int32_t b)
		{
			int32_t q = a / b;
			int32_t r = a % b;
			if (r < 0) --q;
			return q;
		}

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

		std::array<uint8_t, 8> QuantizeNormalizedWeights(const std::array<float, 8>& f, uint32_t activeCount, uint32_t preferredIdx)
		{
			std::array<uint8_t, 8> q{};
			int sumQ = 0;
			uint32_t maxIdx = preferredIdx < activeCount ? preferredIdx : 0u;
			float maxVal = -1.0f;
			for (uint32_t i = 0; i < activeCount; ++i)
			{
				if (f[i] > maxVal) { maxVal = f[i]; maxIdx = i; }
				q[i] = static_cast<uint8_t>(std::floor(std::clamp(f[i], 0.0f, 1.0f) * 255.0f));
				sumQ += q[i];
			}
			const int diff = 255 - sumQ;
			q[maxIdx] = static_cast<uint8_t>(std::clamp(static_cast<int>(q[maxIdx]) + diff, 0, 255));
			return q;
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

	uint64_t TerrainChunkV2::EstimateMemoryBytes() const
	{
		return HeightsCm.size() * sizeof(uint16_t)
			+ Weights0.size() * 4u
			+ Weights1.size() * 4u
			+ PaintedFlags.size()
			+ HolesBitmap.size();
	}

	// ---- TerrainSurfaceV2 ----

	TerrainSurfaceV2::TerrainSurfaceV2()
	{
		const AssetHandle none(0);
		Layers[0] = { "Grass", none, none, none, 8.0f, { 0.38f, 0.55f, 0.28f }, 0.85f, 0 };
		Layers[1] = { "Earth", none, none, none, 8.0f, { 0.65f, 0.47f, 0.33f }, 0.90f, 1 };
		Layers[2] = { "Rock",  none, none, none, 6.0f, { 0.46f, 0.48f, 0.51f }, 0.78f, 2 };
		Layers[3] = { "Snow",  none, none, none, 8.0f, { 0.88f, 0.91f, 0.94f }, 0.65f, 3 };
		for (uint32_t i = 4; i < MaxLayers; ++i)
			Layers[i] = { "Layer " + std::to_string(i), none, none, none, 8.0f, { 0.5f, 0.5f, 0.5f }, 0.8f, i };
		ActiveLayerCount = 4;
		Initialize(2, 2, 64, 4.0f);
	}

	void TerrainSurfaceV2::RebuildChunkLookup()
	{
		m_ChunkLookup.clear();
		if (Chunks.empty())
		{
			MinChunkX = MaxChunkX = MinChunkZ = MaxChunkZ = 0;
			ChunksX = ChunksZ = 0;
			return;
		}
		int32_t minX = std::numeric_limits<int32_t>::max();
		int32_t minZ = std::numeric_limits<int32_t>::max();
		int32_t maxX = std::numeric_limits<int32_t>::min();
		int32_t maxZ = std::numeric_limits<int32_t>::min();
		m_ChunkLookup.reserve(Chunks.size() * 2u);
		for (size_t i = 0; i < Chunks.size(); ++i)
		{
			const auto& c = Chunks[i];
			m_ChunkLookup[PackChunkCoord(c.ChunkX, c.ChunkZ)] = i;
			minX = std::min(minX, c.ChunkX);
			minZ = std::min(minZ, c.ChunkZ);
			maxX = std::max(maxX, c.ChunkX);
			maxZ = std::max(maxZ, c.ChunkZ);
		}
		MinChunkX = minX;
		MinChunkZ = minZ;
		MaxChunkX = maxX;
		MaxChunkZ = maxZ;
		ChunksX = static_cast<uint32_t>(MaxChunkX - MinChunkX + 1);
		ChunksZ = static_cast<uint32_t>(MaxChunkZ - MinChunkZ + 1);
	}

	void TerrainSurfaceV2::Initialize(uint32_t chunksX, uint32_t chunksZ, uint32_t chunkCells, float spacing)
	{
		const uint32_t cxCount = std::max<uint32_t>(1, chunksX);
		const uint32_t czCount = std::max<uint32_t>(1, chunksZ);
		ChunkCells = std::max<uint32_t>(8, chunkCells);
		Spacing = std::max(0.25f, spacing);
		Chunks.clear();
		Chunks.resize(static_cast<size_t>(cxCount) * czCount);
		for (uint32_t cz = 0; cz < czCount; ++cz)
			for (uint32_t cx = 0; cx < cxCount; ++cx)
				Chunks[static_cast<size_t>(cz) * cxCount + cx].Initialize(static_cast<int32_t>(cx), static_cast<int32_t>(cz), ChunkCells);
		RebuildChunkLookup();
		m_UndoStack.clear();
		m_RedoStack.clear();
		m_StrokeActive = false;
	}

	void TerrainSurfaceV2::InitializeSingleTile(int32_t cx, int32_t cz, uint32_t chunkCells, float spacing)
	{
		ChunkCells = std::max<uint32_t>(8, chunkCells);
		Spacing = std::max(0.25f, spacing);
		Chunks.resize(1);
		Chunks[0].Initialize(cx, cz, ChunkCells);
		RebuildChunkLookup();
		m_UndoStack.clear();
		m_RedoStack.clear();
		m_StrokeActive = false;
	}

	int32_t TerrainSurfaceV2::FindChunkIndex(int32_t cx, int32_t cz) const
	{
		const auto it = m_ChunkLookup.find(PackChunkCoord(cx, cz));
		return it == m_ChunkLookup.end() ? -1 : static_cast<int32_t>(it->second);
	}

	TerrainChunkV2* TerrainSurfaceV2::FindChunk(int32_t cx, int32_t cz)
	{
		const int32_t idx = FindChunkIndex(cx, cz);
		return idx >= 0 ? &Chunks[static_cast<size_t>(idx)] : nullptr;
	}

	const TerrainChunkV2* TerrainSurfaceV2::FindChunk(int32_t cx, int32_t cz) const
	{
		const int32_t idx = FindChunkIndex(cx, cz);
		return idx >= 0 ? &Chunks[static_cast<size_t>(idx)] : nullptr;
	}

	glm::ivec2 TerrainSurfaceV2::LocalXZToChunkCoord(float localX, float localZ) const
	{
		const float tileSize = TileSizeMeters();
		return {
			static_cast<int32_t>(std::floor(localX / tileSize)),
			static_cast<int32_t>(std::floor(localZ / tileSize))
		};
	}

	bool TerrainSurfaceV2::ContainsLocalXZ(float localX, float localZ) const
	{
		if (Chunks.empty()) return false;
		const float tileSize = TileSizeMeters();
		const int32_t cx = static_cast<int32_t>(std::floor(localX / tileSize));
		const int32_t cz = static_cast<int32_t>(std::floor(localZ / tileSize));
		if (HasChunk(cx, cz)) return true;
		// Accept points sitting exactly on the right/south boundary of an existing tile.
		const bool onX = std::abs(localX - static_cast<float>(cx) * tileSize) <= 1e-4f;
		const bool onZ = std::abs(localZ - static_cast<float>(cz) * tileSize) <= 1e-4f;
		if (onX && HasChunk(cx - 1, cz)) return true;
		if (onZ && HasChunk(cx, cz - 1)) return true;
		if (onX && onZ && HasChunk(cx - 1, cz - 1)) return true;
		return false;
	}

	bool TerrainSurfaceV2::ResolveExistingSample(int32_t gx, int32_t gz, size_t& outChunkIdx, uint32_t& outLx, uint32_t& outLz) const
	{
		const int32_t cells = static_cast<int32_t>(ChunkCells);
		if (cells <= 0 || Chunks.empty()) return false;
		const int32_t baseCx = FloorDiv(gx, cells);
		const int32_t baseCz = FloorDiv(gz, cells);
		const uint32_t lx = static_cast<uint32_t>(gx - baseCx * cells);
		const uint32_t lz = static_cast<uint32_t>(gz - baseCz * cells);

		auto tryChunk = [&](int32_t cx, int32_t cz, uint32_t rx, uint32_t rz) -> bool {
			const int32_t idx = FindChunkIndex(cx, cz);
			if (idx < 0) return false;
			outChunkIdx = static_cast<size_t>(idx);
			outLx = rx;
			outLz = rz;
			return true;
		};

		if (tryChunk(baseCx, baseCz, lx, lz)) return true;
		if (lx == 0 && tryChunk(baseCx - 1, baseCz, ChunkCells, lz)) return true;
		if (lz == 0 && tryChunk(baseCx, baseCz - 1, lx, ChunkCells)) return true;
		if (lx == 0 && lz == 0 && tryChunk(baseCx - 1, baseCz - 1, ChunkCells, ChunkCells)) return true;
		return false;
	}

	bool TerrainSurfaceV2::HasSample(int32_t gx, int32_t gz) const
	{
		size_t idx = 0;
		uint32_t lx = 0, lz = 0;
		return ResolveExistingSample(gx, gz, idx, lx, lz);
	}

	uint64_t TerrainSurfaceV2::EstimateTotalMemoryBytes() const
	{
		uint64_t total = 0;
		for (const auto& c : Chunks) total += c.EstimateMemoryBytes();
		return total;
	}

	std::vector<glm::ivec2> TerrainSurfaceV2::GetExpandableSlots() const
	{
		std::set<std::pair<int32_t, int32_t>> uniqueSlots;
		constexpr int32_t dirs[4][2] = { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 } };
		for (const auto& c : Chunks)
		{
			for (const auto& d : dirs)
			{
				const int32_t nx = c.ChunkX + d[0];
				const int32_t nz = c.ChunkZ + d[1];
				if (!HasChunk(nx, nz))
					uniqueSlots.emplace(nx, nz);
			}
		}
		std::vector<glm::ivec2> out;
		out.reserve(uniqueSlots.size());
		for (const auto& [x, z] : uniqueSlots)
			out.emplace_back(x, z);
		return out;
	}

	void TerrainSurfaceV2::InitializeChunkFromNeighbors(TerrainChunkV2& chunk, TerrainTileInitMode initMode, float flatHeightMeters) const
	{
		const uint32_t side = chunk.Side;
		const size_t count = static_cast<size_t>(side) * side;
		const int32_t baseGx = chunk.ChunkX * static_cast<int32_t>(ChunkCells);
		const int32_t baseGz = chunk.ChunkZ * static_cast<int32_t>(ChunkCells);
		const uint16_t flatCm = static_cast<uint16_t>(std::lround(std::clamp(flatHeightMeters, 0.0f, MaxHeightMeters()) * 100.0f));

		std::vector<uint8_t> locked(count, 0);
		std::vector<float> heightF(count, static_cast<float>(flatCm));
		std::vector<uint32_t> lockedIndices;
		lockedIndices.reserve(side * 4u);

		// Lock every border/corner sample that already exists on any touching neighbor chunk.
		for (uint32_t lz = 0; lz < side; ++lz)
		{
			for (uint32_t lx = 0; lx < side; ++lx)
			{
				if (lx != 0 && lx != ChunkCells && lz != 0 && lz != ChunkCells)
					continue;
				size_t nIdx = 0;
				uint32_t nlx = 0, nlz = 0;
				if (!ResolveExistingSample(baseGx + static_cast<int32_t>(lx), baseGz + static_cast<int32_t>(lz), nIdx, nlx, nlz))
					continue;
				const auto& neighbor = Chunks[nIdx];
				const size_t nSample = static_cast<size_t>(nlz) * neighbor.Side + nlx;
				const size_t dst = static_cast<size_t>(lz) * side + lx;
				locked[dst] = 1;
				heightF[dst] = static_cast<float>(neighbor.HeightsCm[nSample]);
				chunk.HeightsCm[dst] = neighbor.HeightsCm[nSample];
				chunk.Weights0[dst] = neighbor.Weights0[nSample];
				chunk.Weights1[dst] = neighbor.Weights1[nSample];
				chunk.PaintedFlags[dst] = neighbor.PaintedFlags[nSample];
				lockedIndices.push_back(static_cast<uint32_t>(dst));
			}
		}

		if (lockedIndices.empty())
		{
			std::fill(chunk.HeightsCm.begin(), chunk.HeightsCm.end(), flatCm);
			chunk.Checksum = chunk.ComputeChecksum();
			return;
		}

		if (initMode == TerrainTileInitMode::Flat || initMode == TerrainTileInitMode::Heightmap)
		{
			// Keep all shared borders exact, transition smoothly over 6 samples into flatHeightMeters.
			const float blendCells = std::min(6.0f, static_cast<float>(ChunkCells) * 0.25f);
			for (uint32_t lz = 0; lz < side; ++lz)
			{
				for (uint32_t lx = 0; lx < side; ++lx)
				{
					const size_t dst = static_cast<size_t>(lz) * side + lx;
					if (locked[dst]) continue;
					float bestDist2 = std::numeric_limits<float>::max();
					uint32_t bestLock = lockedIndices[0];
					for (uint32_t li : lockedIndices)
					{
						const float dx = static_cast<float>(static_cast<int32_t>(lx) - static_cast<int32_t>(li % side));
						const float dz = static_cast<float>(static_cast<int32_t>(lz) - static_cast<int32_t>(li / side));
						const float d2 = dx * dx + dz * dz;
						if (d2 < bestDist2) { bestDist2 = d2; bestLock = li; }
					}
					const float dist = std::sqrt(bestDist2);
					const float t = glm::smoothstep(0.0f, blendCells, dist);
					const float blended = glm::mix(heightF[bestLock], static_cast<float>(flatCm), t);
					chunk.HeightsCm[dst] = static_cast<uint16_t>(std::lround(std::clamp(blended, 0.0f, static_cast<float>(HeightLimitCm))));
					if (dist <= blendCells)
					{
						chunk.Weights0[dst] = chunk.Weights0[bestLock];
						chunk.Weights1[dst] = chunk.Weights1[bestLock];
						chunk.PaintedFlags[dst] = chunk.PaintedFlags[bestLock];
					}
				}
			}
			chunk.Checksum = chunk.ComputeChecksum();
			return;
		}

		// ContinueBoundary: initialize unlocked points by inverse-distance-weighted boundary extension
		// and copy boundary weights from the nearest locked sample, then smooth harmonically.
		for (uint32_t lz = 0; lz < side; ++lz)
		{
			for (uint32_t lx = 0; lx < side; ++lx)
			{
				const size_t dst = static_cast<size_t>(lz) * side + lx;
				if (locked[dst]) continue;
				double wSum = 0.0;
				double hSum = 0.0;
				float bestDist2 = std::numeric_limits<float>::max();
				uint32_t bestLock = lockedIndices[0];
				for (uint32_t li : lockedIndices)
				{
					const float dx = static_cast<float>(static_cast<int32_t>(lx) - static_cast<int32_t>(li % side));
					const float dz = static_cast<float>(static_cast<int32_t>(lz) - static_cast<int32_t>(li / side));
					const float d2 = dx * dx + dz * dz;
					if (d2 < bestDist2) { bestDist2 = d2; bestLock = li; }
					const double w = 1.0 / (static_cast<double>(d2) + 1e-4);
					wSum += w;
					hSum += w * static_cast<double>(heightF[li]);
				}
				heightF[dst] = wSum > 0.0 ? static_cast<float>(hSum / wSum) : static_cast<float>(flatCm);
				chunk.Weights0[dst] = chunk.Weights0[bestLock];
				chunk.Weights1[dst] = chunk.Weights1[bestLock];
				chunk.PaintedFlags[dst] = chunk.PaintedFlags[bestLock];
			}
		}

		// Multi-pass harmonic relaxation keeping all locked shared boundaries untouched.
		const int passes = (side <= 65) ? 24 : 12;
		for (int p = 0; p < passes; ++p)
		{
			for (uint32_t lz = 0; lz < side; ++lz)
			{
				for (uint32_t lx = 0; lx < side; ++lx)
				{
					const size_t dst = static_cast<size_t>(lz) * side + lx;
					if (locked[dst]) continue;
					float sum = 0.0f;
					int n = 0;
					if (lx > 0)        { sum += heightF[dst - 1]; ++n; }
					if (lx + 1 < side) { sum += heightF[dst + 1]; ++n; }
					if (lz > 0)        { sum += heightF[dst - side]; ++n; }
					if (lz + 1 < side) { sum += heightF[dst + side]; ++n; }
					if (n > 0) heightF[dst] = sum / static_cast<float>(n);
				}
			}
		}

		for (size_t i = 0; i < count; ++i)
		{
			if (!locked[i])
				chunk.HeightsCm[i] = static_cast<uint16_t>(std::lround(std::clamp(heightF[i], 0.0f, static_cast<float>(HeightLimitCm))));
		}
		chunk.Checksum = chunk.ComputeChecksum();
	}

	TerrainSurfaceStateSnapshot TerrainSurfaceV2::CaptureStateSnapshot() const
	{
		TerrainSurfaceStateSnapshot s;
		s.Spacing = Spacing;
		s.ChunkCells = ChunkCells;
		s.HeightLimitCm = HeightLimitCm;
		s.EightLayerMode = EightLayerMode;
		s.ActiveLayerCount = ActiveLayerCount;
		s.Layers = Layers;
		s.Chunks = Chunks;
		return s;
	}

	void TerrainSurfaceV2::RestoreStateSnapshot(const TerrainSurfaceStateSnapshot& snapshot)
	{
		Spacing = snapshot.Spacing;
		ChunkCells = snapshot.ChunkCells;
		HeightLimitCm = snapshot.HeightLimitCm;
		EightLayerMode = snapshot.EightLayerMode;
		ActiveLayerCount = snapshot.ActiveLayerCount;
		Layers = snapshot.Layers;
		Chunks = snapshot.Chunks;
		RebuildChunkLookup();
	}

	void TerrainSurfaceV2::PushUndoRecord(TerrainStrokeUndoRecord&& record)
	{
		if (m_UndoStack.size() >= 64)
			m_UndoStack.erase(m_UndoStack.begin());
		m_UndoStack.push_back(std::move(record));
		m_RedoStack.clear();
	}

	void TerrainSurfaceV2::RecordStateSnapshotTransaction(TerrainSurfaceStateSnapshot before)
	{
		TerrainStrokeUndoRecord rec;
		rec.IsFullSnapshot = true;
		rec.BeforeState = std::move(before);
		rec.AfterState = CaptureStateSnapshot();
		PushUndoRecord(std::move(rec));
	}

	bool TerrainSurfaceV2::AddChunk(int32_t cx, int32_t cz, TerrainTileInitMode initMode,
		float flatHeightMeters, bool requireAdjacent, bool recordUndo)
	{
		if (HasChunk(cx, cz) || Chunks.size() >= MaxChunks)
			return false;
		if (requireAdjacent && !Chunks.empty())
		{
			const bool adjacent = HasChunk(cx - 1, cz) || HasChunk(cx + 1, cz)
				|| HasChunk(cx, cz - 1) || HasChunk(cx, cz + 1);
			if (!adjacent)
				return false;
		}

		TerrainSurfaceStateSnapshot before;
		if (recordUndo) before = CaptureStateSnapshot();

		TerrainChunkV2 chunk;
		chunk.Initialize(cx, cz, ChunkCells);
		InitializeChunkFromNeighbors(chunk, initMode, flatHeightMeters);
		Chunks.push_back(std::move(chunk));
		RebuildChunkLookup();

		if (recordUndo)
			RecordStateSnapshotTransaction(std::move(before));
		return true;
	}

	TerrainBatchExpandResult TerrainSurfaceV2::PreviewBatchExpand(int32_t minX, int32_t minZ, int32_t maxX, int32_t maxZ) const
	{
		TerrainBatchExpandResult res;
		if (minX > maxX) std::swap(minX, maxX);
		if (minZ > maxZ) std::swap(minZ, maxZ);
		const uint64_t side = static_cast<uint64_t>(ChunkCells) + 1u;
		const uint64_t bytesPerChunk = side * side * 11u + (static_cast<uint64_t>(ChunkCells) * ChunkCells + 7u) / 8u;
		for (int32_t z = minZ; z <= maxZ; ++z)
		{
			for (int32_t x = minX; x <= maxX; ++x)
			{
				if (HasChunk(x, z)) ++res.Kept;
				else ++res.Added;
			}
		}
		res.EstimatedBytes = static_cast<uint64_t>(res.Added) * bytesPerChunk;
		return res;
	}

	TerrainBatchExpandResult TerrainSurfaceV2::BatchExpand(int32_t minX, int32_t minZ, int32_t maxX, int32_t maxZ,
		TerrainTileInitMode initMode, float flatHeightMeters, bool recordUndo)
	{
		if (minX > maxX) std::swap(minX, maxX);
		if (minZ > maxZ) std::swap(minZ, maxZ);
		TerrainBatchExpandResult res = PreviewBatchExpand(minX, minZ, maxX, maxZ);
		if (res.Added == 0 || Chunks.size() + res.Added > MaxChunks)
		{
			res.Added = 0;
			res.EstimatedBytes = 0;
			return res;
		}

		TerrainSurfaceStateSnapshot before;
		if (recordUndo) before = CaptureStateSnapshot();

		// Expand outward in BFS waves from existing chunks so ContinueBoundary flows smoothly.
		std::set<std::pair<int32_t, int32_t>> pending;
		for (int32_t z = minZ; z <= maxZ; ++z)
			for (int32_t x = minX; x <= maxX; ++x)
				if (!HasChunk(x, z))
					pending.emplace(x, z);

		uint32_t actuallyAdded = 0;
		while (!pending.empty())
		{
			std::vector<std::pair<int32_t, int32_t>> wave;
			for (const auto& [x, z] : pending)
			{
				if (HasChunk(x - 1, z) || HasChunk(x + 1, z) || HasChunk(x, z - 1) || HasChunk(x, z + 1))
					wave.emplace_back(x, z);
			}
			if (wave.empty())
				wave.push_back(*pending.begin()); // Disconnected target range fallback.

			for (const auto& [x, z] : wave)
			{
				pending.erase({ x, z });
				if (AddChunk(x, z, initMode, flatHeightMeters, false, false))
					++actuallyAdded;
			}
		}

		res.Added = actuallyAdded;
		if (recordUndo && actuallyAdded > 0)
			RecordStateSnapshotTransaction(std::move(before));
		return res;
	}

	bool TerrainSurfaceV2::RemoveChunk(int32_t cx, int32_t cz, std::string* outReason, bool recordUndo)
	{
		if (Chunks.size() <= 1)
		{
			if (outReason) *outReason = "Cannot remove the last remaining terrain tile.";
			return false;
		}
		const int32_t idx = FindChunkIndex(cx, cz);
		if (idx < 0)
		{
			if (outReason) *outReason = "Terrain tile does not exist.";
			return false;
		}

		TerrainSurfaceStateSnapshot before;
		if (recordUndo) before = CaptureStateSnapshot();

		Chunks.erase(Chunks.begin() + idx);
		RebuildChunkLookup();

		if (recordUndo)
			RecordStateSnapshotTransaction(std::move(before));
		return true;
	}

	bool TerrainSurfaceV2::ResizeResolution(uint32_t newChunkCells, float newTileWidthMeters, bool recordUndo)
	{
		if (newChunkCells != 64 && newChunkCells != 128 && newChunkCells != 256 && newChunkCells != 512)
			return false;
		if (!std::isfinite(newTileWidthMeters) || newTileWidthMeters < 16.0f || newTileWidthMeters > 4096.0f)
			return false;
		const float newSpacing = newTileWidthMeters / static_cast<float>(newChunkCells);
		if (newChunkCells == ChunkCells && std::abs(newSpacing - Spacing) < 1e-5f)
			return true;

		TerrainSurfaceStateSnapshot before = CaptureStateSnapshot();
		const uint32_t oldCells = ChunkCells;
		std::vector<TerrainChunkV2> resampled;
		resampled.reserve(Chunks.size());

		for (const auto& src : Chunks)
		{
			TerrainChunkV2 dst;
			dst.Initialize(src.ChunkX, src.ChunkZ, newChunkCells);
			dst.Version = src.Version + 1;
			const uint32_t dstSide = dst.Side;
			for (uint32_t lz = 0; lz < dstSide; ++lz)
			{
				const float srcFz = static_cast<float>(lz) * static_cast<float>(oldCells) / static_cast<float>(newChunkCells);
				const uint32_t z0 = std::min<uint32_t>(static_cast<uint32_t>(std::floor(srcFz)), oldCells);
				const uint32_t z1 = std::min<uint32_t>(z0 + 1, oldCells);
				const float tz = srcFz - static_cast<float>(z0);

				for (uint32_t lx = 0; lx < dstSide; ++lx)
				{
					const float srcFx = static_cast<float>(lx) * static_cast<float>(oldCells) / static_cast<float>(newChunkCells);
					const uint32_t x0 = std::min<uint32_t>(static_cast<uint32_t>(std::floor(srcFx)), oldCells);
					const uint32_t x1 = std::min<uint32_t>(x0 + 1, oldCells);
					const float tx = srcFx - static_cast<float>(x0);

					auto sIdx = [&](uint32_t x, uint32_t z) { return static_cast<size_t>(z) * src.Side + x; };
					const float h00 = static_cast<float>(src.HeightsCm[sIdx(x0, z0)]);
					const float h10 = static_cast<float>(src.HeightsCm[sIdx(x1, z0)]);
					const float h01 = static_cast<float>(src.HeightsCm[sIdx(x0, z1)]);
					const float h11 = static_cast<float>(src.HeightsCm[sIdx(x1, z1)]);
					const float h = glm::mix(glm::mix(h00, h10, tx), glm::mix(h01, h11, tx), tz);

					const size_t dIdx = static_cast<size_t>(lz) * dstSide + lx;
					dst.HeightsCm[dIdx] = static_cast<uint16_t>(std::lround(std::clamp(h, 0.0f, static_cast<float>(HeightLimitCm))));

					std::array<float, 8> wf{};
					const uint32_t activeCount = EightLayerMode ? 8u : 4u;
					for (uint32_t li = 0; li < activeCount; ++li)
					{
						auto getW = [&](uint32_t x, uint32_t z) -> float {
							const size_t i = sIdx(x, z);
							return static_cast<float>(li < 4 ? src.Weights0[i][li] : src.Weights1[i][li - 4]) / 255.0f;
						};
						wf[li] = glm::mix(glm::mix(getW(x0, z0), getW(x1, z0), tx), glm::mix(getW(x0, z1), getW(x1, z1), tx), tz);
					}
					const auto q = QuantizeNormalizedWeights(wf, activeCount, 0);
					dst.Weights0[dIdx] = { q[0], q[1], q[2], q[3] };
					dst.Weights1[dIdx] = { q[4], q[5], q[6], q[7] };

					const uint32_t nx = std::min<uint32_t>(static_cast<uint32_t>(std::lround(srcFx)), oldCells);
					const uint32_t nz = std::min<uint32_t>(static_cast<uint32_t>(std::lround(srcFz)), oldCells);
					dst.PaintedFlags[dIdx] = src.PaintedFlags[sIdx(nx, nz)];
				}
			}
			for (uint32_t cz = 0; cz < newChunkCells; ++cz)
			{
				const uint32_t oz = std::min<uint32_t>(cz * oldCells / newChunkCells, oldCells - 1);
				for (uint32_t cx = 0; cx < newChunkCells; ++cx)
				{
					const uint32_t ox = std::min<uint32_t>(cx * oldCells / newChunkCells, oldCells - 1);
					if (src.IsHole(ox, oz))
						dst.SetHole(cx, cz, true);
				}
			}
			dst.Checksum = dst.ComputeChecksum();
			resampled.push_back(std::move(dst));
		}

		ChunkCells = newChunkCells;
		Spacing = newSpacing;
		Chunks = std::move(resampled);
		RebuildChunkLookup();

		if (recordUndo)
			RecordStateSnapshotTransaction(std::move(before));
		return true;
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
		if (Chunks.empty()) return 0;
		size_t idx = 0;
		uint32_t lx = 0, lz = 0;
		if (ResolveExistingSample(gx, gz, idx, lx, lz))
			return Chunks[idx].HeightsCm[static_cast<size_t>(lz) * Chunks[idx].Side + lx];

		// Clamp to enclosing bounding sample range first, then try nearest existing chunk.
		const int32_t cgx = std::clamp(gx, MinSampleX(), MaxSampleX());
		const int32_t cgz = std::clamp(gz, MinSampleZ(), MaxSampleZ());
		if (ResolveExistingSample(cgx, cgz, idx, lx, lz))
			return Chunks[idx].HeightsCm[static_cast<size_t>(lz) * Chunks[idx].Side + lx];

		// Sparse fallback: find closest sample on any existing chunk.
		int64_t bestDist2 = std::numeric_limits<int64_t>::max();
		uint16_t bestH = 0;
		const int32_t cells = static_cast<int32_t>(ChunkCells);
		for (const auto& c : Chunks)
		{
			const int32_t bx = c.ChunkX * cells;
			const int32_t bz = c.ChunkZ * cells;
			const int32_t sx = std::clamp(gx, bx, bx + cells);
			const int32_t sz = std::clamp(gz, bz, bz + cells);
			const int64_t dx = static_cast<int64_t>(gx - sx);
			const int64_t dz = static_cast<int64_t>(gz - sz);
			const int64_t d2 = dx * dx + dz * dz;
			if (d2 < bestDist2)
			{
				bestDist2 = d2;
				bestH = c.HeightsCm[static_cast<size_t>(sz - bz) * c.Side + static_cast<size_t>(sx - bx)];
			}
		}
		return bestH;
	}

	void TerrainSurfaceV2::SyncSharedSampleToTouchingChunks(int32_t gx, int32_t gz, uint16_t cm,
		const std::array<uint8_t, 4>* w0, const std::array<uint8_t, 4>* w1, const uint8_t* painted)
	{
		if (Chunks.empty() || ChunkCells == 0)
			return;
		const uint16_t clampedCm = std::min(cm, HeightLimitCm);
		const int32_t cells = static_cast<int32_t>(ChunkCells);
		const int32_t baseCx = FloorDiv(gx, cells);
		const int32_t baseCz = FloorDiv(gz, cells);
		const uint32_t baseLx = static_cast<uint32_t>(gx - baseCx * cells);
		const uint32_t baseLz = static_cast<uint32_t>(gz - baseCz * cells);

		auto writeTo = [&](int32_t cx, int32_t cz, uint32_t lx, uint32_t lz) {
			const int32_t idx = FindChunkIndex(cx, cz);
			if (idx < 0) return;
			auto& chunk = Chunks[static_cast<size_t>(idx)];
			if (lx >= chunk.Side || lz >= chunk.Side) return;
			const size_t sIdx = static_cast<size_t>(lz) * chunk.Side + lx;
			chunk.HeightsCm[sIdx] = clampedCm;
			if (w0) chunk.Weights0[sIdx] = *w0;
			if (w1) chunk.Weights1[sIdx] = *w1;
			if (painted) chunk.PaintedFlags[sIdx] = *painted;
		};

		writeTo(baseCx, baseCz, baseLx, baseLz);
		if (baseLx == 0)
			writeTo(baseCx - 1, baseCz, ChunkCells, baseLz);
		if (baseLz == 0)
			writeTo(baseCx, baseCz - 1, baseLx, ChunkCells);
		if (baseLx == 0 && baseLz == 0)
			writeTo(baseCx - 1, baseCz - 1, ChunkCells, ChunkCells);
	}

	void TerrainSurfaceV2::SetHeightCm(int32_t gx, int32_t gz, uint16_t cm)
	{
		SyncSharedSampleToTouchingChunks(gx, gz, cm, nullptr, nullptr, nullptr);
	}

	float TerrainSurfaceV2::SampleHeightBilinear(float localX, float localZ) const
	{
		if (Chunks.empty()) return 0.0f;
		const float fx = std::clamp(localX / Spacing, static_cast<float>(MinSampleX()), static_cast<float>(MaxSampleX()));
		const float fz = std::clamp(localZ / Spacing, static_cast<float>(MinSampleZ()), static_cast<float>(MaxSampleZ()));
		const int32_t x0 = std::min<int32_t>(static_cast<int32_t>(std::floor(fx)), MaxSampleX() - 1);
		const int32_t z0 = std::min<int32_t>(static_cast<int32_t>(std::floor(fz)), MaxSampleZ() - 1);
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

	bool TerrainSurfaceV2::RemapHeightLimitMeters(float maxHeightMeters, bool proportionalRemap, bool recordUndo)
	{
		if (!std::isfinite(maxHeightMeters) || maxHeightMeters < 1.0f || maxHeightMeters > 655.35f)
			return false;
		const uint16_t next = static_cast<uint16_t>(std::lround(maxHeightMeters * 100.0f));
		if (!proportionalRemap)
			return SetHeightLimitMeters(maxHeightMeters);

		TerrainSurfaceStateSnapshot before;
		if (recordUndo) before = CaptureStateSnapshot();
		const float ratio = HeightLimitCm > 0 ? static_cast<float>(next) / static_cast<float>(HeightLimitCm) : 1.0f;
		HeightLimitCm = next;
		for (auto& chunk : Chunks)
		{
			for (uint16_t& h : chunk.HeightsCm)
				h = static_cast<uint16_t>(std::lround(std::clamp(static_cast<float>(h) * ratio, 0.0f, static_cast<float>(next))));
			++chunk.Version;
			chunk.Checksum = chunk.ComputeChecksum();
		}
		if (recordUndo)
			RecordStateSnapshotTransaction(std::move(before));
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
		mix(ActiveLayerCount);
		mix(static_cast<uint64_t>(static_cast<uint32_t>(MinChunkX)));
		mix(static_cast<uint64_t>(static_cast<uint32_t>(MinChunkZ)));
		mix(ChunksX);
		mix(ChunksZ);
		mix(ChunkCells);
		uint32_t spacingBits = 0;
		std::memcpy(&spacingBits, &Spacing, sizeof(spacingBits));
		mix(spacingBits);
		mix(Chunks.size());
		for (const auto& chunk : Chunks)
		{
			mix(PackChunkCoord(chunk.ChunkX, chunk.ChunkZ));
			mix(chunk.ComputeChecksum());
		}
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
		mixBytes(&ActiveLayerCount, sizeof(ActiveLayerCount));
		for (const auto& l : Layers)
		{
			mixBytes(&l.DefaultAlbedo, sizeof(l.DefaultAlbedo));
			mixBytes(&l.DefaultRoughness, sizeof(l.DefaultRoughness));
			mixBytes(&l.TilingScale, sizeof(l.TilingScale));
			const uint64_t a = static_cast<uint64_t>(l.Albedo);
			const uint64_t n = static_cast<uint64_t>(l.Normal);
			const uint64_t r = static_cast<uint64_t>(l.Roughness);
			mixBytes(&a, sizeof(a));
			mixBytes(&n, sizeof(n));
			mixBytes(&r, sizeof(r));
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
		const int32_t cells = static_cast<int32_t>(ChunkCells);
		if (cells <= 0) return false;
		const int32_t chX = FloorDiv(cx, cells);
		const int32_t chZ = FloorDiv(cz, cells);
		const auto* chunk = FindChunk(chX, chZ);
		if (!chunk) return false;
		return chunk->IsHole(static_cast<uint32_t>(cx - chX * cells), static_cast<uint32_t>(cz - chZ * cells));
	}

	void TerrainSurfaceV2::SetHoleCell(int32_t cx, int32_t cz, bool hole)
	{
		const int32_t cells = static_cast<int32_t>(ChunkCells);
		if (cells <= 0) return;
		const int32_t chX = FloorDiv(cx, cells);
		const int32_t chZ = FloorDiv(cz, cells);
		auto* chunk = FindChunk(chX, chZ);
		if (!chunk) return;
		chunk->SetHole(static_cast<uint32_t>(cx - chX * cells), static_cast<uint32_t>(cz - chZ * cells), hole);
	}

	int32_t TerrainSurfaceV2::AddLayer(const TerrainPbrLayerRef& layer, bool recordUndo)
	{
		if (ActiveLayerCount >= MaxLayers)
			return -1;
		TerrainSurfaceStateSnapshot before;
		if (recordUndo) before = CaptureStateSnapshot();

		const uint32_t idx = ActiveLayerCount;
		Layers[idx] = layer;
		if (Layers[idx].Name.empty())
			Layers[idx].Name = "Layer " + std::to_string(idx + 1);
		uint32_t maxId = 0;
		for (uint32_t i = 0; i < idx; ++i)
			maxId = std::max(maxId, Layers[i].Id);
		Layers[idx].Id = maxId + 1;
		++ActiveLayerCount;
		if (ActiveLayerCount > 4)
			EightLayerMode = true;

		if (recordUndo)
			RecordStateSnapshotTransaction(std::move(before));
		return static_cast<int32_t>(idx);
	}

	bool TerrainSurfaceV2::RemoveLayer(uint32_t layerIndex, uint32_t fallbackLayerIndex, bool recordUndo)
	{
		if (ActiveLayerCount <= 1 || layerIndex >= ActiveLayerCount || fallbackLayerIndex >= ActiveLayerCount || fallbackLayerIndex == layerIndex)
			return false;

		TerrainSurfaceStateSnapshot before;
		if (recordUndo) before = CaptureStateSnapshot();

		// Reassign removed layer weights to fallbackLayerIndex, then compact slots [layerIndex+1..ActiveLayerCount-1].
		const uint32_t oldCount = ActiveLayerCount;
		const uint32_t newFallback = fallbackLayerIndex > layerIndex ? fallbackLayerIndex - 1 : fallbackLayerIndex;
		for (auto& chunk : Chunks)
		{
			const size_t n = chunk.Weights0.size();
			for (size_t i = 0; i < n; ++i)
			{
				std::array<uint16_t, 8> w{
					chunk.Weights0[i][0], chunk.Weights0[i][1], chunk.Weights0[i][2], chunk.Weights0[i][3],
					chunk.Weights1[i][0], chunk.Weights1[i][1], chunk.Weights1[i][2], chunk.Weights1[i][3]
				};
				const uint16_t removedW = w[layerIndex];
				std::array<uint8_t, 8> compact{};
				uint32_t dst = 0;
				for (uint32_t s = 0; s < oldCount; ++s)
				{
					if (s == layerIndex) continue;
					compact[dst++] = static_cast<uint8_t>(std::min<uint16_t>(255, w[s]));
				}
				const uint16_t merged = static_cast<uint16_t>(compact[newFallback]) + removedW;
				compact[newFallback] = static_cast<uint8_t>(std::min<uint16_t>(255, merged));
				chunk.Weights0[i] = { compact[0], compact[1], compact[2], compact[3] };
				chunk.Weights1[i] = { compact[4], compact[5], compact[6], compact[7] };
			}
			++chunk.Version;
			chunk.Checksum = chunk.ComputeChecksum();
		}

		for (uint32_t i = layerIndex; i + 1 < oldCount; ++i)
			Layers[i] = Layers[i + 1];
		--ActiveLayerCount;
		Layers[ActiveLayerCount] = { "Layer " + std::to_string(ActiveLayerCount), AssetHandle(0), AssetHandle(0), AssetHandle(0), 8.0f, { 0.5f, 0.5f, 0.5f }, 0.8f, ActiveLayerCount };
		if (ActiveLayerCount <= 4)
			EightLayerMode = false;

		if (recordUndo)
			RecordStateSnapshotTransaction(std::move(before));
		return true;
	}

	std::array<uint8_t, 8> TerrainSurfaceV2::GetLayerWeights(int32_t gx, int32_t gz) const
	{
		if (Chunks.empty()) return { 255, 0, 0, 0, 0, 0, 0, 0 };
		size_t idx = 0;
		uint32_t lx = 0, lz = 0;
		if (!ResolveExistingSample(gx, gz, idx, lx, lz))
		{
			const int32_t cgx = std::clamp(gx, MinSampleX(), MaxSampleX());
			const int32_t cgz = std::clamp(gz, MinSampleZ(), MaxSampleZ());
			if (!ResolveExistingSample(cgx, cgz, idx, lx, lz))
				return { 255, 0, 0, 0, 0, 0, 0, 0 };
		}
		const auto& chunk = Chunks[idx];
		const size_t sIdx = static_cast<size_t>(lz) * chunk.Side + lx;
		return {
			chunk.Weights0[sIdx][0], chunk.Weights0[sIdx][1], chunk.Weights0[sIdx][2], chunk.Weights0[sIdx][3],
			chunk.Weights1[sIdx][0], chunk.Weights1[sIdx][1], chunk.Weights1[sIdx][2], chunk.Weights1[sIdx][3]
		};
	}

	bool TerrainSurfaceV2::IsPaintedSample(int32_t gx, int32_t gz) const
	{
		size_t idx = 0;
		uint32_t lx = 0, lz = 0;
		if (!ResolveExistingSample(gx, gz, idx, lx, lz))
			return false;
		const auto& chunk = Chunks[idx];
		return chunk.PaintedFlags[static_cast<size_t>(lz) * chunk.Side + lx] != 0;
	}

	void TerrainSurfaceV2::PaintLayerWeight(int32_t gx, int32_t gz, uint32_t layerIndex, float paintStrength)
	{
		const uint32_t activeCount = EightLayerMode ? 8u : 4u;
		if (layerIndex >= activeCount || !std::isfinite(paintStrength) || !HasSample(gx, gz))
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

		const auto q = QuantizeNormalizedWeights(f, activeCount, layerIndex);
		std::array<uint8_t, 4> w0{ q[0], q[1], q[2], q[3] };
		std::array<uint8_t, 4> w1{ q[4], q[5], q[6], q[7] };
		const uint8_t painted = 1;
		SyncSharedSampleToTouchingChunks(gx, gz, GetHeightCm(gx, gz), &w0, &w1, &painted);
	}

	bool TerrainSurfaceV2::ApplyWeightMask(uint32_t layerIndex, const std::vector<float>& normalizedMask,
		uint32_t maskW, uint32_t maskH, int32_t minChunkX, int32_t minChunkZ,
		int32_t maxChunkX, int32_t maxChunkZ, bool recordUndo)
	{
		if (maskW == 0 || maskH == 0 || normalizedMask.size() < static_cast<size_t>(maskW) * maskH)
			return false;
		if (layerIndex >= MaxLayers)
			return false;
		if (minChunkX > maxChunkX) std::swap(minChunkX, maxChunkX);
		if (minChunkZ > maxChunkZ) std::swap(minChunkZ, maxChunkZ);

		TerrainSurfaceStateSnapshot before;
		if (recordUndo) before = CaptureStateSnapshot();

		if (layerIndex >= 4) EightLayerMode = true;
		if (layerIndex >= ActiveLayerCount) ActiveLayerCount = layerIndex + 1;
		const uint32_t activeCount = EightLayerMode ? 8u : 4u;

		const int32_t gx0 = minChunkX * static_cast<int32_t>(ChunkCells);
		const int32_t gz0 = minChunkZ * static_cast<int32_t>(ChunkCells);
		const int32_t gx1 = (maxChunkX + 1) * static_cast<int32_t>(ChunkCells);
		const int32_t gz1 = (maxChunkZ + 1) * static_cast<int32_t>(ChunkCells);
		const int32_t spanX = std::max(1, gx1 - gx0);
		const int32_t spanZ = std::max(1, gz1 - gz0);

		bool anyModified = false;
		for (int32_t gz = gz0; gz <= gz1; ++gz)
		{
			const float v = static_cast<float>(gz - gz0) / static_cast<float>(spanZ);
			const float py = v * static_cast<float>(maskH - 1);
			const uint32_t y0 = std::min<uint32_t>(static_cast<uint32_t>(std::floor(py)), maskH - 1);
			const uint32_t y1 = std::min<uint32_t>(y0 + 1, maskH - 1);
			const float ty = py - static_cast<float>(y0);

			for (int32_t gx = gx0; gx <= gx1; ++gx)
			{
				if (!HasSample(gx, gz)) continue;
				const float u = static_cast<float>(gx - gx0) / static_cast<float>(spanX);
				const float px = u * static_cast<float>(maskW - 1);
				const uint32_t x0 = std::min<uint32_t>(static_cast<uint32_t>(std::floor(px)), maskW - 1);
				const uint32_t x1 = std::min<uint32_t>(x0 + 1, maskW - 1);
				const float tx = px - static_cast<float>(x0);

				const float m00 = normalizedMask[static_cast<size_t>(y0) * maskW + x0];
				const float m10 = normalizedMask[static_cast<size_t>(y0) * maskW + x1];
				const float m01 = normalizedMask[static_cast<size_t>(y1) * maskW + x0];
				const float m11 = normalizedMask[static_cast<size_t>(y1) * maskW + x1];
				const float targetW = std::clamp(glm::mix(glm::mix(m00, m10, tx), glm::mix(m01, m11, tx), ty), 0.0f, 1.0f);

				const auto curU8 = GetLayerWeights(gx, gz);
				std::array<float, 8> f{};
				float sumOther = 0.0f;
				for (uint32_t i = 0; i < activeCount; ++i)
				{
					f[i] = curU8[i] / 255.0f;
					if (i != layerIndex) sumOther += f[i];
				}
				f[layerIndex] = targetW;
				const float rem = std::max(0.0f, 1.0f - targetW);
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
					const uint32_t fallback = layerIndex == 0 ? 1u : 0u;
					if (fallback < activeCount) f[fallback] = rem;
				}

				const auto q = QuantizeNormalizedWeights(f, activeCount, layerIndex);
				std::array<uint8_t, 4> w0{ q[0], q[1], q[2], q[3] };
				std::array<uint8_t, 4> w1{ q[4], q[5], q[6], q[7] };
				const uint8_t painted = 1;
				SyncSharedSampleToTouchingChunks(gx, gz, GetHeightCm(gx, gz), &w0, &w1, &painted);
				anyModified = true;
			}
		}

		for (auto& c : Chunks)
			c.Checksum = c.ComputeChecksum();

		if (recordUndo && anyModified)
			RecordStateSnapshotTransaction(std::move(before));
		return anyModified;
	}

	TerrainPbrSample TerrainSurfaceV2::EvaluatePBRSurfaceAt(float localX, float localZ) const
	{
		TerrainPbrSample out;
		if (Chunks.empty()) return out;
		const float fx = std::clamp(localX / Spacing, static_cast<float>(MinSampleX()), static_cast<float>(MaxSampleX()));
		const float fz = std::clamp(localZ / Spacing, static_cast<float>(MinSampleZ()), static_cast<float>(MaxSampleZ()));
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
		const bool hasL = HasSample(gx - 1, gz);
		const bool hasR = HasSample(gx + 1, gz);
		const bool hasD = HasSample(gx, gz - 1);
		const bool hasU = HasSample(gx, gz + 1);
		const float hC = GetHeightMeters(gx, gz);
		const float hL = hasL ? GetHeightMeters(gx - 1, gz) : hC;
		const float hR = hasR ? GetHeightMeters(gx + 1, gz) : hC;
		const float hD = hasD ? GetHeightMeters(gx, gz - 1) : hC;
		const float hU = hasU ? GetHeightMeters(gx, gz + 1) : hC;
		const float spanX = Spacing * ((hasL && hasR) ? 2.0f : 1.0f);
		const float spanZ = Spacing * ((hasD && hasU) ? 2.0f : 1.0f);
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
		float strength, float targetHeight, uint32_t layerIndex, bool secondaryInvert, float falloff)
	{
		if (!m_StrokeActive)
			BeginStroke();
		if (Chunks.empty() || radius < Spacing || strength <= 0.0f || strength > 1.0f || !std::isfinite(targetHeight))
			return false;

		if (brush == TerrainSurfaceData::Holes)
		{
			const int32_t x0 = std::max<int32_t>(MinSampleX(), static_cast<int32_t>(std::floor((center.x - radius) / Spacing)));
			const int32_t z0 = std::max<int32_t>(MinSampleZ(), static_cast<int32_t>(std::floor((center.y - radius) / Spacing)));
			const int32_t x1 = std::min<int32_t>(MaxSampleX() - 1, static_cast<int32_t>(std::ceil((center.x + radius) / Spacing)));
			const int32_t z1 = std::min<int32_t>(MaxSampleZ() - 1, static_cast<int32_t>(std::ceil((center.y + radius) / Spacing)));
			bool changed = false;
			for (int32_t cz = z0; cz <= z1; ++cz)
			{
				for (int32_t cx = x0; cx <= x1; ++cx)
				{
					const int32_t chX = FloorDiv(cx, static_cast<int32_t>(ChunkCells));
					const int32_t chZ = FloorDiv(cz, static_cast<int32_t>(ChunkCells));
					if (!HasChunk(chX, chZ)) continue;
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

		const int32_t x0 = std::max<int32_t>(MinSampleX(), static_cast<int32_t>(std::floor((center.x - radius) / Spacing)));
		const int32_t z0 = std::max<int32_t>(MinSampleZ(), static_cast<int32_t>(std::floor((center.y - radius) / Spacing)));
		const int32_t x1 = std::min<int32_t>(MaxSampleX(), static_cast<int32_t>(std::ceil((center.x + radius) / Spacing)));
		const int32_t z1 = std::min<int32_t>(MaxSampleZ(), static_cast<int32_t>(std::ceil((center.y + radius) / Spacing)));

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
				if (!HasSample(gx, gz)) continue;
				const float d = glm::length(glm::vec2(static_cast<float>(gx), static_cast<float>(gz)) * Spacing - center) / radius;
				if (d >= 1.0f) continue;
				const float innerEdge = std::clamp(falloff, 0.0f, 0.99f);
				const float w = (1.0f - glm::smoothstep(innerEdge, 1.0f, d)) * strength;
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

	bool TerrainSurfaceV2::StampHeightmapBrush(glm::vec2 center, float radius, float strength, float rotationRad,
		float maxDeltaMeters, const std::vector<float>& stamp01, uint32_t stampW, uint32_t stampH, bool invert)
	{
		if (!m_StrokeActive)
			BeginStroke();
		if (Chunks.empty() || radius < Spacing || strength <= 0.0f || stampW == 0 || stampH == 0
			|| stamp01.size() < static_cast<size_t>(stampW) * stampH)
			return false;

		const int32_t x0 = std::max<int32_t>(MinSampleX(), static_cast<int32_t>(std::floor((center.x - radius) / Spacing)));
		const int32_t z0 = std::max<int32_t>(MinSampleZ(), static_cast<int32_t>(std::floor((center.y - radius) / Spacing)));
		const int32_t x1 = std::min<int32_t>(MaxSampleX(), static_cast<int32_t>(std::ceil((center.x + radius) / Spacing)));
		const int32_t z1 = std::min<int32_t>(MaxSampleZ(), static_cast<int32_t>(std::ceil((center.y + radius) / Spacing)));

		const float c = std::cos(-rotationRad);
		const float s = std::sin(-rotationRad);
		bool changed = false;

		for (int32_t gz = z0; gz <= z1; ++gz)
		{
			for (int32_t gx = x0; gx <= x1; ++gx)
			{
				if (!HasSample(gx, gz)) continue;
				const glm::vec2 rel = (glm::vec2(static_cast<float>(gx), static_cast<float>(gz)) * Spacing - center) / radius;
				const float dist = glm::length(rel);
				if (dist >= 1.0f) continue;
				const glm::vec2 rot{ rel.x * c - rel.y * s, rel.x * s + rel.y * c };
				const float u = rot.x * 0.5f + 0.5f;
				const float v = rot.y * 0.5f + 0.5f;
				if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) continue;

				const float px = u * static_cast<float>(stampW - 1);
				const float py = v * static_cast<float>(stampH - 1);
				const uint32_t sx0 = std::min<uint32_t>(static_cast<uint32_t>(std::floor(px)), stampW - 1);
				const uint32_t sy0 = std::min<uint32_t>(static_cast<uint32_t>(std::floor(py)), stampH - 1);
				const uint32_t sx1 = std::min<uint32_t>(sx0 + 1, stampW - 1);
				const uint32_t sy1 = std::min<uint32_t>(sy0 + 1, stampH - 1);
				const float tx = px - static_cast<float>(sx0);
				const float ty = py - static_cast<float>(sy0);
				const float s00 = stamp01[static_cast<size_t>(sy0) * stampW + sx0];
				const float s10 = stamp01[static_cast<size_t>(sy0) * stampW + sx1];
				const float s01 = stamp01[static_cast<size_t>(sy1) * stampW + sx0];
				const float s11 = stamp01[static_cast<size_t>(sy1) * stampW + sx1];
				const float sample = std::clamp(glm::mix(glm::mix(s00, s10, tx), glm::mix(s01, s11, tx), ty), 0.0f, 1.0f);
				const float falloff = 1.0f - glm::smoothstep(0.65f, 1.0f, dist);

				const uint16_t oldCm = GetHeightCm(gx, gz);
				const float delta = (invert ? -1.0f : 1.0f) * sample * falloff * strength * maxDeltaMeters;
				const float h = std::clamp(oldCm * 0.01f + delta, 0.0f, MaxHeightMeters());
				const uint16_t nextCm = static_cast<uint16_t>(std::lround(h * 100.0f));
				if (nextCm != oldCm)
				{
					SetHeightCm(gx, gz, nextCm);
					changed = true;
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
			RebuildChunkLookup();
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
		PushUndoRecord(std::move(record));
		return true;
	}

	bool TerrainSurfaceV2::Undo()
	{
		if (m_StrokeActive || m_UndoStack.empty())
			return false;
		TerrainStrokeUndoRecord rec = std::move(m_UndoStack.back());
		m_UndoStack.pop_back();
		if (rec.IsFullSnapshot)
		{
			RestoreStateSnapshot(rec.BeforeState);
		}
		else
		{
			for (const auto& delta : rec.Chunks)
				if (delta.ChunkIndex < Chunks.size())
					Chunks[delta.ChunkIndex] = delta.Before;
		}
		m_RedoStack.push_back(std::move(rec));
		return true;
	}

	bool TerrainSurfaceV2::Redo()
	{
		if (m_StrokeActive || m_RedoStack.empty())
			return false;
		TerrainStrokeUndoRecord rec = std::move(m_RedoStack.back());
		m_RedoStack.pop_back();
		if (rec.IsFullSnapshot)
		{
			RestoreStateSnapshot(rec.AfterState);
		}
		else
		{
			for (const auto& delta : rec.Chunks)
				if (delta.ChunkIndex < Chunks.size())
					Chunks[delta.ChunkIndex] = delta.After;
		}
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
		if (edgeFromOwner == 3)
		{
			const int32_t ox = owner.MaxSampleX();
			for (int32_t gz = owner.MinSampleZ(); gz <= owner.MaxSampleZ(); ++gz)
				neighbor.SetHeightCm(neighbor.MinSampleX(), gz - owner.MinSampleZ() + neighbor.MinSampleZ(), owner.GetHeightCm(ox, gz));
		}
		else if (edgeFromOwner == 2)
		{
			const int32_t nx = neighbor.MaxSampleX();
			for (int32_t gz = owner.MinSampleZ(); gz <= owner.MaxSampleZ(); ++gz)
				neighbor.SetHeightCm(nx, gz - owner.MinSampleZ() + neighbor.MinSampleZ(), owner.GetHeightCm(owner.MinSampleX(), gz));
		}
		else if (edgeFromOwner == 1)
		{
			const int32_t oz = owner.MaxSampleZ();
			for (int32_t gx = owner.MinSampleX(); gx <= owner.MaxSampleX(); ++gx)
				neighbor.SetHeightCm(gx - owner.MinSampleX() + neighbor.MinSampleX(), neighbor.MinSampleZ(), owner.GetHeightCm(gx, oz));
		}
		else
		{
			const int32_t nz = neighbor.MaxSampleZ();
			for (int32_t gx = owner.MinSampleX(); gx <= owner.MaxSampleX(); ++gx)
				neighbor.SetHeightCm(gx - owner.MinSampleX() + neighbor.MinSampleX(), nz, owner.GetHeightCm(gx, owner.MinSampleZ()));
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
			metrics.ChunkX = chunk.ChunkX;
			metrics.ChunkZ = chunk.ChunkZ;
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

	uint32_t TerrainSurfaceV2::SelectChunkLOD(const ChunkMetrics& chunk, float pixelsPerMeter, uint32_t currentLod, float pixelErrorPx)
	{
		if (!std::isfinite(pixelsPerMeter) || pixelsPerMeter <= 0) return 0;
		const float exitPx = std::clamp(pixelErrorPx, 0.5f, 32.0f);
		const float enterPx = exitPx * 0.7f; // 1.4 / 2.0 hysteresis ratio
		const uint32_t limit = std::min(chunk.MaxLevel, MaxLodLevel);
		uint32_t lod = std::min(currentLod, limit);
		while (lod && chunk.ErrorsMeters[lod - 1] * pixelsPerMeter > exitPx) --lod;
		while (lod < limit && chunk.ErrorsMeters[lod] * pixelsPerMeter < enterPx) ++lod;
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
		// Snapping a border containing an aperture can move its rim by one cell.
		// Preserve the full-resolution edge on both sides, including sparse tiles.
		for (size_t i = 0; i < Chunks.size(); ++i)
		{
			auto& c = Chunks[i];
			chunkLods[i] = std::min(chunkLods[i], MaxLodLevel);
			if (!c.HasAnyHole()) continue;
			chunkLods[i] = 0;
			auto pin = [&](int dx, int dz) {
				const auto n = FindChunkIndex(c.ChunkX + dx, c.ChunkZ + dz);
				if (n >= 0) chunkLods[n] = 0;
			};
			for (uint32_t k = 0; k < ChunkCells; ++k)
			{
				if (c.IsHole(k, 0)) pin(0, -1);
				if (c.IsHole(k, ChunkCells - 1)) pin(0, 1);
				if (c.IsHole(0, k)) pin(-1, 0);
				if (c.IsHole(ChunkCells - 1, k)) pin(1, 0);
			}
		}

		constexpr int32_t dirs[4][2] = { { 0, -1 }, { 0, 1 }, { -1, 0 }, { 1, 0 } };
		bool changed = true;
		while (changed)
		{
			changed = false;
			for (size_t i = 0; i < Chunks.size(); ++i)
			{
				const auto& c = Chunks[i];
				for (const auto& d : dirs)
				{
					const int32_t nIdx = FindChunkIndex(c.ChunkX + d[0], c.ChunkZ + d[1]);
					if (nIdx < 0) continue;
					const uint32_t nLod = chunkLods[static_cast<size_t>(nIdx)];
					if (chunkLods[i] > nLod + 1)
					{
						chunkLods[i] = nLod + 1;
						changed = true;
					}
				}
			}
		}
	}

	uint8_t TerrainSurfaceV2::ComputeChunkStitchMask(size_t chunkIndex, const std::vector<uint32_t>& chunkLods) const
	{
		if (chunkIndex >= Chunks.size() || chunkIndex >= chunkLods.size())
			return TerrainStitchNone;
		const auto& c = Chunks[chunkIndex];
		const uint32_t lod = chunkLods[chunkIndex];
		uint8_t stitch = TerrainStitchNone;
		if (const int32_t n = FindChunkIndex(c.ChunkX, c.ChunkZ - 1); n >= 0 && chunkLods[static_cast<size_t>(n)] > lod)
			stitch |= TerrainStitchNorth;
		if (const int32_t s = FindChunkIndex(c.ChunkX, c.ChunkZ + 1); s >= 0 && chunkLods[static_cast<size_t>(s)] > lod)
			stitch |= TerrainStitchSouth;
		if (const int32_t w = FindChunkIndex(c.ChunkX - 1, c.ChunkZ); w >= 0 && chunkLods[static_cast<size_t>(w)] > lod)
			stitch |= TerrainStitchWest;
		if (const int32_t e = FindChunkIndex(c.ChunkX + 1, c.ChunkZ); e >= 0 && chunkLods[static_cast<size_t>(e)] > lod)
			stitch |= TerrainStitchEast;
		return stitch;
	}

	void TerrainSurfaceV2::BuildChunkMeshLODByIndex(size_t chunkIndex, uint32_t requestedLod,
		uint8_t stitchMask, std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const
	{
		outVertices.clear();
		outIndices.clear();
		if (chunkIndex >= Chunks.size())
			return;

		const auto& chunk = Chunks[chunkIndex];
		if (chunk.IsAllHoles())
			return;

		uint32_t lod = chunk.HasAnyHole() ? 0u : std::min(requestedLod, MaxLodLevel);
		while (lod && ChunkCells % (1u << lod)) --lod;
		const uint32_t step = 1u << lod;
		const int32_t baseGx = chunk.ChunkX * static_cast<int32_t>(ChunkCells);
		const int32_t baseGz = chunk.ChunkZ * static_cast<int32_t>(ChunkCells);
		const int32_t minGx = MinSampleX();
		const int32_t minGz = MinSampleZ();
		const float invW = 1.0f / static_cast<float>(std::max<uint32_t>(1u, TotalCellsX()));
		const float invH = 1.0f / static_cast<float>(std::max<uint32_t>(1u, TotalCellsZ()));

		const uint32_t side = chunk.Side;
		outVertices.reserve(static_cast<size_t>(side) * side);
		for (uint32_t lz = 0; lz < side; ++lz)
		{
			for (uint32_t lx = 0; lx < side; ++lx)
			{
				const int32_t gx = baseGx + static_cast<int32_t>(lx);
				const int32_t gz = baseGz + static_cast<int32_t>(lz);
				const glm::vec3 pos = LocalOrigin + glm::vec3(gx * Spacing, GetHeightMeters(gx, gz), gz * Spacing);
				const glm::vec3 norm = ComputeSeamlessNormal(gx, gz);
				const float u = static_cast<float>(gx - minGx) * invW;
				const float v = static_cast<float>(gz - minGz) * invH;
				outVertices.emplace_back(pos, norm,
					glm::vec2(u, 1.0f - v),
					glm::vec4(1, 0, 0, 1),
					glm::vec2(u, v));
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
				const bool southEastCorner = (stitchMask & TerrainStitchSouth) && (stitchMask & TerrainStitchEast)
					&& (lx + step == ChunkCells) && (lz + step == ChunkCells)
					&& ((lx % (step * 2)) != 0) && ((lz % (step * 2)) != 0);
				if (southEastCorner)
				{
					// Fan from interior corner 'a' so neither triangle is collinear and no T-junction forms.
					outIndices.insert(outIndices.end(), { a, b, d, a, d, c });
				}
				else
				{
					if (a != b && b != c && a != c)
						outIndices.insert(outIndices.end(), { a, b, c });
					if (c != b && b != d && c != d)
						outIndices.insert(outIndices.end(), { c, b, d });
				}
			}
		}
	}

	void TerrainSurfaceV2::BuildChunkMeshLOD(int32_t chunkX, int32_t chunkZ, uint32_t requestedLod,
		uint8_t stitchMask, std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const
	{
		const int32_t idx = FindChunkIndex(chunkX, chunkZ);
		if (idx < 0)
		{
			outVertices.clear();
			outIndices.clear();
			return;
		}
		BuildChunkMeshLODByIndex(static_cast<size_t>(idx), requestedLod, stitchMask, outVertices, outIndices);
	}

	void TerrainSurfaceV2::BuildFullCollisionMesh(std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const
	{
		outVertices.clear();
		outIndices.clear();
		if (Chunks.empty()) return;

		const int32_t minGx = MinSampleX();
		const int32_t minGz = MinSampleZ();
		const uint32_t sx = TotalSamplesX();
		const uint32_t sz = TotalSamplesZ();
		const float invW = 1.0f / static_cast<float>(std::max<uint32_t>(1u, TotalCellsX()));
		const float invH = 1.0f / static_cast<float>(std::max<uint32_t>(1u, TotalCellsZ()));

		// Deduplicated vertex map over the enclosing sample domain: zero seam duplicates, zero missing-tile phantoms.
		constexpr uint32_t kInvalid = 0xFFFFFFFFu;
		std::vector<uint32_t> sampleToVertex(static_cast<size_t>(sx) * sz, kInvalid);

		for (const auto& chunk : Chunks)
		{
			const int32_t baseGx = chunk.ChunkX * static_cast<int32_t>(ChunkCells);
			const int32_t baseGz = chunk.ChunkZ * static_cast<int32_t>(ChunkCells);
			for (uint32_t lz = 0; lz < chunk.Side; ++lz)
			{
				const uint32_t dz = static_cast<uint32_t>(baseGz + static_cast<int32_t>(lz) - minGz);
				for (uint32_t lx = 0; lx < chunk.Side; ++lx)
				{
					const uint32_t dx = static_cast<uint32_t>(baseGx + static_cast<int32_t>(lx) - minGx);
					sampleToVertex[static_cast<size_t>(dz) * sx + dx] = 1u; // mark occupied
				}
			}
		}

		outVertices.reserve(static_cast<size_t>(sx) * sz);
		for (uint32_t dz = 0; dz < sz; ++dz)
		{
			const int32_t gz = minGz + static_cast<int32_t>(dz);
			for (uint32_t dx = 0; dx < sx; ++dx)
			{
				auto& slot = sampleToVertex[static_cast<size_t>(dz) * sx + dx];
				if (slot == kInvalid) continue;
				const int32_t gx = minGx + static_cast<int32_t>(dx);
				slot = static_cast<uint32_t>(outVertices.size());
				const glm::vec3 pos = LocalOrigin + glm::vec3(gx * Spacing, GetHeightMeters(gx, gz), gz * Spacing);
				const glm::vec3 norm = ComputeSeamlessNormal(gx, gz);
				const float u = static_cast<float>(dx) * invW;
				const float v = static_cast<float>(dz) * invH;
				outVertices.emplace_back(pos, norm,
					glm::vec2(u, 1.0f - v),
					glm::vec4(1, 0, 0, 1),
					glm::vec2(u, v));
			}
		}

		for (const auto& chunk : Chunks)
		{
			if (chunk.IsAllHoles()) continue;
			const int32_t baseGx = chunk.ChunkX * static_cast<int32_t>(ChunkCells);
			const int32_t baseGz = chunk.ChunkZ * static_cast<int32_t>(ChunkCells);
			for (uint32_t lz = 0; lz < ChunkCells; ++lz)
			{
				const uint32_t dz = static_cast<uint32_t>(baseGz + static_cast<int32_t>(lz) - minGz);
				for (uint32_t lx = 0; lx < ChunkCells; ++lx)
				{
					if (chunk.IsHole(lx, lz)) continue;
					const uint32_t dx = static_cast<uint32_t>(baseGx + static_cast<int32_t>(lx) - minGx);
					const uint32_t a = sampleToVertex[static_cast<size_t>(dz) * sx + dx];
					const uint32_t c = sampleToVertex[static_cast<size_t>(dz) * sx + (dx + 1)];
					const uint32_t b = sampleToVertex[static_cast<size_t>(dz + 1) * sx + dx];
					const uint32_t d = sampleToVertex[static_cast<size_t>(dz + 1) * sx + (dx + 1)];
					outIndices.insert(outIndices.end(), { a, b, c, c, b, d });
				}
			}
		}
	}

	void TerrainSurfaceV2::BuildStitchedLodMesh(const std::vector<uint32_t>& chunkLods,
		std::vector<Vertex>& outVertices, std::vector<uint32_t>& outIndices) const
	{
		outVertices.clear();
		outIndices.clear();
		if (Chunks.empty()) return;

		std::vector<uint32_t> clamped(Chunks.size(), 0u);
		for (size_t i = 0; i < std::min(chunkLods.size(), clamped.size()); ++i)
			clamped[i] = std::min(chunkLods[i], MaxLodLevel);
		EnforceNeighborLodDelta(clamped);

		std::vector<Vertex> chunkVerts;
		std::vector<uint32_t> chunkIdx;
		for (size_t i = 0; i < Chunks.size(); ++i)
		{
			const uint32_t lod = clamped[i];
			const uint8_t stitch = ComputeChunkStitchMask(i, clamped);
			BuildChunkMeshLODByIndex(i, lod, stitch, chunkVerts, chunkIdx);
			const uint32_t base = static_cast<uint32_t>(outVertices.size());
			outVertices.insert(outVertices.end(), chunkVerts.begin(), chunkVerts.end());
			outIndices.reserve(outIndices.size() + chunkIdx.size());
			for (uint32_t idx : chunkIdx)
				outIndices.push_back(base + idx);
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
		if (Chunks.empty()) return {};
		const uint32_t cellsX = std::max<uint32_t>(1u, TotalCellsX());
		const uint32_t cellsZ = std::max<uint32_t>(1u, TotalCellsZ());
		const int32_t minGx = MinSampleX();
		const int32_t minGz = MinSampleZ();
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
			const float fz = static_cast<float>(minGz) + (static_cast<float>(z) + 0.5f) / static_cast<float>(texH) * static_cast<float>(cellsZ);
			const int32_t z0 = std::clamp<int32_t>(static_cast<int32_t>(std::floor(fz)), minGz, MaxSampleZ());
			const int32_t z1 = std::min<int32_t>(z0 + 1, MaxSampleZ());
			const float tz = fz - static_cast<float>(z0);

			for (uint32_t x = 0; x < texW; ++x)
			{
				const float fx = static_cast<float>(minGx) + (static_cast<float>(x) + 0.5f) / static_cast<float>(texW) * static_cast<float>(cellsX);
				const int32_t x0 = std::clamp<int32_t>(static_cast<int32_t>(std::floor(fx)), minGx, MaxSampleX());
				const int32_t x1 = std::min<int32_t>(x0 + 1, MaxSampleX());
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
		if (Chunks.empty() || dirLen <= 1e-6f || maxDistance <= 0.0f)
			return result;
		const glm::vec3 o = rayOrigin - LocalOrigin;
		const glm::vec3 d = rayDir / dirLen;

		const glm::vec2 bMin = BoundsMinLocalXZ();
		const glm::vec2 bMax = BoundsMaxLocalXZ();
		float enter = 0.0f, exitT = maxDistance;
		const float mins[2] = { bMin.x, bMin.y };
		const float maxs[2] = { bMax.x, bMax.y };
		const int axes[2] = { 0, 2 };
		for (int i = 0; i < 2; ++i)
		{
			const int axis = axes[i];
			if (std::abs(d[axis]) < 1e-8f)
			{
				if (o[axis] < mins[i] || o[axis] > maxs[i]) return result;
				continue;
			}
			const float tA = (mins[i] - o[axis]) / d[axis];
			const float tB = (maxs[i] - o[axis]) / d[axis];
			enter = std::max(enter, std::min(tA, tB));
			exitT = std::min(exitT, std::max(tA, tB));
		}
		if (enter > exitT)
			return result;

		const int32_t minCx = MinSampleX();
		const int32_t maxCx = MaxSampleX() - 1;
		const int32_t minCz = MinSampleZ();
		const int32_t maxCz = MaxSampleZ() - 1;
		const glm::vec3 start = o + d * enter;
		int32_t cx = std::clamp<int32_t>(static_cast<int32_t>(std::floor(start.x / Spacing)), minCx, maxCx);
		int32_t cz = std::clamp<int32_t>(static_cast<int32_t>(std::floor(start.z / Spacing)), minCz, maxCz);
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

		const int32_t cells = static_cast<int32_t>(ChunkCells);
		for (int32_t step = 0; step < maxSteps && cx >= minCx && cz >= minCz && cx <= maxCx && cz <= maxCz; ++step)
		{
			const int32_t chX = FloorDiv(cx, cells);
			const int32_t chZ = FloorDiv(cz, cells);
			if (HasChunk(chX, chZ) && (ignoreHoles || !IsHoleCell(cx, cz)))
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
					result.ChunkX = chX;
					result.ChunkZ = chZ;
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
		RebuildChunkLookup();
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

		YAML::Emitter out;
		out << YAML::BeginMap;
		out << YAML::Key << "format" << YAML::Value << "TCS2";
		out << YAML::Key << "schema" << YAML::Value << SchemaVersion;
		out << YAML::Key << "manifestVersion" << YAML::Value << nextVersion;
		out << YAML::Key << "localOrigin" << YAML::Value << YAML::Flow << YAML::BeginSeq << LocalOrigin.x << LocalOrigin.y << LocalOrigin.z << YAML::EndSeq;
		out << YAML::Key << "spacing" << YAML::Value << Spacing;
		out << YAML::Key << "chunksX" << YAML::Value << ChunksX;
		out << YAML::Key << "chunksZ" << YAML::Value << ChunksZ;
		out << YAML::Key << "minChunkX" << YAML::Value << MinChunkX;
		out << YAML::Key << "minChunkZ" << YAML::Value << MinChunkZ;
		out << YAML::Key << "maxChunkX" << YAML::Value << MaxChunkX;
		out << YAML::Key << "maxChunkZ" << YAML::Value << MaxChunkZ;
		out << YAML::Key << "sparse" << YAML::Value << IsSparse();
		out << YAML::Key << "chunkCells" << YAML::Value << ChunkCells;
		out << YAML::Key << "heightLimitCm" << YAML::Value << HeightLimitCm;
		out << YAML::Key << "eightLayerMode" << YAML::Value << EightLayerMode;
		out << YAML::Key << "activeLayerCount" << YAML::Value << GetActiveLayerCount();
		out << YAML::Key << "layers" << YAML::Value << YAML::BeginSeq;
		for (const auto& l : Layers)
		{
			out << YAML::BeginMap;
			out << YAML::Key << "id" << YAML::Value << l.Id;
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
			const bool hasSignedMeta = static_cast<bool>(root["minChunkX"] || root["sparse"]);
			const int32_t minX = root["minChunkX"] ? root["minChunkX"].as<int32_t>() : 0;
			const int32_t minZ = root["minChunkZ"] ? root["minChunkZ"].as<int32_t>() : 0;
			const int32_t maxX = root["maxChunkX"] ? root["maxChunkX"].as<int32_t>() : (minX + static_cast<int32_t>(cxCount) - 1);
			const int32_t maxZ = root["maxChunkZ"] ? root["maxChunkZ"].as<int32_t>() : (minZ + static_cast<int32_t>(czCount) - 1);

			if (root["schema"].as<uint32_t>() != SchemaVersion || !cxCount || !czCount || cCells < 8
				|| !std::isfinite(sp) || sp < .25f || !records.IsSequence() || records.size() == 0
				|| records.size() > MaxChunks
				|| (!hasSignedMeta && records.size() != uint64_t(cxCount) * czCount)
				|| (hasSignedMeta && records.size() > uint64_t(cxCount) * czCount))
				throw std::runtime_error("Invalid TCS2 schema, dimensions or chunk count.");

			const auto versionDir = dir / ("v" + std::to_string(manVer));
			std::set<std::pair<int32_t, int32_t>> seen;
			for (const auto& cn : records)
			{
				const int32_t x = cn["x"].as<int32_t>(), z = cn["z"].as<int32_t>();
				if (x < minX || x > maxX || z < minZ || z > maxZ || !seen.emplace(x, z).second)
					throw std::runtime_error("Invalid or duplicate TCS2 chunk coordinate.");
				const auto file = versionDir / ("chunk_" + std::to_string(x) + "_" + std::to_string(z) + ".tcc2");
				const uint64_t side = uint64_t(cCells) + 1;
				if (side > UINT32_MAX / side || std::filesystem::file_size(file) !=
					20 + side * side * 11 + (uint64_t(cCells) * cCells + 7) / 8)
					throw std::runtime_error("Invalid TCS2 chunk size: " + file.string());
			}

			TerrainSurfaceV2 loaded;
			loaded.ChunkCells = cCells;
			loaded.Spacing = sp;
			loaded.ManifestVersion = manVer;
			loaded.Chunks.clear();
			loaded.Chunks.reserve(records.size());
			if (root["localOrigin"] && root["localOrigin"].size() == 3)
				loaded.LocalOrigin = { root["localOrigin"][0].as<float>(), root["localOrigin"][1].as<float>(), root["localOrigin"][2].as<float>() };
			if (root["heightLimitCm"]) loaded.HeightLimitCm = root["heightLimitCm"].as<uint16_t>();
			if (root["eightLayerMode"]) loaded.EightLayerMode = root["eightLayerMode"].as<bool>();
			loaded.ActiveLayerCount = root["activeLayerCount"]
				? std::clamp(root["activeLayerCount"].as<uint32_t>(), 1u, MaxLayers)
				: (loaded.EightLayerMode ? 8u : 4u);

			if (root["layers"] && root["layers"].IsSequence())
			{
				size_t li = 0;
				for (const auto& ln : root["layers"])
				{
					if (li >= MaxLayers) break;
					loaded.Layers[li].Id = ln["id"] ? ln["id"].as<uint32_t>() : static_cast<uint32_t>(li);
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
				auto& chunk = loaded.Chunks.emplace_back();
				chunk.Initialize(x, z, cCells);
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

			loaded.RebuildChunkLookup();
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
