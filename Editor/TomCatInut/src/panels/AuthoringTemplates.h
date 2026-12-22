#pragma once

namespace TomCat::AuthoringTemplates {
struct Document { const char* Name; const char* Extension; const char* Text; };
inline constexpr Document TilePalette{
    "New Tile Palette", ".tctilepalette",
    "TomCatTilePalette:\n  Version: 1\n  CellSize: [1, 1]\n  CellGap: [0, 0]\n  Tiles: []\n" };
inline constexpr Document Timeline{
    "New Timeline", ".tctimeline",
    "TomCatTimeline:\n  Version: 1\n  DurationTicks: 360000\n  DisplayRate: 30\n  Slots: []\n  Tracks: []\n" };
inline constexpr Document AnimatorController{
    "New Animator Controller", ".tccontroller",
    "TomCatAnimatorController:\n  Version: 1\n  InitialState: \"\"\n  Parameters: []\n  States: []\n  Transitions: []\n" };
}
