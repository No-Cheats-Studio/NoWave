#include "engine/AudioPath.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace nowave::engine
{
AudioPath::AudioPath(const AudioLayout& layout) noexcept
    : current(layout)
{
    maxBlock.store(std::clamp(layout.maxBlockSize, kMinBlockSize, kMaxBlockSize), std::memory_order_relaxed);
    silentOutputs = std::clamp(layout.numReceivers, 0, kMaxReceivers);
}

bool AudioPath::prepare(const AudioLayout& layout)
{
    const std::lock_guard<std::mutex> lock(mutex);
    prepared.store(false, std::memory_order_release);
    if (layout.maxBlockSize < kMinBlockSize || layout.maxBlockSize > kMaxBlockSize)
        return false;
    if (!convolver.prepare({ layout.sampleRate, layout.numSources, layout.numReceivers,
                             layout.maxIrSeconds }))
        return false;
    current = layout;
    silentOutputs = layout.numReceivers;
    maxBlock.store(layout.maxBlockSize, std::memory_order_relaxed);
    prepared.store(true, std::memory_order_release);
    return true;
}

void AudioPath::setMaxBlockSize(int maxBlockSize) noexcept
{
    const int clamped = std::clamp(maxBlockSize, kMinBlockSize, kMaxBlockSize);
    maxBlock.store(clamped, std::memory_order_relaxed);
    try
    {
        const std::lock_guard<std::mutex> lock(mutex);
        current.maxBlockSize = clamped;
    }
    catch (...)
    {
    }
}

bool AudioPath::handOver(const ImpulseResponseSet& irs)
{
    const std::lock_guard<std::mutex> lock(mutex);
    if (!prepared.load(std::memory_order_acquire) || irs.numSources != current.numSources
        || irs.numReceivers != current.numReceivers
        || std::abs(irs.sampleRate - current.sampleRate) > 1e-6 * current.sampleRate
        || irs.length > convolver.maxIrLength())
        return false;
    convolver.collectRetired(); // before building: keeps the live sets <= kMaxLiveKernelSets
    auto kernels = convolver.makeKernels(irs);
    if (kernels == nullptr || !convolver.submit(std::move(kernels)))
        return false;
    convolver.collectRetired();
    return true;
}

void AudioPath::collectRetired()
{
    const std::lock_guard<std::mutex> lock(mutex);
    convolver.collectRetired();
}

AudioLayout AudioPath::layout() const
{
    const std::lock_guard<std::mutex> lock(mutex);
    return current;
}

double AudioPath::sampleRate() const
{
    const std::lock_guard<std::mutex> lock(mutex);
    return current.sampleRate;
}

int AudioPath::maxIrLength() const
{
    const std::lock_guard<std::mutex> lock(mutex);
    return convolver.maxIrLength();
}

void AudioPath::process(const float* const* in, float* const* out, int numSamples) noexcept
{
    if (numSamples <= 0)
        return;
    if (!prepared.load(std::memory_order_acquire))
    {
        for (int r = 0; r < silentOutputs; ++r)
            std::memset(out[r], 0, sizeof(float) * static_cast<std::size_t>(numSamples));
        return;
    }
    const int block = maxBlock.load(std::memory_order_relaxed);
    if (numSamples <= block)
    {
        convolver.process(in, out, numSamples);
        return;
    }
    // Longer host blocks are split into maxBlockSize pieces (phase-1 plan, P09 step 7).
    const float* inPiece[kMaxSources] {};
    float* outPiece[kMaxReceivers] {};
    const int sources = current.numSources;
    const int receivers = current.numReceivers;
    for (int pos = 0; pos < numSamples; pos += block)
    {
        const int n = std::min(block, numSamples - pos);
        for (int s = 0; s < sources; ++s)
            inPiece[s] = in[s] + pos;
        for (int r = 0; r < receivers; ++r)
            outPiece[r] = out[r] + pos;
        convolver.process(inPiece, outPiece, n);
    }
}

void AudioPath::reset() noexcept
{
    if (prepared.load(std::memory_order_acquire))
        convolver.reset();
}
} // namespace nowave::engine
