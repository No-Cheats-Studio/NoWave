// [generator][furnishing] (phase-2 P2-06, plan 3.7): furniture catalogue and styles, 2D collision,
// deterministic placement, manual overrides and furniture geometry.
//
// The placement tests judge the result with their own, independent geometry (polygon clipping,
// point-segment distances), not with the collision functions of the implementation.
#include <nowave/generator/FurnitureCatalog.h>

#include "furniture_data.h"
#include "generator/Collision2D.h"
#include "generator/Furnishing.h"
#include "generator/FurnitureGeometry.h"
#include "generator/FurnitureOverrides.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <numbers>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

using namespace nowave;
using namespace nowave::generator;

namespace
{
constexpr double kPi = std::numbers::pi;

// The 24 material ids of plan 3.4 (P2-07 checks the catalogue against the library itself).
const std::set<std::string> kMaterialIds {
    "concrete_rough", "concrete_floor", "brick_rough",  "brick_painted", "plaster",       "limestone",
    "marble",         "ceramic_tiles",  "glass_window", "glass_double",  "plasterboard",  "wood_panel",
    "parquet",        "solid_wood",     "linoleum",     "carpet_thin",   "carpet_thick",  "curtain_heavy",
    "curtain_light",  "mineral_wool",   "ceiling_tile", "upholstery",    "audience",      "metal"
};

const std::vector<std::string> kStyleKeys { "classroom", "concert", "garage", "lobby", "living", "none", "office", "studio" };

// ------------------------------------------------------------------------------ test rooms
using P2 = glm::dvec2;

struct Room
{
    const char* name;
    FurnishingInput input;
};

Polygon2 rectangle(double width, double length)
{
    return { { { 0.5 * width, -0.5 * length }, { -0.5 * width, -0.5 * length }, { -0.5 * width, 0.5 * length }, { 0.5 * width, 0.5 * length } } };
}

/** Regular hexagon scaled to width x length (x = a cos(theta), z = -b sin(theta), plan 3.6). */
Polygon2 hexagon(double width, double length)
{
    Polygon2 polygon;
    double xMax = 0.0, zMax = 0.0;
    std::vector<P2> raw;
    for (int i = 0; i < 6; ++i)
    {
        const double theta = kPi / 6.0 + 2.0 * kPi * i / 6.0;
        raw.push_back({ std::cos(theta), -std::sin(theta) });
        xMax = std::max(xMax, std::abs(raw.back().x));
        zMax = std::max(zMax, std::abs(raw.back().y));
    }
    for (const P2& p : raw)
        polygon.vertices.push_back({ p.x / xMax * 0.5 * width, p.y / zMax * 0.5 * length });
    return polygon;
}

std::vector<WallInfo> wallsOf(const Polygon2& polygon)
{
    std::vector<WallInfo> walls;
    for (std::size_t i = 0; i < polygon.vertices.size(); ++i)
    {
        WallInfo wall;
        wall.start = polygon.vertices[i];
        wall.end = polygon.vertices[(i + 1) % polygon.vertices.size()];
        wall.lengthM = glm::length(wall.end - wall.start);
        walls.push_back(wall);
    }
    return walls;
}

std::vector<Room> standardRooms()
{
    std::vector<Room> rooms;
    for (int index = 0; index < 3; ++index)
    {
        FurnishingInput input;
        const double heights[] { 2.6, 3.0, 3.5 };
        input.floorPlan = index == 0 ? rectangle(5.0, 4.0) : index == 1 ? rectangle(8.0, 6.0) : hexagon(10.0, 8.0);
        input.heightM = heights[index];
        input.walls = wallsOf(input.floorPlan);
        // a door on wall 0 and a window on wall 2 (hexagon: 3)
        Opening door;
        door.kind = OpeningKind::Door;
        door.wall = 0;
        door.centerAlongM = 0.5 * input.walls[0].lengthM;
        door.widthM = 0.9;
        door.heightM = 2.0;
        Opening window;
        window.kind = OpeningKind::Window;
        window.wall = index == 2 ? 3 : 2;
        window.centerAlongM = 0.4 * input.walls[static_cast<std::size_t>(window.wall)].lengthM;
        window.widthM = 1.2;
        window.bottomM = 0.9;
        window.heightM = 1.2;
        input.openings = { door, window };
        KeepClearZone circle;
        circle.shape = KeepClearZone::Shape::Circle;
        circle.center = { 0.3f, 0.2f };
        circle.radius = 0.7f;
        KeepClearZone box;
        box.shape = KeepClearZone::Shape::Rect;
        box.center = { -1.0f, -0.6f };
        box.halfSize = { 0.5f, 0.4f };
        input.keepClear = { circle, box };
        rooms.push_back({ index == 0 ? "rect 5x4" : index == 1 ? "rect 8x6" : "hexagon 10x8", std::move(input) });
    }
    return rooms;
}

// ------------------------------------------------------------------------------ independent geometry
double signedArea(const std::vector<P2>& poly)
{
    double sum = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i)
    {
        const P2& a = poly[i];
        const P2& b = poly[(i + 1) % poly.size()];
        sum += a.x * b.y - b.x * a.y;
    }
    return 0.5 * sum;
}

/** Corners of a footprint: world = x * (cos, -sin) + z * (sin, cos), rotation about +y. */
std::vector<P2> cornersOf(const P2& center, const P2& half, double yawDegrees)
{
    const double yaw = yawDegrees * kPi / 180.0;
    const P2 ax { std::cos(yaw), -std::sin(yaw) }, az { std::sin(yaw), std::cos(yaw) };
    std::vector<P2> result;
    for (const P2& s : { P2 { -1, -1 }, P2 { 1, -1 }, P2 { 1, 1 }, P2 { -1, 1 } })
        result.push_back(center + ax * (s.x * half.x) + az * (s.y * half.y));
    return result;
}

std::vector<P2> cornersOf(const PlacedFurniture& f)
{
    return cornersOf(f.position, f.footprintHalfSize, f.yawDegrees);
}

/** Sutherland-Hodgman: area of the intersection of two convex polygons. */
double intersectionArea(std::vector<P2> subject, std::vector<P2> clip)
{
    if (signedArea(clip) < 0.0)
        std::reverse(clip.begin(), clip.end());
    if (signedArea(subject) < 0.0)
        std::reverse(subject.begin(), subject.end());
    for (std::size_t e = 0; e < clip.size() && !subject.empty(); ++e)
    {
        const P2 a = clip[e], b = clip[(e + 1) % clip.size()];
        const auto side = [&](const P2& p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); };
        std::vector<P2> out;
        for (std::size_t i = 0; i < subject.size(); ++i)
        {
            const P2 p = subject[i], q = subject[(i + 1) % subject.size()];
            const double sp = side(p), sq = side(q);
            if (sp >= 0.0)
                out.push_back(p);
            if ((sp >= 0.0) != (sq >= 0.0))
                out.push_back(p + (q - p) * (sp / (sp - sq)));
        }
        subject = std::move(out);
    }
    return subject.size() < 3 ? 0.0 : std::abs(signedArea(subject));
}

double pointSegmentDistance(const P2& p, const P2& a, const P2& b)
{
    const P2 ab = b - a;
    const double t = std::clamp(glm::dot(p - a, ab) / glm::dot(ab, ab), 0.0, 1.0);
    return glm::length(p - (a + ab * t));
}

bool pointInConvex(const P2& p, std::vector<P2> poly)
{
    if (signedArea(poly) < 0.0)
        std::reverse(poly.begin(), poly.end());
    for (std::size_t i = 0; i < poly.size(); ++i)
    {
        const P2 a = poly[i], b = poly[(i + 1) % poly.size()];
        if ((b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x) < 0.0)
            return false;
    }
    return true;
}

double distanceToPolygonEdge(const P2& p, const std::vector<P2>& poly)
{
    double best = 1e300;
    for (std::size_t i = 0; i < poly.size(); ++i)
        best = std::min(best, pointSegmentDistance(p, poly[i], poly[(i + 1) % poly.size()]));
    return best;
}

/** Distance from a point to a convex polygon (0 inside). */
double distanceToConvex(const P2& p, const std::vector<P2>& poly)
{
    return pointInConvex(p, poly) ? 0.0 : distanceToPolygonEdge(p, poly);
}

/** The zone in front of an opening, built from the wall like a person would draw it. */
std::vector<P2> openingZone(const FurnishingInput& input, const Opening& opening, double depth)
{
    const P2 start = input.floorPlan.vertices[static_cast<std::size_t>(opening.wall)];
    const P2 end = input.floorPlan.vertices[(static_cast<std::size_t>(opening.wall) + 1) % input.floorPlan.vertices.size()];
    const P2 d = glm::normalize(end - start);
    P2 n { -d.y, d.x };
    P2 centroid { 0, 0 };
    for (const P2& v : input.floorPlan.vertices)
        centroid += v / static_cast<double>(input.floorPlan.vertices.size());
    if (glm::dot(n, centroid - start) < 0.0)
        n = -n;
    const P2 p0 = start + d * (opening.centerAlongM - 0.5 * opening.widthM);
    const P2 p1 = start + d * (opening.centerAlongM + 0.5 * opening.widthM);
    return { p0, p1, p1 + n * depth, p0 + n * depth };
}

/** All conditions of plan 3.7 for one result; returns the first violation (empty = fine). */
std::string checkResult(const FurnishingInput& input, const FurnishingResult& result, const FurnitureCatalogData& catalog)
{
    const double inset = 0.02 - 1e-9;
    for (std::size_t i = 0; i < result.placed.size(); ++i)
    {
        const PlacedFurniture& f = result.placed[i];
        const FurnitureItem* item = findFurnitureItem(catalog, f.item);
        if (item == nullptr)
            return f.id + ": unknown item";
        const std::vector<P2> corners = cornersOf(f);
        // inside the polygon, 2 cm inset: every corner at least 2 cm from every edge and inside
        for (const P2& c : corners)
        {
            if (!pointInConvex(c, input.floorPlan.vertices))
                return f.id + ": corner outside the polygon";
            if (distanceToPolygonEdge(c, input.floorPlan.vertices) < inset)
                return f.id + ": closer than 2 cm to a wall";
        }
        if (f.heightM > input.heightM - 0.1 + 1e-9)
            return f.id + ": too tall";
        if (std::abs(f.heightM - itemHeight(*item)) > 1e-12)
            return f.id + ": height does not match the item";
        for (std::size_t j = i + 1; j < result.placed.size(); ++j)
        {
            if (intersectionArea(corners, cornersOf(result.placed[j])) > 1e-6)
                return f.id + " overlaps " + result.placed[j].id;
            const FurnitureItem* other = findFurnitureItem(catalog, result.placed[j].item);
            const double minDistance = std::max(item->minDistanceM, other->minDistanceM);
            // true distance between the rectangles >= minDistance (corner-to-edge distances)
            double distance = 1e300;
            const std::vector<P2> otherCorners = cornersOf(result.placed[j]);
            for (const P2& c : corners)
                distance = std::min(distance, distanceToPolygonEdge(c, otherCorners));
            for (const P2& c : otherCorners)
                distance = std::min(distance, distanceToPolygonEdge(c, corners));
            if (distance < minDistance - 1e-9)
                return f.id + " too close to " + result.placed[j].id;
        }
        for (const KeepClearZone& zone : input.keepClear)
        {
            if (zone.shape == KeepClearZone::Shape::Circle)
            {
                if (distanceToConvex({ zone.center.x, zone.center.y }, corners) < static_cast<double>(zone.radius) - 1e-9)
                    return f.id + ": inside a keep-clear circle";
            }
            else
            {
                const std::vector<P2> box = cornersOf({ zone.center.x, zone.center.y }, { zone.halfSize.x, zone.halfSize.y }, 0.0);
                if (intersectionArea(corners, box) > 1e-9)
                    return f.id + ": inside a keep-clear rectangle";
            }
        }
        for (const Opening& opening : input.openings)
        {
            if (opening.kind == OpeningKind::Door)
            {
                if (intersectionArea(corners, openingZone(input, opening, 1.0)) > 1e-9)
                    return f.id + ": blocks a door";
            }
            else if (f.heightM > opening.bottomM && intersectionArea(corners, openingZone(input, opening, 0.5)) > 1e-9)
                return f.id + ": tall piece in front of a window";
        }
    }
    // ids: "<item>-<n>", counted in placement order
    std::map<std::string, int> counters;
    for (const PlacedFurniture& f : result.placed)
        if (f.id != f.item + "-" + std::to_string(++counters[f.item]))
            return f.id + ": id is not <item>-<n> in placement order";
    return {};
}

std::size_t targetCount(const FurnishingResult& result)
{
    std::size_t count = result.placed.size();
    for (const Diagnostic& warning : result.warnings)
        if (warning.code == "furniture_not_placed" || warning.code == "furniture_too_tall")
            ++count;
    return count;
}

FurnishingInput withStyle(FurnishingInput input, const std::string& style, double density, uint64_t seed)
{
    input.style = style;
    input.density = density;
    input.seed = seed;
    return input;
}

bool sameBits(double a, double b)
{
    return std::memcmp(&a, &b, sizeof a) == 0;
}

bool samePlacement(const PlacedFurniture& a, const PlacedFurniture& b)
{
    return a.id == b.id && a.item == b.item && sameBits(a.position.x, b.position.x) && sameBits(a.position.y, b.position.y) &&
           sameBits(a.yawDegrees, b.yawDegrees) && sameBits(a.heightM, b.heightM);
}

const FurnitureCatalogData& catalog()
{
    return builtInFurnitureCatalog();
}

// ------------------------------------------------------------------------------ JSON samples
constexpr std::string_view kMiniCatalog = R"({
  "format": "nowave-furniture-catalog", "version": 1,
  "items": [ { "key": "box", "name": "Box", "mode": "free",
               "parts": [ { "shape": "box", "size": [1, 1, 1], "material": "metal" } ] } ] })";
constexpr std::string_view kMiniStyles = R"({
  "format": "nowave-furniture-styles", "version": 1,
  "styles": [ { "key": "s", "entries": [ { "item": "box", "weight": 1, "minPer100M2": 1, "maxPer100M2": 2 } ] } ] })";

bool hasCode(const std::vector<Diagnostic>& diagnostics, std::string_view code, std::string_view path = {})
{
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const Diagnostic& d) {
        return d.code == code && (path.empty() || d.path == path);
    });
}

std::string replaced(std::string_view text, std::string_view from, std::string_view to)
{
    std::string result(text);
    const std::size_t at = result.find(from);
    REQUIRE(at != std::string::npos);
    result.replace(at, from.size(), to);
    return result;
}
} // namespace

// ================================================================================= catalogue
TEST_CASE("Furnishing: the built-in catalogue has the items, styles and materials of plan 3.7", "[generator][furnishing]")
{
    const FurnitureCatalogData& data = catalog();
    REQUIRE(data.items.size() >= 22);
    REQUIRE(data.styles.size() == kStyleKeys.size());

    for (const char* key : { "sofa", "armchair", "coffee_table", "dining_table", "chair", "bookshelf", "wardrobe", "cabinet_low",
                             "bed", "desk", "school_desk", "teacher_desk", "piano_upright", "grand_piano", "mixing_console",
                             "monitor_stand", "equipment_rack", "corner_bass_trap", "audience_row", "stage_riser", "bench",
                             "reception_desk", "car" })
        CHECK(findFurnitureItem(data, key) != nullptr);

    std::vector<std::string> styleKeys;
    for (const FurnitureStyle& style : data.styles)
        styleKeys.push_back(style.key);
    CHECK(styleKeys == std::vector<std::string> { "classroom", "concert", "garage", "living", "lobby", "none", "office", "studio" });
    CHECK(std::is_sorted(styleKeys.begin(), styleKeys.end()));
    CHECK(findFurnitureStyle(data, "none")->entries.empty());
    CHECK(findFurnitureStyle(data, "concert")->rows.has_value());
    CHECK(findFurnitureStyle(data, "classroom")->rows.has_value());
    CHECK(findFurnitureStyle(data, "nope") == nullptr);
    CHECK(findFurnitureItem(data, "nope") == nullptr);

    std::set<std::string> itemKeys;
    bool hasPrism = false;
    for (const FurnitureItem& item : data.items)
    {
        INFO(item.key);
        CHECK(itemKeys.insert(item.key).second);
        REQUIRE_FALSE(item.parts.empty());
        for (const FurniturePart& part : item.parts)
        {
            CHECK(kMaterialIds.count(part.materialId) == 1);
            CHECK(part.size.x > 0.0);
            CHECK(part.size.y > 0.0);
            CHECK(part.size.z > 0.0);
            CHECK(part.offset.y >= 0.0);
            hasPrism = hasPrism || part.shape == FurniturePartShape::Prism;
        }
        CHECK(footprintHalfSize(item).x > 0.0);
        CHECK(footprintHalfSize(item).y > 0.0);
        CHECK(itemHeight(item) > 0.0);
        CHECK(itemHeight(item) <= 2.5);
    }
    CHECK(hasPrism);
    CHECK(std::is_sorted(data.items.begin(), data.items.end(), [](const auto& a, const auto& b) { return a.key < b.key; }));

    for (const FurnitureStyle& style : data.styles)
        for (const FurnitureStyleEntry& entry : style.entries)
        {
            CHECK(findFurnitureItem(data, entry.item) != nullptr);
            CHECK(entry.weight > 0.0);
            CHECK(entry.minPer100M2 <= entry.maxPer100M2);
        }

    // the public key lists agree with the data
    const std::span<const std::string_view> publicStyles = furnitureStyleKeys();
    const std::span<const std::string_view> publicItems = furnitureItemKeys();
    REQUIRE(publicStyles.size() == data.styles.size());
    REQUIRE(publicItems.size() == data.items.size());
    for (std::size_t i = 0; i < publicStyles.size(); ++i)
        CHECK(publicStyles[i] == data.styles[i].key);
    for (std::size_t i = 0; i < publicItems.size(); ++i)
        CHECK(publicItems[i] == data.items[i].key);
}

TEST_CASE("Furnishing: the embedded files parse without any diagnostic", "[generator][furnishing]")
{
    const embedded::EmbeddedFile* catalogFile = embedded::furniture_data::find("catalog.json");
    const embedded::EmbeddedFile* stylesFile = embedded::furniture_data::find("styles.json");
    REQUIRE(catalogFile != nullptr);
    REQUIRE(stylesFile != nullptr);
    const Result<FurnitureCatalogData> parsed = parseFurnitureCatalog(embedded::asText(*catalogFile), embedded::asText(*stylesFile));
    CHECK(parsed.ok());
    CHECK(parsed.diagnostics.empty());
}

TEST_CASE("Furnishing: catalogue parser rejects bad input with a JSON pointer and never throws", "[generator][furnishing]")
{
    const Result<FurnitureCatalogData> good = parseFurnitureCatalog(kMiniCatalog, kMiniStyles);
    REQUIRE(good.ok());
    REQUIRE(good.value->items.size() == 1);
    CHECK(good.value->items.front().parts.front().materialId == "metal");
    CHECK(good.value->items.front().mode == FurniturePlacementMode::Free);

    SECTION("not JSON")
    {
        CHECK_FALSE(parseFurnitureCatalog("{ nope", kMiniStyles).ok());
        CHECK_FALSE(parseFurnitureCatalog(kMiniCatalog, "").ok());
    }
    SECTION("duplicate key (JsonGuard)")
    {
        const Result<FurnitureCatalogData> r = parseFurnitureCatalog(replaced(kMiniCatalog, "\"version\": 1,", "\"version\": 1, \"version\": 1,"), kMiniStyles);
        CHECK_FALSE(r.ok());
        CHECK(hasCode(r.diagnostics, "duplicate_key"));
    }
    SECTION("wrong format and version")
    {
        const Result<FurnitureCatalogData> r = parseFurnitureCatalog(replaced(kMiniCatalog, "nowave-furniture-catalog", "nowave-scene"), kMiniStyles);
        CHECK(hasCode(r.diagnostics, "wrong_format", "/format"));
        const Result<FurnitureCatalogData> v = parseFurnitureCatalog(kMiniCatalog, replaced(kMiniStyles, "\"version\": 1", "\"version\": 2"));
        CHECK(hasCode(v.diagnostics, "unsupported_version", "/version"));
    }
    SECTION("unknown mode, shape, empty parts, bad size")
    {
        CHECK(hasCode(parseFurnitureCatalog(replaced(kMiniCatalog, "\"free\"", "\"floating\""), kMiniStyles).diagnostics, "unknown_value", "/items/0/mode"));
        CHECK(hasCode(parseFurnitureCatalog(replaced(kMiniCatalog, "\"box\", \"size\"", "\"sphere\", \"size\""), kMiniStyles).diagnostics, "unknown_value", "/items/0/parts/0/shape"));
        CHECK(hasCode(parseFurnitureCatalog(replaced(kMiniCatalog, "[ { \"shape\": \"box\", \"size\": [1, 1, 1], \"material\": \"metal\" } ]", "[]"), kMiniStyles).diagnostics, "too_few", "/items/0/parts"));
        CHECK(hasCode(parseFurnitureCatalog(replaced(kMiniCatalog, "[1, 1, 1]", "[1, 0, 1]"), kMiniStyles).diagnostics, "out_of_range", "/items/0/parts/0/size"));
        CHECK(hasCode(parseFurnitureCatalog(replaced(kMiniCatalog, "[1, 1, 1]", "[1, 1]"), kMiniStyles).diagnostics, "wrong_count", "/items/0/parts/0/size"));
        CHECK(hasCode(parseFurnitureCatalog(replaced(kMiniCatalog, "\"metal\"", "\"Metal Plate\""), kMiniStyles).diagnostics, "invalid_id", "/items/0/parts/0/material"));
    }
    SECTION("a style naming an unknown item, min above max, duplicate keys")
    {
        CHECK(hasCode(parseFurnitureCatalog(kMiniCatalog, replaced(kMiniStyles, "\"item\": \"box\"", "\"item\": \"ghost\"")).diagnostics, "unknown_value", "/styles/0/entries/0/item"));
        CHECK(hasCode(parseFurnitureCatalog(kMiniCatalog, replaced(kMiniStyles, "\"minPer100M2\": 1", "\"minPer100M2\": 5")).diagnostics, "out_of_range"));
        CHECK(hasCode(parseFurnitureCatalog(kMiniCatalog, replaced(kMiniStyles, "\"styles\": [ ", "\"styles\": [ { \"key\": \"s\", \"entries\": [] }, ")).diagnostics, "duplicate_id"));
    }
    SECTION("unknown keys are only a warning")
    {
        const Result<FurnitureCatalogData> r = parseFurnitureCatalog(replaced(kMiniCatalog, "\"name\": \"Box\",", "\"name\": \"Box\", \"colour\": 1,"), kMiniStyles);
        CHECK(r.ok());
        CHECK(hasCode(r.diagnostics, "unknown_key"));
    }
}

// ================================================================================= collision
TEST_CASE("Furnishing: Collision2D rectangles, polygon and zones", "[generator][furnishing]")
{
    const OrientedRect a { { 0, 0 }, { 1, 0.5 }, 0.0 };

    SECTION("separating axis test")
    {
        CHECK(rectsOverlap(a, { { 1.5, 0 }, { 1, 0.5 }, 0.0 }, 0.0));        // overlapping
        CHECK_FALSE(rectsOverlap(a, { { 2.5, 0 }, { 1, 0.5 }, 0.0 }, 0.0));  // 0.5 m gap
        CHECK_FALSE(rectsOverlap(a, { { 2.0, 0 }, { 1, 0.5 }, 0.0 }, 0.0));  // touching
        CHECK(rectsOverlap(a, { { 2.5, 0 }, { 1, 0.5 }, 0.0 }, 0.6));        // gap smaller than the minimum
        CHECK_FALSE(rectsOverlap(a, { { 2.5, 0 }, { 1, 0.5 }, 0.0 }, 0.5));  // gap equals the minimum
        // a rotated square whose bounding box overlaps a but which does not touch it (needs the rotated axes)
        const OrientedRect diamond { { 1.6, 1.25 }, { 0.5, 0.5 }, kPi / 4.0 };
        CHECK_FALSE(rectsOverlap(a, diamond, 0.0));
        CHECK(rectsOverlap(a, { { 1.3, 0.9 }, { 0.5, 0.5 }, kPi / 4.0 }, 0.0));
        // symmetric
        CHECK(rectsOverlap({ { 1.3, 0.9 }, { 0.5, 0.5 }, kPi / 4.0 }, a, 0.0));
    }
    SECTION("axes follow the yaw convention")
    {
        const OrientedRect r { { 0, 0 }, { 1, 1 }, kPi / 2.0 };
        CHECK(rectAxisX(r).x == Catch::Approx(0.0).margin(1e-12));
        CHECK(rectAxisX(r).y == Catch::Approx(-1.0));
        CHECK(rectAxisZ(r).x == Catch::Approx(1.0));
        const OrientedRect from = rectFromAxis({ 1, 2 }, { 1, 1 }, { 0, 1 });
        CHECK(rectAxisX(from).x == Catch::Approx(0.0).margin(1e-12));
        CHECK(rectAxisX(from).y == Catch::Approx(1.0));
    }
    SECTION("polygon containment with inset")
    {
        const Polygon2 room = rectangle(4.0, 3.0); // x in [-2, 2], z in [-1.5, 1.5]
        CHECK(rectInsidePolygon({ { 0, 0 }, { 1, 0.5 }, 0.3 }, room, 0.0));
        CHECK(rectInsidePolygon({ { 0, 0 }, { 1.98, 1.0 }, 0.0 }, room, 0.0));
        CHECK_FALSE(rectInsidePolygon({ { 0, 0 }, { 1.98, 1.0 }, 0.0 }, room, 0.03)); // inset 3 cm
        CHECK_FALSE(rectInsidePolygon({ { 1.5, 0 }, { 1, 0.5 }, 0.0 }, room, 0.0));
        CHECK_FALSE(rectInsidePolygon({ { 0, 0 }, { 1.2, 1.2 }, kPi / 4.0 }, room, 0.0)); // rotated corners poke out
        // clockwise input gives the same answer
        Polygon2 clockwise = room;
        std::reverse(clockwise.vertices.begin(), clockwise.vertices.end());
        CHECK(rectInsidePolygon({ { 0, 0 }, { 1, 0.5 }, 0.3 }, clockwise, 0.0));
        CHECK_FALSE(rectInsidePolygon({ { 1.5, 0 }, { 1, 0.5 }, 0.0 }, clockwise, 0.0));
        CHECK_FALSE(rectInsidePolygon({ { 0, 0 }, { 1, 1 }, 0.0 }, Polygon2 {}, 0.0));
    }
    SECTION("keep-clear zones")
    {
        KeepClearZone box;
        box.shape = KeepClearZone::Shape::Rect;
        box.center = { 1.4f, 0.0f };
        box.halfSize = { 0.5f, 0.5f };
        CHECK(rectIntersectsZone(a, box));
        box.center = { 3.0f, 0.0f };
        CHECK_FALSE(rectIntersectsZone(a, box));
        KeepClearZone circle;
        circle.shape = KeepClearZone::Shape::Circle;
        circle.center = { 1.5f, 0.0f };
        circle.radius = 0.6f;
        CHECK(rectIntersectsZone(a, circle));   // 0.5 away from the edge, radius 0.6
        circle.radius = 0.4f;
        CHECK_FALSE(rectIntersectsZone(a, circle));
        circle.center = { 0.0f, 0.0f };
        circle.radius = 0.1f;
        CHECK(rectIntersectsZone(a, circle));   // centre inside the rectangle
        circle.radius = 0.0f;
        CHECK_FALSE(rectIntersectsZone(a, circle));
    }
    SECTION("edge normals point into the room")
    {
        const Polygon2 room = rectangle(4.0, 3.0);
        for (std::size_t i = 0; i < 4; ++i)
        {
            const glm::dvec2 n = polygonEdgeInwardNormal(room, i);
            const glm::dvec2 mid = 0.5 * (room.vertices[i] + room.vertices[(i + 1) % 4]);
            CHECK(glm::length(n) == Catch::Approx(1.0));
            CHECK(glm::dot(glm::dvec2 { 0, 0 } - mid, n) > 0.0);
        }
        CHECK(polygonArea(room) == Catch::Approx(12.0));
        CHECK(polygonEdgeInwardNormal(room, 9) == glm::dvec2(0.0, 0.0));
    }
}

// ================================================================================= placement
TEST_CASE("Furnishing: 100 seeds x 8 styles x 3 rooms keep every condition of plan 3.7", "[generator][furnishing]")
{
    const std::vector<Room> rooms = standardRooms();
    std::size_t placedTotal = 0;
    std::map<std::string, std::size_t> perStyle;
    for (const Room& room : rooms)
        for (const std::string& style : kStyleKeys)
            for (uint64_t seed = 1; seed <= 100; ++seed)
            {
                const FurnishingResult result = furnish(withStyle(room.input, style, 1.0, seed), catalog());
                const std::string violation = checkResult(room.input, result, catalog());
                INFO(room.name << " style " << style << " seed " << seed);
                REQUIRE(violation.empty());
                placedTotal += result.placed.size();
                perStyle[style] += result.placed.size();
            }
    CHECK(placedTotal > 20000); // the checks above are not vacuous
    for (const std::string& style : kStyleKeys)
    {
        INFO(style);
        CHECK((style == "none") == (perStyle[style] == 0));
    }
}

TEST_CASE("Furnishing: density 0, style none, unknown style and bad densities", "[generator][furnishing]")
{
    const FurnishingInput room = standardRooms()[1].input;
    for (const std::string& style : kStyleKeys)
        CHECK(furnish(withStyle(room, style, 0.0, 5), catalog()).placed.empty());
    CHECK(furnish(withStyle(room, "none", 1.0, 5), catalog()).placed.empty());
    CHECK(furnish(withStyle(room, "none", 1.0, 5), catalog()).warnings.empty());
    CHECK(furnish(withStyle(room, "studio", std::nan(""), 5), catalog()).placed.empty());

    const FurnishingResult unknown = furnish(withStyle(room, "castle", 1.0, 5), catalog());
    CHECK(unknown.placed.empty());
    CHECK(hasCode(unknown.warnings, "unknown_style"));

    // densities outside 0..1 are clamped
    CHECK(furnish(withStyle(room, "living", 7.0, 5), catalog()).placed.size() == furnish(withStyle(room, "living", 1.0, 5), catalog()).placed.size());
    CHECK(furnish(withStyle(room, "living", -3.0, 5), catalog()).placed.empty());

    // no floor plan: nothing, no crash
    FurnishingInput empty;
    empty.style = "living";
    CHECK(furnish(empty, catalog()).placed.empty());
}

TEST_CASE("Furnishing: a lower density gives a prefix of the furniture of a higher density", "[generator][furnishing]")
{
    const std::vector<Room> rooms = standardRooms();
    std::size_t compared = 0;
    for (const Room& room : rooms)
        for (const std::string& style : kStyleKeys)
            for (uint64_t seed = 1; seed <= 20; ++seed)
            {
                const FurnishingResult low = furnish(withStyle(room.input, style, 0.3, seed), catalog());
                const FurnishingResult high = furnish(withStyle(room.input, style, 0.7, seed), catalog());
                const FurnishingResult full = furnish(withStyle(room.input, style, 1.0, seed), catalog());
                INFO(room.name << " " << style << " seed " << seed);
                REQUIRE(low.placed.size() <= high.placed.size());
                REQUIRE(high.placed.size() <= full.placed.size());
                std::set<std::string> highIds;
                for (const PlacedFurniture& f : high.placed)
                    highIds.insert(f.id);
                for (std::size_t i = 0; i < low.placed.size(); ++i)
                {
                    CHECK(highIds.count(low.placed[i].id) == 1);
                    CHECK(samePlacement(low.placed[i], high.placed[i])); // same transforms: a true prefix
                }
                for (std::size_t i = 0; i < high.placed.size(); ++i)
                    CHECK(samePlacement(high.placed[i], full.placed[i]));
                compared += low.placed.size();
            }
    CHECK(compared > 1000);
}

TEST_CASE("Furnishing: equal input gives bit-identical ids and transforms; seeds differ", "[generator][furnishing]")
{
    const std::vector<Room> rooms = standardRooms();
    for (const Room& room : rooms)
        for (const std::string& style : kStyleKeys)
        {
            const FurnishingInput input = withStyle(room.input, style, 0.8, 42);
            const FurnishingResult a = furnish(input, catalog());
            const FurnishingResult b = furnish(input, catalog());
            REQUIRE(a.placed.size() == b.placed.size());
            for (std::size_t i = 0; i < a.placed.size(); ++i)
                CHECK(samePlacement(a.placed[i], b.placed[i]));
            CHECK(a.warnings.size() == b.warnings.size());
        }

    const FurnishingInput living = withStyle(rooms[1].input, "living", 1.0, 1);
    const FurnishingResult one = furnish(living, catalog());
    bool anyDifferent = false;
    for (uint64_t seed = 2; seed <= 6 && !anyDifferent; ++seed)
    {
        const FurnishingResult other = furnish(withStyle(rooms[1].input, "living", 1.0, seed), catalog());
        anyDifferent = other.placed.size() != one.placed.size() ||
                       !std::equal(one.placed.begin(), one.placed.end(), other.placed.begin(), samePlacement);
    }
    CHECK(anyDifferent);
}

TEST_CASE("Furnishing: wall pieces stand at a wall, rows face the front wall", "[generator][furnishing]")
{
    const FurnishingInput room = standardRooms()[1].input; // 8 x 6, no rotation: walls are axis aligned
    std::size_t wallPieces = 0, rowPieces = 0;
    for (uint64_t seed = 1; seed <= 30; ++seed)
    {
        for (const PlacedFurniture& f : furnish(withStyle(room, "office", 1.0, seed), catalog()).placed)
        {
            if (findFurnitureItem(catalog(), f.item)->mode != FurniturePlacementMode::Wall)
                continue;
            ++wallPieces;
            // distance of the footprint to the nearest wall: the gap of 3 cm
            double gap = 1e300;
            for (const P2& c : cornersOf(f))
                gap = std::min(gap, distanceToPolygonEdge(c, room.floorPlan.vertices));
            CHECK(gap == Catch::Approx(0.03).margin(1e-9));
        }
        // the front wall of "classroom" and "concert" is wall 0 (z = -3 in this room, inward +z)
        for (const char* style : { "classroom", "concert" })
            for (const PlacedFurniture& f : furnish(withStyle(room, style, 1.0, seed), catalog()).placed)
            {
                const FurnitureItem* item = findFurnitureItem(catalog(), f.item);
                const double yaw = f.yawDegrees * kPi / 180.0;
                const P2 front { -std::sin(yaw), -std::cos(yaw) };
                if (item->mode == FurniturePlacementMode::Rows)
                {
                    ++rowPieces;
                    CHECK(front.y == Catch::Approx(-1.0).margin(1e-9)); // faces -z, towards the wall at z = -3
                    CHECK(f.position.y > -3.0 + 2.4);                   // behind the free zone in front of the first row
                }
                else if (item->mode == FurniturePlacementMode::Wall)
                    CHECK(f.position.y < -3.0 + 2.0); // wall pieces of these styles stand at the front wall
            }
    }
    CHECK(wallPieces > 100);
    CHECK(rowPieces > 100);
}

TEST_CASE("Furnishing: placement rate at density 1 in standard rooms is at least 80 percent", "[generator][furnishing]")
{
    const std::vector<Room> rooms = standardRooms();
    std::size_t placedAll = 0, targetAll = 0;
    for (const std::string& style : kStyleKeys)
    {
        std::size_t placed = 0, target = 0;
        std::map<std::string, std::size_t> failedItems;
        std::size_t largePlaced = 0, largeTarget = 0; // rooms of 40 m^2 and more
        for (std::size_t roomIndex = 0; roomIndex < rooms.size(); ++roomIndex)
        {
            const Room& room = rooms[roomIndex];
            std::size_t roomPlaced = 0, roomTarget = 0;
            for (uint64_t seed = 1; seed <= 20; ++seed)
            {
                const FurnishingResult result = furnish(withStyle(room.input, style, 1.0, seed), catalog());
                roomPlaced += result.placed.size();
                roomTarget += targetCount(result);
                for (const Diagnostic& warning : result.warnings)
                    ++failedItems[warning.message.substr(warning.message.find('"') + 1, warning.message.rfind('"') - warning.message.find('"') - 1)];
            }
            std::printf("  %-10s %-14s %4zu / %4zu = %5.1f %%\n", style.c_str(), room.name, roomPlaced, roomTarget,
                        roomTarget == 0 ? 100.0 : 100.0 * static_cast<double>(roomPlaced) / static_cast<double>(roomTarget));
            placed += roomPlaced;
            target += roomTarget;
            if (roomIndex >= 1)
            {
                largePlaced += roomPlaced;
                largeTarget += roomTarget;
            }
        }
        // A hall style in a 20 m^2 room is outside its purpose (no row fits); the larger rooms must reach 80 %.
        INFO(style);
        CHECK(100.0 * static_cast<double>(largePlaced) >= 80.0 * static_cast<double>(largeTarget));
        std::printf("placement rate %-10s %5zu / %5zu = %5.1f %%   failed:", style.c_str(), placed, target,
                    target == 0 ? 100.0 : 100.0 * static_cast<double>(placed) / static_cast<double>(target));
        for (const auto& [item, count] : failedItems)
            std::printf(" %s=%zu", item.c_str(), count);
        std::printf("\n");
        placedAll += placed;
        targetAll += target;
    }
    const double rate = 100.0 * static_cast<double>(placedAll) / static_cast<double>(targetAll);
    std::printf("placement rate overall      %5zu / %5zu = %5.1f %% (required: 80 %%)\n", placedAll, targetAll, rate);
    CHECK(rate >= 80.0);
}

TEST_CASE("Furnishing: pieces taller than the room are skipped with a warning", "[generator][furnishing]")
{
    FurnishingInput room = standardRooms()[1].input;
    room.heightM = 1.9; // the wardrobe (2.1 m), bookshelf (2.0 m) and bass trap (2.0 m) do not fit
    const FurnishingResult result = furnish(withStyle(room, "living", 1.0, 3), catalog());
    CHECK(hasCode(result.warnings, "furniture_too_tall"));
    for (const PlacedFurniture& f : result.placed)
        CHECK(f.heightM <= 1.9 - 0.1 + 1e-9);
}

TEST_CASE("Furnishing: pieces without a place give a warning", "[generator][furnishing]")
{
    FurnishingInput tiny = withStyle(standardRooms()[0].input, "garage", 1.0, 1);
    tiny.floorPlan = rectangle(2.0, 2.0); // no car fits
    tiny.walls = wallsOf(tiny.floorPlan);
    tiny.openings.clear();
    tiny.keepClear.clear();
    const FurnishingResult result = furnish(tiny, catalog());
    CHECK(hasCode(result.warnings, "furniture_not_placed"));
    for (const PlacedFurniture& f : result.placed)
        CHECK(f.item != "car");
}

// ================================================================================= overrides
TEST_CASE("Furnishing: manual overrides move, remove and add furniture", "[generator][furnishing]")
{
    const FurnishingInput input = withStyle(standardRooms()[1].input, "living", 1.0, 9);
    const FurnishingResult generated = furnish(input, catalog());
    REQUIRE(generated.placed.size() >= 4);
    const std::string movedId = generated.placed[0].id, removedId = generated.placed[1].id, keptId = generated.placed[2].id;

    FurnitureOverride move;
    move.id = movedId;
    move.transform = FurnitureTransform { { 1.25f, 0.0f, -0.75f }, 135.0f };
    FurnitureOverride remove;
    remove.id = removedId;
    remove.removed = true;
    FurnitureOverride unknown;
    unknown.id = "ghost-7";
    unknown.removed = true;
    AddedFurniture added;
    added.id = "my-lamp";
    added.item = "chair";
    added.transform = FurnitureTransform { { -1.0f, 0.0f, 1.0f }, 30.0f };

    const FurnitureOverrideResult result = applyFurnitureOverrides(generated, std::array { move, remove, unknown },
                                                                   std::array { added }, input.floorPlan, catalog());

    const auto find = [&](const std::string& id) {
        return std::find_if(result.furniture.begin(), result.furniture.end(), [&](const FurnitureInstance& f) { return f.id == id; });
    };
    REQUIRE(find(movedId) != result.furniture.end());
    CHECK(find(movedId)->position.x == Catch::Approx(1.25));
    CHECK(find(movedId)->position.z == Catch::Approx(-0.75));
    CHECK(find(movedId)->position.y == 0.0);
    CHECK(find(movedId)->yawDegrees == Catch::Approx(135.0));
    CHECK_FALSE(find(movedId)->manual);
    CHECK(find(removedId) == result.furniture.end());
    REQUIRE(find(keptId) != result.furniture.end());
    CHECK(find(keptId)->position.x == generated.placed[2].position.x); // untouched
    REQUIRE(find("my-lamp") != result.furniture.end());
    CHECK(find("my-lamp")->manual);
    CHECK(find("my-lamp")->item == "chair");
    CHECK(find("my-lamp")->yawDegrees == Catch::Approx(30.0));
    CHECK(result.furniture.size() == generated.placed.size() - 1 + 1);
    CHECK(result.furniture.back().id == "my-lamp"); // added pieces come last

    REQUIRE(result.warnings.size() == 1);
    CHECK(result.warnings.front().code == "unknown_furniture_id");
    CHECK(result.warnings.front().path == "/furniture/overrides/2/id");
    CHECK(result.warnings.front().severity == Diagnostic::Severity::Warning);
}

TEST_CASE("Furnishing: overrides warn about bad added pieces and positions outside the room", "[generator][furnishing]")
{
    const FurnishingInput input = withStyle(standardRooms()[1].input, "living", 1.0, 9);
    const FurnishingResult generated = furnish(input, catalog());
    REQUIRE_FALSE(generated.placed.empty());

    FurnitureOverride out;
    out.id = generated.placed[0].id;
    out.transform = FurnitureTransform { { 40.0f, 0.0f, 0.0f }, 0.0f };
    FurnitureOverride below;
    below.id = generated.placed[1].id;
    below.transform = FurnitureTransform { { 0.0f, -2.0f, 0.0f }, 0.0f };

    AddedFurniture unknownItem{ "x-1", "spaceship", {} };
    AddedFurniture duplicate{ generated.placed[2].id, "chair", {} };
    AddedFurniture empty{ "", "chair", {} };
    AddedFurniture good{ "ok-1", "chair", FurnitureTransform { { 0.0f, 0.0f, 0.0f }, 0.0f } };
    AddedFurniture outside{ "ok-2", "chair", FurnitureTransform { { 50.0f, 0.0f, 0.0f }, 0.0f } };

    const FurnitureOverrideResult result = applyFurnitureOverrides(
        generated, std::array { out, below }, std::array { unknownItem, duplicate, empty, good, outside }, input.floorPlan, catalog());

    CHECK(hasCode(result.warnings, "furniture_outside_room", "/furniture/overrides/0"));
    CHECK(hasCode(result.warnings, "negative_height", "/furniture/overrides/1/position"));
    CHECK(hasCode(result.warnings, "unknown_furniture_item", "/furniture/added/0/item"));
    CHECK(hasCode(result.warnings, "duplicate_furniture_id", "/furniture/added/1/id"));
    CHECK(hasCode(result.warnings, "invalid_furniture_id", "/furniture/added/2/id"));
    CHECK(hasCode(result.warnings, "furniture_outside_room", "/furniture/added/4"));
    CHECK(result.warnings.size() == 6);
    const auto has = [&](const std::string& id) {
        return std::any_of(result.furniture.begin(), result.furniture.end(), [&](const FurnitureInstance& f) { return f.id == id; });
    };
    CHECK(has("ok-1"));
    CHECK(has("ok-2")); // outside the room: kept (the user's choice), with a warning
    CHECK_FALSE(has("x-1"));
    CHECK(result.furniture.size() == generated.placed.size() + 2);
    for (const FurnitureInstance& f : result.furniture)
        CHECK(f.position.y >= 0.0);
}

// ================================================================================= geometry
namespace
{
/** Signed volume by the divergence theorem (origin on the floor plane: the open floor face adds 0). */
double signedVolume(const std::vector<Vertex>& vertices, const std::vector<Triangle>& triangles)
{
    double volume = 0.0;
    for (const Triangle& t : triangles)
    {
        const glm::dvec3 a(vertices[t.i0].position), b(vertices[t.i1].position), c(vertices[t.i2].position);
        volume += glm::dot(a, glm::cross(b, c)) / 6.0;
    }
    return volume;
}

FurnitureItem singleBox(FurniturePartShape shape, double offsetY)
{
    FurnitureItem item;
    item.key = "probe";
    FurniturePart part;
    part.shape = shape;
    part.size = { 0.6, 0.8, 0.4 };
    part.offset = { 0.1, offsetY, -0.2 };
    part.materialId = "metal";
    item.parts.push_back(part);
    return item;
}
} // namespace

TEST_CASE("Furnishing: furniture geometry has the right triangle counts and stands on y = 0", "[generator][furnishing]")
{
    std::vector<Vertex> vertices;
    std::vector<Triangle> triangles;
    const std::array<uint32_t, 1> slot { 7 };

    const FurnitureItem onFloor = singleBox(FurniturePartShape::Box, 0.0);
    CHECK(appendFurnitureGeometry(onFloor, { 1, 0, 2 }, 0.0, slot, vertices, triangles) == 10);
    CHECK(triangles.size() == 10);
    const FurnitureItem raised = singleBox(FurniturePartShape::Box, 0.5);
    CHECK(appendFurnitureGeometry(raised, { 1, 0, 2 }, 0.0, slot, vertices, triangles) == 12);
    CHECK(triangles.size() == 22);
    CHECK(appendFurnitureGeometry(singleBox(FurniturePartShape::Prism, 0.0), { 0, 0, 0 }, 0.0, slot, vertices, triangles) == 7);
    CHECK(appendFurnitureGeometry(singleBox(FurniturePartShape::Prism, 0.5), { 0, 0, 0 }, 0.0, slot, vertices, triangles) == 8);
    CHECK(triangles.size() == 37);
    // a piece placed above the floor keeps its bottom face
    CHECK(appendFurnitureGeometry(onFloor, { 0, 0.4, 0 }, 0.0, slot, vertices, triangles) == 12);

    // wrong slot count: nothing is appended
    const std::size_t before = triangles.size();
    CHECK(appendFurnitureGeometry(onFloor, { 0, 0, 0 }, 0.0, std::span<const uint32_t> {}, vertices, triangles) == 0);
    CHECK(triangles.size() == before);

    // materials and indices
    for (const Triangle& t : triangles)
    {
        CHECK(t.materialId == 7);
        CHECK(t.i0 < vertices.size());
        CHECK(t.i1 < vertices.size());
        CHECK(t.i2 < vertices.size());
    }
}

TEST_CASE("Furnishing: furniture geometry of the whole catalogue is closed, outward and on the floor", "[generator][furnishing]")
{
    for (const FurnitureItem& item : catalog().items)
        for (const double yaw : { 0.0, 37.0, 90.0, 200.0 })
        {
            INFO(item.key << " yaw " << yaw);
            std::vector<Vertex> vertices;
            std::vector<Triangle> triangles;
            std::vector<uint32_t> slots(item.parts.size());
            for (std::size_t i = 0; i < slots.size(); ++i)
                slots[i] = static_cast<uint32_t>(i);
            const uint32_t count = appendFurnitureGeometry(item, { 2.0, 0.0, -1.5 }, yaw, slots, vertices, triangles);
            REQUIRE(count == triangles.size());

            double expectedVolume = 0.0;
            uint32_t expectedTriangles = 0;
            for (const FurniturePart& part : item.parts)
            {
                const bool onFloor = part.offset.y <= 1e-9;
                const double box = part.size.x * part.size.y * part.size.z;
                expectedVolume += part.shape == FurniturePartShape::Prism ? 0.5 * box : box;
                expectedTriangles += part.shape == FurniturePartShape::Prism ? (onFloor ? 7 : 8) : (onFloor ? 10 : 12);
            }
            CHECK(count == expectedTriangles);
            CHECK(signedVolume(vertices, triangles) == Catch::Approx(expectedVolume).epsilon(1e-4));

            float minY = 1e9f, maxY = -1e9f;
            for (const Vertex& v : vertices)
            {
                minY = std::min(minY, v.position.y);
                maxY = std::max(maxY, v.position.y);
                CHECK(glm::length(v.normal) == Catch::Approx(1.0f).margin(1e-5));
            }
            CHECK(minY == 0.0f);
            CHECK(maxY == Catch::Approx(static_cast<float>(itemHeight(item))));
            for (const Triangle& t : triangles)
            {
                const glm::vec3 n = glm::cross(vertices[t.i1].position - vertices[t.i0].position,
                                               vertices[t.i2].position - vertices[t.i0].position);
                CHECK(glm::dot(glm::normalize(n), vertices[t.i0].normal) > 0.999f);
            }
        }
}

TEST_CASE("Furnishing: furniture geometry follows position and yaw", "[generator][furnishing]")
{
    FurnitureItem item;
    item.key = "slab";
    FurniturePart part;
    part.size = { 2.0, 1.0, 1.0 }; // width 2 along local x, depth 1 along local z
    part.materialId = "metal";
    item.parts.push_back(part);
    const std::array<uint32_t, 1> slot { 0 };

    const auto extent = [&](double yaw) {
        std::vector<Vertex> vertices;
        std::vector<Triangle> triangles;
        appendFurnitureGeometry(item, { 3.0, 0.0, -2.0 }, yaw, slot, vertices, triangles);
        glm::vec3 lo(1e9f), hi(-1e9f);
        for (const Vertex& v : vertices)
        {
            lo = glm::min(lo, v.position);
            hi = glm::max(hi, v.position);
        }
        return std::pair { lo, hi };
    };
    const auto [lo0, hi0] = extent(0.0);
    CHECK(lo0.x == Catch::Approx(2.0f));
    CHECK(hi0.x == Catch::Approx(4.0f));
    CHECK(lo0.z == Catch::Approx(-2.5f));
    CHECK(hi0.z == Catch::Approx(-1.5f));
    const auto [lo90, hi90] = extent(90.0);
    CHECK(lo90.x == Catch::Approx(2.5f));
    CHECK(hi90.x == Catch::Approx(3.5f));
    CHECK(lo90.z == Catch::Approx(-3.0f));
    CHECK(hi90.z == Catch::Approx(-1.0f));

    // the yaw of the geometry matches the footprint of the placement (same rotation convention)
    const std::vector<P2> footprint = cornersOf({ 3.0, -2.0 }, { 1.0, 0.5 }, 30.0);
    std::vector<Vertex> vertices;
    std::vector<Triangle> triangles;
    appendFurnitureGeometry(item, { 3.0, 0.0, -2.0 }, 30.0, slot, vertices, triangles);
    for (const Vertex& v : vertices)
        if (v.position.y == 0.0f)
        {
            const P2 p { v.position.x, v.position.z };
            double best = 1e300;
            for (const P2& c : footprint)
                best = std::min(best, glm::length(p - c));
            CHECK(best < 1e-5);
        }
}
