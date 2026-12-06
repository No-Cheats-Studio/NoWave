// UI screenshot harness of the standalone (phase-5 plan 3.4, P5-01): the hidden test
// [.ui-screenshot] renders u08 (the main window with the menu bar and the editor right after the
// start, input muted as feedback protection) and u09 (the routing view). Software snapshots only:
// the editor shows its start screen, so no OpenGL context is attached and no GPU is needed.
// A test device type in the host's device manager stands in for the audio hardware (pattern of
// StandaloneHostTest.cpp): 2 inputs and 2 outputs like the app's default, never a real device.
// A window outside the screen is not always the active one, and JUCE dims the menu bar of an inactive
// window (45 %); the pictures show the app in use, so the harness enables the menu bar before each
// snapshot (P5-14: without it two runs differed in the menu bar only).
//
// P5-13: u09 is now the editor with the routing panel open (the tool window is gone); u08 is the same
// view as before, with the banner. The file made the "before" set (P5-01, interface of 0cbbabf) and
// makes the "after" set (P5-14). Output: PNGs and index-standalone.md in
// plugintest::snapshotDirectory() ($NOWAVE_SCREENSHOT_DIR). Run only on purpose (command 8.5):
//   nowave_tests_standalone "[.ui-screenshot]" --reporter compact

#include "PluginProcessor.h"
#include "plugin/MessagePump.h"
#include "plugin/PluginTestSupport.h"
#include "standalone/StandaloneHost.h"
#include "standalone/StandaloneWindow.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <utility>

namespace
{
using namespace std::chrono_literals;

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;
constexpr const char* kDeviceName = "NoWave Screenshot Device";

juce::BigInteger lowest(const juce::BigInteger& bits, int count)
{
    juce::BigInteger result;
    for (int b = 0; b < count; ++b)
        result.setBit(b, bits[b]);
    return result;
}

/** 2 inputs, 2 outputs, 48 kHz; never calls back (no driver thread). */
class ScreenshotDevice final : public juce::AudioIODevice
{
public:
    ScreenshotDevice() : juce::AudioIODevice(kDeviceName, "NoWaveScreenshot") {}
    ~ScreenshotDevice() override { close(); }

    juce::StringArray getOutputChannelNames() override { return { "Out 1", "Out 2" }; }
    juce::StringArray getInputChannelNames() override { return { "In 1", "In 2" }; }
    juce::Array<double> getAvailableSampleRates() override { return { kRate }; }
    juce::Array<int> getAvailableBufferSizes() override { return { kBlock }; }
    int getDefaultBufferSize() override { return kBlock; }
    juce::String open(const juce::BigInteger& inputs, const juce::BigInteger& outputs, double, int) override
    {
        activeInputs = lowest(inputs, 2);
        activeOutputs = lowest(outputs, 2);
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
    int getCurrentBufferSizeSamples() override { return kBlock; }
    double getCurrentSampleRate() override { return kRate; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return activeOutputs; }
    juce::BigInteger getActiveInputChannels() const override { return activeInputs; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }

private:
    juce::AudioIODeviceCallback* callback = nullptr;
    juce::BigInteger activeInputs, activeOutputs;
    bool opened = false;
};

class ScreenshotDeviceType final : public juce::AudioIODeviceType
{
public:
    ScreenshotDeviceType() : juce::AudioIODeviceType("NoWaveScreenshot") {}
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
        return new ScreenshotDevice();
    }
};
} // namespace

TEST_CASE("UI screenshots of the standalone (muted input after the start, routing)", "[.ui-screenshot]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    using nowave::standalone::StandaloneHost;
    using nowave::standalone::StandaloneWindow;

    const auto outDir = nowave::plugintest::snapshotDirectory();
    REQUIRE(outDir.isDirectory());

    StandaloneHost host;
    host.nowaveProcessor().setDevice(nowave::DeviceId::cpu());
    host.deviceManager().addAudioDeviceType(std::make_unique<ScreenshotDeviceType>());
    const auto error = host.openAudioDevice(nullptr);
    INFO("open: " << error);
    REQUIRE(error.isEmpty());

    juce::String index;
    index << "# UI-Screenshots Standalone \"" << outDir.getFileName() << "\" (Harness P5-01)\n\n"
          << "- Erzeugt: " << juce::Time::getCurrentTime().toISO8601(true)
          << " mit `nowave_tests_standalone \"[.ui-screenshot]\"` (tests/standalone/StandaloneScreenshotTest.cpp, "
          << "Fenster bei (-10000, -10000), Testgeraet 2 Ein- und 2 Ausgaenge, kein GL).\n\n"
          << "| Datei | Inhalt | Bytes | Pixel |\n"
          << "|---|---|---|---|\n";
    const auto addRow = [&index](const juce::File& file, const juce::String& description, const juce::Image& image)
    {
        index << "| " << file.getFileName() << " | " << description << " | " << juce::String(file.getSize()) << " | "
              << image.getWidth() << " x " << image.getHeight() << " |\n";
    };

    {
        StandaloneWindow window(host, nullptr); // no settings: nothing is stored
        REQUIRE(window.editor() != nullptr);
        REQUIRE(host.isInputMuted()); // the state after the start that u08 documents
        window.editor()->setSize(1280, 800);
        window.setTopLeftPosition(-10000, -10000);
        window.setVisible(true);
        nowave::plugintest::pumpMessagesUntil([] { return false; }, 200ms); // pending layout and repaints

        // u08: the client area of the window (menu bar and editor; the title bar is native).
        const auto showMenuBarInUse = [&window]
        {
            if (auto* bar = window.getMenuBarComponent())
                bar->setEnabled(true);
        };
        showMenuBarInUse();
        const auto main = window.createComponentSnapshot(window.getLocalBounds(), true, 1.0f);
        const auto u08 = nowave::plugintest::writeSnapshot(main, "u08-standalone-input-muted");
        REQUIRE(u08.existsAsFile());
        addRow(u08, "Standalone after the start: input muted (shown only as a menu tick before phase 5)", main);

        // u09: the routing view (before phase 5 the tool window "Routing...", since P5-13 the panel in the dock).
        window.perform(StandaloneWindow::routing);
        nowave::plugintest::pumpMessagesUntil([] { return false; }, 200ms);
        showMenuBarInUse();
        const auto routingImage = window.createComponentSnapshot(window.getLocalBounds(), true, 1.0f);
        const auto u09 = nowave::plugintest::writeSnapshot(routingImage, "u09-standalone-routing");
        REQUIRE(u09.existsAsFile());
        addRow(u09, "Standalone routing (device inputs to the bus channels, outputs, levels; panel in the dock)",
               routingImage);
        window.setVisible(false);
    }
    host.closeAudioDevice();

    REQUIRE(outDir.getChildFile("index-standalone.md").replaceWithText(index, false, false, "\n"));
#endif
}
