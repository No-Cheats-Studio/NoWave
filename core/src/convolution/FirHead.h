// Direct (time-domain) convolution of the first taps: the latency-free head of the convolver.
#pragma once

#include "convolution/PartitionPlan.h"

#include <vector>

namespace nowave::convolution
{
/**
 * Input history of all sources for the FIR head. Each source keeps its last kHistory samples
 * directly in front of the current segment (at most kMaxSegment samples), so the FIR reads one
 * contiguous window. Audio thread only, except prepare().
 */
class FirHead
{
public:
    static constexpr int kHistory = PartitionPlan::kHeadLength - 1;
    static constexpr int kMaxSegment = PartitionPlan::kTickSize;

    void prepare(int numSources);
    void reset() noexcept;

    /** Stores the next segment of one source (numSamples <= kMaxSegment). */
    void write(int source, const float* input, int numSamples) noexcept;
    /** First sample of the current segment; kHistory older samples are readable before it. */
    const float* segment(int source) const noexcept;
    /** Moves every source past the current segment of numSamples samples. */
    void advance(int numSamples) noexcept;

    /**
     * y[i] += sum over n < numTaps of taps[n] * x[i - n] for i < numSamples; x must allow reading
     * numTaps - 1 samples before it.
     */
    static void accumulate(const float* taps, int numTaps, const float* x, float* y,
                           int numSamples) noexcept;

private:
    static constexpr int kStride = kHistory + kMaxSegment;
    int numSources_ = 0;
    std::vector<float> buffers_; // numSources x kStride
};
} // namespace nowave::convolution
