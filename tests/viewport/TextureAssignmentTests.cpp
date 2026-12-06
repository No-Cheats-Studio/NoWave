// Tests of src/viewport/TextureAssignment.h (P4-04): which material gets which texture layer, tile
// size and tint (phase-4 plan 3.4; built-in materials of core/resources/materials).

#include "viewport/TextureAssignment.h"

#include <nowave/material/MaterialDefinition.h>
#include <nowave/material/MaterialLibrary.h>

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using nowave::AcousticMaterial;
using nowave::MaterialDefinition;
using nowave::MaterialLibrary;
using nowave::SurfaceTexture;
using nowave::viewport::SurfaceLook;
using nowave::viewport::TextureAssignment;

const MaterialDefinition& builtIn(std::string_view id)
{
    const MaterialDefinition* definition = MaterialLibrary::builtIn().find(id);
    REQUIRE(definition != nullptr);
    return *definition;
}

/** Colour map file of a built-in material's own reference (asset names are curated, P4-03b). */
std::string fileOf(std::string_view id)
{
    const MaterialDefinition& definition = builtIn(id);
    REQUIRE(definition.texture.has_value());
    return definition.texture->asset + "_color.jpg";
}

AcousticMaterial imported(SurfaceTexture style)
{
    AcousticMaterial material;
    material.name = "Imported.001";
    material.texture = style; // id stays empty, like an OBJ/FBX or C API material
    return material;
}

bool isFlat(const SurfaceLook& look, SurfaceTexture style)
{
    return look.layer < 0.0f && look.tint == TextureAssignment::styleColour(style);
}
} // namespace

TEST_CASE("Texture assignment: every built-in material with a reference gets the layer of its colour map", "[viewport][textures]")
{
    const MaterialLibrary& library = MaterialLibrary::builtIn();
    TextureAssignment textures(library);

    std::size_t withTexture = 0;
    std::set<std::string> assets;
    for (std::size_t i = 0; i < library.size(); ++i)
    {
        const MaterialDefinition& definition = library.at(i);
        CAPTURE(definition.id);
        const SurfaceLook look = textures.look(definition.toAcoustic());
        if (!definition.texture)
            continue;
        ++withTexture;
        assets.insert(definition.texture->asset);
        REQUIRE(look.layer >= 0.0f);
        const auto layer = static_cast<std::size_t>(look.layer);
        REQUIRE(layer < textures.layers().size());
        CHECK(textures.layers()[layer] == definition.texture->asset + "_color.jpg");
        CHECK(look.tileSizeM == definition.texture->tileSizeM); // taken over unchanged
        const float gain = TextureAssignment::displayGain(definition.texture->asset);
        CHECK(look.tint == glm::vec4(gain, gain, gain, 1.0f));  // opaque, the map times its display gain
    }
    CHECK(withTexture >= 15);
    // One layer per distinct asset, nothing else (the stand-in of audience shares upholstery's).
    CHECK(textures.layers().size() == assets.size());
    CHECK(textures.layers().size() <= TextureAssignment::kMaxLayers);
}

TEST_CASE("Texture assignment: equal assets share a layer, layers follow the first use", "[viewport][textures]")
{
    TextureAssignment textures;
    const SurfaceLook plaster = textures.look(builtIn("plaster").toAcoustic());
    const SurfaceLook brick = textures.look(builtIn("brick_rough").toAcoustic());
    CHECK(plaster.layer == 0.0f);
    CHECK(brick.layer == 1.0f);
    CHECK(textures.look(builtIn("plaster").toAcoustic()).layer == 0.0f);
    CHECK(textures.layers() == std::vector<std::string> { fileOf("plaster"), fileOf("brick_rough") });

    SECTION("two materials with the same asset")
    {
        MaterialLibrary library;
        for (const char* id : { "p404_a", "p404_b" })
        {
            MaterialDefinition definition = builtIn("plaster");
            definition.id = id;
            definition.provenance = nowave::Provenance::User;
            definition.texture->source = "user";
            definition.texture->asset = "SharedAsset";
            definition.texture->tileSizeM = id[5] == 'a' ? 0.5f : 2.0f;
            const auto added = library.add(definition);
            INFO((added.diagnostics.empty() ? std::string() : added.diagnostics.front().message));
            REQUIRE(added.ok());
        }
        TextureAssignment shared(library);
        const SurfaceLook a = shared.look(library.find("p404_a")->toAcoustic());
        const SurfaceLook b = shared.look(library.find("p404_b")->toAcoustic());
        CHECK(a.layer == 0.0f);
        CHECK(b.layer == 0.0f);
        CHECK(a.tileSizeM == 0.5f); // the tile size stays per material
        CHECK(b.tileSizeM == 2.0f);
        CHECK(shared.layers() == std::vector<std::string> { "SharedAsset_color.jpg" });
    }
}

TEST_CASE("Texture assignment: fallback table of P4-03b for the materials without a reference", "[viewport][textures]")
{
    // docs/release-1-0/phase-4-texturen.md "Rueckfalltabelle" (A12: the material JSON stays null).
    const glm::vec4 glassTint(0.62f, 0.78f, 0.86f, 0.55f);
    const glm::vec4 linoleumTint(0.42f, 0.39f, 0.38f, 1.0f);
    TextureAssignment textures;

    // Glass never has a texture: light blue, translucent.
    for (const char* id : { "glass_window", "glass_double" })
    {
        CAPTURE(id);
        CHECK(builtIn(id).viewportStyle == SurfaceTexture::Glass);
        const SurfaceLook glass = textures.look(builtIn(id).toAcoustic());
        CHECK(glass.layer < 0.0f);
        CHECK(glass.tileSizeM == 1.0f);
        CHECK(glass.tint == glassTint);
        CHECK(glass.tint.a == TextureAssignment::kGlassAlpha);
    }
    // Imported glass looks the same as the built-in glass.
    CHECK(TextureAssignment::styleColour(SurfaceTexture::Glass) == glassTint);
    CHECK(textures.layers().empty());

    // The table applies while the material JSON has no reference (A12).
    REQUIRE_FALSE(builtIn("linoleum").texture.has_value());
    REQUIRE_FALSE(builtIn("audience").texture.has_value());

    // Linoleum: a flat tone (decided: it stays a flat colour), not its style colour.
    const SurfaceLook linoleum = textures.look(builtIn("linoleum").toAcoustic());
    CHECK(linoleum.layer < 0.0f);
    CHECK(linoleum.tileSizeM == 1.0f);
    CHECK(linoleum.tint == linoleumTint);
    CHECK(textures.layers().empty());

    // Audience: the layer of upholstery (seat fabric), tile 0.5 m, white.
    const SurfaceLook audience = textures.look(builtIn("audience").toAcoustic());
    const SurfaceLook upholstery = textures.look(builtIn("upholstery").toAcoustic());
    CHECK(audience.layer == 0.0f);
    CHECK(audience.layer == upholstery.layer); // one asset, one layer
    CHECK(audience.tileSizeM == 0.5f);
    CHECK(audience.tint == glm::vec4(1.0f));
    CHECK(textures.layers() == std::vector<std::string> { fileOf("upholstery") });

    SECTION("without the stand-in's map the audience gets its flat style colour")
    {
        TextureAssignment none(MaterialLibrary::builtIn(), [](std::string_view) { return false; });
        CHECK(isFlat(none.look(builtIn("audience").toAcoustic()), builtIn("audience").viewportStyle));
        CHECK(none.look(builtIn("linoleum").toAcoustic()).tint == linoleumTint);
        CHECK(none.layers().empty());
    }
    // A user material cannot take a table id (built-in ids are reserved, MaterialLibrary::add).
}

TEST_CASE("Texture assignment: only Marble006 is shown brighter (P5-12), every other map keeps tint 1", "[viewport][textures]")
{
    const MaterialLibrary& library = MaterialLibrary::builtIn();
    TextureAssignment textures(library);
    std::size_t marble = 0, others = 0;
    for (std::size_t i = 0; i < library.size(); ++i)
    {
        const MaterialDefinition& definition = library.at(i);
        if (!definition.texture || definition.texture->asset.empty() || definition.toAcoustic().texture == SurfaceTexture::Glass)
            continue;
        CAPTURE(definition.id, definition.texture->asset);
        const SurfaceLook look = textures.look(definition.toAcoustic());
        REQUIRE(look.layer >= 0.0f);
        if (definition.texture->asset == "Marble006")
        {
            ++marble;
            CHECK(look.tint.r > 1.0f);
            CHECK(look.tint == glm::vec4(look.tint.r, look.tint.r, look.tint.r, 1.0f)); // grey: the hue stays
        }
        else
        {
            ++others;
            CHECK(look.tint == glm::vec4(1.0f));
        }
    }
    CHECK(marble >= 1);
    CHECK(others >= 10);

    // The gain lifts the nearly black map (mean 0.10) to a floor that stands out from the background
    // (>= 3:1 in the image 05 of the Glass Atrium, measured in docs/release-1-0/screens/phase-5/entwurf/bild-*),
    // without washing the veins out entirely: between 3 and 5.
    const float gain = TextureAssignment::displayGain("Marble006");
    CHECK(gain >= 3.0f);
    CHECK(gain <= 5.0f);
    CHECK(TextureAssignment::displayGain("Wood066") == 1.0f);
    CHECK(TextureAssignment::displayGain("marble006") == 1.0f); // asset names are exact
    CHECK(TextureAssignment::displayGain("") == 1.0f);
}

TEST_CASE("Texture assignment: glass with a reference stays tinted, other materials get the flat style colour", "[viewport][textures]")
{
    TextureAssignment textures;

    SECTION("glass is never textured")
    {
        AcousticMaterial glass = builtIn("plaster").toAcoustic(); // has a reference
        glass.texture = SurfaceTexture::Glass;
        CHECK(isFlat(textures.look(glass), SurfaceTexture::Glass));
        CHECK(textures.layers().empty());
    }
    SECTION("imported materials (no id) get their style colour")
    {
        for (const auto style : { SurfaceTexture::Neutral, SurfaceTexture::Brick, SurfaceTexture::Wood,
                                  SurfaceTexture::CeilingTile })
            CHECK(isFlat(textures.look(imported(style)), style));
        CHECK(textures.layers().empty());
    }
    SECTION("an unknown id gets its style colour")
    {
        AcousticMaterial material = imported(SurfaceTexture::Concrete);
        material.id = "not_a_library_material";
        CHECK(isFlat(textures.look(material), SurfaceTexture::Concrete));
    }
    SECTION("styles outside the enum get the Neutral colour")
    {
        CHECK(isFlat(textures.look(imported(static_cast<SurfaceTexture>(11))), SurfaceTexture::Neutral));
        CHECK(isFlat(textures.look(imported(static_cast<SurfaceTexture>(-1))), SurfaceTexture::Neutral));
    }
    SECTION("every style colour is opaque except glass")
    {
        for (int style = 0; style <= 10; ++style)
        {
            CAPTURE(style);
            const auto colour = TextureAssignment::styleColour(static_cast<SurfaceTexture>(style));
            CHECK(colour.a == (style == static_cast<int>(SurfaceTexture::Glass) ? 0.55f : 1.0f));
        }
    }
}

TEST_CASE("Texture assignment: maps that are not available give flat colours and no layer", "[viewport][textures]")
{
    const std::string brickFile = fileOf("brick_rough");
    std::vector<std::string> asked;
    TextureAssignment textures(MaterialLibrary::builtIn(),
                               [&asked, &brickFile](std::string_view file)
                               {
                                   asked.emplace_back(file);
                                   return file != brickFile; // e.g. a decode failure
                               });
    const SurfaceLook brick = textures.look(builtIn("brick_rough").toAcoustic());
    CHECK(isFlat(brick, SurfaceTexture::Brick));
    CHECK(brick.tileSizeM == 1.0f);
    const SurfaceLook plaster = textures.look(builtIn("plaster").toAcoustic());
    CHECK(plaster.layer == 0.0f); // the unavailable map took no layer
    CHECK(isFlat(textures.look(builtIn("brick_rough").toAcoustic()), SurfaceTexture::Brick));
    CHECK(textures.layers() == std::vector<std::string> { fileOf("plaster") });
    CHECK(asked == std::vector<std::string> { brickFile, fileOf("plaster") }); // once per asset

    SECTION("nothing available (nowave-cli embeds no maps): every built-in material is flat")
    {
        const MaterialLibrary& library = MaterialLibrary::builtIn();
        TextureAssignment none(library, [](std::string_view) { return false; });
        for (std::size_t i = 0; i < library.size(); ++i)
        {
            const MaterialDefinition& definition = library.at(i);
            CAPTURE(definition.id);
            const SurfaceLook look = none.look(definition.toAcoustic());
            CHECK(look.layer < 0.0f);
            if (definition.id != "linoleum") // the table's flat tone, see above
                CHECK(isFlat(look, definition.viewportStyle));
        }
        CHECK(none.layers().empty());
    }
}

TEST_CASE("Texture assignment: at most kMaxLayers layers, further assets are flat", "[viewport][textures]")
{
    MaterialLibrary library;
    std::vector<AcousticMaterial> materials;
    for (std::size_t i = 0; i < TextureAssignment::kMaxLayers + 2; ++i)
    {
        MaterialDefinition definition = builtIn("plaster");
        definition.id = "p404_layer_" + std::to_string(i);
        definition.provenance = nowave::Provenance::User;
        definition.texture->source = "user";
        definition.texture->asset = "UserAsset" + std::to_string(i);
        const auto added = library.add(definition);
        INFO((added.diagnostics.empty() ? std::string() : added.diagnostics.front().message));
        REQUIRE(added.ok());
        materials.push_back(definition.toAcoustic());
    }

    TextureAssignment textures(library);
    for (std::size_t i = 0; i < materials.size(); ++i)
    {
        CAPTURE(i);
        const SurfaceLook look = textures.look(materials[i]);
        if (i < TextureAssignment::kMaxLayers)
            CHECK(look.layer == static_cast<float>(i));
        else
            CHECK(isFlat(look, SurfaceTexture::Plaster));
    }
    CHECK(textures.layers().size() == TextureAssignment::kMaxLayers);
    // An asset that already has a layer still gets it when the array is full.
    CHECK(textures.look(materials[3]).layer == 3.0f);
}
