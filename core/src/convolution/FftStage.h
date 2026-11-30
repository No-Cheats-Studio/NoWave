// One uniformly partitioned overlap-save stage of the zero-latency convolver (PFFFT).
#pragma once

#include "convolution/PartitionPlan.h"

#include <nowave/types.h>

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

/**
 * Sources with an input (Convolver limits, review R4a-M1): only they have a row in the input ring
 * and in the frequency-domain delay lines. Rows are dense and follow the source order.
 */
struct InputMap
{
    int count = 0;                 // sources with an input (rows)
    int rowOf[kMaxSources] {};     // row of source s, -1 = no input (silent source)
    int sourceOf[kMaxSources] {};  // source of row i < count

    /** Map of the sources in `mask` among the first numSources (bit s = source s). */
    static InputMap of(std::uint32_t mask, int numSources) noexcept;
};

/** Time-domain input of the sources with an input: power-of-two ring indexed by the absolute sample time. */
struct InputRing
{
    std::vector<float> samples; // rows (InputMap::count) x size
    std::int64_t size = 0;

    float* channel(int row) noexcept { return samples.data() + row * size; }
    const float* channel(int row) const noexcept { return samples.data() + row * size; }
};

/** The partition spectra a kernel set holds for one stage; partitions == 0: no part. */
struct StageKernels
{
    // Spectrum of stored path i, partition p (2B floats, scaled by 1 / 2B):
    // spectra + (i * partitions + p) * 2B. Receiver r owns the stored paths
    // [receiverPaths[r], receiverPaths[r + 1]); stored path i reads source pathSources[i].
    const float* spectra = nullptr;      // may be nullptr if the set stores no path
    int partitions = 0;
    const int* receiverPaths = nullptr;  // numReceivers + 1 offsets (required if partitions > 0)
    const int* pathSources = nullptr;    // one source per stored path
};

/**
 * Stage with block size B covering taps [2B, 2B + P B). Input block j (samples [jB, jB + B)) is
 * complete at time (j + 1) B; its work (forward FFT per source, complex multiply-accumulate per
 * path and partition, inverse FFT per receiver) is spread over the B / 64 ticks up to (j + 2) B,
 * which is exactly when its B output samples [(j + 2) B, (j + 3) B) start. One frequency-domain
 * delay line per source with an input serves both kernel slots (old and new set during a
 * crossfade). The multiply-accumulates run only for the stored paths of a slot's set whose source
 * has an input, the inverse FFTs only for receivers with at least one stored path; the outputs of
 * other receivers are never written.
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
    bool prepare(const StageLayout& maxLayout, const InputMap& inputs, int numReceivers);

    /** Not real-time: a zeroed delay line for `rows` sources with an input (may throw bad_alloc). */
    AlignedFloats makeDelayLine(int rows) const;
    /**
     * Not real-time, not concurrently with tick(): takes over `delayLine` (from makeDelayLine with
     * inputs.count rows) and forgets all blocks as reset() does. Never throws.
     */
    void setInputs(const InputMap& inputs, AlignedFloats delayLine) noexcept;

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
    /** Position of the next slot step: multiply-accumulate `term` or, at the end, the inverse FFT. */
    struct Cursor
    {
        int slot = kSlots; // kSlots: no slot step left
        int receiver = 0;
        int term = 0;      // < paths x partitions: MAC of path first + term / P, partition term % P
    };

    struct Window
    {
        std::int64_t block = -1;
        const float* spectra[kSlots] {};
        const int* pathSources[kSlots] {}; // dereferenced only while the slot is alive
        // Copied at the window start, so the step sequence never reads a set retired mid-window.
        int receiverPaths[kSlots][kMaxReceivers + 1] {};
        int partitions[kSlots] {}; // 0: the slot takes no part in this block
        bool alive[kSlots] {};     // cleared when the slot's set is replaced mid-window
        int numSteps = 0;
        int nextStep = 0;
        Cursor cursor;             // slot step at nextStep (once nextStep >= inputs_.count)
        double totalCost = 0.0;
        double doneCost = 0.0;
    };

    void beginWindow(std::int64_t block, const StageKernels (&kernels)[kSlots]) noexcept;
    int windowPaths(int slot, int receiver) const noexcept;
    void seekCursor(int slot, int receiver) noexcept;
    void advanceCursor() noexcept;
    double stepCost(int step) const noexcept;
    void runStep(int step, const InputRing& input) noexcept;
    void finishWindow() noexcept;

    float* fdl(int row, std::int64_t block) noexcept;
    float* accumulator(int slot, int receiver) noexcept;
    float* output(int slot, int receiver, int half) noexcept;
    const float* output(int slot, int receiver, int half) const noexcept;

    PFFFT_Setup* setup_ = nullptr;
    int blockSize_ = 0;
    int fftSize_ = 0;
    int ticksPerBlock_ = 0;
    int maxPartitions_ = 0;
    InputMap inputs_;           // sources with an input: the rows of fdl_ and of the input ring
    int numReceivers_ = 0;
    double fftCost_ = 0.0;
    double macCost_ = 0.0;

    AlignedFloats fdl_;         // inputs_.count x maxPartitions x 2B
    AlignedFloats accumulators_; // kSlots x numReceivers x 2B
    AlignedFloats outputs_;     // kSlots x numReceivers x 2 halves x B
    AlignedFloats scratch_;     // 2B
    AlignedFloats work_;        // 2B

    Window window_;
    std::int64_t computed_[kSlots][2] {}; // block held by each output half, or kNoBlock
    std::int64_t validFrom_[kSlots] {};
};
} // namespace nowave::convolution
