// The GL adapter of the viewport (P4-01; P4-04 and P4-07 add to this file): the camera API of
// Viewport3DComponent and the contract of requestCapture() when no frame is rendered, without a
// window; since P4-07 the room view polled from the processor (a state reaches the view, plan
// 2.2), the edit mode (click, drag, R, Del through the viewport's mouse and key handlers, the
// toolbar) and the toolbar of a room file; since P5-11 adding furniture (toolbar "Add...", the
// FurniturePicker, placement and clamping), the toolbar's tooltip per RoomEditBlock (P4-11-E1) and
// the toolbar in a narrow view. GL drawing is tested by the hidden tests [.gl] here and [.screenshot]
// (PluginScreenshotTest.cpp), run on purpose with the GPU rule of the plan (command 8.5):
//   nowave_tests_plugin "[.gl]" --reporter compact
// The [.gl] tests show the editor in a window far outside the screen (concept K1, like the
// screenshot harness) and check pixels of Viewport3DComponent::requestCapture(); without an OpenGL
// frame within 5 s they skip.

#include "MessagePump.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "ui/FurniturePicker.h"
#include "ui/Palette.h"
#include "ui/TextureData.h"
#include "ui/TextureLibrary.h"
#include "ui/Typography.h"
#include "ui/ViewportToolbar.h"
#include "viewport/Camera.h"
#include "viewport/ModelCatalog.h"
#include "viewport/RoomDrawData.h"
#include "viewport/TextureAssignment.h"

#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/material/MaterialLibrary.h>

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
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
/** Editor with a room in a window outside the screen; captureWall() with the wall camera. */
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
        : GlScene([&room](NoWaveAudioProcessor& p) { p.setRoomMesh(std::move(room), "file", "gl-wall"); }, beforeShowing)
    {
    }

    /** `setUpRoom` gives the processor its room (e.g. loadRoomPreset for a room with furniture). */
    GlScene(const std::function<void(NoWaveAudioProcessor&)>& setUpRoom,
            const std::function<void(nowave::Viewport3DComponent&)>& beforeShowing)
    {
        processor.setDevice(nowave::DeviceId::cpu());
        nowave::plugintest::setParameter(processor, nowave::ParamIDs::soundView, static_cast<float>(nowave::SoundViewMode::Off));
        nowave::plugintest::setParameter(processor, nowave::ParamIDs::showRayPaths, 0.0f);
        setUpRoom(processor);
        editor = std::make_unique<NoWaveAudioProcessorEditor>(processor);
        editor->setSize(1280, 800);
        if (beforeShowing)
            beforeShowing(editor->getViewport3D()); // before the GL context exists
        window = std::make_unique<juce::DocumentWindow>("NoWave GL test", juce::Colour(nowave::token::bg), 0);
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

    juce::Image captureWall() { return captureFrom(kWallCamera); }

    juce::Image captureFrom(const nowave::viewport::CameraPose& pose)
    {
        auto& viewport = editor->getViewport3D();
        viewport.setCameraPose(pose);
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

/** Light of the room shaders: 0.35 + 0.65 |n . l| with l = normalize(0.4, 0.9, 0.3). */
float shadeFor(glm::vec3 normal)
{
    return 0.35f + 0.65f * std::abs(glm::dot(glm::normalize(normal), glm::normalize(glm::vec3(0.4f, 0.9f, 0.3f))));
}

/** A flat surface of `tint` with `normal`, opaque since P4-07 (tint alpha over the background). */
juce::Colour expectedFlat(const glm::vec4& tint, glm::vec3 normal)
{
    const float shade = shadeFor(normal);
    const juce::Colour lit(static_cast<juce::uint8>(std::lround(255.0f * tint.r * shade)),
                           static_cast<juce::uint8>(std::lround(255.0f * tint.g * shade)),
                           static_cast<juce::uint8>(std::lround(255.0f * tint.b * shade)));
    return blend(lit, tint.a, juce::Colour(nowave::token::bg));
}

/** The wall as the flat room shader draws it: style colour x light, opaque (P4-07; until then alpha 0.65). */
juce::Colour expectedFlatWall(nowave::SurfaceTexture style)
{
    return expectedFlat(nowave::viewport::TextureAssignment::styleColour(style), glm::vec3(0.0f, 0.0f, 1.0f));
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

TEST_CASE("Viewport GL: the background is token::bg and the wireframe token::roomWireframe (N7)", "[.gl]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    GlScene scene("brick_rough");
    if (!scene.rendersFrames())
        SKIP("no OpenGL frame within 5 s in a window outside the screen (plan 3.6 K1)");
    const juce::Image image = scene.captureWall();

    // Review R4b N7: drawScene computed `clear` and `wire` from the palette but never used them.
    const juce::Colour background(nowave::token::bg);
    const juce::Colour corner = juce::Image::BitmapData(image, juce::Image::BitmapData::readOnly).getPixelColour(0, 0);
    INFO("corner pixel " << corner.toDisplayString(false) << ", expected " << background.toDisplayString(false));
    CHECK(isNear(corner, background, 3));
    const juce::Colour bottomRight = juce::Image::BitmapData(image, juce::Image::BitmapData::readOnly)
                                         .getPixelColour(kCaptureWidth - 1, kCaptureHeight - 1);
    CHECK(isNear(bottomRight, background, 3));

    // The wireframe (alpha 0.45) where the triangle's slanted edges lie over the background.
    const juce::Colour wireOverBackground = blend(juce::Colour(nowave::token::roomWireframe), 0.45f, background);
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
        CHECK_FALSE(isNear(wall.mean, juce::Colour(nowave::token::bg), 6)); // drawn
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
                     juce::Colour(nowave::token::bg), 3));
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
        // juce::int64 (long long), not std::int64_t: on Linux that is long, and juce::var converts
        // to int and to juce::int64 equally well (ambiguous).
        CHECK(static_cast<juce::int64>(embedded->size) == static_cast<juce::int64>(entry["bytes"]));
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
    juce::DocumentWindow window("NoWave decode bench", juce::Colour(nowave::token::bg), 0);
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

// ---------------------------------------------------------------------------------------------
// P4-07: room view, edit mode, toolbar (no window needed) and the models, culling and frame time ([.gl]).

namespace
{
using nowave::RoomEdit;
using nowave::RoomPresetId;

/** A mouse event on `component` at `position` (component pixels), as JUCE delivers it. */
juce::MouseEvent mouseAt(juce::Component& component, juce::Point<float> position, juce::ModifierKeys mods, bool dragged)
{
    const auto now = juce::Time::getCurrentTime();
    return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), position, mods,
                            juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                            juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
                            juce::MouseInputSource::defaultTiltY, &component, &component, now, position, now, 1, dragged);
}

const nowave::FurnitureInstance* pieceById(const nowave::RoomView& view, const std::string& id)
{
    if (view.furniture == nullptr)
        return nullptr;
    for (const auto& piece : *view.furniture)
        if (piece.id == id)
            return &piece;
    return nullptr;
}

/** The first piece of the room that is drawn as a model (every catalogue item has one). */
const nowave::FurnitureInstance* firstModelPiece(const nowave::RoomView& view, std::string_view item = {})
{
    if (view.furniture == nullptr)
        return nullptr;
    for (const auto& piece : *view.furniture)
        if (nowave::viewport::furnitureModel(piece.item) != nullptr && piece.height > 0.0f && (item.empty() || piece.item == item))
            return &piece;
    return nullptr;
}

/** Camera above the centre of `piece`, `aboveTopM` over its top, looking (almost) straight down. */
nowave::viewport::CameraPose cameraAbove(const nowave::FurnitureInstance& piece, float aboveTopM)
{
    return { piece.transform.position + glm::vec3(0.0f, piece.height + aboveTopM, 0.0f), 0.0f, -89.0f, 65.0f };
}
} // namespace

TEST_CASE("Viewport room view: a state with another room reaches the view within 200 ms (plan 2.2)", "[plugin][viewport]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    // The state of another room (a concert hall preset with its furniture).
    NoWaveAudioProcessor source;
    source.setDevice(nowave::DeviceId::cpu());
    REQUIRE(source.loadRoomPreset(RoomPresetId::ConcertHall).wasOk());
    juce::MemoryBlock state;
    source.getStateInformation(state);

    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());

    SECTION("a room is shown: the other room replaces it (the host loads a state, the editor stays open)")
    {
        REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
        NoWaveAudioProcessorEditor editor(processor);
        auto& viewport = editor.getViewport3D();
        const auto before = processor.getRoomView();
        REQUIRE(before.mesh != nullptr);
        CHECK(viewport.getShownRoomGeneration() == before.generation);
        CHECK(viewport.getShownTriangleCount() == before.mesh->triangles.size());

        processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        const auto after = processor.getRoomView();
        REQUIRE(after.mesh != nullptr);
        REQUIRE(after.generation != before.generation);
        REQUIRE(after.mesh->triangles.size() != before.mesh->triangles.size());

        const auto start = std::chrono::steady_clock::now();
        const bool reached = nowave::plugintest::pumpMessagesUntil(
            [&] { return viewport.getShownRoomGeneration() == after.generation; }, 200ms);
        const double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        INFO("the view took over the new generation after " << milliseconds << " ms");
        CHECK(reached);
        CHECK(viewport.getShownTriangleCount() == after.mesh->triangles.size());
    }
    SECTION("no room yet (start screen): the room of the state replaces the start screen")
    {
        NoWaveAudioProcessorEditor editor(processor);
        auto& viewport = editor.getViewport3D();
        CHECK_FALSE(viewport.isVisible());
        processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        const auto after = processor.getRoomView();
        REQUIRE(after.mesh != nullptr);
        CHECK(nowave::plugintest::pumpMessagesUntil([&] { return viewport.getShownRoomGeneration() == after.generation; }, 200ms));
        CHECK(viewport.getShownTriangleCount() == after.mesh->triangles.size());
        CHECK(viewport.isVisible());
    }
#endif
}

TEST_CASE("Viewport edit mode: click and drag move a piece (clamped into the room), R turns it, Del removes it",
          "[plugin][viewport]")
{
    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
    NoWaveAudioProcessorEditor editor(processor);
    editor.setSize(1280, 800);
    auto& viewport = editor.getViewport3D();
    REQUIRE(viewport.isVisible());
    REQUIRE(viewport.getWidth() > 100);
    REQUIRE(viewport.getHeight() > 100);

    const auto view = processor.getRoomView();
    REQUIRE(view.editable);
    REQUIRE(view.mesh != nullptr);
    const nowave::FurnitureInstance* found = firstModelPiece(view);
    REQUIRE(found != nullptr);
    const nowave::FurnitureInstance piece = *found;
    const nowave::BoundingBox room = view.mesh->bounds;

    // Toolbar of an editable room: everything enabled; "Edit" turns the edit mode on.
    auto& toolbar = viewport.getToolbar();
    CHECK(toolbar.getFurnitureSwitch().isEnabled());
    CHECK(toolbar.getFurnitureSwitch().getToggleState());
    CHECK(toolbar.getResetButton().isEnabled());
    REQUIRE(toolbar.getEditButton().isEnabled());
    toolbar.getEditButton().setToggleState(true, juce::sendNotificationSync);
    REQUIRE(viewport.isEditMode());

    // Click the piece from above (its centre is the centre of the view) and drag far to the right.
    viewport.setCameraPose(cameraAbove(piece, 2.0f));
    const juce::Point<float> centre(0.5f * static_cast<float>(viewport.getWidth()), 0.5f * static_cast<float>(viewport.getHeight()));
    const juce::Point<float> farRight = centre + juce::Point<float>(20.0f * static_cast<float>(viewport.getWidth()), 0.0f);
    const juce::ModifierKeys left(juce::ModifierKeys::leftButtonModifier);
    viewport.mouseDown(mouseAt(viewport, centre, left, false));
    REQUIRE(viewport.getSelectedFurniture() == piece.id);
    viewport.mouseDrag(mouseAt(viewport, farRight, left, true));
    CHECK(processor.getRoomView().generation == view.generation); // only a preview while dragging
    viewport.mouseUp(mouseAt(viewport, farRight, juce::ModifierKeys(), true));

    // RoomEdit::Move reached the processor, clamped at the +x wall of the room box.
    const auto moved = processor.getRoomView();
    CHECK(moved.generation != view.generation);
    const nowave::FurnitureInstance* afterMove = pieceById(moved, piece.id);
    REQUIRE(afterMove != nullptr);
    const float yaw = glm::radians(piece.transform.yawDegrees);
    const float reachX = std::abs(std::cos(yaw)) * piece.footprintHalfSize.x + std::abs(std::sin(yaw)) * piece.footprintHalfSize.y;
    INFO("moved from x " << piece.transform.position.x << " to " << afterMove->transform.position.x << ", room max x "
                         << room.max.x << ", reach " << reachX);
    CHECK(std::abs(afterMove->transform.position.x - (room.max.x - reachX)) < 0.01f);
    CHECK(afterMove->transform.position.z >= room.min.z - 0.001f);
    CHECK(afterMove->transform.position.z <= room.max.z + 0.001f);
    CHECK(std::abs(afterMove->transform.position.y - piece.transform.position.y) < 0.001f);
    CHECK(viewport.getShownRoomGeneration() == moved.generation); // the view took the moved room at once
    CHECK(viewport.getSelectedFurniture() == piece.id);

    // R turns the selection by 15 degrees. The piece stands at the +x wall, so the turned footprint
    // (it reaches further along x unless it is round) is pushed back into the room box (R5-N5).
    REQUIRE(viewport.keyPressed(juce::KeyPress('r')));
    const nowave::FurnitureInstance* turned = pieceById(processor.getRoomView(), piece.id);
    REQUIRE(turned != nullptr);
    const float expectedYaw = std::fmod(afterMove->transform.yawDegrees + 15.0f, 360.0f);
    CHECK(std::abs(turned->transform.yawDegrees - expectedYaw) < 0.01f);
    {
        const float turnedYaw = glm::radians(turned->transform.yawDegrees);
        const float c = std::abs(std::cos(turnedYaw)), s = std::abs(std::sin(turnedYaw));
        const float turnedReachX = c * piece.footprintHalfSize.x + s * piece.footprintHalfSize.y;
        const float turnedReachZ = s * piece.footprintHalfSize.x + c * piece.footprintHalfSize.y;
        INFO("turned to " << turned->transform.yawDegrees << " degrees at x " << turned->transform.position.x
                          << ", reach " << turnedReachX << " (before " << reachX << "), room max x " << room.max.x);
        REQUIRE(turnedReachX > reachX + 0.01f); // the case of the review: turning alone would cross the wall
        CHECK(turned->transform.position.x + turnedReachX <= room.max.x + 0.001f);
        CHECK(std::abs(turned->transform.position.x - (room.max.x - turnedReachX)) < 0.01f); // still at the wall
        CHECK(turned->transform.position.z - turnedReachZ >= room.min.z - 0.001f);
        CHECK(turned->transform.position.z + turnedReachZ <= room.max.z + 0.001f);
        CHECK(std::abs(turned->transform.position.y - piece.transform.position.y) < 0.001f);
    }

    // Del removes it.
    REQUIRE(viewport.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey)));
    CHECK(pieceById(processor.getRoomView(), piece.id) == nullptr);
    CHECK(viewport.getSelectedFurniture().empty());
    CHECK_FALSE(viewport.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey))); // nothing selected

    // Reset brings it back where the generator placed it.
    REQUIRE(toolbar.getResetButton().onClick != nullptr);
    toolbar.getResetButton().onClick();
    const nowave::FurnitureInstance* back = pieceById(processor.getRoomView(), piece.id);
    REQUIRE(back != nullptr);
    CHECK(glm::distance(back->transform.position, piece.transform.position) < 0.001f);

    SECTION("a click on empty space deselects and a click without drag sends nothing")
    {
        const auto generation = processor.getRoomView().generation;
        viewport.setCameraPose(cameraAbove(piece, 2.0f));
        viewport.mouseDown(mouseAt(viewport, centre, left, false));
        viewport.mouseUp(mouseAt(viewport, centre, juce::ModifierKeys(), false));
        CHECK(viewport.getSelectedFurniture() == piece.id);
        CHECK(processor.getRoomView().generation == generation);
        viewport.setCameraPose({ room.center(), 0.0f, 89.0f, 65.0f }); // looking at the ceiling
        viewport.mouseDown(mouseAt(viewport, centre, left, false));
        viewport.mouseUp(mouseAt(viewport, centre, juce::ModifierKeys(), false));
        CHECK(viewport.getSelectedFurniture().empty());
    }
}

TEST_CASE("Viewport toolbar: the switch sends SetFurnishing(false), a room file disables the toolbar", "[plugin][viewport]")
{
    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    REQUIRE(processor.loadRoomPreset(RoomPresetId::LivingRoom).wasOk());
    NoWaveAudioProcessorEditor editor(processor);
    auto& viewport = editor.getViewport3D();
    auto& toolbar = viewport.getToolbar();
    REQUIRE(toolbar.getFurnitureSwitch().getToggleState());
    viewport.setEditMode(true);
    REQUIRE(viewport.isEditMode());

    toolbar.getFurnitureSwitch().setToggleState(false, juce::sendNotificationSync);
    auto view = processor.getRoomView();
    CHECK(view.editable);
    CHECK_FALSE(view.furnishingEnabled);
    CHECK(viewport.getShownRoomGeneration() == view.generation);
    CHECK_FALSE(toolbar.getFurnitureSwitch().getToggleState());
    CHECK_FALSE(viewport.isEditMode());                // nothing to edit
    CHECK_FALSE(toolbar.getEditButton().isEnabled());

    toolbar.getFurnitureSwitch().setToggleState(true, juce::sendNotificationSync);
    view = processor.getRoomView();
    CHECK(view.furnishingEnabled);
    CHECK(toolbar.getEditButton().isEnabled());

    SECTION("a room file: every control disabled, the tooltip says why, no edit mode")
    {
        auto mesh = std::make_shared<nowave::RoomMesh>(*processor.getRoomMesh());
        processor.setRoomMesh(std::move(mesh), "file", "p407-room.obj");
        viewport.refresh(); // the poller does the same within 50 ms
        CHECK_FALSE(processor.getRoomView().editable);
        CHECK_FALSE(toolbar.getFurnitureSwitch().isEnabled());
        CHECK_FALSE(toolbar.getEditButton().isEnabled());
        CHECK_FALSE(toolbar.getResetButton().isEnabled());
        CHECK_FALSE(toolbar.getAddButton().isEnabled());
        const juce::String reason = nowave::toolbarTooltip(nowave::RoomEditBlock::roomFile);
        CHECK(toolbar.getFurnitureSwitch().getTooltip() == reason);
        CHECK(toolbar.getEditButton().getTooltip() == reason);
        CHECK(toolbar.getAddButton().getTooltip() == reason);
        CHECK(toolbar.getResetButton().getTooltip() == reason);
        viewport.setEditMode(true);
        CHECK_FALSE(viewport.isEditMode());
    }
}

// ---------------------------------------------------------------------------------------------
// P5-11: adding furniture (toolbar "Add...", FurniturePicker, placement, clamping), the toolbar's
// tooltip from RoomView::block (P4-11-E1) and the toolbar in a narrow view.

namespace
{
using nowave::FurniturePicker;
using nowave::RoomEditBlock;

/** The four controls of the toolbar. */
std::vector<juce::Button*> toolbarControls(nowave::ViewportToolbar& toolbar)
{
    return { &toolbar.getFurnitureSwitch(), &toolbar.getEditButton(), &toolbar.getAddButton(), &toolbar.getResetButton() };
}

/** Width of `text` in `font` (as the look and feel measures it). */
float widthOf(const juce::Font& font, const juce::String& text)
{
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(font, text, 0.0f, 0.0f);
    return glyphs.getBoundingBox(0, -1, true).getWidth();
}

/** True if the label of `button` fits: a text button keeps 8 px left and right, a switch 4 + 28 + 8 in front. */
bool labelFits(juce::Button& button)
{
    if (auto* text = dynamic_cast<juce::TextButton*>(&button))
    {
        const juce::Font font = button.getLookAndFeel().getTextButtonFont(*text, button.getHeight());
        return widthOf(font, button.getButtonText()) + 16.0f <= static_cast<float>(button.getWidth());
    }
    const juce::Font font = nowave::typography::text(nowave::token::sizeCallout);
    return 4.0f + 28.0f + 8.0f + widthOf(font, button.getButtonText()) <= static_cast<float>(button.getWidth());
}

/** The picker the toolbar presents ("Add..." without a desktop window). */
struct PickerCatcher
{
    std::unique_ptr<FurniturePicker> picker;
    juce::Rectangle<int> screenArea;
    int presented = 0;

    explicit PickerCatcher(nowave::ViewportToolbar& toolbar)
    {
        toolbar.presentPicker = [this](std::unique_ptr<FurniturePicker> p, juce::Rectangle<int> area)
        {
            picker = std::move(p);
            screenArea = area;
            ++presented;
        };
    }
};

/** The pieces of `view` that `before` does not have. */
std::vector<nowave::FurnitureInstance> newPieces(const nowave::RoomView& before, const nowave::RoomView& after)
{
    std::vector<nowave::FurnitureInstance> result;
    if (after.furniture == nullptr)
        return result;
    for (const auto& piece : *after.furniture)
        if (pieceById(before, piece.id) == nullptr)
            result.push_back(piece);
    return result;
}

/** The floor point of the room box the camera looks at from `eye` (the target of lookAtPose). */
glm::vec3 floorPoint(const nowave::BoundingBox& room, float x, float z)
{
    return { x, room.min.y, z };
}

/** catalog.json of this checkout: item key -> "name" (the source the picker's names come from). */
std::map<std::string, juce::String> catalogueNames()
{
    const auto path = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "core" / "resources"
                      / "furniture" / "catalog.json";
    std::ifstream file(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::map<std::string, juce::String> names;
    const juce::var catalogue = juce::JSON::parse(juce::String::fromUTF8(text.data(), static_cast<int>(text.size())));
    if (const auto* items = catalogue["items"].getArray())
        for (const auto& item : *items)
            names[item["key"].toString().toStdString()] = item["name"].toString();
    return names;
}
} // namespace

TEST_CASE("Viewport toolbar: the tooltip says why the furniture cannot be changed (P4-11-E1)", "[plugin][viewport]")
{
    using nowave::toolbarTooltip;
    CHECK(toolbarTooltip(RoomEditBlock::none).isEmpty());
    const juce::String noRoom = toolbarTooltip(RoomEditBlock::noRoom);
    const juce::String file = toolbarTooltip(RoomEditBlock::roomFile);
    const juce::String mesh = toolbarTooltip(RoomEditBlock::notEditableSource);
    CHECK(noRoom.isNotEmpty());
    CHECK(file.isNotEmpty());
    CHECK(mesh.isNotEmpty());
    CHECK(noRoom != file);
    CHECK(noRoom != mesh);
    CHECK(file != mesh);
    // Only a room file is blamed on the room file (P4-11-E1: it used to be the text of every reason).
    CHECK(file.contains("room file"));
    CHECK_FALSE(noRoom.contains("room file"));
    CHECK_FALSE(mesh.contains("room file"));
    CHECK(noRoom.contains("No room"));
    CHECK(mesh.contains("without a scene"));

    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    NoWaveAudioProcessorEditor editor(processor);
    auto& viewport = editor.getViewport3D();
    auto& toolbar = viewport.getToolbar();
    const auto expectBlocked = [&toolbar](RoomEditBlock block)
    {
        CHECK(toolbar.getRoomBlock() == block);
        for (juce::Button* control : toolbarControls(toolbar))
        {
            INFO(control->getButtonText());
            CHECK_FALSE(control->isEnabled());
            CHECK(control->getTooltip() == toolbarTooltip(block));
        }
    };

    SECTION("no room")
    {
        viewport.refresh();
        expectBlocked(RoomEditBlock::noRoom);
    }
    SECTION("the room of a state that could not be built")
    {
        REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
        viewport.refresh();
        REQUIRE(toolbar.isRoomEditable());
        NoWaveAudioProcessor source;
        source.setRoomMesh(nullptr, "preset", "no_such_preset");
        juce::MemoryBlock state;
        source.getStateInformation(state);
        processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        viewport.refresh();
        expectBlocked(RoomEditBlock::noRoom);
    }
    SECTION("a mesh without a scene document")
    {
        nowave::plugintest::setUpStudio(processor);
        viewport.refresh();
        expectBlocked(RoomEditBlock::notEditableSource);
    }
    SECTION("a room file")
    {
        REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
        processor.setRoomMesh(std::make_shared<nowave::RoomMesh>(*processor.getRoomMesh()), "file", "p511-room.obj");
        viewport.refresh();
        expectBlocked(RoomEditBlock::roomFile);
    }
    SECTION("an editable room: the controls explain themselves, no reason text")
    {
        REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
        viewport.refresh();
        CHECK(toolbar.getRoomBlock() == RoomEditBlock::none);
        for (juce::Button* control : toolbarControls(toolbar))
        {
            INFO(control->getButtonText());
            CHECK(control->isEnabled());
            CHECK(control->getTooltip().isNotEmpty());
            for (const auto block : { RoomEditBlock::noRoom, RoomEditBlock::roomFile, RoomEditBlock::notEditableSource })
                CHECK(control->getTooltip() != toolbarTooltip(block));
        }
    }
}

TEST_CASE("Furniture picker: the 23 catalogue types in groups with their catalogue names; a click reports the key once",
          "[plugin][viewport]")
{
    const auto keys = nowave::furnitureItemKeys();
    REQUIRE(keys.size() == 23);
    const auto names = catalogueNames();
    REQUIRE(names.size() == 23);

    std::map<std::string, int> seen;
    const auto groups = FurniturePicker::groups();
    CHECK(groups.size() >= 2);
    for (const auto& group : groups)
    {
        INFO(group.title);
        CHECK(group.title.isNotEmpty());
        CHECK_FALSE(group.entries.empty());
        for (const auto& entry : group.entries)
        {
            ++seen[entry.item];
            INFO(entry.item);
            REQUIRE(names.count(entry.item) == 1);
            CHECK(entry.name == names.at(entry.item));
        }
    }
    CHECK(seen.size() == keys.size());
    for (std::string_view key : keys)
    {
        INFO(key);
        CHECK(seen[std::string(key)] == 1);
    }

    std::vector<std::string> picked;
    FurniturePicker picker([&picked](const std::string& item) { picked.push_back(item); });
    REQUIRE(picker.getNumButtons() == 23);
    CHECK(picker.getButton("no_such_item") == nullptr);
    std::vector<juce::Rectangle<int>> placed;
    for (std::string_view key : keys)
    {
        INFO(key);
        juce::Button* button = picker.getButton(key);
        REQUIRE(button != nullptr);
        CHECK(button->getButtonText() == names.at(std::string(key)));
        CHECK(button->getHeight() == nowave::token::controlHeightS);
        CHECK(picker.getLocalBounds().contains(button->getBounds()));
        CHECK(labelFits(*button)); // no name is cut
        for (const auto& other : placed)
            CHECK_FALSE(other.intersects(button->getBounds()));
        placed.push_back(button->getBounds());
    }

    REQUIRE(picker.getButton("sofa")->onClick != nullptr);
    picker.getButton("sofa")->onClick();
    picker.getButton("chair")->onClick(); // the box closes after the first pick: nothing more
    REQUIRE(picked.size() == 1);
    CHECK(picked[0] == "sofa");
}

TEST_CASE("Viewport Add: the picked piece stands where the view meets the floor, clamped into the room, selected in edit mode",
          "[plugin][viewport]")
{
    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
    NoWaveAudioProcessorEditor editor(processor);
    editor.setSize(1280, 800);
    auto& viewport = editor.getViewport3D();
    REQUIRE(viewport.isVisible());
    auto& toolbar = viewport.getToolbar();
    PickerCatcher catcher(toolbar);
    const nowave::RoomView start = processor.getRoomView();
    REQUIRE(start.editable);
    REQUIRE(start.furnishingEnabled);
    const nowave::BoundingBox room = start.mesh->bounds;
    const glm::vec3 centre = room.center();
    REQUIRE_FALSE(viewport.isEditMode());

    // "Add..." presents the picker for the button; a pick adds the piece.
    REQUIRE(toolbar.getAddButton().isEnabled());
    REQUIRE(toolbar.getAddButton().onClick != nullptr);
    const glm::vec3 target = floorPoint(room, centre.x + 0.4f, centre.z - 0.3f);
    const auto oblique = nowave::viewport::lookAtPose(target + glm::vec3(-1.0f, 1.6f, 2.0f), target);
    viewport.setCameraPose(oblique);
    toolbar.getAddButton().onClick();
    REQUIRE(catcher.presented == 1);
    REQUIRE(catcher.picker != nullptr);
    CHECK(catcher.picker->getNumButtons() == 23);
    CHECK(catcher.screenArea == toolbar.getAddButton().getScreenBounds());
    REQUIRE(catcher.picker->getButton("chair") != nullptr);
    catcher.picker->getButton("chair")->onClick();

    const nowave::RoomView added = processor.getRoomView();
    CHECK(added.generation != start.generation);
    const auto pieces = newPieces(start, added);
    REQUIRE(pieces.size() == 1);
    const nowave::FurnitureInstance chair = pieces[0];
    CHECK(chair.item == "chair");
    CHECK(chair.manual);
    CHECK(juce::String(chair.id).startsWith("chair-added-"));
    INFO("chair at " << chair.transform.position.x << ", " << chair.transform.position.z << ", target " << target.x << ", "
                     << target.z);
    CHECK(std::abs(chair.transform.position.x - target.x) < 0.01f); // the floor point in the middle of the view
    CHECK(std::abs(chair.transform.position.z - target.z) < 0.01f);
    CHECK(std::abs(chair.transform.position.y) < 0.001f);
    CHECK(std::abs(chair.transform.yawDegrees) < 0.001f);
    // Selected in edit mode, shown at once.
    CHECK(viewport.isEditMode());
    CHECK(viewport.getSelectedFurniture() == chair.id);
    CHECK(viewport.getShownRoomGeneration() == added.generation);
    // R acts on the new piece.
    REQUIRE(viewport.keyPressed(juce::KeyPress('r')));
    const nowave::FurnitureInstance* turned = pieceById(processor.getRoomView(), chair.id);
    REQUIRE(turned != nullptr);
    CHECK(std::abs(turned->transform.yawDegrees - 15.0f) < 0.01f);

    SECTION("the floor point lies outside the room: the piece is clamped to the wall")
    {
        const glm::vec3 outside = floorPoint(room, room.max.x + 3.0f, centre.z);
        viewport.setCameraPose(nowave::viewport::lookAtPose(glm::vec3(centre.x, room.max.y - 0.3f, centre.z), outside));
        const nowave::RoomView before = processor.getRoomView();
        REQUIRE(viewport.addFurniture("sofa").wasOk());
        const auto sofas = newPieces(before, processor.getRoomView());
        REQUIRE(sofas.size() == 1);
        const nowave::FurnitureInstance& sofa = sofas[0];
        CHECK(sofa.item == "sofa");
        REQUIRE(sofa.footprintHalfSize.x > 0.1f);
        INFO("sofa at x " << sofa.transform.position.x << ", half width " << sofa.footprintHalfSize.x << ", room max x "
                          << room.max.x);
        CHECK(std::abs(sofa.transform.position.x - (room.max.x - sofa.footprintHalfSize.x)) < 0.01f); // at the wall
        CHECK(sofa.transform.position.z - sofa.footprintHalfSize.y >= room.min.z - 0.001f);
        CHECK(sofa.transform.position.z + sofa.footprintHalfSize.y <= room.max.z + 0.001f);
        CHECK(viewport.getSelectedFurniture() == sofa.id);
    }
    SECTION("the middle of the view does not look down to the floor: the room centre")
    {
        viewport.setCameraPose({ centre, 0.0f, 30.0f, 65.0f }); // looking up
        const nowave::RoomView before = processor.getRoomView();
        REQUIRE(viewport.addFurniture("bench").wasOk());
        const auto benches = newPieces(before, processor.getRoomView());
        REQUIRE(benches.size() == 1);
        CHECK(std::abs(benches[0].transform.position.x - centre.x) < 0.01f);
        CHECK(std::abs(benches[0].transform.position.z - centre.z) < 0.01f);
        CHECK(viewport.getSelectedFurniture() == benches[0].id);
    }
    SECTION("furniture off: \"Add...\" is disabled and nothing is added")
    {
        toolbar.getFurnitureSwitch().setToggleState(false, juce::sendNotificationSync);
        const nowave::RoomView off = processor.getRoomView();
        REQUIRE_FALSE(off.furnishingEnabled);
        CHECK_FALSE(toolbar.getAddButton().isEnabled());
        toolbar.showFurniturePicker();
        CHECK(catcher.presented == 1); // no second picker
        const juce::Result result = viewport.addFurniture("chair");
        CHECK(result.failed());
        CHECK(processor.getRoomView().generation == off.generation);
    }
    SECTION("a room file: Add is refused with the toolbar's reason, nothing is added")
    {
        processor.setRoomMesh(std::make_shared<nowave::RoomMesh>(*processor.getRoomMesh()), "file", "p511-room.obj");
        viewport.refresh();
        const auto generation = processor.getRoomView().generation;
        CHECK_FALSE(toolbar.getAddButton().isEnabled());
        const juce::Result result = viewport.addFurniture("chair");
        CHECK(result.failed());
        CHECK(result.getErrorMessage() == nowave::toolbarTooltip(RoomEditBlock::roomFile));
        CHECK(processor.getRoomView().generation == generation);
        toolbar.showFurniturePicker();
        CHECK(catcher.presented == 1);
    }
    SECTION("a pick that comes after the room changed adds nothing")
    {
        toolbar.getAddButton().onClick();
        REQUIRE(catcher.presented == 2);
        REQUIRE(catcher.picker != nullptr);
        processor.setRoomMesh(std::make_shared<nowave::RoomMesh>(*processor.getRoomMesh()), "file", "p511-room.obj");
        viewport.refresh();
        const auto generation = processor.getRoomView().generation;
        catcher.picker->getButton("chair")->onClick();
        CHECK(processor.getRoomView().generation == generation);
    }
}

TEST_CASE("Viewport layout: the toolbar's labels fit and nothing in the top bar overlaps, from 320 px up", "[plugin][viewport]")
{
    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
    NoWaveAudioProcessorEditor editor(processor);
    auto& viewport = editor.getViewport3D();
    auto& toolbar = viewport.getToolbar();

    // The other controls of the top bar: the room name and "Change Room".
    juce::Component* roomName = nullptr;
    juce::Component* changeRoom = nullptr;
    for (auto* child : viewport.getChildren())
    {
        if (auto* label = dynamic_cast<juce::Label*>(child); label != nullptr && label->getText().startsWith("Room:"))
            roomName = child;
        if (auto* button = dynamic_cast<juce::TextButton*>(child); button != nullptr && button->getButtonText() == "Change Room")
            changeRoom = child;
    }
    REQUIRE(roomName != nullptr);
    REQUIRE(changeRoom != nullptr);

    for (const int width : { 320, 440, 520, 700, 920, 1600 })
    {
        INFO("viewport width " << width);
        viewport.setSize(width, 420);
        const auto inner = viewport.getLocalBounds().reduced(12);
        CHECK(inner.contains(toolbar.getBounds()));
        CHECK(inner.contains(changeRoom->getBounds()));
        CHECK(inner.contains(roomName->getBounds()));
        CHECK_FALSE(toolbar.getBounds().intersects(changeRoom->getBounds()));
        CHECK_FALSE(toolbar.getBounds().intersects(roomName->getBounds()));
        CHECK_FALSE(roomName->getBounds().intersects(changeRoom->getBounds()));
        CHECK(roomName->getWidth() >= 120);
        for (juce::Button* control : toolbarControls(toolbar))
        {
            INFO(control->getButtonText());
            CHECK(toolbar.getLocalBounds().contains(control->getBounds()));
            CHECK(control->getHeight() >= 24);
            CHECK(labelFits(*control));
        }
    }

    // The smallest editor (880 x 560, P5-Q3): the whole toolbar lies in the 3D view, also with an
    // open side panel (the narrowest view of that size).
    editor.setSize(880, 560);
    REQUIRE(viewport.isVisible());
    for (const bool panelOpen : { false, true })
    {
        INFO("side panel open: " << panelOpen);
        if (panelOpen)
        {
            editor.getSidePanels().openPanel("generator");
            REQUIRE(editor.getSidePanels().isPanelOpen());
        }
        INFO("viewport " << viewport.getWidth() << " x " << viewport.getHeight());
        CHECK(viewport.getLocalBounds().reduced(12).contains(toolbar.getBounds()));
        CHECK_FALSE(toolbar.getBounds().intersects(changeRoom->getBounds()));
        CHECK_FALSE(toolbar.getBounds().intersects(roomName->getBounds()));
    }
}

namespace
{
/** A furnished-on Studio without generated furniture: an added piece is the only one. */
void emptyFurnishedStudio(NoWaveAudioProcessor& processor)
{
    auto document = nowave::RoomPresets::sceneDocument(RoomPresetId::Studio);
    REQUIRE(document.ok());
    document.value->name = "Empty studio";
    document.value->furnishing.enabled = true;
    document.value->furnishing.style = "none";
    REQUIRE(processor.setRoomScene(*document.value).wasOk());
    REQUIRE(processor.getRoomView().furnishingEnabled);
}

/** The toolbar of `viewport` painted on --bg at `scale` (the toolbar itself is a translucent bar). */
juce::Image toolbarOnBackground(nowave::ViewportToolbar& toolbar, float scale)
{
    juce::Image image(juce::Image::ARGB, static_cast<int>(std::ceil(static_cast<float>(toolbar.getWidth() + 16) * scale)),
                      static_cast<int>(std::ceil(static_cast<float>(toolbar.getHeight() + 16) * scale)), true);
    juce::Graphics g(image);
    g.fillAll(juce::Colour(nowave::token::bg));
    g.addTransform(juce::AffineTransform::scale(scale).translated(8.0f * scale, 8.0f * scale));
    toolbar.paintEntireComponent(g, false);
    return image;
}
} // namespace

TEST_CASE("Furniture gallery: picker, toolbar states and the call-out box (entwurf/moebel-*.png)", "[.ui-gallery]")
{
    std::vector<std::string> picked;
    FurniturePicker picker([&picked](const std::string& item) { picked.push_back(item); });
    CHECK(nowave::plugintest::writeSnapshot(picker, "moebel-picker-1x", 1.0f).existsAsFile());
    CHECK(nowave::plugintest::writeSnapshot(picker, "moebel-picker-2x", 2.0f).existsAsFile());

    // Toolbar: furnished room, furniture off, room file (disabled), one image each at scale 2.
    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
    NoWaveAudioProcessorEditor editor(processor);
    editor.setSize(1280, 800);
    auto& viewport = editor.getViewport3D();
    auto& toolbar = viewport.getToolbar();
    CHECK(nowave::plugintest::writeSnapshot(toolbarOnBackground(toolbar, 2.0f), "moebel-toolbar-room").existsAsFile());
    toolbar.getFurnitureSwitch().setToggleState(false, juce::sendNotificationSync);
    CHECK(nowave::plugintest::writeSnapshot(toolbarOnBackground(toolbar, 2.0f), "moebel-toolbar-off").existsAsFile());
    processor.setRoomMesh(std::make_shared<nowave::RoomMesh>(*processor.getRoomMesh()), "file", "p511-room.obj");
    viewport.refresh();
    CHECK(nowave::plugintest::writeSnapshot(toolbarOnBackground(toolbar, 2.0f), "moebel-toolbar-file").existsAsFile());

#if NOWAVE_PLUGIN_TEST_CAN_PUMP
    // The real presenter: a CallOutBox on the desktop with the picker's look and feel; a pick closes
    // and deletes it.
    std::vector<std::string> fromBox;
    juce::Component::SafePointer<juce::CallOutBox> box = &FurniturePicker::launch(
        std::make_unique<FurniturePicker>([&fromBox](const std::string& item) { fromBox.push_back(item); }), { 400, 300, 60, 24 });
    REQUIRE(box != nullptr);
    CHECK(box->isOnDesktop());
    auto* content = dynamic_cast<FurniturePicker*>(box->getChildComponent(0));
    REQUIRE(content != nullptr);
    CHECK(&box->getLookAndFeel() == &content->getLookAndFeel());
    CHECK(&content->getLookAndFeel() != &editor.getLookAndFeel()); // its own, not the editor's
    CHECK(nowave::plugintest::writeSnapshot(*box, "moebel-callout", 2.0f).existsAsFile());
    REQUIRE(content->getButton("desk") != nullptr);
    content->getButton("desk")->onClick();
    REQUIRE(fromBox.size() == 1);
    CHECK(fromBox[0] == "desk");
    CHECK(nowave::plugintest::pumpMessagesUntil([&box] { return box == nullptr; }, 2000ms));
#endif
}


#if NOWAVE_PLUGIN_TEST_CAN_PUMP
namespace
{
/** Mean colour of the (2r+1)^2 pixels around `centre`. */
AreaStats statsAround(const juce::Image& image, juce::Point<int> centre, int r)
{
    return statsOf(image, juce::Rectangle<int>(centre.x - r, centre.y - r, 2 * r + 1, 2 * r + 1));
}

/** Pixel of world point `p` in a kCaptureWidth x kCaptureHeight capture with `pose`. */
juce::Point<int> pixelOf(const nowave::viewport::CameraPose& pose, glm::vec3 p)
{
    const glm::vec4 clip = nowave::viewport::viewProjection(pose, static_cast<float>(kCaptureWidth) / kCaptureHeight)
                           * glm::vec4(p, 1.0f);
    const float x = (clip.x / clip.w * 0.5f + 0.5f) * kCaptureWidth;
    const float y = (0.5f - clip.y / clip.w * 0.5f) * kCaptureHeight;
    return { static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)) };
}

// A closed 6 x 3 x 6 m box (front faces inwards, like the generator's rooms) far from the default
// sources and receivers: the wall towards +z is brick (textured), the other faces linoleum (flat).
constexpr float kBoxZ = -100.0f;

void addQuad(nowave::RoomMesh& mesh, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 inward, std::uint32_t material)
{
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
    for (const glm::vec3& corner : { a, b, c, d })
        mesh.vertices.push_back({ corner, inward });
    const bool counterClockwise = glm::dot(glm::cross(b - a, c - a), inward) > 0.0f; // seen from inside
    if (counterClockwise)
        mesh.triangles.insert(mesh.triangles.end(), { { base, base + 1, base + 2, material }, { base, base + 2, base + 3, material } });
    else
        mesh.triangles.insert(mesh.triangles.end(), { { base, base + 2, base + 1, material }, { base, base + 3, base + 2, material } });
}

std::shared_ptr<nowave::RoomMesh> boxRoom()
{
    auto mesh = std::make_shared<nowave::RoomMesh>();
    mesh->name = "gl box";
    for (const char* id : { "brick_rough", "linoleum" })
    {
        const auto* definition = nowave::MaterialLibrary::builtIn().find(id);
        REQUIRE(definition != nullptr);
        mesh->materials.push_back(definition->toAcoustic());
    }
    const float x0 = -3.0f, x1 = 3.0f, y0 = 0.0f, y1 = 3.0f, z0 = kBoxZ - 3.0f, z1 = kBoxZ + 3.0f;
    addQuad(*mesh, { x0, y1, z1 }, { x0, y0, z1 }, { x1, y0, z1 }, { x1, y1, z1 }, { 0, 0, -1 }, 0); // near wall (+z), brick
    addQuad(*mesh, { x0, y1, z0 }, { x0, y0, z0 }, { x1, y0, z0 }, { x1, y1, z0 }, { 0, 0, 1 }, 1);  // far wall, diagonal top left - bottom right
    addQuad(*mesh, { x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 }, { 0, 1, 0 }, 1);  // floor
    addQuad(*mesh, { x0, y1, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { x0, y1, z1 }, { 0, -1, 0 }, 1); // ceiling
    addQuad(*mesh, { x0, y0, z0 }, { x0, y1, z0 }, { x0, y1, z1 }, { x0, y0, z1 }, { 1, 0, 0 }, 1);  // left
    addQuad(*mesh, { x1, y0, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { x1, y0, z1 }, { -1, 0, 0 }, 1); // right
    mesh->recomputeBounds();
    return mesh;
}
} // namespace
#endif

TEST_CASE("Viewport GL: the room is opaque and from outside the walls facing the camera are culled (doll's house)", "[.gl]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    const auto room = boxRoom();
    REQUIRE(nowave::viewport::roomFacing(*room) == nowave::viewport::RoomFacing::Inward);
    GlScene scene(room, {});
    if (!scene.rendersFrames())
        SKIP("no OpenGL frame within 5 s in a window outside the screen (plan 3.6 K1)");

    // From outside, 5 m in front of the brick wall: it is culled, the far wall (linoleum, flat) shows.
    const nowave::viewport::CameraPose outside { glm::vec3(0.0f, 1.5f, kBoxZ + 8.0f), 0.0f, 0.0f, 65.0f };
    const juce::Image fromOutside = scene.captureFrom(outside);
    const glm::vec4 linoleum = nowave::viewport::TextureAssignment().look(room->materials[1]).tint;
    const juce::Colour expectedFarWall = expectedFlat(linoleum, glm::vec3(0.0f, 0.0f, 1.0f));
    // A point of the far wall away from its diagonal and edges (the wireframe).
    const juce::Point<int> farPoint = pixelOf(outside, glm::vec3(1.5f, 2.25f, kBoxZ - 3.0f));
    const AreaStats farWall = statsAround(fromOutside, farPoint, 3);
    INFO("far wall at " << farPoint.x << ", " << farPoint.y << ": mean " << farWall.mean.toDisplayString(false) << ", expected "
                        << expectedFarWall.toDisplayString(false) << ", luma deviation " << farWall.lumaDeviation);
    CHECK(farWall.lumaDeviation < 2.0);
    CHECK(isNear(farWall.mean, expectedFarWall, 4));

    // From inside, looking at the brick wall: its front shows (the textured brick).
    const nowave::viewport::CameraPose inside { glm::vec3(0.0f, 1.5f, kBoxZ - 1.0f), 180.0f, 0.0f, 65.0f };
    const juce::Image fromInside = scene.captureFrom(inside);
    // Away from the wall's diagonal (top left - bottom right, through x -1.5 at this height).
    const juce::Point<int> nearPoint = pixelOf(inside, glm::vec3(1.5f, 2.25f, kBoxZ + 3.0f));
    const AreaStats nearWall = statsAround(fromInside, nearPoint, 6);
    INFO("brick wall from inside at " << nearPoint.x << ", " << nearPoint.y << ": mean " << nearWall.mean.toDisplayString(false)
                                      << ", luma deviation " << nearWall.lumaDeviation);
    CHECK(nearWall.lumaDeviation > 4.0);
    CHECK_FALSE(isNear(nearWall.mean, juce::Colour(nowave::token::bg), 6));
#endif
}

TEST_CASE("Viewport GL: a piece of furniture is its model, not room texture, and the classroom draws in 16 ms", "[.gl]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    GlScene scene([](NoWaveAudioProcessor& p) { REQUIRE(p.loadRoomPreset(RoomPresetId::Classroom).wasOk()); }, {});
    if (!scene.rendersFrames())
        SKIP("no OpenGL frame within 5 s in a window outside the screen (plan 3.6 K1)");
    auto& viewport = scene.editor->getViewport3D();

    // The teacher's desk from above: the centre of the image is the middle of its top.
    const nowave::RoomView view = scene.processor.getRoomView();
    const nowave::FurnitureInstance* found = firstModelPiece(view, "teacher_desk");
    REQUIRE(found != nullptr);
    const nowave::FurnitureInstance desk = *found;
    const nowave::viewport::CameraPose above = cameraAbove(desk, 1.2f);
    const juce::Point<int> centre(kCaptureWidth / 2, kCaptureHeight / 2);
    const AreaStats withFurniture = statsAround(scene.captureFrom(above), centre, 4);

    // The top of the model: the tint of its highest upward face, lit from above, flat (no map).
    const nowave::viewport::ModelMesh* model = nowave::viewport::furnitureModel("teacher_desk");
    REQUIRE(model != nullptr);
    glm::vec4 topTint(0.0f);
    float topY = -1.0f;
    for (const auto& vertex : model->vertices)
        if (vertex.normal.y > 0.99f && vertex.position.y > topY)
        {
            topY = vertex.position.y;
            topTint = vertex.tint;
        }
    const juce::Colour expectedTop = expectedFlat(topTint, glm::vec3(0.0f, 1.0f, 0.0f));
    INFO("desk top: mean " << withFurniture.mean.toDisplayString(false) << ", expected " << expectedTop.toDisplayString(false)
                           << ", luma deviation " << withFurniture.lumaDeviation);
    CHECK(isNear(withFurniture.mean, expectedTop, 4));
    CHECK(withFurniture.lumaDeviation < 2.0);

    // Without furniture the same pixels show the floor.
    RoomEdit off;
    off.kind = RoomEdit::Kind::SetFurnishing;
    off.enabled = false;
    REQUIRE(scene.processor.editRoom(off).wasOk());
    viewport.refresh();
    const AreaStats withoutFurniture = statsAround(scene.captureFrom(above), centre, 4);
    INFO("without furniture: mean " << withoutFurniture.mean.toDisplayString(false));
    CHECK_FALSE(isNear(withoutFurniture.mean, withFurniture.mean, 6));

    // Frame time of the furnished classroom from the overview camera (plan P4-07: <= 16 ms, mean of
    // 60 frames; each capture is served in the next frame, so the interval is an upper bound).
    off.enabled = true;
    REQUIRE(scene.processor.editRoom(off).wasOk());
    viewport.refresh();
    viewport.setCameraPose(nowave::viewport::overviewCamera(view.mesh->bounds));
    REQUIRE(captureScene(viewport, 8, 8, 5000ms).has_value()); // the furnished room is uploaded
    constexpr int frames = 60;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i)
        REQUIRE(captureScene(viewport, 8, 8, 5000ms).has_value());
    const double interval = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / frames;
    WARN("classroom with models: " << interval << " ms per frame (capture interval, upper bound of the frame time)");
    CHECK(interval <= 16.0);
#endif
}

TEST_CASE("Viewport GL: an added piece is drawn as its model where the view meets the floor (P5-11)", "[.gl]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    GlScene scene(emptyFurnishedStudio, {});
    if (!scene.rendersFrames())
        SKIP("no OpenGL frame within 5 s in a window outside the screen (plan 3.6 K1)");
    auto& viewport = scene.editor->getViewport3D();
    const nowave::BoundingBox room = scene.processor.getRoomView().mesh->bounds;
    const glm::vec3 target = floorPoint(room, room.center().x + 0.3f, room.center().z + 0.2f);
    const auto above = nowave::viewport::lookAtPose(target + glm::vec3(0.0f, 2.4f, 0.01f), target);
    const juce::Point<int> centre(kCaptureWidth / 2, kCaptureHeight / 2);
    const AreaStats floor = statsAround(scene.captureFrom(above), centre, 4);

    viewport.setCameraPose(above);
    REQUIRE(viewport.addFurniture("dining_table").wasOk());
    const AreaStats table = statsAround(scene.captureFrom(above), centre, 4);

    // The top of the model: the tint of its highest upward face, lit from above, flat.
    const nowave::viewport::ModelMesh* model = nowave::viewport::furnitureModel("dining_table");
    REQUIRE(model != nullptr);
    glm::vec4 topTint(0.0f);
    float topY = -1.0f;
    for (const auto& vertex : model->vertices)
        if (vertex.normal.y > 0.99f && vertex.position.y > topY)
        {
            topY = vertex.position.y;
            topTint = vertex.tint;
        }
    const juce::Colour expectedTop = expectedFlat(topTint, glm::vec3(0.0f, 1.0f, 0.0f));
    INFO("floor " << floor.mean.toDisplayString(false) << ", table " << table.mean.toDisplayString(false) << ", expected "
                  << expectedTop.toDisplayString(false) << ", luma deviation " << table.lumaDeviation);
    CHECK(isNear(table.mean, expectedTop, 4));
    CHECK(table.lumaDeviation < 2.0);
    CHECK_FALSE(isNear(table.mean, floor.mean, 6));
#endif
}

TEST_CASE("Furniture design images: the editor after Add, with the picker, narrow (entwurf/moebel-editor-*.png)", "[.moebel]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    // The whole editor as the UI harness composes it (P5-01): the 3D part captured offscreen, the
    // components on top; the picker (a desktop window) is drawn where its box would point at "Add...".
    struct Shot
    {
        juce::String name;
        int width, height;
        bool withPicker, panelOpen;
    };
    for (const Shot& shot : { Shot { "moebel-editor-added-1280x800", 1280, 800, false, false },
                              Shot { "moebel-editor-picker-1280x800", 1280, 800, true, false },
                              Shot { "moebel-editor-panel-880x560", 880, 560, false, true } })
    {
        CAPTURE(shot.name.toStdString());
        GlScene scene([](NoWaveAudioProcessor& p) { REQUIRE(p.loadRoomPreset(RoomPresetId::Studio).wasOk()); }, {});
        scene.editor->setSize(shot.width, shot.height);
        if (!scene.rendersFrames())
            SKIP("no OpenGL frame within 5 s in a window outside the screen (plan 3.6 K1)");
        if (shot.panelOpen)
            scene.editor->getSidePanels().openPanel("generator");
        auto& viewport = scene.editor->getViewport3D();
        const nowave::BoundingBox room = scene.processor.getRoomView().mesh->bounds;
        const auto overview = nowave::viewport::overviewCamera(room);
        viewport.setCameraPose(overview);
        if (!shot.withPicker)
            REQUIRE(viewport.addFurniture("armchair").wasOk()); // where the overview looks at the floor
        const auto area = viewport.getBoundsInParent();
        const auto scene3d = captureScene(viewport, area.getWidth(), area.getHeight(), 10000ms);
        REQUIRE(scene3d.has_value());
        juce::Image image = scene.editor->createComponentSnapshot(scene.editor->getLocalBounds(), true, 1.0f);
        {
            juce::Graphics g(image);
            g.drawImageAt(*scene3d, area.getX(), area.getY());
            g.drawImageAt(viewport.createComponentSnapshot(viewport.getLocalBounds(), true, 1.0f), area.getX(), area.getY());
            if (shot.withPicker)
            {
                FurniturePicker picker([](const std::string&) {});
                const auto add = scene.editor->getLocalArea(&viewport.getToolbar(), viewport.getToolbar().getAddButton().getBounds());
                const int x = juce::jlimit(0, image.getWidth() - picker.getWidth(), add.getCentreX() - picker.getWidth() / 2);
                g.drawImageAt(picker.createComponentSnapshot(picker.getLocalBounds(), true, 1.0f), x, add.getBottom() + 12);
            }
        }
        CHECK(nowave::plugintest::writeSnapshot(image, shot.name).existsAsFile());
    }
#endif
}
