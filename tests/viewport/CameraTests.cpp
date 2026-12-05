// The viewport camera (src/viewport/Camera.h, P4-01): the matrix equals the former inline
// calculation of Viewport3DComponent::renderOpenGL, pick rays are consistent with it, and the fixed
// screenshot cameras see the room.

#include "viewport/Camera.h"

#include <nowave/generator/RoomPresets.h>

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace
{
using nowave::viewport::CameraPose;

/** The calculation of Viewport3DComponent::renderOpenGL before P4-01 (git show e220224), verbatim. */
glm::mat4 formerInlineViewProjection(const CameraPose& pose, float aspect)
{
    const glm::mat4 proj = glm::perspective(glm::radians(65.0f), aspect, 0.05f, 200.0f);

    const float yawRad = glm::radians(pose.yawDeg);
    const float pitchRad = glm::radians(pose.pitchDeg);
    const glm::vec3 forward(
        std::cos(pitchRad) * std::sin(yawRad),
        std::sin(pitchRad),
        -std::cos(pitchRad) * std::cos(yawRad));

    const glm::vec3 cameraPos = pose.position;
    const glm::mat4 view = glm::lookAt(cameraPos, cameraPos + forward, glm::vec3(0.0f, 1.0f, 0.0f));
    return proj * view;
}

/** Largest element difference, relative to max(1, |expected|). */
float largestDifference(const glm::mat4& actual, const glm::mat4& expected)
{
    float largest = 0.0f;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            largest = std::max(largest, std::abs(actual[c][r] - expected[c][r]) / std::max(1.0f, std::abs(expected[c][r])));
    return largest;
}

/** Clip-space position of a world point. */
glm::vec4 clipOf(const CameraPose& pose, float aspect, glm::vec3 point)
{
    return nowave::viewport::viewProjection(pose, aspect) * glm::vec4(point, 1.0f);
}

std::vector<CameraPose> samplePoses()
{
    std::vector<CameraPose> poses;
    const std::array<glm::vec3, 3> positions { glm::vec3(0.0f, 1.5f, 0.0f), glm::vec3(-3.2f, 0.4f, 7.9f),
                                               glm::vec3(12.0f, 6.5f, -18.0f) };
    const std::array<float, 7> yaws { 0.0f, 37.5f, -90.0f, 180.0f, 271.25f, -359.0f, 725.0f };
    const std::array<float, 7> pitches { 0.0f, 12.0f, -33.3f, 60.0f, -75.0f, 89.0f, -89.0f };
    for (const auto& position : positions)
        for (const float yaw : yaws)
            for (const float pitch : pitches)
                poses.push_back({ position, yaw, pitch, 65.0f });
    return poses;
}

constexpr std::array<float, 4> kAspects { 0.5f, 1.0f, 1.6f, 2.4f };
} // namespace

TEST_CASE("Camera matrix equals the former inline calculation of the viewport", "[viewport][camera]")
{
    for (const auto& pose : samplePoses())
        for (const float aspect : kAspects)
        {
            CAPTURE(pose.position.x, pose.position.y, pose.position.z, pose.yawDeg, pose.pitchDeg, aspect);
            CHECK(largestDifference(nowave::viewport::viewProjection(pose, aspect),
                                    formerInlineViewProjection(pose, aspect)) <= 1.0e-6f);
        }

    SECTION("a pose with the default field of view draws like the viewport did")
    {
        const CameraPose defaults;
        CHECK(defaults.fovDeg == 65.0f);
        CHECK(largestDifference(nowave::viewport::viewProjection(defaults, 1.6f),
                                formerInlineViewProjection(defaults, 1.6f)) <= 1.0e-6f);
    }

    SECTION("out-of-range input is clamped instead of producing NaN")
    {
        const CameraPose straightDown { glm::vec3(1.0f, 3.0f, 2.0f), 30.0f, -90.0f, 65.0f };
        const CameraPose zeroField { glm::vec3(0.0f), 0.0f, 0.0f, 0.0f };
        for (const auto& matrix : { nowave::viewport::viewProjection(straightDown, 1.6f),
                                    nowave::viewport::viewProjection(zeroField, 0.0f),
                                    nowave::viewport::viewProjection(CameraPose {}, -2.0f) })
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    CHECK(std::isfinite(matrix[c][r]));
    }
}

TEST_CASE("Camera ray through the image centre is the view direction and every ray projects back", "[viewport][camera]")
{
    const std::array<glm::vec2, 6> points { glm::vec2(0.0f), glm::vec2(1.0f, 1.0f), glm::vec2(-1.0f, 1.0f),
                                            glm::vec2(0.25f, -0.8f), glm::vec2(-0.6f, -0.05f),
                                            glm::vec2(0.999f, -0.999f) };
    for (const auto& pose : samplePoses())
        for (const float aspect : kAspects)
        {
            CAPTURE(pose.yawDeg, pose.pitchDeg, aspect);

            const auto centre = nowave::viewport::rayThrough(pose, aspect, glm::vec2(0.0f));
            CHECK(glm::length(centre.direction - nowave::viewport::forwardOf(pose)) <= 1.0e-6f);
            CHECK(centre.origin == pose.position);

            for (const auto& ndc : points)
            {
                CAPTURE(ndc.x, ndc.y);
                const auto ray = nowave::viewport::rayThrough(pose, aspect, ndc);
                CHECK(std::abs(glm::length(ray.direction) - 1.0f) <= 1.0e-5f);
                for (const float distance : { 0.5f, 4.0f, 40.0f })
                {
                    const glm::vec4 clip = clipOf(pose, aspect, ray.origin + ray.direction * distance);
                    REQUIRE(clip.w > 0.0f);
                    CHECK(std::abs(clip.x / clip.w - ndc.x) <= 1.0e-4f);
                    CHECK(std::abs(clip.y / clip.w - ndc.y) <= 1.0e-4f);
                }
            }
        }

    SECTION("lookAtPose looks at its target")
    {
        const glm::vec3 eye(2.0f, 1.7f, -3.0f);
        for (const auto& target : { glm::vec3(0.0f), glm::vec3(5.0f, 0.2f, 4.0f), glm::vec3(2.0f, 9.0f, -3.5f) })
        {
            const auto pose = nowave::viewport::lookAtPose(eye, target);
            CHECK(pose.position == eye);
            CHECK(glm::length(nowave::viewport::forwardOf(pose) - glm::normalize(target - eye)) <= 1.0e-5f);
        }
    }
}

TEST_CASE("Fixed screenshot cameras see the room centre of every preset", "[viewport][camera]")
{
    for (const auto& info : nowave::RoomPresets::getAll())
    {
        CAPTURE(info.key);
        const auto mesh = nowave::RoomPresets::createMesh(info.id);
        REQUIRE(mesh != nullptr);
        const auto& bounds = mesh->bounds;
        const glm::vec3 centre = bounds.center();

        SECTION("overview: centre in the middle of the image, the whole room inside it")
        {
            const auto pose = nowave::viewport::overviewCamera(bounds);
            CHECK(pose.position.y >= bounds.min.y + 1.2f * bounds.size().y - 1.0e-3f);
            for (const float aspect : { 1.0f, 1.6f })
            {
                const glm::vec4 clip = clipOf(pose, aspect, centre);
                REQUIRE(clip.w > 0.0f);
                CHECK(std::abs(clip.x / clip.w) <= 1.0e-3f);
                CHECK(std::abs(clip.y / clip.w) <= 1.0e-3f);
                for (int corner = 0; corner < 8; ++corner)
                {
                    const glm::vec3 point((corner & 1) ? bounds.max.x : bounds.min.x,
                                          (corner & 2) ? bounds.max.y : bounds.min.y,
                                          (corner & 4) ? bounds.max.z : bounds.min.z);
                    const glm::vec4 c = clipOf(pose, aspect, point);
                    CAPTURE(corner, aspect);
                    REQUIRE(c.w > 0.0f);
                    CHECK(std::abs(c.x / c.w) <= 1.0f);
                    CHECK(std::abs(c.y / c.w) <= 1.0f);
                }
            }
        }

        SECTION("listener: inside the room, behind the receiver, centre in the middle of the image")
        {
            // A receiver between the centre and a wall, at ear height.
            const glm::vec3 receiver(glm::mix(centre.x, bounds.min.x, 0.5f), bounds.min.y + 1.2f,
                                     glm::mix(centre.z, bounds.max.z, 0.5f));
            const auto pose = nowave::viewport::listenerCamera(bounds, receiver);
            CHECK(pose.position.x >= bounds.min.x);
            CHECK(pose.position.x <= bounds.max.x);
            CHECK(pose.position.y >= bounds.min.y);
            CHECK(pose.position.y <= bounds.max.y);
            CHECK(pose.position.z >= bounds.min.z);
            CHECK(pose.position.z <= bounds.max.z);

            const glm::vec4 clip = clipOf(pose, 1.6f, centre);
            REQUIRE(clip.w > 0.0f);
            CHECK(std::abs(clip.x / clip.w) <= 1.0e-3f);
            CHECK(std::abs(clip.y / clip.w) <= 1.0e-3f);
            CHECK(clipOf(pose, 1.6f, receiver).w > 0.0f); // the receiver is in front of the camera
        }
    }

    SECTION("an empty box and a receiver on the centre give usable poses")
    {
        const nowave::BoundingBox empty;
        const auto overview = nowave::viewport::overviewCamera(empty);
        CHECK(glm::length(overview.position - empty.center()) >= 1.0f - 1.0e-4f);
        const auto listener = nowave::viewport::listenerCamera(empty, empty.center());
        CHECK(std::isfinite(listener.yawDeg));
        CHECK(std::isfinite(listener.pitchDeg));
        CHECK(listener.position == empty.center());
    }
}
