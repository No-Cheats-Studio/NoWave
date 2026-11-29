#include "audio/ReverbEngine.h"

#include <nowave/types.h>

#include <algorithm>
#include <cmath>

namespace nowave
{
namespace
{
float load(const std::atomic<float>* parameter, float fallback) noexcept
{
    return parameter != nullptr ? parameter->load(std::memory_order_relaxed) : fallback;
}

float trimGain(const std::atomic<float>* parameterDb) noexcept
{
    const float db = std::clamp(load(parameterDb, 0.0f), -120.0f, 120.0f);
    return juce::Decibels::decibelsToGain(db, -120.0f);
}

void applyGain(float* const* channels, int numChannels, int numSamples, float gain) noexcept
{
    if (gain == 1.0f)
        return;
    for (int ch = 0; ch < numChannels; ++ch)
        juce::FloatVectorOperations::multiply(channels[ch], gain, numSamples);
}
} // namespace

ReverbEngine::ReverbEngine(juce_adapter::EngineAudioBridge& target) : bridge(target) {}

bool ReverbEngine::prepare(double sampleRate, int maxBlockSize, int numInputs, int numOutputs)
{
    prepared = false;
    if (numInputs < 1 || numInputs > juce_adapter::routing::kMaxHostChannels || numOutputs < 1
        || numOutputs > juce_adapter::routing::kMaxHostChannels || !(sampleRate > 0.0))
        return false;
    const int block = std::clamp(maxBlockSize, kMinBlockSize, kMaxBlockSize);
    engineReady = bridge.prepare(sampleRate, block, numInputs, numOutputs);

    sourceEQ.prepare(sampleRate);
    listenerEQ.prepare(sampleRate);
    dryDownmix.prepare(sampleRate);
    dryGain.reset(sampleRate, kMixRampSeconds);
    wetGain.reset(sampleRate, kMixRampSeconds);
    dryGain.setCurrentAndTargetValue(1.0f);
    wetGain.setCurrentAndTargetValue(0.0f);

    if (block != blockSize)
    {
        dryStorage.assign(static_cast<std::size_t>(juce_adapter::routing::kMaxHostChannels)
                              * static_cast<std::size_t>(block),
                          0.0f);
        for (int ch = 0; ch < juce_adapter::routing::kMaxHostChannels; ++ch)
            dryRows[ch] = dryStorage.data() + static_cast<std::size_t>(ch) * static_cast<std::size_t>(block);
        blockSize = block;
    }
    inputs = numInputs;
    outputs = numOutputs;
    prepared = true;
    return engineReady;
}

void ReverbEngine::reset() noexcept
{
    sourceEQ.reset();
    listenerEQ.reset();
    dryDownmix.reset();
    bridge.reset();
}

void ReverbEngine::updateEQFromParams(const ParameterPointers& params) noexcept
{
    ChannelEQ::Settings source;
    source.lowGainDb = load(params.srcEqLowGainDb, 0.0f);
    source.midGainDb = load(params.srcEqMidGainDb, 0.0f);
    source.midFreqHz = load(params.srcEqMidFreqHz, 1000.0f);
    source.highGainDb = load(params.srcEqHighGainDb, 0.0f);
    sourceEQ.setSettings(source);

    ChannelEQ::Settings listener;
    listener.lowGainDb = load(params.dstEqLowGainDb, 0.0f);
    listener.midGainDb = load(params.dstEqMidGainDb, 0.0f);
    listener.midFreqHz = load(params.dstEqMidFreqHz, 1000.0f);
    listener.highGainDb = load(params.dstEqHighGainDb, 0.0f);
    listenerEQ.setSettings(listener);
}

void ReverbEngine::processBlock(juce::AudioBuffer<float>& buffer, const ParameterPointers& params) noexcept
{
    const int numSamples = buffer.getNumSamples();
    if (!prepared || buffer.getNumChannels() < std::max(inputs, outputs))
    {
        buffer.clear();
        return;
    }
    updateEQFromParams(params);

    // Dry/wet targets of this block. Without an IR the dry signal passes at full level.
    const float mix = std::clamp(load(params.dryWetPercent, 50.0f) * 0.01f, 0.0f, 1.0f);
    const bool hasImpulseResponse = engineReady && bridge.engine().tailSeconds() > 0.0;
    dryGain.setTargetValue(hasImpulseResponse ? 1.0f - mix : 1.0f);
    wetGain.setTargetValue(mix);

    const float inputGain = trimGain(params.inputGainDb);
    const float outputGain = trimGain(params.gainDb);

    float* channels[juce_adapter::routing::kMaxHostChannels] {};
    for (int pos = 0; pos < numSamples; pos += blockSize)
    {
        const int n = std::min(blockSize, numSamples - pos);
        for (int ch = 0; ch < std::max(inputs, outputs); ++ch)
            channels[ch] = buffer.getWritePointer(ch, pos);
        processPiece(channels, n, inputGain, outputGain);
    }
}

void ReverbEngine::processPiece(float* const* channels, int n, float inputGain, float outputGain) noexcept
{
    // 1. Input gain and source EQ on the input channels.
    applyGain(channels, inputs, n, inputGain);
    sourceEQ.process(channels, inputs, n);

    // 2. Dry copy, routed to the output width.
    juce_adapter::routing::dry(channels, inputs, dryRows, outputs, n, dryDownmix);

    // 3. Wet signal through the engine, written over the output channels (the bridge reads the
    //    input of a piece before it writes the output), then the listener EQ.
    if (engineReady)
        bridge.process(channels, channels, n);
    else
        for (int ch = 0; ch < outputs; ++ch)
            juce::FloatVectorOperations::clear(channels[ch], n);
    listenerEQ.process(channels, outputs, n);

    // 4. Dry/wet blend and output gain.
    if (!dryGain.isSmoothing() && !wetGain.isSmoothing())
    {
        const float dry = dryGain.getCurrentValue() * outputGain;
        const float wet = wetGain.getCurrentValue() * outputGain;
        for (int ch = 0; ch < outputs; ++ch)
        {
            juce::FloatVectorOperations::multiply(channels[ch], wet, n);
            juce::FloatVectorOperations::addWithMultiply(channels[ch], dryRows[ch], dry, n);
        }
        return;
    }
    for (int i = 0; i < n; ++i)
    {
        const float dry = dryGain.getNextValue() * outputGain;
        const float wet = wetGain.getNextValue() * outputGain;
        for (int ch = 0; ch < outputs; ++ch)
            channels[ch][i] = channels[ch][i] * wet + dryRows[ch][i] * dry;
    }
}
} // namespace nowave
