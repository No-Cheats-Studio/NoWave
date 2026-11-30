// StandaloneHost: the standalone's own juce::AudioIODeviceCallback around the NoWave processor
// (phase-3 plan P3-13, P3-Q6). Not a GUI class: StandaloneWindow shows it, the tests drive it with a
// test device.
//
// - Its own juce::AudioDeviceManager; the constructor opens no device (openAudioDevice() does, the
//   app skips it for --smoke).
// - The processor comes from createPluginFilter() (as JUCE's standalone wrapper creates it), with
//   the main input and all 3 sidechain buses stereo and a stereo output (A-13): 8 bus channels in,
//   2 out. Whether a sidechain source sounds is up to sc{n}_enabled alone.
// - Audio callback: device inputs -> RoutingMatrix -> 8-channel buffer -> processBlock ->
//   RoutingMatrix -> device outputs, metered at the device inputs, the 8 bus channels (the sources)
//   and the device outputs. No allocation, no lock, no wait (buffers are sized in
//   audioDeviceAboutToStart; device blocks larger than that are processed in pieces). Like every
//   JUCE application, the device manager calls it under its own callback lock, which only device
//   setup changes contend.
// - Settings (device, input mute, routing, plugin state) in a PropertiesFile in the app data folder,
//   with the keys of JUCE's standalone so that a 0.9.x setup carries over.
// - Renders run on a RenderRunner thread through the OfflineRenderer (src/offline), with a processor
//   of their own made from the current state.
//
// Threads: everything is for the message thread except the AudioIODeviceCallback functions (the
// device thread) and the meters' audio side.

#pragma once

#include "offline/OfflineRenderer.h"
#include "standalone/LevelMeter.h"
#include "standalone/RoutingMatrix.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_data_structures/juce_data_structures.h>

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <vector>

class NoWaveAudioProcessor;

namespace nowave::standalone
{
/** Keys of the settings file. The first three are those of JUCE's standalone (NoWave 0.9.x). */
namespace settingskeys
{
inline constexpr const char* audioSetup = "audioSetup";      ///< XML of AudioDeviceManager::createStateXml
inline constexpr const char* muteInput = "shouldMuteInput";  ///< bool, true when missing
inline constexpr const char* pluginState = "filterState";    ///< base64 of the plugin state blob
inline constexpr const char* routing = "routingMatrix";      ///< RoutingState::toText
} // namespace settingskeys

/** Name of the settings file in the app data folder (or in NOWAVE_USER_DATA_DIR). */
inline constexpr const char* kSettingsFileName = "NoWave.settings";
/** Extension the window proposes for state files (any file name is accepted). */
inline constexpr const char* kStateFileExtension = ".nwstate";

class StandaloneHost final : public juce::AudioIODeviceCallback
{
public:
    /** Device channels opened by default (the routing reaches up to kMaxDeviceChannels). */
    static constexpr int kDefaultDeviceInputs = 2;
    static constexpr int kDefaultDeviceOutputs = 2;
    /** Active device channels one callback handles; further inputs are ignored, outputs silent. */
    static constexpr int kMaxCallbackChannels = 256;

    /** Creates the processor and sets its buses (A-13). Opens no audio device. */
    StandaloneHost();
    /** Closes the device (the processor is released), then deletes the processor. */
    ~StandaloneHost() override;

    StandaloneHost(const StandaloneHost&) = delete;
    StandaloneHost& operator=(const StandaloneHost&) = delete;

    juce::AudioProcessor& processor() noexcept { return *plugin; }
    /** The NoWave processor behind processor() (rooms, simulation status). */
    NoWaveAudioProcessor& nowaveProcessor() noexcept { return *nowave; }
    juce::AudioDeviceManager& deviceManager() noexcept { return devices; }
    RoutingMatrix& routing() noexcept { return matrix; }

    /** Meters: the active device inputs, the 8 bus channels (= the 4 sources), the device outputs. */
    LevelMeter& deviceInputMeter() noexcept { return inputMeter; }
    LevelMeter& sourceMeter() noexcept { return busMeter; }
    LevelMeter& deviceOutputMeter() noexcept { return outputMeter; }

    /**
     * Opens the audio device of `savedSetup` (createStateXml of an earlier run) or else the default
     * device with numInputs/numOutputs channels, and starts the callback. Returns an error text
     * (empty when a device runs).
     */
    juce::String openAudioDevice(const juce::XmlElement* savedSetup, int numInputs = kDefaultDeviceInputs,
                                 int numOutputs = kDefaultDeviceOutputs);
    /** Stops the callback (the processor is released) and closes the device. */
    void closeAudioDevice();

    /** Input mute (feedback protection, as in JUCE's standalone): the bus channels get silence. */
    void setInputMuted(bool muted) noexcept { inputMuted.store(muted, std::memory_order_relaxed); }
    bool isInputMuted() const noexcept { return inputMuted.load(std::memory_order_relaxed); }

    // --- Settings ----------------------------------------------------------------------------
    /** <NOWAVE_USER_DATA_DIR>/NoWave.settings if that variable is set, else the app data file. */
    static juce::File settingsFile();
    static juce::PropertiesFile::Options settingsOptions();
    /** Stores device setup (if a device was set up), input mute, routing and plugin state. */
    void saveSettings(juce::PropertiesFile& settings);
    /**
     * Restores input mute (default on), routing (defaults if missing or not valid) and the plugin
     * state (through the hardened state reader); returns the stored device setup for
     * openAudioDevice() (nullptr if none).
     */
    std::unique_ptr<juce::XmlElement> loadSettings(juce::PropertiesFile& settings);

    // --- State files -------------------------------------------------------------------------
    /** The plugin state blob (getStateInformation). */
    juce::MemoryBlock getState();
    /** Writes the state blob to `file` unchanged (the CLI reads it with --state). */
    juce::Result saveStateFile(const juce::File& file);
    /**
     * Loads a state file. Hostile files are rejected before the processor sees them (size, the
     * hardened reader of P3-11); the state then stays as it was. Messages without paths.
     */
    juce::Result loadStateFile(const juce::File& file);
    /** The state of a new processor (default parameters, no room). */
    void resetState();

    // --- Device channels for the routing view ------------------------------------------------
    struct DeviceChannel
    {
        int number = 0;     ///< device channel number (bit of the routing masks)
        juce::String name;
    };
    /** Active channels of the current device (empty without a device), at most kMaxDeviceChannels. */
    std::vector<DeviceChannel> activeInputChannels() const;
    std::vector<DeviceChannel> activeOutputChannels() const;

    // --- Rendering ---------------------------------------------------------------------------
    /** Why a render cannot start now (no room); empty if it can. */
    juce::String renderBlocker() const;

    // --- juce::AudioIODeviceCallback ---------------------------------------------------------
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceIOCallbackWithContext(const float* const* inputChannelData, int numInputChannels,
                                          float* const* outputChannelData, int numOutputChannels, int numSamples,
                                          const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceStopped() override;

private:
    std::unique_ptr<juce::AudioProcessor> plugin;
    NoWaveAudioProcessor* nowave = nullptr;
    // Declared after the processor: destroyed first (the destructor closes it explicitly too).
    juce::AudioDeviceManager devices;
    RoutingMatrix matrix;
    LevelMeter inputMeter { LevelMeter::kMaxChannels };
    LevelMeter busMeter { kBusChannels };
    LevelMeter outputMeter { LevelMeter::kMaxChannels };
    std::atomic<bool> inputMuted { true };
    bool callbackAdded = false;

    // Set in audioDeviceAboutToStart (message thread, device stopped), read by the callback.
    std::atomic<bool> prepared { false };
    juce::AudioBuffer<float> processBuffer;
    int blockSize = 0;
    int bufferChannels = 0;
    std::array<float*, 32> bufferPointers {};      // the channels of processBuffer
    std::array<int, kBusChannels> busIndex {};     // bus channel -> processBuffer channel (-1: none)
    std::array<int, kOutputChannels> outIndex {};  // processor output -> processBuffer channel (-1: none)
    std::array<int, kMaxCallbackChannels> inputNumbers {};  // i-th active input -> device channel
    std::array<int, kMaxCallbackChannels> outputNumbers {}; // j-th active output -> device channel
    // Audio thread only.
    juce::MidiBuffer midi;
    std::array<const float*, kMaxCallbackChannels> pieceInputs {};
    std::array<float*, kMaxCallbackChannels> pieceOutputs {};
};

// --- Offline rendering from the host's state (OfflineRenderer, P3-09) ------------------------

/**
 * OfflineRenderer::ProcessorFactory: a NoWave processor with `state` (the live processor's blob);
 * sidechainsOn[n] switches sc{n+1}_enabled on (a sidechain file is given, as in nowave-cli). The
 * processor is created, given its state and deleted while the calling thread holds the message
 * manager lock (its parameter tree is flushed by a timer on the message thread). If the lock cannot
 * be had because the calling juce::Thread is told to exit, the factory returns nullptr.
 */
offline::OfflineRenderer::ProcessorFactory renderProcessorFactory(juce::MemoryBlock state,
                                                                  std::array<bool, 3> sidechainsOn);

/** Batch jobs, one per input: `<name>.wav` / `.aiff` in `folder`; an error if two names collide. */
struct BatchPlan
{
    std::vector<offline::OfflineJob> jobs;
    juce::String error; ///< empty when the jobs are valid
};
BatchPlan makeBatchJobs(const juce::Array<juce::File>& inputs, const juce::File& folder,
                        offline::OutputFormat format, std::optional<double> tailSeconds, bool overwrite);

/**
 * Runs one render or a batch on a background thread (progress and cancel for the window). The
 * message thread starts it and polls it; the destructor cancels and waits.
 */
class RenderRunner final : private juce::Thread
{
public:
    RenderRunner();
    ~RenderRunner() override;

    /**
     * Message thread. Starts the jobs (one render, or a batch when `batch`) with processors made by
     * renderProcessorFactory(state, sidechainsOn). False if a run is still going.
     */
    bool start(std::vector<offline::OfflineJob> jobs, juce::MemoryBlock state, std::array<bool, 3> sidechainsOn,
               bool batch);
    /** Any thread: asks the running job to stop (OfflineRenderer reports "Cancelled"). */
    void cancel() noexcept { cancelFlag.store(true, std::memory_order_release); }
    bool isRunning() const { return isThreadRunning(); }
    /** True once the last start() has finished; results() is then complete. */
    bool isFinished() const noexcept { return finished.load(std::memory_order_acquire); }
    /** 0..1 of the whole run. */
    double progress() const noexcept { return progressValue.load(std::memory_order_relaxed); }
    /** One result per job, after isFinished(). */
    const std::vector<offline::OfflineResult>& results() const noexcept { return resultList; }
    const std::vector<offline::OfflineJob>& jobs() const noexcept { return jobList; }

private:
    void run() override;

    std::vector<offline::OfflineJob> jobList;
    juce::MemoryBlock stateBlob;
    std::array<bool, 3> sidechains {};
    bool batchRun = false;
    std::vector<offline::OfflineResult> resultList;
    std::atomic<bool> cancelFlag { false };
    std::atomic<bool> finished { false };
    std::atomic<double> progressValue { 0.0 };
};
} // namespace nowave::standalone
