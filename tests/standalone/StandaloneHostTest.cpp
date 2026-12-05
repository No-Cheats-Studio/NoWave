// StandaloneHost, StandaloneWindow and the render runner (P3-13 steps 3 to 5) without hardware: a test
// device type in the host's AudioDeviceManager (added before a device is opened, so the manager
// creates no real device type and opens no real device), temporary folders for settings, state files
// and renders (never the real app data folder).

#include "PluginProcessor.h"
#include "plugin/MallocCounter.h"
#include "standalone/StandaloneHost.h"
#include "standalone/StandaloneWindow.h"
#include "support/AllocationCounter.h"

#include <nowave/scene/PathPolicy.h>
#include <nowave/scene/RoomPresets.h>
#include <nowave/scene/SceneFileLoader.h>

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <ios>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if JUCE_WINDOWS || JUCE_LINUX || JUCE_BSD
namespace juce::detail
{
// juce_events (juce_Messaging_windows.cpp, juce_Messaging_linux.cpp): dispatches one message of the
// message thread's queue; false if none was pending and returnIfNoPendingMessages is set.
bool dispatchNextMessageOnSystemQueue(bool returnIfNoPendingMessages);
} // namespace juce::detail
 #define NOWAVE_TEST_CAN_PUMP_MESSAGES 1
#else
 #define NOWAVE_TEST_CAN_PUMP_MESSAGES 0
#endif

using namespace nowave;
using namespace nowave::standalone;
using namespace std::chrono_literals;

namespace
{
constexpr double kRate = 48000.0;
constexpr int kDeviceBlock = 256;
constexpr int kDeviceInputs = 4;
constexpr int kDeviceOutputs = 2;
constexpr const char* kDeviceName = "NoWave Test Device";

juce::BigInteger lowest(const juce::BigInteger& bits, int count)
{
    juce::BigInteger result;
    for (int b = 0; b < count; ++b)
        result.setBit(b, bits[b]);
    return result;
}

/** 4 inputs, 2 outputs, 48 kHz, 256 samples; runBlock() plays the driver thread. */
class TestDevice final : public juce::AudioIODevice
{
public:
    TestDevice() : juce::AudioIODevice(kDeviceName, "NoWaveTest") {}
    ~TestDevice() override { close(); }

    juce::StringArray getOutputChannelNames() override { return { "Out 1", "Out 2" }; }
    juce::StringArray getInputChannelNames() override { return { "In 1", "In 2", "In 3", "In 4" }; }
    juce::Array<double> getAvailableSampleRates() override { return { kRate }; }
    juce::Array<int> getAvailableBufferSizes() override { return { kDeviceBlock }; }
    int getDefaultBufferSize() override { return kDeviceBlock; }

    juce::String open(const juce::BigInteger& inputs, const juce::BigInteger& outputs, double, int) override
    {
        activeInputs = lowest(inputs, kDeviceInputs);
        activeOutputs = lowest(outputs, kDeviceOutputs);
        numActiveInputs = activeInputs.countNumberOfSetBits();
        numActiveOutputs = activeOutputs.countNumberOfSetBits();
        opened = true;
        return {};
    }
    void close() override
    {
        stop();
        opened = false;
    }
    bool isOpen() override { return opened; }
    void start(juce::AudioIODeviceCallback* newCallback) override
    {
        if (newCallback != nullptr && callback == nullptr)
        {
            newCallback->audioDeviceAboutToStart(this);
            callback = newCallback;
        }
    }
    void stop() override
    {
        if (auto* old = std::exchange(callback, nullptr))
            old->audioDeviceStopped();
    }
    bool isPlaying() override { return callback != nullptr; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return kDeviceBlock; }
    double getCurrentSampleRate() override { return kRate; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return activeOutputs; }
    juce::BigInteger getActiveInputChannels() const override { return activeInputs; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }

    /** As the driver thread: one callback (through the device manager) with the active channels. */
    void runBlock(const float* const* inputs, float* const* outputs, int numSamples)
    {
        if (callback != nullptr)
            callback->audioDeviceIOCallbackWithContext(inputs, numActiveInputs, outputs, numActiveOutputs, numSamples,
                                                       {});
    }

private:
    juce::AudioIODeviceCallback* callback = nullptr;
    juce::BigInteger activeInputs, activeOutputs;
    int numActiveInputs = 0, numActiveOutputs = 0;
    bool opened = false;
};

class TestDeviceType final : public juce::AudioIODeviceType
{
public:
    TestDeviceType() : juce::AudioIODeviceType("NoWaveTest") {}
    void scanForDevices() override {}
    juce::StringArray getDeviceNames(bool) const override { return { kDeviceName }; }
    int getDefaultDeviceIndex(bool) const override { return 0; }
    int getIndexOfDevice(juce::AudioIODevice* device, bool) const override
    {
        return device != nullptr && device->getName() == kDeviceName ? 0 : -1;
    }
    bool hasSeparateInputsAndOutputs() const override { return false; }
    juce::AudioIODevice* createDevice(const juce::String& output, const juce::String& input) override
    {
        if ((output.isNotEmpty() && output != kDeviceName) || (input.isNotEmpty() && input != kDeviceName))
            return nullptr;
        return new TestDevice();
    }
};

/** Adds the test device type (the only one, so no real device is touched) and opens its device. */
TestDevice& openTestDevice(StandaloneHost& host)
{
    host.deviceManager().addAudioDeviceType(std::make_unique<TestDeviceType>());
    const auto error = host.openAudioDevice(nullptr, kDeviceInputs, kDeviceOutputs);
    INFO("open: " << error);
    REQUIRE(error.isEmpty());
    auto* device = dynamic_cast<TestDevice*>(host.deviceManager().getCurrentAudioDevice());
    REQUIRE(device != nullptr);
    return *device;
}

void waitForNoRoom(StandaloneHost& host)
{
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (host.nowaveProcessor().getSimulationStatus() != SimulationStatus::NoRoom
           && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(5ms);
    REQUIRE(host.nowaveProcessor().getSimulationStatus() == SimulationStatus::NoRoom);
}

/** Device input channel c: noise at level 0.1 * (c + 1); outputs prefilled with garbage. */
struct Signals
{
    std::array<std::vector<float>, kDeviceInputs> in;
    std::array<std::vector<float>, kDeviceOutputs> out;
    std::array<const float*, kDeviceInputs> inPointers {};
    std::array<float*, kDeviceOutputs> outPointers {};

    explicit Signals(int length)
    {
        std::mt19937 random(313u);
        std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
        for (std::size_t c = 0; c < in.size(); ++c)
        {
            in[c].resize(static_cast<std::size_t>(length));
            for (auto& sample : in[c])
                sample = 0.1f * static_cast<float>(c + 1) * noise(random);
            inPointers[c] = in[c].data();
        }
        for (std::size_t c = 0; c < out.size(); ++c)
        {
            out[c].assign(static_cast<std::size_t>(length), 99.0f);
            outPointers[c] = out[c].data();
        }
    }
};

float peakOf(const std::vector<float>& signal, int length)
{
    float peak = 0.0f;
    for (int i = 0; i < length; ++i)
        peak = std::max(peak, std::abs(signal[static_cast<std::size_t>(i)]));
    return peak;
}

float largestDifference(const std::vector<float>& a, const std::vector<float>& b, int length)
{
    float largest = 0.0f;
    for (int i = 0; i < length; ++i)
        largest = std::max(largest, std::abs(a[static_cast<std::size_t>(i)] - b[static_cast<std::size_t>(i)]));
    return largest;
}

void setParameter(StandaloneHost& host, const char* id, float value)
{
    auto* parameter = host.nowaveProcessor().getAPVTS().getParameter(id);
    REQUIRE(parameter != nullptr);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

float valueOf(StandaloneHost& host, const char* id)
{
    auto* parameter = host.nowaveProcessor().getAPVTS().getParameter(id);
    REQUIRE(parameter != nullptr);
    return parameter->convertFrom0to1(parameter->getValue());
}

bool sameParameters(juce::AudioProcessor& a, juce::AudioProcessor& b)
{
    const auto& pa = a.getParameters();
    const auto& pb = b.getParameters();
    if (pa.size() != pb.size())
        return false;
    for (int i = 0; i < pa.size(); ++i)
        if (pa[i]->getValue() != pb[i]->getValue())
            return false;
    return true;
}

struct TempFolder
{
    juce::File folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("p313_standalone_" + juce::Uuid().toString());
    TempFolder() { folder.createDirectory(); }
    ~TempFolder() { folder.deleteRecursively(); }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;
};

juce::MemoryBlock bytesOf(const juce::File& file)
{
    juce::MemoryBlock data;
    file.loadFileAsData(data);
    return data;
}

/** Restores an environment variable at the end of a test. */
class ScopedEnvironment
{
public:
    ScopedEnvironment(const char* variableName, const juce::String& value)
        : name(variableName), previous(juce::SystemStats::getEnvironmentVariable(variableName, {}))
    {
        set(value);
    }
    ~ScopedEnvironment() { set(previous); }
    ScopedEnvironment(const ScopedEnvironment&) = delete;
    ScopedEnvironment& operator=(const ScopedEnvironment&) = delete;

    void set(const juce::String& value) const
    {
#if JUCE_WINDOWS
        _wputenv_s(name.toWideCharPointer(), value.toWideCharPointer()); // empty removes it
#else
        if (value.isEmpty())
            unsetenv(name.toRawUTF8());
        else
            setenv(name.toRawUTF8(), value.toRawUTF8(), 1);
#endif
    }

private:
    juce::String name;
    juce::String previous;
};

/** Stereo 32-bit float WAV (read back exactly): left and right different noise. */
juce::File writeStereoInput(const juce::File& file, int length)
{
    juce::AudioBuffer<float> data(2, length);
    std::mt19937 random(1313u);
    std::uniform_real_distribution<float> noise(-0.3f, 0.3f);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < length; ++i)
            data.setSample(c, i, (c == 0 ? 1.0f : 0.5f) * noise(random));
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(new juce::FileOutputStream(file), kRate, 2, 32, {}, 0));
    REQUIRE(writer != nullptr);
    REQUIRE(writer->writeFromAudioSampleBuffer(data, 0, length));
    return file;
}

juce::AudioBuffer<float> readAudio(const juce::File& file)
{
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(new juce::FileInputStream(file), true));
    REQUIRE(reader != nullptr);
    juce::AudioBuffer<float> data(static_cast<int>(reader->numChannels), static_cast<int>(reader->lengthInSamples));
    REQUIRE(reader->read(&data, 0, data.getNumSamples(), 0, true, true));
    return data;
}

float largestDifference(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int length)
{
    float largest = 0.0f;
    for (int c = 0; c < std::min(a.getNumChannels(), b.getNumChannels()); ++c)
        for (int i = 0; i < length; ++i)
            largest = std::max(largest, std::abs(a.getSample(c, i) - b.getSample(c, i)));
    return largest;
}

#if NOWAVE_TEST_CAN_PUMP_MESSAGES
/** Runs the message loop of this (the message) thread until `done` or the timeout. */
bool pumpMessagesUntil(const std::function<bool()>& done, std::chrono::seconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!done())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        if (!juce::detail::dispatchNextMessageOnSystemQueue(true))
            std::this_thread::sleep_for(1ms);
    }
    return true;
}
#endif
} // namespace

TEST_CASE("Standalone host: A-13 buses, a test device with 4 inputs and 2 outputs, the signal at the routed output",
          "[standalone][host]")
{
    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());

    // A-13: main input and the 3 sidechains stereo, a stereo output; the processor as JUCE's
    // standalone wrapper creates it.
    auto& processor = host.processor();
    REQUIRE(processor.getBusCount(true) == 4);
    for (int bus = 0; bus < 4; ++bus)
        CHECK(processor.getChannelCountOfBus(true, bus) == 2);
    CHECK(processor.getChannelCountOfBus(false, 0) == 2);
    CHECK(processor.getTotalNumInputChannels() == kBusChannels);
    CHECK(processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone);
    CHECK(host.isInputMuted()); // as in JUCE's standalone: feedback protection until unmuted
    CHECK(host.routing().state() == RoutingState::defaults());
    CHECK(host.deviceManager().getCurrentAudioDevice() == nullptr); // the constructor opens nothing

    auto& device = openTestDevice(host);
    CHECK(host.deviceManager().getAvailableDeviceTypes().size() == 1); // no real device type created
    CHECK(device.isPlaying());
    const auto inputs = host.activeInputChannels();
    REQUIRE(inputs.size() == 4);
    CHECK(inputs[1].number == 1);
    CHECK(inputs[1].name == "In 2");
    const auto outputs = host.activeOutputChannels();
    REQUIRE(outputs.size() == 2);
    CHECK(outputs[1].name == "Out 2");
    waitForNoRoom(host); // without a room the dry signal passes exactly

    RoutingState routing;
    routing.setInput(1, 0, true);  // In 2 -> Main L
    routing.setInput(2, 3, true);  // In 3 -> SC1 R
    routing.setOutput(0, 1, true); // Out L -> device output 2
    host.routing().set(routing);
    host.setInputMuted(false);

    const auto run = [&](Signals& signals, int numSamples) {
        host.deviceInputMeter().reset();
        host.sourceMeter().reset();
        host.deviceOutputMeter().reset();
        device.runBlock(signals.inPointers.data(), signals.outPointers.data(), numSamples);
        host.deviceInputMeter().update(0.0);
        host.sourceMeter().update(0.0);
        host.deviceOutputMeter().update(0.0);
    };

    SECTION("signal path and meters")
    {
        Signals signals(kDeviceBlock);
        run(signals, kDeviceBlock);
        CHECK(largestDifference(signals.out[1], signals.in[1], kDeviceBlock) < 1.0e-6f);
        CHECK(peakOf(signals.out[0], kDeviceBlock) == 0.0f); // nothing routed to device output 1

        for (int c = 0; c < kDeviceInputs; ++c)
            CHECK(host.deviceInputMeter().level(c).peak == peakOf(signals.in[static_cast<std::size_t>(c)], kDeviceBlock));
        CHECK(host.sourceMeter().level(0).peak == peakOf(signals.in[1], kDeviceBlock)); // Main L
        CHECK(host.sourceMeter().level(3).peak == peakOf(signals.in[2], kDeviceBlock)); // SC1 R
        for (int b : { 1, 2, 4, 5, 6, 7 })
            CHECK(host.sourceMeter().level(b).peak == 0.0f);
        CHECK(std::abs(host.deviceOutputMeter().level(1).peak - peakOf(signals.in[1], kDeviceBlock)) < 1.0e-6f);
        CHECK(host.deviceOutputMeter().level(0).peak == 0.0f);

        // Switching the output cross point moves the signal to device output 1 with the next block.
        routing.setOutput(0, 1, false);
        routing.setOutput(0, 0, true);
        host.routing().set(routing);
        run(signals, kDeviceBlock);
        CHECK(largestDifference(signals.out[0], signals.in[1], kDeviceBlock) < 1.0e-6f);
        CHECK(peakOf(signals.out[1], kDeviceBlock) == 0.0f);

        // Input mute: the sources get silence at once; at the output only what the plugin's source
        // EQ still holds from the last block rings out, far below -120 dBFS.
        host.setInputMuted(true);
        run(signals, kDeviceBlock);
        CHECK(host.sourceMeter().level(0).peak == 0.0f);
        CHECK(host.sourceMeter().level(3).peak == 0.0f);
        const float mutedPeak = peakOf(signals.out[0], kDeviceBlock);
        INFO("output peak right after mute " << std::scientific << mutedPeak);
        CHECK(mutedPeak < 1.0e-6f);
        CHECK(host.deviceInputMeter().level(1).peak > 0.0f); // the device inputs are still metered
    }

    SECTION("device blocks larger and smaller than the prepared block")
    {
        for (const int numSamples : { 1000, 7, 1, kDeviceBlock + 1 })
        {
            INFO(numSamples << " samples");
            Signals signals(numSamples);
            run(signals, numSamples);
            CHECK(largestDifference(signals.out[1], signals.in[1], numSamples) < 1.0e-6f);
            CHECK(peakOf(signals.out[0], numSamples) == 0.0f);
        }
    }

    host.closeAudioDevice();
    CHECK(host.deviceManager().getCurrentAudioDevice() == nullptr);
}

TEST_CASE("Standalone host: the audio callback neither allocates nor frees, also while routing and mute change",
          "[standalone][host]")
{
    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());
    auto& device = openTestDevice(host);
    waitForNoRoom(host);
    host.setInputMuted(false);
    (void) nowave::test::mallocCountingAvailable(); // patches the import table once, on this thread

    RoutingState a = RoutingState::defaults();
    RoutingState b;
    for (int input = 0; input < kDeviceInputs; ++input)
        for (int bus = 0; bus < kBusChannels; ++bus)
            b.setInput(input, bus, true);
    b.setOutput(0, 1, true);
    b.setOutput(1, 0, true);

    // Both paths: the host's callback directly from its first block on, then through the device
    // manager (whose own scratch buffer grows once with the largest block, JUCE-internal).
    for (const bool throughDeviceManager : { false, true })
    {
        INFO((throughDeviceManager ? "through the device manager" : "host callback directly"));
        Signals signals(1000);
        std::atomic<bool> stop { false };
        std::atomic<bool> counting { false };
        std::size_t allocations = 0, blocks = 0;

        std::thread audio([&] {
            const std::array<int, 5> sizes { kDeviceBlock, 1000, 7, 1, 512 };
            const auto callback = [&](int numSamples) {
                if (throughDeviceManager)
                    device.runBlock(signals.inPointers.data(), signals.outPointers.data(), numSamples);
                else
                    host.audioDeviceIOCallbackWithContext(signals.inPointers.data(), kDeviceInputs,
                                                          signals.outPointers.data(), kDeviceOutputs, numSamples, {});
            };
            if (throughDeviceManager)
                callback(1000); // the device manager's scratch buffer
            const nowave::test::ScopedAllocationCounter heap;
            const nowave::test::ScopedMallocCounter cHeap;
            counting.store(true);
            while (!stop.load(std::memory_order_acquire))
            {
                callback(sizes[blocks % sizes.size()]);
                ++blocks;
            }
            allocations = heap.allocations() + heap.deallocations() + cHeap.allocations() + cHeap.deallocations();
        });

        while (!counting.load())
            std::this_thread::yield();
        // The message thread meanwhile: routing, mute and the meters' UI side.
        const auto end = std::chrono::steady_clock::now() + 300ms;
        int changes = 0;
        while (std::chrono::steady_clock::now() < end)
        {
            host.routing().set(changes % 2 == 0 ? b : a);
            host.setInputMuted(changes % 7 == 3);
            host.sourceMeter().update(0.01);
            host.deviceOutputMeter().update(0.01);
            ++changes;
            std::this_thread::sleep_for(1ms);
        }
        stop.store(true, std::memory_order_release);
        audio.join();

        INFO(blocks << " blocks, " << changes << " changes");
        CHECK(allocations == 0);
        CHECK(blocks > 100);
        CHECK(changes > 20);
    }
}

TEST_CASE("Standalone state file: written as the blob, loaded back identical, hostile files rejected",
          "[standalone][state]")
{
    TempFolder temp;
    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());
    setParameter(host, ParamIDs::dryWet, 35.0f);
    setParameter(host, ParamIDs::gain, -6.5f);
    setParameter(host, ParamIDs::sidechains[1].enabled, 1.0f);

    const auto file = temp.folder.getChildFile(juce::String("state") + kStateFileExtension);
    REQUIRE(host.saveStateFile(file).wasOk());
    const auto blob = host.getState();
    CHECK(bytesOf(file) == blob); // the file is the blob, unchanged (nowave-cli --state reads it)

    StandaloneHost other;
    const auto loaded = other.loadStateFile(file);
    INFO(loaded.getErrorMessage());
    REQUIRE(loaded.wasOk());
    CHECK(other.getState() == blob); // save -> load -> save: identical
    CHECK(sameParameters(host.processor(), other.processor()));
    CHECK(other.nowaveProcessor().getDevice() == DeviceId::cpu());

    SECTION("with a room the parameters and the room come back")
    {
        host.nowaveProcessor().setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset",
                                           RoomPresets::toKey(RoomPresetId::Studio));
        REQUIRE(host.saveStateFile(file).wasOk());
        CHECK(bytesOf(file) == host.getState());
        StandaloneHost third;
        REQUIRE(third.loadStateFile(file).wasOk());
        CHECK(sameParameters(host.processor(), third.processor()));
        CHECK(third.nowaveProcessor().getRoomMesh() != nullptr);
        CHECK(third.renderBlocker().isEmpty());
    }

    SECTION("hostile, oversized and missing files leave the state as it was")
    {
        const auto before = other.getState();
        const auto check = [&](const juce::File& hostile, const char* what) {
            INFO(what);
            const auto result = other.loadStateFile(hostile);
            CHECK(result.failed());
            CHECK(result.getErrorMessage().isNotEmpty());
            CHECK_FALSE(result.getErrorMessage().contains(temp.folder.getFullPathName())); // no paths
            CHECK(other.getState() == before);
        };
        const auto garbage = temp.folder.getChildFile("garbage.nwstate");
        REQUIRE(garbage.replaceWithText("not a state"));
        check(garbage, "text");

        const auto truncated = temp.folder.getChildFile("truncated.nwstate");
        REQUIRE(truncated.replaceWithData(blob.getData(), blob.getSize() / 2));
        check(truncated, "truncated blob");

        const auto huge = temp.folder.getChildFile("huge.nwstate");
        {
            juce::MemoryBlock big(8 * 1024 * 1024 + 1, true);
            std::memcpy(big.getData(), blob.getData(), blob.getSize());
            REQUIRE(huge.replaceWithData(big.getData(), big.getSize()));
        }
        check(huge, "larger than 8 MiB");
        check(temp.folder.getChildFile("missing.nwstate"), "missing");
        check(temp.folder, "a folder");
    }

    SECTION("saving to a folder or no file fails, reset gives the default state")
    {
        CHECK(host.saveStateFile(temp.folder).failed());
        CHECK(host.saveStateFile(juce::File()).failed());
        StandaloneHost fresh;
        host.resetState();
        CHECK(sameParameters(host.processor(), fresh.processor()));
        CHECK(valueOf(host, ParamIDs::dryWet) == valueOf(fresh, ParamIDs::dryWet));
    }
}

TEST_CASE("Standalone state file: saved and loaded in a folder with umlauts, with a room file from there",
          "[standalone][state][unicode]")
{
    // P4-02: "Räume_ü" (UTF-8 in the source). The state file goes through juce::File (UTF-16 on
    // Windows); the room path inside the state is UTF-8 and the processor opens it through the wide APIs.
    TempFolder temp;
    const auto folder = temp.folder.getChildFile(juce::String(juce::CharPointer_UTF8("R\xc3\xa4ume_\xc3\xbc")));
    REQUIRE(folder.createDirectory());
    const auto room = folder.getChildFile(juce::String(juce::CharPointer_UTF8("raum_\xc3\xbc.obj")));
    REQUIRE(room.replaceWithText("v -2 0 -2.5\nv 2 0 -2.5\nv 2 0 2.5\nv -2 0 2.5\n"
                                 "v -2 3 -2.5\nv 2 3 -2.5\nv 2 3 2.5\nv -2 3 2.5\n"
                                 "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\nf 1 5 6\nf 1 6 2\n"
                                 "f 2 6 7\nf 2 7 3\nf 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n"));
    const auto loadedRoom = SceneFileLoader::loadFromFile(pathFromUtf8(room.getFullPathName().toStdString()));
    REQUIRE(loadedRoom.success);

    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());
    setParameter(host, ParamIDs::dryWet, 35.0f);
    host.nowaveProcessor().setRoomMesh(loadedRoom.mesh, "file", room.getFullPathName());

    const auto file = folder.getChildFile(juce::String(juce::CharPointer_UTF8("zustand_\xc3\xa4")) + kStateFileExtension);
    REQUIRE(host.saveStateFile(file).wasOk());
    CHECK(bytesOf(file) == host.getState());

    StandaloneHost other;
    const auto loaded = other.loadStateFile(file);
    INFO(loaded.getErrorMessage());
    REQUIRE(loaded.wasOk());
    // Parameters, not the bytes: with a room the per-room settings are taken again from the live
    // parameters (dst/src_eq_mid_freq 999.99994 -> 1000.0), as in the preset-room section above.
    CHECK(sameParameters(host.processor(), other.processor()));
    const auto reloaded = other.getState();
    const std::string reloadedText(static_cast<const char*>(reloaded.getData()), reloaded.getSize());
    CHECK(reloadedText.find("R&#228;ume_&#252;") != std::string::npos); // the room path, XML-escaped
    CHECK(reloadedText.find("raum_&#252;.obj\"") != std::string::npos);
    const auto restoredRoom = other.nowaveProcessor().getRoomMesh();
    REQUIRE(restoredRoom != nullptr); // the room file of the state was found in the umlaut folder
    CHECK(restoredRoom->triangles.size() == 12);
    CHECK(other.renderBlocker().isEmpty());
}

TEST_CASE("Standalone settings: device setup, input mute, routing and plugin state in a properties file",
          "[standalone][settings]")
{
    TempFolder temp;
    const auto file = temp.folder.getChildFile(kSettingsFileName);

    RoutingState routing;
    routing.setInput(3, 6, true);
    routing.setOutput(1, 0, true);
    {
        StandaloneHost host;
        host.nowaveProcessor().setDevice(DeviceId::cpu());
        host.setInputMuted(false);
        host.routing().set(routing);
        setParameter(host, ParamIDs::dryWet, 35.0f);
        juce::PropertiesFile settings(file, StandaloneHost::settingsOptions());
        host.saveSettings(settings);
        CHECK(settings.getValue(settingskeys::routing) == juce::String(routing.toText()));
        CHECK_FALSE(settings.getBoolValue(settingskeys::muteInput, true));
        CHECK_FALSE(settings.containsKey(settingskeys::audioSetup)); // no device chosen, nothing stored
        juce::MemoryBlock stored;
        REQUIRE(stored.fromBase64Encoding(settings.getValue(settingskeys::pluginState)));
        CHECK(stored == host.getState());
        REQUIRE(settings.saveIfNeeded());
    }
    REQUIRE(file.existsAsFile());

    SECTION("a new host takes everything back")
    {
        StandaloneHost host;
        juce::PropertiesFile settings(file, StandaloneHost::settingsOptions());
        const juce::XmlElement setupXml("DEVICESETUP");
        settings.setValue(settingskeys::audioSetup, &setupXml);
        const auto setup = host.loadSettings(settings);
        REQUIRE(setup != nullptr);
        CHECK(setup->hasTagName("DEVICESETUP"));
        CHECK_FALSE(host.isInputMuted());
        CHECK(host.routing().state() == routing);
        CHECK(std::abs(valueOf(host, ParamIDs::dryWet) - 35.0f) < 1.0e-3f);
        CHECK(host.nowaveProcessor().getDevice() == DeviceId::cpu());
    }

    SECTION("missing or broken entries give the defaults and keep the state")
    {
        StandaloneHost host;
        const auto before = host.getState();
        juce::PropertiesFile settings(temp.folder.getChildFile("broken.settings"), StandaloneHost::settingsOptions());
        CHECK(host.loadSettings(settings) == nullptr);
        CHECK(host.isInputMuted());
        CHECK(host.routing().state() == RoutingState::defaults());

        host.setInputMuted(false);
        host.routing().set(routing);
        settings.setValue(settingskeys::routing, "nowave-routing 1 1 2");
        settings.setValue(settingskeys::pluginState, juce::MemoryBlock("garbage", 7).toBase64Encoding());
        CHECK(host.loadSettings(settings) == nullptr);
        CHECK(host.routing().state() == RoutingState::defaults());
        CHECK(host.isInputMuted());
        CHECK(host.getState() == before);
        settings.setValue(settingskeys::pluginState, "!!! not base64 !!!");
        host.loadSettings(settings);
        CHECK(host.getState() == before);
    }

    SECTION("NOWAVE_USER_DATA_DIR moves the settings file; without it the app data file is used")
    {
        {
            const ScopedEnvironment environment("NOWAVE_USER_DATA_DIR", temp.folder.getFullPathName());
            CHECK(StandaloneHost::settingsFile() == temp.folder.getChildFile(kSettingsFileName));
            environment.set("relative/folder"); // only absolute folders count
            CHECK(StandaloneHost::settingsFile() == StandaloneHost::settingsOptions().getDefaultFile());
            environment.set({});
            CHECK(StandaloneHost::settingsFile() == StandaloneHost::settingsOptions().getDefaultFile());
        }
        // The file name and folder of JUCE's standalone (NoWave 0.9.x); only the path is computed.
        CHECK(StandaloneHost::settingsOptions().getDefaultFile().getFileName() == kSettingsFileName);
    }
}

TEST_CASE("Standalone render: needs a room, renders the host's state, in the background with batch and cancel",
          "[standalone][render]")
{
    TempFolder temp;
    constexpr int kLength = 12000; // 0.25 s
    const auto input = writeStereoInput(temp.folder.getChildFile("take one.wav"), kLength);
    const auto inputAudio = readAudio(input);

    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());
    CHECK(host.renderBlocker().isNotEmpty()); // no room, nothing to render
    host.nowaveProcessor().setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset",
                                       RoomPresets::toKey(RoomPresetId::Studio));
    CHECK(host.renderBlocker().isEmpty());

    // Dry/wet 0 % gives the input back: the render processor has the host's state. On the message
    // thread the factory's message manager lock is had at once.
    setParameter(host, ParamIDs::dryWet, 0.0f);
    {
        offline::OfflineJob job;
        job.mainInput = input;
        job.output = temp.folder.getChildFile("dry.wav");
        job.format = offline::OutputFormat::Wav32f;
        job.tailSeconds = 0.0;
        offline::OfflineRenderer renderer(renderProcessorFactory(host.getState(), {}), &NoWaveAudioProcessor::waitReady);
        const std::atomic<bool> cancel { false };
        const auto result = renderer.render(job, [](double) {}, cancel);
        INFO(result.error);
        REQUIRE(result.ok);
        CHECK(result.samplesWritten == kLength);
        const auto dry = readAudio(job.output);
        REQUIRE(dry.getNumChannels() == 2);
        CHECK(largestDifference(dry, inputAudio, kLength) < 1.0e-6f);
    }

    SECTION("batch plan")
    {
        const auto folder = temp.folder.getChildFile("out");
        auto plan = makeBatchJobs({ input, input.getSiblingFile("take two.aiff") }, folder,
                                  offline::OutputFormat::Aiff24, 1.5, true);
        REQUIRE(plan.error.isEmpty());
        REQUIRE(plan.jobs.size() == 2);
        CHECK(plan.jobs[0].output == folder.getChildFile("take one.aiff"));
        CHECK(plan.jobs[1].output == folder.getChildFile("take two.aiff"));
        CHECK(plan.jobs[1].tailSeconds == 1.5);
        CHECK(plan.jobs[1].overwrite);
        CHECK(plan.jobs[1].format == offline::OutputFormat::Aiff24);

        // "Take One.aiff" and "take one.wav" would write the same file on Windows and macOS.
        plan = makeBatchJobs({ input, input.getSiblingFile("Take One.aiff") }, folder, offline::OutputFormat::Wav24, {},
                             false);
        CHECK(plan.error.isNotEmpty());
        CHECK(plan.jobs.empty());
        CHECK(makeBatchJobs({}, folder, offline::OutputFormat::Wav24, {}, false).error.isNotEmpty());
        CHECK(makeBatchJobs({ input }, juce::File(), offline::OutputFormat::Wav24, {}, false).error.isNotEmpty());
    }

#if NOWAVE_TEST_CAN_PUMP_MESSAGES
    SECTION("background batch, wet")
    {
        setParameter(host, ParamIDs::dryWet, 100.0f);
        const auto second = input.getSiblingFile("take two.wav");
        REQUIRE(input.copyFileTo(second));
        auto plan = makeBatchJobs({ input, second }, temp.folder.getChildFile("out"), offline::OutputFormat::Wav32f, 0.25,
                                  false);
        REQUIRE(plan.error.isEmpty());

        RenderRunner runner;
        REQUIRE(runner.start(plan.jobs, host.getState(), {}, true));
        // Its thread waits for the message manager lock, which only the message loop below grants.
        CHECK_FALSE(runner.start(plan.jobs, host.getState(), {}, true)); // one run at a time
        REQUIRE(pumpMessagesUntil([&] { return runner.isFinished() && !runner.isRunning(); }, 120s));
        REQUIRE(runner.results().size() == 2);
        CHECK(runner.progress() == 1.0);
        for (std::size_t i = 0; i < 2; ++i)
        {
            INFO("job " << i << ": " << runner.results()[i].error);
            CHECK(runner.results()[i].ok);
            CHECK(runner.results()[i].samplesWritten == kLength + 12000);
            const auto wet = readAudio(plan.jobs[i].output);
            CHECK(largestDifference(wet, inputAudio, kLength) > 0.01f); // the room, not the input
            CHECK(wet.getMagnitude(0, kLength) > 0.001f);
        }
    }

    SECTION("cancel, and destroying a running runner")
    {
        offline::OfflineJob job;
        job.mainInput = input;
        job.output = temp.folder.getChildFile("cancelled.wav");
        job.tailSeconds = 0.0;

        RenderRunner runner;
        REQUIRE(runner.start({ job }, host.getState(), {}, false));
        runner.cancel();
        REQUIRE(pumpMessagesUntil([&] { return runner.isFinished() && !runner.isRunning(); }, 60s));
        REQUIRE(runner.results().size() == 1);
        CHECK_FALSE(runner.results()[0].ok);
        CHECK(runner.results()[0].error == "Cancelled");
        CHECK_FALSE(job.output.exists());

        // The window closes during a render: the destructor cancels and waits; the thread's wait for
        // the message manager lock (not granted here) ends with the exit signal.
        job.output = temp.folder.getChildFile("abandoned.wav");
        const auto started = std::chrono::steady_clock::now();
        {
            RenderRunner abandoned;
            REQUIRE(abandoned.start({ job }, host.getState(), { true, false, false }, false));
        }
        CHECK(std::chrono::steady_clock::now() - started < 10s);
        CHECK_FALSE(job.output.exists());
    }
#else
    WARN("No message loop pump on this platform: the RenderRunner sections are not run");
#endif
}

TEST_CASE("Standalone window: plugin editor, menus, tool windows, routing cross points and input mute",
          "[standalone][window]")
{
    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());
    openTestDevice(host);
    {
        StandaloneWindow window(host, nullptr); // no settings: nothing is stored
        REQUIRE(window.editor() != nullptr);
        CHECK(window.getContentComponent() == window.editor());
        CHECK(window.getMenuBarNames() == juce::StringArray { "File", "Audio" });

        const auto itemsOf = [&](int index) {
            std::vector<std::pair<int, juce::String>> items;
            const auto menu = window.getMenuForIndex(index, {});
            for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
                if (!it.getItem().isSeparator)
                    items.emplace_back(it.getItem().itemID, it.getItem().text);
            return items;
        };
        using Item = std::pair<int, juce::String>;
        CHECK(itemsOf(0) == std::vector<Item> { { StandaloneWindow::renderFile, "Render File..." },
                                                { StandaloneWindow::renderBatch, "Batch Render..." },
                                                { StandaloneWindow::saveState, "Save State..." },
                                                { StandaloneWindow::loadState, "Load State..." },
                                                { StandaloneWindow::resetState, "Reset to Default State" } });
        CHECK(itemsOf(1) == std::vector<Item> { { StandaloneWindow::audioSettings, "Audio Settings..." },
                                                { StandaloneWindow::muteInput, "Mute Audio Input" },
                                                { StandaloneWindow::routing, "Routing..." },
                                                { StandaloneWindow::meters, "Meters..." } });

        const auto muteTicked = [&] {
            const auto menu = window.getMenuForIndex(1, {});
            for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
                if (it.getItem().itemID == StandaloneWindow::muteInput)
                    return it.getItem().isTicked;
            return false;
        };
        CHECK(host.isInputMuted());
        CHECK(muteTicked());
        window.menuItemSelected(StandaloneWindow::muteInput, 1);
        CHECK_FALSE(host.isInputMuted());
        CHECK_FALSE(muteTicked());

        CHECK(window.tool(StandaloneWindow::saveState) == nullptr);
        for (const auto item : { StandaloneWindow::audioSettings, StandaloneWindow::routing, StandaloneWindow::meters,
                                 StandaloneWindow::renderFile, StandaloneWindow::renderBatch })
        {
            INFO("menu item " << static_cast<int>(item));
            auto* tool = window.tool(item);
            REQUIRE(tool != nullptr);
            CHECK_FALSE(tool->isVisible()); // created, shown only by perform()
            CHECK(window.tool(item) == tool);
            CHECK(tool->getContentComponent() != nullptr);
        }

        // The routing view: device inputs x 8 bus channels, device outputs x 2 processor outputs.
        std::vector<juce::ToggleButton*> crossPoints;
        const std::function<void(juce::Component&)> collect = [&](juce::Component& component) {
            if (auto* toggle = dynamic_cast<juce::ToggleButton*>(&component))
                crossPoints.push_back(toggle);
            for (auto* child : component.getChildren())
                collect(*child);
        };
        collect(*window.tool(StandaloneWindow::routing)->getContentComponent());
        CHECK(crossPoints.size() == static_cast<std::size_t>(kDeviceInputs * kBusChannels + kDeviceOutputs * kOutputChannels));
        const auto crossPoint = [&](const juce::String& tooltip) -> juce::ToggleButton& {
            const auto found = std::find_if(crossPoints.begin(), crossPoints.end(),
                                            [&](auto* toggle) { return toggle->getTooltip() == tooltip; });
            INFO(tooltip);
            REQUIRE(found != crossPoints.end());
            return **found;
        };
        CHECK(crossPoint("In 1 -> Main L").getToggleState()); // the defaults
        CHECK(crossPoint("Out R -> Out 2").getToggleState());
        CHECK_FALSE(crossPoint("In 3 -> SC1 R").getToggleState());

        crossPoint("In 3 -> SC1 R").setToggleState(true, juce::sendNotificationSync);
        crossPoint("Out L -> Out 2").setToggleState(true, juce::sendNotificationSync);
        crossPoint("In 1 -> Main L").setToggleState(false, juce::sendNotificationSync);
        CHECK(host.routing().state().input(2, 3));
        CHECK(host.routing().state().output(0, 1));
        CHECK_FALSE(host.routing().state().input(0, 0));
    }
    // The window has gone; the host and its processor outlive it.
    CHECK(host.processor().getActiveEditor() == nullptr);
}
