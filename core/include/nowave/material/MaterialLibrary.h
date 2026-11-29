// Material library: the built-in materials (embedded at build time), user materials (user folder
// or added at run time), name matching of imported materials and the class defaults.
// Frozen interface (phase-2 plan 3.2): changes only after agreement.
//
// Thread safety: builtIn() is an immutable static instance, safe from any thread. Other libraries
// may be read from several threads at once while nobody modifies them; add() and loadDirectory()
// need exclusive access. Pointers and references into a library stay valid until it is modified.
#pragma once

#include <nowave/material/Diagnostics.h>
#include <nowave/material/MaterialClass.h>
#include <nowave/material/MaterialDefinition.h>
#include <nowave/material/PbrEstimator.h>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nowave
{
// User folder (decision E4): at most this many files are looked at, each at most
// kMaterialJsonMaxBytes; not recursive, regular files with the extension .json only.
inline constexpr std::size_t kMaxUserMaterialFiles = 1024;

/** Environment variable that overrides the user data folder; materials live in <value>/materials. */
inline constexpr const char* kUserDataDirEnvironmentVariable = "NOWAVE_USER_DATA_DIR";

/** Outcome of MaterialLibrary::loadDirectory(), one entry per directory entry looked at. */
struct LoadReport
{
    enum class Outcome : int32_t
    {
        Loaded = 0, // parsed and added
        Rejected,   // a .json file that could not be used (invalid, too large, id taken, ...)
        Ignored     // not a candidate (sub-folder, symlink, other extension, beyond the limit)
    };

    struct Entry
    {
        std::filesystem::path file;
        Outcome outcome { Outcome::Ignored };
        std::string materialId;               // id of a loaded material (or of a rejected one)
        std::vector<Diagnostic> diagnostics;  // reasons and warnings, JSON pointers per file
    };

    std::vector<Entry> entries;          // sorted by file name
    std::vector<Diagnostic> diagnostics; // problems with the folder itself (missing, not a folder)

    std::size_t count(Outcome outcome) const noexcept
    {
        std::size_t n = 0;
        for (const Entry& entry : entries)
            n += entry.outcome == outcome ? 1u : 0u;
        return n;
    }
    std::size_t loaded() const noexcept { return count(Outcome::Loaded); }
    std::size_t rejected() const noexcept { return count(Outcome::Rejected); }
    std::size_t ignored() const noexcept { return count(Outcome::Ignored); }
};

class MaterialLibrary
{
public:
    /** The built-in materials, sorted by id. Immutable, created on first use, thread-safe. */
    static const MaterialLibrary& builtIn();

    /** Problems found while loading the built-in data (empty in a correct build). */
    static const std::vector<Diagnostic>& builtInDiagnostics();

    /** A modifiable copy of the built-in library, e.g. to add user materials. */
    static MaterialLibrary withBuiltIns();

    /** An empty library (built-in ids stay reserved, see add()). */
    MaterialLibrary();
    ~MaterialLibrary();
    MaterialLibrary(const MaterialLibrary& other);
    MaterialLibrary(MaterialLibrary&& other) noexcept;
    MaterialLibrary& operator=(const MaterialLibrary& other);
    MaterialLibrary& operator=(MaterialLibrary&& other) noexcept;

    std::size_t size() const noexcept;
    /** Material at `index` (0..size()-1); throws std::out_of_range otherwise. */
    const MaterialDefinition& at(std::size_t index) const;
    /** Material with exactly this id, or nullptr. */
    const MaterialDefinition* find(std::string_view id) const noexcept;

    /**
     * Built-in or user material for an imported material name ("Oak_Floor.001"): exact id ignoring
     * case, else the highest matchPriority among materials with a keyword contained in the name
     * (ignoring case), ties broken by the smaller id. nullptr if nothing matches.
     */
    const MaterialDefinition* match(std::string_view importedName) const noexcept;

    /** True if `id` is the id of a built-in material (in any library, decision E6). */
    bool isBuiltIn(std::string_view id) const noexcept;

    /**
     * Validates and adds a user material; returns its index. Fails for invalid materials, for
     * built-in ids (E6, also in an empty library) and for ids already in the library unless
     * `overwriteUser` is set and the existing material is a user material.
     */
    Result<std::size_t> add(MaterialDefinition material, bool overwriteUser = false);

    /**
     * Loads user materials from a folder (not recursive, regular files ending in .json ignoring
     * case, symlinks are not followed, at most kMaxUserMaterialFiles files of at most
     * kMaterialJsonMaxBytes, sorted by file name). Built-in ids are rejected; for duplicate user
     * ids the first file wins. Never writes. Never throws for file system errors.
     */
    LoadReport loadDirectory(const std::filesystem::path& directory);

    /**
     * Writes the user material `id` canonically to <directory>/<id>.json (creates the folder only
     * here; temp file + rename). Fails if the file exists and `overwrite` is false. Returns the path.
     */
    Result<std::filesystem::path> save(std::string_view id, const std::filesystem::path& directory,
                                       bool overwrite) const;

    /** Defaults of a class (from the embedded material-classes.json or a built-in fallback). */
    const MaterialClassDefaults& classDefaults(MaterialClass materialClass) const noexcept;

    /** estimateFromPbr() with classDefaults(input.materialClass). */
    Result<PbrEstimate> estimateFromPbr(const PbrInput& input, std::string id, std::string name) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/**
 * Default user material folder (decision E4): <NOWAVE_USER_DATA_DIR>/materials if the variable is
 * set and not empty, else %APPDATA%\NoWave\materials (Windows), ~/Library/Application Support/
 * NoWave/materials (macOS) or $XDG_DATA_HOME/nowave/materials (default ~/.local/share). nullopt
 * if no base folder can be determined. Only computes the path; never creates the folder.
 */
std::optional<std::filesystem::path> defaultUserMaterialDirectory();
} // namespace nowave
