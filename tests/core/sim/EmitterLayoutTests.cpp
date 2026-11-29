// Plugin emitter types expand into sources and receivers (former makeRaytraceParameters):
// SpeakerBox +-6 cm / +-30 degrees, Ears +-9 cm / +-10 degrees, PA poses and patterns; the 8 fixed
// source slots of the main input and 3 sidechains (P3-02). CPU only.

#include <nowave/engine/SimulationSetup.h>
#include <nowave/sim/EmitterLayout.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>

using namespace nowave;

namespace
{
bool near(const glm::vec3& a, const glm::vec3& b)
{
    return std::abs(a.x - b.x) < 1.0e-5f && std::abs(a.y - b.y) < 1.0e-5f
           && std::abs(a.z - b.z) < 1.0e-5f;
}

bool same(const Emitter& a, const Emitter& b)
{
    return a.position == b.position && a.direction == b.direction && a.pattern == b.pattern;
}
} // namespace

TEST_CASE("Vocal and microphone are one source and one receiver at the centres", "[sim][emitters]")
{
    EmitterTypeSetup types; // defaults: Vocal at (-2, 1.5, 0) yaw 90, Microphone at (2, 1.5, 0) yaw -90
    types.microphonePattern = MicrophonePattern::Supercardioid;
    const EmitterLayout layout = makeEmitterLayout(types);
    REQUIRE(layout.sources.size() == 1);
    REQUIRE(layout.receivers.size() == 1);
    CHECK(near(layout.sources[0].position, { -2.0f, 1.5f, 0.0f }));
    CHECK(near(layout.sources[0].direction, { 1.0f, 0.0f, 0.0f }));
    CHECK(layout.sources[0].pattern == MicrophonePattern::Cardioid);
    CHECK(near(layout.receivers[0].position, { 2.0f, 1.5f, 0.0f }));
    CHECK(near(layout.receivers[0].direction, { -1.0f, 0.0f, 0.0f }));
    CHECK(layout.receivers[0].pattern == MicrophonePattern::Supercardioid);
}

TEST_CASE("SpeakerBox and Ears are pairs offset and yawed outwards", "[sim][emitters]")
{
    SimulationSetup setup; // SimulationSetup is an EmitterTypeSetup
    setup.outputType = OutputType::SpeakerBox;
    setup.inputType = InputType::Ears;
    const EmitterLayout layout = makeEmitterLayout(setup);
    REQUIRE(layout.sources.size() == 2);
    REQUIRE(layout.receivers.size() == 2);

    // Source yaw 90: right = +z. Left speaker at -6 cm, yaw 60; right at +6 cm, yaw 120.
    CHECK(near(layout.sources[0].position, { -2.0f, 1.5f, -0.06f }));
    CHECK(near(layout.sources[1].position, { -2.0f, 1.5f, 0.06f }));
    CHECK(near(layout.sources[0].direction, { 0.8660254f, 0.0f, -0.5f }));
    CHECK(near(layout.sources[1].direction, { 0.8660254f, 0.0f, 0.5f }));
    CHECK(layout.sources[1].pattern == MicrophonePattern::Cardioid);

    // Receiver yaw -90: right = -z. Left ear at +9 cm in z, yaw -100; right ear at -9 cm, yaw -80.
    CHECK(near(layout.receivers[0].position, { 2.0f, 1.5f, 0.09f }));
    CHECK(near(layout.receivers[1].position, { 2.0f, 1.5f, -0.09f }));
    CHECK(near(layout.receivers[0].direction, { -0.9848078f, 0.0f, 0.1736482f }));
    CHECK(near(layout.receivers[1].direction, { -0.9848078f, 0.0f, -0.1736482f }));
    CHECK(layout.receivers[0].pattern == MicrophonePattern::Cardioid);
    CHECK(layout.receivers[1].pattern == MicrophonePattern::Cardioid);
}

TEST_CASE("PA sources and microphones use their own poses and patterns", "[sim][emitters]")
{
    EmitterTypeSetup types;
    types.outputType = OutputType::PA;
    types.inputType = InputType::PA;
    types.paSources = { EmitterPose { { 1.0f, 2.0f, 3.0f }, 0.0f, 0.0f },
                        EmitterPose { { -1.0f, 2.0f, 3.0f }, 180.0f, 90.0f } };
    types.paReceivers = { EmitterPose { { 0.5f, 1.0f, -2.0f }, 90.0f, 0.0f },
                          EmitterPose { { -0.5f, 1.0f, -2.0f }, -90.0f, 0.0f } };
    types.paMicrophonePatterns = { MicrophonePattern::FigureEight, MicrophonePattern::Omnidirectional };
    const EmitterLayout layout = makeEmitterLayout(types);
    REQUIRE(layout.sources.size() == 2);
    REQUIRE(layout.receivers.size() == 2);
    CHECK(near(layout.sources[0].position, { 1.0f, 2.0f, 3.0f }));
    CHECK(near(layout.sources[0].direction, { 0.0f, 0.0f, -1.0f }));
    CHECK(near(layout.sources[1].position, { -1.0f, 2.0f, 3.0f }));
    CHECK(near(layout.sources[1].direction, { 0.0f, 1.0f, 0.0f }));
    CHECK(near(layout.receivers[0].direction, { 1.0f, 0.0f, 0.0f }));
    CHECK(near(layout.receivers[1].position, { -0.5f, 1.0f, -2.0f }));
    CHECK(layout.receivers[0].pattern == MicrophonePattern::FigureEight);
    CHECK(layout.receivers[1].pattern == MicrophonePattern::Omnidirectional);
}

TEST_CASE("Slotted layout without sidechains: 8 slots, group g in slots 2g and 2g+1, only the main input active",
          "[sim][emitters][sources]")
{
    for (const OutputType main : { OutputType::Vocal, OutputType::SpeakerBox, OutputType::PA })
    {
        MultiSourceSetup setup;
        setup.receiverAndMain.outputType = main;
        setup.receiverAndMain.inputType = InputType::Ears;
        setup.groups[0].enabled = false; // groups[0] is not used: the main input is always active
        const EmitterLayout slotted = makeSlottedEmitterLayout(setup);
        const EmitterLayout phase1 = makeEmitterLayout(setup.receiverAndMain);
        REQUIRE(slotted.sources.size() == static_cast<std::size_t>(kMaxSources));
        REQUIRE(slotted.slots.size() == static_cast<std::size_t>(kMaxSources));
        REQUIRE(slotted.receivers.size() == phase1.receivers.size());
        for (std::size_t i = 0; i < phase1.receivers.size(); ++i)
            CHECK(same(slotted.receivers[i], phase1.receivers[i]));
        for (int slot = 0; slot < kMaxSources; ++slot)
        {
            const auto i = static_cast<std::size_t>(slot);
            INFO("main type " << static_cast<int>(main) << ", slot " << slot);
            CHECK(slotted.slots[i].group == slot / kSlotsPerGroup);
            const bool mainSlot = i < phase1.sources.size();
            CHECK(slotted.slots[i].active == mainSlot);
            if (mainSlot)
                CHECK(same(slotted.sources[i], phase1.sources[i]));
            else
                CHECK(same(slotted.sources[i], Emitter {}));
        }
    }
}

TEST_CASE("Slotted layout with sidechains: each enabled sidechain uses the emitters of its type at its pose",
          "[sim][emitters][sources]")
{
    MultiSourceSetup setup;
    setup.receiverAndMain.outputType = OutputType::SpeakerBox;
    const EmitterPose left { { -1.0f, 1.2f, 1.5f }, 60.0f, 5.0f };
    const EmitterPose right { { -1.0f, 1.8f, -1.5f }, 120.0f, -5.0f };
    const EmitterPose behind { { -2.5f, 1.5f, 0.0f }, 90.0f, 0.0f };
    setup.groups[1] = { true, OutputType::Vocal, left, {} };
    setup.groups[2] = { true, OutputType::SpeakerBox, right, {} };
    setup.groups[3] = { true, OutputType::PA, behind, { EmitterPose { { 1.0f, 2.0f, 2.0f }, 10.0f, 0.0f },
                                                        EmitterPose { { 1.0f, 2.0f, -2.0f }, 170.0f, 0.0f } } };
    const EmitterLayout slotted = makeSlottedEmitterLayout(setup);
    REQUIRE(slotted.slots.size() == 8);
    const bool expectedActive[8] = { true, true, true, false, true, true, true, true };
    for (std::size_t i = 0; i < 8; ++i)
    {
        INFO("slot " << i);
        CHECK(slotted.slots[i].active == expectedActive[i]);
        CHECK(slotted.slots[i].group == i / 2);
    }

    const auto expand = [](OutputType type, const EmitterPose& pose, const std::array<EmitterPose, 2>& pa)
    {
        EmitterTypeSetup types;
        types.outputType = type;
        types.source = pose;
        types.paSources = pa;
        return makeEmitterLayout(types).sources;
    };
    const auto main = makeEmitterLayout(setup.receiverAndMain).sources;
    CHECK(same(slotted.sources[0], main[0]));
    CHECK(same(slotted.sources[1], main[1]));
    CHECK(same(slotted.sources[2], expand(OutputType::Vocal, left, {})[0]));
    CHECK(near(slotted.sources[2].position, left.position));
    CHECK(same(slotted.sources[3], Emitter {})); // second slot of Vocal: inactive
    const auto box = expand(OutputType::SpeakerBox, right, {});
    CHECK(same(slotted.sources[4], box[0]));
    CHECK(same(slotted.sources[5], box[1]));
    const auto pa = expand(OutputType::PA, behind, setup.groups[3].paPoses);
    CHECK(same(slotted.sources[6], pa[0]));
    CHECK(same(slotted.sources[7], pa[1]));
    CHECK(near(slotted.sources[7].position, { 1.0f, 2.0f, -2.0f }));

    // Disabled sidechains keep their slots and groups, inactive, whatever their type.
    setup.groups[2].enabled = false;
    setup.groups[3].enabled = false;
    const EmitterLayout fewer = makeSlottedEmitterLayout(setup);
    for (std::size_t i = 4; i < 8; ++i)
    {
        CHECK_FALSE(fewer.slots[i].active);
        CHECK(fewer.slots[i].group == i / 2);
    }
    CHECK(same(fewer.sources[2], slotted.sources[2])); // the other slots do not move
}
