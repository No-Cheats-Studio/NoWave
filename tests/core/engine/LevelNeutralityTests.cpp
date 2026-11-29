// Level neutrality in the core (phase-1 P09, decision E1, "leistungsgleich summieren"): for all
// 9 combinations of the plugin's output and input types (EmitterLayout) every receiver gets the
// energy 1, and uncorrelated noise of unit power per source gives the same output level within
// +-1 dB, measured through Engine::process(). Counter-check in the test: without normalisation
// the level spreads by more than 1 dB.

#include "SimTestScenes.h"

#include <nowave/convolution/Convolver.h>
#include <nowave/engine/Engine.h>
#include <nowave/scene/RoomPresets.h>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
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
