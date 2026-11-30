// Bus layouts of the plugin: main input plus 3 optional sidechains, layouts the hosts negotiate,
// source active <=> sc{n}_enabled and bus n has channels (phase-3 plan 3.3, label buses), and the
// sidechain parameters of plan 3.4.

#include "PluginTestSupport.h"

#include <catch2/catch_message.hpp>

#include <glm/glm.hpp>

#include <array>
#include <cmath>

using namespace nowave;
using namespace nowave::plugintest;

TEST_CASE("Plugin buses: main 1/2 x 3 sidechains 0/1/2 x output 1/2 accepted, 3 channels rejected",
          "[plugin][buses]")
{
    NoWaveAudioProcessor processor;
    REQUIRE(processor.getBusCount(true) == 1 + ParamIDs::kNumSidechains);
    REQUIRE(processor.getBusCount(false) == 1);
    // Main input and output stereo and on; the sidechains stereo when enabled, off by default.
    CHECK(processor.getChannelCountOfBus(true, 0) == 2);
    CHECK(processor.getChannelCountOfBus(false, 0) == 2);
    for (int bus = 1; bus <= ParamIDs::kNumSidechains; ++bus)
    {
        INFO("sidechain " << bus);
        const auto* sidechain = processor.getBus(true, bus);
        REQUIRE(sidechain != nullptr);
        CHECK(sidechain->getName() == "Sidechain " + juce::String(bus));
        CHECK_FALSE(sidechain->isEnabled());
        CHECK_FALSE(sidechain->isEnabledByDefault());
        CHECK(sidechain->getDefaultLayout() == juce::AudioChannelSet::stereo());
    }

    int accepted = 0;
    for (const int main : { 1, 2 })
        for (const int sc1 : { 0, 1, 2 })
            for (const int sc2 : { 0, 1, 2 })
                for (const int sc3 : { 0, 1, 2 })
                    for (const int outputs : { 1, 2 })
                    {
                        INFO("main " << main << ", sidechains " << sc1 << "/" << sc2 << "/" << sc3 << ", out "
                                     << outputs);
                        const bool set = setLayout(processor, main, outputs, { sc1, sc2, sc3 });
                        CHECK(set);
                        CHECK(processor.getTotalNumInputChannels() == main + sc1 + sc2 + sc3);
                        CHECK(processor.getTotalNumOutputChannels() == outputs);
                        CHECK(processor.getChannelCountOfBus(true, 1) == sc1);
                        CHECK(processor.getChannelCountOfBus(true, 3) == sc3);
                        accepted += set ? 1 : 0;
                    }
    CHECK(accepted == 2 * 27 * 2);

    // 3 channels on any bus are rejected, as are a missing main input or output.
    CHECK_FALSE(processor.checkBusesLayoutSupported(makeLayout(processor, 3, 2)));
    CHECK_FALSE(processor.checkBusesLayoutSupported(makeLayout(processor, 2, 3)));
    for (std::size_t n = 0; n < 3; ++n)
    {
        std::array<int, 3> sidechains { 0, 0, 0 };
        sidechains[n] = 3;
        INFO("sidechain " << n + 1 << " with 3 channels");
        CHECK_FALSE(processor.checkBusesLayoutSupported(makeLayout(processor, 2, 2, sidechains)));
    }
    CHECK_FALSE(processor.checkBusesLayoutSupported(makeLayout(processor, 0, 2)));
    CHECK_FALSE(processor.checkBusesLayoutSupported(makeLayout(processor, 2, 0)));
    REQUIRE(setLayout(processor, 2, 2, { 1, 0, 0 }));
    CHECK_FALSE(processor.setBusesLayout(makeLayout(processor, 2, 2, { 3, 0, 0 })));
    CHECK(processor.getChannelCountOfBus(true, 1) == 1); // the rejected layout changed nothing
}

TEST_CASE("Sidechain source active <=> sc{n}_enabled and its bus has channels (plan 3.3)", "[plugin][buses]")
{
    NoWaveAudioProcessor processor;
    for (int n = 1; n <= ParamIDs::kNumSidechains; ++n)
    {
        const auto& ids = ParamIDs::sidechains[static_cast<std::size_t>(n - 1)];
        const std::size_t first = static_cast<std::size_t>(kSlotsPerGroup * n);
        for (const bool enabled : { false, true })
            for (const int channels : { 0, 1, 2 })
                for (const SidechainType type : { SidechainType::Vocal, SidechainType::SpeakerBox })
                {
                    INFO("sidechain " << n << ", enabled " << enabled << ", " << channels << " channels, type "
                                      << static_cast<int>(type));
                    std::array<int, 3> widths { 0, 0, 0 };
                    widths[static_cast<std::size_t>(n - 1)] = channels;
                    REQUIRE(setLayout(processor, 2, 2, widths));
                    setParameter(processor, ids.enabled, enabled ? 1.0f : 0.0f);
                    setParameter(processor, ids.type, static_cast<float>(type));

                    const auto layout = processor.emitterSnapshot();
                    REQUIRE(layout.slots.size() == static_cast<std::size_t>(kMaxSources));
                    const bool active = enabled && channels >= 1;
                    CHECK(layout.slots[0] == SourceSlot { true, 0 }); // the main input is always active
                    CHECK(layout.slots[first].active == active);
                    CHECK(layout.slots[first + 1].active == (active && type == SidechainType::SpeakerBox));
                    if (active)
                        CHECK(layout.slots[first].group == static_cast<std::uint8_t>(n));
                    for (std::size_t s = 2; s < layout.slots.size(); ++s)
                        if (s != first && s != first + 1)
                            CHECK_FALSE(layout.slots[s].active); // no other sidechain
                }
        setParameter(processor, ids.enabled, 0.0f);
    }
}

TEST_CASE("Sidechain parameters (plan 3.4): defaults, ranges, version hint 2, poses saved per room",
          "[plugin][buses]")
{
    NoWaveAudioProcessor processor;
    auto& apvts = processor.getAPVTS();
    const auto value = [&](const char* id) { return apvts.getRawParameterValue(id)->load(); };
    // Snapped to the parameter step in float arithmetic: equal within 1e-4.
    const auto near = [](float a, float b) { return std::abs(a - b) < 1.0e-4f; };
    // A-11: sidechain 1 left and 2 right of the main input (as the listener hears them), 3 behind
    // it, each aimed at the listener.
    constexpr std::array<std::array<float, 4>, 3> kPoses { { { -2.0f, 1.5f, 1.5f, 69.4f },
                                                             { -2.0f, 1.5f, -1.5f, 110.6f },
                                                             { -2.4f, 1.5f, 0.0f, 90.0f } } };
    for (std::size_t n = 0; n < ParamIDs::sidechains.size(); ++n)
    {
        const auto& ids = ParamIDs::sidechains[n];
        INFO("sidechain " << n + 1);
        for (const char* id : { ids.enabled, ids.type, ids.x, ids.y, ids.z, ids.yaw, ids.pitch, ids.gain })
        {
            INFO(id);
            auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(apvts.getParameter(id));
            REQUIRE(parameter != nullptr);
            CHECK(parameter->getVersionHint() == 2);
        }
        CHECK(value(ids.enabled) == 0.0f);
        CHECK(value(ids.type) == static_cast<float>(SidechainType::Vocal));
        CHECK(near(value(ids.gain), 0.0f));
        const auto& gainRange = apvts.getParameterRange(ids.gain);
        CHECK(gainRange.start == kSidechainGainMinDb);
        CHECK(gainRange.end == kSidechainGainMaxDb);
        CHECK(apvts.getParameterRange(ids.x).start == apvts.getParameterRange(ParamIDs::srcX).start);
        CHECK(apvts.getParameterRange(ids.x).end == apvts.getParameterRange(ParamIDs::srcX).end);
        CHECK(near(value(ids.x), kPoses[n][0]));
        CHECK(near(value(ids.y), kPoses[n][1]));
        CHECK(near(value(ids.z), kPoses[n][2]));
        CHECK(near(value(ids.yaw), kPoses[n][3]));
        CHECK(near(value(ids.pitch), 0.0f));
        CHECK(apvts.getParameter(ids.gain)->getText(0.0f, 16) == "-inf");
    }
    // Every default pose lies inside the smallest preset (living room 5 x 4 m around the origin)
    // and faces the listener at (2, 1.5, 0).
    for (const auto& pose : kPoses)
    {
        CHECK(std::abs(pose[0]) < 2.5f);
        CHECK(std::abs(pose[2]) < 2.0f);
        const glm::vec3 toListener = glm::normalize(glm::vec3(2.0f, 1.5f, 0.0f) - glm::vec3(pose[0], pose[1], pose[2]));
        CHECK(glm::dot(directionFromYawPitch(pose[3], 0.0f), toListener) > 0.99999f); // within 0.26 degrees
    }
    // Left and right as the listener hears them: rightFromYaw of the listener (yaw -90) is -Z.
    CHECK(glm::dot(rightFromYaw(-90.0f), glm::vec3(0.0f, 0.0f, kPoses[0][2])) < 0.0f);

    // The poses are room settings (like src_*), the gain is not.
    const auto& sc1 = ParamIDs::sidechains[0];
    processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset", "studio");
    setParameter(processor, sc1.x, 1.0f);
    setParameter(processor, sc1.gain, -6.0f);
    processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::LivingRoom), "preset",
                          RoomPresets::toKey(RoomPresetId::LivingRoom));
    setParameter(processor, sc1.x, -1.0f);
    setParameter(processor, sc1.gain, -12.0f);
    processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset", "studio");
    CHECK(near(value(sc1.x), 1.0f));
    CHECK(near(value(sc1.gain), -12.0f));
}
