// JUCE adapter (NoWave::juce, phase-1 P11): the NoWave engine on the audio thread of a plugin with
// mono or stereo buses.
#pragma once

#include <nowave/engine/Engine.h>

#include <atomic>
#include <memory>
#include <vector>

namespace nowave::juce_adapter
{
/**
 * Power-preserving sum of two channels into one: out = g * (a + b) with g chosen so that the
 * power of out follows the mean power of a and b. g = 1/sqrt(2) for uncorrelated channels and
 * 1/2 for identical ones (and stays in [1/2, 1/sqrt(2)], e.g. for opposite channels). The powers
 * are smoothed with a time constant of 0.2 s; silence keeps the last gain. Real-time safe.
 *
 * Why not a fixed 1/sqrt(2) (phase-1 plan 3.8): with identical L and R (a mono source on a stereo
 * track) a fixed gain makes the single source 3 dB louder than two sources fed L and R, whose
 * room paths are uncorrelated. Only a correlation-aware gain sums power-equally for every input.
 */
class PowerPreservingDownmix
{
public:
    static constexpr double kTimeConstantSeconds = 0.2;

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    /** out may alias a or b. */
    void process(const float* a, const float* b, float* out, int numSamples) noexcept;
    float gain() const noexcept { return currentGain; }

private:
    double coefficient = 0.9998958; // 0.2 s at 48 kHz until prepare()
    double powerA = 0.0;
    double powerB = 0.0;
    double powerSum = 0.0;
    float currentGain = 0.70710678f;
};

/**
 * Host channels <-> emitters (phase-1 plan 3.8, power-equal summation). Real-time safe: no
 * allocation, no locks. Host buses have 1 (mono) or 2 (stereo) channels, the plugin types 1 or 2
 * sources and receivers.
 *
 * Inputs to sources:
 *   stereo -> 1 source:  (L + R) power-preserving (PowerPreservingDownmix)
 *   stereo -> 2 sources: L -> source 0, R -> source 1
 *   mono   -> 1 source:  x
 *   mono   -> 2 sources: x -> both sources, unscaled. The normalisation (decision E1) gives every
 *                        receiver the energy 1 summed over the sources and the paths of the two
 *                        sources are uncorrelated, so x reaches the receiver with its own power.
 *                        (Plan 3.8 says x / sqrt(2) each, which assumes fully correlated paths and
 *                        is 3 dB too quiet; ENTSCHEIDUNGEN.md P11.)
 * Receivers to outputs:
 *   1 receiver  -> stereo: the receiver on both channels
 *   2 receivers -> stereo: receiver 0 -> L, receiver 1 -> R
 *   1 receiver  -> mono:   the receiver
 *   2 receivers -> mono:   (r0 + r1) power-preserving
 * The dry signal follows the same rules with one source and one receiver: stereo -> mono is the
 * power-preserving sum, mono -> stereo copies.
 */
namespace routing
{
inline constexpr int kMaxHostChannels = 2;
inline constexpr int kMaxEmitters = 2;

/**
 * hostChannels (1..2) input channels -> kMaxEmitters emitter channels; emitters beyond
 * activeSources (1..2) are cleared. `downmix` sums stereo into one source.
 */
void toSources(const float* const* host, int hostChannels, float* const* sources, int activeSources,
               int numSamples, PowerPreservingDownmix& downmix) noexcept;
/** activeReceivers (1..2) receiver channels -> hostChannels (1..2) output channels. */
void toHost(const float* const* receivers, int activeReceivers, float* const* host, int hostChannels,
            int numSamples, PowerPreservingDownmix& downmix) noexcept;
/** Dry path: inputs (1..2) -> outputs (1..2). Outputs must not alias inputs. */
void dry(const float* const* in, int inputs, float* const* out, int outputs, int numSamples,
         PowerPreservingDownmix& downmix) noexcept;
} // namespace routing

/**
 * Owns a nowave::Engine with 2 sources and 2 receivers (the plugin types need at most 2 x 2) and
 * maps the host buses onto it (see routing). The number of sources and receivers in use is read
 * from each new impulse-response set (paths of unused emitters are exactly zero), so the routing
 * always matches the IR that was handed to the convolver last.
 *
 * Threads: prepare() on the control thread (never concurrently with process()); process() and
 * reset() on the audio thread (allocation- and lock-free); engine() for everything else.
 */
class EngineAudioBridge
{
public:
    static constexpr int kNumSources = 2;
    static constexpr int kNumReceivers = 2;

    /** Engine configuration of the plugin: 2 x 2 paths, 48 kHz, 512 samples, decisions E1, E2, E5. */
    static EngineConfig defaultConfig();

    /** Throws std::invalid_argument if the engine rejects the configuration. */
    explicit EngineAudioBridge(EngineConfig config = defaultConfig());
    ~EngineAudioBridge();

    EngineAudioBridge(const EngineAudioBridge&) = delete;
    EngineAudioBridge& operator=(const EngineAudioBridge&) = delete;

    Engine& engine() noexcept { return *engine_; }
    const Engine& engine() const noexcept { return *engine_; }

    /**
     * Not real-time. Prepares the engine (a new sample rate synthesises the IR again, without a
     * new trace), allocates the buffers for maxBlockSize samples and starts the simulation thread.
     * numInputs and numOutputs are the host bus widths (1 or 2). False for values out of range.
     */
    bool prepare(double sampleRate, int maxBlockSize, int numInputs, int numOutputs);

    /**
     * Real-time: the wet signal. in has numInputs channels, out numOutputs channels; any
     * numSamples >= 0 (longer blocks than prepared are split). out may alias in. Silent without
     * an IR or before prepare().
     */
    void process(const float* const* in, float* const* out, int numSamples) noexcept;
    /** Real-time: forgets the input history of the convolution and of the downmixes. */
    void reset() noexcept;

    int numInputs() const noexcept { return inputs; }
    int numOutputs() const noexcept { return outputs; }
    int maxBlockSize() const noexcept { return blockSize; }
    /** Sources and receivers of the IR handed over last (1 or 2 each). */
    int activeSources() const noexcept { return sources.load(std::memory_order_acquire); }
    int activeReceivers() const noexcept { return receivers.load(std::memory_order_acquire); }

private:
    void takeLayoutFrom(const ImpulseResponseSet& irs) noexcept;

    std::unique_ptr<Engine> engine_;
    PowerPreservingDownmix sourceDownmix;   // stereo input -> one source
    PowerPreservingDownmix receiverDownmix; // two receivers -> mono output
    std::vector<float> scratch; // kNumSources + kNumReceivers rows of blockSize samples
    float* sourceRows[kNumSources] {};
    float* receiverRows[kNumReceivers] {};
    bool prepared = false;
    int inputs = 2;
    int outputs = 2;
    int blockSize = 0;
    std::atomic<int> sources { 1 };
    std::atomic<int> receivers { 1 };
};
} // namespace nowave::juce_adapter
