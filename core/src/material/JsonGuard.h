// JsonGuard: the only way the core parses JSON (material, scene and catalogue files from the
// user folder, the C API and the embedded data). Private to the core modules; frozen after P2-01.
//
// parseGuarded() checks, in this order and before nlohmann sees the text:
//   1. size <= limits.maxBytes (raw input, BOM included)          -> "too_large"
//   2. strict UTF-8 (no overlong forms, surrogates, > U+10FFFF)     -> "invalid_utf8"
//   3. nesting depth of arrays/objects <= limits.maxDepth, scanned
//      outside strings (nlohmann itself has no limit)              -> "too_deep"
// then parses (a leading UTF-8 BOM is skipped) and rejects
//   4. syntax errors, NaN/Infinity tokens and numbers that overflow a double -> "parse_error"
//   5. duplicate keys in any object (nlohmann would keep the last)          -> "duplicate_key"
// Every diagnostic carries a JSON pointer ("" for document-level problems).
//
// The read helpers take the value and its JSON pointer, append an error and return nullopt if the
// value has the wrong type or is out of range. They never throw for input errors.
#pragma once

#include <nowave/material/Diagnostics.h>
#include <nowave/material/MaterialDefinition.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace nowave::json_guard
{
inline constexpr std::size_t kDefaultMaxDepth = 64;

struct Limits
{
    std::size_t maxBytes { kMaterialJsonMaxBytes };
    std::size_t maxDepth { kDefaultMaxDepth };
};

/** Parses `text` with the checks above. Never throws for input errors (std::bad_alloc may pass). */
Result<nlohmann::json> parseGuarded(std::string_view text, const Limits& limits);

/** Byte offset of the first invalid UTF-8 sequence, or nullopt if `text` is valid UTF-8. */
std::optional<std::size_t> findInvalidUtf8(std::string_view text) noexcept;

/** Maximum nesting depth of arrays and objects outside strings, stopping once above `stopAbove`. */
std::size_t scanDepth(std::string_view text, std::size_t stopAbove) noexcept;

// ---------------------------------------------------------------------------------- pointers
/** `pointer` + "/" + `key` with RFC 6901 escaping ("~" -> "~0", "/" -> "~1"). */
std::string pointerChild(std::string_view pointer, std::string_view key);
/** `pointer` + "/" + `index`. */
std::string pointerChild(std::string_view pointer, std::size_t index);

// ---------------------------------------------------------------------------------- objects
/** Member `key` of an object, or nullptr if absent (or `object` is not an object). */
const nlohmann::json* findMember(const nlohmann::json& object, std::string_view key) noexcept;

/** Member `key`; adds "missing_field" at pointerChild(pointer, key) if absent. */
const nlohmann::json* requireMember(const nlohmann::json& object, std::string_view pointer,
                                    std::string_view key, std::vector<Diagnostic>& diagnostics);

/** True if `value` is an object; else adds "wrong_type". */
bool requireObject(const nlohmann::json& value, std::string_view pointer,
                   std::vector<Diagnostic>& diagnostics);

/** True if `value` is an array with at most `maxItems` items; else "wrong_type" / "too_many". */
bool requireArray(const nlohmann::json& value, std::string_view pointer, std::size_t maxItems,
                  std::vector<Diagnostic>& diagnostics);

/** Adds an "unknown_key" warning for every member of `object` that is not in `known`. */
void warnUnknownKeys(const nlohmann::json& object, std::string_view pointer,
                     std::initializer_list<std::string_view> known,
                     std::vector<Diagnostic>& diagnostics);

// ---------------------------------------------------------------------------------- values
/** A finite number in [min, max]; else "wrong_type" or "out_of_range". */
std::optional<double> readNumber(const nlohmann::json& value, std::string_view pointer,
                                 double min, double max, std::vector<Diagnostic>& diagnostics);

/** An integral number (no fraction) in [min, max]; else "wrong_type" or "out_of_range". */
std::optional<int64_t> readInteger(const nlohmann::json& value, std::string_view pointer,
                                   int64_t min, int64_t max, std::vector<Diagnostic>& diagnostics);

std::optional<bool> readBool(const nlohmann::json& value, std::string_view pointer,
                             std::vector<Diagnostic>& diagnostics);

/** A string of minBytes..maxBytes bytes (UTF-8 is guaranteed by parseGuarded); else
 *  "wrong_type", "too_short" or "too_long". */
std::optional<std::string> readString(const nlohmann::json& value, std::string_view pointer,
                                      std::size_t minBytes, std::size_t maxBytes,
                                      std::vector<Diagnostic>& diagnostics);

/**
 * Six numbers in [min, max] (kBandCenters order), or one number for all six bands if
 * `allowScalar`; else "wrong_type", "wrong_count" or "out_of_range" (pointer of the element).
 */
std::optional<BandValues> readBands(const nlohmann::json& value, std::string_view pointer,
                                    double min, double max, bool allowScalar,
                                    std::vector<Diagnostic>& diagnostics);

/** A string key mapped by `fromKey` (e.g. materialClassFromKey); else "wrong_type"/"unknown_value". */
template <class Enum>
std::optional<Enum> readEnum(const nlohmann::json& value, std::string_view pointer,
                             std::optional<Enum> (*fromKey)(std::string_view) noexcept,
                             std::vector<Diagnostic>& diagnostics)
{
    const std::optional<std::string> key = readString(value, pointer, 1, 64, diagnostics);
    if (!key)
        return std::nullopt;
    const std::optional<Enum> result = fromKey(*key);
    if (!result)
        diagnostics.push_back(Diagnostic::error("unknown_value", std::string(pointer),
                                                "unknown value \"" + *key + "\""));
    return result;
}
} // namespace nowave::json_guard
