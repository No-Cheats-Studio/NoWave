#include "viewport/EmitterModels.h"

#include "viewport/ModelCatalog.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>

namespace nowave::viewport
{
namespace
{
constexpr float kMinModelHeightM = 0.05f;

/** One emitter model at a pose: what emitterPlacements() returns and emitterDrawData() draws. */
struct Placed
{
    EmitterModel model;
    EmitterPose pose;
    int colourGroup;
};

Placement place(const Placed& placed, float floorY)
{
    const ModelMesh& mesh = emitterModel(placed.model);
    const EmitterPose& pose = placed.pose;
    const float a = std::max(mesh.anchor.y, 0.01f);
    const float height = std::max(pose.position.y - floorY, kMinModelHeightM) / a;
    // Emitter yaw turns -z towards +x; glm::rotate by +theta turns -z towards -x, hence the sign.
    const glm::mat4 turn = glm::rotate(glm::mat4(1.0f), -glm::radians(pose.yawDegrees), { 0.0f, 1.0f, 0.0f });
    Placement p;
    p.model = std::string(emitterModelKey(placed.model));
    p.colourGroup = placed.colourGroup;
    // The anchor (x, a, z of the hull) lands on the acoustic point; hull y = 0 lands on floorY.
    p.transform = glm::translate(glm::mat4(1.0f), { pose.position.x, pose.position.y, pose.position.z })
                  * turn * glm::scale(glm::mat4(1.0f), { mesh.footprintM.x, height, mesh.footprintM.y })
                  * glm::translate(glm::mat4(1.0f), -mesh.anchor);
    return p;
}

void placeSource(std::vector<Placed>& out, OutputType type, const EmitterPose& centre,
                 const std::array<EmitterPose, 2>& paPoses, int group)
{
    switch (type)
    {
        case OutputType::Vocal:
            out.push_back({ EmitterModel::Person, centre, group });
            break;
        case OutputType::SpeakerBox:
            out.push_back({ EmitterModel::SpeakerBox, centre, group });
            break;
        case OutputType::PA:
        default:
            for (const EmitterPose& pose : paPoses)
                out.push_back({ EmitterModel::PaTopOnStand, pose, group });
            break;
    }
}

/** The models of a setup in the documented order (group 0, groups 1..3, receivers). */
std::vector<Placed> placedModels(const MultiSourceSetup& setup)
{
    std::vector<Placed> out;
    const EmitterTypeSetup& main = setup.receiverAndMain;
    placeSource(out, main.outputType, main.source, main.paSources, 0);
    for (int g = 1; g < kMaxSourceGroups; ++g)
    {
        const SourceGroupSetup& group = setup.groups[static_cast<std::size_t>(g)];
        if (group.enabled)
            placeSource(out, group.type, group.pose, group.paPoses, g);
    }
    switch (main.inputType)
    {
        case InputType::Microphone:
            out.push_back({ EmitterModel::MicOnStand, main.receiver, kReceiverColourGroup });
            break;
        case InputType::Ears:
            out.push_back({ EmitterModel::DummyHead, main.receiver, kReceiverColourGroup });
            break;
        case InputType::PA:
        default:
            for (const EmitterPose& pose : main.paReceivers)
                out.push_back({ EmitterModel::MicPair, pose, kReceiverColourGroup });
            break;
    }
    return out;
}

bool isGroupTint(const glm::vec4& tint) noexcept
{
    return tint.r == 1.0f && tint.g == 1.0f && tint.b == 1.0f && tint.a == 1.0f;
}
} // namespace

std::vector<Placement> emitterPlacements(const MultiSourceSetup& setup, float floorY)
{
    std::vector<Placement> out;
    for (const Placed& placed : placedModels(setup))
        out.push_back(place(placed, floorY));
    return out;
}

ModelMesh fitEmitterModel(const ModelMesh& model, float pointAboveFloorM)
{
    // Hull y -> metres above the floor: the transform of emitterPlacements() maps hull y to
    // y * point / anchor. The wanted shape maps hull y to metres as the reference (y * R) below the
    // band, with the band stretched by k, and shifted by the band's growth above it, so that the
    // anchor lands on the point: a R + (b1 - b0) R (k - 1) = point. The fitted hull y is then
    // metres * anchor / point.
    const float point = std::max(pointAboveFloorM, kMinModelHeightM);
    const float referenceHeight = model.referenceSizeM.y;
    const float anchor = std::max(model.anchor.y, 0.01f);
    const float b0 = model.stretchBand.x;
    const float b1 = model.stretchBand.y;
    if (!(b1 > b0) || !(referenceHeight > 0.0f) || !(b1 <= anchor))
        return model;
    const float k = 1.0f + (point - anchor * referenceHeight) / ((b1 - b0) * referenceHeight);
    if (!(k >= kMinStretchBandScale))
        return model;

    const float toFitted = referenceHeight * anchor / point; // metres per hull unit -> fitted hull
    const float rigidSlope = toFitted;                       // d fitted / d hull outside the band
    const float bandSlope = toFitted * k;                    // inside the band
    const float growth = (b1 - b0) * (k - 1.0f);             // hull units the band grows by

    ModelMesh fitted = model;
    for (DrawVertex& v : fitted.vertices)
    {
        const float y = v.position.y;
        float slope = rigidSlope;
        if (y <= b0)
            v.position.y = y * toFitted;
        else if (y < b1)
        {
            v.position.y = (b0 + (y - b0) * k) * toFitted;
            slope = bandSlope;
        }
        else
            v.position.y = (y + growth) * toFitted;
        // A scale s in y turns the normal (nx, ny, nz) into (nx, ny / s, nz) (inverse transpose).
        const glm::vec3 n(v.normal.x, v.normal.y / slope, v.normal.z);
        const float length = glm::length(n);
        v.normal = length > 0.0f ? n / length : glm::vec3(0.0f, 1.0f, 0.0f);
    }
    return fitted;
}

DrawBatch emitterDrawData(const MultiSourceSetup& setup, float floorY, const EmitterColours& colours)
{
    DrawBatch batch;
    for (const Placed& placed : placedModels(setup))
    {
        const Placement placement = place(placed, floorY);
        const ModelMesh fitted = fitEmitterModel(emitterModel(placed.model), placed.pose.position.y - floorY);
        const glm::mat3 normalMatrix = glm::inverseTranspose(glm::mat3(placement.transform));
        const glm::vec4 groupColour =
            placed.colourGroup >= 0 && placed.colourGroup < kMaxSourceGroups
                ? colours.sourceGroups[static_cast<std::size_t>(placed.colourGroup)]
                : colours.receiver;
        for (const DrawVertex& v : fitted.vertices)
        {
            DrawVertex world = v;
            world.position = glm::vec3(placement.transform * glm::vec4(v.position, 1.0f));
            const glm::vec3 n = normalMatrix * v.normal;
            const float length = glm::length(n);
            world.normal = length > 0.0f ? n / length : glm::vec3(0.0f, 1.0f, 0.0f);
            if (isGroupTint(v.tint))
                world.tint = groupColour;
            batch.vertices.push_back(world);
        }
    }
    return batch;
}
} // namespace nowave::viewport
