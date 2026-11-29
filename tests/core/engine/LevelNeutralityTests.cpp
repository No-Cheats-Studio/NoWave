// Level neutrality in the core (phase-1 P09, decision E1, "leistungsgleich summieren"): for all
// 9 combinations of the plugin's output and input types (EmitterLayout) every receiver gets the
// energy 1, and uncorrelated noise of unit power per source gives the same output level within
// +-1 dB, measured through Engine::process(). Counter-check in the test: without normalisation
// the level spreads by more than 1 dB.
//
// Source groups (phase 3, P3-02, P3-Q2): with 0-3 sidechains (Vocal or SpeakerBox) on the 8 slots
// every group reaches every receiver with the energy 1, inactive slots stay silent, and only the
// main input active gives the phase-1 IR. Counter-check in the test: one group for all (the
// phase-1 rule) leaves each group clearly below 1.

#include "SimTestScenes.h"

#include <nowave/convolution/Convolver.h>
#include <nowave/engine/Engine.h>
#include <nowave/scene/RoomPresets.h>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace nowave;
using namespace nowave::test;

namespace
{
struct Combination
{
    OutputType output;
    InputType input;
    const char* name;
};

constexpr Combination kCombinations[] = {
    { OutputType::Vocal, InputType::Microphone, "Vocal -> Microphone" },
    { OutputType::Vocal, InputType::Ears, "Vocal -> Ears" },
    { OutputType::Vocal, InputType::PA, "Vocal -> PA" },
    { OutputType::SpeakerBox, InputType::Microphone, "SpeakerBox -> Microphone" },
    { OutputType::SpeakerBox, InputType::Ears, "SpeakerBox -> Ears" },
    { OutputType::SpeakerBox, InputType::PA, "SpeakerBox -> PA" },
    { OutputType::PA, InputType::Microphone, "PA -> Microphone" },
    { OutputType::PA, InputType::Ears, "PA -> Ears" },
    { OutputType::PA, InputType::PA, "PA -> PA" },
};

struct Measurement
{
    int sources = 0;
    int receivers = 0;
    std::vector<double> receiverEnergy; // sum over the sources of ||h||^2 per receiver
    double levelDb = 0.0;               // output power per receiver for unit-power sources
};

Measurement measure(const Combination& combination, NormalizationMode mode, bool withAudio)
{
    EngineConfig config;
    config.sampleRate = 48000.0;
    config.maxBlockSize = 512;
    config.numSources = 2;
    config.numReceivers = 2;
    config.normalization = mode;
    config.device = DeviceId::cpu();
    config.cpuThreads = kTestCpuThreads;
    Engine engine(config);
    engine.setScene(RoomPresets::createMesh(RoomPresetId::Studio));
    SimulationSettings settings;
    settings.rays = 2048;
    settings.bounces = 12;
    engine.setSettings(settings);

    EmitterTypeSetup types; // plugin defaults for poses and patterns
    types.outputType = combination.output;
    types.inputType = combination.input;
    const EmitterLayout layout = makeEmitterLayout(types);
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers));
    const SimulationResult result = engine.simulate();
    INFO(combination.name << ": " << result.error);
    REQUIRE(result.status == SimulationStatus::Ready);
    const ImpulseResponseSet& irs = *result.impulseResponses;

    Measurement m;
    m.sources = static_cast<int>(layout.sources.size());
    m.receivers = static_cast<int>(layout.receivers.size());
    for (int r = 0; r < m.receivers; ++r)
    {
        double energy = 0.0;
        for (int s = 0; s < m.sources; ++s)
        {
            const float* h = irs.path(r, s);
            for (int n = 0; n < irs.length; ++n)
                energy += static_cast<double>(h[n]) * h[n];
        }
        m.receiverEnergy.push_back(energy);
    }
    if (!withAudio)
        return m;

    // Uncorrelated noise of unit power per active source (uniform in +-sqrt(3)); the unused
    // source channel stays silent. Measured after warm-up, fade-in and one IR length.
    constexpr int kBlock = 512;
    const int settle = irs.length + Convolver::kMaxWarmUpSamples + 4800;
    const int window = 48000;
    std::vector<std::mt19937> random;
    for (int s = 0; s < 2; ++s)
        random.emplace_back(1000u + 17u * static_cast<std::uint32_t>(s));
    std::uniform_real_distribution<float> uniform(-std::sqrt(3.0f), std::sqrt(3.0f));
    std::vector<std::vector<float>> input(2, std::vector<float>(kBlock, 0.0f));
    std::vector<std::vector<float>> output(2, std::vector<float>(kBlock, 0.0f));
    const float* in[2] = { input[0].data(), input[1].data() };
    float* out[2] = { output[0].data(), output[1].data() };
    std::vector<double> power(2, 0.0);
    int measured = 0;
    for (int done = 0; done < settle + window; done += kBlock)
    {
        for (int s = 0; s < m.sources; ++s)
            for (float& v : input[static_cast<std::size_t>(s)])
                v = uniform(random[static_cast<std::size_t>(s)]);
        engine.process(in, out, kBlock);
        if (done < settle)
            continue;
        measured += kBlock;
        for (int r = 0; r < m.receivers; ++r)
            for (const float v : output[static_cast<std::size_t>(r)])
                power[static_cast<std::size_t>(r)] += static_cast<double>(v) * v;
    }
    double mean = 0.0;
    for (int r = 0; r < m.receivers; ++r)
        mean += power[static_cast<std::size_t>(r)] / measured;
    m.levelDb = 10.0 * std::log10(mean / m.receivers);
    return m;
}

/** Largest deviation of the levels from their mean in dB. */
double spreadDb(const std::vector<double>& levels)
{
    double mean = 0.0;
    for (const double level : levels)
        mean += level;
    mean /= static_cast<double>(levels.size());
    double spread = 0.0;
    for (const double level : levels)
        spread = std::max(spread, std::abs(level - mean));
    return spread;
}
} // namespace

TEST_CASE("Level: every receiver gets the energy 1 (+-1e-3) in all 9 type combinations", "[level]")
{
    for (const Combination& combination : kCombinations)
    {
        const Measurement m = measure(combination, NormalizationMode::PerReceiver, false);
        for (int r = 0; r < m.receivers; ++r)
        {
            INFO(combination.name << ", receiver " << r << ": energy " << m.receiverEnergy[static_cast<std::size_t>(r)]);
            CHECK(std::abs(m.receiverEnergy[static_cast<std::size_t>(r)] - 1.0) <= 1e-3);
        }
    }
}

TEST_CASE("Level: uncorrelated noise per emitter stays within +-1 dB over the 9 type combinations",
          "[level]")
{
    std::vector<double> normalized;
    std::vector<double> raw;
    for (const Combination& combination : kCombinations)
    {
        const Measurement withE1 = measure(combination, NormalizationMode::PerReceiver, true);
        const Measurement without = measure(combination, NormalizationMode::None, true);
        std::printf("%-26s %d x %d: %+6.2f dB normalised, %+7.2f dB without normalisation\n",
                    combination.name, withE1.sources, withE1.receivers, withE1.levelDb, without.levelDb);
        normalized.push_back(withE1.levelDb);
        raw.push_back(without.levelDb);
    }
    const double spread = spreadDb(normalized);
    const double rawSpread = spreadDb(raw);
    INFO("spread normalised +-" << spread << " dB, without normalisation +-" << rawSpread << " dB");
    CHECK(spread <= 1.0);
    // Counter-check: without the normalisation (E1) the same measurement spreads by more than 1 dB.
    CHECK(rawSpread > 1.0);
}

// ---------------------------------------------------------------------- source groups (P3-02)
namespace
{
/** 0 .. 3 sidechains from sidechain 1 on, each Vocal or SpeakerBox: 1 + 2 + 4 + 8 setups. */
constexpr int kSidechainSetups = 15;

MultiSourceSetup sidechainSetup(const Combination& combination, int index)
{
    MultiSourceSetup setup;
    setup.receiverAndMain.outputType = combination.output;
    setup.receiverAndMain.inputType = combination.input;
    // index 0: none; 1-2: one sidechain; 3-6: two; 7-14: three. Bit k of the rest is the type of
    // sidechain k + 1 (0 Vocal, 1 SpeakerBox).
    const int count = index == 0 ? 0 : index <= 2 ? 1 : index <= 6 ? 2 : 3;
    const int types = index - ((1 << count) - 1);
    const EmitterPose poses[3] = { { { -2.0f, 1.5f, 1.5f }, 90.0f, 0.0f },
                                   { { -2.0f, 1.5f, -1.5f }, 90.0f, 0.0f },
                                   { { 0.0f, 1.5f, -2.0f }, 45.0f, 0.0f } };
    for (int k = 0; k < count; ++k)
        setup.groups[static_cast<std::size_t>(k + 1)]
            = { true, ((types >> k) & 1) != 0 ? OutputType::SpeakerBox : OutputType::Vocal,
                poses[k], {} };
    return setup;
}

EngineConfig groupConfig(int sources)
{
    EngineConfig config;
    config.sampleRate = 48000.0;
    config.maxBlockSize = 512;
    config.numSources = sources;
    config.numReceivers = 2;
    config.normalization = NormalizationMode::PerReceiver;
    config.device = DeviceId::cpu();
    config.cpuThreads = kTestCpuThreads;
    return config;
}

std::shared_ptr<const ImpulseResponseSet> simulateSlots(Engine& engine, const EmitterLayout& layout,
                                                        const std::vector<SourceSlot>& slots)
{
    REQUIRE(engine.setEmitters(layout.sources, layout.receivers, slots));
    const SimulationResult result = engine.simulate();
    INFO(result.error);
    REQUIRE(result.status == SimulationStatus::Ready);
    return result.impulseResponses;
}

Engine& prepared(Engine& engine)
{
    engine.setScene(RoomPresets::createMesh(RoomPresetId::Studio));
    SimulationSettings settings;
    settings.rays = 1024;
    settings.bounces = 8;
    engine.setSettings(settings);
    return engine;
}

double pathEnergy(const ImpulseResponseSet& irs, int receiver, int source)
{
    double energy = 0.0;
    const float* h = irs.path(receiver, source);
    for (int n = 0; n < irs.length; ++n)
        energy += static_cast<double>(h[n]) * h[n];
    return energy;
}

/** Energy per receiver and group of the layout (its own groups), summed over the active slots. */
std::vector<std::array<double, kMaxSourceGroups>> groupEnergy(const ImpulseResponseSet& irs,
                                                              const EmitterLayout& layout)
{
    std::vector<std::array<double, kMaxSourceGroups>> energy(layout.receivers.size());
    for (std::size_t r = 0; r < layout.receivers.size(); ++r)
    {
        energy[r].fill(0.0);
        for (std::size_t slot = 0; slot < layout.slots.size(); ++slot)
            if (layout.slots[slot].active)
                energy[r][layout.slots[slot].group]
                    += pathEnergy(irs, static_cast<int>(r), static_cast<int>(slot));
    }
    return energy;
}
} // namespace

TEST_CASE("Level per source group: 0-3 sidechains, all type combinations, every group reaches every receiver "
          "with the energy 1 (+-1e-3)",
          "[level][sources]")
{
    for (const Combination& combination : kCombinations)
    {
        Engine engine(groupConfig(kMaxSources));
        prepared(engine);
        for (int index = 0; index < kSidechainSetups; ++index)
        {
            const EmitterLayout layout = makeSlottedEmitterLayout(sidechainSetup(combination, index));
            const auto irs = simulateSlots(engine, layout, layout.slots);
            const auto energy = groupEnergy(*irs, layout);
            for (std::size_t r = 0; r < layout.receivers.size(); ++r)
                for (int g = 0; g < kMaxSourceGroups; ++g)
                {
                    const bool used = layout.slots[static_cast<std::size_t>(kSlotsPerGroup * g)].active;
                    INFO(combination.name << ", sidechain setup " << index << ", receiver " << r << ", group "
                                          << g << ": energy " << energy[r][static_cast<std::size_t>(g)]);
                    if (used)
                        CHECK(std::abs(energy[r][static_cast<std::size_t>(g)] - 1.0) <= 1e-3);
                    else
                        CHECK(energy[r][static_cast<std::size_t>(g)] == 0.0);
                }
            for (int r = 0; r < irs->numReceivers; ++r)
                for (int slot = 0; slot < kMaxSources; ++slot)
                    if (!layout.slots[static_cast<std::size_t>(slot)].active
                        || r >= static_cast<int>(layout.receivers.size()))
                    {
                        INFO(combination.name << ", sidechain setup " << index << ": silent path " << r << "/"
                                              << slot);
                        CHECK(pathEnergy(*irs, r, slot) == 0.0);
                    }
        }
    }
}

TEST_CASE("Level per source group, counter-check: one group for all slots (the phase-1 rule) leaves every "
          "group clearly below 1",
          "[level][sources]")
{
    for (const Combination& combination : kCombinations)
    {
        Engine engine(groupConfig(kMaxSources));
        prepared(engine);
        const EmitterLayout layout = makeSlottedEmitterLayout(sidechainSetup(combination, 7)); // 3 x Vocal
        std::vector<SourceSlot> oneGroup = layout.slots;
        for (SourceSlot& slot : oneGroup)
            slot.group = 0;
        const auto energy = groupEnergy(*simulateSlots(engine, layout, oneGroup), layout);
        for (std::size_t r = 0; r < layout.receivers.size(); ++r)
        {
            double sum = 0.0;
            for (int g = 0; g < kMaxSourceGroups; ++g)
            {
                const double e = energy[r][static_cast<std::size_t>(g)];
                INFO(combination.name << ", receiver " << r << ", group " << g << ": energy " << e);
                CHECK(std::abs(e - 1.0) > 0.05);
                sum += e;
            }
            CHECK(std::abs(sum - 1.0) <= 1e-3); // the receiver as a whole is still normalised
        }
    }
}

TEST_CASE("Level per source group: only the main input active gives the phase-1 IR (energy relative <= 1e-6, "
          "same data)",
          "[level][sources]")
{
    for (const Combination& combination : kCombinations)
    {
        const MultiSourceSetup setup = sidechainSetup(combination, 0);
        const EmitterLayout phase1Layout = makeEmitterLayout(setup.receiverAndMain);
        Engine phase1(groupConfig(2));
        prepared(phase1);
        REQUIRE(phase1.setEmitters(phase1Layout.sources, phase1Layout.receivers));
        const SimulationResult old = phase1.simulate();
        REQUIRE(old.status == SimulationStatus::Ready);

        Engine slotted(groupConfig(kMaxSources));
        prepared(slotted);
        const EmitterLayout layout = makeSlottedEmitterLayout(setup);
        const auto irs = simulateSlots(slotted, layout, layout.slots);

        INFO(combination.name);
        REQUIRE(irs->length == old.impulseResponses->length);
        for (int r = 0; r < static_cast<int>(phase1Layout.receivers.size()); ++r)
            for (int s = 0; s < static_cast<int>(phase1Layout.sources.size()); ++s)
            {
                const double before = pathEnergy(*old.impulseResponses, r, s);
                const double now = pathEnergy(*irs, r, s);
                INFO("path " << r << "/" << s << ": energy " << before << " -> " << now);
                CHECK(std::abs(now - before) <= 1e-6 * before);
                const float* a = old.impulseResponses->path(r, s);
                CHECK(std::equal(a, a + irs->length, irs->path(r, s)));
            }
    }
}
