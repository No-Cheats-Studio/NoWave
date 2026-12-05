#include "viewport/ModelCatalog.h"

#include "viewport/ModelKit.h"

#include <nowave/generator/FurnitureCatalog.h>

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <map>
#include <string>

namespace nowave::viewport
{
namespace
{
constexpr glm::vec4 kPlaceholderTint { 0.72f, 0.72f, 0.72f, 1.0f };
constexpr glm::vec4 kGroupTint { 1.0f, 1.0f, 1.0f, 1.0f };

constexpr std::size_t kEmitterModelCount = 6;

struct EmitterSpec
{
    std::string_view key;
    glm::vec3 anchor;
    glm::vec2 footprintM;
};

// Placeholder anchors: the acoustic point near the top of the hull (stand or body below).
constexpr std::array<EmitterSpec, kEmitterModelCount> kEmitterSpecs { {
    { "emitter:person", { 0.0f, 0.94f, 0.0f }, { 0.50f, 0.30f } },
    { "emitter:speaker-box", { 0.0f, 0.90f, 0.0f }, { 0.40f, 0.35f } },
    { "emitter:pa-top-on-stand", { 0.0f, 0.92f, 0.0f }, { 0.40f, 0.35f } },
    { "emitter:mic-on-stand", { 0.0f, 0.97f, 0.0f }, { 0.20f, 0.20f } },
    { "emitter:dummy-head", { 0.0f, 0.93f, 0.0f }, { 0.35f, 0.30f } },
    { "emitter:mic-pair", { 0.0f, 0.97f, 0.0f }, { 0.25f, 0.25f } },
} };

const EmitterSpec& specOf(EmitterModel model) noexcept
{
    const auto index = static_cast<std::size_t>(model);
    return kEmitterSpecs[index < kEmitterModelCount ? index : kEmitterModelCount - 1];
}

/** Placeholder: one box that fills the normalised hull (x, z -0.5..0.5, y 0..1). */
ModelMesh hullBox(glm::vec4 tint)
{
    ModelMesh mesh;
    modelkit::appendBox(mesh.vertices, glm::translate(glm::mat4(1.0f), { 0.0f, 0.5f, 0.0f }), tint);
    return mesh;
}

struct Catalogue
{
    std::map<std::string, ModelMesh, std::less<>> furniture;
    std::array<ModelMesh, kEmitterModelCount> emitters;

    Catalogue()
    {
        for (const std::string_view item : furnitureItemKeys())
            furniture.emplace(std::string(item), hullBox(kPlaceholderTint));
        for (std::size_t i = 0; i < kEmitterModelCount; ++i)
        {
            emitters[i] = hullBox(kGroupTint);
            emitters[i].anchor = kEmitterSpecs[i].anchor;
            emitters[i].footprintM = kEmitterSpecs[i].footprintM;
        }
    }
};

const Catalogue& catalogue()
{
    static const Catalogue instance; // thread-safe initialisation, immutable afterwards
    return instance;
}
} // namespace

const ModelMesh* furnitureModel(std::string_view item) noexcept
{
    const Catalogue& c = catalogue();
    const auto it = c.furniture.find(item);
    return it == c.furniture.end() ? nullptr : &it->second;
}

const ModelMesh& emitterModel(EmitterModel model) noexcept
{
    const auto index = static_cast<std::size_t>(model);
    return catalogue().emitters[index < kEmitterModelCount ? index : kEmitterModelCount - 1];
}

std::string_view emitterModelKey(EmitterModel model) noexcept
{
    return specOf(model).key;
}

const ModelMesh* modelForKey(std::string_view key) noexcept
{
    for (std::size_t i = 0; i < kEmitterModelCount; ++i)
        if (kEmitterSpecs[i].key == key)
            return &catalogue().emitters[i];
    return furnitureModel(key);
}

std::vector<Placement> furniturePlacements(std::span<const FurnitureInstance> furniture)
{
    std::vector<Placement> placements;
    placements.reserve(furniture.size());
    for (const FurnitureInstance& piece : furniture)
    {
        if (!(piece.height > 0.0f) || !(piece.footprintHalfSize.x > 0.0f) || !(piece.footprintHalfSize.y > 0.0f)
            || furnitureModel(piece.item) == nullptr)
            continue;
        Placement p;
        p.model = piece.item;
        p.colourGroup = -1;
        // Same rotation as the generator's furniture geometry: x -> (cos, 0, -sin), z -> (sin, 0, cos).
        p.transform = glm::translate(glm::mat4(1.0f), piece.transform.position)
                      * glm::rotate(glm::mat4(1.0f), glm::radians(piece.transform.yawDegrees), { 0.0f, 1.0f, 0.0f })
                      * glm::scale(glm::mat4(1.0f), { 2.0f * piece.footprintHalfSize.x, piece.height,
                                                      2.0f * piece.footprintHalfSize.y });
        placements.push_back(std::move(p));
    }
    return placements;
}
} // namespace nowave::viewport
