// User folder helpers of the material library: default folder, bounded reading, atomic writing.
// Private to nowave_material. Stub from P2-01; P2-02 implements it and may change these
// declarations (not frozen).
#pragma once

#include <nowave/material/Diagnostics.h>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace nowave::user_directory
{
/** The material folder: NOWAVE_USER_DATA_DIR, else the platform data folder, plus "materials". */
std::optional<std::filesystem::path> defaultMaterialDirectory();

/** Contents of the regular file `file` if it has at most maxBytes bytes. */
Result<std::string> readFileLimited(const std::filesystem::path& file, std::size_t maxBytes);

/** Writes `content` to `file` via a temporary file and rename; fails if it exists and !overwrite. */
Result<std::filesystem::path> writeFileAtomic(const std::filesystem::path& file, std::string_view content,
                                              bool overwrite);
} // namespace nowave::user_directory
