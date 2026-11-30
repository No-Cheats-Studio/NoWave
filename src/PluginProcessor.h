#pragma once

#include "audio/ReverbEngine.h"
#include "parameters/ParameterLayout.h"

#include <nowave/juce/EngineAudioBridge.h>
#include <nowave/generator/SceneDocument.h>
#include <nowave/juce/ParameterBridge.h>
#include <nowave/scene/RoomMesh.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// Not final: the standalone's render processor derives from it to hold the message manager lock
// while it is deleted on the render thread (src/standalone/StandaloneHost.cpp, P3-13).
class NoWaveAudioProcessor : public juce::AudioProcessor
{
public:
    NoWaveAudioProcessor();
    ~NoWaveAudioProcessor() override;

    /** Offline bounces wait at most this long for the simulation (P3-Q8). */
    static constexpr std::chrono::seconds kOfflineWait { 30 };
    /**
     * After a handed-over change or an ended pass the engine may still start a pass for it (its
     * 40-ms debounce): waitForSimulation() watches the status this long before it trusts it.
     */
    static constexpr std::chrono::milliseconds kSettle { 150 };

    /**
     * Starts the simulation thread (EngineAudioBridge::prepare) and the parameter thread, after one
     * push of the current setup (P3-08 step 5, P3-Q12).
     */
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    /** Stops the parameter thread and the simulation thread; the IR stays (P3-Q12). */
    void releaseResources() override;

    /** Main input and output mono or stereo, each sidechain off, mono or stereo (Q29). */
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processorLayoutsChanged() override;

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    /**
     * State format 1 (src/state/StateFormat.h, Q30): parameters, per-room settings, device and the
     * room; a scene room embeds its JSON.
     */
    void getStateInformation(juce::MemoryBlock& destData) override;
    /**
     * Reads format 1 and the unversioned 0.9.2 state (best effort). The blob is hostile: limits,
     * no exception to the host; a rejected blob leaves the state as it was (the defaults or the
     * last valid state). Parameters this version does not know are dropped.
     */
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& getAPVTS() noexcept { return apvts; }
    const nowave::ParameterPointers& getParameterPointers() const noexcept { return params; }

    /** The NoWave engine behind the JUCE adapter (status, IRs, devices). Not for the audio thread. */
    nowave::Engine& getEngine() noexcept { return bridge.engine(); }
    const nowave::Engine& getEngine() const noexcept { return bridge.engine(); }
    /** Sources and receivers of the IR handed to the convolver last (for tests and the UI). */
    const nowave::juce_adapter::EngineAudioBridge& getAudioBridge() const noexcept { return bridge; }
    /** The parameter polling (lifecycle tests: isRunning(), wakeups()). */
    const nowave::juce_adapter::ParameterBridge& getParameterBridge() const noexcept { return *parameterBridge; }

    /**
     * The setup the parameter thread hands to the engine: main input, receiver and ray settings
     * from the parameters, the sidechains enabled by sc{n}_enabled and their bus widths (plan 3.3).
     * Lock- and allocation-free.
     */
    nowave::juce_adapter::ParameterBridge::Setup currentSetup() const noexcept;
    /**
     * Message thread (for the sources view, P3-12): the engine inputs of the current setup, i.e.
     * the 8 source slots with their groups and the receivers (ParameterBridge::emittersOf).
     */
    nowave::EmitterLayout emitterSnapshot() const;

    /**
     * Not real-time (P3-Q8, the WaitReady adapter of P3-09): waits until the simulation has
     * settled, i.e. no pass the plugin handed work to is pending or running and none started
     * within kSettle, at most `timeout`; `cancel` (may be nullptr) aborts. True if the engine is
     * then Ready. Without a running simulation thread (before prepareToPlay, after
     * releaseResources) it does not wait.
     */
    bool waitForSimulation(std::chrono::milliseconds timeout, const std::atomic<bool>* cancel = nullptr);
    /** OfflineRenderer::WaitReady for NoWave processors (other processors are ready at once). */
    static bool waitReady(juce::AudioProcessor& processor, std::chrono::milliseconds timeout,
                          const std::atomic<bool>& cancel);

    /**
     * Why the room of the last loaded state is missing (refused path, unreadable file or scene,
     * unknown preset), as a short text without paths; empty when the state had a room or none.
     * Cleared by setRoomMesh/setRoomScene. OfflineRenderer::RoomProblem for NoWave processors
     * (other processors: empty).
     */
    juce::String getRoomProblem() const;
    static juce::String roomProblemOf(juce::AudioProcessor& processor);

    std::shared_ptr<const std::vector<nowave::RaySegment>> getRayPathsSnapshot() const;

    /**
     * Raytracing device ("auto", "cpu" or "gpu:<uuid>", see nowave::DeviceId). Persisted in the
     * plugin state as the id string; a device name stored before P06 is mapped by name.
     */
    void setDevice(const nowave::DeviceId& device);
    nowave::DeviceId getDevice() const;
    /** Snapshot of the simulation: status, active device, CPU fallback, shortened IR. */
    nowave::EngineStatus getEngineStatus() const;
    /** Device of the last simulation pass; empty before the first. */
    juce::String getActiveDeviceName() const;
    /** True while the CPU replaces a GPU that was asked for but is missing or failed. */
    bool isDeviceFallbackActive() const;
    nowave::SimulationStatus getSimulationStatus() const;

    void setRoomMesh(std::shared_ptr<const nowave::RoomMesh> mesh,
                     const juce::String& sourceType,
                     const juce::String& identifier);
    /**
     * Message thread. Builds the scene (buildScene, built-in materials plus the scene's own) and
     * makes it the room, type "scene" with the scene name as identifier; the state embeds its
     * canonical JSON (writeSceneJson). On failure the room stays and the result names the error.
     */
    juce::Result setRoomScene(const nowave::SceneDocument& scene);
    std::shared_ptr<const nowave::RoomMesh> getRoomMesh() const;

private:
    using Setup = nowave::juce_adapter::ParameterBridge::Setup;

    nowave::juce_adapter::BusChannels hostBusChannels() const;
    void storeSidechainChannels(const nowave::juce_adapter::BusChannels& buses) noexcept;
    /** Records a pass the engine is certain to run for a change handed over right after (P3-Q8). */
    void expectPass() noexcept;
    /** Starts the settle window of waitForSimulation() (a handed-over change that may trace). */
    void noteHandover() noexcept;
    /** Offline blocks (isNonRealtime): hands changes over and waits as P3-Q8 says. */
    void prepareOfflineBlock();

    void restoreRoomFromState();
    void saveCurrentRoomAudioSettings();
    void restoreRoomAudioSettings(const juce::String& sourceType,
                                  const juce::String& identifier);

    void applyRoomMesh(std::shared_ptr<const nowave::RoomMesh> mesh);

    juce::AudioProcessorValueTreeState apvts;
    nowave::ParameterPointers params;

    // Owns the engine; destroyed after the parameter bridge and the reverb engine that use it.
    nowave::juce_adapter::EngineAudioBridge bridge;
    std::unique_ptr<nowave::juce_adapter::ParameterBridge> parameterBridge;
    nowave::ReverbEngine reverbEngine { bridge };

    mutable std::mutex roomMeshMutex;
    std::shared_ptr<const nowave::RoomMesh> activeRoomMesh;
    juce::String roomProblem;  // roomMeshMutex; see getRoomProblem()
    // JSON of the scene room (roomMeshMutex); written to the state only while the room type is
    // "scene".
    std::shared_ptr<const std::string> roomSceneJson;
    nowave::DeviceId deviceWish = nowave::DeviceId::automatic(); // message thread

    // Host widths of the sidechain buses 1..3 (prepareToPlay, processorLayoutsChanged), read by
    // the setup provider on the parameter thread.
    std::array<std::atomic<int>, nowave::ParamIDs::kNumSidechains> sidechainChannels {};

    // Simulation thread between prepareToPlay and releaseResources.
    std::atomic<bool> simulationRunning { false };
    // Offline wait (P3-Q8): pass count the engine owes, start of the settle window (steady_clock
    // ticks), whether the next offline block starts fresh (after prepareToPlay, a new room or
    // device), and the setup an offline block handed over last (audio thread, offline only).
    std::atomic<std::uint64_t> owedPasses { 0 };
    std::atomic<std::int64_t> settleFrom { 0 };
    std::atomic<std::uint64_t> handoverPasses { 0 }; // pass count at the last handover
    std::atomic<std::uint64_t> settledPasses { 0 };  // pass count at the end of the last settled wait
    std::atomic<bool> offlineRestart { true };
    std::optional<Setup> offlineSetup;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoWaveAudioProcessor)
};
