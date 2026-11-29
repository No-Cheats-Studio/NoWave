// Helpers shared by the plugin tests: parameters, bus layouts, waiting for the simulation and
// deterministic noise. Plugin tests force the device "cpu" (phase-1 A13).
#pragma once

#include "PluginProcessor.h"

#include <nowave/scene/RoomPresets.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <thread>

namespace nowave::plugintest
{
inline constexpr double kSampleRate = 48000.0;
inline constexpr int kBlockSize = 512;

/** Sets a parameter to a value in its own units (dB, %, choice index), as the host would. */
inline void setParameter(NoWaveAudioProcessor& processor, const char* id, float value)
{
    auto* parameter = processor.getAPVTS().getParameter(id);
    REQUIRE(parameter != nullptr);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

/** Main input and output bus with 1 (mono) or 2 (stereo) channels; false if rejected. */
inline bool setLayout(NoWaveAudioProcessor& processor, int inputs, int outputs)
{
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add(inputs == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo());
    layout.outputBuses.add(outputs == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo());
    return processor.setBusesLayout(layout);
}

/** A processor on the CPU with the studio preset (and optional types), not yet prepared. */
inline void setUpStudio(NoWaveAudioProcessor& processor)
{
    processor.setDevice(DeviceId::cpu());
    processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset", "studio");
}

inline void prepare(NoWaveAudioProcessor& processor, double sampleRate = kSampleRate,
                    int blockSize = kBlockSize)
{
    processor.setRateAndBufferSizeDetails(sampleRate, blockSize);
    processor.prepareToPlay(sampleRate, blockSize);
}

/** Waits until the simulation is Ready or Failed (or the timeout passes); returns the status. */
inline SimulationStatus waitForResult(NoWaveAudioProcessor& processor,
                                      std::chrono::seconds timeout = std::chrono::seconds(60))
{
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (processor.getSimulationStatus() != SimulationStatus::Ready
           && processor.getSimulationStatus() != SimulationStatus::Failed
           && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(5ms);
    return processor.getSimulationStatus();
}

/** Uniform noise of unit power (+-sqrt(3)), fixed seed. */
class Noise
{
public:
    explicit Noise(std::uint32_t seed) : random(seed) {}
    float next() { return distribution(random); }

private:
    std::mt19937 random;
    std::uniform_real_distribution<float> distribution { -std::sqrt(3.0f), std::sqrt(3.0f) };
};
} // namespace nowave::plugintest
