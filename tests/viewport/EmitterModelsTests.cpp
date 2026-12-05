// Tests of src/viewport/EmitterModels.h (phase-4 plan 3.2, P4-06a): number and kind of the
// placements for every combination of source and receiver type, the acoustic point on the anchor,
// the stand down to floorY, colour groups, orientation and inactive sidechains; since P4-07 the
// models fitted to the height of their point (only the stand changes length) and the draw data with
// the group colours.

#include "viewport/EmitterModels.h"
#include "viewport/ModelCatalog.h"

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace
{
using namespace nowave;
using namespace nowave::viewport;

constexpr float kTolM = 0.001f;

glm::vec3 anchorWorld(const Placement& p)
{
    const ModelMesh* mesh = modelForKey(p.model);
    REQUIRE(mesh != nullptr);
    return glm::vec3(p.transform * glm::vec4(mesh->anchor, 1.0f));
}

glm::vec3 footWorld(const Placement& p)
{
    const ModelMesh* mesh = modelForKey(p.model);
    return glm::vec3(p.transform * glm::vec4(mesh->anchor.x, 0.0f, mesh->anchor.z, 1.0f));
}

std::size_t count(const std::vector<Placement>& all, EmitterModel model, int group)
{
    return static_cast<std::size_t>(std::count_if(all.begin(), all.end(), [&](const Placement& p) {
        return p.model == emitterModelKey(model) && p.colourGroup == group;
    }));
}

constexpr std::array<EmitterModel, 6> kAllEmitterModels { EmitterModel::Person, EmitterModel::SpeakerBox,
                                                          EmitterModel::PaTopOnStand, EmitterModel::MicOnStand,
                                                          EmitterModel::DummyHead, EmitterModel::MicPair };

bool isWhite(const glm::vec4& tint)
{
    return tint == glm::vec4(1.0f);
}

/** Lowest and highest y of the group-coloured part (head, box, capsule) of a mesh. */
std::pair<float, float> groupPartRange(const ModelMesh& mesh)
{
    float low = 1e9f, high = -1e9f;
    for (const DrawVertex& v : mesh.vertices)
        if (isWhite(v.tint))
        {
            low = std::min(low, v.position.y);
            high = std::max(high, v.position.y);
        }
    return { low, high };
}

MultiSourceSetup setup(OutputType out, InputType in)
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
} // namespace

TEST_CASE("Emitter placements: number and kind for every source and receiver type", "[viewport][emitters]")
{
    struct Case
    {
        OutputType out;
        InputType in;
        EmitterModel source;
        std::size_t sources;
        EmitterModel receiver;
        std::size_t receivers;
    };
    const Case cases[] = {
        { OutputType::Vocal, InputType::Microphone, EmitterModel::Person, 1, EmitterModel::MicOnStand, 1 },
        { OutputType::Vocal, InputType::Ears, EmitterModel::Person, 1, EmitterModel::DummyHead, 1 },
        { OutputType::Vocal, InputType::PA, EmitterModel::Person, 1, EmitterModel::MicPair, 2 },
        { OutputType::SpeakerBox, InputType::Microphone, EmitterModel::SpeakerBox, 1, EmitterModel::MicOnStand, 1 },
        { OutputType::SpeakerBox, InputType::Ears, EmitterModel::SpeakerBox, 1, EmitterModel::DummyHead, 1 },
        { OutputType::SpeakerBox, InputType::PA, EmitterModel::SpeakerBox, 1, EmitterModel::MicPair, 2 },
        { OutputType::PA, InputType::Microphone, EmitterModel::PaTopOnStand, 2, EmitterModel::MicOnStand, 1 },
        { OutputType::PA, InputType::Ears, EmitterModel::PaTopOnStand, 2, EmitterModel::DummyHead, 1 },
        { OutputType::PA, InputType::PA, EmitterModel::PaTopOnStand, 2, EmitterModel::MicPair, 2 },
    };
    for (const Case& c : cases)
    {
        DYNAMIC_SECTION(static_cast<int>(c.out) << "/" << static_cast<int>(c.in))
        {
            const auto p = emitterPlacements(setup(c.out, c.in), 0.0f);
            CHECK(p.size() == c.sources + c.receivers);
            CHECK(count(p, c.source, 0) == c.sources);
            CHECK(count(p, c.receiver, kReceiverColourGroup) == c.receivers);
            for (const Placement& placement : p)
                CHECK(modelForKey(placement.model) != nullptr);
        }
    }
}

TEST_CASE("Emitter placements: the acoustic point lies on the anchor and the stand reaches floorY",
          "[viewport][emitters]")
{
    for (const float floorY : { 0.0f, -0.4f, 0.3f })
    {
        const MultiSourceSetup s = setup(OutputType::PA, InputType::PA);
        const auto p = emitterPlacements(s, floorY);
        REQUIRE(p.size() == 4);
        const EmitterPose expected[4] = { s.receiverAndMain.paSources[0], s.receiverAndMain.paSources[1],
                                          s.receiverAndMain.paReceivers[0], s.receiverAndMain.paReceivers[1] };
        for (std::size_t i = 0; i < 4; ++i)
        {
            const glm::vec3 a = anchorWorld(p[i]);
            CHECK(std::abs(a.x - expected[i].position.x) < kTolM);
            CHECK(std::abs(a.y - expected[i].position.y) < kTolM);
            CHECK(std::abs(a.z - expected[i].position.z) < kTolM);
            CHECK(std::abs(footWorld(p[i]).y - floorY) < kTolM);
        }
    }
    // Vocal, SpeakerBox centre, Microphone and Ears: single poses.
    const std::pair<OutputType, InputType> singles[] = { { OutputType::Vocal, InputType::Microphone },
                                                         { OutputType::SpeakerBox, InputType::Ears } };
    for (const auto& [out, in] : singles)
    {
        const MultiSourceSetup s = setup(out, in);
        const auto p = emitterPlacements(s, 0.0f);
        REQUIRE(p.size() == 2);
        CHECK(glm::distance(anchorWorld(p[0]), s.receiverAndMain.source.position) < kTolM);
        CHECK(glm::distance(anchorWorld(p[1]), s.receiverAndMain.receiver.position) < kTolM);
    }
}

TEST_CASE("Emitter placements: the model front points along the yaw of the pose", "[viewport][emitters]")
{
    for (const float yaw : { 0.0f, 90.0f, -90.0f, 180.0f, 33.0f, -127.0f })
    {
        MultiSourceSetup s = setup(OutputType::Vocal, InputType::Ears);
        s.receiverAndMain.source.yawDegrees = yaw;
        s.receiverAndMain.receiver.yawDegrees = yaw + 10.0f;
        const auto p = emitterPlacements(s, 0.0f);
        REQUIRE(p.size() == 2);
        const glm::vec3 front0 = glm::normalize(glm::vec3(p[0].transform * glm::vec4(0, 0, -1, 0)));
        const glm::vec3 front1 = glm::normalize(glm::vec3(p[1].transform * glm::vec4(0, 0, -1, 0)));
        CHECK(glm::distance(front0, directionFromYawPitch(yaw, 0.0f)) < 1e-4f);
        CHECK(glm::distance(front1, directionFromYawPitch(yaw + 10.0f, 0.0f)) < 1e-4f);
    }
}

TEST_CASE("Emitter placements: sidechains only when enabled, with their group colour", "[viewport][emitters]")
{
    MultiSourceSetup s = setup(OutputType::Vocal, InputType::Microphone);
    CHECK(emitterPlacements(s, 0.0f).size() == 2); // groups 1..3 are off by default

    s.groups[1].enabled = true;
    s.groups[1].type = OutputType::SpeakerBox;
    s.groups[1].pose = { { 0.0f, 1.0f, 2.0f }, 0.0f, 0.0f };
    s.groups[3].enabled = true;
    s.groups[3].type = OutputType::PA;
    s.groups[3].paPoses = { EmitterPose { { -1.0f, 2.0f, 3.0f }, 10.0f, 0.0f },
                            EmitterPose { { 1.0f, 2.0f, 3.0f }, -10.0f, 0.0f } };
    s.groups[2].enabled = false;
    s.groups[2].type = OutputType::PA; // disabled: its poses count for nothing
    const auto p = emitterPlacements(s, 0.0f);
    CHECK(p.size() == 1 + 1 + 2 + 1);
    CHECK(count(p, EmitterModel::Person, 0) == 1);
    CHECK(count(p, EmitterModel::SpeakerBox, 1) == 1);
    CHECK(count(p, EmitterModel::PaTopOnStand, 3) == 2);
    CHECK(count(p, EmitterModel::PaTopOnStand, 2) == 0);
    CHECK(count(p, EmitterModel::MicOnStand, kReceiverColourGroup) == 1);
    CHECK(glm::distance(anchorWorld(p[1]), glm::vec3(0.0f, 1.0f, 2.0f)) < kTolM);
    // Order: group 0, groups 1..3, receivers last.
    CHECK(p.front().colourGroup == 0);
    CHECK(p.back().colourGroup == kReceiverColourGroup);
}

TEST_CASE("Emitter placements: a point at or below the floor gets a model 5 cm high, never a broken matrix",
          "[viewport][emitters]")
{
    MultiSourceSetup s = setup(OutputType::Vocal, InputType::Microphone);
    s.receiverAndMain.source.position.y = -1.0f;
    const auto p = emitterPlacements(s, 0.0f);
    REQUIRE(p.size() == 2);
    const ModelMesh& mesh = emitterModel(EmitterModel::Person);
    const glm::vec3 top = glm::vec3(p[0].transform * glm::vec4(0.0f, 1.0f, 0.0f, 1.0f));
    const glm::vec3 foot = glm::vec3(p[0].transform * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    CHECK(std::abs((top.y - foot.y) - 0.05f / mesh.anchor.y) < kTolM);
    CHECK(std::isfinite(top.y));
}

TEST_CASE("Emitter models fitted to another point height: only the stand changes length", "[viewport][emitters]")
{
    // P4-06b-E3: a head, box or capsule keeps its size in metres, the foot stays on the floor, the
    // anchor on the point. Metres above the floor of a fitted vertex: hull y * point / anchor.y (the
    // y scale of the placement transform).
    for (const EmitterModel m : kAllEmitterModels)
    {
        const ModelMesh& mesh = emitterModel(m);
        const float R = mesh.referenceSizeM.y;
        const float a = mesh.anchor.y;
        const float b0 = mesh.stretchBand.x;
        const float b1 = mesh.stretchBand.y;
        REQUIRE(b1 > b0);
        REQUIRE(b1 < a); // the band lies below the point
        const float reference = a * R;
        const float bandM = (b1 - b0) * R;
        for (const float point : { reference - 0.6f * bandM, reference + 0.4f, reference + 1.0f, reference + 2.5f })
        {
            DYNAMIC_SECTION(std::string(emitterModelKey(m)) << " at " << point << " m")
            {
                const ModelMesh fitted = fitEmitterModel(mesh, point);
                REQUIRE(fitted.vertices.size() == mesh.vertices.size());
                CHECK(fitted.anchor == mesh.anchor);
                const float toMetres = point / a;
                CHECK(std::abs(fitted.anchor.y * toMetres - point) < kTolM);
                int below = 0, above = 0, misplaced = 0, badNormals = 0;
                float lowest = 1e9f;
                for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
                {
                    const glm::vec3 original = mesh.vertices[i].position;
                    const glm::vec3 now = fitted.vertices[i].position;
                    const float metres = now.y * toMetres;
                    lowest = std::min(lowest, metres);
                    if (now.x != original.x || now.z != original.z)
                        ++misplaced;
                    if (original.y <= b0)
                    {
                        ++below; // tripod, shoes, stand base: as designed, from the floor up
                        misplaced += std::abs(metres - original.y * R) < kTolM ? 0 : 1;
                    }
                    else if (original.y >= b1)
                    {
                        ++above; // head, box, capsule, holder: as designed, relative to the point
                        misplaced += std::abs((metres - point) - (original.y - a) * R) < kTolM ? 0 : 1;
                    }
                    badNormals += std::abs(glm::length(fitted.vertices[i].normal) - 1.0f) < 1e-4f ? 0 : 1;
                    CHECK(fitted.vertices[i].tint == mesh.vertices[i].tint);
                }
                CHECK(below > 0);
                CHECK(above > 0);
                CHECK(misplaced == 0);
                CHECK(badNormals == 0);
                CHECK(std::abs(lowest) < kTolM); // the foot is on the floor
                // The group part (head, box, capsule) is exactly as tall as designed.
                const auto [low, high] = groupPartRange(mesh);
                const auto [fittedLow, fittedHigh] = groupPartRange(fitted);
                CHECK(std::abs((fittedHigh - fittedLow) * toMetres - (high - low) * R) < kTolM);
            }
        }
    }
}

TEST_CASE("Emitter models fitted at the reference height are unchanged; a point too low stretches the whole shape",
          "[viewport][emitters]")
{
    for (const EmitterModel m : kAllEmitterModels)
    {
        CAPTURE(std::string(emitterModelKey(m)));
        const ModelMesh& mesh = emitterModel(m);
        const ModelMesh same = fitEmitterModel(mesh, mesh.anchor.y * mesh.referenceSizeM.y);
        REQUIRE(same.vertices.size() == mesh.vertices.size());
        float worst = 0.0f;
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
            worst = std::max({ worst, glm::distance(same.vertices[i].position, mesh.vertices[i].position),
                               glm::distance(same.vertices[i].normal, mesh.vertices[i].normal) });
        CHECK(worst < 1e-5f);

        // 0.3 m: no band can absorb that (the heads alone are taller); the transform stretches all of it.
        const ModelMesh low = fitEmitterModel(mesh, 0.3f);
        REQUIRE(low.vertices.size() == mesh.vertices.size());
        bool unchanged = true;
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
            unchanged = unchanged && low.vertices[i].position == mesh.vertices[i].position;
        CHECK(unchanged);
    }
    // Furniture and the placeholder have no band: unchanged at any height.
    const ModelMesh* desk = furnitureModel("desk");
    REQUIRE(desk != nullptr);
    CHECK(fitEmitterModel(*desk, 3.0f).vertices.front().position == desk->vertices.front().position);
}

TEST_CASE("Emitter draw data: world space, fitted, the group parts in the colour of their group", "[viewport][emitters]")
{
    MultiSourceSetup s = setup(OutputType::Vocal, InputType::Microphone);
    s.receiverAndMain.source.position.y = 2.6f; // a singer on a stage: legs longer, same head
    s.groups[1].enabled = true;
    s.groups[1].type = OutputType::SpeakerBox;
    s.groups[1].pose = { { 0.0f, 1.0f, 2.0f }, 0.0f, 0.0f };
    s.groups[3].enabled = true;
    s.groups[3].type = OutputType::PA;
    s.groups[3].paPoses = { EmitterPose { { -1.0f, 2.0f, 3.0f }, 10.0f, 0.0f },
                            EmitterPose { { 1.0f, 2.0f, 3.0f }, -10.0f, 0.0f } };
    EmitterColours colours;
    colours.sourceGroups = { glm::vec4(0.9f, 0.4f, 0.1f, 1.0f), glm::vec4(0.2f, 0.7f, 0.9f, 1.0f),
                             glm::vec4(0.6f, 0.5f, 0.9f, 1.0f), glm::vec4(0.9f, 0.4f, 0.4f, 1.0f) };
    colours.receiver = glm::vec4(0.1f, 0.8f, 0.9f, 1.0f);
    const float floorY = -0.25f;
    const DrawBatch batch = emitterDrawData(s, floorY, colours);
    CHECK(batch.layers.empty());

    // Order and sizes: person (0), speaker box (1), two PA tops (3), microphone (receiver).
    const std::vector<std::pair<EmitterModel, int>> expected = { { EmitterModel::Person, 0 },
                                                                 { EmitterModel::SpeakerBox, 1 },
                                                                 { EmitterModel::PaTopOnStand, 3 },
                                                                 { EmitterModel::PaTopOnStand, 3 },
                                                                 { EmitterModel::MicOnStand, kReceiverColourGroup } };
    std::size_t total = 0;
    for (const auto& [model, group] : expected)
        total += emitterModel(model).vertices.size();
    REQUIRE(batch.vertices.size() == total);

    std::set<std::tuple<float, float, float, float>> fixedTints;
    for (const EmitterModel m : kAllEmitterModels)
        for (const DrawVertex& v : emitterModel(m).vertices)
            if (!isWhite(v.tint))
                fixedTints.insert({ v.tint.r, v.tint.g, v.tint.b, v.tint.a });

    std::size_t offset = 0;
    for (const auto& [model, group] : expected)
    {
        CAPTURE(std::string(emitterModelKey(model)), group);
        const ModelMesh& mesh = emitterModel(model);
        const glm::vec4 colour = group >= 0 ? colours.sourceGroups[static_cast<std::size_t>(group)] : colours.receiver;
        int wrongColour = 0, wrongFixed = 0;
        float lowest = 1e9f;
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
        {
            const DrawVertex& v = batch.vertices[offset + i];
            lowest = std::min(lowest, v.position.y);
            if (isWhite(mesh.vertices[i].tint))
                wrongColour += v.tint == colour ? 0 : 1;
            else
                wrongFixed += v.tint == mesh.vertices[i].tint ? 0 : 1;
            CHECK_FALSE(isWhite(v.tint));
            CHECK(fixedTints.count({ v.tint.r, v.tint.g, v.tint.b, v.tint.a }) + (v.tint == colour ? 1u : 0u) >= 1u);
            CHECK(std::abs(glm::length(v.normal) - 1.0f) < 1e-4f);
        }
        CHECK(wrongColour == 0);
        CHECK(wrongFixed == 0);
        CHECK(std::abs(lowest - floorY) < kTolM); // every model stands on the floor
        offset += mesh.vertices.size();
    }

    // The singer's head keeps its size: the skin-coloured top (head) is as tall as at 1.5 m.
    const ModelMesh& person = emitterModel(EmitterModel::Person);
    const auto headHeight = [&person](const DrawBatch& drawn)
    {
        float low = 1e9f, high = -1e9f;
        for (std::size_t i = 0; i < person.vertices.size(); ++i)
            if (person.vertices[i].position.y > person.anchor.y - 0.1f) // above the shoulders
            {
                low = std::min(low, drawn.vertices[i].position.y);
                high = std::max(high, drawn.vertices[i].position.y);
            }
        return high - low;
    };
    MultiSourceSetup standard = s;
    standard.receiverAndMain.source.position.y = floorY + person.anchor.y * person.referenceSizeM.y;
    CHECK(std::abs(headHeight(batch) - headHeight(emitterDrawData(standard, floorY, colours))) < kTolM);
}
