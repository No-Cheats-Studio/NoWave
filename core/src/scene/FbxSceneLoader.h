#pragma once

#include <nowave/scene/SceneFileLoader.h>

#include <filesystem>
#include <string>

namespace nowave
{
class FbxSceneLoader
{
public:
    /** Parses the FBX bytes read from `filePath` (at most limits.maxFileBytes, SceneFileLoader); the
        path only names the room. */
    static SceneLoadResult loadFromBytes(std::string bytes, const std::filesystem::path& filePath,
                                         const SceneLoadLimits& limits);
};
} // namespace nowave
