// Material catalogue of the editor panels (ui/MaterialCatalog.h, P5-Q6; P5-10): the built-in
// materials, the user folder (one JSON per material) and the materials embedded in the scene.

#include "ui/MaterialCatalog.h"

#include <nowave/material/MaterialJson.h>
#include <nowave/material/MaterialLibrary.h>

#include <algorithm>
#include <string>
#include <system_error>
#include <utility>

namespace nowave
{
namespace
{
/**
 * The diagnostics of the file layer name the folder or the file (save errors), those of the parser
 * only describe JSON values. Messages of the panels never show paths, so the file layer's texts are
 * replaced by fixed ones.
 */
Diagnostic withoutPath(Diagnostic diagnostic)
{
    if (diagnostic.code == "io_error")
        diagnostic.message = "The materials folder or a file in it cannot be accessed.";
    else if (diagnostic.code == "not_a_directory")
        diagnostic.message = "The materials location is not a folder.";
    else if (diagnostic.code == "file_exists")
        diagnostic.message = "A file with this name already exists.";
    return diagnostic;
}

const MaterialDefinition* findById(const std::vector<MaterialDefinition>& list, std::string_view id) noexcept
{
    for (const MaterialDefinition& material : list)
        if (material.id == id)
            return &material;
    return nullptr;
}

void sortById(std::vector<MaterialDefinition>& list)
{
    std::sort(list.begin(), list.end(),
              [](const MaterialDefinition& a, const MaterialDefinition& b) { return a.id < b.id; });
}
} // namespace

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
    std::vector<Diagnostic> warnings;
    userMaterials.clear();
    if (userFolder.empty())
        return warnings;

    // An empty library keeps the built-in ids reserved, so a user file with such an id is rejected.
    MaterialLibrary library;
    const LoadReport report = library.loadDirectory(userFolder);
    for (const Diagnostic& diagnostic : report.diagnostics)
    {
        if (diagnostic.code == "directory_missing")
            continue; // no folder yet: no user materials
        warnings.push_back(withoutPath(diagnostic));
    }
    for (const LoadReport::Entry& entry : report.entries)
    {
        if (entry.outcome == LoadReport::Outcome::Loaded)
        {
            if (const MaterialDefinition* material = library.find(entry.materialId))
                userMaterials.push_back(*material);
        }
        else if (entry.outcome == LoadReport::Outcome::Rejected)
        {
            // One warning per rejected file: the first error (a JSON pointer, no file name).
            Diagnostic warning = Diagnostic::warning("rejected_file", "", "A material file was not used.");
            for (const Diagnostic& diagnostic : entry.diagnostics)
                if (diagnostic.severity == Diagnostic::Severity::Error)
                {
                    warning = Diagnostic::warning("rejected_file", withoutPath(diagnostic).path,
                                                  "A material file was not used: " + withoutPath(diagnostic).message);
                    break;
                }
            warnings.push_back(std::move(warning));
        }
    }
    sortById(userMaterials);
    return warnings;
}

void MaterialCatalog::setScene(std::shared_ptr<const SceneDocument> scene)
{
    sceneDocument = std::move(scene);
}

std::vector<CatalogEntry> MaterialCatalog::entries() const
{
    const MaterialLibrary& library = MaterialLibrary::builtIn();

    // The scene's materials first: they shadow user materials of the same id. A scene material with
    // a built-in id cannot exist (buildScene refuses it); it is skipped to keep the ids unique.
    std::vector<MaterialDefinition> sceneList;
    if (sceneDocument != nullptr)
        for (const MaterialDefinition& material : sceneDocument->materials)
            if (!library.isBuiltIn(material.id) && findById(sceneList, material.id) == nullptr)
                sceneList.push_back(material);
    sortById(sceneList);

    std::vector<CatalogEntry> list;
    list.reserve(library.size() + userMaterials.size() + sceneList.size());
    for (std::size_t i = 0; i < library.size(); ++i)
        list.push_back({ library.at(i), CatalogEntry::Origin::builtIn });
    for (const MaterialDefinition& material : userMaterials)
        if (!library.isBuiltIn(material.id) && findById(sceneList, material.id) == nullptr)
            list.push_back({ material, CatalogEntry::Origin::user });
    for (const MaterialDefinition& material : sceneList)
        list.push_back({ material, CatalogEntry::Origin::scene });
    return list;
}

std::optional<CatalogEntry> MaterialCatalog::find(std::string_view id) const
{
    if (const MaterialDefinition* material = MaterialLibrary::builtIn().find(id))
        return CatalogEntry { *material, CatalogEntry::Origin::builtIn };
    if (sceneDocument != nullptr)
        if (const MaterialDefinition* material = findById(sceneDocument->materials, id))
            return CatalogEntry { *material, CatalogEntry::Origin::scene };
    if (const MaterialDefinition* material = findById(userMaterials, id))
        return CatalogEntry { *material, CatalogEntry::Origin::user };
    return std::nullopt;
}

Result<std::filesystem::path> MaterialCatalog::saveUser(const MaterialDefinition& material)
{
    using PathResult = Result<std::filesystem::path>;
    if (userFolder.empty())
        return PathResult::failure(Diagnostic::error("no_user_folder", "", "There is no folder for your materials."));
    if (MaterialLibrary::builtIn().isBuiltIn(material.id))
        return PathResult::failure(
            Diagnostic::error("builtin_id", "/id", "Built-in materials cannot be saved. Duplicate the material first."));

    // add() validates the material (ids, ranges, texture, placement) and keeps the built-in ids reserved.
    MaterialLibrary library;
    const Result<std::size_t> added = library.add(material);
    if (!added.ok())
    {
        PathResult failed;
        for (const Diagnostic& diagnostic : added.diagnostics)
            failed.diagnostics.push_back(withoutPath(diagnostic));
        return failed;
    }

    PathResult saved = library.save(material.id, userFolder, /*overwrite=*/true);
    if (!saved.ok())
    {
        PathResult failed;
        for (const Diagnostic& diagnostic : saved.diagnostics)
            failed.diagnostics.push_back(withoutPath(diagnostic));
        return failed;
    }

    // The file is canonical; list the material as the next reload() reads it (values rounded to four
    // decimals), so that the catalogue and the folder never differ.
    const MaterialDefinition* stored = library.find(material.id);
    Result<MaterialDefinition> reread = parseMaterialJson(writeMaterialJson(*stored));
    const MaterialDefinition& listed = reread.ok() ? *reread.value : *stored;
    bool replaced = false;
    for (MaterialDefinition& existing : userMaterials)
        if (existing.id == material.id)
        {
            existing = listed;
            replaced = true;
            break;
        }
    if (!replaced)
    {
        userMaterials.push_back(listed);
        sortById(userMaterials);
    }
    return saved;
}
} // namespace nowave
