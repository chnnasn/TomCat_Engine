#pragma once
#include "ScriptTypes.h"
#include <vector>
#include <string>

namespace TomCat { class Scene; struct ActionSample; }
namespace TomCat::Scripting {
	struct PlayerActionRequest
	{
		EntityHandleV1 Owner;
		uint64_t Instance, Asset, Map, Action, Sequence;
		double Time;
		ActionSample* Samples;
		uint32_t Slot, Operation, Capacity, Count;
	};
	struct VfxApi
	{
		uint32_t Version = 1, Size = sizeof(VfxApi);
		int32_t(*Spawn)(EntityHandleV1, uint64_t, NativeVector3, uint64_t) = nullptr;
	};
	VfxApi BuildVfxApi();
	struct GameplayAssetsApi
	{
		uint32_t Version = 1, Size = sizeof(GameplayAssetsApi);
		int32_t(*Read)(uint64_t, uint32_t, uint8_t*, uint32_t, uint32_t*) = nullptr;
		int32_t(*Sound)(EntityHandleV1, uint64_t, NativeUtf8View, NativeVector3, uint64_t, uint64_t*) = nullptr;
	};
	GameplayAssetsApi BuildGameplayAssetsApi();
	struct NavigationApi
	{
		uint32_t Version = 1, Size = sizeof(NavigationApi);
		int32_t(*Find)(EntityHandleV1, NativeVector3, NativeVector3*, uint32_t, uint32_t*) = nullptr;
	};
	NavigationApi BuildNavigationApi();
	struct PlayerActionsApi
	{
		uint32_t Version = 1, Size = sizeof(PlayerActionsApi);
		int32_t(*Call)(PlayerActionRequest*) = nullptr;
	};
	PlayerActionsApi BuildPlayerActionsApi();
	struct PlayerActionDebug
	{
		uint64_t Instance, Owner, Map, Dropped, Consumed;
		uint32_t Slot;
		double LastBufferAgeMs;
		size_t Recorded;
		bool Recording;
		std::string Context;
		int32_t Gamepad = -1;
		struct Row { std::string Name; uint64_t Binding, Sequence; float X,Y,Progress; uint32_t Flags; };
		std::vector<Row> Rows;
	};
	std::vector<PlayerActionDebug> InspectPlayerActions();
	bool RecordPlayerActions(uint64_t instance, bool start);
	size_t ReplayPlayerActions(uint64_t instance);
	uint32_t PairedGamepad(Scene& scene, uint32_t slot);
	void ReleasePlayerActions(uint64_t session);
}
