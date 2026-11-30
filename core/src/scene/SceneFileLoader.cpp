#include <nowave/scene/SceneFileLoader.h>

#include "scene/FbxSceneLoader.h"
#include "scene/ObjSceneLoader.h"

#include <nowave/scene/PathPolicy.h>

#include <algorithm>

namespace nowave
{
SceneLoadResult SceneFileLoader::loadFromFile(const std::filesystem::path& filePath)
{
    // UTF-8, not path::string(): that converts through the ANSI code page and throws under MSVC
    // for a name outside it.
    auto extension = utf8FromPath(filePath.extension());
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](char character)
                   {
                       return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a')
                                                                    : character;
                   });

    if (extension == ".obj")
        return ObjSceneLoader::loadFromFile(filePath);
    if (extension == ".fbx")
        return FbxSceneLoader::loadFromFile(filePath);

    return { false, nullptr, "Unsupported room file format: " + extension, {} };
}
} // namespace nowave
