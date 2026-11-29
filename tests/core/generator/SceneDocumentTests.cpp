// [generator][scene] (phase-2 P2-07, plan 3.8): scene format JSON v1 and buildScene.
// - Canonical round trip, the example of plan 3.8, validation with JSON pointers (a table of
//   mutations of a valid document), embedded materials (written for portability, E6 on reading and
//   building), overrides (unknown id warns), determinism per seed, golden material-assignment
//   hashes of three reference scenes (platform comparison in the CI, A3), furnishing off, ranges of
//   the furniture triangles, mesh validity and the error paths of the builder.
// - P2-11 (R3-H1, R3-H2): a 4 MiB file of small objects is decided in linear time; every mix the
//   writer writes reads again byte for byte (percent sum and bands at the writer's resolution).
#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneJson.h>
#include <nowave/material/MaterialJson.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace nowave;

namespace
{
// ------------------------------------------------------------------------------ helpers
constexpr uint64_t kFnvBasis = 0xcbf29ce484222325ull;
constexpr uint64_t kFnvPrime = 0x00000100000001b3ull;

uint64_t fnv(const void* data, std::size_t size, uint64_t hash)
{
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i)
    {
        hash ^= bytes[i];
        hash *= kFnvPrime;
    }
    return hash;
}

template <class T>
uint64_t fnvValue(const T& value, uint64_t hash)
{
    return fnv(&value, sizeof(T), hash);
}

/** Bit hash of the whole mesh (same platform and library: equal). */
uint64_t hashMesh(const RoomMesh& mesh)
{
    uint64_t hash = kFnvBasis;
    for (const Vertex& v : mesh.vertices)
    {
        hash = fnv(&v.position, sizeof(v.position), hash);
        hash = fnv(&v.normal, sizeof(v.normal), hash);
    }
    for (const Triangle& t : mesh.triangles)
    {
        hash = fnvValue(t.i0, hash);
        hash = fnvValue(t.i1, hash);
        hash = fnvValue(t.i2, hash);
        hash = fnvValue(t.materialId, hash);
    }
    for (const AcousticMaterial& m : mesh.materials)
    {
        hash = fnv(m.id.data(), m.id.size(), hash);
        hash = fnv(m.absorption.data(), sizeof(float) * m.absorption.size(), hash);
        hash = fnvValue(m.scattering, hash);
    }
    return hash;
}

/** Hash of the material assignment only: triangle count and the material id of every triangle in
 *  order. It rests on integer cell decisions, so it must be the same on every platform (A3). */
uint64_t hashAssignment(const RoomMesh& mesh)
{
    uint64_t hash = fnvValue(static_cast<uint64_t>(mesh.triangles.size()), kFnvBasis);
    for (const Triangle& t : mesh.triangles)
    {
        const std::string& id = mesh.materials[t.materialId].id;
        hash = fnv(id.data(), id.size(), hash);
        hash = fnvValue(static_cast<unsigned char>(0), hash);
    }
    return hash;
}

PlacementSpec rule(PlacementRule r)
{
    PlacementSpec spec;
    spec.rule = r;
    return spec;
}

MaterialShare fillShare(const char* id)
{
    MaterialShare share;
    share.materialId = id;
    share.fill = true;
    return share;
}

MaterialShare share(const char* id, float percent, const PlacementSpec& placement)
{
    MaterialShare result;
    result.materialId = id;
    result.percent = percent;
    result.placement = placement;
    return result;
}

KeepClearZone rectZone(float cx, float cz, float hx, float hz)
{
    KeepClearZone zone;
    zone.shape = KeepClearZone::Shape::Rect;
    zone.center = { cx, cz };
    zone.halfSize = { hx, hz };
    return zone;
}

/** A pentagon with several rules, a furnished style, an override and an added piece. */
SceneDocument referenceScene()
{
    SceneDocument scene;
    scene.name = "Reference";
    scene.description = "pentagon, panels, bands, central carpet, ceiling grid, living furniture";
    scene.room.width = 7.0f;
    scene.room.length = 6.0f;
    scene.room.height = 3.0f;
    scene.room.floorPlan.walls = 5;
    scene.room.floorPlan.rotationDegrees = 12.0f;
    scene.room.patchSizeM = 0.5f;
    scene.room.seed = 3;
    PlacementSpec panels = rule(PlacementRule::Panels);
    panels.panelWidthM = 1.0f;
    panels.panelHeightM = 1.0f;
    panels.heightFromM = 1.0f;
    panels.spacingM = 0.5f;
    PlacementSpec band = rule(PlacementRule::Band);
    band.heightFromM = 0.0f;
    band.heightToM = 0.5f;
    scene.room.walls = { share("mineral_wool", 10.0f, panels), share("wood_panel", 12.0f, band), fillShare("plaster") };
    scene.room.floor = { share("carpet_thick", 20.0f, rule(PlacementRule::Central)), fillShare("parquet") };
    PlacementSpec grid = rule(PlacementRule::Grid);
    scene.room.ceiling = { share("ceiling_tile", 50.0f, grid), fillShare("plasterboard") };
    scene.furnishing.enabled = true;
    scene.furnishing.style = "living";
    scene.furnishing.density = 0.6f;
    scene.furnishing.seed = 5;
    scene.furnishing.keepClear = { rectZone(0.0f, 0.0f, 1.0f, 0.5f) };
    return scene;
}

Result<BuiltScene> buildOrFail(const SceneDocument& scene, const MaterialLibrary& library = MaterialLibrary::builtIn())
{
    Result<BuiltScene> built = buildScene(scene, library);
    INFO("scene " << scene.name);
    for (const Diagnostic& d : built.diagnostics)
        INFO(d.code << " " << d.path << ": " << d.message);
    REQUIRE(built.ok());
    return built;
}

bool hasDiagnostic(const std::vector<Diagnostic>& diagnostics, std::string_view code, std::string_view path,
                   Diagnostic::Severity severity = Diagnostic::Severity::Error)
{
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const Diagnostic& d) {
        return d.severity == severity && d.code == code && d.path == path;
    });
}

std::string describe(const std::vector<Diagnostic>& diagnostics)
{
    std::string text;
    for (const Diagnostic& d : diagnostics)
        text += d.code + " " + d.path + "; ";
    return text.empty() ? "(none)" : text;
}

// The example of plan 3.8 plus an additional second override; compact, so that mutations by text
// replacement are unambiguous.
constexpr const char* kExample = R"({
  "format": "nowave-scene",
  "version": 1,
  "name": "Treated Studio",
  "description": "6 x 5.5 x 3 m - brick walls with mineral wool panels, wood floor, studio furniture",
  "room": {
    "width": 6.0, "length": 5.5, "height": 3.0,
    "floorPlan": { "type": "regular", "walls": 4, "rotationDegrees": 0 },
    "patchSize": 0.5,
    "seed": 11,
    "walls":   [ { "material": "mineral_wool", "percent": 30,
                   "placement": { "rule": "panels", "panelWidthM": 1.0, "panelHeightM": 1.2,
                                  "heightFromM": 0.8, "spacingM": 0.6 } },
                 { "material": "wood_panel", "percent": 15,
                   "placement": { "rule": "band", "heightFromM": 0, "heightToM": 0.5 } },
                 { "material": "brick_rough", "fill": true } ],
    "floor":   [ { "material": "carpet_thick", "percent": 15, "placement": { "rule": "central" } },
                 { "material": "parquet", "fill": true } ],
    "ceiling": [ { "material": "ceiling_tile", "percent": 50, "placement": { "rule": "grid" } },
                 { "material": "plasterboard", "fill": true } ]
  },
  "furnishing": { "enabled": true, "style": "studio", "density": 0.6, "seed": 7,
                  "keepClear": [ { "shape": "rect", "center": [0, 0], "halfSize": [2.4, 1.9] } ] },
  "furniture": { "overrides": [ { "id": "bookshelf-1", "position": [2.6, 0, -1.9], "yawDegrees": 180 },
                                { "id": "armchair-1", "removed": true } ],
                 "added": [] },
  "materials": []
})";

std::string replaced(std::string text, std::string_view from, std::string_view to)
{
    const std::size_t at = text.find(from);
    REQUIRE(at != std::string::npos);
    text.replace(at, from.size(), to);
    return text;
}

/** kExample with the wall shares replaced by scatter shares of plaster with these percent texts. */
std::string withWallPercents(const std::vector<std::string>& percents)
{
    std::string shares = "[";
    for (std::size_t i = 0; i < percents.size(); ++i)
        shares += std::string(i ? ", " : "") + "{ \"material\": \"plaster\", \"percent\": " + percents[i] +
                  ", \"placement\": { \"rule\": \"scatter\" } }";
    shares += "]";
    std::string text = kExample;
    const std::size_t begin = text.find("\"walls\":   [");
    const std::size_t end = text.find("\"floor\":");
    REQUIRE(begin != std::string::npos);
    REQUIRE(end != std::string::npos);
    text.replace(begin, end - begin, "\"walls\": " + shares + ",\n    ");
    return text;
}

/** write -> parse -> write: the parse succeeds and the second text equals the first. */
SceneDocument roundTripOrFail(const SceneDocument& scene)
{
    const std::string text = writeSceneJson(scene);
    const Result<SceneDocument> parsed = parseSceneJson(text);
    INFO(text);
    INFO(describe(parsed.diagnostics));
    REQUIRE(parsed.ok());
    CHECK(writeSceneJson(*parsed.value) == text);
    return *parsed.value;
}

// Generous upper bound for one parse at the size limit (R3-H1: the callback parser needed hours for
// 4 MiB of empty objects; the linear parse takes well under a second).
#ifdef NDEBUG
constexpr double kParseSecondsLimit = 2.0;
#else
constexpr double kParseSecondsLimit = 20.0;
#endif

Result<SceneDocument> timedParse(const std::string& text)
{
    const auto start = std::chrono::steady_clock::now();
    Result<SceneDocument> result = parseSceneJson(text);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    INFO("seconds: " << seconds << ", bytes: " << text.size());
    CHECK(seconds < kParseSecondsLimit);
    return result;
}

/** `prefix` + `item` + ("," + `item`)... + spaces + `suffix`, exactly kSceneJsonMaxBytes bytes. */
std::string fillToSceneLimit(const std::string& prefix, std::string_view item, const std::string& suffix)
{
    std::string text = prefix;
    text += item;
    while (text.size() + 1 + item.size() + suffix.size() <= kSceneJsonMaxBytes)
    {
        text += ',';
        text += item;
    }
    text.append(kSceneJsonMaxBytes - text.size() - suffix.size(), ' ');
    text += suffix;
    return text;
}
} // namespace

// ------------------------------------------------------------------------------ format
TEST_CASE("Scene JSON: canonical round trip", "[generator][scene]")
{
    SceneDocument scene = referenceScene();
    FurnitureOverride moved;
    moved.id = "sofa-1";
    moved.transform = FurnitureTransform { { 1.5f, 0.0f, -2.0f }, 90.0f };
    FurnitureOverride removed;
    removed.id = "chair-2";
    removed.removed = true;
    scene.overrides = { moved, removed };
    scene.added = { AddedFurniture { "my-lamp", "armchair", FurnitureTransform { { -1.0f, 0.0f, 1.0f }, 45.0f } } };
    KeepClearZone circle;
    circle.shape = KeepClearZone::Shape::Circle;
    circle.center = { 1.0f, 1.0f };
    circle.radius = 0.75f;
    scene.furnishing.keepClear.push_back(circle);

    const std::string text = writeSceneJson(scene);
    REQUIRE_FALSE(text.empty());
    CHECK(text.back() == '\n');
    CHECK(text.find('\r') == std::string::npos);
    CHECK(text.rfind("{\n  \"format\": \"nowave-scene\",\n  \"version\": 1,\n  \"name\": \"Reference\",", 0) == 0);

    const Result<SceneDocument> parsed = parseSceneJson(text);
    INFO(describe(parsed.diagnostics));
    REQUIRE(parsed.ok());
    CHECK(parsed.diagnostics.empty());
    CHECK(writeSceneJson(*parsed.value) == text); // canonical: write(parse(write(x))) == write(x)

    const SceneDocument& back = *parsed.value;
    CHECK(back.name == scene.name);
    CHECK(back.room.floorPlan.walls == 5);
    CHECK(back.room.floorPlan.rotationDegrees == 12.0f);
    REQUIRE(back.room.walls.size() == 3);
    CHECK(back.room.walls[0].materialId == "mineral_wool");
    CHECK(back.room.walls[0].percent == 10.0f);
    REQUIRE(back.room.walls[0].placement.has_value());
    CHECK(back.room.walls[0].placement->rule == PlacementRule::Panels);
    CHECK(back.room.walls[0].placement->panelWidthM == 1.0f);
    CHECK(back.room.walls[0].placement->spacingM == 0.5f);
    CHECK(back.room.walls[2].fill);
    CHECK_FALSE(back.room.walls[2].placement.has_value());
    CHECK(back.furnishing.style == "living");
    REQUIRE(back.furnishing.keepClear.size() == 2);
    CHECK(back.furnishing.keepClear[1].shape == KeepClearZone::Shape::Circle);
    CHECK(back.furnishing.keepClear[1].radius == 0.75f);
    REQUIRE(back.overrides.size() == 2);
    CHECK(back.overrides[0].transform->position.x == 1.5f);
    CHECK(back.overrides[0].transform->yawDegrees == 90.0f);
    CHECK(back.overrides[1].removed);
    REQUIRE(back.added.size() == 1);
    CHECK(back.added[0].item == "armchair");
    CHECK(back.materials.empty());
    CHECK(text.find("\"materials\": []") != std::string::npos);
}

TEST_CASE("Scene JSON: the example of plan 3.8 parses, writes canonically and builds", "[generator][scene]")
{
    const Result<SceneDocument> parsed = parseSceneJson(kExample);
    INFO(describe(parsed.diagnostics));
    REQUIRE(parsed.ok());
    const SceneDocument& scene = *parsed.value;
    CHECK(scene.name == "Treated Studio");
    CHECK(scene.room.width == 6.0f);
    CHECK(scene.room.length == 5.5f);
    CHECK(scene.room.seed == 11u);
    CHECK(scene.furnishing.seed == 7u);
    CHECK(scene.furnishing.keepClear.size() == 1);
    REQUIRE(scene.overrides.size() == 2);
    CHECK(scene.overrides[0].id == "bookshelf-1");
    CHECK(scene.overrides[0].transform->position.z == -1.9f);
    CHECK(scene.overrides[1].removed);

    const std::string canonical = writeSceneJson(scene);
    const Result<SceneDocument> again = parseSceneJson(canonical);
    REQUIRE(again.ok());
    CHECK(writeSceneJson(*again.value) == canonical);

    const Result<BuiltScene> built = buildScene(scene);
    INFO(describe(built.diagnostics));
    REQUIRE(built.ok());
    CHECK(built.value->mesh->isValid());
}

TEST_CASE("Scene JSON: unknown keys only warn and the scene is still read", "[generator][scene]")
{
    const Result<SceneDocument> parsed = parseSceneJson(replaced(kExample, "\"patchSize\": 0.5,", "\"patchSize\": 0.5, \"mood\": 1,"));
    REQUIRE(parsed.ok());
    CHECK(hasDiagnostic(parsed.diagnostics, "unknown_key", "/room/mood", Diagnostic::Severity::Warning));
}

TEST_CASE("Scene JSON: validation reports a code and a JSON pointer", "[generator][scene]")
{
    struct Case
    {
        const char* what;
        const char* from;
        const char* to;
        const char* code;
        const char* path;
    };
    const Case cases[] = {
        { "wrong format", "\"nowave-scene\"", "\"nowave-material\"", "wrong_format", "/format" },
        { "newer version", "\"version\": 1,", "\"version\": 2,", "newer_version", "/version" },
        { "missing name", "\"name\": \"Treated Studio\",", "", "missing_field", "/name" },
        { "name not a string", "\"name\": \"Treated Studio\"", "\"name\": 7", "wrong_type", "/name" },
        { "width below the limit", "\"width\": 6.0,", "\"width\": 0.5,", "out_of_range", "/room/width" },
        { "length above the limit", "\"length\": 5.5,", "\"length\": 100.5,", "out_of_range", "/room/length" },
        { "width is a string", "\"width\": 6.0,", "\"width\": \"6\",", "wrong_type", "/room/width" },
        { "height above the limit", "\"height\": 3.0", "\"height\": 41.0", "out_of_range", "/room/height" },
        { "height below the limit", "\"height\": 3.0", "\"height\": 1.7", "out_of_range", "/room/height" },
        { "missing length", "\"length\": 5.5,", "", "missing_field", "/room/length" },
        { "two walls", "\"walls\": 4,", "\"walls\": 2,", "out_of_range", "/room/floorPlan/walls" },
        { "33 walls", "\"walls\": 4,", "\"walls\": 33,", "out_of_range", "/room/floorPlan/walls" },
        { "fractional wall count", "\"walls\": 4,", "\"walls\": 4.5,", "wrong_type", "/room/floorPlan/walls" },
        { "other floor plan type", "\"regular\"", "\"star\"", "unknown_value", "/room/floorPlan/type" },
        { "rotation above 360", "\"rotationDegrees\": 0 }", "\"rotationDegrees\": 361 }", "out_of_range",
          "/room/floorPlan/rotationDegrees" },
        { "patch below the limit", "\"patchSize\": 0.5", "\"patchSize\": 0.1", "out_of_range", "/room/patchSize" },
        { "patch above the limit", "\"patchSize\": 0.5", "\"patchSize\": 4.5", "out_of_range", "/room/patchSize" },
        { "negative seed", "\"seed\": 11,", "\"seed\": -1,", "out_of_range", "/room/seed" },
        { "seed above uint32", "\"seed\": 11,", "\"seed\": 4294967296,", "out_of_range", "/room/seed" },
        { "missing walls", "\"walls\":   [", "\"wallz\": [", "missing_field", "/room/walls" },
        { "percent above 100", "\"percent\": 30,", "\"percent\": 101,", "out_of_range", "/room/walls/0/percent" },
        { "negative percent", "\"percent\": 30,", "\"percent\": -1,", "out_of_range", "/room/walls/0/percent" },
        { "percent sum above 100", "\"percent\": 30,", "\"percent\": 90,", "percent_sum", "/room/walls" },
        { "missing percent", "\"percent\": 15,", "", "missing_field", "/room/walls/1/percent" },
        { "second fill share", "\"percent\": 15,", "\"fill\": true,", "multiple_fill", "/room/walls/2/fill" },
        { "bad material id", "\"material\": \"wood_panel\"", "\"material\": \"Wood Panel\"", "bad_id",
          "/room/walls/1/material" },
        { "material id not a string", "\"material\": \"wood_panel\"", "\"material\": 3", "wrong_type",
          "/room/walls/1/material" },
        { "placement without rule", "\"rule\": \"band\", ", "", "missing_field", "/room/walls/1/placement/rule" },
        { "unknown placement rule", "\"rule\": \"band\"", "\"rule\": \"swirl\"", "unknown_value",
          "/room/walls/1/placement/rule" },
        { "band upside down", "\"heightFromM\": 0, \"heightToM\": 0.5", "\"heightFromM\": 1, \"heightToM\": 0.5",
          "out_of_range", "/room/walls/1/placement/heightToM" },
        { "unknown furniture style", "\"style\": \"studio\"", "\"style\": \"castle\"", "unknown_value",
          "/furnishing/style" },
        { "density above 1", "\"density\": 0.6", "\"density\": 1.5", "out_of_range", "/furnishing/density" },
        { "furnishing seed", "\"seed\": 7,", "\"seed\": 1.5,", "wrong_type", "/furnishing/seed" },
        { "unknown keep-clear shape", "\"shape\": \"rect\"", "\"shape\": \"hexagon\"", "unknown_value",
          "/furnishing/keepClear/0/shape" },
        { "keep-clear without size", "\"halfSize\": [2.4, 1.9]", "\"size\": [2.4, 1.9]", "missing_field",
          "/furnishing/keepClear/0/halfSize" },
        { "keep-clear center with 3 numbers", "\"center\": [0, 0]", "\"center\": [0, 0, 0]", "too_many",
          "/furnishing/keepClear/0/center" },
        { "keep-clear center with 1 number", "\"center\": [0, 0]", "\"center\": [0]", "wrong_count",
          "/furnishing/keepClear/0/center" },
        { "override without position", "\"position\": [2.6, 0, -1.9], ", "", "missing_field",
          "/furniture/overrides/0/position" },
        { "override yaw above 360", "\"yawDegrees\": 180", "\"yawDegrees\": 400", "out_of_range",
          "/furniture/overrides/0/yawDegrees" },
        { "override without id", "{ \"id\": \"armchair-1\", \"removed\": true }", "{ \"removed\": true }", "missing_field",
          "/furniture/overrides/1/id" },
        { "override removed is not a boolean", "\"removed\": true", "\"removed\": \"yes\"", "wrong_type",
          "/furniture/overrides/1/removed" },
        { "materials is not an array", "\"materials\": []", "\"materials\": 3", "wrong_type", "/materials" },
    };
    for (const Case& c : cases)
    {
        INFO(c.what);
        const Result<SceneDocument> parsed = parseSceneJson(replaced(kExample, c.from, c.to));
        INFO("got: " << describe(parsed.diagnostics));
        CHECK_FALSE(parsed.ok());
        CHECK_FALSE(parsed.value.has_value());
        CHECK(hasDiagnostic(parsed.diagnostics, c.code, c.path));
    }
}

TEST_CASE("Scene JSON: syntax, size and duplicate keys", "[generator][scene]")
{
    const Result<SceneDocument> broken = parseSceneJson("{ \"format\": ");
    CHECK_FALSE(broken.ok());
    CHECK(hasDiagnostic(broken.diagnostics, "parse_error", ""));

    const Result<SceneDocument> twice = parseSceneJson(replaced(kExample, "\"seed\": 11,", "\"seed\": 11, \"seed\": 12,"));
    CHECK_FALSE(twice.ok());
    CHECK(std::any_of(twice.diagnostics.begin(), twice.diagnostics.end(), [](const Diagnostic& d) { return d.code == "duplicate_key"; }));

    const Result<SceneDocument> huge = parseSceneJson(std::string(kSceneJsonMaxBytes + 1, ' '));
    CHECK_FALSE(huge.ok());
    CHECK(hasDiagnostic(huge.diagnostics, "too_large", ""));

    const Result<SceneDocument> empty = parseSceneJson("");
    CHECK_FALSE(empty.ok());

    // A byte order mark is skipped.
    const Result<SceneDocument> bom = parseSceneJson(std::string("\xEF\xBB\xBF") + kExample);
    CHECK(bom.ok());
}

TEST_CASE("Scene JSON: limits on lists", "[generator][scene]")
{
    std::string shares = "[";
    for (int i = 0; i < 17; ++i)
        shares += std::string(i ? "," : "") + "{ \"material\": \"plaster\", \"percent\": 1 }";
    shares += "]";
    const std::string wallsStart = "\"walls\":   [";
    std::string text = kExample;
    const std::size_t begin = text.find(wallsStart);
    const std::size_t end = text.find("\"floor\":");
    REQUIRE(begin != std::string::npos);
    REQUIRE(end != std::string::npos);
    text.replace(begin, end - begin, "\"walls\": " + shares + ",\n    ");
    const Result<SceneDocument> tooManyShares = parseSceneJson(text);
    CHECK_FALSE(tooManyShares.ok());
    CHECK(hasDiagnostic(tooManyShares.diagnostics, "too_many", "/room/walls"));

    std::string zones = "[";
    for (int i = 0; i < 33; ++i)
        zones += std::string(i ? "," : "") + "{ \"shape\": \"circle\", \"center\": [0, 0], \"radius\": 1 }";
    zones += "]";
    const std::string keep = "[ { \"shape\": \"rect\", \"center\": [0, 0], \"halfSize\": [2.4, 1.9] } ]";
    const Result<SceneDocument> tooManyZones = parseSceneJson(replaced(kExample, keep, zones));
    CHECK_FALSE(tooManyZones.ok());
    CHECK(hasDiagnostic(tooManyZones.diagnostics, "too_many", "/furnishing/keepClear"));
}

TEST_CASE("Scene JSON: a 4 MiB file of small objects is decided in linear time", "[generator][scene]")
{
    // Many empty objects under an unknown key: the scene is read, the key only warns.
    const std::string example = kExample;
    const std::size_t last = example.rfind('}');
    REQUIRE(last != std::string::npos);
    const std::string unknown = fillToSceneLimit(example.substr(0, last) + ",\n  \"zz\": [", "{}", "]\n}");
    REQUIRE(unknown.size() == kSceneJsonMaxBytes);
    const Result<SceneDocument> read = timedParse(unknown);
    INFO(describe(read.diagnostics));
    REQUIRE(read.ok());
    CHECK(hasDiagnostic(read.diagnostics, "unknown_key", "/zz", Diagnostic::Severity::Warning));

    // Overrides far beyond the list limit: rejected with the pointer of the list.
    const std::size_t begin = example.find("\"overrides\": [");
    const std::size_t end = example.find("\"added\"");
    REQUIRE(begin != std::string::npos);
    REQUIRE(end != std::string::npos);
    const std::string overrides = fillToSceneLimit(example.substr(0, begin) + "\"overrides\": [",
                                                   R"({"id":"x-1","removed":true})",
                                                   "],\n                 " + example.substr(end));
    REQUIRE(overrides.size() == kSceneJsonMaxBytes);
    const Result<SceneDocument> tooMany = timedParse(overrides);
    CHECK_FALSE(tooMany.ok());
    CHECK(hasDiagnostic(tooMany.diagnostics, "too_many", "/furniture/overrides"));
}

TEST_CASE("Scene JSON: the percent sum is checked at the writer's resolution", "[generator][scene]")
{
    // R3-H2: the shares are summed as written (four decimals); 0.001 tolerance above 100.
    struct SumCase
    {
        const char* what;
        std::vector<std::string> percents;
        bool accepted;
    };
    const SumCase cases[] = {
        { "6 x 16.6667 = 100.0002", std::vector<std::string>(6, "16.6667"), true },
        { "7 x 14.2858 = 100.0006", std::vector<std::string>(7, "14.2858"), true },
        { "16 x 6.25 = 100", std::vector<std::string>(16, "6.25"), true },
        { "16 x 6.2501 = 100.0016", std::vector<std::string>(16, "6.2501"), false },
        { "50 + 50.0009", { "50", "50.0009" }, true },
        { "50 + 50.0011", { "50", "50.0011" }, false },
        { "100 + 0.0011", { "100", "0.0011" }, false },
        { "100 + 0.00004 (written as 0.0)", { "100", "0.00004" }, true },
    };
    for (const SumCase& c : cases)
    {
        INFO(c.what);
        const Result<SceneDocument> parsed = parseSceneJson(withWallPercents(c.percents));
        INFO("got: " << describe(parsed.diagnostics));
        if (!c.accepted)
        {
            CHECK_FALSE(parsed.ok());
            CHECK(hasDiagnostic(parsed.diagnostics, "percent_sum", "/room/walls"));
            continue;
        }
        REQUIRE(parsed.ok());
        const SceneDocument back = roundTripOrFail(*parsed.value);
        SceneDocument unfurnished = back;
        unfurnished.furnishing.enabled = false;
        buildOrFail(unfurnished); // the distribution applies the same rule
    }
}

TEST_CASE("Scene JSON: every mix the writer writes reads again, byte for byte", "[generator][scene]")
{
    // R3-H2: equal splits 100 / n as float (6 or 15 shares used to fail with percent_sum after
    // writing) and random mixes whose float shares add up to at most 100 (the rule of the C API
    // setter before P2-11), with bands down to 0.0002 m and values with many decimals.
    for (int n = 1; n <= static_cast<int>(kMaxSharesPerSurface); ++n)
    {
        INFO("equal split into " << n);
        SceneDocument scene = referenceScene();
        scene.furnishing.enabled = false;
        scene.room.walls.clear();
        for (int i = 0; i < n; ++i)
            scene.room.walls.push_back(share("plaster", static_cast<float>(100.0 / n), rule(PlacementRule::Scatter)));
        const SceneDocument back = roundTripOrFail(scene);
        buildOrFail(back);
    }

    std::mt19937 random(20261129u);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    std::size_t written = 0;
    for (int round = 0; round < 3000; ++round)
    {
        SceneDocument scene = referenceScene();
        const std::size_t count = 1 + random() % kMaxSharesPerSurface;
        std::vector<double> weights(count);
        double weightSum = 0.0;
        for (double& weight : weights)
        {
            weight = unit(random) + 1e-6;
            weightSum += weight;
        }
        const double total = round % 3 == 0 ? 100.0 : 100.0 * unit(random);
        const std::size_t fillAt = random() % (count + 4); // >= count: no fill share
        std::vector<MaterialShare> shares;
        double floatSum = 0.0;
        for (std::size_t i = 0; i < count; ++i)
        {
            if (i == fillAt)
            {
                shares.push_back(fillShare("brick_rough"));
                continue;
            }
            const float percent = static_cast<float>(total * weights[i] / weightSum);
            floatSum += static_cast<double>(percent);
            PlacementSpec placement = rule(PlacementRule::Scatter);
            if (random() % 3 == 0)
            {
                placement = rule(PlacementRule::Band);
                placement.heightFromM = static_cast<float>(2.5 * unit(random));
                placement.heightToM = placement.heightFromM + static_cast<float>(0.0002 + unit(random));
            }
            shares.push_back(share("plaster", percent, placement));
        }
        if (floatSum > static_cast<double>(kMaxSharePercent) + 1e-6)
            continue; // the setter would have refused it
        scene.room.walls = std::move(shares);
        scene.room.width = 1.0f + static_cast<float>(99.0 * unit(random));
        scene.room.floorPlan.rotationDegrees = static_cast<float>(720.0 * unit(random) - 360.0);
        roundTripOrFail(scene);
        ++written;
    }
    CHECK(written >= 2500);
}

TEST_CASE("Scene JSON: a band thinner than 0.0001 m is rejected when reading", "[generator][scene]")
{
    // R3-H2: 0 .. 0.00003 m would be written as 0 .. 0.0, which the reader rejects.
    const std::string band = "\"heightFromM\": 0, \"heightToM\": 0.5";
    const Result<SceneDocument> thin = parseSceneJson(replaced(kExample, band, "\"heightFromM\": 0, \"heightToM\": 0.00003"));
    CHECK_FALSE(thin.ok());
    CHECK(hasDiagnostic(thin.diagnostics, "out_of_range", "/room/walls/1/placement/heightToM"));

    const Result<SceneDocument> step = parseSceneJson(replaced(kExample, band, "\"heightFromM\": 0, \"heightToM\": 0.00006"));
    INFO(describe(step.diagnostics));
    REQUIRE(step.ok());
    const SceneDocument back = roundTripOrFail(*step.value);
    REQUIRE(back.room.walls[1].placement.has_value());
    CHECK(back.room.walls[1].placement->heightToM == 0.0001f);
}

// ------------------------------------------------------------------------------ materials
TEST_CASE("Scene JSON: materials that are not built in are embedded when writing", "[generator][scene]")
{
    MaterialDefinition felt = *MaterialLibrary::builtIn().find("plaster");
    felt.id = "studio_felt";
    felt.name = "Studio Felt";
    felt.absorption = { 0.11f, 0.22f, 0.33f, 0.44f, 0.55f, 0.66f };
    felt.scattering = { 0.31f, 0.31f, 0.31f, 0.31f, 0.31f, 0.31f };
    felt.provenance = Provenance::User;
    felt.references.clear();
    felt.texture.reset();
    felt.estimatedFields = 0;
    MaterialLibrary library = MaterialLibrary::withBuiltIns();
    REQUIRE(library.add(felt).ok());

    SceneDocument scene = referenceScene();
    scene.furnishing.enabled = false;
    scene.room.walls = { share("studio_felt", 40.0f, rule(PlacementRule::Scatter)), fillShare("plaster") };

    SECTION("taken from the library")
    {
        const std::string text = writeSceneJson(scene, library);
        const Result<SceneDocument> parsed = parseSceneJson(text);
        INFO(describe(parsed.diagnostics));
        REQUIRE(parsed.ok());
        REQUIRE(parsed.value->materials.size() == 1);
        CHECK(parsed.value->materials[0].id == "studio_felt");
        CHECK(parsed.value->materials[0].absorption[3] == 0.44f);
        CHECK(writeSceneJson(*parsed.value, MaterialLibrary::builtIn()) == text); // stable without the user library

        // Portable: builds with the built-in library alone, with the values of the embedded material.
        const Result<BuiltScene> built = buildOrFail(*parsed.value);
        const RoomMesh& mesh = *built.value->mesh;
        const auto slot = std::find_if(mesh.materials.begin(), mesh.materials.end(),
                                       [](const AcousticMaterial& m) { return m.id == "studio_felt"; });
        REQUIRE(slot != mesh.materials.end());
        CHECK(slot->absorption[3] == 0.44f);
        CHECK(slot->scattering == 0.31f);
        CHECK(slot->name == "Studio Felt");
    }

    SECTION("without the user library the id does not resolve")
    {
        const Result<BuiltScene> built = buildScene(scene, MaterialLibrary::builtIn());
        CHECK_FALSE(built.ok());
        CHECK_FALSE(built.value.has_value());
        CHECK(hasDiagnostic(built.diagnostics, "unknown_material", "/room/walls/0/material"));
        const Result<SceneDocument> parsed = parseSceneJson(writeSceneJson(scene, MaterialLibrary::builtIn()));
        REQUIRE(parsed.ok());
        CHECK(parsed.value->materials.empty()); // nothing to embed: the library does not know it
    }

    SECTION("kept from the scene when the library does not know it")
    {
        scene.materials = { felt };
        const std::string text = writeSceneJson(scene, MaterialLibrary::builtIn());
        const Result<SceneDocument> parsed = parseSceneJson(text);
        REQUIRE(parsed.ok());
        REQUIRE(parsed.value->materials.size() == 1);
        CHECK(buildScene(scene, MaterialLibrary::builtIn()).ok());
    }

    SECTION("a scene of built-in materials embeds nothing")
    {
        const SceneDocument builtInOnly = referenceScene();
        CHECK(writeSceneJson(builtInOnly).find("\"materials\": []") != std::string::npos);
    }
}

TEST_CASE("Scene JSON: a built-in material id cannot be redefined (E6)", "[generator][scene]")
{
    const std::string brick = writeMaterialJson(*MaterialLibrary::builtIn().find("brick_rough"));
    REQUIRE_FALSE(brick.empty());

    SECTION("reading")
    {
        const Result<SceneDocument> parsed = parseSceneJson(replaced(kExample, "\"materials\": []", "\"materials\": [" + brick + "]"));
        INFO(describe(parsed.diagnostics));
        CHECK_FALSE(parsed.ok());
        CHECK(hasDiagnostic(parsed.diagnostics, "builtin_id", "/materials/0/id"));
    }

    SECTION("an embedded material with a user id is accepted, a second one with the same id is not")
    {
        const std::string user = replaced(brick, "\"brick_rough\"", "\"my_brick\"");
        const Result<SceneDocument> one = parseSceneJson(replaced(kExample, "\"materials\": []", "\"materials\": [" + user + "]"));
        INFO(describe(one.diagnostics));
        CHECK(one.ok());
        const Result<SceneDocument> two =
            parseSceneJson(replaced(kExample, "\"materials\": []", "\"materials\": [" + user + "," + user + "]"));
        CHECK_FALSE(two.ok());
        CHECK(hasDiagnostic(two.diagnostics, "duplicate_id", "/materials/1/id"));
    }

    SECTION("building a document that was assembled in code")
    {
        SceneDocument scene = referenceScene();
        MaterialDefinition impostor = *MaterialLibrary::builtIn().find("brick_rough");
        impostor.absorption = { 0.9f, 0.9f, 0.9f, 0.9f, 0.9f, 0.9f };
        scene.materials = { impostor };
        const Result<BuiltScene> built = buildScene(scene);
        CHECK_FALSE(built.ok());
        CHECK_FALSE(built.value.has_value());
        CHECK(hasDiagnostic(built.diagnostics, "builtin_id", "/materials/0/id"));
    }
}

// ------------------------------------------------------------------------------ building
TEST_CASE("buildScene: errors of invalid documents", "[generator][scene]")
{
    SECTION("unknown material")
    {
        SceneDocument scene = referenceScene();
        scene.room.floor[1].materialId = "no_such_material";
        const Result<BuiltScene> built = buildScene(scene);
        CHECK_FALSE(built.ok());
        CHECK_FALSE(built.value.has_value());
        CHECK(hasDiagnostic(built.diagnostics, "unknown_material", "/room/floor/1/material"));
    }

    SECTION("shares above 100 percent")
    {
        SceneDocument scene = referenceScene();
        scene.room.ceiling = { share("plaster", 70.0f, rule(PlacementRule::Scatter)),
                               share("plasterboard", 50.0f, rule(PlacementRule::Scatter)) };
        const Result<BuiltScene> built = buildScene(scene);
        CHECK_FALSE(built.ok());
        CHECK(hasDiagnostic(built.diagnostics, "percent_sum", "/room/ceiling"));
    }

    SECTION("room dimensions outside the limits")
    {
        SceneDocument scene = referenceScene();
        scene.room.width = 0.5f;
        const Result<BuiltScene> built = buildScene(scene);
        CHECK_FALSE(built.ok());
        CHECK(hasDiagnostic(built.diagnostics, "out_of_range", "/room/width"));
    }

    SECTION("more than 250000 triangles")
    {
        SceneDocument scene = referenceScene();
        scene.room.width = 100.0f;
        scene.room.length = 100.0f;
        scene.room.height = 40.0f;
        scene.room.patchSizeM = 0.25f;
        scene.furnishing.enabled = false;
        const Result<BuiltScene> built = buildScene(scene);
        CHECK_FALSE(built.ok());
        CHECK_FALSE(built.value.has_value());
        CHECK(std::any_of(built.diagnostics.begin(), built.diagnostics.end(),
                          [](const Diagnostic& d) { return d.code == "too_many_triangles"; }));
    }

    SECTION("furnishing parameters")
    {
        SceneDocument scene = referenceScene();
        scene.furnishing.density = 1.5f;
        scene.furnishing.style = "castle";
        const Result<BuiltScene> built = buildScene(scene);
        CHECK_FALSE(built.ok());
        CHECK(hasDiagnostic(built.diagnostics, "out_of_range", "/furnishing/density"));
        CHECK(hasDiagnostic(built.diagnostics, "unknown_value", "/furnishing/style"));
    }

    SECTION("no shares on a surface")
    {
        SceneDocument scene = referenceScene();
        scene.room.walls.clear();
        CHECK_FALSE(buildScene(scene).ok());
    }
}

TEST_CASE("buildScene: manual changes apply, an unknown id only warns", "[generator][scene]")
{
    SceneDocument scene = referenceScene();
    const Result<BuiltScene> base = buildOrFail(scene);
    REQUIRE(base.value->furniture.size() >= 3);
    const FurnitureInstance first = base.value->furniture[0];
    const FurnitureInstance second = base.value->furniture[1];

    FurnitureOverride unknown;
    unknown.id = "no-such-piece-9";
    unknown.removed = true;
    FurnitureOverride move;
    move.id = first.id;
    move.transform = FurnitureTransform { { 0.0f, 0.0f, 2.0f }, 33.0f };
    FurnitureOverride remove;
    remove.id = second.id;
    remove.removed = true;
    scene.overrides = { unknown, move, remove };
    scene.added = { AddedFurniture { "extra-armchair", "armchair", FurnitureTransform { { -1.0f, 0.0f, -1.0f }, 10.0f } } };

    const Result<BuiltScene> built = buildOrFail(scene);
    CHECK(hasDiagnostic(built.value->warnings, "unknown_furniture_id", "/furniture/overrides/0/id", Diagnostic::Severity::Warning));
    const std::vector<FurnitureInstance>& furniture = built.value->furniture;
    CHECK(furniture.size() == base.value->furniture.size()); // one removed, one added
    const auto find = [&](const std::string& id) {
        return std::find_if(furniture.begin(), furniture.end(), [&](const FurnitureInstance& f) { return f.id == id; });
    };
    REQUIRE(find(first.id) != furniture.end());
    CHECK(find(first.id)->transform.position.z == 2.0f);
    CHECK(find(first.id)->transform.yawDegrees == 33.0f);
    CHECK(find(second.id) == furniture.end());
    REQUIRE(find("extra-armchair") != furniture.end());
    CHECK(find("extra-armchair")->manual);
    CHECK(find("extra-armchair")->item == "armchair");
    CHECK(find("extra-armchair")->triangleCount > 0);
}

TEST_CASE("buildScene: deterministic, and every seed matters", "[generator][scene]")
{
    const SceneDocument scene = referenceScene();
    const Result<BuiltScene> a = buildOrFail(scene);
    const Result<BuiltScene> b = buildOrFail(scene);
    CHECK(hashMesh(*a.value->mesh) == hashMesh(*b.value->mesh));
    CHECK(a.value->mesh->triangles.size() == b.value->mesh->triangles.size());
    CHECK(a.value->furniture.size() == b.value->furniture.size());

    SceneDocument otherRoomSeed = scene;
    otherRoomSeed.room.seed = scene.room.seed + 1;
    CHECK(hashMesh(*buildOrFail(otherRoomSeed).value->mesh) != hashMesh(*a.value->mesh));

    SceneDocument otherFurnishingSeed = scene;
    otherFurnishingSeed.furnishing.seed = scene.furnishing.seed + 1;
    CHECK(hashMesh(*buildOrFail(otherFurnishingSeed).value->mesh) != hashMesh(*a.value->mesh));

    // The room seed alone changes the material assignment of the walls, not the furniture.
    CHECK(hashAssignment(*buildOrFail(otherRoomSeed).value->mesh) != hashAssignment(*a.value->mesh));
}

TEST_CASE("buildScene: furnishing off gives the room shell without furniture triangles", "[generator][scene]")
{
    SceneDocument on = referenceScene();
    SceneDocument off = on;
    off.furnishing.enabled = false;
    const Result<BuiltScene> furnished = buildOrFail(on);
    const Result<BuiltScene> bare = buildOrFail(off);

    CHECK(bare.value->furniture.empty());
    REQUIRE_FALSE(furnished.value->furniture.empty());
    std::size_t furnitureTriangles = 0;
    for (const FurnitureInstance& f : furnished.value->furniture)
        furnitureTriangles += f.triangleCount;
    CHECK(furnitureTriangles > 0);
    CHECK(furnished.value->mesh->triangles.size() == bare.value->mesh->triangles.size() + furnitureTriangles);

    // The shell is the same prefix of both meshes.
    const RoomMesh& shell = *bare.value->mesh;
    const RoomMesh& full = *furnished.value->mesh;
    REQUIRE(full.vertices.size() >= shell.vertices.size());
    CHECK(std::memcmp(full.vertices.data(), shell.vertices.data(), shell.vertices.size() * sizeof(Vertex)) == 0);
    CHECK(std::memcmp(full.triangles.data(), shell.triangles.data(), shell.triangles.size() * sizeof(Triangle)) == 0);

    // Disabled furnishing with manual changes: ignored, with a warning.
    off.overrides = { FurnitureOverride { "sofa-1", std::nullopt, true } };
    const Result<BuiltScene> ignored = buildOrFail(off);
    CHECK(ignored.value->furniture.empty());
    CHECK(hasDiagnostic(ignored.value->warnings, "furnishing_disabled", "/furnishing/enabled", Diagnostic::Severity::Warning));
}

TEST_CASE("buildScene: furniture triangle ranges and mesh invariants", "[generator][scene]")
{
    const Result<BuiltScene> built = buildOrFail(referenceScene());
    const RoomMesh& mesh = *built.value->mesh;
    CHECK(mesh.isValid());
    CHECK(mesh.name == "Reference");

    // Materials: deduplicated, in order of first use (walls, floor, ceiling shares, then furniture).
    std::vector<std::string> ids;
    for (const AcousticMaterial& m : mesh.materials)
        ids.push_back(m.id);
    std::vector<std::string> sorted = ids;
    std::sort(sorted.begin(), sorted.end());
    CHECK(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());
    const std::vector<std::string> expectedFirst { "mineral_wool", "wood_panel", "plaster", "carpet_thick",
                                                   "parquet", "ceiling_tile", "plasterboard" };
    REQUIRE(ids.size() > expectedFirst.size()); // upholstery, wood etc. of the furniture follow
    CHECK(std::equal(expectedFirst.begin(), expectedFirst.end(), ids.begin()));

    for (const Triangle& t : mesh.triangles)
    {
        REQUIRE(t.i0 < mesh.vertices.size());
        REQUIRE(t.i1 < mesh.vertices.size());
        REQUIRE(t.i2 < mesh.vertices.size());
        REQUIRE(t.materialId < mesh.materials.size());
    }

    // Furniture ranges: ascending, adjacent, ending at the last triangle; every triangle of a range
    // lies inside the piece's bounding circle and below its height.
    REQUIRE_FALSE(built.value->furniture.empty());
    uint32_t expectedStart = built.value->furniture.front().firstTriangle;
    CHECK(expectedStart > 0);
    for (const FurnitureInstance& f : built.value->furniture)
    {
        INFO(f.id);
        CHECK(f.firstTriangle == expectedStart);
        CHECK(f.triangleCount > 0);
        expectedStart = f.firstTriangle + f.triangleCount;
        const float reach = std::sqrt(f.footprintHalfSize.x * f.footprintHalfSize.x + f.footprintHalfSize.y * f.footprintHalfSize.y) + 1e-3f;
        for (uint32_t i = f.firstTriangle; i < f.firstTriangle + f.triangleCount; ++i)
            for (const uint32_t index : { mesh.triangles[i].i0, mesh.triangles[i].i1, mesh.triangles[i].i2 })
            {
                const glm::vec3 p = mesh.vertices[index].position;
                CHECK(std::hypot(p.x - f.transform.position.x, p.z - f.transform.position.z) <= reach);
                CHECK(p.y >= -1e-4f);
                CHECK(p.y <= f.height + 1e-3f);
            }
    }
    CHECK(expectedStart == mesh.triangles.size());

    // The reports cover walls, floor and ceiling shares.
    std::size_t walls = 0, floors = 0, ceilings = 0;
    for (const SurfaceShareReport& r : built.value->shares)
    {
        walls += r.surface == SurfaceMask::Wall ? 1u : 0u;
        floors += r.surface == SurfaceMask::Floor ? 1u : 0u;
        ceilings += r.surface == SurfaceMask::Ceiling ? 1u : 0u;
        CHECK_FALSE(r.materialId.empty());
    }
    CHECK(walls == 3);
    CHECK(floors == 2);
    CHECK(ceilings == 2);
}

// ------------------------------------------------------------------------------ golden hashes
namespace
{
SceneDocument goldenStudio()
{
    SceneDocument scene;
    scene.name = "golden studio";
    scene.room.width = 6.0f;
    scene.room.length = 5.5f;
    scene.room.height = 3.0f;
    scene.room.seed = 11;
    PlacementSpec panels = rule(PlacementRule::Panels);
    panels.panelWidthM = 1.0f;
    panels.panelHeightM = 1.2f;
    panels.heightFromM = 0.8f;
    panels.spacingM = 0.6f;
    PlacementSpec band = rule(PlacementRule::Band);
    band.heightToM = 0.5f;
    scene.room.walls = { share("mineral_wool", 15.5f, panels), share("wood_panel", 16.67f, band), fillShare("brick_rough") };
    scene.room.floor = { share("carpet_thick", 15.0f, rule(PlacementRule::Central)), fillShare("parquet") };
    scene.room.ceiling = { share("ceiling_tile", 50.0f, rule(PlacementRule::Grid)), fillShare("plasterboard") };
    scene.furnishing.enabled = false;
    return scene;
}

SceneDocument goldenAtrium()
{
    SceneDocument scene;
    scene.name = "golden atrium";
    scene.room.width = 18.0f;
    scene.room.length = 28.0f;
    scene.room.height = 11.0f;
    scene.room.floorPlan.walls = 8;
    scene.room.patchSizeM = 1.0f;
    scene.room.seed = 31;
    PlacementSpec low = rule(PlacementRule::Band);
    low.heightToM = 2.0f;
    PlacementSpec middle = rule(PlacementRule::Band);
    middle.heightFromM = 4.0f;
    middle.heightToM = 6.0f;
    scene.room.walls = { share("brick_rough", 18.18f, low), share("mineral_wool", 18.18f, middle), fillShare("glass_window") };
    scene.room.floor = { fillShare("marble") };
    scene.room.ceiling = { share("glass_window", 40.0f, rule(PlacementRule::Grid)), fillShare("plasterboard") };
    scene.furnishing.enabled = false;
    return scene;
}

SceneDocument goldenHeptagon()
{
    SceneDocument scene;
    scene.name = "golden heptagon";
    scene.room.width = 10.0f;
    scene.room.length = 9.0f;
    scene.room.height = 3.5f;
    scene.room.floorPlan.walls = 7;
    scene.room.floorPlan.rotationDegrees = 17.0f;
    scene.room.patchSizeM = 0.5f;
    scene.room.seed = 99;
    PlacementSpec scatter = rule(PlacementRule::Scatter);
    scatter.clusterCells = 5;
    scene.room.walls = { share("curtain_heavy", 20.0f, scatter), share("limestone", 10.0f, rule(PlacementRule::Perimeter)),
                         fillShare("plaster") };
    scene.room.floor = { share("carpet_thin", 30.0f, rule(PlacementRule::Scatter)), fillShare("marble") };
    scene.room.ceiling = { fillShare("plasterboard") };
    scene.furnishing.enabled = false;
    return scene;
}
} // namespace

TEST_CASE("buildScene: golden material-assignment hashes of three reference scenes", "[generator][scene][golden]")
{
    // The material assignment rests on integer cell decisions, so the hashes should be the same on
    // every platform (plan A3, risk R5); the CI compares them after a push.
    struct Reference
    {
        const char* name;
        SceneDocument scene;
        uint64_t golden;
    };
    const Reference references[] = {
        { "studio", goldenStudio(), 0x40cadfaacb92a8bdull },
        { "atrium", goldenAtrium(), 0x87454ddb416f7006ull },
        { "heptagon", goldenHeptagon(), 0xe849f4e76379098cull },
    };
    for (const Reference& reference : references)
    {
        INFO(reference.name);
        const Result<BuiltScene> built = buildOrFail(reference.scene);
        const uint64_t assignment = hashAssignment(*built.value->mesh);
        std::printf("golden %s: %zu triangles, assignment hash 0x%016llx, mesh hash 0x%016llx\n", reference.name,
                    built.value->mesh->triangles.size(), static_cast<unsigned long long>(assignment),
                    static_cast<unsigned long long>(hashMesh(*built.value->mesh)));
        CHECK(assignment == reference.golden);
    }
}
