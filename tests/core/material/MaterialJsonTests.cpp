// [material][json] (phase-2 P2-02, plan 3.3): material format JSON v1. Parsing (required fields,
// class defaults, one negative case per rule, warnings for unknown keys), canonical writing
// (golden bytes, round trip), the key tables of the enums, the id rule and toAcoustic().
// P2-11 (R3-H1, R3-H2): a file at the size limit with many small containers is decided in linear
// time; every valid material reads again after writing, byte for byte (bands at 0.0001 m).
#include <nowave/material/MaterialJson.h>
#include <nowave/material/MaterialLibrary.h>

#include "material/MaterialFormat.h" // validateMaterial (white-box)

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace nowave;

namespace
{
std::string readTestFile(const char* name)
{
    const std::filesystem::path path = std::filesystem::path(NOWAVE_MATERIAL_TEST_DATA) / name;
    std::ifstream stream(path, std::ios::binary);
    REQUIRE(stream.good());
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

const Diagnostic* findCode(const std::vector<Diagnostic>& diagnostics, std::string_view code)
{
    for (const Diagnostic& diagnostic : diagnostics)
        if (diagnostic.code == code)
            return &diagnostic;
    return nullptr;
}

std::size_t errorCount(const std::vector<Diagnostic>& diagnostics)
{
    std::size_t count = 0;
    for (const Diagnostic& diagnostic : diagnostics)
        count += diagnostic.severity == Diagnostic::Severity::Error ? 1u : 0u;
    return count;
}

/** The smallest valid document; tests mutate it. */
nlohmann::json minimalDocument()
{
    return nlohmann::json {
        { "format", "nowave-material" },
        { "version", 1 },
        { "id", "my_wall" },
        { "name", "My Wall" },
        { "class", "plaster" },
        { "absorption", { 0.1, 0.2, 0.3, 0.4, 0.5, 0.6 } },
    };
}

/** A material that sets every field to a non-default value. */
MaterialDefinition fullMaterial()
{
    MaterialDefinition material;
    material.id = "brick_rough_mine";
    material.name = "Rough Brick (mine)";
    material.materialClass = MaterialClass::Masonry;
    material.absorption = { 0.03f, 0.03f, 0.03f, 0.04f, 0.05f, 0.07f };
    material.scattering = { 0.05f, 0.08f, 0.12f, 0.17f, 0.22f, 0.28f };
    material.texture = TextureReference { "ambientCG", "Bricks076", "CC0-1.0",
                                          "https://ambientcg.com/view?id=Bricks076", 1.5f };
    material.viewportStyle = SurfaceTexture::Brick;
    material.placement.rule = PlacementRule::Panels;
    material.placement.heightFromM = 0.5f;
    material.placement.panelWidthM = 1.2f;
    material.placement.panelHeightM = 0.8f;
    material.placement.spacingM = 0.4f;
    material.placement.walls = { 0, 2 };
    material.surfaces = static_cast<uint8_t>(SurfaceMask::Wall | SurfaceMask::Furniture);
    material.keywords = { "brick", "rough brick" };
    material.matchPriority = 40;
    material.references = { { "vorlaender2008", "brick_wall_rough", "via pyroomacoustics" } };
    material.provenance = Provenance::Literature;
    material.estimatedFields = kEstimatedScattering;
    return material;
}

// The canonical text of fullMaterial(), written by hand from plan 3.3 (key order, two-space
// indent, scalar arrays on one line, four decimals, trailing newline).
constexpr std::string_view kFullMaterialJson = R"json({
  "format": "nowave-material",
  "version": 1,
  "id": "brick_rough_mine",
  "name": "Rough Brick (mine)",
  "class": "masonry",
  "absorption": [0.03, 0.03, 0.03, 0.04, 0.05, 0.07],
  "scattering": [0.05, 0.08, 0.12, 0.17, 0.22, 0.28],
  "surfaces": ["wall", "furniture"],
  "viewportStyle": "brick",
  "placement": {
    "rule": "panels",
    "heightFromM": 0.5,
    "panelWidthM": 1.2,
    "panelHeightM": 0.8,
    "spacingM": 0.4,
    "walls": [0, 2]
  },
  "texture": {
    "source": "ambientCG",
    "asset": "Bricks076",
    "license": "CC0-1.0",
    "url": "https://ambientcg.com/view?id=Bricks076",
    "tileSizeM": 1.5
  },
  "keywords": ["brick", "rough brick"],
  "matchPriority": 40,
  "references": [
    {
      "source": "vorlaender2008",
      "key": "brick_wall_rough",
      "note": "via pyroomacoustics"
    }
  ],
  "provenance": "literature",
  "estimated": ["scattering"]
}
)json";

void checkSamePlacement(const PlacementSpec& actual, const PlacementSpec& expected)
{
    CHECK(actual.rule == expected.rule);
    CHECK(actual.heightFromM == expected.heightFromM);
    CHECK(actual.heightToM == expected.heightToM);
    CHECK(actual.panelWidthM == expected.panelWidthM);
    CHECK(actual.panelHeightM == expected.panelHeightM);
    CHECK(actual.spacingM == expected.spacingM);
    CHECK(actual.opening == expected.opening);
    CHECK(actual.sillM == expected.sillM);
    CHECK(actual.cornerMarginM == expected.cornerMarginM);
    CHECK(actual.clusterCells == expected.clusterCells);
    CHECK(actual.gridPeriod == expected.gridPeriod);
    CHECK(actual.walls == expected.walls);
}

/**
 * Only the parameters the rule uses (plan 3.6): the file stores just those, the others come from
 * the class placement when the file is read again.
 */
void checkSameRelevantPlacement(const PlacementSpec& actual, const PlacementSpec& expected)
{
    CHECK(actual.rule == expected.rule);
    CHECK(actual.walls == expected.walls);
    switch (expected.rule)
    {
        case PlacementRule::Scatter: CHECK(actual.clusterCells == expected.clusterCells); break;
        case PlacementRule::Band:
            CHECK(actual.heightFromM == expected.heightFromM);
            CHECK(actual.heightToM == expected.heightToM);
            break;
        case PlacementRule::Panels:
            CHECK(actual.heightFromM == expected.heightFromM);
            CHECK(actual.panelWidthM == expected.panelWidthM);
            CHECK(actual.panelHeightM == expected.panelHeightM);
            CHECK(actual.spacingM == expected.spacingM);
            break;
        case PlacementRule::Openings:
            CHECK(actual.panelWidthM == expected.panelWidthM);
            CHECK(actual.panelHeightM == expected.panelHeightM);
            CHECK(actual.opening == expected.opening);
            CHECK(actual.sillM == expected.sillM);
            CHECK(actual.cornerMarginM == expected.cornerMarginM);
            break;
        case PlacementRule::Grid: CHECK(actual.gridPeriod == expected.gridPeriod); break;
        case PlacementRule::Fill:
        case PlacementRule::Central:
        case PlacementRule::Perimeter: break;
    }
}

void checkSameMaterial(const MaterialDefinition& actual, const MaterialDefinition& expected)
{
    CHECK(actual.id == expected.id);
    CHECK(actual.name == expected.name);
    CHECK(actual.materialClass == expected.materialClass);
    CHECK(actual.absorption == expected.absorption);
    CHECK(actual.scattering == expected.scattering);
    REQUIRE(actual.texture.has_value() == expected.texture.has_value());
    if (actual.texture)
    {
        CHECK(actual.texture->source == expected.texture->source);
        CHECK(actual.texture->asset == expected.texture->asset);
        CHECK(actual.texture->license == expected.texture->license);
        CHECK(actual.texture->url == expected.texture->url);
        CHECK(actual.texture->tileSizeM == expected.texture->tileSizeM);
    }
    CHECK(actual.viewportStyle == expected.viewportStyle);
    checkSameRelevantPlacement(actual.placement, expected.placement);
    CHECK(actual.surfaces == expected.surfaces);
    CHECK(actual.keywords == expected.keywords);
    CHECK(actual.matchPriority == expected.matchPriority);
    REQUIRE(actual.references.size() == expected.references.size());
    for (std::size_t i = 0; i < actual.references.size(); ++i)
    {
        CHECK(actual.references[i].source == expected.references[i].source);
        CHECK(actual.references[i].key == expected.references[i].key);
        CHECK(actual.references[i].note == expected.references[i].note);
    }
    CHECK(actual.provenance == expected.provenance);
    CHECK(actual.estimatedFields == expected.estimatedFields);
}

struct NegativeCase
{
    const char* label;
    nlohmann::json document;
    const char* code;
    const char* pointer;
};

nlohmann::json with(nlohmann::json document, const char* key, nlohmann::json value)
{
    document[key] = std::move(value);
    return document;
}

nlohmann::json without(nlohmann::json document, const char* key)
{
    document.erase(key);
    return document;
}

nlohmann::json validTexture()
{
    return { { "source", "ambientCG" }, { "asset", "Bricks076" }, { "license", "CC0-1.0" },
             { "url", "https://ambientcg.com/view?id=Bricks076" }, { "tileSizeM", 1.5 } };
}

nlohmann::json textureWith(const char* key, nlohmann::json value)
{
    nlohmann::json texture = validTexture();
    texture[key] = std::move(value);
    return texture;
}

std::vector<NegativeCase> negativeCases()
{
    const nlohmann::json base = minimalDocument();
    const nlohmann::json bands5 = { 0.1, 0.1, 0.1, 0.1, 0.1 };
    const nlohmann::json bands7 = { 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1 };
    nlohmann::json manyKeywords = nlohmann::json::array();
    for (int i = 0; i < 17; ++i)
        manyKeywords.push_back("k" + std::to_string(i));
    nlohmann::json manyReferences = nlohmann::json::array();
    for (int i = 0; i < 17; ++i)
        manyReferences.push_back({ { "source", "vorlaender2008" } });

    return {
        // format and version
        { "root is an array", nlohmann::json::array({ 1, 2 }), "wrong_type", "" },
        { "format missing", without(base, "format"), "missing_field", "/format" },
        { "format of a scene", with(base, "format", "nowave-scene"), "wrong_format", "/format" },
        { "format is a number", with(base, "format", 5), "wrong_type", "/format" },
        { "version 2", with(base, "version", 2), "newer_version", "/version" },
        { "version 0", with(base, "version", 0), "out_of_range", "/version" },
        { "version is a string", with(base, "version", "1"), "wrong_type", "/version" },
        { "version 1.5", with(base, "version", 1.5), "wrong_type", "/version" },
        // id
        { "id missing", without(base, "id"), "missing_field", "/id" },
        { "id empty", with(base, "id", ""), "bad_id", "/id" },
        { "id upper case", with(base, "id", "A"), "bad_id", "/id" },
        { "id with a path", with(base, "id", "../x"), "bad_id", "/id" },
        { "id device name con", with(base, "id", "con"), "bad_id", "/id" },
        { "id device name Com1", with(base, "id", "Com1"), "bad_id", "/id" },
        { "id device name lpt9", with(base, "id", "lpt9"), "bad_id", "/id" },
        { "id with 64 characters", with(base, "id", std::string(64, 'a')), "bad_id", "/id" },
        { "id starting with _", with(base, "id", "_wall"), "bad_id", "/id" },
        { "id with a dot", with(base, "id", "wall.v2"), "bad_id", "/id" },
        { "id is a number", with(base, "id", 7), "wrong_type", "/id" },
        // name
        { "name missing", without(base, "name"), "missing_field", "/name" },
        { "name empty", with(base, "name", ""), "too_short", "/name" },
        { "name with 128 bytes", with(base, "name", std::string(128, 'n')), "too_long", "/name" },
        { "name with a control character", with(base, "name", "My\tWall"), "invalid_character", "/name" },
        // class
        { "class missing", without(base, "class"), "missing_field", "/class" },
        { "class unknown", with(base, "class", "brick"), "unknown_value", "/class" },
        { "class upper case", with(base, "class", "Plaster"), "unknown_value", "/class" },
        // absorption
        { "absorption missing", without(base, "absorption"), "missing_field", "/absorption" },
        { "absorption with 5 values", with(base, "absorption", bands5), "wrong_count", "/absorption" },
        { "absorption with 7 values", with(base, "absorption", bands7), "wrong_count", "/absorption" },
        { "absorption below 0", with(base, "absorption", { -0.01, 0.1, 0.1, 0.1, 0.1, 0.1 }),
          "out_of_range", "/absorption/0" },
        { "absorption above 1", with(base, "absorption", { 0.1, 0.1, 0.1, 1.01, 0.1, 0.1 }),
          "out_of_range", "/absorption/3" },
        { "absorption as a scalar", with(base, "absorption", 0.1), "wrong_type", "/absorption" },
        { "absorption with a string", with(base, "absorption", { 0.1, 0.1, "x", 0.1, 0.1, 0.1 }),
          "wrong_type", "/absorption/2" },
        // scattering
        { "scattering with 5 values", with(base, "scattering", bands5), "wrong_count", "/scattering" },
        { "scattering scalar above 1", with(base, "scattering", 1.2), "out_of_range", "/scattering" },
        { "scattering band below 0", with(base, "scattering", { 0.1, 0.1, 0.1, 0.1, 0.1, -0.5 }),
          "out_of_range", "/scattering/5" },
        { "scattering as a string", with(base, "scattering", "rough"), "wrong_type", "/scattering" },
        // surfaces and viewport style
        { "surfaces empty", with(base, "surfaces", nlohmann::json::array()), "empty_list", "/surfaces" },
        { "surfaces unknown", with(base, "surfaces", { "wall", "roof" }), "unknown_value", "/surfaces/1" },
        { "surfaces duplicate", with(base, "surfaces", { "wall", "wall" }), "duplicate_value", "/surfaces/1" },
        { "surfaces as a string", with(base, "surfaces", "wall"), "wrong_type", "/surfaces" },
        { "viewportStyle unknown", with(base, "viewportStyle", "marble"), "unknown_value", "/viewportStyle" },
        // placement (plan 3.6)
        { "placement as a string", with(base, "placement", "fill"), "wrong_type", "/placement" },
        { "placement rule unknown", with(base, "placement", { { "rule", "spiral" } }), "unknown_value",
          "/placement/rule" },
        { "placement band inverted",
          with(base, "placement", { { "rule", "band" }, { "heightFromM", 1.0 }, { "heightToM", 0.5 } }),
          "out_of_range", "/placement/heightToM" },
        { "placement panel width 0", with(base, "placement", { { "rule", "panels" }, { "panelWidthM", 0 } }),
          "out_of_range", "/placement/panelWidthM" },
        { "placement height above 100 m",
          with(base, "placement", { { "rule", "band" }, { "heightToM", 100.5 } }), "out_of_range",
          "/placement/heightToM" },
        { "placement opening unknown",
          with(base, "placement", { { "rule", "openings" }, { "opening", "skylight" } }), "unknown_value",
          "/placement/opening" },
        { "placement cluster of 0 cells",
          with(base, "placement", { { "rule", "scatter" }, { "clusterCells", 0 } }), "out_of_range",
          "/placement/clusterCells" },
        { "placement grid period 1.5", with(base, "placement", { { "rule", "grid" }, { "gridPeriod", 1.5 } }),
          "wrong_type", "/placement/gridPeriod" },
        { "placement wall 32", with(base, "placement", { { "rule", "fill" }, { "walls", { 32 } } }),
          "out_of_range", "/placement/walls/0" },
        { "placement wall twice", with(base, "placement", { { "rule", "fill" }, { "walls", { 1, 1 } } }),
          "duplicate_value", "/placement/walls/1" },
        // texture
        { "texture as a string", with(base, "texture", "Bricks076"), "wrong_type", "/texture" },
        { "texture source unknown", with(base, "texture", textureWith("source", "Textures.com")),
          "unknown_value", "/texture/source" },
        { "texture licence not CC0", with(base, "texture", textureWith("license", "CC-BY-4.0")),
          "bad_license", "/texture/license" },
        { "texture asset with a path", with(base, "texture", textureWith("asset", "../Bricks")),
          "bad_asset", "/texture/asset" },
        { "texture asset with 65 characters", with(base, "texture", textureWith("asset", std::string(65, 'B'))),
          "bad_asset", "/texture/asset" },
        { "texture url over http", with(base, "texture", textureWith("url", "http://ambientcg.com/x")),
          "bad_url", "/texture/url" },
        { "texture url with 257 bytes",
          with(base, "texture", textureWith("url", "https://ambientcg.com/" + std::string(235, 'x'))),
          "bad_url", "/texture/url" },
        { "texture url with a space", with(base, "texture", textureWith("url", "https://ambientcg.com/a b")),
          "bad_url", "/texture/url" },
        { "texture tile size 0.01", with(base, "texture", textureWith("tileSizeM", 0.01)), "out_of_range",
          "/texture/tileSizeM" },
        { "texture tile size 21", with(base, "texture", textureWith("tileSizeM", 21)), "out_of_range",
          "/texture/tileSizeM" },
        { "texture without asset",
          with(base, "texture",
               { { "source", "ambientCG" }, { "license", "CC0-1.0" }, { "url", "https://ambientcg.com/" } }),
          "missing_field", "/texture/asset" },
        { "texture of ambientCG without url",
          with(base, "texture", { { "source", "ambientCG" }, { "asset", "Bricks076" }, { "license", "CC0-1.0" } }),
          "missing_field", "/texture/url" },
        // keywords, priority, references, provenance, estimated
        { "keyword upper case", with(base, "keywords", { "Brick" }), "bad_keyword", "/keywords/0" },
        { "keyword empty", with(base, "keywords", { "brick", "" }), "bad_keyword", "/keywords/1" },
        { "keyword with 33 bytes", with(base, "keywords", { std::string(33, 'k') }), "bad_keyword", "/keywords/0" },
        { "keyword not ASCII", with(base, "keywords", { "m\xC3\xBCll" }), "bad_keyword", "/keywords/0" },
        { "17 keywords", with(base, "keywords", manyKeywords), "too_many", "/keywords" },
        { "keyword twice", with(base, "keywords", { "brick", "brick" }), "duplicate_value", "/keywords/1" },
        { "matchPriority 1001", with(base, "matchPriority", 1001), "out_of_range", "/matchPriority" },
        { "matchPriority -1", with(base, "matchPriority", -1), "out_of_range", "/matchPriority" },
        { "matchPriority 4.5", with(base, "matchPriority", 4.5), "wrong_type", "/matchPriority" },
        { "reference without source", with(base, "references", { { { "key", "x" } } }), "missing_field",
          "/references/0/source" },
        { "reference source upper case", with(base, "references", { { { "source", "Vorlaender" } } }),
          "bad_source", "/references/0/source" },
        { "reference note with 513 bytes",
          with(base, "references", { { { "source", "vorlaender2008" }, { "note", std::string(513, 'n') } } }),
          "too_long", "/references/0/note" },
        { "17 references", with(base, "references", manyReferences), "too_many", "/references" },
        { "provenance unknown", with(base, "provenance", "guess"), "unknown_value", "/provenance" },
        { "estimated unknown field", with(base, "estimated", { "texture" }), "unknown_value", "/estimated/0" },
        { "estimated twice", with(base, "estimated", { "absorption", "absorption" }), "duplicate_value",
          "/estimated/1" },
    };
}
} // namespace

TEST_CASE("Material format: a minimal document takes the defaults of its class", "[material][json]")
{
    const Result<MaterialDefinition> result = parseMaterialJson(minimalDocument().dump());
    REQUIRE(result.ok());
    CHECK(result.diagnostics.empty());
    const MaterialDefinition& material = *result.value;
    CHECK(material.id == "my_wall");
    CHECK(material.name == "My Wall");
    CHECK(material.materialClass == MaterialClass::Plaster);
    CHECK(material.absorption == BandAbsorption { 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f });

    const MaterialClassDefaults& plaster = MaterialLibrary::builtIn().classDefaults(MaterialClass::Plaster);
    CHECK(material.scattering == plaster.scatteringFloor);
    CHECK(material.viewportStyle == plaster.viewportStyle);
    checkSamePlacement(material.placement, plaster.placement);
    CHECK_FALSE(material.texture.has_value());
    CHECK(material.surfaces == kAllSurfaces);
    CHECK(material.keywords.empty());
    CHECK(material.matchPriority == 0);
    CHECK(material.references.empty());
    CHECK(material.provenance == Provenance::User);
    CHECK(material.estimatedFields == 0u);
}

TEST_CASE("Material format: canonical bytes of a material with every field", "[material][json]")
{
    CHECK(writeMaterialJson(fullMaterial()) == kFullMaterialJson);
}

TEST_CASE("Material format: every field survives a round trip, the text is byte-stable", "[material][json]")
{
    const MaterialDefinition original = fullMaterial();
    const std::string written = writeMaterialJson(original);
    const Result<MaterialDefinition> parsed = parseMaterialJson(written);
    REQUIRE(parsed.ok());
    CHECK(parsed.diagnostics.empty());
    checkSameMaterial(*parsed.value, original);
    CHECK(writeMaterialJson(*parsed.value) == written);

    SECTION("a file with every field parses to the same material")
    {
        const Result<MaterialDefinition> fromFile = parseMaterialJson(readTestFile("full_material.json"));
        REQUIRE(fromFile.ok());
        CHECK(fromFile.diagnostics.empty());
        checkSameMaterial(*fromFile.value, original);
    }
}

TEST_CASE("Material format: canonical numbers are rounded to four decimals and stay stable", "[material][json]")
{
    MaterialDefinition material = fullMaterial();
    material.absorption = { 0.123449f, 0.12345f, 1.0f / 3.0f, 0.0f, 1.0f, 0.00004f };
    material.texture->tileSizeM = 2.0f / 3.0f;
    const std::string first = writeMaterialJson(material);
    CHECK(first.find("\"absorption\": [0.1234, 0.1235, 0.3333, 0.0, 1.0, 0.0]") != std::string::npos);
    CHECK(first.find("\"tileSizeM\": 0.6667") != std::string::npos);
    const Result<MaterialDefinition> parsed = parseMaterialJson(first);
    REQUIRE(parsed.ok());
    CHECK(writeMaterialJson(*parsed.value) == first);
}

TEST_CASE("Material format: scattering is written as one value if all bands are equal", "[material][json]")
{
    MaterialDefinition material = fullMaterial();
    material.scattering = { 0.25f, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f };
    std::string written = writeMaterialJson(material);
    CHECK(written.find("\"scattering\": 0.25,\n") != std::string::npos);

    // Bands that only become equal after rounding are written as one value as well, otherwise
    // the second write would differ from the first.
    material.scattering = { 0.25f, 0.25001f, 0.25f, 0.24999f, 0.25f, 0.25f };
    written = writeMaterialJson(material);
    CHECK(written.find("\"scattering\": 0.25,\n") != std::string::npos);
    const Result<MaterialDefinition> parsed = parseMaterialJson(written);
    REQUIRE(parsed.ok());
    CHECK(writeMaterialJson(*parsed.value) == written);
}

TEST_CASE("Material format: a scattering scalar gives six equal bands", "[material][json]")
{
    const Result<MaterialDefinition> result = parseMaterialJson(with(minimalDocument(), "scattering", 0.3).dump());
    REQUIRE(result.ok());
    CHECK(result.value->scattering == BandValues { 0.3f, 0.3f, 0.3f, 0.3f, 0.3f, 0.3f });
}

TEST_CASE("Material format: mid-frequency scattering and the runtime material", "[material][json]")
{
    MaterialDefinition material = fullMaterial();
    material.scattering = { 0.1f, 0.2f, 0.3f, 0.5f, 0.8f, 0.9f };
    CHECK(midFrequencyScattering(material.scattering) == 0.4f); // (500 Hz + 1 kHz) / 2

    const AcousticMaterial acoustic = material.toAcoustic();
    CHECK(acoustic.id == "brick_rough_mine");
    CHECK(acoustic.name == "Rough Brick (mine)");
    CHECK(acoustic.absorption == material.absorption);
    CHECK(acoustic.scattering == 0.4f);
    CHECK(acoustic.texture == SurfaceTexture::Brick);
}

TEST_CASE("Material format: unknown keys only warn, with their pointer", "[material][json]")
{
    nlohmann::json document = minimalDocument();
    document["colour"] = "red";
    document["texture"] = validTexture();
    document["texture"]["resolution"] = "1K";
    document["placement"] = { { "rule", "fill" }, { "shape", "round" } };
    document["references"] = { { { "source", "vorlaender2008" }, { "page", 12 } } };
    const Result<MaterialDefinition> result = parseMaterialJson(document.dump());
    REQUIRE(result.ok());
    REQUIRE(result.diagnostics.size() == 4);
    std::vector<std::string> paths;
    for (const Diagnostic& diagnostic : result.diagnostics)
    {
        CHECK(diagnostic.severity == Diagnostic::Severity::Warning);
        CHECK(diagnostic.code == "unknown_key");
        paths.push_back(diagnostic.path);
    }
    std::sort(paths.begin(), paths.end());
    CHECK(paths == std::vector<std::string> { "/colour", "/placement/shape", "/references/0/page",
                                              "/texture/resolution" });
}

TEST_CASE("Material format: accepted edge values", "[material][json]")
{
    nlohmann::json document = minimalDocument();
    document["id"] = "a" + std::string(62, '9');                // 63 bytes
    document["name"] = std::string(127, 'n');                     // 127 bytes
    document["absorption"] = { 0, 0, 0, 1, 1, 1 };                // integers at the limits
    document["keywords"] = { std::string(32, 'k'), "acoustic panel" };
    document["matchPriority"] = 1000;
    document["texture"] = { { "source", "user" }, { "asset", "my.scan_01" }, { "license", "own photo" },
                            { "tileSizeM", 0.05 } };              // user texture without url
    document["placement"] = { { "rule", "openings" }, { "opening", "door" }, { "walls", { 0, 31 } } };
    const Result<MaterialDefinition> result = parseMaterialJson(document.dump());
    REQUIRE(result.ok());
    CHECK(result.diagnostics.empty());
    CHECK(result.value->texture->url.empty());
    CHECK(result.value->placement.opening == OpeningKind::Door);

    SECTION("a UTF-8 byte order mark is skipped")
    {
        const Result<MaterialDefinition> withBom = parseMaterialJson("\xEF\xBB\xBF" + minimalDocument().dump());
        CHECK(withBom.ok());
    }
    SECTION("a UTF-8 name is kept byte for byte")
    {
        const std::string name = "Gr\xC3\xBCner Putz \xE2\x80\x93 rau";
        const Result<MaterialDefinition> utf8 = parseMaterialJson(with(minimalDocument(), "name", name).dump());
        REQUIRE(utf8.ok());
        CHECK(utf8.value->name == name);
        CHECK(writeMaterialJson(*utf8.value).find(name) != std::string::npos);
    }
}

TEST_CASE("Material format: each rule rejects its negative case with code and pointer", "[material][json]")
{
    for (const NegativeCase& negative : negativeCases())
    {
        INFO(negative.label);
        const Result<MaterialDefinition> result = parseMaterialJson(negative.document.dump());
        CHECK_FALSE(result.ok());
        CHECK_FALSE(result.value.has_value());
        const Diagnostic* diagnostic = findCode(result.diagnostics, negative.code);
        REQUIRE(diagnostic != nullptr);
        CHECK(diagnostic->severity == Diagnostic::Severity::Error);
        CHECK(diagnostic->path == negative.pointer);
        CHECK_FALSE(diagnostic->message.empty());
    }
}

TEST_CASE("Material format: guard errors (syntax, size, duplicates, overflow, UTF-8)", "[material][json]")
{
    const std::string valid = minimalDocument().dump();
    struct GuardCase
    {
        const char* label;
        std::string text;
        const char* code;
        const char* pointer;
    };
    std::string tooLarge = valid;
    tooLarge.insert(tooLarge.size() - 1, ",\"pad\":\"" + std::string(kMaterialJsonMaxBytes, 'p') + "\"");
    std::string duplicate = valid;
    duplicate.insert(duplicate.size() - 1, ",\"id\":\"other\"");
    std::string invalidUtf8 = with(minimalDocument(), "name", "x").dump();
    invalidUtf8.replace(invalidUtf8.find("\"x\""), 3, "\"\xC3\x28\"");

    const std::vector<GuardCase> cases {
        { "syntax error", "{\"format\": ", "parse_error", "" },
        { "empty text", "", "parse_error", "" },
        { "number overflow", R"({"format":"nowave-material","version":1,"id":"a","name":"a","class":"plaster","absorption":[1e999,0,0,0,0,0]})",
          "parse_error", "" },
        { "NaN token", R"({"format":"nowave-material","version":1,"id":"a","name":"a","class":"plaster","absorption":[NaN,0,0,0,0,0]})",
          "parse_error", "" },
        { "larger than 256 KiB", tooLarge, "too_large", "" },
        { "duplicate key", duplicate, "duplicate_key", "/id" },
        { "invalid UTF-8", invalidUtf8, "invalid_utf8", "" },
    };
    for (const GuardCase& guardCase : cases)
    {
        INFO(guardCase.label);
        const Result<MaterialDefinition> result = parseMaterialJson(guardCase.text);
        CHECK_FALSE(result.ok());
        REQUIRE(result.diagnostics.size() == 1);
        CHECK(result.diagnostics.front().code == guardCase.code);
        CHECK(result.diagnostics.front().path == guardCase.pointer);
    }

    SECTION("exactly 256 KiB is accepted")
    {
        std::string atLimit = valid;
        const std::string padding = ",\"pad\":\"\"";
        atLimit.insert(atLimit.size() - 1, padding);
        atLimit.insert(atLimit.size() - 2, std::string(kMaterialJsonMaxBytes - atLimit.size(), 'p'));
        REQUIRE(atLimit.size() == kMaterialJsonMaxBytes);
        const Result<MaterialDefinition> result = parseMaterialJson(atLimit);
        CHECK(result.ok());
        CHECK(findCode(result.diagnostics, "unknown_key") != nullptr);
    }
}

TEST_CASE("Material format: 256 KiB of empty objects under an unknown key is decided in linear time",
          "[material][json]")
{
    // R3-H1: the callback parser took about 17 s for this file. Generous limit, see JsonGuardTests.
#ifdef NDEBUG
    constexpr double kSecondsLimit = 2.0;
#else
    constexpr double kSecondsLimit = 20.0;
#endif
    std::string text = minimalDocument().dump();
    text.insert(text.size() - 1, R"(,"zz":[{})");
    const std::string tail = "]}";
    text.resize(text.size() - 1); // without the closing brace
    while (text.size() + 3 + tail.size() <= kMaterialJsonMaxBytes)
        text += ",{}";
    text.append(kMaterialJsonMaxBytes - text.size() - tail.size(), ' ');
    text += tail;
    REQUIRE(text.size() == kMaterialJsonMaxBytes);

    const auto start = std::chrono::steady_clock::now();
    const Result<MaterialDefinition> result = parseMaterialJson(text);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    INFO("seconds: " << seconds);
    CHECK(seconds < kSecondsLimit);
    REQUIRE(result.ok());
    const Diagnostic* unknown = findCode(result.diagnostics, "unknown_key");
    REQUIRE(unknown != nullptr);
    CHECK(unknown->path == "/zz");
}

TEST_CASE("Material format: every valid material survives write, read and write byte for byte",
          "[material][json]")
{
    // R3-H2: random materials with many decimals; bands down to the 0.0001 m resolution. Whatever
    // validateMaterial() accepts, the writer writes, the reader loads and the second write equals
    // the first.
    std::mt19937 random(20261129u);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::uniform_real_distribution<float> length(0.0f, 100.0f);
    std::uniform_real_distribution<float> tile(kTextureTileSizeMinM, kTextureTileSizeMaxM);
    std::uniform_real_distribution<float> nearResolution(0.0f, 0.0004f);
    std::size_t accepted = 0;
    std::size_t narrowBandsAccepted = 0;
    std::size_t narrowBandsRejected = 0;
    for (int round = 0; round < 4000; ++round)
    {
        MaterialDefinition material = fullMaterial();
        for (float& value : material.absorption)
            value = unit(random);
        for (float& value : material.scattering)
            value = unit(random);
        material.texture->tileSizeM = tile(random);
        PlacementSpec& placement = material.placement;
        placement.rule = static_cast<PlacementRule>(random() % 8u);
        placement.heightFromM = length(random) * 0.5f;
        placement.heightToM = placement.heightFromM + (round % 2 == 0 ? nearResolution(random) : length(random) * 0.5f);
        placement.panelWidthM = length(random) * 0.1f;
        placement.panelHeightM = length(random) * 0.1f;
        placement.spacingM = length(random) * 0.1f;
        placement.sillM = length(random) * 0.05f;
        placement.cornerMarginM = length(random) * 0.05f;
        const bool narrowBand = placement.rule == PlacementRule::Band && round % 2 == 0;

        if (!material_format::validateMaterial(material).empty())
        {
            narrowBandsRejected += narrowBand ? 1u : 0u;
            continue;
        }
        ++accepted;
        narrowBandsAccepted += narrowBand ? 1u : 0u;
        const std::string written = writeMaterialJson(material);
        INFO(written);
        const Result<MaterialDefinition> parsed = parseMaterialJson(written);
        REQUIRE(parsed.ok());
        CHECK(writeMaterialJson(*parsed.value) == written);
    }
    CHECK(accepted >= 2000);
    CHECK(narrowBandsAccepted >= 20);
    CHECK(narrowBandsRejected >= 20);
}

TEST_CASE("Material format: a band thinner than 0.0001 m is rejected everywhere", "[material][json]")
{
    // R3-H2: 0 .. 0.00003 m would be written as 0.0 .. 0.0, which no reader accepts.
    MaterialDefinition material = fullMaterial();
    material.placement = PlacementSpec {};
    material.placement.rule = PlacementRule::Band;
    material.placement.heightFromM = 0.0f;
    material.placement.heightToM = 0.00003f;
    const std::vector<Diagnostic> errors = material_format::validateMaterial(material);
    REQUIRE(errors.size() == 1);
    CHECK(errors.front().code == "out_of_range");
    CHECK(errors.front().path == "/placement/heightToM");

    MaterialLibrary library;
    const Result<std::size_t> added = library.add(material, false);
    CHECK_FALSE(added.ok());
    CHECK(findCode(added.diagnostics, "out_of_range") != nullptr);

    nlohmann::json document = minimalDocument();
    document["placement"] = { { "rule", "band" }, { "heightFromM", 1.00001 }, { "heightToM", 1.00004 } };
    const Result<MaterialDefinition> parsed = parseMaterialJson(document.dump());
    CHECK_FALSE(parsed.ok());
    const Diagnostic* band = findCode(parsed.diagnostics, "out_of_range");
    REQUIRE(band != nullptr);
    CHECK(band->path == "/placement/heightToM");

    // One step of the resolution is enough.
    material.placement.heightToM = 0.0001f;
    CHECK(material_format::validateMaterial(material).empty());
    document["placement"]["heightToM"] = 1.0001;
    document["placement"]["heightFromM"] = 1.0;
    CHECK(parseMaterialJson(document.dump()).ok());
}

TEST_CASE("Material format: a newer version or another format is reported alone", "[material][json]")
{
    nlohmann::json document = minimalDocument();
    document["version"] = 2;
    document["id"] = "Not Valid";
    document["absorption"] = "loud";
    Result<MaterialDefinition> result = parseMaterialJson(document.dump());
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics.front().code == "newer_version");

    document["version"] = 1;
    document["format"] = "nowave-material-classes";
    result = parseMaterialJson(document.dump());
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics.front().code == "wrong_format");
}

TEST_CASE("Material format: several field errors are all reported", "[material][json]")
{
    nlohmann::json document = minimalDocument();
    document["id"] = "Bad Id";
    document["class"] = "lava";
    document["absorption"] = { 0.1, 0.1, 0.1, 0.1, 0.1, 2.0 };
    const Result<MaterialDefinition> result = parseMaterialJson(document.dump());
    CHECK_FALSE(result.ok());
    CHECK(errorCount(result.diagnostics) == 3);
    CHECK(findCode(result.diagnostics, "bad_id") != nullptr);
    CHECK(findCode(result.diagnostics, "unknown_value") != nullptr);
    CHECK(findCode(result.diagnostics, "out_of_range") != nullptr);
}

TEST_CASE("Material format: material ids follow the pattern and avoid device names", "[material][json]")
{
    const auto [id, valid] = GENERATE(table<const char*, bool>({
        { "brick_rough", true },
        { "a", true },
        { "0", true },
        { "brick-rough-2", true },
        { "con1", true },
        { "console", true },
        { "", false },
        { "A", false },
        { "brick rough", false },
        { "-brick", false },
        { "../x", false },
        { "x/y", false },
        { "x\\y", false },
        { "con", false },
        { "prn", false },
        { "aux", false },
        { "nul", false },
        { "com0", false },
        { "com1", false },
        { "com9", false },
        { "lpt0", false },
        { "lpt1", false },
        { "lpt9", false },
        { "Com1", false },
    }));
    INFO(id);
    CHECK(isValidMaterialId(id) == valid);
    CHECK(isValidMaterialId(std::string(63, 'a')));
    CHECK_FALSE(isValidMaterialId(std::string(64, 'a')));
    CHECK_FALSE(isValidMaterialId(std::string_view("ab\0c", 4)));
}

TEST_CASE("Material format: key tables of the enums", "[material][json]")
{
    const std::array<std::string_view, kMaterialClassCount> classKeys {
        "concrete", "masonry", "plaster", "stone", "ceramic", "glass", "metal", "wood_solid", "wood_panel",
        "gypsum_board", "resilient_floor", "carpet", "textile_curtain", "upholstery", "porous_absorber",
        "ceiling_absorber", "audience", "generic"
    };
    for (int i = 0; i < kMaterialClassCount; ++i)
    {
        const auto materialClass = static_cast<MaterialClass>(i);
        CHECK(toKey(materialClass) == classKeys[static_cast<std::size_t>(i)]);
        CHECK(materialClassFromKey(classKeys[static_cast<std::size_t>(i)]) == materialClass);
    }
    CHECK(toKey(static_cast<MaterialClass>(18)).empty());
    CHECK(toKey(static_cast<MaterialClass>(-1)).empty());
    CHECK_FALSE(materialClassFromKey("Concrete").has_value());
    CHECK_FALSE(materialClassFromKey("").has_value());

    const std::array<std::string_view, 11> textureKeys { "neutral", "stone", "glass", "brick",
        "wood", "curtain", "mineral_wool", "concrete", "carpet", "plaster", "ceiling_tile" };
    for (int i = 0; i < 11; ++i)
    {
        const auto texture = static_cast<SurfaceTexture>(i);
        CHECK(toKey(texture) == textureKeys[static_cast<std::size_t>(i)]);
        CHECK(surfaceTextureFromKey(textureKeys[static_cast<std::size_t>(i)]) == texture);
    }
    CHECK(toKey(static_cast<SurfaceTexture>(11)).empty());

    const std::array<std::string_view, 8> ruleKeys { "fill", "scatter", "band", "panels", "openings",
        "grid", "central", "perimeter" };
    for (int i = 0; i < 8; ++i)
    {
        const auto rule = static_cast<PlacementRule>(i);
        CHECK(toKey(rule) == ruleKeys[static_cast<std::size_t>(i)]);
        CHECK(placementRuleFromKey(ruleKeys[static_cast<std::size_t>(i)]) == rule);
    }
    CHECK(toKey(static_cast<PlacementRule>(8)).empty());

    CHECK(toKey(OpeningKind::Window) == "window");
    CHECK(toKey(OpeningKind::Door) == "door");
    CHECK(openingKindFromKey("door") == OpeningKind::Door);
    CHECK_FALSE(openingKindFromKey("gate").has_value());

    CHECK(toKey(SurfaceMask::Wall) == "wall");
    CHECK(toKey(SurfaceMask::Floor) == "floor");
    CHECK(toKey(SurfaceMask::Ceiling) == "ceiling");
    CHECK(toKey(SurfaceMask::Furniture) == "furniture");
    CHECK(toKey(static_cast<SurfaceMask>(3)).empty());
    CHECK(surfaceFromKey("ceiling") == SurfaceMask::Ceiling);
    CHECK_FALSE(surfaceFromKey("walls").has_value());

    CHECK(toKey(Provenance::Literature) == "literature");
    CHECK(toKey(Provenance::Estimated) == "estimated");
    CHECK(toKey(Provenance::User) == "user");
    CHECK(provenanceFromKey("estimated") == Provenance::Estimated);
    CHECK_FALSE(provenanceFromKey("measured").has_value());
}
