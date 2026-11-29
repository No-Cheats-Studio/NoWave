// Material format JSON v1 (phase-2 plan 3.3, P2-02): parsing on top of JsonGuard, canonical
// writing, the field rules and the struct validation shared with the library and the C API.
#include <nowave/material/MaterialJson.h>

#include "material/JsonGuard.h"
#include "material/MaterialFormat.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <set>
#include <string>
#include <utility>

namespace nowave::material_format
{
namespace guard = json_guard;
using nlohmann::json;
using nlohmann::ordered_json;

namespace
{
constexpr std::size_t kUnbounded = std::numeric_limits<std::size_t>::max();
constexpr std::string_view kCc0 = "CC0-1.0";
constexpr std::array<std::string_view, 3> kTextureSources { "ambientCG", "PolyHaven", "user" };
constexpr std::string_view kEstimatedAbsorptionKey = "absorption";
constexpr std::string_view kEstimatedScatteringKey = "scattering";

std::size_t errorCount(const std::vector<Diagnostic>& diagnostics) noexcept
{
    std::size_t count = 0;
    for (const Diagnostic& diagnostic : diagnostics)
        count += diagnostic.severity == Diagnostic::Severity::Error ? 1u : 0u;
    return count;
}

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

std::string inQuotes(std::string_view text)
{
    std::string result;
    result.reserve(text.size() + 2);
    result += '"';
    result += text;
    result += '"';
    return result;
}

std::string formatNumber(double value)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.6g", value);
    return buffer;
}

bool isTextureSource(std::string_view source) noexcept
{
    for (const std::string_view known : kTextureSources)
        if (known == source)
            return true;
    return false;
}

bool hasControlCharacter(std::string_view text) noexcept
{
    for (const char c : text)
    {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20u || byte == 0x7Fu)
            return true;
    }
    return false;
}

bool isValidUserLicense(std::string_view license) noexcept
{
    return !license.empty() && license.size() <= kTextureLicenseMaxBytes && !hasControlCharacter(license);
}

bool isFiniteIn(float value, float min, float max) noexcept
{
    return std::isfinite(value) && value >= min && value <= max;
}

/** A string of any length (the document size bounds it); only the type is checked. */
std::optional<std::string> readAnyString(const json& value, std::string_view pointer,
                                         std::vector<Diagnostic>& diagnostics)
{
    return guard::readString(value, pointer, 0, kUnbounded, diagnostics);
}

ordered_json canonicalArray(const std::array<float, kBandCount>& bands)
{
    ordered_json array = ordered_json::array();
    for (const float value : bands)
        array.push_back(canonicalNumber(static_cast<double>(value)));
    return array;
}

ordered_json canonicalFloat(float value)
{
    return canonicalNumber(static_cast<double>(value));
}

// ------------------------------------------------------------------------- canonical dump
void dumpScalar(const ordered_json& value, std::string& out)
{
    out += value.dump(-1, ' ', false, ordered_json::error_handler_t::replace);
}

void dumpValue(const ordered_json& value, std::size_t indent, std::string& out)
{
    if (value.is_object())
    {
        if (value.empty())
        {
            out += "{}";
            return;
        }
        out += "{\n";
        bool first = true;
        for (auto it = value.begin(); it != value.end(); ++it)
        {
            if (!first)
                out += ",\n";
            first = false;
            out.append(indent + 2, ' ');
            dumpScalar(ordered_json(it.key()), out);
            out += ": ";
            dumpValue(it.value(), indent + 2, out);
        }
        out += '\n';
        out.append(indent, ' ');
        out += '}';
        return;
    }
    if (value.is_array())
    {
        if (value.empty())
        {
            out += "[]";
            return;
        }
        bool scalars = true;
        for (const ordered_json& item : value)
            scalars = scalars && !item.is_structured();
        if (scalars)
        {
            out += '[';
            bool first = true;
            for (const ordered_json& item : value)
            {
                if (!first)
                    out += ", ";
                first = false;
                dumpScalar(item, out);
            }
            out += ']';
            return;
        }
        out += "[\n";
        bool first = true;
        for (const ordered_json& item : value)
        {
            if (!first)
                out += ",\n";
            first = false;
            out.append(indent + 2, ' ');
            dumpValue(item, indent + 2, out);
        }
        out += '\n';
        out.append(indent, ' ');
        out += ']';
        return;
    }
    dumpScalar(value, out);
}

// ------------------------------------------------------------------------- texture
std::optional<TextureReference> textureFromJson(const json& value, std::string_view pointer, float defaultTileSizeM,
                                                std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireObject(value, pointer, diagnostics))
        return std::nullopt;
    const std::size_t errorsBefore = errorCount(diagnostics);
    guard::warnUnknownKeys(value, pointer, { "source", "asset", "license", "url", "tileSizeM" }, diagnostics);

    TextureReference texture;
    texture.tileSizeM = defaultTileSizeM;
    bool sourceKnown = false;
    if (const json* member = guard::requireMember(value, pointer, "source", diagnostics))
    {
        if (const std::optional<std::string> source = readAnyString(*member, child(pointer, "source"), diagnostics))
        {
            sourceKnown = isTextureSource(*source);
            if (sourceKnown)
                texture.source = *source;
            else
                addError(diagnostics, "unknown_value", child(pointer, "source"),
                         "unknown texture source " + inQuotes(*source) + " (ambientCG, PolyHaven or user)");
        }
    }
    if (const json* member = guard::requireMember(value, pointer, "asset", diagnostics))
    {
        if (const std::optional<std::string> asset = readAnyString(*member, child(pointer, "asset"), diagnostics))
        {
            if (isValidTextureAsset(*asset))
                texture.asset = *asset;
            else
                addError(diagnostics, "bad_asset", child(pointer, "asset"),
                         "the asset id must match [A-Za-z0-9_.-]{1,64} and not consist of dots only");
        }
    }
    if (const json* member = guard::requireMember(value, pointer, "license", diagnostics))
    {
        if (const std::optional<std::string> license = readAnyString(*member, child(pointer, "license"), diagnostics))
        {
            const bool isUser = texture.source == "user";
            if (sourceKnown && !isUser && *license != kCc0)
                addError(diagnostics, "bad_license", child(pointer, "license"),
                         "textures from " + texture.source + " must be CC0-1.0");
            else if (isUser && !isValidUserLicense(*license))
                addError(diagnostics, "bad_license", child(pointer, "license"),
                         "the licence of a user texture must have 1 to 64 bytes without control characters");
            else
                texture.license = *license;
        }
    }
    if (const json* member = guard::findMember(value, "url"))
    {
        if (const std::optional<std::string> url = readAnyString(*member, child(pointer, "url"), diagnostics))
        {
            if (isValidTextureUrl(*url))
                texture.url = *url;
            else
                addError(diagnostics, "bad_url", child(pointer, "url"),
                         "the url must start with https://, have at most 256 bytes and contain no spaces");
        }
    }
    else if (sourceKnown && texture.source != "user")
    {
        addError(diagnostics, "missing_field", child(pointer, "url"),
                 "textures from " + texture.source + " need a url");
    }
    if (const json* member = guard::findMember(value, "tileSizeM"))
    {
        if (const std::optional<float> tile = readFloat(*member, child(pointer, "tileSizeM"), kTextureTileSizeMinM,
                                                        kTextureTileSizeMaxM, diagnostics))
            texture.tileSizeM = *tile;
    }
    if (errorCount(diagnostics) != errorsBefore)
        return std::nullopt;
    return texture;
}

ordered_json textureToJson(const TextureReference& texture)
{
    ordered_json object = ordered_json::object();
    object["source"] = texture.source;
    object["asset"] = texture.asset;
    object["license"] = texture.license;
    if (!texture.url.empty())
        object["url"] = texture.url;
    object["tileSizeM"] = canonicalFloat(texture.tileSizeM);
    return object;
}

void validateTexture(const TextureReference& texture, std::vector<Diagnostic>& diagnostics)
{
    const std::string pointer = "/texture";
    const bool sourceKnown = isTextureSource(texture.source);
    if (!sourceKnown)
        addError(diagnostics, "unknown_value", child(pointer, "source"),
                 "unknown texture source " + inQuotes(texture.source));
    if (!isValidTextureAsset(texture.asset))
        addError(diagnostics, "bad_asset", child(pointer, "asset"), "invalid texture asset id");
    if (sourceKnown && texture.source != "user" && texture.license != kCc0)
        addError(diagnostics, "bad_license", child(pointer, "license"), "textures from " + texture.source + " must be CC0-1.0");
    else if (texture.source == "user" &&
             (!isValidUserLicense(texture.license) || guard::findInvalidUtf8(texture.license)))
        addError(diagnostics, "bad_license", child(pointer, "license"), "invalid licence of a user texture");
    if (!texture.url.empty() && !isValidTextureUrl(texture.url))
        addError(diagnostics, "bad_url", child(pointer, "url"), "invalid texture url");
    if (texture.url.empty() && sourceKnown && texture.source != "user")
        addError(diagnostics, "missing_field", child(pointer, "url"), "textures from " + texture.source + " need a url");
    if (!isFiniteIn(texture.tileSizeM, kTextureTileSizeMinM, kTextureTileSizeMaxM))
        addError(diagnostics, "out_of_range", child(pointer, "tileSizeM"), "texture tile size outside [0.05, 20] m");
}

// ------------------------------------------------------------------------- string lists
/** Strings of an array, each checked by `isValid` (else `badCode`), no duplicates. */
template <class IsValid>
std::optional<std::vector<std::string>> readStringList(const json& value, std::string_view pointer, std::size_t maxItems,
                                                       IsValid isValid, const char* badCode, const char* badMessage,
                                                       std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireArray(value, pointer, maxItems, diagnostics))
        return std::nullopt;
    const std::size_t errorsBefore = errorCount(diagnostics);
    std::vector<std::string> items;
    std::set<std::string, std::less<>> seen;
    for (std::size_t i = 0; i < value.size(); ++i)
    {
        const std::optional<std::string> item = readAnyString(value[i], child(pointer, i), diagnostics);
        if (!item)
            continue;
        if (!isValid(*item))
            addError(diagnostics, badCode, child(pointer, i), badMessage);
        else if (!seen.insert(*item).second)
            addError(diagnostics, "duplicate_value", child(pointer, i), inQuotes(*item) + " is listed twice");
        else
            items.push_back(*item);
    }
    if (errorCount(diagnostics) != errorsBefore)
        return std::nullopt;
    return items;
}
} // namespace

// ------------------------------------------------------------------------------ canonical JSON
double canonicalNumber(double value) noexcept
{
    if (!std::isfinite(value))
        return value;
    double rounded = std::round(value * 10000.0) / 10000.0;
    if (rounded == 0.0)
        rounded = 0.0; // no "-0.0"
    return rounded;
}

std::string dumpCanonical(const ordered_json& value)
{
    std::string out;
    dumpValue(value, 0, out);
    out += '\n';
    return out;
}

// ------------------------------------------------------------------------------ readers
bool readFormatHeader(const json& object, std::string_view pointer, std::string_view formatName,
                      std::vector<Diagnostic>& diagnostics)
{
    const std::size_t errorsBefore = errorCount(diagnostics);
    if (const json* member = guard::requireMember(object, pointer, "format", diagnostics))
    {
        if (const std::optional<std::string> format = guard::readString(*member, child(pointer, "format"), 0, kUnbounded,
                                                                        diagnostics))
        {
            if (*format != formatName)
                addError(diagnostics, "wrong_format", child(pointer, "format"),
                         "expected format " + inQuotes(formatName) + ", got " + inQuotes(*format));
        }
    }
    if (errorCount(diagnostics) != errorsBefore)
        return false; // the version of another format means nothing

    if (const json* member = guard::requireMember(object, pointer, "version", diagnostics))
    {
        if (const std::optional<int64_t> version = guard::readInteger(*member, child(pointer, "version"), 1,
                                                                      std::numeric_limits<int32_t>::max(), diagnostics))
        {
            if (*version > kFormatVersion)
                addError(diagnostics, "newer_version", child(pointer, "version"),
                         "version " + std::to_string(*version) + " is newer than the supported version 1");
        }
    }
    return errorCount(diagnostics) == errorsBefore;
}

std::optional<float> readFloat(const json& value, std::string_view pointer, float min, float max,
                               std::vector<Diagnostic>& diagnostics)
{
    if (!value.is_number())
    {
        diagnostics.push_back(Diagnostic::error("wrong_type", std::string(pointer), "expected a number"));
        return std::nullopt;
    }
    const double number = value.get<double>();
    // Range check in double first: converting a double beyond the float range is undefined.
    const bool representable = std::isfinite(number) && std::fabs(number) <= 1.0e30;
    const float converted = representable ? static_cast<float>(number) : 0.0f;
    if (!representable || converted < min || converted > max)
    {
        diagnostics.push_back(Diagnostic::error(
            "out_of_range", std::string(pointer),
            formatNumber(number) + " is outside [" + formatNumber(min) + ", " + formatNumber(max) + "]"));
        return std::nullopt;
    }
    return converted;
}

std::optional<std::vector<LiteratureReference>> referencesFromJson(const json& value, std::string_view pointer,
                                                                   std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireArray(value, pointer, kMaxReferences, diagnostics))
        return std::nullopt;
    const std::size_t errorsBefore = errorCount(diagnostics);
    std::vector<LiteratureReference> references;
    for (std::size_t i = 0; i < value.size(); ++i)
    {
        const std::string itemPointer = child(pointer, i);
        const json& item = value[i];
        if (!guard::requireObject(item, itemPointer, diagnostics))
            continue;
        guard::warnUnknownKeys(item, itemPointer, { "source", "key", "note" }, diagnostics);
        LiteratureReference reference;
        if (const json* member = guard::requireMember(item, itemPointer, "source", diagnostics))
        {
            if (const std::optional<std::string> source = readAnyString(*member, child(itemPointer, "source"), diagnostics))
            {
                if (isValidReferenceSource(*source))
                    reference.source = *source;
                else
                    addError(diagnostics, "bad_source", child(itemPointer, "source"),
                             "a reference source must match [a-z0-9][a-z0-9_.-]{0,63}");
            }
        }
        if (const json* member = guard::findMember(item, "key"))
            if (const std::optional<std::string> key =
                    guard::readString(*member, child(itemPointer, "key"), 0, kReferenceKeyMaxBytes, diagnostics))
                reference.key = *key;
        if (const json* member = guard::findMember(item, "note"))
            if (const std::optional<std::string> note =
                    guard::readString(*member, child(itemPointer, "note"), 0, kReferenceNoteMaxBytes, diagnostics))
                reference.note = *note;
        references.push_back(std::move(reference));
    }
    if (errorCount(diagnostics) != errorsBefore)
        return std::nullopt;
    return references;
}

// ------------------------------------------------------------------------------ field rules
bool isValidMaterialName(std::string_view name) noexcept
{
    return !name.empty() && name.size() <= kMaterialNameMaxBytes && !hasControlCharacter(name);
}

bool isValidKeyword(std::string_view keyword) noexcept
{
    if (keyword.empty() || keyword.size() > kMaterialKeywordMaxBytes)
        return false;
    for (const char c : keyword)
        if (c < 0x20 || c > 0x7E || (c >= 'A' && c <= 'Z'))
            return false;
    return true;
}

bool isValidReferenceSource(std::string_view source) noexcept
{
    if (source.empty() || source.size() > kReferenceSourceMaxBytes)
        return false;
    const auto isLowerOrDigit = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    if (!isLowerOrDigit(source.front()))
        return false;
    for (const char c : source)
        if (!isLowerOrDigit(c) && c != '_' && c != '.' && c != '-')
            return false;
    return true;
}

bool isValidTextureAsset(std::string_view asset) noexcept
{
    if (asset.empty() || asset.size() > kTextureAssetMaxBytes)
        return false;
    bool onlyDots = true;
    for (const char c : asset)
    {
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                             c == '.' || c == '-';
        if (!allowed)
            return false;
        onlyDots = onlyDots && c == '.';
    }
    return !onlyDots;
}

bool isValidTextureUrl(std::string_view url) noexcept
{
    constexpr std::string_view kScheme = "https://";
    if (url.size() <= kScheme.size() || url.size() > kTextureUrlMaxBytes || !url.starts_with(kScheme))
        return false;
    for (const char c : url)
        if (c <= 0x20 || c > 0x7E)
            return false;
    return true;
}

// ------------------------------------------------------------------------------ placement
std::optional<PlacementSpec> placementFromJson(const json& value, std::string_view pointer, const PlacementSpec& base,
                                               std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireObject(value, pointer, diagnostics))
        return std::nullopt;
    const std::size_t errorsBefore = errorCount(diagnostics);
    guard::warnUnknownKeys(value, pointer,
                           { "rule", "heightFromM", "heightToM", "panelWidthM", "panelHeightM", "spacingM", "opening",
                             "sillM", "cornerMarginM", "clusterCells", "gridPeriod", "walls" },
                           diagnostics);

    PlacementSpec placement = base;
    if (const json* member = guard::findMember(value, "rule"))
        if (const std::optional<PlacementRule> rule =
                guard::readEnum<PlacementRule>(*member, child(pointer, "rule"), &placementRuleFromKey, diagnostics))
            placement.rule = *rule;

    const auto readLength = [&](const char* key, float min, float& target)
    {
        if (const json* member = guard::findMember(value, key))
            if (const std::optional<float> length = readFloat(*member, child(pointer, key), min,
                                                              static_cast<float>(kPlacementMaxLengthM), diagnostics))
                target = *length;
    };
    readLength("heightFromM", 0.0f, placement.heightFromM);
    readLength("heightToM", 0.0f, placement.heightToM);
    readLength("panelWidthM", static_cast<float>(kPlacementMinSizeM), placement.panelWidthM);
    readLength("panelHeightM", static_cast<float>(kPlacementMinSizeM), placement.panelHeightM);
    readLength("spacingM", 0.0f, placement.spacingM);
    readLength("sillM", 0.0f, placement.sillM);
    readLength("cornerMarginM", 0.0f, placement.cornerMarginM);

    if (const json* member = guard::findMember(value, "opening"))
        if (const std::optional<OpeningKind> opening =
                guard::readEnum<OpeningKind>(*member, child(pointer, "opening"), &openingKindFromKey, diagnostics))
            placement.opening = *opening;
    if (const json* member = guard::findMember(value, "clusterCells"))
        if (const std::optional<int64_t> cells =
                guard::readInteger(*member, child(pointer, "clusterCells"), 1, kPlacementMaxClusterCells, diagnostics))
            placement.clusterCells = static_cast<int32_t>(*cells);
    if (const json* member = guard::findMember(value, "gridPeriod"))
        if (const std::optional<int64_t> period =
                guard::readInteger(*member, child(pointer, "gridPeriod"), 1, kPlacementMaxGridPeriod, diagnostics))
            placement.gridPeriod = static_cast<int32_t>(*period);
    if (const json* member = guard::findMember(value, "walls"))
    {
        const std::string wallsPointer = child(pointer, "walls");
        if (guard::requireArray(*member, wallsPointer, kPlacementMaxWalls, diagnostics))
        {
            std::vector<int32_t> walls;
            std::array<bool, kPlacementMaxWalls> seen {};
            for (std::size_t i = 0; i < member->size(); ++i)
            {
                const std::optional<int64_t> wall =
                    guard::readInteger((*member)[i], child(wallsPointer, i), 0,
                                       static_cast<int64_t>(kPlacementMaxWalls) - 1, diagnostics);
                if (!wall)
                    continue;
                if (seen[static_cast<std::size_t>(*wall)])
                    addError(diagnostics, "duplicate_value", child(wallsPointer, i),
                             "wall " + std::to_string(*wall) + " is listed twice");
                seen[static_cast<std::size_t>(*wall)] = true;
                walls.push_back(static_cast<int32_t>(*wall));
            }
            placement.walls = std::move(walls);
        }
    }

    if (errorCount(diagnostics) == errorsBefore)
        validatePlacement(placement, pointer, diagnostics); // cross-field rules
    if (errorCount(diagnostics) != errorsBefore)
        return std::nullopt;
    return placement;
}

ordered_json placementToJson(const PlacementSpec& placement)
{
    const PlacementRule rule = placement.rule;
    const bool band = rule == PlacementRule::Band;
    const bool panels = rule == PlacementRule::Panels;
    const bool openings = rule == PlacementRule::Openings;

    // Fixed key order; only the parameters the rule uses (plan 3.6).
    ordered_json object = ordered_json::object();
    object["rule"] = std::string(toKey(rule));
    if (band || panels)
        object["heightFromM"] = canonicalFloat(placement.heightFromM);
    if (band)
        object["heightToM"] = canonicalFloat(placement.heightToM);
    if (panels || openings)
    {
        object["panelWidthM"] = canonicalFloat(placement.panelWidthM);
        object["panelHeightM"] = canonicalFloat(placement.panelHeightM);
    }
    if (panels)
        object["spacingM"] = canonicalFloat(placement.spacingM);
    if (openings)
    {
        object["opening"] = std::string(toKey(placement.opening));
        object["sillM"] = canonicalFloat(placement.sillM);
        object["cornerMarginM"] = canonicalFloat(placement.cornerMarginM);
    }
    if (rule == PlacementRule::Scatter)
        object["clusterCells"] = placement.clusterCells;
    if (rule == PlacementRule::Grid)
        object["gridPeriod"] = placement.gridPeriod;
    if (!placement.walls.empty())
    {
        ordered_json walls = ordered_json::array();
        for (const int32_t wall : placement.walls)
            walls.push_back(wall);
        object["walls"] = std::move(walls);
    }
    return object;
}

void validatePlacement(const PlacementSpec& placement, std::string_view pointer, std::vector<Diagnostic>& diagnostics)
{
    if (toKey(placement.rule).empty())
        addError(diagnostics, "unknown_value", child(pointer, "rule"), "unknown placement rule");
    const auto checkLength = [&](const char* key, float value, float min)
    {
        if (!isFiniteIn(value, min, static_cast<float>(kPlacementMaxLengthM)))
            addError(diagnostics, "out_of_range", child(pointer, key),
                     formatNumber(value) + " is outside [" + formatNumber(min) + ", 100] m");
    };
    checkLength("heightFromM", placement.heightFromM, 0.0f);
    checkLength("heightToM", placement.heightToM, 0.0f);
    checkLength("panelWidthM", placement.panelWidthM, static_cast<float>(kPlacementMinSizeM));
    checkLength("panelHeightM", placement.panelHeightM, static_cast<float>(kPlacementMinSizeM));
    checkLength("spacingM", placement.spacingM, 0.0f);
    checkLength("sillM", placement.sillM, 0.0f);
    checkLength("cornerMarginM", placement.cornerMarginM, 0.0f);
    if (toKey(placement.opening).empty())
        addError(diagnostics, "unknown_value", child(pointer, "opening"), "unknown opening kind");
    if (placement.clusterCells < 1 || placement.clusterCells > kPlacementMaxClusterCells)
        addError(diagnostics, "out_of_range", child(pointer, "clusterCells"), "clusterCells outside [1, 4096]");
    if (placement.gridPeriod < 1 || placement.gridPeriod > kPlacementMaxGridPeriod)
        addError(diagnostics, "out_of_range", child(pointer, "gridPeriod"), "gridPeriod outside [1, 64]");

    const std::string wallsPointer = child(pointer, "walls");
    if (placement.walls.size() > kPlacementMaxWalls)
        addError(diagnostics, "too_many", wallsPointer, "at most 32 walls");
    std::array<bool, kPlacementMaxWalls> seen {};
    for (std::size_t i = 0; i < placement.walls.size(); ++i)
    {
        const int32_t wall = placement.walls[i];
        if (wall < 0 || wall >= static_cast<int32_t>(kPlacementMaxWalls))
            addError(diagnostics, "out_of_range", child(wallsPointer, i), "wall index outside [0, 31]");
        else if (seen[static_cast<std::size_t>(wall)])
            addError(diagnostics, "duplicate_value", child(wallsPointer, i), "wall listed twice");
        else
            seen[static_cast<std::size_t>(wall)] = true;
    }

    // Compared at the resolution of the canonical writer (0.0001 m): a band that only exists below
    // it would be written as an empty band that no reader accepts (R3-H2).
    if (placement.rule == PlacementRule::Band && std::isfinite(placement.heightFromM) &&
        std::isfinite(placement.heightToM) &&
        !(canonicalNumber(placement.heightToM) > canonicalNumber(placement.heightFromM)))
        addError(diagnostics, "out_of_range", child(pointer, "heightToM"),
                 "a band needs heightToM above heightFromM (at 0.0001 m resolution)");
}

// ------------------------------------------------------------------------------ materials
std::optional<MaterialDefinition> materialFromJson(const json& document, std::string_view pointer,
                                                   std::vector<Diagnostic>& diagnostics)
{
    if (!guard::requireObject(document, pointer, diagnostics))
        return std::nullopt;
    if (!readFormatHeader(document, pointer, kMaterialFormatName, diagnostics))
        return std::nullopt; // reported alone: the rest may follow another format
    const std::size_t errorsBefore = errorCount(diagnostics);
    guard::warnUnknownKeys(document, pointer,
                           { "format", "version", "id", "name", "class", "absorption", "scattering", "surfaces",
                             "viewportStyle", "placement", "texture", "keywords", "matchPriority", "references",
                             "provenance", "estimated" },
                           diagnostics);

    MaterialDefinition material;
    if (const json* member = guard::requireMember(document, pointer, "id", diagnostics))
    {
        if (const std::optional<std::string> id = readAnyString(*member, child(pointer, "id"), diagnostics))
        {
            if (isValidMaterialId(*id))
                material.id = *id;
            else
                addError(diagnostics, "bad_id", child(pointer, "id"),
                         "the id must match [a-z0-9][a-z0-9_-]{0,62} and not be a Windows device name");
        }
    }
    if (const json* member = guard::requireMember(document, pointer, "name", diagnostics))
    {
        if (const std::optional<std::string> name =
                guard::readString(*member, child(pointer, "name"), 1, kMaterialNameMaxBytes, diagnostics))
        {
            if (isValidMaterialName(*name))
                material.name = *name;
            else
                addError(diagnostics, "invalid_character", child(pointer, "name"), "the name contains a control character");
        }
    }
    std::optional<MaterialClass> materialClass;
    if (const json* member = guard::requireMember(document, pointer, "class", diagnostics))
        materialClass = guard::readEnum<MaterialClass>(*member, child(pointer, "class"), &materialClassFromKey, diagnostics);
    if (materialClass)
        material.materialClass = *materialClass;
    if (const json* member = guard::requireMember(document, pointer, "absorption", diagnostics))
        if (const std::optional<BandValues> absorption =
                guard::readBands(*member, child(pointer, "absorption"), 0.0, 1.0, false, diagnostics))
            material.absorption = *absorption;

    // Optional fields: defaults of the class (Generic if the class itself is invalid).
    const MaterialClassDefaults& defaults = builtInClassDefaults(materialClass.value_or(MaterialClass::Generic));
    material.scattering = defaults.scatteringFloor;
    material.viewportStyle = defaults.viewportStyle;
    material.placement = defaults.placement;
    material.surfaces = kAllSurfaces;

    if (const json* member = guard::findMember(document, "scattering"))
        if (const std::optional<BandValues> scattering =
                guard::readBands(*member, child(pointer, "scattering"), 0.0, 1.0, true, diagnostics))
            material.scattering = *scattering;
    if (const json* member = guard::findMember(document, "surfaces"))
    {
        const std::string surfacesPointer = child(pointer, "surfaces");
        if (guard::requireArray(*member, surfacesPointer, 4, diagnostics))
        {
            if (member->empty())
                addError(diagnostics, "empty_list", surfacesPointer, "a material needs at least one surface");
            uint8_t surfaces = 0;
            for (std::size_t i = 0; i < member->size(); ++i)
            {
                const std::optional<SurfaceMask> surface =
                    guard::readEnum<SurfaceMask>((*member)[i], child(surfacesPointer, i), &surfaceFromKey, diagnostics);
                if (!surface)
                    continue;
                if ((surfaces & *surface) != 0)
                    addError(diagnostics, "duplicate_value", child(surfacesPointer, i), "surface listed twice");
                surfaces = static_cast<uint8_t>(surfaces | *surface);
            }
            material.surfaces = surfaces;
        }
    }
    if (const json* member = guard::findMember(document, "viewportStyle"))
        if (const std::optional<SurfaceTexture> style = guard::readEnum<SurfaceTexture>(
                *member, child(pointer, "viewportStyle"), &surfaceTextureFromKey, diagnostics))
            material.viewportStyle = *style;
    if (const json* member = guard::findMember(document, "placement"))
        if (const std::optional<PlacementSpec> placement =
                placementFromJson(*member, child(pointer, "placement"), defaults.placement, diagnostics))
            material.placement = *placement;
    if (const json* member = guard::findMember(document, "texture"); member != nullptr && !member->is_null())
        material.texture = textureFromJson(*member, child(pointer, "texture"), defaults.tileSizeM, diagnostics);
    if (const json* member = guard::findMember(document, "keywords"))
        if (std::optional<std::vector<std::string>> keywords = readStringList(
                *member, child(pointer, "keywords"), kMaterialMaxKeywords, &isValidKeyword, "bad_keyword",
                "a keyword must have 1 to 32 bytes of printable ASCII without capitals", diagnostics))
            material.keywords = std::move(*keywords);
    if (const json* member = guard::findMember(document, "matchPriority"))
        if (const std::optional<int64_t> priority = guard::readInteger(*member, child(pointer, "matchPriority"),
                                                                       kMinMatchPriority, kMaxMatchPriority, diagnostics))
            material.matchPriority = static_cast<int32_t>(*priority);
    if (const json* member = guard::findMember(document, "references"))
        if (std::optional<std::vector<LiteratureReference>> references =
                referencesFromJson(*member, child(pointer, "references"), diagnostics))
            material.references = std::move(*references);
    if (const json* member = guard::findMember(document, "provenance"))
        if (const std::optional<Provenance> provenance =
                guard::readEnum<Provenance>(*member, child(pointer, "provenance"), &provenanceFromKey, diagnostics))
            material.provenance = *provenance;
    if (const json* member = guard::findMember(document, "estimated"))
    {
        const auto isEstimateKey = [](std::string_view key)
        { return key == kEstimatedAbsorptionKey || key == kEstimatedScatteringKey; };
        const std::size_t before = errorCount(diagnostics);
        const std::optional<std::vector<std::string>> fields = readStringList(
            *member, child(pointer, "estimated"), 2, isEstimateKey, "unknown_value",
            "estimated fields are \"absorption\" and \"scattering\"", diagnostics);
        if (fields && errorCount(diagnostics) == before)
        {
            for (const std::string& field : *fields)
                material.estimatedFields |= field == kEstimatedAbsorptionKey ? kEstimatedAbsorption : kEstimatedScattering;
        }
    }

    if (errorCount(diagnostics) != errorsBefore)
        return std::nullopt;
    return material;
}

ordered_json materialToJson(const MaterialDefinition& material)
{
    ordered_json document = ordered_json::object();
    document["format"] = std::string(kMaterialFormatName);
    document["version"] = kFormatVersion;
    document["id"] = material.id;
    document["name"] = material.name;
    document["class"] = std::string(toKey(material.materialClass));
    document["absorption"] = canonicalArray(material.absorption);

    // One value if all bands are equal after rounding (else the second write would differ).
    const ordered_json scattering = canonicalArray(material.scattering);
    bool uniform = true;
    for (const ordered_json& value : scattering)
        uniform = uniform && value == scattering.front();
    document["scattering"] = uniform ? scattering.front() : scattering;

    ordered_json surfaces = ordered_json::array();
    for (const SurfaceMask surface : { SurfaceMask::Wall, SurfaceMask::Floor, SurfaceMask::Ceiling, SurfaceMask::Furniture })
        if ((material.surfaces & surface) != 0)
            surfaces.push_back(std::string(toKey(surface)));
    document["surfaces"] = std::move(surfaces);
    document["viewportStyle"] = std::string(toKey(material.viewportStyle));
    document["placement"] = placementToJson(material.placement);
    document["texture"] = material.texture ? textureToJson(*material.texture) : ordered_json(nullptr);

    ordered_json keywords = ordered_json::array();
    for (const std::string& keyword : material.keywords)
        keywords.push_back(keyword);
    document["keywords"] = std::move(keywords);
    document["matchPriority"] = material.matchPriority;

    ordered_json references = ordered_json::array();
    for (const LiteratureReference& reference : material.references)
    {
        ordered_json item = ordered_json::object();
        item["source"] = reference.source;
        item["key"] = reference.key;
        item["note"] = reference.note;
        references.push_back(std::move(item));
    }
    document["references"] = std::move(references);
    document["provenance"] = std::string(toKey(material.provenance));

    ordered_json estimated = ordered_json::array();
    if ((material.estimatedFields & kEstimatedAbsorption) != 0)
        estimated.push_back(std::string(kEstimatedAbsorptionKey));
    if ((material.estimatedFields & kEstimatedScattering) != 0)
        estimated.push_back(std::string(kEstimatedScatteringKey));
    document["estimated"] = std::move(estimated);
    return document;
}

std::vector<Diagnostic> validateMaterial(const MaterialDefinition& material)
{
    std::vector<Diagnostic> diagnostics;
    if (!isValidMaterialId(material.id))
        addError(diagnostics, "bad_id", "/id", "the id must match [a-z0-9][a-z0-9_-]{0,62} and not be a device name");

    if (guard::findInvalidUtf8(material.name))
        addError(diagnostics, "invalid_utf8", "/name", "the name is not valid UTF-8");
    else if (material.name.empty())
        addError(diagnostics, "too_short", "/name", "the name is empty");
    else if (material.name.size() > kMaterialNameMaxBytes)
        addError(diagnostics, "too_long", "/name", "the name has more than 127 bytes");
    else if (hasControlCharacter(material.name))
        addError(diagnostics, "invalid_character", "/name", "the name contains a control character");

    if (toKey(material.materialClass).empty())
        addError(diagnostics, "unknown_value", "/class", "unknown material class");
    for (std::size_t band = 0; band < material.absorption.size(); ++band)
        if (!isFiniteIn(material.absorption[band], 0.0f, 1.0f))
            addError(diagnostics, "out_of_range", child("/absorption", band), "absorption outside [0, 1]");
    for (std::size_t band = 0; band < material.scattering.size(); ++band)
        if (!isFiniteIn(material.scattering[band], 0.0f, 1.0f))
            addError(diagnostics, "out_of_range", child("/scattering", band), "scattering outside [0, 1]");
    if (material.texture)
        validateTexture(*material.texture, diagnostics);
    if (toKey(material.viewportStyle).empty())
        addError(diagnostics, "unknown_value", "/viewportStyle", "unknown viewport style");
    validatePlacement(material.placement, "/placement", diagnostics);

    if (material.surfaces == 0)
        addError(diagnostics, "empty_list", "/surfaces", "a material needs at least one surface");
    else if ((material.surfaces & ~kAllSurfaces) != 0)
        addError(diagnostics, "out_of_range", "/surfaces", "unknown surface bits");

    if (material.keywords.size() > kMaterialMaxKeywords)
        addError(diagnostics, "too_many", "/keywords", "at most 16 keywords");
    std::set<std::string_view> keywords;
    for (std::size_t i = 0; i < material.keywords.size(); ++i)
    {
        if (!isValidKeyword(material.keywords[i]))
            addError(diagnostics, "bad_keyword", child("/keywords", i), "invalid keyword");
        else if (!keywords.insert(material.keywords[i]).second)
            addError(diagnostics, "duplicate_value", child("/keywords", i), "keyword listed twice");
    }
    if (material.matchPriority < kMinMatchPriority || material.matchPriority > kMaxMatchPriority)
        addError(diagnostics, "out_of_range", "/matchPriority", "matchPriority outside [0, 1000]");

    if (material.references.size() > kMaxReferences)
        addError(diagnostics, "too_many", "/references", "at most 16 references");
    for (std::size_t i = 0; i < material.references.size(); ++i)
    {
        const LiteratureReference& reference = material.references[i];
        const std::string itemPointer = child("/references", i);
        if (!isValidReferenceSource(reference.source))
            addError(diagnostics, "bad_source", child(itemPointer, "source"), "invalid reference source");
        if (reference.key.size() > kReferenceKeyMaxBytes)
            addError(diagnostics, "too_long", child(itemPointer, "key"), "the key has more than 128 bytes");
        else if (guard::findInvalidUtf8(reference.key))
            addError(diagnostics, "invalid_utf8", child(itemPointer, "key"), "the key is not valid UTF-8");
        if (reference.note.size() > kReferenceNoteMaxBytes)
            addError(diagnostics, "too_long", child(itemPointer, "note"), "the note has more than 512 bytes");
        else if (guard::findInvalidUtf8(reference.note))
            addError(diagnostics, "invalid_utf8", child(itemPointer, "note"), "the note is not valid UTF-8");
    }
    if (toKey(material.provenance).empty())
        addError(diagnostics, "unknown_value", "/provenance", "unknown provenance");
    if ((material.estimatedFields & ~(kEstimatedAbsorption | kEstimatedScattering)) != 0)
        addError(diagnostics, "out_of_range", "/estimated", "unknown estimated-field bits");
    return diagnostics;
}
} // namespace nowave::material_format

namespace nowave
{
Result<MaterialDefinition> parseMaterialJson(std::string_view text)
{
    json_guard::Limits limits;
    limits.maxBytes = kMaterialJsonMaxBytes;
    Result<nlohmann::json> parsed = json_guard::parseGuarded(text, limits);
    Result<MaterialDefinition> result;
    if (!parsed.ok())
    {
        result.diagnostics = std::move(parsed.diagnostics);
        return result;
    }
    result.diagnostics = std::move(parsed.diagnostics);
    result.value = material_format::materialFromJson(*parsed.value, "", result.diagnostics);
    return result;
}

std::string writeMaterialJson(const MaterialDefinition& material)
{
    return material_format::dumpCanonical(material_format::materialToJson(material));
}
} // namespace nowave
