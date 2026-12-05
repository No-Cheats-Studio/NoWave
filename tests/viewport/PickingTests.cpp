// Tests of src/viewport/Picking.h (phase-4 plan 3.2/3.3, P4-06a): hit and miss, nearest wins, a
// turned piece, a piece above the floor, rays from the real camera, dragging on the floor, the
// clamp at the walls and turning at a wall (clampIntoRoom, R5-N5).

#include "viewport/Camera.h"
#include "viewport/Picking.h"

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <cmath>
#include <vector>

namespace
{
using namespace nowave;
using namespace nowave::viewport;

FurnitureInstance piece(glm::vec3 position, float yaw, glm::vec2 half, float height)
{
    FurnitureInstance f;
    f.id = "x-1";
    f.item = "sofa";
    f.transform.position = position;
    f.transform.yawDegrees = yaw;
    f.footprintHalfSize = half;
    f.height = height;
    return f;
}

Ray down(float x, float z, float fromY = 5.0f)
{
    return { { x, fromY, z }, { 0.0f, -1.0f, 0.0f } };
}

const BoundingBox kRoom { { -3.0f, 0.0f, -2.0f }, { 3.0f, 3.0f, 2.0f } };
} // namespace

TEST_CASE("Picking: hit, miss and a ray that points away", "[viewport][picking]")
{
    const std::vector<FurnitureInstance> f { piece({ 1.0f, 0.0f, 1.0f }, 0.0f, { 0.5f, 0.5f }, 1.0f) };
    CHECK(pickFurniture(down(1.0f, 1.0f), f) == 0);
    CHECK(pickFurniture(down(1.4f, 0.6f), f) == 0);
    CHECK_FALSE(pickFurniture(down(1.6f, 1.0f), f).has_value());
    CHECK_FALSE(pickFurniture(down(1.0f, 1.6f), f).has_value());
    CHECK_FALSE(pickFurniture(down(1.0f, 1.0f, -1.0f), f).has_value());           // below, looking down
    CHECK_FALSE(pickFurniture({ { 1.0f, 5.0f, 1.0f }, { 0, 1, 0 } }, f).has_value()); // pointing up
    CHECK_FALSE(pickFurniture(down(1.0f, 1.0f), {}).has_value());
    CHECK_FALSE(pickFurniture({ { 1, 5, 1 }, { 0, 0, 0 } }, f).has_value());         // no direction
    // Sideways ray at head height of the piece; above the piece it misses.
    CHECK(pickFurniture({ { -5.0f, 0.5f, 1.0f }, { 1, 0, 0 } }, f) == 0);
    CHECK_FALSE(pickFurniture({ { -5.0f, 1.2f, 1.0f }, { 1, 0, 0 } }, f).has_value());
}

TEST_CASE("Picking: the nearest piece wins whatever the order", "[viewport][picking]")
{
    const FurnitureInstance low = piece({ 0.0f, 0.0f, 0.0f }, 0.0f, { 0.5f, 0.5f }, 0.4f);
    const FurnitureInstance high = piece({ 0.0f, 0.0f, 0.0f }, 0.0f, { 0.5f, 0.5f }, 1.5f);
    CHECK(pickFurniture(down(0, 0), std::vector { low, high }) == 1); // looking down: the higher one is nearer
    CHECK(pickFurniture(down(0, 0), std::vector { high, low }) == 0);
    const std::vector<FurnitureInstance> row { piece({ 0, 0, -3 }, 0, { 0.5f, 0.5f }, 1.0f),
                                               piece({ 0, 0, 0 }, 0, { 0.5f, 0.5f }, 1.0f) };
    const Ray along { { 0.0f, 0.5f, 5.0f }, { 0, 0, -1 } };
    CHECK(pickFurniture(along, row) == 1);
}

TEST_CASE("Picking: a turned piece, in the generator's rotation", "[viewport][picking]")
{
    // Long in x before the yaw. Yaw 90 turns the local x axis onto -z (like the stand-in mesh).
    const std::vector<FurnitureInstance> straight { piece({ 0, 0, 0 }, 0.0f, { 1.0f, 0.1f }, 1.0f) };
    const std::vector<FurnitureInstance> turned { piece({ 0, 0, 0 }, 90.0f, { 1.0f, 0.1f }, 1.0f) };
    CHECK(pickFurniture(down(0.8f, 0.0f), straight) == 0);
    CHECK_FALSE(pickFurniture(down(0.0f, 0.8f), straight).has_value());
    CHECK_FALSE(pickFurniture(down(0.8f, 0.0f), turned).has_value());
    CHECK(pickFurniture(down(0.0f, 0.8f), turned) == 0);
    CHECK(pickFurniture(down(0.0f, -0.8f), turned) == 0);
    // 45 degrees: the diagonal is inside, the corner of the unturned rectangle is not.
    const std::vector<FurnitureInstance> diagonal { piece({ 0, 0, 0 }, 45.0f, { 1.0f, 0.1f }, 1.0f) };
    CHECK(pickFurniture(down(0.6f, -0.6f), diagonal) == 0);
    CHECK_FALSE(pickFurniture(down(0.6f, 0.6f), diagonal).has_value());
    CHECK_FALSE(pickFurniture(down(0.9f, 0.1f), diagonal).has_value());
}

TEST_CASE("Picking: a piece above the floor and a ray through the real camera", "[viewport][picking]")
{
    const std::vector<FurnitureInstance> f { piece({ 1.0f, 0.5f, -1.0f }, 20.0f, { 0.4f, 0.3f }, 0.6f) };
    CHECK(pickFurniture(down(1.0f, -1.0f), f) == 0);
    CHECK_FALSE(pickFurniture({ { 1.0f, 0.3f, -5.0f }, { 0, 0, 1 } }, f).has_value()); // passes below it
    CHECK(pickFurniture({ { 1.0f, 0.8f, -5.0f }, { 0, 0, 1 } }, f) == 0);

    // The click on the screen: the camera looks at the middle of the piece, ndc (0, 0) hits it,
    // a point far to the side does not.
    const glm::vec3 centre { 1.0f, 0.8f, -1.0f };
    const CameraPose pose = lookAtPose({ -2.0f, 2.0f, 3.0f }, centre);
    CHECK(pickFurniture(rayThrough(pose, 16.0f / 10.0f, { 0.0f, 0.0f }), f) == 0);
    CHECK_FALSE(pickFurniture(rayThrough(pose, 16.0f / 10.0f, { 0.8f, 0.0f }), f).has_value());
}

TEST_CASE("Dragging: the piece follows the ray on its floor plane minus the grab offset", "[viewport][picking]")
{
    const FurnitureInstance p = piece({ 0.0f, 0.0f, 0.0f }, 30.0f, { 0.5f, 0.3f }, 1.0f);
    const FurnitureTransform t = dragOnFloor(down(1.0f, -0.5f), p, { 0.1f, -0.2f }, kRoom);
    CHECK(std::abs(t.position.x - 0.9f) < 1e-5f);
    CHECK(std::abs(t.position.z - (-0.3f)) < 1e-5f);
    CHECK(t.position.y == 0.0f);
    CHECK(t.yawDegrees == 30.0f);

    // A piece above the floor is dragged on its own height, from a sloped ray.
    const FurnitureInstance high = piece({ 0.0f, 0.4f, 0.0f }, 0.0f, { 0.3f, 0.3f }, 0.5f);
    const Ray slope { { 0.0f, 2.4f, 0.0f }, glm::normalize(glm::vec3(1.0f, -1.0f, 0.0f)) }; // hits y = 0.4 at x = 2
    const FurnitureTransform u = dragOnFloor(slope, high, { 0.0f, 0.0f }, kRoom);
    CHECK(std::abs(u.position.x - 2.0f) < 1e-4f);
    CHECK(std::abs(u.position.z) < 1e-4f);
    CHECK(u.position.y == 0.4f);
}

TEST_CASE("Dragging: clamped into the room minus the footprint of the turned piece", "[viewport][picking]")
{
    const FurnitureInstance p = piece({ 0.0f, 0.0f, 0.0f }, 90.0f, { 1.0f, 0.1f }, 1.0f); // long along z
    const FurnitureTransform far = dragOnFloor(down(50.0f, 50.0f), p, { 0, 0 }, kRoom);
    CHECK(std::abs(far.position.x - (3.0f - 0.1f)) < 1e-4f);
    CHECK(std::abs(far.position.z - (2.0f - 1.0f)) < 1e-4f);
    const FurnitureTransform near = dragOnFloor(down(-50.0f, -50.0f), p, { 0, 0 }, kRoom);
    CHECK(std::abs(near.position.x - (-3.0f + 0.1f)) < 1e-4f);
    CHECK(std::abs(near.position.z - (-2.0f + 1.0f)) < 1e-4f);
    // Inside the room nothing changes.
    const FurnitureTransform inside = dragOnFloor(down(1.0f, 0.5f), p, { 0, 0 }, kRoom);
    CHECK(std::abs(inside.position.x - 1.0f) < 1e-5f);
    CHECK(std::abs(inside.position.z - 0.5f) < 1e-5f);
    // A piece larger than the room is centred on it.
    const FurnitureInstance wide = piece({ 0, 0, 0 }, 0.0f, { 4.0f, 0.5f }, 1.0f);
    const FurnitureTransform centred = dragOnFloor(down(2.0f, 1.0f), wide, { 0, 0 }, kRoom);
    CHECK(std::abs(centred.position.x) < 1e-5f);
    CHECK(std::abs(centred.position.z - 1.0f) < 1e-5f);
}

TEST_CASE("Turning: the turned footprint is kept in the room box, y and yaw stay (R5-N5)", "[viewport][picking]")
{
    // Half 1.0 x 0.1, turned by 90 degrees (long along z), flat at the +x wall of kRoom (x up to 3).
    const FurnitureInstance p = piece({ 2.9f, 0.4f, 0.0f }, 90.0f, { 1.0f, 0.1f }, 1.0f);
    const auto reachX = [&](float yawDegrees) {
        const float yaw = glm::radians(yawDegrees);
        return std::abs(std::cos(yaw)) * 1.0f + std::abs(std::sin(yaw)) * 0.1f;
    };
    FurnitureTransform turned = p.transform;
    turned.yawDegrees = 45.0f; // reach 0.778 in x and z instead of 0.1 in x
    const FurnitureTransform kept = clampIntoRoom(p, turned, kRoom);
    CHECK(std::abs(kept.position.x - (3.0f - reachX(45.0f))) < 1e-4f); // not moved more than needed
    CHECK(kept.position.z == 0.0f);
    CHECK(kept.position.y == 0.4f);
    CHECK(kept.yawDegrees == 45.0f);
    // Turned by 90 degrees it reaches 1.0 along z: at z = 1.5 it is pushed back to 2 - 1.
    FurnitureTransform across = p.transform;
    across.position = { 0.0f, 0.0f, 1.5f };
    across.yawDegrees = 90.0f;
    const FurnitureTransform inZ = clampIntoRoom(p, across, kRoom);
    CHECK(std::abs(inZ.position.z - 1.0f) < 1e-4f);
    CHECK(std::abs(inZ.position.x) < 1e-6f);
    // Inside the room nothing changes; a footprint wider than the room is centred on that axis.
    FurnitureTransform middle = p.transform;
    middle.position = { 0.5f, 0.0f, -0.5f };
    middle.yawDegrees = 30.0f;
    const FurnitureTransform same = clampIntoRoom(p, middle, kRoom);
    CHECK(same.position == middle.position);
    const FurnitureInstance wide = piece({ 0, 0, 0 }, 0.0f, { 4.0f, 0.5f }, 1.0f);
    FurnitureTransform wideAt = wide.transform;
    wideAt.position = { 2.0f, 0.0f, 1.0f };
    const FurnitureTransform centred = clampIntoRoom(wide, wideAt, kRoom);
    CHECK(std::abs(centred.position.x) < 1e-6f);
    CHECK(std::abs(centred.position.z - 1.0f) < 1e-6f);
    // A yaw that is not a number keeps the transform.
    FurnitureTransform broken = p.transform;
    broken.position = { 50.0f, 0.0f, 0.0f };
    broken.yawDegrees = std::nanf("");
    CHECK(clampIntoRoom(p, broken, kRoom).position.x == 50.0f);
}

TEST_CASE("Dragging: a ray that cannot reach the floor plane keeps the transform", "[viewport][picking]")
{
    const FurnitureInstance p = piece({ 1.0f, 0.0f, 1.0f }, 15.0f, { 0.5f, 0.5f }, 1.0f);
    for (const Ray& ray : { Ray { { 0, 5, 0 }, { 1, 0, 0 } },        // parallel to the floor
                            Ray { { 0, 5, 0 }, { 0, 1, 0 } },        // plane behind the ray
                            Ray { { 0, 5, 0 }, { 0, 0, 0 } },        // no direction
                            Ray { { 0, std::nanf(""), 0 }, { 0, -1, 0 } } })
    {
        const FurnitureTransform t = dragOnFloor(ray, p, { 0, 0 }, kRoom);
        CHECK(t.position == p.transform.position);
        CHECK(t.yawDegrees == p.transform.yawDegrees);
    }
}
