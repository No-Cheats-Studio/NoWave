#include "standalone/StandaloneHost.h"

#include "PluginProcessor.h"
#include "state/StateFormat.h"

#include <juce_audio_plugin_client/detail/juce_CreatePluginFilter.h>

#include <algorithm>
#include <set>

namespace nowave::standalone
{
namespace
{
constexpr int kBuses = kBusChannels / 2; // main + 3 sidechains, stereo each

/** Device channel numbers (set bits) in ascending order, as the device passes the channels. */
template <std::size_t N>
void collectChannelNumbers(const juce::BigInteger& active, std::array<int, N>& into)
{
    into.fill(-1);
    std::size_t k = 0;
    for (int channel = active.findNextSetBit(0); channel >= 0 && k < N; channel = active.findNextSetBit(channel + 1))
        into[k++] = channel;
}

std::vector<StandaloneHost::DeviceChannel> channelsOf(const juce::BigInteger& active, const juce::StringArray& names)
{
    std::vector<StandaloneHost::DeviceChannel> channels;
    for (int channel = active.findNextSetBit(0); channel >= 0 && channel < kMaxDeviceChannels;
         channel = active.findNextSetBit(channel + 1))
        channels.push_back({ channel, names[channel].isNotEmpty() ? names[channel] : "Channel " + juce::String(channel + 1) });
    return channels;
}

// The message manager lock for the rest of a destruction: a base class is destroyed after the
// classes derived from it, so a lock taken here in the derived destructor is held while the
// NoWave processor (and its parameter tree's message-thread timer) goes away.
struct MessageLockForDestruction
{
    std::optional<juce::MessageManagerLock> messageLock;
};

class RenderProcessor final : private MessageLockForDestruction, public NoWaveAudioProcessor
{
public:
    ~RenderProcessor() override
    {
        // Gives up only if this juce::Thread is told to exit; the message thread then waits for
        // it in stopThread() and runs no timer.
        messageLock.emplace(juce::Thread::getCurrentThread());
    }
};
} // namespace

StandaloneHost::StandaloneHost()
    : plugin(juce::createPluginFilterOfType(juce::AudioProcessor::wrapperType_Standalone)),
      nowave(dynamic_cast<NoWaveAudioProcessor*>(plugin.get()))
{
    jassert(nowave != nullptr);

    // A-13: main input and the 3 sidechains stereo, one stereo output.
    auto layout = plugin->getBusesLayout();
    for (int bus = 0; bus < layout.inputBuses.size(); ++bus)
        layout.inputBuses.getReference(bus) = juce::AudioChannelSet::stereo();
    if (!layout.outputBuses.isEmpty())
        layout.outputBuses.getReference(0) = juce::AudioChannelSet::stereo();
    const bool accepted = plugin->setBusesLayout(layout);
    jassert(accepted);
    juce::ignoreUnused(accepted);

    for (int b = 0; b < kBusChannels; ++b)
        busIndex[static_cast<std::size_t>(b)] = b / 2 < std::min(kBuses, plugin->getBusCount(true))
                                                  ? plugin->getChannelIndexInProcessBlockBuffer(true, b / 2, b % 2)
                                                  : -1;
    for (int o = 0; o < kOutputChannels; ++o)
        outIndex[static_cast<std::size_t>(o)] = o < plugin->getTotalNumOutputChannels()
                                                  ? plugin->getChannelIndexInProcessBlockBuffer(false, 0, o)
                                                  : -1;
}

StandaloneHost::~StandaloneHost()
{
    closeAudioDevice();
}

juce::String StandaloneHost::openAudioDevice(const juce::XmlElement* savedSetup, int numInputs, int numOutputs)
{
    auto error = devices.initialise(std::clamp(numInputs, 0, kMaxDeviceChannels),
                                    std::clamp(numOutputs, 0, kMaxDeviceChannels), savedSetup, true);
    if (!callbackAdded)
    {
        devices.addAudioCallback(this);
        callbackAdded = true;
    }
    if (error.isEmpty() && devices.getCurrentAudioDevice() == nullptr)
        error = "No audio device could be opened";
    return error;
}

void StandaloneHost::closeAudioDevice()
{
    if (callbackAdded)
    {
        devices.removeAudioCallback(this); // calls audioDeviceStopped() if the device runs
        callbackAdded = false;
    }
    devices.closeAudioDevice();
}

juce::File StandaloneHost::settingsFile()
{
    const auto base = juce::SystemStats::getEnvironmentVariable("NOWAVE_USER_DATA_DIR", {});
    if (base.isNotEmpty() && juce::File::isAbsolutePath(base))
        return juce::File(base).getChildFile(kSettingsFileName);
    return settingsOptions().getDefaultFile();
}

juce::PropertiesFile::Options StandaloneHost::settingsOptions()
{
    // As JUCE's standalone (and NoWave 0.9.x): <app data>/NoWave/NoWave.settings on Windows,
    // ~/Library/Application Support/NoWave.settings on macOS, ~/.config/NoWave.settings on Linux.
    juce::PropertiesFile::Options options;
    options.applicationName = "NoWave";
    options.filenameSuffix = ".settings";
    options.osxLibrarySubFolder = "Application Support";
#if JUCE_LINUX || JUCE_BSD
    options.folderName = "~/.config";
#else
    options.folderName = "";
#endif
    return options;
}

void StandaloneHost::saveSettings(juce::PropertiesFile& settings)
{
    // Only a device the user (or a saved setup) chose; without one the stored setup stays.
    if (const auto setup = devices.createStateXml())
        settings.setValue(settingskeys::audioSetup, setup.get());
    settings.setValue(settingskeys::muteInput, isInputMuted());
    settings.setValue(settingskeys::routing, juce::String(matrix.state().toText()));
    settings.setValue(settingskeys::pluginState, getState().toBase64Encoding());
}

std::unique_ptr<juce::XmlElement> StandaloneHost::loadSettings(juce::PropertiesFile& settings)
{
    setInputMuted(settings.getBoolValue(settingskeys::muteInput, true));

    const auto routingText = settings.getValue(settingskeys::routing);
    if (const auto routingState = RoutingState::fromText(routingText.toStdString()))
        matrix.set(*routingState);
    else
        matrix.set(RoutingState::defaults());

    // Base64 is 4/3 of the blob; anything longer than a valid state is skipped unread.
    const auto encoded = settings.getValue(settingskeys::pluginState);
    juce::MemoryBlock blob;
    if (encoded.isNotEmpty() && static_cast<std::size_t>(encoded.length()) <= state::kStateMaxBytes / 3 * 4 + 64
        && blob.fromBase64Encoding(encoded) && blob.getSize() > 0)
        plugin->setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));

    return settings.getXmlValue(settingskeys::audioSetup);
}

juce::MemoryBlock StandaloneHost::getState()
{
    juce::MemoryBlock blob;
    plugin->getStateInformation(blob);
    return blob;
}

juce::Result StandaloneHost::saveStateFile(const juce::File& file)
{
    const auto blob = getState();
    if (file == juce::File() || file.isDirectory())
        return juce::Result::fail("No file name given");
    if (!file.replaceWithData(blob.getData(), blob.getSize()))
        return juce::Result::fail("The state file could not be written: " + file.getFileName());
    return juce::Result::ok();
}

juce::Result StandaloneHost::loadStateFile(const juce::File& file)
{
    if (!file.existsAsFile())
        return juce::Result::fail("The state file does not exist: " + file.getFileName());
    if (file.getSize() > static_cast<juce::int64>(state::kStateMaxBytes))
        return juce::Result::fail("The file is not a NoWave state (larger than 8 MiB): " + file.getFileName());
    juce::MemoryBlock blob;
    if (!file.loadFileAsData(blob))
        return juce::Result::fail("The state file cannot be read: " + file.getFileName());

    // The hardened reader first (P3-11): a rejected file never reaches the processor.
    const auto read = state::readState(blob.getData(), blob.getSize());
    if (!read.ok)
        return juce::Result::fail("The file is not a NoWave state: " + file.getFileName()
                                  + (read.warnings.isEmpty() ? juce::String() : " (" + read.warnings[read.warnings.size() - 1] + ")"));
    plugin->setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
    return juce::Result::ok();
}

void StandaloneHost::resetState()
{
    const auto fresh = juce::createPluginFilterOfType(juce::AudioProcessor::wrapperType_Standalone);
    juce::MemoryBlock blob;
    fresh->getStateInformation(blob);
    plugin->setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
}

std::vector<StandaloneHost::DeviceChannel> StandaloneHost::activeInputChannels() const
{
    auto* device = devices.getCurrentAudioDevice();
    return device != nullptr ? channelsOf(device->getActiveInputChannels(), device->getInputChannelNames())
                             : std::vector<DeviceChannel> {};
}

std::vector<StandaloneHost::DeviceChannel> StandaloneHost::activeOutputChannels() const
{
    auto* device = devices.getCurrentAudioDevice();
    return device != nullptr ? channelsOf(device->getActiveOutputChannels(), device->getOutputChannelNames())
                             : std::vector<DeviceChannel> {};
}

juce::String StandaloneHost::renderBlocker() const
{
    if (nowave != nullptr && nowave->getRoomMesh() == nullptr)
        return "Choose a room first: without a room there is no reverb to render.";
    return {};
}

void StandaloneHost::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    // The device does not call back before this returns (JUCE), so the plain members below are
    // safe to write; `prepared` publishes them to the callback.
    prepared.store(false, std::memory_order_release);
    if (device == nullptr)
        return;

    const double sampleRate = device->getCurrentSampleRate();
    const int block = std::max(1, device->getCurrentBufferSizeSamples());
    collectChannelNumbers(device->getActiveInputChannels(), inputNumbers);
    collectChannelNumbers(device->getActiveOutputChannels(), outputNumbers);

    plugin->setRateAndBufferSizeDetails(sampleRate, block);
    plugin->prepareToPlay(sampleRate, block);

    bufferChannels = std::max({ plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels(), 1 });
    if (bufferChannels > static_cast<int>(bufferPointers.size()))
        return; // not the NoWave processor; stays silent
    processBuffer.setSize(bufferChannels, block, false, true, false);
    bufferPointers.fill(nullptr);
    for (int ch = 0; ch < bufferChannels; ++ch)
        bufferPointers[static_cast<std::size_t>(ch)] = processBuffer.getWritePointer(ch);
    blockSize = block;
    midi.ensureSize(256);
    prepared.store(true, std::memory_order_release);
}

void StandaloneHost::audioDeviceStopped()
{
    const bool wasPrepared = prepared.exchange(false, std::memory_order_acq_rel);
    if (wasPrepared)
        plugin->releaseResources();
}

void StandaloneHost::audioDeviceIOCallbackWithContext(const float* const* inputChannelData, int numInputChannels,
                                                      float* const* outputChannelData, int numOutputChannels,
                                                      int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    const juce::ScopedNoDenormals noDenormals;
    const int numIn = std::clamp(numInputChannels, 0, kMaxCallbackChannels);
    const int numOut = std::clamp(numOutputChannels, 0, kMaxCallbackChannels);

    // Outputs the callback does not handle (beyond kMaxCallbackChannels) stay silent.
    for (int j = numOut; j < numOutputChannels; ++j)
        if (outputChannelData[j] != nullptr && numSamples > 0)
            std::fill_n(outputChannelData[j], numSamples, 0.0f);

    if (numSamples <= 0)
        return;
    if (!prepared.load(std::memory_order_acquire))
    {
        for (int j = 0; j < numOut; ++j)
            if (outputChannelData[j] != nullptr)
                std::fill_n(outputChannelData[j], numSamples, 0.0f);
        return;
    }

    inputMeter.process(inputChannelData, numIn, numSamples);
    const RoutingState& routingNow = matrix.acquire();
    const bool muted = inputMuted.load(std::memory_order_relaxed);

    std::array<float*, kBusChannels> bus {};
    for (int b = 0; b < kBusChannels; ++b)
        bus[static_cast<std::size_t>(b)] = busIndex[static_cast<std::size_t>(b)] >= 0
                                             ? bufferPointers[static_cast<std::size_t>(busIndex[static_cast<std::size_t>(b)])]
                                             : nullptr;
    std::array<const float*, kOutputChannels> processed {};
    for (int o = 0; o < kOutputChannels; ++o)
        processed[static_cast<std::size_t>(o)] = outIndex[static_cast<std::size_t>(o)] >= 0
                                                   ? bufferPointers[static_cast<std::size_t>(outIndex[static_cast<std::size_t>(o)])]
                                                   : nullptr;

    for (int done = 0; done < numSamples;)
    {
        const int piece = std::min(blockSize, numSamples - done);
        for (int i = 0; i < numIn; ++i)
            pieceInputs[static_cast<std::size_t>(i)] = inputChannelData[i] != nullptr ? inputChannelData[i] + done : nullptr;
        for (int j = 0; j < numOut; ++j)
            pieceOutputs[static_cast<std::size_t>(j)] = outputChannelData[j] != nullptr ? outputChannelData[j] + done : nullptr;

        // Every buffer channel starts silent; then the matrix fills the 8 bus channels.
        for (int ch = 0; ch < bufferChannels; ++ch)
            std::fill_n(bufferPointers[static_cast<std::size_t>(ch)], piece, 0.0f);
        if (!muted)
            routeInputs(routingNow, pieceInputs.data(), inputNumbers.data(), numIn, bus.data(), piece);
        busMeter.process(bus.data(), kBusChannels, piece);

        juce::AudioBuffer<float> view(bufferPointers.data(), bufferChannels, piece); // refers, no allocation
        midi.clear();
        plugin->processBlock(view, midi);

        routeOutputs(routingNow, processed.data(), pieceOutputs.data(), outputNumbers.data(), numOut, piece);
        done += piece;
    }

    outputMeter.process(outputChannelData, numOut, numSamples);
}

// --- Rendering ---------------------------------------------------------------------------------

offline::OfflineRenderer::ProcessorFactory renderProcessorFactory(juce::MemoryBlock state, std::array<bool, 3> sidechainsOn)
{
    return [state = std::move(state), sidechainsOn]() -> std::unique_ptr<juce::AudioProcessor> {
        const juce::MessageManagerLock lock(juce::Thread::getCurrentThread());
        if (!lock.lockWasGained())
            return nullptr;
        auto processor = std::make_unique<RenderProcessor>();
        processor->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        // A sidechain file switches its source on (it is off by default), as in nowave-cli.
        for (std::size_t i = 0; i < sidechainsOn.size(); ++i)
            if (sidechainsOn[i])
                if (auto* enabled = processor->getAPVTS().getParameter(ParamIDs::sidechains[i].enabled))
                    enabled->setValueNotifyingHost(1.0f);
        return processor;
    };
}

BatchPlan makeBatchJobs(const juce::Array<juce::File>& inputs, const juce::File& folder, offline::OutputFormat format,
                        std::optional<double> tailSeconds, bool overwrite)
{
    BatchPlan plan;
    if (inputs.isEmpty())
    {
        plan.error = "No input files chosen";
        return plan;
    }
    if (folder == juce::File())
    {
        plan.error = "No output folder chosen";
        return plan;
    }
    const auto extension = format == offline::OutputFormat::Aiff24 ? ".aiff" : ".wav";
    std::set<juce::String> names;
    for (const auto& input : inputs)
    {
        const auto name = input.getFileNameWithoutExtension() + extension;
        // Names compare case-insensitively: Windows and macOS file systems would collide.
        if (!names.insert(name.toLowerCase()).second)
        {
            plan.jobs.clear();
            plan.error = "Two inputs would write the same output file: " + name;
            return plan;
        }
        offline::OfflineJob job;
        job.mainInput = input;
        job.output = folder.getChildFile(name);
        job.format = format;
        job.tailSeconds = tailSeconds;
        job.overwrite = overwrite;
        plan.jobs.push_back(job);
    }
    return plan;
}

RenderRunner::RenderRunner() : juce::Thread("NoWave render") {}

RenderRunner::~RenderRunner()
{
    cancel();
    // The job sees the cancel flag within one block (or 10 ms while waiting for the room); the
    // exit signal also ends a pending wait for the message manager lock. Waits without a time
    // limit: killing the thread could leave the heap or a processor half torn down.
    stopThread(-1);
}

bool RenderRunner::start(std::vector<offline::OfflineJob> jobs, juce::MemoryBlock state, std::array<bool, 3> sidechainsOn,
                         bool batch)
{
    if (isThreadRunning() || jobs.empty() || (!batch && jobs.size() != 1))
        return false;
    jobList = std::move(jobs);
    stateBlob = std::move(state);
    sidechains = sidechainsOn;
    batchRun = batch;
    resultList.clear();
    cancelFlag.store(false, std::memory_order_relaxed);
    progressValue.store(0.0, std::memory_order_relaxed);
    finished.store(false, std::memory_order_release);
    return startThread();
}

void RenderRunner::run()
{
    offline::OfflineRenderer renderer(renderProcessorFactory(stateBlob, sidechains), &NoWaveAudioProcessor::waitReady,
                                      &NoWaveAudioProcessor::roomProblemOf);
    const auto progress = [this](double fraction) { progressValue.store(fraction, std::memory_order_relaxed); };
    std::vector<offline::OfflineResult> results;
    if (batchRun)
        results = renderer.renderBatch(jobList, progress, cancelFlag);
    else
        results.push_back(renderer.render(jobList.front(), progress, cancelFlag));
    resultList = std::move(results);
    finished.store(true, std::memory_order_release);
}
} // namespace nowave::standalone
