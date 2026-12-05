#pragma once

#include <nowave/scene/RoomMesh.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace nowave
{
struct SceneLoadResult
{
    bool success { false };
    std::shared_ptr<RoomMesh> mesh;
    /** English. Only a missing or unreadable file is named by its path (UTF-8, as before P4-02); a
        file over a limit never is. */
    std::string errorMessage;
    /** Loaded, but something was left out (e.g. an OBJ material library refused by PathPolicy or by a
        limit, the room then uses the default material). English, never contains a path. */
    std::vector<std::string> warnings;
};

/**
 * Limits of one room file load (P4-Q5). Room files count as hostile (they may come with a foreign
 * plugin state or a download), so every load path uses limits; the defaults are the product limits
 * and the one-argument loadFromFile uses them. A file over a limit is refused with an English
 * message without the path, e.g. "The room file is larger than 64 MiB.".
 *
 * Fixed guards on top of these (not configurable, P4-02): an OBJ's lines, points, tags, group
 * names and skin weights ('vw', R5-N2) are skipped without being stored (NoWave uses none of
 * them); a polygon with fewer than 3 corners counts as one triangle; the polygons with 5 or more
 * corners of an OBJ may sum to at most 1024^3 in corners cubed (the OBJ parser splits them into triangles in up to cubic time, so one
 * polygon may have up to 1024 corners); an OBJ tries at most 256 different material library names;
 * the material libraries of an OBJ may hold at most 16,384 materials together. A material library
 * over a limit only loses its materials: warning, default material, the room still loads.
 */
struct SceneLoadLimits
{
    /** Largest OBJ or FBX file, checked by its size before reading and again while reading. */
    std::uintmax_t maxFileBytes = std::uintmax_t { 64 } * 1024 * 1024;
    /** Largest MTL file of an OBJ; a larger one is not used (warning). */
    std::uintmax_t maxMaterialFileBytes = std::uintmax_t { 4 } * 1024 * 1024;
    /** Most triangles of a room: an OBJ is counted before it is parsed (n - 2 per polygon of n
        corners), an FBX after ufbx has parsed it and before NoWave converts it. */
    std::size_t maxTriangles = 1'000'000;
    /** Memory ufbx may hold while it parses an FBX file, for each of its two allocators (temporary
        and result). Over it, ufbx stops with UFBX_ERROR_MEMORY_LIMIT and the file is refused. */
    std::size_t maxParserMemoryBytes = std::size_t { 1 } << 30;
};

/**
 * Loads an OBJ or FBX room (chosen by file extension). The path is opened as it is (Windows: the
 * wide APIs, never the ANSI code page), so any Unicode name works. The loader itself opens nothing else from the
 * file's content without PathPolicy: an OBJ's mtllib names go through checkForeignFilePath (relative
 * to the OBJ's folder), FBX files never load external files. A path from foreign data (a plugin
 * state, a project) has to pass checkForeignFilePath before it is handed in here.
 *
 * Threads: any thread, no shared state. Errors: a refused or unreadable file gives success = false
 * and errorMessage (no exception for file content; std::bad_alloc only if the system runs out of
 * memory below the limits).
 */
class SceneFileLoader
{
public:
    /** Loads with the product limits (SceneLoadLimits defaults). */
    static SceneLoadResult loadFromFile(const std::filesystem::path& filePath);
    /** Loads with the given limits; smaller limits let tests reach every limit with small files. */
    static SceneLoadResult loadFromFile(const std::filesystem::path& filePath, const SceneLoadLimits& limits);
};
} // namespace nowave
