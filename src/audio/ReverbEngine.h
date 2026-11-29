#pragma once

#include "audio/ChannelEQ.h"
#include "parameters/ParameterLayout.h"

#include <nowave/juce/EngineAudioBridge.h>

#include <juce_audio_basics/juce_audio_basics.h>

#include <vector>

namespace nowave
{
/**
 * Signal chain of one audio block (phase-1 P11):
 *
 *   input gain -> source EQ -> NoWave engine (EngineAudioBridge) -> listener EQ -> dry/wet -> output gain
 *
 * The dry signal is taken after the source EQ (as before P11) and routed like the wet one
 * (stereo -> mono power-preserving, mono -> stereo copied). Without an impulse response (no
 * room, no device, failed simulation) the dry signal passes at full level and the wet signal is
 * silent; when an IR arrives, the dry gain moves to 1 - mix within kMixRampSeconds, together with
 * the convolver's 25 ms fade-in.
 *
 * Threads: prepare() on the control thread, processBlock() and reset() on the audio thread, which
 * neither allocate nor lock. Blocks longer than prepared are processed in pieces.
 */
class ReverbEngine
{
public:
    static constexpr double kMixRampSeconds = 0.025;

    explicit ReverbEngine(juce_adapter::EngineAudioBridge& bridge);

    /**
     * Not real-time. Host bus widths 1 or 2; the block size is limited to
     * [kMinBlockSize, kMaxBlockSize]. Prepares (and starts) the engine. False if the engine
     * rejects the sample rate (outside kMinSampleRate..kMaxSampleRate): processBlock() then
     * passes the dry signal only (gains, source EQ, routing), as without an IR.
     */
    bool prepare(double sampleRate, int maxBlockSize, int numInputs, int numOutputs);
    void reset() noexcept;

    /**
     * buffer holds max(numInputs, numOutputs) channels: the input in the first numInputs, the
     * output written to the first numOutputs.
     */
    void processBlock(juce::AudioBuffer<float>& buffer, const ParameterPointers& params) noexcept;

private:
    void updateEQFromParams(const ParameterPointers& params) noexcept;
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
    int inputs = 2;
    int outputs = 2;
    int blockSize = 0;
};
} // namespace nowave
