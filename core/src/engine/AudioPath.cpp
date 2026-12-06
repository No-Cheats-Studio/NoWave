#include "engine/AudioPath.h"

#include "engine/FaultInjection.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace nowave::engine
{
namespace
{
// True if no sample is NaN or Inf (exponent bits all ones). No branch per sample, so the loop
// vectorises; far cheaper than the convolution of the same block.
bool allFinite(const float* samples, int numSamples) noexcept
{
    std::uint32_t nonFinite = 0;
    for (int i = 0; i < numSamples; ++i)
        nonFinite |= static_cast<std::uint32_t>((std::bit_cast<std::uint32_t>(samples[i]) & 0x7f800000u)
                                                == 0x7f800000u);
    return nonFinite == 0;
}
} // namespace

AudioPath::AudioPath(const AudioLayout& layout) noexcept
    : current(layout)
{
    maxBlock.store(std::clamp(layout.maxBlockSize, kMinBlockSize, kMaxBlockSize), std::memory_order_relaxed);
    silentOutputs = std::clamp(layout.numReceivers, 0, kMaxReceivers);
}

bool AudioPath::prepare(const AudioLayout& layout)
{
    const std::lock_guard<std::mutex> lock(mutex);
    preparedGeneration.fetch_add(1, std::memory_order_acq_rel);
    prepared.store(false, std::memory_order_release);
    if (layout.maxBlockSize < kMinBlockSize || layout.maxBlockSize > kMaxBlockSize)
        return false;
    if (!convolver.prepare({ layout.sampleRate, layout.numSources, layout.numReceivers,
                             layout.maxIrSeconds, layout.activeInputs, layout.crossfadeSeconds }))
        return false;
    current = layout;
    current.activeInputs = convolver.limits().activeInputs; // without the ignored bits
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

bool AudioPath::setActiveInputs(std::uint32_t inputs)
{
    const std::lock_guard<std::mutex> lock(mutex);
    if (!prepared.load(std::memory_order_acquire) || !convolver.setActiveInputs(inputs))
        return false;
    current.activeInputs = convolver.limits().activeInputs;
    return true;
}

std::uint64_t AudioPath::handOver(const ImpulseResponseSet& irs, std::uint64_t tag)
{
    const std::lock_guard<std::mutex> lock(mutex);
    if (!prepared.load(std::memory_order_acquire) || irs.numSources != current.numSources
        || irs.numReceivers != current.numReceivers
        || std::abs(irs.sampleRate - current.sampleRate) > 1e-6 * current.sampleRate
        || irs.length > convolver.maxIrLength())
        return 0;
    testing::injectFault(testing::FaultPoint::HandOver);
    convolver.collectRetired(); // before building: keeps the live sets <= kMaxLiveKernelSets
    auto kernels = convolver.makeKernels(irs);
    // A tag handed over before and still not released was abandoned (its publication failed or
    // was cancelled). Tags rise, so from now on no tag up to it may be reported.
    if (lastSubmittedTag > releasedTag.load(std::memory_order_relaxed))
        validFromTag.store(lastSubmittedTag + 1, std::memory_order_relaxed);
    if (kernels == nullptr || !convolver.submit(std::move(kernels), tag))
        return 0;
    if (tag != 0)
        lastSubmittedTag = tag;
    convolver.collectRetired();
    return preparedGeneration.load(std::memory_order_relaxed); // prepare() needs the mutex
}

void AudioPath::releaseTag(std::uint64_t tag) noexcept
{
    std::uint64_t released = releasedTag.load(std::memory_order_relaxed);
    while (released < tag
           && !releasedTag.compare_exchange_weak(released, tag, std::memory_order_release, std::memory_order_relaxed))
    {
    }
}

std::uint64_t AudioPath::audibleTag() const noexcept
{
    if (!prepared.load(std::memory_order_acquire))
    {
        reportedTag.store(0, std::memory_order_relaxed);
        return 0; // silent output; a failed prepare() may leave the convolver's tag behind
    }
    // Tags rise in submission order: a tag up to the released one was published unless it was
    // abandoned (below validFromTag). The acquire pairs with releaseTag(): whatever the IR callback
    // did happens-before this report, and validFromTag is at least what it was at that release.
    const std::uint64_t tag = convolver.audibleTag();
    const std::uint64_t released = releasedTag.load(std::memory_order_acquire);
    const std::uint64_t validFrom = validFromTag.load(std::memory_order_relaxed);
    if (tag == 0 || (tag >= validFrom && tag <= released))
        reportedTag.store(tag, std::memory_order_relaxed);
    return reportedTag.load(std::memory_order_relaxed);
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
    processPieces(in, out, numSamples, nullptr);
}

void AudioPath::process(const float* const* in, float* const* out, int numSamples,
                        const ConvolverSwitchOutput& split) noexcept
{
    processPieces(in, out, numSamples, &split);
}

void AudioPath::processPieces(const float* const* in, float* const* out, int numSamples,
                              const ConvolverSwitchOutput* split) noexcept
{
    if (numSamples <= 0)
        return;
    if (!prepared.load(std::memory_order_acquire))
    {
        for (int r = 0; r < silentOutputs; ++r)
        {
            std::memset(out[r], 0, sizeof(float) * static_cast<std::size_t>(numSamples));
            if (split != nullptr)
                std::memset(split->incoming[r], 0, sizeof(float) * static_cast<std::size_t>(numSamples));
        }
        if (split != nullptr)
            std::fill(split->weight, split->weight + numSamples, ConvolverSwitchOutput::kNoCrossfade);
        return;
    }
    const int block = maxBlock.load(std::memory_order_relaxed);
    if (numSamples <= block)
    {
        convolve(in, out, numSamples, split);
        return;
    }
    // Longer host blocks are split into maxBlockSize pieces (phase-1 plan, P09 step 7).
    const float* inPiece[kMaxSources] {};
    float* outPiece[kMaxReceivers] {};
    float* incomingPiece[kMaxReceivers] {};
    const int sources = current.numSources;
    const int receivers = current.numReceivers;
    for (int pos = 0; pos < numSamples; pos += block)
    {
        const int n = std::min(block, numSamples - pos);
        for (int s = 0; s < sources; ++s)
            inPiece[s] = in[s] + pos;
        for (int r = 0; r < receivers; ++r)
            outPiece[r] = out[r] + pos;
        if (split == nullptr)
        {
            convolve(inPiece, outPiece, n, nullptr);
            continue;
        }
        for (int r = 0; r < receivers; ++r)
            incomingPiece[r] = split->incoming[r] + pos;
        const ConvolverSwitchOutput piece { incomingPiece, split->weight + pos };
        convolve(inPiece, outPiece, n, &piece);
    }
}

// One piece of at most maxBlockSize samples, with the guard against non-finite samples (also in
// the incoming set of a crossfade read apart).
void AudioPath::convolve(const float* const* in, float* const* out, int numSamples,
                         const ConvolverSwitchOutput* split) noexcept
{
    if (split != nullptr)
        convolver.process(in, out, numSamples, *split);
    else
        convolver.process(in, out, numSamples);
    const int receivers = current.numReceivers;
    bool finite = true;
    for (int r = 0; r < receivers; ++r)
    {
        finite = allFinite(out[r], numSamples) && finite;
        if (split != nullptr)
            finite = allFinite(split->incoming[r], numSamples) && finite;
    }
    if (finite)
        return;
    convolver.reset(); // forgets the poisoned input history; the IR keeps playing
    for (int r = 0; r < receivers; ++r)
    {
        std::memset(out[r], 0, sizeof(float) * static_cast<std::size_t>(numSamples));
        if (split != nullptr)
            std::memset(split->incoming[r], 0, sizeof(float) * static_cast<std::size_t>(numSamples));
    }
    if (split != nullptr) // reset() ended the crossfade
        std::fill(split->weight, split->weight + numSamples, ConvolverSwitchOutput::kNoCrossfade);
}

void AudioPath::reset() noexcept
{
    if (prepared.load(std::memory_order_acquire))
        convolver.reset();
}
} // namespace nowave::engine
