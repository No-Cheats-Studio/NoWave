// Furniture of the room in the processor (phase-4 P4-05b, label furniture): RoomView and editRoom,
// a preset becomes a scene at its first change (P4-Q4), the furniture survives a state, the host
// learns about changes of the room alone, hints for the hint line (F13a).

#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "state/StateFormat.h"

#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneJson.h>
#include <nowave/scene/PathPolicy.h>
#include <nowave/scene/SceneFileLoader.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <numeric>
#include <string>
#include <vector>

// Scratch folder and (Windows) junctions that are written, never followed (P3-11c helpers).
#include "../core/scene/PathTestSupport.h"

namespace
{
using Catch::Approx;
using nowave::RoomEdit;
using nowave::RoomPresetId;
using nowave::RoomPresets;
using RoomType = nowave::state::RoomRef::Type;

juce::MemoryBlock stateOf(NoWaveAudioProcessor& processor)
{
    juce::MemoryBlock block;
    processor.getStateInformation(block);
    return block;
}

void load(NoWaveAudioProcessor& processor, const juce::MemoryBlock& block)
{
    processor.setStateInformation(block.getData(), static_cast<int>(block.getSize()));
}

/** The room of the processor's state as the reader sees it. */
nowave::state::RoomRef savedRoom(NoWaveAudioProcessor& processor)
{
    const auto block = stateOf(processor);
    auto read = nowave::state::readState(block.getData(), block.getSize());
    REQUIRE(read.ok);
    return read.content.room;
}

/** The scene document embedded in the processor's state. */
nowave::SceneDocument savedScene(NoWaveAudioProcessor& processor)
{
    const auto room = savedRoom(processor);
    REQUIRE(room.type == RoomType::Scene);
    auto parsed = nowave::parseSceneJson(room.sceneJson);
    REQUIRE(parsed.ok());
    return *parsed.value;
}

RoomEdit moveTo(const std::string& id, nowave::FurnitureTransform transform)
{
    RoomEdit edit;
    edit.kind = RoomEdit::Kind::Move;
    edit.id = id;
    edit.transform = transform;
    return edit;
}

RoomEdit removal(const std::string& id)
{
    RoomEdit edit;
    edit.kind = RoomEdit::Kind::Remove;
    edit.id = id;
    return edit;
}

RoomEdit furnishing(bool enabled)
{
    RoomEdit edit;
    edit.kind = RoomEdit::Kind::SetFurnishing;
    edit.enabled = enabled;
    return edit;
}

RoomEdit resetAll()
{
    RoomEdit edit;
    edit.kind = RoomEdit::Kind::Reset;
    return edit;
}

/** The studio on the CPU (phase-1 A13), loaded as the editor loads a preset. */
void loadPreset(NoWaveAudioProcessor& processor, RoomPresetId preset = RoomPresetId::Studio)
{
    processor.setDevice(nowave::DeviceId::cpu());
    REQUIRE(processor.loadRoomPreset(preset).wasOk());
}

const nowave::FurnitureInstance* pieceOf(const nowave::RoomView& view, const std::string& id)
{
    if (view.furniture == nullptr)
        return nullptr;
    const auto it = std::find_if(view.furniture->begin(), view.furniture->end(),
                                 [&](const auto& piece) { return piece.id == id; });
    return it == view.furniture->end() ? nullptr : &*it;
}

std::size_t furnitureTriangles(const std::vector<nowave::FurnitureInstance>& furniture)
{
    return std::accumulate(furniture.begin(), furniture.end(), std::size_t { 0 },
                           [](std::size_t sum, const auto& piece) { return sum + piece.triangleCount; });
}

/** A piece of the view with triangles (the first one). */
nowave::FurnitureInstance firstPiece(const nowave::RoomView& view)
{
    REQUIRE(view.furniture != nullptr);
    const auto it = std::find_if(view.furniture->begin(), view.furniture->end(),
                                 [](const auto& piece) { return piece.triangleCount > 0; });
    REQUIRE(it != view.furniture->end());
    return *it;
}

/** A small move inside the room: 20 cm in x and z, 15 degrees. */
nowave::FurnitureTransform nudged(const nowave::FurnitureInstance& piece)
{
    auto transform = piece.transform;
    transform.position.x += transform.position.x > 0.0f ? -0.2f : 0.2f;
    transform.position.z += transform.position.z > 0.0f ? -0.2f : 0.2f;
    transform.yawDegrees = std::fmod(transform.yawDegrees + 15.0f, 360.0f);
    return transform;
}

void checkAt(const nowave::FurnitureInstance* piece, const nowave::FurnitureTransform& transform, double margin)
{
    REQUIRE(piece != nullptr);
    CHECK(piece->transform.position.x == Approx(transform.position.x).margin(margin));
    CHECK(piece->transform.position.y == Approx(transform.position.y).margin(margin));
    CHECK(piece->transform.position.z == Approx(transform.position.z).margin(margin));
    CHECK(piece->transform.yawDegrees == Approx(transform.yawDegrees).margin(margin));
}

/** The same geometry and materials, bit for bit (buildScene is deterministic). */
void checkSameMesh(const nowave::RoomMesh& actual, const nowave::RoomMesh& expected)
{
    CHECK(actual.name == expected.name);
    REQUIRE(actual.vertices.size() == expected.vertices.size());
    REQUIRE(actual.triangles.size() == expected.triangles.size());
    REQUIRE(actual.materials.size() == expected.materials.size());
    std::size_t vertexDiffs = 0;
    for (std::size_t i = 0; i < actual.vertices.size(); ++i)
        if (actual.vertices[i].position != expected.vertices[i].position
            || actual.vertices[i].normal != expected.vertices[i].normal)
            ++vertexDiffs;
    CHECK(vertexDiffs == 0);
    std::size_t triangleDiffs = 0;
    for (std::size_t i = 0; i < actual.triangles.size(); ++i)
    {
        const auto& a = actual.triangles[i];
        const auto& b = expected.triangles[i];
        if (a.i0 != b.i0 || a.i1 != b.i1 || a.i2 != b.i2 || a.materialId != b.materialId)
            ++triangleDiffs;
    }
    CHECK(triangleDiffs == 0);
    for (std::size_t i = 0; i < actual.materials.size(); ++i)
    {
        CHECK(actual.materials[i].name == expected.materials[i].name);
        CHECK(actual.materials[i].id == expected.materials[i].id);
        CHECK(actual.materials[i].absorption == expected.materials[i].absorption);
        CHECK(actual.materials[i].scattering == expected.materials[i].scattering);
    }
    CHECK(actual.bounds.min == expected.bounds.min);
    CHECK(actual.bounds.max == expected.bounds.max);
}

bool anyHintContains(const nowave::RoomView& view, const juce::String& text)
{
    return std::any_of(view.hints.begin(), view.hints.end(), [&](const auto& hint) { return hint.contains(text); });
}

juce::String allHints(const nowave::RoomView& view)
{
    juce::StringArray lines;
    for (const auto& hint : view.hints)
        lines.add(hint);
    return lines.joinIntoString("\n");
}

/** Counts what the processor tells the host while it lives. */
class HostListener final : public juce::AudioProcessorListener
{
public:
    explicit HostListener(juce::AudioProcessor& p) : processor(p) { processor.addListener(this); }
    ~HostListener() override { processor.removeListener(this); }
    HostListener(const HostListener&) = delete;
    HostListener& operator=(const HostListener&) = delete;

    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override { ++parameterChanges; }
    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails& details) override
    {
        if (details.nonParameterStateChanged)
            ++stateChanges;
    }

    int parameterChanges = 0;
    int stateChanges = 0;

private:
    juce::AudioProcessor& processor;
};

/** Every parameter (normalised), in the processor's order. */
std::vector<float> parameterValues(NoWaveAudioProcessor& processor)
{
    std::vector<float> values;
    for (auto* parameter : processor.getParameters())
        values.push_back(parameter->getValue());
    return values;
}

/**
 * Sets every parameter to a value of its own (normalised base + 0.07 per index, wrapped), snapped
 * to a value the parameter can take (a bool or choice keeps a raw normalised value until the state
 * stores it as true/false or a choice index).
 */
void setAllParameters(NoWaveAudioProcessor& processor, float base)
{
    int index = 0;
    for (auto* parameter : processor.getParameters())
    {
        auto value = std::fmod(base + 0.07f * static_cast<float>(index++), 1.0f);
        if (const auto* ranged = dynamic_cast<const juce::RangedAudioParameter*>(parameter))
            value = ranged->convertTo0to1(ranged->convertFrom0to1(value));
        parameter->setValueNotifyingHost(value);
    }
}

/** The same values within `margin` (a state stores parameters in their own units). */
void checkSameValues(const std::vector<float>& actual, const std::vector<float>& expected, double margin)
{
    REQUIRE(actual.size() == expected.size());
    for (std::size_t i = 0; i < actual.size(); ++i)
    {
        INFO("parameter " << i);
        CHECK(actual[i] == Approx(expected[i]).margin(margin));
    }
}

juce::String utf8(const std::filesystem::path& path)
{
    return juce::String::fromUTF8(nowave::utf8FromPath(path).c_str());
}
} // namespace

TEST_CASE("Furniture: a preset is the mesh of RoomPresets::createMesh with its furniture, from the editor and "
          "from a state",
          "[plugin][furniture]")
{
    for (const auto& info : RoomPresets::getAll())
    {
        INFO(info.key);
        const auto expected = RoomPresets::createMesh(info.id);
        REQUIRE(expected != nullptr);
        const auto document = RoomPresets::sceneDocument(info.id);
        REQUIRE(document.ok());
        const auto built = nowave::buildScene(*document.value);
        REQUIRE(built.ok());

        NoWaveAudioProcessor processor;
        loadPreset(processor, info.id);
        REQUIRE(processor.getRoomMesh() != nullptr);
        checkSameMesh(*processor.getRoomMesh(), *expected);
        const auto view = processor.getRoomView();
        CHECK(view.mesh == processor.getRoomMesh());
        CHECK(view.editable);
        CHECK(view.furnishingEnabled == document.value->furnishing.enabled);
        REQUIRE(view.furniture != nullptr);
        CHECK(view.furniture->size() == built.value->furniture.size());
        CHECK(view.hints.empty());
        const auto saved = savedRoom(processor);
        CHECK(saved.type == RoomType::Preset);
        CHECK(saved.identifier == info.key);

        NoWaveAudioProcessor restored;
        load(restored, stateOf(processor));
        REQUIRE(restored.getRoomMesh() != nullptr);
        checkSameMesh(*restored.getRoomMesh(), *expected);
        const auto restoredView = restored.getRoomView();
        CHECK(restoredView.editable);
        REQUIRE(restoredView.furniture != nullptr);
        REQUIRE(restoredView.furniture->size() == view.furniture->size());
        for (std::size_t i = 0; i < view.furniture->size(); ++i)
        {
            CHECK((*restoredView.furniture)[i].id == (*view.furniture)[i].id);
            CHECK((*restoredView.furniture)[i].transform.position == (*view.furniture)[i].transform.position);
        }
    }
}

TEST_CASE("Furniture: a moved piece stands at its new place after the state is loaded into a new processor, "
          "type scene",
          "[plugin][furniture][state]")
{
    NoWaveAudioProcessor source;
    loadPreset(source);
    const auto before = source.getRoomView();
    const auto piece = firstPiece(before);
    const auto target = nudged(piece);

    REQUIRE(source.editRoom(moveTo(piece.id, target)).wasOk());
    const auto after = source.getRoomView();
    checkAt(pieceOf(after, piece.id), target, 1e-6);
    CHECK(after.furniture->size() == before.furniture->size());
    CHECK(after.mesh != before.mesh);
    CHECK(after.mesh->triangles.size() == before.mesh->triangles.size());

    const auto saved = savedRoom(source);
    CHECK(saved.type == RoomType::Scene);
    CHECK(saved.identifier == "Treated Studio");
    const auto scene = savedScene(source);
    REQUIRE(scene.overrides.size() == 1);
    CHECK(scene.overrides[0].id == piece.id);
    CHECK_FALSE(scene.overrides[0].removed);

    NoWaveAudioProcessor restored;
    load(restored, stateOf(source));
    const auto view = restored.getRoomView();
    REQUIRE(view.mesh != nullptr);
    CHECK(view.editable);
    CHECK(view.furnishingEnabled);
    checkAt(pieceOf(view, piece.id), target, 1e-4); // the scene JSON keeps four decimals
    CHECK(view.furniture->size() == before.furniture->size());
    CHECK(view.mesh->triangles.size() == after.mesh->triangles.size());
    CHECK(restored.getRoomProblem().isEmpty());

    // The furniture list of the state goes on: the loaded room is edited further.
    REQUIRE(restored.editRoom(removal(piece.id)).wasOk());
    CHECK(pieceOf(restored.getRoomView(), piece.id) == nullptr);
    CHECK(savedScene(restored).overrides.size() == 1);
    CHECK(savedScene(restored).overrides[0].removed);
}

TEST_CASE("Furniture: a removed piece is gone and the mesh loses its triangles", "[plugin][furniture]")
{
    NoWaveAudioProcessor processor;
    loadPreset(processor);
    const auto before = processor.getRoomView();
    const auto piece = firstPiece(before);

    REQUIRE(processor.editRoom(removal(piece.id)).wasOk());
    const auto after = processor.getRoomView();
    REQUIRE(after.furniture != nullptr);
    CHECK(pieceOf(after, piece.id) == nullptr);
    CHECK(after.furniture->size() == before.furniture->size() - 1);
    CHECK(after.mesh->triangles.size() == before.mesh->triangles.size() - piece.triangleCount);
    CHECK(processor.getRoomMesh() == after.mesh);
    // A removed piece is no longer in the room: it cannot be moved or removed again.
    CHECK(processor.editRoom(removal(piece.id)).failed());
    CHECK(processor.editRoom(moveTo(piece.id, piece.transform)).failed());
}

TEST_CASE("Furniture: the switch takes the furniture out and keeps the changes in the state; switched on, they "
          "are back",
          "[plugin][furniture][state]")
{
    NoWaveAudioProcessor processor;
    loadPreset(processor);
    const auto piece = firstPiece(processor.getRoomView());
    const auto target = nudged(piece);
    REQUIRE(processor.editRoom(moveTo(piece.id, target)).wasOk());
    const auto moved = processor.getRoomView();
    REQUIRE(moved.furniture != nullptr);
    const auto movedTriangles = moved.mesh->triangles.size();

    REQUIRE(processor.editRoom(furnishing(false)).wasOk());
    const auto off = processor.getRoomView();
    CHECK_FALSE(off.furnishingEnabled);
    CHECK(off.editable);
    REQUIRE(off.furniture != nullptr);
    CHECK(off.furniture->empty());
    CHECK(off.mesh->triangles.size() == movedTriangles - furnitureTriangles(*moved.furniture));
    CHECK_FALSE(anyHintContains(off, "furnishing is off")); // the switch is not a problem
    const auto scene = savedScene(processor);
    CHECK_FALSE(scene.furnishing.enabled);
    REQUIRE(scene.overrides.size() == 1);
    CHECK(scene.overrides[0].id == piece.id);

    // The same from a state: off, then switched on in another processor.
    NoWaveAudioProcessor restored;
    load(restored, stateOf(processor));
    const auto restoredOff = restored.getRoomView();
    CHECK_FALSE(restoredOff.furnishingEnabled);
    REQUIRE(restoredOff.furniture != nullptr);
    CHECK(restoredOff.furniture->empty());
    REQUIRE(restored.editRoom(furnishing(true)).wasOk());
    checkAt(pieceOf(restored.getRoomView(), piece.id), target, 1e-4);

    REQUIRE(processor.editRoom(furnishing(true)).wasOk());
    const auto on = processor.getRoomView();
    CHECK(on.furnishingEnabled);
    checkAt(pieceOf(on, piece.id), target, 1e-6);
    CHECK(on.mesh->triangles.size() == movedTriangles);
}

TEST_CASE("Furniture: Reset brings every piece back as generated", "[plugin][furniture]")
{
    NoWaveAudioProcessor processor;
    loadPreset(processor);
    const auto original = processor.getRoomView();
    REQUIRE(original.furniture != nullptr);
    REQUIRE(original.furniture->size() >= 2);
    const auto first = (*original.furniture)[0];
    const auto second = (*original.furniture)[1];
    REQUIRE(processor.editRoom(moveTo(first.id, nudged(first))).wasOk());
    REQUIRE(processor.editRoom(removal(second.id)).wasOk());
    REQUIRE(processor.editRoom(furnishing(false)).wasOk());

    REQUIRE(processor.editRoom(resetAll()).wasOk());
    REQUIRE(processor.editRoom(furnishing(true)).wasOk());
    const auto view = processor.getRoomView();
    REQUIRE(view.furniture != nullptr);
    REQUIRE(view.furniture->size() == original.furniture->size());
    for (std::size_t i = 0; i < view.furniture->size(); ++i)
    {
        CHECK((*view.furniture)[i].id == (*original.furniture)[i].id);
        CHECK((*view.furniture)[i].transform.position == (*original.furniture)[i].transform.position);
        CHECK((*view.furniture)[i].transform.yawDegrees == (*original.furniture)[i].transform.yawDegrees);
    }
    checkSameMesh(*view.mesh, *original.mesh);
    // The room stays a scene: the reset ran with the furnishing off, so its document was not the
    // preset's (P5-Q8 compares at a reset only); the scene has no override left.
    const auto scene = savedScene(processor);
    CHECK(scene.overrides.empty());
    CHECK(scene.added.empty());
}

TEST_CASE("Furniture: a room file, a plain mesh or no room cannot be edited and stays as it is",
          "[plugin][furniture]")
{
    const std::vector<RoomEdit> edits { moveTo("chair-1", {}), removal("chair-1"), furnishing(false), resetAll() };

    SECTION("room file")
    {
        nowave::test::Scratch scratch;
        const auto path = scratch.room();
        const auto loaded = nowave::SceneFileLoader::loadFromFile(path);
        REQUIRE(loaded.success);
        NoWaveAudioProcessor processor;
        processor.setRoomMesh(loaded.mesh, "file", utf8(path), loaded.warnings);
        const auto before = processor.getRoomView();
        CHECK_FALSE(before.editable);
        CHECK(before.furniture == nullptr);
        CHECK_FALSE(before.furnishingEnabled);
        for (const auto& edit : edits)
        {
            const auto result = processor.editRoom(edit);
            CHECK(result.failed());
            CHECK(result.getErrorMessage().contains("not that of a room file"));
        }
        const auto after = processor.getRoomView();
        CHECK(after.mesh == before.mesh);
        CHECK(after.generation == before.generation);
        CHECK(savedRoom(processor).type == RoomType::File);

        NoWaveAudioProcessor restored; // a file room from a state is not editable either
        load(restored, stateOf(processor));
        REQUIRE(restored.getRoomMesh() != nullptr);
        CHECK_FALSE(restored.getRoomView().editable);
        CHECK(restored.editRoom(furnishing(false)).failed());
    }
    SECTION("a preset mesh set as a mesh (setRoomMesh): no scene document")
    {
        NoWaveAudioProcessor processor;
        nowave::plugintest::setUpStudio(processor);
        const auto before = processor.getRoomView();
        CHECK_FALSE(before.editable);
        for (const auto& edit : edits)
            CHECK(processor.editRoom(edit).failed());
        CHECK(processor.getRoomView().generation == before.generation);
        CHECK(processor.getRoomMesh() == before.mesh);
    }
    SECTION("no room")
    {
        NoWaveAudioProcessor processor;
        for (const auto& edit : edits)
            CHECK(processor.editRoom(edit).failed());
        CHECK(processor.getRoomMesh() == nullptr);
        CHECK(savedRoom(processor).type == RoomType::None);
    }
}

TEST_CASE("Furniture: a preset or scene of a state that could not be built has no scene to change (R5-N4)",
          "[plugin][furniture]")
{
    const std::vector<RoomEdit> edits { moveTo("chair-1", {}), removal("chair-1"), furnishing(false), resetAll() };
    const auto checkNoScene = [&](NoWaveAudioProcessor& processor, RoomType type) {
        const auto before = processor.getRoomView();
        CHECK(before.mesh == nullptr);
        CHECK_FALSE(before.editable);
        for (const auto& edit : edits)
        {
            const auto result = processor.editRoom(edit);
            INFO(result.getErrorMessage());
            CHECK(result.failed());
            CHECK(result.getErrorMessage() == "The room has no scene to change.");
            CHECK_FALSE(result.getErrorMessage().contains("room file"));
        }
        CHECK(processor.getRoomView().generation == before.generation);
        CHECK(savedRoom(processor).type == type); // the room of the state stays in the state
    };

    SECTION("an unknown preset")
    {
        NoWaveAudioProcessor source;
        source.setRoomMesh(nullptr, "preset", "no_such_preset");
        NoWaveAudioProcessor restored;
        load(restored, stateOf(source));
        CHECK(restored.getRoomProblem() == "The room preset of the state is unknown");
        checkNoScene(restored, RoomType::Preset);
    }
    SECTION("a scene that does not build (a wall material that does not exist)")
    {
        auto document = RoomPresets::sceneDocument(RoomPresetId::Studio);
        REQUIRE(document.ok());
        NoWaveAudioProcessor source;
        source.setDevice(nowave::DeviceId::cpu());
        REQUIRE(source.setRoomScene(*document.value).wasOk());
        const auto block = stateOf(source);
        auto read = nowave::state::readState(block.getData(), block.getSize());
        REQUIRE(read.ok);
        REQUIRE(read.content.room.type == RoomType::Scene);
        auto broken = *document.value;
        REQUIRE_FALSE(broken.room.walls.empty());
        broken.room.walls.front().materialId = "no_such_material";
        read.content.room.sceneJson = nowave::writeSceneJson(broken);

        NoWaveAudioProcessor restored;
        load(restored, nowave::state::writeState(read.content));
        CHECK(restored.getRoomProblem() == "The room scene of the state cannot be built");
        checkNoScene(restored, RoomType::Scene);
    }
}

TEST_CASE("Furniture: the first change of a preset keeps every parameter and sends none to the host",
          "[plugin][furniture]")
{
    NoWaveAudioProcessor processor;
    loadPreset(processor);
    const auto piece = firstPiece(processor.getRoomView());

    SECTION("a fresh processor")
    {
        setAllParameters(processor, 0.31f);
        const auto values = parameterValues(processor);
        HostListener host(processor);
        REQUIRE(processor.editRoom(moveTo(piece.id, nudged(piece))).wasOk());
        CHECK(parameterValues(processor) == values);
        CHECK(host.parameterChanges == 0);
        CHECK(host.stateChanges == 1);
    }
    SECTION("the scene's key holds older room settings from an earlier change")
    {
        // First change with values A: the scene "Treated Studio" stores A. The preset again, then
        // values B: the second first change must keep B, not bring back A.
        setAllParameters(processor, 0.31f);
        REQUIRE(processor.editRoom(moveTo(piece.id, nudged(piece))).wasOk());
        REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
        CHECK(savedRoom(processor).type == RoomType::Preset);
        setAllParameters(processor, 0.64f);
        const auto values = parameterValues(processor);
        HostListener host(processor);
        REQUIRE(processor.editRoom(moveTo(piece.id, nudged(piece))).wasOk());
        CHECK(parameterValues(processor) == values);
        CHECK(host.parameterChanges == 0);
        CHECK(savedRoom(processor).type == RoomType::Scene);
        CHECK(savedRoom(processor).identifier == "Treated Studio");

        // Saved and loaded, the scene keeps B as well (not A from the older entry).
        NoWaveAudioProcessor restored;
        load(restored, stateOf(processor));
        checkSameValues(parameterValues(restored), values, 1e-4);
    }
}

TEST_CASE("Furniture: the generation grows with each change and each applied state", "[plugin][furniture][state]")
{
    NoWaveAudioProcessor processor;
    const auto start = processor.getRoomView().generation;
    loadPreset(processor);
    CHECK(processor.getRoomView().generation == start + 1);
    const auto piece = firstPiece(processor.getRoomView());

    REQUIRE(processor.editRoom(moveTo(piece.id, nudged(piece))).wasOk());
    CHECK(processor.getRoomView().generation == start + 2);
    REQUIRE(processor.editRoom(furnishing(false)).wasOk());
    CHECK(processor.getRoomView().generation == start + 3);

    // Refused or without effect: no new generation.
    CHECK(processor.editRoom(moveTo("no-such-piece", {})).failed());
    CHECK(processor.editRoom(furnishing(false)).wasOk());
    CHECK(processor.getRoomView().generation == start + 3);

    const auto state = stateOf(processor);
    load(processor, state);
    CHECK(processor.getRoomView().generation == start + 4);
    load(processor, state);
    CHECK(processor.getRoomView().generation == start + 5);
    const char garbage[] = "not a state";
    processor.setStateInformation(garbage, static_cast<int>(sizeof(garbage)));
    CHECK(processor.getRoomView().generation == start + 5);
    CHECK_FALSE(processor.getRoomView().furnishingEnabled); // the refused blob changed nothing
}

TEST_CASE("Furniture: a preset without a change is saved as a preset (invariant 2)", "[plugin][furniture][state]")
{
    NoWaveAudioProcessor processor;
    loadPreset(processor);
    const auto before = processor.getRoomView();
    const auto piece = firstPiece(before);
    HostListener host(processor);

    // Without effect: the switch as it is, Reset without changes.
    CHECK(processor.editRoom(furnishing(true)).wasOk());
    CHECK(processor.editRoom(resetAll()).wasOk());
    // Refused: unknown piece, position not finite or out of range, yaw out of range.
    CHECK(processor.editRoom(moveTo("no-such-piece", piece.transform)).failed());
    CHECK(processor.editRoom(removal("")).failed());
    auto notFinite = piece.transform;
    notFinite.position.x = std::numeric_limits<float>::quiet_NaN();
    CHECK(processor.editRoom(moveTo(piece.id, notFinite)).failed());
    auto outside = piece.transform;
    outside.position.z = 2000.0f;
    CHECK(processor.editRoom(moveTo(piece.id, outside)).failed());
    auto turned = piece.transform;
    turned.yawDegrees = 400.0f;
    CHECK(processor.editRoom(moveTo(piece.id, turned)).failed());

    const auto after = processor.getRoomView();
    CHECK(after.generation == before.generation);
    CHECK(after.mesh == before.mesh);
    CHECK(host.stateChanges == 0);
    const auto saved = savedRoom(processor);
    CHECK(saved.type == RoomType::Preset);
    CHECK(saved.identifier == "studio");
    CHECK(saved.sceneJson.empty());
}

TEST_CASE("Furniture: every change tells the host that the state changed", "[plugin][furniture]")
{
    NoWaveAudioProcessor processor;
    loadPreset(processor);
    const auto piece = firstPiece(processor.getRoomView());
    HostListener host(processor);

    REQUIRE(processor.editRoom(moveTo(piece.id, nudged(piece))).wasOk()); // the first: preset -> scene
    CHECK(host.stateChanges == 1);
    REQUIRE(processor.editRoom(removal(piece.id)).wasOk()); // a scene: only the mesh changes
    CHECK(host.stateChanges == 2);
    CHECK(host.parameterChanges == 0);
    CHECK(processor.editRoom(removal(piece.id)).failed());
    CHECK(host.stateChanges == 2);
    // Another room from the editor is a change of the state as well.
    REQUIRE(processor.loadRoomPreset(RoomPresetId::LivingRoom).wasOk());
    CHECK(host.stateChanges == 3);
    // A state from the host is not reported back.
    load(processor, stateOf(processor));
    CHECK(host.stateChanges == 3);
}

TEST_CASE("Furniture: hints name loader and build warnings and the room problem, not the switch",
          "[plugin][furniture]")
{
    SECTION("a refused room of a state")
    {
        NoWaveAudioProcessor source;
        source.setRoomMesh(nullptr, "preset", "no_such_preset");
        NoWaveAudioProcessor restored;
        load(restored, stateOf(source));
        const auto view = restored.getRoomView();
        CHECK(view.mesh == nullptr);
        CHECK(anyHintContains(view, "The room preset of the state is unknown"));
        CHECK(anyHintContains(view, restored.getRoomProblem()));
    }
    SECTION("build warnings of a scene, without furnishing_disabled")
    {
        auto document = RoomPresets::sceneDocument(RoomPresetId::Studio);
        REQUIRE(document.ok());
        nowave::FurnitureOverride ghost;
        ghost.id = "ghost-7";
        ghost.removed = true;
        document.value->overrides.push_back(ghost);
        NoWaveAudioProcessor processor;
        REQUIRE(processor.setRoomScene(*document.value).wasOk());
        auto view = processor.getRoomView();
        INFO(allHints(view));
        CHECK(anyHintContains(view, "ghost-7"));

        REQUIRE(processor.editRoom(furnishing(false)).wasOk()); // overrides ignored, on purpose
        view = processor.getRoomView();
        CHECK(view.hints.empty());
    }
    SECTION("an OBJ whose material library is refused: the hint passes the loader's reason")
    {
        nowave::test::Scratch scratch;
        const auto path = scratch.write("room.obj", std::string("mtllib ../outside.mtl\n") + nowave::test::kBoxObj);
        const auto loaded = nowave::SceneFileLoader::loadFromFile(path);
        REQUIRE(loaded.success);
        REQUIRE(loaded.warnings.size() == 1);
        NoWaveAudioProcessor processor;
        processor.setRoomMesh(loaded.mesh, "file", utf8(path), loaded.warnings);
        const auto view = processor.getRoomView();
        REQUIRE(view.hints.size() == 1);
        CHECK(view.hints[0] == juce::String::fromUTF8(loaded.warnings[0].c_str()));
        CHECK_FALSE(view.hints[0].contains("outside"));
    }
#if defined(_WIN32)
    SECTION("an OBJ whose material library lies behind a link to a network share: the hint explains it (F13a)")
    {
        nowave::test::Scratch scratch;
        if (!nowave::test::makeJunction(scratch, scratch.path("lib"), std::wstring(nowave::test::kNtUncShare) + L"\\lib",
                                        std::wstring(nowave::test::kUncShare) + L"\\lib"))
            SKIP("the file system refuses a junction with a UNC target");
        const auto path = scratch.write("room.obj", std::string("mtllib lib/room.mtl\n") + nowave::test::kBoxObj);
        const auto loaded = nowave::SceneFileLoader::loadFromFile(path);
        REQUIRE(loaded.success);
        REQUIRE(loaded.warnings.size() == 1);

        // From the editor (setRoomMesh with the loader's warnings) and from a state.
        NoWaveAudioProcessor processor;
        processor.setRoomMesh(loaded.mesh, "file", utf8(path), loaded.warnings);
        NoWaveAudioProcessor restored;
        load(restored, stateOf(processor));
        for (auto* p : { &processor, &restored })
        {
            const auto view = p->getRoomView();
            INFO(allHints(view));
            REQUIRE(view.mesh != nullptr);
            REQUIRE(view.hints.size() == 1);
            CHECK(view.hints[0].contains("network share"));
            CHECK(view.hints[0].contains("local drive"));
            CHECK(view.hints[0].contains("default material"));
            CHECK_FALSE(view.hints[0].contains("127.0.0.1"));
            CHECK_FALSE(view.hints[0].contains("nowave_p311c"));
        }
    }
#endif
}

TEST_CASE("Furniture: edit time per preset (message thread, buildScene)", "[plugin][furniture]")
{
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
    for (const auto& info : RoomPresets::getAll())
    {
        INFO(info.key);
        NoWaveAudioProcessor processor;
        auto start = Clock::now();
        loadPreset(processor, info.id);
        const double loadMs = ms(Clock::now() - start);
        const auto view = processor.getRoomView();
        RoomEdit first = furnishing(false);
        RoomEdit next = furnishing(true);
        if (view.furniture != nullptr && !view.furniture->empty())
        {
            const auto piece = view.furniture->front();
            first = moveTo(piece.id, nudged(piece));
            auto again = nudged(piece);
            again.yawDegrees = std::fmod(again.yawDegrees + 15.0f, 360.0f);
            next = moveTo(piece.id, again);
        }
        start = Clock::now();
        REQUIRE(processor.editRoom(first).wasOk());
        const double firstMs = ms(Clock::now() - start);
        start = Clock::now();
        REQUIRE(processor.editRoom(next).wasOk());
        const double nextMs = ms(Clock::now() - start);
        std::cout << "P4-05b edit time " << info.key << ": load " << loadMs << " ms, first change " << firstMs
                  << " ms, next change " << nextMs << " ms (" << processor.getRoomMesh()->triangles.size()
                  << " triangles, " << (view.furniture != nullptr ? view.furniture->size() : 0) << " pieces)\n";
        CHECK(processor.getRoomView().generation == view.generation + 2);
    }
}


// ---------------------------------------------------------------------------------------------
// P5-04: RoomView carries the room's document and why it cannot be edited (RoomEditBlock), pieces
// can be added (RoomEdit::Kind::Add), and a reset scene that is a preset's document again is that
// preset (P5-Q8).
// ---------------------------------------------------------------------------------------------

namespace
{
RoomEdit addition(const std::string& item, const nowave::FurnitureTransform& transform)
{
    RoomEdit edit;
    edit.kind = RoomEdit::Kind::Add;
    edit.item = item;
    edit.transform = transform;
    return edit;
}

/** A place inside the studio (8 x 6 m): 0.5 m right, 0.4 m to the front, turned 30 degrees. */
nowave::FurnitureTransform studioPlace()
{
    nowave::FurnitureTransform place;
    place.position = { 0.5f, 0.0f, -0.4f };
    place.yawDegrees = 30.0f;
    return place;
}

std::string presetJson(RoomPresetId preset)
{
    const auto document = RoomPresets::sceneDocument(preset);
    REQUIRE(document.ok());
    return nowave::writeSceneJson(*document.value);
}
} // namespace

TEST_CASE("Furniture: RoomView names the room's document and why it cannot be edited (P5-04)", "[plugin][furniture]")
{
    using Block = nowave::RoomEditBlock;
    CHECK(nowave::RoomView {}.block == Block::noRoom); // a default view is no room

    SECTION("a preset and a scene: their document, editable")
    {
        NoWaveAudioProcessor processor;
        loadPreset(processor);
        auto view = processor.getRoomView();
        CHECK(view.block == Block::none);
        CHECK(view.editable);
        REQUIRE(view.scene != nullptr);
        CHECK(nowave::writeSceneJson(*view.scene) == presetJson(RoomPresetId::Studio));

        const auto piece = firstPiece(view);
        REQUIRE(processor.editRoom(moveTo(piece.id, nudged(piece))).wasOk());
        view = processor.getRoomView();
        CHECK(view.block == Block::none);
        REQUIRE(view.scene != nullptr);
        CHECK(nowave::writeSceneJson(*view.scene) == savedRoom(processor).sceneJson); // the scene of the state
        REQUIRE(view.scene->overrides.size() == 1);
        CHECK(view.scene->overrides[0].id == piece.id);

        NoWaveAudioProcessor restored; // from a state as well
        load(restored, stateOf(processor));
        const auto restoredView = restored.getRoomView();
        CHECK(restoredView.block == Block::none);
        REQUIRE(restoredView.scene != nullptr);
        CHECK(nowave::writeSceneJson(*restoredView.scene) == nowave::writeSceneJson(*view.scene));
    }
    SECTION("a room file: no document")
    {
        nowave::test::Scratch scratch;
        const auto path = scratch.room();
        const auto loaded = nowave::SceneFileLoader::loadFromFile(path);
        REQUIRE(loaded.success);
        NoWaveAudioProcessor processor;
        processor.setRoomMesh(loaded.mesh, "file", utf8(path), loaded.warnings);
        const auto view = processor.getRoomView();
        CHECK(view.block == Block::roomFile);
        CHECK(view.scene == nullptr);
        CHECK_FALSE(view.editable);
        NoWaveAudioProcessor restored;
        load(restored, stateOf(processor));
        REQUIRE(restored.getRoomMesh() != nullptr);
        CHECK(restored.getRoomView().block == Block::roomFile);
        CHECK(restored.getRoomView().scene == nullptr);
    }
    SECTION("a mesh without a document (setRoomMesh with a preset mesh)")
    {
        NoWaveAudioProcessor processor;
        nowave::plugintest::setUpStudio(processor);
        const auto view = processor.getRoomView();
        CHECK(view.block == Block::notEditableSource);
        CHECK(view.scene == nullptr);
        CHECK_FALSE(view.editable);
    }
    SECTION("no room, and the room of a state that could not be loaded")
    {
        NoWaveAudioProcessor processor;
        CHECK(processor.getRoomView().block == Block::noRoom);
        CHECK(processor.getRoomView().scene == nullptr);
        NoWaveAudioProcessor source;
        source.setRoomMesh(nullptr, "preset", "no_such_preset");
        load(processor, stateOf(source));
        CHECK(processor.getRoomView().block == Block::noRoom);
        CHECK(processor.getRoomView().scene == nullptr);
    }
}

TEST_CASE("Furniture: Add puts a new piece into the room, the view and the state; it can be moved and removed (P5-04)",
          "[plugin][furniture][state]")
{
    NoWaveAudioProcessor processor;
    loadPreset(processor);
    setAllParameters(processor, 0.37f);
    const auto values = parameterValues(processor);
    const auto before = processor.getRoomView();
    const auto place = studioPlace();
    HostListener host(processor);

    std::string id = "stale";
    const auto added = processor.editRoom(addition("chair", place), &id);
    INFO(added.getErrorMessage());
    REQUIRE(added.wasOk());
    CHECK(id == "chair-added-1");
    const auto after = processor.getRoomView();
    const auto* piece = pieceOf(after, id);
    checkAt(piece, place, 1e-6);
    CHECK(piece->item == "chair");
    CHECK(piece->manual);
    CHECK(piece->triangleCount > 0);
    CHECK(after.furniture->size() == before.furniture->size() + 1);
    CHECK(after.mesh->triangles.size() == before.mesh->triangles.size() + piece->triangleCount);
    CHECK(after.generation == before.generation + 1);
    CHECK(host.stateChanges == 1);
    CHECK(host.parameterChanges == 0);
    CHECK(parameterValues(processor) == values);
    // The preset became a scene with the piece in its document (P4-Q4).
    const auto scene = savedScene(processor);
    REQUIRE(scene.added.size() == 1);
    CHECK(scene.added[0].id == id);
    CHECK(scene.added[0].item == "chair");
    REQUIRE(after.scene != nullptr);
    CHECK(after.scene->added.size() == 1);

    // Saved and loaded, the piece stands where it was put (the scene JSON keeps four decimals).
    NoWaveAudioProcessor restored;
    load(restored, stateOf(processor));
    checkAt(pieceOf(restored.getRoomView(), id), place, 1e-4);
    checkSameValues(parameterValues(restored), values, 1e-4);

    // The next piece of the item gets the next id; an added piece moves and goes like any other.
    std::string second;
    REQUIRE(restored.editRoom(addition("chair", place), &second).wasOk());
    CHECK(second == "chair-added-2");
    auto moved = place;
    moved.position.x = -0.5f;
    REQUIRE(restored.editRoom(moveTo(id, moved)).wasOk());
    checkAt(pieceOf(restored.getRoomView(), id), moved, 1e-6);
    REQUIRE(restored.editRoom(removal(id)).wasOk());
    CHECK(pieceOf(restored.getRoomView(), id) == nullptr);
    CHECK(pieceOf(restored.getRoomView(), second) != nullptr);
    const auto restoredScene = savedScene(restored);
    REQUIRE(restoredScene.added.size() == 1);
    CHECK(restoredScene.added[0].id == second);
}

TEST_CASE("Furniture: a refused Add changes nothing and says why, without a path (P5-04)", "[plugin][furniture]")
{
    const auto place = studioPlace();
    SECTION("an unknown or empty item, a place out of range, a yaw out of range")
    {
        NoWaveAudioProcessor processor;
        loadPreset(processor);
        const auto before = processor.getRoomView();
        HostListener host(processor);
        auto notFinite = place;
        notFinite.position.x = std::numeric_limits<float>::quiet_NaN();
        auto outside = place;
        outside.position.z = 2000.0f;
        auto turned = place;
        turned.yawDegrees = 400.0f;
        for (const auto& edit : { addition("spaceship", place), addition("", place), addition("chair", notFinite),
                                  addition("chair", outside), addition("chair", turned) })
        {
            INFO("item '" << edit.item << "'");
            std::string id = "stale";
            const auto result = processor.editRoom(edit, &id);
            CHECK(result.failed());
            CHECK(result.getErrorMessage().startsWith("The furniture cannot be added: "));
            CHECK_FALSE(result.getErrorMessage().containsChar('\\'));
            CHECK(id.empty());
        }
        const auto after = processor.getRoomView();
        CHECK(after.generation == before.generation);
        CHECK(after.mesh == before.mesh);
        CHECK(host.stateChanges == 0);
        CHECK(savedRoom(processor).type == RoomType::Preset); // still the preset (invariant 2)
    }
    SECTION("the furnishing is off: the piece would not be in the room")
    {
        NoWaveAudioProcessor processor;
        loadPreset(processor);
        REQUIRE(processor.editRoom(furnishing(false)).wasOk());
        const auto before = processor.getRoomView();
        const auto json = savedRoom(processor).sceneJson;
        const auto result = processor.editRoom(addition("chair", place));
        CHECK(result.failed());
        CHECK(result.getErrorMessage().contains("furnishing is off"));
        CHECK(processor.getRoomView().generation == before.generation);
        CHECK(savedRoom(processor).sceneJson == json);
    }
    SECTION("a room file and no room")
    {
        nowave::test::Scratch scratch;
        const auto path = scratch.room();
        const auto loaded = nowave::SceneFileLoader::loadFromFile(path);
        REQUIRE(loaded.success);
        NoWaveAudioProcessor file;
        file.setRoomMesh(loaded.mesh, "file", utf8(path), loaded.warnings);
        const auto fileResult = file.editRoom(addition("chair", place));
        CHECK(fileResult.failed());
        CHECK(fileResult.getErrorMessage().contains("not that of a room file"));
        NoWaveAudioProcessor none;
        std::string id = "stale";
        CHECK(none.editRoom(addition("chair", place), &id).getErrorMessage() == "The room has no scene to change.");
        CHECK(id.empty());
    }
    SECTION("at most 200 added pieces")
    {
        NoWaveAudioProcessor processor;
        loadPreset(processor);
        for (int n = 0; n < 200; ++n)
        {
            auto spot = place;
            spot.position.x = -3.0f + 0.03f * static_cast<float>(n);
            const auto result = processor.editRoom(addition("chair", spot));
            INFO("piece " << n << ": " << result.getErrorMessage());
            REQUIRE(result.wasOk());
        }
        const auto before = processor.getRoomView();
        const auto result = processor.editRoom(addition("chair", place));
        CHECK(result.failed());
        CHECK(result.getErrorMessage().contains("maximum number of added pieces"));
        CHECK(processor.getRoomView().generation == before.generation);
        CHECK(savedScene(processor).added.size() == 200);
    }
}

TEST_CASE("Furniture: Reset of a changed preset makes it the preset again (P5-Q8)", "[plugin][furniture][state]")
{
    SECTION("type preset with its key, the same parameters, the preset's mesh, the host told once")
    {
        NoWaveAudioProcessor processor;
        loadPreset(processor);
        const auto original = processor.getRoomView();
        const auto piece = firstPiece(original);
        REQUIRE(processor.editRoom(moveTo(piece.id, nudged(piece))).wasOk());
        REQUIRE(processor.editRoom(addition("chair", studioPlace())).wasOk());
        REQUIRE(savedRoom(processor).type == RoomType::Scene);
        setAllParameters(processor, 0.53f);
        const auto values = parameterValues(processor);
        const auto generation = processor.getRoomView().generation;
        HostListener host(processor);

        REQUIRE(processor.editRoom(resetAll()).wasOk());
        const auto saved = savedRoom(processor);
        CHECK(saved.type == RoomType::Preset);
        CHECK(saved.identifier == "studio");
        CHECK(saved.sceneJson.empty()); // the state no longer embeds the scene
        const auto view = processor.getRoomView();
        CHECK(view.block == nowave::RoomEditBlock::none);
        CHECK(view.generation == generation + 1);
        REQUIRE(view.scene != nullptr);
        CHECK(nowave::writeSceneJson(*view.scene) == presetJson(RoomPresetId::Studio));
        checkSameMesh(*view.mesh, *original.mesh);
        CHECK(parameterValues(processor) == values);
        CHECK(host.parameterChanges == 0);
        CHECK(host.stateChanges == 1);

        // Its room settings moved to the preset's key: loaded elsewhere, the values are there.
        NoWaveAudioProcessor restored;
        load(restored, stateOf(processor));
        checkSameValues(parameterValues(restored), values, 1e-4);
        // The next change makes it a scene again.
        REQUIRE(processor.editRoom(removal(piece.id)).wasOk());
        CHECK(savedRoom(processor).type == RoomType::Scene);
        CHECK(savedRoom(processor).identifier == "Treated Studio");
    }
    SECTION("every preset with furniture, also after a state")
    {
        for (const auto& info : RoomPresets::getAll())
        {
            INFO(info.key);
            NoWaveAudioProcessor source;
            loadPreset(source, info.id);
            const auto view = source.getRoomView();
            if (view.furniture == nullptr || view.furniture->empty())
                continue;
            const auto piece = view.furniture->front();
            REQUIRE(source.editRoom(moveTo(piece.id, nudged(piece))).wasOk());
            NoWaveAudioProcessor restored;
            load(restored, stateOf(source));
            REQUIRE(savedRoom(restored).type == RoomType::Scene);
            REQUIRE(restored.editRoom(resetAll()).wasOk());
            const auto saved = savedRoom(restored);
            CHECK(saved.type == RoomType::Preset);
            CHECK(saved.identifier == info.key);
        }
    }
    SECTION("a scene that equals a preset's document is the preset after a reset, also without a change")
    {
        auto document = RoomPresets::sceneDocument(RoomPresetId::Classroom);
        REQUIRE(document.ok());
        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        REQUIRE(processor.setRoomScene(*document.value).wasOk());
        REQUIRE(savedRoom(processor).type == RoomType::Scene);
        REQUIRE(processor.editRoom(resetAll()).wasOk());
        CHECK(savedRoom(processor).type == RoomType::Preset);
        CHECK(savedRoom(processor).identifier == "classroom");
    }
    SECTION("a scene that is no preset stays a scene; so does a preset reset with the furnishing off")
    {
        auto document = RoomPresets::sceneDocument(RoomPresetId::Studio);
        REQUIRE(document.ok());
        document.value->name = "My studio";
        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        REQUIRE(processor.setRoomScene(*document.value).wasOk());
        const auto piece = firstPiece(processor.getRoomView());
        REQUIRE(processor.editRoom(moveTo(piece.id, nudged(piece))).wasOk());
        REQUIRE(processor.editRoom(resetAll()).wasOk());
        CHECK(savedRoom(processor).type == RoomType::Scene);
        CHECK(savedRoom(processor).identifier == "My studio");
        CHECK(savedScene(processor).overrides.empty());

        NoWaveAudioProcessor off;
        loadPreset(off);
        REQUIRE(off.editRoom(furnishing(false)).wasOk());
        REQUIRE(off.editRoom(resetAll()).wasOk());
        CHECK(savedRoom(off).type == RoomType::Scene);
    }
}
