// C API nw_ for scenes (phase-2 P2-09): the scene document, the room generator, furniture changes,
// the build report and the diagnostics over nowave/generator. Contract and rules: <nowave/nowave.h>.
//
// The boundary rules of nowave_c.cpp and nowave_c_material.cpp apply: every argument is checked
// before anything is read through it, string lengths are bounded before memory is touched, every
// function runs inside guarded() so no C++ exception leaves this file, and outputs are written only
// on success (the diagnostic list is the documented exception). The checks of the core
// (parseSceneJson, buildScene) stay the source of truth for documents; this file checks what the
// core cannot see (struct sizes, string terminators, enum ranges) and keeps the document valid so
// that nw_scene_to_json() always writes something the parser accepts.
// nw_engine_set_scene() lives in nowave_c.cpp, next to the handle it needs.

#include <nowave/nowave.h>

#include "CApiCommon.h"

#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneJson.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
using namespace nowave;
using namespace nowave::capi;

// The C limits and enum values mirror the core.
static_assert(NW_FURNITURE_ID_SIZE == kFurnitureIdMaxBytes + 1);
static_assert(NW_MAX_SURFACE_SHARES == kMaxSharesPerSurface);
static_assert(NW_MAX_KEEP_CLEAR_ZONES == kMaxKeepClearZones);
static_assert(NW_MATERIAL_ID_SIZE == kMaterialIdMaxBytes + 1);
static_assert(static_cast<int>(NW_KEEP_CLEAR_RECT) == static_cast<int>(KeepClearZone::Shape::Rect)
              && static_cast<int>(NW_KEEP_CLEAR_CIRCLE) == static_cast<int>(KeepClearZone::Shape::Circle));
static_assert(static_cast<int>(NW_SURFACE_WALL) == static_cast<int>(SurfaceMask::Wall)
              && static_cast<int>(NW_SURFACE_FLOOR) == static_cast<int>(SurfaceMask::Floor)
              && static_cast<int>(NW_SURFACE_CEILING) == static_cast<int>(SurfaceMask::Ceiling));
static_assert(NW_BAND_COUNT == static_cast<int>(kBandCount));

constexpr float kMaxPositionM = 1000.0f; // as in the scene format
constexpr float kMaxYawDegrees = 360.0f;
// Percent-sum rule as in the scene parser (material_format::kPercentSumTolerance): the shares are
// summed at the writer's resolution (four decimals) and may exceed 100 by 0.001, so a mix that was
// loaded can be set again and a mix that was set always loads again (R3-H2).
constexpr double kPercentTolerance = 1e-3;

double canonicalPercent(float percent) noexcept
{
    const double rounded = std::round(static_cast<double>(percent) * 10000.0) / 10000.0;
    return rounded == 0.0 ? 0.0 : rounded;
}

bool validFlag(int32_t value) noexcept
{
    return value == 0 || value == 1;
}

bool inRange(float value, float low, float high) noexcept
{
    return std::isfinite(value) && value >= low && value <= high;
}

bool validSurface(int32_t surface) noexcept
{
    return surface == NW_SURFACE_WALL || surface == NW_SURFACE_FLOOR || surface == NW_SURFACE_CEILING;
}

/** The shares of one surface. */
std::vector<MaterialShare>& sharesOf(SceneDocument& document, int32_t surface) noexcept
{
    return surface == NW_SURFACE_WALL ? document.room.walls
                                      : (surface == NW_SURFACE_FLOOR ? document.room.floor : document.room.ceiling);
}

const std::vector<MaterialShare>& sharesOf(const SceneDocument& document, int32_t surface) noexcept
{
    return surface == NW_SURFACE_WALL ? document.room.walls
                                      : (surface == NW_SURFACE_FLOOR ? document.room.floor : document.room.ceiling);
}

/** A buildable default scene: 6 x 5 x 3 m, plaster walls and ceiling, parquet floor, no furniture. */
SceneDocument defaultDocument()
{
    SceneDocument document;
    document.name = "New scene";
    const auto fill = [](const char* material)
    {
        MaterialShare share;
        share.materialId = material;
        share.fill = true;
        return std::vector<MaterialShare> { share };
    };
    document.room.walls = fill("plaster");
    document.room.floor = fill("parquet");
    document.room.ceiling = fill("plaster");
    return document;
}

/** Input text in an array of `capacity` bytes: NUL-terminated, valid UTF-8. nullopt: reason in `reason`. */
std::optional<std::string_view> readText(const char* text, std::size_t capacity, const char* what, const char*& reason) noexcept
{
    const std::size_t length = boundedLength(text, capacity);
    if (length == kNoTerminator)
    {
        reason = what;
        return std::nullopt;
    }
    const std::string_view view(text, length);
    if (!isValidUtf8(view))
    {
        reason = "a text is not valid UTF-8";
        return std::nullopt;
    }
    return view;
}

/** An input furniture id, item or style key: 1 .. 63 bytes, valid UTF-8. */
std::optional<std::string_view> readKey(const char* text, const char*& reason) noexcept
{
    const std::optional<std::string_view> view =
        readText(text, NW_FURNITURE_ID_SIZE, "a furniture id or key is not terminated within NW_FURNITURE_ID_SIZE bytes", reason);
    if (view && view->empty())
    {
        reason = "a furniture id or key is empty";
        return std::nullopt;
    }
    return view;
}

bool validPosition(const float* position) noexcept
{
    return inRange(position[0], -kMaxPositionM, kMaxPositionM) && inRange(position[1], 0.0f, kMaxPositionM)
           && inRange(position[2], -kMaxPositionM, kMaxPositionM);
}

/** The key lists as NUL-terminated strings that live for the process (built once, thread-safe). */
const std::vector<std::string>& styleKeys()
{
    static const std::vector<std::string> keys = []
    {
        const auto source = furnitureStyleKeys();
        return std::vector<std::string>(source.begin(), source.end());
    }();
    return keys;
}

const std::vector<std::string>& itemKeys()
{
    static const std::vector<std::string> keys = []
    {
        const auto source = furnitureItemKeys();
        return std::vector<std::string>(source.begin(), source.end());
    }();
    return keys;
}

bool contains(const std::vector<std::string>& keys, std::string_view key) noexcept
{
    return std::find(keys.begin(), keys.end(), key) != keys.end();
}

nw_result keyCount(const std::vector<std::string>& keys, const char* fn, int32_t* count)
{
    if (count == nullptr)
        return invalid(fn, "count is NULL");
    *count = static_cast<int32_t>(keys.size());
    return NW_OK;
}

nw_result keyAt(const std::vector<std::string>& keys, const char* fn, int32_t index, const char** key)
{
    if (key == nullptr)
        return invalid(fn, "key is NULL");
    if (index < 0 || static_cast<std::size_t>(index) >= keys.size())
        return invalid(fn, "index is not below the key count");
    *key = keys[static_cast<std::size_t>(index)].c_str();
    return NW_OK;
}

nw_result noBuild(const char* fn)
{
    return invalidState(fn, "the scene has no current build (call nw_scene_build() after the last change)");
}

/** Takes a loaded or changed document: replaces the scene's document and makes the build stale. */
void adopt(nw_scene& scene, SceneDocument&& document)
{
    scene.document = std::move(document);
    scene.built.reset();
}

FurnitureOverride* findOverride(SceneDocument& document, std::string_view id) noexcept
{
    for (FurnitureOverride& change : document.overrides)
        if (change.id == id)
            return &change;
    return nullptr;
}

AddedFurniture* findAdded(SceneDocument& document, std::string_view id) noexcept
{
    for (AddedFurniture& piece : document.added)
        if (piece.id == id)
            return &piece;
    return nullptr;
}

constexpr std::size_t kMaxOverrides = kMaxGeneratedFurniture + kMaxManualFurniture;
} // namespace

extern "C" {

// ----------------------------------------------------------------------------------- lifecycle
nw_result nw_scene_create(nw_scene** scene) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_create";
    if (scene != nullptr)
        *scene = nullptr;
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        auto handle = std::make_unique<nw_scene>();
        handle->document = defaultDocument();
        *scene = handle.release();
        return NW_OK;
    });
}

nw_result nw_scene_destroy(nw_scene* scene) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_destroy";
    return guarded(fn, [&]() -> nw_result
    {
        delete scene;
        return NW_OK;
    });
}

nw_result nw_scene_load_json(nw_scene* scene, const char* json, size_t json_size) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_load_json";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (json == nullptr)
            return invalid(fn, "json is NULL");
        if (json_size == 0 || json_size > NW_MAX_JSON_SIZE)
            return invalid(fn, "json_size must be 1 .. NW_MAX_JSON_SIZE");
        Result<SceneDocument> parsed = parseSceneJson(std::string_view(json, json_size));
        scene->diagnostics = parsed.diagnostics; // retrievable also when the document is rejected
        if (!parsed.ok())
            return failWith(NW_ERROR_INVALID_ARGUMENT, fn, parsed.diagnostics);
        adopt(*scene, std::move(*parsed.value));
        return NW_OK;
    });
}

nw_result nw_scene_load_preset(nw_scene* scene, const char* key) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_load_preset";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (key == nullptr)
            return invalid(fn, "key is NULL");
        const std::size_t length = boundedLength(key, NW_MAX_INPUT_STRING);
        if (length == kNoTerminator)
            return invalid(fn, "key is not terminated within NW_MAX_INPUT_STRING bytes");
        const std::string_view name(key, length);
        const std::optional<RoomPresetId> id = RoomPresets::fromKey(name);
        if (!id)
            return fail(NW_ERROR_NOT_FOUND, { fn, ": unknown room preset \"", name, "\"" });
        Result<SceneDocument> document = RoomPresets::sceneDocument(*id);
        scene->diagnostics = document.diagnostics;
        if (!document.ok())
            return failWith(NW_ERROR_INTERNAL, fn, document.diagnostics);
        adopt(*scene, std::move(*document.value));
        return NW_OK;
    });
}

nw_result nw_scene_to_json(const nw_scene* scene, const nw_material_library* library, char* buffer,
                           size_t buffer_size, size_t* needed) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_to_json";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (needed == nullptr)
            return invalid(fn, "needed is NULL");
        if (buffer == nullptr && buffer_size != 0)
            return invalid(fn, "buffer is NULL but buffer_size is not 0");
        const MaterialLibrary& source = library != nullptr ? library->library : MaterialLibrary::builtIn();
        return copyOut(fn, writeSceneJson(scene->document, source), buffer, buffer_size, needed);
    });
}

nw_result nw_scene_set_info(nw_scene* scene, const char* name, const char* description) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_set_info";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (name == nullptr)
            return invalid(fn, "name is NULL");
        const char* reason = nullptr;
        const std::optional<std::string_view> nameText =
            readText(name, NW_SCENE_NAME_SIZE, "name is not terminated within NW_SCENE_NAME_SIZE bytes", reason);
        if (!nameText)
            return invalid(fn, reason);
        if (nameText->empty())
            return invalid(fn, "name is empty");
        std::string_view descriptionText;
        if (description != nullptr)
        {
            const std::optional<std::string_view> text = readText(
                description, NW_SCENE_DESCRIPTION_SIZE, "description is not terminated within NW_SCENE_DESCRIPTION_SIZE bytes", reason);
            if (!text)
                return invalid(fn, reason);
            descriptionText = *text;
        }
        scene->document.name.assign(nameText->data(), nameText->size());
        scene->document.description.assign(descriptionText.data(), descriptionText.size());
        scene->built.reset();
        return NW_OK;
    });
}

nw_result nw_scene_get_info(const nw_scene* scene, nw_scene_info* info) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_get_info";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (info == nullptr)
            return invalid(fn, "info is NULL");
        if (info->struct_size != sizeof(nw_scene_info))
            return invalid(fn, "info->struct_size is not sizeof(nw_scene_info)");
        std::memset(info, 0, sizeof(*info));
        info->struct_size = sizeof(nw_scene_info);
        copyText(info->name, sizeof(info->name), scene->document.name);
        copyText(info->description, sizeof(info->description), scene->document.description);
        return NW_OK;
    });
}

// ----------------------------------------------------------------------------------------- room
nw_result nw_room_params_init(nw_room_params* params) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_room_params_init";
    return guarded(fn, [&]() -> nw_result
    {
        if (params == nullptr)
            return invalid(fn, "params is NULL");
        const RoomSpec defaults;
        std::memset(params, 0, sizeof(*params));
        params->struct_size = sizeof(nw_room_params);
        params->width = defaults.width;
        params->length = defaults.length;
        params->height = defaults.height;
        params->walls = defaults.floorPlan.walls;
        params->rotation_degrees = defaults.floorPlan.rotationDegrees;
        params->patch_size_m = defaults.patchSizeM;
        params->seed = defaults.seed;
        return NW_OK;
    });
}

nw_result nw_scene_set_room(nw_scene* scene, const nw_room_params* params) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_set_room";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (params == nullptr)
            return invalid(fn, "params is NULL");
        if (params->struct_size != sizeof(nw_room_params))
            return invalid(fn, "params->struct_size is not sizeof(nw_room_params)");
        if (!inRange(params->width, kMinRoomWidthM, kMaxRoomWidthM))
            return invalid(fn, "params->width must be 1 .. 100 m");
        if (!inRange(params->length, kMinRoomWidthM, kMaxRoomWidthM))
            return invalid(fn, "params->length must be 1 .. 100 m");
        if (!inRange(params->height, kMinRoomHeightM, kMaxRoomHeightM))
            return invalid(fn, "params->height must be 1.8 .. 40 m");
        if (params->walls < kMinFloorPlanWalls || params->walls > kMaxFloorPlanWalls)
            return invalid(fn, "params->walls must be 3 .. 32");
        if (!inRange(params->rotation_degrees, -kMaxFloorPlanRotationDegrees, kMaxFloorPlanRotationDegrees))
            return invalid(fn, "params->rotation_degrees must be -360 .. 360");
        if (!inRange(params->patch_size_m, kMinPatchSizeM, kMaxPatchSizeM))
            return invalid(fn, "params->patch_size_m must be 0.25 .. 4 m");
        RoomSpec& room = scene->document.room;
        room.width = params->width;
        room.length = params->length;
        room.height = params->height;
        room.floorPlan.walls = params->walls;
        room.floorPlan.rotationDegrees = params->rotation_degrees;
        room.patchSizeM = params->patch_size_m;
        room.seed = params->seed;
        scene->built.reset();
        return NW_OK;
    });
}

nw_result nw_scene_get_room(const nw_scene* scene, nw_room_params* params) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_get_room";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (params == nullptr)
            return invalid(fn, "params is NULL");
        if (params->struct_size != sizeof(nw_room_params))
            return invalid(fn, "params->struct_size is not sizeof(nw_room_params)");
        const RoomSpec& room = scene->document.room;
        std::memset(params, 0, sizeof(*params));
        params->struct_size = sizeof(nw_room_params);
        params->width = room.width;
        params->length = room.length;
        params->height = room.height;
        params->walls = room.floorPlan.walls;
        params->rotation_degrees = room.floorPlan.rotationDegrees;
        params->patch_size_m = room.patchSizeM;
        params->seed = room.seed;
        return NW_OK;
    });
}

nw_result nw_surface_share_init(nw_surface_share* share) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_surface_share_init";
    return guarded(fn, [&]() -> nw_result
    {
        if (share == nullptr)
            return invalid(fn, "share is NULL");
        std::memset(share, 0, sizeof(*share));
        share->struct_size = sizeof(nw_surface_share);
        return NW_OK;
    });
}

nw_result nw_scene_set_surface_mix(nw_scene* scene, int32_t surface, const nw_surface_share* shares,
                                   int32_t count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_set_surface_mix";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (!validSurface(surface))
            return invalid(fn, "surface must be NW_SURFACE_WALL, NW_SURFACE_FLOOR or NW_SURFACE_CEILING");
        if (count < 0 || count > NW_MAX_SURFACE_SHARES)
            return invalid(fn, "count must be 0 .. NW_MAX_SURFACE_SHARES");
        if (count > 0 && shares == nullptr)
            return invalid(fn, "shares is NULL but count is not 0");
        // Counts first, then each entry; the document is only touched when all are valid.
        std::vector<MaterialShare> list;
        list.reserve(static_cast<std::size_t>(count));
        double sum = 0.0;
        bool sawFill = false;
        for (int32_t i = 0; i < count; ++i)
        {
            const nw_surface_share& in = shares[i];
            if (in.struct_size != sizeof(nw_surface_share))
                return invalid(fn, "a share has a struct_size that is not sizeof(nw_surface_share)");
            if (!validFlag(in.fill))
                return invalid(fn, "a share has a fill that is not 0 or 1");
            if (!inRange(in.percent, 0.0f, kMaxSharePercent))
                return invalid(fn, "a share has a percent outside 0 .. 100 (or NaN)");
            const std::size_t idLength = boundedLength(in.material_id, sizeof(in.material_id));
            if (idLength == kNoTerminator)
                return invalid(fn, "a share has a material_id that is not NUL-terminated");
            if (!isValidMaterialId(std::string_view(in.material_id, idLength)))
                return invalid(fn, "a share has a material_id that is not a valid material id");
            if (in.fill == 1)
            {
                if (sawFill)
                    return invalid(fn, "only one share per surface can take the rest (fill)");
                sawFill = true;
            }
            else
                sum += canonicalPercent(in.percent);
            MaterialShare share;
            share.materialId.assign(in.material_id, idLength);
            share.percent = in.fill == 1 ? 0.0f : in.percent;
            share.fill = in.fill == 1;
            list.push_back(std::move(share));
        }
        if (sum > static_cast<double>(kMaxSharePercent) + kPercentTolerance)
            return invalid(fn, "the shares add up to more than 100 percent");
        sharesOf(scene->document, surface) = std::move(list);
        scene->built.reset();
        return NW_OK;
    });
}

nw_result nw_scene_get_surface_mix(const nw_scene* scene, int32_t surface, nw_surface_share* shares,
                                   int32_t capacity, int32_t* count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_get_surface_mix";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (count == nullptr)
            return invalid(fn, "count is NULL");
        if (!validSurface(surface))
            return invalid(fn, "surface must be NW_SURFACE_WALL, NW_SURFACE_FLOOR or NW_SURFACE_CEILING");
        if (capacity < 0)
            return invalid(fn, "capacity is negative");
        if (shares == nullptr && capacity != 0)
            return invalid(fn, "shares is NULL but capacity is not 0");
        const std::vector<MaterialShare>& list = sharesOf(scene->document, surface);
        const int32_t needed = static_cast<int32_t>(list.size());
        if (shares == nullptr)
        {
            *count = needed;
            return NW_OK;
        }
        if (capacity < needed)
        {
            *count = needed;
            return fail(NW_ERROR_BUFFER_TOO_SMALL, { fn, ": capacity is smaller than *count" });
        }
        for (int32_t i = 0; i < needed; ++i)
            if (shares[i].struct_size != sizeof(nw_surface_share))
                return invalid(fn, "a share has a struct_size that is not sizeof(nw_surface_share)");
        for (int32_t i = 0; i < needed; ++i)
        {
            const MaterialShare& share = list[static_cast<std::size_t>(i)];
            std::memset(&shares[i], 0, sizeof(shares[i]));
            shares[i].struct_size = sizeof(nw_surface_share);
            shares[i].fill = share.fill ? 1 : 0;
            shares[i].percent = share.percent;
            copyText(shares[i].material_id, sizeof(shares[i].material_id), share.materialId);
        }
        *count = needed;
        return NW_OK;
    });
}

// ------------------------------------------------------------------------------------ furnishing
nw_result nw_furnishing_params_init(nw_furnishing_params* params) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_furnishing_params_init";
    return guarded(fn, [&]() -> nw_result
    {
        if (params == nullptr)
            return invalid(fn, "params is NULL");
        const FurnishingSpec defaults;
        std::memset(params, 0, sizeof(*params));
        params->struct_size = sizeof(nw_furnishing_params);
        params->enabled = defaults.enabled ? 1 : 0;
        copyText(params->style, sizeof(params->style), defaults.style);
        params->density = defaults.density;
        params->seed = defaults.seed;
        return NW_OK;
    });
}

nw_result nw_keep_clear_zone_init(nw_keep_clear_zone* zone) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_keep_clear_zone_init";
    return guarded(fn, [&]() -> nw_result
    {
        if (zone == nullptr)
            return invalid(fn, "zone is NULL");
        std::memset(zone, 0, sizeof(*zone));
        zone->struct_size = sizeof(nw_keep_clear_zone);
        zone->shape = NW_KEEP_CLEAR_RECT;
        return NW_OK;
    });
}

nw_result nw_scene_set_furnishing(nw_scene* scene, const nw_furnishing_params* params) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_set_furnishing";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (params == nullptr)
            return invalid(fn, "params is NULL");
        if (params->struct_size != sizeof(nw_furnishing_params))
            return invalid(fn, "params->struct_size is not sizeof(nw_furnishing_params)");
        if (!validFlag(params->enabled))
            return invalid(fn, "params->enabled must be 0 or 1");
        const char* reason = nullptr;
        const std::optional<std::string_view> style = readKey(params->style, reason);
        if (!style)
            return invalid(fn, reason);
        if (!contains(styleKeys(), *style))
            return invalid(fn, "params->style is not a nw_furniture_style_key()");
        if (!inRange(params->density, 0.0f, kMaxFurnishingDensity))
            return invalid(fn, "params->density must be 0 .. 1");
        if (params->keep_clear_count < 0 || params->keep_clear_count > NW_MAX_KEEP_CLEAR_ZONES)
            return invalid(fn, "params->keep_clear_count must be 0 .. NW_MAX_KEEP_CLEAR_ZONES");
        if (params->keep_clear_count > 0 && params->keep_clear == nullptr)
            return invalid(fn, "params->keep_clear is NULL but keep_clear_count is not 0");
        std::vector<KeepClearZone> zones;
        zones.reserve(static_cast<std::size_t>(params->keep_clear_count));
        for (int32_t i = 0; i < params->keep_clear_count; ++i)
        {
            const nw_keep_clear_zone& in = params->keep_clear[i];
            if (in.struct_size != sizeof(nw_keep_clear_zone))
                return invalid(fn, "a zone has a struct_size that is not sizeof(nw_keep_clear_zone)");
            if (in.shape != NW_KEEP_CLEAR_RECT && in.shape != NW_KEEP_CLEAR_CIRCLE)
                return invalid(fn, "a zone has a shape that is not an nw_keep_clear_shape value");
            if (!inRange(in.center[0], -kMaxPositionM, kMaxPositionM) || !inRange(in.center[1], -kMaxPositionM, kMaxPositionM))
                return invalid(fn, "a zone has a center outside +-1000 m (or NaN)");
            if (!inRange(in.half_size[0], 0.0f, kMaxPositionM) || !inRange(in.half_size[1], 0.0f, kMaxPositionM))
                return invalid(fn, "a zone has a half_size outside 0 .. 1000 m (or NaN)");
            if (!inRange(in.radius, 0.0f, kMaxPositionM))
                return invalid(fn, "a zone has a radius outside 0 .. 1000 m (or NaN)");
            KeepClearZone zone;
            zone.shape = static_cast<KeepClearZone::Shape>(in.shape);
            zone.center = { in.center[0], in.center[1] };
            zone.halfSize = { in.half_size[0], in.half_size[1] };
            zone.radius = in.radius;
            zones.push_back(zone);
        }
        FurnishingSpec& furnishing = scene->document.furnishing;
        furnishing.enabled = params->enabled == 1;
        furnishing.style.assign(style->data(), style->size());
        furnishing.density = params->density;
        furnishing.seed = params->seed;
        furnishing.keepClear = std::move(zones);
        scene->built.reset();
        return NW_OK;
    });
}

nw_result nw_scene_get_furnishing(const nw_scene* scene, nw_furnishing_params* params) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_get_furnishing";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (params == nullptr)
            return invalid(fn, "params is NULL");
        if (params->struct_size != sizeof(nw_furnishing_params))
            return invalid(fn, "params->struct_size is not sizeof(nw_furnishing_params)");
        const FurnishingSpec& furnishing = scene->document.furnishing;
        std::memset(params, 0, sizeof(*params));
        params->struct_size = sizeof(nw_furnishing_params);
        params->enabled = furnishing.enabled ? 1 : 0;
        copyText(params->style, sizeof(params->style), furnishing.style);
        params->density = furnishing.density;
        params->seed = furnishing.seed;
        params->keep_clear = nullptr;
        params->keep_clear_count = static_cast<int32_t>(furnishing.keepClear.size());
        return NW_OK;
    });
}

nw_result nw_scene_get_keep_clear(const nw_scene* scene, int32_t index, nw_keep_clear_zone* zone) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_get_keep_clear";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (zone == nullptr)
            return invalid(fn, "zone is NULL");
        if (zone->struct_size != sizeof(nw_keep_clear_zone))
            return invalid(fn, "zone->struct_size is not sizeof(nw_keep_clear_zone)");
        const std::vector<KeepClearZone>& zones = scene->document.furnishing.keepClear;
        if (index < 0 || static_cast<std::size_t>(index) >= zones.size())
            return invalid(fn, "index is not below the zone count");
        const KeepClearZone& in = zones[static_cast<std::size_t>(index)];
        std::memset(zone, 0, sizeof(*zone));
        zone->struct_size = sizeof(nw_keep_clear_zone);
        zone->shape = static_cast<int32_t>(in.shape);
        zone->center[0] = in.center.x;
        zone->center[1] = in.center.y;
        zone->half_size[0] = in.halfSize.x;
        zone->half_size[1] = in.halfSize.y;
        zone->radius = in.radius;
        return NW_OK;
    });
}

nw_result nw_furniture_style_count(int32_t* count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_furniture_style_count";
    return guarded(fn, [&]() -> nw_result { return keyCount(styleKeys(), fn, count); });
}

nw_result nw_furniture_style_key(int32_t index, const char** key) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_furniture_style_key";
    return guarded(fn, [&]() -> nw_result { return keyAt(styleKeys(), fn, index, key); });
}

nw_result nw_furniture_item_count(int32_t* count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_furniture_item_count";
    return guarded(fn, [&]() -> nw_result { return keyCount(itemKeys(), fn, count); });
}

nw_result nw_furniture_item_key(int32_t index, const char** key) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_furniture_item_key";
    return guarded(fn, [&]() -> nw_result { return keyAt(itemKeys(), fn, index, key); });
}

// ----------------------------------------------------------------------------------------- build
nw_result nw_scene_build(nw_scene* scene, const nw_material_library* library) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_build";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        const MaterialLibrary& source = library != nullptr ? library->library : MaterialLibrary::builtIn();
        Result<BuiltScene> built = buildScene(scene->document, source);
        if (!built.ok())
        {
            scene->diagnostics = built.diagnostics;
            return failWith(NW_ERROR_INVALID_ARGUMENT, fn, built.diagnostics);
        }
        scene->diagnostics = built.value->warnings;
        scene->built = std::move(*built.value);
        return NW_OK;
    });
}

nw_result nw_scene_mesh_counts(const nw_scene* scene, nw_mesh_counts* counts) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_mesh_counts";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (counts == nullptr)
            return invalid(fn, "counts is NULL");
        if (counts->struct_size != sizeof(nw_mesh_counts))
            return invalid(fn, "counts->struct_size is not sizeof(nw_mesh_counts)");
        if (!scene->built)
            return noBuild(fn);
        const RoomMesh& mesh = *scene->built->mesh;
        counts->num_vertices = mesh.vertices.size();
        counts->num_indices = mesh.triangles.size() * 3;
        counts->num_materials = mesh.materials.size();
        return NW_OK;
    });
}

nw_result nw_scene_get_mesh(const nw_scene* scene, float* vertices, size_t vertex_capacity, uint32_t* indices,
                            size_t index_capacity, uint32_t* material_per_triangle, nw_material* materials,
                            size_t material_capacity, nw_mesh_counts* needed) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_get_mesh";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (needed == nullptr)
            return invalid(fn, "needed is NULL");
        if (needed->struct_size != sizeof(nw_mesh_counts))
            return invalid(fn, "needed->struct_size is not sizeof(nw_mesh_counts)");
        if (vertices == nullptr && vertex_capacity != 0)
            return invalid(fn, "vertices is NULL but vertex_capacity is not 0");
        if ((indices == nullptr) != (material_per_triangle == nullptr))
            return invalid(fn, "indices and material_per_triangle must both be NULL or both given");
        if (indices == nullptr && index_capacity != 0)
            return invalid(fn, "indices is NULL but index_capacity is not 0");
        if (materials == nullptr && material_capacity != 0)
            return invalid(fn, "materials is NULL but material_capacity is not 0");
        if (!scene->built)
            return noBuild(fn);
        const RoomMesh& mesh = *scene->built->mesh;
        needed->num_vertices = mesh.vertices.size();
        needed->num_indices = mesh.triangles.size() * 3;
        needed->num_materials = mesh.materials.size();
        if (vertex_capacity < needed->num_vertices || index_capacity < needed->num_indices
            || material_capacity < needed->num_materials)
            return fail(NW_ERROR_BUFFER_TOO_SMALL, { fn, ": a capacity is smaller than the matching *needed count" });

        for (std::size_t v = 0; v < mesh.vertices.size(); ++v)
        {
            vertices[3 * v] = mesh.vertices[v].position.x;
            vertices[3 * v + 1] = mesh.vertices[v].position.y;
            vertices[3 * v + 2] = mesh.vertices[v].position.z;
        }
        for (std::size_t t = 0; t < mesh.triangles.size(); ++t)
        {
            const Triangle& triangle = mesh.triangles[t];
            indices[3 * t] = triangle.i0;
            indices[3 * t + 1] = triangle.i1;
            indices[3 * t + 2] = triangle.i2;
            material_per_triangle[t] = triangle.materialId;
        }
        for (std::size_t m = 0; m < mesh.materials.size(); ++m)
        {
            std::copy(mesh.materials[m].absorption.begin(), mesh.materials[m].absorption.end(), materials[m].absorption);
            materials[m].scattering = mesh.materials[m].scattering;
        }
        return NW_OK;
    });
}

// -------------------------------------------------------------------------------------- furniture
nw_result nw_scene_furniture_count(const nw_scene* scene, int32_t* count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_furniture_count";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (count == nullptr)
            return invalid(fn, "count is NULL");
        if (!scene->built)
            return noBuild(fn);
        *count = static_cast<int32_t>(scene->built->furniture.size());
        return NW_OK;
    });
}

nw_result nw_scene_furniture_info(const nw_scene* scene, int32_t index, nw_furniture_info* info) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_furniture_info";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (info == nullptr)
            return invalid(fn, "info is NULL");
        if (info->struct_size != sizeof(nw_furniture_info))
            return invalid(fn, "info->struct_size is not sizeof(nw_furniture_info)");
        if (!scene->built)
            return noBuild(fn);
        const std::vector<FurnitureInstance>& list = scene->built->furniture;
        if (index < 0 || static_cast<std::size_t>(index) >= list.size())
            return invalid(fn, "index is not below the furniture count");
        const FurnitureInstance& piece = list[static_cast<std::size_t>(index)];
        std::memset(info, 0, sizeof(*info));
        info->struct_size = sizeof(nw_furniture_info);
        info->manual = piece.manual ? 1 : 0;
        info->position[0] = piece.transform.position.x;
        info->position[1] = piece.transform.position.y;
        info->position[2] = piece.transform.position.z;
        info->yaw_degrees = piece.transform.yawDegrees;
        info->footprint_half_size[0] = piece.footprintHalfSize.x;
        info->footprint_half_size[1] = piece.footprintHalfSize.y;
        info->height = piece.height;
        info->first_triangle = piece.firstTriangle;
        info->triangle_count = piece.triangleCount;
        copyText(info->id, sizeof(info->id), piece.id);
        copyText(info->item, sizeof(info->item), piece.item);
        return NW_OK;
    });
}

nw_result nw_scene_move_furniture(nw_scene* scene, const char* id, const float* position, float yaw_degrees) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_move_furniture";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (id == nullptr)
            return invalid(fn, "id is NULL");
        if (position == nullptr)
            return invalid(fn, "position is NULL");
        const char* reason = nullptr;
        const std::optional<std::string_view> key = readKey(id, reason);
        if (!key)
            return invalid(fn, reason);
        if (!validPosition(position))
            return invalid(fn, "position must be finite, x and z within +-1000 m, y within 0 .. 1000 m");
        if (!inRange(yaw_degrees, -kMaxYawDegrees, kMaxYawDegrees))
            return invalid(fn, "yaw_degrees must be -360 .. 360");
        FurnitureTransform transform;
        transform.position = { position[0], position[1], position[2] };
        transform.yawDegrees = yaw_degrees;
        SceneDocument& document = scene->document;
        if (AddedFurniture* piece = findAdded(document, *key))
            piece->transform = transform;
        else if (FurnitureOverride* change = findOverride(document, *key))
        {
            change->transform = transform;
            change->removed = false;
        }
        else
        {
            if (document.overrides.size() >= kMaxOverrides)
                return invalidState(fn, "the scene already has the maximum number of overrides");
            FurnitureOverride change2;
            change2.id.assign(key->data(), key->size());
            change2.transform = transform;
            document.overrides.push_back(std::move(change2));
        }
        scene->built.reset();
        return NW_OK;
    });
}

nw_result nw_scene_remove_furniture(nw_scene* scene, const char* id) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_remove_furniture";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (id == nullptr)
            return invalid(fn, "id is NULL");
        const char* reason = nullptr;
        const std::optional<std::string_view> key = readKey(id, reason);
        if (!key)
            return invalid(fn, reason);
        SceneDocument& document = scene->document;
        if (AddedFurniture* piece = findAdded(document, *key))
            document.added.erase(document.added.begin() + (piece - document.added.data()));
        else if (FurnitureOverride* change = findOverride(document, *key))
        {
            change->removed = true;
            change->transform.reset();
        }
        else
        {
            if (document.overrides.size() >= kMaxOverrides)
                return invalidState(fn, "the scene already has the maximum number of overrides");
            FurnitureOverride change2;
            change2.id.assign(key->data(), key->size());
            change2.removed = true;
            document.overrides.push_back(std::move(change2));
        }
        scene->built.reset();
        return NW_OK;
    });
}

nw_result nw_scene_add_furniture(nw_scene* scene, const char* item, const float* position, float yaw_degrees,
                                 char* id_out) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_add_furniture";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (item == nullptr)
            return invalid(fn, "item is NULL");
        if (position == nullptr)
            return invalid(fn, "position is NULL");
        const char* reason = nullptr;
        const std::optional<std::string_view> key = readKey(item, reason);
        if (!key)
            return invalid(fn, reason);
        if (!contains(itemKeys(), *key))
            return invalid(fn, "item is not a nw_furniture_item_key()");
        if (!validPosition(position))
            return invalid(fn, "position must be finite, x and z within +-1000 m, y within 0 .. 1000 m");
        if (!inRange(yaw_degrees, -kMaxYawDegrees, kMaxYawDegrees))
            return invalid(fn, "yaw_degrees must be -360 .. 360");
        SceneDocument& document = scene->document;
        if (document.added.size() >= kMaxManualFurniture)
            return invalidState(fn, "the scene already has the maximum number of added pieces (200)");

        // "<item>-added-<n>": the smallest n that no added piece or override uses (generated ids are
        // "<item>-<n>", so they cannot collide).
        std::string id;
        for (std::size_t n = 1;; ++n)
        {
            id = std::string(*key) + "-added-" + std::to_string(n);
            if (findAdded(document, id) == nullptr && findOverride(document, id) == nullptr)
                break;
        }
        if (id.size() > kFurnitureIdMaxBytes)
            return invalid(fn, "the generated id would be longer than 63 bytes");
        AddedFurniture piece;
        piece.id = id;
        piece.item.assign(key->data(), key->size());
        piece.transform.position = { position[0], position[1], position[2] };
        piece.transform.yawDegrees = yaw_degrees;
        document.added.push_back(std::move(piece));
        scene->built.reset();
        if (id_out != nullptr)
            copyText(id_out, NW_FURNITURE_ID_SIZE, id);
        return NW_OK;
    });
}

// ---------------------------------------------------------------------------------- report, diagnostics
nw_result nw_scene_share_count(const nw_scene* scene, int32_t* count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_share_count";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (count == nullptr)
            return invalid(fn, "count is NULL");
        if (!scene->built)
            return noBuild(fn);
        *count = static_cast<int32_t>(scene->built->shares.size());
        return NW_OK;
    });
}

nw_result nw_scene_share_get(const nw_scene* scene, int32_t index, nw_surface_share_report* report) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_share_get";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (report == nullptr)
            return invalid(fn, "report is NULL");
        if (report->struct_size != sizeof(nw_surface_share_report))
            return invalid(fn, "report->struct_size is not sizeof(nw_surface_share_report)");
        if (!scene->built)
            return noBuild(fn);
        const std::vector<SurfaceShareReport>& list = scene->built->shares;
        if (index < 0 || static_cast<std::size_t>(index) >= list.size())
            return invalid(fn, "index is not below the share count");
        const SurfaceShareReport& share = list[static_cast<std::size_t>(index)];
        std::memset(report, 0, sizeof(*report));
        report->struct_size = sizeof(nw_surface_share_report);
        report->surface = static_cast<int32_t>(share.surface);
        report->target_percent = share.targetPercent;
        report->achieved_percent = share.achievedPercent;
        copyText(report->material_id, sizeof(report->material_id), share.materialId);
        return NW_OK;
    });
}

nw_result nw_scene_diagnostic_count(const nw_scene* scene, int32_t* count) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_diagnostic_count";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (count == nullptr)
            return invalid(fn, "count is NULL");
        *count = static_cast<int32_t>(scene->diagnostics.size());
        return NW_OK;
    });
}

nw_result nw_scene_diagnostic_get(const nw_scene* scene, int32_t index, nw_diagnostic* diagnostic) NW_NOEXCEPT
{
    static constexpr const char* fn = "nw_scene_diagnostic_get";
    return guarded(fn, [&]() -> nw_result
    {
        if (scene == nullptr)
            return invalid(fn, "scene is NULL");
        if (diagnostic == nullptr)
            return invalid(fn, "diagnostic is NULL");
        if (diagnostic->struct_size != sizeof(nw_diagnostic))
            return invalid(fn, "diagnostic->struct_size is not sizeof(nw_diagnostic)");
        if (index < 0 || static_cast<std::size_t>(index) >= scene->diagnostics.size())
            return invalid(fn, "index is not below the diagnostic count");
        fillDiagnostic(scene->diagnostics[static_cast<std::size_t>(index)], *diagnostic);
        return NW_OK;
    });
}
} // extern "C"
