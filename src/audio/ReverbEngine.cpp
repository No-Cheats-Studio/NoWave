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

constexpr int kMaxBufferChannels = juce_adapter::routing::kMaxBuses * juce_adapter::routing::kMaxHostChannels;
} // namespace

ReverbEngine::ReverbEngine(juce_adapter::EngineAudioBridge& target) : bridge(target) {}

bool ReverbEngine::prepare(double sampleRate, int maxBlockSize, int numInputs, int numOutputs)
{
    juce_adapter::BusChannels in;
    in.main = numInputs;
    return prepare(sampleRate, maxBlockSize, in, numOutputs);
}

bool ReverbEngine::prepare(double sampleRate, int maxBlockSize, juce_adapter::BusChannels in, int numOutputs)
{
    prepared = false;
    if (!in.valid() || numOutputs < 1 || numOutputs > juce_adapter::routing::kMaxHostChannels || !(sampleRate > 0.0))
        return false;
    const int block = std::clamp(maxBlockSize, kMinBlockSize, kMaxBlockSize);
    engineReady = bridge.prepare(sampleRate, block, in, numOutputs);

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
    buses = in;
    outputs = numOutputs;
    prepared = true;
    return engineReady;
}

void ReverbEngine::release()
{
    bridge.release();
}

void ReverbEngine::reset() noexcept
{
    sourceEQ.reset();
    listenerEQ.reset();
    dryDownmix.reset();
    bridge.reset();
}

int ReverbEngine::inputChannels() const noexcept
{
    int channels = 0;
    for (int bus = 0; bus < juce_adapter::routing::kMaxBuses; ++bus)
        channels += buses.of(bus);
    return channels;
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

void ReverbEngine::updateSourceGains(const ParameterPointers& params) noexcept
{
    // The bridge ramps every change linearly over 25 ms (P3-08 step 3).
    for (int sidechain = 1; sidechain <= ParamIDs::kNumSidechains; ++sidechain)
        bridge.setSourceGain(sidechain, sidechainGain(params, sidechain));
}

void ReverbEngine::updateMixTargets(const ParameterPointers& params) noexcept
{
    // Dry/wet targets of this block. Without an IR the dry signal passes at full level.
    const float mix = std::clamp(load(params.dryWetPercent, 50.0f) * 0.01f, 0.0f, 1.0f);
    const bool hasImpulseResponse = engineReady && bridge.engine().tailSeconds() > 0.0;
    dryGain.setTargetValue(hasImpulseResponse ? 1.0f - mix : 1.0f);
    wetGain.setTargetValue(mix);
}

void ReverbEngine::skipFades(const ParameterPointers& params) noexcept
{
    if (!prepared)
        return;
    updateEQFromParams(params);
    updateSourceGains(params);
    sourceEQ.reset();
    listenerEQ.reset();
    dryDownmix.reset();
    if (engineReady)
    {
        // 1. The convolver goes to time 0, so 2. its next call takes a pending IR over at once,
        //    without warm-up and crossfade; the silent sample also lets the gain ramps take the
        //    requested gains as their targets. 3. The second reset forgets that sample, finishes
        //    the gain ramps and adopts the routing of the IR that now plays without a blend.
        bridge.reset();
        const float* const* silent[juce_adapter::routing::kMaxBuses] {};
        bridge.process(silent, dryRows, 1);
        bridge.reset();
    }
    updateMixTargets(params);
    dryGain.setCurrentAndTargetValue(dryGain.getTargetValue());
    wetGain.setCurrentAndTargetValue(wetGain.getTargetValue());
}

void ReverbEngine::processBlock(juce::AudioBuffer<float>& buffer, const ParameterPointers& params) noexcept
{
    const int numSamples = buffer.getNumSamples();
    const int width = std::max(inputChannels(), outputs);
    if (!prepared || buffer.getNumChannels() < width || width > kMaxBufferChannels)
    {
        buffer.clear();
        return;
    }
    updateEQFromParams(params);
    updateSourceGains(params);
    updateMixTargets(params);

    const float inputGain = trimGain(params.inputGainDb);
    const float outputGain = trimGain(params.gainDb);

    float* channels[kMaxBufferChannels] {};
    for (int pos = 0; pos < numSamples; pos += blockSize)
    {
        const int n = std::min(blockSize, numSamples - pos);
        for (int ch = 0; ch < width; ++ch)
            channels[ch] = buffer.getWritePointer(ch, pos);
        processPiece(channels, n, inputGain, outputGain);
    }
}

void ReverbEngine::processPiece(float* const* channels, int n, float inputGain, float outputGain) noexcept
{
    // The input buses lie one after another in the buffer: main, then sidechains 1..3. The output
    // channels alias the first channels (the main input and, for a mono main input with a stereo
    // output, the first channel of the next bus).
    const float* const* busIn[juce_adapter::routing::kMaxBuses] {};
    int first = 0;
    for (int bus = 0; bus < juce_adapter::routing::kMaxBuses; ++bus)
    {
        if (buses.of(bus) > 0)
            busIn[bus] = channels + first;
        first += buses.of(bus);
    }

    // 1. Input gain and source EQ on the main input only (P3-Q1: the sidechains have no EQ).
    applyGain(channels, buses.main, n, inputGain);
    sourceEQ.process(channels, buses.main, n);

    // 2. Dry copy of the main input, routed to the output width.
    juce_adapter::routing::dry(channels, buses.main, dryRows, outputs, n, dryDownmix);

    // 3. Wet signal of all buses through the engine, written over the output channels (the bridge
    //    reads every input of a piece before it writes the output), then the listener EQ.
    if (engineReady)
        bridge.process(busIn, channels, n);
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
