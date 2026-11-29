// Limits of the room generator and the scene format (phase-2 plan 3.11). The scene parser, the
// generator and the C API check them. User folder limits: <nowave/material/MaterialLibrary.h>.
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
#pragma once

#include <cstddef>
#include <cstdint>

namespace nowave
{
inline constexpr float kMinRoomWidthM = 1.0f;   // width (x) and length (z)
inline constexpr float kMaxRoomWidthM = 100.0f;
inline constexpr float kMinRoomHeightM = 1.8f;  // height (y)
inline constexpr float kMaxRoomHeightM = 40.0f;
inline constexpr int32_t kMinFloorPlanWalls = 3;
inline constexpr int32_t kMaxFloorPlanWalls = 32;
inline constexpr float kMaxFloorPlanRotationDegrees = 360.0f; // allowed: -360..360
inline constexpr float kMinPatchSizeM = 0.25f;
inline constexpr float kMaxPatchSizeM = 4.0f;
inline constexpr std::size_t kMaxSceneTriangles = 250000;     // more is an error
inline constexpr std::size_t kMaxSharesPerSurface = 16;       // material shares per surface
inline constexpr float kMaxSharePercent = 100.0f;             // percent 0..100, sum <= 100
inline constexpr float kMaxFurnishingDensity = 1.0f;          // density 0..1
inline constexpr std::size_t kMaxGeneratedFurniture = 500;
inline constexpr std::size_t kMaxManualFurniture = 200;       // added pieces
inline constexpr std::size_t kMaxKeepClearZones = 32;
inline constexpr std::size_t kMaxSceneMaterials = 256;        // embedded + referenced
inline constexpr std::size_t kSceneJsonMaxBytes = 4 * 1024 * 1024;
inline constexpr std::size_t kFurnitureIdMaxBytes = 63;       // "<item>-<n>" or a manual id
} // namespace nowave
