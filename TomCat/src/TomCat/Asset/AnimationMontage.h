#pragma once
#include "Advanced2DAuthoringAssets.h"
#include <string_view>
#include <unordered_map>

namespace TomCat {
	struct AnimationMontage
	{
		static constexpr int64_t Ticks = 60000;
		static constexpr int64_t Limit = Ticks * 60 * 60 * 24;
		struct Segment
		{
			uint64_t Id = 0;
			AssetHandle Clip{0};
			int64_t In = 0, Out = Ticks;
			double Rate = 1;
		};
		struct Section
		{
			uint64_t Id = 0;
			std::string Name;
			int64_t Start = 0;
			uint64_t Next = 0;
		};
		struct Notify
		{
			uint64_t Id = 0, SectionId = 0;
			std::string Key;
			int64_t Offset = 0, Duration = 0;
		};
		std::string SlotKey = "FullBody";
		uint64_t Entry = 1;
		int64_t BlendIn = 4800, BlendOut = 4800;
		std::vector<Segment> Segments;
		std::vector<Section> Sections;
		std::vector<Notify> Notifies;

		bool Validate(std::string& error) const;
		bool Encode(std::string& text, std::string& error) const;
		static bool Decode(std::string_view text, AnimationMontage& out, std::string& error);
		bool VisitAssetReferences(const AuthoringAssetReferenceVisitor& visit) const;
	};

	// Immutable time map shared by the editor and all instances of the same revision.
	struct MontageProgram
	{
		enum class Kind : uint8_t { End = 1, Point, Begin, Ended };
		struct Boundary { int64_t Time; Kind Type; size_t Index; };
		AnimationMontage Asset;
		std::vector<int64_t> Ends;
		std::unordered_map<uint64_t,size_t> ById;
		std::vector<std::vector<Boundary>> Marks;
		int64_t Length(size_t i) const;
		bool Compile(const AnimationMontage& asset, std::string& error);
		std::pair<size_t,double> Sample(int64_t tick) const;
	};
}
