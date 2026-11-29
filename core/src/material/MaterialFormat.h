// Building blocks of material format JSON v1 (phase-2 plan 3.3) shared by the material parser and
// writer, the material class table, the library and the scene format (P2-07). Private to the core
// modules (include "material/MaterialFormat.h" via nowave_core_internal); added by P2-02, not
// frozen. nlohmann/json appears here because this header is private.
//
// Conventions: readers never throw for input errors; they append diagnostics with JSON pointers
// (relative to the `pointer` they are given) and return nullopt if the value is unusable.
// std::bad_alloc may pass through.
#pragma once

#include <nowave/material/Diagnostics.h>
#include <nowave/material/MaterialClass.h>
#include <nowave/material/MaterialDefinition.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace nowave::material_format
{
inline constexpr std::string_view kMaterialFormatName = "nowave-material";
inline constexpr std::string_view kClassTableFormatName = "nowave-material-classes";
inline constexpr int64_t kFormatVersion = 1;

// Limits of the format beyond those in <nowave/material/MaterialDefinition.h>.
inline constexpr int32_t kMinMatchPriority = 0;
inline constexpr int32_t kMaxMatchPriority = 1000;
inline constexpr std::size_t kMaxReferences = 16;
inline constexpr std::size_t kReferenceSourceMaxBytes = 64; // ^[a-z0-9][a-z0-9_.-]{0,63}$
inline constexpr std::size_t kReferenceKeyMaxBytes = 128;
inline constexpr std::size_t kReferenceNoteMaxBytes = 512;
inline constexpr std::size_t kTextureLicenseMaxBytes = 64;
inline constexpr std::size_t kClassNoteMaxBytes = 1024;
inline constexpr double kPlacementMaxLengthM = 100.0; // lengths of a placement rule, 0..100 m
inline constexpr double kPlacementMinSizeM = 0.05;    // panel / opening width and height
inline constexpr int32_t kPlacementMaxClusterCells = 4096;
inline constexpr int32_t kPlacementMaxGridPeriod = 64;
inline constexpr std::size_t kPlacementMaxWalls = 32; // wall indices 0..31, at most 32 entries

// ------------------------------------------------------------------------------ canonical JSON
/** `value` rounded to four decimals (half away from zero), -0 becomes 0. */
double canonicalNumber(double value) noexcept;

/**
 * Tolerance of the percent-sum rule of a surface mix (R3-H2): the shares, each rounded with
 * canonicalNumber() (the resolution the writer keeps), may add up to 100 + kPercentSumTolerance.
 * Rounding moves a share by at most 0.00005, so 16 shares move the sum by at most 0.0008: every mix
 * whose exact sum is at most 100 passes, and the verdict only depends on the written values, so a
 * written scene always reads again. Used by the scene parser and the distribution; the C API
 * setter mirrors it.
 */
inline constexpr double kPercentSumTolerance = 1e-3;

/**
 * Canonical text of a JSON value: members in insertion order, two-space indent, LF, a trailing
 * newline. Arrays whose items are all scalars stay on one line ("[0.1, 0.2]"), other arrays and
 * objects get one item per line; empty containers are "[]" and "{}". Numbers and strings are
 * written by nlohmann (shortest round-trip form; invalid UTF-8 is replaced, never thrown).
 */
std::string dumpCanonical(const nlohmann::ordered_json& value);

// ------------------------------------------------------------------------------ readers
/**
 * Checks "format" (== formatName, else "wrong_format") and "version" (integer, 1 = ok, higher =
 * "newer_version") of the object at `pointer`. Returns false after any error.
 */
bool readFormatHeader(const nlohmann::json& object, std::string_view pointer, std::string_view formatName,
                      std::vector<Diagnostic>& diagnostics);

/** A finite number in [min, max], compared as float (so 0.05 meets a limit of 0.05f). */
std::optional<float> readFloat(const nlohmann::json& value, std::string_view pointer, float min, float max,
                               std::vector<Diagnostic>& diagnostics);

/** Array of { "source", optional "key", optional "note" } (at most kMaxReferences). */
std::optional<std::vector<LiteratureReference>> referencesFromJson(const nlohmann::json& value,
                                                                   std::string_view pointer,
                                                                   std::vector<Diagnostic>& diagnostics);

// ------------------------------------------------------------------------------ field rules
/** Name rule: 1..kMaterialNameMaxBytes bytes and no ASCII control character (UTF-8 is checked
 *  by the JSON guard and by validateMaterial()). */
bool isValidMaterialName(std::string_view name) noexcept;
/** Keyword rule: 1..kMaterialKeywordMaxBytes bytes of printable ASCII without upper-case letters. */
bool isValidKeyword(std::string_view keyword) noexcept;
/** Reference source rule: ^[a-z0-9][a-z0-9_.-]{0,63}$. */
bool isValidReferenceSource(std::string_view source) noexcept;
/** Texture asset rule: ^[A-Za-z0-9_.-]{1,64}$ and not only dots ("." and ".." are path names). */
bool isValidTextureAsset(std::string_view asset) noexcept;
/** Texture URL rule: starts with "https://", at most kTextureUrlMaxBytes bytes, printable ASCII
 *  without spaces. */
bool isValidTextureUrl(std::string_view url) noexcept;

// ------------------------------------------------------------------------------ placement
/**
 * Placement object { "rule": ..., parameters ... }. Starts from `base` (the class placement) and
 * overrides the keys present; "rule" is optional (default base.rule). Checks ranges and the
 * cross-field rules of validatePlacement(). Unknown keys only warn.
 */
std::optional<PlacementSpec> placementFromJson(const nlohmann::json& value, std::string_view pointer,
                                               const PlacementSpec& base,
                                               std::vector<Diagnostic>& diagnostics);

/** Canonical placement object: "rule", the parameters the rule uses (plan 3.6), "walls" if any. */
nlohmann::ordered_json placementToJson(const PlacementSpec& placement);

/** Range and cross-field checks of a placement (band: heightTo > heightFrom after canonicalNumber(),
 *  so a band the writer keeps also reads again; walls unique). */
void validatePlacement(const PlacementSpec& placement, std::string_view pointer,
                       std::vector<Diagnostic>& diagnostics);

// ------------------------------------------------------------------------------ materials
/**
 * A material document (object with "format" and "version") at `pointer`, e.g. "" for a file or
 * "/materials/2" inside a scene. Fields the document omits take the defaults of its class
 * (builtInClassDefaults()). A wrong format or a newer version is reported alone.
 */
std::optional<MaterialDefinition> materialFromJson(const nlohmann::json& document,
                                                   std::string_view pointer,
                                                   std::vector<Diagnostic>& diagnostics);

/** Canonical document of a material (key order of plan 3.3, numbers via canonicalNumber()). */
nlohmann::ordered_json materialToJson(const MaterialDefinition& material);

/**
 * All rules of plan 3.3 on a material struct (MaterialLibrary::add(), the C API). Diagnostics
 * carry the JSON pointer the field would have in a material document ("/absorption/2").
 */
std::vector<Diagnostic> validateMaterial(const MaterialDefinition& material);

// ------------------------------------------------------------------------------ class table
/**
 * Class table (material-classes.json, format "nowave-material-classes" v1):
 *   { "format", "version", "classes": [ { "class", "absorption", "scatteringFloor",
 *     "scatteringCeiling", "displacementDepthM", "tileSizeM", "viewportStyle", "placement",
 *     optional "references", optional "note" } ] }
 * All listed fields are required per class; scattering limits may be one number or six,
 * floor <= ceiling per band. A class with errors, or missing from the table, keeps its built-in
 * fallback. An empty "classes" list (placeholder) is valid; a non-empty list must name every
 * class ("missing_class" warning otherwise).
 */
struct ClassTable
{
    std::array<MaterialClassDefaults, kMaterialClassCount> classes {};
    std::array<bool, kMaterialClassCount> fromData {}; // true: values from the table
    std::vector<Diagnostic> diagnostics;

    const MaterialClassDefaults& operator[](MaterialClass materialClass) const noexcept;
};

/** Parses a class table; never fails (unusable parts fall back, see ClassTable). */
ClassTable parseClassTable(std::string_view text);

/** Built-in fallback of a class (used where the table has no valid entry). */
const MaterialClassDefaults& fallbackClassDefaults(MaterialClass materialClass) noexcept;

/** The class table of the embedded material-classes.json. Static, created on first use. */
const ClassTable& builtInClassTable();

/** builtInClassTable()[materialClass]; invalid enum values give the Generic class. */
const MaterialClassDefaults& builtInClassDefaults(MaterialClass materialClass) noexcept;

// ------------------------------------------------------------------------------ built-in ids
/** True if `id` is reserved (decision E6): a built-in material id or a test id (see below). */
bool isReservedId(std::string_view id) noexcept;

namespace testing
{
/**
 * Test hook: additional ids treated as built-in by isReservedId(), MaterialLibrary::isBuiltIn(),
 * add() and loadDirectory(), so that decision E6 can be tested while the embedded data set is
 * still empty (P2-03 supplies it). Not thread-safe: call it only while no other thread uses a
 * library. An empty list removes the hook.
 */
void setAdditionalReservedIds(std::vector<std::string> ids);
} // namespace testing
} // namespace nowave::material_format
