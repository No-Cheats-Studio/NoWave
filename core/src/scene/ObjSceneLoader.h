#pragma once

#include <nowave/scene/SceneFileLoader.h>

#include <filesystem>
#include <string>

namespace nowave
{
class ObjSceneLoader
{
public:
    /** Parses the OBJ text read from `filePath` (at most limits.maxFileBytes, SceneFileLoader); the
        path only names the room and locates its material libraries. */
    static SceneLoadResult loadFromText(std::string text, const std::filesystem::path& filePath,
                                        const SceneLoadLimits& limits);
};
} // namespace nowave
