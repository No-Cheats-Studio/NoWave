#pragma once

#include "audio/ChannelEQ.h"
#include "parameters/ParameterLayout.h"

#include <nowave/juce/EngineAudioBridge.h>

#include <juce_audio_basics/juce_audio_basics.h>

#include <vector>

namespace nowave
{
/**
 * Signal chain of one audio block (phase-1 P11, phase-3 P3-08 with the sidechains):
 *
 *   main input:  input gain -> source EQ --+
 *   sidechain n: sc{n}_gain (in the bridge) -+-> NoWave engine (EngineAudioBridge)
 *                -> listener EQ -> dry/wet -> output gain
 *
 * The dry signal comes from the main input only, taken after the source EQ (as before P11) and
 * routed like the wet one (stereo -> mono power-preserving, mono -> stereo copied). The sidechains
 * (P3-Q1: no EQ) feed their own source groups; their gains ramp in the bridge over 25 ms
 * (EngineAudioBridge::setSourceGain). Without an impulse response (no room, no device, failed
 * simulation) the dry signal passes at full level and the wet signal is silent; when an IR
 * arrives, the dry gain moves to 1 - mix within kMixRampSeconds, together with the convolver's
 * 25 ms fade-in.
 *
 * Threads: prepare() and release() on the control thread, processBlock(), reset() and skipFades()
 * on the audio thread, which neither allocate nor lock. Blocks longer than prepared are processed
 * in pieces.
 */
class ReverbEngine
{
public:
    static constexpr double kMixRampSeconds = 0.025;

    explicit ReverbEngine(juce_adapter::EngineAudioBridge& bridge);

    /**
     * Not real-time. Host bus widths: main input and output 1 or 2, every sidechain 0..2; the block
     * size is limited to [kMinBlockSize, kMaxBlockSize]. Prepares (and starts) the engine. False if
     * the engine rejects the sample rate (outside kMinSampleRate..kMaxSampleRate): processBlock()
     * then passes the dry signal only (gains, source EQ, routing), as without an IR.
     */
    bool prepare(double sampleRate, int maxBlockSize, juce_adapter::BusChannels inputs, int numOutputs);
    /** prepare() with the main input only (numInputs channels, no sidechains). */
    bool prepare(double sampleRate, int maxBlockSize, int numInputs, int numOutputs);
    /**
     * Not real-time. Stops the simulation thread (P3-Q12); the IR stays. prepare() starts it
     * again. processBlock() must not run concurrently (the host calls releaseResources() only
     * while it does not process).
     */
    void release();
    void reset() noexcept;

    /**
     * buffer holds max(input channels, numOutputs) channels: the input buses one after another
     * (main, then the sidechains 1..3 with their prepared widths, as JUCE lays them out), the
     * output written to the first numOutputs channels.
     */
    void processBlock(juce::AudioBuffer<float>& buffer, const ParameterPointers& params) noexcept;

    /**
     * Audio thread: the next block starts without fades (P3-Q8, offline bounce). The convolution
     * forgets its input history and takes the newest impulse response over at once (no warm-up,
     * no crossfade), the routing of that IR and the sidechain gains apply at once, and the dry/wet
     * blend is at its target. Allocation- and lock-free.
     */
    void skipFades(const ParameterPointers& params) noexcept;

    juce_adapter::BusChannels busChannels() const noexcept { return buses; }

private:
    void updateEQFromParams(const ParameterPointers& params) noexcept;
    void updateSourceGains(const ParameterPointers& params) noexcept;
    void updateMixTargets(const ParameterPointers& params) noexcept;
    int inputChannels() const noexcept;
    void processPiece(float* const* channels, int numSamples, float inputGain, float outputGain) noexcept;

    juce_adapter::EngineAudioBridge& bridge;
    ChannelEQ sourceEQ;
    ChannelEQ listenerEQ;
    juce_adapter::PowerPreservingDownmix dryDownmix;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> dryGain;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> wetGain;

    std::vector<float> dryStorage; // kMaxHostChannels rows of blockSize samples
    float* dryRows[juce_adapter::routing::kMaxHostChannels] {};
    bool prepared = false;
    bool engineReady = false; // false: the engine rejected the rate, dry signal only
    juce_adapter::BusChannels buses; // buses.main is the width of the main input
    int outputs = 2;
    int blockSize = 0;
};
} // namespace nowave
