// The NoWave engine: room simulation on its own thread and zero-latency convolution
// (phase-1 plan 3.3 and 3.4).
#pragma once

#include <nowave/ImpulseResponseSet.h>
#include <nowave/engine/EngineConfig.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/Devices.h>
#include <nowave/sim/EmitterLayout.h>
#include <nowave/sim/RaySegment.h>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace nowave
{
struct ConvolverSwitchOutput; // <nowave/convolution/Convolver.h>

namespace engine
{
class AudioPath;
class SimulationLoop;
} // namespace engine

/**
 * Room -> raytrace (GPU or CPU) -> six-band energy -> IR synthesis -> IR length (E2) ->
 * normalisation (E1) -> kernel handover -> zero-latency convolution of numSources inputs into
 * numReceivers outputs.
 *
 * Two ways to simulate:
 * - start(): a simulation thread watches the scene, the emitters, the settings and the device.
 *   After a change it waits 40 ms for further changes (the latest state wins) and then traces if
 *   something changed significantly (1 cm per axis, 1 degree, pattern, count, slots, scene,
 *   settings or device). stop() cancels a running CPU trace or synthesis. Idle, the thread sleeps
 *   without a timer; it only wakes every 40 ms while a second kernel set is alive and waits to be
 *   freed (review R2-5b). If that set outlives the longest switch (about 1 s: process() is not
 *   called), the interval doubles up to 1 s (review R4a-M3); an input change still wakes the
 *   thread at once. Release the thread with stop() while the host does not process (P3-Q12).
 * - simulate(): one pass on the calling thread; only while the thread is not running.
 *
 * Callbacks run on the simulation thread (with simulate() and prepare() without a running thread:
 * on the calling thread), once per pass: the IR callback for a new IR, then the status callback
 * with the final status. They run inside the pass, while the engine holds its internal pass lock;
 * no member a callback may call takes that lock. They may call any member; stop() and the
 * destructor from a callback on the simulation thread do not deadlock: stop() fails, the
 * destructor detaches the thread, which ends after the callback (both logged as errors).
 * Lock inversion: stop() and the destructor wait for a running callback. A callback must not take
 * a lock that is held by a thread while it calls stop() or destroys the engine (that thread would
 * wait for the callback, and the callback for the lock: deadlock).
 *
 * Emitters: up to numSources x numReceivers of the config. With fewer emitters the missing
 * paths stay silent (sources beyond the count are ignored, receivers beyond it output silence).
 * Source slots (phase 3, P3-02): source i always feeds input i; an inactive slot is not traced
 * and its paths stay silent, and with NormalizationMode::PerReceiver every source group reaches
 * each receiver with the energy 1 (P3-Q2). makeSlottedEmitterLayout() builds the 8 slots of the
 * main input and 3 sidechains.
 *
 * Threads: process(), reset() and audibleIrSerial() belong to the audio thread and never allocate,
 * lock or wait. prepare() must not run concurrently with process() or reset() (host contract).
 * publishedIrSerial() is meant for the IR callback (P3-05). All other
 * members may be called from any non-real-time thread; start(), stop(), simulate() and prepare()
 * from one control thread at a time.
 */
class Engine
{
public:
    /** Kernel sets alive at the same time at most: playing, incoming, pending, being built. */
    static constexpr int kMaxLiveKernelSets = 4;
    /** IR sets counted in the memory budget: published, in synthesis, padded copy. */
    static constexpr int kIrCopies = 3;
    /** Base seed of the IR synthesis: the same scene gives the same IR (phase-1 A7). */
    static constexpr std::uint32_t kSynthesisSeed = 0x4e6f5761u;

    /** Throws std::invalid_argument if a value of the config is out of range. */
    explicit Engine(EngineConfig config);
    /** Stops the simulation thread; waits for a running callback (see lock inversion above). */
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    /**
     * Not real-time. A new sample rate re-prepares the convolver (silence until the next IR) and
     * synthesises the IR again from the cached energy response, without a new trace. Until that
     * IR is published, impulseResponses() is nullptr, tailSeconds() is 0 and a Ready status reads
     * Computing (with the thread running, the resynthesis runs there). A new block size alone
     * changes nothing audible. Keeps the active inputs. False (unchanged) for values out of range.
     */
    bool prepare(double sampleRate, int maxBlockSize);
    /**
     * As above, and only the sources in `activeInputs` keep an audio input (EngineConfig::
     * activeInputs; bits from numSources on are ignored). Other inputs at the same sample rate
     * re-size the convolver's delay lines and forget the input history as reset() does, while the
     * IR keeps playing without a gap and without a resynthesis (P3-08b). False (unchanged) for
     * values out of range or if no source is named. May throw std::bad_alloc.
     */
    bool prepare(double sampleRate, int maxBlockSize, std::uint32_t activeInputs);

    void setScene(std::shared_ptr<const RoomMesh> scene);
    /**
     * 1..numSources sources and 1..numReceivers receivers with finite positions and directions
     * and valid patterns; false (unchanged) otherwise.
     */
    bool setEmitters(std::span<const Emitter> sources, std::span<const Emitter> receivers);
    /**
     * As above with one SourceSlot per source (slots.size() == sources.size()): at least one slot
     * active, groups 0 .. kMaxSources - 1, inactive emitters valid as well; false (unchanged)
     * otherwise. Only the active sources are traced (moving an inactive one causes no trace); the
     * IR set keeps the slot order with silent paths for inactive slots. The two-argument form
     * equals all sources active in group 0.
     */
    bool setEmitters(std::span<const Emitter> sources, std::span<const Emitter> receivers,
                     std::span<const SourceSlot> slots);
    void setSettings(const SimulationSettings& settings);
    void setCallbacks(StatusCallback onStatus, IrReadyCallback onIrReady);

    /** Starts the simulation thread (true if it runs). False during simulate(). */
    bool start();
    /**
     * Stops and joins the simulation thread; waits for a running callback (see lock inversion
     * above). False (and nothing happens) from its own callbacks. start() resumes; the IR stays.
     */
    bool stop();
    /** One pass on the calling thread. Fails (status Failed) while the thread is running. */
    SimulationResult simulate();

    /** The current IR set (nullptr without one), also available to the C API (Q14). */
    std::shared_ptr<const ImpulseResponseSet> impulseResponses() const;
    /** Ray segments of the last trace (SimulationSettings::recordRayPaths), never nullptr. */
    std::shared_ptr<const std::vector<RaySegment>> rayPaths() const;
    EngineStatus status() const noexcept;

    /** All compute devices, best first (see nowave::listDevices()). Not for the audio thread. */
    static std::vector<DeviceInfo> listDevices();
    /**
     * Wanted device for the following passes (the thread re-traces). True if it is available;
     * a missing GPU is replaced by the automatic choice, and without a GPU the CPU is used.
     */
    bool setDevice(const DeviceId& device);

    /** Length of the current IR in seconds (0 without one); the same at every sample rate. */
    double tailSeconds() const noexcept;

    /**
     * IR serial of the IR callback (phase 3, P3-05). Every handover of a new IR takes the next
     * serial: they rise in publication order, never repeat during the lifetime of the engine and
     * do not restart at prepare(); a rejected handover or a failed publication leaves a gap.
     * Inside the IR callback this is exactly the serial of the set passed to it: the callback runs
     * synchronously after the publication, inside the pass, and only a pass changes the value.
     * Elsewhere it is the serial of the latest IR passed to the IR callback (0 before the first),
     * which the next pass may change at any time. Any thread, lock-free.
     */
    std::uint64_t publishedIrSerial() const noexcept;
    /**
     * Real-time (audio thread; lock-free: atomic loads and one relaxed store, never a lock, an
     * allocation or a wait): serial of the published IR whose kernels are fading in or playing.
     * It changes when the crossfade to a new IR starts (or at once when nothing played before),
     * not during the warm-up. It reports a serial only after the IR callback for it has returned,
     * and never one whose publication failed or was cancelled; meanwhile the previous value stays.
     * An IR replaced by a newer one before it played never shows up. 0 before the first IR, after
     * prepare() with a new sample rate until the next IR fades in, and while the silence of a
     * failed pass plays; between such zeros it never decreases. Use: remember
     * publishedIrSerial() in the IR callback; once audibleIrSerial() reaches it, that IR (or a
     * newer one) is audible. Other threads may read it as well.
     */
    std::uint64_t audibleIrSerial() const noexcept;

    /**
     * Real-time: in[numSources] -> out[numReceivers], any numSamples >= 0 (blocks longer than
     * maxBlockSize are split). Outputs are silent without an IR. Outputs may alias inputs.
     * A piece whose output is not finite (NaN or Inf in the input) is silenced and the input
     * history forgotten as by reset(), so a bad sample does not stick for the length of the IR.
     */
    void process(const float* const* in, float* const* out, int numSamples) noexcept;
    /**
     * Real-time: process() without mixing a crossfade (P5-06d): out carries the IR that plays
     * (the old one during a crossfade), the new IR and the crossfade weight go to `split`, for a
     * caller whose channel mapping differs between the two (Convolver, ConvolverSwitchOutput). The
     * guard against non-finite samples covers both and ends the crossfade.
     */
    void process(const float* const* in, float* const* out, int numSamples,
                 const ConvolverSwitchOutput& split) noexcept;
    /** Real-time: forgets the input history; a running crossfade finishes at once. */
    void reset() noexcept;

private:
    std::shared_ptr<engine::AudioPath> audio;
    std::shared_ptr<engine::SimulationLoop> loop;
};
} // namespace nowave
