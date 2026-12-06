// Material catalogue of the editor panels (phase-5 plan 3.1/3.2, P5-Q6; frozen interface from
// P5-01, P5-10 implements). One list over three origins:
//   builtIn  MaterialLibrary::builtIn(), read-only (the editor offers "Duplicate");
//   user     the user folder, one JSON per material (Q11), read with MaterialLibrary::loadDirectory
//            and its limits (kMaxUserMaterialFiles, kMaterialJsonMaxBytes, no links);
//   scene    the materials embedded in the current scene document (SceneDocument::materials).
// The Generator panel picks materials from entries(); the Material editor saves user materials and
// embeds the used ones into the scene when applied (P5-Q6: the state stays portable).
//
// Ids are unique in entries(): a scene material shadows a user material of the same id, built-in
// ids cannot be taken by either (MaterialLibrary rules). Order: built-in, user, scene, each by id.
//
// Test seam: the user folder is a constructor argument, so tests use a temporary folder and never
// the real app data folder (plan section 11). withDefaultUserDirectory() takes
// defaultUserMaterialDirectory() (NOWAVE_USER_DATA_DIR, else the app data folder).
//
// User files are hostile input: limits as above, diagnostics without file system paths
// (Diagnostic::path is a JSON pointer, never a file path).
//
// Threads: message thread only (the panels). reload() and saveUser() touch the file system
// synchronously; the folder holds at most kMaxUserMaterialFiles small files.
//
// Errors: saveUser() reports them as diagnostics with fixed English texts (no paths); reload()
// returns one warning per file it could not use. Nothing here throws for file system errors.
// Since P5-10 the private part holds the loaded user materials; the interface is unchanged.
#pragma once

#include <nowave/generator/SceneDocument.h>
#include <nowave/material/Diagnostics.h>
#include <nowave/material/MaterialDefinition.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace nowave
{
/** One material of the catalogue and where it comes from. */
struct CatalogEntry
{
    enum class Origin
    {
        builtIn,
        user,
        scene
    };

    MaterialDefinition material;
    Origin origin = Origin::builtIn;
};

class MaterialCatalog
{
public:
    /**
     * Catalogue over the user folder `userFolderPath` (one JSON per material); an empty path means
     * no user folder.
     * Does not read the folder yet: call reload().
     */
    explicit MaterialCatalog(std::filesystem::path userFolderPath);
    /** Catalogue over defaultUserMaterialDirectory() (none if it cannot be determined). */
    static MaterialCatalog withDefaultUserDirectory();

    /** The user folder given to the constructor (may be empty). */
    const std::filesystem::path& userDirectory() const noexcept;

    /**
     * Reads the user folder again (a missing folder is not an error: no user materials).
     * Returns the warnings about files that were rejected (without paths).
     */
    std::vector<Diagnostic> reload();

    /** The scene whose embedded materials are listed with Origin::scene; nullptr = none. */
    void setScene(std::shared_ptr<const SceneDocument> scene);

    /** Every material (see the file comment for order and shadowing). */
    std::vector<CatalogEntry> entries() const;
    /** The material with this id; nullopt if unknown. */
    std::optional<CatalogEntry> find(std::string_view id) const;

    /**
     * Writes `material` as <userDirectory>/<id>.json (creating the folder, replacing an existing
     * user file of that id) and lists it as a user material. Fails for built-in ids, invalid
     * materials and a missing user folder. The value is the written file.
     */
    Result<std::filesystem::path> saveUser(const MaterialDefinition& material);

private:
    std::filesystem::path userFolder;
    std::vector<MaterialDefinition> userMaterials; // read by reload(), kept sorted by id
    std::shared_ptr<const SceneDocument> sceneDocument;
};
} // namespace nowave
