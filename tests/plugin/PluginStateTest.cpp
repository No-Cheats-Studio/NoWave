// Plugin state format v1 (stateFormat="1", embedded scene, migration of 0.9.2 states, hostile
// blobs; phase-3 plan 3.2 "State-Format", P3-11, label state). From the first save on a state is
// byte-stable: save(load(save(x))) == save(x) (P5-04).
//
// The fixture tests/plugin/data/state-0.9.2.bin is the unversioned state of NoWave 0.9.2: the APVTS
// tree written by juce::AudioProcessor::copyXmlToBinary with the 0.9.2 parameter set (no sc*
// parameters). It was written by the hidden test "[.p311-fixture]" below.
// The fixture tests/plugin/data/state-0.9.4.bin is a format-1 state written by NoWave 0.9.4 (base
// 0cbbabf, before the P5-04 canonical values): the studio preset (CPU) whose first piece was moved
// 20 cm in x and z (so a scene "Treated Studio" with one override), gain -6.5 dB, dry/wet 35 %,
// source x 1.25 m and yaw 37.1 degrees, receiver EQ mid 2.3 dB; the receiver's EQ mid frequency
// keeps its default.

#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "state/StateFormat.h"

#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneJson.h>
#include <nowave/scene/SceneFileLoader.h>
#include <nowave/version.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
using nowave::ParamIDs::sidechains;
using nowave::plugintest::setParameter;
using nowave::state::readState;
using nowave::state::RoomRef;
using Catch::Approx;

constexpr std::uint32_t kXmlMagic = 0x21324356;

// A small room without furniture: builds in milliseconds.
constexpr const char* kTestSceneJson = R"({
  "format": "nowave-scene",
  "version": 1,
  "name": "P3-11 test room",
  "description": "5 x 4 x 2.6 m, concrete, no furniture",
  "room": {
    "width": 5.0,
    "length": 4.0,
    "height": 2.6,
    "floorPlan": { "type": "regular", "walls": 4, "rotationDegrees": 0.0 },
    "patchSize": 1.0,
    "seed": 3,
    "walls": [ { "material": "concrete_rough", "fill": true } ],
    "floor": [ { "material": "concrete_floor", "fill": true } ],
    "ceiling": [ { "material": "concrete_rough", "fill": true } ]
  },
  "furnishing": { "enabled": false, "style": "garage", "density": 0.0, "seed": 1, "keepClear": [] },
  "furniture": { "overrides": [], "added": [] },
  "materials": []
})";

// A 4 x 3 x 5 m box, faces inwards.
constexpr const char* kBoxObj = "v -2 0 -2.5\nv 2 0 -2.5\nv 2 0 2.5\nv -2 0 2.5\n"
                                "v -2 3 -2.5\nv 2 3 -2.5\nv 2 3 2.5\nv -2 3 2.5\n"
                                "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\nf 1 5 6\nf 1 6 2\n"
                                "f 2 6 7\nf 2 7 3\nf 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n";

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

/** Empty if both blobs are equal, otherwise the bytes around the first difference (readable). */
std::string difference(const juce::MemoryBlock& actual, const juce::MemoryBlock& expected)
{
    const std::string a(static_cast<const char*>(actual.getData()), actual.getSize());
    const std::string e(static_cast<const char*>(expected.getData()), expected.getSize());
    if (a == e)
        return {};
    std::size_t at = 8; // the length field differs whenever the sizes do
    while (at < a.size() && at < e.size() && a[at] == e[at])
        ++at;
    const auto from = at < 80 ? std::size_t { 0 } : at - 80;
    return "sizes " + std::to_string(a.size()) + "/" + std::to_string(e.size()) + ", first difference at byte "
           + std::to_string(at) + " | actual: ..." + a.substr(from, 200) + " | expected: ..." + e.substr(from, 200);
}

nowave::state::StateReadResult read(const juce::MemoryBlock& block)
{
    return readState(block.getData(), block.getSize());
}

/** The stored room settings for `roomKey` in a parameter tree of readState(); invalid if none. */
juce::ValueTree roomEntry(const juce::ValueTree& parameters, const std::string& roomKey)
{
    return parameters.getChildWithName("RoomAudioSettings").getChildWithProperty("roomKey", juce::String(roomKey));
}

/** save(load(blob)): what a fresh processor that loads `blob` saves. */
juce::MemoryBlock resaved(const juce::MemoryBlock& blob)
{
    NoWaveAudioProcessor fresh;
    fresh.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
    return stateOf(fresh);
}

/** Empty if a fresh processor that loads `blob` saves exactly `blob` again (P5-04), otherwise where. */
std::string reloadDifference(const juce::MemoryBlock& blob)
{
    return difference(resaved(blob), blob);
}

/** The XML text of a blob (between the 8-byte header and the closing NUL). */
std::string xmlOf(const juce::MemoryBlock& block)
{
    REQUIRE(block.getSize() > 9);
    return std::string(static_cast<const char*>(block.getData()) + 8, block.getSize() - 9);
}

/** The JUCE XML envelope (magic, length, text, NUL) around `xml`. */
juce::MemoryBlock envelope(std::string_view xml)
{
    juce::MemoryOutputStream out;
    out.writeInt(static_cast<int>(kXmlMagic));
    out.writeInt(static_cast<int>(xml.size()));
    out.write(xml.data(), xml.size());
    out.writeByte(0);
    return out.getMemoryBlock();
}

/** `text` with its only occurrence of `what` replaced. */
std::string replaced(std::string text, std::string_view what, std::string_view with)
{
    const auto at = text.find(what);
    REQUIRE(at != std::string::npos);
    REQUIRE(text.find(what, at + 1) == std::string::npos);
    return text.replace(at, what.size(), with);
}

float valueOf(NoWaveAudioProcessor& processor, const char* id)
{
    return processor.getAPVTS().getRawParameterValue(id)->load();
}

juce::String roomType(NoWaveAudioProcessor& processor)
{
    return processor.getAPVTS().state.getProperty(nowave::StateProps::roomSourceType).toString();
}

juce::String roomId(NoWaveAudioProcessor& processor)
{
    return processor.getAPVTS().state.getProperty(nowave::StateProps::roomIdentifier).toString();
}

/** Every parameter value finite and within 0..1 (normalised). */
bool parametersSane(NoWaveAudioProcessor& processor)
{
    for (auto* parameter : processor.getParameters())
    {
        const float value = parameter->getValue();
        if (!std::isfinite(value) || value < 0.0f || value > 1.0f)
            return false;
    }
    return true;
}

/** Same value in every parameter. */
bool sameParameters(NoWaveAudioProcessor& a, NoWaveAudioProcessor& b)
{
    const auto& pa = a.getParameters();
    const auto& pb = b.getParameters();
    if (pa.size() != pb.size())
        return false;
    for (int i = 0; i < pa.size(); ++i)
        if (pa[i]->getValue() != pb[i]->getValue())
            return false;
    return true;
}

nowave::SceneDocument testScene()
{
    auto parsed = nowave::parseSceneJson(kTestSceneJson);
    INFO((parsed.diagnostics.empty() ? std::string() : parsed.diagnostics.front().message));
    REQUIRE(parsed.ok());
    return *parsed.value;
}

std::filesystem::path fixturePath(const char* name = "state-0.9.2.bin")
{
    return std::filesystem::path(__FILE__).parent_path() / "data" / name;
}

juce::MemoryBlock readFixture(const char* name = "state-0.9.2.bin")
{
    const auto path = fixturePath(name);
    INFO(path.string());
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REQUIRE(bytes.size() > 9);
    return juce::MemoryBlock(bytes.data(), bytes.size());
}

/**
 * A valid format-1 state of a processor with gain -20 dB and no room; `insideRoot` is inserted in
 * front of the ROOM element and `room` replaces it.
 */
std::string otherStateXml(std::string_view insideRoot = {}, std::string_view room = "<ROOM type=\"none\"/>")
{
    NoWaveAudioProcessor other;
    setParameter(other, nowave::ParamIDs::gain, -20.0f);
    const auto xml = xmlOf(stateOf(other));
    return replaced(xml, "<ROOM type=\"none\"/>", std::string(insideRoot) + std::string(room));
}

double secondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

#if defined(NDEBUG)
constexpr double kMaxReadSeconds = 2.0;
#else
constexpr double kMaxReadSeconds = 20.0;
#endif
} // namespace

TEST_CASE("State format 1: round trip with a preset, a file and a scene", "[plugin][state]")
{
    using namespace nowave;

    SECTION("preset")
    {
        NoWaveAudioProcessor source;
        source.setDevice(DeviceId::cpu());
        setParameter(source, ParamIDs::gain, -6.5f);
        setParameter(source, ParamIDs::dryWet, 35.0f);
        setParameter(source, sidechains[0].enabled, 1.0f);
        setParameter(source, sidechains[1].x, 1.25f);
        source.setRoomMesh(RoomPresets::createMesh(RoomPresetId::LivingRoom), "preset", "living_room");
        const auto blob = stateOf(source);

        const auto xml = xmlOf(blob);
        CHECK(xml.find("<NOWAVE_STATE stateFormat=\"1\" nowaveVersion=\"" NOWAVE_VERSION_STRING "\" gpuDevice=\"cpu\">")
              != std::string::npos);
        CHECK(xml.find("<ROOM type=\"preset\" id=\"living_room\"/></NOWAVE_STATE>") != std::string::npos);
        CHECK(xml.find("roomSourceType") == std::string::npos); // the room is the ROOM element now
        const auto result = read(blob);
        REQUIRE(result.ok);
        CHECK(result.formatVersion == 1);
        CHECK(result.nowaveVersion == NOWAVE_VERSION_STRING);
        CHECK(result.warnings.isEmpty());
        CHECK(result.content.room.type == RoomRef::Type::Preset);
        CHECK(result.content.room.identifier == "living_room");

        NoWaveAudioProcessor restored;
        load(restored, blob);
        CHECK(sameParameters(source, restored));
        CHECK(valueOf(restored, ParamIDs::gain) == Approx(-6.5f));
        CHECK(valueOf(restored, sidechains[0].enabled) == 1.0f);
        CHECK(valueOf(restored, sidechains[1].x) == Approx(1.25f).margin(1e-4));
        CHECK(restored.getDevice() == DeviceId::cpu());
        CHECK(roomType(restored) == "preset");
        CHECK(roomId(restored) == "living_room");
        CHECK(restored.getRoomMesh() != nullptr);
        CHECK(difference(stateOf(restored), blob) == ""); // byte-identical (P5-04)
    }
    SECTION("file")
    {
        juce::TemporaryFile obj(".obj");
        REQUIRE(obj.getFile().replaceWithText(kBoxObj));
        const auto path = obj.getFile().getFullPathName();
        const auto loaded = SceneFileLoader::loadFromFile(path.toStdString());
        REQUIRE(loaded.success);
        NoWaveAudioProcessor source;
        source.setDevice(DeviceId::cpu());
        setParameter(source, ParamIDs::dryWet, 70.0f);
        source.setRoomMesh(loaded.mesh, "file", path);
        const auto blob = stateOf(source);

        const auto result = read(blob);
        REQUIRE(result.ok);
        CHECK(result.content.room.type == RoomRef::Type::File);
        CHECK(result.content.room.identifier == path);

        NoWaveAudioProcessor restored;
        load(restored, blob);
        CHECK(sameParameters(source, restored));
        CHECK(roomType(restored) == "file");
        CHECK(roomId(restored) == path);
        REQUIRE(restored.getRoomMesh() != nullptr);
        CHECK(restored.getRoomMesh()->triangles.size() == loaded.mesh->triangles.size());
        CHECK(difference(stateOf(restored), blob) == ""); // byte-identical (P5-04)
    }
    SECTION("scene")
    {
        const auto scene = testScene();
        NoWaveAudioProcessor source;
        source.setDevice(DeviceId::cpu());
        setParameter(source, ParamIDs::gain, -3.0f);
        const auto set = source.setRoomScene(scene);
        INFO(set.getErrorMessage());
        REQUIRE(set.wasOk());
        REQUIRE(source.getRoomMesh() != nullptr);
        CHECK(roomType(source) == "scene");
        CHECK(roomId(source) == "P3-11 test room");
        const auto blob = stateOf(source);

        CHECK(xmlOf(blob).find("<ROOM type=\"scene\" id=\"P3-11 test room\"><![CDATA[{") != std::string::npos);
        const auto result = read(blob);
        REQUIRE(result.ok);
        CHECK(result.content.room.type == RoomRef::Type::Scene);
        CHECK(result.content.room.sceneJson == writeSceneJson(scene));

        NoWaveAudioProcessor restored;
        load(restored, blob);
        CHECK(sameParameters(source, restored));
        CHECK(roomType(restored) == "scene");
        CHECK(roomId(restored) == "P3-11 test room");
        REQUIRE(restored.getRoomMesh() != nullptr);
        CHECK(restored.getRoomMesh()->triangles.size() == source.getRoomMesh()->triangles.size());
        CHECK(difference(stateOf(restored), blob) == ""); // byte-identical (P5-04)
    }
    SECTION("a scene whose JSON contains ]]> survives the CDATA split")
    {
        auto scene = testScene();
        scene.name = "A]]>B";
        NoWaveAudioProcessor source;
        source.setDevice(DeviceId::cpu());
        REQUIRE(source.setRoomScene(scene).wasOk());
        const auto blob = stateOf(source);
        const auto result = read(blob);
        REQUIRE(result.ok);
        CHECK(result.content.room.identifier == "A]]>B");
        CHECK(result.content.room.sceneJson == writeSceneJson(scene));
        NoWaveAudioProcessor restored;
        load(restored, blob);
        CHECK(restored.getRoomMesh() != nullptr);
        CHECK(difference(stateOf(restored), blob) == ""); // byte-identical (P5-04)
    }
    SECTION("every parameter is stored with its value, also after a state that left most of them out")
    {
        // Missing PARAMs load as defaults; the APVTS then keeps them without a value until they
        // change. Saved again, each must carry its value (a later version may change a default).
        NoWaveAudioProcessor processor;
        load(processor, envelope("<NOWAVE_STATE stateFormat=\"1\"><PARAM id=\"gain\" value=\"-6.0\"/>"
                                 "<ROOM type=\"none\"/></NOWAVE_STATE>"));
        REQUIRE(valueOf(processor, ParamIDs::gain) == Approx(-6.0f));
        const auto result = read(stateOf(processor));
        REQUIRE(result.ok);
        int stored = 0;
        for (const auto& child : result.content.parameters)
            if (child.hasType("PARAM"))
                ++stored;
        CHECK(stored == processor.getParameters().size());
    }
    SECTION("a scene that does not build leaves the room as it was")
    {
        auto scene = testScene();
        scene.room.walls.front().materialId = "no_such_material";
        NoWaveAudioProcessor processor;
        processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset", "studio");
        const auto mesh = processor.getRoomMesh();
        const auto set = processor.setRoomScene(scene);
        CHECK_FALSE(set.wasOk());
        CHECK(set.getErrorMessage().isNotEmpty());
        CHECK(processor.getRoomMesh() == mesh);
        CHECK(roomType(processor) == "preset");
    }
}

TEST_CASE("The 0.9.2 fixture loads its parameters and its preset", "[plugin][state]")
{
    using namespace nowave;
    const auto blob = readFixture();
    const auto xml = xmlOf(blob);
    CHECK(xml.rfind("<?xml version=\"1.0\" encoding=\"UTF-8\"?> <Parameters ", 0) == 0);
    CHECK(xml.find("roomSourceType=\"preset\" roomIdentifier=\"living_room\"") != std::string::npos);
    CHECK(xml.find("stateFormat") == std::string::npos);
    CHECK(xml.find("sc1_") == std::string::npos); // the 0.9.2 parameter set

    const auto result = read(blob);
    REQUIRE(result.ok);
    CHECK(result.formatVersion == 0);
    CHECK(result.content.room.type == RoomRef::Type::Preset);
    CHECK(result.content.room.identifier == "living_room");
    CHECK(result.content.gpuDevice == "cpu");

    NoWaveAudioProcessor restored;
    load(restored, blob);
    CHECK(valueOf(restored, ParamIDs::gain) == Approx(-6.5f));
    CHECK(valueOf(restored, ParamIDs::dryWet) == Approx(35.0f));
    CHECK(valueOf(restored, ParamIDs::srcX) == Approx(1.25f).margin(1e-4));
    CHECK(valueOf(restored, ParamIDs::outputType) == 1.0f);
    CHECK(restored.getDevice() == DeviceId::cpu());
    CHECK(roomType(restored) == "preset");
    CHECK(roomId(restored) == "living_room");
    CHECK(restored.getRoomMesh() != nullptr);
    // Parameters the fixture does not know keep their defaults.
    NoWaveAudioProcessor defaults;
    CHECK(valueOf(restored, sidechains[0].enabled) == valueOf(defaults, sidechains[0].enabled));
    CHECK(valueOf(restored, sidechains[2].z) == valueOf(defaults, sidechains[2].z));

    // Saved again, it is format 1 with the same values.
    const auto migrated = stateOf(restored);
    const auto again = read(migrated);
    REQUIRE(again.ok);
    CHECK(again.formatVersion == 1);
    NoWaveAudioProcessor reloaded;
    load(reloaded, migrated);
    CHECK(sameParameters(restored, reloaded));
    CHECK(roomId(reloaded) == "living_room");
}

TEST_CASE("stateFormat 2 loads the known parts with a warning", "[plugin][state]")
{
    using namespace nowave;
    NoWaveAudioProcessor source;
    setParameter(source, ParamIDs::gain, -12.0f);
    source.setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset", "studio");
    auto xml = xmlOf(stateOf(source));
    xml = replaced(xml, "stateFormat=\"1\"", "stateFormat=\"2\" futureFlag=\"on\"");
    xml = replaced(xml, "<ROOM ", "<FUTURE_PART level=\"3\"><DETAIL/></FUTURE_PART><PARAM id=\"future_param\" value=\"1.0\"/><ROOM ");
    const auto blob = envelope(xml);

    const auto result = read(blob);
    REQUIRE(result.ok);
    CHECK(result.formatVersion == 2);
    const auto warnings = result.warnings.joinIntoString("\n");
    INFO(warnings);
    CHECK(warnings.contains("State format 2 is newer than 1"));
    CHECK(warnings.contains("FUTURE_PART"));
    CHECK(warnings.contains("unknown attribute"));

    NoWaveAudioProcessor restored;
    load(restored, blob);
    CHECK(valueOf(restored, ParamIDs::gain) == Approx(-12.0f));
    CHECK(roomType(restored) == "preset");
    CHECK(roomId(restored) == "studio");
    CHECK(restored.getRoomMesh() != nullptr);
    // Unknown parameters are dropped, not carried along.
    CHECK(xmlOf(stateOf(restored)).find("future_param") == std::string::npos);
}

TEST_CASE("1000 deterministic random and truncated blobs: no crash, the state stays the defaults or the last valid one",
          "[plugin][state]")
{
    using namespace nowave;
    // Bases: format 1 without a room, format 1 with a scene, the 0.9.2 fixture.
    std::vector<juce::MemoryBlock> bases;
    {
        NoWaveAudioProcessor source;
        setParameter(source, ParamIDs::gain, -9.0f);
        setParameter(source, sidechains[2].enabled, 1.0f);
        bases.push_back(stateOf(source));
        REQUIRE(source.setRoomScene(testScene()).wasOk());
        bases.push_back(stateOf(source));
    }
    bases.push_back(readFixture());

    std::mt19937 random(0x0311u); // the raw engine output is the same on every platform
    auto below = [&random](std::size_t n) { return n == 0 ? std::size_t { 0 } : static_cast<std::size_t>(random() % n); };
    const std::vector<std::string> fragments { "<a>", "</ROOM>", "&#0;", "<!DOCTYPE x>", "]]>", "<![CDATA[", "\xff",
                                               "nan", "&bogus;", "<!--", "\"", "<PARAM id=\"gain\" value=\"1e999\"/>",
                                               "stateFormat=\"9\"", "\xc0\x80", "/>", "<ROOM type=\"scene\" id=\"x\">" };

    NoWaveAudioProcessor processor;
    const auto defaults = stateOf(processor);
    auto last = defaults;
    int accepted = 0, rejected = 0, changedWhenRejected = 0, insane = 0, firstBad = -1;
    for (int i = 0; i < 1000; ++i)
    {
        const auto& base = bases[static_cast<std::size_t>(i) % bases.size()];
        std::string bytes(static_cast<const char*>(base.getData()), base.getSize());
        switch (i % 5)
        {
        case 0: // truncated
            bytes.resize(below(bytes.size()));
            break;
        case 1: // random bytes changed
            for (std::size_t k = 1 + below(8); k > 0; --k)
                bytes[below(bytes.size())] = static_cast<char>(random() & 0xFFu);
            break;
        case 2: // XML specials
            for (std::size_t k = 1 + below(4); k > 0; --k)
                bytes[8 + below(bytes.size() - 8)] = "<>&\"'/![]=;#x0"[below(14)];
            break;
        case 3: // fragments inserted
            for (std::size_t k = 1 + below(3); k > 0; --k)
                bytes.insert(8 + below(bytes.size() - 8), fragments[below(fragments.size())]);
            break;
        default: // header: length, magic, or noise behind a valid header
            if (below(3) == 0)
                bytes[4 + below(4)] = static_cast<char>(random() & 0xFFu);
            else if (below(2) == 0)
                bytes[below(4)] = static_cast<char>(random() & 0xFFu);
            else
                for (std::size_t k = 8; k < bytes.size(); ++k)
                    bytes[k] = static_cast<char>(random() & 0xFFu);
            break;
        }
        const auto blob = juce::MemoryBlock(bytes.data(), bytes.size());
        const auto result = read(blob);
        load(processor, blob);
        const auto now = stateOf(processor);
        if (result.ok)
        {
            ++accepted;
            last = now;
        }
        else
        {
            ++rejected;
            if (now != last)
            {
                ++changedWhenRejected;
                if (firstBad < 0)
                    firstBad = i;
            }
        }
        if (!parametersSane(processor))
        {
            ++insane;
            if (firstBad < 0)
                firstBad = i;
        }
    }
    INFO("accepted " << accepted << ", rejected " << rejected << ", first bad blob " << firstBad);
    CHECK(changedWhenRejected == 0);
    CHECK(insane == 0);
    CHECK(accepted > 0); // both paths ran
    CHECK(rejected > 500);

    // A fresh processor keeps its defaults with every rejected kind of blob.
    NoWaveAudioProcessor fresh;
    for (const auto& broken : { juce::MemoryBlock(), juce::MemoryBlock(8, true), envelope("<NOWAVE_STATE stateFormat=\"1\">"),
                                envelope("garbage") })
    {
        fresh.setStateInformation(broken.getData(), static_cast<int>(broken.getSize()));
        CHECK(difference(stateOf(fresh), defaults) == "");
    }
}

TEST_CASE("An embedded scene larger than 4 MiB is rejected and the room stays", "[plugin][state]")
{
    using namespace nowave;
    NoWaveAudioProcessor processor;
    processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset", "studio");
    setParameter(processor, ParamIDs::gain, -3.0f);
    const auto mesh = processor.getRoomMesh();
    const auto before = stateOf(processor);

    // The scene JSON padded with spaces (valid JSON) to `bytes`.
    const auto json = writeSceneJson(testScene());
    auto stateWithScene = [&json](std::size_t bytes)
    {
        REQUIRE(bytes >= json.size());
        const std::string room = "<ROOM type=\"scene\" id=\"Big\"><![CDATA[" + json + std::string(bytes - json.size(), ' ')
                                 + "]]></ROOM>";
        return envelope(otherStateXml({}, room));
    };

    SECTION("one byte over the limit: rejected, state and room unchanged")
    {
        const auto blob = stateWithScene(kSceneJsonMaxBytes + 1);
        CHECK(blob.getSize() < state::kStateMaxBytes); // only the scene limit applies
        const auto result = read(blob);
        CHECK_FALSE(result.ok);
        CHECK(result.warnings.joinIntoString("\n").contains("scene is larger than 4 MiB"));
        load(processor, blob);
        CHECK(processor.getRoomMesh() == mesh);
        CHECK(roomType(processor) == "preset");
        CHECK(valueOf(processor, ParamIDs::gain) == Approx(-3.0f));
        CHECK(difference(stateOf(processor), before) == "");
    }
    SECTION("exactly the limit: the scene becomes the room")
    {
        const auto blob = stateWithScene(kSceneJsonMaxBytes);
        REQUIRE(read(blob).ok);
        load(processor, blob);
        CHECK(roomType(processor) == "scene");
        CHECK(processor.getRoomMesh() != nullptr);
        CHECK(processor.getRoomMesh() != mesh);
        CHECK(valueOf(processor, ParamIDs::gain) == Approx(-20.0f));
    }
}

TEST_CASE("A blob larger than 8 MiB is rejected", "[plugin][state]")
{
    using namespace nowave;
    NoWaveAudioProcessor processor;
    processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset", "studio");
    setParameter(processor, ParamIDs::gain, -3.0f);
    const auto before = stateOf(processor);

    // A valid state padded with a comment to exactly `size` bytes.
    const auto plain = otherStateXml();
    auto stateOfSize = [&plain](std::size_t size)
    {
        const std::size_t fixed = 8 + plain.size() + 1 + 7; // header, text, NUL, "<!--" "-->"
        REQUIRE(size > fixed);
        auto blob = envelope(otherStateXml("<!--" + std::string(size - fixed, 'x') + "-->"));
        REQUIRE(blob.getSize() == size);
        return blob;
    };

    SECTION("8 MiB + 1 byte: rejected, nothing changes")
    {
        const auto blob = stateOfSize(state::kStateMaxBytes + 1);
        const auto result = read(blob);
        CHECK_FALSE(result.ok);
        CHECK(result.warnings.joinIntoString("\n").contains("larger than 8 MiB"));
        load(processor, blob);
        CHECK(valueOf(processor, ParamIDs::gain) == Approx(-3.0f));
        CHECK(difference(stateOf(processor), before) == "");
    }
    SECTION("exactly 8 MiB: loaded")
    {
        const auto blob = stateOfSize(state::kStateMaxBytes);
        REQUIRE(read(blob).ok);
        load(processor, blob);
        CHECK(valueOf(processor, ParamIDs::gain) == Approx(-20.0f));
    }
}

TEST_CASE("Hostile blobs are rejected quickly and never crash: depth, DTD, entities, names, counts, UTF-8",
          "[plugin][state]")
{
    using namespace nowave;
    const std::string head = "<?xml version=\"1.0\" encoding=\"UTF-8\"?> <NOWAVE_STATE stateFormat=\"1\">";
    const std::string tail = "</NOWAVE_STATE>";
    auto repeated = [](std::string_view piece, std::size_t count)
    {
        std::string text;
        text.reserve(piece.size() * count);
        for (std::size_t i = 0; i < count; ++i)
            text += piece;
        return text;
    };
    auto nested = [&repeated](std::size_t depth) { return repeated("<a>", depth) + repeated("</a>", depth); };
    std::string manyNames;
    for (int i = 0; i < 1100; ++i)
        manyNames += "<e n" + std::to_string(i) + "=\"1\"/>";

    struct Case
    {
        const char* name;
        std::string xml;
    };
    const std::vector<Case> cases {
        { "unclosed nesting of almost 8 MiB", head + repeated("<a>", (state::kStateMaxBytes - 200) / 3) },
        // Well-formed and below the element limit: only the depth limit stops it before JUCE's
        // recursive parser (stack overflow).
        { "well-formed nesting of 60000 levels", head + nested(60000) + tail },
        { "nesting one level too deep", head + nested(state::kStateMaxDepth) + tail },
        { "DTD with an entity", "<!DOCTYPE NOWAVE_STATE [<!ENTITY a \"aaaaaaaaaa\">]>" + head
                                    + "<PARAM id=\"gain\" value=\"&a;\"/>" + tail },
        { "unknown entity", head + "<PARAM id=\"gain&x;\" value=\"1\"/>" + tail },
        { "character reference 0", head + "<PARAM id=\"&#0;\" value=\"1\"/>" + tail },
        { "surrogate character reference", head + "<PARAM id=\"&#xD800;\" value=\"1\"/>" + tail },
        { "more distinct attribute names than allowed", head + manyNames + tail },
        { "more attributes on one element than allowed",
          head + "<e " + repeated("a=\"1\" ", 1) + [] {
              std::string s;
              for (int i = 0; i < 600; ++i)
                  s += "b" + std::to_string(i) + "=\"1\" ";
              return s;
          }() + "/>" + tail },
        { "duplicate attribute", head + "<PARAM id=\"gain\" id=\"dry_wet\" value=\"1\"/>" + tail },
        { "more elements than allowed", head + repeated("<e/>", state::kStateMaxElements + 1) + tail },
        { "invalid UTF-8", head + "<PARAM id=\"g\xff\" value=\"1\"/>" + tail },
        { "overlong UTF-8", head + "<PARAM id=\"\xc0\xaf\" value=\"1\"/>" + tail },
        { "unterminated CDATA", head + "<ROOM type=\"scene\" id=\"x\"><![CDATA[{" },
        { "unterminated comment", head + "<!-- " + tail },
        { "mismatched end tag", head + "<a></b>" + tail },
        { "second root element", head + tail + "<NOWAVE_STATE stateFormat=\"1\"/>" },
        { "text before the root", "x" + head + tail },
        { "byte order mark", "\xEF\xBB\xBF" + head + tail },
        { "unknown root element", "<SOMETHING/>" },
        { "stateFormat missing", "<NOWAVE_STATE/>" },
        { "stateFormat not a number", "<NOWAVE_STATE stateFormat=\"1.5\"/>" },
        { "stateFormat 0 on the new root", "<NOWAVE_STATE stateFormat=\"0\"/>" },
    };

    NoWaveAudioProcessor processor;
    setParameter(processor, ParamIDs::gain, -3.0f);
    const auto before = stateOf(processor);
    for (const auto& hostile : cases)
    {
        INFO(hostile.name);
        const auto blob = envelope(hostile.xml);
        const auto start = std::chrono::steady_clock::now();
        const auto result = read(blob);
        const double seconds = secondsSince(start);
        CHECK_FALSE(result.ok);
        CHECK(seconds < kMaxReadSeconds);
        CHECK(result.warnings.joinIntoString("\n").contains("State rejected"));
        load(processor, blob);
        CHECK(difference(stateOf(processor), before) == "");
    }

    SECTION("nesting up to the limit is still read")
    {
        const auto result = read(envelope(head + nested(state::kStateMaxDepth - 1) + tail));
        CHECK(result.ok);
    }
    SECTION("the largest room settings within the limits load and save quickly")
    {
        // 1024 room entries with 250 attributes each (setting a property is linear per entry).
        std::string entries;
        for (std::size_t room = 0; room < state::kStateMaxRoomSettings; ++room)
        {
            entries += "<Room roomKey=\"preset|r" + std::to_string(room) + "\"";
            for (int attribute = 0; attribute < 250; ++attribute)
                entries += " a" + std::to_string(attribute) + "=\"1\"";
            entries += "/>";
        }
        const auto blob = envelope(head + "<RoomAudioSettings>" + entries + "</RoomAudioSettings><ROOM type=\"none\"/>" + tail);
        REQUIRE(blob.getSize() < state::kStateMaxBytes);
        const auto start = std::chrono::steady_clock::now();
        CHECK(read(blob).ok);
        NoWaveAudioProcessor other;
        load(other, blob);
        const auto saved = stateOf(other);
        const auto again = read(saved);
        const double seconds = secondsSince(start);
        INFO("read, load, save and read again: " << seconds << " s, saved " << saved.getSize() << " bytes");
        REQUIRE(again.ok);
        CHECK(again.content.parameters.getChildWithName("RoomAudioSettings").getNumChildren()
              == static_cast<int>(state::kStateMaxRoomSettings));
        CHECK(seconds < 2.0 * kMaxReadSeconds);
    }
    SECTION("a length field beyond the data and a NUL inside are handled like JUCE")
    {
        auto blob = envelope(head + tail);
        static_cast<std::uint32_t*>(blob.getData())[1] = 0x7FFFFFFFu; // little-endian hosts (CI too)
        CHECK(read(blob).ok);                                         // the text ends with the data
        auto cut = envelope(head + std::string(1, '\0') + tail);
        CHECK_FALSE(read(cut).ok); // the text ends at the NUL: unterminated
    }
}

TEST_CASE("Values that are not finite numbers are dropped: the parameters stay finite", "[plugin][state]")
{
    using namespace nowave;
    const std::string params = "<PARAM id=\"gain\" value=\"nan\"/>"
                               "<PARAM id=\"gain\" value=\"-3\"/>"
                               "<PARAM id=\"dry_wet\" value=\"inf\"/>"
                               "<PARAM id=\"src_x\" value=\"1e999\"/>"
                               "<PARAM id=\"src_y\" value=\"0x10\"/>"
                               "<PARAM id=\"input_gain\" value=\" 2\"/>"
                               "<PARAM value=\"1\"/>"
                               "<PARAM id=\"output_type\" value=\"1e2\"/>"
                               "<RoomAudioSettings><Room roomKey=\"preset|studio\" src_x=\"nan\" src_z=\"2.5\" "
                               "base64:src_y=\"AAAA\"/></RoomAudioSettings>";
    const auto blob = envelope("<NOWAVE_STATE stateFormat=\"1\" gpuDevice=\"cpu\">" + params
                               + "<ROOM type=\"preset\" id=\"studio\"/></NOWAVE_STATE>");
    const auto result = read(blob);
    REQUIRE(result.ok);
    INFO(result.warnings.joinIntoString("\n"));
    CHECK(result.warnings.joinIntoString("\n").contains("parameter(s) without id or finite value"));

    NoWaveAudioProcessor defaults;
    NoWaveAudioProcessor processor;
    load(processor, blob);
    CHECK(parametersSane(processor));
    CHECK(valueOf(processor, ParamIDs::gain) == Approx(-3.0f));
    CHECK(valueOf(processor, ParamIDs::dryWet) == valueOf(defaults, ParamIDs::dryWet));
    CHECK(valueOf(processor, ParamIDs::srcY) == valueOf(defaults, ParamIDs::srcY));
    CHECK(valueOf(processor, ParamIDs::inputGain) == valueOf(defaults, ParamIDs::inputGain));
    CHECK(valueOf(processor, ParamIDs::outputType) == 2.0f); // 100 clamped to the last choice
    // The room entry: src_z taken over, the broken values not.
    CHECK(valueOf(processor, ParamIDs::srcZ) == Approx(2.5f).margin(1e-4));
    CHECK(valueOf(processor, ParamIDs::srcX) == valueOf(defaults, ParamIDs::srcX));
    CHECK(xmlOf(stateOf(processor)).find("nan") == std::string::npos);
}

TEST_CASE("Unknown room types, over-long identifiers and odd rooms load without a room, never as a path",
          "[plugin][state]")
{
    using namespace nowave;
    auto stateWithRoom = [](const std::string& room)
    { return envelope(otherStateXml({}, room)); };

    NoWaveAudioProcessor processor;
    SECTION("unknown type")
    {
        const auto blob = stateWithRoom("<ROOM type=\"cloud\" id=\"https://example.invalid/room\"/>");
        const auto result = read(blob);
        REQUIRE(result.ok);
        CHECK(result.content.room.type == RoomRef::Type::None);
        load(processor, blob);
        CHECK(roomType(processor) == "none");
        CHECK(roomId(processor).isEmpty());
        CHECK(processor.getRoomMesh() == nullptr);
        CHECK(valueOf(processor, ParamIDs::gain) == Approx(-20.0f));
    }
    SECTION("over-long identifier")
    {
        const auto blob = stateWithRoom("<ROOM type=\"file\" id=\"" + std::string(state::kStateMaxRoomIdentifierBytes + 1, 'a')
                                        + ".obj\"/>");
        const auto result = read(blob);
        REQUIRE(result.ok);
        CHECK(result.content.room.type == RoomRef::Type::None);
        load(processor, blob);
        CHECK(processor.getRoomMesh() == nullptr);
    }
    SECTION("a file that is not there, a scene without JSON, a broken scene")
    {
        for (const std::string& room : { std::string("<ROOM type=\"file\" id=\"no_such_dir/no_such_room.obj\"/>"),
                                        std::string("<ROOM type=\"scene\" id=\"empty\"></ROOM>"),
                                        std::string("<ROOM type=\"scene\" id=\"broken\"><![CDATA[{\"format\": 1]]></ROOM>") })
        {
            INFO(room);
            const auto blob = stateWithRoom(room);
            REQUIRE(read(blob).ok);
            load(processor, blob);
            CHECK(processor.getRoomMesh() == nullptr);
            CHECK(valueOf(processor, ParamIDs::gain) == Approx(-20.0f));
            // Saved again, nothing grows or breaks.
            CHECK(read(stateOf(processor)).ok);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// getStateInformation on a host thread (review R5-N6): it copies apvts.state and writes nothing
// into it; the message thread changes the tree under the same lock.
// ---------------------------------------------------------------------------------------------

namespace
{
/** "type|identifier" of each room settings entry of a tree, with how often it occurs. */
std::map<juce::String, int> roomSettingsKeys(const juce::ValueTree& tree)
{
    std::map<juce::String, int> keys;
    for (const auto& room : tree.getChildWithName("RoomAudioSettings"))
        ++keys[room.getProperty("roomKey").toString()];
    return keys;
}

std::optional<float> storedGain(const juce::ValueTree& tree, const juce::String& roomKey)
{
    for (const auto& room : tree.getChildWithName("RoomAudioSettings"))
        if (room.getProperty("roomKey").toString() == roomKey && room.hasProperty(nowave::ParamIDs::gain))
            return static_cast<float>(room.getProperty(nowave::ParamIDs::gain));
    return std::nullopt;
}
} // namespace

TEST_CASE("getStateInformation only copies the processor's tree; the blob carries the current room's settings (R5-N6)",
          "[plugin][state]")
{
    using namespace nowave;
    NoWaveAudioProcessor processor;
    processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset", "studio");
    setParameter(processor, ParamIDs::gain, -7.5f);
    // Another room stores the studio's settings in the tree; the living room's are not stored yet.
    processor.setRoomMesh(RoomPresets::createMesh(RoomPresetId::LivingRoom), "preset", "living_room");
    setParameter(processor, ParamIDs::gain, -3.0f);

    // The processor's own part of the shared tree: its properties and the stored room settings.
    const auto ownPart = [&processor] {
        const auto& state = processor.getAPVTS().state;
        juce::String text;
        for (int i = 0; i < state.getNumProperties(); ++i)
            text << state.getPropertyName(i).toString() << "=" << state.getProperty(state.getPropertyName(i)).toString()
                 << "\n";
        return text + state.getChildWithName("RoomAudioSettings").toXmlString();
    };
    const auto before = ownPart();
    REQUIRE(before.contains("preset|studio"));
    REQUIRE_FALSE(before.contains("preset|living_room"));

    const auto blob = stateOf(processor);
    CHECK(ownPart() == before); // a host thread wrote nothing into the tree

    const auto result = read(blob);
    REQUIRE(result.ok);
    CHECK(result.content.room.identifier == "living_room");
    const auto studio = storedGain(result.content.parameters, "preset|studio");
    const auto living = storedGain(result.content.parameters, "preset|living_room");
    REQUIRE(studio.has_value());
    REQUIRE(living.has_value());
    CHECK(*studio == Approx(-7.5f));
    CHECK(*living == Approx(-3.0f));

    // Loaded elsewhere: the living room with -3 dB, the studio with its -7.5 dB.
    NoWaveAudioProcessor restored;
    load(restored, blob);
    CHECK(valueOf(restored, ParamIDs::gain) == Approx(-3.0f));
    restored.setRoomMesh(RoomPresets::createMesh(RoomPresetId::Studio), "preset", "studio");
    CHECK(valueOf(restored, ParamIDs::gain) == Approx(-7.5f));
}

TEST_CASE("getStateInformation on a host thread while the message thread switches and edits rooms (R5-N6 stress)",
          "[plugin][state]")
{
    // No thread sanitizer with MSVC: many iterations and the invariants of every blob instead.
    // Each blob is readable, names a room the message thread set as one pair (type and identifier
    // from the same switch), holds settings for that room, and no room key twice.
    using namespace nowave;
    using namespace std::chrono_literals;
    NoWaveAudioProcessor processor;
    processor.setDevice(DeviceId::cpu());
    REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
    const auto view = processor.getRoomView();
    REQUIRE(view.furniture != nullptr);
    REQUIRE_FALSE(view.furniture->empty());
    RoomEdit move;
    move.kind = RoomEdit::Kind::Move;
    move.id = view.furniture->front().id;
    move.transform = view.furniture->front().transform;
    const auto home = move.transform.position;
    move.transform.position.x = home.x + 0.01f;
    REQUIRE(processor.editRoom(move).wasOk()); // the studio becomes a scene: its key is learned here
    const auto sceneKey = roomId(processor);
    REQUIRE(roomType(processor) == "scene");

    std::atomic<bool> stop { false };
    std::atomic<int> saves { 0 };
    std::mutex problemMutex;
    std::vector<std::string> problems;
    const auto report = [&](const juce::String& what) {
        const std::lock_guard<std::mutex> lock(problemMutex);
        if (problems.size() < 8)
            problems.push_back(what.toStdString());
    };

    std::thread host([&] {
        while (!stop.load(std::memory_order_acquire))
        {
            juce::MemoryBlock block;
            processor.getStateInformation(block);
            const auto result = readState(block.getData(), block.getSize());
            saves.fetch_add(1, std::memory_order_relaxed);
            if (!result.ok)
            {
                report("a blob is not readable");
                continue;
            }
            const auto& room = result.content.room;
            const juce::String key = juce::String(state::roomTypeKey(room.type)) + "|" + room.identifier;
            const bool onePair = (room.type == RoomRef::Type::File && room.identifier.startsWith("room-"))
                                 || (room.type == RoomRef::Type::Preset && room.identifier == "studio")
                                 || (room.type == RoomRef::Type::Scene && room.identifier == sceneKey
                                     && !room.sceneJson.empty());
            if (!onePair)
                report("torn room " + key);
            const auto keys = roomSettingsKeys(result.content.parameters);
            for (const auto& [stored, count] : keys)
                if (count != 1)
                    report("room settings " + stored + " " + juce::String(count) + " times");
            if (keys.count(key) == 0)
                report("no room settings for " + key);
        }
    });

    // 100 file rooms in turn, each with a gain of its own, and every 100 switches the preset with
    // two edits. The message thread notes the gain each file room had when it was left: that is
    // what the tree must hold for it. A save that wrote into the tree in the middle of a switch (the
    // next room's values restored, the old room still named) would store foreign values under it.
    constexpr int kFileRooms = 100;
    const auto mesh = RoomPresets::createMesh(RoomPresetId::LivingRoom);
    std::map<juce::String, float> gainWhenLeft;
    juce::String currentFileRoom;
    const auto leaveRoom = [&] {
        if (currentFileRoom.isNotEmpty())
            gainWhenLeft[currentFileRoom] = valueOf(processor, ParamIDs::gain);
        currentFileRoom = {};
    };
    const auto start = std::chrono::steady_clock::now();
    int switches = 0;
    // Up to 3000 switches or 8 s, and at least 200 saves (30 s at most).
    const auto elapsed = [&] { return std::chrono::steady_clock::now() - start; };
    while (((switches < 3000 && elapsed() < 8s) || saves.load() < 200) && elapsed() < 30s)
    {
        setParameter(processor, ParamIDs::gain, -static_cast<float>(switches % 37));
        leaveRoom();
        const auto id = "room-" + juce::String(switches % kFileRooms);
        processor.setRoomMesh(mesh, "file", id);
        currentFileRoom = "file|" + id;
        if (switches % 100 == 0)
        {
            // The preset, its first edit (it becomes a scene, the settings move along), an edit of the scene.
            leaveRoom();
            if (processor.loadRoomPreset(RoomPresetId::Studio).failed())
                report("the preset did not load");
            move.transform.position.x = home.x - 0.01f;
            if (processor.editRoom(move).failed())
                report("the first edit failed");
            move.transform.position.x = home.x + 0.01f;
            if (processor.editRoom(move).failed())
                report("the scene edit failed");
        }
        ++switches;
    }
    stop.store(true, std::memory_order_release);
    host.join();

    INFO(switches << " switches, " << saves.load() << " saves");
    for (const auto& problem : problems)
        UNSCOPED_INFO(problem);
    CHECK(problems.empty());
    CHECK(switches >= 300);
    CHECK(saves.load() >= 100);

    // The tree: every room key once, each file room with the gain it had when it was left.
    const auto& tree = processor.getAPVTS().state;
    for (const auto& [key, count] : roomSettingsKeys(tree))
    {
        INFO(key);
        CHECK(count == 1);
    }
    REQUIRE(gainWhenLeft.size() == static_cast<std::size_t>(kFileRooms));
    int foreign = 0;
    juce::String firstForeign;
    for (const auto& [key, gain] : gainWhenLeft)
    {
        const auto stored = storedGain(tree, key);
        if (!stored.has_value() || std::abs(*stored - gain) > 1e-3f)
        {
            if (foreign++ == 0)
                firstForeign = key + ": stored " + (stored ? juce::String(*stored) : juce::String("nothing")) + ", left with "
                               + juce::String(gain);
        }
    }
    INFO("first: " << firstForeign);
    CHECK(foreign == 0);
}

// ---------------------------------------------------------------------------------------------
// Byte-exact round trip (P5-04): the writer stores each parameter value as the parameter's JUCE
// fixed point convertFrom0to1(convertTo0to1(v)), the value a load gives the parameter back, so from
// the first save on save(load(save(x))) == save(x), memcmp of the blobs.
// ---------------------------------------------------------------------------------------------

TEST_CASE("save -> load -> save is byte-identical (P5-04)", "[plugin][state]")
{
    using namespace nowave;

    SECTION("a) the defaults, without and with a preset room")
    {
        NoWaveAudioProcessor processor;
        CHECK(reloadDifference(stateOf(processor)) == "");
        processor.setDevice(DeviceId::cpu());
        REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
        CHECK(reloadDifference(stateOf(processor)) == "");
    }
    SECTION("b) values off the parameters' grid in their own units, with a room")
    {
        // The receiver's EQ mid frequency keeps its default 1000 Hz (skewed range): the value the
        // APVTS holds before the first change is not the one a load gives it back.
        NoWaveAudioProcessor processor;
        processor.setDevice(DeviceId::cpu());
        REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
        setParameter(processor, ParamIDs::srcEqMidFreq, 1000.0f);
        setParameter(processor, ParamIDs::srcX, 1.25f);
        setParameter(processor, ParamIDs::srcY, -3.7f);
        setParameter(processor, ParamIDs::srcZ, 0.01f);
        setParameter(processor, ParamIDs::srcEqMidGain, 2.3f);
        setParameter(processor, ParamIDs::srcYaw, 37.1f);
        CHECK(reloadDifference(stateOf(processor)) == "");

        // Another room and back: the stored settings of both rooms round-trip as well.
        REQUIRE(processor.loadRoomPreset(RoomPresetId::LivingRoom).wasOk());
        setParameter(processor, ParamIDs::srcX, -3.7f);
        REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
        CHECK(valueOf(processor, ParamIDs::srcX) == Approx(1.25f).margin(1e-4));
        CHECK(reloadDifference(stateOf(processor)) == "");
    }
    SECTION("c) a scene with a moved, a removed and an added piece")
    {
        NoWaveAudioProcessor processor;
        processor.setDevice(DeviceId::cpu());
        REQUIRE(processor.loadRoomPreset(RoomPresetId::Studio).wasOk());
        const auto view = processor.getRoomView();
        REQUIRE(view.furniture != nullptr);
        REQUIRE(view.furniture->size() >= 2);
        RoomEdit move;
        move.kind = RoomEdit::Kind::Move;
        move.id = (*view.furniture)[0].id;
        move.transform = (*view.furniture)[0].transform;
        move.transform.position.x += move.transform.position.x > 0.0f ? -0.123456f : 0.123456f;
        move.transform.yawDegrees = 12.345678f;
        REQUIRE(processor.editRoom(move).wasOk());
        RoomEdit removal;
        removal.kind = RoomEdit::Kind::Remove;
        removal.id = (*view.furniture)[1].id;
        REQUIRE(processor.editRoom(removal).wasOk());
        RoomEdit addition;
        addition.kind = RoomEdit::Kind::Add;
        addition.item = "chair";
        addition.transform.position = { 0.5f, 0.0f, -0.4f };
        addition.transform.yawDegrees = 33.333333f;
        std::string id;
        REQUIRE(processor.editRoom(addition, &id).wasOk());
        REQUIRE_FALSE(id.empty());
        setParameter(processor, ParamIDs::srcY, -3.7f);
        const auto blob = stateOf(processor);
        REQUIRE(read(blob).content.room.type == RoomRef::Type::Scene);
        CHECK(reloadDifference(blob) == "");
    }
    SECTION("d) the editor size")
    {
        NoWaveAudioProcessor processor;
        processor.setEditorSize(1234, 777);
        const auto blob = stateOf(processor);
        CHECK(xmlOf(blob).find(" editorWidth=\"1234\" editorHeight=\"777\"") != std::string::npos);
        CHECK(reloadDifference(blob) == "");
        NoWaveAudioProcessor restored;
        load(restored, blob);
        CHECK(restored.getEditorSize() == std::optional<std::pair<int, int>>(std::pair { 1234, 777 }));
    }
    SECTION("e) the 0.9.2 and 0.9.4 states of tests/plugin/data are stable from their first save on")
    {
        for (const char* name : { "state-0.9.2.bin", "state-0.9.4.bin" })
        {
            INFO(name);
            const auto once = resaved(readFixture(name));
            REQUIRE(read(once).ok);
            CHECK(difference(resaved(once), once) == "");
        }
    }
}

TEST_CASE("save -> load -> save is byte-identical with every parameter at random values (P5-04)", "[plugin][state]")
{
    // Each round sets every parameter of a processor with a preset room (so the room settings are
    // stored and restored): from the host (a random normalised value), and from a state written by
    // hand (a random value in the parameter's own units, off its grid, also as the room's setting).
    using namespace nowave;
    std::mt19937 random(0x0504u); // the raw engine output is the same on every platform
    const auto unit = [&random] { return static_cast<float>(random() % 1000001u) / 1000000.0f; };
    const auto& presets = RoomPresets::getAll();
    for (int round = 0; round < 12; ++round)
    {
        const auto& preset = presets[static_cast<std::size_t>(round) % presets.size()];
        INFO("round " << round << ", " << preset.key);

        NoWaveAudioProcessor source;
        source.setDevice(DeviceId::cpu());
        REQUIRE(source.loadRoomPreset(preset.id).wasOk());
        for (auto* parameter : source.getParameters())
            parameter->setValueNotifyingHost(unit());
        CHECK(reloadDifference(stateOf(source)) == "");

        const auto randomValue = [&](const juce::String& id) {
            const auto* ranged = source.getAPVTS().getParameter(id);
            REQUIRE(ranged != nullptr);
            const auto& range = ranged->getNormalisableRange();
            const double value = range.start + (range.end - range.start) * static_cast<double>(unit());
            return juce::var(value).toString().toStdString();
        };
        std::string params, settings;
        for (auto* parameter : source.getParameters())
        {
            const auto* ranged = dynamic_cast<const juce::RangedAudioParameter*>(parameter);
            REQUIRE(ranged != nullptr);
            const auto text = randomValue(ranged->paramID);
            params += "<PARAM id=\"" + ranged->paramID.toStdString() + "\" value=\"" + text + "\"/>";
            settings += " " + ranged->paramID.toStdString() + "=\"" + text + "\"";
        }
        // Another preset's stored settings with the room parameters a save writes (their names
        // taken from the source's own entry), at other random values.
        const auto& other = presets[static_cast<std::size_t>(round + 1) % presets.size()];
        const auto ownEntry = roomEntry(read(stateOf(source)).content.parameters, std::string("preset|") + preset.key);
        REQUIRE(ownEntry.isValid());
        std::vector<juce::String> roomIds;
        std::string otherSettings;
        for (int i = 0; i < ownEntry.getNumProperties(); ++i)
        {
            const auto id = ownEntry.getPropertyName(i).toString();
            if (id == "roomKey")
                continue;
            roomIds.push_back(id);
            otherSettings += " " + id.toStdString() + "=\"" + randomValue(id) + "\"";
        }
        REQUIRE(roomIds.size() > 20);
        const auto byHand = envelope("<NOWAVE_STATE stateFormat=\"1\" gpuDevice=\"cpu\">" + params
                                     + "<RoomAudioSettings><Room roomKey=\"preset|" + preset.key + "\"" + settings
                                     + "/><Room roomKey=\"preset|" + other.key + "\"" + otherSettings
                                     + "/></RoomAudioSettings><ROOM type=\"preset\" id=\"" + preset.key
                                     + "\"/></NOWAVE_STATE>");
        REQUIRE(read(byHand).ok);
        const auto once = resaved(byHand);
        CHECK(difference(resaved(once), once) == "");

        // The other room's entry holds what a switch to that room gives the parameters (P5-04).
        NoWaveAudioProcessor switched;
        load(switched, once);
        REQUIRE(switched.loadRoomPreset(other.id).wasOk());
        const auto otherEntry = roomEntry(read(once).content.parameters, std::string("preset|") + other.key);
        REQUIRE(otherEntry.isValid());
        for (const auto& id : roomIds)
        {
            INFO(id << ", other room " << other.key);
            REQUIRE(otherEntry.hasProperty(id));
            CHECK(static_cast<float>(static_cast<double>(otherEntry.getProperty(id))) == valueOf(switched, id.toRawUTF8()));
        }
    }
}

TEST_CASE("The 0.9.4 fixture loads without loss: parameters, the edited scene and the device", "[plugin][state]")
{
    using namespace nowave;
    const auto blob = readFixture("state-0.9.4.bin");
    const auto result = read(blob);
    REQUIRE(result.ok);
    CHECK(result.formatVersion == 1);
    CHECK(result.nowaveVersion == "0.9.4");
    CHECK(result.warnings.isEmpty());
    REQUIRE(result.content.room.type == RoomRef::Type::Scene);
    CHECK(result.content.room.identifier == "Treated Studio");
    const auto scene = parseSceneJson(result.content.room.sceneJson);
    REQUIRE(scene.ok());
    REQUIRE(scene.value->overrides.size() == 1);

    NoWaveAudioProcessor restored;
    load(restored, blob);
    CHECK(valueOf(restored, ParamIDs::gain) == Approx(-6.5f));
    CHECK(valueOf(restored, ParamIDs::dryWet) == Approx(35.0f));
    CHECK(valueOf(restored, ParamIDs::srcX) == Approx(1.25f).margin(1e-4));
    CHECK(valueOf(restored, ParamIDs::srcYaw) == Approx(37.1f).margin(1e-4));
    CHECK(valueOf(restored, ParamIDs::dstEqMidGain) == Approx(2.3f).margin(1e-4));
    CHECK(valueOf(restored, ParamIDs::dstEqMidFreq) == Approx(1000.0f).margin(1e-3));
    CHECK(restored.getDevice() == DeviceId::cpu());
    CHECK(roomType(restored) == "scene");
    CHECK(roomId(restored) == "Treated Studio");
    const auto view = restored.getRoomView();
    REQUIRE(view.furniture != nullptr);
    const auto& moved = scene.value->overrides.front();
    const auto piece = std::find_if(view.furniture->begin(), view.furniture->end(),
                                    [&](const auto& p) { return p.id == moved.id; });
    REQUIRE(piece != view.furniture->end());
    REQUIRE(moved.transform.has_value());
    CHECK(piece->transform.position.x == Approx(moved.transform->position.x).margin(1e-4));
    CHECK(piece->transform.position.z == Approx(moved.transform->position.z).margin(1e-4));

    // The parameters are those of 0.9.4 (P5-04 adds none; the editor size is no parameter).
    std::vector<juce::String> fixtureIds, ids;
    for (const auto& child : result.content.parameters)
        if (child.hasType("PARAM"))
            fixtureIds.push_back(child.getProperty("id").toString());
    for (auto* parameter : restored.getParameters())
    {
        const auto* withId = dynamic_cast<const juce::AudioProcessorParameterWithID*>(parameter);
        REQUIRE(withId != nullptr);
        ids.push_back(withId->paramID);
    }
    std::sort(fixtureIds.begin(), fixtureIds.end());
    std::sort(ids.begin(), ids.end());
    CHECK(fixtureIds.size() > 40);
    CHECK(ids == fixtureIds);
}

TEST_CASE("The editor size is stored, clamped, and an invalid one is ignored (P5-04)", "[plugin][state][editor]")
{
    using namespace nowave;
    using Size = std::optional<std::pair<int, int>>;
    const auto stateWith = [](const std::string& rootAttributes) {
        return envelope("<NOWAVE_STATE stateFormat=\"1\"" + rootAttributes
                        + "><PARAM id=\"gain\" value=\"-3.0\"/></NOWAVE_STATE>");
    };

    SECTION("not stored by default, not a parameter; set, it is stored and restored")
    {
        NoWaveAudioProcessor processor;
        const auto parameterCount = processor.getParameters().size();
        CHECK(processor.getEditorSize() == Size {});
        CHECK(xmlOf(stateOf(processor)).find("editor") == std::string::npos);
        processor.setEditorSize(1500, 900);
        CHECK(processor.getEditorSize() == Size(std::pair { 1500, 900 }));
        CHECK(processor.getParameters().size() == parameterCount);
        NoWaveAudioProcessor restored;
        load(restored, stateOf(processor));
        CHECK(restored.getEditorSize() == Size(std::pair { 1500, 900 }));
    }
    SECTION("clamped into 880..3840 x 560..2160, through the processor and from a state")
    {
        NoWaveAudioProcessor processor;
        processor.setEditorSize(100, 100000);
        CHECK(processor.getEditorSize() == Size(std::pair { 880, 2160 }));
        processor.setEditorSize(-5, 0);
        CHECK(processor.getEditorSize() == Size(std::pair { 880, 560 }));
        processor.setEditorSize(99999, 300);
        CHECK(processor.getEditorSize() == Size(std::pair { 3840, 560 }));
        processor.setEditorSize(880, 2160);
        CHECK(processor.getEditorSize() == Size(std::pair { 880, 2160 }));

        load(processor, stateWith(" editorWidth=\"5000\" editorHeight=\"100\""));
        CHECK(processor.getEditorSize() == Size(std::pair { 3840, 560 }));
        CHECK(valueOf(processor, ParamIDs::gain) == Approx(-3.0f));
        CHECK(xmlOf(stateOf(processor)).find(" editorWidth=\"3840\" editorHeight=\"560\"") != std::string::npos);
        load(processor, stateWith(" editorWidth=\"0\" editorHeight=\"000000123\""));
        CHECK(processor.getEditorSize() == Size(std::pair { 880, 560 }));
    }
    SECTION("hostile, partial or odd values are ignored with a warning; the size stays, the rest loads")
    {
        const std::vector<std::string> attributes {
            " editorWidth=\"1e309\" editorHeight=\"800\"",  " editorWidth=\"abc\" editorHeight=\"800\"",
            " editorWidth=\"\" editorHeight=\"800\"",       " editorWidth=\"1200.5\" editorHeight=\"800\"",
            " editorWidth=\"-1200\" editorHeight=\"800\"",  " editorWidth=\" 1200\" editorHeight=\"800\"",
            " editorWidth=\"0x500\" editorHeight=\"800\"",  " editorWidth=\"1234567890\" editorHeight=\"800\"",
            " editorWidth=\"+1200\" editorHeight=\"800\"",  " editorWidth=\"1200\" editorHeight=\"1e309\"",
            " editorWidth=\"1200\" editorHeight=\"abc\"",   " editorWidth=\"1200\" editorHeight=\"800px\"",
            " editorWidth=\"1200\"",                        " editorHeight=\"800\"",
        };
        for (const auto& attribute : attributes)
        {
            INFO(attribute);
            const auto blob = stateWith(attribute);
            const auto result = read(blob);
            REQUIRE(result.ok);
            CHECK(result.content.editorSize == Size {});
            CHECK(result.warnings.contains("Ignored an invalid editor size."));
            NoWaveAudioProcessor processor;
            processor.setEditorSize(1111, 666);
            load(processor, blob);
            CHECK(processor.getEditorSize() == Size(std::pair { 1111, 666 }));
            CHECK(valueOf(processor, ParamIDs::gain) == Approx(-3.0f));
        }
    }
    SECTION("a valid size of a state replaces the current one; a state without one keeps it")
    {
        NoWaveAudioProcessor processor;
        processor.setEditorSize(1111, 666);
        load(processor, stateWith(" editorWidth=\"1300\" editorHeight=\"850\""));
        CHECK(processor.getEditorSize() == Size(std::pair { 1300, 850 }));
        load(processor, stateWith(""));
        CHECK(processor.getEditorSize() == Size(std::pair { 1300, 850 }));
        CHECK(read(stateWith("")).warnings.isEmpty());
    }
}

// Writes tests/plugin/data/state-0.9.2.bin the way NoWave 0.9.2 wrote its state: the APVTS tree
// (with the room settings stored in it) with juce::AudioProcessor::copyXmlToBinary, without the
// parameters added after 0.9.2 (sc*, P3-08). Hidden; run on purpose with the test name only.
TEST_CASE("Write the 0.9.2 state fixture", "[.p311-fixture]")
{
    using namespace nowave;
    NoWaveAudioProcessor source;
    source.setDevice(DeviceId::cpu());
    setParameter(source, ParamIDs::gain, -6.5f);
    setParameter(source, ParamIDs::dryWet, 35.0f);
    setParameter(source, ParamIDs::srcX, 1.25f);
    setParameter(source, ParamIDs::outputType, 1.0f);
    source.setRoomMesh(RoomPresets::createMesh(RoomPresetId::LivingRoom), "preset", "living_room");
    // The same room again stores the room settings in the tree, as 0.9.2's getStateInformation did
    // (since R5-N6 getStateInformation only writes them into its copy).
    source.setRoomMesh(RoomPresets::createMesh(RoomPresetId::LivingRoom), "preset", "living_room");

    auto tree = source.getAPVTS().copyState();
    auto isNew = [](const juce::String& id) { return id.startsWith("sc1_") || id.startsWith("sc2_") || id.startsWith("sc3_"); };
    for (int i = tree.getNumChildren(); --i >= 0;)
        if (tree.getChild(i).hasType("PARAM") && isNew(tree.getChild(i).getProperty("id").toString()))
            tree.removeChild(i, nullptr);
    auto settings = tree.getChildWithName("RoomAudioSettings");
    REQUIRE(settings.isValid());
    for (auto room : settings)
        for (int p = room.getNumProperties(); --p >= 0;)
            if (isNew(room.getPropertyName(p).toString()))
                room.removeProperty(room.getPropertyName(p), nullptr);

    juce::MemoryBlock fixture;
    juce::AudioProcessor::copyXmlToBinary(*tree.createXml(), fixture);
    const auto path = fixturePath();
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(static_cast<const char*>(fixture.getData()), static_cast<std::streamsize>(fixture.getSize()));
    REQUIRE(out.good());
}
