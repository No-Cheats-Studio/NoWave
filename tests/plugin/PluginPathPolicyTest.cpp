// Room files from foreign states through PathPolicy (F10, P3-11b; mtllib since P3-11c; labels state
// and paths). The policy itself and the OBJ material libraries are tested in the core
// (tests/core/scene/PathPolicyTests.cpp, ObjMaterialLibraryTests.cpp); here the processor: a refused
// path loads no room but the rest of the state, a refused mtllib keeps the room with the default
// material, and the log names the reason, never the path.

#include "PluginProcessor.h"
#include "PluginTestSupport.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

namespace
{
using Catch::Approx;

// A 4 x 3 x 5 m box, faces inwards.
constexpr const char* kBoxObj = "v -2 0 -2.5\nv 2 0 -2.5\nv 2 0 2.5\nv -2 0 2.5\n"
                                "v -2 3 -2.5\nv 2 3 -2.5\nv 2 3 2.5\nv -2 3 2.5\n"
                                "f 1 2 3\nf 1 3 4\nf 5 7 6\nf 5 8 7\nf 1 5 6\nf 1 6 2\n"
                                "f 2 6 7\nf 2 7 3\nf 3 7 8\nf 3 8 4\nf 4 8 5\nf 4 5 1\n";

/** A scratch folder in the temp directory, deleted with everything in it. */
class Scratch
{
public:
    Scratch()
        : root(juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("nowave_p311c", "", false))
    {
        REQUIRE(root.createDirectory().wasOk());
    }
    ~Scratch() { root.deleteRecursively(false); }
    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;

    juce::File file(const juce::String& relative) const { return root.getChildFile(relative); }
    juce::File write(const juce::String& relative, const juce::String& text) const
    {
        const auto f = file(relative);
        REQUIRE(f.getParentDirectory().createDirectory().wasOk());
        REQUIRE(f.replaceWithText(text));
        return f;
    }
    juce::File room(const juce::String& relative = "room.obj") const { return write(relative, kBoxObj); }

    const juce::File root;
};

/** Collects the log lines while it lives (declare it before the processor, so it outlives it). */
class LogCapture : public juce::Logger
{
public:
    LogCapture() : previous(juce::Logger::getCurrentLogger()) { juce::Logger::setCurrentLogger(this); }
    ~LogCapture() override { juce::Logger::setCurrentLogger(previous); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;

    juce::String text() const
    {
        const juce::ScopedLock lock(section);
        return lines.joinIntoString("\n");
    }

protected:
    void logMessage(const juce::String& message) override
    {
        const juce::ScopedLock lock(section);
        lines.add(message);
    }

private:
    juce::Logger* previous;
    juce::CriticalSection section;
    juce::StringArray lines;
};

/** A state written by another processor: gain -20 dB, dry/wet 35 %, a file room with `identifier`. */
juce::MemoryBlock foreignState(const juce::String& identifier)
{
    NoWaveAudioProcessor other;
    nowave::plugintest::setParameter(other, nowave::ParamIDs::gain, -20.0f);
    nowave::plugintest::setParameter(other, nowave::ParamIDs::dryWet, 35.0f);
    other.setRoomMesh(nullptr, "file", identifier); // the writer stores any identifier
    juce::MemoryBlock block;
    other.getStateInformation(block);
    return block;
}

float valueOf(NoWaveAudioProcessor& processor, const char* id)
{
    return processor.getAPVTS().getRawParameterValue(id)->load();
}

juce::String stateProperty(NoWaveAudioProcessor& processor, const char* property)
{
    return processor.getAPVTS().state.getProperty(property).toString();
}
} // namespace

TEST_CASE("Path policy: a foreign state with a UNC, device or traversal room path loads its parameters, no room "
          "and logs no path",
          "[plugin][state][paths]")
{
    Scratch scratch;
    const auto room = scratch.room();
    REQUIRE(scratch.file("sub").createDirectory().wasOk());
    const auto separator = juce::File::getSeparatorString();
    std::vector<juce::String> hostile { juce::String(R"(\\127.0.0.1\nowave_p311c_none\room.obj)"),
                                        scratch.root.getFullPathName() + separator + "sub" + separator + ".."
                                            + separator + "room.obj" };
#if defined(_WIN32)
    // Both resolve to the real file, so a processor without the policy would load the room.
    hostile.push_back("\\\\?\\" + room.getFullPathName());
    hostile.push_back("\\\\.\\" + room.getFullPathName());
    hostile.push_back(juce::String(R"(\\?\UNC\127.0.0.1\nowave_p311c_none\room.obj)"));
#endif
    for (const auto& identifier : hostile)
    {
        INFO(identifier);
        const auto blob = foreignState(identifier);
        const LogCapture log;
        NoWaveAudioProcessor restored;
        restored.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
        CHECK(restored.getRoomMesh() == nullptr);
        CHECK(valueOf(restored, nowave::ParamIDs::gain) == Approx(-20.0f));
        CHECK(valueOf(restored, nowave::ParamIDs::dryWet) == Approx(35.0f));
        // The state is otherwise taken over as it is (like a missing file).
        CHECK(stateProperty(restored, nowave::StateProps::roomSourceType) == "file");
        CHECK(stateProperty(restored, nowave::StateProps::roomIdentifier) == identifier);
        const auto text = log.text();
        INFO(text);
        CHECK(text.contains("The room file of the state is not loaded"));
        CHECK_FALSE(text.contains("nowave_p311c")); // neither the share nor the scratch folder
        CHECK_FALSE(text.contains("room.obj"));
    }

    // The same file by its plain local path still loads.
    NoWaveAudioProcessor restored;
    const auto blob = foreignState(room.getFullPathName());
    restored.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
    REQUIRE(restored.getRoomMesh() != nullptr);
    CHECK(valueOf(restored, nowave::ParamIDs::gain) == Approx(-20.0f));
}

TEST_CASE("Path policy: a room from a foreign state whose OBJ names a UNC material library loads with the default "
          "material and logs the reason without the path",
          "[plugin][state][paths]")
{
    Scratch scratch;
    // tinyobjloader's own reader opened this decoy: the OBJ folder + "/" + the UNC name.
    scratch.write("127.0.0.1/nowave_p311c_none/evil.mtl", "newmtl NoWaveDecoy\n");
    // In the OBJ text a doubled backslash stands for one (tinyobjloader's escape character).
    const auto room = scratch.write("room.obj", juce::String(R"(mtllib \\\\127.0.0.1\\nowave_p311c_none\\evil.mtl)")
                                                    + "\nusemtl NoWaveDecoy\n" + kBoxObj);
    const auto blob = foreignState(room.getFullPathName());
    const LogCapture log;
    NoWaveAudioProcessor restored;
    restored.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
    const auto mesh = restored.getRoomMesh();
    REQUIRE(mesh != nullptr);
    CHECK(mesh->triangles.size() == 12);
    REQUIRE(mesh->materials.size() == 1);
    CHECK(mesh->materials[0].name == "Default");
    CHECK(valueOf(restored, nowave::ParamIDs::gain) == Approx(-20.0f));
    const auto text = log.text();
    INFO(text);
    CHECK(text.contains("The material library of the OBJ file is not used"));
    CHECK_FALSE(text.contains("The room file of the state is not loaded"));
    CHECK_FALSE(text.contains("nowave_p311c"));
    CHECK_FALSE(text.contains("evil.mtl"));
}
