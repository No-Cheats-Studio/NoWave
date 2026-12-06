// Audio side of the engine: the zero-latency convolver and the kernel handover (phase-1 P09).
// Private to nowave_engine.
#pragma once

#include <nowave/ImpulseResponseSet.h>
#include <nowave/convolution/Convolver.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>

namespace nowave::engine
{
struct AudioLayout
{
    double sampleRate = 48000.0;
    int maxBlockSize = 512;
    int numSources = 1;
    int numReceivers = 1;
    double maxIrSeconds = kMaxIrSeconds;
    std::uint32_t activeInputs = kAllInputs; // sources with an input (ConvolverLimits::activeInputs)
    double crossfadeSeconds = kDefaultCrossfadeSeconds; // ConvolverLimits::crossfadeSeconds
};

/**
 * Owns the Convolver. The non-real-time side (prepare(), handOver(), collectRetired()) is
 * serialised by a mutex, so the simulation thread and the control thread can both hand over
 * kernels; process() and reset() run on the audio thread without the mutex.
 *
 * Kernel sets alive at the same time (review R1-W4): handOver() frees the retired sets before it
 * builds a new one, and the simulation thread frees them every 40 ms. A set only moves from
 * pending to a slot to the retire queue, and only handOver() adds sets, so at most
 * kMaxLiveKernelSets exist: playing, incoming (warm-up or crossfade), pending and the one being
 * built. The memory budget of the engine counts that many.
 *
 * Non-finite samples (review R2): NaN or Inf in the input, or an overflow, would stay in the
 * convolver's input history for the length of the IR. process() checks every output block; if a
 * sample is not finite, the block is silenced and the history forgotten (Convolver::reset(), the
 * kernel sets stay). One pass over the output, no allocation.
 *
 * Tags (phase 3, P3-05): handOver() passes the caller's tag with the set to the convolver
 * (Convolver::submit()). The engine tags every published IR with a serial and the silence of a
 * failed pass with 0. A set may fade in before the engine has published its IR (the audio thread
 * takes it right after handOver()), or its publication may fail; audibleTag() therefore reports
 * only tags that releaseTag() has released. A tag that is still not released when the next set
 * is handed over was abandoned and is never reported, also after a later, higher release.
 */
class AudioPath
{
public:
    static constexpr int kMaxLiveKernelSets = 4;

    explicit AudioPath(const AudioLayout& layout) noexcept;

    /**
     * Not real-time; must not run concurrently with process() or reset(). Drops every kernel
     * set (silence until the next handover). False for invalid values.
     */
    bool prepare(const AudioLayout& layout);
    /** Only the block size (the convolver works with any block size). */
    void setMaxBlockSize(int maxBlockSize) noexcept;
    /**
     * Not real-time; like prepare() never concurrently with process() or reset(). Only the sources
     * with an input (Convolver::setActiveInputs()): the kernel sets stay, the input history is
     * forgotten. False (unchanged) if not prepared or no source of the layout is in `inputs`.
     * May throw std::bad_alloc (unchanged).
     */
    bool setActiveInputs(std::uint32_t inputs);

    /**
     * Non-real-time. Builds the kernels and submits them with `tag` (see audibleTag()); the audio
     * thread takes them at the start of the next process(). Returns the generation() the set was
     * accepted in, 0 if rejected (not prepared, or the set does not match: channels, sample rate,
     * length). May throw std::bad_alloc.
     */
    std::uint64_t handOver(const ImpulseResponseSet& irs, std::uint64_t tag = 0);
    /** Non-real-time: frees the kernel sets the audio thread has retired. */
    void collectRetired();

    /**
     * Non-real-time, lock-free: the IR handed over with `tag` (and every earlier one) is published,
     * so audibleTag() may report it from now on. Monotone: a smaller tag changes nothing. Releasing
     * a tag happens-before audibleTag() reports it (release/acquire).
     */
    void releaseTag(std::uint64_t tag) noexcept;
    /**
     * Audio thread, lock-free (atomic loads and one relaxed store, never a wait): the tag of the
     * set that is fading in or playing (Convolver::audibleTag()), but never one that is not
     * released yet or was abandoned (see above). While such a set fades in or plays, the last
     * reported tag stays. Tags given to handOver() must rise (0 excepted). 0 while not
     * prepared, before the first set and while a set with tag 0 plays. Other threads may call it
     * as well (no data race); they see the same rule.
     */
    std::uint64_t audibleTag() const noexcept;

    AudioLayout layout() const;
    bool isPrepared() const noexcept { return prepared.load(std::memory_order_acquire); }
    /**
     * Counts the calls of prepare() (each drops every kernel set). A handover belongs to the
     * generation it was accepted in; once the generation moves on, its IR no longer plays.
     */
    std::uint64_t generation() const noexcept { return preparedGeneration.load(std::memory_order_acquire); }
    double sampleRate() const;
    int maxIrLength() const;
    int liveKernelSets() const noexcept { return convolver.liveKernelSets(); }

    void process(const float* const* in, float* const* out, int numSamples) noexcept;
    /** process() with the two sets of a crossfade apart (Convolver, ConvolverSwitchOutput). */
    void process(const float* const* in, float* const* out, int numSamples,
                 const ConvolverSwitchOutput& split) noexcept;
    void reset() noexcept;

private:
    void convolve(const float* const* in, float* const* out, int numSamples,
                  const ConvolverSwitchOutput* split) noexcept;
    void processPieces(const float* const* in, float* const* out, int numSamples,
                       const ConvolverSwitchOutput* split) noexcept;

    mutable std::mutex mutex; // non-real-time side only
    Convolver convolver;
    AudioLayout current;
    std::atomic<bool> prepared { false };
    std::atomic<std::uint64_t> preparedGeneration { 0 };
    std::atomic<int> maxBlock { 512 };
    int silentOutputs = 0; // outputs to clear while unprepared (written by prepare())
    std::uint64_t lastSubmittedTag = 0;                   // last non-zero tag submitted (mutex)
    std::atomic<std::uint64_t> releasedTag { 0 };         // highest published tag (releaseTag())
    std::atomic<std::uint64_t> validFromTag { 0 };        // tags below were abandoned or are old
    mutable std::atomic<std::uint64_t> reportedTag { 0 }; // last result of audibleTag()
};
} // namespace nowave::engine
