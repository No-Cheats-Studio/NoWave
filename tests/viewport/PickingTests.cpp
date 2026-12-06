// Tests of src/viewport/Picking.h (phase-4 plan 3.2/3.3, P4-06a): hit and miss, nearest wins, a
// turned piece, a piece above the floor, rays from the real camera, dragging on the floor, the
// clamp at the walls and turning at a wall (clampIntoRoom, R5-N5).

#include "viewport/Camera.h"
#include "viewport/EmitterModels.h"
#include "viewport/ModelCatalog.h"
#include "viewport/Picking.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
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

// ---- Sources and receivers: hulls, minimum size on the screen, picking (P5-12) ----

namespace
{
MultiSourceSetup emitterSetup(OutputType out, InputType in)
{
    MultiSourceSetup s;
    s.receiverAndMain.outputType = out;
    s.receiverAndMain.inputType = in;
    s.receiverAndMain.source = { { -2.0f, 1.6f, 0.5f }, 90.0f, 0.0f };
    s.receiverAndMain.receiver = { { 2.0f, 1.2f, -0.5f }, -90.0f, 0.0f };
    s.receiverAndMain.paSources[0] = { { -1.0f, 2.5f, 1.0f }, 30.0f, 0.0f };
    s.receiverAndMain.paSources[1] = { { 1.0f, 2.5f, 1.0f }, -30.0f, 0.0f };
    s.receiverAndMain.paReceivers[0] = { { 1.5f, 1.4f, -2.0f }, 180.0f, 0.0f };
    s.receiverAndMain.paReceivers[1] = { { 2.5f, 1.4f, -2.0f }, 180.0f, 0.0f };
    return s;
}

struct EmitterBatch
{
    std::vector<Placement> placements;
    DrawBatch batch;
    std::vector<EmitterHull> hulls;
};

EmitterBatch emitterBatch(const MultiSourceSetup& setup, float floorY = 0.0f)
{
    EmitterBatch e;
    e.placements = emitterPlacements(setup, floorY);
    e.batch = emitterDrawData(setup, floorY, EmitterColours {});
    e.hulls = emitterHulls(e.batch.vertices, e.placements);
    return e;
}

/** A view from `distance` metres in front of the point (looking along -z), 800 px high, 65 degrees. */
CameraPose viewFrom(glm::vec3 target, float distance)
{
    CameraPose pose;
    pose.position = target + glm::vec3(0.0f, 0.0f, distance);
    pose.yawDeg = 0.0f;
    pose.pitchDeg = 0.0f;
    pose.fovDeg = 65.0f;
    return pose;
}

constexpr float kViewportHeightPx = 800.0f;

/** Height on the screen in pixels of the largest edge of a hull scaled by `scale`, seen from `eye`. */
float screenPixels(const EmitterHull& hull, glm::vec3 eye, float fovDeg, float scale)
{
    const glm::vec3 size = hull.max - hull.min;
    const float edge = std::max({ size.x, size.y, size.z }) * scale;
    const float distance = glm::length(eye - 0.5f * (hull.min + hull.max));
    return edge * (kViewportHeightPx / (2.0f * std::tan(glm::radians(fovDeg) * 0.5f))) / distance;
}
} // namespace

TEST_CASE("Emitter hulls: one per model, vertex ranges that tile the batch, the point inside the box", "[viewport][picking]")
{
    for (const float floorY : { 0.0f, -0.4f })
    {
        const EmitterBatch pa = emitterBatch(emitterSetup(OutputType::PA, InputType::PA), floorY);
        REQUIRE(pa.hulls.size() == 4); // two tops, two microphone pairs
        REQUIRE(pa.hulls.size() == pa.placements.size());
        std::size_t next = 0;
        for (std::size_t i = 0; i < pa.hulls.size(); ++i)
        {
            const EmitterHull& h = pa.hulls[i];
            CAPTURE(i);
            CHECK(h.first == next);
            CHECK(h.count == modelForKey(pa.placements[i].model)->vertices.size());
            next += h.count;
            // The acoustic point is the pose of the emitter, inside the box; the foot is on the floor.
            CHECK(h.anchor.x >= h.min.x);
            CHECK(h.anchor.x <= h.max.x);
            CHECK(h.anchor.y > h.min.y);
            CHECK(h.anchor.y < h.max.y);
            CHECK(h.min.y == Catch::Approx(floorY).margin(1e-3));
            // Every vertex of the model lies in the box.
            for (std::size_t v = h.first; v < h.first + h.count; ++v)
            {
                CHECK(pa.batch.vertices[v].position.x >= h.min.x);
                CHECK(pa.batch.vertices[v].position.y <= h.max.y);
            }
        }
        CHECK(next == pa.batch.vertices.size());
    }
    const EmitterBatch vocal = emitterBatch(emitterSetup(OutputType::Vocal, InputType::Microphone));
    REQUIRE(vocal.hulls.size() == 2);
    CHECK(glm::length(vocal.hulls[0].anchor - glm::vec3(-2.0f, 1.6f, 0.5f)) < 1e-4f); // the source pose
    CHECK(glm::length(vocal.hulls[1].anchor - glm::vec3(2.0f, 1.2f, -0.5f)) < 1e-4f); // the receiver pose

    // A batch that does not belong to the placements gives nothing rather than wrong ranges.
    std::vector<DrawVertex> shorter(vocal.batch.vertices.begin(), vocal.batch.vertices.end() - 3);
    CHECK(emitterHulls(shorter, vocal.placements).empty());
    CHECK(emitterHulls({}, vocal.placements).empty());
    CHECK(emitterHulls(vocal.batch.vertices, {}).empty());
}

TEST_CASE("Emitter scale: 1 while the model is at least 18 px high, else just enough, never more than 20", "[viewport][picking]")
{
    const EmitterBatch vocal = emitterBatch(emitterSetup(OutputType::Vocal, InputType::Microphone));
    const EmitterHull& person = vocal.hulls[0];
    const glm::vec3 centre = 0.5f * (person.min + person.max);
    const float fov = 65.0f;

    // Near: far above 18 px, no change.
    CHECK(emitterScale(person, centre + glm::vec3(0.0f, 0.0f, 5.0f), fov, kViewportHeightPx) == 1.0f);

    // Far: the scaled model is exactly 18 px high; farther away the factor grows in proportion.
    float previous = 1.0f;
    for (const float distance : { 80.0f, 120.0f, 200.0f, 400.0f })
    {
        const glm::vec3 eye = centre + glm::vec3(0.0f, 0.0f, distance);
        CAPTURE(distance);
        const float scale = emitterScale(person, eye, fov, kViewportHeightPx);
        CHECK(scale >= previous);
        CHECK(scale > 1.0f);
        CHECK(screenPixels(person, eye, fov, scale) == Catch::Approx(kMinEmitterScreenPx).epsilon(1e-3));
        previous = scale;
    }
    // Device pixels: the same model needs twice the pixels on a 2x screen.
    const glm::vec3 far = centre + glm::vec3(0.0f, 0.0f, 120.0f);
    CHECK(emitterScale(person, far, fov, 2.0f * kViewportHeightPx, 2.0f * kMinEmitterScreenPx)
          == Catch::Approx(emitterScale(person, far, fov, kViewportHeightPx)).epsilon(1e-4));
    // The cap, and an eye inside the box, and input that cannot be a view.
    CHECK(emitterScale(person, centre + glm::vec3(0.0f, 0.0f, 1.0e6f), fov, kViewportHeightPx) == kMaxEmitterScale);
    CHECK(emitterScale(person, centre, fov, kViewportHeightPx) == 1.0f);
    CHECK(emitterScale(person, far, 0.0f, kViewportHeightPx) == 1.0f);
    CHECK(emitterScale(person, far, fov, 0.0f) == 1.0f);
    CHECK(emitterScale(person, far, fov, kViewportHeightPx, 0.0f) == 1.0f);
    CHECK(emitterScale(EmitterHull {}, far, fov, kViewportHeightPx) == 1.0f); // an empty box
    CHECK(emitterScale(person, glm::vec3(std::nanf("")), fov, kViewportHeightPx) == 1.0f);
}

TEST_CASE("Emitter enlargement grows about the acoustic point and is the box the picking uses", "[viewport][picking]")
{
    const EmitterBatch pa = emitterBatch(emitterSetup(OutputType::Vocal, InputType::Ears));
    const EmitterHull& head = pa.hulls[1]; // the dummy head
    const float scale = 2.5f;
    const glm::mat4 m = emitterEnlargement(head, scale);
    // The point stays where it is, the corners of the box move away from it by the factor.
    const glm::vec3 anchor = glm::vec3(m * glm::vec4(head.anchor, 1.0f));
    CHECK(glm::length(anchor - head.anchor) < 1e-4f);
    const glm::vec3 lo = glm::vec3(m * glm::vec4(head.min, 1.0f));
    const glm::vec3 hi = glm::vec3(m * glm::vec4(head.max, 1.0f));
    CHECK(glm::length(lo - (head.anchor + (head.min - head.anchor) * scale)) < 1e-4f);
    CHECK(glm::length(hi - (head.anchor + (head.max - head.anchor) * scale)) < 1e-4f);
    // Scale 1 is the identity.
    CHECK(glm::length(glm::vec3(emitterEnlargement(head, 1.0f) * glm::vec4(head.max, 1.0f)) - head.max) < 1e-5f);
}

TEST_CASE("Emitter picking: the enlarged hull hits where the model alone would be missed, near it is the model", "[viewport][picking]")
{
    const EmitterBatch vocal = emitterBatch(emitterSetup(OutputType::Vocal, InputType::Microphone));
    const EmitterHull& person = vocal.hulls[0];
    const glm::vec3 centre = 0.5f * (person.min + person.max);
    const float aside = 0.75f * (person.max.x - person.min.x); // 1.5 half widths: beside the model, outside its box

    // Far away (a large room's overview) the model is enlarged: about 3.5 times at 200 m, so the box
    // reaches past `aside`. The ray runs parallel to the view direction, aside the person.
    const CameraPose farView = viewFrom(centre, 200.0f);
    const Ray beside { farView.position + glm::vec3(aside, 0.0f, 0.0f), { 0.0f, 0.0f, -1.0f } };
    REQUIRE(emitterScale(person, farView.position, farView.fovDeg, kViewportHeightPx) > 2.5f);
    CHECK(pickEmitter(beside, vocal.hulls, farView, kViewportHeightPx) == 0);
    // Without the enlargement (minimum 0 px) the same ray misses the model.
    CHECK_FALSE(pickEmitter(beside, vocal.hulls, farView, kViewportHeightPx, 0.0f).has_value());
    // Straight at the point it hits either way.
    const Ray through { farView.position + glm::vec3(0.0f, person.anchor.y - centre.y, 0.0f), { 0.0f, 0.0f, -1.0f } };
    CHECK(pickEmitter(through, vocal.hulls, farView, kViewportHeightPx) == 0);
    CHECK(pickEmitter(through, vocal.hulls, farView, kViewportHeightPx, 0.0f) == 0);
    // Well beyond even the enlarged box: a miss.
    const Ray wide { farView.position + glm::vec3(10.0f, 0.0f, 0.0f), { 0.0f, 0.0f, -1.0f } };
    CHECK_FALSE(pickEmitter(wide, vocal.hulls, farView, kViewportHeightPx).has_value());

    // Near the model is large enough: the box is the model's own, the ray beside it misses.
    const CameraPose nearView = viewFrom(centre, 4.0f);
    const Ray nearBeside { nearView.position + glm::vec3(aside, 0.0f, 0.0f), { 0.0f, 0.0f, -1.0f } };
    CHECK_FALSE(pickEmitter(nearBeside, vocal.hulls, nearView, kViewportHeightPx).has_value());

    // Bad rays and no hulls.
    CHECK_FALSE(pickEmitter({ { 0, 0, 0 }, { 0, 0, 0 } }, vocal.hulls, farView, kViewportHeightPx).has_value());
    CHECK_FALSE(pickEmitter(beside, {}, farView, kViewportHeightPx).has_value());
}
