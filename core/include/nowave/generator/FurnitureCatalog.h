// Keys of the built-in furniture styles and items (embedded furniture/styles.json and
// furniture/catalog.json, phase-2 plan 3.7).
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
#pragma once

#include <span>
#include <string_view>

namespace nowave
{
/** Style keys ("living", "studio", ..., "none"), sorted. Static data, thread-safe. */
std::span<const std::string_view> furnitureStyleKeys() noexcept;

/** Item keys ("armchair", "bed", ...), sorted. Static data, thread-safe. */
std::span<const std::string_view> furnitureItemKeys() noexcept;
} // namespace nowave
