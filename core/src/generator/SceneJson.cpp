// Scene format JSON v1 (phase-2 plan 3.8, P2-07): parsing on top of JsonGuard and the canonical
// writer. Reuses the readers and the canonical dump of the material format.
#include <nowave/generator/SceneJson.h>

#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/GeneratorLimits.h>

#include "material/JsonGuard.h"
#include "material/MaterialFormat.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace nowave
{
namespace
{
namespace guard = json_guard;
namespace mf = material_format;
using nlohmann::json;
using nlohmann::ordered_json;

constexpr std::string_view kSceneFormatName = "nowave-scene";
constexpr std::size_t kSceneNameMaxBytes = 127;
constexpr std::size_t kSceneDescriptionMaxBytes = 512;
constexpr std::size_t kIdMinBytes = 1;
constexpr float kMaxCoordinateM = 1000.0f; // positions of zones and furniture, +- 1 km
constexpr float kMaxYawDegrees = 360.0f;
constexpr uint32_t kMaxSeed = std::numeric_limits<uint32_t>::max();

std::string child(std::string_view pointer, std::string_view key)
{
    return guard::pointerChild(pointer, key);
}

std::string child(std::string_view pointer, std::size_t index)
{
    return guard::pointerChild(pointer, index);
}

void addError(std::vector<Diagnostic>& diagnostics, const char* code, std::string pointer, std::string message)
{
    diagnostics.push_back(Diagnostic::error(code, std::move(pointer), std::move(message)));
}

std::size_t errorCount(const std::vector<Diagnostic>& diagnostics) noexcept
{
    std::size_t count = 0;
    for (const Diagnostic& diagnostic : diagnostics)
        count += diagnostic.severity == Diagnostic::Severity::Error ? 1u : 0u;
    return count;
}

// ------------------------------------------------------------------------------ reading
/** A number array with exactly `count` items in [min, max]. */
template <std::size_t N>
std::optional<std::array<float, N>> readFloats(const json& value, std::string_view pointer, float min, float max,
                                               std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireArray(value, pointer, N, diagnostics))
        return std::nullopt;
    if (value.size() != N)
    {
        addError(diagnostics, "wrong_count", std::string(pointer), "expected " + std::to_string(N) + " numbers");
        return std::nullopt;
    }
    std::array<float, N> result {};
    bool ok = true;
    for (std::size_t i = 0; i < N; ++i)
    {
        if (const std::optional<float> number = mf::readFloat(value[i], child(pointer, i), min, max, diagnostics))
            result[i] = *number;
        else
            ok = false;
    }
    if (!ok)
        return std::nullopt;
    return result;
}

std::optional<uint32_t> readSeed(const json& value, std::string_view pointer, std::vector<Diagnostic>& diagnostics)
{
    if (const std::optional<int64_t> seed = guard::readInteger(value, pointer, 0, kMaxSeed, diagnostics))
        return static_cast<uint32_t>(*seed);
    return std::nullopt;
}

/** A material id: ^[a-z0-9][a-z0-9_-]{0,62}$ (existence is checked by buildScene). */
std::optional<std::string> readMaterialId(const json& value, std::string_view pointer,
                                          std::vector<Diagnostic>& diagnostics)
{
    const std::optional<std::string> id = guard::readString(value, pointer, 1, kMaterialIdMaxBytes, diagnostics);
    if (!id)
        return std::nullopt;
    if (!isValidMaterialId(*id))
    {
        addError(diagnostics, "bad_id", std::string(pointer),
                 "the id must match [a-z0-9][a-z0-9_-]{0,62} and not be a Windows device name");
        return std::nullopt;
    }
    return id;
}

std::optional<std::string> readFurnitureId(const json& value, std::string_view pointer,
                                           std::vector<Diagnostic>& diagnostics)
{
    return guard::readString(value, pointer, kIdMinBytes, kFurnitureIdMaxBytes, diagnostics);
}

std::optional<FurnitureTransform> readTransform(const json& object, std::string_view pointer, bool positionRequired,
                                                std::vector<Diagnostic>& diagnostics)
{
    FurnitureTransform transform;
    bool ok = true;
    const json* position = positionRequired ? guard::requireMember(object, pointer, "position", diagnostics)
                                            : guard::findMember(object, "position");
    if (position == nullptr)
        ok = !positionRequired;
    else if (const auto xyz = readFloats<3>(*position, child(pointer, "position"), -kMaxCoordinateM, kMaxCoordinateM,
                                            diagnostics))
        transform.position = { (*xyz)[0], (*xyz)[1], (*xyz)[2] };
    else
        ok = false;
    if (const json* yaw = guard::findMember(object, "yawDegrees"))
    {
        if (const std::optional<float> degrees =
                mf::readFloat(*yaw, child(pointer, "yawDegrees"), -kMaxYawDegrees, kMaxYawDegrees, diagnostics))
            transform.yawDegrees = *degrees;
        else
            ok = false;
    }
    if (!ok || position == nullptr)
        return std::nullopt;
    return transform;
}

// ------------------------------------------------------------------------------ room
void readShares(const json& list, std::string_view pointer, std::vector<MaterialShare>& shares,
                std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireArray(list, pointer, kMaxSharesPerSurface, diagnostics))
        return;
    double percentSum = 0.0;
    bool sawFill = false;
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        const std::string itemPointer = child(pointer, i);
        const json& item = list[i];
        if (!guard::requireObject(item, itemPointer, diagnostics))
            continue;
        guard::warnUnknownKeys(item, itemPointer, { "material", "percent", "fill", "placement" }, diagnostics);
        MaterialShare share;
        bool ok = true;
        if (const json* member = guard::requireMember(item, itemPointer, "material", diagnostics))
        {
            if (const std::optional<std::string> id = readMaterialId(*member, child(itemPointer, "material"), diagnostics))
                share.materialId = *id;
            else
                ok = false;
        }
        else
        {
            ok = false;
        }
        if (const json* member = guard::findMember(item, "fill"))
        {
            if (const std::optional<bool> fill = guard::readBool(*member, child(itemPointer, "fill"), diagnostics))
                share.fill = *fill;
            else
                ok = false;
        }
        if (share.fill)
        {
            if (guard::findMember(item, "percent") != nullptr)
                diagnostics.push_back(Diagnostic::warning("ignored_field", child(itemPointer, "percent"),
                                                          "percent is ignored for a share that fills the rest"));
            if (sawFill)
            {
                addError(diagnostics, "multiple_fill", child(itemPointer, "fill"),
                         "only one share per surface can take the rest (fill)");
                ok = false;
            }
            sawFill = true;
        }
        else if (const json* member = guard::requireMember(item, itemPointer, "percent", diagnostics))
        {
            if (const std::optional<float> percent =
                    mf::readFloat(*member, child(itemPointer, "percent"), 0.0f, kMaxSharePercent, diagnostics))
            {
                share.percent = *percent;
                percentSum += mf::canonicalNumber(static_cast<double>(*percent)); // as written
            }
            else
            {
                ok = false;
            }
        }
        else
        {
            ok = false;
        }
        if (const json* member = guard::findMember(item, "placement"))
        {
            const std::string placementPointer = child(itemPointer, "placement");
            // A share's placement is complete in itself: it starts from the format defaults, not
            // from the (unknown at parse time) rule of the material.
            if (guard::requireObject(*member, placementPointer, diagnostics))
            {
                if (guard::findMember(*member, "rule") == nullptr)
                {
                    addError(diagnostics, "missing_field", child(placementPointer, "rule"),
                             "a placement of a share needs a rule");
                    ok = false;
                }
                else if (const std::optional<PlacementSpec> placement =
                             mf::placementFromJson(*member, placementPointer, PlacementSpec {}, diagnostics))
                {
                    share.placement = *placement;
                }
                else
                {
                    ok = false;
                }
            }
            else
            {
                ok = false;
            }
        }
        if (ok)
            shares.push_back(std::move(share));
    }
    // The rule sees the shares at the writer's resolution, so the verdict survives a write and a
    // read (R3-H2); see mf::kPercentSumTolerance.
    static_assert(static_cast<double>(kMaxSharesPerSurface) * 0.00005 < mf::kPercentSumTolerance);
    if (percentSum > static_cast<double>(kMaxSharePercent) + mf::kPercentSumTolerance)
        addError(diagnostics, "percent_sum", std::string(pointer),
                 "the shares add up to more than 100 percent");
}

void readRoom(const json& room, std::string_view pointer, RoomSpec& spec, std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireObject(room, pointer, diagnostics))
        return;
    guard::warnUnknownKeys(room, pointer,
                           { "width", "length", "height", "floorPlan", "patchSize", "seed", "walls", "floor", "ceiling" },
                           diagnostics);
    const auto readDimension = [&](const char* key, float min, float max, float& target)
    {
        if (const json* member = guard::requireMember(room, pointer, key, diagnostics))
            if (const std::optional<float> value = mf::readFloat(*member, child(pointer, key), min, max, diagnostics))
                target = *value;
    };
    readDimension("width", kMinRoomWidthM, kMaxRoomWidthM, spec.width);
    readDimension("length", kMinRoomWidthM, kMaxRoomWidthM, spec.length);
    readDimension("height", kMinRoomHeightM, kMaxRoomHeightM, spec.height);

    if (const json* plan = guard::findMember(room, "floorPlan"))
    {
        const std::string planPointer = child(pointer, "floorPlan");
        if (guard::requireObject(*plan, planPointer, diagnostics))
        {
            guard::warnUnknownKeys(*plan, planPointer, { "type", "walls", "rotationDegrees" }, diagnostics);
            if (const json* type = guard::findMember(*plan, "type"))
            {
                if (const std::optional<std::string> key = guard::readString(*type, child(planPointer, "type"), 1, 32, diagnostics);
                    key && *key != "regular")
                    addError(diagnostics, "unknown_value", child(planPointer, "type"),
                             "the only floor plan type is \"regular\"");
            }
            if (const json* walls = guard::findMember(*plan, "walls"))
                if (const std::optional<int64_t> count = guard::readInteger(
                        *walls, child(planPointer, "walls"), kMinFloorPlanWalls, kMaxFloorPlanWalls, diagnostics))
                    spec.floorPlan.walls = static_cast<int32_t>(*count);
            if (const json* rotation = guard::findMember(*plan, "rotationDegrees"))
                if (const std::optional<float> degrees =
                        mf::readFloat(*rotation, child(planPointer, "rotationDegrees"), -kMaxFloorPlanRotationDegrees,
                                      kMaxFloorPlanRotationDegrees, diagnostics))
                    spec.floorPlan.rotationDegrees = *degrees;
        }
    }
    if (const json* patch = guard::findMember(room, "patchSize"))
        if (const std::optional<float> size =
                mf::readFloat(*patch, child(pointer, "patchSize"), kMinPatchSizeM, kMaxPatchSizeM, diagnostics))
            spec.patchSizeM = *size;
    if (const json* seed = guard::findMember(room, "seed"))
        if (const std::optional<uint32_t> value = readSeed(*seed, child(pointer, "seed"), diagnostics))
            spec.seed = *value;

    const auto readSurface = [&](const char* key, std::vector<MaterialShare>& shares)
    {
        if (const json* member = guard::requireMember(room, pointer, key, diagnostics))
            readShares(*member, child(pointer, key), shares, diagnostics);
    };
    readSurface("walls", spec.walls);
    readSurface("floor", spec.floor);
    readSurface("ceiling", spec.ceiling);
}

// ------------------------------------------------------------------------------ furnishing
void readKeepClear(const json& list, std::string_view pointer, std::vector<KeepClearZone>& zones,
                   std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireArray(list, pointer, kMaxKeepClearZones, diagnostics))
        return;
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        const std::string itemPointer = child(pointer, i);
        const json& item = list[i];
        if (!guard::requireObject(item, itemPointer, diagnostics))
            continue;
        guard::warnUnknownKeys(item, itemPointer, { "shape", "center", "halfSize", "radius" }, diagnostics);
        KeepClearZone zone;
        bool ok = true;
        std::optional<std::string> shape;
        if (const json* member = guard::requireMember(item, itemPointer, "shape", diagnostics))
            shape = guard::readString(*member, child(itemPointer, "shape"), 1, 16, diagnostics);
        if (shape && *shape == "rect")
            zone.shape = KeepClearZone::Shape::Rect;
        else if (shape && *shape == "circle")
            zone.shape = KeepClearZone::Shape::Circle;
        else
        {
            if (shape)
                addError(diagnostics, "unknown_value", child(itemPointer, "shape"), "the shapes are \"rect\" and \"circle\"");
            ok = false;
        }
        if (const json* member = guard::requireMember(item, itemPointer, "center", diagnostics))
        {
            if (const auto xz = readFloats<2>(*member, child(itemPointer, "center"), -kMaxCoordinateM, kMaxCoordinateM,
                                              diagnostics))
                zone.center = { (*xz)[0], (*xz)[1] };
            else
                ok = false;
        }
        else
        {
            ok = false;
        }
        if (ok && zone.shape == KeepClearZone::Shape::Rect)
        {
            if (const json* member = guard::requireMember(item, itemPointer, "halfSize", diagnostics))
            {
                if (const auto half = readFloats<2>(*member, child(itemPointer, "halfSize"), 0.0f, kMaxCoordinateM,
                                                    diagnostics))
                    zone.halfSize = { (*half)[0], (*half)[1] };
                else
                    ok = false;
            }
            else
            {
                ok = false;
            }
        }
        else if (ok)
        {
            if (const json* member = guard::requireMember(item, itemPointer, "radius", diagnostics))
            {
                if (const std::optional<float> radius =
                        mf::readFloat(*member, child(itemPointer, "radius"), 0.0f, kMaxCoordinateM, diagnostics))
                    zone.radius = *radius;
                else
                    ok = false;
            }
            else
            {
                ok = false;
            }
        }
        if (ok)
            zones.push_back(zone);
    }
}

bool isKnownStyle(std::string_view style) noexcept
{
    for (const std::string_view key : furnitureStyleKeys())
        if (key == style)
            return true;
    return false;
}

void readFurnishing(const json& furnishing, std::string_view pointer, FurnishingSpec& spec,
                    std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireObject(furnishing, pointer, diagnostics))
        return;
    guard::warnUnknownKeys(furnishing, pointer, { "enabled", "style", "density", "seed", "keepClear" }, diagnostics);
    if (const json* member = guard::findMember(furnishing, "enabled"))
        if (const std::optional<bool> enabled = guard::readBool(*member, child(pointer, "enabled"), diagnostics))
            spec.enabled = *enabled;
    if (const json* member = guard::findMember(furnishing, "style"))
    {
        if (const std::optional<std::string> style = guard::readString(*member, child(pointer, "style"), 1, 64, diagnostics))
        {
            if (isKnownStyle(*style))
                spec.style = *style;
            else
                addError(diagnostics, "unknown_value", child(pointer, "style"),
                         "unknown furniture style \"" + *style + "\"");
        }
    }
    if (const json* member = guard::findMember(furnishing, "density"))
        if (const std::optional<float> density =
                mf::readFloat(*member, child(pointer, "density"), 0.0f, kMaxFurnishingDensity, diagnostics))
            spec.density = *density;
    if (const json* member = guard::findMember(furnishing, "seed"))
        if (const std::optional<uint32_t> seed = readSeed(*member, child(pointer, "seed"), diagnostics))
            spec.seed = *seed;
    if (const json* member = guard::findMember(furnishing, "keepClear"))
        readKeepClear(*member, child(pointer, "keepClear"), spec.keepClear, diagnostics);
}

void readFurniture(const json& furniture, std::string_view pointer, SceneDocument& scene,
                   std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireObject(furniture, pointer, diagnostics))
        return;
    guard::warnUnknownKeys(furniture, pointer, { "overrides", "added" }, diagnostics);
    if (const json* list = guard::findMember(furniture, "overrides"))
    {
        const std::string listPointer = child(pointer, "overrides");
        if (guard::requireArray(*list, listPointer, kMaxGeneratedFurniture + kMaxManualFurniture, diagnostics))
        {
            for (std::size_t i = 0; i < list->size(); ++i)
            {
                const std::string itemPointer = child(listPointer, i);
                const json& item = (*list)[i];
                if (!guard::requireObject(item, itemPointer, diagnostics))
                    continue;
                guard::warnUnknownKeys(item, itemPointer, { "id", "position", "yawDegrees", "removed" }, diagnostics);
                FurnitureOverride change;
                bool ok = true;
                if (const json* member = guard::requireMember(item, itemPointer, "id", diagnostics))
                {
                    if (const std::optional<std::string> id = readFurnitureId(*member, child(itemPointer, "id"), diagnostics))
                        change.id = *id;
                    else
                        ok = false;
                }
                else
                {
                    ok = false;
                }
                if (const json* member = guard::findMember(item, "removed"))
                {
                    if (const std::optional<bool> removed = guard::readBool(*member, child(itemPointer, "removed"), diagnostics))
                        change.removed = *removed;
                    else
                        ok = false;
                }
                if (!change.removed)
                {
                    if (const std::optional<FurnitureTransform> transform = readTransform(item, itemPointer, true, diagnostics))
                        change.transform = *transform;
                    else
                        ok = false;
                }
                if (ok)
                    scene.overrides.push_back(std::move(change));
            }
        }
    }
    if (const json* list = guard::findMember(furniture, "added"))
    {
        const std::string listPointer = child(pointer, "added");
        if (guard::requireArray(*list, listPointer, kMaxManualFurniture, diagnostics))
        {
            for (std::size_t i = 0; i < list->size(); ++i)
            {
                const std::string itemPointer = child(listPointer, i);
                const json& item = (*list)[i];
                if (!guard::requireObject(item, itemPointer, diagnostics))
                    continue;
                guard::warnUnknownKeys(item, itemPointer, { "id", "item", "position", "yawDegrees" }, diagnostics);
                AddedFurniture piece;
                bool ok = true;
                if (const json* member = guard::requireMember(item, itemPointer, "id", diagnostics))
                {
                    if (const std::optional<std::string> id = readFurnitureId(*member, child(itemPointer, "id"), diagnostics))
                        piece.id = *id;
                    else
                        ok = false;
                }
                else
                {
                    ok = false;
                }
                if (const json* member = guard::requireMember(item, itemPointer, "item", diagnostics))
                {
                    if (const std::optional<std::string> key =
                            guard::readString(*member, child(itemPointer, "item"), 1, kFurnitureIdMaxBytes, diagnostics))
                        piece.item = *key;
                    else
                        ok = false;
                }
                else
                {
                    ok = false;
                }
                if (const std::optional<FurnitureTransform> transform = readTransform(item, itemPointer, true, diagnostics))
                    piece.transform = *transform;
                else
                    ok = false;
                if (ok)
                    scene.added.push_back(std::move(piece));
            }
        }
    }
}

// ------------------------------------------------------------------------------ materials
void readMaterials(const json& list, std::string_view pointer, std::vector<MaterialDefinition>& materials,
                   std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireArray(list, pointer, kMaxSceneMaterials, diagnostics))
        return;
    std::set<std::string> seen;
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        const std::string itemPointer = child(pointer, i);
        std::optional<MaterialDefinition> material = mf::materialFromJson(list[i], itemPointer, diagnostics);
        if (!material)
            continue;
        if (MaterialLibrary::builtIn().isBuiltIn(material->id))
        {
            addError(diagnostics, "builtin_id", child(itemPointer, "id"),
                     "\"" + material->id + "\" is the id of a built-in material and cannot be redefined");
            continue;
        }
        if (!seen.insert(material->id).second)
        {
            addError(diagnostics, "duplicate_id", child(itemPointer, "id"),
                     "the scene embeds \"" + material->id + "\" twice");
            continue;
        }
        materials.push_back(std::move(*material));
    }
}

// ------------------------------------------------------------------------------ writing

ordered_json number(float value)
{
    return mf::canonicalNumber(static_cast<double>(value));
}

ordered_json vec2Json(const glm::vec2& value)
{
    return ordered_json::array({ number(value.x), number(value.y) });
}

ordered_json vec3Json(const glm::vec3& value)
{
    return ordered_json::array({ number(value.x), number(value.y), number(value.z) });
}

ordered_json sharesToJson(const std::vector<MaterialShare>& shares)
{
    ordered_json list = ordered_json::array();
    for (const MaterialShare& share : shares)
    {
        ordered_json item = ordered_json::object();
        item["material"] = share.materialId;
        if (share.fill)
            item["fill"] = true;
        else
            item["percent"] = number(share.percent);
        if (share.placement)
            item["placement"] = mf::placementToJson(*share.placement);
        list.push_back(std::move(item));
    }
    return list;
}

ordered_json transformJson(ordered_json item, const FurnitureTransform& transform)
{
    item["position"] = vec3Json(transform.position);
    item["yawDegrees"] = number(transform.yawDegrees);
    return item;
}
} // namespace

Result<SceneDocument> parseSceneJson(std::string_view text)
{
    json_guard::Limits limits;
    limits.maxBytes = kSceneJsonMaxBytes;
    Result<json> parsed = json_guard::parseGuarded(text, limits);
    Result<SceneDocument> result;
    result.diagnostics = std::move(parsed.diagnostics);
    if (!parsed.ok())
        return result;

    const json& document = *parsed.value;
    std::vector<Diagnostic>& diagnostics = result.diagnostics;
    if (!guard::requireObject(document, "", diagnostics) || !mf::readFormatHeader(document, "", kSceneFormatName, diagnostics))
        return result;
    guard::warnUnknownKeys(document, "", { "format", "version", "name", "description", "room", "furnishing", "furniture", "materials" },
                           diagnostics);

    SceneDocument scene;
    if (const json* member = guard::requireMember(document, "", "name", diagnostics))
        if (const std::optional<std::string> name = guard::readString(*member, "/name", 1, kSceneNameMaxBytes, diagnostics))
            scene.name = *name;
    if (const json* member = guard::findMember(document, "description"))
        if (const std::optional<std::string> description =
                guard::readString(*member, "/description", 0, kSceneDescriptionMaxBytes, diagnostics))
            scene.description = *description;
    if (const json* member = guard::requireMember(document, "", "room", diagnostics))
        readRoom(*member, "/room", scene.room, diagnostics);
    if (const json* member = guard::findMember(document, "furnishing"))
        readFurnishing(*member, "/furnishing", scene.furnishing, diagnostics);
    if (const json* member = guard::findMember(document, "furniture"))
        readFurniture(*member, "/furniture", scene, diagnostics);
    if (const json* member = guard::findMember(document, "materials"))
        readMaterials(*member, "/materials", scene.materials, diagnostics);

    if (errorCount(diagnostics) == 0)
        result.value = std::move(scene);
    return result;
}

std::string writeSceneJson(const SceneDocument& scene, const MaterialLibrary& library)
{
    ordered_json document = ordered_json::object();
    document["format"] = std::string(kSceneFormatName);
    document["version"] = mf::kFormatVersion;
    document["name"] = scene.name;
    document["description"] = scene.description;

    const RoomSpec& room = scene.room;
    ordered_json roomJson = ordered_json::object();
    roomJson["width"] = number(room.width);
    roomJson["length"] = number(room.length);
    roomJson["height"] = number(room.height);
    ordered_json plan = ordered_json::object();
    plan["type"] = "regular";
    plan["walls"] = room.floorPlan.walls;
    plan["rotationDegrees"] = number(room.floorPlan.rotationDegrees);
    roomJson["floorPlan"] = std::move(plan);
    roomJson["patchSize"] = number(room.patchSizeM);
    roomJson["seed"] = static_cast<uint64_t>(room.seed);
    roomJson["walls"] = sharesToJson(room.walls);
    roomJson["floor"] = sharesToJson(room.floor);
    roomJson["ceiling"] = sharesToJson(room.ceiling);
    document["room"] = std::move(roomJson);

    const FurnishingSpec& furnishing = scene.furnishing;
    ordered_json furnishingJson = ordered_json::object();
    furnishingJson["enabled"] = furnishing.enabled;
    furnishingJson["style"] = furnishing.style;
    furnishingJson["density"] = number(furnishing.density);
    furnishingJson["seed"] = static_cast<uint64_t>(furnishing.seed);
    ordered_json zones = ordered_json::array();
    for (const KeepClearZone& zone : furnishing.keepClear)
    {
        ordered_json item = ordered_json::object();
        item["shape"] = zone.shape == KeepClearZone::Shape::Circle ? "circle" : "rect";
        item["center"] = vec2Json(zone.center);
        if (zone.shape == KeepClearZone::Shape::Circle)
            item["radius"] = number(zone.radius);
        else
            item["halfSize"] = vec2Json(zone.halfSize);
        zones.push_back(std::move(item));
    }
    furnishingJson["keepClear"] = std::move(zones);
    document["furnishing"] = std::move(furnishingJson);

    ordered_json overrides = ordered_json::array();
    for (const FurnitureOverride& change : scene.overrides)
    {
        ordered_json item = ordered_json::object();
        item["id"] = change.id;
        if (change.removed)
            item["removed"] = true;
        else if (change.transform)
            item = transformJson(std::move(item), *change.transform);
        overrides.push_back(std::move(item));
    }
    ordered_json added = ordered_json::array();
    for (const AddedFurniture& piece : scene.added)
    {
        ordered_json item = ordered_json::object();
        item["id"] = piece.id;
        item["item"] = piece.item;
        added.push_back(transformJson(std::move(item), piece.transform));
    }
    ordered_json furnitureJson = ordered_json::object();
    furnitureJson["overrides"] = std::move(overrides);
    furnitureJson["added"] = std::move(added);
    document["furniture"] = std::move(furnitureJson);

    // Materials: the ones the scene carries, then every used material that is neither built in nor
    // embedded yet (taken from `library`), in order of first use. Built-in ids are never embedded.
    ordered_json materials = ordered_json::array();
    std::set<std::string> embedded;
    for (const MaterialDefinition& material : scene.materials)
    {
        if (library.isBuiltIn(material.id) || !embedded.insert(material.id).second)
            continue;
        materials.push_back(mf::materialToJson(material));
    }
    for (const std::vector<MaterialShare>* shares : { &room.walls, &room.floor, &room.ceiling })
    {
        for (const MaterialShare& share : *shares)
        {
            if (library.isBuiltIn(share.materialId) || embedded.count(share.materialId) != 0)
                continue;
            if (const MaterialDefinition* material = library.find(share.materialId))
            {
                embedded.insert(share.materialId);
                materials.push_back(mf::materialToJson(*material));
            }
        }
    }
    document["materials"] = std::move(materials);
    return mf::dumpCanonical(document);
}
} // namespace nowave
