#include "tcpch.h"
#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Scene/ParticleCore.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace TomCat {

	namespace {
		bool CoordinateLess(const TilemapCell& left, const TilemapCell& right)
		{
			return left.Coordinate.y != right.Coordinate.y
				? left.Coordinate.y < right.Coordinate.y
				: left.Coordinate.x < right.Coordinate.x;
		}

		uint64_t CoordinateKey(glm::ivec2 coordinate)
		{
			return (static_cast<uint64_t>(static_cast<uint32_t>(coordinate.x)) << 32)
				| static_cast<uint32_t>(coordinate.y);
		}

		uint32_t NextRandom(uint32_t& state)
		{
			if (state == 0)
				state = 0x6d2b79f5u;
			state ^= state << 13;
			state ^= state >> 17;
			state ^= state << 5;
			return state;
		}

		float RandomUnit(uint32_t& state)
		{
			return static_cast<float>(NextRandom(state) >> 8)
				* (1.0f / 16777216.0f);
		}
	}

	namespace Tilemap2DRuntime {
		namespace {
			glm::vec3 SwizzlePosition(glm::vec3 value, GridCellSwizzle2D swizzle)
			{
				switch (swizzle)
				{
					case GridCellSwizzle2D::XZY: return { value.x, value.z, value.y };
					case GridCellSwizzle2D::YXZ: return { value.y, value.x, value.z };
					case GridCellSwizzle2D::YZX: return { value.y, value.z, value.x };
					case GridCellSwizzle2D::ZXY: return { value.z, value.x, value.y };
					case GridCellSwizzle2D::ZYX: return { value.z, value.y, value.x };
					case GridCellSwizzle2D::XYZ:
					default: return value;
				}
			}
		}
		void Normalize(Tilemap2D& tilemap)
		{
			std::unordered_map<uint64_t, size_t> lastIndex;
			lastIndex.reserve(tilemap.Cells.size());
			for (size_t i = 0; i < tilemap.Cells.size(); ++i)
				lastIndex[CoordinateKey(tilemap.Cells[i].Coordinate)] = i;

			std::vector<TilemapCell> normalized;
			normalized.reserve(lastIndex.size());
			for (size_t i = 0; i < tilemap.Cells.size(); ++i)
			{
				const TilemapCell& cell = tilemap.Cells[i];
				if (lastIndex[CoordinateKey(cell.Coordinate)] == i)
				{
					TilemapCell copy = cell;
					copy.RotationQuarterTurns = ((copy.RotationQuarterTurns % 4) + 4) % 4;
					normalized.push_back(std::move(copy));
				}
			}
			std::sort(normalized.begin(), normalized.end(), CoordinateLess);
			tilemap.Cells = std::move(normalized);
		}

		const TilemapCell* FindCell(const Tilemap2D& tilemap, glm::ivec2 coordinate)
		{
			const auto found = std::lower_bound(tilemap.Cells.begin(), tilemap.Cells.end(),
				TilemapCell{ coordinate }, CoordinateLess);
			return found != tilemap.Cells.end() && found->Coordinate == coordinate
				? &*found : nullptr;
		}

		bool SetCell(Tilemap2D& tilemap, TilemapCell cell)
		{
			cell.RotationQuarterTurns = ((cell.RotationQuarterTurns % 4) + 4) % 4;
			auto found = std::lower_bound(tilemap.Cells.begin(), tilemap.Cells.end(),
				cell, CoordinateLess);
			if (found != tilemap.Cells.end() && found->Coordinate == cell.Coordinate)
			{
				if (found->SpriteHandle == cell.SpriteHandle && found->Tint == cell.Tint
					&& found->FlipX == cell.FlipX && found->FlipY == cell.FlipY
					&& found->Collision == cell.Collision
					&& found->RotationQuarterTurns == cell.RotationQuarterTurns)
					return false;
				*found = std::move(cell);
				return true;
			}
			tilemap.Cells.insert(found, std::move(cell));
			return true;
		}

		bool EraseCell(Tilemap2D& tilemap, glm::ivec2 coordinate)
		{
			auto found = std::lower_bound(tilemap.Cells.begin(), tilemap.Cells.end(),
				TilemapCell{ coordinate }, CoordinateLess);
			if (found == tilemap.Cells.end() || found->Coordinate != coordinate)
				return false;
			tilemap.Cells.erase(found);
			return true;
		}

		glm::mat4 GetCellTransform(const Tilemap2D& tilemap,
			const TilemapCell& cell)
		{
			return GetCellTransform(tilemap, cell, nullptr);
		}

		glm::mat4 GetCellTransform(const Tilemap2D& tilemap,
			const TilemapCell& cell, const Grid2D* grid)
		{
			const glm::vec2 cellSize = grid ? grid->CellSize : tilemap.CellSize;
			const glm::vec2 cellGap = grid ? grid->CellGap : tilemap.CellGap;
			const glm::vec2 stride = cellSize + cellGap;
			const float x = static_cast<float>(cell.Coordinate.x);
			const float y = static_cast<float>(cell.Coordinate.y);
			glm::vec3 position(x * stride.x, y * stride.y, 0.0f);
			const GridCellLayout2D layout = grid
				? grid->Layout : GridCellLayout2D::Rectangle;
			switch (layout)
			{
				case GridCellLayout2D::Isometric:
				case GridCellLayout2D::IsometricZAsY:
					position = { (x - y) * stride.x * 0.5f,
						(x + y) * stride.y * 0.5f, 0.0f };
					break;
                case GridCellLayout2D::HexagonFlatTop:
                    position = { x * stride.x * 0.75f,
                        (y + ((cell.Coordinate.x & 1) ? 0.5f : 0.0f)) * stride.y, 0.0f };
                    break;
				case GridCellLayout2D::Hexagon:
					position = { (x + ((cell.Coordinate.y & 1) ? 0.5f : 0.0f))
						* stride.x, y * stride.y * 0.75f, 0.0f };
					break;
				case GridCellLayout2D::Rectangle:
				default:
					break;
			}
			if (grid)
				position = SwizzlePosition(position, grid->Swizzle);
			glm::mat4 result = glm::translate(glm::mat4(1.0f), position);
			result = glm::rotate(result,
				glm::radians(90.0f * static_cast<float>(cell.RotationQuarterTurns)),
				glm::vec3(0.0f, 0.0f, 1.0f));
			const glm::vec2 signedSize(
				cell.FlipX ? -cellSize.x : cellSize.x,
				cell.FlipY ? -cellSize.y : cellSize.y);
			return glm::scale(result, glm::vec3(signedSize, 1.0f));
		}

		uint64_t GetCellRenderOrder(glm::ivec2 coordinate,
			TilemapSortOrder2D sortOrder)
		{
			// Flipping the sign bit maps signed integer order to unsigned order.
			uint32_t x = static_cast<uint32_t>(coordinate.x) ^ 0x80000000u;
			uint32_t y = static_cast<uint32_t>(coordinate.y) ^ 0x80000000u;
			if (sortOrder == TilemapSortOrder2D::BottomRight
				|| sortOrder == TilemapSortOrder2D::TopRight)
				x = ~x;
			if (sortOrder == TilemapSortOrder2D::TopLeft
				|| sortOrder == TilemapSortOrder2D::TopRight)
				y = ~y;
			return (static_cast<uint64_t>(y) << 32) | x;
		}

		bool SupportsCollisionMerging(const Grid2D* grid)
		{
			return !grid || grid->Layout == GridCellLayout2D::Rectangle;
		}

		std::vector<CollisionRect2D> GenerateCollisionRects(
			const Tilemap2D& tilemap, const Grid2D* grid)
		{
			std::vector<CollisionRect2D> rects;
			if (!SupportsCollisionMerging(grid))
				return rects;

			// Coordinate order is made explicit here so the merge output does not
			// depend on the sparse vector's incidental order.
			std::vector<glm::ivec2> origins;
			origins.reserve(tilemap.Cells.size());
			for (const TilemapCell& cell : tilemap.Cells)
				if (cell.Collision == TilemapCollisionMode2D::Solid)
					origins.push_back(cell.Coordinate);
			std::sort(origins.begin(), origins.end(),
				[](const glm::ivec2& left, const glm::ivec2& right)
				{
					return left.y != right.y ? left.y < right.y
						: left.x < right.x;
				});
			origins.erase(std::unique(origins.begin(), origins.end()),
				origins.end());

			std::unordered_set<uint64_t> covered;
			covered.reserve(origins.size() * 2 + 1);
			const auto expandable = [&origins, &covered](glm::ivec2 coordinate)
			{
				return std::binary_search(origins.begin(), origins.end(),
					coordinate, [](const glm::ivec2& left, const glm::ivec2& right)
					{
						return left.y != right.y ? left.y < right.y
							: left.x < right.x;
					})
					&& !covered.contains(CoordinateKey(coordinate));
			};

			for (const glm::ivec2& origin : origins)
			{
				if (covered.contains(CoordinateKey(origin)))
					continue;
				glm::ivec2 max = origin;
				while (max.x < std::numeric_limits<int32_t>::max()
					&& expandable({ max.x + 1, max.y }))
					++max.x;
				while (max.y < std::numeric_limits<int32_t>::max())
				{
					bool rowFull = true;
					for (int32_t x = origin.x; x <= max.x; ++x)
						if (!expandable({ x, max.y + 1 }))
						{
							rowFull = false;
							break;
						}
					if (!rowFull)
						break;
					++max.y;
				}
				rects.push_back(CollisionRect2D{ origin, max });
				for (int32_t y = origin.y; y <= max.y; ++y)
					for (int32_t x = origin.x; x <= max.x; ++x)
						covered.insert(CoordinateKey({ x, y }));
			}
			return rects;
		}
	}

	namespace ParticleSystem2DRuntime {
		namespace {
			ParticleSystemConfig ToLegacy2DConfig(const ParticleSystem2D& system)
			{
				ParticleSystemConfig cfg;
				cfg.Enabled = system.Enabled;
				cfg.PlayOnStart = system.PlayOnStart;
				cfg.Dimension = ParticleDimension::XY;
				cfg.SimulationSpace = ParticleSimulationSpace::Local;
				cfg.SemanticPolicy = ParticleSemanticPolicy::Legacy2D;
				cfg.Duration = system.Duration;
				cfg.Loop = system.Loop;
				cfg.Capacity = system.MaxParticles;
				cfg.Lifetime = system.StartLifetime;
				cfg.StartSpeed = system.StartSpeed;
				cfg.StartSize = system.StartSize;
				cfg.EndSize = system.EndSize;
				cfg.Seed = system.Seed;
				cfg.EmissionEnabled = true;
				cfg.EmissionRate = system.EmissionRate;
				cfg.BurstCount = 0;
				cfg.DirectionXY = system.Direction;
				cfg.SpreadDegrees = system.SpreadDegrees;
				cfg.Gravity = { 0.0f, -9.81f * system.GravityScale, 0.0f };
				cfg.StartColor = system.StartColor;
				cfg.EndColor = system.EndColor;
				cfg.RenderMode = ParticleRenderMode::Sprite;
				cfg.SpriteAsset = system.SpriteHandle;
				cfg.SortingLayer = system.SortingLayer;
				cfg.OrderInLayer = system.OrderInLayer;
				return cfg;
			}
		}

		void Reset(ParticleSystem2D& system)
		{
			system.RuntimePlaying = false;
			system.RuntimeInitialized = false;
			system.RuntimeTime = 0.0f;
			system.RuntimeEmissionAccumulator = 0.0f;
			system.RuntimeRandomState = ParticleCore::CanonicalSeed(system.Seed, ParticleSemanticPolicy::Legacy2D);
			system.RuntimeParticles.clear();
		}

		void Play(ParticleSystem2D& system, bool restart)
		{
			if (restart)
			{
				system.RuntimeTime = 0.0f;
				system.RuntimeEmissionAccumulator = 0.0f;
				system.RuntimeRandomState = ParticleCore::CanonicalSeed(system.Seed, ParticleSemanticPolicy::Legacy2D);
				system.RuntimeParticles.clear();
			}
			system.RuntimeInitialized = true;
			system.RuntimePlaying = true;
		}

		void Stop(ParticleSystem2D& system, bool clear)
		{
			system.RuntimePlaying = false;
			if (clear)
				system.RuntimeParticles.clear();
		}

		void Update(ParticleSystem2D& system, float deltaSeconds)
		{
			if (!system.Enabled || !std::isfinite(deltaSeconds) || deltaSeconds <= 0.0f)
				return;

			const ParticleSystemConfig cfg = ToLegacy2DConfig(system);
			ParticleRuntimeState coreState;
			coreState.Initialized = system.RuntimeInitialized;
			coreState.Playing = system.RuntimePlaying || !system.RuntimeParticles.empty();
			coreState.Emitting = system.RuntimePlaying;
			coreState.Paused = false;
			coreState.BoundDimension = ParticleDimension::XY;
			coreState.BoundSpace = ParticleSimulationSpace::Local;
			coreState.PlaybackTime = static_cast<double>(system.RuntimeTime);
			coreState.EmissionAccumulator = static_cast<double>(system.RuntimeEmissionAccumulator);
			coreState.RandomState = system.RuntimeRandomState;
			coreState.PlaneParticles.resize(system.RuntimeParticles.size());
			for (size_t i = 0; i < system.RuntimeParticles.size(); ++i)
			{
				const Particle2D& src = system.RuntimeParticles[i];
				coreState.PlaneParticles[i] = { src.Position, src.Velocity, src.Age,
					src.Lifetime, src.StartSize, src.EndSize, 1.0f, 0.0f };
			}

			ParticleCore::Tick(coreState, cfg, deltaSeconds, nullptr, false);

			system.RuntimeInitialized = coreState.Initialized;
			system.RuntimePlaying = coreState.Emitting;
			system.RuntimeTime = static_cast<float>(coreState.PlaybackTime);
			system.RuntimeEmissionAccumulator = static_cast<float>(coreState.EmissionAccumulator);
			system.RuntimeRandomState = coreState.RandomState;
			system.RuntimeParticles.resize(coreState.PlaneParticles.size());
			for (size_t i = 0; i < coreState.PlaneParticles.size(); ++i)
			{
				const ParticlePlaneState& dst = coreState.PlaneParticles[i];
				system.RuntimeParticles[i] = { dst.Position, dst.Velocity, dst.Age,
					dst.MaxAge, dst.StartSize, dst.EndSize };
			}
		}

		glm::vec4 EvaluateColor(const ParticleSystem2D& system,
			const Particle2D& particle)
		{
			const float normalizedAge = glm::clamp(
				particle.Age / std::max(particle.Lifetime, 0.0001f), 0.0f, 1.0f);
			return glm::mix(system.StartColor, system.EndColor, normalizedAge);
		}

		float EvaluateSize(const Particle2D& particle)
		{
			const float normalizedAge = glm::clamp(
				particle.Age / std::max(particle.Lifetime, 0.0001f), 0.0f, 1.0f);
			return glm::mix(particle.StartSize, particle.EndSize, normalizedAge);
		}
	}

	namespace Light2DRuntime {
		float EvaluateAttenuation(float distance, float radius, float falloff)
		{
			if (!std::isfinite(distance) || !std::isfinite(radius)
				|| !std::isfinite(falloff) || radius <= 0.0f)
				return 0.0f;
			const float linear = glm::clamp(1.0f - std::max(distance, 0.0f) / radius,
				0.0f, 1.0f);
			return std::pow(linear, std::max(falloff, 0.0001f));
		}
	}

}
