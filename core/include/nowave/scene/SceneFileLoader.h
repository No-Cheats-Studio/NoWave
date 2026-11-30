#pragma once

#include <nowave/scene/RoomMesh.h>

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
    std::string errorMessage;
    /** Loaded, but something was left out (e.g. an OBJ material library refused by PathPolicy, the
        room then uses the default material). English, never contains a path. */
    std::vector<std::string> warnings;
};

/**
 * Loads an OBJ or FBX room (chosen by file extension). The path is opened as it is (Windows: the
 * wide APIs, never the ANSI code page), so any Unicode name works. The loader itself opens nothing else from the
 * file's content without PathPolicy: an OBJ's mtllib names go through checkForeignFilePath (relative
 * to the OBJ's folder), FBX files never load external files. A path from foreign data (a plugin
 * state, a project) has to pass checkForeignFilePath before it is handed in here.
 */
class SceneFileLoader
{
public:
    static SceneLoadResult loadFromFile(const std::filesystem::path& filePath);
};
} // namespace nowave
