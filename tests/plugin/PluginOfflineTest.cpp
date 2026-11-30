// Offline bounce in the DAW: in non-realtime mode processBlock waits up to 30 s for the pending
// simulation, and the tail is the real IR length (phase-3 P3-Q8, label offline). Before P3-08 a
// bounce right after loading began dry (or with the old IR), because the simulation runs
// asynchronously (plan 2.4, R2-6b).

#include "PluginTestSupport.h"

#include <catch2/catch_message.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace nowave;
using namespace nowave::plugintest;

namespace
{
constexpr int kCompared = 4800; // the first 100 ms at 48 kHz

/** State of a plugin on the CPU with the studio preset, wet only. */
juce::MemoryBlock studioState()
{
    NoWaveAudioProcessor source;
    source.setDevice(DeviceId::cpu());
    source.setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset", RoomPresets::toKey(RoomPresetId::Studio));
    setParameter(source, ParamIDs::dryWet, 100.0f);
    juce::MemoryBlock state;
    source.getStateInformation(state);
    return state;
}

struct Bounce
{
    std::vector<float> input;
    std::vector<float> left;
    std::vector<float> right;
};

/** Mono noise in blocks of 512 through a mono-in / stereo-out processor, as a host bounces. */
Bounce bounce(NoWaveAudioProcessor& processor)
{
    Noise noise(8080u);
    Bounce result;
    juce::AudioBuffer<float> buffer(2, kBlockSize);
    juce::MidiBuffer midi;
    for (int done = 0; done < kCompared + kBlockSize; done += kBlockSize)
    {
        buffer.clear();
        for (int i = 0; i < kBlockSize; ++i)
        {
            const float x = 0.5f * noise.next();
            buffer.setSample(0, i, x);
            result.input.push_back(x);
        }
        processor.processBlock(buffer, midi);
        for (int i = 0; i < kBlockSize; ++i)
        {
            result.left.push_back(buffer.getSample(0, i));
            result.right.push_back(buffer.getSample(1, i));
        }
    }
    return result;
}

/**
 * Residual in dB of the first kCompared output samples against the input convolved directly with
 * the path of the main input (slot 0) to receiver 0: the plugin's IR, normalised, zero latency.
 */
double residualDb(const std::vector<float>& input, const std::vector<float>& output, const ImpulseResponseSet& irs)
{
    const float* h = irs.path(0, 0);
    double error = 0.0;
    double reference = 0.0;
    for (int n = 0; n < kCompared; ++n)
    {
        double y = 0.0;
        for (int k = 0; k <= n && k < irs.length; ++k)
            y += static_cast<double>(h[k]) * input[static_cast<std::size_t>(n - k)];
        const double e = output[static_cast<std::size_t>(n)] - y;
        error += e * e;
        reference += y * y;
    }
    return 10.0 * std::log10(std::max(error, 1.0e-300) / reference);
}

void checkBounce(NoWaveAudioProcessor& processor)
{
    const auto started = std::chrono::steady_clock::now();
    const Bounce result = bounce(processor);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    // processBlock waited: the room is ready without any waiting in the test.
    REQUIRE(processor.getSimulationStatus() == SimulationStatus::Ready);
    const auto irs = processor.getEngine().impulseResponses();
    REQUIRE(irs != nullptr);
    REQUIRE(irs->length > 0);
    const double left = residualDb(result.input, result.left, *irs);
    const double right = residualDb(result.input, result.right, *irs);
    std::printf("offline bounce: residual L %.1f dB, R %.1f dB against the room's IR, %.3f s\n", left, right, seconds);
    INFO("residual against the convolution with the IR: L " << left << " dB, R " << right << " dB");
    CHECK(left <= -60.0);
    CHECK(right <= -60.0);
    // The tail is the real IR length (P3-Q8, P12-4).
    CHECK(processor.getTailLengthSeconds() == irs->durationSeconds());
}
} // namespace

TEST_CASE("Offline bounce right after setStateInformation: the first 100 ms are the convolution with the room's IR",
          "[plugin][offline]")
{
    const juce::MemoryBlock state = studioState();
    SECTION("prepareToPlay, setStateInformation, bounce")
    {
        NoWaveAudioProcessor processor;
        processor.setDevice(DeviceId::cpu());
        REQUIRE(setLayout(processor, 1, 2));
        processor.setNonRealtime(true);
        prepare(processor);
        processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        checkBounce(processor);
        processor.releaseResources();
    }
    SECTION("setStateInformation, prepareToPlay, bounce")
    {
        NoWaveAudioProcessor processor;
        processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        REQUIRE(setLayout(processor, 1, 2));
        processor.setNonRealtime(true);
        CHECK(processor.getTailLengthSeconds() == kMaxIrSeconds); // no IR yet: the longest tail
        prepare(processor);
        checkBounce(processor);
        processor.releaseResources();
    }
}

TEST_CASE("waitForSimulation (WaitReady of P3-09): waits for the room, honours cancel, no wait without a thread",
          "[plugin][offline]")
{
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    std::atomic<bool> cancel { false };
    NoWaveAudioProcessor processor;
    setUpStudio(processor);

    // Not prepared: no simulation thread, so nothing will become ready and nothing is waited for.
    auto started = Clock::now();
    CHECK_FALSE(NoWaveAudioProcessor::waitReady(processor, 5s, cancel));
    CHECK(Clock::now() - started < 1s);

    prepare(processor);
    cancel = true;
    started = Clock::now();
    CHECK_FALSE(NoWaveAudioProcessor::waitReady(processor, 30s, cancel));
    CHECK(Clock::now() - started < 1s);
    cancel = false;
    REQUIRE(NoWaveAudioProcessor::waitReady(processor, 60s, cancel));
    CHECK(processor.getSimulationStatus() == SimulationStatus::Ready);

    // Nothing pending: true at once.
    started = Clock::now();
    CHECK(processor.waitForSimulation(5s));
    CHECK(Clock::now() - started < 1s);

    // Another room: the wait ends with its pass, not with the IR of the old room.
    const auto traces = processor.getEngineStatus().traces;
    processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::LivingRoom), "preset",
                          RoomPresets::toKey(RoomPresetId::LivingRoom));
    CHECK(processor.waitForSimulation(60s));
    CHECK(processor.getEngineStatus().traces == traces + 1);
    processor.releaseResources();
}
