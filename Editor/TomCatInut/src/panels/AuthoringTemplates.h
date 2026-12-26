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
inline constexpr Document MeshCollider{
    "MeshCollider", ".tccollider",
    "TomCatMeshCollider:\n  Version: 1\n  SourceMesh: 0\n  Shapes:\n    - ShapeId: 1\n      Name: Box_1\n      Kind: Box\n      Center: [0, 0, 0]\n      Rotation: [0, 0, 0, 1]\n      HalfExtents: [0.5, 0.5, 0.5]\n      Radius: 0.5\n      CylinderHalfHeight: 0.5\n      AllParts: true\n" };
inline constexpr Document PhysicsAsset{
    "PhysicsAsset", ".tcphysics",
    "TomCatPhysicsAsset:\n  Version: 1\n  SourceMesh: 0\n  SkeletonSignature: 0\n  TotalMass: 75\n  RecoverBlendDuration: 0.35\n  StartPhysical: false\n  Bones:\n    - BonePath: Hips\n      ParentPath: \"\"\n      MassWeight: 1\n      CapsuleRadius: 0.16\n      CapsuleHalfHeight: 0.2\n      FitLocked: false\n      LimitsEnabled: true\n      SwingConeDeg: 45\n      TwistMinDeg: -30\n      TwistMaxDeg: 30\n" };
inline constexpr Document ProceduralGraph{
    "ProceduralGraph", ".tcpcg",
    R"({"Version":1,"Seed":1,"Side":8,"CellSize":32,"Prototypes":1,"MinNormalY":0.8})" };
}
