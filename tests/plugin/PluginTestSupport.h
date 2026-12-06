// Helpers shared by the plugin tests: parameters, bus layouts, waiting for the simulation,
// deterministic noise and PNG snapshots for the picture tests. Plugin tests force the device "cpu"
// (phase-1 A13).
#pragma once

#include "PluginProcessor.h"

#include <nowave/scene/RoomPresets.h>

#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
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

/** Channel set of a bus with 0 (disabled), 1 (mono), 2 (stereo) or more (discrete) channels. */
inline juce::AudioChannelSet channelSet(int channels)
{
    if (channels <= 0)
        return juce::AudioChannelSet::disabled();
    if (channels == 1)
        return juce::AudioChannelSet::mono();
    if (channels == 2)
        return juce::AudioChannelSet::stereo();
    return juce::AudioChannelSet::discreteChannels(channels);
}

/**
 * Bus layout as the host negotiates it: the main input, the processor's other input buses (the
 * sidechains, P3-08) with sidechains[n - 1] channels (0 = disabled), and the output.
 */
inline juce::AudioProcessor::BusesLayout makeLayout(const juce::AudioProcessor& processor, int inputs, int outputs,
                                                    std::array<int, 3> sidechains = { 0, 0, 0 })
{
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add(channelSet(inputs));
    for (int bus = 1; bus < processor.getBusCount(true); ++bus)
        layout.inputBuses.add(channelSet(bus <= 3 ? sidechains[static_cast<std::size_t>(bus - 1)] : 0));
    layout.outputBuses.add(channelSet(outputs));
    return layout;
}

/** Main input and output with 1 (mono) or 2 (stereo) channels, sidechains off; false if rejected. */
inline bool setLayout(NoWaveAudioProcessor& processor, int inputs, int outputs)
{
    return processor.setBusesLayout(makeLayout(processor, inputs, outputs));
}

/** setLayout() with sidechain n on sidechains[n - 1] channels (0 = off). */
inline bool setLayout(NoWaveAudioProcessor& processor, int inputs, int outputs, std::array<int, 3> sidechains)
{
    return processor.setBusesLayout(makeLayout(processor, inputs, outputs, sidechains));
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

// --- Picture tests ([.screenshot], [.ui-screenshot], [.ui-gallery]; phase-5 plan 3.4) ----------
// Frozen after P5-01: the UI harness and the galleries of the panel and LookAndFeel tests write
// their PNGs through these helpers, so every picture set is written the same way. Message thread.

/** $NOWAVE_SCREENSHOT_DIR, else <temp>/nowave-screenshots; created if missing. */
inline juce::File snapshotDirectory()
{
    const auto variable = juce::SystemStats::getEnvironmentVariable("NOWAVE_SCREENSHOT_DIR", {});
    const auto folder = variable.isNotEmpty()
                            ? juce::File(variable)
                            : juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nowave-screenshots");
    static_cast<void>(folder.createDirectory());
    return folder;
}

/**
 * Writes `image` as <snapshotDirectory()>/<name>.png (an existing file is replaced) and returns the
 * file. juce::File() if the image is invalid, `name` is empty or not a plain file name (path
 * separators, "..", ':'), or writing fails. JUCE's PNG writer is deterministic: the same image
 * gives the same bytes.
 */
inline juce::File writeSnapshot(const juce::Image& image, const juce::String& name)
{
    if (!image.isValid() || name.isEmpty() || name.containsAnyOf("/\\:") || name.contains(".."))
        return {};
    const auto file = snapshotDirectory().getChildFile(name + ".png");
    if (file.exists() && !file.deleteFile())
        return {};
    {
        juce::FileOutputStream stream(file);
        if (!stream.openedOk())
            return {};
        juce::PNGImageFormat png;
        if (!png.writeImageToStream(image, stream))
            return {};
        stream.flush();
        if (stream.getStatus().failed())
            return {};
    }
    return file;
}

/**
 * Software snapshot of `component` over its local bounds at `scale` (children included; an OpenGL
 * area stays empty, the screenshot harness composes the capture itself), written by
 * writeSnapshot(image, name). The component needs a size > 0; it need not be on screen.
 */
inline juce::File writeSnapshot(juce::Component& component, const juce::String& name, float scale = 1.0f)
{
    if (component.getWidth() <= 0 || component.getHeight() <= 0 || !(scale > 0.0f))
        return {};
    return writeSnapshot(component.createComponentSnapshot(component.getLocalBounds(), true, scale), name);
}
} // namespace nowave::plugintest
