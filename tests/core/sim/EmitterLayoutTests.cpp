// Plugin emitter types expand into sources and receivers (former makeRaytraceParameters):
// SpeakerBox +-6 cm / +-30 degrees, Ears +-9 cm / +-10 degrees, PA poses and patterns. CPU only.

#include <nowave/engine/SimulationSetup.h>
#include <nowave/sim/EmitterLayout.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace nowave;

namespace
{
bool near(const glm::vec3& a, const glm::vec3& b)
{
    return std::abs(a.x - b.x) < 1.0e-5f && std::abs(a.y - b.y) < 1.0e-5f
           && std::abs(a.z - b.z) < 1.0e-5f;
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
