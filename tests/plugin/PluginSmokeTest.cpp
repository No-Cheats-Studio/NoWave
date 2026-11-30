// Smoke test of the real plugin processor: prepare, process noise, release; and its lifecycle
// (P3-08, P3-Q12): threads only between prepareToPlay and releaseResources.

#include "PluginProcessor.h"
#include "PluginTestSupport.h"

#include "engine/FaultInjection.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <thread>

TEST_CASE("Plugin processes 200 blocks of stereo noise with finite output", "[plugin]")
{
    constexpr double kSampleRate = 48000.0;
    constexpr int kBlockSize = 512;
    constexpr int kBlocks = 200;

    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu()); // plugin tests force the CPU (phase-1 A13, P06)
    processor.setRateAndBufferSizeDetails(kSampleRate, kBlockSize);
    processor.prepareToPlay(kSampleRate, kBlockSize);
    REQUIRE(processor.getTotalNumInputChannels() == 2);
    REQUIRE(processor.getTotalNumOutputChannels() == 2);

    juce::AudioBuffer<float> buffer(2, kBlockSize);
    juce::MidiBuffer midi;
    juce::Random random(20261129); // fixed seed

    int nonFinite = 0;
    double outputEnergy = 0.0;
    for (int block = 0; block < kBlocks; ++block)
    {
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (int i = 0; i < kBlockSize; ++i)
                buffer.setSample(ch, i, random.nextFloat() - 0.5f);

        processor.processBlock(buffer, midi);

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            for (int i = 0; i < kBlockSize; ++i)
            {
                const float s = buffer.getSample(ch, i);
                if (!std::isfinite(s))
                    ++nonFinite;
                else
                    outputEnergy += static_cast<double>(s) * s;
            }
    }
    processor.releaseResources();

    REQUIRE(nonFinite == 0);
    // Without a room the plugin stays dry, so the output must still carry the input signal.
    REQUIRE(outputEnergy > 0.0);
}

TEST_CASE("Plugin lifecycle: no thread after releaseResources, Ready again after prepareToPlay without a new trace",
          "[plugin][lifecycle]")
{
    using namespace std::chrono_literals;
    using namespace nowave;
    using namespace nowave::plugintest;
    NoWaveAudioProcessor processor;
    setUpStudio(processor);
    // The constructor starts no thread (the parameters were pushed once).
    CHECK_FALSE(processor.getParameterBridge().isRunning());
    std::this_thread::sleep_for(100ms);
    CHECK(processor.getParameterBridge().wakeups() == 0);
    CHECK(processor.getSimulationStatus() == SimulationStatus::Idle);

    prepare(processor);
    CHECK(processor.getParameterBridge().isRunning());
    REQUIRE(waitForResult(processor) == SimulationStatus::Ready);
    const auto traces = processor.getEngineStatus().traces;
    CHECK(traces == 1);
    const double tail = processor.getEngine().tailSeconds();

    processor.releaseResources();
    CHECK_FALSE(processor.getParameterBridge().isRunning());
    // Neither the simulation thread nor the parameter thread wakes up while released.
    const auto simulationWakeups = engine::testing::simulationWakeups();
    const auto parameterWakeups = processor.getParameterBridge().wakeups();
    std::this_thread::sleep_for(300ms);
    CHECK(engine::testing::simulationWakeups() == simulationWakeups);
    CHECK(processor.getParameterBridge().wakeups() == parameterWakeups);
    // The IR stays.
    CHECK(processor.getSimulationStatus() == SimulationStatus::Ready);
    CHECK(processor.getEngine().tailSeconds() == tail);

    // Prepared again with nothing changed: Ready at once and no new trace, but both threads run.
    prepare(processor);
    CHECK(processor.getParameterBridge().isRunning());
    CHECK(processor.getSimulationStatus() == SimulationStatus::Ready);
    const auto started = std::chrono::steady_clock::now();
    CHECK(processor.waitForSimulation(5s));
    CHECK(std::chrono::steady_clock::now() - started < 1s);
    std::this_thread::sleep_for(300ms); // the simulation thread's first round and some polls
    CHECK(engine::testing::simulationWakeups() > simulationWakeups);
    CHECK(processor.getParameterBridge().wakeups() > parameterWakeups);
    CHECK(processor.getEngineStatus().traces == traces);
    CHECK(processor.getSimulationStatus() == SimulationStatus::Ready);

    // A change while released is traced once after prepareToPlay.
    processor.releaseResources();
    setParameter(processor, ParamIDs::srcX, -1.0f);
    std::this_thread::sleep_for(100ms);
    CHECK(processor.getEngineStatus().traces == traces);
    prepare(processor);
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    while (processor.getEngineStatus().traces == traces && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(5ms);
    CHECK(processor.getEngineStatus().traces == traces + 1);
    processor.releaseResources();
    CHECK_FALSE(processor.getParameterBridge().isRunning());
}
