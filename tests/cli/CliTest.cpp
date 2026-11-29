// nowave-cli as a child process (scaffold P3-01; P3-10 adds the render, batch and golden tests).
// Also checks the audio formats of the shared code the CLI reads with (P3-Q7: WAV and AIFF only).

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <catch2/catch_test_macros.hpp>

namespace
{
struct CliRun
{
    bool started = false;
    bool finished = false;
    juce::uint32 exitCode = 0;
    juce::String output;  // stdout and stderr
};

CliRun runCli(const juce::StringArray& args)
{
    juce::StringArray command { NOWAVE_TEST_CLI_PATH };
    command.addArray(args);

    CliRun run;
    juce::ChildProcess process;
    run.started = process.start(command);
    if (!run.started)
        return run;
    run.output = process.readAllProcessOutput();
    run.finished = process.waitForProcessToFinish(10000);
    run.exitCode = process.getExitCode();
    return run;
}
}  // namespace

TEST_CASE("nowave-cli --version prints the project version and exits with 0", "[cli]")
{
    const auto run = runCli({ "--version" });
    REQUIRE(run.started);
    REQUIRE(run.finished);
    CHECK(run.exitCode == 0);
    CHECK(run.output.trim() == juce::String(NOWAVE_TEST_PROJECT_VERSION));
}

TEST_CASE("nowave-cli without arguments or with an unknown one exits with 1 (usage)", "[cli]")
{
    for (const auto& args : { juce::StringArray {}, juce::StringArray { "--no-such-option" } })
    {
        const auto run = runCli(args);
        REQUIRE(run.started);
        REQUIRE(run.finished);
        CHECK(run.exitCode == 1);
    }
}

TEST_CASE("The shared code reads and writes only WAV and AIFF (no FLAC, no Ogg Vorbis)", "[cli]")
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    CHECK(formats.findFormatForFileExtension("wav") != nullptr);
    CHECK(formats.findFormatForFileExtension("aiff") != nullptr);
    for (int i = 0; i < formats.getNumKnownFormats(); ++i)
    {
        const auto name = formats.getKnownFormat(i)->getFormatName();
        CAPTURE(name);
        CHECK_FALSE(name.containsIgnoreCase("flac"));
        CHECK_FALSE(name.containsIgnoreCase("ogg"));
    }
   #if !JUCE_MAC
    CHECK(formats.getNumKnownFormats() == 2);  // macOS adds CoreAudioFormat
   #endif
}
