// Screenshot harness of the viewport (phase-4 plan 3.6, concept K1; P4-01). The hidden test
// [.screenshot] renders the fixed image set: the real editor in a window far outside the screen
// (it has a peer, so JUCE attaches the OpenGL context), the 3D scene captured by
// Viewport3DComponent::requestCapture() into an offscreen framebuffer, the rest of the editor from
// createComponentSnapshot(). The PNGs and index.md (size, sha256, camera, observed background and
// wireframe pixels) go to $NOWAVE_SCREENSHOT_DIR (without the variable: <temp>/nowave-screenshots).
// Run only on purpose, with the GPU rule of the plan (command 8.5):
//   nowave_tests_plugin "[.screenshot]" --reporter compact
// Hidden tests are not registered with ctest (CI runners have no GPU). Without an OpenGL frame
// within 5 s the test skips with the reason (abort criterion K1 -> K2 of the plan).
// Rough pixel checks only (no golden images, plan section 5): not a uniform image, the centre is
// not background.
// Since P4-07 the presets and the studio shots carry their furniture, drawn as models with the
// source and receiver models, and the set has a model sheet in a room (models-in-room).

#include "MessagePump.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "ui/Palette.h"
#include "viewport/Camera.h"

#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneEdit.h>

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace
{
using namespace std::chrono_literals;
using nowave::plugintest::setParameter;
using nowave::viewport::CameraPose;

/** SHA-256 (FIPS 180-4) as lower-case hex; JUCE's SHA256 is in juce_cryptography, not linked here. */
std::string sha256Hex(const void* data, std::size_t size)
{
    static constexpr std::array<std::uint32_t, 64> k {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
    };
    std::array<std::uint32_t, 8> h { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };

    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::vector<std::uint8_t> message(bytes, bytes + size);
    const std::uint64_t bitLength = static_cast<std::uint64_t>(size) * 8u;
    message.push_back(0x80);
    while (message.size() % 64 != 56)
        message.push_back(0);
    for (int i = 7; i >= 0; --i)
        message.push_back(static_cast<std::uint8_t>(bitLength >> (8 * i)));

    const auto rotr = [](std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
    for (std::size_t chunk = 0; chunk < message.size(); chunk += 64)
    {
        std::array<std::uint32_t, 64> w {};
        for (std::size_t i = 0; i < 16; ++i)
            w[i] = (std::uint32_t(message[chunk + 4 * i]) << 24) | (std::uint32_t(message[chunk + 4 * i + 1]) << 16)
                   | (std::uint32_t(message[chunk + 4 * i + 2]) << 8) | std::uint32_t(message[chunk + 4 * i + 3]);
        for (std::size_t i = 16; i < 64; ++i)
        {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (std::size_t i = 0; i < 64; ++i)
        {
            const std::uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const std::uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    static constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    for (const std::uint32_t word : h)
        for (int shift = 28; shift >= 0; shift -= 4)
            hex.push_back(digits[(word >> shift) & 0xfu]);
    return hex;
}

/** Image statistics of the captured 3D scene (the GL part only). */
struct SceneStats
{
    juce::Colour corner;       // top-left pixel: background where no geometry is in view
    double lumaDeviation = 0;  // standard deviation of the luma over all pixels
    double centreDistance = 0; // |mean colour of the central 9x9 pixels - token::bg| (sum of channels)
    int wireWhite = 0;         // pixels = white at alpha 0.45 over the corner colour (+-2)
    int wirePalette = 0;       // pixels = token::roomWireframe at alpha 0.45 over the corner colour (+-2)
};

juce::Colour blend(juce::Colour over, float alpha, juce::Colour under)
{
    const auto mix = [alpha](juce::uint8 o, juce::uint8 u)
    { return static_cast<juce::uint8>(std::lround(alpha * static_cast<float>(o) + (1.0f - alpha) * static_cast<float>(u))); };
    return juce::Colour(mix(over.getRed(), under.getRed()), mix(over.getGreen(), under.getGreen()),
                        mix(over.getBlue(), under.getBlue()));
}

bool isNear(juce::Colour a, juce::Colour b, int tolerance)
{
    return std::abs(int(a.getRed()) - int(b.getRed())) <= tolerance
           && std::abs(int(a.getGreen()) - int(b.getGreen())) <= tolerance
           && std::abs(int(a.getBlue()) - int(b.getBlue())) <= tolerance;
}

SceneStats statsOf(const juce::Image& image)
{
    SceneStats stats;
    const juce::Image::BitmapData data(image, juce::Image::BitmapData::readOnly);
    stats.corner = data.getPixelColour(0, 0);
    const auto whiteWire = blend(juce::Colours::white, 0.45f, stats.corner);
    const auto paletteWire = blend(juce::Colour(nowave::token::roomWireframe), 0.45f, stats.corner);

    double sum = 0.0;
    double sumSquares = 0.0;
    for (int y = 0; y < image.getHeight(); ++y)
        for (int x = 0; x < image.getWidth(); ++x)
        {
            const auto colour = data.getPixelColour(x, y);
            const double luma = 0.2126 * colour.getRed() + 0.7152 * colour.getGreen() + 0.0722 * colour.getBlue();
            sum += luma;
            sumSquares += luma * luma;
            stats.wireWhite += isNear(colour, whiteWire, 2) ? 1 : 0;
            stats.wirePalette += isNear(colour, paletteWire, 2) ? 1 : 0;
        }
    const double count = static_cast<double>(image.getWidth()) * image.getHeight();
    stats.lumaDeviation = std::sqrt(std::max(0.0, sumSquares / count - (sum / count) * (sum / count)));

    double r = 0.0, g = 0.0, b = 0.0;
    int n = 0;
    for (int y = image.getHeight() / 2 - 4; y <= image.getHeight() / 2 + 4; ++y)
        for (int x = image.getWidth() / 2 - 4; x <= image.getWidth() / 2 + 4; ++x)
        {
            const auto colour = data.getPixelColour(std::clamp(x, 0, image.getWidth() - 1),
                                                    std::clamp(y, 0, image.getHeight() - 1));
            r += colour.getRed();
            g += colour.getGreen();
            b += colour.getBlue();
            ++n;
        }
    // Against the clear colour, not the corner: since P4-04 (N7) the background is token::bg,
    // and in the listener views the corner shows the room as well (a flat colour map there).
    const juce::Colour background(nowave::token::bg);
    stats.centreDistance = std::abs(r / n - background.getRed()) + std::abs(g / n - background.getGreen())
                           + std::abs(b / n - background.getBlue());
    return stats;
}

juce::String hexOf(juce::Colour colour)
{
    return "#" + colour.toDisplayString(false);
}

enum class View
{
    Overview,
    Listener,
    Emitters
};

const char* viewName(View view)
{
    switch (view)
    {
        case View::Overview: return "overview";
        case View::Listener: return "listener";
        case View::Emitters: return "emitters";
    }
    return "?";
}

struct Shot
{
    juce::String name;
    juce::String description;
    std::function<void(NoWaveAudioProcessor&)> setUp; // room and parameters
    View view = View::Overview;
    bool simulate = false;                             // prepare and wait for Ready (ray paths)
};

/** Camera that frames the active sources and receivers from the overview direction, in the room. */
CameraPose emitterCamera(const nowave::BoundingBox& bounds, const nowave::EmitterLayout& layout)
{
    std::vector<glm::vec3> points;
    for (std::size_t i = 0; i < layout.sources.size(); ++i)
        if (layout.slots.empty() || (i < layout.slots.size() && layout.slots[i].active))
            points.push_back(layout.sources[i].position);
    for (const auto& receiver : layout.receivers)
        points.push_back(receiver.position);
    if (points.empty())
        return nowave::viewport::overviewCamera(bounds);

    glm::vec3 target(0.0f);
    for (const auto& point : points)
        target += point;
    target /= static_cast<float>(points.size());
    float spread = 0.0f;
    for (const auto& point : points)
        spread = std::max(spread, glm::length(point - target));

    const glm::vec3 back = -nowave::viewport::forwardOf(nowave::viewport::overviewCamera(bounds));
    glm::vec3 eye = target + back * (2.0f + 1.6f * spread);
    eye = glm::clamp(eye, bounds.min + glm::vec3(0.2f), bounds.max - glm::vec3(0.2f));
    return nowave::viewport::lookAtPose(eye, target);
}

/** A 7 x 3 x 5 m room with a pillar, faces inwards, two material groups without an MTL file. */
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

std::vector<Shot> imageSet(const juce::File& fixtureFolder)
{
    using namespace nowave;
    std::vector<Shot> shots;

    // Presets: overview and listener view each (12). Loaded as the editor does (P4-05b), so the
    // furniture is known and drawn as models (P4-07).
    for (const auto& info : RoomPresets::getAll())
        for (const View view : { View::Overview, View::Listener })
        {
            const auto id = info.id;
            shots.push_back({ juce::String("preset-") + info.key + "-" + viewName(view),
                              juce::String("Preset ") + info.displayName + ", " + viewName(view),
                              [id](NoWaveAudioProcessor& processor) { REQUIRE(processor.loadRoomPreset(id).wasOk()); },
                              view });
        }

    // Studio variants of the source and receiver types (4), framed on the emitters.
    const auto studio = [](int output, int input, bool sidechains)
    {
        return [output, input, sidechains](NoWaveAudioProcessor& processor)
        {
            plugintest::setUpStudio(processor);
            REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk()); // with its furniture
            setParameter(processor, ParamIDs::outputType, static_cast<float>(output));
            setParameter(processor, ParamIDs::inputType, static_cast<float>(input));
            if (sidechains)
            {
                for (const auto& ids : ParamIDs::sidechains)
                    setParameter(processor, ids.enabled, 1.0f);
                REQUIRE(plugintest::setLayout(processor, 2, 2, { 2, 2, 2 }));
            }
        };
    };
    shots.push_back({ "studio-vocal-mic", "Studio: Vocal + Microphone", studio(0, 0, false), View::Emitters });
    shots.push_back({ "studio-speakerbox-ears", "Studio: Speaker Box + Ears", studio(1, 1, false), View::Emitters });
    shots.push_back({ "studio-pa-pain", "Studio: PA + PA-In", studio(2, 2, false), View::Emitters });
    shots.push_back({ "studio-sidechains", "Studio: Vocal + Microphone, sidechains 1-3 on", studio(0, 0, true),
                      View::Emitters });

    // Ray view of the studio (1): needs the simulation result.
    shots.push_back({ "studio-rays", "Studio with ray paths (ray mode regression)",
                      [](NoWaveAudioProcessor& processor)
                      {
                          plugintest::setUpStudio(processor);
                          REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
                          setParameter(processor, ParamIDs::showRayPaths, 1.0f);
                      },
                      View::Overview, true });

    // Model sheet in a room (P4-06b-9, P4-07): every catalogue item once, as added pieces in a grid
    // on the floor of the concert hall without its own furnishing.
    shots.push_back({ "models-in-room", "Model sheet: every furniture model in the room (added pieces)",
                      [](NoWaveAudioProcessor& processor)
                      {
                          auto preset = RoomPresets::sceneDocument(RoomPresetId::ConcertHall);
                          REQUIRE(preset.ok());
                          SceneDocument document = *preset.value;
                          document.name = "Model sheet";
                          document.furnishing.style = "none";
                          const auto shell = buildScene(document);
                          REQUIRE(shell.ok());
                          const BoundingBox bounds = shell.value->mesh->bounds;
                          const auto items = furnitureItemKeys();
                          constexpr int kColumns = 6;
                          const int rows = (static_cast<int>(items.size()) + kColumns - 1) / kColumns;
                          const float cellX = (bounds.size().x - 2.0f) / kColumns;
                          const float cellZ = (bounds.size().z - 2.0f) / static_cast<float>(rows);
                          for (std::size_t i = 0; i < items.size(); ++i)
                          {
                              const auto column = static_cast<float>(static_cast<int>(i) % kColumns);
                              const auto row = static_cast<float>(static_cast<int>(i) / kColumns);
                              FurnitureTransform transform;
                              transform.position = glm::vec3(bounds.min.x + 1.0f + (column + 0.5f) * cellX, std::max(bounds.min.y, 0.0f),
                                                             bounds.min.z + 1.0f + (row + 0.5f) * cellZ);
                              REQUIRE(addFurniture(document, items[i], transform).ok());
                          }
                          REQUIRE(processor.setRoomScene(document).wasOk());
                      },
                      View::Overview });

    // An imported OBJ room (1): fallback colours of materials without a library match.
    shots.push_back({ "file-obj", "Imported OBJ room (fallback colours)",
                      [fixtureFolder](NoWaveAudioProcessor& processor)
                      {
                          const auto obj = fixtureFolder.getChildFile("fixture_room.obj");
                          REQUIRE(obj.replaceWithText(kFixtureObj));
                          const auto loaded = NoWaveAudioProcessorEditor::loadRoomFile(obj);
                          INFO(loaded.errorMessage);
                          REQUIRE(loaded.success);
                          processor.setRoomMesh(loaded.mesh, "file", obj.getFullPathName());
                      },
                      View::Overview });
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
} // namespace

TEST_CASE("Screenshot harness: SHA-256 matches the FIPS 180-4 test vectors", "[plugin][viewport]")
{
    CHECK(sha256Hex("", 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256Hex("abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const std::string twoBlocks = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(sha256Hex(twoBlocks.data(), twoBlocks.size())
          == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST_CASE("Screenshots of the viewport with the fixed cameras", "[.screenshot]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    constexpr int kEditorWidth = 1280;
    constexpr int kEditorHeight = 800;

    const auto variable = juce::SystemStats::getEnvironmentVariable("NOWAVE_SCREENSHOT_DIR", {});
    const auto outDir = variable.isNotEmpty()
                            ? juce::File(variable)
                            : juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nowave-screenshots");
    REQUIRE(outDir.createDirectory().wasOk());

    const auto fixtureFolder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nowave_p401_fixture");
    REQUIRE(fixtureFolder.createDirectory().wasOk());
    struct Cleanup { juce::File folder; ~Cleanup() { folder.deleteRecursively(); } } cleanup { fixtureFolder };

    juce::String index;
    index << "# Screenshots \"" << outDir.getFileName() << "\" (Harness P4-01)\n\n"
          << "- Erzeugt: " << juce::Time::getCurrentTime().toISO8601(true) << " mit `nowave_tests_plugin \"[.screenshot]\"`"
          << " (tests/plugin/PluginScreenshotTest.cpp, Konzept K1: Fenster bei (-10000, -10000)).\n"
          << "- Editor " << kEditorWidth << " x " << kEditorHeight << " px (Skalierung 1); der 3D-Bereich wird per "
          << "`requestCapture` offscreen gerendert und eingesetzt, Beschriftungen des Viewports darueber.\n"
          << "- Kamera: Position (x, y, z) in m / Gier / Neigung / Bildwinkel in Grad (`src/viewport/Camera.h`).\n"
          << "- Beobachtung je Bild (nur 3D-Bereich): Ecke = Pixel oben links (Hintergrund, wo keine Geometrie im Bild ist); "
          << "Drahtgitter = Zahl der Pixel, die Weiss bzw. `token::roomWireframe` mit Alpha 0,45 ueber der Eckfarbe "
          << "entsprechen (+-2); Std = Standardabweichung der Luma. Erwartet laut Palette: Hintergrund "
          << hexOf(juce::Colour(nowave::token::bg)) << ", Drahtgitter " << hexOf(juce::Colour(nowave::token::roomWireframe)) << ".\n\n"
          << "| Datei | Inhalt | Bytes | Pixel | sha256 | Kamera | Ecke | Drahtgitter weiss / Palette | Std |\n"
          << "|---|---|---|---|---|---|---|---|---|\n";

    int number = 0;
    for (const auto& shot : imageSet(fixtureFolder))
    {
        ++number;
        const auto fileName = juce::String(number).paddedLeft('0', 2) + "-" + shot.name + ".png";
        CAPTURE(fileName.toStdString());

        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        shot.setUp(processor);
        if (shot.simulate)
        {
            nowave::plugintest::prepare(processor);
            REQUIRE(nowave::plugintest::waitForResult(processor) == nowave::SimulationStatus::Ready);
        }
        const auto mesh = processor.getRoomMesh();
        REQUIRE(mesh != nullptr);

        auto editor = std::make_unique<NoWaveAudioProcessorEditor>(processor);
        editor->setSize(kEditorWidth, kEditorHeight);
        juce::DocumentWindow window("NoWave screenshot", juce::Colour(nowave::token::bg), 0);
        window.setContentNonOwned(editor.get(), true);
        window.setTopLeftPosition(-10000, -10000);
        window.setVisible(true);

        auto& viewport = editor->getViewport3D();
        REQUIRE(viewport.isVisible());
        const auto area = viewport.getBoundsInParent();

        // K1: the first frame proves that the context renders outside the screen.
        if (!capture(viewport, 8, 8, 5000ms).has_value())
        {
            window.clearContentComponent();
            SKIP("no OpenGL frame within 5 s in a window outside the screen (plan 3.6 K1; next step K2)");
        }

        const auto layout = processor.emitterSnapshot();
        CameraPose pose;
        switch (shot.view)
        {
            case View::Overview: pose = nowave::viewport::overviewCamera(mesh->bounds); break;
            case View::Listener:
                REQUIRE_FALSE(layout.receivers.empty());
                pose = nowave::viewport::listenerCamera(mesh->bounds, layout.receivers.front().position);
                break;
            case View::Emitters: pose = emitterCamera(mesh->bounds, layout); break;
        }
        viewport.setCameraPose(pose);

        const auto scene = capture(viewport, area.getWidth(), area.getHeight(), 10000ms);
        REQUIRE(scene.has_value());
        REQUIRE(scene->isValid());
        REQUIRE(scene->getWidth() == area.getWidth());
        REQUIRE(scene->getHeight() == area.getHeight());

        // Compose: editor (the viewport area stays empty in a software snapshot), the scene, then
        // the viewport's own children (labels, button, legend) as an overlay.
        juce::Image image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
        {
            juce::Graphics g(image);
            g.drawImageAt(*scene, area.getX(), area.getY());
            g.drawImageAt(viewport.createComponentSnapshot(viewport.getLocalBounds(), true, 1.0f), area.getX(), area.getY());
        }

        const auto stats = statsOf(*scene);
        CHECK(stats.lumaDeviation > 8.0);  // not a uniform image
        CHECK(stats.centreDistance > 12.0); // the centre shows the room, not the background

        const auto file = outDir.getChildFile(fileName);
        file.deleteFile();
        {
            juce::FileOutputStream stream(file);
            REQUIRE(stream.openedOk());
            juce::PNGImageFormat png;
            REQUIRE(png.writeImageToStream(image, stream));
            stream.flush();
        }
        juce::MemoryBlock bytes;
        REQUIRE(file.loadFileAsData(bytes));

        index << "| " << fileName << " | " << shot.description << " | " << juce::String(static_cast<juce::int64>(bytes.getSize()))
              << " | " << image.getWidth() << " x " << image.getHeight() << " | `"
              << sha256Hex(bytes.getData(), bytes.getSize()) << "` | ("
              << juce::String(pose.position.x, 2) << ", " << juce::String(pose.position.y, 2) << ", "
              << juce::String(pose.position.z, 2) << ") / " << juce::String(pose.yawDeg, 1) << " / "
              << juce::String(pose.pitchDeg, 1) << " / " << juce::String(pose.fovDeg, 0) << " | " << hexOf(stats.corner)
              << " | " << stats.wireWhite << " / " << stats.wirePalette << " | " << juce::String(stats.lumaDeviation, 1)
              << " |\n";

        window.clearContentComponent();
    }

    const auto indexFile = outDir.getChildFile("index.md");
    REQUIRE(indexFile.replaceWithText(index, false, false, "\n"));
    CHECK(number >= 19);
#endif
}
