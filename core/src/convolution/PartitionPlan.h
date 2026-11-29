// Non-uniform partitioning of an impulse response for zero-latency convolution.
#pragma once

#include <array>
#include <cstddef>
#include <vector>

namespace nowave::convolution
{
/** One uniformly partitioned FFT stage: taps [offset, offset + partitions * blockSize). */
struct StageLayout
{
    int blockSize = 0;  // B: partition size; FFT size 2B
    int offset = 0;     // first tap, always 2B (its work then fits into B / kTickSize ticks)
    int partitions = 0; // P >= 1
};

/**
 * Layout: taps [0, kHeadLength) run as a direct FIR, then stages with B = 64, 256, 1024, 4096,
 * 16384, stage k covering [2 B_k, 2 B_(k+1)) (6 partitions) and the last stage the rest. The
 * layout depends only on the IR length in samples; the plan of a shorter IR is always a prefix of
 * the plan of a longer one, so one delay line sized for the longest IR serves every kernel set.
 */
struct PartitionPlan
{
    static constexpr int kTickSize = 64;    // B1: work of all stages is scheduled per 64 samples
    static constexpr int kHeadLength = 128; // L0 = 2 B1
    static constexpr std::array<int, 5> kBlockSizes { 64, 256, 1024, 4096, 16384 };

    int irLength = 0;
    int headLength = 0; // min(kHeadLength, irLength)
    std::vector<StageLayout> stages;

    static PartitionPlan make(int irLength);

    /** Floats of one path's kernels: kHeadLength head taps plus all partition spectra. */
    std::size_t floatsPerPath() const noexcept;
};
} // namespace nowave::convolution
