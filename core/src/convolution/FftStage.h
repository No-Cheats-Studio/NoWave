// One uniformly partitioned overlap-save stage of the zero-latency convolver (PFFFT).
#pragma once

#include "convolution/PartitionPlan.h"

#include <cstddef>
#include <cstdint>
#include <vector>

struct PFFFT_Setup;

namespace nowave::convolution
{
/** 64-byte aligned float array (pffft_aligned_malloc), zero-filled on allocation. */
class AlignedFloats
{
public:
    AlignedFloats() = default;
    explicit AlignedFloats(std::size_t count);
    ~AlignedFloats();
    AlignedFloats(AlignedFloats&& other) noexcept;
    AlignedFloats& operator=(AlignedFloats&& other) noexcept;
    AlignedFloats(const AlignedFloats&) = delete;
    AlignedFloats& operator=(const AlignedFloats&) = delete;

    float* data() noexcept { return data_; }
    const float* data() const noexcept { return data_; }
    std::size_t size() const noexcept { return size_; }

private:
    float* data_ = nullptr;
    std::size_t size_ = 0;
};

/** Time-domain input of all sources: power-of-two ring indexed by the absolute sample time. */
struct InputRing
{
    std::vector<float> samples; // numSources x size
    std::int64_t size = 0;

    float* channel(int source) noexcept { return samples.data() + source * size; }
    const float* channel(int source) const noexcept { return samples.data() + source * size; }
};

/** The partition spectra a kernel set holds for one stage; spectra == nullptr: no part. */
struct StageKernels
{
    // Spectrum of path (receiver r, source s), partition p (2B floats, scaled by 1 / 2B):
    // spectra + ((r * numSources + s) * partitions + p) * 2B
    const float* spectra = nullptr;
    int partitions = 0;
};

/**
 * Stage with block size B covering taps [2B, 2B + P B). Input block j (samples [jB, jB + B)) is
 * complete at time (j + 1) B; its work (forward FFT per source, complex multiply-accumulate per
 * path and partition, inverse FFT per receiver) is spread over the B / 64 ticks up to (j + 2) B,
 * which is exactly when its B output samples [(j + 2) B, (j + 3) B) start. One frequency-domain
 * delay line per source serves both kernel slots (old and new set during a crossfade).
 */
class FftStage
{
public:
    static constexpr int kSlots = 2;

    FftStage() = default;
    ~FftStage();
    FftStage(const FftStage&) = delete;
    FftStage& operator=(const FftStage&) = delete;

    /** Allocates for the largest layout this stage will see. Not real-time. */
    bool prepare(const StageLayout& maxLayout, int numSources, int numReceivers);

    int blockSize() const noexcept { return blockSize_; }
    int maxPartitions() const noexcept { return maxPartitions_; }

    /**
     * Spectrum (2B floats) of `count` taps (count <= B, zero-padded), scaled for the inverse
     * transform. Thread-safe; scratch and work are 2B aligned floats owned by the caller.
     */
    void transformPartition(const float* taps, int count, float* spectrum, float* scratch,
                            float* work) const noexcept;

    // ---- audio thread
    /** Forgets all blocks (time restarts at 0); every slot loses its outputs. */
    void reset() noexcept;
    /** The slot gets another kernel set (or none): stop its work, drop its outputs. */
    void clearSlot(int slot) noexcept;
    /** First output sample the slot's current set computed in this stage, -1 = not yet. */
    std::int64_t validFrom(int slot) const noexcept { return validFrom_[slot]; }
    /** Runs the work scheduled for the tick at `time` (a multiple of kTickSize, > 0). */
    void tick(std::int64_t time, const InputRing& input,
              const StageKernels (&kernels)[kSlots]) noexcept;
    /** y[i] += this stage's output of the slot and receiver at time + i, i < numSamples. */
    void addOutput(int slot, int receiver, std::int64_t time, int numSamples,
                   float* y) const noexcept;

private:
    struct Window
    {
        std::int64_t block = -1;
        const float* spectra[kSlots] {};
        int partitions[kSlots] {}; // 0: the slot takes no part in this block
        bool alive[kSlots] {};     // cleared when the slot's set is replaced mid-window
        int numSteps = 0;
        int nextStep = 0;
        double totalCost = 0.0;
        double doneCost = 0.0;
    };

    void beginWindow(std::int64_t block, const StageKernels (&kernels)[kSlots]) noexcept;
    double stepCost(int step) const noexcept;
    void runStep(int step, const InputRing& input) noexcept;
    void finishWindow() noexcept;

    float* fdl(int source, std::int64_t block) noexcept;
    float* accumulator(int slot, int receiver) noexcept;
    float* output(int slot, int receiver, int half) noexcept;
    const float* output(int slot, int receiver, int half) const noexcept;

    PFFFT_Setup* setup_ = nullptr;
    int blockSize_ = 0;
    int fftSize_ = 0;
    int ticksPerBlock_ = 0;
    int maxPartitions_ = 0;
    int numSources_ = 0;
    int numReceivers_ = 0;
    double fftCost_ = 0.0;
    double macCost_ = 0.0;

    AlignedFloats fdl_;         // numSources x maxPartitions x 2B
    AlignedFloats accumulators_; // kSlots x numReceivers x 2B
    AlignedFloats outputs_;     // kSlots x numReceivers x 2 halves x B
    AlignedFloats scratch_;     // 2B
    AlignedFloats work_;        // 2B

    Window window_;
    std::int64_t computed_[kSlots][2] {}; // block held by each output half, or kNoBlock
    std::int64_t validFrom_[kSlots] {};
};
} // namespace nowave::convolution
