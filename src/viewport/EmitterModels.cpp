#include "viewport/EmitterModels.h"

#include "viewport/ModelCatalog.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>

namespace nowave::viewport
{
namespace
{
constexpr float kMinModelHeightM = 0.05f;

Placement place(EmitterModel model, const EmitterPose& pose, float floorY, int colourGroup)
{
    const ModelMesh& mesh = emitterModel(model);
    const float a = std::max(mesh.anchor.y, 0.01f);
    const float height = std::max(pose.position.y - floorY, kMinModelHeightM) / a;
    // Emitter yaw turns -z towards +x; glm::rotate by +theta turns -z towards -x, hence the sign.
    const glm::mat4 turn = glm::rotate(glm::mat4(1.0f), -glm::radians(pose.yawDegrees), { 0.0f, 1.0f, 0.0f });
    Placement p;
    p.model = std::string(emitterModelKey(model));
    p.colourGroup = colourGroup;
    // The anchor (x, a, z of the hull) lands on the acoustic point; hull y = 0 lands on floorY.
    p.transform = glm::translate(glm::mat4(1.0f), { pose.position.x, pose.position.y, pose.position.z })
                  * turn * glm::scale(glm::mat4(1.0f), { mesh.footprintM.x, height, mesh.footprintM.y })
                  * glm::translate(glm::mat4(1.0f), -mesh.anchor);
    return p;
}

void placeSource(std::vector<Placement>& out, OutputType type, const EmitterPose& centre,
                 const std::array<EmitterPose, 2>& paPoses, float floorY, int group)
{
    switch (type)
    {
        case OutputType::Vocal:
            out.push_back(place(EmitterModel::Person, centre, floorY, group));
            break;
        case OutputType::SpeakerBox:
            out.push_back(place(EmitterModel::SpeakerBox, centre, floorY, group));
            break;
        case OutputType::PA:
        default:
            for (const EmitterPose& pose : paPoses)
                out.push_back(place(EmitterModel::PaTopOnStand, pose, floorY, group));
            break;
    }
}
} // namespace

std::vector<Placement> emitterPlacements(const MultiSourceSetup& setup, float floorY)
{
    std::vector<Placement> out;
    const EmitterTypeSetup& main = setup.receiverAndMain;
    placeSource(out, main.outputType, main.source, main.paSources, floorY, 0);
    for (int g = 1; g < kMaxSourceGroups; ++g)
    {
        const SourceGroupSetup& group = setup.groups[static_cast<std::size_t>(g)];
        if (group.enabled)
            placeSource(out, group.type, group.pose, group.paPoses, floorY, g);
    }
    switch (main.inputType)
    {
        case InputType::Microphone:
            out.push_back(place(EmitterModel::MicOnStand, main.receiver, floorY, kReceiverColourGroup));
            break;
        case InputType::Ears:
            out.push_back(place(EmitterModel::DummyHead, main.receiver, floorY, kReceiverColourGroup));
            break;
        case InputType::PA:
        default:
            for (const EmitterPose& pose : main.paReceivers)
                out.push_back(place(EmitterModel::MicPair, pose, floorY, kReceiverColourGroup));
            break;
    }
    return out;
}
} // namespace nowave::viewport
