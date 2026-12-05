// The GL adapter of the viewport without a window (P4-01; P4-04 and P4-07 add to this file): the
// camera API of Viewport3DComponent and the contract of requestCapture() when no frame is rendered.
// GL drawing itself is tested by the hidden tests [.gl] and [.screenshot] (plan 3.6, command 8.5).

#include "MessagePump.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PluginTestSupport.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <memory>

namespace
{
using namespace std::chrono_literals;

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
