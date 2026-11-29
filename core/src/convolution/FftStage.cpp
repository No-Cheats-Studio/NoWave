#include "convolution/FftStage.h"

#include <pffft/pffft.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

namespace nowave::convolution
{
namespace
{
constexpr std::int64_t kNoBlock = std::numeric_limits<std::int64_t>::min();
}

// ------------------------------------------------------------------------------- AlignedFloats
AlignedFloats::AlignedFloats(std::size_t count)
{
    if (count == 0)
        return;
    data_ = static_cast<float*>(pffft_aligned_malloc(count * sizeof(float)));
    if (data_ == nullptr)
        throw std::bad_alloc();
    std::memset(data_, 0, count * sizeof(float)); // also commits the pages before real-time use
    size_ = count;
}

AlignedFloats::~AlignedFloats() { pffft_aligned_free(data_); }

AlignedFloats::AlignedFloats(AlignedFloats&& other) noexcept
    : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0))
{
}

AlignedFloats& AlignedFloats::operator=(AlignedFloats&& other) noexcept
{
    if (this != &other)
    {
        pffft_aligned_free(data_);
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
    }
    return *this;
}

// ------------------------------------------------------------------------------------ FftStage
FftStage::~FftStage()
{
    if (setup_ != nullptr)
        pffft_destroy_setup(setup_);
}

bool FftStage::prepare(const StageLayout& maxLayout, int numSources, int numReceivers)
{
    blockSize_ = maxLayout.blockSize;
    fftSize_ = 2 * blockSize_;
    ticksPerBlock_ = blockSize_ / PartitionPlan::kTickSize;
    maxPartitions_ = maxLayout.partitions;
    numSources_ = numSources;
    numReceivers_ = numReceivers;
    if (ticksPerBlock_ < 1 || blockSize_ % PartitionPlan::kTickSize != 0 || maxPartitions_ < 1
        || pffft_is_valid_size(fftSize_, PFFFT_REAL) == 0)
        return false;

    if (setup_ != nullptr)
        pffft_destroy_setup(setup_);
    setup_ = pffft_new_setup(fftSize_, PFFFT_REAL);
    if (setup_ == nullptr)
        return false;

    const auto n = static_cast<std::size_t>(fftSize_);
    fdl_ = AlignedFloats(static_cast<std::size_t>(numSources) * maxPartitions_ * n);
    accumulators_ = AlignedFloats(kSlots * static_cast<std::size_t>(numReceivers) * n);
    outputs_ = AlignedFloats(kSlots * static_cast<std::size_t>(numReceivers) * n);
    scratch_ = AlignedFloats(n);
    work_ = AlignedFloats(n);

    // Relative cost of one step, used to spread a block's work evenly over its ticks: a real
    // FFT of size N ~ N log2 N / 4, a complex multiply-accumulate over N floats ~ N.
    fftCost_ = 0.25 * std::log2(static_cast<double>(fftSize_));
    macCost_ = 1.0;
    reset();
    return true;
}

void FftStage::transformPartition(const float* taps, int count, float* spectrum, float* scratch,
                                  float* work) const noexcept
{
    const float scale = 1.0f / static_cast<float>(fftSize_);
    count = std::clamp(count, 0, blockSize_);
    for (int i = 0; i < count; ++i)
        scratch[i] = taps[i] * scale;
    std::fill(scratch + count, scratch + fftSize_, 0.0f);
    pffft_transform(setup_, scratch, spectrum, work, PFFFT_FORWARD);
}

void FftStage::reset() noexcept
{
    window_ = Window {};
    for (int a = 0; a < kSlots; ++a)
    {
        computed_[a][0] = computed_[a][1] = kNoBlock;
        validFrom_[a] = -1;
    }
}

void FftStage::clearSlot(int slot) noexcept
{
    window_.alive[slot] = false;
    computed_[slot][0] = computed_[slot][1] = kNoBlock;
    validFrom_[slot] = -1;
}

float* FftStage::fdl(int source, std::int64_t block) noexcept
{
    const auto index = static_cast<std::size_t>(source) * maxPartitions_
                       + static_cast<std::size_t>(block % maxPartitions_);
    return fdl_.data() + index * fftSize_;
}

float* FftStage::accumulator(int slot, int receiver) noexcept
{
    return accumulators_.data()
           + (static_cast<std::size_t>(slot) * numReceivers_ + receiver) * fftSize_;
}

float* FftStage::output(int slot, int receiver, int half) noexcept
{
    return outputs_.data() + (static_cast<std::size_t>(slot) * numReceivers_ + receiver) * fftSize_
           + static_cast<std::size_t>(half) * blockSize_;
}

const float* FftStage::output(int slot, int receiver, int half) const noexcept
{
    return outputs_.data() + (static_cast<std::size_t>(slot) * numReceivers_ + receiver) * fftSize_
           + static_cast<std::size_t>(half) * blockSize_;
}

// Steps of one block, in order: [forward FFT per source] then, per taking-part slot and receiver,
// [MAC per source and partition][inverse FFT].
void FftStage::beginWindow(std::int64_t block, const StageKernels (&kernels)[kSlots]) noexcept
{
    window_ = Window {};
    window_.block = block;
    window_.numSteps = numSources_;
    window_.totalCost = numSources_ * fftCost_;
    for (int a = 0; a < kSlots; ++a)
    {
        if (kernels[a].spectra == nullptr || kernels[a].partitions <= 0)
            continue;
        window_.spectra[a] = kernels[a].spectra;
        window_.partitions[a] = std::min(kernels[a].partitions, maxPartitions_);
        window_.alive[a] = true;
        const int macs = numSources_ * window_.partitions[a];
        window_.numSteps += numReceivers_ * (macs + 1);
        window_.totalCost += numReceivers_ * (macs * macCost_ + fftCost_);
        if (validFrom_[a] < 0)
            validFrom_[a] = (block + 2) * blockSize_;
    }
}

double FftStage::stepCost(int step) const noexcept
{
    if (step < numSources_)
        return fftCost_;
    step -= numSources_;
    for (int a = 0; a < kSlots; ++a)
    {
        const int macs = numSources_ * window_.partitions[a];
        if (macs == 0)
            continue;
        const int steps = numReceivers_ * (macs + 1);
        if (step < steps)
            return step % (macs + 1) < macs ? macCost_ : fftCost_;
        step -= steps;
    }
    return 0.0;
}

void FftStage::runStep(int step, const InputRing& input) noexcept
{
    const std::int64_t j = window_.block;
    const std::int64_t B = blockSize_;
    if (step < numSources_)
    {
        // Forward FFT of input samples [jB - B, jB + B) (zero before time 0).
        const int s = step;
        float* frame = scratch_.data();
        const float* ring = input.channel(s);
        const std::int64_t mask = input.size - 1;
        for (std::int64_t i = 0; i < 2 * B;)
        {
            const std::int64_t t = j * B - B + i;
            if (t < 0)
            {
                const std::int64_t zeros = std::min<std::int64_t>(-t, 2 * B - i);
                std::fill(frame + i, frame + i + zeros, 0.0f);
                i += zeros;
                continue;
            }
            const std::int64_t at = t & mask;
            const std::int64_t run = std::min<std::int64_t>(input.size - at, 2 * B - i);
            std::memcpy(frame + i, ring + at, sizeof(float) * static_cast<std::size_t>(run));
            i += run;
        }
        pffft_transform(setup_, frame, fdl(s, j), work_.data(), PFFFT_FORWARD);
        return;
    }

    step -= numSources_;
    for (int a = 0; a < kSlots; ++a)
    {
        const int partitions = window_.partitions[a];
        const int macs = numSources_ * partitions;
        if (macs == 0)
            continue;
        const int steps = numReceivers_ * (macs + 1);
        if (step >= steps)
        {
            step -= steps;
            continue;
        }
        if (!window_.alive[a])
            return;
        const int r = step / (macs + 1);
        const int k = step % (macs + 1);
        float* acc = accumulator(a, r);
        if (k < macs)
        {
            const int s = k / partitions;
            const int p = k % partitions;
            if (k == 0)
            {
                // First term (s = 0, p = 0, always a valid block): overwrite the accumulator.
                const auto path = static_cast<std::size_t>(r * numSources_);
                const float* h = window_.spectra[a] + path * partitions * fftSize_;
                pffft_zconvolve_scale(setup_, fdl(0, j), h, acc, 1.0f);
                return;
            }
            if (j - p < 0)
                return; // block before time 0: silent input
            const float* h = window_.spectra[a]
                             + (static_cast<std::size_t>(r * numSources_ + s) * partitions + p)
                                   * fftSize_;
            pffft_zconvolve_accumulate(setup_, fdl(s, j - p), h, acc, 1.0f);
            return;
        }
        // Inverse FFT; the last B samples of the circular result are the block's output.
        float* frame = scratch_.data();
        pffft_transform(setup_, acc, frame, work_.data(), PFFFT_BACKWARD);
        std::memcpy(output(a, r, static_cast<int>(j & 1)), frame + blockSize_,
                    sizeof(float) * static_cast<std::size_t>(blockSize_));
        return;
    }
}

void FftStage::finishWindow() noexcept
{
    for (int a = 0; a < kSlots; ++a)
        if (window_.partitions[a] > 0 && window_.alive[a])
            computed_[a][window_.block & 1] = window_.block;
    window_.block = -1;
}

void FftStage::tick(std::int64_t time, const InputRing& input,
                    const StageKernels (&kernels)[kSlots]) noexcept
{
    // Tick u = time / 64 - 1 is tick q of the window of block j (see class comment).
    const std::int64_t u = time / PartitionPlan::kTickSize - 1;
    const std::int64_t j = u / ticksPerBlock_ - 1;
    const int q = static_cast<int>(u % ticksPerBlock_);
    if (j < 0)
        return;
    if (q == 0)
        beginWindow(j, kernels);
    else if (window_.block != j)
        return;

    const bool lastTick = q == ticksPerBlock_ - 1;
    const double budget = window_.totalCost * (q + 1) / ticksPerBlock_;
    while (window_.nextStep < window_.numSteps)
    {
        const double cost = stepCost(window_.nextStep);
        if (!lastTick && window_.doneCost + 0.5 * cost > budget)
            break;
        runStep(window_.nextStep, input);
        window_.doneCost += cost;
        ++window_.nextStep;
    }
    if (lastTick)
        finishWindow();
}

void FftStage::addOutput(int slot, int receiver, std::int64_t time, int numSamples,
                         float* y) const noexcept
{
    const std::int64_t B = blockSize_;
    const std::int64_t j = time / B - 2;
    if (j < 0)
        return;
    const int half = static_cast<int>(j & 1);
    if (computed_[slot][half] != j)
        return;
    const float* src = output(slot, receiver, half) + (time - (j + 2) * B);
    for (int i = 0; i < numSamples; ++i)
        y[i] += src[i];
}
} // namespace nowave::convolution
