// Material classes (P2-02): keys, the built-in fallback defaults and the class table
// material-classes.json (format "nowave-material-classes" v1, see MaterialFormat.h).
#include <nowave/material/MaterialClass.h>
#include <nowave/material/PbrEstimator.h>

#include "material/JsonGuard.h"
#include "material/MaterialFormat.h"
#include "material_tables.h"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>

namespace nowave
{
namespace
{
// Index = enum value (fixed, see MaterialClass.h).
constexpr std::array<std::string_view, kMaterialClassCount> kClassKeys { "concrete", "masonry", "plaster", "stone",
    "ceramic", "glass", "metal", "wood_solid", "wood_panel", "gypsum_board", "resilient_floor", "carpet",
    "textile_curtain", "upholstery", "porous_absorber", "ceiling_absorber", "audience", "generic" };
} // namespace

std::string_view toKey(MaterialClass materialClass) noexcept
{
    const auto index = static_cast<long long>(materialClass);
    if (index < 0 || index >= kMaterialClassCount)
        return {};
    return kClassKeys[static_cast<std::size_t>(index)];
}

std::optional<MaterialClass> materialClassFromKey(std::string_view key) noexcept
{
    for (std::size_t i = 0; i < kClassKeys.size(); ++i)
        if (kClassKeys[i] == key)
            return static_cast<MaterialClass>(i);
    return std::nullopt;
}
} // namespace nowave

namespace nowave::material_format
{
namespace guard = json_guard;
using nlohmann::json;

namespace
{
constexpr std::size_t kClassTableMaxBytes = 4 * kMaterialJsonMaxBytes;
constexpr std::size_t kClassTableMaxEntries = 4 * static_cast<std::size_t>(kMaterialClassCount);
constexpr std::string_view kClassTableFileName = "material-classes.json";

std::size_t errorCount(const std::vector<Diagnostic>& diagnostics) noexcept
{
    std::size_t count = 0;
    for (const Diagnostic& diagnostic : diagnostics)
        count += diagnostic.severity == Diagnostic::Severity::Error ? 1u : 0u;
    return count;
}

std::size_t indexOf(MaterialClass materialClass) noexcept
{
    const auto index = static_cast<long long>(materialClass);
    if (index < 0 || index >= kMaterialClassCount)
        return static_cast<std::size_t>(MaterialClass::Generic);
    return static_cast<std::size_t>(index);
}

BandValues uniform(float value) noexcept
{
    return { value, value, value, value, value, value };
}

PlacementSpec placementOf(PlacementRule rule)
{
    PlacementSpec placement;
    placement.rule = rule;
    return placement;
}

MaterialClassDefaults classDefaults(float low, float mid, float high, float scatteringFloor, float depthM,
                                    float tileM, SurfaceTexture style, PlacementSpec placement)
{
    MaterialClassDefaults defaults;
    defaults.absorption = bandAbsorptionFromLowMidHigh(low, mid, high);
    defaults.scatteringFloor = uniform(scatteringFloor);
    defaults.scatteringCeiling = uniform(1.0f);
    defaults.displacementDepthM = depthM;
    defaults.tileSizeM = tileM;
    defaults.viewportStyle = style;
    defaults.placement = std::move(placement);
    return defaults;
}

/**
 * Fallback defaults, used where material-classes.json has no valid entry for a class. Absorption
 * of the former built-in materials (three bands expanded by rule A2) or rough estimates; the
 * literature values come with the class table (P2-03).
 */
std::array<MaterialClassDefaults, kMaterialClassCount> makeFallbacks()
{
    using enum SurfaceTexture;
    PlacementSpec band = placementOf(PlacementRule::Band);
    band.heightFromM = 0.0f;
    band.heightToM = 1.2f;
    PlacementSpec windows = placementOf(PlacementRule::Openings);
    windows.opening = OpeningKind::Window;
    windows.panelWidthM = 1.2f;
    windows.panelHeightM = 1.4f;
    windows.sillM = 0.9f;
    windows.cornerMarginM = 0.3f;
    PlacementSpec curtains = placementOf(PlacementRule::Panels);
    curtains.heightFromM = 0.0f;
    curtains.panelWidthM = 1.5f;
    curtains.panelHeightM = 2.4f;
    curtains.spacingM = 1.0f;
    PlacementSpec absorbers = placementOf(PlacementRule::Panels);
    absorbers.heightFromM = 1.0f;
    absorbers.panelWidthM = 1.2f;
    absorbers.panelHeightM = 0.6f;
    absorbers.spacingM = 0.6f;
    PlacementSpec scatter = placementOf(PlacementRule::Scatter);
    scatter.clusterCells = 4;
    PlacementSpec grid = placementOf(PlacementRule::Grid);
    grid.gridPeriod = 2;
    const PlacementSpec fill = placementOf(PlacementRule::Fill);
    const PlacementSpec central = placementOf(PlacementRule::Central);

    std::array<MaterialClassDefaults, kMaterialClassCount> table {};
    const auto set = [&table](MaterialClass materialClass, MaterialClassDefaults defaults)
    { table[static_cast<std::size_t>(materialClass)] = std::move(defaults); };
    set(MaterialClass::Concrete, classDefaults(0.01f, 0.02f, 0.02f, 0.10f, 0.005f, 2.0f, Concrete, fill));
    set(MaterialClass::Masonry, classDefaults(0.03f, 0.04f, 0.07f, 0.10f, 0.01f, 1.5f, Brick, fill));
    set(MaterialClass::Plaster, classDefaults(0.14f, 0.06f, 0.05f, 0.05f, 0.002f, 1.0f, Plaster, fill));
    set(MaterialClass::Stone, classDefaults(0.01f, 0.01f, 0.02f, 0.05f, 0.005f, 1.0f, Stone, fill));
    set(MaterialClass::Ceramic, classDefaults(0.01f, 0.01f, 0.02f, 0.05f, 0.002f, 0.6f, Stone, fill));
    set(MaterialClass::Glass, classDefaults(0.15f, 0.06f, 0.03f, 0.05f, 0.0f, 1.0f, Glass, windows));
    set(MaterialClass::Metal, classDefaults(0.04f, 0.03f, 0.02f, 0.05f, 0.001f, 1.0f, Neutral, fill));
    set(MaterialClass::WoodSolid, classDefaults(0.12f, 0.10f, 0.09f, 0.10f, 0.003f, 1.0f, Wood, fill));
    set(MaterialClass::WoodPanel, classDefaults(0.25f, 0.12f, 0.08f, 0.10f, 0.003f, 1.0f, Wood, band));
    set(MaterialClass::GypsumBoard, classDefaults(0.25f, 0.08f, 0.06f, 0.05f, 0.001f, 1.2f, Plaster, fill));
    set(MaterialClass::ResilientFloor, classDefaults(0.02f, 0.03f, 0.04f, 0.05f, 0.001f, 1.0f, Neutral, fill));
    set(MaterialClass::Carpet, classDefaults(0.05f, 0.25f, 0.60f, 0.10f, 0.005f, 1.0f, Carpet, central));
    set(MaterialClass::TextileCurtain, classDefaults(0.14f, 0.55f, 0.70f, 0.15f, 0.05f, 1.0f, Curtain, curtains));
    set(MaterialClass::Upholstery, classDefaults(0.30f, 0.60f, 0.70f, 0.30f, 0.02f, 0.5f, Curtain, scatter));
    set(MaterialClass::PorousAbsorber, classDefaults(0.45f, 0.95f, 0.97f, 0.10f, 0.01f, 1.2f, MineralWool, absorbers));
    set(MaterialClass::CeilingAbsorber, classDefaults(0.30f, 0.70f, 0.75f, 0.10f, 0.005f, 0.6f, CeilingTile, grid));
    set(MaterialClass::Audience, classDefaults(0.50f, 0.80f, 0.90f, 0.40f, 0.3f, 1.0f, Neutral, central));
    set(MaterialClass::Generic, classDefaults(0.15f, 0.12f, 0.18f, 0.10f, 0.0f, 1.0f, Neutral, fill));
    return table;
}

/** One entry of "classes"; nullopt (with diagnostics) if anything is wrong. */
std::optional<MaterialClassDefaults> classFromJson(const json& entry, std::string_view pointer,
                                                   std::vector<Diagnostic>& diagnostics)
{
    const std::size_t errorsBefore = errorCount(diagnostics);
    MaterialClassDefaults defaults;
    if (const json* member = guard::requireMember(entry, pointer, "absorption", diagnostics))
        if (const std::optional<BandValues> absorption =
                guard::readBands(*member, guard::pointerChild(pointer, "absorption"), 0.0, 1.0, false, diagnostics))
            defaults.absorption = *absorption;
    std::optional<BandValues> floor;
    std::optional<BandValues> ceiling;
    if (const json* member = guard::requireMember(entry, pointer, "scatteringFloor", diagnostics))
        floor = guard::readBands(*member, guard::pointerChild(pointer, "scatteringFloor"), 0.0, 1.0, true, diagnostics);
    if (const json* member = guard::requireMember(entry, pointer, "scatteringCeiling", diagnostics))
        ceiling =
            guard::readBands(*member, guard::pointerChild(pointer, "scatteringCeiling"), 0.0, 1.0, true, diagnostics);
    if (floor && ceiling)
    {
        for (std::size_t band = 0; band < kBandCount; ++band)
            if ((*ceiling)[band] < (*floor)[band])
                diagnostics.push_back(Diagnostic::error(
                    "out_of_range", guard::pointerChild(guard::pointerChild(pointer, "scatteringCeiling"), band),
                    "the scattering ceiling is below the floor in this band"));
        defaults.scatteringFloor = *floor;
        defaults.scatteringCeiling = *ceiling;
    }
    if (const json* member = guard::requireMember(entry, pointer, "displacementDepthM", diagnostics))
        if (const std::optional<float> depth = readFloat(*member, guard::pointerChild(pointer, "displacementDepthM"),
                                                         0.0f, kPbrMaxDisplacementDepthM, diagnostics))
            defaults.displacementDepthM = *depth;
    if (const json* member = guard::requireMember(entry, pointer, "tileSizeM", diagnostics))
        if (const std::optional<float> tile = readFloat(*member, guard::pointerChild(pointer, "tileSizeM"),
                                                        kTextureTileSizeMinM, kTextureTileSizeMaxM, diagnostics))
            defaults.tileSizeM = *tile;
    if (const json* member = guard::requireMember(entry, pointer, "viewportStyle", diagnostics))
        if (const std::optional<SurfaceTexture> style = guard::readEnum<SurfaceTexture>(
                *member, guard::pointerChild(pointer, "viewportStyle"), &surfaceTextureFromKey, diagnostics))
            defaults.viewportStyle = *style;
    // Parameters the placement object omits take the PlacementSpec defaults (the table is
    // self-contained, it does not depend on the fallbacks above).
    if (const json* member = guard::requireMember(entry, pointer, "placement", diagnostics))
        if (const std::optional<PlacementSpec> placement =
                placementFromJson(*member, guard::pointerChild(pointer, "placement"), PlacementSpec {}, diagnostics))
            defaults.placement = *placement;
    if (const json* member = guard::findMember(entry, "references"))
        (void)referencesFromJson(*member, guard::pointerChild(pointer, "references"), diagnostics);
    if (const json* member = guard::findMember(entry, "note"))
        (void)guard::readString(*member, guard::pointerChild(pointer, "note"), 0, kClassNoteMaxBytes, diagnostics);
    if (errorCount(diagnostics) != errorsBefore)
        return std::nullopt;
    return defaults;
}

void parseClasses(const json& document, ClassTable& table)
{
    std::vector<Diagnostic>& diagnostics = table.diagnostics;
    if (!guard::requireObject(document, "", diagnostics))
        return;
    if (!readFormatHeader(document, "", kClassTableFormatName, diagnostics))
        return;
    guard::warnUnknownKeys(document, "", { "format", "version", "classes" }, diagnostics);
    const json* classes = guard::requireMember(document, "", "classes", diagnostics);
    if (classes == nullptr || !guard::requireArray(*classes, "/classes", kClassTableMaxEntries, diagnostics))
        return;

    std::array<bool, kMaterialClassCount> named {};
    for (std::size_t i = 0; i < classes->size(); ++i)
    {
        const std::string pointer = guard::pointerChild("/classes", i);
        const json& entry = (*classes)[i];
        if (!guard::requireObject(entry, pointer, diagnostics))
            continue;
        guard::warnUnknownKeys(entry, pointer,
                               { "class", "absorption", "scatteringFloor", "scatteringCeiling", "displacementDepthM",
                                 "tileSizeM", "viewportStyle", "placement", "references", "note" },
                               diagnostics);
        std::optional<MaterialClass> materialClass;
        bool usable = true;
        if (const json* member = guard::requireMember(entry, pointer, "class", diagnostics))
            materialClass = guard::readEnum<MaterialClass>(*member, guard::pointerChild(pointer, "class"),
                                                           &materialClassFromKey, diagnostics);
        if (materialClass)
        {
            const std::size_t index = static_cast<std::size_t>(*materialClass);
            if (named[index])
            {
                diagnostics.push_back(Diagnostic::error("duplicate_value", guard::pointerChild(pointer, "class"),
                                                        "class \"" + std::string(toKey(*materialClass)) +
                                                            "\" is listed twice; the first entry counts"));
                usable = false;
            }
            named[index] = true;
        }
        // The fields are checked even for an unusable entry, so that all problems are reported.
        const std::optional<MaterialClassDefaults> defaults = classFromJson(entry, pointer, diagnostics);
        if (materialClass && usable && defaults)
        {
            const std::size_t index = static_cast<std::size_t>(*materialClass);
            table.classes[index] = *defaults;
            table.fromData[index] = true;
        }
    }
    if (classes->empty())
        return; // the placeholder of an empty table: all classes use their fallback
    for (std::size_t index = 0; index < named.size(); ++index)
        if (!named[index])
            diagnostics.push_back(Diagnostic::warning(
                "missing_class", "/classes",
                "class \"" + std::string(toKey(static_cast<MaterialClass>(index))) + "\" is missing; it uses its fallback"));
}
} // namespace

const MaterialClassDefaults& ClassTable::operator[](MaterialClass materialClass) const noexcept
{
    return classes[indexOf(materialClass)];
}

const MaterialClassDefaults& fallbackClassDefaults(MaterialClass materialClass) noexcept
{
    static const std::array<MaterialClassDefaults, kMaterialClassCount> fallbacks = makeFallbacks();
    return fallbacks[indexOf(materialClass)];
}

ClassTable parseClassTable(std::string_view text)
{
    ClassTable table;
    for (std::size_t index = 0; index < table.classes.size(); ++index)
        table.classes[index] = fallbackClassDefaults(static_cast<MaterialClass>(index));

    json_guard::Limits limits;
    limits.maxBytes = kClassTableMaxBytes;
    Result<json> parsed = json_guard::parseGuarded(text, limits);
    table.diagnostics = std::move(parsed.diagnostics);
    if (!parsed.ok())
        return table;
    parseClasses(*parsed.value, table);
    return table;
}

const ClassTable& builtInClassTable()
{
    static const ClassTable table = []
    {
        const embedded::EmbeddedFile* file = embedded::material_tables::find(kClassTableFileName);
        if (file == nullptr)
        {
            ClassTable missing = parseClassTable("");
            missing.diagnostics.clear();
            missing.diagnostics.push_back(Diagnostic::error("missing_resource", "",
                                                            "material-classes.json is not embedded in this build"));
            return missing;
        }
        return parseClassTable(embedded::asText(*file));
    }();
    return table;
}

const MaterialClassDefaults& builtInClassDefaults(MaterialClass materialClass) noexcept
{
    return builtInClassTable()[materialClass];
}
} // namespace nowave::material_format
