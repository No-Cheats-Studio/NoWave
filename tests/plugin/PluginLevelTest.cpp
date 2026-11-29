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

#include "PluginTestSupport.h"

#include <catch2/catch_message.hpp>

#include <algorithm>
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
