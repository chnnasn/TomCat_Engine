#include "tcpch.h"
#include "ParticleCore.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>

namespace TomCat {

	namespace {

		uint32_t XorShift32(uint32_t& state)
		{
			if (state == 0)
				state = 0x6d2b79f5u;
			state ^= state << 13;
			state ^= state >> 17;
			state ^= state << 5;
			return state;
		}

		float LcgRandom01(uint32_t& state)
		{
			state = 1664525u * state + 1013904223u;
			return static_cast<float>(state >> 8) * (1.0f / 16777216.f);
		}

		glm::mat3 ExtractScaleFreeRotation(const glm::mat4& world)
		{
			glm::mat3 rot(1.0f);
			for (int col = 0; col < 3; ++col)
			{
				const glm::vec3 axis = glm::vec3(world[col]);
				const float len = glm::length(axis);
				rot[col] = len > 1e-6f ? (axis / len)
					: glm::vec3(col == 0 ? 1.0f : 0.0f, col == 1 ? 1.0f : 0.0f, col == 2 ? 1.0f : 0.0f);
			}
			return rot;
		}

		ParticlePlaneState SpawnPlaneParticle(const CompiledParticlePlan& plan,
			uint32_t& rng, const glm::mat4* world)
		{
			const float randAngle = ParticleCore::NextRandom01(rng, plan.SemanticPolicy);
			const float angle = plan.BaseAngleXY + (randAngle - 0.5f) * plan.SpreadRadians;

			float speed = plan.StartSpeed;
			float lifetime = plan.Lifetime;
			float sizeScale = 1.0f;
			float initialRot = 0.0f;

			if (plan.SemanticPolicy != ParticleSemanticPolicy::Legacy2D)
			{
				if (plan.SpeedVariance > 0.0f)
				{
					const float sv = (ParticleCore::NextRandom01(rng, plan.SemanticPolicy) * 2.0f - 1.0f)
						* plan.SpeedVariance;
					speed = std::max(0.0f, speed + sv);
				}
				if (plan.LifetimeVariance > 0.0f)
				{
					const float lv = (ParticleCore::NextRandom01(rng, plan.SemanticPolicy) * 2.0f - 1.0f)
						* plan.LifetimeVariance;
					lifetime = std::max(0.01f, lifetime + lv);
				}
				if (plan.SizeVariance > 0.0f)
				{
					const float szv = (ParticleCore::NextRandom01(rng, plan.SemanticPolicy) * 2.0f - 1.0f)
						* plan.SizeVariance;
					sizeScale = std::max(0.05f, 1.0f + szv);
				}
				if (std::abs(plan.AngularVelocityRad) > 1e-4f)
					initialRot = ParticleCore::NextRandom01(rng, plan.SemanticPolicy) * glm::two_pi<float>();
			}

			glm::vec2 pos{ 0.0f, 0.0f };
			glm::vec2 vel = glm::vec2(std::cos(angle), std::sin(angle)) * speed;

			if (world && plan.SimulationSpace == ParticleSimulationSpace::World)
			{
				const glm::vec3 wp = glm::vec3((*world) * glm::vec4(pos.x, pos.y, 0.0f, 1.0f));
				pos = { wp.x, wp.y };
				const glm::mat3 rot = ExtractScaleFreeRotation(*world);
				const glm::vec3 wv = rot * glm::vec3(vel.x, vel.y, 0.0f);
				vel = { wv.x, wv.y };
			}

			ParticlePlaneState p;
			p.Position = pos;
			p.Velocity = vel;
			p.Age = 0.0f;
			p.MaxAge = lifetime;
			p.StartSize = plan.StartSize;
			p.EndSize = plan.EndSize;
			p.SizeScale = sizeScale;
			p.Rotation = initialRot;
			return p;
		}

		ParticleSpaceState SpawnSpaceParticle(const CompiledParticlePlan& plan,
			uint32_t& rng, const glm::mat4* world)
		{
			auto rnd = [&]() { return ParticleCore::NextRandom01(rng, plan.SemanticPolicy); };
			const float az = rnd() * glm::two_pi<float>();
			const int shapeInt = static_cast<int>(plan.Shape3D);
			const float z = shapeInt == 2 ? rnd()
				: (shapeInt == 3 ? glm::mix(plan.ConeCosAngle, 1.0f, rnd())
					: (2.0f * rnd() - 1.0f));
			const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
			const glm::vec3 direction{ std::cos(az) * r, std::sin(az) * r, z };
			glm::vec3 offset{ 0.0f };
			if (shapeInt == 1 || shapeInt == 2 || shapeInt == 3)
				offset = direction * std::cbrt(rnd()) * plan.ShapeRadius;
			else if (shapeInt == 4)
				offset = (glm::vec3(rnd(), rnd(), rnd()) * 2.0f - 1.0f) * plan.ShapeRadius;

			const float speedVar = plan.SpeedVariance > 0.0f
				? (rnd() * 2.0f - 1.0f) * plan.SpeedVariance : 0.0f;
			const float lifeVar = plan.LifetimeVariance > 0.0f
				? (rnd() * 2.0f - 1.0f) * plan.LifetimeVariance : 0.0f;
			const float sizeVar = plan.SizeVariance > 0.0f
				? (rnd() * 2.0f - 1.0f) * plan.SizeVariance : 0.0f;
			const float maxAge = std::max(0.01f, plan.Lifetime + lifeVar);
			const float sizeScale = std::max(0.05f, 1.0f + sizeVar);
			glm::vec3 vel = direction * (plan.StartSpeed + speedVar);
			if (world && plan.SimulationSpace == ParticleSimulationSpace::World)
			{
				offset = glm::vec3((*world) * glm::vec4(offset, 1.0f));
				vel = ExtractScaleFreeRotation(*world) * vel;
			}
			const float initialRot = std::abs(plan.AngularVelocityRad) > 1e-4f
				? rnd() * glm::two_pi<float>() : 0.0f;
			return { offset, vel, 0.0f, maxAge, sizeScale, initialRot };
		}

	}

	bool ParticleCore::IsSupportedCombination(ParticleDimension dimension,
		ParticleSimulationSpace space, ParticleRenderMode renderMode,
		std::string* outReason)
	{
		if (space != ParticleSimulationSpace::Local && space != ParticleSimulationSpace::World)
		{
			if (outReason) *outReason = "Unknown particle simulation space";
			return false;
		}
		if (dimension == ParticleDimension::XY)
		{
			if (renderMode == ParticleRenderMode::Sprite)
				return true;
			if (outReason)
				*outReason = "XY plane simulation supports Sprite render mode only in this release";
			return false;
		}
		if (dimension == ParticleDimension::XYZ)
		{
			if (renderMode == ParticleRenderMode::Billboard
				|| renderMode == ParticleRenderMode::StretchedBillboard
				|| renderMode == ParticleRenderMode::Mesh)
				return true;
			if (outReason)
				*outReason = "XYZ space simulation supports Billboard, Stretched Billboard, or Mesh render modes only";
			return false;
		}
		if (outReason) *outReason = "Unknown particle dimension";
		return false;
	}

	uint32_t ParticleCore::CanonicalSeed(uint32_t seed, ParticleSemanticPolicy policy)
	{
		if (policy == ParticleSemanticPolicy::Legacy3D)
			return seed == 0 ? 1u : seed;
		return seed == 0 ? 1u : seed;
	}

	float ParticleCore::NextRandom01(uint32_t& state, ParticleSemanticPolicy policy)
	{
		if (policy == ParticleSemanticPolicy::Legacy3D)
			return LcgRandom01(state);
		return static_cast<float>(XorShift32(state) >> 8) * (1.0f / 16777216.0f);
	}

	CompiledParticlePlan ParticleCore::Compile(const ParticleSystemConfig& config)
	{
		CompiledParticlePlan plan;
		plan.Dimension = config.Dimension;
		plan.SimulationSpace = config.SimulationSpace;
		plan.RenderMode = config.RenderMode;
		plan.SemanticPolicy = config.SemanticPolicy;

		if (!IsSupportedCombination(config.Dimension, config.SimulationSpace,
			config.RenderMode, &plan.Diagnostic))
		{
			plan.Valid = false;
			return plan;
		}

		plan.Valid = true;
		plan.Capacity = static_cast<size_t>(std::clamp(config.Capacity, 0, MaxCapacity));
		plan.Duration = std::isfinite(config.Duration) ? std::max(0.001f, config.Duration) : 5.0f;
		plan.Loop = config.Loop;
		plan.EmissionRate = std::isfinite(config.EmissionRate)
			? std::clamp(config.EmissionRate, 0.0f, 1e6f) : 0.0f;
		plan.BurstCount = std::max(0, config.BurstCount);

		glm::vec2 dir = config.DirectionXY;
		const float len = glm::length(dir);
		plan.NormalizedDirectionXY = (std::isfinite(len) && len > 1e-5f)
			? (dir / len) : glm::vec2(1.0f, 0.0f);
		plan.BaseAngleXY = std::atan2(plan.NormalizedDirectionXY.y, plan.NormalizedDirectionXY.x);
		plan.SpreadRadians = glm::radians(std::isfinite(config.SpreadDegrees)
			? std::max(0.0f, config.SpreadDegrees) : 0.0f);

		plan.Shape3D = config.Shape3D;
		plan.ShapeRadius = std::isfinite(config.ShapeRadius) ? std::max(0.0f, config.ShapeRadius) : 0.0f;
		plan.ConeCosAngle = std::cos(glm::radians(std::isfinite(config.ConeAngle)
			? std::clamp(config.ConeAngle, 0.0f, 179.0f) : 25.0f));

		plan.Gravity = glm::vec3(
			std::isfinite(config.Gravity.x) ? config.Gravity.x : 0.0f,
			std::isfinite(config.Gravity.y) ? config.Gravity.y : 0.0f,
			std::isfinite(config.Gravity.z) ? config.Gravity.z : 0.0f);
		plan.Drag = std::isfinite(config.Drag) ? std::max(0.0f, config.Drag) : 0.0f;
		plan.EndSpeedFactor = std::isfinite(config.EndSpeedFactor) ? config.EndSpeedFactor : 1.0f;
		plan.AngularVelocityRad = glm::radians(std::isfinite(config.AngularVelocity)
			? config.AngularVelocity : 0.0f);

		plan.Lifetime = std::isfinite(config.Lifetime) ? std::max(0.0001f, config.Lifetime) : 1.0f;
		plan.StartSpeed = std::isfinite(config.StartSpeed)
			? (config.SemanticPolicy == ParticleSemanticPolicy::Legacy3D
				? config.StartSpeed : std::max(0.0f, config.StartSpeed))
			: 0.0f;
		plan.StartSize = std::isfinite(config.StartSize) ? std::max(0.0f, config.StartSize) : 0.0f;
		plan.EndSize = std::isfinite(config.EndSize) ? std::max(0.0f, config.EndSize) : 0.0f;
		plan.SpeedVariance = std::isfinite(config.SpeedVariance) ? std::max(0.0f, config.SpeedVariance) : 0.0f;
		plan.LifetimeVariance = std::isfinite(config.LifetimeVariance) ? std::max(0.0f, config.LifetimeVariance) : 0.0f;
		plan.SizeVariance = std::isfinite(config.SizeVariance) ? std::max(0.0f, config.SizeVariance) : 0.0f;
		return plan;
	}

	void ParticleCore::Reset(ParticleRuntimeState& state, const ParticleSystemConfig& config)
	{
		state.Initialized = false;
		state.Playing = false;
		state.Emitting = false;
		state.Paused = false;
		state.BurstConsumed = false;
		state.RestartRequired = false;
		state.BoundDimension = config.Dimension;
		state.BoundSpace = config.SimulationSpace;
		state.PlaybackTime = 0.0;
		state.EmissionAccumulator = 0.0;
		state.UnconsumedLagSeconds = 0.0;
		state.RandomState = CanonicalSeed(config.Seed, config.SemanticPolicy);
		state.PlaneParticles.clear();
		state.SpaceParticles.clear();
		state.Plan = Compile(config);
		state.LastDiagnostic = state.Plan.Valid ? std::string{} : state.Plan.Diagnostic;
	}

	void ParticleCore::Initialize(ParticleRuntimeState& state, const ParticleSystemConfig& config)
	{
		Reset(state, config);
		state.Initialized = true;
		if (config.PlayOnStart && state.Plan.Valid)
		{
			state.Playing = true;
			state.Emitting = config.EmissionEnabled;
		}
	}

	void ParticleCore::Play(ParticleRuntimeState& state, const ParticleSystemConfig& config)
	{
		if (!state.Initialized || state.RestartRequired)
		{
			Restart(state, config);
			return;
		}
		state.Paused = false;
		state.Playing = true;
		state.Emitting = config.EmissionEnabled;
	}

	void ParticleCore::Resume(ParticleRuntimeState& state)
	{
		if (state.Paused)
			state.Paused = false;
	}

	void ParticleCore::Pause(ParticleRuntimeState& state)
	{
		if (state.Playing || state.IsAlive())
			state.Paused = true;
	}

	void ParticleCore::StopEmitting(ParticleRuntimeState& state)
	{
		state.Emitting = false;
		// Live particles continue simulating until death (Plan Section 5.3).
		if (state.IsAlive())
			state.Playing = true;
		else
			state.Playing = false;
	}

	void ParticleCore::StopAndClear(ParticleRuntimeState& state)
	{
		state.Playing = false;
		state.Emitting = false;
		state.Paused = false;
		state.BurstConsumed = false;
		state.EmissionAccumulator = 0.0;
		state.PlaneParticles.clear();
		state.SpaceParticles.clear();
	}

	void ParticleCore::Restart(ParticleRuntimeState& state, const ParticleSystemConfig& config)
	{
		Reset(state, config);
		state.Initialized = true;
		if (state.Plan.Valid)
		{
			state.Playing = true;
			state.Emitting = config.EmissionEnabled;
		}
	}

	size_t ParticleCore::Emit(ParticleRuntimeState& state, const ParticleSystemConfig& config,
		int32_t count, const glm::mat4* emitterWorldTransform)
	{
		if (count <= 0)
			return 0;
		state.Plan = Compile(config);
		if (!state.Plan.Valid)
		{
			state.LastDiagnostic = state.Plan.Diagnostic;
			return 0;
		}
		if (!state.Initialized)
		{
			state.Initialized = true;
			state.BoundDimension = config.Dimension;
			state.BoundSpace = config.SimulationSpace;
			state.RandomState = CanonicalSeed(config.Seed, config.SemanticPolicy);
		}
		else if (state.BoundDimension != config.Dimension || state.BoundSpace != config.SimulationSpace)
		{
			state.RestartRequired = true;
			state.LastDiagnostic = "Dimension or SimulationSpace changed; Restart required before emitting";
			return 0;
		}

		const size_t limit = state.Plan.Capacity;
		const size_t current = state.LiveCount();
		if (current >= limit)
			return 0;
		const size_t toEmit = std::min(static_cast<size_t>(count), limit - current);

		if (state.BoundDimension == ParticleDimension::XY)
		{
			state.PlaneParticles.reserve(std::min(limit, current + toEmit));
			for (size_t i = 0; i < toEmit; ++i)
				state.PlaneParticles.push_back(SpawnPlaneParticle(state.Plan, state.RandomState, emitterWorldTransform));
		}
		else
		{
			state.SpaceParticles.reserve(std::min(limit, current + toEmit));
			for (size_t i = 0; i < toEmit; ++i)
				state.SpaceParticles.push_back(SpawnSpaceParticle(state.Plan, state.RandomState, emitterWorldTransform));
		}
		state.Playing = true;
		return toEmit;
	}

	void ParticleCore::Tick(ParticleRuntimeState& state, const ParticleSystemConfig& config,
		float deltaSeconds, const glm::mat4* emitterWorldTransform, bool previewMode)
	{
		if (!config.Enabled || !std::isfinite(deltaSeconds) || deltaSeconds <= 0.0f)
			return;
		if (!state.Initialized)
			Initialize(state, config);
		if (state.Paused)
			return;

		state.Plan = Compile(config);
		if (!state.Plan.Valid)
		{
			state.LastDiagnostic = state.Plan.Diagnostic;
			return;
		}

		if (state.BoundDimension != config.Dimension || state.BoundSpace != config.SimulationSpace)
		{
			state.RestartRequired = true;
			state.LastDiagnostic = "Dimension or SimulationSpace changed; Restart required";
			return;
		}

		// Workload cap on hitch frames (Plan Section 5.3).
		float dt = deltaSeconds;
		if (previewMode)
		{
			dt = std::min(deltaSeconds, 0.1f);
		}
		else if (config.SemanticPolicy == ParticleSemanticPolicy::Unified && deltaSeconds > MaxSimulationStepDelta)
		{
			state.UnconsumedLagSeconds += static_cast<double>(deltaSeconds - MaxSimulationStepDelta);
			dt = MaxSimulationStepDelta;
		}

		const CompiledParticlePlan& plan = state.Plan;
		const bool hasLiveOrPlaying = state.Playing || state.IsAlive();
		if (!hasLiveOrPlaying && config.SemanticPolicy != ParticleSemanticPolicy::Legacy3D)
			return;

		// 1. Integrate existing live particles and remove dead ones.
		if (plan.Dimension == ParticleDimension::XY)
		{
			if (plan.SemanticPolicy == ParticleSemanticPolicy::Legacy2D)
			{
				for (ParticlePlaneState& p : state.PlaneParticles)
				{
					p.Age += dt;
					p.Velocity.y += plan.Gravity.y * dt;
					p.Position += p.Velocity * dt;
				}
			}
			else
			{
				const float drag = plan.Drag > 0.0f ? std::exp(-plan.Drag * dt) : 1.0f;
				const glm::vec2 g2{ plan.Gravity.x, plan.Gravity.y };
				for (ParticlePlaneState& p : state.PlaneParticles)
				{
					p.Age += dt;
					const float life = std::max(0.0001f, p.MaxAge);
					if (p.Age >= life) continue;
					p.Velocity = p.Velocity * drag + g2 * dt;
					p.Position += p.Velocity * dt * glm::mix(1.0f, plan.EndSpeedFactor, p.Age / life);
					p.Rotation += plan.AngularVelocityRad * dt;
				}
			}
			std::erase_if(state.PlaneParticles, [](const ParticlePlaneState& p)
			{
				return p.Age >= std::max(0.0001f, p.MaxAge);
			});
		}
		else
		{
			const float drag = std::exp(-plan.Drag * dt);
			for (ParticleSpaceState& p : state.SpaceParticles)
			{
				p.Age += dt;
				const float life = std::max(0.0001f, p.MaxAge);
				if (p.Age >= life) continue;
				p.Velocity = p.Velocity * drag + plan.Gravity * dt;
				p.Position += p.Velocity * dt * glm::mix(1.0f, plan.EndSpeedFactor, p.Age / life);
				p.Rotation += plan.AngularVelocityRad * dt;
			}
			std::erase_if(state.SpaceParticles, [](const ParticleSpaceState& p)
			{
				return p.Age >= std::max(0.0001f, p.MaxAge);
			});
			// Legacy3D immediately truncated live particles on capacity drop;
			// Unified retains live particles until death and pauses emission.
			if (plan.SemanticPolicy == ParticleSemanticPolicy::Legacy3D
				&& state.SpaceParticles.size() > plan.Capacity)
			{
				state.SpaceParticles.resize(plan.Capacity);
			}
		}

		// 2. Emission scheduling & lifecycle.
		if (plan.SemanticPolicy == ParticleSemanticPolicy::Legacy3D)
		{
			if (!config.EmissionEnabled || !state.Emitting)
			{
				state.BurstConsumed = false;
				state.EmissionAccumulator = 0.0;
				state.PlaybackTime = 0.0;
				if (!state.IsAlive()) state.Playing = false;
				return;
			}
			if (!plan.Loop)
			{
				state.PlaybackTime += static_cast<double>(dt);
				if (state.PlaybackTime > static_cast<double>(plan.Duration))
				{
					if (state.BurstConsumed)
						return;
				}
			}
			state.EmissionAccumulator += static_cast<double>(plan.EmissionRate) * static_cast<double>(dt);
			const double whole = std::floor(state.EmissionAccumulator);
			state.EmissionAccumulator -= whole;
			const size_t currentLive = state.SpaceParticles.size();
			const size_t available = currentLive < plan.Capacity ? (plan.Capacity - currentLive) : 0;
			const double requested = whole + (!state.BurstConsumed ? static_cast<double>(plan.BurstCount) : 0.0);
			const size_t count = static_cast<size_t>(std::min(requested, static_cast<double>(available)));
			state.BurstConsumed = true;
			state.SpaceParticles.reserve(currentLive + count);
			for (size_t i = 0; i < count; ++i)
				state.SpaceParticles.push_back(SpawnSpaceParticle(plan, state.RandomState, emitterWorldTransform));
			return;
		}

		if (!state.Playing || !state.Emitting || !config.EmissionEnabled)
		{
			if (!state.IsAlive())
				state.Playing = false;
			return;
		}

		float emissionDelta = dt;
		if (!plan.Loop)
		{
			const float rem = std::max(static_cast<float>(static_cast<double>(plan.Duration) - state.PlaybackTime), 0.0f);
			emissionDelta = std::min(dt, rem);
			state.PlaybackTime += static_cast<double>(dt);
			if (emissionDelta <= 0.0f)
			{
				state.Emitting = false;
				if (!state.IsAlive())
					state.Playing = false;
				return;
			}
		}
		else
		{
			state.PlaybackTime += static_cast<double>(dt);
			if (plan.Duration > 0.0f)
				state.PlaybackTime = std::fmod(state.PlaybackTime, static_cast<double>(plan.Duration));
		}

		const size_t currentLive = state.LiveCount();
		const size_t available = currentLive < plan.Capacity ? (plan.Capacity - currentLive) : 0;

		size_t emitCount = 0;
		if (plan.SemanticPolicy == ParticleSemanticPolicy::Legacy2D)
		{
			float acc = static_cast<float>(state.EmissionAccumulator) + plan.EmissionRate * emissionDelta;
			const int32_t whole = static_cast<int32_t>(std::floor(acc));
			acc -= static_cast<float>(whole);
			state.EmissionAccumulator = static_cast<double>(acc);
			emitCount = static_cast<size_t>(std::min(std::max(0, whole), static_cast<int32_t>(available)));
		}
		else
		{
			state.EmissionAccumulator += static_cast<double>(plan.EmissionRate) * static_cast<double>(emissionDelta);
			const double whole = std::floor(state.EmissionAccumulator);
			state.EmissionAccumulator -= whole;
			// Burst executes once after Restart on the first active emission tick; Loop does not repeat Burst.
			const double burst = !state.BurstConsumed ? static_cast<double>(plan.BurstCount) : 0.0;
			state.BurstConsumed = true;
			emitCount = static_cast<size_t>(std::min(whole + burst, static_cast<double>(available)));
		}

		if (plan.Dimension == ParticleDimension::XY)
		{
			state.PlaneParticles.reserve(currentLive + emitCount);
			for (size_t i = 0; i < emitCount; ++i)
				state.PlaneParticles.push_back(SpawnPlaneParticle(plan, state.RandomState, emitterWorldTransform));
		}
		else
		{
			state.SpaceParticles.reserve(currentLive + emitCount);
			for (size_t i = 0; i < emitCount; ++i)
				state.SpaceParticles.push_back(SpawnSpaceParticle(plan, state.RandomState, emitterWorldTransform));
		}

		if (!plan.Loop && state.PlaybackTime >= static_cast<double>(plan.Duration))
		{
			state.Emitting = false;
			if (!state.IsAlive())
				state.Playing = false;
		}
	}

	glm::vec4 ParticleCore::EvaluateColor(const ParticleSystemConfig& config, float age, float maxAge)
	{
		const float t = glm::clamp(age / std::max(maxAge, 0.0001f), 0.0f, 1.0f);
		return glm::mix(config.StartColor, config.EndColor, t);
	}

	float ParticleCore::EvaluatePlaneSize(const ParticleSystemConfig& config, const ParticlePlaneState& p)
	{
		const float t = glm::clamp(p.Age / std::max(p.MaxAge, 0.0001f), 0.0f, 1.0f);
		if (config.SemanticPolicy == ParticleSemanticPolicy::Legacy2D)
			return glm::mix(p.StartSize, p.EndSize, t);
		return std::max(0.0f, glm::mix(p.StartSize, p.EndSize, t) * p.SizeScale);
	}

	float ParticleCore::EvaluateSpaceSize(const ParticleSystemConfig& config, const ParticleSpaceState& p)
	{
		const float t = glm::clamp(p.Age / std::max(p.MaxAge, 0.0001f), 0.0f, 1.0f);
		return std::max(0.0f, glm::mix(config.StartSize, config.EndSize, t) * p.SizeScale);
	}

}
