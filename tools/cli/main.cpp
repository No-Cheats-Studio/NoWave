// nowave-cli: renders audio files through the NoWave processor (phase-3 plan 3.5).
// Commands: render, batch, list-presets, list-devices, --version, --help. The rendering itself is
// the OfflineRenderer (src/offline); this file builds the processor factory, the timeout and the
// exit codes. No network access. State files and scene files are checked before rendering with the
// hardened readers (StateFormat, SceneJson; P3-11).

#include "CliOptions.h"
#include "PluginProcessor.h"
#include "state/StateFormat.h"

#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneJson.h>
#include <nowave/sim/Devices.h>
#include <nowave/version.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>

#if JUCE_WINDOWS
 #include <windows.h>
 #include <shellapi.h>
#endif

namespace
{
using namespace nowave;
using namespace nowave::cli;

std::atomic<bool> gCancel { false };  // set by Ctrl-C (signal handler) or by the timeout

extern "C" void onSignal(int) { gCancel.store(true); }

/** Sets the cancel flag after `seconds` (0 = never) and remembers that it did. */
class TimeoutWatchdog
{
public:
    explicit TimeoutWatchdog(double seconds)
    {
        if (seconds <= 0.0)
            return;
        thread = std::thread([this, seconds] {
            std::unique_lock<std::mutex> lock(mutex);
            if (!wake.wait_for(lock, std::chrono::duration<double>(seconds), [this] { return done; }))
            {
                timedOut.store(true);
                gCancel.store(true);
            }
        });
    }
    ~TimeoutWatchdog()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex);
            done = true;
        }
        wake.notify_all();
        if (thread.joinable())
            thread.join();
    }
    std::atomic<bool> timedOut { false };

private:
    std::mutex mutex;
    std::condition_variable wake;
    bool done = false;
    std::thread thread;
};

juce::StringArray commandLineArguments(int argc, char* argv[])
{
    juce::StringArray args;
#if JUCE_WINDOWS
    // The narrow argv is in the ANSI code page; the wide command line keeps every character.
    juce::ignoreUnused(argc, argv);
    int count = 0;
    if (auto* wide = CommandLineToArgvW(GetCommandLineW(), &count))
    {
        for (int i = 1; i < count; ++i)
            args.add(juce::String(juce::CharPointer_UTF16(reinterpret_cast<const juce::CharPointer_UTF16::CharType*>(wide[i]))));
        LocalFree(wide);
    }
#else
    for (int i = 1; i < argc; ++i)
        args.add(juce::String::fromUTF8(argv[i]));
#endif
    return args;
}

int exitCodeFor(const juce::String& error, bool timedOut)
{
    if (error.isEmpty())
        return exitcode::ok;
    if (timedOut)
        return exitcode::simulation;
    if (error == "Cancelled")
        return exitcode::cancelled;
    if (error == "The room was not ready in time" || error == "Rendering failed unexpectedly"
        || error == "The processor could not be created")
        return exitcode::simulation;
    return exitcode::file;
}

void printLine(FILE* stream, const juce::String& text)
{
    std::fprintf(stream, "%s\n", text.toRawUTF8());
}

int printPresets()
{
    for (const auto& info : RoomPresets::getAll())
        std::printf("%s\t%s\n", info.key, info.displayName);
    // Keys of earlier versions still work.
    std::printf("small_room\t(old key of studio)\n");
    std::printf("cathedral\t(old key of glass_atrium)\n");
    return exitcode::ok;
}

int printDevices()
{
    for (const auto& device : nowave::listDevices())
        std::printf("%s\t%s\n", device.id.str().c_str(), device.name.c_str());
    return exitcode::ok;
}

/** The first error of a diagnostics list (message and JSON pointer, no paths). */
juce::String firstError(const std::vector<Diagnostic>& diagnostics)
{
    for (const auto& diagnostic : diagnostics)
        if (diagnostic.severity == Diagnostic::Severity::Error)
            return juce::String::fromUTF8(diagnostic.message.c_str())
                   + (diagnostic.path.empty() ? juce::String() : " (" + juce::String::fromUTF8(diagnostic.path.c_str()) + ")");
    return "unknown error";
}

/** Builds the processor of a job from the options: device, then state, scene or preset. */
std::unique_ptr<juce::AudioProcessor> makeProcessor(const Options& options, const juce::MemoryBlock& state,
                                                    const std::optional<SceneDocument>& scene)
{
    auto processor = std::make_unique<NoWaveAudioProcessor>();
    if (const auto device = DeviceId::parse(options.device.toStdString()))
        processor->setDevice(*device);

    if (options.stateFile)
    {
        processor->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        // setStateInformation stores the device of the state; the command line wins.
        if (const auto device = DeviceId::parse(options.device.toStdString()); device && options.device != "auto")
            processor->setDevice(*device);
    }
    else if (scene)
    {
        if (!processor->setRoomScene(*scene).wasOk())
            return nullptr;
    }
    else if (const auto id = RoomPresets::fromKey(options.preset.toStdString()))
    {
        auto mesh = RoomPresets::createMesh(*id);
        if (mesh == nullptr)
            return nullptr;
        processor->setRoomMesh(std::move(mesh), "preset", RoomPresets::toKey(*id));
    }

    // A sidechain file switches its source on (it is off by default and not part of a preset).
    for (std::size_t i = 0; i < options.sidechains.size(); ++i)
        if (options.sidechains[i] != juce::File())
            if (auto* enabled = processor->getAPVTS().getParameter(ParamIDs::sidechains[i].enabled))
                enabled->setValueNotifyingHost(1.0f);
    return processor;
}

int render(const Options& options)
{
    juce::MemoryBlock state;
    if (options.stateFile)
    {
        constexpr juce::int64 kMaxStateBytes = 64 * 1024 * 1024;
        if (!options.stateFile->existsAsFile() || options.stateFile->getSize() > kMaxStateBytes
            || !options.stateFile->loadFileAsData(state))
        {
            printLine(stderr, "nowave-cli: the state file cannot be read: " + options.stateFile->getFileName());
            return exitcode::file;
        }
        // The hardened reader, not JUCE's recursive XML parser: a hostile file must not crash.
        const auto read = nowave::state::readState(state.getData(), state.getSize());
        if (!read.ok)
        {
            printLine(stderr, "nowave-cli: the file is not a NoWave state: " + options.stateFile->getFileName()
                                  + (read.warnings.isEmpty() ? juce::String() : " (" + read.warnings[read.warnings.size() - 1] + ")"));
            return exitcode::file;
        }
    }

    std::optional<SceneDocument> scene;
    if (options.sceneFile)
    {
        juce::MemoryBlock json;
        if (!options.sceneFile->existsAsFile() || options.sceneFile->getSize() > static_cast<juce::int64>(kSceneJsonMaxBytes)
            || !options.sceneFile->loadFileAsData(json))
        {
            printLine(stderr, "nowave-cli: the scene file cannot be read (missing or larger than 4 MiB): "
                                  + options.sceneFile->getFileName());
            return exitcode::file;
        }
        auto parsed = parseSceneJson(std::string_view(static_cast<const char*>(json.getData()), json.getSize()));
        if (!parsed.ok())
        {
            printLine(stderr, "nowave-cli: the scene file is not a valid scene: " + options.sceneFile->getFileName()
                                  + ": " + firstError(parsed.diagnostics));
            return exitcode::file;
        }
        // Built once here, so a scene that cannot be built is a file problem (exit 2), not a
        // failed simulation; every job builds its own room again in its processor.
        if (const auto built = buildScene(*parsed.value); !built.ok())
        {
            printLine(stderr, "nowave-cli: the scene cannot be built: " + options.sceneFile->getFileName() + ": "
                                  + firstError(built.diagnostics));
            return exitcode::file;
        }
        scene = std::move(parsed.value);
    }

    offline::OfflineRenderer renderer(
        [&options, &state, &scene] { return makeProcessor(options, state, scene); },
        [](juce::AudioProcessor& processor, std::chrono::milliseconds timeout, const std::atomic<bool>& cancel) {
            return NoWaveAudioProcessor::waitReady(processor, timeout, cancel);
        },
        &NoWaveAudioProcessor::roomProblemOf);  // a refused room is a file problem (exit 2), found at once

    const auto jobOf = [&options](const juce::File& input, const juce::File& output) {
        offline::OfflineJob job;
        job.mainInput = input;
        job.output = output;
        job.format = options.format;
        job.tailSeconds = options.tail;
        job.overwrite = options.overwrite;
        return job;
    };

    TimeoutWatchdog watchdog(options.timeoutSeconds);
    int code = exitcode::ok;

    if (options.command == Command::Render)
    {
        auto job = jobOf(options.input, options.output);
        job.sidechains = options.sidechains;
        const auto result = renderer.render(job, {}, gCancel);
        if (result.ok)
            printLine(stdout, options.output.getFullPathName());
        else
            printLine(stderr, "nowave-cli: " + result.error);
        code = exitCodeFor(result.error, watchdog.timedOut.load());
    }
    else
    {
        std::vector<offline::OfflineJob> jobs;
        for (const auto& input : options.inputs)
            jobs.push_back(jobOf(input, options.outputDir.getChildFile(batchOutputName(input, options.format))));
        const auto results = renderer.renderBatch(jobs, {}, gCancel);
        for (std::size_t i = 0; i < results.size(); ++i)
        {
            if (results[i].ok)
                printLine(stdout, jobs[i].output.getFullPathName());
            else
                printLine(stderr, "nowave-cli: " + jobs[i].mainInput.getFileName() + ": " + results[i].error);
            if (code == exitcode::ok)
                code = exitCodeFor(results[i].error, watchdog.timedOut.load());
        }
    }
    return code;
}
}  // namespace

int main(int argc, char* argv[])
{
    const auto parsed = parseArguments(commandLineArguments(argc, argv));
    if (!parsed.ok)
    {
        printLine(stderr, "nowave-cli: " + parsed.error);
        std::fputs(usageText().toRawUTF8(), stderr);
        return exitcode::usage;
    }

    const auto& options = parsed.options;
    switch (options.command)
    {
        case Command::Version:
            std::printf("%s\n", NOWAVE_VERSION_STRING);
            return exitcode::ok;
        case Command::Help:
            std::fputs(usageText().toRawUTF8(), stdout);
            return exitcode::ok;
        case Command::ListPresets:
            return printPresets();
        case Command::ListDevices:
            return printDevices();
        case Command::Render:
        case Command::Batch:
            break;
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    const juce::ScopedJuceInitialiser_GUI juceInitialiser;
    return render(options);
}
