// Manual furniture changes of a scene document (phase-4 P4-05a). Interface: <nowave/generator/SceneEdit.h>.
#include <nowave/generator/SceneEdit.h>

#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/GeneratorLimits.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace nowave
{
namespace
{
constexpr std::size_t kMaxOverrides = kMaxGeneratedFurniture + kMaxManualFurniture;

bool inRange(float value, float low, float high) noexcept
{
    return std::isfinite(value) && value >= low && value <= high;
}

Diagnostic invalidArgument(std::string message)
{
    return Diagnostic::error("invalid_argument", "", std::move(message));
}

Diagnostic limitReached(std::string message)
{
    return Diagnostic::error("limit_reached", "", std::move(message));
}

/** Empty if the id is usable, else the reason. */
std::string idProblem(std::string_view id)
{
    if (id.empty())
        return "a furniture id or key is empty";
    if (id.size() > kFurnitureIdMaxBytes)
        return "a furniture id is longer than 63 bytes";
    return {};
}

/** Empty if the transform is within the ranges of the scene format, else the reason. */
std::string transformProblem(const FurnitureTransform& transform)
{
    const glm::vec3& p = transform.position;
    if (!inRange(p.x, -kMaxFurniturePositionM, kMaxFurniturePositionM) || !inRange(p.y, 0.0f, kMaxFurniturePositionM)
        || !inRange(p.z, -kMaxFurniturePositionM, kMaxFurniturePositionM))
        return "position must be finite, x and z within +-1000 m, y within 0 .. 1000 m";
    if (!inRange(transform.yawDegrees, -kMaxFurnitureYawDegrees, kMaxFurnitureYawDegrees))
        return "yaw_degrees must be -360 .. 360";
    return {};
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

/** A new override for `id`, or nullptr if the document is full. */
FurnitureOverride* newOverride(SceneDocument& document, std::string_view id)
{
    if (document.overrides.size() >= kMaxOverrides)
        return nullptr;
    document.overrides.emplace_back();
    document.overrides.back().id.assign(id.data(), id.size());
    return &document.overrides.back();
}

constexpr const char* kOverridesFull = "the scene already has the maximum number of overrides";

Result<std::monostate> done()
{
    Result<std::monostate> result;
    result.value.emplace();
    return result;
}
} // namespace

Result<std::monostate> moveFurniture(SceneDocument& document, std::string_view id, const FurnitureTransform& transform)
{
    if (const std::string problem = idProblem(id); !problem.empty())
        return Result<std::monostate>::failure(invalidArgument(problem));
    if (const std::string problem = transformProblem(transform); !problem.empty())
        return Result<std::monostate>::failure(invalidArgument(problem));
    if (AddedFurniture* piece = findAdded(document, id))
        piece->transform = transform;
    else if (FurnitureOverride* change = findOverride(document, id))
    {
        change->transform = transform;
        change->removed = false;
    }
    else
    {
        FurnitureOverride* created = newOverride(document, id);
        if (created == nullptr)
            return Result<std::monostate>::failure(limitReached(kOverridesFull));
        created->transform = transform;
    }
    return done();
}

Result<std::monostate> removeFurniture(SceneDocument& document, std::string_view id)
{
    if (const std::string problem = idProblem(id); !problem.empty())
        return Result<std::monostate>::failure(invalidArgument(problem));
    if (AddedFurniture* piece = findAdded(document, id))
        document.added.erase(document.added.begin() + (piece - document.added.data()));
    else if (FurnitureOverride* change = findOverride(document, id))
    {
        change->removed = true;
        change->transform.reset();
    }
    else
    {
        FurnitureOverride* created = newOverride(document, id);
        if (created == nullptr)
            return Result<std::monostate>::failure(limitReached(kOverridesFull));
        created->removed = true;
    }
    return done();
}

Result<std::string> addFurniture(SceneDocument& document, std::string_view item, const FurnitureTransform& transform)
{
    if (const std::string problem = idProblem(item); !problem.empty())
        return Result<std::string>::failure(invalidArgument(problem));
    const auto keys = furnitureItemKeys();
    if (std::find(keys.begin(), keys.end(), item) == keys.end())
        return Result<std::string>::failure(invalidArgument("item is not a nw_furniture_item_key()"));
    if (const std::string problem = transformProblem(transform); !problem.empty())
        return Result<std::string>::failure(invalidArgument(problem));
    if (document.added.size() >= kMaxManualFurniture)
        return Result<std::string>::failure(limitReached("the scene already has the maximum number of added pieces (200)"));

    // "<item>-added-<n>": the smallest n that no added piece or override uses (generated ids are
    // "<item>-<n>", so they cannot collide).
    std::string id;
    for (std::size_t n = 1;; ++n)
    {
        id = std::string(item) + "-added-" + std::to_string(n);
        if (findAdded(document, id) == nullptr && findOverride(document, id) == nullptr)
            break;
    }
    if (id.size() > kFurnitureIdMaxBytes)
        return Result<std::string>::failure(invalidArgument("the generated id would be longer than 63 bytes"));
    AddedFurniture piece;
    piece.id = id;
    piece.item.assign(item.data(), item.size());
    piece.transform = transform;
    document.added.push_back(std::move(piece));
    Result<std::string> result;
    result.value = std::move(id);
    return result;
}

void resetFurniture(SceneDocument& document) noexcept
{
    document.overrides.clear();
    document.added.clear();
}
} // namespace nowave
