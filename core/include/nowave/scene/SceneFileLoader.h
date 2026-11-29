#pragma once

#include <nowave/scene/RoomMesh.h>

#include <filesystem>
#include <memory>
#include <string>

namespace nowave
{
struct SceneLoadResult
{
    bool success { false };
    std::shared_ptr<RoomMesh> mesh;
    std::string errorMessage;
};

/** Loads an OBJ or FBX room (chosen by file extension). */
class SceneFileLoader
{
public:
    static SceneLoadResult loadFromFile(const std::filesystem::path& filePath);
};
} // namespace nowave
