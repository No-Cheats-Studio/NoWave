// Zero-latency, allocation-free and lock-free multichannel convolution (non-uniformly partitioned,
// PFFFT) with a linear crossfade when the impulse responses change.
#pragma once

#include <nowave/ImpulseResponseSet.h>
#include <nowave/convolution/KernelSet.h>
#include <nowave/types.h>

#include <cstdint>
#include <memory>

namespace nowave
{
/** Fixed configuration of a Convolver; changing it needs a new prepare(). */
struct ConvolverLimits
{
    double sampleRate = 48000.0;         // kMinSampleRate .. kMaxSampleRate
    int numSources = 1;                  // input channels, 1 .. kMaxSources
    int numReceivers = 1;                // output channels, 1 .. kMaxReceivers
    double maxIrSeconds = kMaxIrSeconds; // longest impulse response, (0, kMaxIrSeconds]
};

/** What the audio side is doing with the kernel sets (see Convolver::phase()). */
enum class ConvolverPhase
{
    Idle,       // one set (or none: silence) is playing
    WarmingUp,  // a new set is computing its first FFT blocks; the old set still plays alone
    Crossfading // linear crossfade from the old to the new set
};

/**
 * Convolves every source with every receiver/source impulse response and sums per receiver:
 * out[r] = sum over s of in[s] * h[r][s]. No latency: out[0] already contains in[0] * h[0].
 *
 * Partitioning: the first kHeadLength taps run as a direct FIR on the host block, the rest in
 * uniformly partitioned FFT stages of growing block size (64 ... 16384). A stage with block size B
 * starts at tap 2B, so its work can be spread over B / 64 ticks of 64 samples and is finished
 * before its first output sample is due. Any host block size works, also sizes that change from
 * call to call. All sources share one frequency-domain delay line per stage.
 *
 * Kernel handover: makeKernels() (any non-real-time thread) -> submit() (one producer thread,
 * e.g. the simulation thread) -> the audio thread takes the newest submitted set at the start of
 * process() when no crossfade is running. A set submitted while another is still waiting
 * replaces it; the replaced set is freed by submit(). The new set first computes its own FFT
 * blocks (warm-up, at most 2 x 16384 samples), then the output crossfades linearly over
 * kCrossfadeSeconds. Old sets go to a retire queue and are freed by collectRetired(), which must
 * be called from the submitting thread. The audio thread never allocates, frees, locks or waits.
 *
 * Threads: prepare() and the destructor must not run concurrently with any other member.
 * process(), reset(), phase(), position() and crossfadeStart() belong to the audio thread.
 */
class Convolver
{
public:
    static constexpr double kCrossfadeSeconds = 0.025;
    /** Taps of the direct FIR head (L0 = 2 x the smallest FFT block). */
    static constexpr int kHeadLength = 128;
    /** Longest warm-up of a new kernel set in samples (2 x the largest FFT block). */
    static constexpr int kMaxWarmUpSamples = 2 * 16384;

    Convolver();
    ~Convolver();

    Convolver(const Convolver&) = delete;
    Convolver& operator=(const Convolver&) = delete;

    /**
     * Allocates all audio-side memory for the limits and drops every kernel set (silence until
     * the next submit). Not real-time. Returns false (and stays unprepared) for invalid limits.
     */
    bool prepare(const ConvolverLimits& limits);

    bool isPrepared() const noexcept;
    const ConvolverLimits& limits() const noexcept;
    /** Longest accepted impulse response in samples. */
    int maxIrLength() const noexcept;
    /** Crossfade length in samples at the prepared sample rate. */
    int crossfadeLength() const noexcept;

    /**
     * Partitions and transforms the impulse responses. Thread-safe against process() and
     * submit(); allocates. Returns nullptr if not prepared or if the set does not match the
     * limits (sources, receivers, sample rate, length <= maxIrLength(), data size).
     */
    std::unique_ptr<KernelSet> makeKernels(const ImpulseResponseSet& irs) const;

    /**
     * Hands a kernel set to the audio thread. Returns false (and frees the set here) if it was
     * not made by this Convolver since its last prepare(). Never blocks.
     */
    bool submit(std::unique_ptr<KernelSet> kernels);

    /** Frees kernel sets the audio thread has retired. Call from the submitting thread. */
    int collectRetired();

    /**
     * Kernel sets made by this Convolver that are still alive, wherever they are: held by the
     * caller, pending, playing, fading out, retired or held back by the audio thread. Lets the
     * producer bound the memory (phase-1 P09, review R1-W4). Any thread.
     */
    int liveKernelSets() const noexcept;

    /** Heap bytes of a KernelSet for `paths` paths of `length` samples (memory budgets). */
    static std::size_t kernelSetBytes(int paths, int length);

    /**
     * Real-time: in[numSources] -> out[numReceivers], any numSamples >= 0. An output channel may
     * alias an input channel (in-place processing).
     */
    void process(const float* const* in, float* const* out, int numSamples) noexcept;

    /**
     * Real-time: forgets the input history (as if the input had been silent forever) and
     * finishes a running warm-up or crossfade at once. The kernel sets stay.
     */
    void reset() noexcept;

    ConvolverPhase phase() const noexcept;
    /** Samples processed since prepare() or reset(). */
    std::int64_t position() const noexcept;
    /** position() at which the latest crossfade started, -1 if none since prepare()/reset(). */
    std::int64_t crossfadeStart() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace nowave
