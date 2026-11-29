// Furnishing (phase-2 plan 3.7): deterministic placement of the furniture of a style and the
// manual overrides.
#include "generator/Furnishing.h"

#include "generator/Collision2D.h"
#include "generator/FurnitureOverrides.h"
#include "generator/Random.h"

#include <nowave/generator/GeneratorLimits.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/common.hpp>

namespace nowave::generator
{
namespace
{
constexpr int kAttemptsPerPiece = 64;
constexpr double kPolygonInsetM = 0.02;       // footprints stay 2 cm inside the floor plan
constexpr double kWallGapM = 0.03;            // gap between a piece and the wall it stands at
constexpr double kDoorClearanceM = 1.0;       // free depth in front of doors
constexpr double kWindowClearanceM = 0.5;     // depth of the zone in front of windows
constexpr double kHeadroomM = 0.1;            // furniture height <= room height - 0.1 m
constexpr double kRowsFrontOffsetM = 2.4;     // free depth in front of the first row (stage, teacher)
constexpr double kRowColumnGapM = 0.03;
constexpr double kPi = std::numbers::pi;

struct Edge
{
    glm::dvec2 start { 0.0, 0.0 };
    glm::dvec2 direction { 1.0, 0.0 }; // unit vector from start to end
    glm::dvec2 inward { 0.0, 1.0 };    // unit normal into the room
    double length = 0.0;
};

struct Zone
{
    OrientedRect rect;
    double minBlockingHeight = 0.0; // pieces taller than this are blocked (doors: 0 = every piece)
};

struct PlacedBody
{
    OrientedRect footprint;
    OrientedRect clearance; // footprint extended to the front by the item's front clearance
    double minDistanceM = 0.0;
};

double dot(const glm::dvec2& a, const glm::dvec2& b) noexcept
{
    return a.x * b.x + a.y * b.y;
}

double degreesFromRadians(double radians) noexcept
{
    return radians * 180.0 / kPi;
}

/** Yaw (radians) with the back of the piece (+z local) towards the wall of `edge`. */
double wallYaw(const Edge& edge) noexcept
{
    return std::atan2(-edge.inward.x, -edge.inward.y);
}

OrientedRect footprintRect(const glm::dvec2& center, const glm::dvec2& halfSize, double yawRadians) noexcept
{
    return { center, halfSize, yawRadians };
}

/** The footprint extended to the front (local -z) by `clearanceM`. */
OrientedRect clearanceRect(const OrientedRect& footprint, double clearanceM) noexcept
{
    OrientedRect rect = footprint;
    if (clearanceM > 0.0)
    {
        rect.halfSize.y += 0.5 * clearanceM;
        rect.center -= rectAxisZ(footprint) * (0.5 * clearanceM);
    }
    return rect;
}

class Placer
{
public:
    Placer(const FurnishingInput& input, const FurnitureStyle& style, const FurnitureCatalogData& catalog)
        : input_(input), style_(style), catalog_(catalog), rng_(subSeed(input.seed, "furnishing"))
    {
        const std::vector<glm::dvec2>& vertices = input.floorPlan.vertices;
        const std::size_t n = vertices.size();
        glm::dvec2 sum { 0.0, 0.0 };
        boundsMin_ = boundsMax_ = vertices.front();
        for (std::size_t i = 0; i < n; ++i)
        {
            Edge edge;
            edge.start = vertices[i];
            const glm::dvec2 d = vertices[(i + 1) % n] - vertices[i];
            edge.length = std::sqrt(dot(d, d));
            edge.direction = edge.length > 0.0 ? d / edge.length : glm::dvec2 { 1.0, 0.0 };
            edge.inward = polygonEdgeInwardNormal(input.floorPlan, i);
            edges_.push_back(edge);
            perimeter_ += edge.length;
            sum += vertices[i];
            boundsMin_ = glm::min(boundsMin_, vertices[i]);
            boundsMax_ = glm::max(boundsMax_, vertices[i]);
        }
        centroid_ = sum / static_cast<double>(n);
        area_ = polygonArea(input.floorPlan);
        buildOpeningZones();
    }

    FurnishingResult run()
    {
        FurnishingResult result;
        const std::vector<const FurnitureStyleEntry*> pieces = buildPieceList();
        const double density = std::isnan(input_.density) ? 0.0 : std::clamp(input_.density, 0.0, 1.0);
        const std::size_t wanted = static_cast<std::size_t>(std::floor(density * static_cast<double>(pieces.size()) + 0.5));

        std::unordered_map<std::string, int> counters;
        for (std::size_t index = 0; index < pieces.size() && result.placed.size() < wanted; ++index)
        {
            const FurnitureItem* item = findFurnitureItem(catalog_, pieces[index]->item);
            if (item == nullptr)
                continue;
            const double height = itemHeight(*item);
            if (height > input_.heightM - kHeadroomM + 1e-9)
            {
                result.warnings.push_back(Diagnostic::warning(
                    "furniture_too_tall", "", "\"" + item->key + "\" is too tall for this room and was skipped"));
                continue;
            }
            const std::optional<OrientedRect> rect = tryPlace(*item, height);
            if (!rect)
            {
                result.warnings.push_back(Diagnostic::warning(
                    "furniture_not_placed", "", "no place found for \"" + item->key + "\""));
                continue;
            }
            PlacedFurniture placed;
            placed.item = item->key;
            placed.id = item->key + "-" + std::to_string(++counters[item->key]);
            placed.position = rect->center;
            placed.yawDegrees = degreesFromRadians(rect->yawRadians);
            placed.footprintHalfSize = rect->halfSize;
            placed.heightM = height;
            result.placed.push_back(std::move(placed));
        }
        return result;
    }

private:
    void buildOpeningZones()
    {
        for (const Opening& opening : input_.openings)
        {
            if (opening.wall < 0 || static_cast<std::size_t>(opening.wall) >= edges_.size())
                continue;
            const Edge& edge = edges_[static_cast<std::size_t>(opening.wall)];
            const bool door = opening.kind == OpeningKind::Door;
            const double depth = door ? kDoorClearanceM : kWindowClearanceM;
            const glm::dvec2 center = edge.start + edge.direction * opening.centerAlongM + edge.inward * (0.5 * depth);
            Zone zone;
            zone.rect = rectFromAxis(center, { 0.5 * opening.widthM, 0.5 * depth }, edge.direction);
            zone.minBlockingHeight = door ? 0.0 : opening.bottomM;
            zones_.push_back(zone);
        }
    }

    /** All pieces of the style for density 1, in the (seeded, weighted) order of placement. */
    std::vector<const FurnitureStyleEntry*> buildPieceList()
    {
        std::vector<const FurnitureStyleEntry*> pieces;
        for (const FurnitureStyleEntry& entry : style_.entries)
        {
            if (findFurnitureItem(catalog_, entry.item) == nullptr)
                continue;
            const double low = entry.minPer100M2 * area_ / 100.0;
            const double high = entry.maxPer100M2 * area_ / 100.0;
            const long count = std::max(static_cast<long>(std::ceil(low - 1e-9)), std::lround(high));
            for (long i = 0; i < count && pieces.size() < kMaxGeneratedFurniture; ++i)
                pieces.push_back(&entry);
        }
        // Weighted random order without replacement (Efraimidis-Spirakis keys u^(1/weight)).
        std::vector<std::pair<double, std::size_t>> keys;
        keys.reserve(pieces.size());
        for (std::size_t i = 0; i < pieces.size(); ++i)
            keys.emplace_back(std::pow(rng_.uniform01(), 1.0 / std::max(pieces[i]->weight, 1e-6)), i);
        std::stable_sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) {
            return a.first != b.first ? a.first > b.first : a.second < b.second;
        });
        std::vector<const FurnitureStyleEntry*> ordered;
        ordered.reserve(pieces.size());
        for (const auto& key : keys)
            ordered.push_back(pieces[key.second]);
        return ordered;
    }

    std::size_t pick(double u, std::size_t count) const noexcept
    {
        return std::min(count - 1, static_cast<std::size_t>(u * static_cast<double>(count)));
    }

    /** Moves `center` into the region where a footprint with this orientation fits the polygon. */
    glm::dvec2 pushInside(glm::dvec2 center, const glm::dvec2& halfSize, double yaw) const noexcept
    {
        const OrientedRect probe { center, halfSize, yaw };
        const glm::dvec2 ax = rectAxisX(probe), az = rectAxisZ(probe);
        for (int pass = 0; pass < 3; ++pass)
            for (const Edge& edge : edges_)
            {
                const double support = halfSize.x * std::abs(dot(edge.inward, ax)) + halfSize.y * std::abs(dot(edge.inward, az));
                const double need = kPolygonInsetM + kWallGapM * 0.5 + support;
                const double have = dot(center - edge.start, edge.inward);
                if (have < need)
                    center += edge.inward * (need - have);
            }
        return center;
    }

    double alignedOrRandomYaw(double chooseU, double wallU, double angleU) const noexcept
    {
        if (chooseU < 0.8)
        {
            const Edge& edge = edges_[pick(wallU, edges_.size())];
            const int quarter = static_cast<int>(std::floor(angleU * 4.0)) & 3;
            return wallYaw(edge) + 0.5 * kPi * quarter;
        }
        return angleU * 2.0 * kPi;
    }

    std::size_t frontWall() const noexcept
    {
        const int32_t wall = style_.rows ? style_.rows->frontWall : 0;
        return std::min(edges_.size() - 1, static_cast<std::size_t>(std::max(wall, 0)));
    }

    /** Next candidate footprint of the piece; exactly four random numbers are drawn every time. */
    std::optional<OrientedRect> candidate(const FurnitureItem& item, const glm::dvec2& half, int attempt)
    {
        const double u1 = rng_.uniform01(), u2 = rng_.uniform01(), u3 = rng_.uniform01(), u4 = rng_.uniform01();
        switch (item.mode)
        {
        case FurniturePlacementMode::Wall:
        {
            std::size_t wall = frontWall();
            if (!style_.rows)
            {
                double target = u1 * perimeter_;
                wall = 0;
                while (wall + 1 < edges_.size() && target >= edges_[wall].length)
                {
                    target -= edges_[wall].length;
                    ++wall;
                }
            }
            const Edge& edge = edges_[wall];
            const double low = half.x + kWallGapM, high = edge.length - half.x - kWallGapM;
            if (high < low)
                return std::nullopt;
            const glm::dvec2 center = edge.start + edge.direction * (low + u2 * (high - low)) +
                                      edge.inward * (half.y + kWallGapM);
            return footprintRect(center, half, wallYaw(edge));
        }
        case FurniturePlacementMode::Corner:
        {
            const Edge& edge = edges_[pick(u1, edges_.size())];
            const glm::dvec2 center = edge.start + edge.direction * (half.x + kWallGapM) +
                                      edge.inward * (half.y + kWallGapM);
            return footprintRect(center, half, wallYaw(edge));
        }
        case FurniturePlacementMode::Free:
        {
            const double yaw = alignedOrRandomYaw(u4, u3, u3 * 7.0 - std::floor(u3 * 7.0));
            const glm::dvec2 raw { boundsMin_.x + u1 * (boundsMax_.x - boundsMin_.x),
                                   boundsMin_.y + u2 * (boundsMax_.y - boundsMin_.y) };
            return footprintRect(pushInside(raw, half, yaw), half, yaw);
        }
        case FurniturePlacementMode::Center:
        {
            const double yaw = alignedOrRandomYaw(u4, u3, u3 * 7.0 - std::floor(u3 * 7.0));
            const double reach = 0.25 + 0.75 * static_cast<double>(attempt) / (kAttemptsPerPiece - 1); // widens with every attempt
            const glm::dvec2 spread = reach * 0.5 * (boundsMax_ - boundsMin_);
            const glm::dvec2 raw { centroid_.x + (2.0 * u1 - 1.0) * spread.x, centroid_.y + (2.0 * u2 - 1.0) * spread.y };
            return footprintRect(pushInside(raw, half, yaw), half, yaw);
        }
        case FurniturePlacementMode::Rows:
        {
            const FurnitureRowLayout rows = style_.rows.value_or(FurnitureRowLayout {});
            const Edge& edge = edges_[frontWall()];
            double alongMin = 1e300, alongMax = -1e300, depthMax = -1e300;
            for (const glm::dvec2& vertex : input_.floorPlan.vertices)
            {
                alongMin = std::min(alongMin, dot(vertex - edge.start, edge.direction));
                alongMax = std::max(alongMax, dot(vertex - edge.start, edge.direction));
                depthMax = std::max(depthMax, dot(vertex - edge.start, edge.inward));
            }
            const double spacing = std::max(rows.rowSpacingM, 2.0 * half.y);
            const double step = 2.0 * half.x + kRowColumnGapM;
            const long maxRows = static_cast<long>(
                std::floor((depthMax - kPolygonInsetM - kRowsFrontOffsetM - 2.0 * half.y) / spacing + 1e-9)) + 1;
            const long maxColumns = static_cast<long>(std::floor(
                (0.5 * (alongMax - alongMin) - 0.5 * rows.aisleWidthM - kPolygonInsetM) / step + 1e-9));
            if (maxRows < 1 || maxColumns < 1)
                return std::nullopt;
            const long row = static_cast<long>(pick(u1, static_cast<std::size_t>(maxRows)));
            const long column = static_cast<long>(pick(u2, static_cast<std::size_t>(maxColumns)));
            const double side = u3 < 0.5 ? -1.0 : 1.0;
            const double along = 0.5 * (alongMin + alongMax) +
                                 side * (0.5 * rows.aisleWidthM + half.x + static_cast<double>(column) * step);
            const double depth = kRowsFrontOffsetM + half.y + static_cast<double>(row) * spacing;
            const glm::dvec2 center = edge.start + edge.direction * along + edge.inward * depth;
            // Rows face the front wall: the front (local -z) points to -inward.
            return footprintRect(center, half, std::atan2(edge.inward.x, edge.inward.y));
        }
        }
        return std::nullopt;
    }

    bool accepts(const FurnitureItem& item, double height, const OrientedRect& footprint,
                 const OrientedRect& clearance) const
    {
        if (!rectInsidePolygon(footprint, input_.floorPlan, kPolygonInsetM))
            return false;
        for (const KeepClearZone& zone : input_.keepClear)
            if (rectIntersectsZone(footprint, zone))
                return false;
        for (const Zone& zone : zones_)
            if (height > zone.minBlockingHeight && rectsOverlap(footprint, zone.rect, 0.0))
                return false;
        for (const PlacedBody& other : placed_)
        {
            if (rectsOverlap(footprint, other.footprint, std::max(item.minDistanceM, other.minDistanceM)))
                return false;
            if (rectsOverlap(clearance, other.footprint, 0.0) || rectsOverlap(footprint, other.clearance, 0.0))
                return false;
        }
        return true;
    }

    std::optional<OrientedRect> tryPlace(const FurnitureItem& item, double height)
    {
        const glm::dvec2 half = footprintHalfSize(item);
        for (int attempt = 0; attempt < kAttemptsPerPiece; ++attempt)
        {
            const std::optional<OrientedRect> rect = candidate(item, half, attempt);
            if (!rect)
                continue;
            const OrientedRect clearance = clearanceRect(*rect, item.frontClearanceM);
            if (!accepts(item, height, *rect, clearance))
                continue;
            placed_.push_back({ *rect, clearance, item.minDistanceM });
            return rect;
        }
        return std::nullopt;
    }

    const FurnishingInput& input_;
    const FurnitureStyle& style_;
    const FurnitureCatalogData& catalog_;
    SplitMix64 rng_;
    std::vector<Edge> edges_;
    std::vector<Zone> zones_;
    std::vector<PlacedBody> placed_;
    glm::dvec2 boundsMin_ { 0.0, 0.0 }, boundsMax_ { 0.0, 0.0 }, centroid_ { 0.0, 0.0 };
    double perimeter_ = 0.0;
    double area_ = 0.0;
};
} // namespace

glm::dvec2 footprintHalfSize(const FurnitureItem& item) noexcept
{
    glm::dvec2 half { 0.0, 0.0 };
    for (const FurniturePart& part : item.parts)
    {
        half.x = std::max(half.x, std::abs(part.offset.x) + 0.5 * part.size.x);
        half.y = std::max(half.y, std::abs(part.offset.z) + 0.5 * part.size.z);
    }
    return half;
}

double itemHeight(const FurnitureItem& item) noexcept
{
    double height = 0.0;
    for (const FurniturePart& part : item.parts)
        height = std::max(height, part.offset.y + part.size.y);
    return height;
}

FurnishingResult furnish(const FurnishingInput& input, const FurnitureCatalogData& catalog)
{
    FurnishingResult result;
    const FurnitureStyle* style = findFurnitureStyle(catalog, input.style);
    if (style == nullptr)
    {
        if (!input.style.empty())
            result.warnings.push_back(
                Diagnostic::warning("unknown_style", "/furnishing/style", "unknown furniture style \"" + input.style + "\""));
        return result;
    }
    if (input.floorPlan.vertices.size() < 3 || style->entries.empty())
        return result;
    return Placer(input, *style, catalog).run();
}

FurnitureOverrideResult applyFurnitureOverrides(const FurnishingResult& generated,
                                                std::span<const FurnitureOverride> overrides,
                                                std::span<const AddedFurniture> added, const Polygon2& floorPlan,
                                                const FurnitureCatalogData& catalog)
{
    FurnitureOverrideResult result;
    for (const PlacedFurniture& piece : generated.placed)
        result.furniture.push_back({ piece.id, piece.item, { piece.position.x, 0.0, piece.position.y }, piece.yawDegrees, false });

    const auto outsideRoom = [&](const FurnitureInstance& instance) {
        const FurnitureItem* item = findFurnitureItem(catalog, instance.item);
        if (item == nullptr || floorPlan.vertices.size() < 3)
            return false;
        const OrientedRect rect { { instance.position.x, instance.position.z },
                                  footprintHalfSize(*item),
                                  instance.yawDegrees * kPi / 180.0 };
        return !rectInsidePolygon(rect, floorPlan, 0.0);
    };
    const auto findById = [&](const std::string& id) {
        return std::find_if(result.furniture.begin(), result.furniture.end(),
                            [&](const FurnitureInstance& f) { return f.id == id; });
    };
    const auto clampY = [&](double y, const std::string& pointer) {
        if (y >= 0.0)
            return y;
        result.warnings.push_back(Diagnostic::warning("negative_height", pointer, "y below the floor was set to 0"));
        return 0.0;
    };

    for (std::size_t i = 0; i < overrides.size(); ++i)
    {
        const FurnitureOverride& change = overrides[i];
        const std::string pointer = "/furniture/overrides/" + std::to_string(i);
        const auto it = findById(change.id);
        if (it == result.furniture.end())
        {
            result.warnings.push_back(Diagnostic::warning("unknown_furniture_id", pointer + "/id",
                                                          "no furniture with id \"" + change.id + "\""));
            continue;
        }
        if (change.removed)
        {
            result.furniture.erase(it);
            continue;
        }
        if (change.transform)
        {
            it->position = { change.transform->position.x, clampY(change.transform->position.y, pointer + "/position"),
                             change.transform->position.z };
            it->yawDegrees = change.transform->yawDegrees;
            if (outsideRoom(*it))
                result.warnings.push_back(Diagnostic::warning("furniture_outside_room", pointer,
                                                              "\"" + change.id + "\" lies outside the room"));
        }
    }

    for (std::size_t i = 0; i < added.size(); ++i)
    {
        const AddedFurniture& piece = added[i];
        const std::string pointer = "/furniture/added/" + std::to_string(i);
        if (piece.id.empty() || piece.id.size() > kFurnitureIdMaxBytes)
        {
            result.warnings.push_back(Diagnostic::warning("invalid_furniture_id", pointer + "/id",
                                                          "the id of an added piece must have 1 to 63 bytes"));
            continue;
        }
        if (findFurnitureItem(catalog, piece.item) == nullptr)
        {
            result.warnings.push_back(Diagnostic::warning("unknown_furniture_item", pointer + "/item",
                                                          "unknown furniture item \"" + piece.item + "\""));
            continue;
        }
        if (findById(piece.id) != result.furniture.end())
        {
            result.warnings.push_back(Diagnostic::warning("duplicate_furniture_id", pointer + "/id",
                                                          "furniture id \"" + piece.id + "\" exists already"));
            continue;
        }
        FurnitureInstance instance { piece.id, piece.item,
                                     { piece.transform.position.x, clampY(piece.transform.position.y, pointer + "/position"),
                                       piece.transform.position.z },
                                     piece.transform.yawDegrees, true };
        if (outsideRoom(instance))
            result.warnings.push_back(Diagnostic::warning("furniture_outside_room", pointer,
                                                          "\"" + piece.id + "\" lies outside the room"));
        result.furniture.push_back(std::move(instance));
    }
    return result;
}
} // namespace nowave::generator
