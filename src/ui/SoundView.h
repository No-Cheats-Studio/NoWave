// Settings of the sound visualisation in the 3D view (plugin UI only, not part of the core).
#pragma once

#include <cstdint>

namespace nowave
{
// Sound visualisation in the 3D view. Rays is the debug view.
enum class SoundViewMode : int32_t
{
    Off = 0,
    Cloud
};

enum class SoundViewBand : int32_t
{
    Broadband = 0,
    Low,
    Mid,
    High
};

// Arrival classes are derived from the reflection index of a segment.
enum class ArrivalFilter : int32_t
{
    All = 0,
    Direct,
    Early,
    Late
};
inline constexpr int kEarlyReflectionMax = 3;
} // namespace nowave
