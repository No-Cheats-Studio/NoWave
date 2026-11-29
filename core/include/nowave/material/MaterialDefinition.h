// Material definition: the full, editable description of a material (format JSON v1, phase-2 plan
// 3.3), its placement rule for the room generator and the defaults of a material class.
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
//
// Units: lengths in metres, absorption and scattering as energy coefficients 0..1 per octave band
// in kBandCenters order (125 Hz ... 4 kHz).
#pragma once

#include <nowave/material/AcousticMaterial.h>
#include <nowave/material/MaterialClass.h>
#include <nowave/types.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nowave
{
/** One value per octave band (kBandCenters order); same type as BandAbsorption. */
using BandValues = std::array<float, kBandCount>;

// Limits of the material format (also checked by the C API).
inline constexpr std::size_t kMaterialIdMaxBytes = 63;         // id: ^[a-z0-9][a-z0-9_-]{0,62}$
inline constexpr std::size_t kMaterialNameMaxBytes = 127;      // name: UTF-8, 1..127 bytes
inline constexpr std::size_t kMaterialMaxKeywords = 16;
inline constexpr std::size_t kMaterialKeywordMaxBytes = 32;    // lower-case ASCII
inline constexpr std::size_t kMaterialJsonMaxBytes = 256 * 1024;
inline constexpr std::size_t kTextureAssetMaxBytes = 64;       // ^[A-Za-z0-9_.-]{1,64}$
inline constexpr std::size_t kTextureUrlMaxBytes = 256;        // starts with https://
inline constexpr float kTextureTileSizeMinM = 0.05f;
inline constexpr float kTextureTileSizeMaxM = 20.0f;

/**
 * How the room generator distributes a material on a surface (phase-2 plan 3.6). Allocation order
 * is Openings, Band, Panels, Grid, Central, Perimeter, Scatter, Fill. The integer values are fixed.
 */
enum class PlacementRule : int32_t
{
    Fill = 0,  // all remaining cells
    Scatter,   // clusters of clusterCells cells around random seed cells
    Band,      // horizontal band on walls between heightFromM and heightToM
    Panels,    // rectangular panels (panelWidthM x panelHeightM from heightFromM, gap spacingM)
    Openings,  // windows or doors (size panelWidthM x panelHeightM, sillM, cornerMarginM)
    Grid,      // checkerboard / raster with period gridPeriod cells
    Central,   // cells closest to the centroid of the surface (carpet, ceiling cloud)
    Perimeter  // cells closest to the edge of the surface
};

enum class OpeningKind : int32_t
{
    Window = 0,
    Door
};

/** Placement rule and its parameters; parameters a rule does not use are ignored. */
struct PlacementSpec
{
    PlacementRule rule { PlacementRule::Fill };
    float heightFromM { 0.0f };   // Band, Panels: lower edge above the floor
    float heightToM { 1.0f };     // Band: upper edge above the floor
    float panelWidthM { 1.0f };   // Panels: panel width; Openings: opening width
    float panelHeightM { 1.0f };  // Panels: panel height; Openings: opening height
    float spacingM { 0.5f };      // Panels: gap between neighbouring panels
    OpeningKind opening { OpeningKind::Window };
    float sillM { 0.9f };         // Openings, windows: sill height (doors start at the floor)
    float cornerMarginM { 0.3f }; // Openings: minimum distance to a wall corner
    int32_t clusterCells { 4 };   // Scatter: cells per cluster
    int32_t gridPeriod { 2 };     // Grid: period in cells
    std::vector<int32_t> walls;   // walls only: restrict to these wall indices (empty = all)
};

/** Surfaces a material may be used on (bit mask in MaterialDefinition::surfaces). */
enum SurfaceMask : uint8_t
{
    Wall = 1,
    Floor = 2,
    Ceiling = 4,
    Furniture = 8
};

inline constexpr uint8_t kAllSurfaces = static_cast<uint8_t>(Wall | Floor | Ceiling | Furniture);

/** CC0 texture set of a material (only a reference; the core never opens the URL). */
struct TextureReference
{
    std::string source;  // "ambientCG", "PolyHaven" or "user"
    std::string asset;   // asset id at the source, ^[A-Za-z0-9_.-]{1,64}$
    std::string license; // "CC0-1.0" (free text for source "user")
    std::string url;     // https://..., at most kTextureUrlMaxBytes
    float tileSizeM { 1.0f }; // edge length of one texture tile, kTextureTileSizeMinM..MaxM
};

/** Where a value comes from; `source` is a key of material-references.json. */
struct LiteratureReference
{
    std::string source; // e.g. "vorlaender2008", "nowave-estimate"
    std::string key;    // entry in the source, e.g. "brick_wall_rough"
    std::string note;   // free text (conversion, assumptions)
};

enum class Provenance : int32_t
{
    Literature = 0, // values from the literature (see references)
    Estimated,      // estimated (PBR estimate, class defaults)
    User            // entered or changed by the user
};

// Bits of MaterialDefinition::estimatedFields: which fields are estimates.
inline constexpr uint32_t kEstimatedAbsorption = 1u << 0;
inline constexpr uint32_t kEstimatedScattering = 1u << 1;

/** Defaults of a material class (material-classes.json); fill the fields a material omits. */
struct MaterialClassDefaults
{
    BandAbsorption absorption {};          // typical representative of the class
    BandValues scatteringFloor {};         // lower scattering limit per band
    BandValues scatteringCeiling { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f }; // upper limit per band
    float displacementDepthM { 0.0f };     // height range of a displacement map (PBR estimate)
    float tileSizeM { 1.0f };              // typical texture tile size
    SurfaceTexture viewportStyle { SurfaceTexture::Neutral };
    PlacementSpec placement;               // default placement rule
};

/**
 * A material of the library. Values are not validated by the struct itself; parseMaterialJson(),
 * MaterialLibrary::add() and the C API validate them (phase-2 plan 3.3).
 */
struct MaterialDefinition
{
    std::string id;   // unique, see isValidMaterialId(); also the file name <id>.json
    std::string name; // display name, UTF-8, 1..kMaterialNameMaxBytes bytes
    MaterialClass materialClass { MaterialClass::Generic };
    BandAbsorption absorption {};
    BandValues scattering {};
    std::optional<TextureReference> texture;
    SurfaceTexture viewportStyle { SurfaceTexture::Neutral };
    PlacementSpec placement;
    uint8_t surfaces { kAllSurfaces };      // SurfaceMask bits
    std::vector<std::string> keywords;      // name matching of imported materials (lower case)
    int32_t matchPriority { 0 };            // highest priority wins, ties: smaller id
    std::vector<LiteratureReference> references;
    Provenance provenance { Provenance::User };
    uint32_t estimatedFields { 0 };         // kEstimated* bits

    /**
     * Runtime material for a RoomMesh: id, name, absorption, viewportStyle as texture and the
     * mid-frequency scattering (midFrequencyScattering(), decision E1).
     */
    AcousticMaterial toAcoustic() const;
};

/** Scattering used by the simulation: mean of 500 Hz and 1 kHz (ODEON convention, decision E1). */
constexpr float midFrequencyScattering(const BandValues& scattering) noexcept
{
    return 0.5f * (scattering[2] + scattering[3]);
}

/**
 * True if `id` is a valid material id: ^[a-z0-9][a-z0-9_-]{0,62}$ and not a Windows device name
 * (con, prn, aux, nul, com1..com9, lpt1..lpt9), because the id is also a file name.
 */
bool isValidMaterialId(std::string_view id) noexcept;

// Keys used in JSON and the C API (lower case, snake_case). toKey returns "" for invalid values,
// *FromKey returns nullopt for unknown keys (exact match).
std::string_view toKey(SurfaceTexture texture) noexcept; // "neutral", "mineral_wool", ...
std::optional<SurfaceTexture> surfaceTextureFromKey(std::string_view key) noexcept;
std::string_view toKey(PlacementRule rule) noexcept;     // "fill", "scatter", "band", ...
std::optional<PlacementRule> placementRuleFromKey(std::string_view key) noexcept;
std::string_view toKey(OpeningKind kind) noexcept;       // "window", "door"
std::optional<OpeningKind> openingKindFromKey(std::string_view key) noexcept;
std::string_view toKey(SurfaceMask surface) noexcept;    // "wall", "floor", "ceiling", "furniture"
std::optional<SurfaceMask> surfaceFromKey(std::string_view key) noexcept;
std::string_view toKey(Provenance provenance) noexcept;  // "literature", "estimated", "user"
std::optional<Provenance> provenanceFromKey(std::string_view key) noexcept;
} // namespace nowave
