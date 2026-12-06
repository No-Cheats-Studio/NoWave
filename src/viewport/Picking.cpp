#include "viewport/Picking.h"

#include "viewport/ModelCatalog.h"

#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace nowave::viewport
{
namespace
{
constexpr float kParallelEpsilon = 1e-6f;

bool finite(glm::vec3 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

/** The ray in the local frame of the piece (origin at its footprint centre on the floor, no yaw). */
Ray toLocal(const Ray& ray, const FurnitureTransform& t) noexcept
{
    // Inverse of the generator's rotation: world = pos + (x c + z s, y, -x s + z c).
    const float yaw = glm::radians(t.yawDegrees);
    const float c = std::cos(yaw), s = std::sin(yaw);
    const auto rotateBack = [&](glm::vec3 v) { return glm::vec3(v.x * c - v.z * s, v.y, v.x * s + v.z * c); };
    return { rotateBack(ray.origin - t.position), rotateBack(ray.direction) };
}

/** Entry distance of the ray into the box [lo, hi], or nothing (slab test; inside counts as 0). */
std::optional<float> hitBox(const Ray& ray, glm::vec3 lo, glm::vec3 hi) noexcept
{
    float tMin = 0.0f, tMax = std::numeric_limits<float>::max();
    for (int axis = 0; axis < 3; ++axis)
    {
        const float o = ray.origin[axis], d = ray.direction[axis];
        if (std::abs(d) < kParallelEpsilon)
        {
            if (o < lo[axis] || o > hi[axis])
                return std::nullopt;
            continue;
        }
        float t0 = (lo[axis] - o) / d, t1 = (hi[axis] - o) / d;
        if (t0 > t1)
            std::swap(t0, t1);
        tMin = std::max(tMin, t0);
        tMax = std::min(tMax, t1);
        if (tMin > tMax)
            return std::nullopt;
    }
    return tMin;
}
} // namespace

std::optional<std::size_t> pickFurniture(const Ray& ray, std::span<const FurnitureInstance> furniture)
{
    if (!finite(ray.origin) || !finite(ray.direction) || glm::dot(ray.direction, ray.direction) <= 0.0f)
        return std::nullopt;
    std::optional<std::size_t> best;
    float bestT = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < furniture.size(); ++i)
    {
        const FurnitureInstance& piece = furniture[i];
        if (!(piece.height > 0.0f) || !(piece.footprintHalfSize.x > 0.0f) || !(piece.footprintHalfSize.y > 0.0f))
            continue;
        const Ray local = toLocal(ray, piece.transform);
        const std::optional<float> t = hitBox(local, { -piece.footprintHalfSize.x, 0.0f, -piece.footprintHalfSize.y },
                                              { piece.footprintHalfSize.x, piece.height, piece.footprintHalfSize.y });
        if (t && *t < bestT)
        {
            bestT = *t;
            best = i;
        }
    }
    return best;
}

FurnitureTransform dragOnFloor(const Ray& ray, const FurnitureInstance& piece, glm::vec2 grabOffset,
                               const BoundingBox& room)
{
    if (!finite(ray.origin) || !finite(ray.direction) || !std::isfinite(grabOffset.x) || !std::isfinite(grabOffset.y)
        || std::abs(ray.direction.y) < kParallelEpsilon)
        return piece.transform;
    const float t = (piece.transform.position.y - ray.origin.y) / ray.direction.y;
    if (!(t >= 0.0f))
        return piece.transform; // the plane is behind the ray
    const glm::vec3 hit = ray.origin + t * ray.direction;
    FurnitureTransform result = piece.transform;
    result.position.x = hit.x - grabOffset.x;
    result.position.z = hit.z - grabOffset.y;
    return clampIntoRoom(piece, result, room);
}

FurnitureTransform clampIntoRoom(const FurnitureInstance& piece, FurnitureTransform transform,
                                 const BoundingBox& room)
{
    if (!std::isfinite(transform.yawDegrees))
        return transform;
    const float yaw = glm::radians(transform.yawDegrees);
    const float c = std::abs(std::cos(yaw)), s = std::abs(std::sin(yaw));
    const float reachX = c * piece.footprintHalfSize.x + s * piece.footprintHalfSize.y;
    const float reachZ = s * piece.footprintHalfSize.x + c * piece.footprintHalfSize.y;
    const auto clampInside = [](float v, float lo, float hi, float reach) {
        return hi - lo <= 2.0f * reach ? 0.5f * (lo + hi) : std::clamp(v, lo + reach, hi - reach);
    };
    transform.position.x = clampInside(transform.position.x, room.min.x, room.max.x, reachX);
    transform.position.z = clampInside(transform.position.z, room.min.z, room.max.z, reachZ);
    return transform;
}

std::vector<EmitterHull> emitterHulls(std::span<const DrawVertex> models, std::span<const Placement> placements)
{
    std::vector<EmitterHull> hulls;
    hulls.reserve(placements.size());
    std::size_t next = 0;
    for (const Placement& placement : placements)
    {
        const ModelMesh* mesh = modelForKey(placement.model);
        if (mesh == nullptr || next + mesh->vertices.size() > models.size() || mesh->vertices.empty())
            return {};
        EmitterHull hull;
        hull.first = next;
        hull.count = mesh->vertices.size();
        hull.anchor = glm::vec3(placement.transform * glm::vec4(mesh->anchor, 1.0f));
        hull.min = glm::vec3(std::numeric_limits<float>::max());
        hull.max = glm::vec3(std::numeric_limits<float>::lowest());
        for (std::size_t i = next; i < next + hull.count; ++i)
        {
            hull.min = glm::min(hull.min, models[i].position);
            hull.max = glm::max(hull.max, models[i].position);
        }
        hulls.push_back(hull);
        next += hull.count;
    }
    if (next != models.size())
        return {};
    return hulls;
}

float emitterScale(const EmitterHull& hull, glm::vec3 eye, float fovDeg, float viewportHeightPx, float minPx) noexcept
{
    const glm::vec3 size = hull.max - hull.min;
    const float edge = std::max({ size.x, size.y, size.z });
    const glm::vec3 centre = 0.5f * (hull.min + hull.max);
    const float distance = glm::length(eye - centre);
    const float tanHalf = std::tan(glm::radians(fovDeg) * 0.5f);
    if (!(edge > 0.0f) || !(distance > 0.0f) || !(tanHalf > 0.0f) || !(viewportHeightPx > 0.0f) || !(minPx > 0.0f)
        || !std::isfinite(edge) || !std::isfinite(distance) || !std::isfinite(tanHalf))
        return 1.0f;
    const bool inside = eye.x >= hull.min.x && eye.x <= hull.max.x && eye.y >= hull.min.y && eye.y <= hull.max.y
                        && eye.z >= hull.min.z && eye.z <= hull.max.z;
    if (inside)
        return 1.0f;
    const float pixels = edge * (viewportHeightPx / (2.0f * tanHalf)) / distance;
    return pixels >= minPx ? 1.0f : std::min(minPx / pixels, kMaxEmitterScale);
}

glm::mat4 emitterEnlargement(const EmitterHull& hull, float scale) noexcept
{
    return glm::translate(glm::mat4(1.0f), hull.anchor) * glm::scale(glm::mat4(1.0f), glm::vec3(scale))
           * glm::translate(glm::mat4(1.0f), -hull.anchor);
}

std::optional<std::size_t> pickEmitter(const Ray& ray, std::span<const EmitterHull> hulls, const CameraPose& view,
                                       float viewportHeightPx, float minPx)
{
    if (!finite(ray.origin) || !finite(ray.direction) || glm::dot(ray.direction, ray.direction) <= 0.0f)
        return std::nullopt;
    std::optional<std::size_t> best;
    float bestT = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < hulls.size(); ++i)
    {
        const EmitterHull& hull = hulls[i];
        const float scale = emitterScale(hull, view.position, view.fovDeg, viewportHeightPx, minPx);
        // The enlargement is a scale about the anchor, so the box scales the same way.
        const glm::vec3 lo = hull.anchor + (hull.min - hull.anchor) * scale;
        const glm::vec3 hi = hull.anchor + (hull.max - hull.anchor) * scale;
        const std::optional<float> t = hitBox(ray, lo, hi);
        if (t && *t < bestT)
        {
            bestT = *t;
            best = i;
        }
    }
    return best;
}
} // namespace nowave::viewport
