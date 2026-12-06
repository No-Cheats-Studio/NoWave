// Functional editor (phase-3 P3-12, label editor): the sources panel with the sidechain parameters,
// the emitter snapshot the viewport draws, and "Open Scene...". The editor is created without a
// window, so the OpenGL context of the viewport never starts; the drawing itself is not tested here.
// P5-08a adds the layout of the real editor (rectangles, panels, sources), the files by drop and
// by the start screen (.json, .obj, .fbx), the stored size and the look and feel.

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "MessagePump.h"
#include "PluginTestSupport.h"
#include "ui/EditorLayout.h"
#include "ui/NoCheatsLookAndFeel.h"
#include "ui/StartScreenComponent.h"

#include <nowave/generator/GeneratorLimits.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <string>

namespace
{
using nowave::ParamIDs::sidechains;
using nowave::plugintest::setLayout;
using nowave::plugintest::setParameter;

// A small room without furniture: builds in milliseconds.
constexpr const char* kSceneJson = R"({
  "format": "nowave-scene",
  "version": 1,
  "name": "P3-12 test room",
  "description": "5 x 4 x 2.6 m, concrete, no furniture",
  "room": {
    "width": 5.0,
    "length": 4.0,
    "height": 2.6,
    "floorPlan": { "type": "regular", "walls": 4, "rotationDegrees": 0.0 },
    "patchSize": 1.0,
    "seed": 3,
    "walls": [ { "material": "concrete_rough", "fill": true } ],
    "floor": [ { "material": "concrete_floor", "fill": true } ],
    "ceiling": [ { "material": "concrete_rough", "fill": true } ]
  },
  "furnishing": { "enabled": false, "style": "garage", "density": 0.0, "seed": 1, "keepClear": [] },
  "furniture": { "overrides": [], "added": [] },
  "materials": []
})";

/** Active slots per source group of a snapshot (index = group). */
std::array<int, nowave::kMaxSourceGroups> activeSlotsPerGroup(const nowave::EmitterLayout& layout)
{
    std::array<int, nowave::kMaxSourceGroups> counts {};
    for (const auto& slot : layout.slots)
        if (slot.active)
            ++counts[slot.group];
    return counts;
}

/** A temporary file with the given text, removed at the end of the scope. */
struct TempFile
{
    explicit TempFile(const juce::String& text) : file(juce::File::createTempFile(".json"))
    {
        REQUIRE(file.replaceWithText(text));
    }
    ~TempFile() { file.deleteFile(); }
    juce::File file;
};
} // namespace

TEST_CASE("Editor opens and closes with 0 to 3 active sidechains and the snapshot follows", "[plugin][editor]")
{
    NoWaveAudioProcessor processor;
    nowave::plugintest::setUpStudio(processor);

    const auto mainSlots = activeSlotsPerGroup(processor.emitterSnapshot())[0];
    REQUIRE(mainSlots >= 1);

    for (int active = 0; active <= 3; ++active)
    {
        CAPTURE(active);
        std::array<int, 3> widths { 0, 0, 0 };
        for (int n = 0; n < 3; ++n)
        {
            const bool on = n < active;
            widths[static_cast<std::size_t>(n)] = on ? 2 : 0;
            setParameter(processor, sidechains[static_cast<std::size_t>(n)].enabled, on ? 1.0f : 0.0f);
        }
        REQUIRE(setLayout(processor, 2, 2, widths));

        const auto snapshot = processor.emitterSnapshot();
        CHECK(snapshot.slots.size() == static_cast<std::size_t>(nowave::kMaxSources));
        CHECK(snapshot.sources.size() == static_cast<std::size_t>(nowave::kMaxSources));
        const auto counts = activeSlotsPerGroup(snapshot);
        CHECK(counts[0] == mainSlots);
        for (int n = 1; n <= 3; ++n)
            CHECK(counts[static_cast<std::size_t>(n)] == (n <= active ? 1 : 0)); // Vocal: one slot

        std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
        REQUIRE(editor != nullptr);
        auto* noWaveEditor = dynamic_cast<NoWaveAudioProcessorEditor*>(editor.get());
        REQUIRE(noWaveEditor != nullptr);
        for (int n = 1; n <= 3; ++n)
            CHECK(noWaveEditor->getSourcesPanel().isBusHintVisible(n) == (n > active)); // hint where no bus
        editor.reset();                    // destroying it must not touch the dead processor
    }
}

TEST_CASE("Sources panel shows the bus hint and its sliders write the parameters", "[plugin][editor]")
{
    NoWaveAudioProcessor processor;
    nowave::plugintest::setUpStudio(processor);
    REQUIRE(setLayout(processor, 2, 2, { 2, 0, 0 }));

    NoWaveAudioProcessorEditor editor(processor);
    auto& panel = editor.getSourcesPanel();
    panel.refreshBusStatus();
    CHECK_FALSE(panel.isBusHintVisible(1));
    CHECK(panel.isBusHintVisible(2));
    CHECK(panel.isBusHintVisible(3));

    REQUIRE(setLayout(processor, 2, 2, { 2, 2, 0 }));
    panel.refreshBusStatus();
    CHECK_FALSE(panel.isBusHintVisible(2));
    CHECK(panel.isBusHintVisible(3));

    // The gain slider of sidechain 2 is attached to sc2_gain (dB).
    auto* gain = panel.findSlider("sc2_gain");
    REQUIRE(gain != nullptr);
    gain->setValue(-6.0, juce::sendNotificationSync);
    CHECK(processor.getAPVTS().getRawParameterValue("sc2_gain")->load() == Catch::Approx(-6.0f).margin(0.1f));

    // ... and a change of the parameter moves the slider.
    setParameter(processor, "sc2_gain", 3.0f);
    CHECK(gain->getValue() == Catch::Approx(3.0).margin(0.1));

    // All 8 controls of every sidechain exist.
    for (const auto& ids : sidechains)
        for (const char* id : { ids.gain, ids.x, ids.y, ids.z, ids.yaw, ids.pitch })
            CHECK(panel.findSlider(id) != nullptr);
}

TEST_CASE("Open Scene loads a scene file as the room and reports errors in the status line", "[plugin][editor]")
{
    NoWaveAudioProcessor processor;
    nowave::plugintest::setUpStudio(processor);
    const auto before = processor.getRoomMesh();
    REQUIRE(before != nullptr);

    NoWaveAudioProcessorEditor editor(processor);

    SECTION("a valid scene becomes the room")
    {
        const TempFile scene(kSceneJson);
        editor.openSceneFile(scene.file);
        CHECK(editor.getSceneStatus().startsWith("Scene loaded"));
        const auto after = processor.getRoomMesh();
        REQUIRE(after != nullptr);
        CHECK(after != before);

        juce::MemoryBlock state;
        processor.getStateInformation(state);
        const std::string blob(static_cast<const char*>(state.getData()), state.getSize()); // header holds NULs
        CHECK(blob.find("<ROOM type=\"scene\" id=\"P3-12 test room\"") != std::string::npos);
    }

    SECTION("invalid JSON leaves the room and names the problem without a path")
    {
        const TempFile scene("{ this is not json");
        editor.openSceneFile(scene.file);
        CHECK(editor.getSceneStatus().startsWith("Not a valid scene"));
        CHECK_FALSE(editor.getSceneStatus().containsIgnoreCase(scene.file.getParentDirectory().getFullPathName()));
        CHECK(processor.getRoomMesh() == before);
    }

    SECTION("a missing file leaves the room")
    {
        editor.openSceneFile(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("p312-missing.json"));
        CHECK(editor.getSceneStatus().startsWith("The scene file cannot be read"));
        CHECK(processor.getRoomMesh() == before);
    }

    SECTION("a valid file that is not a scene is rejected")
    {
        const TempFile scene(R"({ "format": "something-else", "version": 1 })");
        CHECK(NoWaveAudioProcessorEditor::loadSceneFile(processor, scene.file).failed());
        CHECK(processor.getRoomMesh() == before);
    }
}

// R6-N3: the read is capped at kSceneJsonMaxBytes + 1 whatever getSize() said.
TEST_CASE("Editor: a scene stream is read with a cap, not by its announced size", "[plugin][editor]")
{
    const auto cap = nowave::kSceneJsonMaxBytes;
    std::string content;

    // The stream is larger than the cap (a growing file, a device that reports size 0).
    const std::string tooLarge(cap + 1, ' ');
    juce::MemoryInputStream big(tooLarge.data(), tooLarge.size(), false);
    CHECK_FALSE(NoWaveAudioProcessorEditor::readSceneStream(big, content));
    CHECK(content.size() <= cap + 1); // never reads further than one byte past the cap

    const std::string unbounded(cap * 2, ' ');
    juce::MemoryInputStream endless(unbounded.data(), unbounded.size(), false);
    CHECK_FALSE(NoWaveAudioProcessorEditor::readSceneStream(endless, content));
    CHECK(endless.getPosition() == static_cast<juce::int64>(cap + 1));

    // Exactly the cap and a small stream are delivered whole.
    const std::string exact(cap, 'x');
    juce::MemoryInputStream atCap(exact.data(), exact.size(), false);
    REQUIRE(NoWaveAudioProcessorEditor::readSceneStream(atCap, content));
    CHECK(content == exact);

    const std::string small = R"({ "a": 1 })";
    juce::MemoryInputStream tiny(small.data(), small.size(), false);
    REQUIRE(NoWaveAudioProcessorEditor::readSceneStream(tiny, content));
    CHECK(content == small);
}

// A 4 x 3 x 5 m box, faces inwards.
namespace
{
constexpr const char* kBoxObj = "v -2 0 -2.5\nv 2 0 -2.5\nv 2 0 2.5\nv -2 0 2.5\nv -2 3 -2.5\nv 2 3 -2.5\nv 2 3 2.5\nv -2 3 2.5\nf 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\nf 1 5 6\nf 1 6 2\nf 2 6 7\nf 2 7 3\nf 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n";
}

TEST_CASE("Rooms and scenes load from a folder with umlauts in its name", "[plugin][editor][path]")
{
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile(juce::String(L"Räume_ä_p312"));
    REQUIRE(folder.createDirectory().wasOk());
    struct Cleanup { juce::File f; ~Cleanup() { f.deleteRecursively(); } } cleanup { folder };

    NoWaveAudioProcessor processor;
    nowave::plugintest::setUpStudio(processor);
    NoWaveAudioProcessorEditor editor(processor);

    SECTION("an OBJ room")
    {
        const auto obj = folder.getChildFile("box.obj");
        REQUIRE(obj.replaceWithText(kBoxObj));
        const auto result = NoWaveAudioProcessorEditor::loadRoomFile(obj);
        CAPTURE(result.errorMessage);
        CHECK(result.success);
        CHECK(result.mesh != nullptr);
    }

    SECTION("a scene file")
    {
        const auto json = folder.getChildFile("room.json");
        REQUIRE(json.replaceWithText(kSceneJson));
        editor.openSceneFile(json);
        CHECK(editor.getSceneStatus().startsWith("Scene loaded"));
    }
}

TEST_CASE("Editor hint line: the MTL warning of an OBJ room, without its path, all hints in the tooltip (F13a)",
          "[plugin][editor]")
{
    using namespace std::chrono_literals;
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nowave_p407_hint");
    REQUIRE(folder.createDirectory().wasOk());
    struct Cleanup { juce::File f; ~Cleanup() { f.deleteRecursively(); } } cleanup { folder };
    const auto obj = folder.getChildFile("room.obj");
    REQUIRE(obj.replaceWithText(juce::String("mtllib ../outside.mtl\n") + kBoxObj));
    const auto loaded = NoWaveAudioProcessorEditor::loadRoomFile(obj);
    REQUIRE(loaded.success);
    REQUIRE(loaded.warnings.size() == 1);
    const juce::String warning = juce::String::fromUTF8(loaded.warnings[0].c_str());

    const auto checkHint = [&](NoWaveAudioProcessorEditor& editor)
    {
        INFO("hint line: " << editor.getRoomHint());
        CHECK(editor.isRoomHintVisible());
        CHECK(editor.getRoomHint() == warning);
        CHECK(editor.getRoomHint().startsWith("The material library of the OBJ file is not used"));
        CHECK_FALSE(editor.getRoomHint().containsIgnoreCase(folder.getFullPathName()));
        CHECK_FALSE(editor.getRoomHint().contains("outside.mtl"));
        CHECK(editor.getRoomHintTooltip() == warning);
    };

    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());

    SECTION("a room file the processor has when the editor opens")
    {
        processor.setRoomMesh(loaded.mesh, "file", obj.getFullPathName(), loaded.warnings);
        NoWaveAudioProcessorEditor editor(processor);
        checkHint(editor);
    }
#if NOWAVE_PLUGIN_TEST_CAN_PUMP
    SECTION("a room file the processor gets while the editor is open (the viewport's poller)")
    {
        nowave::plugintest::setUpStudio(processor);
        NoWaveAudioProcessorEditor editor(processor);
        CHECK_FALSE(editor.isRoomHintVisible()); // a preset without hints
        CHECK(editor.getRoomHint().isEmpty());
        processor.setRoomMesh(loaded.mesh, "file", obj.getFullPathName(), loaded.warnings);
        CHECK(nowave::plugintest::pumpMessagesUntil([&editor] { return editor.isRoomHintVisible(); }, 500ms));
        checkHint(editor);
    }
#endif
    SECTION("several hints: the first one and their number, the tooltip lists all")
    {
        std::vector<std::string> warnings { loaded.warnings[0], "A second note." };
        processor.setRoomMesh(loaded.mesh, "file", obj.getFullPathName(), warnings);
        NoWaveAudioProcessorEditor editor(processor);
        CHECK(editor.getRoomHint() == warning + "  (+1 more)");
        CHECK(editor.getRoomHintTooltip() == warning + "\nA second note.");
    }
}

// === P5-08a: layout of the real editor, files, size, look and feel =====================================================

namespace
{

/** Clicks a button the way a user does: the click goes through the message queue (Button::triggerClick is asynchronous). */
void click(juce::Button& button)
{
#if NOWAVE_PLUGIN_TEST_CAN_PUMP
    using namespace std::chrono_literals;
    bool clicked = false;
    const auto previous = button.onClick;
    button.onClick = [&clicked, previous]
    {
        if (previous)
            previous();
        clicked = true;
    };
    button.triggerClick();
    const bool arrived = nowave::plugintest::pumpMessagesUntil([&clicked] { return clicked; }, 2000ms);
    button.onClick = previous;
    REQUIRE(arrived);
#else
    static_cast<void>(button);
    SKIP("no message pump for tests on this system");
#endif
}

/** A processor on the CPU with the studio preset, as a room the editor shows at once. */
void showStudio(NoWaveAudioProcessor& processor)
{
    processor.setDevice(nowave::DeviceId::cpu());
    REQUIRE(processor.loadRoomPreset(nowave::RoomPresetId::Studio).wasOk());
}

juce::StringArray one(const juce::File& file)
{
    return juce::StringArray(file.getFullPathName());
}

/** The editor's children sit on the rectangles of the layout function. */
void checkPlaced(NoWaveAudioProcessorEditor& editor)
{
    const auto& r = editor.getLayoutRects();
    CHECK(r.rail.getBottom() == (editor.isRoomShown() && editor.getWidth() < nowave::layout::kPanelOverlayBelowWidth
                                     ? r.bottomBar.getY()
                                     : editor.getHeight()));

    if (editor.isRoomShown())
    {
        CHECK(editor.getViewport3D().getBounds() == r.viewport);
        CHECK(editor.getBottomBar().getBounds() == r.bottomBar);
        CHECK(editor.getSourcesPanel().isVisible() == !r.sourcesCollapsed);
        if (!r.sourcesCollapsed)
        {
            CHECK(editor.getSourcesPanel().getBounds().getX() == r.sources.getX());
            CHECK(editor.getSourcesPanel().getWidth() == nowave::layout::kSourcesWidth);
        }
        CHECK(editor.getSourcesToggle().isVisible() == !r.sourcesRail.isEmpty());
        if (!r.sourcesRail.isEmpty())
        {
            CHECK(r.sourcesRail.contains(editor.getSourcesToggle().getBounds()));
            CHECK(editor.getSourcesToggle().getHeight() >= nowave::layout::kMinControlHeight);
        }
        CHECK(r.viewport.getWidth() >= nowave::layout::kMinViewportWidth);
        CHECK(r.viewport.getHeight() >= nowave::layout::kMinViewportHeight);
        CHECK_FALSE(editor.getStartScreen().isVisible());
    }
    else
    {
        CHECK(editor.getStartScreen().isVisible());
        CHECK(editor.getStartScreen().getBounds() == r.content);
        CHECK_FALSE(editor.getViewport3D().isVisible());
        CHECK_FALSE(editor.getSourcesPanel().isVisible());
    }
    CHECK(editor.getSidePanels().getBounds().getX() == 0);
    CHECK(editor.getSidePanels().getY() == nowave::layout::kTopBarHeight);
    CHECK(editor.getOpenButton().getHeight() >= nowave::layout::kMinControlHeight);
    CHECK(editor.getLocalBounds().contains(editor.getOpenButton().getBounds()));
    CHECK(r.topBar.contains(editor.getOpenButton().getBounds()));
}
} // namespace

TEST_CASE("Editor places its children on the layout rectangles at 880 x 560 to 3840 x 2160", "[plugin][editor][layout]")
{
    for (const bool room : { false, true })
    {
        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        if (room)
            showStudio(processor);
        NoWaveAudioProcessorEditor editor(processor);
        REQUIRE(editor.isRoomShown() == room);

        for (const auto size : std::array<std::array<int, 2>, 5> { { { 880, 560 }, { 1000, 700 }, { 1280, 800 }, { 1920, 1200 }, { 3840, 2160 } } })
            for (const bool panel : { false, true })
            {
                editor.setSize(size[0], size[1]);
                if (panel)
                    editor.getSidePanels().openPanel("generator");
                else
                    editor.getSidePanels().closePanel();
                INFO(size[0] << " x " << size[1] << (panel ? " with panel" : "") << (room ? ", room" : ", start screen"));
                checkPlaced(editor);
                if (panel)
                {
                    CHECK(editor.getSidePanels().getWidth() == nowave::layout::kRailWidth + nowave::layout::kPanelWidth);
                    if (room)
                        CHECK(editor.getViewport3D().getX() == nowave::layout::kRailWidth + nowave::layout::kPanelWidth);
                }
                else
                {
                    CHECK(editor.getSidePanels().getWidth() == nowave::layout::kRailWidth);
                }
            }
    }
}

TEST_CASE("Editor: the sources toggle and an open side panel make room for each other", "[plugin][editor][layout]")
{
    NoWaveAudioProcessor processor;
    showStudio(processor);
    NoWaveAudioProcessorEditor editor(processor);
    editor.setSize(880, 560);
    REQUIRE(editor.isRoomShown());
    auto& sidePanels = editor.getSidePanels();
    auto& toggle = editor.getSourcesToggle();
    REQUIRE(editor.getLayoutRects().sourcesCollapsed);
    CHECK(toggle.isVisible());
    CHECK_FALSE(editor.getSourcesPanel().isVisible());

    SECTION("the toggle shows the sources panel beside the 3D view and hides it again")
    {
        click(toggle);
        CHECK_FALSE(editor.getLayoutRects().sourcesCollapsed);
        CHECK(editor.getSourcesPanel().isVisible());
        CHECK(editor.getSourcesPanel().getWidth() == nowave::layout::kSourcesWidth);
        CHECK(toggle.getToggleState());
        CHECK(editor.getViewport3D().getWidth() >= nowave::layout::kMinViewportWidth);
        checkPlaced(editor);
        click(toggle);
        CHECK(editor.getLayoutRects().sourcesCollapsed);
        CHECK_FALSE(editor.getSourcesPanel().isVisible());
        CHECK_FALSE(toggle.getToggleState());
    }

    SECTION("asking for the sources while a side panel is open closes the side panel")
    {
        sidePanels.openPanel("materials");
        REQUIRE(sidePanels.isPanelOpen());
        click(toggle);
        CHECK_FALSE(sidePanels.isPanelOpen());
        CHECK(editor.getSourcesPanel().isVisible());
        checkPlaced(editor);
    }

    SECTION("opening a side panel while the sources are shown folds the sources")
    {
        click(toggle);
        REQUIRE(editor.getSourcesPanel().isVisible());
        sidePanels.openPanel("generator");
        CHECK(sidePanels.isPanelOpen());
        CHECK_FALSE(editor.getSourcesPanel().isVisible());
        CHECK(editor.getLayoutRects().sourcesCollapsed);
        CHECK(editor.getViewport3D().getWidth() >= nowave::layout::kMinViewportWidth);
        sidePanels.closePanel();
        CHECK_FALSE(editor.getSourcesPanel().isVisible()); // the request was dropped, not postponed
        checkPlaced(editor);
    }

    SECTION("a wide editor shows the sources panel by itself, without an icon column")
    {
        editor.setSize(1280, 800);
        CHECK(editor.getSourcesPanel().isVisible());
        CHECK_FALSE(toggle.isVisible());
        sidePanels.openPanel("generator");
        CHECK(editor.getSourcesPanel().isVisible());
        checkPlaced(editor);
        editor.setSize(1000, 700); // 1000 - 60 - 340 - 300 = 300 < 320: folds, the icon column appears
        CHECK_FALSE(editor.getSourcesPanel().isVisible());
        CHECK(toggle.isVisible());
        click(toggle); // the sources asked for last: the side panel closes
        CHECK_FALSE(sidePanels.isPanelOpen());
        CHECK(editor.getSourcesPanel().isVisible());
        checkPlaced(editor);
    }
}

TEST_CASE("Start screen: file filter, supported kinds, presets as cards, controls of at least 24 px", "[plugin][editor]")
{
    using nowave::StartScreenComponent;
    CHECK(std::string(StartScreenComponent::fileFilter()) == "*.obj;*.fbx;*.json");
    CHECK(StartScreenComponent::unsupportedFileMessage() == "Unsupported file format. Please drop a .obj, .fbx or .json file.");
    for (const char* name : { "room.obj", "ROOM.OBJ", "a.b.fbx", "scene.json", "Scene.JSON", "dir/with space/x.Fbx" })
        CHECK(StartScreenComponent::isSupportedFile(name));
    for (const char* name : { "room.obj.txt", "scene.jsonx", "room.mtl", "room", "", "json", ".gltf" })
        CHECK_FALSE(StartScreenComponent::isSupportedFile(name));
    CHECK(StartScreenComponent::isSceneFile("x.json"));
    CHECK_FALSE(StartScreenComponent::isSceneFile("x.obj"));

    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    NoWaveAudioProcessorEditor editor(processor);
    auto& start = editor.getStartScreen();
    REQUIRE(start.isVisible());
    CHECK(start.getNumPresetCards() == static_cast<int>(nowave::RoomPresets::getAll().size()));

    for (const auto size : std::array<std::array<int, 2>, 4> { { { 880, 560 }, { 1280, 800 }, { 1920, 1200 }, { 3840, 2160 } } })
        for (const bool panel : { false, true })
        {
            editor.setSize(size[0], size[1]);
            if (panel)
                editor.getSidePanels().openPanel("generator");
            else
                editor.getSidePanels().closePanel();
            INFO(size[0] << " x " << size[1] << (panel ? " with panel" : ""));
            const auto area = start.getLocalBounds();
            std::vector<juce::Rectangle<int>> boxes { start.getBrowseButton().getBounds() };
            for (int i = 0; i < start.getNumPresetCards(); ++i)
                boxes.push_back(start.getPresetCard(i).getBounds());
            for (std::size_t i = 0; i < boxes.size(); ++i)
            {
                CHECK(area.contains(boxes[i]));
                CHECK(boxes[i].getHeight() >= nowave::layout::kMinControlHeight);
                CHECK(boxes[i].getWidth() >= nowave::layout::kMinControlHeight);
                for (std::size_t j = i + 1; j < boxes.size(); ++j)
                    CHECK_FALSE(boxes[i].intersects(boxes[j]));
            }
            CHECK(start.getPresetCard(start.getNumPresetCards() - 1).getBottom() <= area.getHeight());
        }

    SECTION("a preset card loads its preset and shows the room")
    {
        editor.setSize(1280, 800);
        click(start.getPresetCard(2));
        CHECK(editor.isRoomShown());
        CHECK(processor.getRoomView().scene != nullptr);
        CHECK(editor.getSceneStatus().isEmpty());
    }

    SECTION("a card names the preset and keeps its description for the tooltip")
    {
        const auto& info = nowave::RoomPresets::getAll()[1];
        auto& card = start.getPresetCard(1);
        CHECK(card.getName() == juce::String(info.displayName));
        CHECK(dynamic_cast<juce::SettableTooltipClient&>(card).getTooltip() == juce::String(info.description));
    }
}

TEST_CASE("Files dropped on the editor: .json scenes, rooms, and the messages for the rest", "[plugin][editor][drop]")
{
    NoWaveAudioProcessor processor;
    showStudio(processor);
    const auto before = processor.getRoomMesh();
    REQUIRE(before != nullptr);
    NoWaveAudioProcessorEditor editor(processor);
    editor.setSize(1280, 800);
    const auto drop = [&editor](const juce::StringArray& files) { editor.filesDropped(files, 10, 10); };

    SECTION("every drag is accepted, so that a foreign file gets its message")
    {
        CHECK(editor.isInterestedInFileDrag(juce::StringArray("a.json")));
        CHECK(editor.isInterestedInFileDrag(juce::StringArray("a.png")));
        CHECK_FALSE(editor.isInterestedInFileDrag(juce::StringArray()));
    }

    SECTION("a valid scene")
    {
        const TempFile scene(kSceneJson);
        drop(one(scene.file));
        CHECK(editor.getSceneStatus().startsWith("Scene loaded"));
        CHECK(processor.getRoomMesh() != before);
        CHECK(processor.getRoomView().scene != nullptr);
        CHECK(processor.getRoomView().scene->name == "P3-12 test room");
    }

    SECTION("a broken scene keeps the room and names the problem without a path")
    {
        const TempFile scene("{ this is not json");
        drop(one(scene.file));
        CHECK(editor.getSceneStatus().startsWith("Not a valid scene"));
        CHECK_FALSE(editor.getSceneStatus().containsIgnoreCase(scene.file.getParentDirectory().getFullPathName()));
        CHECK(processor.getRoomMesh() == before);
    }

    SECTION("a scene over 4 MiB is refused before it is read")
    {
        const TempFile scene(juce::String::repeatedString(" ", static_cast<int>(nowave::kSceneJsonMaxBytes) + 1));
        REQUIRE(scene.file.getSize() > static_cast<juce::int64>(nowave::kSceneJsonMaxBytes));
        drop(one(scene.file));
        CHECK(editor.getSceneStatus().startsWith("The scene file cannot be read"));
        CHECK(editor.getSceneStatus().contains("4 MiB"));
        CHECK_FALSE(editor.getSceneStatus().containsIgnoreCase(scene.file.getParentDirectory().getFullPathName()));
        CHECK(processor.getRoomMesh() == before);
    }

    SECTION("exactly 4 MiB is read (and then fails as a scene, not as too large)")
    {
        const TempFile scene(juce::String::repeatedString(" ", static_cast<int>(nowave::kSceneJsonMaxBytes)));
        drop(one(scene.file));
        CHECK(editor.getSceneStatus().startsWith("Not a valid scene"));
    }

    SECTION("another kind of file: the message of the start screen, the room stays")
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nowave_p508_drop");
        REQUIRE(folder.createDirectory().wasOk());
        struct Cleanup { juce::File f; ~Cleanup() { f.deleteRecursively(); } } cleanup { folder };
        const auto text = folder.getChildFile("room.txt");
        REQUIRE(text.replaceWithText("not a room"));
        drop(one(text));
        CHECK(editor.getSceneStatus() == nowave::StartScreenComponent::unsupportedFileMessage());
        CHECK_FALSE(editor.getSceneStatus().containsIgnoreCase(folder.getFullPathName()));
        CHECK(processor.getRoomMesh() == before);

        // A folder named like a scene is no file either.
        const auto fakeDir = folder.getChildFile("looks-like.json");
        REQUIRE(fakeDir.createDirectory().wasOk());
        drop(one(fakeDir));
        CHECK(editor.getSceneStatus().startsWith("The scene file cannot be read"));
        CHECK(processor.getRoomMesh() == before);

        // The first supported file of several wins.
        const auto scene = folder.getChildFile("room.json");
        REQUIRE(scene.replaceWithText(kSceneJson));
        drop(juce::StringArray(text.getFullPathName(), scene.getFullPathName()));
        CHECK(editor.getSceneStatus().startsWith("Scene loaded"));
        CHECK(processor.getRoomMesh() != before);
    }

    SECTION("an OBJ room")
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nowave_p508_obj");
        REQUIRE(folder.createDirectory().wasOk());
        struct Cleanup { juce::File f; ~Cleanup() { f.deleteRecursively(); } } cleanup { folder };
        const auto obj = folder.getChildFile("box.obj");
        REQUIRE(obj.replaceWithText(kBoxObj));
        drop(one(obj));
        CHECK(editor.getSceneStatus().startsWith("Room loaded"));
        CHECK(processor.getRoomMesh() != before);
        CHECK(processor.getRoomView().scene == nullptr); // a room file has no scene document
        CHECK(editor.isRoomShown());

        const auto broken = folder.getChildFile("broken.obj");
        REQUIRE(broken.replaceWithText("this is not an obj file\n"));
        const auto afterObj = processor.getRoomMesh();
        drop(one(broken));
        CHECK(editor.getSceneStatus().startsWith("Failed to load room"));
        CHECK_FALSE(editor.getSceneStatus().containsIgnoreCase(folder.getFullPathName()));
        CHECK(processor.getRoomMesh() == afterObj);
    }

    SECTION("dropped on the start screen: the same")
    {
        NoWaveAudioProcessor empty;
        empty.setDevice(nowave::DeviceId::cpu());
        NoWaveAudioProcessorEditor start(empty);
        start.setSize(1280, 800);
        REQUIRE_FALSE(start.isRoomShown());
        CHECK(start.getStartScreen().isInterestedInFileDrag(juce::StringArray("x.png")));

        const TempFile scene(kSceneJson);
        start.getStartScreen().filesDropped(one(scene.file), 5, 5);
        CHECK(start.isRoomShown());
        CHECK(start.getSceneStatus().startsWith("Scene loaded"));
        CHECK(empty.getRoomView().scene != nullptr);
    }

    SECTION("an unsupported file dropped on the start screen shows the message there too")
    {
        NoWaveAudioProcessor empty;
        empty.setDevice(nowave::DeviceId::cpu());
        NoWaveAudioProcessorEditor start(empty);
        start.getStartScreen().filesDropped(juce::StringArray("C:/somewhere/readme.md"), 5, 5);
        CHECK_FALSE(start.isRoomShown());
        CHECK(start.getStartScreen().getStatusMessage() == nowave::StartScreenComponent::unsupportedFileMessage());
        CHECK(start.getSceneStatus() == nowave::StartScreenComponent::unsupportedFileMessage());
    }
}

TEST_CASE("Editor size: stored in the state, restored, clamped, default 1280 x 800", "[plugin][editor][state]")
{
    using namespace nowave::layout;
    juce::MemoryBlock state;

    {
        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        NoWaveAudioProcessorEditor editor(processor);
        CHECK(editor.getWidth() == kDefaultEditorWidth);
        CHECK(editor.getHeight() == kDefaultEditorHeight);
        CHECK_FALSE(processor.getEditorSize().has_value()); // opening writes nothing, only a resize does
        CHECK(editor.getConstrainer() != nullptr);

        editor.setSize(1100, 700);
        REQUIRE(processor.getEditorSize().has_value());
        CHECK(*processor.getEditorSize() == std::pair<int, int>(1100, 700));
        processor.getStateInformation(state);
    }

    SECTION("the next editor of the same processor opens at that size")
    {
        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        NoWaveAudioProcessorEditor editor(processor);
        CHECK(editor.getWidth() == 1100);
        CHECK(editor.getHeight() == 700);
    }

    SECTION("resizing the window is not a new state: the bytes after a load stay the same")
    {
        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        juce::MemoryBlock again;
        processor.getStateInformation(again);
        CHECK(again == state);
        NoWaveAudioProcessorEditor editor(processor);
        juce::MemoryBlock withEditor;
        processor.getStateInformation(withEditor);
        CHECK(withEditor == state); // opening the editor at the stored size writes the same size
    }

    SECTION("stored sizes outside the limits give the nearest limit")
    {
        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        processor.setEditorSize(100000, 100);
        NoWaveAudioProcessorEditor editor(processor);
        CHECK(editor.getWidth() == kMaxEditorWidth);
        CHECK(editor.getHeight() == kMinEditorHeight);
    }

    SECTION("the corner resizer cannot go below or above the limits")
    {
        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        NoWaveAudioProcessorEditor editor(processor);
        auto* constrainer = editor.getConstrainer();
        REQUIRE(constrainer != nullptr);
        CHECK(constrainer->getMinimumWidth() == kMinEditorWidth);
        CHECK(constrainer->getMinimumHeight() == kMinEditorHeight);
        CHECK(constrainer->getMaximumWidth() == kMaxEditorWidth);
        CHECK(constrainer->getMaximumHeight() == kMaxEditorHeight);
    }
}

TEST_CASE("Editor uses the No Cheats look and feel on itself and its children and lets go of it", "[plugin][editor][lookandfeel]")
{
    NoWaveAudioProcessor processor;
    showStudio(processor);
    {
        NoWaveAudioProcessorEditor editor(processor);
        CHECK(dynamic_cast<nowave::NoCheatsLookAndFeel*>(&editor.getLookAndFeel()) != nullptr);
        CHECK(dynamic_cast<nowave::NoCheatsLookAndFeel*>(&editor.getOpenButton().getLookAndFeel()) != nullptr);
        CHECK(dynamic_cast<nowave::NoCheatsLookAndFeel*>(&editor.getSourcesPanel().getLookAndFeel()) != nullptr);
        CHECK(dynamic_cast<nowave::NoCheatsLookAndFeel*>(&editor.getBottomBar().getLookAndFeel()) != nullptr);
        CHECK(dynamic_cast<nowave::NoCheatsLookAndFeel*>(&editor.getSidePanels().getLookAndFeel()) != nullptr);

        // A second editor shares it; closing one does not take it from the other.
        {
            NoWaveAudioProcessor other;
            other.setDevice(nowave::DeviceId::cpu());
            NoWaveAudioProcessorEditor second(other);
            CHECK(&second.getLookAndFeel() == &editor.getLookAndFeel());
        }
        CHECK(dynamic_cast<nowave::NoCheatsLookAndFeel*>(&editor.getLookAndFeel()) != nullptr);
        editor.setSize(1500, 900); // painting a snapshot goes through the look and feel
        CHECK(editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.0f).isValid());
    }
    // The default look and feel of JUCE is back for everything else.
    CHECK(dynamic_cast<nowave::NoCheatsLookAndFeel*>(&juce::LookAndFeel::getDefaultLookAndFeel()) == nullptr);
}

TEST_CASE("Editor seam for the standalone: an external panel joins the dock", "[plugin][editor]")
{
    NoWaveAudioProcessor processor;
    showStudio(processor);
    NoWaveAudioProcessorEditor editor(processor);
    editor.setSize(1280, 800);
    REQUIRE(editor.getSidePanels().getNumPanels() == 2);
    CHECK(editor.getSidePanels().getPanelId(0) == "generator");
    CHECK(editor.getSidePanels().getPanelId(1) == "materials");

    auto panel = std::make_unique<juce::Component>();
    auto* panelPointer = panel.get();
    CHECK(editor.addExternalPanel("routing", "Routing", juce::Path(), std::move(panel)));
    CHECK(editor.getSidePanels().getNumPanels() == 3);
    CHECK(editor.getSidePanels().getPanel("routing") == panelPointer);
    CHECK_FALSE(editor.addExternalPanel("routing", "Again", juce::Path(), std::make_unique<juce::Component>()));
    CHECK_FALSE(editor.addExternalPanel("", "No id", juce::Path(), std::make_unique<juce::Component>()));
    CHECK_FALSE(editor.addExternalPanel("x", "No component", juce::Path(), nullptr));

    editor.getSidePanels().openPanel("routing");
    CHECK(panelPointer->isVisible());
    CHECK(panelPointer->getWidth() == nowave::layout::kPanelWidth - 1); // the border line
    checkPlaced(editor);
}

// R6-M1: an open room (a gap, a flipped face) gets no statistical late decay; the user is told in the
// hint line, once the engine has traced the room.
TEST_CASE("Editor: a room that is not closed shows a hint about the shorter reverberation", "[plugin][editor]")
{
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nowave-r6-m1");
    REQUIRE(folder.createDirectory().wasOk());
    struct Cleanup { juce::File f; ~Cleanup() { f.deleteRecursively(); } } cleanup { folder };

    const auto load = [&](const juce::String& name, const juce::String& text) {
        const auto obj = folder.getChildFile(name);
        REQUIRE(obj.replaceWithText(text));
        const auto result = NoWaveAudioProcessorEditor::loadRoomFile(obj);
        REQUIRE(result.success);
        return result.mesh;
    };
    const juce::String box = kBoxObj;
    // The last face (f 4 5 1) is missing: the ceiling-less corner leaves a hole.
    const juce::String open = box.replace("f 4 5 1\n", "");
    REQUIRE(open != box);

    NoWaveAudioProcessor processor;
    nowave::plugintest::setUpStudio(processor);
    nowave::plugintest::prepare(processor);
    NoWaveAudioProcessorEditor editor(processor);
    REQUIRE(nowave::plugintest::waitForResult(processor) == nowave::SimulationStatus::Ready);
    editor.refreshRoomHints();
    CHECK_FALSE(editor.isRoomHintVisible()); // a preset is closed

    const auto settle = [&] {
        REQUIRE(nowave::plugintest::waitForResult(processor) == nowave::SimulationStatus::Ready);
        editor.refreshRoomHints();
    };
    // Swaps the room and waits until the engine has traced it.
    const auto swapRoom = [&](const juce::String& name, const juce::String& text) {
        const auto before = processor.getEngineStatus().traces;
        processor.setRoomMesh(load(name, text), "file", name);
        for (int i = 0; i < 12000 && processor.getEngineStatus().traces == before; ++i)
            juce::Thread::sleep(5);
        REQUIRE(processor.getEngineStatus().traces > before);
    };

    swapRoom("closed.obj", box);
    settle();
    CHECK_FALSE(processor.getEngineStatus().roomOpen);
    CHECK_FALSE(editor.isRoomHintVisible());

    processor.setRoomMesh(load("open.obj", open), "file", "open.obj");
    // A room the engine has not traced yet makes no claim (the status of the old room is reset).
    CHECK_FALSE(processor.getEngineStatus().roomOpen);
    for (int i = 0; i < 12000 && !processor.getEngineStatus().roomOpen; ++i)
        juce::Thread::sleep(5);
    REQUIRE(processor.getEngineStatus().roomOpen); // set by the trace of the open room
    settle();
    CHECK(processor.getEngineStatus().roomOpen);
    CHECK(editor.isRoomHintVisible());
    CHECK(editor.getRoomHint().contains("not a closed"));
    CHECK(editor.getRoomHint().contains("shorter"));
    CHECK_FALSE(editor.getRoomHintTooltip().containsIgnoreCase(folder.getFullPathName()));

    // Back to a closed room: the hint goes (the open room's statement is reset by the new room).
    swapRoom("closed2.obj", box);
    settle();
    CHECK_FALSE(processor.getEngineStatus().roomOpen);
    CHECK_FALSE(editor.isRoomHintVisible());
}
