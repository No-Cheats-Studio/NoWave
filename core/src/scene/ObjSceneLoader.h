#pragma once

#include <nowave/scene/SceneFileLoader.h>

#include <filesystem>

namespace nowave
{
class ObjSceneLoader
{
public:
    static SceneLoadResult loadFromFile(const std::filesystem::path& filePath);
};
} // namespace nowave

