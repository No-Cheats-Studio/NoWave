#include "viewport/Camera.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <cmath>

namespace nowave::viewport
{
namespace
{
constexpr glm::vec3 kWorldUp { 0.0f, 1.0f, 0.0f };

float clampedFovDeg(float fovDeg) noexcept
{
    return std::clamp(fovDeg, 1.0f, 170.0f);
}

float usableAspect(float aspect) noexcept
{
    return aspect > 0.0f && std::isfinite(aspect) ? aspect : 1.0f;
}

/** Clamps `value` into [lo + inset, hi - inset], or the middle if that interval is empty. */
float clampInside(float value, float lo, float hi, float inset) noexcept
{
    if (hi - lo <= 2.0f * inset)
        return 0.5f * (lo + hi);
    return std::clamp(value, lo + inset, hi - inset);
}
} // namespace

glm::vec3 forwardOf(const CameraPose& pose) noexcept
{
    // The formula of the phase-1 viewport (Viewport3DComponent::renderOpenGL until P4-01).
    const float yawRad = glm::radians(pose.yawDeg);
    const float pitchRad = glm::radians(std::clamp(pose.pitchDeg, -kMaxPitchDeg, kMaxPitchDeg));
    return { std::cos(pitchRad) * std::sin(yawRad),
             std::sin(pitchRad),
             -std::cos(pitchRad) * std::cos(yawRad) };
}

glm::mat4 viewProjection(const CameraPose& pose, float aspect) noexcept
{
    const glm::mat4 projection = glm::perspective(glm::radians(clampedFovDeg(pose.fovDeg)),
                                                  usableAspect(aspect), kNearPlaneM, kFarPlaneM);
    const glm::vec3 forward = forwardOf(pose);
    const glm::mat4 view = glm::lookAt(pose.position, pose.position + forward, kWorldUp);
    return projection * view;
}

Ray rayThrough(const CameraPose& pose, float aspect, glm::vec2 ndc) noexcept
{
    // The camera basis of glm::lookAt (right-handed): side = forward x up, up' = side x forward.
    // The forward is taken exactly as lookAt takes it in viewProjection(), as the difference of
    // the look-at target and the eye: the float rounding of position + forward shifts it by up to
    // half an ulp of the position, and near pitch +-90 deg the side vector amplifies that by
    // 1 / cos(pitch) (about 57x at 89 deg). With the analytic forward the rays missed the drawn
    // image by more than 1e-4 NDC at 22 m from the origin; with the same rounding they cannot.
    const glm::vec3 forward = glm::normalize((pose.position + forwardOf(pose)) - pose.position);
    const glm::vec3 side = glm::normalize(glm::cross(forward, kWorldUp));
    const glm::vec3 up = glm::cross(side, forward);
    const float tanHalf = std::tan(glm::radians(clampedFovDeg(pose.fovDeg)) * 0.5f);
    const glm::vec3 direction = forward + side * (ndc.x * tanHalf * usableAspect(aspect)) + up * (ndc.y * tanHalf);
    return { pose.position, glm::normalize(direction) };
}

CameraPose lookAtPose(glm::vec3 eye, glm::vec3 target, float fovDeg) noexcept
{
    glm::vec3 direction = target - eye;
    const float length = glm::length(direction);
    direction = length > 1.0e-6f ? direction / length : glm::vec3(0.0f, 0.0f, -1.0f);

    CameraPose pose;
    pose.position = eye;
    pose.yawDeg = glm::degrees(std::atan2(direction.x, -direction.z));
    pose.pitchDeg = glm::degrees(std::asin(std::clamp(direction.y, -1.0f, 1.0f)));
    pose.fovDeg = fovDeg;
    return pose;
}

CameraPose overviewCamera(const BoundingBox& bounds) noexcept
{
    const glm::vec3 centre = bounds.center();
    const glm::vec3 size = glm::max(bounds.size(), glm::vec3(0.0f));
    const glm::vec3 corner(bounds.max.x, bounds.min.y + 1.2f * size.y, bounds.max.z);

    glm::vec3 direction = corner - centre;
    const float cornerDistance = glm::length(direction);
    direction = cornerDistance > 1.0e-4f ? direction / cornerDistance : glm::normalize(glm::vec3(1.0f));

    const float radius = 0.5f * glm::length(size);
    const float fitDistance = radius / std::sin(glm::radians(kDefaultFovDeg) * 0.5f);
    const float distance = std::max({ cornerDistance, fitDistance, 1.0f });
    return lookAtPose(centre + direction * distance, centre);
}

CameraPose listenerCamera(const BoundingBox& bounds, glm::vec3 receiverPosition) noexcept
{
    constexpr float kBehindM = 0.6f;
    constexpr float kAboveM = 0.25f;
    constexpr float kInsetM = 0.1f;

    const glm::vec3 centre = bounds.center();
    glm::vec3 towardsCentre(centre.x - receiverPosition.x, 0.0f, centre.z - receiverPosition.z);
    const float horizontal = glm::length(towardsCentre);
    towardsCentre = horizontal > 0.1f ? towardsCentre / horizontal : glm::vec3(0.0f, 0.0f, -1.0f);

    glm::vec3 eye = receiverPosition - towardsCentre * kBehindM + glm::vec3(0.0f, kAboveM, 0.0f);
    eye.x = clampInside(eye.x, bounds.min.x, bounds.max.x, kInsetM);
    eye.y = clampInside(eye.y, bounds.min.y, bounds.max.y, kInsetM);
    eye.z = clampInside(eye.z, bounds.min.z, bounds.max.z, kInsetM);

    if (horizontal <= 0.1f)
        return lookAtPose(eye, eye + towardsCentre);
    return lookAtPose(eye, centre);
}
} // namespace nowave::viewport
