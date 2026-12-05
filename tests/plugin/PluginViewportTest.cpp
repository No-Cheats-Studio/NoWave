// The GL adapter of the viewport (P4-01; P4-04 and P4-07 add to this file): the camera API of
// Viewport3DComponent and the contract of requestCapture() when no frame is rendered, without a
// window. GL drawing is tested by the hidden tests [.gl] here and [.screenshot]
// (PluginScreenshotTest.cpp), run on purpose with the GPU rule of the plan (command 8.5):
//   nowave_tests_plugin "[.gl]" --reporter compact
// The [.gl] tests show the editor in a window far outside the screen (concept K1, like the
// screenshot harness) and check pixels of Viewport3DComponent::requestCapture(); without an OpenGL
// frame within 5 s they skip.

#include "MessagePump.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "ui/Palette.h"
#include "ui/TextureData.h"
#include "ui/TextureLibrary.h"
#include "viewport/RoomDrawData.h"
#include "viewport/TextureAssignment.h"

#include <nowave/generator/RoomPresets.h>
#include <nowave/material/MaterialLibrary.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace
{
using namespace std::chrono_literals;

#if NOWAVE_PLUGIN_TEST_CAN_PUMP
/** Waits for one capture; nullopt if none arrived within the timeout. */
std::optional<juce::Image> captureScene(nowave::Viewport3DComponent& viewport, int width, int height,
                                        std::chrono::milliseconds timeout)
{
    auto result = std::make_shared<std::optional<juce::Image>>();
    viewport.requestCapture(width, height, [result](juce::Image image) { *result = std::move(image); });
    if (!nowave::plugintest::pumpMessagesUntil([result] { return result->has_value(); }, timeout))
        return std::nullopt;
    return *result;
}
#endif

bool isNear(juce::Colour a, juce::Colour b, int tolerance)
{
    return std::abs(int(a.getRed()) - int(b.getRed())) <= tolerance
           && std::abs(int(a.getGreen()) - int(b.getGreen())) <= tolerance
           && std::abs(int(a.getBlue()) - int(b.getBlue())) <= tolerance;
}

/** `over` with opacity `alpha` blended onto `under` (8-bit, rounded). */
juce::Colour blend(juce::Colour over, float alpha, juce::Colour under)
{
    const auto mix = [alpha](juce::uint8 o, juce::uint8 u)
    { return static_cast<juce::uint8>(std::lround(alpha * static_cast<float>(o) + (1.0f - alpha) * static_cast<float>(u))); };
    return juce::Colour(mix(over.getRed(), under.getRed()), mix(over.getGreen(), under.getGreen()),
                        mix(over.getBlue(), under.getBlue()));
}

/** Number of pixels of `image` within `tolerance` of `colour`. */
int countNear(const juce::Image& image, juce::Colour colour, int tolerance)
{
    const juce::Image::BitmapData data(image, juce::Image::BitmapData::readOnly);
    int count = 0;
    for (int y = 0; y < image.getHeight(); ++y)
        for (int x = 0; x < image.getWidth(); ++x)
            count += isNear(data.getPixelColour(x, y), colour, tolerance) ? 1 : 0;
    return count;
}

/** Standard deviation of the luma in `area` and its mean colour. */
struct AreaStats
{
    double lumaDeviation = 0.0;
    juce::Colour mean;
};

AreaStats statsOf(const juce::Image& image, juce::Rectangle<int> area)
{
    const juce::Image::BitmapData data(image, juce::Image::BitmapData::readOnly);
    double sum = 0.0, sumSquares = 0.0, r = 0.0, g = 0.0, b = 0.0;
    const double count = static_cast<double>(area.getWidth()) * area.getHeight();
    for (int y = area.getY(); y < area.getBottom(); ++y)
        for (int x = area.getX(); x < area.getRight(); ++x)
        {
            const auto colour = data.getPixelColour(x, y);
            const double luma = 0.2126 * colour.getRed() + 0.7152 * colour.getGreen() + 0.0722 * colour.getBlue();
            sum += luma;
            sumSquares += luma * luma;
            r += colour.getRed();
            g += colour.getGreen();
            b += colour.getBlue();
        }
    AreaStats stats;
    stats.lumaDeviation = std::sqrt(std::max(0.0, sumSquares / count - (sum / count) * (sum / count)));
    stats.mean = juce::Colour(static_cast<juce::uint8>(std::lround(r / count)), static_cast<juce::uint8>(std::lround(g / count)),
                              static_cast<juce::uint8>(std::lround(b / count)));
    return stats;
}

// The GL scene of the [.gl] tests: one large triangle facing the camera, 4 m in front of it, far
// from the default sources and receivers (they are behind the camera). In a 400 x 300 capture
// (65 degree vertical field) the triangle fills the centre; the corners show the background and
// its slanted edges lie over the background (where the wireframe is visible on its own).
constexpr float kWallZ = -100.0f;
constexpr int kCaptureWidth = 400;
constexpr int kCaptureHeight = 300;
const juce::Rectangle<int> kInsideTriangle { 170, 150, 60, 60 }; // > 60 px from every edge

std::shared_ptr<nowave::RoomMesh> wallMesh(const char* materialId)
{
    const auto* definition = nowave::MaterialLibrary::builtIn().find(materialId);
    REQUIRE(definition != nullptr);
    auto mesh = std::make_shared<nowave::RoomMesh>();
    mesh->name = "gl wall";
    const glm::vec3 normal(0.0f, 0.0f, 1.0f);
    mesh->vertices = { { glm::vec3(-3.0f, -0.7f, kWallZ), normal }, { glm::vec3(3.0f, -0.7f, kWallZ), normal },
                       { glm::vec3(0.0f, 3.9f, kWallZ), normal } };
    mesh->triangles = { { 0, 1, 2, 0 } };
    mesh->materials = { definition->toAcoustic() };
    mesh->recomputeBounds();
    return mesh;
}

const nowave::viewport::CameraPose kWallCamera { glm::vec3(0.0f, 1.5f, kWallZ + 4.0f), 0.0f, 0.0f, 65.0f };

#if NOWAVE_PLUGIN_TEST_CAN_PUMP
/** Editor with the wall room in a window outside the screen; capture() of the wall camera. */
struct GlScene
{
    NoWaveAudioProcessor processor;
    std::unique_ptr<NoWaveAudioProcessorEditor> editor;
    std::unique_ptr<juce::DocumentWindow> window;

    explicit GlScene(const char* materialId, const std::function<void(nowave::Viewport3DComponent&)>& beforeShowing = {})
        : GlScene(wallMesh(materialId), beforeShowing)
    {
    }

    GlScene(std::shared_ptr<nowave::RoomMesh> room, const std::function<void(nowave::Viewport3DComponent&)>& beforeShowing)
    {
        processor.setDevice(nowave::DeviceId::cpu());
        nowave::plugintest::setParameter(processor, nowave::ParamIDs::soundView, static_cast<float>(nowave::SoundViewMode::Off));
        nowave::plugintest::setParameter(processor, nowave::ParamIDs::showRayPaths, 0.0f);
        processor.setRoomMesh(std::move(room), "file", "gl-wall");
        editor = std::make_unique<NoWaveAudioProcessorEditor>(processor);
        editor->setSize(1280, 800);
        if (beforeShowing)
            beforeShowing(editor->getViewport3D()); // before the GL context exists
        window = std::make_unique<juce::DocumentWindow>("NoWave GL test", nowave::palette::background, 0);
        window->setContentNonOwned(editor.get(), true);
        window->setTopLeftPosition(-10000, -10000);
        window->setVisible(true);
    }

    ~GlScene()
    {
        window->clearContentComponent();
        window.reset();
        editor.reset();
    }

    /** The first frame (K1); false if the context renders nothing within 5 s. */
    bool rendersFrames() { return captureScene(editor->getViewport3D(), 8, 8, 5000ms).has_value(); }

    juce::Image captureWall()
    {
        auto& viewport = editor->getViewport3D();
        viewport.setCameraPose(kWallCamera);
        const auto image = captureScene(viewport, kCaptureWidth, kCaptureHeight, 10000ms);
        REQUIRE(image.has_value());
        REQUIRE(image->isValid());
        REQUIRE(image->getWidth() == kCaptureWidth);
        REQUIRE(image->getHeight() == kCaptureHeight);
        return *image;
    }
};

/** Collects the log lines of the process while it lives (the viewport logs from the GL thread). */
struct CapturingLogger final : juce::Logger
{
    CapturingLogger() { juce::Logger::setCurrentLogger(this); }
    ~CapturingLogger() override { juce::Logger::setCurrentLogger(nullptr); }

    void logMessage(const juce::String& message) override
    {
        const std::lock_guard<std::mutex> lock(mutex);
        lines.add(message);
    }

    bool contains(const juce::String& text)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        for (const auto& line : lines)
            if (line.contains(text))
                return true;
        return false;
    }

    std::mutex mutex;
    juce::StringArray lines;
};
#endif

/** The wall as the flat room shader draws it: style colour x light (0.65 opaque) over the background. */
juce::Colour expectedFlatWall(nowave::SurfaceTexture style)
{
    const glm::vec4 tint = nowave::viewport::TextureAssignment::styleColour(style);
    // Light of the room shaders for the wall normal (0, 0, 1).
    const float shade = 0.35f + 0.65f * 0.3f / std::sqrt(0.4f * 0.4f + 0.9f * 0.9f + 0.3f * 0.3f);
    const juce::Colour lit(static_cast<juce::uint8>(std::lround(255.0f * tint.r * shade)),
                           static_cast<juce::uint8>(std::lround(255.0f * tint.g * shade)),
                           static_cast<juce::uint8>(std::lround(255.0f * tint.b * shade)));
    return blend(lit, 0.65f * tint.a, juce::Colour(nowave::palette::argb::background));
}

/** resources/textures of this checkout (the folder juce_add_binary_data embeds). */
std::filesystem::path textureFolder()
{
    return std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "resources" / "textures";
}

/** A valid mesh far from the origin (one triangle), so its centre differs from every preset's. */
std::shared_ptr<nowave::RoomMesh> offsetMesh()
{
    auto mesh = std::make_shared<nowave::RoomMesh>();
    mesh->name = "offset";
    mesh->vertices = { { glm::vec3(10.0f, 0.0f, 20.0f) }, { glm::vec3(14.0f, 0.0f, 20.0f) },
                       { glm::vec3(14.0f, 3.0f, 26.0f) } };
    mesh->triangles = { { 0, 1, 2, 0 } };
    mesh->materials = { nowave::AcousticMaterial {} };
    mesh->recomputeBounds();
    return mesh;
}
} // namespace

TEST_CASE("Viewport camera: a new room centres it, setCameraPose holds until the next room", "[plugin][viewport]")
{
    NoWaveAudioProcessor processor;
    nowave::plugintest::setUpStudio(processor);
    NoWaveAudioProcessorEditor editor(processor);
    auto& viewport = editor.getViewport3D();

    // Centring happens on the message thread when the room is set, not at the first GL frame:
    // without a window there is no frame, and the camera is still in the room centre.
    const auto mesh = offsetMesh();
    viewport.setRoomMesh(mesh);
    CHECK(viewport.getCameraPose().position == mesh->bounds.center());

    const nowave::viewport::CameraPose pose { glm::vec3(1.0f, 2.0f, 3.0f), 30.0f, -10.0f, 50.0f };
    viewport.setCameraPose(pose);
    const auto read = viewport.getCameraPose();
    CHECK(read.position == pose.position);
    CHECK(read.yawDeg == pose.yawDeg);
    CHECK(read.pitchDeg == pose.pitchDeg);
    CHECK(read.fovDeg == pose.fovDeg);

    SECTION("the field of view is clamped")
    {
        viewport.setCameraPose({ glm::vec3(0.0f), 0.0f, 0.0f, 500.0f });
        CHECK(viewport.getCameraPose().fovDeg == 170.0f);
        viewport.setCameraPose({ glm::vec3(0.0f), 0.0f, 0.0f, 0.0f });
        CHECK(viewport.getCameraPose().fovDeg == 1.0f);
    }

    SECTION("no room keeps the pose, the next room centres it again")
    {
        viewport.setRoomMesh(nullptr);
        CHECK(viewport.getCameraPose().position == pose.position);
        viewport.setRoomMesh(mesh);
        CHECK(viewport.getCameraPose().position == mesh->bounds.center());
    }
}

TEST_CASE("Viewport capture without a rendered frame: bad sizes fail asynchronously, others wait", "[plugin][viewport]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    NoWaveAudioProcessor processor;
    nowave::plugintest::setUpStudio(processor);
    auto editor = std::make_unique<NoWaveAudioProcessorEditor>(processor);
    auto& viewport = editor->getViewport3D();

    int failed = 0;
    int delivered = 0;
    const auto expectInvalid = [&failed](juce::Image image)
    {
        CHECK_FALSE(image.isValid());
        ++failed;
    };

    viewport.requestCapture(0, 10, expectInvalid);
    viewport.requestCapture(10, -1, expectInvalid);
    viewport.requestCapture(nowave::Viewport3DComponent::kMaxCaptureSize + 1, 10, expectInvalid);
    viewport.requestCapture(64, 64, nullptr); // ignored
    CHECK(failed == 0);                       // never synchronously

    CHECK(nowave::plugintest::pumpMessagesUntil([&failed] { return failed == 3; }, 2000ms));
    CHECK(failed == 3);

    // No window, so no GL frame: a valid request waits and is dropped with the viewport.
    viewport.requestCapture(64, 48, [&delivered](juce::Image) { ++delivered; });
    CHECK_FALSE(nowave::plugintest::pumpMessagesUntil([&delivered] { return delivered > 0; }, 300ms));
    editor.reset();
    nowave::plugintest::pumpMessagesUntil([] { return false; }, 100ms);
    CHECK(delivered == 0);
#endif
}

TEST_CASE("Viewport GL: the background is palette::background and the wireframe palette::roomWireframe (N7)", "[.gl]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    GlScene scene("brick_rough");
    if (!scene.rendersFrames())
        SKIP("no OpenGL frame within 5 s in a window outside the screen (plan 3.6 K1)");
    const juce::Image image = scene.captureWall();

    // Review R4b N7: drawScene computed `clear` and `wire` from the palette but never used them.
    const juce::Colour background(nowave::palette::argb::background);
    const juce::Colour corner = juce::Image::BitmapData(image, juce::Image::BitmapData::readOnly).getPixelColour(0, 0);
    INFO("corner pixel " << corner.toDisplayString(false) << ", expected " << background.toDisplayString(false));
    CHECK(isNear(corner, background, 3));
    const juce::Colour bottomRight = juce::Image::BitmapData(image, juce::Image::BitmapData::readOnly)
                                         .getPixelColour(kCaptureWidth - 1, kCaptureHeight - 1);
    CHECK(isNear(bottomRight, background, 3));

    // The wireframe (alpha 0.45) where the triangle's slanted edges lie over the background.
    const juce::Colour wireOverBackground = blend(juce::Colour(nowave::palette::argb::roomWireframe), 0.45f, background);
    const int wirePixels = countNear(image, wireOverBackground, 3);
    INFO("pixels of the wireframe colour over the background: " << wirePixels);
    CHECK(wirePixels >= 40);
#endif
}

TEST_CASE("Viewport GL: a textured wall shows its colour map, an untextured one is flat", "[.gl]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    double brickDeviation = 0.0;
    {
        GlScene scene("brick_rough");
        if (!scene.rendersFrames())
            SKIP("no OpenGL frame within 5 s in a window outside the screen (plan 3.6 K1)");
        const juce::Image image = scene.captureWall();
        auto& viewport = scene.editor->getViewport3D();
        CHECK(viewport.getRoomShading() == nowave::Viewport3DComponent::RoomShading::Textured);
        const auto textureStats = viewport.getTextureStats();
        CHECK(textureStats.layers == 1);
        CHECK(textureStats.failed == 0);
        CHECK(textureStats.decodeMilliseconds > 0.0);
        const AreaStats wall = statsOf(image, kInsideTriangle);
        brickDeviation = wall.lumaDeviation;
        INFO("brick wall: luma deviation " << wall.lumaDeviation << ", mean " << wall.mean.toDisplayString(false));
        CHECK(wall.lumaDeviation > 4.0);
        CHECK_FALSE(isNear(wall.mean, juce::Colour(nowave::palette::argb::background), 6)); // drawn
    }
    {
        // Linoleum has no colour map (fallback table of P4-03b): a flat tone without pattern.
        GlScene scene("linoleum");
        REQUIRE(scene.rendersFrames());
        const juce::Image image = scene.captureWall();
        const AreaStats wall = statsOf(image, kInsideTriangle);
        INFO("linoleum wall: luma deviation " << wall.lumaDeviation << " (brick " << brickDeviation << ")");
        CHECK(wall.lumaDeviation < 2.0);
        CHECK(scene.editor->getViewport3D().getTextureStats().layers == 0);
    }
#endif
}

TEST_CASE("Viewport GL: a room shader that does not compile gives flat colours, a log line and no crash", "[.gl]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    CapturingLogger log;
    {
        GlScene scene("brick_rough",
                      [](nowave::Viewport3DComponent& viewport) { viewport.setRoomShaderFailureForTesting(true); });
        if (!scene.rendersFrames())
            SKIP("no OpenGL frame within 5 s in a window outside the screen (plan 3.6 K1)");
        const juce::Image image = scene.captureWall();
        auto& viewport = scene.editor->getViewport3D();
        CHECK(viewport.getRoomShading() == nowave::Viewport3DComponent::RoomShading::Flat);
        CHECK(viewport.getTextureStats().layers == 0);
        CHECK(log.contains("NoWave viewport: the textured room shader failed to build"));

        const AreaStats wall = statsOf(image, kInsideTriangle);
        const juce::Colour expected = expectedFlatWall(nowave::SurfaceTexture::Brick);
        INFO("flat wall: mean " << wall.mean.toDisplayString(false) << ", expected " << expected.toDisplayString(false)
                                << ", luma deviation " << wall.lumaDeviation);
        CHECK(wall.lumaDeviation < 2.0);
        CHECK(isNear(wall.mean, expected, 4)); // the style colour of brick, lit
        CHECK(isNear(juce::Image::BitmapData(image, juce::Image::BitmapData::readOnly).getPixelColour(0, 0),
                     juce::Colour(nowave::palette::argb::background), 3));
    }
#endif
}

TEST_CASE("Texture seam: every colour map of the manifest is embedded and decodes to 1024 x 1024", "[plugin][viewport]")
{
    const std::filesystem::path folder = textureFolder();
    std::ifstream manifestStream(folder / "manifest.json", std::ios::binary);
    REQUIRE(manifestStream.good());
    const std::string manifestText((std::istreambuf_iterator<char>(manifestStream)), std::istreambuf_iterator<char>());
    const juce::var manifest = juce::JSON::parse(juce::String::fromUTF8(manifestText.data(), static_cast<int>(manifestText.size())));
    const juce::Array<juce::var>* entries = manifest["textures"].getArray();
    REQUIRE(entries != nullptr);
    REQUIRE(entries->size() >= 1);

    std::size_t jpgsOnDisk = 0;
    for (const auto& item : std::filesystem::directory_iterator(folder))
        jpgsOnDisk += item.path().extension() == ".jpg" ? 1u : 0u;
    CHECK(static_cast<std::size_t>(entries->size()) == jpgsOnDisk);

    for (const auto& entry : *entries)
    {
        const std::string file = entry["file"].toString().toStdString();
        CAPTURE(file);
        const std::optional<nowave::EmbeddedTexture> embedded = nowave::findEmbeddedTexture(file);
        REQUIRE(embedded.has_value());
        CHECK(nowave::TextureLibrary::isEmbedded(file));
        // The embedded bytes are the file of this checkout.
        CHECK(static_cast<std::int64_t>(embedded->size) == static_cast<std::int64_t>(entry["bytes"]));
        std::ifstream onDisk(folder / file, std::ios::binary);
        const std::vector<char> bytes((std::istreambuf_iterator<char>(onDisk)), std::istreambuf_iterator<char>());
        REQUIRE(bytes.size() == embedded->size);
        CHECK(std::equal(bytes.begin(), bytes.end(), static_cast<const char*>(embedded->data)));

        const std::optional<nowave::TextureLibrary::Pixels> pixels = nowave::TextureLibrary::decode(file);
        REQUIRE(pixels.has_value());
        CHECK(pixels->width == nowave::TextureLibrary::kLayerSize);
        CHECK(pixels->height == nowave::TextureLibrary::kLayerSize);
        REQUIRE(pixels->rgba.size() == std::size_t { 1024 } * 1024 * 4);
        bool opaque = true;
        std::uint8_t minimum = 255, maximum = 0;
        for (std::size_t i = 0; i < pixels->rgba.size(); i += 4)
        {
            opaque = opaque && pixels->rgba[i + 3] == 255;
            minimum = std::min(minimum, pixels->rgba[i + 1]);
            maximum = std::max(maximum, pixels->rgba[i + 1]);
        }
        CHECK(opaque);
        CHECK(maximum > minimum); // an image, not a cleared buffer
    }

    SECTION("names that are not exactly a file of the folder are not found")
    {
        for (const char* name : { "", "missing_color.jpg", "Bricks059_color_jpg", "bricks059_color.jpg",
                                  "Bricks059_color.JPG", "../textures/Bricks059_color.jpg", "manifest.json" })
        {
            CAPTURE(name);
            CHECK_FALSE(nowave::TextureLibrary::isEmbedded(name));
            CHECK_FALSE(nowave::TextureLibrary::decode(name).has_value());
        }
    }
    SECTION("every preset room gets all its colour maps from the embedded data")
    {
        for (const auto& info : nowave::RoomPresets::getAll())
        {
            CAPTURE(info.key);
            const auto mesh = nowave::RoomPresets::createMesh(info.id);
            REQUIRE(mesh != nullptr);
            std::vector<std::string> missing;
            nowave::viewport::TextureAssignment textures(nowave::MaterialLibrary::builtIn(),
                                                         [&missing](std::string_view file)
                                                         {
                                                             const bool embedded = nowave::TextureLibrary::isEmbedded(file);
                                                             if (!embedded)
                                                                 missing.emplace_back(file);
                                                             return embedded;
                                                         });
            const auto batch = nowave::viewport::buildRoomDrawData(*mesh, {}, textures);
            CHECK(missing.empty());
            CHECK_FALSE(batch.layers.empty());
        }
    }
}

TEST_CASE("Texture decode time per preset room on the test thread (hidden benchmark)", "[.textures-bench]")
{
    // Diagnosis of the decode time outside the viewport: JUCE decodes into a native image (Direct2D
    // on Windows). Measured once without any window and once with a window on the screen (like
    // the editor while the viewport renders). The budget of plan P4-04 (300 ms per room) applies to
    // the viewport's GL thread, see "[.gl-bench]".
    const auto worstRoom = [](const char* label)
    {
        double worst = 0.0;
        for (const auto& info : nowave::RoomPresets::getAll())
        {
            const auto mesh = nowave::RoomPresets::createMesh(info.id);
            REQUIRE(mesh != nullptr);
            nowave::viewport::TextureAssignment textures(nowave::MaterialLibrary::builtIn(),
                                                         [](std::string_view file) { return nowave::TextureLibrary::isEmbedded(file); });
            const auto batch = nowave::viewport::buildRoomDrawData(*mesh, {}, textures);
            const auto start = std::chrono::steady_clock::now();
            for (const auto& file : batch.layers)
                REQUIRE(nowave::TextureLibrary::decode(file).has_value());
            const double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            worst = std::max(worst, milliseconds);
            WARN(label << ", " << info.key << ": " << batch.layers.size() << " layers, decode " << milliseconds << " ms");
        }
        return worst;
    };
    const double withoutWindow = worstRoom("no window");
#if NOWAVE_PLUGIN_TEST_CAN_PUMP
    juce::DocumentWindow window("NoWave decode bench", nowave::palette::background, 0);
    window.setSize(200, 200);
    window.setTopLeftPosition(-10000, -10000);
    window.setVisible(true);
    nowave::plugintest::pumpMessagesUntil([] { return false; }, 500ms);
    const double withWindow = worstRoom("window");
    WARN("worst room: " << withoutWindow << " ms without a window, " << withWindow << " ms with a window");
#else
    WARN("worst room: " << withoutWindow << " ms without a window");
#endif
    CHECK(withoutWindow > 0.0);
}

TEST_CASE("Viewport GL: texture upload of every preset on the GL thread and classroom frames (hidden benchmark)", "[.gl-bench]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    // Plan P4-04: decoding at most 300 ms per room (else a background thread); frame time of the
    // classroom at most 16 ms (else report).
    for (const auto& info : nowave::RoomPresets::getAll())
    {
        CAPTURE(info.key);
        GlScene scene(nowave::RoomPresets::createMesh(info.id), {});
        if (!scene.rendersFrames())
            SKIP("no OpenGL frame within 5 s in a window outside the screen (plan 3.6 K1)");
        auto& viewport = scene.editor->getViewport3D();
        const auto stats = viewport.getTextureStats();
        WARN(info.key << ": " << stats.layers << " layers, " << stats.failed << " failed, decode " << stats.decodeMilliseconds
                      << " ms, upload " << stats.uploadMilliseconds << " ms (GL thread, first frame)");
        CHECK(stats.layers > 0);
        CHECK(stats.failed == 0);
        CHECK(stats.decodeMilliseconds <= 300.0);

        if (std::string(info.key) == "classroom")
        {
            // Upper bound of the frame time: each capture is served in the next frame (continuous
            // repainting), so the interval between deliveries is at least one frame.
            constexpr int frames = 60;
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < frames; ++i)
                REQUIRE(captureScene(viewport, 8, 8, 5000ms).has_value());
            const double interval = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / frames;
            WARN("classroom: " << interval << " ms per frame (capture interval, upper bound of the frame time)");
            CHECK(interval <= 16.0);
        }
    }
#endif
}
