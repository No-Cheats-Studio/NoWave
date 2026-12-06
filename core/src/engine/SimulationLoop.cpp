#include "engine/SimulationLoop.h"

#include "engine/FaultInjection.h"
#include "scene/RoomStatistics.h"

#include "sim/CpuRaytracer.h"
#include "sim/RaytraceBackend.h"
#include "sim/RaytraceParameters.h"

#include <nowave/convolution/Convolver.h>
#include <nowave/engine/Engine.h>
#include <nowave/synthesis/IrLength.h>
#include <nowave/synthesis/IrSynthesizer.h>
#include <nowave/synthesis/LevelNormalizer.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <exception>
#include <stdexcept>
#include <utility>

namespace nowave::engine
{
namespace
{
// Change thresholds and debounce, as in the raytracing worker of NoWave 0.1 (phase-1 P09 step 1).
constexpr float kPositionChangeDeltaM = 0.01f;   // 1 cm per axis
constexpr float kRotationChangeDeltaDeg = 1.0f;  // angle between the old and the new direction
constexpr auto kDebounce = std::chrono::milliseconds(40);
constexpr double kIrDynamicRangeDb = 60.0;       // IR ends 60 dB below the maximum (E2)

// Idle load while a second kernel set lives (review R4a-M3): a processing audio thread ends the
// longest switch (warm-up at the lowest rate plus the configured crossfade, about 0.77 s with the
// default one, 0.94 s with the plugin's 0.2 s) well within fadeOutLimit(). A second set that lives
// longer means the host does not call process(): the poll interval then doubles from kDebounce up
// to kMaxFadeOutPoll. Input changes wake the thread at once.
constexpr auto kFadeOutMargin = std::chrono::milliseconds(250);
std::chrono::steady_clock::duration fadeOutLimit(double crossfadeSeconds)
{
    return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
               std::chrono::duration<double>((Convolver::kMaxWarmUpSamples / kMinSampleRate) + crossfadeSeconds))
           + kFadeOutMargin;
}
constexpr auto kMaxFadeOutPoll = std::chrono::milliseconds(1000);

static_assert(Engine::kMaxLiveKernelSets == AudioPath::kMaxLiveKernelSets);

glm::vec3 axisOf(const Emitter& emitter) noexcept
{
    const float length = glm::length(emitter.direction);
    return length > 1.0e-6f ? emitter.direction / length : glm::vec3(0.0f, 0.0f, -1.0f);
}

bool emitterChanged(const Emitter& current, const Emitter& last) noexcept
{
    if (current.pattern != last.pattern)
        return true;
    if (std::abs(current.position.x - last.position.x) >= kPositionChangeDeltaM
        || std::abs(current.position.y - last.position.y) >= kPositionChangeDeltaM
        || std::abs(current.position.z - last.position.z) >= kPositionChangeDeltaM)
        return true;
    static const float kMinCosine = std::cos(kRotationChangeDeltaDeg * 0.01745329251994329577f);
    return glm::dot(axisOf(current), axisOf(last)) < kMinCosine;
}

bool emittersChanged(const std::vector<Emitter>& current, const std::vector<Emitter>& last) noexcept
{
    if (current.size() != last.size())
        return true;
    for (std::size_t i = 0; i < current.size(); ++i)
        if (emitterChanged(current[i], last[i]))
            return true;
    return false;
}

// Sources with slots: a change of the slots counts, an inactive source is not compared (it is
// not traced). Without slots on both sides the phase-1 comparison.
bool sourcesChanged(const EmitterLayout& current, const EmitterLayout& last) noexcept
{
    if (current.slots.empty() && last.slots.empty())
        return emittersChanged(current.sources, last.sources);
    if (current.slots != last.slots || current.sources.size() != last.sources.size())
        return true;
    for (std::size_t i = 0; i < current.sources.size(); ++i)
        if (current.slots[i].active && emitterChanged(current.sources[i], last.sources[i]))
            return true;
    return false;
}

// What the raytracer gets: only the active sources, in slot order, without slots.
EmitterLayout tracedEmitters(const EmitterLayout& emitters)
{
    if (emitters.slots.empty())
        return { emitters.sources, emitters.receivers, {} };
    EmitterLayout traced;
    traced.receivers = emitters.receivers;
    for (std::size_t i = 0; i < emitters.sources.size(); ++i)
        if (emitters.slots[i].active)
            traced.sources.push_back(emitters.sources[i]);
    return traced;
}

bool finite(const glm::vec3& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool validEmitter(const Emitter& emitter) noexcept
{
    const auto pattern = static_cast<int>(emitter.pattern);
    return finite(emitter.position) && finite(emitter.direction)
           && pattern >= static_cast<int>(MicrophonePattern::Omnidirectional)
           && pattern <= static_cast<int>(MicrophonePattern::FigureEight);
}

SimulationSettings clamped(SimulationSettings settings) noexcept
{
    settings.rays = std::clamp(settings.rays, kMinRayCount, kMaxRayCount);
    settings.bounces = std::clamp(settings.bounces, 0, kMaxRayBounces);
    return settings;
}

// Late decay (P5-07b, decision P5-Q11 A2): the traced reflection orders end after `bounces`
// reflections, so the histograms are continued with the Eyring decay of the room (volume,
// surface and mean absorption of the mesh) before the IR length is chosen. A mesh that is not
// closed has no statistical decay and keeps the traced histograms.
void continueLateDecay(const RoomStatistics& room, float speedOfSound, EnergyResponse& response) noexcept
{
    DecayContinuation continuation;
    continuation.t60Seconds = eyringReverbTimes(room, speedOfSound);
    continuation.meanFreeTimeSeconds = meanFreePath(room) / static_cast<double>(speedOfSound);
    continueDecay(response, continuation, kIrDynamicRangeDb);
}

// "<what> (<detail>)." for a caught exception. Building the text can fail as well (the usual
// exception is std::bad_alloc); the message is then empty and only the status reports the error.
std::string describe(const char* what, const char* detail) noexcept
{
    try
    {
        std::string text(what);
        if (detail != nullptr)
            text.append(" (").append(detail).append(")");
        return text.append(".");
    }
    catch (...)
    {
        return {};
    }
}
} // namespace

bool significantChange(const SimulationInputs& current, const SimulationInputs& last) noexcept
{
    return current.scene != last.scene || current.settings.rays != last.settings.rays
           || current.settings.bounces != last.settings.bounces
           || current.settings.recordRayPaths != last.settings.recordRayPaths
           || sourcesChanged(current.emitters, last.emitters)
           || emittersChanged(current.emitters.receivers, last.emitters.receivers);
}

SimulationLoop::SimulationLoop(EngineConfig engineConfig, std::shared_ptr<AudioPath> audioPath)
    : config(std::move(engineConfig)),
      audio(std::move(audioPath))
{
    wantedDevice = config.device;
    currentRayPaths = std::make_shared<const std::vector<RaySegment>>();
}

SimulationLoop::~SimulationLoop()
{
    // The thread holds a reference, so this runs after stop() joined it or, after detach(), on
    // the thread itself. Never leave a joinable std::thread behind (std::terminate).
    if (thread.joinable())
    {
        if (thread.get_id() == std::this_thread::get_id())
            thread.detach();
        else
        {
            {
                const std::lock_guard<std::mutex> lock(inputMutex);
                stopRequested = true;
            }
            cancel.store(true, std::memory_order_release);
            wake.notify_all();
            thread.join();
        }
    }
}

void SimulationLoop::log(LogLevel level, const std::string& message) const noexcept
{
    try
    {
        if (config.log)
            config.log(level, message);
    }
    catch (...)
    {
        // A throwing log callback must not break a pass.
    }
}

// ------------------------------------------------------------------------------------- inputs
void SimulationLoop::setScene(std::shared_ptr<const RoomMesh> scene)
{
    {
        const std::lock_guard<std::mutex> lock(inputMutex);
        inputs.scene = std::move(scene);
        ++inputGeneration;
        testing::noteSimulationInput(); // test hook (P3-17), see run()
    }
    try
    {
        // The statement about the old room no longer holds; the next trace sets it again (R6-M1).
        const std::lock_guard<std::mutex> lock(resultMutex);
        engineStatus.roomOpen = false;
    }
    catch (...)
    {
    }
    wake.notify_all();
}

bool SimulationLoop::setEmitters(std::span<const Emitter> sources, std::span<const Emitter> receivers)
{
    return storeEmitters(sources, receivers, {});
}

bool SimulationLoop::setEmitters(std::span<const Emitter> sources, std::span<const Emitter> receivers,
                                 std::span<const SourceSlot> slots)
{
    if (slots.size() != sources.size())
        return false;
    if (std::none_of(slots.begin(), slots.end(), [](const SourceSlot& slot) { return slot.active; }))
        return false;
    if (!std::all_of(slots.begin(), slots.end(),
                     [](const SourceSlot& slot) { return slot.group < kMaxSources; }))
        return false;
    return storeEmitters(sources, receivers, slots);
}

// Empty slots: the phase-1 path (every source active in group 0), unchanged.
bool SimulationLoop::storeEmitters(std::span<const Emitter> sources, std::span<const Emitter> receivers,
                                   std::span<const SourceSlot> slots)
{
    if (sources.empty() || receivers.empty() || sources.size() > static_cast<std::size_t>(config.numSources)
        || receivers.size() > static_cast<std::size_t>(config.numReceivers))
        return false;
    if (!std::all_of(sources.begin(), sources.end(), validEmitter)
        || !std::all_of(receivers.begin(), receivers.end(), validEmitter))
        return false;
    EmitterLayout layout { { sources.begin(), sources.end() },
                           { receivers.begin(), receivers.end() },
                           { slots.begin(), slots.end() } };
    {
        const std::lock_guard<std::mutex> lock(inputMutex);
        inputs.emitters = std::move(layout);
        ++inputGeneration;
        testing::noteSimulationInput(); // test hook (P3-17), see run()
    }
    wake.notify_all();
    return true;
}

void SimulationLoop::setSettings(const SimulationSettings& settings)
{
    {
        const std::lock_guard<std::mutex> lock(inputMutex);
        inputs.settings = clamped(settings);
        ++inputGeneration;
        testing::noteSimulationInput(); // test hook (P3-17), see run()
    }
    wake.notify_all();
}

void SimulationLoop::setCallbacks(StatusCallback onStatus, IrReadyCallback onIrReady)
{
    const std::lock_guard<std::mutex> lock(inputMutex);
    statusCallback = std::move(onStatus);
    irCallback = std::move(onIrReady);
}

void SimulationLoop::setDevice(const DeviceId& device)
{
    {
        const std::lock_guard<std::mutex> lock(inputMutex);
        if (wantedDevice == device)
            return;
        wantedDevice = device;
        ++deviceGeneration;
        ++inputGeneration;
        testing::noteSimulationInput(); // test hook (P3-17), see run()
    }
    wake.notify_all();
}

SimulationLoop::Snapshot SimulationLoop::takeSnapshot()
{
    const std::lock_guard<std::mutex> lock(inputMutex);
    return { inputs, wantedDevice, deviceGeneration };
}

// ------------------------------------------------------------------------------------- thread
bool SimulationLoop::isSimulationThread() const noexcept
{
    return simulationThreadId.load(std::memory_order_acquire) == std::this_thread::get_id();
}

bool SimulationLoop::start()
{
    if (isSimulationThread())
        return true; // called from a callback: the thread runs
    if (synchronousBusy.load(std::memory_order_acquire))
    {
        log(LogLevel::Error, "NoWave: start() is not possible during simulate().");
        return false;
    }
    if (thread.joinable())
        return true;
    {
        const std::lock_guard<std::mutex> lock(inputMutex);
        stopRequested = false;
    }
    cancel.store(false, std::memory_order_release);
    running.store(true, std::memory_order_release);
    try
    {
        thread = std::thread(&SimulationLoop::threadMain, shared_from_this());
    }
    catch (const std::exception& exception)
    {
        running.store(false, std::memory_order_release);
        log(LogLevel::Error, std::string("NoWave: Could not start the simulation thread: ") + exception.what());
        return false;
    }
    return true;
}

bool SimulationLoop::stop()
{
    if (isSimulationThread())
    {
        log(LogLevel::Error, "NoWave: stop() was called from a callback on the simulation thread; it "
                             "would wait for itself and is ignored.");
        return false;
    }
    {
        const std::lock_guard<std::mutex> lock(inputMutex);
        stopRequested = true;
    }
    cancel.store(true, std::memory_order_release); // aborts a CPU trace or a synthesis
    wake.notify_all();
    if (thread.joinable())
        thread.join();
    running.store(false, std::memory_order_release);
    return true;
}

void SimulationLoop::detach()
{
    callbacksEnabled.store(false, std::memory_order_release);
    if (!isSimulationThread())
    {
        stop();
        return;
    }
    log(LogLevel::Error, "NoWave: The engine was destroyed from a callback on the simulation thread; "
                         "the thread ends after the callback.");
    {
        const std::lock_guard<std::mutex> lock(inputMutex);
        stopRequested = true;
    }
    cancel.store(true, std::memory_order_release);
    if (thread.joinable())
        thread.detach();
}

void SimulationLoop::threadMain(std::shared_ptr<SimulationLoop> self)
{
    self->run();
    // `self` may be the last reference: the loop is then destroyed here, on its own thread.
}

void SimulationLoop::run()
{
    simulationThreadId.store(std::this_thread::get_id(), std::memory_order_release);
    std::uint64_t seenGeneration = 0; // inputGeneration starts at 1: the first round passes
    using Clock = std::chrono::steady_clock;
    std::optional<Clock::time_point> fadingSince; // a second kernel set lives since then
    Clock::duration fadePoll = kDebounce;
    while (true)
    {
        bool changed = false;
        bool resynthesis = false;
        bool inputsFailed = false;
        std::string inputsError;
        std::optional<Snapshot> snapshot;
        {
            std::unique_lock<std::mutex> lock(inputMutex);
            const auto workPending = [&]
            { return stopRequested || inputGeneration != seenGeneration || resynthesisRequested; };
            // Test hook (P3-17): nothing due, so every change so far is taken and its pass is over;
            // the setters count the changes under the same lock.
            if (!workPending())
                testing::noteSimulationIdle();
            // Idle load (review R2-5b): with at most one kernel set alive there is nothing to
            // free, so sleep until notified; otherwise poll for faded-out sets, every kDebounce
            // during a switch and ever more rarely once it lasts longer than any switch can
            // (R4a-M3: the host stopped calling process(), the set waits for the audio thread).
            if (audio->liveKernelSets() <= 1)
            {
                fadingSince.reset();
                fadePoll = kDebounce;
                wake.wait(lock, workPending);
            }
            else
            {
                const Clock::time_point now = Clock::now();
                if (!fadingSince)
                    fadingSince = now;
                else if (now - *fadingSince >= fadeOutLimit(config.crossfadeSeconds))
                    fadePoll = std::min<Clock::duration>(2 * fadePoll, kMaxFadeOutPoll);
                wake.wait_for(lock, fadePoll, workPending);
            }
            testing::noteSimulationWakeup();
            if (stopRequested)
                break;
            if (workPending())
            {
                // A pass may hand a new set over: its switch gets the full time again.
                fadingSince.reset();
                fadePoll = kDebounce;
            }
            changed = inputGeneration != seenGeneration;
            if (changed)
            {
                // Debounce: changes during the next 40 ms join this pass; the latest state wins.
                const bool stopping = wake.wait_for(lock, kDebounce, [&] { return stopRequested; });
                testing::noteSimulationWakeup();
                if (stopping)
                    break;
                seenGeneration = inputGeneration;
                // The copy allocates (emitters, device id). An exception here fails this pass
                // like one inside it instead of ending the host program (review R2-W1); the
                // inputs are copied again after the next change.
                try
                {
                    testing::injectFault(testing::FaultPoint::Inputs);
                    snapshot = Snapshot { inputs, wantedDevice, deviceGeneration };
                }
                catch (const std::exception& exception)
                {
                    inputsFailed = true;
                    inputsError = describe("Copying the inputs for a pass failed with an exception", exception.what());
                }
                catch (...)
                {
                    inputsFailed = true;
                    inputsError = describe("Copying the inputs for a pass failed with an unknown exception", nullptr);
                }
            }
            resynthesis = resynthesisRequested;
            resynthesisRequested = false;
        }

        if (snapshot || resynthesis || inputsFailed)
        {
            const std::lock_guard<std::mutex> pass(passMutex);
            std::string error;
            Outcome outcome = Outcome::Skipped;
            if (inputsFailed)
            {
                lastTraced.reset(); // the next change traces, however small
                finish(SimulationStatus::Failed, inputsError);
                outcome = Outcome::Finished;
            }
            else if (snapshot)
                outcome = runPass(*snapshot, false, error);
            // A full pass synthesises at the current rate; otherwise synthesise again.
            if (resynthesis && outcome != Outcome::Finished && !cancelled())
                resynthesize();
        }
        audio->collectRetired(); // frees faded-out kernel sets soon (memory budget, R1-W4)
    }

    {
        // Frees the device (GPU memory) while stopped. The device wish stays applied: after
        // start() the backend is created again only when a trace is due, so a restart with
        // unchanged inputs keeps the IR and does not trace again (P3-Q12).
        const std::lock_guard<std::mutex> pass(passMutex);
        backend.reset();
        sceneOnBackend.reset();
    }
    simulationThreadId.store(std::thread::id {}, std::memory_order_release);
}

// --------------------------------------------------------------------------------- synchronous
SimulationResult SimulationLoop::simulate()
{
    SimulationResult result;
    if (running.load(std::memory_order_acquire))
    {
        result.error = "simulate() is not possible while the simulation thread runs (stop() first).";
        log(LogLevel::Error, "NoWave: " + result.error);
        return result;
    }
    bool expected = false;
    if (!synchronousBusy.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
    {
        result.error = "simulate() is already running.";
        log(LogLevel::Error, "NoWave: " + result.error);
        return result;
    }
    struct ResetBusy
    {
        std::atomic<bool>& flag;
        ~ResetBusy() { flag.store(false, std::memory_order_release); }
    } resetBusy { synchronousBusy };

    cancel.store(false, std::memory_order_release);
    std::string error;
    {
        const std::lock_guard<std::mutex> pass(passMutex);
        const Snapshot snapshot = takeSnapshot();
        const Outcome outcome = runPass(snapshot, true, error);
        // prepare() with a new rate from a callback of this pass: synthesise again now.
        while (takeResynthesisRequest() && outcome != Outcome::Cancelled && !cancelled())
            resynthesize();
    }

    const EngineStatus current = status();
    result.status = current.status;
    result.irTruncated = current.irTruncated;
    if (current.status == SimulationStatus::Ready)
        result.impulseResponses = impulseResponses();
    else
        result.error = error.empty() ? "The simulation was cancelled." : error;
    return result;
}

void SimulationLoop::sampleRateChanged()
{
    // The convolver was prepared again and plays nothing until the IR at the new rate is handed
    // over (review R2-W2): no IR, no tail, and Ready becomes Computing, so the plugin passes its
    // dry signal and shows no false Ready. Ready implies a cached energy response, so the
    // resynthesis below (or on the thread) follows. An IR that a pass already published for this
    // very preparation (it read the new layout) stays.
    {
        const std::lock_guard<std::mutex> lock(resultMutex);
        if (publishedGeneration != audio->generation())
        {
            currentIr.reset();
            publishedGeneration = 0;
            tail.store(0.0, std::memory_order_release);
            if (engineStatus.status == SimulationStatus::Ready)
            {
                engineStatus.status = SimulationStatus::Computing;
                statusMirror.store(SimulationStatus::Computing, std::memory_order_release);
            }
        }
    }
    if (running.load(std::memory_order_acquire))
    {
        {
            const std::lock_guard<std::mutex> lock(inputMutex);
            resynthesisRequested = true;
        }
        wake.notify_all();
        return;
    }
    bool expected = false;
    if (!synchronousBusy.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
    {
        // From a callback of simulate() or of a resynthesis on this thread (passMutex is held):
        // that call synthesises again before it returns.
        const std::lock_guard<std::mutex> lock(inputMutex);
        resynthesisRequested = true;
        return;
    }
    struct ResetBusy
    {
        std::atomic<bool>& flag;
        ~ResetBusy() { flag.store(false, std::memory_order_release); }
    } resetBusy { synchronousBusy };
    cancel.store(false, std::memory_order_release);
    const std::lock_guard<std::mutex> pass(passMutex);
    do
        resynthesize();
    while (takeResynthesisRequest());
}

bool SimulationLoop::takeResynthesisRequest()
{
    const std::lock_guard<std::mutex> lock(inputMutex);
    return std::exchange(resynthesisRequested, false);
}

// passMutex held: synthesis from the cached energy response (new sample rate), no trace.
void SimulationLoop::resynthesize() noexcept
{
    if (energy == nullptr)
        return;
    std::string error;
    try
    {
        synthesizeAndPublish(error);
        return;
    }
    catch (const std::exception& exception)
    {
        error = describe("The resynthesis failed with an exception", exception.what());
    }
    catch (...)
    {
        error = describe("The resynthesis failed with an unknown exception", nullptr);
    }
    finish(SimulationStatus::Failed, error);
}

// ------------------------------------------------------------------------------------- passes
SimulationLoop::Outcome SimulationLoop::runPass(const Snapshot& snapshot, bool force, std::string& error) noexcept
{
    try
    {
        return tracePass(snapshot, force, error);
    }
    catch (const std::exception& exception)
    {
        error = describe("The simulation pass failed with an exception", exception.what());
    }
    catch (...)
    {
        error = describe("The simulation pass failed with an unknown exception", nullptr);
    }
    // Unknown state after an exception (review R1-W1): upload the scene again next time.
    lastTraced.reset();
    sceneOnBackend.reset();
    finish(SimulationStatus::Failed, error);
    return Outcome::Finished;
}

SimulationLoop::Outcome SimulationLoop::tracePass(const Snapshot& snapshot, bool force, std::string& error)
{
    const bool deviceChanged = snapshot.deviceGeneration != appliedDeviceGeneration;
    if (!force && !deviceChanged && lastTraced && !significantChange(snapshot.inputs, *lastTraced))
        return Outcome::Skipped;
    // A new device wish, or no backend since the thread stopped (it frees the device).
    if (deviceChanged || backend == nullptr)
    {
        selectBackend(snapshot.device);
        appliedDeviceGeneration = snapshot.deviceGeneration;
        sceneOnBackend.reset();
    }

    const SimulationInputs& in = snapshot.inputs;
    lastTraced = in; // also a failing state is only retried after a change
    setStatus(SimulationStatus::Computing);
    if (backend == nullptr)
    {
        error = "No compute device is available.";
        finish(SimulationStatus::NoDevice, error);
        return Outcome::Finished;
    }
    if (in.scene == nullptr || !in.scene->isValid())
    {
        error = "No valid room (setScene).";
        finish(SimulationStatus::NoRoom, error);
        return Outcome::Finished;
    }
    if (in.emitters.sources.empty() || in.emitters.receivers.empty())
    {
        error = "No sources or receivers (setEmitters).";
        finish(SimulationStatus::Failed, error);
        return Outcome::Finished;
    }

    if (sceneOnBackend != in.scene)
    {
        sceneOnBackend.reset();
        bool uploaded = backend->setScene(*in.scene);
        if (!uploaded
            && fallBackToCpu("Failed to upload the room to " + backend->info().name + ". "
                             + backend->getLastError()))
            uploaded = backend->setScene(*in.scene);
        if (!uploaded)
        {
            error = "Failed to build the room BVH. " + backend->getLastError();
            finish(SimulationStatus::Failed, error);
            return Outcome::Finished;
        }
        sceneOnBackend = in.scene;
    }

    TraceRequest request;
    request.emitters = tracedEmitters(in.emitters); // inactive slots cost no trace
    std::vector<SourceSlot> tracedSlots = in.emitters.slots;
    request.raysPerSource = in.settings.rays;
    request.maxBounces = in.settings.bounces;
    request.maxSeconds = config.maxIrSeconds;
    request.recordRayPaths = in.settings.recordRayPaths;

    EnergyResponse response;
    std::vector<RaySegment> paths;
    testing::noteTracedSources(request.emitters.sources.size());
    bool traced = backend->trace(request, response, &paths);
    if (cancelled())
    {
        lastTraced.reset();
        return Outcome::Cancelled;
    }
    if (!traced)
    {
        // A failing GPU (device lost, out of memory) is replaced by the CPU for this pass.
        const std::string reason = "Raytracing on " + backend->info().name + " failed. " + backend->getLastError();
        if (fallBackToCpu(reason))
        {
            sceneOnBackend.reset();
            paths.clear();
            traced = backend->setScene(*in.scene);
            if (traced)
            {
                sceneOnBackend = in.scene;
                testing::noteTracedSources(request.emitters.sources.size());
                traced = backend->trace(request, response, &paths);
            }
            if (cancelled())
            {
                lastTraced.reset();
                return Outcome::Cancelled;
            }
        }
        if (!traced)
        {
            error = backend != nullptr ? "Raytracing on " + backend->info().name + " failed. " + backend->getLastError()
                                       : reason;
            finish(SimulationStatus::Failed, error);
            return Outcome::Finished;
        }
    }

    {
        const std::lock_guard<std::mutex> lock(resultMutex);
        ++engineStatus.traces;
        currentRayPaths = std::make_shared<const std::vector<RaySegment>>(std::move(paths));
    }
    if (statisticsScene != in.scene)
    {
        sceneStatistics = roomStatistics(*in.scene); // once per scene: welding sorts the vertices
        statisticsScene = in.scene;
        if (!sceneStatistics.closed)
            log(LogLevel::Info, "NoWave: The room is not a closed, consistently wound surface; its reverberation ends "
                                "with the traced reflections (no statistical late decay).");
    }
    {
        const std::lock_guard<std::mutex> lock(resultMutex);
        engineStatus.roomOpen = !sceneStatistics.closed; // R6-M1: the editor tells the user
    }
    continueLateDecay(sceneStatistics, request.speedOfSound, response);
    energy = std::make_shared<const EnergyResponse>(std::move(response));
    energySlots = std::move(tracedSlots);
    const Outcome outcome = synthesizeAndPublish(error);
    if (outcome == Outcome::Cancelled && cancelled())
        lastTraced.reset(); // stopped: trace again after start()
    return outcome;
}

SimulationLoop::Outcome SimulationLoop::synthesizeAndPublish(std::string& error)
{
    if (energy == nullptr)
        return Outcome::Skipped;
    const AudioLayout layout = audio->layout();
    if (!audio->isPrepared())
    {
        error = "The audio path is not prepared.";
        finish(SimulationStatus::Failed, error);
        return Outcome::Finished;
    }

    // IR length (E2): -60 dB, at most maxIrSeconds and what the memory budget allows (R1-W4).
    // Only the traced routes get an IR; inactive slots and missing emitters stay silent paths,
    // which the sparse kernel sets do not store (P3-05).
    const int routes = energy->numSources * energy->numReceivers;
    const int maxLength = maxIrLengthForBudget(routes);
    IrLength length = estimateIrLength(*energy, kIrDynamicRangeDb, layout.maxIrSeconds,
                                       static_cast<std::size_t>(maxLength) * static_cast<std::size_t>(routes)
                                           * sizeof(float),
                                       routes, layout.sampleRate);
    if (length.samples > maxLength)
    {
        length.samples = maxLength;
        length.truncated = true;
    }

    SynthesisSettings settings;
    settings.sampleRate = layout.sampleRate;
    settings.lengthSamples = length.samples;
    settings.seed = Engine::kSynthesisSeed;
    settings.truncated = length.truncated;
    settings.cancel = &cancel;
    testing::injectFault(testing::FaultPoint::Synthesis);
    ImpulseResponseSet irs = synthesizeIr(*energy, settings);
    if (cancelled())
        return Outcome::Cancelled;

    // Source slots: the traced sources are the active slots in order. Their groups normalise
    // separately (P3-Q2), and each lands in the path of its slot; inactive slots stay silent.
    std::vector<int> slotOfSource;
    std::vector<std::uint8_t> groupOfSource;
    for (std::size_t i = 0; i < energySlots.size(); ++i)
        if (energySlots[i].active)
        {
            slotOfSource.push_back(static_cast<int>(i));
            groupOfSource.push_back(energySlots[i].group);
        }
    if (!energySlots.empty()
        && (static_cast<int>(slotOfSource.size()) != irs.numSources
            || static_cast<int>(energySlots.size()) > layout.numSources))
        throw std::logic_error("the source slots do not match the traced sources");
    normalize(irs, config.normalization, groupOfSource);

    // Fewer emitters than configured channels: the missing paths stay silent.
    std::shared_ptr<ImpulseResponseSet> result;
    if (energySlots.empty() && irs.numSources == layout.numSources && irs.numReceivers == layout.numReceivers)
    {
        result = std::make_shared<ImpulseResponseSet>(std::move(irs));
    }
    else
    {
        result = std::make_shared<ImpulseResponseSet>();
        result->sampleRate = irs.sampleRate;
        result->truncated = irs.truncated;
        result->resize(layout.numReceivers, layout.numSources, irs.length);
        for (int r = 0; r < irs.numReceivers; ++r)
            for (int s = 0; s < irs.numSources; ++s)
            {
                const int slot = energySlots.empty() ? s : slotOfSource[static_cast<std::size_t>(s)];
                std::copy(irs.path(r, s), irs.path(r, s) + irs.length, result->path(r, slot));
            }
        irs = ImpulseResponseSet {};
    }
    {
        const std::lock_guard<std::mutex> lock(resultMutex);
        ++engineStatus.syntheses;
    }

    const std::uint64_t serial = ++irSerial; // also a rejected handover uses up its serial
    const std::uint64_t accepted = audio->handOver(*result, serial);
    if (accepted == 0)
    {
        if (!audio->isPrepared() || audio->sampleRate() != layout.sampleRate)
            return Outcome::Cancelled; // prepared for a new rate meanwhile: the resynthesis follows
        error = "The convolver rejected the impulse responses.";
        finish(SimulationStatus::Failed, error);
        return Outcome::Finished;
    }
    silencePublished = false;
    testing::injectFault(testing::FaultPoint::Publish);
    {
        // Tail and status together under the lock: whoever sees Ready sees the tail (finish() and
        // sampleRateChanged() clear the tail no later than they change the status).
        const std::lock_guard<std::mutex> lock(resultMutex);
        if (audio->generation() != accepted)
            return Outcome::Cancelled; // prepared again since the handover, which dropped this IR
        currentIr = result;
        publishedGeneration = accepted;
        engineStatus.irTruncated = result->truncated;
        engineStatus.status = SimulationStatus::Ready;
        statusMirror.store(SimulationStatus::Ready, std::memory_order_release);
        tail.store(result->durationSeconds(), std::memory_order_release);
    }
    if (result->truncated)
        log(LogLevel::Warning, "NoWave: Impulse response shortened to " + std::to_string(result->durationSeconds())
                                   + " s (length cap or memory budget).");
    // Nothing below throws: the serial the IR callback reads is released for audibleIrSerial()
    // right after the callback returns (an exception above abandons it, see AudioPath).
    publishedSerial.store(serial, std::memory_order_release);
    notifyIr(result);
    audio->releaseTag(serial);
    notifyStatus();
    return Outcome::Finished;
}

// passMutex held: final status of a pass without an IR; the output becomes silent.
void SimulationLoop::finish(SimulationStatus finalStatus, const std::string& error) noexcept
{
    try
    {
        if (!error.empty())
            log(finalStatus == SimulationStatus::Failed ? LogLevel::Error : LogLevel::Warning, "NoWave: " + error);
    }
    catch (...)
    {
        // The message could not be built (out of memory); the status still reports the error.
    }
    energy.reset(); // nothing to synthesise again at a new rate
    energySlots.clear();
    publishSilence();
    tail.store(0.0, std::memory_order_release); // before the status: whoever sees it sees no tail
    try
    {
        const std::lock_guard<std::mutex> lock(resultMutex);
        currentIr.reset();
        publishedGeneration = 0;
        engineStatus.irTruncated = false;
        engineStatus.status = finalStatus;
    }
    catch (...)
    {
    }
    statusMirror.store(finalStatus, std::memory_order_release);
    notifyStatus();
}

void SimulationLoop::publishSilence() noexcept
{
    if (silencePublished)
        return;
    try
    {
        const AudioLayout layout = audio->layout();
        auto silence = std::make_shared<ImpulseResponseSet>();
        silence->sampleRate = layout.sampleRate;
        silence->resize(layout.numReceivers, layout.numSources, 0);
        if (audio->handOver(*silence) != 0)
            silencePublished = true;
    }
    catch (const std::exception& exception)
    {
        log(LogLevel::Error, std::string("NoWave: Could not hand over silence: ") + exception.what());
    }
    catch (...)
    {
    }
}

void SimulationLoop::setStatus(SimulationStatus newStatus) noexcept
{
    try
    {
        const std::lock_guard<std::mutex> lock(resultMutex);
        engineStatus.status = newStatus;
    }
    catch (...)
    {
    }
    statusMirror.store(newStatus, std::memory_order_release);
}

void SimulationLoop::notifyStatus() noexcept
{
    if (!callbacksEnabled.load(std::memory_order_acquire))
        return;
    try
    {
        StatusCallback callback;
        {
            const std::lock_guard<std::mutex> lock(inputMutex);
            callback = statusCallback;
        }
        if (callback)
            callback(status());
    }
    catch (const std::exception& exception)
    {
        log(LogLevel::Error, std::string("NoWave: The status callback threw: ") + exception.what());
    }
    catch (...)
    {
        log(LogLevel::Error, "NoWave: The status callback threw.");
    }
}

void SimulationLoop::notifyIr(const std::shared_ptr<const ImpulseResponseSet>& irs) noexcept
{
    if (!callbacksEnabled.load(std::memory_order_acquire))
        return;
    try
    {
        IrReadyCallback callback;
        {
            const std::lock_guard<std::mutex> lock(inputMutex);
            callback = irCallback;
        }
        if (callback)
            callback(irs);
    }
    catch (const std::exception& exception)
    {
        log(LogLevel::Error, std::string("NoWave: The IR callback threw: ") + exception.what());
    }
    catch (...)
    {
        log(LogLevel::Error, "NoWave: The IR callback threw.");
    }
}

// passMutex held: (re)creates the backend for the wanted device. A GPU that is missing or cannot
// be initialised is replaced by the CPU raytracer.
//
// Fallback (decision of 29.11.2026, option B, ENTSCHEIDUNGEN.md P11): "auto" on a machine without a
// hardware GPU computes on the CPU by design, which is not a fallback. Only a GPU that was asked
// for, or that "auto" found but could not use, makes the CPU a fallback.
void SimulationLoop::selectBackend(const DeviceId& wanted)
{
    backend.reset();
    std::string error;
    bool cpuByChoice = wanted.isCpu();
    DeviceId target = wanted;
    if (wanted.isAutomatic())
    {
        const auto chosen = resolveDevice(wanted, nowave::listDevices());
        cpuByChoice = !chosen.has_value() || chosen->kind == DeviceKind::Cpu;
        if (!cpuByChoice)
            target = chosen->id;
    }
    if (!cpuByChoice)
    {
        backend = createRaytraceBackend(target, config.cpuThreads, error);
        // A stored GPU that is missing (project from another machine) uses the automatic choice.
        if (backend == nullptr && wanted.isGpu())
        {
            log(LogLevel::Warning, "NoWave: " + error + " Using the automatic device choice.");
            backend = createRaytraceBackend(DeviceId::automatic(), config.cpuThreads, error);
        }
        if (backend == nullptr)
            log(LogLevel::Warning, "NoWave: GPU raytracing unavailable. " + error + " Falling back to the CPU raytracer.");
    }
    if (backend == nullptr)
    {
        backend = createRaytraceBackend(DeviceId::cpu(), config.cpuThreads, error);
        if (backend == nullptr)
            log(LogLevel::Error, "NoWave: CPU raytracer unavailable. " + error);
    }

    auto* cpu = dynamic_cast<CpuRaytracer*>(backend.get());
    if (cpu != nullptr)
        cpu->setCancelFlag(&cancel);
    const bool fallback = cpu != nullptr && !cpuByChoice;
    {
        const std::lock_guard<std::mutex> lock(resultMutex);
        engineStatus.fallbackActive = fallback;
        engineStatus.activeDevice = backend != nullptr ? std::optional<DeviceInfo>(backend->info()) : std::nullopt;
    }
    if (cpu != nullptr)
        log(LogLevel::Info, "NoWave: Using the CPU raytracer (" + std::to_string(cpu->getThreadCount()) + " threads)"
                                + (fallback ? " as fallback." : "."));
    else if (backend != nullptr)
        log(LogLevel::Info, "NoWave: Using GPU " + backend->info().name);
}

// passMutex held: replaces a failed GPU backend by the CPU raytracer. False if already on the CPU.
bool SimulationLoop::fallBackToCpu(const std::string& reason)
{
    if (backend == nullptr || dynamic_cast<CpuRaytracer*>(backend.get()) != nullptr)
        return false;
    log(LogLevel::Warning, "NoWave: " + reason + " Falling back to the CPU raytracer.");
    std::string error;
    backend = createRaytraceBackend(DeviceId::cpu(), config.cpuThreads, error);
    auto* cpu = dynamic_cast<CpuRaytracer*>(backend.get());
    const std::lock_guard<std::mutex> lock(resultMutex);
    if (cpu == nullptr)
    {
        log(LogLevel::Error, "NoWave: CPU raytracer unavailable. " + error);
        backend.reset();
        engineStatus.fallbackActive = false;
        engineStatus.activeDevice.reset();
        return false;
    }
    cpu->setCancelFlag(&cancel);
    engineStatus.fallbackActive = true;
    engineStatus.activeDevice = backend->info();
    return true;
}

// Longest IR (samples per path) whose memory fits the budget (decision E2, review R1-W4, P3-05):
// kIrCopies IR sets of all configured paths (the IR set format is dense) plus kMaxLiveKernelSets
// kernel sets of the occupied paths (sparse sets store only paths with a non-zero sample):
//   kIrCopies * S * R * L * 4 B + kMaxLiveKernelSets * kernelSetBytes(occupiedPaths, L).
// occupiedPaths bounds the stored paths of the coming set (an all-zero traced path is not stored
// either). Each pass stays within the budget; kernel sets of an earlier pass with more occupied
// paths may live beside the new ones until their crossfade ends and they are freed.
int SimulationLoop::maxIrLengthForBudget(int occupiedPaths) const
{
    const AudioLayout layout = audio->layout();
    const auto paths = static_cast<std::size_t>(layout.numSources) * static_cast<std::size_t>(layout.numReceivers);
    const int stored = std::clamp(occupiedPaths, 0, static_cast<int>(paths));
    const auto bytes = [&](int length)
    {
        return static_cast<std::size_t>(Engine::kIrCopies) * paths * static_cast<std::size_t>(length) * sizeof(float)
               + static_cast<std::size_t>(Engine::kMaxLiveKernelSets) * Convolver::kernelSetBytes(stored, length);
    };
    const int cap = audio->maxIrLength();
    if (bytes(cap) <= config.memoryBudgetBytes)
        return cap;
    int fits = 0;
    int tooLong = cap;
    while (tooLong - fits > 1)
    {
        const int middle = fits + (tooLong - fits) / 2;
        (bytes(middle) <= config.memoryBudgetBytes ? fits : tooLong) = middle;
    }
    return fits;
}

// --------------------------------------------------------------------------------------- results
EngineStatus SimulationLoop::status() const noexcept
{
    try
    {
        const std::lock_guard<std::mutex> lock(resultMutex);
        EngineStatus result = engineStatus;
        result.liveKernelSets = audio->liveKernelSets();
        return result;
    }
    catch (...)
    {
        EngineStatus result;
        result.status = statusMirror.load(std::memory_order_acquire);
        return result;
    }
}

std::shared_ptr<const ImpulseResponseSet> SimulationLoop::impulseResponses() const
{
    const std::lock_guard<std::mutex> lock(resultMutex);
    return currentIr;
}

std::shared_ptr<const std::vector<RaySegment>> SimulationLoop::rayPaths() const
{
    const std::lock_guard<std::mutex> lock(resultMutex);
    return currentRayPaths;
}
} // namespace nowave::engine
