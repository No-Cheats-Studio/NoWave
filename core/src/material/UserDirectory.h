// File system helpers of the material library: default user folder, bounded listing and reading
// without following symlinks, atomic writing. Private to nowave_material (P2-02, not frozen).
//
// Security (plan 11, "Dateisystem"): only regular files, symlinks and junctions are never
// followed (the reader checks the type on the opened handle, so a file swapped for a link after
// listing is refused), nothing is recursive, every read is bounded, writes go through a temp file
// in the target folder and a rename. Nothing here throws for file system errors; std::bad_alloc
// may pass through. Paths are std::filesystem::path throughout (wide on Windows, so non-ASCII
// user names work).
#pragma once

#include <nowave/material/Diagnostics.h>
#include <nowave/material/MaterialLibrary.h>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nowave::user_directory
{
/** At most this many folder entries are looked at (files, folders, links together). */
inline constexpr std::size_t kMaxScannedEntries = 8 * kMaxUserMaterialFiles;

/**
 * <NOWAVE_USER_DATA_DIR>/materials if the variable is set and not empty, else the platform data
 * folder: %APPDATA%\NoWave\materials (SHGetKnownFolderPath(FOLDERID_RoamingAppData)),
 * ~/Library/Application Support/NoWave/materials (macOS), $XDG_DATA_HOME/nowave/materials with
 * an absolute XDG_DATA_HOME, else ~/.local/share/nowave/materials. nullopt without a base
 * folder (no HOME). Never creates anything.
 */
std::optional<std::filesystem::path> defaultMaterialDirectory();

enum class EntryKind
{
    RegularFile,
    Directory,
    Symlink, // symlinks and junctions (never followed)
    Other    // devices, sockets, pipes, unknown reparse points
};

struct DirectoryEntry
{
    std::filesystem::path path;
    EntryKind kind { EntryKind::Other };
};

struct DirectoryListing
{
    std::vector<DirectoryEntry> entries; // sorted by file name
    bool truncated { false };            // more than maxEntries entries; the rest was not listed
};

/**
 * Entries of `directory` (not recursive, link types from symlink_status). A missing folder gives
 * an empty listing with the warning "directory_missing"; a path that is not a folder fails with
 * "not_a_directory", other errors with "io_error". The messages never contain the path (it may
 * hold the user name; R3-M3).
 */
Result<DirectoryListing> listDirectory(const std::filesystem::path& directory, std::size_t maxEntries);

/** True if the file name has a stem and ends in ".json" (ASCII case ignored). */
bool hasJsonExtension(const std::filesystem::path& file);

/**
 * Contents of `file` if it is a regular file (checked on the opened handle, links are not
 * followed) of at most `maxBytes` bytes. Errors: "not_regular_file", "too_large", "io_error"; the
 * messages never contain the path (the folder loader prefixes the file name itself; R3-M3).
 */
Result<std::string> readRegularFile(const std::filesystem::path& file, std::size_t maxBytes);

/**
 * Writes `content` to `file`: a new temp file "<name>.tmp-<random>" in the same folder (created
 * exclusively), flushed to disk, then renamed onto `file`. Without `overwrite` the rename fails if
 * `file` exists ("file_exists", also if it appears meanwhile). The folder must exist. The temp file
 * is removed on every failure ("io_error").
 */
Result<std::filesystem::path> writeFileAtomic(const std::filesystem::path& file, std::string_view content,
                                              bool overwrite);

/** UTF-8 text of a path for messages. */
std::string pathText(const std::filesystem::path& path);
} // namespace nowave::user_directory
