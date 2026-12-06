// Standalone UI (phase-5 plan P5-13, label standalone): the "Audio input is muted." banner (F12a part C),
// the routing panel in the editor's dock, the window around both (banner above the editor, size limits,
// the display), and the byte-identical round trip of the standalone's state. A test device type in the
// host's device manager stands in for the audio hardware (pattern of StandaloneHostTest.cpp); settings,
// state files and room files live in temporary folders. The hidden [.standalone-gallery] writes the
// pictures of the design draft (docs/release-1-0/screens/phase-5/entwurf/standalone-*.png).

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "plugin/MessagePump.h"
#include "plugin/PluginTestSupport.h"
#include "standalone/InputMutedBanner.h"
#include "standalone/RoutingPanel.h"
#include "standalone/StandaloneHost.h"
#include "standalone/StandaloneWindow.h"
#include "ui/EditorLayout.h"
#include "ui/NoCheatsLookAndFeel.h"
#include "ui/Palette.h"
#include "ui/TextLine.h"

#include <nowave/scene/PathPolicy.h>
#include <nowave/scene/RoomPresets.h>
#include <nowave/scene/SceneFileLoader.h>

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace nowave;
using namespace nowave::standalone;
using namespace std::chrono_literals;

namespace
{
constexpr double kRate = 48000.0;
constexpr int kBlock = 256;
constexpr int kDeviceInputs = 4;
constexpr int kDeviceOutputs = 2;
constexpr const char* kDeviceName = "NoWave UI Test Device";

juce::BigInteger lowest(const juce::BigInteger& bits, int count)
{
    juce::BigInteger result;
    for (int b = 0; b < count; ++b)
        result.setBit(b, bits[b]);
    return result;
}

/** 4 inputs, 2 outputs; never calls back (no driver thread). */
class UiTestDevice final : public juce::AudioIODevice
{
public:
    UiTestDevice() : juce::AudioIODevice(kDeviceName, "NoWaveUiTest") {}
    ~UiTestDevice() override { close(); }

    juce::StringArray getOutputChannelNames() override { return { "Out 1", "Out 2" }; }
    juce::StringArray getInputChannelNames() override { return { "In 1", "In 2", "In 3", "In 4" }; }
    juce::Array<double> getAvailableSampleRates() override { return { kRate }; }
    juce::Array<int> getAvailableBufferSizes() override { return { kBlock }; }
    int getDefaultBufferSize() override { return kBlock; }
    juce::String open(const juce::BigInteger& inputs, const juce::BigInteger& outputs, double, int) override
    {
        activeInputs = lowest(inputs, kDeviceInputs);
        activeOutputs = lowest(outputs, kDeviceOutputs);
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

class UiTestDeviceType final : public juce::AudioIODeviceType
{
public:
    UiTestDeviceType() : juce::AudioIODeviceType("NoWaveUiTest") {}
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
        return new UiTestDevice();
    }
};

/** Adds the test device type (the only one, so no real device is touched) and opens its device. */
void openTestDevice(StandaloneHost& host)
{
    host.deviceManager().addAudioDeviceType(std::make_unique<UiTestDeviceType>());
    const auto error = host.openAudioDevice(nullptr, kDeviceInputs, kDeviceOutputs);
    INFO("open: " << error);
    REQUIRE(error.isEmpty());
}

template <typename T>
std::vector<T*> collect(juce::Component& root)
{
    std::vector<T*> found;
    const std::function<void(juce::Component&)> walk = [&](juce::Component& component) {
        if (auto* match = dynamic_cast<T*>(&component))
            found.push_back(match);
        for (auto* child : component.getChildren())
            walk(*child);
    };
    walk(root);
    return found;
}

juce::ToggleButton& crossPoint(const std::vector<juce::ToggleButton*>& points, const juce::String& tooltip)
{
    const auto found = std::find_if(points.begin(), points.end(), [&](auto* point) { return point->getTooltip() == tooltip; });
    INFO(tooltip);
    REQUIRE(found != points.end());
    return **found;
}

/** A click as the user does it, at once (Button::triggerClick only posts a message). */
void click(juce::Button& button)
{
    if (button.getClickingTogglesState())
        button.setToggleState(!button.getToggleState(), juce::sendNotificationSync);
    else if (button.onClick)
        button.onClick();
}

std::pair<int, int> sizeOf(const juce::Component& component)
{
    return { component.getWidth(), component.getHeight() };
}

bool menuTicked(StandaloneWindow& window)
{
    const auto menu = window.getMenuForIndex(1, {});
    for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
        if (it.getItem().itemID == StandaloneWindow::muteInput)
            return it.getItem().isTicked;
    return false;
}

struct TempFolder
{
    juce::File folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("p513_standalone_ui_" + juce::Uuid().toString());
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

void setParameter(StandaloneHost& host, const char* id, float value)
{
    auto* parameter = host.nowaveProcessor().getAPVTS().getParameter(id);
    REQUIRE(parameter != nullptr);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

/** A cube room as OBJ text (12 triangles). */
const char* cubeRoomObj()
{
    return "v -2 0 -2.5\nv 2 0 -2.5\nv 2 0 2.5\nv -2 0 2.5\n"
           "v -2 3 -2.5\nv 2 3 -2.5\nv 2 3 2.5\nv -2 3 2.5\n"
           "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\nf 1 5 6\nf 1 6 2\n"
           "f 2 6 7\nf 2 7 3\nf 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n";
}
} // namespace

TEST_CASE("Standalone UI: banner and routing panel are created on a host without an audio device",
          "[standalone]")
{
    StandaloneHost host;
    {
        InputMutedBanner banner(host);
        RoutingPanel routing(host);
        banner.setSize(800, 32);
        routing.setSize(340, 420);
        CHECK(host.isInputMuted()); // creating them changes nothing
    }
    CHECK(host.isInputMuted());
}

TEST_CASE("Standalone banner: shown while the input is muted, Unmute switches it on and hides it, muting again shows it",
          "[standalone][banner]")
{
    StandaloneHost host; // the input starts muted (feedback protection)
    InputMutedBanner banner(host);
    banner.setSize(800, InputMutedBanner::kHeight);
    int shownOrHidden = 0;
    int unmuted = 0;
    banner.onVisibilityChanged = [&] { ++shownOrHidden; };
    banner.onMuteChanged = [&] { ++unmuted; };

    CHECK(host.isInputMuted());
    CHECK(banner.isVisible());
    CHECK(banner.getMessage().getText() == "Audio input is muted.");
    CHECK(banner.getMessage().findColour(juce::Label::textColourId) == juce::Colour(token::warning)); // --warning
    CHECK(banner.getUnmuteButton().getButtonText() == "Unmute");
    CHECK(banner.getUnmuteButton().getWidth() >= 24);
    CHECK(banner.getUnmuteButton().getHeight() >= 24);
    CHECK(banner.getUnmuteButton().getTooltip().isNotEmpty()); // the explanation is in the tooltip, not on the surface
    CHECK(banner.getUnmuteButton().getRight() <= banner.getWidth());

    click(banner.getUnmuteButton());
    CHECK_FALSE(host.isInputMuted());
    CHECK_FALSE(banner.isVisible());
    CHECK(shownOrHidden == 1);
    CHECK(unmuted == 1);

    banner.refresh(); // nothing changed: no further message
    CHECK(shownOrHidden == 1);

    host.setInputMuted(true); // muted again from elsewhere
    banner.refresh();
    CHECK(banner.isVisible());
    CHECK(shownOrHidden == 2);
    CHECK(unmuted == 1);

#if NOWAVE_PLUGIN_TEST_CAN_PUMP
    // A change made outside (nobody calls refresh) is picked up by the banner's own timer.
    host.setInputMuted(false);
    CHECK(plugintest::pumpMessagesUntil([&] { return !banner.isVisible(); }, 3000ms));
    CHECK(shownOrHidden == 3);
#endif
}

TEST_CASE("Standalone window: the banner sits above the editor, Unmute and the menu keep banner, tick and size in sync",
          "[standalone][window][banner]")
{
    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());
    host.nowaveProcessor().setEditorSize(layout::kMinEditorWidth, layout::kMinEditorHeight); // fits every display
    {
        StandaloneWindow window(host, nullptr); // no settings: nothing is stored
        auto* editor = window.editor();
        auto* banner = window.banner();
        REQUIRE(editor != nullptr);
        REQUIRE(banner != nullptr);
        auto* content = window.getContentComponent();
        REQUIRE(content != nullptr);

        // Muted after the start: the banner is the top strip of the content, the editor below it.
        CHECK(host.isInputMuted());
        CHECK(menuTicked(window));
        CHECK(banner->isVisible());
        CHECK(content->isParentOf(banner));
        CHECK(content->isParentOf(editor));
        CHECK(banner->getY() == 0);
        CHECK(banner->getHeight() == InputMutedBanner::kHeight);
        CHECK(banner->getWidth() == content->getWidth());
        CHECK(editor->getY() == banner->getBottom());
        CHECK(editor->getBottom() == content->getHeight());
        const auto editorSize = sizeOf(*editor);
        CHECK(editorSize == std::make_pair(layout::kMinEditorWidth, layout::kMinEditorHeight)); // as stored
        const int heightWithBanner = window.getHeight();

        // Unmute: the input is on, the banner and the tick are gone, the window loses the banner's height,
        // the editor keeps its size (and so the state).
        click(banner->getUnmuteButton());
        CHECK_FALSE(host.isInputMuted());
        CHECK_FALSE(banner->isVisible());
        CHECK_FALSE(menuTicked(window));
        CHECK(editor->getY() == 0);
        CHECK(sizeOf(*editor) == editorSize);
        CHECK(window.getHeight() == heightWithBanner - InputMutedBanner::kHeight);
        CHECK(host.nowaveProcessor().getEditorSize().value() == std::make_pair(layout::kMinEditorWidth, layout::kMinEditorHeight));

        // The menu mutes again: the banner comes back and the window grows by its height.
        window.menuItemSelected(StandaloneWindow::muteInput, 1);
        CHECK(host.isInputMuted());
        CHECK(menuTicked(window));
        CHECK(banner->isVisible());
        CHECK(editor->getY() == InputMutedBanner::kHeight);
        CHECK(sizeOf(*editor) == editorSize);
        CHECK(window.getHeight() == heightWithBanner);

        // And the menu unmutes: banner away.
        window.menuItemSelected(StandaloneWindow::muteInput, 1);
        CHECK_FALSE(host.isInputMuted());
        CHECK_FALSE(banner->isVisible());
    }
    CHECK(host.processor().getActiveEditor() == nullptr);
}

TEST_CASE("Standalone window: size limits are the editor's plus menu bar, banner and frame, and the display bounds the start size",
          "[standalone][window]")
{
    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());

    SECTION("limits follow the banner")
    {
        StandaloneWindow window(host, nullptr);
        REQUIRE(window.editor() != nullptr);
        REQUIRE(window.banner() != nullptr);
        REQUIRE(window.isResizable());
        auto* constrainer = window.getConstrainer();
        REQUIRE(constrainer != nullptr);
        const auto border = window.getContentComponentBorder();
        const auto expect = [&](int banner) {
            CHECK(constrainer->getMinimumWidth() == layout::kMinEditorWidth + border.getLeftAndRight());
            CHECK(constrainer->getMinimumHeight() == layout::kMinEditorHeight + banner + border.getTopAndBottom());
            CHECK(constrainer->getMaximumWidth() == layout::kMaxEditorWidth + border.getLeftAndRight());
            CHECK(constrainer->getMaximumHeight() == layout::kMaxEditorHeight + banner + border.getTopAndBottom());
        };
        expect(InputMutedBanner::kHeight); // muted: the banner is shown
        click(window.banner()->getUnmuteButton());
        expect(0);
        window.perform(StandaloneWindow::muteInput);
        expect(InputMutedBanner::kHeight);
        CHECK(window.editor()->getWidth() >= layout::kMinEditorWidth);
        CHECK(window.editor()->getHeight() >= layout::kMinEditorHeight);
        CHECK(window.editor()->isResizable());
    }

    SECTION("a stored size that does not fit the display is reduced, within the editor limits")
    {
        const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        if (display == nullptr)
            SKIP("no display");
        host.nowaveProcessor().setEditorSize(layout::kMaxEditorWidth, layout::kMaxEditorHeight);
        StandaloneWindow window(host, nullptr);
        REQUIRE(window.editor() != nullptr);
        const auto border = window.getContentComponentBorder();
        const auto area = display->userArea;
        INFO("display " << area.toString() << ", window " << window.getWidth() << " x " << window.getHeight());
        CHECK(window.getWidth() <= std::max(area.getWidth(), layout::kMinEditorWidth + border.getLeftAndRight()));
        CHECK(window.getHeight()
              <= std::max(area.getHeight(),
                          layout::kMinEditorHeight + InputMutedBanner::kHeight + border.getTopAndBottom()));
        CHECK(window.editor()->getWidth() >= layout::kMinEditorWidth);
        CHECK(window.editor()->getHeight() >= layout::kMinEditorHeight);
        CHECK(window.editor()->getWidth() <= layout::kMaxEditorWidth);
        CHECK(window.editor()->getHeight() <= layout::kMaxEditorHeight);
        if (area.getWidth() < layout::kMaxEditorWidth || area.getHeight() < layout::kMaxEditorHeight)
            CHECK(sizeOf(*window.editor()) != std::make_pair(layout::kMaxEditorWidth, layout::kMaxEditorHeight)); // reduced
        // The state keeps the size that is shown.
        CHECK(host.nowaveProcessor().getEditorSize().value()
              == std::make_pair(window.editor()->getWidth(), window.editor()->getHeight()));
    }

    SECTION("a stored size that fits stays as it is")
    {
        const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        if (display == nullptr)
            SKIP("no display");
        host.nowaveProcessor().setEditorSize(1000, 600);
        StandaloneWindow window(host, nullptr);
        REQUIRE(window.editor() != nullptr);
        const auto border = window.getContentComponentBorder();
        if (display->userArea.getWidth() < 1000 + border.getLeftAndRight() + 16
            || display->userArea.getHeight() < 600 + InputMutedBanner::kHeight + border.getTopAndBottom() + 48)
            SKIP("the display is too small for 1000 x 600");
        CHECK(sizeOf(*window.editor()) == std::make_pair(1000, 600));
    }
}

TEST_CASE("Standalone routing panel: a panel of the editor's dock after Generator and Materials, no tool window",
          "[standalone][window][routing]")
{
    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());
    openTestDevice(host);
    {
        StandaloneWindow window(host, nullptr);
        auto* editor = dynamic_cast<NoWaveAudioProcessorEditor*>(window.editor());
        REQUIRE(editor != nullptr);
        auto* routing = window.routingPanel();
        REQUIRE(routing != nullptr);

        auto& dock = editor->getSidePanels();
        REQUIRE(dock.getNumPanels() == 3);
        CHECK(dock.getPanelId(0) == "generator");
        CHECK(dock.getPanelId(1) == "materials");
        CHECK(dock.getPanelId(2) == RoutingPanel::kPanelId);
        CHECK(dock.getPanel(RoutingPanel::kPanelId) == routing);
        REQUIRE(dock.getRailButton(RoutingPanel::kPanelId) != nullptr);
        CHECK(dock.getRailButton(RoutingPanel::kPanelId)->getTooltip() == "Routing");
        CHECK(dock.getRailButton(RoutingPanel::kPanelId)->getName() == "Routing");
        CHECK_FALSE(dock.isPanelOpen());
        CHECK_FALSE(routing->isVisible());

        // The menu item opens the panel; there is no "Routing" or "Meters" window any more.
        window.perform(StandaloneWindow::routing);
        CHECK(dock.getOpenPanelId() == RoutingPanel::kPanelId);
        CHECK(routing->isVisible());
        CHECK(dock.getRailButton(RoutingPanel::kPanelId)->getToggleState());
        CHECK(window.tool(StandaloneWindow::routing) == nullptr);
        CHECK(window.tool(static_cast<StandaloneWindow::MenuItem>(StandaloneWindow::routing + 1)) == nullptr);
        window.perform(StandaloneWindow::routing); // already open: stays open
        CHECK(dock.getOpenPanelId() == RoutingPanel::kPanelId);

        // Esc (the dock's own key) closes it again.
        CHECK(dock.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
        CHECK_FALSE(dock.isPanelOpen());
    }
    CHECK(host.processor().getActiveEditor() == nullptr);
}

TEST_CASE("Standalone routing panel: the cross points change the routing matrix as the old window did",
          "[standalone][routing]")
{
    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());
    openTestDevice(host);
    int changes = 0;
    RoutingPanel panel(host, [&] { ++changes; });
    panel.setSize(token::dockPanelWidth - 1, 600);

    const auto points = collect<juce::ToggleButton>(panel);
    CHECK(points.size() == static_cast<std::size_t>(kDeviceInputs * kBusChannels + kDeviceOutputs * kOutputChannels));
    CHECK(crossPoint(points, "In 1 -> Main L").getToggleState()); // the defaults
    CHECK(crossPoint(points, "Out R -> Out 2").getToggleState());
    CHECK_FALSE(crossPoint(points, "In 3 -> SC1 R").getToggleState());

    crossPoint(points, "In 3 -> SC1 R").setToggleState(true, juce::sendNotificationSync);
    crossPoint(points, "Out L -> Out 2").setToggleState(true, juce::sendNotificationSync);
    crossPoint(points, "In 1 -> Main L").setToggleState(false, juce::sendNotificationSync);
    CHECK(host.routing().state().input(2, 3));
    CHECK(host.routing().state().output(0, 1));
    CHECK_FALSE(host.routing().state().input(0, 0));
    CHECK(changes == 3); // the window stores the settings after each

    // Keyboard and screen reader: a cross point is focusable, named "<source> to <destination>", a toggle.
    auto& point = crossPoint(points, "In 3 -> SC1 R");
    CHECK(point.getWantsKeyboardFocus());
    CHECK(point.getTitle() == "In 3 to SC1 R");
    click(point); // Space on the focused point does this
    CHECK_FALSE(host.routing().state().input(2, 3));
    CHECK(changes == 4);
}

TEST_CASE("Standalone routing panel: rows fit the dock panel, targets are at least 24 px, the meters show with a device",
          "[standalone][routing]")
{
    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());
    openTestDevice(host);
    RoutingPanel panel(host);
    panel.setSize(token::dockPanelWidth - 1, 600);

    const auto points = collect<juce::ToggleButton>(panel);
    REQUIRE_FALSE(points.empty());
    auto* viewed = points.front()->getParentComponent();
    REQUIRE(viewed != nullptr);
    CHECK(viewed->getWidth() <= panel.getWidth()); // no horizontal scrolling
    for (auto* point : points)
    {
        CHECK(point->getWidth() >= 24);
        CHECK(point->getHeight() >= 24);
        CHECK(point->getX() >= 0);
        CHECK(point->getRight() <= viewed->getWidth());
    }

    // Names stay left of the matrix; two rows never overlap.
    const auto names = collect<TextLine>(panel);
    int nameLines = 0;
    for (auto* name : names)
        if (name->getTooltip() == name->getText() && name->getText().isNotEmpty())
        {
            ++nameLines;
            CHECK(name->getRight() <= points.front()->getX());
            CHECK(name->getHeight() >= 24);
        }
    CHECK(nameLines == kDeviceInputs + kDeviceOutputs);
    for (std::size_t i = 0; i < points.size(); ++i)
        for (std::size_t j = i + 1; j < points.size(); ++j)
            CHECK_FALSE(points[i]->getBounds().intersects(points[j]->getBounds()));

    CHECK(panel.getMeters().isVisible());
    CHECK(panel.getMeters().getHeight() >= 100);
    CHECK(panel.getMeters().getRight() <= viewed->getWidth());
    const auto image = panel.getMeters().createComponentSnapshot(panel.getMeters().getLocalBounds(), true, 1.0f);
    CHECK(image.isValid());
}

TEST_CASE("Standalone routing panel: without a device it says so and offers Audio Settings, with one the rows appear",
          "[standalone][routing]")
{
    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());
    int audioSettings = 0;
    RoutingPanel panel(host, {}, [&] { ++audioSettings; });
    panel.setSize(token::dockPanelWidth - 1, 600);

    CHECK(collect<juce::ToggleButton>(panel).empty());
    CHECK_FALSE(panel.getMeters().isVisible());
    const auto buttons = collect<juce::TextButton>(panel);
    REQUIRE(buttons.size() == 1);
    CHECK(buttons.front()->getButtonText() == "Audio Settings...");
    CHECK(buttons.front()->getHeight() >= 24);
    click(*buttons.front());
    CHECK(audioSettings == 1);
    const auto labels = collect<juce::Label>(panel);
    CHECK(std::any_of(labels.begin(), labels.end(), [](auto* label) { return label->getText() == "No audio device is open."; }));

#if NOWAVE_PLUGIN_TEST_CAN_PUMP
    // A device opens (the device manager tells it asynchronously): the matrix is built.
    openTestDevice(host);
    CHECK(plugintest::pumpMessagesUntil([&] { return !collect<juce::ToggleButton>(panel).empty(); }, 3000ms));
    CHECK(collect<juce::ToggleButton>(panel).size()
          == static_cast<std::size_t>(kDeviceInputs * kBusChannels + kDeviceOutputs * kOutputChannels));
    CHECK(collect<juce::TextButton>(panel).empty());
    CHECK(panel.getMeters().isVisible());
#endif
}

TEST_CASE("Standalone round trip: state file, settings and the window leave the bytes of the state unchanged",
          "[standalone][state][roundtrip]")
{
    TempFolder temp;
    const auto folder = temp.folder.getChildFile(juce::String(juce::CharPointer_UTF8("R\xc3\xa4ume_\xc3\xbc")));
    REQUIRE(folder.createDirectory());
    const auto roomFile = folder.getChildFile(juce::String(juce::CharPointer_UTF8("raum_\xc3\xbc.obj")));
    REQUIRE(roomFile.replaceWithText(cubeRoomObj()));

    const auto prepare = [&](StandaloneHost& host, int variant) {
        host.nowaveProcessor().setDevice(DeviceId::cpu());
        if (variant == 0)
            return; // the state of a new host
        setParameter(host, ParamIDs::dryWet, 35.0f);
        setParameter(host, ParamIDs::gain, -6.5f);
        setParameter(host, ParamIDs::sidechains[1].enabled, 1.0f);
        host.nowaveProcessor().setEditorSize(1100, 700);
        if (variant == 1)
            host.nowaveProcessor().setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset",
                                               RoomPresets::toKey(RoomPresetId::Studio));
        else
        {
            const auto loaded = SceneFileLoader::loadFromFile(pathFromUtf8(roomFile.getFullPathName().toStdString()));
            REQUIRE(loaded.success);
            host.nowaveProcessor().setRoomMesh(loaded.mesh, "file", roomFile.getFullPathName());
        }
    };

    for (int variant = 0; variant < 3; ++variant)
    {
        INFO("variant " << variant << (variant == 0 ? " (new host)" : variant == 1 ? " (studio preset)" : " (room file in an umlaut folder)"));
        StandaloneHost host;
        prepare(host, variant);
        const auto blob = host.getState();
        REQUIRE(blob.getSize() > 0);

        // state file: host -> file -> other host -> file -> bytes of the blob
        const auto first = temp.folder.getChildFile(juce::String("a") + kStateFileExtension);
        const auto second = temp.folder.getChildFile(juce::String("b") + kStateFileExtension);
        REQUIRE(host.saveStateFile(first).wasOk());
        CHECK(bytesOf(first) == blob);
        StandaloneHost other; // the device (cpu) comes from the state
        const auto loaded = other.loadStateFile(first);
        INFO(loaded.getErrorMessage());
        REQUIRE(loaded.wasOk());
        CHECK(other.getState() == blob); // save -> load -> save: the same bytes, not only the same parameters
        REQUIRE(other.saveStateFile(second).wasOk());
        CHECK(bytesOf(second) == bytesOf(first));

        // settings: the stored plugin state is the blob, a new host takes it back byte for byte
        const auto settingsFile = temp.folder.getChildFile(juce::String("s") + juce::String(variant) + ".settings");
        {
            juce::PropertiesFile settings(settingsFile, StandaloneHost::settingsOptions());
            host.saveSettings(settings);
            REQUIRE(settings.saveIfNeeded());
        }
        StandaloneHost restored;
        {
            juce::PropertiesFile settings(settingsFile, StandaloneHost::settingsOptions());
            restored.loadSettings(settings);
        }
        CHECK(restored.getState() == blob);
        juce::PropertiesFile again(temp.folder.getChildFile(juce::String("t") + juce::String(variant) + ".settings"),
                                   StandaloneHost::settingsOptions());
        restored.saveSettings(again);
        juce::MemoryBlock stored;
        REQUIRE(stored.fromBase64Encoding(again.getValue(settingskeys::pluginState)));
        CHECK(stored == blob);
    }

    SECTION("opening and closing the window writes nothing into the state (a size that fits)")
    {
        StandaloneHost host;
        prepare(host, 1);
        host.nowaveProcessor().setEditorSize(layout::kMinEditorWidth, layout::kMinEditorHeight);
        const auto blob = host.getState();
        {
            StandaloneWindow window(host, nullptr);
            REQUIRE(window.editor() != nullptr);
            window.perform(StandaloneWindow::routing); // opening a panel is not part of the state
            click(window.banner()->getUnmuteButton()); // the banner's change of size is not the editor's
        }
        const auto after = host.getState();
        std::size_t at = 0;
        while (at < std::min(after.getSize(), blob.getSize()) && after[at] == blob[at])
            ++at;
        INFO("first difference at byte " << at << ": before \"" << juce::String::fromUTF8(static_cast<const char*>(blob.getData()) + at, static_cast<int>(std::min<std::size_t>(70, blob.getSize() - at))) << "\" after \""
                                         << juce::String::fromUTF8(static_cast<const char*>(after.getData()) + at, static_cast<int>(std::min<std::size_t>(70, after.getSize() - at))) << "\"");
        CHECK(after == blob);
    }
}

TEST_CASE("Standalone UI gallery: banner, routing panel, window with the dock (design draft pictures)",
          "[.standalone-gallery]")
{
#if !NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    const auto write = [](juce::Component& component, const juce::String& name) {
        const auto file = plugintest::writeSnapshot(component, name);
        REQUIRE(file.existsAsFile());
    };

    StandaloneHost host;
    host.nowaveProcessor().setDevice(DeviceId::cpu());
    openTestDevice(host);
    {
        // Levels to look at: some signal in the meters (the UI timer takes it).
        std::array<std::vector<float>, 4> in;
        for (std::size_t c = 0; c < in.size(); ++c)
            in[c].assign(512, 0.15f * static_cast<float>(c + 1));
        const float* inputs[4] = { in[0].data(), in[1].data(), in[2].data(), in[3].data() };
        host.deviceInputMeter().process(inputs, 4, 512);
        host.sourceMeter().process(inputs, 4, 512);
        host.deviceOutputMeter().process(inputs, 2, 512);

        RoutingPanel panel(host);
        panel.setSize(token::dockPanelWidth - 1, 640);
        plugintest::pumpMessagesUntil([] { return false; }, 150ms); // the meters take the signal
        write(panel, "standalone-routing-panel");

        InputMutedBanner banner(host);
        banner.setSize(1280, InputMutedBanner::kHeight);
        write(banner, "standalone-banner-1280");
        banner.setSize(880, InputMutedBanner::kHeight);
        write(banner, "standalone-banner-880");
    }

    for (const auto& [width, height, name] : { std::tuple { 1280, 800, "standalone-window-routing-1280x800" },
                                                std::tuple { 880, 560, "standalone-window-routing-880x560" } })
    {
        host.setInputMuted(true);
        host.nowaveProcessor().setEditorSize(width, height);
        StandaloneWindow window(host, nullptr);
        REQUIRE(window.editor() != nullptr);
        window.perform(StandaloneWindow::routing);
        window.setTopLeftPosition(-10000, -10000);
        window.setVisible(true);
        plugintest::pumpMessagesUntil([] { return false; }, 250ms);
        write(window, name);
        window.setVisible(false);
    }

    // The tool dialogs under the app-wide look (the app sets it as the default).
    {
        const juce::SharedResourcePointer<StandaloneLookAndFeel> look;
        juce::LookAndFeel::setDefaultLookAndFeel(&look.get());
        host.nowaveProcessor().setEditorSize(1280, 800);
        StandaloneWindow window(host, nullptr);
        for (const auto& [item, name] : { std::pair { StandaloneWindow::renderFile, "standalone-dialog-render" },
                                          std::pair { StandaloneWindow::audioSettings, "standalone-dialog-audio" } })
        {
            auto* tool = window.tool(item);
            REQUIRE(tool != nullptr);
            tool->setTopLeftPosition(-10000, -9000);
            tool->setVisible(true);
            plugintest::pumpMessagesUntil([] { return false; }, 200ms);
            write(*tool, name);
            tool->setVisible(false);
        }
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    }
    host.closeAudioDevice();
#endif
}
