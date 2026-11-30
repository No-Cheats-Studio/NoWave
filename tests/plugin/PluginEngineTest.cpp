// The plugin on the NoWave engine (phase-1 P11): latency 0, the tail equals the IR length in
// seconds at every sample rate (no 192 000-sample cut any more), the supported bus layouts, the
// status sequence Computing -> Ready, the dry signal without an IR (also right after a sample-rate
// change, review R2-W2), the version.

#include "PluginTestSupport.h"

#include "engine/FaultInjection.h"

#include <nowave/juce/DeviceMenu.h>
#include <nowave/version.h>

#include <catch2/catch_message.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <vector>

using namespace nowave;
using namespace nowave::plugintest;

namespace
{
// Waits until the IR of the given rate is published (prepare() with a new rate re-synthesises).
std::shared_ptr<const ImpulseResponseSet> waitForIrAt(NoWaveAudioProcessor& processor, double sampleRate)
{
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 120s;
    for (;;)
    {
        auto irs = processor.getEngine().impulseResponses();
        if (irs != nullptr && irs->sampleRate == sampleRate
            && processor.getSimulationStatus() == SimulationStatus::Ready)
            return irs;
        if (processor.getSimulationStatus() == SimulationStatus::Failed || std::chrono::steady_clock::now() > deadline)
            return nullptr;
        std::this_thread::sleep_for(5ms);
    }
}

// Engine fault hook (core/src/engine/FaultInjection.h) that only pauses: while held, the
// simulation thread waits right before the next IR synthesis.
std::atomic<bool> synthesisHeld { false };
std::atomic<bool> synthesisWaiting { false };

void holdBeforeSynthesis(engine::testing::FaultPoint point)
{
    if (point != engine::testing::FaultPoint::Synthesis)
        return;
    synthesisWaiting = synthesisHeld.load();
    while (synthesisHeld.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    synthesisWaiting = false;
}

/** Installs the hook and releases and removes it again, also after a failed REQUIRE. */
struct ScopedSynthesisHold
{
    ScopedSynthesisHold()
    {
        synthesisHeld = true;
        engine::testing::setFaultHook(&holdBeforeSynthesis);
    }
    ~ScopedSynthesisHold() { release(); }
    ScopedSynthesisHold(const ScopedSynthesisHold&) = delete;
    ScopedSynthesisHold& operator=(const ScopedSynthesisHold&) = delete;
    void release()
    {
        synthesisHeld = false;
        engine::testing::setFaultHook(nullptr);
    }
};

double energyOf(const juce::AudioBuffer<float>& buffer, int channels)
{
    double sum = 0.0;
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            sum += static_cast<double>(buffer.getSample(ch, i)) * buffer.getSample(ch, i);
    return sum;
}
} // namespace

TEST_CASE("Plugin latency is 0 and the tail equals the IR length at 44.1 to 192 kHz", "[plugin]")
{
    NoWaveAudioProcessor processor;
    processor.setDevice(DeviceId::cpu());
    // The concert hall with the most reflections per ray rings longer than 1 s: at 192 kHz its IR
    // is longer than the former cut of 192 000 samples (kMaxIRSamples, IRUpdateQueue.h before P11).
    setParameter(processor, ParamIDs::rayBounces, static_cast<float>(kMaxRayBounces));
    processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::ConcertHall), "preset",
                          RoomPresets::toKey(RoomPresetId::ConcertHall));
    CHECK(processor.getEngine().tailSeconds() == 0.0); // no IR yet ...
    CHECK(processor.getTailLengthSeconds() == kMaxIrSeconds); // ... so the longest possible tail

    setParameter(processor, ParamIDs::dryWet, 100.0f);
    std::vector<double> tails;
    std::vector<int> lengths;
    for (const double rate : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        INFO(rate << " Hz");
        prepare(processor, rate, kBlockSize);
        CHECK(processor.getLatencySamples() == 0);
        const auto irs = waitForIrAt(processor, rate);
        REQUIRE(irs != nullptr);
        const double tail = processor.getTailLengthSeconds();
        std::printf("%6.0f Hz: IR %d samples, tail %.4f s, truncated %d\n", rate, irs->length, tail,
                    irs->truncated ? 1 : 0);
        CHECK(tail == irs->durationSeconds());
        CHECK_FALSE(irs->truncated);
        tails.push_back(tail);
        lengths.push_back(irs->length);

        // The convolver runs at this rate: an impulse leaves a reverb tail.
        juce::AudioBuffer<float> buffer(2, kBlockSize);
        juce::MidiBuffer midi;
        double wet = 0.0;
        for (int block = 0; block < 64; ++block)
        {
            buffer.clear();
            if (block == 16) // after the 25 ms fade-in at every rate
                buffer.setSample(0, 0, 1.0f);
            processor.processBlock(buffer, midi);
            if (block > 16)
                wet += energyOf(buffer, 2);
        }
        CHECK(wet > 1.0e-6);
    }
    REQUIRE(tails.front() > 1.0);
    for (const double tail : tails)
        CHECK(std::abs(tail - tails.front()) <= 2.0 / 44100.0); // equal in seconds (within 2 samples)
    // 192 kHz: longer than the former hard cut of 192 000 samples (1 s at 192 kHz).
    CHECK(lengths.back() > 192000);
    processor.releaseResources();
}

TEST_CASE("Plugin after a sample-rate change: dry signal and no Ready until the IR at the new rate", "[plugin]")
{
    NoWaveAudioProcessor processor;
    setUpStudio(processor);
    setParameter(processor, ParamIDs::dryWet, 100.0f); // wet only once an IR plays
    prepare(processor, 48000.0, kBlockSize);
    REQUIRE(waitForIrAt(processor, 48000.0) != nullptr);

    // The host switches to 96 kHz; the resynthesis waits in the hook. Until the new IR plays the
    // plugin must pass the dry signal (it plays no wet one) and must not show Ready.
    {
        ScopedSynthesisHold hold;
        prepare(processor, 96000.0, kBlockSize);
        using namespace std::chrono_literals;
        const auto deadline = std::chrono::steady_clock::now() + 30s;
        while (!synthesisWaiting.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(1ms);
        REQUIRE(synthesisWaiting.load());
        CHECK(processor.getSimulationStatus() == SimulationStatus::Computing);
        CHECK(juce_adapter::describeStatus(processor.getEngineStatus()).text.startsWith("Computing"));
        CHECK(processor.getEngine().tailSeconds() == 0.0);
        CHECK(processor.getTailLengthSeconds() == kMaxIrSeconds); // conservative without an IR

        Noise noise(61u);
        juce::AudioBuffer<float> buffer(2, kBlockSize);
        juce::MidiBuffer midi;
        double maxError = 0.0;
        for (int block = 0; block < 40; ++block) // 213 ms, far beyond the 25 ms mix ramp
        {
            std::vector<float> input(static_cast<std::size_t>(2 * kBlockSize));
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < kBlockSize; ++i)
                {
                    input[static_cast<std::size_t>(ch * kBlockSize + i)] = 0.5f * noise.next();
                    buffer.setSample(ch, i, input[static_cast<std::size_t>(ch * kBlockSize + i)]);
                }
            processor.processBlock(buffer, midi);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < kBlockSize; ++i)
                    maxError = std::max(maxError, static_cast<double>(std::abs(
                        buffer.getSample(ch, i) - input[static_cast<std::size_t>(ch * kBlockSize + i)])));
        }
        INFO("largest deviation from the dry input " << maxError);
        CHECK(maxError < 1.0e-6);
    }

    // Released: the IR at 96 kHz arrives, Ready again, and the wet signal replaces the dry one.
    const auto irs = waitForIrAt(processor, 96000.0);
    REQUIRE(irs != nullptr);
    CHECK(processor.getTailLengthSeconds() == irs->durationSeconds());
    CHECK(juce_adapter::describeStatus(processor.getEngineStatus()).text == "Ready | CPU");
    processor.releaseResources();
}

TEST_CASE("Plugin bus layouts: input and output independently mono or stereo", "[plugin]")
{
    NoWaveAudioProcessor processor;
    for (const int inputs : { 1, 2 })
        for (const int outputs : { 1, 2 })
        {
            INFO(inputs << " in, " << outputs << " out");
            CHECK(setLayout(processor, inputs, outputs));
            CHECK(processor.getTotalNumInputChannels() == inputs);
            CHECK(processor.getTotalNumOutputChannels() == outputs);
        }

    // With the sidechain buses of the processor (off), so only the main buses decide.
    const auto layout = [&](const juce::AudioChannelSet& in, const juce::AudioChannelSet& out)
    {
        auto result = makeLayout(processor, 2, 2);
        result.inputBuses.getReference(0) = in;
        result.outputBuses.getReference(0) = out;
        return result;
    };
    REQUIRE(processor.checkBusesLayoutSupported(layout(juce::AudioChannelSet::mono(), juce::AudioChannelSet::stereo())));
    CHECK_FALSE(processor.checkBusesLayoutSupported(
        layout(juce::AudioChannelSet::stereo(), juce::AudioChannelSet::create5point1())));
    CHECK_FALSE(processor.checkBusesLayoutSupported(
        layout(juce::AudioChannelSet::quadraphonic(), juce::AudioChannelSet::stereo())));
    CHECK_FALSE(processor.checkBusesLayoutSupported(
        layout(juce::AudioChannelSet::disabled(), juce::AudioChannelSet::stereo())));
    CHECK_FALSE(processor.checkBusesLayoutSupported(
        layout(juce::AudioChannelSet::mono(), juce::AudioChannelSet::disabled())));
}

TEST_CASE("Plugin status: Computing, then Ready on the CPU; the status line shows it", "[plugin]")
{
    NoWaveAudioProcessor processor;
    setUpStudio(processor);
    CHECK(processor.getSimulationStatus() == SimulationStatus::Idle);
    prepare(processor);

    using namespace std::chrono_literals;
    std::vector<SimulationStatus> seen;
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    while (std::chrono::steady_clock::now() < deadline)
    {
        const auto status = processor.getSimulationStatus();
        if (seen.empty() || seen.back() != status)
            seen.push_back(status);
        if (status == SimulationStatus::Ready || status == SimulationStatus::Failed)
            break;
        std::this_thread::sleep_for(1ms);
    }
    std::string sequence;
    for (const auto status : seen)
        sequence += std::to_string(static_cast<int>(status)) + " ";
    INFO("status sequence " << sequence);
    REQUIRE(!seen.empty());
    CHECK(seen.back() == SimulationStatus::Ready);
    const auto computing = std::find(seen.begin(), seen.end(), SimulationStatus::Computing);
    CHECK(computing != seen.end());
    CHECK(std::find(seen.begin(), seen.end(), SimulationStatus::Failed) == seen.end());

    const auto status = processor.getEngineStatus();
    CHECK(status.traces == 1);
    const auto line = juce_adapter::describeStatus(status);
    CHECK(line.text == "Ready | CPU");
    CHECK(line.tone == juce_adapter::StatusTone::Good);
    processor.releaseResources();
}

TEST_CASE("Plugin reports the longest possible tail before the first IR and the IR length afterwards", "[plugin]")
{
    NoWaveAudioProcessor processor;
    processor.setDevice(DeviceId::cpu());
    // Fresh plugin, before prepareToPlay and without any IR: hosts that ask only on activation must
    // not see 0 s (they would cut the tail).
    REQUIRE(processor.getEngine().tailSeconds() == 0.0);
    CHECK(processor.getTailLengthSeconds() == kMaxIrSeconds);
    CHECK(processor.getTailLengthSeconds() >= 1.0);

    // With an IR the tail is its length again.
    setParameter(processor, ParamIDs::dryWet, 100.0f);
    processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset",
                          RoomPresets::toKey(RoomPresetId::Studio));
    prepare(processor, 48000.0, kBlockSize);
    const auto irs = waitForIrAt(processor, 48000.0);
    REQUIRE(irs != nullptr);
    CHECK(processor.getTailLengthSeconds() == irs->durationSeconds());
    CHECK(processor.getTailLengthSeconds() < kMaxIrSeconds);
    processor.releaseResources();
}

TEST_CASE("Plugin without a room: the dry signal passes, the wet one is silent, status No room", "[plugin]")
{
    for (const auto& layout : { std::array<int, 2> { 2, 2 }, std::array<int, 2> { 1, 2 },
                                std::array<int, 2> { 1, 1 } })
    {
        const int inputs = layout[0];
        const int outputs = layout[1];
        INFO(inputs << " in, " << outputs << " out");
        NoWaveAudioProcessor processor;
        processor.setDevice(DeviceId::cpu());
        setParameter(processor, ParamIDs::dryWet, 100.0f); // even at 100 % wet the dry signal passes
        REQUIRE(setLayout(processor, inputs, outputs));
        prepare(processor);

        using namespace std::chrono_literals;
        const auto deadline = std::chrono::steady_clock::now() + 30s;
        while (processor.getSimulationStatus() != SimulationStatus::NoRoom && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(5ms);
        REQUIRE(processor.getSimulationStatus() == SimulationStatus::NoRoom);
        CHECK(juce_adapter::describeStatus(processor.getEngineStatus()).text.startsWith("No room"));
        CHECK(processor.getEngine().tailSeconds() == 0.0);
        CHECK(processor.getTailLengthSeconds() == kMaxIrSeconds); // conservative without an IR

        Noise noise(77u);
        juce::AudioBuffer<float> buffer(std::max(inputs, outputs), kBlockSize);
        juce::MidiBuffer midi;
        double maxError = 0.0;
        for (int block = 0; block < 20; ++block)
        {
            std::vector<float> input(static_cast<std::size_t>(kBlockSize));
            buffer.clear();
            for (int i = 0; i < kBlockSize; ++i)
            {
                input[static_cast<std::size_t>(i)] = 0.5f * noise.next();
                for (int ch = 0; ch < inputs; ++ch)
                    buffer.setSample(ch, i, input[static_cast<std::size_t>(i)]);
            }
            processor.processBlock(buffer, midi);
            for (int ch = 0; ch < outputs; ++ch)
                for (int i = 0; i < kBlockSize; ++i)
                    maxError = std::max(maxError, static_cast<double>(std::abs(
                                                      buffer.getSample(ch, i) - input[static_cast<std::size_t>(i)])));
        }
        INFO("largest deviation from the dry input " << maxError);
        CHECK(maxError < 1.0e-6);
        processor.releaseResources();
    }
}

TEST_CASE("Plugin at a sample rate the engine does not support passes the dry signal", "[plugin]")
{
    for (const double rate : { 22050.0, 384000.0 })
    {
        INFO(rate << " Hz");
        NoWaveAudioProcessor processor;
        setUpStudio(processor);
        setParameter(processor, ParamIDs::dryWet, 100.0f);
        prepare(processor, rate, kBlockSize);
        Noise noise(91u);
        juce::AudioBuffer<float> buffer(2, kBlockSize);
        juce::MidiBuffer midi;
        double maxError = 0.0;
        for (int block = 0; block < 8; ++block)
        {
            std::vector<float> input(static_cast<std::size_t>(2 * kBlockSize));
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < kBlockSize; ++i)
                {
                    input[static_cast<std::size_t>(ch * kBlockSize + i)] = 0.5f * noise.next();
                    buffer.setSample(ch, i, input[static_cast<std::size_t>(ch * kBlockSize + i)]);
                }
            processor.processBlock(buffer, midi);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < kBlockSize; ++i)
                    maxError = std::max(maxError, static_cast<double>(std::abs(
                        buffer.getSample(ch, i) - input[static_cast<std::size_t>(ch * kBlockSize + i)])));
        }
        CHECK(maxError < 1.0e-6);
        processor.releaseResources();
    }
}

TEST_CASE("Plugin version equals the core version (one version source)", "[plugin][version]")
{
    CHECK(juce::String(JucePlugin_VersionString) == juce::String(NOWAVE_VERSION_STRING));
    CHECK(JucePlugin_VersionCode == ((NOWAVE_VERSION_MAJOR << 16) | (NOWAVE_VERSION_MINOR << 8) | NOWAVE_VERSION_PATCH));
}
