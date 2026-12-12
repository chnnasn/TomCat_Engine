#pragma once
#include "Advanced2DAuthoringAssets.h"
#include <glm/glm.hpp>

namespace TomCat {
	struct TimelineAsset
	{
		static constexpr int64_t Ticks = 60000;
		enum class Kind { Brain, Camera, Animator, Signal, Audio, Transform };
		struct Slot
		{
			uint64_t Id = 0;
			std::string Name;
			Kind Type = Kind::Brain;
		};
		struct Key { int64_t Tick = 0; float Value = 0; };
		struct PoseKey
		{
			int64_t Tick=0;
			glm::vec3 Position{0}, RotationDegrees{0}, Scale{1};
		};
		struct Clip
		{
			uint64_t Id = 0;
			int64_t Start = 0, Duration = Ticks;
			uint64_t CameraSlot = 0;
			AssetHandle Source{0};
			uint64_t TreeId = 0, ParameterId = 0;
			int64_t SourceIn = 0, FadeIn = 0, FadeOut = 0;
			float Rate = 1;
			bool Loop = true;
			std::vector<Key> Keys;
			std::vector<PoseKey> Poses;
			float Volume=1;
			PoseKey Pose(int64_t local) const;
			int64_t End() const { return Start + Duration; }
			float Value(int64_t local, float fallback) const;
		};
		struct Marker { uint64_t Id = 0; int64_t Tick = 0; std::string Key; };
		struct Track
		{
			uint64_t Id = 0;
			std::string Name;
			Kind Type = Kind::Signal;
			uint64_t SlotId = 0;
			bool Muted = false;
			std::vector<Clip> Clips;
			std::vector<Marker> Markers;
			bool Solo=false, Locked=false;
			struct Range { const Clip* A = nullptr; const Clip* B = nullptr; float Mix = 0, Weight = 1; };
			Range At(int64_t tick) const;
		};
		int64_t DurationTicks = 6 * Ticks;
		int DisplayRate = 30;
		std::vector<Slot> Slots;
		std::vector<Track> Tracks;
		bool HasSolo() const;
		bool Validate(std::string& error) const;
		bool Encode(std::string& text, std::string& error) const;
		static bool Decode(std::string_view text, TimelineAsset& asset, std::string& error);
		bool VisitAssetReferences(const AuthoringAssetReferenceVisitor& visit) const;
	};
}
