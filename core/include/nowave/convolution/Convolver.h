// Zero-latency, allocation-free and lock-free multichannel convolution (non-uniformly partitioned,
// PFFFT) with a level-compensated crossfade when the impulse responses change; the crossfade's
// length is configurable and its two sets can be read out separately (P5-06d).
#pragma once

#include <nowave/ImpulseResponseSet.h>
#include <nowave/convolution/KernelSet.h>
#include <nowave/types.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>

namespace nowave
{
/** Every source has an input (ConvolverLimits::activeInputs, EngineConfig::activeInputs). */
inline constexpr std::uint32_t kAllInputs = ~std::uint32_t { 0 };

/** Configuration of a Convolver; changing it needs a new prepare() (activeInputs: setActiveInputs()). */
struct ConvolverLimits
{
    double sampleRate = 48000.0;         // kMinSampleRate .. kMaxSampleRate
    int numSources = 1;                  // input channels, 1 .. kMaxSources
    int numReceivers = 1;                // output channels, 1 .. kMaxReceivers
    double maxIrSeconds = kMaxIrSeconds; // longest impulse response, (0, kMaxIrSeconds]
    /**
     * Sources with an input, bit s = source s (bits from numSources on are ignored; at least one
     * of the others must be set). Only they are convolved and hold an FFT delay line (about
     * 2 floats per IR sample each, the largest part of the audio-side memory, review R4a-M1);
     * the input of the other sources is ignored, so their paths sound silent. limits() reports
     * the mask without the ignored bits.
     */
    std::uint32_t activeInputs = kAllInputs;
    /**
     * Length of the crossfade from the old to the new kernel set, (0, kMaxCrossfadeSeconds]; at
     * least one sample (P5-06d: a caller that blends its own routing along with the switch, like
     * the JUCE adapter, needs a longer one than the default).
     */
    double crossfadeSeconds = kDefaultCrossfadeSeconds;
};

/**
 * Where process() writes a kernel switch for a caller that crossfades it itself (P5-06d): after
 * a channel mapping of its own that differs between the old and the new set, e.g. one receiver on
 * both channels of a stereo output before and two receivers after. Mixing the playing and the
 * incoming set before that mapping would play the new set with the old mapping for a while.
 *   out (process()):  the set that plays, during a crossfade the old one, unscaled; silence if none.
 *   incoming:         numReceivers channels; during a crossfade the incoming set (unscaled; silence
 *                     if it stores no path of a receiver), otherwise 0.
 *   weight:           one value per sample; during a crossfade the weight w in [0, 1) of the
 *                     incoming set, rising linearly from 0 at its start, otherwise kNoCrossfade.
 * With CrossfadeLaw per channel, g ((1 - w) old + w new) of the two (both mapped), the result
 * equals process() without it whenever the mapping is the same for both sets. When a crossfade
 * ends inside the block, out carries the new set from that sample on (weight kNoCrossfade).
 * incoming and weight must not alias the input or out.
 */
struct ConvolverSwitchOutput
{
    static constexpr float kNoCrossfade = -1.0f;
    float* const* incoming = nullptr;
    float* weight = nullptr;
};

/**
 * The level-compensated crossfade law of a kernel switch (P5-06b) for one channel: the output is
 * g ((1 - w) old + w new), w rising linearly from 0 to 1. The gain g makes the power follow the line
 * (1 - w) P_old + w P_new from the old to the new level, with the powers and the cross power of the
 * old and new signal summed since the crossfade started (reset()): a purely linear crossfade would
 * sink by up to 3 dB in the middle, as far as the two signals are uncorrelated. g is 1 for
 * identical signals and at most kMaxGain (signals in opposite phase still cancel in the middle); it
 * depends neither on block sizes nor on the sample rate. Real-time safe, 3 doubles of state.
 */
class CrossfadeLaw
{
public:
    /** Upper bound of the level compensation (+6 dB, P5-06b). */
    static constexpr double kMaxGain = 2.0;

    /**
     * Gain at the weight w of the new signal for the sums since the start: sqrt of the line over the
     * power of the linear mix, within [1, kMaxGain]; 1 for silence, NaN or Inf.
     */
    static float gain(float w, double sumOld, double sumNew, double sumCross) noexcept
    {
        // The linear mix (1 - w) a + w b has the power (1 - w)^2 Pa + w^2 Pb + 2 w (1 - w) C. The
        // line never lies below it (the difference is w (1 - w) |a - b|^2), so the gain is >= 1.
        constexpr double kMaxRatio = kMaxGain * kMaxGain;
        const double b = w;
        const double a = 1.0 - b;
        const double line = a * sumOld + b * sumNew;
        const double mixed = a * a * sumOld + b * b * sumNew + 2.0 * a * b * sumCross;
        if (!(mixed > 0.0) || !(line > mixed))
            return 1.0f;
        return static_cast<float>(std::sqrt(std::min(line / mixed, kMaxRatio)));
    }

    /** Starts a new crossfade (forgets the sums). */
    void reset() noexcept { *this = CrossfadeLaw {}; }
    /** Adds the sample pair to the sums and returns the compensated mix at the weight w. */
    float next(float w, float oldSample, float newSample) noexcept
    {
        sumOld += static_cast<double>(oldSample) * oldSample;
        sumNew += static_cast<double>(newSample) * newSample;
        sumCross += static_cast<double>(oldSample) * newSample;
        return gain(w, sumOld, sumNew, sumCross) * ((1.0f - w) * oldSample + w * newSample);
    }

private:
    double sumOld = 0.0;
    double sumNew = 0.0;
    double sumCross = 0.0;
};

/** What the audio side is doing with the kernel sets (see Convolver::phase()). */
enum class ConvolverPhase
{
    Idle,       // one set (or none: silence) is playing
    WarmingUp,  // a new set is computing its first FFT blocks; the old set still plays alone
    Crossfading // level-compensated crossfade from the old to the new set
};

/**
 * Convolves every source with every receiver/source impulse response and sums per receiver:
 * out[r] = sum over s of in[s] * h[r][s]. No latency: out[0] already contains in[0] * h[0].
 *
 * Partitioning: the first kHeadLength taps run as a direct FIR on the host block, the rest in
 * uniformly partitioned FFT stages of growing block size (64 ... 16384). A stage with block size B
 * starts at tap 2B, so its work can be spread over B / 64 ticks of 64 samples and is finished
 * before its first output sample is due. Any host block size works, also sizes that change from
 * call to call. Each stage keeps one frequency-domain delay line per source with an input
 * (ConvolverLimits::activeInputs).
 *
 * Sparse kernel sets: makeKernels() stores only the paths whose impulse response has a non-zero
 * sample (an all-zero path is empty and sounds silent, exactly as in a dense convolution).
 * Memory (kernelSetBytes()) and the per-path work (FIR head, multiply-accumulate of every
 * partition) scale with the stored paths, the inverse FFTs with the receivers that have one.
 * The forward FFT still runs for every source with an input: the delay line stays complete, so a
 * path that only a later set stores has its full input history. Work per block and stage ~
 * sources-with-an-input forward FFTs + storedPaths x partitions multiply-accumulates +
 * receivers-with-paths inverse FFTs; per sample storedPaths x kHeadLength FIR taps.
 *
 * Kernel handover: makeKernels() (any non-real-time thread) -> submit() (one producer thread,
 * e.g. the simulation thread) -> the audio thread takes the newest submitted set at the start of
 * process() when no crossfade is running. A set submitted while another is still waiting
 * replaces it; the replaced set is freed by submit(). The new set first computes its own FFT
 * blocks (warm-up, at most 2 x 16384 samples), then the output crossfades over
 * ConvolverLimits::crossfadeSeconds (crossfadeLength() samples).
 *
 * Crossfade (P5-06b): per receiver CrossfadeLaw, out = g (1 - w) old + g w new. A caller whose
 * channel mapping differs between the old and the new set reads both sets separately and applies
 * the law after its mapping (ConvolverSwitchOutput, P5-06d).
 *
 * Old sets go to a retire queue and are freed by collectRetired(), which must
 * be called from the submitting thread. The audio thread never allocates, frees, locks or waits.
 *
 * Tags: submit() takes a caller tag per set (e.g. the serial of the published impulse responses).
 * audibleTag() is the tag of the set that is fading in or playing; it changes when the crossfade
 * starts (or at once when the set takes over without one), never during the warm-up, and a set
 * replaced while waiting never shows its tag.
 *
 * Threads: prepare() and the destructor must not run concurrently with any other member.
 * process(), reset(), phase(), position() and crossfadeStart() belong to the audio thread;
 * audibleTag() is written there and may be read anywhere.
 */
class Convolver
{
public:
    /** Default of ConvolverLimits::crossfadeSeconds. */
    static constexpr double kCrossfadeSeconds = kDefaultCrossfadeSeconds;
    /** Upper bound of the crossfade's level compensation (+6 dB, P5-06b). */
    static constexpr double kMaxCrossfadeGain = CrossfadeLaw::kMaxGain;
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

    /**
     * Not real-time; like prepare() never concurrently with any other member. Gives the sources in
     * `inputs` (see ConvolverLimits::activeInputs) their delay lines and frees the others, and
     * forgets the input history as reset() does (a running warm-up or crossfade finishes at once).
     * The kernel sets stay, also a pending one, and so do their tags: the IR keeps playing without
     * a gap. True if prepared and at least one of the first numSources bits is set (an unchanged
     * mask changes nothing, the history stays); false otherwise (unchanged). May throw
     * std::bad_alloc, the convolver is then unchanged.
     */
    bool setActiveInputs(std::uint32_t inputs);

    bool isPrepared() const noexcept;
    const ConvolverLimits& limits() const noexcept;
    /** Longest accepted impulse response in samples. */
    int maxIrLength() const noexcept;
    /** Crossfade length in samples: ConvolverLimits::crossfadeSeconds at the prepared rate. */
    int crossfadeLength() const noexcept;

    /**
     * Partitions and transforms the impulse responses of the non-empty paths (sparse set, see
     * KernelSet::storedPaths()). Thread-safe against process() and submit(); allocates. Returns
     * nullptr if not prepared or if the set does not match the limits (sources, receivers,
     * sample rate, length <= maxIrLength(), data size).
     */
    std::unique_ptr<KernelSet> makeKernels(const ImpulseResponseSet& irs) const;

    /**
     * Hands a kernel set to the audio thread together with the caller's tag (see audibleTag()).
     * Returns false (and frees the set here) if it was not made by this Convolver since its last
     * prepare(). Never blocks. submit(set) is submit(set, 0).
     */
    bool submit(std::unique_ptr<KernelSet> kernels, std::uint64_t tag = 0);

    /** Frees kernel sets the audio thread has retired. Call from the submitting thread. */
    int collectRetired();

    /**
     * Kernel sets made by this Convolver that are still alive, wherever they are: held by the
     * caller, pending, playing, fading out, retired or held back by the audio thread. Lets the
     * producer bound the memory (phase-1 P09, review R1-W4). Any thread.
     */
    int liveKernelSets() const noexcept;

    /**
     * Heap bytes of a KernelSet with `storedPaths` stored paths of `length` samples (memory
     * budgets; 0 for storedPaths <= 0 or length <= 0). With all paths it bounds any set.
     */
    static std::size_t kernelSetBytes(int storedPaths, int length);

    /**
     * Real-time: in[numSources] -> out[numReceivers], any numSamples >= 0. An output channel may
     * alias an input channel (in-place processing).
     */
    void process(const float* const* in, float* const* out, int numSamples) noexcept;
    /**
     * Real-time: as process(), but a crossfade is not mixed: out carries the set that plays, the
     * incoming set and the weight go to `split` (see ConvolverSwitchOutput), which must name
     * numReceivers channels and numSamples weights. Use one of the two overloads throughout a
     * crossfade: the mixing one compensates with the sums of the samples it mixed itself.
     */
    void process(const float* const* in, float* const* out, int numSamples,
                 const ConvolverSwitchOutput& split) noexcept;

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

    /**
     * Tag of the set that is fading in or playing; 0 before the first set and after prepare().
     * Written only by the audio thread (release) when a crossfade starts, when a set takes over
     * without a crossfade and by reset() (the set that then plays); a set that is warming up or
     * was replaced while waiting is not audible yet. Lock-free; meant for the audio thread, but
     * any thread may read it (acquire).
     */
    std::uint64_t audibleTag() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace nowave
