#pragma once

#include "TomCat/Asset/Asset.h"
#include "TomCat/Core/Base.h"

#include <cstdint>
#include <string>
#include <vector>
#include <glm/glm.hpp>

namespace TomCat {

	enum class ParticleDimension : int32_t
	{
		XY = 0,
		XYZ = 1
	};

	enum class ParticleSimulationSpace : int32_t
	{
		Local = 0,
		World = 1
	};

	enum class ParticleRenderMode : int32_t
	{
		Sprite = 0,
		Billboard = 1,
		StretchedBillboard = 2,
		Mesh = 3
	};

	enum class ParticleShape3D : int32_t
	{
		Point = 0,
		Sphere = 1,
		Hemisphere = 2,
		Cone = 3,
		Box = 4
	};

	// Explicit semantic policy for migrated legacy emitters vs newly authored unified emitters.
	// Only the offline migrator produces Legacy2D / Legacy3D; newly created components always use Unified.
	enum class ParticleSemanticPolicy : int32_t
	{
		Unified = 0,
		Legacy2D = 1,
		Legacy3D = 2
	};

	// Compact per-particle storage for XY plane simulation (never carries 3D/mesh bloat).
	struct ParticlePlaneState
	{
		glm::vec2 Position{ 0.0f };
		glm::vec2 Velocity{ 0.0f };
		float Age = 0.0f;
		float MaxAge = 1.0f;
		float StartSize = 0.2f;
		float EndSize = 0.0f;
		float SizeScale = 1.0f;
		float Rotation = 0.0f;
	};

	// Compact per-particle storage for XYZ space simulation.
	struct ParticleSpaceState
	{
		glm::vec3 Position{ 0.0f };
		glm::vec3 Velocity{ 0.0f };
		float Age = 0.0f;
		float MaxAge = 1.0f;
		float SizeScale = 1.0f;
		float Rotation = 0.0f;
	};

	struct ParticleSystemConfig
	{
		// Main
		bool Enabled = true;
		bool PlayOnStart = true;
		ParticleDimension Dimension = ParticleDimension::XYZ;
		ParticleSimulationSpace SimulationSpace = ParticleSimulationSpace::Local;
		ParticleSemanticPolicy SemanticPolicy = ParticleSemanticPolicy::Unified;
		float Duration = 5.0f;
		bool Loop = true;
		int32_t Capacity = 256;
		float Lifetime = 1.0f;
		float StartSpeed = 1.0f;
		float StartSize = 0.2f;
		uint32_t Seed = 1;

		// Emission
		bool EmissionEnabled = true;
		float EmissionRate = 10.0f;
		int32_t BurstCount = 0;

		// Shape
		glm::vec2 DirectionXY{ 1.0f, 0.0f };
		float SpreadDegrees = 25.0f;
		ParticleShape3D Shape3D = ParticleShape3D::Point;
		float ShapeRadius = 0.1f; // Shared HalfExtent for Box
		float ConeAngle = 25.0f;

		// Motion
		glm::vec3 Gravity{ 0.0f, -1.0f, 0.0f };
		float Drag = 0.0f;
		float EndSpeedFactor = 1.0f;
		float AngularVelocity = 0.0f; // Degrees per second

		// Appearance
		glm::vec4 StartColor{ 1.0f };
		glm::vec4 EndColor{ 1.0f, 1.0f, 1.0f, 0.0f };
		float EndSize = 0.0f;

		// Variation
		float SpeedVariance = 0.0f;
		float LifetimeVariance = 0.0f;
		float SizeVariance = 0.0f;

		// Renderer
		ParticleRenderMode RenderMode = ParticleRenderMode::Billboard;
		AssetHandle SpriteAsset = AssetHandle(0);
		int32_t SortingLayer = 0;
		int32_t OrderInLayer = 0;
		AssetHandle TextureAsset = AssetHandle(0);
		AssetHandle MeshAsset = AssetHandle(0);
		float Stretch = 1.0f;
		bool Additive = false;

		// Texture Sheet
		int32_t TextureSheetColumns = 1;
		int32_t TextureSheetRows = 1;
	};

	struct CompiledParticlePlan
	{
		bool Valid = false;
		std::string Diagnostic;
		ParticleDimension Dimension = ParticleDimension::XYZ;
		ParticleSimulationSpace SimulationSpace = ParticleSimulationSpace::Local;
		ParticleRenderMode RenderMode = ParticleRenderMode::Billboard;
		ParticleSemanticPolicy SemanticPolicy = ParticleSemanticPolicy::Unified;
		size_t Capacity = 0;
		float Duration = 5.0f;
		bool Loop = true;
		float EmissionRate = 0.0f;
		int32_t BurstCount = 0;
		glm::vec2 NormalizedDirectionXY{ 1.0f, 0.0f };
		float BaseAngleXY = 0.0f;
		float SpreadRadians = 0.0f;
		ParticleShape3D Shape3D = ParticleShape3D::Point;
		float ShapeRadius = 0.0f;
		float ConeCosAngle = 1.0f;
		glm::vec3 Gravity{ 0.0f };
		float Drag = 0.0f;
		float EndSpeedFactor = 1.0f;
		float AngularVelocityRad = 0.0f;
		float Lifetime = 1.0f;
		float StartSpeed = 1.0f;
		float StartSize = 0.2f;
		float EndSize = 0.0f;
		float SpeedVariance = 0.0f;
		float LifetimeVariance = 0.0f;
		float SizeVariance = 0.0f;
	};

	struct ParticleRuntimeState
	{
		bool Initialized = false;
		bool Playing = false;
		bool Emitting = false;
		bool Paused = false;
		bool BurstConsumed = false;
		bool RestartRequired = false;

		ParticleDimension BoundDimension = ParticleDimension::XYZ;
		ParticleSimulationSpace BoundSpace = ParticleSimulationSpace::Local;

		double PlaybackTime = 0.0;
		double EmissionAccumulator = 0.0;
		double UnconsumedLagSeconds = 0.0;
		uint32_t RandomState = 1;

		std::vector<ParticlePlaneState> PlaneParticles;
		std::vector<ParticleSpaceState> SpaceParticles;

		CompiledParticlePlan Plan;
		std::string LastDiagnostic;

		size_t LiveCount() const
		{
			return BoundDimension == ParticleDimension::XY
				? PlaneParticles.size() : SpaceParticles.size();
		}
		bool IsAlive() const { return LiveCount() > 0; }
		bool IsPlaying() const { return Playing && !Paused; }
		bool IsEmitting() const { return Playing && !Paused && Emitting; }
		bool IsPaused() const { return Paused; }
	};

	class ParticleCore final
	{
	public:
		static constexpr int32_t MaxCapacity = 100000;
		static constexpr float MaxSimulationStepDelta = 0.25f;

		// Validated capability matrix (Plan Section 5.1).
		static bool IsSupportedCombination(ParticleDimension dimension,
			ParticleSimulationSpace space, ParticleRenderMode renderMode,
			std::string* outReason = nullptr);

		static CompiledParticlePlan Compile(const ParticleSystemConfig& config);

		static void Reset(ParticleRuntimeState& state, const ParticleSystemConfig& config);
		static void Initialize(ParticleRuntimeState& state, const ParticleSystemConfig& config);

		// Explicit playback controls (Plan Section 5.3).
		static void Play(ParticleRuntimeState& state, const ParticleSystemConfig& config);
		static void Resume(ParticleRuntimeState& state);
		static void Pause(ParticleRuntimeState& state);
		static void StopEmitting(ParticleRuntimeState& state);
		static void StopAndClear(ParticleRuntimeState& state);
		static void Restart(ParticleRuntimeState& state, const ParticleSystemConfig& config);

		// Emit count particles immediately using the system's deterministic RNG & shape.
		static size_t Emit(ParticleRuntimeState& state, const ParticleSystemConfig& config,
			int32_t count, const glm::mat4* emitterWorldTransform = nullptr);

		// Advance simulation by deltaSeconds. If emitterWorldTransform is non-null and
		// SimulationSpace == World, newly emitted particles are transformed into world space.
		static void Tick(ParticleRuntimeState& state, const ParticleSystemConfig& config,
			float deltaSeconds, const glm::mat4* emitterWorldTransform = nullptr,
			bool previewMode = false);

		// Evaluation helpers.
		static glm::vec4 EvaluateColor(const ParticleSystemConfig& config, float age, float maxAge);
		static float EvaluatePlaneSize(const ParticleSystemConfig& config, const ParticlePlaneState& p);
		static float EvaluateSpaceSize(const ParticleSystemConfig& config, const ParticleSpaceState& p);

		// Deterministic RNG primitives (exposed for compatibility & testing).
		static uint32_t CanonicalSeed(uint32_t seed, ParticleSemanticPolicy policy);
		static float NextRandom01(uint32_t& state, ParticleSemanticPolicy policy);
	};

}
