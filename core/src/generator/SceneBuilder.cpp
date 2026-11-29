// buildScene (phase-2 plan 3.12, P2-07): resolves the materials of a scene document, builds the room
// shell (P2-05) and the furniture (P2-06), applies the manual changes and assembles the RoomMesh.
#include <nowave/generator/SceneBuilder.h>

#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/GeneratorLimits.h>

#include "generator/Furnishing.h"
#include "generator/FurnitureGeometry.h"
#include "generator/FurnitureOverrides.h"
#include "generator/GeneratorTypes.h"
#include "generator/RoomShell.h"
#include "material/MaterialFormat.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace nowave
{
namespace
{
namespace gen = nowave::generator;

std::string indexPath(std::string_view base, std::size_t index)
{
    return std::string(base) + "/" + std::to_string(index);
}

/** Finds materials: embedded ones first, then the library (E6 keeps the two sets apart). */
class MaterialResolver
{
public:
    MaterialResolver(const SceneDocument& scene, const MaterialLibrary& library) : scene_(scene), library_(library) {}

    const MaterialDefinition* find(std::string_view id) const noexcept
    {
        for (const MaterialDefinition& material : scene_.materials)
            if (material.id == id)
                return &material;
        return library_.find(id);
    }

private:
    const SceneDocument& scene_;
    const MaterialLibrary& library_;
};

/** Mesh material slots in order of first use; the slot is the Triangle::materialId. */
class MeshMaterials
{
public:
    uint32_t slotOf(const MaterialDefinition& material)
    {
        for (std::size_t i = 0; i < definitions_.size(); ++i)
            if (definitions_[i]->id == material.id)
                return static_cast<uint32_t>(i);
        definitions_.push_back(&material);
        return static_cast<uint32_t>(definitions_.size() - 1);
    }

    const std::string& idOf(uint32_t slot) const { return definitions_[slot]->id; }

    std::vector<AcousticMaterial> toAcoustic() const
    {
        std::vector<AcousticMaterial> materials;
        materials.reserve(definitions_.size());
        for (const MaterialDefinition* definition : definitions_)
            materials.push_back(definition->toAcoustic());
        return materials;
    }

    std::size_t size() const noexcept { return definitions_.size(); }

private:
    std::vector<const MaterialDefinition*> definitions_;
};

/** Errors of the embedded materials: the material rules, E6 and duplicate ids. */
void checkEmbeddedMaterials(const SceneDocument& scene, const MaterialLibrary& library, std::vector<Diagnostic>& errors)
{
    if (scene.materials.size() > kMaxSceneMaterials)
    {
        errors.push_back(Diagnostic::error("too_many", "/materials", "a scene embeds at most 256 materials"));
        return;
    }
    for (std::size_t i = 0; i < scene.materials.size(); ++i)
    {
        const MaterialDefinition& material = scene.materials[i];
        const std::string pointer = indexPath("/materials", i);
        for (Diagnostic diagnostic : material_format::validateMaterial(material))
        {
            diagnostic.path = pointer + diagnostic.path;
            errors.push_back(std::move(diagnostic));
        }
        if (library.isBuiltIn(material.id))
            errors.push_back(Diagnostic::error("builtin_id", pointer + "/id",
                                               "\"" + material.id + "\" is the id of a built-in material and cannot be redefined"));
        for (std::size_t j = 0; j < i; ++j)
            if (scene.materials[j].id == material.id)
            {
                errors.push_back(Diagnostic::error("duplicate_id", pointer + "/id",
                                                   "the scene embeds \"" + material.id + "\" twice"));
                break;
            }
    }
}

/** Parameters of the furnishing and the manual changes that buildScene checks itself. */
void checkFurnishing(const SceneDocument& scene, std::vector<Diagnostic>& errors)
{
    const FurnishingSpec& furnishing = scene.furnishing;
    if (!(furnishing.density >= 0.0f && furnishing.density <= kMaxFurnishingDensity))
        errors.push_back(Diagnostic::error("out_of_range", "/furnishing/density", "the density must be between 0 and 1"));
    if (furnishing.keepClear.size() > kMaxKeepClearZones)
        errors.push_back(Diagnostic::error("too_many", "/furnishing/keepClear", "at most 32 keep-clear zones"));
    for (std::size_t i = 0; i < furnishing.keepClear.size(); ++i)
    {
        const KeepClearZone& zone = furnishing.keepClear[i];
        const bool finite = std::isfinite(zone.center.x) && std::isfinite(zone.center.y) && std::isfinite(zone.halfSize.x)
                            && std::isfinite(zone.halfSize.y) && std::isfinite(zone.radius);
        if (!finite || zone.halfSize.x < 0.0f || zone.halfSize.y < 0.0f || zone.radius < 0.0f)
            errors.push_back(Diagnostic::error("out_of_range", indexPath("/furnishing/keepClear", i),
                                               "a keep-clear zone needs finite values and no negative size"));
    }
    if (!furnishing.style.empty() && furnishing.enabled
        && gen::findFurnitureStyle(gen::builtInFurnitureCatalog(), furnishing.style) == nullptr)
        errors.push_back(Diagnostic::error("unknown_value", "/furnishing/style",
                                           "unknown furniture style \"" + furnishing.style + "\""));
    if (scene.added.size() > kMaxManualFurniture)
        errors.push_back(Diagnostic::error("too_many", "/furniture/added", "at most 200 added pieces"));
    if (scene.overrides.size() > kMaxGeneratedFurniture + kMaxManualFurniture)
        errors.push_back(Diagnostic::error("too_many", "/furniture/overrides", "too many overrides"));
}

/** Resolves the shares of one surface; unknown ids are errors at the pointer of the share. */
bool resolveShares(const std::vector<MaterialShare>& shares, std::string_view pointer, const MaterialResolver& resolver,
                   MeshMaterials& slots, std::vector<gen::ResolvedShare>& resolved, std::vector<Diagnostic>& errors)
{
    bool ok = true;
    for (std::size_t i = 0; i < shares.size(); ++i)
    {
        const MaterialShare& share = shares[i];
        const MaterialDefinition* material = resolver.find(share.materialId);
        if (material == nullptr)
        {
            errors.push_back(Diagnostic::error("unknown_material", indexPath(pointer, i) + "/material",
                                               "unknown material \"" + share.materialId + "\""));
            ok = false;
            continue;
        }
        gen::ResolvedShare entry;
        entry.materialIndex = slots.slotOf(*material);
        entry.percent = static_cast<double>(share.percent);
        entry.fill = share.fill;
        entry.placement = share.placement ? *share.placement : material->placement;
        resolved.push_back(std::move(entry));
    }
    return ok;
}

FurnitureInstance toPublic(const gen::FurnitureInstance& instance, const gen::FurnitureItem& item, uint32_t firstTriangle,
                           uint32_t triangleCount)
{
    FurnitureInstance result;
    result.id = instance.id;
    result.item = instance.item;
    result.transform.position = { static_cast<float>(instance.position.x), static_cast<float>(instance.position.y),
                                  static_cast<float>(instance.position.z) };
    result.transform.yawDegrees = static_cast<float>(instance.yawDegrees);
    const glm::dvec2 half = gen::footprintHalfSize(item);
    result.footprintHalfSize = { static_cast<float>(half.x), static_cast<float>(half.y) };
    result.height = static_cast<float>(gen::itemHeight(item));
    result.firstTriangle = firstTriangle;
    result.triangleCount = triangleCount;
    result.manual = instance.manual;
    return result;
}
} // namespace

Result<BuiltScene> buildScene(const SceneDocument& scene, const MaterialLibrary& library)
{
    Result<BuiltScene> failed;
    std::vector<Diagnostic>& errors = failed.diagnostics;

    checkEmbeddedMaterials(scene, library, errors);
    checkFurnishing(scene, errors);

    const MaterialResolver resolver(scene, library);
    MeshMaterials slots;
    gen::ShellInput input;
    input.widthM = static_cast<double>(scene.room.width);
    input.lengthM = static_cast<double>(scene.room.length);
    input.heightM = static_cast<double>(scene.room.height);
    input.floorPlan = scene.room.floorPlan;
    input.patchSizeM = static_cast<double>(scene.room.patchSizeM);
    input.seed = scene.room.seed;
    resolveShares(scene.room.walls, "/room/walls", resolver, slots, input.walls, errors);
    resolveShares(scene.room.floor, "/room/floor", resolver, slots, input.floor, errors);
    resolveShares(scene.room.ceiling, "/room/ceiling", resolver, slots, input.ceiling, errors);
    if (hasErrors(errors))
        return failed;

    Result<gen::ShellResult> shell = gen::buildRoomShell(input);
    if (!shell.ok())
    {
        failed.diagnostics = std::move(shell.diagnostics);
        return failed;
    }

    BuiltScene built;
    built.warnings = std::move(shell.value->warnings);
    gen::ShellResult& shellResult = *shell.value;

    auto mesh = std::make_shared<RoomMesh>();
    mesh->name = scene.name;
    mesh->vertices = std::move(shellResult.vertices);
    mesh->triangles = std::move(shellResult.triangles);

    // Furniture: generated pieces, manual changes, then the geometry of each piece.
    const gen::FurnitureCatalogData& catalog = gen::builtInFurnitureCatalog();
    const bool hasManualChanges = !scene.overrides.empty() || !scene.added.empty();
    if (!scene.furnishing.enabled)
    {
        if (hasManualChanges)
            built.warnings.push_back(Diagnostic::warning(
                "furnishing_disabled", "/furnishing/enabled", "the furnishing is off: overrides and added pieces are ignored"));
    }
    else
    {
        gen::FurnishingInput furnishingInput;
        furnishingInput.floorPlan = shellResult.floorPlan;
        furnishingInput.walls = shellResult.walls;
        furnishingInput.heightM = input.heightM;
        furnishingInput.openings = shellResult.openings;
        furnishingInput.keepClear = scene.furnishing.keepClear;
        furnishingInput.style = scene.furnishing.style;
        furnishingInput.density = static_cast<double>(scene.furnishing.density);
        furnishingInput.seed = scene.furnishing.seed;
        gen::FurnishingResult generated = gen::furnish(furnishingInput, catalog);
        for (Diagnostic& warning : generated.warnings)
            built.warnings.push_back(std::move(warning));

        gen::FurnitureOverrideResult placed = gen::applyFurnitureOverrides(generated, scene.overrides, scene.added,
                                                                           shellResult.floorPlan, catalog);
        for (Diagnostic& warning : placed.warnings)
            built.warnings.push_back(std::move(warning));

        std::vector<uint32_t> partSlots;
        for (const gen::FurnitureInstance& instance : placed.furniture)
        {
            const gen::FurnitureItem* item = gen::findFurnitureItem(catalog, instance.item);
            if (item == nullptr)
                continue;
            partSlots.clear();
            for (const gen::FurniturePart& part : item->parts)
            {
                const MaterialDefinition* material = resolver.find(part.materialId);
                if (material == nullptr)
                {
                    failed.diagnostics.push_back(Diagnostic::error("unknown_material", "/furnishing",
                                                                   "furniture \"" + item->key + "\" uses the unknown material \""
                                                                       + part.materialId + "\""));
                    return failed;
                }
                partSlots.push_back(slots.slotOf(*material));
            }
            const uint32_t first = static_cast<uint32_t>(mesh->triangles.size());
            const uint32_t count = gen::appendFurnitureGeometry(*item, instance.position, instance.yawDegrees, partSlots,
                                                                mesh->vertices, mesh->triangles);
            if (mesh->triangles.size() > kMaxSceneTriangles)
            {
                failed.diagnostics.push_back(Diagnostic::error("too_many_triangles", "/furnishing",
                                                               "the scene has more than 250000 triangles"));
                return failed;
            }
            built.furniture.push_back(toPublic(instance, *item, first, count));
        }
    }

    mesh->materials = slots.toAcoustic();
    mesh->recomputeBounds();
    if (!mesh->isValid())
    {
        failed.diagnostics.push_back(Diagnostic::error("internal", "", "the scene produced no triangles"));
        return failed;
    }

    for (const gen::ShareResult& share : shellResult.shares)
    {
        SurfaceShareReport report;
        report.surface = share.surface;
        report.materialId = slots.idOf(share.materialIndex);
        report.targetPercent = static_cast<float>(share.targetPercent);
        report.achievedPercent = static_cast<float>(share.achievedPercent);
        built.shares.push_back(std::move(report));
    }

    built.mesh = std::move(mesh);
    Result<BuiltScene> result;
    result.value = std::move(built);
    return result;
}
} // namespace nowave
