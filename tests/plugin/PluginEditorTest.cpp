// Functional editor (phase-3 P3-12, label editor): the sources panel with the sidechain parameters,
// the emitter snapshot the viewport draws, and "Open Scene...". The editor is created without a
// window, so the OpenGL context of the viewport never starts; the drawing itself is not tested here.

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "MessagePump.h"
#include "PluginTestSupport.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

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
