// The plugin with a room, end to end: the raytracing worker (core) traces on the CPU (plugin tests
// force "cpu" from P06 on) or on the GPU, hands the IR to the plugin's IR sink (IRUpdateQueue) and
// the audio path convolves with it. The GPU variant skips without a GPU.

#include "PluginProcessor.h"

#include <nowave/engine/RaytracingWorker.h>
#include <nowave/scene/RoomPresets.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <thread>

namespace
{
constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

double energy(const juce::AudioBuffer<float>& buffer)
{
    double sum = 0.0;
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            sum += static_cast<double>(buffer.getSample(ch, i)) * buffer.getSample(ch, i);
    return sum;
}

// Energy of the 0.5 s after a unit impulse (block 0 excluded), relative to the impulse energy.
double tailRatioAfterImpulse(NoWaveAudioProcessor& processor)
{
    juce::AudioBuffer<float> buffer(2, kBlockSize);
    juce::MidiBuffer midi;
    buffer.clear();
    buffer.setSample(0, 0, 1.0f);
    buffer.setSample(1, 0, 1.0f);
    processor.processBlock(buffer, midi);

    double tail = 0.0;
    for (int block = 1; block < 48; ++block)
    {
        buffer.clear();
        processor.processBlock(buffer, midi);
        tail += energy(buffer);
    }
    return tail / 2.0;
}
} // namespace

static void checkRoomConvolution(const nowave::DeviceId& device)
{
    using namespace std::chrono_literals;
    NoWaveAudioProcessor processor;
    processor.setDevice(device);
    processor.setRoomMesh(nowave::RoomPresets::createMesh(nowave::RoomPresetId::Studio),
                          "preset", "studio");
    processor.setRateAndBufferSizeDetails(kSampleRate, kBlockSize);
    processor.prepareToPlay(kSampleRate, kBlockSize);

    // Ready: the worker traced the room and its IR sink accepted the IR.
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (processor.getSimulationStatus() != nowave::SimulationStatus::Ready &&
           processor.getSimulationStatus() != nowave::SimulationStatus::Failed &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(10ms);
    INFO("device: " << processor.getActiveDeviceName());
    REQUIRE(processor.getSimulationStatus() == nowave::SimulationStatus::Ready);
    CHECK_FALSE(processor.isDeviceFallbackActive());

    // The audio thread takes the IR over on the next block; JUCE loads the convolution kernels on
    // a background thread and then crossfades. Feed silence until the reverb tail appears.
    juce::AudioBuffer<float> silence(2, kBlockSize);
    juce::MidiBuffer midi;
    double ratio = 0.0;
    for (int attempt = 0; attempt < 40 && ratio < 1.0e-4; ++attempt)
    {
        for (int block = 0; block < 10; ++block)
        {
            silence.clear();
            processor.processBlock(silence, midi);
            std::this_thread::sleep_for(5ms);
        }
        ratio = tailRatioAfterImpulse(processor);
    }
    processor.releaseResources();

    // Dry only (no IR) the tail is silent; with the room's IR it carries reverb energy.
    INFO("tail energy / impulse energy = " << ratio);
    REQUIRE(ratio >= 1.0e-4);
}

TEST_CASE("Plugin with a room preset convolves with the CPU impulse response", "[plugin]")
{
    checkRoomConvolution(nowave::DeviceId::cpu());
}

TEST_CASE("Plugin with a room preset convolves with the GPU impulse response", "[plugin][gpu]")
{
    const auto devices = nowave::RaytracingWorker::listDevices();
    if (devices.empty() || !devices.front().id.isGpu())
        SKIP("no Vulkan GPU available");
    checkRoomConvolution(devices.front().id);
}
