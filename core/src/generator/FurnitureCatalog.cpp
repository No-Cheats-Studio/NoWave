// Furniture catalogue and styles (phase-2 plan 3.7): parsing through JsonGuard and the embedded data.
#include <nowave/generator/FurnitureCatalog.h>

#include "furniture_data.h"
#include "generator/Furnishing.h"
#include "material/JsonGuard.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace nowave::generator
{
namespace
{
namespace jg = nowave::json_guard;

constexpr std::size_t kMaxItems = 128;
constexpr std::size_t kMaxStyles = 32;
constexpr std::size_t kMaxPartsPerItem = 16;
constexpr std::size_t kMaxEntriesPerStyle = 64;
constexpr std::size_t kKeyMaxBytes = 63;
constexpr double kMaxPartSizeM = 20.0;
constexpr double kMaxPartOffsetM = 20.0;

/** Keys and material ids: ^[a-z0-9][a-z0-9_-]*$ (the same shape as isValidMaterialId, which this
 *  parser must not depend on). */
bool isValidKey(const std::string& key) noexcept
{
    if (key.empty() || key.size() > kKeyMaxBytes)
        return false;
    for (std::size_t i = 0; i < key.size(); ++i)
    {
        const char c = key[i];
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!(alnum || (i > 0 && (c == '_' || c == '-'))))
            return false;
    }
    return true;
}

bool checkDocument(const nlohmann::json& root, std::string_view format, std::vector<Diagnostic>& diagnostics)
{
    if (!jg::requireObject(root, "", diagnostics))
        return false;
    const nlohmann::json* formatValue = jg::requireMember(root, "", "format", diagnostics);
    const nlohmann::json* versionValue = jg::requireMember(root, "", "version", diagnostics);
    bool ok = formatValue != nullptr && versionValue != nullptr;
    if (formatValue != nullptr)
    {
        const std::optional<std::string> text = jg::readString(*formatValue, "/format", 1, 64, diagnostics);
        if (text && *text != format)
        {
            diagnostics.push_back(Diagnostic::error("wrong_format", "/format",
                                                    "expected format \"" + std::string(format) + "\""));
            ok = false;
        }
        else if (!text)
            ok = false;
    }
    if (versionValue != nullptr)
    {
        const std::optional<int64_t> version = jg::readInteger(*versionValue, "/version", 0, 1000000, diagnostics);
        if (version && *version != 1)
        {
            diagnostics.push_back(Diagnostic::error("unsupported_version", "/version", "only version 1 is supported"));
            ok = false;
        }
        else if (!version)
            ok = false;
    }
    return ok;
}

std::optional<glm::dvec3> readVec3(const nlohmann::json& value, const std::string& pointer, double min, double max,
                                   std::vector<Diagnostic>& diagnostics)
{
    if (!jg::requireArray(value, pointer, 3, diagnostics))
        return std::nullopt;
    if (value.size() != 3)
    {
        diagnostics.push_back(Diagnostic::error("wrong_count", pointer, "expected 3 numbers"));
        return std::nullopt;
    }
    glm::dvec3 result { 0.0, 0.0, 0.0 };
    bool ok = true;
    for (std::size_t i = 0; i < 3; ++i)
    {
        const std::optional<double> number = jg::readNumber(value[i], jg::pointerChild(pointer, i), min, max, diagnostics);
        if (number)
            result[static_cast<glm::length_t>(i)] = *number;
        else
            ok = false;
    }
    return ok ? std::optional<glm::dvec3> { result } : std::nullopt;
}

std::optional<FurniturePlacementMode> placementModeFromKey(std::string_view key) noexcept
{
    if (key == "wall")
        return FurniturePlacementMode::Wall;
    if (key == "corner")
        return FurniturePlacementMode::Corner;
    if (key == "free")
        return FurniturePlacementMode::Free;
    if (key == "rows")
        return FurniturePlacementMode::Rows;
    if (key == "center")
        return FurniturePlacementMode::Center;
    return std::nullopt;
}

std::optional<FurniturePartShape> partShapeFromKey(std::string_view key) noexcept
{
    if (key == "box")
        return FurniturePartShape::Box;
    if (key == "prism")
        return FurniturePartShape::Prism;
    return std::nullopt;
}

std::optional<FurniturePart> parsePart(const nlohmann::json& json, const std::string& pointer,
                                       std::vector<Diagnostic>& diagnostics)
{
    if (!jg::requireObject(json, pointer, diagnostics))
        return std::nullopt;
    jg::warnUnknownKeys(json, pointer, { "shape", "size", "offset", "material" }, diagnostics);
    FurniturePart part;
    bool ok = true;
    if (const auto* v = jg::requireMember(json, pointer, "shape", diagnostics))
    {
        if (const auto shape = jg::readEnum<FurniturePartShape>(*v, jg::pointerChild(pointer, "shape"),
                                                                partShapeFromKey, diagnostics))
            part.shape = *shape;
        else
            ok = false;
    }
    else
        ok = false;
    if (const auto* v = jg::requireMember(json, pointer, "size", diagnostics))
    {
        const auto size = readVec3(*v, jg::pointerChild(pointer, "size"), 0.0, kMaxPartSizeM, diagnostics);
        if (size && size->x > 0.0 && size->y > 0.0 && size->z > 0.0)
            part.size = *size;
        else
        {
            if (size)
                diagnostics.push_back(Diagnostic::error("out_of_range", jg::pointerChild(pointer, "size"),
                                                        "part sizes must be greater than 0"));
            ok = false;
        }
    }
    else
        ok = false;
    if (const auto* v = jg::findMember(json, "offset"))
    {
        const auto offset =
            readVec3(*v, jg::pointerChild(pointer, "offset"), -kMaxPartOffsetM, kMaxPartOffsetM, diagnostics);
        if (offset && offset->y >= 0.0)
            part.offset = *offset;
        else
        {
            if (offset)
                diagnostics.push_back(Diagnostic::error("out_of_range", jg::pointerChild(pointer, "offset"),
                                                        "a part must not start below the floor"));
            ok = false;
        }
    }
    if (const auto* v = jg::requireMember(json, pointer, "material", diagnostics))
    {
        const auto material = jg::readString(*v, jg::pointerChild(pointer, "material"), 1, kKeyMaxBytes, diagnostics);
        if (material && isValidKey(*material))
            part.materialId = *material;
        else
        {
            if (material)
                diagnostics.push_back(Diagnostic::error("invalid_id", jg::pointerChild(pointer, "material"),
                                                        "not a valid material id"));
            ok = false;
        }
    }
    else
        ok = false;
    return ok ? std::optional<FurniturePart> { std::move(part) } : std::nullopt;
}

std::optional<FurnitureItem> parseItem(const nlohmann::json& json, const std::string& pointer,
                                       std::vector<Diagnostic>& diagnostics)
{
    if (!jg::requireObject(json, pointer, diagnostics))
        return std::nullopt;
    jg::warnUnknownKeys(json, pointer, { "key", "name", "mode", "frontClearanceM", "minDistanceM", "parts" },
                        diagnostics);
    FurnitureItem item;
    bool ok = true;
    if (const auto* v = jg::requireMember(json, pointer, "key", diagnostics))
    {
        const auto key = jg::readString(*v, jg::pointerChild(pointer, "key"), 1, kKeyMaxBytes, diagnostics);
        if (key && isValidKey(*key))
            item.key = *key;
        else
        {
            if (key)
                diagnostics.push_back(Diagnostic::error("invalid_id", jg::pointerChild(pointer, "key"),
                                                        "not a valid item key"));
            ok = false;
        }
    }
    else
        ok = false;
    if (const auto* v = jg::requireMember(json, pointer, "name", diagnostics))
    {
        const auto name = jg::readString(*v, jg::pointerChild(pointer, "name"), 1, 128, diagnostics);
        if (name)
            item.name = *name;
        else
            ok = false;
    }
    else
        ok = false;
    if (const auto* v = jg::requireMember(json, pointer, "mode", diagnostics))
    {
        const auto mode = jg::readEnum<FurniturePlacementMode>(*v, jg::pointerChild(pointer, "mode"),
                                                               placementModeFromKey, diagnostics);
        if (mode)
            item.mode = *mode;
        else
            ok = false;
    }
    else
        ok = false;
    if (const auto* v = jg::findMember(json, "frontClearanceM"))
    {
        const auto value = jg::readNumber(*v, jg::pointerChild(pointer, "frontClearanceM"), 0.0, 10.0, diagnostics);
        if (value)
            item.frontClearanceM = *value;
        else
            ok = false;
    }
    if (const auto* v = jg::findMember(json, "minDistanceM"))
    {
        const auto value = jg::readNumber(*v, jg::pointerChild(pointer, "minDistanceM"), 0.0, 10.0, diagnostics);
        if (value)
            item.minDistanceM = *value;
        else
            ok = false;
    }
    if (const auto* v = jg::requireMember(json, pointer, "parts", diagnostics))
    {
        const std::string partsPointer = jg::pointerChild(pointer, "parts");
        if (jg::requireArray(*v, partsPointer, kMaxPartsPerItem, diagnostics))
        {
            if (v->empty())
            {
                diagnostics.push_back(Diagnostic::error("too_few", partsPointer, "an item needs at least one part"));
                ok = false;
            }
            for (std::size_t i = 0; i < v->size(); ++i)
            {
                auto part = parsePart((*v)[i], jg::pointerChild(partsPointer, i), diagnostics);
                if (part)
                    item.parts.push_back(std::move(*part));
                else
                    ok = false;
            }
        }
        else
            ok = false;
    }
    else
        ok = false;
    return ok ? std::optional<FurnitureItem> { std::move(item) } : std::nullopt;
}

std::optional<FurnitureStyle> parseStyle(const nlohmann::json& json, const std::string& pointer,
                                         const std::vector<FurnitureItem>& items, std::vector<Diagnostic>& diagnostics)
{
    if (!jg::requireObject(json, pointer, diagnostics))
        return std::nullopt;
    jg::warnUnknownKeys(json, pointer, { "key", "entries", "rows" }, diagnostics);
    FurnitureStyle style;
    bool ok = true;
    if (const auto* v = jg::requireMember(json, pointer, "key", diagnostics))
    {
        const auto key = jg::readString(*v, jg::pointerChild(pointer, "key"), 1, kKeyMaxBytes, diagnostics);
        if (key && isValidKey(*key))
            style.key = *key;
        else
        {
            if (key)
                diagnostics.push_back(Diagnostic::error("invalid_id", jg::pointerChild(pointer, "key"),
                                                        "not a valid style key"));
            ok = false;
        }
    }
    else
        ok = false;
    if (const auto* v = jg::requireMember(json, pointer, "entries", diagnostics))
    {
        const std::string entriesPointer = jg::pointerChild(pointer, "entries");
        if (jg::requireArray(*v, entriesPointer, kMaxEntriesPerStyle, diagnostics))
        {
            for (std::size_t i = 0; i < v->size(); ++i)
            {
                const std::string entryPointer = jg::pointerChild(entriesPointer, i);
                const nlohmann::json& entryJson = (*v)[i];
                if (!jg::requireObject(entryJson, entryPointer, diagnostics))
                {
                    ok = false;
                    continue;
                }
                jg::warnUnknownKeys(entryJson, entryPointer, { "item", "weight", "minPer100M2", "maxPer100M2" },
                                    diagnostics);
                FurnitureStyleEntry entry;
                bool entryOk = true;
                if (const auto* member = jg::requireMember(entryJson, entryPointer, "item", diagnostics))
                {
                    const auto itemKey =
                        jg::readString(*member, jg::pointerChild(entryPointer, "item"), 1, kKeyMaxBytes, diagnostics);
                    if (itemKey && std::any_of(items.begin(), items.end(),
                                               [&](const FurnitureItem& item) { return item.key == *itemKey; }))
                        entry.item = *itemKey;
                    else
                    {
                        if (itemKey)
                            diagnostics.push_back(Diagnostic::error("unknown_value", jg::pointerChild(entryPointer, "item"),
                                                                    "unknown furniture item \"" + *itemKey + "\""));
                        entryOk = false;
                    }
                }
                else
                    entryOk = false;
                if (const auto* member = jg::requireMember(entryJson, entryPointer, "weight", diagnostics))
                {
                    const auto weight =
                        jg::readNumber(*member, jg::pointerChild(entryPointer, "weight"), 0.001, 1000.0, diagnostics);
                    if (weight)
                        entry.weight = *weight;
                    else
                        entryOk = false;
                }
                else
                    entryOk = false;
                for (const char* name : { "minPer100M2", "maxPer100M2" })
                {
                    double* target = name[1] == 'i' ? &entry.minPer100M2 : &entry.maxPer100M2;
                    if (const auto* member = jg::requireMember(entryJson, entryPointer, name, diagnostics))
                    {
                        const auto value =
                            jg::readNumber(*member, jg::pointerChild(entryPointer, name), 0.0, 1000.0, diagnostics);
                        if (value)
                            *target = *value;
                        else
                            entryOk = false;
                    }
                    else
                        entryOk = false;
                }
                if (entryOk && entry.minPer100M2 > entry.maxPer100M2)
                {
                    diagnostics.push_back(Diagnostic::error("out_of_range", entryPointer,
                                                            "minPer100M2 must not exceed maxPer100M2"));
                    entryOk = false;
                }
                if (entryOk)
                    style.entries.push_back(std::move(entry));
                else
                    ok = false;
            }
        }
        else
            ok = false;
    }
    else
        ok = false;
    if (const auto* v = jg::findMember(json, "rows"))
    {
        const std::string rowsPointer = jg::pointerChild(pointer, "rows");
        if (jg::requireObject(*v, rowsPointer, diagnostics))
        {
            jg::warnUnknownKeys(*v, rowsPointer, { "frontWall", "aisleWidthM", "rowSpacingM" }, diagnostics);
            FurnitureRowLayout rows;
            if (const auto* member = jg::findMember(*v, "frontWall"))
            {
                const auto wall = jg::readInteger(*member, jg::pointerChild(rowsPointer, "frontWall"), 0, 1000, diagnostics);
                if (wall)
                    rows.frontWall = static_cast<int32_t>(*wall);
                else
                    ok = false;
            }
            if (const auto* member = jg::findMember(*v, "aisleWidthM"))
            {
                const auto value = jg::readNumber(*member, jg::pointerChild(rowsPointer, "aisleWidthM"), 0.0, 10.0, diagnostics);
                if (value)
                    rows.aisleWidthM = *value;
                else
                    ok = false;
            }
            if (const auto* member = jg::findMember(*v, "rowSpacingM"))
            {
                const auto value = jg::readNumber(*member, jg::pointerChild(rowsPointer, "rowSpacingM"), 0.1, 10.0, diagnostics);
                if (value)
                    rows.rowSpacingM = *value;
                else
                    ok = false;
            }
            style.rows = rows;
        }
        else
            ok = false;
    }
    return ok ? std::optional<FurnitureStyle> { std::move(style) } : std::nullopt;
}

template <class T>
void checkSortedUnique(std::vector<T>& list, const char* arrayPointer, std::vector<Diagnostic>& diagnostics)
{
    std::stable_sort(list.begin(), list.end(), [](const T& a, const T& b) { return a.key < b.key; });
    for (std::size_t i = 1; i < list.size(); ++i)
        if (list[i].key == list[i - 1].key)
            diagnostics.push_back(Diagnostic::error("duplicate_id", arrayPointer,
                                                    "duplicate key \"" + list[i].key + "\""));
}
} // namespace

Result<FurnitureCatalogData> parseFurnitureCatalog(std::string_view catalogJson, std::string_view stylesJson)
{
    Result<FurnitureCatalogData> result;
    FurnitureCatalogData data;

    // ---- catalogue
    Result<nlohmann::json> catalogRoot = jg::parseGuarded(catalogJson, {});
    result.diagnostics.insert(result.diagnostics.end(), catalogRoot.diagnostics.begin(), catalogRoot.diagnostics.end());
    if (!catalogRoot.ok())
        return result; // parseGuarded reports at least one error
    if (checkDocument(*catalogRoot.value, "nowave-furniture-catalog", result.diagnostics))
    {
        jg::warnUnknownKeys(*catalogRoot.value, "", { "format", "version", "items" }, result.diagnostics);
        if (const auto* items = jg::requireMember(*catalogRoot.value, "", "items", result.diagnostics))
        {
            if (jg::requireArray(*items, "/items", kMaxItems, result.diagnostics))
                for (std::size_t i = 0; i < items->size(); ++i)
                    if (auto item = parseItem((*items)[i], jg::pointerChild("/items", i), result.diagnostics))
                        data.items.push_back(std::move(*item));
        }
    }
    checkSortedUnique(data.items, "/items", result.diagnostics);

    // ---- styles
    Result<nlohmann::json> stylesRoot = jg::parseGuarded(stylesJson, {});
    result.diagnostics.insert(result.diagnostics.end(), stylesRoot.diagnostics.begin(), stylesRoot.diagnostics.end());
    if (stylesRoot.ok() && checkDocument(*stylesRoot.value, "nowave-furniture-styles", result.diagnostics))
    {
        jg::warnUnknownKeys(*stylesRoot.value, "", { "format", "version", "styles" }, result.diagnostics);
        if (const auto* styles = jg::requireMember(*stylesRoot.value, "", "styles", result.diagnostics))
        {
            if (jg::requireArray(*styles, "/styles", kMaxStyles, result.diagnostics))
                for (std::size_t i = 0; i < styles->size(); ++i)
                    if (auto style = parseStyle((*styles)[i], jg::pointerChild("/styles", i), data.items,
                                                result.diagnostics))
                        data.styles.push_back(std::move(*style));
        }
    }
    checkSortedUnique(data.styles, "/styles", result.diagnostics);

    if (hasErrors(result.diagnostics))
        return result;
    result.value = std::move(data);
    return result;
}

const FurnitureCatalogData& builtInFurnitureCatalog()
{
    static const FurnitureCatalogData catalog = []() -> FurnitureCatalogData {
        const embedded::EmbeddedFile* catalogFile = embedded::furniture_data::find("catalog.json");
        const embedded::EmbeddedFile* stylesFile = embedded::furniture_data::find("styles.json");
        if (catalogFile == nullptr || stylesFile == nullptr)
            return {};
        Result<FurnitureCatalogData> parsed =
            parseFurnitureCatalog(embedded::asText(*catalogFile), embedded::asText(*stylesFile));
        return parsed.ok() ? std::move(*parsed.value) : FurnitureCatalogData {};
    }();
    return catalog;
}

const FurnitureItem* findFurnitureItem(const FurnitureCatalogData& catalog, std::string_view key) noexcept
{
    const auto it = std::find_if(catalog.items.begin(), catalog.items.end(),
                                 [&](const FurnitureItem& item) { return item.key == key; });
    return it == catalog.items.end() ? nullptr : &*it;
}

const FurnitureStyle* findFurnitureStyle(const FurnitureCatalogData& catalog, std::string_view key) noexcept
{
    const auto it = std::find_if(catalog.styles.begin(), catalog.styles.end(),
                                 [&](const FurnitureStyle& style) { return style.key == key; });
    return it == catalog.styles.end() ? nullptr : &*it;
}
} // namespace nowave::generator

namespace nowave
{
namespace
{
struct BuiltInKeys
{
    std::vector<std::string_view> styles, items;
    BuiltInKeys()
    {
        const generator::FurnitureCatalogData& catalog = generator::builtInFurnitureCatalog();
        for (const generator::FurnitureStyle& style : catalog.styles)
            styles.push_back(style.key);
        for (const generator::FurnitureItem& item : catalog.items)
            items.push_back(item.key);
    }
};

const BuiltInKeys& builtInKeys()
{
    static const BuiltInKeys keys;
    return keys;
}
} // namespace

std::span<const std::string_view> furnitureStyleKeys() noexcept
{
    return builtInKeys().styles;
}

std::span<const std::string_view> furnitureItemKeys() noexcept
{
    return builtInKeys().items;
}
} // namespace nowave
