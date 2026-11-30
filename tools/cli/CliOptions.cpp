#include "CliOptions.h"

#include <nowave/generator/RoomPresets.h>
#include <nowave/sim/Devices.h>

#include <cmath>

namespace nowave::cli
{
namespace
{
ParseResult fail(const juce::String& message)
{
    ParseResult result;
    result.error = message;
    return result;
}

juce::File toFile(const juce::String& path)
{
    return juce::File::getCurrentWorkingDirectory().getChildFile(path);
}

bool parseNumber(const juce::String& text, double& value)
{
    const auto trimmed = text.trim();
    if (trimmed.isEmpty() || !trimmed.containsOnly("0123456789.+-eE"))
        return false;
    value = trimmed.getDoubleValue();
    return std::isfinite(value);
}

bool isOption(const juce::String& text)
{
    return text.startsWith("--");
}
}  // namespace

juce::String batchOutputName(const juce::File& input, offline::OutputFormat format)
{
    return input.getFileNameWithoutExtension() + (format == offline::OutputFormat::Aiff24 ? ".aiff" : ".wav");
}

juce::String usageText()
{
    return "usage:\n"
           "  nowave-cli render --in <main.wav|aiff> [--sc1 <file>] [--sc2 <file>] [--sc3 <file>] --out <file>\n"
           "                    [--state <file> | --preset <key> | --scene <scene.json>]\n"
           "                    [--device auto|cpu|gpu:<uuid>]\n"
           "                    [--tail auto|<seconds>] [--format wav24|wav32f|aiff24]\n"
           "                    [--timeout <seconds>] [--overwrite]\n"
           "  nowave-cli batch  --in <file>... --out-dir <folder> [same options without --out and --sc1..3]\n"
           "  nowave-cli list-presets | list-devices | --version | --help\n"
           "exit codes: 0 ok, 1 usage, 2 file or format, 3 simulation (error or timeout), 4 cancelled\n";
}

ParseResult parseArguments(const juce::StringArray& args)
{
    if (args.isEmpty())
        return fail("No command given");

    Options options;
    const auto& first = args[0];
    if (first == "--version")
        options.command = Command::Version;
    else if (first == "--help" || first == "-h" || first == "help")
        options.command = Command::Help;
    else if (first == "list-presets")
        options.command = Command::ListPresets;
    else if (first == "list-devices")
        options.command = Command::ListDevices;
    else if (first == "render")
        options.command = Command::Render;
    else if (first == "batch")
        options.command = Command::Batch;
    else
        return fail("Unknown command: " + first);

    const bool renders = options.command == Command::Render || options.command == Command::Batch;
    if (!renders)
    {
        if (args.size() != 1)
            return fail("The command " + first + " takes no further arguments");
        ParseResult result;
        result.ok = true;
        result.options = options;
        return result;
    }

    const bool batch = options.command == Command::Batch;
    bool stateGiven = false, presetGiven = false, sceneGiven = false;
    bool haveInput = false, haveOutput = false;
    std::array<bool, 3> haveSc {};

    for (int i = 1; i < args.size(); ++i)
    {
        const auto name = args[i];
        if (!isOption(name))
            return fail("Unexpected argument: " + name);
        if (name == "--overwrite")
        {
            options.overwrite = true;
            continue;
        }

        if (batch && name == "--in")
        {
            // Batch takes all following values.
            if (haveInput)
                return fail("--in given twice");
            while (i + 1 < args.size() && !isOption(args[i + 1]))
                options.inputs.push_back(toFile(args[++i]));
            if (options.inputs.empty())
                return fail("--in needs at least one file");
            haveInput = true;
            continue;
        }

        // Every other option takes exactly one value.
        if (i + 1 >= args.size() || isOption(args[i + 1]))
            return fail("Missing value for " + name);
        const auto value = args[++i];

        if (name == "--in" && !batch)
        {
            if (haveInput)
                return fail("--in given twice");
            options.input = toFile(value);
            haveInput = true;
        }
        else if (name == "--out" && !batch)
        {
            if (haveOutput)
                return fail("--out given twice");
            options.output = toFile(value);
            haveOutput = true;
        }
        else if (name == "--out-dir" && batch)
        {
            if (haveOutput)
                return fail("--out-dir given twice");
            options.outputDir = toFile(value);
            haveOutput = true;
        }
        else if ((name == "--sc1" || name == "--sc2" || name == "--sc3") && !batch)
        {
            const auto index = static_cast<std::size_t>(name[4] - '1');
            if (haveSc[index])
                return fail(name + " given twice");
            options.sidechains[index] = toFile(value);
            haveSc[index] = true;
        }
        else if (name == "--state")
        {
            if (stateGiven)
                return fail("--state given twice");
            options.stateFile = toFile(value);
            stateGiven = true;
        }
        else if (name == "--scene")
        {
            if (sceneGiven)
                return fail("--scene given twice");
            options.sceneFile = toFile(value);
            sceneGiven = true;
        }
        else if (name == "--preset")
        {
            if (presetGiven)
                return fail("--preset given twice");
            if (!RoomPresets::fromKey(value.toStdString()))
                return fail("Unknown preset: " + value + " (see list-presets)");
            options.preset = value;
            presetGiven = true;
        }
        else if (name == "--device")
        {
            if (!DeviceId::parse(value.toStdString()))
                return fail("Unknown device: " + value + " (use auto, cpu or gpu:<uuid>)");
            options.device = value;
        }
        else if (name == "--tail")
        {
            if (value == "auto")
            {
                options.tail.reset();
            }
            else
            {
                double seconds = 0.0;
                if (!parseNumber(value, seconds) || seconds < 0.0)
                    return fail("The tail must be auto or a number of seconds, 0 or more");
                options.tail = seconds;
            }
        }
        else if (name == "--format")
        {
            if (value == "wav24")
                options.format = offline::OutputFormat::Wav24;
            else if (value == "wav32f")
                options.format = offline::OutputFormat::Wav32f;
            else if (value == "aiff24")
                options.format = offline::OutputFormat::Aiff24;
            else
                return fail("Unknown format: " + value + " (use wav24, wav32f or aiff24)");
        }
        else if (name == "--timeout")
        {
            if (!parseNumber(value, options.timeoutSeconds) || options.timeoutSeconds <= 0.0)
                return fail("The timeout must be a number of seconds above 0");
        }
        else
        {
            return fail("Unknown option for " + first + ": " + name);
        }
    }

    if (int(stateGiven) + int(presetGiven) + int(sceneGiven) > 1)
        return fail("Give only one of --state, --preset and --scene");
    if (!haveInput)
        return fail("--in is missing");
    if (!haveOutput)
        return fail(batch ? "--out-dir is missing" : "--out is missing");

    if (batch)
    {
        // Two inputs with the same name would write the same file.
        juce::StringArray names;
        for (const auto& file : options.inputs)
        {
            const auto name = batchOutputName(file, options.format);
            if (names.contains(name, true))
                return fail("Two inputs would write the same output file: " + name);
            names.add(name);
        }
    }

    ParseResult result;
    result.ok = true;
    result.options = std::move(options);
    return result;
}
}  // namespace nowave::cli
