// Stub of ui/MaterialCatalog.h (P5-01): the built-in materials only, so the Generator panel can
// use the frozen header before P5-10 adds the user folder and the scene materials.

#include "ui/MaterialCatalog.h"

#include <nowave/material/MaterialLibrary.h>

#include <utility>

namespace nowave
{
MaterialCatalog::MaterialCatalog(std::filesystem::path userFolderPath) : userFolder(std::move(userFolderPath)) {}

MaterialCatalog MaterialCatalog::withDefaultUserDirectory()
{
    return MaterialCatalog(defaultUserMaterialDirectory().value_or(std::filesystem::path()));
}

const std::filesystem::path& MaterialCatalog::userDirectory() const noexcept
{
    return userFolder;
}

std::vector<Diagnostic> MaterialCatalog::reload()
{
    return {};
}

void MaterialCatalog::setScene(std::shared_ptr<const SceneDocument> scene)
{
    sceneDocument = std::move(scene);
}

std::vector<CatalogEntry> MaterialCatalog::entries() const
{
    const MaterialLibrary& library = MaterialLibrary::builtIn();
    std::vector<CatalogEntry> list;
    list.reserve(library.size());
    for (std::size_t i = 0; i < library.size(); ++i)
        list.push_back({ library.at(i), CatalogEntry::Origin::builtIn });
    return list;
}

std::optional<CatalogEntry> MaterialCatalog::find(std::string_view id) const
{
    if (const MaterialDefinition* material = MaterialLibrary::builtIn().find(id))
        return CatalogEntry { *material, CatalogEntry::Origin::builtIn };
    return std::nullopt;
}

Result<std::filesystem::path> MaterialCatalog::saveUser(const MaterialDefinition& material)
{
    static_cast<void>(material);
    return Result<std::filesystem::path>::failure(
        Diagnostic::error("not_available", "", "Saving user materials is not available yet."));
}
} // namespace nowave
