// Level neutrality of the real plugin (phase-1 P11, Q12, plan 3.8): for the 9 combinations of
// output type (Vocal, SpeakerBox, PA) and input type (Microphone, Ears, PA) the wet level (dry/wet
// 100 %) of three input classes is measured through processBlock():
//   - uncorrelated stereo noise (stereo bus),
//   - identical stereo noise, L = R (stereo bus),
//   - mono noise (mono bus).
// Measured before P11 (1b80fb0, fixed 0.5 sums, plan 2.1 U1): uncorrelated stereo Vocal -3.2 dB
// against 0 dB for SpeakerBox and PA (spread +-2.2 dB), mono into Ears or PA -2.2 to -3.4 dB
// (spread +-2.0 dB). (The plan expected +6 dB for SpeakerBox; the P05 normalisation had already
// removed that part.) The mixed buses (mono in / stereo out, stereo in / mono out) did not exist.
// Sidechains (P3-08, P3-Q2): with 0 to 3 sidechains every source stays at the reference level and
// the main input keeps its level, because the engine normalises per source group.

#include "PluginTestSupport.h"

#include <catch2/catch_message.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <vector>

using namespace nowave;
using namespace nowave::plugintest;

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

enum class InputClass
{
    UncorrelatedStereo,
    IdenticalStereo,
    Mono
};

// Wet output level in dB relative to the input power per channel (unit power).
double measureWetLevel(NoWaveAudioProcessor& processor, InputClass inputClass, int inputs, int outputs,
                       std::uint32_t seed)
{
    const int settle = static_cast<int>((processor.getTailLengthSeconds() + 1.0) * kSampleRate);
    const int window = static_cast<int>(2.0 * kSampleRate);
    juce::AudioBuffer<float> buffer(std::max(inputs, outputs), kBlockSize);
    juce::MidiBuffer midi;
    Noise left(seed);
    Noise right(seed + 7919u);
    double power = 0.0;
    long long measured = 0;
    for (int done = 0; done < settle + window; done += kBlockSize)
    {
        buffer.clear();
        for (int i = 0; i < kBlockSize; ++i)
        {
            const float l = left.next();
            const float r = right.next();
            buffer.setSample(0, i, l);
            if (inputs == 2)
                buffer.setSample(1, i, inputClass == InputClass::UncorrelatedStereo ? r : l);
        }
        processor.processBlock(buffer, midi);
        if (done < settle)
            continue;
        for (int ch = 0; ch < outputs; ++ch)
            for (int i = 0; i < kBlockSize; ++i)
                power += static_cast<double>(buffer.getSample(ch, i)) * buffer.getSample(ch, i);
        measured += static_cast<long long>(kBlockSize) * outputs;
    }
    return 10.0 * std::log10(power / static_cast<double>(measured));
}

void setUpCombination(NoWaveAudioProcessor& processor, const Combination& combination, int inputs,
                      int outputs)
{
    setUpStudio(processor);
    setParameter(processor, ParamIDs::outputType, static_cast<float>(combination.output));
    setParameter(processor, ParamIDs::inputType, static_cast<float>(combination.input));
    setParameter(processor, ParamIDs::dryWet, 100.0f); // wet only
    REQUIRE(setLayout(processor, inputs, outputs));
    prepare(processor);
    INFO(combination.name);
    REQUIRE(waitForResult(processor) == SimulationStatus::Ready);
}

// Wet level of input bus `bus` (0 = main, 1..3 = sidechains) in dB relative to its input power per
// channel, with the processor's current layout: unit-power noise into that bus only (uncorrelated
// on a stereo bus), the other inputs silent. -inf for a silent output.
double measureBusLevel(NoWaveAudioProcessor& processor, int bus, std::uint32_t seed)
{
    const int settle = static_cast<int>((processor.getTailLengthSeconds() + 1.0) * kSampleRate);
    const int window = static_cast<int>(2.0 * kSampleRate);
    int first = 0;
    for (int b = 0; b < bus; ++b)
        first += processor.getChannelCountOfBus(true, b);
    const int channels = processor.getChannelCountOfBus(true, bus);
    const int outputs = processor.getTotalNumOutputChannels();
    REQUIRE(channels >= 1);
    juce::AudioBuffer<float> buffer(std::max(processor.getTotalNumInputChannels(), outputs), kBlockSize);
    juce::MidiBuffer midi;
    Noise noise[2] { Noise(seed), Noise(seed + 7919u) };
    double power = 0.0;
    long long measured = 0;
    for (int done = 0; done < settle + window; done += kBlockSize)
    {
        buffer.clear();
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < kBlockSize; ++i)
                buffer.setSample(first + ch, i, noise[ch].next());
        processor.processBlock(buffer, midi);
        if (done < settle)
            continue;
        for (int ch = 0; ch < outputs; ++ch)
            for (int i = 0; i < kBlockSize; ++i)
                power += static_cast<double>(buffer.getSample(ch, i)) * buffer.getSample(ch, i);
        measured += static_cast<long long>(kBlockSize) * outputs;
    }
    return 10.0 * std::log10(power / static_cast<double>(measured));
}

double meanOf(const std::vector<double>& values)
{
    double sum = 0.0;
    for (const double v : values)
        sum += v;
    return sum / static_cast<double>(values.size());
}

/** Largest deviation from the mean in dB (as in the core level test, P09). */
double spreadDb(const std::vector<double>& levels)
{
    const double mean = meanOf(levels);
    double spread = 0.0;
    for (const double level : levels)
        spread = std::max(spread, std::abs(level - mean));
    return spread;
}
} // namespace

TEST_CASE("Plugin level: 9 type combinations x 3 input classes, spread <= +-1 dB per class", "[plugin]")
{
    std::vector<double> uncorrelated;
    std::vector<double> identical;
    std::vector<double> mono;
    for (const Combination& combination : kCombinations)
    {
        {
            NoWaveAudioProcessor processor;
            setUpCombination(processor, combination, 2, 2);
            uncorrelated.push_back(measureWetLevel(processor, InputClass::UncorrelatedStereo, 2, 2, 101u));
            identical.push_back(measureWetLevel(processor, InputClass::IdenticalStereo, 2, 2, 202u));
            processor.releaseResources();
        }
        {
            NoWaveAudioProcessor processor;
            setUpCombination(processor, combination, 1, 1);
            mono.push_back(measureWetLevel(processor, InputClass::Mono, 1, 1, 303u));
            processor.releaseResources();
        }
        std::printf("%-26s uncorrelated %+6.2f dB, identical %+6.2f dB, mono %+6.2f dB\n", combination.name,
                    uncorrelated.back(), identical.back(), mono.back());
    }
    std::printf("spread +-%.2f / +-%.2f / +-%.2f dB\n", spreadDb(uncorrelated), spreadDb(identical),
                spreadDb(mono));

    INFO("uncorrelated stereo: spread +-" << spreadDb(uncorrelated) << " dB");
    CHECK(spreadDb(uncorrelated) <= 1.0);
    for (std::size_t i = 0; i < uncorrelated.size(); ++i)
    {
        INFO(kCombinations[i].name << ": uncorrelated stereo wet vs dry " << uncorrelated[i] << " dB");
        CHECK(std::abs(uncorrelated[i]) <= 1.0);
    }
    INFO("identical stereo: spread +-" << spreadDb(identical) << " dB");
    CHECK(spreadDb(identical) <= 1.0);
    INFO("mono: spread +-" << spreadDb(mono) << " dB");
    CHECK(spreadDb(mono) <= 1.0);
    // The spread alone misses an offset common to all types (review R2), so every class is also
    // held to the dry level. Limit +-1 dB as for uncorrelated stereo (plan 3.8); measured
    // -0.42 to +0.17 dB over all classes (P11, R2), deterministic (fixed seeds).
    for (std::size_t i = 0; i < identical.size(); ++i)
    {
        INFO(kCombinations[i].name << ": identical stereo wet vs dry " << identical[i] << " dB");
        CHECK(std::abs(identical[i]) <= 1.0);
    }
    for (std::size_t i = 0; i < mono.size(); ++i)
    {
        INFO(kCombinations[i].name << ": mono wet vs dry " << mono[i] << " dB");
        CHECK(std::abs(mono[i]) <= 1.0);
    }
}

// Mixed buses (P11: input and output independently mono or stereo): uncorrelated stereo into a
// mono output and mono into a stereo output stay at the dry level for one- and two-emitter types.
TEST_CASE("Plugin level with mixed buses: stereo in / mono out and mono in / stereo out within +-1 dB", "[plugin]")
{
    const Combination combinations[] = {
        kCombinations[0], // Vocal -> Microphone: 1 source, 1 receiver
        kCombinations[2], // Vocal -> PA: 1 source, 2 receivers
        kCombinations[3], // SpeakerBox -> Microphone: 2 sources, 1 receiver
        kCombinations[4], // SpeakerBox -> Ears: 2 sources, 2 receivers
    };
    for (const Combination& combination : combinations)
    {
        double stereoToMono = 0.0;
        double monoToStereo = 0.0;
        {
            NoWaveAudioProcessor processor;
            setUpCombination(processor, combination, 2, 1);
            stereoToMono = measureWetLevel(processor, InputClass::UncorrelatedStereo, 2, 1, 404u);
            processor.releaseResources();
        }
        {
            NoWaveAudioProcessor processor;
            setUpCombination(processor, combination, 1, 2);
            monoToStereo = measureWetLevel(processor, InputClass::Mono, 1, 2, 505u);
            processor.releaseResources();
        }
        std::printf("%-26s stereo->mono %+6.2f dB, mono->stereo %+6.2f dB\n", combination.name, stereoToMono,
                    monoToStereo);
        INFO(combination.name << ": stereo in / mono out " << stereoToMono << " dB, mono in / stereo out "
                              << monoToStereo << " dB");
        CHECK(std::abs(stereoToMono) <= 1.0);
        CHECK(std::abs(monoToStereo) <= 1.0);
    }
}

// P3-Q2 through the plugin: sidechain 1 mono Vocal, 2 stereo Speaker Box, 3 stereo Vocal, main
// input and output stereo. Each source alone stays at the reference level (its input level,
// +-1 dB as above); the main input keeps its level with 1, 2 and 3 sidechains (+-0.2 dB); sc{n}_gain
// scales its source, -60 dB and sc{n}_enabled off silence it.
TEST_CASE("Plugin level with 0 to 3 sidechains: each source +-1 dB, the main input unchanged +-0.2 dB",
          "[plugin][level]")
{
    constexpr std::array<int, 3> kWidths { 1, 2, 2 };
    constexpr std::array<SidechainType, 3> kTypes { SidechainType::Vocal, SidechainType::SpeakerBox,
                                                    SidechainType::Vocal };
    const auto setUp = [&](NoWaveAudioProcessor& processor, int active)
    {
        setUpStudio(processor);
        setParameter(processor, ParamIDs::dryWet, 100.0f); // wet only
        std::array<int, 3> widths { 0, 0, 0 };
        for (std::size_t n = 0; n < static_cast<std::size_t>(active); ++n)
        {
            widths[n] = kWidths[n];
            setParameter(processor, ParamIDs::sidechains[n].enabled, 1.0f);
            setParameter(processor, ParamIDs::sidechains[n].type, static_cast<float>(kTypes[n]));
        }
        REQUIRE(setLayout(processor, 2, 2, widths));
        prepare(processor);
        REQUIRE(waitForResult(processor) == SimulationStatus::Ready);
    };

    std::array<double, 4> mainLevel {};
    for (int active = 0; active <= 3; ++active)
    {
        INFO(active << " sidechains");
        NoWaveAudioProcessor processor;
        setUp(processor, active);
        // The IR has the paths of the main input and of every active sidechain.
        const auto layout = processor.getAudioBridge().routingOf(*processor.getEngine().impulseResponses());
        CHECK((layout.slotMask & 0x1u) != 0u);
        for (int n = 1; n <= 3; ++n)
            CHECK(((layout.slotMask >> (kSlotsPerGroup * n)) & 0x1u) == (n <= active ? 1u : 0u));

        mainLevel[static_cast<std::size_t>(active)] = measureBusLevel(processor, 0, 606u);
        std::printf("%d sidechains: main %+6.2f dB\n", active, mainLevel[static_cast<std::size_t>(active)]);
        if (active == 3)
        {
            std::array<double, 3> level {};
            for (int n = 1; n <= 3; ++n)
            {
                level[static_cast<std::size_t>(n - 1)] = measureBusLevel(processor, n, 700u + static_cast<std::uint32_t>(n));
                std::printf("sidechain %d alone: %+6.2f dB\n", n, level[static_cast<std::size_t>(n - 1)]);
                INFO("sidechain " << n << " wet vs dry " << level[static_cast<std::size_t>(n - 1)] << " dB");
                CHECK(std::abs(level[static_cast<std::size_t>(n - 1)]) <= 1.0);
            }

            // sc2_gain -6 dB: the same noise 6 dB quieter (the gain ramps within the settle time).
            const auto& sc2 = ParamIDs::sidechains[1];
            setParameter(processor, sc2.gain, -6.0f);
            const double quieter = measureBusLevel(processor, 2, 702u);
            INFO("sidechain 2 at -6 dB: " << quieter << " dB");
            CHECK(std::abs(quieter - (level[1] - 6.0)) <= 0.05);
            setParameter(processor, sc2.gain, kSidechainGainMinDb);
            CHECK(measureBusLevel(processor, 2, 702u) < -100.0); // -60 dB mutes
            // Switched off while its bus keeps its channels: silent.
            setParameter(processor, ParamIDs::sidechains[2].enabled, 0.0f);
            CHECK(measureBusLevel(processor, 3, 703u) < -100.0);
        }
        processor.releaseResources();
    }
    for (std::size_t active = 1; active < mainLevel.size(); ++active)
    {
        INFO(active << " sidechains: main " << mainLevel[active] << " dB, without " << mainLevel[0] << " dB");
        CHECK(std::abs(mainLevel[active] - mainLevel[0]) <= 0.2);
    }
    CHECK(std::abs(mainLevel[0]) <= 1.0);
}
