// UI screenshot harness of the editor (phase-5 plan 3.4, P5-01). The hidden test [.ui-screenshot]
// renders the fixed UI set u01-u07 of the whole editor: start screen, the studio at three sizes
// and at display scale 2, the hint line and a room file. Same method as the viewport harness of
// phase 4 (PluginScreenshotTest.cpp, concept K1): the real editor in a window far outside the
// screen (it has a peer, so JUCE attaches the OpenGL context), the 3D scene captured by
// Viewport3DComponent::requestCapture(), the rest of the editor from createComponentSnapshot(),
// the viewport's own children drawn over the scene.
//
// It uses only the editor and processor interface of 0cbbabf (0.9.4), so the same file makes the
// "before" set (P5-01, overlaid on an isolated 0cbbabf tree) and the "after" set (P5-14, which
// adds n01-n04). Output: PNGs and index-ui.md in plugintest::snapshotDirectory()
// ($NOWAVE_SCREENSHOT_DIR). Run only on purpose, with the GPU rule of the plan (command 8.5):
//   nowave_tests_plugin "[.ui-screenshot]" --reporter compact
// Without an OpenGL frame within 5 s the test skips after u01 (abort criterion of P5-01). If only
// the capture at display scale 2 fails, u05 is written without the 3D part and the index says so
// (plan assumption 2).

#include "MessagePump.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "ui/Palette.h"
#include "viewport/Camera.h"

#include <nowave/scene/RoomPresets.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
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

enum class Expect
{
    StartScreen, // no room: the start screen, no 3D view
    Room,        // a room without hints
    RoomHint     // a room with a visible hint line
};

struct UiShot
{
    juce::String name;        // file name without ".png"
    juce::String description; // index text
    int width = 1280;         // editor size in logical pixels
    int height = 800;
    float scale = 1.0f;       // display scale of the snapshot
    std::function<void(NoWaveAudioProcessor&)> setUp; // room; nullptr = none
    Expect expect = Expect::Room;
};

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
    return shots;
}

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

int scaled(int value, float scale)
{
    return static_cast<int>(std::lround(static_cast<float>(value) * scale));
}
} // namespace

TEST_CASE("UI screenshots of the editor (start screen, sizes, display scale, hint line, room file)",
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

    juce::String index;
    index << "# UI-Screenshots \"" << outDir.getFileName() << "\" (Harness P5-01)\n\n"
          << "- Erzeugt: " << juce::Time::getCurrentTime().toISO8601(true) << " mit `nowave_tests_plugin \"[.ui-screenshot]\"`"
          << " (tests/plugin/PluginUiScreenshotTest.cpp, Fenster bei (-10000, -10000)).\n"
          << "- Ganzer Editor; der 3D-Bereich wird per `requestCapture` offscreen gerendert (Uebersichtskamera) und eingesetzt, "
          << "die Kinder des Viewports darueber. Skalierung 2 = `createComponentSnapshot` mit Faktor 2 und Aufnahme in doppelter Groesse.\n\n"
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
        juce::DocumentWindow window("NoWave UI screenshot", nowave::palette::background, 0);
        window.setContentNonOwned(editor.get(), true);
        window.setTopLeftPosition(-10000, -10000);
        window.setVisible(true);
        REQUIRE(editor->getWidth() == shot.width);
        REQUIRE(editor->getHeight() == shot.height);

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
    CHECK(written == 7);
#endif
}
