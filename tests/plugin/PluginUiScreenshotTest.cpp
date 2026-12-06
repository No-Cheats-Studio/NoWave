// UI screenshot harness of the editor (phase-5 plan 3.4, P5-01, P5-14). The hidden test [.ui-screenshot]
// renders the fixed UI set u01-u07 of the whole editor: start screen, the studio at three sizes
// and at display scale 2, the hint line and a room file, and since P5-14 the after-only set n01-n06
// (Generator open, Materials open, the furniture picker, Materials at 880 x 560 with a problem scrolled
// into view, the level legend over the GL scene, the "Position" rows open). Same method as the viewport harness of
// phase 4 (PluginScreenshotTest.cpp, concept K1): the real editor in a window far outside the
// screen (it has a peer, so JUCE attaches the OpenGL context), the 3D scene captured by
// Viewport3DComponent::requestCapture(), the rest of the editor from createComponentSnapshot(),
// the viewport's own children drawn over the scene.
//
// u01-u07 use only the editor and processor interface of 0cbbabf (0.9.4), so the same file made the
// "before" set (P5-01, overlaid on an isolated 0cbbabf tree) and makes the "after" set; the n-shots
// need the phase-5 panels and exist only after. Output: PNGs and index-ui.md in
// plugintest::snapshotDirectory() ($NOWAVE_SCREENSHOT_DIR). The material list reads a temporary user
// folder (NOWAVE_USER_DATA_DIR), never the real one. Run only on purpose, with the GPU rule of the plan (command 8.5):
//   nowave_tests_plugin "[.ui-screenshot]" --reporter compact
// Without an OpenGL frame within 5 s the test skips after u01 (abort criterion of P5-01). If only
// the capture at display scale 2 fails, u05 is written without the 3D part and the index says so
// (plan assumption 2).

#include "MessagePump.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "ui/FurniturePicker.h"
#include "ui/LevelLegendComponent.h"
#include "ui/MaterialEditorPanel.h"
#include "ui/Palette.h"
#include "ui/SidePanelHost.h"
#include "ui/ViewportToolbar.h"
#include "viewport/Camera.h"

#include <nowave/material/MaterialLibrary.h>
#include <nowave/scene/RoomPresets.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace
{
using namespace std::chrono_literals;

/** A 7 x 3 x 5 m room with a pillar, faces inwards, two material groups (fixture of P4-01). */
constexpr const char* kFixtureObj =
    "o fixture_room\n"
    "v -3.5 0 -2.5\nv 3.5 0 -2.5\nv 3.5 0 2.5\nv -3.5 0 2.5\n"
    "v -3.5 3 -2.5\nv 3.5 3 -2.5\nv 3.5 3 2.5\nv -3.5 3 2.5\n"
    "v 0.6 0 -0.4\nv 1.4 0 -0.4\nv 1.4 0 0.4\nv 0.6 0 0.4\n"
    "v 0.6 3 -0.4\nv 1.4 3 -0.4\nv 1.4 3 0.4\nv 0.6 3 0.4\n"
    "usemtl floor_concrete\n"
    "f 1 2 3\nf 1 3 4\n"
    "usemtl walls_plaster\n"
    "f 5 7 6\nf 5 8 7\nf 1 5 6\nf 1 6 2\nf 2 6 7\nf 2 7 3\nf 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n"
    "f 9 14 13\nf 9 10 14\nf 10 15 14\nf 10 11 15\nf 11 16 15\nf 11 12 16\nf 12 13 16\nf 12 9 13\n";

/** Sets NOWAVE_USER_DATA_DIR for the scope and clears it afterwards (the panels never read the real folder). */
struct ScopedUserDataDir
{
    explicit ScopedUserDataDir(const juce::String& value)
    {
#if JUCE_WINDOWS
        _putenv_s(nowave::kUserDataDirEnvironmentVariable, value.toRawUTF8());
#else
        setenv(nowave::kUserDataDirEnvironmentVariable, value.toRawUTF8(), 1);
#endif
    }
    ~ScopedUserDataDir()
    {
#if JUCE_WINDOWS
        _putenv_s(nowave::kUserDataDirEnvironmentVariable, "");
#else
        unsetenv(nowave::kUserDataDirEnvironmentVariable);
#endif
    }
};

enum class Expect
{
    StartScreen, // no room: the start screen, no 3D view
    Room,        // a room without hints
    RoomHint     // a room with a visible hint line
};

/** What is drawn over the editor image after the 3D capture is in. */
enum class Compose
{
    None,
    Picker,    // the furniture picker (a desktop window of its own) pasted below its "Add..." button
    LegendZoom // only the level legend and its surroundings, magnified
};

struct UiShot
{
    using Setup = std::function<void(NoWaveAudioProcessor&)>;
    using Arrange = std::function<void(NoWaveAudioProcessorEditor&)>;

    // A constructor with defaults, so that the sets list only what differs (no missing-field warnings).
    UiShot(juce::String shotName, juce::String text, int editorWidth, int editorHeight, float displayScale, Setup room,
           Expect what = Expect::Room, Arrange prepare = nullptr, Compose over = Compose::None)
        : name(std::move(shotName)), description(std::move(text)), width(editorWidth), height(editorHeight), scale(displayScale),
          setUp(std::move(room)), expect(what), arrange(std::move(prepare)), compose(over)
    {
    }

    juce::String name;        // file name without ".png"
    juce::String description; // index text
    int width;                // editor size in logical pixels
    int height;
    float scale;              // display scale of the snapshot
    Setup setUp;              // room; nullptr = none
    Expect expect;
    Arrange arrange;          // before the capture (panels, rows); nullptr = none
    Compose compose;
};

juce::Component* findDeepById(juce::Component& root, const juce::String& id)
{
    for (auto* child : root.getChildren())
    {
        if (child->getComponentID() == id)
            return child;
        if (auto* found = findDeepById(*child, id))
            return found;
    }
    return nullptr;
}

/** The first toggle in `root` whose accessible title ends with " position" (the bar's "Position" switches). */
juce::ToggleButton* findPositionToggle(juce::Component& root)
{
    for (auto* child : root.getChildren())
    {
        if (auto* toggle = dynamic_cast<juce::ToggleButton*>(child); toggle != nullptr && toggle->getTitle().endsWith(" position"))
            return toggle;
        if (auto* found = findPositionToggle(*child))
            return found;
    }
    return nullptr;
}

nowave::LevelLegendComponent* findLegend(juce::Component& root)
{
    for (auto* child : root.getChildren())
    {
        if (auto* legend = dynamic_cast<nowave::LevelLegendComponent*>(child))
            return legend;
        if (auto* found = findLegend(*child))
            return found;
    }
    return nullptr;
}

/** Loads the fixture OBJ (optionally with a refused material library) as a room file. */
std::function<void(NoWaveAudioProcessor&)> fileRoom(const juce::File& folder, bool refusedMtl)
{
    return [folder, refusedMtl](NoWaveAudioProcessor& processor)
    {
        const auto obj = folder.getChildFile(refusedMtl ? "room_mtl.obj" : "room.obj");
        REQUIRE(obj.replaceWithText(juce::String(refusedMtl ? "mtllib ../outside.mtl\n" : "") + kFixtureObj));
        const auto loaded = NoWaveAudioProcessorEditor::loadRoomFile(obj);
        INFO(loaded.errorMessage);
        REQUIRE(loaded.success);
        REQUIRE(loaded.warnings.size() == (refusedMtl ? 1u : 0u));
        processor.setRoomMesh(loaded.mesh, "file", obj.getFullPathName(), loaded.warnings);
    };
}

std::vector<UiShot> uiSet(const juce::File& fixtureFolder)
{
    const auto studio = [](NoWaveAudioProcessor& processor)
    { REQUIRE(processor.loadRoomPreset(nowave::RoomPresetId::Studio).wasOk()); };

    std::vector<UiShot> shots;
    shots.push_back({ "u01-start-screen", "Start screen (no room)", 1280, 800, 1.0f, nullptr, Expect::StartScreen });
    shots.push_back({ "u02-studio-880x560", "Studio preset at the minimum size", 880, 560, 1.0f, studio, Expect::Room });
    shots.push_back({ "u03-studio-1280x800", "Studio preset", 1280, 800, 1.0f, studio, Expect::Room });
    shots.push_back({ "u04-studio-1920x1200", "Studio preset, large editor", 1920, 1200, 1.0f, studio, Expect::Room });
    shots.push_back({ "u05-studio-1280x800-scale2", "Studio preset at display scale 2", 1280, 800, 2.0f, studio,
                      Expect::Room });
    shots.push_back({ "u06-hint-obj-mtl", "Hint line: OBJ room whose material library was refused", 1280, 800, 1.0f,
                      fileRoom(fixtureFolder, true), Expect::RoomHint });
    shots.push_back({ "u07-file-room", "Room file (OBJ): furniture toolbar locked", 1280, 800, 1.0f,
                      fileRoom(fixtureFolder, false), Expect::Room });

    // After only (P5-14): the phase-5 panels. The side panel pushes the 3D view aside; it never overlays it.
    const auto open = [](const char* panel)
    { return [panel](NoWaveAudioProcessorEditor& editor) { editor.getSidePanels().openPanel(panel); }; };
    shots.push_back({ "n01-generator-open-1280x800", "Generator panel open (room, shares, furniture)", 1280, 800, 1.0f, studio,
                      Expect::Room, open("generator") });
    shots.push_back({ "n02-materials-open-1280x800", "Materials panel open (catalogue, built-in material selected: read-only)",
                      1280, 800, 1.0f, studio, Expect::Room, open("materials") });
    shots.push_back({ "n03-furniture-picker-1280x800",
                      "Furniture picker after Add... (COMPOSITE: the picker is a desktop window of its own, "
                      "pasted below the button; the arrow of the original window points where JUCE placed it)",
                      1280, 800, 1.0f, studio, Expect::Room, nullptr, Compose::Picker });
    shots.push_back({ "n04-materials-problem-880x560",
                      "Materials panel at the minimum size: a duplicate with a bad ID, the ID field scrolled into view",
                      880, 560, 1.0f, studio, Expect::Room,
                      [](NoWaveAudioProcessorEditor& editor)
                      {
                          editor.getSidePanels().openPanel("materials");
                          auto* panel = dynamic_cast<nowave::MaterialEditorPanel*>(editor.getSidePanels().getPanel("materials"));
                          REQUIRE(panel != nullptr);
                          REQUIRE(panel->duplicateMaterial().wasOk());
                          auto* viewport = dynamic_cast<juce::Viewport*>(findDeepById(*panel, "scroll"));
                          auto* idField = dynamic_cast<juce::TextEditor*>(findDeepById(*panel, "id"));
                          REQUIRE(viewport != nullptr);
                          REQUIRE(idField != nullptr);
                          viewport->setViewPosition(0, viewport->getViewedComponent()->getHeight()); // away from the field
                          idField->setText("Bad Id", false);
                          REQUIRE(static_cast<bool>(idField->onTextChange));
                          idField->onTextChange(); // the problem arrives: the field scrolls into view
                          REQUIRE(panel->isStatusError());
                      } });
    shots.push_back({ "n05-legend-gl-zoom",
                      "Level legend over the GL scene of the studio (crop of the editor, magnified 3x)", 1280, 800, 1.0f, studio,
                      Expect::Room, nullptr, Compose::LegendZoom });
    shots.push_back({ "n06-position-open-1280x800", "Source \"Position\" rows open: the bar grows, the 3D view gives way", 1280, 800,
                      1.0f, studio, Expect::Room,
                      [](NoWaveAudioProcessorEditor& editor)
                      {
                          auto* toggle = findPositionToggle(editor.getBottomBar());
                          REQUIRE(toggle != nullptr);
                          toggle->setToggleState(true, juce::dontSendNotification); // a click: the state, then the action
                          REQUIRE(static_cast<bool>(toggle->onClick));
                          toggle->onClick();
                      } });
    return shots;
}

#if NOWAVE_PLUGIN_TEST_CAN_PUMP // pumpMessagesUntil exists only where the test can pump (not macOS)
/** Waits for one capture; nullopt if none arrived within the timeout. */
std::optional<juce::Image> capture(nowave::Viewport3DComponent& viewport, int width, int height,
                                   std::chrono::milliseconds timeout)
{
    auto result = std::make_shared<std::optional<juce::Image>>();
    viewport.requestCapture(width, height, [result](juce::Image image) { *result = std::move(image); });
    if (!nowave::plugintest::pumpMessagesUntil([result] { return result->has_value(); }, timeout))
        return std::nullopt;
    return *result;
}
#endif

int scaled(int value, float scale)
{
    return static_cast<int>(std::lround(static_cast<float>(value) * scale));
}
} // namespace

TEST_CASE("UI screenshots of the editor (start screen, sizes, display scale, hint line, room file, panels, picker, legend)",
          "[.ui-screenshot]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    const auto outDir = nowave::plugintest::snapshotDirectory();
    REQUIRE(outDir.isDirectory());

    const auto fixtureFolder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nowave_p501_fixture");
    REQUIRE(fixtureFolder.createDirectory().wasOk());
    struct Cleanup { juce::File folder; ~Cleanup() { folder.deleteRecursively(); } } cleanup { fixtureFolder };
    // The editor's catalogue reads <NOWAVE_USER_DATA_DIR>/materials: an empty temporary folder, never the user's own.
    const auto dataFolder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nowave_p514_userdata");
    dataFolder.deleteRecursively();
    REQUIRE(dataFolder.createDirectory().wasOk());
    struct DataCleanup { juce::File folder; ~DataCleanup() { folder.deleteRecursively(); } } dataCleanup { dataFolder };
    const ScopedUserDataDir userData(dataFolder.getFullPathName());

    juce::String index;
    index << "# UI-Screenshots \"" << outDir.getFileName() << "\" (Harness P5-01)\n\n"
          << "- Erzeugt: " << juce::Time::getCurrentTime().toISO8601(true) << " mit `nowave_tests_plugin \"[.ui-screenshot]\"`"
          << " (tests/plugin/PluginUiScreenshotTest.cpp, Fenster bei (-10000, -10000)).\n"
          << "- Ganzer Editor; der 3D-Bereich wird per `requestCapture` offscreen gerendert (Uebersichtskamera) und eingesetzt, "
          << "die Kinder des Viewports darueber. Skalierung 2 = `createComponentSnapshot` mit Faktor 2 und Aufnahme in doppelter Groesse. "
          << "u01-u07 gibt es vorher und nachher, n01-n06 nur nachher (Seitenleisten, Picker, Legende, Positionszeilen).\n\n"
          << "| Datei | Inhalt | Editor | Skalierung | Bytes | Pixel | 3D-Anteil |\n"
          << "|---|---|---|---|---|---|---|\n";

    int written = 0;
    bool glChecked = false;
    for (const auto& shot : uiSet(fixtureFolder))
    {
        CAPTURE(shot.name.toStdString());

        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        if (shot.setUp)
            shot.setUp(processor);

        auto editor = std::make_unique<NoWaveAudioProcessorEditor>(processor);
        editor->setSize(shot.width, shot.height);
        juce::DocumentWindow window("NoWave UI screenshot", juce::Colour(nowave::token::bg), 0);
        window.setContentNonOwned(editor.get(), true);
        window.setTopLeftPosition(-10000, -10000);
        window.setVisible(true);
        REQUIRE(editor->getWidth() == shot.width);
        REQUIRE(editor->getHeight() == shot.height);
        if (shot.arrange)
            shot.arrange(*editor);

        auto& viewport = editor->getViewport3D();
        std::optional<juce::Image> scene;
        juce::String sceneNote = "-";
        if (shot.expect == Expect::StartScreen)
        {
            REQUIRE_FALSE(viewport.isVisible());
        }
        else
        {
            REQUIRE(viewport.isVisible());
            CHECK(editor->isRoomHintVisible() == (shot.expect == Expect::RoomHint));
            const auto mesh = processor.getRoomMesh();
            REQUIRE(mesh != nullptr);

            // K1: the first frame proves that the context renders outside the screen.
            if (!glChecked)
            {
                if (!capture(viewport, 8, 8, 5000ms).has_value())
                {
                    window.clearContentComponent();
                    SKIP("no OpenGL frame within 5 s in a window outside the screen (P5-01 abort criterion)");
                }
                glChecked = true;
            }

            viewport.setCameraPose(nowave::viewport::overviewCamera(mesh->bounds));
            const auto area = viewport.getBoundsInParent();
            const int width = scaled(area.getWidth(), shot.scale);
            const int height = scaled(area.getHeight(), shot.scale);
            scene = capture(viewport, width, height, 10000ms);
            if (scene.has_value() && scene->isValid() && scene->getWidth() == width && scene->getHeight() == height)
            {
                sceneNote = "ja";
            }
            else
            {
                // Plan assumption 2: only the capture at display scale 2 may fall back.
                REQUIRE(shot.scale != 1.0f);
                scene.reset();
                sceneNote = "nein (Aufnahme bei Skalierung " + juce::String(shot.scale, 1) + " fehlgeschlagen)";
            }
        }

        juce::Image image = editor->createComponentSnapshot(editor->getLocalBounds(), true, shot.scale);
        REQUIRE(image.isValid());
        if (scene.has_value())
        {
            const auto area = viewport.getBoundsInParent();
            const int x = scaled(area.getX(), shot.scale);
            const int y = scaled(area.getY(), shot.scale);
            juce::Graphics g(image);
            g.drawImageAt(*scene, x, y);
            g.drawImageAt(viewport.createComponentSnapshot(viewport.getLocalBounds(), true, shot.scale), x, y);
        }

        if (shot.compose == Compose::Picker)
        {
            // The picker is a CallOutBox on the desktop, not a child of the editor: the real flow (click "Add...")
            // runs, the box is snapshotted on its own and pasted below the button.
            auto& toolbar = viewport.getToolbar();
            REQUIRE(toolbar.canChangeFurniture());
            juce::Component::SafePointer<juce::CallOutBox> box;
            toolbar.presentPicker = [&box](std::unique_ptr<nowave::FurniturePicker> picker, juce::Rectangle<int> screenArea)
            { box = &nowave::FurniturePicker::launch(std::move(picker), screenArea); };
            toolbar.getAddButton().onClick();
            REQUIRE(box != nullptr);
            const auto boxImage = box->createComponentSnapshot(box->getLocalBounds(), true, shot.scale);
            REQUIRE(boxImage.isValid());
            const auto button = editor->getLocalArea(&toolbar.getAddButton(), toolbar.getAddButton().getLocalBounds());
            const int boxWidth = box->getWidth();
            const int x = juce::jlimit(8, juce::jmax(8, shot.width - boxWidth - 8), button.getCentreX() - boxWidth / 2);
            const int y = button.getBottom() + 6;
            juce::Graphics g(image);
            g.drawImageAt(boxImage, scaled(x, shot.scale), scaled(y, shot.scale));
            box->dismiss();
            REQUIRE(nowave::plugintest::pumpMessagesUntil([&box] { return box == nullptr; }, 3000ms));
            toolbar.presentPicker = nullptr;
        }
        else if (shot.compose == Compose::LegendZoom)
        {
            auto* legend = findLegend(viewport);
            REQUIRE(legend != nullptr);
            REQUIRE(nowave::plugintest::pumpMessagesUntil([legend] { return legend->isVisible(); }, 3000ms)); // its 10 Hz timer
            const auto area = editor->getLocalArea(legend, legend->getLocalBounds()).expanded(40, 28);
            const auto crop = image.getClippedImage(area.getIntersection(image.getBounds()));
            constexpr int zoom = 3;
            image = crop.rescaled(crop.getWidth() * zoom, crop.getHeight() * zoom, juce::Graphics::highResamplingQuality);
            // The legend is redrawn from its own paint code in the crop's magnification, over the GL crop.
            REQUIRE(image.isValid());
        }

        const auto file = nowave::plugintest::writeSnapshot(image, shot.name);
        REQUIRE(file.existsAsFile());
        ++written;
        index << "| " << file.getFileName() << " | " << shot.description << " | " << shot.width << " x " << shot.height
              << " | " << juce::String(shot.scale, 1) << " | " << juce::String(file.getSize()) << " | " << image.getWidth()
              << " x " << image.getHeight() << " | " << sceneNote << " |\n";

        window.clearContentComponent();
    }

    const auto indexFile = outDir.getChildFile("index-ui.md");
    REQUIRE(indexFile.replaceWithText(index, false, false, "\n"));
    CHECK(written == 13);
#endif
}
