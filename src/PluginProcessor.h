#pragma once

#include "audio/ReverbEngine.h"
#include "parameters/ParameterLayout.h"

#include <nowave/juce/EngineAudioBridge.h>
#include <nowave/juce/ParameterBridge.h>
#include <nowave/scene/RoomMesh.h>

#include <atomic>
#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>
#include <mutex>
#include <vector>

class NoWaveAudioProcessor final : public juce::AudioProcessor
{
public:
    NoWaveAudioProcessor();
    ~NoWaveAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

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

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& getAPVTS() noexcept { return apvts; }
    const nowave::ParameterPointers& getParameterPointers() const noexcept { return params; }

    /** The NoWave engine behind the JUCE adapter (status, IRs, devices). Not for the audio thread. */
    nowave::Engine& getEngine() noexcept { return bridge.engine(); }
    const nowave::Engine& getEngine() const noexcept { return bridge.engine(); }
    /** Sources and receivers of the IR handed to the convolver last (for tests and the UI). */
    const nowave::juce_adapter::EngineAudioBridge& getAudioBridge() const noexcept { return bridge; }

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
    std::shared_ptr<const nowave::RoomMesh> getRoomMesh() const;

private:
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

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoWaveAudioProcessor)
};
