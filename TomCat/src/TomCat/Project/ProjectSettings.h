#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace TomCat {

	// Box2D exposes 16-bit category and mask fields, so project physics layers
	// intentionally use 16 stable slots rather than Unity's 32-slot limit.
	inline constexpr std::size_t Physics2DLayerCount = 16;
	// Fixed timestep bounds shared by validation, the runtime clamp, and the
	// Project Settings panel. Upper bound matches MaximumRuntimeFrameDelta.
	inline constexpr float Physics2DMinimumFixedTimestep = 0.001f;
	inline constexpr float Physics2DMaximumFixedTimestep = 0.25f;

	struct TagsAndLayersSettings
	{
		std::vector<std::string> Tags{ "Untagged" };
		std::array<std::string, Physics2DLayerCount> LayerNames{};

		TagsAndLayersSettings()
		{
			LayerNames[0] = "Default";
		}

		bool operator==(const TagsAndLayersSettings&) const = default;
	};

	struct Physics2DSettings
	{
		std::array<uint16_t, Physics2DLayerCount> CollisionMasks{};
		// World gravity applied to Rigidbody2D bodies (Y down is negative).
		float GravityX = 0.0f;
		float GravityY = -9.8f;
		// Fixed simulation step for scripts, physics, and audio accumulation.
		float FixedTimestep = 1.0f / 60.0f;

		Physics2DSettings()
		{
			CollisionMasks.fill(0xFFFF);
		}

		bool CanLayersCollide(uint8_t layerA, uint8_t layerB) const
		{
			if (layerA >= Physics2DLayerCount || layerB >= Physics2DLayerCount)
				return false;
			return (CollisionMasks[layerA] & (uint16_t(1) << layerB)) != 0;
		}

		void SetLayersCollide(uint8_t layerA, uint8_t layerB, bool enabled)
		{
			if (layerA >= Physics2DLayerCount || layerB >= Physics2DLayerCount)
				return;
			const uint16_t bitA = uint16_t(1) << layerA;
			const uint16_t bitB = uint16_t(1) << layerB;
			if (enabled)
			{
				CollisionMasks[layerA] |= bitB;
				CollisionMasks[layerB] |= bitA;
			}
			else
			{
				CollisionMasks[layerA] &= static_cast<uint16_t>(~bitB);
				CollisionMasks[layerB] &= static_cast<uint16_t>(~bitA);
			}
		}

		bool operator==(const Physics2DSettings&) const = default;
	};

	struct Physics3DProjectSettings
	{
		std::array<uint16_t, Physics2DLayerCount> CollisionMasks{};
		float GravityX = 0.0f;
		float GravityY = -9.81f;
		float GravityZ = 0.0f;
		float FixedTimestep = 1.0f / 60.0f;
		int32_t CollisionSteps = 1;

		Physics3DProjectSettings()
		{
			CollisionMasks.fill(0xFFFF);
		}

		bool CanLayersCollide(uint8_t layerA, uint8_t layerB) const
		{
			if (layerA >= Physics2DLayerCount || layerB >= Physics2DLayerCount)
				return false;
			return (CollisionMasks[layerA] & (uint16_t(1) << layerB)) != 0;
		}

		void SetLayersCollide(uint8_t layerA, uint8_t layerB, bool enabled)
		{
			if (layerA >= Physics2DLayerCount || layerB >= Physics2DLayerCount)
				return;
			const uint16_t bitA = uint16_t(1) << layerA;
			const uint16_t bitB = uint16_t(1) << layerB;
			if (enabled)
			{
				CollisionMasks[layerA] |= bitB;
				CollisionMasks[layerB] |= bitA;
			}
			else
			{
				CollisionMasks[layerA] &= static_cast<uint16_t>(~bitB);
				CollisionMasks[layerB] &= static_cast<uint16_t>(~bitA);
			}
		}

		bool operator==(const Physics3DProjectSettings&) const = default;
	};

	struct ProjectSettings
	{
		TagsAndLayersSettings TagsAndLayers;
		Physics2DSettings Physics2D;
		Physics3DProjectSettings Physics3D;

		bool operator==(const ProjectSettings&) const = default;
	};

}
