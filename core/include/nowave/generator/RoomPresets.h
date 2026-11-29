// The six room presets. Since phase 2 they belong to the generator module and become scenes
// (P2-07); keys, legacy keys, display names and this API stay unchanged.
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
#pragma once

#include <nowave/generator/SceneDocument.h>
#include <nowave/material/Diagnostics.h>
#include <nowave/scene/RoomMesh.h>

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace nowave
{
enum class RoomPresetId
{
    Studio,
    ConcertHall,
    GlassAtrium,
    LivingRoom,
    ParkingGarage,
    Classroom
};

struct RoomPresetInfo
{
    RoomPresetId id;
    const char* key;
    const char* displayName;
    const char* description;
};

class RoomPresets
{
public:
    static const std::vector<RoomPresetInfo>& getAll();
    /** Preset for a key; also the legacy keys "small_room" (Studio) and "cathedral" (Glass Atrium). */
    static std::optional<RoomPresetId> fromKey(std::string_view key);
    static const char* toKey(RoomPresetId id) noexcept;
    /** Mesh of a preset (a new mesh per call); nullptr if it cannot be built. */
    static std::shared_ptr<RoomMesh> createMesh(RoomPresetId id);
    /** The preset as a scene document (embedded core/resources/scenes/<key>.json). */
    static Result<SceneDocument> sceneDocument(RoomPresetId id);
};
} // namespace nowave
