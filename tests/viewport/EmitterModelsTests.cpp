// Tests of src/viewport/EmitterModels.h (phase-4 plan 3.2, P4-06a): number and kind of the
// placements for every combination of source and receiver type, the acoustic point on the anchor,
// the stand down to floorY, colour groups, orientation and inactive sidechains.

#include "viewport/EmitterModels.h"
#include "viewport/ModelCatalog.h"

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace
{
using namespace nowave;
using namespace nowave::viewport;

constexpr float kTolM = 0.001f;

glm::vec3 anchorWorld(const Placement& p)
{
    const ModelMesh* mesh = modelForKey(p.model);
    REQUIRE(mesh != nullptr);
    return glm::vec3(p.transform * glm::vec4(mesh->anchor, 1.0f));
}

glm::vec3 footWorld(const Placement& p)
{
    const ModelMesh* mesh = modelForKey(p.model);
    return glm::vec3(p.transform * glm::vec4(mesh->anchor.x, 0.0f, mesh->anchor.z, 1.0f));
}

std::size_t count(const std::vector<Placement>& all, EmitterModel model, int group)
{
    return static_cast<std::size_t>(std::count_if(all.begin(), all.end(), [&](const Placement& p) {
        return p.model == emitterModelKey(model) && p.colourGroup == group;
    }));
}

MultiSourceSetup setup(OutputType out, InputType in)
{
    MultiSourceSetup s;
    s.receiverAndMain.outputType = out;
    s.receiverAndMain.inputType = in;
    s.receiverAndMain.source = { { -2.0f, 1.6f, 0.5f }, 90.0f, 0.0f };
    s.receiverAndMain.receiver = { { 2.0f, 1.2f, -0.5f }, -90.0f, 0.0f };
    s.receiverAndMain.paSources[0] = { { -1.0f, 2.5f, 1.0f }, 30.0f, 0.0f };
    s.receiverAndMain.paSources[1] = { { 1.0f, 2.5f, 1.0f }, -30.0f, 0.0f };
    s.receiverAndMain.paReceivers[0] = { { 1.5f, 1.4f, -2.0f }, 180.0f, 0.0f };
    s.receiverAndMain.paReceivers[1] = { { 2.5f, 1.4f, -2.0f }, 180.0f, 0.0f };
    return s;
}
} // namespace

TEST_CASE("Emitter placements: number and kind for every source and receiver type", "[viewport][emitters]")
{
    struct Case
    {
        OutputType out;
        InputType in;
        EmitterModel source;
        std::size_t sources;
        EmitterModel receiver;
        std::size_t receivers;
    };
    const Case cases[] = {
        { OutputType::Vocal, InputType::Microphone, EmitterModel::Person, 1, EmitterModel::MicOnStand, 1 },
        { OutputType::Vocal, InputType::Ears, EmitterModel::Person, 1, EmitterModel::DummyHead, 1 },
        { OutputType::Vocal, InputType::PA, EmitterModel::Person, 1, EmitterModel::MicPair, 2 },
        { OutputType::SpeakerBox, InputType::Microphone, EmitterModel::SpeakerBox, 1, EmitterModel::MicOnStand, 1 },
        { OutputType::SpeakerBox, InputType::Ears, EmitterModel::SpeakerBox, 1, EmitterModel::DummyHead, 1 },
        { OutputType::SpeakerBox, InputType::PA, EmitterModel::SpeakerBox, 1, EmitterModel::MicPair, 2 },
        { OutputType::PA, InputType::Microphone, EmitterModel::PaTopOnStand, 2, EmitterModel::MicOnStand, 1 },
        { OutputType::PA, InputType::Ears, EmitterModel::PaTopOnStand, 2, EmitterModel::DummyHead, 1 },
        { OutputType::PA, InputType::PA, EmitterModel::PaTopOnStand, 2, EmitterModel::MicPair, 2 },
    };
    for (const Case& c : cases)
    {
        DYNAMIC_SECTION(static_cast<int>(c.out) << "/" << static_cast<int>(c.in))
        {
            const auto p = emitterPlacements(setup(c.out, c.in), 0.0f);
            CHECK(p.size() == c.sources + c.receivers);
            CHECK(count(p, c.source, 0) == c.sources);
            CHECK(count(p, c.receiver, kReceiverColourGroup) == c.receivers);
            for (const Placement& placement : p)
                CHECK(modelForKey(placement.model) != nullptr);
        }
    }
}

TEST_CASE("Emitter placements: the acoustic point lies on the anchor and the stand reaches floorY",
          "[viewport][emitters]")
{
    for (const float floorY : { 0.0f, -0.4f, 0.3f })
    {
        const MultiSourceSetup s = setup(OutputType::PA, InputType::PA);
        const auto p = emitterPlacements(s, floorY);
        REQUIRE(p.size() == 4);
        const EmitterPose expected[4] = { s.receiverAndMain.paSources[0], s.receiverAndMain.paSources[1],
                                          s.receiverAndMain.paReceivers[0], s.receiverAndMain.paReceivers[1] };
        for (std::size_t i = 0; i < 4; ++i)
        {
            const glm::vec3 a = anchorWorld(p[i]);
            CHECK(std::abs(a.x - expected[i].position.x) < kTolM);
            CHECK(std::abs(a.y - expected[i].position.y) < kTolM);
            CHECK(std::abs(a.z - expected[i].position.z) < kTolM);
            CHECK(std::abs(footWorld(p[i]).y - floorY) < kTolM);
        }
    }
    // Vocal, SpeakerBox centre, Microphone and Ears: single poses.
    const std::pair<OutputType, InputType> singles[] = { { OutputType::Vocal, InputType::Microphone },
                                                         { OutputType::SpeakerBox, InputType::Ears } };
    for (const auto& [out, in] : singles)
    {
        const MultiSourceSetup s = setup(out, in);
        const auto p = emitterPlacements(s, 0.0f);
        REQUIRE(p.size() == 2);
        CHECK(glm::distance(anchorWorld(p[0]), s.receiverAndMain.source.position) < kTolM);
        CHECK(glm::distance(anchorWorld(p[1]), s.receiverAndMain.receiver.position) < kTolM);
    }
}

TEST_CASE("Emitter placements: the model front points along the yaw of the pose", "[viewport][emitters]")
{
    for (const float yaw : { 0.0f, 90.0f, -90.0f, 180.0f, 33.0f, -127.0f })
    {
        MultiSourceSetup s = setup(OutputType::Vocal, InputType::Ears);
        s.receiverAndMain.source.yawDegrees = yaw;
        s.receiverAndMain.receiver.yawDegrees = yaw + 10.0f;
        const auto p = emitterPlacements(s, 0.0f);
        REQUIRE(p.size() == 2);
        const glm::vec3 front0 = glm::normalize(glm::vec3(p[0].transform * glm::vec4(0, 0, -1, 0)));
        const glm::vec3 front1 = glm::normalize(glm::vec3(p[1].transform * glm::vec4(0, 0, -1, 0)));
        CHECK(glm::distance(front0, directionFromYawPitch(yaw, 0.0f)) < 1e-4f);
        CHECK(glm::distance(front1, directionFromYawPitch(yaw + 10.0f, 0.0f)) < 1e-4f);
    }
}

TEST_CASE("Emitter placements: sidechains only when enabled, with their group colour", "[viewport][emitters]")
{
    MultiSourceSetup s = setup(OutputType::Vocal, InputType::Microphone);
    CHECK(emitterPlacements(s, 0.0f).size() == 2); // groups 1..3 are off by default

    s.groups[1].enabled = true;
    s.groups[1].type = OutputType::SpeakerBox;
    s.groups[1].pose = { { 0.0f, 1.0f, 2.0f }, 0.0f, 0.0f };
    s.groups[3].enabled = true;
    s.groups[3].type = OutputType::PA;
    s.groups[3].paPoses = { EmitterPose { { -1.0f, 2.0f, 3.0f }, 10.0f, 0.0f },
                            EmitterPose { { 1.0f, 2.0f, 3.0f }, -10.0f, 0.0f } };
    s.groups[2].enabled = false;
    s.groups[2].type = OutputType::PA; // disabled: its poses count for nothing
    const auto p = emitterPlacements(s, 0.0f);
    CHECK(p.size() == 1 + 1 + 2 + 1);
    CHECK(count(p, EmitterModel::Person, 0) == 1);
    CHECK(count(p, EmitterModel::SpeakerBox, 1) == 1);
    CHECK(count(p, EmitterModel::PaTopOnStand, 3) == 2);
    CHECK(count(p, EmitterModel::PaTopOnStand, 2) == 0);
    CHECK(count(p, EmitterModel::MicOnStand, kReceiverColourGroup) == 1);
    CHECK(glm::distance(anchorWorld(p[1]), glm::vec3(0.0f, 1.0f, 2.0f)) < kTolM);
    // Order: group 0, groups 1..3, receivers last.
    CHECK(p.front().colourGroup == 0);
    CHECK(p.back().colourGroup == kReceiverColourGroup);
}

TEST_CASE("Emitter placements: a point at or below the floor gets a model 5 cm high, never a broken matrix",
          "[viewport][emitters]")
{
    MultiSourceSetup s = setup(OutputType::Vocal, InputType::Microphone);
    s.receiverAndMain.source.position.y = -1.0f;
    const auto p = emitterPlacements(s, 0.0f);
    REQUIRE(p.size() == 2);
    const ModelMesh& mesh = emitterModel(EmitterModel::Person);
    const glm::vec3 top = glm::vec3(p[0].transform * glm::vec4(0.0f, 1.0f, 0.0f, 1.0f));
    const glm::vec3 foot = glm::vec3(p[0].transform * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    CHECK(std::abs((top.y - foot.y) - 0.05f / mesh.anchor.y) < kTolM);
    CHECK(std::isfinite(top.y));
}
