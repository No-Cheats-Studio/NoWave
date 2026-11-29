#include <nowave/juce/EngineAudioBridge.h>

#include <juce_core/juce_core.h>

#include <string_view>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace nowave::juce_adapter
{
namespace
{
constexpr double kInvSqrt2 = 0.70710678118654752440;
constexpr double kHalf = 0.5;
// Mono input into two sources (see routing in the header): unscaled.
constexpr float kMonoToTwoSourcesGain = 1.0f;
// Below this smoothed power (about -150 dBFS) the gain is kept: silence carries no correlation.
constexpr double kSilentPower = 1.0e-15;

void copy(float* destination, const float* source, int numSamples) noexcept
{
    std::memcpy(destination, source, sizeof(float) * static_cast<std::size_t>(numSamples));
}

void clear(float* destination, int numSamples) noexcept
{
    std::memset(destination, 0, sizeof(float) * static_cast<std::size_t>(numSamples));
}

void scaled(float* destination, const float* source, float gain, int numSamples) noexcept
{
    for (int i = 0; i < numSamples; ++i)
        destination[i] = gain * source[i];
}

// True if any sample of the path is not zero (paths of unused emitters are exactly zero).
bool carriesSignal(const float* path, int length) noexcept
{
    for (int i = 0; i < length; ++i)
        if (path[i] != 0.0f)
            return true;
    return false;
}
} // namespace

void PowerPreservingDownmix::prepare(double sampleRate) noexcept
{
    if (sampleRate > 0.0 && std::isfinite(sampleRate))
        coefficient = std::exp(-1.0 / (kTimeConstantSeconds * sampleRate));
    reset();
}

void PowerPreservingDownmix::reset() noexcept
{
    powerA = 0.0;
    powerB = 0.0;
    powerSum = 0.0;
    currentGain = static_cast<float>(kInvSqrt2);
}

void PowerPreservingDownmix::process(const float* a, const float* b, float* out, int numSamples) noexcept
{
    const double c = coefficient;
    const double d = 1.0 - c;
    double gain = currentGain;
    for (int i = 0; i < numSamples; ++i)
    {
        const double x = a[i];
        const double y = b[i];
        const double sum = x + y;
        powerA = c * powerA + d * x * x;
        powerB = c * powerB + d * y * y;
        powerSum = c * powerSum + d * sum * sum;
        const double mean = 0.5 * (powerA + powerB);
        if (mean > kSilentPower)
        {
            // power(out) = gain^2 * powerSum = mean. Opposite channels (powerSum ~ 0) end at the
            // upper clamp, identical ones at 1/2.
            gain = powerSum > 0.0 ? std::clamp(std::sqrt(mean / powerSum), kHalf, kInvSqrt2) : kInvSqrt2;
        }
        out[i] = static_cast<float>(gain * sum);
    }
    if (!std::isfinite(powerA) || !std::isfinite(powerB) || !std::isfinite(powerSum))
    {
        reset(); // NaN or Inf in the input must not stick
        return;
    }
    // Long silence: no denormals.
    if (powerA < 1.0e-30)
        powerA = 0.0;
    if (powerB < 1.0e-30)
        powerB = 0.0;
    if (powerSum < 1.0e-30)
        powerSum = 0.0;
    currentGain = static_cast<float>(gain);
}

namespace routing
{
void toSources(const float* const* host, int hostChannels, float* const* sources, int activeSources,
               int numSamples, PowerPreservingDownmix& downmix) noexcept
{
    if (numSamples <= 0)
        return;
    const bool stereo = hostChannels >= 2;
    if (activeSources >= 2)
    {
        if (stereo)
        {
            copy(sources[0], host[0], numSamples);
            copy(sources[1], host[1], numSamples);
        }
        else
        {
            scaled(sources[0], host[0], kMonoToTwoSourcesGain, numSamples);
            scaled(sources[1], host[0], kMonoToTwoSourcesGain, numSamples);
        }
        return;
    }
    if (stereo)
        downmix.process(host[0], host[1], sources[0], numSamples);
    else
        copy(sources[0], host[0], numSamples);
    for (int s = 1; s < kMaxEmitters; ++s)
        clear(sources[s], numSamples);
}

void toHost(const float* const* receivers, int activeReceivers, float* const* host, int hostChannels,
            int numSamples, PowerPreservingDownmix& downmix) noexcept
{
    if (numSamples <= 0)
        return;
    if (hostChannels >= 2)
    {
        copy(host[0], receivers[0], numSamples);
        copy(host[1], receivers[activeReceivers >= 2 ? 1 : 0], numSamples);
        return;
    }
    if (activeReceivers >= 2)
        downmix.process(receivers[0], receivers[1], host[0], numSamples);
    else
        copy(host[0], receivers[0], numSamples);
}

void dry(const float* const* in, int inputs, float* const* out, int outputs, int numSamples,
         PowerPreservingDownmix& downmix) noexcept
{
    if (numSamples <= 0)
        return;
    if (inputs >= 2 && outputs >= 2)
    {
        copy(out[0], in[0], numSamples);
        copy(out[1], in[1], numSamples);
    }
    else if (inputs >= 2)
        downmix.process(in[0], in[1], out[0], numSamples);
    else
        for (int ch = 0; ch < std::min(outputs, kMaxHostChannels); ++ch)
            copy(out[ch], in[0], numSamples);
}
} // namespace routing

EngineConfig EngineAudioBridge::defaultConfig()
{
    EngineConfig config;
    config.sampleRate = 48000.0;
    config.maxBlockSize = 512;
    config.numSources = kNumSources;
    config.numReceivers = kNumReceivers;
    // maxIrSeconds, memoryBudgetBytes, normalization and cpuThreads keep the defaults of
    // decisions E2 (10 s, 1 GiB), E1 (per receiver) and E5 (half of the cores).
    config.log = [](LogLevel, std::string_view message)
    { juce::Logger::writeToLog(juce::String::fromUTF8(message.data(), static_cast<int>(message.size()))); };
    return config;
}

EngineAudioBridge::EngineAudioBridge(EngineConfig config)
{
    config.numSources = kNumSources;
    config.numReceivers = kNumReceivers;
    engine_ = std::make_unique<Engine>(std::move(config));
    engine_->setCallbacks({}, [this](std::shared_ptr<const ImpulseResponseSet> irs)
                          {
                              if (irs != nullptr)
                                  takeLayoutFrom(*irs);
                          });
}

EngineAudioBridge::~EngineAudioBridge()
{
    // Stops the simulation thread before the members its IR callback touches go away.
    engine_.reset();
}

bool EngineAudioBridge::prepare(double sampleRate, int maxBlockSize, int numInputs, int numOutputs)
{
    if (numInputs < 1 || numInputs > routing::kMaxHostChannels || numOutputs < 1
        || numOutputs > routing::kMaxHostChannels || maxBlockSize < kMinBlockSize || maxBlockSize > kMaxBlockSize)
        return false;
    if (!engine_->prepare(sampleRate, maxBlockSize))
        return false;
    if (maxBlockSize != blockSize)
    {
        scratch.assign(static_cast<std::size_t>(kNumSources + kNumReceivers) * static_cast<std::size_t>(maxBlockSize),
                       0.0f);
        for (int s = 0; s < kNumSources; ++s)
            sourceRows[s] = scratch.data() + static_cast<std::size_t>(s) * static_cast<std::size_t>(maxBlockSize);
        for (int r = 0; r < kNumReceivers; ++r)
            receiverRows[r] = scratch.data() + static_cast<std::size_t>(kNumSources + r) * static_cast<std::size_t>(maxBlockSize);
        blockSize = maxBlockSize;
    }
    sourceDownmix.prepare(sampleRate);
    receiverDownmix.prepare(sampleRate);
    inputs = numInputs;
    outputs = numOutputs;
    prepared = true;
    engine_->start();
    return true;
}

void EngineAudioBridge::process(const float* const* in, float* const* out, int numSamples) noexcept
{
    if (numSamples <= 0)
        return;
    if (!prepared)
    {
        for (int ch = 0; ch < outputs; ++ch)
            clear(out[ch], numSamples);
        return;
    }
    const int activeIn = activeSources();
    const int activeOut = activeReceivers();
    const float* inPiece[routing::kMaxHostChannels] {};
    float* outPiece[routing::kMaxHostChannels] {};
    for (int pos = 0; pos < numSamples; pos += blockSize)
    {
        const int n = std::min(blockSize, numSamples - pos);
        for (int ch = 0; ch < inputs; ++ch)
            inPiece[ch] = in[ch] + pos;
        for (int ch = 0; ch < outputs; ++ch)
            outPiece[ch] = out[ch] + pos;
        // The piece of the input is read completely before the same piece of the output is
        // written, so out may alias in.
        routing::toSources(inPiece, inputs, sourceRows, activeIn, n, sourceDownmix);
        engine_->process(sourceRows, receiverRows, n);
        routing::toHost(receiverRows, activeOut, outPiece, outputs, n, receiverDownmix);
    }
}

void EngineAudioBridge::reset() noexcept
{
    engine_->reset();
    sourceDownmix.reset();
    receiverDownmix.reset();
}

// Simulation thread (IR callback): sources and receivers whose paths carry a signal.
void EngineAudioBridge::takeLayoutFrom(const ImpulseResponseSet& irs) noexcept
{
    int lastSource = 0;
    int lastReceiver = 0;
    for (int r = 0; r < irs.numReceivers; ++r)
        for (int s = 0; s < irs.numSources; ++s)
            if (carriesSignal(irs.path(r, s), irs.length))
            {
                lastSource = std::max(lastSource, s);
                lastReceiver = std::max(lastReceiver, r);
            }
    sources.store(std::clamp(lastSource + 1, 1, kNumSources), std::memory_order_release);
    receivers.store(std::clamp(lastReceiver + 1, 1, kNumReceivers), std::memory_order_release);
}
} // namespace nowave::juce_adapter
