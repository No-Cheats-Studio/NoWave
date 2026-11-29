// [material][data] (phase-2 P2-03): the 24 built-in materials, the 18 classes and the reference
// list under core/resources. Checked: counts, ids, value ranges, references, class table, canonical
// form of every file, a spot check against the source table (Vorlaender 2008 via pyroomacoustics
// 021a666), name matching of imported materials and the texture references.
#include <nowave/material/MaterialJson.h>
#include <nowave/material/MaterialLibrary.h>

#include "material/MaterialFormat.h"

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using namespace nowave;

namespace
{
std::string readFile(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

std::filesystem::path resourceDirectory()
{
    return std::filesystem::path(NOWAVE_RESOURCE_DIR);
}

/** The ids of the reference list (material-references.json). */
std::set<std::string> referenceIds()
{
    const nlohmann::json document = nlohmann::json::parse(readFile(resourceDirectory() / "material-references.json"));
    std::set<std::string> ids;
    for (const nlohmann::json& entry : document.at("references"))
        ids.insert(entry.at("id").get<std::string>());
    return ids;
}

std::vector<MaterialDefinition> allMaterials()
{
    const MaterialLibrary& library = MaterialLibrary::builtIn();
    std::vector<MaterialDefinition> materials;
    for (std::size_t i = 0; i < library.size(); ++i)
        materials.push_back(library.at(i));
    return materials;
}

const MaterialDefinition& byId(std::string_view id)
{
    const MaterialDefinition* material = MaterialLibrary::builtIn().find(id);
    REQUIRE(material != nullptr);
    return *material;
}

bool bandsEqual(const BandValues& values, const std::array<float, kBandCount>& expected)
{
    for (std::size_t i = 0; i < kBandCount; ++i)
        if (values[i] != expected[i])
            return false;
    return true;
}
} // namespace

TEST_CASE("Material data: count, ids and diagnostics", "[material][data]")
{
    const MaterialLibrary& library = MaterialLibrary::builtIn();
    CHECK(library.size() >= 20u);
    CHECK(library.size() <= 30u);
    CHECK(library.size() == 24u);
    CHECK(MaterialLibrary::builtInDiagnostics().empty());

    // Ids are unique and equal the file names under core/resources/materials.
    std::set<std::string> ids;
    for (const MaterialDefinition& material : allMaterials())
        CHECK(ids.insert(material.id).second);
    std::set<std::string> fileIds;
    for (const auto& entry : std::filesystem::directory_iterator(resourceDirectory() / "materials"))
        if (entry.path().extension() == ".json")
            fileIds.insert(entry.path().stem().string());
    CHECK(ids == fileIds);
}

TEST_CASE("Material data: value ranges and file parsing without warnings", "[material][data]")
{
    for (const auto& entry : std::filesystem::directory_iterator(resourceDirectory() / "materials"))
    {
        if (entry.path().extension() != ".json")
            continue;
        INFO(entry.path().filename().string());
        const Result<MaterialDefinition> parsed = parseMaterialJson(readFile(entry.path()));
        CHECK(parsed.ok());
        CHECK(parsed.diagnostics.empty()); // not even a warning
    }
    for (const MaterialDefinition& material : allMaterials())
    {
        INFO(material.id);
        for (std::size_t band = 0; band < kBandCount; ++band)
        {
            CHECK(material.absorption[band] >= 0.01f);
            CHECK(material.absorption[band] <= 1.0f);
            CHECK(material.scattering[band] >= 0.01f);
            CHECK(material.scattering[band] <= 0.99f);
        }
        CHECK(material.provenance == Provenance::Literature);
        CHECK(!material.references.empty());
        CHECK(material.surfaces != 0);
    }
}

TEST_CASE("Material data: every reference resolves in material-references.json", "[material][data]")
{
    const std::set<std::string> ids = referenceIds();
    CHECK(ids.size() == 4u);
    for (const char* expected : { "vorlaender2008", "pyroomacoustics", "christensen-rindel2005", "nowave-estimate" })
        CHECK(ids.count(expected) == 1u);

    for (const MaterialDefinition& material : allMaterials())
    {
        INFO(material.id);
        for (const LiteratureReference& reference : material.references)
        {
            INFO(reference.source);
            CHECK(ids.count(reference.source) == 1u);
        }
    }

    // The licence data of pyroomacoustics (decision E7) is part of the list.
    const nlohmann::json document = nlohmann::json::parse(readFile(resourceDirectory() / "material-references.json"));
    bool found = false;
    for (const nlohmann::json& entry : document.at("references"))
        if (entry.at("id") == "pyroomacoustics")
        {
            found = true;
            const std::string note = entry.at("note").get<std::string>();
            CHECK(note.find("1249f0cfdcd4598cf98ec9be05230f910e53aa1da4861d7fe3f88de23a24e0e0") != std::string::npos);
            CHECK(note.find("MIT") != std::string::npos);
            CHECK(entry.at("url").get<std::string>().find("021a666077f4dce8149492d8c704ffcafd0327d2") != std::string::npos);
        }
    CHECK(found);
}

TEST_CASE("Material data: the class table has all 18 classes, complete and from data", "[material][data]")
{
    const material_format::ClassTable& table = material_format::builtInClassTable();
    CHECK(table.diagnostics.empty());
    CHECK(kMaterialClassCount == 18);

    const std::set<std::string> ids = referenceIds();
    for (int32_t index = 0; index < kMaterialClassCount; ++index)
    {
        const MaterialClass materialClass = static_cast<MaterialClass>(index);
        INFO(std::string(toKey(materialClass)));
        CHECK(table.fromData[static_cast<std::size_t>(index)]);
        const MaterialClassDefaults& defaults = table[materialClass];
        for (std::size_t band = 0; band < kBandCount; ++band)
        {
            CHECK(defaults.absorption[band] >= 0.01f);
            CHECK(defaults.absorption[band] <= 1.0f);
            CHECK(defaults.scatteringFloor[band] >= 0.01f);
            CHECK(defaults.scatteringFloor[band] <= defaults.scatteringCeiling[band]);
            CHECK(defaults.scatteringCeiling[band] <= 1.0f);
        }
        CHECK(defaults.tileSizeM >= kTextureTileSizeMinM);
        CHECK(defaults.tileSizeM <= kTextureTileSizeMaxM);
        CHECK(defaults.displacementDepthM >= 0.0f);
        // Every class has materials of its own class or is a catch-all (generic has none).
    }

    // Every class entry names its sources, and every source is in the list.
    const nlohmann::json document = nlohmann::json::parse(readFile(resourceDirectory() / "material-classes.json"));
    CHECK(document.at("classes").size() == 18u);
    for (const nlohmann::json& entry : document.at("classes"))
    {
        INFO(entry.at("class").get<std::string>());
        CHECK(!entry.at("references").empty());
        CHECK(!entry.at("note").get<std::string>().empty());
        for (const nlohmann::json& reference : entry.at("references"))
            CHECK(ids.count(reference.at("source").get<std::string>()) == 1u);
    }

    // Every material of a class lies at or above the class scattering floor.
    for (const MaterialDefinition& material : allMaterials())
    {
        INFO(material.id);
        const MaterialClassDefaults& defaults = table[material.materialClass];
        for (std::size_t band = 0; band < kBandCount; ++band)
        {
            CHECK(material.scattering[band] >= defaults.scatteringFloor[band]);
            CHECK(material.scattering[band] <= defaults.scatteringCeiling[band]);
        }
    }
}

TEST_CASE("Material data: every file is canonical", "[material][data]")
{
    for (const auto& entry : std::filesystem::directory_iterator(resourceDirectory() / "materials"))
    {
        if (entry.path().extension() != ".json")
            continue;
        INFO(entry.path().filename().string());
        const std::string bytes = readFile(entry.path());
        const Result<MaterialDefinition> parsed = parseMaterialJson(bytes);
        REQUIRE(parsed.ok());
        CHECK(writeMaterialJson(*parsed.value) == bytes);
    }
}

TEST_CASE("Material data: spot check against the source table (pyroomacoustics 021a666)", "[material][data]")
{
    // The six source values stand verbatim here (first six bands of the keys rough_concrete,
    // ceiling_fissured_tile and carpet_tufted_9.5mm).
    CHECK(bandsEqual(byId("concrete_rough").absorption, { 0.02f, 0.03f, 0.03f, 0.03f, 0.04f, 0.07f }));
    CHECK(bandsEqual(byId("ceiling_tile").absorption, { 0.49f, 0.53f, 0.53f, 0.75f, 0.92f, 0.99f }));
    CHECK(bandsEqual(byId("carpet_thick").absorption, { 0.1f, 0.4f, 0.62f, 0.7f, 0.63f, 0.88f }));
    // The audience scattering comes from the source table (theatre_audience), first six bands.
    CHECK(bandsEqual(byId("audience").scattering, { 0.3f, 0.5f, 0.6f, 0.6f, 0.7f, 0.7f }));
    // No source entry for metal: stand-in hard_surface (A9), same values as plaster.
    CHECK(byId("metal").absorption == byId("plaster").absorption);
    CHECK(byId("metal").references.front().note.find("stand-in") != std::string::npos);
}

TEST_CASE("Material data: name matching of imported materials", "[material][data]")
{
    const MaterialLibrary& library = MaterialLibrary::builtIn();
    const auto idOf = [&library](std::string_view name) -> std::string
    {
        const MaterialDefinition* match = library.match(name);
        return match != nullptr ? match->id : std::string("<none>");
    };
    CHECK(idOf("Oak_Floor.001") == "wood_panel");
    CHECK(idOf("CONCRETE_wall") == "concrete_rough");
    CHECK(idOf("Mineral Wool Wall") == "mineral_wool");
    CHECK(idOf("CeilingTile_A") == "ceiling_tile");
    CHECK(idOf("Bathroom_Tile") == "ceramic_tiles");
    CHECK(idOf("Window.002") == "glass_window");
    CHECK(idOf("linoleum") == "linoleum");
    CHECK(idOf("Mysterious_Surface") == "<none>");
    // Exact id, any case.
    CHECK(idOf("BRICK_PAINTED") == "brick_painted");
    // limestone beats the stone group (priority 45 over 20).
    CHECK(idOf("Limestone_Wall") == "limestone");
    CHECK(idOf("Marble_Floor") == "marble");
}

TEST_CASE("Material data: placement rules of the plan (step 5)", "[material][data]")
{
    CHECK(byId("glass_window").placement.rule == PlacementRule::Openings);
    CHECK(byId("glass_window").placement.opening == OpeningKind::Window);
    CHECK(byId("glass_double").placement.rule == PlacementRule::Openings);
    CHECK(byId("solid_wood").placement.rule == PlacementRule::Openings);
    CHECK(byId("solid_wood").placement.opening == OpeningKind::Door);
    CHECK(byId("solid_wood").surfaces == (SurfaceMask::Wall | SurfaceMask::Furniture));
    CHECK(byId("curtain_heavy").placement.rule == PlacementRule::Panels);
    CHECK(byId("curtain_light").placement.rule == PlacementRule::Panels);
    CHECK(byId("mineral_wool").placement.rule == PlacementRule::Panels);
    CHECK(byId("wood_panel").placement.rule == PlacementRule::Band);
    CHECK(byId("wood_panel").placement.heightFromM == 0.0f);
    CHECK(byId("wood_panel").placement.heightToM == 1.0f);
    CHECK(byId("carpet_thin").placement.rule == PlacementRule::Central);
    CHECK(byId("carpet_thick").placement.rule == PlacementRule::Central);
    CHECK(byId("ceiling_tile").placement.rule == PlacementRule::Grid);

    // The furniture catalog uses these materials: all must allow furniture.
    for (const char* id : { "solid_wood", "wood_panel", "upholstery", "audience", "metal", "glass_window", "mineral_wool" })
    {
        INFO(id);
        CHECK((byId(id).surfaces & SurfaceMask::Furniture) != 0);
    }
}

TEST_CASE("Material data: texture references", "[material][data]")
{
    std::size_t withTexture = 0;
    for (const MaterialDefinition& material : allMaterials())
    {
        INFO(material.id);
        if (!material.texture)
            continue;
        ++withTexture;
        const TextureReference& texture = *material.texture;
        CHECK((texture.source == "ambientCG" || texture.source == "PolyHaven"));
        CHECK(texture.license == "CC0-1.0");
        const std::string host =
            texture.source == "ambientCG" ? "https://ambientcg.com/" : "https://polyhaven.com/";
        CHECK(texture.url.rfind(host, 0) == 0);
        CHECK(texture.url.find(texture.asset) != std::string::npos);
        CHECK(texture.tileSizeM >= kTextureTileSizeMinM);
        CHECK(texture.tileSizeM <= kTextureTileSizeMaxM);
    }
    // Materials without a verifiable candidate stay null (A12).
    CHECK(withTexture >= 15u);
    CHECK(withTexture < 24u);
    for (const char* id : { "glass_window", "glass_double", "linoleum", "audience" })
        CHECK(!byId(id).texture.has_value());
}
