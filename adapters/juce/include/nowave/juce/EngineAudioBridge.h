// JUCE adapter (NoWave::juce): the NoWave engine on the audio thread of a plugin with a main input
// bus, up to three sidechain buses and a mono or stereo output (phase-1 P11, phase-3 P3-07).
#pragma once

#include <nowave/convolution/Convolver.h>
#include <nowave/engine/Engine.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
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
 * Channels of the host's input buses (phase 3, Q29): the main input with 1 or 2 channels and the
 * sidechains 1..3 with 0 (off), 1 or 2 channels each. Bus b feeds source group b.
 */
struct BusChannels
{
    int main = 2;
    std::array<int, 3> sidechain { 0, 0, 0 };

    /** Channels of bus b (0 = main, 1..3 = sidechains); 0 out of range. */
    int of(int bus) const noexcept;
    /** main in 1..2, every sidechain in 0..2. */
    bool valid() const noexcept;
};

/**
 * Host channels <-> engine slots and receivers (phase-1 plan 3.8, power-equal summation; phase 3:
 * one source group per bus with the fixed slots 2g and 2g + 1). Real-time safe: no allocation, no
 * locks.
 *
 * Bus of a source group to its two slots (toSources):
 *   GroupRouting::Mono (the group's IR has one emitter, slot 2g; Vocal):
 *     stereo: slot 2g = (L + R) power-preserving (PowerPreservingDownmix), slot 2g + 1 = R
 *     mono:   x into both slots
 *   GroupRouting::Split (two emitters; SpeakerBox, PA):
 *     stereo: L -> slot 2g, R -> slot 2g + 1
 *     mono:   x into both slots, unscaled. The normalisation (decision E1, per group P3-Q2) gives
 *             every receiver the energy 1 summed over the group's sources, and the paths of the two
 *             sources are uncorrelated, so x reaches the receiver with its own power. (Plan 3.8
 *             says x / sqrt(2) each, which assumes fully correlated paths and is 3 dB too quiet;
 *             ENTSCHEIDUNGEN.md P11.)
 *   no channels: both slots silent.
 *   The second slot carries R (or x) in both modes although a one-emitter IR has no path for it:
 *   its input history is then complete when a two-emitter IR fades in, and the paths of a fading
 *   two-emitter IR keep their input until the crossfade ends (review R2-5a, ENTSCHEIDUNGEN P3-07).
 * Receivers to outputs (toHost):
 *   1 receiver  -> stereo: the receiver on both channels
 *   2 receivers -> stereo: receiver 0 -> L, receiver 1 -> R
 *   1 receiver  -> mono:   the receiver
 *   2 receivers -> mono:   (r0 + r1) power-preserving
 * The dry signal follows the same rules with one source and one receiver: stereo -> mono is the
 * power-preserving sum, mono -> stereo copies.
 */
namespace routing
{
/** Channels per host bus. */
inline constexpr int kMaxHostChannels = 2;
/** Engine slots per source group (bus). */
inline constexpr int kMaxEmitters = kSlotsPerGroup;
/** Host input buses: the main input and 3 sidechains, one source group each. */
inline constexpr int kMaxBuses = kMaxSourceGroups;

enum class GroupRouting
{
    Mono, // the group's IR has one emitter
    Split // two emitters
};

/**
 * hostChannels (0..2) channels of one bus -> the kMaxEmitters slots of its group (see above).
 * `downmix` sums stereo for GroupRouting::Mono.
 */
void toSources(const float* const* host, int hostChannels, float* const* slots, GroupRouting mode,
               int numSamples, PowerPreservingDownmix& downmix) noexcept;
/** activeReceivers (1..2) receiver channels -> hostChannels (1..2) output channels. */
void toHost(const float* const* receivers, int activeReceivers, float* const* host, int hostChannels,
            int numSamples, PowerPreservingDownmix& downmix) noexcept;
/** Dry path: inputs (1..2) -> outputs (1..2). Outputs must not alias inputs. */
void dry(const float* const* in, int inputs, float* const* out, int outputs, int numSamples,
         PowerPreservingDownmix& downmix) noexcept;
} // namespace routing

/**
 * Owns a nowave::Engine with kMaxSources (8) slots and 2 receivers and maps the host buses onto it:
 * bus b (0 = main, 1..3 = sidechains) feeds the slots 2b and 2b + 1 (see routing), the receivers
 * feed the output. The routing of a group (one or two emitters) and the number of receivers are
 * read from each new impulse-response set (paths of unused slots and receivers are exactly zero).
 *
 * Routing and IR switch together (review R2-5a, P5-06c, P5-06d): the IR callback stores the pair
 * (IR serial, routing) in a lock-free store with 4 places (the oldest is overwritten). The audio
 * thread takes a routing over when Engine::audibleIrSerial() reaches its serial, i.e. when the
 * kernel crossfade to that IR starts. The engine's crossfade lasts kCrossfadeSeconds, and every
 * part of the routing switches along with it, in step:
 *   Outputs: the engine hands the old and the new IR's receivers over apart
 *     (ConvolverSwitchOutput); each is mapped to the host channels with its own routing (toHost)
 *     and the two are crossfaded per channel with the kernel crossfade's law and weight
 *     (CrossfadeLaw). So one receiver -> two (Microphone -> Ears) goes on the right channel
 *     straight from the microphone to the right ear, never through the left ear.
 *   Inputs: a group's first slot blends (downmix <-> L) over the rest of the crossfade, with the
 *     same law on the inputs: scaled by sqrt(((1 - w) Ps + w Pl) / Pmix) with the powers of the
 *     sum, of L and of their linear mix since the blend started, gain in [1, CrossfadeLaw::kMaxGain],
 *     so the slot's level follows the line from the sum's to L's instead of sinking (-0.7 dB in the
 *     middle for uncorrelated L and R).
 *   Coming from silence (no IR played) the routing switches at once. While a new IR is pending or
 *   an input blend runs, the engine is called in pieces of at most kRoutingTickSamples, so a
 *   crossfade start is seen within that many samples and the input blend ends with the crossfade.
 *   If the pair of the IR that becomes audible was overwritten (more than 4 IRs published while
 *   one warms up, review R4a-M2), the newest stored pair applies: its IR plays next. A routing that
 *   arrives only after its crossfade has ended applies to the outputs at once and blends the inputs
 *   over kCrossfadeSeconds.
 *   Not covered: both IRs share the input of the first slot, so while it blends each IR also hears
 *   part of the other routing (weighted w (1 - w), and through the IR's memory of the input).
 *   With stereo L != R this costs at most about 0.2 dB in the measured switches (R2-5a, R4a L3);
 *   own inputs per routing would remove it.
 *
 * Inputs (review R4a-M1, decision F9 B): only the slots of the main bus and of the sidechains with
 * channels get an engine input and with it the convolver's FFT delay lines (about 3.8 MB per slot
 * at 48 kHz with 10-s IRs); prepare() sizes them from BusChannels, the constructor for the main
 * bus only. A sidechain without channels is silent anyway.
 *
 * Source gains (sidechains, P3-08): setSourceGain() from any thread; the audio thread ramps to
 * the new gain linearly over Convolver::kCrossfadeSeconds. The main input (group 0) has the gain 1.
 *
 * Threads: prepare() and release() on the control thread (never concurrently with process());
 * process() and reset() on the audio thread (allocation- and lock-free); setSourceGain() and the
 * getters from any thread; engine() for everything else.
 */
class EngineAudioBridge
{
public:
    static constexpr int kNumSources = kMaxSources; // 4 source groups x 2 slots
    static constexpr int kNumReceivers = 2;
    /** Longest engine call while a new IR is pending or the routing blends (one convolver tick). */
    static constexpr int kRoutingTickSamples = 64;
    /**
     * Kernel crossfade of the engine (EngineConfig::crossfadeSeconds) and with it of the routing
     * (P5-06d): long against the early room response, so the inputs can blend along with it.
     */
    static constexpr double kCrossfadeSeconds = 0.2;

    /**
     * Engine configuration of the plugin: 8 x 2 paths, inputs of the main bus, 48 kHz, 512
     * samples, crossfade kCrossfadeSeconds, decisions E1, E2, E5.
     */
    static EngineConfig defaultConfig();

    /**
     * numSources, numReceivers, activeInputs (main bus) and crossfadeSeconds are set by the bridge.
     * Throws std::invalid_argument if the engine rejects the configuration.
     */
    explicit EngineAudioBridge(EngineConfig config = defaultConfig());
    ~EngineAudioBridge();

    EngineAudioBridge(const EngineAudioBridge&) = delete;
    EngineAudioBridge& operator=(const EngineAudioBridge&) = delete;

    Engine& engine() noexcept { return *engine_; }
    const Engine& engine() const noexcept { return *engine_; }

    /**
     * Not real-time. Prepares the engine (a new sample rate synthesises the IR again, without a
     * new trace), allocates the buffers for maxBlockSize samples and starts the simulation thread
     * (again after release()). `in` are the input bus widths, numOutputs the output width (1 or 2).
     * Engine inputs exist for the main bus and the sidechains with channels; other widths at the
     * same rate re-size the delay lines and forget the input history as reset() does, while the IR
     * keeps playing (no resynthesis). False for values out of range. May throw std::bad_alloc.
     */
    bool prepare(double sampleRate, int maxBlockSize, BusChannels in, int numOutputs);
    /** prepare() with the main input only (numInputs channels, no sidechains). */
    bool prepare(double sampleRate, int maxBlockSize, int numInputs, int numOutputs);
    /**
     * Not real-time. Stops the simulation thread (P3-Q12: no wake-ups while the host does not
     * process); the IR stays and keeps playing if process() is called. prepare() starts it again.
     */
    void release();

    /**
     * Real-time: the wet signal. busIn[b] holds BusChannels::of(b) channels (busIn[b] may be
     * nullptr for a bus without channels), out numOutputs channels; any numSamples >= 0 (longer
     * blocks than prepared are split). out may alias input channels. Silent without an IR or
     * before prepare().
     */
    void process(const float* const* const* busIn, float* const* out, int numSamples) noexcept;
    /** Real-time: process() with the main input only (numInputs channels). */
    void process(const float* const* in, float* const* out, int numSamples) noexcept;
    /** Real-time: forgets the input history of the convolution and of the downmixes. */
    void reset() noexcept;

    /**
     * Linear gain of sidechain `group` (1..3), finite and >= 0; false (unchanged) otherwise or
     * for group 0, whose gain is 1. Any thread, lock-free.
     */
    bool setSourceGain(int group, float gain) noexcept;

    BusChannels busChannels() const noexcept { return buses; }
    int numInputs() const noexcept { return buses.main; }
    int numOutputs() const noexcept { return outputs; }
    int maxBlockSize() const noexcept { return blockSize; }
    /** IR serial whose routing the audio thread uses (0 before the first). Any thread. */
    std::uint64_t routingSerial() const noexcept { return routedSerial.load(std::memory_order_relaxed); }

    /**
     * Simulation passes that ended so far (P3-08, offline wait): the engine's status callback,
     * which follows the IR callback and the release of the IR serial, so after a counted pass with
     * an IR its kernels are handed over and audibleIrSerial() can report it. Every traced or
     * resynthesised pass counts, with or without an IR (NoRoom, Failed); skipped rounds (no
     * significant change) and passes cancelled by release() do not. Any thread.
     */
    std::uint64_t passCount() const noexcept { return passes.load(std::memory_order_acquire); }
    /**
     * Not real-time: waits until passCount() > after, at most `timeout`. `cancel` (may be nullptr)
     * is polled every kCancelPollMs milliseconds. True if a pass ended, false on timeout or cancel.
     */
    bool waitForPass(std::uint64_t after, std::chrono::milliseconds timeout,
                     const std::atomic<bool>* cancel = nullptr) const;
    static constexpr int kCancelPollMs = 10;

    /** Routing of one IR set: active slots (bit s = slot s carries a path) and receivers. */
    struct RoutingLayout
    {
        std::uint8_t slotMask = 0;
        bool twoReceivers = false;

        friend bool operator==(const RoutingLayout&, const RoutingLayout&) = default;
    };
    /** Routing of an IR set (slots and receivers with at least one non-zero sample). */
    static RoutingLayout routingOf(const ImpulseResponseSet& irs) noexcept;

private:
    /** Linear ramp of a weight, advanced per sample on the audio thread. */
    struct Ramp
    {
        float value = 0.0f;
        float target = 0.0f;
        float step = 0.0f;
        int remaining = 0;

        void jump(float to) noexcept;
        /** Ramps to `to` over `samples`. */
        void moveTo(float to, int samples) noexcept;
        bool active() const noexcept { return remaining > 0; }
        float next() noexcept;
        void advance(int samples) noexcept;
    };

    /**
     * Pairs (IR serial, routing), written by the IR callback (the engine runs its callbacks one at
     * a time) and read by the audio thread. Each place is one atomic word, so no read is torn.
     */
    class LayoutStore
    {
    public:
        static constexpr int kPlaces = 4;
        void push(std::uint64_t serial, RoutingLayout layout) noexcept;
        bool find(std::uint64_t serial, RoutingLayout& layout) const noexcept;
        /** The stored pair with the largest serial; false while the store is empty. */
        bool newest(std::uint64_t& serial, RoutingLayout& layout) const noexcept;
        std::uint64_t latest() const noexcept { return latestSerial.load(std::memory_order_acquire); }

    private:
        std::array<std::atomic<std::uint64_t>, kPlaces> places {};
        std::atomic<std::uint32_t> nextPlace { 0 };
        std::atomic<std::uint64_t> latestSerial { 0 };
    };

    void followIrSerial() noexcept;
    void followAtOnce() noexcept;
    void takeRouting(std::uint64_t audible, bool atOnce) noexcept;
    void adopt(RoutingLayout layout, bool atOnce) noexcept;
    bool blending() const noexcept;
    void routeInputs(const float* const* const* busIn, int pos, int numSamples) noexcept;
    void noteCrossfade(int numSamples) noexcept;
    void routeOutputs(float* const* out, int pos, int numSamples) noexcept;
    void endCrossfade() noexcept;

    std::unique_ptr<Engine> engine_;
    LayoutStore layouts;
    std::array<PowerPreservingDownmix, routing::kMaxBuses> sourceDownmix; // stereo bus -> one slot
    PowerPreservingDownmix receiverDownmix;  // two receivers -> mono (the IR that plays)
    PowerPreservingDownmix incomingDownmix;  // the same for the incoming IR of a crossfade
    // Rows of blockSize samples: kNumSources sources, kNumReceivers receivers of the IR that plays,
    // kNumReceivers of the incoming IR, the crossfade weights, kMaxHostChannels mapped incoming.
    std::vector<float> scratch;
    float* sourceRows[kNumSources] {};
    float* receiverRows[kNumReceivers] {};
    float* incomingRows[kNumReceivers] {};
    float* weightRow = nullptr;
    float* incomingHostRows[routing::kMaxHostChannels] {};
    bool prepared = false;
    BusChannels buses;
    int outputs = 2;
    int blockSize = 0;
    int fadeLength = 9600;     // kCrossfadeSeconds at the prepared rate (the engine's crossfade)
    int gainRampLength = 1200; // Convolver::kCrossfadeSeconds at the prepared rate

    // Audio thread only (prepare() resets them).
    std::uint64_t lastAudible = 0;
    std::array<Ramp, routing::kMaxBuses> split {};   // 0 = GroupRouting::Mono, 1 = Split
    std::array<CrossfadeLaw, routing::kMaxBuses> splitLaw {};
    std::array<Ramp, routing::kMaxBuses> gain {};
    // Receivers of the routing: of the IR in receiverRows, of the incoming IR during a crossfade,
    // of the newest audible IR (adopt()).
    bool playingTwo = false;
    bool incomingTwo = false;
    bool audibleTwo = false;
    int routingPending = 0;      // pieces in which routeOutputs() may still place adopt()'s routing
    bool crossfading = false;    // the last output sample was part of a crossfade
    int crossfadeLeft = 0;       // samples of the crossfade after the current piece (noteCrossfade())
    std::array<CrossfadeLaw, routing::kMaxHostChannels> outputLaw {};

    std::array<std::atomic<float>, routing::kMaxBuses> requestedGain {};
    std::atomic<std::uint64_t> routedSerial { 0 };

    // Pass ends (status callback on the simulation thread or in a synchronous resynthesis).
    std::atomic<std::uint64_t> passes { 0 };
    mutable std::mutex passMutex;
    mutable std::condition_variable passEnded;
};
} // namespace nowave::juce_adapter
