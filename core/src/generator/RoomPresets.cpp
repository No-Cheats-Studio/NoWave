// The six room presets as scenes (phase-2 plan 3.9, P2-07): core/resources/scenes/<key>.json is
// embedded at build time, parsed once and built with the built-in material library.
#include <nowave/generator/RoomPresets.h>

#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneJson.h>

#include "builtin_scenes.h"

#include <array>
#include <cstddef>
#include <string>
#include <utility>

namespace nowave
{
namespace
{
struct PresetEntry
{
    RoomPresetId id;
    const char* key;
    const char* sceneFile;
    const char* fallbackName; // used only if the embedded scene cannot be parsed
};

constexpr std::array<PresetEntry, 6> kPresets { {
    { RoomPresetId::Studio, "studio", "studio.json", "Treated Studio" },
    { RoomPresetId::ConcertHall, "concert_hall", "concert_hall.json", "Concert Hall" },
    { RoomPresetId::GlassAtrium, "glass_atrium", "glass_atrium.json", "Glass Atrium" },
    { RoomPresetId::LivingRoom, "living_room", "living_room.json", "Living Room" },
    { RoomPresetId::ParkingGarage, "parking_garage", "parking_garage.json", "Underground Garage" },
    { RoomPresetId::Classroom, "classroom", "classroom.json", "Classroom" },
} };

std::size_t indexOf(RoomPresetId id) noexcept
{
    for (std::size_t i = 0; i < kPresets.size(); ++i)
        if (kPresets[i].id == id)
            return i;
    return kPresets.size();
}

/** Parsed scenes and the info list; built once (thread-safe static initialisation), never copied. */
struct PresetData
{
    std::array<Result<SceneDocument>, kPresets.size()> documents;
    std::array<std::string, kPresets.size()> names;
    std::array<std::string, kPresets.size()> descriptions;
    std::vector<RoomPresetInfo> infos;

    PresetData()
    {
        for (std::size_t i = 0; i < kPresets.size(); ++i)
        {
            const embedded::EmbeddedFile* file = embedded::builtin_scenes::find(kPresets[i].sceneFile);
            if (file == nullptr)
            {
                documents[i] = Result<SceneDocument>::failure(Diagnostic::error(
                    "missing_scene", "", std::string("the scene ") + kPresets[i].sceneFile + " is not embedded"));
            }
            else
            {
                documents[i] = parseSceneJson(embedded::asText(*file));
            }
            names[i] = documents[i].value ? documents[i].value->name : std::string(kPresets[i].fallbackName);
            descriptions[i] = documents[i].value ? documents[i].value->description : std::string();
            infos.push_back({ kPresets[i].id, kPresets[i].key, names[i].c_str(), descriptions[i].c_str() });
        }
    }
    PresetData(const PresetData&) = delete;
    PresetData& operator=(const PresetData&) = delete;
};

const PresetData& presetData()
{
    static const PresetData data;
    return data;
}
} // namespace

const std::vector<RoomPresetInfo>& RoomPresets::getAll()
{
    return presetData().infos;
}

std::optional<RoomPresetId> RoomPresets::fromKey(std::string_view key)
{
    if (key == "small_room")
        return RoomPresetId::Studio;
    if (key == "cathedral")
        return RoomPresetId::GlassAtrium;

    for (const PresetEntry& preset : kPresets)
        if (key == preset.key)
            return preset.id;
    return std::nullopt;
}

const char* RoomPresets::toKey(RoomPresetId id) noexcept
{
    const std::size_t index = indexOf(id);
    return index < kPresets.size() ? kPresets[index].key : kPresets.front().key;
}

std::shared_ptr<RoomMesh> RoomPresets::createMesh(RoomPresetId id)
{
    const Result<SceneDocument> scene = sceneDocument(id);
    if (!scene.ok())
        return nullptr;
    Result<BuiltScene> built = buildScene(*scene.value, MaterialLibrary::builtIn());
    if (!built.ok())
        return nullptr;
    return std::move(built.value->mesh);
}

Result<SceneDocument> RoomPresets::sceneDocument(RoomPresetId id)
{
    const std::size_t index = indexOf(id);
    if (index >= kPresets.size())
        return Result<SceneDocument>::failure(Diagnostic::error("unknown_preset", "", "unknown room preset"));
    return presetData().documents[index];
}
} // namespace nowave
