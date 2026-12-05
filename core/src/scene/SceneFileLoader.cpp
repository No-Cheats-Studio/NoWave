#include <nowave/scene/SceneFileLoader.h>

#include "scene/FbxSceneLoader.h"
#include "scene/ObjSceneLoader.h"
#include "scene/SceneLoadSupport.h"

#include <nowave/scene/PathPolicy.h>

#include <algorithm>
#include <utility>

namespace nowave
{
namespace
{
SceneLoadResult failure(std::string message)
{
    SceneLoadResult result;
    result.errorMessage = std::move(message);
    return result;
}
} // namespace

SceneLoadResult SceneFileLoader::loadFromFile(const std::filesystem::path& filePath)
{
    return loadFromFile(filePath, SceneLoadLimits {});
}

SceneLoadResult SceneFileLoader::loadFromFile(const std::filesystem::path& filePath, const SceneLoadLimits& limits)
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

    const bool isObj = extension == ".obj";
    if (!isObj && extension != ".fbx")
        return failure("Unsupported room file format: " + extension);

    // The whole file, at most maxFileBytes (P4-Q5): the parsers then work on memory, so a file that
    // grows while it is read cannot exceed the limit either. A missing or unreadable file keeps the
    // texts of the loaders before P4-02 (with the UTF-8 path); the limit messages name no path.
    std::string bytes;
    switch (detail::readFileLimited(filePath, limits.maxFileBytes, bytes))
    {
        case detail::FileRead::Ok:
            break;
        case detail::FileRead::Missing:
            return failure("File not found: " + utf8FromPath(filePath));
        case detail::FileRead::CannotOpen:
            return failure(std::string(isObj ? "Cannot open OBJ file: " : "Cannot open FBX file: ")
                           + utf8FromPath(filePath));
        case detail::FileRead::TooLarge:
            return failure("The room file is larger than " + detail::describeBytes(limits.maxFileBytes) + ".");
    }

    return isObj ? ObjSceneLoader::loadFromText(std::move(bytes), filePath, limits)
                 : FbxSceneLoader::loadFromBytes(std::move(bytes), filePath, limits);
}
} // namespace nowave
