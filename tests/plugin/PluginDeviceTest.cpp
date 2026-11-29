// Device choice of the plugin (phase-1 P06): the list has the CPU, the device "cpu" computes,
// the state stores the DeviceId and maps legacy device names, and without Vulkan drivers the
// plugin falls back to the CPU (hidden test, own ctest entry with VK_LOADER_DRIVERS_DISABLE=*).

#include "PluginProcessor.h"

#include <nowave/engine/RaytracingWorker.h>
#include <nowave/scene/RoomPresets.h>
#include <nowave/sim/Devices.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <thread>

namespace
{
constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;

nowave::SimulationStatus waitForResult(NoWaveAudioProcessor& processor)
{
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    while (processor.getSimulationStatus() != nowave::SimulationStatus::Ready
           && processor.getSimulationStatus() != nowave::SimulationStatus::Failed
           && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(10ms);
    return processor.getSimulationStatus();
}

// State of a processor whose stored device property is `stored`.
juce::MemoryBlock stateWithDevice(const juce::String& stored)
{
    NoWaveAudioProcessor source;
    source.getAPVTS().state.setProperty(nowave::StateProps::gpuDevice, stored, nullptr);
    juce::MemoryBlock state;
    source.getStateInformation(state);
    return state;
}

juce::String storedDevice(NoWaveAudioProcessor& processor)
{
    return processor.getAPVTS().state.getProperty(nowave::StateProps::gpuDevice).toString();
}

bool environmentSet(const char* name)
{
#if defined(_MSC_VER)
    char* value = nullptr;
    std::size_t size = 0;
    const bool set = _dupenv_s(&value, &size, name) == 0 && value != nullptr && value[0] != '\0';
    std::free(value);
    return set;
#else
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0';
#endif
}
} // namespace

TEST_CASE("Plugin device list contains the CPU as last entry", "[plugin][devices]")
{
    const auto devices = nowave::RaytracingWorker::listDevices();
    REQUIRE(!devices.empty());
    CHECK(devices.back().name == "CPU");
    CHECK(devices.back().id == nowave::DeviceId::cpu());
}

TEST_CASE("Plugin with device cpu computes the room on the CPU", "[plugin][devices]")
{
    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    CHECK(processor.getPreferredGpu() == "cpu");
    processor.setRoomMesh(nowave::RoomPresets::createMesh(nowave::RoomPresetId::Studio), "preset",
                          "studio");
    processor.setRateAndBufferSizeDetails(kSampleRate, kBlockSize);
    processor.prepareToPlay(kSampleRate, kBlockSize);

    REQUIRE(waitForResult(processor) == nowave::SimulationStatus::Ready);
    CHECK(processor.getActiveDeviceName() == "CPU");
    CHECK_FALSE(processor.isDeviceFallbackActive());
    processor.releaseResources();
}

TEST_CASE("Plugin state stores the DeviceId and maps legacy device names", "[plugin][devices]")
{
    SECTION("id round trip")
    {
        NoWaveAudioProcessor source;
        source.setDevice(nowave::DeviceId::cpu());
        juce::MemoryBlock state;
        source.getStateInformation(state);

        NoWaveAudioProcessor restored;
        restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        CHECK(restored.getDevice() == nowave::DeviceId::cpu());
        CHECK(storedDevice(restored) == "cpu");
    }
    SECTION("legacy name of a listed device")
    {
        // Before P06 the state held the device name; "CPU" is listed on every machine.
        const auto state = stateWithDevice("CPU");
        NoWaveAudioProcessor restored;
        restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        CHECK(restored.getDevice() == nowave::DeviceId::cpu());
        CHECK(storedDevice(restored) == "cpu"); // stored as id from now on
    }
    SECTION("legacy name of a GPU")
    {
        const auto devices = nowave::RaytracingWorker::listDevices();
        if (devices.empty() || !devices.front().id.isGpu())
            SKIP("no Vulkan GPU listed");
        const auto state = stateWithDevice(juce::String::fromUTF8(devices.front().name.c_str()));
        NoWaveAudioProcessor restored;
        restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        CHECK(restored.getDevice() == devices.front().id);
        CHECK(storedDevice(restored) == juce::String(devices.front().id.str()));
    }
    SECTION("unknown legacy name and empty value select the automatic choice")
    {
        for (const juce::String stored : { juce::String("Old GPU 1234"), juce::String() })
        {
            const auto state = stateWithDevice(stored);
            NoWaveAudioProcessor restored;
            restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
            CHECK(restored.getDevice() == nowave::DeviceId::automatic());
            CHECK(storedDevice(restored) == "auto");
        }
    }
    SECTION("editor string interface")
    {
        NoWaveAudioProcessor processor;
        processor.setPreferredGpu("cpu");
        CHECK(processor.getDevice() == nowave::DeviceId::cpu());
        processor.setPreferredGpu({});
        CHECK(processor.getDevice() == nowave::DeviceId::automatic());
        CHECK(processor.getPreferredGpu() == "auto");
    }
}

// Run by the ctest entry "plugin/devices: ... (VK_LOADER_DRIVERS_DISABLE=*)": the real Vulkan
// loader without drivers. Fails if started without the variable.
TEST_CASE("Plugin without Vulkan drivers computes the room on the CPU", "[.no-vulkan]")
{
    INFO("VK_LOADER_DRIVERS_DISABLE must be set (ctest entry)");
    REQUIRE((environmentSet("VK_LOADER_DRIVERS_DISABLE") || environmentSet("NOWAVE_FORCE_NO_VULKAN")));
    const auto devices = nowave::RaytracingWorker::listDevices();
    REQUIRE(devices.size() == 1);
    CHECK(devices.front().id == nowave::DeviceId::cpu());

    NoWaveAudioProcessor processor; // device "auto" (default)
    CHECK(processor.getDevice() == nowave::DeviceId::automatic());
    processor.setRoomMesh(nowave::RoomPresets::createMesh(nowave::RoomPresetId::Studio), "preset",
                          "studio");
    processor.setRateAndBufferSizeDetails(kSampleRate, kBlockSize);
    processor.prepareToPlay(kSampleRate, kBlockSize);

    REQUIRE(waitForResult(processor) == nowave::SimulationStatus::Ready);
    CHECK(processor.getActiveDeviceName() == "CPU");
    CHECK(processor.isDeviceFallbackActive());

    juce::AudioBuffer<float> buffer(2, kBlockSize);
    juce::MidiBuffer midi;
    buffer.clear();
    buffer.setSample(0, 0, 1.0f);
    processor.processBlock(buffer, midi);
    processor.releaseResources();
}
