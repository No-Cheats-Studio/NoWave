#pragma once

// Command line of nowave-cli (phase-3 plan 3.5): parsing only, no rendering. Used by main.cpp.

#include <juce_core/juce_core.h>

#include <array>
#include <optional>
#include <vector>

#include "offline/OfflineRenderer.h"

namespace nowave::cli
{
enum class Command
{
    Help,
    Version,
    ListPresets,
    ListDevices,
    Render,
    Batch
};

/** Exit codes of the program (plan 3.5). */
namespace exitcode
{
inline constexpr int ok = 0;
inline constexpr int usage = 1;       ///< wrong call
inline constexpr int file = 2;        ///< file or format problem
inline constexpr int simulation = 3;  ///< simulation failed or timed out
inline constexpr int cancelled = 4;
}  // namespace exitcode

struct Options
{
    Command command = Command::Help;
    juce::File input;                        ///< render
    std::array<juce::File, 3> sidechains;    ///< render
    juce::File output;                       ///< render
    std::vector<juce::File> inputs;          ///< batch
    juce::File outputDir;                    ///< batch
    std::optional<juce::File> stateFile;     ///< --state
    std::optional<juce::File> sceneFile;     ///< --scene (nowave-scene JSON, P3-11)
    juce::String preset = "studio";          ///< --preset (used without --state and --scene)
    juce::String device = "auto";            ///< --device, validated
    std::optional<double> tail;              ///< unset = auto
    offline::OutputFormat format = offline::OutputFormat::Wav24;
    double timeoutSeconds = 0.0;             ///< 0 = no limit
    bool overwrite = false;
};

struct ParseResult
{
    bool ok = false;
    Options options;
    juce::String error;                      ///< short message for the user when !ok
};

/** `args` without the program name. Relative paths are taken against the working directory. */
ParseResult parseArguments(const juce::StringArray& args);

/** Output file name of a batch job: the stem of the input plus the extension of the format. */
juce::String batchOutputName(const juce::File& input, offline::OutputFormat format);

juce::String usageText();
}  // namespace nowave::cli
