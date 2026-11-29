// Frozen core interfaces: version source, limits and the data layouts of EnergyResponse and
// ImpulseResponseSet. Expected values are written out by hand from the layout in the headers.

#include <nowave/EnergyResponse.h>
#include <nowave/ImpulseResponseSet.h>
#include <nowave/types.h>
#include <nowave/version.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace nowave;

TEST_CASE("version.h carries the CMake project version", "[types]")
{
    STATIC_REQUIRE(NOWAVE_VERSION_MAJOR == kVersionMajor);
    REQUIRE(std::string(kVersionString) == NOWAVE_TEST_PROJECT_VERSION);
    REQUIRE(std::string(kVersionString)
            == std::to_string(kVersionMajor) + "." + std::to_string(kVersionMinor) + "."
                   + std::to_string(kVersionPatch));
}

TEST_CASE("Core limits", "[types]")
{
    STATIC_REQUIRE(kMaxSources == 8);
    STATIC_REQUIRE(kMaxReceivers == 8);
    STATIC_REQUIRE(kBandCount == 6);
    STATIC_REQUIRE(kBandCenters[0] == 125.0f);
    STATIC_REQUIRE(kBandCenters[5] == 4000.0f);
    STATIC_REQUIRE(kMaxIrSeconds == 10.0);
    STATIC_REQUIRE(kMinSampleRate == 44100.0);
    STATIC_REQUIRE(kMaxSampleRate == 192000.0);
    STATIC_REQUIRE(kMinBlockSize == 1);
    STATIC_REQUIRE(kMaxBlockSize == 8192);
}

TEST_CASE("Ray limits and simulation enums", "[types]")
{
    STATIC_REQUIRE(kMinRayCount == 128);
    STATIC_REQUIRE(kDefaultRayCount == 1024);
    STATIC_REQUIRE(kMaxRayCount == 8192);
    STATIC_REQUIRE(kDefaultRayBounces == 10);
    STATIC_REQUIRE(kMaxRayBounces == 16);

    // The integer values are stored in plugin states and read by the compute shader.
    STATIC_REQUIRE(static_cast<int>(OutputType::Vocal) == 0);
    STATIC_REQUIRE(static_cast<int>(OutputType::SpeakerBox) == 1);
    STATIC_REQUIRE(static_cast<int>(OutputType::PA) == 2);
    STATIC_REQUIRE(static_cast<int>(InputType::Microphone) == 0);
    STATIC_REQUIRE(static_cast<int>(InputType::Ears) == 1);
    STATIC_REQUIRE(static_cast<int>(InputType::PA) == 2);
    STATIC_REQUIRE(static_cast<int>(MicrophonePattern::Omnidirectional) == 0);
    STATIC_REQUIRE(static_cast<int>(MicrophonePattern::Cardioid) == 1);
    STATIC_REQUIRE(static_cast<int>(MicrophonePattern::Supercardioid) == 2);
    STATIC_REQUIRE(static_cast<int>(MicrophonePattern::FigureEight) == 3);

    STATIC_REQUIRE(static_cast<int>(SimulationStatus::Idle) == 0);
    STATIC_REQUIRE(static_cast<int>(SimulationStatus::NoRoom) == 1);
    STATIC_REQUIRE(static_cast<int>(SimulationStatus::NoDevice) == 2);
    STATIC_REQUIRE(static_cast<int>(SimulationStatus::Computing) == 3);
    STATIC_REQUIRE(static_cast<int>(SimulationStatus::Ready) == 4);
    STATIC_REQUIRE(static_cast<int>(SimulationStatus::Failed) == 5);
}

TEST_CASE("EnergyResponse layout is [source][receiver][band][bin]", "[types]")
{
    EnergyResponse response;
    REQUIRE(response.empty());
    REQUIRE(response.binSeconds == 0.001);

    response.resize(2, 3, 10);
    REQUIRE(response.energy.size() == 2u * 3u * 6u * 10u);
    REQUIRE(response.direct.size() == 6u);
    REQUIRE_FALSE(response.empty());

    // Strides: bin 1, band 10, receiver 60, source 180.
    CHECK(response.energyIndex(0, 0, 0, 1) == 1u);
    CHECK(response.energyIndex(0, 0, 1, 0) == 10u);
    CHECK(response.energyIndex(0, 1, 0, 0) == 60u);
    CHECK(response.energyIndex(1, 0, 0, 0) == 180u);
    CHECK(response.energyIndex(1, 2, 5, 9) == 359u);

    response.energyAt(1, 2, 3, 4) = 0.5f;
    CHECK(response.energy[180 + 120 + 30 + 4] == 0.5f);
    CHECK(response.histogram(1, 2, 3)[4] == 0.5f);

    response.directAt(1, 0).energy = 0.25f;
    CHECK(response.direct[3].energy == 0.25f);
    CHECK(response.durationSeconds() == Catch::Approx(0.01));

    response.resize(2, 3, 10);
    CHECK(response.energyAt(1, 2, 3, 4) == 0.0f);
}

TEST_CASE("ImpulseResponseSet layout is [receiver][source][sample]", "[types]")
{
    ImpulseResponseSet irs;
    REQUIRE(irs.empty());
    REQUIRE_FALSE(irs.truncated);

    irs.sampleRate = 48000.0;
    irs.resize(3, 2, 100);
    REQUIRE(irs.data.size() == 600u);
    REQUIRE(irs.numPaths() == 6);

    CHECK(irs.offset(0, 1) == 100u);
    CHECK(irs.offset(1, 0) == 200u);
    CHECK(irs.offset(2, 1) == 500u);

    irs.path(2, 1)[99] = 1.0f;
    CHECK(irs.data[599] == 1.0f);
    CHECK(irs.durationSeconds() == 100.0 / 48000.0);
}
